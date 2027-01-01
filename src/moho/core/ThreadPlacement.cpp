// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// GUARDED(platform): all of this file:
// https://github.com/Draiget/scfa-re/blob/master/docs/platforms/system/threads-and-programs.md#urgency-of-a-thread
#include "moho/core/ThreadPlacement.h"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

#include "scfa/core/utils/Logging.h"
#include "moho/console/CConCommand.h"
#include "moho/core/CpuBudget.h"
#include "moho/misc/StartupHelpers.h"

#if SCFA_PLATFORM_ANDROID // KeepToFastCores
#include <chrono>
#include <cstdint>
#include <set>

#include "moho/core/FastCores.h"
#endif
#if SCFA_PLATFORM_POSIX
#include "platform/posix/SystemPosix.h"
#endif
#include "platform/NumberText.h"

namespace moho
{
  namespace
  {
    /**
     * Placement used when neither `/threadplacement` nor the console variable says otherwise.
     */
    constexpr int kDefaultThreadPlacement = 0;

    struct SLogicalCpu
    {
      WORD mGroup = 0;
      BYTE mNumber = 0;
    };

    /**
     * One physical core: its logical processors (SMT siblings), first one first.
     */
    struct SPhysicalCore
    {
      std::vector<SLogicalCpu> mLogical;
      DWORD mNode = 0;
      std::uint8_t mEfficiencyClass = 0;
      std::uint64_t mL3CacheBytes = 0;
      std::uint32_t mL3Domain = 0;
    };

    struct SPlacementPlan
    {
      bool mValid = false;
      SLogicalCpu mMain;
      SLogicalCpu mSim;
      SLogicalCpu mIssue;
      std::vector<SPhysicalCore> mWorkerCores; // what is left, in preference order
    };

    std::once_flag sPlanOnce;
    SPlacementPlan sPlan;
    bool sProcessCpusLocked = false;

    /**
     * The `RelationProcessorCore` / `RelationNumaNode` records, or an empty buffer.
     */
    [[nodiscard]] std::vector<unsigned char> QueryProcessorRelation(
      const LOGICAL_PROCESSOR_RELATIONSHIP relation
    )
    {
      DWORD length = 0;
      (void)::GetLogicalProcessorInformationEx(relation, nullptr, &length);
      std::vector<unsigned char> buffer(length);
      if (
        length == 0 ||
        !::GetLogicalProcessorInformationEx(
          relation, reinterpret_cast<SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX*>(buffer.data()), &length
        )
      ) {
        buffer.clear();
      }
      return buffer;
    }

    template <class Visitor>
    void ForEachProcessorRecord(
      const std::vector<unsigned char>& buffer,
      Visitor&& visit
    )
    {
      std::size_t offset = 0;
      while (offset + sizeof(DWORD) * 2u <= buffer.size()) {
        const auto* const record =
          reinterpret_cast<const SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX*>(buffer.data() + offset);
        if (record->Size == 0u) {
          break;
        }
        visit(*record);
        offset += record->Size;
      }
    }

    [[nodiscard]] std::string FormatCpu(
      const SLogicalCpu& cpu,
      const bool multiGroup
    )
    {
      char text[32];
      if (multiGroup) {
        std::snprintf(text, sizeof(text), "%u:%u", cpu.mGroup, cpu.mNumber);
      } else {
        std::snprintf(text, sizeof(text), "%u", cpu.mNumber);
      }
      return text;
    }

    /**
     * Reads the topology and makes the plan; logs it once.
     */
    void BuildPlan()
    {
      // Only the processors this process may run on, in the group the process started in.
      PROCESSOR_NUMBER current{};
      ::GetCurrentProcessorNumberEx(&current);
      DWORD_PTR processMask = 0;
      DWORD_PTR systemMask = 0;
      if (!::GetProcessAffinityMask(::GetCurrentProcess(), &processMask, &systemMask) || processMask == 0) {
        processMask = ~DWORD_PTR{0};
      }

      std::vector<SPhysicalCore> cores;
      int logicalCount = 0;
      bool multiGroup = false;
      ForEachProcessorRecord(QueryProcessorRelation(RelationProcessorCore), [&](const auto& record) {
        if (record.Relationship != RelationProcessorCore) {
          return;
        }
        SPhysicalCore core;
        core.mEfficiencyClass = record.Processor.EfficiencyClass;
        for (WORD g = 0; g < record.Processor.GroupCount; ++g) {
          const GROUP_AFFINITY& mask = record.Processor.GroupMask[g];
          multiGroup = multiGroup || mask.Group != 0;
          if (mask.Group != current.Group) {
            continue;
          }
          for (BYTE bit = 0; bit < sizeof(KAFFINITY) * 8u; ++bit) {
            const KAFFINITY one = KAFFINITY{1} << bit;
            if ((mask.Mask & one) != 0u && (processMask & one) != 0u) {
              core.mLogical.push_back(SLogicalCpu{mask.Group, bit});
            }
          }
        }
        if (!core.mLogical.empty()) {
          logicalCount += static_cast<int>(core.mLogical.size());
          cores.push_back(std::move(core));
        }
      });

      // NUMA node of each core, so the dedicated threads and the first workers share a node.
      ForEachProcessorRecord(QueryProcessorRelation(RelationNumaNode), [&](const auto& record) {
        if (record.Relationship != RelationNumaNode) {
          return;
        }
        const GROUP_AFFINITY& mask = record.NumaNode.GroupMask;
        for (SPhysicalCore& core : cores) {
          const SLogicalCpu& first = core.mLogical.front();
          if (first.mGroup == mask.Group && (mask.Mask & (KAFFINITY{1} << first.mNumber)) != 0u) {
            core.mNode = record.NumaNode.NodeNumber;
          }
        }
      });
      // L3 cache size and domain of each core, so stacked-cache CCDs (AMD X3D) come first and threads share one L3.
      std::uint32_t nextL3Domain = 0;
      ForEachProcessorRecord(QueryProcessorRelation(RelationCache), [&](const auto& record) {
        if (record.Relationship != RelationCache || record.Cache.Level != 3) {
          return;
        }
        const std::uint32_t domain = nextL3Domain++;
        const std::uint64_t bytes = record.Cache.CacheSize;
        const WORD groupCount = record.Cache.GroupCount == 0 ? 1u : record.Cache.GroupCount;
        const GROUP_AFFINITY* const masks =
          record.Cache.GroupCount == 0 ? &record.Cache.GroupMask : record.Cache.GroupMasks;
        for (WORD g = 0; g < groupCount; ++g) {
          const GROUP_AFFINITY& mask = masks[g];
          for (SPhysicalCore& core : cores) {
            const SLogicalCpu& first = core.mLogical.front();
            if (first.mGroup == mask.Group && (mask.Mask & (KAFFINITY{1} << first.mNumber)) != 0u) {
              core.mL3CacheBytes = bytes;
              core.mL3Domain = domain;
            }
          }
        }
      });

      const auto rankOf = [](const SPhysicalCore& core) noexcept -> SPlacementCoreRank {
        const SLogicalCpu& first = core.mLogical.front();
        return {
          .mNode = core.mNode,
          .mEfficiencyClass = core.mEfficiencyClass,
          .mL3CacheBytes = core.mL3CacheBytes,
          .mL3Domain = core.mL3Domain,
          .mGroup = first.mGroup,
          .mFirstCpu = first.mNumber,
        };
      };
      std::stable_sort(cores.begin(), cores.end(), [&](const SPhysicalCore& a, const SPhysicalCore& b) {
        return PreferCoreForPlacement(rankOf(a), rankOf(b));
      });

      if (cores.size() < 4u) {
        scfa::Logf(
          "ThreadPlacement: %zu physical cores / %d logical processors: too few to give the main, sim and issue "
          "threads a core each, threads stay where the OS puts them",
          cores.size(),
          logicalCount
        );
        return;
      }

      // `PreferCoreForPlacement` already places hardware core 0 last inside its tier (it takes most interrupts
      // and DPCs), so taking the front gives main/sim/issue the fastest cores and largest L3 domain.
      sPlan.mMain = cores[0].mLogical.front();
      sPlan.mSim = cores[1].mLogical.front();
      sPlan.mIssue = cores[2].mLogical.front();
      sPlan.mWorkerCores.assign(cores.begin() + 3, cores.end());
      sPlan.mValid = true;

      std::string workers;
      for (const SPhysicalCore& core : sPlan.mWorkerCores) {
        workers += workers.empty() ? "" : " ";
        workers += FormatCpu(core.mLogical.front(), multiGroup);
        for (std::size_t i = 1; i < core.mLogical.size(); ++i) {
          workers += "/" + FormatCpu(core.mLogical[i], multiGroup);
        }
      }
      scfa::Logf(
        "ThreadPlacement: mode %d, %zu physical cores / %d logical processors; main cpu %s (eff %u, L3 %llu KB), "
        "sim cpu %s (eff %u, L3 %llu KB), issue cpu %s (eff %u, L3 %llu KB) (their SMT siblings left idle); "
        "worker cores (sim workers from the left, user workers from the right, siblings after '/'): %s",
        sys_ThreadPlacement,
        cores.size(),
        logicalCount,
        FormatCpu(sPlan.mMain, multiGroup).c_str(),
        static_cast<unsigned>(cores[0].mEfficiencyClass),
        static_cast<unsigned long long>(cores[0].mL3CacheBytes / 1024u),
        FormatCpu(sPlan.mSim, multiGroup).c_str(),
        static_cast<unsigned>(cores[1].mEfficiencyClass),
        static_cast<unsigned long long>(cores[1].mL3CacheBytes / 1024u),
        FormatCpu(sPlan.mIssue, multiGroup).c_str(),
        static_cast<unsigned>(cores[2].mEfficiencyClass),
        static_cast<unsigned long long>(cores[2].mL3CacheBytes / 1024u),
        workers.c_str()
      );
    }

    /**
     * Several threads may ask at once: the first one to fill the setting in stores, the others take its value.
     */
    [[nodiscard]] int ResolvePlacementMode()
    {
      std::atomic_ref<int> setting(sys_ThreadPlacement);
      int mode = setting.load(std::memory_order_acquire);
      if (mode < 0) {
        fa::vector<fa::string> args;
        const int resolved = CFG_GetArgOption("/threadplacement", 1u, &args) && !args.empty()
          ? platform::ReadInt(args[0].c_str())
          : kDefaultThreadPlacement;
        if (setting.compare_exchange_strong(mode, resolved, std::memory_order_acq_rel, std::memory_order_acquire)) {
          mode = resolved;
        }
      }
      return mode;
    }

    /**
     * Worker `index` of a pool: one physical core per worker while cores last, then their siblings.
     */
    [[nodiscard]] SLogicalCpu WorkerCpu(
      const bool simPool,
      const unsigned int index
    )
    {
      const std::size_t coreCount = sPlan.mWorkerCores.size();
      const std::size_t slot = index % coreCount;
      const SPhysicalCore& core = sPlan.mWorkerCores[simPool ? slot : coreCount - 1u - slot];
      return core.mLogical[(index / coreCount) % core.mLogical.size()];
    }
  } // namespace

  int sys_ThreadPlacement = -1;

  TConVar<int> gTConVar_sys_ThreadPlacement(
    "sys_ThreadPlacement",
    "Where threads run: 0 lets the OS decide, 1 gives the main, sim and issue threads and the workers "
    "ideal processors on separate physical cores, 2 pins them there. Applies to threads as they start.",
    &sys_ThreadPlacement
  );

  std::expected<void, std::string> AssignProcessCpus(
    const char* const cpuList
  )
  {
    DWORD_PTR wanted = 0;
    const char* cursor = cpuList;
    const unsigned long bitCount = sizeof(DWORD_PTR) * 8u;
    while (*cursor != '\0') {
      char* end = nullptr;
      const unsigned long first = platform::ReadUnsigned(cursor, &end);
      if (end == cursor) {
        return std::unexpected("not a list of CPUs");
      }
      unsigned long last = first;
      cursor = end;
      if (*cursor == '-') {
        last = platform::ReadUnsigned(cursor + 1, &end);
        if (end == cursor + 1) {
          return std::unexpected("not a list of CPUs");
        }
        cursor = end;
      }
      if (last < first || last >= bitCount) {
        return std::unexpected("not a list of CPUs");
      }
      for (unsigned long cpu = first; cpu <= last; ++cpu) {
        wanted |= DWORD_PTR{1} << cpu;
      }
      if (*cursor == ',') {
        ++cursor;
      } else if (*cursor != '\0') {
        return std::unexpected("not a list of CPUs");
      }
    }
    if (wanted == 0) {
      return std::unexpected("not a list of CPUs");
    }
    if (!SetProcessCpus(wanted)) {
#if SCFA_PLATFORM_POSIX // EAGAIN: the process has the CPUs, and a thread missing from the list may not have them
      if (errno == EAGAIN) {
        return std::unexpected(
          "the list of this process's threads stayed incomplete, so a thread may not have these CPUs; start it again"
        );
      }
      return std::unexpected(std::string("the system refused these CPUs: ") + std::strerror(errno));
#else
      return std::unexpected("not CPUs this process may run on");
#endif
    }
    // Read back: inside a Windows job with its own CPU limit the call reports success and changes nothing,
    // and on Linux a CPU outside the container's set just drops out.
    DWORD_PTR processMask = 0;
    DWORD_PTR systemMask = 0;
    if (!::GetProcessAffinityMask(::GetCurrentProcess(), &processMask, &systemMask) || processMask != wanted) {
      return std::unexpected("not CPUs this process may run on");
    }
    return {};
  }

  void LockAssignedProcessCpus()
  {
    DWORD_PTR processMask = 0;
    DWORD_PTR systemMask = 0;
    if (::GetProcessAffinityMask(::GetCurrentProcess(), &processMask, &systemMask) && processMask != systemMask) {
      sProcessCpusLocked = true;
    }
  }

  bool ProcessCpusAreLocked() noexcept
  {
    return sProcessCpusLocked;
  }

#if SCFA_PLATFORM_ANDROID // see the header
  namespace
  {
    bool sys_FastCores = false; // on only once a device shows a gain; the ratings are logged either way

    /**
     * The threads that draw and simulate, by PlaceCurrentThread, while they run.
     */
    struct GameThreads
    {
      std::mutex mutex;
      std::set<std::uint32_t> ids;
    };

    [[nodiscard]] GameThreads& Games()
    {
      static GameThreads* const games = new GameThreads(); // never deleted: a thread may end after static teardown
      return *games;
    }

    /**
     * Counts the calling thread among them until it ends: the kernel gives an ended thread's id to a later one.
     */
    void MarkGameThread()
    {
      struct Mark
      {
        std::uint32_t id = platform::posix::CurrentThreadId();
        Mark()
        {
          const std::lock_guard<std::mutex> lock(Games().mutex);
          Games().ids.insert(id);
        }
        ~Mark()
        {
          const std::lock_guard<std::mutex> lock(Games().mutex);
          Games().ids.erase(id);
        }
      };
      static thread_local const Mark mark;
      (void)mark;
    }

    TConVar<bool> gTConVar_sys_FastCores(
      "sys_FastCores",
      "On Android, use the fast cores for drawing and simulation (1) or all cores (0, the default). Checked once "
      "a second.",
      &sys_FastCores
    );

    [[nodiscard]] std::uint64_t ReadFastCores()
    {
      const std::vector<unsigned> speeds = platform::posix::CpuSpeeds();
      std::string rated;
      for (const unsigned speed : speeds) {
        rated += " " + std::to_string(speed);
      }
      const std::uint64_t fast = FastCores(speeds);
      scfa::Logf(
        "ThreadPlacement: the kernel rates this phone's CPUs%s; the fast ones are %#llx (0: nothing to choose)",
        rated.c_str(),
        static_cast<unsigned long long>(fast)
      );
      return fast;
    }
  } // namespace

  void KeepToFastCores()
  {
    using Clock = std::chrono::steady_clock;
    static const std::uint64_t sFast = ReadFastCores();
    static Clock::time_point sNextLook;
    static std::uint64_t sWanted = 0;
    static std::uint64_t sGiven = 0;

    const Clock::time_point now = Clock::now();
    if (sFast == 0 || now < sNextLook) {
      return;
    }
    sNextLook = now + std::chrono::seconds(1);

    constexpr std::uint64_t kEvery = ~std::uint64_t{0};
    if (!sys_FastCores && (sWanted == 0 || sWanted == kEvery)) {
      return; // once restored, leave placement to Android
    }
    // sys_ThreadPlacement's pins name a core per thread, which a once-a-second mask for all of them would undo.
    if (const int mode = ResolvePlacementMode(); mode == 1 || mode == 2) {
      static bool sSaid = false;
      if (sys_FastCores && !sSaid) {
        sSaid = true;
        scfa::Logf("ThreadPlacement: sys_FastCores left off, as sys_ThreadPlacement pins the threads");
      }
      return;
    }
    const std::uint64_t wanted = sys_FastCores ? sFast : kEvery;
    const std::uint64_t found = platform::posix::ThreadCpuMask();
    const bool lost = wanted != sWanted || found != sGiven;
    if (lost) {
      // Refused while Android leaves an app that isn't on the screen slow cores alone. The worker pools size themselves
      // by it, so they start as many threads as the fast cores have room for. When only another thread refused, this
      // one has the cores, and the others are given theirs below.
      if (!SetProcessCpus(wanted) && (platform::posix::ThreadCpuMask() & ~wanted) != 0) {
        sGiven = 0; // retry when Android lets the app use those CPUs again
        return;
      }
    }
    // A thread starts with the cores of the one that starts it, so the others are given all of them back.
    MarkGameThread(); // this one draws, and may not have its role yet
    {
      const std::lock_guard<std::mutex> lock(Games().mutex);
      platform::posix::SetThreadsCpuMasks([&](const std::uint32_t thread) {
        return Games().ids.contains(thread) ? wanted : kEvery;
      });
    }
    if (!lost) {
      return;
    }
    sGiven = platform::posix::ThreadCpuMask();
    if (wanted != sWanted || (found & ~wanted) != 0) {
      scfa::Logf(
        "ThreadPlacement: drawing and the simulation were on CPUs %#llx, now %#llx",
        static_cast<unsigned long long>(found),
        static_cast<unsigned long long>(sGiven)
      );
    }
    sWanted = wanted;
  }
#endif

  bool PreferCoreForPlacement(
    const SPlacementCoreRank& a,
    const SPlacementCoreRank& b
  ) noexcept
  {
    if (a.mNode != b.mNode) {
      return a.mNode < b.mNode;
    }
    if (a.mEfficiencyClass != b.mEfficiencyClass) {
      return a.mEfficiencyClass > b.mEfficiencyClass;
    }
    if (a.mL3CacheBytes != b.mL3CacheBytes) {
      return a.mL3CacheBytes > b.mL3CacheBytes;
    }
    if (a.mL3Domain != b.mL3Domain) {
      return a.mL3Domain < b.mL3Domain;
    }
    const bool aIsCore0 = a.mGroup == 0u && a.mFirstCpu == 0u;
    const bool bIsCore0 = b.mGroup == 0u && b.mFirstCpu == 0u;
    if (aIsCore0 != bIsCore0) {
      return !aIsCore0;
    }
    return false;
  }

  SThreadPlacement PlacementFor(
    const EThreadRole role,
    const unsigned int index
  )
  {
    if (role == EThreadRole::SimCollector) {
      return {.mRole = role};
    }
    const int mode = ResolvePlacementMode();
    if (mode != 1 && mode != 2) {
      return {.mRole = role};
    }
    std::call_once(sPlanOnce, BuildPlan);
    if (!sPlan.mValid) {
      return {.mRole = role};
    }

    SLogicalCpu cpu;
    switch (role) {
    case EThreadRole::Main:
      cpu = sPlan.mMain;
      break;
    case EThreadRole::Sim:
      cpu = sPlan.mSim;
      break;
    case EThreadRole::Issue:
      cpu = sPlan.mIssue;
      break;
    case EThreadRole::SimWorker:
      cpu = WorkerCpu(true, index);
      break;
    case EThreadRole::UserWorker:
      cpu = WorkerCpu(false, index);
      break;
    case EThreadRole::SimCollector:
      break; // returned above
    }
    return {.mRole = role, .mMode = mode, .mGroup = cpu.mGroup, .mNumber = cpu.mNumber};
  }

  void PlaceCurrentThread(
    const SThreadPlacement& placement
  )
  {
    [[maybe_unused]] const EThreadRole role = placement.mRole;
#if SCFA_PLATFORM_ANDROID // KeepToFastCores sets their cores
    if (role != EThreadRole::SimCollector) {
      MarkGameThread();
    }
#endif
#if SCFA_PLATFORM_POSIX
    const bool simulates =
      role == EThreadRole::Sim || role == EThreadRole::SimWorker || role == EThreadRole::SimCollector;
    (void)platform::posix::SetThreadWork(
      simulates ? platform::posix::ThreadWork::Sim : platform::posix::ThreadWork::Frame
    );
    scfa::Logf("Thread %s", platform::posix::ThreadWorkText().c_str());
#endif
    if (placement.mMode == 2) {
      GROUP_AFFINITY affinity{};
      affinity.Group = placement.mGroup;
      affinity.Mask = KAFFINITY{1} << placement.mNumber;
      if (!::SetThreadGroupAffinity(::GetCurrentThread(), &affinity, nullptr)) {
        scfa::Warnf("ThreadPlacement: SetThreadGroupAffinity failed (%lu)", ::GetLastError());
      }
    } else if (placement.mMode == 1) {
      PROCESSOR_NUMBER ideal{};
      ideal.Group = placement.mGroup;
      ideal.Number = placement.mNumber;
      if (!::SetThreadIdealProcessorEx(::GetCurrentThread(), &ideal, nullptr)) {
        scfa::Warnf("ThreadPlacement: SetThreadIdealProcessorEx failed (%lu)", ::GetLastError());
      }
    }
  }

  void PlaceCurrentThread(
    const EThreadRole role,
    const unsigned int index
  )
  {
    PlaceCurrentThread(PlacementFor(role, index));
  }

  void PlaceNetworkThread() noexcept
  {
#if SCFA_PLATFORM_POSIX // the one function every system is asked through
    const bool placed = platform::posix::SetThreadWork(platform::posix::ThreadWork::Frame);
#else // Windows holds the frame and the simulation equal at normal priority
    const bool placed = ::SetThreadPriority(::GetCurrentThread(), THREAD_PRIORITY_NORMAL) != FALSE;
#endif
    static std::atomic<bool> sTold = false; // the reason is the system's rule for this process, so once says it all
    if (!placed && !sTold.exchange(true)) {
      try {
        scfa::Warnf("The system refused a network thread the class of the frame: packets may wait behind other work");
      } catch (...) { // a library's C code called this, and no error may reach it
      }
    }
  }
} // namespace moho

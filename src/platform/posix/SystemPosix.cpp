// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (macOS milestone, #269): platform/posix/SystemPosix.h on
// Linux and on macOS.

#include "platform/posix/SystemPosix.h"
#include "platform/posix/ThreadList.h"

#if SCFA_PLATFORM_POSIX

#include <algorithm>
#include <atomic>
#include <bit>
#include <cerrno>
#include <climits>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <expected>
#include <fstream>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <sys/wait.h>
#include <unistd.h>

#if SCFA_PLATFORM_LINUX // /proc, malloc_usable_size, sched_*affinity, gettid, prctl
#include <malloc.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/syscall.h>

extern "C" char __executable_start; // the GNU linkers' symbol for the image's first byte
#elif SCFA_PLATFORM_MACOS           // Mach, the dyld and malloc zone APIs, getmntinfo, kqueue
#include <CoreFoundation/CoreFoundation.h>
#include <crt_externs.h>
#include <dlfcn.h>
#include <sys/event.h>
#include <mach-o/dyld.h>
#include <mach-o/ldsyms.h>
#include <mach/mach.h>
#include <mach/mach_vm.h>
#include <mach/task_policy.h>
#include <malloc/malloc.h>
#include <pthread/qos.h>
#include <pthread/spawn.h>
#include <spawn.h>
#include <sys/mount.h>
#include <sys/sysctl.h>
#endif

#if SCFA_PLATFORM_MACOS // NSFileManager's trashItem
/**
 * The Objective-C runtime, for the one call in MoveToSystemTrash. Its own headers cannot be included: their BOOL is a
 * bool, and that of our <Windows.h>, which each file of the engine gets (platform/PosixCompat.h), an int.
 * https://developer.apple.com/documentation/objectivec/objective-c_runtime
 */
extern "C" {
void* objc_getClass(const char* name);
void* sel_registerName(const char* name);
void objc_msgSend(); // called through the type of the method
// What the compiler calls for @autoreleasepool.
// https://clang.llvm.org/docs/AutomaticReferenceCounting.html#runtime-support
void* objc_autoreleasePoolPush();
void objc_autoreleasePoolPop(void* pool);
}
#endif

namespace platform::posix
{
#if SCFA_PLATFORM_LINUX // the /proc file system and the Linux scheduler calls
  namespace
  {
    /**
     * A CPU list file ("0-3,8-11") as a mask; nothing when it can't be read.
     */
    [[nodiscard]] std::optional<std::uint64_t> ReadCpuList(
      const char* const path
    )
    {
      std::ifstream file(path);
      std::string list;
      if (!file || !std::getline(file, list)) {
        return std::nullopt;
      }
      std::uint64_t mask = 0;
      const char* cursor = list.c_str();
      while (*cursor != '\0') {
        char* end = nullptr;
        const unsigned long first = std::strtoul(cursor, &end, 10);
        if (end == cursor) {
          break;
        }
        unsigned long last = first;
        cursor = end;
        if (*cursor == '-') {
          last = std::strtoul(cursor + 1, &end, 10);
          cursor = end;
        }
        for (unsigned long cpu = first; cpu <= last && cpu < 64; ++cpu) {
          mask |= 1ull << cpu;
        }
        if (*cursor != ',') {
          break;
        }
        ++cursor;
      }
      return mask;
    }

    /**
     * A CPU list file as a mask; 0 when it can't be read.
     */
    [[nodiscard]] std::uint64_t ReadCpuListFile(
      const char* const path
    )
    {
      return ReadCpuList(path).value_or(0);
    }

    [[nodiscard]] std::uint64_t MaskOf(
      const cpu_set_t& set
    ) noexcept
    {
      std::uint64_t mask = 0;
      for (unsigned cpu = 0; cpu < 64; ++cpu) {
        if (CPU_ISSET(cpu, &set)) {
          mask |= 1ull << cpu;
        }
      }
      return mask;
    }

    [[nodiscard]] cpu_set_t SetOf(
      const std::uint64_t mask
    ) noexcept
    {
      cpu_set_t set;
      CPU_ZERO(&set);
      for (unsigned cpu = 0; cpu < 64; ++cpu) {
        if ((mask & (1ull << cpu)) != 0) {
          CPU_SET(cpu, &set);
        }
      }
      return set;
    }

    [[nodiscard]] cpu_set_t SetOfThread(
      const pid_t thread
    ) noexcept
    {
      cpu_set_t set;
      CPU_ZERO(&set);
      (void)::sched_getaffinity(thread, sizeof(set), &set); // empty when the thread has ended
      return set;
    }

    [[nodiscard]] bool GiveSet(
      const pid_t thread,
      const cpu_set_t& set
    ) noexcept
    {
      return ::sched_setaffinity(thread, sizeof(set), &set) == 0;
    }

    /**
     * The set of a thread, or the system's errno when it could not be read (`ESRCH` when it has ended).
     */
    [[nodiscard]] std::expected<cpu_set_t, int> ReadSetOfThread(
      const pid_t thread
    ) noexcept
    {
      cpu_set_t set;
      CPU_ZERO(&set);
      if (::sched_getaffinity(thread, sizeof(set), &set) != 0) {
        return std::unexpected(errno == 0 ? EIO : errno);
      }
      return set;
    }

    /**
     * Gives a thread a set, or the system's errno when it refused it (`ESRCH` when it has ended).
     */
    [[nodiscard]] std::expected<void, int> GiveSetToThread(
      const pid_t thread,
      const cpu_set_t& set
    ) noexcept
    {
      if (::sched_setaffinity(thread, sizeof(set), &set) != 0) {
        return std::unexpected(errno == 0 ? EIO : errno);
      }
      return {};
    }

    /**
     * Rounds of giving the process's set to every thread in one SetProcessCpuMask call, all rounds together.
     */
    constexpr std::size_t kThreadAssignmentRounds = 1000;

    /**
     * The process's CPU set, which Linux doesn't have: it keeps one for each thread, and a thread starts with a copy
     * of its creator's.
     */
    struct ProcessSet
    {
      std::mutex mutex;                      ///< held while threads are given a set, the process's or their own
      cpu_set_t recorded = SetOfThread(0);   ///< what the process started with or SetProcessCpuMask gave it
      std::atomic<std::uint32_t> begun{1};   ///< counts the times someone began to give it to every thread
      std::atomic<std::uint32_t> given{1};   ///< the number in `begun` of the last time every thread had it
      std::atomic<std::uint32_t> eachOwn{0}; ///< `given` when SetThreadsCpuMasks last gave threads sets of their own
    };

    [[nodiscard]] ProcessSet& Process() noexcept
    {
      static ProcessSet* const process = new ProcessSet(); // never deleted: threads outlive static teardown
      return *process;
    }
    /**
     * Read before main starts, when the only thread has the process's set.
     */
    [[maybe_unused]] const bool sProcessSetRead = (static_cast<void>(Process()), true);

    /**
     * `ProcessSet::given` when the calling thread was last given a set of its own; the process's next set ends it.
     */
    thread_local std::uint32_t tOwnSet = 0;

    /**
     * The process's set as the kernel has it now, so a set changed from outside (a container's, `taskset -a`) is seen:
     * the calling thread's, unless it has one of its own. Then it is the recorded one.
     */
    [[nodiscard]] cpu_set_t CurrentProcessSet() noexcept
    {
      ProcessSet& process = Process();
      const std::uint32_t given = process.given.load(std::memory_order_acquire);
      if (tOwnSet != given && process.eachOwn.load(std::memory_order_acquire) != given) {
        return SetOfThread(0);
      }
      const std::lock_guard<std::mutex> lock(process.mutex);
      return process.recorded;
    }

  } // namespace

  std::uint32_t CurrentThreadId() noexcept
  {
    return static_cast<std::uint32_t>(::syscall(SYS_gettid));
  }

  bool ThreadExists(
    const std::uint32_t threadId
  ) noexcept
  {
    char taskPath[64]{};
    std::snprintf(taskPath, sizeof(taskPath), "/proc/self/task/%u", static_cast<unsigned>(threadId));
    return ::access(taskPath, F_OK) == 0;
  }

  std::size_t ReadArguments(
    char* const out,
    const std::size_t capacity
  ) noexcept
  {
    const int fd = ::open("/proc/self/cmdline", O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
      return 0;
    }
    const ssize_t got = ::read(fd, out, capacity);
    (void)::close(fd);
    return got > 0 ? static_cast<std::size_t>(got) : 0;
  }

  std::size_t AllocationSize(
    const void* const block
  ) noexcept
  {
    return ::malloc_usable_size(const_cast<void*>(block));
  }

  CpuMasks ReportedCpuMasks(
    const std::uint64_t recorded,
    const std::optional<std::uint64_t> online
  ) noexcept
  {
    if (!online) {
      return {recorded, recorded};
    }
    return {recorded & *online, *online};
  }

  CpuMasks CpuMasksFromOnlineList(
    const char* const onlineList
  ) noexcept
  {
    return ReportedCpuMasks(MaskOf(CurrentProcessSet()), ReadCpuList(onlineList));
  }

  CpuMasks CurrentCpuMasks() noexcept
  {
    // Read at every call, so a CPU that goes offline or comes online is seen. The worker pools ask through
    // CCpuBudget at most every 100 ms; only /nocpucountcache makes them ask at every dispatch (#633).
    return CpuMasksFromOnlineList("/sys/devices/system/cpu/online");
  }

  unsigned ProcessCpuCount() noexcept
  {
    const cpu_set_t set = CurrentProcessSet();
    // The kernel leaves offline CPUs out of a thread's set; the recorded one may still hold them, and above CPU 63
    // keeps them.
    const std::uint64_t mask = MaskOf(set);
    const std::uint64_t offline = mask & ~ReportedCpuMasks(mask, ReadCpuList("/sys/devices/system/cpu/online")).process;
    return static_cast<unsigned>(CPU_COUNT(&set) - std::popcount(offline));
  }

  bool SetProcessCpuMask(
    const std::uint64_t mask
  ) noexcept
  {
    ProcessSet& process = Process();
    const std::lock_guard<std::mutex> lock(process.mutex);
    // The calling thread first: the kernel refuses here what it would refuse for the others, and nothing has changed.
    if (!GiveSet(0, SetOf(mask))) {
      return false;
    }
    // What the kernel kept: a CPU outside the container's set drops out.
    const auto recorded = ReadSetOfThread(0);
    if (!recorded) {
      errno = EAGAIN; // the process has a set, but which one could not be read
      return false;
    }
    process.recorded = *recorded;
    process.begun.fetch_add(1, std::memory_order_seq_cst);
    // From here a thread that starts takes the new set itself, and waits for the lock before it runs (TakeProcessCpus).
    // Only a thread that a shared library started does not, so the set is given round by round until two rounds
    // in a row whose lists were whole gave nothing (GiveSetToAllThreads).
    const auto same = [](const cpu_set_t& first, const cpu_set_t& second) noexcept {
      return CPU_EQUAL(&first, &second) != 0;
    };
    const auto within = [](const cpu_set_t& set, const cpu_set_t& target) noexcept {
      cpu_set_t both;
      CPU_AND(&both, &set, &target);
      return CPU_EQUAL(&both, &set) != 0;
    };
    const auto outcome = GiveSetToAllThreads<pid_t>(ProcessThreadCount, [] {
      return ReadProcessThreadIds();
    }, ReadSetOfThread, GiveSetToThread, same, within, process.recorded, kThreadAssignmentRounds);
    if (!outcome) {
      // A living thread's refusal keeps its error; a giving that stayed unproven is EAGAIN, and the same call
      // again is right then. `given` counts only a giving that held for every thread: counted up here, a
      // thread started later would keep its creator's set instead of taking `recorded` (TakeProcessCpus), and
      // a thread with CPUs of its own would pass them for the process's (CurrentProcessSet).
      errno = outcome.error().threadRefused ? outcome.error().error : EAGAIN;
      return false;
    }
    // The number of this giving, also after failed ones: a thread started from now on has nothing to take.
    process.given.store(process.begun.load(std::memory_order_relaxed), std::memory_order_release);
    return true;
  }

  std::uint32_t CpusForNewThread() noexcept
  {
    const std::uint32_t given = Process().given.load(std::memory_order_seq_cst);
    return tOwnSet == given ? 0 : given;
  }

  void TakeProcessCpus(
    const std::uint32_t atCreation
  ) noexcept
  {
    ProcessSet& process = Process();
    if (process.begun.load(std::memory_order_seq_cst) == atCreation) {
      return;
    }
    // Under the lock, or a set given to the threads meanwhile would be replaced by the older one.
    const std::lock_guard<std::mutex> lock(process.mutex);
    (void)GiveSet(0, process.recorded);
  }

  std::uint64_t SetThreadCpuMask(
    const std::uint64_t mask
  ) noexcept
  {
    // sched_*affinity on pid 0 is the calling thread's mask, as pthread_*affinity_np on
    // pthread_self(), which bionic declares from API level 36 only (Android port). Under the lock, or a set that the
    // process is given meanwhile would leave this thread its own CPUs, and nobody would know.
    ProcessSet& process = Process();
    const std::lock_guard<std::mutex> lock(process.mutex);
    const std::uint64_t previous = MaskOf(SetOfThread(0));
    if (!GiveSet(0, SetOf(mask))) {
      return 0;
    }
    tOwnSet = process.given.load(std::memory_order_relaxed);
    return previous != 0 ? previous : 1u;
  }

  std::uint64_t ThreadCpuMask() noexcept
  {
    return MaskOf(SetOfThread(0));
  }

  void SetThreadsCpuMasks(
    const std::function<std::uint64_t(std::uint32_t)>& maskOf
  )
  {
    std::vector<std::pair<pid_t, cpu_set_t>> sets; // asked for before the lock, which no caller's code runs under
    // One plain reading: a thread missing here gets its set at the next call, a second later.
    const auto listed = platform::posix::ReadProcessThreadIds();
    if (listed) {
      for (const pid_t thread : *listed) {
        sets.emplace_back(thread, SetOf(maskOf(static_cast<std::uint32_t>(thread))));
      }
    }
    ProcessSet& process = Process();
    const std::lock_guard<std::mutex> lock(process.mutex);
    // Not stored when no list could be read: nothing was given, and `CurrentProcessSet` would then report
    // the recorded set for a thread whose own set it should return.
    if (listed) {
      process.eachOwn.store(process.given.load(std::memory_order_relaxed), std::memory_order_release);
    }
    for (const auto& [thread, set] : sets) {
      (void)GiveSet(thread, set); // refused for one that has just ended
    }
  }

  std::vector<unsigned> CpuSpeeds(
    const std::string& cpus
  )
  {
    std::vector<unsigned> speeds;
    while (true) {
      std::ifstream file(cpus + "/cpu" + std::to_string(speeds.size()) + "/cpu_capacity");
      unsigned speed = 0;
      if (!(file >> speed)) {
        return speeds;
      }
      speeds.push_back(speed);
    }
  }

  std::vector<std::uint64_t> CoreCpuMasks()
  {
    std::vector<std::uint64_t> cores;
    const std::uint64_t online = ReadCpuListFile("/sys/devices/system/cpu/online");
    std::uint64_t seen = 0;
    for (unsigned cpu = 0; cpu < 64; ++cpu) {
      const std::uint64_t bit = 1ull << cpu;
      if ((online & bit) == 0 || (seen & bit) != 0) {
        continue;
      }
      const std::string path = "/sys/devices/system/cpu/cpu" + std::to_string(cpu) + "/topology/thread_siblings_list";
      const std::uint64_t siblings = ReadCpuListFile(path.c_str());
      const std::uint64_t core = (siblings != 0 ? siblings : bit) & online;
      seen |= core;
      cores.push_back(core);
    }
    return cores;
  }

  std::vector<std::uint64_t> NumaNodeCpuMasks()
  {
    std::vector<std::uint64_t> nodes(64);
    for (unsigned node = 0; node < 64; ++node) {
      const std::string path = "/sys/devices/system/node/node" + std::to_string(node) + "/cpulist";
      nodes[node] = ReadCpuListFile(path.c_str());
    }
    return nodes;
  }

  unsigned CurrentProcessorNumber() noexcept
  {
    const int cpu = ::sched_getcpu();
    return cpu >= 0 ? static_cast<unsigned>(cpu) : 0u;
  }

  std::optional<MemoryRegion> FindMemoryRegion(
    const std::uintptr_t address
  ) noexcept
  {
    std::ifstream maps("/proc/self/maps");
    std::string line;
    while (std::getline(maps, line)) {
      unsigned long begin = 0;
      unsigned long end = 0;
      char permissions[5] = {};
      if (std::sscanf(line.c_str(), "%lx-%lx %4s", &begin, &end, permissions) != 3) {
        continue;
      }
      if (address < begin || address >= end) {
        continue;
      }
      return MemoryRegion{
        .begin = begin,
        .end = end,
        .readable = permissions[0] == 'r',
        .writable = permissions[1] == 'w',
        .isPrivate = permissions[3] == 'p',
      };
    }
    return std::nullopt;
  }

  void* ExecutableImageBase() noexcept
  {
    return &__executable_start;
  }

#if SCFA_PLATFORM_ANDROID // the client's program path (SetExecutablePath); empty in an executable such as headless
  namespace
  {
    std::string gExecutablePath;
  } // namespace

  void SetExecutablePath(
    std::string path
  )
  {
    gExecutablePath = std::move(path);
  }
#endif

  std::size_t ReadExecutablePath(
    char* const out,
    const std::size_t bytes
  ) noexcept
  {
#if SCFA_PLATFORM_ANDROID // in the client's process /proc/self/exe is the app runtime, app_process64
    if (!gExecutablePath.empty()) {
      const std::size_t length = std::min(gExecutablePath.size(), bytes - 1);
      std::memcpy(out, gExecutablePath.data(), length);
      out[length] = '\0';
      return length;
    }
#endif
    const ssize_t length = ::readlink("/proc/self/exe", out, bytes - 1);
    out[length > 0 ? length : 0] = '\0';
    return length > 0 ? static_cast<std::size_t>(length) : 0u;
  }

  std::string ExecutablePath()
  {
    char path[4096];
    return std::string(path, ReadExecutablePath(path, sizeof(path)));
  }

  std::vector<std::string> MountPoints()
  {
    std::vector<std::string> points;
    std::ifstream table("/proc/self/mountinfo");
    for (std::string line; std::getline(table, line);) {
      // "<id> <parent> <major:minor> <root> <mount point> ...", spaces in it as \040.
      std::size_t at = 0;
      for (int field = 0; field < 4 && at != std::string::npos; ++field) {
        at = line.find(' ', at);
        if (at != std::string::npos) {
          ++at;
        }
      }
      if (at == std::string::npos) {
        continue;
      }
      const std::size_t end = line.find(' ', at);
      const std::string escaped = line.substr(at, end == std::string::npos ? std::string::npos : end - at);
      std::string point;
      for (std::size_t k = 0; k < escaped.size(); ++k) {
        if (
          escaped[k] == '\\' && k + 3 < escaped.size() && escaped[k + 1] >= '0' && escaped[k + 1] <= '3' &&
          escaped[k + 2] >= '0' && escaped[k + 2] <= '7' && escaped[k + 3] >= '0' && escaped[k + 3] <= '7'
        ) {
          point.push_back(
            static_cast<char>((escaped[k + 1] - '0') * 64 + (escaped[k + 2] - '0') * 8 + (escaped[k + 3] - '0'))
          );
          k += 3;
        } else {
          point.push_back(escaped[k]);
        }
      }
      points.push_back(std::move(point));
    }
    return points;
  }

  char** Environment() noexcept
  {
    return environ;
  }

  std::error_code ExitWithParent(
    const int parent
  ) noexcept
  {
    if (::prctl(PR_SET_PDEATHSIG, SIGKILL) != 0) {
      return {errno, std::generic_category()};
    }
    if (::getppid() != parent) {
      ::_exit(0); // the parent ended before the signal was armed
    }
    return {};
  }
#elif SCFA_PLATFORM_MACOS // Mach threads and VM regions, dyld, the malloc zone, BSD mount table
  namespace
  {
    /**
     * A mask of the first `count` CPUs.
     */
    [[nodiscard]] constexpr std::uint64_t FirstCpus(
      const unsigned count
    ) noexcept
    {
      return count >= 64 ? ~0ull : (1ull << count) - 1;
    }

    /**
     * The number of logical CPUs.
     */
    [[nodiscard]] unsigned LogicalCpus() noexcept
    {
      int count = 0;
      std::size_t size = sizeof(count);
      if (::sysctlbyname("hw.logicalcpu", &count, &size, nullptr, 0) != 0 || count <= 0) {
        return 1;
      }
      return static_cast<unsigned>(count);
    }

    /**
     * What SetProcessCpuMask and SetThreadCpuMask were last given (macOS has no affinity to apply).
     */
    std::atomic<std::uint64_t> sProcessMask{0};
    thread_local std::uint64_t tThreadMask = 0;

    /**
     * Every CPU, read at every call.
     */
    [[nodiscard]] std::uint64_t OnlineCpuMask() noexcept
    {
      return FirstCpus(LogicalCpus());
    }

    /**
     * The CPUs of `online` the process was given, or all of them.
     */
    [[nodiscard]] std::uint64_t ProcessCpuMask(
      const std::uint64_t online
    ) noexcept
    {
      const std::uint64_t given = sProcessMask.load(std::memory_order_relaxed) & online;
      return given != 0 ? given : online;
    }
  } // namespace

  std::uint32_t CurrentThreadId() noexcept
  {
    std::uint64_t id = 0;
    (void)::pthread_threadid_np(nullptr, &id);
    return static_cast<std::uint32_t>(id);
  }

  bool ThreadExists(
    const std::uint32_t threadId
  ) noexcept
  {
    thread_act_array_t threads = nullptr;
    mach_msg_type_number_t count = 0;
    if (::task_threads(::mach_task_self(), &threads, &count) != KERN_SUCCESS) {
      return false;
    }
    bool found = false;
    for (mach_msg_type_number_t i = 0; i < count; ++i) {
      thread_identifier_info_data_t info{};
      mach_msg_type_number_t infoCount = THREAD_IDENTIFIER_INFO_COUNT;
      if (
        !found &&
        ::thread_info(threads[i], THREAD_IDENTIFIER_INFO, reinterpret_cast<thread_info_t>(&info), &infoCount) ==
          KERN_SUCCESS &&
        static_cast<std::uint32_t>(info.thread_id) == threadId
      ) {
        found = true;
      }
      (void)::mach_port_deallocate(::mach_task_self(), threads[i]);
    }
    (void)::vm_deallocate(::mach_task_self(), reinterpret_cast<vm_address_t>(threads), count * sizeof(thread_act_t));
    return found;
  }

  std::size_t ReadArguments(
    char* const out,
    const std::size_t capacity
  ) noexcept
  {
    const int argc = *::_NSGetArgc();
    char** const argv = *::_NSGetArgv();
    std::size_t written = 0;
    for (int i = 0; i < argc && argv[i] != nullptr; ++i) {
      const std::size_t length = std::strlen(argv[i]) + 1;
      if (written + length > capacity) {
        break;
      }
      std::memcpy(out + written, argv[i], length);
      written += length;
    }
    return written;
  }

  std::size_t AllocationSize(
    const void* const block
  ) noexcept
  {
    return ::malloc_size(block);
  }

  CpuMasks CurrentCpuMasks() noexcept
  {
    const std::uint64_t online = OnlineCpuMask();
    return {ProcessCpuMask(online), online};
  }

  bool SetProcessCpuMask(
    const std::uint64_t mask
  ) noexcept
  {
    const std::uint64_t wanted = mask & OnlineCpuMask();
    if (wanted == 0) {
      errno = EINVAL; // as Linux refuses it; the process keeps the set it has
      return false;
    }
    sProcessMask.store(wanted, std::memory_order_relaxed);
    return true;
  }

  unsigned ProcessCpuCount() noexcept
  {
    return static_cast<unsigned>(std::popcount(CurrentCpuMasks().process));
  }

  std::uint64_t SetThreadCpuMask(
    const std::uint64_t mask
  ) noexcept
  {
    const std::uint64_t previous = tThreadMask != 0 ? tThreadMask : ProcessCpuMask(OnlineCpuMask());
    tThreadMask = mask;
    return previous;
  }

  std::vector<std::uint64_t> CoreCpuMasks()
  {
    // Apple silicon has no SMT: every logical CPU is a core of its own.
    std::vector<std::uint64_t> cores;
    for (unsigned cpu = 0; cpu < std::min(LogicalCpus(), 64u); ++cpu) {
      cores.push_back(1ull << cpu);
    }
    return cores;
  }

  std::vector<std::uint64_t> NumaNodeCpuMasks()
  {
    return {OnlineCpuMask()};
  }

  unsigned CurrentProcessorNumber() noexcept
  {
    return 0;
  }

  std::optional<MemoryRegion> FindMemoryRegion(
    const std::uintptr_t address
  ) noexcept
  {
    mach_vm_address_t begin = address;
    mach_vm_size_t size = 0;
    vm_region_basic_info_data_64_t info{};
    mach_msg_type_number_t infoCount = VM_REGION_BASIC_INFO_COUNT_64;
    mach_port_t object = MACH_PORT_NULL;
    const kern_return_t result = ::mach_vm_region(
      ::mach_task_self(),
      &begin,
      &size,
      VM_REGION_BASIC_INFO_64,
      reinterpret_cast<vm_region_info_t>(&info),
      &infoCount,
      &object
    );
    if (result != KERN_SUCCESS || begin > address) {
      return std::nullopt; // the next region starts above `address`: nothing is mapped there
    }
    return MemoryRegion{
      .begin = static_cast<std::uintptr_t>(begin),
      .end = static_cast<std::uintptr_t>(begin + size),
      .readable = (info.protection & VM_PROT_READ) != 0,
      .writable = (info.protection & VM_PROT_WRITE) != 0,
      .isPrivate = info.shared == 0,
    };
  }

  void* ExecutableImageBase() noexcept
  {
    return const_cast<mach_header_64*>(&_mh_execute_header);
  }

  std::size_t ReadExecutablePath(
    char* const out,
    const std::size_t bytes
  ) noexcept
  {
    char path[4096];
    std::uint32_t size = sizeof(path);
    if (::_NSGetExecutablePath(path, &size) != 0) {
      out[0] = '\0';
      return 0u;
    }
    char resolved[PATH_MAX]; // where realpath puts its answer: it allocates one only when given none
    const int length = std::snprintf(out, bytes, "%s", ::realpath(path, resolved) != nullptr ? resolved : path);
    return std::min(static_cast<std::size_t>(std::max(length, 0)), bytes - 1);
  }

  std::string ExecutablePath()
  {
    char path[4096];
    return std::string(path, ReadExecutablePath(path, sizeof(path)));
  }

  const std::string& VulkanLibrary()
  {
    static const std::string chosen = []() -> std::string {
      std::string beside = ExecutablePath();
      beside.resize(beside.rfind('/') + 1);
      beside += "libMoltenVK.dylib";
      const char* const loader = "libvulkan.1.dylib";
      for (const char* const name : {beside.c_str(), loader}) {
        void* const library = ::dlopen(name, RTLD_NOW | RTLD_LOCAL);
        if (library == nullptr) {
          continue;
        }
        // Its file is asked for, because dlopen may have taken one of the same name from DYLD_LIBRARY_PATH, and SDL
        // refuses a path where there is no file.
        Dl_info file{};
        if (::dladdr(::dlsym(library, "vkGetInstanceProcAddr"), &file) != 0) {
          return file.dli_fname; // it stays open, as those who ask load it next
        }
        ::dlclose(library);
      }
      return loader;
    }();
    return chosen;
  }

  std::vector<std::string> MountPoints()
  {
    std::vector<std::string> points;
    struct statfs* mounts = nullptr;
    const int count = ::getmntinfo(&mounts, MNT_NOWAIT);
    for (int i = 0; i < count; ++i) {
      points.emplace_back(mounts[i].f_mntonname);
    }
    return points;
  }

  char** Environment() noexcept
  {
    return *::_NSGetEnviron();
  }

  std::error_code ExitWithParent(
    const int parent
  ) noexcept
  {
    return ExitWithParent(
      parent,
      [](pthread_t* const thread, const pthread_attr_t* const how, void* (*const run)(void*), void* const with) {
      return ::pthread_create(thread, how, run, with);
    }
    );
  }

  std::error_code ExitWithParent(
    const int parent,
    int (*const startThread)(pthread_t*, const pthread_attr_t*, void* (*)(void*), void*)
  ) noexcept
  {
    const int queue = ::kqueue();
    if (queue < 0) {
      return {errno, std::generic_category()};
    }
    struct kevent watch{};
    EV_SET(&watch, static_cast<uintptr_t>(parent), EVFILT_PROC, EV_ADD | EV_ONESHOT, NOTE_EXIT, 0, nullptr);
    int refused = ::kevent(queue, &watch, 1, nullptr, 0, nullptr) == 0 ? 0 : errno;
    // ESRCH: the parent is gone already. Checked after arming, so an exit between the two isn't missed.
    if (refused == ESRCH || ::getppid() != parent) {
      ::_exit(0);
    }
    pthread_t watcher{};
    if (refused == 0) {
      refused = startThread(&watcher, nullptr, [](void* const context) -> void* {
        struct kevent fired{};
        while (::kevent(static_cast<int>(reinterpret_cast<std::intptr_t>(context)), nullptr, 0, &fired, 1, nullptr) <
               0) {}
        ::_exit(0);
      }, reinterpret_cast<void*>(static_cast<std::intptr_t>(queue)));
    }
    if (refused != 0) {
      (void)::close(queue);
      return {refused, std::generic_category()};
    }
    (void)::pthread_detach(watcher);
    return {};
  }

  std::string MoveToSystemTrash(
    const std::string& path
  )
  {
    // Foundation has this in Objective-C only. These calls are the ones that its compiler makes of
    // [[NSFileManager defaultManager] trashItemAtURL:url resultingItemURL:&trashed error:nil].
    const auto* const bytes = reinterpret_cast<const UInt8*>(path.data());
    const CFURLRef url =
      ::CFURLCreateFromFileSystemRepresentation(nullptr, bytes, static_cast<CFIndex>(path.size()), false);
    if (url == nullptr) {
      return {};
    }
    std::string to;
    void* const pool = objc_autoreleasePoolPush(); // `trashed` lives until it is popped
    void* const manager = reinterpret_cast<void* (*)(void*, void*)>(objc_msgSend)(
      ::objc_getClass("NSFileManager"), ::sel_registerName("defaultManager")
    );
    CFURLRef trashed = nullptr;
    const bool moved = reinterpret_cast<bool (*)(void*, void*, CFURLRef, CFURLRef*, void*)>(objc_msgSend)(
      manager, ::sel_registerName("trashItemAtURL:resultingItemURL:error:"), url, &trashed, nullptr
    );
    if (moved) {
      UInt8 place[PATH_MAX];
      const bool told = trashed != nullptr && ::CFURLGetFileSystemRepresentation(trashed, true, place, sizeof(place));
      to = told ? reinterpret_cast<const char*>(place) : path;
    }
    objc_autoreleasePoolPop(pool);
    ::CFRelease(url);
    return to;
  }
#endif

  namespace
  {
    /**
     * The calling thread's name, kept here as Linux cuts one after 15 characters.
     */
    thread_local char tThreadName[64] = "";
  } // namespace

#if SCFA_PLATFORM_MACOS // the role of a process
  bool TakeApplicationRole() noexcept
  {
    task_category_policy_data_t policy{};
    mach_msg_type_number_t count = TASK_CATEGORY_POLICY_COUNT;
    boolean_t isDefault = FALSE;
    if (
      ::task_policy_get(
        ::mach_task_self(), TASK_CATEGORY_POLICY, reinterpret_cast<task_policy_t>(&policy), &count, &isDefault
      ) != KERN_SUCCESS
    ) {
      return false;
    }
    if (policy.role != TASK_UNSPECIFIED) {
      return true;
    }
    policy.role = TASK_DEFAULT_APPLICATION;
    return ::task_policy_set(
             ::mach_task_self(), TASK_CATEGORY_POLICY, reinterpret_cast<task_policy_t>(&policy), count
           ) == KERN_SUCCESS;
  }
#endif

  void SetThreadName(
    const char* const name
  ) noexcept
  {
    std::snprintf(tThreadName, sizeof(tThreadName), "%s", name);
#if SCFA_PLATFORM_MACOS // names the calling thread alone
    (void)::pthread_setname_np(tThreadName);
#else
    if (::gettid() != ::getpid()) { // the first thread's name is the program's, by which others look for it
      char cut[16];
      std::snprintf(cut, sizeof(cut), "%s", name);
      (void)::pthread_setname_np(::pthread_self(), cut);
    }
#endif
  }

  bool SetThreadWork(
    const ThreadWork work
  ) noexcept
  {
    const int urgency = kThreadWorkUrgency[static_cast<int>(work)];
#if SCFA_PLATFORM_MACOS // quality-of-service classes
    const qos_class_t asked = urgency == 0 ? QOS_CLASS_DEFAULT : QOS_CLASS_USER_INTERACTIVE;
    return ::pthread_set_qos_class_self_np(asked, 0) == 0;
#else
    // Only what was set here is taken back: a program may be started as a batch job on purpose (`chrt --batch`).
    // The process's start policy is asked once, at the first call in the process, and kept apart from this
    // thread's: a thread starts with its creator's policy, so a child of a lowered thread is batch at its
    // first call though nothing here lowered it. When the process did not start batch, that inherited batch
    // is this function's to take back; when it did, the batch stays the baseline and a Frame ask leaves it.
    // Invariant: a thread that LoaderLift raises must not call this while it is lifted. The lift restores SCHED_BATCH
    // behind this flag's back, so a Frame ask made while lifted would leave the flag saying SCHED_OTHER while the
    // thread is put back to SCHED_BATCH. No current thread does both: recorded loaders (LoaderId::Current) set
    // their priority once at their entry, and frame and simulation threads ask once at theirs.
    static std::atomic<int> sStartsBatch{-1}; // the process's policy at its first call here: 1 batch, 0 not
    int startsBatch = sStartsBatch.load(std::memory_order_relaxed);
    if (startsBatch < 0) {
      const int now = ::sched_getscheduler(0) == SCHED_BATCH ? 1 : 0;
      if (sStartsBatch.compare_exchange_strong(startsBatch, now)) {
        startsBatch = now;
      } // lost the race: startsBatch now holds the winner's value
    }
    thread_local int batch = -1; // -1: not asked yet; 1: batch of ours (set here, or inherited from a lowered creator)
    if (batch < 0) {
      batch = ::sched_getscheduler(0) == SCHED_BATCH && startsBatch == 0 ? 1 : 0;
    }
    if (urgency != 0 && batch == 0) {
      return true;
    }
    const sched_param none{};
    if (::sched_setscheduler(0, urgency == 0 ? SCHED_BATCH : SCHED_OTHER, &none) != 0) {
      return false;
    }
    batch = urgency == 0 ? 1 : 0;
    return true;
#endif
  }

  namespace
  {
    /**
     * What a child of StartBehind ends with when its program did not start, as a shell's 126 and 127.
     */
    constexpr int kNotLowered = 125;
    constexpr int kNoFolder = 126;
    constexpr int kNoProgram = 127;
  } // namespace

  std::optional<End> EndOf(
    const pid_t child
  )
  {
    int status = 0;
    const pid_t ended = ::waitpid(child, &status, WNOHANG);
    if (ended == 0) {
      return std::nullopt;
    }
    if (ended < 0 || status == 0) { // below 0: the system took it away without a word, as when SIGCHLD is ignored
      return End{};
    }
    if (WIFSIGNALED(status)) {
      return End{.what = "it was ended by signal " + std::to_string(WTERMSIG(status))};
    }
    switch (WEXITSTATUS(status)) {
    case kNotLowered:
      return End{.began = false, .what = "it did not start: the system refused it a lower priority"};
    case kNoFolder:
      return End{.began = false, .what = "it did not start: its folder could not be opened"};
    case kNoProgram:
      return End{.began = false, .what = "it did not start: the program could not be run"};
    default:
      return End{.what = "it ended with status " + std::to_string(WEXITSTATUS(status))};
    }
  }

  std::expected<pid_t, std::string> StartBehind(
    const std::string& program,
    const std::vector<std::string>& arguments,
    const std::string& folder
  )
  {
    std::vector<char*> argv;
    for (const std::string& argument : arguments) {
      argv.push_back(const_cast<char*>(argument.c_str()));
    }
    argv.push_back(nullptr);
    pid_t child = -1;
#if SCFA_PLATFORM_MACOS // posix_spawnattr_set_qos_class_np; a thread's class would outrank a nice value
    posix_spawnattr_t attributes;
    int error = ::posix_spawnattr_init(&attributes);
    if (error == 0) {
      posix_spawn_file_actions_t actions;
      error = ::posix_spawn_file_actions_init(&actions);
      if (error == 0) {
        error = ::posix_spawnattr_set_qos_class_np(&attributes, QOS_CLASS_UTILITY);
        if (error == 0 && !folder.empty()) {
          error = ::posix_spawn_file_actions_addchdir_np(&actions, folder.c_str());
        }
        if (error == 0) {
          error = ::posix_spawn(&child, program.c_str(), &actions, &attributes, argv.data(), *_NSGetEnviron());
        }
        (void)::posix_spawn_file_actions_destroy(&actions);
      }
      (void)::posix_spawnattr_destroy(&attributes);
    }
#else
    child = ::fork();
    if (child == 0) { // only calls that are safe after a fork: another thread may have held any lock
      errno = 0;
      (void)::nice(10); // a step down from this program's own value; -1 is also a value, so errno tells a refusal
      if (errno != 0) {
        ::_exit(kNotLowered);
      }
      if (!folder.empty() && ::chdir(folder.c_str()) != 0) {
        ::_exit(kNoFolder);
      }
      ::execv(program.c_str(), argv.data());
      ::_exit(kNoProgram);
    }
    const int error = child < 0 ? errno : 0; // the child's own reasons come with its end (EndOf): nobody waits for it
#endif
    if (error != 0) {
      return std::unexpected("couldn't start " + program + " (" + std::strerror(error) + ")");
    }
    return child;
  }

  std::string ThreadWorkText()
  {
#if SCFA_PLATFORM_MACOS // quality-of-service classes
    const qos_class_t has = ::qos_class_self();
    const char* const shown = has == QOS_CLASS_USER_INTERACTIVE ? "class user interactive"
      : has == QOS_CLASS_USER_INITIATED                         ? "class user initiated"
      : has == QOS_CLASS_DEFAULT                                ? "class default"
                                                                : "a lower class";
#else
    char shown[32];
    std::snprintf(
      shown,
      sizeof(shown),
      "%snice %d",
      ::sched_getscheduler(0) == SCHED_BATCH ? "batch, " : "",
      ::getpriority(PRIO_PROCESS, static_cast<id_t>(::gettid()))
    );
#endif
    return std::string(tThreadName[0] != '\0' ? tThreadName : "without a name") + ": " + shown;
  }
} // namespace platform::posix

#endif // SCFA_PLATFORM_POSIX

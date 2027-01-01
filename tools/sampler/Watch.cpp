// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "Watch.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <format>
#include <memory>
#include <optional>
#include <random>
#include <thread>
#include <unordered_map>
#include <utility>

// clang-format off
#include <windows.h>
#include <dbghelp.h>
#include <processsnapshot.h>
#include <timeapi.h>
#include <tlhelp32.h>
// clang-format on

namespace scfa::sampler
{
  namespace
  {
    using Clock = std::chrono::steady_clock; // one that nobody sets, or a game that is gone would be watched on

    constexpr std::size_t kMostThreads = 6;
    constexpr std::uint64_t kLeastCpu = 1'000'000; // a tenth of a second, in Windows' unit of 100 ns
    constexpr DWORD kMostFrames = 160;

    struct CloseIt
    {
      void operator()(
        const HANDLE handle
      ) const noexcept
      {
        ::CloseHandle(handle);
      }
    };

    using Handle = std::unique_ptr<void, CloseIt>;

    struct Module
    {
      DWORD64 from = 0;
      DWORD64 to = 0;
      std::string name;
    };

    [[nodiscard]] std::string Utf8(
      const wchar_t* const text
    )
    {
      const int length = ::WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
      if (length <= 1) {
        return {};
      }
      std::string bytes(static_cast<std::size_t>(length) - 1, '\0');
      (void)::WideCharToMultiByte(CP_UTF8, 0, text, -1, bytes.data(), length, nullptr, nullptr);
      return bytes;
    }

    /**
     * The modules of the process, or none while Windows cannot list them: at its very start and at its end.
     */
    [[nodiscard]] std::vector<Module> ModulesOf(
      const DWORD process
    )
    {
      std::vector<Module> modules;
      const HANDLE listed = ::CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, process);
      if (listed == INVALID_HANDLE_VALUE) {
        return modules;
      }
      const Handle snapshot(listed);
      MODULEENTRY32W entry{};
      entry.dwSize = sizeof(entry);
      if (::Module32FirstW(snapshot.get(), &entry) == FALSE) {
        return modules;
      }
      do {
        const auto base = reinterpret_cast<DWORD64>(entry.modBaseAddr);
        modules.push_back({.from = base, .to = base + entry.modBaseSize, .name = Utf8(entry.szModule)});
      } while (::Module32NextW(snapshot.get(), &entry) != FALSE);
      return modules;
    }

    /**
     * The threads of the process. The other list that Windows has holds those of the whole computer, and takes a fifth
     * of a second.
     */
    [[nodiscard]] std::vector<DWORD> ThreadsOf(
      const HANDLE process
    )
    {
      std::vector<DWORD> threads;
      HPSS snapshot = nullptr;
      if (::PssCaptureSnapshot(process, PSS_CAPTURE_THREADS, 0, &snapshot) != ERROR_SUCCESS) {
        return threads;
      }
      HPSSWALK marker = nullptr;
      if (::PssWalkMarkerCreate(nullptr, &marker) == ERROR_SUCCESS) {
        PSS_THREAD_ENTRY entry{};
        while (::PssWalkSnapshot(snapshot, PSS_WALK_THREADS, marker, &entry, sizeof(entry)) == ERROR_SUCCESS) {
          if ((entry.Flags & PSS_THREAD_FLAGS_TERMINATED) == 0) {
            threads.push_back(entry.ThreadId);
          }
        }
        ::PssWalkMarkerFree(marker);
      }
      ::PssFreeSnapshot(::GetCurrentProcess(), snapshot);
      return threads;
    }

    /**
     * A thread that was there, also after its end: another one may get its number.
     */
    struct Thread
    {
      Handle handle;
      DWORD id = 0;
      bool ended = false;
      std::optional<std::uint64_t> lastCpu;
      std::uint64_t cpu = 0;
      std::uint64_t minuteCpu = 0;
      DWORD64 stackEnd = 0;
      std::string name;
      Calls calls;
    };

    [[nodiscard]] std::uint64_t CpuOf(
      const HANDLE thread
    )
    {
      FILETIME start{};
      FILETIME end{};
      FILETIME kernel{};
      FILETIME user{};
      if (::GetThreadTimes(thread, &start, &end, &kernel, &user) == FALSE) {
        return 0;
      }
      const auto number = [](const FILETIME& time) {
        return (std::uint64_t{time.dwHighDateTime} << 32U) | time.dwLowDateTime;
      };
      return number(kernel) + number(user);
    }

    // A stack of the program as it was while its thread stood still. StackWalk64 takes a function without a word of
    // ours beside it, and one program is watched at a time.
    std::vector<unsigned char> sStack;
    DWORD64 sStackBegin = 0;

    BOOL CALLBACK ReadStackCopy(
      const HANDLE process,
      const DWORD64 address,
      void* const into,
      const DWORD bytes,
      DWORD* const read
    )
    {
      if (address >= sStackBegin && address - sStackBegin + bytes <= sStack.size()) {
        std::memcpy(into, sStack.data() + (address - sStackBegin), bytes);
        *read = bytes;
        return TRUE;
      }
      SIZE_T done = 0;
      const BOOL ok = ::ReadProcessMemory(process, reinterpret_cast<const void*>(address), into, bytes, &done);
      *read = static_cast<DWORD>(done);
      return ok;
    }

    class Watcher
    {
    public:
      Watcher(
        const HANDLE process,
        const DWORD id
      )
        : mProcess(process)
        , mId(id)
      {}

      Watcher(const Watcher&) = delete;
      Watcher& operator=(const Watcher&) = delete;

      ~Watcher()
      {
        ::SymCleanup(mProcess);
      }

      [[nodiscard]] std::expected<Watched, std::string> Run(
        const Clock::duration most
      )
      {
        std::array<wchar_t, 32768> path{};
        auto length = static_cast<DWORD>(path.size());
        if (::QueryFullProcessImageNameW(mProcess, 0, path.data(), &length) == FALSE) {
          return std::unexpected(std::format("Windows does not name the program ({})", ::GetLastError()));
        }
        // The program's symbols (.pdb) lie beside it; those of Windows are not fetched from anywhere.
        const std::wstring folder(path.data(), std::wstring_view(path.data(), length).find_last_of(L"\\/"));
        ::SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS | SYMOPT_FAIL_CRITICAL_ERRORS | SYMOPT_NO_PROMPTS);
        if (::SymInitializeW(mProcess, folder.c_str(), TRUE) == FALSE) {
          return std::unexpected(std::format("SymInitialize failed ({})", ::GetLastError()));
        }
        mModules = ModulesOf(mId);
        if (mModules.empty()) {
          return std::unexpected("Windows does not list the program's modules: it has ended");
        }
        mWatched.hasSymbols = HasSymbols(mModules.front().from);
        const std::optional<DWORD64> frameCounter = AddressOf("moho::MeshInstance::sFrameCounter");
        mWatched.countsFrames = frameCounter.has_value();

        const Clock::time_point start = Clock::now();
        Clock::time_point nextSecond = start;
        Clock::time_point minute = start;
        Clock::time_point now = start;
        std::optional<std::uint8_t> lastFrame;
        const Handle timer = MakeTimer();
        if (!timer) {
          return std::unexpected(std::format("Windows gives no timer ({})", ::GetLastError()));
        }
        const HANDLE ends[] = {mProcess, timer.get()};
        // On a busy computer it would wait for its turn, and look less often.
        (void)::SetThreadPriority(::GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
        // The wait between two rounds is for the program's end too, so none begins after it.
        do {
          SetTimer(timer.get());
          now = Clock::now();
          if (now >= nextSecond) {
            nextSecond = now + std::chrono::seconds(1);
            FindBusy();
          }
          if (
            std::uint8_t frame = 0; frameCounter &&
            ::ReadProcessMemory(mProcess, reinterpret_cast<const void*>(*frameCounter), &frame, 1, nullptr)
          ) {
            mFrames += lastFrame ? static_cast<std::uint8_t>(frame - *lastFrame) : 0;
            lastFrame = frame;
          }
          Round();
          if (now - minute >= std::chrono::minutes(1)) {
            EndMinute(now - minute);
            minute = now;
          }
        } while (now - start < most && ::WaitForMultipleObjects(2, ends, FALSE, INFINITE) == WAIT_OBJECT_0 + 1);
        if (now > minute) {
          EndMinute(now - minute);
        }
        (void)::SetThreadPriority(::GetCurrentThread(), THREAD_PRIORITY_NORMAL);
        mWatched.seconds = std::chrono::duration<double>(now - start).count();
        Finish();
        return std::move(mWatched);
      }

    private:
      /**
       * One finer than the clock tick, where Windows has it (from 1803).
       */
      [[nodiscard]] static Handle MakeTimer()
      {
        if (
          Handle fine{
            ::CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS)
          }
        ) {
          return fine;
        }
        return Handle(::CreateWaitableTimerExW(nullptr, nullptr, 0, TIMER_ALL_ACCESS));
      }

      /**
       * Goes off in 2 to 6 ms: at even distances, work that repeats would always be seen at the same place.
       */
      void SetTimer(
        const HANDLE timer
      )
      {
        LARGE_INTEGER due{};
        due.QuadPart = -std::uniform_int_distribution<long long>(20'000, 60'000)(mRandom); // in 100 ns, from now
        (void)::SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE);
      }

      /**
       * Whether the symbols of the program at `base` were found. They are read only when a name in it is asked for.
       */
      [[nodiscard]] bool HasSymbols(
        const DWORD64 base
      ) const
      {
        SYMBOL_INFO_PACKAGE symbol{};
        symbol.si.SizeOfStruct = sizeof(symbol.si);
        symbol.si.MaxNameLen = MAX_SYM_NAME;
        (void)::SymFromAddr(mProcess, base, nullptr, &symbol.si);
        IMAGEHLP_MODULEW64 module{};
        module.SizeOfStruct = sizeof(module);
        return ::SymGetModuleInfoW64(mProcess, base, &module) != FALSE && module.SymType == SymPdb;
      }

      [[nodiscard]] std::optional<DWORD64> AddressOf(
        const char* const name
      ) const
      {
        SYMBOL_INFO_PACKAGE symbol{};
        symbol.si.SizeOfStruct = sizeof(symbol.si);
        symbol.si.MaxNameLen = MAX_SYM_NAME;
        return ::SymFromName(mProcess, name, &symbol.si) != FALSE ? std::optional(symbol.si.Address) : std::nullopt;
      }

      /**
       * Chooses the threads that the next second looks at.
       */
      void FindBusy()
      {
        if (std::vector<Module> modules = ModulesOf(mId); !modules.empty() && modules.size() != mModules.size()) {
          mModules = std::move(modules);
          (void)::SymRefreshModuleList(mProcess);
          mFunctions.clear();
        }
        for (const DWORD id : ThreadsOf(mProcess)) {
          const bool known = std::ranges::any_of(mThreads, [&](const auto& thread) {
            return !thread->ended && thread->id == id;
          });
          if (known) {
            continue;
          }
          constexpr DWORD kRights = THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION | SYNCHRONIZE;
          if (Handle handle{::OpenThread(kRights, FALSE, id)}) {
            mThreads.push_back(std::make_unique<Thread>());
            mThreads.back()->handle = std::move(handle);
            mThreads.back()->id = id;
          }
        }

        std::vector<std::pair<std::uint64_t, Thread*>> used;
        for (const auto& thread : mThreads) {
          if (thread->ended) {
            continue;
          }
          const std::uint64_t cpu = CpuOf(thread->handle.get());
          const std::uint64_t more = cpu - thread->lastCpu.value_or(cpu);
          thread->lastCpu = cpu;
          thread->cpu += more;
          thread->minuteCpu += more;
          if (::WaitForSingleObject(thread->handle.get(), 0) == WAIT_OBJECT_0) {
            thread->ended = true;
          } else if (more > kLeastCpu) {
            used.emplace_back(more, thread.get());
          }
        }
        std::ranges::sort(used, std::greater{});
        mBusy.clear();
        for (std::size_t index = 0; index < std::min(used.size(), kMostThreads); ++index) {
          mBusy.push_back(used[index].second);
        }
        FindRoles();
        for (Thread* const thread : {mMain, mSim}) {
          if (thread != nullptr && !thread->ended && std::ranges::find(mBusy, thread) == mBusy.end()) {
            mBusy.push_back(thread);
          }
        }
      }

      void Round()
      {
        std::optional<bool> main;
        std::optional<bool> sim;
        for (Thread* const thread : mBusy) {
          const std::optional<bool> works = Look(*thread);
          if (thread == mMain) {
            main = works;
          } else if (thread == mSim) {
            sim = works;
          }
        }
        if (main && sim) {
          ++mWatched.rounds;
          mWatched.onlyMain += *main && !*sim ? 1 : 0;
          mWatched.onlySim += *sim && !*main ? 1 : 0;
          mWatched.both += *main && *sim ? 1 : 0;
        }
      }

      /**
       * Counts the calls that `thread` is in, and says whether it works or waits; nothing when it could not be stopped.
       */
      std::optional<bool> Look(
        Thread& thread
      )
      {
        CONTEXT context{};
        context.ContextFlags = CONTEXT_FULL;
        sStack.clear();
        // Until it runs again the thread may hold any lock of its program: only what Windows alone answers is asked.
        if (::SuspendThread(thread.handle.get()) == static_cast<DWORD>(-1)) {
          return std::nullopt;
        }
        const bool stopped = ::GetThreadContext(thread.handle.get(), &context) != FALSE;
        if (stopped) {
          CopyStack(thread, context.Rsp);
        }
        ::ResumeThread(thread.handle.get());
        if (!stopped) {
          return std::nullopt;
        }

        STACKFRAME64 frame{};
        frame.AddrPC = {.Offset = context.Rip, .Segment = 0, .Mode = AddrModeFlat};
        frame.AddrStack = {.Offset = context.Rsp, .Segment = 0, .Mode = AddrModeFlat};
        frame.AddrFrame = {.Offset = context.Rbp, .Segment = 0, .Mode = AddrModeFlat};
        mChain.clear();
        const DWORD64 first = context.Rip; // StackWalk64 writes into the context
        for (DWORD count = 0; count < kMostFrames; ++count) {
          if (
            ::StackWalk64(
              IMAGE_FILE_MACHINE_AMD64,
              mProcess,
              thread.handle.get(),
              &frame,
              &context,
              &ReadStackCopy,
              &::SymFunctionTableAccess64,
              &::SymGetModuleBase64,
              nullptr
            ) == FALSE ||
            frame.AddrPC.Offset == 0
          ) {
            break;
          }
          // A return address may already belong to the function behind the call.
          const std::uint32_t function = FunctionAt(frame.AddrPC.Offset - (count == 0 ? 0 : 1));
          if (mChain.empty() || mChain.back() != function) {
            mChain.push_back(function);
          }
        }
        if (mChain.empty()) {
          mChain.push_back(FunctionAt(first));
        }
        const bool works = !IsWait(mWatched.profile.names[mChain.front()]);
        std::ranges::reverse(mChain);
        thread.calls.Add(mChain);
        return works;
      }

      void CopyStack(
        Thread& thread,
        const DWORD64 begin
      ) const
      {
        constexpr DWORD64 kMost = 256 * 1024;
        if (thread.stackEnd <= begin || thread.stackEnd - begin > 2 * 1024 * 1024) {
          MEMORY_BASIC_INFORMATION region{};
          if (::VirtualQueryEx(mProcess, reinterpret_cast<const void*>(begin), &region, sizeof(region)) == 0) {
            return;
          }
          thread.stackEnd = reinterpret_cast<DWORD64>(region.BaseAddress) + region.RegionSize;
        }
        sStackBegin = begin;
        sStack.resize(static_cast<std::size_t>(std::min(thread.stackEnd - begin, kMost)));
        SIZE_T done = 0;
        (void)::ReadProcessMemory(mProcess, reinterpret_cast<const void*>(begin), sStack.data(), sStack.size(), &done);
        sStack.resize(done);
      }

      [[nodiscard]] std::uint32_t FunctionAt(
        const DWORD64 address
      )
      {
        if (const auto known = mFunctions.find(address); known != mFunctions.end()) {
          return known->second;
        }
        const auto module = std::ranges::find_if(mModules, [&](const Module& one) {
          return address >= one.from && address < one.to;
        });
        SYMBOL_INFO_PACKAGE symbol{};
        symbol.si.SizeOfStruct = sizeof(symbol.si);
        symbol.si.MaxNameLen = MAX_SYM_NAME;
        DWORD64 inside = 0;
        std::string name;
        // Of a module without symbols only the names of its exports are known: far behind one, the code is another's.
        constexpr DWORD64 kFar = 4096;
        if (
          ::SymFromAddr(mProcess, address, &inside, &symbol.si) != FALSE &&
          ((symbol.si.Flags & SYMFLAG_EXPORT) == 0 || inside < kFar)
        ) {
          const bool own = module != mModules.end() && module == mModules.begin(); // Windows lists the program first
          name = (own || module == mModules.end() ? "" : module->name + "!") + symbol.si.Name;
        } else {
          name = module == mModules.end() ? "?" : "module " + module->name;
        }
        const std::uint32_t number = mWatched.profile.names.NumberOf(name);
        mFunctions.emplace(address, number);
        return number;
      }

      /**
       * Finds the threads of the window and of the simulation by what they were seen in. Each session has a thread of
       * its own for the simulation.
       */
      void FindRoles()
      {
        const auto missing = [](const Thread* const thread) {
          return thread == nullptr || thread->ended;
        };
        if (!missing(mMain) && !missing(mSim)) {
          return;
        }
        for (const auto& thread : mThreads) {
          if (!thread->name.empty() || thread->calls.Samples() == 0) {
            continue;
          }
          thread->name = RoleOf(mWatched.profile.names, thread->calls);
          if (thread->name == "main") {
            mMain = thread.get();
          } else if (thread->name == "sim") {
            mSim = thread.get();
          }
        }
      }

      void EndMinute(
        const Clock::duration length
      )
      {
        mWatched.minutes.push_back(
          {.seconds = std::chrono::duration<double>(length).count(),
           .frames = std::exchange(mFrames, 0),
           .mainMs = mMain != nullptr ? static_cast<double>(mMain->minuteCpu) / 1e4 : 0.0}
        );
        for (const auto& thread : mThreads) {
          thread->minuteCpu = 0;
        }
      }

      void Finish()
      {
        FindRoles();
        for (const auto& thread : mThreads) {
          if (thread->name.empty()) {
            PWSTR given = nullptr;
            if (SUCCEEDED(::GetThreadDescription(thread->handle.get(), &given))) {
              thread->name = Utf8(given);
              ::LocalFree(given);
            }
            std::ranges::replace(thread->name, ';', ',');
          }
          if (thread->name.empty()) {
            thread->name = std::format("thread {}", thread->id);
          }
          mWatched.threads.push_back({.name = thread->name, .cpuSeconds = static_cast<double>(thread->cpu) / 1e7});
          if (thread->calls.Samples() > 0) {
            mWatched.profile.threads[thread->name].Add(thread->calls);
          }
        }
      }

      HANDLE mProcess;
      DWORD mId;
      Watched mWatched;
      std::vector<Module> mModules;
      std::vector<std::unique_ptr<Thread>> mThreads;
      std::vector<Thread*> mBusy;
      Thread* mMain = nullptr;
      Thread* mSim = nullptr;
      std::unordered_map<DWORD64, std::uint32_t> mFunctions;
      std::vector<std::uint32_t> mChain;
      unsigned long long mFrames = 0;
      std::minstd_rand mRandom;
    };
  } // namespace

  std::expected<Watched, std::string> Watch(
    void* const process,
    const unsigned long id,
    const std::chrono::steady_clock::duration most
  )
  {
    (void)::timeBeginPeriod(1); // for a Windows without the fine timer
    // Windows lists the modules of a program only after its loader has run.
    while (ModulesOf(id).size() < 3 && ::WaitForSingleObject(process, 10) == WAIT_TIMEOUT) {}
    auto watched = std::make_unique<Watcher>(process, id)->Run(most);
    (void)::timeEndPeriod(1);
    return watched;
  }
} // namespace scfa::sampler

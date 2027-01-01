// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "../PlatformDefines.h"

// Added in our engine implementation (macOS milestone, #269): the operating-system services
// the POSIX Win32 shim (platform/posix/Win32Shim.cpp) and the diagnostics need, with one body
// per system in platform/posix/SystemPosix.cpp: Linux reads /proc, macOS asks Mach and the
// BSD calls.

#if SCFA_PLATFORM_POSIX

#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <optional>
#include <string>
#include <system_error>
#include <vector>

#include <sys/types.h>
#if SCFA_PLATFORM_MACOS // the thread that waits for the parent's end
#include <pthread.h>
#endif

namespace platform::posix
{
  /**
   * The calling thread's system-wide id (Linux's tid; macOS's 64-bit thread id, low half).
   */
  [[nodiscard]] std::uint32_t CurrentThreadId() noexcept;

  /**
   * Whether a thread of this process has the id CurrentThreadId() gave it.
   */
  [[nodiscard]] bool ThreadExists(std::uint32_t threadId) noexcept;

  /**
   * The process's arguments as /proc/self/cmdline holds them, each ended by '\0', into `out`;
   * the bytes written. Uses no heap: the allocator asks for the command line while it starts.
   */
  [[nodiscard]] std::size_t ReadArguments(char* out, std::size_t capacity) noexcept;

  /**
   * The usable size of a malloc block.
   */
  [[nodiscard]] std::size_t AllocationSize(const void* block) noexcept;

  /**
   * The CPU masks GetProcessAffinityMask reports, one bit per CPU (the first 64).
   */
  struct CpuMasks
  {
    std::uint64_t process = 0; ///< the CPUs the process may run on
    std::uint64_t system = 0;  ///< every online CPU

    friend bool operator==(const CpuMasks&, const CpuMasks&) = default;
  };

  /**
   * The masks now; Linux reads the online CPUs at every call (#633).
   */
  [[nodiscard]] CpuMasks CurrentCpuMasks() noexcept;

#if SCFA_PLATFORM_LINUX // the online CPUs come from a sysfs file
  /**
   * The masks from the process's recorded set and the online CPUs just read (nothing when they can't be read): every
   * online CPU, and the set's online ones, none when no CPU of the set is online, as for a set above CPU 63.
   */
  [[nodiscard]] CpuMasks ReportedCpuMasks(std::uint64_t recorded, std::optional<std::uint64_t> online) noexcept;

  /**
   * The masks with the online CPUs read from `onlineList`, a file in the kernel's CPU list format; CurrentCpuMasks
   * reads /sys/devices/system/cpu/online.
   */
  [[nodiscard]] CpuMasks CpuMasksFromOnlineList(const char* onlineList) noexcept;
#endif

  /**
   * The number of CPUs the process may run on now, those above CPU 63 included, which no mask holds; 0 when the
   * system doesn't say.
   */
  [[nodiscard]] unsigned ProcessCpuCount() noexcept;

  /**
   * Restricts the process to `mask` as Windows' SetProcessAffinityMask does: every thread gets it, one with a set of
   * its own too, and so does each thread started later. False when the system refused; the process then keeps its set.
   * False with EAGAIN too when the assignment stayed unproven: the list of the threads or a set could not be
   * read, or the rounds ran out: the process has the new set, and a thread missing there may have kept its own.
   * The same call again is right then. A living thread that refused the set keeps its own error instead.
   * Either way, once the new set is recorded, the threads that were reached have it, and a thread started later
   * takes the recorded one. One that refuses keeps no other from it.
   */
  [[nodiscard]] bool SetProcessCpuMask(std::uint64_t mask) noexcept;

  /**
   * Restricts the calling thread to `mask` and returns its previous mask (0 when refused). macOS has no CPU affinity:
   * the mask is recorded and reported back.
   */
  [[nodiscard]] std::uint64_t SetThreadCpuMask(std::uint64_t mask) noexcept;

  /**
   * What a thread works for: the frame and the simulation first, the loaders below both. LoaderLift raises one of them
   * while somebody waits for it.
   */
  enum class ThreadWork
  {
    Frame,  ///< the picture, the input and the network: someone waits for each millisecond
    Sim,    ///< the simulation and its helpers; the same class as Frame on every system, kept as its own name
            ///< because PlaceCurrentThread and SetThreadPriority(NORMAL) say which work a thread does
    Loader, ///< files, shaders and glyphs ahead of their need; a frame may wait for the one it needs now
  };

  /**
   * The urgency each work asks for, by ThreadWork: the frame and the simulation equal, loaders lower.
   */
  inline constexpr int kThreadWorkUrgency[] = {1, 1, 0};

  static_assert(
    kThreadWorkUrgency[static_cast<int>(ThreadWork::Frame)] == kThreadWorkUrgency[static_cast<int>(ThreadWork::Sim)]
  );
  static_assert(
    kThreadWorkUrgency[static_cast<int>(ThreadWork::Loader)] < kThreadWorkUrgency[static_cast<int>(ThreadWork::Sim)]
  );

  /**
   * @brief Tells the system what the calling thread works for, so that threads nobody waits for give way when the
   * processor is busy.
   *
   * It says which work goes first and leaves the choice of the core to the system. Results never depend on it. False
   * when the system refused.
   *
   * | Work | macOS: quality-of-service class | Linux and Android: policy |
   * |---|---|---|
   * | Frame | user interactive | SCHED_OTHER |
   * | Sim | user interactive | SCHED_OTHER |
   * | Loader | default | SCHED_BATCH |
   *
   * Frame and Sim take the same class, as Windows, Linux and Android hold them equal: neither a late frame nor a
   * late beat may hold the other up, and only a thread nobody waits for stays below both.
   *
   * platform::LoaderLift raises a loader while a frame waits for it. A normal Linux user could not take a lowered nice
   * value back for that, so a loader keeps its nice value there and with it its full share of the processor.
   * SCHED_BATCH only takes away its claim when it wakes: a loader back from a read does not push a running thread
   * aside, but waits until that thread's turn is over. A loader that never sleeps still gets its turns beside the
   * simulation when every core is busy. Measured with one loader on the same core as 20 ms of work: that work takes
   * 27 ms instead of 35 when the loader sleeps now and then, and 40 ms with either policy when it does not.
   *
   * - https://developer.apple.com/videos/play/tech-talks/110147/
   * - https://man7.org/linux/man-pages/man7/sched.7.html
   */
  bool SetThreadWork(ThreadWork work) noexcept;

  /**
   * @brief Starts `program`, whose threads all give way to this one's; its process id, or why it did not start.
   *
   * `arguments` begin with the name the program sees as its own; `folder` is the one it works in, empty for this one's.
   * macOS caps every class that the program asks for at "utility"; Linux and Android give it a nice value 10 above this
   * program's, 19 at most.
   *
   * It does not wait for the program, which a slow disk can hold up: on Linux and Android a refused priority, folder or
   * program is told by EndOf. On macOS the system starts the program itself and the reason comes back here.
   */
  [[nodiscard]] std::expected<pid_t, std::string>
  StartBehind(const std::string& program, const std::vector<std::string>& arguments, const std::string& folder);

  struct End
  {
    bool began = true;
    std::string what{}; ///< empty after a good end
  };

  /**
   * @brief How a program of StartBehind has ended: nothing while it runs.
   *
   * It never waits. After an answer the id is free for another program: ask no more, and send it no signal.
   */
  [[nodiscard]] std::optional<End> EndOf(pid_t child);

  /**
   * @brief The calling thread's name and the priority the system gives it, for the log.
   */
  [[nodiscard]] std::string ThreadWorkText();

#if SCFA_PLATFORM_MACOS // the role of a process
  /**
   * @brief Tells the kernel that this process draws a window, unless the system has given it a role already;
   * false when it has none afterwards.
   *
   * Without a role the kernel treats the two highest quality-of-service classes as the default one, and SetThreadWork
   * would change nothing. An app opened from the Finder has its role; a program started from a terminal has none.
   * https://github.com/apple-oss-distributions/xnu/blob/xnu-12377.121.6/osfmk/kern/task_policy.c#L829-L889
   */
  [[nodiscard]] bool TakeApplicationRole() noexcept;
#endif

  /**
   * @brief Names the calling thread for debuggers, profilers and ThreadWorkText.
   */
  void SetThreadName(const char* name) noexcept;

#if SCFA_PLATFORM_LINUX // Linux keeps CPUs for each thread and rates their speed, macOS has neither
  /**
   * The CPUs the calling thread may run on now.
   */
  [[nodiscard]] std::uint64_t ThreadCpuMask() noexcept;

  /**
   * What TakeProcessCpus needs in a thread that the calling one starts now: 0 when SetThreadCpuMask gave the caller
   * CPUs of its own, else the number of times the process was given its CPUs.
   */
  [[nodiscard]] std::uint32_t CpusForNewThread() noexcept;

  /**
   * Called first in each new thread, with its creator's CpusForNewThread. Linux starts a thread with its creator's
   * CPUs, Windows with the process's. The thread takes the process's when SetThreadCpuMask gave its creator others,
   * or when SetProcessCpuMask began since and may have missed it. Else it keeps what it has: what `taskset -a` set, or
   * what SetThreadsCpuMasks gave its creator.
   */
  void TakeProcessCpus(std::uint32_t atCreation) noexcept;

  /**
   * Gives every running thread of the process the mask `maskOf` has for its id, where SetProcessCpuMask gives them all
   * the same. The process's set stays the one SetProcessCpuMask recorded.
   */
  void SetThreadsCpuMasks(const std::function<std::uint64_t(std::uint32_t)>& maskOf);

  /**
   * The kernel's rating of each CPU's speed, cpu0's first, the fastest 1024; empty where it rates none, as on a PC.
   * `cpus` is the sysfs folder it is read from.
   */
  [[nodiscard]] std::vector<unsigned> CpuSpeeds(const std::string& cpus = "/sys/devices/system/cpu");
#endif

  /**
   * The logical CPUs of each physical core (SMT siblings share one), in CPU order.
   */
  [[nodiscard]] std::vector<std::uint64_t> CoreCpuMasks();

  /**
   * The logical CPUs of each NUMA node, indexed by node number; 0 for a number with no node (the
   * numbers can have gaps). One node where the system has no NUMA.
   */
  [[nodiscard]] std::vector<std::uint64_t> NumaNodeCpuMasks();

  /**
   * The CPU the calling thread runs on, or 0 where the system doesn't say (macOS).
   */
  [[nodiscard]] unsigned CurrentProcessorNumber() noexcept;

  struct MemoryRegion
  {
    std::uintptr_t begin = 0;
    std::uintptr_t end = 0;
    bool readable = false;
    bool writable = false;
    bool isPrivate = false;
  };

  /**
   * The mapped region holding `address`; empty when nothing is mapped there.
   */
  [[nodiscard]] std::optional<MemoryRegion> FindMemoryRegion(std::uintptr_t address) noexcept;

  /**
   * Where the executable's image starts in memory (GetModuleHandle(nullptr)).
   */
  [[nodiscard]] void* ExecutableImageBase() noexcept;

  /**
   * The absolute path of the running executable, empty when unknown.
   */
  [[nodiscard]] std::string ExecutablePath();

  /**
   * The same into `out` as a C string, with no allocation, for a crash handler. Returns its length, 0 when unknown.
   */
  [[nodiscard]] std::size_t ReadExecutablePath(char* out, std::size_t bytes) noexcept;

#if SCFA_PLATFORM_MACOS // Vulkan over Metal: macOS has no Vulkan of its own
  /**
   * @brief Loads the Vulkan library of this process and says which file it is. The first call chooses it.
   *
   * It is MoltenVK beside the executable, the whole Vulkan API with no loader in between. When that file is missing or
   * can't be loaded, it is a Vulkan loader, by its bare name: `dlopen` finds the Vulkan SDK's by the
   * `DYLD_LIBRARY_PATH` which the SDK's `setup-env.sh` sets.
   *
   * @return The path of the file, or the loader's bare name when there is none.
   *
   * @note Everything in the process that loads Vulkan takes this one. SDL makes a window's surface in the engine's
   * instance, and an instance of one library means nothing to another.
   */
  [[nodiscard]] const std::string& VulkanLibrary();
#endif

#if SCFA_PLATFORM_ANDROID // the client is a library in the app's process, whose executable is the app runtime's
  /**
   * The program's path ExecutablePath answers from now on: the client's entry (ClientMainPosix.cpp) sets the one
   * the app names, whose folder holds the engine's files as an install's does. Set before any other thread asks.
   */
  void SetExecutablePath(std::string path);
#endif

#if SCFA_PLATFORM_MACOS // NSFileManager's trashItem
  /**
   * @brief Moves the file or folder at `path` to the user's Trash, which Finder lists.
   *
   * @return where it is now (`path` when the system moved it and does not say where), or "" when the system refused, as
   *   on a disk without a Trash.
   * @see
   * [trashItem(at:resultingItemURL:)](https://developer.apple.com/documentation/foundation/filemanager/trashitem(at:resultingitemurl:))
   */
  [[nodiscard]] std::string MoveToSystemTrash(const std::string& path);
#endif

  /**
   * The file system mount points, bind mounts included (Linux); empty when the system won't say.
   */
  [[nodiscard]] std::vector<std::string> MountPoints();

  /**
   * The process's environment, as `environ` (which macOS doesn't declare for executables) holds it,
   * for posix_spawn.
   */
  [[nodiscard]] char** Environment() noexcept;

  /**
   * Ends this process, without cleanup, once the process `parent` has exited, and at once when it already has or is not
   * this process's parent. An error when the system won't tell of that end: then this process must not go on, or it
   * runs unseen once its parent is gone.
   */
  [[nodiscard]] std::error_code ExitWithParent(int parent) noexcept;

#if SCFA_PLATFORM_MACOS // kqueue and a thread of its own; Linux has one call for it
  /**
   * The same with `startThread` in place of ::pthread_create, for a test where the system has no thread to give.
   */
  [[nodiscard]] std::error_code
  ExitWithParent(int parent, int (*startThread)(pthread_t*, const pthread_attr_t*, void* (*)(void*), void*)) noexcept;
#endif
} // namespace platform::posix

#endif

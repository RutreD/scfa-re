// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (in-game launcher plan, WP2): platform::process on POSIX
// (src/platform/Process.h): posix_spawn with both outputs through pipes, in a process group of its own, so a timeout
// ends the program and what it started.

#include "platform/Process.h"
#include "platform/PlatformDefines.h"

#include <algorithm>
#include <cerrno>
#include <climits>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string_view>
#include <system_error>
#include <thread>

#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#if !SCFA_PLATFORM_ANDROID // bionic declares posix_spawn from API level 28 only
#include <spawn.h>
#endif
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#if SCFA_PLATFORM_MACOS
#include <crt_externs.h> // _NSGetArgc, _NSGetArgv: macOS only
#include <mach-o/dyld.h> // _NSGetExecutablePath: macOS only
#endif
#if SCFA_PLATFORM_LINUX // sys/prctl.h (PR_SET_PDEATHSIG) is Linux's alone
#include <sys/prctl.h>
#endif

extern char** environ;

namespace platform::process
{
  /**
   * Start's launch, answering the new program's id (below, with Start). A quiet program's standard streams are
   * /dev/null instead of the game's.
   */
  static std::expected<pid_t, std::string>
  Launch(const std::string& program, const std::vector<std::string>& args, bool quiet);

#if SCFA_PLATFORM_LINUX && !SCFA_PLATFORM_ANDROID // macOS's opener has a fixed path; Android's is the system
  /**
   * xdg-open where a shell would find it: the first absolute PATH folder that holds it as a file this user may run.
   * A relative or empty entry names the working folder, which isn't searched; a folder named xdg-open is passed by.
   */
  static std::string FindXdgOpen()
  {
    const char* const path = std::getenv("PATH");
    for (std::string_view rest = path != nullptr ? path : "/usr/bin:/bin";;) {
      const std::size_t colon = rest.find(':');
      const std::string_view folder = rest.substr(0, colon);
      if (folder.starts_with('/')) {
        const std::string candidate = std::string(folder) + "/xdg-open";
        struct stat info{};
        if (::stat(candidate.c_str(), &info) == 0 && S_ISREG(info.st_mode) && ::access(candidate.c_str(), X_OK) == 0) {
          return candidate;
        }
      }
      if (colon == std::string_view::npos) {
        return {};
      }
      rest.remove_prefix(colon + 1);
    }
  }
#endif

#if SCFA_PLATFORM_ANDROID // an app starts no programs
  bool (*gOpenInBrowserHook)(const char* utf8Url) = nullptr;
  bool (*gShareLogsHook)() = nullptr;
  bool (*gOpenGameFilesHook)() = nullptr;
  bool (*gStartupLanguageHook)(std::string& code, bool& forced) = nullptr;
  bool (*gSetAppLanguageHook)(const char* code) = nullptr;
  GenerateMap* gGenerateMapHook = nullptr;

  std::expected<void, std::string> ShareLogs()
  {
    if (gShareLogsHook == nullptr || !gShareLogsHook()) {
      return std::unexpected(std::string("the app didn't take the logs"));
    }
    return {};
  }

  std::expected<void, std::string> OpenGameFiles()
  {
    if (gOpenGameFilesHook == nullptr || !gOpenGameFilesHook()) {
      return std::unexpected(std::string("the app didn't open Game files"));
    }
    return {};
  }

  std::expected<AndroidStartupLanguage, std::string> StartupLanguage()
  {
    AndroidStartupLanguage result;
    if (gStartupLanguageHook == nullptr || !gStartupLanguageHook(result.code, result.forced)) {
      return std::unexpected(std::string("the app didn't report a startup language"));
    }
    return result;
  }

  std::expected<void, std::string> SetAppLanguage(
    const std::string& code
  )
  {
    if (gSetAppLanguageHook == nullptr || !gSetAppLanguageHook(code.c_str())) {
      return std::unexpected(std::string("the app didn't update its language"));
    }
    return {};
  }
#endif

  std::expected<void, std::string> OpenInBrowser(
    const std::string& url
  )
  {
    if (url.rfind("https://", 0) != 0 && url.rfind("http://", 0) != 0) {
      return std::unexpected("not a web address: " + url);
    }
#if SCFA_PLATFORM_ANDROID // an app starts no programs: the system opens the page (Process.h)
    if (gOpenInBrowserHook == nullptr || !gOpenInBrowserHook(url.c_str())) {
      return std::unexpected(std::string("the system didn't open the page"));
    }
    return {};
#else
    // A full path: the program is started with execve, which searches no PATH.
#if SCFA_PLATFORM_MACOS
    const std::string program = "/usr/bin/open"; // macOS's opener (LaunchServices), part of the system volume
#else
    const std::string program = FindXdgOpen();
    if (program.empty()) {
      return std::unexpected(std::string("no xdg-open on PATH"));
    }
#endif
    // The opener hands the page to the browser and ends. Without a desktop's own opener, xdg-open runs the browser
    // itself and lasts as long as it does, so the opener is started on its own and never ended (Run would end it,
    // browser and all, at its timeout): its exit within a few seconds is its answer, and one still running has handed
    // the page on.
    const auto pid = Launch(program, {url}, true);
    if (!pid) {
      return std::unexpected(pid.error());
    }
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    int status = 0;
    for (;;) {
      const pid_t done = ::waitpid(*pid, &status, WNOHANG);
      if (done == *pid) {
        break;
      }
      if (done < 0 && errno != EINTR) {
        return std::unexpected(program + " couldn't be waited for (" + std::strerror(errno) + ")");
      }
      if (std::chrono::steady_clock::now() >= until) {
        // A thread of its own waits for its end, so the ended opener doesn't stay behind as a zombie. Without a thread
        // to spare, it stays one until the game ends, as Start's programs do.
        try {
          std::thread([opener = *pid] {
            int ignored = 0;
            while (::waitpid(opener, &ignored, 0) < 0 && errno == EINTR) {}
          }).detach();
        } catch (const std::system_error&) {}
        return {};
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
      return std::unexpected(
        program + " ended with " + (WIFEXITED(status) ? std::to_string(WEXITSTATUS(status)) : std::string("a signal"))
      );
    }
    return {};
#endif
  }

  unsigned long CurrentProcessId()
  {
    return static_cast<unsigned long>(::getpid());
  }

  std::expected<std::string, std::string> CurrentProgram()
  {
#if SCFA_PLATFORM_MACOS
    char path[PATH_MAX];
    std::uint32_t size = sizeof(path);
    if (::_NSGetExecutablePath(path, &size) != 0) { // macOS only
      return std::unexpected(std::string("the running program's path is too long"));
    }
    char real[PATH_MAX];
    return std::string(::realpath(path, real) != nullptr ? real : path);
#else
    char path[PATH_MAX];
    const ssize_t length = ::readlink("/proc/self/exe", path, sizeof(path) - 1);
    if (length <= 0) {
      return std::unexpected(std::string("no path for the running program (") + std::strerror(errno) + ")");
    }
    return std::string(path, static_cast<std::size_t>(length));
#endif
  }

  std::vector<std::string> CurrentArgs()
  {
    std::vector<std::string> args;
#if SCFA_PLATFORM_MACOS
    const int count = *::_NSGetArgc(); // macOS only
    char** const values = *::_NSGetArgv();
    for (int i = 1; i < count && values != nullptr && values[i] != nullptr; ++i) {
      args.emplace_back(values[i]);
    }
#else
    std::ifstream in("/proc/self/cmdline", std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    std::size_t at = text.find('\0'); // past the program itself
    while (at != std::string::npos && at + 1 < text.size()) {
      const std::size_t end = text.find('\0', at + 1);
      args.push_back(text.substr(at + 1, (end == std::string::npos ? text.size() : end) - at - 1));
      at = end;
    }
#endif
    return args;
  }

  static std::expected<pid_t, std::string> Launch(
    const std::string& program,
    const std::vector<std::string>& args,
    const bool quiet
  )
  {
#if SCFA_PLATFORM_ANDROID // an app starts no programs, nor itself: the system starts its activities
    // The running program is the app runtime's (CurrentProgram), whose copy would be no game: the game asking to start
    // again (on another featured mod's files, an update's setup) learns so and goes on.
    static_cast<void>(args);
    static_cast<void>(quiet);
    return std::unexpected("couldn't start " + program + " (Android runs no programs for the game)");
#else
    // A program that can't run is an error here: after the fork only the child would know.
    if (::access(program.c_str(), X_OK) != 0) {
      return std::unexpected("couldn't start " + program + " (" + std::strerror(errno) + ")");
    }
    std::vector<char*> argv;
    argv.push_back(const_cast<char*>(program.c_str()));
    for (const std::string& argument : args) {
      argv.push_back(const_cast<char*>(argument.c_str()));
    }
    argv.push_back(nullptr);
    // Everything the child needs is made before the fork: between fork and exec it only closes descriptors, which is
    // safe in a copy of a program with threads. No descriptor of the game (sockets, files) reaches the new program.
    rlimit limit{};
    int highest = 1024;
    if (::getrlimit(RLIMIT_NOFILE, &limit) == 0 && limit.rlim_cur != RLIM_INFINITY) {
      highest = static_cast<int>(std::min<rlim_t>(limit.rlim_cur, 65536));
    }
    const pid_t pid = ::fork();
    if (pid < 0) {
      return std::unexpected("couldn't start " + program + " (" + std::strerror(errno) + ")");
    }
    if (pid == 0) {
      (void)::setpgid(0, 0); // its own group: not ended with this program's
      if (quiet) {
        // Opened after the fork: where the game started without a standard stream, /dev/null takes that number.
        const int null = ::open("/dev/null", O_RDWR);
        if (null < 0) {
          ::_exit(127);
        }
        for (int fd = 0; fd < 3; ++fd) {
          if (fd != null) {
            (void)::dup2(null, fd);
          }
        }
      }
      for (int fd = 3; fd < highest; ++fd) {
        (void)::close(fd);
      }
      ::execve(program.c_str(), argv.data(), environ);
      ::_exit(127);
    }
    return pid;
#endif
  }

  bool CanStartPrograms() noexcept
  {
#if SCFA_PLATFORM_ANDROID // an app starts no programs (Launch)
    return false;
#else
    return true;
#endif
  }

  bool CanStart(
    const std::string& program
  )
  {
    struct stat info{};
    return CanStartPrograms() && ::stat(program.c_str(), &info) == 0 && S_ISREG(info.st_mode) &&
      ::access(program.c_str(), X_OK) == 0;
  }

  std::expected<void, std::string> Start(
    const std::string& program,
    const std::vector<std::string>& args
  )
  {
    const auto launched = Launch(program, args, false);
    if (!launched) {
      return std::unexpected(launched.error());
    }
    return {};
  }

  struct Child::SNative
  {
    pid_t pid = -1;
  };

#if !SCFA_PLATFORM_ANDROID // an app starts no programs (Launch)
  namespace
  {
    /**
     * What the system refused a child between the fork and its program, told through a pipe. The pipe closes without a
     * word once the program runs.
     */
    struct SRefusal
    {
      const char* what = nullptr; ///< text of this program, which the child is a copy of
      int error = 0;
    };

    /**
     * Two descriptors above the standard streams, which the child puts others in place of. Closed by any start of a
     * program, on Linux from the first moment: a program started beside this one would keep the reader waiting.
     */
    [[nodiscard]] bool MakePipe(
      int (&ends)[2]
    )
    {
      int made[2] = {-1, -1};
#if SCFA_PLATFORM_LINUX // pipe2 is missing on macOS
      const int failed = ::pipe2(made, O_CLOEXEC);
#else
      const int failed = ::pipe(made);
#endif
      if (failed != 0) {
        return false;
      }
      ends[0] = ::fcntl(made[0], F_DUPFD_CLOEXEC, 3);
      ends[1] = ::fcntl(made[1], F_DUPFD_CLOEXEC, 3);
      const int error = errno;
      (void)::close(made[0]);
      (void)::close(made[1]);
      if (ends[0] >= 0 && ends[1] >= 0) {
        return true;
      }
      for (const int end : ends) {
        if (end >= 0) {
          (void)::close(end);
        }
      }
      errno = error;
      return false;
    }

    /**
     * In the child, where only calls are allowed that are safe after a fork.
     */
    [[noreturn]] void Refuse(
      const int pipe,
      const char* const what
    )
    {
      const SRefusal refusal{what, errno};
      (void)!::write(pipe, &refusal, sizeof(refusal));
      ::_exit(127);
    }
  } // namespace
#endif

  std::expected<std::unique_ptr<Child>, std::string> Child::Spawn(
    const std::string& program,
    const std::vector<std::string>& args,
    const std::string& workingFolder,
    const std::string& logFile,
    const bool // it ends with this program in any case (kMayOutlive)
  )
  {
#if SCFA_PLATFORM_ANDROID // an app starts no programs (Launch)
    static_cast<void>(args);
    static_cast<void>(workingFolder);
    static_cast<void>(logFile);
    return std::unexpected("couldn't start " + program + " (Android runs no programs for the game)");
#else
    if (::access(program.c_str(), X_OK) != 0) {
      return std::unexpected("couldn't start " + program + " (" + std::strerror(errno) + ")");
    }
    const int log = ::open(logFile.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (log < 0) {
      return std::unexpected("couldn't write " + logFile + " (" + std::strerror(errno) + ")");
    }
    std::vector<char*> argv;
    argv.push_back(const_cast<char*>(program.c_str()));
    for (const std::string& argument : args) {
      argv.push_back(const_cast<char*>(argument.c_str()));
    }
    argv.push_back(nullptr);
    rlimit limit{};
    int highest = 1024;
    if (::getrlimit(RLIMIT_NOFILE, &limit) == 0 && limit.rlim_cur != RLIM_INFINITY) {
      highest = static_cast<int>(std::min<rlim_t>(limit.rlim_cur, 65536));
    }
    int said[2] = {-1, -1};
    const bool piped = MakePipe(said);
    [[maybe_unused]] const pid_t parent = ::getpid(); // Linux's child asks for it
    const pid_t pid = piped ? ::fork() : -1;
    if (pid < 0) {
      const int error = errno;
      (void)::close(log);
      if (piped) {
        (void)::close(said[0]);
        (void)::close(said[1]);
      }
      return std::unexpected("couldn't start " + program + " (" + std::strerror(error) + ")");
    }
    if (pid == 0) {
#if SCFA_PLATFORM_LINUX // prctl(PR_SET_PDEATHSIG) is Linux's alone
      if (::prctl(PR_SET_PDEATHSIG, SIGTERM) != 0) {
        Refuse(said[1], "the system can't end it with this program");
      }
      if (::getppid() != parent) {
        ::_exit(127); // the parent ended before the request took
      }
#endif
      if (::dup2(log, 1) < 0 || ::dup2(log, 2) < 0) {
        Refuse(said[1], "its output can't go to the log");
      }
      for (int fd = 3; fd < highest; ++fd) {
        if (fd != said[1]) {
          (void)::close(fd);
        }
      }
      if (!workingFolder.empty() && ::chdir(workingFolder.c_str()) != 0) {
        Refuse(said[1], "its folder can't be opened");
      }
      ::execve(program.c_str(), argv.data(), environ);
      Refuse(said[1], "it can't be run");
    }
    (void)::close(log);
    (void)::close(said[1]);
    SRefusal refusal;
    ssize_t told = 0;
    while ((told = ::read(said[0], &refusal, sizeof(refusal))) < 0 && errno == EINTR) {}
    (void)::close(said[0]);
    if (told == static_cast<ssize_t>(sizeof(refusal))) {
      while (::waitpid(pid, nullptr, 0) < 0 && errno == EINTR) {}
      return std::unexpected(
        "couldn't start " + program + " (" + refusal.what + ": " + std::strerror(refusal.error) + ")"
      );
    }
    std::unique_ptr<Child> child(new Child());
    child->mNative = std::make_unique<SNative>();
    child->mNative->pid = pid;
    return child;
#endif
  }

  Child::~Child()
  {
    if (mNative) {
      Stop(std::chrono::milliseconds(2000));
    }
  }

  long long Child::Id() const
  {
    return mNative ? mNative->pid : 0;
  }

  bool Child::Running()
  {
    if (!mNative || mExitCode >= 0) {
      return false;
    }
    int status = 0;
    const pid_t done = ::waitpid(mNative->pid, &status, WNOHANG);
    if (done == mNative->pid) {
      mExitCode = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + (WIFSIGNALED(status) ? WTERMSIG(status) : 0);
      return false;
    }
    return done == 0;
  }

  void Child::Stop(
    const std::chrono::milliseconds wait
  )
  {
    if (!Running()) {
      return;
    }
    (void)::kill(mNative->pid, SIGTERM);
    const auto until = std::chrono::steady_clock::now() + wait;
    while (Running() && std::chrono::steady_clock::now() < until) {
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    if (Running()) {
      (void)::kill(mNative->pid, SIGKILL);
      while (Running()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
      }
    }
  }

  std::expected<Output, std::string> Run(
    const std::string& program,
    const std::vector<std::string>& args,
    const std::chrono::milliseconds timeout
  )
  {
#if SCFA_PLATFORM_ANDROID // bionic declares posix_spawn from API level 28 only
    // An app starts no programs: FAF's unique_id is made in the game itself (online/FafUid.cpp), on a phone from what
    // Android tells an app (online/FafUidMachineAndroid.cpp).
    static_cast<void>(args);
    static_cast<void>(timeout);
    return std::unexpected("couldn't start " + program + " (Android runs no programs for the game)");
#else
    int out[2] = {-1, -1};
    int err[2] = {-1, -1};
    if (::pipe(out) != 0 || ::pipe(err) != 0) {
      for (const int end : {out[0], out[1]}) {
        if (end >= 0) {
          ::close(end);
        }
      }
      return std::unexpected("no pipe for " + program);
    }
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_addopen(&actions, 0, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_adddup2(&actions, out[1], 1);
    posix_spawn_file_actions_adddup2(&actions, err[1], 2);
    // The program has the two under their usual numbers alone, so its outputs end when it closes those.
    for (const int end : {out[0], out[1], err[0], err[1]}) {
      if (end > 2) {
        posix_spawn_file_actions_addclose(&actions, end);
      }
    }
    posix_spawnattr_t attributes;
    posix_spawnattr_init(&attributes);
    posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETPGROUP);
    posix_spawnattr_setpgroup(&attributes, 0); // its own group: killpg ends what it started too

    std::vector<std::string> owned{program};
    owned.insert(owned.end(), args.begin(), args.end());
    std::vector<char*> argv;
    for (std::string& arg : owned) {
      argv.push_back(arg.data());
    }
    argv.push_back(nullptr);
    pid_t pid = 0;
    const int spawned = ::posix_spawn(&pid, program.c_str(), &actions, &attributes, argv.data(), environ);
    posix_spawn_file_actions_destroy(&actions);
    posix_spawnattr_destroy(&attributes);
    ::close(out[1]);
    ::close(err[1]);
    if (spawned != 0) {
      ::close(out[0]);
      ::close(err[0]);
      return std::unexpected("couldn't start " + program + " (" + std::strerror(spawned) + ")");
    }

    Output output;
    pollfd pipes[2] = {{out[0], POLLIN, 0}, {err[0], POLLIN, 0}};
    std::string* targets[2] = {&output.out, &output.err};
    int open = 2;
    bool timedOut = false;
    const auto until = std::chrono::steady_clock::now() + timeout;
    while (open > 0) {
      const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(until - std::chrono::steady_clock::now());
      if (left.count() <= 0) {
        timedOut = true;
        break;
      }
      const int ready = ::poll(pipes, 2, static_cast<int>(std::min<long long>(left.count(), 200)));
      if (ready < 0 && errno != EINTR) {
        break;
      }
      for (int i = 0; i < 2; ++i) {
        if (pipes[i].fd < 0 || (pipes[i].revents & (POLLIN | POLLHUP | POLLERR)) == 0) {
          continue;
        }
        char buffer[4096];
        const ssize_t got = ::read(pipes[i].fd, buffer, sizeof(buffer));
        if (got > 0) {
          targets[i]->append(buffer, static_cast<std::size_t>(got));
        } else {
          ::close(pipes[i].fd);
          pipes[i].fd = -1;
          --open;
        }
      }
    }
    // A program may close its outputs and go on, so its end is waited for apart from theirs, within the same time.
    int status = 0;
    bool ended = false;
    while (!timedOut && !ended) {
      const pid_t done = ::waitpid(pid, &status, WNOHANG);
      if (done == pid || (done < 0 && errno != EINTR)) {
        ended = true;
      } else if (std::chrono::steady_clock::now() >= until) {
        timedOut = true;
      } else {
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
      }
    }
    if (timedOut) {
      ::killpg(pid, SIGKILL);
    }
    for (pollfd& pipe : pipes) {
      if (pipe.fd >= 0) {
        ::close(pipe.fd);
      }
    }
    while (!ended && ::waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    if (timedOut) {
      return std::unexpected(program + " didn't finish within " + std::to_string(timeout.count()) + " ms");
    }
    output.exitCode = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    return output;
#endif
  }
} // namespace platform::process

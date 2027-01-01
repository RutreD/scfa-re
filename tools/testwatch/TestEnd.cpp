// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
/**
 * Runs a GoogleTest program and fails when it ends before its last test.
 *
 *     scfa_test_end <program> [<argument>...]
 *
 * ctest judges a program by its exit status alone. One that quits in the middle with 0 passed, and the tests behind
 * that point never ran. GoogleTest deletes the file that TEST_PREMATURE_EXIT_FILE names at its regular end, so this
 * program makes one, and a file that is still there afterwards says that the end was not reached.
 *
 * ctest starts each GoogleTest program through it (cmake/ScfaTests.cmake). A status that is not 0 stays as it is, and a
 * program that crashed ends this one in the same way, so that ctest names the reason as before.
 */

#include "platform/PlatformDefines.h"

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>

#if SCFA_PLATFORM_WINDOWS
#include "StartRest.h"
#else
#include <csignal>

#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace
{
  constexpr const char* kVariable = "TEST_PREMATURE_EXIT_FILE";

#if SCFA_PLATFORM_WINDOWS
  std::string OwnNumber()
  {
    return std::to_string(GetCurrentProcessId());
  }

  /**
   * GoogleTest reads the path as bytes and can lose other letters, so a folder that has some goes by its short name.
   */
  std::filesystem::path Plain(
    const std::filesystem::path& folder
  )
  {
    wchar_t text[MAX_PATH] = {};
    const DWORD length = GetShortPathNameW(folder.c_str(), text, MAX_PATH);
    return length == 0 || length >= MAX_PATH ? folder : std::filesystem::path(text);
  }

  bool Tell(
    const std::filesystem::path& file
  )
  {
    for (const wchar_t letter : file.native()) {
      if (letter > 126) {
        return false;
      }
    }
    return SetEnvironmentVariableA(kVariable, file.string().c_str()) != 0;
  }

  int Run(
    char** /*command*/
  )
  {
    PROCESS_INFORMATION child{};
    if (!scfa::testwatch::StartRest(1, "scfa_test_end", child)) {
      return 127;
    }
    WaitForSingleObject(child.hProcess, INFINITE);
    DWORD status = 1;
    (void)GetExitCodeProcess(child.hProcess, &status);
    CloseHandle(child.hProcess);
    return static_cast<int>(status);
  }
#else
  std::string OwnNumber()
  {
    return std::to_string(getpid());
  }

  std::filesystem::path Plain(
    const std::filesystem::path& folder
  )
  {
    return folder;
  }

  bool Tell(
    const std::filesystem::path& file
  )
  {
    return setenv(kVariable, file.c_str(), 1) == 0;
  }

  int gSignal = 0; ///< what ended the program

  int Run(
    char** const command
  )
  {
    const pid_t child = fork(); // Android has no posix_spawn before its level 28
    if (child == 0) {
      (void)execvp(command[0], command);
    }
    if (child <= 0) {
      std::fprintf(stderr, "scfa_test_end: %s does not start: %s\n", command[0], std::strerror(errno));
      if (child == 0) {
        _exit(127);
      }
      return 127;
    }
    (void)std::signal(SIGINT, SIG_IGN); // Ctrl+C is for ctest, which ends its tests
    int status = 0;
    while (waitpid(child, &status, 0) < 0 && errno == EINTR) {}
    if (WIFSIGNALED(status)) {
      gSignal = WTERMSIG(status);
      return 128 + gSignal;
    }
    return WEXITSTATUS(status);
  }

  /**
   * Ends as the program did, without a second core file.
   */
  void EndBySignal()
  {
    const rlimit none{};
    (void)setrlimit(RLIMIT_CORE, &none);
    (void)std::signal(gSignal, SIG_DFL);
    (void)kill(getpid(), gSignal);
  }
#endif
} // namespace

int main(
  const int count,
  char** const arguments
)
{
  if (count < 2) {
    std::fprintf(stderr, "scfa_test_end <program> [<argument>...]\n");
    return 2;
  }
  std::error_code error;
  const std::filesystem::path file =
    Plain(std::filesystem::temp_directory_path(error)) / ("scfa-test-end-" + OwnNumber());
  if (error || !(std::ofstream(file) << "0").flush() || !Tell(file)) {
    std::fprintf(
      stderr,
      "scfa_test_end: no file can be written to the folder for temporary files, so nobody would see "
      "whether the tests reach their end\n"
    );
    std::filesystem::remove(file, error);
    return 1;
  }
  int status = Run(arguments + 1);
  const bool early = std::filesystem::remove(file, error) || error;
  if (status == 0 && early) {
    std::fflush(stdout);
    std::fprintf(
      stderr,
      "scfa_test_end: %s ended with 0 before its last test, so the tests behind that point did not run\n",
      arguments[1]
    );
    status = 1;
  }
#if !SCFA_PLATFORM_WINDOWS
  if (gSignal != 0) {
    EndBySignal();
  }
#endif
  return status;
}

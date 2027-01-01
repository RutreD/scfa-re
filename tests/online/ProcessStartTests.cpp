// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later

// A program that has to end with this one doesn't start at all where the system refuses a step of that (issue #1489,
// src/platform/Process.h Child, src/platform/windows/OwnedProcess.h): it would run on, unseen, after the game.

#include <gtest/gtest.h>

#include <chrono>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

#include "platform/PlatformDefines.h"
#include "platform/Process.h"

#if SCFA_PLATFORM_WINDOWS
#include "platform/windows/OwnedProcess.h"
#elif !SCFA_PLATFORM_ANDROID // an app starts no programs
#include <cerrno>
#include <csignal>

#include <sys/wait.h>
#include <unistd.h>
#if SCFA_PLATFORM_LINUX // seccomp
#include "../linux/RefuseParentSignal.h"
#endif
#endif

#if !SCFA_PLATFORM_ANDROID // an app starts no programs
namespace
{
  using platform::process::Child;

  class ProcessStart : public ::testing::Test
  {
  protected:
    void SetUp() override
    {
      std::filesystem::remove_all(mFolder);
      std::filesystem::create_directories(mFolder);
    }

    void TearDown() override
    {
      std::error_code ignored;
      std::filesystem::remove_all(mFolder, ignored);
    }

    [[nodiscard]] std::string Log() const
    {
      return (mFolder / "program.out").string();
    }

    const std::filesystem::path mFolder = std::filesystem::temp_directory_path() / "scfa-process-start-test";
  };

#if SCFA_PLATFORM_WINDOWS
  using platform::process::gStartCalls;
  using platform::process::OwnedProcess;

  HANDLE WINAPI NoJob(
    LPSECURITY_ATTRIBUTES,
    LPCWSTR
  )
  {
    ::SetLastError(ERROR_ACCESS_DENIED);
    return nullptr;
  }

  BOOL WINAPI NoLimits(
    HANDLE,
    JOBOBJECTINFOCLASS,
    LPVOID,
    DWORD
  )
  {
    ::SetLastError(ERROR_ACCESS_DENIED);
    return FALSE;
  }

  BOOL WINAPI NoStart(
    LPCWSTR,
    LPWSTR,
    LPSECURITY_ATTRIBUTES,
    LPSECURITY_ATTRIBUTES,
    BOOL,
    DWORD,
    LPVOID,
    LPCWSTR,
    LPSTARTUPINFOW,
    LPPROCESS_INFORMATION
  )
  {
    ::SetLastError(ERROR_ACCESS_DENIED);
    return FALSE;
  }

  BOOL WINAPI NotInJob(
    HANDLE,
    HANDLE
  )
  {
    ::SetLastError(ERROR_ACCESS_DENIED);
    return FALSE;
  }

  DWORD WINAPI NotRun(
    HANDLE
  )
  {
    ::SetLastError(ERROR_ACCESS_DENIED);
    return static_cast<DWORD>(-1);
  }

  HANDLE sStarted = nullptr; // a second handle of the program that a refused start made

  BOOL WINAPI StartSeen(
    const LPCWSTR program,
    const LPWSTR line,
    const LPSECURITY_ATTRIBUTES process,
    const LPSECURITY_ATTRIBUTES thread,
    const BOOL inherit,
    const DWORD flags,
    const LPVOID environment,
    const LPCWSTR folder,
    const LPSTARTUPINFOW startup,
    const LPPROCESS_INFORMATION info
  )
  {
    const BOOL started =
      ::CreateProcessW(program, line, process, thread, inherit, flags, environment, folder, startup, info);
    if (started != FALSE) {
      const HANDLE self = ::GetCurrentProcess();
      (void)::DuplicateHandle(self, info->hProcess, self, &sStarted, 0, FALSE, DUPLICATE_SAME_ACCESS);
    }
    return started;
  }

  [[nodiscard]] std::string Shell()
  {
    wchar_t folder[MAX_PATH] = {};
    (void)::GetSystemDirectoryW(folder, MAX_PATH);
    return (std::filesystem::path(folder) / "cmd.exe").string();
  }

  [[nodiscard]] DWORD Handles()
  {
    DWORD count = 0;
    (void)::GetProcessHandleCount(::GetCurrentProcess(), &count);
    return count;
  }

  class RefusedStart : public ProcessStart
  {
  protected:
    void TearDown() override
    {
      gStartCalls = {};
      ProcessStart::TearDown();
    }

    /**
     * Starts a program that leaves a file, and says why it couldn't.
     */
    using Way = std::function<std::string(const std::filesystem::path& file)>;

    void ExpectNoProgram(
      const char* const wayName,
      const Way& way
    )
    {
      const std::filesystem::path file = mFolder / "ran";
      gStartCalls = {};
      ASSERT_EQ(way(file), "") << wayName;
      ASSERT_TRUE(std::filesystem::remove(file)) << wayName;
      const std::pair<const char*, void (*)()> steps[] = {
        {"makeJob",
         [] {
        gStartCalls.makeJob = &NoJob;
      }},
        {"setJob",
         [] {
        gStartCalls.setJob = &NoLimits;
      }},
        {"start",
         [] {
        gStartCalls.start = &NoStart;
      }},
        {"putInJob",
         [] {
        gStartCalls.putInJob = &NotInJob;
      }},
        {"letRun", [] {
        gStartCalls.letRun = &NotRun;
      }},
      };
      for (const auto& [name, refuse] : steps) {
        gStartCalls = {.start = &StartSeen};
        refuse();
        const DWORD before = Handles();
        const std::string why = way(file);
        EXPECT_NE(why.find("error 5"), std::string::npos) << wayName << " " << name << ": " << why;
        if (sStarted != nullptr) {
          EXPECT_EQ(::WaitForSingleObject(sStarted, 0), WAIT_OBJECT_0)
            << wayName << " " << name << ": it still is there";
          ::CloseHandle(std::exchange(sStarted, nullptr));
        }
        EXPECT_EQ(Handles(), before) << wayName << " " << name;
        EXPECT_FALSE(std::filesystem::exists(file)) << wayName << " " << name << ": it ran";
      }
    }
  };

  TEST_F(
    RefusedStart,
    NoStepIsPassedOver
  )
  {
    ExpectNoProgram("Child::Spawn", [this](const std::filesystem::path& file) {
      const auto child = Child::Spawn(Shell(), {"/c", "echo", "ran>" + file.string()}, mFolder.string(), Log());
      if (!child) {
        return child.error();
      }
      while ((*child)->Running()) {
        ::Sleep(5);
      }
      return std::string();
    });
    ExpectNoProgram("Run", [](const std::filesystem::path& file) {
      const auto ran =
        platform::process::Run(Shell(), {"/c", "echo", "ran>" + file.string()}, std::chrono::seconds(60));
      return ran ? std::string() : ran.error();
    });
    ExpectNoProgram("OwnedProcess", [](const std::filesystem::path& file) {
      const auto started = OwnedProcess::Start(
        {.line = L"cmd.exe /c echo ran>\"" + file.wstring() + L"\"", .priority = IDLE_PRIORITY_CLASS}
      );
      if (!started) {
        return started.error();
      }
      (void)::WaitForSingleObject(started->Process(), 60'000);
      return std::string();
    });
  }

  TEST_F(
    RefusedStart,
    AProgramThatMayOutliveThisOneNeedsNoJob
  )
  {
    gStartCalls.makeJob = &NoJob;
    const auto child = Child::Spawn(Shell(), {"/c", "exit", "7"}, mFolder.string(), Log(), true);
    ASSERT_TRUE(child.has_value()) << child.error();
    while ((*child)->Running()) {
      ::Sleep(5);
    }
    EXPECT_EQ((*child)->ExitCode(), 7);
  }

  TEST_F(
    ProcessStart,
    AnOwnedProgramEndsWithItsOwnerAndAllItStarted
  )
  {
    auto started = OwnedProcess::Start(
      {.line = L"cmd.exe /c cmd.exe /c ping -n 60 127.0.0.1", .priority = BELOW_NORMAL_PRIORITY_CLASS}
    );
    ASSERT_TRUE(started.has_value()) << started.error();
    EXPECT_EQ(::GetPriorityClass(started->Process()), static_cast<DWORD>(BELOW_NORMAL_PRIORITY_CLASS));
    HANDLE second = nullptr;
    const HANDLE self = ::GetCurrentProcess();
    ASSERT_TRUE(::DuplicateHandle(self, started->Process(), self, &second, 0, FALSE, DUPLICATE_SAME_ACCESS));
    OwnedProcess kept = std::move(*started);
    EXPECT_EQ(::WaitForSingleObject(second, 0), static_cast<DWORD>(WAIT_TIMEOUT));
    kept = {};
    EXPECT_EQ(::WaitForSingleObject(second, 10'000), WAIT_OBJECT_0);
    ::CloseHandle(second);
  }
#else
  /**
   * The descriptors that are open.
   */
  [[nodiscard]] std::ptrdiff_t Descriptors()
  {
    return std::distance(std::filesystem::directory_iterator("/dev/fd"), {});
  }

  TEST_F(
    ProcessStart,
    ARefusedProgramIsToldAtOnce
  )
  {
    const std::string shell = "/bin/sh";
    const std::vector<std::string> ran{"-c", "echo ran > ran"};
    const std::filesystem::path notOne = mFolder / "not-a-program"; // may be run, and holds none
    std::ofstream(notOne) << std::string(64, '\x01');
    std::filesystem::permissions(notOne, std::filesystem::perms::owner_all);
    const std::ptrdiff_t before = Descriptors();
    const auto noFolder = Child::Spawn(shell, ran, (mFolder / "gone").string(), Log());
    ASSERT_FALSE(noFolder.has_value());
    EXPECT_NE(noFolder.error().find("its folder can't be opened"), std::string::npos) << noFolder.error();
    const auto noProgram = Child::Spawn(notOne.string(), {}, mFolder.string(), Log());
    ASSERT_FALSE(noProgram.has_value());
    EXPECT_NE(noProgram.error().find("it can't be run"), std::string::npos) << noProgram.error();
    EXPECT_EQ(Descriptors(), before);
    EXPECT_FALSE(std::filesystem::exists(mFolder / "ran"));

    const auto child = Child::Spawn(shell, ran, mFolder.string(), Log());
    ASSERT_TRUE(child.has_value()) << child.error();
    while ((*child)->Running()) {
      (void)::usleep(2000);
    }
    EXPECT_EQ((*child)->ExitCode(), 0);
    EXPECT_TRUE(std::filesystem::exists(mFolder / "ran"));
    EXPECT_EQ(Descriptors(), before);
  }

#if SCFA_PLATFORM_LINUX // seccomp
  TEST_F(
    ProcessStart,
    NoneStartsThatTheSystemWontEndWithThisOne
  )
  {
    const pid_t game = ::fork();
    ASSERT_GE(game, 0);
    if (game == 0) {
      if (!RefuseParentSignal()) {
        ::_exit(3);
      }
      const auto child = Child::Spawn("/bin/sh", {"-c", "echo ran > ran"}, mFolder.string(), Log());
      const bool told = !child && child.error().find("the system can't end it with this program") != std::string::npos;
      const bool gone = ::waitpid(-1, nullptr, 0) < 0 && errno == ECHILD;
      ::_exit(told ? (gone ? 0 : 2) : 1);
    }
    int status = 0;
    ASSERT_EQ(::waitpid(game, &status, 0), game);
    ASSERT_TRUE(WIFEXITED(status));
    EXPECT_EQ(WEXITSTATUS(status), 0) << "1: it started, 2: a child is left, 3: no seccomp here";
    EXPECT_FALSE(std::filesystem::exists(mFolder / "ran"));
  }
#endif
#endif
} // namespace
#endif

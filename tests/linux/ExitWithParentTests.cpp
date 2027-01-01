// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (issue #720): a hidden program the game starts (its simulating program, a replay's
// keyframe preparer) ends with the game, also when the game is killed (platform/posix/SystemPosix.h ExitWithParent).

#include <gtest/gtest.h>

#include <cerrno>
#include <csignal>
#include <system_error>

#include <poll.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

#include "platform/PlatformDefines.h"
#include "platform/posix/SystemPosix.h"
#if SCFA_PLATFORM_LINUX // seccomp
#include "RefuseParentSignal.h"
#endif

TEST(
  ExitWithParent,
  AProgramEndsWhenTheOneThatStartedItIsKilled
)
{
  int alive[2] = {-1, -1}; // the program holds its writing end, so it reads as closed once the program is gone
  int ready[2] = {-1, -1};
  ASSERT_EQ(::pipe(alive), 0);
  ASSERT_EQ(::pipe(ready), 0);
  const pid_t game = ::fork();
  ASSERT_GE(game, 0);
  if (game == 0) {
    const pid_t self = ::getpid();
    const pid_t program = ::fork();
    if (program == 0) {
      if (platform::posix::ExitWithParent(static_cast<int>(self))) {
        ::_exit(1);
      }
      (void)!::write(ready[1], "r", 1);
      (void)::sleep(60); // ended long before, else the test has failed by now
      ::_exit(1);
    }
    char byte = 0;
    (void)!::read(ready[0], &byte, 1);
    (void)::kill(self, SIGKILL);
    ::_exit(1);
  }
  (void)::close(alive[1]);
  (void)::close(ready[1]);
  int status = 0;
  ASSERT_EQ(::waitpid(game, &status, 0), game);
  EXPECT_TRUE(WIFSIGNALED(status) && WTERMSIG(status) == SIGKILL);
  pollfd watch{alive[0], POLLIN, 0};
  EXPECT_EQ(::poll(&watch, 1, 10'000), 1) << "the program still runs 10 s after its parent was killed";
  (void)::close(alive[0]);
  (void)::close(ready[0]);
}

#if !SCFA_PLATFORM_ANDROID // its emulator for the tests takes no seccomp filter
/**
 * A program that the system wouldn't end with its parent is told so, and can end at once instead of running unseen
 * (issue #1489).
 */
TEST(
  ExitWithParent,
  ARefusalIsToldToTheProgram
)
{
  const pid_t self = ::getpid();
  const pid_t program = ::fork();
  ASSERT_GE(program, 0);
  if (program == 0) {
#if SCFA_PLATFORM_MACOS // the system refuses the thread that waits there, then the kqueue it would wait on
    const int before = ::dup(0);
    (void)::close(before);
    const std::error_code refused = platform::posix::ExitWithParent(
      static_cast<int>(self), [](pthread_t*, const pthread_attr_t*, void* (*)(void*), void*) {
      return EAGAIN;
    }
    );
    const int after = ::dup(0); // the same number: nothing was left open
    const rlimit none{0, 0};
    if (refused.value() != EAGAIN || after != before || ::setrlimit(RLIMIT_NOFILE, &none) != 0) {
      ::_exit(1);
    }
    ::_exit(platform::posix::ExitWithParent(static_cast<int>(self)).value() == EMFILE ? 0 : 1);
#else
    if (!RefuseParentSignal()) {
      ::_exit(3);
    }
    ::_exit(platform::posix::ExitWithParent(static_cast<int>(self)).value() == EPERM ? 0 : 1);
#endif
  }
  int status = 0;
  ASSERT_EQ(::waitpid(program, &status, 0), program);
  ASSERT_TRUE(WIFEXITED(status));
  EXPECT_EQ(WEXITSTATUS(status), 0) << "1: it wasn't told, 3: no seccomp here";
}
#endif

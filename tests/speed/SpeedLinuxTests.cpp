// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The requests of Linux (platform/linux/SpeedLinux.cpp): with a stand-in for GameMode's library (StandInGameMode.cpp),
// and with the real services where they run: the last two tests read the state back from them.

#include <gtest/gtest.h>

#include <dlfcn.h>
#include <sched.h>
#include <unistd.h>

#include <cstdlib>
#include <memory>
#include <string>

#include "platform/linux/SystemBus.h"
#include "platform/speed/Speed.h"

namespace
{
  using platform::linux_desktop::SystemBus;
  using platform::speed::Need;
  using platform::speed::Request;

  constexpr Need kMatch{.speed = true, .display = true, .match = true};

  /**
   * As StandInGameMode.cpp has it.
   */
  struct StandIn
  {
    int status;
    bool takesProcessors;
    int starts;
    int ends;
    cpu_set_t before;
  };

  [[nodiscard]] std::unique_ptr<Request> Speed()
  {
    auto requests = platform::speed::SystemRequests();
    EXPECT_EQ(requests.size(), 1U);
    return std::move(requests.at(0));
  }

  [[nodiscard]] bool EveryProcessorIsOurs()
  {
    cpu_set_t processors;
    CPU_ZERO(&processors);
    return ::sched_getaffinity(0, sizeof(processors), &processors) == 0 &&
      CPU_COUNT(&processors) == ::sysconf(_SC_NPROCESSORS_ONLN);
  }

  /**
   * As the desktop's menu does.
   */
  void Pick(
    const std::string& profile
  )
  {
    ASSERT_EQ(std::system(("powerprofilesctl set " + profile).c_str()), 0);
  }

  class SpeedLinux : public testing::Test
  {
  protected:
    void SetUp() override
    {
      library = ::dlopen("libgamemode.so.0", RTLD_NOW | RTLD_LOCAL);
      if (library != nullptr) {
        standIn = static_cast<StandIn*>(::dlsym(library, "stand_in_game_mode"));
      }
      if (standIn != nullptr) {
        *standIn = {};
      }
    }

    void* library = nullptr;
    StandIn* standIn = nullptr;
  };

#define NEEDS_THE_STAND_IN()                                                                                           \
  if (standIn == nullptr || !EveryProcessorIsOurs()) {                                                                 \
    GTEST_SKIP() << "the library is a real one, or this program may not use every processor";                          \
  }
} // namespace

TEST_F(
  SpeedLinux,
  GameModeIsAskedOnceAndLetGoOnce
)
{
  NEEDS_THE_STAND_IN();
  const std::unique_ptr<Request> speed = Speed();
  const Request::Answer answer = speed->Ask(kMatch);
  EXPECT_TRUE(answer.held);
  EXPECT_EQ(answer.says, "GameMode");
  EXPECT_TRUE(speed->Ask({.speed = true, .others = true}).held) << "a change of the need asks nothing again";
  EXPECT_TRUE(speed->Look().held);
  EXPECT_EQ(standIn->starts, 1);
  speed->GiveBack();
  EXPECT_EQ(standIn->ends, 1);
  EXPECT_TRUE(speed->Ask(kMatch).held);
  EXPECT_EQ(standIn->starts, 2);
  speed->GiveBack();
}

TEST_F(
  SpeedLinux,
  WhatThePlayerStartedStaysThePlayers
)
{
  NEEDS_THE_STAND_IN();
  standIn->status = 2;
  const std::unique_ptr<Request> speed = Speed();
  const Request::Answer answer = speed->Ask(kMatch);
  EXPECT_FALSE(answer.held);
  EXPECT_EQ(answer.says, "the player started the game with GameMode");
  EXPECT_EQ(standIn->starts, 0);
  EXPECT_EQ(standIn->ends, 0);
}

TEST_F(
  SpeedLinux,
  ADaemonThatTakesProcessorsIsLetGo
)
{
  NEEDS_THE_STAND_IN();
  if (::sysconf(_SC_NPROCESSORS_ONLN) < 2) {
    GTEST_SKIP() << "one processor";
  }
  standIn->takesProcessors = true;
  const std::unique_ptr<Request> speed = Speed();
  const Request::Answer answer = speed->Ask(kMatch);
  EXPECT_TRUE(answer.says.contains("GameMode took processors away")) << answer.says;
  EXPECT_EQ(standIn->starts, 1);
  EXPECT_EQ(standIn->ends, 1);
  EXPECT_TRUE(EveryProcessorIsOurs());
  if (answer.held) {
    speed->GiveBack(); // a power profile of this computer
  }
}

TEST_F(
  SpeedLinux,
  ADaemonThatTakesProcessorsLaterIsLetGo
)
{
  NEEDS_THE_STAND_IN();
  if (::sysconf(_SC_NPROCESSORS_ONLN) < 2) {
    GTEST_SKIP() << "one processor";
  }
  const std::unique_ptr<Request> speed = Speed();
  EXPECT_TRUE(speed->Ask(kMatch).held);
  cpu_set_t one;
  CPU_ZERO(&one);
  for (int processor = 0; processor < CPU_SETSIZE; ++processor) {
    if (CPU_ISSET(processor, &standIn->before)) {
      CPU_SET(processor, &one);
      break;
    }
  }
  ASSERT_EQ(::sched_setaffinity(0, sizeof(one), &one), 0);
  const Request::Answer answer = speed->Look();
  EXPECT_FALSE(answer.held);
  EXPECT_TRUE(answer.says.contains("GameMode took processors away")) << answer.says;
  EXPECT_EQ(standIn->ends, 1);

  // Neither another window in front nor the next match asks for it again.
  ASSERT_EQ(::sched_setaffinity(0, sizeof(standIn->before), &standIn->before), 0);
  EXPECT_FALSE(speed->Ask({.speed = true, .others = true, .match = true}).held);
  speed->Over();
  const Request::Answer next = speed->Ask(kMatch);
  EXPECT_TRUE(next.says.starts_with("GameMode took processors away")) << next.says;
  EXPECT_EQ(standIn->starts, 1);
  if (next.held) {
    speed->GiveBack(); // a power profile of this computer
  }
}

TEST_F(
  SpeedLinux,
  WithoutADaemonTheLogSaysWhy
)
{
  NEEDS_THE_STAND_IN();
  standIn->status = -1;
  const std::unique_ptr<Request> speed = Speed();
  const Request::Answer answer = speed->Ask(kMatch);
  EXPECT_TRUE(answer.says.starts_with("without GameMode (nobody answers); ")) << answer.says;
  EXPECT_EQ(standIn->starts, 0);
  if (answer.held) {
    speed->GiveBack();
  }
}

/**
 * GameMode's own library and daemon.
 */
TEST_F(
  SpeedLinux,
  TheRealGameModeHasTheProgramWhileItIsHeld
)
{
  if (library == nullptr || standIn != nullptr) {
    GTEST_SKIP() << "no GameMode here";
  }
  const auto status = reinterpret_cast<int (*)()>(::dlsym(library, "real_gamemode_query_status"));
  ASSERT_NE(status, nullptr);
  if (status() < 0) {
    GTEST_SKIP() << "GameMode's daemon doesn't answer";
  }
  EXPECT_EQ(status(), 0);
  const std::unique_ptr<Request> speed = Speed();
  const Request::Answer answer = speed->Ask(kMatch);
  if (answer.says == "GameMode") {
    EXPECT_EQ(status(), 2);
    EXPECT_TRUE(speed->Look().held);
    speed->GiveBack();
  } else { // on a processor with two kinds of cores, or two groups of them, it pins the game's threads
    EXPECT_TRUE(answer.says.contains("GameMode took processors away")) << answer.says;
    EXPECT_TRUE(EveryProcessorIsOurs());
    if (answer.held) {
      speed->GiveBack();
    }
  }
  EXPECT_EQ(status(), 0);
}

/**
 * power-profiles-daemon.
 */
TEST_F(
  SpeedLinux,
  ThePerformanceProfileIsHeldUntilItIsGivenBack
)
{
  if (standIn != nullptr) {
    standIn->status = -1; // so that the profile is asked for
  } else if (library != nullptr) {
    GTEST_SKIP() << "GameMode comes first";
  }
  constexpr SystemBus::Service kProfiles{
    "net.hadess.PowerProfiles", "/net/hadess/PowerProfiles", "net.hadess.PowerProfiles"
  };
  auto bus = SystemBus::Open();
  if (!bus.has_value()) {
    GTEST_SKIP() << "no system bus: " << bus.error();
  }
  const auto active = [&] {
    return (*bus)->Text(kProfiles, "ActiveProfile").value_or("");
  };
  const std::string before = active();
  if (before.empty()) {
    GTEST_SKIP() << "no power profiles";
  }
  const std::unique_ptr<Request> speed = Speed();
  const Request::Answer answer = speed->Ask(kMatch);
  if (before == "power-saver") {
    EXPECT_FALSE(answer.held);
    EXPECT_TRUE(platform::speed::SystemSavesPower());
    return;
  }
  EXPECT_FALSE(platform::speed::SystemSavesPower());
  if (!answer.held) {
    GTEST_SKIP() << answer.says;
  }
  EXPECT_EQ(active(), "performance");
  EXPECT_TRUE(speed->Look().held);
  speed->GiveBack();
  EXPECT_EQ(active(), before);

  // A player who picks a profile keeps it for the rest of the match, also after another window was in front.
  EXPECT_TRUE(speed->Ask(kMatch).held);
  Pick(before);
  EXPECT_FALSE(speed->Look().held);
  EXPECT_FALSE(speed->Ask({.speed = true, .others = true, .match = true}).held);
  EXPECT_EQ(active(), before);
  speed->Over();

  // A program that is gone gives back as well: the connection is all that holds it.
  EXPECT_TRUE(speed->Ask(kMatch).held);
  EXPECT_EQ(active(), "performance");
}

// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The requests of Windows (platform/windows/SpeedWindows.cpp), read back from Windows before, during and after.

#include <gtest/gtest.h>

#include <Windows.h>

#include <format>
#include <memory>
#include <optional>
#include <string>

#include "platform/speed/Speed.h"

namespace
{
  using platform::speed::Need;
  using platform::speed::Request;

  [[nodiscard]] std::unique_ptr<Request> Find(
    const std::string& name
  )
  {
    for (std::unique_ptr<Request>& request : platform::speed::SystemRequests()) {
      if (request->Name() == name) {
        return std::move(request);
      }
    }
    return nullptr;
  }

  /**
   * What Windows says about this process's speed. Windows 11 of 2021 and older versions don't tell.
   */
  [[nodiscard]] std::optional<PROCESS_POWER_THROTTLING_STATE> Throttling()
  {
    PROCESS_POWER_THROTTLING_STATE state{
      .Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION, .ControlMask = 0, .StateMask = 0
    };
    if (::GetProcessInformation(::GetCurrentProcess(), ProcessPowerThrottling, &state, sizeof(state)) == FALSE) {
      return std::nullopt;
    }
    return state;
  }

  /**
   * Whether Windows comes to say that the process decides `control` and nothing of it is throttled: it applies a
   * request a moment after the call.
   */
  [[nodiscard]] bool Comes(
    const ULONG control
  )
  {
    for (int tries = 0; tries < 100; ++tries) {
      const std::optional<PROCESS_POWER_THROTTLING_STATE> now = Throttling();
      if (now.has_value() && now->ControlMask == control && now->StateMask == 0U) {
        return true;
      }
      ::Sleep(50);
    }
    return false;
  }
} // namespace

TEST(
  SpeedWindows,
  FullSpeedIsAskedAndGivenBack
)
{
  const std::unique_ptr<Request> request = Find("full speed behind other windows");
  ASSERT_NE(request, nullptr);
  const std::optional<PROCESS_POWER_THROTTLING_STATE> before = Throttling();
  const Request::Answer answer = request->Ask({.speed = true});
  if (!answer.held && answer.says.contains(std::format("error {}", ERROR_INVALID_PARAMETER))) {
    request->GiveBack();
    GTEST_SKIP() << "this Windows is older than the request"; // it came with Windows 10 1709
  }
  EXPECT_TRUE(answer.held) << answer.says;
  if (!before.has_value()) {
    request->GiveBack();
    GTEST_SKIP() << "Windows took the request, but this version doesn't tell what it holds";
  }
  EXPECT_EQ(before->ControlMask, 0U);
  const ULONG timer =
    answer.says == "with the millisecond timer" ? PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION : 0U;
  EXPECT_TRUE(Comes(PROCESS_POWER_THROTTLING_EXECUTION_SPEED | timer));
  EXPECT_TRUE(request->Look().held);
  request->GiveBack();
  EXPECT_TRUE(Comes(0U));
}

TEST(
  SpeedWindows,
  TheComputerStaysAwakeUntilItIsGivenBack
)
{
  const std::unique_ptr<Request> request = Find("no sleep");
  ASSERT_NE(request, nullptr);
  // Windows answers a request with what the thread held before it.
  const auto held = [] {
    const EXECUTION_STATE state = ::SetThreadExecutionState(ES_CONTINUOUS);
    (void)::SetThreadExecutionState(state);
    return state & (ES_SYSTEM_REQUIRED | ES_DISPLAY_REQUIRED);
  };
  EXPECT_EQ(held(), 0U);
  EXPECT_TRUE(request->Ask({.speed = true, .display = true}).held);
  EXPECT_EQ(held(), EXECUTION_STATE{ES_SYSTEM_REQUIRED | ES_DISPLAY_REQUIRED});
  EXPECT_TRUE(request->Ask({.speed = true, .others = true}).held);
  EXPECT_EQ(held(), EXECUTION_STATE{ES_SYSTEM_REQUIRED});
  request->GiveBack();
  EXPECT_EQ(held(), 0U);
}

TEST(
  SpeedWindows,
  ThePowerSaverIsReadFromWindows
)
{
  SYSTEM_POWER_STATUS status{};
  ASSERT_NE(::GetSystemPowerStatus(&status), FALSE);
  EXPECT_EQ(platform::speed::SystemSavesPower(), status.SystemStatusFlag == 1);
}

// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/app/MainDisplay.h"

#include <optional>
#include <string>
#include <tuple>
#include <type_traits>
#include <utility>

#include "moho/app/AppRuntimeTypes.h"
#include "platform/Display.h"
#include "platform/shell/window.h"
#include "scfa/core/utils/Logging.h"

const moho::MainDisplay& moho::APP_MainDisplay()
{
  platform::window::Handle const window =
    sMainWindow != nullptr ? static_cast<ShellTopLevelWindow*>(sMainWindow)->GetPlatformWindow() : nullptr;
  const std::tuple now{
    window,
    platform::window::DisplaysVersion(),
    platform::window::WindowDisplaysVersion(),
    platform::window::DisplayScale(window)
  };
  static std::optional<std::remove_const_t<decltype(now)>> sSeen;
  static MainDisplay sDisplay;
  static std::string sLogged;
  if (sSeen == now) {
    return sDisplay;
  }
  sSeen = now;
  sDisplay.record = platform::window::DescribeDisplay(window);
  sDisplay.judgement = scfa::view::JudgeDisplay(sDisplay.record);
  if (std::string line = scfa::view::Describe(sDisplay.record, sDisplay.judgement); line != sLogged) {
    sLogged = std::move(line);
    scfa::Logf("display: the game is on %s", sLogged.c_str());
  }
  return sDisplay;
}

// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "scfa/view/DisplayKind.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <string_view>

namespace scfa::view
{
  namespace
  {
    constexpr int kTelevisionShortSide = 500; // millimetres

    /**
     * Whether a display gives no size, or its shape in place of one: 16 x 9 cm for 16:9.
     */
    [[nodiscard]] bool IsNoTrueSize(
      const Extent& millimetres
    ) noexcept
    {
      if (millimetres.width <= 0 || millimetres.height <= 0) {
        return true;
      }
      constexpr std::array<Extent, 5> kShapes{{{16, 9}, {16, 10}, {21, 9}, {4, 3}, {5, 4}}};
      return std::ranges::any_of(kShapes, [&](const Extent& shape) {
        return millimetres == shape || millimetres == Extent{shape.width * 10, shape.height * 10};
      });
    }

    [[nodiscard]] std::string_view NameOf(
      const DisplayKind kind
    ) noexcept
    {
      switch (kind) {
      case DisplayKind::Television:
        return "a television";
      case DisplayKind::Hand:
        return "held in the hand";
      case DisplayKind::Monitor:
        break;
      }
      return "a monitor";
    }

    [[nodiscard]] std::string_view NameOf(
      const DisplaySign sign
    ) noexcept
    {
      switch (sign) {
      case DisplaySign::SystemOfTelevision:
        return "the system runs on one";
      case DisplaySign::BuiltIn:
        return "it is built in";
      case DisplaySign::Name:
        return "its name says so";
      case DisplaySign::DisplayPort:
        return "it is connected over DisplayPort";
      case DisplaySign::Size:
        return "it is that large";
      case DisplaySign::NoTrueSize:
        return "it gives no true size";
      case DisplaySign::None:
        break;
      }
      return "nothing speaks for a television";
    }
  } // namespace

  DisplayJudgement JudgeDisplay(
    const DisplayRecord& display
  ) noexcept
  {
    if (display.systemRunsOnTelevision) {
      return {DisplayKind::Television, DisplaySign::SystemOfTelevision};
    }
    if (display.connection == Connection::BuiltIn) {
      return {display.gameTakesFingers ? DisplayKind::Hand : DisplayKind::Monitor, DisplaySign::BuiltIn};
    }
    if (display.name.contains("TV")) {
      return {DisplayKind::Television, DisplaySign::Name};
    }
    if (display.connection == Connection::DisplayPort) {
      return {DisplayKind::Monitor, DisplaySign::DisplayPort};
    }
    if (display.millimetres && IsNoTrueSize(*display.millimetres)) {
      return {DisplayKind::Television, DisplaySign::NoTrueSize};
    }
    if (
      display.millimetres && std::min(display.millimetres->width, display.millimetres->height) >= kTelevisionShortSide
    ) {
      return {DisplayKind::Television, DisplaySign::Size};
    }
    return {DisplayKind::Monitor, DisplaySign::None};
  }

  const DisplayRecord& FartherOf(
    const DisplayRecord& one,
    const DisplayRecord& other
  ) noexcept
  {
    const auto isTelevision = [](const DisplayRecord& display) {
      return JudgeDisplay(display).kind == DisplayKind::Television;
    };
    return isTelevision(other) && !isTelevision(one) ? other : one;
  }

  std::string Describe(
    const DisplayRecord& display,
    const DisplayJudgement& judgement
  )
  {
    const std::string size = display.millimetres
      ? std::format("{}x{} mm", display.millimetres->width, display.millimetres->height)
      : "size not known";
    return std::format(
      "\"{}\", {}x{} at {} %, {:.2f} Hz, {}: {}, as {}",
      display.name,
      display.pixels.width,
      display.pixels.height,
      std::lround(display.scale * 100.0f),
      display.rate,
      size,
      NameOf(judgement.kind),
      NameOf(judgement.sign)
    );
  }
} // namespace scfa::view

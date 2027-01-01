// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "platform/macos/DisplayFacts.h"

#include <array>
#include <cmath>
#include <cstdint>
#include <utility>

#include <CoreGraphics/CoreGraphics.h>

#include "scfa/view/DisplayKind.h"

namespace platform::window::mac
{
  std::optional<scfa::view::Extent> SizeFromDisplay(
    const double widthMillimetres,
    const double heightMillimetres,
    const double widthPoints
  )
  {
    constexpr double kMadeUpMillimetresOfAPoint = 2.54 / 72.0 * 10.0;
    if (std::abs(widthMillimetres - widthPoints * kMadeUpMillimetresOfAPoint) < 1.0) {
      return std::nullopt;
    }
    return scfa::view::Extent{
      static_cast<int>(std::lround(widthMillimetres)), static_cast<int>(std::lround(heightMillimetres))
    };
  }

  void AddDisplayFacts(
    const Place& wanted,
    scfa::view::DisplayRecord& display
  )
  {
    std::optional<scfa::view::DisplayRecord> found; // two of them where both show the same picture
    std::array<CGDirectDisplayID, 32> ids{};
    std::uint32_t count = 0;
    if (CGGetOnlineDisplayList(static_cast<std::uint32_t>(ids.size()), ids.data(), &count) != kCGErrorSuccess) {
      return;
    }
    for (std::uint32_t index = 0; index < count; ++index) {
      const CGRect place = CGDisplayBounds(ids[index]);
      if (static_cast<int>(place.origin.x) != wanted.x || static_cast<int>(place.origin.y) != wanted.y) {
        continue;
      }
      scfa::view::DisplayRecord one = display;
      if (CGDisplayMirrorsDisplay(ids[index]) != kCGNullDirectDisplay) {
        one.name.clear(); // SDL has the other one's
      }
      if (CGDisplayIsBuiltin(ids[index]) != 0) {
        one.connection = scfa::view::Connection::BuiltIn;
      }
      const CGSize size = CGDisplayScreenSize(ids[index]);
      one.millimetres = SizeFromDisplay(size.width, size.height, place.size.width);
      found = found ? FartherOf(*found, one) : one;
    }
    if (found) {
      display = *std::move(found);
    }
  }
} // namespace platform::window::mac

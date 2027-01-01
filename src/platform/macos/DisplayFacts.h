// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (issue #1113): what macOS knows of a display beside SDL.

#include <optional>

#include "platform/macos/RefreshRate.h"
#include "scfa/view/DisplayRecord.h"

namespace platform::window::mac
{
  /**
   * @brief Adds to the record of the display at a place whether it is built in, and its size.
   */
  void AddDisplayFacts(const Place& wanted, scfa::view::DisplayRecord& display);

  /**
   * @brief A display's size as macOS gives it, in millimetres. Nothing when macOS made it up from the points, which it
   * does for a display without an EDID.
   * @see https://developer.apple.com/documentation/coregraphics/cgdisplayscreensize(_:)
   */
  [[nodiscard]] std::optional<scfa::view::Extent>
  SizeFromDisplay(double widthMillimetres, double heightMillimetres, double widthPoints);
} // namespace platform::window::mac

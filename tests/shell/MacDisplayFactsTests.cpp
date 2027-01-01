// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Which sizes of a display macOS has from the display (src/platform/macos/DisplayFacts.h).

#include "platform/macos/DisplayFacts.h"

#include <gtest/gtest.h>

namespace
{
  using platform::window::mac::SizeFromDisplay;
  using scfa::view::Extent;

  TEST(
    MacDisplayFacts,
    ASizeMadeUpFromThePointsIsNone
  )
  {
    EXPECT_FALSE(SizeFromDisplay(677.33, 381.0, 1920.0)); // 72 points to an inch
    EXPECT_EQ(SizeFromDisplay(597.0, 336.0, 2560.0), (Extent{597, 336}));
    EXPECT_EQ(SizeFromDisplay(0.0, 0.0, 1920.0), (Extent{})); // a projector: as the display gives it
  }
} // namespace

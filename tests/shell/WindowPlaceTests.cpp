// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Where a tool window opens whose saved place may be on a display that is gone (src/moho/app/WindowPlace.h, issue
// #1286).
#include "moho/app/WindowPlace.h"

#include <array>

#include <gtest/gtest.h>

namespace
{
  using moho::PlaceOnDisplays;
  using moho::WindowArea;

  constexpr std::array<WindowArea, 1> kOne{{{0, 0, 1920, 1080}}};
  constexpr std::array<WindowArea, 2> kTwo{{{0, 0, 1920, 1080}, {1920, 0, 2560, 1440}}};

  TEST(
    WindowPlace,
    AWindowOfADisplayThatIsGoneMovesOntoTheOneLeft
  )
  {
    constexpr WindowArea saved{2100, 200, 800, 600};
    EXPECT_EQ(PlaceOnDisplays(saved, kTwo), saved);
    EXPECT_EQ(PlaceOnDisplays(saved, kOne), (WindowArea{1120, 200, 800, 600}));
    EXPECT_EQ(PlaceOnDisplays({-900, 1500, 800, 600}, kOne), (WindowArea{0, 480, 800, 600}));
    // Windows' place of a minimized window
    EXPECT_EQ(PlaceOnDisplays({-32000, -32000, 800, 600}, kTwo), (WindowArea{0, 0, 800, 600}));
  }

  TEST(
    WindowPlace,
    AWindowThatCanBeDraggedStaysWhereItWasLeft
  )
  {
    for (const WindowArea saved : {
           WindowArea{-700, 100, 800, 600}, // 100 of its title bar are seen
           WindowArea{1840, 100, 800, 600},
           WindowArea{500, 1060, 800, 600}, // the title bar alone
           WindowArea{-8, -8, 1936, 1056},  // maximized
         }) {
      EXPECT_EQ(PlaceOnDisplays(saved, kOne), saved) << saved.x << "," << saved.y;
    }
    EXPECT_EQ(PlaceOnDisplays({500, -300, 800, 600}, kOne), (WindowArea{500, 0, 800, 600})) << "its title bar is above";
  }

  TEST(
    WindowPlace,
    ALargeWindowAndAnUnknownSizeStartAtTheNearEdge
  )
  {
    EXPECT_EQ(PlaceOnDisplays({5000, 0, 2400, 1300}, kOne), (WindowArea{0, 0, 2400, 1300}));
    EXPECT_EQ(PlaceOnDisplays({5000, 300, -1, -1}, kOne), (WindowArea{1840, 300, -1, -1}));
    EXPECT_EQ(PlaceOnDisplays({5000, 0, 10, 10}, {}), (WindowArea{5000, 0, 10, 10})) << "no display known";
  }
} // namespace

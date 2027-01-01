// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The network panel's own scale (Menu Settings' "ICE debug panel size", src/moho/app/NetworkPanel.h): a percent
// picks the scale, 0 or no choice follows the profile's UI scale, and both stay in the range their options offer.
// And how far the wheel scrolls its tabs (NetworkPanelScroll.h).

#include "moho/app/NetworkPanel.h"
#include "moho/app/NetworkPanelScroll.h"

#include <limits>
#include <optional>
#include <gtest/gtest.h>

namespace
{
  TEST(
    NetworkPanelScale,
    APercentPicksTheScaleAndZeroFollowsTheUiScale
  )
  {
    EXPECT_FLOAT_EQ(moho::NETPANEL_Scale(50.0, 1.5), 0.5f);
    EXPECT_FLOAT_EQ(moho::NETPANEL_Scale(100.0, 1.5), 1.0f);
    EXPECT_FLOAT_EQ(moho::NETPANEL_Scale(300.0, 1.5), 3.0f);
    EXPECT_FLOAT_EQ(moho::NETPANEL_Scale(0.0, 1.5), 1.5f);
    EXPECT_FLOAT_EQ(moho::NETPANEL_Scale(std::nullopt, 1.25), 1.25f);
    EXPECT_FLOAT_EQ(moho::NETPANEL_Scale(std::nullopt, std::nullopt), 1.0f);
  }

  TEST(
    NetworkPanelScale,
    AValueOutsideTheOptionsStaysInRange
  )
  {
    const double nan = std::numeric_limits<double>::quiet_NaN();
    EXPECT_FLOAT_EQ(moho::NETPANEL_Scale(10.0, 1.0), 0.5f);
    EXPECT_FLOAT_EQ(moho::NETPANEL_Scale(1000.0, 1.0), 3.0f);
    EXPECT_FLOAT_EQ(moho::NETPANEL_Scale(-50.0, 2.0), 2.0f);
    EXPECT_FLOAT_EQ(moho::NETPANEL_Scale(nan, 2.0), 2.0f);
    EXPECT_FLOAT_EQ(moho::NETPANEL_Scale(std::nullopt, 9.0), 4.0f);
    EXPECT_FLOAT_EQ(moho::NETPANEL_Scale(std::nullopt, nan), 1.0f);
  }

  TEST(
    NetworkPanelScale,
    UsesAFullLogPageAsTheReferenceForEveryTab
  )
  {
    const auto full = moho::NETPANEL_Layout(1870, 1050, 8, 20, 6);
    EXPECT_FLOAT_EQ(full.fit, 1.0f);
    EXPECT_EQ(full.columns, 120);
    EXPECT_EQ(full.LogLines(2), 18);

    // 26 rows at 60 pixels plus both margins, independent of peer count, selection or warnings.
    const auto limited = moho::NETPANEL_Layout(1870, 1050, 24, 60, 18);
    EXPECT_FLOAT_EQ(limited.fit, 1050.0f / 1596.0f);
    EXPECT_EQ(limited.rows, 26);
    EXPECT_EQ(limited.LogLines(2), 18);
    EXPECT_EQ(limited.LogLines(3), 17); // a wrapped header costs a line, not a change of scale
  }

  TEST(
    NetworkPanelScale,
    ShortWindowsKeepAtLeastHalfTheChosenSizeAndShowFewerLines
  )
  {
    const auto shortWindow = moho::NETPANEL_Layout(1230, 690, 24, 60, 18);
    EXPECT_FLOAT_EQ(shortWindow.fit, 0.5f);
    EXPECT_EQ(shortWindow.rows, 22);
    EXPECT_EQ(shortWindow.LogLines(2), 14);
    const auto narrow = moho::NETPANEL_Layout(800, 690, 24, 60, 18);
    EXPECT_FLOAT_EQ(narrow.fit, 0.5f);
    EXPECT_LT(narrow.columns, 80);
    EXPECT_LE((narrow.columns * 24 + 36) * narrow.fit, 800);
    EXPECT_LE((narrow.rows * 60 + 36) * narrow.fit, 690);
  }

  TEST(
    NetworkPanelScale,
    ScrollsListsFromTheTopAndLogsFromTheEnd
  )
  {
    const auto peers = moho::NETPANEL_Page(24, 14, 0, false);
    EXPECT_EQ(peers.first, 0);
    EXPECT_EQ(peers.last, 14);
    EXPECT_EQ(peers.limit, 10);
    const auto bottom = moho::NETPANEL_Page(24, 14, 14, false);
    EXPECT_EQ(bottom.first, 10);
    EXPECT_EQ(bottom.last, 24);
    const auto fewer = moho::NETPANEL_Page(4, 14, bottom.scroll, false);
    EXPECT_EQ(fewer.scroll, 0);
    EXPECT_EQ(fewer.last, 4);
    const auto newest = moho::NETPANEL_Page(24, 14, 0, true);
    EXPECT_EQ(newest.first, 10);
    EXPECT_EQ(newest.last, 24);
    const auto oldest = moho::NETPANEL_Page(24, 14, 12, true);
    EXPECT_EQ(oldest.first, 0);
    EXPECT_EQ(oldest.last, 14);
  }

  /**
   * Issue #1440: a touchpad gives a turn in many small parts.
   */
  TEST(
    NetworkPanelScroll,
    NetworkPanelAccumulatesSmallWheelTurns
  )
  {
    for (const bool log : {false, true}) {
      const float down = log ? 1.0f : -1.0f; // the log counts back from its newest line
      moho::NetworkPanelScroll whole;
      moho::NetworkPanelScroll parts;
      whole.Open(log);
      parts.Open(log);
      for (int notch = 1; notch <= 4; ++notch) {
        whole.Turn(down);
        for (int part = 0; part < 256; ++part) {
          parts.Turn(down / 256.0f);
          parts.Turn(0.0f); // a turn sideways
        }
        EXPECT_EQ(whole.Rows(), notch * 3);
        EXPECT_EQ(parts.Rows(), whole.Rows());
      }
      for (int part = 0; part < 256; ++part) {
        parts.Turn(-down / 256.0f);
      }
      EXPECT_EQ(parts.Rows(), 9);
      whole.Turn(-100.0f * down);
      EXPECT_EQ(whole.Rows(), 0);
    }
  }

  TEST(
    NetworkPanelScroll,
    ATabTakesNothingFromTheOneBefore
  )
  {
    moho::NetworkPanelScroll scroll;
    scroll.Open(true);
    scroll.Turn(2.0f);
    scroll.Turn(0.15f); // just below half a row
    scroll.Open(false);
    EXPECT_EQ(scroll.Rows(), 0);
    scroll.Turn(-0.15f);
    scroll.Turn(-0.01f);
    EXPECT_EQ(scroll.Rows(), 0);
    scroll.Turn(-0.01f);
    EXPECT_EQ(scroll.Rows(), 1);
    scroll.Open(true);
    EXPECT_EQ(scroll.Rows(), 6);
  }
} // namespace

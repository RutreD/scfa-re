// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Which displays are monitors, televisions or held in the hand (src/scfa/view/DisplayKind.h): the table "Real cases" of
// docs/graphics/RESOLUTION_AND_SIZE.md, with the two that no sign can tell right.

#include "scfa/view/DisplayKind.h"

#include <gtest/gtest.h>

namespace
{
  using scfa::view::Connection;
  using scfa::view::DisplayJudgement;
  using scfa::view::DisplayKind;
  using scfa::view::DisplayRecord;
  using scfa::view::DisplaySign;
  using scfa::view::Extent;
  using scfa::view::JudgeDisplay;

  [[nodiscard]] DisplayRecord OfSize(
    const Extent millimetres,
    const Connection connection = Connection::Unknown,
    const char* const name = "U4323QE"
  )
  {
    DisplayRecord display;
    display.name = name;
    display.millimetres = millimetres;
    display.connection = connection;
    return display;
  }

  constexpr DisplayJudgement kNothingSpeaksForATelevision{DisplayKind::Monitor, DisplaySign::None};
  constexpr DisplayJudgement kLargeEnough{DisplayKind::Television, DisplaySign::Size};
  constexpr DisplayJudgement kNoTrueSize{DisplayKind::Television, DisplaySign::NoTrueSize};
  constexpr DisplayJudgement kCalledSo{DisplayKind::Television, DisplaySign::Name};

  TEST(
    DisplayKindRule,
    MonitorsAreMonitors
  )
  {
    EXPECT_EQ(
      JudgeDisplay(OfSize({344, 194}, Connection::BuiltIn)),
      (DisplayJudgement{DisplayKind::Monitor, DisplaySign::BuiltIn})
    );
    EXPECT_EQ(JudgeDisplay(OfSize({597, 336})), kNothingSpeaksForATelevision);  // 27 inch, HDMI
    EXPECT_EQ(JudgeDisplay(OfSize({1193, 340})), kNothingSpeaksForATelevision); // 49 inch and wide
    EXPECT_EQ(JudgeDisplay(OfSize({400, 300})), kNothingSpeaksForATelevision);  // 20 inch, 4:3: a size, not a shape
    EXPECT_EQ(
      JudgeDisplay(OfSize({1218, 685}, Connection::DisplayPort)), // 55 inch on a desk
      (DisplayJudgement{DisplayKind::Monitor, DisplaySign::DisplayPort})
    );
    EXPECT_EQ(JudgeDisplay(DisplayRecord{}), kNothingSpeaksForATelevision); // an adapter that hides the display
  }

  TEST(
    DisplayKindRule,
    TelevisionsAreTelevisions
  )
  {
    EXPECT_EQ(JudgeDisplay(OfSize({1218, 685})), kLargeEnough);
    EXPECT_EQ(JudgeDisplay(OfSize({1600, 900})), kLargeEnough);
    EXPECT_EQ(JudgeDisplay(OfSize({160, 90})), kNoTrueSize);
    EXPECT_EQ(JudgeDisplay(OfSize({16, 9})), kNoTrueSize);
    EXPECT_EQ(JudgeDisplay(OfSize({0, 0})), kNoTrueSize); // a projector, too
    EXPECT_EQ(JudgeDisplay(OfSize({708, 398}, Connection::Unknown, "SONY TV")), kCalledSo);
    EXPECT_EQ(JudgeDisplay(OfSize({1218, 685}, Connection::DisplayPort, "LG TV SSCR2")), kCalledSo); // an adapter

    DisplayRecord box; // a small computer with a television's system
    box.systemRunsOnTelevision = true;
    box.connection = Connection::BuiltIn;
    EXPECT_EQ(JudgeDisplay(box), (DisplayJudgement{DisplayKind::Television, DisplaySign::SystemOfTelevision}));
  }

  /**
   * They cost the player one change of the interface's size. Who finds a sign for one of them changes this test.
   */
  TEST(
    DisplayKindRule,
    TwoDisplaysAreToldWrong
  )
  {
    EXPECT_EQ(JudgeDisplay(OfSize({941, 530})), kLargeEnough);                 // 43 inch monitor on HDMI
    EXPECT_EQ(JudgeDisplay(OfSize({708, 398})), kNothingSpeaksForATelevision); // 32 inch television
  }

  TEST(
    DisplayKindRule,
    OnlyABuiltInDisplayIsHeldInTheHand
  )
  {
    DisplayRecord phone = OfSize({150, 68}, Connection::BuiltIn, "");
    phone.gameTakesFingers = true;
    EXPECT_EQ(JudgeDisplay(phone), (DisplayJudgement{DisplayKind::Hand, DisplaySign::BuiltIn}));
    phone.connection = Connection::Unknown; // the television beside it
    phone.millimetres = {1218, 685};
    EXPECT_EQ(JudgeDisplay(phone), kLargeEnough);
  }

  TEST(
    DisplayKindRule,
    OfTwoWithOnePictureTheTelevisionCounts
  )
  {
    using scfa::view::FartherOf;
    const DisplayRecord laptop = OfSize({344, 194}, Connection::BuiltIn, "");
    const DisplayRecord television = OfSize({1210, 680});
    const DisplayRecord monitor = OfSize({597, 336});
    EXPECT_EQ(&FartherOf(laptop, television), &television);
    EXPECT_EQ(&FartherOf(television, laptop), &television);
    EXPECT_EQ(&FartherOf(laptop, monitor), &laptop); // the one that comes first
  }

  TEST(
    DisplayKindRule,
    TheLogSaysWhatWasToldAndWhy
  )
  {
    DisplayRecord display = OfSize({600, 340}, Connection::DisplayPort, "LG HDR 4K");
    display.pixels = {3840, 2160};
    display.scale = 1.5f;
    display.rate = 59.997;
    EXPECT_EQ(
      Describe(display, JudgeDisplay(display)),
      "\"LG HDR 4K\", 3840x2160 at 150 %, 60.00 Hz, 600x340 mm: a monitor, as it is connected over DisplayPort"
    );
    display.connection = Connection::Unknown;
    display.millimetres.reset();
    EXPECT_EQ(
      Describe(display, JudgeDisplay(display)),
      "\"LG HDR 4K\", 3840x2160 at 150 %, 60.00 Hz, size not known: a monitor, as nothing speaks for a television"
    );
  }
} // namespace

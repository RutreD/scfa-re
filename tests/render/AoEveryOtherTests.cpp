// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// ren_AoEveryOther (moho/render/AoEveryOther.h): which points of a view a frame works out, and when it may take the
// others from the frame before. The kernel itself runs in FrameChainShaderTests.cpp.

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>

#include <gtest/gtest.h>

#include "moho/render/AoEveryOther.h"

namespace
{
  /**
   * A camera 100 units up that looks straight down, as wide as it is high.
   */
  [[nodiscard]] moho::AoView MakeView(
    const void* const camera,
    const std::array<float, 3> eye = {500.0f, 100.0f, 400.0f}
  )
  {
    moho::AoView view{};
    view.camera = camera;
    view.map = camera;
    view.tick = 50;
    view.rect = {0, 0, 1920, 1080};
    view.settings.fill(1.0f);
    view.sun = {0.0f, 1.0f, 0.0f};
    view.eye = eye;
    view.forward = {0.0f, -1.0f, 0.0f};
    // x to the right, z up, the distance under the camera as w
    view.viewProjection = {1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, -1.0f, -1.0f, 0.0f, 1.0f, 0.0f, 0.0f};
    view.viewProjection[12] = -eye[0];
    view.viewProjection[13] = -eye[2];
    view.viewProjection[14] = eye[1] - 1.0f;
    view.viewProjection[15] = eye[1];
    return view;
  }

  TEST(
    AoEveryOther,
    TwoFramesWorkOutEveryPointOnce
  )
  {
    for (std::uint32_t y = 0; y < 5U; ++y) {
      for (std::uint32_t x = 0; x < 7U; ++x) {
        EXPECT_NE(moho::AoPointIsFresh(x, y, 0U), moho::AoPointIsFresh(x, y, 1U));
        EXPECT_NE(moho::AoPointIsFresh(x, y, 0U), moho::AoPointIsFresh(x + 1U, y, 0U));
        EXPECT_NE(moho::AoPointIsFresh(x, y, 0U), moho::AoPointIsFresh(x, y + 1U, 0U));
      }
    }
    EXPECT_EQ(moho::AoHalfAcross(960U), 480U);
    EXPECT_EQ(moho::AoHalfAcross(961U), 481U);
  }

  /**
   * A value taken over is never taken again: what a frame may take is what the frame before worked out, which is the
   * other half of the board, and it lies in the buffer that frame wrote, not in the one written now.
   */
  TEST(
    AoEveryOther,
    NothingIsOlderThanOneFrame
  )
  {
    const int camera = 0;
    moho::AoHistory history;
    moho::AoTurn last = history.Next(MakeView(&camera), 1U);
    EXPECT_FALSE(last.takesOver); // the first frame
    for (std::uint64_t frame = 2U; frame < 9U; ++frame) {
      const moho::AoTurn now = history.Next(MakeView(&camera), frame);
      EXPECT_TRUE(now.takesOver);
      EXPECT_NE(now.turn, last.turn) << "a point would be taken over in two frames in a row";
      EXPECT_NE(now.writes, last.writes) << "the frame would read what it writes";
      last = now;
    }
    // A frame without the view, and the same frame again.
    EXPECT_FALSE(history.Next(MakeView(&camera), 10U).takesOver);
    EXPECT_TRUE(history.Next(MakeView(&camera), 11U).takesOver);
    EXPECT_FALSE(history.Next(MakeView(&camera), 11U).takesOver);
    EXPECT_TRUE(history.Next(MakeView(&camera), 12U).takesOver);
    history.Forget();
    EXPECT_FALSE(history.Next(MakeView(&camera), 13U).takesOver);
  }

  TEST(
    AoEveryOther,
    AFrameThatBrokeOffIsNoLastFrame
  )
  {
    const int camera = 0;
    moho::AoFrameCount frames;
    moho::AoHistory history;
    const auto draw = [&](const bool whole) {
      frames.Begin();
      const bool taken = history.Next(MakeView(&camera), frames.Now()).takesOver;
      if (whole) {
        frames.End();
      }
      return taken;
    };
    EXPECT_FALSE(draw(true));
    EXPECT_TRUE(draw(true));
    EXPECT_TRUE(draw(false));
    EXPECT_FALSE(draw(true));
    EXPECT_TRUE(draw(true));
  }

  TEST(
    AoEveryOther,
    AViewThatDoesNotGoOnStartsOver
  )
  {
    const int camera = 0;
    const int another = 0;
    using Change = std::function<void(moho::AoView&)>;
    const auto goesOn = [&](const Change& change) {
      moho::AoHistory history;
      (void)history.Next(MakeView(&camera), 1U);
      moho::AoView now = MakeView(&camera);
      change(now);
      return history.Next(now, 2U).takesOver;
    };
    EXPECT_FALSE(goesOn([&](moho::AoView& view) {
      view.camera = &another;
    }));
    EXPECT_FALSE(goesOn([&](moho::AoView& view) {
      view.map = &another;
    }));
    for (std::size_t i = 0; i < 4U; ++i) { // the window's size, the 3D resolution, a screen split in two
      EXPECT_FALSE(
        goesOn([&](moho::AoView& view) {
        view.rect[i] += 1;
      })
      ) << i;
    }
    for (std::size_t i = 0; i < moho::AoView{}.settings.size(); ++i) {
      EXPECT_FALSE(
        goesOn([&](moho::AoView& view) {
        view.settings[i] += 0.01f;
      })
      ) << i;
    }
    EXPECT_FALSE(goesOn([](moho::AoView& view) {
      view.tick -= 1;
    })); // a replay taken back
    EXPECT_FALSE(goesOn([](moho::AoView& view) {
      view.tick += 100;
    }));
    EXPECT_TRUE(goesOn([](moho::AoView& view) {
      view.tick += 1;
    }));
    EXPECT_FALSE(goesOn([](moho::AoView& view) {
      view.eye[0] += 11.0f;
    })); // a jump
    EXPECT_TRUE(goesOn([](moho::AoView& view) {
      view.eye[0] += 9.0f;
    }));
    const auto turned = [](std::array<float, 3>& direction, const float angle) {
      direction = {std::sin(angle), std::copysign(std::cos(angle), direction[1]), 0.0f};
    };
    EXPECT_FALSE(goesOn([&](moho::AoView& view) {
      turned(view.forward, 0.3f);
    }));
    EXPECT_TRUE(goesOn([&](moho::AoView& view) {
      turned(view.forward, 0.05f);
    }));
    EXPECT_FALSE(goesOn([&](moho::AoView& view) {
      turned(view.sun, 0.05f);
    }));
    EXPECT_TRUE(goesOn([&](moho::AoView& view) {
      turned(view.sun, 0.001f);
    })); // the hours of a day go by
  }

  TEST(
    AoEveryOther,
    APlaceIsFoundWhereTheLastFrameSawIt
  )
  {
    const int camera = 0;
    moho::AoHistory history;
    const moho::AoView last = MakeView(&camera, {500.0f, 100.0f, 400.0f});
    const moho::AoView now = MakeView(&camera, {503.0f, 98.0f, 401.0f});
    (void)history.Next(last, 1U);
    const moho::AoTurn turn = history.Next(now, 2U);
    ASSERT_TRUE(turn.takesOver);
    const std::array<float, 3> place{520.0f, 7.0f, 390.0f};
    for (std::size_t column = 0; column < 4U; ++column) {
      const float was = place[0] * last.viewProjection[column] + place[1] * last.viewProjection[4U + column] +
        place[2] * last.viewProjection[8U + column] + last.viewProjection[12U + column];
      const float found = (place[0] - now.eye[0]) * turn.lastFromHere[column] +
        (place[1] - now.eye[1]) * turn.lastFromHere[4U + column] +
        (place[2] - now.eye[2]) * turn.lastFromHere[8U + column] + turn.lastFromHere[12U + column];
      EXPECT_NEAR(found, was, 1.0e-3f) << column;
    }
    for (std::size_t axis = 0; axis < 3U; ++axis) {
      EXPECT_FLOAT_EQ(place[axis] - now.eye[axis] + turn.step[axis], place[axis] - last.eye[axis]) << axis;
    }
  }

  TEST(
    AoEveryOther,
    AHistoryIsFreeOnceItsViewIsGone
  )
  {
    const int camera = 0;
    const int another = 0;
    moho::AoHistory history;
    EXPECT_TRUE(history.Idle(1U, 2U)); // never used
    (void)history.Next(MakeView(&camera), 5U);
    EXPECT_TRUE(history.Is(&camera));
    EXPECT_FALSE(history.Is(&another));
    EXPECT_FALSE(history.Idle(5U, 2U));
    EXPECT_FALSE(history.Idle(6U, 2U)); // the view may still come in this frame
    EXPECT_TRUE(history.Idle(7U, 2U));
  }
} // namespace

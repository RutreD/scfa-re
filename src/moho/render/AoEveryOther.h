// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (`ren_AoEveryOther`): the standard ambient occlusion (AmbientOcclusionShader.h)
// works out every other of its points each frame, in the pattern of a chessboard, and takes those between them from the
// frame before, where they were worked out.
//
// A point taken over is one frame old, never more: only what a frame worked out itself is kept for the next one, and
// the two halves of the board change places every frame, so a view's points are all worked out within two frames. The
// kernel looks up where a point was in the last frame and takes the value only when a surface lay there at the distance
// it should have; every other point it works out as well. A view that doesn't go on from the last frame (another
// camera, map, size or setting, a jump of the camera or of the game's time, a frame without it) works out all of them.
//
// This part decides that without a device, so that tests can ask it.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace moho
{
  /**
   * Whether the point at (`x`, `y`) of the grid is worked out in a frame with this `turn` (0 or 1).
   */
  [[nodiscard]] constexpr bool AoPointIsFresh(
    const std::uint32_t x,
    const std::uint32_t y,
    const std::uint32_t turn
  ) noexcept
  {
    return ((x + y + turn) & 1U) == 0U;
  }

  /**
   * The columns of a dispatch that works out one of two points, and the points of a row a frame keeps.
   */
  [[nodiscard]] constexpr std::uint32_t AoHalfAcross(
    const std::uint32_t across
  ) noexcept
  {
    return (across + 1U) / 2U;
  }

  /**
   * What a view's points are worked out with.
   */
  struct AoView
  {
    const void* camera = nullptr;
    const void* map = nullptr;
    int tick = 0; // of the game
    std::array<int, 4> rect{};
    std::array<float, 12> settings{}; // any number that changes the kernel's result at once
    std::array<float, 3> sun{};
    std::array<float, 3> eye{};
    std::array<float, 3> forward{};         // where the camera looks, one unit long
    std::array<float, 16> viewProjection{}; // row by row, for row vectors
  };

  /**
   * The game's time may move on by so many ticks between two frames that belong together.
   */
  inline constexpr int kAoMostTicks = 10;
  /**
   * Cosines of how far the camera may turn, and the sun move, between two frames that belong together.
   */
  inline constexpr float kAoLeastTurnCosine = 0.97f;
  inline constexpr float kAoLeastSunCosine = 0.9999f;

  /**
   * Whether the points of `last` can stand in `now`: the same view of the same world, a frame further.
   */
  [[nodiscard]] inline bool AoViewGoesOn(
    const AoView& last,
    const AoView& now
  ) noexcept
  {
    const auto dot = [](const std::array<float, 3>& a, const std::array<float, 3>& b) {
      return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
    };
    const std::array<float, 3> step{now.eye[0] - last.eye[0], now.eye[1] - last.eye[1], now.eye[2] - last.eye[2]};
    const float most = 0.1f * std::max(std::abs(now.eye[1]), 10.0f); // the camera's jump TemporalAA starts over at
    return now.camera == last.camera && now.map == last.map && now.rect == last.rect && now.settings == last.settings &&
      now.tick >= last.tick && now.tick - last.tick <= kAoMostTicks && dot(step, step) <= most * most &&
      dot(now.forward, last.forward) >= kAoLeastTurnCosine &&
      (now.sun == last.sun || dot(now.sun, last.sun) >= kAoLeastSunCosine);
  }

  /**
   * Numbers the frames. One that broke off leaves a gap, as what it asked of the card may never have run.
   */
  class AoFrameCount
  {
  public:
    void Begin() noexcept
    {
      mNow += mOpen ? 2U : 1U;
      mOpen = true;
    }
    void End() noexcept
    {
      mOpen = false;
    }
    [[nodiscard]] std::uint64_t Now() const noexcept
    {
      return mNow;
    }

  private:
    std::uint64_t mNow = 0U;
    bool mOpen = false;
  };

  /**
   * What one frame of a view works out, and what it goes by.
   */
  struct AoTurn
  {
    std::uint32_t turn = 0U;   // which half of the board is worked out in any case (AoPointIsFresh) and kept
    bool takesOver = false;    // the other half may come from the last frame, whose turn was the other one
    std::uint32_t writes = 0U; // which of the view's two buffers keeps its half; the other has the last frame's
    std::array<float, 16> lastFromHere{}; // from a place relative to this frame's eye to the last frame's clip space
    std::array<float, 3> step{};          // how far the eye moved since the last frame
  };

  /**
   * One view's frames in a row.
   */
  class AoHistory
  {
  public:
    /**
     * The view is drawn in frame `frame` (AoFrameCount), and its points are worked out as the answer says.
     */
    [[nodiscard]] AoTurn Next(
      const AoView& now,
      const std::uint64_t frame
    ) noexcept
    {
      AoTurn turn{};
      turn.turn = mTurn ^ 1U;
      turn.writes = turn.turn;
      turn.takesOver = mKept && frame == mFrame + 1U && AoViewGoesOn(mLast, now);
      if (turn.takesOver) {
        const std::array<float, 16>& last = mLast.viewProjection;
        turn.lastFromHere = last;
        for (std::size_t column = 0; column < 4U; ++column) {
          double sum = last[12U + column];
          for (std::size_t row = 0; row < 3U; ++row) {
            sum += static_cast<double>(now.eye[row]) * last[row * 4U + column];
          }
          turn.lastFromHere[12U + column] = static_cast<float>(sum);
        }
        for (std::size_t axis = 0; axis < 3U; ++axis) {
          turn.step[axis] = now.eye[axis] - mLast.eye[axis];
        }
      }
      mLast = now;
      mFrame = frame;
      mTurn = turn.turn;
      mKept = true;
      return turn;
    }

    /**
     * Nothing of the last frame is left.
     */
    void Forget() noexcept
    {
      mKept = false;
    }

    /**
     * Whether this history is the one of the view `camera` shows.
     */
    [[nodiscard]] bool Is(
      const void* const camera
    ) const noexcept
    {
      return mKept && mLast.camera == camera;
    }

    /**
     * Whether the view went `frames` frames and more without being drawn, or never was.
     */
    [[nodiscard]] bool Idle(
      const std::uint64_t frame,
      const std::uint64_t frames
    ) const noexcept
    {
      return !mKept || frame >= mFrame + frames;
    }

  private:
    AoView mLast{};
    std::uint64_t mFrame = 0U;
    std::uint32_t mTurn = 0U;
    bool mKept = false;
  };
} // namespace moho

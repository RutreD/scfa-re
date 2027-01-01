// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation: while the frames run long (a map load, a replay seek catching up, a big
// interface build), the engine draws a small box with a turning spinner and a line ("Catching up: the main thread is
// lagging") under the Diplomacy tab, in the current look, so a slow window reads as busy rather than hung. It is drawn
// by the engine, not by Lua, and turns with the wall clock, so each frame that does get drawn shows it moved.

namespace moho
{
  class CD3DPrimBatcher;

  /**
   * Seconds between two drawn frames that make the second one slow.
   */
  inline constexpr double kUiBusySlowFrame = 0.2;
  /**
   * The spinner shows when slow frames fill this much of the last `kUiBusyWindow` seconds.
   */
  inline constexpr double kUiBusyWindow = 1.0;
  inline constexpr double kUiBusyShowSlow = 0.7;
  /**
   * Once shown, slow frames filling this much of the window keep it.
   */
  inline constexpr double kUiBusyKeepSlow = 0.35;
  /**
   * How long it stays after frames speed up, then how long it takes to fade.
   */
  inline constexpr double kUiBusyHold = 0.75;
  inline constexpr double kUiBusyFade = 0.25;

  /**
   * The spinner's dots, and how fast the bright one goes round.
   */
  inline constexpr int kUiBusyDots = 8;
  inline constexpr double kUiBusyTurnsPerSecond = 1.25;

  /**
   * When the spinner shows, from the times frames are drawn.
   */
  class UiBusyState
  {
  public:
    /**
     * Records a frame drawn at `nowSeconds` (a steady clock) and returns the spinner's opacity for it, 0 to 1.
     */
    [[nodiscard]] float OnFrame(double nowSeconds);

  private:
    /**
     * Seconds of slow frames in the window that ends at `nowSeconds`.
     */
    [[nodiscard]] double SlowSeconds(double nowSeconds) const;

    static constexpr int kSlowKept = 8; // slow frames last at least kUiBusySlowFrame, so the window holds 5 at most
    double mSlowEnd[kSlowKept] = {};    // when each kept slow frame was drawn, and how long it took
    double mSlowGap[kSlowKept] = {};
    int mSlowNext = 0;
    double mLastFrame = 0.0;
    double mShownUntil = 0.0; // the hold's end: the fade starts here
    bool mStarted = false;
    bool mShowing = false;
  };

  /**
   * Dot `index`'s brightness at `nowSeconds`: 1 for the leading dot, less for each one behind it.
   */
  [[nodiscard]] float UiBusyDotAlpha(int index, double nowSeconds);

  /**
   * Draws the box on head `head` (`width` x `height` pixels) when frames run long; nothing when they don't.
   */
  void UI_DrawBusyIndicator(int head, CD3DPrimBatcher& batcher, float width, float height);

  /**
   * `ui_BusyIndicator`: 1 draws the box, 0 (the default) never does.
   */
  extern bool ui_BusyIndicator;
} // namespace moho

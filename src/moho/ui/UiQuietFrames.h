// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (ui_QuietFrames): controls whose OnFrame only follows other controls (the panel
// frames and the glass behind them) are called when one of those changed, not each frame. ScfaUi_Edges watches the
// controls it reads: a change to one is counted, and so is every change of what is shown.

#include <cstdint>

namespace moho
{
  class CMauiControl;

  /**
   * ui_QuietFrames: 1 (the default) leaves out the calls nothing asked for, 0 makes every one.
   */
  extern bool ui_QuietFrames;

  /**
   * The quiet frames of one control that asked for them (ScfaUi_FrameOnChange).
   */
  class UiQuietFrames
  {
  public:
    /**
     * `most` frames at most pass without a call; 0 calls every frame. The next frame calls.
     */
    void Ask(int most) noexcept;
    /**
     * Whether this frame's call can be left out: `changes` is the count now. Otherwise `seconds` becomes the time
     * since the last call.
     */
    [[nodiscard]] bool Skip(std::uint64_t changes, float& seconds) noexcept;

  private:
    std::uint64_t mSeen = 0u;
    int mMost = 0;
    int mSkipped = 0;
    float mSeconds = 0.0f;
    bool mCalled = false; // since Ask
  };

  /**
   * Something a watched control's readers depend on changed.
   */
  void UI_WatchedChanged() noexcept;

  /**
   * What a quiet control's calls depend on, counted: changes of watched controls and of what is shown.
   */
  [[nodiscard]] std::uint64_t UI_WatchedChanges() noexcept;

  void UI_FrameOnChange(CMauiControl& control, int most);

  /**
   * A watched or quiet control is destroyed.
   */
  void UI_QuietFramesForget(const CMauiControl& control);

  /**
   * Whether `control`'s OnFrame is left out this frame; else `seconds` holds the time since its last one.
   */
  [[nodiscard]] bool UI_SkipQuietFrame(CMauiControl& control, float& seconds);

  /**
   * ui_QuietFramesVerify: the control now called would have been left out, so ScfaUi_Edges may find no change.
   */
  [[nodiscard]] bool UI_QuietFrameChecked() noexcept;
} // namespace moho

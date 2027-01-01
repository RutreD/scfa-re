// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

namespace moho
{
  /**
   * @brief What the game does after its frame got another size where full screen is a space (macOS).
   */
  enum class FrameFollow
  {
    Window,          ///< a window was resized: the picture takes its size, and the size is saved
    Picture,         ///< the display changed under full screen: the picture takes its size, nothing is saved
    EnterFullscreen, ///< the window went full screen by the system's own way: the game's mode follows
    LeaveFullscreen, ///< it left full screen so: the game's mode follows, and the window gets its saved place back
  };

  /**
   * @brief Compares the frame with the game's display mode.
   *
   * The green button, Ctrl+Cmd+F and the Window menu change the frame alone. Without this the game took the full screen
   * for a very large window, and saved its size and place for the next start.
   * @param frameFullscreen The window system shows the frame full screen.
   * @param gameFullscreen The game's display mode is full screen (`Head::mWindowed`).
   * @param frameTookIt The frame has been full screen since the game asked for it. One that never was, because the
   * window manager is slow or knows no full screen, was not taken out of it by the player: the picture fits the frame
   * it has.
   */
  [[nodiscard]] constexpr FrameFollow FollowFrame(
    const bool frameFullscreen,
    const bool gameFullscreen,
    const bool frameTookIt = true
  ) noexcept
  {
    if (frameFullscreen == gameFullscreen || (gameFullscreen && !frameTookIt)) {
      return gameFullscreen ? FrameFollow::Picture : FrameFollow::Window;
    }
    return frameFullscreen ? FrameFollow::EnterFullscreen : FrameFollow::LeaveFullscreen;
  }

  /**
   * @brief What the game does about its frame once a change of it has settled.
   */
  enum class FollowStep
  {
    FitWindow,     ///< give the picture the window's size, and save the size
    FitFullscreen, ///< give the picture the display's size
    TakeUpMode,    ///< ask again for the mode that waited for the space
    FollowFrame,   ///< take the frame's mode as the player's choice: the player used the system's own way
    Wait,          ///< the space still opens or closes, so neither side can be compared
  };

  /**
   * @brief The next step after a change of the frame.
   * @param follow FollowFrame for the frame and the game's mode as they are.
   * @param modeWaits A mode the game was asked for waits for the space (APP_ModeWaits). It comes before the player's
   * own way out: the space closed because the game asked for it, and nothing of that is to be saved.
   * @param settled No space is opening or closing (platform::window::FullscreenSettled).
   */
  [[nodiscard]] constexpr FollowStep NextFollowStep(
    const FrameFollow follow,
    const bool modeWaits,
    const bool settled
  ) noexcept
  {
    const bool differs = follow == FrameFollow::EnterFullscreen || follow == FrameFollow::LeaveFullscreen;
    if ((differs || modeWaits) && !settled) {
      return FollowStep::Wait;
    }
    if (modeWaits) {
      return FollowStep::TakeUpMode;
    }
    if (differs) {
      return FollowStep::FollowFrame;
    }
    return follow == FrameFollow::Picture ? FollowStep::FitFullscreen : FollowStep::FitWindow;
  }

  /**
   * @brief Whether the game's mode has followed the frame, or another try is due.
   * @param before,after FollowFrame before and after the change of mode.
   * @param unbound The device took the mode but could not make its targets again (`APP_DeviceUnbound`), so nothing is
   * drawn. The next try finds frame and game in the same mode and binds the device alone.
   */
  [[nodiscard]] constexpr bool FollowIsDone(
    const FrameFollow before,
    const FrameFollow after,
    const bool unbound
  ) noexcept
  {
    return before != after && !unbound;
  }
} // namespace moho

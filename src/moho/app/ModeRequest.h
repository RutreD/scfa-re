// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <optional>
#include <string>
#include <utility>

#include "platform/Window.h"

namespace moho
{
  /**
   * @brief A display mode the game was asked for, as SC_PrimaryAdapter gets it.
   */
  struct ModeRequest
  {
    std::string mode;               ///< "windowed", "borderless" or "width,height,rate"
    bool takesUpFullscreen = false; ///< the game follows a full screen that is there already, or chose a display for it
    bool leavesSpace = false;       ///< the window came out of a full-screen space on the way to this mode
    bool refused = false;           ///< the system refused it once
    int tries = 0;                  ///< how often the main loop has looked after it
  };

  /**
   * @brief The one display mode that waits until the system has opened or closed a full-screen space.
   *
   * On macOS that takes an animation, which can last longer than the game waits for it. The mode asked for last counts:
   * it replaces one that waits. WSupComFrame::ApplyPendingResize asks for it again once the space is there or gone.
   */
  class WaitingMode
  {
  public:
    /**
     * @brief Puts `request` off. It replaces the one that waits.
     */
    void Put(
      ModeRequest request
    )
    {
      mRequest = std::move(request);
    }

    /**
     * @brief The request that waits, which then waits no more; empty when none did.
     */
    [[nodiscard]] std::optional<ModeRequest> Take()
    {
      return std::exchange(mRequest, std::nullopt);
    }

    /**
     * @brief A display is chosen while a mode waits. It outlasts the request, which another one may replace.
     */
    void MoveDisplayLater() noexcept
    {
      mMovesDisplay = true;
    }

    /**
     * @brief Whether the game is to move to the chosen display now, which it says once: not while a mode waits.
     */
    [[nodiscard]] bool TakeDisplayMove() noexcept
    {
      return !mRequest.has_value() && std::exchange(mMovesDisplay, false);
    }

    /**
     * @brief Counts one more look at the request.
     * @param most How many looks a request gets. A new request that replaces it starts anew.
     * @return False when it has had them all, or when none waits.
     */
    [[nodiscard]] bool TryLater(
      const int most
    ) noexcept
    {
      return mRequest.has_value() && ++mRequest->tries <= most;
    }

    [[nodiscard]] bool Waits() const noexcept
    {
      return mRequest.has_value();
    }

    /**
     * @brief Whether the game is to be in full screen: by the mode that waits, else as it is.
     * @param now The game's mode is full screen.
     */
    [[nodiscard]] bool WantsFullscreen(
      const bool now
    ) const
    {
      return mRequest.has_value() ? mRequest->mode != "windowed" : now;
    }

  private:
    std::optional<ModeRequest> mRequest;
    bool mMovesDisplay = false;
  };

  /**
   * @brief What follows the system's answer to a mode.
   */
  enum class AfterAnswer
  {
    TakeMode,   ///< the window is as asked: the game takes the mode
    AskAgain,   ///< the mode waits
    GoWindowed, ///< the window came out of its space and gets no other: the game follows it, and saves nothing
    StayAsIs,   ///< window and game stay in the mode they have
  };

  /**
   * @brief Judges the system's answer.
   *
   * A refusal gets one more try, as the profile has the player's choice already. The answer to that try is final.
   * @param refusedBefore The system refused this request once.
   * @param gameFullscreen The game's mode is full screen.
   * @param frameFullscreen The window is shown in full screen after the answer.
   */
  [[nodiscard]] constexpr AfterAnswer JudgeAnswer(
    const platform::window::FullscreenChange change,
    const bool refusedBefore,
    const bool gameFullscreen,
    const bool frameFullscreen
  ) noexcept
  {
    using platform::window::FullscreenChange;
    if (change == FullscreenChange::Done) {
      return AfterAnswer::TakeMode;
    }
    if (change == FullscreenChange::Pending || !refusedBefore) {
      return AfterAnswer::AskAgain;
    }
    return gameFullscreen && !frameFullscreen ? AfterAnswer::GoWindowed : AfterAnswer::StayAsIs;
  }
} // namespace moho

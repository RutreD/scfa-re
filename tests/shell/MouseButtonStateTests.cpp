// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The mouse buttons a button event carries to the engine (src/platform/sdl/MouseButtonState.h).

#include "platform/sdl/MouseButtonState.h"

#include <gtest/gtest.h>

#include <array>

using platform::window::sdl::ButtonsBefore;
using platform::window::sdl::ButtonsHeldAt;

namespace
{
  SDL_Event ButtonEvent(
    const int button,
    const bool down
  )
  {
    SDL_Event event{};
    event.type = down ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
    event.button.button = static_cast<Uint8>(button);
    event.button.down = down;
    return event;
  }
} // namespace

// A tap queues the press and the release in one pump, so SDL's state at its end already has the button up. The press
// must still carry it, or FAF's build menu (`modifiers.Left`) ignores the click.
TEST(
  MouseButtonState,
  APressDrainedWithItsReleaseHoldsItsButton
)
{
  EXPECT_EQ(ButtonsHeldAt(0, SDL_BUTTON_LMASK, true), SDL_BUTTON_LMASK);
}

/**
 * A release drops its own button, as WM_LBUTTONUP's wParam has no MK_LBUTTON. A double click within one pump (press,
 * release, press) ends the pump with the button held, so the release in the middle must not take SDL's state for it.
 */
TEST(
  MouseButtonState,
  AReleaseDropsItsButton
)
{
  EXPECT_EQ(ButtonsHeldAt(SDL_BUTTON_LMASK, SDL_BUTTON_LMASK, false), 0u);
  EXPECT_EQ(ButtonsHeldAt(SDL_BUTTON_LMASK | SDL_BUTTON_RMASK, SDL_BUTTON_LMASK, false), SDL_BUTTON_RMASK);
  EXPECT_EQ(ButtonsHeldAt(SDL_BUTTON_RMASK, SDL_BUTTON_LMASK, false), SDL_BUTTON_RMASK);
}

TEST(
  MouseButtonState,
  TheOtherButtonsAreAsSdlReportsThem
)
{
  EXPECT_EQ(ButtonsHeldAt(SDL_BUTTON_RMASK, SDL_BUTTON_LMASK, true), SDL_BUTTON_LMASK | SDL_BUTTON_RMASK);
  EXPECT_EQ(ButtonsHeldAt(SDL_BUTTON_MMASK, SDL_BUTTON_RMASK, true), SDL_BUTTON_MMASK | SDL_BUTTON_RMASK);
}

/**
 * Issue #1335: SDL's state is that of the end of the pump. A left press with a right press behind it in the queue was
 * made with the right button up.
 */
TEST(
  MouseButtonState,
  ALaterChangeOfAnotherButtonIsNotInTheEvent
)
{
  constexpr std::array kButtons{SDL_BUTTON_LEFT, SDL_BUTTON_MIDDLE, SDL_BUTTON_RIGHT};
  for (const int first : kButtons) {
    for (const int second : kButtons) {
      if (first == second) {
        continue;
      }
      for (const bool secondDown : {true, false}) {
        const std::array waiting{ButtonEvent(second, secondDown)};
        const SDL_MouseButtonFlags own = SDL_BUTTON_MASK(first);
        const SDL_MouseButtonFlags other = SDL_BUTTON_MASK(second);
        const SDL_MouseButtonFlags endOfPump = own | (secondDown ? other : 0u);
        EXPECT_EQ(ButtonsHeldAt(ButtonsBefore(endOfPump, waiting), own, true), own | (secondDown ? 0u : other));
      }
    }
  }
}

TEST(
  MouseButtonState,
  TheFirstWaitingChangeOfAButtonDecides
)
{
  // The right button goes down and up again behind this event: it was up.
  const std::array click{ButtonEvent(SDL_BUTTON_RIGHT, true), ButtonEvent(SDL_BUTTON_RIGHT, false)};
  EXPECT_EQ(ButtonsBefore(SDL_BUTTON_LMASK, click), SDL_BUTTON_LMASK);
  // It goes up and down again: it was held.
  const std::array again{ButtonEvent(SDL_BUTTON_RIGHT, false), ButtonEvent(SDL_BUTTON_RIGHT, true)};
  EXPECT_EQ(ButtonsBefore(SDL_BUTTON_RMASK, again), SDL_BUTTON_RMASK);
  EXPECT_EQ(ButtonsBefore(SDL_BUTTON_MMASK, {}), SDL_BUTTON_MMASK);
}

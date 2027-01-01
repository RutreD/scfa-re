// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (issue #480): the touch layer's timers (TouchLayer.cpp), over SDL's.

#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>

namespace moho::touch
{
  /**
   * SDL's timers, which say their time by an event of the layer's in SDL's queue (`user.data1`: the timer and
   * its round): a round stopped or started anew since counts for nothing when its event comes. The callback's pointer
   * carries both, so nothing is left to free whether a timer fires or is taken back. `kTimers`: how many there are.
   */
  template <int kTimers>
  class Timers
  {
  public:
    /**
     * False when SDL has no timer (SDL_GetError).
     */
    [[nodiscard]] bool Start(
      const int name,
      const std::int64_t milliseconds
    )
    {
      Stop(name);
      Timer& timer = mTimers[static_cast<std::size_t>(name)];
      timer.round = NextRound();
      const Uint32 delay = static_cast<Uint32>(std::clamp<std::int64_t>(milliseconds, 1, 60000));
      const std::uintptr_t said = static_cast<std::uintptr_t>(name) | static_cast<std::uintptr_t>(timer.round) << 8;
      timer.id = SDL_AddTimer(delay, &Fire, reinterpret_cast<void*>(said));
      return timer.id != 0;
    }

    void Stop(
      const int name
    )
    {
      Timer& timer = mTimers[static_cast<std::size_t>(name)];
      timer.round = NextRound();
      if (timer.id != 0) {
        // Whether or not it fired already, its round is over.
        (void)SDL_RemoveTimer(timer.id);
        timer.id = 0;
      }
    }

    [[nodiscard]] bool Running(
      const int name
    ) const
    {
      return mTimers[static_cast<std::size_t>(name)].id != 0;
    }

    /**
     * The timer whose time came with `event`, or -1: none, or a round that is over.
     */
    [[nodiscard]] int Came(
      const SDL_Event& event
    )
    {
      const auto said = reinterpret_cast<std::uintptr_t>(event.user.data1);
      const int name = static_cast<int>(said & 0xFF);
      if (name >= kTimers) {
        return -1;
      }
      Timer& timer = mTimers[static_cast<std::size_t>(name)];
      if (static_cast<std::uint32_t>(said >> 8) != timer.round) {
        return -1;
      }
      timer.id = 0;
      return name;
    }

    [[nodiscard]] static Uint32 EventType()
    {
      static const Uint32 type = SDL_RegisterEvents(1);
      return type;
    }

  private:
    struct Timer
    {
      SDL_TimerID id = 0;
      std::uint32_t round = 0;
    };

    /**
     * A round no timer of any layer had before (24 bits, beside the timer's 8): an event of a layer's that went comes
     * to nothing in the next.
     */
    [[nodiscard]] static std::uint32_t NextRound()
    {
      static std::uint32_t round = 0;
      round = (round + 1) & 0xFFFFFF;
      return round == 0 ? NextRound() : round;
    }

    /**
     * On SDL's timer thread: the time came. An event that SDL's queue doesn't take (it is full, or a filter refuses
     * it) is given again a little later: the time stays due until the layer hears of it or takes the timer back, when
     * SDL calls no more. Without that the poll ended for good (issue #1433), and a held finger's time was lost.
     */
    static Uint32 SDLCALL Fire(
      void* const said,
      SDL_TimerID,
      Uint32
    )
    {
      SDL_Event event;
      SDL_zero(event);
      event.type = EventType();
      event.user.data1 = said;
      return SDL_PushEvent(&event) ? 0 : kAgainMilliseconds;
    }

    static constexpr Uint32 kAgainMilliseconds = 20;

    std::array<Timer, kTimers> mTimers{};
  };
} // namespace moho::touch

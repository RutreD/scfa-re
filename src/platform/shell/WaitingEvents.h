// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (issue #1413): what a picture takes of the events that wait for it. Of a run of
// mouse moves that wait together only the last place counts, so the interface looks for what is under the mouse, and
// its scripts hear of it, once for all of them. A move that comes while the frame rate limit holds the next picture
// back is given by itself. No window and no system header, so the tests give the events
// (tests/shell/WaitingEventsTests.cpp).

#include <cstdint>
#include <optional>

namespace platform::shell
{
  /**
   * What waits behind the event just taken.
   */
  enum class NextEvent : std::uint8_t
  {
    None,
    Move, ///< a mouse move in the same window: the place of the move before it no longer counts
    Other,
  };

  /**
   * @brief Delivers the events that wait, in their order, and of mouse moves that follow each other only the last.
   *
   * The event behind a move is looked at, not taken: what the system says about keys and buttons changes with the
   * taking, and a move has to meet them as they were for it. After a move that nothing followed no more are asked for,
   * so that the moves which come during a slow answer to it can't keep the picture back.
   *
   * @param source `HasEvents()`; `Poll(event)`, false when what waited was nothing for the game; `IsMove(event)`;
   * `SameWindow(event, event)`;
   * `After(event)`, a NextEvent; `Holds()`, whether events are taken from the system and not yet delivered.
   * @param deliver Called with each event.
   * @return Whether any event waited.
   */
  template <class Event, class Source, class Deliver>
  bool TakeWaitingEvents(
    Source&& source,
    Deliver&& deliver
  )
  {
    bool any = false;
    std::optional<Event> leftOut; // a move, until the one behind it has come: that can turn out not to be for the game
    while (source.HasEvents()) {
      any = true;
      Event event{};
      if (!source.Poll(event)) {
        if (!leftOut) {
          continue;
        }
        event = *leftOut;
      } else if (leftOut && !(source.IsMove(event) && source.SameWindow(*leftOut, event))) {
        deliver(*leftOut);
      }
      leftOut.reset();
      const NextEvent next = source.IsMove(event) ? source.After(event) : NextEvent::Other;
      if (next == NextEvent::Move) {
        leftOut = event;
        continue;
      }
      deliver(event);
      if (next == NextEvent::None && !source.Holds()) {
        break;
      }
    }
    return any;
  }
} // namespace platform::shell

// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// https://github.com/Draiget/scfa-re/blob/master/docs/development/SCRIPTED_INPUT.md#states-and-events
#pragma once

#include "platform/sdl/MouseButtonEdge.h"

#include <algorithm>
#include <bit>
#include <cstddef>
#include <limits>
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_timer.h>

namespace platform::window::sdl
{
  /**
   * @brief Admission of direct scripted input to SDL's queue.
   * @pre The window owner submits and retires events before dispatch resumes.
   * @pre Concurrent producers supply distinguishable events during retirement.
   * @note Payload comparison covers keyboard, text, mouse and window-close events.
   */
  struct TestInputQueue
  {
    std::size_t accepted = 0;
    std::size_t rejected = 0;
    std::size_t firstRejectedStep = 0;
    Uint32 firstRejectedType = 0;
    Uint64 lastIssuedTimestamp = 0;

    /**
     * A new script may start while the last release is still queued.
     */
    void Reset() noexcept
    {
      *this = {.lastIssuedTimestamp = lastIssuedTimestamp};
    }

    /**
     * Every automatic stamp follows earlier presses, even when SDL's clock has not advanced.
     */
    [[nodiscard]] Uint64 NextTimestamp() const noexcept
    {
      const Uint64 next = lastIssuedTimestamp + (lastIssuedTimestamp != std::numeric_limits<Uint64>::max());
      return std::max(SDL_GetTicksNS(), next);
    }

    bool Submit(
      SDL_Event& event,
      const std::size_t step
    )
    {
      // SDL normally stamps before invoking the callbacks. Take the snapshot at that same boundary.
      if (event.common.timestamp == 0) {
        event.common.timestamp = NextTimestamp();
      }
      lastIssuedTimestamp = std::max(lastIssuedTimestamp, event.common.timestamp);
      SDL_Event requested = event;
      const bool queued = Push(event, requested);
      if (queued) {
        lastIssuedTimestamp = std::max(lastIssuedTimestamp, requested.common.timestamp);
      }
      const bool unchanged = queued && MatchesSubmission(requested, event);
      if (queued && !unchanged) {
        RetireAlteredInsertion(event);
      }
      // A callback can queue the text even when the outer push failed.
      const bool ownsText = requested.type != SDL_EVENT_TEXT_INPUT || KeepFirstTextOwner(requested.text.text);
      if (unchanged && ownsText) {
        ++accepted;
        return true;
      }
      if (rejected == 0) {
        firstRejectedStep = step;
        firstRejectedType = requested.type;
      }
      ++rejected;
      return false;
    }

    /**
     * @brief Compare the scripted fields before and after SDL callbacks, excluding padding.
     */
    [[nodiscard]] static bool MatchesSubmission(
      const SDL_Event& requested,
      const SDL_Event& actual
    )
    {
      if (requested.type != actual.type || requested.common.timestamp != actual.common.timestamp) {
        return false;
      }
      const auto bits = [](const float& value) {
        return std::bit_cast<Uint32>(value);
      };
      switch (requested.type) {
      case SDL_EVENT_KEY_DOWN:
      case SDL_EVENT_KEY_UP:
        return requested.key.windowID == actual.key.windowID && requested.key.which == actual.key.which &&
          requested.key.scancode == actual.key.scancode && requested.key.key == actual.key.key &&
          requested.key.mod == actual.key.mod && requested.key.raw == actual.key.raw &&
          requested.key.down == actual.key.down && requested.key.repeat == actual.key.repeat;
      case SDL_EVENT_TEXT_INPUT:
        return requested.text.windowID == actual.text.windowID && requested.text.text == actual.text.text;
      case SDL_EVENT_MOUSE_MOTION:
        return requested.motion.windowID == actual.motion.windowID && requested.motion.which == actual.motion.which &&
          requested.motion.state == actual.motion.state && bits(requested.motion.x) == bits(actual.motion.x) &&
          bits(requested.motion.y) == bits(actual.motion.y) &&
          bits(requested.motion.xrel) == bits(actual.motion.xrel) &&
          bits(requested.motion.yrel) == bits(actual.motion.yrel);
      case SDL_EVENT_MOUSE_BUTTON_DOWN:
      case SDL_EVENT_MOUSE_BUTTON_UP:
        return SameMouseButtonEdge(requested.button, actual.button);
      case SDL_EVENT_MOUSE_WHEEL:
        return requested.wheel.windowID == actual.wheel.windowID && requested.wheel.which == actual.wheel.which &&
          bits(requested.wheel.x) == bits(actual.wheel.x) && bits(requested.wheel.y) == bits(actual.wheel.y) &&
          requested.wheel.direction == actual.wheel.direction &&
          bits(requested.wheel.mouse_x) == bits(actual.wheel.mouse_x) &&
          bits(requested.wheel.mouse_y) == bits(actual.wheel.mouse_y) &&
          requested.wheel.integer_x == actual.wheel.integer_x && requested.wheel.integer_y == actual.wheel.integer_y;
      case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
        return requested.window.windowID == actual.window.windowID && requested.window.data1 == actual.window.data1 &&
          requested.window.data2 == actual.window.data2;
      default:
        return false;
      }
    }

  private:
    /**
     * SDL transfers a temporary string to the first event that queues its address in a string field.
     * A filter or watch on this thread can insert that owner before ours. Keep the owner and
     * independently stored strings, even with equal contents.
     */
    [[nodiscard]] static bool KeepFirstTextOwner(
      const char* text
    )
    {
      if (!text) {
        return false;
      }
      struct TextOwners
      {
        const char* text;
        unsigned count = 0;
      } owners{text};
      SDL_FilterEvents([](void* data, SDL_Event* queued) {
        auto& owners = *static_cast<TextOwners*>(data);
        bool sharesText;
        switch (queued->type) {
        case SDL_EVENT_TEXT_INPUT:
          sharesText = queued->text.text == owners.text;
          break;
        case SDL_EVENT_TEXT_EDITING:
          sharesText = queued->edit.text == owners.text;
          break;
        case SDL_EVENT_DROP_BEGIN:
        case SDL_EVENT_DROP_FILE:
        case SDL_EVENT_DROP_TEXT:
        case SDL_EVENT_DROP_COMPLETE:
        case SDL_EVENT_DROP_POSITION:
          sharesText = queued->drop.source == owners.text || queued->drop.data == owners.text;
          break;
        default:
          return true;
        }
        return !sharesText || ++owners.count == 1;
      }, &owners);
      return owners.count == 1;
    }

    /**
     * The pinned SDL calls its filter and watches in registration order before it appends.
     * A callback can append a verbatim copy first. Stamp only our own pointer after those
     * callbacks. Later copies follow it. A successful press never scans the queue.
     */
    struct PressStamp
    {
      SDL_Event* event;
      Uint64 expected;
    };

    static bool SDLCALL StampPress(
      void* context,
      SDL_Event* event
    )
    {
      auto& stamp = *static_cast<PressStamp*>(context);
      if (stamp.event == event && event->common.timestamp == stamp.expected) {
        const auto now = SDL_GetTicksNS();
        // An earlier watch can reenter SDL_PushEvent with this very pointer.
        // The outer insertion must follow the last stamp we issued, even in the same clock tick.
        stamp.expected = now > stamp.expected ? now : stamp.expected + 1;
        event->common.timestamp = stamp.expected;
      }
      return true;
    }

    [[nodiscard]] static bool Push(
      SDL_Event& event,
      SDL_Event& requested
    )
    {
      switch (event.type) {
      case SDL_EVENT_KEY_DOWN:
      case SDL_EVENT_MOUSE_BUTTON_DOWN:
        break;
      case SDL_EVENT_TEXT_INPUT:
        return event.text.text && SDL_PushEvent(&event);
      case SDL_EVENT_KEY_UP:
      case SDL_EVENT_MOUSE_MOTION:
      case SDL_EVENT_MOUSE_BUTTON_UP:
      case SDL_EVENT_MOUSE_WHEEL:
      case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
        return SDL_PushEvent(&event);
      default:
        return false;
      }
      PressStamp stamp{&event, event.common.timestamp};
      if (!SDL_AddEventWatch(StampPress, &stamp)) {
        return false;
      }
      const bool queued = SDL_PushEvent(&event);
      SDL_RemoveEventWatch(StampPress, &stamp);
      if (!queued) {
        return false;
      }
      if (stamp.expected <= requested.common.timestamp) {
        RetireAlteredInsertion(event);
        return false;
      }
      requested.common.timestamp = stamp.expected;
      return true;
    }

    static void RetireAlteredInsertion(
      const SDL_Event& inserted
    )
    {
      struct QueuedInsertion
      {
        const SDL_Event& inserted;
        const SDL_Event* lastMatch = nullptr;
      } insertion{inserted};

      // SDL_AddEvent copies the supplied union byte for byte after callbacks return.
      // The last exact copy is ours even if a callback changed its type to an unsupported one.
      SDL_FilterEvents([](void* context, SDL_Event* queued) {
        auto& match = *static_cast<QueuedInsertion*>(context);
        if (SDL_memcmp(queued, &match.inserted, sizeof(*queued)) == 0) {
          match.lastMatch = queued;
        }
        return true;
      }, &insertion);
      if (insertion.lastMatch != nullptr) {
        SDL_FilterEvents([](void* context, SDL_Event* queued) {
          const auto& match = *static_cast<QueuedInsertion*>(context);
          return queued != match.lastMatch || SDL_memcmp(queued, &match.inserted, sizeof(*queued)) != 0;
        }, &insertion);
      }
    }
  };
} // namespace platform::window::sdl

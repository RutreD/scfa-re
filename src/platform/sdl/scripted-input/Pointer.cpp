// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "platform/sdl/scripted-input/Pointer.h"
#include "platform/sdl/scripted-input/InputState.h"
#include "platform/sdl/scripted-input/NativeMouse.h"
#include "platform/sdl/scripted-input/Targets.h"
#include "platform/sdl/scripted-input/device/MouseSource.h"
#include "platform/sdl/MouseButtonEdge.h"
#include "platform/sdl/TestInput.h"
#include "scfa/core/utils/Logging.h"

#include <cmath>
#include <limits>
#include <utility>
#include <SDL3/SDL.h>

/**
 * Internal SDL entry points from SDL_keyboard_c.h and SDL_mouse_c.h.
 */
extern "C" bool SDL_SetKeyboardFocus(SDL_Window* window);
extern "C" void SDL_SetMouseFocus(SDL_Window* window);
extern "C" bool SDL_GetRelativeMouseMode(void);

namespace platform::window::test::steps
{
  namespace
  {
    static_assert(SDL_BUTTON_RIGHT - SDL_BUTTON_LEFT == 2);

    [[nodiscard]] bool RequiresRelativePointer(
      SDL_Window* const window
    )
    {
      return SDL_GetRelativeMouseMode() || SDL_GetWindowRelativeMouseMode(window);
    }

    /**
     * Only the window thread reads or changes the last accepted position. Zero denotes no owner.
     */
    struct ScriptCursor
    {
      SDL_WindowID owner = 0;
      float x = 0;
      float y = 0;
    };
    ScriptCursor sCursor;
    ToolPressHook sToolPress = nullptr;

    /**
     * Client pixels to the window's points, which SDL's mouse events carry.
     */
    [[nodiscard]] bool ToPoints(
      SDL_Window* const window,
      const float pixelX,
      const float pixelY,
      float& x,
      float& y
    )
    {
      int width = 0;
      int height = 0;
      if (
        !SDL_GetWindowSizeInPixels(window, &width, &height) || pixelX < 0 || pixelY < 0 ||
        pixelX >= static_cast<float>(width) || pixelY >= static_cast<float>(height)
      ) {
        return false;
      }
      const float density = SDL_GetWindowPixelDensity(window);
      if (!(density > 0)) {
        return false;
      }
      x = pixelX / density;
      y = pixelY / density;
      if (
        const auto* area = SDL_GetWindowMouseRect(window);
        area && !(SDL_GetWindowFlags(window) & SDL_WINDOW_MOUSE_CAPTURE)
      ) {
        const SDL_Point point{static_cast<int>(x), static_cast<int>(y)};
        return SDL_PointInRect(&point, area);
      }
      return true;
    }

    [[nodiscard]] Uint8 ButtonOf(
      const std::string_view name
    )
    {
      if (name == "right") {
        return SDL_BUTTON_RIGHT;
      }
      if (name == "middle") {
        return SDL_BUTTON_MIDDLE;
      }
      return name == "left" ? SDL_BUTTON_LEFT : 0;
    }

    /**
     * Validate each native insertion synchronously, before sending the next sample.
     */
    [[nodiscard]] bool PushMotion(
      InputState& script,
      SDL_Window* const window,
      const float x,
      const float y,
      const unsigned steps = 1
    )
    {
      if (RequiresRelativePointer(window)) {
        script.stepFailure = "absolute mouse step in relative mode";
        return false;
      }
      if (SDL_GetKeyboardFocus() != window && !SDL_SetKeyboardFocus(window)) {
        script.stepFailure = "could not focus the target window";
        return false;
      }
      if (script.stepFailure) {
        return false;
      }
      const bool entered = SDL_GetMouseFocus() != window;
      if (entered) {
        // Otherwise the focus transition replaces our motion with a synthetic one that loses its timestamp.
        SDL_SetMouseFocus(window);
        if (script.stepFailure) {
          return false;
        }
      }
      float fromX = 0;
      float fromY = 0;
      auto heldButtons = SDL_GetMouseState(&fromX, &fromY);
      for (const auto& held : script.heldMouseButtons) {
        if (held.press.windowID != 0) {
          heldButtons |= SDL_BUTTON_MASK(held.press.button);
        }
      }
      float lastX = fromX;
      float lastY = fromY;
      bool admittedMotion = false;
      const auto id = SDL_GetWindowID(window);
      SDL_MouseMotionEvent motion{};
      motion.type = SDL_EVENT_MOUSE_MOTION;
      motion.windowID = id;
      motion.which = kAbsoluteMouseId;
      motion.state = heldButtons;
      for (unsigned i = 1; i <= steps && !script.stepFailure; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(steps);
        const float nextX = i == steps ? x : fromX + (x - fromX) * t;
        const float nextY = i == steps ? y : fromY + (y - fromY) * t;
        if ((i != 1 || !entered) && nextX == lastX && nextY == lastY) {
          continue;
        }
        motion.timestamp = script.queue.NextTimestamp();
        motion.x = nextX;
        motion.y = nextY;
        if (!SendMotion(script, motion)) {
          if (!script.stepFailure) {
            script.stepFailure = "SDL did not queue the mouse motion";
          }
          break;
        }
        admittedMotion = true;
        lastX = nextX;
        lastY = nextY;
      }
      float actualX = 0;
      float actualY = 0;
      SDL_GetMouseState(&actualX, &actualY);
      if (!script.stepFailure && (SDL_GetMouseFocus() != window || actualX != lastX || actualY != lastY)) {
        script.stepFailure = "SDL did not queue the mouse motion";
      }
      // A refused sample can still move the SDL device. Release only at a position the handler could have seen.
      if (script.stepFailure && !admittedMotion) {
        return false;
      }
      sCursor = {id, lastX, lastY};
      for (auto& held : script.heldMouseButtons) {
        if (held.press.windowID == id) {
          held.releaseX = lastX;
          held.releaseY = lastY;
        }
      }
      return !script.stepFailure;
    }

    [[nodiscard]] bool MatchesMouseButtonEdge(
      const SDL_Event& event,
      const SDL_MouseButtonEvent& expected
    )
    {
      return event.type == expected.type && sdl::SameMouseButtonEdge(event.button, expected);
    }

    /**
     * A relative up or cleanup belongs to the press owner even after a focus change.
     * SDL appended our copy after all callback insertions, including identical ones.
     */
    void RouteMouseRelease(
      MouseButtonReceipt& receipt,
      const HeldMouseButton& held,
      const bool cleanup
    )
    {
      if (!receipt.queued) {
        return;
      }
      const bool alive = SDL_GetWindowFromID(held.press.windowID) != nullptr;
      if (
        alive && receipt.edge.windowID == held.press.windowID &&
        (!cleanup || (held.releaseX == receipt.edge.x && held.releaseY == receipt.edge.y))
      ) {
        return;
      }
      struct Route
      {
        const SDL_MouseButtonEvent& edge;
        const HeldMouseButton& held;
        bool alive;
        SDL_Event* last = nullptr;
        bool queued = false;
      } route{receipt.edge, held, alive};
      SDL_FilterEvents([](void* data, SDL_Event* event) {
        auto& target = *static_cast<Route*>(data);
        if (MatchesMouseButtonEdge(*event, target.edge)) {
          target.last = event;
        }
        return true;
      }, &route);
      receipt.queued = false;
      SDL_FilterEvents([](void* data, SDL_Event* event) {
        auto& target = *static_cast<Route*>(data);
        if (target.last != event || !MatchesMouseButtonEdge(*event, target.edge)) {
          return true;
        }
        if (!target.alive) {
          return false;
        }
        event->button.windowID = target.held.press.windowID;
        event->button.x = target.held.releaseX;
        event->button.y = target.held.releaseY;
        target.last = nullptr;
        target.queued = true;
        return true;
      }, &route);
      receipt.queued = route.queued;
    }

    /**
     * The null target keeps SDL from updating focus. The receipt uses SDL's raw focus and position.
     */
    void SendUnpositionedMouseRelease(
      InputState& script,
      MouseButtonReceipt& receipt,
      const Uint8 button,
      const Uint8 clicks
    )
    {
      auto& edge = receipt.edge;
      edge.type = SDL_EVENT_MOUSE_BUTTON_UP;
      edge.timestamp = script.queue.NextTimestamp();
      const auto keyboardFocus = SDL_GetKeyboardFocus();
      // SDL reports the global device for warp emulation, which does not set the window's relative mode flag.
      const bool deviceRelative =
        SDL_GetRelativeMouseMode() && keyboardFocus != nullptr && SDL_GetWindowRelativeMouseMode(keyboardFocus);
      edge.which = deviceRelative ? ScriptMouseId() : kAbsoluteMouseId;
      edge.button = button;
      edge.clicks = clicks;
      const auto mouseFocus = SDL_GetMouseFocus();
      edge.windowID = mouseFocus != nullptr ? SDL_GetWindowID(mouseFocus) : 0;
      SDL_GetMouseState(&edge.x, &edge.y);
      SendButton(script, receipt);
    }

    bool PushButton(
      InputState& script,
      SDL_Window* const window,
      const float x,
      const float y,
      const Uint8 button,
      const bool down,
      const Uint8 clicks
    )
    {
      auto& held = script.heldMouseButtons[button - SDL_BUTTON_LEFT];
      const SDL_WindowID id = SDL_GetWindowID(window);
      if (down && (held.press.windowID != 0 || (SDL_GetMouseState(nullptr, nullptr) & SDL_BUTTON_MASK(button)) != 0)) {
        script.stepFailure = "mouse button is already held";
        return false;
      }
      if (!down && held.press.windowID != id) {
        script.stepFailure = held.press.windowID == 0 ? "mouse release has no scripted press"
                                                      : "mouse release targets a different window from the press";
        return false;
      }
      if (down && !PrepareMousePress(script)) {
        return false;
      }
      MouseButtonReceipt receipt;
      if (!down && RequiresRelativePointer(window)) {
        SendUnpositionedMouseRelease(script, receipt, button, clicks);
      } else {
        if (!PushMotion(script, window, x, y) || !CheckMouseOwnership(script)) {
          return false;
        }
        receipt.edge.type = down ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
        receipt.edge.timestamp = script.queue.NextTimestamp();
        receipt.edge.windowID = id;
        receipt.edge.which = kAbsoluteMouseId;
        receipt.edge.button = button;
        receipt.edge.down = down;
        receipt.edge.clicks = clicks;
        receipt.edge.x = x;
        receipt.edge.y = y;
        if (down && sToolPress) {
          sToolPress(ToolPress::Prepare, receipt.edge);
        }
        SendButton(script, receipt);
      }
      if (!down) {
        held.sentReleaseClicks = clicks;
        RouteMouseRelease(receipt, held, false);
      }
      if (down) {
        held = {receipt.edge, x, y};
        if (!receipt.queued) {
          held.press.timestamp = 0;
        } else if (sToolPress) {
          sToolPress(ToolPress::Queued, receipt.edge);
        }
      } else if (receipt.queued) {
        held = {};
      }
      if (!receipt.queued && !script.stepFailure) {
        script.stepFailure = down ? "SDL did not queue the mouse press" : "SDL did not queue the mouse release";
      }
      return receipt.queued && !script.stepFailure;
    }

    void CancelPress(
      const HeldMouseButton& held
    )
    {
      const auto& press = held.press;
      struct PendingPress
      {
        const SDL_MouseButtonEvent& press;
        bool removed = false;
      } withdrawal{press};
      SDL_FilterEvents([](void* data, SDL_Event* event) {
        auto& pending = *static_cast<PendingPress*>(data);
        if (!pending.removed && MatchesMouseButtonEdge(*event, pending.press)) {
          pending.removed = true;
          return false;
        }
        return true;
      }, &withdrawal);
      if (held.cancel) {
        held.cancel(press.button);
      }
      if (sToolPress) {
        sToolPress(ToolPress::Cancel, press);
      }
    }

    void ReleaseOwnedButton(
      InputState& script,
      HeldMouseButton& owned
    )
    {
      const auto held = std::exchange(owned, {});
      const auto& press = held.press;
      if (!held.sentReleaseClicks && !(ScriptMouseButtons() & SDL_BUTTON_MASK(press.button))) {
        if (press.timestamp) {
          if (!script.stepFailure) {
            script.stepFailure = "scripted mouse hold ended outside the script";
          }
          CancelPress(held);
        }
        return;
      }
      MouseButtonReceipt release;
      release.discard = !press.timestamp || !SDL_GetWindowFromID(press.windowID);
      // SDL clears the source before the queue can refuse the event. A second native up
      // would take the same button from a different mouse (SDL_mouse.c, GetMouseInputSource).
      if (held.sentReleaseClicks) {
        release.edge.clicks = held.sentReleaseClicks;
      } else {
        SendUnpositionedMouseRelease(script, release, press.button, 1);
      }
      if (!press.timestamp) {
        return;
      }
      RouteMouseRelease(release, held, true);
      if (release.queued) {
        return;
      }
      if (!SDL_GetWindowFromID(press.windowID)) {
        if (!script.stepFailure) {
          script.stepFailure = "mouse window disappeared before release";
        }
      } else {
        if (!script.stepFailure) {
          script.stepFailure = "SDL did not queue a mouse cleanup release";
        }
        // A native attempt can clear device state before the queue refuses it.
        SDL_Event event{};
        event.type = SDL_EVENT_MOUSE_BUTTON_UP;
        event.button.windowID = press.windowID;
        event.button.button = press.button;
        event.button.clicks = release.edge.clicks;
        event.button.x = held.releaseX;
        event.button.y = held.releaseY;
        if (script.queue.Submit(event, script.next)) {
          return;
        }
        script.rejectedMouseReleases |= SDL_BUTTON_MASK(press.button);
      }
      CancelPress(held);
    }

    /**
     * SDL queues each enabled focus edge whose window flag changes.
     */
    [[nodiscard]] unsigned FocusTransitionEventCount(
      SDL_Window* const previous,
      SDL_Window* const target,
      const SDL_WindowFlags flag,
      const SDL_EventType lost,
      const SDL_EventType gained
    )
    {
      if (previous == target) {
        return 0;
      }
      const bool loses = previous != nullptr && (SDL_GetWindowFlags(previous) & flag) != 0 && SDL_EventEnabled(lost);
      const bool gains = (SDL_GetWindowFlags(target) & flag) == 0 && SDL_EventEnabled(gained);
      return (loses ? 1U : 0U) + (gains ? 1U : 0U);
    }
  } // namespace

  void ObserveButton(
    InputState& script,
    const SDL_MouseButtonEvent& button,
    const CancelButton cancel
  )
  {
    if (button.button >= SDL_BUTTON_LEFT && button.button <= SDL_BUTTON_RIGHT) {
      auto& held = script.heldMouseButtons[button.button - SDL_BUTTON_LEFT];
      // Poll state is shared across engine windows. Any later edge replaces this receiver.
      held.cancel = held.press.timestamp && sdl::SameMouseButtonEdge(button, held.press) ? cancel : nullptr;
    }
  }

  bool HasScriptCursor() noexcept
  {
    return sCursor.owner != 0;
  }

  bool CheckMouseOwnership(
    InputState& script
  )
  {
    SDL_MouseButtonFlags owned = 0;
    for (const auto& held : script.heldMouseButtons) {
      if (held.press.windowID && !held.sentReleaseClicks) {
        owned |= SDL_BUTTON_MASK(held.press.button);
      }
    }
    if (owned && (ScriptMouseButtons() & owned) != owned) {
      if (!script.stepFailure) {
        script.stepFailure = "scripted mouse hold ended outside the script";
      }
      return false;
    }
    return true;
  }

  bool AwaitButtonDispatch(
    InputState& script
  )
  {
    for (auto& held : script.heldMouseButtons) {
      if (held.press.windowID) {
        // Each handler may poll the other buttons, Shift and the cursor, even on the last up.
        ReleaseOwnedButton(script, held);
        return !script.stepFailure && !script.queue.rejected;
      }
    }
    return false;
  }

  void ReleaseMouseButtons(
    InputState& script
  )
  {
    sCursor = {};
    for (auto& held : script.heldMouseButtons) {
      if (held.press.windowID) {
        ReleaseOwnedButton(script, held);
      }
    }
    EndMouseSubmission(script);
  }

  void RunMouse(
    InputState& script,
    const Arguments words
  )
  {
    if (!ScriptMouseId()) {
      script.stepFailure = "could not acquire a script mouse source";
      return;
    }
    const auto verb = words[0];
    SDL_Window* const window = RequireWindow(script, words.size() > 1 ? std::string_view{words[1]} : "");
    if (window == nullptr) {
      return;
    }
    const auto coordinate = [&words](const std::size_t index, float& value) {
      return index < words.size() && ReadNumber(words[index], value) &&
        std::fabs(static_cast<double>(value)) < std::numeric_limits<int>::max();
    };
    float x = 0.0f;
    float y = 0.0f;
    if (!coordinate(2, x) || !coordinate(3, y)) {
      script.stepFailure = "mouse step requires finite coordinates";
      return;
    }
    if (!ToPoints(window, x, y, x, y)) {
      script.stepFailure = "mouse coordinates outside the target window";
      return;
    }
    if (verb == "move") {
      if (!PushMotion(script, window, x, y)) {
        return;
      }
    } else if (verb == "down" || verb == "up") {
      const Uint8 button = ButtonOf(words.size() > 4 ? words[4] : "left");
      if (button == 0) {
        script.stepFailure = "unknown mouse button";
        return;
      }
      PushButton(script, window, x, y, button, verb == "down", 1);
    } else if (verb == "click") {
      const Uint8 button = ButtonOf(words.size() > 4 ? words[4] : "left");
      unsigned int clicks = 1;
      if (button == 0 || (words.size() > 5 && !ReadNumber(words[5], clicks)) || clicks == 0 || clicks > 255) {
        script.stepFailure = "click requires a known mouse button and a valid click count";
        return;
      }
      for (unsigned int click = 1; click <= clicks; ++click) {
        if (
          !PushButton(script, window, x, y, button, true, static_cast<Uint8>(click)) ||
          !PushButton(script, window, x, y, button, false, static_cast<Uint8>(click))
        ) {
          return;
        }
      }
    } else if (verb == "drag") {
      float toX = 0.0f;
      float toY = 0.0f;
      unsigned int steps = 8;
      if (
        !coordinate(4, toX) || !coordinate(5, toY) || (words.size() > 6 && !ReadNumber(words[6], steps)) ||
        steps == 0 || steps > 65'535
      ) {
        script.stepFailure = "drag requires finite coordinates and a valid step count";
        return;
      }
      if (!ToPoints(window, toX, toY, toX, toY)) {
        script.stepFailure = "mouse coordinates outside the target window";
        return;
      }
      if (RequiresRelativePointer(window)) {
        script.stepFailure = "absolute mouse step in relative mode";
        return;
      }
      float fromX = 0.0f;
      float fromY = 0.0f;
      SDL_GetMouseState(&fromX, &fromY);
      const auto mouseFocus = SDL_GetMouseFocus();
      const unsigned startMotion = mouseFocus != window || fromX != x || fromY != y ? 1U : 0U;
      const unsigned focusEvents =
        FocusTransitionEventCount(
          SDL_GetKeyboardFocus(),
          window,
          SDL_WINDOW_INPUT_FOCUS,
          SDL_EVENT_WINDOW_FOCUS_LOST,
          SDL_EVENT_WINDOW_FOCUS_GAINED
        ) +
        FocusTransitionEventCount(
          mouseFocus, window, SDL_WINDOW_MOUSE_FOCUS, SDL_EVENT_WINDOW_MOUSE_LEAVE, SDL_EVENT_WINDOW_MOUSE_ENTER
        );
      // An oversized drag must fail before the press can move the pointer or take focus.
      // SDL_MAX_QUEUED_EVENTS in the pinned SDL src/events/SDL_events.c.
      constexpr unsigned queueCapacity = 65'535;
      unsigned queued = 0;
      SDL_FilterEvents([](void* context, SDL_Event*) {
        ++*static_cast<unsigned*>(context);
        return true;
      }, &queued);
      if (queued + focusEvents + startMotion + steps + 2 > queueCapacity) {
        script.stepFailure = "drag does not fit in the SDL queue";
        return;
      }
      if (!PushButton(script, window, x, y, SDL_BUTTON_LEFT, true, 1) || !PushMotion(script, window, toX, toY, steps)) {
        return;
      }
      PushButton(script, window, toX, toY, SDL_BUTTON_LEFT, false, 1);
    } else if (verb == "wheel") {
      float notches = 1.0f;
      if (
        words.size() > 4 &&
        (!ReadNumber(words[4], notches) || notches == 0.0f ||
         std::fabs(static_cast<double>(notches)) * 120.0 >= std::numeric_limits<int>::max() || !std::isfinite(notches))
      ) {
        script.stepFailure = "wheel requires a finite nonzero notch count";
        return;
      }
      if (!PushMotion(script, window, x, y)) {
        return;
      }
      SDL_Event event{};
      event.type = SDL_EVENT_MOUSE_WHEEL;
      event.wheel.windowID = SDL_GetWindowID(window);
      event.wheel.y = notches;
      event.wheel.direction = SDL_MOUSEWHEEL_NORMAL;
      event.wheel.mouse_x = x;
      event.wheel.mouse_y = y;
      script.queue.Submit(event, script.next);
    }
    float stateX = 0.0f;
    float stateY = 0.0f;
    const SDL_MouseButtonFlags buttons = SDL_GetMouseState(&stateX, &stateY);
    scfa::Logf(
      "TESTINPUT mouse: window %u, mouse focus %u, keyboard focus %u, SDL state %.0f %.0f buttons 0x%x",
      SDL_GetWindowID(window),
      SDL_GetMouseFocus() != nullptr ? SDL_GetWindowID(SDL_GetMouseFocus()) : 0u,
      SDL_GetKeyboardFocus() != nullptr ? SDL_GetWindowID(SDL_GetKeyboardFocus()) : 0u,
      stateX,
      stateY,
      static_cast<unsigned int>(buttons)
    );
  }
} // namespace platform::window::test::steps

namespace platform::window::test
{
  void SetToolPressHook(
    const ToolPressHook hook
  )
  {
    steps::sToolPress = hook;
  }

  bool GetScriptMouseScreenPosition(
    int& x,
    int& y
  )
  {
    if (!steps::HasScriptCursor() || !IsActive()) {
      return false;
    }
    // A device may move or leave between the script tick and the window's poll.
    const auto cursor = steps::sCursor;
    SDL_Window* const window = SDL_GetWindowFromID(cursor.owner);
    if (!window) {
      return false;
    }
    int windowX = 0;
    int windowY = 0;
    if (!SDL_GetWindowPosition(window, &windowX, &windowY)) {
      return false;
    }
    const float density = SDL_GetWindowPixelDensity(window);
    const float scale = density > 0.0f ? density : 1.0f;
    x = static_cast<int>(std::floor((static_cast<float>(windowX) + cursor.x) * scale));
    y = static_cast<int>(std::floor((static_cast<float>(windowY) + cursor.y) * scale));
    return true;
  }
} // namespace platform::window::test

// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "platform/sdl/scripted-input/NativeMouse.h"
#include "platform/sdl/scripted-input/InputState.h"
#include "platform/sdl/scripted-input/device/MouseSource.h"

#include <utility>

/**
 * SDL's internal input entry points (src/events/SDL_mouse_c.h). The client and test link SDL statically.
 */
extern "C" void
SDL_SendMouseMotion(Uint64 timestamp, SDL_Window* window, SDL_MouseID mouseID, bool relative, float x, float y);
extern "C" void SDL_SendMouseButtonClicks(
  Uint64 timestamp,
  SDL_Window* window,
  SDL_MouseID mouseID,
  Uint8 button,
  bool down,
  int clicks
);

namespace platform::window::test::steps
{
  namespace
  {
    /**
     * The native helpers update SDL's device state but discard the result of SDL_PushEvent.
     * Only the window owner arms a receipt, and only for the duration of one synchronous call.
     */
    struct NativeSubmission
    {
      InputState& script;
      SDL_Event expected{};
      bool discard = false;
      bool queued = false;
    };

    struct PreviousFilter
    {
      SDL_EventFilter filter = nullptr;
      void* context = nullptr;
    };

    PreviousFilter sPrevious;
    thread_local NativeSubmission* sPending = nullptr;
    thread_local bool sInstalling = false;

    bool SDLCALL SubmitNativeMouse(
      void*,
      SDL_Event* event
    )
    {
      if (sInstalling) {
        // SDL_SetEventFilter visits every pending event. Do not run its original filter twice.
        return true;
      }
      if (
        !sPending || event->type != sPending->expected.type ||
        event->common.timestamp != sPending->expected.common.timestamp
      ) {
        return !sPrevious.filter || sPrevious.filter(sPrevious.context, event);
      }
      // Disarm before any callbacks. SDL's recursive dispatch now calls the original filter
      // and watches once, before auto-capture. A nested push cannot supply our receipt.
      auto& submission = *std::exchange(sPending, nullptr);
      if (submission.discard) {
        return false;
      }
      auto& expected = submission.expected;
      if (event->type == SDL_EVENT_MOUSE_MOTION) {
        // SDL alone knows the deltas from the previous sample.
        expected.motion.xrel = event->motion.xrel;
        expected.motion.yrel = event->motion.yrel;
      }
      if (sdl::TestInputQueue::MatchesSubmission(expected, *event)) {
        submission.queued = submission.script.queue.Submit(expected, submission.script.next);
      }
      // The port performed the actual insertion. Never append a second copy.
      return false;
    }

    void InstallMouseFilter()
    {
      PreviousFilter current;
      SDL_GetEventFilter(&current.filter, &current.context);
      if (current.filter != SubmitNativeMouse) {
        sPrevious = current;
        sInstalling = true;
        SDL_SetEventFilter(SubmitNativeMouse, nullptr);
        sInstalling = false;
      }
    }

    /**
     * Focus and position were validated by the owner. A null target prevents extra focus
     * and emulated touch callbacks preceding the edge (SDL_mouse.c). No cursor warp.
     */
    struct NativeCall
    {
      explicit NativeCall(
        NativeSubmission& submission
      )
      {
        InstallMouseFilter();
        sPending = &submission;
      }

      ~NativeCall()
      {
        sPending = nullptr;
      }
    };
  } // namespace

  bool SendMotion(
    InputState& script,
    const SDL_MouseMotionEvent& motion
  )
  {
    NativeSubmission submission{script};
    submission.expected.motion = motion;
    const NativeCall call{submission};
    SDL_SendMouseMotion(motion.timestamp, nullptr, ScriptMouseId(), false, motion.x, motion.y);
    return submission.queued;
  }

  void SendButton(
    InputState& script,
    MouseButtonReceipt& receipt
  )
  {
    const auto& edge = receipt.edge;
    NativeSubmission submission{script};
    submission.expected.button = receipt.edge;
    submission.discard = receipt.discard;
    const NativeCall call{submission};
    SDL_SendMouseButtonClicks(edge.timestamp, nullptr, ScriptMouseId(), edge.button, edge.down, edge.clicks);
    receipt.queued = submission.queued;
    if (receipt.queued && receipt.edge.down) {
      receipt.edge.timestamp = submission.expected.button.timestamp;
    }
  }

  bool PrepareMousePress(
    InputState& script
  )
  {
    // With auto-capture the Windows pump reconciles the script with the desktop buttons
    // whenever the real pointer is outside the window. A synthetic hold becomes an up.
    // The mouse focus is not the capture owner after a scripted motion to another
    // window, so every live window must be asked before the process-wide hint changes.
    // This runs only for a scripted press, never for a physical event.
    int count = 0;
    SDL_Window** const windows = SDL_GetWindows(&count);
    if (windows == nullptr || count < 0) {
      script.stepFailure = "could not enumerate windows to check mouse capture";
      return false;
    }
    for (int index = 0; index < count; ++index) {
      SDL_Window* const window = windows[index];
      if (window != nullptr && (SDL_GetWindowFlags(window) & SDL_WINDOW_MOUSE_CAPTURE) != 0) {
        SDL_free(windows);
        script.stepFailure = "another input source owns mouse capture";
        return false;
      }
    }
    SDL_free(windows);
    constexpr auto hint = SDL_HINT_MOUSE_AUTO_CAPTURE;
    if (!SDL_GetHintBoolean(hint, true)) {
      return true;
    }
    if (!script.captureHint && !SDL_getenv(hint)) {
      MouseCaptureHint saved;
      if (const auto* value = SDL_GetHint(hint)) {
        saved.previous.emplace(value);
      }
      // The first priority allowed by SDL is the original one. Restore both that priority
      // and the spelling of the value. An environment choice belongs to the caller.
      for (const auto priority : {SDL_HINT_DEFAULT, SDL_HINT_NORMAL, SDL_HINT_OVERRIDE}) {
        if (SDL_SetHintWithPriority(hint, "0", priority)) {
          saved.priority = priority;
          script.captureHint.emplace(std::move(saved));
          if (!SDL_GetHintBoolean(hint, true)) {
            return !script.stepFailure;
          }
          break;
        }
      }
    }
    script.stepFailure = "could not disable automatic mouse capture";
    return false;
  }

  void EndMouseSubmission(
    InputState& script
  )
  {
    if (auto saved = std::exchange(script.captureHint, std::nullopt)) {
      constexpr auto hint = SDL_HINT_MOUSE_AUTO_CAPTURE;
      const auto* current = SDL_GetHint(hint);
      // Do not write over a choice another owner made while the script ran.
      if (current && SDL_strcmp(current, "0") == 0) {
        // An unset value can still have override priority. Resetting would discard it.
        const char* const value = saved->previous ? saved->previous->c_str() : nullptr;
        const bool restored = SDL_SetHintWithPriority(hint, value, saved->priority);
        if (!restored && !script.stepFailure) {
          script.stepFailure = "could not restore automatic mouse capture";
        }
      }
    }
    // Restoring a non-null filter would replay pending events. In a dedicated script session
    // keep delegating to it until replacement or SDL shutdown. Ordinary runs install nothing.
    PreviousFilter current;
    if (
      !sPrevious.filter && SDL_GetEventFilter(&current.filter, &current.context) && current.filter == SubmitNativeMouse
    ) {
      SDL_SetEventFilter(nullptr, nullptr);
    }
  }
} // namespace platform::window::test::steps

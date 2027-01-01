// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "platform/sdl/scripted-input/Keyboard.h"
#include "platform/sdl/scripted-input/InputState.h"
#include "platform/sdl/scripted-input/Targets.h"
#include "platform/sdl/TestInput.h"
#include "platform/sdl/VirtualKey.h"
#include "scfa/core/utils/Logging.h"

#include <algorithm>
#include <atomic>
#include <utility>
#include <SDL3/SDL_keyboard.h>
#include <SDL3/SDL_timer.h>

namespace platform::window::test::steps
{
  namespace
  {
    /**
     * The modifiers a `hold` step holds (SDL_Keymod bits). Read by IsModifierHeld on the main thread's
     * key polls; written by the steps on the main thread.
     */
    std::atomic<unsigned int> sHeldModifiers{0};
    ToolMaskHooks sToolMasks{};
    struct HeldModifier
    {
      const char* name;
      SDL_Keycode key;
      SDL_Scancode scancode;
      SDL_Keymod flag;
    };

    constexpr HeldModifier kHoldableModifiers[] = {
      {"ctrl", SDLK_LCTRL, SDL_SCANCODE_LCTRL, SDL_KMOD_LCTRL},
      {"shift", SDLK_LSHIFT, SDL_SCANCODE_LSHIFT, SDL_KMOD_LSHIFT},
      {"alt", SDLK_LALT, SDL_SCANCODE_LALT, SDL_KMOD_LALT},
    };

    static_assert(std::size(kHoldableModifiers) == std::tuple_size_v<decltype(InputState::heldModifiers)>);

    [[nodiscard]] SDL_Keymod RelayedMask(
      const InputState& script,
      const SDL_KeyboardEvent& key
    )
    {
      auto mask = key.mod;
      for (Uint8 i = 0; i < script.heldCount; ++i) {
        const auto& press = script.heldModifiers[i];
        if (press.window == key.windowID) {
          // The owner receives the matching up or an explicit cancellation.
          mask &= ~kHoldableModifiers[press.modifierIndex].flag;
        }
      }
      return mask;
    }

    [[nodiscard]] bool PushKey(
      InputState& script,
      const SDL_WindowID window,
      const SDL_Keycode key,
      const SDL_Scancode scancode,
      const SDL_Keymod modifiers,
      const bool down
    )
    {
      SDL_Event event{};
      event.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
      event.key.windowID = window;
      event.key.key = key;
      event.key.scancode = scancode;
      event.key.mod = modifiers;
      event.key.down = down;
      event.key.repeat = false;
      const bool queued = script.queue.Submit(event, script.next);
      if (down && queued) {
        script.lastKeyTimestamp = event.key.timestamp;
      } else if (queued && sToolMasks.queued && HasHeldModifiers()) {
        const auto mask = static_cast<SDL_Keymod>(RelayedMask(script, event.key) & sHeldModifiers.load());
        if (mask) {
          sToolMasks.queued(event.key, mask);
        }
      }
      return queued;
    }

    [[nodiscard]] bool MatchesPress(
      const SDL_KeyboardEvent& edge,
      const KeyPress& press,
      const SDL_Keycode key,
      const SDL_Scancode scancode
    )
    {
      return edge.timestamp == press.timestamp && edge.windowID == press.window && edge.mod == press.modifiers &&
        edge.which == 0 && edge.raw == 0 && !edge.repeat && edge.down && edge.key == key && edge.scancode == scancode;
    }

    /**
     * A permanent refusal must not let the pump deliver a stranded down. Never discard input by key alone.
     */
    void WithdrawPendingPress(
      const KeyPress& press,
      const SDL_Keycode key,
      const SDL_Scancode scancode
    )
    {
      struct Pending
      {
        const KeyPress& press;
        SDL_Keycode key;
        SDL_Scancode scancode;
        bool removed = false;
      } pending{press, key, scancode};
      SDL_FilterEvents([](void* data, SDL_Event* event) {
        auto& expected = *static_cast<Pending*>(data);
        if (expected.removed || event->type != SDL_EVENT_KEY_DOWN) {
          return true;
        }
        expected.removed = MatchesPress(event->key, expected.press, expected.key, expected.scancode);
        return !expected.removed;
      }, &pending);
      if (press.cancel) {
        press.cancel(press.window, key, scancode, press.delivered);
      }
    }

    /**
     * Retry a refused up once. Admission failure stays recorded even when the cleanup succeeds.
     */
    void ReleaseKey(
      InputState& script,
      const KeyPress& press,
      const SDL_Keycode key,
      const SDL_Scancode scancode,
      const SDL_Keymod modifiers
    )
    {
      if (SDL_GetWindowFromID(press.window) == nullptr) {
        WithdrawPendingPress(press, key, scancode);
        if (script.stepFailure == nullptr) {
          script.stepFailure = "key window disappeared before release";
        }
        return;
      }
      if (
        !PushKey(script, press.window, key, scancode, modifiers, false) &&
        !PushKey(script, press.window, key, scancode, modifiers, false)
      ) {
        WithdrawPendingPress(press, key, scancode);
        if (script.firstRejectedKeyRelease == SDLK_UNKNOWN) {
          script.firstRejectedKeyRelease = key;
        }
      }
    }

    [[nodiscard]] const HeldModifier* ModifierOfWord(
      const std::string_view word
    )
    {
      const auto* const end = std::end(kHoldableModifiers);
      const auto* const modifier = std::find_if(std::begin(kHoldableModifiers), end, [&](const HeldModifier& entry) {
        return word == entry.name;
      });
      return modifier != end ? modifier : nullptr;
    }
  } // namespace

  void RunKey(
    InputState& script,
    const Arguments words
  )
  {
    SDL_Window* const window = TargetWindow(script, words);
    if (window == nullptr) {
      return;
    }
    const SDL_WindowID id = SDL_GetWindowID(window);
    const std::size_t keyIndex = words.size() > 1 && words[1].starts_with('@') ? 2 : 1;
    if (words.size() <= keyIndex) {
      script.stepFailure = "key requires a virtual key";
      return;
    }
    const int virtualKey = VirtualKeyOfWord(words[keyIndex]);
    unsigned int keycode = 0;
    int scancode = 0;
    if (virtualKey == 0 || !platform::window::sdl::KeyOfVirtualKey(virtualKey, keycode, scancode)) {
      scfa::Warnf("TESTINPUT key: no key gives virtual key 0x%X", virtualKey);
      script.stepFailure = "unknown virtual key";
      return;
    }
    std::array<KeyPress, std::size(kHoldableModifiers)> pressed{};
    std::size_t count = 0;
    SDL_Keymod held = SDL_KMOD_NONE;
    for (std::size_t index = keyIndex + 1; index < words.size(); ++index) {
      const auto* const modifier = ModifierOfWord(words[index]);
      if (modifier == nullptr || (held & modifier->flag) != 0 || modifier->scancode == scancode) {
        script.stepFailure = "invalid key modifier";
        return;
      }
      held = static_cast<SDL_Keymod>(held | modifier->flag);
      pressed[count++].modifierIndex = static_cast<Uint8>(modifier - kHoldableModifiers);
    }
    // A chord borrows existing holds. Only admitted keys belong to its unwind stack.
    held = SDL_GetModState();
    const auto scan = static_cast<SDL_Scancode>(scancode);
    int length = 0;
    const bool* const keyboard = SDL_GetKeyboardState(&length);
    const auto heldPrimary = [scan, held](const HeldModifier& modifier) {
      return modifier.scancode == scan && (held & modifier.flag) != 0;
    };
    if (
      scancode <= SDL_SCANCODE_UNKNOWN || scancode >= length || keyboard[scancode] ||
      std::any_of(std::begin(kHoldableModifiers), std::end(kHoldableModifiers), heldPrimary)
    ) {
      script.stepFailure = "key is unavailable or already held";
      return;
    }
    std::size_t acquired = 0;
    for (std::size_t index = 0; index < count && !script.stepFailure; ++index) {
      const auto key = pressed[index].modifierIndex;
      const auto& modifier = kHoldableModifiers[key];
      if ((held & modifier.flag) != 0) {
        continue;
      }
      const auto next = static_cast<SDL_Keymod>(held | modifier.flag);
      if (!PushKey(script, id, modifier.key, modifier.scancode, next, true)) {
        break;
      }
      held = next;
      pressed[acquired++] = {script.lastKeyTimestamp, id, next, key};
    }
    if (!script.stepFailure && script.queue.rejected == 0 && PushKey(script, id, keycode, scan, held, true)) {
      ReleaseKey(script, {script.lastKeyTimestamp, id, held}, keycode, scan, held);
    }
    while (acquired != 0) {
      const auto& press = pressed[--acquired];
      const auto& modifier = kHoldableModifiers[press.modifierIndex];
      held = static_cast<SDL_Keymod>(held & ~modifier.flag);
      ReleaseKey(script, press, modifier.key, modifier.scancode, held);
    }
  }

  /**
   * Hold modifiers across frames. An already pressed physical modifier never becomes script-owned.
   */
  void RunHold(
    InputState& script,
    const Arguments words
  )
  {
    SDL_Window* const window = KeyWindow(script);
    if (window == nullptr) {
      return;
    }
    std::array<Uint8, std::size(kHoldableModifiers)> requested{};
    unsigned int mask = 0;
    for (std::size_t index = 1; index < words.size(); ++index) {
      const auto* const modifier = ModifierOfWord(words[index]);
      if (modifier == nullptr || (mask & modifier->flag) != 0) {
        script.stepFailure = "invalid or missing step arguments";
        return;
      }
      mask |= modifier->flag;
      requested[index - 1] = static_cast<Uint8>(modifier - kHoldableModifiers);
    }
    unsigned int requestedMask = sHeldModifiers.load();
    const SDL_WindowID id = SDL_GetWindowID(window);
    for (std::size_t i = 0; i < words.size() - 1 && !script.stepFailure; ++i) {
      const auto key = requested[i];
      const auto& modifier = kHoldableModifiers[key];
      const unsigned int held = SDL_GetModState() | requestedMask;
      if ((held & modifier.flag) != 0) {
        // Borrow the physical hold for polling. Its later release must not cancel the script's request.
        requestedMask |= modifier.flag;
        continue;
      }
      const auto next = static_cast<SDL_Keymod>(held | modifier.flag);
      if (!PushKey(script, id, modifier.key, modifier.scancode, next, true)) {
        break;
      }
      requestedMask |= modifier.flag;
      script.heldModifiers[script.heldCount++] = {script.lastKeyTimestamp, id, next, key};
    }
    sHeldModifiers = requestedMask;
    RefreshHeldModifiers(script);
  }

  static void ObserveModifier(
    InputState& script,
    const SDL_KeyboardEvent& key,
    const CancelModifier cancel,
    const bool windowLocal
  )
  {
    for (Uint8 index = 0; index < script.heldCount; ++index) {
      auto& press = script.heldModifiers[index];
      if ((windowLocal && key.windowID != press.window) || (press.cancel && press.cancel != cancel)) {
        continue;
      }
      const auto& modifier = kHoldableModifiers[press.modifierIndex];
      if (key.scancode == modifier.scancode && !key.repeat) {
        press.cancel = MatchesPress(key, press, modifier.key, modifier.scancode) ? cancel : nullptr;
      }
      press.delivered = key.mod;
    }
  }

  void ObservePolledModifier(
    InputState& script,
    const SDL_KeyboardEvent& key,
    const CancelModifier cancel
  )
  {
    ObserveModifier(script, key, cancel, false);
  }

  void SetToolMaskHooks(
    const ToolMaskHooks hooks
  )
  {
    sToolMasks = hooks;
  }

  SDL_Keymod ObserveToolModifier(
    InputState& script,
    const SDL_KeyboardEvent& key,
    const CancelModifier cancel
  )
  {
    if (!HasHeldModifiers()) {
      return SDL_KMOD_NONE;
    }
    ObserveModifier(script, key, cancel, true);
    return RelayedMask(script, key);
  }

  void RestoreModifiers(
    InputState& script,
    SDL_Event& event
  )
  {
    // The native pump may have reconciled state after the last tick. The keyboard
    // array stays physical. A borrowed key up is still a real, deliverable edge.
    RefreshHeldModifiers(script);
    if (event.type != SDL_EVENT_KEY_DOWN && event.type != SDL_EVENT_KEY_UP) {
      return;
    }
    for (Uint8 index = 0; index < script.heldCount; ++index) {
      const auto& press = script.heldModifiers[index];
      const auto& modifier = kHoldableModifiers[press.modifierIndex];
      if (MatchesPress(event.key, press, modifier.key, modifier.scancode)) {
        return; // Preserve the recorded order within a chord.
      }
    }
    event.key.mod |= static_cast<SDL_Keymod>(sHeldModifiers.load(std::memory_order_relaxed));
  }

  bool HasHeldModifiers()
  {
    return sHeldModifiers.load(std::memory_order_relaxed) != 0;
  }

  void RunRelease(
    InputState& script
  )
  {
    if (!HasHeldModifiers()) {
      return;
    }
    sHeldModifiers = 0;
    const auto* const keyboard = SDL_GetKeyboardState(nullptr);
    auto emulated = std::exchange(script.emulatedModifiers, SDL_KMOD_NONE);
    SDL_Keymod ended = SDL_KMOD_NONE;
    while (script.heldCount != 0) {
      const auto press = script.heldModifiers[--script.heldCount];
      const auto& modifier = kHoldableModifiers[press.modifierIndex];
      emulated = static_cast<SDL_Keymod>(emulated & ~modifier.flag);
      if (keyboard[modifier.scancode]) {
        // A physical down in the same receiver has already taken over the press.
        // In another receiver it cannot clear the original receiver's local copy.
        WithdrawPendingPress(press, modifier.key, modifier.scancode);
        continue;
      }
      ended |= modifier.flag;
      const auto held = static_cast<SDL_Keymod>(SDL_GetModState() & ~modifier.flag);
      SDL_SetModState(held);
      ReleaseKey(script, press, modifier.key, modifier.scancode, held);
    }
    for (const auto& modifier : kHoldableModifiers) {
      if ((emulated & modifier.flag) != 0 && !keyboard[modifier.scancode]) {
        SDL_SetModState(static_cast<SDL_Keymod>(SDL_GetModState() & ~modifier.flag));
        ended |= modifier.flag;
      }
    }
    if (sToolMasks.ended) {
      sToolMasks.ended(ended);
    }
  }

  void RefreshHeldModifiers(
    InputState& script
  )
  {
    if (const unsigned int held = sHeldModifiers.load(); held != 0u) {
      const auto current = SDL_GetModState();
      const auto missing = static_cast<SDL_Keymod>(held & ~static_cast<unsigned int>(current));
      if (missing != SDL_KMOD_NONE) {
        script.emulatedModifiers = static_cast<SDL_Keymod>(script.emulatedModifiers | missing);
        SDL_SetModState(static_cast<SDL_Keymod>(current | missing));
      }
    }
  }
} // namespace platform::window::test::steps

namespace platform::window::test
{
  bool IsModifierHeld(
    const int virtualKey
  )
  {
    const unsigned int held = steps::sHeldModifiers.load(std::memory_order_relaxed);
    if (held == 0u) {
      return false;
    }
    switch (virtualKey) {
    case 0x10: // VK_SHIFT
    case 0xA0: // VK_LSHIFT
    case 0xA1: // VK_RSHIFT
      return (held & SDL_KMOD_SHIFT) != 0u;
    case 0x11: // VK_CONTROL
    case 0xA2: // VK_LCONTROL
    case 0xA3: // VK_RCONTROL
      return (held & SDL_KMOD_CTRL) != 0u;
    case 0x12: // VK_MENU
    case 0xA4: // VK_LMENU
    case 0xA5: // VK_RMENU
      return (held & SDL_KMOD_ALT) != 0u;
    default:
      return false;
    }
  }
} // namespace platform::window::test

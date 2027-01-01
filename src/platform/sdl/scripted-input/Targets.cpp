// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "platform/sdl/scripted-input/Targets.h"
#include "platform/sdl/scripted-input/InputState.h"

#include <algorithm>
#include <SDL3/SDL_keyboard.h>

namespace platform::window::test::steps
{
  namespace
  {
    struct WindowChoice
    {
      SDL_Window* window = nullptr;
      bool ambiguous = false;

      void Add(
        SDL_Window* const next
      ) noexcept
      {
        ambiguous |= window != nullptr;
        window = next;
      }
    };

    [[nodiscard]] WindowChoice FindWindow(
      const InputState& script,
      const std::string_view name
    )
    {
      if (name == "main" || name == "view") {
        const auto id = name == "main" ? script.mainWindow : script.viewWindow;
        return {id != 0 ? SDL_GetWindowFromID(id) : nullptr, false};
      }
      int count = 0;
      SDL_Window** const windows = SDL_GetWindows(&count);
      WindowChoice exact;
      WindowChoice prefix;
      std::string title{name};
      std::replace(title.begin(), title.end(), '_', ' ');
      for (int index = 0; windows != nullptr && index < count; ++index) {
        SDL_Window* const window = windows[index];
        const char* const windowTitle = SDL_GetWindowTitle(window);
        if (windowTitle != nullptr) {
          const std::string_view candidate{windowTitle};
          if (candidate == title) {
            exact.Add(window);
          } else if (candidate.starts_with(title)) {
            prefix.Add(window);
          }
        }
      }
      SDL_free(windows);
      return exact.window != nullptr ? exact : prefix;
    }

    [[nodiscard]] SDL_Window* ValidateTarget(
      InputState& script,
      const WindowChoice choice,
      const bool mustBeVisible = true
    )
    {
      if (choice.ambiguous) {
        script.stepFailure = "ambiguous target window";
        return nullptr;
      }
      if (mustBeVisible && choice.window != nullptr && (SDL_GetWindowFlags(choice.window) & SDL_WINDOW_HIDDEN) != 0) {
        script.stepFailure = "target window is hidden";
        return nullptr;
      }
      return choice.window;
    }
  } // namespace

  [[nodiscard]] SDL_Window* RequireWindow(
    InputState& script,
    const std::string_view name,
    const bool mustBeVisible
  )
  {
    const auto choice = name.empty() ? WindowChoice{} : FindWindow(script, name);
    SDL_Window* const window = ValidateTarget(script, choice, mustBeVisible);
    if (window == nullptr && script.stepFailure == nullptr) {
      script.missingWindow.emplace(name);
    }
    return window;
  }

  /**
   * The key window: the one of ours with the keyboard, else the main window, as the desktop would
   * give it the keyboard first.
   */
  [[nodiscard]] SDL_Window* KeyWindow(
    InputState& script
  )
  {
    SDL_Window* const focus = SDL_GetKeyboardFocus();
    const auto choice = focus != nullptr ? WindowChoice{focus, false} : FindWindow(script, "main");
    SDL_Window* const window = ValidateTarget(script, choice);
    if (window == nullptr && script.stepFailure == nullptr) {
      script.stepFailure = "no keyboard focus or main window";
    }
    return window;
  }

  /**
   * A `@<win>` word after the verb names the window a key or text step goes to; else KeyWindow().
   */
  [[nodiscard]] SDL_Window* TargetWindow(
    InputState& script,
    const Arguments words
  )
  {
    if (words.size() > 1 && !words[1].empty() && words[1][0] == '@') {
      return RequireWindow(script, words[1].substr(1));
    }
    return KeyWindow(script);
  }
} // namespace platform::window::test::steps

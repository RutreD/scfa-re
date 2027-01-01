// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// https://github.com/Draiget/scfa-re/blob/master/docs/development/SCRIPTED_INPUT.md#decisions
#include "SDL_internal.h"
extern "C" {
#include "events/SDL_mouse_c.h"
}

#include "MouseSource.h"

namespace platform::window::test::steps
{
  SDL_MouseID ScriptMouseId()
  {
    // Keep one source across gestures. SDL retains each source until the mouse subsystem shuts down.
    // The default source belongs to native drivers. Other drivers can use OS handles as their IDs.
    static SDL_MouseID script = SDL_GLOBAL_MOUSE_ID;
    if (script == SDL_GLOBAL_MOUSE_ID) {
      int count = 0;
      SDL_MouseID* const mice = SDL_GetMice(&count);
      if (!mice) {
        return SDL_GLOBAL_MOUSE_ID;
      }
      SDL_MouseID id;
      bool available;
      do {
        id = SDL_GetNextObjectID();
        available = id != SDL_DEFAULT_MOUSE_ID && id != SDL_TOUCH_MOUSEID && id != SDL_PEN_MOUSEID;
        for (int index = 0; available && index < count; ++index) {
          available = mice[index] != id;
        }
      } while (!available);
      SDL_free(mice);
      script = id;
    }
    return script;
  }

  SDL_MouseButtonFlags ScriptMouseButtons()
  {
    // SDL_GetMouseState merges every device. GetMouseInputSource in SDL_mouse.c will take an up
    // from any of them if the named source no longer owns this button.
    const auto id = ScriptMouseId();
    const SDL_Mouse* const mouse = SDL_GetMouse();
    for (int index = 0; index < mouse->num_sources; ++index) {
      if (mouse->sources[index].mouseID == id) {
        return mouse->sources[index].buttonstate;
      }
    }
    return 0;
  }
} // namespace platform::window::test::steps

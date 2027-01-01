// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "platform/sdl/scripted-input/Clipboard.h"

#include "platform/PrivateClipboard.h"
#include "scfa/core/utils/Logging.h"

#include <SDL3/SDL.h>

#include <memory>
#include <optional>
#include <utility>

namespace platform::window
{
  namespace
  {
    std::optional<std::string> privateText;

    /**
     * SDL can return an allocated empty string on refusal. Its list of formats can
     * disprove emptiness but cannot certify that all native formats could be restored.
     */
    [[nodiscard]] bool AmbiguousEmptyRead()
    {
      if (*SDL_GetError() != '\0' || SDL_HasClipboardText()) {
        return true;
      }
      std::size_t count = 0;
      const std::unique_ptr<char*, decltype(&SDL_free)> formats{SDL_GetClipboardMimeTypes(&count), SDL_free};
      return !formats || count != 0 || *SDL_GetError() != '\0';
    }
  } // namespace

  const char* PrivateClipboardText() noexcept
  {
    return privateText ? privateText->c_str() : nullptr;
  }

  bool TryWritePrivateClipboard(
    const char* const utf8Text
  )
  {
    if (!privateText || !utf8Text) {
      return false;
    }
    *privateText = utf8Text;
    return true;
  }

  namespace test::steps
  {
    const char* ReadClipboard(
      std::string& text
    )
    {
      if (SDL_WasInit(SDL_INIT_VIDEO) == 0) {
        return "clipboard requires initialized video";
      }
      if (privateText) {
        text = *privateText;
        return nullptr;
      }
      SDL_ClearError();
      const std::unique_ptr<char, decltype(&SDL_free)> desktop{SDL_GetClipboardText(), SDL_free};
      if (!desktop || (*desktop == '\0' && AmbiguousEmptyRead())) {
        return "could not read clipboard text";
      }
      text = desktop.get();
      return nullptr;
    }

    const char* SetPrivateClipboard(
      std::string text
    )
    {
      if (!SDL_WasInit(SDL_INIT_VIDEO)) {
        return "clipboard requires initialized video";
      }
      const bool opening = !privateText;
      privateText.emplace(std::move(text));
      if (opening) {
        scfa::Logf("TESTINPUT: in-game copy and paste are private until application exit");
      }
      return nullptr;
    }

    void ClosePrivateClipboard() noexcept
    {
      privateText.reset();
    }
  } // namespace test::steps
} // namespace platform::window

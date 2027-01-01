// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include <Windows.h>

namespace platform::window
{
  /**
   * Added in our engine implementation: which keys are down for this thread, as GetKeyState tells it, from one read of
   * the whole keyboard for as long as the thread takes no messages. Each GetKeyState can wait for the window system.
   */
  class KeyboardRead
  {
  public:
    /**
     * @param taken The count of the times messages were taken (platform::window::EventsTakenCount); a new one reads
     * anew.
     * @return False when Windows didn't tell; ask GetKeyState then.
     */
    [[nodiscard]] bool Refresh(
      const std::uint64_t taken
    ) noexcept
    {
      if (taken != mTaken) {
        mTaken = taken;
        // Without a question for one key first, a key let go of in another program's window is still down in the read.
        (void)::GetKeyState(VK_SHIFT);
        mRead = ::GetKeyboardState(mKeys.data()) != FALSE;
      }
      return mRead;
    }

    [[nodiscard]] bool IsDown(
      const int virtualKey
    ) const noexcept
    {
      return virtualKey >= 0 && virtualKey < 256 && (mKeys[static_cast<std::size_t>(virtualKey)] & 0x80u) != 0u;
    }

  private:
    std::uint64_t mTaken = ~std::uint64_t{0};
    bool mRead = false;
    std::array<std::uint8_t, 256> mKeys{};
  };
} // namespace platform::window

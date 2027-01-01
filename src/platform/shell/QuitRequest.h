// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Engine addition: https://github.com/Draiget/scfa-re/issues/881
#pragma once

#include <cstdint>
#include <optional>

namespace platform::shell
{
  /**
   * Who wants the program to end.
   */
  enum class QuitBy : std::uint8_t
  {
    Window,  ///< the player closes the window: its button, Alt+F4, Cmd+W, the taskbar, a window manager
    Program, ///< the player quits the program: Cmd+Q, Quit in the menu or the Dock of macOS
    System,  ///< a signal, a logout, a shutdown, a display server that went away
  };

  enum class QuitAnswer : std::uint8_t
  {
    End, ///< the program ends now
    Ask, ///< the player is asked first
  };

  /**
   * What the game answers, the same on every system.
   *
   * One key or click by accident must not end a match for good. The system is never asked back: a logout would wait for
   * an answer that nobody gives, and a signal comes from a program.
   *
   * @param by        who wants the program to end
   * @param inMatch   a match or a replay runs or loads
   * @param minimized the window is minimized, so a question in it would not be seen
   */
  [[nodiscard]] constexpr QuitAnswer AnswerQuit(
    const QuitBy by,
    const bool inMatch,
    const bool minimized
  ) noexcept
  {
    if (by == QuitBy::System) {
      return QuitAnswer::End;
    }
    if (inMatch) {
      return QuitAnswer::Ask;
    }
    return by == QuitBy::Window && !minimized ? QuitAnswer::Ask : QuitAnswer::End;
  }

  /**
   * Who sent macOS's request to quit, by the reason in its Apple event.
   *
   * A logout, a restart and a shutdown name one (`kAEQuitReason` in Apple's AERegistry.h; see also
   * https://developer.apple.com/forums/thread/94126). Cmd+Q has no Apple event, and the Dock's Quit has no reason.
   *
   * @param reason the reason, or nothing when there is no event or no reason in it
   */
  [[nodiscard]] constexpr QuitBy QuitByReason(
    const std::optional<std::uint32_t> reason
  ) noexcept
  {
    constexpr std::uint32_t kQuitAll = 0x71756961; // 'quia', kAEQuitAll: the player quits all programs
    return !reason.has_value() || *reason == kQuitAll ? QuitBy::Program : QuitBy::System;
  }
} // namespace platform::shell

// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// https://github.com/Draiget/scfa-re/blob/master/docs/development/SCRIPTED_INPUT.md#how-it-works
#pragma once

#include "platform/Window.h"

#include <cstdint>
#include <iosfwd>
#include <optional>
#include <string>

struct SDL_MouseButtonEvent;

// Added in our engine implementation: scripted input for test runs (`/testinput <file>`). The
// script's keys, text, mouse actions and window requests are pushed into SDL's event queue, so they
// take the path the window system's own input takes (translation, the developer windows' Dear ImGui,
// the shell's focus rules) without the desktop's keyboard, mouse or foreground window. The step list
// is in TestInput.cpp.

namespace platform::window::test
{
  /**
   * A console step reports dispatch and explicit errors. A void command cannot certify its effect.
   */
  using CommandRunner = bool (*)(const char* utf8Command);

  /**
   * A tool can prepare storage before SDL changes state, identify the admitted press on
   * dispatch and cancel a delivered press if SDL rejects every attempt at releasing it.
   */
  enum class ToolPress
  {
    Prepare,
    Queued,
    Cancel
  };
  using ToolPressHook = void (*)(ToolPress change, const SDL_MouseButtonEvent& press);
  void SetToolPressHook(ToolPressHook hook);

  /**
   * The window owner supplies the actual targets. A viewport without its own window shares the primary one.
   */
  struct ScriptWindows
  {
    Handle main = nullptr;
    Handle view = nullptr;
  };

  /**
   * @pre The window owner alone configures SDL's filter in a scripted session. A prior filter
   *      stays delegated until replacement or SDL shutdown to avoid reprocessing pending events.
   * @return False if another script is running, the file cannot be read or it has no actions.
   */
  [[nodiscard]] bool Start(const char* utf8Path, CommandRunner runCommand, ScriptWindows windows);

  /**
   * @brief Read a complete script on the main thread. Neither the stream nor the window pointers are retained.
   */
  [[nodiscard]] bool
  Start(std::istream& source, const char* sourceName, CommandRunner runCommand, ScriptWindows windows);
  [[nodiscard]] bool IsActive();

  /**
   * Fail any unfinished run and close the private clipboard before the application destroys its windows.
   * Only clip or clipsave starts that clipboard. It also covers manual in-game copies until shutdown
   * because a tool window can process scripted actions after the last step.
   */
  void Stop();

  /**
   * Run due steps after the event pump, once per frame on the main thread.
   */
  void Tick();
  /**
   * Monotonic milliseconds, callable on any logging thread while its marker is pending.
   */
  using ScriptClock = std::uint64_t (*)() noexcept;
  /**
   * @param readTime A non-null test clock shared by deadline creation and marker observation.
   */
  void Tick(ScriptClock readTime);

  /**
   * Dispatch scripted debugger input without counting a paused loop iteration as a game frame.
   */
  void TickWhilePaused();

  /**
   * While a running script has moved the mouse: the script's cursor in desktop pixels, for the
   * places that ask the desktop for the cursor. False otherwise. Main thread.
   */
  [[nodiscard]] bool GetScriptMouseScreenPosition(int& x, int& y);

  /**
   * True while a `hold` step holds the modifier a Windows virtual-key code names (shift, control,
   * menu/alt, either side). Main thread.
   */
  [[nodiscard]] bool IsModifierHeld(int virtualKey);

  /**
   * A line the engine logged, for `waitlog` steps. Any thread.
   */
  void NoteLogLine(const char* utf8Line);

  /**
   * The prepared test answer, consumed once. An empty answer cancels the dialog.
   */
  [[nodiscard]] std::optional<std::string> TakeFolderPickAnswer();
} // namespace platform::window::test

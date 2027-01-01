// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>

#include "platform/PlatformDefines.h"

// Added in our engine implementation (issue #407): what src/platform/sdl/WindowSdl.cpp asks of the
// system it runs on. src/platform/windows/WindowSdlWindows.cpp and
// src/platform/posix/WindowSdlPosix.cpp implement it; the shared file holds nothing that only one
// system needs.

namespace scfa::view
{
  struct DisplayRecord;
}

union SDL_Event;
struct SDL_KeyboardEvent;
struct SDL_Rect;
struct SDL_Window;

namespace platform::window
{
  struct Event;
}

namespace platform::window::sdl
{
  /**
   * Before SDL_Init, for the hints that SDL wants by then.
   */
  void BeforeInit();
  /**
   * After SDL_Init, and before SDL_Quit.
   */
  void OnInit();
  void OnShutdown();
  /**
   * @brief The time between two pictures of a display as the display itself has it, where SDL knows only its mode's.
   * @param bounds The display's place on the desktop, from SDL_GetDisplayBounds.
   * @return Seconds, 0 where the system says no more than SDL does.
   */
  [[nodiscard]] double ShortestRefreshInterval(const SDL_Rect& bounds);
  /**
   * @brief Adds what the system knows of a display and SDL does not: its connection, its size in millimetres, and
   * whether the system runs on a television.
   * @param bounds The display's place on the desktop, from SDL_GetDisplayBounds.
   * @param display Its record, with the name from SDL.
   */
  void AddToDisplayRecord(const SDL_Rect& bounds, scfa::view::DisplayRecord& display);
  /**
   * Reports that the player asks the program to end, as EventType::QuitRequested.
   *
   * It goes through SDL's queue, behind what happened to the window before; if that is full, ahead of it. On the main
   * thread, after SDL_Init.
   */
  void QueueQuitRequest();
  /**
   * The SDL_PropertiesID a top-level window is about to be made from: what the system adds.
   */
  void OnCreateProperties(unsigned int properties);
  /**
   * A window was made (still hidden), or is about to be destroyed.
   */
  void OnWindowCreated(SDL_Window* window);
  void OnWindowDestroyed(SDL_Window* window);
  /**
   * The window moved or changed size; it was minimized or shown again.
   */
  void OnWindowRectChanged(SDL_Window* window);
  void OnWindowMinimized(SDL_Window* window, bool minimized);
  void OnFocusChanged(SDL_Window* window); // null: none of ours has the keyboard
  void OnDisplaysChanged();
  /**
   * A Windows virtual-key code (or VK_LBUTTON, VK_MBUTTON, VK_RBUTTON) went down or up.
   */
  void OnKey(int virtualKey, bool down);
  /**
   * A key going down with these SDL modifiers (SDL_Keymod) is the system's or the app's shortcut, not game input: on
   * macOS anything pressed with Command (Cmd+Q, Cmd+H, Cmd+M, Cmd+Tab, ...).
   */
  [[nodiscard]] bool IsSystemShortcut(int virtualKey, unsigned int sdlModifiers);
  /**
   * Whether the engine keeps the cursor's screen position itself. Windows answers GetCursorPos, so nothing is asked of
   * it for each motion there.
   */
  inline constexpr bool kKeepsCursorPosition = !SCFA_PLATFORM_WINDOWS;
  /**
   * The cursor moved to this screen position. Not called where kKeepsCursorPosition is false, but for a finger.
   */
  void OnCursorMoved(int screenX, int screenY);
  /**
   * A child window (platform::window::CreateChild), or null where the system has none. Its
   * geometry is the system's: SetChildBounds and GetChildBounds answer false for other windows.
   */
  [[nodiscard]] SDL_Window* CreateChild(SDL_Window* parent, int x, int y, int width, int height);
  [[nodiscard]] bool IsChild(SDL_Window* window);
  [[nodiscard]] bool SetChildBounds(SDL_Window* window, int x, int y, int width, int height);
  [[nodiscard]] bool GetChildBounds(SDL_Window* window, int* x, int* y, int* width, int* height);
  /**
   * Drawing into a top-level window leaves out its child windows' areas, or doesn't (Windows'
   * WS_CLIPCHILDREN, which SDL sets on every window it makes). Nothing elsewhere.
   */
  void SetClipChildren(SDL_Window* window, bool clip);
  /**
   * On Windows with SDL_BORDERLESS_WINDOWED_STYLE=0, ensures a frame switched back from borderless
   * fullscreen loses WS_POPUP and receives standard caption/border style bits. Nothing elsewhere.
   */
  void EnsureFrameStyle(SDL_Window* window, bool bordered, bool resizable);
  /**
   * After SDL_DestroyWindow: the native window of a child, which SDL leaves to its maker.
   */
  void DestroyChildNative(void* native);
  void SetKeyboardFocus(SDL_Window* window);
  /**
   * A dialog's frame: no minimize or maximize box, only the close button (ToolWindow::SetDialogFrame).
   * SDL rewrites the style only when the border, resizability or full screen changes.
   */
  void SetDialogFrame(SDL_Window* window);
  /**
   * platform::window::CoverDisplay: puts a window in borderless full screen over its display's area.
   */
  void CoverDisplay(SDL_Window* window, const SDL_Rect& area);
  /**
   * platform::window::NativeHandle and AddSystemMenuItem.
   */
  [[nodiscard]] void* NativeHandleOf(SDL_Window* window);
  void AddSystemMenuItem(SDL_Window* window, int command, const char* utf8Label);

  /**
   * Sees each SDL event (an SDL_Event*) before it is translated; true takes it from the engine.
   * The developer windows' Dear ImGui (src/platform/sdl/ToolWindow.cpp) sets it.
   */
  using ToolEventHook = bool (*)(SDL_Event& event);
  void SetToolEventHook(ToolEventHook hook);
  /**
   * For those windows: the key of an event as the engine gets it, its Windows virtual-key code (0 for a key without
   * one), and the modifiers held.
   */
  [[nodiscard]] int EngineKeyOf(const SDL_KeyboardEvent& key, std::uint32_t& modifiers);

  /**
   * From the system file: an event the system reported outside SDL's queue (a system-menu
   * command), returned by the next PollEvent.
   */
  void QueueEvent(const Event& event);
  /**
   * From the touch host (src/platform/sdl/TouchSdl.cpp): the fingers moved the pointer to x, y in `window`'s pixels,
   * as a mouse's motion; with the relative mouse mode on, as the engine's camera drag wants it.
   */
  void QueueFingerMove(SDL_Window* window, int x, int y, std::uint32_t buttonsDown, std::uint32_t modifiers);
  /**
   * For the touch host: whether the fingers are its own, SDL making no mouse of them (OnInit's hint).
   */
  [[nodiscard]] bool TouchHosted();
  /**
   * The save dialog opened next starts as this file name, where SDL's own dialog takes none (Android).
   */
  void NameNextSave(const char* utf8Name);
  /**
   * For the touch host: a short buzz where the device can (a phone's vibration); nothing elsewhere.
   */
  void Buzz();
  /**
   * Clears and detaches the platform IME editor when ending text input (Android's ScfaTextEdit).
   */
  void ClearTextInput();
  /**
   * Replaces the platform IME editor with a fresh session for the next text field (Android's ScfaTextEdit).
   */
  void PrepareTextInput(bool showNow, int inputType, int x, int y, int width, int height);
  /**
   * For the touch host: the screen's short side in millimetres; 0 where the system can't say.
   */
  [[nodiscard]] float ScreenMillimetres();
  /**
   * The modifier keys the player holds now, an SDL_Keymod; asked on Windows alone (WindowSdl.cpp's gCarriedModifiers),
   * 0 elsewhere.
   */
  [[nodiscard]] std::uint16_t HeldModifiers();
  /**
   * Counts up platform::window::WindowDisplaysVersion: a system says that other displays may show the windows now.
   */
  void NoteOtherDisplays();
  /**
   * The handler platform::window::SetCursorRequestHandler set, or null.
   */
  [[nodiscard]] bool CallCursorRequestHandler(SDL_Window* window);
  /**
   * A size the engine gives in pixels (as GetBounds reports it) in SDL's window units, which are points on a display
   * with more than one pixel per point (a Retina display's 2.0), for SDL_SetWindowSize.
   */
  [[nodiscard]] int PixelsToWindowUnits(SDL_Window* window, int pixels);
} // namespace platform::window::sdl

// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (issues #256, #407): the native windows and their input, on
// every platform. One implementation on SDL3 (src/platform/sdl/WindowSdl.cpp), with what one
// system alone needs in src/platform/windows/WindowSdlWindows.cpp and
// src/platform/posix/WindowSdlPosix.cpp. The application shell (src/platform/shell) turns these
// events into the engine's window events.
//
// All calls are made on the main thread, as the window system requires.

#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <string>
#include <vector>

#include "platform/PlatformDefines.h"

namespace platform::window
{
  /**
   * A native window: an SDL_Window*.
   */
  using Handle = void*;

  enum class EventType : std::uint8_t
  {
    None, // nothing for the engine (an event the window system keeps to itself)
    CloseRequested,
    Moved,   // x, y: the window's new screen position
    Resized, // width, height: the new client size in pixels
    Minimized,
    Restored, // shown again after Minimized, or un-maximized
    Maximized,
    FocusGained,
    FocusLost,
    Exposed, // the window needs drawing
    MouseEnter,
    MouseLeave,
    MouseMove,  // x, y: client coordinates in pixels
    MouseDown,  // button, clicks (2 for a double click), x, y
    MouseUp,    // button, x, y
    MouseWheel, // wheel (notches, positive away from the user), x, y
    KeyDown,    // virtualKey, repeat
    KeyUp,      // virtualKey
    Text,       // codepoint: one typed character
    DisplaysChanged,
    SystemCommand, // command: an item the engine added to the window's system menu (AddSystemMenuItem)
    Quit,          // the system asks the program to end (Windows' WM_QUIT, a terminal's Ctrl+C)
    QuitRequested, // the player asks the program to end: Cmd+Q, or Quit in the menu or the Dock of macOS
  };

  /**
   * Mouse buttons, as the engine's mouse events number them (the 2.4.2 window library's numbers).
   */
  enum MouseButton : int
  {
    kButtonLeft = 1,
    kButtonMiddle = 2,
    kButtonRight = 3,
  };

  enum Modifier : std::uint32_t
  {
    kModifierShift = 1u << 0,
    kModifierControl = 1u << 1,
    kModifierAlt = 1u << 2,
    kModifierMeta = 1u << 3,
  };

  enum ButtonsDown : std::uint32_t
  {
    kLeftDown = 1u << 0,
    kMiddleDown = 1u << 1,
    kRightDown = 1u << 2,
  };

  struct Event
  {
    EventType type = EventType::None;
    Handle window = nullptr;
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
    int button = 0;
    int clicks = 0;
    float wheel = 0.0f;
    /**
     * A Windows virtual-key code (VK_*, 'A'..'Z', '0'..'9'): the engine's key bindings and
     * GetKeyState speak them. The side mouse buttons arrive as VK_XBUTTON1 and VK_XBUTTON2 key
     * presses.
     */
    int virtualKey = 0;
    bool repeat = false;
    std::uint32_t codepoint = 0;
    std::uint32_t modifiers = 0;   // Modifier bits
    std::uint32_t buttonsDown = 0; // ButtonsDown bits, after this event
    int command = 0;               // SystemCommand's item
  };

  /**
   * Starts the window system; false (with the reason in the log) when there is none, as without a
   * display.
   */
  [[nodiscard]] bool Init();
  void Shutdown();
  [[nodiscard]] bool IsInitialized();

  /**
   * A top-level window, hidden until Show. x, y: the frame's (outer) screen position; -1: centred. width, height: the
   * client size. bordered: false for a window with no caption or border, as the full-screen frame is.
   */
  [[nodiscard]] Handle
  CreateTopLevel(const char* utf8Title, int x, int y, int width, int height, bool resizable, bool bordered);
  /**
   * Gives a top-level window a caption and border or takes them away, and lets it be resized or not. clipChildren:
   * drawing into the window leaves out its child windows' areas (Windows' WS_CLIPCHILDREN).
   */
  void SetFrameStyle(Handle window, bool bordered, bool resizable, bool clipChildren);
  /**
   * A window inside `parent`'s client area at x, y (relative to it), shown, with input of its own, as the window
   * library's child windows were on Windows (the game's viewport, the map editor's view of it).
   */
  [[nodiscard]] Handle CreateChild(Handle parent, int x, int y, int width, int height);
  void Destroy(Handle window);
  void Show(Handle window, bool show);
  void SetTitle(Handle window, const char* utf8Title);
  /**
   * -1 keeps a coordinate or a dimension. x, y: the screen position, or for a child window its
   * position in the parent's client area.
   */
  void SetBounds(Handle window, int x, int y, int width, int height);
  /**
   * @brief The smallest client area that the player can drag a window to. A size that the game sets is never enlarged
   * to it: while a window is smaller, its own size is the smallest.
   * @param width,height In window units, so that it holds on each display the window is dragged to.
   */
  void SetMinimumSize(Handle window, int width, int height);
  void Maximize(Handle window);
  void Minimize(Handle window);
  void Restore(Handle window);
  /**
   * @brief What became of a window that goes in or out of full screen.
   */
  enum class FullscreenChange : std::uint8_t
  {
    Done,    ///< it is as asked
    Pending, ///< the system still opens or closes the space: a size, place or mode set now is lost
    Refused, ///< the system did not take it
  };

  /**
   * @brief Puts a window in or out of full screen at the display's own mode.
   *
   * On macOS that opens or closes a space with an animation, which this waits for as long as SDL does. IsFullscreen
   * does not tell a space that still closes from one that stays. After Pending a resize event follows once it is done.
   */
  FullscreenChange SetFullscreen(Handle window, bool fullscreen);

  /**
   * @brief Whether no full-screen space of the window is opening or closing, whoever asked for it.
   *
   * Waits for one as SetFullscreen does. Always true where full screen is no space (ChangesDisplayMode).
   */
  [[nodiscard]] bool FullscreenSettled(Handle window);
  /**
   * @brief Whether the window system shows the window full screen now.
   *
   * Not the mode the game asked for: a macOS player opens and closes a full-screen space with the green button too.
   */
  [[nodiscard]] bool IsFullscreen(Handle window);
  /**
   * @brief Whether full screen may switch the display to another mode (SetFullscreenMode).
   *
   * Never on macOS: the mode belongs to the player and to every other program, and a window with a mode of its own gets
   * no full-screen space, so the desktop can't be reached beside it. Apple's guidelines say
   * [not to change it in a game](https://developer.apple.com/design/human-interface-guidelines/going-full-screen). A
   * resolution the player chose is there the size of the 3D picture (`moho::REN_SetPictureSize`); see
   * [issue 876](https://github.com/Draiget/scfa-re/issues/876).
   */
  [[nodiscard]] constexpr bool ChangesDisplayMode() noexcept
  {
#if SCFA_PLATFORM_MACOS // a mode of one window is a mode of the whole display there, and closes the way to the desktop
    return false;
#else
    return true;
#endif
  }

  /**
   * The window manager can toggle fullscreen independently of the game's display option, even without a resize.
   */
  inline constexpr bool kWindowManagerSizesFrame = SCFA_PLATFORM_LINUX && !SCFA_PLATFORM_ANDROID;
  inline constexpr bool kFollowsSystemFullscreen = SCFA_PLATFORM_MACOS || kWindowManagerSizesFrame;

  /**
   * Wayland: the compositor places and tiles windows, and a size asked for afterwards replaces the tile's.
   */
  [[nodiscard]] bool CompositorPlacesWindows();

  /**
   * Full screen at a resolution other than the display's own, the display switches to it and the window covers it. The
   * desktop mode comes back when the window leaves it (SetFullscreen false, or this call with the desktop's size).
   * Changes nothing and returns false where ChangesDisplayMode is false.
   */
  bool SetFullscreenMode(Handle window, int width, int height, int refreshHz);

  /**
   * The pictures a second of the mode that SetFullscreenMode gave the window's display, which the display's own rate
   * does not name. 0 for a window and for a full screen in the desktop's mode.
   */
  [[nodiscard]] double FullscreenModeRate(Handle window);
  void Raise(Handle window);
  /**
   * Brings the window up for something that can't wait: shown again when minimized, in front where the system lets it,
   * and its taskbar entry flashes until the player looks.
   */
  void AskForAttention(Handle window);
  /**
   * Screen position (of the client area) and client size in pixels.
   */
  void GetBounds(Handle window, int* x, int* y, int* width, int* height);
  /**
   * The keyboard goes to this window (the window library's SetFocus); nothing where the window system decides.
   */
  void SetKeyboardFocus(Handle window);

  /**
   * A top-level window's frame (outer) position on the screen, borders and caption included.
   */
  void GetFramePosition(Handle window, int* x, int* y);
  void SetFramePosition(Handle window, int x, int y);
  /**
   * True while one of the program's windows has the keyboard.
   */
  [[nodiscard]] bool HasKeyboardFocus();

  /**
   * What the renderers and the system's own window calls take: the HWND on Windows, the window
   * itself elsewhere (Vulkan makes its surface from the SDL_Window there). Null for null.
   */
  [[nodiscard]] void* NativeHandle(Handle window);
  /**
   * The window whose NativeHandle is `native`, or null.
   */
  [[nodiscard]] Handle FromNativeHandle(void* native);

  /**
   * Adds an item to the window's system menu (Windows' caption menu); choosing it sends a
   * SystemCommand event with `command`. Nothing where the desktop has no such menu.
   */
  void AddSystemMenuItem(Handle window, int command, const char* utf8Label);

  /**
   * Current cursor in client pixels. False outside the client area or without mouse/keyboard focus.
   * Uses window-local input, including on Wayland where desktop cursor positions are unavailable.
   */
  [[nodiscard]] bool GetMousePosition(Handle window, int& x, int& y);

  /**
   * Continuous camera-drag input on the focused window; no desktop cursor warping. When the window system refuses to
   * let the mouse go, PollEvent asks it again: the drag is over all the same.
   */
  [[nodiscard]] bool SetRelativeMouseMode(bool enabled);
  /**
   * Consume motion in client pixels, retaining fractional pixels for the next sample.
   */
  [[nodiscard]] bool GetRelativeMouseDelta(int& x, int& y);

  /**
   * Events, without waiting: HasEvents reads what the window system has queued.
   */
  [[nodiscard]] bool HasEvents();
  /**
   * Added in our engine implementation: moves each time this process takes events from the window system (a poll, or
   * on Windows a message reaching one of our windows), after which the keyboard state GetKeyState reads can differ.
   */
  [[nodiscard]] std::uint64_t EventsTakenCount() noexcept;
  /**
   * Moves that count: for code that lets the system take messages in a loop of its own (a message box).
   */
  void NoteEventsTaken() noexcept;
  [[nodiscard]] bool PollEvent(Event& event);
  /**
   * @brief Added in our engine implementation (issue #1413): whether a mouse move in `window` is the next event.
   *
   * Reads what the window system has queued, as HasEvents does, and takes nothing.
   */
  [[nodiscard]] bool NextEventMoves(Handle window);
  /**
   * @brief Added in our engine implementation (issue #1413): whether events are taken from the window system and wait
   * here. Asks the system for nothing.
   */
  [[nodiscard]] bool HoldsEvents();

  /**
   * Sees every event before PollEvent returns it, and may change it; true keeps it from the engine. One filter.
   */
  using EventFilter = bool (*)(Event& event);
  void SetEventFilter(EventFilter filter);

  /**
   * Asked when the system wants the cursor set over a window's client area (Windows'
   * WM_SETCURSOR): true when the engine has set it, false to leave it to the window system.
   */
  using CursorRequestHandler = bool (*)(Handle window);
  void SetCursorRequestHandler(CursorRequestHandler handler);

  /**
   * Held while a file dialog is open for the game (PickFolder, PickFile, a tool window's). Linux shows it from another
   * program, so the keyboard leaves the game's windows for it as it does for somebody else's. From any thread.
   */
  class OwnDialog
  {
  public:
    OwnDialog() noexcept;
    ~OwnDialog();
    OwnDialog(const OwnDialog&) = delete;
    OwnDialog& operator=(const OwnDialog&) = delete;

    [[nodiscard]] static bool IsOpen() noexcept;
  };

  /**
   * The system's folder picker (SDL_ShowOpenFolderDialog), titled `utf8Title`, starting in `utf8Path`. Any thread may
   * ask.
   */
  bool PickFolder(const char* utf8Title, std::string& utf8Path);

  /**
   * The system's dialog for one file, without waiting for it (SDL_ShowSaveFileDialog, SDL_ShowOpenFileDialog): the
   * files with `extension`, called `utf8FilterName`; a save starts as `utf8Name` in the player's documents. From the
   * main thread. `answered` hears the file, empty where the player cancelled, or why there was no dialog, on a thread
   * of the window system's. False when no window system runs, and then nothing is answered.
   *
   * The file is for ReadPickedFile and WritePickedFile: on Android it is a document's link, no path.
   */
  enum class FileDialog
  {
    kOpen,
    kSave,
  };
  using FileAnswered = std::function<void(const std::expected<std::string, std::string>& file)>;
  bool PickFile(
    FileDialog dialog,
    const char* utf8Name,
    const char* utf8FilterName,
    const char* extension,
    FileAnswered answered
  );
  /**
   * The whole file, an error when it has more than `most` bytes.
   */
  [[nodiscard]] std::expected<std::string, std::string> ReadPickedFile(const std::string& file, std::size_t most);
  [[nodiscard]] std::expected<void, std::string> WritePickedFile(const std::string& file, const std::string& text);

  /**
   * The clipboard's text in UTF-8 (issue #409). Set is false when the window system refused it or
   * isn't running; Get is empty when the clipboard holds no text.
   */
  bool SetClipboardText(const char* utf8Text);
  [[nodiscard]] std::string GetClipboardText();

  /**
   * A message box over `window` (null: no owner) (issue #411): an OK button, or Yes and No when `yesNo`, true when Yes
   * was chosen. Usable before the window system starts.
   */
  bool ShowMessageBox(Handle window, const char* utf8Caption, const char* utf8Text, bool yesNo);

  /**
   * The size in pixels of the smallest rectangle around all displays. False when no display is known.
   */
  bool GetDesktopSize(int* width, int* height);

  /**
   * The bounds, in screen pixels, of the first display that is not the primary one: where the game's second
   * head goes (its full-screen swap chain takes the display its window is on). False with one display.
   */
  bool GetSecondaryDisplayBounds(int* x, int* y, int* width, int* height);

  /**
   * @brief The usable size of a display, without the task bar or Dock: where a new window has room.
   * @param number The display, as ListDisplays numbers them; the primary one for 0 or an unknown number.
   * @param width,height The size in window units.
   * @param pixelsPerUnit The pixels in one of them, as PixelsPerUnitAt says.
   * @return False when it isn't known (the window system not started yet); the values are then left alone.
   */
  bool GetUsableSize(int number, int* width, int* height, float* pixelsPerUnit);

  /**
   * Issue #566: the displays, numbered from 1 in the window system's order (the order the Display option lists
   * them in). x, y, width, height: the bounds in screen coordinates (window positions); pixelWidth and pixelHeight:
   * the desktop mode. Empty before Init.
   */
  struct DisplayInfo
  {
    std::string name;
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
    int pixelWidth = 0;
    int pixelHeight = 0;
    /**
     * The pictures a second that the display really shows (platform/RefreshRate.h), 164.99 for example; the most of
     * them where the rate varies. The rate of a mode is another thing: DisplayMode::refreshHz.
     */
    double refreshHz = 0.0;
    bool primary = false;
  };
  [[nodiscard]] std::vector<DisplayInfo> ListDisplays();
  /**
   * Counts the changes of the displays while the program runs: one added, removed, moved or turned, or its own mode
   * changed. A mode the game sets for its window does not count.
   */
  [[nodiscard]] unsigned DisplaysVersion();
  /**
   * Counts the moves of any window of the program from one display to another, and the times when Windows put other
   * displays behind the same picture, as with "Duplicate".
   */
  [[nodiscard]] unsigned WindowDisplaysVersion();
  /**
   * `number` when that display exists, else the primary display's number; 0 when no display is known.
   */
  [[nodiscard]] int ResolveDisplay(int number);
  /**
   * The display that holds the point (screen coordinates), or the nearest one; 0 when none is known.
   */
  [[nodiscard]] int DisplayAtPoint(int x, int y);
  /**
   * @brief The pixels in one unit of screen coordinates on the display at a point, or nearest to it.
   * @param x,y The point, in screen coordinates.
   * @return 2 on a Retina display, where macOS places windows in points; 1 on Windows and X11, and when not known.
   */
  [[nodiscard]] float PixelsPerUnitAt(int x, int y);
  /**
   * The display most of the window is on; 0 when not known.
   */
  [[nodiscard]] int DisplayOfWindow(Handle window);

  /**
   * One full-screen mode, in the units SetFullscreenMode takes.
   */
  struct DisplayMode
  {
    int width = 0;
    int height = 0;
    int refreshHz = 0;
    float pixelsPerUnit = 1.0f; ///< above 1 for a mode in which macOS measures windows in points
  };
  /**
   * The full-screen modes of display `number` (0: the primary display), largest first. Empty when not known.
   */
  [[nodiscard]] std::vector<DisplayMode> ListDisplayModes(int number);
  /**
   * Puts a top-level window on display `number`, centred on it. Nothing for an unknown display, and nothing
   * where the window system places windows itself (Wayland), except that full screen then follows the display.
   */
  void MoveToDisplay(Handle window, int number);
  /**
   * Borderless full screen: the window covers the display it is on, at the display's own mode (no mode change;
   * a mode SetFullscreenMode set is left). On macOS its space may still open: Pending, as with SetFullscreen.
   */
  FullscreenChange SetDesktopFullscreen(Handle window);
  /**
   * Added in our engine implementation (issue #879): puts a window in that full screen over its display again, which
   * has another size or place since another program changed a display's mode. Windows leaves that to the program, other
   * systems do it themselves. The window stays behind the ones it is behind. False, with nothing done, for a window
   * that is not in it, has the display in a mode of its own (SetFullscreenMode) or is minimized, and without a display.
   */
  bool CoverDisplay(Handle window);

  /**
   * How much larger than 96 DPI the system draws text and controls on the display the window is on (Windows' "Scale"
   * setting: 1.5 at 150 %, a Retina display's 2.0), as SDL_GetWindowDisplayScale gives it.
   */
  [[nodiscard]] float DisplayScale(Handle window);

  /**
   * A borderless window centred on the primary display showing the PNG file scaled to
   * width x height, above other windows, until HideSplash. False when the file can't be read.
   */
  bool ShowSplash(const char* utf8PngPath, int width, int height);
  void HideSplash();

  /**
   * Typed text is reported for this window from now on (on by default for every window), with the input method's
   * candidate window placed near the client rectangle given, in pixels.
   */
  void SetTextInputArea(Handle window, int x, int y, int width, int height);
  /**
   * Whether one of the window's edit boxes has the keyboard, and whether the player just picked it (a click on it).
   * Where the player types on a keyboard on the screen (a phone's), typed text is reported only while one has.
   */
  void SetTyping(Handle window, bool typing, bool picked);
  /**
   * Replaces the on-screen keyboard's hidden input session when the focused edit box's text is reset programmatically.
   */
  void ResetTyping(Handle window);
} // namespace platform::window

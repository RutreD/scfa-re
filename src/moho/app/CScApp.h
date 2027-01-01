// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "scfa/core/time/Timer.h"
#include "scfa/gal/DeviceContext.hpp"
#include "moho/app/IWinApp.h"
#include "moho/app/AppRuntimeTypes.h"
#include "moho/app/DefaultSize.h"
#include "scfa/view/ResolveScreen.h"

class ShellPoint;

namespace moho
{
  class CD3DDevice;
  /**
   * Added in our engine implementation: clamps `inOutPosition` so that a window of dimensions `width`x`height` does not
   * end up entirely off-screen or invisible on the nearest monitor.
   */
  void ClampPositionToMonitor(ShellPoint* inOutPosition, std::uint32_t width, std::uint32_t height);

  /**
   * @brief The client size, in pixels, of the game's window while the player has none saved (`Windows.Main.width` and
   * `.height`): `wnd_DefaultCreateWidth` x `wnd_DefaultCreateHeight` where that fits on its display.
   * @param display The display the window is or will be on, from 1; 0 for the primary one.
   * @see DefaultWindowSize
   */
  [[nodiscard]] ScreenExtent APP_FirstWindowSize(int display);

  /**
   * @brief A saved client size of the game's window, in pixels, as it opens on a display.
   *
   * Where full screen is a space of the system's, the game once saved the space's size as the window's
   * ([issue 876](https://github.com/Draiget/scfa-re/issues/876)), so there a size over the display's is cut to it.
   * Elsewhere a size no player can have made (IsWindowSizeOnDesktop) becomes that of a first start, and one without an
   * area does everywhere.
   * @param display As APP_FirstWindowSize takes it.
   * @see CutToDisplay
   */
  [[nodiscard]] ScreenExtent APP_SavedWindowSize(int display, ScreenExtent saved);

  /**
   * Added in our engine implementation (issue #566): the display, numbered from 1 as platform::window::ListDisplays
   * lists them.
   */
  [[nodiscard]] int APP_ChosenDisplay();
  void APP_SetChosenDisplay(int number);

  /**
   * @brief Whether full screen at a resolution leaves the display in its own mode, and the device fits the picture
   * into the window that covers it ([issue 879](https://github.com/Draiget/scfa-re/issues/879)).
   *
   * With one head, on a renderer that can (scfa::gal::FitPass), unless `wnd_SwitchDisplayMode` is on. Else the display
   * switches to the resolution. Never on macOS, where it is the size of the 3D picture alone, and on Android.
   */
  [[nodiscard]] bool APP_FitsResolution();

  /**
   * @brief What the plan of the screen is made from (scfa/view/ResolveScreen.h), but for the 3D resolution: the
   * resolution that full screen has now, and who can bring it to the display.
   */
  void APP_AddResolution(scfa::view::ScreenChoices& choices, scfa::view::ScreenAbilities& can);

  /**
   * @brief The main window goes full screen at a resolution, or in Borderless window without one: the only place that
   * decides whether the display switches to it (APP_FitsResolution) or the picture has it, from the next
   * APP_FitFullscreenHeadToFrame on and also when the display changes. For one head.
   * @param refreshHz The rate to switch the display to, 0 for the desktop's.
   * @return True when the display is in a mode of the game's own now. Else the window still has to cover the display as
   * it is (platform::window::SetDesktopFullscreen).
   */
  [[nodiscard]] bool APP_TakeResolution(ScreenExtent resolution, int refreshHz);

  /**
   * @brief On Windows, minimize a fitted fullscreen game on the only display when another program takes the
   * keyboard. Elsewhere SDL and the window manager handle focus loss.
   */
  void APP_GiveWayToOtherPrograms();

  /**
   * Added in our engine implementation (issue #566): after the main frame went borderless full screen, or its display
   * changed, gives the viewport the frame's client size (the display's), and the device's head 0 too, or the resolution
   * that is fitted into it (APP_TakeResolution).
   * @return False when the device did not take the size: the caller may try again.
   */
  bool APP_FitFullscreenHeadToFrame();

  /**
   * @brief Binds the device to a context: the one way for a change of the window, its mode or its size.
   * @return False when the device could not make its targets again. It draws nothing until a later call succeeds
   * (APP_DeviceUnbound), even when it has the context's size already.
   */
  bool APP_BindDevice(CD3DDevice& device, scfa::gal::DeviceContext& context);

  /**
   * @brief Whether a mode of the game waits for the system to open or close a full-screen space (SC_PrimaryAdapter).
   */
  [[nodiscard]] bool APP_ModeWaits();

  /**
   * @brief Asks for the waiting mode again. It waits anew when the space is not settled yet.
   */
  void APP_TakeUpWaitingMode();

  /**
   * @brief Leaves a mode waiting and wakes the main loop to look after it again, or gives it up.
   * @param tries How many looks one request gets.
   * @param milliseconds The time to the next one.
   */
  void APP_LeaveModeWaiting(int tries, float milliseconds);

  /**
   * @brief Moves the game to the display that was chosen while a mode waited (SC_Display), once none waits.
   */
  void APP_MoveDisplayIfDue();

  /**
   * @brief Makes the options' lists of displays and resolutions anew when a display came, went or has another size or
   * rate since the last call, so the mode in use is always there to choose. Costs a few comparisons when nothing
   * changed.
   */
  void APP_FollowDisplays();

  /**
   * @brief The pictures a second that the display the window is on shows; 0 when not known.
   *
   * Costs a few comparisons when nothing changed, so each frame may ask.
   */
  [[nodiscard]] double APP_DisplayRate();

  /**
   * @brief The game starts in full screen and its space is not open yet: the start's mode waits for it.
   * @param refused The system refused the space, so there is one more try.
   */
  void APP_WaitForFullscreenStart(bool refused);

  /**
   * @brief Whether the device has nothing to draw into, as its last rebind failed (CD3DDevice::RebindFailed).
   */
  [[nodiscard]] bool APP_DeviceUnbound();

  /**
   * Added in our engine implementation (issue #566): Alt+Enter, between a window and full screen
   * (`ScfaToggleFullscreen` in Lua). What it turns round is the mode that waits, else what the player sees.
   */
  void APP_ToggleFullscreen();

  /**
   * @brief Asks for full screen or a window through the options, as the player's choice.
   * @param fullscreen What is asked for.
   */
  void APP_AskForFullscreen(bool fullscreen);

  /**
   * Added in our engine implementation (the map editor, src/editor): when not empty, the renderers
   * `CScApp::CreateDevice` tries, in this order, in place of the `graphics_api` option and the
   * command-line switches, with no Direct3D 9 or 10 fallback after them. Empty in the game, which
   * keeps its own order.
   */
  extern std::vector<scfa::gal::DeviceApi> gAppRenderers;

  /**
   * Added in our engine implementation (the map editor): when set, `CScApp::CreateDevice` makes one
   * maximized, movable, resizable window whatever the display options say (`primary_adapter` full
   * screen, a second adapter, `/windowed`, `/fullscreen`). False in the game.
   */
  extern bool gAppWindowed;

  /**
   * Added in our engine implementation (the map editor's particle preview): when set, a frame without a session gives
   * the renderer a clock of its own, 10 ticks a second from the first such frame, never going back, so particles the
   * editor hands to the world particle renderer age and expire (without a session the game's clock is tick 0 every
   * frame). False in the game.
   */
  extern bool gAppIdleClock;

  /**
   * Added in our engine implementation (the map editor): called by `CScApp::CreateAppFrame` just before the device is
   * created, with the context and the top-level frame's window.
   */
  extern void (*gAppBeforeDeviceCreate)(scfa::gal::DeviceContext& context, void* frameWindow);
} // namespace moho

class CScApp final : public moho::IWinApp
{
public:
  struct RollingFrameRates
  {
    float vals[10];
    std::int32_t start;
    std::int32_t end;

    /**
     * Flushes the ring and resets start/end indexes to zero.
     */
    void Reset();

    /**
     * Writes one sample into the ring, advances the head when the buffer is
     * full, advances the tail, and returns the integer carry from end+1.
     */
    std::int32_t Push(float deltaSeconds);

    /**
     * Copies the active ring window to a scratch buffer, sorts it,
     * and returns the middle sample.
     */
    [[nodiscard]]
    float Median() const;

    /**
     * Added in our engine implementation (`wld_FrameClock`): the mean of the
     * samples `Median` looks at.
     */
    [[nodiscard]] float Mean() const;
  };

  /**
   * Initializes core CScApp runtime fields after IWinApp base construction.
   */
  CScApp();

  /**
   * Clears rolling framerate state, then tears down IWinApp base state.
   */
  ~CScApp() override;

  /**
   * App-specific startup phase called from WIN_AppExecute.
   */
  bool Init() override;

  /**
   * App per-frame driver phase called from WIN_AppExecute.
   */
  void Main() override;

  /**
   * App shutdown teardown phase called from WIN_AppExecute.
   */
  void Destroy() override;

  /**
   * Builds gal::DeviceContext heads from command-line/preferences and
   * drives startup adapter/fidelity initialization.
   */
  bool CreateDevice();

  /**
   * Creates primary/secondary frame windows, viewport bindings, and D3D
   * bootstrap handoff for the startup render path.
   */
  bool CreateAppFrame(
    const fa::string& title,
    bool maximized,
    const ShellPoint& position,
    scfa::gal::DeviceContext& context
  );

  /**
   * Returns whether low-level keyboard suppression should be active.
   * Requires a ready render device, a windowed head and a live frame.
   */
  bool AppDoSuppressWindowsKeys() const override;

public:
  /**
   * In FA complete-object layout. Constructor leaves this slot untouched.
   */
  std::uint32_t unknown40;
  /**
   * (SPI_SETSCREENSAVEACTIVE value restored in Destroy).
   */
  std::uint32_t usingScreensaver;
  std::uint8_t initialized;
  std::uint8_t isMinimized;
  std::uint8_t reserved4A[2];
  WSupComFrame* supcomFrame;
  /**
   * The second head's frame, a WSupComFrame like the first
   * (CreateAppFrame builds it through the same constructor).
   */
  WSupComFrame* frame;
  /**
   * First-frame timing gate
   */
  std::uint8_t firstFramePending;
  std::uint8_t reserved55[3];
  scfa::time::Timer curTime;
  RollingFrameRates framerates;
};

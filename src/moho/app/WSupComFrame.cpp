// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/app/AppPrivate.h"

#include "moho/app/CScApp.h"
#include "moho/app/FrameFollow.h"
#include "moho/app/FrameSpaces.h"
#include "platform/Window.h"
#include "scfa/core/time/Timer.h"
#if SCFA_PLATFORM_POSIX
#include "moho/app/WinApp.h"
#endif

#include <string_view>

#include "platform/Window.h"
#include "platform/shell/QuitRequest.h"

namespace
{
  /**
   * Another mode comes with several messages, and one display's moves the next: full screen follows once they stop for
   * kDisplaySettleMs (WSupComFrame::FollowDisplay).
   */
  constexpr float kDisplaySettleMs = 300.0f;
  constexpr int kDisplayRetries = 10; // a device that doesn't take the size is asked again so often
  bool sDisplayPending = false;
  int sDisplayFailures = 0;
  scfa::time::Timer sDisplayTimer;

#if SCFA_PLATFORM_POSIX
  /**
   * A tiling window manager or a drag sends a size change every frame; the device follows once
   * they stop for kResizeSettleMs (WSupComFrame::ApplyPendingResize). A bind the device refuses is
   * tried again kResizeRetries times, then left until the next size change.
   */
  constexpr float kResizeSettleMs = 150.0f;
  constexpr int kResizeRetries = 10;
  bool sResizePending = false;
  int sResizeFailures = 0;
  scfa::time::Timer sResizeTimer;
  bool sFrameTookFullscreen = false; // since the game's mode became full screen (FollowNow)
#endif

  /**
   * The system-menu items CScApp's AppendLuaDebuggerSystemMenu adds.
   */
  constexpr int kSupComFrameSysCommandToggleLogDialog = 1;
  constexpr int kSupComFrameSysCommandLuaDebugger = 2;

  constexpr const char* kSupComFrameXPreferenceKey = "Windows.Main.x";
  constexpr const char* kSupComFrameYPreferenceKey = "Windows.Main.y";
  constexpr const char* kSupComFrameWidthPreferenceKey = "Windows.Main.width";
  constexpr const char* kSupComFrameHeightPreferenceKey = "Windows.Main.height";
  constexpr const char* kSupComFrameMaximizedPreferenceKey = "Windows.Main.maximized";
  constexpr const char* kSupComFrameToggleLogDialogCommand = "WIN_ToggleLogDialog";
  constexpr const char* kSupComFrameLuaDebuggerCommand = "SC_LuaDebugger";
  constexpr const char* kSupComFrameCursorLockPreferenceKey = "lock_fullscreen_cursor_to_window";

  /**
   * Clamps SupCom frame client dimensions to drag minima, propagates size to the active viewport, then rebuilds one GAL
   * context head and reinitializes D3D device state.
   */
  bool SyncSupComFrameClientSizeAndViewport(
    WSupComFrame& frame
  )
  {
    int width = 0;
    int height = 0;
    frame.GetClientSize(&width, &height);

#if SCFA_PLATFORM_POSIX
    if (width <= 0 || height <= 0) {
      return false;
    }
#else
    if (width < moho::wnd_MinDragWidth) {
      width = moho::wnd_MinDragWidth;
    }
    if (height < moho::wnd_MinDragHeight) {
      height = moho::wnd_MinDragHeight;
    }

    frame.SetClientSize(width, height);
#endif
    if (moho::ren_Viewport != nullptr) {
      moho::ren_Viewport->SetSize(-1, -1, width, height, SHELL_SIZE_USE_EXISTING);
    }

    scfa::gal::Device* const galDevice = scfa::gal::Device::GetInstance();
    if (galDevice == nullptr) {
      return false;
    }

    scfa::gal::DeviceContext* const activeContext = galDevice->GetDeviceContext();
    if (activeContext == nullptr) {
      return false;
    }

    scfa::gal::DeviceContext context(*activeContext);
    if (context.GetHeadCount() > 0) {
      scfa::gal::Head& head = context.GetHead(0);
      head.mWidth = width;
      head.mHeight = height;
    }

    moho::CD3DDevice* const d3dDevice = moho::D3D_GetDevice();
    if (d3dDevice == nullptr) {
      return false;
    }

    if (!moho::APP_BindDevice(*d3dDevice, context)) {
      return false;
    }
    // A head that draws into its window's images has the size the window's surface tells, which can lag behind.
    const scfa::gal::Head& head = galDevice->GetDeviceContext()->GetHead(0);
    return head.mWidth == static_cast<std::uint32_t>(width) && head.mHeight == static_cast<std::uint32_t>(height);
  }

  /**
   * Applies cursor clipping for active SupCom frame focus: locks to what the main window shows (APP_LockCursor) when
   * one windowed head is active and the cursor-lock option is enabled, otherwise clears clip bounds.
   */
  void UpdateSupComCursorClipForActivation()
  {
    scfa::gal::Device* const galDevice = scfa::gal::Device::GetInstance();
    if (galDevice == nullptr) {
      return;
    }

    scfa::gal::DeviceContext* const activeContext = galDevice->GetDeviceContext();
    if (activeContext == nullptr) {
      return;
    }

    scfa::gal::DeviceContext context(*activeContext);
    if (context.GetHeadCount() <= 0) {
      return;
    }

    const scfa::gal::Head& head = context.GetHead(0);
    if (
      context.GetHeadCount() == 1 && head.mWindowed && moho::OPTIONS_GetInt(kSupComFrameCursorLockPreferenceKey) == 1
    ) {
      moho::APP_LockCursor();
    } else {
      ::ClipCursor(nullptr);
    }
  }

  /**
   * @brief Whether the game's mode follows a full screen that the player opens and closes by the system's own ways
   * (moho/app/FrameFollow.h). Never in the map editor, whose device follows its window's size in full screen too.
   */
  [[nodiscard]] bool FollowsSystemFullscreen()
  {
    return platform::window::kFollowsSystemFullscreen && !moho::gAppWindowed;
  }

  /**
   * @brief Whether the system shows the main window full screen, whoever asked for it; false without one.
   */
  [[nodiscard]] bool FrameIsFullscreen()
  {
    const auto* const frame = static_cast<const ShellTopLevelWindow*>(moho::sMainWindow);
    return frame != nullptr && platform::window::IsFullscreen(frame->GetPlatformWindow());
  }

  /**
   * True while the device's head 0 is a window (not full screen) the frame's size should follow. Head::mWindowed is the
   * full-screen flag (CScApp::CreateAppFrame picks the full-screen frame style when it is set).
   */
  [[nodiscard]] bool DeviceFollowsFrame()
  {
    if (moho::sDeviceLock || moho::ren_Viewport == nullptr || !scfa::gal::Device::IsReady()) {
      return false;
    }
    scfa::gal::Device* const galDevice = scfa::gal::Device::GetInstance();
    scfa::gal::DeviceContext* const activeContext = galDevice != nullptr ? galDevice->GetDeviceContext() : nullptr;
#if SCFA_PLATFORM_ANDROID // an app's head fills the screen, yet its window may only get there after the start
    // A tablet's system bars are still up when the device is made.
    return activeContext != nullptr && activeContext->GetHeadCount() > 0;
#else
    return activeContext != nullptr && activeContext->GetHeadCount() > 0 && !activeContext->GetHead(0).mWindowed &&
      !(FollowsSystemFullscreen() && FrameIsFullscreen());
#endif
  }

#if SCFA_PLATFORM_POSIX
  /**
   * @brief FollowFrame for the frame and the device as they are now; Window without a device or with two heads.
   */
  [[nodiscard]] moho::FrameFollow FollowNow()
  {
    if (!FollowsSystemFullscreen() || moho::ren_Viewport == nullptr || !scfa::gal::Device::IsReady()) {
      return moho::FrameFollow::Window;
    }
    const scfa::gal::DeviceContext* const context = scfa::gal::Device::GetInstance()->GetDeviceContext();
    if (context == nullptr || context->GetHeadCount() != 1) {
      return moho::FrameFollow::Window;
    }
    const bool frameFullscreen = FrameIsFullscreen();
    const bool gameFullscreen = context->GetHead(0).mWindowed;
    sFrameTookFullscreen = frameFullscreen || (gameFullscreen && sFrameTookFullscreen);
    // macOS says when a space was refused (APP_WaitForFullscreenStart); a window manager just does nothing.
    const bool frameTookIt = !platform::window::kWindowManagerSizesFrame || sFrameTookFullscreen;
    return moho::FollowFrame(frameFullscreen, gameFullscreen, frameTookIt);
  }
#endif

  /**
   * The device's head 0 size, or -1 when there is no device.
   */
  void DeviceHeadSize(
    int& width,
    int& height
  )
  {
    width = -1;
    height = -1;
    scfa::gal::Device* const galDevice = scfa::gal::Device::GetInstance();
    scfa::gal::DeviceContext* const activeContext = galDevice != nullptr ? galDevice->GetDeviceContext() : nullptr;
    if (activeContext != nullptr && activeContext->GetHeadCount() > 0) {
      width = activeContext->GetHead(0).mWidth;
      height = activeContext->GetHead(0).mHeight;
    }
  }
} // namespace

/**
 * Creates the frame (named wxFrameNameStr, the title widened from UTF-8), clears the three flags, limits dragging to
 * wnd_MinDragWidth x wnd_MinDragHeight and puts the IDI_WIN_FAICON resource icon on it.
 */
WSupComFrame::WSupComFrame(
  const char* const title,
  const ShellPoint& position,
  const ShellSize& size,
  const long style
)
  : ShellFrame(nullptr, -1, scfa::STR_Utf8ToWide(title).c_str(), position, size, style)
{
  mPendingMaximizeSync = 0;
  mPersistedMaximizeSync = 0;
  mIsApplicationActive = 0; // a game that starts behind another program is told of no activation
  SetSizeHints(moho::wnd_MinDragWidth, moho::wnd_MinDragHeight);
  SetIcon(ShellIcon(SHELL_T("IDI_WIN_FAICON"), SHELL_BITMAP_TYPE_ICO_RESOURCE));
}

/**
 * The deleting destructor is the compiler's.
 */
BEGIN_EVENT_TABLE(
  WSupComFrame,
  ShellFrame
)
EVT_CLOSE(
  WSupComFrame::OnCloseWindow
)
EVT_MOVE(
  WSupComFrame::OnMove
)
EVT_SIZE(
  WSupComFrame::OnSize
)
EVT_ACTIVATE(
  WSupComFrame::OnActivate
)
END_EVENT_TABLE()

namespace
{
  /**
   * Whether the battle behind the launcher loads (data/scfa/modules/lua/ui/launcher/battle.lua): nobody plays it.
   */
  [[nodiscard]] bool MenuBattleLoads()
  {
    LuaPlus::LuaState* const state = moho::USER_GetLuaState();
    if (state == nullptr) {
      return false;
    }
    try {
      const LuaPlus::LuaObject loads = state->GetGlobal("ScfaMenuBattleLoads"); // a raw read: no strict-globals error
      if (loads.IsFunction()) {
        LuaPlus::LuaFunction<bool> loadsFn(loads);
        return loadsFn();
      }
    } catch (const std::exception& error) {
      scfa::Warnf("ScfaMenuBattleLoads: %s", error.what());
    }
    return false;
  }

  /**
   * Whether a match or a replay runs or loads. The battle behind the launcher is neither.
   */
  [[nodiscard]] bool InMatch()
  {
    const moho::CWldSession* const session = moho::WLD_GetActiveSession();
    if (session == nullptr) {
      const moho::EWldFrameAction action = moho::WLD_GetFrameAction();
      const bool loads = action == moho::EWldFrameAction::Preload || action == moho::EWldFrameAction::Loading;
      return loads && !MenuBattleLoads();
    }
    const LuaPlus::LuaObject scenario = session->GetScenarioInfo();
    if (!scenario.IsTable()) {
      return true;
    }
    const LuaPlus::LuaObject options = scenario["Options"];
    if (!options.IsTable()) {
      return true;
    }
    const LuaPlus::LuaObject battle = options["ScfaMenuBattle"];
    return !(battle.IsBoolean() && battle.GetBoolean()) &&
      !(battle.IsString() && std::string_view(battle.GetString()) == "true");
  }

  /**
   * The player closes a window or quits the program (platform/shell/QuitRequest.h).
   *
   * The game's dialog opens at most once, so a second request does not end the match either.
   *
   * @param by        what the player did
   * @param minimized whether the window that was closed is minimized, or the main one for the whole program
   */
  void PlayerQuits(
    const platform::shell::QuitBy by,
    const bool minimized
  )
  {
    ShellWindow* const window = moho::sMainWindow;
    if (
      window == nullptr || platform::shell::AnswerQuit(by, InMatch(), minimized) == platform::shell::QuitAnswer::End
    ) {
      gShellApp->ExitMainLoop();
      return;
    }
    // The question has to be seen: Quit in a dock or a taskbar also reaches a game behind other windows.
    if (
      auto* const frame = window->IsTopLevel() ? static_cast<ShellTopLevelWindow*>(window) : nullptr;
      frame != nullptr && frame->IsIconized()
    ) {
      frame->Iconize(false);
    }
    platform::window::Handle const native = window->GetPlatformWindow();
    platform::window::Raise(native);
    // A broken script must neither end a match nor keep the player in the game: then the window system asks.
    if (
      !moho::ShowEscapeDialog(true) &&
      platform::window::ShowMessageBox(native, "Forged Alliance", "Are you sure you'd like to quit?", true)
    ) {
      gShellApp->ExitMainLoop();
    }
  }
} // namespace

/**
 * Requests the Moho escape dialog. The original ended the main loop when the frame was iconized, also in a match, which
 * a Close in the taskbar could end by accident (issue #881).
 */
void WSupComFrame::OnCloseWindow(
  ShellCloseEvent& event
)
{
  (void)event;
  PlayerQuits(platform::shell::QuitBy::Window, IsIconized());
}

void moho::MohoApp::OnQuitRequested()
{
  const ShellWindow* const window = sMainWindow;
  const bool minimized =
    window != nullptr && window->IsTopLevel() && static_cast<const ShellTopLevelWindow*>(window)->IsIconized();
  PlayerQuits(platform::shell::QuitBy::Program, minimized);
}

/**
 * Persists SupCom frame position lanes to user preferences while device-lock
 * is disabled and the frame is not iconized.
 */
void WSupComFrame::OnMove(
  ShellMoveEvent& event
)
{
  (void)event;
  if (moho::sDeviceLock || IsIconized() || !DeviceFollowsFrame()) {
    return;
  }

  moho::IUserPrefs* const preferences = moho::USER_GetPreferences();
  if (preferences == nullptr) {
    return;
  }

  // x goes to Windows.Main.x and y to Windows.Main.y. An earlier revision
  // swapped them; CScApp::CreateDevice reads the keys straight back, so every
  // launch re-applied the swap until the window opened off every monitor.
  preferences->SetInteger(fa::string(kSupComFrameXPreferenceKey), GetPosition().x);
  preferences->SetInteger(fa::string(kSupComFrameYPreferenceKey), GetPosition().y);
}

/**
 * The size half of WSupComFrame::MSWWindowProc. The window system reports the finished size (one
 * event for a drag, WindowSdl.cpp); the frame follows it while the device is windowed.
 */
void WSupComFrame::OnSize(
  ShellSizeEvent& event
)
{
  (void)event;
  // Added in our engine implementation (issue #879): only a window's size is followed below. Full screen gets another
  // one when a program puts it on another display, and no display has changed then.
  if (this == moho::sMainWindow && !DeviceFollowsFrame()) {
    OnDisplaysChanged();
  }
#if SCFA_PLATFORM_POSIX
  // ApplyPendingResize follows the size from the main loop once the changes stop.
  if (this == moho::sMainWindow) {
    sResizePending = true;
    sResizeFailures = 0;
    sResizeTimer.Reset();
  }
#else
  (void)FollowClientSize();
#endif
}

#if SCFA_PLATFORM_POSIX
void WSupComFrame::ApplyPendingResize()
{
  moho::APP_MoveDisplayIfDue();
  if (!sResizePending && !moho::APP_ModeWaits()) {
    return;
  }
  const float elapsedMs = sResizeTimer.ElapsedMilliseconds();
  if (moho::sDeviceLock || elapsedMs < kResizeSettleMs) {
    // The main loop may wait for messages without a timeout (an idle menu, a paused game): ask it
    // to come back when the size has settled.
    moho::WIN_SetWakeupTimer(moho::sDeviceLock ? kResizeSettleMs : kResizeSettleMs - elapsedMs);
    return;
  }
  auto* const frame = dynamic_cast<WSupComFrame*>(moho::sMainWindow);
  if (frame == nullptr) {
    sResizePending = false;
    return;
  }
  const moho::FrameFollow follow = FollowNow();
  const bool iconized = frame->IsIconized(); // a frame in the Dock left its space for now only
  const bool modeWaits = moho::APP_ModeWaits();
  const bool matters =
    modeWaits || follow == moho::FrameFollow::EnterFullscreen || follow == moho::FrameFollow::LeaveFullscreen;
  const bool settled = iconized || !matters || platform::window::FullscreenSettled(frame->GetPlatformWindow());
  bool followed = false;
  switch (iconized ? moho::FollowStep::FitWindow
                   : moho::NextFollowStep(settled ? FollowNow() : follow, modeWaits, settled)) {
  case moho::FollowStep::FitWindow:
    followed = frame->FollowClientSize();
    break;
  case moho::FollowStep::FitFullscreen:
    followed = moho::APP_FitFullscreenHeadToFrame();
    break;
  case moho::FollowStep::TakeUpMode:
    moho::APP_TakeUpWaitingMode();
    followed = !moho::APP_ModeWaits() && !moho::APP_DeviceUnbound();
    break;
  case moho::FollowStep::FollowFrame:
    moho::APP_AskForFullscreen(platform::window::IsFullscreen(frame->GetPlatformWindow()));
    followed = moho::FollowIsDone(follow, FollowNow(), moho::APP_DeviceUnbound());
    break;
  case moho::FollowStep::Wait:
    break;
  }
  if (!iconized && moho::APP_ModeWaits()) {
    sResizePending = true; // frame and game are compared once more afterwards
    sResizeTimer.Reset();
    moho::APP_LeaveModeWaiting(kResizeRetries, kResizeSettleMs);
    return;
  }
  if (followed || ++sResizeFailures > kResizeRetries) {
    sResizePending = false;
    sResizeFailures = 0;
    if (frame->IsApplicationActive()) {
      UpdateSupComCursorClipForActivation(); // the lock is an area of the window as it was
    }
    return;
  }
  // The space still opens or closes by the system's own way, the device didn't take the size (a lost or busy swap
  // chain), or the interface wasn't there yet to change the mode: try again after another wait.
  sResizeTimer.Reset();
  moho::WIN_SetWakeupTimer(kResizeSettleMs);
}
#endif

void WSupComFrame::OnDisplaysChanged()
{
  // Where the game leaves the display's mode alone, full screen is a space, and ApplyPendingResize follows its size.
  sDisplayPending = platform::window::ChangesDisplayMode();
  sDisplayFailures = 0;
  sDisplayTimer.Reset();
}

void WSupComFrame::FollowDisplay()
{
  // Asks for no wake-up until then: only while the frame is minimized does the main loop wait for messages without a
  // limit, and then so does this.
  if (!sDisplayPending || sDisplayTimer.ElapsedMilliseconds() < kDisplaySettleMs) {
    return;
  }
  auto* const frame = dynamic_cast<WSupComFrame*>(moho::sMainWindow);
  if (frame == nullptr || frame->IsIconized()) {
    return;
  }
  sDisplayPending = false;
  if (platform::window::CoverDisplay(frame->GetPlatformWindow())) {
    if (!moho::APP_FitFullscreenHeadToFrame() && ++sDisplayFailures <= kDisplayRetries) {
      sDisplayPending = true; // the other program may still hold the display: again after another wait
      sDisplayTimer.Reset();
    }
    if (frame->IsApplicationActive()) {
      UpdateSupComCursorClipForActivation();
    }
  }
}

bool WSupComFrame::FollowClientSize()
{
  if (!DeviceFollowsFrame() || IsIconized()) {
    return true;
  }

  int headWidth = 0;
  int headHeight = 0;
  DeviceHeadSize(headWidth, headHeight);
  const ShellSize clientSize = GetClientSize();
  const bool maximized = IsMaximized();
  // A device that lost its targets at a change of mode has the size already, and nothing to draw into.
  const bool unbound = FollowsSystemFullscreen() && moho::APP_DeviceUnbound();
  const bool sizeChanged = unbound || clientSize.x != headWidth || clientSize.y != headHeight;
  if (!sizeChanged && (maximized ? 1 : 0) == mPersistedMaximizeSync) {
    return true;
  }

  [[maybe_unused]] const bool bound = !sizeChanged || SyncSupComFrameClientSizeAndViewport(*this);
#if SCFA_PLATFORM_POSIX
  if (!bound) {
    return false;
  }
#endif

  moho::IUserPrefs* const preferences = moho::USER_GetPreferences();
  if (preferences != nullptr) {
    if (!maximized) {
      const ShellSize savedSize = GetClientSize();
      preferences->SetInteger(fa::string(kSupComFrameWidthPreferenceKey), savedSize.x);
      preferences->SetInteger(fa::string(kSupComFrameHeightPreferenceKey), savedSize.y);
    }
    preferences->SetBoolean(fa::string(kSupComFrameMaximizedPreferenceKey), maximized);
  }
  mPersistedMaximizeSync = maximized ? 1 : 0;
  mPendingMaximizeSync = 0;
  return true;
}

/**
 * WM_ACTIVATEAPP in WSupComFrame::MSWWindowProc.
 */
void WSupComFrame::OnActivate(
  ShellActivateEvent& event
)
{
  const bool isActive = event.GetActive();
  mIsApplicationActive = isActive ? 1 : 0;
  if (isActive) {
    UpdateSupComCursorClipForActivation();
  } else {
    ::ClipCursor(nullptr);
    moho::APP_GiveWayToOtherPrograms();
  }
}

/**
 * WM_SYSCOMMAND in WSupComFrame::MSWWindowProc: the log window and the Lua
 * debugger items of the system menu.
 */
void WSupComFrame::OnSystemCommand(
  const int command
)
{
  if (command == kSupComFrameSysCommandToggleLogDialog) {
    moho::CON_Execute(kSupComFrameToggleLogDialogCommand);
  } else if (command == kSupComFrameSysCommandLuaDebugger) {
    moho::CON_Execute(kSupComFrameLuaDebuggerCommand);
  }
}

// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/app/ResolutionCommands.h"

#include <Windows.h>

#include <algorithm>
#include <climits>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "scfa/gal/Device.hpp"
#include "scfa/core/utils/Logging.h"
#include "scfa/gal/DeviceContext.hpp"
#include "scfa/gal/FitPass.h"
#include "moho/app/CScApp.h"
#include "moho/app/FrameFollow.h"
#include "moho/app/FrameSpaces.h"
#include "moho/app/MainDisplay.h"
#include "moho/app/ModeRequest.h"
#include "moho/app/AppRuntimeTypes.h"
#include "moho/console/CConCommand.h"
#include "moho/console/CConFunc.h"
#include "moho/lua/CScrLuaObjectFactory.h"
#include "moho/misc/StartupHelpers.h"
#include "moho/render/Backdrop.h"
#include "moho/render/d3d/CD3DDevice.h"
#include "moho/render/WRenViewport.h"
#include "moho/ui/CUIManager.h"
#include "moho/ui/IUIManager.h"
#include "platform/DisplayModes.h"
#include "platform/RefreshRate.h"
#include "platform/Window.h"
#include "platform/shell/gdicmn.h"
#include "platform/shell/toplevel.h"

namespace
{
  /**
   * Help text of the `SC_PrimaryAdapter` console command.
   */
  constexpr const char* kConsoleStartupSCPrimaryAdapterDescription = "";

  moho::CConFunc gCConFunc_SC_PrimaryAdapter(
    "SC_PrimaryAdapter",
    kConsoleStartupSCPrimaryAdapterDescription,
    &moho::SC_PrimaryAdapter
  );

  /**
   * Help text of the `SC_VerticalSync` console command.
   */
  constexpr const char* kConsoleStartupSCVerticalSyncDescription = "";

  moho::CConFunc
    gCConFunc_SC_VerticalSync("SC_VerticalSync", kConsoleStartupSCVerticalSyncDescription, &moho::SC_VerticalSync);

  /**
   * Help text of the `SC_ToggleCursorClip` console command.
   */
  constexpr const char* kConsoleStartupSCToggleCursorClipDescription =
    "Set the cursor clip to either the pre-launch clip or the current clip";

  moho::CConFunc gCConFunc_SC_ToggleCursorClip(
    "SC_ToggleCursorClip",
    kConsoleStartupSCToggleCursorClipDescription,
    &moho::SC_ToggleCursorClip
  );

  /**
   * Help text of the `SC_SecondaryAdapter` console command.
   */
  constexpr const char* kConsoleStartupSCSecondaryAdapterDescription = "";

  moho::CConFunc gCConFunc_SC_SecondaryAdapter(
    "SC_SecondaryAdapter",
    kConsoleStartupSCSecondaryAdapterDescription,
    &moho::SC_SecondaryAdapter
  );

  /**
   * Added in our engine implementation (issue #566).
   */
  moho::CConFunc gCConFunc_SC_Display(
    "SC_Display",
    "SC_Display <n>: full screen on display n (from 1), 0 for the display the window is on",
    &moho::SC_Display
  );

  /**
   * Style bits observed at the "argument is literally `windowed`" branch's
   * `SetWindowStyleFlag` call site: decodes to
   * `wxCAPTION | wxCLIP_CHILDREN | wxSYSTEM_MENU | wxMINIMIZE_BOX | wxMAXIMIZE_BOX | wxRESIZE_BORDER`
   * - a real bordered, resizable frame.
   */
  constexpr long kBorderedAdapterStyle = 0x20400E40;

  /**
   * Style bits observed at the "argument is anything else" branch's
   * `SetWindowStyleFlag` call site: decodes to `wxBORDER_NONE | wxSYSTEM_MENU`
   * - a borderless popup-style frame used for an explicit `width,height,fps`
   * resolution request.
   */
  constexpr long kBorderlessAdapterStyle = 0x200800;

  /**
   * Added in our engine implementation (issue #879): see APP_FitsResolution.
   */
  bool wnd_SwitchDisplayMode = false;
  moho::TConVar<bool> gTConVar_wnd_SwitchDisplayMode(
    "wnd_SwitchDisplayMode",
    "Full screen at another resolution than the display's switches the display to it (1), or leaves the display in its "
    "own mode and fits the picture into the window (0, the default). Direct3D 9 and 10 always switch it, macOS and "
    "Android never. Read when the game goes full screen.",
    &wnd_SwitchDisplayMode
  );

  /**
   * The resolution that full screen took (APP_TakeResolution), and who brings it to the display; none for Borderless
   * window, for a window, and where the display refused to switch.
   */
  moho::ScreenExtent sResolution;
  scfa::view::ResolutionBy sResolutionBy = scfa::view::ResolutionBy::Window;

  /**
   * Whether the device fits a picture of `sResolution` into the window.
   */
  [[nodiscard]] bool HasFittedResolution() noexcept
  {
    return sResolutionBy == scfa::view::ResolutionBy::Fit;
  }

  /**
   * Who would bring a resolution to the display in full screen as the settings and the device are now.
   */
  [[nodiscard]] scfa::view::ResolutionBy WhoShows(
    const moho::ScreenExtent resolution
  )
  {
    scfa::view::ScreenAbilities can;
    can.switchesDisplay = platform::window::ChangesDisplayMode();
#if !SCFA_PLATFORM_ANDROID // an app has the whole screen at its own size, and no resolution to choose
    if (scfa::gal::Device::IsReady()) {
      scfa::gal::Device& device = *scfa::gal::Device::GetInstance();
      const scfa::gal::DeviceContext* const context = device.GetDeviceContext();
      can.fitsPicture =
        context != nullptr && moho::OneHeadMade(context->GetHeadCount()) && scfa::gal::FitPass::Supported(device);
    }
#endif
    return scfa::view::WhoShowsResolution(
      {.resolution = {resolution.width, resolution.height}, .switchesDisplay = wnd_SwitchDisplayMode}, can
    );
  }

  /**
   * The size of the window that the device's images were made for (APP_BindDevice); none while it has no area
   * (minimized). A fitted head doesn't tell it: its size is the picture's.
   */
  moho::ScreenExtent sBoundWindow;

  /**
   * Head 0 in full screen without a mode of its own: a picture of that resolution, or of the window's own pixels.
   */
  void SizeFullscreenHead(
    scfa::gal::Head& head,
    const moho::ScreenExtent window
  )
  {
    scfa::view::ScreenChoices choices;
    scfa::view::ScreenAbilities can;
    moho::APP_AddResolution(choices, can);
    const scfa::view::ScreenPlan plan = scfa::view::ResolveScreen(choices, {}, can, {window.width, window.height});
    head.mFitted = plan.spaces.Fitted();
    head.mWidth = static_cast<std::uint32_t>(plan.spaces.Picture().width);
    head.mHeight = static_cast<std::uint32_t>(plan.spaces.Picture().height);
  }

  constexpr const char* kPreviousWidthPrefKey = "Windows.Main.Previous.width";
  constexpr const char* kPreviousHeightPrefKey = "Windows.Main.Previous.height";
  constexpr const char* kSupComFrameXPreferenceKey = "Windows.Main.x";
  constexpr const char* kSupComFrameYPreferenceKey = "Windows.Main.y";
  constexpr const char* kSupComFrameWidthPreferenceKey = "Windows.Main.width";
  constexpr const char* kSupComFrameHeightPreferenceKey = "Windows.Main.height";
  constexpr const char* kSupComFrameMaximizedPreferenceKey = "Windows.Main.maximized";
  constexpr const char* kLockFullscreenCursorOptionKey = "lock_fullscreen_cursor_to_window";

  /**
   * The frame was a window before it went full screen in this session, so the window system has a size and place to
   * give back; one that started full screen has only the display's.
   */
  bool sWindowBeforeFullscreen = false;
  bool sMaximizedBeforeFullscreen = false;

  /**
   * Set while the game takes its full screen up again (the toggle, another display) and nobody names a mode anew.
   */
  bool sTakesUpFullscreen = false;

  moho::WaitingMode sWaitingMode;

  /**
   * @brief The request that waited and is asked for again now (APP_TakeUpWaitingMode).
   */
  std::optional<moho::ModeRequest> sAskedAgain;

  /**
   * @brief Puts a mode off until the space has opened or closed. It replaces one that waits already.
   */
  void WaitWithMode(
    const std::string& mode,
    const bool leavesSpace,
    const bool refused = false
  )
  {
    const bool again = sAskedAgain.has_value() && sAskedAgain->mode == mode;
    sWaitingMode.Put({
      .mode = mode,
      .takesUpFullscreen = sTakesUpFullscreen,
      .leavesSpace = leavesSpace,
      .refused = refused || (again && sAskedAgain->refused),
      .tries = again && !refused ? sAskedAgain->tries : 0,
    });
    moho::WIN_SetWakeupTimer(0.0f); // the main loop looks after it (WSupComFrame::ApplyPendingResize), idle or not
    scfa::Logf("SC_PrimaryAdapter: %s waits for the full-screen space to open or close", mode.c_str());
  }

  /**
   * @brief Goes on after the system's answer to a mode.
   * @return Whether the game takes the mode now.
   */
  [[nodiscard]] bool GoOnAfter(
    const platform::window::FullscreenChange change,
    const std::string& mode,
    const bool leavesSpace,
    const bool gameFullscreen,
    const platform::window::Handle window
  )
  {
    switch (moho::JudgeAnswer(
      change, sAskedAgain.has_value() && sAskedAgain->refused, gameFullscreen, platform::window::IsFullscreen(window)
    )) {
    case moho::AfterAnswer::TakeMode:
      return true;
    case moho::AfterAnswer::AskAgain:
      WaitWithMode(mode, leavesSpace, change == platform::window::FullscreenChange::Refused);
      break;
    case moho::AfterAnswer::GoWindowed:
      scfa::Warnf("SC_PrimaryAdapter: the system refused %s", mode.c_str());
      WaitWithMode("windowed", leavesSpace);
      break;
    case moho::AfterAnswer::StayAsIs:
      scfa::Warnf("SC_PrimaryAdapter: the system refused %s", mode.c_str());
      break;
    }
    return false;
  }

  /**
   * The size of the 3D picture a full screen from the command line (`/fullscreen`, `/borderless`) has, for the whole
   * session: the options say nothing of it. Read at the first change of mode, when the start's is still set.
   */
  const std::optional<moho::ScreenExtent>& PictureOfCommandLine(
    const bool fullscreen
  )
  {
    static const std::optional<moho::ScreenExtent> picture = [fullscreen]() -> std::optional<moho::ScreenExtent> {
      if (moho::sAdapterNotCLOverridden != 0 || !fullscreen) {
        return std::nullopt;
      }
      moho::ScreenExtent size;
      moho::REN_GetPictureSize(&size.width, &size.height);
      return size;
    }();
    return picture;
  }
} // namespace

namespace moho
{
  /**
   * Handles the `primary_adapter` console command (display resolution / fullscreen / windowed mode switch).
   */
  void SC_PrimaryAdapter(
    const fa::vector<fa::string>& args
  )
  {
    // Added in our engine implementation (moho::gAppWindowed): the map editor keeps its own window;
    // the game's display option (Options, Video, primary adapter) would make it a borderless or
    // fixed-size frame.
    if (gAppWindowed) {
      scfa::Logf("SC_PrimaryAdapter: the map editor keeps its window");
      return;
    }
#if SCFA_PLATFORM_ANDROID // an app keeps the whole screen at its own size (CScApp's SetUpHeads)
    // Added in our engine implementation (the Android client): no option changes the display's
    // mode or the window.
    scfa::Logf("SC_PrimaryAdapter: the game keeps the whole screen");
    return;
#endif

    scfa::gal::Device* const deviceInstance = scfa::gal::Device::GetInstance();
    CD3DDevice* const device = D3D_GetDevice();

    scfa::gal::DeviceContext deviceContext(*deviceInstance->GetDeviceContext());
    scfa::gal::Head& head = deviceContext.GetHead(0);

    sDeviceLock = true;

    const fa::string* valueToken = ConCommandArg(args, 1);
    // The heads this start made (moho::OneHeadMade): the count startup decided in `HeadsMadeAtStartup`.
    const bool singleHead = OneHeadMade(deviceContext.GetHeadCount());
    // The old default's key is borderless at the display's own size wherever it comes from (kept option sent by
    // Alt+Enter or Windowed Menu & Lobby, the options screen, the console) with one head where the display
    // keeps its mode: moho::EffectivePrimaryAdapter, the one reading startup acts on.
    fa::string borderlessToken;
    if (
      args.size() == 2u && valueToken != nullptr &&
      EffectivePrimaryAdapter(valueToken->view(), singleHead, !platform::window::ChangesDisplayMode()) ==
        kBorderlessModeKey
    ) {
      borderlessToken.assign_owned(kBorderlessModeKey);
      valueToken = &borderlessToken;
    }

    // `overridden` is a sentinel meaning some other path already applied an
    // explicit resolution override; this invocation is then a no-op beyond
    // the device-lock toggle.
    if (args.size() == 2u && valueToken != nullptr && valueToken->view() != "overridden") {
      // The main window is the SupCom frame: slot 131 below is
      // TopLevelWindowMSW::Maximize, not a viewport hook.
      ShellTopLevelWindow* const mainWindow = static_cast<ShellTopLevelWindow*>(sMainWindow);

      // `head.mWindowed` is set from the *inverse* of the "argument equals
      // `windowed`" test, and it is reused with that same polarity for the
      // cursor-clip gate near the end of this function.
      const bool wasFullscreen = head.mWindowed;
      head.mWindowed = (valueToken->view() != "windowed");
      if (!wasFullscreen) {
        sWindowBeforeFullscreen = true;
        if (head.mWindowed) {
          sMaximizedBeforeFullscreen = mainWindow->IsMaximized();
        }
      }
      head.mFitted = false; // unless SizeFullscreenHead says so
      ScreenExtent viewport;
      sResolution = {};
      sResolutionBy = scfa::view::ResolutionBy::Window;
      head.mWidth = static_cast<std::uint32_t>(wnd_DefaultCreateWidth);
      head.mHeight = static_cast<std::uint32_t>(wnd_DefaultCreateHeight);
      // Added in our engine implementation (issue #566): `borderless` is full screen at the
      // display's own mode.
      const bool fullscreenIsSpace = singleHead && !platform::window::ChangesDisplayMode();
      const bool followsFrame = singleHead && platform::window::kFollowsSystemFullscreen;
      const bool borderlessAsked = valueToken->view() == "borderless" || fullscreenIsSpace;
      platform::window::Handle const platformWindow = mainWindow->GetPlatformWindow();
      // The last mode asked for counts, so one that waits is dropped. Its window may be out of a space already.
      const std::optional<ModeRequest> replaced = sWaitingMode.Take();
      bool leavesSpace = fullscreenIsSpace &&
        (wasFullscreen || platform::window::IsFullscreen(platformWindow) ||
         (sAskedAgain.has_value() && sAskedAgain->leavesSpace) || (replaced.has_value() && replaced->leavesSpace));
      // Where the display keeps its mode, a resolution is the size of the 3D picture in it. It changes with the mode: a
      // mode that is dropped leaves the picture as it is.
      ScreenExtent picture;
      if (fullscreenIsSpace) {
        ResolutionTriple parsed{};
        if (head.mWindowed) {
          (void)CFG_ParseResolutionTriple(valueToken->c_str(), &parsed);
        }
        picture = {parsed.width, parsed.height};
        if (
          const auto& started = PictureOfCommandLine(wasFullscreen);
          started.has_value() && head.mWindowed && !wasFullscreen && sTakesUpFullscreen
        ) {
          picture = *started;
        }
        if (!platform::window::FullscreenSettled(platformWindow)) {
          WaitWithMode(valueToken->c_str(), leavesSpace);
          sDeviceLock = false;
          return;
        }
        leavesSpace = leavesSpace || platform::window::IsFullscreen(platformWindow); // one may have opened just now
        const int number = APP_ChosenDisplay();
        if (
          wasFullscreen && head.mWindowed && !APP_DeviceUnbound() && platform::window::IsFullscreen(platformWindow) &&
          // A size named anew stays on the display the space is on; SC_Display takes the space up on another one.
          (!sTakesUpFullscreen || number == 0 ||
           platform::window::ResolveDisplay(number) == platform::window::DisplayOfWindow(platformWindow))
        ) {
          REN_SetPictureSize(picture.width, picture.height);
          sDeviceLock = false;
          (void)APP_FitFullscreenHeadToFrame(); // the space may have opened on another display since the last fit
          return;                               // the space, the window and the device stay as they are
        }
      }

      if (head.mWindowed) {
        // Keep the underlying window resizable when the system can tile it (CScApp::CreateAppFrame).
        mainWindow->SetWindowStyleFlag(followsFrame ? kBorderedAdapterStyle : kBorderlessAdapterStyle);
        // The player opened the space by the system's own way (moho/app/FrameFollow.h): it stays where it is, and a
        // zoomed window comes back zoomed.
        const bool frameIsAhead = followsFrame && !wasFullscreen && platform::window::IsFullscreen(platformWindow);
        if (!frameIsAhead) {
          mainWindow->Maximize(false);
        }

        // Added in our engine implementation (issue #566): full screen goes on the display the Display
        // option chose; without a choice it stays on the display the window is on. A window held in full
        // screen leaves it to move.
        const int chosenDisplay = singleHead ? platform::window::ResolveDisplay(APP_ChosenDisplay()) : 0;
        if (
          !frameIsAhead && APP_ChosenDisplay() != 0 && chosenDisplay != 0 &&
          platform::window::DisplayOfWindow(platformWindow) != chosenDisplay
        ) {
          const auto left = platform::window::SetFullscreen(platformWindow, false);
          if (fullscreenIsSpace && !GoOnAfter(left, valueToken->c_str(), leavesSpace, wasFullscreen, platformWindow)) {
            sDeviceLock = false;
            return;
          }
          platform::window::MoveToDisplay(platformWindow, chosenDisplay);
        }

        if (borderlessAsked) {
          // Leaves a mode of the game's own first (a no-op otherwise).
          (void)platform::window::SetFullscreenMode(platformWindow, 0, 0, 0);
          const std::vector<platform::window::DisplayInfo> displays = platform::window::ListDisplays();
          const int display = platform::window::DisplayOfWindow(platformWindow);
          if (display >= 1 && display <= static_cast<int>(displays.size())) {
            const platform::window::DisplayInfo& info = displays[static_cast<std::size_t>(display - 1)];
            head.mWidth = static_cast<std::uint32_t>(info.pixelWidth);
            head.mHeight = static_cast<std::uint32_t>(info.pixelHeight);
            head.framesPerSecond = platform::window::WholeHz(info.refreshHz);
          }
        } else {
          ResolutionTriple parsedResolution{};
          (void)CFG_ParseResolutionTriple(valueToken->c_str(), &parsedResolution);
          head.mWidth = static_cast<std::uint32_t>(parsedResolution.width);
          head.mHeight = static_cast<std::uint32_t>(parsedResolution.height);
          head.framesPerSecond = static_cast<std::uint32_t>(parsedResolution.framesPerSecond);
        }
        const ScreenExtent resolution = borderlessAsked
          ? ScreenExtent{}
          : ScreenExtent{static_cast<int>(head.mWidth), static_cast<int>(head.mHeight)};

        // Changed in our engine implementation (issue #505): where the game does not fit the picture into the
        // window itself (issue #879), a resolution that isn't the display's own switches the display to it, and the
        // window covers the display. The flip swap chains of Direct3D 12 and Vulkan never change the mode, so the
        // frame was left a small borderless window in the display's corner. At the display's own size the window
        // covers it as is. Two heads keep the borderless frames: a window with a mode of its own is minimised when
        // the other one takes the keyboard.
        const bool ownMode = singleHead && APP_TakeResolution(resolution, static_cast<int>(head.framesPerSecond));

        // Changed in our engine implementation (issue #566): without a mode of its own one head goes borderless
        // full screen through the window system, which covers the display on Wayland too (a program can't place
        // its windows there), and takes the size it got. Direct3D 9 (exclusive full screen) and two heads keep
        // the frame placed below.
        bool desktopFullscreen = false;
        if (!ownMode && singleHead && deviceContext.mDeviceType != scfa::gal::DeviceApi::Direct3D9) {
          const auto entered = platform::window::SetDesktopFullscreen(platformWindow);
          if (
            fullscreenIsSpace && !GoOnAfter(entered, valueToken->c_str(), leavesSpace, wasFullscreen, platformWindow)
          ) {
            sDeviceLock = false;
            return;
          }
          if (fullscreenIsSpace) {
            REN_SetPictureSize(picture.width, picture.height);
          }
          desktopFullscreen = entered == platform::window::FullscreenChange::Done;
          int screenX = 0;
          int screenY = 0;
          int clientWidth = 0;
          int clientHeight = 0;
          platform::window::GetBounds(platformWindow, &screenX, &screenY, &clientWidth, &clientHeight);
          if (desktopFullscreen && clientWidth > 0 && clientHeight > 0) {
            mainWindow->SetClientArea(screenX, screenY, clientWidth, clientHeight);
            viewport = {clientWidth, clientHeight};
            SizeFullscreenHead(head, viewport);
          }
        }

        // Added in our engine implementation: position fullscreen window on the monitor containing the
        // window. Asked after the mode call: leaving a mode of its own can move the displays.
        const HWND windowHandle = reinterpret_cast<HWND>(static_cast<std::uintptr_t>(mainWindow->GetHandle()));
        if (!ownMode && !desktopFullscreen) {
          int monitorX = 0;
          int monitorY = 0;
          if (windowHandle != nullptr) {
            const HMONITOR monitor = ::MonitorFromWindow(windowHandle, MONITOR_DEFAULTTONEAREST);
            MONITORINFO monitorInfo{};
            monitorInfo.cbSize = sizeof(monitorInfo);
            if (monitor != nullptr && ::GetMonitorInfoW(monitor, &monitorInfo) != FALSE) {
              monitorX = static_cast<int>(monitorInfo.rcMonitor.left);
              monitorY = static_cast<int>(monitorInfo.rcMonitor.top);
            }
          }
          mainWindow->SetSize(monitorX, monitorY, static_cast<int>(head.mWidth), static_cast<int>(head.mHeight));
          if (windowHandle != nullptr) {
            ::SetWindowPos(windowHandle, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_FRAMECHANGED);
          }
        }
      } else {
        // On Linux the window manager may already have placed the window, even on the first exit from fullscreen. On
        // Wayland it always has: the start gave the window its saved size (CScApp::CreateAppFrame).
        const bool frameIsBack = (leavesSpace && sWindowBeforeFullscreen) ||
          (platform::window::kWindowManagerSizesFrame && singleHead && wasFullscreen &&
           (sWindowBeforeFullscreen || !platform::window::IsFullscreen(platformWindow) ||
            platform::window::CompositorPlacesWindows()));
        // Give the display its desktop mode back before the frame gets its border (#505).
        const auto left = platform::window::SetFullscreen(platformWindow, false);
        if (fullscreenIsSpace && !GoOnAfter(left, valueToken->c_str(), leavesSpace, wasFullscreen, platformWindow)) {
          sDeviceLock = false;
          return;
        }
        if (fullscreenIsSpace) {
          REN_SetPictureSize(picture.width, picture.height);
        }
        mainWindow->SetWindowStyleFlag(kBorderedAdapterStyle);
        // SetWindowStyleFlag syncs the SDL window. Use the restored frame when there was one.
        // Requesting the saved size again can race the window manager's resize on exit from fullscreen.
        int frameX = 0;
        int frameY = 0;
        int frameWidth = 0;
        int frameHeight = 0;
        if (frameIsBack) {
          platform::window::GetBounds(platformWindow, &frameX, &frameY, &frameWidth, &frameHeight);
        }

        IUserPrefs* const preferences = USER_GetPreferences();
        // Added in our engine implementation: restore and clamp window position when
        // returning to windowed mode.
        int posX = INT_MIN;
        int posY = INT_MIN;
        if (preferences != nullptr) {
          posX = preferences->GetInteger(fa::string(kSupComFrameXPreferenceKey), INT_MIN);
          posY = preferences->GetInteger(fa::string(kSupComFrameYPreferenceKey), INT_MIN);
        }

        const bool savedPlace = posX != INT_MIN && posY != INT_MIN;
        const int display =
          savedPlace ? platform::window::DisplayAtPoint(posX, posY) : platform::window::DisplayOfWindow(platformWindow);
        const ScreenExtent first = APP_FirstWindowSize(display);
        const std::int32_t defaultWidth = first.width;
        const std::int32_t defaultHeight = first.height;
        std::int32_t savedWidth = defaultWidth;
        std::int32_t savedHeight = defaultHeight;
        if (preferences != nullptr) {
          savedWidth = preferences->GetInteger(
            fa::string(kPreviousWidthPrefKey),
            preferences->GetInteger(fa::string(kSupComFrameWidthPreferenceKey), defaultWidth)
          );
          savedHeight = preferences->GetInteger(
            fa::string(kPreviousHeightPrefKey),
            preferences->GetInteger(fa::string(kSupComFrameHeightPreferenceKey), defaultHeight)
          );
        }
        const ScreenExtent size = APP_SavedWindowSize(display, {savedWidth, savedHeight});
        head.mWidth = static_cast<std::uint32_t>(size.width);
        head.mHeight = static_cast<std::uint32_t>(size.height);
        head.framesPerSecond = 0;

        const bool startedFullscreen = !sWindowBeforeFullscreen && preferences != nullptr &&
          preferences->GetBoolean(fa::string(kSupComFrameMaximizedPreferenceKey), false);
        const bool restoreMaximized = sMaximizedBeforeFullscreen || startedFullscreen;
        sMaximizedBeforeFullscreen = false;
        const HWND windowHandle = reinterpret_cast<HWND>(static_cast<std::uintptr_t>(mainWindow->GetHandle()));
        if (frameIsBack && frameWidth > 0 && frameHeight > 0) {
          head.mWidth = static_cast<std::uint32_t>(frameWidth);
          head.mHeight = static_cast<std::uint32_t>(frameHeight);
          mainWindow->SetClientArea(frameX, frameY, frameWidth, frameHeight);
        } else if (savedPlace) {
          ShellPoint pos(posX, posY);
          moho::ClampPositionToMonitor(&pos, head.mWidth, head.mHeight);
          mainWindow->SetSize(pos.x, pos.y, static_cast<int>(head.mWidth), static_cast<int>(head.mHeight));
        } else {
          mainWindow->SetClientSize(static_cast<int>(head.mWidth), static_cast<int>(head.mHeight));
        }
        if (windowHandle != nullptr) {
          ::SetWindowPos(windowHandle, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_FRAMECHANGED);
        }
        if (restoreMaximized && !frameIsBack) {
          mainWindow->Maximize(true);
          if (mainWindow->IsMaximized()) {
            const ShellSize maximizedSize = mainWindow->GetClientSize();
            if (maximizedSize.x > 0 && maximizedSize.y > 0) {
              head.mWidth = static_cast<std::uint32_t>(maximizedSize.x);
              head.mHeight = static_cast<std::uint32_t>(maximizedSize.y);
            }
          }
          if (preferences != nullptr) {
            preferences->SetBoolean(fa::string(kSupComFrameMaximizedPreferenceKey), true);
          }
        }
      }

      mainWindow->Refresh(true, nullptr);
      if (!viewport.Known()) {
        viewport = {static_cast<int>(head.mWidth), static_cast<int>(head.mHeight)};
      }
      ren_Viewport->SetSize(-1, -1, viewport.width, viewport.height, SHELL_SIZE_USE_EXISTING);

      (void)APP_BindDevice(*device, deviceContext);

      if (deviceContext.GetHeadCount() == 1 && head.mWindowed && OPTIONS_GetInt(kLockFullscreenCursorOptionKey) == 1) {
        APP_LockCursor();
      } else {
        ::ClipCursor(nullptr);
      }
    }

    sDeviceLock = false;
  }

  /**
   * See header. Mirrors `SC_PrimaryAdapter`'s device-context-copy/`sDeviceLock`/`Clear`+`InitContext` idiom above;
   * unlike that command.
   */
  void SC_VerticalSync(
    const fa::vector<fa::string>& args
  )
  {
    scfa::gal::Device* const deviceInstance = scfa::gal::Device::GetInstance();
    CD3DDevice* const device = D3D_GetDevice();
    scfa::gal::DeviceContext deviceContext(*deviceInstance->GetDeviceContext());

    sDeviceLock = true;

    if (args.size() == 2u) {
      deviceContext.mVSync = std::atoi(args[1].c_str()) == 1;
      (void)APP_BindDevice(*device, deviceContext);
    }

    sDeviceLock = false;
  }

  /**
   * See header.
   */
  void SC_ToggleCursorClip(
    const fa::vector<fa::string>& args
  )
  {
    if (args.size() > 2u) {
      return;
    }

    const fa::string* const modeToken = ConCommandArg(args, 1u);
    if (modeToken != nullptr && modeToken->view() == "0") {
      ::ClipCursor(nullptr);
      return;
    }

    scfa::gal::Device* const deviceInstance = scfa::gal::Device::GetInstance();
    if (deviceInstance == nullptr) {
      return;
    }

    scfa::gal::DeviceContext* const deviceContext = deviceInstance->GetDeviceContext();
    if (deviceContext == nullptr || deviceContext->GetHeadCount() != 1) {
      return;
    }

    if (deviceContext->GetHead(0).mWindowed) {
      APP_LockCursor();
    }
  }

  /**
   * See header.
   */
  void SC_SecondaryAdapter(
    const fa::vector<fa::string>& args
  )
  {
    if (args.size() != 2u) {
      return;
    }

    const fa::string* const modeToken = ConCommandArg(args, 1u);
    const bool adapterNotCommandLineOverridden = modeToken != nullptr && modeToken->view() == "true";
    SetupSecondaryAdapterSettings(adapterNotCommandLineOverridden);
  }

  /**
   * @brief SC_PrimaryAdapter's argument for full screen with the present picture size, where that is a space.
   */
  static fa::string ModeOfPicture()
  {
    ScreenExtent picture;
    REN_GetPictureSize(&picture.width, &picture.height);
    const std::string mode =
      picture.Known() ? std::to_string(picture.width) + "," + std::to_string(picture.height) + ",0" : "borderless";
    return fa::string(mode.c_str());
  }

  /**
   * @brief Brings the window, or the full screen, to the display APP_ChosenDisplay names.
   */
  static void MoveToChosenDisplay()
  {
    const int number = APP_ChosenDisplay();
    if (gAppWindowed || number == 0 || sMainWindow == nullptr || !scfa::gal::Device::IsReady()) {
      return;
    }
    const scfa::gal::DeviceContext* const context = scfa::gal::Device::GetInstance()->GetDeviceContext();
    if (context == nullptr || context->GetHeadCount() != 1) {
      return;
    }
    auto* const mainWindow = static_cast<ShellTopLevelWindow*>(sMainWindow);
    platform::window::Handle const platformWindow = mainWindow->GetPlatformWindow();
    if (platform::window::DisplayOfWindow(platformWindow) == platform::window::ResolveDisplay(number)) {
      return;
    }
    if (!context->GetHead(0).mWindowed) {
      platform::window::MoveToDisplay(platformWindow, number);
      return;
    }
    // Full screen: the mode it was asked for, again, on the other display.
    fa::string mode = OPTIONS_GetString("primary_adapter");
    ResolutionTriple parsed{};
    if (!platform::window::ChangesDisplayMode()) {
      mode = ModeOfPicture();
    } else if (
      sAdapterNotCLOverridden == 0 || !(mode.view() == "borderless" || CFG_ParseResolutionTriple(mode.c_str(), &parsed))
    ) {
      mode.assign_owned("borderless");
    }
    fa::vector<fa::string> again;
    again.push_back(fa::string("SC_PrimaryAdapter"));
    again.push_back(mode);
    sTakesUpFullscreen = true;
    SC_PrimaryAdapter(again);
    sTakesUpFullscreen = false;
  }

  namespace
  {
    /**
     * APP_FollowDisplays looks the window's display up again: Display was chosen anew.
     */
    bool sDisplayChosenAnew = true;
  } // namespace

  /**
   * Added in our engine implementation (issue #566): `SC_Display <n>`, what the Display option sets: the display,
   * numbered from 1 (0: the one the window is on), the game goes full screen on.
   */
  void SC_Display(
    const fa::vector<fa::string>& args
  )
  {
    const fa::string* const valueToken = ConCommandArg(args, 1);
    if (args.size() != 2u || valueToken == nullptr) {
      scfa::Logf("SC_Display: display %d", APP_ChosenDisplay());
      return;
    }
    APP_SetChosenDisplay(std::max(0, std::atoi(valueToken->c_str())));
    sDisplayChosenAnew = true;
    SetupPrimaryAdapterSettings();
    if (sWaitingMode.Waits()) {
      sWaitingMode.MoveDisplayLater(); // the space may be opening on another one
      return;
    }
    MoveToChosenDisplay();
  }

  bool APP_BindDevice(
    CD3DDevice& device,
    scfa::gal::DeviceContext& context
  )
  {
    APP_ExpectPicture(context.GetHead(0)); // its interface is laid out while the device is bound
    device.Clear();
    const bool bound = device.InitContext(&context);
    RECT client{};
    (void)::GetClientRect(static_cast<HWND>(context.GetHead(0).mWindow), &client);
    sBoundWindow = {static_cast<int>(client.right), static_cast<int>(client.bottom)};
    APP_MakeScreenSpaces();
    return bound;
  }

  bool APP_DeviceUnbound()
  {
    const CD3DDevice* const device = D3D_GetDevice();
    return device != nullptr && device->RebindFailed();
  }

  bool APP_TakeResolution(
    const ScreenExtent resolution,
    const int refreshHz
  )
  {
    sResolution = resolution;
    sResolutionBy = WhoShows(resolution);
    if (HasFittedResolution()) {
      return false;
    }
    const bool taken = platform::window::SetFullscreenMode(
      sMainWindow->GetPlatformWindow(), resolution.width, resolution.height, refreshHz
    );
    if (!taken && sResolutionBy == scfa::view::ResolutionBy::Display) {
      sResolution = {};
      sResolutionBy = scfa::view::ResolutionBy::Window;
    }
    return taken;
  }

  bool APP_FitsResolution()
  {
    return WhoShows({1, 1}) == scfa::view::ResolutionBy::Fit; // any size
  }

  void APP_AddResolution(
    scfa::view::ScreenChoices& choices,
    scfa::view::ScreenAbilities& can
  )
  {
    // What was taken stands, also when a setting changes until the next time.
    choices.resolution = {sResolution.width, sResolution.height};
    choices.switchesDisplay = sResolutionBy == scfa::view::ResolutionBy::Display;
    can.fitsPicture = HasFittedResolution();
    can.switchesDisplay = platform::window::ChangesDisplayMode();
    if (!can.switchesDisplay) {
      REN_GetPictureSize(&choices.resolution.width, &choices.resolution.height);
    }
  }

  void APP_GiveWayToOtherPrograms()
  {
#if SCFA_PLATFORM_WINDOWS // On Linux the window manager and SDL handle focus loss.
    if (sMainWindow == nullptr || !HasFittedResolution() || platform::window::OwnDialog::IsOpen()) {
      return;
    }
    // A message box of Windows' in front of the game is the game's own too.
    DWORD process = 0;
    (void)::GetWindowThreadProcessId(::GetForegroundWindow(), &process);
    if (process == ::GetCurrentProcessId()) {
      return;
    }
    if (platform::window::ListDisplays().size() == 1) {
      platform::window::Minimize(sMainWindow->GetPlatformWindow());
    }
#endif
  }

  bool APP_FitFullscreenHeadToFrame()
  {
    if (sMainWindow == nullptr || !scfa::gal::Device::IsReady()) {
      return true;
    }
    scfa::gal::DeviceContext* const active = scfa::gal::Device::GetInstance()->GetDeviceContext();
    if (active == nullptr || active->GetHeadCount() != 1 || !active->GetHead(0).mWindowed) {
      return true;
    }
    // The window's own size: the cached client area isn't updated until the full-screen switch's events arrive.
    ShellTopLevelWindow* const mainWindow = static_cast<ShellTopLevelWindow*>(sMainWindow);
    int screenX = 0;
    int screenY = 0;
    int width = 0;
    int height = 0;
    platform::window::GetBounds(mainWindow->GetPlatformWindow(), &screenX, &screenY, &width, &height);
    if (width > 0 && height > 0) {
      mainWindow->SetClientArea(screenX, screenY, width, height);
    }
    if (width <= 0 || height <= 0) {
      return true;
    }
    scfa::gal::DeviceContext context(*active);
    scfa::gal::Head& head = context.GetHead(0);
    SizeFullscreenHead(head, {width, height});
    const auto isTaken = [&head](const scfa::gal::Head& taken) {
      return taken.mFitted == head.mFitted && taken.mWidth == head.mWidth && taken.mHeight == head.mHeight;
    };
    const bool fitsWindow = !head.mFitted || sBoundWindow == ScreenExtent{width, height};
    if (!APP_DeviceUnbound() && fitsWindow && isTaken(active->GetHead(0))) {
      return true;
    }
    CD3DDevice* const device = D3D_GetDevice();
    if (device == nullptr) {
      return false;
    }
    if (ren_Viewport != nullptr) {
      ren_Viewport->SetSize(-1, -1, width, height, SHELL_SIZE_USE_EXISTING);
    }
    const bool wasLocked = sDeviceLock;
    sDeviceLock = true;
    const bool bound = APP_BindDevice(*device, context);
    sDeviceLock = wasLocked;
    const scfa::gal::DeviceContext* const taken = scfa::gal::Device::GetInstance()->GetDeviceContext();
    if (!bound || taken == nullptr || taken->GetHeadCount() < 1 || !isTaken(taken->GetHead(0))) {
      return false;
    }
    scfa::Logf("display: full-screen head follows the frame, %dx%d", width, height);
    return true;
  }

  bool APP_ModeWaits()
  {
    return sWaitingMode.Waits();
  }

  void APP_LeaveModeWaiting(
    const int tries,
    const float milliseconds
  )
  {
    if (sWaitingMode.TryLater(tries)) {
      WIN_SetWakeupTimer(milliseconds);
      return;
    }
    const auto dropped = sWaitingMode.Take();
    if (!dropped) {
      return;
    }
    scfa::Warnf("SC_PrimaryAdapter: the system did not take %s", dropped->mode.c_str());
    const scfa::gal::DeviceContext* const context =
      scfa::gal::Device::IsReady() ? scfa::gal::Device::GetInstance()->GetDeviceContext() : nullptr;
    if (
      dropped->mode != "windowed" && sMainWindow != nullptr && context != nullptr && context->GetHeadCount() == 1 &&
      context->GetHead(0).mWindowed &&
      !platform::window::IsFullscreen(static_cast<ShellTopLevelWindow*>(sMainWindow)->GetPlatformWindow())
    ) {
      WaitWithMode("windowed", true); // the game's own doing, so it is not saved as the player's
    }
  }

  void APP_MoveDisplayIfDue()
  {
    if (sWaitingMode.TakeDisplayMove()) {
      MoveToChosenDisplay();
    }
  }

  void APP_FollowDisplays()
  {
    static platform::window::DisplayListsDue sDue;
    const void* const state = g_UIManager != nullptr ? g_UIManager->mLuaState : nullptr;
    if (state == nullptr) {
      return;
    }
    // Each frame comes here, so the display of the window is looked up only after an event that can change the answer.
    static unsigned sDisplaysSeen = 0u;
    static unsigned sWindowsSeen = 0u;
    static const void* sStateSeen = nullptr;
    const unsigned displays = platform::window::DisplaysVersion();
    const unsigned windows = platform::window::WindowDisplaysVersion();
    if (!sDisplayChosenAnew && displays == sDisplaysSeen && windows == sWindowsSeen && state == sStateSeen) {
      return;
    }
    sDisplayChosenAnew = false;
    sDisplaysSeen = displays;
    sWindowsSeen = windows;
    sStateSeen = state;
    // With Display on Automatic the list is that of the display the window is on, so a move to another one counts too.
    const int followed = sMainWindow != nullptr && APP_ChosenDisplay() == 0
      ? platform::window::DisplayOfWindow(static_cast<ShellTopLevelWindow*>(sMainWindow)->GetPlatformWindow())
      : 0;
    if (!sDue.Take(displays, followed, state)) {
      return;
    }
    scfa::Logf("display: the displays or their modes changed");
    SetupPrimaryAdapterSettings();
    SetupDisplayAndCardSettings(); // logs each display's size and rate
  }

  double APP_DisplayRate()
  {
    if (sMainWindow == nullptr) {
      return 0.0;
    }
    auto* const window = static_cast<ShellTopLevelWindow*>(sMainWindow)->GetPlatformWindow();
    if (const double rate = platform::window::FullscreenModeRate(window); rate > 0.0) {
      return rate;
    }
    return APP_MainDisplay().record.rate;
  }

  void APP_WaitForFullscreenStart(
    const bool refused
  )
  {
    WaitWithMode(ModeOfPicture().c_str(), false, refused);
  }

  void APP_TakeUpWaitingMode()
  {
    sAskedAgain = sWaitingMode.Take();
    if (!sAskedAgain) {
      return;
    }
    fa::vector<fa::string> again;
    again.push_back(fa::string("SC_PrimaryAdapter"));
    again.push_back(fa::string(sAskedAgain->mode.c_str()));
    sTakesUpFullscreen = sAskedAgain->takesUpFullscreen;
    SC_PrimaryAdapter(again);
    sTakesUpFullscreen = false;
    sAskedAgain.reset();
    APP_MoveDisplayIfDue();
  }

  void APP_AskForFullscreen(
    const bool fullscreen
  )
  {
    if (gAppWindowed || !scfa::gal::Device::IsReady() || g_UIManager == nullptr || g_UIManager->mLuaState == nullptr) {
      return;
    }
    const scfa::gal::DeviceContext* const context = scfa::gal::Device::GetInstance()->GetDeviceContext();
    if (context == nullptr || context->GetHeadCount() != 1) {
      return;
    }
    // The choice is the player's: it goes through the options (data/scfa/lua/options/optionslogic.lua), which
    // remember the full-screen mode to come back to and save the new one, unless the command line set the mode.
    const std::string script = std::string("import('/lua/options/optionslogic.lua').ScfaToggleFullscreen(") +
      (fullscreen ? "false" : "true") + ", " + (sAdapterNotCLOverridden != 0 ? "true" : "false") + ")";
    sTakesUpFullscreen = true;
    (void)SCR_LuaDoString(script.c_str(), g_UIManager->mLuaState);
    sTakesUpFullscreen = false;
  }

  void APP_ToggleFullscreen()
  {
    if (sMainWindow == nullptr || !scfa::gal::Device::IsReady()) {
      return;
    }
    const scfa::gal::DeviceContext* const context = scfa::gal::Device::GetInstance()->GetDeviceContext();
    if (context == nullptr || context->GetHeadCount() < 1) {
      return;
    }
    // What the player sees: a space opened by the green button is one before the game's mode has followed it.
    const bool shown = platform::window::ChangesDisplayMode()
      ? static_cast<bool>(context->GetHead(0).mWindowed)
      : platform::window::IsFullscreen(static_cast<ShellTopLevelWindow*>(sMainWindow)->GetPlatformWindow());
    APP_AskForFullscreen(!sWaitingMode.WantsFullscreen(shown));
  }
} // namespace moho

namespace
{
} // namespace

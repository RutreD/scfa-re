// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/app/AppPrivate.h"
#include "moho/app/CScApp.h"
#include "moho/app/FrameSpaces.h"
#include "moho/app/NetworkPanel.h"
#include "moho/render/PerformanceHooks.h"
#include "moho/ui/UiPlacement.h"
#include "moho/render/GeometryDebug.h"
#include "platform/Window.h"

// ---------------------------------------------------------------------------
// WD3DViewport
// ---------------------------------------------------------------------------

BEGIN_EVENT_TABLE(
  moho::WD3DViewport,
  ShellWindow
)
EVT_PAINT(
  moho::WD3DViewport::OnPaint
)
EVT_ERASE_BACKGROUND(
  moho::WD3DViewport::OnEraseBackground
)
END_EVENT_TABLE()

/**
 * Creates the native window over `parent` - the name is the title widened from
 * UTF-8 (scfa::STR_Utf8ToWide) - and starts without a background image.
 */
moho::WD3DViewport::WD3DViewport(
  ShellWindow* const parent,
  const scfa::StrArg title,
  const ShellPoint& position,
  const ShellSize& size
)
  : ShellWindow(parent, -1, kShellDefaultPosition, size, 0, scfa::STR_Utf8ToWide(title).c_str())
  , mBackgroundImage(nullptr)
{
  (void)position;
  InstallWindowHooks();
}

/**
 * Deletes the background image, then ~wxWindow.
 */
moho::WD3DViewport::~WD3DViewport()
{
  delete mBackgroundImage;
}

void moho::WD3DViewport::D3DWindowOnDeviceInit(
  const bool createBatchers
)
{
  (void)createBatchers;
}

void moho::WD3DViewport::D3DWindowOnDeviceRender() {}

void moho::WD3DViewport::D3DWindowOnDeviceExit(
  const bool fullShutdown
)
{
  (void)fullShutdown;
}

void moho::WD3DViewport::RenderPreviewImage(
  const bool forceRegenerate
)
{
  (void)forceRegenerate;
}

std::shared_ptr<moho::ID3DTextureSheet> moho::WD3DViewport::GetPreviewImage()
{
  return {};
}

moho::CD3DPrimBatcher* moho::WD3DViewport::GetPrimBatcher() const
{
  return nullptr;
}

/**
 * SetBrush(wxBLACK_BRUSH), fill the DC's extent, SetBrush(wxNullBrush).
 */
void moho::WD3DViewport::DrawBackgroundImage(
  SHELL_DC& dc
)
{
  int width = 0;
  int height = 0;
  dc.SetBrush(*gShellBlackBrush);
  dc.GetSize(&width, &height);
  dc.DrawRectangle(0, 0, width, height);
  dc.SetBrush(gShellNullBrush);
}

/**
 * Paints the background on WM_ERASEBKGND while there is no device, or while
 * the device asks for it; once it presents, erasing would only flicker.
 */
void moho::WD3DViewport::OnEraseBackground(
  ShellEraseEvent& event
)
{
  CD3DDevice* const device = D3D_GetDevice();
  if (device != nullptr && !device->ShouldDrawViewportBackground()) {
    return;
  }

  DrawBackgroundImage(*event.GetDC());
}

/**
 * The wxPaintDC validates the update region whatever happens next; then the device presents - the background image is
 * no longer needed - or, without one, the background is painted by hand.
 */
void moho::WD3DViewport::OnPaint(
  ShellPaintEvent& event
)
{
  (void)event;
  ShellPaintDC dc(this);

  CD3DDevice* const device = D3D_GetDevice();
  if (scfa::gal::Device::IsReady() && device != nullptr) {
    ShellBitmap* const image = mBackgroundImage;
    mBackgroundImage = nullptr;
    delete image;
    device->Paint();
    return;
  }

  DrawBackgroundImage(dc);
}

void moho::WD3DViewport::PaintWithoutMessage()
{
  ShellBitmap* const image = mBackgroundImage;
  mBackgroundImage = nullptr;
  delete image;
  D3D_GetDevice()->Paint();
}

namespace
{
  /**
   * The window system asks for the cursor over the client area (WindowSdlWindows.cpp passes WM_SETCURSOR with HTCLIENT
   * here): with d3d_WindowsCursor the device shows its own cursor once its pixels are ready.
   */
  bool ViewportCursorRequest(
    platform::window::Handle const window
  )
  {
    (void)window;
    moho::CD3DDevice* const device = moho::D3D_GetDevice();
    if (device == nullptr) {
      return false;
    }
    if (moho::d3d_WindowsCursor) {
      if (device->IsCursorPixelSourceReady()) {
        moho::D3D_InitCursor();
        (void)device->ShowCursor(device->IsCursorShowing());
        return true;
      }
      return false;
    }
    if (device->IsCursorPixelSourceReady() || !device->IsCursorShowing()) {
      ::SetCursor(nullptr);
      moho::D3D_InitCursor();
      (void)device->ShowCursor(device->IsCursorShowing());
      return true;
    }
    return false;
  }

  /**
   * The window procedure's mouse messages, for the network panel (NetworkPanel.h).
   */
  [[nodiscard]] unsigned MouseMessageOf(
    const platform::window::Event& event
  )
  {
    using platform::window::EventType;
    const bool doubleClick = event.clicks >= 2;
    switch (event.type) {
    case EventType::MouseMove:
      return WM_MOUSEMOVE;
    case EventType::MouseWheel:
      return WM_MOUSEWHEEL;
    case EventType::MouseDown:
      switch (event.button) {
      case platform::window::kButtonLeft:
        return doubleClick ? WM_LBUTTONDBLCLK : WM_LBUTTONDOWN;
      case platform::window::kButtonMiddle:
        return doubleClick ? WM_MBUTTONDBLCLK : WM_MBUTTONDOWN;
      case platform::window::kButtonRight:
        return doubleClick ? WM_RBUTTONDBLCLK : WM_RBUTTONDOWN;
      default:
        return 0;
      }
    case EventType::MouseUp:
      switch (event.button) {
      case platform::window::kButtonLeft:
        return WM_LBUTTONUP;
      case platform::window::kButtonMiddle:
        return WM_MBUTTONUP;
      case platform::window::kButtonRight:
        return WM_RBUTTONUP;
      default:
        return 0;
      }
    default:
      return 0;
    }
  }

  /**
   * The game window's events: the main frame's, or its native child's, the viewport on Windows, where the window system
   * names the child for the mouse over it (and, since the frame hands it on, for the wheel).
   */
  [[nodiscard]] bool IsGameWindowEvent(
    const platform::window::Event& event
  )
  {
    if (moho::sMainWindow == nullptr || event.window == nullptr) {
      return false;
    }
    if (event.window == moho::sMainWindow->GetPlatformWindow()) {
      return true;
    }
    for (const ShellWindow* const child : moho::sMainWindow->GetChildren()) {
      if (child->IsNativeChild() && child->GetPlatformWindow() == event.window) {
        return true;
      }
    }
    return false;
  }

  /**
   * The rest of WD3DViewport::MSWWindowProc: what the game window's events meet
   * before the UI does.
   */
  bool ViewportEventFilter(
    platform::window::Event& event
  )
  {
    using platform::window::EventType;
    if (!IsGameWindowEvent(event)) {
      return false;
    }

    // Added in our engine implementation (issue #879): from here on a place counts in the picture's pixels.
    if (!moho::APP_MouseToPicture(event)) {
      return true;
    }

    // Added in our engine implementation (issue #322): Ctrl+Shift+F11 flips the network
    // panel, here so it works in the lobby, in a game and in fullscreen without the Lua key
    // map. F11 alone is FAF's connectivity screen. Only the first press of a held key
    // counts.
    if (
      event.type == EventType::KeyDown && event.virtualKey == VK_F11 && !event.repeat &&
      (event.modifiers & platform::window::kModifierControl) != 0 &&
      (event.modifiers & platform::window::kModifierShift) != 0
    ) {
      moho::NETPANEL_Toggle();
      return true;
    }

    // Added in our engine implementation (ren_GeometryDebug): Ctrl+Shift+F10 flips the geometry debug view, here for
    // the reason the network panel's key is. The first press of a held key.
    if (
      event.type == EventType::KeyDown && event.virtualKey == VK_F10 && !event.repeat &&
      (event.modifiers & platform::window::kModifierControl) != 0 &&
      (event.modifiers & platform::window::kModifierShift) != 0
    ) {
      moho::geomdebug::Toggle();
      return true;
    }

    // Added in our engine implementation: Shift+F11 opens the performance panel on the tab Network; FAF's key
    // maps leave it free (F11 is its connectivity screen, Alt+F11 its frame stats).
    if (
      event.type == EventType::KeyDown && event.virtualKey == VK_F11 && !event.repeat &&
      (event.modifiers & platform::window::kModifierShift) != 0 &&
      (event.modifiers & (platform::window::kModifierControl | platform::window::kModifierAlt)) == 0
    ) {
      moho::perfpanel::ToggleNetwork();
      return true;
    }

    // Added in our engine implementation (issue #566): Alt+Enter goes between a window and full screen, as in
    // most games; on every renderer and system, so a player who chose Windowed can always get back. The first
    // press of a held key.
    if (
      event.type == EventType::KeyDown && event.virtualKey == VK_RETURN && !event.repeat &&
      (event.modifiers & platform::window::kModifierAlt) != 0 &&
      (event.modifiers & (platform::window::kModifierControl | platform::window::kModifierShift)) == 0
    ) {
      moho::APP_ToggleFullscreen();
      return true;
    }

    // Added in our engine implementation (issue #322): presses on the open network panel go
    // to the panel, with the release that ends them; the game never sees them. Moves still
    // reach the game.
    if (const unsigned message = MouseMessageOf(event); message != 0) {
      // Both panels know their places as they were drawn: with the interface, in the window's pixels (issue #1113).
      const float drawn = moho::UI_PictureEnlargement();
      const float x = static_cast<float>(event.x) * drawn;
      const float y = static_cast<float>(event.y) * drawn;
      // Added in our engine implementation (ren_PerformancePanel): its tabs and its keys, and nothing else of it.
      if (moho::perfpanel::OnMouse(message, x, y)) {
        return true;
      }
      return moho::NETPANEL_OnMouse(
        platform::window::NativeHandle(event.window), message, static_cast<int>(x), static_cast<int>(y), event.wheel
      );
    }
    return false;
  }
} // namespace

void moho::WD3DViewport::InstallWindowHooks()
{
  platform::window::SetCursorRequestHandler(&ViewportCursorRequest);
  platform::window::SetEventFilter(&ViewportEventFilter);
}

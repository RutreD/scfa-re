// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/render/InterfaceInWindow.h"

#include <memory>

#include "moho/console/CConCommand.h"
#include "moho/render/d3d/CD3DDevice.h"
#include "moho/render/d3d/CD3DPrimBatcher.h"
#include "moho/render/font/MsdfTextGpuRenderer.h"
#include "moho/ui/UiPlacement.h"
#include "scfa/gal/Device.hpp"
#include "scfa/gal/DeviceContext.hpp"
#include "scfa/gal/RenderTarget.hpp"
#include "scfa/gal/RenderTargetContext.hpp"
#include "scfa/view/ScreenSpaces.h"

namespace moho
{
  namespace
  {
    bool ren_InterfaceInWindow = true;
    TConVar<bool> gTConVar_ren_InterfaceInWindow(
      "ren_InterfaceInWindow",
      "In full screen at a resolution other than the display's: draw the interface in the display's own pixels, after "
      "the picture was fitted into the window (1, the default), or as a part of the picture (0).",
      &ren_InterfaceInWindow
    );
  } // namespace

  InterfaceInWindow::InterfaceInWindow(
    const int head
  )
  {
    if (!ren_InterfaceInWindow || head != 0 || !scfa::gal::Device::IsReady()) {
      return;
    }
    scfa::gal::Device* const device = scfa::gal::Device::GetInstance();
    const scfa::gal::Head& picture = device->GetDeviceContext()->GetHead(0U);
    if (!picture.mFitted) {
      return;
    }
    MSDF_FlushPendingText();
    const std::shared_ptr<scfa::gal::RenderTarget> window = device->FitHead(0U);
    if (window == nullptr) {
      return;
    }
    const scfa::gal::RenderTargetContext& image = *window->GetContext();
    const scfa::view::ScreenSpaces spaces(
      {static_cast<int>(image.width_), static_cast<int>(image.height_)},
      {static_cast<int>(picture.mWidth), static_cast<int>(picture.mHeight)}
    );
    const scfa::view::Area area = spaces.PictureArea();
    mActive = true;
    mCorner = {area.x, area.y};
    mSize = {area.width, area.height};
    mWindow = {spaces.Window().width, spaces.Window().height};
    D3D_ShowHeadInWindow(window, mSize);
    UI_CountInWindow(true);
  }

  InterfaceInWindow::~InterfaceInWindow()
  {
    if (!mActive) {
      return;
    }
    MSDF_FlushPendingText();
    UI_CountInWindow(false);
    D3D_ShowHeadInWindow(nullptr, {0, 0});
  }

  bool REN_DrawsInterfaceInWindow() noexcept
  {
    return ren_InterfaceInWindow;
  }
} // namespace moho

// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>

#include "platform/shell/Shell.h"

#include "platform/shell/event.h"
#include "platform/shell/window.h"

#include <memory>
#include "scfa/core/containers/String.h"

class ShellBitmap;
class SHELL_DC;

namespace moho
{
  class CD3DPrimBatcher;
  class ID3DTextureSheet;

  /**
   * The wx window the D3D device presents into.
   *
   * Its own `MSWWindowProc` and the `GetEventTable` DECLARE_EVENT_TABLE emits.
   * It adds one member to wxWindow.
   */
  class WD3DViewport : public ShellWindow
  {
  public:
    /**
     * Creates the native window: `wxWindow(parent, -1, wxDefaultPosition, size, 0, name)`, the name being `title`
     * widened from UTF-8. The position argument is not used.
     */
    WD3DViewport(ShellWindow* parent, scfa::StrArg title, const ShellPoint& position, const ShellSize& size);

    /**
     * Deletes the background image, if any, then runs `wxWindow::~wxWindow`.
     * The scalar deleting destructor is the compiler's.
     */
    ~WD3DViewport() override;

    /**
     * Nothing. Slot 131: `CD3DDevice::SetRenViewport` and `InitContext` call
     * it after the device (re)binds this window.
     */
    virtual void D3DWindowOnDeviceInit(bool createBatchers);

    /**
     * Nothing. Slot 132: `CD3DDevice::Paint` calls it once per presented frame.
     */
    virtual void D3DWindowOnDeviceRender();

    /**
     * Nothing. Slot 133: `CD3DDevice::InitContext` and `Destroy` call it
     * before the device releases its resources.
     */
    virtual void D3DWindowOnDeviceExit(bool fullShutdown);

    /**
     * Does nothing.
     */
    virtual void RenderPreviewImage(bool forceRegenerate);

    /**
     * Returns an empty sheet. Slot 135.
     */
    virtual std::shared_ptr<ID3DTextureSheet> GetPreviewImage();

    /**
     * Returns null. Slot 136.
     */
    virtual CD3DPrimBatcher* GetPrimBatcher() const;

    /**
     * The side mouse buttons arrive as key presses from the window system
     * itself.
     */
    static void InstallWindowHooks();

    /**
     * Opens a wxPaintDC - which validates the update region - and then either lets the D3D device present, dropping the
     * background image, or paints the background itself while there is no device yet.
     */
    void OnPaint(ShellPaintEvent& event);

    /**
     * Added in our engine implementation (`ren_DirectPaint`): what OnPaint does once the device is ready, with no
     * message and no PaintDC. Only for a frame the device asked for, as nothing validates the update region here.
     */
    void PaintWithoutMessage();

    /**
     * Paints the background on WM_ERASEBKGND until the device is presenting;
     * after that, erasing underneath it would only flicker.
     */
    void OnEraseBackground(ShellEraseEvent& event);

  private:
    /**
     * Fills the DC's extent with wxBLACK_BRUSH, then selects wxNullBrush back.
     * The body never touches `this`.
     */
    void DrawBackgroundImage(SHELL_DC& dc);

  public:
    /**
     * Owned: the destructor deletes it, and OnPaint deletes and clears
     * it once the device is presenting (load, store 0, then the virtual
     * deleting destructor - slot 1, which makes it a Object).
     */
    ShellBitmap* mBackgroundImage;

    DECLARE_EVENT_TABLE()
  };
} // namespace moho

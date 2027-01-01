// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include <memory>
#include "scfa/gal/CursorContext.hpp"
#include "moho/render/d3d/CD3DDeviceResources.h"
#include "moho/unit/Broadcaster.h"
#include "moho/math/IVector2.h"

struct tagRECT;
using RECT = tagRECT;

namespace scfa::gal
{
  class Device;
  class DeviceContext;
  class RenderTarget;
  class TextureContext;
} // namespace scfa::gal

namespace moho
{
  class CD3DDepthStencil;
  class CD3DRenderTarget;
  struct SD3DDeviceEvent;
  struct SD3DIndexRange;
  struct SD3DVertexRange;
  class CD3DDynamicTextureSheet;
  class CD3DEffect;
  class ID3DDeviceResources;
  class ID3DDepthStencil;
  class ID3DIndexSheet;
  class ID3DRenderTarget;
  class ID3DTextureSheet;
  class ID3DVertexSheet;
  class WRenViewport;

  /**
   * Carries one indexed draw view over a vertex-sheet source lane.
   */
  struct SD3DVertexRange
  {
    ID3DVertexSheet* sheet = nullptr;
    std::int32_t baseVertex = 0;  // D3D BaseVertexIndex
    std::int32_t startVertex = 0; // D3D MinIndex (first referenced vertex)
    std::int32_t endVertex = -1;  // last referenced vertex; NumVertices = end - start + 1
  };

  /**
   * Carries one indexed draw view over an index-sheet source lane.
   */
  struct SD3DIndexRange
  {
    ID3DIndexSheet* sheet = nullptr;
    std::int32_t startIndex = 0;
    std::int32_t indexCount = 0;
  };

  class CD3DDevice : public Broadcaster<const SD3DDeviceEvent&>
  {
  public:
    /**
     * What the device has to draw with.
     */
    enum class Readiness : std::uint8_t
    {
      None,   // no viewport was bound yet, or the device is gone
      Ready,  // its targets and resources are made
      Failed, // the last rebind failed: nothing is drawn before one succeeds, and each frame tries once
    };

    /**
     * Initializes the device's state bytes and embedded resource owner: cursor shown and viewport background drawn by
     * default, software-VP and direct-debug copied from the command-line overrides.
     */
    CD3DDevice();
    /**
     * Owns the deleting-destructor entrypoint for the D3D device wrapper.
     */
    virtual ~CD3DDevice();

    /**
     * Returns the active gal device, or null before one exists. It returned the D3D9 backend type, but the body is
     * `Device::GetInstance()` whichever backend is active, and every caller uses only gal::Device slots.
     */
    virtual scfa::gal::Device* GetGalDevice();

    /**
     * Binds the active render viewport, rebuilds per-head writer locks and default output wrappers from backend output
     * contexts, refreshes fidelity-support lanes, initializes device resources.
     */
    virtual void SetRenViewport(WRenViewport* viewport);

    /**
     * Returns the active render viewport object.
     */
    virtual WRenViewport* GetViewport();

    /**
     * Refreshes device-facing state after viewport/effect changes.
     */
    virtual bool Refresh();

    /**
     * unsigned int
     *
     * Returns one head width from the active GAL device context.
     */
    virtual int GetHeadWidth(unsigned int headIndex);

    /**
     * unsigned int
     *
     * Returns one head height from the active GAL device context.
     */
    virtual int GetHeadHeight(unsigned int headIndex);

    /**
     * Writes one `(width,height)` pair into caller-provided output vector.
     */
    virtual moho::math::Vector2i* GetSize(moho::math::Vector2i* outSize, int headIndex);

    /**
     * int
     *
     * Returns one head aspect ratio as `headWidth / headHeight`.
     */
    virtual double GetAspectRatio(int headIndex);

    /**
     * int,int,boost::shared_ptr<moho::ID3DTextureSheet> Updates cursor hotspot/source state and forwards one
     * cursor-context payload to the active GAL backend.
     */
    virtual bool
    SetCursor(int hotspotX, int hotspotY, std::shared_ptr<ID3DTextureSheet> cursorTexture, float enlargement);

    /**
     * bool
     *
     * Shows or hides cursor through backend dispatch and updates local cursor state.
     */
    virtual int ShowCursor(bool show);

    /**
     * Reads current viewport position/size/depth range from the active GAL device.
     */
    virtual void GetView(moho::math::Vector2i* outPos, moho::math::Vector2i* outSize, float* outMinZ, float* outMaxZ);

    /**
     * Applies one viewport payload to the active GAL device.
     */
    virtual void SetViewport(moho::math::Vector2i* pos, moho::math::Vector2i* size, float minZ, float maxZ);

    /**
     * Returns the device's embedded resource owner.
     */
    virtual ID3DDeviceResources* GetResources();

    /**
     * boost::shared_ptr<moho::CD3DDynamicTextureSheet> &,boost::shared_ptr<moho::ID3DTextureSheet>,int,bool (the
     * by-value source arrives as its two words and is released by the callee) Creates one dynamic texture sheet from.
     */
    virtual std::shared_ptr<CD3DDynamicTextureSheet>& CreateDynamicTextureSheetFromSource(
      std::shared_ptr<CD3DDynamicTextureSheet>& outSheet,
      std::shared_ptr<ID3DTextureSheet> sourceTextureSheet,
      int format,
      bool archiveMode
    );

    /**
     * Binds one vertex/index sheet pair, iterates active effect passes, and
     * submits one indexed draw context with zero start/base offsets.
     */
    virtual bool
    DrawIndexedSheetPrimitive(ID3DVertexSheet* vertexSheet, ID3DIndexSheet* indexSheet, std::int32_t* primitiveType);

    /**
     * Submits one indexed triangle-list draw from caller-provided vertex/index
     * sheet views.
     */
    virtual bool DrawTriangleList(
      const SD3DVertexRange* vertexSheetView,
      const SD3DIndexRange* indexSheetView,
      std::int32_t* primitiveType
    );

    /**
     * Submits one non-indexed primitive draw from caller-provided vertex-sheet
     * view.
     */
    virtual bool DrawPrimitiveList(const SD3DVertexRange* vertexSheetView, std::int32_t* primitiveType);

    /**
     * bool,bool
     *
     * Forwards two color-write toggles into the active GAL backend lane.
     */
    virtual void SetColorWriteState(bool colorWrite0, bool colorWrite1);

    /**
     * Selects one active effect object for subsequent draw dispatch.
     */
    virtual bool SetCurEffect(CD3DEffect* effect);

    /**
     * Selects one effect file by symbolic name.
     */
    virtual bool SelectFxFile(const char* fxFileName);

    /**
     * Selects one technique from the active effect.
     */
    virtual bool SelectTechnique(const char* techniqueName);

    /**
     * Returns the currently selected effect pointer from runtime state.
     */
    virtual CD3DEffect* GetCurEffect();

    /**
     * boost::shared_ptr<moho::ID3DRenderTarget> &,int
     *
     * Copies one retained render-target writer lock from indexed device storage.
     */
    virtual std::shared_ptr<ID3DRenderTarget>& GetWriterLock1(std::shared_ptr<ID3DRenderTarget>& outLock, int index);

    /**
     * boost::shared_ptr<moho::ID3DDepthStencil> &,int
     *
     * Copies one retained depth-stencil writer lock from indexed device storage.
     */
    virtual std::shared_ptr<ID3DDepthStencil>& GetWriterLock2(std::shared_ptr<ID3DDepthStencil>& outLock, int index);

    /**
     * boost::shared_ptr<void> &
     *
     * Copies one retained generic shared handle from device runtime state lane #1.
     */
    virtual std::shared_ptr<void>& Func16(std::shared_ptr<void>& outHandle);

    /**
     * boost::shared_ptr<void> &
     *
     * Copies one retained generic shared handle from device runtime state lane #2.
     */
    virtual std::shared_ptr<void>& Func17(std::shared_ptr<void>& outHandle);

    /**
     * Copies the device's own render-target wrapper handle, the
     * `CD3DRenderTarget` that `SetRenViewport` allocates.
     */
    virtual std::shared_ptr<CD3DRenderTarget>& GetRenderTarget(std::shared_ptr<CD3DRenderTarget>& outTarget);

    /**
     * boost::shared_ptr<moho::CD3DDepthStencil> &
     *
     * Copies the active depth-stencil shared handle from device state.
     */
    virtual std::shared_ptr<CD3DDepthStencil>& GetDepthStencil(std::shared_ptr<CD3DDepthStencil>& outDepthStencil);

    /**
     * Binds output/depth targets, clears target lane, and begins one backend scene.
     */
    virtual void BeginScene1(
      ID3DRenderTarget* renderTarget,
      ID3DDepthStencil* depthStencil,
      bool clear,
      int color,
      float zValue,
      int stencil
    );

    /**
     * int,bool,int,float,int
     *
     * Acquires indexed writer locks and dispatches `BeginScene1`.
     */
    virtual void BeginScene2(int index, bool clear, int color, float zValue, int stencil);

    /**
     * Begins one backend scene only when scene state is not active.
     */
    virtual void BeginScene();

    /**
     * Applies output/depth target bindings and clears backend state with one payload.
     */
    virtual void SetRenderTarget1(
      ID3DRenderTarget* renderTarget,
      ID3DDepthStencil* depthStencil,
      bool clear,
      int color,
      float zValue,
      int stencil
    );

    /**
     * int,bool,int,float,int
     *
     * Acquires indexed writer locks and dispatches `SetRenderTarget1`.
     */
    virtual void SetRenderTarget2(int index, bool clear, int color, float zValue, int stencil);

    /**
     * Ends active backend scene and clears local scene-active state.
     */
    virtual void EndScene();
    /**
     * Lazily binds render stat lanes and resets their counters.
     */
    virtual int InitRenderEngineStats();

    /**
     * unsigned int,bool
     *
     * Adds primitive-count stats, with optional unit-primitive lane update.
     */
    virtual int AddPrimStats(unsigned int amount, bool unitPrimitive);

    /**
     * unsigned int,bool
     *
     * Adds vertex-count stats, with optional unit-vertex lane update.
     */
    virtual int AddVertexStats(unsigned int amount, bool unitVertex);

    /**
     * unsigned int
     *
     * Adds one quad-batch count delta to render stats.
     */
    virtual int AddQuadBatchCount(unsigned int amount);

    /**
     * unsigned int
     *
     * Adds one text-batch count delta to render stats.
     */
    virtual int AddTextBatchStats(unsigned int amount);

    /**
     * int sampleCount
     *
     * Applies one anti-aliasing sample-count override to the active device path.
     */
    virtual void SetAntiAliasingSamples(int sampleCount);

    /**
     * Initializes this device by forwarding the active GAL device context to
     * the virtual `InitContext` lane.
     */
    virtual void Init();

    /**
     * Rebinds one GAL device-context payload and rebuilds head/render-target state. A `scfa::gal::Error` during the
     * rebind (e.g. a failed device reset) is logged and reported as false.
     */
    virtual bool InitContext(scfa::gal::DeviceContext* context);

    /**
     * Whether the last rebind failed. `Paint` tries again, and it ends with the one that succeeds.
     */
    [[nodiscard]] bool RebindFailed() const noexcept
    {
      return mReadiness == Readiness::Failed;
    }

    /**
     * Whether new textures can be made: neither lost, as `Paint` last found it, nor waiting for a rebind.
     */
    [[nodiscard]] bool TakesTextures() const noexcept
    {
      return mReadiness == Readiness::Ready && !mLost;
    }

    /**
     * The rebind of `InitContext`. A failure is thrown, and leaves the device `Readiness::Failed`.
     */
    void RebindContext(scfa::gal::DeviceContext& context);

    /**
     * Added in our engine implementation (issue #1413): a rebind takes the images of a picture that waits to be shown.
     */
    static void LosePicture();

    /**
     * Tears down current device-bound resources and cursor/output state.
     */
    virtual void Destroy();

    /**
     * Returns the active backend render-thread identifier.
     */
    virtual int GetCurThreadId();

    /**
     * Forwards sheet handles to `UpdateSurface` with default whole-surface rectangles.
     */
    virtual void UpdateSurface2(CD3DDynamicTextureSheet** sourceSheet, CD3DDynamicTextureSheet** destinationSheet);

    /**
     * Copies one source texture sheet surface region into destination texture sheet.
     */
    virtual void UpdateSurface(
      ID3DTextureSheet* sourceSheet,
      ID3DTextureSheet* destinationSheet,
      const RECT* sourceRect,
      const RECT* destinationRect
    );

    /**
     * Dereferences render-target pointer lanes and forwards to `SetViewRect`
     * with default whole-surface rectangles.
     */
    virtual void SetViewRect2(ID3DRenderTarget** sourceRenderTarget, ID3DRenderTarget** destinationRenderTarget);

    /**
     * Copies one source render-target rectangle into one destination
     * render-target rectangle via backend `StretchRect`.
     */
    virtual void SetViewRect(
      ID3DRenderTarget* sourceRenderTarget,
      ID3DRenderTarget* destinationRenderTarget,
      const RECT* sourceRect,
      const RECT* destinationRect
    );

    /**
     * Dereferences source/destination lanes and forwards to
     * `SetViewRenderTarget`.
     */
    virtual void
    SetViewRenderTarget2(ID3DRenderTarget** sourceRenderTarget, ID3DTextureSheet** destinationTextureSheet);

    /**
     * Copies one source render-target surface into one destination texture-sheet
     * via backend `CreateRenderTarget`.
     */
    virtual void SetViewRenderTarget(ID3DRenderTarget* sourceRenderTarget, ID3DTextureSheet* destinationTextureSheet);

    /**
     * Stores one clear-enable state byte on the device object.
     */
    virtual bool Clear2(bool clear);

    /**
     * Clears the active render target with opaque black between an
     * explicit backend scene begin/end.
     */
    virtual void Clear();

    /**
     * Presents one frame and dispatches clear/render callback lanes for the active viewport path. A `scfa::gal::Error`
     * from the cooperative-level check, reset.
     */
    void Paint();

    /**
     * Added in our engine implementation (issue #1413): the main loop's frame starts (D3D_BeginFrame). `draws`: with a
     * picture to be drawn. When that can't begin, this frame's Paint is left out: one try a frame.
     */
    void BeginFrame(bool draws);

    /**
     * Added in our engine implementation (issue #1413): the first half of Paint, which the main loop calls before it
     * takes the messages. `showKept`: a picture is drawn in this frame, so the last one is shown now.
     *
     * @return False when nothing can be drawn.
     */
    bool BeginPicture(bool showKept);

    [[nodiscard]] bool IsCursorPixelSourceReady() const;
    [[nodiscard]] bool IsCursorShowing() const;
    [[nodiscard]] bool ShouldDrawViewportBackground() const;

    /**
     * Drops one head's retained render-target and depth-stencil writer-lock wrappers, resetting their retained surfaces
     * first (then the handle released).
     */
    void ReleaseHeadWriterLocks(std::size_t headIndex);

    /**
     * FAF instrumentation - not a function; non-virtual, so the vtable and layout are unchanged.
     */
    void PublishDrawStatistics();

  public:
    /**
     * Whether `Paint` should clear instead of rendering the viewport.
     */
    std::uint8_t mClearEnabled;
    /**
     * What the last context bind (`SetRenViewport`/`InitContext`) left.
     */
    Readiness mReadiness;
    bool mFrameFailed = false; ///< BeginFrame could not begin this frame's picture
    /**
     * Whether the last `Paint` found the device lost.
     */
    bool mLost = false;
    /**
     * The viewport bound by `SetRenViewport`; `Paint` renders through it.
     */
    WRenViewport* mViewport;
    /**
     * Last state handed to `ShowCursor`.
     */
    std::uint8_t mShowingCursor;
    /**
     * Cleared by `SetRenViewport` once a real viewport owns the background.
     */
    std::uint8_t mDrawViewportBackground;
    /**
     * Copy of `d3d_ForceSoftwareVP || d3d_ForceDirect3DDebugEnabled`.
     */
    std::uint8_t mSoftwareVP;
    /**
     * Copy of `d3d_ForceDirect3DDebugEnabled`.
     */
    std::uint8_t mDirectDebug;
    /**
     * Guard so `BeginScene`/`EndScene` run at most once per scene.
     */
    std::uint8_t mSceneStarted;
    CD3DDeviceResources mResources;
    /**
     * Render-target writer locks, one per head (`GetWriterLock1`).
     */
    std::shared_ptr<ID3DRenderTarget> mRenderTargetLocks[2];
    /**
     * Depth-stencil writer locks, one per head (`GetWriterLock2`).
     */
    std::shared_ptr<ID3DDepthStencil> mDepthStencilLocks[2];
    /**
     * Retained generic handle lanes mirrored by `Func16`/`Func17`.
     */
    std::shared_ptr<void> mWriterLockContext1;
    std::shared_ptr<void> mWriterLockContext2;
    /**
     * The device's own default render target/depth stencil (`SetRenViewport`).
     */
    std::shared_ptr<CD3DRenderTarget> mRenderTarget;
    std::shared_ptr<CD3DDepthStencil> mDepthStencil;
    /**
     * Effect selected by `SetCurEffect`; null-checks gate technique passes.
     */
    CD3DEffect* mCurEffect;
    /**
     * Hotspot + texture of the hardware cursor (`SetCursor`/`InitContext`).
     */
    scfa::gal::CursorContext mCursorContext;
  };

  /**
   * Tears down D3D singleton lanes (index sheets + world particles) and calls
   * device destroy on the global D3D device.
   */
  void D3D_Exit();

  /**
   * Re-applies the hardware cursor on the active gal device, when there is one.
   */
  void D3D_InitCursor();

  /**
   * Returns the global D3D device owner used by startup/render paths.
   */
  CD3DDevice* D3D_GetDevice();

  /**
   * Added in our engine implementation: `ren_DirectPaint`. CD3DDevice::Refresh invalidates the window and the frame
   * draws in the WM_PAINT that follows: the window library's event tables, BeginPaint, EndPaint and a window DC, 6 %
   * of an uncapped frame and none of it used by a device that draws through a swap chain. With this on, Refresh only
   * marks the frame and the main loop draws it where the message would have come. Paint messages from Windows (a
   * window uncovered, a capture tool) still go through OnPaint.
   */
  extern bool ren_DirectPaint;

  /**
   * A frame is waiting for D3D_RunDirectPaint, so the main loop must not wait for messages.
   */
  [[nodiscard]] bool D3D_IsDirectPaintPending() noexcept;

  /**
   * Draws the frame Refresh marked, if any. Returns whether it did.
   */
  bool D3D_RunDirectPaint();

  /**
   * Added in our engine implementation (issue #1113): from here on head 0 is `image`, of which `size` pixels are drawn
   * on: its target, and the size that GetHeadWidth and GetHeadHeight answer. Null: the head's own again. Only
   * InterfaceInWindow calls it.
   */
  void D3D_ShowHeadInWindow(std::shared_ptr<scfa::gal::RenderTarget> image, math::Vector2i size);

  /**
   * Added in our engine implementation (issue #1413): a frame's start when a picture is to be drawn. Shows the one that
   * a match kept, then waits, with vertical sync, until the next can go to the display without a detour through a
   * queue. Right before the messages, so that the next picture shows where the mouse is then.
   */
  void D3D_BeginFrame();

  /**
   * Added in our engine implementation (issue #1413): whether a picture was drawn since the last call.
   */
  [[nodiscard]] bool D3D_TakePainted() noexcept;

  /**
   * Enumerates and registers runtime font files for D3D text rendering.
   */
  void REN_Init();

  /**
   * int gameTick, float simDeltaSeconds, float frameSeconds Updates render timing globals and publishes `Frame_Time` /
   * `Frame_FPS` stat counters.
   */
  void REN_Frame(int gameTick, float simDeltaSeconds, float frameSeconds);

  /**
   * Returns the last render-frame sim delta published by `REN_Frame`.
   */
  [[nodiscard]] float REN_GetSimDeltaSeconds();

  /**
   * Returns the exponentially smoothed frame time `REN_Frame` maintains
   * (`sWeightedFrameRate * 0.9f + frameSeconds * 0.1f`).
   */
  [[nodiscard]] float REN_GetWeightedFrameSeconds();

  /**
   * Returns the current render-frame game tick published by `REN_Frame`.
   */
  [[nodiscard]] int REN_GetGameTick();
} // namespace moho

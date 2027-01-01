// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include <memory>
#include "legacy/containers/Vector.h"
#include "moho/mesh/MeshThumbnailRenderer.h"
#include "moho/misc/CountedObject.h"
#include "moho/render/BoundaryRenderer.h"
#include "moho/render/CRenFrame.h"
#include "moho/render/Clutter.h"
#include "moho/render/MapImager.h"
#include "moho/render/RangeRenderer.h"
#include "moho/render/Shadow.h"
#include "moho/render/Silhouette.h"
#include "moho/render/VisionRenderer.h"
#include "moho/render/d3d/CD3DFont.h"
#include "moho/render/d3d/WD3DViewport.h"
#include "moho/sim/CDebugCanvas.h"
#include "moho/math/Vector2.h"

class ShellMouseEvent;

namespace moho
{
  /**
   * Added in our engine implementation: when set, the viewport leaves the keyboard focus where it is as the mouse
   * leaves it, instead of giving it to the second head's window (OnMouseLeave). The map editor sets it while it
   * draws the view into its panels' window, the second head: the real cursor is then never over the viewport's
   * own window, so the game saw the mouse leave all the time and the keys went to the panels.
   */
  extern bool gViewportLeaveKeepsFocus;

  /**
   * Added in our engine implementation: called at the start of each head's frame, right after the mesh thumbnails
   * render and before the head's own target is bound again (so it may render into targets of its own).
   */
  extern void (*gViewportBeforeFrame)(int head);

  class IRenderWorldView;
  /**
   * Added in our engine implementation: when set, the viewport draws this one of its world views and skips the others
   * (they stay registered). The map editor sets it to its own view while a play runs behind it, so the editor's map
   * shows and the session's world views wait. Null in the game.
   */
  extern IRenderWorldView* gViewportOnlyView;

  class CD3DDepthStencil;
  class CD3DDynamicTextureSheet;
  class CD3DPrimBatcher;
  class CD3DRenderTarget;
  class CD3DTextureBatcher;
  class CWldMap;
  class CWldSession;
  class ID3DRenderTarget;
  class ID3DTextureSheet;
  class IRenderWorldView;
  class IWldTerrainRes;
  class TerrainCommon;
  struct GeomCamera3;

  /**
   * One head's bloom post-process: two half-size targets the blur ping-pongs
   * between and the two frame quads that draw into them.
   *
   * Constructed and destroyed as the `WRenViewport::mBloomRenderers[2]` array
   * (stride 0xAC).
   */
  class CBloomRenderer
  {
  public:
    /**
     * Default-constructs the targets and frames, then zeroes the extent and
     * head - in the body, after the members, as the stores run.
     */
    CBloomRenderer();

    /**
     * `ResetRenderTargets()`, then the members go in reverse order.
     */
    ~CBloomRenderer();

    /**
     * Binds this renderer to `head`: caches half the head's extent, creates the two half-size targets, and lays out
     * both frame quads - the composite pass at half size, the extract pass at the full head size.
     */
    int Init(int head);

    /**
     * Destroys both frames' vertex sheets and drops both targets.
     */
    void ResetRenderTargets() noexcept;

    /**
     * Copies the glowing part of the head's back buffer into the extract target, blurs it `ren_BloomBlurCount` times
     * between the two targets, and adds the result back onto the back buffer. `room` above 0: the result fills at most
     * that share of the room left up to white. `leaveOnto`: the result stays in the first target and is not added
     * (ren_BloomLean 2: the wide glow's last pass adds it).
     */
    void DoBloom(float amount, float room = 0.0f, bool leaveOnto = false);

  private:
    /**
     * Draws the composite quad at half size with `technique`, sampling `texture`.
     */
    void RenderToBlur(const char* technique, std::shared_ptr<ID3DRenderTarget> texture);

    /**
     * Draws the extract quad over the whole head with "TFrameAdd", or with the engine's "TScfaFrameAddRoom" for a
     * `room` above 0, sampling `texture`.
     */
    void RenderToBackBuffer(std::shared_ptr<ID3DRenderTarget> texture, float room);

  public:
    /**
     * Half the head's extent.
     */
    std::uint32_t mWidth;
    std::uint32_t mHeight;
    std::shared_ptr<ID3DRenderTarget> mRenderTargets[2];
    CRenFrame mExtractFrame;
    CRenFrame mCompositeFrame;
    std::uint32_t mHead;
  };

  /**
   * One world view the game viewport draws: the view, the head it draws on, its
   * draw order, and the terrain renderer AddWorldView made for it.
   */
  struct SWorldViewInfo
  {
    IRenderWorldView* mView;
    std::int32_t mHead;
    std::int32_t mDepth;
    std::shared_ptr<TerrainCommon> mTerrain;
  };

  /**
   * The game viewport: the D3D window the world is rendered into, with every
   * renderer the world pass uses.
   *
   * It overrides the deleting destructor, the event table and the six device
   * hooks; `MSWWindowProc` stays WD3DViewport's. Allocated by
   * REN_CreateGameViewport.
   *
   * The member order is the constructor's, which runs them in this sequence and
   * leaves the screen/head block uninitialised, and the destructor's, which
   * undoes them in reverse and has no body of its own.
   */
  class WRenViewport : public WD3DViewport
  {
  public:
    /**
     * Builds the D3D window, default-constructs every renderer, and sets the
     * head count from `hasSecondHead`.
     */
    WRenViewport(ShellWindow* parent, scfa::StrArg title, const ShellSize& size, bool hasSecondHead);

    /**
     * Nothing beyond the member destructors and ~WD3DViewport.
     */
    ~WRenViewport() override;

    /**
     * Builds every device-dependent resource the viewport renders through: the texture and primitive batchers (only
     * when `createBatchers` - the first bind), the debug font, each renderer's resources, the dynamic texture sheet.
     */
    void D3DWindowOnDeviceInit(bool createBatchers) override;

    /**
     * One engine frame: resets the frame's render stats, ticks each world view, advances the mesh interpolant, then
     * renders each head. A paint that arrives while one is already in progress is dropped.
     */
    void D3DWindowOnDeviceRender() override;

    /**
     * The inverse of D3DWindowOnDeviceInit: drops every device-dependent resource so none of them survives into
     * IDirect3DDevice9::Reset, which fails outright while a default-pool surface is still referenced.
     */
    void D3DWindowOnDeviceExit(bool fullShutdown) override;

    /**
     * Renders a top-down strategic snapshot of the loaded map into the preview sheet GetPreviewImage returns: one
     * Render against a throwaway camera framed on the map.
     */
    void RenderPreviewImage(bool forceRegenerate) override;

    /**
     * Returns the dynamic texture sheet the preview is rendered into.
     */
    std::shared_ptr<ID3DTextureSheet> GetPreviewImage() override;

    /**
     * Returns the primitive batcher.
     */
    CD3DPrimBatcher* GetPrimBatcher() const override;

    /**
     * Once the GAL device is ready, gives keyboard focus to the first head's
     * window.
     */
    void OnMouseEnter(ShellMouseEvent& event);

    /**
     * Once the GAL device is ready and there is a second head, gives keyboard
     * focus to that head's window.
     */
    void OnMouseLeave(ShellMouseEvent& event);

    /**
     * Re-adds `view` in depth order with a new terrain renderer bound to the
     * loaded map's terrain.
     */
    void AddWorldView(IRenderWorldView* view, int head, int depth);

    /**
     * Erases the first entry for `view`.
     */
    void RemoveWorldView(IRenderWorldView* view);

  private:
    /**
     * Renders one head: binds its targets, then runs the terrain, mesh, effects, water, shadow, bloom and UI passes for
     * each world view in `worldViews` that draws on it.
     */
    void Render(int head, fa::vector<SWorldViewInfo>& worldViews);

    /**
     * Draws the UI and the debug overlays over the head's full extent.
     */
    void RenderUI(const fa::vector<SWorldViewInfo>& worldViews);

    /**
     * Draws where `camera` meets the ground as an outline.
     */
    void RenderCameraOutline(const GeomCamera3* camera, float groundY, bool useFocusedColor);

    /**
     * Renders the cartographic (map-mode) views of `head`; returns how many it
     * drew.
     */
    unsigned int RenderCartographic(int head, fa::vector<SWorldViewInfo>& worldViews);

    void TransformTerrainNormals();

    void RenderCompositeTerrain(TerrainCommon* terrain);

    void RenderHitMarks(bool onSnow);

    /**
     * Added in our engine implementation (ren_GroundSunOnce): stores the ground's sun term for the passes over it.
     */
    void RenderGroundSun(TerrainCommon* terrain, Shadow* shadowContext);

    /**
     * Binds the sky target for the head and draws the terrain's sky dome. The symbol names SkyDome::Render, but `this`
     * is the viewport: it reads mHead, mScreenPos, mScreenSize and mCam.
     */
    void RenderSkyDome();

    void RenderWaterMask(TerrainCommon* terrain);

    /**
     * At medium fidelity and above, copies the head's primary target into the refraction sheet; `clampToViewportRect`
     * limits the copy to the local viewport rect.
     */
    void RenderCopyForRefraction(bool clampToViewportRect);

    /**
     * Added in our engine implementation (`ren_RefractionCopyRect`): copies only the part of the frame the refracting
     * particles can read. False when the whole view has to be copied.
     */
    [[nodiscard]] bool CopyAroundRefractingEffects();

    void RenderMeshes(int meshFlags, bool mirrored);

    void RenderEffects(bool renderWaterSurface);

    void RenderRefractingEffects();

    void RenderWater(TerrainCommon* terrain);

    void RenderReflections();

    /**
     * Added in our engine implementation (water bodies): the lake reflection after the sea's; `meshes` false when
     * reflections are off, which still clears the target lakes sample.
     */
    void RenderWaterBodyReflection(bool meshes);

    /**
     * Added in our engine implementation (water bodies): drops the lake reflection
     * targets with the device.
     */
    static void ReleaseWaterBodyReflections();

    void SetViewportToLocalScreen();

    /**
     * Added in our engine implementation: one world view of `Render`'s per-view
     * loop.
     */
    void RenderWorldView(SWorldViewInfo* worldView, int head, const SWorldViewInfo* begin, bool regenerateShoreline);

    /**
     * Added in our engine implementation: FXAA, sharpening and grading (ren_Fxaa, ren_Sharpen,
     * ren_Grade) over the world view being drawn, inside its viewport, before its overlay pass. `inFrameCopy`: the
     * view's picture is in its frame copy and not in the head yet (ren_OutputDirect, HdrRenderer::EndView).
     */
    void RenderWorldViewPostEffects(bool inFrameCopy);

    void UpdateRenderViewportCoordinates();

    void FogOn(float offsetMultiplier);

    void FogOff();

    void RenderTerrainNormals(TerrainCommon* terrain);

  public:
    CBloomRenderer mBloomRenderers[2];
    CRenFrame mFrame;
    CDebugCanvas mDebugCanvas;
    moho::math::Vector2i mScreenPos;
    moho::math::Vector2i mScreenSize;
    moho::math::Vector2i mFullScreen;
    std::int32_t mHead;
    bool mHasSecondaryHead;
    std::int32_t mNumHeads;
    MapImager mMapImager;
    MeshThumbnailRenderer mThumbnailRenderer;
    RangeRenderer mRangeRenderer;
    VisionRenderer mVisionRenderer;
    BoundaryRenderer mBoundaryRenderer;
    Shadow mShadowRenderer;
    Clutter mClutter;
    Silhouette mSilhouetteRenderer;
    /**
     * The session Render is drawing: stored, read and cleared. The fog-of-war
     * guard reads `CWldSession::FocusArmy` from it, which pins the type.
     */
    CWldSession* mSession;
    fa::vector<SWorldViewInfo> mWorldViews;
    std::shared_ptr<CD3DTextureBatcher> mTexBatcher;
    std::shared_ptr<CD3DPrimBatcher> mPrimBatcher;
    /**
     * Concrete types, not the interfaces: D3DWindowOnDeviceInit fills them
     * from ID3DDeviceResources::CreateRenderTarget / CreateDepthStencil.
     */
    std::shared_ptr<CD3DRenderTarget> mPrimaryTargetLocks[2];
    std::shared_ptr<CD3DRenderTarget> mSecondaryTargetLocks[2];
    std::shared_ptr<CD3DDepthStencil> mDepthStencilLocks[2];
    std::shared_ptr<CD3DDynamicTextureSheet> mDynamicTextureSheet;
    GeomCamera3* mCam;
    CountedPtr<CD3DFont> mFont;

    DECLARE_EVENT_TABLE()
  };

  extern WRenViewport* ren_Viewport;

  /**
   * `new WRenViewport(parent, title, wxSize(size.x, size.y), hasSecondHead)`.
   */
  [[nodiscard]] WD3DViewport*
  REN_CreateGameViewport(ShellWindow* parent, scfa::StrArg title, const moho::math::Vector2i& size, bool hasSecondHead);

  /**
   * Toggles skeleton display and forwards the new value to the sim driver's
   * sync filter, when there is one.
   */
  void REN_ShowSkeletons();

  /**
   * Returns the loaded map's terrain resource, or null when no map is bound.
   */
  [[nodiscard]] IWldTerrainRes* REN_GetTerrainRes();

  /**
   * The map the renderer draws (`REN_GetTerrainRes`). The world session sets it to its own map when it is
   * constructed and clears it when it is destroyed; `REN_SetWldMap` sets it otherwise.
   */
  extern CWldMap* sWldMap;

  /**
   * Stores `map` in `sWldMap`. The game never calls it; the original map editor
   * drew its own map through it, as the editor here does between plays.
   */
  void REN_SetWldMap(CWldMap* map);
} // namespace moho

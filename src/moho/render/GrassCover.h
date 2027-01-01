// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (`ren_Grass`): tufts of grass blades on grassy ground near the camera
// (GrassCoverShader.h). A compute pass lists the tufts in view each frame and one instanced draw, its count read from
// the GPU, draws them. Direct3D 12 and Vulkan; off by default.

#include <cstdint>
#include <memory>

namespace scfa::gal
{
  class Device;
  class GpuBuffer;
  class GpuProgram;
  class IndexBuffer;
  class RenderTarget;
  class Texture;
} // namespace scfa::gal

namespace moho
{
  class CD3DRenderTarget;
  class CHeightField;
  class StratumMaterial;
  struct GeomCamera3;

  extern int ren_Grass;

  class GrassCover
  {
  public:
    [[nodiscard]] static GrassCover& Get();

    /**
     * `ren_Grass` is on and the renderer reads the bound depth in a dispatch and draws by indirect counts.
     */
    [[nodiscard]] bool IsActive();

    /**
     * Whether the camera is low enough for tufts to draw in a view `height` pixels tall (past that only the carpet).
     */
    [[nodiscard]] static bool
    TuftsInReach(const GeomCamera3& camera, CHeightField& field, float waterLevel, int height);

    /**
     * Render takes the target it draws into as `frame`: only dispatches read it, so no copy is needed.
     */
    [[nodiscard]] static bool ReadsFrame();

    /**
     * Lists the tufts in view and draws them into the bound colour and depth targets over the view at (`x`, `y`),
     * `width` by `height`, then shades the grassy ground past them as a meadow (ren_GrassCarpet). `frame` is the lit
     * colour so far, the bound target itself where ReadsFrame(), else a copy of it; `field` the drawn heightfield;
     * `strata` the map's layers and their masks (null: the lit colour alone says where grass grows); `waterLevel` very
     * low without water; `sunOnGround` SkySim's (null: no clouds' shadows, all ground sunlit).
     */
    void Render(
      const GeomCamera3& camera,
      scfa::gal::RenderTarget& frame,
      CHeightField& field,
      StratumMaterial* strata,
      float waterLevel,
      scfa::gal::GpuBuffer* sunOnGround,
      int x,
      int y,
      int width,
      int height
    );

    /**
     * Before the ground draws for the head `head` over the view at (`x`, `y`), `width` by `height`: forgets last
     * frame's decal marks. The two captures below then mark where this frame's decals lie. `targetWidth` by
     * `targetHeight` is the size of the targets the ground draws into; 0 for the head's own.
     */
    void BeginFrame(int head, int x, int y, int width, int height, int targetWidth, int targetHeight);

    /**
     * The terrain pass, just before its decals: a copy of the ground so far; the bound target is put back. Without
     * `decals` (none will draw) the copy waits for CaptureBeforeMarks (ren_GrassDecalCopies).
     */
    void CaptureBeforeDecals(bool decals = true);

    /**
     * Before hit marks draw on the ground: that copy, when it is still wanted and none was made.
     */
    void CaptureBeforeMarks();

    /**
     * Just after the terrain pass's decals: marks where they changed the ground; the bound target is put back.
     */
    void CaptureAfterDecals();

    /**
     * The device's targets go (a reset, a new size): the copies are made again when next wanted.
     */
    void ReleaseTargets();

  private:
    /**
     * The stones' programs and textures are there; loads the textures the first time.
     */
    bool LoadStoneTextures();
    /**
     * The same for the plants.
     */
    bool LoadPlantTextures();
    /**
     * The indices one tuft is drawn by; null without them.
     */
    [[nodiscard]] std::shared_ptr<scfa::gal::IndexBuffer> MakeTuftIndices() const;
    bool CopyHead(std::shared_ptr<CD3DRenderTarget>& into);

    scfa::gal::Device* mDevice = nullptr;
    bool mSupported = false;
    std::shared_ptr<scfa::gal::GpuProgram> mClear;
    std::shared_ptr<scfa::gal::GpuProgram> mCull;
    std::shared_ptr<scfa::gal::GpuProgram> mDraw;
    /**
     * the stones among the tufts (GroundStonesShader.h): small on screen, then near
     */
    std::shared_ptr<scfa::gal::GpuProgram> mStoneDraw[2];
    std::shared_ptr<scfa::gal::GpuProgram> mStoneShadowDraw[2];
    std::shared_ptr<scfa::gal::Texture> mStoneTextures[3]; // rock, sandstone, snow
    bool mStoneTexturesTried = false;
    /**
     * leaves (weeds, ferns), then stalks (blades, flowers)
     */
    std::shared_ptr<scfa::gal::GpuProgram> mPlantDraw[2];
    std::shared_ptr<scfa::gal::GpuProgram> mPlantShadowDraw[2];
    std::shared_ptr<scfa::gal::Texture> mPlantTextures[4]; // leafy weed, fern, blades, flowers
    bool mPlantTexturesTried = false;
    double mDrawnAt = 0.0; // seconds, when the tufts were last listed
    std::shared_ptr<scfa::gal::GpuBuffer> mArgs;
    std::shared_ptr<scfa::gal::IndexBuffer> mTuftIndices; // ren_GrassBladeIndices
    std::shared_ptr<scfa::gal::GpuBuffer> mTufts;
    std::uint32_t mTuftCapacity = 0U;
    std::uint32_t mHeightsShape = 0U; // GroundHeights::Shape the tufts' memory was made with

    std::shared_ptr<scfa::gal::GpuProgram> mMaskProgram;
    std::shared_ptr<scfa::gal::GpuProgram> mCarpetProgram; // the meadow past the tufts: a factor per pixel
    std::shared_ptr<scfa::gal::GpuProgram> mCarpetGround;  // what it needs of the ground under the tufts
    std::shared_ptr<scfa::gal::GpuProgram> mCarpetDraw;    // multiplies the frame by it
    std::shared_ptr<scfa::gal::GpuProgram> mCarpetTiles;   // both again for ren_GrassCarpetTiles
    std::shared_ptr<scfa::gal::GpuProgram> mCarpetTilesDraw;
    std::shared_ptr<scfa::gal::GpuBuffer> mCarpet;
    std::uint32_t mCarpetCapacity = 0U;
    std::shared_ptr<scfa::gal::GpuBuffer> mMask;
    std::uint32_t mMaskCapacity = 0U;
    std::shared_ptr<CD3DRenderTarget> mBeforeDecals;
    std::shared_ptr<CD3DRenderTarget> mAfterDecals;
    int mTargetWidth = 0; // the size of the targets the ground draws into this frame, 0 for the head's own
    int mTargetHeight = 0;
    int mCopyWidth = 0; // the size the two copies were made at
    int mCopyHeight = 0;
    int mHead = -1;
    int mView[4]{}; // x, y, width, height of the view BeginFrame named
    bool mCapturedBefore = false;
    bool mBareGround = false; // nothing is drawn on the ground so far, and nothing copied
    bool mMaskValid = false;
  };
} // namespace moho

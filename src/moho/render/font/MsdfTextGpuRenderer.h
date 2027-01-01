// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation: the interface as one instanced draw (`ren_GpuText`, `ren_GpuUiQuads`,
// issue #307).
//
// Text has to stay in the painter's order with the images around it, or a dialog's text would show through
// the dialog on top of it. So both go in one list: each glyph and each image quad is one 96-byte record in a
// GPU buffer, in the order they were submitted, and the shader pulls six vertices per record. A record with
// a distance range reads the MSDF atlas page and takes coverage from the median of its channels; one without
// reads the prim batcher's atlas. All fonts share that page, so a change of font or size doesn't split the
// draw, and a pass of the interface is one draw unless something else has to draw in the middle of it. A record
// of kind 1 is a vector shape (UiShape.h): its parameters sit in a second buffer, and the pixel shader evaluates
// the shape's distance field over the quad, so panels, light tubes and their glow need no texture either.
//
// `MSDF_FlushPendingText` draws the list. Everything that could draw after it calls that first: the prim
// batcher's Flush, Setup and matrix setters, the device's draws, effect and technique changes, render targets
// and Refresh. A backend without vertex pulling, Direct3D 9 among them, draws through the prim batcher.

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include <memory>
#include <optional>
#include "moho/math/VMatrix4.h"
#include "moho/render/d3d/CD3DPrimBatcher.h"
#include "moho/ui/UiKeptBlocks.h"
#include "moho/ui/UiRasterCache.h"
#include "moho/ui/UiShape.h"

namespace scfa::gal
{
  class EffectTechnique;
  class GpuBuffer;
  class GpuProgram;
  class RenderTarget;
  class Texture;
} // namespace scfa::gal

namespace moho
{
  class CD3DDynamicTextureSheet;
  class ID3DRenderTarget;
  class UiVecPack;
  struct SMsdfGlyphGeometry;
  struct SMsdfGlyphStrip;

  /**
   * `ren_GpuText`: draw MSDF text through MsdfTextGpuRenderer when the backend can (-1 auto, 1 force, 0 never).
   */
  extern int ren_GpuText;
  /**
   * `ren_GpuUiQuads`: image quads join the same draw as the text; off, each break between them is a draw.
   */
  extern bool ren_GpuUiQuads;
  extern bool ren_GpuUiRgbaQuads;
  extern bool ren_UiSvgPictures;
  /**
   * `ren_UiShapeInterior`: a filled box's middle is shaded by the shader's short path (UiShapeQuad::mInterior).
   */
  extern bool ren_UiShapeInterior;
  /**
   * `ren_UiRasterCache`: unchanging vector shapes and pictures are drawn once into a texture and read from it.
   */
  extern bool ren_UiRasterCache;

  /**
   * One quad (`QuadInstance` in the shader). Corners in `DrawQuad` order.
   */
  struct MsdfUiQuad
  {
    float mX[4] = {};
    float mY[4] = {};
    float mU[4] = {};
    float mV[4] = {};
    std::uint32_t mColor[4] = {}; // ARGB
    float mZ = 0.0f;
    float mPixelRange = 0.0f;  // screen pixels covered by the distance range; 0 for an image quad
    std::uint32_t mKind = 0u;  // 0 image or glyph, 1 vector shape (UiShape.h), 2 vector picture (UiVecPack.h),
                               // 3 a shape and 4 a picture read from the raster cache (UiRasterCache.h)
                               // 5 an image from the uncompressed atlas, 7 a box's middle (UiShapeInteriorShade),
                               // 8 two boxes' middles at once (the shape after this one under this one)
    std::uint32_t mShape = 0u; // the shape's place among this draw's shapes; a picture's index in the pack
  };
  static_assert(sizeof(MsdfUiQuad) == 96, "MsdfUiQuad must match QuadInstance");

  /**
   * `ui_RetainedDraw`: a control's vector pieces read from the raster cache are queued again as they were while
   * nothing they are made from changed, instead of being worked out and looked up each frame.
   * `ren_UiShapeMergeMiddles`: two filled boxes of one control too large for the raster cache, with only hollow
   * layers between them, draw their shared middle in one pass (CMauiBitmap::QueueShapeLayers).
   */
  extern bool ren_UiShapeMergeMiddles;

  extern bool ui_RetainedDraw;
  extern bool ren_UiShapeStacks;
  extern bool ui_DrawLayers;

  /**
   * Added in our engine implementation: a view that only makes everything larger or smaller and moves it, for good (a
   * control with a place of its own, moho/ui/UiPlacement.h): point p is on the screen at p * scale + (x, y). The raster
   * cache keeps its pieces at their size there, so that they are read texel by pixel as under none.
   */
  struct UiRestingView
  {
    float scale = 1.0f;
    float x = 0.0f;
    float y = 0.0f;
    [[nodiscard]] float X(
      const float value
    ) const noexcept
    {
      return value * scale + x;
    }
    [[nodiscard]] float Y(
      const float value
    ) const noexcept
    {
      return value * scale + y;
    }
    bool operator==(const UiRestingView&) const = default;
  };

  /**
   * Added in our engine implementation: the quads one control queued when every piece came from the raster cache,
   * with the cache tickets they read, to queue again unchanged (MsdfTextGpuRenderer::Replay).
   */
  struct MsdfRetained
  {
    std::vector<MsdfUiQuad> quads;
    std::vector<UiRasterCache::Ticket> tickets;
    scfa::Rect2f clip{};
    UiRestingView view; // the pieces it reads were drawn for this one
    bool clipped = false;
    bool valid = false;
  };

  /**
   * Added in our engine implementation: one string's glyph quads (MsdfRetained) and everything they were made from,
   * so the same string drawn the same way is queued again (CD3DFont::RenderRetained).
   */
  struct MsdfRetainedText
  {
    MsdfRetained quads;
    std::string text;
    std::uint32_t inputs[17] = {};
    const void* font = nullptr;
    const void* pageTexture = nullptr;
    std::shared_ptr<CD3DDynamicTextureSheet> page;
    float cursor[3] = {};
  };

  /**
   * Added in our engine implementation (ui_KeptBlocks): the quads of neighbouring controls, in one draw's order.
   */
  struct MsdfKeptQuads final : UiKeptContent
  {
    std::vector<MsdfUiQuad> quads;
    std::vector<UiRasterCache::Ticket> tickets;
    std::shared_ptr<CD3DDynamicTextureSheet> page; // the glyphs' atlas page, when there are any
    const void* pageTexture = nullptr;
    std::uint32_t draw = 0u; // the draw they were recorded in
  };

  class MsdfTextGpuRenderer
  {
  public:
    [[nodiscard]] static MsdfTextGpuRenderer& Get();

    /**
     * `ren_GpuText` is on and the backend can draw this path (creates it on first use).
     */
    [[nodiscard]] bool IsActive();

    /**
     * Starts a string's glyphs from this atlas page, with this batcher's matrices and alpha multiplier.
     * False, having added nothing, when the page has no texture.
     */
    [[nodiscard]] bool BeginString(CD3DPrimBatcher& batcher, const std::shared_ptr<CD3DDynamicTextureSheet>& page);

    /**
     * Queues one screen-space glyph strip with its clip already applied.
     */
    void QueueGlyphStrip(
      const SMsdfGlyphGeometry& geometry,
      const SMsdfGlyphStrip& strip,
      std::uint32_t color,
      float depth,
      float pixelRange
    );

    /**
     * Adds an image quad whose vertices already have their atlas coordinates. False when it has to go
     * through the batcher: the path is off, or the caller draws with a technique other than the UI's.
     */
    [[nodiscard]] bool QueueImageQuad(
      CD3DPrimBatcher& batcher,
      const CD3DPrimBatcher::Vertex& topLeft,
      const CD3DPrimBatcher::Vertex& topRight,
      const CD3DPrimBatcher::Vertex& bottomRight,
      const CD3DPrimBatcher::Vertex& bottomLeft
    );

    /**
     * Adds one vector shape (`UiShapeBuild`'s result) tinted by `color` (ARGB). False when it has to be drawn
     * some other way: the path is off, or the caller draws with a technique other than the UI's.
     * Added in our engine implementation: with `middle` (UiShapeMergeMiddle's rectangle) the box leaves that
     * rectangle out, and with `under` too it draws there both boxes' middles at once, `under`'s first.
     */
    [[nodiscard]] bool QueueShape(
      CD3DPrimBatcher& batcher,
      const UiShapeQuad& shape,
      std::uint32_t color,
      const float* middle = nullptr,
      const UiShapeQuad* under = nullptr
    );

    /**
     * Added in our engine implementation (ren_UiShapeStacks): a bitmap's `count` layers, all small enough to keep
     * whole, read from the raster cache as one piece in one quad tinted by `color` (ARGB). False when they must be
     * queued one by one this time (the path is off, the stack isn't kept yet or can't be): the caller does that.
     */
    [[nodiscard]] bool
    QueueShapeStack(CD3DPrimBatcher& batcher, const UiShapeQuad* layers, std::size_t count, std::uint32_t color);

    /**
     * Adds picture `picture` of the interface's vector pack (UI_GetVecPack) over left, top, right, bottom in screen
     * pixels, `color` (ARGB) its currentColor and alpha. False when the path is off, no pack is loaded or the index
     * is out of range: the caller draws it some other way. Its strokes are `strokeScale` times as wide as packed.
     * With `luaSerial` (not 0) it draws that Lua-made picture (UiVecLuaPictures.h) instead of `picture`; `uv`
     * (u0, v0, u1, v1 over the picture, as a bitmap's SetUV) shows only that part of it, null for all.
     */
    [[nodiscard]] bool QueuePicture(
      CD3DPrimBatcher& batcher,
      std::uint32_t picture,
      float left,
      float top,
      float right,
      float bottom,
      std::uint32_t color,
      float strokeScale = 1.0f,
      std::uint32_t luaSerial = 0u,
      const float* uv = nullptr
    );

    /**
     * Added in our engine implementation: the next QueueShape and QueuePicture calls are recorded into `into` until
     * EndRetain, which keeps the record only when they were `drawn` and every piece came from the raster cache.
     */
    void BeginRetain(MsdfRetained& into, const CD3DPrimBatcher& batcher, bool fromCache = true);
    void EndRetain(bool drawn);

    /**
     * Added in our engine implementation (ui_KeptBlocks): from BeginPiece on, what one control draws is noted;
     * PieceKept then tells whether all of it was quads that can be queued again, and AppendPiece adds them.
     */
    void BeginPiece();
    void EndPiece();
    [[nodiscard]] bool PieceKept() const;
    [[nodiscard]] bool AppendPiece(MsdfKeptQuads& into) const;
    /**
     * The piece's quads are `kept`'s from `at` on, which moves past them.
     */
    [[nodiscard]] bool PieceMatches(const MsdfKeptQuads& kept, std::size_t& at) const;
    /**
     * Something was drawn that can't be queued again.
     */
    void PieceNotKept();
    /**
     * The piece's glyphs read `page`.
     */
    void PieceReads(const std::shared_ptr<CD3DDynamicTextureSheet>& page);
    /**
     * What kept quads read is still there and they can join the list now.
     */
    [[nodiscard]] bool KeptUsable(CD3DPrimBatcher& batcher, const MsdfKeptQuads& kept);
    /**
     * Queues kept quads that are KeptUsable again.
     */
    void QueueKept(CD3DPrimBatcher& batcher, const MsdfKeptQuads& kept);
    /**
     * The batcher's view is a resting one (UiRestingView) until this is called again: false when it moves.
     */
    void SetViewRests(bool rests) noexcept;
    /**
     * The settings kept quads depend on, in one number.
     */
    [[nodiscard]] static std::uint64_t KeptSwitches();

    /**
     * Added in our engine implementation: queues `retained` again when every piece is still in the raster cache and
     * the batcher clips and transforms as it did; false, having queued nothing, when the caller must queue anew.
     */
    [[nodiscard]] bool Replay(CD3DPrimBatcher& batcher, MsdfRetained& retained);

    /**
     * Added in our engine implementation: queues a string's recorded glyph quads again from atlas page `page`, when
     * the batcher clips as it did; false, having queued nothing, when the string must be drawn anew.
     */
    [[nodiscard]] bool
    ReplayText(CD3DPrimBatcher& batcher, const std::shared_ptr<CD3DDynamicTextureSheet>& page, MsdfRetained& retained);

    /**
     * Draws the pending quads.
     */
    void Flush();

    /**
     * Added in our engine implementation: draws the pieces queued for the raster cache into its texture, before an
     * interface pass; `head`'s target is bound again after.
     */
    void DrawRasterCache(int head);

    /**
     * Added in our engine implementation: a frame was presented (the streamed rings' frame window moves on).
     */
    void FramePresented();

  private:
    /**
     * A piece to draw into the raster cache: the shape or picture, and where its pixels start on the screen.
     */
    struct CacheJob
    {
      UiShapeQuad shape{};
      bool picture = false;
      std::uint32_t pictureIndex = 0u;
      std::uint32_t luaSerial = 0u; // a Lua-made picture's serial (UiVecLuaPictures.h), its index looked up when drawn
      float strokeScale = 1.0f;
      std::uint32_t color = 0u;
      float rect[4] = {};                     // a picture's left, top, right, bottom on the screen
      float uv[4] = {0.0f, 0.0f, 1.0f, 1.0f}; // the part of the picture shown there
      float originX = 0.0f; // of the piece on the screen, where `view` puts what `shape` and `rect` give
      float originY = 0.0f;
      UiRestingView view;
      bool strip = false; // only the part of the shape in `rect`: a border strip of a box too large to keep whole
      // A box's middle as one row of texels, one per screen row (it changes only down the box): `rowLen` of them
      // from screen row `rowTop`, read at local x `rowU`; with `hasUnder`, `under`'s middle under it.
      bool row = false;
      bool hasUnder = false;
      UiShapeQuad under{};
      float rowTop = 0.0f;
      float rowU = 0.0f;
      int rowLen = 0;
      /**
       * A bitmap's layers kept as one piece: `stackCount` shapes of mStackLayers from `stackFirst`, drawn in order.
       */
      bool stack = false;
      std::uint32_t stackFirst = 0u;
      std::uint32_t stackCount = 0u;
    };

    /**
     * Draws the pending quads with `program`, `composite` and `cacheMode` (the shader's CacheMode).
     */
    void DrawPending(scfa::gal::GpuProgram* program, const VMatrix4& composite, float alpha, std::uint32_t cacheMode);
    /**
     * The view of `batcher`, for reading pieces from the raster cache under it; nothing for one that moves them.
     */
    [[nodiscard]] std::optional<UiRestingView> CacheView(const CD3DPrimBatcher& batcher) const;
    /**
     * Pending quads keep to one batcher and its matrices.
     */
    void PrepareFor(CD3DPrimBatcher& batcher);
    /**
     * The file pack `pack` and the Lua-made pictures' pack on the GPU as they are now; false when it can't be.
     */
    [[nodiscard]] bool UploadVecPacks(const UiVecPack& pack);
    void Push(const MsdfUiQuad& quad);
    void PushRange(const std::vector<MsdfUiQuad>& quads);
    /**
     * The current technique is the interface's, so quads may join the list.
     */
    [[nodiscard]] bool TechniqueAllowsQuads();

    /**
     * Added in our engine implementation (ui_DrawLayers): a large interface draw the same as last frame's is drawn
     * once into a layer, premultiplied, and then shown as that layer laid over the screen on the tiles it covers.
     */
    struct DrawLayer
    {
      std::shared_ptr<ID3DRenderTarget> target;
      std::shared_ptr<scfa::gal::RenderTarget> surface;
      std::shared_ptr<scfa::gal::GpuBuffer> tiles; // the 64-pixel tiles the draw covers, x | y << 16
      std::uint32_t tileCount = 0u;
      std::uint64_t key = 0u;       // DrawKey of the draw it was seen with
      std::uint64_t lastFrame = 0u; // mLayerFrame when last seen
      bool valid = false;           // holds that draw
      int width = 0;
      int height = 0;
    };
    /**
     * What a draw of the pending quads depends on: the quads, shapes, matrices, programs and textures.
     */
    [[nodiscard]] std::uint64_t
    DrawKey(const scfa::gal::GpuProgram* program, const VMatrix4& composite, float alpha) const;
    /**
     * Draws the pending quads through a layer; false when they are to be drawn directly this frame.
     */
    [[nodiscard]] bool DrawThroughLayer(scfa::gal::GpuProgram* program, const VMatrix4& composite, float alpha);
    [[nodiscard]] bool
    BuildLayer(DrawLayer& layer, scfa::gal::GpuProgram* program, const VMatrix4& composite, float alpha);
    void CompositeLayer(const DrawLayer& layer);

    std::shared_ptr<scfa::gal::GpuProgram> mProgram;
    std::shared_ptr<scfa::gal::GpuProgram> mCacheProgram; // the same shaders, written as they are into the cache
    // Added in our engine implementation (ren_UiShapeStacks): the cache's shaders laying a stack's layers over each
    // other
    std::shared_ptr<scfa::gal::GpuProgram> mCacheStackProgram;
    std::shared_ptr<scfa::gal::GpuProgram> mSlimProgram;   // without the shapes' and pictures' own shading
    std::shared_ptr<scfa::gal::GpuProgram> mShapesProgram; // without the pictures' own shading
    // ui_DrawLayers: the three above drawing premultiplied into a layer, and the layer laid over the screen
    std::shared_ptr<scfa::gal::GpuProgram> mLayerProgram;
    std::shared_ptr<scfa::gal::GpuProgram> mLayerSlimProgram;
    std::shared_ptr<scfa::gal::GpuProgram> mLayerShapesProgram;
    std::shared_ptr<scfa::gal::GpuProgram> mLayerCompositeProgram;
    DrawLayer mLayers[4];
    std::uint64_t mLayerFrame = 0u;
    int mLayerHead = 0; // the head the interface draws into (DrawRasterCache's)
    std::shared_ptr<scfa::gal::GpuBuffer> mBuffer;
    std::shared_ptr<scfa::gal::GpuBuffer> mShapeBuffer;
    /**
     * The vector pack as uploaded once (UiVecPack.h), and which UI_SetVecPack it holds; a one-element stand-in
     * while there is none, so the slot is never empty.
     */
    std::shared_ptr<scfa::gal::GpuBuffer> mVecBuffer;
    std::shared_ptr<scfa::gal::GpuBuffer> mVecStandIn;
    std::uint32_t mVecGeneration = 0u;
    /**
     * the Lua-made pictures' pack after the file pack in mVecBuffer (mVecCapacity words), as last uploaded
     */
    std::shared_ptr<const UiVecPack> mLuaPack;
    std::uint32_t mLuaGeneration = ~0u;
    std::uint32_t mVecCapacity = 0u;
    std::vector<MsdfUiQuad> mPending;
    std::vector<UiShapeGpu> mPendingShapes;
    bool mPendingDirect = false;   // a pending quad works a shape or picture out in the shader
    bool mPendingPictures = false; // and a picture among them (the shapes-only shader can't draw it)
    /**
     * The streamed rings (ren_UiStreamBuffers): what the frame being recorded and those in flight used of each, and
     * copied rings for a draw that would reach that.
     */
    static constexpr int kStreamFrames = 4;
    bool mStreamed = false;
    std::uint32_t mFrameQuads[kStreamFrames] = {};
    std::uint32_t mFrameShapes[kStreamFrames] = {};
    int mFrameSlot = 0;
    std::shared_ptr<scfa::gal::GpuBuffer> mCopiedBuffer;
    std::shared_ptr<scfa::gal::GpuBuffer> mCopiedShapeBuffer;
    std::uint32_t mCopiedNextQuad = 0u;
    std::uint32_t mCopiedNextShape = 0u;
    std::uint32_t mNextShape = 0u;             // where the next shape upload goes in its buffer
    std::shared_ptr<scfa::gal::Texture> mPage; // the MSDF atlas page
    CD3DPrimBatcher* mBatcher = nullptr;       // whose atlas and matrices the pending quads use
    VMatrix4 mComposite{};
    float mAlphaMultiplier = 1.0f;
    std::uint32_t mNextQuad = 0u; // where the next upload goes in the buffer
    // The last technique seen by QueueImageQuad and whether quads may join under it. Selecting a technique
    // makes a new object, so this compares by pointer once and by name only when that changes.
    std::shared_ptr<scfa::gal::EffectTechnique> mCheckedTechnique;
    bool mCheckedTechniqueAllowsQuads = false;
    /**
     * The raster cache: its texture, what is in it, and the pieces to draw into it before the next pass.
     */
    std::shared_ptr<ID3DRenderTarget> mCacheTarget;
    int mCacheTargetSide = 0; // the side mCacheTarget was made with
    std::shared_ptr<scfa::gal::RenderTarget> mCacheSurface;
    UiRasterCache mCache;
    std::vector<CacheJob> mCacheJobs;
    std::vector<UiShapeQuad> mStackLayers; // the layers of this frame's stack jobs (CacheJob::stack)
    std::string mCacheKey;
    std::string mPieceKey;     // a strip's or a middle's rows: kept apart, the whole shape's key is queued after them
    bool mCacheFailed = false; // its texture could not be made: everything is drawn directly
    MsdfRetained* mRetaining = nullptr; // BeginRetain's record, and whether all it got came from the cache
    bool mRetainCached = false;
    bool mViewRests = false; // SetViewRests
    // ui_KeptBlocks: the piece being noted: its quads are mPending's from `first` on while `draw` is the draw's number
    struct Piece
    {
      bool active = false;
      bool kept = true;
      bool any = false;
      std::size_t first = 0u;
      std::uint32_t draw = 0u;
      std::vector<UiRasterCache::Ticket> tickets;
      std::shared_ptr<CD3DDynamicTextureSheet> page;
    };
    Piece mPiece;
    std::uint32_t mDrawNumber = 0u; // counts Flush's draws
    bool mInitialized = false;
    bool mSupported = false;
  };

  /**
   * Set while quads are pending, so the calls that have to flush cost one load when none are.
   */
  extern bool gMsdfTextPending;

  void MSDF_FlushPendingTextSlow();

  /**
   * Added in our engine implementation: MsdfTextGpuRenderer::DrawRasterCache, once the path exists.
   */
  void MSDF_DrawRasterCache(int head);

  /**
   * Added in our engine implementation: MsdfTextGpuRenderer::FramePresented.
   */
  void MSDF_FramePresented();

  inline void MSDF_FlushPendingText()
  {
    if (gMsdfTextPending) {
      MSDF_FlushPendingTextSlow();
    }
  }
} // namespace moho

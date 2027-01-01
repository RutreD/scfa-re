// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "scfa/core/containers/Rect2.h"
#include "scfa/core/containers/FastVector.h"
#include "legacy/containers/Vector.h"
#include <memory>
#include "moho/math/VMatrix4.h"
#include "moho/math/Vector3f.h"
#include "moho/render/d3d/CD3DFontTypes.h"
#include "moho/render/textures/CD3DBatchTexture.h"
#include "moho/math/Box3.h"
#include "moho/math/Quaternion.h"

namespace moho
{
  /**
   * `ren_UiRgbaAtlas`: small uncompressed pictures share one atlas (mRgbaAtlas).
   */
  extern bool ren_UiRgbaAtlas;

  class CHeightField;
  class CUIManager;
  struct GeomCamera3;
  class CD3DIndexSheet;
  class CD3DTextureBatcher;
  class CD3DVertexSheet;
  class CD3DDynamicTextureSheet;
  class ID3DTextureSheet;

  /**
   * Added in our engine implementation: draws every batcher made so far (ui_BatcherWho tells who caused one).
   */
  extern std::uint32_t gPrimBatcherFlushes;

  class CD3DPrimBatcher
  {
  public:
    struct Vertex
    {
      float mX;
      float mY;
      float mZ;
      std::uint32_t mColor;
      float mU;
      float mV;
    };

    /**
     * Initializes one prim-batcher runtime lane, allocates three dynamic vertex sheets and one dynamic index sheet from
     * device resources, and seeds identity view/projection/composite matrices.
     */
    explicit CD3DPrimBatcher(CD3DTextureBatcher* textureBatcher);

    /**
     * Destroys the three vertex sheets and the index sheet through their virtual `Destroy()` method.
     */
    ~CD3DPrimBatcher();

    /**
     * Selects one prim-batcher effect file/technique pair on the active D3D
     * device and invalidates the uploaded composite matrix lane.
     */
    CD3DPrimBatcher* Setup(const char* techniqueName);

    /**
     * Updates the prim-batcher projection matrix.
     */
    void SetProjectionMatrix(const VMatrix4& matrix);

    /**
     * Updates the prim-batcher view matrix.
     */
    void SetViewMatrix(const VMatrix4& matrix);

    /**
     * Updates both view and projection matrices from one camera payload and
     * marks the composite matrix lane as dirty.
     */
    void SetViewProjMatrix(const GeomCamera3& camera);

    /**
     * Binds one retained batch texture for subsequent primitive draws.
     */
    void SetTexture(const std::shared_ptr<CD3DBatchTexture>& texture);

    /**
     * Binds one retained dynamic texture sheet directly (no atlas route), releasing any previously-held batch texture
     * handle and resetting UV scale/border lanes to the identity (0,0)-(1,1).
     */
    void SetTexture(std::shared_ptr<ID3DTextureSheet> sheet);

    /**
     * Added in our engine implementation: binds `texture` through the shared 32-bit atlas; false when it can't.
     */
    bool UseRgbaAtlas(const std::shared_ptr<CD3DBatchTexture>& texture);

    /**
     * Added in our engine implementation: what `SetTexture` bound, so a draw with its own
     * texture can put it back.
     */
    struct TextureBinding
    {
      std::shared_ptr<ID3DTextureSheet> mSheet;
      std::shared_ptr<CD3DBatchTexture> mTexture;
      float mP1x;
      float mP1y;
      float mP2x;
      float mP2y;
    };

    [[nodiscard]] TextureBinding GetTextureBinding() const;
    void SetTextureBinding(const TextureBinding& binding);

    enum class QuadClip
    {
      Apply,
      AlreadyClipped,
    };

    /**
     * Emits one colored/UV quad primitive from four prebuilt vertices.
     */
    void DrawQuad(
      const Vertex& topLeft,
      const Vertex& topRight,
      const Vertex& bottomRight,
      const Vertex& bottomLeft,
      QuadClip clip = QuadClip::Apply
    );

    /**
     * Builds one unit-UV quad from four positions and delegates to the vertex overload.
     */
    void DrawQuad(
      const Vector3f& topLeft,
      const Vector3f& topRight,
      const Vector3f& bottomRight,
      const Vector3f& bottomLeft,
      std::uint32_t color
    );

    /**
     * Added in our engine implementation: one axis-aligned screen quad for
     * `DrawScreenQuads`.
     */
    struct ScreenQuad
    {
      float mLeft;
      float mTop;
      float mRight;
      float mBottom;
      std::uint32_t mColor;
    };

    /**
     * Added in our engine implementation: for each quad, exactly what `DrawQuad({left,top,0}, {right,top,0},
     * {right,bottom,0}, {left,bottom,0}, color)` does under the texture set last - the same vertices.
     */
    void DrawScreenQuads(const ScreenQuad* quads, std::size_t quadCount);

    /**
     * Appends one batch of non-indexed quads.
     */
    void DrawQuads(const Vertex* sourceVertices, std::uint32_t quadCount);

    /**
     * Appends one batch of non-indexed triangles.
     */
    void DrawTriangles(const Vertex* sourceVertices, std::uint32_t triangleCount);

    /**
     * Emits one glyph quad from cached font extents using caller-supplied basis
     * vectors and origin.
     */
    void DrawChar(
      const Vector3f& xAxis,
      const Vector3f& yAxis,
      const CD3DFontCharInfo& charInfo,
      const Vector3f& origin,
      std::uint32_t color
    );

    /**
     * Emits one colored line primitive from two prebuilt vertices.
     */
    void DrawLine(const Vertex& start, const Vertex& end);

    /**
     * Flushes queued primitives to the current device pipeline.
     */
    void Flush();

    /**
     * Builds per-head UI orthographic matrices from the input-window client size and
     * applies UI alpha multiplier from the owning CUIManager.
     */
    void SetToViewport(int head, const CUIManager& manager);

    /**
     * Enables axis-aligned screen-space clipping for primitives queued through this batcher
     * (used for scrollable Maui UI containers). Applies to `DrawQuad`/`DrawChar`, `DrawScreenQuads` and `DrawLine`
     * (everything the Maui controls draw with); `DrawQuads`, `DrawTriangles` and `AddVerts` are world-space paths
     * and are not clipped. Only valid under `SetToViewport` (identity view matrix, UI pixel coordinates).
     */
    void SetClipRect(
      const scfa::Rect2f& clipRect
    ) noexcept
    {
      mHasClipRect = true;
      mClipRect = clipRect;
    }

    /**
     * Clears active screen-space clipping on this batcher.
     */
    void ClearClipRect() noexcept
    {
      mHasClipRect = false;
    }

    /**
     * Returns whether screen-space clipping is active.
     */
    [[nodiscard]] bool HasClipRect() const noexcept
    {
      return mHasClipRect;
    }

    /**
     * Returns the active screen-space clip rectangle.
     */
    [[nodiscard]] const scfa::Rect2f& GetClipRect() const noexcept
    {
      return mClipRect;
    }

  private:
    /**
     * Appends transformed vertices and generated primitive indices in capacity-aware chunks.
     */
    void AddVerts(const Vertex* sourceVertices, std::uint32_t primitiveCount, std::uint32_t verticesPerPrimitive);

  public:
    CD3DTextureBatcher* mTextureBatcher = nullptr;
    CD3DVertexSheet* mVertexSheets[3]{};
    std::int32_t mCurVertexSheet = 0;
    CD3DIndexSheet* mIndexSheet = nullptr;
    fa::vector<Vertex> mVertices{};
    fa::vector<std::int16_t> mPrimitives{};
    std::uint32_t mMode = 0;
    std::shared_ptr<ID3DTextureSheet> mDynamicTexSheet{};
    std::shared_ptr<CD3DBatchTexture> mTexture{};
    float mP2x = 0.0f;
    float mP2y = 0.0f;
    float mP1x = 1.0f;
    float mP1y = 1.0f;
    VMatrix4 mViewMatrix{};
    VMatrix4 mProjectionMatrix{};
    VMatrix4 mComposite{};
    std::uint8_t mResetComposite = 0;
    std::uint8_t mRebuildComposite = 0;
    float mAlphaMultiplier = 1.0f;
    /**
     * Added in our engine implementation: the 32-bit atlas the small uncompressed pictures share (`ren_UiRgbaAtlas`),
     * made on first use.
     */
    std::shared_ptr<CD3DTextureBatcher> mRgbaAtlas{};
    bool mHasClipRect = false;
    scfa::Rect2f mClipRect{};
    /**
     * Added in our engine implementation: how many pixels a unit is while the interface is drawn at another size than
     * its own, and the sides of a quad move onto whole ones; else 0.
     */
    float mPixelsPerUnit = 0.0f;
  };

  static_assert(sizeof(CD3DPrimBatcher::Vertex) == 0x18, "moho::CD3DPrimBatcher::Vertex size must be 0x18");
  static_assert(offsetof(CD3DPrimBatcher::Vertex, mX) == 0x00, "moho::CD3DPrimBatcher::Vertex::mX offset must be 0x00");
  static_assert(offsetof(CD3DPrimBatcher::Vertex, mY) == 0x04, "moho::CD3DPrimBatcher::Vertex::mY offset must be 0x04");
  static_assert(offsetof(CD3DPrimBatcher::Vertex, mZ) == 0x08, "moho::CD3DPrimBatcher::Vertex::mZ offset must be 0x08");
  static_assert(
    offsetof(CD3DPrimBatcher::Vertex, mColor) == 0x0C,
    "moho::CD3DPrimBatcher::Vertex::mColor offset must be 0x0C"
  );
  static_assert(offsetof(CD3DPrimBatcher::Vertex, mU) == 0x10, "moho::CD3DPrimBatcher::Vertex::mU offset must be 0x10");
  static_assert(offsetof(CD3DPrimBatcher::Vertex, mV) == 0x14, "moho::CD3DPrimBatcher::Vertex::mV offset must be 0x14");

  /**
   * The two corner rings of a `DRAW_Rect` border, each top-left, top-right, bottom-right, bottom-left.
   */
  struct DrawRectRing
  {
    std::array<Vector3f, 4> outer;
    std::array<Vector3f, 4> inner;
  };

  /**
   * The corner computation at the head of `DRAW_Rect`. Expands the rectangle spanned from `topLeft` by `widthAxis` and
   * `heightAxis` into the outer and inner corner rings of a border `borderWidth` wide.
   */
  [[nodiscard]] DrawRectRing
  DRAW_RectRing(float borderWidth, const Vector3f& heightAxis, const Vector3f& widthAxis, const Vector3f& topLeft);

  /**
   * Draws one rectangle in prim-batcher space using basis axes and top-left anchor.
   */
  void DRAW_Rect(
    CD3DPrimBatcher* primBatcher,
    float borderWidth,
    const Vector3f& heightAxis,
    const Vector3f& widthAxis,
    const Vector3f& topLeft,
    std::uint32_t color,
    const CHeightField* heightField,
    float elevation
  );

  /**
   * Draws one filled oval band segment strip from inner/outer cosine-sine axes in `color` (FAF FA-Binary-Patches
   * (hooks/HDraw.cpp): 48 segments, and the colour the patch reads from CIRCLE_COLOR).
   */
  void DRAW_Oval(
    CD3DPrimBatcher* primBatcher,
    const Vector3f& center,
    const Vector3f& innerSinAxis,
    const Vector3f& outerCosAxis,
    const Vector3f& outerSinAxis,
    const Vector3f& innerCosAxis,
    std::uint32_t color
  );

  /**
   * `DRAW_Oval`'s segment count: 48 with FAF FA-Binary-Patches (hooks/HDraw.cpp), 20 as shipped.
   */
  inline constexpr std::uint32_t kDrawOvalSegmentCount = 0x30U;

  /**
   * The angle `DRAW_Oval` takes the cosine and sine of for segment `segment`.
   */
  [[nodiscard]] float DRAW_OvalSegmentAngle(std::uint32_t segment) noexcept;

  /**
   * The four axes `DRAW_Circle` hands to `DRAW_Oval`.
   */
  struct DrawOvalAxes
  {
    Vector3f innerSin;
    Vector3f outerCos;
    Vector3f outerSin;
    Vector3f innerCos;
  };

  /**
   * The axis computation of `DRAW_Circle`. Rotates the inner (`radius - bandHalfWidth`) and outer
   * (`radius + bandHalfWidth`) X/Y axes into the plane whose normal is `normal`.
   */
  [[nodiscard]] DrawOvalAxes DRAW_CircleAxes(const Vector3f& normal, float radius, float bandHalfWidth);

  /**
   * Builds rotated inner/outer circle axes from `normal` and delegates to `DRAW_Oval`.
   */
  void DRAW_Circle(
    CD3DPrimBatcher* primBatcher,
    [[maybe_unused]] float unusedFloat0,
    const Vector3f& center,
    const Vector3f& normal,
    [[maybe_unused]] float unusedFloat1,
    [[maybe_unused]] std::uint32_t unusedUInt0,
    [[maybe_unused]] std::uint32_t unusedUInt1,
    [[maybe_unused]] const CHeightField* heightField,
    [[maybe_unused]] bool unusedBool0,
    float radius
  );

  /**
   * Draws a ring `2 * bandHalfWidth` wide of `radius` around `center` in the plane whose normal is `normal`.
   */
  void DRAW_Circle(
    CD3DPrimBatcher* primBatcher,
    const Vector3f& center,
    const Vector3f& normal,
    float radius,
    float bandHalfWidth,
    std::uint32_t color
  );

  /**
   * Sets the band half width and colour the 10-parameter `DRAW_Circle` uses.
   */
  void DRAW_SetCircleStyle(float bandHalfWidth, std::uint32_t color);

  /**
   * Draws one textured quad clipped against `clipRect`, remapping UVs to the clipped area.
   */
  void DRAW_ClippedQuad(
    CD3DPrimBatcher* primBatcher,
    const scfa::Rect2f& quadRect,
    const scfa::Rect2f& uvRect,
    const scfa::Rect2f& clipRect,
    std::uint32_t color
  );

  /**
   * Tiles a unit-UV quad across one source tile range and clips each tile against `clipRect`.
   */
  void DRAW_TiledQuad(
    CD3DPrimBatcher* primBatcher,
    const scfa::Rect2f& clipRect,
    const scfa::Rect2f& tileRect,
    const scfa::Rect2f& outputRect,
    std::uint32_t color
  );
} // namespace moho

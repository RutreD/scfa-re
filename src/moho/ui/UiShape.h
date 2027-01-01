// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation: vector shapes for the interface, drawn by the GPU from a signed distance
// field instead of a picture. A shape is a panel (a box with cut or rounded corners and optional notches in the
// middle of its top and bottom edges), an open line of up to four points, or a circle, and carries its own layers:
// a blurred shadow, a gradient fill with scan lines, a dark rim and a blurred light band inside the outline, and a
// light tube (core and blurred halo) along it. Blurs are Gaussian, as the design's SVG filters. `Bitmap:SetShapes`
// gives a bitmap such layers; the interface's instanced pass (MsdfTextGpuRenderer) draws each as one quad whose pixel
// shader evaluates the field, so a shape is sharp at every size and needs no texture. `UiShapeShade` is the same
// arithmetic on the CPU, for tests and for renderers without that pass.

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

struct lua_State;

namespace moho
{
  enum class UiShapeKind : std::uint32_t
  {
    Box = 0u,
    Line = 1u,
    Circle = 2u,
  };

  /**
   * One shape as the shader reads it (`UiShape` in the HLSL). Lengths in screen pixels, colours ARGB.
   */
  struct UiShapeGpu
  {
    float mOriginX = 0.0f; // the box's top left in the quad's local pixels (the quad's u, v)
    float mOriginY = 0.0f;
    float mSizeX = 0.0f;
    float mSizeY = 0.0f;
    float mCorners[4] = {};   // top left, top right, bottom right, bottom left: > 0 cut, < 0 rounded by -value
    float mNotchHalf = 0.0f;  // half the notch's width at its floor
    float mNotchDepth = 0.0f; // 0: no notches
    float mCoreWidth = 0.0f;  // the light tube's core; 0: no tube
    float mHaloWidth = 0.0f;  // the tube's outer halo: this much wider than the core, blurred by `mHaloBlur`
    std::uint32_t mFillTop = 0u;
    std::uint32_t mFillMid = 0u; // with `mFillMidAt` > 0, a third stop of the vertical gradient
    std::uint32_t mFillBottom = 0u;
    float mFillMidAt = 0.0f;
    std::uint32_t mCoreColor = 0u;
    std::uint32_t mGlowColor = 0u;
    float mHaloBlur = 0.0f;        // Gaussian standard deviation
    float mGlow = 0.0f;            // the tube's intensity, 0..1; 0 draws the core alone, at its own alpha
    std::uint32_t mScanColor = 0u; // a one-pixel line of this colour every `mScanPeriod` pixels inside
    float mScanPeriod = 0.0f;
    std::uint32_t mWashColor = 0u; // a blurred band of light along the outline, kept inside
    float mWashWidth = 0.0f;
    float mWashBlur = 0.0f;
    std::uint32_t mEdgeColor = 0u; // a sharp band along the outline, kept inside (the glass's dark rim)
    float mEdgeWidth = 0.0f;
    float mShadowBlur = 0.0f; // the shape's own outline blurred, in black, under everything
    float mShadowAlpha = 0.0f;
    float mShadowDrop = 0.0f; // how far down the shadow sits
    std::uint32_t mKind = 0u; // UiShapeKind in the low byte, the line's point count in the next
    float mReserved = 0.0f;
    float mPoints[8] = {}; // line points x0 y0 .. x3 y3; a circle's centre x, y and radius
  };
  static_assert(sizeof(UiShapeGpu) == 160, "UiShapeGpu must match the shader's UiShape");
  /**
   * the shader reads the same fields in the same order (kUiShapeHlsl's struct UiShape)
   */
  static_assert(offsetof(UiShapeGpu, mCorners) == 16 && offsetof(UiShapeGpu, mFillTop) == 48);
  static_assert(offsetof(UiShapeGpu, mCoreColor) == 64 && offsetof(UiShapeGpu, mEdgeColor) == 100);
  static_assert(offsetof(UiShapeGpu, mKind) == 120 && offsetof(UiShapeGpu, mPoints) == 128);

  /**
   * One layer as Lua gives it to `Bitmap:SetShapes`, in design units: multiplied by the call's scale, and placed
   * against the control's edges, so it follows the control when it moves or resizes.
   */
  struct UiShapeLayer
  {
    UiShapeKind mKind = UiShapeKind::Box;
    float mInset[4] = {};    // box: left, top, right, bottom distances from the control's edges
    float mBoxWidth = 0.0f;  // > 0: the box is this wide from its left inset, whatever the right one says
    float mBoxHeight = 0.0f; // > 0: this tall from its top inset
    float mCorners[4] = {};  // > 0 cut, < 0 rounded
    float mNotchHalf = 0.0f;
    float mNotchDepth = 0.0f;
    std::uint32_t mFillTop = 0u;
    std::uint32_t mFillMid = 0u;
    std::uint32_t mFillBottom = 0u;
    float mFillMidAt = 0.0f;
    std::uint32_t mScanColor = 0u;
    float mScanPeriod = 3.0f;
    float mCoreWidth = 0.0f;
    float mHaloWidth = 6.0f;
    float mHaloBlur = 3.4f;
    float mGlow = 1.0f;
    std::uint32_t mCoreColor = 0u;
    std::uint32_t mGlowColor = 0u;
    std::uint32_t mWashColor = 0u;
    float mWashWidth = 0.0f;
    float mWashBlur = 9.0f;
    std::uint32_t mEdgeColor = 0u;
    float mEdgeWidth = 0.0f;
    float mShadowBlur = 0.0f;
    float mShadowAlpha = 0.0f;
    float mShadowDrop = 0.0f;
    float mAlpha = 1.0f;
    int mPointCount = 0;
    float mPoints[8] = {}; // line points or circle x, y, radius, in design units from each point's anchor
    // Each point's anchor, x then y: 0 measures from the control's left (top) edge, 1 from its right (bottom) edge,
    // so a line can reach from a top corner to a bottom one and follow the control as it resizes.
    float mAnchors[8] = {};
  };

  /**
   * A line graph drawn as shapes (Bitmap:SetPlot): `mValues` spread evenly across the control, the last of them at
   * its right edge, over `mSlots` places (at least the value count); a value of `mTop` reaches the top.
   */
  struct UiPlot
  {
    std::vector<float> mValues;
    int mSlots = 0;
    float mTop = 1.0f;
    std::uint32_t mLineColor = 0u;
    float mLineWidth = 1.0f;       // design units
    std::uint32_t mFillColor = 0u; // under the line; 0: none
    // Added in our engine implementation (Bitmap:SetBars): filled rectangles in design units from the control's
    // top-left, drawn before the line
    struct Bar
    {
      float mLeft = 0.0f;
      float mTop = 0.0f;
      float mWidth = 0.0f;
      float mHeight = 0.0f;
      std::uint32_t mColor = 0u;
    };
    std::vector<Bar> mBars;
  };

  /**
   * The layers of `plot` on a control `width` x `height` design units: its bars, the fill strips, then the line.
   */
  void UiPlotLayers(const UiPlot& plot, float width, float height, std::vector<UiShapeLayer>& out);

  /**
   * Where one shape's quad goes on screen and what it reads.
   */
  struct UiShapeQuad
  {
    float mLeft = 0.0f;
    float mTop = 0.0f;
    float mRight = 0.0f;
    float mBottom = 0.0f;
    UiShapeGpu mShape{};
    /**
     * Added in our engine implementation: a diagonal two-point line's quad turned along it (screen x, y of the
     * top-left, top-right, bottom-right and bottom-left corners), so the shader runs only near the line; the
     * rectangle above still bounds it and sets the shape's local origin.
     */
    bool mOriented = false;
    float mCorners[8] = {};
    /**
     * Added in our engine implementation: a box that draws nothing deep inside (no fill, scan lines or shadow) has
     * this screen rectangle (left, top, right, bottom) cut out, and is drawn as four strips around it.
     */
    bool mHasHole = false;
    float mHole[4] = {};
    /**
     * Added in our engine implementation: a filled box's middle (screen left, top, right, bottom) where every band,
     * halo and the shadow's edge add exactly nothing, so UiShapeInteriorShade gives what UiShapeShade gives there.
     */
    bool mHasInterior = false;
    float mInterior[4] = {};
  };

  /**
   * Reads one layer table (`kind`, `l t r b` insets, `w h` sizes, `cut`, `round`, `notch`, `fill`, `fillMidAt`, `scan`,
   * `scanPeriod`, `line`, `core`, `glow`, `halo`, `haloBlur`, `intensity`, `wash`, `washColor`, `washAlpha`,
   * `washBlur`, `edge`, `edgeColor`, `shadow`, `shadowAlpha`, `shadowDrop`, `alpha`, `points`, `anchor`) at
   * `index`. False with `why` set when a field is wrong.
   */
  [[nodiscard]] bool UiShapeLayerFromLua(lua_State* L, int index, UiShapeLayer& layer, std::string& why);

  /**
   * The quad and shape for `layer` on a control at left, top, right, bottom, with design units times `scale`.
   */
  [[nodiscard]] bool UiShapeBuild(
    const UiShapeLayer& layer,
    float left,
    float top,
    float right,
    float bottom,
    float scale,
    UiShapeQuad& out
  );

  /**
   * Screen pixels per design unit for every `Bitmap:SetShapes` layer, times the call's own scale: the interface's
   * scale (ScfaUi_ShapeScale), so a change of UI scale reaches every shape without Lua touching each.
   */
  [[nodiscard]] float UiShapeGlobalScale();
  void UiShapeSetGlobalScale(float scale);

  /**
   * Signed distance from the shape's outline at local pixel x, y: negative inside (a line's: from its centre).
   */
  [[nodiscard]] float UiShapeDistance(const UiShapeGpu& shape, float x, float y);

  /**
   * Straight-alpha RGBA (0..1) of the shape at local pixel x, y, as the shader draws it with one pixel per unit.
   */
  void UiShapeShade(const UiShapeGpu& shape, float x, float y, float rgba[4]);

  /**
   * Added in our engine implementation: UiShapeShade inside UiShapeQuad::mInterior, where only the fill, the scan
   * lines and the shadow under the box are left (the shader's UiShapeInteriorShade).
   */
  void UiShapeInteriorShade(const UiShapeGpu& shape, float x, float y, float rgba[4]);

  /**
   * Added in our engine implementation: the rectangle (screen left, top, right, bottom) where two filled boxes drawn
   * in that order, with only the `between` hollow ones in between, both shade only their middles and the hollow ones
   * draw nothing, so one pass may shade both there. False when there is none at least 64 pixels a side.
   */
  [[nodiscard]] bool UiShapeMergeMiddle(
    const UiShapeQuad& lower,
    const UiShapeQuad* between,
    std::size_t betweenCount,
    const UiShapeQuad& upper,
    float rect[4]
  );

  /**
   * The shader functions `UiShapeDistance` and `UiShapeShade` mirror, for the interface's pixel shader.
   */
  extern const char kUiShapeHlsl[];
} // namespace moho

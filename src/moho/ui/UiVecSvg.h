// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation: compiles the interface's SVG pictures into layers, paints and segments that the
// GPU draws at any size: the drawings of data/scfa/svg, the launcher's icons (UiDrawings.h) and what Lua writes while
// the interface runs. It takes a part of SVG; anything else is refused with a reason, and the caller draws the picture
// as a texture instead.

#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "moho/ui/UiVecFormat.h"

namespace moho
{
  struct UiVecPointD
  {
    double x = 0.0;
    double y = 0.0;
    bool operator==(const UiVecPointD&) const = default;
  };

  /**
   * A quadratic Bezier in picture units (a line has its middle as control point).
   */
  struct UiVecQuadD
  {
    UiVecPointD p[3];
  };

  struct UiVecCompiledPaint
  {
    UiVecPaintKind kind = UiVecPaintKind::Solid;
    std::uint32_t color0 = 0u;
    std::uint32_t color1 = 0u;
    double opacity = 1.0;
    double ends[4] = {};                                 // a gradient's x0 y0 x1 y1
    std::vector<std::pair<double, std::uint32_t>> stops; // offset, ARGB; empty unless a gradient
  };

  struct UiVecCompiledLayer
  {
    UiVecLayerKind kind = UiVecLayerKind::FillNonZero;
    std::uint32_t paint = 0u; // index into the picture's paints
    double halfWidth = 0.0;
    std::vector<UiVecQuadD> quads;
    double bounds[4] = {};
    double blur = 0.0;
    std::uint32_t group = 0u;
    double groupOpacity = 1.0;
  };

  struct UiVecCompiled
  {
    double viewBox[4] = {};
    std::vector<UiVecCompiledLayer> layers;
    std::vector<UiVecCompiledPaint> paints;
  };

  inline constexpr double kUiVecTolerance = 1.0 / 64.0;

  /**
   * `text` (one SVG document) as layers and paints, or why it can't be; `name` only names it in the reason. With
   * `target` (x, y, width, height) the document's view box is stretched onto it and the picture is in its units.
   */
  [[nodiscard]] std::expected<UiVecCompiled, std::string> UiVecCompileSvg(
    std::string_view text,
    std::string_view name,
    double tolerance = kUiVecTolerance,
    const double* target = nullptr
  );

  /**
   * A pack (UiVecFormat.h) of `pictures`, sorted by name; or why not (a point too far
   * outside its viewBox).
   */
  [[nodiscard]] std::expected<std::vector<std::uint8_t>, std::string>
  UiVecBuildPack(std::span<const std::pair<std::string, UiVecCompiled>> pictures);
  /**
   * The same, from names and pictures kept elsewhere.
   */
  [[nodiscard]] std::expected<std::vector<std::uint8_t>, std::string>
  UiVecBuildPack(std::span<const std::pair<std::string_view, const UiVecCompiled*>> pictures);
} // namespace moho

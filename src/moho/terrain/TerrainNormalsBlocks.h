// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <cstddef>
#include <string>
#include <string_view>
#include <utility>

/**
 * Added in our engine implementation (ren_WeatherSnowRateNormals): source-level patch of FAF's terrain.fx, with
 * terrain_tess.fx on its end or without, that lets the ground's normals be worked out once for a block of 2x2 pixels
 * under lying snow, which is drawn in the same blocks (moho/render/SnowBlocks.h).
 *
 * The normal is then the one of the pixel whose snow is worked out in this frame: the shader moves its coordinates from
 * the middle of the block to that pixel, and reads its textures one mip level finer, as the steps between two blocks
 * are twice those between two pixels. Drawn pixel by pixel the shaders give what they gave, bit for bit.
 *
 * Pure text in, text out. A source the patch does not recognise is left untouched, and the normals keep every pixel.
 */
namespace moho::terrain
{
  /**
   * Goes before the first shader of the ground's normals.
   */
  inline constexpr std::string_view kNormalsBlocksHelper = R"FX(
// ren_WeatherSnowRateNormals: where one normal is worked out for a block of 2x2 pixels, how far the pixel it is of lies
// from the block's middle, in sides of the block.
float4 ScfaNormalsPlace = float4(0, 0, 0, 0);
static float ScfaNormalsFiner = 0.0;

VS_OUTPUT ScfaNormalsPlaced(VS_OUTPUT ground)
{
    if (abs(ddx_fine(ground.mPos.x)) > 1.5) {
        ground.mTexWT += ScfaNormalsPlace.x * ddx(ground.mTexWT) + ScfaNormalsPlace.y * ddy(ground.mTexWT);
        ScfaNormalsFiner = -1.0;
    }
    return ground;
}

float4 ScfaNormalsRead(sampler layer, float2 at)
{
    return tex2Dbias(layer, float4(at, 0.0, ScfaNormalsFiner));
}

)FX";

  /**
   * The normals techniques the patch covers; the maps' newer ones keep every pixel.
   */
  [[nodiscard]] inline bool NormalsTechniqueTakesBlocks(
    const std::string_view technique
  ) noexcept
  {
    return technique == "TTerrainNormals" || technique == "TTerrainNormalsXP";
  }

  /**
   * Patches `source` in place; false, and nothing changed, when it isn't the text the patch knows.
   */
  [[nodiscard]] inline bool PatchNormalsInBlocks(
    std::string& source
  )
  {
    constexpr std::size_t kNone = std::string::npos;
    const auto once = [](const std::string& text, const std::string_view what) {
      const std::size_t at = text.find(what);
      return at != kNone && text.find(what, at + what.size()) == kNone ? at : kNone;
    };
    if (source.find("ScfaNormalsPlace") != kNone) {
      return false;
    }
    std::string text = source;
    for (const std::string_view shader : {"float4 TerrainNormalsXP(", "float4 TerrainNormalsPS("}) {
      const std::size_t at = once(text, shader);
      const std::size_t close = at != kNone ? text.find(')', at) : kNone;
      const std::size_t open = close != kNone ? text.find('{', close) : kNone;
      std::size_t end = open != kNone ? text.find('}', open) : kNone; // neither has a block of its own
      if (end == kNone || text.find('{', open + 1U) < end) {
        return false;
      }
      // the one parameter: "VS_OUTPUT name"
      std::string_view parameter = std::string_view(text).substr(at + shader.size(), close - at - shader.size());
      const std::size_t first = parameter.find_first_not_of(' ');
      const std::size_t last = parameter.find_last_not_of(' ');
      constexpr std::string_view kType = "VS_OUTPUT ";
      if (first == kNone || parameter.substr(first, kType.size()) != kType) {
        return false;
      }
      const std::string name(parameter.substr(first + kType.size(), last + 1U - first - kType.size()));
      if (name.empty() || name.find_first_of(" ,:") != kNone) {
        return false;
      }
      constexpr std::string_view kRead = "tex2D(";
      constexpr std::string_view kOurs = "ScfaNormalsRead(";
      int reads = 0;
      for (std::size_t p = text.find(kRead, open); p < end; p = text.find(kRead, p + kOurs.size())) {
        text.replace(p, kRead.size(), kOurs);
        end += kOurs.size() - kRead.size();
        ++reads;
      }
      if (reads < 2) {
        return false;
      }
      text.insert(open + 1U, "\n    " + name + " = ScfaNormalsPlaced(" + name + ");");
    }
    // the tessellated ground's shaders take the slope of its relief at the same pixel
    for (const std::string_view shader :
         {"TerrainTessTilt(TerrainNormalsPS(inV), inV.mTexWT.xzy)",
          "TerrainTessTilt(TerrainNormalsXP(inV), inV.mTexWT.xzy)"}) {
      constexpr std::string_view kPlace = "inV.mTexWT";
      if (const std::size_t at = once(text, shader); at != kNone) {
        text.replace(at + shader.find(kPlace), 3U, "ScfaNormalsPlaced(inV)");
      } else if (text.find("float4 TerrainTessTilt(") != kNone) {
        return false;
      }
    }
    const std::size_t before = std::min(text.find("float4 TerrainNormalsPS("), text.find("float4 TerrainNormalsXP("));
    const std::size_t input = text.find("struct VS_OUTPUT");
    if (input == kNone || input > before) {
      return false;
    }
    text.insert(before, kNormalsBlocksHelper);
    source = std::move(text);
    return true;
  }
} // namespace moho::terrain

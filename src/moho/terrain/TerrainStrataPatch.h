// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <string>

/**
 * Added in our engine implementation (ren_TerrainStrataSkip): source-level patch of FAF's terrain.fx that lets the
 * ground's normal and colour shaders read only the layers that show at a pixel.
 *
 * Those shaders read every layer's texture (up to eight, with anisotropic filtering) and then blend them one after
 * another by the map's masks: `albedo = lerp(albedo, stratum0Albedo, mask0.x)`. Where a mask is 0 the blend returns
 * what it was given, exactly, and most of a map shows one to three layers. The patch puts each layer's read behind its
 * mask:
 *
 *   float4 stratum0Albedo = 0; [branch] if (ScfaStratumShown(mask0.x)) stratum0Albedo = tex2D(...);
 *
 * ScfaStratumShown answers for the 2 x 2 pixel block, so all four pixels read the layer or none does, and the reads
 * that stay pick the mip level they did before. A layer is only put behind its mask when the text proves that nothing
 * but its blend uses it, that the mask is finished by then and that the blend function ignores the layer at weight 0; a
 * layer or a shader for which it doesn't is left as it is.
 * TTerrain and TTerrainXP give the same values bit for bit; the compiler may order the arithmetic of the normals in the
 * Terrain0xx-2xx shaders differently, which moves them by a few millionths, far below a step of their 8-bit target.
 *
 * Pure text in, text out; no engine headers. A source the patch does not recognise is left untouched.
 */
namespace moho::terrain
{
  struct TerrainStrataPatchResult
  {
    bool patched = false;
    int shaders = 0;   // shaders with at least one layer behind its mask
    int reads = 0;     // layer reads (textures and heights) behind their masks
    std::string error; // why nothing was patched, when `patched` is false
  };

  /**
   * `check` gives a skipped layer a glaring colour instead of 0: the picture stays the same only if the skip is right.
   */
  TerrainStrataPatchResult PatchTerrainStrataSkip(std::string& source, bool check);
} // namespace moho::terrain

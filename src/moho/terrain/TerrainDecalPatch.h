// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <string>

/**
 * Added in our engine implementation (ren_DecalEarlyOut): source-level patch of FAF's terrain.fx that lets the albedo
 * decal shaders (DecalsPS, DecalAlbedoXP) stop before their lighting where the decal leaves the ground as it is.
 *
 * Both blend with SrcAlpha / InvSrcAlpha, so a pixel whose output alpha (the decal's albedo alpha times its mask times
 * DecalAlpha) is 0 keeps the colour under it exactly; such pixels are most of a decal's rectangle (the round scorch in
 * its square, the soft border of a painted road). The patch discards them before the lighting, but only when all four
 * pixels of the 2 x 2 block have weight 0, so the texture reads of the pixels that stay keep their derivatives on every
 * renderer. The weight is the shader's own expression, read from its return statement; a function whose text is not the
 * one expected is left as it is.
 *
 * Pure text in, text out; no engine headers. A source the patch does not recognise is left untouched.
 */
namespace moho::terrain
{
  struct TerrainDecalPatchResult
  {
    bool patched = false;
    int sites = 0;     // decal shaders that got the early-out
    std::string error; // why nothing was patched, when `patched` is false; otherwise the functions that were skipped
  };

  TerrainDecalPatchResult PatchTerrainDecalEarlyOut(std::string& source);
} // namespace moho::terrain

// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>
#include <string>

namespace moho::meshbones
{
  /**
   * Added in our engine implementation (`ren_MeshBoneTexture`): mesh.fx reads a model's bones from the two 80-entry
   * constant arrays `transPalette` and `rotPalette`, so a draw of skinned models carries 80 / bones of them and every
   * draw of every pass computes and sends its models' bones again. Every unit is drawn skinned. The patch makes the
   * effect read the bones from the bone palette texture instead (`HardwareMeshBatch`, which fills it once for each set
   * of batches and lets a draw carry as many models as fit its vertex stream): each read of the two arrays becomes a
   * read of the texture, and each bone index takes its model's place in the texture from `anim.x` (high byte) and
   * `anim.y`, counted in `kPlaceBones` bones so two bytes reach 262,144 of them. Applied to the text mesh.fx is built
   * from, after every other patch, on the Direct3D 10 dialect backends while the switch is on; switching rebuilds
   * mesh.fx.
   */
  extern bool ren_MeshBoneTexture;

  /**
   * Bones to one place of the patched effect's bone palette texture.
   */
  inline constexpr std::uint32_t kPlaceBones = 4;

  struct PatchResult
  {
    bool patched = false;
    int indexSites = 0;   // bone index expressions that now carry the base's high byte
    int paletteReads = 0; // reads of the two arrays that now read the texture
    std::string error;
  };

  /**
   * Patches `source` (mesh.fx as it is about to be built); leaves it unchanged and says why when it can't.
   */
  PatchResult PatchMeshEffect(std::string& source);

  /**
   * A hash of the text the patch adds, for the name of the built effect's cache.
   */
  [[nodiscard]] std::uint32_t PatchHash() noexcept;

  /**
   * Whether mesh.fx should be built with the patch now.
   */
  [[nodiscard]] bool Wanted();

  /**
   * mesh.fx was built while the switch was `wanted`.
   */
  void SetBuilt(bool wanted);

  /**
   * The mesh.fx just built carries the patch, or not.
   */
  void SetPatched(bool patched);

  /**
   * Bones to one place of the loaded mesh.fx's bone palette texture: `kPlaceBones` with the patch, else 1.
   */
  [[nodiscard]] std::uint32_t PlaceBones() noexcept;

  /**
   * Rebuilds mesh.fx when the switch no longer matches the built effect; true when it did.
   */
  bool ApplyLive();
} // namespace moho::meshbones

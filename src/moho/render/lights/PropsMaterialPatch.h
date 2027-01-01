// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <string>

namespace moho::lights
{
  /**
   * Added in our engine implementation (`ren_PropsGgx`, issue #512 item 4): FAF's NormalMappedPS (mesh.fx: props drawn
   * as NormalMappedAlpha, trees as UndulatingNormalMappedAlpha, the old TMeshAlpha props) lights its surface with a
   * broad Phong lobe (NormalMappedPhongCoeff * pow(phongAmount, 2) * specular.g) and an unfiltered environment
   * reflection (texCUBE * specular.r), while units at high fidelity take PBR()'s GGX lobe. The patch gives
   * NormalMappedPS the sun's GGX lobe (roughness from the gloss in specular.g, a dielectric's 0.04 facing reflectance:
   * props have no metal mask) and an environment reflection filtered by that roughness, as PBR() reads it. The other
   * users of the same lines (the Nomads and cloak shaders) are left alone, and so are wrecks (WreckagePS has no
   * highlight by design). Units of medium fidelity also draw with NormalMappedPS (with maskAlbedo set): they keep the
   * Phong lobe (#512 item 5). Applied when mesh.fx is built while the switch is on (Direct3D 10 dialect backends);
   * switching rebuilds mesh.fx.
   */
  extern int ren_PropsGgx;

  struct PropsPatchResult
  {
    bool patched = false;
    std::string error;
  };

  /**
   * Patches NormalMappedPS in `source` (FAF's mesh.fx); leaves it unchanged and says why when an anchor is missing.
   */
  PropsPatchResult PatchPropsMaterial(std::string& source);

  /**
   * Whether mesh.fx should be built with the patch now.
   */
  bool PropsGgxWanted();

  /**
   * mesh.fx was built with (true) or without the patch while the switch was `wanted`.
   */
  void SetPropsGgxBuilt(bool wanted);

  /**
   * Rebuilds mesh.fx when the switch no longer matches the built effect; true when it did.
   */
  bool ApplyPropsGgxLive();
} // namespace moho::lights

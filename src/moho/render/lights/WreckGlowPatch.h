// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <string>

namespace moho::lights
{
  /**
   * Added in our engine implementation (`ren_WreckGlow`): a fresh wreck glows orange along its burnt cracks and cools
   * to dark in about nine seconds of game time. The patch adds it to WreckagePS (mesh.fx), which gets the wreck's age.
   * The wrecks a map places and those older than that when first seen stay dark (UserEntity::CreateMeshInstance).
   */
  extern int ren_WreckGlow;

  /**
   * Patches the wreck shaders in `source` (mesh.fx); unchanged, with the reason in `error`, when a line is missing.
   */
  [[nodiscard]] bool PatchWreckGlow(std::string& source, std::string& error);

  /**
   * mesh.fx was built with (true) or without the patch.
   */
  void SetWreckGlowBuilt(bool wanted);

  /**
   * Rebuilds mesh.fx when the switch no longer matches the built effect; true when it did.
   */
  bool ApplyWreckGlowLive();
} // namespace moho::lights

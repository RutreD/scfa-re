// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <string>

// Added in our engine implementation: source-level patches that keep bright effects readable in the floating-point
// frame of `ren_Hdr` (EffectCover.h binds them). Pure text in, text out, on the text about to be
// compiled, for the backends that build the Direct3D 10 effect dialect (Direct3D 11, 12 and Vulkan) only. Text a patch
// does not know is left as it is, with the reason in `error`.
//
// Why: an 8-bit head cuts every shader's output and every sum to 0..1. A floating-point frame does neither, so
//   - an additive effect stacks on bright ground without a limit, until a fight is one white area;
//   - the exclusion blend of some beams, src * (1 - dst) + dst * (1 - src), turns negative over ground above 1;
//   - a shield whose shader gives a colour and an alpha above 1 burns to white.

namespace moho::effectcover
{
  struct PatchResult
  {
    bool patched = false;
    int shaders = 0;    // the pixel shaders wrapped
    int techniques = 0; // the techniques added (particles) or changed (shields)
    std::string error;
  };

  /**
   * The end of a covered technique's name: `<name>_HDR` beside every `<name>`.
   */
  inline constexpr const char* kTwinSuffix = "_HDR";

  /**
   * particle.fx: an `_HDR` twin for every ADD and MODULATE2XINVERSE technique, their `_LR` and `_XV` forms included. A
   * twin lays its light over the ground with a coverage (`HdrCover.x` of its brightness); the rest is untouched.
   */
  [[nodiscard]] PatchResult PatchParticleCover(std::string& source);

  /**
   * mesh.fx: the shield bubbles, their hits and the personal shields keep their colour and stay at or below 1 while
   * `HdrShield.x` is 1. With HdrShield at its default of 0 the picture on an 8-bit target is the same as before.
   */
  [[nodiscard]] PatchResult PatchShieldCover(std::string& source);

  /**
   * frame.fx: `TScfaFrameAddRoom`, the bloom added into the room left up to white (`GlowRoom` its limit).
   */
  [[nodiscard]] PatchResult PatchBloomRoom(std::string& source);
} // namespace moho::effectcover

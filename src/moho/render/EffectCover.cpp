// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/render/EffectCover.h"

#include <algorithm>

#include "scfa/gal/EffectVariable.hpp"
#include "moho/console/CConCommand.h"
#include "moho/particles/ParticleEffectPatch.h"
#include "moho/render/HdrRenderer.h"
#include "moho/render/d3d/ShaderVar.h"

namespace moho::effectcover
{
  static float ren_HdrEffectCover = 0.6f;
  static TConVar<float> gTConVar_ren_HdrEffectCover(
    "ren_HdrEffectCover",
    "With ren_Hdr, how much of the ground under a bright additive effect (beam, explosion, weapon glow, trail) its own "
    "light covers, 0 to 1 (0.6 by default): a fight on bright sand keeps its colours and ends at a limit instead of "
    "burning to white, and the beams with an inverting blend keep their colour over snow. Dark ground hardly changes. "
    "0 only adds, as before.",
    &ren_HdrEffectCover
  );

  static float ren_HdrShieldSoft = 0.4f;
  static TConVar<float> gTConVar_ren_HdrShieldSoft(
    "ren_HdrShieldSoft",
    "With ren_Hdr, shields keep their own colour: they stay at or below white and lose this share of the white in "
    "their bright parts, 0.01 to 1 (0.4 by default). 0 draws them as before, with rims far above white on bright "
    "ground.",
    &ren_HdrShieldSoft
  );

  static float ren_HdrBloomRoom = 0.6f;
  static TConVar<float> gTConVar_ren_HdrBloomRoom(
    "ren_HdrBloomRoom",
    "With ren_Hdr, how much of the room between a pixel and white the bloom (ren_Bloom, ren_BloomWide, ren_HdrBloom) "
    "may fill, 0 to 1 (0.6 by default): dark ground glows as it should, bright ground never turns white. 0 adds the "
    "bloom without a limit, as before.",
    &ren_HdrBloomRoom
  );

  namespace
  {
    /**
     * Never destroyed: an effect unlinks its shader variables when it goes, which may be after static destruction.
     */
    struct Vars
    {
      ShaderVar cover{};
      ShaderVar shield{};
      ShaderVar room{};

      Vars()
      {
        RegisterShaderVar("HdrCover", &cover, "particle");
        RegisterShaderVar("HdrShield", &shield, "mesh");
        RegisterShaderVar("GlowRoom", &room, "frame");
      }
    };

    Vars& GetVars()
    {
      static Vars* const vars = new Vars();
      return *vars;
    }

    bool sTwinsBuilt = false;
    bool sBloomRoomBuilt = false;
    float sCover = 0.0f; // of the view bound last
  } // namespace

  bool Wanted() noexcept
  {
    return !ParticleAdditionsDisabled();
  }

  void SetTwinsBuilt(
    const bool built
  ) noexcept
  {
    sTwinsBuilt = built;
  }

  void BindView(
    const bool hdrView
  )
  {
    Vars& vars = GetVars();
    const float cover = hdrView ? std::clamp(ren_HdrEffectCover, 0.0f, 1.0f) : 0.0f;
    const float soft = hdrView ? std::clamp(ren_HdrShieldSoft, 0.0f, 1.0f) : 0.0f;
    sCover = cover;
    if (vars.cover.Exists()) {
      const float values[4] = {cover, 0.0f, 0.0f, 0.0f};
      vars.cover.mEffectVariable->SetVector(values);
    }
    if (vars.shield.Exists()) {
      const float values[4] = {soft > 0.0f ? 1.0f : 0.0f, soft, cover, hdrView ? 1.0f : 0.0f};
      vars.shield.mEffectVariable->SetVector(values);
    }
  }

  bool UsesTwin(
    const std::int32_t blendMode
  ) noexcept
  {
    // 2 is the exclusion blend, 3 the additive one; the others already cover what they are drawn over
    return sTwinsBuilt && (blendMode == 2 || blendMode == 3) && Cover() > 0.0f;
  }

  float Cover() noexcept
  {
    return HdrRenderer::Get().InView() ? sCover : 0.0f;
  }

  float BloomRoom() noexcept
  {
    return Wanted() ? std::clamp(ren_HdrBloomRoom, 0.0f, 1.0f) : 0.0f;
  }

  void SetBloomRoomBuilt(
    const bool built
  ) noexcept
  {
    sBloomRoomBuilt = built;
  }

  bool BindBloomRoom(
    const float room
  )
  {
    ShaderVar& var = GetVars().room;
    if (!(room > 0.0f) || !sBloomRoomBuilt || !var.Exists()) {
      return false;
    }
    var.mEffectVariable->SetFloat(room);
    return true;
  }
} // namespace moho::effectcover

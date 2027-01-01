// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/render/shadow/GroundSunOnce.h"

#include "moho/console/CConCommand.h"
#include "moho/render/Shadow.h"
#include "moho/render/d3d/ShaderVar.h"
#include "moho/render/shadow/GroundSunMath.h"
#include "moho/render/shadow/ShadowFilter.h"
#include "moho/terrain/TerrainShaderVars.h"
#include "moho/terrain/TerrainTessellation.h"

namespace moho::groundsun
{
  bool ren_GroundSunOnce = true;
  bool ren_GroundSunSnow = true;

  static TConVar<bool> gTConVar_ren_GroundSunOnce(
    "ren_GroundSunOnce",
    "With Shadow Filtering on (Direct3D 12, Vulkan): the ground's sun shadow is worked out once a frame per pixel and "
    "the decals, splats and dynamic lights drawn over the ground take it from there (1, the default), or each of them "
    "works it out again (0). The picture is the same.",
    &ren_GroundSunOnce
  );

  static TConVar<bool> gTConVar_ren_GroundSunSnow(
    "ren_GroundSunSnow",
    "With ren_GroundSunOnce: the lying snow takes the ground's stored sun shadow too (1, the default), or looks it "
    "up itself for every pixel of snow (0). The picture is the same.",
    &ren_GroundSunSnow
  );

  namespace
  {
    struct SunVars
    {
      ShaderVar reuse{};
      ShaderVar matrix{};
      SunVars()
      {
        RegisterShaderVar("ScfaGroundSun", &reuse, "terrain");
        RegisterShaderVar("ScfaGroundSunMatrix", &matrix, "terrain");
      }
    };

    SunVars& Vars()
    {
      static SunVars vars;
      return vars;
    }

    bool gStored = false;

    /**
     * Written on every call: an effect built again starts with its own value.
     */
    void SetReuse(
      const bool on
    )
    {
      const float value[4] = {on ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f};
      SetShaderVarMem(Vars().reuse, 4U, value);
    }
  } // namespace

  bool Wanted(
    const Shadow& shadow
  )
  {
    if (!ren_GroundSunOnce || !shadowfilter::Active() || !shadow.mShadowCameraValid || ren_TerrainTessellation) {
      return false;
    }
    SunVars& vars = Vars();
    // only the terrain effect patched for Direct3D 12 and Vulkan declares them, with the pass
    return vars.reuse.Exists() && vars.matrix.Exists() && ParallelLight(&shadow.mCamera.viewProjection.r[0].x);
  }

  void Stored(
    const Shadow& shadow
  )
  {
    VMatrix4 worldFromCoords{};
    WorldFromShadowCoords(&shadow.mCamera.inverseViewProjection.r[0].x, &worldFromCoords.r[0].x);
    Vars().matrix.SetMatrix4x4(&worldFromCoords);
    gStored = true;
  }

  void Drop()
  {
    gStored = false;
    SetReuse(false);
  }

  bool IsStored()
  {
    return gStored;
  }

  void Reuse(
    const bool on
  )
  {
    SetReuse(on && gStored && ren_GroundSunOnce);
  }

  bool StoredFine()
  {
    return ren_GroundSunSnow;
  }

  void ReuseForSnow(
    const bool on
  )
  {
    Reuse(on && ren_GroundSunSnow);
  }
} // namespace moho::groundsun

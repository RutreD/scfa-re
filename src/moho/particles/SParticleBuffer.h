// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include "legacy/containers/Vector.h"
#include "moho/particles/BeamRenderHelpers.h"
#include "moho/particles/SWorldBeam.h"
#include "moho/particles/SWorldEnvironment.h"
#include "moho/particles/SWorldLight.h"
#include "moho/particles/SWorldParticle.h"
#include "moho/particles/SWorldTrail.h"

namespace moho
{
  /**
   * Holds the particle, trail and beam lanes, then the dynamic light lane
   * (added in our engine implementation).
   */
  struct SParticleBuffer
  {
    /**
     * Initializes the three submit lanes to empty legacy-vector state.
     */
    SParticleBuffer();

    /**
     * Sparse drawing metadata. Placement at a bone, an impact, and an emitter
     * attached for its whole life can all use the same texture and blueprint.
     */
    struct GroundAttachment
    {
      std::size_t index;
      std::int32_t entity;
      int bone;
      int group;
    };
    fa::vector<GroundAttachment> mGroundAttachments;
    fa::vector<SWorldParticle> mParticles;
    fa::vector<SWorldTrail> mTrails;
    fa::vector<SWorldBeam> mBeams;
    fa::vector<SWorldLight> mLights; // added in our engine implementation: Lua lights of this tick (visual only)
    /**
     * Added in our engine implementation: what the sim's scripts ask of the map environment (visual only).
     */
    fa::vector<SWorldEnvironment> mEnvironment;
  };
} // namespace moho

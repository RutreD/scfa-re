// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "moho/core/TypePool.h"
#include <cstddef>
#include <cstdint>

#include "scfa/core/reflection/Reflection.h"
#include "moho/effects/rendering/CEffectImpl.h"
#include "moho/entity/SEntAttachInfo.h"
#include "moho/particles/SWorldBeam.h"

namespace moho
{
  struct GeomCamera3;
  struct RBeamBlueprint;
  struct SCreateBeamParams;

  /**
   * Added in our engine implementation: `efx_BeamCullAtDraw` (1 by default). A beam the focus army sees is queued
   * whatever the sim's cameras show, and its depth and view tests run when it is drawn, against the camera on screen.
   * The sim runs beats ahead of the screen (sim_ReplayLead), so a test there left out beams for about a second after
   * the camera zoomed in. 0 tests against the sim's cameras only.
   */
  extern bool efx_BeamCullAtDraw;

  class CEfxBeam : public CEffectImpl
  {
  public:
    SCFA_TYPE_POOLED(
      CEfxBeam
    ) // Added in our engine implementation (sim_TypePools): its own dense pool

    static scfa::RType* sType;

    /**
     * Initializes default effect, attachment, and beam payload state.
     */
    CEfxBeam();

    /**
     * Constructs a blueprint-driven beam effect bound to `manager`: chains the manager-bound CEffectImpl base ctor,
     * seeds the endpoint attach-info to the detached beam-end default, sizes the effect parameter/texture/string lanes.
     */
    CEfxBeam(CEffectManagerImpl* manager, const RBeamBlueprint* blueprint, int armyIndex);

    /**
     * Create-params beam ctor. Chains the manager-bound CEffectImpl base ctor using the request's army/script token,
     * seeds the endpoint attach-info to the detached beam-end default, sizes the effect parameter/texture/string lanes.
     */
    CEfxBeam(CEffectManagerImpl* manager, const SCreateBeamParams& params);

    /**
     * Releases beam texture lanes and detaches endpoint weak-link ownership.
     */
    ~CEfxBeam() override;

    void MemberDeserialize(scfa::ReadArchive* archive);

    void MemberSerialize(scfa::WriteArchive* archive) const;

    /**
     * Per-frame beam tick: ages lifetime (destroying expired beams), refreshes endpoint transforms, queues the beam
     * payload when a camera can see it, and draws debug cap segments when dbg_EfxBeams is set.
     */
    void OnTick() override;

    /**
     * Applies camera-frustum and focused-army recon visibility tests for this
     * beam and updates cached `mVisible` state when re-evaluation is due.
     */
    [[nodiscard]] bool CanSeeCam(const GeomCamera3* camera);

    /**
     * The depth and view part of CanSeeCam, with no state change. Added in our engine implementation.
     */
    [[nodiscard]] bool PassesCameraTests(const GeomCamera3* camera) const;

    /**
     * The focus army part of CanSeeCam: re-checks its sight every fifth tick. Added in our engine implementation.
     */
    [[nodiscard]] bool FocusArmySees();

    /**
     * Rebuilds beam render parameters from effect params, rebinding beam
     * textures and width/scroll/repeat lanes.
     */
    void Reset();

    /**
     * Updates beam endpoint transforms from current attachment state and
     * handles detach/destroy paths for invalid source attachments.
     */
    [[nodiscard]] bool Update();

    /**
     * Binds source attachment lanes through `SetBone`, stores end weak-target
     * ownership, and clamps negative end-bone indices to zero.
     */
    void AttachEntityToEntity(
      Entity* sourceEntity,
      std::int32_t sourceBoneIndex,
      Entity* targetEntity,
      std::int32_t targetBoneIndex
    );

    /**
     * Returns the cached reflection descriptor for `CEfxBeam`.
     */
    [[nodiscard]]
    static scfa::RType* StaticGetClass();

  public:
    SEntAttachInfo mEnd;
    SWorldBeam mBeam;
    bool mIsNew;
    std::int32_t mBlendMode;
    bool mVisible;
    std::uint32_t mLastUpdate;
  };
} // namespace moho

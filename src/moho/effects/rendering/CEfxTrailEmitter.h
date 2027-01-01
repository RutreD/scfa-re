// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "moho/core/TypePool.h"
#include <cstddef>
#include <cstdint>

#include "moho/effects/rendering/CEffectImpl.h"
#include "moho/math/Vector3.h"

namespace scfa
{
  class ReadArchive;
  class RType;
  class WriteArchive;
} // namespace scfa

namespace moho
{
  struct GeomCamera3;
  struct RTrailBlueprint;

  /**
   * Runtime trail-emitter effect implementation.
   */
  class CEfxTrailEmitter : public CEffectImpl
  {
  public:
    SCFA_TYPE_POOLED(
      CEfxTrailEmitter
    ) // Added in our engine implementation (sim_TypePools): its own dense pool

    static scfa::RType* sType;

    /**
     * Resolves the concrete trail descriptor for reflected pointer writes.
     */
    [[nodiscard]] scfa::RType* GetClass() const override;

    /**
     * Default-constructs one trail-emitter instance: chains to `CEffectImpl::CEffectImpl()`, binds the
     * `CEfxTrailEmitter` vtable.
     */
    CEfxTrailEmitter();

    /**
     * Blueprint-driven trail-emitter ctor bound to `manager`: chains the manager-bound CEffectImpl base ctor, stores
     * the trail blueprint, sizes the effect parameter/texture/string lanes, then seeds the initial emit `position`.
     */
    CEfxTrailEmitter(CEffectManagerImpl* manager, const float* position, RTrailBlueprint* blueprint, int armyIndex);

    /**
     * No-op invalidation lane used by the trail-emitter vtable.
     */
    void Invalidate(std::int32_t paramIndex, std::int32_t valueCount) override;

    /**
     * Destroys the trail effect when lifetime is exhausted or when a required
     * attachment target disappears/is destroy-queued.
     */
    [[nodiscard]] bool ProcessLifetime();

    /**
     * Inverse of `MemberSerialize`: reads base `CEffectImpl` state, trail blueprint pointer, trail timing lanes, one
     * Vector3 payload lane, and visibility/update flags
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    /**
     * Serializes base effect state, trail blueprint pointer, trail timing
     * lanes, one Vector3 payload lane, and visibility/update flags.
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;

    /**
     * Applies trail LOD/frustum checks and focused-army recon visibility probe
     * for one camera.
     */
    [[nodiscard]] bool CanSeeCam(const GeomCamera3* camera);

    /**
     * Per-frame trail tick: lifetime/visibility gate, active-emitter stat bump,
     * catch-up segment clamp to min(bp->TrailLength, 24).
     */
    void OnTick() override;

    /**
     * Added in our engine implementation (`sim_ParallelEffects`): resolves the "Render_ActiveEmitters" handle that
     * OnTick looks up on first use, so ticks on sim workers never race to set it.
     */
    static void PrepareTickStats();

    /**
     * Returns whether the trail should emit this frame: always true unless the blueprint is emit-if-visible, in which
     * case it scans the sync-filter cameras (advancing mTrailLength as catch-up when none can see it).
     */
    [[nodiscard]] bool CalculateVisible();

    /**
     * Builds and submits one STrail payload for the given tick index into the
     * sim particle buffer's trail lane.
     */
    void Tick(std::int32_t tick);

  protected:
    /**
     * The two textures and their names, from the blueprint.
     */
    void MakeInputs() override;

  public:
    std::int32_t mTrailLength;
    float mTotalTicks;
    RTrailBlueprint* mTrailBlueprint;
    float mLife;
    float mLength;
    moho::math::Vector3f mSerializedTrailPosition;
    bool mCreated;
    bool mVisible;
    std::uint32_t mLastUpdate;
  };
} // namespace moho

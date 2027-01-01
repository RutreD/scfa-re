// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include "moho/particles/CParticleTextureCountedPtr.h"
#include "moho/math/Vector3.h"

namespace moho
{
  /**
   * One trail ribbon segment queued for rendering, the third element type of
   * `SParticleBuffer` alongside `SWorldParticle` and `SWorldBeam`. `CEfxTrailEmitter::Tick` pushes one per sub-tick and
   * `CWorldParticles` re-buckets it by texture/tag/blend mode before
   * `UploadPendingTrailsIntoWorkItem` expands it into four vertices.
   *
   * Naming: unlike its two siblings this struct is not reflected -- there is no
   * `SWorldTrail` type info, serializer or RTTI descriptor. The name follows
   * the two siblings it shares `SParticleBuffer` with. Every offset below, by
   * contrast.
   */
  struct SWorldTrail
  {

    /**
     * Ribbon start, the trail point interpolated at `(tick, 0.0)`.
     */
    moho::math::Vector3<float> mStartPos;

    /**
     * Ribbon end, the trail point interpolated at `(tick, interpScale)`.
     */
    moho::math::Vector3<float> mEndPos;

    /**
     * Ribbon tangent at `mStartPos`: the *previous* segment's normalized
     * direction, carried across ticks in `CEfxTrailEmitter::mSerializedTrailPosition`
     * (and equal to `mEndTangent` on the emitter's first tick, when there is no
     * previous segment). The vertex packer emits it negated for one side of the
     * quad and plain for the other, which is what makes it a tangent and not a
     * position.
     */
    moho::math::Vector3<float> mStartTangent;

    /**
     * Ribbon tangent at `mEndPos`: this segment's normalized direction.
     */
    moho::math::Vector3<float> mEndTangent;

    /**
     * Age in frames of each ribbon end. `UploadPendingTrailsIntoWorkItem`
     * advances both by `frameDelta + 1` every time the segment is uploaded, so
     * they run up towards `mLifetime`.
     */
    float mStartAge = 0.0f;
    float mEndAge = 0.0f;

    /**
     * Lifetime in frames (blueprint `TrailLength`); the work-item interval is `mLifetime + 1`.
     */
    float mLifetime = 0.0f;

    /**
     * Emitter age when this segment was emitted, negated; advanced with the two ages above.
     */
    float mEmitterAge = 0.0f;

    /**
     * Texture U coordinate at each ribbon end: blueprint `TextureRepeatRate`
     * times the accumulated trail length before and after this segment, so the
     * sheet scrolls with distance travelled rather than with time.
     */
    float mTexCoordStart = 0.0f;
    float mTexCoordEnd = 0.0f;

    /**
     * Blueprint `SortOrder`; the primary bucket-key sort scalar.
     */
    float mSortOrder = 0.0f;

    /**
     * Blueprint `StartSize`; the ribbon half-width handed to every vertex.
     */
    float mSize = 0.0f;

    /**
     * Blueprint `RepeatTexture`, resolved through `CEfxTrailEmitter::mParticleTextures[0]`.
     */
    CountedPtr_CParticleTexture mTexture;

    /**
     * Blueprint `RampTexture`, resolved through `CEfxTrailEmitter::mParticleTextures[1]`.
     */
    CountedPtr_CParticleTexture mRampTexture;

    /**
     * Effect technique family; always the literal `"TPolyTrail"`.
     */
    const char* mTypeTag = nullptr;

    /**
     * Blueprint `BlendMode`, a `std::int32_t` and not a float: the bucket-key
     * comparator loads this lane with `mov`/`cmp`/`setl` -- a signed integer
     * compare -- where it loads the sort scalar with
     * `movss`/`ucomiss`. It used to be declared `float uvScalar` here and in
     * all three structs it flows through, with a `std::memcpy` at each end of
     * the chain to launder the type back.
     */
    std::int32_t mBlendMode = 0;
  };
} // namespace moho

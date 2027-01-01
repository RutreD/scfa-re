// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "remote/client/EffectHosting.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include "scfa/core/containers/String.h"
#include "scfa/core/profiling/Profiler.h"
#include "moho/animation/CAniPose.h"
#include "moho/effects/rendering/CEfxBeam.h"
#include "moho/effects/rendering/CEfxEmitter.h"
#include "moho/effects/rendering/IEffect.h"
#include "moho/effects/rendering/SEfxCurve.h"
#include "moho/entity/Entity.h"
#include "moho/math/GridPos.h"
#include "moho/particles/SParticleBuffer.h"
#include "moho/render/EBeamParam.h"
#include "moho/resource/RResId.h"
#include "moho/resource/blueprints/RBeamBlueprint.h"
#include "moho/resource/blueprints/REmitterBlueprint.h"
#include "moho/resource/blueprints/RProjectileBlueprint.h"
#include "moho/resource/blueprints/RPropBlueprint.h"
#include "moho/resource/blueprints/RTrailBlueprint.h"
#include "moho/sim/RRuleGameRules.h"
#include "moho/sim/STIMap.h"
#include "moho/sim/SimDriver.h"
#include "remote/client/PredictMotion.h"
#include "remote/client/SyncRebuilder.h"

// Added in our engine implementation, server mode: see EffectHosting.h.

namespace scfa::remote::client
{
  using moho::EEffectOp;

  namespace
  {
    [[nodiscard]] bool SameTransform(
      const moho::VTransform& a,
      const moho::VTransform& b
    ) noexcept
    {
      return a.pos_ == b.pos_ && a.orient_ == b.orient_;
    }

    /**
     * Whether two transforms match closely enough that rebasing would be a no-op (handles `q` == `-q`).
     */
    [[nodiscard]] bool NearlySameTransform(
      const moho::VTransform& a,
      const moho::VTransform& b
    ) noexcept
    {
      const auto nearf = [](const float x, const float y, const float eps) {
        return std::abs(x - y) <= eps;
      };
      const float dot =
        a.orient_.w * b.orient_.w + a.orient_.x * b.orient_.x + a.orient_.y * b.orient_.y + a.orient_.z * b.orient_.z;
      const float sign = dot < 0.0f ? -1.0f : 1.0f;
      return nearf(a.pos_.x, b.pos_.x, 1e-4f) && nearf(a.pos_.y, b.pos_.y, 1e-4f) && nearf(a.pos_.z, b.pos_.z, 1e-4f) &&
        nearf(a.orient_.w, b.orient_.w * sign, 1e-5f) && nearf(a.orient_.x, b.orient_.x * sign, 1e-5f) &&
        nearf(a.orient_.y, b.orient_.y * sign, 1e-5f) && nearf(a.orient_.z, b.orient_.z * sign, 1e-5f);
    }

    /**
     * Rebase a world-space point from `baked` space onto `target` space.
     */
    [[nodiscard]] moho::math::Vector3f RebasePoint(
      const moho::math::Vector3f& point,
      const moho::VTransform& bakedInv,
      const moho::VTransform& target
    ) noexcept
    {
      moho::math::Vector3f local{};
      bakedInv.Apply(point, &local);
      moho::math::Vector3f out{};
      target.Apply(local, &out);
      return out;
    }

    /**
     * Rotate a direction/tangent vector from `baked` orientation into `target` orientation (no translation).
     */
    [[nodiscard]] moho::math::Vector3f RebaseDirection(
      const moho::math::Vector3f& direction,
      moho::VTransform bakedInv,
      moho::VTransform target
    ) noexcept
    {
      bakedInv.pos_ = moho::math::Vector3f(0.0f, 0.0f, 0.0f);
      target.pos_ = moho::math::Vector3f(0.0f, 0.0f, 0.0f);
      return RebasePoint(direction, bakedInv, target);
    }

    /**
     * The values an op carries, as a vector (`count` of them from `at`), or null when it has fewer.
     */
    [[nodiscard]] const float* Values(
      const wire::SEffectLaneOp& op,
      const std::size_t at,
      const std::size_t count
    ) noexcept
    {
      return op.values.size() >= at + count ? op.values.data() + at : nullptr;
    }
  } // namespace

  bool RebaseParticleBuffer(
    moho::SParticleBuffer& buffer,
    const SHostedEffectSpan& span,
    const moho::VTransform& targetLast,
    const moho::VTransform& targetCur
  )
  {
    const bool sameLast = NearlySameTransform(span.bakedLast, targetLast);
    const bool sameCur = NearlySameTransform(span.bakedCur, targetCur);
    if (sameLast && sameCur) {
      return false;
    }
    const moho::VTransform bakedLastInv = span.bakedLast.Inverse();
    const moho::VTransform bakedCurInv = span.bakedCur.Inverse();

    const auto spanEnd = [](const std::size_t size, const std::uint32_t first, const std::uint32_t count) {
      return first < size ? first + std::min<std::size_t>(size - first, count) : static_cast<std::size_t>(first);
    };
    const std::size_t pEnd = spanEnd(buffer.mParticles.size(), span.firstParticle, span.particleCount);
    const float velocityScale =
      std::isfinite(span.velocityScale) && span.velocityScale >= 0.0f ? span.velocityScale : 1.0f;
    bool modified = false;
    for (std::size_t i = span.firstParticle; i < pEnd; ++i) {
      moho::SWorldParticle& p = buffer.mParticles[i];
      if (!std::isfinite(p.mInterop) || p.mInterop < 0.0f) {
        continue; // catchup sub-tick (or NaN/inf) emitted from position history, not from (bakedLast, bakedCur)
      }
      // `CEfxEmitter::InterpolatePosition` scales `emissionCursor` by `PendingVelocityScale()` before clamping.
      // `SWorldParticle` does not keep local-velocity/acceleration/align-to-bone flags, so only `mPos` is rebased.
      const float t = std::clamp(p.mInterop * velocityScale, 0.0f, 1.0f);
      const moho::math::Vector3f atLast = sameLast ? p.mPos : RebasePoint(p.mPos, bakedLastInv, targetLast);
      const moho::math::Vector3f atCur = sameCur ? p.mPos : RebasePoint(p.mPos, bakedCurInv, targetCur);
      p.mPos.x = atLast.x + (atCur.x - atLast.x) * t;
      p.mPos.y = atLast.y + (atCur.y - atLast.y) * t;
      p.mPos.z = atLast.z + (atCur.z - atLast.z) * t;
      modified = true;
    }

    const std::size_t tEnd = spanEnd(buffer.mTrails.size(), span.firstTrail, span.trailCount);
    for (std::size_t i = span.firstTrail; i < tEnd; ++i) {
      moho::SWorldTrail& trail = buffer.mTrails[i];
      if (!std::isfinite(trail.mStartAge) || trail.mStartAge < -1.5f) {
        continue; // a sub-tick made from position history (`CEfxTrailEmitter` ages it `-1 - tick`), or NaN/inf
      }
      if (!sameLast) {
        trail.mStartPos = RebasePoint(trail.mStartPos, bakedLastInv, targetLast);
        trail.mStartTangent = RebaseDirection(trail.mStartTangent, bakedLastInv, targetLast);
        modified = true;
      }
      if (!sameCur) {
        trail.mEndPos = RebasePoint(trail.mEndPos, bakedCurInv, targetCur);
        trail.mEndTangent = RebaseDirection(trail.mEndTangent, bakedCurInv, targetCur);
        modified = true;
      }
    }

    const std::size_t bEnd = spanEnd(buffer.mBeams.size(), span.firstBeam, span.beamCount);
    for (std::size_t i = span.firstBeam; i < bEnd; ++i) {
      moho::SWorldBeam& beam = buffer.mBeams[i];
      // `SWorldBeam`'s legacy `mLast*` fields hold `Pending()` (`bakedCur`), while `mCur*` hold `Current()`
      // (`bakedLast`), as `CEfxBeam::Update` fills them.
      moho::VTransform& olderLane = span.beamEnd ? beam.mCurEnd : beam.mCurStart;
      moho::VTransform& newerLane = span.beamEnd ? beam.mLastEnd : beam.mLastStart;
      if (!sameLast) {
        olderLane = moho::VTransform::Compose(moho::VTransform::Compose(olderLane, bakedLastInv), targetLast);
        modified = true;
      }
      if (!sameCur) {
        newerLane = moho::VTransform::Compose(moho::VTransform::Compose(newerLane, bakedCurInv), targetCur);
        modified = true;
      }
      if (!span.beamEnd && !beam.mFromStart) {
        if (!sameLast) {
          beam.mCurEnd.pos_ = RebasePoint(beam.mCurEnd.pos_, bakedLastInv, targetLast);
        }
        if (!sameCur) {
          beam.mLastEnd.pos_ = RebasePoint(beam.mLastEnd.pos_, bakedCurInv, targetCur);
        }
      }
    }
    return modified;
  }

  void RebaseOwnEffects(
    moho::SParticleBuffer& packetBuffer,
    const std::int32_t packetBeat,
    const std::vector<SHostedEffectSpan>& effectSpans,
    const std::unordered_map<std::uint32_t, TransformPair>& led,
    const std::unordered_map<std::uint32_t, TransformPair>& stillLed,
    const std::unordered_map<std::uint32_t, TransformPair>& dataTransforms,
    const fa::vector<moho::SEntityVariableUpdateEntry>& packetUpdates,
    std::shared_ptr<const moho::SParticleBuffer>& lastBeams,
    const std::int32_t lastBeamsBeat
  )
  {
    // The packet's transforms of the units no map holds, read only when a span has nothing else to go by.
    std::unordered_map<std::uint32_t, TransformPair> packetTransforms;
    const auto inNoMap = [&](const std::uint32_t id) {
      return !led.contains(id) && !stillLed.contains(id) && !dataTransforms.contains(id);
    };
    const bool needPacket = std::ranges::any_of(effectSpans, [&](const SHostedEffectSpan& span) {
      return !span.hasData && inNoMap(span.entityId);
    });
    if (needPacket) {
      for (const moho::SEntityVariableUpdateEntry& entry : packetUpdates) {
        const auto id = static_cast<std::uint32_t>(entry.mEntityId);
        if (inNoMap(id)) {
          packetTransforms.try_emplace(id, entry.mVariableData.mLastTransform, entry.mVariableData.mCurTransform);
        }
      }
    }
    const bool hasCatchupBeams =
      packetBuffer.mBeams.empty() && packetBeat == lastBeamsBeat && lastBeams && !lastBeams->mBeams.empty();
    std::shared_ptr<moho::SParticleBuffer> catchupKept;
    bool beamsChanged = false;
    for (const SHostedEffectSpan& span : effectSpans) {
      moho::VTransform targetLast;
      moho::VTransform targetCur;
      if (const auto ledIt = led.find(span.entityId); ledIt != led.end()) {
        targetLast = ledIt->second.first;
        targetCur = ledIt->second.second;
      } else if (const auto stillIt = stillLed.find(span.entityId); stillIt != stillLed.end()) {
        targetLast = stillIt->second.first;
        targetCur = stillIt->second.second;
      } else if (const auto dataIt = dataTransforms.find(span.entityId); dataIt != dataTransforms.end()) {
        targetLast = dataIt->second.first;
        targetCur = dataIt->second.second;
      } else if (const auto packetIt = packetTransforms.find(span.entityId); packetIt != packetTransforms.end()) {
        targetLast = packetIt->second.first;
        targetCur = packetIt->second.second;
      } else if (span.hasData) {
        targetLast = span.dataLast;
        targetCur = span.dataCur;
      } else {
        continue;
      }
      const bool changed = RebaseParticleBuffer(packetBuffer, span, targetLast, targetCur);
      if (span.beamCount > 0u) {
        if (changed && span.firstBeam < packetBuffer.mBeams.size()) {
          beamsChanged = true;
        } else if (
          hasCatchupBeams && span.firstBeam < lastBeams->mBeams.size() &&
          !(NearlySameTransform(span.bakedLast, targetLast) && NearlySameTransform(span.bakedCur, targetCur))
        ) {
          if (!catchupKept) {
            catchupKept = std::make_shared<moho::SParticleBuffer>();
            catchupKept->mBeams = lastBeams->mBeams;
          }
          SHostedEffectSpan beamSpan = span;
          beamSpan.firstParticle = beamSpan.particleCount = 0u;
          beamSpan.firstTrail = beamSpan.trailCount = 0u;
          beamsChanged = RebaseParticleBuffer(*catchupKept, beamSpan, targetLast, targetCur) || beamsChanged;
        }
      }
    }
    if (beamsChanged && packetBeat == lastBeamsBeat) {
      if (catchupKept) {
        lastBeams = std::move(catchupKept);
      } else if (!packetBuffer.mBeams.empty()) {
        auto kept = std::make_shared<moho::SParticleBuffer>();
        kept->mBeams = packetBuffer.mBeams;
        lastBeams = std::move(kept);
      }
    }
  }

  void KeepBeamsFromPacket(
    moho::SSyncData& packet,
    std::shared_ptr<const moho::SParticleBuffer>& lastBeams,
    std::int32_t& lastBeamsBeat
  )
  {
    auto* const buffer = static_cast<moho::SParticleBuffer*>(packet.mParticleBuffer.get());
    if (buffer == nullptr || buffer->mBeams.empty()) {
      lastBeams.reset();
      lastBeamsBeat = -1;
      return;
    }
    // Keep only `mBeams` so `lastBeams` never pins `mParticles`/`mTrails` or forces `RebaseOwnEffects` to clone them.
    auto kept = std::make_shared<moho::SParticleBuffer>();
    kept->mBeams = buffer->mBeams;
    if (!packet.mAdvanced) {
      buffer->mBeams.clear();
    }
    lastBeams = std::move(kept);
    lastBeamsBeat = packet.mCurBeat;
  }

  bool BeamParamsFromOp(
    const wire::SEffectLaneOp& op,
    const std::string* const texture,
    moho::SCreateBeamParams& out
  )
  {
    // Start, end, lifetime, width, texture scale; from a server of plan WP9.5 on, the colour (the beam's start and end
    // colour), U shift, V shift and repeat rate; from an older one, without those, the parameters' defaults.
    const float* const v = Values(op, 0, 9);
    if (v == nullptr) {
      return false;
    }
    out.mAttachEntity = nullptr; // the caller attaches the client's target
    out.mAttachBoneIndex = op.bone;
    out.mAttachArmyIndex = op.army;
    out.mStart = moho::math::Vector3<float>(v[0], v[1], v[2]);
    out.mEnd = moho::math::Vector3<float>(v[3], v[4], v[5]);
    out.mLifetime = v[6];
    out.mWidth = v[7];
    out.mTextureScale = v[8];
    if (const float* const spawn = Values(op, 9, 7); spawn != nullptr) {
      out.mSpawnTransform.mOrientation = {spawn[0], spawn[1], spawn[2], spawn[3]};
      out.mSpawnTransform.mPosition = moho::math::Vector3<float>(spawn[4], spawn[5], spawn[6]);
    }
    if (texture != nullptr) {
      out.mTexture.assign_owned(texture->c_str());
    }
    out.mBlendMode = op.param;
    return true;
  }

  void CClientFollowTarget::Update(
    const SState& state
  )
  {
    // `Entity::AdvanceCoords`: the previous position, then the new one, into
    // the ring, when it moved.
    if (!SameTransform(state.current, mState.current) || !SameTransform(state.pending, mState.pending)) {
      mHistory[static_cast<std::size_t>(mCursor)] = mState.current;
      mCursor = (mCursor + 1) % kHistorySamples;
      mHistory[static_cast<std::size_t>(mCursor)] = state.current;
    }
    mState = state;
    mGone = false;
  }

  void CClientFollowTarget::MarkGone() noexcept
  {
    mGone = true;
    mState.pose.reset(); // the rebuilder's: not this target's to keep
  }

  void CClientFollowTarget::LearnBeamLength(
    const float length
  ) const noexcept
  {
    if (mState.isUnit || mState.mesh) {
      return; // not a collision beam (it has no mesh and is no unit)
    }
    mHasBeamLength = true;
    mBeamLength = length;
  }

  const moho::VTransform& CClientFollowTarget::History(
    const int tick
  ) const
  {
    // `Entity::GetPositionHistory`.
    const int delta = mCursor - tick;
    const int index = delta < 0 ? ((delta + 1) % kHistorySamples) + (kHistorySamples - 1) : delta % kHistorySamples;
    return mHistory[static_cast<std::size_t>(index)];
  }

  void CClientFollowTarget::ResetHistory() const
  {
    // `Entity::InitPositionHistory`: a fresh ring, every sample the default
    // transform.
    mHistory.fill(moho::VTransform{});
    mCursor = 0;
  }

  moho::VTransform CClientFollowTarget::BoneLocal(
    const int bone
  ) const
  {
    if (mState.isUnit) {
      // `Unit::GetBoneLocalTransform`: the pose's bone in the unit's space;
      // root -1 at half its height.
      moho::VTransform local{};
      if (const moho::CAniPose* const pose = mState.pose.get(); pose != nullptr && bone >= 0) {
        const moho::CAniPoseBone* const begin = pose->mBones.begin();
        const moho::CAniPoseBone* const end = pose->mBones.end();
        if (
          begin != nullptr && end != nullptr && end >= begin &&
          static_cast<std::size_t>(bone) < std::size_t(end - begin)
        ) {
          return moho::VTransform::Compose(begin[bone].GetCompositeTransform(), pose->mLocalTransform.Inverse());
        }
      }
      if (bone == -1 && mState.blueprint != nullptr) {
        local.pos_.y = mState.blueprint->mSizeY * 0.5f;
      }
      return local;
    }
    if (mHasBeamLength) {
      // `CollisionBeamEntity::GetBoneLocalTransform`: identity, bone 1 at the
      // beam's length along +Z.
      moho::VTransform local{};
      local.orient_.w = 1.0f;
      local.orient_.x = 0.0f;
      local.orient_.y = 0.0f;
      local.orient_.z = 0.0f;
      local.pos_ = moho::math::Vector3f(0.0f, 0.0f, bone == 1 ? mBeamLength : 0.0f);
      return local;
    }
    // `Entity::GetBoneLocalTransform`, shared with the sim.
    return moho::ENTITY_BoneLocalTransform(mState.mesh.get(), mState.scale, mState.blueprint, bone);
  }

  moho::VTransform CClientFollowTarget::BoneWorld(
    const int bone
  ) const
  {
    if (mState.isUnit) {
      // `Unit::GetBoneWorldTransform`: the pose's bone; else the anchor on the
      // pending transform.
      if (const moho::CAniPose* const pose = mState.pose.get(); pose != nullptr && bone >= 0) {
        const moho::CAniPoseBone* const begin = pose->mBones.begin();
        const moho::CAniPoseBone* const end = pose->mBones.end();
        if (
          begin != nullptr && end != nullptr && end >= begin &&
          static_cast<std::size_t>(bone) < std::size_t(end - begin)
        ) {
          // A led unit's pose is the data's: its bone in the unit's space, on where the unit is drawn.
          if (mState.led) {
            return moho::VTransform::Compose(BoneLocal(bone), mState.pending);
          }
          return begin[bone].GetCompositeTransform();
        }
      }
      moho::VTransform anchor{};
      if (bone == -1 && mState.blueprint != nullptr) {
        anchor.pos_.y = mState.blueprint->mSizeY * 0.5f;
      }
      return moho::VTransform::Compose(mState.pending, anchor);
    }
    if (mHasBeamLength) {
      // `CollisionBeamEntity::GetBoneWorldTransform`: the current transform; any
      // bone but 0 moved by the length along the transform's local +Z, term for term
      // as the sim computes it.
      moho::VTransform result = mState.current;
      if (bone != 0) {
        const float w = result.orient_.w;
        const float x = result.orient_.x;
        const float y = result.orient_.y;
        const float z = result.orient_.z;
        const float rotatedX = (w * y) + (z * x);
        const float rotatedY = (z * y) - (w * x);
        const float rotatedZ = 1.0f - ((y * y + x * x) * 2.0f);
        result.pos_.x += (rotatedX * 2.0f) * mBeamLength;
        result.pos_.y += (rotatedY * 2.0f) * mBeamLength;
        result.pos_.z += rotatedZ * mBeamLength;
      }
      return result;
    }
    // `Entity::GetBoneWorldTransform`: the local bone (or the collision anchor)
    // on the current transform.
    if (bone >= 0 || (bone == -1 && mState.blueprint != nullptr)) {
      return moho::VTransform::Compose(BoneLocal(bone), mState.current);
    }
    return mState.current;
  }

  bool CClientFollowTarget::UpdatesBeams() const
  {
    // A unit, a projectile or a collision beam. The client tells props apart by blueprint; anything else (a collision
    // beam, a script entity) keeps updating, which only costs a beam on a still entity its recomputation.
    if (mState.isUnit) {
      return true;
    }
    if (dynamic_cast<const moho::RProjectileBlueprint*>(mState.blueprint) != nullptr) {
      return true;
    }
    return dynamic_cast<const moho::RPropBlueprint*>(mState.blueprint) == nullptr;
  }

  CClientEffects::CClientEffects(
    moho::RRuleGameRules& rules,
    const CSyncRebuilder& rebuilder,
    std::function<bool(std::int32_t, bool)> holds,
    SEffectHostWorld world
  )
    : mRules(rules)
    , mRebuilder(rebuilder)
    , mHolds(std::move(holds))
    , mWorld(std::move(world))
    , mManager(std::make_unique<moho::CHostedEffectManager>(*this))
  {
    mManager->SetEndedHandler([this](const moho::IEffect& effect) {
      const auto found = mIds.find(&effect);
      if (found == mIds.end()) {
        return; // destroyed by an op: the applier already forgot it
      }
      const std::uint32_t id = found->second;
      mIds.erase(found);
      mEffects.erase(id);
      ++mCounts.endedByThemselves;
      if (mEnded) {
        mEnded(id);
      }
    });
  }

  CClientEffects::~CClientEffects()
  {
    mManager.reset(); // its effects go before the targets and maps they read
  }

  std::size_t CClientEffects::Alive() const noexcept
  {
    return mManager->ActiveCount();
  }

  moho::SParticleBuffer* CClientEffects::ParticleBuffer()
  {
    if (!mParticles) {
      mParticles.reset(new moho::SParticleBuffer());
    }
    return mParticles.get();
  }

  bool CClientEffects::FocusArmyDetects(
    const moho::math::Vector3f& position
  ) const
  {
    // The focus army's sight as the view's grid lane gives it: its grids and its allies', each a bit per cell. Under
    // water the water (sonar) grids. No grid of the kind: nothing hides (as `UserArmy::CanSeePoint` with none).
    if (mGrids == nullptr) {
      return true;
    }
    const std::uint8_t kind = WaterElevationAt(position.x, position.z) > position.y ? 1u : 0u;
    bool anyGrid = false;
    for (const wire::SGridSlot& slot : *mGrids) {
      if (slot.kind != kind || slot.gridSize == 0u) {
        continue;
      }
      anyGrid = true;
      moho::math::Vector3f cellPosition = position;
      const moho::GridPos cell(&cellPosition, static_cast<int>(slot.gridSize));
      if (
        cell.x >= 0 && cell.z >= 0 && static_cast<std::uint32_t>(cell.x) < slot.bits.width &&
        static_cast<std::uint32_t>(cell.z) < slot.bits.height
      ) {
        const std::size_t at = static_cast<std::size_t>(cell.z) * slot.bits.width + static_cast<std::size_t>(cell.x);
        if (at < slot.bits.cells.size() && slot.bits.cells[at] != 0u) {
          return true;
        }
      }
    }
    return !anyGrid;
  }

  float CClientEffects::WaterElevationAt(
    const float x,
    const float z
  ) const
  {
    return mMap != nullptr ? mMap->GetWaterElevationAt(x, z) : moho::kWaterBodyNoWater;
  }

  float CClientEffects::TerrainElevationAt(
    const float x,
    const float z
  ) const
  {
    const moho::CHeightField* const field = mMap != nullptr ? mMap->GetHeightField() : nullptr;
    return field != nullptr ? field->GetElevation(x, z) : 0.0f;
  }

  namespace
  {
    void FillFollowState(
      const std::uint32_t id,
      const CSyncRebuilder::SHeldView& view,
      const std::uint32_t beat,
      const std::function<bool(std::uint32_t, std::uint32_t, moho::VTransform&, moho::VTransform&)>& lead,
      CClientFollowTarget::SState& out
    )
    {
      const moho::SSTIEntityVariableData& data = *view.data;
      // In the sim's effect tick an entity is still where the last beat left it (`mCurTransform`, before the tick's
      // `AdvanceCoords`) and moves to where this beat shows it. One the last frame removed stays where it was last
      // shown.
      out.current = view.removed ? data.mCurTransform : data.mLastTransform;
      out.pending = data.mCurTransform;
      out.dataCurrent = out.current;
      out.dataPending = out.pending;
      out.velocityScale =
        std::isfinite(data.mCurImpactValue) && data.mCurImpactValue > 0.0f ? data.mCurImpactValue : 1.0f;
      out.mesh = data.mScmResource;
      out.scale = data.mScale;
      out.blueprint = view.blueprint;
      out.pose = view.removed ? std::shared_ptr<moho::CAniPose>() : view.pose;
      out.entityId = id;
      out.isUnit = view.isUnit;
      // An own unit drawn ahead of the data: its effects go where the screen will draw it when this beat is shown.
      if (lead && view.isUnit && !view.removed) {
        moho::VTransform last;
        moho::VTransform cur;
        if (lead(id, beat, last, cur)) {
          out.current = last;
          out.pending = cur;
          out.led = true;
        }
      }
    }
  } // namespace

  bool CClientEffects::ReadState(
    const std::uint32_t id,
    const bool orRemoved,
    CClientFollowTarget::SState& out
  ) const
  {
    CSyncRebuilder::SHeldView view;
    if (!mRebuilder.FindHeld(id, orRemoved, view) || view.data == nullptr) {
      return false;
    }
    FillFollowState(id, view, mBeat, mLead, out);
    return true;
  }

  CClientEffects::TargetPtr CClientEffects::Target(
    const std::int32_t entity,
    const bool orRemoved
  )
  {
    if (entity < 0) {
      return nullptr;
    }
    const auto id = static_cast<std::uint32_t>(entity);
    if (const auto found = mTargets.find(id); found != mTargets.end()) {
      return found->second;
    }
    CClientFollowTarget::SState state;
    CSyncRebuilder::SHeldView view;
    const bool live = mRebuilder.FindHeld(id, false, view) && view.data != nullptr;
    if (!live && (!orRemoved || !ReadState(id, true, state))) {
      return nullptr;
    }
    if (live) {
      FillFollowState(id, view, mBeat, mLead, state);
    }
    auto target = std::make_shared<CClientFollowTarget>();
    target->Update(state);
    if (live) {
      mTargets.emplace(id, target); // refreshed every beat while held
      mCounts.mostTargets = std::max<std::uint64_t>(mCounts.mostTargets, mTargets.size());
    } else {
      target->MarkGone(); // the last frame removed it: only a placed create reads it, once
    }
    return target;
  }

  moho::IEffect* CClientEffects::Find(
    const std::uint32_t id
  ) const
  {
    const auto found = mEffects.find(id);
    return found != mEffects.end() ? found->second : nullptr;
  }

  void CClientEffects::BeginBeat(
    const std::uint32_t tick,
    const std::uint32_t beat,
    const int focusArmy,
    const std::vector<wire::SGridSlot>& grids
  )
  {
    ++mCounts.beats;
    mTick = tick;
    mBeat = beat;
    mFocusArmy = focusArmy;
    mGrids = &grids;
    mCameras.clear();
    if (mWorld.cameras) {
      mWorld.cameras(mCameras);
    }
    mMap = mWorld.map ? mWorld.map() : nullptr;
    for (auto it = mTargets.begin(); it != mTargets.end();) {
      CClientFollowTarget::SState state;
      if (ReadState(it->first, false, state)) {
        it->second->Update(state);
        mCounts.ledTargets += state.led ? 1u : 0u;
        ++it;
      } else {
        it->second->MarkGone(); // the effects that follow it end in this beat's tick
        it = mTargets.erase(it);
      }
    }
  }

  void CClientEffects::EndBeat(
    moho::SSyncData* const packet
  )
  {
    mLastSpans.clear();
    // A beat the sim didn't tick (paused, the game over; plan WP9.5): the effects wait, as in the sim, whose purge
    // still runs (`Sim::Sync`'s beat, outside the tick).
    if (!std::exchange(mUnticked, false)) {
      const auto shouldTrack = [this](const CClientFollowTarget* const target) {
        return target != nullptr && target->IsUnit() &&
          (target->IsLed() || (mFocusArmy >= 0 && IsArmyUnitId(target->EntityId(), mFocusArmy)));
      };
      std::size_t p0 = 0;
      std::size_t t0 = 0;
      std::size_t b0 = 0;
      {
        SCFA_PROFILE_ZONE_NAMED("EffectsEndBeat::TickTracked");
        mManager->TickTracked([&](const moho::IEffectFollowTarget*, const moho::IEffectFollowTarget*) {
          if (mParticles) {
            p0 = mParticles->mParticles.size();
            t0 = mParticles->mTrails.size();
            b0 = mParticles->mBeams.size();
          } else {
            p0 = t0 = b0 = 0;
          }
        }, [&](const moho::IEffectFollowTarget* const start, const moho::IEffectFollowTarget* const end) {
          if (!mParticles) {
            return;
          }
          const std::size_t p1 = mParticles->mParticles.size();
          const std::size_t t1 = mParticles->mTrails.size();
          const std::size_t b1 = mParticles->mBeams.size();
          if (p1 == p0 && t1 == t0 && b1 == b0) {
            return;
          }
          const auto* const startTarget = static_cast<const CClientFollowTarget*>(start);
          if (shouldTrack(startTarget)) {
            SHostedEffectSpan span;
            span.entityId = startTarget->EntityId();
            span.firstParticle = static_cast<std::uint32_t>(p0);
            span.particleCount = static_cast<std::uint32_t>(p1 - p0);
            span.firstTrail = static_cast<std::uint32_t>(t0);
            span.trailCount = static_cast<std::uint32_t>(t1 - t0);
            span.firstBeam = static_cast<std::uint32_t>(b0);
            span.beamCount = static_cast<std::uint32_t>(b1 - b0);
            span.beamEnd = false;
            span.velocityScale = startTarget->PendingVelocityScale();
            span.bakedLast = startTarget->Current();
            span.bakedCur = startTarget->Pending();
            if (startTarget->IsLed()) {
              span.hasData = true;
              span.dataLast = startTarget->DataCurrent();
              span.dataCur = startTarget->DataPending();
            }
            mLastSpans.push_back(span);
          }
          if (b1 > b0) {
            const auto* const endTarget = static_cast<const CClientFollowTarget*>(end);
            if (shouldTrack(endTarget)) {
              SHostedEffectSpan span;
              span.entityId = endTarget->EntityId();
              span.firstBeam = static_cast<std::uint32_t>(b0);
              span.beamCount = static_cast<std::uint32_t>(b1 - b0);
              span.beamEnd = true;
              span.bakedLast = endTarget->Current();
              span.bakedCur = endTarget->Pending();
              if (endTarget->IsLed()) {
                span.hasData = true;
                span.dataLast = endTarget->DataCurrent();
                span.dataCur = endTarget->DataPending();
              }
              mLastSpans.push_back(span);
            }
          }
        });
      }
    }
    {
      SCFA_PROFILE_ZONE_NAMED("EffectsEndBeat::PurgeDestroyedEffects");
      mManager->PurgeDestroyedEffects();
    }
    mCounts.mostAlive = std::max<std::uint64_t>(mCounts.mostAlive, mEffects.size());
    if (!mParticles) {
      return;
    }
    mCounts.particles += mParticles->mParticles.size();
    mCounts.trails += mParticles->mTrails.size();
    mCounts.beams += mParticles->mBeams.size();
    mCounts.beatsDrawing += 1u;
    mCounts.mostParticles = std::max<std::uint64_t>(mCounts.mostParticles, mParticles->mParticles.size());
    if (packet != nullptr) {
      // As `Sim::Sync` hands the sim's over: the packet takes it, the next beat
      // starts a fresh one.
      packet->mParticleBuffer = mParticles;
    }
    mParticles.reset();
  }

  bool CClientEffects::HoldsEntity(
    const std::int32_t entity,
    const bool orRemoved
  ) const
  {
    return mHolds(entity, orRemoved);
  }

  bool CClientEffects::Create(
    const std::uint32_t id,
    const wire::SEffectLaneOp& op,
    const std::string* const blueprint,
    const std::string* const texture
  )
  {
    // The applier already dropped a held id (a create replaces it).
    const auto emitter = [&](const moho::REmitterBlueprint*& out) {
      out = blueprint != nullptr ? moho::RULE_FindEmitterBlueprintByName(&mRules, blueprint->c_str()) : nullptr;
      return blueprint == nullptr || out != nullptr;
    };
    const auto beam = [&]() -> const moho::RBeamBlueprint* {
      if (blueprint == nullptr) {
        return nullptr;
      }
      // As the beam bindings look a beam up (EffectBlueprint.cpp).
      moho::RResId resId{};
      scfa::STR_InitFilename(&resId.name, blueprint->c_str());
      return mRules.GetBeamBlueprint(resId);
    };

    moho::IEffect* effect = nullptr;
    bool known = true; // a blueprint the client has, and every entity it names
    switch (op.op) {
    case EEffectOp::CreateEmitter: {
      const moho::REmitterBlueprint* bp = nullptr;
      const float* const at = Values(op, 0, 3);
      known = emitter(bp) && at != nullptr;
      if (known) {
        effect = mManager->HostEmitterAt(moho::math::Vector3<float>(at[0], at[1], at[2]), bp, op.army);
      }
      break;
    }
    case EEffectOp::CreateAttachedEmitter:
    case EEffectOp::CreateEmitterOnEntity: {
      const moho::REmitterBlueprint* bp = nullptr;
      TargetPtr target = Target(op.entity, false);
      known = emitter(bp) && target != nullptr;
      if (known) {
        effect = op.op == EEffectOp::CreateAttachedEmitter
          ? mManager->HostAttachedEmitter(std::move(target), op.bone, bp, op.army)
          : mManager->HostEmitterOnEntity(std::move(target), bp, op.army);
        if (effect && op.landMovement && op.op == EEffectOp::CreateAttachedEmitter) {
          static_cast<moho::CEfxEmitter*>(effect)->NoteAttachment(op.entity, op.bone);
        }
      }
      break;
    }
    case EEffectOp::CreateEmitterAtBone:
    case EEffectOp::CreateEmitterAtEntity: {
      const moho::REmitterBlueprint* bp = nullptr;
      const TargetPtr target = Target(op.entity, true); // an impact names the projectile the view just removed
      known = emitter(bp) && target != nullptr;
      if (known) {
        effect = op.op == EEffectOp::CreateEmitterAtBone ? mManager->HostEmitterAtBone(*target, op.bone, bp, op.army)
                                                         : mManager->HostEmitterAtEntity(*target, bp, op.army);
      }
      break;
    }
    case EEffectOp::CreateTrail: {
      moho::RTrailBlueprint* const bp =
        blueprint != nullptr ? moho::RULE_FindTrailBlueprintByName(&mRules, blueprint->c_str()) : nullptr;
      TargetPtr target = Target(op.entity, false);
      known = bp != nullptr && target != nullptr;
      if (known) {
        effect = mManager->HostTrail(std::move(target), op.bone, bp, op.army);
      }
      break;
    }
    case EEffectOp::CreateBeam: {
      if (op.blueprint != 0u) {
        const moho::RBeamBlueprint* const bp = beam();
        known = bp != nullptr;
        if (known) {
          effect = mManager->HostBeam(bp, op.army);
        }
        break;
      }
      moho::SCreateBeamParams params;
      TargetPtr target = op.entity >= 0 ? Target(op.entity, false) : nullptr;
      known = BeamParamsFromOp(op, texture, params) && (op.entity < 0 || target != nullptr);
      if (known) {
        effect = mManager->HostBeamWithParams(params, std::move(target), op.bone);
      }
      break;
    }
    case EEffectOp::CreateBeamEntityToEntity:
    case EEffectOp::AttachBeamEntityToEntity: {
      const moho::RBeamBlueprint* const bp = beam();
      const bool attach = op.op == EEffectOp::AttachBeamEntityToEntity;
      TargetPtr source = Target(op.entity, false);
      TargetPtr end = Target(op.entity2, false);
      known = bp != nullptr && source != nullptr && end != nullptr;
      if (known) {
        effect = attach
          ? mManager->HostAttachedBeamBetween(std::move(source), op.bone, std::move(end), op.bone2, bp, op.army)
          : mManager->HostBeamBetween(*source, op.bone, *end, op.bone2, bp, op.army);
      }
      break;
    }
    default:
      known = false;
      break;
    }
    if (effect == nullptr) {
      ++mCounts.createFailed;
      return false; // the applier counts it (a blueprint, or an entity, the client doesn't have)
    }
    (void)known;
    mEffects[id] = effect;
    mIds[effect] = id;
    ++mCounts.created;
    return true;
  }

  void CClientEffects::Change(
    const std::uint32_t id,
    const wire::SEffectLaneOp& op
  )
  {
    moho::IEffect* const effect = Find(id);
    if (effect == nullptr) {
      return;
    }
    auto& impl = static_cast<moho::CEffectImpl&>(*effect);
    // The server's indices are the effect's own table's (the same blueprints on both sides); one past it is refused
    // rather than written past the parameters.
    const auto fits = [&impl, &op](const std::size_t count) {
      return op.param >= 0 && static_cast<std::size_t>(op.param) + count <= impl.mParams.size() &&
        op.values.size() >= count;
    };
    switch (op.op) {
    case EEffectOp::SetFloat:
      if (fits(1u)) {
        effect->SetFloatParam(op.param, op.values[0]);
        if (op.param == moho::BEAM_LENGTH && dynamic_cast<moho::CEfxBeam*>(effect) != nullptr) {
          // Plan WP9.5: a collision beam's length reaches its beam this way; the entity the beam follows takes it too,
          // so an emitter on its bone 1 (the end splash) sits where the beam ends.
          if (
            const auto* const target = dynamic_cast<const CClientFollowTarget*>(mManager->Follows(*effect, false));
            target != nullptr
          ) {
            target->LearnBeamLength(op.values[0]);
          }
        }
      }
      return;
    case EEffectOp::SetVector:
      if (fits(3u)) {
        const moho::math::Vector3f value(op.values[0], op.values[1], op.values[2]);
        effect->SetVectorParam(op.param, &value);
      }
      return;
    case EEffectOp::SetN:
      if (!op.values.empty() && fits(op.values.size())) {
        effect->SetNParam(op.param, op.values.data(), static_cast<std::int32_t>(op.values.size()));
      }
      return;
    case EEffectOp::SetCurve: {
      // Its bounds, then x y z per key (server/EffectOpRecorder.cpp). Only an emitter keeps curves.
      auto* const emitterEffect = dynamic_cast<moho::CEfxEmitter*>(effect);
      if (
        emitterEffect == nullptr || op.param < 0 || static_cast<std::size_t>(op.param) >= moho::kEmitterCurveCount ||
        op.values.size() < 4u || (op.values.size() - 4u) % 3u != 0u
      ) {
        return;
      }
      moho::SEfxCurve curve;
      curve.mBoundsMin = moho::math::Vector2f(op.values[0], op.values[1]);
      curve.mBoundsMax = moho::math::Vector2f(op.values[2], op.values[3]);
      for (std::size_t at = 4u; at + 2u < op.values.size(); at += 3u) {
        curve.mKeys.push_back(moho::math::Vector3f(op.values[at], op.values[at + 1u], op.values[at + 2u]));
      }
      effect->SetCurveParam(op.param, &curve);
      return;
    }
    case EEffectOp::SetEntity:
    case EEffectOp::SetBone: {
      TargetPtr target = Target(op.entity, false);
      if (target == nullptr) {
        return; // the applier drops an effect whose attach names an entity the client lacks
      }
      if (op.op == EEffectOp::SetEntity) {
        mManager->Attach(*effect, std::move(target));
      } else {
        mManager->AttachBone(*effect, std::move(target), op.bone);
      }
      return;
    }
    default:
      return;
    }
  }

  void CClientEffects::Destroy(
    const std::uint32_t id
  )
  {
    const auto found = mEffects.find(id);
    if (found == mEffects.end()) {
      return;
    }
    moho::IEffect* const effect = found->second;
    mManager->DestroyEffect(effect); // deleted at the purge, after this beat's tick; `ServerId` answers in the call
    mIds.erase(effect);
    mEffects.erase(found);
  }

  bool CClientEffects::ServerId(
    const moho::IEffect* const effect,
    std::uint32_t& id
  ) const
  {
    const auto found = mIds.find(effect);
    if (found == mIds.end()) {
      return false;
    }
    id = found->second;
    return true;
  }

  void CClientEffects::Light(
    const wire::SEffectLaneOp& op,
    const std::string* const texture,
    const std::string* const ramp
  )
  {
    const float* const v = Values(op, 0, 5); // position, size, lifetime
    if (v == nullptr) {
      return;
    }
    fa::string primary;
    fa::string secondary;
    if (texture != nullptr) {
      primary.assign_owned(texture->c_str());
    }
    if (ramp != nullptr) {
      secondary.assign_owned(ramp->c_str());
    }
    mManager->CreateLightParticle(
      moho::math::Vector3<float>(v[0], v[1], v[2]), primary, secondary, v[3], v[4], op.army
    );
    ++mCounts.lights;
  }
} // namespace scfa::remote::client

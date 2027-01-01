// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/effects/rendering/EffectSteps.h"

#include <algorithm>
#include <functional>
#include <typeinfo>
#include <utility>

#include "moho/console/CConCommand.h"
#include "moho/core/WalkMemo.h"
#include "moho/effects/rendering/CEffectImpl.h"
#include "moho/effects/rendering/CEffectManagerImpl.h"
#include "moho/effects/rendering/CEfxBeam.h"
#include "moho/effects/rendering/CEfxEmitter.h"
#include "moho/effects/rendering/CEfxTrailEmitter.h"
#include "moho/effects/rendering/IEffect.h"
#include "moho/entity/Entity.h"
#include "moho/render/EBeamParam.h"
#include "moho/render/EEmitterParam.h"

namespace moho
{
  bool sim_EffectSteps = true;
  TConVar<bool> gTConVar_sim_EffectSteps(
    "sim_EffectSteps",
    "64-bit: active effects as one dense array of small records; a step in which an emitter or beam only ages runs "
    "on its record, without reading the effect. Same particles, same destroyed effects, in the same order.",
    &sim_EffectSteps
  );

  bool sim_EffectStepsAttached = true;
  TConVar<bool> gTConVar_sim_EffectStepsAttached(
    "sim_EffectStepsAttached",
    "64-bit, with sim_EffectSteps: also an emitter on an entity (outside its every-third-step position refresh) and a "
    "beam following an entity step on their records when there is no camera; they read only their attachment and "
    "the entity (alive, not being destroyed). A following beam's endpoints, which only a camera draws, are worked out "
    "again by its next full step.",
    &sim_EffectStepsAttached
  );

  bool sim_EffectStepsTarget = true;
  TConVar<bool> gTConVar_sim_EffectStepsTarget(
    "sim_EffectStepsTarget",
    "64-bit, with sim_EffectStepsAttached: the record of an emitter on an entity or a beam following one names the "
    "entity itself, so its step on the record reads the entity but not the effect (same effects).",
    &sim_EffectStepsTarget
  );

  bool sim_EffectStepsOnWorkers = true;
  TConVar<bool> gTConVar_sim_EffectStepsOnWorkers(
    "sim_EffectStepsOnWorkers",
    "64-bit, with sim_EffectSteps and sim_ParallelEffects: the worker that ticks an effect also writes its record back "
    "before and reads it again after, so the sim thread does not touch the effects it hands out (same effects).",
    &sim_EffectStepsOnWorkers
  );

  namespace
  {
    /**
     * The place of an entity's address among the 4,096 bits of CEffectSteps::mGoneBits.
     */
    [[nodiscard]] std::size_t GoneBit(
      const Entity* const entity
    ) noexcept
    {
      return (static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(entity)) * 0x9E3779B97F4A7C15ull) >> 52;
    }

    struct SOwner
    {
      const IEffectManager* mManager = nullptr;
      const Sim* mSim = nullptr;
      CEffectSteps* mSteps = nullptr;
    };
    /**
     * The sim's manager, normally one; a short array, looked up by manager.
     */
    std::vector<SOwner> sOwners;

    /**
     * Added in our engine implementation (issue #720): a manager with no sim (CHostedEffectManager) never has steps,
     * and its thread may run beside a sim's, whose list it leaves alone.
     */
    [[nodiscard]] bool MayOwnSteps(
      const IEffectManager* const manager
    ) noexcept
    {
      return manager != nullptr && manager->GetSim() != nullptr;
    }
  } // namespace

  CEffectSteps* CEffectSteps::Of(
    const IEffectManager* const manager
  ) noexcept
  {
    if (!MayOwnSteps(manager)) {
      return nullptr;
    }
    for (const SOwner& owner : sOwners) {
      if (owner.mManager == manager) {
        return owner.mSteps;
      }
    }
    return nullptr;
  }

  CEffectSteps& CEffectSteps::Make(
    const IEffectManager* const manager
  )
  {
    if (CEffectSteps* const steps = Of(manager); steps != nullptr) {
      return *steps;
    }
    sOwners.push_back({manager, manager->GetSim(), new CEffectSteps()});
    return *sOwners.back().mSteps;
  }

  void CEffectSteps::Drop(
    const IEffectManager* const manager
  ) noexcept
  {
    if (!MayOwnSteps(manager)) {
      return;
    }
    for (std::size_t i = 0; i < sOwners.size(); ++i) {
      if (sOwners[i].mManager == manager) {
        sOwners[i].mSteps->Clear();
        delete sOwners[i].mSteps;
        sOwners.erase(sOwners.begin() + static_cast<std::ptrdiff_t>(i));
        return;
      }
    }
  }

  void CEffectSteps::EntityGone(
    const Sim* const sim,
    const Entity* const entity
  )
  {
    // By the sim alone: at a sim's end its effect manager can be gone before its entities.
    for (const SOwner& owner : sOwners) {
      if (owner.mSim == sim) {
        owner.mSteps->NoteGone(entity);
      }
    }
  }

  void CEffectSteps::NoteGone(
    const Entity* const entity
  )
  {
    mGoneNext.push_back(entity);
    if (mWalking) {
      mGone.insert(std::ranges::upper_bound(mGone, entity, std::less<const Entity*>{}), entity);
      const std::size_t bit = GoneBit(entity);
      mGoneBits[bit / 64u] |= std::uint64_t{1u} << (bit % 64u);
    }
  }

  void CEffectSteps::BeginWalk()
  {
    mGone.swap(mGoneNext);
    mGoneNext.clear();
    std::ranges::sort(mGone, std::less<const Entity*>{});
    mGoneBits.fill(0u);
    for (const Entity* const entity : mGone) {
      const std::size_t bit = GoneBit(entity);
      mGoneBits[bit / 64u] |= std::uint64_t{1u} << (bit % 64u);
    }
  }

  bool CEffectSteps::IsGone(
    const Entity* const entity
  ) const noexcept
  {
    const std::size_t bit = GoneBit(entity);
    return ((mGoneBits[bit / 64u] >> (bit % 64u)) & 1u) != 0u &&
      std::ranges::binary_search(mGone, entity, std::less<const Entity*>{});
  }

  Entity* CEffectSteps::StepTarget(
    const SStep& step
  ) const noexcept
  {
    if (step.mTarget != nullptr && !IsGone(step.mTarget)) {
      return step.mTarget;
    }
    return static_cast<const CEffectImpl*>(step.mEffect)->mEntityInfo.GetAttachTargetEntity();
  }

  void CEffectSteps::Append(
    IEffect* const effect
  )
  {
    if (effect == nullptr || IndexOf(effect) != kNoIndex) {
      return;
    }
    const auto index = static_cast<std::uint32_t>(mSteps.size());
    if (mFreeSlot == kNoSlot) {
      effect->mStepSlot = static_cast<std::uint32_t>(mIndices.size());
      mIndices.push_back(index);
    } else {
      effect->mStepSlot = std::exchange(mFreeSlot, mIndices[mFreeSlot]);
      mIndices[effect->mStepSlot] = index;
    }
    SStep step{};
    step.mEffect = effect;
    mSteps.push_back(step);
    mSlots.push_back(effect->mStepSlot);
  }

  std::size_t CEffectSteps::IndexOf(
    const IEffect* const effect
  ) const noexcept
  {
    // The slot of an effect that is in no table, or was in one that is gone, can name another effect's record.
    if (effect == nullptr || effect->mStepSlot >= mIndices.size()) {
      return kNoIndex;
    }
    const std::size_t index = mIndices[effect->mStepSlot];
    return index < mSteps.size() && mSteps[index].mEffect == effect ? index : kNoIndex;
  }

  void CEffectSteps::Remove(
    IEffect* const effect
  ) noexcept
  {
    const std::size_t index = IndexOf(effect);
    if (index == kNoIndex) {
      return;
    }
    SStep& step = mSteps[index];
    TakeBack(step);
    step.mEffect = nullptr;
    step.mKind = kUnread;
    step.mTarget = nullptr;
    ++mEmpty;
    mIndices[effect->mStepSlot] = std::exchange(mFreeSlot, effect->mStepSlot);
    effect->mStepSlot = kNoSlot;
  }

  void CEffectSteps::Touch(
    const IEffect* const effect
  ) noexcept
  {
    if (mWalking) {
      return;
    }
    const std::size_t index = IndexOf(effect);
    if (index == kNoIndex) {
      return;
    }
    SStep& step = mSteps[index];
    TakeBack(step);
    step.mKind = kUnread;
  }

  void CEffectSteps::Clear() noexcept
  {
    for (SStep& step : mSteps) {
      TakeBack(step);
    }
    mSteps.clear();
    mSlots.clear();
    mIndices.clear();
    mFreeSlot = kNoSlot;
    mEmpty = 0u;
  }

  void CEffectSteps::TouchAll() noexcept
  {
    for (SStep& step : mSteps) {
      TakeBack(step);
      step.mKind = kUnread;
    }
  }

  bool EFFECT_TicksOnWorkers(
    const IEffect& effect
  ) noexcept
  {
    const std::type_info& type = typeid(effect);
    return type == typeid(CEfxEmitter) || type == typeid(CEfxTrailEmitter) || type == typeid(CEfxBeam);
  }

  bool CEffectSteps::TicksOnWorkers(
    const SStep& step
  ) noexcept
  {
    switch (step.mKind) {
    case kUnread:
      return EFFECT_TicksOnWorkers(*step.mEffect);
    case kOther:
      return (step.mFlags & kWorkerClass) != 0u;
    default:
      return true; // read from an emitter or a beam
    }
  }

  void CEffectSteps::LoadAhead(
    const std::size_t index,
    const bool effectsElsewhere
  ) const noexcept
  {
    const SStep& step = mSteps[index];
    if (step.mEffect == nullptr) {
      return;
    }
    const bool emitter = step.mKind == kEmitter || step.mKind == kEmitterAttached;
    const bool ends = emitter && step.mLifetime >= 0.0f &&
      (static_cast<float>(static_cast<int>(step.mLife)) + step.mTickCount) >= step.mLifetime;
    if (ends || step.mKind == kUnread || step.mKind == kOther) {
      if (effectsElsewhere && step.mKind != kUnread) {
        return;
      }
      // An emitter's type and list link, its parameters, its attachment and its life.
      static constexpr std::size_t kLines[] = {0u, 64u, 128u, 192u, 384u, 448u};
      CWalkMemo::Load(step.mEffect, kLines);
    } else if (step.mTarget != nullptr) {
      // The address alone, as the entity can be gone.
      __builtin_prefetch(&step.mTarget->DestroyQueuedFlag, 0, 2);
    }
  }

  void CEffectSteps::Compact()
  {
    if (mEmpty == 0u || mEmpty * 2u < mSteps.size()) {
      return;
    }
    std::size_t out = 0u;
    for (std::size_t in = 0u; in < mSteps.size(); ++in) {
      if (mSteps[in].mEffect == nullptr) {
        continue;
      }
      if (out != in) {
        mSteps[out] = mSteps[in];
        mSlots[out] = mSlots[in];
        mIndices[mSlots[out]] = static_cast<std::uint32_t>(out);
      }
      ++out;
    }
    mSteps.resize(out);
    mSlots.resize(out);
    mEmpty = 0u;
  }

  void CEffectSteps::TakeBack(
    SStep& step
  ) noexcept
  {
    if (step.mOwned == 0u || step.mEffect == nullptr) {
      step.mOwned = 0u;
      return;
    }
    step.mOwned = 0u;
    if (step.mKind == kEmitter || step.mKind == kEmitterAttached) {
      static_cast<CEfxEmitter*>(step.mEffect)->mLife = step.mLife;
    } else if (step.mKind == kBeam) {
      static_cast<CEfxBeam*>(step.mEffect)->mParams.start_[BEAM_LIFETIME] = step.mLifetime;
    }
  }

  void CEffectSteps::Read(
    SStep& step,
    const std::uint32_t curTick
  ) noexcept
  {
    ReadKind(step, curTick);
    // A record that steps on its entity names it; the others name none.
    const bool onEntity = step.mKind == kEmitterAttached || step.mKind == kBeamFollow;
    step.mTarget = onEntity && sim_EffectStepsTarget
      ? static_cast<const CEffectImpl*>(step.mEffect)->mEntityInfo.GetAttachTargetEntity()
      : nullptr;
  }

  void CEffectSteps::ReadKind(
    SStep& step,
    const std::uint32_t curTick
  ) noexcept
  {
    step.mOwned = 0u;
    IEffect* const effect = step.mEffect;
    if (effect == nullptr) {
      return;
    }
    const std::type_info& type = typeid(*effect);
    if (type == typeid(CEfxEmitter)) {
      const auto* const emitter = static_cast<const CEfxEmitter*>(effect);
      const float* const params = emitter->mParams.start_;
      if (params[EFFECT_CREATEIFVISIBLE] > 0.0f) {
        step.mKind = kOther;
        step.mFlags = kWorkerClass;
        return;
      }
      if (emitter->mNewAttachment != 0u) {
        // sim_EffectStepsAttached: ProcessLifetime's attachment test is made on the record step (StepOnRecord).
        if (!sim_EffectStepsAttached) {
          step.mKind = kOther;
          step.mFlags = kWorkerClass;
          return;
        }
        step.mKind = kEmitterAttached;
        step.mLifetime = params[EFFECT_LIFETIME];
        step.mTickCount = params[EFFECT_TICKCOUNT];
        step.mLife = emitter->mLife;
        step.mFlags = params[EFFECT_EMITIFVISIBLE] > 0.0f ? kEmitIfVisible : 0u;
        return;
      }
      // Only what OnTick does without a camera for an unattached emitter that neither ends nor emits: see StepOnRecord.
      if (emitter->mEntityInfo.mAttachTargetWeak.GetObjectPtr() != nullptr) {
        step.mKind = kOther;
        step.mFlags = kWorkerClass;
        return;
      }
      // The full OnTick refreshed mPos if this was a third step (not in the lifetime-only tick, which returns first).
      const bool settled = (step.mKind == kEmitter && (step.mFlags & kPosSettled) != 0u) ||
        ((curTick % 3u) == 0u && !EFFECT_LifetimeOnly(effect->mManager));
      step.mKind = kEmitter;
      step.mLifetime = params[EFFECT_LIFETIME];
      step.mTickCount = params[EFFECT_TICKCOUNT];
      step.mLife = emitter->mLife;
      step.mFlags = static_cast<std::uint8_t>(
        (params[EFFECT_EMITIFVISIBLE] > 0.0f ? kEmitIfVisible : 0u) | (settled ? kPosSettled : 0u)
      );
      return;
    }
    if (type == typeid(CEfxBeam)) {
      const auto* const beam = static_cast<const CEfxBeam*>(effect);
      step.mFidelities = beam->mFidelities;
      if (beam->mIsNew) {
        // sim_EffectStepsAttached: a new beam on an entity re-reads its endpoints every step (CEfxBeam::Update).
        step.mKind = sim_EffectStepsAttached && beam->mNewAttachment != 0u ? kBeamFollow : kOther;
        step.mFlags = step.mKind == kOther ? kWorkerClass : 0u;
        return;
      }
      step.mKind = kBeam;
      step.mLifetime = beam->mParams.start_[BEAM_LIFETIME];
      step.mFlags = beam->mNewAttachment != 0u ? kBeamAttached : 0u;
      return;
    }
    step.mKind = kOther;
    step.mFlags = type == typeid(CEfxTrailEmitter) ? kWorkerClass : 0u;
  }

  bool sim_EffectStepsBeamsLifetimeOnly = true;
  TConVar<bool> gTConVar_sim_EffectStepsBeamsLifetimeOnly(
    "sim_EffectStepsBeamsLifetimeOnly",
    "With sim_EffectSteps, beams step on their records in the lifetime-only effect mode too (headless, the server), as "
    "they already may with no camera (same effects).",
    &sim_EffectStepsBeamsLifetimeOnly
  );

  bool CEffectSteps::StepOnRecord(
    SStep& step,
    const bool noCameras,
    const bool lifetimeOnly,
    const std::uint32_t curTick
  ) noexcept
  {
    // A beam this graphics level leaves out steps as one no camera sees: its own OnTick only draws nothing then. An
    // emitter it leaves out takes its full steps (CEfxEmitter::OnTick).
    const bool unseen = noCameras || !EFFECT_DrawnAt(step.mFidelities);
    switch (step.mKind) {
    case kEmitter: {
      // CEfxEmitter::ProcessLifetime's first test: the emitter ends this step.
      if (
        step.mLifetime >= 0.0f && (static_cast<float>(static_cast<int>(step.mLife)) + step.mTickCount) >= step.mLifetime
      ) {
        return false;
      }
      if (!lifetimeOnly) {
        // Emits when EMITIFVISIBLE is off or a camera exists; refreshes mPos every third step until it has its value
        // (unattached: the fixed matrix and position parameters, so every later refresh gives the same value).
        if ((step.mFlags & kEmitIfVisible) == 0u || !noCameras) {
          return false;
        }
        if ((curTick % 3u) == 0u && (step.mFlags & kPosSettled) == 0u) {
          return false;
        }
      }
      // IsVisible with no camera (or the lifetime-only tick): one more step of life.
      ++step.mLife;
      step.mOwned = 1u;
      return true;
    }
    case kBeam: {
      // sim_EffectStepsBeamsLifetimeOnly: the lifetime-only mode (headless, the server) changes nothing in a beam's own
      // step, so with no camera the record step is the same there.
      if ((lifetimeOnly && !sim_EffectStepsBeamsLifetimeOnly) || !unseen) {
        return false;
      }
      if ((step.mFlags & kBeamAttached) == 0u && step.mLifetime > 0.0f) {
        const float lifetime = step.mLifetime - 1.0f;
        if (lifetime <= 0.0f) {
          return false; // the beam ends: its own OnTick decrements and destroys it
        }
        step.mLifetime = lifetime;
        step.mOwned = 1u;
      }
      return true;
    }
    case kEmitterAttached: {
      if (
        step.mLifetime >= 0.0f && (static_cast<float>(static_cast<int>(step.mLife)) + step.mTickCount) >= step.mLifetime
      ) {
        return false;
      }
      if (!lifetimeOnly) {
        // The every-third-step position refresh reads the entity's transform and bones: that step runs in full.
        if ((step.mFlags & kEmitIfVisible) == 0u || !noCameras || (curTick % 3u) == 0u) {
          return false;
        }
      }
      // ProcessLifetime's attachment test (CEffectFollow): no entity, or one being destroyed, ends the emitter.
      const Entity* const entity = StepTarget(step);
      if (entity == nullptr || entity->DestroyQueuedFlag != 0u) {
        return false;
      }
      ++step.mLife;
      step.mOwned = 1u;
      return true;
    }
    case kBeamFollow: {
      if ((lifetimeOnly && !sim_EffectStepsBeamsLifetimeOnly) || !unseen) {
        return false;
      }
      // CEfxBeam::Update's tests: an invalid source ends the beam, and a source that does not update beams makes it
      // no longer new. Otherwise it only writes the endpoints, which nothing reads until a camera draws the beam, and
      // its next full step writes them again from the entities.
      Entity* const entity = StepTarget(step);
      if (entity == nullptr || entity->DestroyQueuedFlag != 0u) {
        return false;
      }
      return entity->IsUnit() != nullptr || entity->IsProjectile() != nullptr || entity->IsCollisionBeam() != nullptr;
    }
    default:
      return false;
    }
  }

  void EFFECT_StepTouched(
    const IEffect* const effect
  ) noexcept
  {
    if (effect == nullptr || effect->mManager == nullptr) {
      return;
    }
    if (CEffectSteps* const steps = CEffectSteps::Of(effect->mManager); steps != nullptr) {
      steps->Touch(effect);
    }
  }
} // namespace moho

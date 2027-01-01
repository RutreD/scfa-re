// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "remote/client/SyncRebuilder.h"

#include <algorithm>
#include <bit>
#include <memory>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <string>
#include <unordered_set>
#include <utility>

#include "scfa/core/utils/Global.h"
#include "scfa/core/profiling/Profiler.h"
#include "scfa/core/utils/Logging.h"
#include "moho/animation/CAniPose.h"
#include "moho/audio/CSndParams.h"
#include "moho/render/camera/VTransform.h"
#include "moho/resource/RScmResource.h"
#include "moho/entity/REntityBlueprint.h"
#include "moho/misc/StatItem.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/unit/core/UnitAttributes.h"
#include "moho/misc/Stats.h"
#include "moho/resource/CSimResources.h"
#include "moho/sim/STIMap.h"
#include "moho/render/textures/CD3DBatchTexture.h"
#include "moho/resource/blueprints/RMeshBlueprint.h"
#include "moho/sim/RRuleGameRules.h"
#include "moho/sim/SimDriver.h"
#include "moho/unit/core/Unit.h"
#include "remote/AnimationTracks.h"
#include "remote/FrameBuilder.h"
#include "remote/client/PredictMotion.h"
#include "moho/animation/CAniSkel.h"
#include "moho/resource/RScaResource.h"
#include "legacy/thread/Mutex.h"
#include "remote/wire/WireFloat.h"

// Added in our engine implementation, server mode: see SyncRebuilder.h.

namespace scfa::remote::client
{
  namespace
  {
    void AppendBlueprints(
      const moho::RRuleGameRulesBlueprintMap& map,
      const wire::COrdinalTable& table,
      std::vector<const moho::REntityBlueprint*>& out
    )
    {
      for (const auto& [id, blueprint] : map) {
        if (blueprint == nullptr) {
          continue;
        }
        const std::uint32_t ordinal = table.Ordinal(id.c_str());
        if (ordinal < out.size()) {
          out[ordinal] = static_cast<const moho::REntityBlueprint*>(blueprint);
        }
      }
    }

    [[nodiscard]] bool SameTransform(
      const moho::VTransform& a,
      const moho::VTransform& b
    ) noexcept
    {
      return a.pos_.x == b.pos_.x && a.pos_.y == b.pos_.y && a.pos_.z == b.pos_.z && a.orient_.w == b.orient_.w &&
        a.orient_.x == b.orient_.x && a.orient_.y == b.orient_.y && a.orient_.z == b.orient_.z;
    }

    template <class Entry>
    [[nodiscard]] std::unordered_map<std::uint32_t, const Entry*> IndexById(
      const fa::vector<Entry>& entries
    )
    {
      std::unordered_map<std::uint32_t, const Entry*> index;
      index.reserve(entries.size());
      for (const Entry& entry : entries) {
        index[static_cast<std::uint32_t>(entry.mEntityId)] = &entry;
      }
      return index;
    }

    [[nodiscard]] std::unordered_set<std::uint32_t> IdSet(
      const fa::vector<moho::EntId>& ids
    )
    {
      std::unordered_set<std::uint32_t> set;
      for (const moho::EntId id : ids) {
        set.insert(static_cast<std::uint32_t>(id));
      }
      return set;
    }

    [[nodiscard]] bool IsOrphaned(
      const wire::SEntityRecord& record
    ) noexcept
    {
      return (record.flags & kEntityFlagOrphaned) != 0u;
    }

    struct SFrameDeltaRefs
    {
      std::vector<std::uint32_t> removed;
      std::vector<const wire::SEntityRecord*> created;
      struct SChange
      {
        std::uint32_t fields = 0;
        const wire::SEntityRecord* record = nullptr;
      };
      std::vector<SChange> changed;

      void Clear() noexcept
      {
        removed.clear();
        created.clear();
        changed.clear();
      }
    };

    void ComputeFrameDeltaRefs(
      const wire::SViewFrame* const baseline,
      const wire::SViewFrame& frame,
      SFrameDeltaRefs& delta
    )
    {
      delta.Clear();
      static const std::vector<wire::SEntityRecord> kEmpty;
      const std::vector<wire::SEntityRecord>& before = baseline != nullptr ? baseline->entities : kEmpty;
      const std::vector<wire::SEntityRecord>& after = frame.entities;
      std::size_t b = 0;
      std::size_t a = 0;
      while (b < before.size() || a < after.size()) {
        if (a == after.size() || (b < before.size() && before[b].id < after[a].id)) {
          delta.removed.push_back(before[b].id);
          ++b;
        } else if (b == before.size() || after[a].id < before[b].id) {
          delta.created.push_back(&after[a]);
          ++a;
        } else {
          if (const std::uint32_t fields = wire::ChangedFields(before[b], after[a]); fields != 0u) {
            delta.changed.push_back({fields, &after[a]});
          }
          ++a;
          ++b;
        }
      }
    }
  } // namespace

  std::vector<const moho::REntityBlueprint*> ResolveBlueprints(
    moho::RRuleGameRules& rules,
    const wire::SContentTables& tables
  )
  {
    std::vector<const moho::REntityBlueprint*> blueprints(tables.blueprints.Size(), nullptr);
    AppendBlueprints(rules.GetUnitBlueprints(), tables.blueprints, blueprints);
    AppendBlueprints(rules.GetPropBlueprints(), tables.blueprints, blueprints);
    AppendBlueprints(rules.GetProjectileBlueprints(), tables.blueprints, blueprints);
    return blueprints;
  }

  std::vector<moho::RMeshBlueprint*> ResolveMeshes(
    moho::RRuleGameRules& rules,
    const wire::SContentTables& tables
  )
  {
    std::vector<moho::RMeshBlueprint*> meshes(tables.meshes.Size(), nullptr);
    for (const auto& [id, blueprint] : rules.GetMeshBlueprints()) {
      if (blueprint == nullptr) {
        continue;
      }
      const std::uint32_t ordinal = tables.meshes.Ordinal(id.c_str());
      if (ordinal < meshes.size()) {
        meshes[ordinal] = static_cast<moho::RMeshBlueprint*>(blueprint);
      }
    }
    return meshes;
  }

  CSyncRebuilder::CSyncRebuilder(
    const wire::SFrameCodec& codec,
    std::vector<const moho::REntityBlueprint*> blueprints,
    std::vector<moho::RMeshBlueprint*> meshes
  )
    : mCodec(codec)
    , mBlueprints(std::move(blueprints))
    , mMeshes(std::move(meshes))
    , mMeshResources(mMeshes.size())
  {}

  namespace
  {
    template <class Vector>
    void AssignAll(
      Vector& to,
      const std::vector<std::int32_t>& from
    )
    {
      to.clear();
      for (const std::int32_t value : from) {
        to.push_back(value);
      }
    }

    void AssignCategories(
      moho::EntityCategorySet& set,
      const wire::SCategoryBits& bits,
      moho::RRuleGameRules* const rules
    )
    {
      set.mUniverse.mRules = rules;
      set.mBits.mFirstWordIndex = bits.firstWord;
      set.mBits.mWords.clear();
      for (const std::uint32_t word : bits.words) {
        set.mBits.mWords.push_back(word);
      }
    }

    [[nodiscard]] bool SameCategories(
      const moho::EntityCategorySet& a,
      const moho::EntityCategorySet& b
    ) noexcept
    {
      if (a.mBits.mFirstWordIndex != b.mBits.mFirstWordIndex || a.mBits.mWords.size() != b.mBits.mWords.size()) {
        return false;
      }
      return std::equal(a.mBits.mWords.begin(), a.mBits.mWords.end(), b.mBits.mWords.begin());
    }

    [[nodiscard]] bool SameBits(
      const float a,
      const float b
    ) noexcept
    {
      return std::bit_cast<std::uint32_t>(a) == std::bit_cast<std::uint32_t>(b);
    }
  } // namespace

  bool CSyncRebuilder::SameUnitData(
    const moho::SSTIUnitVariableData& a,
    const moho::SSTIUnitVariableData& b
  ) const
  {
    // Every field but the poses (still the packet's).
    const moho::UnitAttributes& x = a.mAttributes;
    const moho::UnitAttributes& y = b.mAttributes;
    bool same = a.mCreator == b.mCreator && a.mCreationTick == b.mCreationTick && a.mAutoMode == b.mAutoMode &&
      a.mAutoSurfaceMode == b.mAutoSurfaceMode && a.mIsBusy == b.mIsBusy && SameBits(a.mFuelRatio, b.mFuelRatio) &&
      SameBits(a.mShieldRatio, b.mShieldRatio) && a.mStunTicks == b.mStunTicks && a.mIsPaused == b.mIsPaused &&
      a.mIsValidTarget == b.mIsValidTarget && a.mRepeatQueue == b.mRepeatQueue && a.mJobType == b.mJobType &&
      a.mFireState == b.mFireState && SameBits(a.mWorkProgress, b.mWorkProgress) &&
      a.mTacticalSiloBuildCount == b.mTacticalSiloBuildCount && a.mNukeSiloBuildCount == b.mNukeSiloBuildCount &&
      a.mTacticalSiloStorageCount == b.mTacticalSiloStorageCount &&
      a.mNukeSiloStorageCount == b.mNukeSiloStorageCount &&
      a.mTacticalSiloMaxStorageCount == b.mTacticalSiloMaxStorageCount &&
      a.mNukeSiloMaxStorageCount == b.mNukeSiloMaxStorageCount && a.mSelectionInheritorId == b.mSelectionInheritorId &&
      a.mCustomName.view() == b.mCustomName.view() && SameBits(a.mProduced.ENERGY, b.mProduced.ENERGY) &&
      SameBits(a.mProduced.MASS, b.mProduced.MASS) && SameBits(a.mResourcesSpent.ENERGY, b.mResourcesSpent.ENERGY) &&
      SameBits(a.mResourcesSpent.MASS, b.mResourcesSpent.MASS) &&
      SameBits(a.mMaintainenceCost.ENERGY, b.mMaintainenceCost.ENERGY) &&
      SameBits(a.mMaintainenceCost.MASS, b.mMaintainenceCost.MASS) && a.mFocusUnit == b.mFocusUnit &&
      a.mGuardedUnit == b.mGuardedUnit && a.mTargetBlip == b.mTargetBlip && a.mCommands.size() == b.mCommands.size() &&
      std::equal(a.mCommands.begin(), a.mCommands.end(), b.mCommands.begin()) &&
      a.mBuildQueue.size() == b.mBuildQueue.size() &&
      std::equal(a.mBuildQueue.begin(), a.mBuildQueue.end(), b.mBuildQueue.begin()) && a.mScriptbits == b.mScriptbits &&
      a.mUnitStates == b.mUnitStates && a.mDidRefresh == b.mDidRefresh && a.mOverchargePaused == b.mOverchargePaused &&
      x.blueprint == y.blueprint && x.unknown_0004 == y.unknown_0004 &&
      SameCategories(x.restrictionCategory, y.restrictionCategory) &&
      SameBits(x.spawnElevationOffset, y.spawnElevationOffset) && SameBits(x.moveSpeedMult, y.moveSpeedMult) &&
      SameBits(x.accelerationMult, y.accelerationMult) && SameBits(x.turnMult, y.turnMult) &&
      SameBits(x.breakOffTriggerMult, y.breakOffTriggerMult) &&
      SameBits(x.breakOffDistanceMult, y.breakOffDistanceMult) &&
      SameBits(x.consumptionPerSecondEnergy, y.consumptionPerSecondEnergy) &&
      SameBits(x.consumptionPerSecondMass, y.consumptionPerSecondMass) &&
      SameBits(x.productionPerSecondEnergy, y.productionPerSecondEnergy) &&
      SameBits(x.productionPerSecondMass, y.productionPerSecondMass) && SameBits(x.buildRate, y.buildRate) &&
      SameBits(x.regenRate, y.regenRate) && x.commandCapsMask == y.commandCapsMask &&
      x.toggleCapsMask == y.toggleCapsMask && x.mReclaimable == y.mReclaimable && x.mCapturable == y.mCapturable &&
      x.unknown_006A == y.unknown_006A && x.unknown_006B == y.unknown_006B && x.unknown_006C == y.unknown_006C &&
      a.mWeaponInfo.size() == b.mWeaponInfo.size();
    if (!same) {
      return false;
    }
    auto bw = b.mWeaponInfo.begin();
    for (const moho::UnitWeaponInfo& w : a.mWeaponInfo) {
      const moho::UnitWeaponInfo& v = *bw++;
      if (
        !SameCategories(w.mCat1, v.mCat1) || !SameCategories(w.mCat2, v.mCat2) || w.mLayer != v.mLayer ||
        !SameBits(w.mMinRadius, v.mMinRadius) || !SameBits(w.mMaxRadius, v.mMaxRadius) ||
        !SameBits(w.mEffectiveRadius, v.mEffectiveRadius) ||
        w.mUIMinRangeVisualId.view() != v.mUIMinRangeVisualId.view() ||
        w.mUIMaxRangeVisualId.view() != v.mUIMaxRangeVisualId.view()
      ) {
        return false;
      }
    }
    return true;
  }

  void CSyncRebuilder::UnpackUnitDetail(
    const wire::SUnitDetail& detail,
    moho::SSTIUnitVariableData& data,
    const std::uint32_t fields
  )
  {
    const auto name = [&](const std::uint32_t id) -> fa::string {
      if (id == wire::COrdinalTable::kNone) {
        return fa::string();
      }
      const std::string* const text = mSession != nullptr ? mSession->Names().Find(id) : nullptr;
      if (text == nullptr) {
        ++mStats.unknownTableIds;
        return fa::string();
      }
      return fa::string(text->c_str());
    };
    if ((fields & wire::kFieldUnitDetail) != 0u) {
      data.mCreator = static_cast<moho::EntId>(detail.creator);
      data.mCreationTick = detail.creationTick;
      data.mStunTicks = detail.stunTicks;
      data.mJobType = detail.jobType;
      data.mFireState = detail.fireState;
      data.mTacticalSiloMaxStorageCount = detail.siloMaxStorage[0];
      data.mNukeSiloMaxStorageCount = detail.siloMaxStorage[1];
      data.mSelectionInheritorId = static_cast<moho::EntId>(detail.selectionInheritor);
      data.mCustomName = name(detail.customName);
      data.mFocusUnit = static_cast<moho::EntId>(detail.focusUnit);
      data.mGuardedUnit = static_cast<moho::EntId>(detail.guardedUnit);
      data.mTargetBlip = static_cast<moho::EntId>(detail.targetBlip);
      data.mDidRefresh = detail.didRefresh != 0u;
    }
    if ((fields & wire::kFieldUnitEconomy) != 0u) {
      data.mProduced = {detail.economy[0], detail.economy[1]};
      data.mResourcesSpent = {detail.economy[2], detail.economy[3]};
      data.mMaintainenceCost = {detail.economy[4], detail.economy[5]};
    }
    if ((fields & wire::kFieldUnitQueues) != 0u) {
      AssignAll(data.mCommands, detail.commands);
      AssignAll(data.mBuildQueue, detail.buildQueue);
    }
    if ((fields & wire::kFieldUnitWeapons) != 0u) {
      data.mWeaponInfo.clear();
      for (const wire::SUnitWeapon& weapon : detail.weapons) {
        moho::UnitWeaponInfo info;
        AssignCategories(info.mCat1, weapon.targets, mRules);
        AssignCategories(info.mCat2, weapon.secondary, mRules);
        info.mLayer = static_cast<moho::ELayer>(weapon.layer);
        info.mMinRadius = weapon.minRadius;
        info.mMaxRadius = weapon.maxRadius;
        info.mEffectiveRadius = weapon.effectiveRadius;
        info.mUIMinRangeVisualId = name(weapon.minRangeVisual);
        info.mUIMaxRangeVisualId = name(weapon.maxRangeVisual);
        data.mWeaponInfo.push_back(info);
      }
    }
    if ((fields & wire::kFieldUnitAttributes) != 0u) {
      const wire::SUnitAttributes& source = detail.attributes;
      moho::UnitAttributes& attributes = data.mAttributes;
      attributes.blueprint = source.blueprint < mBlueprints.size()
        ? static_cast<const moho::RUnitBlueprint*>(mBlueprints[source.blueprint])
        : nullptr;
      attributes.unknown_0004 = source.reserved04;
      AssignCategories(attributes.restrictionCategory, source.restriction, mRules);
      attributes.spawnElevationOffset = source.scalars[0];
      attributes.moveSpeedMult = source.scalars[1];
      attributes.accelerationMult = source.scalars[2];
      attributes.turnMult = source.scalars[3];
      attributes.breakOffTriggerMult = source.scalars[4];
      attributes.breakOffDistanceMult = source.scalars[5];
      attributes.consumptionPerSecondEnergy = source.scalars[6];
      attributes.consumptionPerSecondMass = source.scalars[7];
      attributes.productionPerSecondEnergy = source.scalars[8];
      attributes.productionPerSecondMass = source.scalars[9];
      attributes.buildRate = source.scalars[10];
      attributes.regenRate = source.scalars[11];
      attributes.commandCapsMask = source.commandCaps;
      attributes.toggleCapsMask = source.toggleCaps;
      attributes.mReclaimable = source.flags[0] != 0u;
      attributes.mCapturable = source.flags[1] != 0u;
      attributes.unknown_006A = source.flags[2];
      attributes.unknown_006B = source.flags[3];
      attributes.unknown_006C = source.reserved6C;
    }
  }

  void CSyncRebuilder::ApplyUnitStats(
    const std::vector<wire::SUnitStat>& stats,
    moho::Stats<moho::StatItem>& tree
  )
  {
    for (const wire::SUnitStat& stat : stats) {
      const std::string* const path = mSession != nullptr ? mSession->Names().Find(stat.name) : nullptr;
      if (path == nullptr) {
        ++mStats.unknownTableIds;
        continue;
      }
      moho::StatItem* const item = tree.GetItem(path->c_str(), true);
      if (item == nullptr) {
        continue;
      }
      item->mType = static_cast<moho::EStatType>(stat.type);
      item->mUseRealtimeSlot = stat.realtime ? 1 : 0;
      if (stat.type == wire::SUnitStat::kString) {
        const std::string* const text = mSession->Names().Find(stat.text);
        if (text == nullptr) {
          ++mStats.unknownTableIds;
          continue;
        }
        item->mValue = fa::string(text->c_str());
      } else {
        const auto bits = stat.type == wire::SUnitStat::kFloat
          ? std::bit_cast<std::int32_t>(wire::FloatFromWire(stat.bits))
          : static_cast<std::int32_t>(stat.bits);
        (stat.realtime ? item->mRealtimeValueBits : item->mPrimaryValueBits) = bits;
      }
      ++mStats.statsApplied;
    }
  }

  std::shared_ptr<const SAnimBinding> CSyncRebuilder::Binding(
    const std::uint32_t name,
    const moho::CAniSkel& skeleton
  )
  {
    const auto key = std::make_pair(static_cast<const void*>(&skeleton), name);
    if (const auto found = mBindings.find(key); found != mBindings.end()) {
      return found->second;
    }
    const std::string* const path = mSession != nullptr ? mSession->Names().Find(name) : nullptr;
    if (path == nullptr) {
      ++mStats.unknownTableIds;
      return nullptr; // not kept: the name may come with a later record
    }
    auto binding = std::make_shared<SAnimBinding>(BindAnimation(moho::GetScaResource(path->c_str()), skeleton));
    if (!binding->Plays()) {
      ++mStats.poseTracksUnplayable;
      scfa::Warnf(
        "server views: animation %s doesn't play here (%s); bones it moves hold still",
        path->c_str(),
        binding->resource == nullptr ? "not loaded" : "no frames"
      );
    }
    mBindings.emplace(key, binding);
    return binding;
  }

  void CSyncRebuilder::TakePlayback(
    SHeldEntity& held,
    const wire::SUnitPose& bones,
    const std::uint32_t beat,
    const std::size_t boneCount
  )
  {
    // Plan WP8.5 (PoseLane.h): whole, the tracks and covered bones as they are; else the tracks when they came and
    // the flags that flip.
    const std::shared_ptr<const moho::CAniSkel> skeleton = held.pose ? held.pose->GetSkeleton() : nullptr;
    if (!bones.whole && bones.hasTracks && bones.timingOnly) {
      // The same tracks, new timing.
      if (bones.tracks.size() != held.poseTracks.size()) {
        ++mStats.poseBonesBad;
      }
      for (std::size_t i = 0; i < bones.tracks.size() && i < held.poseTracks.size(); ++i) {
        SHeldEntity::STrack& track = held.poseTracks[i];
        track.sent.time = bones.tracks[i].time;
        track.sent.step = bones.tracks[i].step;
        track.sent.ramp = bones.tracks[i].ramp;
        track.originBeat = beat - bones.tracks[i].beatsAgo;
      }
      mStats.poseTrackLists += 1u;
    } else if (bones.whole || bones.hasTracks) {
      held.poseTracks.clear();
      for (const wire::SPoseTrack& sent : bones.tracks) {
        SHeldEntity::STrack& track = held.poseTracks.emplace_back();
        track.sent = sent;
        track.originBeat = beat - sent.beatsAgo;
        track.binding = skeleton ? Binding(sent.name, *skeleton) : nullptr;
      }
      mStats.poseTrackLists += 1u;
    }
    if (bones.whole) {
      held.poseCovered.assign(boneCount, 0u);
      for (const std::uint16_t index : bones.covered) {
        if (index < boneCount) {
          held.poseCovered[index] = 1u;
        } else {
          ++mStats.poseBonesBad;
        }
      }
    } else if (!bones.covered.empty()) {
      if (held.poseCovered.size() != boneCount) {
        held.poseCovered.assign(boneCount, 0u);
      }
      for (const std::uint16_t index : bones.covered) {
        if (index < boneCount) {
          held.poseCovered[index] ^= 1u;
        } else {
          ++mStats.poseBonesBad;
        }
      }
    }
    held.posePlaying = std::find(held.poseCovered.begin(), held.poseCovered.end(), 1u) != held.poseCovered.end();
  }

  void CSyncRebuilder::UpdatePoses(
    const wire::SEntityRecord& record,
    SHeldEntity& held,
    const wire::SUnitPose* const bones,
    const std::uint32_t beat,
    moho::SSTIUnitVariableData& data
  )
  {
    // The skeleton of the unit's mesh as this client resolved it, and its blueprint's scale (`Unit::SetMesh`).
    std::shared_ptr<const moho::CAniSkel> skeleton;
    if (moho::RScmResource* const mesh = held.data.mScmResource.get(); mesh != nullptr) {
      skeleton = mesh->GetSkeleton();
    }
    if (!skeleton) {
      mStats.posesWithoutMesh += bones != nullptr ? 1u : 0u;
      held.pose.reset();
      held.poseSkeleton = nullptr;
      held.poseBones.clear();
      held.poseMoving = false;
      held.poseTracks.clear();
      held.poseCovered.clear();
      held.posePlaying = false;
      data.mSharedPose.reset();
      data.mPriorSharedPose.reset();
      return;
    }
    const bool made = !held.pose || held.poseSkeleton != skeleton.get();
    if (made) {
      float scale = 1.0f;
      if (record.blueprint < mBlueprints.size() && mBlueprints[record.blueprint] != nullptr) {
        scale = static_cast<const moho::RUnitBlueprint*>(mBlueprints[record.blueprint])->Display.UniformScale;
      }
      held.pose.reset(new moho::CAniPose(skeleton, scale));
      held.poseSkeleton = skeleton.get();
      held.poseBones.clear();
      held.poseTracks.clear();
      held.poseCovered.clear();
      held.posePlaying = false;
      ++mStats.posesMade;
    }
    // Plan WP8.4: a pose carries the unit's world transform, and the mesh draws every bone through it (the skinning
    // palette takes the bones' composites), blending the prior pose into the current one. In lockstep every tick
    // steps a unit's poses, so the prior one stands where the unit stood a beat ago. Here a unit that moved steps its
    // poses too, with or without bones: otherwise one pose stands at both ends, and the body jumps a beat's way at
    // each beat while the unit's transforms glide.
    const bool moved = !SameTransform(held.data.mCurTransform, held.data.mLastTransform);
    std::shared_ptr<moho::CAniPose> prior = held.pose;
    thread_local std::vector<std::uint8_t> wasCovered;
    wasCovered.assign(held.poseCovered.begin(), held.poseCovered.end());
    if (bones != nullptr) {
      TakePlayback(held, *bones, beat, held.pose->mBones.size());
    }
    if (bones == nullptr && moved && !held.posePlaying) {
      held.pose.reset(new moho::CAniPose(*held.pose)); // the same bones, a beat on
      held.poseMoving = true;
    } else if (bones != nullptr || held.posePlaying) {
      // A new current pose, as `CAniActor` steps: a copy of the last one with the lane's bones over it.
      std::shared_ptr<moho::CAniPose> next(new moho::CAniPose(*held.pose));
      moho::CAniPoseBone* const first = next->mBones.begin();
      const std::size_t count = next->mBones.size();
      static const wire::SUnitPose kNoBones{};
      const wire::SUnitPose* const lane = bones != nullptr ? bones : &kNoBones;
      if (lane->whole) {
        if (lane->bones.size() != count) {
          ++mStats.poseBonesBad;
        }
        held.poseBones = lane->bones;
      } else if (held.poseBones.size() != count) {
        if (bones != nullptr) {
          ++mStats.poseBonesBad; // differences against values this client never got: wait for a whole one
        }
        held.poseBones.clear();
      }
      const auto writeValue = [&](const std::size_t index) {
        const wire::SPoseBone& value = held.poseBones[index];
        float position[3];
        float rotation[4];
        wire::DequantizeBone(value, position, rotation);
        moho::VTransform local;
        local.orient_.x = rotation[0];
        local.orient_.y = rotation[1];
        local.orient_.z = rotation[2];
        local.orient_.w = rotation[3];
        local.pos_.x = position[0];
        local.pos_.y = position[1];
        local.pos_.z = position[2];
        first[index].SetLocalTransform(local);
        first[index].mVisible = value.visible ? 1u : 0u;
        first[index].mSkipNextInterp = value.skipInterp ? 1u : 0u;
      };
      for (std::size_t i = 0; i < lane->bones.size() && held.poseBones.size() == count; ++i) {
        const std::size_t index = lane->whole ? i : lane->indices[i];
        if (index >= count) {
          ++mStats.poseBonesBad;
          continue;
        }
        wire::SPoseBone& value = held.poseBones[index];
        if (!lane->whole) {
          const wire::SPoseBone& step = lane->bones[i];
          for (std::size_t c = 0; c < 3; ++c) {
            value.position[c] += step.position[c];
          }
          for (std::size_t c = 0; c < 4; ++c) {
            value.rotation[c] += step.rotation[c];
          }
          value.visible = step.visible;
          value.skipInterp = step.skipInterp;
        }
        writeValue(index);
        ++mStats.poseBonesApplied;
      }
      // Plan WP8.5: a bone the client played last beat and no longer does takes the value it holds; a covered bone
      // its own playback at this beat.
      if (held.poseBones.size() == count) {
        for (std::size_t index = 0; index < count && index < wasCovered.size(); ++index) {
          const bool covered = index < held.poseCovered.size() && held.poseCovered[index] != 0u;
          if (wasCovered[index] != 0u && !covered && !lane->whole) {
            writeValue(index);
          }
        }
      }
      if (held.posePlaying && held.poseCovered.size() == count) {
        if (const std::shared_ptr<const moho::CAniSkel> skeletonNow = next->GetSkeleton(); skeletonNow) {
          thread_local std::vector<SPlayedTrack> played;
          thread_local std::vector<moho::VTransform> playedBones;
          thread_local std::vector<std::uint8_t> written;
          played.clear();
          for (const SHeldEntity::STrack& track : held.poseTracks) {
            if (track.binding == nullptr) {
              continue;
            }
            played.push_back(
              {track.binding.get(),
               track.sent.looping,
               track.sent.overwrite,
               TrackTimeAt(
                 track.sent.time,
                 track.sent.step,
                 track.sent.ramp,
                 beat - track.originBeat,
                 track.sent.looping,
                 track.binding->duration
               )}
            );
          }
          playedBones.resize(count);
          written.assign(count, 0u);
          PlayTracks(*skeletonNow, next->mScale, played, playedBones, written);
          for (std::size_t index = 0; index < count; ++index) {
            if (held.poseCovered[index] == 0u) {
              continue;
            }
            // Its playback, drawn visible and interpolated; held as the server holds it (quantised), the value a
            // difference starts from when it stops being covered.
            const moho::VTransform& local = playedBones[index];
            first[index].SetLocalTransform(local);
            first[index].mVisible = 1u;
            first[index].mSkipNextInterp = 0u;
            const float position[3] = {local.pos_.x, local.pos_.y, local.pos_.z};
            const float rotation[4] = {local.orient_.x, local.orient_.y, local.orient_.z, local.orient_.w};
            if (index < held.poseBones.size()) {
              held.poseBones[index] = wire::QuantizeBone(position, rotation, true, false);
            }
            ++mStats.poseBonesPlayed;
          }
        }
      }
      next->ForgetKnownState();
      held.pose = std::move(next);
      held.poseMoving = true;
      ++mStats.poseBeats;
    } else {
      held.poseMoving = false; // still: the session interpolates nothing
    }
    held.pose->SetWorldTransform(held.data.mCurTransform);
    if (made) {
      // A unit new to this client (made, or come into sight): nothing to blend from but where it stood a beat ago.
      // The pose just made was never placed (it stands at the map's corner) and holds the bind pose; lockstep's prior
      // pose is the unit's own a tick before. So both ends get these bones, the prior one at the last transform.
      prior.reset(new moho::CAniPose(*held.pose));
      prior->SetWorldTransform(held.data.mLastTransform);
    } else if (prior == held.pose) {
      prior->SetWorldTransform(held.data.mCurTransform);
    }
    data.mPriorSharedPose = prior;
    data.mSharedPose = held.pose;
  }

  void CSyncRebuilder::ApplyDeposits(
    moho::SSyncData& packet
  )
  {
    if (mSession == nullptr || (packet.mSimResources.get() == nullptr && !mNoSim)) {
      return; // no session record, or a beat without the sim's deposits: the packet's stays
    }
    if (!mResources) {
      mResources.reset(new moho::CSimResources());
    }
    const std::vector<wire::SDeposit>& deposits = mSession->Deposits();
    for (; mDepositsApplied < deposits.size(); ++mDepositsApplied) {
      const wire::SDeposit& deposit = deposits[mDepositsApplied];
      scfa::Rect2i footprint{};
      footprint.x0 = deposit.x0;
      footprint.z0 = deposit.z0;
      footprint.x1 = deposit.x1;
      footprint.z1 = deposit.z1;
      mResources->AddDeposit(static_cast<moho::EDepositType>(deposit.type), &footprint);
    }
    if (packet.mSimResources.get() != nullptr) {
      // Check: the client's deposits are the sim's, in order.
      moho::CSimResources& sim = *packet.mSimResources.get();
      fa::mutex::scoped_lock simLock(sim.lock_);
      fa::mutex::scoped_lock ownLock(mResources->lock_);
      bool same = sim.deposits_.size() == mResources->deposits_.size();
      for (std::size_t i = 0; same && i < sim.deposits_.size(); ++i) {
        const moho::ResourceDeposit& a = sim.deposits_[i];
        const moho::ResourceDeposit& b = mResources->deposits_[i];
        same = a.depositType == b.depositType && a.footprintRect.x0 == b.footprintRect.x0 &&
          a.footprintRect.z0 == b.footprintRect.z0 && a.footprintRect.x1 == b.footprintRect.x1 &&
          a.footprintRect.z1 == b.footprintRect.z1;
      }
      mStats.depositMismatches += same ? 0u : 1u;
    }
    packet.mSimResources = mResources;
  }

  CSyncRebuilder::~CSyncRebuilder()
  {
    mSimTerrain.reset();
  }

  std::uint64_t CSyncRebuilder::TerrainCellsDiffering() const noexcept
  {
    const moho::CHeightField* const sim = mSimTerrain.get();
    if (sim == nullptr || !mTerrain) {
      return 0u;
    }
    if (sim->width != mTerrain->width || sim->height != mTerrain->height) {
      return static_cast<std::uint64_t>(sim->width) * static_cast<std::uint64_t>(sim->height);
    }
    const std::size_t cells = static_cast<std::size_t>(sim->width) * static_cast<std::size_t>(sim->height);
    std::uint64_t differing = 0;
    for (std::size_t i = 0; i < cells; ++i) {
      differing += sim->data[i] != mTerrain->data[i] ? 1u : 0u;
    }
    return differing;
  }

  void CSyncRebuilder::SeedTerrain(
    const moho::CHeightField& heights
  )
  {
    if (mTerrain) {
      return;
    }
    mTerrain.reset(new moho::CHeightField(heights.width - 1, heights.height - 1));
    std::copy_n(
      heights.data, static_cast<std::size_t>(heights.width) * static_cast<std::size_t>(heights.height), mTerrain->data
    );
  }

  void CSyncRebuilder::ApplyTerrain(
    moho::SSyncData& packet
  )
  {
    const moho::CHeightField* const sim = packet.mTerrainUpdate.get();
    if (mSession != nullptr && sim == nullptr && mNoSim && !mTerrain) {
      mStats.terrainEdits += mSession->TakeTerrainEdits().size(); // no heights to apply them to (the probe): counted
      return;
    }
    if (mSession == nullptr || (sim == nullptr && !mNoSim)) {
      return; // no session record, or a beat without the sim's field: the packet's stays
    }
    if (!mTerrain) {
      // The heights as the map loads them. A networked client loads them from the map file
      // (WP12); in loopback the first beat's field is that, before any edit.
      mTerrain.reset(new moho::CHeightField(sim->width - 1, sim->height - 1));
      std::copy_n(
        sim->data, static_cast<std::size_t>(sim->width) * static_cast<std::size_t>(sim->height), mTerrain->data
      );
    }
    const std::vector<wire::STerrainEdit> edits = mSession->TakeTerrainEdits();
    fa::vector<scfa::Rect2i> rects;
    for (const wire::STerrainEdit& edit : edits) {
      scfa::Rect2i rect{};
      rect.x0 = edit.dirty.x0;
      rect.z0 = edit.dirty.z0;
      rect.x1 = edit.dirty.x1;
      rect.z1 = edit.dirty.z1;
      rects.push_back(rect);
      if (
        edit.cells.x0 > edit.cells.x1 || edit.cells.x0 < 0 || edit.cells.z0 < 0 || edit.cells.x1 >= mTerrain->width ||
        edit.cells.z1 >= mTerrain->height
      ) {
        continue; // outside this field: nothing to write
      }
      const std::ptrdiff_t rowCells = edit.cells.x1 - edit.cells.x0 + 1;
      auto height = edit.heights.begin();
      std::size_t changed = 0;
      int largest = 0;
      std::int32_t sampleX = -1;
      std::int32_t sampleZ = -1;
      int sampleOld = 0;
      int sampleNew = 0;
      for (std::int32_t z = edit.cells.z0; z <= edit.cells.z1; ++z, height += rowCells) {
        std::uint16_t* const row = mTerrain->data + static_cast<std::ptrdiff_t>(z) * mTerrain->width;
        for (std::ptrdiff_t i = 0; i < rowCells; ++i) {
          const int before = row[edit.cells.x0 + i];
          const int after = height[i];
          if (before != after) {
            ++changed;
            if (std::abs(after - before) > largest) {
              largest = std::abs(after - before);
              sampleX = edit.cells.x0 + static_cast<std::int32_t>(i);
              sampleZ = z;
              sampleOld = before;
              sampleNew = after;
            }
          }
        }
        std::copy_n(height, rowCells, row + edit.cells.x0);
      }
      // What an edit did to the client's heights (raw units, 1/128 of a world unit): the first few, to tell FAF's
      // flattening (small changes) from heights in another scale or place.
      if (mTerrainEditsLogged < 10) {
        ++mTerrainEditsLogged;
        scfa::Logf(
          "server driver terrain edit: cells x %d-%d, z %d-%d, %zu changed, largest change %d (cell %d,%d: %d -> %d)",
          static_cast<int>(edit.cells.x0),
          static_cast<int>(edit.cells.x1),
          static_cast<int>(edit.cells.z0),
          static_cast<int>(edit.cells.z1),
          changed,
          largest,
          static_cast<int>(sampleX),
          static_cast<int>(sampleZ),
          sampleOld,
          sampleNew
        );
      }
      ++mStats.terrainEdits;
    }
    // Checks, with a sim: the same rectangles as the sim's, and the same heights everywhere after an edit.
    if (sim != nullptr) {
      bool sameRects = rects.size() == packet.mPlayableRectUpdates.size();
      for (std::size_t i = 0; sameRects && i < rects.size(); ++i) {
        const scfa::Rect2i& a = rects[i];
        const scfa::Rect2i& b = packet.mPlayableRectUpdates[i];
        sameRects = a.x0 == b.x0 && a.z0 == b.z0 && a.x1 == b.x1 && a.z1 == b.z1;
      }
      mStats.terrainRectMismatches += sameRects ? 0u : 1u;
      mSimTerrain = packet.mTerrainUpdate; // for `TerrainCellsDiffering`
    }
    packet.mPlayableRectUpdates.swap(rects);
    packet.mTerrainUpdate = mTerrain;
  }

  moho::CSndParams* CSyncRebuilder::ResolveSound(
    const std::uint32_t id
  )
  {
    if (id == wire::COrdinalTable::kNone || mSession == nullptr) {
      return nullptr;
    }
    if (id < mSounds.size() && mSounds[id] != nullptr) {
      return mSounds[id];
    }
    const wire::SSoundEntry* const entry = mSession->Sounds().Find(id);
    if (entry == nullptr) {
      ++mStats.unknownTableIds;
      return nullptr;
    }
    if (mSounds.size() <= id) {
      mSounds.resize(id + 1u, nullptr);
    }
    // The process's interned params for these names, as `Sound{...}` makes them.
    mSounds[id] = moho::SND_FindOrCreateParams(
      fa::string(entry->bank.c_str()),
      fa::string(entry->cue.c_str()),
      fa::string(entry->lodCutoff.c_str()),
      fa::string(entry->rpcLoop.c_str())
    );
    return mSounds[id];
  }

  std::shared_ptr<moho::CD3DBatchTexture> CSyncRebuilder::ResolveUnderlay(
    const std::uint32_t id
  )
  {
    if (id == wire::COrdinalTable::kNone || mSession == nullptr) {
      return {};
    }
    if (id < mUnderlays.size() && mUnderlays[id].resolved) {
      return mUnderlays[id].texture;
    }
    const std::string* const path = mSession->Names().Find(id);
    if (path == nullptr) {
      ++mStats.unknownTableIds;
      return {};
    }
    if (mUnderlays.size() <= id) {
      mUnderlays.resize(id + 1u);
    }
    // As `Entity::SetStrategicUnderlay`: the file texture, no border; kept for the session.
    // Through the client's texture hook (CD3DBatchTexture.h): a build without a client (the
    // sim-only headless) loads no texture, as its sim holds none.
    mUnderlays[id].texture = moho::sBatchTextureFromFile != nullptr ? moho::sBatchTextureFromFile(path->c_str(), 0u)
                                                                    : std::shared_ptr<moho::CD3DBatchTexture>{};
    mUnderlays[id].resolved = true;
    return mUnderlays[id].texture;
  }

  void CSyncRebuilder::SetContent(
    std::vector<const moho::REntityBlueprint*> blueprints,
    std::vector<moho::RMeshBlueprint*> meshes
  )
  {
    mBlueprints = std::move(blueprints);
    mMeshes = std::move(meshes);
    mMeshResources.assign(mMeshes.size(), SMeshResource{});
  }

  const char* CSyncRebuilder::BlueprintName(
    const std::uint32_t ordinal
  ) const noexcept
  {
    return ordinal < mBlueprints.size() && mBlueprints[ordinal] != nullptr ? mBlueprints[ordinal]->mBlueprintId.c_str()
                                                                           : "";
  }

  const char* CSyncRebuilder::MeshName(
    const std::uint32_t ordinal
  ) const noexcept
  {
    return ordinal < mMeshes.size() && mMeshes[ordinal] != nullptr ? mMeshes[ordinal]->mBlueprintId.c_str() : "";
  }

  void CSyncRebuilder::ResolveMesh(
    const std::uint32_t ordinal,
    moho::SSTIEntityVariableData& data
  )
  {
    // As `Entity::SetMesh`: the blueprint and its LOD-resolved mesh, looked up once per mesh.
    if (ordinal >= mMeshes.size() || mMeshes[ordinal] == nullptr) {
      data.mMeshBlueprint = nullptr;
      data.mScmResource.reset();
      return;
    }
    SMeshResource& cached = mMeshResources[ordinal];
    if (!cached.resolved) {
      cached.resource = mMeshes[ordinal]->GetMesh();
      cached.resolved = true;
    }
    data.mMeshBlueprint = mMeshes[ordinal];
    data.mScmResource = cached.resource;
  }

  moho::VTransform CSyncRebuilder::ShownTransform(
    const wire::SEntityRecord& record,
    const std::uint32_t beat
  ) const
  {
    const wire::QuantizedPosition position =
      mCodec.deadReckoning ? wire::PredictPosition(record, beat, mCodec) : record.position;
    const std::array<float, 4> q = record.yawOnly ? wire::YawToQuaternion(wire::PredictYaw(record, beat, mCodec))
                                                  : wire::UnpackQuaternion(record.orientation);
    moho::VTransform transform{};
    transform.orient_ = moho::math::Quaternionf(q[3], q[0], q[1], q[2]);
    transform.pos_ = record.farPosition
      ? moho::math::Vector3f(record.farValue[0], record.farValue[1], record.farValue[2])
      : moho::math::Vector3f(
          mCodec.position.x.Decode(position[0]),
          mCodec.position.y.Decode(position[1]),
          mCodec.position.z.Decode(position[2])
        );
    return transform;
  }

  bool CSyncRebuilder::Apply(
    const std::span<const std::uint8_t> frameBytes,
    moho::SSyncData& packet
  )
  {
    using Clock = std::chrono::steady_clock;
    const Clock::time_point start = Clock::now();
    // The frame, against the one decoded last (the only baseline this client keeps).
    const std::uint32_t baselineId = wire::PeekFrameBaseline(frameBytes);
    const wire::SViewFrame* baseline = nullptr;
    if (baselineId != wire::kNoBaseline) {
      if (!mHasShown || mShown.frameId != baselineId) {
        ++mStats.decodeFailures;
        return false;
      }
      baseline = &mShown;
    }
    wire::BitReader reader(frameBytes);
    wire::SViewFrame frame;
    if (!wire::DecodeFrame(reader, baseline, mCodec, frame)) {
      ++mStats.decodeFailures;
      return false;
    }
    return SwapInFrame(frame, frameBytes.size(), packet, start);
  }

  bool CSyncRebuilder::ApplyFrame(
    wire::SViewFrame frame,
    const std::size_t wireBytes,
    moho::SSyncData& packet
  )
  {
    return SwapInFrame(frame, wireBytes, packet);
  }

  bool CSyncRebuilder::SwapInFrame(
    wire::SViewFrame& frame,
    const std::size_t wireBytes,
    moho::SSyncData& packet
  )
  {
    return SwapInFrame(frame, wireBytes, packet, std::chrono::steady_clock::now());
  }

  bool CSyncRebuilder::SwapInFrame(
    wire::SViewFrame& frame,
    const std::size_t wireBytes,
    moho::SSyncData& packet,
    const std::chrono::steady_clock::time_point start
  )
  {
    using Clock = std::chrono::steady_clock;
    ++mStats.frames;
    mStats.frameBytes += wireBytes;

    const Clock::time_point decoded = Clock::now();
    ApplyTerrain(packet);
    thread_local SFrameDeltaRefs delta;
    {
      SCFA_PROFILE_ZONE_NAMED("SwapInFrame::ComputeFrameDelta");
      ComputeFrameDeltaRefs(mHasShown ? &mShown : nullptr, frame, delta);
    }
    const Clock::time_point compared = Clock::now();
    const std::uint32_t beat = frame.beat;

    // What the handed packet says, for what the wire does not carry and for the checks.
    const auto packetEntities = IndexById(packet.mNewEntities);
    const auto packetUnits = IndexById(packet.mNewUnits);
    const auto packetEntityUpdates = IndexById(packet.mEntityUpdates);
    const auto packetErased = IdSet(packet.mEraseIds);
    const auto packetDeleted = IdSet(packet.mDeleteIds);

    fa::vector<moho::SCreateEntityParams> newEntities;
    fa::vector<moho::SCreateUnitParams> newUnits;
    fa::vector<moho::EntId> eraseIds;
    fa::vector<moho::EntId> deleteIds;
    std::vector<std::uint32_t> createdIds;
    std::vector<std::uint32_t> erasedIds; // still updated this beat: `DoBeat` erases after updates
    createdIds.reserve(delta.created.size());

    const auto create = [&](const wire::SEntityRecord& record) {
      const moho::REntityBlueprint* const blueprint =
        record.blueprint < mBlueprints.size() ? mBlueprints[record.blueprint] : nullptr;
      if (blueprint == nullptr) {
        ++mStats.noBlueprint;
        if (record.isUnit) {
          // A unit this client's rules have no blueprint for (game data that differs from the server's): the session
          // can't make it, so the client doesn't show it. Held as not live, its updates and removal pass it by.
          ++mStats.unitsWithoutBlueprint;
          mHeld[record.id] = SHeldEntity{};
          mHeld[record.id].unmade = true;
          return;
        }
      }
      SHeldEntity& held = mHeld[record.id];
      held = SHeldEntity{};
      held.live = true;
      held.seen = true;
      if (record.isUnit) {
        // The unit's constants from the frame and a stats tree of the client's own, filled from
        // the frame's stats (below).
        held.stats.reset(new moho::Stats<moho::StatItem>(), [](moho::Stats<moho::StatItem>* const root) {
          SCFA_NONVIRTUAL_DESTROY(delete root);
        });
        moho::SCreateUnitParams params{};
        params.mEntityId = record.id;
        params.mBlueprint = blueprint;
        params.mTickCreated = record.tickCreated;
        params.mConstDat.mBuildStateTag = record.unit.buildStateTag;
        params.mConstDat.mFake = record.unit.fake;
        params.mConstDat.mStatsRoot = held.stats;
        if (const auto it = packetUnits.find(record.id); it != packetUnits.end()) {
          mStats.blueprintMismatches += it->second->mBlueprint != blueprint ? 1u : 0u;
          mStats.unitConstantsMissing += it->second->mConstDat.mBuildStateTag != record.unit.buildStateTag ||
              it->second->mConstDat.mFake != record.unit.fake
            ? 1u
            : 0u;
          mStats.tickMismatches += it->second->mTickCreated != params.mTickCreated ? 1u : 0u;
        } else {
          ++mStats.createdNotInPacket;
        }
        newUnits.push_back(params);
      } else {
        moho::SCreateEntityParams params{};
        params.mEntityId = record.id;
        params.mBlueprint = blueprint;
        params.mTickCreated = record.tickCreated;
        if (const auto it = packetEntities.find(record.id); it != packetEntities.end()) {
          mStats.blueprintMismatches += it->second->mBlueprint != blueprint ? 1u : 0u;
          mStats.tickMismatches += it->second->mTickCreated != params.mTickCreated ? 1u : 0u;
        } else {
          ++mStats.createdNotInPacket;
        }
        newEntities.push_back(params);
      }
      ++mStats.created;
      createdIds.push_back(record.id);
    };

    // Removals: a live entity goes (delete); an orphaned record leaving the frame has no
    // entity in the id map any more.
    mRemoved.clear();
    for (const std::uint32_t id : delta.removed) {
      const auto it = mHeld.find(id);
      if (it != mHeld.end() && it->second.live) {
        deleteIds.push_back(static_cast<moho::EntId>(id));
        ++mStats.deleted;
        mStats.deleteMismatches += !packetDeleted.contains(id) ? 1u : 0u;
        if (mKeepRemoved) {
          // Plan WP9.3: an effect placed at it in this same beat (an impact) still finds its last state.
          SRemoved& removed = mRemoved[id];
          removed.data = std::move(it->second.data);
          if (const wire::SEntityRecord* const record = ShownRecord(id); record != nullptr) {
            removed.blueprint = record->blueprint < mBlueprints.size() ? mBlueprints[record->blueprint] : nullptr;
            removed.isUnit = record->isUnit;
          }
        }
      }
      mHeld.erase(id);
    }
    for (const wire::SEntityRecord* const record : delta.created) {
      if (IsOrphaned(*record)) {
        mHeld[record->id] = SHeldEntity{}; // erased before this client saw it
      } else {
        create(*record);
      }
    }
    for (const SFrameDeltaRefs::SChange& change : delta.changed) {
      const auto it = mHeld.find(change.record->id);
      const bool live = it != mHeld.end() && it->second.live;
      if (IsOrphaned(*change.record)) {
        if (it != mHeld.end() && it->second.unmade) {
          it->second = SHeldEntity{}; // its id may come back as another entity
        }
        if (live) {
          eraseIds.push_back(static_cast<moho::EntId>(change.record->id));
          it->second.live = false;
          erasedIds.push_back(change.record->id);
          ++mStats.erased;
          mStats.eraseMismatches += !packetErased.contains(change.record->id) ? 1u : 0u;
        }
      } else if (!live && (it == mHeld.end() || !it->second.unmade)) {
        create(*change.record); // an id reused after an erase
      }
    }
    if (createdIds.size() > 1u) {
      std::sort(createdIds.begin(), createdIds.end());
    }
    for (const std::uint32_t id : packetErased) {
      mStats.eraseMismatches +=
        std::find(eraseIds.begin(), eraseIds.end(), static_cast<moho::EntId>(id)) == eraseIds.end() ? 1u : 0u;
    }
    for (const std::uint32_t id : packetDeleted) {
      const bool transient = packetEntities.contains(id) || packetUnits.contains(id);
      if (
        !transient && std::find(deleteIds.begin(), deleteIds.end(), static_cast<moho::EntId>(id)) == deleteIds.end()
      ) {
        ++mStats.deleteMismatches;
      }
    }
    for (const auto& [id, params] : packetEntities) {
      mStats.packetCreatedNotRebuilt += !std::binary_search(createdIds.begin(), createdIds.end(), id) ? 1u : 0u;
    }
    for (const auto& [id, params] : packetUnits) {
      mStats.packetCreatedNotRebuilt += !std::binary_search(createdIds.begin(), createdIds.end(), id) ? 1u : 0u;
    }

    // Entity updates: every live entity whose frame record changed, that the packet updates
    // (data the frame has no field for), or whose last transform has not caught up with its
    // current one (the UI interpolates between them).
    const auto updatable = [&](const std::uint32_t id) {
      const auto it = mHeld.find(id);
      return it != mHeld.end() && (it->second.live || std::binary_search(erasedIds.begin(), erasedIds.end(), id));
    };
    fa::vector<moho::SEntityVariableUpdateEntry> entityUpdates;
    entityUpdates.reserve(packet.mEntityUpdates.size() + delta.changed.size() + delta.created.size());
    // `frame.entities`, `delta.changed`, `createdIds`, `erasedIds`, `mUnsettled`, and `mPoseLane` are all in ascending
    // id order.
    auto changeCursor = delta.changed.begin();
    auto unsettledCursor = mUnsettled.cbegin();
    auto createdCursor = createdIds.cbegin();
    auto erasedCursor = erasedIds.cbegin();
    std::size_t entityPoseAt = 0;
    std::vector<std::uint32_t> unsettled;
    const bool hasPacketEntityUpdates = !packetEntityUpdates.empty();
    {
      SCFA_PROFILE_ZONE_NAMED("SwapInFrame::EntityUpdates");
      for (const wire::SEntityRecord& record : frame.entities) {
        while (changeCursor != delta.changed.end() && changeCursor->record->id < record.id) {
          ++changeCursor;
        }
        const bool changed = changeCursor != delta.changed.end() && changeCursor->record->id == record.id;
        const bool moving = mCodec.deadReckoning &&
          (record.velocity != std::array<std::int32_t, 3>{} || record.verticalAcceleration != 0 || record.yawRate != 0);
        while (unsettledCursor != mUnsettled.cend() && *unsettledCursor < record.id) {
          ++unsettledCursor;
        }
        const bool settling = unsettledCursor != mUnsettled.cend() && *unsettledCursor == record.id;
        while (createdCursor != createdIds.cend() && *createdCursor < record.id) {
          ++createdCursor;
        }
        const bool created = createdCursor != createdIds.cend() && *createdCursor == record.id;
        // Nearly every record of a big map is a tree or a wreck standing where it stood: passed by without a look-up.
        if (!changed && !moving && !settling && !record.isUnit && !hasPacketEntityUpdates && !created) {
          continue;
        }
        const auto heldIt = mHeld.find(record.id);
        if (heldIt == mHeld.end()) {
          continue;
        }
        while (erasedCursor != erasedIds.cend() && *erasedCursor < record.id) {
          ++erasedCursor;
        }
        const bool erased = erasedCursor != erasedIds.cend() && *erasedCursor == record.id;
        if (!heldIt->second.live && !erased) {
          continue;
        }
        SHeldEntity& held = heldIt->second;
        const auto packetIt = hasPacketEntityUpdates ? packetEntityUpdates.find(record.id) : packetEntityUpdates.end();
        const bool fromPacket = hasPacketEntityUpdates && packetIt != packetEntityUpdates.end();
        // A unit's poses reach its mesh only with an entity update (`UserEntity::ApplyEntityDataUpdate` sets the mesh's
        // pose pair; the unit update only stores it), and lockstep sends one with every unit update
        // (`Unit::SyncInterface`). So a unit with bones this beat, or whose pose moved last beat (this beat gives it
        // the still pair), gets one too: else a unit that stopped kept its last pair, frozen mid-stride or swinging
        // between two poses every beat.
        bool posing = false;
        if (mNoSim && record.isUnit) {
          posing = held.poseMoving;
          if (!posing && mPoseLane != nullptr) {
            while (entityPoseAt < mPoseLane->size() && (*mPoseLane)[entityPoseAt].id < record.id) {
              ++entityPoseAt;
            }
            posing = entityPoseAt < mPoseLane->size() && (*mPoseLane)[entityPoseAt].id == record.id;
          }
        }
        if (!created && !fromPacket && !moving && !settling && !changed && !posing) {
          continue;
        }

        moho::SEntityVariableUpdateEntry entry{};
        entry.mEntityId = static_cast<moho::EntId>(record.id);
        // The client's own copy with the frame's fields over it; mesh, sounds and the underlay
        // texture resolved from the frame's ids.
        entry.mVariableData = held.data;
        moho::SSTIEntityVariableData& data = entry.mVariableData;
        if (fromPacket) {
          ++mStats.entityDataBorrowed;
        }
        UnpackAppearance(record.appearance, data);
        ResolveMesh(record.appearance.mesh, data);
        data.mAmbientSound = ResolveSound(record.appearance.ambientSound);
        data.mRumbleSound = ResolveSound(record.appearance.rumbleSound);
        data.mUnderlayTexture = ResolveUnderlay(record.appearance.underlay);
        const moho::VTransform shown = ShownTransform(record, beat);
        // Issue #529: a jump (a warp in the sim) has no last transform to slide from, as in lockstep, where the sim's
        // last transform is its current after `Entity::Warp`. It also gives a made-up beat no motion to carry on.
        const bool jumped = !created && changed && changeCursor->record->jumped;
        moho::VTransform jumpLast = shown;
        if (jumped && changeCursor->record->jumpStarts) {
          const wire::QuantizedPosition& start = changeCursor->record->jumpStart;
          jumpLast.pos_ = moho::math::Vector3f(
            mCodec.position.x.Decode(start[0]), mCodec.position.y.Decode(start[1]), mCodec.position.z.Decode(start[2])
          );
        }
        const bool unitJump = jumped && record.isUnit;
        if (jumped) {
          ++mStats.jumps;
        }
        if (unitJump) {
          ++mStats.unitJumps;
        }
        if (jumped && (mStats.jumps <= 10u || (unitJump && mStats.unitJumps <= 10u))) {
          const moho::REntityBlueprint* const blueprint =
            record.blueprint < mBlueprints.size() ? mBlueprints[record.blueprint] : nullptr;
          const moho::math::Vector3f& from = held.data.mCurTransform.pos_;
          scfa::Logf(
            "sync rebuild: beat %u entity 0x%08x (%s) jumped from (%.1f, %.1f, %.1f) to (%.1f, %.1f, %.1f), beat "
            "starts "
            "at (%.1f, %.1f, %.1f)",
            static_cast<unsigned>(beat),
            record.id,
            blueprint != nullptr ? blueprint->mBlueprintId.c_str() : "no blueprint",
            from.x,
            from.y,
            from.z,
            shown.pos_.x,
            shown.pos_.y,
            shown.pos_.z,
            jumpLast.pos_.x,
            jumpLast.pos_.y,
            jumpLast.pos_.z
          );
        }
        data.mLastTransform = created ? shown : (jumped ? jumpLast : held.data.mCurTransform);
        if (created && record.jumped && record.jumpStarts) {
          const wire::QuantizedPosition& start = record.jumpStart;
          data.mLastTransform.pos_ = moho::math::Vector3f(
            mCodec.position.x.Decode(start[0]), mCodec.position.y.Decode(start[1]), mCodec.position.z.Decode(start[2])
          );
        }
        data.mCurTransform = shown;
        if (!created) {
          // Issue #529: a step longer than any unit moves in a beat (aircraft cover about 3 units): the screen draws
          // the entity sliding across it. The first few are logged with their blueprint, to find what makes them.
          constexpr double kLargeStep = 8.0;
          const moho::math::Vector3f& from = data.mLastTransform.pos_;
          const double step = std::max(
            {std::fabs(static_cast<double>(shown.pos_.x - from.x)),
             std::fabs(static_cast<double>(shown.pos_.y - from.y)),
             std::fabs(static_cast<double>(shown.pos_.z - from.z))}
          );
          if (step > kLargeStep) {
            mStats.largestStep = std::max(mStats.largestStep, step);
            if (++mStats.largeSteps <= 40u) {
              const moho::REntityBlueprint* const blueprint =
                record.blueprint < mBlueprints.size() ? mBlueprints[record.blueprint] : nullptr;
              scfa::Logf(
                "sync rebuild: beat %u entity 0x%08x (%s) stepped %.1f in one beat, (%.1f, %.1f, %.1f) to (%.1f, %.1f, "
                "%.1f)",
                static_cast<unsigned>(beat),
                record.id,
                blueprint != nullptr ? blueprint->mBlueprintId.c_str() : "no blueprint",
                step,
                from.x,
                from.y,
                from.z,
                shown.pos_.x,
                shown.pos_.y,
                shown.pos_.z
              );
            }
          }
        }
        data.mHealth = record.health;
        data.mMaxHealth = record.maxHealth;
        data.mFractionComplete = record.fractionComplete;
        UnpackEntityFlags(record.flags, data);
        if (fromPacket) {
          const moho::SSTIEntityVariableData& sim = packetIt->second->mVariableData;
          mStats.meshMismatches += data.mMeshBlueprint != sim.mMeshBlueprint ? 1u : 0u;
          mStats.meshResourceMismatches += data.mScmResource.get() != sim.mScmResource.get() ? 1u : 0u;
          mStats.soundMismatches +=
            (data.mAmbientSound != sim.mAmbientSound ? 1u : 0u) + (data.mRumbleSound != sim.mRumbleSound ? 1u : 0u);
          mStats.underlayMismatches += data.mUnderlayTexture.get() != sim.mUnderlayTexture.get() ? 1u : 0u;
          const moho::math::Vector3f& actual = sim.mCurTransform.pos_;
          const double error = std::max(
            {std::fabs(static_cast<double>(actual.x - shown.pos_.x)),
             std::fabs(static_cast<double>(actual.y - shown.pos_.y)),
             std::fabs(static_cast<double>(actual.z - shown.pos_.z))}
          );
          mStats.maxPositionError = std::max(mStats.maxPositionError, error);
          const moho::VTransform& simTransform = sim.mCurTransform;
          const double dot = std::fabs(
            static_cast<double>(simTransform.orient_.w) * shown.orient_.w +
            static_cast<double>(simTransform.orient_.x) * shown.orient_.x +
            static_cast<double>(simTransform.orient_.y) * shown.orient_.y +
            static_cast<double>(simTransform.orient_.z) * shown.orient_.z
          );
          const double norms = std::sqrt(
            (static_cast<double>(simTransform.orient_.w) * simTransform.orient_.w +
             static_cast<double>(simTransform.orient_.x) * simTransform.orient_.x +
             static_cast<double>(simTransform.orient_.y) * simTransform.orient_.y +
             static_cast<double>(simTransform.orient_.z) * simTransform.orient_.z) *
            (static_cast<double>(shown.orient_.w) * shown.orient_.w +
             static_cast<double>(shown.orient_.x) * shown.orient_.x +
             static_cast<double>(shown.orient_.y) * shown.orient_.y +
             static_cast<double>(shown.orient_.z) * shown.orient_.z)
          );
          if (norms > 0.0) {
            const double degrees = 2.0 * std::acos(std::min(1.0, dot / norms)) * 57.29577951308232;
            mStats.maxOrientationError = std::max(mStats.maxOrientationError, degrees);
          }
          if (!mCodec.deadReckoning && error > 1.0) {
            // Outside the quantiser's range (clamped): the first few are logged to size the range.
            if (++mStats.positionsOutOfRange <= 10u) {
              const moho::REntityBlueprint* const blueprint =
                record.blueprint < mBlueprints.size() ? mBlueprints[record.blueprint] : nullptr;
              scfa::Logf(
                "loopback: entity 0x%08x (%s) at (%.1f, %.1f, %.1f) is outside the position quantiser",
                record.id,
                blueprint != nullptr ? blueprint->mBlueprintId.c_str() : "no blueprint",
                actual.x,
                actual.y,
                actual.z
              );
            }
          }
        } else if (settling && !changed && !moving) {
          ++mStats.settleUpdates;
        }
        held.data = data;
        if (!SameTransform(data.mCurTransform, data.mLastTransform)) {
          unsettled.push_back(record.id);
        }
        entityUpdates.push_back(std::move(entry));
        ++mStats.entityUpdates;
      }
    }
    mUnsettled = std::move(unsettled);
    for (const auto& [id, entry] : packetEntityUpdates) {
      mStats.packetUpdatesDropped += updatable(id) ? 0u : 1u;
    }

    // Unit updates: built from the client's own copy of each unit's data with the frame's unit
    // block over it, for every unit created now or whose unit block changed. Only the two
    // animation poses still come from the packet (the pose lane is WP8), so a unit the packet
    // updates gets an update too, to carry them.
    const auto packetUnitUpdates = IndexById(packet.mUnitUpdates);
    const bool hasPacketUnitUpdates = !packetUnitUpdates.empty();
    fa::vector<moho::SUnitVariableUpdateEntry> unitUpdates;
    unitUpdates.reserve(
      packet.mUnitUpdates.size() + delta.changed.size() + createdIds.size() + (mNoSim ? mPoseMoving.size() : 0u)
    );
    std::vector<std::uint32_t> nextPoseMoving;
    if (mNoSim) {
      nextPoseMoving.reserve(mPoseMoving.size());
    }
    {
      SCFA_PROFILE_ZONE_NAMED("SwapInFrame::UnitUpdates");
      auto changeIt = delta.changed.begin();
      auto createdCursor = createdIds.cbegin();
      auto erasedCursor = erasedIds.cbegin();
      auto unsettledCursor = mUnsettled.cbegin();
      auto poseMovingCursor = mPoseMoving.cbegin();
      std::size_t poseAt = 0; // the pose lane's units, ascending as the frame's records
      for (const wire::SEntityRecord& record : frame.entities) {
        while (changeIt != delta.changed.end() && changeIt->record->id < record.id) {
          ++changeIt;
        }
        if (!record.isUnit) {
          continue;
        }
        const bool unitChanged = changeIt != delta.changed.end() && changeIt->record->id == record.id &&
          (changeIt->fields & wire::kUnitFields) != 0u;
        while (createdCursor != createdIds.cend() && *createdCursor < record.id) {
          ++createdCursor;
        }
        const bool created = createdCursor != createdIds.cend() && *createdCursor == record.id;
        const auto packetIt = hasPacketUnitUpdates ? packetUnitUpdates.find(record.id) : packetUnitUpdates.end();
        const bool fromPacket = hasPacketUnitUpdates && packetIt != packetUnitUpdates.end();
        const wire::SUnitPose* bones = nullptr;
        bool poseMoving = false;
        bool moved = false; // plan WP8.4: its poses step with its transform (`UpdatePoses`)
        if (mNoSim) {
          while (mPoseLane != nullptr && poseAt < mPoseLane->size() && (*mPoseLane)[poseAt].id < record.id) {
            ++poseAt;
          }
          if (mPoseLane != nullptr && poseAt < mPoseLane->size() && (*mPoseLane)[poseAt].id == record.id) {
            bones = &(*mPoseLane)[poseAt];
          }
          while (poseMovingCursor != mPoseMoving.cend() && *poseMovingCursor < record.id) {
            ++poseMovingCursor;
          }
          poseMoving = poseMovingCursor != mPoseMoving.cend() && *poseMovingCursor == record.id;
          while (unsettledCursor != mUnsettled.cend() && *unsettledCursor < record.id) {
            ++unsettledCursor;
          }
          moved = unsettledCursor != mUnsettled.cend() && *unsettledCursor == record.id;
        }
        if (!created && !unitChanged && !fromPacket && bones == nullptr && !poseMoving && !moved) {
          continue;
        }
        const auto heldIt = mHeld.find(record.id);
        if (heldIt == mHeld.end()) {
          continue;
        }
        while (erasedCursor != erasedIds.cend() && *erasedCursor < record.id) {
          ++erasedCursor;
        }
        const bool erased = erasedCursor != erasedIds.cend() && *erasedCursor == record.id;
        if (!heldIt->second.live && !erased) {
          continue;
        }
        SHeldEntity& held = heldIt->second;
        const bool wasNew = !held.unit;
        if (wasNew) {
          held.unit = std::make_unique<moho::SSTIUnitVariableData>();
        }
        moho::SSTIUnitVariableData& data = *held.unit;
        bool newOrders = false;
        if (wasNew || created || unitChanged || fromPacket) {
          UnpackUnitFields(record.unit, data);
          // When `unitChanged` is set without `wasNew`/`created`/`fromPacket`, both sorted cursors align at `record.id`
          // and `held.unit` matches the baseline `mShown`, so only changed detail sections need unpacking.
          const std::uint32_t detailFields = (wasNew || created || fromPacket) ? wire::kUnitFields : changeIt->fields;
          newOrders = (detailFields & wire::kFieldUnitQueues) != 0u;
          constexpr std::uint32_t kDetailMask = wire::kFieldUnitDetail | wire::kFieldUnitEconomy |
            wire::kFieldUnitQueues | wire::kFieldUnitWeapons | wire::kFieldUnitAttributes;
          if ((detailFields & kDetailMask) != 0u) {
            UnpackUnitDetail(*record.unit.detail, data, detailFields);
          }
        }
        const std::int32_t reconFlags = record.unit.detail->reconFlags;
        if (fromPacket) {
          const moho::SSTIUnitVariableData& sim = packetIt->second->mVariableData;
          data.mPriorSharedPose = sim.mPriorSharedPose;
          data.mSharedPose = sim.mSharedPose;
          ++mStats.unitPosesBorrowed;
          mStats.unitDataMismatches += SameUnitData(data, sim) && reconFlags == packetIt->second->mReconFlags ? 0u : 1u;
        } else if (mNoSim) {
          UpdatePoses(record, held, bones, frame.beat, data);
        }
        if (mNoSim && held.poseMoving) {
          nextPoseMoving.push_back(record.id);
        }
        moho::SUnitVariableUpdateEntry& entry = unitUpdates.emplace_back(static_cast<moho::EntId>(record.id), data);
        entry.mReconFlags = reconFlags;
        if (mNoSim && newOrders) {
          // The server says so only on the beat a queue changed, which a player who comes back didn't get: without it
          // the unit's order lines and the factory's queue stay empty until the next order.
          entry.mVariableData.mDidRefresh = true;
        }
        ++mStats.unitUpdates;
      }
    }
    if (mNoSim) {
      mPoseMoving = std::move(nextPoseMoving);
    }
    for (const auto& [id, entry] : packetUnitUpdates) {
      mStats.packetUpdatesDropped += updatable(id) ? 0u : 1u;
    }
    packet.mUnitUpdates.swap(unitUpdates);

    // Unit stats: the client's tree of each unit created now or whose stats changed.
    {
      SCFA_PROFILE_ZONE_NAMED("SwapInFrame::UnitStats");
      auto changeIt = delta.changed.begin();
      auto createdCursor = createdIds.cbegin();
      for (const wire::SEntityRecord& record : frame.entities) {
        while (changeIt != delta.changed.end() && changeIt->record->id < record.id) {
          ++changeIt;
        }
        if (!record.isUnit) {
          continue;
        }
        const bool statsChanged = changeIt != delta.changed.end() && changeIt->record->id == record.id &&
          (changeIt->fields & wire::kFieldUnitStats) != 0u;
        while (createdCursor != createdIds.cend() && *createdCursor < record.id) {
          ++createdCursor;
        }
        const bool created = createdCursor != createdIds.cend() && *createdCursor == record.id;
        if (!statsChanged && !created) {
          continue;
        }
        const auto heldIt = mHeld.find(record.id);
        if (heldIt != mHeld.end() && heldIt->second.stats) {
          ApplyUnitStats(*record.unit.stats, *heldIt->second.stats);
        }
      }
    }

    ApplyDeposits(packet);

    packet.mNewEntities.swap(newEntities);
    packet.mNewUnits.swap(newUnits);
    packet.mEntityUpdates.swap(entityUpdates);
    packet.mEraseIds.swap(eraseIds);
    packet.mDeleteIds.swap(deleteIds);

    std::swap(mShown, frame);
    const Clock::time_point rebuilt = Clock::now();
    mStats.decodeSeconds += std::chrono::duration<double>(decoded - start).count();
    mStats.deltaSeconds += std::chrono::duration<double>(compared - decoded).count();
    mStats.rebuildSeconds += std::chrono::duration<double>(rebuilt - compared).count();
    mHasShown = true;
    return true;
  }

  const wire::SEntityRecord* CSyncRebuilder::ShownRecord(
    const std::uint32_t id
  ) const noexcept
  {
    if (!mHasShown) {
      return nullptr;
    }
    const auto found = std::lower_bound(
      mShown.entities.begin(),
      mShown.entities.end(),
      id,
      [](const wire::SEntityRecord& record, const std::uint32_t at) {
      return record.id < at;
    }
    );
    return found != mShown.entities.end() && found->id == id ? &*found : nullptr;
  }

  bool CSyncRebuilder::FindHeld(
    const std::uint32_t id,
    const bool orRemoved,
    SHeldView& out
  ) const
  {
    out = SHeldView{};
    if (const auto it = mHeld.find(id); it != mHeld.end() && it->second.live) {
      const wire::SEntityRecord* const record = ShownRecord(id);
      if (record == nullptr) {
        return false;
      }
      out.data = &it->second.data;
      out.blueprint = record->blueprint < mBlueprints.size() ? mBlueprints[record->blueprint] : nullptr;
      out.pose = it->second.pose;
      out.isUnit = record->isUnit;
      if (record->isUnit) {
        const std::array<float, 12>& scalars = record->unit.detail->attributes.scalars;
        out.speedMult = scalars[1];
        out.accelerationMult = scalars[2];
        out.turnMult = scalars[3];
        out.idle = record->unit.detail->commands.empty();
        out.waits = HeldInPlace(record->unit.unitStates, record->unit.detail->stunTicks);
      }
      out.poseTracks = static_cast<std::uint32_t>(it->second.poseTracks.size());
      out.poseClockStill = !it->second.poseTracks.empty() &&
        std::all_of(it->second.poseTracks.begin(), it->second.poseTracks.end(), [](const SHeldEntity::STrack& t) {
        return t.sent.step == 0.0f && t.sent.ramp == 0.0f;
      });
      out.poseCoveredBones = static_cast<std::uint32_t>(
        std::count(it->second.poseCovered.begin(), it->second.poseCovered.end(), std::uint8_t{1})
      );
      return true;
    }
    if (orRemoved) {
      // A prop in its destroy pass stays in the frame as an orphan (the server keeps a reclaimed tree's or wreck's
      // record, `CViewPackets::ViewsKeeping`) instead of leaving it, so it never reaches `mRemoved`; an effect placed
      // at it in that beat (`reclaim_02_emit.bp` at the reclaimed prop) reads its last state, as at a removed one.
      if (const auto it = mHeld.find(id); it != mHeld.end() && !it->second.live && it->second.seen) {
        if (const wire::SEntityRecord* const record = ShownRecord(id); record != nullptr && IsOrphaned(*record)) {
          out.data = &it->second.data;
          out.blueprint = record->blueprint < mBlueprints.size() ? mBlueprints[record->blueprint] : nullptr;
          out.isUnit = record->isUnit;
          out.removed = true;
          return true;
        }
      }
    }
    if (orRemoved) {
      if (const auto it = mRemoved.find(id); it != mRemoved.end()) {
        out.data = &it->second.data;
        out.blueprint = it->second.blueprint;
        out.isUnit = it->second.isUnit;
        out.removed = true;
        return true;
      }
    }
    return false;
  }

  void CSyncRebuilder::ForEachLive(
    const std::function<void(std::uint32_t, const moho::SSTIEntityVariableData&)>& visit
  ) const
  {
    // Whatever is held is in the frame shown: an entity that leaves it is dropped with it.
    for (const auto& [id, held] : mHeld) {
      if (held.live) {
        visit(id, held.data);
      }
    }
  }

  void CSyncRebuilder::HeldPoseUpdates(
    fa::vector<moho::SEntityVariableUpdateEntry>& moved,
    fa::vector<moho::SUnitVariableUpdateEntry>& out
  ) const
  {
    std::unordered_map<std::uint32_t, moho::SEntityVariableUpdateEntry> movedById;
    movedById.reserve(moved.size());
    for (const moho::SEntityVariableUpdateEntry& entry : moved) {
      movedById.emplace(static_cast<std::uint32_t>(entry.mEntityId), entry);
    }
    for (const auto& [id, held] : mHeld) {
      if (!held.live || !held.poseMoving || !held.unit || !held.pose) {
        continue;
      }
      const wire::SEntityRecord* const record = ShownRecord(id);
      if (record == nullptr || !record->isUnit) {
        continue;
      }
      // As the next beat without bones gives it (`UpdatePoses`): the current pose's bones at both ends, so no bone
      // moves. Plan WP8.4: a unit the made-up beat carries on gets them where its transforms are (the body is drawn
      // through the poses' world transforms), on copies: the next real beat steps from the held pose as before.
      moho::SUnitVariableUpdateEntry& entry = out.emplace_back();
      entry.mEntityId = static_cast<moho::EntId>(id);
      entry.mVariableData = *held.unit;
      entry.mVariableData.mPriorSharedPose = held.pose;
      entry.mVariableData.mSharedPose = held.pose;
      if (const auto it = movedById.find(id); it != movedById.end()) {
        std::shared_ptr<moho::CAniPose> prior(new moho::CAniPose(*held.pose));
        prior->SetWorldTransform(it->second.mVariableData.mLastTransform);
        std::shared_ptr<moho::CAniPose> pose(new moho::CAniPose(*held.pose));
        pose->SetWorldTransform(it->second.mVariableData.mCurTransform);
        entry.mVariableData.mPriorSharedPose = std::move(prior);
        entry.mVariableData.mSharedPose = std::move(pose);
      } else {
        // Its poses reach the mesh only with an entity update (see ApplyFrame): one where it stands.
        moho::SEntityVariableUpdateEntry& standing = moved.emplace_back();
        standing.mEntityId = static_cast<moho::EntId>(id);
        standing.mVariableData = held.data;
        standing.mVariableData.mLastTransform = held.data.mCurTransform;
      }
      entry.mReconFlags = record->unit.detail->reconFlags;
    }
  }
} // namespace scfa::remote::client

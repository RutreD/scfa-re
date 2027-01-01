// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/entity/UserEntity.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <typeinfo>

#include "moho/animation/CAniPose.h"
#include "moho/animation/CAniSkel.h"
#include "moho/audio/CSndParams.h"
#include "moho/console/CVarAccess.h"
#include "moho/entity/EntityCategoryLookupResolver.h"
#include "moho/entity/EntityId.h"
#include "moho/entity/REntityBlueprint.h"
#include "scfa/core/reflection/Reflection.h"
#include "moho/math/MathReflection.h"
#include "moho/math/QuaternionMath.h"
#include "moho/mesh/Mesh.h"
#include "moho/render/ShieldRipples.h"
#include "moho/render/WreckGround.h"
#include "moho/render/lights/WreckGlowPatch.h"
#include "moho/render/textures/CD3DBatchTexture.h"
#include "moho/resource/RScmResource.h"
#include "moho/sim/CWldSession.h"
#include "moho/sim/RRuleGameRules.h"
#include "moho/sim/EAllianceTypeInfo.h"
#include "moho/sim/UserArmy.h"
#include "moho/unit/core/UserUnit.h"

namespace
{
  /**
   * Spatial-db routing classes chosen from packed entity-id family.
   */
  constexpr std::uint32_t kSpatialDbClassLandLike = 0x100u;
  constexpr std::uint32_t kSpatialDbClassProjectile = 0x400u;
  constexpr std::uint32_t kSpatialDbClassProp = 0x200u;
  constexpr std::uint32_t kSpatialDbClassOther = 0x800u;
  constexpr std::uint32_t kIntelRangeMagnitudeMask = 0x7FFFFFFFu;
  constexpr std::uint32_t kIntelEnabledBit = 0x80000000u;

  [[nodiscard]] std::int32_t BuildSpatialDbRoutingMaskFromEntityId(
    const std::uint32_t entityId,
    const std::uint8_t sourceIndex
  ) noexcept
  {
    // Family routes object class; low byte preserves source index.
    switch (moho::ClassifyEntityIdFamily(entityId)) {
    case moho::EEntityIdFamily::Unit:
    case moho::EEntityIdFamily::ShieldLike:
      return static_cast<std::int32_t>(sourceIndex | kSpatialDbClassLandLike);
    case moho::EEntityIdFamily::Projectile:
      return static_cast<std::int32_t>(sourceIndex | kSpatialDbClassProjectile);
    case moho::EEntityIdFamily::Prop:
      return static_cast<std::int32_t>(sourceIndex | kSpatialDbClassProp);
    default:
      return static_cast<std::int32_t>(sourceIndex | kSpatialDbClassOther);
    }
  }

  [[nodiscard]] bool ContainsCell(
    const scfa::Rect2i& rect,
    const std::int32_t x,
    const std::int32_t z
  )
  {
    return x >= rect.x0 && x < rect.x1 && z >= rect.z0 && z < rect.z1;
  }

  /*
   * A second call site reaches this same `shared_ptr<CAniPose>::operator=`/
   * `reset` instantiation directly (not through this helper):
   * `cfunc_TryCopyPoseL` (Sim.cpp) calls `pendingCopy.mPose.reset(clonedPose)`
   * when rebinding a cloned pose onto the Sim's pending pose-copy entry before
   * re-anchoring its transform.
   *
   * Rebinds one `boost::shared_ptr<CAniPose>` to the supplied pose pointer.
   *
   * Callers call `pose.reset(raw)`.
   */

  void CopyPoseState(
    moho::CAniPose& dst,
    const moho::CAniPose& src
  )
  {
    dst.mScale = src.mScale;
    dst.mLocalTransform = src.mLocalTransform;
    dst.mMaxOffset = src.mMaxOffset;
    dst.ForgetKnownState();

    const moho::CAniPoseBone* const srcBegin = src.mBones.begin();
    const moho::CAniPoseBone* const srcEnd = src.mBones.end();
    moho::CAniPoseBone* const dstBegin = dst.mBones.begin();
    moho::CAniPoseBone* const dstEnd = dst.mBones.end();
    if (!srcBegin || !srcEnd || !dstBegin || !dstEnd) {
      return;
    }

    const std::ptrdiff_t srcCount = srcEnd - srcBegin;
    const std::ptrdiff_t dstCount = dstEnd - dstBegin;
    if (srcCount <= 0 || dstCount <= 0) {
      return;
    }

    const std::ptrdiff_t copyCount = std::min(srcCount, dstCount);
    for (std::ptrdiff_t i = 0; i < copyCount; ++i) {
      moho::CAniPoseBone& dstBone = dstBegin[i];
      const moho::CAniPoseBone& srcBone = srcBegin[i];
      dstBone.mVisible = srcBone.mVisible;
      dstBone.mSkipNextInterp = srcBone.mSkipNextInterp;
      dstBone.mLocalTransform = srcBone.mLocalTransform;
      dstBone.mCompositeIsLocal = srcBone.mCompositeIsLocal;
      dstBone.mCompositeDirty = 1u;
    }
  }

  [[nodiscard]] std::uint32_t GetVisionRange(
    const moho::SSTIEntityVariableData& variableData
  ) noexcept
  {
    return variableData.mIntelAttributes.vision & kIntelRangeMagnitudeMask;
  }

  [[nodiscard]] bool IsVisionEnabled(
    const moho::SSTIEntityVariableData& variableData
  ) noexcept
  {
    return (variableData.mIntelAttributes.vision & kIntelEnabledBit) != 0u;
  }

  [[nodiscard]] float ClampUnitInterval(
    const float value
  ) noexcept
  {
    return std::clamp(value, 0.0f, 1.0f);
  }

  [[nodiscard]] moho::EAlliance ResolveSelectionAlliance(
    const moho::UserArmy* const viewingArmy,
    const moho::UserArmy* const targetArmy
  ) noexcept
  {
    if (!viewingArmy || !targetArmy) {
      return moho::ALLIANCE_Neutral;
    }

    if (viewingArmy->mArmyIndex == targetArmy->mArmyIndex) {
      return moho::ALLIANCE_Ally;
    }

    const std::uint32_t targetArmyIndex = targetArmy->mArmyIndex;
    if (viewingArmy->mVarDat.mNeutrals.Contains(targetArmyIndex)) {
      return moho::ALLIANCE_Neutral;
    }

    if (viewingArmy->mVarDat.mAllies.Contains(targetArmyIndex)) {
      return moho::ALLIANCE_Ally;
    }

    if (viewingArmy->mVarDat.mEnemies.Contains(targetArmyIndex)) {
      return moho::ALLIANCE_Enemy;
    }

    return moho::ALLIANCE_Neutral;
  }

  constexpr std::uint32_t kSelectionBracketEnemyVisibleMask = 0x10u;
  constexpr const char* kSelectionBracketNeutralTexture =
    "/textures/ui/common/game/selection/selection_brackets_neutral.dds";
  constexpr const char* kSelectionBracketEnemyTexture =
    "/textures/ui/common/game/selection/selection_brackets_enemy.dds";
  constexpr const char* kSelectionBracketAlliedTexture =
    "/textures/ui/common/game/selection/selection_brackets_player_highlighted.dds";
} // namespace

namespace moho
{
  UserEntity::UserEntity(
    CWldSession& session,
    const SCreateEntityParams& createParams
  )
    : WeakObject()
    , mSession(&session)
    , mSpatialDbEntry{}
    , mVisionHandle(nullptr)
    , mPosePrimary()
    , mPoseSecondary()
    , mMeshInstance(nullptr)
    // The -1 seeds `HSndEntityLoop::mLoopIndex`: no ambient loop playing yet,
    // which is the condition CUserSoundManager tests before starting one.
    , mAmbientLoop(nullptr)
    , mRumbleLoopHandle(nullptr)
    , mLastFocusDamageGameTick(-1000)
    , mParams(createParams)
    , mVariableData()
    , mArmy(nullptr)
    , mTransform()
    , mLastInterpAmt(-1.0f)
    , mHasInitialUpdate(0)
    , mMarkedForDeletion(0)
  {
    mTransform.orient_.w = 1.0f;
    mTransform.orient_.x = 0.0f;
    mTransform.orient_.y = 0.0f;
    mTransform.orient_.z = 0.0f;
    mTransform.pos_.x = 0.0f;
    mTransform.pos_.y = 0.0f;
    mTransform.pos_.z = 0.0f;

    const std::uint8_t sourceIndex = moho::ExtractEntityIdSourceIndex(mParams.mEntityId);
    if (sourceIndex != moho::kEntityIdSourceIndexInvalid) {
      UserArmy* const* const userArmyList = mSession->userArmies.data();
      if (userArmyList) {
        mArmy = userArmyList[sourceIndex];
      }
    }

    const std::int32_t spatialDbMask = BuildSpatialDbRoutingMaskFromEntityId(mParams.mEntityId, sourceIndex);
    mSpatialDbEntry.Register(mSession->GetEntitySpatialDbStorage(), this, spatialDbMask);

    mRumbleLoopHandle = SND_GetSharedAmbientHandle(nullptr);
  }

  UserEntity::~UserEntity()
  {
    DestroyMeshInstance();
    // Member teardown invokes SSTIEntityVariableData::~SSTIEntityVariableData
    // during standard C++ member destruction.

    // The members then run in reverse: `mVariableData`, `mAmbientLoop`'s
    // `WeakObject` drain, the two poses, `mSpatialDbEntry`, and last the
    // `WeakObject`.

    if (mVisionHandle) {
      delete mVisionHandle;
      mVisionHandle = nullptr;
    }

    // No source line writes that call -- it is ordinary member destruction --
    // so the former `DestroySpatialDbMeshInstanceStorage` wrapper is gone.
  }

  void UserEntity::Tick(
    const std::int32_t /*seqNo*/
  )
  {}

  const UserUnit* UserEntity::IsUserUnit() const
  {
    return nullptr;
  }

  UserUnit* UserEntity::IsUserUnit()
  {
    return nullptr;
  }

  float UserEntity::GetUniformScale() const
  {
    return 1.0f;
  }

  const UserCommandQueue* UserEntity::GetCommandQueue() const
  {
    return nullptr;
  }

  UserCommandQueue* UserEntity::GetCommandQueue()
  {
    return nullptr;
  }

  const UserCommandQueue* UserEntity::GetFactoryCommandQueue() const
  {
    return nullptr;
  }

  UserCommandQueue* UserEntity::GetFactoryCommandQueue()
  {
    return nullptr;
  }

  /**
   * Applies one replicated variable-data snapshot, refreshes mesh/pose and
   * spatial-db state, then updates fog-of-war vision handle tracking.
   */
#if SCFA_ARCH_64BIT // sim_SyncEntityDelta
  void UserEntity::UpdateEntityHotData(
    const SSTIEntityHotData& payload
  )
  {
    SSTIEntityVariableData whole = mVariableData;
    payload.ApplyTo(whole);
    UpdateEntityData(whole);
  }
#endif

  namespace
  {
    /**
     * Added in our engine implementation (ren_WaterMirror): what floats on the water shows in it
     * (MeshInstance::isReflected).
     */
    [[nodiscard]] std::uint8_t MirroredInWater(
      const SSTIEntityVariableData& data
    )
    {
      return data.mLayerMask == LAYER_Water ? 2U : 0U;
    }
  } // namespace

  void UserEntity::UpdateEntityData(
    const SSTIEntityVariableData& variableData
  )
  {
    SEntityDataUpdate update = BeginEntityDataUpdate(variableData);
    ApplyEntityDataUpdate(variableData, update);
    FinishEntityDataUpdate(variableData, update);
  }

  UserEntity::SEntityDataUpdate UserEntity::BeginEntityDataUpdate(
    const SSTIEntityVariableData& variableData
  )
  {
    SEntityDataUpdate update{};
    update.mRequiresMeshRebuild = (mMeshInstance == nullptr && variableData.mMeshBlueprint != nullptr) ||
      (variableData.mMeshBlueprint != mVariableData.mMeshBlueprint) ||
      (variableData.mScmResource.get() != mVariableData.mScmResource.get());

    update.mScaleChanged =
      mMeshInstance != nullptr && mMeshInstance->isStaticPose == 0u && mMeshInstance->scale != variableData.mScale;

    // Exact tests throughout -- `CompareArrays` on each position and
    // orientation, then `ucomiss` on the impact value, so a NaN or any bit
    // change counts as changed.
    const bool transformChanged = variableData.mCurTransform.pos_ != mVariableData.mCurTransform.pos_ ||
      variableData.mCurTransform.orient_ != mVariableData.mCurTransform.orient_ ||
      variableData.mLastTransform.pos_ != mVariableData.mLastTransform.pos_ ||
      variableData.mLastTransform.orient_ != mVariableData.mLastTransform.orient_ ||
      variableData.mCurImpactValue != mVariableData.mCurImpactValue;

    // The scale flag is not in this gate; it only guards the `mesh->scale` copy.
    //
    // This matters for structures. A building never moves, so `transformChanged`
    // is false for every sync after its first, and the mesh instance is created
    // on a *later* beat than the entity (the SCM resource arrives after the
    // create record). With `scaleChanged` here, that creation beat did not
    // refresh the spatial entry, so the entry kept the degenerate
    // position-only box installed while `mMeshInstance` was still null -- and
    // nothing ever moved the building to refresh it. `CollectInVolume` then
    // never returned it, which is why a finished mass extractor could not be
    // clicked and drew no strategic icon while mobile units picked fine.
    update.mStanceOrSpatialUpdateNeeded = transformChanged || update.mRequiresMeshRebuild;

    if (IsUserUnit() != nullptr && mVariableData.mHealth > variableData.mHealth) {
      if (mArmy != nullptr && mSession != nullptr && mArmy == mSession->GetFocusUserArmy()) {
        mLastFocusDamageGameTick = mSession->mGameTick;
        NotifyFocusArmyUnitDamaged();
      }
    }

    const EUserEntityVisibilityMode previousVisibility = mVariableData.mVisibilityMode;
    const EUserEntityVisibilityMode nextVisibility = variableData.mVisibilityMode;
    if (mSession != nullptr && previousVisibility != nextVisibility) {
      if (nextVisibility == EUserEntityVisibilityMode::ReconGrid) {
        mSession->AddToVizUpdate(this);
      } else if (previousVisibility == EUserEntityVisibilityMode::ReconGrid) {
        mSession->RemoveFromVizUpdate(this);
      }
    }
    return update;
  }

  void UserEntity::ApplyEntityDataUpdate(
    const SSTIEntityVariableData& variableData,
    SEntityDataUpdate& update
  )
  {
    mVariableData = variableData;

    if (mVariableData.mAmbientSound != mAmbientLoop.mParams) {
      mAmbientLoop.mParams = mVariableData.mAmbientSound;
    }
    if (mRumbleLoopHandle == nullptr || mVariableData.mRumbleSound != mRumbleLoopHandle->mParams) {
      mRumbleLoopHandle = SND_GetSharedAmbientHandle(mVariableData.mRumbleSound);
    }

    bool restoredPrimaryPose = false;
    if (update.mRequiresMeshRebuild) {
      if (mMeshInstance != nullptr && variableData.mMeshBlueprint != nullptr) {
        const std::shared_ptr<CAniPose> oldPrimaryPose = mPosePrimary;
        const std::shared_ptr<CAniPose> oldSecondaryPose = mPoseSecondary;
        DestroyMeshInstance();

        if (variableData.mScmResource.get() != nullptr) {
          CreateMeshInstance(IsUserUnit() != nullptr);
          restoredPrimaryPose = RestorePoseAfterMeshRebuild(mPosePrimary, oldPrimaryPose);
          (void)RestorePoseAfterMeshRebuild(mPoseSecondary, oldSecondaryPose);
        }
      } else {
        DestroyMeshInstance();
        if (variableData.mMeshBlueprint != nullptr && variableData.mScmResource.get() != nullptr) {
          CreateMeshInstance(IsUserUnit() != nullptr);
        }
      }
    }

    if (mMeshInstance != nullptr) {
      if (update.mScaleChanged) {
        mMeshInstance->SetScale(mVariableData.mScale);
      }

      mMeshInstance->scroll1 = variableData.mScrollBeatStart;
      mMeshInstance->scroll2 = variableData.mScrollBeatEnd;

      // `SetStance` minus its bounds republish, which `FinishEntityDataUpdate`
      // runs first.
      if (mMeshInstance->isStaticPose != 0u) {
        update.mMeshBoundsDirty = mMeshInstance->ApplyStance(
          variableData.mCurTransform,
          variableData.mLastTransform,
          restoredPrimaryPose || update.mStanceOrSpatialUpdateNeeded,
          mPosePrimary,
          mPoseSecondary
        );
      } else if (update.mStanceOrSpatialUpdateNeeded) {
        update.mMeshBoundsDirty = mMeshInstance->ApplyStance(variableData.mCurTransform, variableData.mLastTransform);
      }
    }
  }

  void UserEntity::FinishEntityDataUpdate(
    const SSTIEntityVariableData& variableData,
    const SEntityDataUpdate& update
  )
  {
    if (update.mMeshBoundsDirty && mMeshInstance != nullptr) {
      mMeshInstance->RepublishStanceBounds();
    }

    UpdateVisibility();

    if (update.mStanceOrSpatialUpdateNeeded) {
      mLastInterpAmt = -1.0f;
      // The entity spatial entry takes the mesh's swept stance box (start/end
      // stance OBBs over the scaled resource bounds), so it is finite from the
      // very first sync. Without a mesh the entry collapses to the current
      // position.
      // Added in our engine implementation (issue #783): also the box the screen shows until the next render, which the
      // hover and drag picks test after the sync; at high sim speed it lags the new stance by more than the unit.
      moho::math::AxisAlignedBox3f spatialBounds{};
      if (mMeshInstance != nullptr) {
        spatialBounds = mMeshInstance->GetSweptAndDrawnBox();
      } else {
        spatialBounds.Min = variableData.mCurTransform.pos_;
        spatialBounds.Max = variableData.mCurTransform.pos_;
      }
      mSpatialDbEntry.UpdateBounds(spatialBounds);
    }

    if (mMeshInstance != nullptr) {
      mMeshInstance->isReflected = MirroredInWater(mVariableData);
      mMeshInstance->fractionCompleteParameter = mVariableData.mFractionComplete;
      const float maxHealth = mVariableData.mMaxHealth;
      mMeshInstance->fractionHealthParameter = (maxHealth > 0.0f) ? (mVariableData.mHealth / maxHealth) : 1.0f;
      FarTrees::Changed(*mMeshInstance); // also for the scroll values that ApplyEntityDataUpdate wrote
    }

    if (!console::RenderFogOfWarEnabled() || mSession == nullptr) {
      return;
    }

    const std::uint32_t visionRange = GetVisionRange(mVariableData);
    if (visionRange != 0u && mVisionHandle == nullptr) {
      const moho::math::Vector2f zero(0.0f, 0.0f);
      mVisionHandle = mSession->mVisionDb.NewHandle(zero, zero);
    }

    if (mVisionHandle == nullptr || IsUserUnit() != nullptr) {
      return;
    }

    bool alliedVisibility = false;
    if (const UserArmy* const focusArmy = mSession->GetFocusUserArmy(); focusArmy != nullptr && mArmy != nullptr) {
      alliedVisibility = IsVisionEnabled(mVariableData) && focusArmy->IsAlly(mArmy->mArmyIndex);
    }

    const moho::math::Vector2f currentPosition(mVariableData.mCurTransform.pos_.x, mVariableData.mCurTransform.pos_.z);
    const moho::math::Vector2f previousPosition(
      mVariableData.mLastTransform.pos_.x, mVariableData.mLastTransform.pos_.z
    );
    mVisionHandle->Update(currentPosition, previousPosition, static_cast<float>(visionRange), alliedVisibility);
  }

  void UserEntity::PrepareEntityDataFinish(
    const SEntityDataUpdate& update
  ) const
  {
    if (mMeshInstance != nullptr && (update.mMeshBoundsDirty || update.mStanceOrSpatialUpdateNeeded)) {
      static_cast<void>(mMeshInstance->GetSweptAlignedBox()); // kept in the instance until its next stance
    }
  }

  bool UserEntity::EntityDataUpdateRunsLua(
    const SSTIEntityVariableData& variableData
  ) const
  {
    return IsUserUnit() != nullptr && mVariableData.mHealth > variableData.mHealth && mArmy != nullptr &&
      mSession != nullptr && mArmy == mSession->GetFocusUserArmy();
  }

  bool UserEntity::EntityDataUpdateIsLocal(
    const SSTIEntityVariableData& variableData
  ) const
  {
    const bool requiresMeshRebuild = (mMeshInstance == nullptr && variableData.mMeshBlueprint != nullptr) ||
      (variableData.mMeshBlueprint != mVariableData.mMeshBlueprint) ||
      (variableData.mScmResource.get() != mVariableData.mScmResource.get());
    if (requiresMeshRebuild || EntityDataUpdateRunsLua(variableData)) {
      return false;
    }
    if (mSession != nullptr && variableData.mVisibilityMode != mVariableData.mVisibilityMode) {
      return false;
    }
    if (mRumbleLoopHandle == nullptr || variableData.mRumbleSound != mRumbleLoopHandle->mParams) {
      return false;
    }
    // Dropping the last reference to a texture releases a device resource: keep that on this thread.
    return variableData.mUnderlayTexture.get() == mVariableData.mUnderlayTexture.get();
  }

  /**
   * Updates the cached transform when interpolation input changes by blending
   * current/last replicated transforms, then returns cached transform by value.
   */
  VTransform UserEntity::GetInterpolatedTransform(
    const float interpolationAlpha
  ) const
  {
    if (interpolationAlpha != mLastInterpAmt) {
      const float clampedAlpha = ClampUnitInterval(mVariableData.mCurImpactValue * interpolationAlpha);
      UserEntity* const mutableThis = const_cast<UserEntity*>(this);

      const VTransform& previous = mVariableData.mLastTransform;
      const VTransform& current = mVariableData.mCurTransform;
      mutableThis->mTransform.pos_.x = previous.pos_.x + (current.pos_.x - previous.pos_.x) * clampedAlpha;
      mutableThis->mTransform.pos_.y = previous.pos_.y + (current.pos_.y - previous.pos_.y) * clampedAlpha;
      mutableThis->mTransform.pos_.z = previous.pos_.z + (current.pos_.z - previous.pos_.z) * clampedAlpha;
      // QuatLERP(current, previous, &blend, alpha).
      moho::math::Quaternionf blendedOrientation{};
      (void)QuatLERP(&current.orient_, &previous.orient_, &blendedOrientation, clampedAlpha);
      mutableThis->mTransform.orient_ = blendedOrientation;
      mutableThis->mLastInterpAmt = clampedAlpha;
    }

    return mTransform;
  }

  /**
   * Returns interpolated world-position lanes extracted from
   * `GetInterpolatedTransform(interpolationAlpha)`.
   */
  moho::math::Vector3f UserEntity::GetInterpolatedPosition(
    const float interpolationAlpha
  ) const
  {
    const VTransform interpolated = GetInterpolatedTransform(interpolationAlpha);
    return interpolated.pos_;
  }

  bool UserEntity::RequiresUIRefresh() const
  {
    return mVariableData.mRequestRefreshUI != 0;
  }

  bool UserEntity::IsSelectable() const
  {
    const fa::string selectableCategory("SELECTABLE", 10u);
    return IsInCategory(selectableCategory);
  }

  bool UserEntity::IsBeingBuilt() const
  {
    return mVariableData.mIsBeingBuilt != 0;
  }

  void UserEntity::NotifyFocusArmyUnitDamaged() {}

  /**
   * Builds mesh instance from current mesh blueprint/scale and, for unit-pose
   * paths, creates primary/secondary CAniPose instances from the mesh skeleton.
   */
  void UserEntity::CreateMeshInstance(
    const bool forUnitPose
  )
  {
    // Added in our engine implementation (ren_WreckGlow): a wreck counts its age from the tick it was made on, so one
    // first seen later doesn't look new.
    const bool sinceMade = lights::ren_WreckGlow != 0 && IsUserUnit() == nullptr && WreckGround::IsWreck(*this);
    mMeshInstance = MeshRenderer::GetInstance()->CreateMeshInstance(
      sinceMade ? static_cast<std::int32_t>(mParams.mTickCreated) : mSession->mGameTick,
      -1,
      static_cast<const RMeshBlueprint*>(mVariableData.mMeshBlueprint),
      mVariableData.mScale,
      forUnitPose,
      std::shared_ptr<MeshMaterial>{}
    );

    if (mMeshInstance) {
      mMeshInstance->isReflected = MirroredInWater(mVariableData);
      if (IsUserUnit() == nullptr) {
        FarTrees::Get().Add(*mMeshInstance);                                            // ren_FarTrees
        WreckGround::Get().Add(*this, static_cast<std::int32_t>(mParams.mTickCreated)); // ren_WreckGround
        ShieldRipples::Get().Add(*this);                                                // ren_ShieldRipples
      }
    }

    if (!forUnitPose) {
      return;
    }

    const std::shared_ptr<Mesh> mesh = mMeshInstance->GetMesh();
    const std::shared_ptr<RScmResource> resource = mesh->GetResource(0);
    const std::shared_ptr<const CAniSkel> skeleton = resource->GetSkeleton();

    auto* const primaryPose = new CAniPose(skeleton, mVariableData.mCurImpactValue);
    mPosePrimary.reset(primaryPose);

    auto* const secondaryPose = new CAniPose(skeleton, mVariableData.mCurImpactValue);
    mPoseSecondary.reset(secondaryPose);
  }

  void UserEntity::DestroyMeshInstance()
  {
    if (mMeshInstance != nullptr) {
      WreckGround::Get().Remove(*this);
      ShieldRipples::Get().Remove(*this);
    }
    delete mMeshInstance;

    mMeshInstance = nullptr;
    mPosePrimary.reset();
    mPoseSecondary.reset();
  }

  bool UserEntity::RestorePoseAfterMeshRebuild(
    const std::shared_ptr<CAniPose>& destination,
    const std::shared_ptr<CAniPose>& source
  )
  {
    if (!destination || !source) {
      return false;
    }

    const std::shared_ptr<const CAniSkel> dstSkeleton = destination->GetSkeleton();
    const std::shared_ptr<const CAniSkel> srcSkeleton = source->GetSkeleton();
    if (!dstSkeleton || !srcSkeleton || dstSkeleton.get() != srcSkeleton.get()) {
      return false;
    }

    // A unit's new mesh can take the poses the sync shares with the sim's animation actor
    // (UserUnit::CreateMeshInstance). The sim reads them on its own thread and copies its next frame from the
    // current one, so a write here would let client timing change the simulation. Such a pose already holds the
    // sim's current frame; only a pose this entity owns alone is restored.
    if (destination.use_count() == 1) {
      CopyPoseState(*destination, *source);
    }
    return true;
  }

  /**
   * Returns the current mesh-instance pointer lane.
   */
  MeshInstance* UserEntity::GetMeshInstance() const
  {
    return mMeshInstance;
  }

  /**
   * Rebinds primary/secondary pose handles from one shared pose, upgrades dynamic meshes to static-pose mode when
   * required, then updates mesh stance and spatial-db swept bounds.
   */
  void UserEntity::SetPose(
    const std::shared_ptr<CAniPose>& pose
  )
  {
    if (mMeshInstance == nullptr) {
      return;
    }

    bool forceRefresh = false;
    if (mMeshInstance->isStaticPose == 0u) {
      DestroyMeshInstance();
      CreateMeshInstance(true);
      forceRefresh = true;
    }

    mPosePrimary = pose;
    mPoseSecondary = pose;

    mMeshInstance->SetStance(
      mVariableData.mCurTransform, mVariableData.mLastTransform, forceRefresh, mPosePrimary, mPoseSecondary
    );

    const moho::math::AxisAlignedBox3f sweptBounds = mMeshInstance->GetSweptAndDrawnBox(); // issue #783, as above
    mSpatialDbEntry.UpdateBounds(sweptBounds);
  }

  /**
   * Resolves one attachment-parent entity id against the owning session
   * entity-map tree and returns the live parent entity pointer when present.
   */
  UserEntity* UserEntity::GetAttachmentParent()
  {
    if (mSession == nullptr) {
      return nullptr;
    }

    // Skipping it saves a tree walk per unit per frame in the strategic-icon pass.
    if (mVariableData.mAttachmentParentRef == ToRaw(EEntityIdSentinel::Invalid)) {
      return nullptr;
    }

    return mSession->LookupEntityId(static_cast<EntId>(mVariableData.mAttachmentParentRef));
  }

  /**
   * Selects one selection-bracket texture from alliance relation, and suppresses
   * enemy brackets when the user-unit intel-state visibility bit is clear.
   */
  std::shared_ptr<CD3DBatchTexture> UserEntity::GetSelectionBracketTexture(
    const UserArmy* const viewingArmy
  ) const
  {
    const EAlliance alliance = ResolveSelectionAlliance(viewingArmy, mArmy);

    if (alliance == ALLIANCE_Ally) {
      return CD3DBatchTexture::FromFile(kSelectionBracketAlliedTexture, 1u);
    }

    if (alliance == ALLIANCE_Enemy) {
      const UserUnit* const userUnit = IsUserUnit();
      if (userUnit == nullptr || (userUnit->mIntelStateFlags & kSelectionBracketEnemyVisibleMask) != 0u) {
        return CD3DBatchTexture::FromFile(kSelectionBracketEnemyTexture, 1u);
      }

      return {};
    }

    return CD3DBatchTexture::FromFile(kSelectionBracketNeutralTexture, 1u);
  }

  bool ed_HideUserUnits = false;

  void UserEntity::UpdateVisibility()
  {
    auto* const meshInstance = mMeshInstance;
    if (!meshInstance) {
      return;
    }
    if (ed_HideUserUnits && IsUserUnit() != nullptr) {
      meshInstance->isHidden = 1;
      return;
    }

    switch (mVariableData.mVisibilityMode) {
    case EUserEntityVisibilityMode::Hidden:
      meshInstance->isHidden = 1;
      return;

    case EUserEntityVisibilityMode::MapPlayableRect: {
      const auto cellX = static_cast<std::int32_t>(mVariableData.mCurTransform.pos_.x);
      const auto cellZ = static_cast<std::int32_t>(mVariableData.mCurTransform.pos_.z);
      scfa::Rect2i visibleRect{};
      (void)mSession->TryGetPlayableMapRect(visibleRect);
      meshInstance->isHidden = ContainsCell(visibleRect, cellX, cellZ) ? 0 : 1;
      return;
    }

    case EUserEntityVisibilityMode::ReconGrid: {
      const UserArmy* const focusArmy = mSession->GetFocusUserArmy();
      if (!focusArmy) {
        meshInstance->isHidden = 0;
        return;
      }

      const UserArmy::EReconGridMask gridMask =
        mVariableData.UsesUnderwaterReconGrid() ? UserArmy::EReconGridMask::Fog : UserArmy::EReconGridMask::Explored;
      const bool canSee = focusArmy->CanSeePoint(mVariableData.mCurTransform.pos_, gridMask);
      meshInstance->isHidden = canSee ? 0 : 1;
      return;
    }

    default:
      return;
    }
  }

  /**
   * Deletes this orphan entity when focus-army visibility conditions are met.
   */
  void UserEntity::OrphanUpdate()
  {
    const std::int32_t focusArmyIndex = mSession->FocusArmy;
    UserArmy* focusArmy = nullptr;

    if (focusArmyIndex >= 0) {
      UserArmy* const* const userArmies = mSession->userArmies.data();
      if (userArmies != nullptr) {
        focusArmy = userArmies[focusArmyIndex];
      }
    }

    if (
      focusArmyIndex < 0 || focusArmy == nullptr ||
      (mVariableData.mLayerMask & kUserEntityUnderwaterLayerMaskBits) != 0u ||
      focusArmy->CanSeePoint(mVariableData.mCurTransform.pos_, UserArmy::EReconGridMask::Explored)
    ) {
      delete this;
    }
  }

  bool UserEntity::IsInCategory(
    const fa::string& category
  ) const
  {
    if (!mSession || !mParams.mBlueprint) {
      return false;
    }

    // `mSession->mRules`, then `RRuleGameRules::GetEntityCategory`.
    const RRuleGameRules* const rules = mSession->mRules;
    if (!rules) {
      return false;
    }

    const char* const categoryName = category.raw_data_unsafe();
    const EntityCategorySet* const range = rules->GetEntityCategory(categoryName);
    if (!range) {
      return false;
    }

    const std::uint32_t categoryBitIndex = mParams.mBlueprint->mBlueprintOrdinal;
    const auto wordIt = range->FindWord(categoryBitIndex >> 5u);
    if (wordIt == range->WordEnd()) {
      return false;
    }

    const std::uint32_t categoryBits = *wordIt;
    return ((categoryBits >> (categoryBitIndex & 0x1Fu)) & 1u) != 0u;
  }
} // namespace moho

// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "RProjectileBlueprint.h"

#include <algorithm>
#include <cstring>
#include <limits>
#include <new>
#include <typeinfo>

#include "scfa/core/containers/String.h"
#include "moho/resource/RResId.h"
#include "moho/sim/CRandomStream.h"
#include "scfa/core/containers/ArchiveSerialization.h"
#include "scfa/core/containers/ReadArchive.h"
#include "scfa/core/containers/WriteArchive.h"
#include "moho/sim/RRuleGameRules.h"
#include "platform/NanSign.h"

namespace moho
{
  /**
   * Builds one randomized launch direction from blueprint direction lanes
   * (`DirectionX/Y/Z`) plus symmetric per-axis ranges.
   */
  [[nodiscard]] moho::math::Vector3f* BuildRandomDirectionVector(
    CRandomStream* const randomStream,
    moho::math::Vector3f* const destination,
    const RProjectileBlueprint* const blueprint
  )
  {
    const auto sampleSymmetricOffset = [randomStream](const float range) {
      return randomStream->FRand(platform::Minus(range), range);
    };

    destination->x = sampleSymmetricOffset(blueprint->Physics.DirectionXRange) + blueprint->Physics.DirectionX;
    destination->y = sampleSymmetricOffset(blueprint->Physics.DirectionYRange) + blueprint->Physics.DirectionY;
    destination->z = sampleSymmetricOffset(blueprint->Physics.DirectionZRange) + blueprint->Physics.DirectionZ;
    return destination;
  }

  namespace
  {
    [[nodiscard]] float SampleSymmetricRange(
      CRandomStream* const randomStream,
      const float range
    )
    {
      return randomStream->FRand(platform::Minus(range), range);
    }

  } // namespace

  scfa::RType* RProjectileBlueprint::sType = nullptr;

  /**
   * Constructs projectile-blueprint lanes on top of `REntityBlueprint` and
   * restores projectile collision-shape defaults.
   */
  RProjectileBlueprint::RProjectileBlueprint(
    RRuleGameRules* const owner,
    const RResId& resId
  )
    : REntityBlueprint(owner, resId)
    , DevStatus()
    , Display()
    , Economy()
    , Physics()
  {
    mCollisionShape = COLSHAPE_None;
  }

  /**
   * Runs non-deleting teardown for projectile-specific string lanes, then
   * delegates to `REntityBlueprint` destruction.
   */
  RProjectileBlueprint::~RProjectileBlueprint() = default;

  /**
   * Initializes projectile physics defaults used by blueprint construction.
   */
  RProjectileBlueprintPhysics::RProjectileBlueprintPhysics()
    : CollideSurface(1)
    , CollideEntity(1)
    , TrackTarget(0)
    , VelocityAlign(1)
    , StayUpright(0)
    , LeadTarget(1)
    , StayUnderwater(0)
    , UseGravity(1)
    , DetonateAboveHeight(0.0f)
    , DetonateBelowHeight(0.0f)
    , TurnRate(0.0f)
    , TurnRateRange(0.0f)
    , Lifetime(15.0f)
    , LifetimeRange(0.0f)
    , InitialSpeed(1.0f)
    , InitialSpeedRange(0.0f)
    , MaxSpeed(0.0f)
    , MaxSpeedRange(0.0f)
    , Acceleration(0.0f)
    , AccelerationRange(0.0f)
    , PositionX(0.0f)
    , PositionY(0.0f)
    , PositionZ(0.0f)
    , PositionXRange(0.0f)
    , PositionYRange(0.0f)
    , PositionZRange(0.0f)
    , DirectionX(0.0f)
    , DirectionY(1.0f)
    , DirectionZ(0.0f)
    , DirectionXRange(1.5f)
    , DirectionYRange(0.0f)
    , DirectionZRange(1.5f)
    , RotationalVelocity(0.0f)
    , RotationalVelocityRange(0.0f)
    , MaxZigZag(0.0f)
    , ZigZagFrequency(0.0f)
    , DestroyOnWater(0)
    , MinBounceCount(0)
    , MaxBounceCount(0)
    , BounceVelDamp(0.5f)
    , RealisticOrdinance(0)
    , StraightDownOrdinance(0)
  {}

  /**
   * Returns cached reflection descriptor for `RProjectileBlueprint`.
   */
  scfa::RType* RProjectileBlueprint::GetClass() const
  {
    return scfa::RTypeOf<RProjectileBlueprint>();
  }

  /**
   * Packs `{this, GetClass()}` as a reflection reference handle.
   */
  scfa::RRef RProjectileBlueprint::GetDerivedObjectRef()
  {
    return scfa::MakeSelfRef(this);
  }

  /**
   * Runs base entity-blueprint init and canonicalizes `Display.MeshBlueprint`
   * to a completed, lowercase, slash-normalized resource path.
   */
  void RProjectileBlueprint::OnInitBlueprint()
  {
    REntityBlueprint::OnInitBlueprint();

    fa::string completedMeshPath = RES_CompletePath(Display.MeshBlueprint.name.c_str(), mSource.c_str());
    scfa::STR_NormalizeFilenameLowerSlash(completedMeshPath);
    Display.MeshBlueprint.name.assign_owned(completedMeshPath.view());
  }

  /**
   * Samples one random unit axis and scales it by blueprint rotational speed
   * plus symmetric random spread, then converts degrees/sec to radians/sec.
   */
  moho::math::Vector3f RProjectileBlueprint::GetAngularVelocity(
    CRandomStream* const randomStream
  ) const
  {
    moho::math::Vector3f randomAxis{};
    randomAxis.x = randomStream->FRandGaussian();
    randomAxis.y = randomStream->FRandGaussian();
    randomAxis.z = randomStream->FRandGaussian();
    moho::math::Vector3f::Normalize(&randomAxis);

    const float randomRange = Physics.RotationalVelocityRange;
    const float randomOffset = randomStream->FRand(platform::Minus(randomRange), randomRange);

    constexpr float kDegreesToRadians = 0.017453292f;
    const float angularSpeed = (Physics.RotationalVelocity + randomOffset) * kDegreesToRadians;

    moho::math::Vector3f angularVelocity{};
    angularVelocity.x = randomAxis.x * angularSpeed;
    angularVelocity.y = randomAxis.y * angularSpeed;
    angularVelocity.z = randomAxis.z * angularSpeed;
    return angularVelocity;
  }

  /**
   * Samples a symmetric launch-speed offset around `Physics.InitialSpeed`
   * using `Physics.InitialSpeedRange`.
   */
  float RProjectileBlueprint::GetRandomInitialSpeed(
    CRandomStream* const randomStream
  ) const
  {
    return SampleSymmetricRange(randomStream, Physics.InitialSpeedRange) + Physics.InitialSpeed;
  }

} // namespace moho

namespace moho
{
  void RProjectileBlueprint::MemberConstruct(
    scfa::ReadArchive& archive,
    const int,
    const scfa::RRef&,
    scfa::SerConstructResult& result
  )
  {
    RRuleGameRules* rules = nullptr;
    const scfa::RRef owner{};
    archive.ReadPointer(&rules, &owner);
    fa::string id;
    archive.ReadString(&id);
    RResId resId{};
    scfa::STR_CopyFilename(&resId.name, &id);
    result.SetOwned(scfa::MakeRRef(rules->GetProjectileBlueprint(resId)), 1u);
  }

  void RProjectileBlueprint::MemberSaveConstructArgs(
    scfa::WriteArchive& archive,
    const int,
    const scfa::RRef&,
    scfa::SerSaveConstructArgsResult& result
  )
  {
    archive.WritePointer(mOwner, scfa::TrackedPointerState::Unowned, scfa::RRef{});
    archive.WriteString(&mBlueprintId);
    result.SetOwned(1u);
  }

  struct RProjectileBlueprintSaveConstruct : scfa::SerSaveConstructHelper<RProjectileBlueprint>
  {};

  struct RProjectileBlueprintConstruct : scfa::SerConstructHelper<RProjectileBlueprint>
  {};
} // namespace moho

namespace
{
  moho::RProjectileBlueprintSaveConstruct gRProjectileBlueprintSaveConstruct;

  moho::RProjectileBlueprintConstruct gRProjectileBlueprintConstruct;
} // namespace

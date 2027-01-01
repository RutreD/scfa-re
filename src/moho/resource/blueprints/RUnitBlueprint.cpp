// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "RUnitBlueprint.h"

#include <utility>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <new>
#include <string>
#include <string_view>
#include <typeinfo>

#include "moho/entity/Entity.h"
#include "moho/entity/EntityCategoryLookupResolver.h"
#include "moho/containers/SCoordsVec2.h"
#include "moho/path/SNamedFootprint.h"
#include "moho/resource/RResId.h"
#include "moho/sim/CRandomStream.h"
#include "moho/sim/RRuleGameRules.h"
#include "scfa/core/containers/String.h"
#include "scfa/core/reflection/SerializationError.h"
#include "scfa/core/reflection/StaticInitPhase.h"
#include "scfa/core/containers/ArchiveSerialization.h"
#include "scfa/core/containers/ReadArchive.h"
#include "scfa/core/containers/WriteArchive.h"

namespace moho
{
  scfa::RType* RUnitBlueprint::sPointerType = nullptr;
  /**
   * - this class's own reflection-descriptor cache, distinct from
   *   REntityBlueprint's. See the declaration for what sharing one slot
   *   between the two did.
   */
  scfa::RType* RUnitBlueprint::sType = nullptr;

  namespace
  {
    constexpr std::uint8_t kGroundOccupancyMask = 0x0F;
    constexpr float kBlueprintExtentMultiplier = 3.0f;
    /**
     * The per-motion-type flag table sits in .bss and nothing writes it, so
     * every motion type derives FPFLAG_None.
     */
    constexpr std::int8_t kDefaultFootprintFlags = 0;

    constexpr EOccupancyCaps OccupancyMask(
      const std::uint8_t value
    ) noexcept
    {
      return static_cast<EOccupancyCaps>(value);
    }

    constexpr std::array<EOccupancyCaps, static_cast<std::size_t>(RULEUMT_Special) + 1>
      kFootprintOccupancyCapsByMotion = {
        OccupancyMask(0x00),      // RULEUMT_None
        EOccupancyCaps::OC_LAND,  // RULEUMT_Land
        EOccupancyCaps::OC_AIR,   // RULEUMT_Air
        EOccupancyCaps::OC_WATER, // RULEUMT_Water
        EOccupancyCaps::OC_LAND,  // RULEUMT_Biped
        OccupancyMask(0x0C),      // RULEUMT_SurfacingSub (OC_SUB | OC_WATER)
        OccupancyMask(0x03),      // RULEUMT_Amphibious (OC_LAND | OC_SEABED)
        OccupancyMask(0x09),      // RULEUMT_Hover (OC_LAND | OC_WATER)
        OccupancyMask(0x09),      // RULEUMT_AmphibiousFloating (OC_LAND | OC_WATER)
        OccupancyMask(0x00),      // RULEUMT_Special
    };

    constexpr std::array<std::int8_t, 10> kFootprintFlagsByMotion = {
      kDefaultFootprintFlags,
      kDefaultFootprintFlags,
      kDefaultFootprintFlags,
      kDefaultFootprintFlags,
      kDefaultFootprintFlags,
      kDefaultFootprintFlags,
      kDefaultFootprintFlags,
      kDefaultFootprintFlags,
      kDefaultFootprintFlags,
      kDefaultFootprintFlags,
    };

    [[nodiscard]] std::size_t ToMotionIndex(
      const ERuleBPUnitMovementType motionType
    ) noexcept
    {
      const auto rawValue = std::to_underlying(motionType);
      if (rawValue < 0 || rawValue >= static_cast<std::int32_t>(kFootprintOccupancyCapsByMotion.size())) {
        return 0;
      }
      return static_cast<std::size_t>(rawValue);
    }

    [[nodiscard]] EOccupancyCaps LookupFootprintOccupancyCaps(
      const ERuleBPUnitMovementType motionType
    ) noexcept
    {
      return kFootprintOccupancyCapsByMotion[ToMotionIndex(motionType)];
    }

    [[nodiscard]] EFootprintFlags LookupFootprintFlags(
      const ERuleBPUnitMovementType motionType
    ) noexcept
    {
      return static_cast<EFootprintFlags>(kFootprintFlagsByMotion[ToMotionIndex(motionType)]);
    }

    void AssignNormalizedFilename(
      fa::string& destination,
      const std::string_view filename
    )
    {
      std::string normalized{filename};
      scfa::STR_NormalizeFilenameLowerSlash(normalized);
      destination.assign_owned(normalized);
    }

  } // namespace

  /**
   * Initializes capability bitmasks, upgrade-id defaults, and command-priority
   * lanes for general unit-blueprint metadata.
   */
  RUnitBlueprintGeneral::RUnitBlueprintGeneral()
    : CommandCaps(RULEUCC_None)
    , ToggleCaps(static_cast<ERuleBPUnitToggleCaps>(0))
    , QuickSelectPriority(0)
    , CapCost(1.0f)
    , SelectionPriority(1)
  {
    scfa::STR_InitFilename(&UpgradesTo.name, "");
    scfa::STR_InitFilename(&UpgradesFrom.name, "none");
    scfa::STR_InitFilename(&UpgradesFromBase.name, "none");
    scfa::STR_InitFilename(&SeedUnit.name, "");
  }

  /**
   * Tears down all general-lane string-id members (`UpgradesTo`,
   * `UpgradesFrom`, `UpgradesFromBase`, `SeedUnit`).
   */
  RUnitBlueprintGeneral::~RUnitBlueprintGeneral() = default;

  /**
   * Tears down display-lane string and string-id members.
   */
  RUnitBlueprintDisplay::~RUnitBlueprintDisplay() = default;

  /**
   * Seeds air blueprint defaults for turn/bank control, circling behavior,
   * and combat-state randomization lanes.
   */
  RUnitBlueprintAir::RUnitBlueprintAir()
    : CanFly(0)
    , Winged(0)
    , FlyInWater(0)
    , AutoLandTime(0.0f)
    , MaxAirspeed(0.0f)
    , MinAirspeed(0.0f)
    , TurnSpeed(1.0f)
    , CombatTurnSpeed(1.0f)
    , StartTurnDistance(0.0f)
    , TightTurnMultiplier(1.0f)
    , SustainedTurnThreshold(10.0f)
    , LiftFactor(5.0f)
    , BankFactor(0.5f)
    , BankForward(0)
    , EngageDistance(0.0f)
    , BreakOffTrigger(0.0f)
    , BreakOffDistance(0.0f)
    , BreakOffIfNearNewTarget(0)
    , KMove(1.0f)
    , KMoveDamping(1.0f)
    , KLift(1.0f)
    , KLiftDamping(1.0f)
    , KTurn(3.0f)
    , KTurnDamping(3.0f)
    , KRoll(3.0f)
    , KRollDamping(3.0f)
    , CirclingTurnMult(3.0f)
    , CirclingRadiusChangeMinRatio(0.60000002f)
    , CirclingRadiusChangeMaxRatio(0.89999998f)
    , CirclingRadiusVsAirMult(1.0f)
    , CirclingElevationChangeRatio(0.25f)
    , CirclingFlightChangeFrequency(2.0f)
    , CirclingDirChange(1)
    , HoverOverAttack(0)
    , RandomBreakOffDistanceMult(1.5f)
    , RandomMinChangeCombatStateTime(3.0f)
    , RandomMaxChangeCombatStateTime(6.0f)
    , TransportHoverHeight(0.0f)
    , PredictAheadForBombDrop(0.0f)
  {}

  /**
   * Seeds movement/skirt defaults, clears runtime footprint pointers, and
   * starts occupancy/raised-platform vectors empty.
   */
  RUnitBlueprintPhysics::RUnitBlueprintPhysics()
    : FlattenSkirt(0)
    , SkirtOffsetX(0.0f)
    , SkirtOffsetZ(0.0f)
    , SkirtSizeX(0.0f)
    , SkirtSizeZ(0.0f)
    , MaxGroundVariation(1.0f)
    , MotionType(RULEUMT_None)
    , AltMotionType(RULEUMT_None)
    , StandUpright(0)
    , SinkLower(0)
    , RotateBodyWhileMoving(0)
    , DiveSurfaceSpeed(1.0f)
    , MaxSpeed(0.0f)
    , MaxSpeedReverse(-1.0f)
    , MaxAcceleration(0.0f)
    , MaxBrake(0.0f)
    , MaxSteerForce(0.0f)
    , BankingSlope(0.0f)
    , RollStability(0.2f)
    , RollDamping(0.5f)
    , WobbleFactor(0.0f)
    , WobbleSpeed(0.0f)
    , TurnRadius(5.0f)
    , TurnRate(0.0f)
    , TurnFacingRate(0.0f)
    , RotateOnSpot(0)
    , RotateOnSpotThreshold(0.5f)
    , Elevation(0.0f)
    , AttackElevation(0.0f)
    , CatchUpAcc(0.0f)
    , BackUpDistance(-1.0f)
    , LayerChangeOffsetHeight(-0.1f)
    , LayerTransitionDuration(0.0f)
    , BuildOnLayerCapsMask(std::to_underlying(LAYER_Land))
    , BuildRestriction(RULEUBR_None)
    , ResolvedFootprint(nullptr)
    , ResolvedAltFootprint(nullptr)
    , FuelUseTime(0.0f)
    , FuelRechargeRate(0.0f)
    , GroundCollisionOffset(0.0f)
    , OccupyRects()
    , RaisedPlatforms()
  {}

  /**
   * Tears down occupancy and raised-platform vector storage.
   */
  RUnitBlueprintPhysics::~RUnitBlueprintPhysics() = default;

  /**
   * Initializes AI blueprint defaults for guard behavior, beacon metadata,
   * and refueling/repair tuning lanes.
   */
  RUnitBlueprintAI::RUnitBlueprintAI()
    : GuardScanRadius(25.0f)
    , GuardReturnRadius(50.0f)
    , StagingPlatformScanRadius(300.0f)
    , ShowAssistRangeOnSelect(0)
    , GuardFormationName("GuardFormation")
    , NeedUnpack(0)
    , InitialAutoMode(0)
    , BeaconName()
    , TargetBones()
    , RefuelingMultiplier(1.0f)
    , RefuelingRepairAmount(20.0f)
    , RepairConsumeEnergy(2.0f)
    , RepairConsumeMass(0.5f)
    , AutoSurfaceToAttack(1)
    , AttackAngle(0.0f)
  {}

  /**
   * Destroys target-bone strings, releases heap-backed bone storage, and
   * resets beacon/guard formation names to their legacy empty-state layout.
   */
  RUnitBlueprintAI::~RUnitBlueprintAI()
  {
    // Per-element ~string() then free then null all three lanes is VC8's
    // _Tidy(), which is what move-assigning an empty vector compiles to.
    TargetBones = fa::vector<fa::string>{};

    if (BeaconName.myRes >= 0x10U) {
      ::operator delete(BeaconName.bx.ptr);
    }
    BeaconName.myRes = 15U;
    BeaconName.mySize = 0U;
    BeaconName.bx.buf[0] = '\0';

    if (GuardFormationName.myRes >= 0x10U) {
      ::operator delete(GuardFormationName.bx.ptr);
    }
    GuardFormationName.mySize = 0U;
    GuardFormationName.myRes = 15U;
    GuardFormationName.bx.buf[0] = '\0';
  }

  /**
   * Seeds economy defaults, clears category-string vectors, and initializes
   * runtime category-cache inline storage using one rules-owner lane.
   */
  RUnitBlueprintEconomy::RUnitBlueprintEconomy(
    RRuleGameRules* const rules
  )
    : BuildCostEnergy(0.0f)
    , BuildCostMass(0.0f)
    , BuildRate(1.0f)
    , BuildTime(0.0f)
    , StorageEnergy(0.0f)
    , StorageMass(0.0f)
    , NaturalProducer(0)
    , BuildableCategories()
    , RebuildBonusIds()
    , CategoryCache{}
    , InitialRallyX(0.0f)
    , InitialRallyZ(5.0f)
    , NeedToFaceTargetToBuild(0)
    , SacrificeMassMult(0.0f)
    , SacrificeEnergyMult(0.0f)
    , MaxBuildDistance(5.0f)
  {
    // The set's own construction leaves its word vector on the inline buffer;
    // the universe word is the owning rules object.
    CategoryCache.mUniverse.mRules = rules;
  }

  /**
   * Frees dynamic category-cache storage when detached from inline lanes and
   * restores inline start/end pointers before member vector destruction.
   */
  RUnitBlueprintEconomy::~RUnitBlueprintEconomy() = default; // CategoryCache releases its own words

  /**
   * Constructs unit-blueprint subsection lanes on top of `REntityBlueprint`,
   * seeds gameplay defaults, and enables life-bar rendering.
   */
  RUnitBlueprint::RUnitBlueprint(
    RRuleGameRules* const owner,
    const RResId& resId
  )
    : REntityBlueprint(owner, resId)
    , General()
    , Physics()
    , Air()
    , AI()
    , Economy(owner)
  {
    Display.UniformScale = 1.0f;
    Display.SpawnRandomRotation = 0;
    Display.HideLifebars = 0;

    Intel.VisionRadius = 10;
    Intel.WaterVisionRadius = 10;
    Intel.RadarRadius = 0;
    Intel.SonarRadius = 0;
    Intel.OmniRadius = 0;
    Intel.RadarStealth = 0;
    Intel.SonarStealth = 0;
    Intel.Cloak = 0;
    Intel.ShowIntelOnSelect = 0;
    Intel.RadarStealthFieldRadius = 0;
    Intel.SonarStealthFieldRadius = 0;
    Intel.CloakFieldRadius = 0;
    Intel.JamRadius.min = 0;
    Intel.JamRadius.max = 0;
    Intel.JammerBlips = 0;
    Intel.SpoofRadius.min = 0;
    Intel.SpoofRadius.max = 0;

    Transport.TransportClass = 1;
    Transport.ClassGenericUpTo = 0;
    Transport.Class2AttachSize = 2;
    Transport.Class3AttachSize = 6;
    Transport.Class4AttachSize = 1;
    Transport.ClassSAttachSize = 0;
    Transport.AirClass = 0;
    Transport.StorageSlots = 0;
    Transport.DockingSlots = 0;
    Transport.RepairRate = 0.0f;

    Defense.MaxHealth = 1.0f;
    Defense.Health = 1.0f;
    Defense.RegenRate = 0.0f;
    Defense.AirThreatLevel = 0.0f;
    Defense.SurfaceThreatLevel = 0.0f;
    Defense.SubThreatLevel = 0.0f;
    Defense.EconomyThreatLevel = 0.0f;
    Defense.ArmorType = "Default";
    Defense.Shield.ShieldSize = 0.0f;
    Defense.Shield.RegenAssistMult = 1.0f;

    Weapons.WeaponBlueprints.release_storage_without_free();

    mLifeBarRender = 1;
  }

  /**
   * Computes derived movement/footprint/skirt values and resolves runtime
   * footprint pointers using rule-game tables.
   */
  void RUnitBlueprintPhysics::ComputeDerivedQuantities(
    RRuleGameRules* const gameRules,
    const char* const blueprintName,
    REntityBlueprint& ownerEntity
  )
  {
    if (MaxSpeed == 0.0f) {
      MotionType = RULEUMT_None;
    } else if (MaxSpeedReverse < 0.0f) {
      MaxSpeedReverse = MaxSpeed;
    }

    if (AttackElevation == 0.0f) {
      AttackElevation = Elevation;
    }

    if (MotionType != RULEUMT_None) {
      const EOccupancyCaps occupancyCaps = LookupFootprintOccupancyCaps(MotionType);
      ownerEntity.mFootprint.mOccupancyCaps = occupancyCaps;
      ownerEntity.mFootprint.mFlags = LookupFootprintFlags(MotionType);

      if ((std::to_underlying(occupancyCaps) & kGroundOccupancyMask) != 0U) {
        const SNamedFootprint* const resolvedNamed = gameRules->FindFootprint(ownerEntity.mFootprint, blueprintName);
        ResolvedFootprint = resolvedNamed;
        if (ResolvedFootprint != nullptr) {
          ownerEntity.mFootprint = *ResolvedFootprint;
        }
      }

      if (AltMotionType != RULEUMT_None) {
        ownerEntity.mAltFootprint.mOccupancyCaps = LookupFootprintOccupancyCaps(AltMotionType);
        ownerEntity.mAltFootprint.mFlags = LookupFootprintFlags(AltMotionType);

        const bool hasGroundFootprint =
          (std::to_underlying(ownerEntity.mFootprint.mOccupancyCaps) & kGroundOccupancyMask) != 0U;
        if (hasGroundFootprint) {
          const SNamedFootprint* const resolvedAltNamed =
            gameRules->FindFootprint(ownerEntity.mAltFootprint, blueprintName);
          ResolvedAltFootprint = resolvedAltNamed;

          if (ResolvedAltFootprint != nullptr) {
            ownerEntity.mAltFootprint = *ResolvedAltFootprint;
          } else {
            ResolvedAltFootprint = ResolvedFootprint;
            ownerEntity.mAltFootprint = ownerEntity.mFootprint;
          }
        }
      } else {
        ResolvedAltFootprint = ResolvedFootprint;
        ownerEntity.mAltFootprint = ownerEntity.mFootprint;
      }
    } else {
      const std::uint8_t layerCapsLow = static_cast<std::uint8_t>(BuildOnLayerCapsMask);
      ownerEntity.mFootprint.mOccupancyCaps = static_cast<EOccupancyCaps>(layerCapsLow);

      if (
        (layerCapsLow & static_cast<std::uint8_t>(LAYER_Seabed)) != 0U && ownerEntity.mFootprint.mMaxWaterDepth == 0.0f
      ) {
        ownerEntity.mFootprint.mMaxWaterDepth = std::numeric_limits<float>::max();
      }
    }

    if (SkirtOffsetX > 0.0f) {
      SkirtOffsetX = 0.0f;
    }
    if (SkirtOffsetZ > 0.0f) {
      SkirtOffsetZ = 0.0f;
    }

    SkirtSizeX = std::max(SkirtSizeX, static_cast<float>(ownerEntity.mFootprint.mSizeX));
    SkirtSizeZ = std::max(SkirtSizeZ, static_cast<float>(ownerEntity.mFootprint.mSizeZ));

    if (CatchUpAcc == 0.0f) {
      CatchUpAcc = std::max(MaxAcceleration, MaxBrake);
    }

    if (BackUpDistance < 0.0f) {
      BackUpDistance = ownerEntity.mSizeZ * kBlueprintExtentMultiplier;
    }
  }

  /**
   * Destroys unit-blueprint subsection lanes in reverse order, then
   * tears down the `REntityBlueprint` base.
   */
  RUnitBlueprint::~RUnitBlueprint() = default;

  /**
   * Runs base entity-blueprint initialization, computes derived unit physics,
   * applies air/display defaults, and post-initializes weapon records.
   */
  void RUnitBlueprint::OnInitBlueprint()
  {
    REntityBlueprint::OnInitBlueprint();

    Physics.ComputeDerivedQuantities(mOwner, mBlueprintId.c_str(), *this);

    if (Air.CanFly == 0 && Physics.MotionType == RULEUMT_Air) {
      Air.CanFly = 1;
    }
    if (Air.MaxAirspeed == 0.0f && Air.CanFly != 0) {
      Air.MaxAirspeed = Physics.MaxSpeed;
    }
    if (Air.MinAirspeed == 0.0f) {
      Air.MinAirspeed = Air.MaxAirspeed;
    }
    if (Air.StartTurnDistance == 0.0f) {
      Air.StartTurnDistance = mSizeZ * kBlueprintExtentMultiplier;
    }

    if (!Display.MeshBlueprint.name.empty()) {
      fa::string meshPath = RES_CompletePath(Display.MeshBlueprint.name.c_str(), mSource.c_str());
      scfa::STR_NormalizeFilenameLowerSlash(meshPath);
      Display.MeshBlueprint.name.assign_owned(meshPath.view());
    }

    if (Display.IconName.name.empty()) {
      AssignNormalizedFilename(Display.IconName.name, mBlueprintId.view());
    }

    std::uint32_t weaponIndex = 0;
    for (auto* weapon = Weapons.WeaponBlueprints.begin(); weapon != Weapons.WeaponBlueprints.end(); ++weapon) {
      weapon->PostInit(this, weaponIndex++);
    }
  }

  /**
   * Parses each buildable-category expression and unions the resulting
   * category bits into the runtime economy category cache.
   */
  void RUnitBlueprint::AddEconomyRestrictions(
    RRuleGameRulesImpl* const rules
  )
  {
    EntityCategorySet* const economyCategoryCache = &Economy.CategoryCache;

    for (fa::string* it = Economy.BuildableCategories.begin(); it != Economy.BuildableCategories.end(); ++it) {
      EntityCategorySet parsedCategory;
      (void)moho::ParseEntityCategory(rules->mEntityCategoryLookup, &parsedCategory, it->c_str());

      // Then folds the parsed clause bits into the runtime economy cache via the
      // ordinal-remapping `EntityCategory::Add(out /*cache*/, source /*parsed*/)`.
      (void)EntityCategory::Add(economyCategoryCache, &parsedCategory);
    }
  }

  /**
   * Lazily resolves and caches the reflection descriptor for
   * `RUnitBlueprint`.
   */
  scfa::RType* RUnitBlueprint::StaticGetClass()
  {
    scfa::RType* cached = RUnitBlueprint::sType;
    if (!cached) {
      cached = scfa::LookupRType(typeid(RUnitBlueprint));
      RUnitBlueprint::sType = cached;
    }
    return cached;
  }

  /**
   * Returns the reflected runtime type descriptor for this
   * `RUnitBlueprint` instance.
   */
  scfa::RType* RUnitBlueprint::GetClass() const
  {
    return StaticGetClass();
  }

  /**
   * Packs `{this, GetClass()}` as a reflected object reference handle.
   */
  scfa::RRef RUnitBlueprint::GetDerivedObjectRef()
  {
    return scfa::MakeSelfRef(this);
  }

  namespace
  {
    scfa::RPointerType<moho::RUnitBlueprint> sRUnitBlueprintPointerTypeStorage{};

    /**
     * Pre-registers the static `RPointerType<RUnitBlueprint>` descriptor under the `RUnitBlueprint*` type-info key so
     * subsequent `LookupRType` queries from the lazy `GetPointerType` lane resolve to this descriptor.
     */
    void PreregisterRUnitBlueprintPointerType()
    {
      scfa::PreRegisterRType(typeid(moho::RUnitBlueprint*), &sRUnitBlueprintPointerTypeStorage);
    }
  } // namespace

  /**
   * On first call, pre-registers the static `RPointerType<RUnitBlueprint>` descriptor. After that, lazily caches the
   * `LookupRType(typeid(RUnitBlueprint*))` result in `sPointerType` and returns it.
   */
  scfa::RType* RUnitBlueprint::GetPointerType()
  {
    static const bool sOnceInit = []() {
      PreregisterRUnitBlueprintPointerType();
      return true;
    }();
    (void)sOnceInit;

    scfa::RType* cached = sPointerType;
    if (!cached) {
      cached = scfa::LookupRType(typeid(RUnitBlueprint*));
      sPointerType = cached;
    }
    return cached;
  }

  /**
   * Returns true when unit physics motion type is not `RULEUMT_None`.
   */
  bool RUnitBlueprint::IsMobile() const
  {
    return Physics.MotionType != RULEUMT_None;
  }

  /**
   * Returns `this` to mark the entity blueprint as a unit blueprint.
   */
  const RUnitBlueprint* RUnitBlueprint::IsUnitBlueprint() const
  {
    return this;
  }

  /**
   * Builds the integer occupancy footprint rectangle centered around
   * `position`.
   */
  scfa::Rect2i RUnitBlueprint::GetFootprintRect(
    const SCoordsVec2& position
  ) const
  {
    const std::int32_t footprintSizeX = static_cast<std::int32_t>(mFootprint.mSizeX);
    const std::int32_t footprintSizeZ = static_cast<std::int32_t>(mFootprint.mSizeZ);

    // `fld; fistp` (round to nearest, ties to even), and only the low word is
    // kept (`movsx r32, word`) -- not a truncating cast. A Fatboy's external
    // factory at x 582.998 owns cell 583, not 582 (replay 26935800 beat 22637).
    const std::int32_t x0 =
      static_cast<std::int16_t>(std::lrintf(position.x - (static_cast<float>(footprintSizeX) * 0.5f)));
    const std::int32_t z0 =
      static_cast<std::int16_t>(std::lrintf(position.z - (static_cast<float>(footprintSizeZ) * 0.5f)));

    scfa::Rect2i footprintRect{};
    footprintRect.x0 = x0;
    footprintRect.z0 = z0;
    footprintRect.x1 = x0 + footprintSizeX;
    footprintRect.z1 = z0 + footprintSizeZ;
    return footprintRect;
  }

  /**
   * Builds world-space XZ skirt occupancy bounds around `position`, using explicit skirt offsets/sizes when present and
   * falling back to footprint extents otherwise.
   */
  scfa::Rect2f RUnitBlueprint::GetSkirtRect(
    const SCoordsVec2& position
  ) const
  {
    const std::int16_t xLower = static_cast<std::int16_t>(
      static_cast<std::int32_t>(std::lrintf(position.x - (static_cast<float>(mFootprint.mSizeX) * 0.5f)))
    );
    const std::int16_t zLower = static_cast<std::int16_t>(
      static_cast<std::int32_t>(std::lrintf(position.z - (static_cast<float>(mFootprint.mSizeZ) * 0.5f)))
    );

    scfa::Rect2f skirtRect{};

    const float skirtSizeX = Physics.SkirtSizeX;
    if (skirtSizeX == 0.0f) {
      skirtRect.x0 = static_cast<float>(xLower);
      skirtRect.x1 = skirtRect.x0 + static_cast<float>(mFootprint.mSizeX);
    } else {
      skirtRect.x0 = Physics.SkirtOffsetX + static_cast<float>(xLower);
      skirtRect.x1 = skirtRect.x0 + skirtSizeX;
    }

    const float skirtSizeZ = Physics.SkirtSizeZ;
    if (skirtSizeZ == 0.0f) {
      skirtRect.z0 = static_cast<float>(zLower);
      skirtRect.z1 = skirtRect.z0 + static_cast<float>(mFootprint.mSizeZ);
    } else {
      skirtRect.z0 = Physics.SkirtOffsetZ + static_cast<float>(zLower);
      skirtRect.z1 = skirtRect.z0 + skirtSizeZ;
    }

    return skirtRect;
  }

  /**
   * Restores default weapon-blueprint runtime state, including canonical
   * range, ballistic, and damage-profile defaults.
   */
  RUnitBlueprintWeapon::RUnitBlueprintWeapon()
    : OwnerBlueprint(nullptr)
    , WeaponIndex(static_cast<std::uint32_t>(-1))
    , Label()
    , DisplayName()
    , RangeCategory(UWRC_Undefined)
    , DummyWeapon(0)
    , PrefersPrimaryWeaponTarget(0)
    , StopOnPrimaryWeaponBusy(0)
    , SlavedToBody(0)
    , SlavedToBodyArcRange(1.0f)
    , AutoInitiateAttackCommand(0)
    , TargetCheckInterval(3.0f)
    , AlwaysRecheckTarget(1)
    , MinRadius(0.0f)
    , MaxRadius(0.0f)
    , MaximumBeamLength(0.0f)
    , EffectiveRadius(-1.0f)
    , MaxHeightDiff(std::numeric_limits<float>::infinity())
    , TrackingRadius(1.0f)
    , HeadingArcCenter(0.0f)
    , HeadingArcRange(180.0f)
    , FiringTolerance(0.01f)
    , FiringRandomness(0.0f)
    , RequiresEnergy(0.0f)
    , RequiresMass(0.0f)
    , MuzzleVelocity(0.0f)
    , MuzzleVelocityRandom(0.0f)
    , MuzzleVelocityReduceDistance(0.0f)
    , LeadTarget(1)
    , ProjectileLifetime(0.0f)
    , ProjectileLifetimeUsesMultiplier(0.0f)
    , Damage(0.0f)
    , DamageRadius(0.0f)
    , DamageType("Normal")
    , RateOfFire(1.0f)
    , ProjectileId()
    , BallisticArc(RULEUBA_None)
    , TargetRestrictOnlyAllow()
    , TargetRestrictDisallow()
    , ManualFire(0)
    , NukeWeapon(0)
    , OverChargeWeapon(0)
    , NeedPrep(0)
    , CountedProjectile(0)
    , MaxProjectileStorage(0)
    , IgnoresAlly(1)
    ,
    // TargetType = 0 (RULEWTT_Unit), AttackGroundTries = 3.
    TargetType(RULEWTT_Unit)
    , AttackGroundTries(3)
    , AimsStraightOnDisable(0)
    , Turreted(0)
    , YawOnlyOnTarget(0)
    , AboveWaterFireOnly(0)
    , BelowWaterFireOnly(0)
    , AboveWaterTargetsOnly(0)
    , BelowWaterTargetsOnly(0)
    , ReTargetOnMiss(0)
    , NeedToComputeBombDrop(0)
    , BombDropThreshold(1.5f)
    , UseFiringSolutionInsteadOfAimBone(0)
    , IgnoreIfDisabled(0)
    , CannotAttackGround(0)
    , UIMinRangeVisualId()
    , UIMaxRangeVisualId()
  {}

  /**
   * Copy-constructs one weapon blueprint lane, preserving complete field
   * payload across ids, strings, and scalar gameplay properties.
   */
  RUnitBlueprintWeapon::RUnitBlueprintWeapon(const RUnitBlueprintWeapon& other) = default;

  /**
   * Releases owned string lanes in reverse declaration order.
   */
  RUnitBlueprintWeapon::~RUnitBlueprintWeapon() = default;

  /**
   * Stores runtime owner/index metadata after a weapon record is materialized.
   */
  void RUnitBlueprintWeapon::PostInit(
    RUnitBlueprint* ownerBlueprint,
    const std::uint32_t weaponIndex
  ) noexcept
  {
    OwnerBlueprint = ownerBlueprint;
    WeaponIndex = weaponIndex;
  }

  /**
   * Returns muzzle velocity with optional gaussian jitter and
   * short-range attenuation against `MuzzleVelocityReduceDistance`.
   */
  float RUnitBlueprintWeapon::GetMuzzleVelocity(
    const float targetDistance,
    CRandomStream* const randomStream
  ) const noexcept
  {
    float velocity = MuzzleVelocity;
    if (randomStream != nullptr && MuzzleVelocityRandom != 0.0f) {
      velocity += randomStream->FRandGaussian() * MuzzleVelocityRandom;
    }

    if (MuzzleVelocityReduceDistance > targetDistance) {
      return velocity * std::sqrt(targetDistance / MuzzleVelocityReduceDistance);
    }

    return velocity;
  }
} // namespace moho

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  PreregisterRUnitBlueprintPointerType_5e07bb,
  moho::PreregisterRUnitBlueprintPointerType
)

namespace moho
{
  void RUnitBlueprint::MemberConstruct(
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
    result.SetOwned(scfa::MakeRRef(rules->GetUnitBlueprint(resId)), 1u);
  }

  void RUnitBlueprint::MemberSaveConstructArgs(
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

  struct RUnitBlueprintSaveConstruct : scfa::SerSaveConstructHelper<RUnitBlueprint>
  {};

  struct RUnitBlueprintConstruct : scfa::SerConstructHelper<RUnitBlueprint>
  {};
} // namespace moho

namespace
{
  moho::RUnitBlueprintSaveConstruct gRUnitBlueprintSaveConstruct;

  moho::RUnitBlueprintConstruct gRUnitBlueprintConstruct;
} // namespace

namespace moho
{
  void RUnitBlueprintWeapon::MemberConstruct(
    scfa::ReadArchive& archive,
    const int,
    const scfa::RRef&,
    scfa::SerConstructResult& result
  )
  {
    RUnitBlueprint* owner = nullptr;
    const scfa::RRef ownerRef{};
    archive.ReadPointer(&owner, &ownerRef);
    std::uint32_t index = 0;
    archive.ReadUInt(&index);
    if (owner == nullptr || index >= owner->Weapons.WeaponBlueprints.size()) {
      throw scfa::SerializationError("State check did not pass: a unit blueprint has the weapon the save names");
    }
    result.SetOwned(scfa::MakeRRef(&owner->Weapons.WeaponBlueprints[index]), 1u);
  }

  void RUnitBlueprintWeapon::MemberSaveConstructArgs(
    scfa::WriteArchive& archive,
    const int,
    const scfa::RRef&,
    scfa::SerSaveConstructArgsResult& result
  )
  {
    archive.WritePointer(OwnerBlueprint, scfa::TrackedPointerState::Unowned, scfa::RRef{});
    archive.WriteUInt(WeaponIndex);
    result.SetOwned(1u);
  }

  struct RUnitBlueprintWeaponSaveConstruct : scfa::SerSaveConstructHelper<RUnitBlueprintWeapon>
  {};

  struct RUnitBlueprintWeaponConstruct : scfa::SerConstructHelper<RUnitBlueprintWeapon>
  {};
} // namespace moho

namespace
{
  moho::RUnitBlueprintWeaponSaveConstruct gRUnitBlueprintWeaponSaveConstruct;

  moho::RUnitBlueprintWeaponConstruct gRUnitBlueprintWeaponConstruct;
} // namespace

// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include "scfa/core/containers/Rect2.h"
#include "legacy/containers/Vector.h"
#include "moho/entity/EntityCategoryReflection.h"
#include "moho/entity/REntityBlueprint.h"
#include "moho/resource/blueprints/RUnitBlueprintCapabilityEnums.h"
#include "moho/resource/RResId.h"
#include "moho/sim/SMinMax.h"

namespace scfa
{
  class RType;
}

namespace scfa
{
  class ReadArchive;
  class RRef;
  class SerConstructResult;
  class SerSaveConstructArgsResult;
  class WriteArchive;
} // namespace scfa

namespace moho
{
  class CRandomStream;
  class RRuleGameRules;
  class RRuleGameRulesImpl;
  struct RUnitBlueprint;
  struct SCoordsVec2;

  /**
   * Reflection type init for `RUnitBlueprintGeneral` (`sizeof = 0x84`).
   */
  struct RUnitBlueprintGeneral
  {
    /**
     * Initializes capability bitmasks and upgrade-id defaults for new unit
     * blueprint records.
     */
    RUnitBlueprintGeneral();

    /**
     * Releases upgrade/seed string-id lanes owned by general blueprint
     * metadata.
     */
    ~RUnitBlueprintGeneral();

    std::int32_t QuickSelectPriority;
    float CapCost;
    ERuleBPUnitCommandCaps CommandCaps;
    ERuleBPUnitToggleCaps ToggleCaps;
    RResId UpgradesTo;
    RResId UpgradesFrom;
    RResId UpgradesFromBase;
    RResId SeedUnit;
    std::int32_t SelectionPriority;
  };

  /**
   * Reflection type init for `RUnitBlueprintDisplay` (`sizeof = 0x78`).
   */
  struct RUnitBlueprintDisplay
  {
    /**
     * Releases display-name, mesh, placeholder, and icon string-id lanes.
     */
    ~RUnitBlueprintDisplay();

    fa::string DisplayName;
    RResId MeshBlueprint;
    fa::string PlaceholderMeshName;
    RResId IconName;
    float UniformScale;
    std::uint8_t SpawnRandomRotation;
    std::uint8_t HideLifebars;
  };

  enum ERuleBPUnitMovementType : std::int32_t
  {
    RULEUMT_None = 0,
    RULEUMT_Land = 1,
    RULEUMT_Air = 2,
    RULEUMT_Water = 3,
    RULEUMT_Biped = 4,
    RULEUMT_SurfacingSub = 5,
    RULEUMT_Amphibious = 6,
    RULEUMT_Hover = 7,
    RULEUMT_AmphibiousFloating = 8,
    RULEUMT_Special = 9,
  };

  enum ERuleBPUnitBuildRestriction : std::int32_t
  {
    RULEUBR_None = 0,
    RULEUBR_Bridge = 1,
    RULEUBR_OnMassDeposit = 2,
    RULEUBR_OnHydrocarbonDeposit = 3,
  };

  enum UnitWeaponRangeCategory : std::int32_t
  {
    UWRC_Undefined = 0,
    UWRC_DirectFire = 1,
    UWRC_IndirectFire = 2,
    UWRC_AntiAir = 3,
    UWRC_AntiNavy = 4,
    UWRC_Countermeasure = 5,
  };

  enum ERuleBPUnitWeaponBallisticArc : std::int32_t
  {
    RULEUBA_None = 0,
    RULEUBA_LowArc = 1,
    RULEUBA_HighArc = 2,
  };

  enum ERuleBPUnitWeaponTargetType : std::int32_t
  {
    RULEWTT_Unit = 0,
    RULEWTT_Projectile = 1,
    RULEWTT_Prop = 2,
  };

  /**
   * Occupy-rectangle entry used by `Physics.OccupyRects`.
   */
  struct RUnitBlueprintOccupyRect
  {
    float CenterOffsetX;
    float CenterOffsetZ;
    float HalfSizeX;
    float HalfSizeZ;
  };

  /**
   * Raised platform quad entry used by `Physics.RaisedPlatforms`.
   */
  struct RUnitBlueprintRaisedPlatform
  {
    float Vertex0X;
    float Vertex0Z;
    float Vertex0Y;
    float Vertex1X;
    float Vertex1Z;
    float Vertex1Y;
    float Vertex2X;
    float Vertex2Z;
    float Vertex2Y;
    float Vertex3X;
    float Vertex3Z;
    float Vertex3Y;
  };

  /**
   * Reflection type init for `RUnitBlueprintPhysics` (`sizeof = 0xB8`).
   */
  struct RUnitBlueprintPhysics
  {
    /**
     * Initializes movement/skirt/footprint defaults and clears occupancy/
     * raised-platform vector lanes.
     */
    RUnitBlueprintPhysics();

    /**
     * Releases occupancy and raised-platform vector storage lanes.
     */
    ~RUnitBlueprintPhysics();

    std::uint8_t FlattenSkirt;
    float SkirtOffsetX;
    float SkirtOffsetZ;
    float SkirtSizeX;
    float SkirtSizeZ;
    float MaxGroundVariation;
    ERuleBPUnitMovementType MotionType;
    ERuleBPUnitMovementType AltMotionType;
    std::uint8_t StandUpright;
    std::uint8_t SinkLower;
    std::uint8_t RotateBodyWhileMoving;
    float DiveSurfaceSpeed;
    float MaxSpeed;
    float MaxSpeedReverse;
    float MaxAcceleration;
    float MaxBrake;
    float MaxSteerForce;
    float BankingSlope;
    float WobbleFactor;
    float WobbleSpeed;
    float TurnRadius;
    float TurnRate;
    float TurnFacingRate;
    std::uint8_t RotateOnSpot;
    float RotateOnSpotThreshold;
    float Elevation;
    float AttackElevation;
    float CatchUpAcc;
    float BackUpDistance;
    float LayerChangeOffsetHeight;
    float LayerTransitionDuration;
    std::int32_t BuildOnLayerCapsMask; // `ELayer` bitmask
    ERuleBPUnitBuildRestriction BuildRestriction;
    float FuelUseTime;
    float FuelRechargeRate;
    float RollStability;
    float RollDamping;
    const SFootprint* ResolvedFootprint;
    const SFootprint* ResolvedAltFootprint;
    float GroundCollisionOffset;
    fa::vector<RUnitBlueprintOccupyRect> OccupyRects;
    fa::vector<RUnitBlueprintRaisedPlatform> RaisedPlatforms;

    /**
     * Computes derived movement/footprint/skirt values and resolves runtime
     * footprint pointers using rule-game tables.
     */
    void ComputeDerivedQuantities(RRuleGameRules* gameRules, const char* blueprintName, REntityBlueprint& ownerEntity);
  };

  /**
   * Reflection type init for `RUnitBlueprintIntel` (`sizeof = 0x38`).
   */
  struct RUnitBlueprintIntel
  {
    std::uint32_t VisionRadius;
    std::uint32_t WaterVisionRadius;
    std::uint32_t RadarRadius;
    std::uint32_t SonarRadius;
    std::uint32_t OmniRadius;
    std::uint8_t RadarStealth;
    std::uint8_t SonarStealth;
    std::uint8_t Cloak;
    std::uint8_t ShowIntelOnSelect;
    std::uint32_t RadarStealthFieldRadius;
    std::uint32_t SonarStealthFieldRadius;
    std::uint32_t CloakFieldRadius;
    SMinMax<std::uint32_t> JamRadius;
    std::uint8_t JammerBlips;
    SMinMax<std::uint32_t> SpoofRadius;
  };

  /**
   * Reflection type init for `RUnitBlueprintAir` (`sizeof = 0x90`).
   */
  struct RUnitBlueprintAir
  {
    /**
     * Initializes air-movement tuning, circling heuristics, and engagement
     * defaults for unit blueprints.
     */
    RUnitBlueprintAir();

    std::uint8_t CanFly;
    std::uint8_t Winged;
    std::uint8_t FlyInWater;
    float AutoLandTime;
    float MaxAirspeed;
    float MinAirspeed;
    float TurnSpeed;
    float CombatTurnSpeed;
    float StartTurnDistance;
    float TightTurnMultiplier;
    float SustainedTurnThreshold;
    float LiftFactor;
    float BankFactor;
    std::uint8_t BankForward;
    float KMove;
    float KMoveDamping;
    float KLift;
    float KLiftDamping;
    float KTurn;
    float KTurnDamping;
    float KRoll;
    float KRollDamping;
    float CirclingTurnMult;
    float CirclingRadiusChangeMinRatio;
    std::uint8_t CirclingDirChange;
    std::uint8_t HoverOverAttack;
    float RandomBreakOffDistanceMult;
    float EngageDistance;
    float BreakOffTrigger;
    float BreakOffDistance;
    std::uint8_t BreakOffIfNearNewTarget;
    float CirclingRadiusChangeMaxRatio;
    float CirclingRadiusVsAirMult;
    float CirclingElevationChangeRatio;
    float CirclingFlightChangeFrequency;
    float RandomMinChangeCombatStateTime;
    float RandomMaxChangeCombatStateTime;
    float TransportHoverHeight;
    float PredictAheadForBombDrop;
  };

  /**
   * Reflection type init for `RUnitBlueprintTransport` (`sizeof = 0x28`).
   */
  struct RUnitBlueprintTransport
  {
    std::int32_t TransportClass;
    std::int32_t ClassGenericUpTo;
    std::int32_t Class2AttachSize;
    std::int32_t Class3AttachSize;
    std::int32_t Class4AttachSize;
    std::int32_t ClassSAttachSize;
    std::uint8_t AirClass;
    std::int32_t StorageSlots;
    std::int32_t DockingSlots;
    float RepairRate;
  };

  /**
   * Reflection type init for `RUnitBlueprintDefenseShield` (`sizeof = 0x08`).
   */
  struct RUnitBlueprintDefenseShield
  {
    float ShieldSize;
    float RegenAssistMult;
  };

  /**
   * Reflection type init for `RUnitBlueprintDefense` (`sizeof = 0x40`).
   */
  struct RUnitBlueprintDefense
  {
    float RegenRate;
    float AirThreatLevel;
    float SurfaceThreatLevel;
    float SubThreatLevel;
    float MaxHealth;
    float Health;
    float EconomyThreatLevel;
    fa::string ArmorType;
    RUnitBlueprintDefenseShield Shield;
  };

  /**
   * Reflection type init for `RUnitBlueprintAI` (`sizeof = 0x74`).
   */
  struct RUnitBlueprintAI
  {
    /**
     * Initializes AI blueprint defaults for guard behavior, refueling, and
     * transport/beacon metadata.
     */
    RUnitBlueprintAI();

    /**
     * Destroys target-bone strings, releases heap-backed bone storage, and
     * resets beacon/guard formation names to their legacy empty-state layout.
     */
    ~RUnitBlueprintAI();

    std::uint8_t NeedUnpack;
    std::uint8_t InitialAutoMode;
    fa::string BeaconName;
    float GuardScanRadius;
    float GuardReturnRadius;
    float StagingPlatformScanRadius;
    std::uint8_t ShowAssistRangeOnSelect;
    fa::string GuardFormationName;
    fa::vector<fa::string> TargetBones;
    float RefuelingMultiplier;
    float RefuelingRepairAmount;
    float RepairConsumeEnergy;
    float RepairConsumeMass;
    std::uint8_t AutoSurfaceToAttack;
    float AttackAngle;
  };

  /**
   * Reflection type init for `RUnitBlueprintWeapon` (`sizeof = 0x184`).
   */
  struct RUnitBlueprintWeapon
  {
    /**
     * Reads the owning unit blueprint and the weapon index and hands back that weapon, owned by the blueprint. Inlined
     * into `SerConstructHelper<RUnitBlueprintWeapon>::Construct`.
     */
    static void MemberConstruct(
      scfa::ReadArchive& archive,
      int version,
      const scfa::RRef& ownerRef,
      scfa::SerConstructResult& result
    );

    /**
     * Saves the owning unit blueprint (unowned) and this weapon's index.
     */
    void MemberSaveConstructArgs(
      scfa::WriteArchive& archive,
      int version,
      const scfa::RRef& ownerRef,
      scfa::SerSaveConstructArgsResult& result
    );

    RUnitBlueprint* OwnerBlueprint;
    std::uint32_t WeaponIndex;
    fa::string Label;
    fa::string DisplayName;
    UnitWeaponRangeCategory RangeCategory;
    std::uint8_t DummyWeapon;
    std::uint8_t PrefersPrimaryWeaponTarget;
    std::uint8_t StopOnPrimaryWeaponBusy;
    std::uint8_t SlavedToBody;
    float SlavedToBodyArcRange;
    std::uint8_t AutoInitiateAttackCommand;
    float TargetCheckInterval;
    std::uint8_t AlwaysRecheckTarget;
    float MinRadius;
    float MaxRadius;
    float MaximumBeamLength;
    float EffectiveRadius;
    float MaxHeightDiff;
    float TrackingRadius;
    float HeadingArcCenter;
    float HeadingArcRange;
    float FiringTolerance;
    float FiringRandomness;
    float RequiresEnergy;
    float RequiresMass;
    float MuzzleVelocity;
    float MuzzleVelocityRandom;
    float MuzzleVelocityReduceDistance;
    std::uint8_t LeadTarget;
    float ProjectileLifetime;
    float ProjectileLifetimeUsesMultiplier;
    float Damage;
    float DamageRadius;
    fa::string DamageType;
    float RateOfFire;
    RResId ProjectileId;
    ERuleBPUnitWeaponBallisticArc BallisticArc;
    fa::string TargetRestrictOnlyAllow;
    fa::string TargetRestrictDisallow;
    std::uint8_t ManualFire;
    std::uint8_t NukeWeapon;
    std::uint8_t OverChargeWeapon;
    std::uint8_t NeedPrep;
    std::uint8_t CountedProjectile;
    std::int32_t MaxProjectileStorage;
    std::uint8_t IgnoresAlly;
    ERuleBPUnitWeaponTargetType TargetType;
    std::int32_t AttackGroundTries;
    std::uint8_t AimsStraightOnDisable;
    std::uint8_t Turreted;
    std::uint8_t YawOnlyOnTarget;
    std::uint8_t AboveWaterFireOnly;
    std::uint8_t BelowWaterFireOnly;
    std::uint8_t AboveWaterTargetsOnly;
    std::uint8_t BelowWaterTargetsOnly;
    std::uint8_t ReTargetOnMiss;
    std::uint8_t NeedToComputeBombDrop;
    float BombDropThreshold;
    std::uint8_t UseFiringSolutionInsteadOfAimBone;
    std::uint8_t IgnoreIfDisabled;
    std::uint8_t CannotAttackGround;
    fa::string UIMinRangeVisualId;
    fa::string UIMaxRangeVisualId;

    /**
     * Restores default weapon-blueprint runtime state, including canonical
     * range, ballistic, and damage-profile defaults.
     */
    RUnitBlueprintWeapon();

    /**
     * Copy-constructs one weapon blueprint lane, including all resource-id,
     * string, and scalar gameplay fields.
     */
    RUnitBlueprintWeapon(const RUnitBlueprintWeapon& other);

    /**
     * Releases owned string lanes in reverse declaration order.
     */
    ~RUnitBlueprintWeapon();

    /**
     * Stores runtime owner/index metadata after a weapon record is materialized.
     */
    void PostInit(RUnitBlueprint* ownerBlueprint, std::uint32_t weaponIndex) noexcept;

    /**
     * Returns muzzle velocity with optional gaussian jitter and
     * short-range attenuation against `MuzzleVelocityReduceDistance`.
     */
    float GetMuzzleVelocity(float targetDistance, CRandomStream* randomStream) const noexcept;
  };

  /**
   * Registers the `Weapons` section.
   */
  struct RUnitBlueprintWeapons
  {
    fa::vector<RUnitBlueprintWeapon> WeaponBlueprints;
    std::uint32_t UnresolvedFaTailWord; // FA-only; semantics unresolved
  };

  /**
   * Reflection type init for `RUnitBlueprintEconomy` (`sizeof = 0x80`).
   */
  struct RUnitBlueprintEconomy
  {
    /**
     * Seeds economy defaults, clears category-string vectors, and initializes
     * runtime category-cache inline storage using one rules-owner lane.
     */
    RUnitBlueprintEconomy(RRuleGameRules* rules = nullptr);

    /**
     * Releases dynamic category-cache words and restores inline storage lanes
     * before member vector destructors run.
     */
    ~RUnitBlueprintEconomy();

    float BuildRate;
    float BuildTime;
    float StorageEnergy;
    float StorageMass;
    std::uint8_t NaturalProducer;
    float SacrificeEnergyMult;
    float MaxBuildDistance;
    float BuildCostEnergy;
    float BuildCostMass;
    fa::vector<fa::string> BuildableCategories;
    fa::vector<fa::string> RebuildBonusIds;
    EntityCategorySet CategoryCache; // resolved BuildableCategories
    float InitialRallyX;
    float InitialRallyZ;
    std::uint8_t NeedToFaceTargetToBuild;
    float SacrificeMassMult;
  };

  /**
   * Reflection type init for `RUnitBlueprint` (`sizeof = 0x568`).
   */
  struct RUnitBlueprint : public REntityBlueprint
  {
    /**
     * Reads the owning rules and the blueprint id and hands back the rules' own `RUnitBlueprint` (owned by the rules,
     * so the archive may not delete it). Inlined into `SerConstructHelper<RUnitBlueprint>::Construct`.
     */
    static void MemberConstruct(
      scfa::ReadArchive& archive,
      int version,
      const scfa::RRef& ownerRef,
      scfa::SerConstructResult& result
    );

    /**
     * Saves the owning rules (unowned) and the blueprint id for
     * `MemberConstruct` to look the blueprint up by.
     */
    void MemberSaveConstructArgs(
      scfa::WriteArchive& archive,
      int version,
      const scfa::RRef& ownerRef,
      scfa::SerSaveConstructArgsResult& result
    );

    static scfa::RType* sPointerType;

    /**
     * The reflection descriptor cache for `RUnitBlueprint` itself. It has to be
     * declared here, and the sibling subclasses `RProjectileBlueprint` and
     * `RPropBlueprint` each declare their own too.
     *
     * Without it, every `RUnitBlueprint::sType` in the tree silently resolved
     * to `REntityBlueprint::sType` -- one slot shared by two different types.
     * Whichever lazy resolver ran first won, and the other then handed out the
     * wrong `RType`: `CachedRUnitBlueprintType` (ReadArchive.cpp) and
     * `RUnitBlueprint::StaticGetClass` both stamped the unit descriptor over
     * the entity-blueprint one that `CachedREntityBlueprintType` and
     * `REntityBlueprintTypeInfo`'s registration read back.
     */
    static scfa::RType* sType;

    RUnitBlueprintGeneral General;
    RUnitBlueprintPhysics Physics;
    RUnitBlueprintAir Air;
    RUnitBlueprintDefense Defense;
    RUnitBlueprintAI AI;
    RUnitBlueprintDisplay Display;
    RUnitBlueprintIntel Intel;
    RUnitBlueprintTransport Transport;
    RUnitBlueprintWeapons Weapons;
    RUnitBlueprintEconomy Economy;

    /**
     * Constructs unit-blueprint subsection lanes on top of `REntityBlueprint`, seeds gameplay defaults, and enables
     * life-bar rendering.
     */
    RUnitBlueprint(RRuleGameRules* owner, const RResId& resId);

    /**
     * Destroys unit-blueprint subsection lanes in reverse order, then
     * tears down the `REntityBlueprint` base.
     */
    ~RUnitBlueprint();

    /**
     * Runs base entity-blueprint initialization, computes derived unit physics,
     * applies air/display defaults, and post-initializes weapon records.
     */
    void OnInitBlueprint() override;

    /**
     * Parses each `Economy.BuildableCategories` expression and unions the
     * resulting category bits into the runtime economy restriction cache.
     */
    void AddEconomyRestrictions(RRuleGameRulesImpl* rules);

    /**
     * Lazily resolves and caches the reflection descriptor for
     * `RUnitBlueprint*`.
     */
    [[nodiscard]] static scfa::RType* GetPointerType();

    /**
     * Lazily resolves and caches the reflection descriptor for
     * `RUnitBlueprint`.
     */
    [[nodiscard]] static scfa::RType* StaticGetClass();

    /**
     * Returns the reflected runtime type descriptor for this
     * `RUnitBlueprint` instance.
     */
    [[nodiscard]] scfa::RType* GetClass() const override;

    /**
     * Packs `{this, GetClass()}` as a reflected object reference handle.
     */
    [[nodiscard]] scfa::RRef GetDerivedObjectRef() override;

    /**
     * Returns true when unit physics motion type is not `RULEUMT_None`.
     */
    [[nodiscard]] bool IsMobile() const override;

    /**
     * Returns `this` to mark the entity blueprint as a unit blueprint.
     */
    [[nodiscard]] const RUnitBlueprint* IsUnitBlueprint() const override;

    /**
     * Builds the grid-aligned footprint occupancy rectangle centered around
     * `position` using `mFootprint.{mSizeX,mSizeZ}` extents.
     */
    [[nodiscard]] scfa::Rect2i GetFootprintRect(const SCoordsVec2& position) const;

    /**
     * Builds world-space XZ skirt occupancy bounds around `position`, using explicit skirt offsets/sizes when present
     * and falling back to footprint extents otherwise.
     */
    [[nodiscard]] scfa::Rect2f GetSkirtRect(const SCoordsVec2& position) const;
  };

  /**
   * The engine's collision "mass" proxy for a unit: blueprint average density folded over the bounding-box volume.
   */
  [[nodiscard]] float BlueprintCollisionMass(const RUnitBlueprint& blueprint) noexcept;

  static_assert(static_cast<std::int32_t>(RULEUMT_None) == 0, "RULEUMT_None must be 0");
  static_assert(static_cast<std::int32_t>(RULEUMT_Special) == 9, "RULEUMT_Special must be 9");
  static_assert(static_cast<std::int32_t>(RULEUBR_None) == 0, "RULEUBR_None must be 0");
  static_assert(static_cast<std::int32_t>(RULEUBR_OnHydrocarbonDeposit) == 3, "RULEUBR_OnHydrocarbonDeposit must be 3");
  static_assert(static_cast<std::int32_t>(UWRC_Undefined) == 0, "UWRC_Undefined must be 0");
  static_assert(static_cast<std::int32_t>(UWRC_Countermeasure) == 5, "UWRC_Countermeasure must be 5");
  static_assert(static_cast<std::int32_t>(RULEUBA_None) == 0, "RULEUBA_None must be 0");
  static_assert(static_cast<std::int32_t>(RULEUBA_HighArc) == 2, "RULEUBA_HighArc must be 2");
  static_assert(static_cast<std::int32_t>(RULEWTT_Unit) == 0, "RULEWTT_Unit must be 0");
  static_assert(static_cast<std::int32_t>(RULEWTT_Prop) == 2, "RULEWTT_Prop must be 2");
} // namespace moho

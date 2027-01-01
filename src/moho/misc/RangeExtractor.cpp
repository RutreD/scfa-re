// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/misc/RangeExtractor.h"

#include <utility>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <string>

#include "legacy/containers/String.h"
#include "moho/collision/CounterIntelExtractor.h"
#include "moho/collision/IntelExtractor.h"
#include "moho/entity/UserEntity.h"
#include "moho/misc/CombinedMilitaryExtractor.h"
#include "moho/misc/CountermeasureExtractor.h"
#include "moho/misc/MiscellaneousExtractor.h"
#include "moho/misc/OmniExtractor.h"
#include "moho/misc/RadarExtractor.h"
#include "moho/misc/SonarExtractor.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/unit/core/UserUnit.h"
#include "moho/unit/core/WeaponExtractor.h"

namespace
{
  /**
   * The registry is `moho::sBlueprintExtractors`, a map of
   * `pair<const fa::string, RangeExtractor*>` -- a raw pointer, so the
   * `unique_ptr` this file used to hold was not a container substitution forced
   * by the value type, it was an invented ownership model.
   */
  using BlueprintExtractorRegistry = fa::map<fa::string, moho::RangeExtractor*>;

  [[nodiscard]] BlueprintExtractorRegistry& GetBlueprintExtractorRegistry()
  {
    static BlueprintExtractorRegistry registry;
    return registry;
  }

  bool gBlueprintExtractorsInitialized = false;

  void RegisterExtractor(
    BlueprintExtractorRegistry& registry,
    const char* const blueprintRangeName,
    moho::RangeExtractor* const extractor
  )
  {
    if (blueprintRangeName == nullptr || extractor == nullptr) {
      return;
    }

    registry[fa::string(blueprintRangeName)] = extractor;
  }

  [[nodiscard]] moho::RangeExtractor* CreateWeaponExtractor(
    const moho::UnitWeaponRangeCategory rangeCategory
  )
  {
    auto* const extractor = new moho::WeaponExtractor();
    extractor->mRangeCategory = std::to_underlying(rangeCategory);
    return extractor;
  }

  void PopulateBlueprintExtractors(
    BlueprintExtractorRegistry& registry
  )
  {
    RegisterExtractor(registry, "AllMilitary", new moho::CombinedMilitaryExtractor());
    RegisterExtractor(registry, "DirectFire", CreateWeaponExtractor(moho::UWRC_DirectFire));
    RegisterExtractor(registry, "IndirectFire", CreateWeaponExtractor(moho::UWRC_IndirectFire));
    RegisterExtractor(registry, "AntiAir", CreateWeaponExtractor(moho::UWRC_AntiAir));
    RegisterExtractor(registry, "AntiNavy", CreateWeaponExtractor(moho::UWRC_AntiNavy));
    RegisterExtractor(registry, "Defense", new moho::CountermeasureExtractor());
    RegisterExtractor(registry, "Miscellaneous", new moho::MiscellaneousExtractor());
    RegisterExtractor(registry, "AllIntel", new moho::IntelExtractor());
    RegisterExtractor(registry, "Radar", new moho::RadarExtractor());
    RegisterExtractor(registry, "Sonar", new moho::SonarExtractor());
    RegisterExtractor(registry, "Omni", new moho::OmniExtractor());
    RegisterExtractor(registry, "CounterIntel", new moho::CounterIntelExtractor());
  }
} // namespace

namespace moho
{
  RangeExtractor::~RangeExtractor() = default;

  float RangeExtractor::ResolvePositiveRadius(
    const float preferredRadius,
    const float fallbackRadius
  ) noexcept
  {
    return preferredRadius > 0.0f ? preferredRadius : fallbackRadius;
  }

  bool RangeExtractor::StoreRangeAtCenter(
    SRangeExtractionPayload* const outRange,
    const moho::math::Vector3f& center,
    const float outerRadius,
    const float innerRadius
  ) noexcept
  {
    if (!outRange || outerRadius <= 0.0f) {
      return false;
    }

    outRange->centerX = center.x;
    outRange->centerZ = center.z;
    outRange->innerRadius = innerRadius;
    outRange->outerRadius = outerRadius;
    return true;
  }

  bool RangeExtractor::StoreRangeAtEntity(
    SRangeExtractionPayload* const outRange,
    const UserEntity& userEntity,
    const float interpolationAlpha,
    const float outerRadius,
    const float innerRadius
  )
  {
    if (!outRange || outerRadius <= 0.0f) {
      return false;
    }

    const VTransform transform = userEntity.GetInterpolatedTransform(interpolationAlpha);
    outRange->centerX = transform.pos_.x;
    outRange->centerZ = transform.pos_.z;
    outRange->innerRadius = innerRadius;
    outRange->outerRadius = outerRadius;
    return true;
  }

  bool RangeExtractor::TryGetAssistOverlayRadius(
    const UserEntity* const userEntity,
    float* const outRadius
  ) noexcept
  {
    if (!userEntity || !outRadius) {
      return false;
    }

    const UserUnit* const userUnit = userEntity->IsUserUnit();
    if (userUnit == nullptr) {
      return false;
    }

    const RUnitBlueprint* const unitBlueprint = static_cast<const IUnit*>(userUnit)->GetBlueprint();
    if (unitBlueprint == nullptr) {
      return false;
    }

    // `CombinedMilitaryExtractor::Extract` builds the literal "OVERLAYMISC" and
    // asks the entity, not the blueprint, whether it is in that category; only
    // then does it read the radius.
    if (!userEntity->IsInCategory(fa::string("OVERLAYMISC"))) {
      return false;
    }

    const float radius =
      ResolvePositiveRadius(unitBlueprint->AI.StagingPlatformScanRadius, unitBlueprint->AI.GuardScanRadius);
    *outRadius = radius;
    return radius > 0.0f;
  }

  bool RangeExtractor::TryGetIntelRanges(
    const UserEntity* const userEntity,
    float* const outOmniRange,
    float* const outRadarRange,
    float* const outSonarRange
  )
  {
    if (!userEntity || !outOmniRange || !outRadarRange || !outSonarRange) {
      return false;
    }

    const UserUnit* const userUnit = userEntity->IsUserUnit();
    return userUnit && userUnit->GetIntelRanges(outOmniRange, outRadarRange, outSonarRange);
  }

  bool RangeExtractor::TryGetWeaponRangeByCategory(
    const UserEntity* const userEntity,
    const std::int32_t rangeCategoryFilter,
    float* const outInnerRadius,
    float* const outOuterRadius
  )
  {
    if (!userEntity || !outInnerRadius || !outOuterRadius) {
      return false;
    }

    const UserUnit* const userUnit = userEntity->IsUserUnit();
    return userUnit && userUnit->FindWeaponBy(rangeCategoryFilter, outInnerRadius, outOuterRadius);
  }

  /**
   * Rebuilds the global blueprint range-extractor registry and installs all known extractor instances by blueprint key.
   * `BlueprintExtractorRegistry` holds `std::unique_ptr<moho::RangeExtractor>` values.
   */
  void InitializeBlueprintExtractors()
  {
    BlueprintExtractorRegistry& registry = GetBlueprintExtractorRegistry();
    registry.clear();
    PopulateBlueprintExtractors(registry);
    gBlueprintExtractorsInitialized = true;
  }

  /**
   * Looks up a registered extractor by blueprint range key and returns
   * the associated instance, or `nullptr` when no mapping exists.
   */
  RangeExtractor* GetRangeExtractor(
    const fa::string& extractorName
  )
  {
    if (!gBlueprintExtractorsInitialized) {
      InitializeBlueprintExtractors();
    }

    if (!extractorName.basic_sanity()) {
      return nullptr;
    }

    BlueprintExtractorRegistry& registry = GetBlueprintExtractorRegistry();

    const auto foundEntry = registry.find(extractorName);
    if (foundEntry == registry.end()) {
      return nullptr;
    }

    return foundEntry->second;
  }
} // namespace moho

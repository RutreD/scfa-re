// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (dedicated-server plan WPL.4, WPR.11): the
// user Lua state's command functions that lived in
// CCommandLuaFunctionRegistrations.cpp (UserLuaInitSet: IssueCommand,
// IssueUnitCommand, IssueBlueprintCommand, IssueDockCommand, the build-queue
// counts, GetUnitCommandData, GetRolloverInfo, the selection and zoom
// functions, overlays, build templates, OpenURL, SetCursor) and the
// UI_ExpandCurrentSelection and UI_SelectByCategory console commands, moved
// unchanged. Listed right after that file; its bootstrap registers these forms
// in the order the original bootstraps did, so the user init set keeps its
// order.
#include "moho/sim/CCommandLuaFunctionRegistrations.h"
#include "moho/entity/UserEntityMeshBox.h"
#include "moho/sim/IdleUnitSelector.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

#include "scfa/core/containers/FastVector.h"
#include "scfa/core/reflection/Reflection.h"
#include "scfa/core/utils/Logging.h"
#include "legacy/algorithms/Sort.h"
#include "legacy/containers/Set.h"
#include "legacy/math/X87Math.h"
#include "lua/LuaTableIterator.h"
#include "moho/ai/CAiAttackerImpl.h"
#include "moho/ai/CAiFormationDBImpl.h"
#include "moho/ai/CAiTarget.h"
#include "moho/ai/IAiTransport.h"
#include "moho/ai/IAiBuilder.h"
#include "moho/app/AppRuntimeTypes.h"
#include "moho/app/AllowedUrl.h"
#include "moho/client/Localization.h"
#include "moho/command/SSTICommandIssueData.h"
#include "moho/sim/PlannedFactoryProxy.h"
#include "moho/console/CConCommand.h"
#include "moho/console/CConFunc.h"
#include "moho/sim/SOCellPos.h"
#include "scfa/core/containers/String.h"
#include "moho/entity/EntityCategoryReflection.h"
#include "moho/entity/UserEntity.h"
#include "moho/lua/CScrLuaBinder.h"
#include "moho/lua/CScrLuaInitForm.h"
#include "moho/lua/CScrLuaObjectFactory.h"
#include "moho/lua/SCR_Color.h"
#include "moho/math/Vector3f.h"
#include "moho/resource/blueprints/RUnitBlueprintCapabilityEnums.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/render/RCamManager.h"
#include "moho/render/RangeRenderer.h"
#include "moho/render/WRenViewport.h"
#include "moho/render/camera/CameraImpl.h"
#include "moho/script/CScriptEvent.h"
#include "moho/script/CScriptObject.h"
#include "moho/entity/Entity.h"
#include "moho/sim/CWldSession.h"
#include "moho/sim/RRuleGameRules.h"
#include "moho/sim/ISTIDriver.h"
#include "moho/sim/Sim.h"
#include "moho/sim/SimDriver.h"
#include "moho/unit/CUnitCommand.h"
#include "moho/unit/CUnitCommandQueue.h"
#include "moho/unit/core/IUnit.h"
#include "moho/unit/core/Unit.h"
#include "moho/unit/core/UserUnit.h"
#include "moho/sim/UserArmy.h"
#include "moho/misc/StatItem.h"
#include "moho/misc/WeakObject.h"
#include "moho/ui/IUIManager.h"
#include "moho/ui/UiRuntimeTypes.h"
#include "moho/mesh/Mesh.h"
#include "moho/sim/COGrid.h"
#include "moho/math/AxisAlignedBounds.h"
#include "moho/collision/CColPrimitiveBox3f.h"
#include "moho/math/Box3.h"

using namespace moho;

/**
 * Added in our engine implementation: helpers shared with the file these
 * functions came from.
 */
namespace
{
  /**
   * Per-tick economy value → per-second UI rate.
   */
  constexpr float kRolloverEconomyPerSecondToUiRate = 10.0f;
  /**
   * The rollover builders read the UI unit's own members: `mParams.mEntityId`,
   * `mVariableData.mHealth/mMaxHealth`, `mArmy`, the replicated `mUnitVarDat`
   * block (shield, work, silo counters, custom name, produced / spent /
   * maintenance pairs, focus / guarded / target-blip ids), and
   * `mIntelStateFlags` (0x10 = has unit data, 0x08 = health valid).
   */
  constexpr std::uint32_t kRolloverHasUnitDataFlag = 0x10u;
  constexpr std::uint32_t kRolloverHealthValidFlag = 0x08u;

  /**
   * Fills one rollover sub-table for a focused prop entity: blueprintId +
   * fractionComplete, or "unknown"/0.0 when the prop has no blueprint.
   */
  void BuildFocusPropRolloverInfo(
    LuaPlus::LuaObject& out,
    UserEntity* const prop,
    LuaPlus::LuaState* const state
  )
  {
    out.AssignNewTable(state, 0, 0);

    const REntityBlueprint* const blueprint = prop->mParams.mBlueprint;
    if (blueprint != nullptr) {
      out.SetString("blueprintId", blueprint->mBlueprintId.c_str());
      out.SetNumber("fractionComplete", prop->mVariableData.mFractionComplete);
    } else {
      out.SetString("blueprintId", "unknown");
      out.SetNumber("fractionComplete", 0.0f);
    }
  }
  /**
   * Fills one compact rollover sub-table for a focus / upgrade target unit: blueprintId + health/max when the target
   * blueprint is present and the unit data flags gate (mobile → 0x08, otherwise 0x10) is satisfied.
   */
  void BuildFocusUnitRolloverInfo(
    LuaPlus::LuaObject& out,
    UserUnit* const unit,
    LuaPlus::LuaState* const state
  )
  {
    out.AssignNewTable(state, 0, 0);

    IUnit* const bridge = GetIUnitBridge(unit);
    const RUnitBlueprint* const blueprint = bridge->GetBlueprint();

    bool hasBlueprintId = false;
    if (blueprint != nullptr) {
      const std::uint32_t requiredFlag = blueprint->IsMobile() ? kRolloverHealthValidFlag : kRolloverHasUnitDataFlag;
      hasBlueprintId = (unit->mIntelStateFlags & requiredFlag) != 0u;
    }

    if (!hasBlueprintId) {
      out.SetString("blueprintId", "unknown");
      return;
    }

    out.SetString("blueprintId", blueprint->mBlueprintId.c_str());
    out.SetNumber("health", unit->mVariableData.mHealth);
    out.SetNumber("maxHealth", unit->mVariableData.mMaxHealth);
  }
  /**
   * Fills one rollover-info Lua table with full stats for a live user unit: blueprint id, health/max, KILLS stat,
   * per-second economy, silo counters, fuel/shield/work ratios, the unit's own Lua object, entity id.
   */
  void BuildUserUnitRolloverInfo(
    LuaPlus::LuaObject& out,
    UserUnit* const unit,
    LuaPlus::LuaState* const state
  )
  {
    out.AssignNewTable(state, 0, 0);

    const SSTIUnitVariableData& unitData = unit->mUnitVarDat;
    if ((unit->mIntelStateFlags & kRolloverHasUnitDataFlag) != 0u) {
      IUnit* const bridge = GetIUnitBridge(unit);
      out.SetString("blueprintId", bridge->GetBlueprint()->mBlueprintId.c_str());

      if ((unit->mIntelStateFlags & kRolloverHealthValidFlag) != 0u) {
        out.SetNumber("health", unit->mVariableData.mHealth);
        out.SetNumber("maxHealth", unit->mVariableData.mMaxHealth);
      } else if (PlannedFactoryManager::IsPlannedProxyUnit(unit)) {
        // Added in our engine implementation (`ui_FactoryPreOrders`): a planned factory is not built, so it
        // has no health yet, but FAF's detailed unit view formats `health` and `maxHealth` for every unit
        // that comes with `userUnit`. The blueprint's maximum keeps the ratio the view draws a number.
        out.SetNumber("health", 0.0f);
        out.SetNumber("maxHealth", bridge->GetBlueprint()->Defense.MaxHealth);
      }

      if ((unit->mParams.mEntityId & 0xF0000000u) == 0x30000000u) {
        // Placeholder / being-placed entity: sentinel values.
        out.SetNumber("kills", 0.0f);
        out.SetInteger("energyConsumed", -1);
        out.SetInteger("massConsumed", -1);
        out.SetInteger("energyRequested", 0);
        out.SetInteger("massRequested", 0);
        out.SetInteger("energyProduced", -1);
        out.SetInteger("massProduced", -1);
        out.SetInteger("tacticalSiloBuildCount", 0);
        out.SetInteger("tacticalSiloStorageCount", 0);
        out.SetInteger("tacticalSiloMaxStorageCount", 0);
        out.SetInteger("nukeSiloBuildCount", 0);
        out.SetInteger("nukeSiloStorageCount", 0);
        out.SetInteger("nukeSiloMaxStorageCount", 0);
        out.SetInteger("fuelRatio", -1);
        out.SetInteger("shieldRatio", -1);
        out.SetInteger("workProgress", -1);
      } else {
        int killsDefault = 0;
        StatItem* const killsStat = bridge->GetStat("KILLS", killsDefault);
        out.SetNumber("kills", static_cast<float>(killsStat->GetInt(false)));

        out.SetNumber("energyConsumed", unitData.mResourcesSpent.ENERGY * kRolloverEconomyPerSecondToUiRate);
        out.SetNumber("massConsumed", unitData.mResourcesSpent.MASS * kRolloverEconomyPerSecondToUiRate);
        out.SetNumber("energyRequested", unitData.mMaintainenceCost.ENERGY * kRolloverEconomyPerSecondToUiRate);
        out.SetNumber("massRequested", unitData.mMaintainenceCost.MASS * kRolloverEconomyPerSecondToUiRate);
        out.SetNumber("energyProduced", unitData.mProduced.ENERGY * kRolloverEconomyPerSecondToUiRate);
        out.SetNumber("massProduced", unitData.mProduced.MASS * kRolloverEconomyPerSecondToUiRate);
        out.SetInteger("tacticalSiloBuildCount", unitData.mTacticalSiloBuildCount);
        out.SetInteger("tacticalSiloStorageCount", unitData.mTacticalSiloStorageCount);
        out.SetInteger("tacticalSiloMaxStorageCount", unitData.mTacticalSiloMaxStorageCount);
        out.SetInteger("nukeSiloBuildCount", unitData.mNukeSiloBuildCount);
        out.SetInteger("nukeSiloStorageCount", unitData.mNukeSiloStorageCount);
        out.SetInteger("nukeSiloMaxStorageCount", unitData.mNukeSiloMaxStorageCount);
        out.SetNumber("fuelRatio", unitData.mFuelRatio);
        out.SetNumber("shieldRatio", unitData.mShieldRatio);
        out.SetNumber("workProgress", unitData.mWorkProgress);

        const LuaPlus::LuaObject unitObject = bridge->GetLuaObject();
        out.SetObject("userUnit", unitObject);

        const fa::string entityIdText = scfa::STR_Printf("%d", unit->mParams.mEntityId);
        out.SetString("entityId", entityIdText.c_str());
      }

      out.SetInteger("armyIndex", static_cast<int>(unit->mArmy->mArmyIndex));
      const LuaPlus::LuaObject teamColor = SCR_EncodeColor(state, unit->mArmy->mVarDat.mPlayerColorBgra);
      out.SetObject("teamColor", teamColor);

      if (!unitData.mCustomName.empty()) {
        out.SetString("customName", unitData.mCustomName.c_str());
      }
    } else {
      out.SetString("blueprintId", "unknown");
      const LuaPlus::LuaObject teamColor = SCR_EncodeColor(state, unit->mArmy->mVarDat.mPlayerColorBgra);
      out.SetObject("teamColor", teamColor);
      out.SetInteger("armyIndex", static_cast<int>(unit->mArmy->mArmyIndex));
    }
  }
  struct DockCandidate
  {
    UserUnit* platform;
    float distSq;              // squared XZ distance to selection centroid
    std::int32_t freeCapacity; // available docking slots
  };
  constexpr std::uint32_t kDockRejectLayerSeabed = 2u; // LAYER_Seabed
  // Current-layer values that disqualify a platform from being a dock target:
  // an underwater platform (Sub or Seabed layer) cannot stage docked units.
  constexpr std::uint32_t kDockRejectLayerSub = 4u; // LAYER_Sub
  // Radius padding (world units) added to the nearest-platform distance when the
  // whole selection cannot dock at a single platform (binary literal 100.0f).
  constexpr float kMultiDockRadiusPadding = 100.0f;
  /**
   * RULEUCC_Dock command capability bit tested against UnitAttributes::commandCapsMask.
   */
  constexpr std::uint32_t kRuleUccDock = 0x400000u;

  /**
   * Core of `UI_ExpandCurrentSelection`. Collects every unit in the session's spatial DB, and for each one that is
   * alive, selectable, and not in the "WALL" category.
   */
  void ExpandCurrentSelection(
    moho::CWldSession* const session,
    const moho::CameraImpl* const camera
  )
  {
    if (camera == nullptr) {
      return;
    }

    scfa::fastvector<moho::UserEntity*> collected{};
    auto* const spatialDb = session->GetEntitySpatialDbStorage();
    (void)spatialDb->Collect(collected, moho::ENTITYTYPE_Unit);

    moho::WeakSet<moho::UserEntity> originalSelection(session->mSelection);
    moho::WeakSet<moho::UserEntity> expandedSelection(session->mSelection);

    const fa::string wallCategory("WALL");

    for (moho::UserEntity* const candidateEntity : collected) {
      moho::UserUnit* const candidate = candidateEntity->IsUserUnit();
      if (candidate == nullptr || candidate->IsDead() || !session->CanSelectUnit(candidate)) {
        continue;
      }
      if (candidate->IsInCategory(wallCategory)) {
        continue;
      }

      bool sharesBlueprintWithSelection = false;
      for (const moho::UserEntity* const selectedEntity : originalSelection) {
        if (selectedEntity->mParams.mBlueprint == candidate->mParams.mBlueprint) {
          sharesBlueprintWithSelection = true;
          break;
        }
      }

      if (sharesBlueprintWithSelection && !candidate->IsUnitState(moho::UNITSTATE_BeingUpgraded)) {
        (void)expandedSelection.Add(candidate);
      }
    }

    session->SetSelection(expandedSelection);
  }
  // ---- UISelectionByCategory support ----

  template <moho::CScrLuaInitForm* (*Target)()>
  [[nodiscard]] moho::CScrLuaInitForm* ForwardCommandLuaRegistrationThunk() noexcept
  {
    return Target();
  }
  constexpr const char* kConsoleStartupUIExpandCurrentSelectionDescription =
    "Expand selection to all units in view that is found in our current selection group";
  constexpr const char* kConsoleStartupUISelectByCategoryDescription = "Select a set of units by category";
  constexpr const char* kDecreaseBuildCountInQueueHelpText =
    "DecreaseBuildCountInQueue(queueIndex, count, [factory]) - the factory on show, or the given one (engine addition)";
  constexpr const char* kDecreaseBuildCountInQueueName = "DecreaseBuildCountInQueue";
  constexpr const char* kGetActiveBuildTemplateHelpText = "get active build template back to lua.";
  constexpr const char* kGetActiveBuildTemplateName = "GetActiveBuildTemplate";
  constexpr const char* kGetRolloverInfoHelpText =
    "rolloverInfo GetRolloverInfo([unit]) - the details of the unit under the mouse. Engine addition: with a unit of "
    "the "
    "player or an ally (of anyone for an observer), its details; nil for other units.";
  constexpr const char* kGetRolloverInfoName = "GetRolloverInfo";
  constexpr const char* kGetUnitCommandDataHelpText =
    "orders, buildableCategories, GetUnitCommandData(unitSet) -- given a set of units, gets the union of orders and "
    "unit categories (for determining builds)";
  constexpr const char* kGetUnitCommandDataName = "GetUnitCommandData";
  constexpr const char* kIncreaseBuildCountInQueueHelpText =
    "IncreaseBuildCountInQueue(queueIndex, count, [factory]) - the factory on show, or the given one (engine addition)";
  constexpr const char* kIncreaseBuildCountInQueueName = "IncreaseBuildCountInQueue";
  constexpr const char* kIssueBlueprintCommandHelpText =
    "IssueBlueprintCommand(command, blueprintid, count, clear = false)";
  constexpr const char* kIssueBlueprintCommandName = "IssueBlueprintCommand";
  constexpr const char* kIssueBlueprintCommandToUnitsHelpText =
    "IssueBlueprintCommandToUnits(units, command, blueprintId, count, clear = false) - IssueBlueprintCommand for these "
    "units of the player; the selection stays as it is. Engine addition.";
  constexpr const char* kGetUnitsByCategoryHelpText =
    "units GetUnitsByCategory(expression, onlyIdle = false, onlyInView = false) - the player's own units of a "
    "category, "
    "without selecting them; an empty table when there are none. Engine addition.";
  constexpr const char* kIssueCommandHelpText = "IssueCommand(command,[string],[clear])";
  constexpr const char* kIssueCommandName = "IssueCommand";
  constexpr const char* kIssueDockCommandHelpText = "IssueDockCommand(clear, [units]) - sends the selected aircraft, "
                                                    "or the given ones of the player (engine addition), "
                                                    "to repair";
  constexpr const char* kIssueDockCommandName = "IssueDockCommand";
  constexpr const char* kIssueUnitCommandHelpText = "IssueUnitCommand(unitList,command,[string],[clear])";
  constexpr const char* kIssueUnitCommandName = "IssueUnitCommand";
  constexpr const char* kIsTransportPreOrdersEnabledName = "IsTransportPreOrdersEnabled";
  constexpr const char* kIsTransportPreOrdersEnabledHelpText =
    "IsTransportPreOrdersEnabled() -> bool - returns whether transport cargo pre-orders and drop ghosts are enabled";
  constexpr const char* kOpenURLHelpText = "OpenURL(string) - open the default browser window to the specified URL";
  constexpr const char* kOpenURLName = "OpenURL";
  constexpr const char* kSetActiveBuildTemplateHelpText = "set this as an active build template.";
  constexpr const char* kSetActiveBuildTemplateName = "SetActiveBuildTemplate";
  constexpr const char* kSetCursorHelpText = "SetCursor(cursor)";
  constexpr const char* kSetCursorName = "SetCursor";
  constexpr const char* kSetOverlayFilterHelpText = "SetOverlayFilter()";
  constexpr const char* kSetOverlayFilterName = "SetOverlayFilter";
  constexpr const char* kUISelectAndZoomToHelpText = "UISelectAndZoomTo(userunit,[seconds])";
  constexpr const char* kUISelectAndZoomToName = "UISelectAndZoomTo";
  constexpr const char* kUISelectionByCategoryHelpText =
    "UISelectionByCategory(expression, addToCurSel, inViewFrustum, nearestToMouse, mustBeIdle) - selects units based "
    "on a category expression";
  constexpr const char* kUISelectionByCategoryName = "UISelectionByCategory";
  constexpr const char* kUIZoomToHelpText = "UIZoomTo(units,[seconds])";
  constexpr const char* kUIZoomToName = "UIZoomTo";
  /**
   * The units a player can select of a category (UISelectionByCategory): those of the player's army (every army's with
   * the cheat), in view and idle when asked.
   */
  [[nodiscard]] std::vector<moho::UserEntity*> GatherUnitsByCategory(
    moho::CWldSession& session,
    moho::CameraImpl* const camera,
    const char* const categoryExpr,
    const bool inViewFrustum,
    const bool mustBeIdle
  )
  {
    scfa::fastvector<moho::UserEntity*> gathered{};
    if (inViewFrustum && camera != nullptr) {
      for (const moho::WeakPtr<moho::UserEntity>& ref : *camera->GetArmyUnitsInFrustum()) {
        if (moho::UserEntity* const entity = ref.GetObjectPtr(); entity != nullptr) {
          gathered.push_back(entity);
        }
      }
    } else {
      auto* const spatialDb = session.GetEntitySpatialDbStorage();
      (void)spatialDb->Collect(gathered, moho::ENTITYTYPE_Unit);
    }

    const moho::EntityCategorySet parsedCategory = session.mRules->ParseEntityCategory(categoryExpr);
    const moho::UserArmy* const focusArmy = session.GetFocusArmy();
    std::vector<moho::UserEntity*> units;
    for (moho::UserEntity* const candidate : gathered) {
      moho::UserUnit* const unit = candidate->IsUserUnit();
      if (unit == nullptr) {
        continue;
      }

      // Selectable AND (owned by focus army OR cheat-select).
      if (!unit->IsSelectable()) {
        continue;
      }
      // Added in our engine implementation (`ui_FactoryPreOrders`): only a click selects a planned
      // factory, never a category (FAF's select-all and select-idle hotkeys would otherwise take it as an
      // idle factory).
      if (moho::PlannedFactoryManager::IsPlannedProxyUnit(unit)) {
        continue;
      }
      const bool ownedByFocusArmy = (focusArmy == candidate->mArmy);
      if (!ownedByFocusArmy && !(moho::UI_SelectAnything && session.IsCheatsEnabled)) {
        continue;
      }

      // Optional idle filter: not busy AND no queued commands.
      if (mustBeIdle) {
        if (unit->mUnitVarDat.mIsBusy) {
          continue;
        }
        if (moho::GetUserUnitManagerQueueSize(unit->mManager) != 0 || unit->HoldsOrders()) {
          continue;
        }
      }

      // Category test.
      const moho::IUnit* const iunit = moho::GetIUnitBridge(unit);
      if (!moho::EntityCategory::HasBlueprint(iunit->GetBlueprint(), &parsedCategory)) {
        continue;
      }
      units.push_back(candidate);
    }
    return units;
  }

  void SelectUnitsByCategory(
    moho::CWldSession* const session,
    moho::CameraImpl* const camera,
    const char* const categoryExpr,
    const bool addToSelection,
    const bool inViewFrustum,
    const bool nearestToMouse,
    const bool mustBeIdle,
    const bool doCameraTarget,
    const bool excludeEngineerCommand
  )
  {
    // Result set: start empty, optionally seed with the current selection
    // (`operator=`).
    moho::WeakSet<moho::UserEntity> resultSet;
    if (addToSelection) {
      resultSet = session->mSelection;
    }

    // ---- Per-candidate filter ----
    moho::UserEntity* nearestEntity = nullptr;
    float nearestDistance = scfa::pInf;

    for (moho::UserEntity* const candidate :
         GatherUnitsByCategory(*session, camera, categoryExpr, inViewFrustum, mustBeIdle)) {
      const moho::IUnit* const iunit = moho::GetIUnitBridge(candidate->IsUserUnit());

      // Optional engineer/command exclusion.
      if (excludeEngineerCommand) {
        const fa::string engineerCategory("ENGINEER");
        const fa::string commandCategory("COMMAND");
        if (candidate->IsInCategory(engineerCategory) || candidate->IsInCategory(commandCategory)) {
          continue;
        }
      }

      if (nearestToMouse) {
        // Keep only the single unit nearest the cursor world position.
        const moho::math::Vector3f& unitPos = iunit->GetPosition();
        const float dx = unitPos.x - session->mCursorInfo.mMouseWorldPos.x;
        const float dy = unitPos.y - session->mCursorInfo.mMouseWorldPos.y;
        const float dz = unitPos.z - session->mCursorInfo.mMouseWorldPos.z;
        const float distance = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (nearestDistance > distance) {
          nearestEntity = candidate;
          nearestDistance = distance;
        }
      } else if (!iunit->IsUnitState(moho::UNITSTATE_BeingUpgraded)) {
        // Add every passing unit (skip units mid-upgrade).
        (void)resultSet.Add(candidate);
      }
    }

    if (nearestToMouse && nearestEntity != nullptr) {
      (void)resultSet.Add(nearestEntity);
    }

    // ---- Optional camera framing of the result ----
    if (!resultSet.Empty() && doCameraTarget && camera != nullptr) {
      if (mustBeIdle) {
        moho::IdleUnitSelector::CycleCameraFocus(resultSet, camera);
      } else if (resultSet.Size() == 1) {
        camera->TargetEntityBox(*resultSet.begin(), 0.0f);
      } else {
        // Combined AABB over all selected entities, then frame it.
        moho::math::AxisAlignedBox3f combined = moho::Empty<moho::math::AxisAlignedBox3f>();
        for (moho::UserEntity* const entity : resultSet) {
          const moho::math::Box3f orientedBox(*SelectionEntityMeshBox(entity));
          moho::math::AxisAlignedBox3f entityBox{};
          entityBox = moho::AxisAlignedBoundsFromBox(orientedBox);

          if (entityBox.Min.x <= combined.Min.x) {
            combined.Min.x = entityBox.Min.x;
          }
          if (entityBox.Min.y <= combined.Min.y) {
            combined.Min.y = entityBox.Min.y;
          }
          if (entityBox.Min.z <= combined.Min.z) {
            combined.Min.z = entityBox.Min.z;
          }
          if (entityBox.Max.x > combined.Max.x) {
            combined.Max.x = entityBox.Max.x;
          }
          if (entityBox.Max.y > combined.Max.y) {
            combined.Max.y = entityBox.Max.y;
          }
          if (entityBox.Max.z > combined.Max.z) {
            combined.Max.z = entityBox.Max.z;
          }
        }

        camera->TargetBox(combined, 0.0f);
        camera->TargetNothing();
      }
    }

    session->SetSelection(resultSet);
  }
  [[nodiscard]] bool TryParseUnitCommandTypeLexical(
    const char* const lexicalCommandType,
    moho::EUnitCommandType& outCommandType
  )
  {
    if (lexicalCommandType == nullptr) {
      return false;
    }

    scfa::RRef commandTypeRef{};
    commandTypeRef = scfa::MakeRRef<moho::EUnitCommandType>(&outCommandType);
    return commandTypeRef.SetLexical(lexicalCommandType);
  }
  /**
   * `UI_ExpandCurrentSelection` console command. Resolves the world camera and dispatches `ExpandCurrentSelection`
   * above. Prints localized "no session" feedback when no session is active.
   */
  void UI_ExpandCurrentSelection(
    const fa::vector<fa::string>& args
  )
  {
    (void)args;

    moho::CWldSession* const session = moho::WLD_GetActiveSession();
    if (session == nullptr) {
      const fa::string noSessionText = moho::Loc(moho::USER_GetLuaState(), "<LOC _No_session>");
      moho::CON_Printf("%s", noSessionText.c_str());
      return;
    }

    moho::RCamManager* const cameraManager = moho::CAM_GetManager();
    moho::CameraImpl* const camera = cameraManager->GetCamera("WorldCamera");

    ExpandCurrentSelection(session, camera);
  }
  /**
   * std::vector_string* `UI_SelectByCategory [+add] [+nearest] [+idle] [+goto] [+excludeengineers] categoryExpression`.
   */
  void UI_SelectByCategory(
    const fa::vector<fa::string>& args
  )
  {
    moho::CWldSession* const session = moho::WLD_GetActiveSession();
    if (session == nullptr) {
      const fa::string noSessionText = moho::Loc(moho::USER_GetLuaState(), "<LOC _No_session>");
      moho::CON_Printf("%s", noSessionText.c_str());
      return;
    }

    if (args.size() < 2u) {
      moho::CON_Printf(
        "UI_SelectByCategory [+add] [+nearest] [+idle] [+goto] categoryExpression\n"
        "Select a set of units with the following parameters....\n"
        "+add : add to current selection\n"
        "+nearest : select only nearest unit matching category\n"
        "+idle : select only idle units\n"
        "+inview: select only units in the current view\n"
        "+goto: goto the unit if it's already selected\n"
        "categoryExpression uses the format CAT1 CAT2, CAT3 CAT4 where a space means intersection and a comma means "
        "union\n"
      );
      return;
    }

    bool addToSelection = false;
    bool inViewFrustum = false;
    bool nearestToMouse = false;
    bool mustBeIdle = false;
    bool doCameraTarget = false;
    bool excludeEngineerCommand = false;
    std::string categoryExpr;

    for (std::size_t index = 1u; index < args.size(); ++index) {
      const fa::string* const token = moho::ConCommandArg(args, index);
      if (token == nullptr) {
        continue;
      }

      const char* const tokenText = token->c_str();
      if (tokenText[0] == '+') {
        if (_stricmp(tokenText, "+add") == 0) {
          addToSelection = true;
        } else if (_stricmp(tokenText, "+nearest") == 0) {
          nearestToMouse = true;
        } else if (_stricmp(tokenText, "+idle") == 0) {
          mustBeIdle = true;
        } else if (_stricmp(tokenText, "+inview") == 0) {
          inViewFrustum = true;
        } else if (_stricmp(tokenText, "+goto") == 0) {
          doCameraTarget = true;
        } else if (_stricmp(tokenText, "+excludeengineers") == 0) {
          excludeEngineerCommand = true;
        } else {
          // Reading past the format string's %s would be undefined behavior
          // here.
          moho::CON_Printf("Unrecognized modifier %s", tokenText);
        }
        continue;
      }

      if (!categoryExpr.empty()) {
        categoryExpr.push_back(' ');
      }
      categoryExpr.append(tokenText);
    }

    moho::RCamManager* const cameraManager = moho::CAM_GetManager();
    moho::CameraImpl* const camera = cameraManager->GetCamera("WorldCamera");

    SelectUnitsByCategory(
      session,
      camera,
      categoryExpr.c_str(),
      addToSelection,
      inViewFrustum,
      nearestToMouse,
      mustBeIdle,
      doCameraTarget,
      excludeEngineerCommand
    );
  }
} // namespace

namespace moho
{
  /**
   * child wrappers call these deeper callback lanes.
   */
  int cfunc_UISelectionByCategoryL(LuaPlus::LuaState* state);

  int cfunc_UISelectAndZoomToL(LuaPlus::LuaState* state);

  int cfunc_UIZoomToL(LuaPlus::LuaState* state);

} // namespace moho

namespace
{
  moho::CConFunc gCConFunc_UI_ExpandCurrentSelection(
    "UI_ExpandCurrentSelection",
    kConsoleStartupUIExpandCurrentSelectionDescription,
    &UI_ExpandCurrentSelection
  );

  moho::CConFunc gCConFunc_UI_SelectByCategory(
    "UI_SelectByCategory",
    kConsoleStartupUISelectByCategoryDescription,
    &UI_SelectByCategory
  );

} // namespace

namespace moho
{
  int cfunc_IssueUnitCommandL(LuaPlus::LuaState* state);
  int cfunc_IsTransportPreOrdersEnabledL(LuaPlus::LuaState* state);

  int cfunc_IssueBlueprintCommandL(LuaPlus::LuaState* state);

  int cfunc_GetRolloverInfoL(LuaPlus::LuaState* state);

  int cfunc_SetOverlayFilterL(LuaPlus::LuaState* state);

  int cfunc_GetActiveBuildTemplateL(LuaPlus::LuaState* state);

  int cfunc_SetActiveBuildTemplateL(LuaPlus::LuaState* state);

  int cfunc_SetCursorL(LuaPlus::LuaState* state);

  int cfunc_DecreaseBuildCountInQueueL(LuaPlus::LuaState* state);

  int cfunc_IncreaseBuildCountInQueueL(LuaPlus::LuaState* state);

  int cfunc_GetUnitCommandDataL(LuaPlus::LuaState* state);

  int cfunc_IssueDockCommandL(LuaPlus::LuaState* state);

  int cfunc_IssueCommandL(LuaPlus::LuaState* state);

  /**
   * Startup thunk that forwards registration to
   * `func_UISelectionByCategory_LuaFuncDef`.
   */
  CScrLuaInitForm* register_UISelectionByCategory_LuaFuncDef()
  {
    return ForwardCommandLuaRegistrationThunk<&func_UISelectionByCategory_LuaFuncDef>();
  }

  /**
   * Startup thunk that forwards registration to
   * `func_UISelectAndZoomTo_LuaFuncDef`.
   */
  CScrLuaInitForm* register_UISelectAndZoomTo_LuaFuncDef()
  {
    return ForwardCommandLuaRegistrationThunk<&func_UISelectAndZoomTo_LuaFuncDef>();
  }

  /**
   * Startup thunk that forwards registration to `func_UIZoomTo_LuaFuncDef`.
   */
  CScrLuaInitForm* register_UIZoomTo_LuaFuncDef()
  {
    return ForwardCommandLuaRegistrationThunk<&func_UIZoomTo_LuaFuncDef>();
  }

  /**
   * Publishes global Lua binder `DecreaseBuildCountInQueue(queueIndex, count)`.
   */
  CScrLuaInitForm* func_DecreaseBuildCountInQueue_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_UserLuaInitSet(),
      kDecreaseBuildCountInQueueName,
      &moho::cfunc_DecreaseBuildCountInQueue,
      nullptr,
      "<global>",
      kDecreaseBuildCountInQueueHelpText
    );
    return &binder;
  }

  /**
   * Publishes global Lua binder `IncreaseBuildCountInQueue`. The published help
   * string reuses the Decrease text verbatim.
   */
  CScrLuaInitForm* func_IncreaseBuildCountInQueue_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_UserLuaInitSet(),
      kIncreaseBuildCountInQueueName,
      &moho::cfunc_IncreaseBuildCountInQueue,
      nullptr,
      "<global>",
      kIncreaseBuildCountInQueueHelpText
    );
    return &binder;
  }

  /**
   * Publishes global Lua binder `GetUnitCommandData(unitSet)`.
   */
  CScrLuaInitForm* func_GetUnitCommandData_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_UserLuaInitSet(),
      kGetUnitCommandDataName,
      &moho::cfunc_GetUnitCommandData,
      nullptr,
      "<global>",
      kGetUnitCommandDataHelpText
    );
    return &binder;
  }

  /**
   * Publishes global Lua binder `IssueDockCommand(clear)`.
   */
  CScrLuaInitForm* func_IssueDockCommand_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_UserLuaInitSet(),
      kIssueDockCommandName,
      &moho::cfunc_IssueDockCommand,
      nullptr,
      "<global>",
      kIssueDockCommandHelpText
    );
    return &binder;
  }

  /**
   * Publishes global Lua binder `IssueCommand(command,[string],[clear])`.
   */
  CScrLuaInitForm* func_IssueCommand_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_UserLuaInitSet(),
      kIssueCommandName,
      &moho::cfunc_IssueCommand,
      nullptr,
      "<global>",
      kIssueCommandHelpText
    );
    return &binder;
  }

  /**
   * Publishes global Lua binder `IssueUnitCommand(unitList,command,[string],[clear])`.
   */
  CScrLuaInitForm* func_IssueUnitCommand_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_UserLuaInitSet(),
      kIssueUnitCommandName,
      &moho::cfunc_IssueUnitCommand,
      nullptr,
      "<global>",
      kIssueUnitCommandHelpText
    );
    return &binder;
  }

  /**
   * Publishes global Lua binder
   * `IsTransportPreOrdersEnabled() -> bool`.
   */
  CScrLuaInitForm* func_IsTransportPreOrdersEnabled_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_UserLuaInitSet(),
      kIsTransportPreOrdersEnabledName,
      &moho::cfunc_IsTransportPreOrdersEnabled,
      nullptr,
      "<global>",
      kIsTransportPreOrdersEnabledHelpText
    );
    return &binder;
  }

  /**
   * Publishes global Lua binder
   * `IssueBlueprintCommand(command, blueprintid, count, clear = false)`.
   */
  CScrLuaInitForm* func_IssueBlueprintCommand_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_UserLuaInitSet(),
      kIssueBlueprintCommandName,
      &moho::cfunc_IssueBlueprintCommand,
      nullptr,
      "<global>",
      kIssueBlueprintCommandHelpText
    );
    return &binder;
  }

  /**
   * Publishes global Lua binder `GetRolloverInfo()`.
   */
  CScrLuaInitForm* func_GetRolloverInfo_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_UserLuaInitSet(),
      kGetRolloverInfoName,
      &moho::cfunc_GetRolloverInfo,
      nullptr,
      "<global>",
      kGetRolloverInfoHelpText
    );
    return &binder;
  }

  /**
   * Publishes global Lua binder
   * `UISelectionByCategory(expression, addToCurSel, inViewFrustum, nearestToMouse, mustBeIdle)`.
   */
  CScrLuaInitForm* func_UISelectionByCategory_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_UserLuaInitSet(),
      kUISelectionByCategoryName,
      &moho::cfunc_UISelectionByCategory,
      nullptr,
      "<global>",
      kUISelectionByCategoryHelpText
    );
    return &binder;
  }

  /**
   * Publishes global Lua binder `UISelectAndZoomTo(userunit,[seconds])`.
   */
  CScrLuaInitForm* func_UISelectAndZoomTo_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_UserLuaInitSet(),
      kUISelectAndZoomToName,
      &moho::cfunc_UISelectAndZoomTo,
      nullptr,
      "<global>",
      kUISelectAndZoomToHelpText
    );
    return &binder;
  }

  /**
   * Publishes global Lua binder `UIZoomTo(units,[seconds])`.
   */
  CScrLuaInitForm* func_UIZoomTo_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_UserLuaInitSet(), kUIZoomToName, &moho::cfunc_UIZoomTo, nullptr, "<global>", kUIZoomToHelpText
    );
    return &binder;
  }

  /**
   * Publishes global Lua binder `SetOverlayFilter()`.
   */
  CScrLuaInitForm* func_SetOverlayFilter_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_UserLuaInitSet(),
      kSetOverlayFilterName,
      &moho::cfunc_SetOverlayFilter,
      nullptr,
      "<global>",
      kSetOverlayFilterHelpText
    );
    return &binder;
  }

  /**
   * Publishes global Lua binder `GetActiveBuildTemplate()`.
   */
  CScrLuaInitForm* func_GetActiveBuildTemplate_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_UserLuaInitSet(),
      kGetActiveBuildTemplateName,
      &moho::cfunc_GetActiveBuildTemplate,
      nullptr,
      "<global>",
      kGetActiveBuildTemplateHelpText
    );
    return &binder;
  }

  /**
   * Publishes global Lua binder `SetActiveBuildTemplate()`.
   */
  CScrLuaInitForm* func_SetActiveBuildTemplate_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_UserLuaInitSet(),
      kSetActiveBuildTemplateName,
      &moho::cfunc_SetActiveBuildTemplate,
      nullptr,
      "<global>",
      kSetActiveBuildTemplateHelpText
    );
    return &binder;
  }

  /**
   * Publishes global Lua binder `OpenURL(string)`.
   */
  CScrLuaInitForm* func_OpenURL_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_UserLuaInitSet(), kOpenURLName, &moho::cfunc_OpenURL, nullptr, "<global>", kOpenURLHelpText
    );
    return &binder;
  }

  /**
   * Publishes global Lua binder `SetCursor(cursor)`.
   */
  CScrLuaInitForm* func_SetCursor_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_UserLuaInitSet(), kSetCursorName, &moho::cfunc_SetCursor, nullptr, "<global>", kSetCursorHelpText
    );
    return &binder;
  }

  /**
   * Parses one command lexical plus optional payload/clear flag and issues the
   * command to the current world-session selection.
   */
  int cfunc_IssueCommandL(
    LuaPlus::LuaState* const state
  )
  {
    if (state == nullptr || state->m_state == nullptr) {
      return 0;
    }

    lua_State* const rawState = state->m_state;
    const int argumentCount = lua_gettop(rawState);
    if (argumentCount < 1 || argumentCount > 3) {
      LuaPlus::LuaState::Error(
        state, "%s\n  accepts %d to %d arguments, but received %d", kIssueCommandHelpText, 1, 3, argumentCount
      );
    }

    CWldSession* const session = WLD_GetActiveSession();
    if (session == nullptr) {
      scfa::Warnf("IssueCommand called before a world session exists.");
      return 0;
    }

    const int focusArmy = session->FocusArmy;
    if (
      focusArmy < 0 || static_cast<std::size_t>(focusArmy) >= session->userArmies.size() ||
      session->userArmies[focusArmy] == nullptr
    ) {
      return 0;
    }

    const LuaPlus::LuaStackObject commandArg(state, 1);
    const char* const commandLexical = lua_tostring(rawState, 1);
    if (commandLexical == nullptr) {
      commandArg.TypeError("string");
      return 0;
    }

    EUnitCommandType commandType = EUnitCommandType::UNITCOMMAND_None;
    if (
      !TryParseUnitCommandTypeLexical(commandLexical, commandType) || commandType == EUnitCommandType::UNITCOMMAND_None
    ) {
      return 0;
    }

    // Silo build commands (BuildSiloTactical=5 / BuildSiloNuke=6) do NOT go
    // through the command-issue pipeline.
    if (
      commandType == EUnitCommandType::UNITCOMMAND_BuildSiloTactical ||
      commandType == EUnitCommandType::UNITCOMMAND_BuildSiloNuke
    ) {
      const char* const commandKey =
        (commandType == EUnitCommandType::UNITCOMMAND_BuildSiloTactical) ? "SiloBuildTactical" : "SiloBuildNuke";

      for (UserEntity* const selectedEntity : session->mSelection) {
        // sSimDriver global read fresh each iteration.
        if (ISTIDriver* const driver = WLD_GetDriver(); driver != nullptr) {
          driver->ProcessInfoPair(selectedEntity->mParams.mEntityId, commandKey, "add");
        }
      }
      return 0;
    }

    SSTICommandIssueData commandIssueData(commandType);
    if (argumentCount >= 2) {
      commandIssueData.mObject = LuaPlus::LuaStackObject(state, 2);
    }

    bool clearQueue = true;
    if (argumentCount == 3) {
      clearQueue = LuaPlus::LuaStackObject(state, 3).GetBoolean();
    }

    // Client-side issue path: forward the current world selection weak-set to
    // the CWldSession ISSUE_Command(WeakSet) overload, NOT the
    // sim-side Sim::IssueCommand(BVSet) shortcut.
    ISSUE_Command(session->mSelection, commandIssueData, clearQueue);
    return 0;
  }

  /**
   * The units in the list a script gave as `argument`; those of other armies than `army` are left out.
   */
  [[nodiscard]] WeakSet<UserEntity> ReadOwnUnits(
    LuaPlus::LuaState* const state,
    const int argument,
    const UserArmy* const army
  )
  {
    if (lua_type(state->m_state, argument) != LUA_TTABLE) {
      LuaPlus::LuaState::Error(state, "Argument %d must be a unit list", argument);
    }
    WeakSet<UserEntity> units;
    const LuaPlus::LuaObject unitList(LuaPlus::LuaStackObject(state, argument));
    for (LuaPlus::LuaTableIterator iter(unitList, 1); !iter.m_isDone; iter.Next()) {
      UserUnit* const unit = GetUserUnitOptional(iter.m_valueObj, state);
      if (unit != nullptr && unit->mArmy == army) {
        (void)units.Add(unit);
      }
    }
    return units;
  }

  /**
   * Added in our engine implementation: how many build orders an interface script asks for, at most ten thousand a
   * call. Each is a message to every player, and an endless count would never come back.
   */
  [[nodiscard]] int BuildOrdersToGive(
    LuaPlus::LuaState* const state,
    const int argument,
    const char* const name
  )
  {
    constexpr int kMostPerCall = 10'000;
    if (lua_type(state->m_state, argument) != LUA_TNUMBER) {
      LuaPlus::LuaStackObject(state, argument).TypeError("integer");
    }
    const int count = fa::TruncateToInt(lua_tonumber(state->m_state, argument));
    if (count > kMostPerCall) {
      LuaPlus::LuaState::Error(state, "Invalid count in %s; %d is too many", name, count);
    }
    return count;
  }

  /**
   * Orders `units` to build `blueprint` `repeatCount` times: factories, missile launchers, and everything else.
   */
  void IssueBlueprintOrders(
    WeakSet<UserEntity>& units,
    const EUnitCommandType commandType,
    REntityBlueprint& blueprint,
    const int repeatCount,
    const bool clearQueue
  )
  {
    // Silo builds bypass the command-issue pipeline (mirrors cfunc_IssueCommandL):
    // forward each selected entity id to the sync-driver as an "add" info-pair.
    if (
      commandType == EUnitCommandType::UNITCOMMAND_BuildSiloTactical ||
      commandType == EUnitCommandType::UNITCOMMAND_BuildSiloNuke
    ) {
      const char* const commandKey =
        (commandType == EUnitCommandType::UNITCOMMAND_BuildSiloTactical) ? "SiloBuildTactical" : "SiloBuildNuke";

      for (UserEntity* const selectedEntity : units) {
        if (ISTIDriver* const driver = WLD_GetDriver(); driver != nullptr) {
          driver->ProcessInfoPair(selectedEntity->mParams.mEntityId, commandKey, "add");
        }
      }
      return;
    }

    // BuildFactory: issue `count` commands per selected live FACTORY-category
    // unit. The blueprint travels in `mBlueprint`, exactly as it does for every
    // other command type.
    //
    // Both branches agree.
    if (commandType == EUnitCommandType::UNITCOMMAND_BuildFactory) {
      SSTICommandIssueData factoryCommand(EUnitCommandType::UNITCOMMAND_BuildFactory);
      factoryCommand.mBlueprint = static_cast<RUnitBlueprint*>(&blueprint);

      const fa::string factoryCategory("FACTORY");
      for (UserEntity* const selectedEntity : units) {
        UserUnit* const selectedUnit = selectedEntity->IsUserUnit();
        const moho::IUnit* const factoryUnit = moho::GetIUnitBridge(selectedUnit);
        if (
          selectedUnit != nullptr && factoryUnit != nullptr && !factoryUnit->IsDead() &&
          selectedEntity->IsInCategory(factoryCategory)
        ) {
          // Added in our engine implementation (`ui_FactoryPreOrders`): a planned factory keeps the
          // order for the factory.
          if (PlannedFactoryManager::IsPlannedProxyUnit(selectedUnit)) {
            auto* const proxy = PlannedFactoryManager::Get().FindByUserUnit(selectedUnit);
            if (proxy != nullptr && repeatCount > 0) {
              if (clearQueue) {
                proxy->ClearPreOrders();
              }
              proxy->AddPreOrder(blueprint.mBlueprintId.c_str(), repeatCount);
            }
            continue;
          }
          WeakSet<UserEntity> oneUnit;
          (void)oneUnit.Add(selectedEntity);
          for (int remaining = repeatCount; remaining > 0; --remaining) {
            ISSUE_Command(oneUnit, factoryCommand, clearQueue);
          }
        }
      }
      return;
    }

    // Every other command type: issue `count` copies to the whole selection.
    SSTICommandIssueData blueprintCommand(commandType);
    blueprintCommand.mBlueprint = static_cast<RUnitBlueprint*>(&blueprint);
    for (int remaining = repeatCount; remaining > 0; --remaining) {
      ISSUE_Command(units, blueprintCommand, clearQueue);
    }
  }

  /**
   * Parses a command lexical + a blueprint id + a repeat count (+ an optional clear-queue flag) and issues that many
   * blueprint-build commands to the current world selection.
   */
  int cfunc_IssueBlueprintCommandL(
    LuaPlus::LuaState* const state
  )
  {
    if (state == nullptr || state->m_state == nullptr) {
      return 0;
    }

    lua_State* const rawState = state->m_state;
    const int argumentCount = lua_gettop(rawState);
    if (argumentCount < 3 || argumentCount > 4) {
      LuaPlus::LuaState::Error(
        state, "%s\n  accepts %d to %d arguments, but received %d", kIssueBlueprintCommandHelpText, 3, 4, argumentCount
      );
    }

    CWldSession* const session = WLD_GetActiveSession();
    if (session == nullptr) {
      scfa::Warnf("IssueBlueprintCommand called before a world session exists.");
      return 0;
    }

    // Arg 1: command lexical -> EUnitCommandType (validated by the None gate below).
    const LuaPlus::LuaStackObject commandArg(state, 1);
    const char* const commandLexical = lua_tostring(rawState, 1);
    if (commandLexical == nullptr) {
      commandArg.TypeError("string");
      return 0;
    }
    EUnitCommandType commandType = EUnitCommandType::UNITCOMMAND_None;
    (void)TryParseUnitCommandTypeLexical(commandLexical, commandType);

    // Arg 2: blueprint id -> normalized filename -> resolved blueprint pointer.
    const LuaPlus::LuaStackObject blueprintArg(state, 2);
    const char* const blueprintLexical = lua_tostring(rawState, 2);
    if (blueprintLexical == nullptr) {
      blueprintArg.TypeError("string");
      return 0;
    }
    RResId blueprintResId{};
    scfa::STR_InitFilename(&blueprintResId.name, blueprintLexical);
    REntityBlueprint* const blueprint = session->mRules->GetEntityBlueprint(blueprintResId);

    // Arg 3: repeat count (integer).
    const int repeatCount = BuildOrdersToGive(state, 3, kIssueBlueprintCommandHelpText);

    // Arg 4 (optional): clear-queue flag; defaults to false when absent.
    bool clearQueue = false;
    if (argumentCount >= 4) {
      clearQueue = LuaPlus::LuaStackObject(state, 4).GetBoolean();
    }

    if (blueprint == nullptr || commandType == EUnitCommandType::UNITCOMMAND_None) {
      return 0;
    }

    IssueBlueprintOrders(session->mSelection, commandType, *blueprint, repeatCount, clearQueue);
    return 0;
  }

  /**
   * Added in our engine implementation: `IssueBlueprintCommand` for given units; the selection stays as it is. Units of
   * other armies are left out.
   */
  int cfunc_IssueBlueprintCommandToUnitsL(
    LuaPlus::LuaState* const state
  )
  {
    lua_State* const rawState = state->m_state;
    const int argumentCount = lua_gettop(rawState);
    if (argumentCount < 4 || argumentCount > 5) {
      LuaPlus::LuaState::Error(
        state,
        "%s\n  accepts %d to %d arguments, but received %d",
        kIssueBlueprintCommandToUnitsHelpText,
        4,
        5,
        argumentCount
      );
    }
    CWldSession* const session = WLD_GetActiveSession();
    const UserArmy* const focusArmy = session != nullptr ? session->GetFocusArmy() : nullptr;
    if (focusArmy == nullptr) {
      return 0;
    }
    const int repeatCount = BuildOrdersToGive(state, 4, kIssueBlueprintCommandToUnitsHelpText);
    WeakSet<UserEntity> units = ReadOwnUnits(state, 1, focusArmy);

    EUnitCommandType commandType = EUnitCommandType::UNITCOMMAND_None;
    (void)TryParseUnitCommandTypeLexical(LuaPlus::LuaStackObject(state, 2).GetString(), commandType);
    RResId blueprintId{};
    scfa::STR_InitFilename(&blueprintId.name, LuaPlus::LuaStackObject(state, 3).GetString());
    REntityBlueprint* const blueprint = session->mRules->GetEntityBlueprint(blueprintId);
    const bool clearQueue = argumentCount >= 5 && LuaPlus::LuaStackObject(state, 5).GetBoolean();
    if (blueprint != nullptr && commandType != EUnitCommandType::UNITCOMMAND_None && !units.Empty()) {
      IssueBlueprintOrders(units, commandType, *blueprint, repeatCount, clearQueue);
    }
    return 0;
  }

  int cfunc_IssueBlueprintCommandToUnits(
    lua_State* const luaContext
  )
  {
    return cfunc_IssueBlueprintCommandToUnitsL(moho::SCR_ResolveBindingState(luaContext));
  }

  CScrLuaInitForm* func_IssueBlueprintCommandToUnits_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_UserLuaInitSet(),
      "IssueBlueprintCommandToUnits",
      &cfunc_IssueBlueprintCommandToUnits,
      nullptr,
      "<global>",
      kIssueBlueprintCommandToUnitsHelpText
    );
    return &binder;
  }

  /**
   * Added in our engine implementation: the player's own units of a category, without selecting them: those a player
   * can select, only in view and only idle when asked, none while it is being upgraded.
   */
  int cfunc_GetUnitsByCategoryL(
    LuaPlus::LuaState* const state
  )
  {
    lua_State* const rawState = state->m_state;
    const int argumentCount = lua_gettop(rawState);
    if (argumentCount < 1 || argumentCount > 3) {
      LuaPlus::LuaState::Error(
        state, "%s\n  accepts %d to %d arguments, but received %d", kGetUnitsByCategoryHelpText, 1, 3, argumentCount
      );
    }
    const char* const expression = LuaPlus::LuaStackObject(state, 1).GetString();
    const bool onlyIdle = argumentCount >= 2 && LuaPlus::LuaStackObject(state, 2).GetBoolean();
    const bool onlyInView = argumentCount >= 3 && LuaPlus::LuaStackObject(state, 3).GetBoolean();

    LuaPlus::LuaObject result;
    result.AssignNewTable(state, 0, 0u);
    CWldSession* const session = WLD_GetActiveSession();
    const UserArmy* const focusArmy = session != nullptr ? session->GetFocusArmy() : nullptr;
    if (focusArmy != nullptr) {
      CameraImpl* const camera = CAM_GetManager()->GetCamera("WorldCamera");
      std::int32_t count = 0;
      for (UserEntity* const entity : GatherUnitsByCategory(*session, camera, expression, onlyInView, onlyIdle)) {
        if (entity->mArmy == focusArmy && !GetIUnitBridge(entity->IsUserUnit())->IsUnitState(UNITSTATE_BeingUpgraded)) {
          LuaPlus::LuaObject unitObject = GetIUnitBridge(entity->IsUserUnit())->GetLuaObject();
          result.SetObject(++count, unitObject);
        }
      }
    }
    result.PushStack(state);
    return 1;
  }

  int cfunc_GetUnitsByCategory(
    lua_State* const luaContext
  )
  {
    return cfunc_GetUnitsByCategoryL(moho::SCR_ResolveBindingState(luaContext));
  }

  CScrLuaInitForm* func_GetUnitsByCategory_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_UserLuaInitSet(),
      "GetUnitsByCategory",
      &cfunc_GetUnitsByCategory,
      nullptr,
      "<global>",
      kGetUnitsByCategoryHelpText
    );
    return &binder;
  }

  /**
   * Parses explicit user-unit list + command lexical with optional payload/clear
   * flag and issues the command to that explicit list.
   */
  int cfunc_IssueUnitCommandL(
    LuaPlus::LuaState* const state
  )
  {
    if (state == nullptr || state->m_state == nullptr) {
      return 0;
    }

    lua_State* const rawState = state->m_state;
    const int argumentCount = lua_gettop(rawState);
    if (argumentCount < 1 || argumentCount > 4) {
      LuaPlus::LuaState::Error(
        state, "%s\n  accepts %d to %d arguments, but received %d", kIssueUnitCommandHelpText, 1, 4, argumentCount
      );
    }

    CWldSession* const session = WLD_GetActiveSession();
    if (session == nullptr) {
      scfa::Warnf("IssueCommand called before a world session exists.");
      return 0;
    }

    const int focusArmy = session->FocusArmy;
    if (
      focusArmy < 0 || static_cast<std::size_t>(focusArmy) >= session->userArmies.size() ||
      session->userArmies[focusArmy] == nullptr
    ) {
      return 0;
    }

    if (lua_type(rawState, 1) != LUA_TTABLE) {
      LuaPlus::LuaState::Error(state, "First argument must be a unit list");
    }

    // Binary walks the explicit unit table with a LuaTableIterator and pushes every
    // decoded value unconditionally (no null filter) into a scfa::fastvector<UserUnit*>.
    scfa::fastvector<UserUnit*> units{};
    {
      LuaPlus::LuaObject unitListObject(LuaPlus::LuaStackObject(state, 1));
      for (LuaPlus::LuaTableIterator iter(unitListObject, 1); !iter.m_isDone; iter.Next()) {
        units.push_back(SCR_FromLua_UserUnit(iter.m_valueObj, state));
      }
    }

    const LuaPlus::LuaStackObject commandArg(state, 2);
    const char* const commandLexical = lua_tostring(rawState, 2);
    if (commandLexical == nullptr) {
      commandArg.TypeError("string");
      return 0;
    }

    EUnitCommandType commandType = EUnitCommandType::UNITCOMMAND_None;
    if (
      !TryParseUnitCommandTypeLexical(commandLexical, commandType) || commandType == EUnitCommandType::UNITCOMMAND_None
    ) {
      return 0;
    }

    SSTICommandIssueData commandIssueData(commandType);
    if (argumentCount >= 3) {
      commandIssueData.mObject = LuaPlus::LuaStackObject(state, 3);
    }

    bool clearQueue = true;
    if (argumentCount == 4) {
      clearQueue = LuaPlus::LuaStackObject(state, 4).GetBoolean();
    }

    // Binary passes the SSTICommandIssueData BY VALUE to the fastvector overload of
    // moho::ISSUE_Command — NOT via the sim BVSet path.
    ISSUE_Command(units, commandIssueData, clearQueue);
    return 0;
  }

  /**
   * Returns whether transport cargo pre-orders and drop ghosts are enabled.
   */
  int cfunc_IsTransportPreOrdersEnabledL(
    LuaPlus::LuaState* const state
  )
  {
    if (state == nullptr || state->m_state == nullptr) {
      return 0;
    }
    lua_pushboolean(state->m_state, ui_TransportPreOrders ? 1 : 0);
    return 1;
  }

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_IsTransportPreOrdersEnabledL`.
   */
  int cfunc_IsTransportPreOrdersEnabled(
    lua_State* const luaContext
  )
  {
    return cfunc_IsTransportPreOrdersEnabledL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_DecreaseBuildCountInQueueL`.
   */
  int cfunc_DecreaseBuildCountInQueue(
    lua_State* const luaContext
  )
  {
    return cfunc_DecreaseBuildCountInQueueL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_IncreaseBuildCountInQueueL`.
   */
  int cfunc_IncreaseBuildCountInQueue(
    lua_State* const luaContext
  )
  {
    return cfunc_IncreaseBuildCountInQueueL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Given a Lua table of user units, computes the intersection (across the selection) of the buildable-unit category
   * set and the union of command / toggle capability masks, and returns `(commandCaps, toggleCaps, category)`.
   */
  int cfunc_GetUnitCommandDataL(
    LuaPlus::LuaState* const state
  )
  {
    moho::SCR_ExpectExactArgs(state, 1, kGetUnitCommandDataHelpText);

    CWldSession* const session = WLD_GetActiveSession();
    if (session == nullptr) {
      scfa::Warnf("GetUnitCommands called before a world session exists.");
      return 0;
    }

    const LuaPlus::LuaObject unitTable(LuaPlus::LuaStackObject(state, 1));
    if (!unitTable.IsTable()) {
      LuaPlus::LuaState::Error(state, "Expected table of UserUnits but got %s.", unitTable.TypeName());
    }
    const int unitCount = unitTable.GetCount();

    std::uint32_t accCommandCaps = 0u;
    std::uint32_t accToggleCaps = 0u;
    bool haveAcc = false;

    // The category universe word is the owning rules object (see
    // `RUnitBlueprint`'s CategoryCache).
    EntityCategorySet accCategory{};
    accCategory.ResetToEmpty(EntityCategoryHelper{session->mRules});

    for (int i = 1; i <= unitCount; ++i) {
      EntityCategorySet perUnit{};
      perUnit.ResetToEmpty(EntityCategoryHelper{session->mRules});

      const LuaPlus::LuaObject unitObject = unitTable[i];
      UserUnit* const unit = GetUserUnitOptional(unitObject, state);
      if (unit != nullptr) {
        IUnit* const iunit = GetIUnitBridge(unit);
        UnitAttributes& attrs = iunit->GetAttributes();
        if (attrs.blueprint != nullptr) {
          const RUnitBlueprint* const bp = iunit->GetBlueprint();

          const EntityCategorySet* const economyCat = &bp->Economy.CategoryCache;
          const UserArmy* const army = unit->mArmy;
          const EntityCategorySet* const armyCat = &army->mVarDat.mCategoryFilterSet;
          const EntityCategorySet* const restrictionCat = &attrs.restrictionCategory;

          accCommandCaps |= attrs.commandCapsMask;
          accToggleCaps |= attrs.toggleCapsMask;

          EntityCategorySet intersect{};
          (void)EntityCategory::Mul(&intersect, economyCat, armyCat);

          EntityCategorySet buildable{};
          (void)EntityCategory::Sub(&buildable, &intersect, restrictionCat);

          (void)EntityCategory::Add(&perUnit, &buildable);

          fa::list<const RUnitBlueprint*> upgradeTargets;
          CollectUpgradeCommandTargetBlueprints(unit, upgradeTargets);
          for (const RUnitBlueprint* const targetBp : upgradeTargets) {
            const EntityCategorySet* const targetEconomyCat = &targetBp->Economy.CategoryCache;

            EntityCategorySet targetIntersect{};
            (void)EntityCategory::Mul(&targetIntersect, targetEconomyCat, armyCat);

            EntityCategorySet targetBuildable{};
            (void)EntityCategory::Sub(&targetBuildable, &targetIntersect, restrictionCat);

            // Because the loop overwrites `perUnit` every iteration, the
            // accumulated per-unit set becomes the LAST upgrade target's
            // buildable set; the `Add(&perUnit, &buildable)` result above is only
            // retained when the unit has no pending Upgrade commands.
            perUnit = targetBuildable;

            const char* const bpId = targetBp->mBlueprintId.c_str();
            if (bpId != nullptr) {
              const EntityCategorySet* const rulesCat = session->mRules->GetEntityCategory(bpId);
              perUnit.mBits.RemoveAllFrom(&rulesCat->mBits);
            }
          }
        }
      }

      if (haveAcc) {
        accCategory.mBits.IntersectWith(&perUnit.mBits);
      } else {
        accCategory = perUnit;
        haveAcc = true;
      }
    }

    LuaPlus::LuaObject commandCapsTable;
    commandCapsTable.AssignNewTable(state, 23, 0);
    int commandRow = 1;
    for (int b = 0; b < 23; ++b) {
      if (((1u << b) & accCommandCaps) != 0u) {
        moho::ERuleBPUnitCommandCaps cap = static_cast<moho::ERuleBPUnitCommandCaps>(1u << b);
        scfa::RRef capRef{};
        capRef = scfa::MakeRRef<moho::ERuleBPUnitCommandCaps>(&cap);
        const fa::string lexical = capRef.GetLexical();
        commandCapsTable.SetString(commandRow, lexical.c_str());
        ++commandRow;
      }
    }
    commandCapsTable.PushStack(state);

    LuaPlus::LuaObject toggleCapsTable;
    toggleCapsTable.AssignNewTable(state, 9, 0);
    int toggleRow = 1;
    for (int b = 0; b < 9; ++b) {
      if (((1u << b) & accToggleCaps) != 0u) {
        moho::ERuleBPUnitToggleCaps cap = static_cast<moho::ERuleBPUnitToggleCaps>(1u << b);
        scfa::RRef capRef{};
        capRef = scfa::MakeRRef<moho::ERuleBPUnitToggleCaps>(&cap);
        const fa::string lexical = capRef.GetLexical();
        toggleCapsTable.SetString(toggleRow, lexical.c_str());
        ++toggleRow;
      }
    }
    toggleCapsTable.PushStack(state);

    LuaPlus::LuaObject categoryObject;
    (void)func_NewEntityCategory(state, &categoryObject, &accCategory);
    categoryObject.PushStack(state);

    return 3;
  }

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_GetUnitCommandDataL`.
   */
  int cfunc_GetUnitCommandData(
    lua_State* const luaContext
  )
  {
    return cfunc_GetUnitCommandDataL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Implements the global Lua `IssueDockCommand(clear)`. Snapshots the current world selection, keeps only units with
   * the `RULEUCC_Dock` capability.
   */
  int cfunc_IssueDockCommandL(
    LuaPlus::LuaState* const state
  )
  {
    const int argumentCount = lua_gettop(state->m_state);
    if (argumentCount < 1 || argumentCount > 2) {
      LuaPlus::LuaState::Error(
        state, "%s\n  accepts %d to %d arguments, but received %d", kIssueDockCommandHelpText, 1, 2, argumentCount
      );
    }

    CWldSession* const session = WLD_GetActiveSession();
    if (session == nullptr) {
      scfa::Warnf("IssueCommand called before a world session exists.");
      return 0;
    }

    // Focus army must be valid (mFocusArmy >= 0 && mUserArmies[mFocusArmy] != null).
    if (session->GetFocusArmy() == nullptr) {
      return 0;
    }

    const bool clear = LuaPlus::LuaStackObject(state, 1).GetBoolean();

    // Snapshot the current selection (the copy constructor).
    // Changed in our engine implementation: or the given units.
    const bool unitsGiven = argumentCount == 2 && lua_type(state->m_state, 2) != LUA_TNIL;
    WeakSet<UserEntity> selectionSnapshot =
      unitsGiven ? ReadOwnUnits(state, 2, session->GetFocusArmy()) : WeakSet<UserEntity>(session->mSelection);

    // The dock-capable subset of the selection; docks are issued to this set.
    WeakSet<UserEntity> dockTargets;

    // XZ centroid accumulator over the dock-capable units, and their count.
    float centroidX = 0.0f;
    float centroidZ = 0.0f;
    float dockCapableCount = 0.0f;

    // --- Phase 1: collect dock-capable selected units + accumulate the centroid. ---
    {
      for (UserEntity* const entity : selectionSnapshot) {
        UserUnit* const unit = entity->IsUserUnit();
        if (unit != nullptr) {
          IUnit* const bridge = GetIUnitBridge(unit);
          if ((bridge->GetAttributes().commandCapsMask & kRuleUccDock) != 0u) {
            const UserCommandIssueHelper* const anchor = GetLastQueuedUserCommandAnchor(unit);
            if (clear || anchor == nullptr) {
              const moho::math::Vector3f& position = bridge->GetPosition();
              centroidX += position.x;
              centroidZ += position.z;
            } else {
              const moho::math::Vector3f anchorPos = ResolveLastQueuedCommandAnchorPosition(anchor);
              centroidX += anchorPos.x;
              centroidZ += anchorPos.z;
            }

            (void)dockTargets.Add(entity);
            dockCapableCount += 1.0f;
          }
        }
      }
    }

    if (dockCapableCount <= 0.0f) {
      return 0;
    }

    centroidX = (1.0f / dockCapableCount) * centroidX;
    centroidZ = centroidZ * (1.0f / dockCapableCount);

    // Voice-over gating flags: whether any focus-army staging platform was seen at
    // all, and whether any had free docking capacity.
    bool foundStagingPlatform = false;
    bool foundFreeStagingPlatform = false;

    // Staging-platform category snapshot (copy of the rules-cached set).
    EntityCategorySet stagingCategory(*session->mRules->GetEntityCategory("AIRSTAGINGPLATFORM"));

    // --- Phase 2: scan every session entity for viable air-staging platforms. ---
    std::vector<DockCandidate> candidates;
    {
      UserArmy* const focusArmy = session->GetFocusArmy();
      fa::vector<UserUnit*> sessionUnits;
      GetSessionUserUnits(session, sessionUnits);
      for (UserUnit* const platform : sessionUnits) {
        if (platform == nullptr) {
          continue;
        }
        if (platform->mArmy != focusArmy) {
          continue;
        }
        if (platform->IsBeingBuilt()) {
          continue;
        }

        IUnit* const platformBridge = GetIUnitBridge(platform);
        if (platformBridge->IsDead()) {
          continue;
        }

        const RUnitBlueprint* const blueprint = platformBridge->GetBlueprint();
        if (!EntityCategory::HasBlueprint(blueprint, &stagingCategory)) {
          continue;
        }

        foundStagingPlatform = true;

        const std::uint32_t layerMask = platform->mVariableData.mLayerMask;
        if (layerMask == kDockRejectLayerSub || layerMask == kDockRejectLayerSeabed) {
          continue;
        }
        if (!USERUNIT_IsDockTargetIdle(platform)) {
          continue;
        }

        const std::int32_t storageSlots = blueprint->Transport.StorageSlots;
        std::int32_t freeCapacity = blueprint->Transport.DockingSlots;
        if (storageSlots != 0) {
          const std::int32_t dockedCount = static_cast<std::int32_t>(platform->mVariableData.mAuxValueVector.Size());
          freeCapacity = storageSlots - dockedCount;
        }
        if (freeCapacity <= 0) {
          continue;
        }

        foundFreeStagingPlatform = true;

        const moho::math::Vector3f& platformPos = platformBridge->GetPosition();
        const float dx = platformPos.x - centroidX;
        const float dz = platformPos.z - centroidZ;
        const float distSq = (dz * dz) + (dx * dx);
        candidates.push_back(DockCandidate{platform, distSq, freeCapacity});
      }
    }

    // --- Phase 3: distance-sort candidates and assign dock commands. ---
    // The call inlines the `std::sort` entry and runs the MSVC8 introsort
    // driver for the 12-byte DockCandidate directly, seeding the recursion
    // budget with the element count, with the by-`distSq` predicate inlined
    // into every body. The instantiation is catalogued on
    // legacy/algorithms/Sort.h; platforms at equal distance only come out in
    // the original's order through that algorithm, not the modern `std::sort`.
    fa::sort(
      candidates.data(), candidates.data() + candidates.size(), [](const DockCandidate& a, const DockCandidate& b) {
      return a.distSq < b.distSq;
    }
    );

    if (!candidates.empty()) {
      const std::int32_t dockCapableSize = static_cast<std::int32_t>(dockTargets.Size());
      if (dockCapableSize <= candidates.front().freeCapacity) {
        // The nearest platform can hold the entire dock-capable set: one command.
        SSTICommandIssueData command(EUnitCommandType::UNITCOMMAND_Dock);
        command.mTarget.mEnt = candidates.front().platform->mParams.mEntityId;
        command.mTarget.mType = EAiTargetType::AITARGET_Entity;
        command.mTarget.mPos = moho::math::Vector3f{0.0f, 0.0f, 0.0f};
        ISSUE_Command(dockTargets, command, clear);
      } else {
        // Distribute the selection across nearby platforms by free-capacity share.
        // Gather platforms within (nearestDistance + 100)^2 and total their capacity.
        const float nearestDistance = std::sqrt(candidates.front().distSq);
        const float radiusSq =
          (nearestDistance + kMultiDockRadiusPadding) * (nearestDistance + kMultiDockRadiusPadding);

        std::int32_t totalFreeCapacity = 0;
        std::vector<DockCandidate> nearbyPlatforms;
        for (const DockCandidate& candidate : candidates) {
          if (radiusSq > candidate.distSq) {
            nearbyPlatforms.push_back(candidate);
            totalFreeCapacity += candidate.freeCapacity;
          }
        }

        // Order the chosen platforms by descending free capacity, so the
        // roomiest platform is filled first, then by ascending distance. The
        // predicate is inlined into the instantiation's `_Med3` and partition
        // as a signed `setg` on `freeCapacity` with a `comiss` `distSq`
        // tie-break; the instantiation is catalogued on
        // legacy/algorithms/Sort.h.
        fa::sort(
          nearbyPlatforms.data(),
          nearbyPlatforms.data() + nearbyPlatforms.size(),
          [](const DockCandidate& a, const DockCandidate& b) {
          if (a.freeCapacity != b.freeCapacity) {
            return a.freeCapacity > b.freeCapacity;
          }
          return a.distSq < b.distSq;
        }
        );

        // Per-platform quota scale = max(1, ceil(selectionSize / totalCapacity)).
        const float capacityRatio = static_cast<float>(dockCapableSize) / static_cast<float>(totalFreeCapacity);
        const float quotaScale = (capacityRatio > 1.0f) ? capacityRatio : 1.0f;

        // Walk the dock-capable set, filling each platform up to its scaled quota.
        WeakSet<UserEntity>& dockSet = dockTargets;
        for (const DockCandidate& platformSlot : nearbyPlatforms) {
          // Quota = round-to-nearest(freeCapacity * scale), rounding up on any
          // positive remainder above the rounded value (matches x87 frndint + adjust).
          const float quotaValue = static_cast<float>(platformSlot.freeCapacity) * quotaScale;
          const float roundedQuota = std::rint(quotaValue);
          std::int32_t quota = static_cast<std::int32_t>(roundedQuota);
          if (quotaValue > roundedQuota) {
            quota += 1;
          }

          // Build a fresh weak-set of up to `quota` units drawn from the dock set.
          WeakSet<UserEntity> quotaUnits;
          for (UserEntity* const unitEntity : dockSet) {
            if (static_cast<std::int32_t>(quotaUnits.Size()) >= quota) {
              break;
            }
            (void)quotaUnits.Add(unitEntity);
          }

          // If nothing could be assigned to this platform, stop distributing.
          if (quotaUnits.Empty()) {
            break;
          }

          SSTICommandIssueData command(EUnitCommandType::UNITCOMMAND_Dock);
          command.mTarget.mEnt = platformSlot.platform->mParams.mEntityId;
          command.mTarget.mType = EAiTargetType::AITARGET_Entity;
          command.mTarget.mPos = moho::math::Vector3f{0.0f, 0.0f, 0.0f};
          ISSUE_Command(quotaUnits, command, clear);
        }
      }
    }

    // --- Voice-over feedback on one representative selected entity. ---
    UserEntity* representative = nullptr;
    {
      const auto firstLive = selectionSnapshot.begin();
      representative = firstLive != selectionSnapshot.end() ? *firstLive : nullptr;
    }

    if (representative != nullptr) {
      UserUnit* const representativeUnit = representative->IsUserUnit();
      if (representativeUnit != nullptr) {
        const char* voiceOver = nullptr;
        if (!foundStagingPlatform) {
          voiceOver = "PlayNoStagingPlatformsVO";
        } else if (!foundFreeStagingPlatform) {
          voiceOver = "PlayBusyStagingPlatformsVO";
        }

        if (voiceOver != nullptr) {
          if (ISTIDriver* const driver = WLD_GetDriver(); driver != nullptr) {
            // The voice-over name is the key and "play" the value (as the last
            // argument). `Sim::ProcessInfoPair` matches on the key, so the
            // other way round the voice-over never plays.
            driver->ProcessInfoPair(representativeUnit->mParams.mEntityId, voiceOver, "play");
          }
        }
      }
    }

    return 0;
  }

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_IssueDockCommandL`.
   */
  int cfunc_IssueDockCommand(
    lua_State* const luaContext
  )
  {
    return cfunc_IssueDockCommandL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_IssueCommandL`.
   */
  int cfunc_IssueCommand(
    lua_State* const luaContext
  )
  {
    return cfunc_IssueCommandL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_IssueUnitCommandL`.
   */
  int cfunc_IssueUnitCommand(
    lua_State* const luaContext
  )
  {
    return cfunc_IssueUnitCommandL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_IssueBlueprintCommandL`.
   */
  int cfunc_IssueBlueprintCommand(
    lua_State* const luaContext
  )
  {
    return cfunc_IssueBlueprintCommandL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Builds the `GetRolloverInfo()` Lua table for the currently hovered unit: fills full unit stats, then resolves the
   * hovered unit's target-blip / focus / focus-prop / guarded targets into nested tables.
   */
  int cfunc_GetRolloverInfoL(
    LuaPlus::LuaState* const state
  )
  {
    const int argumentCount = lua_gettop(state->m_state);
    if (argumentCount > 1) {
      LuaPlus::LuaState::Error(
        state, "%s\n  expected at most %d args, but got %d", kGetRolloverInfoHelpText, 1, argumentCount
      );
    }

    CWldSession* const session = WLD_GetActiveSession();

    // Snapshot the hovered-unit weak slot and pin it with a transient guard node
    // linked into the entity's weak-owner chain.
    [[maybe_unused]] moho::WeakObject* hoverOwner = nullptr;
    UserEntity* hoveredEntity = nullptr;
    bool inWorld = false;
    if (session != nullptr) {
      const MouseInfo& cursor = session->GetCursorInfo();
      hoveredEntity = cursor.HoveredEntity();
      if (hoveredEntity != nullptr) {
        hoverOwner = static_cast<moho::WeakObject*>(hoveredEntity);
      }
      inWorld = cursor.mHitValid != 0;

      // Added in our engine implementation: a given unit in place of the one under the mouse, if it isn't an enemy's.
      if (argumentCount == 1 && lua_type(state->m_state, 1) != LUA_TNIL) {
        UserUnit* const given = GetUserUnitOptional(LuaPlus::LuaObject(LuaPlus::LuaStackObject(state, 1)), state);
        const UserArmy* const focusArmy = session->GetFocusArmy();
        const bool known = given != nullptr && given->mArmy != nullptr &&
          (focusArmy == nullptr || given->mArmy == focusArmy || focusArmy->IsAlly(given->mArmy->mArmyIndex));
        hoveredEntity = known ? given : nullptr;
        hoverOwner = hoveredEntity;
        inWorld = known;
      }
    }

    const WeakPtr<UserEntity> hoverGuard(hoveredEntity);

    LuaPlus::LuaObject result;

    UserUnit* hoveredUnit = nullptr;
    if (hoveredEntity != nullptr && inWorld) {
      hoveredUnit = hoveredEntity->IsUserUnit();
    }

    if (hoveredUnit == nullptr) {
      result.AssignNil(state);
    } else {
      BuildUserUnitRolloverInfo(result, hoveredUnit, state);

      const SSTIUnitVariableData& hoveredData = hoveredUnit->mUnitVarDat;

      if (UserEntity* const targetEntity = session->LookupEntityId(hoveredData.mTargetBlip); targetEntity != nullptr) {
        if (UserUnit* const targetUnit = targetEntity->IsUserUnit(); targetUnit != nullptr) {
          LuaPlus::LuaObject focusTable;
          BuildFocusUnitRolloverInfo(focusTable, targetUnit, state);
          result.SetObject("focus", focusTable);
        }
      } else if (
        UserEntity* const focusEntity = session->LookupEntityId(hoveredData.mFocusUnit); focusEntity != nullptr
      ) {
        if (UserUnit* const focusUnit = focusEntity->IsUserUnit(); focusUnit != nullptr) {
          LuaPlus::LuaObject focusTable;
          BuildUserUnitRolloverInfo(focusTable, focusUnit, state);
          // The upgrade/focus key is chosen from the HOVERED unit's state, not the focus unit's.
          IUnit* const hoveredBridge = GetIUnitBridge(hoveredUnit);
          if (hoveredBridge->IsUnitState(UNITSTATE_Upgrading)) {
            result.SetObject("focusUpgrade", focusTable);
          } else {
            result.SetObject("focus", focusTable);
          }
        } else if ((hoveredData.mFocusUnit & 0xF0000000u) == 0x20000000u) {
          LuaPlus::LuaObject propTable;
          BuildFocusPropRolloverInfo(propTable, focusEntity, state);
          result.SetObject("focusProp", propTable);
        }
      } else if (
        UserEntity* const guardedEntity = session->LookupEntityId(hoveredData.mGuardedUnit); guardedEntity != nullptr
      ) {
        if (UserUnit* const guardedUnit = guardedEntity->IsUserUnit(); guardedUnit != nullptr) {
          LuaPlus::LuaObject guardedTable;
          BuildUserUnitRolloverInfo(guardedTable, guardedUnit, state);
          result.SetObject("guarded", guardedTable);
        }
      }
    }

    result.PushStack(state);
    return 1;
  }

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_GetRolloverInfoL`.
   */
  int cfunc_GetRolloverInfo(
    lua_State* const luaContext
  )
  {
    return cfunc_GetRolloverInfoL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Lua worker for UISelectionByCategory(expression, addToCurSel, inViewFrustum, nearestToMouse, mustBeIdle).
   */
  int cfunc_UISelectionByCategoryL(
    LuaPlus::LuaState* const state
  )
  {
    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 5, kUISelectionByCategoryHelpText);

    CWldSession* const session = WLD_GetActiveSession();
    if (session == nullptr) {
      const fa::string noSessionText = Loc(USER_GetLuaState(), "<LOC _No_session>");
      CON_Printf("%s", noSessionText.c_str());
      return 0;
    }

    const char* const categoryExpr = lua_tostring(rawState, 1);
    if (categoryExpr == nullptr) {
      LuaPlus::LuaStackObject categoryArg(state, 1);
      LuaPlus::LuaStackObject::TypeError(&categoryArg, "string");
    }

    LuaPlus::LuaStackObject mustBeIdleArg(state, 5);
    const bool mustBeIdle = mustBeIdleArg.GetBoolean();
    LuaPlus::LuaStackObject nearestToMouseArg(state, 4);
    const bool nearestToMouse = nearestToMouseArg.GetBoolean();
    LuaPlus::LuaStackObject inViewFrustumArg(state, 3);
    const bool inViewFrustum = inViewFrustumArg.GetBoolean();
    LuaPlus::LuaStackObject addToSelectionArg(state, 2);
    const bool addToSelection = addToSelectionArg.GetBoolean();

    RCamManager* const cameraManager = CAM_GetManager();
    CameraImpl* const camera = cameraManager->GetCamera("WorldCamera");

    SelectUnitsByCategory(
      session,
      camera,
      categoryExpr,
      addToSelection,
      inViewFrustum,
      nearestToMouse,
      mustBeIdle,
      false, // doCameraTarget (no Lua arg)
      false  // excludeEngineerCommand (no Lua arg)
    );
    return 0;
  }

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_UISelectionByCategoryL`.
   */
  int cfunc_UISelectionByCategory(
    lua_State* const luaContext
  )
  {
    return cfunc_UISelectionByCategoryL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_UISelectAndZoomToL`.
   */
  int cfunc_UISelectAndZoomTo(
    lua_State* const luaContext
  )
  {
    return cfunc_UISelectAndZoomToL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Validates `UISelectAndZoomTo(userunit,[seconds])` from Lua. When the world session is live and a `WorldCamera`
   * exists, resolves the argument to a `UserUnit`, replaces the active selection with the single-entity set.
   */
  int cfunc_UISelectAndZoomToL(
    LuaPlus::LuaState* const state
  )
  {
    if (state == nullptr || state->m_state == nullptr) {
      return 0;
    }

    lua_State* const rawState = state->m_state;
    const int argumentCount = lua_gettop(rawState);
    if (argumentCount < 1 || argumentCount > 2) {
      LuaPlus::LuaState::Error(
        state, "%s\n  accepts %d to %d arguments, but received %d", kUISelectAndZoomToHelpText, 1, 2, argumentCount
      );
    }

    UserUnit* unit = nullptr;
    {
      const LuaPlus::LuaObject userUnitObject(LuaPlus::LuaStackObject(state, 1));
      unit = SCR_FromLua_UserUnit(userUnitObject, state);
    }

    CWldSession* const session = WLD_GetActiveSession();
    if (session == nullptr) {
      const fa::string noSessionText = Loc(USER_GetLuaState(), "<LOC _No_session>");
      CON_Printf("%s", noSessionText.c_str());
      return 0;
    }

    RCamManager* const cameraManager = CAM_GetManager();
    CameraImpl* const camera = (cameraManager != nullptr) ? cameraManager->GetCamera("WorldCamera") : nullptr;
    if (camera == nullptr) {
      CON_Printf("UISelectAndZoomTo: No world camera found.");
      return 0;
    }

    WeakSet<UserEntity> selection;
    (void)selection.Add(unit);

    session->SetSelection(selection);

    float seconds = 0.0f;
    if (lua_gettop(rawState) == 2) {
      const LuaPlus::LuaStackObject secondsArg(state, 2);
      seconds = static_cast<float>(secondsArg.GetNumber());
    }

    camera->TargetEntityBox(static_cast<UserEntity*>(unit), seconds);
    return 0;
  }

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_UIZoomToL`.
   */
  int cfunc_UIZoomTo(
    lua_State* const luaContext
  )
  {
    return cfunc_UIZoomToL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Implements `UIZoomTo(units,[seconds])`. Validates arg count (1..2). When the world session is live and a
   * `WorldCamera` exists, walks the Lua unit table, resolves each element via `GetUserUnitOptional`.
   */
  int cfunc_UIZoomToL(
    LuaPlus::LuaState* const state
  )
  {
    if (state == nullptr || state->m_state == nullptr) {
      return 0;
    }

    lua_State* const rawState = state->m_state;
    const int argumentCount = lua_gettop(rawState);
    if (argumentCount < 1 || argumentCount > 2) {
      LuaPlus::LuaState::Error(
        state, "%s\n  accepts %d to %d arguments, but received %d", kUIZoomToHelpText, 1, 2, argumentCount
      );
    }

    if (WLD_GetActiveSession() == nullptr) {
      const fa::string noSessionText = Loc(USER_GetLuaState(), "<LOC _No_session>");
      CON_Printf("%s", noSessionText.c_str());
      return 0;
    }

    RCamManager* const cameraManager = CAM_GetManager();
    CameraImpl* const camera = cameraManager->GetCamera("WorldCamera");
    if (camera == nullptr) {
      CON_Printf("UISelectAndZoomTo: No world camera found.");
      return 0;
    }

    const LuaPlus::LuaObject unitTable(LuaPlus::LuaStackObject(state, 1));
    if (!unitTable.IsTable() || unitTable.GetCount() <= 0) {
      return 0;
    }

    const float kPositiveInfinity = scfa::pInf;
    const float kNegativeInfinity = scfa::nInf;
    constexpr float kBoxMargin = 20.0f;

    float minX = kPositiveInfinity;
    float maxX = kNegativeInfinity;
    float minZ = kPositiveInfinity;
    float maxZ = kNegativeInfinity;
    float sumY = 0.0f;
    float count = 0.0f;

    const int unitCount = unitTable.GetCount();
    for (int unitIndex = 1; unitIndex <= unitCount; ++unitIndex) {
      const LuaPlus::LuaObject unitObject = unitTable[unitIndex];
      UserUnit* const unit = GetUserUnitOptional(unitObject, state);
      if (unit == nullptr) {
        continue;
      }

      const moho::math::Vector3f& position = GetIUnitBridge(unit)->GetPosition();
      minZ = std::min(minZ, position.z);
      maxZ = std::max(maxZ, position.z);
      minX = std::min(minX, position.x);
      maxX = std::max(maxX, position.x);
      sumY += position.y;
      count += 1.0f;
    }

    if (count <= 0.0f) {
      return 0;
    }

    const float averageY = sumY / count;
    const float spanX = maxX - minX;
    const float spanZ = maxZ - minZ;
    const float halfExtent = std::max(spanX, spanZ) * 0.5f;

    moho::math::AxisAlignedBox3f targetBox{};
    targetBox.Min.x = minX - kBoxMargin;
    targetBox.Min.y = (averageY - halfExtent) - kBoxMargin;
    targetBox.Min.z = minZ - kBoxMargin;
    targetBox.Max.x = maxX + kBoxMargin;
    targetBox.Max.y = (averageY + halfExtent) + kBoxMargin;
    targetBox.Max.z = maxZ + kBoxMargin;

    float seconds = 0.0f;
    if (lua_gettop(rawState) == 2) {
      const LuaPlus::LuaStackObject secondsArg(state, 2);
      seconds = static_cast<float>(secondsArg.GetNumber());
    }

    camera->TargetBox(targetBox, seconds);
    camera->TargetNothing();
    return 0;
  }

  /**
   * Parses one overlay profile payload `(name, category, buildColor, selectedColor, highlightedColor, innerRadius,
   * innerThickness, outerRadius, outerThickness)` and applies it to the active viewport range-render profile map.
   */
  int cfunc_SetOverlayFilterL(
    LuaPlus::LuaState* const state
  )
  {
    if (state == nullptr || state->m_state == nullptr) {
      return 0;
    }

    moho::SCR_ExpectExactArgs(state, 9, kSetOverlayFilterHelpText);

    if (moho::WLD_GetActiveSession() == nullptr || moho::ren_Viewport == nullptr) {
      return 0;
    }

    const LuaPlus::LuaObject highlightedColorObject(LuaPlus::LuaStackObject(state, 5));
    const LuaPlus::LuaObject selectedColorObject(LuaPlus::LuaStackObject(state, 4));
    const LuaPlus::LuaObject buildColorObject(LuaPlus::LuaStackObject(state, 3));

    LuaPlus::LuaStackObject profileNameArg(state, 1);
    const char* const profileName = lua_tostring(state->m_state, 1);
    if (profileName == nullptr) {
      profileNameArg.TypeError("string");
    }

    const auto requireFloatArg = [state](const int stackIndex) -> float {
      LuaPlus::LuaStackObject argument(state, stackIndex);
      if (lua_type(state->m_state, stackIndex) != LUA_TNUMBER) {
        argument.TypeError("number");
      }
      return static_cast<float>(lua_tonumber(state->m_state, stackIndex));
    };

    const moho::RangeRingRadiusParams innerRingParams{
      requireFloatArg(6),
      requireFloatArg(7),
    };
    const moho::RangeRingRadiusParams outerRingParams{
      requireFloatArg(8),
      requireFloatArg(9),
    };

    const LuaPlus::LuaObject categoryObject(LuaPlus::LuaStackObject(state, 2));
    moho::EntityCategorySet* const categoryFilter = moho::func_GetCObj_EntityCategory(categoryObject);

    const std::uint32_t highlightedColorPacked = moho::SCR_DecodeColor(state, highlightedColorObject);
    const std::uint32_t selectedColorPacked = moho::SCR_DecodeColor(state, selectedColorObject);
    const std::uint32_t buildColorPacked = moho::SCR_DecodeColor(state, buildColorObject);

    // The profile is applied to the active viewport's own range renderer.
    // Passing null here registered every overlay
    // profile into nothing, so `mRangeRenderer.mRangeProfiles` stayed empty and
    // no weapon-range ring was ever drawn.
    moho::ApplyRangeProfileFilterToRenderer(
      highlightedColorPacked,
      categoryFilter,
      &moho::ren_Viewport->mRangeRenderer,
      profileName,
      buildColorPacked,
      selectedColorPacked,
      innerRingParams,
      outerRingParams
    );

    return 0;
  }

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_SetOverlayFilterL`.
   */
  int cfunc_SetOverlayFilter(
    lua_State* const luaContext
  )
  {
    return cfunc_SetOverlayFilterL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Publishes the active world-session build-template payload as one Lua array
   * `{xSpan, zSpan, {bpId, buildOrder, x, z}...}`.
   */
  int cfunc_GetActiveBuildTemplateL(
    LuaPlus::LuaState* const state
  )
  {
    CWldSession* const session = moho::WLD_GetActiveSession();
    if (session == nullptr) {
      return 0;
    }

    LuaPlus::LuaObject resultTable;
    resultTable.AssignNewTable(state, 0, 0);

    float templateSpanZ = 0.0f;
    float templateSpanX = 0.0f;
    scfa::fastvector_n<SBuildTemplateInfo, 16> activeTemplate{};
    session->GetActiveBuildTemplate(&templateSpanZ, &templateSpanX, &activeTemplate);

    if (!activeTemplate.Empty()) {
      resultTable.SetNumber(1, templateSpanX);
      resultTable.SetNumber(2, templateSpanZ);

      std::int32_t nextResultIndex = 3;
      for (const SBuildTemplateInfo& entry : activeTemplate) {
        LuaPlus::LuaObject entryTable;
        entryTable.AssignNewTable(state, 0, 0);
        entryTable.SetString(1, entry.mBlueprintId.c_str());
        entryTable.SetInteger(2, entry.mBuildOrder);
        entryTable.SetNumber(3, entry.mPos.x);
        entryTable.SetNumber(4, entry.mPos.z);
        resultTable.SetObject(nextResultIndex, entryTable);
        ++nextResultIndex;
      }
    }

    resultTable.PushStack(state);

    // `activeTemplate` is a local `scfa::fastvector_n<SBuildTemplateInfo, 16>`;
    // its own destructor releases every entry's blueprint-id string and any
    // spilled heap storage at scope exit, not a hand-rolled release loop.
    return 1;
  }

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_GetActiveBuildTemplateL`.
   */
  int cfunc_GetActiveBuildTemplate(
    lua_State* const luaContext
  )
  {
    return cfunc_GetActiveBuildTemplateL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Parses one Lua build-template table `{xSpan, zSpan, {bpId, buildOrder, x, z}...}`, assembles the entries into a
   * build-template buffer.
   */
  int cfunc_SetActiveBuildTemplateL(
    LuaPlus::LuaState* const state
  )
  {
    moho::SCR_ExpectExactArgs(state, 1, kSetActiveBuildTemplateHelpText);

    CWldSession* const session = moho::WLD_GetActiveSession();
    if (session == nullptr) {
      return 0;
    }

    const LuaPlus::LuaObject buildTemplate(LuaPlus::LuaStackObject(state, 1));
    if (!buildTemplate.IsTable() || buildTemplate.GetCount() < 3) {
      scfa::Warnf("Build template error! Not a table, or too few members");
      return 0;
    }

    scfa::fastvector_n<SBuildTemplateInfo, 16> templates;

    const float templateSpanX = static_cast<float>(buildTemplate[1].GetNumber());
    const float templateSpanZ = static_cast<float>(buildTemplate[2].GetNumber());

    const int entryCount = buildTemplate.GetCount();
    for (int entryIndex = 3; entryIndex <= entryCount; ++entryIndex) {
      const LuaPlus::LuaObject entryObject = buildTemplate[entryIndex];
      if (!entryObject.IsTable() || entryObject.GetCount() < 4) {
        scfa::Warnf("Template info error! Not a table, or too few members");
        continue;
      }

      SBuildTemplateInfo info{};
      info.mBlueprintId = entryObject[1].GetString();
      info.mBuildOrder = entryObject[2].GetInteger();
      info.mPos.x = static_cast<float>(entryObject[3].GetNumber());
      info.mPos.z = static_cast<float>(entryObject[4].GetNumber());
      info.mPos.y = 0.0f;

      templates.PushBack(info);
    }

    if (!templates.Empty()) {
      session->SetActiveBuildTemplate(templates, templateSpanX, templateSpanZ);
    }

    // `templates` releases its entries and any spilled heap storage in its
    // own destructor at scope exit; no hand-rolled teardown needed here.
    return 0;
  }

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_SetActiveBuildTemplateL`.
   */
  int cfunc_SetActiveBuildTemplate(
    lua_State* const luaContext
  )
  {
    return cfunc_SetActiveBuildTemplateL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Validates a requested URL through wxURL, permits only configured protocol
   * names, and opens an allowed URL through the Windows shell.
   */
  int cfunc_OpenURLL(
    LuaPlus::LuaState* const state
  )
  {
    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 1, kOpenURLHelpText);

    const LuaPlus::LuaStackObject urlArgument(state, 1);
    const char* const urlText = lua_tostring(rawState, 1);
    if (urlText == nullptr) {
      urlArgument.TypeError("string");
    }

    const std::wstring wideUrl = scfa::STR_Utf8ToWide(urlText);
    OpenAllowedUrl(wideUrl);
    return 0;
  }

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_OpenURLL`.
   */
  int cfunc_OpenURL(
    lua_State* const luaContext
  )
  {
    return cfunc_OpenURLL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_SetCursorL`.
   */
  int cfunc_SetCursor(
    lua_State* const luaContext
  )
  {
    return cfunc_SetCursorL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Decodes one optional cursor userdata (or nil) and updates the global UI
   * manager cursor binding.
   */
  int cfunc_SetCursorL(
    LuaPlus::LuaState* const state
  )
  {
    if (state == nullptr || state->m_state == nullptr) {
      return 0;
    }

    moho::SCR_ExpectExactArgs(state, 1, kSetCursorHelpText);

    CMauiCursor* cursor = nullptr;
    if (lua_type(state->m_state, 1) != LUA_TNIL) {
      const LuaPlus::LuaObject cursorObject(LuaPlus::LuaStackObject(state, 1));
      cursor = SCR_FromLua_CMauiCursor(cursorObject, state);
    }

    if (IUIManager* const uiManager = UI_GetManager(); uiManager != nullptr) {
      uiManager->SetCursor(cursor);
    }

    return 0;
  }

} // namespace moho

namespace
{
  /**
   * Added in our engine implementation (dedicated-server plan WPL.4): drives this file's Lua
   * binder definitions, the calls CCommandLuaFunctionRegistrations.cpp's two bootstraps made
   * for them, in the same order (register_ thunks first, as there).
   */
  struct UserCommandLuaFuncDefBootstrap
  {
    UserCommandLuaFuncDefBootstrap()
    {
      (void)::moho::register_UISelectionByCategory_LuaFuncDef();
      (void)::moho::register_UISelectAndZoomTo_LuaFuncDef();
      (void)::moho::register_UIZoomTo_LuaFuncDef();
      (void)::moho::func_DecreaseBuildCountInQueue_LuaFuncDef();
      (void)::moho::func_IncreaseBuildCountInQueue_LuaFuncDef();
      (void)::moho::func_GetUnitCommandData_LuaFuncDef();
      (void)::moho::func_IssueDockCommand_LuaFuncDef();
      (void)::moho::func_IssueCommand_LuaFuncDef();
      (void)::moho::func_IssueUnitCommand_LuaFuncDef();
      (void)::moho::func_IsTransportPreOrdersEnabled_LuaFuncDef();
      (void)::moho::func_IssueBlueprintCommand_LuaFuncDef();
      (void)::moho::func_IssueBlueprintCommandToUnits_LuaFuncDef();
      (void)::moho::func_GetUnitsByCategory_LuaFuncDef();
      (void)::moho::func_GetRolloverInfo_LuaFuncDef();
      (void)::moho::func_UISelectionByCategory_LuaFuncDef();
      (void)::moho::func_UISelectAndZoomTo_LuaFuncDef();
      (void)::moho::func_UIZoomTo_LuaFuncDef();
      (void)::moho::func_SetOverlayFilter_LuaFuncDef();
      (void)::moho::func_GetActiveBuildTemplate_LuaFuncDef();
      (void)::moho::func_SetActiveBuildTemplate_LuaFuncDef();
      (void)::moho::func_OpenURL_LuaFuncDef();
      (void)::moho::func_SetCursor_LuaFuncDef();
    }
  };

  const UserCommandLuaFuncDefBootstrap gUserCommandLuaFuncDefBootstrap{};
} // namespace

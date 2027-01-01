// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ai/IAiCommandDispatchImpl.h"
#include "moho/sim/FafGameVersion.h"

#include <algorithm>
#include <cstdint>
#include <typeinfo>

#include "scfa/core/containers/ArchiveSerialization.h"
#include "scfa/core/containers/ReadArchive.h"
#include "scfa/core/containers/String.h"
#include "scfa/core/containers/WriteArchive.h"
#include "scfa/core/reflection/SerializationError.h"
#include "scfa/core/utils/Logging.h"
#include "moho/ai/CAiAttackerImpl.h"
#include "moho/ai/CAiFormationInstance.h"
#include "moho/ai/CAiSiloBuildImpl.h"
#include "moho/ai/CAiTarget.h"
#include "moho/ai/IAiTransport.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/console/CConCommand.h"
#include "moho/path/SNavGoal.h"
#include "moho/command/SSTICommandIssueData.h"
#include "moho/sim/Sim.h"
#include "moho/task/CTaskThread.h"
#include "moho/unit/CUnitCommand.h"
#include "moho/unit/CUnitCommandQueue.h"
#include "moho/unit/CUnitMotion.h"
#include "moho/unit/core/Unit.h"
#include "moho/unit/tasks/CUnitGetBuiltTask.h"
#include "moho/unit/tasks/CUnitCallAirStagingPlatform.h"
#include "moho/unit/tasks/CUnitCallLandTransport.h"
#include "moho/unit/tasks/CUnitCallTeleport.h"
#include "moho/unit/tasks/CUnitRefuel.h"

#include <cstring>

#include "moho/lua/SCR_ToLua.h"
#include "moho/resource/blueprints/RBlueprint.h"
#include "moho/entity/Entity.h"
#include "moho/sim/CArmyImpl.h"
#include "moho/sim/EAllianceTypeInfo.h"
#include "moho/sim/ReconBlip.h"
#include "moho/sim/SFootprint.h"
#include "moho/unit/tasks/CFactoryBuildTask.h"
#include "moho/unit/tasks/CUnitAssistMoveTask.h"
#include "moho/unit/tasks/CUnitAttackTargetTask.h"
#include "moho/unit/tasks/CUnitCallTransport.h"
#include "moho/unit/tasks/CUnitCaptureTask.h"
#include "moho/unit/tasks/CUnitCarrierLand.h"
#include "moho/unit/tasks/CUnitCarrierLaunch.h"
#include "moho/unit/tasks/CUnitCarrierRetrieve.h"
#include "moho/unit/tasks/CUnitFerryTask.h"
#include "moho/unit/tasks/CUnitFireAtTask.h"
#include "moho/unit/tasks/CUnitFormAndMoveTask.h"
#include "moho/unit/tasks/CUnitGuardTask.h"
#include "moho/unit/tasks/CUnitLoadUnits.h"
#include "moho/unit/tasks/CUnitMobileBuildTask.h"
#include "moho/unit/tasks/CUnitMoveTask.h"
#include "moho/unit/tasks/CUnitPatrolTask.h"
#include "moho/unit/tasks/CUnitPodAssist.h"
#include "moho/unit/tasks/CUnitReclaimTask.h"
#include "moho/unit/tasks/CUnitRepairTask.h"
#include "moho/unit/tasks/CUnitSacrificeTask.h"
#include "moho/unit/tasks/CUnitUnloadUnits.h"
#include "moho/unit/tasks/CUnitUpgradeTask.h"
#include "moho/unit/tasks/CUnitWaitForFerryTask.h"
#include "moho/script/CUnitScriptTask.h"
#include "scfa/core/reflection/Reflection.h"

using namespace moho;

namespace
{

  [[nodiscard]] scfa::RRef MakeDispatchObjectRef(
    IAiCommandDispatchImpl* const object
  )
  {
    scfa::RRef ref{};
    ref.mObj = object;
    ref.mType = scfa::RTypeOf<IAiCommandDispatchImpl>();
    return ref;
  }

  [[nodiscard]] CUnitCommandQueue* ReadCommandQueuePointer(
    scfa::ReadArchive* const archive,
    const scfa::RRef& ownerRef
  )
  {
    if (!archive) {
      return nullptr;
    }

    const scfa::TrackedPointerInfo& tracked = scfa::ReadRawPointer(archive, ownerRef);
    if (!tracked.object) {
      return nullptr;
    }

    scfa::RType* const expectedType = scfa::RTypeOf<CUnitCommandQueue>();
    if (!expectedType || !tracked.type) {
      return static_cast<CUnitCommandQueue*>(tracked.object);
    }

    scfa::RRef source{};
    source.mObj = tracked.object;
    source.mType = tracked.type;

    const scfa::RRef upcast = scfa::REF_UpcastPtr(source, expectedType);
    if (upcast.mObj) {
      return static_cast<CUnitCommandQueue*>(upcast.mObj);
    }

    const char* const expected = expectedType->GetName();
    const char* const actual = source.GetTypeName();
    const fa::string message = scfa::STR_Printf(
      "Archive read failure: expected a pointer to some object of type \"%s\", but found an object of type \"%s\" "
      "instead",
      expected ? expected : "CUnitCommandQueue",
      actual ? actual : "null"
    );
    throw scfa::SerializationError(message.c_str());
  }

  [[nodiscard]] scfa::RRef MakeCommandQueueRef(
    CUnitCommandQueue* const queue
  )
  {
    scfa::RRef out{};
    scfa::RType* const staticType = scfa::RTypeOf<CUnitCommandQueue>();
    out.mObj = nullptr;
    out.mType = staticType;
    if (!queue || !staticType) {
      out.mObj = queue;
      return out;
    }

    scfa::RType* dynamicType = staticType;
    try {
      dynamicType = scfa::LookupRType(typeid(*queue));
    } catch (...) {
      dynamicType = staticType;
    }

    std::int32_t baseOffset = 0;
    const bool isDerived = dynamicType != nullptr && dynamicType->IsDerivedFrom(staticType, &baseOffset);
    if (!isDerived) {
      out.mObj = queue;
      out.mType = dynamicType ? dynamicType : staticType;
      return out;
    }

    out.mObj = scfa::CompleteObject(queue, baseOffset);
    out.mType = dynamicType;
    return out;
  }

  [[nodiscard]] const char* BlueprintIdOrUnknown(
    const Unit* const unit
  ) noexcept
  {
    if (!unit) {
      return "<unknown>";
    }

    const RUnitBlueprint* const blueprint = unit->GetBlueprint();
    if (!blueprint) {
      return "<unknown>";
    }

    return blueprint->mBlueprintId.c_str();
  }

  /**
   * Resolves one target entity to `Unit*` and, when this dispatch unit has
   * transport AI state, applies that unit as teleport destination.
   */
  Entity* TrySetTransportTeleportDestinationFromTarget(
    IAiCommandDispatchImpl* const dispatch,
    CAiTarget* const target
  )
  {
    if (!dispatch || !dispatch->mUnit || !target) {
      return nullptr;
    }

    Entity* const targetEntity = target->GetEntity();
    Unit* const targetUnit = targetEntity ? targetEntity->IsUnit() : nullptr;
    if (!targetUnit) {
      return targetEntity;
    }

    IAiTransport* const transportAi = dispatch->mUnit->AiTransport;
    if (transportAi != nullptr) {
      transportAi->TranspotSetTeleportDest(targetUnit);
    }

    return targetEntity;
  }

  /**
   * Resolves current transport owner of this dispatch unit and asks that
   * transport to detach the unit when both lanes are valid.
   */
  int DetachDispatchUnitFromTransport(
    IAiCommandDispatchImpl* const dispatch
  )
  {
    if (!dispatch || !dispatch->mUnit) {
      return 0;
    }

    Unit* const unit = dispatch->mUnit;
    Unit* const transportOwner = unit->GetTransportedBy();
    if (!transportOwner) {
      return 0;
    }

    IAiTransport* const transportAi = transportOwner->AiTransport;
    if (!transportAi) {
      return 0;
    }

    return transportAi->TransportDetachUnit(unit) ? 1 : 0;
  }

  /**
   * Central command-head dispatcher. Keyed on the queued command's real EUnitCommandType, it spawns the matching unit
   * task (move / attack / build / transport / upgrade / ...) bound to this dispatch context.
   */
  void DispatchQueuedCommand(
    IAiCommandDispatchImpl* const dispatch,
    CUnitCommand* const command
  )
  {
    Unit* const unit = dispatch->mUnit;

    // An RTTI-checked cast (REF_UpcastPtr to RUnitBlueprint), null for anything
    // else. The command's blueprint is whatever the issuer named, and
    // `CDecoder` resolves ids through GetEntityBlueprint, which also finds prop
    // and projectile blueprints; the build arms test this result, so those
    // never reach the unit-only build code.
    const RUnitBlueprint* const unitBlueprint = dynamic_cast<const RUnitBlueprint*>(command->mConstDat.blueprint);

    switch (command->mVarDat.mCmdType) {
    case EUnitCommandType::UNITCOMMAND_Stop: {
      dispatch->Stop();
      return;
    }

    case EUnitCommandType::UNITCOMMAND_Move: {
      CUnitCommand::Move(unit, command);
      SOCellPos cell;
      const SNavGoal goal(*CUnitCommand::GetPosition(command, unit, &cell));
      (void)NewMoveTask(goal, dispatch, 0, nullptr, 0);
      return;
    }

    case EUnitCommandType::UNITCOMMAND_Dive: {
      const ELayer layer = unit->mVarDat.mLayerMask;
      const SFootprint& footprint = unit->GetFootprint();
      const SOCellPos cell = footprint.ToCellPos(unit->GetPosition());
      SNavGoal goal(cell);
      goal.mLayer = (layer == LAYER_Sub) ? LAYER_Water : LAYER_Sub;
      dispatch->SetNewTargetLayer(goal);
      return;
    }

    case EUnitCommandType::UNITCOMMAND_FormMove: {
      CUnitCommand::Move(unit, command);
      if (CAiFormationInstance* const formation = CUnitCommand::InFormation(unit, command)) {
        SOCellPos cell;
        const SNavGoal goal(*CUnitCommand::GetPosition(command, unit, &cell));
        CUnitFormAndMoveTask::Create(formation, dispatch);
      } else {
        SOCellPos cell;
        const SNavGoal goal(*CUnitCommand::GetPosition(command, unit, &cell));
        (void)NewMoveTask(goal, dispatch, 0, nullptr, 0);
      }
      return;
    }

    case EUnitCommandType::UNITCOMMAND_BuildFactory: {
      if (unitBlueprint) {
        const LuaPlus::LuaObject blueprintLua = unitBlueprint->GetLuaBlueprint(dispatch->mSim->mLuaState);
        if (unit->RunScriptBool("CheckBuildRestriction", blueprintLua)) {
          (void)CFactoryBuildTask::Create(dispatch, unitBlueprint, command, nullptr);
        }
      }
      return;
    }

    case EUnitCommandType::UNITCOMMAND_BuildMobile: {
      if (unitBlueprint) {
        if (unit->CanBuild(unitBlueprint)) {
          const LuaPlus::LuaObject blueprintLua = unitBlueprint->GetLuaBlueprint(dispatch->mSim->mLuaState);
          if (unit->RunScriptBool("CheckBuildRestriction", blueprintLua)) {
            const moho::math::Vector3f buildDirection = command->mVarDat.mTarget2.mPos;
            const moho::math::Quaternionf buildOrientation = command->mConstDat.origin;
            const moho::math::Vector3f buildPosition = command->mTarget.GetTargetPosGun(false);
            (void)CUnitMobileBuildTask::Create(
              dispatch, unitBlueprint, buildPosition, buildOrientation, buildDirection
            );
          }
        }
      }
      return;
    }

    case EUnitCommandType::UNITCOMMAND_BuildAssist: {
      scfa::Logf("UNITCOMMAND_BuildAssist isn't supported");
      return;
    }

    case EUnitCommandType::UNITCOMMAND_Attack: {
      CUnitCommand::Move(unit, command);
      CAiFormationInstance* const formation = CUnitCommand::InFormation(unit, command);
      CAttackTargetTask::CreateRespectFormation(dispatch, &command->mTarget, formation, false);
      return;
    }

    case EUnitCommandType::UNITCOMMAND_FormAttack: {
      CUnitCommand::Move(unit, command);
      CAiFormationInstance* const formation = CUnitCommand::InFormation(unit, command);
      CAttackTargetTask::Create(dispatch, &command->mTarget, formation);
      return;
    }

    case EUnitCommandType::UNITCOMMAND_Nuke: {
      (void)CUnitFireAtTask::Create(dispatch, &command->mTarget, 1);
      return;
    }

    case EUnitCommandType::UNITCOMMAND_Tactical: {
      (void)CUnitFireAtTask::Create(dispatch, &command->mTarget, 0);
      return;
    }

    case EUnitCommandType::UNITCOMMAND_Teleport: {
      // Added in our engine implementation: a player's teleport needs the ability and a place in the playable area. A
      // script's (its id has the high bit) goes on as ever.
      if (command->mConstDat.cmd >= 0 && SCFA_IsSimFixActive(EScfaSimFix::UnitRuleFixes)) {
        const bool able = (std::as_const(*unit).GetAttributes().commandCapsMask & RULEUCC_Teleport) != 0u;
        const moho::math::Vector3f place = command->mTarget.GetTargetPosGun(false);
        if (!able || !unit->SimulationRef->mMapData->IsWithin(place, 0.0f, unit->ArmyRef->UseWholeMap())) {
          return;
        }
      }
      CUnitTeleportTask::Create(&command->mTarget, dispatch, unit, &unit->GetTransform());
      return;
    }

    case EUnitCommandType::UNITCOMMAND_Guard: {
      if (command->mTarget.HasTarget()) {
        if (command->mTarget.GetEntity() == nullptr) {
          CUnitCommand::Move(unit, command);
        }
        CUnitGuardTask::Create(dispatch, &command->mTarget);
      } else {
        dispatch->Stop();
      }
      return;
    }

    case EUnitCommandType::UNITCOMMAND_Patrol: {
      SOCellPos cell;
      const SNavGoal goal(*CUnitCommand::GetPosition(command, unit, &cell));
      CUnitPatrolTask::Create(dispatch, &goal, false);
      return;
    }

    case EUnitCommandType::UNITCOMMAND_Ferry: {
      CUnitFerryTask::CreateFromDispatch(dispatch, unit->GetPosition());
      return;
    }

    case EUnitCommandType::UNITCOMMAND_FormPatrol:
    case EUnitCommandType::UNITCOMMAND_FormAggressiveMove: {
      CUnitCommand::Move(unit, command);
      SOCellPos cell;
      const SNavGoal goal(*CUnitCommand::GetPosition(command, unit, &cell));
      // The formation itself is bound through the `_0` overload, never folded
      // into the plain overload's bool. With no bound formation the patrol task
      // ended on its own arrival test instead of waiting on the formation.
      CAiFormationInstance* const formation = CUnitCommand::InFormation(unit, command);
      CUnitPatrolTask::CreateWithFormation(dispatch, &goal, formation);
      return;
    }

    case EUnitCommandType::UNITCOMMAND_Reclaim: {
      IssueReclaimTask(dispatch, command->mTarget);
      return;
    }

    case EUnitCommandType::UNITCOMMAND_Repair: {
      Entity* const focus = CUnitCommand::GetFocus(command);
      if (!focus) {
        return;
      }
      Unit* creator = nullptr;
      if (Unit* const focusUnit = focus->IsUnit()) {
        creator = focusUnit;
      } else if (ReconBlip* const blip = focus->IsReconBlip()) {
        creator = blip->GetCreator();
      } else {
        return;
      }
      if (creator) {
        CUnitRepairTask::Allocate(dispatch, creator, false);
      }
      return;
    }

    case EUnitCommandType::UNITCOMMAND_Capture: {
      CUnitCaptureTask::Create(dispatch, &command->mTarget);
      return;
    }

    // Shared body with Capture/SpecialAction: the transport gather.
    case EUnitCommandType::UNITCOMMAND_TransportLoadUnits:
    case EUnitCommandType::UNITCOMMAND_Dock: {
      Unit* const target = CUnitCommand::GetTarget(command);

      // A ferry beacon always routes here, and so does any FACTORY target that
      // is *neither* an air-staging platform nor a teleporter -- falling past both
      // `IsInCategory` probes is what reaches this arm. The
      // two exclusions are not an extra way in, they are the way out:
      // air-staging platforms and teleporters are factories too, and the tail
      // of this same arm gives them their own handling (`IssueRefuelTask` /
      // `IssueCallTeleportTask`). Testing them positively sent exactly the two
      // targets that must fall through into the ferry wait, and dropped every
      // ordinary factory -- the ferry pickup point -- into the `mIsAir` tail
      // instead, where a land factory ends up in `IssueCallLandTransportTask`.
      bool routeToFerry = false;
      if (target != nullptr) {
        if (target->IsInCategory("FERRYBEACON")) {
          routeToFerry = true;
        } else if (target->IsInCategory("FACTORY")) {
          routeToFerry = !target->IsInCategory("AIRSTAGINGPLATFORM") && !target->IsInCategory("TELEPORTATION");
        }
      }

      if (routeToFerry) {
        CUnitCommand::Move(unit, command);
        SOCellPos cell;
        const SNavGoal goal(*CUnitCommand::GetPosition(command, unit, &cell));
        Unit* const ferryTarget = CUnitCommand::GetTarget(command);
        CUnitWaitForFerryTask::Create(dispatch, goal, ferryTarget);
        return;
      }

      if (CUnitCommand::GetTarget(command) == unit) {
        EntitySetTemplate<Unit> workingSet;
        for (Entity* const entry : command->mUnitSet.mVec) {
          if (Unit* const setUnit = static_cast<Unit*>(entry)) {
            (void)workingSet.Add(setUnit);
          }
        }
        (void)workingSet.Remove(unit);

        if (unit->IsInCategory("CARRIER")) {
          if (command->mVarDat.mCmdType == EUnitCommandType::UNITCOMMAND_TransportLoadUnits) {
            CUnitCarrierRetrieve::Create(dispatch, workingSet);
          } else if (IAiTransport* const transport = unit->AiTransport) {
            transport->TransportResetReservation();
          }
        } else {
          for (auto it = workingSet.mVec.begin(); it != workingSet.mVec.end();) {
            Entity* const entity = *it;
            Unit* const setUnit = entity ? entity->IsUnit() : nullptr;
            if (setUnit != nullptr && setUnit->GetTransportedBy() != nullptr) {
              (void)workingSet.Remove(setUnit);
              it = workingSet.mVec.begin(); // RemoveUnit compacts mVec; re-seek from head
            } else {
              ++it;
            }
          }
          if (!unit->IsInCategory("AIRSTAGINGPLATFORM")) {
            CUnitLoadUnits::Create(dispatch, &workingSet);
          }
        }
        return;
      }

      if (target != nullptr) {
        if (target->IsInCategory("CARRIER")) {
          if (command->mVarDat.mCmdType == EUnitCommandType::UNITCOMMAND_TransportLoadUnits) {
            IAiCommandDispatchImpl::IssueCarrierLandTask(target, dispatch);
          } else {
            dispatch->IssueRefuelTask(target);
          }
        } else if (target->IsInCategory("AIRSTAGINGPLATFORM")) {
          dispatch->IssueRefuelTask(target);
        } else if (target->IsInCategory("TELEPORTATION")) {
          dispatch->IssueCallTeleportTask(target);
        } else if (target->mIsAir) {
          NewCallTransportCommand(dispatch, target);
        } else {
          dispatch->IssueCallLandTransportTask(target);
        }
      }
      return;
    }

    case EUnitCommandType::UNITCOMMAND_TransportReverseLoadUnits: {
      if (CUnitCommand::GetTarget(command) != unit) {
        if (!unit->AiTransport || !CUnitCommand::GetTarget(command)) {
          return;
        }
        EntitySetTemplate<Unit> loadSet;
        (void)loadSet.Add(CUnitCommand::GetTarget(command));
        if (unit->IsInCategory("CARRIER")) {
          CUnitCarrierRetrieve::Create(dispatch, loadSet);
          return;
        }
        CUnitLoadUnits::Create(dispatch, &loadSet);
        return;
      }

      Unit* first = nullptr;
      for (Entity* const entry : command->mUnitSet.mVec) {
        Unit* const setUnit = static_cast<Unit*>(entry);
        if (setUnit == nullptr || setUnit == unit) {
          continue;
        }
        first = setUnit;
        break;
      }
      if (first == nullptr) {
        return;
      }
      if (first->IsInCategory("CARRIER")) {
        IAiCommandDispatchImpl::IssueCarrierLandTask(first, dispatch);
      } else if (first->IsInCategory("AIRSTAGINGPLATFORM")) {
        dispatch->IssueCallAirStagingPlatformTask(first);
      } else if (first->IsInCategory("TELEPORTATION")) {
        dispatch->IssueCallTeleportTask(first);
      } else if (first->mIsAir) {
        NewCallTransportCommand(dispatch, first);
      } else {
        dispatch->IssueCallLandTransportTask(first);
      }
      return;
    }

    case EUnitCommandType::UNITCOMMAND_TransportUnloadUnits:
    case EUnitCommandType::UNITCOMMAND_TransportUnloadSpecificUnits: {
      IAiTransport* const transport = unit->AiTransport;
      if (!transport) {
        return;
      }
      // Once the transport is a teleporter and the command carries a target
      // entity, which resolves the target to a Unit and applies it as the
      // teleport destination. It does not touch the reservation. That call site
      // was missing.
      if (transport->TransportIsTeleporter() && command->mTarget.GetEntity()) {
        (void)TrySetTransportTeleportDestinationFromTarget(dispatch, &command->mTarget);
        return;
      }
      const EntitySetTemplate<Unit> loaded = transport->TransportGetLoadedUnits(false);
      if (loaded.Empty()) {
        return;
      }
      if (transport->TransportIsAirStagingPlatform()) {
        const moho::math::Vector3f targetPos = command->mTarget.GetTargetPosGun(false);
        const SOCellPos cell = unit->GetFootprint().ToCellPos(targetPos);
        const SNavGoal goal(cell);
        if (unit->IsInCategory("CARRIER")) {
          CUnitCarrierLaunch::Create(dispatch, &goal, &command->mUnitSet);
        } else {
          CUnitUnloadUnits::Create(dispatch, &goal, &command->mUnitSet, nullptr);
        }
      } else {
        CUnitCommand::Move(unit, command);
        SOCellPos cell;
        const SNavGoal goal(*CUnitCommand::GetPosition(command, unit, &cell));
        CUnitUnloadUnits::Create(dispatch, &goal, &command->mUnitSet, nullptr);
      }
      return;
    }

    case EUnitCommandType::UNITCOMMAND_DetachFromTransport: {
      DetachDispatchUnitFromTransport(dispatch);
      return;
    }

    case EUnitCommandType::UNITCOMMAND_Upgrade: {
      const RUnitBlueprint* const targetBp = unitBlueprint;
      if (!targetBp) {
        return;
      }
      // Added in our engine implementation: a player's upgrade follows the army's and the unit's build restrictions. A
      // script's (its id has the high bit) doesn't: a factory given away goes on with an upgrade its new army can't
      // start.
      const bool orderedByScript = command->mConstDat.cmd < 0;
      if (!orderedByScript && SCFA_IsSimFixActive(EScfaSimFix::UnitRuleFixes) && !unit->MayBuild(targetBp)) {
        return;
      }
      const RUnitBlueprint* const selfBp = unit->GetBlueprint();
      if (!targetBp->General.UpgradesFrom.name.empty()) {
        if (_stricmp(selfBp->mBlueprintId.c_str(), targetBp->General.UpgradesFrom.name.c_str()) != 0) {
          return;
        }
      } else {
        if (_stricmp(selfBp->General.UpgradesTo.name.c_str(), targetBp->mBlueprintId.c_str()) == 0) {
          (void)CUnitUpgradeTask::Create(dispatch, targetBp);
          return;
        }
        if (_stricmp(selfBp->mBlueprintId.c_str(), targetBp->mBlueprintId.c_str()) != 0) {
          return;
        }
      }
      (void)CUnitUpgradeTask::Create(dispatch, targetBp);
      return;
    }

    case EUnitCommandType::UNITCOMMAND_Script: {
      CUnitScriptTask::Create(dispatch, &command->mArgs);
      return;
    }

    case EUnitCommandType::UNITCOMMAND_AssistCommander: {
      (void)CUnitPodAssist::Create(dispatch);
      return;
    }

    case EUnitCommandType::UNITCOMMAND_KillSelf: {
      dispatch->KillSelf();
      return;
    }

    case EUnitCommandType::UNITCOMMAND_DestroySelf: {
      unit->Destroy();
      return;
    }

    case EUnitCommandType::UNITCOMMAND_Sacrifice: {
      Unit* const target = CUnitCommand::GetTarget(command);
      if (!target) {
        return;
      }
      if (
        target->IsBeingBuilt() || target->IsUnitState(UNITSTATE_Upgrading) ||
        target->mVarDat.mMaxHealth > target->mVarDat.mHealth
      ) {
        (void)CUnitSacrificeTask::Create(dispatch, target);
      } else if (target->IsUnitState(UNITSTATE_Building)) {
        if (Entity* const focusEntity = target->GetFocusEntity(); focusEntity != nullptr) {
          if (Unit* const focusUnit = focusEntity->IsUnit(); focusUnit != nullptr) {
            (void)CUnitSacrificeTask::Create(dispatch, focusUnit);
          }
        }
      }
      return;
    }

    case EUnitCommandType::UNITCOMMAND_Pause: {
      unit->SetPaused(!unit->mUnitVarDat.mIsPaused);
      return;
    }

    case EUnitCommandType::UNITCOMMAND_OverCharge: {
      if (Entity* const targetEntity = command->mTarget.GetEntity()) {
        CArmyImpl* const targetArmy = targetEntity->ArmyRef;
        if (targetArmy == nullptr || unit->ArmyRef->GetAllianceWith(targetArmy) != EAlliance::ALLIANCE_Ally) {
          CAttackTargetTask::CreateRespectFormation(dispatch, &command->mTarget, nullptr, true);
        }
      }
      return;
    }

    case EUnitCommandType::UNITCOMMAND_AggressiveMove: {
      CUnitCommand::Move(unit, command);
      SOCellPos cell;
      const SNavGoal goal(*CUnitCommand::GetPosition(command, unit, &cell));
      CUnitPatrolTask::Create(dispatch, &goal, true);
      return;
    }

    case EUnitCommandType::UNITCOMMAND_AssistMove: {
      // AssistMove: partition the command unit-set into transports vs mobile-land units; when
      // both are non-empty, dispatch an assist-move (transport) or a move variant.
      CUnitCommand::Move(unit, command);

      EntitySetTemplate<Unit> transportSet;
      EntitySetTemplate<Unit> mobileLandSet;
      for (Entity* const entry : command->mUnitSet.mVec) {
        Unit* const setUnit = static_cast<Unit*>(entry);
        if (setUnit == nullptr) {
          continue;
        }
        if (setUnit->IsInCategory("TRANSPORTATION")) {
          (void)transportSet.Add(setUnit);
        } else if (setUnit->IsInCategory("MOBILE") && setUnit->IsInCategory("LAND")) {
          (void)mobileLandSet.Add(setUnit);
        }
      }

      if (!transportSet.Empty() && !mobileLandSet.Empty()) {
        SOCellPos cell;
        const SNavGoal goal(*CUnitCommand::GetPosition(command, unit, &cell));
        if (unit->IsInCategory("TRANSPORTATION")) {
          (void)CUnitAssistMoveTask::Create(dispatch, &goal);
        } else {
          (void)NewMoveTask(goal, dispatch, 1, nullptr, 0);
        }
      }
      return;
    }

    case EUnitCommandType::UNITCOMMAND_SpecialAction: {
      const moho::math::Vector3f actionPos = command->mTarget.GetTargetPosGun(false);
      const LuaPlus::LuaObject actionArg = SCR_ToLua<moho::math::Vector3<float>>(dispatch->mSim->mLuaState, actionPos);
      unit->RunScript("OnSpecialAction", actionArg);
      return;
    }

    default:
      return;
    }
  }
} // namespace

scfa::RType* IAiCommandDispatchImpl::sType = nullptr;

/**
 * Allocates one command-dispatch implementation lane for `unit`, then runs the startup built-task child allocation lane
 * used by command queue dispatch initialization.
 */
IAiCommandDispatch* moho::AI_CreateCommandDispatch(
  Unit* const unit
)
{
  auto* const dispatch = new IAiCommandDispatchImpl(unit);
  (void)new CUnitGetBuiltTask(static_cast<CCommandTask*>(dispatch));
  return static_cast<IAiCommandDispatch*>(dispatch);
}

IAiCommandDispatchImpl::IAiCommandDispatchImpl()
  : CCommandTask()
  , IAiCommandDispatch()
  , Listener<EUnitCommandQueueStatus>()
  , mState(0)
  , mCommandQueue(nullptr)
{}

IAiCommandDispatchImpl::IAiCommandDispatchImpl(
  Unit* const unit
)
  : CCommandTask(unit, unit ? unit->SimulationRef : nullptr)
  , IAiCommandDispatch()
  , Listener<EUnitCommandQueueStatus>()
  , mState(0)
  , mCommandQueue(unit ? unit->CommandQueue : nullptr)
{
  if (mSim != nullptr) {
    // That ordering is load-bearing. A command task that sets a navigator goal
    // (e.g. an unload's NewMoveTask) has to be followed by a motion tick in the
    // same beat, so the next navigator pass -- army OnTick, ahead of all sim
    // stages -- sees the unit already leaving (UMVE_Up, LAYER_Air). On stage A
    // the goal was set after that beat's motion tick, the navigator read the
    // stale landed-hover state, AtTarget() reported arrival from any distance,
    // and a freshly loaded transport dropped its cargo where it stood.
    (void)CTask::CreateTaskThread(static_cast<CTask*>(this), &mSim->mTaskStageB, false);
  }

  if (mCommandQueue != nullptr) {
    mCommandQueue->AddListener(this);
  }
}

IAiCommandDispatchImpl::~IAiCommandDispatchImpl()
{
  // ; the `Listener` base unlinks the node a second time.
  Listener<EUnitCommandQueueStatus>::ListUnlink();

  CTaskThread* const taskThread = mOwnerThread;
  if (taskThread != nullptr) {
    (void)taskThread->Destroy();
  }
}

void IAiCommandDispatchImpl::OnEvent(
  const EUnitCommandQueueStatus event
)
{
  if (event == EUnitCommandQueueStatus::UCQS_CommandInserted) {
    if (mUnit != nullptr) {
      mUnit->UpdateSpeedThroughStatus();
    }
    return;
  }

  if (event > EUnitCommandQueueStatus::UCQS_Changed && event <= EUnitCommandQueueStatus::UCQS_NeedsRefresh) {
    if (mOwnerThread != nullptr) {
      mOwnerThread->SetPendingFrames(0);
      if (mOwnerThread->mStaged) {
        mOwnerThread->Unstage();
      }
      TaskInterruptSubtasks();
    }
    mState = 0u;
  }
}

/**
 * Stops the unit's AI-side attack/silo work, marks the unit for the next
 * sync beat, and marks the dispatch result as stopped.
 */
int IAiCommandDispatchImpl::Stop()
{
  if (mUnit->AiAttacker != nullptr) {
    mUnit->AiAttacker->Stop();
  }

  if (mUnit->AiSiloBuild != nullptr) {
    // Added in our engine implementation: Stop pauses a launcher building that has a missile in work, so the missile
    // isn't thrown away. A mobile unit has other work that a pause would stop.
    bool held = false;
    if (
      SCFA_IsSimFixActive(EScfaSimFix::BalanceFixes) && mUnit->IsUnitState(UNITSTATE_SiloBuildingAmmo) &&
      !mUnit->IsMobile()
    ) {
      mUnit->SetPaused(true);
      held = mUnit->mUnitVarDat.mIsPaused;
    }
    if (!held) {
      mUnit->AiSiloBuild->SiloStopBuild();
    }
  }

  // Without it a stationary unit whose queue was just cleared is never
  // re-synced, so the UI keeps the stopped command (e.g. an upgrade stays
  // "pending").
  mUnit->MarkNeedsSyncGameData();
  mLinkResult = static_cast<EAiResult>(1);
  return 1;
}

/**
 * Routes the owned unit through the standard entity kill path using the
 * `"Damage"` reason lane.
 */
int IAiCommandDispatchImpl::KillSelf()
{
  mUnit->Kill(mUnit, "Damage", 0.0f);
  return 1;
}

/**
 * Applies the navigation goal layer to the unit motion controller.
 */
void IAiCommandDispatchImpl::SetNewTargetLayer(
  const SNavGoal& goal
)
{
  mUnit->UnitMotion->SetNewTargetLayer(goal.mLayer);
}

/**
 * Validates a carrier target, warns on illegal carriers, and schedules the
 * carrier-land task lane.
 */
void IAiCommandDispatchImpl::IssueCarrierLandTask(
  Unit* const unit,
  CCommandTask* const parentTask
)
{
  if (!unit || unit->IsDead()) {
    return;
  }

  if (unit->AiTransport == nullptr) {
    scfa::Die("Tried to load on an invalid carrier %s", BlueprintIdOrUnknown(unit));
  }

  (void)new CUnitCarrierLand(parentTask, unit);
}

#if SCFA_ARCH_64BIT // sim_DispatchSleep
namespace
{
  bool sim_DispatchSleep = true;
  TConVar<bool> gTConVar_sim_DispatchSleep(
    "sim_DispatchSleep",
    "With sim_TaskSleep: the task that hands a unit its orders leaves its stage's walk while the unit's queue is "
    "empty, until an order is queued (same order, same results).",
    &sim_DispatchSleep
  );

  /**
   * With an empty queue every run returns at once and changes nothing until `AI_WakeCommandDispatch`.
   * Never inlined, so that `Execute` keeps the shape its stored build profile was recorded with.
   */
  [[gnu::noinline]] void SleepWithoutOrders(
    const IAiCommandDispatchImpl& dispatch
  ) noexcept
  {
    if (sim_DispatchSleep) {
      TaskSleepRequest(dispatch.mOwnerThread);
    }
  }

  /**
   * sim_TaskSleepCheck: a task that asked to sleep has found an order nobody woke it for.
   */
  [[gnu::noinline]] void ReportOrderWithoutWake(
    const IAiCommandDispatchImpl& dispatch
  ) noexcept
  {
    static int sReported = 0;
    if (++sReported <= 20) {
      scfa::Warnf(
        "TASKSLEEP-CHECK: the order dispatcher of unit 0x%08x has an order without a wake",
        static_cast<unsigned>(dispatch.mUnit->GetEntityId())
      );
    }
    dispatch.mOwnerThread->mCheckAsleep = false;
  }
} // namespace

void moho::AI_WakeCommandDispatch(
  const Unit& unit
) noexcept
{
  if (unit.AiCommandDispatch != nullptr) {
    TaskSleepWake(unit.AiCommandDispatch->mOwnerThread);
  }
}
#endif

/**
 * Advances the command-dispatch state machine. When idle, it waits for the unit to be able to consume queue work and
 * then hands the current head command to the dispatch shim.
 */
int IAiCommandDispatchImpl::Execute()
{
  auto tryDispatchHead = [this]() -> ETaskStatus {
    if (mUnit == nullptr || mCommandQueue == nullptr) {
      return static_cast<ETaskStatus>(1);
    }

    if (
      mUnit->IsBeingBuilt() || mUnit->IsDead() || mUnit->IsUnitState(UNITSTATE_Attached) ||
      mUnit->IsUnitState(UNITSTATE_BlockCommandQueue)
    ) {
      return static_cast<ETaskStatus>(1);
    }

#if SCFA_ARCH_64BIT
    if (!mUnit->QueueMayHaveCommands() || mCommandQueue->Finished()) { // sim_QueueHint: the unit's hint first
      SleepWithoutOrders(*this);
#else
    if (mCommandQueue->Finished()) {
#endif
      return static_cast<ETaskStatus>(1);
    }

#if SCFA_ARCH_64BIT // sim_DispatchSleep
    if (mOwnerThread != nullptr && mOwnerThread->mCheckAsleep) {
      ReportOrderWithoutWake(*this);
    }
#endif

    CUnitCommand* const currentCommand = mCommandQueue->GetCurrentCommand();
    if (!currentCommand) {
      return static_cast<ETaskStatus>(1);
    }

    mState = 1u;
    mLinkResult = static_cast<EAiResult>(0);
    DispatchQueuedCommand(this, currentCommand);
    return static_cast<ETaskStatus>(0);
  };

  if (mState == 0u) {
    return tryDispatchHead();
  }

  CUnitCommandQueue* const commandQueue = mCommandQueue;
  CUnitCommand* const currentCommand = commandQueue != nullptr ? commandQueue->GetCurrentCommand() : nullptr;
  mState = 0u;

  if (mLinkResult == static_cast<EAiResult>(2)) {
    if (currentCommand == nullptr || commandQueue == nullptr) {
      return static_cast<ETaskStatus>(1);
    }

    // Patrol (0x10) and FormPatrol (0x12) rotate to the back; Attack (0xA)
    // goes to the remove call with everything else, so a failed
    // attack - such as a point defense whose target left its range - drops the
    // order.
    const EUnitCommandType commandType = currentCommand->mVarDat.mCmdType;
    if (
      commandType == EUnitCommandType::UNITCOMMAND_Patrol || commandType == EUnitCommandType::UNITCOMMAND_FormPatrol
    ) {
      commandQueue->MoveFirstCommandToBackOfQueue();
    } else {
      commandQueue->RemoveFirstCommandFromQueue();
    }

    return tryDispatchHead();
  }

  // Every arm that really does want another dispatch attempt asks for it
  // itself, so retrying here was an invented extra pass over
  // the queue head.
  if (currentCommand == nullptr || commandQueue == nullptr) {
    return static_cast<ETaskStatus>(1);
  }

  if (currentCommand->mVarDat.mCount > 1) {
    currentCommand->mVarDat.mCount -= 1;
    currentCommand->mNeedsUpdate = true;
    return tryDispatchHead();
  }

  if (
    mUnit != nullptr && mUnit->mUnitVarDat.mRepeatQueue != 0 &&
    currentCommand->mVarDat.mCmdType == EUnitCommandType::UNITCOMMAND_BuildFactory
  ) {
    currentCommand->mVarDat.mCount = currentCommand->mVarDat.mMaxCount;
    currentCommand->mNeedsUpdate = true;
    commandQueue->MoveFirstCommandToBackOfQueue();
    return static_cast<ETaskStatus>(1);
  }

  if (currentCommand->mVarDat.mCmdType == EUnitCommandType::UNITCOMMAND_Attack) {
    if (currentCommand->mTarget.targetType != EAiTargetType::AITARGET_Ground) {
      commandQueue->RemoveFirstCommandFromQueue();
      return tryDispatchHead();
    }
  } else if (
    currentCommand->mVarDat.mCmdType != EUnitCommandType::UNITCOMMAND_Patrol &&
    currentCommand->mVarDat.mCmdType != EUnitCommandType::UNITCOMMAND_FormPatrol
  ) {
    commandQueue->RemoveFirstCommandFromQueue();
    return tryDispatchHead();
  }

  // A finished patrol leg (or ground attack) rotates or drops the command and
  // ends the tick with status 1; the next leg is dispatched on the following
  // tick, not this one.
  if (commandQueue->GetNextCommand() != nullptr) {
    CUnitCommand::FormRemoveUnit(mUnit, currentCommand);
    commandQueue->MoveFirstCommandToBackOfQueue();
  } else {
    commandQueue->RemoveFirstCommandFromQueue();
  }

  return static_cast<ETaskStatus>(1);
}

void IAiCommandDispatchImpl::IssueCallTeleportTask(
  Unit* const unit
)
{
  if (!unit || unit->IsDead()) {
    return;
  }

  if (!unit->IsInCategory("TELEPORTATION")) {
    scfa::Warnf("Tried to call an invalid teleport %s", BlueprintIdOrUnknown(unit));
    return;
  }

  (void)new CUnitCallTeleport(this, unit);
}

void IAiCommandDispatchImpl::IssueCallAirStagingPlatformTask(
  Unit* const unit
)
{
  if (!unit || unit->IsDead()) {
    return;
  }

  if (!unit->IsInCategory("AIRSTAGINGPLATFORM")) {
    scfa::Warnf("Tried to call an invalid air staging platform %s", BlueprintIdOrUnknown(unit));
    return;
  }

  (void)new CUnitCallAirStagingPlatform(this, unit);
}

void IAiCommandDispatchImpl::IssueCallLandTransportTask(
  Unit* const unit
)
{
  if (!unit || unit->IsDead()) {
    return;
  }

  if (unit->AiTransport != nullptr) {
    (void)new CUnitCallLandTransport(this, unit);
    return;
  }

  scfa::Warnf("Tried to call an invalid transport %s", BlueprintIdOrUnknown(unit));
}

void IAiCommandDispatchImpl::IssueRefuelTask(
  Unit* const unit
)
{
  if (!unit || unit->IsDead() || unit->IsBeingBuilt()) {
    return;
  }

  IAiTransport* const transport = unit->AiTransport;
  if (!transport || !transport->TransportIsAirStagingPlatform()) {
    const RUnitBlueprint* const blueprint = unit->GetBlueprint();
    const char* const blueprintId = (blueprint != nullptr) ? blueprint->mBlueprintId.c_str() : "<unknown>";
    scfa::Die("Tried to call an invalid refuel on non-air staging platform %s", blueprintId);
  }

  (void)new CUnitRefuel(unit, this);
}

void IAiCommandDispatchImpl::MemberConstruct(
  scfa::ReadArchive&,
  const int,
  const scfa::RRef&,
  scfa::SerConstructResult& result
)
{
  result.SetUnowned(MakeDispatchObjectRef(new IAiCommandDispatchImpl()), 0u);
}

void IAiCommandDispatchImpl::MemberDeserialize(
  scfa::ReadArchive* const archive
)
{
  if (!archive) {
    return;
  }

  const scfa::RRef ownerRef{};
  archive->Read(scfa::RTypeOf<CCommandTask>(), this, ownerRef);

  bool state = false;
  archive->ReadBool(&state);
  mState = state ? 1u : 0u;

  mCommandQueue = ReadCommandQueuePointer(archive, ownerRef);
}

void IAiCommandDispatchImpl::MemberSerialize(
  scfa::WriteArchive* const archive
) const
{
  if (!archive) {
    return;
  }

  const scfa::RRef ownerRef{};
  archive->Write(scfa::RTypeOf<CCommandTask>(), this, ownerRef);
  archive->WriteBool(mState != 0u);

  const scfa::RRef queueRef = MakeCommandQueueRef(mCommandQueue);
  scfa::WriteRawPointer(archive, queueRef, scfa::TrackedPointerState::Unowned, ownerRef);
}

namespace moho
{
  struct IAiCommandDispatchImplConstruct : scfa::SerConstructHelper<IAiCommandDispatchImpl>
  {};
} // namespace moho

namespace
{
  moho::IAiCommandDispatchImplConstruct gIAiCommandDispatchImplConstruct;
} // namespace

namespace moho
{
  struct IAiCommandDispatchImplSerializer : scfa::SerSaveLoadHelper<IAiCommandDispatchImpl>
  {};
} // namespace moho

namespace
{
  moho::IAiCommandDispatchImplSerializer gIAiCommandDispatchImplSerializer;
} // namespace

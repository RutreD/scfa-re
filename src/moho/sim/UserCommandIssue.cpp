// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (dedicated-server plan WPL.4, WPR.11): the
// user world's command issuing (ISSUE_Command, ISSUE_SetCommandTarget,
// ISSUE_DecreaseCommandCount, the session's CommandManager and its
// UserCommandIssueHelper bookkeeping), moved unchanged out of Sim.cpp. It runs
// on the client: the selection, the focus army and the local command echo.
#include "moho/sim/Sim.h"
#include "legacy/math/X87Math.h"
#include "scfa/core/algorithms/MD5.h"
#include "scfa/core/utils/Global.h"
#include "moho/sim/CSimConCommand.h"
#include "moho/sim/CSimConVarBase.h"
#include "moho/sim/SimDriver.h"
#include "moho/command/ClientOnlyIds.h"
#include "moho/sim/PlannedFactoryProxy.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstddef>
#include <cstdarg>
#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <initializer_list>
#include <limits>
#include <map>
#include <new>
#include <stdexcept>
#include <set>
#include <string>
#include <string_view>
#include <type_traits>
#include <typeinfo>
#include <utility>
#include <vector>

#include <Windows.h>
#include <intrin.h>

#include "scfa/core/containers/ArchiveSerialization.h"
#include "scfa/core/containers/ReadArchive.h"
#include "scfa/core/containers/String.h"
#include "scfa/core/containers/WriteArchive.h"
#include "scfa/core/reflection/Reflection.h"
#include "scfa/core/streams/MemBufferStream.h"
#include "scfa/core/time/Timer.h"
#include "scfa/core/utils/Logging.h"
#include "legacy/containers/Map.h"
#include "legacy/containers/Vector.h"
#include "moho/ai/CAiBrain.h"
#include "moho/ai/CAiBuilderImpl.h"
#include "moho/ai/IAiBuilder.h"
#include "moho/ai/CAiFormationDBImpl.h"
#include "moho/ai/CAiReconDBImpl.h"
#include "moho/sim/SimWorkerPool.h"
#include "moho/sim/UnitUpdateFill.h"
#include "moho/ai/CAiSiloBuildImpl.h"
#include "moho/ai/IAiTransport.h"
#include "moho/animation/CAniActor.h"
#include "moho/animation/CAniPose.h"
#include "moho/animation/CAniSkel.h"
#include "moho/audio/AudioEngine.h"
#include "moho/audio/CUserSoundManager.h"
#include "moho/audio/CSimSoundManager.h"
#include "moho/audio/CSndParams.h"
#include "moho/audio/HSound.h"
#include "moho/command/CCommandDb.h"
#include "moho/command/CommandIssueHelper.h"
#include "moho/sim/BuildQueueCommandDecrement.h"
#include "moho/sim/CDamage.h"
#include "moho/command/SSTICommandIssueData.h"
#include "moho/client/Localization.h"
#include "moho/console/CConCommand.h"
#include "moho/console/CVarAccess.h"
#include "moho/debug/RDebugOverlayClass.h"
#include "moho/entity/Entity.h"
#include "moho/collision/CColPrimitiveBase.h"
#include "moho/entity/EntityDb.h"
#include "moho/entity/EntityCategoryReflection.h"
#include "moho/entity/CollisionBeamEntity.h"
#include "moho/entity/EntityId.h"
#include "moho/entity/intel/CIntel.h"
#include "moho/entity/intel/CIntelPosHandle.h"
#include "moho/entity/EntityPositionWatchEntry.h"
#include "moho/entity/Prop.h"
#include "moho/entity/UserEntity.h"
#include "moho/ai/CAiPathFinder.h"
#include "moho/path/IPathTraveler.h"
#include "moho/path/PathTables.h"
#include "moho/particles/SParticleBuffer.h"
#include "moho/render/camera/CameraImpl.h"
#include "moho/render/camera/GeomCamera3.h"
#include "moho/render/camera/VTransform.h"
#include "moho/render/CDecalBuffer.h"
#include "moho/effects/rendering/CEffectManagerImpl.h"
#include "moho/render/d3d/CD3DDevice.h"
#include "moho/render/d3d/CD3DFont.h"
#include "moho/render/d3d/CD3DPrimBatcher.h"
#include "moho/render/textures/CD3DBatchTexture.h"
#include "lua/LuaError.h"
#include "lua/LuaRuntimeTypes.h"
#include "lua/LuaTableIterator.h"
#include "moho/lua/CScrLuaBinder.h"
#include "moho/lua/CScrLuaInitForm.h"
#include "moho/lua/CScrLuaObjectFactory.h"
#include "moho/lua/SCR_Color.h"
#include "moho/lua/SCR_FromLua.h"
#include "moho/lua/SCR_String.h"
#include "moho/lua/SCR_ToLua.h"
#include "moho/math/MathReflection.h"
#include "moho/math/QuaternionMath.h"
#include "moho/resource/RResId.h"
#include "moho/resource/RScmResource.h"
#include "moho/resource/CSimResources.h"
#include "moho/resource/blueprints/RBeamBlueprint.h"
#include "moho/resource/blueprints/REmitterBlueprint.h"
#include "moho/resource/blueprints/RMeshBlueprint.h"
#include "moho/resource/blueprints/RPropBlueprint.h"
#include "moho/resource/blueprints/RProjectileBlueprint.h"
#include "moho/resource/blueprints/RTrailBlueprint.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/projectile/Projectile.h"
#include "moho/script/CScriptEvent.h"
#include "moho/script/CScriptObject.h"
#include "moho/misc/LaunchInfoBase.h"
#include "moho/misc/ScrDebugHooks.h"
#include "moho/sim/CWldMap.h"
#include "moho/task/CLuaTask.h"
#include "moho/task/ScrDiskWatcherTask.h"
#include "moho/sim/SRuleFootprintsBlueprint.h"
#include "moho/misc/FileWaitHandleSet.h"
#include "moho/misc/StartupHelpers.h"
#include "moho/net/CClientManagerImpl.h"
#include "moho/sim/BlueprintLoaderContext.h"
#include "moho/sim/CArmyImpl.h"
#include "moho/sim/CArmyStats.h"
#include "moho/sim/CBackgroundTaskControl.h"
#include "scfa/core/containers/BitArray2D.h"
#include "moho/ai/IAiNavigator.h"
#include "moho/path/SNavGoal.h"
#include "moho/sim/COGrid.h"
#include "moho/sim/SFootprint.h"
#include "moho/sim/SOCellPos.h"
#include "moho/sim/EAllianceTypeInfo.h"
#include "moho/sim/CEconStorage.h"
#include "moho/sim/CSimArmyEconomyInfo.h"
#include "moho/sim/SPhysConstants.h"
#include "moho/sim/PathPreviewFinder.h"
#include "moho/sim/SpecialFileType.h"
#include "moho/sim/STIMap.h"
#include "moho/sim/CWldSession.h"
#include "moho/math/Vector3f.h"
#include "moho/containers/BVSet.h"
#include "moho/sim/ReconBlip.h"
#include "moho/sim/UserArmy.h"
#include "moho/sim/RRuleGameRules.h"
#include "moho/sim/SSTICommandSource.h"
#include "moho/sim/STIMapReflection.h"
#include "moho/ui/CUIManager.h"
#include "moho/ui/UserWaypointFollowers.h"
#include "moho/unit/core/IUnit.h"
#include "moho/unit/core/EIntelTypeInfo.h"
#include "moho/unit/core/SUnitConstructionParams.h"
#include "moho/unit/core/Unit.h"
#include "moho/unit/core/UserUnit.h"
#include "moho/unit/CUnitCommand.h"
#include "moho/unit/CUnitCommandQueue.h"
#include "moho/unit/CUnitMotion.h"
#include "moho/sim/SimDebugCommandRegistrations.h"

#include "scfa/core/reflection/StaticInitPhase.h"
#include "lua/LuaCrashDump.h"

using namespace moho;

namespace moho
{
  /**
   * Builds an `EntIdSet` (BVSet<EntId,EntIdUniverse>) from a list of selected user units: resets `out`'s bit-set to
   * empty, then walks `units` and inserts each unit's entity id into the set.
   */
  void func_DecodeEntIdSet(
    moho::BVSet<moho::EntId, moho::EntIdUniverse>& out,
    const scfa::fastvector<moho::UserUnit*>& units
  )
  {
    // out->mSet default-empty: mFirstWordIndex/reserved cleared, SBO words
    // self-referential and empty.
    out.Bits() = moho::BVIntSet{};

    if (units.begin() == units.end()) {
      return;
    }

    // The packed entity id is `UserEntity::mParams.mEntityId`.
    const auto entityIdOf = [](const moho::UserUnit* const unit) noexcept -> std::uint32_t {
      return static_cast<std::uint32_t>(unit->mParams.mEntityId);
    };

    // The shared id type is taken from the first unit and compared against
    // every element on each iteration.
    const std::uint32_t firstType = entityIdOf(units.front()) >> 28u;

    for (moho::UserUnit* const unit : units) {
      const std::uint32_t entityId = entityIdOf(unit);
      const std::uint32_t entityType = entityId >> 28u;
      if (firstType != entityType) {
        scfa::Die(
          "Attempt to construct EntIdSet from different kinds of IDs (%d and %d) in DecodeEntIdSet",
          firstType,
          entityType
        );
      }

      (void)out.Bits().Add(entityId);
    }
  }
} // namespace moho

// Added in our engine implementation: helpers shared with the file these
// functions came from.
namespace
{
  /**
   * The shared body of `QueueCommandIssueSelectUnitEvent` and `QueueCommandIssueDeselectUnitEvent`, which differ only
   * in the event kind.
   */
  void QueueCommandIssueUnitEvent(
    UserCommandIssueHelper& helper,
    const CmdId cmdId,
    const ECommandIssueEvent kind,
    UserUnit* const unit
  )
  {
    fa::deque<UserCommandIssueLocalEvent>& events = helper.mLocalQueue;
    if (events.empty() || events.back().mType != kind || events.back().mCmdId != cmdId) {
      const UserCommandIssueLocalEvent event(cmdId, kind);
      events.push_back(event);
    }

    (void)events.back().mUnits.Add(unit);
  }

  /**
   * Converts one UI-side command target (`moho::UserTarget`, moho/command/UserTarget.h) into the sim-side network
   * payload `SSTITarget`.
   */
  [[nodiscard]] SSTITarget ConvertUserCommandTargetToSSTITarget(
    const UserTarget& source
  ) noexcept
  {
    constexpr std::uint32_t kUnresolvedTargetEntityId = 0xF0000000u;

    SSTITarget result{};
    if (source.targetType == UserTargetType::Entity) {
      result.mType = EAiTargetType::AITARGET_Entity;
      result.mEntityId = kUnresolvedTargetEntityId;
      if (const UserEntity* const entity = source.targetEntity.GetObjectPtr(); entity != nullptr) {
        result.mEntityId = entity->mParams.mEntityId;
      }
    } else if (source.targetType == UserTargetType::Position) {
      result.mType = EAiTargetType::AITARGET_Ground;
      result.mEntityId = kUnresolvedTargetEntityId;
      result.mPos = source.position;
    } else {
      result.mType = EAiTargetType::AITARGET_None;
      result.mEntityId = kUnresolvedTargetEntityId;
    }
    return result;
  }
  /**
   * Queues one local "decrease count" edit of `deltaCount`.
   */
  void QueueCommandIssueDecreaseCountEvent(
    UserCommandIssueHelper& helper,
    const CmdId cmdId,
    const std::int32_t deltaCount
  )
  {
    UserCommandIssueLocalEvent event(cmdId, ECommandIssueEvent::DecreaseCount);
    event.mCount = deltaCount;
    helper.mLocalQueue.push_back(event);
  }
  /**
   * Queues one local "set target" edit on the helper: the event is built, its target assigned from `target`
   * (`UserTarget`'s implicit copy assignment), pushed and destroyed. Sole caller is `moho::ISSUE_SetCommandTarget`.
   */
  void QueueCommandIssueSetTargetEvent(
    UserCommandIssueHelper& helper,
    const CmdId cmdId,
    const UserTarget& target
  )
  {
    UserCommandIssueLocalEvent event(cmdId, ECommandIssueEvent::SetTarget);
    event.mTarget = target;
    helper.mLocalQueue.push_back(event);
  }
  /**
   * Queues one local "set command type" edit (`mCommandType`).
   * Sole caller is `moho::ReissueCommandIssueEntryAsType`.
   */
  void QueueCommandIssueSetTypeEvent(
    UserCommandIssueHelper& helper,
    const CmdId cmdId,
    const EUnitCommandType newCommandType
  )
  {
    UserCommandIssueLocalEvent event(cmdId, ECommandIssueEvent::SetCommandType);
    event.mCommandType = newCommandType;
    helper.mLocalQueue.push_back(event);
  }
} // namespace

// External linkage: moho::ISSUE_FactoryCommand (CWldSession.cpp) references
// this as moho::, so an anonymous-namespace body here could never resolve it.
namespace moho
{
  /**
   * Allocates one next command low-id from the manager id-pool (released set first, then sequential cursor), packs the
   * active source byte into high bits, and writes the resulting command id to `outCommandId`.
   */
  [[nodiscard]] std::uint32_t* AllocatePackedCommandIdFromManager(
    CommandManager* const commandManager,
    std::uint32_t* const outCommandId
  ) noexcept
  {
    if (commandManager->mSourceId == 0xFFu) {
      *outCommandId = std::numeric_limits<std::uint32_t>::max();
      return outCommandId;
    }

    std::uint32_t nextLowId = 0u;
    if (commandManager->mIdPool.mReleasedLows.mWords.begin() == commandManager->mIdPool.mReleasedLows.mWords.end()) {
      nextLowId = static_cast<std::uint32_t>(commandManager->mIdPool.mNextLowId++);
    } else {
      nextLowId = commandManager->mIdPool.mReleasedLows.GetNext(std::numeric_limits<std::uint32_t>::max());
      (void)commandManager->mIdPool.mReleasedLows.Remove(nextLowId);
    }

    *outCommandId = nextLowId | (static_cast<std::uint32_t>(commandManager->mSourceId) << 24u);
    return outCommandId;
  }
} // namespace moho
// External linkage, not internal: CWldSession.cpp calls this as
// moho::ISSUE_SetCommandTarget from three sites, so an anonymous-namespace
// body here could never resolve them - it was one of the LNK2019s /FORCE
// swallows into live call sites pointing at nothing.
namespace moho
{
  /**
   * Client/UI-side command-target keystone, the `ISSUE_Command` family's counterpart for redirecting a command already
   * in flight.
   */
  void ISSUE_SetCommandTarget(
    UserCommandIssueHelper* const helper,
    const UserTarget& target
  )
  {
    CWldSession* const session = WLD_GetActiveSession();
    if (session == nullptr) {
      return;
    }
    auto* const playableMap = session->mWldMap->mTerrainRes->mMap;

    bool shouldRetarget = (target.targetType == UserTargetType::None);
    if (!shouldRetarget) {
      const moho::math::Vector3<float> targetPosition = ResolvePositionFromTarget(target);
      if (!IsValidVector3f(targetPosition)) {
        shouldRetarget = true;
      } else if (session->FocusArmy >= 0) {
        if (
          UserArmy* const focusArmyByIndex = session->userArmies[static_cast<std::size_t>(session->FocusArmy)];
          focusArmyByIndex != nullptr
        ) {
          const bool insidePlayableArea = focusArmyByIndex->mVarDat.mUseWholeMap != 0u || playableMap == nullptr ||
            playableMap->IsPlayable(targetPosition);
          if (insidePlayableArea) {
            const UserArmy* const focusArmy = session->GetFocusArmy();
            if (focusArmy->mVarDat.mNoRushTimer <= 0) {
              shouldRetarget = true;
            } else {
              const float deltaX =
                (focusArmy->mVarDat.mArmyStart.x + focusArmy->mVarDat.mNoRushOffset.x) - targetPosition.x;
              const float deltaZ =
                (focusArmy->mVarDat.mArmyStart.y + focusArmy->mVarDat.mNoRushOffset.y) - targetPosition.z;
              const float distance = std::sqrt((deltaX * deltaX) + (deltaZ * deltaZ));
              shouldRetarget = (distance <= focusArmy->mVarDat.mNoRushRadius);
            }
          }
        }
      }
    }

    if (!shouldRetarget) {
      return;
    }

    // Command-type gate: only the pickup-style command type (raw ordinal 22;
    // see this function's own doc comment) restricts retargeting to a live
    // entity in one of the three transport-ish categories below. Every other
    // command type retargets unconditionally.
    if (ResolveCommandIssueHelperCommandType(*helper) == static_cast<EUnitCommandType>(22)) {
      if (target.targetType == UserTargetType::Entity && target.targetEntity.HasValue()) {
        UserEntity* const targetEntity = DecodeEntityFromCommandTargetIfEntity(&target);
        const bool isEligibleEntity = targetEntity->IsInCategory(fa::string("FERRYBEACON", 11u)) ||
          targetEntity->IsInCategory(fa::string("TRANSPORTATION", 14u)) ||
          targetEntity->IsInCategory(fa::string("AIRSTAGINGPLATFORM", 18u));
        if (!isEligibleEntity) {
          return;
        }
      }
      // Entity link is null/tombstone, i.e. it reaches the end of the function
      // without dispatching either.
      else {
        return;
      }
    }

    // The local "set-target" event is keyed by the cookie the driver hands back -
    // `CSimDriver::SetCommandTarget` returns `mNextIssueBeat`, the beat the retarget takes effect on - not by
    // the helper's own command id.
    //
    // which is the same shape `ISSUE_DecreaseCommandCount` already uses for its own `resultCookie`. Passing
    // the command id instead put a command id where the drain expects a beat. Added in our engine
    // implementation (`ui_FactoryPreOrders`): a planned factory's rally line keeps its order here; the driver
    // call below is dropped before the stream (ClientOnlyIds.h), the local event still moves the line.
    if (IsClientOnlyCommand(static_cast<std::int32_t>(helper->mConstantData.cmd))) {
      const moho::math::Vector3<float> position = ResolvePositionFromTarget(target);
      const SSTITarget newTarget = ConvertUserCommandTargetToSSTITarget(target);
      PlannedFactoryManager::Get().OnRallyHelperRetargeted(
        static_cast<std::int32_t>(helper->mConstantData.cmd), newTarget, Vector3f{position.x, position.y, position.z}
      );
      // The line is drawn from the helper's data. No sim answer comes to settle it, so it is set here, and
      // the local event below finds it already there.
      helper->mVariableData.mTarget1 = newTarget;
      helper->mVariableDataDirty = 1u;
    } else if (
      IsFactoryPreOrdersEnabled() && target.targetType == UserTargetType::Position &&
      ResolveCommandIssueHelperCommandType(*helper) == EUnitCommandType::UNITCOMMAND_BuildMobile
    ) {
      // Added in our engine implementation (`ui_FactoryPreOrders`): a planned factory follows its
      // engineer's build order.
      const moho::math::Vector3<float> position = ResolvePositionFromTarget(target);
      PlannedFactoryManager::Get().OnBuildOrderMoved(
        *session, static_cast<std::int32_t>(helper->mConstantData.cmd), Vector3f{position.x, position.y, position.z}
      );
    }

    CmdId resultCookie = helper->mConstantData.cmd;
    if (ISTIDriver* const simDriver = WLD_GetDriver()) {
      resultCookie =
        simDriver->SetCommandTarget(helper->mConstantData.cmd, ConvertUserCommandTargetToSSTITarget(target));
    }
    QueueCommandIssueSetTargetEvent(*helper, resultCookie, target);
    WAYPOINT_OnDragged(*session, *helper, target); // Added in our engine implementation (ui_EngineersFollowWaypoint)
  }
} // namespace moho
namespace moho
{
  /**
   * Exposed (declared in CWldSession.h) so `UserUnit.h`'s `RestartQueuedCommandsFromHelper` - and through it the
   * mouse-drag "restart as Patrol/FormPatrol" keystone (`RestartMoveCommandAsPatrol`, CWldSession.cpp).
   */
  void ReissueCommandIssueEntryAsType(
    UserCommandIssueHelper& helper,
    const CmdId newCmdId,
    const EUnitCommandType newCommandType
  ) noexcept
  {
    QueueCommandIssueSetTypeEvent(helper, newCmdId, newCommandType);
  }

  /**
   * Stands up an empty manager for one command source. Both sub-objects build themselves: `IdPool` seeds its recycle
   * history and the command map stands up its own head sentinel.
   */
  CommandManager::CommandManager(
    const std::uint32_t sourceId
  )
    : mIdPool()
    , mSourceId(static_cast<std::uint8_t>(sourceId))
    , mCommands()
  {}

  /**
   * Finds an existing helper for one command id or constructs and inserts a new command-issue helper, then marks reused
   * helper variable data dirty.
   */
  [[nodiscard]] UserCommandIssueHelper* FindOrCreateCommandIssueHelper(
    CommandManager& commandManager,
    const SSTICommandConstantData& constantData,
    const std::uint8_t deleteWhenDue,
    const std::int32_t dueSeqNo
  )
  {
    const CmdId commandId = static_cast<CmdId>(constantData.cmd);
    const auto it = commandManager.mCommands.find(commandId);
    if (it == commandManager.mCommands.end()) {
      auto* const helper = new UserCommandIssueHelper(constantData, deleteWhenDue, dueSeqNo);
      commandManager.mCommands.insert({commandId, helper});
      return helper;
    }

    UserCommandIssueHelper* const helper = it->second;
    helper->mVariableDataDirty = 1u;
    helper->mDeleteWhenDue = 0u;
    return helper;
  }

  /**
   * Deletes command-issue helpers for each supplied command id and recycles
   * ids that belong to the manager's active source byte.
   */
  void DeleteCommandIssueHelpers(
    CommandManager& commandManager,
    const fa::vector<CmdId>& commandIds
  ) noexcept
  {
    for (const CmdId* cursor = commandIds.begin(); cursor != commandIds.end(); ++cursor) {
      const CmdId commandId = *cursor;
      const auto it = commandManager.mCommands.find(commandId);
      if (it != commandManager.mCommands.end()) {
        delete it->second;
      }

      const std::uint32_t rawCommandId = static_cast<std::uint32_t>(commandId);
      if (static_cast<std::uint8_t>(rawCommandId >> 24u) == commandManager.mSourceId) {
        commandManager.mIdPool.QueueReleasedLowId(rawCommandId & 0x00FFFFFFu);
      }
    }
  }

  void ReservePublishedCommandId(
    CommandManager& commandManager,
    const CmdId commandId
  ) noexcept
  {
    const auto rawCommandId = static_cast<std::uint32_t>(commandId);
    if ((rawCommandId >> 24u) != commandManager.mSourceId) {
      return;
    }
    commandManager.mIdPool.Reserve(rawCommandId & 0x00FFFFFFu);
  }

  /**
   * Advances every command-issue helper to the current beat and then ticks the manager id-pool recycle history.
   */
  void AdvanceCommandIssueHelpersToBeat(
    CommandManager& commandManager,
    const std::int32_t beat
  ) noexcept
  {
    for (auto entry = commandManager.mCommands.begin(); entry != commandManager.mCommands.end();) {
      UserCommandIssueHelper* const helper = entry->second;
      ++entry;
      helper->AdvanceLocalEventsToBeat(beat);
    }

    commandManager.mIdPool.Update();
  }
} // namespace moho
namespace moho
{
  /**
   * Adds `unit` to the helper's newest "select unit" edit for `cmdId`,
   * queueing a fresh one first when the newest edit is anything else.
   */
  void QueueCommandIssueSelectUnitEvent(
    UserCommandIssueHelper* const helper,
    const CmdId cmdId,
    UserUnit* const unit
  )
  {
    ::QueueCommandIssueUnitEvent(*helper, cmdId, ECommandIssueEvent::SelectUnit, unit);
  }

  /**
   * The "deselect unit" twin of `QueueCommandIssueSelectUnitEvent`.
   */
  void QueueCommandIssueDeselectUnitEvent(
    UserCommandIssueHelper* const helper,
    const CmdId cmdId,
    UserUnit* const unit
  )
  {
    ::QueueCommandIssueUnitEvent(*helper, cmdId, ECommandIssueEvent::DeselectUnit, unit);
  }
} // namespace moho

namespace moho
{
  /**
   * Marshals a `DecreaseCommandCount` for `helper`'s own command id through the active sim driver (`sSimDriver`), then
   * records the matching local decrease-count update event against the *cookie the driver returned*.
   */
  void ISSUE_DecreaseCommandCount(
    UserCommandIssueHelper* const helper,
    const int count
  )
  {
    ISTIDriver* const simDriver = WLD_GetDriver();
    const CmdId resultCookie = simDriver->DecreaseCommandCount(helper->mConstantData.cmd, count);
    QueueCommandIssueDecreaseCountEvent(*helper, resultCookie, count);
  }

  bool ui_ShareFactoryAssist = false;
  bool ui_ShareFactoryAssistDisableQueueCopy = false;

  /**
   * Client/UI-side command-issue keystone. Allocates a packed command id from the active session command manager,
   * early-outs when the id's source byte is the 0xFF overflow marker.
   */
  UserCommandIssueHelper* ISSUE_Command(
    const scfa::fastvector<UserUnit*>& units,
    SSTICommandIssueData data,
    const bool clearQueue,
    const bool notifyUi
  )
  {
    CWldSession* const session = WLD_GetActiveSession();
    if (session == nullptr) {
      return nullptr;
    }
    WAYPOINT_OnOrdered(units); // Added in our engine implementation (ui_EngineersFollowWaypoint)

    // Added in our engine implementation (`ui_FactoryPreOrders`): a planned factory is a client-only
    // unit. Its part of the order waits on it for the real factory, and the rest of the selection gets
    // the order without it.
    if (PlannedFactoryManager::AnyPlannedProxyUnit(units)) {
      scfa::fastvector<UserUnit*> proxyUnits{};
      scfa::fastvector<UserUnit*> realUnits{};
      for (UserUnit* const unit : units) {
        (PlannedFactoryManager::IsPlannedProxyUnit(unit) ? proxyUnits : realUnits).push_back(unit);
      }
      (void)PlannedFactoryManager::Get().OnProxyCommand(*session, proxyUnits, data, clearQueue);
      if (!realUnits.empty()) {
        return ISSUE_Command(realUnits, data, clearQueue);
      }
      UI_OnCommandIssued(units, data, clearQueue);
      session->DirtyCommandGraph();
      return nullptr;
    }

    // Added in our engine implementation (`ui_FactoryPreOrders`): an order aimed at a planned factory.
    // An assist goes to an engineer that will build it, a move to its spot; anything else has nothing to
    // aim at.
    if (
      data.mTarget.mType == EAiTargetType::AITARGET_Entity &&
      IsClientOnlyUnitId(static_cast<std::uint32_t>(data.mTarget.mEnt)) &&
      !PlannedFactoryManager::Get().RetargetFromPlannedFactory(*session, data)
    ) {
      return nullptr;
    }

    // Added in our engine implementation (`ui_ShareFactoryAssist`): route factory guard/assist orders to
    // `ISSUE_FactoryCommand` so produced units inherit them. First factory-to-factory assist preserves retail
    // build-queue copying for compatible completed factories unless `ui_ShareFactoryAssistDisableQueueCopy` is enabled.
    if (notifyUi && ui_ShareFactoryAssist && data.mCommandType == EUnitCommandType::UNITCOMMAND_Guard) {
      const RUnitBlueprint* targetFactoryBlueprint = nullptr;
      if (
        !ui_ShareFactoryAssistDisableQueueCopy && clearQueue && data.mTarget.mType == EAiTargetType::AITARGET_Entity
      ) {
        UserEntity* const targetEntity = session->LookupEntityId(static_cast<EntId>(data.mTarget.mEnt));
        UserUnit* const targetUnit = targetEntity != nullptr ? targetEntity->IsUserUnit() : nullptr;
        if (targetUnit != nullptr && targetUnit->mIsFactory && !targetUnit->IsBeingBuilt()) {
          targetFactoryBlueprint =
            targetUnit->mParams.mBlueprint != nullptr ? targetUnit->mParams.mBlueprint->IsUnitBlueprint() : nullptr;
        }
      }

      static const fa::string rallyPointCategory("RALLYPOINT");
      scfa::fastvector_n<UserUnit*, 2> normalUnits{};
      scfa::fastvector_n<UserUnit*, 2> factoryUnits{};
      for (UserUnit* const unit : units) {
        if (unit != nullptr && unit->mIsFactory && unit->IsInCategory(rallyPointCategory)) {
          bool canCopyQueue = false;
          if (targetFactoryBlueprint != nullptr) {
            const RUnitBlueprint* const unitBlueprint =
              unit->mParams.mBlueprint != nullptr ? unit->mParams.mBlueprint->IsUnitBlueprint() : nullptr;
            if (unitBlueprint != nullptr) {
              BVIntSet intersection{};
              (void)unitBlueprint->Economy.CategoryCache.mBits.Intersect(
                &intersection, &targetFactoryBlueprint->Economy.CategoryCache.mBits
              );
              canCopyQueue = intersection.Count() != 0u;
            }
          }
          (canCopyQueue ? normalUnits : factoryUnits).push_back(unit);
        } else {
          normalUnits.push_back(unit);
        }
      }

      if (!factoryUnits.empty()) {
        ISSUE_FactoryCommand(factoryUnits, data, clearQueue);
        if (!normalUnits.empty()) {
          return ISSUE_Command(normalUnits, data, clearQueue, notifyUi);
        }
        return nullptr;
      }
    }

    CommandManager* const commandManager = session->mCommandManager;

    // The playable-rect source behind the terrain resource is the live STIMap in this
    // build; STIMap::IsPlayable is the concrete method dispatched.
    STIMap* const playableMap = session->mWldMap->mTerrainRes->mMap;

    // Allocate the next command id and stamp it into the issue payload.
    std::uint32_t packedCommandId = 0u;
    data.nextCommandId =
      static_cast<std::int32_t>(*AllocatePackedCommandIdFromManager(commandManager, &packedCommandId));
    if ((static_cast<std::uint32_t>(data.nextCommandId) & 0xFF000000u) == 0xFF000000u) {
      return nullptr; // id-pool exhausted for this command source; nothing to issue.
    }

    // No-rush / playability gate. The command is issued unless the target is a
    // concrete, valid point that violates the focus army's no-rush constraints.
    bool shouldIssue = true;
    if (data.mTarget.mType != EAiTargetType::AITARGET_None) {
      const float kInvalidLane = scfa::NaN;
      moho::math::Vector3f targetPoint{kInvalidLane, kInvalidLane, kInvalidLane};

      if (data.mTarget.mType == EAiTargetType::AITARGET_Entity) {
        if (UserEntity* const targetEntity = session->LookupEntityId(static_cast<EntId>(data.mTarget.mEnt))) {
          targetPoint = targetEntity->mVariableData.mCurTransform.pos_;
        }
        // Missing entity leaves the NaN sentinel -> IsValidVector3f() is false.
      } else {
        targetPoint = data.mTarget.mPos;
      }

      const std::int32_t focusArmyIndex = session->FocusArmy;
      if (
        IsValidVector3f(targetPoint) && focusArmyIndex >= 0 &&
        session->userArmies[static_cast<std::size_t>(focusArmyIndex)] != nullptr
      ) {
        const UserArmy* const focusArmy = session->GetFocusArmy();
        const bool insidePlayableArea =
          focusArmy->mVarDat.mUseWholeMap != 0u || playableMap == nullptr || playableMap->IsPlayable(targetPoint);

        if (!insidePlayableArea) {
          shouldIssue = false;
        } else if (focusArmy->mVarDat.mNoRushTimer > 0) {
          const float deltaX = (focusArmy->mVarDat.mArmyStart.x + focusArmy->mVarDat.mNoRushOffset.x) - targetPoint.x;
          const float deltaZ = (focusArmy->mVarDat.mArmyStart.y + focusArmy->mVarDat.mNoRushOffset.y) - targetPoint.z;
          const float noRushDistance = std::sqrt((deltaX * deltaX) + (deltaZ * deltaZ));
          if (noRushDistance > focusArmy->mVarDat.mNoRushRadius) {
            shouldIssue = false;
          }
        }
      }
    }

    if (!shouldIssue) {
      return nullptr; // No-rush rejection; the by-value `data` destructs on return.
    }

    // A replay viewer can focus an army and select its units, but issues nothing: no pre-orders there.
    const bool routePreOrders = (ui_TransportPreOrders != 0) && !session->IsReplay &&
      (data.mCommandType != EUnitCommandType::UNITCOMMAND_TransportUnloadSpecificUnits) &&
      (data.mCommandType != EUnitCommandType::UNITCOMMAND_DetachFromTransport);

    scfa::fastvector<UserUnit*> simUnits{};
    const scfa::fastvector<UserUnit*>* commandUnits = &units;

    if (routePreOrders) {
      // Added in our engine implementation: If any units are currently attached to a transport (and
      // not PODs/Carriers), in vanilla SupCom lockstep sim (SimPrivate.h) carried units cannot
      // receive commands. We route transport passengers into client-side pre-orders that dispatch on
      // disembark.
      scfa::fastvector<UserUnit*> attachedUnits{};
      static const fa::string kTransportCategory("TRANSPORTATION");
      static const fa::string kCarrierCategory("CARRIER");
      static const fa::string kPodCategory("POD");

      for (UserUnit* const unit : units) {
        if (unit == nullptr) {
          continue;
        }
        UserEntity* const parent = unit->GetAttachmentParent();
        if (
          parent != nullptr && parent->IsInCategory(kTransportCategory) && !parent->IsInCategory(kCarrierCategory) &&
          !unit->IsInCategory(kPodCategory)
        ) {
          attachedUnits.push_back(unit);
        } else {
          simUnits.push_back(unit);
        }
      }

      if (!attachedUnits.empty()) {
        scfa::Logf(
          "[TransportPreOrders] Queuing cmd=%d for %zu attached unit(s) at (%.1f, %.1f, %.1f) clear=%d",
          static_cast<int>(data.mCommandType),
          attachedUnits.size(),
          data.mTarget.mPos.x,
          data.mTarget.mPos.y,
          data.mTarget.mPos.z,
          clearQueue ? 1 : 0
        );
        // When units on the ground share the order, the cargo part gets an id of its own: with the
        // shared id, deleting or dragging it would find the ground units' command first and never
        // reach the pre-order.
        SSTICommandIssueData preOrder = data;
        if (!simUnits.empty()) {
          preOrder.nextCommandId = 0;
        }
        UserUnit::QueueTransportPreOrders(attachedUnits, preOrder, clearQueue);
      }

      if (!attachedUnits.empty() && simUnits.empty()) {
        if (notifyUi) {
          UI_OnCommandIssued(units, data, clearQueue);
        }
        session->DirtyCommandGraph();
        return nullptr;
      }

      commandUnits = &simUnits;
    }

    // Added in our engine implementation (`ui_QueueOverDying`): a building over a dying structure waits on this client
    // until the body is gone, and so does what its units are told with Shift after it.
    scfa::fastvector<UserUnit*> readyUnits{};
    if (notifyUi && !session->IsReplay && UserUnit::HoldOrder(*session, *commandUnits, data, clearQueue, readyUnits)) {
      if (readyUnits.empty()) {
        UI_OnCommandIssued(units, data, clearQueue);
        session->DirtyCommandGraph();
        return nullptr;
      }
      commandUnits = &readyUnits;
    }

    // The driver returns the beat that acknowledges this issue. Queue edits and
    // the helper's retirement use that beat, while the published command keeps
    // its packed source/id identity.
    BVSet<EntId, EntIdUniverse> issuedEntitySet{};
    func_DecodeEntIdSet(issuedEntitySet, *commandUnits);

    const CmdId issueBeat = WLD_GetDriver()->IssueCommand(issuedEntitySet, data, clearQueue);

    // Publish the constant command descriptor and find/create its helper.
    SSTICommandConstantData commandConstantData{};
    InitializePublishedCommandDescriptorFromIssueData(&commandConstantData, &data);

    UserCommandIssueHelper* const commandHelper =
      FindOrCreateCommandIssueHelper(*commandManager, commandConstantData, 1u, issueBeat);

    // Overwrite the helper's variable payload from the issue data and mark dirty.
    commandHelper->mVariableData = SSTICommandVariableData(data);
    commandHelper->mVariableDataDirty = 1u;

    // Enqueue the published command into each selected unit's command manager.
    //
    // The ~500-order queue cap: a command that replaces the queue always goes
    // through because it wipes it first, one that appends is refused. Read as a
    // constant "a command was issued" the >500 branch becomes the same as the
    // other one and the cap does nothing.
    //
    // UI contract needs it: `commandmode.lua:OnCommandIssued` ends command
    // mode on exactly `command.Clear` (identically in all three shipped
    // variants - lua.nx2, lua.nx5 and faforever.faf). Notifying `true`
    // unconditionally tore down build mode on the first structure of a
    // shift-held run, so every further placement needed another trip to the
    // construction panel - even though this call already had the right
    // answer: the run's own log shows twenty `BuildMobile` orders issued with
    // `clear=0` while the notification said otherwise.
    for (UserUnit* const unit : *commandUnits) {
      UserCommandQueue* const unitManager = unit->GetCommandQueue();
      if (unitManager == nullptr) {
        continue;
      }

      if (GetUserUnitManagerQueueSize(unitManager) > 500 && !clearQueue) {
        continue;
      }

      if (clearQueue) {
        ResetUserUnitManagerState(unitManager, issueBeat);
      }
      // The add's last argument is `data.mIndex`, not the clear
      // flag; -1 appends.
      UserUnitManagerAdd(unitManager, commandHelper, issueBeat, data.mIndex);
    }

    // Added in our engine implementation (`ui_FactoryPreOrders`): an engineer's factory order makes
    // a planned factory.
    if (data.mCommandType == EUnitCommandType::UNITCOMMAND_BuildMobile && IsFactoryPreOrdersEnabled()) {
      PlannedFactoryManager::Get().OnBuildOrderIssued(
        *session,
        *commandUnits,
        static_cast<std::int32_t>(commandConstantData.cmd),
        data.mBlueprint,
        Vector3f{data.mTarget.mPos.x, data.mTarget.mPos.y, data.mTarget.mPos.z}
      );
    }

    if (notifyUi) {
      UI_OnCommandIssued(units, data, clearQueue);
    }
    session->DirtyCommandGraph();
    return commandHelper;
  }
} // namespace moho

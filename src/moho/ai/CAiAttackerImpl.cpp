// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ai/CAiAttackerImpl.h"
#include "moho/unit/CUnitMotion.h"
#include "moho/core/PartSlab.h"
#include "legacy/math/X87Math.h"

#include <utility>
#include <typeinfo>

#include "scfa/core/reflection/Reflection.h"
#include "moho/console/CConCommand.h"
#include "moho/ai/EAiAttackerEvent.h"
#include "moho/ai/CAiReconDBImpl.h"
#include "moho/ai/CAiTarget.h"
#include "moho/ai/IAiAttacker.h"
#include "moho/ai/NavigatorsAhead.h"
#include "moho/command/SSTICommandIssueData.h"
#include "moho/entity/EntityCategoryReflection.h"
#include "moho/entity/CollisionBeamEntity.h"
#include "moho/math/QuaternionMath.h"
#include "moho/math/Vector3f.h"
#include "moho/math/Segment3.h"
#include "moho/misc/Listener.h"
#include "moho/projectile/Projectile.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/script/CScriptObject.h"
#include "moho/script/CScriptEvent.h"
#include "moho/entity/Entity.h"
#include "moho/sim/CArmyImpl.h"
#include "moho/sim/FafGameVersion.h"
#include "moho/sim/ReconBlip.h"
#include "moho/sim/RRuleGameRules.h"
#include "moho/sim/CSimConCommand.h"
#include "moho/sim/CSimConVarBase.h"
#include "moho/sim/CSimConVarInstanceBase.h"
#include "moho/sim/Sim.h"
#include "moho/sim/SimConVarAccess.h"
#include "moho/sim/SimDebugCommandRegistrations.h"
#include "moho/sim/COGrid.h"
#include "moho/sim/STIMap.h"
#include "moho/collision/CColPrimitiveBase.h"
#include "moho/task/CTaskThread.h"
#include "moho/task/CTask.h"
#include "moho/task/CTaskThreadWeakPtrReflection.h"
#include "moho/ai/CAiBrain.h"
#include "moho/ai/LAiAttackerImpl.h"
#include "moho/unit/core/Unit.h"
#include "moho/unit/CUnitCommand.h"
#include "moho/unit/CUnitCommandQueue.h"
#include "moho/lua/CScrLuaBinder.h"
#include "moho/lua/CScrLuaClassBinder.h"
#include "moho/lua/CScrLuaInitForm.h"
#include "moho/lua/CScrLuaObjectFactory.h"
#include "moho/lua/SCR_FromLua.h"
#include "moho/unit/core/Unit.h"
#include "moho/unit/core/UnitWeapon.h"
#include "moho/unit/tasks/CAcquireTargetTask.h"
#include "lua/LuaObject.h"
#include "scfa/core/utils/Global.h"
#include "legacy/containers/Vector.h"

#include <cmath>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <new>

using namespace moho;

namespace moho
{
  int cfunc_CAiAttackerImplGetUnit(lua_State* luaState);
  int cfunc_CAiAttackerImplGetUnitL(LuaPlus::LuaState* state);
  int cfunc_CAiAttackerImplAttackerWeaponsBusy(lua_State* luaState);
  int cfunc_CAiAttackerImplAttackerWeaponsBusyL(LuaPlus::LuaState* state);
  int cfunc_CAiAttackerImplGetWeaponCount(lua_State* luaState);
  int cfunc_CAiAttackerImplGetWeaponCountL(LuaPlus::LuaState* state);
  int cfunc_CAiAttackerImplSetDesiredTarget(lua_State* luaState);
  int cfunc_CAiAttackerImplSetDesiredTargetL(LuaPlus::LuaState* state);
  int cfunc_CAiAttackerImplGetDesiredTarget(lua_State* luaState);
  int cfunc_CAiAttackerImplGetDesiredTargetL(LuaPlus::LuaState* state);
  int cfunc_CAiAttackerImplStop(lua_State* luaState);
  int cfunc_CAiAttackerImplStopL(LuaPlus::LuaState* state);
  int cfunc_CAiAttackerImplCanAttackTarget(lua_State* luaState);
  int cfunc_CAiAttackerImplCanAttackTargetL(LuaPlus::LuaState* state);
  int cfunc_CAiAttackerImplFindBestEnemy(lua_State* luaState);
  int cfunc_CAiAttackerImplFindBestEnemyL(LuaPlus::LuaState* state);
  int cfunc_CAiAttackerImplGetTargetWeapon(lua_State* luaState);
  int cfunc_CAiAttackerImplGetTargetWeaponL(LuaPlus::LuaState* state);
  int cfunc_CAiAttackerImplGetPrimaryWeapon(lua_State* luaState);
  int cfunc_CAiAttackerImplGetPrimaryWeaponL(LuaPlus::LuaState* state);
  int cfunc_CAiAttackerImplGetMaxWeaponRange(lua_State* luaState);
  int cfunc_CAiAttackerImplGetMaxWeaponRangeL(LuaPlus::LuaState* state);
  int cfunc_CAiAttackerImplIsTooClose(lua_State* luaState);
  int cfunc_CAiAttackerImplIsTooCloseL(LuaPlus::LuaState* state);
  int cfunc_CAiAttackerImplIsWithinAttackRange(lua_State* luaState);
  int cfunc_CAiAttackerImplIsWithinAttackRangeL(LuaPlus::LuaState* state);
  int cfunc_CAiAttackerImplIsTargetExempt(lua_State* luaState);
  int cfunc_CAiAttackerImplIsTargetExemptL(LuaPlus::LuaState* state);
  int cfunc_CAiAttackerImplHasSlavedTarget(lua_State* luaState);
  int cfunc_CAiAttackerImplHasSlavedTargetL(LuaPlus::LuaState* state);
  int cfunc_CAiAttackerImplResetReportingState(lua_State* luaState);
  int cfunc_CAiAttackerImplResetReportingStateL(LuaPlus::LuaState* state);
  int cfunc_CAiAttackerImplForceEngage(lua_State* luaState);
  int cfunc_CAiAttackerImplForceEngageL(LuaPlus::LuaState* state);

  bool AI_TestForTerrainBlockage(
    const Unit* unit,
    const moho::math::Vector3f& targetPosition,
    ERuleBPUnitWeaponBallisticArc ballisticArc
  );
} // namespace moho

namespace
{
  constexpr const char* kAiAttackerImplLuaClassName = "CAiAttackerImpl";
  constexpr const char* kAiAttackerImplGetUnitName = "GetUnit";
  constexpr const char* kAiAttackerImplGetUnitHelpText = "Returns the unit this attacker is bound to.";
  constexpr const char* kAiAttackerImplAttackerWeaponsBusyName = "AttackerWeaponsBusy";
  constexpr const char* kAiAttackerImplAttackerWeaponsBusyHelpText =
    "Returns if the attacker has any weapon that is currently attacking any enemies";
  constexpr const char* kAiAttackerImplGetWeaponCountName = "GetWeaponCount";
  constexpr const char* kAiAttackerImplGetWeaponCountHelpText = "Return the count of weapons";
  constexpr const char* kAiAttackerImplSetDesiredTargetName = "SetDesiredTarget";
  constexpr const char* kAiAttackerImplSetDesiredTargetHelpText = "Set the desired target";
  constexpr const char* kAiAttackerImplGetDesiredTargetName = "GetDesiredTarget";
  constexpr const char* kAiAttackerImplGetDesiredTargetHelpText = "Get the desired target";
  constexpr const char* kAiAttackerImplStopName = "Stop";
  constexpr const char* kAiAttackerImplStopHelpText = "Stop the attacker";
  constexpr const char* kAiAttackerImplCanAttackTargetName = "CanAttackTarget";
  constexpr const char* kAiAttackerImplCanAttackTargetHelpText =
    "Loop through the weapons to see if the target can be attacked";
  constexpr const char* kAiAttackerImplFindBestEnemyName = "FindBestEnemy";
  constexpr const char* kAiAttackerImplFindBestEnemyHelpText = "Find the best enemy target for a weapon";
  constexpr const char* kAiAttackerImplGetTargetWeaponName = "GetTargetWeapon";
  constexpr const char* kAiAttackerImplGetTargetWeaponHelpText =
    "Loop through the weapons to find one that we can use to attack target";
  constexpr const char* kAiAttackerImplGetPrimaryWeaponName = "GetPrimaryWeapon";
  constexpr const char* kAiAttackerImplGetPrimaryWeaponHelpText = "Loop through the weapons to find our primary weapon";
  constexpr const char* kAiAttackerImplGetMaxWeaponRangeName = "GetMaxWeaponRange";
  constexpr const char* kAiAttackerImplGetMaxWeaponRangeHelpText =
    "Loop through the weapons to find the weapon with the longest range that is not manual fire";
  constexpr const char* kAiAttackerImplIsTooCloseName = "IsTooClose";
  constexpr const char* kAiAttackerImplIsTooCloseHelpText = "Check if the target is too close to our weapons";
  constexpr const char* kAiAttackerImplIsWithinAttackRangeName = "IsWithinAttackRange";
  constexpr const char* kAiAttackerImplIsWithinAttackRangeHelpText = "Check if the target is within any weapon range";
  constexpr const char* kAiAttackerImplIsTargetExemptName = "IsTargetExempt";
  constexpr const char* kAiAttackerImplIsTargetExemptHelpText = "Check if the target is exempt from being attacked";
  constexpr const char* kAiAttackerImplHasSlavedTargetName = "HasSlavedTarget";
  constexpr const char* kAiAttackerImplHasSlavedTargetHelpText =
    "Check if the attack has a slaved weapon that currently has a target";
  constexpr const char* kAiAttackerImplResetReportingStateName = "ResetReportingState";
  constexpr const char* kAiAttackerImplResetReportingStateHelpText = "Reset reporting state";
  constexpr const char* kAiAttackerImplForceEngageName = "ForceEngage";
  constexpr const char* kAiAttackerImplForceEngageHelpText = "Force to engage enemy target";
  constexpr const char* kLuaExpectedArgsWarning = "%s\n  requires %d args, but got %d";

  constexpr EAiAttackerEvent kAiAttackerEventCanTarget = static_cast<EAiAttackerEvent>(0x9);
  constexpr const char* kEngineerCategoryName = "ENGINEER";
  constexpr std::array<float, 4> kBallisticArcHeightFactors{
    0.70700002f,
    0.29300001f,
    -0.29300001f,
    -0.70700002f,
  };
  std::int32_t gRecoveredCScrLuaMetatableFactoryCAiAttackerImplIndex = 0;
  [[maybe_unused]] moho::CScrLuaInitForm* gRecoveredSimLuaInitFormPrev_off_F59A00 = nullptr;
  [[maybe_unused]] moho::CScrLuaInitForm* gRecoveredSimLuaInitFormAnchor_off_F599F0 = nullptr;

  [[nodiscard]] CAiTarget BuildClearedTarget()
  {
    CAiTarget target{};
    target.targetType = EAiTargetType::AITARGET_None;
    target.targetEntity.ClearLinkState();
    target.targetPoint = -1;
    target.targetIsMobile = false;
    return target;
  }

  /**
   * One terrain line test of `AI_TestForTerrainBlockage`. The line is built from the `Segment3f` of `start -> end`: it
   * starts at `Origin - Direction * Extent` and runs `Extent * 2` along `Direction`.
   */
  [[nodiscard]] bool TerrainBlocksSegment(
    const CHeightField& heightField,
    const moho::math::Vector3f& start,
    const moho::math::Vector3f& end,
    CColHitResult& hit
  )
  {
    const moho::math::Segment3f segment = moho::math::MakeSegment3fFromEndpoints(start, end);

    GeomLine3 line{};
    line.pos.x = segment.Origin.x - (segment.Direction.x * segment.Extent);
    line.pos.y = segment.Origin.y - (segment.Direction.y * segment.Extent);
    line.pos.z = segment.Origin.z - (segment.Direction.z * segment.Extent);
    line.dir = segment.Direction;
    line.closest = 0.0f;
    line.farthest = segment.Extent * 2.0f;

    const moho::math::Vector3f hitPoint = heightField.Intersection(line, &hit);
    if (IsValidVector3f(hitPoint)) {
      hit.hitKind = 1;
    }

    const moho::math::Vector3f span{start.x - end.x, start.y - end.y, start.z - end.z};
    return IsValidVector3f(hitPoint) &&
      std::sqrt(((span.z * span.z) + (span.y * span.y)) + (span.x * span.x)) >= hit.distance;
  }

  /**
   * Updates acquire-target task pending-frame countdown and unstages its thread
   * when schedule changes require immediate processing.
   */
  void RefreshAcquireTargetTaskScheduling(
    CAcquireTargetTask* const task
  )
  {
    if (task == nullptr || task->mWeapon == nullptr) {
      return;
    }

    int pendingFrames = 0;
    CAiTarget* const desiredTarget = (task->mAttacker != nullptr) ? task->mAttacker->GetDesiredTarget() : nullptr;

    if (desiredTarget != nullptr && desiredTarget->targetType == EAiTargetType::AITARGET_None) {
      if (
        task->mWeapon->mWeaponBlueprint != nullptr && task->mWeapon->mWeaponBlueprint->AutoInitiateAttackCommand != 0u
      ) {
        pendingFrames = 2;
      } else {
        const float checkInterval =
          (task->mWeapon->mWeaponBlueprint != nullptr) ? task->mWeapon->mWeaponBlueprint->TargetCheckInterval : 0.0f;
        const int roundedFrames = fa::CeilToIntX87(checkInterval * 10.0f);
        pendingFrames = (roundedFrames > 1) ? roundedFrames : 1;
      }
    }

    CTaskThread* const ownerThread = task->mOwnerThread;
    if (ownerThread == nullptr) {
      return;
    }

    ownerThread->SetPendingFrames(pendingFrames);
    if (ownerThread->mStaged) {
      ownerThread->Unstage();
    }
  }

  [[nodiscard]] CAcquireTargetTask* FindAcquireTaskForWeapon(
    fa::vector<CAcquireTargetTask*>& tasks,
    UnitWeapon* const weapon
  ) noexcept
  {
    for (CAcquireTargetTask* const task : tasks) {
      if (task != nullptr && task->mWeapon == weapon) {
        return task;
      }
    }
    return nullptr;
  }

  template <CScrLuaInitForm* (*Target)()>
  [[nodiscard]] CScrLuaInitForm* ForwardAiAttackerLuaThunk() noexcept
  {
    return Target();
  }

  template <std::int32_t* TargetIndex>
  int RegisterRecoveredFactoryIndex() noexcept
  {
    const int index = moho::CScrLuaObjectFactory::AllocateFactoryObjectIndex();
    *TargetIndex = index;
    return index;
  }

  void RequireLuaArgCount(
    LuaPlus::LuaState* const state,
    const char* const helpText,
    const int expectedArgs
  )
  {
    if (!state || !state->m_state) {
      return;
    }

    const int argumentCount = lua_gettop(state->m_state);
    if (argumentCount != expectedArgs) {
      LuaPlus::LuaState::Error(state, kLuaExpectedArgsWarning, helpText, expectedArgs, argumentCount);
    }
  }

  [[nodiscard]] CAiAttackerImpl* ResolveAiAttackerLuaSelf(
    LuaPlus::LuaState* const state,
    const char* const helpText
  )
  {
    if (!state || !state->m_state) {
      return nullptr;
    }

    RequireLuaArgCount(state, helpText, 1);
    const LuaPlus::LuaObject selfObject(LuaPlus::LuaStackObject(state, 1));
    return SCR_FromLua_CAiAttackerImpl(selfObject, state);
  }

  [[nodiscard]] CAiAttackerImpl* ResolveAiAttackerLuaSelfWithTargetArg(
    LuaPlus::LuaState* const state,
    const char* const helpText,
    CAiTarget& outTarget
  )
  {
    if (!state || !state->m_state) {
      return nullptr;
    }

    RequireLuaArgCount(state, helpText, 2);
    const LuaPlus::LuaObject selfObject(LuaPlus::LuaStackObject(state, 1));
    CAiAttackerImpl* const attacker = SCR_FromLua_CAiAttackerImpl(selfObject, state);
    const LuaPlus::LuaObject targetObject(LuaPlus::LuaStackObject(state, 2));
    SCR_FromLuaCopy_CAiTarget(outTarget, targetObject);
    return attacker;
  }

  struct CAiAttackerImplLuaFunctionThunksBootstrap
  {
    CAiAttackerImplLuaFunctionThunksBootstrap()
    {
      (void)moho::register_CAiAttackerImplLuaInitFormAnchor();
      (void)moho::register_CAiAttackerImplGetUnit_LuaFuncDef();
      (void)moho::register_CAiAttackerImplAttackerWeaponsBusy_LuaFuncDef();
      (void)moho::register_CAiAttackerImplGetWeaponCount_LuaFuncDef();
      (void)moho::register_CAiAttackerImplSetDesiredTarget_LuaFuncDef();
      (void)moho::register_CAiAttackerImplGetDesiredTarget_LuaFuncDef();
      (void)moho::register_CAiAttackerImplStop_LuaFuncDef();
      (void)moho::register_CAiAttackerImplCanAttackTarget_LuaFuncDef();
      (void)moho::register_CAiAttackerImplFindBestEnemy_LuaFuncDef();
      (void)moho::register_CAiAttackerImplGetTargetWeapon_LuaFuncDef();
      (void)moho::register_CAiAttackerImplGetPrimaryWeapon_LuaFuncDef();
      (void)moho::register_CAiAttackerImplGetMaxWeaponRange_LuaFuncDef();
      (void)moho::register_CAiAttackerImplIsWithinAttackRange_LuaFuncDef();
      (void)moho::register_CAiAttackerImplIsTooClose_LuaFuncDef();
      (void)moho::register_CAiAttackerImplIsTargetExempt_LuaFuncDef();
      (void)moho::register_CAiAttackerImplHasSlavedTarget_LuaFuncDef();
      (void)moho::register_CAiAttackerImplResetReportingState_LuaFuncDef();
      (void)moho::register_CAiAttackerImplForceEngage_LuaFuncDef();
      (void)moho::register_CScrLuaMetatableFactory_CAiAttackerImpl_Index();
    }
  };

  [[maybe_unused]] CAiAttackerImplLuaFunctionThunksBootstrap gCAiAttackerImplLuaFunctionThunksBootstrap;
} // namespace

/**
 * Deletes the owned acquire-target tasks, destroys the owned task thread and
 * deletes the owned weapons.
 */
CAiAttackerImpl::~CAiAttackerImpl()
{
  auto* const view = this;

  // Delete owned CAcquireTargetTask* entries via their virtual dtor.
  // For default-constructed CAiAttackerImpl (mTasks empty), this loop
  // body is skipped.
  if (!view->mTasks.empty()) {
    for (CAcquireTargetTask* const task : view->mTasks) {
      delete task;
    }
  }

  // The returned detached CTaskStage* is discarded.
  if (CTaskThread* const ownedThread = view->mThread.GetObjectPtr()) {
    ownedThread->Destroy();
  }

  // Delete owned UnitWeapon* entries via their virtual dtor.
  if (!view->mWeapons.empty()) {
    for (UnitWeapon* const weapon : view->mWeapons) {
      delete weapon;
    }
  }
}

/**
 * Runs both base constructors (the `IAiAttacker` listener ring self-linked, then `CScriptObject`), then the
 * members: `mUnit` null, `mStage` constructed, both vectors, `mThread` and `mDesiredTarget` empty.
 */
CAiAttackerImpl::CAiAttackerImpl() noexcept
{
  // CAiTarget mDesiredTarget. Its default constructor leaves every
  // field zero, which is a real source line and so stays here.
  mDesiredTarget.targetPoint = -1;
}

void CAiAttackerImpl::MemberConstruct(
  scfa::ReadArchive&,
  const int,
  const scfa::RRef&,
  scfa::SerConstructResult& result
)
{
  result.SetUnowned(scfa::MakeRRef(new CAiAttackerImpl()), 0u);
}

namespace moho
{
  struct CAiAttackerImplConstruct : scfa::SerConstructHelper<CAiAttackerImpl>
  {};
} // namespace moho

namespace
{
  moho::CAiAttackerImplConstruct gCAiAttackerImplConstruct;
} // namespace

/**
 * Gameplay constructor: same lane initialization as the deserialization ctor,
 * then binds the owning unit and starts the attacker's task thread.
 */
CAiAttackerImpl::CAiAttackerImpl(
  Unit* const unit
)
  : CAiAttackerImpl()
{
  auto* const view = this;
  view->mUnit = unit;
  view->mReportingState = static_cast<EAiAttackerEvent>(State::AAS_CannotTarget);

  // The dispatch is owned by the thread (`own = true`), so the thread deletes
  // it.
  CAiBrain* const brain = unit->ArmyRef->GetArmyBrain();
  auto* const dispatch = new LAiAttackerImpl(this);
  CTaskThread* const thread = CTask::CreateTaskThread(dispatch, brain->mReservedThreadStage, true);
  (void)RelinkWeakPtrCTaskThread(&view->mThread, thread);
}

/**
 * Allocates one `CAiAttackerImpl` bound to `unit`, or returns
 * null when the allocation fails.
 */
moho::CAiAttackerImpl* moho::AI_CreateAttacker(
  Unit* const unit
)
{
  return new CAiAttackerImpl(unit);
}

/**
 * Broadcasts `OnDestroy` to each live weapon script-object lane.
 */
void CAiAttackerImpl::WeaponsOnDestroy()
{
  const auto* const view = this;
  for (UnitWeapon* const weapon : view->mWeapons) {
    if (weapon) {
      (void)weapon->RunScript("OnDestroy");
    }
  }
}

/**
 * Returns the owning attacker unit pointer lane.
 */
Unit* CAiAttackerImpl::GetUnit()
{
  return this->mUnit;
}

/**
 * Reports whether any weapon currently carries a non-empty target type.
 */
bool CAiAttackerImpl::WeaponsBusy()
{
  const auto* const view = this;
  for (const UnitWeapon* const weapon : view->mWeapons) {
    if (weapon && weapon->mTarget.targetType != EAiTargetType::AITARGET_None) {
      return true;
    }
  }
  return false;
}

/**
 * Returns the embedded task-stage lane used by attacker worker tasks.
 */
CTaskStage* CAiAttackerImpl::GetTaskStage()
{
  return &this->mStage;
}

/**
 * Allocates one weapon for this attacker, binds task threads for fire/target
 * control, and stores the weapon/task lanes into attacker-owned vectors.
 */
UnitWeapon* CAiAttackerImpl::CreateWeapon(
  RUnitBlueprintWeapon* const weaponBlueprint
)
{
  auto* const view = this;
  const int weaponIndex = static_cast<int>(view->mWeapons.size());

  UnitWeapon* weapon = static_cast<UnitWeapon*>(SCFA_PART_SLAB_RAW_NEW(UnitWeapon));
  weapon = new (weapon) UnitWeapon(this, weaponBlueprint, weaponIndex);

  view->mWeapons.push_back(weapon);
#if SCFA_ARCH_64BIT
  // Added in our engine implementation (sim_MotionSleep): the unit's motion notes again whether a weapon is
  // slaved to the body.
  if (CUnitMotion* const motion = view->mUnit != nullptr ? view->mUnit->UnitMotion : nullptr; motion != nullptr) {
    motion->mSlavedWeaponHint = 0u;
  }
#endif

  if (weaponBlueprint->ManualFire == 0u) {
    CAcquireTargetTask* const task = new CAcquireTargetTask(weapon, this);
    (void)CTask::CreateTaskThread(task, &view->mStage, false);
    view->mTasks.push_back(task);
  }

  view->mUnit->NeedSyncGameData = true;

  return weapon;
}

/**
 * Returns the current attacker weapon vector length.
 */
int CAiAttackerImpl::GetWeaponCount()
{
  return static_cast<int>(this->mWeapons.size());
}

/**
 * Returns one attacker weapon by index and raises fatal error for invalid
 * index lanes.
 */
UnitWeapon* CAiAttackerImpl::GetWeapon(
  const int index
)
{
  const auto* const view = this;
  const unsigned int weaponCount = static_cast<unsigned int>(view->mWeapons.size());
  const unsigned int weaponIndex = static_cast<unsigned int>(index);
  if (weaponIndex >= weaponCount) {
    scfa::Die("Wrong weapon index %i supplied to AttackerGetWeaponByIndex.", index);
    return nullptr;
  }

  return view->mWeapons[static_cast<std::size_t>(weaponIndex)];
}

/**
 * Stores desired-target state, clears per-weapon active targets, refreshes
 * acquire-task scheduling, and emits `CannotTarget` when state was previously set.
 */
void CAiAttackerImpl::SetDesiredTarget(
  CAiTarget* const target
)
{
  auto* const view = this;
  view->mDesiredTarget = (target != nullptr) ? *target : BuildClearedTarget();

  const CAiTarget clearedTarget = BuildClearedTarget();
  const bool hasDesiredTarget = (target != nullptr) && target->HasTarget();

  for (UnitWeapon* const weapon : view->mWeapons) {
    if (weapon == nullptr) {
      continue;
    }

    CAiTarget weaponTarget = clearedTarget;
    weapon->SetTarget(&weaponTarget);

    if (weapon->mWeaponBlueprint != nullptr && weapon->mWeaponBlueprint->NeedPrep != 0u && hasDesiredTarget) {
      weapon->NotifyOnGotTarget();
    }
  }

  for (CAcquireTargetTask* const task : view->mTasks) {
    RefreshAcquireTargetTaskScheduling(task);
  }

  constexpr auto cannotTarget = static_cast<EAiAttackerEvent>(State::AAS_CannotTarget);
  if (view->mReportingState != cannotTarget) {
    view->mReportingState = cannotTarget;
    BroadcastEvent(cannotTarget);
  }
}

/**
 * Returns the owned desired-target payload lane.
 */
CAiTarget* CAiAttackerImpl::GetDesiredTarget()
{
  return &this->mDesiredTarget;
}

/**
 * Broadcasts `OnHaltFire` to each live weapon script-object lane.
 */
void CAiAttackerImpl::OnWeaponHaltFire()
{
  const auto* const view = this;
  for (UnitWeapon* const weapon : view->mWeapons) {
    if (weapon) {
      (void)weapon->RunScript("OnHaltFire");
    }
  }
}

/**
 * Returns true when any owned weapon can attack the provided target payload.
 */
bool CAiAttackerImpl::CanAttackTarget(
  CAiTarget* const target
)
{
  const auto* const view = this;
  if (!view->mUnit || view->mUnit->IsBeingBuilt()) {
    return false;
  }

  for (UnitWeapon* const weapon : view->mWeapons) {
    if (UnitWeapon::CanAttackTarget(target, weapon)) {
      return true;
    }
  }

  return false;
}

/**
 * Tests one entity against each owned weapon's target-point eligibility and
 * returns true when any weapon can pick that target.
 */
bool CAiAttackerImpl::PickTarget(
  Entity* const targetEntity
)
{
  const auto* const view = this;
  if (targetEntity == nullptr || !view->mUnit || view->mUnit->IsBeingBuilt()) {
    return false;
  }

  for (UnitWeapon* const weapon : view->mWeapons) {
    if (WeaponCanAttackEntityTarget(targetEntity, weapon)) {
      return true;
    }
  }

  return false;
}

/**
 * Tests direct or ballistic quarter-segment lanes from the firing unit to `targetPosition` against terrain-heightfield
 * intersections.
 */
bool moho::AI_TestForTerrainBlockage(
  const Unit* const unit,
  const moho::math::Vector3f& targetPosition,
  const ERuleBPUnitWeaponBallisticArc ballisticArc
)
{
  if (unit->mVarDat.mLayerMask == LAYER_Air) {
    return false;
  }

  CColHitResult hit{};
  hit.distance = scfa::NaN;
  hit.v1 = scfa::NaN;
  hit.hitKind = 0;

  moho::math::Vector3f unitTop = unit->GetPosition();
  moho::math::Vector3f adjustedTarget = targetPosition;
  unitTop.y = (unit->GetBlueprint()->mSizeZ * 2.0f) + unitTop.y;
  adjustedTarget.y += 0.25f;

  const CHeightField& heightField = *unit->SimulationRef->mMapData->mHeightField;

  if (ballisticArc == RULEUBA_None) {
    return TerrainBlocksSegment(heightField, unitTop, adjustedTarget, hit);
  }

  const moho::math::Vector3f quarterDelta{
    (adjustedTarget.x - unitTop.x) * 0.25f,
    (adjustedTarget.y - unitTop.y) * 0.25f,
    (adjustedTarget.z - unitTop.z) * 0.25f,
  };
  const float quarterDistance = std::sqrt(
    ((quarterDelta.z * quarterDelta.z) + (quarterDelta.y * quarterDelta.y)) + (quarterDelta.x * quarterDelta.x)
  );

  moho::math::Vector3f previousPos = unitTop;
  for (const float arcFactor : kBallisticArcHeightFactors) {
    // (factor * quarterDistance) * scale, with the low arc (== 1) scaled by 0.5
    // and every other arc by 2.0.
    const float arcScale = (ballisticArc == RULEUBA_LowArc) ? 0.5f : 2.0f;
    const moho::math::Vector3f currentPos{
      previousPos.x + quarterDelta.x,
      (arcFactor * quarterDistance * arcScale) + (previousPos.y + quarterDelta.y),
      previousPos.z + quarterDelta.z,
    };

    if (TerrainBlocksSegment(heightField, previousPos, currentPos, hit)) {
      return true;
    }

    previousPos = currentPos;
  }

  return false;
}

bool moho::sim_TargetRayLast = true;
moho::TConVar<bool> gTConVar_sim_TargetRayLast(
  "sim_TargetRayLast",
  "A weapon that looks for a target tests its line of fire against the ground only for a unit it would take, and looks "
  "a unit's blip up only within range (same targets).",
  &moho::sim_TargetRayLast
);

bool moho::sim_TargetRayLastCheck = false;
moho::TConVar<bool> gTConVar_sim_TargetRayLastCheck(
  "sim_TargetRayLastCheck",
  "With sim_TargetRayLast, also choose every target the plain way and log a TARGETRAY mismatch when they differ (slow; "
  "for tests).",
  &moho::sim_TargetRayLastCheck
);

/**
 * Scores candidate enemy entities in `entities` and returns the highest
 * priority/closest eligible target for `weapon`.
 */
Entity* CAiAttackerImpl::FindBestEnemy(
  UnitWeapon* const weapon,
  scfa::core::FastVectorN<WeakPtr<Entity>, 20>* const entities,
  const float range,
  const bool use3DDistance
)
{
  if (!sim_TargetRayLast) {
    return FindBestEnemyBy<false>(weapon, entities, range, use3DDistance);
  }
  if (sim_TargetRayLastCheck && mUnit != nullptr && mUnit->SimulationRef != nullptr) {
    // A unit on the seabed draws a random target point, so the second search starts from the first one's random state,
    // has to leave the same one behind, and the game goes on with the first one's.
    static std::uint64_t sCompared = 0u;
    CRandomStream& random = *mUnit->SimulationRef->mRngState;
    const CRandomStream before = random;
    Entity* const best = FindBestEnemyBy<true>(weapon, entities, range, use3DDistance);
    const CRandomStream after = random;
    random = before;
    const Entity* const plain = FindBestEnemyBy<false>(weapon, entities, range, use3DDistance);
    const bool sameDraws = random.twister.k == after.twister.k &&
      std::memcmp(random.twister.state, after.twister.state, sizeof(after.twister.state)) == 0;
    random = after;
    if (plain != best || !sameDraws) {
      scfa::Warnf(
        "TARGETRAY mismatch: unit 0x%08x takes 0x%08x, the plain way 0x%08x, %s random draws",
        static_cast<std::uint32_t>(mUnit->id_),
        best != nullptr ? static_cast<std::uint32_t>(best->id_) : 0u,
        plain != nullptr ? static_cast<std::uint32_t>(plain->id_) : 0u,
        sameDraws ? "the same" : "other"
      );
    }
    ++sCompared;
    if ((sCompared & (sCompared - 1u)) == 0u) { // each time the count doubles
      scfa::Logf("TARGETRAY compared %llu choices\n", static_cast<unsigned long long>(sCompared));
    }
    return best;
  }
  return FindBestEnemyBy<true>(weapon, entities, range, use3DDistance);
}

template <bool kRayLast>
Entity* CAiAttackerImpl::FindBestEnemyBy(
  UnitWeapon* const weapon,
  scfa::core::FastVectorN<WeakPtr<Entity>, 20>* const entities,
  const float range,
  const bool use3DDistance
)
{
  if (weapon == nullptr || entities == nullptr || entities->begin() == entities->end()) {
    return nullptr;
  }

  const auto* const view = this;
  Unit* const unit = view->mUnit;
  if (
    unit == nullptr || unit->ArmyRef == nullptr || unit->SimulationRef == nullptr ||
    unit->SimulationRef->mRules == nullptr
  ) {
    return nullptr;
  }

  CArmyImpl* const army = unit->ArmyRef;
  const moho::math::Vector3f unitPosition = unit->GetPosition();
  const moho::math::Vector3f weaponForward = UnitWeapon::GetForwardVector(weapon);

  const auto* const benignRange = unit->SimulationRef->mRules->GetEntityCategory("BENIGN");
  const auto* const benignCategory = static_cast<const EntityCategorySet*>(benignRange);

  const bool tryTerrainBlockage = ReadSimConVar(unit->SimulationRef, gSimConVar_WeaponTerrainBlockageTest);
  const float maxRangeSq = range * range;

  Entity* bestEntity = nullptr;
  float bestDistance = scfa::pInf;
  ESolutionStatus bestSolution = ESolutionStatus::TRS_OutsideMaxRange;
  std::uint32_t bestCategory = 9999u;

  for (const WeakPtr<Entity>& blip : *entities) {
    std::uint32_t closestSeenCategory = 9999u;
    Entity* const candidate = blip.GetObjectPtr();
    if (candidate == nullptr || candidate->mVarDat.mIsDead != 0u || candidate->DestroyQueuedFlag != 0u) {
      continue;
    }

    const moho::math::Vector3f candidatePosition = candidate->mVarDat.mCurTransform.pos_;
    const float xDistance = unitPosition.x - candidatePosition.x;
    const float zDistance = unitPosition.z - candidatePosition.z;
    float distanceSq = (xDistance * xDistance) + (zDistance * zDistance);
    if (kRayLast && distanceSq > maxRangeSq) {
      continue;
    }

    ReconBlip* reconBlip = candidate->IsReconBlip();
    if (reconBlip == nullptr) {
      Unit* const candidateUnit = candidate->IsUnit();
      if (candidateUnit == nullptr) {
        continue;
      }

      CAiReconDBImpl* const reconDb = army->GetReconDB();
      reconBlip = (reconDb != nullptr) ? reconDb->ReconGetBlip(candidateUnit) : nullptr;
    }
    if (reconBlip == nullptr) {
      continue;
    }

    if (!kRayLast && distanceSq > maxRangeSq) {
      continue;
    }

    const std::uint32_t candidateArmyId = (candidate->ArmyRef != nullptr)
      ? static_cast<std::uint32_t>(candidate->ArmyRef->mConstDat.mArmyIndex)
      : static_cast<std::uint32_t>(-1);
    if (!army->IsEnemy(candidateArmyId)) {
      continue;
    }

    const REntityBlueprint* const candidateBlueprint = candidate->BluePrint;
    if (candidateBlueprint == nullptr) {
      continue;
    }

    if (benignCategory != nullptr && EntityCategory::HasBlueprint(candidateBlueprint, benignCategory)) {
      continue;
    }

    const bool isAirLayer = candidate->mVarDat.mLayerMask == LAYER_Air;
    const bool isBeingBuilt = candidate->IsBeingBuilt();
    if (
      (candidate->mAttachInfo.GetAttachTargetEntity() != nullptr && (isAirLayer || isBeingBuilt)) ||
      (isAirLayer && isBeingBuilt)
    ) {
      continue;
    }

    if (UnitWeapon::IsEntityBlacklisted(weapon, candidate) || IsTargetExempt(candidate)) {
      continue;
    }

    if (
      Unit* const candidateUnit = candidate->IsUnit();
      candidateUnit != nullptr && candidateUnit->IsUnitState(UNITSTATE_DoNotTarget)
    ) {
      continue;
    }

    if (!isAirLayer) {
      const STIMap* const candidateMap =
        (candidate->SimulationRef != nullptr) ? candidate->SimulationRef->mMapData : nullptr;
      if (candidateMap == nullptr) {
        continue;
      }

      const scfa::Rect2i& playableRect = candidateMap->mPlayableRect;
      if (
        candidatePosition.x < static_cast<float>(playableRect.x0) ||
        candidatePosition.z < static_cast<float>(playableRect.z0) ||
        candidatePosition.x > static_cast<float>(playableRect.x1) ||
        candidatePosition.z > static_cast<float>(playableRect.z1)
      ) {
        continue;
      }
    }

    // The candidate goes straight to `func_PickTargetPoint`. Wrapping it in a
    // `CAiTarget` first would pick a random target point and spend a sim RNG
    // draw per candidate.
    if (!WeaponCanAttackEntityTarget(candidate, weapon)) {
      continue;
    }

    // `UnitWeapon::TargetSolutionStatusGun`.
    const ESolutionStatus solutionStatus = weapon->TargetSolutionStatusGun(&candidatePosition, &distanceSq);
    if (
      (solutionStatus == ESolutionStatus::TRS_InsideMinRange || solutionStatus == ESolutionStatus::TRS_NoSolution) &&
      (!unit->IsMobile() || weapon->mWeaponBlueprint == nullptr ||
       (weapon->mWeaponBlueprint->AutoInitiateAttackCommand == 0u && weapon->mWeaponBlueprint->SlavedToBody == 0u))
    ) {
      continue;
    }

    // Changed in our engine implementation (sim_TargetRayLast): the test reads only the ground, and a candidate leaves
    // no trace before it becomes the best, so the walk over the ground waits for that place below. The random draw for
    // a target point on the seabed, in WeaponCanAttackEntityTarget, stays before it, for the same candidates.
    bool testRay = tryTerrainBlockage && weapon->mWeaponBlueprint != nullptr;
    const auto rayBlocked = [&]() {
      return moho::AI_TestForTerrainBlockage(unit, candidatePosition, weapon->mWeaponBlueprint->BallisticArc);
    };
    if (!kRayLast && testRay && rayBlocked()) {
      continue;
    }

    if (
      const RUnitBlueprint* const unitBlueprint = unit->GetBlueprint();
      unitBlueprint != nullptr && unitBlueprint->AI.NeedUnpack != 0u && solutionStatus != ESolutionStatus::TRS_Available
    ) {
      continue;
    }

    float usedDistance = distanceSq;
    if (use3DDistance) {
      moho::math::Vector3f toTarget{
        xDistance,
        unitPosition.y - candidatePosition.y,
        zDistance,
      };
      // `NormalizeVectorInto` (zero only at length <= 0), then the dot summed
      // as (y*y' + z*z') + x*x'.
      moho::math::Vector3f toTargetDir{};
      (void)NormalizeVectorInto(&toTargetDir, toTarget);
      usedDistance =
        ((toTargetDir.y * weaponForward.y) + (toTargetDir.z * weaponForward.z)) + (toTargetDir.x * weaponForward.x);
    }

    if (
      solutionStatus != ESolutionStatus::TRS_Available && weapon->mWeaponBlueprint != nullptr &&
      weapon->mWeaponBlueprint->AutoInitiateAttackCommand == 0u
    ) {
      if (use3DDistance) {
        usedDistance += 4.0f;
      } else {
        usedDistance *= 4.0f;
      }
    }

    const bool seenEver =
      (static_cast<std::uint32_t>(reconBlip->GetFlags(army)) & static_cast<std::uint32_t>(RECON_LOSEver)) != 0u;
    Entity* const currentTarget = weapon->mTarget.targetEntity.GetObjectPtr();

    const std::size_t priorityCount = weapon->mTargetPriorities.size();
    for (std::size_t categoryIndex = 0; categoryIndex < priorityCount; ++categoryIndex) {
      const std::uint32_t categoryLane = static_cast<std::uint32_t>(categoryIndex);

      if (categoryLane > bestCategory || (solutionStatus > bestSolution && bestEntity != nullptr)) {
        break;
      }

      if (!EntityCategory::HasBlueprint(candidateBlueprint, &weapon->mTargetPriorities[categoryIndex])) {
        continue;
      }

      if (seenEver) {
        closestSeenCategory = categoryLane;
      }

      bool shouldSetBest = false;
      if (bestCategory > closestSeenCategory) {
        shouldSetBest = true;
      } else if (currentTarget != nullptr) {
        // Added in our engine implementation: a target the weapon can hit now comes before the current one out of
        // range.
        const bool hitsNow = SCFA_IsSimFixActive(EScfaSimFix::BalanceFixes) &&
          solutionStatus == ESolutionStatus::TRS_Available && bestSolution != ESolutionStatus::TRS_Available;
        const bool shouldSkip =
          !hitsNow && (currentTarget == bestEntity || (!(bestDistance > usedDistance) && currentTarget != candidate));
        shouldSetBest = !shouldSkip;
      } else {
        shouldSetBest = bestDistance > usedDistance;
      }

      if (shouldSetBest) {
        if (kRayLast && testRay) {
          if (rayBlocked()) {
            break;
          }
          testRay = false;
        }
        bestDistance = usedDistance;
        bestEntity = candidate;
        bestSolution = solutionStatus;
        bestCategory = closestSeenCategory;
      }
    }
  }

  return bestEntity;
}

/**
 * Returns the first weapon that can attack the provided target payload.
 */
UnitWeapon* CAiAttackerImpl::GetTargetWeapon(
  CAiTarget* const target
)
{
  const auto* const view = this;
  if (!view->mUnit || view->mUnit->IsBeingBuilt()) {
    return nullptr;
  }

  for (UnitWeapon* const weapon : view->mWeapons) {
    if (UnitWeapon::CanAttackTarget(target, weapon)) {
      return weapon;
    }
  }

  return nullptr;
}

/**
 * Returns the first non-null weapon with stable weapon index `0`.
 */
UnitWeapon* CAiAttackerImpl::GetPrimaryWeapon()
{
  const auto* const view = this;
  if (!view->mUnit || view->mUnit->IsBeingBuilt()) {
    return nullptr;
  }

  for (UnitWeapon* const weapon : view->mWeapons) {
    if (weapon && weapon->mWeaponIndex == 0) {
      return weapon;
    }
  }

  return nullptr;
}

/**
 * Scans enabled non-manual-fire weapons and returns the max of direct radius
 * and tracking-radius-adjusted range lanes.
 */
float CAiAttackerImpl::GetMaxWeaponRange()
{
  const auto* const view = this;
  if (!view->mUnit || view->mUnit->IsBeingBuilt()) {
    return 0.0f;
  }

  float maxRange = 0.0f;
  for (UnitWeapon* const weapon : view->mWeapons) {
    if (!weapon || weapon->mEnabled == 0u) {
      continue;
    }

    const RUnitBlueprintWeapon* const weaponBlueprint = weapon->mWeaponBlueprint;
    if (weaponBlueprint && weaponBlueprint->ManualFire != 0u) {
      continue;
    }

    const float weaponRange = weapon->mAttributes.GetMaxRadius();

    if (weaponRange > maxRange) {
      maxRange = weaponRange;
    }

    if (weaponBlueprint) {
      const float trackingRange = weaponBlueprint->TrackingRadius * weaponRange;
      if (trackingRange > maxRange) {
        maxRange = trackingRange;
      }
    }
  }

  return maxRange;
}

/**
 * Checks XZ-plane range against one weapon's cached max-radius-squared lane.
 */
bool CAiAttackerImpl::VectorIsWithinWeaponAttackRange(
  UnitWeapon* const weapon,
  const moho::math::Vector3f* const targetPos
)
{
  const auto* const view = this;
  if (!view->mUnit || view->mUnit->IsBeingBuilt() || !weapon || !targetPos) {
    return false;
  }

  const moho::math::Vector3f& unitPos = view->mUnit->GetPosition();
  const float dx = unitPos.x - targetPos->x;
  const float dz = unitPos.z - targetPos->z;
  const float distSq = (dz * dz) + (dx * dx);

  if (weapon->mAttributes.mBlueprint && weapon->mAttributes.mMaxRadiusSq < 0.0f) {
    weapon->mAttributes.mMaxRadiusSq =
      weapon->mAttributes.mBlueprint->MaxRadius * weapon->mAttributes.mBlueprint->MaxRadius;
  }

  return !(distSq > weapon->mAttributes.mMaxRadiusSq);
}

/**
 * Checks whether any enabled weapon covers the provided XZ-plane position.
 */
bool CAiAttackerImpl::VectorIsWithinAttackRange(
  const moho::math::Vector3f* const targetPos
)
{
  const auto* const view = this;
  if (!view->mUnit || view->mUnit->IsBeingBuilt() || !targetPos) {
    return false;
  }

  const moho::math::Vector3f& unitPos = view->mUnit->GetPosition();
  const float dx = unitPos.x - targetPos->x;
  const float dz = unitPos.z - targetPos->z;
  const float distSq = (dz * dz) + (dx * dx);

  for (UnitWeapon* const weapon : view->mWeapons) {
    if (!weapon || weapon->mEnabled == 0u) {
      continue;
    }

    if (weapon->mAttributes.mBlueprint && weapon->mAttributes.mMaxRadiusSq < 0.0f) {
      weapon->mAttributes.mMaxRadiusSq =
        weapon->mAttributes.mBlueprint->MaxRadius * weapon->mAttributes.mBlueprint->MaxRadius;
    }

    if (weapon->mAttributes.mMaxRadiusSq > distSq) {
      return true;
    }
  }

  return false;
}

/**
 * Validates one target against one weapon and returns true only when the
 * weapon can attack and target solution status is `Available`.
 */
bool CAiAttackerImpl::TargetIsWithinWeaponAttackRange(
  UnitWeapon* const weapon,
  CAiTarget* const target
)
{
  const auto* const view = this;
  if (!view->mUnit || view->mUnit->IsBeingBuilt() || weapon == nullptr || target == nullptr || weapon->mEnabled == 0u) {
    return false;
  }

  if (!UnitWeapon::CanAttackTarget(target, weapon)) {
    return false;
  }

  // The local `ResolveWeaponTargetRangeStatus` duplicate that stood here went
  // straight to the gun solution, so melee units judged their own attack range
  // with the wrong rule entirely.
  return weapon->TargetIsTooClose(target) == ESolutionStatus::TRS_Available;
}

/**
 * Returns true when any enabled weapon can attack the target and reports an
 * available firing solution.
 */
bool CAiAttackerImpl::TargetIsWithinAttackRange(
  CAiTarget* const target
)
{
  const auto* const view = this;
  if (!view->mUnit || view->mUnit->IsBeingBuilt() || target == nullptr) {
    return false;
  }

  for (UnitWeapon* const weapon : view->mWeapons) {
    if (weapon == nullptr || weapon->mEnabled == 0u) {
      continue;
    }

    if (
      UnitWeapon::CanAttackTarget(target, weapon) && weapon->TargetIsTooClose(target) == ESolutionStatus::TRS_Available
    ) {
      return true;
    }
  }

  return false;
}

/**
 * Reports whether the target is in the min-range-only lane for all eligible
 * weapons while no enabled eligible weapon has an available solution.
 */
bool CAiAttackerImpl::IsTooClose(
  CAiTarget* const target
)
{
  const auto* const view = this;
  if (!view->mUnit || view->mUnit->IsBeingBuilt() || target == nullptr) {
    return false;
  }

  bool isTooClose = false;
  for (UnitWeapon* const weapon : view->mWeapons) {
    if (weapon == nullptr || !UnitWeapon::CanAttackTarget(target, weapon)) {
      continue;
    }

    // `UnitWeapon::TargetIsTooClose`, melee path included.
    const ESolutionStatus status = weapon->TargetIsTooClose(target);
    if (status == ESolutionStatus::TRS_Available) {
      if (weapon->mEnabled != 0u) {
        return false;
      }
    } else if (status == ESolutionStatus::TRS_InsideMinRange) {
      isTooClose = true;
    }
  }

  return isTooClose;
}

namespace moho
{
  bool sim_ExemptCheckInPlace = true;

  TConVar<bool> gTConVar_sim_ExemptCheckInPlace(
    "sim_ExemptCheckInPlace",
    "Check a unit's reclaim/capture commands for target exemption without copying its command queue (same results, "
    "less work).",
    &sim_ExemptCheckInPlace
  );
} // namespace moho

namespace
{
  /**
   * Whether a reclaim or capture command in `commands` targets `target` (or, through a blip, its source).
   */
  [[nodiscard]] bool QueuedCommandExemptsTarget(
    const fa::vector<WeakPtr<CUnitCommand>>& commands,
    const Entity* const target
  )
  {
    for (const WeakPtr<CUnitCommand>& weakCommand : commands) {
      CUnitCommand* const command = weakCommand.GetObjectPtr();
      if (command == nullptr) {
        continue;
      }

      const EUnitCommandType commandType = command->mVarDat.mCmdType;
      if (
        commandType != EUnitCommandType::UNITCOMMAND_Reclaim && commandType != EUnitCommandType::UNITCOMMAND_Capture
      ) {
        continue;
      }

      // The raw weak slot first, then the resolved entity -- a command on a
      // recon blip exempts the blip itself as well as its source unit.
      if (command->mTarget.targetEntity.GetObjectPtr() == target || command->mTarget.GetEntity() == target) {
        return true;
      }
    }
    return false;
  }
} // namespace

/**
 * Exempts targets currently used by reclaim/capture commands or targets in
 * `UNITSTATE_BeingCaptured` that are focused by live engineer units.
 */
bool CAiAttackerImpl::IsTargetExempt(
  Entity* const target
)
{
  if (target == nullptr) {
    return false;
  }

  const auto* const view = this;
  Unit* const ownerUnit = view->mUnit;
  if (ownerUnit != nullptr && ownerUnit->CommandQueue != nullptr) {
    // Changed in our engine implementation (sim_ExemptCheckInPlace): walk the queue itself. The
    // walk only reads -- weak-pointer decodes, the command type, and CAiTarget::GetEntity, which
    // decodes the target and a blip's source unit -- so the queue cannot change under it, and
    // the copy's nodes were linked at their commands' chain heads and unlinked again, leaving
    // every chain as it was.
    const fa::vector<WeakPtr<CUnitCommand>>& commandQueue = ownerUnit->CommandQueue->mCommandVec;
    const bool exempted = sim_ExemptCheckInPlace
      ? QueuedCommandExemptsTarget(commandQueue, target)
      : QueuedCommandExemptsTarget(fa::vector<WeakPtr<CUnitCommand>>(commandQueue), target);
    if (exempted) {
      return true;
    }
  }

  Unit* const targetUnit = target->IsUnit();
  if (targetUnit == nullptr || !targetUnit->IsUnitState(UNITSTATE_BeingCaptured)) {
    return false;
  }
  if (
    ownerUnit == nullptr || ownerUnit->ArmyRef == nullptr || ownerUnit->SimulationRef == nullptr ||
    ownerUnit->SimulationRef->mRules == nullptr
  ) {
    return false;
  }

  const auto* const engineerCategory = ownerUnit->SimulationRef->mRules->GetEntityCategory(kEngineerCategoryName);
  if (engineerCategory == nullptr) {
    return false;
  }

  EntitySetTemplate<Unit> engineerUnits{};
  ownerUnit->ArmyRef->GetUnits(&engineerUnits, const_cast<void*>(static_cast<const void*>(engineerCategory)));
  for (Entity* const* it = engineerUnits.mVec.begin(); it != engineerUnits.mVec.end(); ++it) {
    Unit* const engineer = static_cast<Unit*>(*it);
    if (engineer == nullptr || engineer->IsDead() || engineer->DestroyQueued()) {
      continue;
    }

    if (engineer->FocusEntityRef.GetObjectPtr() == target) {
      return true;
    }
  }

  return false;
}

/**
 * Returns the first slaved-weapon target and optionally outputs that weapon.
 */
CAiTarget* CAiAttackerImpl::HasSlavedTarget(
  UnitWeapon** const outWeapon
)
{
  const auto* const view = this;
  if (outWeapon) {
    *outWeapon = nullptr;
  }

  for (UnitWeapon* const weapon : view->mWeapons) {
    if (!weapon || !weapon->mTarget.HasTarget()) {
      continue;
    }

    const RUnitBlueprintWeapon* const weaponBlueprint = weapon->mWeaponBlueprint;
    if (weaponBlueprint && weaponBlueprint->SlavedToBody != 0u) {
      if (outWeapon) {
        *outWeapon = weapon;
      }
      return &weapon->mTarget;
    }
  }

  return nullptr;
}

/**
 * Clears attacker reporting-state flags to the zero/default lane.
 */
void CAiAttackerImpl::ResetReportingState()
{
  this->mReportingState = static_cast<EAiAttackerEvent>(0);
}

/**
 * Points the projectile's impact broadcaster at the acquire-target task that drives `weapon`, so the task hears where
 * that shot lands. Leaves it alone when no task owns the weapon.
 */
void CAiAttackerImpl::TransmitProjectileImpactEvent(
  UnitWeapon* const weapon,
  Projectile* const projectile
)
{
  CAcquireTargetTask* const task = FindAcquireTaskForWeapon(this->mTasks, weapon);
  // No task drives this weapon -> the broadcaster is left alone.
  if (task == nullptr || projectile == nullptr) {
    return;
  }

  projectile->mImpactEventBroadcaster.SetListener(task);
}

/**
 * The collision-beam twin of `TransmitProjectileImpactEvent` above: points the beam's broadcaster at the acquire-target
 * task driving `weapon`; it is left alone when there is none.
 */
void CAiAttackerImpl::TransmitBeamImpactEvent(
  UnitWeapon* const weapon,
  CollisionBeamEntity* const beam
)
{
  CAcquireTargetTask* const task = FindAcquireTaskForWeapon(this->mTasks, weapon);
  // No task drives this weapon -> the broadcaster is left alone.
  if (task == nullptr || beam == nullptr) {
    return;
  }

  beam->mListener.SetListener(task);
}

/**
 * Sets unit focus entity, dispatches script callback for resolved focus,
 * marks sync-dirty focus state, and notifies attacker listeners of can-target.
 */
void CAiAttackerImpl::ForceEngage(
  Entity* const target
)
{
  auto* const view = this;
  if (view->mUnit == nullptr) {
    return;
  }

  NAV_AheadEnd(); // units that wait for a transport look at each other's focus
  view->mUnit->FocusEntityRef.ResetFromObject(target);
  if (view->mUnit->FocusEntityRef.GetObjectPtr() != nullptr) {
    (void)view->mUnit->RunScript("OnAssignedFocusEntity");
  }

  view->mUnit->NeedSyncGameData = true;
  BroadcastEvent(kAiAttackerEventCanTarget);
}

scfa::RType* CAiAttackerImpl::sType = nullptr;

/**
 * Resolves and caches the reflection descriptor for `CAiAttackerImpl`.
 */
scfa::RType* CAiAttackerImpl::GetClass() const
{
  scfa::RType* type = CAiAttackerImpl::sType;
  if (!type) {
    type = scfa::LookupRType(typeid(CAiAttackerImpl));
    CAiAttackerImpl::sType = type;
  }
  return type;
}

/**
 * Returns a reflection reference to the whole attacker (the `CScriptObject`
 * subobject adjusted back by 0x0C) typed by `GetClass()`.
 */
scfa::RRef CAiAttackerImpl::GetDerivedObjectRef()
{
  return scfa::MakeSelfRef(this);
}

/**
 * Pushes this attacker's Lua object wrapper onto the provided Lua stack.
 */
void CAiAttackerImpl::PushStack(
  LuaPlus::LuaState* const luaState
)
{
  mLuaObj.PushStack(luaState);
}

/**
 * Applies one "clear target" payload through `SetDesiredTarget` and unlinks
 * the temporary weak-target node produced by the setter lane.
 */
void CAiAttackerImpl::Stop()
{
  CAiTarget stopTarget{};
  std::memset(static_cast<void*>(&stopTarget), 0, 0x0C);
  stopTarget.targetPoint = -1;
  stopTarget.targetIsMobile = false;
  SetDesiredTarget(&stopTarget);
  stopTarget.targetEntity.UnlinkFromOwnerChain();
}

/**
 * Added in our engine implementation: every weapon of the unit lets go of its target.
 */
void CAiAttackerImpl::DropWeaponTargets()
{
  for (int index = 0; index < GetWeaponCount(); ++index) {
    CAiTarget noTarget{};
    noTarget.targetPoint = -1;
    GetWeapon(index)->SetTarget(&noTarget);
  }
}

/**
 * Stores a new targeting state into `mReportingState` and broadcasts it to the attacker's listeners, but only
 * when the value actually changes.
 */
void CAiAttackerImpl::SetState(
  const State state
)
{
  auto* const view = this;
  const auto stateValue = std::to_underlying(state);
  if (stateValue != std::to_underlying(view->mReportingState)) {
    view->mReportingState = static_cast<EAiAttackerEvent>(stateValue);
    BroadcastEvent(static_cast<EAiAttackerEvent>(stateValue));
  }
}

/**
 * Returns the best enemy projectile to intercept for `weapon` (see header). Bails out early when the unit has no
 * attacker, the weapon silo check fails, or the unit is stunned/busy.
 */
Entity* CAiAttackerImpl::TrackToTarget(
  UnitWeapon* const weapon
)
{
  const auto* const view = this;
  Unit* const unit = view->mUnit;

  if (unit->AiAttacker == nullptr) {
    return nullptr;
  }
  if (!weapon->CheckSilo()) {
    return nullptr;
  }
  if (unit->mUnitVarDat.mStunTicks != 0 || unit->IsUnitState(UNITSTATE_Busy)) {
    return nullptr;
  }

  Sim* const sim = unit->SimulationRef;
  CArmyImpl* const army = unit->ArmyRef;
  STIMap* const mapData = sim->mMapData;
  RUnitBlueprintWeapon* const weaponBlueprint = weapon->mWeaponBlueprint;

  const moho::math::Vector3f unitPosition = unit->GetPosition();

  // Effective search radius: tracking radius scaled by the weapon max radius,
  // floored by the raw max radius. One local is the same value either way.
  const float maxRadius = weapon->mAttributes.GetMaxRadius();
  float searchRadius = weaponBlueprint->TrackingRadius * maxRadius;
  if (maxRadius > searchRadius) {
    searchRadius = maxRadius;
  }

  Entity* bestProjectile = nullptr;
  float bestDistanceSquared = scfa::pInf;

  scfa::core::FastVectorN<CollisionResult, 10> projectilesInRange{};
  EntitiesAroundPoint(projectilesInRange, searchRadius, *sim->mOGrid, ENTITYTYPE_Projectile, unitPosition);

  for (const CollisionResult& hit : projectilesInRange) {
    Entity* const candidate = hit.sourceEntity;
    if (candidate == nullptr || candidate->IsProjectile() == nullptr) {
      continue;
    }
    if (candidate->mVarDat.mIsDead != 0u) {
      continue;
    }

    // Projectile single-inherits Entity at offset 0, so IsProjectile() returns
    // `this`; the entity we scored is the same object.
    Entity* const projectile = candidate;
    const std::uint32_t projectileArmyIndex = static_cast<std::uint32_t>(projectile->GetArmyIndex());
    if (!army->IsEnemy(projectileArmyIndex)) {
      continue;
    }

    const ELayer layerCaps = weapon->mFireTargetLayerCaps;
    const float projectileX = projectile->mVarDat.mCurTransform.pos_.x;
    const float projectileY = projectile->mVarDat.mCurTransform.pos_.y;
    const float projectileZ = projectile->mVarDat.mCurTransform.pos_.z;
    // Effective vertical filter: the water level under the projectile (added in our engine
    // implementation: per position), or an unbounded floor where there is no water.
    const float waterElevation = mapData->GetWaterElevationAt(projectileX, projectileZ);

    // Layer/height caps: bit 0x08 permits below-water, bit 0x10 permits above-water.
    const bool belowWaterOk = (layerCaps & 8) != 0 || !(waterElevation >= projectileY);
    const bool aboveWaterOk = (layerCaps & 0x10) != 0 || !(projectileY > waterElevation);
    if (!belowWaterOk || !aboveWaterOk) {
      continue;
    }

    if (!WeaponCanAttackEntityTarget(projectile, weapon)) {
      continue;
    }
    if (weapon->GetSolutionStatus(projectile) != ESolutionStatus::TRS_Available) {
      continue;
    }
    if (projectile->GetNumShooters() >= projectile->BluePrint->mDesiredShooterCap) {
      continue;
    }

    const float deltaX = unitPosition.x - projectileX;
    const float deltaZ = unitPosition.z - projectileZ;
    const float distanceSquared = (deltaX * deltaX) + (deltaZ * deltaZ);
    if (bestDistanceSquared > distanceSquared) {
      bestDistanceSquared = distanceSquared;
      bestProjectile = projectile;
    }
  }

  return bestProjectile;
}

/**
 * Unwraps Lua callback context and forwards to `cfunc_CAiAttackerImplGetUnitL`.
 */
int moho::cfunc_CAiAttackerImplGetUnit(
  lua_State* const luaContext
)
{
  return cfunc_CAiAttackerImplGetUnitL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Resolves attacker self and pushes the bound `Unit` Lua object.
 */
int moho::cfunc_CAiAttackerImplGetUnitL(
  LuaPlus::LuaState* const state
)
{
  CAiAttackerImpl* const attacker = ResolveAiAttackerLuaSelf(state, kAiAttackerImplGetUnitHelpText);
  if (!attacker) {
    return 0;
  }

  Unit* const unit = attacker->GetUnit();
  unit->mLuaObj.PushStack(state);
  return 1;
}

/**
 * Unwraps Lua callback context and forwards to `cfunc_CAiAttackerImplAttackerWeaponsBusyL`.
 */
int moho::cfunc_CAiAttackerImplAttackerWeaponsBusy(
  lua_State* const luaContext
)
{
  return cfunc_CAiAttackerImplAttackerWeaponsBusyL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Resolves attacker self and returns whether any attacker weapon is busy.
 */
int moho::cfunc_CAiAttackerImplAttackerWeaponsBusyL(
  LuaPlus::LuaState* const state
)
{
  CAiAttackerImpl* const attacker = ResolveAiAttackerLuaSelf(state, kAiAttackerImplAttackerWeaponsBusyHelpText);
  if (!attacker || !state || !state->m_state) {
    return 0;
  }

  lua_pushboolean(state->m_state, attacker->WeaponsBusy() ? 1 : 0);
  (void)lua_gettop(state->m_state);
  return 1;
}

/**
 * Unwraps Lua callback context and forwards to `cfunc_CAiAttackerImplGetWeaponCountL`.
 */
int moho::cfunc_CAiAttackerImplGetWeaponCount(
  lua_State* const luaContext
)
{
  return cfunc_CAiAttackerImplGetWeaponCountL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Resolves attacker self and pushes weapon-count as Lua number.
 */
int moho::cfunc_CAiAttackerImplGetWeaponCountL(
  LuaPlus::LuaState* const state
)
{
  CAiAttackerImpl* const attacker = ResolveAiAttackerLuaSelf(state, kAiAttackerImplGetWeaponCountHelpText);
  if (!attacker || !state || !state->m_state) {
    return 0;
  }

  lua_pushnumber(state->m_state, static_cast<float>(attacker->GetWeaponCount()));
  (void)lua_gettop(state->m_state);
  return 1;
}

/**
 * Unwraps Lua callback context and forwards to `cfunc_CAiAttackerImplSetDesiredTargetL`.
 */
int moho::cfunc_CAiAttackerImplSetDesiredTarget(
  lua_State* const luaContext
)
{
  return cfunc_CAiAttackerImplSetDesiredTargetL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Resolves `(attacker, target)` and applies desired-target state.
 */
int moho::cfunc_CAiAttackerImplSetDesiredTargetL(
  LuaPlus::LuaState* const state
)
{
  CAiTarget target{};
  CAiAttackerImpl* const attacker =
    ResolveAiAttackerLuaSelfWithTargetArg(state, kAiAttackerImplSetDesiredTargetHelpText, target);
  if (!attacker) {
    return 0;
  }

  attacker->SetDesiredTarget(&target);
  target.targetEntity.UnlinkFromOwnerChain();
  return 0;
}

/**
 * Unwraps Lua callback context and forwards to `cfunc_CAiAttackerImplGetDesiredTargetL`.
 */
int moho::cfunc_CAiAttackerImplGetDesiredTarget(
  lua_State* const luaContext
)
{
  return cfunc_CAiAttackerImplGetDesiredTargetL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Resolves attacker self and pushes current desired target as Lua object.
 */
int moho::cfunc_CAiAttackerImplGetDesiredTargetL(
  LuaPlus::LuaState* const state
)
{
  CAiAttackerImpl* const attacker = ResolveAiAttackerLuaSelf(state, kAiAttackerImplGetDesiredTargetHelpText);
  if (!attacker) {
    return 0;
  }

  LuaPlus::LuaObject targetObject;
  SCR_ToLua_CAiTarget(targetObject, state, *attacker->GetDesiredTarget());
  targetObject.PushStack(state);
  return 1;
}

/**
 * Unwraps Lua callback context and forwards to `cfunc_CAiAttackerImplStopL`.
 */
int moho::cfunc_CAiAttackerImplStop(
  lua_State* const luaContext
)
{
  return cfunc_CAiAttackerImplStopL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Resolves attacker self and applies `CAiAttackerImpl::Stop()`.
 */
int moho::cfunc_CAiAttackerImplStopL(
  LuaPlus::LuaState* const state
)
{
  CAiAttackerImpl* const attacker = ResolveAiAttackerLuaSelf(state, kAiAttackerImplStopHelpText);
  if (!attacker) {
    return 0;
  }

  attacker->Stop();
  return 0;
}

/**
 * Unwraps Lua callback context and forwards to `cfunc_CAiAttackerImplCanAttackTargetL`.
 */
int moho::cfunc_CAiAttackerImplCanAttackTarget(
  lua_State* const luaContext
)
{
  return cfunc_CAiAttackerImplCanAttackTargetL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Resolves `(attacker, target)` and returns attack-eligibility as Lua bool.
 */
int moho::cfunc_CAiAttackerImplCanAttackTargetL(
  LuaPlus::LuaState* const state
)
{
  if (!state || !state->m_state) {
    return 0;
  }

  CAiTarget target{};
  CAiAttackerImpl* const attacker =
    ResolveAiAttackerLuaSelfWithTargetArg(state, kAiAttackerImplCanAttackTargetHelpText, target);
  if (!attacker) {
    return 0;
  }

  lua_pushboolean(state->m_state, attacker->CanAttackTarget(&target) ? 1 : 0);
  (void)lua_gettop(state->m_state);
  target.targetEntity.UnlinkFromOwnerChain();
  return 1;
}

/**
 * Unwraps Lua callback context and forwards to `cfunc_CAiAttackerImplFindBestEnemyL`.
 */
int moho::cfunc_CAiAttackerImplFindBestEnemy(
  lua_State* const luaContext
)
{
  return cfunc_CAiAttackerImplFindBestEnemyL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Resolves `(attacker, maxRange)`, queries best enemy from primary weapon,
 * and pushes resulting entity Lua object when found.
 */
int moho::cfunc_CAiAttackerImplFindBestEnemyL(
  LuaPlus::LuaState* const state
)
{
  if (!state || !state->m_state) {
    return 0;
  }

  RequireLuaArgCount(state, kAiAttackerImplFindBestEnemyHelpText, 2);
  const LuaPlus::LuaObject selfObject(LuaPlus::LuaStackObject(state, 1));
  CAiAttackerImpl* const attacker = SCR_FromLua_CAiAttackerImpl(selfObject, state);
  if (!attacker) {
    return 0;
  }

  UnitWeapon* const primaryWeapon = attacker->GetPrimaryWeapon();
  if (!primaryWeapon) {
    return 1;
  }

  lua_State* const rawState = state->m_state;
  LuaPlus::LuaStackObject maxRangeObject(state, 2);
  if (lua_type(rawState, 2) != LUA_TNUMBER) {
    LuaPlus::LuaStackObject::TypeError(&maxRangeObject, "number");
  }

  const float maxRange = static_cast<float>(lua_tonumber(rawState, 2));
  Unit* const unit = attacker->GetUnit();
  Entity* const bestEnemy = attacker->FindBestEnemy(primaryWeapon, &unit->mBlipsInRange, maxRange, false);
  if (bestEnemy) {
    bestEnemy->mLuaObj.PushStack(state);
  }

  return 1;
}

/**
 * Unwraps Lua callback context and forwards to `cfunc_CAiAttackerImplGetTargetWeaponL`.
 */
int moho::cfunc_CAiAttackerImplGetTargetWeapon(
  lua_State* const luaContext
)
{
  return cfunc_CAiAttackerImplGetTargetWeaponL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Resolves `(attacker, target)` and pushes target-weapon index when available.
 */
int moho::cfunc_CAiAttackerImplGetTargetWeaponL(
  LuaPlus::LuaState* const state
)
{
  if (!state || !state->m_state) {
    return 0;
  }

  CAiTarget target{};
  CAiAttackerImpl* const attacker =
    ResolveAiAttackerLuaSelfWithTargetArg(state, kAiAttackerImplGetTargetWeaponHelpText, target);
  if (!attacker) {
    return 0;
  }

  UnitWeapon* const weapon = attacker->GetTargetWeapon(&target);
  target.targetEntity.UnlinkFromOwnerChain();
  if (weapon) {
    lua_pushnumber(state->m_state, static_cast<float>(weapon->mWeaponIndex));
    (void)lua_gettop(state->m_state);
  }
  return 1;
}

/**
 * Unwraps Lua callback context and forwards to `cfunc_CAiAttackerImplGetPrimaryWeaponL`.
 */
int moho::cfunc_CAiAttackerImplGetPrimaryWeapon(
  lua_State* const luaContext
)
{
  return cfunc_CAiAttackerImplGetPrimaryWeaponL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Resolves attacker self and pushes primary-weapon index when available.
 */
int moho::cfunc_CAiAttackerImplGetPrimaryWeaponL(
  LuaPlus::LuaState* const state
)
{
  CAiAttackerImpl* const attacker = ResolveAiAttackerLuaSelf(state, kAiAttackerImplGetPrimaryWeaponHelpText);
  if (!attacker || !state || !state->m_state) {
    return 0;
  }

  UnitWeapon* const weapon = attacker->GetPrimaryWeapon();
  if (weapon) {
    lua_pushnumber(state->m_state, static_cast<float>(weapon->mWeaponIndex));
    (void)lua_gettop(state->m_state);
  }
  return 1;
}

/**
 * Unwraps Lua callback context and forwards to `cfunc_CAiAttackerImplGetMaxWeaponRangeL`.
 */
int moho::cfunc_CAiAttackerImplGetMaxWeaponRange(
  lua_State* const luaContext
)
{
  return cfunc_CAiAttackerImplGetMaxWeaponRangeL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Resolves attacker self and pushes max weapon range as Lua number.
 */
int moho::cfunc_CAiAttackerImplGetMaxWeaponRangeL(
  LuaPlus::LuaState* const state
)
{
  CAiAttackerImpl* const attacker = ResolveAiAttackerLuaSelf(state, kAiAttackerImplGetMaxWeaponRangeHelpText);
  if (!attacker || !state || !state->m_state) {
    return 0;
  }

  lua_pushnumber(state->m_state, attacker->GetMaxWeaponRange());
  (void)lua_gettop(state->m_state);
  return 1;
}

/**
 * Unwraps Lua callback context and forwards to `cfunc_CAiAttackerImplIsWithinAttackRangeL`.
 */
int moho::cfunc_CAiAttackerImplIsWithinAttackRange(
  lua_State* const luaContext
)
{
  return cfunc_CAiAttackerImplIsWithinAttackRangeL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Resolves `(attacker[, weaponIndex], target)` and returns whether the target (either a CAiTarget table or a Vector3
 * world position) is within the attacker's weapon range.
 */
int moho::cfunc_CAiAttackerImplIsWithinAttackRangeL(
  LuaPlus::LuaState* const state
)
{
  if (!state || !state->m_state) {
    return 0;
  }

  lua_State* const rawState = state->m_state;
  const int argumentCount = lua_gettop(rawState);
  if (argumentCount < 2 || argumentCount > 3) {
    LuaPlus::LuaState::Error(
      state,
      "%s\n  accepts %d to %d arguments, but received %d",
      kAiAttackerImplIsWithinAttackRangeHelpText,
      2,
      3,
      argumentCount
    );
  }

  const LuaPlus::LuaObject selfObject(LuaPlus::LuaStackObject(state, 1));
  CAiAttackerImpl* const attacker = SCR_FromLua_CAiAttackerImpl(selfObject, state);
  if (!attacker) {
    return 0;
  }

  bool result = false;
  if (argumentCount == 3) {
    LuaPlus::LuaStackObject weaponIndexObject(state, 2);
    if (lua_type(rawState, 2) != LUA_TNUMBER) {
      LuaPlus::LuaStackObject::TypeError(&weaponIndexObject, "integer");
    }
    // Not fa::TruncateToInt: the original's 0x80000000 for NaN is no weapon and ends the game; here it is weapon 0.
    const int weaponIndex = static_cast<int>(lua_tonumber(rawState, 2));
    UnitWeapon* const weapon = attacker->GetWeapon(weaponIndex);
    if (!weapon) {
      LuaPlus::LuaState::Error(state, "No weapon with number %i", weaponIndex);
    }

    lua_pushstring(rawState, "Type");
    lua_gettable(rawState, 3);
    const bool hasTypeField = lua_type(rawState, lua_gettop(rawState)) != LUA_TNIL;

    const LuaPlus::LuaObject argObject(LuaPlus::LuaStackObject(state, 3));
    if (hasTypeField) {
      CAiTarget target{};
      SCR_FromLuaCopy_CAiTarget(target, argObject);
      result = attacker->TargetIsWithinWeaponAttackRange(weapon, &target);
      target.targetEntity.UnlinkFromOwnerChain();
    } else {
      const moho::math::Vector3f position = SCR_FromLuaCopy<moho::math::Vector3<float>>(argObject);
      result = attacker->VectorIsWithinWeaponAttackRange(weapon, &position);
    }
  } else {
    lua_pushstring(rawState, "Type");
    lua_gettable(rawState, 2);
    const bool hasTypeField = lua_type(rawState, lua_gettop(rawState)) != LUA_TNIL;

    const LuaPlus::LuaObject argObject(LuaPlus::LuaStackObject(state, 2));
    if (hasTypeField) {
      CAiTarget target{};
      SCR_FromLuaCopy_CAiTarget(target, argObject);
      result = attacker->TargetIsWithinAttackRange(&target);
      target.targetEntity.UnlinkFromOwnerChain();
    } else {
      const moho::math::Vector3f position = SCR_FromLuaCopy<moho::math::Vector3<float>>(argObject);
      result = attacker->VectorIsWithinAttackRange(&position);
    }
  }

  lua_pushboolean(rawState, result ? 1 : 0);
  (void)lua_gettop(rawState);
  return 1;
}

/**
 * Publishes `CAiAttackerImpl:IsWithinAttackRange()` into the sim Lua init set.
 */
CScrLuaInitForm* moho::func_CAiAttackerImplIsWithinAttackRange_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_SimLuaInitSet(),
    kAiAttackerImplIsWithinAttackRangeName,
    &moho::cfunc_CAiAttackerImplIsWithinAttackRange,
    &CScrLuaMetatableFactory<CAiAttackerImpl>::Instance(),
    kAiAttackerImplLuaClassName,
    kAiAttackerImplIsWithinAttackRangeHelpText
  );
  return &binder;
}

/**
 * Unwraps Lua callback context and forwards to `cfunc_CAiAttackerImplIsTooCloseL`.
 */
int moho::cfunc_CAiAttackerImplIsTooClose(
  lua_State* const luaContext
)
{
  return cfunc_CAiAttackerImplIsTooCloseL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Resolves `(attacker, target)` and returns close-range bool status.
 */
int moho::cfunc_CAiAttackerImplIsTooCloseL(
  LuaPlus::LuaState* const state
)
{
  if (!state || !state->m_state) {
    return 0;
  }

  CAiTarget target{};
  CAiAttackerImpl* const attacker =
    ResolveAiAttackerLuaSelfWithTargetArg(state, kAiAttackerImplIsTooCloseHelpText, target);
  if (!attacker) {
    return 0;
  }

  lua_pushboolean(state->m_state, attacker->IsTooClose(&target) ? 1 : 0);
  (void)lua_gettop(state->m_state);
  target.targetEntity.UnlinkFromOwnerChain();
  return 1;
}

/**
 * Publishes `CAiAttackerImpl:GetUnit()` into the sim Lua init set.
 */
CScrLuaInitForm* moho::func_CAiAttackerImplGetUnit_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_SimLuaInitSet(),
    kAiAttackerImplGetUnitName,
    &moho::cfunc_CAiAttackerImplGetUnit,
    &CScrLuaMetatableFactory<CAiAttackerImpl>::Instance(),
    kAiAttackerImplLuaClassName,
    kAiAttackerImplGetUnitHelpText
  );
  return &binder;
}

/**
 * Publishes `CAiAttackerImpl:AttackerWeaponsBusy()` into the sim Lua init set.
 */
CScrLuaInitForm* moho::func_CAiAttackerImplAttackerWeaponsBusy_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_SimLuaInitSet(),
    kAiAttackerImplAttackerWeaponsBusyName,
    &moho::cfunc_CAiAttackerImplAttackerWeaponsBusy,
    &CScrLuaMetatableFactory<CAiAttackerImpl>::Instance(),
    kAiAttackerImplLuaClassName,
    kAiAttackerImplAttackerWeaponsBusyHelpText
  );
  return &binder;
}

/**
 * Publishes `CAiAttackerImpl:GetWeaponCount()` into the sim Lua init set.
 */
CScrLuaInitForm* moho::func_CAiAttackerImplGetWeaponCount_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_SimLuaInitSet(),
    kAiAttackerImplGetWeaponCountName,
    &moho::cfunc_CAiAttackerImplGetWeaponCount,
    &CScrLuaMetatableFactory<CAiAttackerImpl>::Instance(),
    kAiAttackerImplLuaClassName,
    kAiAttackerImplGetWeaponCountHelpText
  );
  return &binder;
}

/**
 * Publishes `CAiAttackerImpl:SetDesiredTarget()` into the sim Lua init set.
 */
CScrLuaInitForm* moho::func_CAiAttackerImplSetDesiredTarget_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_SimLuaInitSet(),
    kAiAttackerImplSetDesiredTargetName,
    &moho::cfunc_CAiAttackerImplSetDesiredTarget,
    &CScrLuaMetatableFactory<CAiAttackerImpl>::Instance(),
    kAiAttackerImplLuaClassName,
    kAiAttackerImplSetDesiredTargetHelpText
  );
  return &binder;
}

/**
 * Publishes `CAiAttackerImpl:GetDesiredTarget()` into the sim Lua init set.
 */
CScrLuaInitForm* moho::func_CAiAttackerImplGetDesiredTarget_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_SimLuaInitSet(),
    kAiAttackerImplGetDesiredTargetName,
    &moho::cfunc_CAiAttackerImplGetDesiredTarget,
    &CScrLuaMetatableFactory<CAiAttackerImpl>::Instance(),
    kAiAttackerImplLuaClassName,
    kAiAttackerImplGetDesiredTargetHelpText
  );
  return &binder;
}

/**
 * Publishes `CAiAttackerImpl:Stop()` into the sim Lua init set.
 */
CScrLuaInitForm* moho::func_CAiAttackerImplStop_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_SimLuaInitSet(),
    kAiAttackerImplStopName,
    &moho::cfunc_CAiAttackerImplStop,
    &CScrLuaMetatableFactory<CAiAttackerImpl>::Instance(),
    kAiAttackerImplLuaClassName,
    kAiAttackerImplStopHelpText
  );
  return &binder;
}

/**
 * Publishes `CAiAttackerImpl:CanAttackTarget()` into the sim Lua init set.
 */
CScrLuaInitForm* moho::func_CAiAttackerImplCanAttackTarget_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_SimLuaInitSet(),
    kAiAttackerImplCanAttackTargetName,
    &moho::cfunc_CAiAttackerImplCanAttackTarget,
    &CScrLuaMetatableFactory<CAiAttackerImpl>::Instance(),
    kAiAttackerImplLuaClassName,
    kAiAttackerImplCanAttackTargetHelpText
  );
  return &binder;
}

/**
 * Publishes `CAiAttackerImpl:FindBestEnemy()` into the sim Lua init set.
 */
CScrLuaInitForm* moho::func_CAiAttackerImplFindBestEnemy_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_SimLuaInitSet(),
    kAiAttackerImplFindBestEnemyName,
    &moho::cfunc_CAiAttackerImplFindBestEnemy,
    &CScrLuaMetatableFactory<CAiAttackerImpl>::Instance(),
    kAiAttackerImplLuaClassName,
    kAiAttackerImplFindBestEnemyHelpText
  );
  return &binder;
}

/**
 * Publishes `CAiAttackerImpl:GetTargetWeapon()` into the sim Lua init set.
 */
CScrLuaInitForm* moho::func_CAiAttackerImplGetTargetWeapon_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_SimLuaInitSet(),
    kAiAttackerImplGetTargetWeaponName,
    &moho::cfunc_CAiAttackerImplGetTargetWeapon,
    &CScrLuaMetatableFactory<CAiAttackerImpl>::Instance(),
    kAiAttackerImplLuaClassName,
    kAiAttackerImplGetTargetWeaponHelpText
  );
  return &binder;
}

/**
 * Publishes `CAiAttackerImpl:GetPrimaryWeapon()` into the sim Lua init set.
 */
CScrLuaInitForm* moho::func_CAiAttackerImplGetPrimaryWeapon_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_SimLuaInitSet(),
    kAiAttackerImplGetPrimaryWeaponName,
    &moho::cfunc_CAiAttackerImplGetPrimaryWeapon,
    &CScrLuaMetatableFactory<CAiAttackerImpl>::Instance(),
    kAiAttackerImplLuaClassName,
    kAiAttackerImplGetPrimaryWeaponHelpText
  );
  return &binder;
}

/**
 * Publishes `CAiAttackerImpl:GetMaxWeaponRange()` into the sim Lua init set.
 */
CScrLuaInitForm* moho::func_CAiAttackerImplGetMaxWeaponRange_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_SimLuaInitSet(),
    kAiAttackerImplGetMaxWeaponRangeName,
    &moho::cfunc_CAiAttackerImplGetMaxWeaponRange,
    &CScrLuaMetatableFactory<CAiAttackerImpl>::Instance(),
    kAiAttackerImplLuaClassName,
    kAiAttackerImplGetMaxWeaponRangeHelpText
  );
  return &binder;
}

/**
 * Publishes `CAiAttackerImpl:IsTooClose()` into the sim Lua init set.
 */
CScrLuaInitForm* moho::func_CAiAttackerImplIsTooClose_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_SimLuaInitSet(),
    kAiAttackerImplIsTooCloseName,
    &moho::cfunc_CAiAttackerImplIsTooClose,
    &CScrLuaMetatableFactory<CAiAttackerImpl>::Instance(),
    kAiAttackerImplLuaClassName,
    kAiAttackerImplIsTooCloseHelpText
  );
  return &binder;
}

/**
 * Reads attacker + target entity from Lua and returns attacker
 * `IsTargetExempt(...)` predicate result.
 */
int moho::cfunc_CAiAttackerImplIsTargetExemptL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 2, kAiAttackerImplIsTargetExemptHelpText);

  const LuaPlus::LuaObject attackerObject(LuaPlus::LuaStackObject(state, 1));
  CAiAttackerImpl* const attacker = SCR_FromLua_CAiAttackerImpl(attackerObject, state);
  const LuaPlus::LuaObject targetObject(LuaPlus::LuaStackObject(state, 2));
  Entity* const targetEntity = SCR_FromLua_Entity(targetObject, state);

  const bool isExempt = attacker->IsTargetExempt(targetEntity);
  lua_pushboolean(state->m_state, isExempt ? 1 : 0);
  (void)lua_gettop(state->m_state);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CAiAttackerImplIsTargetExemptL`.
 */
int moho::cfunc_CAiAttackerImplIsTargetExempt(
  lua_State* const luaContext
)
{
  return cfunc_CAiAttackerImplIsTargetExemptL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes `CAiAttackerImpl:IsTargetExempt()` into the sim Lua init set.
 */
CScrLuaInitForm* moho::func_CAiAttackerImplIsTargetExempt_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_SimLuaInitSet(),
    kAiAttackerImplIsTargetExemptName,
    &moho::cfunc_CAiAttackerImplIsTargetExempt,
    &CScrLuaMetatableFactory<CAiAttackerImpl>::Instance(),
    kAiAttackerImplLuaClassName,
    kAiAttackerImplIsTargetExemptHelpText
  );
  return &binder;
}

/**
 * Resolves an attacker slaved-target pointer and pushes a serialized
 * `CAiTarget` Lua object or `nil` when no slaved target exists.
 */
int moho::cfunc_CAiAttackerImplHasSlavedTargetL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 1, kAiAttackerImplHasSlavedTargetHelpText);

  const LuaPlus::LuaObject attackerObject(LuaPlus::LuaStackObject(state, 1));
  CAiAttackerImpl* const attacker = SCR_FromLua_CAiAttackerImpl(attackerObject, state);

  UnitWeapon* slavedWeapon = nullptr;
  CAiTarget* const slavedTarget = attacker->HasSlavedTarget(&slavedWeapon);
  (void)slavedWeapon;
  if (slavedTarget) {
    LuaPlus::LuaObject targetObject;
    SCR_ToLua_CAiTarget(targetObject, state, *slavedTarget);
    targetObject.PushStack(state);
  } else {
    lua_pushnil(state->m_state);
    (void)lua_gettop(state->m_state);
  }
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CAiAttackerImplHasSlavedTargetL`.
 */
int moho::cfunc_CAiAttackerImplHasSlavedTarget(
  lua_State* const luaContext
)
{
  return cfunc_CAiAttackerImplHasSlavedTargetL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes `CAiAttackerImpl:HasSlavedTarget()` into the sim Lua init set.
 */
CScrLuaInitForm* moho::func_CAiAttackerImplHasSlavedTarget_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_SimLuaInitSet(),
    kAiAttackerImplHasSlavedTargetName,
    &moho::cfunc_CAiAttackerImplHasSlavedTarget,
    &CScrLuaMetatableFactory<CAiAttackerImpl>::Instance(),
    kAiAttackerImplLuaClassName,
    kAiAttackerImplHasSlavedTargetHelpText
  );
  return &binder;
}

/**
 * Resolves attacker from Lua and dispatches `ResetReportingState()`.
 */
int moho::cfunc_CAiAttackerImplResetReportingStateL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 1, kAiAttackerImplResetReportingStateHelpText);

  const LuaPlus::LuaObject attackerObject(LuaPlus::LuaStackObject(state, 1));
  CAiAttackerImpl* const attacker = SCR_FromLua_CAiAttackerImpl(attackerObject, state);
  attacker->ResetReportingState();
  return 0;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CAiAttackerImplResetReportingStateL`.
 */
int moho::cfunc_CAiAttackerImplResetReportingState(
  lua_State* const luaContext
)
{
  return cfunc_CAiAttackerImplResetReportingStateL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes `CAiAttackerImpl:ResetReportingState()` into the sim Lua init
 * set.
 */
CScrLuaInitForm* moho::func_CAiAttackerImplResetReportingState_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_SimLuaInitSet(),
    kAiAttackerImplResetReportingStateName,
    &moho::cfunc_CAiAttackerImplResetReportingState,
    &CScrLuaMetatableFactory<CAiAttackerImpl>::Instance(),
    kAiAttackerImplLuaClassName,
    kAiAttackerImplResetReportingStateHelpText
  );
  return &binder;
}

/**
 * Resolves attacker + target entity and dispatches `ForceEngage(...)`.
 */
int moho::cfunc_CAiAttackerImplForceEngageL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 1, kAiAttackerImplForceEngageHelpText);

  const LuaPlus::LuaObject attackerObject(LuaPlus::LuaStackObject(state, 1));
  CAiAttackerImpl* const attacker = SCR_FromLua_CAiAttackerImpl(attackerObject, state);
  const LuaPlus::LuaObject targetObject(LuaPlus::LuaStackObject(state, 2));
  Entity* const targetEntity = SCR_FromLua_Entity(targetObject, state);
  attacker->ForceEngage(targetEntity);
  return 0;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CAiAttackerImplForceEngageL`.
 */
int moho::cfunc_CAiAttackerImplForceEngage(
  lua_State* const luaContext
)
{
  return cfunc_CAiAttackerImplForceEngageL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes `CAiAttackerImpl:ForceEngage()` into the sim Lua init set.
 */
CScrLuaInitForm* moho::func_CAiAttackerImplForceEngage_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_SimLuaInitSet(),
    kAiAttackerImplForceEngageName,
    &moho::cfunc_CAiAttackerImplForceEngage,
    &CScrLuaMetatableFactory<CAiAttackerImpl>::Instance(),
    kAiAttackerImplLuaClassName,
    kAiAttackerImplForceEngageHelpText
  );
  return &binder;
}

CScrLuaInitForm* moho::register_CAiAttackerImplLuaInitFormAnchor()
{
  CScrLuaInitFormSet* const simSet = moho::SCR_FindLuaInitFormSet("Sim");
  if (simSet == nullptr) {
    gRecoveredSimLuaInitFormPrev_off_F59A00 = nullptr;
    return nullptr;
  }

  CScrLuaInitForm* const previousHead = simSet->mForms;
  gRecoveredSimLuaInitFormPrev_off_F59A00 = previousHead;
  // Our equivalent is a real C++ object whose constructor already calls AddInit, and re-doing it
  // here published the address of a CScrLuaInitForm* variable as the list head - a null vtable
  // pointer that crashed RunLuaInitFormSetIfPresent. See CPrefetchSet.cpp. simSet->mForms =
  // reinterpret_cast<CScrLuaInitForm*>(&gRecoveredSimLuaInitFormAnchor_off_F599F0);
  return previousHead;
}

/**
 * Forwards the startup thunk to `func_CAiAttackerImplGetUnit_LuaFuncDef`.
 */
CScrLuaInitForm* moho::register_CAiAttackerImplGetUnit_LuaFuncDef()
{
  return ForwardAiAttackerLuaThunk<&func_CAiAttackerImplGetUnit_LuaFuncDef>();
}

/**
 * Forwards the startup thunk to `func_CAiAttackerImplAttackerWeaponsBusy_LuaFuncDef`.
 */
CScrLuaInitForm* moho::register_CAiAttackerImplAttackerWeaponsBusy_LuaFuncDef()
{
  return ForwardAiAttackerLuaThunk<&func_CAiAttackerImplAttackerWeaponsBusy_LuaFuncDef>();
}

/**
 * Forwards the startup thunk to `func_CAiAttackerImplGetWeaponCount_LuaFuncDef`.
 */
CScrLuaInitForm* moho::register_CAiAttackerImplGetWeaponCount_LuaFuncDef()
{
  return ForwardAiAttackerLuaThunk<&func_CAiAttackerImplGetWeaponCount_LuaFuncDef>();
}

/**
 * Forwards the startup thunk to `func_CAiAttackerImplSetDesiredTarget_LuaFuncDef`.
 */
CScrLuaInitForm* moho::register_CAiAttackerImplSetDesiredTarget_LuaFuncDef()
{
  return ForwardAiAttackerLuaThunk<&func_CAiAttackerImplSetDesiredTarget_LuaFuncDef>();
}

/**
 * Forwards the startup thunk to `func_CAiAttackerImplGetDesiredTarget_LuaFuncDef`.
 */
CScrLuaInitForm* moho::register_CAiAttackerImplGetDesiredTarget_LuaFuncDef()
{
  return ForwardAiAttackerLuaThunk<&func_CAiAttackerImplGetDesiredTarget_LuaFuncDef>();
}

/**
 * Forwards the startup thunk to `func_CAiAttackerImplStop_LuaFuncDef`.
 */
CScrLuaInitForm* moho::register_CAiAttackerImplStop_LuaFuncDef()
{
  return ForwardAiAttackerLuaThunk<&func_CAiAttackerImplStop_LuaFuncDef>();
}

/**
 * Forwards the startup thunk to `func_CAiAttackerImplCanAttackTarget_LuaFuncDef`.
 */
CScrLuaInitForm* moho::register_CAiAttackerImplCanAttackTarget_LuaFuncDef()
{
  return ForwardAiAttackerLuaThunk<&func_CAiAttackerImplCanAttackTarget_LuaFuncDef>();
}

/**
 * Forwards the startup thunk to `func_CAiAttackerImplFindBestEnemy_LuaFuncDef`.
 */
CScrLuaInitForm* moho::register_CAiAttackerImplFindBestEnemy_LuaFuncDef()
{
  return ForwardAiAttackerLuaThunk<&func_CAiAttackerImplFindBestEnemy_LuaFuncDef>();
}

/**
 * Forwards the startup thunk to `func_CAiAttackerImplGetTargetWeapon_LuaFuncDef`.
 */
CScrLuaInitForm* moho::register_CAiAttackerImplGetTargetWeapon_LuaFuncDef()
{
  return ForwardAiAttackerLuaThunk<&func_CAiAttackerImplGetTargetWeapon_LuaFuncDef>();
}

/**
 * Forwards the startup thunk to `func_CAiAttackerImplGetPrimaryWeapon_LuaFuncDef`.
 */
CScrLuaInitForm* moho::register_CAiAttackerImplGetPrimaryWeapon_LuaFuncDef()
{
  return ForwardAiAttackerLuaThunk<&func_CAiAttackerImplGetPrimaryWeapon_LuaFuncDef>();
}

/**
 * Forwards the startup thunk to `func_CAiAttackerImplGetMaxWeaponRange_LuaFuncDef`.
 */
CScrLuaInitForm* moho::register_CAiAttackerImplGetMaxWeaponRange_LuaFuncDef()
{
  return ForwardAiAttackerLuaThunk<&func_CAiAttackerImplGetMaxWeaponRange_LuaFuncDef>();
}

/**
 * Forwards the startup thunk to `func_CAiAttackerImplIsWithinAttackRange_LuaFuncDef`.
 */
CScrLuaInitForm* moho::register_CAiAttackerImplIsWithinAttackRange_LuaFuncDef()
{
  return ForwardAiAttackerLuaThunk<&func_CAiAttackerImplIsWithinAttackRange_LuaFuncDef>();
}

/**
 * Forwards the startup thunk to `func_CAiAttackerImplIsTooClose_LuaFuncDef`.
 */
CScrLuaInitForm* moho::register_CAiAttackerImplIsTooClose_LuaFuncDef()
{
  return ForwardAiAttackerLuaThunk<&func_CAiAttackerImplIsTooClose_LuaFuncDef>();
}

/**
 * Forwards the startup thunk to `func_CAiAttackerImplIsTargetExempt_LuaFuncDef`.
 */
CScrLuaInitForm* moho::register_CAiAttackerImplIsTargetExempt_LuaFuncDef()
{
  return ForwardAiAttackerLuaThunk<&func_CAiAttackerImplIsTargetExempt_LuaFuncDef>();
}

/**
 * Forwards the startup thunk to `func_CAiAttackerImplHasSlavedTarget_LuaFuncDef`.
 */
CScrLuaInitForm* moho::register_CAiAttackerImplHasSlavedTarget_LuaFuncDef()
{
  return ForwardAiAttackerLuaThunk<&func_CAiAttackerImplHasSlavedTarget_LuaFuncDef>();
}

/**
 * Forwards the startup thunk to `func_CAiAttackerImplResetReportingState_LuaFuncDef`.
 */
CScrLuaInitForm* moho::register_CAiAttackerImplResetReportingState_LuaFuncDef()
{
  return ForwardAiAttackerLuaThunk<&func_CAiAttackerImplResetReportingState_LuaFuncDef>();
}

/**
 * Forwards the startup thunk to `func_CAiAttackerImplForceEngage_LuaFuncDef`.
 */
CScrLuaInitForm* moho::register_CAiAttackerImplForceEngage_LuaFuncDef()
{
  return ForwardAiAttackerLuaThunk<&func_CAiAttackerImplForceEngage_LuaFuncDef>();
}

/**
 * Allocates and stores the startup Lua factory index lane for
 * `CScrLuaMetatableFactory<CAiAttackerImpl>`.
 */
int moho::register_CScrLuaMetatableFactory_CAiAttackerImpl_Index()
{
  return RegisterRecoveredFactoryIndex<&gRecoveredCScrLuaMetatableFactoryCAiAttackerImplIndex>();
}

namespace
{
  /**
   * Drives this file's Lua binder definitions.
   *
   * Each `func_*_LuaFuncDef` builds a function-local `CScrLuaBinder` and links
   * it into its init-form set.
   *
   * This object is that call, and the source-level invocation that keeps these
   * definitions off the linker's dead-strip list.
   */
  struct CAiAttackerImplLuaFuncDefBootstrap
  {
    CAiAttackerImplLuaFuncDefBootstrap()
    {
      (void)::moho::func_CAiAttackerImplIsWithinAttackRange_LuaFuncDef();
      (void)::moho::func_CAiAttackerImplGetUnit_LuaFuncDef();
      (void)::moho::func_CAiAttackerImplAttackerWeaponsBusy_LuaFuncDef();
      (void)::moho::func_CAiAttackerImplGetWeaponCount_LuaFuncDef();
      (void)::moho::func_CAiAttackerImplSetDesiredTarget_LuaFuncDef();
      (void)::moho::func_CAiAttackerImplGetDesiredTarget_LuaFuncDef();
      (void)::moho::func_CAiAttackerImplStop_LuaFuncDef();
      (void)::moho::func_CAiAttackerImplCanAttackTarget_LuaFuncDef();
      (void)::moho::func_CAiAttackerImplFindBestEnemy_LuaFuncDef();
      (void)::moho::func_CAiAttackerImplGetTargetWeapon_LuaFuncDef();
      (void)::moho::func_CAiAttackerImplGetPrimaryWeapon_LuaFuncDef();
      (void)::moho::func_CAiAttackerImplGetMaxWeaponRange_LuaFuncDef();
      (void)::moho::func_CAiAttackerImplIsTooClose_LuaFuncDef();
      (void)::moho::func_CAiAttackerImplIsTargetExempt_LuaFuncDef();
      (void)::moho::func_CAiAttackerImplHasSlavedTarget_LuaFuncDef();
      (void)::moho::func_CAiAttackerImplResetReportingState_LuaFuncDef();
      (void)::moho::func_CAiAttackerImplForceEngage_LuaFuncDef();
    }
  };

  const CAiAttackerImplLuaFuncDefBootstrap gCAiAttackerImplLuaFuncDefBootstrap{};

  moho::CScrLuaClassBinder gAttackerMethodsClassBinder(
    moho::SCR_SimLuaInitSet(),
    "moho.CAiAttackerImpl_methods",
    &moho::CScrLuaMetatableFactory<moho::CAiAttackerImpl>::Instance(),
    "CAiAttackerImpl",
    ""
  );
} // namespace

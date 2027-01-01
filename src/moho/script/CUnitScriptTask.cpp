// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/script/CUnitScriptTask.h"
#include "moho/lua/CScrLuaObjectFactory.h"

#include <cmath>
#include <exception>
#include <cstdint>
#include <typeinfo>

#include "moho/math/Vector3.h"
#include "scfa/core/containers/ArchiveSerialization.h"
#include "scfa/core/containers/Rect2.h"
#include "scfa/core/containers/String.h"
#include "scfa/core/reflection/SerializationError.h"
#include "scfa/core/utils/Logging.h"
#include "legacy/math/X87Math.h"
#include "lua/LuaPrimitives.h"
#include "moho/ai/CAiTarget.h"
#include "moho/ai/EAiTargetType.h"
#include "moho/ai/IAiCommandDispatchImpl.h"
#include "moho/entity/Entity.h"
#include "moho/lua/CScrLuaBinder.h"
#include "moho/lua/CScrLuaInitForm.h"
#include "moho/misc/WeakPtr.h"
#include "moho/path/SNavGoal.h"
#include "moho/script/CScriptEvent.h"
#include "moho/sim/SFootprint.h"
#include "moho/unit/Broadcaster.h"
#include "moho/unit/CUnitCommand.h"
#include "moho/unit/CUnitCommandQueue.h"
#include "moho/unit/core/Unit.h"
#include "moho/unit/tasks/CUnitMoveTask.h"
#include "moho/containers/SCoordsVec2.h"
#include "moho/render/camera/VTransform.h"
#include "scfa/core/reflection/Reflection.h"

using namespace moho;

namespace
{
  constexpr const char* kGetUnitName = "GetUnit";
  constexpr const char* kGetUnitHelpText = "Get the unit performing the task";
  constexpr const char* kSetAIResultName = "SetAIResult";
  constexpr const char* kSetAIResultHelpText = "Set the AI result, success or fail";
  constexpr const char* kUnitScriptTaskLuaClassName = "CUnitScriptTask";
  constexpr const char* kLUnitMoveName = "LUnitMove";
  constexpr const char* kLUnitMoveHelpText = "ScriptTask.LUnitMove(self,target)";
  constexpr const char* kLUnitMoveGroupName = "<global>";
  constexpr const char* kLUnitMoveCannotDeduceTarget = "Unable to find a target from lua object.";
  constexpr const char* kLUnitMoveNearName = "LUnitMoveNear";
  constexpr const char* kLUnitMoveNearHelpText = "ScriptTask.LUnitMoveNear(self,target,range)";

  /**
   * Resolves and caches the reflected runtime type for `CUnitScriptTask`.
   */
  [[nodiscard]] scfa::RType* CachedCUnitScriptTaskType()
  {
    if (!CUnitScriptTask::sType) {
      CUnitScriptTask::sType = scfa::LookupRType(typeid(CUnitScriptTask));
    }
    return CUnitScriptTask::sType;
  }

  [[nodiscard]] scfa::RType* CachedCScriptObjectType()
  {
    return CScriptObject::StaticGetClass();
  }

  /**
   * Resolves task class name from `sourceArgs["TaskName"]`, writes script
   * path, imports task module, and falls back to `ScriptTask` class lane.
   */
  [[nodiscard]] LuaPlus::LuaObject ResolveTaskClassFromSourceArgs(
    CUnitScriptTask* const task,
    const LuaPlus::LuaObject& sourceArgs
  )
  {
    LuaPlus::LuaObject taskClass{};
    LuaPlus::LuaState* const state = sourceArgs.GetActiveState();
    if (!task || !state) {
      return taskClass;
    }

    LuaPlus::LuaObject taskNameObject = sourceArgs.GetByName("TaskName");
    const char* taskName = (!taskNameObject.IsNil()) ? taskNameObject.GetString() : nullptr;
    if (taskName == nullptr || taskName[0] == '\0') {
      taskName = "ScriptTask";
    }

    // The path is read here once more after the import, whose script can end the order and delete the task.
    const fa::string scriptPath = scfa::STR_Printf("/lua/sim/tasks/%s.lua", taskName);
    task->mTaskScriptPath = scriptPath;

    taskClass.AssignNil(state);
    const LuaPlus::LuaObject importedTaskModule = SCR_Import(state, scriptPath.c_str());
    if (!importedTaskModule.IsNil()) {
      taskClass = importedTaskModule.GetByName(taskName);
    }

    if (taskClass.IsNil()) {
      scfa::Logf("Task %s is missing, using ScriptTask directly", taskName);
      const LuaPlus::LuaObject scriptTaskModule = SCR_Import(state, "/lua/sim/ScriptTask.lua");
      taskClass = scriptTaskModule.GetByName("ScriptTask");
    }

    return taskClass;
  }

  [[nodiscard]] scfa::RRef MakeCUnitScriptTaskRef(
    CUnitScriptTask* object
  )
  {
    scfa::RRef ref{};
    ref.mObj = object;
    ref.mType = CachedCUnitScriptTaskType();
    return ref;
  }

  [[nodiscard]] scfa::RRef MakeCUnitCommandRef(
    CUnitCommand* command
  )
  {
    scfa::RRef ref{};
    ref.mObj = nullptr;
    ref.mType = scfa::RTypeOf<CUnitCommand>();
    if (!command) {
      return ref;
    }

    scfa::RType* dynamicType = ref.mType;
    try {
      dynamicType = scfa::LookupRType(typeid(*command));
    } catch (...) {
      dynamicType = ref.mType;
    }

    std::int32_t baseOffset = 0;
    const bool isDerived =
      dynamicType != nullptr && ref.mType != nullptr && dynamicType->IsDerivedFrom(ref.mType, &baseOffset);
    if (!isDerived) {
      ref.mObj = command;
      ref.mType = dynamicType;
      return ref;
    }

    ref.mObj = scfa::CompleteObject(command, baseOffset);
    ref.mType = dynamicType;
    return ref;
  }

  [[nodiscard]] CUnitCommand* ReadTrackedCUnitCommandPointer(
    scfa::ReadArchive* archive,
    const scfa::RRef& ownerRef
  )
  {
    const scfa::TrackedPointerInfo& tracked = scfa::ReadRawPointer(archive, ownerRef);
    if (!tracked.object) {
      return nullptr;
    }

    scfa::RRef source{};
    source.mObj = tracked.object;
    source.mType = tracked.type;

    const scfa::RRef upcast = scfa::REF_UpcastPtr(source, scfa::RTypeOf<CUnitCommand>());
    if (upcast.mObj) {
      return static_cast<CUnitCommand*>(upcast.mObj);
    }

    const char* const expected =
      scfa::RTypeOf<CUnitCommand>() ? scfa::RTypeOf<CUnitCommand>()->GetName() : "CUnitCommand";
    const char* const actual = source.GetTypeName();
    const fa::string msg = scfa::STR_Printf(
      "Archive read failure: expected a pointer to some object of type \"%s\", but found an object of type \"%s\" "
      "instead",
      expected ? expected : "CUnitCommand",
      actual ? actual : "null"
    );
    throw scfa::SerializationError(msg.c_str());
  }

} // namespace

scfa::RType* CUnitScriptTask::sType = nullptr;
CScrLuaMetatableFactory<CUnitScriptTask> CScrLuaMetatableFactory<CUnitScriptTask>::sInstance{};

/**
 * Stores one metatable-factory index used by `CScrLuaObjectFactory::Get`.
 */
moho::CScrLuaMetatableFactory<moho::CUnitScriptTask>::CScrLuaMetatableFactory()
  : CScrLuaObjectFactory(CScrLuaObjectFactory::AllocateFactoryObjectIndex())
{}

moho::CScrLuaMetatableFactory<moho::CUnitScriptTask>& moho::CScrLuaMetatableFactory<moho::CUnitScriptTask>::Instance()
{
  return sInstance;
}

/**
 * Creates the default metatable used by `CUnitScriptTask` Lua userdata.
 */
LuaPlus::LuaObject moho::CScrLuaMetatableFactory<moho::CUnitScriptTask>::Create(
  LuaPlus::LuaState* const state
)
{
  return SCR_CreateSimpleMetatable(state);
}

CUnitScriptTask::CUnitScriptTask()
  : CCommandTask()
  , CScriptObject()
  , Listener<ECommandEvent>()
  , mSourceCommand(nullptr)
  , mSourceLuaObj()
  , mTaskClassLua()
  , mTaskScriptPath()
{}

CUnitScriptTask::CUnitScriptTask(
  IAiCommandDispatchImpl* const dispatchTask,
  const LuaPlus::LuaObject& sourceArgs
)
  : CCommandTask(static_cast<CCommandTask*>(dispatchTask))
  , CScriptObject()
  , Listener<ECommandEvent>()
  , mSourceCommand(nullptr)
  , mSourceLuaObj(sourceArgs)
  , mTaskClassLua()
  , mTaskScriptPath()
{
  if (mUnit != nullptr && mUnit->CommandQueue != nullptr) {
    mSourceCommand = mUnit->CommandQueue->GetCurrentCommand();
  }

  if (mSourceCommand != nullptr) {
    mSourceCommand->AddListener(this);
  }

  // Added in our engine implementation: the scripts can end the order, which deletes this task while it is made.
  const CTaskDestroyWatch watch(*this);
  const LuaPlus::LuaObject taskClass = ResolveTaskClassFromSourceArgs(this, mSourceLuaObj);
  if (IsTaskDestroyed(watch.Flag())) {
    return;
  }
  mTaskClassLua = taskClass;

  LuaPlus::LuaObject nilArg1{};
  LuaPlus::LuaObject nilArg2{};
  LuaPlus::LuaObject nilArg3{};
  LuaPlus::LuaState* const state = mSourceLuaObj.GetActiveState();
  if (state != nullptr) {
    nilArg1.AssignNil(state);
    nilArg2.AssignNil(state);
    nilArg3.AssignNil(state);
  }

  CreateLuaObject(taskClass, nilArg1, nilArg2, nilArg3);
  if (IsTaskDestroyed(watch.Flag())) {
    return;
  }
  LuaCall("OnCreate", &mSourceLuaObj);
}

void CUnitScriptTask::Create(
  IAiCommandDispatchImpl* const dispatchTask,
  LuaPlus::LuaObject* const sourceArgs
)
{
  if (sourceArgs != nullptr) {
    (void)new CUnitScriptTask(dispatchTask, *sourceArgs);
    return;
  }

  const LuaPlus::LuaObject emptyArgs{};
  (void)new CUnitScriptTask(dispatchTask, emptyArgs);
}

CUnitScriptTask::~CUnitScriptTask()
{
  CallbackStr("OnDestroy");
  ListUnlink();
}

scfa::RType* CUnitScriptTask::GetClass() const
{
  return CachedCUnitScriptTaskType();
}

scfa::RRef CUnitScriptTask::GetDerivedObjectRef()
{
  return MakeCUnitScriptTaskRef(this);
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CUnitScriptTaskGetUnitL`.
 */
int moho::cfunc_CUnitScriptTaskGetUnit(
  lua_State* const luaContext
)
{
  return cfunc_CUnitScriptTaskGetUnitL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the `CUnitScriptTask:GetUnit()` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CUnitScriptTaskGetUnit_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_SimLuaInitSet(),
    kGetUnitName,
    &moho::cfunc_CUnitScriptTaskGetUnit,
    &CScrLuaMetatableFactory<CUnitScriptTask>::Instance(),
    kUnitScriptTaskLuaClassName,
    kGetUnitHelpText
  );
  return &binder;
}

/**
 * Resolves one `CUnitScriptTask` and pushes owner-unit Lua userdata.
 */
int moho::cfunc_CUnitScriptTaskGetUnitL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 1, kGetUnitHelpText);

  const LuaPlus::LuaObject taskObject(LuaPlus::LuaStackObject(state, 1));
  CUnitScriptTask* const task = SCR_FromLua_CUnitScriptTask(taskObject, state);
  task->mUnit->mLuaObj.PushStack(state);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CUnitScriptTaskSetAIResultL`.
 */
int moho::cfunc_CUnitScriptTaskSetAIResult(
  lua_State* const luaContext
)
{
  return cfunc_CUnitScriptTaskSetAIResultL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the `CUnitScriptTask:SetAIResult(result)` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CUnitScriptTaskSetAIResult_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_SimLuaInitSet(),
    kSetAIResultName,
    &moho::cfunc_CUnitScriptTaskSetAIResult,
    &CScrLuaMetatableFactory<CUnitScriptTask>::Instance(),
    kUnitScriptTaskLuaClassName,
    kSetAIResultHelpText
  );
  return &binder;
}

/**
 * Resolves one `CUnitScriptTask` and writes one integer AI-result lane.
 */
int moho::cfunc_CUnitScriptTaskSetAIResultL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 2, kSetAIResultHelpText);

  const LuaPlus::LuaObject taskObject(LuaPlus::LuaStackObject(state, 1));
  CUnitScriptTask* const task = SCR_FromLua_CUnitScriptTask(taskObject, state);

  LuaPlus::LuaStackObject resultArg(state, 2);
  if (lua_type(rawState, 2) != LUA_TNUMBER) {
    resultArg.TypeError("integer");
  }

  const int rawResult = fa::TruncateToInt(lua_tonumber(rawState, 2));
  *task->mDispatchResult = static_cast<EAiResult>(rawResult);
  return 0;
}

/**
 * Lua-bound `ScriptTask.LUnitMove(self, target)` body. Resolves the bound `CUnitScriptTask` from argument 1, parses
 * argument 2 as a Lua AI-target payload.
 */
int moho::cfunc_LUnitMoveL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 2, kLUnitMoveHelpText);

  const LuaPlus::LuaObject taskObject(LuaPlus::LuaStackObject(state, 1));
  CUnitScriptTask* const task = SCR_FromLua_CUnitScriptTask(taskObject, state);

  const LuaPlus::LuaObject targetObject(LuaPlus::LuaStackObject(state, 2));
  Sim* const sim = lua_getglobaluserdata(rawState);

  CAiTarget target{};
  (void)target.GetLuaTarget(sim, targetObject);

  if (target.targetType == EAiTargetType::AITARGET_None) {
    // `LuaState::Error` raises `lua_error`, which longjmps out of this frame;
    // control never returns.
    LuaPlus::LuaState::Error(state, kLUnitMoveCannotDeduceTarget);
    return 0;
  }

  const SFootprint& footprint = task->mUnit->GetFootprint();
  const moho::math::Vector3f targetPos = target.GetTargetPosGun(false);

  // Each `pos - size * 0.5` is stored as a float and converted with a bare x87
  // `fld`/`fistp` (round to nearest, ties to even -- not `__ftol` truncation).
  // The low 16 bits are then written as a `word` and sign-extended back when
  // the Rect2i field is read.
  const float halfFootprintX = static_cast<float>(footprint.mSizeX) * 0.5f;
  const float halfFootprintZ = static_cast<float>(footprint.mSizeZ) * 0.5f;
  const int originX = static_cast<int>(static_cast<std::int16_t>(fa::RoundToInt(targetPos.x - halfFootprintX)));
  const int originZ = static_cast<int>(static_cast<std::int16_t>(fa::RoundToInt(targetPos.z - halfFootprintZ)));

  SNavGoal goal{};
  goal.mPos1 = scfa::Rect2i{originX, originZ, originX + 1, originZ + 1};
  goal.mPos2 = scfa::Rect2i{0, 0, 0, 0};
  goal.mLayer = LAYER_None;

  (void)NewMoveTask(goal, task, 0, nullptr, 0);
  return 0;
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_LUnitMoveL`.
 */
int moho::cfunc_LUnitMove(
  lua_State* const luaContext
)
{
  return cfunc_LUnitMoveL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the global Lua binder for `ScriptTask.LUnitMove(self,target)`.
 */
moho::CScrLuaInitForm* moho::func_LUnitMove_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_SimLuaInitSet(), kLUnitMoveName, &moho::cfunc_LUnitMove, nullptr, kLUnitMoveGroupName, kLUnitMoveHelpText
  );
  return &binder;
}

namespace
{
  /**
   * Computes the target grid-cell rectangle for one AI target. For an entity target it uses the entity's world
   * origin-bone position + footprint.
   */
  [[nodiscard]] scfa::Rect2i* ComputeTargetGridRect(
    const moho::CAiTarget* const target,
    scfa::Rect2i* const out
  )
  {
    if (target->targetType == moho::EAiTargetType::AITARGET_Entity) {
      moho::Entity* const entity = target->targetEntity.GetObjectPtr();
      if (entity != nullptr) {
        const moho::VTransform worldTransform = entity->GetBoneWorldTransform(-1);
        const moho::SCoordsVec2 centerXZ{worldTransform.pos_.x, worldTransform.pos_.z};
        return moho::COORDS_ToGridRect(out, centerXZ, entity->GetFootprint());
      }
    } else if (target->targetType == moho::EAiTargetType::AITARGET_Ground) {
      // Each `pos - 0.5` is converted with a bare x87 `fld`/`fistp` (round to
      // nearest, ties to even -- not `__ftol` truncation), then read back
      // through `movsx word` so out-of-range ground targets fold to int16 the
      // same way.
      const auto originX = static_cast<std::int16_t>(fa::RoundToInt(target->position.x - 0.5f));
      const auto originZ = static_cast<std::int16_t>(fa::RoundToInt(target->position.z - 0.5f));
      out->x0 = originX;
      out->z0 = originZ;
      out->x1 = originX + 1;
      out->z1 = originZ + 1;
      return out;
    }

    out->x0 = 0;
    out->z0 = 0;
    out->x1 = 0;
    out->z1 = 0;
    return out;
  }

  /**
   * Builds one `SNavGoal` whose inner rect (`mPos2`) is the footprint-origin- adjusted target cell rect and whose outer
   * rect (`mPos1`) is that rect expanded by `range`, then issues a move via `NewMoveTask`.
   */
  void IssueMoveToGridRect(
    const int range,
    moho::CCommandTask* const task,
    const scfa::Rect2i* const cellRect
  )
  {
    const moho::SFootprint& footprint = task->mUnit->GetFootprint();

    moho::SNavGoal goal{};
    goal.mPos2.x0 = 1 - static_cast<int>(footprint.mSizeX) + cellRect->x0;
    goal.mPos2.z0 = 1 - static_cast<int>(footprint.mSizeZ) + cellRect->z0;
    goal.mPos2.x1 = cellRect->x1;
    goal.mPos2.z1 = cellRect->z1;
    goal.mLayer = moho::LAYER_None;
    goal.mPos1.x0 = goal.mPos2.x0 - range;
    goal.mPos1.z0 = goal.mPos2.z0 - range;
    goal.mPos1.x1 = range + cellRect->x1;
    goal.mPos1.z1 = range + goal.mPos2.z1;

    (void)moho::NewMoveTask(goal, task, 0, nullptr, 0);
  }
} // namespace

/**
 * Lua-bound `ScriptTask.LUnitMoveNear(self,target,range)` body. Resolves the bound `CUnitScriptTask` (arg 1), parses
 * arg 2 as a Lua AI-target, requires arg 3 to be a number range.
 */
int moho::cfunc_LUnitMoveNearL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 3, kLUnitMoveNearHelpText);

  const LuaPlus::LuaObject taskObject(LuaPlus::LuaStackObject(state, 1));
  CUnitScriptTask* const task = SCR_FromLua_CUnitScriptTask(taskObject, state);

  const LuaPlus::LuaObject targetObject(LuaPlus::LuaStackObject(state, 2));
  Sim* const sim = lua_getglobaluserdata(rawState);

  CAiTarget target{};
  (void)target.GetLuaTarget(sim, targetObject);

  if (target.targetType != EAiTargetType::AITARGET_None) {
    LuaPlus::LuaStackObject rangeArg(state, 3);
    if (lua_type(rawState, 3) != LUA_TNUMBER) {
      rangeArg.TypeError("integer");
    }
    const int range = fa::TruncateToInt(lua_tonumber(rawState, 3));

    scfa::Rect2i cellRect{};
    (void)ComputeTargetGridRect(&target, &cellRect);
    IssueMoveToGridRect(range, task, &cellRect);
  } else {
    // `LuaState::Error` raises `lua_error`, which longjmps out of this frame;
    // control never returns.
    LuaPlus::LuaState::Error(state, kLUnitMoveCannotDeduceTarget);
  }

  // The `CAiTarget target` local's destructor unlinks `target.targetEntity` from
  // its owner weak-link chain at scope exit.
  return 0;
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_LUnitMoveNearL`.
 */
int moho::cfunc_LUnitMoveNear(
  lua_State* const luaContext
)
{
  return cfunc_LUnitMoveNearL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the global `ScriptTask.LUnitMoveNear(self,target,range)` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_LUnitMoveNear_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_SimLuaInitSet(),
    kLUnitMoveNearName,
    &moho::cfunc_LUnitMoveNear,
    nullptr,
    kLUnitMoveGroupName,
    kLUnitMoveNearHelpText
  );
  return &binder;
}

/**
 * Tail-forwards one CUnitScriptTask serializer-load thunk alias into
 * `CUnitScriptTask::MemberDeserialize`.
 */
namespace moho
{
} // namespace moho

void CUnitScriptTask::MemberDeserialize(
  scfa::ReadArchive* const archive,
  const int version
)
{
  if (version < 1) {
    throw scfa::SerializationError("unsupported release of CUnitScriptTask");
  }

  scfa::RRef owner{};
  archive->Read(scfa::RTypeOf<CCommandTask>(), this, owner);

  CScriptObject* const scriptObject = static_cast<CScriptObject*>(this);
  scfa::RRef scriptOwner{};
  archive->Read(CachedCScriptObjectType(), scriptObject, scriptOwner);

  scfa::RRef pointerOwner{};
  mSourceCommand = ReadTrackedCUnitCommandPointer(archive, pointerOwner);

  scfa::RRef luaOwner{};
  archive->Read(scfa::RTypeOf<LuaPlus::LuaObject>(), &mSourceLuaObj, luaOwner);
}

void CUnitScriptTask::MemberSerialize(
  scfa::WriteArchive* const archive,
  const int version
)
{
  if (version < 1) {
    throw scfa::SerializationError("unsupported release of CUnitScriptTask");
  }

  scfa::RRef owner{};
  archive->Write(scfa::RTypeOf<CCommandTask>(), this, owner);

  CScriptObject* const scriptObject = static_cast<CScriptObject*>(this);
  scfa::RRef scriptOwner{};
  archive->Write(CachedCScriptObjectType(), scriptObject, scriptOwner);

  const scfa::RRef sourceCommandRef = MakeCUnitCommandRef(mSourceCommand);
  scfa::WriteRawPointer(archive, sourceCommandRef, scfa::TrackedPointerState::Unowned, scriptOwner);

  scfa::RRef luaOwner{};
  archive->Write(scfa::RTypeOf<LuaPlus::LuaObject>(), &mSourceLuaObj, luaOwner);
}

int CUnitScriptTask::Execute()
{
  const WeakPtr<CScriptObject> weakGuard(this);
  // Added in our engine implementation: a script that ended the order before its error has deleted this task.
  const bool* const destroyed = mDestroyFlag;

  try {
    return CScriptObject::TaskTick();
  } catch (const std::exception& ex) {
    LogScriptWarning(
      weakGuard.GetObjectPtr(), IsTaskDestroyed(destroyed) ? "TaskTick" : mTaskScriptPath.c_str(), ex.what()
    );
  } catch (...) {
    LogScriptWarning(
      weakGuard.GetObjectPtr(), IsTaskDestroyed(destroyed) ? "TaskTick" : mTaskScriptPath.c_str(), "unknown exception"
    );
  }

  return -1;
}

/**
 * Any change to the command sends the task back to its first state and wakes its thread for an immediate tick:
 * `mTaskState` is cleared, then the owner thread's pending frames and staged flag.
 */
void CUnitScriptTask::OnEvent(
  const ECommandEvent
)
{
  mTaskState = TASKSTATE_Preparing;
  if (CTaskThread* const thread = mOwnerThread; thread != nullptr) {
    thread->SetPendingFrames(0);
    if (thread->mStaged) {
      thread->Unstage();
    }
  }
}

namespace scfa
{

} // namespace scfa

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
  struct CUnitScriptTaskLuaFuncDefBootstrap
  {
    CUnitScriptTaskLuaFuncDefBootstrap()
    {
      (void)::moho::func_CUnitScriptTaskGetUnit_LuaFuncDef();
      (void)::moho::func_CUnitScriptTaskSetAIResult_LuaFuncDef();
      (void)::moho::func_LUnitMoveNear_LuaFuncDef();
    }
  };

  const CUnitScriptTaskLuaFuncDefBootstrap gCUnitScriptTaskLuaFuncDefBootstrap{};
} // namespace

namespace moho
{
  struct CUnitScriptTaskSerializer : scfa::SerSaveLoadHelper<CUnitScriptTask>
  {};
} // namespace moho

namespace
{
  moho::CUnitScriptTaskSerializer gCUnitScriptTaskSerializer;
} // namespace

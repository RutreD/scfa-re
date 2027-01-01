// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "ScrDiskWatcherTask.h"

#include <cstdlib>
#include <exception>
#include <string>
#include <stdexcept>
#include <typeinfo>

#include "scfa/core/containers/ArchiveSerialization.h"
#include "scfa/core/utils/Global.h"
#include "scfa/core/utils/Logging.h"
#include "lua/LuaObject.h"
#include "lua/LuaTableIterator.h"
#include "moho/misc/FileWaitHandleSet.h"
#include "moho/misc/StatItem.h"
#include "scfa/core/reflection/StaticInitPhase.h"

using namespace moho;

namespace
{

  /**
   * Packs one `ScrDiskWatcherTask*` into reflection lanes, preserving dynamic
   * owner type when the pointer references a derived runtime type.
   */
  [[nodiscard]] scfa::RRef MakeScrDiskWatcherTaskRefImpl(
    ScrDiskWatcherTask* task
  )
  {
    scfa::RRef out{};
    out.mObj = nullptr;
    out.mType = scfa::RTypeOf<ScrDiskWatcherTask>();
    if (!task) {
      return out;
    }

    scfa::RType* dynamicType = scfa::RTypeOf<ScrDiskWatcherTask>();
    try {
      dynamicType = scfa::LookupRType(typeid(*task));
    } catch (...) {
      dynamicType = scfa::RTypeOf<ScrDiskWatcherTask>();
    }

    std::int32_t baseOffset = 0;
    const bool derived = dynamicType->IsDerivedFrom(scfa::RTypeOf<ScrDiskWatcherTask>(), &baseOffset);
    SCFA_ASSERT(derived);
    if (!derived) {
      out.mObj = task;
      out.mType = dynamicType;
      return out;
    }

    out.mObj = scfa::CompleteObject(task, baseOffset);
    out.mType = dynamicType;
    return out;
  }

  /**
   * Stores one reflected `ScrDiskWatcherTask` reference into caller-provided
   * output storage.
   */
  scfa::RRef* StoreScrDiskWatcherTaskRef(
    ScrDiskWatcherTask* task,
    scfa::RRef* outRef
  )
  {
    if (outRef == nullptr) {
      return nullptr;
    }

    *outRef = MakeScrDiskWatcherTaskRefImpl(task);
    return outRef;
  }

  /**
   * Constructs and pre-registers the `ScrDiskWatcherTask` runtime type
   * descriptor.
   */
  scfa::RType* RegisterScrDiskWatcherTaskTypeInfo()
  {
    static moho::ScrDiskWatcherTaskTypeInfo sInstance;
    scfa::PreRegisterRType(typeid(ScrDiskWatcherTask), &sInstance);
    return &sInstance;
  }

  /**
   * Maps one event's disk path to its mounted path. The source must not be the output's own buffer:
   * `FILE_ToMountedPath` first assigns the source to the output, and that assign frees the buffer it is reading.
   */
  void ResolvePathForLua(
    const SDiskWatchEvent& event,
    fa::string& normalizedPath
  )
  {
    (void)FILE_ToMountedPath(&normalizedPath, event.mPath.c_str());
  }

  /**
   * Calls Lua callback with `(path, actionCode)` and restores stack top.
   */
  void LuaCallStrInt(
    const LuaPlus::LuaObject& callback,
    const fa::string& path,
    const int actionCode
  )
  {
    lua_State* const activeState = callback.GetActiveCState();
    const LuaPlus::LuaStackTopGuard restoreTop(activeState);
    callback.PushStack(activeState);
    lua_pushlstring(activeState, path.c_str(), static_cast<size_t>(path.size()));
    lua_pushnumber(activeState, static_cast<lua_Number>(actionCode));
    lua_call(activeState, 2, 1);
  }

  struct ScrDiskWatcherTaskReflectionBootstrap
  {
    ScrDiskWatcherTaskReflectionBootstrap()
    {
      moho::register_ScrDiskWatcherTaskTypeInfo();
    }
  };

  ScrDiskWatcherTaskReflectionBootstrap gScrDiskWatcherTaskReflectionBootstrap{};

} // namespace

/**
 * Registers `ScrDiskWatcherTask` reflected type descriptor.
 */
void moho::register_ScrDiskWatcherTaskTypeInfo()
{
  (void)RegisterScrDiskWatcherTaskTypeInfo();
}

scfa::RType* ScrDiskWatcherTask::sType = nullptr;

ScrDiskWatcherTask::ScrDiskWatcherTask(
  LuaPlus::LuaState* const luaState
)
  : CTask(nullptr, false)
  , mLuaState(luaState)
  , mListener(nullptr)
{
  DISK_AddWatchListener(&mListener);
}

ScrDiskWatcherTask::~ScrDiskWatcherTask() {}

int ScrDiskWatcherTask::Execute()
{
  if (!mListener.AnyChangesPending()) {
    return 1;
  }

  LuaPlus::LuaObject watchCallbacks = mLuaState->GetGlobal("__diskwatch");
  if (!watchCallbacks) {
    return 1;
  }

  fa::vector<SDiskWatchEvent> pendingEvents;
  mListener.CopyAndClearPendingChanges(pendingEvents);

  for (const SDiskWatchEvent& event : pendingEvents) {
    fa::string normalizedPath;
    ResolvePathForLua(event, normalizedPath);

    LuaPlus::LuaTableIterator iter(&watchCallbacks, 1);
    while (!iter.m_isDone) {
      LuaPlus::LuaObject callback = iter.GetValue();

      try {
        lua_State* const activeState = callback.GetActiveCState();
        if (!activeState) {
          iter.Next();
          continue;
        }

        const int savedTop = lua_gettop(activeState);
        callback.PushStack(activeState);
        const bool isFunction = lua_isfunction(activeState, -1) != 0;
        lua_settop(activeState, savedTop);

        if (!isFunction) {
          throw std::runtime_error("call");
        }

        LuaCallStrInt(callback, normalizedPath, event.mActionCode);
      } catch (const std::exception& ex) {
        scfa::Warnf("Error applying disk changes: %s", ex.what());
      } catch (...) {
        scfa::Warnf("Error applying disk changes: %s", "unknown exception");
      }

      iter.Next();
    }
  }

  return 1;
}

void ScrDiskWatcherTask::MemberSaveConstructArgs(
  scfa::WriteArchive& archive,
  const int,
  const scfa::RRef&,
  scfa::SerSaveConstructArgsResult& result
)
{
  archive.WritePointer(mLuaState, scfa::TrackedPointerState::Unowned, scfa::RRef{});
  result.SetUnowned(1u);
}

void ScrDiskWatcherTask::MemberConstruct(
  scfa::ReadArchive& archive,
  const int,
  const scfa::RRef&,
  scfa::SerConstructResult& result
)
{
  LuaPlus::LuaState* luaState = nullptr;
  const scfa::RRef owner{};
  archive.ReadPointer(&luaState, &owner);

  scfa::RRef taskRef{};
  (void)StoreScrDiskWatcherTaskRef(new ScrDiskWatcherTask(luaState), &taskRef);
  result.SetUnowned(taskRef, 1u);
}

ScrDiskWatcherTaskTypeInfo::~ScrDiskWatcherTaskTypeInfo() = default;

const char* ScrDiskWatcherTaskTypeInfo::GetName() const
{
  return "ScrDiskWatcherTask";
}

void ScrDiskWatcherTaskTypeInfo::AddBase_CTask(
  scfa::RType* const typeInfo
)
{
  scfa::RType* taskType = CTask::sType;
  if (!taskType) {
    taskType = scfa::RTypeOf<CTask>();
    CTask::sType = taskType;
  }

  scfa::AddReflectedBaseType(typeInfo, taskType);
}

void ScrDiskWatcherTaskTypeInfo::Init()
{
  size_ = sizeof(ScrDiskWatcherTask);
  scfa::RType::Init();
  AddBase_CTask(this);
  Finish();
}

/**
 * Phase-1 pre-registration: run these descriptor registrations ahead of
 * every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
 */
SCFA_PREREGISTER_INIT(
  register_ScrDiskWatcherTaskTypeInfo_1d07fe,
  moho::register_ScrDiskWatcherTaskTypeInfo
)

SCFA_PREREGISTER_INIT(
  RegisterScrDiskWatcherTaskTypeInfo_1d07fe,
  RegisterScrDiskWatcherTaskTypeInfo
)

namespace moho
{
  struct ScrDiskWatcherTaskSaveConstruct : scfa::SerSaveConstructHelper<ScrDiskWatcherTask>
  {};

  struct ScrDiskWatcherTaskConstruct : scfa::SerConstructHelper<ScrDiskWatcherTask>
  {};
} // namespace moho

namespace
{
  moho::ScrDiskWatcherTaskSaveConstruct gScrDiskWatcherTaskSaveConstruct;

  moho::ScrDiskWatcherTaskConstruct gScrDiskWatcherTaskConstruct;
} // namespace

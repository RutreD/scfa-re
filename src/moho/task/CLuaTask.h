// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "moho/core/TypePool.h"
#include <cstddef>
#include <cstdint>

#include "CTask.h"
#include "scfa/core/containers/String.h"
#include "scfa/core/reflection/Reflection.h"
#include "lua/LuaObject.h"

namespace scfa
{
  class SerConstructResult;
}

namespace moho
{
  /**
   * Added in our engine implementation, server mode (remote/SyncRouting.h): a Lua thread that belongs
   * to one player runs under that player's focus. Null by default and in lockstep, where nothing
   * changes. Calls come on the sim's thread.
   */
  class ILuaThreadRouting
  {
  public:
    virtual ~ILuaThreadRouting() = default;

    /**
     * `ForkThread`'s arguments are still on `parent`'s stack.
     */
    virtual void OnThreadForked(lua_State* parent, lua_State* thread) = 0;
    /**
     * `thread` is about to run: true if `LeaveThread` must follow.
     */
    virtual bool EnterThread(lua_State* thread) = 0;
    virtual void LeaveThread() = 0;
    virtual void OnThreadEnded(lua_State* thread) = 0;
  };
  void LUA_SetThreadRouting(ILuaThreadRouting* routing) noexcept;

  class CScrLuaInitForm;

  /**
   * Pushes lua traceback text for the provided message and returns it.
   */
  [[nodiscard]]
  fa::string SCR_Traceback(LuaPlus::LuaState* state, scfa::StrArg message);

  class CLuaTask : public CTask, public InstanceCounter<CLuaTask>
  {
  public:
    SCFA_TYPE_POOLED(
      CLuaTask
    ) // Added in our engine implementation (sim_TypePools): its own dense pool

    /**
     * Initializes Lua task ownership on the provided thread stack, adopts one
     * pending `LuaState*` lane from `newState`, and binds back-reference.
     */
    CLuaTask(CTaskThread* thread, LuaPlus::LuaState** newState);

    /**
     * A task on no thread with no Lua state, for an archive load.
     */
    CLuaTask();

    ~CLuaTask() override;

    /**
     * Resumes coroutine state, handles thread-destroy race protection, and
     * returns next wake tick (-1 on completion/error).
     */
    int Execute() override;

    /**
     * Builds a new `CLuaTask` for an archive load and hands it back unowned; its
     * members are loaded over it afterwards.
     */
    static void MemberConstruct(
      scfa::ReadArchive& archive,
      int version,
      const scfa::RRef& ownerRef,
      scfa::SerConstructResult& result
    );

    /**
     * Loads base `CTask` lane, owned `LuaState*`, and resume-argument count.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    /**
     * Saves base `CTask` lane, owned `LuaState*`, and resume-argument count.
     */
    void MemberSerialize(scfa::WriteArchive* archive);

  public:
    LuaPlus::LuaState* mLuaState;
    std::int32_t mResumeArgCount;
    bool* mExecuteDestroyedFlag;
  };

  class CLuaTaskTypeInfo : public scfa::RType
  {
  public:
    ~CLuaTaskTypeInfo() override;

    [[nodiscard]]
    const char* GetName() const override;

    void Init() override;

    /**
     * Registers `CTask` as this type's reflected base at offset 0.
     */
    static void AddBase_CTask(scfa::RType* typeInfo);
  };

  /**
   * Unwraps Lua binding callback context and forwards to `cfunc_WaitForL`.
   */
  int cfunc_WaitFor(lua_State* luaContext);

  /**
   * Validates one event argument, pushes a `CWaitForTask` above the current
   * Lua task on the owner thread stack, then yields for one frame tick lane.
   */
  int cfunc_WaitForL(LuaPlus::LuaState* state);

  /**
   * Publishes the global core-lane Lua binder definition for `WaitFor`.
   */
  CScrLuaInitForm* func_WaitFor_LuaFuncDef();

  /**
   * Startup thunk that forwards registration to `func_WaitFor_LuaFuncDef`.
   */
  CScrLuaInitForm* register_WaitFor_LuaFuncDef();

  /**
   * Unwraps Lua binding callback context and forwards to `cfunc_ForkThreadL`.
   */
  int cfunc_ForkThread(lua_State* luaContext);

  /**
   * Spawns one Lua task thread from function + args and returns the coroutine
   * thread object to the calling state.
   */
  int cfunc_ForkThreadL(LuaPlus::LuaState* state);

  /**
   * Publishes the global core-lane Lua binder definition for `ForkThread`.
   */
  CScrLuaInitForm* func_ForkThread_LuaFuncDef();

  /**
   * Startup thunk that forwards registration to `func_ForkThread_LuaFuncDef`.
   */
  CScrLuaInitForm* register_ForkThread_LuaFuncDef();

  /**
   * Unwraps Lua binding callback context and forwards to `cfunc_KillThreadL`.
   */
  int cfunc_KillThread(lua_State* luaContext);

  /**
   * Validates one thread argument and destroys a ForkThread-created task thread.
   */
  int cfunc_KillThreadL(LuaPlus::LuaState* state);

  /**
   * Publishes the global core-lane Lua binder definition for `KillThread`.
   */
  CScrLuaInitForm* func_KillThread_LuaFuncDef();

  /**
   * Startup thunk that forwards registration to `func_KillThread_LuaFuncDef`.
   */
  CScrLuaInitForm* register_KillThread_LuaFuncDef();

  /**
   * Unwraps binding context and forwards to `cfunc_SuspendCurrentThreadL`.
   */
  int cfunc_SuspendCurrentThread(lua_State* luaContext);

  /**
   * Validates zero args and suspends the current ForkThread-created task.
   */
  int cfunc_SuspendCurrentThreadL(LuaPlus::LuaState* state);

  /**
   * Publishes the global core-lane Lua binder definition for
   * `SuspendCurrentThread`.
   */
  CScrLuaInitForm* func_SuspendCurrentThread_LuaFuncDef();

  /**
   * Startup thunk that forwards registration to
   * `func_SuspendCurrentThread_LuaFuncDef`.
   */
  CScrLuaInitForm* register_SuspendCurrentThread_LuaFuncDef();

  /**
   * Unwraps binding context and forwards to `cfunc_ResumeThreadL`.
   */
  int cfunc_ResumeThread(lua_State* luaContext);

  /**
   * Validates one coroutine-thread argument, clears thread wait staging, and
   * resumes a ForkThread-created task thread on the next scheduler frame.
   */
  int cfunc_ResumeThreadL(LuaPlus::LuaState* state);

  /**
   * Publishes the global core-lane Lua binder definition for `ResumeThread`.
   */
  CScrLuaInitForm* func_ResumeThread_LuaFuncDef();

  /**
   * Startup thunk that forwards registration to `func_ResumeThread_LuaFuncDef`.
   */
  CScrLuaInitForm* register_ResumeThread_LuaFuncDef();

  /**
   * Unwraps binding context and forwards to `cfunc_CurrentThreadL`.
   */
  int cfunc_CurrentThread(lua_State* luaContext);

  /**
   * Pushes a Lua thread-handle object for the currently running task thread.
   */
  int cfunc_CurrentThreadL(LuaPlus::LuaState* state);

  /**
   * Publishes the global core-lane Lua binder definition for `CurrentThread`.
   */
  CScrLuaInitForm* func_CurrentThread_LuaFuncDef();

  /**
   * Startup thunk that forwards registration to `func_CurrentThread_LuaFuncDef`.
   */
  CScrLuaInitForm* register_CurrentThread_LuaFuncDef();

  /**
   * Pre-registers `CLuaTask` reflected type metadata.
   */
  void register_CLuaTaskTypeInfo();
} // namespace moho

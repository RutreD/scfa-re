// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "CLuaTask.h"
#include "moho/lua/CScrLuaInitForm.h"
#include "moho/lua/CScrLuaObjectFactory.h"

#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <typeinfo>

#include "CTaskThread.h"
#include "CWaitForTask.h"
#include "scfa/core/containers/ArchiveSerialization.h"
#include "scfa/core/diagnostics/CrashReport.h"
#include "scfa/core/utils/Global.h"
#include "scfa/core/utils/Logging.h"
#include "scfa/core/profiling/Profiler.h"
#include "lua/LuaObject.h"
#include "moho/lua/CScrLuaBinder.h"
#include "moho/misc/StatItem.h"
#include "moho/script/CScriptEvent.h"
#include "moho/sim/SimThreadRole.h"

#include "scfa/core/reflection/StaticInitPhase.h"
#include "scfa/core/reflection/Reflection.h"

extern "C" {
int lua_traceback(lua_State* L, const char* message, int level);
}

using namespace moho;

namespace
{
  constexpr const char* kWaitForHelpText = "WaitFor(event) -- suspend this thread until the event is set";
  constexpr const char* kWaitForForkOnlyError = "Can't suspend a thread that wasn't spawned with ForkThread.";
  constexpr const char* kForkThreadHelpText =
    "thread = ForkThread(function, ...)\nSpawns a new thread running the given function with the given args.";
  constexpr const char* kKillThreadHelpText = "KillThread(thread) -- destroy a thread started with ForkThread()";
  constexpr const char* kKillThreadForkOnlyError =
    "KillThread: Can't stop a thread that wasn't created with ForkThread.";
  constexpr const char* kSuspendCurrentThreadHelpText =
    "SuspendCurrentThread() -- suspend this thread indefinitely. Some external event must eventually call "
    "ResumeThread() to resume it.";
  constexpr const char* kResumeThreadHelpText =
    "ResumeThread(thread) -- resume a thread that had been suspended with SuspendCurrentThread(). Does nothing if "
    "the thread was never paused.";
  constexpr const char* kCurrentThreadHelpText =
    "thread=CurrentThread() -- get a handle to the running thread for later use with ResumeThread() or KillThread()";
  constexpr const char* kResumeThreadKilledTraceback = "Tried to resume a thread that was already terminated";
  constexpr const char* kResumeThreadTypeError = "thread";
  constexpr const char* kResumeThreadForkOnlyError = "Can't resume a thread that wasn't spawned with ForkThread.";

  [[nodiscard]] LuaPlus::LuaState* ResolveBindingState(
    lua_State* const luaContext
  ) noexcept
  {
    return luaContext ? luaContext->stateUserData : nullptr;
  }

  /**
   * Materializes the startup `CLuaTaskTypeInfo` object and pre-registers the
   * type descriptor for `typeid(CLuaTask)`.
   */
  [[nodiscard]] scfa::RType* PreRegisterCLuaTaskTypeInfo()
  {
    static moho::CLuaTaskTypeInfo sInstance;
    scfa::PreRegisterRType(typeid(CLuaTask), &sInstance);
    return &sInstance;
  }

  // DeserializeCLuaTaskThunk above already covers this address's behavior and
  // is the one genuinely wired into CLuaTaskSerializer::Deserialize.

  /**
   * Saves one owned `LuaState*` tracked-pointer lane.
   */
  scfa::WriteArchive* WriteOwnedLuaStatePointer(
    scfa::WriteArchive* const archive,
    LuaPlus::LuaState* const state,
    const scfa::RRef& ownerRef
  )
  {
    archive->WritePointer<LuaPlus::LuaState>(state, scfa::TrackedPointerState::Owned, ownerRef);
    return archive;
  }

  /**
   * Pushes one Lua argument object onto a spawned thread-state stack and
   * increments the pending resume-argument counter for that task.
   */
  void PushForkThreadArgumentAndIncrementResumeCount(
    CLuaTask* const task,
    const LuaPlus::LuaObject& argumentObject
  )
  {
    argumentObject.PushStack(task->mLuaState->m_state);
    ++task->mResumeArgCount;
  }

#if defined(TRACY_ENABLE)
  /**
   * Added in our engine implementation, profile builds only: "lua thread <source>:<line>" for the outermost Lua
   * function of a suspended thread (the function ForkThread started), or "lua thread (start)" before its first resume.
   */
  void DescribeLuaThreadForProfile(
    lua_State* const thread,
    const int resumeArgCount,
    char* const out,
    const std::size_t size
  )
  {
    lua_Debug outermost{};
    bool found = false;
    for (int level = 0;; ++level) {
      lua_Debug frame{};
      if (lua_getstack(thread, level, &frame) == 0) {
        break;
      }
      outermost = frame;
      found = true;
    }
    if (found && lua_getinfo(thread, "S", &outermost) != 0) {
      std::snprintf(out, size, "lua thread %s:%d", outermost.short_src, outermost.linedefined);
      return;
    }
    // Not started yet: the function sits below its resume arguments. "S" with '>' pops the copy.
    if (lua_gettop(thread) > resumeArgCount && lua_type(thread, -(resumeArgCount + 1)) == LUA_TFUNCTION) {
      lua_pushvalue(thread, -(resumeArgCount + 1));
      if (lua_getinfo(thread, ">S", &outermost) != 0) {
        std::snprintf(out, size, "lua thread %s:%d", outermost.short_src, outermost.linedefined);
        return;
      }
    }
    std::snprintf(out, size, "lua thread (start)");
  }
#endif

} // namespace

/**
 * Pushes lua traceback text for the provided message and returns it as string.
 */
fa::string moho::SCR_Traceback(
  LuaPlus::LuaState* const state,
  const scfa::StrArg message
)
{
  if (!state || !state->m_state) {
    return fa::string(message ? message : "");
  }

  (void)lua_traceback(state->m_state, message, 1);
  const char* const traceback = lua_tostring(state->m_state, -1);
  fa::string out(traceback ? traceback : "<non-string traceback>");
  lua_settop(state->m_state, -2);
  return out;
}

CLuaTask::CLuaTask()
  : CTask(nullptr, false)
  , mLuaState(nullptr)
  , mResumeArgCount(0)
  , mExecuteDestroyedFlag(nullptr)
{}

/**
 * Pushes this task on the provided thread stack, adopts one pending LuaState pointer from `newState`, resets
 * resume-argument state, and binds `state->m_luaTask` back to this task.
 */
CLuaTask::CLuaTask(
  CTaskThread* const thread,
  LuaPlus::LuaState** const newState
)
  : CTask(thread, thread != nullptr)
  , mLuaState(newState ? *newState : nullptr)
  , mResumeArgCount(0)
  , mExecuteDestroyedFlag(nullptr)
{

  if (newState) {
    *newState = nullptr;
  }

  if (mLuaState) {
    mLuaState->m_luaTask = this;
  }
}

/**
 * Handles running-execute guard race, releases owned LuaState when safe, then
 * tears down base task state.
 */
namespace
{
  moho::ILuaThreadRouting* sThreadRouting = nullptr;

  /**
   * Around one resume of a thread that belongs to one player.
   */
  struct SThreadRoutingScope
  {
    moho::ILuaThreadRouting* routing;
    explicit SThreadRoutingScope(
      lua_State* const thread
    )
      : routing(
          sThreadRouting != nullptr && moho::IsSimThread() && sThreadRouting->EnterThread(thread) ? sThreadRouting
                                                                                                  : nullptr
        )
    {}
    ~SThreadRoutingScope()
    {
      if (routing != nullptr) {
        routing->LeaveThread();
      }
    }
  };
} // namespace

void moho::LUA_SetThreadRouting(
  ILuaThreadRouting* const routing
) noexcept
{
  sThreadRouting = routing;
}

CLuaTask::~CLuaTask()
{
  if (sThreadRouting != nullptr && IsSimThread() && mLuaState != nullptr) {
    sThreadRouting->OnThreadEnded(mLuaState->m_state);
  }
  if (mExecuteDestroyedFlag != nullptr) {
    if (mLuaState != nullptr) {
      mLuaState->m_luaTask = nullptr;
    }
    *mExecuteDestroyedFlag = true;
  } else {
    delete mLuaState;
  }
}

/**
 * Resumes the coroutine once and turns what it yielded into a task result: the tick count to sleep, or -1 when the
 * thread finished or failed.
 */
int CLuaTask::Execute()
{
  LuaPlus::LuaState* const state = mLuaState;
  if (!state || !state->m_state) {
    return -1;
  }

  bool destroyedByDtor = false;
  mExecuteDestroyedFlag = &destroyedByDtor;

  int resumeResult = 0;
  try {
#if defined(TRACY_ENABLE)
    // Profile builds: the resume's zone is named after the thread's outermost Lua function.
    char threadZoneName[128];
    DescribeLuaThreadForProfile(state->m_state, mResumeArgCount, threadZoneName, sizeof(threadZoneName));
    SCFA_PROFILE_ZONE_TRANSIENT(threadZoneName);
#endif
    const SThreadRoutingScope routingScope(state->m_state);
    resumeResult = lua_resume(state->m_state, mResumeArgCount);
  } catch (...) {
    if (destroyedByDtor) {
      delete state;
    } else {
      mExecuteDestroyedFlag = nullptr;
    }
    throw;
  }

  if (destroyedByDtor) {
    if (resumeResult != 0) {
      scfa::Warnf("Error running lua script from a stopped thread: %s", LuaPlus::LuaStackObject(state, -1).GetString());
      if (IsSimThread()) {
        scfa::diag::NoteSimLuaError(
          LuaPlus::LuaStackObject(state, -1).GetString()
        ); // Added in our engine implementation (default off)
      }
    }

    delete state;
    return 1;
  }

  mExecuteDestroyedFlag = nullptr;

  if (resumeResult != 0) {
    scfa::Warnf("Fault running lua script: %s", LuaPlus::LuaStackObject(state, -1).GetString());
    if (IsSimThread()) {
      scfa::diag::NoteSimLuaError(
        LuaPlus::LuaStackObject(state, -1).GetString()
      ); // Added in our engine implementation (default off)
    }
    return -1;
  }

  mResumeArgCount = 0;

  if (lua_type(state->m_state, 1) == LUA_TNONE) {
    return -1;
  }

  if (lua_type(state->m_state, 1) == LUA_TNUMBER) {
    const int ticks = LuaPlus::LuaStackObject(state, 1).GetInteger();
    if (ticks >= 0) {
      return ticks;
    }

    const fa::string traceback = SCR_Traceback(state, "Bad args to yield(); the tick count must be >=0");
    scfa::Warnf("%s", traceback.c_str());
    return -1;
  }

  const fa::string traceback = SCR_Traceback(state, "Bad args to yield(); tick count is expected.");
  scfa::Warnf("%s", traceback.c_str());
  return -1;
}

/**
 * Validates one event argument, pushes a wait-task shim above the current
 * Lua task in the owner-thread stack, then yields with one numeric return.
 */
int moho::cfunc_WaitForL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 1, kWaitForHelpText);

  LuaPlus::LuaObject eventObject(LuaPlus::LuaStackObject(state, 1));
  (void)SCR_FromLua_CScriptEvent(eventObject, state);

  if (state->m_rootState == state || state->m_luaTask == nullptr) {
    LuaPlus::LuaState::Error(state, kWaitForForkOnlyError);
  }

  CLuaTask* const luaTask = state->m_luaTask;
  CWaitForTask* const waitTask = new CWaitForTask(eventObject);
  CTaskThread* const taskThread = luaTask->mOwnerThread;
  waitTask->mAutoDelete = true;
  waitTask->mOwnerThread = taskThread;
  waitTask->mSubtask = taskThread->mTaskTop;
  taskThread->mTaskTop = waitTask;

  lua_pushnumber(state->m_state, 0.0);
  (void)lua_gettop(state->m_state);
  return lua_yield(state->m_state, 1);
}

/**
 * Unwraps Lua binding callback context and forwards to `cfunc_WaitForL`.
 */
int moho::cfunc_WaitFor(
  lua_State* const luaContext
)
{
  return cfunc_WaitForL(ResolveBindingState(luaContext));
}

/**
 * Publishes the global core-lane Lua binder definition for `WaitFor`.
 */
moho::CScrLuaInitForm* moho::func_WaitFor_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_CoreLuaInitSet(), "WaitFor", &moho::cfunc_WaitFor, nullptr, "<global>", kWaitForHelpText
  );
  return &binder;
}

/**
 * Startup thunk that forwards registration to `func_WaitFor_LuaFuncDef`.
 */
moho::CScrLuaInitForm* moho::register_WaitFor_LuaFuncDef()
{
  return func_WaitFor_LuaFuncDef();
}

/**
 * Validates a function argument, creates one coroutine LuaState + CLuaTask pair bound to the caller's task stage,
 * copies call arguments onto the new coroutine stack, pushes the new thread object to the caller.
 */
int moho::cfunc_ForkThreadL(
  LuaPlus::LuaState* const curState
)
{
  if (lua_gettop(curState->m_state) == 0) {
    LuaPlus::LuaState::Error(curState, "ForkThread: FUNCTION arg wasn't given");
  }

  const LuaPlus::LuaObject functionObject(LuaPlus::LuaStackObject(curState, 1));
  if (functionObject.Type() != LUA_TFUNCTION) {
    LuaPlus::LuaState::Error(curState, "ForkThread: first argument is not callable.");
  }

  CTaskStage* ownerStage = nullptr;
  LuaPlus::LuaState* const rootState = curState->m_rootState;
  if (rootState == curState) {
    ownerStage = curState->m_taskStage;
  } else {
    CLuaTask* const currentTask = curState->m_luaTask;
    if (currentTask && currentTask->mOwnerThread) {
      ownerStage = currentTask->mOwnerThread->mStage;
    } else {
      ownerStage = rootState ? rootState->m_taskStage : nullptr;
    }
  }

  if (!ownerStage) {
    LuaPlus::LuaState::Error(curState, "ForkThread: Lua state has not been primed for multiple threads");
  }

  LuaPlus::LuaState* const threadState = new LuaPlus::LuaState(curState);
  LuaPlus::LuaState* pendingTransferState = threadState;
  CLuaTask* const task = new CLuaTask(new CTaskThread(ownerStage), &pendingTransferState);

  functionObject.PushStack(threadState->m_state);

  const int argumentCount = lua_gettop(curState->m_state);
  for (int stackIndex = 2; stackIndex <= argumentCount; ++stackIndex) {
    const LuaPlus::LuaObject argumentObject(LuaPlus::LuaStackObject(curState, stackIndex));
    PushForkThreadArgumentAndIncrementResumeCount(task, argumentObject);
  }

  if (sThreadRouting != nullptr && IsSimThread()) {
    sThreadRouting->OnThreadForked(curState->m_state, threadState->m_state);
  }

  const LuaPlus::LuaObject threadObject(threadState->m_threadObj);
  threadObject.PushStack(curState);

  const int hookMask = lua_gethookmask(curState->m_state);
  if (hookMask != 0) {
    lua_Hook hookFunction = lua_gethook(curState->m_state);
    lua_sethook(threadState->m_state, hookFunction, hookMask, 0);
  }

  if (pendingTransferState != nullptr) {
    delete pendingTransferState;
  }

  return 1;
}

/**
 * Unwraps binding context and forwards to `cfunc_ForkThreadL`.
 */
int moho::cfunc_ForkThread(
  lua_State* const luaContext
)
{
  return cfunc_ForkThreadL(luaContext->stateUserData);
}

/**
 * Publishes the global core-lane Lua binder definition for `ForkThread`.
 */
moho::CScrLuaInitForm* moho::func_ForkThread_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_CoreLuaInitSet(), "ForkThread", &moho::cfunc_ForkThread, nullptr, "<global>", kForkThreadHelpText
  );
  return &binder;
}

/**
 * Startup thunk that forwards registration to `func_ForkThread_LuaFuncDef`.
 */
moho::CScrLuaInitForm* moho::register_ForkThread_LuaFuncDef()
{
  return func_ForkThread_LuaFuncDef();
}

/**
 * Validates one thread argument and destroys a ForkThread-created task thread.
 */
int moho::cfunc_KillThreadL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 1, kKillThreadHelpText);

  if (lua_type(state->m_state, 1) != LUA_TNIL) {
    const LuaPlus::LuaStackObject threadArgument(state, 1);
    lua_State* const rawThreadState = lua_tothread(state->m_state, 1);
    if (!rawThreadState) {
      threadArgument.TypeError(kResumeThreadTypeError);
    }

    LuaPlus::LuaState* const threadState = LuaPlus::LuaState::CastState(rawThreadState);
    (void)lua_gethookmask(state->m_state);
    if (threadState) {
      if (threadState->m_rootState == threadState) {
        LuaPlus::LuaState::Error(state, kKillThreadForkOnlyError);
      }

      CLuaTask* const threadTask = threadState->m_luaTask;
      if (threadTask != nullptr) {
        threadTask->mOwnerThread->Destroy();
      }
    }
  }

  return 0;
}

/**
 * Unwraps Lua binding callback context and forwards to `cfunc_KillThreadL`.
 */
int moho::cfunc_KillThread(
  lua_State* const luaContext
)
{
  return cfunc_KillThreadL(luaContext->stateUserData);
}

/**
 * Publishes the global core-lane Lua binder definition for `KillThread`.
 */
moho::CScrLuaInitForm* moho::func_KillThread_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_CoreLuaInitSet(), "KillThread", &moho::cfunc_KillThread, nullptr, "<global>", kKillThreadHelpText
  );
  return &binder;
}

/**
 * Startup thunk that forwards registration to `func_KillThread_LuaFuncDef`.
 */
moho::CScrLuaInitForm* moho::register_KillThread_LuaFuncDef()
{
  return func_KillThread_LuaFuncDef();
}

/**
 * Validates zero args and suspends the current ForkThread-created task.
 */
int moho::cfunc_SuspendCurrentThreadL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 0, kSuspendCurrentThreadHelpText);

  if (state->m_rootState == state || state->m_luaTask == nullptr) {
    LuaPlus::LuaState::Error(state, kWaitForForkOnlyError);
  }

  CTaskThread* const taskThread = state->m_luaTask->mOwnerThread;
  if (!taskThread->mStaged) {
    taskThread->Stage();
  }

  lua_pushnumber(state->m_state, 1.0f);
  (void)lua_gettop(state->m_state);
  return lua_yield(state->m_state, 1);
}

/**
 * Unwraps binding context and forwards to `cfunc_SuspendCurrentThreadL`.
 */
int moho::cfunc_SuspendCurrentThread(
  lua_State* const luaContext
)
{
  return cfunc_SuspendCurrentThreadL(luaContext->stateUserData);
}

/**
 * Publishes the global core-lane Lua binder definition for
 * `SuspendCurrentThread`.
 */
moho::CScrLuaInitForm* moho::func_SuspendCurrentThread_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_CoreLuaInitSet(),
    "SuspendCurrentThread",
    &moho::cfunc_SuspendCurrentThread,
    nullptr,
    "<global>",
    kSuspendCurrentThreadHelpText
  );
  return &binder;
}

/**
 * Startup thunk that forwards registration to
 * `func_SuspendCurrentThread_LuaFuncDef`.
 */
moho::CScrLuaInitForm* moho::register_SuspendCurrentThread_LuaFuncDef()
{
  return func_SuspendCurrentThread_LuaFuncDef();
}

/**
 * Validates one coroutine thread argument, warns on stale-killed thread handles, and resumes a ForkThread-created task
 * thread by clearing pending frames and unstaging the owner thread.
 */
int moho::cfunc_ResumeThreadL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 1, kResumeThreadHelpText);

  const LuaPlus::LuaStackObject threadArgument(state, 1);
  lua_State* const rawThreadState = lua_tothread(state->m_state, 1);
  if (!rawThreadState) {
    threadArgument.TypeError(kResumeThreadTypeError);
  }

  LuaPlus::LuaState* const threadState = rawThreadState ? rawThreadState->stateUserData : nullptr;
  // Only a coroutine's wrapper has an unbound thread object.
  const bool isCoroutine =
    threadState && threadState->m_rootState != threadState && threadState->m_threadObj.m_state == nullptr;
  if (!threadState || isCoroutine) {
    const fa::string traceback = SCR_Traceback(state, kResumeThreadKilledTraceback);
    // Logged as data: a traceback quotes script text, '%' included.
    scfa::Warnf("%s", traceback.c_str());
    return 0;
  }

  CLuaTask* const threadTask = threadState->m_luaTask;
  if (threadState->m_rootState == threadState || !threadTask) {
    LuaPlus::LuaState::Error(state, kResumeThreadForkOnlyError);
  }

  CTaskThread* const taskThread = threadTask->mOwnerThread;
  if (taskThread) {
    taskThread->SetPendingFrames(0);
    if (taskThread->mStaged) {
      taskThread->Unstage();
    }
  }

  return 0;
}

/**
 * Unwraps binding context and forwards to `cfunc_ResumeThreadL`.
 */
int moho::cfunc_ResumeThread(
  lua_State* const luaContext
)
{
  return cfunc_ResumeThreadL(luaContext->stateUserData);
}

/**
 * Publishes the global core-lane Lua binder definition for `ResumeThread`.
 */
moho::CScrLuaInitForm* moho::func_ResumeThread_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_CoreLuaInitSet(), "ResumeThread", &moho::cfunc_ResumeThread, nullptr, "<global>", kResumeThreadHelpText
  );
  return &binder;
}

/**
 * Startup thunk that forwards registration to `func_ResumeThread_LuaFuncDef`.
 */
moho::CScrLuaInitForm* moho::register_ResumeThread_LuaFuncDef()
{
  return func_ResumeThread_LuaFuncDef();
}

/**
 * Pushes a Lua thread-handle object for the currently running task thread.
 */
int moho::cfunc_CurrentThreadL(
  LuaPlus::LuaState* const state
)
{
  LuaPlus::LuaObject threadObject;
  threadObject.AssignThread(state);
  threadObject.PushStack(state);
  return 1;
}

/**
 * Unwraps binding context and forwards to `cfunc_CurrentThreadL`.
 */
int moho::cfunc_CurrentThread(
  lua_State* const luaContext
)
{
  return cfunc_CurrentThreadL(luaContext->stateUserData);
}

/**
 * Publishes the global core-lane Lua binder definition for `CurrentThread`.
 */
moho::CScrLuaInitForm* moho::func_CurrentThread_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_CoreLuaInitSet(), "CurrentThread", &moho::cfunc_CurrentThread, nullptr, "<global>", kCurrentThreadHelpText
  );
  return &binder;
}

/**
 * Startup thunk that forwards registration to `func_CurrentThread_LuaFuncDef`.
 */
moho::CScrLuaInitForm* moho::register_CurrentThread_LuaFuncDef()
{
  return func_CurrentThread_LuaFuncDef();
}

namespace
{
  /**
   * Runs this file's registration thunks at static-init time.
   *
   * They were defined and never called, so the binders never joined their
   * init-form set and these globals did not exist in any Lua state. The
   * damage was not a missing function - FAF's /lua/system/config.lua puts an
   * __index on _G that raises on any nonexistent global, and that handler
   * itself calls repr(), which globalInit only defines a file later. So the
   * first missing global sent __index into unbounded recursion and killed the
   * whole bootstrap with a C stack overflow.
   */
  struct LuaTaskLuaFunctionBootstrap
  {
    LuaTaskLuaFunctionBootstrap()
    {
      (void)moho::register_WaitFor_LuaFuncDef();
      (void)moho::register_ForkThread_LuaFuncDef();
      (void)moho::register_KillThread_LuaFuncDef();
      (void)moho::register_SuspendCurrentThread_LuaFuncDef();
      (void)moho::register_ResumeThread_LuaFuncDef();
      (void)moho::register_CurrentThread_LuaFuncDef();
    }
  };

  const LuaTaskLuaFunctionBootstrap gLuaTaskLuaFunctionBootstrap{};
} // namespace

void CLuaTask::MemberDeserialize(
  scfa::ReadArchive* const archive
)
{
  scfa::RRef ownerRef{};
  moho::ReadCTaskBase(archive, this, ownerRef);
  (void)archive->ReadPointerOwned(&mLuaState, &ownerRef);
  archive->ReadInt(&mResumeArgCount);

  if (mLuaState) {
    mLuaState->m_luaTask = this;
  }
}

void CLuaTask::MemberSerialize(
  scfa::WriteArchive* const archive
)
{
  scfa::RRef ownerRef{};
  moho::WriteCTaskBase(archive, this, ownerRef);
  (void)WriteOwnedLuaStatePointer(archive, mLuaState, ownerRef);
  archive->WriteInt(mResumeArgCount);

  if (mLuaState) {
    mLuaState->m_luaTask = this;
  }
}

/**
 * Pre-registers `CLuaTask` reflected type descriptor.
 */
void moho::register_CLuaTaskTypeInfo()
{
  (void)PreRegisterCLuaTaskTypeInfo();
}

CLuaTaskTypeInfo::~CLuaTaskTypeInfo() = default;

const char* CLuaTaskTypeInfo::GetName() const
{
  return "CLuaTask";
}

/**
 * Registers `CTask` as this type's reflected base at offset 0 - CLuaTask
 * derives from it singly, so the sub-object starts where the object does.
 */
void CLuaTaskTypeInfo::AddBase_CTask(
  scfa::RType* const typeInfo
)
{
  scfa::RType* const taskType = scfa::RTypeOf<CTask>();

  scfa::AddReflectedBaseType(typeInfo, taskType);
}

void CLuaTaskTypeInfo::Init()
{
  size_ = sizeof(CLuaTask);
  scfa::RType::Init();
  AddBase_CTask(this);
  Finish();
}

/**
 * Phase-1 pre-registration: run these descriptor registrations ahead of
 * every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
 */
SCFA_PREREGISTER_INIT(
  register_CLuaTaskTypeInfo_2cbdf6,
  moho::register_CLuaTaskTypeInfo
)

SCFA_PREREGISTER_INIT(
  PreRegisterCLuaTaskTypeInfo_2cbdf6,
  PreRegisterCLuaTaskTypeInfo
)

namespace moho
{
  void CLuaTask::MemberConstruct(
    scfa::ReadArchive&,
    const int,
    const scfa::RRef&,
    scfa::SerConstructResult& result
  )
  {
    result.SetUnowned(scfa::MakeRRef(new CLuaTask()), 0u);
  }

  struct CLuaTaskConstruct : scfa::SerConstructHelper<CLuaTask>
  {};
} // namespace moho

namespace
{
  moho::CLuaTaskConstruct gCLuaTaskConstruct;
} // namespace

namespace moho
{
  struct CLuaTaskSerializer : scfa::SerSaveLoadHelper<CLuaTask>
  {};
} // namespace moho

namespace
{
  moho::CLuaTaskSerializer gCLuaTaskSerializer;
} // namespace

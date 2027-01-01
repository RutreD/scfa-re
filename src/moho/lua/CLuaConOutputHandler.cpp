// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/lua/CScrLuaInitForm.h"
#include "moho/lua/CLuaConOutputHandler.h"

#include <cstdint>
#include <typeinfo>

#include "scfa/core/utils/Global.h"
#include "scfa/core/utils/Logging.h"
#include "moho/lua/CScrLuaBinder.h"
#include "moho/lua/CScrLuaObjectFactory.h"

namespace
{
  constexpr const char* kAddConOutputReceiverHelp = "handler AddConsoleOutputReciever(func(text))";
  constexpr const char* kRemoveConOutputReceiverHelp = "RemoveConsoleOutputReciever(handler)";

  /**
   * Builds `scfa::RRef` for `CLuaConOutputHandler*` userdata payload. A `scfa::RRef` names a value *by address*: `mObj`
   * points at storage holding a `mType`, which here is the reflected type of `CLuaConOutputHandler*`.
   */
  scfa::RRef MakeConOutputHandlerPointerRef(
    moho::CLuaConOutputHandler*& handlerSlot
  )
  {
    scfa::RRef ref{};
    ref.mObj = &handlerSlot;
    ref.mType = moho::CLuaConOutputHandler::GetPointerType();
    return ref;
  }

  /**
   * Recreates LuaPlus userdata extraction shape: - `mObj` is pointer to userdata value slot (pointer-to-pointer
   * payload), - `mType` is reflection type stored next to that slot.
   */
  scfa::RRef ExtractUserDataSlotRef(
    const LuaPlus::LuaObject& userDataObject
  )
  {
    if (!userDataObject.IsUserData()) {
      return scfa::RRef{};
    }

    return userDataObject.GetUserData();
  }

  void ValidateLuaArgCount(
    LuaPlus::LuaState* const state,
    const char* const help,
    const int expectedCount
  )
  {
    const int actualCount = lua_gettop(state->m_state);
    if (actualCount != expectedCount) {
      luaL_error(state->m_state, "%s\n  requires %d args, but got %d", help, expectedCount, actualCount);
    }
  }

  [[nodiscard]]
  bool IsLuaFunctionLike(
    const LuaPlus::LuaState* const state,
    const int stackIndex
  )
  {
    return (lua_type(state->m_state, stackIndex) | 1) == LUA_TFUNCTION;
  }

  /**
   * Calls callback with one string argument and restores prior stack top.
   */
  void LuaCallStr(
    const LuaPlus::LuaObject& callback,
    const char* text
  )
  {
    lua_State* const activeState = callback.GetActiveCState();
    const LuaPlus::LuaStackTopGuard restoreTop(activeState);
    const_cast<LuaPlus::LuaObject&>(callback).PushStack(activeState);
    lua_pushstring(activeState, text ? text : "");
    lua_call(activeState, 1, 1);
  }

  /**
   * Unlinks handler from its current list position and relinks it at the tail
   * of the global console output handler list.
   */
  void RelinkConOutputHandlerTail(
    moho::CLuaConOutputHandler* const handler
  )
  {
    if (handler == nullptr) {
      return;
    }

    handler->ListLinkBefore(&moho::CON_GetOutputHandlers());
  }

  template <typename TObject>
  void MaterializeReflectionSingleton(
    TObject& singleton
  )
  {
    (void)singleton;
  }
} // namespace

namespace moho
{
  scfa::RType* CLuaConOutputHandler::sType = nullptr;
  scfa::RType* CLuaConOutputHandler::sPointerType = nullptr;
  CLuaConOutputHandlerTypeInfo gCLuaConOutputHandlerTypeInfo{};

  scfa::RType* CLuaConOutputHandler::GetPointerType()
  {
    if (!sPointerType) {
      sPointerType = scfa::LookupRType(typeid(CLuaConOutputHandler*));
    }
    return sPointerType;
  }
  CScrLuaMetatableFactory<CLuaConOutputHandler*> CScrLuaMetatableFactory<CLuaConOutputHandler*>::sInstance{};

  /**
   * Reallocates startup metatable-factory index lane for
   * `CScrLuaMetatableFactory<CLuaConOutputHandler*>`.
   */
  void RegisterCLuaConOutputHandlerFactoryIndexBootstrap()
  {
    const std::int32_t index = CScrLuaObjectFactory::AllocateFactoryObjectIndex();
    CScrLuaMetatableFactory<CLuaConOutputHandler*>::Instance().SetFactoryObjectIndexForRecovery(index);
  }

  /**
   * Materializes the global reflection descriptor for CLuaConOutputHandler.
   */
  void RegisterCLuaConOutputHandlerTypeInfoBootstrap()
  {
    MaterializeReflectionSingleton(gCLuaConOutputHandlerTypeInfo);
  }
} // namespace moho

namespace
{
  struct CLuaConOutputHandlerTypeInfoBootstrap
  {
    CLuaConOutputHandlerTypeInfoBootstrap()
    {
      moho::RegisterCLuaConOutputHandlerFactoryIndexBootstrap();
      moho::RegisterCLuaConOutputHandlerTypeInfoBootstrap();
    }
  };

  CLuaConOutputHandlerTypeInfoBootstrap gCLuaConOutputHandlerTypeInfoBootstrap;
} // namespace

moho::CLuaConOutputHandler::CLuaConOutputHandler(
  const LuaPlus::LuaObject& callback
)
  : IConOutputHandler()
  , mCallback(callback)
{}

/**
 * Preregisters the CLuaConOutputHandler RTTI descriptor for global lookup.
 */
moho::CLuaConOutputHandlerTypeInfo::CLuaConOutputHandlerTypeInfo()
  : scfa::RType()
{
  scfa::PreRegisterRType(typeid(moho::CLuaConOutputHandler), this);
}

moho::CLuaConOutputHandler::~CLuaConOutputHandler() = default;

scfa::RType* moho::CLuaConOutputHandler::GetClass() const
{
  return scfa::RTypeOf<moho::CLuaConOutputHandler>();
}

scfa::RRef moho::CLuaConOutputHandler::GetDerivedObjectRef()
{
  scfa::RRef out{};
  out = scfa::MakeRRef<moho::CLuaConOutputHandler>(this);
  return out;
}

void moho::CLuaConOutputHandler::Handle(
  const char* const text
)
{
  LuaCallStr(mCallback, text);
}

moho::CScrLuaMetatableFactory<moho::CLuaConOutputHandler*>::CScrLuaMetatableFactory()
  : CScrLuaObjectFactory(CScrLuaObjectFactory::AllocateFactoryObjectIndex())
{}

moho::CScrLuaMetatableFactory<moho::CLuaConOutputHandler*>&
moho::CScrLuaMetatableFactory<moho::CLuaConOutputHandler*>::Instance()
{
  return sInstance;
}

LuaPlus::LuaObject moho::CScrLuaMetatableFactory<moho::CLuaConOutputHandler*>::Create(
  LuaPlus::LuaState* const state
)
{
  return SCR_CreateSimpleMetatable(state);
}

moho::CLuaConOutputHandlerTypeInfo::~CLuaConOutputHandlerTypeInfo() = default;

const char* moho::CLuaConOutputHandlerTypeInfo::GetName() const
{
  return "CLuaConOutputHandler";
}

void moho::CLuaConOutputHandlerTypeInfo::AddBaseRObject(
  scfa::RType* const typeInfo
)
{
  scfa::RType* const rObjectType = scfa::RTypeOf<scfa::RObject>();
  scfa::AddReflectedBaseType(typeInfo, rObjectType, scfa::BaseSubobjectOffset<CLuaConOutputHandler, scfa::RObject>());
}

void moho::CLuaConOutputHandlerTypeInfo::Init()
{
  size_ = sizeof(CLuaConOutputHandler);
  AddBaseRObject(this);
  scfa::RType::Init();
  Finish();
}

/**
 * Returns the binder definition used to expose AddConsoleOutputReciever to Lua.
 */
moho::CScrLuaInitForm* moho::func_AddConsoleOutputReciever_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "AddConsoleOutputReciever",
    &moho::cfunc_AddConsoleOutputReciever,
    nullptr,
    "<global>",
    kAddConOutputReceiverHelp
  );
  return &binder;
}

/**
 * Returns the binder definition used to expose RemoveConsoleOutputReciever to Lua.
 */
moho::CScrLuaInitForm* moho::func_RemoveConsoleOutputReciever_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "RemoveConsoleOutputReciever",
    &moho::cfunc_RemoveConsoleOutputReciever,
    nullptr,
    "<global>",
    kRemoveConOutputReceiverHelp
  );
  return &binder;
}

moho::CScrLuaInitForm* moho::register_AddConsoleOutputReciever_LuaFuncDef()
{
  return func_AddConsoleOutputReciever_LuaFuncDef();
}

moho::CScrLuaInitForm* moho::register_RemoveConsoleOutputReciever_LuaFuncDef()
{
  return func_RemoveConsoleOutputReciever_LuaFuncDef();
}

LuaPlus::LuaObject moho::SCR_CreateLuaConOutputHandlerObject(
  LuaPlus::LuaState* const state,
  CLuaConOutputHandler* const handler
)
{
  LuaPlus::LuaObject out;
  LuaPlus::LuaObject metatable = CScrLuaMetatableFactory<CLuaConOutputHandler*>::Instance().Get(state);
  // The ref names this local, not the handler: `AssignNewUserData` copies the
  // pointer out of it into the userdata payload, which is where
  // `SCR_GetLuaConOutputHandlerSlot` later reads it from.
  CLuaConOutputHandler* handlerPointer = handler;
  out.AssignNewUserData(state, MakeConOutputHandlerPointerRef(handlerPointer));
  out.SetMetaTable(metatable);
  return out;
}

moho::CLuaConOutputHandler** moho::SCR_GetLuaConOutputHandlerSlot(
  const LuaPlus::LuaObject& object
)
{
  LuaPlus::LuaObject payload(object);
  if (payload.IsTable()) {
    payload = moho::SCR_GetLuaTableField(payload.GetActiveState(), payload, "_c_object");
  }

  if (!payload.IsUserData()) {
    return nullptr;
  }

  const scfa::RRef userDataRef = ExtractUserDataSlotRef(payload);
  const scfa::RRef upcast = scfa::REF_UpcastPtr(userDataRef, moho::CLuaConOutputHandler::GetPointerType());
  return static_cast<CLuaConOutputHandler**>(upcast.mObj);
}

int moho::cfunc_AddConsoleOutputReciever(
  lua_State* const luaContext
)
{
  auto* const state = moho::SCR_ResolveBindingState(luaContext);
  return cfunc_AddConsoleOutputRecieverL(state);
}

int moho::cfunc_AddConsoleOutputRecieverL(
  LuaPlus::LuaState* const state
)
{
  ValidateLuaArgCount(state, kAddConOutputReceiverHelp, 1);
  if (!IsLuaFunctionLike(state, 1)) {
    scfa::Warnf("AddConsoleOutputReciever was handed an object that isn't a function!");
    return 0;
  }

  const LuaPlus::LuaObject callback(LuaPlus::LuaStackObject(state, 1));
  auto* const handler = new CLuaConOutputHandler(callback);
  LuaPlus::LuaObject wrapped = SCR_CreateLuaConOutputHandlerObject(state, handler);

  RelinkConOutputHandlerTail(handler);

  wrapped.PushStack(state);
  return 1;
}

int moho::cfunc_RemoveConsoleOutputReciever(
  lua_State* const luaContext
)
{
  auto* const state = moho::SCR_ResolveBindingState(luaContext);
  return cfunc_RemoveConsoleOutputRecieverL(state);
}

int moho::cfunc_RemoveConsoleOutputRecieverL(
  LuaPlus::LuaState* const state
)
{
  ValidateLuaArgCount(state, kRemoveConOutputReceiverHelp, 1);

  const LuaPlus::LuaObject payload(LuaPlus::LuaStackObject(state, 1));
  CLuaConOutputHandler** const slot = SCR_GetLuaConOutputHandlerSlot(payload);
  SCFA_ASSERT(slot != nullptr);
  if (!slot) {
    return 0;
  }

  CLuaConOutputHandler* const handler = *slot;
  SCFA_ASSERT(handler != nullptr);
  if (!handler) {
    return 0;
  }

  handler->ListUnlink();
  delete handler;
  return 0;
}

namespace
{
  /**
   * Drives this file's Lua binder registrations.
   *
   * Nothing in this tree reproduces that array, so a thunk that no source line
   * names is simply never run - the binder is never constructed, the form never
   * joins its init-form set, and the global it publishes is missing at runtime
   * with no diagnostic beyond FAF's own "access to nonexistent global
   * variable".
   *
   * This object is that call, and it is also the source-level invocation
   * that keeps the thunks out of the linker's dead-strip.
   */
  struct CLuaConOutputHandlerLuaBinderBootstrap
  {
    CLuaConOutputHandlerLuaBinderBootstrap()
    {
      (void)::moho::register_AddConsoleOutputReciever_LuaFuncDef();
      (void)::moho::register_RemoveConsoleOutputReciever_LuaFuncDef();
    }
  };

  const CLuaConOutputHandlerLuaBinderBootstrap gCLuaConOutputHandlerLuaBinderBootstrap{};
} // namespace

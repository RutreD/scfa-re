// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/lua/ScrLuaUserData.h"
#include "moho/serialization/CPrefetchSet.h"
#include "moho/lua/CScrLuaInitForm.h"

#include <new>
#include <string_view>
#include <typeinfo>

#include "scfa/core/reflection/BadRefCast.h"
#include "scfa/core/utils/Global.h"
#include "moho/lua/CScrLuaBinder.h"
#include "moho/lua/CScrLuaClassBinder.h"
#include "moho/lua/CScrLuaObjectFactory.h"
#include "lua/LuaTableIterator.h"

namespace
{
  constexpr const char* kCreatePrefetchSetHelpText = "create an empty prefetch set";
  constexpr const char* kPrefetchSetUpdateHelpText =
    "CPrefetchSet:Update({d3d_textures=..., batch_textures=..., models=..., anims=...})";
  constexpr const char* kPrefetchSetResetHelpText = "CPrefetchSet:Reset()";
  constexpr const char* kExpectedPrefetchSetError = "A game object is required. (Did you use '.' where ':' belongs?)";

  /**
   * The kinds of pictures. Only a program that draws registers them; headless and the game server have nothing to
   * load.
   */
  [[nodiscard]] bool IsPictureKind(
    const char* const prefetchKind
  ) noexcept
  {
    const std::string_view kind(prefetchKind != nullptr ? prefetchKind : "");
    return kind == "d3d_textures" || kind == "batch_textures";
  }

  template <moho::CScrLuaInitForm* (*Target)()>
  [[nodiscard]] moho::CScrLuaInitForm* ForwardPrefetchSetLuaRegistrationThunk() noexcept
  {
    return Target();
  }

  [[nodiscard]] LuaPlus::LuaState* ResolveBindingState(
    lua_State* const luaContext
  ) noexcept
  {
    return luaContext ? luaContext->stateUserData : nullptr;
  }

  /**
   * Upcasts one reflected reference to `CPrefetchSet*` and throws
   * `BadRefCast` on mismatch.
   */
  [[nodiscard]] moho::CPrefetchSet* TryUpcastCPrefetchSetOrThrow(
    const scfa::RRef& source
  )
  {
    const scfa::RRef upcast = scfa::REF_UpcastPtr(source, moho::CPrefetchSet::StaticGetClass());
    auto* const prefetchSet = static_cast<moho::CPrefetchSet*>(upcast.mObj);
    if (!prefetchSet) {
      throw scfa::BadRefCast("wrong type");
    }
    return prefetchSet;
  }

  void ValidateArgCount(
    LuaPlus::LuaState* const state,
    const char* const helpText,
    const int expected
  )
  {
    const int actual = lua_gettop(state->m_state);
    if (actual != expected) {
      LuaPlus::LuaState::Error(state, "%s\n  requires %d args, but got %d", helpText ? helpText : "", expected, actual);
    }
  }
} // namespace

namespace moho
{
  scfa::RType* CPrefetchSet::sType = nullptr;
  CScrLuaMetatableFactory<CPrefetchSet> CScrLuaMetatableFactory<CPrefetchSet>::sInstance{};

  scfa::RType* CPrefetchSet::StaticGetClass()
  {
    EnsurePrefetchSetTypeRegistration();
    if (!sType) {
      sType = scfa::LookupRType(typeid(CPrefetchSet));
    }
    return sType;
  }

  void CPrefetchSet::Update(
    LuaPlus::LuaObject prefetchTable,
    LuaPlus::LuaState* const state
  )
  {
    fa::vector<PrefetchHandleBase> nextHandles{};

    LuaPlus::LuaTableIterator kindIterator(&prefetchTable, 1);
    while (!kindIterator.m_isDone) {
      LuaPlus::LuaObject& kindKeyObject = kindIterator.GetKey();
      const char* const prefetchKind = kindKeyObject.GetString();

      scfa::RType* const prefetchType = RES_FindPrefetchType(prefetchKind);
      if (!prefetchType) {
        if (state && !IsPictureKind(prefetchKind)) {
          LuaPlus::LuaState::Error(
            state, "Unknown type of resource in prefetch set: %s", prefetchKind ? prefetchKind : "<null>"
          );
        }
        kindIterator.Next();
        continue;
      }

      LuaPlus::LuaObject& valuesTable = kindIterator.GetValue();
      LuaPlus::LuaTableIterator valuesIterator(&valuesTable, 1);
      while (!valuesIterator.m_isDone) {
        LuaPlus::LuaObject& valueObject = valuesIterator.GetValue();
        const char* const resourcePath = valueObject.GetString();

        nextHandles.push_back(RES_PrefetchResource(resourcePath, prefetchType));

        valuesIterator.Next();
      }

      kindIterator.Next();
    }

    mHandles = nextHandles;
  }

  void CPrefetchSet::Reset()
  {
    mHandles.clear();
  }

  CScrLuaMetatableFactory<CPrefetchSet>& CScrLuaMetatableFactory<CPrefetchSet>::Instance()
  {
    return sInstance;
  }

  LuaPlus::LuaObject CScrLuaMetatableFactory<CPrefetchSet>::Create(
    LuaPlus::LuaState* const state
  )
  {
    return SCR_CreateSimpleMetatable(state);
  }

  LuaPlus::LuaObject func_CreatePrefetchSet(
    LuaPlus::LuaState* const state
  )
  {
    LuaPlus::LuaObject out;
    if (!state) {
      return out;
    }

    LuaPlus::LuaObject metatable = CScrLuaMetatableFactory<CPrefetchSet>::Instance().Get(state);

    scfa::RType* const type = CPrefetchSet::StaticGetClass();
    if (!type) {
      return out;
    }

    // It allocates the payload inside the userdata and default-constructs it
    // through the type's own ctorRefFunc_.
    //
    // The RRef overload is a different thing: it *copies* an existing object
    // in, so it needs movRefFunc_, and CPrefetchSetTypeInfo::Init never sets
    // that one - it wires only newRefFunc_, ctorRefFunc_, deleteFunc_ and
    // dtrFunc_. Building a ref first and passing it here is what produced "type
    // CPrefetchSet is not copy constructible".
    (void)out.AssignNewUserData(state, type);
    out.SetMetaTable(metatable);
    return out;
  }

  CPrefetchSet* func_GetCObj_CPrefetchSet(
    LuaPlus::LuaObject object
  )
  {
    LuaPlus::LuaObject payload(object);
    if (payload.IsTable()) {
      payload = moho::SCR_GetLuaTableField(payload.GetActiveState(), payload, "_c_object");
    }

    if (!payload.IsUserData()) {
      return nullptr;
    }

    const scfa::RRef userDataRef = moho::SCR_UserDataRef(payload);
    return TryUpcastCPrefetchSetOrThrow(userDataRef);
  }

  int cfunc_CreatePrefetchSet(
    lua_State* const luaContext
  )
  {
    return cfunc_CreatePrefetchSetL(ResolveBindingState(luaContext));
  }

  int cfunc_CreatePrefetchSetL(
    LuaPlus::LuaState* const state
  )
  {
    if (!state || !state->m_state) {
      return 0;
    }

    ValidateArgCount(state, kCreatePrefetchSetHelpText, 0);

    LuaPlus::LuaObject created = func_CreatePrefetchSet(state);
    created.PushStack(state);
    return 1;
  }

  CScrLuaInitForm* func_CreatePrefetchSet_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_CoreLuaInitSet(),
      "CreatePrefetchSet",
      &cfunc_CreatePrefetchSet,
      nullptr,
      "<global>",
      kCreatePrefetchSetHelpText
    );
    return &binder;
  }

  /**
   * Forwards `register_CreatePrefetchSet_LuaFuncDef` to
   * `func_CreatePrefetchSet_LuaFuncDef`.
   */
  CScrLuaInitForm* register_CreatePrefetchSet_LuaFuncDef()
  {
    return ForwardPrefetchSetLuaRegistrationThunk<&func_CreatePrefetchSet_LuaFuncDef>();
  }

  int cfunc_CPrefetchSetUpdate(
    lua_State* const luaContext
  )
  {
    return cfunc_CPrefetchSetUpdateL(ResolveBindingState(luaContext));
  }

  int cfunc_CPrefetchSetUpdateL(
    LuaPlus::LuaState* const state
  )
  {
    if (!state || !state->m_state) {
      return 0;
    }

    ValidateArgCount(state, kPrefetchSetUpdateHelpText, 2);

    LuaPlus::LuaObject tableArg(LuaPlus::LuaStackObject(state, 2));
    LuaPlus::LuaObject selfArg(LuaPlus::LuaStackObject(state, 1));
    CPrefetchSet* const prefetchSet = func_GetCObj_CPrefetchSet(selfArg);
    if (!prefetchSet) {
      LuaPlus::LuaState::Error(state, kExpectedPrefetchSetError);
    }

    prefetchSet->Update(tableArg, state);
    return 0;
  }

  CScrLuaInitForm* func_CPrefetchSetUpdate_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_CoreLuaInitSet(),
      "Update",
      &cfunc_CPrefetchSetUpdate,
      &CScrLuaMetatableFactory<CPrefetchSet>::Instance(),
      "CPrefetchSet",
      kPrefetchSetUpdateHelpText
    );
    return &binder;
  }

  /**
   * Forwards `register_CPrefetchSetUpdate_LuaFuncDef` to
   * `func_CPrefetchSetUpdate_LuaFuncDef`.
   */
  CScrLuaInitForm* register_CPrefetchSetUpdate_LuaFuncDef()
  {
    return ForwardPrefetchSetLuaRegistrationThunk<&func_CPrefetchSetUpdate_LuaFuncDef>();
  }

  int cfunc_CPrefetchSetReset(
    lua_State* const luaContext
  )
  {
    return cfunc_CPrefetchSetResetL(ResolveBindingState(luaContext));
  }

  int cfunc_CPrefetchSetResetL(
    LuaPlus::LuaState* const state
  )
  {
    if (!state || !state->m_state) {
      return 0;
    }

    ValidateArgCount(state, kPrefetchSetResetHelpText, 1);

    LuaPlus::LuaObject selfArg(LuaPlus::LuaStackObject(state, 1));
    CPrefetchSet* const prefetchSet = func_GetCObj_CPrefetchSet(selfArg);
    if (!prefetchSet) {
      LuaPlus::LuaState::Error(state, kExpectedPrefetchSetError);
    }

    prefetchSet->Reset();
    return 0;
  }

  CScrLuaInitForm* func_CPrefetchSetReset_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_CoreLuaInitSet(),
      "Reset",
      &cfunc_CPrefetchSetReset,
      &CScrLuaMetatableFactory<CPrefetchSet>::Instance(),
      "CPrefetchSet",
      kPrefetchSetResetHelpText
    );
    return &binder;
  }

  /**
   * Forwards `register_CPrefetchSetReset_LuaFuncDef` to
   * `func_CPrefetchSetReset_LuaFuncDef`.
   */
  CScrLuaInitForm* register_CPrefetchSetReset_LuaFuncDef()
  {
    return ForwardPrefetchSetLuaRegistrationThunk<&func_CPrefetchSetReset_LuaFuncDef>();
  }

  /**
   * Allocates one Lua metatable-factory index and stores it in
   * `CScrLuaMetatableFactory<CPrefetchSet>::sInstance`.
   */
  int register_CScrLuaMetatableFactory_CPrefetchSet_Index()
  {
    const int index = CScrLuaObjectFactory::AllocateFactoryObjectIndex();
    CScrLuaMetatableFactory<CPrefetchSet>::Instance().SetFactoryObjectIndexForRecovery(index);
    return index;
  }

} // namespace moho

namespace
{
  struct CPrefetchSetLuaStartupBootstrap
  {
    CPrefetchSetLuaStartupBootstrap()
    {
      (void)moho::register_CScrLuaMetatableFactory_CPrefetchSet_Index();
      (void)moho::register_CreatePrefetchSet_LuaFuncDef();
      (void)moho::register_CPrefetchSetUpdate_LuaFuncDef();
      (void)moho::register_CPrefetchSetReset_LuaFuncDef();
    }
  };

  [[maybe_unused]] CPrefetchSetLuaStartupBootstrap gCPrefetchSetLuaStartupBootstrap;
} // namespace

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
  struct CPrefetchSetLuaFuncDefBootstrap
  {
    CPrefetchSetLuaFuncDefBootstrap()
    {
      (void)::moho::func_CreatePrefetchSet_LuaFuncDef();
      (void)::moho::func_CPrefetchSetUpdate_LuaFuncDef();
      (void)::moho::func_CPrefetchSetReset_LuaFuncDef();
    }
  };

  const CPrefetchSetLuaFuncDefBootstrap gCPrefetchSetLuaFuncDefBootstrap{};

  moho::CScrLuaClassBinder gPrefetchSetClassBinder(
    moho::SCR_CoreLuaInitSet(),
    "moho.CPrefetchSet",
    &moho::CScrLuaMetatableFactory<moho::CPrefetchSet>::Instance(),
    "CPrefetchSet",
    ""
  );
} // namespace

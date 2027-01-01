// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/entity/CollisionBeamEntity.h"
#include "legacy/math/X87Math.h"
#include "moho/effects/rendering/IEffect.h"
#include "moho/lua/CScrLuaBinder.h"
#include "moho/lua/CScrLuaClassBinder.h"
#include "moho/lua/CScrLuaInitForm.h"
#include "moho/lua/CScrLuaObjectFactory.h"
#include "moho/script/CScriptEvent.h"
#include "moho/unit/core/Unit.h"
#include "moho/unit/core/UnitWeapon.h"

#include <cstring>

struct lua_State;

namespace moho
{
  int cfunc_CollisionBeamEntity__init(lua_State* luaContext);
  /**
   * Creates one collision-beam entity from Lua args, applies attach/bone setup
   * from the spec table, and returns the created beam Lua object.
   */
  int cfunc_CollisionBeamEntity__initL(LuaPlus::LuaState* state);
  int cfunc_CollisionBeamEntitySetBeamFx(lua_State* luaContext);
  int cfunc_CollisionBeamEntitySetBeamFxL(LuaPlus::LuaState* state);
  int cfunc_CollisionBeamEntityDisable(lua_State* luaContext);
  int cfunc_CollisionBeamEntityDisableL(LuaPlus::LuaState* state);
  int cfunc_CollisionBeamEntityEnable(lua_State* luaContext);
  /**
   * Resolves one beam argument, runs script callback `OnEnable`, and enables
   * collision-check updates.
   */
  int cfunc_CollisionBeamEntityEnableL(LuaPlus::LuaState* state);
  int cfunc_CollisionBeamEntityIsEnabled(lua_State* luaContext);
  int cfunc_CollisionBeamEntityIsEnabledL(LuaPlus::LuaState* state);
  int cfunc_CollisionBeamEntityGetLauncher(lua_State* luaContext);
  int cfunc_CollisionBeamEntityGetLauncherL(LuaPlus::LuaState* state);

  CScrLuaMetatableFactory<CollisionBeamEntity> CScrLuaMetatableFactory<CollisionBeamEntity>::sInstance{};

  CScrLuaMetatableFactory<CollisionBeamEntity>::CScrLuaMetatableFactory()
    : CScrLuaObjectFactory(CScrLuaObjectFactory::AllocateFactoryObjectIndex())
  {}

  CScrLuaMetatableFactory<CollisionBeamEntity>& CScrLuaMetatableFactory<CollisionBeamEntity>::Instance()
  {
    return sInstance;
  }

  LuaPlus::LuaObject CScrLuaMetatableFactory<CollisionBeamEntity>::Create(
    LuaPlus::LuaState* const state
  )
  {
    return SCR_CreateSimpleMetatable(state);
  }
} // namespace moho

namespace
{
  constexpr const char* kCollisionBeamEntityClassName = "CollisionBeamEntity";
  constexpr const char* kCollisionBeamEntityInitName = "__init";
  constexpr const char* kCollisionBeamEntitySetBeamFxName = "SetBeamFx";
  constexpr const char* kCollisionBeamEntityDisableName = "Disable";
  constexpr const char* kCollisionBeamEntityEnableName = "Enable";
  constexpr const char* kCollisionBeamEntityIsEnabledName = "IsEnabled";
  constexpr const char* kCollisionBeamEntityGetLauncherName = "GetLauncher";
  constexpr const char* kCollisionBeamEntityInitHelpText = "beam = CreateCollisionBeam(spec)\n"
                                                           "spec is a table with the following fields defined:\n"
                                                           "    spec.Weapon = <weapon to attach to>\n"
                                                           "    spec.OtherBone = <bone of weapon's unit to attach to>\n"
                                                           "    spec.CollisionCheckInterval = <interval in ticks>\n"
                                                           "    spec.BeamBone = <which end of beam to attach>";
  constexpr const char* kCollisionBeamEntitySetBeamFxHelpText =
    "CollisionBeamEntity:SetBeamFx(beamEmitter, checkCollision) -- set an emitter to be controlled by this beam. "
    "Its length parameter will be set from the beam entity's collision distance.";
  constexpr const char* kCollisionBeamEntityDisableHelpText = "CollisionBeamEntity:Disable()";
  constexpr const char* kCollisionBeamEntityEnableHelpText = "CollisionBeamEntity:Enable()";
  constexpr const char* kCollisionBeamEntityIsEnabledHelpText = "bool = CollisionBeamEntity:IsEnabled()";
  constexpr const char* kCollisionBeamEntityGetLauncherHelpText = "CollisionBeamEntity:GetLauncher()";
  constexpr const char* kLuaExpectedArgsRangeWarning = "%s\n  accepts %d to %d arguments, but received %d";

  template <moho::CScrLuaInitForm* (*Target)()>
  [[nodiscard]] moho::CScrLuaInitForm* ForwardCollisionBeamLuaThunk() noexcept
  {
    return Target();
  }

} // namespace

namespace moho
{
  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CollisionBeamEntity__initL`.
   */
  int cfunc_CollisionBeamEntity__init(
    lua_State* const luaContext
  )
  {
    return cfunc_CollisionBeamEntity__initL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Creates one collision beam from Lua constructor args, applies collision interval and attach-bone setup from the
   * spec table, and pushes the created beam Lua object.
   */
  int cfunc_CollisionBeamEntity__initL(
    LuaPlus::LuaState* const state
  )
  {
    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 2, kCollisionBeamEntityInitHelpText);

    const LuaPlus::LuaStackObject constructorObject(state, 1);

    lua_pushstring(rawState, "Weapon");
    lua_gettable(rawState, 2);
    const LuaPlus::LuaObject weaponObject(LuaPlus::LuaStackObject(state, lua_gettop(rawState)));
    UnitWeapon* const launcherWeapon = SCR_FromLua_UnitWeapon(weaponObject, state);

    const LuaPlus::LuaObject beamLuaObject(constructorObject);
    CollisionBeamEntity* const beamEntity = new CollisionBeamEntity(beamLuaObject, launcherWeapon);

    lua_pushstring(rawState, "CollisionCheckInterval");
    lua_gettable(rawState, 2);
    const LuaPlus::LuaStackObject intervalArg(state, lua_gettop(rawState));
    if (lua_type(rawState, intervalArg.m_stackIndex) != 3) {
      intervalArg.TypeError("integer");
    }
    beamEntity->mCollisionCheckInterval = fa::TruncateToInt(lua_tonumber(rawState, intervalArg.m_stackIndex));

    lua_pushstring(rawState, "BeamBone");
    lua_gettable(rawState, 2);
    LuaPlus::LuaStackObject beamBoneArg(state, lua_gettop(rawState));
    const int beamBoneIndex = ENTSCR_ResolveBoneIndex(beamEntity, beamBoneArg, true);

    Entity* launcherEntity = nullptr;
    if (launcherWeapon != nullptr && launcherWeapon->mUnit != nullptr) {
      launcherEntity = static_cast<Entity*>(launcherWeapon->mUnit);
    }

    lua_pushstring(rawState, "OtherBone");
    lua_gettable(rawState, 2);
    LuaPlus::LuaStackObject otherBoneArg(state, lua_gettop(rawState));
    const int otherBoneIndex = ENTSCR_ResolveBoneIndex(launcherEntity, otherBoneArg, true);

    SEntAttachInfo attachInfo;
    attachInfo.TargetWeakLink().ResetFromObject(launcherEntity);
    attachInfo.mParentBoneIndex = otherBoneIndex;
    attachInfo.mChildBoneIndex = beamBoneIndex;
    (void)beamEntity->AttachTo(attachInfo);

    beamEntity->mLuaObj.PushStack(state);
    attachInfo.TargetWeakLink().UnlinkFromOwnerChain();
    return 1;
  }

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CollisionBeamEntitySetBeamFxL`.
   */
  int cfunc_CollisionBeamEntitySetBeamFx(
    lua_State* const luaContext
  )
  {
    return cfunc_CollisionBeamEntitySetBeamFxL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Resolves `(beam, beamEmitter, [checkCollision])`, updates beam-emitter weak ownership, and optionally runs one
   * collision-check pass when a launcher is present.
   */
  int cfunc_CollisionBeamEntitySetBeamFxL(
    LuaPlus::LuaState* const state
  )
  {
    lua_State* const rawState = state->m_state;
    const int argumentCount = lua_gettop(rawState);
    if (argumentCount < 2 || argumentCount > 3) {
      LuaPlus::LuaState::Error(
        state, kLuaExpectedArgsRangeWarning, kCollisionBeamEntitySetBeamFxHelpText, 2, 3, argumentCount
      );
    }

    const LuaPlus::LuaObject beamObject(LuaPlus::LuaStackObject(state, 1));
    CollisionBeamEntity* const beamEntity = SCR_FromLua_CollisionBeamEntity(beamObject, state);

    const LuaPlus::LuaObject emitterObject(LuaPlus::LuaStackObject(state, 2));
    IEffect* const beamEmitter = SCR_FromLua_IEffect(emitterObject, state);

    const bool checkCollision = (argumentCount >= 3) ? LuaPlus::LuaStackObject(state, 3).GetBoolean() : true;
    beamEntity->mEffect.ResetFromObject(beamEmitter);

    if (checkCollision && beamEntity->mLauncher.GetObjectPtr() != nullptr) {
      beamEntity->CheckCollision();
    }

    return 0;
  }

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CollisionBeamEntityDisableL`.
   */
  int cfunc_CollisionBeamEntityDisable(
    lua_State* const luaContext
  )
  {
    return cfunc_CollisionBeamEntityDisableL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Resolves one beam argument, runs script callback `OnDisable`, and clears
   * the runtime enabled flag.
   */
  int cfunc_CollisionBeamEntityDisableL(
    LuaPlus::LuaState* const state
  )
  {
    moho::SCR_ExpectExactArgs(state, 1, kCollisionBeamEntityDisableHelpText);

    const LuaPlus::LuaObject beamObject(LuaPlus::LuaStackObject(state, 1));
    CollisionBeamEntity* const beamEntity = SCR_FromLua_CollisionBeamEntity(beamObject, state);
    beamEntity->RunScript("OnDisable");
    beamEntity->mEnabled = 0;
    return 0;
  }

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CollisionBeamEntityEnableL`.
   */
  int cfunc_CollisionBeamEntityEnable(
    lua_State* const luaContext
  )
  {
    return cfunc_CollisionBeamEntityEnableL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Resolves one beam argument, runs script callback `OnEnable`, and enables
   * collision-check updates.
   */
  int cfunc_CollisionBeamEntityEnableL(
    LuaPlus::LuaState* const state
  )
  {
    moho::SCR_ExpectExactArgs(state, 1, kCollisionBeamEntityEnableHelpText);

    const LuaPlus::LuaObject beamObject(LuaPlus::LuaStackObject(state, 1));
    CollisionBeamEntity* const beamEntity = SCR_FromLua_CollisionBeamEntity(beamObject, state);
    beamEntity->RunScript("OnEnable");
    beamEntity->EnableCollisionCheck(1);
    return 0;
  }

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CollisionBeamEntityIsEnabledL`.
   */
  int cfunc_CollisionBeamEntityIsEnabled(
    lua_State* const luaContext
  )
  {
    return cfunc_CollisionBeamEntityIsEnabledL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Resolves one beam argument and pushes whether its runtime enabled flag is
   * currently set.
   */
  int cfunc_CollisionBeamEntityIsEnabledL(
    LuaPlus::LuaState* const state
  )
  {
    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 1, kCollisionBeamEntityIsEnabledHelpText);

    const LuaPlus::LuaObject beamObject(LuaPlus::LuaStackObject(state, 1));
    const CollisionBeamEntity* const beamEntity = SCR_FromLua_CollisionBeamEntity(beamObject, state);
    lua_pushboolean(rawState, beamEntity->mEnabled != 0);
    lua_gettop(rawState);
    return 1;
  }

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CollisionBeamEntityGetLauncherL`.
   */
  int cfunc_CollisionBeamEntityGetLauncher(
    lua_State* const luaContext
  )
  {
    return cfunc_CollisionBeamEntityGetLauncherL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Resolves one beam argument and pushes launcher unit Lua object when
   * available; otherwise pushes `nil`.
   */
  int cfunc_CollisionBeamEntityGetLauncherL(
    LuaPlus::LuaState* const state
  )
  {
    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 1, kCollisionBeamEntityGetLauncherHelpText);

    const LuaPlus::LuaObject beamObject(LuaPlus::LuaStackObject(state, 1));
    const CollisionBeamEntity* const beamEntity = SCR_FromLua_CollisionBeamEntity(beamObject, state);

    const UnitWeapon* const launcherWeapon = beamEntity->mLauncher.GetObjectPtr();
    Unit* const launcherUnit = launcherWeapon ? launcherWeapon->mUnit : nullptr;
    if (launcherUnit != nullptr) {
      LuaPlus::LuaObject launcherObject = launcherUnit->GetLuaObject();
      if (launcherObject) {
        launcherObject.PushStack(state);
        return 1;
      }
    }

    lua_pushnil(rawState);
    lua_gettop(rawState);
    return 1;
  }

  /**
   * Publishes the `CollisionBeamEntity:__init(spec)` Lua binder.
   */
  CScrLuaInitForm* func_CollisionBeamEntity__init_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kCollisionBeamEntityInitName,
      &cfunc_CollisionBeamEntity__init,
      &CScrLuaMetatableFactory<CollisionBeamEntity>::Instance(),
      kCollisionBeamEntityClassName,
      kCollisionBeamEntityInitHelpText
    );
    return &binder;
  }

  CScrLuaInitForm* register_moho_CollisionBeamEntity_ClassBinder()
  {
    static CScrLuaClassBinder binder(
      moho::SCR_SimLuaInitSet(),
      "moho.CollisionBeamEntity",
      &CScrLuaMetatableFactory<CollisionBeamEntity>::Instance(),
      kCollisionBeamEntityClassName,
      ""
    );
    return &binder;
  }

  /**
   * Publishes the `CollisionBeamEntity:SetBeamFx(...)` Lua binder.
   */
  CScrLuaInitForm* func_CollisionBeamEntitySetBeamFx_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kCollisionBeamEntitySetBeamFxName,
      &cfunc_CollisionBeamEntitySetBeamFx,
      &CScrLuaMetatableFactory<CollisionBeamEntity>::Instance(),
      kCollisionBeamEntityClassName,
      kCollisionBeamEntitySetBeamFxHelpText
    );
    return &binder;
  }

  /**
   * Publishes the `CollisionBeamEntity:Disable()` Lua binder.
   */
  CScrLuaInitForm* func_CollisionBeamEntityDisable_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kCollisionBeamEntityDisableName,
      &cfunc_CollisionBeamEntityDisable,
      &CScrLuaMetatableFactory<CollisionBeamEntity>::Instance(),
      kCollisionBeamEntityClassName,
      kCollisionBeamEntityDisableHelpText
    );
    return &binder;
  }

  /**
   * Publishes the `CollisionBeamEntity:Enable()` Lua binder.
   */
  CScrLuaInitForm* func_CollisionBeamEntityEnable_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kCollisionBeamEntityEnableName,
      &cfunc_CollisionBeamEntityEnable,
      &CScrLuaMetatableFactory<CollisionBeamEntity>::Instance(),
      kCollisionBeamEntityClassName,
      kCollisionBeamEntityEnableHelpText
    );
    return &binder;
  }

  /**
   * Publishes the `CollisionBeamEntity:IsEnabled()` Lua binder.
   */
  CScrLuaInitForm* func_CollisionBeamEntityIsEnabled_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kCollisionBeamEntityIsEnabledName,
      &cfunc_CollisionBeamEntityIsEnabled,
      &CScrLuaMetatableFactory<CollisionBeamEntity>::Instance(),
      kCollisionBeamEntityClassName,
      kCollisionBeamEntityIsEnabledHelpText
    );
    return &binder;
  }

  /**
   * Publishes the `CollisionBeamEntity:GetLauncher()` Lua binder.
   */
  CScrLuaInitForm* func_CollisionBeamEntityGetLauncher_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kCollisionBeamEntityGetLauncherName,
      &cfunc_CollisionBeamEntityGetLauncher,
      &CScrLuaMetatableFactory<CollisionBeamEntity>::Instance(),
      kCollisionBeamEntityClassName,
      kCollisionBeamEntityGetLauncherHelpText
    );
    return &binder;
  }

  CScrLuaInitForm* register_CollisionBeamEntity__init_LuaFuncDef()
  {
    return ForwardCollisionBeamLuaThunk<&func_CollisionBeamEntity__init_LuaFuncDef>();
  }

  CScrLuaInitForm* j_func_CollisionBeamEntitySetBeamFx_LuaFuncDef()
  {
    return ForwardCollisionBeamLuaThunk<&func_CollisionBeamEntitySetBeamFx_LuaFuncDef>();
  }

  CScrLuaInitForm* j_func_CollisionBeamEntityDisable_LuaFuncDef()
  {
    return ForwardCollisionBeamLuaThunk<&func_CollisionBeamEntityDisable_LuaFuncDef>();
  }

  CScrLuaInitForm* register_CollisionBeamEntityEnable_LuaFuncDef()
  {
    return ForwardCollisionBeamLuaThunk<&func_CollisionBeamEntityEnable_LuaFuncDef>();
  }

  CScrLuaInitForm* register_CollisionBeamEntityIsEnabled_LuaFuncDef()
  {
    return ForwardCollisionBeamLuaThunk<&func_CollisionBeamEntityIsEnabled_LuaFuncDef>();
  }

  CScrLuaInitForm* register_CollisionBeamEntityGetLauncher_LuaFuncDef()
  {
    return ForwardCollisionBeamLuaThunk<&func_CollisionBeamEntityGetLauncher_LuaFuncDef>();
  }

  /**
   * Allocates the next Lua metatable-factory object index and stores it in the
   * collision-beam metatable-factory startup index lane.
   */
  int register_CScrLuaMetatableFactory_CollisionBeamEntity_Index()
  {
    const int index = CScrLuaObjectFactory::AllocateFactoryObjectIndex();
    CScrLuaMetatableFactory<CollisionBeamEntity>::Instance().SetFactoryObjectIndexForRecovery(index);
    return index;
  }
} // namespace moho

namespace
{
  struct CollisionBeamEntityLuaFunctionThunksBootstrap
  {
    CollisionBeamEntityLuaFunctionThunksBootstrap()
    {
      (void)moho::register_CollisionBeamEntity__init_LuaFuncDef();
      (void)moho::j_func_CollisionBeamEntitySetBeamFx_LuaFuncDef();
      (void)moho::j_func_CollisionBeamEntityDisable_LuaFuncDef();
      (void)moho::register_CollisionBeamEntityEnable_LuaFuncDef();
      (void)moho::register_CollisionBeamEntityIsEnabled_LuaFuncDef();
      (void)moho::register_CollisionBeamEntityGetLauncher_LuaFuncDef();
      (void)moho::register_CScrLuaMetatableFactory_CollisionBeamEntity_Index();
    }
  };

  [[maybe_unused]] CollisionBeamEntityLuaFunctionThunksBootstrap gCollisionBeamEntityLuaFunctionThunksBootstrap;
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
  struct CollisionBeamEntityLuaFunctionThunksLuaFuncDefBootstrap
  {
    CollisionBeamEntityLuaFunctionThunksLuaFuncDefBootstrap()
    {
      (void)::moho::func_CollisionBeamEntity__init_LuaFuncDef();
      (void)::moho::register_moho_CollisionBeamEntity_ClassBinder();
      (void)::moho::func_CollisionBeamEntitySetBeamFx_LuaFuncDef();
      (void)::moho::func_CollisionBeamEntityDisable_LuaFuncDef();
      (void)::moho::func_CollisionBeamEntityEnable_LuaFuncDef();
      (void)::moho::func_CollisionBeamEntityIsEnabled_LuaFuncDef();
      (void)::moho::func_CollisionBeamEntityGetLauncher_LuaFuncDef();
    }
  };

  const CollisionBeamEntityLuaFunctionThunksLuaFuncDefBootstrap
    gCollisionBeamEntityLuaFunctionThunksLuaFuncDefBootstrap{};
} // namespace

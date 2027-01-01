// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "Shield.h"
#include "moho/lua/CScrLuaInitForm.h"
#include "moho/lua/CScrLuaObjectFactory.h"

#include <Windows.h>

#include <cstring>
#include <new>
#include <string>
#include <typeinfo>

#include "scfa/core/containers/ArchiveSerialization.h"
#include "scfa/core/containers/ReadArchive.h"
#include "scfa/core/containers/WriteArchive.h"
#include "scfa/core/reflection/Reflection.h"
#include "scfa/core/utils/Global.h"
#include "moho/entity/EntityDb.h"
#include "moho/lua/CScrLuaBaseClassSpec.h"
#include "moho/lua/CScrLuaClassBinder.h"
#include "moho/lua/CScrLuaBinder.h"
#include "moho/misc/InstanceCounter.h"
#include "moho/misc/StatItem.h"
#include "moho/misc/Stats.h"
#include "moho/script/CScriptEvent.h"
#include "moho/sim/CArmyImpl.h"
#include "moho/sim/Sim.h"

#include "scfa/core/reflection/StaticInitPhase.h"

namespace scfa
{

  // Declared locally: scfa::RRef_Sim has external linkage but is not yet exposed
  // from a shared header.
} // namespace scfa

namespace
{
  constexpr const char* kCreateShieldName = "_c_CreateShield";
  constexpr const char* kCreateShieldHelpText = "_c_CreateShield(spec)";
  constexpr const char* kOwnerFieldName = "Owner";
  constexpr std::uint32_t kShieldCollisionBucketFlags = 0x800u;
  constexpr std::uint32_t kShieldFamilyMaskSourceBits = 0x400u;
  constexpr std::uint32_t kInvalidArmySourceIndex = 0xFFu;

  [[nodiscard]] std::uint32_t BuildShieldFamilySourceBits(
    const std::uint32_t armySourceIndex
  ) noexcept
  {
    // `(index | 0x400) << 20`, no masking.
    return (armySourceIndex | kShieldFamilyMaskSourceBits) << moho::kEntityIdSourceShift;
  }

  /**
   * Adds `Entity` as a reflected base of `Shield`.
   */
  void AddEntityBaseToShieldTypeInfo(
    scfa::RType* const typeInfo
  )
  {
    scfa::AddReflectedBase<moho::Entity>(typeInfo);
  }

  void UnlinkShieldFromSimList(
    moho::Shield* const shield
  )
  {
    if (!shield || !shield->SimulationRef) {
      return;
    }

    fa::list<moho::Shield*>& shieldList = shield->SimulationRef->mShields;
    for (fa::list<moho::Shield*>::iterator it = shieldList.begin(); it != shieldList.end();) {
      it = (*it == shield) ? shieldList.erase(it) : std::next(it);
    }
  }

} // namespace

namespace moho
{
  scfa::RType* Shield::sPointerType = nullptr;

  /**
   * Constructs/preregisters RTTI metadata for `moho::Shield`.
   */
  [[nodiscard]] scfa::RType* preregister_ShieldTypeInfo()
  {
    static ShieldTypeInfo typeInfo;
    scfa::PreRegisterRType(typeid(Shield), &typeInfo);
    return &typeInfo;
  }

  /**
   * Serializer construction lane: initializes Shield with default collision
   * bucket flags under one simulation owner.
   */
  Shield::Shield(
    Sim* const sim
  )
    : Entity(sim, kShieldCollisionBucketFlags)
  {}

  /**
   * Lua construction lane: reserves one Shield-family entity id using the provided source index, binds Lua object
   * state, and links into `Sim::mShields`.
   */
  Shield::Shield(
    Sim* const sim,
    const LuaPlus::LuaObject& luaObject,
    const std::uint32_t armySourceIndex
  )
    : Entity(
        luaObject,
        sim,
        static_cast<EntId>(sim->mEntityDB->DoReserveId(BuildShieldFamilySourceBits(armySourceIndex)))
      )
  {
    SimulationRef->mShields.push_back(this);
  }

  void Shield::MemberConstruct(
    scfa::ReadArchive& archive,
    const int,
    const scfa::RRef&,
    scfa::SerConstructResult& result
  )
  {
    Sim* sim = nullptr;
    const scfa::RRef owner{};
    archive.ReadPointer(&sim, &owner);
    result.SetUnowned(scfa::MakeRRef(new Shield(sim)), 0u);
  }

  void Shield::MemberDeserialize(
    scfa::ReadArchive* const archive
  )
  {
    archive->Read(scfa::RTypeOf<moho::Entity>(), static_cast<Entity*>(this), scfa::RRef{});
  }

  void Shield::MemberSerialize(
    scfa::WriteArchive* const archive
  ) const
  {
    archive->Write(scfa::RTypeOf<moho::Entity>(), static_cast<const Entity*>(this), scfa::RRef{});
  }

  /**
   * Returns cached reflection descriptor for Shield.
   */
  scfa::RType* Shield::GetClass() const
  {
    return scfa::RTypeOf<moho::Shield>();
  }

  /**
   * Lazily resolves and caches the reflected pointer type for `Shield*` by driving the startup registrar
   * `preregister_ShieldPointerTypeStartup`.
   */
  scfa::RType* Shield::GetPointerType()
  {
    (void)scfa::RTypeOf<moho::Shield>();

    scfa::RType* cached = sPointerType;
    if (!cached) {
      cached = scfa::preregister_ShieldPointerTypeStartup();
      if (!cached) {
        cached = scfa::LookupRType(typeid(Shield*));
      }
      sPointerType = cached;
    }

    return cached;
  }

  /**
   * Packs {this, GetClass()} as a reflection reference handle.
   */
  scfa::RRef Shield::GetDerivedObjectRef()
  {
    return scfa::MakeSelfRef(this);
  }

  /**
   * Unlinks this shield from Sim shield-list; the `InstanceCounter<Shield>`
   * and `Entity` bases' teardown follows.
   */
  Shield::~Shield()
  {
    UnlinkShieldFromSimList(this);
  }

  /**
   * Runtime type probe override for shield entities.
   */
  Shield* Shield::IsShield()
  {
    return this;
  }

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc__c_CreateShieldL`.
   */
  int cfunc__c_CreateShield(
    lua_State* const luaContext
  )
  {
    return cfunc__c_CreateShieldL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Publishes global Lua binder metadata for `_c_CreateShield`.
   */
  CScrLuaInitForm* func__c_CreateShield_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(), kCreateShieldName, &cfunc__c_CreateShield, nullptr, "<global>", kCreateShieldHelpText
    );
    return &binder;
  }

  /**
   * Validates `(luaobj, spec)`, derives shield source index from optional
   * `spec.Owner`, creates one `Shield`, and pushes its Lua object.
   */
  int cfunc__c_CreateShieldL(
    LuaPlus::LuaState* const state
  )
  {
    if (state == nullptr || state->m_state == nullptr) {
      return 0;
    }

    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 2, kCreateShieldHelpText);

    Sim* const sim = lua_getglobaluserdata(rawState);
    std::uint32_t armySourceIndex = kInvalidArmySourceIndex;
    if (lua_type(rawState, 2) == LUA_TTABLE) {
      lua_pushstring(rawState, kOwnerFieldName);
      lua_gettable(rawState, 2);

      const int ownerStackIndex = lua_gettop(rawState);
      if (lua_type(rawState, ownerStackIndex) != LUA_TNIL) {
        const LuaPlus::LuaObject ownerObject(LuaPlus::LuaStackObject(state, ownerStackIndex));
        Entity* const ownerEntity = SCR_FromLua_EntityOpt(ownerObject);
        // The owner's army index, without masking. An owner that belongs to no army counts as no owner.
        if (ownerEntity != nullptr && ownerEntity->ArmyRef != nullptr) {
          armySourceIndex = static_cast<std::uint32_t>(ownerEntity->ArmyRef->mConstDat.mArmyIndex);
        }
      }
    }

    const LuaPlus::LuaObject luaObjectArg(LuaPlus::LuaStackObject(state, 1));
    Shield* const shield = new Shield(sim, luaObjectArg, armySourceIndex);
    shield->mLuaObj.PushStack(state);
    return 1;
  }

  struct ShieldSaveConstruct : scfa::SerSaveConstructHelper<Shield>
  {};

  struct ShieldConstruct : scfa::SerConstructHelper<Shield>
  {};

  struct ShieldSerializer : scfa::SerSaveLoadHelper<Shield>
  {};

  ShieldTypeInfo::~ShieldTypeInfo() = default;

  const char* ShieldTypeInfo::GetName() const
  {
    return "Shield";
  }

  /**
   * Sets Shield size and registers Entity base-field metadata.
   */
  void ShieldTypeInfo::Init()
  {
    size_ = sizeof(Shield);
    AddEntityBaseToShieldTypeInfo(this);
    scfa::RType::Init();
    Finish();
  }
} // namespace moho

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  preregister_ShieldTypeInfo_0bcbf6,
  moho::preregister_ShieldTypeInfo
)

namespace
{
  moho::ShieldSaveConstruct gShieldSaveConstruct;

  moho::ShieldConstruct gShieldConstruct;

  moho::ShieldSerializer gShieldSerializer;
} // namespace

namespace
{
  /**
   * Publishes Shield's method table as `moho.shield_methods`;
   * /lua/shield.lua builds its class from this table.
   */
  moho::CScrLuaInitForm* register_moho_shield_methods()
  {
    static moho::CScrLuaClassBinder binder(
      moho::SCR_SimLuaInitSet(),
      "moho.shield_methods",
      &moho::CScrLuaMetatableFactory<moho::Shield>::Instance(),
      "Shield",
      ""
    );
    return &binder;
  }

  /**
   * Declares `Shield` as deriving from `Entity` for the Lua class system, so `moho.shield_methods` carries
   * `moho.entity_methods` in its array part and /lua/shield.lua's class picks up the inherited entity methods.
   */
  moho::CScrLuaInitForm* register_ShieldLuaBaseClass()
  {
    static moho::CScrLuaBaseClassSpec spec(
      moho::SCR_SimLuaInitSet(),
      &moho::CScrLuaMetatableFactory<moho::Shield>::Instance(),
      &moho::CScrLuaMetatableFactory<moho::Entity>::Instance(),
      "Shield",
      "derived from Entity"
    );
    return &spec;
  }

  /**
   * Drives this file's Lua binder definitions.
   *
   * Each `func_*_LuaFuncDef` builds a function-local `CScrLuaBinder` and links
   * it into its init-form set.
   *
   * This object is that call, and the source-level invocation that keeps these
   * definitions off the linker's dead-strip list.
   */
  struct ShieldLuaFuncDefBootstrap
  {
    ShieldLuaFuncDefBootstrap()
    {
      (void)::moho::func__c_CreateShield_LuaFuncDef();
      (void)register_moho_shield_methods();
      (void)register_ShieldLuaBaseClass();
    }
  };

  const ShieldLuaFuncDefBootstrap gShieldLuaFuncDefBootstrap{};
} // namespace

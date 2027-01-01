// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/projectile/ProjectileStartupRegistrations.h"
#include "moho/lua/CScrLuaInitForm.h"
#include "moho/lua/CScrLuaObjectFactory.h"
#include "legacy/math/X87Math.h"

#include <cmath>
#include <cstdlib>
#include <cstdint>
#include <new>
#include <typeinfo>

#include "scfa/core/containers/ArchiveSerialization.h"
#include "scfa/core/containers/ReadArchive.h"
#include "scfa/core/containers/String.h"
#include "scfa/core/containers/WriteArchive.h"
#include "scfa/core/utils/Global.h"
#include "moho/console/CConCommand.h"
#include "moho/sim/FafGameVersion.h"
#include "moho/unit/tasks/CAcquireTargetTask.h"
#include "moho/lua/CScrLuaBinder.h"
#include "moho/lua/SCR_FromLua.h"
#include "moho/lua/SCR_ToLua.h"
#include "moho/math/Vector3f.h"
#include "moho/projectile/Projectile.h"
#include "moho/resource/RResId.h"
#include "moho/resource/blueprints/RProjectileBlueprint.h"
#include "moho/script/CScriptEvent.h"
#include "moho/sim/RRuleGameRules.h"
#include "moho/sim/SPhysConstants.h"
#include "moho/sim/Sim.h"

#include "scfa/core/reflection/StaticInitPhase.h"
#include "scfa/core/reflection/Reflection.h"

namespace scfa
{
  void LoadAndBroadcastManyToOneListenerEProjectileImpactEvent(
    scfa::ReadArchive* archive,
    void* objectPtr,
    int version,
    scfa::RRef* ownerRef
  );

  void SaveUnownedRawPointerFromManyToOneListener_EProjectileImpactEventIntrusiveHeadLane1(
    scfa::WriteArchive* archive,
    void* objectPtr,
    int version,
    scfa::RRef* ownerRef
  );
} // namespace scfa

namespace moho
{
  bool dbg_Projectile = false;
  scfa::RType* CProjectileAttributes::sType = nullptr;
  /**
   * Both halves' `sType` storage is `inline static` on the templates in
   * moho/misc/ManyToOneBroadcaster.h now; this file only registers them
   * (register_ManyToOne{Broadcaster,Listener}_EProjectileImpactEvent_TypeInfo).
   */
  CScrLuaMetatableFactory<Projectile> CScrLuaMetatableFactory<Projectile>::sInstance{};
} // namespace moho

namespace
{
  moho::TConVar<bool> gTConVar_dbg_Projectile("dbg_Projectile", "Draw projectile debug stuff.", &moho::dbg_Projectile);

  constexpr const char* kLuaExpectedArgsWarning = "%s\n  requires %d args, but got %d";
  constexpr const char* kLuaExpectedBetweenArgsWarning = "%s\n  accepts %d to %d arguments, but received %d";
  constexpr const char* kSetDamageHelpText =
    "Projectile:SetDamage(amount, radius) -- change how much damage this projectile will"
    " do. Either amount or radius can be nil to leave unchanged.";
  constexpr const char* kGetLauncherHelpText = "Get who launched this projectile";
  constexpr const char* kGetTrackingTargetHelpText = "Projectile:GetTrackingTarget()";
  constexpr const char* kGetCurrentTargetPositionHelpText = "Projectile:GetCurrentTargetPosition()";
  constexpr const char* kSetNewTargetHelpText = "Projectile:SetNewTarget( entity )";
  constexpr const char* kSetNewTargetGroundHelpText = "Projectile:SetNewTargetGround( location )";
  constexpr const char* kProjectileLuaClassName = "Projectile";
  constexpr const char* kGetMaxZigZagName = "GetMaxZigZag";
  constexpr const char* kGetMaxZigZagHelpText = "zigzag = Projectile:GetMaxZigZag()";
  constexpr const char* kGetZigZagFrequencyName = "GetZigZagFrequency";
  constexpr const char* kGetZigZagFrequencyHelpText = "frequency = Projectile:GetZigZagFrequency()";
  constexpr const char* kGetCurrentTargetPositionXYZName = "GetCurrentTargetPositionXYZ";
  constexpr const char* kGetCurrentTargetPositionXYZHelpText = "x, y, z = Projectile:GetCurrentTargetPositionXYZ";
  constexpr const char* kSetNewTargetGroundXYZName = "SetNewTargetGroundXYZ";
  constexpr const char* kSetNewTargetGroundXYZHelpText = "Projectile:SetNewTargetGroundXYZ(x, y, z)";
  constexpr const char* kSetLifetimeHelpText = "Projectile:SetLifetime(seconds)";
  constexpr const char* kSetMaxSpeedHelpText = "Projectile:SetMaxSpeed(speed)";
  constexpr const char* kSetAccelerationHelpText = "Projectile:SetAcceleration(accel)";
  constexpr const char* kSetBallisticAccelerationArgCountError =
    "Invalid number of arguments to Projectile:SetAccelerationVector(), wanted 1, 2, or 4 but got %d";
  constexpr const char* kSetDestroyOnWaterHelpText = "Projectile:SetDestroyOnWater(flag)";
  constexpr const char* kSetTurnRateHelpText = "Projectile:SetTurnRate(radians_per_second)";
  constexpr const char* kGetCurrentSpeedHelpText = "Projectile:GetCurrentSpeed() -> val";
  constexpr const char* kGetVelocityHelpText = "Projectile:GetVelocity() -> x,y,z";
  constexpr const char* kSetVelocityHelpText = "Projectile:SetVelocity(speed) or Projectile:SetVelocity(vx,vy,vz)";
  constexpr const char* kSetVelocityArgCountError =
    "Invalid number of arguments to Projectile:SetVelocity(x,y,z), wanted 2 or 4 but got %d";
  constexpr const char* kSetScaleVelocityHelpText =
    "Projectile:SetScaleVelocity(vs) or Projectile:SetScaleVelocity(vsx, vsy, vsz)";
  constexpr const char* kSetScaleVelocityArgCountError =
    "Invalid number of arguments to Projectile:SetScaleVelocity, wanted 2 or 4 but got %d";
  constexpr const char* kSetLocalAngularVelocityHelpText = "Projectile:SetLocalAngularVelocity(x,y,z)";
  constexpr const char* kSetCollisionHelpText = "Projectile:SetCollision(onoff)";
  constexpr const char* kSetCollideSurfaceHelpText = "Projectile:SetCollideSurface(onoff)";
  constexpr const char* kSetCollideEntityHelpText = "Projectile:SetCollideEntity(onoff)";
  constexpr const char* kStayUnderwaterHelpText = "Projectile:StayUnderwater(onoff)";
  constexpr const char* kTrackTargetHelpText = "Projectile:TrackTarget(onoff)";
  constexpr const char* kSetStayUprightHelpText = "Projectile:SetStayUpright(truefalse)";
  constexpr const char* kSetVelocityAlignHelpText = "Projectile:SetVelocityAlign(truefalse)";
  constexpr const char* kCreateChildProjectileHelpText = "Projectile:CreateChildProjectile(blueprint)";
  constexpr const char* kSetVelocityRandomUpVectorHelpText = "SetVelocityRandomUpVector(self)";
  constexpr const char* kChangeMaxZigZagHelpText = "Change the amount of zig zag";
  constexpr const char* kChangeZigZagFrequencyHelpText = "Change the frequency of the zig zag";
  constexpr const char* kChangeDetonateAboveHeightHelpText = "Change the detonate above height for the projectile";
  constexpr const char* kChangeDetonateBelowHeightHelpText = "Change the detonate below height for the projectile";
  constexpr const char* kMissingProjectileBlueprintError =
    "Blueprint for projectile %s not found!, will return nil object instead";

  /**
   * Clears and reassigns one destination string from projectile
   * `mDamageTypeName`.
   */
  fa::string* CopyProjectileDamageTypeName(
    const moho::Projectile* const projectile,
    fa::string* const outName
  )
  {
    if (outName == nullptr) {
      return nullptr;
    }

    outName->clear();
    if (projectile != nullptr) {
      *outName = projectile->mDamageTypeName;
    }
    return outName;
  }

  [[nodiscard]] LuaPlus::LuaState* ResolveBindingState(
    lua_State* const luaContext
  ) noexcept
  {
    return luaContext ? luaContext->stateUserData : nullptr;
  }

  /**
   * Writes projectile collide-entity enable lane.
   */
  moho::Projectile* SetProjectileCollideEntity(
    moho::Projectile* const projectile,
    const bool enabled
  ) noexcept
  {
    projectile->mDoCollision = enabled;
    return projectile;
  }

  /**
   * Writes projectile collide-surface enable lane.
   */
  moho::Projectile* SetProjectileCollideSurface(
    moho::Projectile* const projectile,
    const bool enabled
  ) noexcept
  {
    projectile->mCollideSurface = enabled;
    return projectile;
  }

  /**
   * Writes projectile target-tracking enable lane.
   */
  moho::Projectile* SetProjectileTrackTarget(
    moho::Projectile* const projectile,
    const bool enabled
  ) noexcept
  {
    projectile->mTrackTarget = enabled;
    return projectile;
  }

  /**
   * Writes projectile stay-underwater lane.
   */
  moho::Projectile* SetProjectileStayUnderwater(
    moho::Projectile* const projectile,
    const bool enabled
  ) noexcept
  {
    projectile->mStayUnderwater = enabled;
    return projectile;
  }

  /**
   * Writes projectile stay-upright enable lane.
   */
  moho::Projectile* SetProjectileStayUpright(
    moho::Projectile* const projectile,
    const bool enabled
  ) noexcept
  {
    projectile->mStayUpright = enabled;
    return projectile;
  }

  /**
   * Writes projectile velocity-alignment enable lane.
   */
  moho::Projectile* SetProjectileVelocityAlign(
    moho::Projectile* const projectile,
    const bool enabled
  ) noexcept
  {
    projectile->mVelocityAlign = enabled;
    return projectile;
  }

  /**
   * Writes projectile destroy-on-water lane.
   */
  moho::Projectile* SetProjectileDestroyOnWater(
    moho::Projectile* const projectile,
    const bool enabled
  ) noexcept
  {
    projectile->mDestroyOnWater = enabled;
    return projectile;
  }

  [[nodiscard]] float ReadProjectileRandomUpSpeed(
    const moho::Projectile& projectile
  ) noexcept
  {
    const auto* const blueprint = static_cast<const moho::RProjectileBlueprint*>(projectile.BluePrint);
    if (blueprint == nullptr) {
      return 0.0f;
    }

    return blueprint->Physics.MaxSpeed;
  }

  [[nodiscard]] moho::RProjectileBlueprint* ReadProjectileBlueprintPointer(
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

    scfa::RRef upcast = scfa::REF_UpcastPtr(source, scfa::RTypeOf<moho::RProjectileBlueprint>());
    SCFA_ASSERT(upcast.mObj != nullptr);
    return static_cast<moho::RProjectileBlueprint*>(upcast.mObj);
  }

  [[nodiscard]] scfa::RRef MakeProjectileBlueprintRef(
    moho::RProjectileBlueprint* blueprint
  )
  {
    scfa::RRef ref{};
    ref.mObj = blueprint;
    ref.mType = scfa::RTypeOf<moho::RProjectileBlueprint>();
    return ref;
  }

  class RManyToOneBroadcasterProjectileImpactTypeInfo final : public scfa::RType
  {
  public:
    /**
     * Preregisters `ManyToOneBroadcaster<EProjectileImpactEvent>` reflection
     * metadata at startup.
     */
    RManyToOneBroadcasterProjectileImpactTypeInfo()
      : scfa::RType()
    {
      scfa::PreRegisterRType(typeid(moho::ManyToOneBroadcaster_EProjectileImpactEvent), this);
    }

    /**
     * Tears down one broadcaster type-info descriptor and releases inherited
     * `scfa::RType` reflection storage lanes.
     */
    ~RManyToOneBroadcasterProjectileImpactTypeInfo() override;

    /**
     * Builds `ManyToOneBroadcaster<EProjectileImpactEvent>` once and returns it.
     */
    [[nodiscard]] const char* GetName() const override
    {
      static const fa::string sName =
        scfa::STR_Printf("ManyToOneBroadcaster<%s>", scfa::RTypeOf<moho::EProjectileImpactEvent>()->GetName());
      return sName.c_str();
    }

    /**
     * Binds serializer load/save callback lanes and version metadata for
     * `ManyToOneBroadcaster<EProjectileImpactEvent>` reflection.
     */
    void Init() override
    {
      size_ = sizeof(moho::ManyToOneBroadcaster_EProjectileImpactEvent);
      version_ = 1;
      serLoadFunc_ = &scfa::LoadAndBroadcastManyToOneListenerEProjectileImpactEvent;
      serSaveFunc_ = &scfa::SaveUnownedRawPointerFromManyToOneListener_EProjectileImpactEventIntrusiveHeadLane1;
    }
  };

  class RManyToOneListenerProjectileImpactTypeInfo final : public scfa::RType
  {
  public:
    /**
     * Preregisters `ManyToOneListener<EProjectileImpactEvent>` reflection
     * metadata at startup.
     */
    RManyToOneListenerProjectileImpactTypeInfo()
      : scfa::RType()
    {
      scfa::PreRegisterRType(typeid(moho::ManyToOneListener_EProjectileImpactEvent), this);
    }

    /**
     * Tears down one listener type-info descriptor and releases inherited
     * `scfa::RType` reflection storage lanes.
     */
    ~RManyToOneListenerProjectileImpactTypeInfo() override;

    /**
     * Builds `ManyToOneListener<EProjectileImpactEvent>` once and returns it.
     */
    [[nodiscard]] const char* GetName() const override
    {
      static const fa::string sName =
        scfa::STR_Printf("ManyToOneListener<%s>", scfa::RTypeOf<moho::EProjectileImpactEvent>()->GetName());
      return sName.c_str();
    }

    /**
     * Sets the reflected runtime object size for
     * `ManyToOneListener<EProjectileImpactEvent>`.
     */
    void Init() override
    {
      size_ = sizeof(moho::ManyToOneListener_EProjectileImpactEvent);
    }
  };

  /**
   * Tears down one broadcaster type-info descriptor and releases inherited
   * `scfa::RType` reflection storage lanes.
   */
  RManyToOneBroadcasterProjectileImpactTypeInfo::~RManyToOneBroadcasterProjectileImpactTypeInfo() = default;

  /**
   * Tears down one listener type-info descriptor and releases inherited
   * `scfa::RType` reflection storage lanes.
   */
  RManyToOneListenerProjectileImpactTypeInfo::~RManyToOneListenerProjectileImpactTypeInfo() = default;

  /**
   * Confirmed via raw
   *
   * Previously modeled via a hand-rolled generic `PrimitiveEnumSerializer
   * <TEnum>` template mimicking `SerHelperBase` with a raw
   * `{ mHelperNext, mHelperPrev, mDeserialize, mSerialize }` layout, backed
   * by a fabricated eager double-registration from this file's own
   * `ProjectileStartupBootstrap` constructor.
   */
  scfa::PrimitiveSerHelper<moho::EProjectileImpactEvent, int> gEProjectileImpactEventPrimitiveSerializer;

  [[nodiscard]] scfa::REnumType* ConstructEProjectileImpactEventTypeInfo()
  {
    static moho::EProjectileImpactEventTypeInfo sInstance;
    return &sInstance;
  }

  [[nodiscard]] scfa::RType* ConstructCProjectileAttributesTypeInfo()
  {
    static moho::CProjectileAttributesTypeInfo sInstance;
    moho::CProjectileAttributes::sType = &sInstance;
    return &sInstance;
  }

  [[nodiscard]] scfa::RType* ConstructManyToOneBroadcasterProjectileImpactTypeInfo()
  {
    static RManyToOneBroadcasterProjectileImpactTypeInfo sInstance;
    moho::ManyToOneBroadcaster_EProjectileImpactEvent::sType = &sInstance;
    return &sInstance;
  }

  [[nodiscard]] scfa::RType* ConstructManyToOneListenerProjectileImpactTypeInfo()
  {
    static RManyToOneListenerProjectileImpactTypeInfo sInstance;
    moho::ManyToOneListener_EProjectileImpactEvent::sType = &sInstance;
    return &sInstance;
  }

} // namespace

// `ManyToOneBroadcaster<TEvent>::SetListener` - used to be hand-written here
// over the broadcaster's raw `{ownerLinkSlot, nextInOwner}` pair. It is
// `WeakPtr<T>::ResetFromOwnerLinkSlot` instruction for instruction, so it now
// lives on the template in moho/misc/ManyToOneBroadcaster.h, which cites the
// address.

namespace
{
  struct ProjectileStartupBootstrap
  {
    ProjectileStartupBootstrap()
    {
      (void)moho::register_CScrLuaMetatableFactory_Projectile_Index();
      (void)moho::register_EProjectileImpactEventTypeInfo();
      (void)moho::register_CProjectileAttributesTypeInfo();
      (void)moho::register_ManyToOneBroadcaster_EProjectileImpactEvent_TypeInfo();
      (void)moho::register_ManyToOneListener_EProjectileImpactEvent_TypeInfo();
    }
  };

  [[maybe_unused]] ProjectileStartupBootstrap gProjectileStartupBootstrap;
} // namespace

namespace moho
{
  LuaPlus::LuaObject CScrLuaMetatableFactory<Projectile>::Create(
    LuaPlus::LuaState* const state
  )
  {
    return SCR_CreateSimpleMetatable(state);
  }

  CScrLuaMetatableFactory<Projectile>& CScrLuaMetatableFactory<Projectile>::Instance()
  {
    return sInstance;
  }

  /**
   * Returns cached `Projectile` metatable object from Lua object-factory
   * storage.
   */
  LuaPlus::LuaObject* func_GetProjectileFactory(
    LuaPlus::LuaObject* const object,
    LuaPlus::LuaState* const state
  )
  {
    return SCR_WriteMetatable<Projectile>(object, state);
  }

  /**
   * Allocates one factory-object index and assigns it to projectile metatable factory singleton.
   */
  int register_CScrLuaMetatableFactory_Projectile_Index()
  {
    const int index = CScrLuaObjectFactory::AllocateFactoryObjectIndex();
    CScrLuaMetatableFactory<Projectile>::Instance().SetFactoryObjectIndexForRecovery(index);
    return index;
  }

  /**
   * Allocates one projectile and forwards launch parameters into the
   * projectile constructor path.
   */
  Projectile* PROJ_Create(
    Sim* const sim,
    const RProjectileBlueprint* const blueprint,
    CArmyImpl* const army,
    Entity* const sourceEntity,
    const VTransform& launchTransform,
    const float damage,
    const float damageRadius,
    const fa::string& damageTypeName,
    const CAiTarget& target,
    const bool isChildProjectile
  )
  {
    if (blueprint == nullptr) {
      return nullptr;
    }

    return new Projectile(
      blueprint,
      sim,
      army,
      sourceEntity,
      launchTransform,
      damage,
      damageRadius,
      damageTypeName,
      target,
      isChildProjectile
    );
  }

  int cfunc_ProjectileGetLauncher(lua_State* luaContext);
  int cfunc_ProjectileGetLauncherL(LuaPlus::LuaState* state);
  int cfunc_ProjectileGetTrackingTarget(lua_State* luaContext);
  int cfunc_ProjectileGetTrackingTargetL(LuaPlus::LuaState* state);
  int cfunc_ProjectileGetCurrentTargetPosition(lua_State* luaContext);
  int cfunc_ProjectileGetCurrentTargetPositionL(LuaPlus::LuaState* state);
  int cfunc_ProjectileSetNewTarget(lua_State* luaContext);
  int cfunc_ProjectileSetNewTargetL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback context and forwards to `cfunc_ProjectileGetLauncherL`.
   */
  int cfunc_ProjectileGetLauncher(
    lua_State* const luaContext
  )
  {
    return cfunc_ProjectileGetLauncherL(ResolveBindingState(luaContext));
  }

  /**
   * Reads one projectile from Lua and pushes its launcher entity Lua object when
   * available; otherwise pushes `nil`.
   */
  int cfunc_ProjectileGetLauncherL(
    LuaPlus::LuaState* const state
  )
  {
    if (!state || !state->m_state) {
      return 0;
    }

    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 1, kGetLauncherHelpText);

    LuaPlus::LuaObject projectileObject(LuaPlus::LuaStackObject(state, 1));
    Projectile* const projectile = SCR_FromLua_Projectile(projectileObject, state);

    Entity* const launcher = projectile->GetLauncherEntity();
    if (launcher != nullptr) {
      launcher->mLuaObj.PushStack(state);
    } else {
      lua_pushnil(rawState);
      (void)lua_gettop(rawState);
    }
    return 1;
  }

  /**
   * Publishes `Projectile:GetLauncher()` Lua binder definition in the `sim`
   * init-form set.
   */
  CScrLuaInitForm* func_ProjectileGetLauncher_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      "GetLauncher",
      &moho::cfunc_ProjectileGetLauncher,
      &CScrLuaMetatableFactory<Projectile>::Instance(),
      "Projectile",
      kGetLauncherHelpText
    );
    return &binder;
  }

  /**
   * Unwraps Lua callback context and forwards to
   * `cfunc_ProjectileGetTrackingTargetL`.
   */
  int cfunc_ProjectileGetTrackingTarget(
    lua_State* const luaContext
  )
  {
    return cfunc_ProjectileGetTrackingTargetL(ResolveBindingState(luaContext));
  }

  /**
   * Reads one projectile and pushes its current tracking-target entity Lua object when tracking is enabled and target
   * data resolves; otherwise pushes `nil`.
   */
  int cfunc_ProjectileGetTrackingTargetL(
    LuaPlus::LuaState* const state
  )
  {
    if (!state || !state->m_state) {
      return 0;
    }

    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 1, kGetTrackingTargetHelpText);

    LuaPlus::LuaObject projectileObject(LuaPlus::LuaStackObject(state, 1));
    Projectile* const projectile = SCR_FromLua_Projectile(projectileObject, state);

    Entity* trackingTarget = nullptr;
    if (projectile->mTrackTarget && projectile->mTargetPosData.HasTarget()) {
      trackingTarget = projectile->mTargetPosData.GetEntity();
    }

    if (trackingTarget != nullptr) {
      trackingTarget->mLuaObj.PushStack(state);
    } else {
      lua_pushnil(rawState);
      (void)lua_gettop(rawState);
    }
    return 1;
  }

  /**
   * Publishes `Projectile:GetTrackingTarget()` Lua binder definition in the
   * `sim` init-form set.
   */
  CScrLuaInitForm* func_ProjectileGetTrackingTarget_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      "GetTrackingTarget",
      &moho::cfunc_ProjectileGetTrackingTarget,
      &CScrLuaMetatableFactory<Projectile>::Instance(),
      "Projectile",
      kGetTrackingTargetHelpText
    );
    return &binder;
  }

  /**
   * Unwraps Lua callback context and forwards to
   * `cfunc_ProjectileGetCurrentTargetPositionL`.
   */
  int cfunc_ProjectileGetCurrentTargetPosition(
    lua_State* const luaContext
  )
  {
    return cfunc_ProjectileGetCurrentTargetPositionL(ResolveBindingState(luaContext));
  }

  /**
   * Reads one projectile, resolves one current target-position vector, and
   * pushes that vector in Lua table form.
   */
  int cfunc_ProjectileGetCurrentTargetPositionL(
    LuaPlus::LuaState* const state
  )
  {
    if (!state || !state->m_state) {
      return 0;
    }

    moho::SCR_ExpectExactArgs(state, 1, kGetCurrentTargetPositionHelpText);

    LuaPlus::LuaObject projectileObject(LuaPlus::LuaStackObject(state, 1));
    Projectile* const projectile = SCR_FromLua_Projectile(projectileObject, state);

    moho::math::Vector3f targetPosition(0.0f, 0.0f, 0.0f);
    if (projectile->mTargetPosData.targetType != EAiTargetType::AITARGET_None) {
      targetPosition = projectile->mTargetPosData.GetTargetPosGun(false);
    }

    LuaPlus::LuaObject targetPositionObject = SCR_ToLua<moho::math::Vector3<float>>(state, targetPosition);
    targetPositionObject.PushStack(state);
    return 1;
  }

  /**
   * Publishes `Projectile:GetCurrentTargetPosition()` Lua binder definition in
   * the `sim` init-form set.
   */
  CScrLuaInitForm* func_ProjectileGetCurrentTargetPosition_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      "GetCurrentTargetPosition",
      &moho::cfunc_ProjectileGetCurrentTargetPosition,
      &CScrLuaMetatableFactory<Projectile>::Instance(),
      "Projectile",
      kGetCurrentTargetPositionHelpText
    );
    return &binder;
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_ProjectileSetNewTargetL`.
   */
  int cfunc_ProjectileSetNewTarget(
    lua_State* const luaContext
  )
  {
    return cfunc_ProjectileSetNewTargetL(ResolveBindingState(luaContext));
  }

  /**
   * Reads `(projectile, entity)` from Lua and rewrites projectile target data
   * to one entity-tracking target payload.
   */
  int cfunc_ProjectileSetNewTargetL(
    LuaPlus::LuaState* const state
  )
  {
    if (!state || !state->m_state) {
      return 0;
    }

    moho::SCR_ExpectExactArgs(state, 2, kSetNewTargetHelpText);

    LuaPlus::LuaObject projectileObject(LuaPlus::LuaStackObject(state, 1));
    Projectile* const projectile = SCR_FromLua_Projectile(projectileObject, state);

    LuaPlus::LuaObject targetEntityObject(LuaPlus::LuaStackObject(state, 2));
    Entity* const targetEntity = SCR_FromLua_Entity(targetEntityObject, state);

    CAiTarget targetData;
    targetData.UpdateTarget(targetEntity);
    projectile->mTargetPosData = targetData;
    return 0;
  }

  /**
   * Publishes `Projectile:SetNewTarget(entity)` Lua binder definition in the
   * `sim` init-form set.
   */
  CScrLuaInitForm* func_ProjectileSetNewTarget_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      "SetNewTarget",
      &moho::cfunc_ProjectileSetNewTarget,
      &CScrLuaMetatableFactory<Projectile>::Instance(),
      "Projectile",
      kSetNewTargetHelpText
    );
    return &binder;
  }

  /**
   * Added in our engine implementation: a script error for an infinite or undefined number, which would spread from
   * the projectile's movement to everything it touches.
   */
  static void RequireFinite(
    LuaPlus::LuaState* const state,
    const char* const helpText,
    const moho::math::Vector3f& value
  )
  {
    const bool finite = std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
    if (!finite && SCFA_IsSimFixActive(EScfaSimFix::UnitRuleFixes)) {
      LuaPlus::LuaState::Error(state, "%s: the number is infinite or undefined", helpText);
    }
  }

  /**
   * Reads `(projectile, location)` from Lua and rewrites projectile target data
   * to one ground target at the supplied world-space location.
   */
  int cfunc_ProjectileSetNewTargetGroundL(
    LuaPlus::LuaState* const state
  )
  {
    if (!state || !state->m_state) {
      return 0;
    }

    moho::SCR_ExpectExactArgs(state, 2, kSetNewTargetGroundHelpText);

    LuaPlus::LuaObject projectileObject(LuaPlus::LuaStackObject(state, 1));
    Projectile* const projectile = SCR_FromLua_Projectile(projectileObject, state);

    LuaPlus::LuaObject locationObject(LuaPlus::LuaStackObject(state, 2));
    const moho::math::Vector3f location = SCR_FromLuaCopy<moho::math::Vector3f>(locationObject);
    RequireFinite(state, kSetNewTargetGroundHelpText, location);

    CAiTarget newTarget{};
    newTarget.position = location;
    newTarget.targetPoint = -1;
    newTarget.targetType = EAiTargetType::AITARGET_Ground;
    newTarget.targetEntity.ClearLinkState();
    newTarget.targetIsMobile = false;

    projectile->mTargetPosData = newTarget;
    return 0;
  }

  /**
   * Unwraps Lua callback context and forwards to
   * `cfunc_ProjectileSetNewTargetGroundL`.
   */
  int cfunc_ProjectileSetNewTargetGround(
    lua_State* const luaContext
  )
  {
    return cfunc_ProjectileSetNewTargetGroundL(ResolveBindingState(luaContext));
  }

  /**
   * Publishes `Projectile:SetNewTargetGround(location)` Lua binder definition
   * in the `sim` init-form set.
   */
  CScrLuaInitForm* func_ProjectileSetNewTargetGround_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      "SetNewTargetGround",
      &moho::cfunc_ProjectileSetNewTargetGround,
      &CScrLuaMetatableFactory<Projectile>::Instance(),
      "Projectile",
      kSetNewTargetGroundHelpText
    );
    return &binder;
  }

  /**
   * Extended in our engine implementation: pushes `mAttributes.mMaxZigZag`.
   */
  int cfunc_ProjectileGetMaxZigZag(
    lua_State* const luaContext
  )
  {
    LuaPlus::LuaState* const state = ResolveBindingState(luaContext);
    const LuaPlus::LuaObject projectileObject(LuaPlus::LuaStackObject(state, 1));
    const Projectile* const projectile = SCR_FromLua_Projectile(projectileObject, state);
    float maxZigZag = projectile->mAttributes.mMaxZigZag;
    if (maxZigZag < 0.0f && SCFA_IsSimFixActive(EScfaSimFix::UnitRuleFixes)) {
      maxZigZag = projectile->mAttributes.mBlueprint->Physics.MaxZigZag; // none of its own: the blueprint's applies
    }
    lua_pushnumber(luaContext, maxZigZag);
    return 1;
  }

  /**
   * Publishes the FAF `Projectile:GetMaxZigZag()` Lua binder definition (sim
   * init set).
   */
  CScrLuaInitForm* func_ProjectileGetMaxZigZag_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kGetMaxZigZagName,
      &moho::cfunc_ProjectileGetMaxZigZag,
      &CScrLuaMetatableFactory<Projectile>::Instance(),
      kProjectileLuaClassName,
      kGetMaxZigZagHelpText
    );
    return &binder;
  }

  /**
   * Extended in our engine implementation: pushes
   * `mAttributes.mZigZagFrequency`.
   */
  int cfunc_ProjectileGetZigZagFrequency(
    lua_State* const luaContext
  )
  {
    LuaPlus::LuaState* const state = ResolveBindingState(luaContext);
    const LuaPlus::LuaObject projectileObject(LuaPlus::LuaStackObject(state, 1));
    const Projectile* const projectile = SCR_FromLua_Projectile(projectileObject, state);
    float zigZagFrequency = projectile->mAttributes.mZigZagFrequency;
    if (zigZagFrequency < 0.0f && SCFA_IsSimFixActive(EScfaSimFix::UnitRuleFixes)) {
      zigZagFrequency = projectile->mAttributes.mBlueprint->Physics.ZigZagFrequency;
    }
    lua_pushnumber(luaContext, zigZagFrequency);
    return 1;
  }

  /**
   * Publishes the FAF `Projectile:GetZigZagFrequency()` Lua binder definition
   * (sim init set).
   */
  CScrLuaInitForm* func_ProjectileGetZigZagFrequency_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kGetZigZagFrequencyName,
      &moho::cfunc_ProjectileGetZigZagFrequency,
      &CScrLuaMetatableFactory<Projectile>::Instance(),
      kProjectileLuaClassName,
      kGetZigZagFrequencyHelpText
    );
    return &binder;
  }

  /**
   * Extended in our engine implementation: pushes the target position as `x, y, z`. A projectile with no target
   * (`targetType == AITARGET_None`) reports the origin; otherwise the position comes from `GetTargetPosGun(false)`.
   */
  int cfunc_ProjectileGetCurrentTargetPositionXYZ(
    lua_State* const luaContext
  )
  {
    LuaPlus::LuaState* const state = ResolveBindingState(luaContext);
    const LuaPlus::LuaObject projectileObject(LuaPlus::LuaStackObject(state, 1));
    Projectile* const projectile = SCR_FromLua_Projectile(projectileObject, state);

    moho::math::Vector3f targetPosition(0.0f, 0.0f, 0.0f);
    if (projectile->mTargetPosData.targetType != EAiTargetType::AITARGET_None) {
      targetPosition = projectile->mTargetPosData.GetTargetPosGun(false);
    }

    lua_pushnumber(luaContext, targetPosition.x);
    lua_pushnumber(luaContext, targetPosition.y);
    lua_pushnumber(luaContext, targetPosition.z);
    return 3;
  }

  /**
   * Publishes the FAF `Projectile:GetCurrentTargetPositionXYZ()` Lua binder
   * definition (sim init set).
   */
  CScrLuaInitForm* func_ProjectileGetCurrentTargetPositionXYZ_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kGetCurrentTargetPositionXYZName,
      &moho::cfunc_ProjectileGetCurrentTargetPositionXYZ,
      &CScrLuaMetatableFactory<Projectile>::Instance(),
      kProjectileLuaClassName,
      kGetCurrentTargetPositionXYZHelpText
    );
    return &binder;
  }

  /**
   * Extended in our engine implementation: reads `(projectile, x, y, z)` and assigns a ground target at that point
   * (`CAiTarget::operator=`), the same payload `SetNewTargetGround` builds from a vector table.
   */
  int cfunc_ProjectileSetNewTargetGroundXYZ(
    lua_State* const luaContext
  )
  {
    LuaPlus::LuaState* const state = ResolveBindingState(luaContext);
    const int argumentCount = lua_gettop(luaContext);
    if (argumentCount != 4) {
      LuaPlus::LuaState::Error(state, kLuaExpectedArgsWarning, kSetNewTargetGroundXYZName, 4, argumentCount);
    }

    const LuaPlus::LuaObject projectileObject(LuaPlus::LuaStackObject(state, 1));
    Projectile* const projectile = SCR_FromLua_Projectile(projectileObject, state);

    CAiTarget newTarget{};
    newTarget.targetType = EAiTargetType::AITARGET_Ground;
    newTarget.targetEntity.ClearLinkState();
    newTarget.position.x = static_cast<float>(lua_tonumber(luaContext, 2));
    newTarget.position.y = static_cast<float>(lua_tonumber(luaContext, 3));
    newTarget.position.z = static_cast<float>(lua_tonumber(luaContext, 4));
    RequireFinite(state, "Projectile:SetNewTargetGroundXYZ", newTarget.position);
    newTarget.targetPoint = -1;
    newTarget.targetIsMobile = false;

    projectile->mTargetPosData = newTarget;
    return 0;
  }

  /**
   * Publishes the FAF `Projectile:SetNewTargetGroundXYZ(x, y, z)` Lua binder
   * definition (sim init set).
   */
  CScrLuaInitForm* func_ProjectileSetNewTargetGroundXYZ_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kSetNewTargetGroundXYZName,
      &moho::cfunc_ProjectileSetNewTargetGroundXYZ,
      &CScrLuaMetatableFactory<Projectile>::Instance(),
      kProjectileLuaClassName,
      kSetNewTargetGroundXYZHelpText
    );
    return &binder;
  }

  /**
   * Reads `(projectile, seconds)` from Lua, stores the computed lifetime-end
   * tick (`mCurTick + seconds*10`), and returns the projectile Lua object.
   */
  int cfunc_ProjectileSetLifetimeL(
    LuaPlus::LuaState* const state
  )
  {
    if (!state || !state->m_state) {
      return 0;
    }

    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 2, kSetLifetimeHelpText);

    LuaPlus::LuaObject projectileObject(LuaPlus::LuaStackObject(state, 1));
    Projectile* const projectile = SCR_FromLua_Projectile(projectileObject, state);

    LuaPlus::LuaStackObject lifetimeArg(state, 2);
    if (lua_type(rawState, 2) != LUA_TNUMBER) {
      LuaPlus::LuaStackObject::TypeError(&lifetimeArg, "number");
    }

    projectile->SetLifetime(static_cast<float>(lua_tonumber(rawState, 2)));
    projectile->mLuaObj.PushStack(state);
    return 1;
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_ProjectileSetLifetimeL`.
   */
  int cfunc_ProjectileSetLifetime(
    lua_State* const luaContext
  )
  {
    return cfunc_ProjectileSetLifetimeL(ResolveBindingState(luaContext));
  }

  /**
   * Publishes `Projectile:SetLifetime(seconds)` Lua binder definition in the
   * `sim` init-form set.
   */
  CScrLuaInitForm* func_ProjectileSetLifetime_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      "SetLifetime",
      &moho::cfunc_ProjectileSetLifetime,
      &CScrLuaMetatableFactory<Projectile>::Instance(),
      "Projectile",
      kSetLifetimeHelpText
    );
    return &binder;
  }

  /**
   * Reads optional `(amount, radius)` number lanes from Lua and assigns each
   * non-nil lane to projectile damage storage.
   */
  int cfunc_ProjectileSetDamageL(
    LuaPlus::LuaState* const state
  )
  {
    if (!state || !state->m_state) {
      return 0;
    }

    lua_State* const rawState = state->m_state;
    const int argumentCount = lua_gettop(rawState);
    if (argumentCount < 2 || argumentCount > 3) {
      LuaPlus::LuaState::Error(state, kLuaExpectedBetweenArgsWarning, kSetDamageHelpText, 2, 3, argumentCount);
    }

    lua_settop(rawState, 3);

    LuaPlus::LuaObject projectileObject(LuaPlus::LuaStackObject(state, 1));
    Projectile* const projectile = SCR_FromLua_Projectile(projectileObject, state);

    if (lua_type(rawState, 2) != LUA_TNIL) {
      LuaPlus::LuaStackObject amountArg(state, 2);
      if (lua_type(rawState, 2) != LUA_TNUMBER) {
        LuaPlus::LuaStackObject::TypeError(&amountArg, "number");
      }
      projectile->mDamage = static_cast<float>(lua_tonumber(rawState, 2));
    }

    if (lua_type(rawState, 3) != LUA_TNIL) {
      LuaPlus::LuaStackObject radiusArg(state, 3);
      if (lua_type(rawState, 3) != LUA_TNUMBER) {
        LuaPlus::LuaStackObject::TypeError(&radiusArg, "number");
      }
      // Binary stores both optional arguments into the same `mDamage` lane.
      projectile->mDamage = static_cast<float>(lua_tonumber(rawState, 3));
    }

    return 0;
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_ProjectileSetDamageL`.
   */
  int cfunc_ProjectileSetDamage(
    lua_State* const luaContext
  )
  {
    return cfunc_ProjectileSetDamageL(ResolveBindingState(luaContext));
  }

  /**
   * Publishes `Projectile:SetDamage(amount, radius)` Lua binder definition in
   * the `sim` init-form set.
   */
  CScrLuaInitForm* func_ProjectileSetDamage_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      "SetDamage",
      &moho::cfunc_ProjectileSetDamage,
      &CScrLuaMetatableFactory<Projectile>::Instance(),
      "Projectile",
      kSetDamageHelpText
    );
    return &binder;
  }

  /**
   * Reads `(projectile, speed)` from Lua, writes projectile max-speed lane,
   * and returns the projectile Lua object.
   */
  int cfunc_ProjectileSetMaxSpeedL(
    LuaPlus::LuaState* const state
  )
  {
    if (!state || !state->m_state) {
      return 0;
    }

    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 2, kSetMaxSpeedHelpText);

    LuaPlus::LuaObject projectileObject(LuaPlus::LuaStackObject(state, 1));
    Projectile* const projectile = SCR_FromLua_Projectile(projectileObject, state);

    LuaPlus::LuaStackObject speedArg(state, 2);
    if (lua_type(rawState, 2) != LUA_TNUMBER) {
      LuaPlus::LuaStackObject::TypeError(&speedArg, "number");
    }

    projectile->mMaxSpeed = static_cast<float>(lua_tonumber(rawState, 2));
    projectile->mLuaObj.PushStack(state);
    return 1;
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_ProjectileSetMaxSpeedL`.
   */
  int cfunc_ProjectileSetMaxSpeed(
    lua_State* const luaContext
  )
  {
    return cfunc_ProjectileSetMaxSpeedL(ResolveBindingState(luaContext));
  }

  /**
   * Publishes `Projectile:SetMaxSpeed(speed)` Lua binder definition in the
   * `sim` init-form set.
   */
  CScrLuaInitForm* func_ProjectileSetMaxSpeed_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      "SetMaxSpeed",
      &moho::cfunc_ProjectileSetMaxSpeed,
      &CScrLuaMetatableFactory<Projectile>::Instance(),
      "Projectile",
      kSetMaxSpeedHelpText
    );
    return &binder;
  }

  /**
   * Reads `(projectile, acceleration)` from Lua, writes projectile
   * acceleration lane, and returns the projectile Lua object.
   */
  int cfunc_ProjectileSetAccelerationL(
    LuaPlus::LuaState* const state
  )
  {
    if (!state || !state->m_state) {
      return 0;
    }

    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 2, kSetAccelerationHelpText);

    LuaPlus::LuaObject projectileObject(LuaPlus::LuaStackObject(state, 1));
    Projectile* const projectile = SCR_FromLua_Projectile(projectileObject, state);

    LuaPlus::LuaStackObject accelerationArg(state, 2);
    if (lua_type(rawState, 2) != LUA_TNUMBER) {
      LuaPlus::LuaStackObject::TypeError(&accelerationArg, "number");
    }

    const float acceleration = static_cast<float>(lua_tonumber(rawState, 2));
    RequireFinite(state, kSetAccelerationHelpText, {acceleration, 0.0f, 0.0f});
    projectile->mAcceleration = acceleration;
    projectile->mLuaObj.PushStack(state);
    return 1;
  }

  /**
   * Unwraps Lua callback context and forwards to
   * `cfunc_ProjectileSetAccelerationL`.
   */
  int cfunc_ProjectileSetAcceleration(
    lua_State* const luaContext
  )
  {
    return cfunc_ProjectileSetAccelerationL(ResolveBindingState(luaContext));
  }

  /**
   * Publishes `Projectile:SetAcceleration(accel)` Lua binder definition in the
   * `sim` init-form set.
   */
  CScrLuaInitForm* func_ProjectileSetAcceleration_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      "SetAcceleration",
      &moho::cfunc_ProjectileSetAcceleration,
      &CScrLuaMetatableFactory<Projectile>::Instance(),
      "Projectile",
      kSetAccelerationHelpText
    );
    return &binder;
  }

  /**
   * Reads one projectile argument plus optional acceleration lanes and writes projectile ballistic-acceleration
   * storage. Accepted forms are: `(projectile)`, `(projectile, y)`, and `(projectile, x, y, z)`.
   */
  int cfunc_ProjectileSetBallisticAccelerationL(
    LuaPlus::LuaState* const state
  )
  {
    if (!state || !state->m_state) {
      return 0;
    }

    lua_State* const rawState = state->m_state;
    const int argumentCount = lua_gettop(rawState);
    if (argumentCount != 1 && argumentCount != 2 && argumentCount != 4) {
      const fa::string message = scfa::STR_Printf(kSetBallisticAccelerationArgCountError, argumentCount);
      lua_pushstring(rawState, message.c_str());
      (void)lua_gettop(rawState);
      lua_error(rawState);
      return 0;
    }

    LuaPlus::LuaObject projectileObject(LuaPlus::LuaStackObject(state, 1));
    Projectile* const projectile = SCR_FromLua_Projectile(projectileObject, state);
    moho::math::Vector3f ballisticAcceleration = projectile->mBallisticAcceleration;

    switch (argumentCount) {
    case 1: {
      Sim* const sim = lua_getglobaluserdata(rawState);
      ballisticAcceleration = sim->mPhysConstants->mGravity;
      break;
    }

    case 2: {
      LuaPlus::LuaStackObject yArg(state, 2);
      ballisticAcceleration.x = 0.0f;
      ballisticAcceleration.y = static_cast<float>(yArg.GetNumber());
      ballisticAcceleration.z = 0.0f;
      break;
    }

    case 4: {
      LuaPlus::LuaStackObject xArg(state, 2);
      LuaPlus::LuaStackObject yArg(state, 3);
      LuaPlus::LuaStackObject zArg(state, 4);
      ballisticAcceleration.x = static_cast<float>(xArg.GetNumber());
      ballisticAcceleration.y = static_cast<float>(yArg.GetNumber());
      ballisticAcceleration.z = static_cast<float>(zArg.GetNumber());
      break;
    }

    default:
      break;
    }

    RequireFinite(state, "Projectile:SetBallisticAcceleration", ballisticAcceleration);
    projectile->mBallisticAcceleration = ballisticAcceleration;
    projectile->mLuaObj.PushStack(state);
    return 1;
  }

  /**
   * Unwraps Lua callback context and forwards to
   * `cfunc_ProjectileSetBallisticAccelerationL`.
   */
  int cfunc_ProjectileSetBallisticAcceleration(
    lua_State* const luaContext
  )
  {
    return cfunc_ProjectileSetBallisticAccelerationL(ResolveBindingState(luaContext));
  }

  /**
   * Publishes `Projectile:SetBallisticAcceleration(...)` Lua binder definition
   * in the `sim` init-form set.
   */
  CScrLuaInitForm* func_ProjectileSetBallisticAcceleration_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      "SetBallisticAcceleration",
      &moho::cfunc_ProjectileSetBallisticAcceleration,
      &CScrLuaMetatableFactory<Projectile>::Instance(),
      "Projectile",
      kSetBallisticAccelerationArgCountError
    );
    return &binder;
  }

  /**
   * Reads `(projectile, flag)` from Lua and writes projectile destroy-on-water
   * behavior lane.
   */
  int cfunc_ProjectileSetDestroyOnWaterL(
    LuaPlus::LuaState* const state
  )
  {
    if (!state || !state->m_state) {
      return 0;
    }

    moho::SCR_ExpectExactArgs(state, 2, kSetDestroyOnWaterHelpText);

    LuaPlus::LuaObject projectileObject(LuaPlus::LuaStackObject(state, 1));
    Projectile* const projectile = SCR_FromLua_Projectile(projectileObject, state);

    LuaPlus::LuaStackObject destroyOnWaterArg(state, 2);
    (void)SetProjectileDestroyOnWater(projectile, destroyOnWaterArg.GetBoolean());
    return 0;
  }

  /**
   * Unwraps Lua callback context and forwards to
   * `cfunc_ProjectileSetDestroyOnWaterL`.
   */
  int cfunc_ProjectileSetDestroyOnWater(
    lua_State* const luaContext
  )
  {
    return cfunc_ProjectileSetDestroyOnWaterL(ResolveBindingState(luaContext));
  }

  /**
   * Publishes `Projectile:SetDestroyOnWater(flag)` Lua binder definition in
   * the `sim` init-form set.
   */
  CScrLuaInitForm* func_ProjectileSetDestroyOnWater_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      "SetDestroyOnWater",
      &moho::cfunc_ProjectileSetDestroyOnWater,
      &CScrLuaMetatableFactory<Projectile>::Instance(),
      "Projectile",
      kSetDestroyOnWaterHelpText
    );
    return &binder;
  }

  /**
   * Reads `(projectile, radiansPerSecond)` from Lua, writes projectile
   * turn-rate lane, and returns the projectile Lua object.
   */
  int cfunc_ProjectileSetTurnRateL(
    LuaPlus::LuaState* const state
  )
  {
    if (!state || !state->m_state) {
      return 0;
    }

    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 2, kSetTurnRateHelpText);

    LuaPlus::LuaObject projectileObject(LuaPlus::LuaStackObject(state, 1));
    Projectile* const projectile = SCR_FromLua_Projectile(projectileObject, state);

    LuaPlus::LuaStackObject turnRateArg(state, 2);
    if (lua_type(rawState, 2) != LUA_TNUMBER) {
      LuaPlus::LuaStackObject::TypeError(&turnRateArg, "number");
    }

    const float turnRate = static_cast<float>(lua_tonumber(rawState, 2));
    RequireFinite(state, kSetTurnRateHelpText, {turnRate, 0.0f, 0.0f});
    projectile->mTurnRateDegrees = turnRate;
    projectile->mLuaObj.PushStack(state);
    return 1;
  }

  /**
   * Unwraps Lua callback context and forwards to
   * `cfunc_ProjectileSetTurnRateL`.
   */
  int cfunc_ProjectileSetTurnRate(
    lua_State* const luaContext
  )
  {
    return cfunc_ProjectileSetTurnRateL(ResolveBindingState(luaContext));
  }

  /**
   * Publishes `Projectile:SetTurnRate(radians_per_second)` Lua binder
   * definition in the `sim` init-form set.
   */
  CScrLuaInitForm* func_ProjectileSetTurnRate_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      "SetTurnRate",
      &moho::cfunc_ProjectileSetTurnRate,
      &CScrLuaMetatableFactory<Projectile>::Instance(),
      "Projectile",
      kSetTurnRateHelpText
    );
    return &binder;
  }

  /**
   * Reads one projectile argument, computes velocity magnitude, and pushes one
   * numeric result to Lua.
   */
  int cfunc_ProjectileGetCurrentSpeedL(
    LuaPlus::LuaState* const state
  )
  {
    if (!state || !state->m_state) {
      return 0;
    }

    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 1, kGetCurrentSpeedHelpText);

    LuaPlus::LuaObject projectileObject(LuaPlus::LuaStackObject(state, 1));
    Projectile* const projectile = SCR_FromLua_Projectile(projectileObject, state);

    const moho::math::Vector3f velocity = projectile->GetVelocity();
    // The squares, their (z^2 + y^2) + x^2 sum and the `fsqrt` stay on the x87
    // stack and are stored once.
    const float speed = fa::VectorLengthZYXX87(&velocity.x);
    lua_pushnumber(rawState, speed);
    (void)lua_gettop(rawState);
    return 1;
  }

  /**
   * Unwraps Lua callback context and forwards to
   * `cfunc_ProjectileGetCurrentSpeedL`.
   */
  int cfunc_ProjectileGetCurrentSpeed(
    lua_State* const luaContext
  )
  {
    return cfunc_ProjectileGetCurrentSpeedL(ResolveBindingState(luaContext));
  }

  /**
   * Publishes `Projectile:GetCurrentSpeed()` Lua binder definition in the
   * `sim` init-form set.
   */
  CScrLuaInitForm* func_ProjectileGetCurrentSpeed_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      "GetCurrentSpeed",
      &moho::cfunc_ProjectileGetCurrentSpeed,
      &CScrLuaMetatableFactory<Projectile>::Instance(),
      "Projectile",
      kGetCurrentSpeedHelpText
    );
    return &binder;
  }

  int cfunc_ProjectileGetVelocityL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback context and forwards to `cfunc_ProjectileGetVelocityL`.
   */
  int cfunc_ProjectileGetVelocity(
    lua_State* const luaContext
  )
  {
    return cfunc_ProjectileGetVelocityL(ResolveBindingState(luaContext));
  }

  /**
   * Reads one projectile argument and pushes velocity components `(x, y, z)` as
   * three Lua numbers.
   */
  int cfunc_ProjectileGetVelocityL(
    LuaPlus::LuaState* const state
  )
  {
    if (!state || !state->m_state) {
      return 0;
    }

    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 1, kGetVelocityHelpText);

    LuaPlus::LuaObject projectileObject(LuaPlus::LuaStackObject(state, 1));
    Projectile* const projectile = SCR_FromLua_Projectile(projectileObject, state);
    const moho::math::Vector3f velocity = projectile->GetVelocity();

    lua_pushnumber(rawState, velocity.x);
    (void)lua_gettop(rawState);
    lua_pushnumber(rawState, velocity.y);
    (void)lua_gettop(rawState);
    lua_pushnumber(rawState, velocity.z);
    (void)lua_gettop(rawState);
    return 3;
  }

  /**
   * Publishes `Projectile:GetVelocity() -> x,y,z` Lua binder definition in the
   * `sim` init-form set.
   */
  CScrLuaInitForm* func_ProjectileGetVelocity_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      "GetVelocity",
      &moho::cfunc_ProjectileGetVelocity,
      &CScrLuaMetatableFactory<Projectile>::Instance(),
      "Projectile",
      kGetVelocityHelpText
    );
    return &binder;
  }

  /**
   * Reads `(projectile, speed)` or `(projectile, vx, vy, vz)` from Lua,
   * updates projectile velocity, and returns the projectile Lua object.
   */
  int cfunc_ProjectileSetVelocityL(
    LuaPlus::LuaState* const state
  )
  {
    if (!state || !state->m_state) {
      return 0;
    }

    lua_State* const rawState = state->m_state;
    const int argumentCount = lua_gettop(rawState);
    if (argumentCount != 2 && argumentCount != 4) {
      LuaPlus::LuaState::Error(state, kSetVelocityArgCountError, argumentCount);
    }

    LuaPlus::LuaObject projectileObject(LuaPlus::LuaStackObject(state, 1));
    Projectile* const projectile = SCR_FromLua_Projectile(projectileObject, state);
    moho::math::Vector3f& velocity = projectile->mVelocity;

    LuaPlus::LuaStackObject speedOrXArg(state, 2);
    if (argumentCount == 2) {
      if (lua_type(rawState, 2) != LUA_TNUMBER) {
        LuaPlus::LuaStackObject::TypeError(&speedOrXArg, "number");
      }

      const float speed = static_cast<float>(lua_tonumber(rawState, 2));
      RequireFinite(state, kSetVelocityHelpText, {speed, 0.0f, 0.0f});
      moho::math::Vector3f::Normalize(&velocity);
      velocity.x *= speed;
      velocity.y *= speed;
      velocity.z *= speed;
    } else {
      if (lua_type(rawState, 2) != LUA_TNUMBER) {
        LuaPlus::LuaStackObject::TypeError(&speedOrXArg, "number");
      }
      const float velocityX = static_cast<float>(lua_tonumber(rawState, 2));

      LuaPlus::LuaStackObject yArg(state, 3);
      if (lua_type(rawState, 3) != LUA_TNUMBER) {
        LuaPlus::LuaStackObject::TypeError(&yArg, "number");
      }
      const float velocityY = static_cast<float>(lua_tonumber(rawState, 3));

      LuaPlus::LuaStackObject zArg(state, 4);
      if (lua_type(rawState, 4) != LUA_TNUMBER) {
        LuaPlus::LuaStackObject::TypeError(&zArg, "number");
      }
      const float velocityZ = static_cast<float>(lua_tonumber(rawState, 4));
      RequireFinite(state, kSetVelocityHelpText, {velocityX, velocityY, velocityZ});
      velocity = {velocityX, velocityY, velocityZ};
    }

    projectile->mLuaObj.PushStack(state);
    return 1;
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_ProjectileSetVelocityL`.
   */
  int cfunc_ProjectileSetVelocity(
    lua_State* const luaContext
  )
  {
    return cfunc_ProjectileSetVelocityL(ResolveBindingState(luaContext));
  }

  /**
   * Publishes `Projectile:SetVelocity(speed)` / `Projectile:SetVelocity(vx,vy,vz)` Lua binder definition in the `sim`
   * init-form set.
   */
  CScrLuaInitForm* func_ProjectileSetVelocity_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      "SetVelocity",
      &moho::cfunc_ProjectileSetVelocity,
      &CScrLuaMetatableFactory<Projectile>::Instance(),
      "Projectile",
      kSetVelocityHelpText
    );
    return &binder;
  }

  /**
   * Reads `(projectile, uniformScaleVelocity)` or `(projectile, x, y, z)` from Lua, writes projectile `mScaleVelocity`,
   * and returns the projectile Lua object (or `nil` when projectile resolution fails).
   */
  int cfunc_ProjectileSetScaleVelocityL(
    LuaPlus::LuaState* const state
  )
  {
    if (!state || !state->m_state) {
      return 0;
    }

    lua_State* const rawState = state->m_state;
    const int argumentCount = lua_gettop(rawState);
    if (argumentCount != 2 && argumentCount != 4) {
      LuaPlus::LuaState::Error(state, kSetScaleVelocityArgCountError, argumentCount);
    }

    LuaPlus::LuaObject projectileObject(LuaPlus::LuaStackObject(state, 1));
    Projectile* const projectile = SCR_FromLua_ProjectileOpt(projectileObject, state);
    if (projectile != nullptr) {
      LuaPlus::LuaStackObject scaleXArg(state, 2);
      if (argumentCount == 2) {
        const float uniformScaleVelocity = static_cast<float>(scaleXArg.GetNumber());
        projectile->mScaleVelocity.x = uniformScaleVelocity;
        projectile->mScaleVelocity.y = uniformScaleVelocity;
        projectile->mScaleVelocity.z = uniformScaleVelocity;
      } else {
        projectile->mScaleVelocity.x = static_cast<float>(scaleXArg.GetNumber());

        LuaPlus::LuaStackObject scaleYArg(state, 3);
        projectile->mScaleVelocity.y = static_cast<float>(scaleYArg.GetNumber());

        LuaPlus::LuaStackObject scaleZArg(state, 4);
        projectile->mScaleVelocity.z = static_cast<float>(scaleZArg.GetNumber());
      }

      projectile->mLuaObj.PushStack(state);
      return 1;
    }

    lua_pushnil(rawState);
    (void)lua_gettop(rawState);
    return 1;
  }

  /**
   * Unwraps Lua callback context and forwards to
   * `cfunc_ProjectileSetScaleVelocityL`.
   */
  int cfunc_ProjectileSetScaleVelocity(
    lua_State* const luaContext
  )
  {
    return cfunc_ProjectileSetScaleVelocityL(ResolveBindingState(luaContext));
  }

  /**
   * Publishes `Projectile:SetScaleVelocity(vs)` / `Projectile:SetScaleVelocity(vsx, vsy, vsz)` Lua binder definition in
   * the `sim` init-form set.
   */
  CScrLuaInitForm* func_ProjectileSetScaleVelocity_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      "SetScaleVelocity",
      &moho::cfunc_ProjectileSetScaleVelocity,
      &CScrLuaMetatableFactory<Projectile>::Instance(),
      "Projectile",
      kSetScaleVelocityHelpText
    );
    return &binder;
  }

  /**
   * Reads `(projectile, x, y, z)` from Lua and writes local angular velocity
   * lanes before returning the projectile Lua object.
   */
  int cfunc_ProjectileSetLocalAngularVelocityL(
    LuaPlus::LuaState* const state
  )
  {
    if (!state || !state->m_state) {
      return 0;
    }

    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 4, kSetLocalAngularVelocityHelpText);

    LuaPlus::LuaObject projectileObject(LuaPlus::LuaStackObject(state, 1));
    Projectile* const projectile = SCR_FromLua_Projectile(projectileObject, state);

    LuaPlus::LuaStackObject xArg(state, 2);
    if (lua_type(rawState, 2) != LUA_TNUMBER) {
      LuaPlus::LuaStackObject::TypeError(&xArg, "number");
    }
    const float localAngularVelocityX = static_cast<float>(lua_tonumber(rawState, 2));

    LuaPlus::LuaStackObject yArg(state, 3);
    if (lua_type(rawState, 3) != LUA_TNUMBER) {
      LuaPlus::LuaStackObject::TypeError(&yArg, "number");
    }
    const float localAngularVelocityY = static_cast<float>(lua_tonumber(rawState, 3));

    LuaPlus::LuaStackObject zArg(state, 4);
    if (lua_type(rawState, 4) != LUA_TNUMBER) {
      LuaPlus::LuaStackObject::TypeError(&zArg, "number");
    }
    const float localAngularVelocityZ = static_cast<float>(lua_tonumber(rawState, 4));
    const moho::math::Vector3f angularVelocity{localAngularVelocityX, localAngularVelocityY, localAngularVelocityZ};
    RequireFinite(state, kSetLocalAngularVelocityHelpText, angularVelocity);
    projectile->mLocalAngularVelocity = angularVelocity;

    projectile->mLuaObj.PushStack(state);
    return 1;
  }

  /**
   * Unwraps Lua callback context and forwards to
   * `cfunc_ProjectileSetLocalAngularVelocityL`.
   */
  int cfunc_ProjectileSetLocalAngularVelocity(
    lua_State* const luaContext
  )
  {
    return cfunc_ProjectileSetLocalAngularVelocityL(ResolveBindingState(luaContext));
  }

  /**
   * Publishes `Projectile:SetLocalAngularVelocity(x,y,z)` Lua binder
   * definition in the `sim` init-form set.
   */
  CScrLuaInitForm* func_ProjectileSetLocalAngularVelocity_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      "SetLocalAngularVelocity",
      &moho::cfunc_ProjectileSetLocalAngularVelocity,
      &CScrLuaMetatableFactory<Projectile>::Instance(),
      "Projectile",
      kSetLocalAngularVelocityHelpText
    );
    return &binder;
  }

  /**
   * Reads `(projectile, enabled)` from Lua, updates both collision booleans,
   * and returns the projectile Lua object.
   */
  int cfunc_ProjectileSetCollisionL(
    LuaPlus::LuaState* const state
  )
  {
    if (!state || !state->m_state) {
      return 0;
    }

    moho::SCR_ExpectExactArgs(state, 2, kSetCollisionHelpText);

    LuaPlus::LuaObject projectileObject(LuaPlus::LuaStackObject(state, 1));
    Projectile* const projectile = SCR_FromLua_Projectile(projectileObject, state);
    LuaPlus::LuaStackObject enabledArg(state, 2);
    const bool enabled = enabledArg.GetBoolean();
    (void)SetProjectileCollideSurface(projectile, enabled);
    (void)SetProjectileCollideEntity(projectile, enabled);

    projectile->mLuaObj.PushStack(state);
    return 1;
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_ProjectileSetCollisionL`.
   */
  int cfunc_ProjectileSetCollision(
    lua_State* const luaContext
  )
  {
    return cfunc_ProjectileSetCollisionL(ResolveBindingState(luaContext));
  }

  /**
   * Publishes `Projectile:SetCollision(onoff)` Lua binder definition in the
   * `sim` init-form set.
   */
  CScrLuaInitForm* func_ProjectileSetCollision_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      "SetCollision",
      &moho::cfunc_ProjectileSetCollision,
      &CScrLuaMetatableFactory<Projectile>::Instance(),
      "Projectile",
      kSetCollisionHelpText
    );
    return &binder;
  }

  /**
   * Reads `(projectile, enabled)` from Lua, updates surface-collision lane, and
   * returns the projectile Lua object.
   */
  int cfunc_ProjectileSetCollideSurfaceL(
    LuaPlus::LuaState* const state
  )
  {
    if (!state || !state->m_state) {
      return 0;
    }

    moho::SCR_ExpectExactArgs(state, 2, kSetCollideSurfaceHelpText);

    LuaPlus::LuaObject projectileObject(LuaPlus::LuaStackObject(state, 1));
    Projectile* const projectile = SCR_FromLua_Projectile(projectileObject, state);
    LuaPlus::LuaStackObject enabledArg(state, 2);
    (void)SetProjectileCollideSurface(projectile, enabledArg.GetBoolean());
    projectile->mLuaObj.PushStack(state);
    return 1;
  }

  /**
   * Unwraps Lua callback context and forwards to
   * `cfunc_ProjectileSetCollideSurfaceL`.
   */
  int cfunc_ProjectileSetCollideSurface(
    lua_State* const luaContext
  )
  {
    return cfunc_ProjectileSetCollideSurfaceL(ResolveBindingState(luaContext));
  }

  /**
   * Publishes `Projectile:SetCollideSurface(onoff)` Lua binder definition in
   * the `sim` init-form set.
   */
  CScrLuaInitForm* func_ProjectileSetCollideSurface_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      "SetCollideSurface",
      &moho::cfunc_ProjectileSetCollideSurface,
      &CScrLuaMetatableFactory<Projectile>::Instance(),
      "Projectile",
      kSetCollideSurfaceHelpText
    );
    return &binder;
  }

  /**
   * Reads `(projectile, enabled)` from Lua, updates entity-collision lane, and
   * returns the projectile Lua object.
   */
  int cfunc_ProjectileSetCollideEntityL(
    LuaPlus::LuaState* const state
  )
  {
    if (!state || !state->m_state) {
      return 0;
    }

    moho::SCR_ExpectExactArgs(state, 2, kSetCollideEntityHelpText);

    LuaPlus::LuaObject projectileObject(LuaPlus::LuaStackObject(state, 1));
    Projectile* const projectile = SCR_FromLua_Projectile(projectileObject, state);
    LuaPlus::LuaStackObject enabledArg(state, 2);
    (void)SetProjectileCollideEntity(projectile, enabledArg.GetBoolean());
    projectile->mLuaObj.PushStack(state);
    return 1;
  }

  /**
   * Unwraps Lua callback context and forwards to
   * `cfunc_ProjectileSetCollideEntityL`.
   */
  int cfunc_ProjectileSetCollideEntity(
    lua_State* const luaContext
  )
  {
    return cfunc_ProjectileSetCollideEntityL(ResolveBindingState(luaContext));
  }

  /**
   * Publishes `Projectile:SetCollideEntity(onoff)` Lua binder definition in the
   * `sim` init-form set.
   */
  CScrLuaInitForm* func_ProjectileSetCollideEntity_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      "SetCollideEntity",
      &moho::cfunc_ProjectileSetCollideEntity,
      &CScrLuaMetatableFactory<Projectile>::Instance(),
      "Projectile",
      kSetCollideEntityHelpText
    );
    return &binder;
  }

  /**
   * Reads `(projectile, enabled)` from Lua, updates stay-underwater flag, and
   * returns the projectile Lua object.
   */
  int cfunc_ProjectileStayUnderwaterL(
    LuaPlus::LuaState* const state
  )
  {
    if (!state || !state->m_state) {
      return 0;
    }

    moho::SCR_ExpectExactArgs(state, 2, kStayUnderwaterHelpText);

    LuaPlus::LuaObject projectileObject(LuaPlus::LuaStackObject(state, 1));
    Projectile* const projectile = SCR_FromLua_Projectile(projectileObject, state);
    LuaPlus::LuaStackObject enabledArg(state, 2);
    (void)SetProjectileStayUnderwater(projectile, enabledArg.GetBoolean());
    projectile->mLuaObj.PushStack(state);
    return 1;
  }

  /**
   * Unwraps Lua callback context and forwards to
   * `cfunc_ProjectileStayUnderwaterL`.
   */
  int cfunc_ProjectileStayUnderwater(
    lua_State* const luaContext
  )
  {
    return cfunc_ProjectileStayUnderwaterL(ResolveBindingState(luaContext));
  }

  /**
   * Publishes `Projectile:StayUnderwater(onoff)` Lua binder definition in the
   * `sim` init-form set.
   */
  CScrLuaInitForm* func_ProjectileStayUnderwater_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      "StayUnderwater",
      &moho::cfunc_ProjectileStayUnderwater,
      &CScrLuaMetatableFactory<Projectile>::Instance(),
      "Projectile",
      kStayUnderwaterHelpText
    );
    return &binder;
  }

  /**
   * Reads `(projectile, enabled)` from Lua, updates target-tracking flag, and
   * returns the projectile Lua object.
   */
  int cfunc_ProjectileTrackTargetL(
    LuaPlus::LuaState* const state
  )
  {
    if (!state || !state->m_state) {
      return 0;
    }

    moho::SCR_ExpectExactArgs(state, 2, kTrackTargetHelpText);

    LuaPlus::LuaObject projectileObject(LuaPlus::LuaStackObject(state, 1));
    Projectile* const projectile = SCR_FromLua_Projectile(projectileObject, state);
    LuaPlus::LuaStackObject enabledArg(state, 2);
    (void)SetProjectileTrackTarget(projectile, enabledArg.GetBoolean());
    projectile->mLuaObj.PushStack(state);
    return 1;
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_ProjectileTrackTargetL`.
   */
  int cfunc_ProjectileTrackTarget(
    lua_State* const luaContext
  )
  {
    return cfunc_ProjectileTrackTargetL(ResolveBindingState(luaContext));
  }

  /**
   * Publishes `Projectile:TrackTarget(onoff)` Lua binder definition in the
   * `sim` init-form set.
   */
  CScrLuaInitForm* func_ProjectileTrackTarget_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      "TrackTarget",
      &moho::cfunc_ProjectileTrackTarget,
      &CScrLuaMetatableFactory<Projectile>::Instance(),
      "Projectile",
      kTrackTargetHelpText
    );
    return &binder;
  }

  /**
   * Reads `(projectile, enabled)` from Lua and updates stay-upright flag.
   */
  int cfunc_ProjectileSetStayUprightL(
    LuaPlus::LuaState* const state
  )
  {
    if (!state || !state->m_state) {
      return 0;
    }

    moho::SCR_ExpectExactArgs(state, 2, kSetStayUprightHelpText);

    LuaPlus::LuaObject projectileObject(LuaPlus::LuaStackObject(state, 1));
    Projectile* const projectile = SCR_FromLua_Projectile(projectileObject, state);
    LuaPlus::LuaStackObject enabledArg(state, 2);
    (void)SetProjectileStayUpright(projectile, enabledArg.GetBoolean());
    return 0;
  }

  /**
   * Unwraps Lua callback context and forwards to
   * `cfunc_ProjectileSetStayUprightL`.
   */
  int cfunc_ProjectileSetStayUpright(
    lua_State* const luaContext
  )
  {
    return cfunc_ProjectileSetStayUprightL(ResolveBindingState(luaContext));
  }

  /**
   * Publishes `Projectile:SetStayUpright(truefalse)` Lua binder definition in
   * the `sim` init-form set.
   */
  CScrLuaInitForm* func_ProjectileSetStayUpright_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      "SetStayUpright",
      &moho::cfunc_ProjectileSetStayUpright,
      &CScrLuaMetatableFactory<Projectile>::Instance(),
      "Projectile",
      kSetStayUprightHelpText
    );
    return &binder;
  }

  /**
   * Reads `(projectile, enabled)` from Lua and updates velocity-align flag.
   */
  int cfunc_ProjectileSetVelocityAlignL(
    LuaPlus::LuaState* const state
  )
  {
    if (!state || !state->m_state) {
      return 0;
    }

    moho::SCR_ExpectExactArgs(state, 2, kSetVelocityAlignHelpText);

    LuaPlus::LuaObject projectileObject(LuaPlus::LuaStackObject(state, 1));
    Projectile* const projectile = SCR_FromLua_Projectile(projectileObject, state);
    LuaPlus::LuaStackObject enabledArg(state, 2);
    (void)SetProjectileVelocityAlign(projectile, enabledArg.GetBoolean());
    return 0;
  }

  /**
   * Unwraps Lua callback context and forwards to
   * `cfunc_ProjectileSetVelocityAlignL`.
   */
  int cfunc_ProjectileSetVelocityAlign(
    lua_State* const luaContext
  )
  {
    return cfunc_ProjectileSetVelocityAlignL(ResolveBindingState(luaContext));
  }

  /**
   * Publishes `Projectile:SetVelocityAlign(truefalse)` Lua binder definition in
   * the `sim` init-form set.
   */
  CScrLuaInitForm* func_ProjectileSetVelocityAlign_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      "SetVelocityAlign",
      &moho::cfunc_ProjectileSetVelocityAlign,
      &CScrLuaMetatableFactory<Projectile>::Instance(),
      "Projectile",
      kSetVelocityAlignHelpText
    );
    return &binder;
  }

  /**
   * Reads `(projectile, blueprintId)`, creates one child projectile from the
   * source projectile launch profile, and returns the created Lua projectile.
   */
  int cfunc_ProjectileCreateChildProjectileL(
    LuaPlus::LuaState* const state
  )
  {
    if (!state || !state->m_state) {
      return 0;
    }

    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 2, kCreateChildProjectileHelpText);

    LuaPlus::LuaObject projectileObject(LuaPlus::LuaStackObject(state, 1));
    Projectile* const sourceProjectile = SCR_FromLua_Projectile(projectileObject, state);

    LuaPlus::LuaStackObject blueprintArg(state, 2);
    const char* blueprintText = lua_tostring(rawState, 2);
    if (!blueprintText) {
      LuaPlus::LuaStackObject::TypeError(&blueprintArg, "string");
      blueprintText = "";
    }

    // STR_InitFilename + GetProjectileBlueprint, remembered per name (sim_BlueprintNameCache).
    Sim* const sim = sourceProjectile ? sourceProjectile->SimulationRef : nullptr;
    RProjectileBlueprint* const blueprint =
      (sim && sim->mRules) ? RULE_FindProjectileBlueprintByName(sim->mRules, blueprintText) : nullptr;
    if (!blueprint) {
      LuaPlus::LuaState::Error(state, kMissingProjectileBlueprintError, blueprintText);
      lua_pushnil(rawState);
      (void)lua_gettop(rawState);
      return 1;
    }

    fa::string copiedDamageTypeName{};
    (void)CopyProjectileDamageTypeName(sourceProjectile, &copiedDamageTypeName);

    Projectile* const childProjectile = PROJ_Create(
      sim,
      blueprint,
      sourceProjectile->GetArmyOwner(),
      sourceProjectile,
      sourceProjectile->GetCurrentTransform(),
      sourceProjectile->mDamage,
      sourceProjectile->mDamageRadius,
      copiedDamageTypeName,
      sourceProjectile->mTargetPosData,
      true
    );
    childProjectile->mLuaObj.PushStack(state);
    return 1;
  }

  /**
   * Unwraps Lua callback context and forwards to
   * `cfunc_ProjectileCreateChildProjectileL`.
   */
  int cfunc_ProjectileCreateChildProjectile(
    lua_State* const luaContext
  )
  {
    return cfunc_ProjectileCreateChildProjectileL(ResolveBindingState(luaContext));
  }

  /**
   * Publishes `Projectile:CreateChildProjectile(blueprint)` Lua binder
   * definition in the `sim` init-form set.
   */
  CScrLuaInitForm* func_ProjectileCreateChildProjectile_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      "CreateChildProjectile",
      &moho::cfunc_ProjectileCreateChildProjectile,
      &CScrLuaMetatableFactory<Projectile>::Instance(),
      "Projectile",
      kCreateChildProjectileHelpText
    );
    return &binder;
  }

  /**
   * Unwraps Lua callback context and forwards to
   * `cfunc_ProjectileSetVelocityRandomUpVectorL`.
   */
  int cfunc_ProjectileSetVelocityRandomUpVector(
    lua_State* const luaContext
  )
  {
    return cfunc_ProjectileSetVelocityRandomUpVectorL(ResolveBindingState(luaContext));
  }

  /**
   * Reads one projectile arg and replaces projectile velocity with a random
   * upward-direction vector scaled to projectile blueprint max speed.
   */
  int cfunc_ProjectileSetVelocityRandomUpVectorL(
    LuaPlus::LuaState* const state
  )
  {
    if (!state || !state->m_state) {
      return 0;
    }

    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 1, kSetVelocityRandomUpVectorHelpText);

    Sim* const sim = lua_getglobaluserdata(rawState);
    CRandomStream* const random = (sim != nullptr) ? sim->mRngState : nullptr;
    if (random == nullptr) {
      return 0;
    }

    // Each lane is `fild` word (+2^32) times a float scale under 24-bit x87
    // precision -- 2^-32 for x/z, and 0.95 * 2^-32 plus 0.05 for y.
    constexpr float kInvTwoTo32 = 2.3283064365386963e-10f;
    constexpr float kUpScale = 2.2118911e-10f;
    constexpr float kUpBias = 0.05f;
    moho::math::Vector3f randomDirection{};
    randomDirection.x = fa::MulTwisterWord(kInvTwoTo32, random->twister.NextUInt32());
    randomDirection.y = fa::MulTwisterWord(kUpScale, random->twister.NextUInt32()) + kUpBias;
    randomDirection.z = fa::MulTwisterWord(kInvTwoTo32, random->twister.NextUInt32());

    LuaPlus::LuaObject projectileObject(LuaPlus::LuaStackObject(state, 1));
    Projectile* const projectile = SCR_FromLua_Projectile(projectileObject, state);

    (void)VecSetLength(&randomDirection, ReadProjectileRandomUpSpeed(*projectile));
    projectile->mVelocity = randomDirection;
    return 0;
  }

  /**
   * Publishes `Projectile:SetVelocityRandomUpVector(self)` Lua binder
   * definition in the `sim` init-form set.
   */
  CScrLuaInitForm* func_ProjectileSetVelocityRandomUpVector_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      "SetVelocityRandomUpVector",
      &moho::cfunc_ProjectileSetVelocityRandomUpVector,
      &CScrLuaMetatableFactory<Projectile>::Instance(),
      "Projectile",
      kSetVelocityRandomUpVectorHelpText
    );
    return &binder;
  }

  /**
   * Reads `(projectile, value)` from Lua and updates projectile zig-zag
   * amplitude lane.
   */
  int cfunc_ProjectileChangeMaxZigZagL(
    LuaPlus::LuaState* const state
  )
  {
    if (!state || !state->m_state) {
      return 0;
    }

    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 2, kChangeMaxZigZagHelpText);

    LuaPlus::LuaObject projectileObject(LuaPlus::LuaStackObject(state, 1));
    Projectile* const projectile = SCR_FromLua_Projectile(projectileObject, state);

    LuaPlus::LuaStackObject maxZigZagArg(state, 2);
    if (lua_type(rawState, 2) != LUA_TNUMBER) {
      LuaPlus::LuaStackObject::TypeError(&maxZigZagArg, "number");
    }
    const float maxZigZag = static_cast<float>(lua_tonumber(rawState, 2));
    RequireFinite(state, kChangeMaxZigZagHelpText, {maxZigZag, 0.0f, 0.0f});
    projectile->mAttributes.mMaxZigZag = maxZigZag;
    return 0;
  }

  /**
   * Unwraps Lua callback context and forwards to
   * `cfunc_ProjectileChangeMaxZigZagL`.
   */
  int cfunc_ProjectileChangeMaxZigZag(
    lua_State* const luaContext
  )
  {
    return cfunc_ProjectileChangeMaxZigZagL(ResolveBindingState(luaContext));
  }

  /**
   * Publishes `Projectile:ChangeMaxZigZag(value)` Lua binder definition in the
   * `sim` init-form set.
   */
  CScrLuaInitForm* func_ProjectileChangeMaxZigZag_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      "ChangeMaxZigZag",
      &moho::cfunc_ProjectileChangeMaxZigZag,
      &CScrLuaMetatableFactory<Projectile>::Instance(),
      "Projectile",
      kChangeMaxZigZagHelpText
    );
    return &binder;
  }

  /**
   * Reads `(projectile, value)` from Lua and updates projectile zig-zag
   * frequency lane.
   */
  int cfunc_ProjectileChangeZigZagFrequencyL(
    LuaPlus::LuaState* const state
  )
  {
    if (!state || !state->m_state) {
      return 0;
    }

    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 2, kChangeZigZagFrequencyHelpText);

    LuaPlus::LuaObject projectileObject(LuaPlus::LuaStackObject(state, 1));
    Projectile* const projectile = SCR_FromLua_Projectile(projectileObject, state);

    LuaPlus::LuaStackObject zigZagFrequencyArg(state, 2);
    if (lua_type(rawState, 2) != LUA_TNUMBER) {
      LuaPlus::LuaStackObject::TypeError(&zigZagFrequencyArg, "number");
    }
    const float zigZagFrequency = static_cast<float>(lua_tonumber(rawState, 2));
    RequireFinite(state, kChangeZigZagFrequencyHelpText, {zigZagFrequency, 0.0f, 0.0f});
    projectile->mAttributes.mZigZagFrequency = zigZagFrequency;
    return 0;
  }

  /**
   * Unwraps Lua callback context and forwards to
   * `cfunc_ProjectileChangeZigZagFrequencyL`.
   */
  int cfunc_ProjectileChangeZigZagFrequency(
    lua_State* const luaContext
  )
  {
    return cfunc_ProjectileChangeZigZagFrequencyL(ResolveBindingState(luaContext));
  }

  /**
   * Publishes `Projectile:ChangeZigZagFrequency(value)` Lua binder definition
   * in the `sim` init-form set.
   */
  CScrLuaInitForm* func_ProjectileChangeZigZagFrequency_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      "ChangeZigZagFrequency",
      &moho::cfunc_ProjectileChangeZigZagFrequency,
      &CScrLuaMetatableFactory<Projectile>::Instance(),
      "Projectile",
      kChangeZigZagFrequencyHelpText
    );
    return &binder;
  }

  /**
   * Reads `(projectile, value)` from Lua and updates projectile detonate-above
   * height lane.
   */
  int cfunc_ProjectileChangeDetonateAboveHeightL(
    LuaPlus::LuaState* const state
  )
  {
    if (!state || !state->m_state) {
      return 0;
    }

    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 2, kChangeDetonateAboveHeightHelpText);

    LuaPlus::LuaObject projectileObject(LuaPlus::LuaStackObject(state, 1));
    Projectile* const projectile = SCR_FromLua_Projectile(projectileObject, state);

    LuaPlus::LuaStackObject detonateAboveHeightArg(state, 2);
    if (lua_type(rawState, 2) != LUA_TNUMBER) {
      LuaPlus::LuaStackObject::TypeError(&detonateAboveHeightArg, "number");
    }
    projectile->mAttributes.mDetonateAboveHeight = static_cast<float>(lua_tonumber(rawState, 2));
    return 0;
  }

  /**
   * Unwraps Lua callback context and forwards to
   * `cfunc_ProjectileChangeDetonateAboveHeightL`.
   */
  int cfunc_ProjectileChangeDetonateAboveHeight(
    lua_State* const luaContext
  )
  {
    return cfunc_ProjectileChangeDetonateAboveHeightL(ResolveBindingState(luaContext));
  }

  /**
   * Publishes `Projectile:ChangeDetonateAboveHeight(value)` Lua binder
   * definition in the `sim` init-form set.
   */
  CScrLuaInitForm* func_ProjectileChangeDetonateAboveHeight_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      "ChangeDetonateAboveHeight",
      &moho::cfunc_ProjectileChangeDetonateAboveHeight,
      &CScrLuaMetatableFactory<Projectile>::Instance(),
      "Projectile",
      kChangeDetonateAboveHeightHelpText
    );
    return &binder;
  }

  /**
   * Reads `(projectile, value)` from Lua and updates projectile detonate-below
   * height lane.
   */
  int cfunc_ProjectileChangeDetonateBelowHeightL(
    LuaPlus::LuaState* const state
  )
  {
    if (!state || !state->m_state) {
      return 0;
    }

    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 2, kChangeDetonateBelowHeightHelpText);

    LuaPlus::LuaObject projectileObject(LuaPlus::LuaStackObject(state, 1));
    Projectile* const projectile = SCR_FromLua_Projectile(projectileObject, state);

    LuaPlus::LuaStackObject detonateBelowHeightArg(state, 2);
    if (lua_type(rawState, 2) != LUA_TNUMBER) {
      LuaPlus::LuaStackObject::TypeError(&detonateBelowHeightArg, "number");
    }
    projectile->mAttributes.mDetonateBelowHeight = static_cast<float>(lua_tonumber(rawState, 2));
    return 0;
  }

  /**
   * Unwraps Lua callback context and forwards to
   * `cfunc_ProjectileChangeDetonateBelowHeightL`.
   */
  int cfunc_ProjectileChangeDetonateBelowHeight(
    lua_State* const luaContext
  )
  {
    return cfunc_ProjectileChangeDetonateBelowHeightL(ResolveBindingState(luaContext));
  }

  /**
   * Publishes `Projectile:ChangeDetonateBelowHeight(value)` Lua binder
   * definition in the `sim` init-form set.
   */
  CScrLuaInitForm* func_ProjectileChangeDetonateBelowHeight_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      "ChangeDetonateBelowHeight",
      &moho::cfunc_ProjectileChangeDetonateBelowHeight,
      &CScrLuaMetatableFactory<Projectile>::Instance(),
      "Projectile",
      kChangeDetonateBelowHeightHelpText
    );
    return &binder;
  }

  EProjectileImpactEventTypeInfo::EProjectileImpactEventTypeInfo()
  {
    scfa::PreRegisterRType(typeid(EProjectileImpactEvent), this);
  }

  EProjectileImpactEventTypeInfo::~EProjectileImpactEventTypeInfo() = default;

  const char* EProjectileImpactEventTypeInfo::GetName() const
  {
    return "EProjectileImpactEvent";
  }

  void EProjectileImpactEventTypeInfo::Init()
  {
    size_ = sizeof(EProjectileImpactEvent);
    scfa::RType::Init();
    Finish();
  }

  /**
   * Initializes projectile zig-zag/detonation override lanes to unset
   * sentinel values and clears blueprint pointer ownership.
   */
  CProjectileAttributes::CProjectileAttributes() noexcept
    : mBlueprint(nullptr)
    , mMaxZigZag(-1.0f)
    , mZigZagFrequency(-1.0f)
    , mDetonateAboveHeight(-1.0f)
    , mDetonateBelowHeight(-1.0f)
  {}

  /**
   * Initializes one projectile-attributes payload from a blueprint pointer
   * while keeping zig-zag/detonation override lanes unset.
   */
  CProjectileAttributes::CProjectileAttributes(
    RProjectileBlueprint* const blueprint
  ) noexcept
    : CProjectileAttributes()
  {
    mBlueprint = blueprint;
  }

  /**
   * Preregisters `CProjectileAttributes` reflection metadata at startup.
   */
  CProjectileAttributesTypeInfo::CProjectileAttributesTypeInfo()
    : scfa::RType()
  {
    scfa::PreRegisterRType(typeid(CProjectileAttributes), this);
  }

  /**
   * Clears reflected base/field vector lanes for one `CProjectileAttributesTypeInfo` instance while preserving outer
   * storage ownership.
   */
  void DestroyCProjectileAttributesTypeInfoBody(
    CProjectileAttributesTypeInfo* const typeInfo
  ) noexcept
  {
    scfa::ClearTypeLists(typeInfo);
  }

  CProjectileAttributesTypeInfo::~CProjectileAttributesTypeInfo()
  {
    DestroyCProjectileAttributesTypeInfoBody(this);
  }

  const char* CProjectileAttributesTypeInfo::GetName() const
  {
    return "CProjectileAttributes";
  }

  void CProjectileAttributesTypeInfo::Init()
  {
    size_ = sizeof(CProjectileAttributes);
    scfa::RType::Init();
    Finish();
  }

  void register_EProjectileImpactEventTypeInfo()
  {
    (void)ConstructEProjectileImpactEventTypeInfo();
  }

  void register_CProjectileAttributesTypeInfo()
  {
    (void)ConstructCProjectileAttributesTypeInfo();
  }

  void register_ManyToOneBroadcaster_EProjectileImpactEvent_TypeInfo()
  {
    (void)ConstructManyToOneBroadcasterProjectileImpactTypeInfo();
  }

  void register_ManyToOneListener_EProjectileImpactEvent_TypeInfo()
  {
    (void)ConstructManyToOneListenerProjectileImpactTypeInfo();
  }
} // namespace moho

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  register_EProjectileImpactEventTypeInfo_6d193a,
  moho::register_EProjectileImpactEventTypeInfo
)
SCFA_PREREGISTER_INIT(
  register_CProjectileAttributesTypeInfo_6d193a,
  moho::register_CProjectileAttributesTypeInfo
)
SCFA_PREREGISTER_INIT(
  register_ManyToOneBroadcaster_EProjectileImpactEvent_TypeInfo_6d193a,
  moho::register_ManyToOneBroadcaster_EProjectileImpactEvent_TypeInfo
)
SCFA_PREREGISTER_INIT(
  register_ManyToOneListener_EProjectileImpactEvent_TypeInfo_6d193a,
  moho::register_ManyToOneListener_EProjectileImpactEvent_TypeInfo
)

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
  struct ProjectileStartupRegistrationsLuaFuncDefBootstrap
  {
    ProjectileStartupRegistrationsLuaFuncDefBootstrap()
    {
      (void)::moho::func_ProjectileGetLauncher_LuaFuncDef();
      (void)::moho::func_ProjectileGetTrackingTarget_LuaFuncDef();
      (void)::moho::func_ProjectileGetCurrentTargetPosition_LuaFuncDef();
      (void)::moho::func_ProjectileSetNewTarget_LuaFuncDef();
      (void)::moho::func_ProjectileSetNewTargetGround_LuaFuncDef();
      (void)::moho::func_ProjectileGetMaxZigZag_LuaFuncDef();
      (void)::moho::func_ProjectileGetZigZagFrequency_LuaFuncDef();
      (void)::moho::func_ProjectileGetCurrentTargetPositionXYZ_LuaFuncDef();
      (void)::moho::func_ProjectileSetNewTargetGroundXYZ_LuaFuncDef();
      (void)::moho::func_ProjectileSetLifetime_LuaFuncDef();
      (void)::moho::func_ProjectileSetDamage_LuaFuncDef();
      (void)::moho::func_ProjectileSetMaxSpeed_LuaFuncDef();
      (void)::moho::func_ProjectileSetAcceleration_LuaFuncDef();
      (void)::moho::func_ProjectileSetBallisticAcceleration_LuaFuncDef();
      (void)::moho::func_ProjectileSetDestroyOnWater_LuaFuncDef();
      (void)::moho::func_ProjectileSetTurnRate_LuaFuncDef();
      (void)::moho::func_ProjectileGetCurrentSpeed_LuaFuncDef();
      (void)::moho::func_ProjectileGetVelocity_LuaFuncDef();
      (void)::moho::func_ProjectileSetVelocity_LuaFuncDef();
      (void)::moho::func_ProjectileSetScaleVelocity_LuaFuncDef();
      (void)::moho::func_ProjectileSetLocalAngularVelocity_LuaFuncDef();
      (void)::moho::func_ProjectileSetCollision_LuaFuncDef();
      (void)::moho::func_ProjectileSetCollideSurface_LuaFuncDef();
      (void)::moho::func_ProjectileSetCollideEntity_LuaFuncDef();
      (void)::moho::func_ProjectileStayUnderwater_LuaFuncDef();
      (void)::moho::func_ProjectileTrackTarget_LuaFuncDef();
      (void)::moho::func_ProjectileSetStayUpright_LuaFuncDef();
      (void)::moho::func_ProjectileSetVelocityAlign_LuaFuncDef();
      (void)::moho::func_ProjectileCreateChildProjectile_LuaFuncDef();
      (void)::moho::func_ProjectileSetVelocityRandomUpVector_LuaFuncDef();
      (void)::moho::func_ProjectileChangeMaxZigZag_LuaFuncDef();
      (void)::moho::func_ProjectileChangeZigZagFrequency_LuaFuncDef();
      (void)::moho::func_ProjectileChangeDetonateAboveHeight_LuaFuncDef();
      (void)::moho::func_ProjectileChangeDetonateBelowHeight_LuaFuncDef();
    }
  };

  const ProjectileStartupRegistrationsLuaFuncDefBootstrap gProjectileStartupRegistrationsLuaFuncDefBootstrap{};
} // namespace

namespace scfa
{
  /**
   * The `serLoadFunc_` lane `RManyToOneBroadcasterProjectileImpactTypeInfo::Init` binds. Reads the archive's
   * tracked pointer back as a `ManyToOneListener<EProjectileImpactEvent>` and hands it to the broadcaster.
   */
  void LoadAndBroadcastManyToOneListenerEProjectileImpactEvent(
    ReadArchive* const archive,
    void* objectPtr,
    const int version,
    RRef* const ownerRef
  )
  {
    auto* const broadcaster = static_cast<moho::ManyToOneBroadcaster<moho::EProjectileImpactEvent>*>(objectPtr);
    (void)version;

    moho::ManyToOneListener<moho::EProjectileImpactEvent>* listener = nullptr;
    (void)archive->ReadPointer(&listener, ownerRef);
    broadcaster->SetListener(listener);
  }
} // namespace scfa

namespace moho
{
  void CProjectileAttributes::MemberDeserialize(
    scfa::ReadArchive* const archive,
    const int,
    const scfa::RRef& ownerRef
  )
  {
    mBlueprint = ReadProjectileBlueprintPointer(archive, ownerRef);
    archive->ReadFloat(&mMaxZigZag);
    archive->ReadFloat(&mZigZagFrequency);
    archive->ReadFloat(&mDetonateAboveHeight);
    archive->ReadFloat(&mDetonateBelowHeight);
  }

  void CProjectileAttributes::MemberSerialize(
    scfa::WriteArchive* const archive,
    const int,
    const scfa::RRef& ownerRef
  ) const
  {
    scfa::RRef blueprintRef = MakeProjectileBlueprintRef(mBlueprint);
    scfa::WriteRawPointer(archive, blueprintRef, scfa::TrackedPointerState::Unowned, ownerRef);
    archive->WriteFloat(mMaxZigZag);
    archive->WriteFloat(mZigZagFrequency);
    archive->WriteFloat(mDetonateAboveHeight);
    archive->WriteFloat(mDetonateBelowHeight);
  }
} // namespace moho

namespace moho
{
  struct CProjectileAttributesSerializer : scfa::SerSaveLoadHelper<CProjectileAttributes>
  {};
} // namespace moho

namespace
{
  moho::CProjectileAttributesSerializer gCProjectileAttributesSerializer;
} // namespace

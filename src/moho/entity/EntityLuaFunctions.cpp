// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/entity/EntityPrivate.h"
#include "legacy/math/X87Math.h"
#include "moho/lua/CScrLuaInitForm.h"
#include "moho/sim/FafGameVersion.h"
#include "platform/NanSign.h"

namespace
{
  /**
   * _c_CreateEntity global Lua factory.
   */
  constexpr const char* kCreateEntityName = "_c_CreateEntity";
  constexpr const char* kCreateEntityHelpText = "_c_CreateEntity(spec)";
} // namespace

namespace
{
  using moho::CArmyStatItem;
  using moho::CArmyStats;
  using moho::StatItem;

  constexpr const char* kEntityAttachBoneToHelpText = "Entity:AttachBoneTo(selfbone, entity, bone)";
  constexpr const char* kEntityAttachFailureError = "Could not attach entity %s to %s at bone %d";
  constexpr const char* kEntityCreateProjectileName = "CreateProjectile";
  constexpr const char* kEntityCreateProjectileAtBoneName = "CreateProjectileAtBone";
  constexpr const char* kGetBlueprintSimName = "GetBlueprint";
  constexpr const char* kEntityGetAIBrainName = "GetAIBrain";
  constexpr const char* kEntityGetBlueprintName = "GetBlueprint";
  constexpr const char* kEntityGetArmyName = "GetArmy";
  constexpr const char* kEntityGetBoneDirectionName = "GetBoneDirection";
  constexpr const char* kEntityIsValidBoneName = "IsValidBone";
  constexpr const char* kEntityGetBoneCountName = "GetBoneCount";
  constexpr const char* kEntityGetBoneNameName = "GetBoneName";
  constexpr const char* kEntityRequestRefreshUIName = "RequestRefreshUI";
  constexpr const char* kEntityAttachBoneToName = "AttachBoneTo";
  constexpr const char* kEntitySetParentOffsetName = "SetParentOffset";
  constexpr const char* kEntityDetachFromName = "DetachFrom";
  constexpr const char* kEntityGetParentName = "GetParent";
  constexpr const char* kEntityGetCollisionExtentsName = "GetCollisionExtents";
  constexpr const char* kEntityPlaySoundName = "PlaySound";
  constexpr const char* kEntitySetAmbientSoundName = "SetAmbientSound";
  constexpr const char* kEntityGetFractionCompleteName = "GetFractionComplete";
  constexpr const char* kEntityAdjustHealthName = "AdjustHealth";
  constexpr const char* kEntityGetHealthName = "GetHealth";
  constexpr const char* kEntityGetMaxHealthName = "GetMaxHealth";
  constexpr const char* kEntitySetHealthName = "SetHealth";
  constexpr const char* kEntitySetMaxHealthName = "SetMaxHealth";
  constexpr const char* kEntitySetVizToFocusPlayerName = "SetVizToFocusPlayer";
  constexpr const char* kEntitySetVizToEnemiesName = "SetVizToEnemies";
  constexpr const char* kEntitySetVizToAlliesName = "SetVizToAllies";
  constexpr const char* kEntitySetVizToNeutralsName = "SetVizToNeutrals";
  constexpr const char* kEntitySetCollisionShapeName = "SetCollisionShape";
  constexpr const char* kEntityAddLocalImpulseName = "AddLocalImpulse";
  constexpr const char* kEntityAddWorldImpulseName = "AddWorldImpulse";
  constexpr const char* kEntityReachedMaxShootersName = "ReachedMaxShooters";
  constexpr const char* kEntityGetOrientationName = "GetOrientation";
  constexpr const char* kEntityGetHeadingName = "GetHeading";
  constexpr const char* kEntitySetMeshName = "SetMesh";
  constexpr const char* kEntityGetScaleName = "GetScale";
  constexpr const char* kEntitySetScaleName = "SetScale";
  constexpr const char* kEntityAddManualScrollerName = "AddManualScroller";
  constexpr const char* kEntityAddThreadScrollerName = "AddThreadScroller";
  constexpr const char* kEntityAddPingPongScrollerName = "AddPingPongScroller";
  constexpr const char* kEntityRemoveScrollerName = "RemoveScroller";
  constexpr const char* kEntityDestroyName = "Destroy";
  constexpr const char* kEntityBeenDestroyedName = "BeenDestroyed";
  constexpr const char* kEntityKillName = "Kill";
  constexpr const char* kEntityPushOverName = "PushOver";
  constexpr const char* kEntityFallDownName = "FallDown";
  constexpr const char* kEntitySinkAwayName = "SinkAway";
  constexpr const char* kEntitySetCollisionShapeHelpText =
    "Entity:SetCollisionShape(['Box'|'Sphere'|'None'], centerX, Y, Z, size) -- size is radius for sphere, x,y,z extent "
    "for box";
  constexpr const char* kEntityAddLocalImpulseHelpText = "AddLocalImpulse(self, Ix, Iy, Iz, Px, Py, Pz)";
  constexpr const char* kEntityAddWorldImpulseHelpText = "AddWorldImpulse(self, Ix, Iy, Iz, Px, Py, Pz)";
  constexpr const char* kEntityReachedMaxShootersHelpText = "ReachedMaxShooters()";
  constexpr const char* kEntityGetOrientationHelpText = "Entity:GetOrientation()";
  constexpr const char* kEntityGetHeadingHelpText = "Entity:GetHeading()";
  constexpr const char* kEntitySetMeshHelpText = "Entity:SetMesh(meshBp, bool keepActor): Change mesh on the fly";
  constexpr const char* kEntityGetScaleHelpText =
    "Entity:GetScale() -> sx,sy,sz -- return current draw scale of this entity";
  constexpr const char* kEntitySetScaleHelpText = "Entity:SetScale(s) or Entity:SetScale(sx,sy,sz)";
  constexpr const char* kEntityAddManualScrollerHelpText = "Entity:AddManualScroller(scrollSpeed1, scrollSpeed2)";
  constexpr const char* kEntityAddThreadScrollerHelpText = "Entity:AddThreadScroller(sideDist, scrollMult)";
  constexpr const char* kEntityAddPingPongScrollerHelpText =
    "Entity:AddPingPongScroller(ping1, pingSpeed1, pong1, pongSpeed1, ping2, pingSpeed2, pong2, pongSpeed2)";
  constexpr const char* kEntityRemoveScrollerHelpText = "Entity:RemoveScroller()";
  constexpr const char* kEntityDestroyHelpText = "Entity:Destroy()";
  constexpr const char* kEntityBeenDestroyedHelpText = "Entity:BeenDestroyed()";
  constexpr const char* kEntityKillHelpText = "Entity:Kill(instigator,type,excessDamageRatio)";
  constexpr const char* kEntityPushOverHelpText = "Entity:PushOver(nx, ny, nz, depth)";
  constexpr const char* kEntityFallDownHelpText = "Entity:FallDown(dx,dy,dz,force) -- start falling down";
  constexpr const char* kEntitySinkAwayHelpText = "Entity:SinkAway(vy) -- sink into the ground";
  constexpr const char* kEntityGetEntityIdName = "GetEntityId";
  constexpr const char* kEntityDetachAllName = "DetachAll";
  constexpr const char* kEntitySetDrawScaleName = "SetDrawScale";
  constexpr const char* kEntityKillCounterStatName = "KILLS";
  constexpr const char* kEntityKillBenignCategoryName = "BENIGN";
  constexpr const char* kEntityRealtimeStatsPrefix = "RealTimeStats_";
  constexpr const char* kEntitySetVizToFocusPlayerHelpText = "SetVizToFocusPlayer(type)";
  constexpr const char* kEntitySetVizToEnemiesHelpText = "SetVizToEnemies(type)";
  constexpr const char* kEntitySetVizToAlliesHelpText = "SetVizToAllies(type)";
  constexpr const char* kEntitySetVizToNeutralsHelpText = "SetVizToNeutrals(type)";
  constexpr const char* kGetBlueprintSimHelpText = "blueprint = GetBlueprint(entity)";
  constexpr const char* kEntityGetAIBrainHelpText = "GetAIBrain(self)";
  constexpr const char* kEntityGetBlueprintHelpText = "blueprint = Entity:GetBlueprint()";
  constexpr const char* kEntityGetArmyHelpText = "GetArmy(self)";
  constexpr const char* kEntityGetBoneDirectionHelpText = "Entity:GetBoneDirection(bone_name)";
  constexpr const char* kEntityIsValidBoneHelpText = "Entity:IsValidBone(nameOrIndex,allowNil=false)";
  constexpr const char* kEntityGetBoneCountHelpText =
    "Entity:GetBoneCount() -- returns number of bones in this entity's skeleton";
  constexpr const char* kEntityGetBoneNameHelpText =
    "Entity:GetBoneName(i) -- return the name of the i'th bone of this entity (counting from 0)";
  constexpr const char* kEntityRequestRefreshUIHelpText = "Entity:RequestRefreshUI()";
  constexpr const char* kEntitySetParentOffsetHelpText = "Entity:SetParentOffset(vector)";
  constexpr const char* kEntityDetachFromHelpText = "Entity:DetachFrom([skipBallistic])";
  constexpr const char* kEntityGetParentHelpText = "Entity:GetParent()";
  constexpr const char* kEntityGetCollisionExtentsHelpText = "Entity:GetCollisionExtents()";
  constexpr const char* kEntityPlaySoundHelpText = "Entity:PlaySound(params)";
  constexpr const char* kEntitySetAmbientSoundHelpText = "Entity:SetAmbientSound(paramTableDetail,paramTableRumble)";
  constexpr const char* kEntityGetFractionCompleteHelpText = "Entity:GetFractionComplete()";
  constexpr const char* kEntityAdjustHealthHelpText = "Entity:AdjustHealth(instigator, delta)";
  constexpr const char* kEntityGetHealthHelpText = "Entity:GetHealth()";
  constexpr const char* kEntityGetMaxHealthHelpText = "Entity:GetMaxHealth()";
  constexpr const char* kEntitySetHealthHelpText = "Entity:SetHealth(instigator,health)";
  constexpr const char* kEntitySetMaxHealthHelpText = "Entity:SetMaxHealth(maxhealth)";
  constexpr const char* kEntityGetEntityIdHelpText = "Entity:GetEntityId()";
  constexpr const char* kEntityDetachAllHelpText = "Entity:DetachAll(bone,[skipBallistic])";
  constexpr const char* kEntitySetDrawScaleHelpText = "Entity:SetDrawScale(size): Change mesh scale on the fly";
  constexpr const char* kEntityCreateProjectileHelpText = "Entity:CreateProjectile(proj_bp, [ox, oy, oz], [dx, dy, dz]";
  constexpr const char* kEntityCreateProjectileAtBoneHelpText =
    "Entity:CreateProjectileAtBone(projectile_blueprint, bone)";
  constexpr const char* kEntityShakeCameraName = "ShakeCamera";
  constexpr const char* kEntityShakeCameraHelpText =
    "Entity:ShakeCamera(radius, max, min, duration)\n"
    "Shake the camera. This is a method of entities rather than a global function\n"
    "because it takes the position of the entity as the epicenter where it shakes more.\n"
    "\n"
    "    radius - distance from epicenter at which shaking falls off to 'min'\n"
    "    max - size of shaking in world units, when looking at epicenter\n"
    "    min - size of shaking in world units, when at 'radius' distance or farther\n"
    "    duration - length of time to shake for, in seconds";
  constexpr const char* kEntityLuaClassName = "Entity";

  [[nodiscard]] float ReadLuaNumberArgument(
    LuaPlus::LuaState* const state,
    const int stackIndex
  )
  {
    LuaPlus::LuaStackObject arg(state, stackIndex);
    if (lua_type(state->m_state, stackIndex) != LUA_TNUMBER) {
      arg.TypeError("number");
    }
    return static_cast<float>(lua_tonumber(state->m_state, stackIndex));
  }

  void AddStatCounter(
    StatItem* const statItem,
    const long delta
  ) noexcept
  {
    if (!statItem) {
      return;
    }
    statItem->AddPrimaryBits(static_cast<std::int32_t>(delta));
  }

  void AccumulateArmyRealtimeStat(
    CArmyImpl* const army,
    const fa::string& statPath,
    const long delta
  )
  {
    if (army == nullptr || statPath.empty()) {
      return;
    }

    CArmyStats* const armyStats = army->GetArmyStats();
    if (armyStats == nullptr) {
      return;
    }

    CArmyStatItem* const statItem = armyStats->TraverseTables(statPath.c_str(), true);
    if (statItem == nullptr) {
      return;
    }

    statItem->SynchronizeAsInt();
    AddStatCounter(statItem, delta);
  }

  void UpdateEntityKillRealtimeStats(
    Entity* const victim,
    Entity* const instigator
  )
  {
    if (victim == nullptr || instigator == nullptr) {
      return;
    }

    // Each lane is gated on that entity's own `RealtimeStatsEnabled` byte
    // before its ArmyRef.
    if (victim->IsRealtimeStatsEnabled() && victim->ArmyRef != nullptr) {
      fa::string statPath = fa::string(kEntityRealtimeStatsPrefix) + victim->GetUniqueName();
      statPath += scfa::STR_Printf("_KilledBy_Army%d_", instigator->GetArmyIndex());
      statPath += ResolveEntityBlueprintId(instigator);
      AccumulateArmyRealtimeStat(victim->ArmyRef, statPath, 1L);
    }

    if (instigator->IsRealtimeStatsEnabled() && instigator->ArmyRef != nullptr) {
      fa::string statPath = fa::string(kEntityRealtimeStatsPrefix) + instigator->GetUniqueName();
      statPath += scfa::STR_Printf("_Kills_Army%d_", victim->GetArmyIndex());
      statPath += ResolveEntityBlueprintId(victim);
      AccumulateArmyRealtimeStat(instigator->ArmyRef, statPath, 1L);
    }
  }

  /**
   * Samples one randomized projectile spawn offset from blueprint position lanes
   * using symmetric per-axis spread ranges.
   */
  [[nodiscard]] moho::math::Vector3f SampleProjectileSpawnOffset(
    moho::CRandomStream& random,
    const moho::RProjectileBlueprint& blueprint
  ) noexcept
  {
    const auto sampleAxis = [&random](const float base, const float range) noexcept -> float {
      return random.FRand(platform::Minus(range), range) + base;
    };

    moho::math::Vector3f out{};
    out.x = sampleAxis(blueprint.Physics.PositionX, blueprint.Physics.PositionXRange);
    out.y = sampleAxis(blueprint.Physics.PositionY, blueprint.Physics.PositionYRange);
    out.z = sampleAxis(blueprint.Physics.PositionZ, blueprint.Physics.PositionZRange);
    return out;
  }

  /**
   * Inlined in `cfunc_EntitySetCollisionShapeL`.
   */
  [[nodiscard]] bool TryParseCollisionShapeName(
    const char* const shapeName,
    moho::ECollisionShape* const outShape
  )
  {
    static scfa::RType* sCollisionShapeType = nullptr;
    if (sCollisionShapeType == nullptr) {
      sCollisionShapeType = scfa::LookupRType(typeid(moho::ECollisionShape));
    }

    int shapeValue = static_cast<int>(*outShape);
    const bool found = sCollisionShapeType->IsEnumType()->GetEnumValue(shapeName, &shapeValue);
    *outShape = static_cast<moho::ECollisionShape>(shapeValue);
    return found;
  }

  [[nodiscard]] moho::math::Box3f BuildAxisAlignedCollisionBox(
    const moho::math::Vector3f& center,
    const moho::math::Vector3f& extents
  ) noexcept
  {
    moho::math::Box3f localBox{};
    localBox.Center[0] = center.x;
    localBox.Center[1] = center.y;
    localBox.Center[2] = center.z;

    localBox.Axis[0][0] = 1.0f;
    localBox.Axis[0][1] = 0.0f;
    localBox.Axis[0][2] = 0.0f;
    localBox.Axis[1][0] = 0.0f;
    localBox.Axis[1][1] = 1.0f;
    localBox.Axis[1][2] = 0.0f;
    localBox.Axis[2][0] = 0.0f;
    localBox.Axis[2][1] = 0.0f;
    localBox.Axis[2][2] = 1.0f;

    localBox.Extent[0] = extents.x;
    localBox.Extent[1] = extents.y;
    localBox.Extent[2] = extents.z;
    return localBox;
  }

  [[nodiscard]] moho::math::Vector3f BuildRandomProjectileOffset(
    moho::CRandomStream* const random,
    const moho::RProjectileBlueprint& blueprint
  ) noexcept
  {
    if (random == nullptr) {
      return moho::math::Vector3f{
        blueprint.Physics.PositionX, blueprint.Physics.PositionY, blueprint.Physics.PositionZ
      };
    }

    return SampleProjectileSpawnOffset(*random, blueprint);
  }

  /**
   * Inlined in `cfunc_EntityCreateProjectileAtBoneL`. Returns the bone's local +Z axis rotated by `orient_` (w,x,y,z) -
   * (y*y + x*x) * 2
   */
  [[nodiscard]] moho::math::Vector3f ResolveBoneForwardVector(
    const moho::VTransform& transform
  ) noexcept
  {
    const float qw = transform.orient_.w;
    const float qx = transform.orient_.x;
    const float qy = transform.orient_.y;
    const float qz = transform.orient_.z;
    return moho::math::Vector3f{
      ((qz * qx) + (qy * qw)) * 2.0f,
      ((qz * qy) - (qx * qw)) * 2.0f,
      1.0f - (((qy * qy) + (qx * qx)) * 2.0f),
    };
  }

  [[nodiscard]] moho::CAiTarget MakeDefaultProjectileTarget() noexcept
  {
    moho::CAiTarget target{};
    target.targetType = moho::EAiTargetType::AITARGET_None;
    target.targetEntity = moho::WeakPtr<moho::Entity>{};
    target.position = moho::math::Vector3f{0.0f, 0.0f, 0.0f};
    target.targetPoint = -1;
    target.targetIsMobile = false;
    return target;
  }

  /**
   * Appends one camera-shake request to the sim sync camera-shake queue.
   */
  void func_ShakeCamera(
    fa::vector<moho::SCamShakeParams>& shakeQueue,
    const moho::SCamShakeParams& request
  )
  {
    shakeQueue.push_back(request);
  }

  [[nodiscard]] scfa::RRef MakeVisibilityModeRef(
    moho::EVisibilityMode* const visibilityMode
  )
  {
    scfa::RRef enumRef{};
    if (visibilityMode == nullptr) {
      return enumRef;
    }

    static scfa::RType* sVisibilityModeType = nullptr;
    if (sVisibilityModeType == nullptr) {
      sVisibilityModeType = scfa::LookupRType(typeid(moho::EVisibilityMode));
    }

    enumRef.mObj = visibilityMode;
    enumRef.mType = sVisibilityModeType;
    return enumRef;
  }

  struct EntityVisibilityArgs
  {
    moho::Entity* entity;
    moho::EVisibilityMode mode;
  };

  [[nodiscard]] EntityVisibilityArgs DecodeEntityVisibilityArgs(
    LuaPlus::LuaState* const state,
    const char* const helpText
  )
  {
    EntityVisibilityArgs args{};
    args.entity = nullptr;
    args.mode = moho::VIZMODE_Always;

    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 2, helpText);

    const LuaPlus::LuaObject entityObject(LuaPlus::LuaStackObject(state, 1));
    args.entity = moho::SCR_FromLua_Entity(entityObject, state);

    scfa::RRef enumRef = MakeVisibilityModeRef(&args.mode);
    const LuaPlus::LuaStackObject modeArg(state, 2);
    const char* const modeName = lua_tostring(rawState, 2);
    if (modeName == nullptr) {
      modeArg.TypeError("string");
    }
    moho::SCR_GetEnum(state, modeName, enumRef);
    return args;
  }

  struct EntityDetachAllArgs
  {
    moho::Entity* entity;
    std::int32_t parentBoneIndex;
    bool skipBallistic;
  };

  [[nodiscard]] EntityDetachAllArgs DecodeEntityDetachAllArgs(
    LuaPlus::LuaState* const state
  )
  {
    EntityDetachAllArgs args{};
    args.entity = nullptr;
    args.parentBoneIndex = -1;
    args.skipBallistic = false;

    lua_State* const rawState = state->m_state;
    const int argumentCount = lua_gettop(rawState);
    if (argumentCount < 2 || argumentCount > 3) {
      LuaPlus::LuaState::Error(
        state, "%s\n  accepts %d to %d arguments, but received %d", kEntityDetachAllHelpText, 2, 3, argumentCount
      );
    }

    lua_settop(rawState, 3);

    const LuaPlus::LuaObject entityObject(LuaPlus::LuaStackObject(state, 1));
    args.entity = moho::SCR_FromLua_Entity(entityObject, state);

    LuaPlus::LuaStackObject parentBoneArg(state, 2);
    args.parentBoneIndex = moho::ENTSCR_ResolveBoneIndex(args.entity, parentBoneArg, false);

    if (lua_type(rawState, 3) != LUA_TNIL) {
      args.skipBallistic = LuaPlus::LuaStackObject(state, 3).GetBoolean();
    }

    return args;
  }

  [[nodiscard]] LuaPlus::LuaObject GetBlueprintLuaObject(
    const moho::REntityBlueprint* const blueprint,
    LuaPlus::LuaState* const state
  )
  {
    if (blueprint == nullptr) {
      return {};
    }

    return blueprint->GetLuaBlueprint(state);
  }

  [[nodiscard]] const char* ResolveEntityBlueprintName(
    const moho::Entity* entity
  ) noexcept
  {
    if (!entity || !entity->BluePrint) {
      return "";
    }

    const moho::REntityBlueprint* const blueprint = entity->BluePrint;
    if (!blueprint->mDescription.empty()) {
      return blueprint->mDescription.c_str();
    }
    if (!blueprint->mBlueprintId.empty()) {
      return blueprint->mBlueprintId.c_str();
    }
    return "";
  }
} // namespace

namespace moho
{

  /**
   * Unwraps Lua callback context and forwards to `cfunc_EntityCreateProjectileL`.
   */
  int cfunc_EntityCreateProjectile(
    lua_State* const luaContext
  )
  {
    return cfunc_EntityCreateProjectileL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Publishes the `Entity:CreateProjectile(proj_bp, [ox,oy,oz], [dx,dy,dz])`
   * Lua binder.
   */
  CScrLuaInitForm* func_EntityCreateProjectile_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kEntityCreateProjectileName,
      &cfunc_EntityCreateProjectile,
      &CScrLuaMetatableFactory<Entity>::Instance(),
      kEntityLuaClassName,
      kEntityCreateProjectileHelpText
    );
    return &binder;
  }

  /**
   * Spawns one projectile from `(entity, projectileBlueprint[, offset][,dir])`
   * and returns the spawned projectile Lua object.
   */
  int cfunc_EntityCreateProjectileL(
    LuaPlus::LuaState* const state
  )
  {
    if (!state || !state->m_state) {
      return 0;
    }

    lua_State* const rawState = state->m_state;
    lua_settop(rawState, 8);

    Sim* const sim = lua_getglobaluserdata(rawState);

    const LuaPlus::LuaObject entityObject(LuaPlus::LuaStackObject(state, 1));
    Entity* const entity = SCR_FromLua_Entity(entityObject, state);

    LuaPlus::LuaStackObject blueprintArg(state, 2);
    const char* projectileBlueprintName = lua_tostring(rawState, 2);
    if (!projectileBlueprintName) {
      blueprintArg.TypeError("string");
      projectileBlueprintName = "";
    }

    // STR_InitFilename + GetProjectileBlueprint, remembered per name (sim_BlueprintNameCache).
    RProjectileBlueprint* const projectileBlueprint =
      (sim && sim->mRules) ? RULE_FindProjectileBlueprintByName(sim->mRules, projectileBlueprintName) : nullptr;
    if (!projectileBlueprint) {
      LuaPlus::LuaState::Error(state, "CreateProjectile: Unknown blueprint %s", projectileBlueprintName);
    }

    moho::math::Vector3f launchOffset{};
    if (lua_type(rawState, 3) != LUA_TNIL) {
      LuaPlus::LuaStackObject offsetXArg(state, 3);
      if (lua_type(rawState, 3) != LUA_TNUMBER) {
        offsetXArg.TypeError("number");
      }
      launchOffset.x = static_cast<float>(lua_tonumber(rawState, 3));

      LuaPlus::LuaStackObject offsetYArg(state, 4);
      if (lua_type(rawState, 4) != LUA_TNUMBER) {
        offsetYArg.TypeError("number");
      }
      launchOffset.y = static_cast<float>(lua_tonumber(rawState, 4));

      LuaPlus::LuaStackObject offsetZArg(state, 5);
      if (lua_type(rawState, 5) != LUA_TNUMBER) {
        offsetZArg.TypeError("number");
      }
      launchOffset.z = static_cast<float>(lua_tonumber(rawState, 5));
    } else {
      launchOffset = BuildRandomProjectileOffset(sim ? sim->mRngState : nullptr, *projectileBlueprint);
    }

    moho::math::Vector3f launchDirection{};
    if (lua_type(rawState, 6) != LUA_TNIL) {
      LuaPlus::LuaStackObject dirXArg(state, 6);
      if (lua_type(rawState, 6) != LUA_TNUMBER) {
        dirXArg.TypeError("number");
      }
      launchDirection.x = static_cast<float>(lua_tonumber(rawState, 6));

      LuaPlus::LuaStackObject dirYArg(state, 7);
      if (lua_type(rawState, 7) != LUA_TNUMBER) {
        dirYArg.TypeError("number");
      }
      launchDirection.y = static_cast<float>(lua_tonumber(rawState, 7));

      LuaPlus::LuaStackObject dirZArg(state, 8);
      if (lua_type(rawState, 8) != LUA_TNUMBER) {
        dirZArg.TypeError("number");
      }
      launchDirection.z = static_cast<float>(lua_tonumber(rawState, 8));
    } else {
      (void)BuildRandomDirectionVector(sim->mRngState, &launchDirection, projectileBlueprint);
    }

    const VTransform sourceTransform = entity->GetBoneWorldTransform(-2);

    VTransform launchTransform{};
    launchTransform.orient_ = COORDS_Orient(launchDirection);
    launchTransform.pos_.x = sourceTransform.pos_.x + launchOffset.x;
    launchTransform.pos_.y = sourceTransform.pos_.y + launchOffset.y;
    launchTransform.pos_.z = sourceTransform.pos_.z + launchOffset.z;

    const CAiTarget target = MakeDefaultProjectileTarget();
    const fa::string damageTypeName("Normal");

    Projectile* const projectile = PROJ_Create(
      sim, projectileBlueprint, entity->ArmyRef, entity, launchTransform, 0.0f, 0.0f, damageTypeName, target, true
    );
    projectile->mLuaObj.PushStack(state);
    return 1;
  }

  /**
   * Unwraps Lua callback context and forwards to
   * `cfunc_EntityCreateProjectileAtBoneL`.
   */
  int cfunc_EntityCreateProjectileAtBone(
    lua_State* const luaContext
  )
  {
    return cfunc_EntityCreateProjectileAtBoneL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Publishes the `Entity:CreateProjectileAtBone(projectile_blueprint, bone)`
   * Lua binder.
   */
  CScrLuaInitForm* func_EntityCreateProjectileAtBone_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kEntityCreateProjectileAtBoneName,
      &cfunc_EntityCreateProjectileAtBone,
      &CScrLuaMetatableFactory<Entity>::Instance(),
      kEntityLuaClassName,
      kEntityCreateProjectileAtBoneHelpText
    );
    return &binder;
  }

  /**
   * Spawns one projectile from a resolved entity bone, applies randomized
   * launch speed, and returns the spawned projectile Lua object.
   */
  int cfunc_EntityCreateProjectileAtBoneL(
    LuaPlus::LuaState* const state
  )
  {
    if (!state || !state->m_state) {
      return 0;
    }

    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 3, kEntityCreateProjectileAtBoneHelpText);

    const LuaPlus::LuaObject entityObject(LuaPlus::LuaStackObject(state, 1));
    Entity* const entity = SCR_FromLua_Entity(entityObject, state);

    LuaPlus::LuaStackObject blueprintArg(state, 2);
    const char* projectileBlueprintName = lua_tostring(rawState, 2);
    if (!projectileBlueprintName) {
      blueprintArg.TypeError("string");
      projectileBlueprintName = "";
    }

    // STR_InitFilename + GetProjectileBlueprint, remembered per name (sim_BlueprintNameCache).
    RProjectileBlueprint* const projectileBlueprint = (entity && entity->SimulationRef && entity->SimulationRef->mRules)
      ? RULE_FindProjectileBlueprintByName(entity->SimulationRef->mRules, projectileBlueprintName)
      : nullptr;
    if (!projectileBlueprint) {
      const fa::string message =
        scfa::STR_Printf("CreateProjectileAtBone: Unknown blueprint %s", projectileBlueprintName);
      lua_pushstring(rawState, message.c_str());
      (void)lua_gettop(rawState);
      lua_error(rawState);
      return 0;
    }

    LuaPlus::LuaStackObject boneArg(state, 3);
    const int boneIndex = ENTSCR_ResolveBoneIndex(entity, boneArg, false);

    const VTransform launchTransform = entity->GetBoneWorldTransform(boneIndex);

    CRandomStream* const random = entity->SimulationRef->mRngState;
    moho::math::Vector3f launchDirection{};
    (void)BuildRandomDirectionVector(random, &launchDirection, projectileBlueprint);

    const moho::math::Vector3f zero = moho::math::Vector3f::Zero();
    if (launchDirection == zero) {
      launchDirection = ResolveBoneForwardVector(launchTransform);
    }

    const float launchSpeed = projectileBlueprint->GetRandomInitialSpeed(random);

    const CAiTarget target = MakeDefaultProjectileTarget();
    const fa::string damageTypeName("Normal");

    Projectile* const projectile = PROJ_Create(
      entity->SimulationRef,
      projectileBlueprint,
      entity->ArmyRef,
      entity,
      launchTransform,
      0.0f,
      0.0f,
      damageTypeName,
      target,
      true
    );

    projectile->mVelocity.x = launchDirection.x * launchSpeed;
    projectile->mVelocity.y = launchDirection.y * launchSpeed;
    projectile->mVelocity.z = launchDirection.z * launchSpeed;
    projectile->mLuaObj.PushStack(state);
    return 1;
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_EntityShakeCameraL`.
   */
  int cfunc_EntityShakeCamera(
    lua_State* const luaContext
  )
  {
    return cfunc_EntityShakeCameraL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Publishes the `Entity:ShakeCamera(radius, max, min, duration)` Lua binder.
   */
  CScrLuaInitForm* func_EntityShakeCamera_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kEntityShakeCameraName,
      &cfunc_EntityShakeCamera,
      &CScrLuaMetatableFactory<Entity>::Instance(),
      kEntityLuaClassName,
      kEntityShakeCameraHelpText
    );
    return &binder;
  }

  /**
   * Resolves `(entity, radius, max, min, duration)` and enqueues one camera
   * shake request centered on the entity world position.
   */
  int cfunc_EntityShakeCameraL(
    LuaPlus::LuaState* const state
  )
  {
    if (!state || !state->m_state) {
      return 0;
    }

    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 5, kEntityShakeCameraHelpText);

    const LuaPlus::LuaObject entityObject(LuaPlus::LuaStackObject(state, 1));
    Entity* const entity = SCR_FromLua_Entity(entityObject, state);

    LuaPlus::LuaStackObject radiusArg(state, 2);
    if (lua_type(rawState, 2) != LUA_TNUMBER) {
      radiusArg.TypeError("number");
    }
    const float radius = static_cast<float>(lua_tonumber(rawState, 2));

    LuaPlus::LuaStackObject maxArg(state, 3);
    if (lua_type(rawState, 3) != LUA_TNUMBER) {
      maxArg.TypeError("number");
    }
    const float maxIntensity = static_cast<float>(lua_tonumber(rawState, 3));

    LuaPlus::LuaStackObject minArg(state, 4);
    if (lua_type(rawState, 4) != LUA_TNUMBER) {
      minArg.TypeError("number");
    }
    const float minIntensity = static_cast<float>(lua_tonumber(rawState, 4));

    LuaPlus::LuaStackObject durationArg(state, 5);
    if (lua_type(rawState, 5) != LUA_TNUMBER) {
      durationArg.TypeError("number");
    }
    const float durationSeconds = static_cast<float>(lua_tonumber(rawState, 5));

    Sim* const sim = lua_getglobaluserdata(rawState);
    if (sim != nullptr) {
      moho::SCamShakeParams request{};
      request.mCenter = entity->mVarDat.mCurTransform.pos_;
      request.mMaxRange = radius;
      request.mMagnitudeAtCenter = maxIntensity;
      request.mMagnitudeAtMaxRange = minIntensity;
      request.mDuration = durationSeconds;
      func_ShakeCamera(sim->mSyncCamShake, request);
    }

    return 0;
  }

  /**
   * Publishes global Lua function `GetBlueprint(entity)`.
   */
  CScrLuaInitForm* func_GetBlueprintSim_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kGetBlueprintSimName,
      &cfunc_GetBlueprintSim,
      nullptr,
      "<global>",
      kGetBlueprintSimHelpText
    );
    return &binder;
  }

  /**
   * Global Lua `_c_CreateEntity(spec)` factory.
   */
  int cfunc__c_CreateEntityL(
    LuaPlus::LuaState* const state
  )
  {
    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 2, kCreateEntityHelpText);

    Sim* const sim = lua_getglobaluserdata(rawState);
    const LuaPlus::LuaStackObject specObject(state, 1);

    int armyIndex = 255;
    if (lua_type(rawState, 2) == LUA_TTABLE) {
      lua_pushstring(rawState, "Owner");
      lua_gettable(rawState, 2);
      const LuaPlus::LuaStackObject ownerObject(state, lua_gettop(rawState));

      lua_pushstring(rawState, "Army");
      lua_gettable(rawState, 2);
      const LuaPlus::LuaStackObject armyObject(state, lua_gettop(rawState));

      if (lua_type(rawState, ownerObject.m_stackIndex) != LUA_TNIL) {
        if (lua_type(rawState, ownerObject.m_stackIndex) == LUA_TNUMBER) {
          armyIndex = ownerObject.GetInteger();
        } else {
          const LuaPlus::LuaObject ownerLuaObject(ownerObject);
          Entity* const owner = SCR_FromLua_EntityOpt(ownerLuaObject);
          armyIndex = (owner != nullptr && owner->ArmyRef != nullptr) ? owner->ArmyRef->mConstDat.mArmyIndex : 255;
        }
      } else if (lua_type(rawState, armyObject.m_stackIndex) != LUA_TNIL) {
        armyIndex = armyObject.GetInteger() - 1;
        if (armyIndex < 0) {
          LuaPlus::LuaState::Error(state, "Army passed is < 0");
        }
      }
    }

    const LuaPlus::LuaObject entityLuaObject(specObject);
    const EntId reservedId = static_cast<EntId>(
      sim->mEntityDB->DoReserveId((static_cast<std::uint32_t>(armyIndex) | 0x500u) << moho::kEntityIdSourceShift)
    );
    Entity* const created = new Entity(entityLuaObject, sim, reservedId);

    created->mLuaObj.PushStack(state);
    return 1;
  }

  /**
   * Unwraps the raw Lua callback context and forwards to `cfunc__c_CreateEntityL`.
   */
  int cfunc__c_CreateEntity(
    lua_State* const luaContext
  )
  {
    return cfunc__c_CreateEntityL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Publishes the global Lua factory `_c_CreateEntity(spec)` binder.
   */
  CScrLuaInitForm* func__c_CreateEntity_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(), kCreateEntityName, &cfunc__c_CreateEntity, nullptr, "<global>", kCreateEntityHelpText
    );
    return &binder;
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_GetBlueprintSimL`.
   */
  int cfunc_GetBlueprintSim(
    lua_State* const luaContext
  )
  {
    return cfunc_GetBlueprintSimL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Resolves one entity arg and pushes that entity blueprint Lua table.
   */
  int cfunc_GetBlueprintSimL(
    LuaPlus::LuaState* const state
  )
  {
    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 1, kGetBlueprintSimHelpText);

    const LuaPlus::LuaObject entityObject(LuaPlus::LuaStackObject(state, 1));
    Entity* const entity = SCR_FromLua_Entity(entityObject, state);
    if (entity != nullptr && entity->BluePrint != nullptr) {
      LuaPlus::LuaObject blueprintObject = GetBlueprintLuaObject(entity->BluePrint, state);
      blueprintObject.PushStack(state);
    } else {
      lua_pushnil(rawState);
    }
    return 1;
  }

  /**
   * Publishes the `GetAIBrain(self)` Lua binder.
   */
  CScrLuaInitForm* func_EntityGetAIBrain_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kEntityGetAIBrainName,
      &cfunc_EntityGetAIBrain,
      &CScrLuaMetatableFactory<Entity>::Instance(),
      kEntityLuaClassName,
      kEntityGetAIBrainHelpText
    );
    return &binder;
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_EntityGetAIBrainL`.
   */
  int cfunc_EntityGetAIBrain(
    lua_State* const luaContext
  )
  {
    return cfunc_EntityGetAIBrainL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Resolves one entity and returns owning army brain Lua object when present.
   */
  int cfunc_EntityGetAIBrainL(
    LuaPlus::LuaState* const state
  )
  {
    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 1, kEntityGetAIBrainHelpText);

    const LuaPlus::LuaObject entityObject(LuaPlus::LuaStackObject(state, 1));
    Entity* const entity = SCR_FromLua_Entity(entityObject, state);

    CArmyImpl* army = nullptr;
    if (Unit* const unit = entity->IsUnit(); unit != nullptr) {
      army = unit->ArmyRef;
    } else if (ReconBlip* const reconBlip = entity->IsReconBlip(); reconBlip != nullptr) {
      if (Unit* const sourceUnit = reconBlip->GetSourceUnit(); sourceUnit != nullptr) {
        army = sourceUnit->ArmyRef;
      }
    }

    if (army == nullptr) {
      lua_pushnil(rawState);
      return 1;
    }

    CAiBrain* const brain = army->GetArmyBrain();
    if (brain == nullptr) {
      lua_pushnil(rawState);
      return 1;
    }

    brain->mLuaObj.PushStack(state);
    return 1;
  }

  /**
   * Publishes the `blueprint = Entity:GetBlueprint()` Lua binder.
   */
  CScrLuaInitForm* func_EntityGetBlueprint_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kEntityGetBlueprintName,
      &cfunc_EntityGetBlueprint,
      &CScrLuaMetatableFactory<Entity>::Instance(),
      kEntityLuaClassName,
      kEntityGetBlueprintHelpText
    );
    return &binder;
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_EntityGetBlueprintL`.
   */
  int cfunc_EntityGetBlueprint(
    lua_State* const luaContext
  )
  {
    return cfunc_EntityGetBlueprintL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Resolves one optional entity and pushes its blueprint Lua table or nil.
   */
  int cfunc_EntityGetBlueprintL(
    LuaPlus::LuaState* const state
  )
  {
    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 1, kEntityGetBlueprintHelpText);

    const LuaPlus::LuaObject entityObject(LuaPlus::LuaStackObject(state, 1));
    Entity* const entity = SCR_FromLuaNoError_Entity(entityObject);
    if (entity != nullptr && entity->BluePrint != nullptr) {
      LuaPlus::LuaObject blueprintObject = GetBlueprintLuaObject(entity->BluePrint, state);
      blueprintObject.PushStack(state);
    } else {
      lua_pushnil(rawState);
    }
    return 1;
  }

  /**
   * Publishes `Entity:GetArmy()` Lua binder.
   */
  CScrLuaInitForm* func_EntityGetArmy_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kEntityGetArmyName,
      &cfunc_EntityGetArmy,
      &CScrLuaMetatableFactory<Entity>::Instance(),
      kEntityLuaClassName,
      kEntityGetArmyHelpText
    );
    return &binder;
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_EntityGetArmyL`.
   */
  int cfunc_EntityGetArmy(
    lua_State* const luaContext
  )
  {
    return cfunc_EntityGetArmyL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Returns one-based army index for this entity, or `-1` when unowned.
   */
  int cfunc_EntityGetArmyL(
    LuaPlus::LuaState* const state
  )
  {
    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 1, kEntityGetArmyHelpText);

    const LuaPlus::LuaObject entityObject(LuaPlus::LuaStackObject(state, 1));
    Entity* const entity = SCR_FromLua_Entity(entityObject, state);

    int armyIndex = -1;
    if (entity != nullptr && entity->ArmyRef != nullptr) {
      armyIndex = entity->ArmyRef->mConstDat.mArmyIndex;
    }
    if (armyIndex != -1) {
      ++armyIndex;
    }

    lua_pushnumber(rawState, static_cast<float>(armyIndex));
    return 1;
  }

  /**
   * Publishes `Entity:GetBoneDirection(bone_name)` Lua binder.
   */
  CScrLuaInitForm* func_EntityGetBoneDirection_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kEntityGetBoneDirectionName,
      &cfunc_EntityGetBoneDirection,
      &CScrLuaMetatableFactory<Entity>::Instance(),
      kEntityLuaClassName,
      kEntityGetBoneDirectionHelpText
    );
    return &binder;
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_EntityGetBoneDirectionL`.
   */
  int cfunc_EntityGetBoneDirection(
    lua_State* const luaContext
  )
  {
    return cfunc_EntityGetBoneDirectionL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Resolves one bone transform and returns its forward direction vector.
   */
  int cfunc_EntityGetBoneDirectionL(
    LuaPlus::LuaState* const state
  )
  {
    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 2, kEntityGetBoneDirectionHelpText);

    const LuaPlus::LuaObject entityObject(LuaPlus::LuaStackObject(state, 1));
    Entity* const entity = SCR_FromLua_Entity(entityObject, state);

    LuaPlus::LuaStackObject boneArg(state, 2);
    const int boneIndex = ENTSCR_ResolveBoneIndex(entity, boneArg, false);
    const VTransform boneTransform = entity->GetBoneWorldTransform(boneIndex);

    const moho::math::Vector3f forwardAxis{0.0f, 0.0f, 1.0f};
    moho::math::Vector3f direction{};
    MultQuadVec(&direction, &forwardAxis, &boneTransform.orient_);

    lua_pushnumber(rawState, direction.x);
    lua_pushnumber(rawState, direction.y);
    lua_pushnumber(rawState, direction.z);
    return 3;
  }

  /**
   * Publishes `Entity:IsValidBone(nameOrIndex,allowNil=false)` Lua binder.
   */
  CScrLuaInitForm* func_EntityIsValidBone_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kEntityIsValidBoneName,
      &cfunc_EntityIsValidBone,
      &CScrLuaMetatableFactory<Entity>::Instance(),
      kEntityLuaClassName,
      kEntityIsValidBoneHelpText
    );
    return &binder;
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_EntityIsValidBoneL`.
   */
  int cfunc_EntityIsValidBone(
    lua_State* const luaContext
  )
  {
    return cfunc_EntityIsValidBoneL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Validates one bone identifier (name/index) and returns boolean validity.
   */
  int cfunc_EntityIsValidBoneL(
    LuaPlus::LuaState* const state
  )
  {
    lua_State* const rawState = state->m_state;
    const int argumentCount = lua_gettop(rawState);
    if (argumentCount < 2 || argumentCount > 3) {
      LuaPlus::LuaState::Error(
        state, "%s\n  accepts %d to %d arguments, but received %d", kEntityIsValidBoneHelpText, 2, 3, argumentCount
      );
    }

    const LuaPlus::LuaObject entityObject(LuaPlus::LuaStackObject(state, 1));
    Entity* const entity = SCR_FromLua_Entity(entityObject, state);

    const LuaPlus::LuaStackObject boneIdentifier(state, 2);
    const bool allowNil = (argumentCount >= 3) ? LuaPlus::LuaStackObject(state, 3).GetBoolean() : false;

    bool isValid = false;
    if (lua_type(rawState, 2) == LUA_TNUMBER) {
      if (lua_type(rawState, 2) != LUA_TNUMBER) {
        boneIdentifier.TypeError("integer");
      }

      const int boneIndex = fa::TruncateToInt(lua_tonumber(rawState, 2));
      const int minBoneIndex = allowNil ? -1 : 0;
      isValid = (boneIndex >= minBoneIndex) && (boneIndex < entity->GetBoneCount());
    } else if (lua_isstring(rawState, 2) != 0) {
      const char* const boneName = lua_tostring(rawState, 2);
      if (boneName == nullptr) {
        boneIdentifier.TypeError("string");
      }
      isValid = (entity->ResolveBoneIndex(boneName) != -1);
    } else if (allowNil) {
      if (lua_type(rawState, 2) != LUA_TNIL) {
        LuaPlus::LuaState::Error(state, "Bone identifier is invalid; use a string or integer.");
      }
    } else {
      LuaPlus::LuaState::Error(state, "Bone identifier is invalid; use a string, integer, or nil.");
    }

    lua_pushboolean(rawState, isValid ? 1 : 0);
    return 1;
  }

  /**
   * Publishes `Entity:GetBoneCount()` Lua binder.
   */
  CScrLuaInitForm* func_EntityGetBoneCount_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kEntityGetBoneCountName,
      &cfunc_EntityGetBoneCount,
      &CScrLuaMetatableFactory<Entity>::Instance(),
      kEntityLuaClassName,
      kEntityGetBoneCountHelpText
    );
    return &binder;
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_EntityGetBoneCountL`.
   */
  int cfunc_EntityGetBoneCount(
    lua_State* const luaContext
  )
  {
    return cfunc_EntityGetBoneCountL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Resolves one entity arg and pushes skeleton bone count.
   */
  int cfunc_EntityGetBoneCountL(
    LuaPlus::LuaState* const state
  )
  {
    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 1, kEntityGetBoneCountHelpText);

    const LuaPlus::LuaObject entityObject(LuaPlus::LuaStackObject(state, 1));
    Entity* const entity = SCR_FromLua_Entity(entityObject, state);
    lua_pushnumber(rawState, static_cast<float>(entity->GetBoneCount()));
    return 1;
  }

  /**
   * Publishes `Entity:GetBoneName(i)` Lua binder.
   */
  CScrLuaInitForm* func_EntityGetBoneName_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kEntityGetBoneNameName,
      &cfunc_EntityGetBoneName,
      &CScrLuaMetatableFactory<Entity>::Instance(),
      kEntityLuaClassName,
      kEntityGetBoneNameHelpText
    );
    return &binder;
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_EntityGetBoneNameL`.
   */
  int cfunc_EntityGetBoneName(
    lua_State* const luaContext
  )
  {
    return cfunc_EntityGetBoneNameL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Resolves one bone index and pushes its name or nil.
   */
  int cfunc_EntityGetBoneNameL(
    LuaPlus::LuaState* const state
  )
  {
    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 2, kEntityGetBoneNameHelpText);

    const LuaPlus::LuaObject entityObject(LuaPlus::LuaStackObject(state, 1));
    Entity* const entity = SCR_FromLua_Entity(entityObject, state);

    const LuaPlus::LuaStackObject boneIndexArg(state, 2);
    if (lua_type(rawState, 2) != LUA_TNUMBER) {
      boneIndexArg.TypeError("integer");
    }

    const int boneIndex = fa::TruncateToInt(lua_tonumber(rawState, 2));
    const char* const boneName =
      (entity != nullptr && boneIndex >= 0) ? entity->GetBoneName(static_cast<std::uint32_t>(boneIndex)) : nullptr;
    if (boneName != nullptr) {
      lua_pushstring(rawState, boneName);
    } else {
      lua_pushnil(rawState);
    }
    return 1;
  }

  /**
   * Publishes `Entity:RequestRefreshUI()` Lua binder.
   */
  CScrLuaInitForm* func_EntityRequestRefreshUI_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kEntityRequestRefreshUIName,
      &cfunc_EntityRequestRefreshUI,
      &CScrLuaMetatableFactory<Entity>::Instance(),
      kEntityLuaClassName,
      kEntityRequestRefreshUIHelpText
    );
    return &binder;
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_EntityRequestRefreshUIL`.
   */
  int cfunc_EntityRequestRefreshUI(
    lua_State* const luaContext
  )
  {
    return cfunc_EntityRequestRefreshUIL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Resolves one entity and marks it dirty for downstream UI refresh.
   */
  int cfunc_EntityRequestRefreshUIL(
    LuaPlus::LuaState* const state
  )
  {
    moho::SCR_ExpectExactArgs(state, 1, kEntityRequestRefreshUIHelpText);

    const LuaPlus::LuaObject entityObject(LuaPlus::LuaStackObject(state, 1));
    Entity* const entity = SCR_FromLua_Entity(entityObject, state);
    entity->mVarDat.mRequestRefreshUI = 1;
    return 0;
  }

  /**
   * Publishes `Entity:AttachBoneTo(selfbone, entity, bone)` Lua binder.
   */
  CScrLuaInitForm* func_EntityAttachBoneTo_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kEntityAttachBoneToName,
      &cfunc_EntityAttachBoneTo,
      &CScrLuaMetatableFactory<Entity>::Instance(),
      kEntityLuaClassName,
      kEntityAttachBoneToHelpText
    );
    return &binder;
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_EntityAttachBoneToL`.
   */
  int cfunc_EntityAttachBoneTo(
    lua_State* const luaContext
  )
  {
    return cfunc_EntityAttachBoneToL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Publishes the `Entity:SetParentOffset(vector)` Lua binder.
   */
  CScrLuaInitForm* func_EntitySetParentOffset_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kEntitySetParentOffsetName,
      &cfunc_EntitySetParentOffset,
      &CScrLuaMetatableFactory<Entity>::Instance(),
      kEntityLuaClassName,
      kEntitySetParentOffsetHelpText
    );
    return &binder;
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_EntitySetParentOffsetL`.
   */
  int cfunc_EntitySetParentOffset(
    lua_State* const luaContext
  )
  {
    return cfunc_EntitySetParentOffsetL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Rewrites relative attach position/orientation for an already-attached child.
   */
  int cfunc_EntitySetParentOffsetL(
    LuaPlus::LuaState* const state
  )
  {
    moho::SCR_ExpectExactArgs(state, 2, kEntitySetParentOffsetHelpText);

    const LuaPlus::LuaObject entityObject(LuaPlus::LuaStackObject(state, 1));
    Entity* const entity = SCR_FromLua_Entity(entityObject, state);
    if (entity->mAttachInfo.GetAttachTargetEntity() == nullptr) {
      LuaPlus::LuaState::Error(state, "SetParentOffset: Entity is parentless.");
    }

    const LuaPlus::LuaObject parentOffsetObject(LuaPlus::LuaStackObject(state, 2));
    const moho::math::Vector3f parentOffset = SCR_FromLuaCopy<moho::math::Vector3f>(parentOffsetObject);

    VTransform offsetTransform;
    offsetTransform.pos_ = parentOffset;
    entity->mAttachInfo.mRelativeTransform = offsetTransform;
    return 0;
  }

  /**
   * Publishes the `Entity:DetachFrom([skipBallistic])` Lua binder.
   */
  CScrLuaInitForm* func_EntityDetachFrom_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kEntityDetachFromName,
      &cfunc_EntityDetachFrom,
      &CScrLuaMetatableFactory<Entity>::Instance(),
      kEntityLuaClassName,
      kEntityDetachFromHelpText
    );
    return &binder;
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_EntityDetachFromL`.
   */
  int cfunc_EntityDetachFrom(
    lua_State* const luaContext
  )
  {
    return cfunc_EntityDetachFromL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Detaches this entity from its current parent and pushes success boolean.
   */
  int cfunc_EntityDetachFromL(
    LuaPlus::LuaState* const state
  )
  {
    lua_State* const rawState = state->m_state;
    const int argumentCount = lua_gettop(rawState);
    if (argumentCount < 1 || argumentCount > 2) {
      LuaPlus::LuaState::Error(
        state, "%s\n  accepts %d to %d arguments, but received %d", kEntityDetachFromHelpText, 1, 2, argumentCount
      );
    }

    lua_settop(rawState, 2);

    const LuaPlus::LuaObject entityObject(LuaPlus::LuaStackObject(state, 1));
    Entity* const entity = SCR_FromLua_Entity(entityObject, state);

    bool skipBallistic = false;
    if (lua_type(rawState, 2) != LUA_TNIL) {
      skipBallistic = LuaPlus::LuaStackObject(state, 2).GetBoolean();
    }

    bool didDetach = false;
    Entity* const parentForProbe = entity->mAttachInfo.GetAttachTargetEntity();
    if (Entity* const parent = parentForProbe; parent != nullptr) {
      didDetach = entity->DetachFrom(parent, skipBallistic);
    }

    lua_pushboolean(rawState, didDetach ? 1 : 0);
    return 1;
  }

  /**
   * Publishes the `Entity:GetParent()` Lua binder.
   */
  CScrLuaInitForm* func_EntityGetParent_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kEntityGetParentName,
      &cfunc_EntityGetParent,
      &CScrLuaMetatableFactory<Entity>::Instance(),
      kEntityLuaClassName,
      kEntityGetParentHelpText
    );
    return &binder;
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_EntityGetParentL`.
   */
  int cfunc_EntityGetParent(
    lua_State* const luaContext
  )
  {
    return cfunc_EntityGetParentL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Pushes attached parent entity Lua object, or `self` when detached.
   */
  int cfunc_EntityGetParentL(
    LuaPlus::LuaState* const state
  )
  {
    moho::SCR_ExpectExactArgs(state, 1, kEntityGetParentHelpText);

    const LuaPlus::LuaObject entityObject(LuaPlus::LuaStackObject(state, 1));
    Entity* const entity = SCR_FromLua_Entity(entityObject, state);

    if (Entity* const parent = entity->mAttachInfo.GetAttachTargetEntity(); parent != nullptr) {
      parent->mLuaObj.PushStack(state);
    } else {
      entity->mLuaObj.PushStack(state);
    }
    return 1;
  }

  /**
   * Publishes the `Entity:GetCollisionExtents()` Lua binder.
   */
  CScrLuaInitForm* func_EntityGetCollisionExtents_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kEntityGetCollisionExtentsName,
      &cfunc_EntityGetCollisionExtents,
      &CScrLuaMetatableFactory<Entity>::Instance(),
      kEntityLuaClassName,
      kEntityGetCollisionExtentsHelpText
    );
    return &binder;
  }

  /**
   * Unwraps Lua callback context and forwards to
   * `cfunc_EntityGetCollisionExtentsL`.
   */
  int cfunc_EntityGetCollisionExtents(
    lua_State* const luaContext
  )
  {
    return cfunc_EntityGetCollisionExtentsL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Publishes the `Entity:PlaySound(params)` Lua binder.
   */
  CScrLuaInitForm* func_EntityPlaySound_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kEntityPlaySoundName,
      &cfunc_EntityPlaySound,
      &CScrLuaMetatableFactory<Entity>::Instance(),
      kEntityLuaClassName,
      kEntityPlaySoundHelpText
    );
    return &binder;
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_EntityPlaySoundL`.
   */
  int cfunc_EntityPlaySound(
    lua_State* const luaContext
  )
  {
    return cfunc_EntityPlaySoundL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Resolves `(entity, soundParams)` and queues one entity-bound sound request.
   */
  int cfunc_EntityPlaySoundL(
    LuaPlus::LuaState* const state
  )
  {
    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 2, kEntityPlaySoundHelpText);

    Sim* const sim = lua_getglobaluserdata(rawState);

    const LuaPlus::LuaObject entityObject(LuaPlus::LuaStackObject(state, 1));
    Entity* const entity = SCR_FromLua_Entity(entityObject, state);

    const LuaPlus::LuaObject paramsObject(LuaPlus::LuaStackObject(state, 2));
    CSndParams* const params = *func_GetCObj_CSndParams(paramsObject);

    if (sim && sim->mSoundManager) {
      sim->mSoundManager->AddEntitySound(entity, params);
    }
    return 0;
  }

  /**
   * Publishes the `Entity:SetAmbientSound(paramTableDetail,paramTableRumble)`
   * Lua binder.
   */
  CScrLuaInitForm* func_EntitySetAmbientSound_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kEntitySetAmbientSoundName,
      &cfunc_EntitySetAmbientSound,
      &CScrLuaMetatableFactory<Entity>::Instance(),
      kEntityLuaClassName,
      kEntitySetAmbientSoundHelpText
    );
    return &binder;
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_EntitySetAmbientSoundL`.
   */
  int cfunc_EntitySetAmbientSound(
    lua_State* const luaContext
  )
  {
    return cfunc_EntitySetAmbientSoundL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Resolves optional detail/rumble sound params and updates entity ambient
   * sound lanes.
   */
  int cfunc_EntitySetAmbientSoundL(
    LuaPlus::LuaState* const state
  )
  {
    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 3, kEntitySetAmbientSoundHelpText);

    const LuaPlus::LuaObject entityObject(LuaPlus::LuaStackObject(state, 1));
    Entity* const entity = SCR_FromLua_Entity(entityObject, state);

    CSndParams* ambientSound = nullptr;
    if (lua_type(rawState, 2) != LUA_TNIL) {
      const LuaPlus::LuaObject ambientObject(LuaPlus::LuaStackObject(state, 2));
      ambientSound = *func_GetCObj_CSndParams(ambientObject);
    }

    CSndParams* rumbleSound = nullptr;
    if (lua_type(rawState, 3) != LUA_TNIL) {
      const LuaPlus::LuaObject rumbleObject(LuaPlus::LuaStackObject(state, 3));
      rumbleSound = *func_GetCObj_CSndParams(rumbleObject);
    }

#if SCFA_ARCH_64BIT
    entity->NoteEntityColdChanged(); // sim_SyncEntityDelta
#endif
    entity->mVarDat.mAmbientSound = ambientSound;
    entity->mVarDat.mRumbleSound = rumbleSound;
    return 0;
  }

  /**
   * Publishes the `Entity:GetFractionComplete()` Lua binder.
   */
  CScrLuaInitForm* func_EntityGetFractionComplete_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kEntityGetFractionCompleteName,
      &cfunc_EntityGetFractionComplete,
      &CScrLuaMetatableFactory<Entity>::Instance(),
      kEntityLuaClassName,
      kEntityGetFractionCompleteHelpText
    );
    return &binder;
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_EntityGetFractionCompleteL`.
   */
  int cfunc_EntityGetFractionComplete(
    lua_State* const luaContext
  )
  {
    return cfunc_EntityGetFractionCompleteL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Resolves `self` and returns current build fraction as one Lua number.
   */
  int cfunc_EntityGetFractionCompleteL(
    LuaPlus::LuaState* const state
  )
  {
    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 1, kEntityGetFractionCompleteHelpText);

    const LuaPlus::LuaObject entityObject(LuaPlus::LuaStackObject(state, 1));
    Entity* const entity = SCR_FromLua_Entity(entityObject, state);
    lua_pushnumber(rawState, entity->mVarDat.mFractionComplete);
    return 1;
  }

  /**
   * Publishes the `Entity:AdjustHealth(instigator, delta)` Lua binder.
   */
  CScrLuaInitForm* func_EntityAdjustHealth_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kEntityAdjustHealthName,
      &cfunc_EntityAdjustHealth,
      &CScrLuaMetatableFactory<Entity>::Instance(),
      kEntityLuaClassName,
      kEntityAdjustHealthHelpText
    );
    return &binder;
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_EntityAdjustHealthL`.
   */
  int cfunc_EntityAdjustHealth(
    lua_State* const luaContext
  )
  {
    return cfunc_EntityAdjustHealthL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Resolves `(entity, [instigator], delta)`, logs the delta, and applies one
   * `Entity::AdjustHealth` dispatch.
   */
  int cfunc_EntityAdjustHealthL(
    LuaPlus::LuaState* const state
  )
  {
    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 3, kEntityAdjustHealthHelpText);

    const LuaPlus::LuaObject entityObject(LuaPlus::LuaStackObject(state, 1));
    Entity* const entity = SCR_FromLua_Entity(entityObject, state);

    Entity* instigator = nullptr;
    if (lua_type(rawState, 2) != LUA_TNIL) {
      const LuaPlus::LuaObject instigatorObject(LuaPlus::LuaStackObject(state, 2));
      instigator = SCR_FromLua_EntityOpt(instigatorObject);
    }

    LuaPlus::LuaStackObject deltaArg(state, 3);
    if (lua_type(rawState, 3) != LUA_TNUMBER) {
      deltaArg.TypeError("number");
    }
    const float delta = static_cast<float>(lua_tonumber(rawState, 3));

    entity->SimulationRef->Logf("Entity[0x%08x]:AdjustHealth(%.5f)\n", static_cast<std::uint32_t>(entity->id_), delta);
    entity->AdjustHealth(instigator, delta);
    return 0;
  }

  /**
   * Publishes the `Entity:GetHealth()` Lua binder.
   */
  CScrLuaInitForm* func_EntityGetHealth_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kEntityGetHealthName,
      &cfunc_EntityGetHealth,
      &CScrLuaMetatableFactory<Entity>::Instance(),
      kEntityLuaClassName,
      kEntityGetHealthHelpText
    );
    return &binder;
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_EntityGetHealthL`.
   */
  int cfunc_EntityGetHealth(
    lua_State* const luaContext
  )
  {
    return cfunc_EntityGetHealthL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Resolves `self` and returns current entity health as one Lua number.
   */
  int cfunc_EntityGetHealthL(
    LuaPlus::LuaState* const state
  )
  {
    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 1, kEntityGetHealthHelpText);

    const LuaPlus::LuaObject entityObject(LuaPlus::LuaStackObject(state, 1));
    Entity* const entity = SCR_FromLua_Entity(entityObject, state);
    lua_pushnumber(rawState, entity->mVarDat.mHealth);
    return 1;
  }

  /**
   * Publishes the `Entity:GetMaxHealth()` Lua binder.
   */
  CScrLuaInitForm* func_EntityGetMaxHealth_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kEntityGetMaxHealthName,
      &cfunc_EntityGetMaxHealth,
      &CScrLuaMetatableFactory<Entity>::Instance(),
      kEntityLuaClassName,
      kEntityGetMaxHealthHelpText
    );
    return &binder;
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_EntityGetMaxHealthL`.
   */
  int cfunc_EntityGetMaxHealth(
    lua_State* const luaContext
  )
  {
    return cfunc_EntityGetMaxHealthL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Resolves `self` and returns current entity max-health as one Lua number.
   */
  int cfunc_EntityGetMaxHealthL(
    LuaPlus::LuaState* const state
  )
  {
    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 1, kEntityGetMaxHealthHelpText);

    const LuaPlus::LuaObject entityObject(LuaPlus::LuaStackObject(state, 1));
    Entity* const entity = SCR_FromLua_Entity(entityObject, state);
    lua_pushnumber(rawState, entity->mVarDat.mMaxHealth);
    return 1;
  }

  /**
   * Publishes the `Entity:SetHealth(instigator,health)` Lua binder.
   */
  CScrLuaInitForm* func_EntitySetHealth_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kEntitySetHealthName,
      &cfunc_EntitySetHealth,
      &CScrLuaMetatableFactory<Entity>::Instance(),
      kEntityLuaClassName,
      kEntitySetHealthHelpText
    );
    return &binder;
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_EntitySetHealthL`.
   */
  int cfunc_EntitySetHealth(
    lua_State* const luaContext
  )
  {
    return cfunc_EntitySetHealthL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Resolves `(entity, [instigator], health)` and applies delta through one
   * `Entity::AdjustHealth` call.
   */
  int cfunc_EntitySetHealthL(
    LuaPlus::LuaState* const state
  )
  {
    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 3, kEntitySetHealthHelpText);

    const LuaPlus::LuaObject entityObject(LuaPlus::LuaStackObject(state, 1));
    Entity* const entity = SCR_FromLua_Entity(entityObject, state);

    Entity* instigator = nullptr;
    if (lua_type(rawState, 2) != LUA_TNIL) {
      const LuaPlus::LuaObject instigatorObject(LuaPlus::LuaStackObject(state, 2));
      instigator = SCR_FromLua_EntityOpt(instigatorObject);
    }

    LuaPlus::LuaStackObject healthArg(state, 3);
    if (lua_type(rawState, 3) != LUA_TNUMBER) {
      healthArg.TypeError("number");
    }
    const float targetHealth = static_cast<float>(lua_tonumber(rawState, 3));
    entity->AdjustHealth(instigator, targetHealth - entity->mVarDat.mHealth);
    return 0;
  }

  /**
   * Publishes the `Entity:SetMaxHealth(maxhealth)` Lua binder.
   */
  CScrLuaInitForm* func_EntitySetMaxHealth_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kEntitySetMaxHealthName,
      &cfunc_EntitySetMaxHealth,
      &CScrLuaMetatableFactory<Entity>::Instance(),
      kEntityLuaClassName,
      kEntitySetMaxHealthHelpText
    );
    return &binder;
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_EntitySetMaxHealthL`.
   */
  int cfunc_EntitySetMaxHealth(
    lua_State* const luaContext
  )
  {
    return cfunc_EntitySetMaxHealthL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Resolves `(entity, maxhealth)` and writes one new max-health value.
   */
  int cfunc_EntitySetMaxHealthL(
    LuaPlus::LuaState* const state
  )
  {
    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 2, kEntitySetMaxHealthHelpText);

    const LuaPlus::LuaObject entityObject(LuaPlus::LuaStackObject(state, 1));
    Entity* const entity = SCR_FromLua_Entity(entityObject, state);

    LuaPlus::LuaStackObject maxHealthArg(state, 2);
    if (lua_type(rawState, 2) != LUA_TNUMBER) {
      maxHealthArg.TypeError("number");
    }
    entity->mVarDat.mMaxHealth = static_cast<float>(lua_tonumber(rawState, 2));
    return 0;
  }

  /**
   * Publishes the `Entity:SetVizToFocusPlayer(type)` Lua binder.
   */
  CScrLuaInitForm* func_EntitySetVizToFocusPlayer_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kEntitySetVizToFocusPlayerName,
      &cfunc_EntitySetVizToFocusPlayer,
      &CScrLuaMetatableFactory<Entity>::Instance(),
      kEntityLuaClassName,
      kEntitySetVizToFocusPlayerHelpText
    );
    return &binder;
  }

  /**
   * Unwraps Lua callback context and forwards to
   * `cfunc_EntitySetVizToFocusPlayerL`.
   */
  int cfunc_EntitySetVizToFocusPlayer(
    lua_State* const luaContext
  )
  {
    return cfunc_EntitySetVizToFocusPlayerL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Resolves `(entity, visibilityMode)` and applies
   * `Entity::SetVizToFocusPlayer`.
   */
  int cfunc_EntitySetVizToFocusPlayerL(
    LuaPlus::LuaState* const state
  )
  {
    const EntityVisibilityArgs args = DecodeEntityVisibilityArgs(state, kEntitySetVizToFocusPlayerHelpText);
    args.entity->SetVizToFocusPlayer(args.mode);
    return 0;
  }

  /**
   * Publishes the `Entity:SetVizToEnemies(type)` Lua binder.
   */
  CScrLuaInitForm* func_EntitySetVizToEnemies_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kEntitySetVizToEnemiesName,
      &cfunc_EntitySetVizToEnemies,
      &CScrLuaMetatableFactory<Entity>::Instance(),
      kEntityLuaClassName,
      kEntitySetVizToEnemiesHelpText
    );
    return &binder;
  }

  /**
   * Unwraps Lua callback context and forwards to
   * `cfunc_EntitySetVizToEnemiesL`.
   */
  int cfunc_EntitySetVizToEnemies(
    lua_State* const luaContext
  )
  {
    return cfunc_EntitySetVizToEnemiesL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Resolves `(entity, visibilityMode)` and applies `Entity::SetVizToEnemies`.
   */
  int cfunc_EntitySetVizToEnemiesL(
    LuaPlus::LuaState* const state
  )
  {
    const EntityVisibilityArgs args = DecodeEntityVisibilityArgs(state, kEntitySetVizToEnemiesHelpText);
    args.entity->SetVizToEnemies(args.mode);
    return 0;
  }

  /**
   * Publishes the `Entity:SetVizToAllies(type)` Lua binder.
   */
  CScrLuaInitForm* func_EntitySetVizToAllies_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kEntitySetVizToAlliesName,
      &cfunc_EntitySetVizToAllies,
      &CScrLuaMetatableFactory<Entity>::Instance(),
      kEntityLuaClassName,
      kEntitySetVizToAlliesHelpText
    );
    return &binder;
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_EntitySetVizToAlliesL`.
   */
  int cfunc_EntitySetVizToAllies(
    lua_State* const luaContext
  )
  {
    return cfunc_EntitySetVizToAlliesL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Resolves `(entity, visibilityMode)` and applies `Entity::SetVizToAllies`.
   */
  int cfunc_EntitySetVizToAlliesL(
    LuaPlus::LuaState* const state
  )
  {
    const EntityVisibilityArgs args = DecodeEntityVisibilityArgs(state, kEntitySetVizToAlliesHelpText);
    args.entity->SetVizToAllies(args.mode);
    return 0;
  }

  /**
   * Publishes the `Entity:SetVizToNeutrals(type)` Lua binder.
   */
  CScrLuaInitForm* func_EntitySetVizToNeutrals_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kEntitySetVizToNeutralsName,
      &cfunc_EntitySetVizToNeutrals,
      &CScrLuaMetatableFactory<Entity>::Instance(),
      kEntityLuaClassName,
      kEntitySetVizToNeutralsHelpText
    );
    return &binder;
  }

  /**
   * Unwraps Lua callback context and forwards to
   * `cfunc_EntitySetVizToNeutralsL`.
   */
  int cfunc_EntitySetVizToNeutrals(
    lua_State* const luaContext
  )
  {
    return cfunc_EntitySetVizToNeutralsL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Resolves `(entity, visibilityMode)` and applies `Entity::SetVizToNeutrals`.
   */
  int cfunc_EntitySetVizToNeutralsL(
    LuaPlus::LuaState* const state
  )
  {
    const EntityVisibilityArgs args = DecodeEntityVisibilityArgs(state, kEntitySetVizToNeutralsHelpText);
    args.entity->SetVizToNeutrals(args.mode);
    return 0;
  }

  /**
   * Publishes the `Entity:GetEntityId()` Lua binder.
   */
  CScrLuaInitForm* func_EntityGetEntityId_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kEntityGetEntityIdName,
      &cfunc_EntityGetEntityId,
      &CScrLuaMetatableFactory<Entity>::Instance(),
      kEntityLuaClassName,
      kEntityGetEntityIdHelpText
    );
    return &binder;
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_EntityGetEntityIdL`.
   */
  int cfunc_EntityGetEntityId(
    lua_State* const luaContext
  )
  {
    return cfunc_EntityGetEntityIdL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Resolves `self` and pushes the numeric entity id as a Lua string.
   */
  int cfunc_EntityGetEntityIdL(
    LuaPlus::LuaState* const state
  )
  {
    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 1, kEntityGetEntityIdHelpText);

    const LuaPlus::LuaObject entityObject(LuaPlus::LuaStackObject(state, 1));
    Entity* const entity = SCR_FromLua_Entity(entityObject, state);
    const fa::string entityIdText = scfa::STR_Printf("%d", static_cast<int>(entity->id_));
    lua_pushstring(rawState, entityIdText.c_str());
    return 1;
  }

  /**
   * Publishes the `Entity:DetachAll(bone,[skipBallistic])` Lua binder.
   */
  CScrLuaInitForm* func_EntityDetachAll_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kEntityDetachAllName,
      &cfunc_EntityDetachAll,
      &CScrLuaMetatableFactory<Entity>::Instance(),
      kEntityLuaClassName,
      kEntityDetachAllHelpText
    );
    return &binder;
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_EntityDetachAllL`.
   */
  int cfunc_EntityDetachAll(
    lua_State* const luaContext
  )
  {
    return cfunc_EntityDetachAllL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Detaches every child attached on one parent-bone lane and returns `self`.
   */
  int cfunc_EntityDetachAllL(
    LuaPlus::LuaState* const state
  )
  {
    const EntityDetachAllArgs args = DecodeEntityDetachAllArgs(state);
    const fa::vector<Entity*> attachedSnapshot(args.entity->GetAttachedEntities());

    for (Entity* const attached : attachedSnapshot) {
      if (attached == nullptr || attached->mAttachInfo.mParentBoneIndex != args.parentBoneIndex) {
        continue;
      }
      (void)attached->DetachFrom(args.entity, args.skipBallistic);
    }

    lua_settop(state->m_state, 1);
    return 1;
  }

  /**
   * Validates `Entity:AttachBoneTo(selfbone, entity, bone)`, resolves child and parent entities with bone indices, and
   * dispatches one typed `AttachTo` operation.
   */
  int cfunc_EntityAttachBoneToL(
    LuaPlus::LuaState* const state
  )
  {
    moho::SCR_ExpectExactArgs(state, 4, kEntityAttachBoneToHelpText);

    const LuaPlus::LuaObject childObject(LuaPlus::LuaStackObject(state, 1));
    Entity* const childEntity = SCR_FromLua_Entity(childObject, state);

    LuaPlus::LuaStackObject childBoneArg(state, 2);
    const int childBoneIndex = ENTSCR_ResolveBoneIndex(childEntity, childBoneArg, true);

    const LuaPlus::LuaObject parentObject(LuaPlus::LuaStackObject(state, 3));
    Entity* const parentEntity = SCR_FromLua_Entity(parentObject, state);

    LuaPlus::LuaStackObject parentBoneArg(state, 4);
    const int parentBoneIndex = ENTSCR_ResolveBoneIndex(parentEntity, parentBoneArg, true);

    SEntAttachInfo attachInfo(parentEntity, childBoneIndex, parentBoneIndex, VTransform());
    const bool didAttach = childEntity->AttachTo(attachInfo);
    attachInfo.TargetWeakLink().UnlinkFromOwnerChain();

    if (!didAttach) {
      const char* const parentName = ResolveEntityBlueprintName(parentEntity);
      const char* const childName = ResolveEntityBlueprintName(childEntity);
      LuaPlus::LuaState::Error(state, kEntityAttachFailureError, childName, parentName, parentBoneIndex);
    }

    return 0;
  }

  /**
   * Publishes the `Entity:SetCollisionShape(...)` Lua binder.
   */
  CScrLuaInitForm* func_EntitySetCollisionShape_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kEntitySetCollisionShapeName,
      &cfunc_EntitySetCollisionShape,
      &CScrLuaMetatableFactory<Entity>::Instance(),
      kEntityLuaClassName,
      kEntitySetCollisionShapeHelpText
    );
    return &binder;
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_EntitySetCollisionShapeL`.
   */
  int cfunc_EntitySetCollisionShape(
    lua_State* const luaContext
  )
  {
    return cfunc_EntitySetCollisionShapeL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Applies collision-shape runtime override (`None`/`Box`/`Sphere`) from Lua args.
   */
  int cfunc_EntitySetCollisionShapeL(
    LuaPlus::LuaState* const state
  )
  {
    lua_State* const rawState = state->m_state;
    const int argumentCount = lua_gettop(rawState);
    if (argumentCount < 2 || argumentCount > 8) {
      LuaPlus::LuaState::Error(
        state,
        "%s\n  accepts %d to %d arguments, but received %d",
        kEntitySetCollisionShapeHelpText,
        2,
        8,
        argumentCount
      );
    }

    const LuaPlus::LuaObject entityObject(LuaPlus::LuaStackObject(state, 1));
    Entity* const entity = SCR_FromLua_Entity(entityObject, state);

    LuaPlus::LuaStackObject shapeArg(state, 2);
    const char* const shapeName = lua_tostring(rawState, 2);
    if (shapeName == nullptr) {
      shapeArg.TypeError("string");
    }

    ECollisionShape shape = COLSHAPE_None;
    if (!TryParseCollisionShapeName(shapeName, &shape)) {
      LuaPlus::LuaState::Error(
        state, "Shape type %s unknown; pick from None, Box, or Sphere", shapeName ? shapeName : ""
      );
    }

    if (shape == COLSHAPE_None) {
      entity->SetCollisionShapeNone();
      return 0;
    }

    if (shape == COLSHAPE_Box) {
      const float centerX = static_cast<float>(LuaPlus::LuaStackObject(state, 3).GetNumber());
      const float centerY = static_cast<float>(LuaPlus::LuaStackObject(state, 4).GetNumber());
      const float centerZ = static_cast<float>(LuaPlus::LuaStackObject(state, 5).GetNumber());
      const float extentX = static_cast<float>(LuaPlus::LuaStackObject(state, 6).GetNumber());
      const float extentY = static_cast<float>(LuaPlus::LuaStackObject(state, 7).GetNumber());
      const float extentZ = static_cast<float>(LuaPlus::LuaStackObject(state, 8).GetNumber());

      const moho::math::Vector3f center{centerX, centerY, centerZ};
      const moho::math::Vector3f extents{extentX, extentY, extentZ};
      entity->SetCollisionBoxShape(BuildAxisAlignedCollisionBox(center, extents));
      return 0;
    }

    const moho::math::Vector3f center{
      static_cast<float>(LuaPlus::LuaStackObject(state, 3).GetNumber()),
      static_cast<float>(LuaPlus::LuaStackObject(state, 4).GetNumber()),
      static_cast<float>(LuaPlus::LuaStackObject(state, 5).GetNumber()),
    };
    const float radius = static_cast<float>(LuaPlus::LuaStackObject(state, 6).GetNumber());
    entity->SetCollisionSphereShape(center, radius);
    return 0;
  }

  /**
   * Publishes the `Entity:ReachedMaxShooters()` Lua binder.
   */
  CScrLuaInitForm* func_EntityReachedMaxShooters_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kEntityReachedMaxShootersName,
      &cfunc_EntityReachedMaxShooters,
      &CScrLuaMetatableFactory<Entity>::Instance(),
      kEntityLuaClassName,
      kEntityReachedMaxShootersHelpText
    );
    return &binder;
  }

  /**
   * Unwraps Lua callback context and forwards to
   * `cfunc_EntityReachedMaxShootersL`.
   */
  int cfunc_EntityReachedMaxShooters(
    lua_State* const luaContext
  )
  {
    return cfunc_EntityReachedMaxShootersL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Returns whether the current shooter count has reached the blueprint cap.
   */
  int cfunc_EntityReachedMaxShootersL(
    LuaPlus::LuaState* const state
  )
  {
    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 1, kEntityReachedMaxShootersHelpText);

    const LuaPlus::LuaObject entityObject(LuaPlus::LuaStackObject(state, 1));
    Entity* const entity = SCR_FromLua_Entity(entityObject, state);

    // An entity a script made has no blueprint, so no cap either.
    const bool reached = entity->BluePrint != nullptr &&
      static_cast<int>(entity->mShooters.Size()) >= entity->BluePrint->mDesiredShooterCap;
    lua_pushboolean(rawState, reached ? 1 : 0);
    return 1;
  }

  /**
   * Publishes the `Entity:GetOrientation()` Lua binder.
   */
  CScrLuaInitForm* func_EntityGetOrientation_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kEntityGetOrientationName,
      &cfunc_EntityGetOrientation,
      &CScrLuaMetatableFactory<Entity>::Instance(),
      kEntityLuaClassName,
      kEntityGetOrientationHelpText
    );
    return &binder;
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_EntityGetOrientationL`.
   */
  int cfunc_EntityGetOrientation(
    lua_State* const luaContext
  )
  {
    return cfunc_EntityGetOrientationL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Pushes the entity world orientation quaternion as one Lua object.
   */
  int cfunc_EntityGetOrientationL(
    LuaPlus::LuaState* const state
  )
  {
    moho::SCR_ExpectExactArgs(state, 1, kEntityGetOrientationHelpText);

    const LuaPlus::LuaObject entityObject(LuaPlus::LuaStackObject(state, 1));
    Entity* const entity = SCR_FromLua_Entity(entityObject, state);

    const moho::math::Quaternionf orientation = entity->mVarDat.mCurTransform.orient_;

    LuaPlus::LuaObject luaOrientation = SCR_ToLua<moho::math::Quaternion<float>>(state, orientation);
    luaOrientation.PushStack(state);
    return 1;
  }

  /**
   * Publishes the `Entity:GetHeading()` Lua binder.
   */
  CScrLuaInitForm* func_EntityGetHeading_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kEntityGetHeadingName,
      &cfunc_EntityGetHeading,
      &CScrLuaMetatableFactory<Entity>::Instance(),
      kEntityLuaClassName,
      kEntityGetHeadingHelpText
    );
    return &binder;
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_EntityGetHeadingL`.
   */
  int cfunc_EntityGetHeading(
    lua_State* const luaContext
  )
  {
    return cfunc_EntityGetHeadingL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Computes one yaw heading from the entity world orientation quaternion.
   */
  int cfunc_EntityGetHeadingL(
    LuaPlus::LuaState* const state
  )
  {
    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 1, kEntityGetHeadingHelpText);

    const LuaPlus::LuaObject entityObject(LuaPlus::LuaStackObject(state, 1));
    Entity* const entity = SCR_FromLua_Entity(entityObject, state);

    // `(z*x + w*y) * 2` over `1 - (y*y + x*x) * 2` -- into a float `fpatan`
    // stored as float. The denominator summed z*z + y*y, which agrees only for
    // a level orientation; a structure on a slope reported a heading off by
    // ~1e-4 rad (replay 26935800 beat 618, UEF build effect).
    const moho::math::Quaternionf& orientation = entity->mVarDat.mCurTransform.orient_;
    const float numerator = ((orientation.z * orientation.x) + (orientation.w * orientation.y)) * 2.0f;
    const float denominator = 1.0f - (((orientation.y * orientation.y) + (orientation.x * orientation.x)) * 2.0f);
    const float heading = fa::atan2f(numerator, denominator);
    lua_pushnumber(rawState, heading);
    return 1;
  }

  /**
   * Publishes the `Entity:GetScale()` Lua binder.
   */
  CScrLuaInitForm* func_EntityGetScale_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kEntityGetScaleName,
      &cfunc_EntityGetScale,
      &CScrLuaMetatableFactory<Entity>::Instance(),
      kEntityLuaClassName,
      kEntityGetScaleHelpText
    );
    return &binder;
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_EntityGetScaleL`.
   */
  int cfunc_EntityGetScale(
    lua_State* const luaContext
  )
  {
    return cfunc_EntityGetScaleL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Pushes the current draw scale as `(sx, sy, sz)`.
   */
  int cfunc_EntityGetScaleL(
    LuaPlus::LuaState* const state
  )
  {
    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 1, kEntityGetScaleHelpText);

    const LuaPlus::LuaObject entityObject(LuaPlus::LuaStackObject(state, 1));
    Entity* const entity = SCR_FromLua_Entity(entityObject, state);
    moho::math::Vector3f drawScale{};
    (void)CopyEntityDrawScaleToVector(&drawScale, entity);
    lua_pushnumber(rawState, drawScale.x);
    lua_pushnumber(rawState, drawScale.y);
    lua_pushnumber(rawState, drawScale.z);
    return 3;
  }

  /**
   * Publishes the `Entity:AddLocalImpulse(...)` Lua binder.
   */
  CScrLuaInitForm* func_EntityAddLocalImpulse_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kEntityAddLocalImpulseName,
      &cfunc_EntityAddLocalImpulse,
      &CScrLuaMetatableFactory<Entity>::Instance(),
      kEntityLuaClassName,
      kEntityAddLocalImpulseHelpText
    );
    return &binder;
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_EntityAddLocalImpulseL`.
   */
  int cfunc_EntityAddLocalImpulse(
    lua_State* const luaContext
  )
  {
    return cfunc_EntityAddLocalImpulseL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Forwards local impulse+point to entity physics body state when present.
   */
  int cfunc_EntityAddLocalImpulseL(
    LuaPlus::LuaState* const state
  )
  {
    moho::SCR_ExpectExactArgs(state, 7, kEntityAddLocalImpulseHelpText);

    const LuaPlus::LuaObject entityObject(LuaPlus::LuaStackObject(state, 1));
    Entity* const entity = SCR_FromLua_Entity(entityObject, state);
    const moho::math::Vector3f localImpulse{
      ReadLuaNumberArgument(state, 2),
      ReadLuaNumberArgument(state, 3),
      ReadLuaNumberArgument(state, 4),
    };
    const moho::math::Vector3f localPoint{
      ReadLuaNumberArgument(state, 5),
      ReadLuaNumberArgument(state, 6),
      ReadLuaNumberArgument(state, 7),
    };

    moho::SPhysBody* const body = entity->mPhysBody;
    if (body != nullptr) {
      body->AddLocalImpulse(localImpulse, localPoint);
    }

    return 0;
  }

  /**
   * Publishes the `Entity:AddWorldImpulse(...)` Lua binder.
   */
  CScrLuaInitForm* func_EntityAddWorldImpulse_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kEntityAddWorldImpulseName,
      &cfunc_EntityAddWorldImpulse,
      &CScrLuaMetatableFactory<Entity>::Instance(),
      kEntityLuaClassName,
      kEntityAddWorldImpulseHelpText
    );
    return &binder;
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_EntityAddWorldImpulseL`.
   */
  int cfunc_EntityAddWorldImpulse(
    lua_State* const luaContext
  )
  {
    return cfunc_EntityAddWorldImpulseL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Applies one world-space impulse at one world-space point to entity physics
   * body state when present.
   */
  int cfunc_EntityAddWorldImpulseL(
    LuaPlus::LuaState* const state
  )
  {
    moho::SCR_ExpectExactArgs(state, 7, kEntityAddWorldImpulseHelpText);

    const LuaPlus::LuaObject entityObject(LuaPlus::LuaStackObject(state, 1));
    Entity* const entity = SCR_FromLua_Entity(entityObject, state);
    const moho::math::Vector3f impulse{
      ReadLuaNumberArgument(state, 2),
      ReadLuaNumberArgument(state, 3),
      ReadLuaNumberArgument(state, 4),
    };
    const moho::math::Vector3f worldPoint{
      ReadLuaNumberArgument(state, 5),
      ReadLuaNumberArgument(state, 6),
      ReadLuaNumberArgument(state, 7),
    };
    entity->AddWorldImpulse(impulse, worldPoint);

    return 0;
  }

  /**
   * Publishes the `Entity:SetMesh(meshBp, keepActor)` Lua binder.
   */
  CScrLuaInitForm* func_EntitySetMesh_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kEntitySetMeshName,
      &cfunc_EntitySetMesh,
      &CScrLuaMetatableFactory<Entity>::Instance(),
      kEntityLuaClassName,
      kEntitySetMeshHelpText
    );
    return &binder;
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_EntitySetMeshL`.
   */
  int cfunc_EntitySetMesh(
    lua_State* const luaContext
  )
  {
    return cfunc_EntitySetMeshL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Resolves mesh id + keep-actor flag and dispatches to `Entity::SetMesh`.
   */
  int cfunc_EntitySetMeshL(
    LuaPlus::LuaState* const state
  )
  {
    lua_State* const rawState = state->m_state;
    const int argumentCount = lua_gettop(rawState);
    if (argumentCount < 2 || argumentCount > 3) {
      LuaPlus::LuaState::Error(
        state, "%s\n  accepts %d to %d arguments, but received %d", kEntitySetMeshHelpText, 2, 3, argumentCount
      );
    }

    lua_settop(rawState, 3);

    const LuaPlus::LuaObject entityObject(LuaPlus::LuaStackObject(state, 1));
    Entity* const entity = SCR_FromLua_Entity(entityObject, state);

    LuaPlus::LuaStackObject meshArg(state, 2);
    const char* meshName = lua_tostring(rawState, 2);
    if (meshName == nullptr) {
      meshArg.TypeError("string");
      meshName = "";
    }

    const fa::string meshResourcePath(meshName);
    const std::string meshPathStd = meshResourcePath.to_std();
    if (!meshPathStd.contains("<none>")) {
      const bool keepActor = LuaPlus::LuaStackObject(state, 3).GetBoolean();
      const bool allowExplicitPlaceholder = !keepActor;

      fa::string normalizedPath;
      scfa::STR_CopyFilename(&normalizedPath, &meshResourcePath);

      RResId meshResourceId{};
      meshResourceId.name = normalizedPath;
      entity->SetMesh(meshResourceId, nullptr, allowExplicitPlaceholder);

      if (!meshResourcePath.empty() && entity->mVarDat.mScmResource.get() == nullptr) {
        LuaPlus::LuaState::Error(state, "SetMesh gave error: %s", meshResourcePath.raw_data_unsafe());
      }
    }

    return 0;
  }

  /**
   * Publishes the `Entity:SetScale(s)` / `Entity:SetScale(sx,sy,sz)` Lua binder.
   */
  CScrLuaInitForm* func_EntitySetScale_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kEntitySetScaleName,
      &cfunc_EntitySetScale,
      &CScrLuaMetatableFactory<Entity>::Instance(),
      kEntityLuaClassName,
      kEntitySetScaleHelpText
    );
    return &binder;
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_EntitySetScaleL`.
   */
  int cfunc_EntitySetScale(
    lua_State* const luaContext
  )
  {
    return cfunc_EntitySetScaleL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Applies non-uniform draw scale override and returns `self`.
   */
  int cfunc_EntitySetScaleL(
    LuaPlus::LuaState* const state
  )
  {
    lua_State* const rawState = state->m_state;
    const int argumentCount = lua_gettop(rawState);
    if (argumentCount != 2 && argumentCount != 4) {
      LuaPlus::LuaState::Error(
        state, "Wrong argument count for Entity:SetScale expected 2 or 4 but received %d", argumentCount
      );
    }

    const LuaPlus::LuaObject entityObject(LuaPlus::LuaStackObject(state, 1));
    Entity* const entity = SCR_FromLua_Entity(entityObject, state);

    float scaleX = 0.0f;
    float scaleY = 0.0f;
    float scaleZ = 0.0f;
    if (argumentCount == 2) {
      LuaPlus::LuaStackObject uniformArg(state, 2);
      if (lua_type(rawState, 2) != LUA_TNUMBER) {
        uniformArg.TypeError("number");
      }
      const float uniform = static_cast<float>(lua_tonumber(rawState, 2));
      scaleX = uniform;
      scaleY = uniform;
      scaleZ = uniform;
    } else {
      LuaPlus::LuaStackObject scaleXArg(state, 2);
      if (lua_type(rawState, 2) != LUA_TNUMBER) {
        scaleXArg.TypeError("number");
      }
      scaleX = static_cast<float>(lua_tonumber(rawState, 2));

      LuaPlus::LuaStackObject scaleYArg(state, 3);
      if (lua_type(rawState, 3) != LUA_TNUMBER) {
        scaleYArg.TypeError("number");
      }
      scaleY = static_cast<float>(lua_tonumber(rawState, 3));

      LuaPlus::LuaStackObject scaleZArg(state, 4);
      if (lua_type(rawState, 4) != LUA_TNUMBER) {
        scaleZArg.TypeError("number");
      }
      scaleZ = static_cast<float>(lua_tonumber(rawState, 4));
    }

    const moho::math::Vector3f drawScale{scaleX, scaleY, scaleZ};
    (void)SetEntityDrawScaleAndRelinkCoordNode(entity, &drawScale);

    entity->mLuaObj.PushStack(state);
    return 1;
  }

  /**
   * Publishes the `Entity:AddManualScroller(scrollSpeed1, scrollSpeed2)` Lua
   * binder.
   */
  CScrLuaInitForm* func_EntityAddManualScroller_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kEntityAddManualScrollerName,
      &cfunc_EntityAddManualScroller,
      &CScrLuaMetatableFactory<Entity>::Instance(),
      kEntityLuaClassName,
      kEntityAddManualScrollerHelpText
    );
    return &binder;
  }

  /**
   * Unwraps Lua callback context and forwards to
   * `cfunc_EntityAddManualScrollerL`.
   */
  int cfunc_EntityAddManualScroller(
    lua_State* const luaContext
  )
  {
    return cfunc_EntityAddManualScrollerL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Installs one manual texture-scroller definition on the entity and keeps
   * Lua stack shape compatible with original callback lane.
   */
  int cfunc_EntityAddManualScrollerL(
    LuaPlus::LuaState* const state
  )
  {
    moho::SCR_ExpectExactArgs(state, 3, kEntityAddManualScrollerHelpText);

    const LuaPlus::LuaObject entityObject(LuaPlus::LuaStackObject(state, 1));
    Entity* const entity = SCR_FromLua_Entity(entityObject, state);
    SScroller definition;
    definition.mType = SCROLLTYPE_Manual;
    definition.mPingSpeed1 = ReadLuaNumberArgument(state, 2);
    definition.mPongSpeed1 = ReadLuaNumberArgument(state, 3);
    entity->ChangeScroller(definition);

    return 1;
  }

  /**
   * Publishes the `Entity:AddThreadScroller(sideDist, scrollMult)` Lua binder.
   */
  CScrLuaInitForm* func_EntityAddThreadScroller_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kEntityAddThreadScrollerName,
      &cfunc_EntityAddThreadScroller,
      &CScrLuaMetatableFactory<Entity>::Instance(),
      kEntityLuaClassName,
      kEntityAddThreadScrollerHelpText
    );
    return &binder;
  }

  /**
   * Unwraps Lua callback context and forwards to
   * `cfunc_EntityAddThreadScrollerL`.
   */
  int cfunc_EntityAddThreadScroller(
    lua_State* const luaContext
  )
  {
    return cfunc_EntityAddThreadScrollerL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Installs one threaded texture-scroller definition on the entity.
   */
  int cfunc_EntityAddThreadScrollerL(
    LuaPlus::LuaState* const state
  )
  {
    moho::SCR_ExpectExactArgs(state, 3, kEntityAddThreadScrollerHelpText);

    const LuaPlus::LuaObject entityObject(LuaPlus::LuaStackObject(state, 1));
    Entity* const entity = SCR_FromLua_Entity(entityObject, state);
    SScroller definition;
    definition.mType = SCROLLTYPE_MotionDerived;
    definition.mSideDist = ReadLuaNumberArgument(state, 2);
    definition.mScrollMult = ReadLuaNumberArgument(state, 3);
    entity->ChangeScroller(definition);

    return 1;
  }

  /**
   * Publishes the eight-parameter ping-pong scroller Lua binder.
   */
  CScrLuaInitForm* func_EntityAddPingPongScroller_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kEntityAddPingPongScrollerName,
      &cfunc_EntityAddPingPongScroller,
      &CScrLuaMetatableFactory<Entity>::Instance(),
      kEntityLuaClassName,
      kEntityAddPingPongScrollerHelpText
    );
    return &binder;
  }

  /**
   * Unwraps Lua callback context and forwards to
   * `cfunc_EntityAddPingPongScrollerL`.
   */
  int cfunc_EntityAddPingPongScroller(
    lua_State* const luaContext
  )
  {
    return cfunc_EntityAddPingPongScrollerL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Installs one ping-pong texture-scroller definition on the entity.
   */
  int cfunc_EntityAddPingPongScrollerL(
    LuaPlus::LuaState* const state
  )
  {
    moho::SCR_ExpectExactArgs(state, 9, kEntityAddPingPongScrollerHelpText);

    const LuaPlus::LuaObject entityObject(LuaPlus::LuaStackObject(state, 1));
    Entity* const entity = SCR_FromLua_Entity(entityObject, state);
    SScroller definition;
    definition.mType = SCROLLTYPE_PingPong;
    definition.mPingSpeed1 = ReadLuaNumberArgument(state, 3);
    definition.mPongSpeed1 = ReadLuaNumberArgument(state, 5);
    definition.mPingSpeed2 = ReadLuaNumberArgument(state, 7);
    definition.mPongSpeed2 = ReadLuaNumberArgument(state, 9);
    definition.mScroll1.x = ReadLuaNumberArgument(state, 2);
    definition.mScroll1.y = ReadLuaNumberArgument(state, 6);
    definition.mScroll2.x = ReadLuaNumberArgument(state, 4);
    definition.mScroll2.y = ReadLuaNumberArgument(state, 8);
    entity->ChangeScroller(definition);

    return 1;
  }

  /**
   * Publishes the `Entity:RemoveScroller()` Lua binder.
   */
  CScrLuaInitForm* func_EntityRemoveScroller_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kEntityRemoveScrollerName,
      &cfunc_EntityRemoveScroller,
      &CScrLuaMetatableFactory<Entity>::Instance(),
      kEntityLuaClassName,
      kEntityRemoveScrollerHelpText
    );
    return &binder;
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_EntityRemoveScrollerL`.
   */
  int cfunc_EntityRemoveScroller(
    lua_State* const luaContext
  )
  {
    return cfunc_EntityRemoveScrollerL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Replaces entity scroller state with one neutral/no-op definition.
   */
  int cfunc_EntityRemoveScrollerL(
    LuaPlus::LuaState* const state
  )
  {
    moho::SCR_ExpectExactArgs(state, 1, kEntityRemoveScrollerHelpText);

    const LuaPlus::LuaObject entityObject(LuaPlus::LuaStackObject(state, 1));
    Entity* const entity = SCR_FromLua_Entity(entityObject, state);
    entity->ChangeScroller(SScroller{});
    return 1;
  }

  /**
   * Publishes the `Entity:Destroy()` Lua binder.
   */
  CScrLuaInitForm* func_EntityDestroy_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kEntityDestroyName,
      &cfunc_EntityDestroy,
      &CScrLuaMetatableFactory<Entity>::Instance(),
      kEntityLuaClassName,
      kEntityDestroyHelpText
    );
    return &binder;
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_EntityDestroyL`.
   */
  int cfunc_EntityDestroy(
    lua_State* const luaContext
  )
  {
    return cfunc_EntityDestroyL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Resolves optional entity arg, logs script-side destroy request, and queues
   * entity destruction when present.
   */
  int cfunc_EntityDestroyL(
    LuaPlus::LuaState* const state
  )
  {
    moho::SCR_ExpectExactArgs(state, 1, kEntityDestroyHelpText);

    const LuaPlus::LuaObject entityObject(LuaPlus::LuaStackObject(state, 1));
    Entity* const entity = SCR_FromLua_EntityOpt(entityObject);
    if (entity != nullptr) {
      if (entity->SimulationRef != nullptr) {
        entity->SimulationRef->Logf(
          "Entity:Destroy() called from script, id=0x%08x.\n", static_cast<unsigned int>(entity->id_)
        );
      }
      entity->Destroy();
    }

    return 1;
  }

  /**
   * Publishes the `Entity:BeenDestroyed()` Lua binder.
   */
  CScrLuaInitForm* func_EntityBeenDestroyed_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kEntityBeenDestroyedName,
      &cfunc_EntityBeenDestroyed,
      &CScrLuaMetatableFactory<Entity>::Instance(),
      kEntityLuaClassName,
      kEntityBeenDestroyedHelpText
    );
    return &binder;
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_EntityBeenDestroyedL`.
   */
  int cfunc_EntityBeenDestroyed(
    lua_State* const luaContext
  )
  {
    return cfunc_EntityBeenDestroyedL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Returns `true` when the entity handle is nil/invalid or destroy-queued.
   */
  int cfunc_EntityBeenDestroyedL(
    LuaPlus::LuaState* const state
  )
  {
    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 1, kEntityBeenDestroyedHelpText);

    const LuaPlus::LuaObject entityObject(LuaPlus::LuaStackObject(state, 1));
    Entity* const entity = SCR_FromLua_EntityOpt(entityObject);
    const bool beenDestroyed = (entity == nullptr) || (entity->DestroyQueuedFlag != 0u);
    lua_pushboolean(rawState, beenDestroyed ? 1 : 0);
    return 1;
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_EntityKillL`.
   */
  int cfunc_EntityKill(
    lua_State* const luaContext
  )
  {
    return cfunc_EntityKillL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Publishes the `Entity:Kill(instigator, type, excessDamageRatio)` Lua
   * binder.
   */
  CScrLuaInitForm* func_EntityKill_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kEntityKillName,
      &cfunc_EntityKill,
      &CScrLuaMetatableFactory<Entity>::Instance(),
      kEntityLuaClassName,
      kEntityKillHelpText
    );
    return &binder;
  }

  /**
   * Resolves `(self, [instigator], [killType], [excessDamageRatio])`,
   * dispatches `Entity::Kill`, and updates realtime kill stat lanes.
   */
  int cfunc_EntityKillL(
    LuaPlus::LuaState* const state
  )
  {
    lua_State* const rawState = state->m_state;
    const int argumentCount = lua_gettop(rawState);
    if (argumentCount < 1 || argumentCount > 4) {
      LuaPlus::LuaState::Error(
        state, "%s\n  accepts %d to %d arguments, but received %d", kEntityKillHelpText, 1, 4, argumentCount
      );
    }

    const LuaPlus::LuaObject entityObject(LuaPlus::LuaStackObject(state, 1));
    Entity* const entity = SCR_FromLua_Entity(entityObject, state);

    Entity* instigator = nullptr;
    if (argumentCount > 1 && lua_type(rawState, 2) != LUA_TNIL) {
      const LuaPlus::LuaObject instigatorObject(LuaPlus::LuaStackObject(state, 2));
      instigator = SCR_FromLua_EntityOpt(instigatorObject);
    }

    // Changed in our engine implementation: a nil argument is one that wasn't given.
    const bool nilIsLeftOut = SCFA_IsSimFixActive(EScfaSimFix::UnitRuleFixes);
    const auto given = [&](const int argument) {
      return argumentCount >= argument && !(nilIsLeftOut && lua_type(rawState, argument) == LUA_TNIL);
    };

    const char* killType = "";
    if (given(3)) {
      LuaPlus::LuaStackObject killTypeArg(state, 3);
      killType = lua_tostring(rawState, 3);
      if (killType == nullptr) {
        killTypeArg.TypeError("string");
        killType = "";
      }
    }

    float excessDamageRatio = 0.0f;
    if (given(4)) {
      LuaPlus::LuaStackObject excessDamageRatioArg(state, 4);
      if (lua_type(rawState, 4) != LUA_TNUMBER) {
        excessDamageRatioArg.TypeError("number");
      }
      excessDamageRatio = static_cast<float>(lua_tonumber(rawState, 4));
    }

    if (entity != nullptr && entity->mVarDat.mIsDead != 0u) {
      return 0;
    }

    Entity* const instigatorWithArmy = (instigator != nullptr && instigator->ArmyRef != nullptr) ? instigator : nullptr;
    entity->Kill(instigatorWithArmy, killType, excessDamageRatio);

    Unit* const instigatorUnit = (instigator != nullptr) ? instigator->IsUnit() : nullptr;
    if (instigatorUnit != nullptr && (entity->IsUnit() != nullptr || entity->IsProjectile() != nullptr)) {
      bool shouldAwardKillCounter = true;
      if (entity->IsBeingBuilt()) {
        shouldAwardKillCounter = false;
      }
      if (entity->IsInCategory(kEntityKillBenignCategoryName)) {
        shouldAwardKillCounter = false;
      }
      if (entity->ArmyRef == instigator->ArmyRef) {
        shouldAwardKillCounter = false;
      }

      if (shouldAwardKillCounter) {
        const int defaultCounterValue = 0;
        StatItem* const killCounterStat = instigatorUnit->GetStat(kEntityKillCounterStatName, defaultCounterValue);
        AddStatCounter(killCounterStat, 1L);
      }

      UpdateEntityKillRealtimeStats(entity, instigator);
    }

    return 0;
  }

  /**
   * Publishes the `Entity:SetDrawScale(size)` Lua binder.
   */
  CScrLuaInitForm* func_EntitySetDrawScale_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kEntitySetDrawScaleName,
      &cfunc_EntitySetDrawScale,
      &CScrLuaMetatableFactory<Entity>::Instance(),
      kEntityLuaClassName,
      kEntitySetDrawScaleHelpText
    );
    return &binder;
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_EntitySetDrawScaleL`.
   */
  int cfunc_EntitySetDrawScale(
    lua_State* const luaContext
  )
  {
    return cfunc_EntitySetDrawScaleL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Resolves `(entity, size)`, updates uniform draw scale, and requeues the
   * entity in the sim coord-update list.
   */
  int cfunc_EntitySetDrawScaleL(
    LuaPlus::LuaState* const state
  )
  {
    if (!state || !state->m_state) {
      return 0;
    }

    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 2, kEntitySetDrawScaleHelpText);

    const LuaPlus::LuaObject entityObject(LuaPlus::LuaStackObject(state, 1));
    Entity* const entity = SCR_FromLua_Entity(entityObject, state);

    LuaPlus::LuaStackObject scaleArg(state, 2);
    if (lua_type(rawState, 2) != LUA_TNUMBER) {
      scaleArg.TypeError("number");
    }

    const float drawScaleScalar = static_cast<float>(lua_tonumber(rawState, 2));
    const moho::math::Vector3f drawScale{drawScaleScalar, drawScaleScalar, drawScaleScalar};
    (void)SetEntityDrawScaleAndRelinkCoordNode(entity, &drawScale);
    return 0;
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_EntityFallDownL`.
   */
  int cfunc_EntityFallDown(
    lua_State* const luaContext
  )
  {
    return cfunc_EntityFallDownL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Reads one entity argument, creates one `MotorFallDown` motor bound to the
   * Lua state, sets it on the entity, and returns the motor Lua object.
   */
  int cfunc_EntityFallDownL(
    LuaPlus::LuaState* const state
  )
  {
    if (!state || !state->m_state) {
      return 0;
    }

    moho::SCR_ExpectExactArgs(state, 1, kEntityFallDownHelpText);

    const LuaPlus::LuaObject entityObject(LuaPlus::LuaStackObject(state, 1));
    Entity* const entity = SCR_FromLua_Entity(entityObject, state);

    MotorFallDown* const motor = new MotorFallDown(state);
    motor->mLuaObj.PushStack(state);

    fa::auto_ptr<Motor> motorOwnership(motor);
    entity->SetMotor(motorOwnership);
    return 1;
  }

  /**
   * Publishes the `Entity:FallDown(dx,dy,dz,force)` Lua binder.
   */
  CScrLuaInitForm* func_EntityFallDown_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kEntityFallDownName,
      &cfunc_EntityFallDown,
      &CScrLuaMetatableFactory<Entity>::Instance(),
      kEntityLuaClassName,
      kEntityFallDownHelpText
    );
    return &binder;
  }

  /**
   * Unwraps Lua callback context and forwards to `cfunc_EntitySinkAwayL`.
   */
  int cfunc_EntitySinkAway(
    lua_State* const luaContext
  )
  {
    return cfunc_EntitySinkAwayL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Reads `(entity, sinkDeltaY)`, creates one `MotorSinkAway` motor bound to the Lua state and sink velocity, sets it
   * on the entity, and returns the motor Lua object.
   */
  int cfunc_EntitySinkAwayL(
    LuaPlus::LuaState* const state
  )
  {
    if (!state || !state->m_state) {
      return 0;
    }

    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 2, kEntitySinkAwayHelpText);

    const LuaPlus::LuaObject entityObject(LuaPlus::LuaStackObject(state, 1));
    Entity* const entity = SCR_FromLua_Entity(entityObject, state);

    LuaPlus::LuaStackObject sinkArg(state, 2);
    if (lua_type(rawState, 2) != LUA_TNUMBER) {
      LuaPlus::LuaStackObject::TypeError(&sinkArg, "number");
    }
    const float sinkDeltaY = static_cast<float>(lua_tonumber(rawState, 2));

    MotorSinkAway* const motor = new MotorSinkAway(state, sinkDeltaY);
    motor->mLuaObj.PushStack(state);

    fa::auto_ptr<Motor> motorOwnership(motor);
    entity->SetMotor(motorOwnership);
    return 1;
  }

  /**
   * Publishes the `Entity:SinkAway(vy)` Lua binder.
   */
  CScrLuaInitForm* func_EntitySinkAway_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kEntitySinkAwayName,
      &cfunc_EntitySinkAway,
      &CScrLuaMetatableFactory<Entity>::Instance(),
      kEntityLuaClassName,
      kEntitySinkAwayHelpText
    );
    return &binder;
  }

  /**
   * Unwraps the Lua callback context and forwards to `cfunc_EntityPushOverL`.
   */
  int cfunc_EntityPushOver(
    lua_State* const luaContext
  )
  {
    return cfunc_EntityPushOverL(moho::SCR_ResolveBindingState(luaContext));
  }

  /**
   * Implements `Entity:PushOver(nx, ny, nz, depth)`. Reads the entity plus one push direction (nx,ny,nz) scaled by
   * depth.
   */
  int cfunc_EntityPushOverL(
    LuaPlus::LuaState* const state
  )
  {
    lua_State* const rawState = state->m_state;
    moho::SCR_ExpectExactArgs(state, 5, kEntityPushOverHelpText);

    const LuaPlus::LuaObject entityObject(LuaPlus::LuaStackObject(state, 1));
    Entity* const entity = SCR_FromLua_Entity(entityObject, state);

    LuaPlus::LuaStackObject nxArg(state, 2);
    if (lua_type(rawState, 2) != LUA_TNUMBER) {
      LuaPlus::LuaStackObject::TypeError(&nxArg, "number");
    }
    const float pushNormalX = static_cast<float>(lua_tonumber(rawState, 2));

    LuaPlus::LuaStackObject nyArg(state, 3);
    if (lua_type(rawState, 3) != LUA_TNUMBER) {
      LuaPlus::LuaStackObject::TypeError(&nyArg, "number");
    }
    const float pushNormalY = static_cast<float>(lua_tonumber(rawState, 3));

    LuaPlus::LuaStackObject nzArg(state, 4);
    if (lua_type(rawState, 4) != LUA_TNUMBER) {
      LuaPlus::LuaStackObject::TypeError(&nzArg, "number");
    }
    const float pushNormalZ = static_cast<float>(lua_tonumber(rawState, 4));

    LuaPlus::LuaStackObject depthArg(state, 5);
    if (lua_type(rawState, 5) != LUA_TNUMBER) {
      LuaPlus::LuaStackObject::TypeError(&depthArg, "number");
    }
    const float pushDepth = static_cast<float>(lua_tonumber(rawState, 5));

    VTransform tran = entity->GetCurrentTransform();
    const VTransform boneTip = entity->GetBoneWorldTransform(-1);

    float targetY = (pushDepth * pushNormalY) + boneTip.pos_.y;
    const float targetZ = (pushDepth * pushNormalZ) + boneTip.pos_.z;
    if (tran.pos_.y > targetY) {
      targetY = tran.pos_.y;
    }

    moho::math::Vector3f pushedUp{
      ((pushDepth * pushNormalX) + boneTip.pos_.x) - tran.pos_.x,
      targetY - tran.pos_.y,
      targetZ - tran.pos_.z,
    };

    if (moho::math::Vector3f::Normalize(&pushedUp) != 0.0f) {
      const moho::math::Quaternionf o = tran.orient_;

      // Local up-axis from the current orientation.
      const moho::math::Vector3f currentUp{
        // Column 1 of the rotation matrix - the local up axis - in the
        // scalar-first form: (2(xy-wz), 1-2(x*x+z*z), 2(yz+wx)). Identical to
        // the sibling extraction further down this file and to
        // `QuaternionExtractYAxisColumn`. The previous spelling carried a `w*w`
        // diagonal term.
        ((o.y * o.x) - (o.w * o.z)) * 2.0f,
        1.0f - (((o.z * o.z) + (o.x * o.x)) * 2.0f),
        ((o.z * o.y) + (o.w * o.x)) * 2.0f,
      };

      moho::math::Quaternionf tiltDelta{};
      BuildTiltShortestArcDelta(pushedUp, &tiltDelta, currentUp);

      // `tiltDelta * o`, scalar-first, inlined with its own add grouping -- the
      // `delta.w` term joins the first sum and the `o.w` term comes third.
      const moho::math::Quaternionf& d = tiltDelta;
      tran.orient_.w = (((d.w * o.w) - (d.x * o.x)) - (d.y * o.y)) - (d.z * o.z);
      tran.orient_.x = (((d.y * o.z) + (d.w * o.x)) + (d.x * o.w)) - (d.z * o.y);
      tran.orient_.y = (((d.z * o.x) + (d.w * o.y)) + (d.y * o.w)) - (d.x * o.z);
      tran.orient_.z = (((d.x * o.y) + (d.w * o.z)) + (d.z * o.w)) - (d.y * o.x);
      NormalizeQuatInPlace(&tran.orient_);
      entity->SetPendingTransform(tran, 1.0f);
    }
    return 0;
  }

  /**
   * Publishes the `Entity:PushOver(nx, ny, nz, depth)` Lua binder form.
   */
  CScrLuaInitForm* func_EntityPushOver_LuaFuncDef()
  {
    static CScrLuaBinder binder(
      moho::SCR_SimLuaInitSet(),
      kEntityPushOverName,
      &cfunc_EntityPushOver,
      &CScrLuaMetatableFactory<Entity>::Instance(),
      kEntityLuaClassName,
      kEntityPushOverHelpText
    );
    return &binder;
  }
} // namespace moho

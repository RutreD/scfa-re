// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include "scfa/core/containers/FastVector.h"
#include "scfa/core/reflection/Reflection.h"
#include "legacy/containers/String.h"
#include "legacy/containers/Vector.h"
#include "lua/LuaObject.h"
#include "moho/entity/EntityCategoryReflection.h"
#include "moho/script/CScriptObject.h"
#include "moho/entity/Entity.h"

namespace LuaPlus
{
  class LuaState;
} // namespace LuaPlus
struct lua_State;

namespace scfa
{
  class RRef;
  class RType;
  class ReadArchive;
  class WriteArchive;
  class SerConstructResult;
} // namespace scfa

namespace moho
{
  template <class T>
  struct WeakPtr;

  class CArmyImpl;
  class CUnitCommand;
  class CScrLuaInitForm;
  class CSquad;
  class Entity;
  class IArmy;
  class SimArmy;
  class Sim;
  class Unit;
  enum class ESquadClass : std::int32_t;
  enum EUnitState : std::int32_t;
  enum EAlliance : std::int32_t;
  enum ECompareType : std::int32_t;

  /**
   * An AI platoon: a named group of squads (`mSquadList`) owned by one army,
   * scripted through `/lua/platoon.lua`. Every unit the platoon holds is in
   * exactly one of its squads.
   */
  class CPlatoon : public CScriptObject, public InstanceCounter<CPlatoon>
  {
  public:
    inline static scfa::RType* sType = nullptr;

    /**
     * Allocates one platoon and runs the scripted constructor with
     * the given name and AI plan.
     */
    static CPlatoon* Create(Sim* sim, CArmyImpl* army, const char* platoonName, const char* aiPlan);

    /**
     * Serializer construction: empty squads and names, zero stats, and no
     * `OnCreate` script call.
     */
    CPlatoon();

    /**
     * Binds the `/lua/platoon.lua` class, stores the name and plan, and calls
     * the script's `OnCreate(plan)`.
     */
    CPlatoon(Sim* sim, CArmyImpl* army, const char* platoonName, const char* aiPlan);

    /**
     * Allocates one default platoon and hands it to the serializer as an
     * unowned reference.
     */
    static void MemberConstruct(
      scfa::ReadArchive& archive,
      int version,
      const scfa::RRef& ownerRef,
      scfa::SerConstructResult& result
    );

    /**
     * Deletes every squad and returns the squad list to its inline storage;
     * the `InstanceCounter<CPlatoon>` base takes the count back.
     */
    ~CPlatoon() override;

    [[nodiscard]] scfa::RType* GetClass() const override;

    scfa::RRef GetDerivedObjectRef() override;

    /**
     * Returns whether the selected squad class (or, for the all-classes
     * selector, any assigned class) has a live unit in `state`.
     */
    static bool SquadHasState(ESquadClass squadClass, CPlatoon* platoon, EUnitState state);

    /**
     * Returns whether any squad holds `unit`.
     */
    bool IsInPlatoon(const Unit* unit) const;

    /**
     * Returns the class of the first squad holding `unit`, or
     * `SQUADCLASS_Unassigned` when none does.
     */
    ESquadClass GetSquadClass(const Unit* unit) const;

    /**
     * Adds `units` to `squad` and drops the cached Lua unit list.
     */
    void AppendUnitsToSquad(CSquad* squad, const EntitySetTemplate<Unit>& units);

    /**
     * Adds `units` to the squad of class `squadClass`, if there is one, and
     * drops the cached Lua unit list either way.
     */
    void AppendUnitsToSquad(ESquadClass squadClass, const EntitySetTemplate<Unit>& units);

    /**
     * Wraps `unit` in a one-unit set and adds it to the squad of class
     * `squadClass`.
     */
    void AppendUnitToSquad(ESquadClass squadClass, Unit* unit);

    /**
     * Returns the first squad of class `squadClass`, or null. The squad pointers themselves are never null-tested.
     * Inlined at almost every lookup in CPlatoon.cpp: a scan comparing each squad's class, then a test of the result.
     */
    [[nodiscard]] CSquad* GetSquad(ESquadClass squadClass) const;

    /**
     * Returns the union of every squad's units as a new set (built in the caller's return slot, `ret 4`). Empty squads
     * are skipped; each other squad's units are copied out and range-added.
     */
    [[nodiscard]] EntitySetTemplate<Unit> GetPlatoonUnits() const;

    /**
     * Scans the recon-DB blip list for live, category-matching, alliance-matching units and returns the one that best
     * satisfies `cmpType` relative to `pos` (nearest / furthest / highest build-value / least-defended).
     */
    [[nodiscard]] Unit* FindClosestUnitToPos(
      EntityCategorySet* category,
      ECompareType cmpType,
      ESquadClass squadClass,
      EAlliance alliance,
      bool canAttack,
      const moho::math::Vector3f& pos
    );

    /**
     * Resolves the squad for `squadClass`, and when that squad has a non-zero center delegates to
     * `FindClosestUnitToPos` using the squad center as the reference point; otherwise returns null.
     */
    [[nodiscard]] Unit* FindClosestUnit(
      EntityCategorySet* category,
      ECompareType cmpType,
      ESquadClass squadClass,
      EAlliance alliance,
      bool canAttack
    );

    /**
     * Resolves the squad for `squadClass`, gathers units within `radius` of `center`, and returns the attackable
     * candidate with the best (lowest) priority rank against that squad's target-category list.
     */
    [[nodiscard]] Unit* FindPrioritizedUnit(
      ESquadClass squadClass,
      EAlliance alliance,
      bool canAttack,
      const moho::math::Vector3f& center,
      float radius
    );

    /**
     * Replaces the target-priority list of the squad of class `squadClass`, if
     * there is one.
     */
    void SetPrioritizedTargetList(ESquadClass squadClass, const fa::vector<EntityCategorySet>& categories);

    /**
     * Counts the live units of blueprint `blueprintId` in the unassigned
     * squad, or 0 when there is none.
     */
    [[nodiscard]] int CountUnassignedUnitsWithBP(const char* blueprintId);

    /**
     * Counts the live units in `categorySet` in the unassigned squad, or 0
     * when there is none.
     */
    [[nodiscard]] int CountUnassignedUnitsInCategory(const EntityCategorySet* categorySet);

    /**
     * Returns the number of units across all squads (squad pointers are not null-tested). No direct caller; the brain's
     * `GetPlatoonsList` inlines the same sum.
     */
    [[nodiscard]] int CountUnits() const;

    /**
     * Adds up to `maxCount` live units of blueprint `blueprintId` from the
     * unassigned squad to `outUnits`. No-op when there is no unassigned squad.
     */
    void GetUnassignedUnitsWithBP(const char* blueprintId, int maxCount, EntitySetTemplate<Unit>& outUnits);

    /**
     * Adds up to `maxCount` live units in `categorySet` from the unassigned
     * squad to `outUnits`. No-op when there is no unassigned squad.
     */
    void
    GetUnassignedUnitsInCategory(const EntityCategorySet* categorySet, int maxCount, EntitySetTemplate<Unit>& outUnits);

    /**
     * Stops the squad of class `squadClass`; with the all-classes selector,
     * stops every assigned squad.
     */
    void Stop(ESquadClass squadClass);

    /**
     * Drops the cached Lua unit list, takes every unit out of the selected squads, and orders the live ones to
     * self-destruct (`UNITCOMMAND_DestroySelf`). Called by the `Destroy` binding.
     */
    void DestroySquads(ESquadClass squadClass);

    /**
     * Builds transport/load candidate sets from assigned squads, dispatches `UNITCOMMAND_TransportLoadUnits` per
     * transport, and returns issued command weak-links.
     */
    [[nodiscard]] fa::vector<WeakPtr<CUnitCommand>> LoadUnits(const EntityCategorySet* categorySet);

    /**
     * Gathers units from the matching squad classes, appends the teleporter unit, issues one
     * `UNITCOMMAND_TransportLoadUnits` targeting the teleporter, and returns the issued command weak-links.
     */
    [[nodiscard]] fa::vector<WeakPtr<CUnitCommand>> UseTeleporter(Unit* teleporter, ESquadClass squadClass);

    /**
     * Snaps `targetPos.y` to the terrain/water surface, gathers transport-capable units across all squads, issues one
     * `UNITCOMMAND_Ferry` to that ground point, and returns the issued command weak-links.
     */
    [[nodiscard]] fa::vector<WeakPtr<CUnitCommand>> FerryToLocation(moho::math::Vector3f& targetPos);

    /**
     * Snaps `target` to the terrain/water surface, then issues a patrol order: the whole platoon as one formation set
     * when the platoon has a named formation, otherwise each requested squad class independently.
     */
    void Patrol(moho::math::Vector3f& target, ESquadClass squadClass);

    /**
     * Orders the platoon to attack `target`: the whole platoon as one formation set when it has a named formation,
     * otherwise the Attack/Artillery squad classes independently.
     */
    [[nodiscard]] fa::vector<WeakPtr<CUnitCommand>> AttackTarget(Entity* target, ESquadClass squadClass);

    /**
     * Orders the platoon to guard `target`: one `UNITCOMMAND_Guard` for the whole platoon when it has a named
     * formation, otherwise one per requested Attack/Artillery squad. Returns the issued command weak-links.
     */
    [[nodiscard]] fa::vector<WeakPtr<CUnitCommand>> GuardTarget(Unit* target, ESquadClass squadClass);

    /**
     * Orders the platoon to move to an entity target. With `useTransports` it moves the requested squad classes plus
     * all alive transports as one set.
     */
    [[nodiscard]] fa::vector<WeakPtr<CUnitCommand>>
    MoveToTarget(Entity* target, bool useTransports, ESquadClass squadClass);

    /**
     * Snaps `pos` to the terrain/water surface, then orders the platoon to move there. With `useTransports` it moves
     * the requested squad classes plus all alive transports as one set.
     */
    [[nodiscard]] fa::vector<WeakPtr<CUnitCommand>>
    MoveToLocation(moho::math::Vector3f& pos, bool useTransports, ESquadClass squadClass);

    /**
     * Collects the platoon's alive, mobile, not-being-built units whose blueprint ordinal is a member of `category`
     * (across all squad classes) and issues one UNITCOMMAND_TransportLoadUnits targeted at the `beacon` ferry entity.
     */
    [[nodiscard]] fa::vector<WeakPtr<CUnitCommand>> UseFerryBeacon(const EntityCategorySet* category, Unit* beacon);

    /**
     * Collects into `outBeacons` the ferry-beacon units referenced by the head
     * command of every platoon unit currently in the Ferrying state.
     */
    void GetFerryBeacons(EntitySetTemplate<Unit>& outBeacons);

    /**
     * Snaps `pos` to the terrain/water surface.
     */
    [[nodiscard]] fa::vector<WeakPtr<CUnitCommand>>
    AggressiveMoveToLocation(moho::math::Vector3f& pos, ESquadClass squadClass);

    /**
     * Snaps `pos` to the terrain/water surface.
     */
    [[nodiscard]] fa::vector<WeakPtr<CUnitCommand>>
    UnloadUnitsAtLocation(const EntityCategorySet* category, moho::math::Vector3f& pos);

    /**
     * Gathers transport/carrier units across all squads and issues one `UNITCOMMAND_TransportUnloadUnits` to
     * `targetPos`, returning the issued command weak-links.
     */
    [[nodiscard]] fa::vector<WeakPtr<CUnitCommand>> UnloadAllAtLocation(const moho::math::Vector3f& targetPos);

    /**
     * Returns true when every assigned squad (classes 1..5) that exists is
     * idle.
     */
    bool AssignedSquadsAreIdle() const;

    /**
     * Replaces the AI plan and, when it actually changes, calls the script's
     * `OnDestroy` and then `OnCreate(plan)`.
     */
    void SwitchAIPlan(const char* planName);

    [[nodiscard]] SimArmy* GetArmy() const;

    /**
     * Returns the number of enemy units this platoon's units have killed.
     */
    [[nodiscard]] std::int32_t GetKills() const;

    /**
     * Returns the number of this platoon's units that have been killed.
     */
    [[nodiscard]] std::int32_t GetLosses() const;

    /**
     * Marks the platoon to be disbanded once its assigned squads go idle, and
     * returns it.
     */
    CPlatoon* MarkDisbandOnIdle();

    [[nodiscard]] float GetDamageDealt() const;

    [[nodiscard]] float GetDamageReceived() const;

    /**
     * Replaces the formation name; an empty string clears it.
     */
    void SetPlatoonFormationOverride(const fa::string& formationName);

    /**
     * Disbands this platoon into `armyPool`: every squad's units move into the pool's unassigned squad, the squads are
     * deleted, and the squad list is emptied.
     */
    void ReturnUnitsTo(CPlatoon* armyPool);

    /**
     * Drops the cached Lua unit list and takes `unit` out of the first squad
     * that holds it.
     */
    void RemoveUnit(Unit* unit);

    /**
     * Loads the `CScriptObject` base, sim and army pointers, owned squads, the four names, the disband flag and the
     * lifetime stats, in archive order.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    /**
     * Saves the fields `MemberDeserialize` loads, in the same order.
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;

  public:
    SimArmy* mArmy;
    scfa::fastvector_n<CSquad*, 8> mSquadList;
    fa::string mUniqueName;
    bool mDisbandOnIdle;
    std::int32_t mKills; // enemy units killed (Unit.cpp death path)
    Sim* mSim;
    fa::string mName;
    fa::string mPlan;
    fa::string mFormation;
    std::int32_t mLosses;                   // own units killed
    float mDamageDealt;                     // CDamage, `Units_TotalDamageDealt`
    float mDamageReceived;                  // CDamage, `Units_TotalDamageReceive`
    LuaPlus::LuaObject mLuaUnitList;        // cached `GetPlatoonUnits` table
    bool mHasLuaList;                       // whether mLuaUnitList is current
  };

  /**
   * Forwards startup registration to `func_CPlatoonCanConsiderFormingPlatoon_LuaFuncDef`.
   */
  CScrLuaInitForm* register_CPlatoonCanConsiderFormingPlatoon_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to
   * `cfunc_CPlatoonIsOpponentAIRunningL`.
   */
  int cfunc_CPlatoonIsOpponentAIRunning(lua_State* luaContext);

  /**
   * Resolves one platoon and returns the `AI_RunOpponentAI` sim-convar state.
   */
  int cfunc_CPlatoonIsOpponentAIRunningL(LuaPlus::LuaState* state);

  /**
   * Publishes the `CPlatoon:IsOpponentAIRunning()` Lua binder form.
   */
  CScrLuaInitForm* func_CPlatoonIsOpponentAIRunning_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to `cfunc_CPlatoonGetPersonalityL`.
   */
  int cfunc_CPlatoonGetPersonality(lua_State* luaContext);

  /**
   * Resolves one platoon and pushes the owning brain personality object, or
   * `nil` when personality is missing.
   */
  int cfunc_CPlatoonGetPersonalityL(LuaPlus::LuaState* state);

  /**
   * Publishes the `CPlatoon:GetPersonality()` Lua binder form.
   */
  CScrLuaInitForm* func_CPlatoonGetPersonality_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to `cfunc_CPlatoonGetBrainL`.
   */
  int cfunc_CPlatoonGetBrain(lua_State* luaContext);

  /**
   * Resolves one platoon and pushes its owning army-brain Lua object.
   */
  int cfunc_CPlatoonGetBrainL(LuaPlus::LuaState* state);

  /**
   * Publishes the `CPlatoon:GetBrain()` Lua binder form.
   */
  CScrLuaInitForm* func_CPlatoonGetBrain_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to `cfunc_CPlatoonGetFactionIndexL`.
   */
  int cfunc_CPlatoonGetFactionIndex(lua_State* luaContext);

  /**
   * Resolves one platoon and returns one-based faction index from the owning
   * army.
   */
  int cfunc_CPlatoonGetFactionIndexL(LuaPlus::LuaState* state);

  /**
   * Publishes the `CPlatoon:GetFactionIndex()` Lua binder form.
   */
  CScrLuaInitForm* func_CPlatoonGetFactionIndex_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to
   * `cfunc_CPlatoonUniquelyNamePlatoonL`.
   */
  int cfunc_CPlatoonUniquelyNamePlatoon(lua_State* luaContext);

  /**
   * Publishes the `CPlatoon:UniquelyNamePlatoon()` Lua binder form.
   */
  CScrLuaInitForm* func_CPlatoonUniquelyNamePlatoon_LuaFuncDef();

  /**
   * Resolves `(platoon, uniqueName)` and stores the provided platoon unique
   * name when argument #2 is a string.
   */
  int cfunc_CPlatoonUniquelyNamePlatoonL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback context and forwards to
   * `cfunc_CPlatoonGetPlatoonUniqueNameL`.
   */
  int cfunc_CPlatoonGetPlatoonUniqueName(lua_State* luaContext);

  /**
   * Publishes the `CPlatoon:GetPlatoonUniqueName()` Lua binder form.
   */
  CScrLuaInitForm* func_CPlatoonGetPlatoonUniqueName_LuaFuncDef();

  /**
   * Resolves one platoon and pushes its unique-name string.
   */
  int cfunc_CPlatoonGetPlatoonUniqueNameL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback context and forwards to `cfunc_CPlatoonGetAIPlanL`.
   */
  int cfunc_CPlatoonGetAIPlan(lua_State* luaContext);

  /**
   * Publishes the `CPlatoon:GetAIPlan()` Lua binder form.
   */
  CScrLuaInitForm* func_CPlatoonGetAIPlan_LuaFuncDef();

  /**
   * Resolves one platoon and pushes the owning army-brain AI-plan string.
   */
  int cfunc_CPlatoonGetAIPlanL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback context and forwards to
   * `cfunc_CPlatoonSwitchAIPlanL`.
   */
  int cfunc_CPlatoonSwitchAIPlan(lua_State* luaContext);

  /**
   * Publishes the `CPlatoon:SwitchAIPlan()` Lua binder form.
   */
  CScrLuaInitForm* func_CPlatoonSwitchAIPlan_LuaFuncDef();

  /**
   * Resolves `(platoon, planName)` and switches AI plan when argument #2 is
   * a string.
   */
  int cfunc_CPlatoonSwitchAIPlanL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback context and forwards to
   * `cfunc_CPlatoonGetPlatoonPositionL`.
   */
  int cfunc_CPlatoonGetPlatoonPosition(lua_State* luaContext);

  /**
   * Resolves one platoon and returns the average world position of all units
   * currently present in its squad lanes.
   */
  int cfunc_CPlatoonGetPlatoonPositionL(LuaPlus::LuaState* state);

  /**
   * Publishes the `CPlatoon:GetPlatoonPosition()` Lua binder form.
   */
  CScrLuaInitForm* func_CPlatoonGetPlatoonPosition_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to
   * `cfunc_CPlatoonGetSquadPositionL`.
   */
  int cfunc_CPlatoonGetSquadPosition(lua_State* luaContext);

  /**
   * Resolves `(platoon, squadClass)` and returns the average world position
   * of units currently present in the selected squad.
   */
  int cfunc_CPlatoonGetSquadPositionL(LuaPlus::LuaState* state);

  /**
   * Publishes the `CPlatoon:GetSquadPosition()` Lua binder form.
   */
  CScrLuaInitForm* func_CPlatoonGetSquadPosition_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to `cfunc_CPlatoonGetSquadUnitsL`.
   */
  int cfunc_CPlatoonGetSquadUnits(lua_State* luaContext);

  /**
   * Resolves `(platoon, squadClass)` and returns a Lua array of unit objects
   * for members currently present in the selected squad.
   */
  int cfunc_CPlatoonGetSquadUnitsL(LuaPlus::LuaState* state);

  /**
   * Publishes the `CPlatoon:GetSquadUnits()` Lua binder form.
   */
  CScrLuaInitForm* func_CPlatoonGetSquadUnits_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to `cfunc_CPlatoonGetPlatoonUnitsL`.
   */
  int cfunc_CPlatoonGetPlatoonUnits(lua_State* luaContext);

  /**
   * Resolves one platoon and returns a cached Lua table containing all
   * currently tracked platoon units.
   */
  int cfunc_CPlatoonGetPlatoonUnitsL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback context and forwards to `cfunc_CPlatoonCanConsiderFormingPlatoonL`.
   */
  int cfunc_CPlatoonCanConsiderFormingPlatoon(lua_State* luaContext);

  /**
   * Validates one `CPlatoon` method call and returns whether arg#3 matches
   * the first element of arg#2 case-insensitively.
   */
  int cfunc_CPlatoonCanConsiderFormingPlatoonL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback context and forwards to `cfunc_CPlatoonDisbandOnIdleL`.
   */
  int cfunc_CPlatoonDisbandOnIdle(lua_State* luaContext);

  /**
   * Resolves one `CPlatoon` object from Lua and sets its disband-on-idle flag.
   */
  int cfunc_CPlatoonDisbandOnIdleL(LuaPlus::LuaState* state);

  /**
   * Publishes the `CPlatoon:DisbandOnIdle()` Lua binder form.
   */
  CScrLuaInitForm* func_CPlatoonDisbandOnIdle_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to `cfunc_CPlatoonIsCommandsActiveL`.
   */
  int cfunc_CPlatoonIsCommandsActive(lua_State* luaContext);

  /**
   * Resolves `(platoon, commandsTable)` and returns whether any command object
   * in the table is currently live.
   */
  int cfunc_CPlatoonIsCommandsActiveL(LuaPlus::LuaState* state);

  /**
   * Publishes the `CPlatoon:IsCommandsActive()` Lua binder form.
   */
  CScrLuaInitForm* func_CPlatoonIsCommandsActive_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to `cfunc_CPlatoonIsAttackingL`.
   */
  int cfunc_CPlatoonIsAttacking(lua_State* luaContext);

  /**
   * Resolves `(platoon, squadClass)` from Lua and returns whether the selected
   * squad has any unit currently in `UNITSTATE_Attacking`.
   */
  int cfunc_CPlatoonIsAttackingL(LuaPlus::LuaState* state);

  /**
   * Publishes the `CPlatoon:IsAttacking()` Lua binder form.
   */
  CScrLuaInitForm* func_CPlatoonIsAttacking_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to `cfunc_CPlatoonIsMovingL`.
   */
  int cfunc_CPlatoonIsMoving(lua_State* luaContext);

  /**
   * Resolves `(platoon, squadClass)` from Lua and returns whether the selected
   * squad has any unit currently in `UNITSTATE_Moving`.
   */
  int cfunc_CPlatoonIsMovingL(LuaPlus::LuaState* state);

  /**
   * Publishes the `CPlatoon:IsMoving()` Lua binder form.
   */
  CScrLuaInitForm* func_CPlatoonIsMoving_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to `cfunc_CPlatoonIsPatrollingL`.
   */
  int cfunc_CPlatoonIsPatrolling(lua_State* luaContext);

  /**
   * Resolves `(platoon, squadClass)` from Lua and returns whether the selected
   * squad has any unit currently in `UNITSTATE_Patrolling`.
   */
  int cfunc_CPlatoonIsPatrollingL(LuaPlus::LuaState* state);

  /**
   * Publishes the `CPlatoon:IsPatrolling()` Lua binder form.
   */
  CScrLuaInitForm* func_CPlatoonIsPatrolling_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to `cfunc_CPlatoonIsFerryingL`.
   */
  int cfunc_CPlatoonIsFerrying(lua_State* luaContext);

  /**
   * Resolves `(platoon, squadClass)` from Lua and returns whether the selected
   * squad has any unit currently in `UNITSTATE_Ferrying`.
   */
  int cfunc_CPlatoonIsFerryingL(LuaPlus::LuaState* state);

  /**
   * Publishes the `CPlatoon:IsFerrying()` Lua binder form.
   */
  CScrLuaInitForm* func_CPlatoonIsFerrying_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to
   * `cfunc_CPlatoonSetPrioritizedTargetListL`.
   */
  int cfunc_CPlatoonSetPrioritizedTargetList(lua_State* luaContext);

  /**
   * Publishes the `CPlatoon:SetPrioritizedTargetList()` Lua binder form.
   */
  CScrLuaInitForm* func_CPlatoonSetPrioritizedTargetList_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to `cfunc_CPlatoonFindPrioritizedUnitL`.
   */
  int cfunc_CPlatoonFindPrioritizedUnit(lua_State* luaContext);

  /**
   * Publishes the `CPlatoon:FindPrioritizedUnit()` Lua binder form.
   */
  CScrLuaInitForm* func_CPlatoonFindPrioritizedUnit_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to `cfunc_CPlatoonFindClosestUnitL`.
   */
  int cfunc_CPlatoonFindClosestUnit(lua_State* luaContext);

  /**
   * Publishes the `CPlatoon:FindClosestUnit()` Lua binder form.
   */
  CScrLuaInitForm* func_CPlatoonFindClosestUnit_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to `cfunc_CPlatoonFindClosestUnitToBaseL`.
   */
  int cfunc_CPlatoonFindClosestUnitToBase(lua_State* luaContext);

  /**
   * Publishes the `CPlatoon:FindClosestUnitToBase()` Lua binder form.
   */
  CScrLuaInitForm* func_CPlatoonFindClosestUnitToBase_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to `cfunc_CPlatoonFindFurthestUnitL`.
   */
  int cfunc_CPlatoonFindFurthestUnit(lua_State* luaContext);

  /**
   * Publishes the `CPlatoon:FindFurthestUnit()` Lua binder form.
   */
  CScrLuaInitForm* func_CPlatoonFindFurthestUnit_LuaFuncDef();

  /**
   * Publishes the `CPlatoon:CanConsiderFormingPlatoon()` Lua binder form.
   */
  CScrLuaInitForm* func_CPlatoonCanConsiderFormingPlatoon_LuaFuncDef();

  /**
   * Publishes the `CPlatoon:GetPlatoonUnits()` Lua binder form.
   */
  CScrLuaInitForm* func_CPlatoonGetPlatoonUnits_LuaFuncDef();

  /**
   * Publishes the `CPlatoon:CanFormPlatoon()` Lua binder form.
   */
  CScrLuaInitForm* func_CPlatoonCanFormPlatoon_LuaFuncDef();

  /**
   * Publishes the `CPlatoon:FormPlatoon()` Lua binder form.
   */
  CScrLuaInitForm* func_CPlatoonFormPlatoon_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to `cfunc_CPlatoonFindHighestValueUnitL`.
   */
  int cfunc_CPlatoonFindHighestValueUnit(lua_State* luaContext);

  /**
   * Publishes the `CPlatoon:FindHighestValueUnit()` Lua binder form.
   */
  CScrLuaInitForm* func_CPlatoonFindHighestValueUnit_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to `cfunc_CPlatoonCanAttackTargetL`.
   */
  int cfunc_CPlatoonCanAttackTarget(lua_State* luaContext);

  /**
   * Publishes the `CPlatoon:CanAttackTarget()` Lua binder form.
   */
  CScrLuaInitForm* func_CPlatoonCanAttackTarget_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to `cfunc_CPlatoonAttackTargetL`.
   */
  int cfunc_CPlatoonAttackTarget(lua_State* luaContext);

  /**
   * Publishes the `CPlatoon:AttackTarget()` Lua binder form.
   */
  CScrLuaInitForm* func_CPlatoonAttackTarget_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to `cfunc_CPlatoonMoveToTargetL`.
   */
  int cfunc_CPlatoonMoveToTarget(lua_State* luaContext);

  /**
   * Publishes the `CPlatoon:MoveToTarget()` Lua binder form.
   */
  CScrLuaInitForm* func_CPlatoonMoveToTarget_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to `cfunc_CPlatoonStopL`.
   */
  int cfunc_CPlatoonStop(lua_State* luaContext);

  /**
   * Publishes the `CPlatoon:Stop()` Lua binder form.
   */
  CScrLuaInitForm* func_CPlatoonStop_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to `cfunc_CPlatoonMoveToLocationL`.
   */
  int cfunc_CPlatoonMoveToLocation(lua_State* luaContext);

  /**
   * Publishes the `CPlatoon:MoveToLocation()` Lua binder form.
   */
  CScrLuaInitForm* func_CPlatoonMoveToLocation_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to `cfunc_CPlatoonAggressiveMoveToLocationL`.
   */
  int cfunc_CPlatoonAggressiveMoveToLocation(lua_State* luaContext);

  /**
   * Publishes the `CPlatoon:AggressiveMoveToLocation()` Lua binder form.
   */
  CScrLuaInitForm* func_CPlatoonAggressiveMoveToLocation_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to `cfunc_CPlatoonFerryToLocationL`.
   */
  int cfunc_CPlatoonFerryToLocation(lua_State* luaContext);

  /**
   * Publishes the `CPlatoon:FerryToLocation()` Lua binder form.
   */
  CScrLuaInitForm* func_CPlatoonFerryToLocation_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to `cfunc_CPlatoonLoadUnitsL`.
   */
  int cfunc_CPlatoonLoadUnits(lua_State* luaContext);

  /**
   * Publishes the `CPlatoon:LoadUnits()` Lua binder form.
   */
  CScrLuaInitForm* func_CPlatoonLoadUnits_LuaFuncDef();

  /**
   * Resolves `(platoon, category)`, issues `CPlatoon::LoadUnits`, and returns
   * a Lua table of command objects.
   */
  int cfunc_CPlatoonLoadUnitsL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback context and forwards to `cfunc_CPlatoonUnloadUnitsAtLocationL`.
   */
  int cfunc_CPlatoonUnloadUnitsAtLocation(lua_State* luaContext);

  /**
   * Publishes the `CPlatoon:UnloadUnitsAtLocation()` Lua binder form.
   */
  CScrLuaInitForm* func_CPlatoonUnloadUnitsAtLocation_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to `cfunc_CPlatoonUnloadAllAtLocationL`.
   */
  int cfunc_CPlatoonUnloadAllAtLocation(lua_State* luaContext);

  /**
   * Publishes the `CPlatoon:UnloadAllAtLocation()` Lua binder form.
   */
  CScrLuaInitForm* func_CPlatoonUnloadAllAtLocation_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to `cfunc_CPlatoonPatrolL`.
   */
  int cfunc_CPlatoonPatrol(lua_State* luaContext);

  /**
   * Publishes the `CPlatoon:Patrol()` Lua binder form.
   */
  CScrLuaInitForm* func_CPlatoonPatrol_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to `cfunc_CPlatoonGuardTargetL`.
   */
  int cfunc_CPlatoonGuardTarget(lua_State* luaContext);

  /**
   * Publishes the `CPlatoon:GuardTarget()` Lua binder form.
   */
  CScrLuaInitForm* func_CPlatoonGuardTarget_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to `cfunc_CPlatoonDestroyL`.
   */
  int cfunc_CPlatoonDestroy(lua_State* luaContext);

  /**
   * Publishes the `CPlatoon:Destroy()` Lua binder form.
   */
  CScrLuaInitForm* func_CPlatoonDestroy_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to `cfunc_CPlatoonGetFerryBeaconsL`.
   */
  int cfunc_CPlatoonGetFerryBeacons(lua_State* luaContext);

  /**
   * Publishes the `CPlatoon:GetFerryBeacons()` Lua binder form.
   */
  CScrLuaInitForm* func_CPlatoonGetFerryBeacons_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to `cfunc_CPlatoonUseFerryBeaconL`.
   */
  int cfunc_CPlatoonUseFerryBeacon(lua_State* luaContext);

  /**
   * Publishes the `CPlatoon:UseFerryBeacon()` Lua binder form.
   */
  CScrLuaInitForm* func_CPlatoonUseFerryBeacon_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to `cfunc_CPlatoonUseTeleporterL`.
   */
  int cfunc_CPlatoonUseTeleporter(lua_State* luaContext);

  /**
   * Publishes the `CPlatoon:UseTeleporter()` Lua binder form.
   */
  CScrLuaInitForm* func_CPlatoonUseTeleporter_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to
   * `cfunc_CPlatoonSetPlatoonFormationOverrideL`.
   */
  int cfunc_CPlatoonSetPlatoonFormationOverride(lua_State* luaContext);

  /**
   * Resolves `(platoon, formationName)`, normalizes `"None"` to empty text,
   * and stores the formation override lane.
   */
  int cfunc_CPlatoonSetPlatoonFormationOverrideL(LuaPlus::LuaState* state);

  /**
   * Publishes the `CPlatoon:SetPlatoonFormationOverride()` Lua binder form.
   */
  CScrLuaInitForm* func_CPlatoonSetPlatoonFormationOverride_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to `cfunc_CPlatoonGetPlatoonLifetimeStatsL`.
   */
  int cfunc_CPlatoonGetPlatoonLifetimeStats(lua_State* luaContext);

  /**
   * Resolves one platoon and pushes its four lifetime stat lanes.
   */
  int cfunc_CPlatoonGetPlatoonLifetimeStatsL(LuaPlus::LuaState* state);

  /**
   * Publishes the `CPlatoon:GetPlatoonLifetimeStats()` Lua binder form.
   */
  CScrLuaInitForm* func_CPlatoonGetPlatoonLifetimeStats_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to `cfunc_CPlatoonCalculatePlatoonThreatL`.
   */
  int cfunc_CPlatoonCalculatePlatoonThreat(lua_State* luaContext);

  /**
   * Resolves `(platoon, threatType, category)` and returns total threat across
   * live platoon units matching the requested category.
   */
  int cfunc_CPlatoonCalculatePlatoonThreatL(LuaPlus::LuaState* state);

  /**
   * Publishes the `CPlatoon:CalculatePlatoonThreat()` Lua binder form.
   */
  CScrLuaInitForm* func_CPlatoonCalculatePlatoonThreat_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to
   * `cfunc_CPlatoonCalculatePlatoonThreatAroundPositionL`.
   */
  int cfunc_CPlatoonCalculatePlatoonThreatAroundPosition(lua_State* luaContext);

  /**
   * Resolves `(platoon, threatType, category, position, radius)` and returns
   * category-filtered threat from live platoon units within 2D radius.
   */
  int cfunc_CPlatoonCalculatePlatoonThreatAroundPositionL(LuaPlus::LuaState* state);

  /**
   * Publishes the `CPlatoon:CalculatePlatoonThreatAroundPosition()` Lua binder form.
   */
  CScrLuaInitForm* func_CPlatoonCalculatePlatoonThreatAroundPosition_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to
   * `cfunc_CPlatoonPlatoonCategoryCountAroundPositionL`.
   */
  int cfunc_CPlatoonPlatoonCategoryCountAroundPosition(lua_State* luaContext);

  /**
   * Resolves `(platoon, category, position, radius)` and counts live platoon
   * units matching the category within 2D radius.
   */
  int cfunc_CPlatoonPlatoonCategoryCountAroundPositionL(LuaPlus::LuaState* state);

  /**
   * Publishes the `CPlatoon:PlatoonCategoryCountAroundPosition()` Lua binder form.
   */
  CScrLuaInitForm* func_CPlatoonPlatoonCategoryCountAroundPosition_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to `cfunc_CPlatoonPlatoonCategoryCountL`.
   */
  int cfunc_CPlatoonPlatoonCategoryCount(lua_State* luaContext);

  /**
   * Resolves `(platoon, category)` and counts live platoon units matching
   * that category.
   */
  int cfunc_CPlatoonPlatoonCategoryCountL(LuaPlus::LuaState* state);

  /**
   * Publishes the `CPlatoon:PlatoonCategoryCount()` Lua binder form.
   */
  CScrLuaInitForm* func_CPlatoonPlatoonCategoryCount_LuaFuncDef();
} // namespace moho

// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "scfa/core/containers/Rect2.h"
#include "legacy/containers/List.h"
#include "legacy/containers/Set.h"
#include "legacy/containers/String.h"
#include "moho/command/CmdDefs.h"
#include "moho/command/UserTarget.h"
#include "moho/command/UserCommandQueue.h"
#include "moho/command/SSTICommandIssueData.h"
#include "moho/entity/UserEntity.h"
#include "moho/lua/CScrLuaBinderFwd.h"
#include "moho/math/Vector3f.h"
#include "moho/script/CScriptObject.h"
#include "moho/unit/core/IUnit.h"
#include "moho/unit/core/Unit.h"
#include "moho/misc/WeakPtr.h"
#include "moho/sim/SimDriver.h"
#include "moho/misc/WeakSet.h"
#include "platform/Platform.h"
#include "moho/math/AxisAlignedBox3.h"

#include <cstddef>
#include <functional>
#include <cstdint>
#include <memory>
#include <vector>

struct lua_State;

namespace LuaPlus
{
  class LuaObject;
  class LuaState;
} // namespace LuaPlus

namespace moho
{
  extern bool ui_TransportPreOrders;
  extern bool ui_QueueOverReclaim;
  extern bool ui_QueueOverDying;
  struct SSTIEntityVariableData;
  enum class EUnitCommandType : std::int32_t;
  class UserEntity;
  struct UserCommandIssueHelper;
  class UserCommandQueue;
  /**
   * Opaque cross-TU handle to the runtime user command-issue helper / command-graph
   * anchor-history object (same binary object surfaced under two names). Used only as
   * an incomplete pointer by the IssueDockCommand worker.
   */
  class UserUnitWeapon;
  class IUnit;
  class CWldSession;
  struct REntityBlueprint;
  struct RUnitBlueprint;
  struct SCoordsVec2;
  struct SFootprint;
  struct SOccupationResult;
  struct SOCellPos;

  namespace build_snap
  {
    struct Neighbour;
  }
} // namespace moho

namespace moho
{
  class MOHO_EMPTY_BASES UserUnit : public UserEntity, public IUnit, public CScriptObject
  {
  public:
    /**
     * A user unit carries three `WeakObject`s (through `UserEntity`, `IUnit` and
     * `CScriptObject`); weak references to it use `UserEntity`'s.
     */
    using WeakBase = UserEntity;

    /**
     * Unfiles the unit from every registry that can still name it - the army's quick-select avatar run, the idle
     * engineer/factory sets, the session selection - hands its selection over to the recorded inheritor.
     */
    ~UserUnit() override;

    /**
     * Per-beat update hook for UI unit state.
     */
    void Tick(std::int32_t seqNo) override;

    /**
     * Added in our engine implementation (wld_TickPrefetch): asks for the cache lines Tick reads first, a
     * few units ahead of it.
     */
    void PrefetchTick() const noexcept
    {
      __builtin_prefetch(this, 0, 1);
      __builtin_prefetch(&mUnitVarDat.mIsBusy, 0, 1);
      __builtin_prefetch(&mManager, 0, 1);
      __builtin_prefetch(&mVariableData.mAttachmentParentRef, 0, 1);
      __builtin_prefetch(&mVisionHandle, 0, 1);
    }

    /**
     * Returns this object as the const UserUnit identity view.
     */
    [[nodiscard]] const UserUnit* IsUserUnit() const override;

    /**
     * Returns this object as the mutable UserUnit identity view.
     */
    [[nodiscard]] UserUnit* IsUserUnit() override;

    /**
     * Reads uniform render scale from the unit blueprint through the embedded IUnit bridge.
     */
    [[nodiscard]] float GetUniformScale() const override;

    /**
     * Returns this unit's primary command queue (const slot).
     */
    [[nodiscard]] const UserCommandQueue* GetCommandQueue() const override;

    /**
     * Returns this unit's primary command queue (mutable slot).
     */
    [[nodiscard]] UserCommandQueue* GetCommandQueue() override;

    /**
     * Returns this unit's factory command queue (const slot).
     */
    [[nodiscard]] const UserCommandQueue* GetFactoryCommandQueue() const override;

    /**
     * Returns this unit's factory command queue (mutable slot).
     */
    [[nodiscard]] UserCommandQueue* GetFactoryCommandQueue() override;

    void UpdateEntityData(const SSTIEntityVariableData& variableData) override;

    void UpdateVisibility() override;

    /**
     * Returns replicated UI-dirty state from the UserEntity variable-data block.
     */
    [[nodiscard]] bool RequiresUIRefresh() const override;

    /**
     * Returns whether this unit should be selectable in user UI state.
     */
    [[nodiscard]] bool IsSelectable() const override;

    /**
     * Returns replicated "being built" state from the UserEntity variable-data block.
     */
    [[nodiscard]] bool IsBeingBuilt() const override;

    /**
     * Imports the UI game-main module and calls
     * `OnFocusArmyUnitDamaged(thisLuaObject)`.
     */
    void NotifyFocusArmyUnitDamaged() override;

    /**
     * Creates one unit mesh-instance with team-color setup and pose reuse from
     * unit variable-data shared-pose lanes.
     */
    void CreateMeshInstance(bool forUnitPose) override;

    void DestroyMeshInstance() override;

    // ---- IUnit sub-object ----
    //
    // Slots 0/1 (`IsUnit`) keep `IUnit`'s own bodies - they are not overridden
    // here - and slots 2/3/13 (`IsUserUnit` x2, `IsBeingBuilt`) are adjustor
    // thunks onto the overrides already declared above for the primary vtable.

    [[nodiscard]] EntId GetEntityId() const override;

    [[nodiscard]] const moho::math::Vector3f& GetPosition() const override;

    [[nodiscard]] const VTransform& GetTransform() const override;

    [[nodiscard]] const RUnitBlueprint* GetBlueprint() const override;

    [[nodiscard]] LuaPlus::LuaObject GetLuaObject() override;

    /**
     * Returns the entity `mCreator` refers to, or null: the owner-link
     * slot minus the `WeakObject` offset.
     */
    [[nodiscard]] UserEntity* GetCreator() const noexcept
    {
      return mCreator.GetObjectPtr();
    }

    [[nodiscard]] float CalcTransportLoadFactor() const override;

    [[nodiscard]] bool IsDead() const override;

    /**
     * Always false: destruction is queued on the sim side, and the UI copy has
     * no queue of its own to report.
     */
    [[nodiscard]] bool DestroyQueued() const override;

    /**
     * True for every motion type between `Land` and `AmphibiousFloating`; only
     * `None` and `Special` are immobile.
     */
    [[nodiscard]] bool IsMobile() const override;

    /**
     * Always false: the UI unit has no navigator, so nothing can report it idle.
     */
    [[nodiscard]] bool IsNavigatorIdle() const override;

    [[nodiscard]] bool IsUnitState(EUnitState state) const override;

    [[nodiscard]] UnitAttributes& GetAttributes() override;

    [[nodiscard]] const UnitAttributes& GetAttributes() const override;

    /**
     * Tests a script-bit index in the replicated unit script flags.
     */
    [[nodiscard]] bool HasScriptBit(std::uint8_t bitIndex) const;

    [[nodiscard]] StatItem* GetStat(scfa::StrArg statPath, const std::string& defaultValue) override;

    [[nodiscard]] StatItem* GetStat(scfa::StrArg statPath, const float& defaultValue) override;

    [[nodiscard]] StatItem* GetStat(scfa::StrArg statPath, const int& defaultValue) override;

    [[nodiscard]] StatItem* GetStat(scfa::StrArg statPath) override;

    // ---- CScriptObject sub-object ----

    [[nodiscard]] scfa::RType* GetClass() const override;

    [[nodiscard]] scfa::RRef GetDerivedObjectRef() override;

    /**
     * Reflected type handle, cached on first use.
     */
    static scfa::RType* sType;

    /**
     * Aggregates min/max ranges across weapon runtime entries that match
     * the requested range-category filter (`6` means any category).
     */
    virtual bool FindWeaponBy(std::int32_t rangeCategoryFilter, float* outMinRange, float* outMaxRange) const;

    /**
     * Returns active intel ranges (`omni`, `radar`, `sonar`) unless Intel toggle state currently disables this block.
     * Naming note: Emit labels this slot as `GetWaterIntel`.
     */
    virtual bool GetIntelRanges(float* outOmniRange, float* outRadarRange, float* outSonarRange) const;

    /**
     * Computes the largest active counter-intel radius from replicated
     * intel ranges and blueprint jam/spoof maxima.
     */
    virtual bool GetMaxCounterIntel(float* outMaxCounterIntelRange) const;

    /**
     * Returns UI mirror of auto-mode state.
     */
    virtual bool GetAutoMode() const;

    /**
     * Returns UI mirror of auto-surface mode state.
     */
    virtual bool IsAutoSurfaceMode() const;

    /**
     * Returns UI mirror of repeat-queue state.
     */
    virtual bool Func1() const;

    /**
     * Returns whether overcharge is currently paused in UI state.
     */
    virtual bool IsOverchargePaused() const;

    /**
     * Returns the unit's custom-name string: callers read it as an `fa::string`.
     */
    virtual const fa::string& GetCustomName();

    /**
     * Returns UI fuel ratio.
     */
    virtual float GetFuel() const;

    /**
     * Returns UI shield ratio.
     */
    virtual float GetShield() const;

    /**
     * Evaluates whether this unit can attack one optional target entity,
     * including layer/category filters and optional range checks.
     */
    [[nodiscard]] bool CanAttackTarget(const UserEntity* targetEntity, bool rangeCheck) const;

    /**
     * Added in our engine implementation (issue #480): from how far this unit can fire at the target, with the weapons
     * that fire without the player's own order for them; 0 where none can.
     */
    [[nodiscard]] float RangeOn(const UserEntity& target) const;

    /**
     * Added in our engine implementation (issue #480): whether the player knows what this is: not of a radar contact
     * that nobody has seen yet.
     */
    [[nodiscard]] bool IsIdentified() const noexcept
    {
      return (mIntelStateFlags & 0x10u) != 0u;
    }

    /**
     * Samples this unit's current world XZ position and writes the resolved
     * blueprint skirt rectangle into `outSkirtRect`.
     */
    [[nodiscard]] scfa::Rect2f* GetSkirt(scfa::Rect2f* outSkirtRect) const;

    /**
     * Invokes `/lua/ui/game/gamemain.lua:OnDetectAdjacencyBonus(unitObject, blueprintObject)`
     * and returns the callback boolean result.
     */
    [[nodiscard]] bool DoOnDetectAdjacencyBonusFor(const RUnitBlueprint* blueprint);

    /**
     * Inserts one selection-set name into this unit's persisted selection-set
     * container.
     */
    void AddSelectionSet(const char* selectionSetName);

    /**
     * Copies every selection-set name owned by `source` onto `target`.
     */
    static void AddToSelectionSet(UserUnit* target, UserUnit* source);
    /**
     * Builds one client-side unit from a sim create packet: runs the UserEntity, IUnit and CScriptObject subobjects,
     * copies the constant data, allocates the primary command manager (plus a second one for factories).
     */
    UserUnit(CWldSession* session, const SCreateUnitParams& params);

    UserUnit(const UserUnit&) = delete;
    UserUnit& operator=(const UserUnit&) = delete;

    /**
     * Applies one replicated variable-data payload from a sync beat: assigns the payload, records the sync mask,
     * re-seats both shared poses.
     */
    void UpdateUnitData(const SSTIUnitVariableData& payload, std::uint32_t intelStateFlags);

    /**
     * Added in our engine implementation: `UpdateUnitData` in steps, so the sync apply (`wld_ParallelSync`) can run the
     * per-unit copies on user workers.
     */
    bool ApplyUnitPayload(const SSTIUnitVariableData& payload, std::uint32_t intelStateFlags);
    void ApplyUnitPoses();
    void FinishUnitDataLinks();
#if SCFA_ARCH_64BIT
    /**
     * Added in our engine implementation (sim_SyncUnitDelta): `UpdateUnitData` for a short record, applied over
     * the last whole one.
     */
    void UpdateUnitHotData(const SSTIUnitHotData& payload, std::uint32_t intelStateFlags);
#endif

    /**
     * Added in our engine implementation: true when `UpdateUnitData(payload)` may run UI Lua - the unit goes busy (and
     * leaves the selection) or it inherits the selection sets of a newly resolved factory creator.
     */
    [[nodiscard]] bool UnitDataUpdateRunsLua(const SSTIUnitVariableData& payload) const;

    /**
     * Removes one selection-set name from this unit's persisted
     * selection-set container.
     */
    void RemoveSelectionSet(const char* selectionSetName);

    /**
     * Returns whether this unit currently stores one named selection-set key.
     */
    bool HasSelectionSet(const char* selectionSetName) const;

    [[nodiscard]] bool IsRepeatQueueEnabled() const;

    /**
     * Client-side transport cargo drop pre-orders.
     * Backed by a static registry indexed by mParams.mEntityId so sizeof(UserUnit) remains 0x3E8.
     */
    static void QueueTransportPreOrders(
      const scfa::fastvector<UserUnit*>& units,
      const SSTICommandIssueData& order,
      bool clearQueue
    );
    void QueueTransportPreOrder(const SSTICommandIssueData& order, bool clearQueue);
    void ClearTransportPreOrders();
    static bool RemoveTransportPreOrderById(std::int32_t commandId);
    static bool UpdateTransportPreOrderPositionById(std::int32_t commandId, const moho::math::Vector3f& newPos);
    [[nodiscard]] std::vector<SSTICommandIssueData> GetTransportPreOrders() const;
    [[nodiscard]] bool HasTransportPreOrders() const;
    [[nodiscard]] static bool HasAnyTransportPreOrders();
    [[nodiscard]] static const std::unordered_map<std::uint32_t, std::vector<SSTICommandIssueData>>&
    GetAllTransportPreOrders();
    void DispatchDisembarkedPreOrders();

    /**
     * One unit as the pre-order dispatch sees it: from the session in a game, from a table in tests.
     */
    struct SPreOrderUnitState
    {
      bool mKnown = false; // the session has this entity
      bool mDead = false;
      bool mAttached = false; // still carried (attachment parent set)
      bool mSameArmy = false; // a unit of the dispatching unit's army
    };
    using PreOrderUnitLookup = std::function<SPreOrderUnitState(std::uint32_t entityId)>;

    /**
     * What one dispatch does. `mGroup` lists who gets `mOrders` as one command each, own id last.
     */
    struct SPreOrderDispatchPlan
    {
      bool mDrop = false; // no player controls the unit: its pre-orders were dropped
      bool mWait = false; // a squad mate with the same orders, or an order's target, is still carried
      std::vector<std::uint32_t> mGroup;
      std::vector<SSTICommandIssueData> mOrders; // after the late-lander handover to a living builder
    };

    /**
     * Decides a dispatch for `ownEntityId` and updates the pre-order registry the way the dispatch does (dispatched
     * queues removed, builders recorded).
     */
    [[nodiscard]] static SPreOrderDispatchPlan PlanTransportPreOrderDispatch(
      std::uint32_t ownEntityId,
      bool controlledByPlayer,
      std::int32_t gameTick,
      const PreOrderUnitLookup& lookup
    );
    /**
     * The player picked this carried unit through its drop hologram (SelectCargoUnits, a band box);
     * remembered until it lands, dies or the switch goes off.
     */
    static void MarkCargoPicked(std::uint32_t entityId);
    [[nodiscard]] static bool IsCargoPicked(std::uint32_t entityId);
    /**
     * Drops every unit's pre-orders, held orders, bracket overrides and dispatch bookkeeping (the session ends).
     */
    static void ClearAllTransportPreOrderState();
    /**
     * True when both units hold pre-orders with the same command ids in the same order; only such
     * units are sent their orders as one group command.
     */
    [[nodiscard]] static bool HaveSameTransportPreOrders(std::uint32_t lhsEntityId, std::uint32_t rhsEntityId);
    /**
     * True for a replicated attachment-parent id that names a parent (not 0, not the invalid sentinel).
     */
    [[nodiscard]] static bool IsAttachmentParentRef(std::uint32_t parentRef);
    /**
     * True when an entity update moves the attachment parent from a parent to none (the unit left it).
     */
    [[nodiscard]] static bool IsDetachTransition(std::uint32_t oldParentRef, std::uint32_t newParentRef);

    /**
     * Added in our engine implementation (`ui_QueueOverDying`): held orders. The simulation drops a building order when
     * the engineer finds a dying structure's body on the place, so the order waits on this client until the body is
     * gone, and only then is it sent, as an ordinary one. Meanwhile an engineer that is too far away walks there. They
     * are kept with the transport pre-orders, whose drawing, dragging and deleting serves both, and with
     * `ui_TransportPreOrders` off too; a unit has the one kind or the other.
     *
     * `HoldOrder` is asked for each order the player gives. It takes a building over a dying structure, and every order
     * with Shift for a unit that already holds one. An order that replaces the queue drops what the unit holds. False:
     * nobody has to wait and the order goes out as ever; else `others` are the units that get it now.
     */
    [[nodiscard]] static bool HoldOrder(
      CWldSession& session,
      const scfa::fastvector<UserUnit*>& units,
      const SSTICommandIssueData& order,
      bool clearQueue,
      scfa::fastvector<UserUnit*>& others
    );
    /**
     * Once a beat: sends the held orders whose place is free or that waited too long, in the order they were given,
     * and drops those of units that died, were loaded or are no longer the player's. `draggedOrder` (-1: none) stays
     * while the player drags it.
     */
    static void SendHeldOrders(CWldSession& session, CmdId draggedOrder);
    [[nodiscard]] bool HoldsOrders() const;
    /**
     * Whether an order sent now would reach the unit: it lives, the player commands it, and nothing carries it.
     */
    [[nodiscard]] bool TakesOrders(CWldSession& session);
    /**
     * Takes back the order the unit was given last if it is a held one; false when the unit holds none.
     */
    bool DropLastHeldOrder();

    void SetSelectionBracketPositionOverride(const moho::math::Vector3f& pos);
    void ClearSelectionBracketPositionOverride();
    [[nodiscard]] bool HasSelectionBracketPositionOverride() const;
    [[nodiscard]] moho::math::Vector3f GetSelectionBracketPositionOverride() const;
    [[nodiscard]] static const std::unordered_map<std::uint32_t, moho::math::Vector3f>&
    GetAllSelectionBracketPositionOverrides();

  public:
    // The three RTTI base records are real base classes: `UserEntity` is the
    // primary, then `IUnit` and `CScriptObject`. The constructor walks them in
    // exactly that order, so the members below start where it copies
    // `SCreateUnitParams::mConstDat`.

    /**
     * The create packet's constant data, as the sim publishes it.
     */
    SCreateUnitConstantData mUnitConstDat;
    /**
     * The replicated per-beat payload the sim publishes for this unit.
     * `CWldSession::DoBeat` hands one of these to `UserUnit::UpdateUnitData`,
     * which assigns it over this member, so every live-state field the UI
     * reads about a unit lives inside it.
     */
    SSTIUnitVariableData mUnitVarDat;

    /**
     * `mUnitVarDat.mCreator` resolved to a live entity and held weakly;
     * `UpdateUnitData` re-points it whenever the replicated id changes.
     * `mUnitVarDat.mCreator` resolved to a live entity and held weakly;
     * `UpdateUnitData` re-points it whenever the replicated id changes.
     */
    WeakPtr<UserEntity> mCreator;
    UserCommandQueue* mManager;
    UserCommandQueue* mFactoryManager;
    fa::set<fa::string> mSelectionSets;
    bool mQueueEmptyCached;
    bool mIsEngineer;
    bool mIsFactory;
    bool mPlannedFactoryChecked{false}; // Added in our engine implementation (`ui_FactoryPreOrders`)
    std::uint32_t mIntelStateFlags;
  };
  // Enforced unconditionally: the whole sim->UI unit handoff writes through
  // these offsets, and the class only reaches them because `UserEntity`,
  // `IUnit` and `CScriptObject` are real bases. If one of those three ever
  // changes size the asserts below are what catches it.

  using UserUnitCanAttackTarget_LuaFuncDef = ::moho::CScrLuaBinder;

  using UserUnitGetFootPrintSize_LuaFuncDef = ::moho::CScrLuaBinder;

  using UserUnitGetUnitId_LuaFuncDef = ::moho::CScrLuaBinder;

  using UserUnitGetEntityId_LuaFuncDef = ::moho::CScrLuaBinder;

  using UserUnitGetBlueprint_LuaFuncDef = ::moho::CScrLuaBinder;

  using UserUnitHasUnloadCommandQueuedUp_LuaFuncDef = ::moho::CScrLuaBinder;

  using UserUnitProcessInfo_LuaFuncDef = ::moho::CScrLuaBinder;

  using UserUnitIsAutoMode_LuaFuncDef = ::moho::CScrLuaBinder;

  using UserUnitIsAutoSurfaceMode_LuaFuncDef = ::moho::CScrLuaBinder;

  using UserUnitIsRepeatQueue_LuaFuncDef = ::moho::CScrLuaBinder;

  using UserUnitIsInCategory_LuaFuncDef = ::moho::CScrLuaBinder;

  using UserUnitGetStat_LuaFuncDef = ::moho::CScrLuaBinder;

  using UserUnitIsStunned_LuaFuncDef = ::moho::CScrLuaBinder;

  using UserUnitSetCustomName_LuaFuncDef = ::moho::CScrLuaBinder;

  using UserUnitGetCustomName_LuaFuncDef = ::moho::CScrLuaBinder;

  using UserUnitAddSelectionSet_LuaFuncDef = ::moho::CScrLuaBinder;

  using UserUnitRemoveSelectionSet_LuaFuncDef = ::moho::CScrLuaBinder;

  using UserUnitHasSelectionSet_LuaFuncDef = ::moho::CScrLuaBinder;

  using UserUnitGetSelectionSets_LuaFuncDef = ::moho::CScrLuaBinder;

  using UserUnitGetHealth_LuaFuncDef = ::moho::CScrLuaBinder;

  using UserUnitGetMaxHealth_LuaFuncDef = ::moho::CScrLuaBinder;

  using UserUnitGetBuildRate_LuaFuncDef = ::moho::CScrLuaBinder;

  using UserUnitIsOverchargePaused_LuaFuncDef = ::moho::CScrLuaBinder;

  using UserUnitIsDead_LuaFuncDef = ::moho::CScrLuaBinder;

  using UserUnitIsIdle_LuaFuncDef = ::moho::CScrLuaBinder;

  using UserUnitGetFocus_LuaFuncDef = ::moho::CScrLuaBinder;

  using UserUnitGetGuardedEntity_LuaFuncDef = ::moho::CScrLuaBinder;

  using UserUnitGetCreator_LuaFuncDef = ::moho::CScrLuaBinder;

  using UserUnitGetPosition_LuaFuncDef = ::moho::CScrLuaBinder;

  using UserUnitGetArmy_LuaFuncDef = ::moho::CScrLuaBinder;

  using UserUnitGetFuelRatio_LuaFuncDef = ::moho::CScrLuaBinder;

  using UserUnitGetShieldRatio_LuaFuncDef = ::moho::CScrLuaBinder;

  using UserUnitGetWorkProgress_LuaFuncDef = ::moho::CScrLuaBinder;

  using UserUnitGetEconData_LuaFuncDef = ::moho::CScrLuaBinder;

  using UserUnitGetCommandQueue_LuaFuncDef = ::moho::CScrLuaBinder;

  /**
   * Rebuilds/resolves one user-unit command queue and returns whether it
   * currently contains the supplied command-issue helper.
   */
  [[nodiscard]] bool
  UserUnitManagerContainsCommandIssueHelper(UserCommandQueue* manager, const UserCommandIssueHelper* helper) noexcept;

  [[nodiscard]] UserCommandIssueHelper* FindCommandIssueHelperInSession(CWldSession* session, CmdId commandId) noexcept;

  [[nodiscard]] EUnitCommandType ResolveCommandIssueHelperCommandType(const UserCommandIssueHelper& helper) noexcept;

  /**
   * Exposes the file-local func_GetEntitiesUnderCursor to the other TUs that walk a command's units: rebuilds the
   * helper's cursor set when dirty and returns it.
   */
  [[nodiscard]] WeakSet<UserUnit>* ResolveCommandIssueCursorEntities(UserCommandIssueHelper& helper) noexcept;

  /**
   * Resolves one command-target world position: returns entity position when target type is `Entity` and weak owner
   * resolves, returns inline target position for `Position`, otherwise returns `Invalid<moho::math::Vector3f>()`.
   */
  [[nodiscard]] moho::math::Vector3<float> ResolvePositionFromTarget(const UserTarget& target) noexcept;

  /**
   * Resolves one command-target entity owner when target type is `Entity` (`1`) and the weak-owner slot is non-null;
   * returns null otherwise.
   */
  [[nodiscard]] UserEntity* DecodeEntityFromCommandTargetIfEntity(const UserTarget* target) noexcept;

  /**
   * its callers open-code around it. Rebuilds one user-unit command queue and returns the first live command-issue
   * helper in it, or null when the queue holds none. This is the unit's *current* order.
   */
  [[nodiscard]] UserCommandIssueHelper* ResolveUserUnitFrontCommandIssueHelper(UserCommandQueue* manager) noexcept;

  /**
   * cross-TU form of the file-local `GetLastQueuedUserCommandHelper` (returns the most recent non-null queued helper,
   * scanning backward from the logical tail and skipping retired slots).
   */
  [[nodiscard]] UserCommandIssueHelper* GetUserUnitManagerLastQueuedHelper(UserCommandQueue* manager) noexcept;

  /**
   * Returns the queue's live link run: `primaryLinks` while no issue is pending, otherwise the `resolvedLinks` view,
   * rebuilt first when the pending-issue ring has dirtied it.
   */
  [[nodiscard]] scfa::fastvector_n<WeakPtr<UserCommandIssueHelper>, 2>*
  GetUserUnitManagerQueueLinks(UserCommandQueue* manager) noexcept;

  /**
   * Clears one user-unit command-issue queue and pushes a reset marker entry, marking the resolved-link range dirty.
   * Exposed so the client-side `ISSUE_Command` keystone (Sim.cpp) can reset a unit queue on a clearing command.
   */
  void ResetUserUnitManagerState(UserCommandQueue* manager, std::int32_t commandType);

  /**
   * Appends one pending Add edit for `helper` to a user-unit command queue and enqueues the matching select-unit update
   * event. `index` is the issue data's `mIndex`; -1 appends.
   */
  void UserUnitManagerAdd(UserCommandQueue* manager, UserCommandIssueHelper* helper, CmdId cmdId, CmdId index);

  /**
   * Returns the number of resolved command-queue link entries currently held by one user-unit command manager (the
   * depth the client-side `ISSUE_Command` keystone caps at 500 before enqueuing).
   */
  [[nodiscard]] std::int32_t GetUserUnitManagerQueueSize(UserCommandQueue* managerPtr) noexcept;

  /**
   * (`struct_UserUnitManager::Get(...)->_M_finish - 2`, i.e. the raw last resolved link entry's helper pointer) with no
   * null-skip - unlike `GetLastQueuedUserCommandHelper`/`ResolveUserUnitFrontCommandIssueHelper`.
   */
  [[nodiscard]] UserCommandIssueHelper* GetUserUnitManagerQueueTailHelperRaw(UserCommandQueue* manager) noexcept;

  /**
   * Walks `manager`'s resolved command-queue link entries front to back and returns the first entry whose blueprint
   * pointer equals `candidateBlueprint` AND whose own command-graph anchor world position.
   */
  [[nodiscard]] UserCommandIssueHelper* FindColocatedQueuedBuildOrderInManager(
    UserCommandQueue* manager,
    const moho::math::Vector3f& dragPosition,
    const REntityBlueprint* candidateBlueprint
  ) noexcept;

  /**
   * Changed in our engine implementation (server mode): this build skips a null (released) link, because the server can
   * release a command while the queue still names it.
   */
  [[nodiscard]] bool
  UserUnitManagerQueueHasUniformCommandType(UserCommandQueue* manager, EUnitCommandType commandType) noexcept;

  /**
   * Walks `manager`'s resolved command-queue link entries front to back. Once the scan reaches `helper` itself.
   */
  void RestartQueuedCommandsFromHelper(
    UserCommandQueue* manager,
    UserCommandIssueHelper* helper,
    EUnitCommandType matchCommandType,
    EUnitCommandType restartCommandType
  ) noexcept;

  /**
   * Appends a "select unit" local update event to one command-issue helper's ring queue (when needed) and inserts
   * `unit` into that event's weak-set. Defined in Sim.cpp; declared here so `UserUnitManagerAdd` can invoke it.
   */
  void QueueCommandIssueSelectUnitEvent(UserCommandIssueHelper* helper, CmdId cmdId, UserUnit* unit);

  /**
   * Appends a "deselect unit" local update event to one command-issue helper's ring queue (when needed) and inserts
   * `unit` into that event's weak-set.
   */
  void QueueCommandIssueDeselectUnitEvent(UserCommandIssueHelper* helper, CmdId cmdId, UserUnit* unit);

  /**
   * Records that `helper` has been locally removed from `manager`'s tracked queue: pushes one
   * `UserManagerHelperEntry{mCommandId=tag, Remove, helper, -1}` onto the manager's pending issue queue (the third.
   */
  void RecordUnitManagerCommandHelperRemoval(
    UserCommandIssueHelper* helper,
    UserCommandQueue* manager,
    std::int32_t tag
  ) noexcept;

  /**
   * Changed in our engine implementation (server mode), no binary address. Clears `mHelper` on every pending edit of
   * `queue` that names `helper` and marks the resolved links dirty, so the rebuild skips those edits.
   */
  void ForgetHelperInQueueEdits(UserCommandQueue* queue, const UserCommandIssueHelper& helper) noexcept;

  using UserUnitGetMissileInfo_LuaFuncDef = ::moho::CScrLuaBinder;

  /**
   * Runs world-space placement validation, then rejects when nearby visible static or still-being-built units, or
   * queued mobile-build commands, overlap the candidate skirt.
   */
  bool USERUNIT_CanBeBuiltAt(
    CWldSession& session,
    const RUnitBlueprint* buildBlueprint,
    const SCoordsVec2& buildPosition,
    bool allowCommandOverlap,
    SOccupationResult* buildInfo,
    const UserCommandIssueHelper* ignoredCommand = nullptr,
    std::int32_t ignoredPreOrderId = 0,
    std::int32_t candidateCommandId = 0
  );

  /**
   * Converts one cell-origin placement probe into world-space center
   * coordinates and forwards to the world-space buildability path.
   */
  bool USERUNIT_CanBeBuiltAt(
    CWldSession& session,
    const RUnitBlueprint* buildBlueprint,
    const SOCellPos& cellPosition,
    bool allowCommandOverlap,
    SOccupationResult* buildInfo
  );

  /**
   * Added in our engine implementation (`ui_SnapBlockedBuildings`): what keeps a building off its place in `area`, as
   * `USERUNIT_CanBeBuiltAt` has it: the structures the player sees and the queued buildings. Each with whether it and
   * `buildBlueprint` gain adjacency from each other, which only the player's own do.
   */
  void USERUNIT_CollectBuildNeighbours(
    CWldSession& session,
    const RUnitBlueprint& buildBlueprint,
    const scfa::Rect2f& area,
    std::vector<build_snap::Neighbour>& neighbours
  );

  /**
   * Checks whether all currently selected user units are within each unit's own build-distance limit from the snapped
   * placement center for one candidate blueprint footprint.
   */
  bool USERUNIT_WithinBuildDistance(
    CWldSession& session,
    const RUnitBlueprint* buildBlueprint,
    const SCoordsVec2& buildPosition
  );

  /**
   * Converts one Lua object to `UserUnit*`, raising Lua errors for missing or
   * type-mismatched game-object payloads while allowing destroyed-object slots.
   */
  [[nodiscard]] UserUnit* GetUserUnitOptional(const LuaPlus::LuaObject& object, LuaPlus::LuaState* state);

  /**
   * Typed accessor for the embedded IUnit bridge subobject.
   */
  [[nodiscard]] const IUnit* GetIUnitBridge(const UserUnit* self) noexcept;
  [[nodiscard]] IUnit* GetIUnitBridge(UserUnit* self) noexcept;

  /**
   * Collects the target unit blueprints of every pending `Upgrade` command in `unit`'s active command queue into `out`,
   * in queue order, allowing duplicates (each queued upgrade helper's build blueprint upcast to `RUnitBlueprint`).
   */
  void CollectUpgradeCommandTargetBlueprints(UserUnit* unit, fa::list<const RUnitBlueprint*>& out);

  /**
   * Bridge for the `cfunc_IssueDockCommandL` worker: whether one candidate platform unit is currently idle enough (not
   * busy, no pending command-queue entries) to be a dock target. Wraps the file-local `IsDockTargetQueueIdle`.
   */
  [[nodiscard]] bool USERUNIT_IsDockTargetIdle(const UserUnit* unit) noexcept;

  /**
   * Bridge for the `cfunc_IssueDockCommandL` worker: resolves one unit's most recent queued command-issue helper, or
   * `nullptr` when the unit has no queued command.
   */
  [[nodiscard]] const UserCommandIssueHelper* GetLastQueuedUserCommandAnchor(const UserUnit* unit) noexcept;

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_UserUnitCanAttackTargetL`.
   */
  int cfunc_UserUnitCanAttackTarget(lua_State* luaContext);

  /**
   * Publishes the `UserUnit:CanAttackTarget(target, rangeCheck)` Lua binder.
   */
  CScrLuaInitForm* func_UserUnitCanAttackTarget_LuaFuncDef();

  /**
   * Resolves one user-unit, one target-entity, and one range-check flag; then
   * pushes whether the unit can attack that target.
   */
  int cfunc_UserUnitCanAttackTargetL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_UserUnitGetFootPrintSizeL`.
   */
  int cfunc_UserUnitGetFootPrintSize(lua_State* luaContext);

  /**
   * Publishes the `UserUnit:GetFootPrintSize()` Lua binder.
   */
  CScrLuaInitForm* func_UserUnitGetFootPrintSize_LuaFuncDef();

  /**
   * Returns the larger footprint axis (`max(SizeX, SizeZ)`) for one user unit.
   */
  int cfunc_UserUnitGetFootPrintSizeL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_UserUnitGetUnitIdL`.
   */
  int cfunc_UserUnitGetUnitId(lua_State* luaContext);

  /**
   * Publishes the `UserUnit:GetUnitId()` Lua binder.
   */
  CScrLuaInitForm* func_UserUnitGetUnitId_LuaFuncDef();

  /**
   * Pushes one user-unit blueprint id string.
   */
  int cfunc_UserUnitGetUnitIdL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_UserUnitGetBlueprintL`.
   */
  int cfunc_UserUnitGetBlueprint(lua_State* luaContext);

  /**
   * Publishes the `blueprint = UserUnit:GetBlueprint()` Lua binder.
   */
  CScrLuaInitForm* func_UserUnitGetBlueprint_LuaFuncDef();

  /**
   * Resolves one user unit and pushes its Lua blueprint object.
   */
  int cfunc_UserUnitGetBlueprintL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_UserUnitIsAutoModeL`.
   */
  int cfunc_UserUnitIsAutoMode(lua_State* luaContext);

  /**
   * Publishes the `UserUnit:IsAutoMode()` Lua binder.
   */
  CScrLuaInitForm* func_UserUnitIsAutoMode_LuaFuncDef();

  /**
   * Pushes one user-unit auto-mode flag.
   */
  int cfunc_UserUnitIsAutoModeL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_UserUnitIsAutoSurfaceModeL`.
   */
  int cfunc_UserUnitIsAutoSurfaceMode(lua_State* luaContext);

  /**
   * Publishes the `UserUnit:IsAutoSurfaceMode()` Lua binder.
   */
  CScrLuaInitForm* func_UserUnitIsAutoSurfaceMode_LuaFuncDef();

  /**
   * Pushes one user-unit auto-surface-mode flag.
   */
  int cfunc_UserUnitIsAutoSurfaceModeL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_UserUnitIsRepeatQueueL`.
   */
  int cfunc_UserUnitIsRepeatQueue(lua_State* luaContext);

  /**
   * Publishes the `UserUnit:IsRepeatQueue()` Lua binder.
   */
  CScrLuaInitForm* func_UserUnitIsRepeatQueue_LuaFuncDef();

  /**
   * Pushes one user-unit repeat-queue flag.
   */
  int cfunc_UserUnitIsRepeatQueueL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback context and forwards to `cfunc_UserUnitGetEntityIdL`.
   */
  int cfunc_UserUnitGetEntityId(lua_State* luaContext);

  /**
   * Publishes the `UserUnit:GetEntityId()` Lua binder definition.
   */
  CScrLuaInitForm* func_UserUnitGetEntityId_LuaFuncDef();

  /**
   * Validates one `UserUnit` argument and pushes its entity id as string.
   */
  int cfunc_UserUnitGetEntityIdL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_UserUnitHasUnloadCommandQueuedUpL`.
   */
  int cfunc_UserUnitHasUnloadCommandQueuedUp(lua_State* luaContext);

  /**
   * Publishes the `UserUnit:HasUnloadCommandQueuedUp()` Lua binder.
   */
  CScrLuaInitForm* func_UserUnitHasUnloadCommandQueuedUp_LuaFuncDef();

  /**
   * Returns whether the transport this unit is attached to already has an
   * unload command queued.
   */
  int cfunc_UserUnitHasUnloadCommandQueuedUpL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_UserUnitProcessInfoL`.
   */
  int cfunc_UserUnitProcessInfo(lua_State* luaContext);

  /**
   * Publishes the `UserUnit:ProcessInfoPair(key, value)` Lua binder.
   */
  CScrLuaInitForm* func_UserUnitProcessInfo_LuaFuncDef();

  /**
   * Validates `UserUnit`, key, and value arguments, then forwards one
   * process-info pair update to the active sim driver.
   */
  int cfunc_UserUnitProcessInfoL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_UserUnitSetCustomNameL`.
   */
  int cfunc_UserUnitSetCustomName(lua_State* luaContext);

  /**
   * Publishes the `UserUnit:SetCustomName(name)` Lua binder.
   */
  CScrLuaInitForm* func_UserUnitSetCustomName_LuaFuncDef();

  /**
   * Validates one `UserUnit` and one custom-name string, then forwards the
   * update as a `ProcessInfoPair("CustomName", value)` command.
   */
  int cfunc_UserUnitSetCustomNameL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_UserUnitAddSelectionSetL`.
   */
  int cfunc_UserUnitAddSelectionSet(lua_State* luaContext);

  /**
   * Publishes the `UserUnit:AddSelectionSet(name)` Lua binder.
   */
  CScrLuaInitForm* func_UserUnitAddSelectionSet_LuaFuncDef();

  /**
   * Resolves one `UserUnit` plus one selection-set name and inserts the name
   * into the unit's selection-set container.
   */
  int cfunc_UserUnitAddSelectionSetL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_UserUnitRemoveSelectionSetL`.
   */
  int cfunc_UserUnitRemoveSelectionSet(lua_State* luaContext);

  /**
   * Publishes the `UserUnit:RemoveSelectionSet(name)` Lua binder.
   */
  CScrLuaInitForm* func_UserUnitRemoveSelectionSet_LuaFuncDef();

  /**
   * Resolves one `UserUnit` plus one selection-set name and erases that name
   * from the unit's selection-set container.
   */
  int cfunc_UserUnitRemoveSelectionSetL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_UserUnitGetSelectionSetsL`.
   */
  int cfunc_UserUnitGetSelectionSets(lua_State* luaContext);

  /**
   * Publishes the `UserUnit:GetSelectionSets()` Lua binder.
   */
  CScrLuaInitForm* func_UserUnitGetSelectionSets_LuaFuncDef();

  /**
   * Returns a Lua array of selection-set names currently attached to one
   * `UserUnit`.
   */
  int cfunc_UserUnitGetSelectionSetsL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_UserUnitIsInCategoryL`.
   */
  int cfunc_UserUnitIsInCategory(lua_State* luaContext);

  /**
   * Publishes the `UserUnit:IsInCategory(category)` Lua binder definition.
   */
  CScrLuaInitForm* func_UserUnitIsInCategory_LuaFuncDef();

  /**
   * Returns whether one `UserUnit` matches one category string argument.
   */
  int cfunc_UserUnitIsInCategoryL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_UserUnitGetHealthL`.
   */
  int cfunc_UserUnitGetHealth(lua_State* luaContext);

  /**
   * Publishes the `UserUnit:GetHealth()` Lua binder definition.
   */
  CScrLuaInitForm* func_UserUnitGetHealth_LuaFuncDef();

  /**
   * Returns current health for one user-unit as Lua number.
   */
  int cfunc_UserUnitGetHealthL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_UserUnitGetMaxHealthL`.
   */
  int cfunc_UserUnitGetMaxHealth(lua_State* luaContext);

  /**
   * Publishes the `UserUnit:GetMaxHealth()` Lua binder definition.
   */
  CScrLuaInitForm* func_UserUnitGetMaxHealth_LuaFuncDef();

  /**
   * Returns max health for one user-unit as Lua number.
   */
  int cfunc_UserUnitGetMaxHealthL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_UserUnitGetBuildRateL`.
   */
  int cfunc_UserUnitGetBuildRate(lua_State* luaContext);

  /**
   * Publishes the `UserUnit:GetBuildRate()` Lua binder definition.
   */
  CScrLuaInitForm* func_UserUnitGetBuildRate_LuaFuncDef();

  /**
   * Returns current build-rate value for one user-unit as Lua number.
   */
  int cfunc_UserUnitGetBuildRateL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_UserUnitIsOverchargePausedL`.
   */
  int cfunc_UserUnitIsOverchargePaused(lua_State* luaContext);

  /**
   * Publishes the `UserUnit:IsOverchargePaused()` Lua binder definition.
   */
  CScrLuaInitForm* func_UserUnitIsOverchargePaused_LuaFuncDef();

  /**
   * Returns overcharge-paused state for one user-unit as Lua boolean.
   */
  int cfunc_UserUnitIsOverchargePausedL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_UserUnitIsDeadL`.
   */
  int cfunc_UserUnitIsDead(lua_State* luaContext);

  /**
   * Publishes the `UserUnit:IsDead()` Lua binder definition.
   */
  CScrLuaInitForm* func_UserUnitIsDead_LuaFuncDef();

  /**
   * Returns true when input user-unit is missing or reports dead.
   */
  int cfunc_UserUnitIsDeadL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_UserUnitGetFuelRatioL`.
   */
  int cfunc_UserUnitGetFuelRatio(lua_State* luaContext);

  /**
   * Publishes the `UserUnit:GetFuelRatio()` Lua binder definition.
   */
  CScrLuaInitForm* func_UserUnitGetFuelRatio_LuaFuncDef();

  /**
   * Returns current fuel ratio for one user-unit as Lua number.
   */
  int cfunc_UserUnitGetFuelRatioL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_UserUnitGetShieldRatioL`.
   */
  int cfunc_UserUnitGetShieldRatio(lua_State* luaContext);

  /**
   * Publishes the `UserUnit:GetShieldRatio()` Lua binder definition.
   */
  CScrLuaInitForm* func_UserUnitGetShieldRatio_LuaFuncDef();

  /**
   * Returns current shield ratio for one user-unit as Lua number.
   */
  int cfunc_UserUnitGetShieldRatioL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_UserUnitGetWorkProgressL`.
   */
  int cfunc_UserUnitGetWorkProgress(lua_State* luaContext);

  /**
   * Publishes the `UserUnit:GetWorkProgress()` Lua binder definition.
   */
  CScrLuaInitForm* func_UserUnitGetWorkProgress_LuaFuncDef();

  /**
   * Returns current unit work-progress ratio as Lua number.
   */
  int cfunc_UserUnitGetWorkProgressL(LuaPlus::LuaState* state);

  /**
   * FAF community binary-patch addition (FA-Binary-Patches section/UserUnit.cpp). `UserUnit:GetInterpolatedPosition()`:
   * the mesh's interpolated position as a plain {x, y, z} array, or nothing without a mesh.
   */
  int cfunc_UserUnitGetInterpolatedPosition(lua_State* luaContext);
  CScrLuaInitForm* func_UserUnitGetInterpolatedPosition_LuaFuncDef();
  int cfunc_UserUnitGetInterpolatedPositionL(LuaPlus::LuaState* state);

  /**
   * FAF community binary-patch addition (FA-Binary-Patches section/UserUnit.cpp). `UserUnit:GetFractionComplete()`: the
   * unit's synced build fraction.
   */
  int cfunc_UserUnitGetFractionComplete(lua_State* luaContext);
  CScrLuaInitForm* func_UserUnitGetFractionComplete_LuaFuncDef();
  int cfunc_UserUnitGetFractionCompleteL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_UserUnitGetStatL`.
   */
  int cfunc_UserUnitGetStat(lua_State* luaContext);

  /**
   * Publishes the `UserUnit:GetStat(name[, defaultVal])` Lua binder.
   */
  CScrLuaInitForm* func_UserUnitGetStat_LuaFuncDef();

  /**
   * Resolves one stat query (with optional default) and pushes one stat-table
   * result, or `nil`.
   */
  int cfunc_UserUnitGetStatL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_UserUnitIsStunnedL`.
   */
  int cfunc_UserUnitIsStunned(lua_State* luaContext);

  /**
   * Publishes the `UserUnit:IsStunned()` Lua binder.
   */
  CScrLuaInitForm* func_UserUnitIsStunned_LuaFuncDef();

  /**
   * Pushes one stunned-state boolean from replicated user-unit runtime state.
   */
  int cfunc_UserUnitIsStunnedL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_UserUnitGetCustomNameL`.
   */
  int cfunc_UserUnitGetCustomName(lua_State* luaContext);

  /**
   * Publishes the `UserUnit:GetCustomName()` Lua binder.
   */
  CScrLuaInitForm* func_UserUnitGetCustomName_LuaFuncDef();

  /**
   * Pushes one custom-name string (or `nil` when empty).
   */
  int cfunc_UserUnitGetCustomNameL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_UserUnitHasSelectionSetL`.
   */
  int cfunc_UserUnitHasSelectionSet(lua_State* luaContext);

  /**
   * Publishes the `UserUnit:HasSelectionSet(name)` Lua binder.
   */
  CScrLuaInitForm* func_UserUnitHasSelectionSet_LuaFuncDef();

  /**
   * Pushes one boolean membership result for the provided selection-set name.
   */
  int cfunc_UserUnitHasSelectionSetL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_UserUnitIsIdleL`.
   */
  int cfunc_UserUnitIsIdle(lua_State* luaContext);

  /**
   * Publishes the `UserUnit:IsIdle()` Lua binder.
   */
  CScrLuaInitForm* func_UserUnitIsIdle_LuaFuncDef();

  /**
   * Pushes one idle-state boolean derived from busy + queue-empty state.
   */
  int cfunc_UserUnitIsIdleL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_UserUnitGetFocusL`.
   */
  int cfunc_UserUnitGetFocus(lua_State* luaContext);

  /**
   * Publishes the `UserUnit:GetFocus()` Lua binder.
   */
  CScrLuaInitForm* func_UserUnitGetFocus_LuaFuncDef();

  /**
   * Pushes focused target user-unit Lua object, or `nil` when unresolved.
   */
  int cfunc_UserUnitGetFocusL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_UserUnitGetGuardedEntityL`.
   */
  int cfunc_UserUnitGetGuardedEntity(lua_State* luaContext);

  /**
   * Publishes the `UserUnit:GetGuardedEntity()` Lua binder.
   */
  CScrLuaInitForm* func_UserUnitGetGuardedEntity_LuaFuncDef();

  /**
   * Pushes guarded-target user-unit Lua object, or `nil` when unresolved.
   */
  int cfunc_UserUnitGetGuardedEntityL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_UserUnitGetCreatorL`.
   */
  int cfunc_UserUnitGetCreator(lua_State* luaContext);

  /**
   * Publishes the `UserUnit:GetCreator()` Lua binder.
   */
  CScrLuaInitForm* func_UserUnitGetCreator_LuaFuncDef();

  /**
   * Pushes creator user-unit Lua object, or `nil` when unavailable.
   */
  int cfunc_UserUnitGetCreatorL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_UserUnitGetPositionL`.
   */
  int cfunc_UserUnitGetPosition(lua_State* luaContext);

  /**
   * Publishes the `UserUnit:GetPosition()` Lua binder.
   */
  CScrLuaInitForm* func_UserUnitGetPosition_LuaFuncDef();

  /**
   * Pushes world position as one Lua VECTOR3 object.
   */
  int cfunc_UserUnitGetPositionL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_UserUnitGetArmyL`.
   */
  int cfunc_UserUnitGetArmy(lua_State* luaContext);

  /**
   * Publishes the `UserUnit:GetArmy()` Lua binder.
   */
  CScrLuaInitForm* func_UserUnitGetArmy_LuaFuncDef();

  /**
   * Pushes one-based army index for the unit owner, preserving `-1` sentinel.
   */
  int cfunc_UserUnitGetArmyL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_UserUnitGetEconDataL`.
   */
  int cfunc_UserUnitGetEconData(lua_State* luaContext);

  /**
   * Publishes the `UserUnit:GetEconData()` Lua binder.
   */
  CScrLuaInitForm* func_UserUnitGetEconData_LuaFuncDef();

  /**
   * Pushes one Lua table with per-second economy lanes for this user unit.
   */
  int cfunc_UserUnitGetEconDataL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_UserUnitGetCommandQueueL`.
   */
  int cfunc_UserUnitGetCommandQueue(lua_State* luaContext);

  /**
   * Publishes the `UserUnit:GetCommandQueue()` Lua binder.
   */
  CScrLuaInitForm* func_UserUnitGetCommandQueue_LuaFuncDef();
  int cfunc_UserUnitSetSelectionBracketPositionOverride(lua_State* luaContext);
  int cfunc_UserUnitSetSelectionBracketPositionOverrideL(LuaPlus::LuaState* state);
  CScrLuaInitForm* func_UserUnitSetSelectionBracketPositionOverride_LuaFuncDef();

  int cfunc_UserUnitClearSelectionBracketPositionOverride(lua_State* luaContext);
  int cfunc_UserUnitClearSelectionBracketPositionOverrideL(LuaPlus::LuaState* state);
  CScrLuaInitForm* func_UserUnitClearSelectionBracketPositionOverride_LuaFuncDef();

  /**
   * Pushes one Lua array of queued command descriptors (`ID`, `type`,
   * `position`) for this user unit.
   */
  int cfunc_UserUnitGetCommandQueueL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_UserUnitGetMissileInfoL`.
   */
  int cfunc_UserUnitGetMissileInfo(lua_State* luaContext);

  /**
   * Publishes the `UserUnit:GetMissileInfo()` Lua binder.
   */
  CScrLuaInitForm* func_UserUnitGetMissileInfo_LuaFuncDef();

  /**
   * Pushes one Lua table with tactical/nuke silo build and storage counters.
   */
  int cfunc_UserUnitGetMissileInfoL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_SetCurrentFactoryForQueueDisplayL`.
   */
  int cfunc_SetCurrentFactoryForQueueDisplay(lua_State* luaContext);

  /**
   * Publishes the global `SetCurrentFactoryForQueueDisplay(unit)` Lua binder.
   */
  CScrLuaInitForm* func_SetCurrentFactoryForQueueDisplay_LuaFuncDef();

  /**
   * Rebuilds current UI factory queue view from one optional user-unit object
   * and pushes the resulting queue table (or nil).
   */
  int cfunc_SetCurrentFactoryForQueueDisplayL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_GetBlueprintUserL`.
   */
  int cfunc_GetBlueprintUser(lua_State* luaContext);

  /**
   * Publishes the global user-Lua `GetBlueprint` binder.
   */
  CScrLuaInitForm* func_GetBlueprintUser_LuaFuncDef();

  /**
   * Resolves one `UserUnit` Lua object argument and pushes its unit blueprint
   * Lua object result.
   */
  int cfunc_GetBlueprintUserL(LuaPlus::LuaState* state);

} // namespace moho

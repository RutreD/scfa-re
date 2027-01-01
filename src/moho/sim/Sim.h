// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "scfa/core/containers/DList.h"
#include "../../scfa/core/reflection/Reflection.h"
#include "../../legacy/containers/String.h"
#include "../../legacy/containers/Vector.h"
#include "../command/ICommandSink.h"
#include "../resource/ISimResources.h"
#include "CDebugCanvas.h"
#include "CSimConVarInstanceBase.h"
#include "SimDriver.h"
#include "scfa/core/algorithms/MD5.h"
#include "scfa/core/containers/FastVector.h"
#include "scfa/core/containers/Rect2.h"
#include "legacy/containers/Deque.h"
#include "lua/LuaObject.h"
#include "moho/entity/Entity.h"
#include "moho/collision/CColPrimitiveBase.h"
#include "moho/render/RDebugOverlay.h"
#include "moho/sim/CRandomStream.h"
#include "moho/sim/DirtyEntityOrder.h"
#include "moho/sim/SSTICommandSource.h"
#include "moho/misc/WeakSet.h"
#include "moho/task/CTaskThread.h"
#include "SDesyncInfo.h"
#include "SSyncFilter.h"
#include <cstddef>
#include <cstdint>
#include <cstdio>

namespace moho
{
  class Shield;
  struct SPhysConstants;
  struct SSyncData;
  struct SUnitConstructionParams;
  struct ArmyLaunchInfo;
  class CDecalBuffer;
  class CCommandDB;
  class CUnitCommand;
  class EntityDB;
  class CAiFormationDBImpl;
  class CSimConVarBase;
  class Unit;
  class CAniPose;

#if SCFA_SERVER_MODE
  class Entity;
  class Sim;
  struct SSyncData;

  /**
   * Added in our engine implementation, server mode (plan §8, WP6): lets the server route what
   * sim Lua writes for a player (remote/SyncRouting.h). Null by default and in lockstep, where
   * nothing below changes. Calls come on the sim's thread.
   */
  class ISyncRouting
  {
  public:
    virtual ~ISyncRouting() = default;

    /**
     * What sim Lua's `GetFocusArmy()` sees: a 0-based army or -1.
     */
    [[nodiscard]] virtual std::int32_t FocusForLua() const noexcept = 0;
    /**
     * A command source's `SimCallback` or Lua call starts or ends (`mCurCommandSource`).
     */
    virtual void EnterCommand(Sim& sim) = 0;
    virtual void LeaveCommand(Sim& sim) = 0;
    /**
     * Sim Lua's `SetFocusArmy`, which on a server moves the current view and not the sim's filter.
     */
    virtual void SetFocusFromLua(std::int32_t army) = 0;
    /**
     * A print line from sim Lua: true if it went to a player, and stays out of the packet.
     */
    virtual bool Print(const fa::string& line) = 0;
    /**
     * The beat's `Sync` table, written and not yet emptied.
     */
    virtual void OnSyncTable(Sim& sim, LuaPlus::LuaObject& syncTable, const SSyncData& packet) = 0;
  };

  /**
   * Added in our engine implementation, server mode (plan WP5.1): what `Sim::Sync` tells its
   * observer (`Sim::SetSyncObserver`). Calls come on the sim's thread, in walk order; an
   * observer only reads.
   */
  class CSyncObserver
  {
  public:
    virtual ~CSyncObserver() = default;

    /**
     * An entity the walk is about to sync. `Entity::Sync` clears state the packet carries (`mRequestRefreshUI`) after
     * copying it; an observer that rebuilds another view's packet reads it here.
     */
    virtual void OnEntityWillSync(
      Entity& entity
    )
    {
      (void)entity;
    }

    /**
     * An entity the walk just synced (its `Sync` has run): the beat's dirty run, or every entity on a focus change.
     */
    virtual void OnEntitySynced(
      Entity& entity
    )
    {
      (void)entity;
    }

    /**
     * The walk is done and the beat's packet holds every entity record it will carry.
     */
    virtual void OnSyncWalkDone(
      Sim& sim,
      const SSyncData& packet
    )
    {
      (void)sim;
      (void)packet;
    }

    /**
     * Plan WP5.14: `CCommandDB::PublishSyncData` has run, so the beat's packet holds its command records (descriptors,
     * packets, removals, releases). After `OnSyncWalkDone`, on every beat, before the `Sync` table is written.
     */
    virtual void OnCommandsPublished(
      Sim& sim,
      const SSyncData& packet
    )
    {
      (void)sim;
      (void)packet;
    }
  };
#endif

  /**
   * Folds one reflected value into `md5`: primitives and enums by their bytes, strings with their terminator, objects
   * field by field, pointers and indexed containers by element count then elements.
   */
  void REF_UpdateMD5(scfa::MD5Context& md5, const scfa::RRef& ref, std::FILE* traceFile, int indentDepth);
} // namespace moho

namespace moho
{
  /**
   * Added in our engine implementation (`sim_LogfGate`): `Sim::Logf` tests whether the sync log
   * wants text before the variadic call, so a beat with no log open passes no arguments (same
   * log, same sim).
   */
  extern bool sim_LogfGate;

  /**
   * Keep local id aliases visible even when transitive Entity typedef visibility
   * is disrupted during partial IntelliSense parses.
   */
  using EntId = std::int32_t;
  struct EntIdUniverse;

  class PathTables;
  class COGrid;
  class LuaState;
  class LaunchInfoBase;
  class LaunchInfoNew;
  class LaunchInfoLoad;
  class RRuleGameRules;
  class CSimResources;
  class STIMap;
  class SimArmy;
  class CArmyImpl;
  class CEffectManagerImpl;
  class CSimSoundManager;
  struct SParticleBuffer;
  template <class T>
  class EntitySetTemplate;
  struct RUnitBlueprint;
  class CScrLuaInitForm;
  /**
   * Full definition lives in moho/render/camera/CameraImpl.h; only used here
   * as the element type of a fa::vector<T> member (SimDriver.h forward-
   * declares it the same way for SSyncData::mFollowCameras).
   */
  struct SCamFollowParams;
  struct SCamShakeParams;

  /**
   * Dispatches one factory command payload across selected factories and
   * returns the shared command object when enqueue succeeds.
   */
  [[nodiscard]] CUnitCommand* IssueFactoryCommandToSelectedUnits(
    Sim* sim,
    const EntitySetTemplate<Unit>& selectedUnits,
    const SSTICommandIssueData& commandIssueData,
    bool clearQueue
  );

  /**
   * Dispatches one command payload across selected units and returns the
   * shared command object when queue insertion succeeds.
   */
  [[nodiscard]] CUnitCommand* IssueCommandToSelectedUnits(
    Sim* sim,
    EntitySetTemplate<Unit>& selectedUnits,
    const SSTICommandIssueData& commandIssueData,
    bool clearQueue
  );

  /**
   * Displaces the army's own stationary/air mobile blockers out of a pending
   * build rect so a structure can be placed.
   */
  void SIM_TryToBuild(Sim* sim, CArmyImpl* army, scfa::Rect2i* rect, char requireIdle);

  /**
   * Resolves one Lua blueprint-id argument into `RUnitBlueprint*`, raising a typed Lua error for non-string non-nil
   * values. Returns `nullptr` when the stack slot is nil or the lookup fails.
   */
  [[nodiscard]] RUnitBlueprint* ResolveUnitBlueprintFromLuaArgument(
    LuaPlus::LuaState* state,
    const LuaPlus::LuaStackObject& blueprintObject,
    const char* functionName
  );

  /**
   * Added in our engine implementation: the most build orders one script call may give. A million take hundreds of
   * megabytes, a few million end a 32-bit game, and a script's infinite count is over two billion.
   */
  inline constexpr int kMaxBuildOrdersPerCall = 1'000'000;

  /**
   * One pending pose copy of the `TryCopyPose` binding (`Sim::mPendingPoseCopies`), queued when the source unit's and
   * the destination entity's mesh and skeleton match. `SimDriver.h` has the type, as `Sim::Sync` swaps the list into
   * the sync data.
   */
  using SPendingPoseCopy = SEntityPoseUpdateEntry;

  class Sim final : public ICommandSink
  {
  public:
    /**
     * Tears down every subsystem in reverse-construction order: task stages,
     * databases, armies, RNG, path tables, sim vars, effect/decal/sound managers,
     * synclog files, Lua state, sync-filter storage, intrusive entity/shield/
     * overlay lists, and finally the desync log lanes. Clears `sInstance`.
     *
     * The `virtual` is what gives it its vtable slot, so it stays though the class
     * is final.
     */
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunnecessary-virtual-specifier"
    virtual ~Sim();
#pragma clang diagnostic pop

    /**
     * Tests whether the ogrid cell rectangle `loc` is clear of live blocking units. Builds an identity-oriented box (Y
     * half-extent 100) over the rect, gathers unit entities in it, and returns false if any live.
     */
    [[nodiscard]] static bool LocationIsFree(Sim* sim, Unit* ignore, scfa::Rect2i* loc, char requireIdle);

    /**
     * Resolves surface collisions for `unit` against a pre-gathered set of collision `collisions`. For every result
     * deep enough to matter, props get their `OnCollision` Lua script fired.
     */
    static void DoCollisionsFor(Sim* sim, Unit* unit, scfa::core::FastVectorN<CollisionResult, 10>* collisions);

    /**
     * @param sourceId
     */
    void SetCommandSource(CommandSourceId sourceId) override;

    void OnCommandSourceTerminated() override;

    /**
     * Validates one remote beat checksum against the local rolling hash ring,
     * records desync details on mismatch, and clears the cached desync log list.
     */
    void VerifyChecksum(const scfa::MD5Digest&, CSeqNo) override;

    void RequestPause() override;

    void Resume() override;

    void SingleStep() override;

    /**
     * Cheat-gated unit creation entrypoint that resolves blueprint and builds
     * `SUnitConstructionParams` for the internal construction path.
     */
    void CreateUnit(uint32_t, const RResId& blueprintId, const SCoordsVec2&, float) override;

    /**
     * `ICommandSink` slot 7, a cheat command: creates prop `blueprint` at the
     * position, unrotated, via `PROP_Create`.
     */
    void CreateProp(const char*, const moho::math::Vector3f&) override;

    /**
     * Looks up entity by id, validates command-source permissions, then invokes
     * `Entity::Destroy()` on the target.
     */
    void DestroyEntity(EntId) override;

    void WarpEntity(EntId, const VTransform&) override;

    /**
     * Applies one UI/info key-value command to a controllable live unit.
     */
    void ProcessInfoPair(EntId entityId, scfa::StrArg key, scfa::StrArg val) override;

    /**
     * Validates command-id ownership, collects controllable units, and forwards
     * through UNIT_IssueCommand dispatch closure.
     */
    void
    IssueCommand(const BVSet<EntId, EntIdUniverse>&, const SSTICommandIssueData& commandIssueData, bool flag) override;

    /**
     * Validates command-id ownership, collects controllable factories, and
     * emits one shared command through the factory-dispatch lane.
     */
    void IssueFactoryCommand(
      const BVSet<EntId, EntIdUniverse>&,
      const SSTICommandIssueData& commandIssueData,
      bool
    ) override;

    void IncreaseCommandCount(CmdId, int) override;

    void DecreaseCommandCount(CmdId, int) override;

    void SetCommandTarget(CmdId, const SSTITarget&) override;

    void SetCommandType(CmdId, EUnitCommandType) override;

    void SetCommandCells(CmdId, scfa::core::FastVector<SOCellPos> const&, moho::math::Vector3<float> const&) override;

    void RemoveCommandFromUnitQueue(CmdId, EntId) override;

    void ExecuteLuaInSim(const char*, const LuaPlus::LuaObject&) override;

    /**
     * Imports `/lua/SimCallbacks.lua` and invokes `DoCallback(name,args,units)`
     * with an optional selected-unit Lua table payload.
     */
    void LuaSimCallback(const char*, const LuaPlus::LuaObject&, const BVSet<EntId, EntIdUniverse>&) override;

    /**
     * Builds a temporary selected-unit entity set and forwards the command line
     * to the sim debug-command parser/dispatcher.
     */
    void ExecuteDebugCommand(
      const char*,
      moho::math::Vector3<float> const&,
      uint32_t,
      BVSet<EntId, EntIdUniverse> const&
    ) override;

    /**
     * Parses `SetArmyColor` sim-command args and writes packed color lanes
     * into the selected army's player/army color fields.
     */
    static int SetArmyColor(
      Sim* sim,
      CSimConCommand::ParsedCommandArgs* commandArgs,
      moho::math::Vector3f* worldPos,
      CArmyImpl* focusArmy,
      EntitySetTemplate<Unit>* selectedUnits
    );

    /**
     * `DamageUnit <amount>` console command. Builds one single-target `CDamage` of type "Debug" carrying the parsed
     * amount, clears the instigator so the damage is attributed to nobody.
     */
    static int DamageUnit(
      Sim* sim,
      CSimConCommand::ParsedCommandArgs* commandArgs,
      moho::math::Vector3f* worldPos,
      CArmyImpl* focusArmy,
      EntitySetTemplate<Unit>* selectedUnits
    );

    /**
     * Toggles one debug overlay by name, or prints available overlays and
     * prefix-match diagnostics when selection is omitted/ambiguous.
     */
    static int dbg(
      Sim* sim,
      CSimConCommand::ParsedCommandArgs* commandArgs,
      moho::math::Vector3f* worldPos,
      CArmyImpl* focusArmy,
      EntitySetTemplate<Unit>* selectedUnits
    );

    /**
     * Enables upkeep consumption for each currently selected unit.
     */
    static int DebugSetConsumptionActive(
      Sim* sim,
      CSimConCommand::ParsedCommandArgs* commandArgs,
      moho::math::Vector3f* worldPos,
      CArmyImpl* focusArmy,
      EntitySetTemplate<Unit>* selectedUnits
    );

    /**
     * Disables upkeep consumption for each currently selected unit.
     */
    static int DebugSetConsumptionInActive(
      Sim* sim,
      CSimConCommand::ParsedCommandArgs* commandArgs,
      moho::math::Vector3f* worldPos,
      CArmyImpl* focusArmy,
      EntitySetTemplate<Unit>* selectedUnits
    );

    /**
     * Marks selected units as production-active and dispatches
     * `OnProductionActive`.
     */
    static int DebugSetProductionActive(
      Sim* sim,
      CSimConCommand::ParsedCommandArgs* commandArgs,
      moho::math::Vector3f* worldPos,
      CArmyImpl* focusArmy,
      EntitySetTemplate<Unit>* selectedUnits
    );

    /**
     * Marks selected units as production-inactive and dispatches
     * `OnProductionInActive`.
     */
    static int DebugSetProductionInActive(
      Sim* sim,
      CSimConCommand::ParsedCommandArgs* commandArgs,
      moho::math::Vector3f* worldPos,
      CArmyImpl* focusArmy,
      EntitySetTemplate<Unit>* selectedUnits
    );

    /**
     * Enables per-unit AI debug-state display for currently selected units.
     */
    static int DebugAIStatesOn(
      Sim* sim,
      CSimConCommand::ParsedCommandArgs* commandArgs,
      moho::math::Vector3f* worldPos,
      CArmyImpl* focusArmy,
      EntitySetTemplate<Unit>* selectedUnits
    );

    /**
     * `path_GeneratePreview` sim command. Runs a background pathfind preview (drag-to-move UI) for the largest eligible
     * selected unit, updating the focus army's cached `PathPreviewFinder`; clears it when no unit qualifies.
     */
    static int path_GeneratePreview(
      Sim* sim,
      CSimConCommand::ParsedCommandArgs* commandArgs,
      moho::math::Vector3f* worldPos,
      CArmyImpl* focusArmy,
      EntitySetTemplate<Unit>* selectedUnits
    );

    /**
     * Disables per-unit AI debug-state display for currently selected units and
     * clears published AI debug stats.
     */
    static int DebugAIStatesOff(
      Sim* sim,
      CSimConCommand::ParsedCommandArgs* commandArgs,
      moho::math::Vector3f* worldPos,
      CArmyImpl* focusArmy,
      EntitySetTemplate<Unit>* selectedUnits
    );

    /**
     * Parses `TrackStats <true|false|reset>` and either toggles selected-unit
     * tracking for the focus army or clears `RealTimeStats` for all armies.
     */
    static int TrackStats(
      Sim* sim,
      CSimConCommand::ParsedCommandArgs* commandArgs,
      moho::math::Vector3f* worldPos,
      CArmyImpl* focusArmy,
      EntitySetTemplate<Unit>* selectedUnits
    );

    /**
     * Aggregates live units by `RUnitBlueprint*`, sorts by descending count,
     * and logs one `"<blueprintId> <count>"` line per entry.
     */
    static int DumpUnits(
      Sim* sim,
      CSimConCommand::ParsedCommandArgs* commandArgs,
      moho::math::Vector3f* worldPos,
      CArmyImpl* focusArmy,
      EntitySetTemplate<Unit>* selectedUnits
    );

    /**
     * `DebugDumpArmyStats <armyIndex>` console callback: parses the index argument, resolves that army out of
     * `mArmiesList`, and dumps its stat snapshot through `CArmyStats::DumpStats`.
     */
    static int DebugDumpArmyStats(
      Sim* sim,
      CSimConCommand::ParsedCommandArgs* commandArgs,
      moho::math::Vector3f* worldPos,
      CArmyImpl* focusArmy,
      EntitySetTemplate<Unit>* selectedUnits
    );

    /**
     * Toggles fog-of-war visibility for every army recon database.
     */
    static int SallyShears(
      Sim* sim,
      CSimConCommand::ParsedCommandArgs* commandArgs,
      moho::math::Vector3f* worldPos,
      CArmyImpl* focusArmy,
      EntitySetTemplate<Unit>* selectedUnits
    );

    /**
     * Increases focus-army extra storage and credits current stored resources.
     */
    static int BlingBling(
      Sim* sim,
      CSimConCommand::ParsedCommandArgs* commandArgs,
      moho::math::Vector3f* worldPos,
      CArmyImpl* focusArmy,
      EntitySetTemplate<Unit>* selectedUnits
    );

    /**
     * Resets focus-army extra storage deltas back to zero.
     */
    static int ZeroExtraStorage(
      Sim* sim,
      CSimConCommand::ParsedCommandArgs* commandArgs,
      moho::math::Vector3f* worldPos,
      CArmyImpl* focusArmy,
      EntitySetTemplate<Unit>* selectedUnits
    );

    /**
     * Parses three impulse components, applies the impulse to each selected
     * unit's motion controller, and forces each unit into `LAYER_Air`.
     */
    static int AddImpulse(
      Sim* sim,
      CSimConCommand::ParsedCommandArgs* commandArgs,
      moho::math::Vector3f* worldPos,
      CArmyImpl* focusArmy,
      EntitySetTemplate<Unit>* selectedUnits
    );

    /**
     * Flushes recon databases for every army currently present in the sim.
     */
    static int ReconFlush(
      Sim* sim,
      CSimConCommand::ParsedCommandArgs* commandArgs,
      moho::math::Vector3f* worldPos,
      CArmyImpl* focusArmy,
      EntitySetTemplate<Unit>* selectedUnits
    );

    /**
     * Kills every unit in the requested armies, or every army when no army
     * indexes are supplied.
     */
    static int KillAll(
      Sim* sim,
      CSimConCommand::ParsedCommandArgs* commandArgs,
      moho::math::Vector3f* worldPos,
      CArmyImpl* focusArmy,
      EntitySetTemplate<Unit>* selectedUnits
    );

    /**
     * Destroys every unit in the requested armies, or every army when no army
     * indexes are supplied.
     */
    static int DestroyAll(
      Sim* sim,
      CSimConCommand::ParsedCommandArgs* commandArgs,
      moho::math::Vector3f* worldPos,
      CArmyImpl* focusArmy,
      EntitySetTemplate<Unit>* selectedUnits
    );

    /**
     * Purges entities by category token (`all`, `entity`, `projectile`, `unit`,
     * `shield`, `other`, `prop`) and optional army index.
     */
    static int Purge(
      Sim* sim,
      CSimConCommand::ParsedCommandArgs* commandArgs,
      moho::math::Vector3f* worldPos,
      CArmyImpl* focusArmy,
      EntitySetTemplate<Unit>* selectedUnits
    );

    /**
     * Creates one emitter at the current world cursor when the command
     * includes a blueprint argument.
     */
    static int efx_NewEmitter(
      Sim* sim,
      CSimConCommand::ParsedCommandArgs* commandArgs,
      moho::math::Vector3f* worldPos,
      CArmyImpl* focusArmy,
      EntitySetTemplate<Unit>* selectedUnits
    );

    /**
     * Resolves one bone name + emitter blueprint token list and attaches each
     * emitter token to every selected unit.
     */
    static int efx_AttachEmitter(
      Sim* sim,
      CSimConCommand::ParsedCommandArgs* commandArgs,
      moho::math::Vector3f* worldPos,
      CArmyImpl* focusArmy,
      EntitySetTemplate<Unit>* selectedUnits
    );

    /**
     * Parses optional light-particle command args and dispatches
     * `IEffectManager::CreateLightParticle` at the cursor position.
     */
    static int AddLightParticle(
      Sim* sim,
      CSimConCommand::ParsedCommandArgs* commandArgs,
      moho::math::Vector3f* worldPos,
      CArmyImpl* focusArmy,
      EntitySetTemplate<Unit>* selectedUnits
    );

    /**
     * Joins command args #1..N with spaces and sends the joined text to
     * `scfa::Logf("%s", ...)`.
     */
    static int Log(
      Sim* sim,
      CSimConCommand::ParsedCommandArgs* commandArgs,
      moho::math::Vector3f* worldPos,
      CArmyImpl* focusArmy,
      EntitySetTemplate<Unit>* selectedUnits
    );

    /**
     * Joins command args #1..N with spaces and sends the joined text to
     * `scfa::Warnf("%s", ...)`.
     */
    static int SimWarn(
      Sim* sim,
      CSimConCommand::ParsedCommandArgs* commandArgs,
      moho::math::Vector3f* worldPos,
      CArmyImpl* focusArmy,
      EntitySetTemplate<Unit>* selectedUnits
    );

    /**
     * Joins command args #1..N with spaces and terminates via `scfa::Die("%s", ...)`. Returns int (Lua C function ABI)
     * but body always exits via scfa::Die. Cannot be [[noreturn]] (C4646) — the attribute requires a void return.
     */
    static int SimError(
      Sim* sim,
      CSimConCommand::ParsedCommandArgs* commandArgs,
      moho::math::Vector3f* worldPos,
      CArmyImpl* focusArmy,
      EntitySetTemplate<Unit>* selectedUnits
    );

    /**
     * moho::Sim *, std::vector<fa::string> * Prints the current gravity value, or parses a new scalar and writes it
     * into `mPhysConstants->mGravity.y` as a downward acceleration.
     */
    static int sim_Gravity(
      Sim* sim,
      CSimConCommand::ParsedCommandArgs* commandArgs,
      moho::math::Vector3f* worldPos,
      CArmyImpl* focusArmy,
      EntitySetTemplate<Unit>* selectedUnits
    );

    /**
     * No-op debug command callback lane.
     */
    static int SimAssert(
      Sim* sim,
      CSimConCommand::ParsedCommandArgs* commandArgs,
      moho::math::Vector3f* worldPos,
      CArmyImpl* focusArmy,
      EntitySetTemplate<Unit>* selectedUnits
    );

    /**
     * Triggers an intentional null-write crash for debug fault testing.
     */
    static int SimCrash(
      Sim* sim,
      CSimConCommand::ParsedCommandArgs* commandArgs,
      moho::math::Vector3f* worldPos,
      CArmyImpl* focusArmy,
      EntitySetTemplate<Unit>* selectedUnits
    );

    /**
     * Triggers an intentional null-write crash for debug fault testing.
     */
    static int sim_DebugCrash(
      Sim* sim,
      CSimConCommand::ParsedCommandArgs* commandArgs,
      moho::math::Vector3f* worldPos,
      CArmyImpl* focusArmy,
      EntitySetTemplate<Unit>* selectedUnits
    );

    /**
     * Debug console-command stub for the `sim_TestFunc` test entry: prints
     * this sim instance's own address and returns.
     */
    static int sim_TestFunc(
      Sim* sim,
      CSimConCommand::ParsedCommandArgs* commandArgs,
      moho::math::Vector3f* worldPos,
      CArmyImpl* focusArmy,
      EntitySetTemplate<Unit>* selectedUnits
    );

    /**
     * Resolves one scenario script callback name from command args and calls
     * `ScenarioInfo.Env[name]` if present; warns when the callback is missing.
     */
    static int ScenarioMethod(
      Sim* sim,
      CSimConCommand::ParsedCommandArgs* commandArgs,
      moho::math::Vector3f* worldPos,
      CArmyImpl* focusArmy,
      EntitySetTemplate<Unit>* selectedUnits
    );

    /**
     * Builds one Lua expression from sim-command args #1..N, exposes the first selected unit as global
     * `__selected_unit`, executes the expression, then clears `__selected_unit`.
     */
    static int SimLua(
      Sim* sim,
      CSimConCommand::ParsedCommandArgs* commandArgs,
      moho::math::Vector3f* worldPos,
      CArmyImpl* focusArmy,
      EntitySetTemplate<Unit>* selectedUnits
    );

    /**
     * `DebugSetPlayableRect x0 y0 x1 y1` - parses the four integer bounds into a `scfa::Rect2i` and hands it to
     * `STIMap::SetPlayableMapRect`, then mirrors the accepted change into Sim Lua by running `SyncPlayableRect({...})`.
     */
    static int DebugSetPlayableRect(
      Sim* sim,
      CSimConCommand::ParsedCommandArgs* commandArgs,
      moho::math::Vector3f* worldPos,
      CArmyImpl* focusArmy,
      EntitySetTemplate<Unit>* selectedUnits
    );

    /**
     * Builds and executes `DebugMoveCamera(x0,y0,x1,y1)` in Sim Lua using
     * command args #1..#4.
     */
    static int DebugMoveCamera(
      Sim* sim,
      CSimConCommand::ParsedCommandArgs* commandArgs,
      moho::math::Vector3f* worldPos,
      CArmyImpl* focusArmy,
      EntitySetTemplate<Unit>* selectedUnits
    );

    void AdvanceBeat(int) override;

    /**
     * Added in our engine implementation (SimBeatTimes.h, headless --load-trace): the load record of the beat that
     * just ended, every `kSimLoadTraceEvery` beats while recording. Reads only.
     */
    void NoteLoadTrace() const;

    /**
     * Sets the game-ended latch used by sim-side game-over checks.
     */
    void EndGame() override;

    /**
     * Returns the number of army slots currently present in `mArmiesList`.
     */
    [[nodiscard]] int ArmyCount() const;

    /**
     * Validates every unit in a command unit-set against command-source access
     * rules, with cheat fallback for invalid/forbidden entries.
     */
    bool OkayToMessWith(CUnitCommand* cmd);

    /**
     * Allows access to one army when it is in-game and the current command
     * source is whitelisted; otherwise defers to cheat gating.
     */
    bool OkayToMessWith(SimArmy* army);

    /**
     * Resolves entity owner army and applies the same command-source policy as
     * `OkayToMessWith(SimArmy*)`.
     */
    bool OkayToMessWith(Entity* entity);

    /**
     * Resolves (and lazily allocates) the Sim convar instance slot indexed by `var->mIndex`.
     */
    CSimConVarInstanceBase* GetSimVar(CSimConVarBase* var);

    [[nodiscard]]
    LuaPlus::LuaState* GetLuaState() const noexcept;

    /**
     * Returns the currently bound simulation resources interface lane.
     */
    [[nodiscard]] const ISimResources* GetResources() const;

    /**
     * Writes formatted text to the current sim log file when logging is enabled.
     */
    void LogfAlways(const char* fmt, ...);

    /**
     * The formatted text goes only to the `/synclog` file and the recording desync recorder (`IsSyncLogOn`), so with
     * neither the variadic call is skipped; the arguments are still evaluated, as before.
     */
    template <typename... Args>
    void Logf(
      const char* const fmt,
      const Args... args
    )
    {
      if (!sim_LogfGate || IsSyncLogOn()) {
        LogfAlways(fmt, args...);
      }
    }

    /**
     * Added in our engine implementation (issue #216): whether sync-log text is wanted, by the `/synclog` file or the
     * desync recorder. The call sites that format lines only for the log test this.
     */
    [[nodiscard]] bool IsSyncLogOn() const noexcept;

    /**
     * Formats a message and appends it to the pending sim print-line buffer.
     */
    void Printf(const char* fmt, ...);

    /**
     * Allocates one `CArmyImpl` per scenario army-launch entry, stores it in `mArmiesList`, and fires the Lua
     * `OnCreateArmyBrain(armyIndex, brain, armyName, playerName)` callback for each new army with a `try/Warnf` guard.
     */
    void CreateArmies(
      const fa::vector<ArmyLaunchInfo>& launchInfo,
      const fa::vector<LuaPlus::LuaObject>& armySetupObjects,
      const LuaPlus::LuaObject& scenarioInfoOptions
    );

    /**
     * Checks launch option `PrebuiltUnits`; when enabled (`"On"`), calls the global Lua function
     * `InitializePrebuiltUnits` once for each non-civilian army using the army name string.
     */
    void PostInitialize(const LuaPlus::LuaObject& launchOptions);

    /**
     * Returns the active beat debug canvas, allocating it lazily on first use.
     */
    CDebugCanvas* GetDebugCanvas();

    /**
     * Registers one entity-set intrusive node in the sim EntityDB set registry.
     */
    void RegisterEntitySet(EntitySetBase* set);

    /**
     * Returns the shared particle buffer, allocating and binding it lazily on
     * first use.
     */
    SParticleBuffer* GetParticleBuffer();

    /**
     * Produces one sync packet for the current frame using the supplied sync filter.
     */
    void Sync(const SSyncFilter& filter, SSyncData*& outSyncData);

#if SCFA_SERVER_MODE
    /**
     * Added in our engine implementation, server mode (plan WP5.1, WP4.1): the sync walk's observer, null by default
     * and in lockstep.
     */
    static void SetSyncObserver(CSyncObserver* observer) noexcept;
    /**
     * The observer set now (null by default); one that replaces it may pass the calls on.
     */
    [[nodiscard]] static CSyncObserver* SyncObserver() noexcept;
    /**
     * Added in our engine implementation, server mode (plan WP6): null by default and in lockstep.
     */
    static void SetSyncRouting(ISyncRouting* routing) noexcept;
#endif

    /**
     * Verifies save mode is allowed and serializes this `Sim` into the provided write archive.
     */
    void SaveState(scfa::WriteArchive* archive);
    /**
     * Added in our engine implementation (issue #578): true while `SaveState` would refuse, i.e. while a campaign
     * cinematic plays (`/lua/cinematics.lua::IsOpEnded`: entering an NIS sets `ScenarioInfo.OpEnded` until it ends).
     */
    [[nodiscard]] bool SaveRefusedNow();

    /**
     * Destroys live units, drains the deferred deletion queue, shuts down the
     * sim sound manager, and latches `mDidProcess`.
     */
    void Shutdown();

    [[nodiscard]] Unit* CreateUnitForScript(const SUnitConstructionParams& params, bool doCallback);

    /**
     * Constructs one unit with no unit-cap gate, for the scenario's initial army unit. `Unit`'s params constructor is
     * private to this tree with `Sim` as its friend.
     */
    [[nodiscard]] Unit* CreateInitialArmyUnit(const SUnitConstructionParams& params);

  private:
    /**
     * Rotates the active sim checksum log file, trims stale retained log files,
     * and opens the beat-scoped log file for the current beat.
     */
    void FlushLog();

    /**
     * Applies unit-cap checks and constructs the runtime Unit object.
     */
    Unit* CreateUnit(const SUnitConstructionParams& params, bool doCallback);

  public:
    /**
     * Transfers `unit` (and any transport-carried and attached units, recursively) to `newArmy` by constructing a
     * replacement Unit under the new army, migrating pose/health/name, re-populating transport storage.
     */
    [[nodiscard]] Unit* TransferUnit(Unit* unit, CArmyImpl* newArmy);

    bool CheatsEnabled();

    /**
     * Returns the current command-source lane, or `nullptr` for sentinel id.
     */
    [[nodiscard]] const SSTICommandSource* GetCurrentCommandSource() const;

    /**
     * Returns current command-source display name, or `"???"` when the source
     * sentinel is active.
     */
    const char* GetCurrentCommandSourceName() const;

    /**
     * A player's state report for `beat` differs from this game's state: the desync goes to the session and the log.
     */
    void RaiseDesync(int beat, int source, const scfa::MD5Digest& ours, const scfa::MD5Digest& reported);

    /**
     * Returns the terrain-grid center of the current map using the backing
     * heightfield dimensions, with zero Y.
     */
    [[nodiscard]] moho::math::Vector3f CenterOfMap() const;

  private:
    bool ValidateNewCommandId(CmdId cmdId, const char* callsiteName) const;

    /**
     * Parses one or more sim debug command segments, resolves each segment through the sim-console registry, applies
     * cheat gating, and dispatches command handlers.
     */
    void TryParseSimCommand(
      const char* command,
      const moho::math::Vector3<float>& worldPos,
      CArmyImpl* focusArmy,
      EntitySetTemplate<Unit>& selectedUnits
    );

    /**
     * Refreshes command/visibility blips for the active sim frame.
     */
    void RefreshBlips();

    /**
     * Rebuilds the per-beat simulation checksum digest.
     */
    void UpdateChecksum();

    /**
     * Core Sim load-serialization routine used by Sim serializer callback.
     */
    void SerializeLoadBody(scfa::ReadArchive* archive);

    /**
     * Serializes `mMapData->mPlayableRect`, then writes the internal loaded
     * `Rect2i` vector lane as count + element records.
     */
    void SerMapData(scfa::WriteArchive* archive);

    /**
     * Reads playable map rectangle data from archive, applies it to `mMapData`,
     * and refreshes the two internal cached `Rect2i` vector lanes.
     */
    void SerMapData(scfa::ReadArchive* archive);

    /**
     * Serializes owned army pointers from `mArmiesList` as count + owned
     * `SimArmy` raw-pointer entries.
     */
    void SerArmies(scfa::WriteArchive* archive);

    /**
     * Reads owned army pointers from archive into `mArmiesList` using
     * archive-count resize + per-entry owned pointer load.
     */
    void SerArmies(scfa::ReadArchive* archive);

    /**
     * Writes one unowned entity-pointer chain from `mCoordEntities` and
     * terminates the stream with a null entity sentinel.
     */
    void SerDirtyEnts(scfa::WriteArchive* archive);

    /**
     * Reads one unowned entity-pointer chain and relinks each entity's
     * dirty-list node into `mCoordEntities` until a null sentinel is reached.
     */
    void SerDirtyEnts(scfa::ReadArchive* archive);

    /**
     * Serializes active sim-convar pairs as `(name, lexical value)` strings,
     * followed by an empty-name sentinel.
     */
    void SerVars(scfa::WriteArchive* archive);

    /**
     * Reads `(name, lexical value)` console-variable pairs until an empty-name sentinel; resolves each name in the
     * `simcons` registry, lazily creates the per-Sim convar instance in `mSimVars`.
     */
    void SerVars(scfa::ReadArchive* archive);

    /**
     * Core Sim save-serialization routine used by Sim serializer callback.
     */
    void SerializeSaveBody(scfa::WriteArchive* archive);

    /**
     * CArmyImpl binary methods read several Sim internals directly.
     */
    friend class CArmyImpl;
    friend void SimSerializerLoadThunk(scfa::ReadArchive* archive, void* objectPtr, int, scfa::RRef*);
    friend void SimSerializerSaveThunk(scfa::WriteArchive* archive, void* objectPtr, int, scfa::RRef*);

  public:
    static scfa::RType* sType;

    /**
     * Global "current sim" singleton. Set by Sim::Create right after the
     * instance is constructed and cleared by ~Sim. Distinct from the Lua
     * global-userdata pointer installed via lua_setglobaluserdata.
     */
    static Sim* sInstance;

    /**
     * Factory constructor. Zero/initializes every Sim member, seeds the command source vector and focus army from the
     * launch info, optionally opens the synclog file, builds a fresh `LuaState`.
     */
    explicit Sim(LaunchInfoBase* info);

    /**
     * New-game initialization pass. Fills the subsystems the constructor left null: disk watcher, decal buffer, per-run
     * RNG stream, physics constants, ArmySetup Lua table, heightfield bounds.
     */
    void Setup(LaunchInfoNew* info);

    /**
     * Load-game initialization pass. Deserializes this Sim from the saved archive, refreshes heightfield bounds,
     * re-binds every loaded prop into the entity DB.
     */
    void Load(LaunchInfoLoad* loadInfo);

    /**
     * Factory entry point.
     */
    [[nodiscard]] static Sim* Create(const std::shared_ptr<LaunchInfoBase>& launchInfo);

    /**
     * Clamps `rect` to the heightfield bounds, writes `elevation` into every covered cell, records the flattened rect
     * into the cached/loaded map-rect lists.
     */
    void FlattenMapRect(const scfa::Rect2i& rect, float elevation);

    fa::string mLogFilePrefix;
    std::FILE* mLog;
    fa::string mDesyncLogLine;
    fa::list<fa::string> mDesyncLogLines;
    bool mIsDesyncFree;

    scfa::MD5Context mContext;
    scfa::MD5Digest mSimHashes[128];
    fa::vector<SDesyncInfo> mDesyncs;
    CEffectManagerImpl* mEffectManager;
    CSimSoundManager* mSoundManager;
    RRuleGameRules* mRules;
    STIMap* mMapData;

    std::shared_ptr<CSimResources> mSimResources;
    LuaPlus::LuaState* mLuaState;
    bool mGameEnded;
    bool mGameOver;
    int32_t mPausedByCommandSource;
    bool mSingleStep;
    bool mAdvancedThisTick;
    bool mCheatsEnabled;
    fa::vector<int> mCheaters;
    uint32_t mCurBeat;
    /**
     * Set in AdvanceBeat, cleared in Sync.
     * Acts as a "processed this beat" latch rather than beat counter state.
     */
    bool mDidProcess;
    uint32_t mCurTick;
    CRandomStream* mRngState;
    COGrid* mOGrid;
    fa::vector<CArmyImpl*> mArmiesList;
    fa::vector<SSTICommandSource> mCommandSources;
    int32_t mCurCommandSource;
    CTaskStage mTaskStageA;
    CTaskStage mDiskWatcherTaskStage;
    CTaskStage mTaskStageB;
    /**
     * The canvas sim script draws into.
     */
    std::shared_ptr<CDebugCanvas> mDebugCanvas1;
    /**
     * The finished canvas from the previous beat roll.
     */
    std::shared_ptr<CDebugCanvas> mDebugCanvas2;
    PathTables* mPathTables;
    CAiFormationDBImpl* mFormationDB;
    EntityDB* mEntityDB;
    CCommandDB* mCommandDB;
    uint32_t mNextCommandSerial;
    std::shared_ptr<SParticleBuffer> mParticleBuffer;
#if SCFA_ARCH_64BIT
    /**
     * Added in our engine implementation (sim_UnitFlagLists): the units the two per-tick flag passes need,
     * instead of walking every unit. Valid only while mUnitFlagListsValid; a tick that finds them invalid runs
     * the full passes and starts them again (first tick, after a load, after the switch was off).
     */
    std::vector<Unit*> mBeatAccumulated;        // units with Unit::mInBeatAccumulated set
    std::vector<std::uint32_t> mKillCleanupIds; // ids of units that set mNeedsKillCleanup (may repeat or be stale)
    bool mUnitFlagListsValid = false;
    /**
     * The kill-cleanup pass over mKillCleanupIds, in the full pass's order (unit id order); a unit flagged during the
     * pass is reached in it when its id is behind the current one, as the full walk reaches it.
     */
    void RunKillCleanupList();
#endif
    CDecalBuffer* mDecalBuffer;
    scfa::DList<RDebugOverlay> mDebugOverlays;
    fa::vector<CSimConVarInstanceBase*> mSimVars;
    /**
     * Display.CameraFollowsProjectile` (`moho::Projectile::Projectile`). The element is `moho::SCamFollowParams`
     * (`CameraImpl.h`) -- not a pointer, the same wrong-element-shape defect already found and fixed on
     * `mSyncSerializeGroup2` below. Each pushed record is `{sourceEntity->id_, this projectile's id_, Display.
     */
    fa::vector<SCamFollowParams> mSyncSerializeGroup0;
    /**
     * Per-beat camera-shake requests, queued by the `ShakeCamera` Lua binding
     * (`Entity.cpp`) and drained into `SSyncData::mCamShakeParams` by
     * `Sim::Sync`'s swap.
     */
    fa::vector<SCamShakeParams> mSyncCamShake;
    fa::vector<SUpgradeNotifyPair> mAllyUpgradeNotifications;
    fa::vector<SPendingPoseCopy> mPendingPoseCopies;
    /**
     * Accumulated map-rect lists. FlattenMapRect push_back's the clamped flatten rect into both; the
     * Sim map-data serializer streams them element-wise.
     */
    fa::vector<scfa::Rect2i> mCachedMapRects;
    fa::vector<scfa::Rect2i> mLoadedMapRects;
    fa::vector<fa::string> mPrintField;
    /**
     * Per-beat extra-unit-data records packed by `Sim::AdvanceBeat`'s
     * sync-filter pass. The element is `SExtraUnitData` (0x20).
     */
    fa::vector<SExtraUnitData> mSyncSerializeGroup2;
    SPhysConstants* mPhysConstants;
    fa::list<Shield*> mShields;
    fa::deque<void*> mDeletionQueue;
    TDatList<Entity, EntityDirtyList> mCoordEntities;
#if SCFA_ARCH_64BIT
    CDirtyEntityOrder mDirtyOrder; // Added in our engine implementation (sim_DirtyEntityOrder); never saved
#endif
    bool mRequestXMLArmyStatsSubmit;
    int32_t mSyncArmy;
    bool mDidSync;
    /**
     * Sync packing reservation counters captured from the previous frame. Used
     * by helper calls from Sim::Sync.
     */
    SSyncSizes mSyncSizes;      // the last packet's lane sizes, reserved on the next one
    int32_t mSyncReserveUnused; // observed initialized, not yet referenced
    SSyncFilter mSyncFilter;
  };

  /**
   * Concatenates Lua print arguments and emits one line into sim print/log
   * output.
   */
  int cfunc_printSim(lua_State* luaContext);

  /**
   * Publishes global `print(...)` Lua binder in the sim init set.
   */
  CScrLuaInitForm* func_printSim_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to `cfunc_CheatsEnabledL`.
   */
  int cfunc_CheatsEnabled(lua_State* luaContext);

  /**
   * Publishes global `CheatsEnabled()` Lua binder in the sim init set.
   */
  CScrLuaInitForm* func_CheatsEnabled_LuaFuncDef();

  /**
   * Validates no Lua args and returns `Sim::CheatsEnabled()` as a boolean.
   */
  int cfunc_CheatsEnabledL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback context and forwards to
   * `cfunc_GetCurrentCommandSourceL`.
   */
  int cfunc_GetCurrentCommandSource(lua_State* luaContext);

  /**
   * Publishes global `GetCurrentCommandSource()` Lua binder in the sim init
   * set.
   */
  CScrLuaInitForm* func_GetCurrentCommandSource_LuaFuncDef();

  /**
   * Returns the current command source index as 1-based Lua number, or nil
   * when no source is active.
   */
  int cfunc_GetCurrentCommandSourceL(LuaPlus::LuaState* state);

  /**
   * Converts raw Lua callback context into `LuaPlus::LuaState` and forwards
   * to `cfunc_EndGameL`.
   */
  int cfunc_EndGame(lua_State* luaContext);

  /**
   * Validates argument count, then marks the active sim as ended.
   */
  int cfunc_EndGameL(LuaPlus::LuaState* state);

  /**
   * Converts raw Lua callback context into `LuaPlus::LuaState` and forwards
   * to `cfunc_IsGameOverL`.
   */
  int cfunc_IsGameOver(lua_State* luaContext);

  /**
   * Pushes whether the active sim has entered end-game state.
   */
  int cfunc_IsGameOverL(LuaPlus::LuaState* state);

  /**
   * Samples four Gaussian random lanes from `Sim::mRandom`, normalizes the
   * quaternion, and returns it to Lua.
   */
  int cfunc_GenerateRandomOrientationL(LuaPlus::LuaState* state);

  /**
   * Publishes global `GenerateRandomOrientation()` Lua binder.
   */
  CScrLuaInitForm* func_GenerateRandomOrientation_LuaFuncDef();

  /**
   * Converts raw Lua callback context into `LuaPlus::LuaState` and forwards
   * to `cfunc_GenerateRandomOrientationL`.
   */
  int cfunc_GenerateRandomOrientation(lua_State* luaContext);

  /**
   * Converts raw Lua callback context into `LuaPlus::LuaState` and forwards
   * to `cfunc_GetGameTimeSecondsSimL`.
   */
  int cfunc_GetGameTimeSecondsSim(lua_State* luaContext);

  /**
   * Publishes global `GetGameTimeSeconds()` Lua binder in the sim init set.
   */
  CScrLuaInitForm* func_GetGameTimeSecondsSim_LuaFuncDef();

  /**
   * Validates no Lua args and returns simulation time in seconds.
   */
  int cfunc_GetGameTimeSecondsSimL(LuaPlus::LuaState* state);

  /**
   * Converts raw Lua callback context into `LuaPlus::LuaState` and forwards
   * to `cfunc_GetGameTickL`.
   */
  int cfunc_GetGameTick(lua_State* luaContext);

  /**
   * Publishes global `GetGameTick()` Lua binder in the sim init set.
   */
  CScrLuaInitForm* func_GetGameTick_LuaFuncDef();

  /**
   * Validates no Lua args and returns simulation tick count.
   */
  int cfunc_GetGameTickL(LuaPlus::LuaState* state);

  /**
   * Converts raw Lua callback context into `LuaPlus::LuaState` and forwards
   * to `cfunc_GetSystemTimeSecondsOnlyForProfileUseL`.
   */
  int cfunc_GetSystemTimeSecondsOnlyForProfileUse(lua_State* luaContext);

  /**
   * Publishes global `GetSystemTimeSecondsOnlyForProfileUse()` Lua binder in
   * the sim init set.
   */
  CScrLuaInitForm* func_GetSystemTimeSecondsOnlyForProfileUse_LuaFuncDef();

  /**
   * Validates no Lua args and returns system timer elapsed seconds.
   */
  int cfunc_GetSystemTimeSecondsOnlyForProfileUseL(LuaPlus::LuaState* state);

  /**
   * Converts raw Lua callback context into `LuaPlus::LuaState` and forwards
   * to `cfunc_GetEntitiesInRectL`.
   */
  int cfunc_GetEntitiesInRect(lua_State* luaContext);

  /**
   * Publishes global `GetEntitiesInRect(...)` Lua binder.
   */
  CScrLuaInitForm* func_GetEntitiesInRect_LuaFuncDef();

  /**
   * Reads one rectangle (`rect` or `x0,z0,x1,z1`) and returns a Lua table of
   * entities (unit/prop/projectile/entity) inside the query rectangle.
   */
  int cfunc_GetEntitiesInRectL(LuaPlus::LuaState* state);

  /**
   * Converts raw Lua callback context into `LuaPlus::LuaState` and forwards
   * to `cfunc_GetUnitsInRectL`.
   */
  int cfunc_GetUnitsInRect(lua_State* luaContext);

  /**
   * Publishes global `GetUnitsInRect(...)` Lua binder.
   */
  CScrLuaInitForm* func_GetUnitsInRect_LuaFuncDef();

  /**
   * Reads one rectangle (`rect` or `x0,z0,x1,z1`) and returns a Lua table of
   * unit objects inside the query rectangle.
   */
  int cfunc_GetUnitsInRectL(LuaPlus::LuaState* state);

  /**
   * Converts raw Lua callback context into `LuaPlus::LuaState` and forwards
   * to `cfunc_GetReclaimablesInRectL`.
   */
  int cfunc_GetReclaimablesInRect(lua_State* luaContext);

  /**
   * Publishes global `GetReclaimablesInRect(...)` Lua binder.
   */
  CScrLuaInitForm* func_GetReclaimablesInRect_LuaFuncDef();

  /**
   * Reads one rectangle (`rect` or `x0,z0,x1,z1`) and returns a Lua table of
   * reclaimable entity objects (units/props) inside the query rectangle.
   */
  int cfunc_GetReclaimablesInRectL(LuaPlus::LuaState* state);

  /**
   * Converts raw Lua callback context into `LuaPlus::LuaState` and forwards
   * to `cfunc_GetMapSizeL`.
   */
  int cfunc_GetMapSize(lua_State* luaContext);

  /**
   * Publishes global `GetMapSize()` Lua binder.
   */
  CScrLuaInitForm* func_GetMapSize_LuaFuncDef();

  /**
   * Validates no Lua args and returns map width/height extents in terrain
   * grid coordinates.
   */
  int cfunc_GetMapSizeL(LuaPlus::LuaState* state);

  /**
   * Publishes global `GetTerrainHeight(x,z)` Lua binder.
   */
  CScrLuaInitForm* func_GetTerrainHeight_LuaFuncDef();

  /**
   * Converts raw Lua callback context into `LuaPlus::LuaState` and forwards
   * to `cfunc_GetTerrainHeightL`.
   */
  int cfunc_GetTerrainHeight(lua_State* luaContext);

  /**
   * Reads `(x, z)` and returns terrain elevation sampled from map heightfield.
   */
  int cfunc_GetTerrainHeightL(LuaPlus::LuaState* state);

  /**
   * Publishes global `GetSurfaceHeight(x,z)` Lua binder.
   */
  CScrLuaInitForm* func_GetSurfaceHeight_LuaFuncDef();

  /**
   * Converts raw Lua callback context into `LuaPlus::LuaState` and forwards
   * to `cfunc_GetSurfaceHeightL`.
   */
  int cfunc_GetSurfaceHeight(lua_State* luaContext);

  /**
   * Reads `(x, z)` and returns max(terrainHeight, waterElevation) when water
   * is enabled, otherwise terrain height.
   */
  int cfunc_GetSurfaceHeightL(LuaPlus::LuaState* state);

  /**
   * Publishes global `GetTerrainTypeOffset(x,z)` Lua binder.
   */
  CScrLuaInitForm* func_GetTerrainTypeOffset_LuaFuncDef();

  /**
   * Converts raw Lua callback context into `LuaPlus::LuaState` and forwards
   * to `cfunc_GetTerrainTypeOffsetL`.
   */
  int cfunc_GetTerrainTypeOffset(lua_State* luaContext);

  /**
   * Reads `(x, z)` and returns terrain texture offset value at map position.
   */
  int cfunc_GetTerrainTypeOffsetL(LuaPlus::LuaState* state);

  /**
   * Publishes global `GetTerrainType(x,z)` Lua binder.
   */
  CScrLuaInitForm* func_GetTerrainType_LuaFuncDef();

  /**
   * Converts raw Lua callback context into `LuaPlus::LuaState` and forwards
   * to `cfunc_GetTerrainTypeL`.
   */
  int cfunc_GetTerrainType(lua_State* luaContext);

  /**
   * Reads `(x, z)` from Lua and returns `STIMap::GetTerrainType(x, z)`.
   */
  int cfunc_GetTerrainTypeL(LuaPlus::LuaState* state);

  /**
   * Publishes global `SetTerrainType(x,z,type)` Lua binder.
   */
  CScrLuaInitForm* func_SetTerrainType_LuaFuncDef();

  /**
   * Converts raw Lua callback context into `LuaPlus::LuaState` and forwards
   * to `cfunc_SetTerrainTypeL`.
   */
  int cfunc_SetTerrainType(lua_State* luaContext);

  /**
   * Reads `(x, z, terrainTypeTable)` from Lua and applies
   * `terrainTypeTable["TypeCode"]` through `STIMap::SetTerrainType`.
   */
  int cfunc_SetTerrainTypeL(LuaPlus::LuaState* state);

  /**
   * Publishes global `SetTerrainTypeRect(rect,type)` Lua binder.
   */
  CScrLuaInitForm* func_SetTerrainTypeRect_LuaFuncDef();

  /**
   * Converts raw Lua callback context into `LuaPlus::LuaState` and forwards
   * to `cfunc_SetTerrainTypeRectL`.
   */
  int cfunc_SetTerrainTypeRect(lua_State* luaContext);

  /**
   * Reads `(rectTable, terrainTypeTable)` from Lua and applies
   * `terrainTypeTable["TypeCode"]` over the clamped map rectangle.
   */
  int cfunc_SetTerrainTypeRectL(LuaPlus::LuaState* state);

  /**
   * Converts raw Lua callback context into `LuaPlus::LuaState` and forwards
   * to `cfunc_SetPlayableRectL`.
   */
  int cfunc_SetPlayableRect(lua_State* luaContext);

  /**
   * Reads `(minX, minZ, maxX, maxZ)` and updates `STIMap::mPlayableRect`.
   */
  int cfunc_SetPlayableRectL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback state and forwards to `cfunc_FlushIntelInRectL`.
   */
  int cfunc_FlushIntelInRect(lua_State* luaContext);

  /**
   * Publishes global `FlushIntelInRect(minX,minZ,maxX,maxZ)` Lua binder.
   */
  CScrLuaInitForm* func_FlushIntelInRect_LuaFuncDef();

  /**
   * Flushes recon blips in one rectangle for every active army recon
   * database.
   */
  int cfunc_FlushIntelInRectL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback state and forwards to `cfunc_SetArmyStatsSyncArmyL`.
   */
  int cfunc_SetArmyStatsSyncArmy(lua_State* luaContext);

  /**
   * Publishes global `SetArmyStatsSyncArmy(army)` Lua binder.
   */
  CScrLuaInitForm* func_SetArmyStatsSyncArmy_LuaFuncDef();

  /**
   * Reads one army index and stores it in `Sim::mSyncArmy`.
   */
  int cfunc_SetArmyStatsSyncArmyL(LuaPlus::LuaState* state);

  /**
   * Publishes global `GetUnitBlueprintByName(bpName)` Lua binder.
   */
  CScrLuaInitForm* func_GetUnitBlueprintByName_LuaFuncDef();

  /**
   * Converts raw Lua callback context into `LuaPlus::LuaState` and forwards
   * to `cfunc_GetUnitBlueprintByNameL`.
   */
  int cfunc_GetUnitBlueprintByName(lua_State* luaContext);

  /**
   * Reads one unit blueprint id string and returns the blueprint Lua table
   * when found, otherwise returns `nil`.
   */
  int cfunc_GetUnitBlueprintByNameL(LuaPlus::LuaState* state);

  /**
   * Publishes global `DrawCircle(a,s,c)` Lua binder.
   */
  CScrLuaInitForm* func_DrawCircle_LuaFuncDef();

  /**
   * Converts raw Lua callback context into `LuaPlus::LuaState` and forwards
   * to `cfunc_DrawCircleL`.
   */
  int cfunc_DrawCircle(lua_State* luaContext);

  /**
   * Reads `(centerVec3, sizeNumber, color)` and emits one wireframe debug
   * circle on the current sim debug canvas.
   */
  int cfunc_DrawCircleL(LuaPlus::LuaState* state);

  /**
   * Publishes global `DrawLine(a,b,c)` Lua binder.
   */
  CScrLuaInitForm* func_DrawLine_LuaFuncDef();

  /**
   * Converts raw Lua callback context into `LuaPlus::LuaState` and forwards
   * to `cfunc_DrawLineL`.
   */
  int cfunc_DrawLine(lua_State* luaContext);

  /**
   * Reads `(startVec3, endVec3, color)` and emits one debug line segment on
   * the current sim debug canvas.
   */
  int cfunc_DrawLineL(LuaPlus::LuaState* state);

  /**
   * Converts raw Lua callback context into `LuaPlus::LuaState` and forwards
   * to `cfunc_DrawLinePopL`.
   */
  int cfunc_DrawLinePop(lua_State* luaContext);

  /**
   * Publishes global `DrawLinePop(a,b,c)` Lua binder.
   */
  CScrLuaInitForm* func_DrawLinePop_LuaFuncDef();

  /**
   * Reads `(startVec3, endVec3, color)`, draws the line, and emits one
   * wire-circle "pop" marker just past the line end.
   */
  int cfunc_DrawLinePopL(LuaPlus::LuaState* state);

  /**
   * Thunk entry that routes SC create-entity dialog callback through patch gate.
   */
  void funcl_SC_CreateEntityDialog();

  /**
   * Applies cheat-enable gate before opening create-entity debug dialog.
   */
  void patch_SC_CreateEntityDialog();

  /**
   * Calls original create-entity dialog body after patch gate passes.
   */
  void func_original_SC_CreateEntityDialog();

  /**
   * Resolves first selected unit and opens blueprint edit dialog for that unit.
   */
  void func_SC_CreateEntityDialog_chunk();

  /**
   * Reads a start-time argument and returns elapsed profile time in seconds.
   */
  int cfunc_GetTimeForProfileSim(lua_State* luaContext);

  /**
   * Reads one boolean from Lua and toggles the middle-mouse scrub opcode patch.
   */
  int cfunc_SetInvertMidMouseButton(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `SetInvertMidMouseButton`.
   */
  CScrLuaInitForm* func_SetInvertMidMouseButton_LuaFuncDef();

  /**
   * Unwraps Lua callback state and forwards to `cfunc_RandomSimL`.
   */
  int cfunc_RandomSim(lua_State* luaContext);

  /**
   * Publishes the sim-lane Lua binder definition for global `Random`.
   */
  CScrLuaInitForm* func_RandomSim_LuaFuncDef();

  /**
   * Produces one random float or integer range sample from the active sim
   * random stream for `Random([[min,] max])`.
   */
  int cfunc_RandomSimL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback state and forwards to `cfunc_SelectedUnitL`.
   */
  int cfunc_SelectedUnit(lua_State* luaContext);

  /**
   * Publishes the sim-lane global Lua binder for `SelectedUnit()`.
   */
  CScrLuaInitForm* func_SelectedUnit_LuaFuncDef();

  /**
   * Pushes the current `__selected_unit` global value.
   */
  int cfunc_SelectedUnitL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback state and forwards to `cfunc_SimConExecuteL`.
   */
  int cfunc_SimConExecute(lua_State* luaContext);

  /**
   * Publishes the sim-lane global Lua binder for `SimConExecute`.
   */
  CScrLuaInitForm* func_SimConExecute_LuaFuncDef();

  /**
   * Executes one console command string argument via `CON_Execute`.
   */
  int cfunc_SimConExecuteL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback state and forwards to `cfunc_TryCopyPoseL`.
   */
  int cfunc_TryCopyPose(lua_State* luaContext);

  /**
   * Publishes the sim-lane global Lua binder for `TryCopyPose`.
   */
  CScrLuaInitForm* func_TryCopyPose_LuaFuncDef();

  /**
   * Copies the source unit's current animation pose onto the destination entity when both share the same mesh and
   * skeleton, queuing the result onto the Sim's pending pose-copy lane.
   */
  int cfunc_TryCopyPoseL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback state and forwards to `cfunc_FlattenMapRectL`.
   */
  int cfunc_FlattenMapRect(lua_State* luaContext);

  /**
   * Publishes the sim-lane global Lua binder for `FlattenMapRect`.
   */
  CScrLuaInitForm* func_FlattenMapRect_LuaFuncDef();

  /**
   * Reads `(x, z, sizex, sizez, elevation)`, builds the world rect, and calls
   * `Sim::FlattenMapRect` on the global sim.
   */
  int cfunc_FlattenMapRectL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback state and forwards to `cfunc_ParseEntityCategorySimL`.
   */
  int cfunc_ParseEntityCategorySim(lua_State* luaContext);

  /**
   * Publishes the sim-lane global Lua binder for `ParseEntityCategory`.
   */
  CScrLuaInitForm* func_ParseEntityCategorySim_LuaFuncDef();

  /**
   * Parses one category expression string and returns a new entity-category
   * userdata object.
   */
  int cfunc_ParseEntityCategorySimL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback state and forwards to `cfunc_EntityCategoryContainsSimL`.
   */
  int cfunc_EntityCategoryContainsSim(lua_State* luaContext);

  /**
   * Returns whether arg#1 category contains arg#2 entity/blueprint category.
   */
  int cfunc_EntityCategoryContainsSimL(LuaPlus::LuaState* state);

  /**
   * Publishes the global Lua binder definition for `EntityCategoryContains`.
   */
  CScrLuaInitForm* func_EntityCategoryContainsSim_LuaFuncDef();

  /**
   * Unwraps Lua callback state and forwards to `cfunc_EntityCategoryFilterDownSimL`.
   */
  int cfunc_EntityCategoryFilterDownSim(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `EntityCategoryFilterDown`.
   */
  CScrLuaInitForm* func_EntityCategoryFilterDownSim_LuaFuncDef();

  /**
   * Filters table entries to those whose resolved blueprint category bits are
   * present in arg#1 category set.
   */
  int cfunc_EntityCategoryFilterDownSimL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback state and forwards to `cfunc_EntityCategoryCountL`.
   */
  int cfunc_EntityCategoryCount(lua_State* luaContext);

  /**
   * Counts arg#2 list entries whose resolved blueprint category bit is present
   * in arg#1 category set.
   */
  int cfunc_EntityCategoryCountL(LuaPlus::LuaState* state);

  /**
   * Publishes the global Lua binder definition for `EntityCategoryCount`.
   */
  CScrLuaInitForm* func_EntityCategoryCount_LuaFuncDef();

  /**
   * Unwraps Lua callback state and forwards to
   * `cfunc_EntityCategoryCountAroundPositionL`.
   */
  int cfunc_EntityCategoryCountAroundPosition(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for
   * `EntityCategoryCountAroundPosition`.
   */
  CScrLuaInitForm* func_EntityCategoryCountAroundPosition_LuaFuncDef();

  /**
   * Counts table entries whose entity category matches arg#1 and whose
   * horizontal distance from arg#3 is within arg#4.
   */
  int cfunc_EntityCategoryCountAroundPositionL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback state and forwards to `cfunc_WarpL`.
   */
  int cfunc_Warp(lua_State* luaContext);

  /**
   * Reads `(entity, location [, orientation])` and warps the entity to the
   * target location while preserving current orientation when arg#3 is nil.
   */
  int cfunc_WarpL(LuaPlus::LuaState* state);

  /**
   * Publishes the global Lua binder definition for `Warp`.
   */
  CScrLuaInitForm* func_Warp_LuaFuncDef();

  /**
   * Unwraps Lua callback state and forwards to `cfunc_ChangeUnitArmyL`.
   */
  int cfunc_ChangeUnitArmy(lua_State* luaContext);

  /**
   * Reads `(unit, armyIndex)` and transfers the unit (and its transport-carried cargo) to the given army via
   * `Sim::TransferUnit`, refusing the transfer when any attached entity is a COMMAND unit.
   */
  int cfunc_ChangeUnitArmyL(LuaPlus::LuaState* state);

  /**
   * Publishes the global Lua binder definition for `ChangeUnitArmy`.
   */
  CScrLuaInitForm* func_ChangeUnitArmy_LuaFuncDef();

  /**
   * Unwraps Lua callback state and forwards to `cfunc_DebugGetSelectionL`.
   */
  int cfunc_DebugGetSelection(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `DebugGetSelection`.
   */
  CScrLuaInitForm* func_DebugGetSelection_LuaFuncDef();

  /**
   * Builds a Lua array of script objects for current debug-selection ids from
   * the active sim sync-filter selection mask.
   */
  int cfunc_DebugGetSelectionL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback state and forwards to `cfunc_IsEntityL`.
   */
  int cfunc_IsEntity(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `IsEntity`.
   */
  CScrLuaInitForm* func_IsEntity_LuaFuncDef();

  /**
   * Returns whether arg#1 resolves to an entity userdata lane.
   */
  int cfunc_IsEntityL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback state and forwards to `cfunc_IsUnitL`.
   */
  int cfunc_IsUnit(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `IsUnit`.
   */
  CScrLuaInitForm* func_IsUnit_LuaFuncDef();

  /**
   * Returns arg#1 as unit Lua object when the entity is a unit; otherwise nil.
   */
  int cfunc_IsUnitL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback state and forwards to `cfunc_IsPropL`.
   */
  int cfunc_IsProp(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `IsProp`.
   */
  CScrLuaInitForm* func_IsProp_LuaFuncDef();

  /**
   * Returns arg#1 as prop Lua object when the entity is a prop; otherwise nil.
   */
  int cfunc_IsPropL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback state and forwards to `cfunc_IsBlipL`.
   */
  int cfunc_IsBlip(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `IsBlip`.
   */
  CScrLuaInitForm* func_IsBlip_LuaFuncDef();

  /**
   * Returns arg#1 as recon-blip Lua object when the entity is a blip;
   * otherwise nil.
   */
  int cfunc_IsBlipL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback state and forwards to `cfunc_IsProjectileL`.
   */
  int cfunc_IsProjectile(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `IsProjectile`.
   */
  CScrLuaInitForm* func_IsProjectile_LuaFuncDef();

  /**
   * Returns arg#1 as projectile Lua object when the entity is a projectile;
   * otherwise nil.
   */
  int cfunc_IsProjectileL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback state and forwards to `cfunc_IsCollisionBeamL`.
   */
  int cfunc_IsCollisionBeam(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `IsCollisionBeam`.
   */
  CScrLuaInitForm* func_IsCollisionBeam_LuaFuncDef();

  /**
   * Returns arg#1 as collision-beam Lua object when the entity is a collision
   * beam; otherwise nil.
   */
  int cfunc_IsCollisionBeamL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback state and forwards to `cfunc_EjectSessionClientL`.
   */
  int cfunc_EjectSessionClient(lua_State* luaContext);

  /**
   * Validates one client index argument and ejects the selected non-local
   * client from the active session.
   */
  int cfunc_EjectSessionClientL(LuaPlus::LuaState* state);

  /**
   * Publishes the global Lua binder definition for `EjectSessionClient`.
   */
  CScrLuaInitForm* func_EjectSessionClient_LuaFuncDef();

  /**
   * Unwraps Lua callback state and forwards to `cfunc_WorldIsLoadingL`.
   */
  int cfunc_WorldIsLoading(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `WorldIsLoading`.
   */
  CScrLuaInitForm* func_WorldIsLoading_LuaFuncDef();

  /**
   * Returns whether the current world frame action is loading or preload.
   */
  int cfunc_WorldIsLoadingL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback state and forwards to `cfunc_WorldIsPlayingL`.
   */
  int cfunc_WorldIsPlaying(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `WorldIsPlaying`.
   */
  CScrLuaInitForm* func_WorldIsPlaying_LuaFuncDef();

  /**
   * Returns whether the current world frame action is actively playing.
   */
  int cfunc_WorldIsPlayingL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback state and forwards to `cfunc_GetGameSpeedL`.
   */
  int cfunc_GetGameSpeed(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `GetGameSpeed`.
   */
  CScrLuaInitForm* func_GetGameSpeed_LuaFuncDef();

  /**
   * Returns the current requested sim speed from the active client manager.
   */
  int cfunc_GetGameSpeedL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback state and forwards to `cfunc_SetGameSpeedL`.
   */
  int cfunc_SetGameSpeed(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `SetGameSpeed`.
   */
  CScrLuaInitForm* func_SetGameSpeed_LuaFuncDef();

  /**
   * Validates one requested speed and forwards it to the active client manager.
   */
  int cfunc_SetGameSpeedL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback state and forwards to `cfunc_ParseEntityCategoryUserL`.
   */
  int cfunc_ParseEntityCategoryUser(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `ParseEntityCategory`.
   */
  CScrLuaInitForm* func_ParseEntityCategoryUser_LuaFuncDef();

  /**
   * Parses one category expression string and returns a new entity-category
   * userdata object.
   */
  int cfunc_ParseEntityCategoryUserL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback state and forwards to `cfunc_AudioSetLanguageUserL`.
   */
  int cfunc_AudioSetLanguageUser(lua_State* luaContext);

  /**
   * Publishes the user-lane global Lua binder definition for
   * `AudioSetLanguage(name)`.
   */
  CScrLuaInitForm* func_AudioSetLanguageUser_LuaFuncDef();

  /**
   * Validates one language code, rebuilds localized voice/tutorial engines
   * when language changes, and stores the normalized tag.
   */
  int cfunc_AudioSetLanguageUserL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback state and forwards to `cfunc_HasLocalizedVOUserL`.
   */
  int cfunc_HasLocalizedVOUser(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `HasLocalizedVO`.
   */
  CScrLuaInitForm* func_HasLocalizedVOUser_LuaFuncDef();

  /**
   * Returns whether the requested localized voice directory exists.
   */
  int cfunc_HasLocalizedVOUserL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback state and forwards to
   * `cfunc_AddToSessionExtraSelectListL`.
   */
  int cfunc_AddToSessionExtraSelectList(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for
   * `AddToSessionExtraSelectList`.
   */
  CScrLuaInitForm* func_AddToSessionExtraSelectList_LuaFuncDef();

  /**
   * Reads one user-unit argument and adds it to session extra selection.
   */
  int cfunc_AddToSessionExtraSelectListL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback state and forwards to
   * `cfunc_RemoveFromSessionExtraSelectListL`.
   */
  int cfunc_RemoveFromSessionExtraSelectList(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for
   * `RemoveFromSessionExtraSelectList`.
   */
  CScrLuaInitForm* func_RemoveFromSessionExtraSelectList_LuaFuncDef();

  /**
   * Reads one user-unit argument and removes it from session extra selection.
   */
  int cfunc_RemoveFromSessionExtraSelectListL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback state and forwards to `cfunc_SyncPlayableRectL`.
   */
  int cfunc_SyncPlayableRect(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `SyncPlayableRect`.
   */
  CScrLuaInitForm* func_SyncPlayableRect_LuaFuncDef();

  /**
   * Reads one rect table and synchronizes playable bounds + entity visibility.
   */
  int cfunc_SyncPlayableRectL(LuaPlus::LuaState* state);

  /**
   * Validates zero-argument call shape and clears the session extra-select list
   * when an active world session exists.
   */
  int cfunc_ClearSessionExtraSelectList(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for
   * `ClearSessionExtraSelectList`.
   */
  CScrLuaInitForm* func_ClearSessionExtraSelectList_LuaFuncDef();

  /**
   * Unwraps Lua callback state and forwards to `cfunc_CurrentTimeL`.
   */
  int cfunc_CurrentTime(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `CurrentTime`.
   */
  CScrLuaInitForm* func_CurrentTime_LuaFuncDef();

  /**
   * Validates zero-argument call shape and returns wall-clock elapsed seconds.
   */
  int cfunc_CurrentTimeL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback state and forwards to `cfunc_GameTimeL`.
   */
  int cfunc_GameTime(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `GameTime`.
   */
  CScrLuaInitForm* func_GameTime_LuaFuncDef();

  /**
   * Returns current game time in seconds from the active world session.
   */
  int cfunc_GameTimeL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback state and forwards to `cfunc_GameTickL`.
   */
  int cfunc_GameTick(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `GameTick`.
   */
  CScrLuaInitForm* func_GameTick_LuaFuncDef();

  /**
   * Returns current game time in ticks from the active world session.
   */
  int cfunc_GameTickL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback state and forwards to `cfunc_IsAllyUserL`.
   */
  int cfunc_IsAllyUser(lua_State* luaContext);

  /**
   * Publishes the user-lane Lua binder definition for global `IsAlly`.
   */
  CScrLuaInitForm* func_IsAllyUser_LuaFuncDef();

  /**
   * Resolves `(army1, army2)` and returns whether army1 treats army2 as ally.
   */
  int cfunc_IsAllyUserL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback state and forwards to `cfunc_IsEnemyUserL`.
   */
  int cfunc_IsEnemyUser(lua_State* luaContext);

  /**
   * Publishes the user-lane Lua binder definition for global `IsEnemy`.
   */
  CScrLuaInitForm* func_IsEnemyUser_LuaFuncDef();

  /**
   * Resolves `(army1, army2)` and returns whether army1 treats army2 as enemy.
   */
  int cfunc_IsEnemyUserL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback state and forwards to `cfunc_IsNeutralL`.
   */
  int cfunc_IsNeutral(lua_State* luaContext);

  /**
   * Publishes the user-lane Lua binder definition for global `IsNeutral`.
   */
  CScrLuaInitForm* func_IsNeutral_LuaFuncDef();

  /**
   * Resolves `(army1, army2)` and returns whether army1 treats army2 as neutral.
   */
  int cfunc_IsNeutralL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback state and forwards to `cfunc_RandomUserL`.
   */
  int cfunc_RandomUser(lua_State* luaContext);

  /**
   * Publishes the user-lane Lua binder definition for global `Random`.
   */
  CScrLuaInitForm* func_RandomUser_LuaFuncDef();

  /**
   * Produces one random float or integer range sample from the process-wide
   * random stream for `Random([[min,] max])`.
   */
  int cfunc_RandomUserL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback state and forwards to `cfunc_EntityCategoryContainsUserL`.
   */
  int cfunc_EntityCategoryContainsUser(lua_State* luaContext);

  /**
   * Returns whether arg#1 category contains arg#2 unit/blueprint category.
   */
  int cfunc_EntityCategoryContainsUserL(LuaPlus::LuaState* state);

  /**
   * Publishes the user-lane Lua binder definition for `EntityCategoryContains`.
   */
  CScrLuaInitForm* func_EntityCategoryContainsUser_LuaFuncDef();

  /**
   * Unwraps Lua callback state and forwards to `cfunc_EntityCategoryFilterDownUserL`.
   */
  int cfunc_EntityCategoryFilterDownUser(lua_State* luaContext);

  /**
   * Filters arg#2 list entries, keeping only entries whose resolved unit
   * blueprint category bit is present in arg#1 category set.
   */
  int cfunc_EntityCategoryFilterDownUserL(LuaPlus::LuaState* state);

  /**
   * Publishes the global Lua binder definition for `EntityCategoryFilterDown`.
   */
  CScrLuaInitForm* func_EntityCategoryFilterDownUser_LuaFuncDef();

  /**
   * Unwraps Lua callback state and forwards to `cfunc_EntityCategoryFilterOutL`.
   */
  int cfunc_EntityCategoryFilterOut(lua_State* luaContext);

  /**
   * Filters arg#2 list entries, keeping only entries whose resolved unit
   * blueprint category bit is not present in arg#1 category set.
   */
  int cfunc_EntityCategoryFilterOutL(LuaPlus::LuaState* state);

  /**
   * Publishes the global Lua binder definition for `EntityCategoryFilterOut`.
   */
  CScrLuaInitForm* func_EntityCategoryFilterOut_LuaFuncDef();

  /**
   * Unwraps raw Lua callback state and dispatches to `cfunc_ExecLuaInSimL`.
   */
  int cfunc_ExecLuaInSim(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `ExecLuaInSim`.
   */
  CScrLuaInitForm* func_ExecLuaInSim_LuaFuncDef();

  /**
   * Reads `(functionName, args)` from Lua and forwards one
   * `ExecuteLuaInSim(functionName,args)` request to the active sim driver.
   */
  int cfunc_ExecLuaInSimL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and dispatches to `cfunc_SimCallbackL`.
   */
  int cfunc_SimCallback(lua_State* luaContext);

  /**
   * Reads callback payload (`Func`,`Args`) and optional selection gate, then
   * forwards one `CMDST_LuaSimCallback` request to the active sim driver.
   */
  int cfunc_SimCallbackL(LuaPlus::LuaState* state);

  /**
   * Publishes the global Lua binder definition for `SimCallback`.
   */
  CScrLuaInitForm* func_SimCallback_LuaFuncDef();

  /**
   * Unwraps Lua callback state and forwards to
   * `cfunc_GetUnitCommandFromCommandCapL`.
   */
  int cfunc_GetUnitCommandFromCommandCap(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for
   * `GetUnitCommandFromCommandCap`.
   */
  CScrLuaInitForm* func_GetUnitCommandFromCommandCap_LuaFuncDef();

  /**
   * Converts one `RULEUCC_*` capability enum value into its corresponding
   * `UNITCOMMAND_*` command type.
   */
  EUnitCommandType UnitCommandCapToCommandType(ERuleBPUnitCommandCaps commandCap);

  /**
   * Converts one `RULEUCC` lexical token to its corresponding
   * `UNITCOMMAND` lexical token and returns it as a Lua string.
   */
  int cfunc_GetUnitCommandFromCommandCapL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback state and forwards to `cfunc_SetAutoModeL`.
   */
  int cfunc_SetAutoMode(lua_State* luaContext);

  /**
   * Reads `(unitTable, enabled)` and emits `SetAutoMode` info-pairs for each
   * live user-unit entry.
   */
  int cfunc_SetAutoModeL(LuaPlus::LuaState* state);

  /**
   * Publishes the user-lane Lua binder definition for `SetAutoMode`.
   */
  CScrLuaInitForm* func_SetAutoMode_LuaFuncDef();

  /**
   * Unwraps Lua callback state and forwards to `cfunc_SetAutoSurfaceModeL`.
   */
  int cfunc_SetAutoSurfaceMode(lua_State* luaContext);

  /**
   * Reads `(unitTable, enabled)` and emits `SetAutoSurfaceMode` info-pairs
   * for each live user-unit entry.
   */
  int cfunc_SetAutoSurfaceModeL(LuaPlus::LuaState* state);

  /**
   * Publishes the user-lane Lua binder definition for `SetAutoSurfaceMode`.
   */
  CScrLuaInitForm* func_SetAutoSurfaceMode_LuaFuncDef();

  /**
   * Unwraps Lua callback state and forwards to `cfunc_ToggleScriptBitL`.
   */
  int cfunc_ToggleScriptBit(lua_State* luaContext);

  /**
   * Reads `(unitTable, bit, currentState)` and emits `ToggleScriptBit` info-pairs for live units that expose the
   * toggle-cap lane and currently match the requested script-bit state.
   */
  int cfunc_ToggleScriptBitL(LuaPlus::LuaState* state);

  /**
   * Publishes the user-lane Lua binder definition for `ToggleScriptBit`.
   */
  CScrLuaInitForm* func_ToggleScriptBit_LuaFuncDef();

  /**
   * Unwraps Lua callback state and forwards to `cfunc_SetPausedL`.
   */
  int cfunc_SetPaused(lua_State* luaContext);

  /**
   * Reads `(unitTable, paused)` and emits one `SetPaused` info-pair per
   * live user-unit entry when callback dispatch is not globally blocked.
   */
  int cfunc_SetPausedL(LuaPlus::LuaState* state);

  /**
   * Publishes the user-lane Lua binder definition for `SetPaused`.
   */
  CScrLuaInitForm* func_SetPaused_LuaFuncDef();

  /**
   * Unwraps Lua callback state and dispatches to `cfunc_GetAttachedUnitsListL`.
   */
  int cfunc_GetAttachedUnitsList(lua_State* luaContext);

  /**
   * Publishes the user-lane Lua binder definition for `GetAttachedUnitsList`.
   */
  CScrLuaInitForm* func_GetAttachedUnitsList_LuaFuncDef();

  /**
   * Builds one Lua list of currently alive attached user-unit script objects
   * for each source unit in the input table.
   */
  int cfunc_GetAttachedUnitsListL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback state and dispatches to `cfunc_ValidateUnitsListL`.
   */
  int cfunc_ValidateUnitsList(lua_State* luaContext);

  /**
   * Filters one input unit table down to alive, non-destroy-queued unit Lua
   * objects and returns the filtered table.
   */
  int cfunc_ValidateUnitsListL(LuaPlus::LuaState* state);

  /**
   * Publishes the user-lane Lua binder definition for `ValidateUnitsList`.
   */
  CScrLuaInitForm* func_ValidateUnitsList_LuaFuncDef();

  /**
   * Unwraps Lua callback context and dispatches to `cfunc_GetAssistingUnitsListL`.
   */
  int cfunc_GetAssistingUnitsList(lua_State* luaContext);

  /**
   * Publishes the user-lane Lua binder definition for `GetAssistingUnitsList`.
   */
  CScrLuaInitForm* func_GetAssistingUnitsList_LuaFuncDef();

  /**
   * Returns one Lua array of assisting units for the supplied source list.
   */
  int cfunc_GetAssistingUnitsListL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback context and dispatches to `cfunc_GetArmyAvatarsL`.
   */
  int cfunc_GetArmyAvatars(lua_State* luaContext);

  /**
   * Publishes the user-lane Lua binder definition for `GetArmyAvatars`.
   */
  CScrLuaInitForm* func_GetArmyAvatars_LuaFuncDef();

  /**
   * Returns one Lua array of focus-army avatar unit script objects.
   */
  int cfunc_GetArmyAvatarsL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback context and dispatches to `cfunc_GetIdleEngineersL`.
   */
  int cfunc_GetIdleEngineers(lua_State* luaContext);

  /**
   * Publishes the user-lane Lua binder definition for `GetIdleEngineers`.
   */
  CScrLuaInitForm* func_GetIdleEngineers_LuaFuncDef();

  /**
   * Returns one Lua array of focus-army idle engineer unit script objects.
   */
  int cfunc_GetIdleEngineersL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback context and dispatches to `cfunc_GetIdleFactoriesL`.
   */
  int cfunc_GetIdleFactories(lua_State* luaContext);

  /**
   * Publishes the user-lane Lua binder definition for `GetIdleFactories`.
   */
  CScrLuaInitForm* func_GetIdleFactories_LuaFuncDef();

  /**
   * Returns one Lua array of focus-army idle factory unit script objects.
   */
  int cfunc_GetIdleFactoriesL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback context and dispatches to `cfunc_GetSelectedUnitsL`.
   */
  int cfunc_GetSelectedUnits(lua_State* luaContext);

  /**
   * Builds and returns a Lua array containing currently selected unit script objects.
   */
  int cfunc_GetSelectedUnitsL(LuaPlus::LuaState* state);

  /**
   * Publishes the global Lua binder definition for `GetSelectedUnits`.
   */
  CScrLuaInitForm* func_GetSelectedUnits_LuaFuncDef();

  /**
   * Unwraps Lua callback context and dispatches to `cfunc_GetValidAttackingUnitsL`.
   */
  int cfunc_GetValidAttackingUnits(lua_State* luaContext);

  /**
   * Returns a Lua array of currently-selected units that can attack the hovered
   * target, each as its script object.
   */
  int cfunc_GetValidAttackingUnitsL(LuaPlus::LuaState* state);

  /**
   * Publishes the user-lane global Lua binder definition for `GetValidAttackingUnits`.
   */
  CScrLuaInitForm* func_GetValidAttackingUnits_LuaFuncDef();

  /**
   * Unwraps Lua callback context and dispatches to `cfunc_SelectUnitsL`.
   */
  int cfunc_SelectUnits(lua_State* luaContext);

  /**
   * Publishes the user-lane Lua binder definition for `SelectUnits`.
   */
  CScrLuaInitForm* func_SelectUnits_LuaFuncDef();

  int cfunc_SelectCargoUnits(lua_State* luaContext);
  int cfunc_SelectCargoUnitsL(LuaPlus::LuaState* state);
  CScrLuaInitForm* func_SelectCargoUnits_LuaFuncDef();

  /**
   * Builds one validated unit selection from Lua input, applies it to the
   * world session, and returns a Lua array of accepted input units.
   */
  int cfunc_SelectUnitsL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback context and dispatches to `cfunc_AddSelectUnitsL`.
   */
  int cfunc_AddSelectUnits(lua_State* luaContext);

  /**
   * Publishes the user-lane Lua binder definition for `AddSelectUnits`.
   */
  CScrLuaInitForm* func_AddSelectUnits_LuaFuncDef();

  /**
   * Adds validated selectable user units from Lua input to current selection.
   */
  int cfunc_AddSelectUnitsL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_EntityAttachToL`.
   */
  int cfunc_EntityAttachTo(lua_State* luaContext);

  /**
   * Reads `(selfEntity, parentEntity, parentBone)`, builds one attach-info payload, applies `Entity::AttachTo`, and
   * raises a Lua error when attach validation fails.
   */
  int cfunc_EntityAttachToL(LuaPlus::LuaState* state);

  /**
   * Publishes the `Entity:AttachTo()` Lua binder definition.
   */
  CScrLuaInitForm* func_EntityAttachTo_LuaFuncDef();

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_EntitySetOrientationL`.
   */
  int cfunc_EntitySetOrientation(lua_State* luaContext);

  /**
   * Reads `(entity, orientation, immediate)`, writes pending orientation while
   * preserving current position, then optionally commits coords immediately.
   */
  int cfunc_EntitySetOrientationL(LuaPlus::LuaState* state);

  /**
   * Publishes the `Entity:SetOrientation()` Lua binder definition.
   */
  CScrLuaInitForm* func_EntitySetOrientation_LuaFuncDef();

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_EntitySetPositionL`.
   */
  int cfunc_EntitySetPosition(lua_State* luaContext);

  /**
   * Reads `(entity, position[, immediate])`, writes pending position while
   * preserving current orientation, then optionally commits coords immediately.
   */
  int cfunc_EntitySetPositionL(LuaPlus::LuaState* state);

  /**
   * Publishes the `Entity:SetPosition()` Lua binder definition.
   */
  CScrLuaInitForm* func_EntitySetPosition_LuaFuncDef();

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_EntityGetPositionL`.
   */
  int cfunc_EntityGetPosition(lua_State* luaContext);

  /**
   * Reads `(entity[, boneName])` and returns one Lua vector table with the
   * entity world position or resolved bone world position.
   */
  int cfunc_EntityGetPositionL(LuaPlus::LuaState* state);

  /**
   * Publishes the `Entity:GetPosition()` Lua binder definition.
   */
  CScrLuaInitForm* func_EntityGetPosition_LuaFuncDef();

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_EntityGetPositionXYZL`.
   */
  int cfunc_EntityGetPositionXYZ(lua_State* luaContext);

  /**
   * Reads `(entity[, boneName])` and returns three Lua numbers `(x, y, z)` for
   * entity or resolved bone world position.
   */
  int cfunc_EntityGetPositionXYZL(LuaPlus::LuaState* state);

  /**
   * Publishes the `Entity:GetPositionXYZ()` Lua binder definition.
   */
  CScrLuaInitForm* func_EntityGetPositionXYZ_LuaFuncDef();

  /**
   * Reads one entity argument and returns a `{Min, Max}` collision-extents
   * table when the entity has an active collision primitive.
   */
  int cfunc_EntityGetCollisionExtentsL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_EntityIsIntelEnabledL`.
   */
  int cfunc_EntityIsIntelEnabled(lua_State* luaContext);

  /**
   * Publishes the `Entity:IsIntelEnabled()` Lua binder definition.
   */
  CScrLuaInitForm* func_EntityIsIntelEnabled_LuaFuncDef();

  /**
   * Reads `(entity, intelType)` and returns one Lua boolean reporting whether
   * the selected intel lane is currently enabled.
   */
  int cfunc_EntityIsIntelEnabledL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_EntityEnableIntelL`.
   */
  int cfunc_EntityEnableIntel(lua_State* luaContext);

  /**
   * Publishes the `Entity:EnableIntel()` Lua binder definition.
   */
  CScrLuaInitForm* func_EntityEnableIntel_LuaFuncDef();

  /**
   * Reads `(entity, intelType)`, enables that intel lane, and requeues the
   * entity into sim coord updates.
   */
  int cfunc_EntityEnableIntelL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_EntityDisableIntelL`.
   */
  int cfunc_EntityDisableIntel(lua_State* luaContext);

  /**
   * Publishes the `Entity:DisableIntel()` Lua binder definition.
   */
  CScrLuaInitForm* func_EntityDisableIntel_LuaFuncDef();

  /**
   * Reads `(entity, intelType)`, disables that intel lane, and requeues the
   * entity into sim coord updates.
   */
  int cfunc_EntityDisableIntelL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_EntitySetIntelRadiusL`.
   */
  int cfunc_EntitySetIntelRadius(lua_State* luaContext);

  /**
   * Publishes the `Entity:SetIntelRadius()` Lua binder definition.
   */
  CScrLuaInitForm* func_EntitySetIntelRadius_LuaFuncDef();

  /**
   * Reads `(entity, intelType, radius)`, updates intel handle radius and synced
   * intel-attribute radius, then requeues coord updates.
   */
  int cfunc_EntitySetIntelRadiusL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_EntityGetIntelRadiusL`.
   */
  int cfunc_EntityGetIntelRadius(lua_State* luaContext);

  /**
   * Publishes the `Entity:GetIntelRadius()` Lua binder definition.
   */
  CScrLuaInitForm* func_EntityGetIntelRadius_LuaFuncDef();

  /**
   * Reads `(entity, intelType)`, validates intel initialization, and returns
   * the selected intel radius as one Lua number.
   */
  int cfunc_EntityGetIntelRadiusL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_EntityInitIntelL`.
   */
  int cfunc_EntityInitIntel(lua_State* luaContext);

  /**
   * Publishes the `Entity:InitIntel()` Lua binder definition.
   */
  CScrLuaInitForm* func_EntityInitIntel_LuaFuncDef();

  /**
   * Reads `(entity, army, intelType[, radius])`, initializes/updates one intel
   * lane, refreshes handle positions, and requeues coord updates.
   */
  int cfunc_EntityInitIntelL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_EntityAddShooterL`.
   */
  int cfunc_EntityAddShooter(lua_State* luaContext);

  /**
   * Publishes the `Entity:AddShooter()` Lua binder definition.
   */
  CScrLuaInitForm* func_EntityAddShooter_LuaFuncDef();

  /**
   * Reads `(entity, shooter)` and inserts `shooter` into the entity shooter set.
   */
  int cfunc_EntityAddShooterL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_EntityRemoveShooterL`.
   */
  int cfunc_EntityRemoveShooter(lua_State* luaContext);

  /**
   * Publishes the `Entity:RemoveShooter()` Lua binder definition.
   */
  CScrLuaInitForm* func_EntityRemoveShooter_LuaFuncDef();

  /**
   * Reads `(entity, shooter)` and removes `shooter` from the entity shooter set.
   */
  int cfunc_EntityRemoveShooterL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback context and forwards to `cfunc_CreatePropL`.
   */
  int cfunc_CreateProp(lua_State* luaContext);

  /**
   * Reads `(location, prop_blueprint_id)`, creates one prop in sim space, and
   * returns the created prop Lua object.
   */
  int cfunc_CreatePropL(LuaPlus::LuaState* state);

  /**
   * Publishes the global Lua binder definition for `CreateProp`.
   */
  CScrLuaInitForm* func_CreateProp_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to `cfunc_EntityCreatePropAtBoneL`.
   */
  int cfunc_EntityCreatePropAtBone(lua_State* luaContext);

  /**
   * Creates one prop attached to an entity bone and returns the prop Lua object.
   */
  int cfunc_EntityCreatePropAtBoneL(LuaPlus::LuaState* state);

  /**
   * Publishes the `Entity:CreatePropAtBone()` Lua binder definition.
   */
  CScrLuaInitForm* func_EntityCreatePropAtBone_LuaFuncDef();

  /**
   * Unwraps Lua callback context and forwards to `cfunc_CreateUnitAtMouseL`.
   */
  int cfunc_CreateUnitAtMouse(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `CreateUnitAtMouse`.
   */
  CScrLuaInitForm* func_CreateUnitAtMouse_LuaFuncDef();

  /**
   * Reads `(blueprintId, armyIndex, offsetX, offsetZ, rotation)`, resolves one unit blueprint, snaps non-mobile units
   * to footprint-aligned map cells, and submits one create-unit command through the active sim driver.
   */
  int cfunc_CreateUnitAtMouseL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback context and forwards to `cfunc_CreateResourceDepositL`.
   */
  int cfunc_CreateResourceDeposit(lua_State* luaContext);

  /**
   * Reads `(type, x, y, z, size)` from Lua and creates one resource deposit.
   */
  int cfunc_CreateResourceDepositL(LuaPlus::LuaState* state);

  /**
   * Publishes the global Lua binder definition for `CreateResourceDeposit`.
   */
  CScrLuaInitForm* func_CreateResourceDeposit_LuaFuncDef();

  /**
   * Casts Lua callback state, validates zero args, and starts splash-screen UI.
   */
  int func_EngineStartSplashScreens(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `EngineStartSplashScreens`.
   */
  CScrLuaInitForm* func_EngineStartSplashScreens_LuaFuncDef();

  /**
   * Casts Lua callback state, validates zero args, and starts front-end UI.
   */
  int cfunc_EngineStartFrontEndUI(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `EngineStartFrontEndUI`.
   */
  CScrLuaInitForm* func_EngineStartFrontEndUI_LuaFuncDef();

  /**
   * Casts Lua callback state, validates zero args, and requests app shutdown.
   */
  int cfunc_ExitApplication(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `ExitApplication`.
   */
  CScrLuaInitForm* func_ExitApplication_LuaFuncDef();

  /**
   * Casts Lua callback state, validates zero args, and requests sim exit.
   */
  int cfunc_ExitGame(lua_State* luaContext);

  /**
   * Validates zero args and requests world-frame action `Exit`.
   */
  int cfunc_ExitGameL(LuaPlus::LuaState* state);

  /**
   * Publishes the global Lua binder definition for `ExitGame`.
   */
  CScrLuaInitForm* func_ExitGame_LuaFuncDef();

  /**
   * Unwraps Lua callback context and dispatches to `cfunc_RestartSessionL`.
   */
  int cfunc_RestartSession(lua_State* luaContext);

  /**
   * Validates zero arguments and requests world-frame action `CreateSession`
   * when restart prerequisites are present.
   */
  int cfunc_RestartSessionL(LuaPlus::LuaState* state);

  /**
   * Publishes the global Lua binder definition for `RestartSession`.
   */
  CScrLuaInitForm* func_RestartSession_LuaFuncDef();

  /**
   * Unwraps Lua callback context and dispatches to `cfunc_GetFrameL`.
   */
  int cfunc_GetFrame(lua_State* luaContext);

  /**
   * Resolves one root UI frame index and pushes the corresponding Lua frame
   * object when it belongs to the same root Lua state.
   */
  int cfunc_GetFrameL(LuaPlus::LuaState* state);

  /**
   * Publishes the global Lua binder definition for `GetFrame`.
   */
  CScrLuaInitForm* func_GetFrame_LuaFuncDef();

  /**
   * Unwraps Lua callback context and dispatches to `cfunc_ClearFrameL`.
   */
  int cfunc_ClearFrame(lua_State* luaContext);

  /**
   * Clears one frame by index or all frames when the optional argument is nil.
   */
  int cfunc_ClearFrameL(LuaPlus::LuaState* state);

  /**
   * Publishes the global Lua binder definition for `ClearFrame`.
   */
  CScrLuaInitForm* func_ClearFrame_LuaFuncDef();

  /**
   * Unwraps Lua callback context and dispatches to `cfunc_GetNumRootFramesL`.
   */
  int cfunc_GetNumRootFrames(lua_State* luaContext);

  /**
   * Pushes the current root-frame count as a Lua number.
   */
  int cfunc_GetNumRootFramesL(LuaPlus::LuaState* state);

  /**
   * Publishes the global Lua binder definition for `GetNumRootFrames`.
   */
  CScrLuaInitForm* func_GetNumRootFrames_LuaFuncDef();

  /**
   * Unwraps Lua callback context and dispatches to `cfunc_GetEconomyTotalsL`.
   */
  int cfunc_GetEconomyTotals(lua_State* luaContext);

  /**
   * Builds and returns one table containing focus-army economy totals.
   */
  int cfunc_GetEconomyTotalsL(LuaPlus::LuaState* state);

  /**
   * Publishes the global Lua binder definition for `GetEconomyTotals`.
   */
  CScrLuaInitForm* func_GetEconomyTotals_LuaFuncDef();

  /**
   * Unwraps Lua callback context and dispatches to `cfunc_GetResourceSharingL`.
   */
  int cfunc_GetResourceSharing(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `GetResourceSharing`.
   */
  CScrLuaInitForm* func_GetResourceSharing_LuaFuncDef();

  /**
   * Pushes whether the focused user army has resource sharing enabled.
   */
  int cfunc_GetResourceSharingL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback context and dispatches to
   * `cfunc_GetSimTicksPerSecondL`.
   */
  int cfunc_GetSimTicksPerSecond(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `GetSimTicksPerSecond`.
   */
  CScrLuaInitForm* func_GetSimTicksPerSecond_LuaFuncDef();

  /**
   * Pushes fixed simulation ticks-per-second (10.0) as a Lua number.
   */
  int cfunc_GetSimTicksPerSecondL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback context and dispatches to
   * `cfunc_SessionRequestPauseL`.
   */
  int cfunc_SessionRequestPause(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `SessionRequestPause`.
   */
  CScrLuaInitForm* func_SessionRequestPause_LuaFuncDef();

  /**
   * Requests world-session pause from Lua after validating active session.
   */
  int cfunc_SessionRequestPauseL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback context and dispatches to `cfunc_SessionResumeL`.
   */
  int cfunc_SessionResume(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `SessionResume`.
   */
  CScrLuaInitForm* func_SessionResume_LuaFuncDef();

  /**
   * Requests world-session resume from Lua after validating active session.
   */
  int cfunc_SessionResumeL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback context and dispatches to `cfunc_SessionIsPausedL`.
   */
  int cfunc_SessionIsPaused(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `SessionIsPaused`.
   */
  CScrLuaInitForm* func_SessionIsPaused_LuaFuncDef();

  /**
   * Pushes the current world-session paused state.
   */
  int cfunc_SessionIsPausedL(LuaPlus::LuaState* state);

  /**
   * Pushes whether the active world-session game-over flag is set.
   */
  int cfunc_SessionIsGameOver(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `SessionIsGameOver`.
   */
  CScrLuaInitForm* func_SessionIsGameOver_LuaFuncDef();

  /**
   * Unwraps Lua callback context and dispatches to
   * `cfunc_SessionGetLocalCommandSourceL`.
   */
  int cfunc_SessionGetLocalCommandSource(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for
   * `SessionGetLocalCommandSource`.
   */
  CScrLuaInitForm* func_SessionGetLocalCommandSource_LuaFuncDef();

  /**
   * Pushes local command-source id as a one-based Lua number (`0` when none).
   */
  int cfunc_SessionGetLocalCommandSourceL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback context and dispatches to `cfunc_SessionIsReplayUserL`.
   */
  int cfunc_SessionIsReplayUser(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `SessionIsReplay`.
   */
  CScrLuaInitForm* func_SessionIsReplayUser_LuaFuncDef();

  /**
   * Pushes whether the active world-session is replay-backed.
   */
  int cfunc_SessionIsReplayUserL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback context and dispatches to
   * `cfunc_SessionIsBeingRecordedL`.
   */
  int cfunc_SessionIsBeingRecorded(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `SessionIsBeingRecorded`.
   */
  CScrLuaInitForm* func_SessionIsBeingRecorded_LuaFuncDef();

  /**
   * Pushes whether the active world-session is currently being recorded.
   */
  int cfunc_SessionIsBeingRecordedL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback context and dispatches to
   * `cfunc_SessionIsMultiplayerL`.
   */
  int cfunc_SessionIsMultiplayer(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `SessionIsMultiplayer`.
   */
  CScrLuaInitForm* func_SessionIsMultiplayer_LuaFuncDef();

  /**
   * Pushes whether the active world-session is multiplayer.
   */
  int cfunc_SessionIsMultiplayerL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback context and dispatches to
   * `cfunc_SessionIsObservingAllowedL`.
   */
  int cfunc_SessionIsObservingAllowed(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `SessionIsObservingAllowed`.
   */
  CScrLuaInitForm* func_SessionIsObservingAllowed_LuaFuncDef();

  /**
   * Pushes whether observing is enabled for the active world-session.
   */
  int cfunc_SessionIsObservingAllowedL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback context and dispatches to `cfunc_SessionCanRestartL`.
   */
  int cfunc_SessionCanRestart(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `SessionCanRestart`.
   */
  CScrLuaInitForm* func_SessionCanRestart_LuaFuncDef();

  /**
   * Pushes whether restart data is available for the active world-session.
   */
  int cfunc_SessionCanRestartL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback context and dispatches to `cfunc_SessionIsActiveL`.
   */
  int cfunc_SessionIsActive(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `SessionIsActive`.
   */
  CScrLuaInitForm* func_SessionIsActive_LuaFuncDef();

  /**
   * Pushes whether any world-session is currently active.
   */
  int cfunc_SessionIsActiveL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback context and dispatches to
   * `cfunc_SessionGetScenarioInfoL`.
   */
  int cfunc_SessionGetScenarioInfo(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `SessionGetScenarioInfo`.
   */
  CScrLuaInitForm* func_SessionGetScenarioInfo_LuaFuncDef();

  /**
   * Validates user-lua state ownership and pushes the active session
   * `ScenarioInfo` table.
   */
  int cfunc_SessionGetScenarioInfoL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback context and dispatches to `cfunc_SessionEndGameL`.
   */
  int cfunc_SessionEndGame(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `SessionEndGame`.
   */
  CScrLuaInitForm* func_SessionEndGame_LuaFuncDef();

  /**
   * Disconnects every client from the active sim driver, which freezes play while leaving the session itself alive. The
   * engine body survives behind FAF's hot-patch jump; see the definition for the trace.
   */
  int cfunc_SessionEndGameL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback context and dispatches to `cfunc_GetCurrentUIStateL`.
   */
  int cfunc_GetCurrentUIState(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `GetCurrentUIState`.
   */
  CScrLuaInitForm* func_GetCurrentUIState_LuaFuncDef();

  /**
   * Pushes current UI-state lexical value (`splash`, `frontend`, or `game`).
   */
  int cfunc_GetCurrentUIStateL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback context and dispatches to `cfunc_GetMouseWorldPosL`.
   */
  int cfunc_GetMouseWorldPos(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `GetMouseWorldPos`.
   */
  CScrLuaInitForm* func_GetMouseWorldPosUser_LuaFuncDef();

  /**
   * Publishes the sim-lane binder for `GetMouseWorldPos` (FA-Binary-Patches
   * section/SimGetMouseWorldPos.cpp registers the user body in the sim set too).
   */
  CScrLuaInitForm* func_GetMouseWorldPosSim_LuaFuncDef();

  /**
   * Pushes current world-space mouse position as one Lua vector.
   */
  int cfunc_GetMouseWorldPosL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback context and dispatches to `cfunc_GetMouseScreenPosL`.
   */
  int cfunc_GetMouseScreenPos(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `GetMouseScreenPos`.
   */
  CScrLuaInitForm* func_GetMouseScreenPos_LuaFuncDef();

  /**
   * Pushes current screen-space mouse position as one Lua vector.
   */
  int cfunc_GetMouseScreenPosL(LuaPlus::LuaState* state);

  /**
   * FAF FA-Binary-Patches (section/CopyToClipBoard.cpp): `CopyToClipboard(val):bool`.
   *
   * Copies one string to the Windows clipboard and returns whether it worked.
   */
  int cfunc_CopyToClipboard(lua_State* luaContext);
  CScrLuaInitForm* func_CopyToClipboard_LuaFuncDef();

  /**
   * FAF FA-Binary-Patches (section/GetHighlightCommand.cpp): `GetHighlightCommand()`.
   *
   * Returns a table describing the command under the cursor, or nothing.
   */
  int cfunc_GetHighlightCommand(lua_State* luaContext);
  CScrLuaInitForm* func_GetHighlightCommand_LuaFuncDef();

  /**
   * Unwraps Lua callback context and dispatches to `cfunc_SetFocusArmyUserL`.
   */
  int cfunc_SetFocusArmyUser(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `SetFocusArmy`.
   */
  CScrLuaInitForm* func_SetFocusArmyUser_LuaFuncDef();

  /**
   * Validates one-based army index input and requests focus-army update.
   */
  int cfunc_SetFocusArmyUserL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback context and dispatches to `cfunc_GetFocusArmyUserL`.
   */
  int cfunc_GetFocusArmyUser(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `GetFocusArmy`.
   */
  CScrLuaInitForm* func_GetFocusArmyUser_LuaFuncDef();

  /**
   * Pushes the focused army as a one-based Lua index (`-1` when unset).
   */
  int cfunc_GetFocusArmyUserL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback context and dispatches to `cfunc_IsObserverL`.
   */
  int cfunc_IsObserver(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `IsObserver`.
   */
  CScrLuaInitForm* func_IsObserver_LuaFuncDef();

  /**
   * Pushes whether the active focus army has no owning `UserArmy` entry.
   */
  int cfunc_IsObserverL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback context and dispatches to `cfunc_GetGameTimeL`.
   */
  int cfunc_GetGameTime(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `GetGameTime`.
   */
  CScrLuaInitForm* func_GetGameTime_LuaFuncDef();

  /**
   * Reads active session game time and pushes formatted `HH:MM:SS` text.
   */
  int cfunc_GetGameTimeL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback context and dispatches to `cfunc_GetGameTimeSecondsUserL`.
   */
  int cfunc_GetGameTimeSecondsUser(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `GetGameTimeSeconds`.
   */
  CScrLuaInitForm* func_GetGameTimeSecondsUser_LuaFuncDef();

  /**
   * Pushes active-session elapsed game time in seconds as a Lua number.
   */
  int cfunc_GetGameTimeSecondsUserL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback context and dispatches to `cfunc_GetSystemTimeL`.
   */
  int cfunc_GetSystemTime(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `GetSystemTime`.
   */
  CScrLuaInitForm* func_GetSystemTime_LuaFuncDef();

  /**
   * Reads process-system timer seconds and pushes formatted `HH:MM:SS` text.
   */
  int cfunc_GetSystemTimeL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback context and dispatches to `cfunc_GetSystemTimeSecondsL`.
   */
  int cfunc_GetSystemTimeSeconds(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `GetSystemTimeSeconds`.
   */
  CScrLuaInitForm* func_GetSystemTimeSeconds_LuaFuncDef();

  /**
   * Pushes process-system elapsed time in seconds as a Lua number.
   */
  int cfunc_GetSystemTimeSecondsL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback context and dispatches to `cfunc_FormatTimeL`.
   */
  int cfunc_FormatTime(lua_State* luaContext);

  /**
   * Reads one seconds value and pushes `HH:MM:SS` formatted text.
   */
  int cfunc_FormatTimeL(LuaPlus::LuaState* state);

  /**
   * Publishes the global Lua binder definition for `FormatTime`.
   */
  CScrLuaInitForm* func_FormatTime_LuaFuncDef();

  /**
   * Unwraps Lua callback context and dispatches to `cfunc_GetSimRateL`.
   */
  int cfunc_GetSimRate(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `GetSimRate`.
   */
  CScrLuaInitForm* func_GetSimRate_LuaFuncDef();

  /**
   * Pushes the current client-manager simulation rate as a Lua number.
   */
  int cfunc_GetSimRateL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback context and dispatches to `cfunc_GetArmiesTableL`.
   */
  int cfunc_GetArmiesTable(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `GetArmiesTable`.
   */
  CScrLuaInitForm* func_GetArmiesTable_LuaFuncDef();

  /**
   * Builds and returns one Lua table describing session armies and command
   * source authorization lanes.
   */
  int cfunc_GetArmiesTableL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback context and dispatches to `cfunc_GetArmyScoreL`.
   */
  int cfunc_GetArmyScore(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `GetArmyScore`.
   */
  CScrLuaInitForm* func_GetArmyScore_LuaFuncDef();

  /**
   * Validates one argument and active-session precondition for the
   * `GetArmyScore` global Lua callback lane.
   */
  int cfunc_GetArmyScoreL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback context and dispatches to `cfunc_DeleteCommandL`.
   */
  int cfunc_DeleteCommand(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `DeleteCommand`.
   */
  CScrLuaInitForm* func_DeleteCommand_LuaFuncDef();

  /**
   * Resolves one command id in the session command-issue map and marshals one
   * command-count decrement through the active sim driver.
   */
  int cfunc_DeleteCommandL(LuaPlus::LuaState* state);

  /**
   * Walks the queued command ids of one factory build-queue item and marshals clamped `DecreaseCommandCount` requests
   * through the active sim driver until the requested decrement count is consumed.
   */
  int cfunc_DecreaseBuildCountInQueueL(LuaPlus::LuaState* state);

  /**
   * Lua worker for `IncreaseBuildCountInQueue(queueIndex, count)`.
   */
  int cfunc_IncreaseBuildCountInQueueL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback context and dispatches to `cfunc_GetSpecialFilesL`.
   */
  int cfunc_GetSpecialFiles(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `GetSpecialFiles`.
   */
  CScrLuaInitForm* func_GetSpecialFiles_LuaFuncDef();

  /**
   * Resolves one special-file-type selector and builds the Lua result table
   * with grouped filenames plus directory/extension metadata.
   */
  int cfunc_GetSpecialFilesL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback context and dispatches to `cfunc_GetSpecialFilePathL`.
   */
  int cfunc_GetSpecialFilePath(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `GetSpecialFilePath`.
   */
  CScrLuaInitForm* func_GetSpecialFilePath_LuaFuncDef();

  /**
   * Resolves profile/file/type Lua args and returns one absolute special-file
   * path using user-directory and extension helpers.
   */
  int cfunc_GetSpecialFilePathL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback context and dispatches to `cfunc_GetSpecialFolderL`.
   */
  int cfunc_GetSpecialFolder(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `GetSpecialFolder`.
   */
  CScrLuaInitForm* func_GetSpecialFolder_LuaFuncDef();

  /**
   * Resolves one special-file type and pushes the matching root folder path.
   */
  int cfunc_GetSpecialFolderL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback context and dispatches to `cfunc_RemoveSpecialFileL`.
   */
  int cfunc_RemoveSpecialFile(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `RemoveSpecialFile`.
   */
  CScrLuaInitForm* func_RemoveSpecialFile_LuaFuncDef();

  /**
   * Builds one profile-scoped special-file path and recycles it from disk.
   */
  int cfunc_RemoveSpecialFileL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback context and dispatches to `cfunc_GetSpecialFileInfoL`.
   */
  int cfunc_GetSpecialFileInfo(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `GetSpecialFileInfo`.
   */
  CScrLuaInitForm* func_GetSpecialFileInfo_LuaFuncDef();

  /**
   * Returns metadata table for one profile-scoped special file, or `nil` when
   * the file does not exist.
   */
  int cfunc_GetSpecialFileInfoL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback context and dispatches to
   * `cfunc_RemoveProfileDirectoriesL`.
   */
  int cfunc_RemoveProfileDirectories(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for
   * `RemoveProfileDirectories`.
   */
  CScrLuaInitForm* func_RemoveProfileDirectories_LuaFuncDef();

  /**
   * Recycles replay/save profile-scoped directories and companion lanes for
   * one profile string.
   */
  int cfunc_RemoveProfileDirectoriesL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback context and dispatches to `cfunc_CopyCurrentReplayL`.
   */
  int cfunc_CopyCurrentReplay(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `CopyCurrentReplay`.
   */
  CScrLuaInitForm* func_CopyCurrentReplay_LuaFuncDef();

  /**
   * Copies the replay of the match that played last to a new name in one profile: true, or false and a sentence.
   */
  int cfunc_CopyCurrentReplayL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback context and dispatches to `cfunc_SetOverlayFiltersL`.
   */
  int cfunc_SetOverlayFilters(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `SetOverlayFilters`.
   */
  CScrLuaInitForm* func_SetOverlayFilters_LuaFuncDef();

  /**
   * Reads one Lua table of filter strings and replaces
   * `CWldSession::mOverlayFilters`.
   */
  int cfunc_SetOverlayFiltersL(LuaPlus::LuaState* state);

  /**
   * Lua callback target for `func_GenerateBuildTemplateFromSelection_LuaFuncDef`.
   */
  int cfunc_GenerateBuildTemplateFromSelection(lua_State* luaContext);

  /**
   * Publishes global `GenerateBuildTemplateFromSelection()` Lua binder metadata.
   */
  CScrLuaInitForm* func_GenerateBuildTemplateFromSelection_LuaFuncDef();

  /**
   * Clears user-session build-template state when a world session is active.
   */
  int cfunc_ClearBuildTemplates(lua_State* luaContext);

  /**
   * Publishes the global user-Lua binder definition for `ClearBuildTemplates`.
   */
  CScrLuaInitForm* func_ClearBuildTemplates_LuaFuncDef();

  /**
   * Retains legacy `RenderOverlayMilitary(bool)` argument validation and emits
   * a deprecation warning.
   */
  int cfunc_RenderOverlayMilitary(lua_State* luaContext);

  /**
   * Publishes the global user-Lua binder definition for `RenderOverlayMilitary`.
   */
  CScrLuaInitForm* func_RenderOverlayMilitary_LuaFuncDef();

  /**
   * Retains legacy `RenderOverlayIntel(bool)` argument validation and emits a
   * deprecation warning.
   */
  int cfunc_RenderOverlayIntel(lua_State* luaContext);

  /**
   * Publishes the global user-Lua binder definition for `RenderOverlayIntel`.
   */
  CScrLuaInitForm* func_RenderOverlayIntel_LuaFuncDef();

  /**
   * Unwraps Lua callback context and dispatches to
   * `cfunc_RenderOverlayEconomyL`.
   */
  int cfunc_RenderOverlayEconomy(lua_State* luaContext);

  /**
   * Publishes the global user-Lua binder definition for `RenderOverlayEconomy`.
   */
  CScrLuaInitForm* func_RenderOverlayEconomy_LuaFuncDef();

  /**
   * Reads one Lua bool and updates the active user session economy-overlay flag.
   */
  int cfunc_RenderOverlayEconomyL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback context and dispatches to `cfunc_TeamColorModeL`.
   */
  int cfunc_TeamColorMode(lua_State* luaContext);

  /**
   * Publishes the global user-Lua binder definition for `TeamColorMode`.
   */
  CScrLuaInitForm* func_TeamColorMode_LuaFuncDef();

  /**
   * Validates one Lua bool and updates the active user session team-color mode.
   */
  int cfunc_TeamColorModeL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback state and forwards to `cfunc_GetUnitByIdUserL`.
   */
  int cfunc_GetUnitByIdUser(lua_State* luaContext);

  /**
   * Publishes the global user-Lua binder definition for `GetUnitById`.
   */
  CScrLuaInitForm* func_GetUnitByIdUser_LuaFuncDef();

  /**
   * Resolves one entity-id string through user session map lanes and returns
   * the unit Lua object when the id maps to a user unit.
   */
  int cfunc_GetUnitByIdUserL(LuaPlus::LuaState* state);

  /**
   * Builds and returns a Lua array of deposits near (`x`,`z`) within `radius`.
   */
  int cfunc_GetDepositsAroundPoint(lua_State* luaContext);

  /**
   * The user-state `GetDepositsAroundPoint`, reading the active session's deposits.
   */
  int cfunc_GetDepositsAroundPointUser(lua_State* luaContext);

  /**
   * Pushes whether the active world session is running replay mode.
   */
  int cfunc_SessionIsReplaySim(lua_State* luaContext);

  /**
   * Publishes the sim-lane Lua binder definition for global `SessionIsReplay`.
   */
  CScrLuaInitForm* func_SessionIsReplaySim_LuaFuncDef();

  /**
   * Publishes the sim-lane Lua binder definition for global `SetFocusArmy`.
   */
  CScrLuaInitForm* func_SetFocusArmySim_LuaFuncDef();

  /**
   * Publishes the sim-lane Lua binder definition for global `GetTimeForProfile`.
   */
  CScrLuaInitForm* func_GetTimeForProfileSim_LuaFuncDef();

  /**
   * Publishes the user-lane Lua binder definition for global `GetTimeForProfile`; the same body is registered in
   * both states.
   */
  CScrLuaInitForm* func_GetTimeForProfileUser_LuaFuncDef();

  /**
   * Publishes the sim-lane Lua binder definition for global `GetDepositsAroundPoint`.
   */
  CScrLuaInitForm* func_GetDepositsAroundPoint_LuaFuncDef();

  /**
   * Publishes the user-lane Lua binder definition for global `GetDepositsAroundPoint`
   * (section/SimGetDepositsAroundPoint.cpp registers the body in both sets).
   */
  CScrLuaInitForm* func_GetDepositsAroundPointUser_LuaFuncDef();

  /**
   * Publishes the sim-lane Lua binder definition for global `SetCommandSource`.
   */
  CScrLuaInitForm* func_SetCommandSourceSim_LuaFuncDef();

  /**
   * Updates the active driver pending focus-army index from Lua arg #1.
   */
  int cfunc_SetFocusArmySim(lua_State* luaContext);

  /**
   * Updates one bit in the target army's valid-command-source set.
   */
  int cfunc_SetCommandSourceSim(lua_State* luaContext);

  /**
   * Unwraps Lua callback context and forwards to `cfunc_SpecFootprintsL`.
   */
  int cfunc_SpecFootprints(lua_State* luaContext);

  /**
   * Loads one Lua table-array of footprint specs into the rules footprint list.
   */
  int cfunc_SpecFootprintsL(LuaPlus::LuaState* state);

  /**
   * Publishes the global Lua binder definition for `SpecFootprints`.
   */
  CScrLuaInitForm* func_SpecFootprints_LuaFuncDef();

  /**
   * Lua callback lane for `RegisterUnitBlueprint`.
   */
  int cfunc_RegisterUnitBlueprint(lua_State* luaContext);

  /**
   * Publishes the core-Lua binder definition for `RegisterUnitBlueprint`.
   */
  CScrLuaInitForm* func_RegisterUnitBlueprint_LuaFuncDef();

  /**
   * Lua callback lane for `RegisterPropBlueprint`.
   */
  int cfunc_RegisterPropBlueprint(lua_State* luaContext);

  /**
   * Publishes the core-Lua binder definition for `RegisterPropBlueprint`.
   */
  CScrLuaInitForm* func_RegisterPropBlueprint_LuaFuncDef();

  /**
   * Lua callback lane for `RegisterProjectileBlueprint`.
   */
  int cfunc_RegisterProjectileBlueprint(lua_State* luaContext);

  /**
   * Publishes the core-Lua binder definition for `RegisterProjectileBlueprint`.
   */
  CScrLuaInitForm* func_RegisterProjectileBlueprint_LuaFuncDef();

  /**
   * Lua callback lane for `RegisterMeshBlueprint`.
   */
  int cfunc_RegisterMeshBlueprint(lua_State* luaContext);

  /**
   * Publishes the core-Lua binder definition for `RegisterMeshBlueprint`.
   */
  CScrLuaInitForm* func_RegisterMeshBlueprint_LuaFuncDef();

  /**
   * Lua callback lane for `RegisterTrailEmitterBlueprint`.
   */
  int cfunc_RegisterTrailEmitterBlueprint(lua_State* luaContext);

  /**
   * Publishes the core-Lua binder definition for `RegisterTrailEmitterBlueprint`.
   */
  CScrLuaInitForm* func_RegisterTrailEmitterBlueprint_LuaFuncDef();

  /**
   * Lua callback lane for `RegisterEmitterBlueprint`.
   */
  int cfunc_RegisterEmitterBlueprint(lua_State* luaContext);

  /**
   * Publishes the core-Lua binder definition for `RegisterEmitterBlueprint`.
   */
  CScrLuaInitForm* func_RegisterEmitterBlueprint_LuaFuncDef();

  /**
   * Lua callback lane for `RegisterBeamBlueprint`.
   */
  int cfunc_RegisterBeamBlueprint(lua_State* luaContext);

  /**
   * Publishes the core-Lua binder definition for `RegisterBeamBlueprint`.
   */
  CScrLuaInitForm* func_RegisterBeamBlueprint_LuaFuncDef();

  /**
   * Lua callback lane for `BlueprintLoaderUpdateProgress`.
   */
  int cfunc_BlueprintLoaderUpdateProgress(lua_State* luaContext);

  /**
   * Publishes the core-Lua binder definition for `BlueprintLoaderUpdateProgress`.
   */
  CScrLuaInitForm* func_BlueprintLoaderUpdateProgress_LuaFuncDef();

  /**
   * Startup thunk that forwards registration to `func_RegisterUnitBlueprint_LuaFuncDef`.
   */
  CScrLuaInitForm* register_RegisterUnitBlueprint_LuaFuncDef();

  /**
   * Startup thunk that forwards registration to `func_RegisterPropBlueprint_LuaFuncDef`.
   */
  CScrLuaInitForm* register_RegisterPropBlueprint_LuaFuncDef();

  /**
   * Startup thunk that forwards registration to `func_RegisterProjectileBlueprint_LuaFuncDef`.
   */
  CScrLuaInitForm* register_RegisterProjectileBlueprint_LuaFuncDef();

  /**
   * Startup thunk that forwards registration to `func_RegisterMeshBlueprint_LuaFuncDef`.
   */
  CScrLuaInitForm* register_RegisterMeshBlueprint_LuaFuncDef();

  /**
   * Startup thunk that forwards registration to `func_RegisterTrailEmitterBlueprint_LuaFuncDef`.
   */
  CScrLuaInitForm* register_RegisterTrailEmitterBlueprint_LuaFuncDef();

  /**
   * Startup thunk that forwards registration to `func_RegisterEmitterBlueprint_LuaFuncDef`.
   */
  CScrLuaInitForm* register_RegisterEmitterBlueprint_LuaFuncDef();

  /**
   * Returns the global `Sim*` bound to one Lua state's global user-data lane.
   */
  Sim* SIM_FromLuaState(LuaPlus::LuaState* state);

  /**
   * Resolves a Lua army selector (1-based number or army name string) to
   * `CArmyImpl*`, raising Lua errors for invalid selectors.
   */
  CArmyImpl* ARMY_FromLuaState(LuaPlus::LuaState* state, const LuaPlus::LuaObject& armyObject);

  /**
   * Resolves a Lua army selector into a zero-based army index.
   */
  int ARMY_IndexFromLuaState(LuaPlus::LuaState* state, const LuaPlus::LuaObject& armyObject);

  /**
   * Unwraps Lua callback state and forwards to `cfunc_ShouldCreateInitialArmyUnitsL`.
   */
  int cfunc_ShouldCreateInitialArmyUnits(lua_State* luaContext);

  /**
   * Returns whether startup should spawn initial army units for this run.
   */
  int cfunc_ShouldCreateInitialArmyUnitsL(LuaPlus::LuaState* state);

  /**
   * Publishes the global Lua binder definition for `ShouldCreateInitialArmyUnits`.
   */
  CScrLuaInitForm* func_ShouldCreateInitialArmyUnits_LuaFuncDef();

  /**
   * Unwraps Lua callback state and forwards to `cfunc_ListArmiesL`.
   */
  int cfunc_ListArmies(lua_State* luaContext);

  /**
   * Returns a Lua table of army names in simulation order.
   */
  int cfunc_ListArmiesL(LuaPlus::LuaState* state);

  /**
   * Publishes the global Lua binder definition for `ListArmies`.
   */
  CScrLuaInitForm* func_ListArmies_LuaFuncDef();

  /**
   * Unwraps Lua callback state and forwards to `cfunc_GetArmyBrainL`.
   */
  int cfunc_GetArmyBrain(lua_State* luaContext);

  /**
   * Resolves one army selector and returns the army brain Lua object.
   */
  int cfunc_GetArmyBrainL(LuaPlus::LuaState* state);

  /**
   * Publishes the global Lua binder definition for `GetArmyBrain`.
   */
  CScrLuaInitForm* func_GetArmyBrain_LuaFuncDef();

  /**
   * Unwraps Lua callback state and forwards to `cfunc_SetArmyStartL`.
   */
  int cfunc_SetArmyStart(lua_State* luaContext);

  /**
   * Reads `(army, x, z)` from Lua and updates the army start-position lane.
   */
  int cfunc_SetArmyStartL(LuaPlus::LuaState* state);

  /**
   * Publishes the global Lua binder definition for `SetArmyStart`.
   */
  CScrLuaInitForm* func_SetArmyStart_LuaFuncDef();

  /**
   * Unwraps Lua callback state and forwards to `cfunc_GenerateArmyStartL`.
   */
  int cfunc_GenerateArmyStart(lua_State* luaContext);

  /**
   * Reads one army selector and triggers `CArmyImpl::GenerateArmyStart`.
   */
  int cfunc_GenerateArmyStartL(LuaPlus::LuaState* state);

  /**
   * Publishes the global Lua binder definition for `GenerateArmyStart`.
   */
  CScrLuaInitForm* func_GenerateArmyStart_LuaFuncDef();

  /**
   * Unwraps Lua callback state and forwards to `cfunc_ArmyInitializePrebuiltUnitsL`.
   */
  int cfunc_ArmyInitializePrebuiltUnits(lua_State* luaContext);

  /**
   * Resolves one army selector and runs the prebuilt-unit init script hook.
   */
  int cfunc_ArmyInitializePrebuiltUnitsL(LuaPlus::LuaState* state);

  /**
   * Publishes the global Lua binder definition for `ArmyInitializePrebuiltUnits`.
   */
  CScrLuaInitForm* func_ArmyInitializePrebuiltUnits_LuaFuncDef();

  /**
   * Unwraps Lua callback state and forwards to `cfunc_SetIgnoreArmyUnitCapL`.
   */
  int cfunc_SetIgnoreArmyUnitCap(lua_State* luaContext);

  /**
   * Reads `(army, flag)` from Lua and updates army unit-cap ignore mode.
   */
  int cfunc_SetIgnoreArmyUnitCapL(LuaPlus::LuaState* state);

  /**
   * Publishes the global Lua binder definition for `SetIgnoreArmyUnitCap`.
   */
  CScrLuaInitForm* func_SetIgnoreArmyUnitCap_LuaFuncDef();

  /**
   * Unwraps Lua callback state and forwards to `cfunc_SetIgnorePlayableRectL`.
   */
  int cfunc_SetIgnorePlayableRect(lua_State* luaContext);

  /**
   * Reads `(army, flag)` from Lua and updates playable-rect ignore mode.
   */
  int cfunc_SetIgnorePlayableRectL(LuaPlus::LuaState* state);

  /**
   * Publishes the global Lua binder definition for `SetIgnorePlayableRect`.
   */
  CScrLuaInitForm* func_SetIgnorePlayableRect_LuaFuncDef();

  /**
   * Unwraps Lua callback state and forwards to `cfunc_IsAllySimL`.
   */
  int cfunc_IsAllySim(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `IsAlly`.
   */
  CScrLuaInitForm* func_IsAllySim_LuaFuncDef();

  /**
   * Reads `(army1, army2)` and returns whether army1 treats army2 as allied.
   */
  int cfunc_IsAllySimL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback state and forwards to `cfunc_IsEnemySimL`.
   */
  int cfunc_IsEnemySim(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `IsEnemy`.
   */
  CScrLuaInitForm* func_IsEnemySim_LuaFuncDef();

  /**
   * Reads `(army1, army2)` and returns whether army1 treats army2 as enemy.
   */
  int cfunc_IsEnemySimL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback state and forwards to `cfunc_IsNeutralSimL`.
   */
  int cfunc_IsNeutralSim(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `IsNeutral`.
   */
  CScrLuaInitForm* func_IsNeutralSim_LuaFuncDef();

  /**
   * Reads `(army1, army2)` and returns whether army1 treats army2 as neutral.
   */
  int cfunc_IsNeutralSimL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback state and forwards to `cfunc_ArmyIsCivilianL`.
   */
  int cfunc_ArmyIsCivilian(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `ArmyIsCivilian`.
   */
  CScrLuaInitForm* func_ArmyIsCivilian_LuaFuncDef();

  /**
   * Returns whether the selected army is civilian.
   */
  int cfunc_ArmyIsCivilianL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback state and forwards to `cfunc_SetArmyFactionIndexL`.
   */
  int cfunc_SetArmyFactionIndex(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `SetArmyFactionIndex`.
   */
  CScrLuaInitForm* func_SetArmyFactionIndex_LuaFuncDef();

  /**
   * Reads `(army, index)` and updates the army faction index lane.
   */
  int cfunc_SetArmyFactionIndexL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback state and forwards to `cfunc_OkayToMessWithArmyL`.
   */
  int cfunc_OkayToMessWithArmy(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `OkayToMessWithArmy`.
   */
  CScrLuaInitForm* func_OkayToMessWithArmy_LuaFuncDef();

  /**
   * Returns true when current command source is valid for that army or cheats
   * are enabled.
   */
  int cfunc_OkayToMessWithArmyL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback state and forwards to `cfunc_ArmyIsOutOfGameL`.
   */
  int cfunc_ArmyIsOutOfGame(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `ArmyIsOutOfGame`.
   */
  CScrLuaInitForm* func_ArmyIsOutOfGame_LuaFuncDef();

  /**
   * Returns whether the selected army has been marked out-of-game.
   */
  int cfunc_ArmyIsOutOfGameL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback state and forwards to `cfunc_SetArmyOutOfGameL`.
   */
  int cfunc_SetArmyOutOfGame(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `SetArmyOutOfGame`.
   */
  CScrLuaInitForm* func_SetArmyOutOfGame_LuaFuncDef();

  /**
   * Marks one selected army as out-of-game.
   */
  int cfunc_SetArmyOutOfGameL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback state and forwards to `cfunc_SetArmyEconomyL`.
   */
  int cfunc_SetArmyEconomy(lua_State* luaContext);

  /**
   * Reads `(army, mass, energy)` and applies stored-economy deltas.
   */
  int cfunc_SetArmyEconomyL(LuaPlus::LuaState* state);

  /**
   * Publishes the global Lua binder definition for `SetArmyEconomy`.
   */
  CScrLuaInitForm* func_SetArmyEconomy_LuaFuncDef();

  /**
   * Unwraps Lua callback state and forwards to `cfunc_GetArmyUnitCostTotalL`.
   */
  int cfunc_GetArmyUnitCostTotal(lua_State* luaContext);

  /**
   * Resolves one army selector and returns total unit cost as Lua number.
   */
  int cfunc_GetArmyUnitCostTotalL(LuaPlus::LuaState* state);

  /**
   * Publishes the global Lua binder definition for `GetArmyUnitCostTotal`.
   */
  CScrLuaInitForm* func_GetArmyUnitCostTotal_LuaFuncDef();

  /**
   * Unwraps Lua callback state and forwards to `cfunc_ArmyGetHandicapL`.
   */
  int cfunc_ArmyGetHandicap(lua_State* luaContext);

  /**
   * Reads one army selector and returns configured handicap or zero.
   */
  int cfunc_ArmyGetHandicapL(LuaPlus::LuaState* state);

  /**
   * Publishes the global Lua binder definition for `ArmyGetHandicap`.
   */
  CScrLuaInitForm* func_ArmyGetHandicap_LuaFuncDef();

  /**
   * Unwraps Lua callback state and forwards to `cfunc_GetArmyUnitCapL`.
   */
  int cfunc_GetArmyUnitCap(lua_State* luaContext);

  /**
   * Resolves one army selector and returns that army unit cap as a Lua number.
   */
  int cfunc_GetArmyUnitCapL(LuaPlus::LuaState* state);

  /**
   * Publishes the global Lua binder definition for `GetArmyUnitCap`.
   */
  CScrLuaInitForm* func_GetArmyUnitCap_LuaFuncDef();

  /**
   * Unwraps Lua callback state and forwards to `cfunc_SetArmyUnitCapL`.
   */
  int cfunc_SetArmyUnitCap(lua_State* luaContext);

  /**
   * Reads `(army, unitCap)` from Lua and updates the army unit-cap lane.
   */
  int cfunc_SetArmyUnitCapL(LuaPlus::LuaState* state);

  /**
   * Publishes the global Lua binder definition for `SetArmyUnitCap`.
   */
  CScrLuaInitForm* func_SetArmyUnitCap_LuaFuncDef();

  /**
   * Unwraps Lua callback state and forwards to `cfunc_SetArmyAIPersonalityL`.
   */
  int cfunc_SetArmyAIPersonality(lua_State* luaContext);

  /**
   * Reads `(army, personality)` from Lua and updates the army personality lane.
   */
  int cfunc_SetArmyAIPersonalityL(LuaPlus::LuaState* state);

  /**
   * Publishes the global Lua binder definition for `SetArmyAIPersonality`.
   */
  CScrLuaInitForm* func_SetArmyAIPersonality_LuaFuncDef();

  /**
   * Unwraps Lua callback state and forwards to `cfunc_SetArmyShowScoreL`.
   */
  int cfunc_SetArmyShowScore(lua_State* luaContext);

  /**
   * Reads `(army, showScore)` and stores that score-visibility bit in army
   * runtime variable data.
   */
  int cfunc_SetArmyShowScoreL(LuaPlus::LuaState* state);

  /**
   * Publishes the global Lua binder definition for `SetArmyShowScore`.
   */
  CScrLuaInitForm* func_SetArmyShowScore_LuaFuncDef();

  /**
   * Unwraps Lua callback state and forwards to `cfunc_SetArmyPlansL`.
   */
  int cfunc_SetArmyPlans(lua_State* luaContext);

  /**
   * Reads `(army, plans)` from Lua and writes the plans string to the army.
   */
  int cfunc_SetArmyPlansL(LuaPlus::LuaState* state);

  /**
   * Publishes the global Lua binder definition for `SetArmyPlans`.
   */
  CScrLuaInitForm* func_SetArmyPlans_LuaFuncDef();

  /**
   * Unwraps Lua callback state and forwards to `cfunc_InitializeArmyAIL`.
   */
  int cfunc_InitializeArmyAI(lua_State* luaContext);

  /**
   * Resolves one army selector and initializes that army's script brain lane.
   */
  int cfunc_InitializeArmyAIL(LuaPlus::LuaState* state);

  /**
   * Publishes the global Lua binder definition for `InitializeArmyAI`.
   */
  CScrLuaInitForm* func_InitializeArmyAI_LuaFuncDef();

  /**
   * Unwraps Lua callback state and forwards to `cfunc_SetArmyColorL`.
   */
  int cfunc_SetArmyColor(lua_State* luaContext);

  /**
   * Reads `(army, r, g, b)` from Lua and applies packed color to the army.
   */
  int cfunc_SetArmyColorL(LuaPlus::LuaState* state);

  /**
   * Publishes the global Lua binder definition for `SetArmyColor`.
   */
  CScrLuaInitForm* func_SetArmyColor_LuaFuncDef();

  /**
   * Unwraps Lua callback state and forwards to `cfunc_SetAllianceL`.
   */
  int cfunc_SetAlliance(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `SetAlliance`.
   */
  CScrLuaInitForm* func_SetAlliance_LuaFuncDef();

  /**
   * Reads `(army1, army2, relation)` and writes symmetric alliance relation
   * lanes on both armies.
   */
  int cfunc_SetAllianceL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback state and forwards to `cfunc_SetAllianceOneWayL`.
   */
  int cfunc_SetAllianceOneWay(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `SetAllianceOneWay`.
   */
  CScrLuaInitForm* func_SetAllianceOneWay_LuaFuncDef();

  /**
   * Reads `(army1, army2, relation)` and writes one-way alliance relation on
   * the first army only.
   */
  int cfunc_SetAllianceOneWayL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback state and forwards to `cfunc_SetAlliedVictoryL`.
   */
  int cfunc_SetAlliedVictory(lua_State* luaContext);

  /**
   * Reads `(army, enabled)` and writes `RequestingAlliedVictory` on the army
   * brain script object.
   */
  int cfunc_SetAlliedVictoryL(LuaPlus::LuaState* state);

  /**
   * Publishes the global Lua binder definition for `SetAlliedVictory`.
   */
  CScrLuaInitForm* func_SetAlliedVictory_LuaFuncDef();

  /**
   * Unwraps Lua callback state and forwards to `cfunc_GetEntityByIdL`.
   */
  int cfunc_GetEntityById(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `GetEntityById`.
   */
  CScrLuaInitForm* func_GetEntityById_LuaFuncDef();

  /**
   * Resolves one string entity-id argument and returns matching entity Lua
   * object (or nil).
   */
  int cfunc_GetEntityByIdL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback state and forwards to `cfunc_GetUnitByIdSimL`.
   */
  int cfunc_GetUnitByIdSim(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `GetUnitById`.
   */
  CScrLuaInitForm* func_GetUnitByIdSim_LuaFuncDef();

  /**
   * Resolves one string entity-id argument and returns the matching unit Lua
   * object when that id is a unit (or nil).
   */
  int cfunc_GetUnitByIdSimL(LuaPlus::LuaState* state);

  /**
   * Publishes the global Lua binder definition for `EndGame`.
   */
  CScrLuaInitForm* func_EndGame_LuaFuncDef();

  /**
   * Publishes the global Lua binder definition for `IsGameOver`.
   */
  CScrLuaInitForm* func_IsGameOver_LuaFuncDef();

  /**
   * Publishes the global Lua binder definition for `SetPlayableRect`.
   */
  CScrLuaInitForm* func_SetPlayableRect_LuaFuncDef();

  /**
   * Converts raw Lua callback context into `LuaPlus::LuaState` and forwards
   * to `cfunc_GetFocusArmySimL`.
   */
  int cfunc_GetFocusArmySim(lua_State* luaContext);

  /**
   * Publishes global `GetFocusArmy()` Lua binder for sim state.
   */
  CScrLuaInitForm* func_GetFocusArmySim_LuaFuncDef();

  /**
   * Validates no Lua args and returns current focused army index (1-based, or
   * `-1` when unset).
   */
  int cfunc_GetFocusArmySimL(LuaPlus::LuaState* state);

  /**
   * Validates `AudioSetLanguage(name)` argument count for sim Lua lane.
   */
  int cfunc_AudioSetLanguageSim(lua_State* luaContext);

  /**
   * Publishes global `AudioSetLanguage(name)` Lua binder in the sim init set.
   */
  CScrLuaInitForm* func_AudioSetLanguageSim_LuaFuncDef();

  /**
   * Validates `HasLocalizedVO(language)` argument count on the sim Lua lane.
   */
  int cfunc_HasLocalizedVOSim(lua_State* luaContext);

  /**
   * Publishes global `HasLocalizedVO(language)` Lua binder in the sim init
   * set.
   */
  CScrLuaInitForm* func_HasLocalizedVOSim_LuaFuncDef();

  /**
   * Validates no args and raises the sim-side XML army-stats submit request
   * flag.
   */
  int cfunc_SubmitXMLArmyStats(lua_State* luaContext);

  /**
   * Publishes global `SubmitXMLArmyStats()` Lua binder in the sim init set.
   */
  CScrLuaInitForm* func_SubmitXMLArmyStats_LuaFuncDef();

  /**
   * Converts raw Lua callback context into `LuaPlus::LuaState` and forwards
   * to `cfunc_PlayLoopL`.
   */
  int cfunc_PlayLoop(lua_State* luaContext);

  /**
   * Publishes global `PlayLoop(sndParams)` Lua binder in the sim init set.
   */
  CScrLuaInitForm* func_PlayLoop_LuaFuncDef();

  /**
   * Builds one `HSound` loop handle from `CSndParams`, queues it in sim sound
   * manager, binds Lua userdata, and returns the handle object.
   */
  int cfunc_PlayLoopL(LuaPlus::LuaState* state);

  /**
   * Converts raw Lua callback context into `LuaPlus::LuaState` and forwards
   * to `cfunc_StopLoopL`.
   */
  int cfunc_StopLoop(lua_State* luaContext);

  /**
   * Publishes global `StopLoop(handle)` Lua binder in the sim init set.
   */
  CScrLuaInitForm* func_StopLoop_LuaFuncDef();

  /**
   * Resolves one `HSound` loop handle and either requests stop on sim sound
   * manager or destroys the unbound handle when no manager exists.
   */
  int cfunc_StopLoopL(LuaPlus::LuaState* state);

  /**
   * Enables steering debug overlay rendering during `CAiSteeringImpl::Execute`.
   */
  extern bool ren_Steering;

  /**
   * When enabled, the Sim damage applier draws a debug arrow from impact
   * origin to target and an amount-scaled wire sphere around the target.
   */
  extern bool sim_ShowDamage;

  /**
   * Keeps all per-beat sim checksum log files when enabled.
   */
  extern bool sim_KeepAllLogFiles;

  /**
   * Added in our engine implementation (dedicated-server plan WPL.18): when not null,
   * `Sim::Setup` writes the sim Lua state's `pairs()` order (the globals, and the tables under
   * `moho` two levels down) to this file just before `BeginSession`, to compare the binding
   * and class tables' order between platforms. `headless --lua-pairs` sets it.
   */
  extern const char* sim_LuaPairsDumpPath;

  class SimSerializer : public scfa::SerHelperBase
  {
  public:
    /**
     * Default-constructs the `scfa::SerHelperBase` base and binds the
     * load/save callback fields.
     */
    SimSerializer();

    ~SimSerializer();

    /**
     * Binds Sim RTTI serializer callbacks (`serLoadFunc_` / `serSaveFunc_`).
     */
    void Init() override;

  public:
    scfa::RType::load_func_t mSerLoadFunc;
    scfa::RType::save_func_t mSerSaveFunc;
  };

  class SimTypeInfo : public scfa::RType
  {
  public:
    ~SimTypeInfo() override;

    /**
     * Returns the reflection type name literal for Sim.
     */
    [[nodiscard]]
    const char* GetName() const override;

    /**
     * Writes `size_` for Sim, then performs base-init/finalization.
     */
    void Init() override;
  };

  /**
   * Added in our engine implementation: starts building the sim's Lua state for `rules` on a helper thread - a fresh
   * state with the core and sim bindings and the rules' blueprints exported into it.
   */
  void SIM_PrepareLuaState(RRuleGameRules* rules);

  /**
   * Added in our engine implementation (`wld_StartSimEarly`): waits until the state `SIM_PrepareLuaState` started is
   * built, so the session loader's own export, which takes the rules' lock, comes after the sim's.
   */
  void SIM_FinishPreparingLuaState();

  /**
   * Added in our engine implementation: drops a state `SIM_PrepareLuaState` built for `rules` that no sim took; the
   * rules' destructor calls it, while the export binding the state holds is still valid.
   */
  void SIM_DiscardPreparedLuaState(const RRuleGameRules* rules);
} // namespace moho

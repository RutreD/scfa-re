// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/unit/SurfaceMotionMath.h"
#include "moho/unit/UnitTickAhead.h"
#include "moho/ai/SteeringAhead.h"
#include "moho/unit/UnitTickCapture.h"
#include "moho/lua/ScrLuaUserData.h"
#include "moho/sim/EmbeddedSim.h"
#include "moho/sim/SimPrivate2.h"
#include "moho/sim/SimConVarAccess.h"
#include "moho/sim/FafGameVersion.h"
#include "moho/render/environment/EnvironmentLua.h"
#include "moho/render/lights/SimLights.h"
#include "moho/entity/EntityMemoryManager.h"
#include "moho/sim/SimBlockLane.h"
#include "moho/sim/SimChecksumMessage.h"
#include "moho/sim/SimStateVote.h"

#include <utility>
#include <mutex>
#include <system_error>
#include <thread>

#include "platform/NanSign.h"
#include "platform/SimulationThread.h"
#include "platform/NumberText.h"
#include "scfa/core/memory/MemoryRefusal.h"

namespace moho
{

  /**
   * Added in our engine implementation: the light recon refreshes before the heavy army run
   * next to its ReconTick.
   */
  extern bool sim_ReconOverlap;
} // namespace moho

namespace
{
  /**
   * Plan WPL.18: one table's keys in `lua_next` order, `depth` levels down into tables under string keys (at the top
   * level only into `moho`). Other keys print as their number or type, never as an address.
   */
  void DumpLuaTableKeys(
    lua_State* const state,
    std::FILE* const out,
    const std::string& path,
    const int depth
  )
  {
    lua_pushnil(state);
    while (lua_next(state, -2) != 0) {
      const int keyType = lua_type(state, -2);
      std::string name;
      if (keyType == LUA_TSTRING) {
        name = lua_tostring(state, -2);
      } else if (keyType == LUA_TNUMBER) {
        char number[32];
        std::snprintf(number, sizeof(number), "[%.14g]", static_cast<double>(lua_tonumber(state, -2)));
        name = number;
      } else {
        name = std::string("<") + lua_typename(state, keyType) + ">";
      }
      const std::string child = path.empty() ? name : path + "." + name;
      std::fprintf(out, "%s %s\n", child.c_str(), lua_typename(state, lua_type(state, -1)));
      if (
        depth > 0 && keyType == LUA_TSTRING && lua_type(state, -1) == LUA_TTABLE && (!path.empty() || name == "moho")
      ) {
        DumpLuaTableKeys(state, out, child, depth - 1);
      }
      lua_settop(state, -2); // pop the value, keep the key for lua_next
    }
  }

  /**
   * Plan WPL.18: the globals' `pairs()` order and that of the `moho` class tables.
   */
  void DumpLuaPairsOrder(
    lua_State* const state,
    const char* const path
  )
  {
    std::FILE* out = nullptr;
    if (state == nullptr || fopen_s(&out, path, "w") != 0 || out == nullptr) {
      scfa::Warnf("cannot write the Lua pairs order to %s", path);
      return;
    }
    const int top = lua_gettop(state);
    lua_pushvalue(state, LUA_GLOBALSINDEX);
    DumpLuaTableKeys(state, out, "", 2);
    lua_settop(state, top);
    std::fclose(out);
  }
} // namespace

// Added in our engine implementation (dedicated-server plan WPL.4), declared in
// CSimSoundManager.h.
moho::SoundEnabledHook moho::sSoundEnabled = nullptr;
bool moho::sSimSoundsForClients = false;

bool moho::ren_Steering = false;
bool moho::sim_KeepAllLogFiles = false;
bool moho::sim_ShowDamage = false;
const char* moho::sim_LuaPairsDumpPath = nullptr;
namespace moho
{

  struct CPrfTimeLogItem
  {
    const char* messageFormat = nullptr;
    std::uint32_t reserved0 = 0;
    double scale = 0.0;
    scfa::time::Timer timer{};

    /**
     * Logs one scoped profile duration using the configured scale factor.
     */
    ~CPrfTimeLogItem();
  };

} // namespace moho

/**
 * Logs one scoped profile duration using the configured scale factor.
 */
moho::CPrfTimeLogItem::~CPrfTimeLogItem()
{
  scfa::Logf(messageFormat, scfa::time::CyclesToSeconds(timer.ElapsedCycles()) * scale);
}
namespace
{
  [[nodiscard]] fa::string BuildMd5TraceIndent(
    const std::size_t indentDepth
  )
  {
    fa::string indent{};
    (void)indent.resize(indentDepth * 2u, ' ');
    return indent;
  }

  void PrintMd5TraceLexical(
    FILE* const traceFile,
    const std::size_t indentDepth,
    const fa::string& lexical
  )
  {
    if (traceFile == nullptr) {
      return;
    }

    const fa::string indent = BuildMd5TraceIndent(indentDepth);
    std::fprintf(traceFile, "%s%s\n", indent.c_str(), lexical.c_str());
  }

  void PrintMd5TraceFieldPrefix(
    FILE* const traceFile,
    const std::size_t indentDepth,
    const char* const fieldName
  )
  {
    if (traceFile == nullptr) {
      return;
    }

    const fa::string indent = BuildMd5TraceIndent(indentDepth);
    std::fprintf(traceFile, "%s%s:\n", indent.c_str(), fieldName != nullptr ? fieldName : "");
  }

  void PrintMd5TraceIndexPrefix(
    FILE* const traceFile,
    const std::size_t indentDepth,
    const std::uint32_t index
  )
  {
    if (traceFile == nullptr) {
      return;
    }

    const fa::string indent = BuildMd5TraceIndent(indentDepth);
    std::fprintf(traceFile, "%s[%u]:\n", indent.c_str(), index);
  }
} // namespace

/**
 * Walks a reflected value tree, emits optional textual trace output, and folds deterministic value bytes/shape into the
 * provided MD5 context.
 */
void moho::REF_UpdateMD5(
  scfa::MD5Context& md5,
  const scfa::RRef& ref,
  std::FILE* const traceFile,
  const int indentDepth
)
{
  scfa::RType* const refType = ref.mType;
  const std::size_t depth = static_cast<std::size_t>(indentDepth);
  const bool isPrimitiveLike = refType == scfa::RTypeOf<char>() || refType == scfa::RTypeOf<short>() ||
    refType == scfa::RTypeOf<int>() || refType == scfa::RTypeOf<long>() || refType == scfa::RTypeOf<signed char>() ||
    refType == scfa::RTypeOf<unsigned char>() || refType == scfa::RTypeOf<float>() ||
    refType == scfa::RTypeOf<bool>() || refType->IsEnumType() != nullptr;

  if (isPrimitiveLike) {
    if (traceFile != nullptr) {
      PrintMd5TraceLexical(traceFile, depth, ref.GetLexical());
    }
    if (refType == scfa::RTypeOf<float>()) {
      md5.UpdateFloats(*static_cast<const float*>(ref.mObj));
    } else {
      md5.Update(ref.mObj, static_cast<std::size_t>(refType->size_));
    }
    return;
  }

  if (refType == scfa::RTypeOf<fa::string>()) {
    if (traceFile != nullptr) {
      PrintMd5TraceLexical(traceFile, depth, ref.GetLexical());
    }
    const auto& stringValue = *static_cast<const fa::string*>(ref.mObj);
    md5.Update(stringValue.c_str(), stringValue.size() + 1u);
    return;
  }

  const std::size_t fieldCount = refType->fields_.size();
  for (std::size_t fieldIndex = 0; fieldIndex < fieldCount; ++fieldIndex) {
    PrintMd5TraceFieldPrefix(traceFile, depth, refType->fields_[fieldIndex].mName);
    REF_UpdateMD5(md5, ref.GetField(static_cast<int>(fieldIndex)), traceFile, indentDepth + 1);
  }

  if (const scfa::RIndexed* const pointerType = refType->IsPointer(); pointerType != nullptr) {
    const std::uint32_t pointerCount = static_cast<std::uint32_t>(pointerType->GetCount(ref.mObj));
    md5.Update(&pointerCount, sizeof(pointerCount));

    if (pointerCount != 0u) {
      REF_UpdateMD5(md5, pointerType->SubscriptIndex(ref.mObj, 0), traceFile, indentDepth);
    } else if (traceFile != nullptr) {
      const fa::string indent = BuildMd5TraceIndent(depth);
      std::fprintf(traceFile, "%s<NULL>\n", indent.c_str());
    }
    return;
  }

  const scfa::RIndexed* const indexedType = refType->IsIndexed();
  if (indexedType == nullptr) {
    return;
  }

  const std::uint32_t indexedCount = static_cast<std::uint32_t>(indexedType->GetCount(ref.mObj));
  md5.Update(&indexedCount, sizeof(indexedCount));

  for (std::uint32_t index = 0; index < indexedCount; ++index) {
    PrintMd5TraceIndexPrefix(traceFile, depth, index);
    REF_UpdateMD5(md5, indexedType->SubscriptIndex(ref.mObj, static_cast<int>(index)), traceFile, indentDepth + 1);
  }
}
namespace
{
  constexpr const char* kFlattenMapRectOutsideBoundaryWarning =
    "Tried to flatten terrain outside the map boundary! Operation Failed!";
  constexpr const char* kSetArmyColorSyntaxText = "syntax: SetArmyColor(army,r,g,b)";
  constexpr const char* kSetArmyColorInvalidArmyText = "Unknown army %i";
  constexpr const char* kDbgUsageText = "usage: %s [name]";

  /**
   * Pushed to Sim::Printf when fewer than five tokens are given.
   */
  constexpr const char* kDebugSetPlayableRectUsageText = "usage: DebugSetPlayableRect x0 y0 x1 y1";
  /**
   * Pushed to Sim::Printf when `STIMap::SetPlayableMapRect` refuses the
   * rect.
   */
  constexpr const char* kDebugSetPlayableRectInvalidText = "Tried to set an invalid playable rectangle";
  /**
   * The Sim-Lua mirror `scfa::STR_Printf` builds.
   */
  constexpr const char* kDebugSetPlayableRectSyncFormat = "SyncPlayableRect({ x0=%s, x1=%s, y0=%s, y1=%s })";

  /**
   * Pushed to Sim::Printf when the amount argument is missing.
   */
  constexpr const char* kDamageUnitUsageText = "Syntax: DamageUnit <amount>";
  constexpr const char* kDamageUnitDamageType = "Debug";
  constexpr const char* kDbgAvailableOverlaysText = "Available overlays";
  constexpr const char* kDbgUnknownOverlayText = "No such debug overlay: %s";
  constexpr const char* kDbgAmbiguousOverlayText = "Debug overlay %s is unclear.";
  constexpr const char* kDbgCouldBeAnyOfText = "Could be any of:";
  constexpr const char* kUnknownArmyMessage = "No such army: %s";
  constexpr const char* kUnexpectedArmyTypeMessage = "Wrong data type for army object";

  template <class THandler>
  void ForEachSelectedUnit(
    EntitySetTemplate<Unit>* const selectedUnits,
    THandler&& handler
  )
  {
    if (selectedUnits == nullptr) {
      return;
    }

    for (Entity* const* it = selectedUnits->mVec.begin(); it != selectedUnits->mVec.end(); ++it) {
      Unit* const unit = static_cast<Unit*>(*it);
      if (unit != nullptr) {
        handler(*unit);
      }
    }
  }

  bool ParseBoolLiteral(
    const char* text,
    bool& outValue
  )
  {
    if (scfa::STR_EqualsNoCase(text, "true")) {
      outValue = true;
      return true;
    }

    if (scfa::STR_EqualsNoCase(text, "false")) {
      outValue = false;
      return true;
    }

    return false;
  }

  [[nodiscard]]
  CEconStorage* GetArmyEconStorage(
    CArmyImpl& army
  ) noexcept
  {
    CEconomy* const economyInfo = army.GetEconomy();
    return economyInfo != nullptr ? economyInfo->mExtraStorage.get() : nullptr;
  }

  [[nodiscard]] CUnitCommand* AddIssueDataToCommandDb(
    CCommandDB* const commandDb,
    const SSTICommandIssueData& issueData
  )
  {
    return commandDb ? commandDb->AddIssueData(issueData) : nullptr;
  }

  [[nodiscard]] bool IsUnitIdleState(
    Unit* const unit
  ) noexcept
  {
    if (unit == nullptr || unit->CommandQueue == nullptr) {
      return true;
    }

    return unit->CommandQueue->GetCurrentCommand() == nullptr;
  }

  /**
   * For `TransportReverseLoadUnits`, replaces the incoming selected-unit set
   * with one best transport candidate plus the requested target unit.
   */
  void RetargetReverseLoadUnits(
    const SSTICommandIssueData& issueData,
    Sim* const sim,
    EntitySetTemplate<Unit>& selectedUnits
  )
  {
    if (sim == nullptr || issueData.mCommandType != EUnitCommandType::UNITCOMMAND_TransportReverseLoadUnits) {
      return;
    }

    EntitySetTemplate<Unit> originalSelection{};
    for (Entity* const* it = selectedUnits.mVec.begin(); it != selectedUnits.mVec.end(); ++it) {
      originalSelection.mVec.PushBack(*it);
    }
    selectedUnits.Clear();

    Entity* const targetEntity = FindEntityById(sim->mEntityDB, static_cast<EntId>(issueData.mTarget.mEntityId));
    Unit* const targetUnit = targetEntity != nullptr ? targetEntity->IsUnit() : nullptr;
    if (targetUnit == nullptr || targetUnit->IsDead() || !targetUnit->IsMobile()) {
      return;
    }

    const RUnitBlueprint* const targetBlueprint = targetUnit->GetBlueprint();
    Unit* bestTransport = nullptr;
    float bestScore = scfa::pInf;

    for (Entity* const* it = originalSelection.mVec.begin(); it != originalSelection.mVec.end(); ++it) {
      Unit* const candidate = static_cast<Unit*>(*it);
      if (candidate == nullptr || candidate->IsDead() || candidate->IsBeingBuilt()) {
        continue;
      }

      if (
        !candidate->IsInCategory("TRANSPORTATION") && !candidate->IsInCategory("AIRSTAGINGPLATFORM") &&
        !candidate->IsInCategory("TELEPORTATION")
      ) {
        continue;
      }

      IAiTransport* const transport = candidate->AiTransport;
      if (transport == nullptr || !transport->TransportHasSpaceFor(targetBlueprint)) {
        continue;
      }

      const moho::math::Vector3f& targetPos = targetUnit->GetPosition();
      const moho::math::Vector3f& candidatePos = candidate->GetPosition();
      const float dx = candidatePos.x - targetPos.x;
      const float dz = candidatePos.z - targetPos.z;
      float score = std::sqrt((dx * dx) + (dz * dz));
      if (IsUnitIdleState(candidate)) {
        score *= 0.5f;
      }

      if (score < bestScore) {
        bestScore = score;
        bestTransport = candidate;
      }
    }

    if (bestTransport != nullptr) {
      (void)selectedUnits.Add(bestTransport);
      (void)selectedUnits.Add(targetUnit);
    }
  }

  /**
   * Iterates selected factories, rejects invalid/no-rush/transported lanes, lazily allocates one shared command, then
   * enqueues it into each eligible factory builder queue (optionally clearing queue first).
   */
  [[nodiscard]] CUnitCommand* IssueFactoryCommandToSelectedUnitsImpl(
    Sim* const sim,
    const EntitySetTemplate<Unit>& selectedUnits,
    const SSTICommandIssueData& commandIssueData,
    const bool clearQueue
  )
  {
    if (!sim) {
      return nullptr;
    }

    CAiTarget noRushTarget{};
    noRushTarget.targetType = commandIssueData.mTarget.mType;
    noRushTarget.position = commandIssueData.mTarget.mPos;

    CUnitCommand* issuedCommand = nullptr;
    for (Entity* const* it = selectedUnits.mVec.begin(); it != selectedUnits.mVec.end(); ++it) {
      Unit* const unit = static_cast<Unit*>(*it);
      if (!unit || unit->IsDead()) {
        continue;
      }

      if (unit->TransportedByRef.GetObjectPtr() != nullptr) {
        continue;
      }

      if (IsOutsideArmyNoRushRadius(unit->ArmyRef, noRushTarget)) {
        continue;
      }

      auto* const builder = static_cast<CAiBuilderImpl*>(unit->AiBuilder);
      if (!builder || !builder->BuilderIsFactory()) {
        continue;
      }

      if (!issuedCommand) {
        issuedCommand = AddIssueDataToCommandDb(sim->mCommandDB, commandIssueData);
        if (!issuedCommand) {
          break;
        }
        issuedCommand->mFactoryIssued = true;
      }

      if (clearQueue) {
        builder->BuilderClearFactoryCommandQueue();
      }

      builder->BuilderAddFactoryCommand(issuedCommand, -1);
    }

    if (!issuedCommand) {
      ReleaseCommandIdIfUnconsumed(sim->mCommandDB, commandIssueData.nextCommandId);
    }

    return issuedCommand;
  }

  /**
   * Validates each selected unit through `func_ProcessUnitCommand`, creates one
   * shared command object lazily, and appends/inserts it into eligible queues.
   */
  [[nodiscard]] CUnitCommand* IssueCommandToSelectedUnitsImpl(
    Sim* const sim,
    EntitySetTemplate<Unit>& selectedUnits,
    const SSTICommandIssueData& commandIssueData,
    const bool clearQueue
  )
  {
    if (sim == nullptr || sim->mCommandDB == nullptr) {
      ReleaseCommandIdIfUnconsumed(sim ? sim->mCommandDB : nullptr, commandIssueData.nextCommandId);
      return nullptr;
    }

    EntitySetTemplate<Unit> issueUnits(selectedUnits);
    RetargetReverseLoadUnits(commandIssueData, sim, issueUnits);

    CUnitCommand* issuedCommand = nullptr;
    // The append-vs-insert decision reads the issue data's `mIndex`
    // (the id of the queued command to insert before; -1 = append),
    // not the freshly allocated id. Reading the id here made every
    // ordinary order look like an insert before an id that is not in the queue,
    // so nothing was ever queued and the unit stayed idle.
    const std::uint32_t insertBeforeTopByte = static_cast<std::uint32_t>(commandIssueData.mIndex) & 0xFF000000u;
    const bool appendByDefault = insertBeforeTopByte == 0xFF000000u;

    for (Entity* const* it = issueUnits.mVec.begin(); it != issueUnits.mVec.end(); ++it) {
      Unit* const unit = static_cast<Unit*>(*it);

      if (!ProcessIssuedUnitCommand(sim, commandIssueData, unit, clearQueue, issueUnits)) {
        continue;
      }

      CUnitCommandQueue* const queue = unit->CommandQueue;
      if (queue == nullptr) {
        continue;
      }

      const std::size_t queueSize = queue->mCommandVec.size();
      if (queueSize > 500u && !clearQueue) {
        continue;
      }

      if (issuedCommand == nullptr) {
        issuedCommand = AddIssueDataToCommandDb(sim->mCommandDB, commandIssueData);
        if (issuedCommand == nullptr) {
          break;
        }
      }

      if (clearQueue) {
        queue->mCommandType = commandIssueData.mCommandType;
        queue->ClearCommandQueue();
      }

      if (appendByDefault) {
        queue->AddCommandToQueue(issuedCommand);
        continue;
      }

      const int insertIndex = queue->FindCommandIndex(static_cast<CmdId>(commandIssueData.mIndex));
      if (insertIndex >= 0) {
        queue->InsertCommandToQueue(issuedCommand, insertIndex);
      }
    }

    // The id is handed back only when no command was created; a created command
    // is returned even if no queue took it.
    if (issuedCommand == nullptr) {
      ReleaseCommandIdIfUnconsumed(sim->mCommandDB, commandIssueData.nextCommandId);
    }

    return issuedCommand;
  }

  const RUnitBlueprint* ResolveUnitBlueprint(
    RRuleGameRules* rules,
    const RResId& blueprintId
  )
  {
    if (!rules) {
      return nullptr;
    }

    return rules->GetUnitBlueprint(blueprintId);
  }

  /**
   * Resolves one Lua blueprint-id argument into `RUnitBlueprint*`, raising a
   * typed Lua error for non-string non-nil values.
   */
  [[nodiscard]] RUnitBlueprint* ResolveUnitBlueprintFromLuaArgumentImpl(
    LuaPlus::LuaState* const state,
    const LuaPlus::LuaStackObject& blueprintObject,
    const char* const functionName
  )
  {
    if (!state || !state->m_state || !blueprintObject.m_state || !blueprintObject.m_state->m_state) {
      return nullptr;
    }

    lua_State* const rawState = blueprintObject.m_state->m_state;
    if (lua_isstring(rawState, blueprintObject.m_stackIndex)) {
      const char* const blueprintIdText = lua_tostring(rawState, blueprintObject.m_stackIndex);
      if (blueprintIdText == nullptr) {
        blueprintObject.TypeError("string");
      }

      RResId lookupId{};
      scfa::STR_InitFilename(&lookupId.name, blueprintIdText);

      Sim* const sim = ResolveGlobalSim(state->m_state);
      if (sim == nullptr || sim->mRules == nullptr) {
        return nullptr;
      }

      return sim->mRules->GetUnitBlueprint(lookupId);
    }

    if (lua_type(rawState, blueprintObject.m_stackIndex) != 0) {
      const LuaPlus::LuaObject blueprintValue(blueprintObject);
      const char* const typeName = blueprintValue.TypeName();
      LuaPlus::LuaState::Error(
        state,
        "Invalid blueprint in %s; wanted a string but found a %s",
        functionName != nullptr ? functionName : "",
        typeName != nullptr ? typeName : ""
      );
    }

    return nullptr;
  }

  /**
   * Same pattern as `Unit::PredictAheadBomb`'s earlier fix.
   */
  VTransform BuildUnitSpawnTransform(
    const SCoordsVec2& pos,
    const float heading
  )
  {
    const moho::math::Vector3f headingAxis{0.0f, 1.0f, 0.0f};
    moho::math::Quaternionf orientation{};
    (void)EulerRollToQuat(&headingAxis, &orientation, heading);
    const moho::math::Vector3f worldPosition{pos.x, 0.0f, pos.z};
    return VTransform(worldPosition, orientation);
  }

  bool QueueSiloBuildRequest(
    Unit* unit,
    const int modeIndex
  )
  {
    if (!unit || !unit->AiSiloBuild) {
      return false;
    }

    return unit->AiSiloBuild->SiloAddBuild(static_cast<ESiloType>(modeIndex));
  }

  void ApplyWarpTransform(
    Entity* entity,
    const VTransform& transform
  )
  {
    if (!entity) {
      return;
    }

    entity->Warp(transform);
  }

  bool IsSimDebugCheatsEnabled()
  {
    return moho::console::SimDebugCheatsEnabled();
  }

  bool IsSimReportCheatsEnabled()
  {
    return moho::console::SimReportCheatsEnabled();
  }

  int GetCallStackFrames(
    std::uintptr_t* outFrames
  )
  {
    return moho::console::PlatformGetCallStack(outFrames, 0x10u);
  }

  void FormatCallStack(
    fa::string* outText,
    const int frameCount,
    const std::uintptr_t* frames
  )
  {
    moho::console::PlatformFormatCallstack(outText, frameCount, frames);
  }
} // namespace

namespace moho
{
  /**
   * Preview-only `IPathTraveler` implementation used by `Sim::path_GeneratePreview`
   * (the `path_GeneratePreview` SimCon command) to run a background pathfind on
   * behalf of a UI drag-to-move preview.
   *
   * Its `DListItem` and `boost::noncopyable` bases are already covered by
   * deriving from `moho::IPathTraveler`.
   */
  class PathPreviewFinder final : public IPathTraveler
  {
  public:
    /**
     * Binds the finder to its owning army, resolves the owning `Sim`/`COGrid` and the army's path-preview callback
     * owner through `CArmyImpl::GetSim`/ `CArmyImpl::GetPathFinder`, and clears the active preview endpoints.
     */
    explicit PathPreviewFinder(CArmyImpl* owningArmy) noexcept;

    /**
     * moho::IPathTraveler overrides.
     */
    [[nodiscard]] const SFootprint* GetFootprint() const override;
    [[nodiscard]] bool CanTraverseCell(const SOCellPos& cellPos) const override;
    [[nodiscard]] bool IsInBounds(const SOCellPos& fromCell, const SOCellPos& toCell, float* edgeCost) const override;
    [[nodiscard]] float GetHeuristicCost(const SOCellPos& cellPos) const override;
    void GetAnchorCell(HPathCell* outCell) const override;
    [[nodiscard]] bool IsGoalCandidateCell(const SOCellPos& cellPos) const override;
    void OnPathAccepted(const SNavPath& path) override;
    [[nodiscard]] bool ShouldSearchRect(const scfa::Rect2i& rect) const override;
    void OnPathSearchCancelled() override;
    void OnPathRejected(const SNavPath& path) override;
    [[nodiscard]] std::int32_t GetPathcap() const override;
    void GetResultCell(HPathCell* outCell) const override;

    /**
     * Updates the preview finder start/goal lanes when footprint traversal state
     * changes, then requeues the finder at the front of the callback-owner list.
     */
    void ApplySearchEndpoints(const SFootprint* footprint, const SOCellPos& startCell, const SOCellPos& goalCell);

    /**
     * Detaches this finder from the callback-owner queue and clears its current
     * footprint lane, when a footprint is currently active.
     */
    void ResetQueuedFootprint();

  public:
    CArmyImpl* mOwnerContext;
    Sim* mSim;
    COGrid* mOGrid;
    PathQueue* mPathQueue; // the owning army's path queue (`CArmyImpl::PathFinder`)
    SOCellPos mStartCell;
    SOCellPos mGoalCell;
    const SFootprint* mFootprint;
    bool mStartCellIsTraversable; // OCCUPY_FootprintFits tested against mStartCell, not mGoalCell
  };

  PathPreviewFinder::PathPreviewFinder(
    CArmyImpl* const owningArmy
  ) noexcept
    : IPathTraveler()
    , mOwnerContext(owningArmy)
    , mSim(owningArmy->GetSim())
    , mOGrid(mSim->mOGrid)
    , mPathQueue(static_cast<PathQueue*>(owningArmy->GetPathFinder()))
    , mStartCell{0, 0}
    , mGoalCell{0, 0}
    , mFootprint(nullptr)
    , mStartCellIsTraversable(false)
  {}

} // namespace moho

namespace
{
} // namespace

namespace moho
{
  const SFootprint* PathPreviewFinder::GetFootprint() const
  {
    return mFootprint;
  }

  bool PathPreviewFinder::CanTraverseCell(
    const SOCellPos& cellPos
  ) const
  {
    return std::to_underlying(OCCUPY_FootprintFits(*mOGrid, cellPos, *mFootprint, EOccupancyCaps::OC_ANY)) != 0u;
  }

  bool PathPreviewFinder::IsInBounds(
    const SOCellPos&,
    const SOCellPos&,
    float*
  ) const
  {
    return true;
  }

  float PathPreviewFinder::GetHeuristicCost(
    const SOCellPos& cellPos
  ) const
  {
    const float deltaX = platform::Abs(static_cast<float>(mGoalCell.x - cellPos.x));
    const float deltaZ = platform::Abs(static_cast<float>(mGoalCell.z - cellPos.z));
    constexpr float kDiagScale = 0.41421354f;
    constexpr float kPreviewCostScale = 1.01f;
    const float baseCost = (deltaZ <= deltaX) ? ((deltaZ * kDiagScale) + deltaX) : ((deltaX * kDiagScale) + deltaZ);
    return baseCost * kPreviewCostScale;
  }

  void PathPreviewFinder::GetAnchorCell(
    HPathCell* const outCell
  ) const
  {
    outCell->x = static_cast<std::uint16_t>(mStartCell.x);
    outCell->z = static_cast<std::uint16_t>(mStartCell.z);
  }

  bool PathPreviewFinder::IsGoalCandidateCell(
    const SOCellPos& cellPos
  ) const
  {
    return cellPos.x == mGoalCell.x && cellPos.z == mGoalCell.z;
  }

  /**
   * Publishes the accepted/rejected path's cells to the owning army through `CArmyImpl::SetPathPreview`, with the
   * footprint it was searched with. Clears the active footprint lane before publishing.
   */
  void PathPreviewFinder::OnPathAccepted(
    const SNavPath& path
  )
  {
    SArmyPathPreview preview{};
    const std::size_t cellCount = path.Count();
    preview.mCells.resize(cellCount);
    for (std::size_t i = 0; i < cellCount; ++i) {
      preview.mCells[i] = path.start[i];
    }
    preview.mFootprint = mFootprint;
    mFootprint = nullptr;

    mOwnerContext->SetPathPreview(preview);
  }

  bool PathPreviewFinder::ShouldSearchRect(
    const scfa::Rect2i& rect
  ) const
  {
    const auto inRect = [&rect](const SOCellPos& cell) {
      return cell.x >= rect.x0 && cell.x < rect.x1 && cell.z >= rect.z0 && cell.z < rect.z1;
    };
    return inRect(mStartCell) || inRect(mGoalCell);
  }

  void PathPreviewFinder::OnPathSearchCancelled() {}

  void PathPreviewFinder::OnPathRejected(
    const SNavPath& path
  )
  {
    OnPathAccepted(path);
  }

  /**
   * Reads the current `path_TimeoutPreview` sim-convar value from the owning
   * sim lane used by path-preview traversal callbacks.
   */
  std::int32_t PathPreviewFinder::GetPathcap() const
  {
    return ReadSimConVar(mSim, gSimConVar_path_TimeoutPreview);
  }

  void PathPreviewFinder::GetResultCell(
    HPathCell* const outCell
  ) const
  {
    outCell->x = 0;
    outCell->z = 0;
  }

  void PathPreviewFinder::ApplySearchEndpoints(
    const SFootprint* const footprint,
    const SOCellPos& startCell,
    const SOCellPos& goalCell
  )
  {
    if (mFootprint == footprint && mStartCellIsTraversable) {
      return;
    }

    mStartCell = startCell;
    mGoalCell = goalCell;
    mFootprint = footprint;
    mStartCellIsTraversable =
      std::to_underlying(OCCUPY_FootprintFits(*mOGrid, mStartCell, *footprint, EOccupancyCaps::OC_ANY)) != 0u;

    // `PathQueue::QueueTraveler`, inlined: unlink, self-link, append before the
    // queue's pending sentinel.
    mPathQueue->QueueTraveler(*this);
  }

  void PathPreviewFinder::ResetQueuedFootprint()
  {
    if (mFootprint == nullptr) {
      return;
    }

    ListUnlink();
    mFootprint = nullptr;
  }
} // namespace moho

namespace
{
  /**
   * Chooses one live unit from the candidate unit-set lane that has a resolved
   * footprint and the largest blueprint size-Z lane.
   */
  Unit* PathPreviewSelectLargestUnit(
    const EntitySetTemplate<Unit>* const unitSet
  )
  {
    if (!unitSet) {
      return nullptr;
    }

    Unit* bestUnit = nullptr;
    float bestSizeZ = 0.0f;
    for (Entity* const entry : unitSet->mVec) {
      // The set stores the units' `Entity` bases, no `IsUnit()`.
      Unit* const unit = static_cast<Unit*>(entry);
      if (!unit) {
        continue;
      }

      const RUnitBlueprint* const blueprint = unit->GetBlueprint();
      if (!blueprint || !blueprint->Physics.ResolvedFootprint || unit->IsBeingBuilt()) {
        continue;
      }

      if (blueprint->mSizeZ > bestSizeZ) {
        bestSizeZ = blueprint->mSizeZ;
        bestUnit = unit;
      }
    }

    return bestUnit;
  }

  /**
   * The command list a path preview ends on: a factory's own build queue when it has one (`IAiBuilder`),
   * otherwise the unit's command queue (`Unit::CommandQueue`).
   */
  [[nodiscard]] const fa::vector<WeakPtr<CUnitCommand>>* PathPreviewCommandList(
    Unit& unit
  )
  {
    if (IAiBuilder* const builder = unit.AiBuilder; builder != nullptr) {
      const fa::vector<WeakPtr<CUnitCommand>>& factoryQueue = builder->BuilderGetFactoryCommandQueue();
      if (!factoryQueue.empty()) {
        return &factoryQueue;
      }
    }

    return unit.CommandQueue != nullptr ? &unit.CommandQueue->mCommandVec : nullptr;
  }

  /**
   * Commands the preview looks past: bit `type` of the 64-bit mask
   * 0x2'D80000EA. A shift of 64 or more clears the bit, as `_allshl` does.
   */
  [[nodiscard]] bool PathPreviewSkipsCommand(
    const EUnitCommandType commandType
  ) noexcept
  {
    constexpr std::uint64_t kSkippedCommandMask = 0x2D80000EAull;
    const auto shift = static_cast<std::uint32_t>(commandType);
    const std::uint64_t bit = shift < 64u ? (std::uint64_t{1} << shift) : 0u;
    return (bit & kSkippedCommandMask) != 0u;
  }

  /**
   * Chooses one terminal target position from queued command-target handles
   * (walking newest-to-oldest), then falls back to the unit position lane.
   */
  moho::math::Vector3f* PathPreviewResolveEndPosition(
    moho::math::Vector3f* const outPos,
    Unit* const unit
  )
  {
    if (const fa::vector<WeakPtr<CUnitCommand>>* const commands = PathPreviewCommandList(*unit); commands != nullptr) {
      // Newest first.
      for (std::size_t index = commands->size(); index != 0u; --index) {
        CUnitCommand* const command = (*commands)[index - 1u].GetObjectPtr();
        if (PathPreviewSkipsCommand(command->mVarDat.mCmdType)) {
          continue;
        }

        const moho::math::Vector3f targetPos = command->mTarget.GetTargetPosGun(false);
        outPos->x = targetPos.x;
        outPos->y = targetPos.y;
        outPos->z = targetPos.z;
        return outPos;
      }
    }

    const moho::math::Vector3f& unitPos = unit->GetPosition();
    outPos->x = unitPos.x;
    outPos->y = unitPos.y;
    outPos->z = unitPos.z;
    return outPos;
  }
} // namespace

namespace moho
{
  /**
   * `path_GeneratePreview` SimCon command. Picks the largest selected unit with a resolved footprint that isn't being
   * built; if one exists, lazily creates (or reuses) the army's cached `PathPreviewFinder`.
   */
  int Sim::path_GeneratePreview(
    Sim* const sim,
    CSimConCommand::ParsedCommandArgs* const commandArgs,
    moho::math::Vector3f* const worldPos,
    CArmyImpl* const focusArmy,
    EntitySetTemplate<Unit>* const selectedUnits
  )
  {
    if (focusArmy == nullptr) {
      return 0;
    }

    SSTIArmyConstantData armyConstData{};
    focusArmy->CopyArmyConstantData(&armyConstData);
    sim->mContext.Update(&armyConstData.mArmyIndex, sizeof(armyConstData.mArmyIndex));
    sim->Logf("path preview for army %d\n", armyConstData.mArmyIndex);

    std::shared_ptr<PathPreviewFinder> previewFinder{};
    {
      std::shared_ptr<void> armySlot;
      focusArmy->GetUnknownSharedRef(&armySlot);
      previewFinder = std::static_pointer_cast<PathPreviewFinder>(armySlot);
    }

    Unit* const unit = PathPreviewSelectLargestUnit(selectedUnits);
    if (unit != nullptr) {
      const EntId unitId = unit->id_;
      sim->mContext.Update(&unitId, sizeof(unitId));
      sim->Logf("  unit=0x%08x\n", static_cast<std::uint32_t>(unitId));

      if (!previewFinder) {
        previewFinder = std::shared_ptr<PathPreviewFinder>(new PathPreviewFinder(focusArmy));
        std::shared_ptr<void> armySlot = previewFinder;
        focusArmy->SetUnknownSharedRef(&armySlot);
      }

      moho::math::Vector3f resolvedEndPos{};
      const bool wantsEndPosition = commandArgs->size() > 1 && (*commandArgs)[1] == "end";
      const moho::math::Vector3f& sourcePos =
        wantsEndPosition ? *PathPreviewResolveEndPosition(&resolvedEndPos, unit) : unit->GetPosition();

      const RUnitBlueprint* const blueprint = unit->GetBlueprint();
      const SFootprint* const footprint = blueprint->Physics.ResolvedFootprint;
      const float halfSizeX = footprint->mSizeX * 0.5f;
      const float halfSizeZ = footprint->mSizeZ * 0.5f;

      SOCellPos start{};
      start.x = static_cast<std::int16_t>(sourcePos.x - halfSizeX);
      start.z = static_cast<std::int16_t>(sourcePos.z - halfSizeZ);

      SOCellPos goal{};
      goal.x = static_cast<std::int16_t>(worldPos->x - halfSizeX);
      goal.z = static_cast<std::int16_t>(worldPos->z - halfSizeZ);

      sim->mContext.UpdateFloats(*worldPos);
      sim->Logf("  mousePos=<%f,%f,%f>\n", worldPos->x, worldPos->y, worldPos->z);
      sim->mContext.UpdateAsIs(start);
      sim->Logf("  start=<%d,%d>\n", start.x, start.z);
      sim->mContext.UpdateAsIs(goal);
      sim->Logf("  goal=<%d,%d>\n", goal.x, goal.z);

      previewFinder->ApplySearchEndpoints(footprint, start, goal);
    } else {
      const std::int32_t noUnitSentinel = -1;
      sim->mContext.Update(&noUnitSentinel, sizeof(noUnitSentinel));
      sim->Logf("  no unit\n");

      if (previewFinder) {
        previewFinder->ResetQueuedFootprint();

        std::shared_ptr<void> clearedSlot;
        focusArmy->SetUnknownSharedRef(&clearedSlot);

        focusArmy->SetPathPreview(SArmyPathPreview{});
      }
    }

    return 0;
  }
} // namespace moho

namespace
{

  [[nodiscard]] bool TryParseArmyIndexArg(
    const std::string& text,
    std::size_t& outIndex
  ) noexcept
  {
    if (text.empty()) {
      return false;
    }

    char* end = nullptr;
    const int parsed = platform::ReadInt(text.c_str(), &end);
    if (end == text.c_str() || (end && *end != '\0') || parsed < 0) {
      return false;
    }

    outIndex = static_cast<std::size_t>(parsed);
    return true;
  }

  template <typename THandler>
  void ForEachTargetArmyUnit(
    Sim* const sim,
    const CSimConCommand::ParsedCommandArgs* const commandArgs,
    THandler&& handler
  )
  {
    if (!sim || !sim->mEntityDB) {
      return;
    }

    const bool hasArmyFilters = commandArgs && commandArgs->size() > 1u;
    std::vector<std::size_t> targetArmyIndices;
    if (hasArmyFilters) {
      targetArmyIndices.reserve(commandArgs->size() - 1u);
      for (std::size_t argIndex = 1u; argIndex < commandArgs->size(); ++argIndex) {
        std::size_t parsedIndex = 0u;
        if (!TryParseArmyIndexArg((*commandArgs)[argIndex], parsedIndex)) {
          continue;
        }

        if (parsedIndex >= sim->mArmiesList.size()) {
          continue;
        }

        CArmyImpl* const army = sim->mArmiesList[parsedIndex];
        if (!army) {
          continue;
        }

        if (std::find(targetArmyIndices.begin(), targetArmyIndices.end(), parsedIndex) == targetArmyIndices.end()) {
          targetArmyIndices.push_back(parsedIndex);
        }
      }

      if (targetArmyIndices.empty()) {
        return;
      }
    }

    ForEachAllArmyUnit(sim, [&](Unit* const unit) {
      if (!unit || !unit->ArmyRef) {
        return;
      }

      if (hasArmyFilters) {
        const std::size_t armyIndex = static_cast<std::size_t>(unit->ArmyRef->mConstDat.mArmyIndex);
        if (std::find(targetArmyIndices.begin(), targetArmyIndices.end(), armyIndex) == targetArmyIndices.end()) {
          return;
        }
      }

      handler(*unit);
    });
  }

  enum class PurgeCategory : std::uint8_t
  {
    All = 0u,
    Projectile = 1u,
    Unit = 2u,
    Shield = 3u,
    Other = 4u,
    Prop = 5u,
    Unknown = 0xFFu
  };

  [[nodiscard]] PurgeCategory ParsePurgeCategory(
    const std::string& token
  )
  {
    const char* const text = token.c_str();
    if (scfa::STR_EqualsNoCase(text, "all") || scfa::STR_StartsWithNoCase(text, "entity")) {
      return PurgeCategory::All;
    }
    if (scfa::STR_StartsWithNoCase(text, "projectile")) {
      return PurgeCategory::Projectile;
    }
    if (scfa::STR_StartsWithNoCase(text, "unit")) {
      return PurgeCategory::Unit;
    }
    if (scfa::STR_StartsWithNoCase(text, "shield")) {
      return PurgeCategory::Shield;
    }
    if (scfa::STR_StartsWithNoCase(text, "other")) {
      return PurgeCategory::Other;
    }
    if (scfa::STR_StartsWithNoCase(text, "prop")) {
      return PurgeCategory::Prop;
    }
    return PurgeCategory::Unknown;
  }

  [[nodiscard]] bool EntityMatchesPurgeCategory(
    const Entity& entity,
    const PurgeCategory category
  )
  {
    Entity& mutableEntity = const_cast<Entity&>(entity);
    switch (category) {
    case PurgeCategory::All:
      return true;
    case PurgeCategory::Projectile:
      return mutableEntity.IsProjectile() != nullptr;
    case PurgeCategory::Unit:
      return mutableEntity.IsUnit() != nullptr;
    case PurgeCategory::Shield:
      return mutableEntity.IsShield() != nullptr;
    case PurgeCategory::Prop:
      return mutableEntity.IsProp() != nullptr;
    case PurgeCategory::Other:
      return mutableEntity.IsUnit() == nullptr && mutableEntity.IsProjectile() == nullptr &&
        mutableEntity.IsShield() == nullptr && mutableEntity.IsProp() == nullptr;
    default:
      return false;
    }
  }

  [[nodiscard]] bool EntityMatchesPurgeArmyFilter(
    const Entity& entity,
    const int armyFilter
  ) noexcept
  {
    if (armyFilter < 0) {
      return true;
    }

    const auto armyIndex = static_cast<std::uint8_t>(armyFilter & 0xFF);
    return ExtractEntityIdSourceIndex(static_cast<std::uint32_t>(entity.id_)) == armyIndex;
  }

  [[nodiscard]] bool ShouldDestroyEntityForPurge(
    const Entity& entity
  ) noexcept
  {
    return entity.mVarDat.mIsDead == 0u && entity.DestroyQueuedFlag == 0u && entity.mOnDestroyDispatched == 0u;
  }

  /**
   * Every walk below goes forward from the head, as `Sim::dbg` does for both rings.
   */
  [[nodiscard]] auto RegisteredDebugOverlayClasses()
  {
    return GetDbgOverlays().owners_member<RDebugOverlayClass, &RDebugOverlayClass::mOverlayClassLink>();
  }

  [[nodiscard]] scfa::RType* TryFindExactDebugOverlayType(
    const std::string& requestedName
  ) noexcept
  {
    for (RDebugOverlayClass* const overlayClass : RegisteredDebugOverlayClasses()) {
      const char* const overlayName = overlayClass->mOverlayToken.c_str();
      if (overlayName != nullptr && scfa::STR_CompareNoCase(overlayName, requestedName.c_str()) == 0) {
        return overlayClass;
      }
    }

    return nullptr;
  }

  /**
   * Per-T canonical-template-helper binding for the engine-instantiated
   * `std::vector<const RDebugOverlayClass*>::push_back(const&)` fast/slow-path body (4-byte element stride: raw.
   */
  void PushBackDebugOverlayClassPtrVector(
    std::vector<const RDebugOverlayClass*>& destination,
    const RDebugOverlayClass* const value
  )
  {
    destination.push_back(value);
  }

  void CollectPrefixDebugOverlayTypes(
    const std::string& requestedName,
    std::vector<const RDebugOverlayClass*>& outMatches
  )
  {
    for (const RDebugOverlayClass* const overlayClass : RegisteredDebugOverlayClasses()) {
      const char* const overlayName = overlayClass->mOverlayToken.c_str();
      if (overlayName != nullptr && scfa::STR_StartsWithNoCase(overlayName, requestedName.c_str())) {
        PushBackDebugOverlayClassPtrVector(outMatches, overlayClass);
      }
    }
  }

  void PrintAvailableDebugOverlayList(
    Sim& sim
  )
  {
    sim.Printf(kDbgAvailableOverlaysText);

    for (const RDebugOverlayClass* const overlayClass : RegisteredDebugOverlayClasses()) {
      sim.Printf("  %s - %s", overlayClass->GetName(), overlayClass->mOverlayDescription.c_str());
    }
  }

  [[nodiscard]] RDebugOverlay* FindDebugOverlayInstanceByType(
    Sim& sim,
    const scfa::RType& overlayType
  ) noexcept
  {
    for (RDebugOverlay* const overlay : sim.mDebugOverlays.owners()) {
      if (overlay->GetClass() == &overlayType) {
        return overlay;
      }
    }

    return nullptr;
  }

  void RemoveDebugOverlayInstance(
    RDebugOverlay& overlay
  )
  {
    // The deleting destructor alone; `~RDebugOverlay` unlinks.
    delete &overlay;
  }
} // namespace

namespace moho
{
  [[nodiscard]] CUnitCommand* IssueFactoryCommandToSelectedUnits(
    Sim* const sim,
    const EntitySetTemplate<Unit>& selectedUnits,
    const SSTICommandIssueData& commandIssueData,
    const bool clearQueue
  )
  {
    return ::IssueFactoryCommandToSelectedUnitsImpl(sim, selectedUnits, commandIssueData, clearQueue);
  }

  [[nodiscard]] CUnitCommand* IssueCommandToSelectedUnits(
    Sim* const sim,
    EntitySetTemplate<Unit>& selectedUnits,
    const SSTICommandIssueData& commandIssueData,
    const bool clearQueue
  )
  {
    return ::IssueCommandToSelectedUnitsImpl(sim, selectedUnits, commandIssueData, clearQueue);
  }

  [[nodiscard]] RUnitBlueprint* ResolveUnitBlueprintFromLuaArgument(
    LuaPlus::LuaState* const state,
    const LuaPlus::LuaStackObject& blueprintObject,
    const char* const functionName
  )
  {
    return ::ResolveUnitBlueprintFromLuaArgumentImpl(state, blueprintObject, functionName);
  }
} // namespace moho

#include "SimSyncData.inl"

#include "SimSetup.inl"

#include "SimChecksum.inl"

#include "SimEntities.inl"

#include "SimDebugQueries.inl"

#include "SimShutdown.inl"

#include "SimFromLua.inl"

// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/sim/SimPrivate.h"

#include "moho/console/CConCommand.h"
#include "moho/sim/FafGameVersion.h"
#include "moho/sim/OrderPlaces.h"
#include "moho/sim/SimStateVote.h"

namespace
{

  CUnitCommand* FindCommandById(
    CCommandDB* commandDb,
    const CmdId cmdId
  )
  {
    if (!commandDb) {
      return nullptr;
    }

    auto it = commandDb->commands.find(cmdId);
    if (it == commandDb->commands.end()) {
      return nullptr;
    }

    // The map's mapped type is a CUnitCommand pointer, so the stored slot is
    // already the command pointer.
    return it->second;
  }

  [[nodiscard]] bool HasUsablePlaces(
    const SSTICommandIssueData& order
  )
  {
    return !SCFA_IsSimFixActive(EScfaSimFix::OrderChecks) || OrderPlacesAreFinite(order);
  }

  void InitSimDebugEntitySet(
    EntitySetTemplate<Unit>& outSet
  )
  {
    outSet.mNext = &outSet;
    outSet.mPrev = &outSet;
    outSet.mVec.RebindInlineNoFree();
  }

  void DestroySimDebugEntitySet(
    EntitySetTemplate<Unit>& set
  )
  {
    set.mVec.ResetStorageToInline();

    if (set.mNext != nullptr && set.mPrev != nullptr) {
      set.ListUnlink();
      return;
    }

    set.mNext = &set;
    set.mPrev = &set;
  }

  CSimConCommand* FindSimConCommand(
    const std::string& commandName
  )
  {
    return moho::FindRegisteredSimConCommand(commandName);
  }
} // namespace

/**
 * Returns the current command-source lane, or `nullptr` for sentinel id.
 */
const SSTICommandSource* Sim::GetCurrentCommandSource() const
{
  const CommandSourceId sourceId = static_cast<CommandSourceId>(mCurCommandSource);
  if (sourceId == kInvalidCommandSource) {
    return nullptr;
  }

  return &mCommandSources[static_cast<std::size_t>(sourceId)];
}

/**
 * Returns current command-source name or fallback sentinel text when source id is invalid.
 */
const char* Sim::GetCurrentCommandSourceName() const
{
  const SSTICommandSource* const source = GetCurrentCommandSource();
  if (!source) {
    return "???";
  }

  return source->mName.c_str();
}

void Sim::SetCommandSource(
  const CommandSourceId sourceId
)
{
  if (sourceId == kInvalidCommandSource || sourceId < static_cast<CommandSourceId>(mCommandSources.size())) {
    mCurCommandSource = static_cast<int32_t>(sourceId);
    return;
  }

  scfa::Warnf("Sim::SetCommandSource(%d): invalid source -- subsequent commands dropped.", sourceId);
  mCurCommandSource = static_cast<int32_t>(kInvalidCommandSource);
}

void Sim::OnCommandSourceTerminated()
{
  Logf("Command source %s terminated tick %d\n", GetCurrentCommandSourceName(), mCurTick);
  mContext.Update(&mCurCommandSource, 4u);
  mContext.Update(&mCurTick, 4u);

  if (mPausedByCommandSource == mCurCommandSource) {
    Resume();
  }

  for (std::size_t i = 0; i < mArmiesList.size(); ++i) {
    CArmyImpl* army = mArmiesList[i];
    if (!army) {
      continue;
    }

    if (!army->mVarDat.mValidCommandSources.Contains(static_cast<uint32_t>(mCurCommandSource))) {
      continue;
    }

    army->OnCommandSourceTerminated(static_cast<uint32_t>(mCurCommandSource));
  }

  // Added in our engine implementation (issue #723): a simulating player that left no longer votes on the state.
  if (SIM_StateVoteOn()) {
    SIM_StateVoteSourceLeft(*this, mCurCommandSource);
  }
}

/**
 * Validates one incoming command id against active command source byte and rejects already-allocated command ids in the
 * command DB map.
 */
bool Sim::ValidateNewCommandId(
  const CmdId cmdId,
  const char* callsiteName
) const
{
  const char* callsite = callsiteName ? callsiteName : "Sim";

  if (mCurCommandSource == kInvalidCommandSource) {
    scfa::Warnf("%s: dropping issue of cmd id 0x%08x because there is no command source active.", callsite, cmdId);
    return false;
  }

  const uint32_t sourceByte = static_cast<uint32_t>(static_cast<uint8_t>(cmdId >> 24));
  const uint32_t currentSource = static_cast<uint32_t>(mCurCommandSource);
  if (sourceByte != currentSource) {
    scfa::Warnf(
      "%s: ignoring issue of cmd id 0x%08x from %s because the id's source (%u) is wrong (should be %u)",
      callsite,
      cmdId,
      GetCurrentCommandSourceName(),
      sourceByte,
      currentSource
    );
    return false;
  }

  const auto existingIt = mCommandDB->commands.find(cmdId);
  if (existingIt == mCommandDB->commands.end() || existingIt->second == nullptr) {
    return true;
  }

  scfa::Warnf(
    "%s: dropping issue of cmd id 0x%08x from %s because it is already in use.",
    callsite,
    cmdId,
    GetCurrentCommandSourceName()
  );
  return false;
}

/**
 * Validates command-id ownership, filters selected units through sim command
 * access rules, and forwards the shared-command dispatch to unit queues.
 */
void Sim::IssueCommand(
  const BVSet<EntId, EntIdUniverse>& entities,
  const SSTICommandIssueData& commandIssueData,
  const bool clearQueue
)
{
  if (!ValidateNewCommandId(commandIssueData.nextCommandId, "IssueCommand")) {
    return;
  }

  if (!HasUsablePlaces(commandIssueData)) {
    ReleaseCommandIdIfUnconsumed(mCommandDB, commandIssueData.nextCommandId);
    return;
  }

  EntitySetTemplate<Unit> selectedUnits{};

  auto collectUnit = [this, &selectedUnits](const EntId entId) {
    Entity* entity = FindEntityById(mEntityDB, entId);
    if (!entity || !OkayToMessWith(entity)) {
      return;
    }

    Unit* unit = entity->IsUnit();
    if (!unit) {
      return;
    }

    (void)selectedUnits.Add(unit);
  };

  entities.ForEachValue([&collectUnit](const unsigned int value) {
    collectUnit(static_cast<EntId>(value));
  });

  // The DestroySelf cheat test follows the entity loop directly, so
  // CheatsEnabled() (which folds its flag into the checksum) runs even when
  // nothing was selected, and a refused order returns without releasing the
  // command id.
  if (commandIssueData.mCommandType == EUnitCommandType::UNITCOMMAND_DestroySelf && !CheatsEnabled()) {
    return;
  }

  if (selectedUnits.Empty()) {
    ReleaseCommandIdIfUnconsumed(mCommandDB, commandIssueData.nextCommandId);
    return;
  }

  (void)IssueCommandToSelectedUnits(this, selectedUnits, commandIssueData, clearQueue);
}

/**
 * Validates command-id ownership, gathers controllable factory units, and
 * issues one shared factory command to every eligible builder.
 */
void Sim::IssueFactoryCommand(
  const BVSet<EntId, EntIdUniverse>& entities,
  const SSTICommandIssueData& commandIssueData,
  const bool clearQueue
)
{
  if (!ValidateNewCommandId(commandIssueData.nextCommandId, "IssueFactoryCommand")) {
    return;
  }

  if (!HasUsablePlaces(commandIssueData)) {
    ReleaseCommandIdIfUnconsumed(mCommandDB, commandIssueData.nextCommandId);
    return;
  }

  // Unlike `IssueCommand`, an entity this command source may not control
  // (out-of-game army, or unauthorised without cheats) abandons the whole order
  // -- straight to the epilogue, nothing issued and no id released. A missing
  // entity or a non-unit is only skipped.
  EntitySetTemplate<Unit> selectedFactories{};
  bool rejected = false;
  entities.ForEachValue([this, &selectedFactories, &rejected](const unsigned int value) {
    if (rejected) {
      return;
    }

    Entity* const entity = FindEntityById(mEntityDB, static_cast<EntId>(value));
    if (!entity) {
      return;
    }
    if (!OkayToMessWith(entity)) {
      rejected = true;
      return;
    }

    if (Unit* const unit = entity->IsUnit(); unit != nullptr) {
      (void)selectedFactories.Add(unit);
    }
  });

  if (rejected) {
    return;
  }

  if (selectedFactories.Empty()) {
    ReleaseCommandIdIfUnconsumed(mCommandDB, commandIssueData.nextCommandId);
    return;
  }

  (void)IssueFactoryCommandToSelectedUnits(this, selectedFactories, commandIssueData, clearQueue);
}

void Sim::IncreaseCommandCount(
  const CmdId cmdId,
  const int count
)
{
  CUnitCommand* command = FindCommandById(mCommandDB, cmdId);
  if (command && OkayToMessWith(command)) {
    command->IncreaseCount(count);
  }
}

void Sim::DecreaseCommandCount(
  const CmdId cmdId,
  const int count
)
{
  CUnitCommand* command = FindCommandById(mCommandDB, cmdId);
  if (command && OkayToMessWith(command)) {
    command->DecreaseCount(count);
  }
}

void Sim::SetCommandTarget(
  const CmdId cmdId,
  const SSTITarget& target
)
{
  CUnitCommand* command = FindCommandById(mCommandDB, cmdId);
  if (!command || !OkayToMessWith(command)) {
    return;
  }

  if (!IsFinitePosition(target.mPos) && SCFA_IsSimFixActive(EScfaSimFix::OrderChecks)) {
    return;
  }

  CAiTarget aiTarget{};
  aiTarget.DecodeFromSSTITarget(target, this);
  command->SetTarget(aiTarget);
}

void Sim::SetCommandType(
  const CmdId cmdId,
  const EUnitCommandType commandType
)
{
  CUnitCommand* command = FindCommandById(mCommandDB, cmdId);
  if (!command || !OkayToMessWith(command)) {
    return;
  }

  // Added in our engine implementation: a new order of this type needs cheats (`IssueCommand`), so a changed one does
  // too.
  if (
    commandType == EUnitCommandType::UNITCOMMAND_DestroySelf && SCFA_IsSimFixActive(EScfaSimFix::OrderChecks) &&
    !CheatsEnabled()
  ) {
    return;
  }

  command->mVarDat.mCmdType = commandType;
  command->mNeedsUpdate = true;
}

void Sim::SetCommandCells(
  const CmdId cmdId,
  const scfa::core::FastVector<SOCellPos>& cells,
  const moho::math::Vector3<float>& targetPosition
)
{
  CUnitCommand* command = FindCommandById(mCommandDB, cmdId);
  if (!command || !OkayToMessWith(command)) {
    return;
  }

  if (!IsFinitePosition(targetPosition) && SCFA_IsSimFixActive(EScfaSimFix::OrderChecks)) {
    return;
  }

  command->mVarDat.mCells.clear();
  command->mVarDat.mCells.reserve(cells.Size());
  for (std::size_t i = 0; i < cells.Size(); ++i) {
    command->mVarDat.mCells.push_back(cells[i]);
  }
  command->mNeedsUpdate = true;

  CAiTarget aiTarget{};
  aiTarget.targetType = EAiTargetType::AITARGET_Ground;
  aiTarget.position = targetPosition;
  aiTarget.targetPoint = -1;
  aiTarget.targetIsMobile = false;
  command->SetTarget(aiTarget);
}

void Sim::RemoveCommandFromUnitQueue(
  const CmdId cmdId,
  const EntId unitId
)
{
  // The unit comes from the sim's entity DB (not from the command's own unit
  // set), and the checks run entity, entity permission, command, command
  // permission -- in that order.
  Entity* const entity = FindEntityById(mEntityDB, unitId);
  CUnitCommand* const command = FindCommandById(mCommandDB, cmdId);
  if (!entity || !OkayToMessWith(entity)) {
    return;
  }
  if (!command || !OkayToMessWith(command)) {
    return;
  }

  Unit* const unit = entity->IsUnit();
  if (!unit || unit->IsDead()) {
    return;
  }

  CUnitCommandQueue* commandQueue = unit->CommandQueue;
  if (commandQueue && commandQueue->FindCommandIndex(command->mConstDat.cmd) != -1) {
    commandQueue->RemoveCommandFromQueue(command);
    return;
  }

  IAiBuilder* const builder = unit->AiBuilder;
  if (!builder) {
    return;
  }

  if (builder->BuilderContainsCommand(command)) {
    builder->BuilderRemoveFactoryCommand(command);
  }
}

/**
 * Parses one or more sim debug command segments, resolves each segment through the global `simcons` registry, applies
 * cheat gating, and dispatches through CSimConCommand virtual handlers.
 */
void Sim::TryParseSimCommand(
  const char* command,
  const moho::math::Vector3<float>& worldPos,
  CArmyImpl* focusArmy,
  EntitySetTemplate<Unit>& selectedUnits
)
{
  const char* const rawCommandText = command ? command : "";
  fa::string remaining(rawCommandText);
  moho::math::Vector3<float>* const mutableWorldPos = const_cast<moho::math::Vector3<float>*>(&worldPos);

  while (!remaining.empty()) {
    // The console's own parser, which splits on spaces and tabs only. A line break stays
    // in its token, so multi-line SimLua code keeps its lines and a `--` comment ends
    // where its line does.
    fa::vector<fa::string> tokens;
    fa::string nextCommandChain;
    CON_ParseCommand(remaining.c_str(), tokens, nextCommandChain);

    CSimConCommand::ParsedCommandArgs parsedCommand;
    parsedCommand.reserve(tokens.size());
    for (const fa::string& token : tokens) {
      parsedCommand.push_back(token.to_std());
    }

    if (!parsedCommand.empty()) {
      CSimConCommand* const simCommand = FindSimConCommand(parsedCommand.front());
      if (!simCommand) {
        Printf(
          "No such sim command '%s' [invoked by %s]", parsedCommand.front().c_str(), GetCurrentCommandSourceName()
        );
      } else {
        const bool requiresCheat = simCommand->mAllowWithoutCheats == 0;
        if (requiresCheat && !CheatsEnabled()) {
          return;
        }

        if (requiresCheat) {
          const fa::string commandText = CON_UnparseCommand(tokens);
          Printf("%s: %s", GetCurrentCommandSourceName(), commandText.c_str());
        }

        try {
          (void)simCommand->Run(this, &parsedCommand, mutableWorldPos, focusArmy, &selectedUnits);
        } catch (const std::exception& ex) {
          const char* const errorText = ex.what() ? ex.what() : "<unknown>";
          scfa::Warnf("failed to run sim console command %s: %s", rawCommandText, errorText);

          if (requiresCheat) {
            Printf("failed to run sim console command %s: %s", rawCommandText, errorText);
          }
        }
      }
    }

    remaining = nextCommandChain;
  }
}

/**
 * Collects selected units into a temporary entity-set payload and forwards the
 * parsed command line through the sim debug parser chain.
 */
void Sim::ExecuteDebugCommand(
  const char* command,
  const moho::math::Vector3<float>& worldPos,
  const uint32_t focusArmy,
  const BVSet<EntId, EntIdUniverse>& entities
)
{
  EntitySetTemplate<Unit> selectedUnits{};
  InitSimDebugEntitySet(selectedUnits);

  auto appendSelectedUnit = [this, &selectedUnits](const EntId entId) {
    Entity* entity = FindEntityById(mEntityDB, entId);
    if (!entity) {
      return;
    }

    Unit* unit = entity->IsUnit();
    if (!unit) {
      return;
    }

    (void)selectedUnits.Add(unit);
  };

  entities.ForEachValue([&appendSelectedUnit](const unsigned int value) {
    appendSelectedUnit(static_cast<EntId>(value));
  });

  CArmyImpl* focusArmyPtr = nullptr;
  if (focusArmy < mArmiesList.size()) {
    focusArmyPtr = mArmiesList[focusArmy];
  }

  TryParseSimCommand(command, worldPos, focusArmyPtr, selectedUnits);
  DestroySimDebugEntitySet(selectedUnits);
}

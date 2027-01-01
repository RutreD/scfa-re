// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "CUnitCommand.h"
#include <utility>
#include <algorithm>
#include <cmath>

#include <cstdio>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <typeinfo>

#include "scfa/core/containers/ArchiveSerialization.h"
#include "scfa/core/containers/ReadArchive.h"
#include "scfa/core/containers/WriteArchive.h"
#include "scfa/core/reflection/Reflection.h"
#include "moho/ai/CAiFormationInstance.h"
#include "moho/ai/CAiFormationDBImpl.h"
#include "moho/ai/IFormationInstanceCountedPtrReflection.h"
#include "moho/command/CCommandDb.h"
#include "moho/command/SSTICommandIssueData.h"
#include "moho/entity/Entity.h"
#include "moho/entity/REntityBlueprint.h"
#include "moho/entity/REntityBlueprintTypeInfo.h"
#include "moho/lua/CScrLuaObjectFactory.h"
#include "moho/misc/CountedObject.h"
#include "moho/misc/StatItem.h"
#include "moho/misc/Stats.h"
#include "moho/misc/WeakPtr.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/sim/FafGameVersion.h"
#include "moho/sim/CArmyImpl.h"
#include "moho/sim/ReconBlip.h"
#include "moho/sim/Sim.h"
#include "moho/sim/SimDriver.h"
#include "moho/unit/CUnitCommandWeakPtrReflection.h"
#include "moho/unit/CUnitCommandQueue.h"
#include "moho/unit/ECommandEvent.h"
#include "moho/unit/core/UnitWeakPtrReflection.h"
#include "moho/unit/core/SUnitConstructionParams.h"
#include "moho/unit/core/Unit.h"
#include "moho/unit/UnitTickStamps.h"

using namespace moho;

namespace
{

  /**
   * Reflection-mediated downcast of a blueprint reference to `RUnitBlueprint`.
   * Returns null when the blueprint is not a unit blueprint.
   */
  [[nodiscard]] const RUnitBlueprint* AsUnitBlueprint(
    REntityBlueprint* const blueprint
  )
  {
    scfa::RRef blueprintRef{};
    blueprintRef = scfa::MakeRRef<moho::REntityBlueprint>(blueprint);

    const scfa::RRef unitRef = scfa::REF_UpcastPtr(blueprintRef, scfa::RTypeOf<RUnitBlueprint>());
    return static_cast<const RUnitBlueprint*>(unitRef.mObj);
  }

  /**
   * True when `queued` is the blueprint the unit currently described by
   * `current` upgrades into.
   */
  [[nodiscard]] bool ContinuesUpgradeChain(
    const RUnitBlueprint& current,
    const RUnitBlueprint& queued
  )
  {
    if (!queued.General.SeedUnit.name.empty()) {
      return _stricmp(current.mBlueprintId.c_str(), queued.General.SeedUnit.name.c_str()) == 0;
    }

    // Added in our engine implementation: a unit with more than one upgrade names only one in `UpgradesTo`; the others
    // name it in `UpgradesFrom`, which is what starts them.
    if (
      _stricmp(queued.General.UpgradesFrom.name.c_str(), current.mBlueprintId.c_str()) == 0 &&
      SCFA_IsSimFixActive(EScfaSimFix::UnitRuleFixes)
    ) {
      return true;
    }

    return _stricmp(current.General.UpgradesTo.name.c_str(), queued.mBlueprintId.c_str()) == 0;
  }

  /**
   * Categories the unit can still build once it has become `blueprint`: the army's buildable filter narrowed to that
   * blueprint's build categories, minus whatever the unit's own attributes restrict.
   */
  [[nodiscard]] EntityCategorySet BuildableAfterBecoming(
    const RUnitBlueprint& blueprint,
    const EntityCategorySet& armyBuildable,
    const EntityCategorySet& restrictions
  )
  {
    EntityCategorySet narrowed{};
    (void)EntityCategory::Mul(&narrowed, &armyBuildable, &blueprint.Economy.CategoryCache);

    EntityCategorySet reachable{};
    (void)EntityCategory::Sub(&reachable, &narrowed, &restrictions);
    return reachable;
  }

  /**
   * Revalidates a unit's queued build and upgrade orders after its upgrade chain changed, and drops the ones that are
   * no longer reachable.
   */
  void PruneQueuedCommandsInvalidatedByUpgradeChange(
    CUnitCommandQueue& queue
  )
  {
    Unit* const unit = queue.mUnit;
    const RUnitBlueprint* blueprint = unit->GetBlueprint();
    const EntityCategorySet& armyBuildable = unit->ArmyRef->mVarDat.mCategoryFilterSet;
    const EntityCategorySet& restrictions = std::as_const(*unit).GetAttributes().restrictionCategory;

    EntityCategorySet reachable = BuildableAfterBecoming(*blueprint, armyBuildable, restrictions);

    fa::vector<CUnitCommand*> unreachableCommands{};

    for (const WeakPtr<CUnitCommand>& slot : queue.mCommandVec) {
      CUnitCommand* const command = slot.GetObjectPtr();
      const EUnitCommandType commandType = command->mVarDat.mCmdType;

      if (commandType < EUnitCommandType::UNITCOMMAND_BuildFactory) {
        continue;
      }

      if (commandType <= EUnitCommandType::UNITCOMMAND_BuildMobile) {
        if (!EntityCategory::HasBlueprint(command->mConstDat.blueprint, &reachable)) {
          unreachableCommands.push_back(command);
        }
        continue;
      }

      if (commandType != EUnitCommandType::UNITCOMMAND_Upgrade) {
        continue;
      }

      const RUnitBlueprint* const queued = AsUnitBlueprint(command->mConstDat.blueprint);
      if (queued == nullptr || !ContinuesUpgradeChain(*blueprint, *queued)) {
        unreachableCommands.push_back(command);
        continue;
      }

      // This upgrade still applies, so the rest of the queue is judged against
      // what the unit becomes here.
      blueprint = queued;
      const EntityCategorySet unlocked = BuildableAfterBecoming(*queued, armyBuildable, restrictions);
      (void)EntityCategory::Add(&reachable, &unlocked);
    }

    for (CUnitCommand* const command : unreachableCommands) {
      command->RemoveUnit(queue.mUnit, queue.mCommandVec);
      queue.MarkNeedsRefresh();
    }
  }

  /**
   * Returns cached `CUnitCommand` metatable object from Lua object-factory
   * storage.
   */
  [[nodiscard]] LuaPlus::LuaObject GetUnitCommandFactory(
    LuaPlus::LuaState* const state
  )
  {
    return CScrLuaMetatableFactory<CUnitCommand>::Instance().Get(state);
  }

  constexpr std::uint32_t kNoTargetEntityId = 0xF0000000u;

  [[nodiscard]] scfa::RType* ResolveBroadcasterCommandEventType()
  {
    static scfa::RType* sType = nullptr;
    if (!sType) {
      sType = register_Broadcaster_ECommandEvent_RType();
      if (!sType) {
        sType = scfa::LookupRType(typeid(Broadcaster<ECommandEvent>));
      }
    }
    return sType;
  }

  [[nodiscard]] scfa::RType* ResolveWeakPtrCUnitCommandVectorType()
  {
    static scfa::RType* sType = nullptr;
    if (!sType) {
      sType = scfa::LookupRType(typeid(fa::vector<WeakPtr<CUnitCommand>>));
      if (!sType) {
        sType = register_WeakPtr_CUnitCommand_VectorType_00();
      }
    }
    return sType;
  }

  [[nodiscard]] scfa::RType* ResolveWeakPtrUnitType()
  {
    scfa::RType* sType = WeakPtr<Unit>::sType;
    if (!sType) {
      sType = scfa::LookupRType(typeid(WeakPtr<Unit>));
      if (!sType) {
        sType = register_WeakPtr_Unit_Type_00();
      }
      WeakPtr<Unit>::sType = sType;
    }
    return sType;
  }

  [[nodiscard]] scfa::RType* ResolveCountedPtrIFormationInstanceType()
  {
    scfa::RType* sType = CountedPtr<IFormationInstance>::sType;
    if (!sType) {
      register_IFormationInstanceCountedPtrReflection();
      sType = scfa::LookupRType(typeid(CountedPtr<IFormationInstance>));
      CountedPtr<IFormationInstance>::sType = sType;
    }
    return sType;
  }

  /**
   * The serializer works on the `Broadcaster` secondary base. So this is a base
   * cast, not pointer arithmetic -- let the compiler compute the adjustment.
   */
  [[nodiscard]] void* BroadcasterSubobjectPtr(
    CUnitCommand* const command
  ) noexcept
  {
    return static_cast<Broadcaster<ECommandEvent>*>(command);
  }

} // namespace

namespace moho
{
  /**
   * Initializes one published-command descriptor from issue-data lanes (`nextCommandId`, orientation/aux scalars,
   * blueprint, and Lua-object lexical payload).
   */
  SSTICommandConstantData* InitializePublishedCommandDescriptorFromIssueData(
    SSTICommandConstantData* const destination,
    const SSTICommandIssueData* const issueData
  )
  {
    destination->cmd = issueData->nextCommandId;
    destination->mFormationScriptIndex = static_cast<std::int32_t>(issueData->unk38);
    destination->origin = issueData->mOri;
    destination->unk1 = issueData->unk4C;
    destination->blueprint = static_cast<REntityBlueprint*>(issueData->mBlueprint);
    destination->unk2 = SCR_ToString(issueData->mObject);
    return destination;
  }
  /**
   * Resolves the ferry beacon this command spawned.
   */
  Unit* CUnitCommand::GetFerryBeacon() const
  {
    return mUnit.GetObjectPtr();
  }

} // namespace moho

namespace
{

  /**
   * Copies one published-command descriptor lane (`SSTICommandConstantData`)
   * including legacy string payload.
   */
  void CopyPublishedCommandDescriptor(
    SSTICommandConstantData& destination,
    const SSTICommandConstantData& source
  )
  {
    destination.cmd = source.cmd;
    destination.mFormationScriptIndex = source.mFormationScriptIndex;
    destination.origin = source.origin;
    destination.unk1 = source.unk1;
    destination.blueprint = source.blueprint;
    destination.unk2 = source.unk2;
  }

  /**
   * Appends one command descriptor record into sync publication output. On partial-fill failure (e.g. string allocation
   * throw).
   */
  void AppendPublishedCommandDescriptor(
    fa::vector<SSTICommandConstantData>& descriptors,
    const SSTICommandConstantData& descriptor
  )
  {
    descriptors.push_back(descriptor);
  }

  /**
   * Builds one published-command packet from command id and variable payload.
   */
  [[nodiscard]] SSyncPublishedCommandPacket BuildPublishedCommandPacket(
    const CmdId commandId,
    const SSTICommandVariableData& variableData
  )
  {
    SSyncPublishedCommandPacket packet{};
    packet.commandId = commandId;
    packet.variableData = variableData;
    return packet;
  }

  /**
   * Appends one published-command packet into sync publication output.
   */
  void AppendPublishedCommandPacket(
    fa::vector<SSyncPublishedCommandPacket>& packets,
    const SSyncPublishedCommandPacket& packet
  )
  {
    packets.push_back(packet);
  }

  void ReleaseIntrusiveRefcountedObject(
    CountedObject*& object
  )
  {
    if (!object) {
      return;
    }

    (void)object->ReleaseReference();
    object = nullptr;
  }

  /**
   * Rebinds one intrusive counted formation pointer slot, releasing previous
   * ownership and add-refing the new pointee when non-null.
   */
  void AssignFormationInstanceRef(
    CAiFormationInstance*& slot,
    CAiFormationInstance* const value
  ) noexcept
  {
    if (slot == value) {
      return;
    }

    if (slot != nullptr) {
      auto* const previous = static_cast<CountedObject*>(slot);
      (void)previous->ReleaseReference();
    }

    slot = value;

    if (slot != nullptr) {
      auto* const current = static_cast<CountedObject*>(slot);
      current->AddReference();
    }
  }

  void CopyIssueDataToVariablePayload(
    const SSTICommandIssueData& issueData,
    SSTICommandVariableData& variableData
  )
  {
    variableData = SSTICommandVariableData(issueData);
  }

} // namespace

/**
 * Default-initializes one command instance used by serializer construct flow.
 */
CUnitCommand::CUnitCommand()
  : CScriptObject()
  , mSim(nullptr)
  , mConstDat{}
  , mVarDat{}
  , mUnitSet{}
  , mFormationInstance(nullptr)
  , mTarget{}
  , mInstanceSerial(0)
  , mHasPublishedCommandEvent(false)
  , mNeedsUpdate(true)
  , mFactoryIssued(false)
  , mCoordinatingOrders{}
  , mCoordinationReady(false)
  , mUnit()
  , mArgs()
{
  mConstDat.cmd = -1;
  mConstDat.mFormationScriptIndex = -1;
  mConstDat.origin = moho::math::Quaternionf{1.0f, 0.0f, 0.0f, 0.0f};
  mConstDat.unk1 = 0.0f;
  mConstDat.blueprint = nullptr;
  mConstDat.unk2 = fa::string{};

  mVarDat = SSTICommandVariableData{};

  mTarget.targetType = EAiTargetType::AITARGET_None;
  mTarget.targetEntity.ClearLinkState();
  mTarget.position = moho::math::Vector3f{0.0f, 0.0f, 0.0f};
  mTarget.targetPoint = -1;
  mTarget.targetIsMobile = false;
}

/**
 * Initializes one command from issue payload lanes, updates sim command
 * digest/counter state, and links coordinating-order relationships.
 */
CUnitCommand::CUnitCommand(
  Sim* const sim,
  const SSTICommandIssueData& issueData
)
  : CUnitCommand(sim, issueData, issueData.nextCommandId)
{}

/**
 * Initializes one command from issue payload lanes, updates sim command digest/counter state, and links
 * coordinating-order relationships, using the resolved command id passed by command-db allocation paths. A command is a
 * script object with its own Lua self, and that is what every `IssueXxx` binding hands back to Lua.
 */
CUnitCommand::CUnitCommand(
  Sim* const sim,
  const SSTICommandIssueData& issueData,
  const CmdId resolvedCommandId
)
  : CScriptObject(
      GetUnitCommandFactory(sim != nullptr ? sim->mLuaState : nullptr),
      LuaPlus::LuaObject{},
      LuaPlus::LuaObject{},
      LuaPlus::LuaObject{}
    )
  , mSim(sim)
  , mConstDat{}
  , mVarDat{}
  , mUnitSet{}
  , mFormationInstance(nullptr)
  , mTarget{}
  , mInstanceSerial(0)
  , mHasPublishedCommandEvent(false)
  , mNeedsUpdate(true)
  , mFactoryIssued(false)
  , mCoordinatingOrders{}
  , mCoordinationReady(false)
  , mUnit()
  , mArgs(issueData.mObject)
{
  (void)InitializePublishedCommandDescriptorFromIssueData(&mConstDat, &issueData);
  mConstDat.cmd = resolvedCommandId;

  CopyIssueDataToVariablePayload(issueData, mVarDat);
  mTarget.DecodeFromSSTITarget(issueData.mTarget, sim);

  if (!sim) {
    return;
  }

  const std::uint32_t commandSerial = sim->mNextCommandSerial;
  sim->mNextCommandSerial = commandSerial + 1u;
  mInstanceSerial = static_cast<CmdId>(commandSerial);

  sim->Logf("Creating command 0x%08x, type=%d\n", mConstDat.cmd, static_cast<int>(mVarDat.mCmdType));
  sim->mContext.Update(&mConstDat.cmd, sizeof(mConstDat.cmd));
  const std::int32_t commandTypeValue = std::to_underlying(mVarDat.mCmdType);
  sim->mContext.Update(&commandTypeValue, sizeof(commandTypeValue));

  if (!sim->mCommandDB || issueData.unk04 == -1) {
    return;
  }

  const auto it = sim->mCommandDB->commands.find(static_cast<CmdId>(issueData.unk04));
  if (it == sim->mCommandDB->commands.end()) {
    return;
  }

  CUnitCommand* const coordinatingCommand = it->second;
  if (!coordinatingCommand) {
    return;
  }

  const fa::vector<WeakPtr<CUnitCommand>> coordinatingPeers = coordinatingCommand->GetCoordinatingOrdersSnapshot();
  for (const WeakPtr<CUnitCommand>& peerWeak : coordinatingPeers) {
    CUnitCommand* const peer = peerWeak.GetObjectPtr();
    if (!peer || peer == this) {
      continue;
    }

    peer->CoordinateWith(this);
    CoordinateWith(peer);
  }

  coordinatingCommand->CoordinateWith(this);
  CoordinateWith(coordinatingCommand);
}

/**
 * Packs `{this, GetClass()}` as a reflection reference handle.
 */
scfa::RRef CUnitCommand::GetDerivedObjectRef()
{
  scfa::RRef ref{};
  ref.mObj = this;
  ref.mType = StaticGetClass();
  return ref;
}

/**
 * Returns a by-value snapshot of this command's coordinating-order weak links.
 */
fa::vector<WeakPtr<CUnitCommand>> CUnitCommand::GetCoordinatingOrdersSnapshot() const
{
  return mCoordinatingOrders;
}

/**
 * Allocates one command object, runs default constructor lanes, and publishes
 * the result as an unowned construct payload.
 */
void CUnitCommand::MemberConstruct(
  scfa::ReadArchive&,
  const int,
  const scfa::RRef&,
  scfa::SerConstructResult& result
)
{
  result.SetUnowned(scfa::MakeRRef(new CUnitCommand()), 0u);
}

/**
 * Loads reflected base/object lanes and command payload fields, then maps the
 * serialized unit-set lane into command-runtime unit entries.
 */
void CUnitCommand::MemberDeserialize(
  scfa::ReadArchive* const archive,
  const int version
)
{
  if (!archive) {
    return;
  }

  const scfa::RRef ownerRef{};

  if (scfa::RType* const scriptType = scfa::RTypeOf<CScriptObject>()) {
    archive->Read(scriptType, this, ownerRef);
  }

  if (scfa::RType* const broadcasterType = ResolveBroadcasterCommandEventType()) {
    archive->Read(broadcasterType, BroadcasterSubobjectPtr(this), ownerRef);
  }

  (void)archive->ReadPointer(&mSim, &ownerRef);

  if (scfa::RType* const constDataType = scfa::RTypeOf<SSTICommandConstantData>()) {
    archive->Read(constDataType, &mConstDat, ownerRef);
  }

  if (scfa::RType* const variableDataType = scfa::RTypeOf<SSTICommandVariableData>()) {
    archive->Read(variableDataType, &mVarDat, ownerRef);
  }

  if (scfa::RType* const unitSetType = scfa::RTypeOf<EntitySetTemplate<Unit>>()) {
    archive->Read(unitSetType, &mUnitSet, ownerRef);
  }

  if (scfa::RType* const formationType = ResolveCountedPtrIFormationInstanceType()) {
    // The reflected descriptor is `RCountedPtrType<IFormationInstance>`, so no
    // `CountedPtr` temporary is constructed or destroyed around either call.
    // The reference `RCountedPtrType::SerLoad` takes is the one that transfers
    // straight into `mFormationInstance`.
    IFormationInstance* formation = nullptr;
    archive->Read(formationType, &formation, ownerRef);
    mFormationInstance = static_cast<CAiFormationInstance*>(formation);
  }

  if (scfa::RType* const targetType = scfa::RTypeOf<CAiTarget>()) {
    archive->Read(targetType, &mTarget, ownerRef);
  }

  std::uint32_t instanceSerial = 0u;
  archive->ReadUInt(&instanceSerial);
  mInstanceSerial = static_cast<CmdId>(instanceSerial);

  archive->ReadBool(&mFactoryIssued);

  if (scfa::RType* const coordinatingOrdersType = ResolveWeakPtrCUnitCommandVectorType()) {
    archive->Read(coordinatingOrdersType, &mCoordinatingOrders, ownerRef);
  }

  archive->ReadBool(&mCoordinationReady);

  if (version >= 1) {
    if (scfa::RType* const weakUnitType = ResolveWeakPtrUnitType()) {
      archive->Read(weakUnitType, &mUnit, ownerRef);
    }
  }

  if (version >= 2) {
    if (scfa::RType* const luaObjectType = scfa::RTypeOf<LuaPlus::LuaObject>()) {
      archive->Read(luaObjectType, &mArgs, ownerRef);
    }
  }
}

/**
 * Saves reflected base/object lanes and command payload fields, serializing
 * the command-unit set through legacy `EntitySetTemplate<Unit>` RTTI lanes.
 */
void CUnitCommand::MemberSerialize(
  scfa::WriteArchive* const archive,
  const int version
)
{
  if (!archive) {
    return;
  }

  const scfa::RRef ownerRef{};

  if (scfa::RType* const scriptType = scfa::RTypeOf<CScriptObject>()) {
    archive->Write(scriptType, this, ownerRef);
  }

  if (scfa::RType* const broadcasterType = ResolveBroadcasterCommandEventType()) {
    archive->Write(broadcasterType, BroadcasterSubobjectPtr(this), ownerRef);
  }

  if (scfa::RType* const simType = scfa::RTypeOf<Sim>()) {
    const scfa::RRef simRef = scfa::MakeDerivedRef(mSim, simType);
    scfa::WriteRawPointer(archive, simRef, scfa::TrackedPointerState::Unowned, ownerRef);
  }

  if (scfa::RType* const constDataType = scfa::RTypeOf<SSTICommandConstantData>()) {
    archive->Write(constDataType, &mConstDat, ownerRef);
  }

  if (scfa::RType* const variableDataType = scfa::RTypeOf<SSTICommandVariableData>()) {
    archive->Write(variableDataType, &mVarDat, ownerRef);
  }

  if (scfa::RType* const unitSetType = scfa::RTypeOf<EntitySetTemplate<Unit>>()) {
    archive->Write(unitSetType, &mUnitSet, ownerRef);
  }

  // Bare pointer slot, as on the load side above -- the save path takes no
  // reference either.
  IFormationInstance* formation = mFormationInstance;
  if (scfa::RType* const formationType = ResolveCountedPtrIFormationInstanceType()) {
    archive->Write(formationType, &formation, ownerRef);
  }

  if (scfa::RType* const targetType = scfa::RTypeOf<CAiTarget>()) {
    archive->Write(targetType, &mTarget, ownerRef);
  }

  archive->WriteUInt(static_cast<unsigned int>(mInstanceSerial));
  archive->WriteBool(mFactoryIssued);

  if (scfa::RType* const coordinatingOrdersType = ResolveWeakPtrCUnitCommandVectorType()) {
    archive->Write(coordinatingOrdersType, &mCoordinatingOrders, ownerRef);
  }

  archive->WriteBool(mCoordinationReady);

  if (version >= 1) {
    if (scfa::RType* const weakUnitType = ResolveWeakPtrUnitType()) {
      archive->Write(weakUnitType, &mUnit, ownerRef);
    }
  }

  if (version >= 2) {
    if (scfa::RType* const luaObjectType = scfa::RTypeOf<LuaPlus::LuaObject>()) {
      archive->Write(luaObjectType, &mArgs, ownerRef);
    }
  }
}

/**
 * Adds `unit` into this command's unit-set and inserts this command weak-ref into `queue` at `index` (negative index
 * inserts relative to queue end). A negative index is `index + size() + 1`; nothing clamps it into range.
 */
void CUnitCommand::AddUnit(
  Unit* const unit,
  fa::vector<WeakPtr<CUnitCommand>>& queue,
  const int index
)
{
  if (!unit || unit->IsDead() || unit->DestroyQueued()) {
    return;
  }

  if (!mUnitSet.Add(unit).second) {
    return;
  }

  mNeedsUpdate = true;
  int insertIndex = index;
  if (insertIndex < 0) {
    insertIndex += static_cast<int>(queue.size()) + 1;
  }
  queue.insert(queue.begin() + insertIndex, WeakPtr<CUnitCommand>(this));

  if (mFormationInstance) {
    mFormationInstance->AddUnit(unit);
  }
}

/**
 * Adds one live unit into this command's unit-set and formation lanes without
 * mutating any external command queue.
 */
void CUnitCommand::AddUnit(
  Unit* const unit
)
{
  if (!unit || unit->IsDead() || unit->DestroyQueued()) {
    return;
  }

  if (!mUnitSet.Add(unit).second) {
    return;
  }

  mNeedsUpdate = true;

  if (mFormationInstance) {
    mFormationInstance->AddUnit(unit);
  }
}

/**
 * Removes `unit` from this command's unit-set and removes this command weak-ref from the provided queue. The queue
 * entry is `erase(std::find(begin, end, this))`, with no test for a miss:
 */
void CUnitCommand::RemoveUnit(
  Unit* const unit,
  fa::vector<WeakPtr<CUnitCommand>>& queue
)
{
  if (!mUnitSet.Remove(unit)) {
    return;
  }

  mNeedsUpdate = true;

  if (mFormationInstance) {
    mFormationInstance->RemoveUnit(unit);
    if (mFormationInstance && mFormationInstance->UnitCount() == 0) {
      CountedObject* formationObject = static_cast<CountedObject*>(mFormationInstance);
      ReleaseIntrusiveRefcountedObject(formationObject);
      mFormationInstance = nullptr;
      UNIT_NoteInputObject(this);
    }
  }

  queue.erase(std::find(queue.begin(), queue.end(), this));
}

/**
 * Removes `unit` from this command's unit-set without touching queue links.
 */
void CUnitCommand::RemoveUnit(
  Unit* const unit
)
{
  if (!mUnitSet.Remove(unit)) {
    return;
  }

  mNeedsUpdate = true;

  if (mFormationInstance) {
    mFormationInstance->RemoveUnit(unit);
    if (mFormationInstance && mFormationInstance->UnitCount() == 0) {
      CountedObject* formationObject = static_cast<CountedObject*>(mFormationInstance);
      ReleaseIntrusiveRefcountedObject(formationObject);
      mFormationInstance = nullptr;
      UNIT_NoteInputObject(this);
    }
  }
}

/**
 * Removes one unit from the active formation lane and releases the formation
 * instance when that lane becomes empty.
 */
void CUnitCommand::FormRemoveUnit(
  Unit* const unit,
  CUnitCommand* const command
)
{
  if (!command) {
    return;
  }

  CAiFormationInstance* const formationInstance = command->mFormationInstance;
  if (!formationInstance) {
    return;
  }

  formationInstance->RemoveUnit(unit);
  if (formationInstance->UnitCount() != 0) {
    return;
  }

  CountedObject* formationObject = static_cast<CountedObject*>(formationInstance);
  ReleaseIntrusiveRefcountedObject(formationObject);
  command->mFormationInstance = nullptr;
  UNIT_NoteInputObject(command);
}

/**
 * Returns the current focus entity from the target weak-link lane.
 */
Entity* CUnitCommand::GetFocus(
  CUnitCommand* const command
)
{
  if (!command) {
    return nullptr;
  }

  return command->mTarget.targetEntity.GetObjectPtr();
}

/**
 * Resolves the focused entity to a live unit pointer when available.
 */
Unit* CUnitCommand::GetTarget(
  CUnitCommand* const command
)
{
  Entity* const focus = GetFocus(command);
  return focus ? focus->IsUnit() : nullptr;
}

/**
 * Returns true when this command has at least one coordinating-order link.
 */
bool CUnitCommand::IsCoordinating() const
{
  return !mCoordinatingOrders.empty();
}

/**
 * Returns true when this command's done flag is set and all resolved
 * coordinating-order peers are done as well.
 */
bool CUnitCommand::IsDone() const
{
  if (mCoordinatingOrders.empty()) {
    return true;
  }

  if (!mCoordinationReady) {
    return false;
  }

  for (const WeakPtr<CUnitCommand>& commandRef : mCoordinatingOrders) {
    CUnitCommand* const command = commandRef.GetObjectPtr();
    if (command != nullptr && !command->mCoordinationReady) {
      return false;
    }
  }

  return true;
}

/**
 * Returns the active formation instance when `unit` already belongs to it.
 */
CAiFormationInstance* CUnitCommand::InFormation(
  Unit* const unit,
  CUnitCommand* const command
)
{
  if (!command || !unit) {
    return nullptr;
  }

  CAiFormationInstance* const formationInstance = command->mFormationInstance;
  if (!formationInstance || !formationInstance->Contains(unit, true)) {
    return nullptr;
  }

  return formationInstance;
}

/**
 * Resolves the command position used by formation and non-formation move
 * dispatch paths.
 */
SOCellPos* CUnitCommand::GetPosition(
  CUnitCommand* const command,
  Unit* const unit,
  SOCellPos* const dest
)
{
  if (!command || !unit || !dest) {
    return dest;
  }

  CAiFormationInstance* const formationInstance = command->mFormationInstance;
  if (command->mUnitSet.mVec.size() <= 1u || !formationInstance) {
    const moho::math::Vector3f targetPos = command->mTarget.GetTargetPosGun(false);
    const SFootprint& footprint = unit->GetFootprint();
    dest->x = static_cast<std::int32_t>(std::lrintf(targetPos.x - (static_cast<float>(footprint.mSizeX) * 0.5f)));
    dest->z = static_cast<std::int32_t>(std::lrintf(targetPos.z - (static_cast<float>(footprint.mSizeZ) * 0.5f)));
    return dest;
  }

  (void)formationInstance->GetAdjustedFormationPosition(dest, unit, nullptr);
  return dest;
}

/**
 * Keeps formation membership in sync for multi-unit commands, adds units to existing formations when appropriate, and
 * creates a new formation instance when the command first needs one.
 */
void CUnitCommand::Move(
  Unit* const unit,
  CUnitCommand* const command
)
{
  if (!unit || !command) {
    return;
  }

  if (command->mUnitSet.mVec.size() <= 1u || command->mConstDat.mFormationScriptIndex < 0) {
    return;
  }

  CAiFormationInstance* const formationInstance = command->mFormationInstance;
  if (formationInstance && !formationInstance->Contains(unit, true) && !unit->IsDead() && !unit->DestroyQueued()) {
    formationInstance->AddUnit(unit);
    return;
  }

  if (command->mFormationInstance != nullptr) {
    return;
  }

  CAiFormationDBImpl* const formationDb = command->mSim ? command->mSim->mFormationDB : nullptr;
  if (!formationDb) {
    return;
  }

  // The formation bucket is chosen from the command unit set's composition (air
  // / non-air / mixed) inside GetScriptName -- not from a single unit's layer
  // -- so pass the unit set directly.
  const char* const scriptName =
    formationDb->GetScriptName(command->mConstDat.mFormationScriptIndex, &command->mUnitSet);
  if (!scriptName) {
    return;
  }

  const moho::math::Vector3f targetPos = command->mTarget.GetTargetPosGun(false);

  SCoordsVec2 formationCenter{};
  formationCenter.x = targetPos.x;
  formationCenter.z = targetPos.z;
  // The formation is built straight from the command's unit set.
  CAiFormationInstance* const newFormation = formationDb->NewFormation(
    &command->mUnitSet,
    scriptName,
    &formationCenter,
    command->mConstDat.origin.x,
    command->mConstDat.origin.y,
    command->mConstDat.origin.z,
    command->mConstDat.origin.w,
    static_cast<int>(command->mVarDat.mCmdType)
  );
  if (!newFormation) {
    return;
  }

  AssignFormationInstanceRef(command->mFormationInstance, newFormation);
  UNIT_NoteInputObject(command);
  if (command->mFormationInstance != nullptr) {
    command->mFormationInstance->SetScale(command->mConstDat.unk1);
  }
}

/**
 * Adds `amount` to a factory build command's repeat count, raising the high-water `mMaxCount` when the new total
 * exceeds it, and flags the command for republication.
 */
void CUnitCommand::IncreaseCount(
  const int amount
)
{
  if (amount <= 0 || mVarDat.mCmdType != EUnitCommandType::UNITCOMMAND_BuildFactory) {
    return;
  }

  const int newCount = mVarDat.mCount + amount;

  mVarDat.mCount = newCount;
  if (newCount > mVarDat.mMaxCount) {
    mVarDat.mMaxCount = newCount;
  }

  mNeedsUpdate = true;
}

/**
 * Takes `amount` off the command's repeat count and retires the command when nothing is left to repeat. Unlike
 * `IncreaseCount` this runs for every command type, not just factory builds.
 */
void CUnitCommand::DecreaseCount(
  const int amount
)
{
  // Captured before the teardown below can run: the type is what decides
  // whether the queue needs re-pruning, and callers may free this command.
  const EUnitCommandType commandType = mVarDat.mCmdType;

  int newCount = 0;
  if (amount >= 0) {
    newCount = mVarDat.mCount - amount;
    if (newCount < 0) {
      newCount = 0;
    }
  }

  mVarDat.mCount = newCount;
  mNeedsUpdate = true;

  if (newCount != 0) {
    return;
  }

  // Iterate a copy: RemoveCommandFromQueue mutates the command's own unit set.
  fa::vector<Entity*> assignedUnits{};
  assignedUnits.reserve(mUnitSet.mVec.size());
  for (Entity* const entry : mUnitSet.mVec) {
    assignedUnits.push_back(entry);
  }

  for (Entity* const entry : assignedUnits) {
    Unit* const unit = static_cast<Unit*>(entry);
    if (unit == nullptr || !unit->CommandQueue->RemoveCommandFromQueue(this)) {
      continue;
    }

    if (commandType == EUnitCommandType::UNITCOMMAND_Upgrade) {
      PruneQueuedCommandsInvalidatedByUpgradeChange(*unit->CommandQueue);
      unit->mVarDat.mRequestRefreshUI = 1;
    }
  }
}

/**
 * Replaces command target payload, republishes serialized target data, marks command state dirty, recentres the
 * command's formation on the new target, then emits one command-event broadcast.
 */
void CUnitCommand::SetTarget(
  const CAiTarget& target
)
{
  mTarget = target;
  mTarget.EncodeToSSTITarget(mVarDat.mTarget1);
  mNeedsUpdate = true;

  if (mFormationInstance != nullptr) {
    const moho::math::Vector3f targetPos = mTarget.GetTargetPosGun(false);
    mFormationInstance->SetCoords(SCoordsVec2{targetPos.x, targetPos.z});
  }

  BroadcastEvent(static_cast<ECommandEvent>(0));
}

/**
 * Runs `CUnitCommand` teardown.
 */
CUnitCommand::~CUnitCommand()
{
  DestroyInternal();
}

/**
 * Performs CUnitCommand teardown: unlinks intrusive nodes, releases coordinating-order/formation references, clears
 * command-unit vectors, and resets command-owned transient payload storage.
 */
void CUnitCommand::DestroyInternal()
{
  UNIT_NoteInputObject(this);
  // The ferry beacon this command spawned. The overlay this replaced
  // read the lane as a `WeakPtr<Entity>`, which handed `Destroy` the `Unit`
  // address itself, eight bytes short of the `Entity` subobject.
  if (Unit* const beacon = mUnit.GetObjectPtr(); beacon != nullptr) {
    beacon->Destroy();
    mUnit.UnlinkFromOwnerChain();
  }

  // The retire call is the one that matters outside this object: it drops the
  // command from `CCommandDB::commands` and queues its id into
  // `pendingReleasedCmdIds`, which the next `PublishSyncData` hands to the UI
  // as `SSyncData::mPendingReleasedCommandIds`. `CWldSession::DoBeat` turns
  // that list into `DeleteCommandIssueHelpers`, which is the *only* thing that
  // ever removes a `UserCommandIssueHelper` from the client's command map.
  const CmdId commandId = static_cast<CmdId>(mConstDat.cmd);
  mSim->Logf("Deleting command 0x%08x\n", commandId);
  mSim->mContext.Update(&commandId, sizeof(commandId));
  mSim->mCommandDB->RemoveCmd(commandId);

  mArgs = LuaPlus::LuaObject{};

  // Coordinating-order vector storage (8-byte owner-link elements).
  mCoordinatingOrders = fa::vector<WeakPtr<CUnitCommand>>{};

  // Unlink `mTarget`'s entity weak link.
  mTarget.targetEntity.UnlinkFromOwnerChain();

  // Intrusive-refcounted formation object.
  if (mFormationInstance != nullptr) {
    CountedObject* formationObject = mFormationInstance;
    ReleaseIntrusiveRefcountedObject(formationObject);
    mFormationInstance = nullptr;
  }

  // Command unit-set vector payload.
  mUnitSet.mVec = scfa::core::FastVectorN<Entity*, 4>{};

  // Legacy fa::string payload in constant command data.
  mConstDat.unk2 = fa::string{};

  // `mUnitSet`'s list node and the `Broadcaster` base are
  // ordinary ring nodes, destroyed by their own `~TDatListItem` after this
  // body. They used to be "unlinked" here as weak-owner slots, which walked the
  // command's listener ring as if it were a weak chain and then nulled both
  // words.
}

/**
 * Rebuilds published command-event membership from the live command-unit set
 * and toggles publish state for empty/non-empty results.
 */
void CUnitCommand::RefreshPublishedCommandEvent(
  const bool forceRefresh,
  SSyncData* const syncData
)
{
  if (!mNeedsUpdate && !forceRefresh) {
    return;
  }

  mNeedsUpdate = false;
  auto& publishedUnitEntityIds = mVarDat.mEntIds;

  if (mUnitSet.mVec.empty()) {
    if (mHasPublishedCommandEvent) {
      if (syncData) {
        syncData->QueuePendingCommandEventRemoval(mConstDat.cmd);
      }
      mHasPublishedCommandEvent = false;
    }

    // `(*)(this, 1)` -- the scalar deleting destructor with the delete flag
    // set, i.e. `delete this`. This used to call `DestroyInternal` alone, which
    // tears the members down but neither frees the object nor runs
    // `~CUnitCommand`, so the command was left as a gutted zombie inside
    // `CCommandDB::commands` for every later beat to walk.
    delete this;
    return;
  }

  if (syncData == nullptr) {
    return; // sim_SkipUnreadSync: the rest only describes the command to a client
  }

  publishedUnitEntityIds.clear();
  for (Entity* const entry : mUnitSet.mVec) {
    Unit* const unit = static_cast<Unit*>(entry);
    if (!unit || unit->mVarDat.mVisibilityHidden == 0u) {
      continue;
    }

    publishedUnitEntityIds.push_back(unit->id_);
  }

  if (publishedUnitEntityIds.empty()) {
    if (mHasPublishedCommandEvent) {
      if (syncData) {
        syncData->QueuePendingCommandEventRemoval(mConstDat.cmd);
      }
      mHasPublishedCommandEvent = false;
    }
    return;
  }

  if (!mHasPublishedCommandEvent) {
    if (syncData) {
      SSTICommandConstantData descriptor{};
      CopyPublishedCommandDescriptor(descriptor, mConstDat);
      AppendPublishedCommandDescriptor(syncData->mPublishedCommandDescriptors, descriptor);
    }
    mHasPublishedCommandEvent = true;
  }

  if (syncData) {
    const SSyncPublishedCommandPacket packet = BuildPublishedCommandPacket(mConstDat.cmd, mVarDat);
    AppendPublishedCommandPacket(syncData->mPublishedCommandPackets, packet);
  }
}

/**
 * see the declaration. The construction payload comes from the layer-0 `SUnitConstructionParams` constructor, which
 * yields identity orientation, the caller position, no link source, `mComplete = 1` and `mFixElevation = 0`.
 */
Unit* CUnitCommand::CreateFerryBeacon(
  const RUnitBlueprint* const blueprint,
  CUnitCommand& command,
  CArmyImpl* const army,
  const float x,
  const float y,
  const float z
)
{
  SUnitConstructionParams params(0, moho::math::Vector3f{x, y, z}, army, blueprint, nullptr, true);
  params.mUseLayerOverride = 1u;

  Unit* const beacon = new Unit(params);

  command.mUnit.Set(beacon);
  return command.mUnit.GetObjectPtr();
}

/**
 * Adds a one-way coordinating-order link from this command to `other` when
 * command types are compatible.
 */
void CUnitCommand::CoordinateWith(
  CUnitCommand* const other
)
{
  if (other->mVarDat.mCmdType != mVarDat.mCmdType) {
    return;
  }

  // The temporary is a weak pointer on `this` (its chain head is the
  // `WeakObject`), handed to `push_back` and unlinked by its
  // destructor.
  other->mCoordinatingOrders.push_back(WeakPtr<CUnitCommand>(this));
}

/**
 * Writes the command's type, first-target position, target entity id and blueprint id into the command's own script
 * object and appends that object to `queueArray`.
 */
void moho::SimGetCommandQueueInsert(
  LuaPlus::LuaObject& queueArray,
  CUnitCommand& command
)
{
  LuaPlus::LuaObject& row = command.mLuaObj;
  row.SetInteger("commandType", std::to_underlying(command.mVarDat.mCmdType));
  row.SetNumber("x", command.mVarDat.mTarget1.mPos.x);
  row.SetNumber("y", command.mVarDat.mTarget1.mPos.y);
  row.SetNumber("z", command.mVarDat.mTarget1.mPos.z);

  const std::uint32_t targetEntityId = command.mVarDat.mTarget1.mEntityId;
  if (targetEntityId != kNoTargetEntityId) {
    char targetIdText[0x10];
    std::snprintf(targetIdText, sizeof(targetIdText), "%d", static_cast<std::int32_t>(targetEntityId));
    row.SetString("targetId", targetIdText);
  }

  if (const REntityBlueprint* const blueprint = command.mConstDat.blueprint) {
    row.SetString("blueprintId", blueprint->mBlueprintId.c_str());
  }

  queueArray.Insert(row);
}

namespace moho
{
  struct CUnitCommandConstruct : scfa::SerConstructHelper<CUnitCommand>
  {};

  struct CUnitCommandSerializer : scfa::SerSaveLoadHelper<CUnitCommand>
  {};
} // namespace moho

namespace
{
  moho::CUnitCommandConstruct gCUnitCommandConstruct;

  moho::CUnitCommandSerializer gCUnitCommandSerializer;
} // namespace

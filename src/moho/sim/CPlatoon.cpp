// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/sim/CPlatoonPrivate.h"
#include <utility>

namespace moho
{
}

namespace
{
  using moho::EUnitState;
  /**
   * Sentinel entity id for ground-target commands (mirrors the value in
   * CCommandLuaFunctionRegistrations.cpp).
   */
  constexpr std::int32_t kGroundTargetEntitySentinel = -0x10000000;

  /**
   * Reads the platoon's owned squad pointers from the archive and appends each squad into the platoon's squad storage
   * until the archive returns a null pointer.
   */
  [[nodiscard]] scfa::ReadArchive* ReadPlatoonSquadsFromArchive(
    scfa::ReadArchive* const archive,
    moho::CPlatoon* const platoon
  )
  {
    if (archive == nullptr || platoon == nullptr) {
      return archive;
    }

    moho::CSquad* loadedSquad = nullptr;
    scfa::RRef ownerRef{};
    archive->ReadPointerOwned(&loadedSquad, &ownerRef);
    while (loadedSquad != nullptr) {
      platoon->mSquadList.PushBack(loadedSquad);

      loadedSquad = nullptr;
      ownerRef = {};
      archive->ReadPointerOwned(&loadedSquad, &ownerRef);
    }

    return archive;
  }

  /**
   * Writes each squad pointer as owned, then a null unowned squad pointer
   * that ends the list.
   */
  void WritePlatoonSquadPointersToArchive(
    scfa::WriteArchive* const archive,
    moho::CPlatoon* const platoon
  )
  {
    const scfa::RRef ownerRef{};

    for (moho::CSquad** squadIt = platoon->mSquadList.begin(); squadIt != platoon->mSquadList.end(); ++squadIt) {
      scfa::RRef squadRef{};
      squadRef.mObj = *squadIt;
      squadRef.mType = scfa::RTypeOf<moho::CSquad>();
      scfa::WriteRawPointer(archive, squadRef, scfa::TrackedPointerState::Owned, ownerRef);
    }

    scfa::RRef terminatorRef{};
    terminatorRef.mObj = nullptr;
    terminatorRef.mType = scfa::RTypeOf<moho::CSquad>();
    scfa::WriteRawPointer(archive, terminatorRef, scfa::TrackedPointerState::Unowned, ownerRef);
  }
} // namespace

namespace moho
{
  CScrLuaMetatableFactory<CPlatoon> CScrLuaMetatableFactory<CPlatoon>::sInstance{};

  CScrLuaMetatableFactory<CPlatoon>& CScrLuaMetatableFactory<CPlatoon>::Instance()
  {
    return sInstance;
  }

  LuaPlus::LuaObject CScrLuaMetatableFactory<CPlatoon>::Create(
    LuaPlus::LuaState* const state
  )
  {
    return SCR_CreateSimpleMetatable(state);
  }

  scfa::RType* CPlatoon::GetClass() const
  {
    if (!sType) {
      sType = scfa::LookupRType(typeid(CPlatoon));
    }
    return sType;
  }

  scfa::RRef CPlatoon::GetDerivedObjectRef()
  {
    return scfa::MakeSelfRef(this);
  }

  CPlatoon* CPlatoon::Create(
    Sim* const sim,
    CArmyImpl* const army,
    const char* const platoonName,
    const char* const aiPlan
  )
  {
    return new CPlatoon(sim, army, platoonName, aiPlan);
  }

  CPlatoon::CPlatoon()
    : CScriptObject()
    , mSim(nullptr)
    , mArmy(nullptr)
    , mSquadList()
    , mName()
    , mPlan()
    , mUniqueName()
    , mFormation()
    , mDisbandOnIdle(false)
    , mKills(0)
    , mLosses(0)
    , mDamageDealt(0.0f)
    , mDamageReceived(0.0f)
    , mLuaUnitList()
    , mHasLuaList(false)
  {}
  namespace
  {
    [[nodiscard]] LuaPlus::LuaObject ResolvePlatoonLuaClassForCtor(
      LuaPlus::LuaState* const state
    )
    {
      LuaPlus::LuaObject platoonClass{};
      (void)func_LoadPlatoon(state, &platoonClass);
      return platoonClass;
    }
  } // namespace

  CPlatoon::CPlatoon(
    Sim* const sim,
    CArmyImpl* const army,
    const char* const platoonName,
    const char* const aiPlan
  )
    : CScriptObject(
        ResolvePlatoonLuaClassForCtor(sim ? sim->mLuaState : nullptr),
        LuaPlus::LuaObject{},
        LuaPlus::LuaObject{},
        LuaPlus::LuaObject{}
      )
    , mSim(sim)
    , mArmy(army)
    , mSquadList()
    , mName()
    , mPlan()
    , mUniqueName()
    , mFormation()
    , mDisbandOnIdle(false)
    , mKills(0)
    , mLosses(0)
    , mDamageDealt(0.0f)
    , mDamageReceived(0.0f)
    , mLuaUnitList()
    , mHasLuaList(false)
  {
    if (platoonName != nullptr) {
      mName.assign(platoonName);
    }

    if (aiPlan != nullptr) {
      mPlan.assign(aiPlan);
    }

    const char* planArg = mPlan.c_str();
    CallbackStr("OnCreate", &planArg);
  }

  void CPlatoon::MemberConstruct(
    scfa::ReadArchive&,
    const int,
    const scfa::RRef&,
    scfa::SerConstructResult& result
  )
  {
    result.SetUnowned(scfa::MakeRRef(new CPlatoon()), 0u);
  }

  /**
   * Loads `mSim`, `mUnits`, `mSquadClass`, `mName`, then `mCats` in binary
   * archive order.
   */
  void CSquad::MemberDeserialize(
    scfa::ReadArchive* const archive
  )
  {
    scfa::RRef ownerRef{};
    archive->ReadPointer(&mSim, &ownerRef);
    archive->Read(scfa::RTypeOf<moho::EntitySetTemplate<moho::Unit>>(), &mUnits, ownerRef);

    ownerRef = {};
    archive->Read(scfa::RTypeOf<moho::ESquadClass>(), &mSquadClass, ownerRef);
    archive->ReadString(&mName);

    ownerRef = {};
    archive->Read(scfa::RTypeOf<fa::vector<moho::EntityCategorySet>>(), &mCats, ownerRef);
  }

  /**
   * Saves `mSim`, `mUnits`, `mSquadClass`, `mName`, then `mCats` in binary
   * archive order.
   */
  void CSquad::MemberSerialize(
    scfa::WriteArchive* const archive
  ) const
  {
    scfa::RRef ownerRef{};
    scfa::RRef simRef{};
    scfa::AssignSimRef(&simRef, mSim);
    scfa::WriteRawPointer(archive, simRef, scfa::TrackedPointerState::Unowned, ownerRef);

    ownerRef = {};
    archive->Write(
      scfa::RTypeOf<moho::EntitySetTemplate<moho::Unit>>(), const_cast<EntitySetTemplate<Unit>*>(&mUnits), ownerRef
    );

    ownerRef = {};
    archive->Write(scfa::RTypeOf<moho::ESquadClass>(), const_cast<ESquadClass*>(&mSquadClass), ownerRef);
    archive->WriteString(const_cast<fa::string*>(&mName));

    ownerRef = {};
    archive->Write(
      scfa::RTypeOf<fa::vector<moho::EntityCategorySet>>(), const_cast<fa::vector<EntityCategorySet>*>(&mCats), ownerRef
    );
  }

  /**
   * Loads `CScriptObject` base state, sim/army pointers, squad list, name
   * strings, and lifetime stats, in archive order.
   */
  void CPlatoon::MemberDeserialize(
    scfa::ReadArchive* const archive
  )
  {
    scfa::RRef ownerRef{};
    archive->Read(scfa::RTypeOf<moho::CScriptObject>(), this, ownerRef);

    ownerRef = {};
    archive->ReadPointer(&mSim, &ownerRef);

    ownerRef = {};
    SimArmy* army = nullptr;
    archive->ReadPointer(&army, &ownerRef);
    mArmy = army;

    (void)ReadPlatoonSquadsFromArchive(archive, this);
    archive->ReadString(&mName);
    archive->ReadString(&mPlan);
    archive->ReadString(&mUniqueName);
    archive->ReadString(&mFormation);

    bool disbandOnIdle = false;
    archive->ReadBool(&disbandOnIdle);
    mDisbandOnIdle = disbandOnIdle;
    archive->ReadInt(&mKills);
    archive->ReadInt(&mLosses);
    archive->ReadFloat(&mDamageDealt);
    archive->ReadFloat(&mDamageReceived);

    // Added in our engine implementation (replay keyframes): see
    // MemberSerialize.
    if (gSimExactArchive.load()) {
      archive->ReadBool(&mHasLuaList);
      ownerRef = {};
      archive->Read(scfa::LookupRType(typeid(LuaPlus::LuaObject)), &mLuaUnitList, ownerRef);
    }
  }

  /**
   * Saves `CScriptObject` base state, sim/army pointers, squad list, name
   * strings, and lifetime stats, in archive order.
   */
  void CPlatoon::MemberSerialize(
    scfa::WriteArchive* const archive
  ) const
  {
    scfa::RRef ownerRef{};
    archive->Write(scfa::RTypeOf<moho::CScriptObject>(), const_cast<CPlatoon*>(this), ownerRef);

    ownerRef = {};
    scfa::RRef simRef{};
    scfa::AssignSimRef(&simRef, mSim);
    scfa::WriteRawPointer(archive, simRef, scfa::TrackedPointerState::Unowned, ownerRef);

    ownerRef = {};
    archive->WritePointer<moho::SimArmy>(mArmy, scfa::TrackedPointerState::Unowned, ownerRef);

    WritePlatoonSquadPointersToArchive(archive, const_cast<CPlatoon*>(this));

    archive->WriteString(const_cast<fa::string*>(&mName));
    archive->WriteString(const_cast<fa::string*>(&mPlan));
    archive->WriteString(const_cast<fa::string*>(&mUniqueName));
    archive->WriteString(const_cast<fa::string*>(&mFormation));
    archive->WriteBool(mDisbandOnIdle);
    archive->WriteInt(mKills);
    archive->WriteInt(mLosses);
    archive->WriteFloat(mDamageDealt);
    archive->WriteFloat(mDamageReceived);

    // Added in our engine implementation (replay keyframes): a script gets this same table until
    // the platoon changes, with any unit that has died since. A list built again leaves those out,
    // and the script can decide otherwise. Once the platoon has changed, the table still keeps its
    // units' Lua objects from the collector. Without it a dead unit would leave the weak tables that
    // name it earlier than in the saved game, and `next` would walk those in another order. Retail
    // saves leave it out.
    if (gSimExactArchive.load()) {
      archive->WriteBool(mHasLuaList);
      ownerRef = {};
      archive->Write(
        scfa::LookupRType(typeid(LuaPlus::LuaObject)), &const_cast<CPlatoon*>(this)->mLuaUnitList, ownerRef
      );
    }
  }

  CPlatoon::~CPlatoon()
  {
    for (CSquad* const squad : mSquadList) {
      delete squad;
    }
    mSquadList.ResetStorageToInline();
  }

  CSquad* CPlatoon::GetSquad(
    const ESquadClass squadClass
  ) const
  {
    for (CSquad* const squad : mSquadList) {
      if (squad->mSquadClass == squadClass) {
        return squad;
      }
    }
    return nullptr;
  }

  EntitySetTemplate<Unit> CPlatoon::GetPlatoonUnits() const
  {
    EntitySetTemplate<Unit> units;
    for (const CSquad* const squad : mSquadList) {
      if (squad != nullptr && !squad->mUnits.Empty()) {
        const EntitySetTemplate<Unit> squadUnits = squad->GetUnitSet();
        units.AddRange(squadUnits.mVec.begin(), squadUnits.mVec.end());
      }
    }
    return units;
  }

  int CPlatoon::CountUnassignedUnitsWithBP(
    const char* const blueprintId
  )
  {
    const CSquad* const squad = GetSquad(ESquadClass::Unassigned);
    return squad != nullptr ? squad->CountUnitsWithBP(blueprintId) : 0;
  }

  int CPlatoon::CountUnassignedUnitsInCategory(
    const EntityCategorySet* const categorySet
  )
  {
    const CSquad* const squad = GetSquad(ESquadClass::Unassigned);
    return squad != nullptr ? squad->CountUnitsInCategory(categorySet) : 0;
  }

  void CPlatoon::GetUnassignedUnitsInCategory(
    const EntityCategorySet* const categorySet,
    const int maxCount,
    EntitySetTemplate<Unit>& outUnits
  )
  {
    if (CSquad* const squad = GetSquad(ESquadClass::Unassigned)) {
      squad->AppendUnitsInCategory(categorySet, maxCount, outUnits);
    }
  }

  void CPlatoon::GetUnassignedUnitsWithBP(
    const char* const blueprintId,
    const int maxCount,
    EntitySetTemplate<Unit>& outUnits
  )
  {
    if (CSquad* const squad = GetSquad(ESquadClass::Unassigned)) {
      squad->AppendUnitsWithBP(blueprintId, maxCount, outUnits);
    }
  }

  int CPlatoon::CountUnits() const
  {
    int count = 0;
    for (const CSquad* const squad : mSquadList) {
      count += static_cast<int>(squad->mUnits.Size());
    }
    return count;
  }

  void CPlatoon::RemoveUnit(
    Unit* const unit
  )
  {
    mHasLuaList = false;
    for (CSquad* const squad : mSquadList) {
      if (squad->HasUnit(unit)) {
        squad->RemoveUnit(unit);
        return;
      }
    }
  }

  bool CPlatoon::IsInPlatoon(
    const Unit* const unit
  ) const
  {
    for (const CSquad* const squad : mSquadList) {
      if (squad->HasUnit(unit)) {
        return true;
      }
    }
    return false;
  }

  ESquadClass CPlatoon::GetSquadClass(
    const Unit* const unit
  ) const
  {
    for (const CSquad* const squad : mSquadList) {
      if (squad->HasUnit(unit)) {
        return squad->mSquadClass;
      }
    }
    return ESquadClass::Unassigned;
  }

  void CPlatoon::AppendUnitsToSquad(
    CSquad* const squad,
    const EntitySetTemplate<Unit>& units
  )
  {
    squad->mUnits.AddRange(units.mVec.begin(), units.mVec.end());
    mHasLuaList = false;
  }

  void CPlatoon::AppendUnitsToSquad(
    const ESquadClass squadClass,
    const EntitySetTemplate<Unit>& units
  )
  {
    if (CSquad* const squad = GetSquad(squadClass)) {
      AppendUnitsToSquad(squad, units);
    }
    mHasLuaList = false;
  }

  void CPlatoon::AppendUnitToSquad(
    const ESquadClass squadClass,
    Unit* const unit
  )
  {
    EntitySetTemplate<Unit> singleUnitSet{};
    (void)singleUnitSet.Add(unit);
    AppendUnitsToSquad(squadClass, singleUnitSet);
  }

  void CPlatoon::SetPrioritizedTargetList(
    const ESquadClass squadClass,
    const fa::vector<EntityCategorySet>& categories
  )
  {
    if (CSquad* const squad = GetSquad(squadClass)) {
      squad->SetPrioritizedTargetList(categories);
    }
  }

  bool CPlatoon::SquadHasState(
    const ESquadClass squadClass,
    CPlatoon* const platoon,
    const EUnitState state
  )
  {
    for (std::int32_t checkedClass = 1; checkedClass < std::to_underlying(kAllSquadClasses); ++checkedClass) {
      if (squadClass != kAllSquadClasses && std::to_underlying(squadClass) != checkedClass) {
        continue;
      }

      const CSquad* const squad = platoon->GetSquad(squadClass);
      if (squad != nullptr && squad->HasUnitWithState(state)) {
        return true;
      }
    }
    return false;
  }

  void CPlatoon::Stop(
    const ESquadClass squadClass
  )
  {
    if (squadClass == kAllSquadClasses) {
      for (CSquad* const squad : mSquadList) {
        if (squad != nullptr && squad->mSquadClass != ESquadClass::Unassigned) {
          squad->Stop();
        }
      }
    } else if (CSquad* const squad = GetSquad(squadClass)) {
      squad->Stop();
    }
  }

  /**
   * Scans assigned squads for payload/transport candidates, reserves load slots per transport, issues
   * `UNITCOMMAND_TransportLoadUnits`, and returns issued command weak-links.
   */
  fa::vector<WeakPtr<CUnitCommand>> CPlatoon::LoadUnits(
    const EntityCategorySet* const categorySet
  )
  {
    constexpr const char* kTransportationCategoryName = "TRANSPORTATION";

    fa::vector<WeakPtr<CUnitCommand>> issuedCommands{};
    EntitySetTemplate<Unit> transportUnits{};
    EntitySetTemplate<Unit> unitsToLoad{};

    for (int squadClassValue = 1; squadClassValue < static_cast<int>(kAllSquadClasses); ++squadClassValue) {
      CSquad* const squad = GetSquad(static_cast<ESquadClass>(squadClassValue));
      if (squad == nullptr) {
        continue;
      }

      const EntitySetTemplate<Unit> squadUnits(squad->mUnits);

      for (Entity* const* unitEntry = squadUnits.mVec.begin(); unitEntry != squadUnits.mVec.end(); ++unitEntry) {
        Unit* const unit = static_cast<Unit*>(*unitEntry);
        if (unit == nullptr || unit->IsDead() || unit->IsBeingBuilt()) {
          continue;
        }

        if (
          !unit->IsInCategory(kTransportationCategoryName) &&
          EntityCategory::HasBlueprint(unit->GetBlueprint(), categorySet)
        ) {
          (void)unitsToLoad.Add(unit);
        }
      }

      for (Entity* const* unitEntry = squadUnits.mVec.begin(); unitEntry != squadUnits.mVec.end(); ++unitEntry) {
        Unit* const unit = static_cast<Unit*>(*unitEntry);
        if (unit == nullptr || unit->IsDead() || unit->IsBeingBuilt()) {
          continue;
        }

        if (unit->IsInCategory(kTransportationCategoryName)) {
          (void)transportUnits.Add(unit);
        }
      }
    }

    if (transportUnits.Empty() || unitsToLoad.Empty()) {
      scfa::Logf(
        "Cannot execute load operation. Attempted to load %d units onto %d transports",
        static_cast<int>(unitsToLoad.Size()),
        static_cast<int>(transportUnits.Size())
      );
      return issuedCommands;
    }

    EntitySetTemplate<Unit> assignedUnits{};
    for (Entity* const* transportEntry = transportUnits.mVec.begin(); transportEntry != transportUnits.mVec.end();
         ++transportEntry) {
      Unit* const transportUnit = static_cast<Unit*>(*transportEntry);
      if (transportUnit == nullptr) {
        continue;
      }

      IAiTransport* const aiTransport = transportUnit->AiTransport;
      if (aiTransport == nullptr) {
        continue;
      }

      EntitySetTemplate<Unit> commandUnits{};
      for (Entity* const* unitEntry = unitsToLoad.mVec.begin(); unitEntry != unitsToLoad.mVec.end(); ++unitEntry) {
        Unit* const loadUnit = static_cast<Unit*>(*unitEntry);
        if (loadUnit == nullptr || assignedUnits.Contains(loadUnit)) {
          continue;
        }

        if (aiTransport->TransportAssignSlot(loadUnit, -1)) {
          (void)commandUnits.Add(loadUnit);
          (void)assignedUnits.Add(loadUnit);
        }
      }

      for (Entity* const* unitEntry = commandUnits.mVec.begin(); unitEntry != commandUnits.mVec.end(); ++unitEntry) {
        Unit* const reservedUnit = static_cast<Unit*>(*unitEntry);
        aiTransport->TransportRemoveUnitReservation(reservedUnit);
      }

      (void)commandUnits.Add(transportUnit);

      SSTICommandIssueData commandIssueData(EUnitCommandType::UNITCOMMAND_TransportLoadUnits);
      commandIssueData.mTarget.mType = EAiTargetType::AITARGET_Entity;
      commandIssueData.mTarget.mEnt = static_cast<std::uint32_t>(transportUnit->GetEntityId());
      commandIssueData.mTarget.mPos.x = 0.0f;
      commandIssueData.mTarget.mPos.y = 0.0f;
      commandIssueData.mTarget.mPos.z = 0.0f;

      CUnitCommand* const issuedCommand = IssueCommandToSelectedUnits(mSim, commandUnits, commandIssueData, false);
      if (issuedCommand != nullptr) {
        issuedCommands.push_back(WeakPtr<CUnitCommand>(issuedCommand));
      }
    }

    return issuedCommands;
  }

  /**
   * Scans assigned squad classes (1..5) and returns true only when each
   * present squad has no active orders.
   */
  bool CPlatoon::AssignedSquadsAreIdle() const
  {
    for (std::int32_t squadClass = 1; squadClass < std::to_underlying(kAllSquadClasses); ++squadClass) {
      const CSquad* const squad = GetSquad(static_cast<ESquadClass>(squadClass));
      if (squad != nullptr && !squad->IsIdle()) {
        return false;
      }
    }
    return true;
  }

  /**
   * Replaces platoon plan string and dispatches script `OnDestroy/OnCreate`
   * when the plan text changes.
   */
  void CPlatoon::SwitchAIPlan(
    const char* const planName
  )
  {
    const char* const normalizedPlan = (planName != nullptr) ? planName : "";
    if (mPlan == normalizedPlan) {
      return;
    }

    CScriptObject* const scriptObject = this;
    scriptObject->RunScript("OnDestroy");

    mPlan.assign(normalizedPlan);

    const char* callbackArg = normalizedPlan;
    scriptObject->CallbackStr("OnCreate", &callbackArg);
  }

  SimArmy* CPlatoon::GetArmy() const
  {
    return mArmy;
  }

  std::int32_t CPlatoon::GetKills() const
  {
    return mKills;
  }

  std::int32_t CPlatoon::GetLosses() const
  {
    return mLosses;
  }

  CPlatoon* CPlatoon::MarkDisbandOnIdle()
  {
    mDisbandOnIdle = true;
    return this;
  }

  float CPlatoon::GetDamageDealt() const
  {
    return mDamageDealt;
  }

  float CPlatoon::GetDamageReceived() const
  {
    return mDamageReceived;
  }

  void CPlatoon::SetPlatoonFormationOverride(
    const fa::string& formationName
  )
  {
    mFormation = formationName;
  }

  /**
   * Each squad's units are copied out, removed from it, the squad is deleted,
   * and the copy lands in the pool's unassigned squad.
   */
  void CPlatoon::ReturnUnitsTo(
    CPlatoon* const armyPool
  )
  {
    mHasLuaList = false;

    CSquad* const poolSquad = armyPool->GetSquad(ESquadClass::Unassigned);
    if (poolSquad == nullptr) {
      return;
    }
    armyPool->mHasLuaList = false;

    for (CSquad* const squad : mSquadList) {
      const EntitySetTemplate<Unit> units = squad->GetUnitSet();
      squad->RemoveUnits(units);
      delete squad;
      AppendUnitsToSquad(poolSquad, units);
    }
    mSquadList.ResetStorageToInline();
  }

  /**
   * Forwards startup registration to `func_CPlatoonCanConsiderFormingPlatoon_LuaFuncDef`.
   */
  CScrLuaInitForm* register_CPlatoonCanConsiderFormingPlatoon_LuaFuncDef()
  {
    return func_CPlatoonCanConsiderFormingPlatoon_LuaFuncDef();
  }

  /**
   * Resolves the squad for `squadClass`, snapshots that squad's prioritized target-category list, gathers every unit
   * within `radius` of `center`, and for each live.
   */
  Unit* CPlatoon::FindPrioritizedUnit(
    const ESquadClass squadClass,
    const EAlliance alliance,
    const bool canAttack,
    const moho::math::Vector3f& center,
    const float radius
  )
  {
    // Resolve the squad for `squadClass`; it supplies the priority list and
    // gates candidates via CanAttackTarget.
    CSquad* squad = nullptr;
    for (CSquad* const candidate : mSquadList) {
      if (candidate->mSquadClass == squadClass) {
        squad = candidate;
        break;
      }
    }
    if (squad == nullptr) {
      return nullptr;
    }

    // Snapshot the squad's prioritized target-category list.
    const fa::vector<EntityCategorySet> priorityList = squad->mCats;

    // Gather every unit within `radius` of `center` ("ALLUNITS", alliance-filtered).
    EntitySetTemplate<Unit> gatheredUnits{};
    (void)CollectUnitsAroundPointFiltered(
      mArmy->GetArmyBrain(), &gatheredUnits, mSim->mRules->GetEntityCategory("ALLUNITS"), center, radius, alliance
    );

    // "no best yet" sentinels so the first admissible candidate always wins.
    constexpr int kBestRankUnset = 99999;

    Unit* bestUnit = nullptr;
    int bestRank = kBestRankUnset;
    float bestDistSq = scfa::pInf;

    for (Entity* const* entrySlot = gatheredUnits.mVec.begin(); entrySlot != gatheredUnits.mVec.end(); ++entrySlot) {
      Unit* const unit = (*entrySlot != nullptr) ? static_cast<Unit*>(*entrySlot) : nullptr;

      // Attack-eligibility gate runs first in this leaf (unlike FindClosestUnitToPos).
      if (canAttack && !squad->CanAttackTarget(unit)) {
        continue;
      }

      const RUnitBlueprint* const blueprint = unit->GetBlueprint();

      // Rank = 1-based index of the first priority category the blueprint matches;
      // a candidate that cannot beat the current best rank is abandoned mid-scan.
      int rank = 1;
      bool matched = false;
      for (const EntityCategorySet& priorityCategory : priorityList) {
        if (EntityCategory::HasBlueprint(blueprint, &priorityCategory)) {
          matched = true;
          break;
        }
        if (++rank > bestRank) {
          break;
        }
      }
      if (!matched) {
        continue;
      }

      const moho::math::Vector3f& unitPos = unit->GetPosition();
      const float dx = center.x - unitPos.x;
      const float dy = center.y - unitPos.y;
      const float dz = center.z - unitPos.z;
      // (dy*dy + dz*dz) + dx*dx: a sum in another order can round differently and pick the other of two near-equal
      // units.
      const float distSq = (dy * dy + dz * dz) + dx * dx;

      if (rank < bestRank || (rank == bestRank && bestDistSq > distSq)) {
        bestUnit = unit;
        bestRank = rank;
        bestDistSq = distSq;
      }
    }

    return bestUnit;
  }

  /**
   * Walks the owning army's recon-DB blip list and returns the live, category-matching, alliance-matching source unit
   * that best satisfies `cmpType` relative to `pos`.
   */
  Unit* CPlatoon::FindClosestUnitToPos(
    EntityCategorySet* const category,
    const ECompareType cmpType,
    const ESquadClass squadClass,
    const EAlliance alliance,
    const bool canAttack,
    const moho::math::Vector3f& pos
  )
  {
    constexpr float kBestValueUnset = -1.0f;
    constexpr float kLeastDefendedRadiusScale = 10.0f;

    // Re-resolve the squad for `squadClass`; it also gates candidates via CanAttackTarget.
    CSquad* squad = nullptr;
    for (CSquad* const candidate : mSquadList) {
      if (candidate->mSquadClass == squadClass) {
        squad = candidate;
        break;
      }
    }
    if (squad == nullptr) {
      return nullptr;
    }

    Unit* bestUnit = nullptr;
    float bestValue = kBestValueUnset;

    for (ReconBlip* const blip : mArmy->GetReconDB()->ReconGetBlips()) {
      Unit* const unit = blip->mCreator.GetObjectPtr();
      if (unit == nullptr || unit->IsDead()) {
        continue;
      }

      const RUnitBlueprint* const blueprint = unit->GetBlueprint();
      if (!EntityCategory::HasBlueprint(blueprint, category)) {
        continue;
      }

      Entity* const unitEntity = unit;
      if (mArmy->GetAllianceWith(static_cast<IArmy*>(unitEntity->ArmyRef)) != alliance) {
        continue;
      }

      float candidateValue = 0.0f;
      switch (cmpType) {
      case COMPARE_Closest:
      case COMPARE_Furthest: {
        const moho::math::Vector3f& unitPos = unit->GetPosition();
        const float dx = unitPos.x - pos.x;
        const float dy = unitPos.y - pos.y;
        const float dz = unitPos.z - pos.z;
        // (dy*dy + dz*dz) + dx*dx; a sum in another order can round differently
        // and pick the other of two near-equal units (26902525 at beat 16871:
        // 12825.258 and 12825.259).
        candidateValue = (dy * dy + dz * dz) + dx * dx;
        const bool better = (cmpType == COMPARE_Closest) ? (bestValue > candidateValue) : (candidateValue > bestValue);
        if (!better && bestValue >= 0.0f) {
          continue;
        }
        break;
      }
      case COMPARE_HighestValue: {
        candidateValue = blueprint->Economy.BuildCostMass + blueprint->Economy.BuildCostEnergy;
        if (candidateValue <= bestValue && bestValue >= 0.0f) {
          continue;
        }
        break;
      }
      case COMPARE_LeastDefended: {
        // Not reached at runtime (no caller passes COMPARE_LeastDefended); for 1:1
        // completeness. Score = summed build value of nearby armed allies.
        const SFootprint& footprint = unitEntity->GetFootprint();
        std::uint8_t maxDimension = footprint.mSizeX;
        if (footprint.mSizeZ > maxDimension) {
          maxDimension = footprint.mSizeZ;
        }
        const float gatherRadius = static_cast<float>(maxDimension) * kLeastDefendedRadiusScale;

        EntitySetTemplate<Unit> nearbyDefenders{};
        (void)CollectUnitsAroundPointFiltered(
          unitEntity->ArmyRef->GetArmyBrain(),
          &nearbyDefenders,
          category,
          unit->GetPosition(),
          gatherRadius,
          ALLIANCE_Ally
        );

        candidateValue = 0.0f;
        for (Entity* const* defenderSlot = nearbyDefenders.mVec.begin(); defenderSlot != nearbyDefenders.mVec.end();
             ++defenderSlot) {
          const Unit* const defender = static_cast<Unit*>(*defenderSlot);
          if (defender == nullptr) {
            continue;
          }
          const RUnitBlueprint* const defenderBlueprint = defender->GetBlueprint();
          if (!defenderBlueprint->Weapons.WeaponBlueprints.empty()) {
            candidateValue += defenderBlueprint->Economy.BuildCostMass + defenderBlueprint->Economy.BuildCostEnergy;
          }
        }
        if (bestValue <= candidateValue && bestValue >= 0.0f) {
          continue;
        }
        break;
      }
      default:
        continue;
      }

      if (canAttack && !squad->CanAttackTarget(unit)) {
        continue;
      }
      bestUnit = unit;
      bestValue = candidateValue;
    }

    return bestUnit;
  }

  /**
   * Resolves the squad for `squadClass`; when it has a non-zero center delegates
   * to `FindClosestUnitToPos` using that center, otherwise returns null.
   */
  Unit* CPlatoon::FindClosestUnit(
    EntityCategorySet* const category,
    const ECompareType cmpType,
    const ESquadClass squadClass,
    const EAlliance alliance,
    const bool canAttack
  )
  {
    CSquad* squad = nullptr;
    for (CSquad* const candidate : mSquadList) {
      if (candidate->mSquadClass == squadClass) {
        squad = candidate;
        break;
      }
    }
    if (squad == nullptr) {
      return nullptr;
    }

    moho::math::Vector3f center;
    (void)squad->GetCenter(&center);
    if (center != moho::math::Vector3f::ZERO) {
      return FindClosestUnitToPos(category, cmpType, squadClass, alliance, canAttack, center);
    }
    return nullptr;
  }

  /**
   * Issues one attack order over `units` against `target`. When a formation script resolved and the set holds more than
   * one unit, issues UNITCOMMAND_FormAttack carrying the formation script index + identity orientation.
   */
  static void IssuePlatoonAttackCommand(
    Sim* const sim,
    EntitySetTemplate<Unit>& units,
    Entity* const target,
    const int formationScriptIndex,
    fa::vector<WeakPtr<CUnitCommand>>& issuedCommands
  )
  {
    const bool useFormation = formationScriptIndex >= 0 && units.Size() > 1u;

    SSTICommandIssueData commandIssueData(
      useFormation ? EUnitCommandType::UNITCOMMAND_FormAttack : EUnitCommandType::UNITCOMMAND_Attack
    );
    commandIssueData.mTarget.mType = EAiTargetType::AITARGET_Entity;
    commandIssueData.mTarget.mEnt = static_cast<std::uint32_t>(target->id_);
    commandIssueData.mTarget.mPos.x = 0.0f;
    commandIssueData.mTarget.mPos.y = 0.0f;
    commandIssueData.mTarget.mPos.z = 0.0f;

    if (useFormation) {
      commandIssueData.unk38 = formationScriptIndex; // formation script index
      commandIssueData.mOri = Zeroed<moho::math::Quaternionf>();
      commandIssueData.unk4C = 1.0f; // FormAttack orientation weight
    }

    CUnitCommand* const issuedCommand = IssueCommandToSelectedUnits(sim, units, commandIssueData, false);
    if (issuedCommand != nullptr) {
      issuedCommands.push_back(WeakPtr<CUnitCommand>(issuedCommand));
    }
  }

  /**
   * Orders the platoon to attack `target`. If the platoon has a named formation it attacks as one formation set (whole
   * platoon).
   */
  fa::vector<WeakPtr<CUnitCommand>> CPlatoon::AttackTarget(
    Entity* const target,
    const ESquadClass squadClass
  )
  {
    fa::vector<WeakPtr<CUnitCommand>> issuedCommands{};

    CAiFormationDBImpl* const formationDb = mSim->mFormationDB;

    if (mFormation.empty()) {
      // Per-squad attack: only the Attack (1) and Artillery (2) squad classes.
      for (std::int32_t squadClassIndex = 1; squadClassIndex <= 2; ++squadClassIndex) {
        if (squadClass != kAllSquadClasses && std::to_underlying(squadClass) != squadClassIndex) {
          continue;
        }

        if (CSquad* const squad = GetSquad(static_cast<ESquadClass>(squadClassIndex))) {
          EntitySetTemplate<Unit> squadUnits = squad->GetUnitSet();
          const int formationScriptIndex = formationDb->GetScriptIndex(squad->mName.c_str(), &squadUnits);
          IssuePlatoonAttackCommand(mSim, squadUnits, target, formationScriptIndex, issuedCommands);
        }
      }
    } else {
      // Platoon-wide formation attack.
      EntitySetTemplate<Unit> platoonUnits = GetPlatoonUnits();
      const int formationScriptIndex = formationDb->GetScriptIndex(mFormation.c_str(), &platoonUnits);
      IssuePlatoonAttackCommand(mSim, platoonUnits, target, formationScriptIndex, issuedCommands);
    }

    return issuedCommands;
  }

  /**
   * Issues one move order over `units` toward the entity `target`. When a formation script resolved and the set holds
   * more than one unit, issues UNITCOMMAND_FormMove carrying the formation script index + identity orientation.
   */
  static void IssuePlatoonMoveCommand(
    Sim* const sim,
    EntitySetTemplate<Unit>& units,
    Entity* const target,
    const int formationScriptIndex,
    fa::vector<WeakPtr<CUnitCommand>>& issuedCommands
  )
  {
    const bool useFormation = formationScriptIndex >= 0 && units.Size() > 1u;

    SSTICommandIssueData commandIssueData(
      useFormation ? EUnitCommandType::UNITCOMMAND_FormMove : EUnitCommandType::UNITCOMMAND_Move
    );
    commandIssueData.mTarget.mType = EAiTargetType::AITARGET_Entity;
    commandIssueData.mTarget.mEnt = static_cast<std::uint32_t>(target->id_);
    commandIssueData.mTarget.mPos.x = 0.0f;
    commandIssueData.mTarget.mPos.y = 0.0f;
    commandIssueData.mTarget.mPos.z = 0.0f;

    if (useFormation) {
      commandIssueData.unk38 = formationScriptIndex; // formation script index
      commandIssueData.mOri = Zeroed<moho::math::Quaternionf>();
      commandIssueData.unk4C = 1.0f; // FormMove orientation weight
    }

    CUnitCommand* const issuedCommand = IssueCommandToSelectedUnits(sim, units, commandIssueData, false);
    if (issuedCommand != nullptr) {
      issuedCommands.push_back(WeakPtr<CUnitCommand>(issuedCommand));
    }
  }

  /**
   * Orders the platoon to move to an entity target.
   */
  fa::vector<WeakPtr<CUnitCommand>> CPlatoon::MoveToTarget(
    Entity* const target,
    const bool useTransports,
    const ESquadClass squadClass
  )
  {
    fa::vector<WeakPtr<CUnitCommand>> issuedCommands{};

    CAiFormationDBImpl* const formationDb = mSim->mFormationDB;

    if (useTransports) {
      EntitySetTemplate<Unit> transports{};
      EntitySetTemplate<Unit> moveSet{};

      for (std::int32_t squadClassIndex = 1; squadClassIndex < 6; ++squadClassIndex) {
        if (CSquad* const squad = GetSquad(static_cast<ESquadClass>(squadClassIndex))) {
          EntitySetTemplate<Unit> squadUnits = squad->GetUnitSet();

          // Collect alive transports from every class.
          for (Entity* const* entry = squadUnits.mVec.begin(); entry != squadUnits.mVec.end(); ++entry) {
            Entity* const entity = *entry;
            if (entity == nullptr) {
              continue;
            }
            Unit* const unit = static_cast<Unit*>(entity);
            if (unit == nullptr || unit->IsDead()) {
              continue;
            }
            if (unit->IsInCategory("TRANSPORTATION")) {
              (void)transports.Add(unit);
            }
          }

          // Only the requested classes' units join the move set.
          if (squadClass == kAllSquadClasses || std::to_underlying(squadClass) == squadClassIndex) {
            moveSet.AddRange(squadUnits.mVec.begin(), squadUnits.mVec.end());
          }
        }
      }

      if (!moveSet.Empty()) {
        if (!transports.Empty()) {
          moveSet.AddRange(transports.mVec.begin(), transports.mVec.end());
        }
        IssuePlatoonMoveCommand(mSim, moveSet, target, -1, issuedCommands);
      }
    } else if (!mFormation.empty()) {
      EntitySetTemplate<Unit> platoonUnits = GetPlatoonUnits();
      const int formationScriptIndex = formationDb->GetScriptIndex(mFormation.c_str(), &platoonUnits);
      IssuePlatoonMoveCommand(mSim, platoonUnits, target, formationScriptIndex, issuedCommands);
    } else {
      for (std::int32_t squadClassIndex = 1; squadClassIndex < 6; ++squadClassIndex) {
        if (squadClass != kAllSquadClasses && std::to_underlying(squadClass) != squadClassIndex) {
          continue;
        }

        if (CSquad* const squad = GetSquad(static_cast<ESquadClass>(squadClassIndex))) {
          EntitySetTemplate<Unit> squadUnits = squad->GetUnitSet();
          const int formationScriptIndex = formationDb->GetScriptIndex(squad->mName.c_str(), &squadUnits);
          IssuePlatoonMoveCommand(mSim, squadUnits, target, formationScriptIndex, issuedCommands);
        }
      }
    }

    return issuedCommands;
  }

  /**
   * Issues one move order over `units` toward the ground point `target`. When a formation script resolved and the set
   * holds more than one unit, issues UNITCOMMAND_FormMove carrying the formation script index + identity orientation.
   */
  static void IssuePlatoonMoveToLocationCommand(
    Sim* const sim,
    EntitySetTemplate<Unit>& units,
    const moho::math::Vector3f& target,
    const int formationScriptIndex,
    fa::vector<WeakPtr<CUnitCommand>>& issuedCommands
  )
  {
    const bool useFormation = formationScriptIndex >= 0 && units.Size() > 1u;

    SSTICommandIssueData commandIssueData(
      useFormation ? EUnitCommandType::UNITCOMMAND_FormMove : EUnitCommandType::UNITCOMMAND_Move
    );
    commandIssueData.mTarget.mType = EAiTargetType::AITARGET_Ground;
    commandIssueData.mTarget.mEnt = static_cast<std::uint32_t>(kGroundTargetEntitySentinel);
    commandIssueData.mTarget.mPos = target;

    if (useFormation) {
      commandIssueData.unk38 = formationScriptIndex; // formation script index
      commandIssueData.mOri = Zeroed<moho::math::Quaternionf>();
      commandIssueData.unk4C = 1.0f; // FormMove orientation weight
    }

    CUnitCommand* const issuedCommand = IssueCommandToSelectedUnits(sim, units, commandIssueData, false);
    if (issuedCommand != nullptr) {
      issuedCommands.push_back(WeakPtr<CUnitCommand>(issuedCommand));
    }
  }

  /**
   * Orders the platoon to move to a ground point (first snapped to the map/water surface elevation).
   */
  fa::vector<WeakPtr<CUnitCommand>> CPlatoon::MoveToLocation(
    moho::math::Vector3f& pos,
    const bool useTransports,
    const ESquadClass squadClass
  )
  {
    // Snap the requested point to the terrain (or water, when higher) surface.
    STIMap* const mapData = mSim->mMapData;
    float surfaceElevation = mapData->mHeightField->GetElevation(pos.x, pos.z);
    const float waterElevation =
      mapData->GetWaterElevationAt(pos.x, pos.z); // Added in our engine implementation: per position
    if (waterElevation > surfaceElevation) {
      surfaceElevation = waterElevation;
    }
    pos.y = surfaceElevation;

    fa::vector<WeakPtr<CUnitCommand>> issuedCommands{};

    CAiFormationDBImpl* const formationDb = mSim->mFormationDB;

    if (useTransports) {
      EntitySetTemplate<Unit> transports{};
      EntitySetTemplate<Unit> moveSet{};

      for (std::int32_t squadClassIndex = 1; squadClassIndex < 6; ++squadClassIndex) {
        if (CSquad* const squad = GetSquad(static_cast<ESquadClass>(squadClassIndex))) {
          EntitySetTemplate<Unit> squadUnits = squad->GetUnitSet();

          for (Entity* const* entry = squadUnits.mVec.begin(); entry != squadUnits.mVec.end(); ++entry) {
            Entity* const entity = *entry;
            if (entity == nullptr) {
              continue;
            }
            Unit* const unit = static_cast<Unit*>(entity);
            if (unit == nullptr || unit->IsDead()) {
              continue;
            }
            if (unit->IsInCategory("TRANSPORTATION")) {
              (void)transports.Add(unit);
            }
          }

          if (squadClass == kAllSquadClasses || std::to_underlying(squadClass) == squadClassIndex) {
            moveSet.AddRange(squadUnits.mVec.begin(), squadUnits.mVec.end());
          }
        }
      }

      if (!moveSet.Empty()) {
        if (!transports.Empty()) {
          moveSet.AddRange(transports.mVec.begin(), transports.mVec.end());
        }
        IssuePlatoonMoveToLocationCommand(mSim, moveSet, pos, -1, issuedCommands);
      }
    } else if (!mFormation.empty()) {
      EntitySetTemplate<Unit> platoonUnits = GetPlatoonUnits();
      const int formationScriptIndex = formationDb->GetScriptIndex(mFormation.c_str(), &platoonUnits);
      IssuePlatoonMoveToLocationCommand(mSim, platoonUnits, pos, formationScriptIndex, issuedCommands);
    } else {
      for (std::int32_t squadClassIndex = 1; squadClassIndex < 6; ++squadClassIndex) {
        if (squadClass != kAllSquadClasses && std::to_underlying(squadClass) != squadClassIndex) {
          continue;
        }

        if (CSquad* const squad = GetSquad(static_cast<ESquadClass>(squadClassIndex))) {
          EntitySetTemplate<Unit> squadUnits = squad->GetUnitSet();
          const int formationScriptIndex = formationDb->GetScriptIndex(squad->mName.c_str(), &squadUnits);
          IssuePlatoonMoveToLocationCommand(mSim, squadUnits, pos, formationScriptIndex, issuedCommands);
        }
      }
    }

    return issuedCommands;
  }

  /**
   * Issues one aggressive-move order to a prepared unit set at `pos`.
   */
  static void IssuePlatoonAggressiveMoveCommand(
    Sim* const sim,
    EntitySetTemplate<Unit>& units,
    const moho::math::Vector3f& pos,
    const int formationScriptIndex,
    fa::vector<WeakPtr<CUnitCommand>>& issuedCommands
  )
  {
    SSTICommandIssueData commandIssueData(
      formationScriptIndex >= 0 ? EUnitCommandType::UNITCOMMAND_FormAggressiveMove
                                : EUnitCommandType::UNITCOMMAND_AggressiveMove
    );
    commandIssueData.mTarget.mType = EAiTargetType::AITARGET_Ground;
    commandIssueData.mTarget.mEnt = static_cast<std::uint32_t>(kGroundTargetEntitySentinel);
    commandIssueData.mTarget.mPos = pos;
    commandIssueData.unk38 =
      formationScriptIndex > 0 ? formationScriptIndex : 0; // formation script index, clamped to >= 0
    commandIssueData.mOri = Zeroed<moho::math::Quaternionf>();
    commandIssueData.unk4C = 1.0f; // orientation weight

    CUnitCommand* const issuedCommand = IssueCommandToSelectedUnits(sim, units, commandIssueData, false);
    if (issuedCommand != nullptr) {
      issuedCommands.push_back(WeakPtr<CUnitCommand>(issuedCommand));
    }
  }

  /**
   * Snaps `pos` to the terrain/water surface, then orders an aggressive move there. If the platoon has a named
   * formation it moves the whole platoon as one formation set.
   */
  fa::vector<WeakPtr<CUnitCommand>> CPlatoon::AggressiveMoveToLocation(
    moho::math::Vector3f& pos,
    const ESquadClass squadClass
  )
  {
    // Snap the requested point to the terrain (or water, when higher) surface.
    STIMap* const mapData = mSim->mMapData;
    float surfaceElevation = mapData->mHeightField->GetElevation(pos.x, pos.z);
    const float waterElevation =
      mapData->GetWaterElevationAt(pos.x, pos.z); // Added in our engine implementation: per position
    if (waterElevation > surfaceElevation) {
      surfaceElevation = waterElevation;
    }
    pos.y = surfaceElevation;

    fa::vector<WeakPtr<CUnitCommand>> issuedCommands{};

    CAiFormationDBImpl* const formationDb = mSim->mFormationDB;

    if (mFormation.empty()) {
      for (std::int32_t squadClassIndex = 1; squadClassIndex < 6; ++squadClassIndex) {
        if (squadClass != kAllSquadClasses && std::to_underlying(squadClass) != squadClassIndex) {
          continue;
        }

        if (CSquad* const squad = GetSquad(static_cast<ESquadClass>(squadClassIndex))) {
          EntitySetTemplate<Unit> squadUnits = squad->GetUnitSet();
          const int formationScriptIndex = formationDb->GetScriptIndex(squad->mName.c_str(), &squadUnits);
          IssuePlatoonAggressiveMoveCommand(mSim, squadUnits, pos, formationScriptIndex, issuedCommands);
        }
      }
    } else {
      EntitySetTemplate<Unit> platoonUnits = GetPlatoonUnits();
      const int formationScriptIndex = formationDb->GetScriptIndex(mFormation.c_str(), &platoonUnits);
      IssuePlatoonAggressiveMoveCommand(mSim, platoonUnits, pos, formationScriptIndex, issuedCommands);
    }

    return issuedCommands;
  }

  /**
   * Snaps `targetPos.y` to the terrain/water surface, collects transport-capable (and alive, not-being-built) units
   * across all squad classes, and issues a single `UNITCOMMAND_Ferry` to that ground point.
   */
  fa::vector<WeakPtr<CUnitCommand>> CPlatoon::FerryToLocation(
    moho::math::Vector3f& targetPos
  )
  {
    fa::vector<WeakPtr<CUnitCommand>> issuedCommands{};

    // Snap the requested point to the terrain (or water, when higher) surface.
    STIMap* const mapData = mSim->mMapData;
    float surfaceElevation = mapData->mHeightField->GetElevation(targetPos.x, targetPos.z);
    const float waterElevation =
      mapData->GetWaterElevationAt(targetPos.x, targetPos.z); // Added in our engine implementation: per position
    if (waterElevation > surfaceElevation) {
      surfaceElevation = waterElevation;
    }
    targetPos.y = surfaceElevation;

    EntitySetTemplate<Unit> transports{};
    for (std::int32_t squadClassIndex = 1; squadClassIndex < 6; ++squadClassIndex) {
      if (CSquad* const squad = GetSquad(static_cast<ESquadClass>(squadClassIndex))) {
        EntitySetTemplate<Unit> squadUnits = squad->GetUnitSet();
        for (Entity* const* entry = squadUnits.mVec.begin(); entry != squadUnits.mVec.end(); ++entry) {
          Unit* const unit = static_cast<Unit*>(*entry);
          if (unit == nullptr || unit->IsDead() || unit->IsBeingBuilt()) {
            continue;
          }
          if (unit->IsInCategory("TRANSPORTATION")) {
            (void)transports.Add(unit);
          }
        }
      }
    }

    if (!transports.Empty()) {
      SSTICommandIssueData commandIssueData(EUnitCommandType::UNITCOMMAND_Ferry);
      commandIssueData.mTarget.mType = EAiTargetType::AITARGET_Ground;
      commandIssueData.mTarget.mEnt = static_cast<std::uint32_t>(kGroundTargetEntitySentinel);
      commandIssueData.mTarget.mPos = targetPos;

      CUnitCommand* const issuedCommand = IssueCommandToSelectedUnits(mSim, transports, commandIssueData, false);
      if (issuedCommand != nullptr) {
        issuedCommands.push_back(WeakPtr<CUnitCommand>(issuedCommand));
      }
    }

    return issuedCommands;
  }

  /**
   * Snaps `pos` to the terrain/water surface, then walks every squad class (1..5) looking for alive, not-being-built
   * transport/carrier units.
   */
  fa::vector<WeakPtr<CUnitCommand>> CPlatoon::UnloadUnitsAtLocation(
    const EntityCategorySet* const category,
    moho::math::Vector3f& pos
  )
  {
    fa::vector<WeakPtr<CUnitCommand>> issuedCommands{};

    // Snap the requested point to the terrain (or water, when higher) surface.
    STIMap* const mapData = mSim->mMapData;
    float surfaceElevation = mapData->mHeightField->GetElevation(pos.x, pos.z);
    const float waterElevation =
      mapData->GetWaterElevationAt(pos.x, pos.z); // Added in our engine implementation: per position
    if (waterElevation > surfaceElevation) {
      surfaceElevation = waterElevation;
    }
    pos.y = surfaceElevation;

    EntitySetTemplate<Unit> unitsToUnload{};
    for (std::int32_t squadClassIndex = 1; squadClassIndex < 6; ++squadClassIndex) {
      if (CSquad* const squad = GetSquad(static_cast<ESquadClass>(squadClassIndex))) {
        EntitySetTemplate<Unit> squadUnits = squad->GetUnitSet();
        for (Entity* const* entry = squadUnits.mVec.begin(); entry != squadUnits.mVec.end(); ++entry) {
          Unit* const carrier = static_cast<Unit*>(*entry);
          if (carrier == nullptr || carrier->IsDead() || carrier->IsBeingBuilt()) {
            continue;
          }
          if (!carrier->IsInCategory("TRANSPORTATION") && !carrier->IsInCategory("CARRIER")) {
            continue;
          }

          bool carrierGaveUpAUnit = false;
          for (Entity* const attachedEntity : carrier->GetAttachedEntities()) {
            Unit* const heldUnit = attachedEntity->IsUnit();
            if (heldUnit == nullptr) {
              continue;
            }
            const std::uint32_t ordinal = heldUnit->GetBlueprint()->mBlueprintOrdinal;
            if (category->mBits.Contains(ordinal)) {
              (void)unitsToUnload.Add(heldUnit);
              carrierGaveUpAUnit = true;
            }
          }
          if (carrierGaveUpAUnit) {
            (void)unitsToUnload.Add(carrier);
          }
        }
      }
    }

    if (!unitsToUnload.Empty()) {
      SSTICommandIssueData commandIssueData(EUnitCommandType::UNITCOMMAND_TransportUnloadSpecificUnits);
      commandIssueData.mTarget.mType = EAiTargetType::AITARGET_Ground;
      commandIssueData.mTarget.mEnt = static_cast<std::uint32_t>(kGroundTargetEntitySentinel);
      commandIssueData.mTarget.mPos = pos;

      CUnitCommand* const issuedCommand = IssueCommandToSelectedUnits(mSim, unitsToUnload, commandIssueData, false);
      if (issuedCommand != nullptr) {
        issuedCommands.push_back(WeakPtr<CUnitCommand>(issuedCommand));
      }
    }

    return issuedCommands;
  }

  /**
   * Collects transport/carrier units (alive, not-being-built) across all squad
   * classes and issues one `UNITCOMMAND_TransportUnloadUnits` to `targetPos`.
   */
  fa::vector<WeakPtr<CUnitCommand>> CPlatoon::UnloadAllAtLocation(
    const moho::math::Vector3f& targetPos
  )
  {
    fa::vector<WeakPtr<CUnitCommand>> issuedCommands{};

    EntitySetTemplate<Unit> carriers{};
    for (std::int32_t squadClassIndex = 1; squadClassIndex < 6; ++squadClassIndex) {
      if (CSquad* const squad = GetSquad(static_cast<ESquadClass>(squadClassIndex))) {
        EntitySetTemplate<Unit> squadUnits = squad->GetUnitSet();
        for (Entity* const* entry = squadUnits.mVec.begin(); entry != squadUnits.mVec.end(); ++entry) {
          Unit* const unit = static_cast<Unit*>(*entry);
          if (unit == nullptr || unit->IsDead() || unit->IsBeingBuilt()) {
            continue;
          }
          if (unit->IsInCategory("TRANSPORTATION") || unit->IsInCategory("CARRIER")) {
            (void)carriers.Add(unit);
          }
        }
      }
    }

    if (!carriers.Empty()) {
      SSTICommandIssueData commandIssueData(EUnitCommandType::UNITCOMMAND_TransportUnloadUnits);
      commandIssueData.mTarget.mType = EAiTargetType::AITARGET_Ground;
      commandIssueData.mTarget.mEnt = static_cast<std::uint32_t>(kGroundTargetEntitySentinel);
      commandIssueData.mTarget.mPos = targetPos;

      CUnitCommand* const issuedCommand = IssueCommandToSelectedUnits(mSim, carriers, commandIssueData, false);
      if (issuedCommand != nullptr) {
        issuedCommands.push_back(WeakPtr<CUnitCommand>(issuedCommand));
      }
    }

    return issuedCommands;
  }

  /**
   * Issues one patrol order over `units` toward `target`. When a valid formation script resolved and the set holds more
   * than one unit, issues UNITCOMMAND_FormPatrol carrying the formation script index and an identity orientation.
   */
  static void IssuePlatoonPatrolCommand(
    Sim* const sim,
    EntitySetTemplate<Unit>& units,
    const moho::math::Vector3f& target,
    const int formationScriptIndex
  )
  {
    const bool useFormation = formationScriptIndex >= 0 && units.Size() > 1u;

    SSTICommandIssueData commandIssueData(
      useFormation ? EUnitCommandType::UNITCOMMAND_FormPatrol : EUnitCommandType::UNITCOMMAND_Patrol
    );
    commandIssueData.mTarget.mType = EAiTargetType::AITARGET_Ground;
    commandIssueData.mTarget.mEnt = static_cast<std::uint32_t>(kGroundTargetEntitySentinel);
    commandIssueData.mTarget.mPos = target;

    if (useFormation) {
      commandIssueData.unk38 = formationScriptIndex; // formation script index
      commandIssueData.mOri = Zeroed<moho::math::Quaternionf>();
      commandIssueData.unk4C = 1.0f; // FormPatrol orientation weight
    }

    (void)IssueCommandToSelectedUnits(sim, units, commandIssueData, false);
  }

  /**
   * Issues a patrol order for the platoon toward `target`, first snapping the point to the map/water surface elevation.
   * If the platoon has a named formation it patrols the whole platoon as one formation set.
   */
  void CPlatoon::Patrol(
    moho::math::Vector3f& target,
    const ESquadClass squadClass
  )
  {
    // Snap the requested point to the terrain (or water, when higher) surface.
    STIMap* const mapData = mSim->mMapData;
    float surfaceElevation = mapData->mHeightField->GetElevation(target.x, target.z);
    const float waterElevation =
      mapData->GetWaterElevationAt(target.x, target.z); // Added in our engine implementation: per position
    if (waterElevation > surfaceElevation) {
      surfaceElevation = waterElevation;
    }
    target.y = surfaceElevation;

    CAiFormationDBImpl* const formationDb = mSim->mFormationDB;

    // Platoon-wide formation patrol.
    if (!mFormation.empty()) {
      EntitySetTemplate<Unit> platoonUnits = GetPlatoonUnits();
      const int formationScriptIndex = formationDb->GetScriptIndex(mFormation.c_str(), &platoonUnits);
      IssuePlatoonPatrolCommand(mSim, platoonUnits, target, formationScriptIndex);
      return;
    }

    // Per-squad-class patrol: each requested class patrols on its own.
    for (std::int32_t squadClassIndex = 1; squadClassIndex < 6; ++squadClassIndex) {
      if (squadClass != kAllSquadClasses && std::to_underlying(squadClass) != squadClassIndex) {
        continue;
      }

      if (CSquad* const squad = GetSquad(static_cast<ESquadClass>(squadClassIndex))) {
        EntitySetTemplate<Unit> squadUnits = squad->GetUnitSet();
        const int formationScriptIndex = formationDb->GetScriptIndex(squad->mName.c_str(), &squadUnits);
        IssuePlatoonPatrolCommand(mSim, squadUnits, target, formationScriptIndex);
      }
    }
  }

  fa::vector<WeakPtr<CUnitCommand>> CPlatoon::GuardTarget(
    Unit* const guardTarget,
    const ESquadClass squadClass
  )
  {
    fa::vector<WeakPtr<CUnitCommand>> issuedCommands{};

    const auto issueGuardOnUnits = [&](EntitySetTemplate<Unit>& units) {
      SSTICommandIssueData commandIssueData(EUnitCommandType::UNITCOMMAND_Guard);
      commandIssueData.mTarget.mType = EAiTargetType::AITARGET_Entity;
      commandIssueData.mTarget.mEnt = static_cast<std::uint32_t>(guardTarget->GetEntityId());
      commandIssueData.mTarget.mPos.x = 0.0f;
      commandIssueData.mTarget.mPos.y = 0.0f;
      commandIssueData.mTarget.mPos.z = 0.0f;

      CUnitCommand* const issuedCommand = IssueCommandToSelectedUnits(mSim, units, commandIssueData, false);
      if (issuedCommand != nullptr) {
        issuedCommands.push_back(WeakPtr<CUnitCommand>(issuedCommand));
      }
    };

    if (mFormation.empty()) {
      for (std::int32_t squadClassIndex = 1; squadClassIndex <= 2; ++squadClassIndex) {
        if (squadClass != kAllSquadClasses && std::to_underlying(squadClass) != squadClassIndex) {
          continue;
        }

        if (CSquad* const squad = GetSquad(static_cast<ESquadClass>(squadClassIndex))) {
          EntitySetTemplate<Unit> squadUnits = squad->GetUnitSet();
          issueGuardOnUnits(squadUnits);
        }
      }
    } else {
      EntitySetTemplate<Unit> formationUnits = GetPlatoonUnits();
      issueGuardOnUnits(formationUnits);
    }

    return issuedCommands;
  }

  void CPlatoon::DestroySquads(
    const ESquadClass squadClass
  )
  {
    mHasLuaList = false;

    EntitySetTemplate<Unit> doomedUnits{};
    for (std::int32_t squadClassIndex = 1; squadClassIndex < std::to_underlying(kAllSquadClasses); ++squadClassIndex) {
      if (squadClass != kAllSquadClasses && std::to_underlying(squadClass) != squadClassIndex) {
        continue;
      }

      if (CSquad* const squad = GetSquad(static_cast<ESquadClass>(squadClassIndex))) {
        const EntitySetTemplate<Unit> squadUnits = squad->GetUnitSet();
        for (Entity* const entity : squadUnits.mVec) {
          Unit* const unit = static_cast<Unit*>(entity);
          if (unit != nullptr && !unit->IsDead()) {
            (void)doomedUnits.Add(unit);
          }
        }
        squad->RemoveUnits(squadUnits);
      }
    }

    SSTICommandIssueData commandIssueData(EUnitCommandType::UNITCOMMAND_DestroySelf);
    (void)IssueCommandToSelectedUnits(mSim, doomedUnits, commandIssueData, false);
  }

  /**
   * Collects the ferry-beacon units the platoon is currently ferrying to: for every platoon unit in the Ferrying state.
   */
  void CPlatoon::GetFerryBeacons(
    EntitySetTemplate<Unit>& outBeacons
  )
  {
    EntitySetTemplate<Unit> platoonUnits = GetPlatoonUnits();

    for (Entity* const* entry = platoonUnits.mVec.begin(); entry != platoonUnits.mVec.end(); ++entry) {
      Unit* const unit = static_cast<Unit*>(*entry);
      if (unit == nullptr || !unit->IsUnitState(EUnitState::UNITSTATE_Ferrying)) {
        continue;
      }
      if (Unit* const beacon = unit->GetTransportFerryBeacon()) {
        (void)outBeacons.Add(beacon);
      }
    }
  }

  /**
   * Scans every squad class (1..5) of the platoon and collects the alive, not-being-built, mobile units whose blueprint
   * ordinal is a member of `category` into a single set.
   */
  fa::vector<WeakPtr<CUnitCommand>> CPlatoon::UseFerryBeacon(
    const EntityCategorySet* const category,
    Unit* const beacon
  )
  {
    fa::vector<WeakPtr<CUnitCommand>> issuedCommands{};

    EntitySetTemplate<Unit> loadableUnits{};
    for (std::int32_t squadClassIndex = 1; squadClassIndex < 6; ++squadClassIndex) {
      if (CSquad* const squad = GetSquad(static_cast<ESquadClass>(squadClassIndex))) {
        EntitySetTemplate<Unit> squadUnits = squad->GetUnitSet();
        for (Entity* const* entry = squadUnits.mVec.begin(); entry != squadUnits.mVec.end(); ++entry) {
          Unit* const unit = static_cast<Unit*>(*entry);
          if (unit == nullptr || unit->IsDead() || unit->IsBeingBuilt() || !unit->IsMobile()) {
            continue;
          }
          // The category bitset is keyed by the blueprint's category-bit index
          // (REntityBlueprint::mBlueprintOrdinal).
          const std::uint32_t ordinal = unit->GetBlueprint()->mBlueprintOrdinal;
          if (category->mBits.Contains(ordinal)) {
            (void)loadableUnits.Add(unit);
          }
        }
      }
    }

    if (!loadableUnits.Empty()) {
      SSTICommandIssueData commandIssueData(EUnitCommandType::UNITCOMMAND_TransportLoadUnits);
      commandIssueData.mTarget.mType = EAiTargetType::AITARGET_Entity;
      commandIssueData.mTarget.mEnt = static_cast<std::uint32_t>(beacon->id_);
      commandIssueData.mTarget.mPos.x = 0.0f;
      commandIssueData.mTarget.mPos.y = 0.0f;
      commandIssueData.mTarget.mPos.z = 0.0f;

      CUnitCommand* const issuedCommand = IssueCommandToSelectedUnits(mSim, loadableUnits, commandIssueData, false);
      if (issuedCommand != nullptr) {
        issuedCommands.push_back(WeakPtr<CUnitCommand>(issuedCommand));
      }
    }

    return issuedCommands;
  }

  /**
   * Accumulates units from the matching squad classes (1..5, or all when `kAllSquadClasses`) into one set, appends the
   * teleporter unit, and issues a single `UNITCOMMAND_TransportLoadUnits` targeting the teleporter.
   */
  fa::vector<WeakPtr<CUnitCommand>> CPlatoon::UseTeleporter(
    Unit* const teleporter,
    const ESquadClass squadClass
  )
  {
    fa::vector<WeakPtr<CUnitCommand>> issuedCommands{};

    EntitySetTemplate<Unit> selectedUnits{};
    for (std::int32_t squadClassIndex = 1; squadClassIndex < 6; ++squadClassIndex) {
      if (squadClass != kAllSquadClasses && std::to_underlying(squadClass) != squadClassIndex) {
        continue;
      }

      if (CSquad* const squad = GetSquad(static_cast<ESquadClass>(squadClassIndex))) {
        EntitySetTemplate<Unit> squadUnits = squad->GetUnitSet();
        for (Entity* const* entry = squadUnits.mVec.begin(); entry != squadUnits.mVec.end(); ++entry) {
          (void)selectedUnits.Add(static_cast<Unit*>(*entry));
        }
      }
    }

    if (!selectedUnits.Empty() && teleporter != nullptr) {
      (void)selectedUnits.Add(teleporter);

      SSTICommandIssueData commandIssueData(EUnitCommandType::UNITCOMMAND_TransportLoadUnits);
      commandIssueData.mTarget.mType = EAiTargetType::AITARGET_Entity;
      commandIssueData.mTarget.mEnt = static_cast<std::uint32_t>(teleporter->GetEntityId());
      commandIssueData.mTarget.mPos.x = 0.0f;
      commandIssueData.mTarget.mPos.y = 0.0f;
      commandIssueData.mTarget.mPos.z = 0.0f;

      CUnitCommand* const issuedCommand = IssueCommandToSelectedUnits(mSim, selectedUnits, commandIssueData, false);
      if (issuedCommand != nullptr) {
        issuedCommands.push_back(WeakPtr<CUnitCommand>(issuedCommand));
      }
    }

    return issuedCommands;
  }

  /**
   * Publishes CPlatoon's method table as `moho.platoon_methods`;
   * /lua/sim/Platoon.lua builds its class from this table.
   */
  moho::CScrLuaInitForm* register_moho_platoon_methods()
  {
    static moho::CScrLuaClassBinder binder(
      SimLuaInitSet(),
      "moho.platoon_methods",
      &moho::CScrLuaMetatableFactory<moho::CPlatoon>::Instance(),
      "CPlatoon",
      ""
    );
    return &binder;
  }
} // namespace moho

namespace
{
  struct CPlatoonLuaBindingBootstrap
  {
    CPlatoonLuaBindingBootstrap()
    {
      (void)moho::register_CPlatoonCanConsiderFormingPlatoon_LuaFuncDef();
      (void)moho::func_CPlatoonGetPlatoonUnits_LuaFuncDef();
      (void)moho::func_CPlatoonCanFormPlatoon_LuaFuncDef();
      (void)moho::func_CPlatoonFormPlatoon_LuaFuncDef();
      (void)moho::func_CPlatoonIsOpponentAIRunning_LuaFuncDef();
      (void)moho::func_CPlatoonDisbandOnIdle_LuaFuncDef();
      (void)moho::func_CPlatoonIsCommandsActive_LuaFuncDef();
      (void)moho::func_CPlatoonIsAttacking_LuaFuncDef();
      (void)moho::func_CPlatoonIsMoving_LuaFuncDef();
      (void)moho::func_CPlatoonIsPatrolling_LuaFuncDef();
      (void)moho::func_CPlatoonIsFerrying_LuaFuncDef();
      (void)moho::func_CPlatoonSetPrioritizedTargetList_LuaFuncDef();
      (void)moho::func_CPlatoonFindPrioritizedUnit_LuaFuncDef();
      (void)moho::func_CPlatoonFindClosestUnit_LuaFuncDef();
      (void)moho::func_CPlatoonFindClosestUnitToBase_LuaFuncDef();
      (void)moho::func_CPlatoonFindFurthestUnit_LuaFuncDef();
      (void)moho::func_CPlatoonFindHighestValueUnit_LuaFuncDef();
      (void)moho::func_CPlatoonCanAttackTarget_LuaFuncDef();
      (void)moho::func_CPlatoonStop_LuaFuncDef();
      (void)moho::func_CPlatoonAttackTarget_LuaFuncDef();
      (void)moho::func_CPlatoonMoveToTarget_LuaFuncDef();
      (void)moho::func_CPlatoonMoveToLocation_LuaFuncDef();
      (void)moho::func_CPlatoonAggressiveMoveToLocation_LuaFuncDef();
      (void)moho::func_CPlatoonFerryToLocation_LuaFuncDef();
      (void)moho::func_CPlatoonLoadUnits_LuaFuncDef();
      (void)moho::func_CPlatoonUnloadUnitsAtLocation_LuaFuncDef();
      (void)moho::func_CPlatoonUnloadAllAtLocation_LuaFuncDef();
      (void)moho::func_CPlatoonPatrol_LuaFuncDef();
      (void)moho::func_CPlatoonGuardTarget_LuaFuncDef();
      (void)moho::func_CPlatoonDestroy_LuaFuncDef();
      (void)moho::func_CPlatoonGetFerryBeacons_LuaFuncDef();
      (void)moho::func_CPlatoonUseFerryBeacon_LuaFuncDef();
      (void)moho::func_CPlatoonUseTeleporter_LuaFuncDef();
      (void)moho::func_CPlatoonSetPlatoonFormationOverride_LuaFuncDef();
      (void)moho::func_CPlatoonGetPlatoonLifetimeStats_LuaFuncDef();
      (void)moho::func_CPlatoonCalculatePlatoonThreat_LuaFuncDef();
      (void)moho::func_CPlatoonCalculatePlatoonThreatAroundPosition_LuaFuncDef();
      (void)moho::func_CPlatoonPlatoonCategoryCountAroundPosition_LuaFuncDef();
      (void)moho::func_CPlatoonPlatoonCategoryCount_LuaFuncDef();
      (void)::moho::register_moho_platoon_methods();
    }
  };

  [[maybe_unused]] CPlatoonLuaBindingBootstrap gCPlatoonLuaBindingBootstrap;
  /**
   * Drives this file's Lua binder definitions.
   *
   * Each `func_*_LuaFuncDef` builds a function-local `CScrLuaBinder` and links
   * it into its init-form set.
   *
   * This object is that call, and the source-level invocation that keeps these
   * definitions off the linker's dead-strip list.
   */
  struct CPlatoonLuaFuncDefBootstrap
  {
    CPlatoonLuaFuncDefBootstrap()
    {
      (void)::moho::func_CPlatoonGetPersonality_LuaFuncDef();
      (void)::moho::func_CPlatoonGetBrain_LuaFuncDef();
      (void)::moho::func_CPlatoonGetFactionIndex_LuaFuncDef();
      (void)::moho::func_CPlatoonUniquelyNamePlatoon_LuaFuncDef();
      (void)::moho::func_CPlatoonGetPlatoonUniqueName_LuaFuncDef();
      (void)::moho::func_CPlatoonGetAIPlan_LuaFuncDef();
      (void)::moho::func_CPlatoonSwitchAIPlan_LuaFuncDef();
      (void)::moho::func_CPlatoonGetPlatoonPosition_LuaFuncDef();
      (void)::moho::func_CPlatoonGetSquadPosition_LuaFuncDef();
      (void)::moho::func_CPlatoonGetSquadUnits_LuaFuncDef();
    }
  };

  const CPlatoonLuaFuncDefBootstrap gCPlatoonLuaFuncDefBootstrap{};
} // namespace

namespace moho
{
  void CSquad::MemberConstruct(
    scfa::ReadArchive&,
    const int,
    const scfa::RRef&,
    scfa::SerConstructResult& result
  )
  {
    result.SetUnowned(scfa::MakeRRef(new CSquad()), 0u);
  }

  struct CSquadConstruct : scfa::SerConstructHelper<CSquad>
  {};

  struct CSquadSerializer : scfa::SerSaveLoadHelper<CSquad>
  {};
} // namespace moho

namespace
{
  moho::CSquadConstruct gCSquadConstruct;

  moho::CSquadSerializer gCSquadSerializer;
} // namespace

namespace moho
{
  struct CPlatoonConstruct : scfa::SerConstructHelper<CPlatoon>
  {};

  struct CPlatoonSerializer : scfa::SerSaveLoadHelper<CPlatoon>
  {};
} // namespace moho

namespace
{
  moho::CPlatoonConstruct gCPlatoonConstruct;

  moho::CPlatoonSerializer gCPlatoonSerializer;
} // namespace

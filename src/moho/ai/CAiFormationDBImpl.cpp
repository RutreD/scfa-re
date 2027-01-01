// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/unit/CUnitCommand.h"
#include "moho/ai/CAiFormationDBImpl.h"

#include <cstddef>
#include <cstdint>
#include <typeinfo>

#include "scfa/core/containers/ArchiveSerialization.h"
#include "scfa/core/containers/ReadArchive.h"
#include "scfa/core/containers/String.h"
#include "scfa/core/containers/WriteArchive.h"
#include "scfa/core/reflection/Reflection.h"
#include "scfa/core/reflection/SerializationError.h"
#include "lua/LuaObject.h"
#include "lua/LuaTableIterator.h"
#include "moho/ai/CAiFormationInstance.h"
#include "moho/lua/CScrLuaObjectFactory.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/unit/core/Unit.h"
#include "moho/entity/Entity.h"
#include "moho/sim/Sim.h"
#include "moho/sim/FafGameVersion.h"
#include "moho/sim/SimWorkerPool.h"
#include "moho/console/CConCommand.h"
#include <vector>

using namespace moho;

namespace
{

  [[nodiscard]] scfa::RRef MakeSimRef(
    Sim* sim
  )
  {
    scfa::RRef out{};
    scfa::RType* const staticType = scfa::RTypeOf<Sim>();
    out.mObj = nullptr;
    out.mType = staticType;
    if (!sim || !staticType) {
      out.mObj = sim;
      return out;
    }

    scfa::RType* const dynamicType = scfa::LookupRType(typeid(*sim));
    std::int32_t baseOffset = 0;
    const bool isDerived = dynamicType != nullptr && dynamicType->IsDerivedFrom(staticType, &baseOffset);
    if (!isDerived) {
      out.mObj = sim;
      out.mType = dynamicType ? dynamicType : staticType;
      return out;
    }

    out.mObj = scfa::CompleteObject(sim, baseOffset);
    out.mType = dynamicType;
    return out;
  }

  [[nodiscard]] Sim* ReadPointerSim(
    scfa::ReadArchive* const archive,
    const scfa::RRef& ownerRef
  )
  {
    const scfa::TrackedPointerInfo& tracked = scfa::ReadRawPointer(archive, ownerRef);
    if (!tracked.object) {
      return nullptr;
    }

    scfa::RType* const expectedType = scfa::RTypeOf<Sim>();
    if (!expectedType || !tracked.type) {
      return static_cast<Sim*>(tracked.object);
    }

    scfa::RRef source{};
    source.mObj = tracked.object;
    source.mType = tracked.type;
    const scfa::RRef upcast = scfa::REF_UpcastPtr(source, expectedType);
    if (upcast.mObj) {
      return static_cast<Sim*>(upcast.mObj);
    }

    const char* const expected = expectedType->GetName();
    const char* const actual = source.GetTypeName();
    const fa::string message = scfa::STR_Printf(
      "Archive read failure: expected a pointer to some object of type \"%s\", but found an object of type \"%s\" "
      "instead",
      expected ? expected : "Sim",
      actual ? actual : "null"
    );
    throw scfa::SerializationError(message.c_str());
  }

  void WritePointerSim(
    scfa::WriteArchive* const archive,
    Sim* const sim,
    const scfa::RRef& ownerRef
  )
  {
    const scfa::RRef objectRef = MakeSimRef(sim);
    scfa::WriteRawPointer(archive, objectRef, scfa::TrackedPointerState::Unowned, ownerRef);
  }

  constexpr const char* kFormationModulePath = "/lua/formations.lua";
  constexpr const char* kFormationBuckets[] = {
    "SurfaceFormations",
    "AirFormations",
  };
  constexpr const char* kPickBestFinalFormationIndexName = "PickBestFinalFormationIndex";
  constexpr int kFormationBucketCount = static_cast<int>(sizeof(kFormationBuckets) / sizeof(kFormationBuckets[0]));

  /**
   * Distinct from `kFormationBuckets`: `PickBestTravelFormationIndex` (Lua)
   * takes a per-type name string covering all three `EFormationType` values,
   * including a dedicated "Combo" name for `Mixed`, unlike the two-entry
   * script-bucket table the other `FORMATION_*` helpers clamp into.
   */
  constexpr const char* kFormationTravelTypeNames[] = {
    "SurfaceFormations",
    "AirFormations",
    "ComboFormations",
  };
  constexpr const char* kPickBestTravelFormationIndexName = "PickBestTravelFormationIndex";

  [[nodiscard]] int ToFormationBucketIndex(
    const EFormationType type
  )
  {
    const int bucket = static_cast<int>(type);
    if (bucket < 0 || bucket >= kFormationBucketCount) {
      return 0;
    }
    return bucket;
  }

  /**
   * The formation bucket of a unit set: Surface when no unit flies, Air when every unit does, Mixed otherwise. Each
   * entry is the unit's `Entity`, so the unit is its `-8` downcast.
   */
  [[nodiscard]] int ResolveFormationBucketTypeFromUnitSet(
    const moho::EntitySetTemplate<moho::Unit>* const unitSet
  )
  {
    if (unitSet == nullptr) {
      return 0;
    }

    const auto& entries = unitSet->mVec;
    if (entries.empty()) {
      return 0;
    }

    bool hasAirBucket = false;
    bool hasNonAirBucket = false;

    for (const moho::Entity* const entry : entries) {
      const moho::Unit* const unit = static_cast<const moho::Unit*>(entry);
      const moho::RUnitBlueprint* const blueprint = (unit != nullptr) ? unit->GetBlueprint() : nullptr;

      if (blueprint != nullptr && blueprint->Physics.MotionType == moho::RULEUMT_Air) {
        hasAirBucket = true;
      } else {
        hasNonAirBucket = true;
      }
    }

    if (!hasAirBucket) {
      return 0;
    }

    return hasNonAirBucket ? 2 : 1;
  }

} // namespace

/**
 * Loads `/lua/formations.lua`, resolves the selected formation bucket table,
 * and returns the number of scripts in that bucket.
 */
unsigned int moho::FORMATION_GetNumScripts(
  LuaPlus::LuaState* const state,
  const EFormationType formationType
)
{
  fa::string bucketName{kFormationBuckets[ToFormationBucketIndex(formationType)]};

  LuaPlus::LuaObject module = SCR_ImportLuaModule(state, kFormationModulePath);
  if (module.IsNil()) {
    scfa::Warnf("formations module failed to load -- formations not usable.");
    return 0;
  }

  LuaPlus::LuaObject scripts = module.GetByName(bucketName.c_str());
  if (!scripts.IsTable()) {
    scfa::Warnf("The formations module defined no formations at all.  Odd?");
    return 0;
  }

  return static_cast<unsigned int>(scripts.GetN());
}

/**
 * Loads `/lua/formations.lua`, resolves the selected formation bucket table,
 * and returns the script-name string for the requested index.
 */
const char* moho::FORMATION_GetScriptName(
  LuaPlus::LuaState* const state,
  const int scriptIndex,
  const EFormationType formationType
)
{
  if (!state) {
    return nullptr;
  }

  fa::string bucketName{kFormationBuckets[ToFormationBucketIndex(formationType)]};

  LuaPlus::LuaObject module = SCR_ImportLuaModule(state, kFormationModulePath);
  if (module.IsNil()) {
    scfa::Warnf("formations module failed to load -- formations not usable.");
    return nullptr;
  }

  LuaPlus::LuaObject scripts = module.GetByName(bucketName.c_str());
  if (!scripts.IsTable()) {
    scfa::Warnf("The formations module defined no formations at all.  Odd?");
    return nullptr;
  }

  const int scriptCount = scripts.GetN();
  const int luaIndex = (scriptIndex >= scriptCount) ? 1 : (scriptIndex + 1);
  LuaPlus::LuaObject scriptObject = scripts.GetByIndex(luaIndex);
  return scriptObject.GetString();
}

/**
 * Loads `/lua/formations.lua`, resolves the selected formation bucket table, and returns the zero-based index of the
 * requested script name (or `-1` if not present).
 */
int moho::FORMATION_GetScriptIndex(
  LuaPlus::LuaState* const state,
  const scfa::StrArg scriptName,
  const EFormationType formationType
)
{
  fa::string bucketName{kFormationBuckets[ToFormationBucketIndex(formationType)]};

  LuaPlus::LuaObject module = SCR_ImportLuaModule(state, kFormationModulePath);
  if (module.IsNil()) {
    scfa::Warnf("Formations module load failed -- no formations are available.");
    return 0;
  }

  LuaPlus::LuaObject scripts = module.GetByName(bucketName.c_str());
  if (!scripts.IsTable()) {
    scfa::Warnf("The formations module defined no formations at all.  Odd?");
    return 0;
  }

  const int scriptCount = scripts.GetN();
  for (int luaIndex = 1; luaIndex <= scriptCount; ++luaIndex) {
    LuaPlus::LuaObject scriptObj = scripts.GetByIndex(luaIndex);
    if (!scriptObj.IsString()) {
      continue;
    }

    const char* const candidate = scriptObj.GetString();
    if (scfa::STR_EqualsNoCase(candidate, scriptName)) {
      return luaIndex - 1;
    }
  }

  return -1;
}

/**
 * Calls `/lua/formations.lua`::`PickBestTravelFormationIndex(formationTypeName, dist)` and returns the chosen
 * travel-formation index (or `0` on import/lookup/call failure).
 */
int moho::FORMATION_PickTravelFormation(
  LuaPlus::LuaState* const state,
  const EFormationType formationType,
  const float dist
)
{
  LuaPlus::LuaObject formationTypeArg;
  formationTypeArg.AssignString(state, kFormationTravelTypeNames[static_cast<int>(formationType)]);

  LuaPlus::LuaObject distArg;
  distArg.AssignNumber(state, dist);

  LuaPlus::LuaObject module = SCR_ImportLuaModule(state, kFormationModulePath);
  if (!module.IsTable()) {
    return 0;
  }

  LuaPlus::LuaObject pickTravelFn = module.GetByName(kPickBestTravelFormationIndexName);
  if (!pickTravelFn.IsFunction()) {
    return 0;
  }

  lua_State* const rawState = state->m_state;
  const int savedTop = lua_gettop(rawState);

  pickTravelFn.PushStack(rawState);
  formationTypeArg.PushStack(rawState);
  distArg.PushStack(rawState);
  if (LuaCallProtected(rawState, 2, 1) != 0) {
    lua_settop(rawState, savedTop);
    return 0;
  }

  const LuaPlus::LuaStackObject resultSlot(state, -1);
  const LuaPlus::LuaObject result(resultSlot);
  const int travelFormationIndex = result.GetInteger();

  lua_settop(rawState, savedTop);
  return travelFormationIndex;
}

/**
 * Calls `/lua/formations.lua`::`PickBestFinalFormationIndex(formationType, radius)`
 * and returns the chosen formation index (or `0` on import/call failure).
 */
int moho::FORMATION_PickBestFormation(
  LuaPlus::LuaState* const state,
  const EFormationType formationType,
  const float radius
)
{
  LuaPlus::LuaObject formationTypeArg;
  formationTypeArg.AssignString(state, kFormationBuckets[ToFormationBucketIndex(formationType)]);

  LuaPlus::LuaObject radiusArg;
  radiusArg.AssignNumber(state, radius);

  LuaPlus::LuaObject module = SCR_ImportLuaModule(state, kFormationModulePath);
  if (!module.IsTable()) {
    return 0;
  }

  LuaPlus::LuaObject pickBestFn = module.GetByName(kPickBestFinalFormationIndexName);
  if (!pickBestFn.IsFunction()) {
    return 0;
  }

  lua_State* const rawState = state->m_state;
  const int savedTop = lua_gettop(rawState);

  pickBestFn.PushStack(rawState);
  formationTypeArg.PushStack(rawState);
  radiusArg.PushStack(rawState);
  if (LuaCallProtected(rawState, 2, 1) != 0) {
    lua_settop(rawState, savedTop);
    return 0;
  }

  const LuaPlus::LuaStackObject resultSlot(state, -1);
  const LuaPlus::LuaObject result(resultSlot);
  const int bestIndex = result.GetInteger();

  lua_settop(rawState, savedTop);
  return bestIndex;
}

/**
 * Releases each slot's category word lane and rebinds it to the inline run: `if (words.start != words.origin) {
 * delete[] words.start; words.start = words.origin; words.capacity = *words.origin; } words.finish = words.start;`
 */
void moho::ReleaseFormationScriptSlotCategoryStorage(
  SFormationScriptSlot* const first,
  SFormationScriptSlot* const last
) noexcept
{
  for (SFormationScriptSlot* slot = first; slot != last; ++slot) {
    slot->mCategory.mBits.mWords.ResetStorageToInline();
  }
}

moho::SFormationScriptResult::~SFormationScriptResult()
{
  ReleaseFormationScriptSlotCategoryStorage(mObjs.begin(), mObjs.end());
  mObjs.ResetStorageToInline();
}

/**
 * Imports `/lua/formations.lua`, resolves `scriptName` in it, and calls it with the caller's table of unit Lua objects.
 * Every returned five-element tuple `{offsetX, offsetZ, category, weight, flag}` becomes one `SFormationScriptSlot`.
 */
moho::SFormationScriptResult moho::FORMATION_RunScript(
  LuaPlus::LuaState* const state,
  RRuleGameRules* const gameRules,
  const scfa::StrArg scriptName,
  const LuaPlus::LuaObject& unitTable
)
{
  SFormationScriptResult result{};

  // The module lookup is the plain SCR_Import lane, and a non-table result
  // returns an empty, unsuccessful descriptor *without* a warning - unlike the
  // four sibling FORMATION_* entry points.
  LuaPlus::LuaObject module = SCR_Import(state, kFormationModulePath);
  if (!module.IsTable()) {
    return result;
  }

  LuaPlus::LuaObject scriptFunc = module.GetByName(scriptName);
  if (!scriptFunc.IsFunction()) {
    scfa::Warnf("Lua function %s to create a formation not found.", scriptName);
    return result;
  }

  lua_State* const rawState = state->m_state;
  const int savedTop = lua_gettop(rawState);

  scriptFunc.PushStack(state);
  unitTable.PushStack(state);
  if (LuaCallProtected(rawState, 1, 1) != 0) {
    const LuaPlus::LuaStackObject errorSlot(state, -1);
    scfa::Warnf("Formation script %s ran into error:\n%s", scriptName, errorSlot.GetString());
    lua_settop(rawState, savedTop);
    return result;
  }

  {
    const LuaPlus::LuaStackObject returnedSlot(state, -1);
    LuaPlus::LuaObject slotTable(returnedSlot);
    if (!slotTable.IsTable()) {
      scfa::Warnf("Formation script did not return a table!");
    } else {
      for (LuaPlus::LuaTableIterator entryIt(slotTable, 1); entryIt.IsValid(); entryIt.Next()) {
        LuaPlus::LuaObject entry = entryIt.GetValue();
        if (!entry.IsTable() || entry.GetCount() != 5) {
          scfa::Warnf("Formation slot is bad! Either not a table or number of params != 5.");
          continue;
        }

        // The slot is seeded with the caller's rules pointer as the category
        // universe handle before anything else; the category read below then
        // overwrites it with the category's own.
        SFormationScriptSlot slot{};
        slot.mCategory.mUniverse.mRules = gameRules;

        slot.mOffset.x = static_cast<float>(entry[1].GetNumber());
        slot.mOffset.z = static_cast<float>(entry[2].GetNumber());

        const EntityCategorySet* const category = func_GetCObj_EntityCategory(entry[3]);
        slot.mCategory.mUniverse = category->mUniverse;
        slot.mCategory.mBits.mFirstWordIndex = category->mBits.mFirstWordIndex;
        // `scfa::fastvector_uint::cpy` over the word lanes only - the two
        // reserved dwords are deliberately not carried across.
        slot.mCategory.mBits.mWords = category->mBits.mWords;

        slot.mWeight = static_cast<float>(entry[4].GetNumber());
        result.mSuccess = entry[5].GetBoolean();

        result.mObjs.push_back(slot);
      }
    }
  }

  lua_settop(rawState, savedTop);
  return result;
}

/**
 * Initializes formation-DB runtime lanes, binds the concrete vtable, and
 * seeds inline storage for the formation-instance fastvector.
 */
CAiFormationDBImpl::CAiFormationDBImpl() noexcept
  : IAiFormationDB()
  , mSim(nullptr)
  , mFormInstances()
{}

/**
 * Resets inline-backed formation-instance storage before base teardown.
 */
CAiFormationDBImpl::~CAiFormationDBImpl()
{
  mFormInstances.ResetStorageToInline();
}

/**
 * Reads serialized formation DB members from archive lanes.
 */
void CAiFormationDBImpl::MemberDeserialize(
  scfa::ReadArchive* const archive
)
{
  scfa::RRef owner{};
  mSim = ReadPointerSim(archive, owner);

  scfa::RType* const vectorType = scfa::RTypeOf<scfa::fastvector<IFormationInstance*>>();
  scfa::RRef vectorOwner{};
  archive->Read(vectorType, &mFormInstances, vectorOwner);
}

/**
 * Writes serialized formation DB members to archive lanes.
 */
void CAiFormationDBImpl::MemberSerialize(
  scfa::WriteArchive* const archive
) const
{
  scfa::RRef owner{};
  WritePointerSim(archive, mSim, owner);

  scfa::RType* const vectorType = scfa::RTypeOf<scfa::fastvector<IFormationInstance*>>();
  scfa::RRef vectorOwner{};
  archive->Write(vectorType, &mFormInstances, vectorOwner);
}

namespace moho
{
  bool sim_ParallelFormations = true;
  TConVar<bool> gTConVar_sim_ParallelFormations(
    "sim_ParallelFormations",
    "The formations' group updates run on the sim workers; plan refreshes (Lua) run first on the sim thread and the "
    "at-goal events are broadcast afterwards, both in formation order (same sim).",
    &sim_ParallelFormations
  );
} // namespace moho

void CAiFormationDBImpl::Update()
{
  // Added in our engine implementation (sim_ParallelFormations): an update writes only its own formation, except the
  // plan refresh, which can run Lua, the steering leaders' goals, which the path navigator folds into the sim checksum,
  // and the at-goal broadcast, which unstages the units' task threads. Those keep their order: each formation's refresh
  // and goals come first on the sim thread, in formation order, the groups part runs on the workers, then the held
  // events are broadcast in formation order. With the flow-field fix the arrival test also writes a shared settle
  // table, so that game keeps the serial pass.
  constexpr std::size_t kMinParallelFormations = 8u;
  const std::size_t count = static_cast<std::size_t>(mFormInstances.end() - mFormInstances.begin());
  if (
    sim_ParallelFormations && count >= kMinParallelFormations && CSimWorkerPool::ParallelEnabled() &&
    !SCFA_IsSimFixActive(EScfaSimFix::FlowFieldPathing)
  ) {
    CAiFormationInstance** const instances = mFormInstances.begin();
    static std::vector<std::uint32_t> sHeldAtGoal;
    static std::vector<std::vector<moho::math::Vector3f>> sLeaderGoals;
    sHeldAtGoal.assign(count, 0u);
    if (sLeaderGoals.size() < count) {
      sLeaderGoals.resize(count);
    }
    for (std::size_t index = 0; index < count; ++index) {
      instances[index]->RefreshPlanForUpdate();
      instances[index]->CollectLeaderGoals(sLeaderGoals[index]); // clears and fills this formation's list
    }
    CSimWorkerPool::Get().ParallelFor(count, 2u, [instances](const std::size_t begin, const std::size_t end) {
      for (std::size_t index = begin; index < end; ++index) {
        const std::vector<moho::math::Vector3f>& goals = sLeaderGoals[index];
        instances[index]->UpdateGroups(&sHeldAtGoal[index], goals.empty() ? nullptr : goals.data());
      }
    });
    for (std::size_t index = 0; index < count; ++index) {
      if (sHeldAtGoal[index] != 0u) {
        instances[index]->BroadcastHeldAtGoal(sHeldAtGoal[index]);
      }
    }
    return;
  }

  for (CAiFormationInstance** it = mFormInstances.begin(); it != mFormInstances.end(); ++it) {
    (*it)->Update();
  }
}

void CAiFormationDBImpl::RemoveFormation(
  CAiFormationInstance* const formation
)
{
  CAiFormationInstance** begin = mFormInstances.begin();
  CAiFormationInstance** end = mFormInstances.end();
  for (CAiFormationInstance** it = begin; it != end; ++it) {
    if (*it != formation) {
      continue;
    }

    for (CAiFormationInstance **src = it + 1, **dst = it; src != end; ++src, ++dst) {
      *dst = *src;
    }

    const std::size_t newSize = static_cast<std::size_t>((end - begin) - 1);
    mFormInstances.SetSizeUnchecked(newSize);
    return;
  }
}

const char* CAiFormationDBImpl::GetScriptName(
  const int scriptIndex,
  const EntitySetTemplate<Unit>* const unitSet
)
{
  if (!mSim) {
    return nullptr;
  }

  const int resolvedBucket = ResolveFormationBucketTypeFromUnitSet(unitSet);
  return FORMATION_GetScriptName(mSim->GetLuaState(), scriptIndex, static_cast<EFormationType>(resolvedBucket));
}

int CAiFormationDBImpl::GetScriptIndex(
  const scfa::StrArg scriptName,
  const EntitySetTemplate<Unit>* const unitSet
)
{
  if (!mSim) {
    return 0;
  }

  const int resolvedBucket = ResolveFormationBucketTypeFromUnitSet(unitSet);
  return FORMATION_GetScriptIndex(mSim->GetLuaState(), scriptName, static_cast<EFormationType>(resolvedBucket));
}

/**
 * Turns every unit of the caller's set into a `WeakPtr<IUnit>` in a transient `fastvector_n<WeakPtr<IUnit>,4>` (and its
 * unlink). A null entry still pushes an empty pointer.
 */
CAiFormationInstance* CAiFormationDBImpl::NewFormation(
  const EntitySetTemplate<Unit>* const unitSet,
  const char* const scriptName,
  const SCoordsVec2* const formationCenter,
  const float orientX,
  const float orientY,
  const float orientZ,
  const float orientW,
  const int commandType
)
{
  scfa::fastvector_n<WeakPtr<IUnit>, 4> units;
  for (Entity* const entry : unitSet->mVec) {
    units.push_back(WeakPtr<IUnit>(static_cast<Unit*>(entry)));
  }

  // The by-value `moho::math::Quaternionf` argument spreads over four stack slots
  // in tuple (scalar-first) order; the caller-facing floats are its named
  // lanes, so it is reassembled here.
  const moho::math::Quaternionf orientation(orientW, orientX, orientY, orientZ);
  auto* const formation = new CAiFormationInstance(
    mSim,
    mSim->mRules,
    static_cast<EUnitCommandType>(commandType),
    mSim->mLuaState,
    units,
    scriptName,
    *formationCenter,
    orientation
  );

  CAiFormationInstance* formationForAppend = formation;
  mFormInstances.Append(formationForAppend);
  return formation;
}

namespace moho
{
  struct CAiFormationDBImplSerializer : scfa::SerSaveLoadHelper<CAiFormationDBImpl>
  {};
} // namespace moho

namespace
{
  moho::CAiFormationDBImplSerializer gCAiFormationDBImplSerializer;
} // namespace

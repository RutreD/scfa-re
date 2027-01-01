// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include <algorithm>
#include <cstdint>

#include "legacy/math/X87Math.h"
#include "moho/sim/COGrid.h"
#include "moho/sim/FootprintFits.h"
#include "moho/sim/SimLuaPrivate.h"
#include "moho/sim/STIMap.h"

namespace
{
  constexpr const char* kSetFocusArmySimHelpText = "SetFocusArmy(armyIndex or -1)";
  constexpr const char* kSetCommandSourceSimHelpText = "(targetArmyIndex, sourceHumanIndex, Set or Unset)";
  constexpr const char* kSetArmyStartHelpText = "army, x, z";
  constexpr const char* kSetIgnoreArmyUnitCapHelpText = "army, flag";
  constexpr const char* kSetIgnorePlayableRectHelpText = "army, flag";
  constexpr const char* kSetArmyFactionIndexHelpText = "SetArmyFactionIndex(army,index)";
  constexpr const char* kSetArmyOutOfGameHelpText =
    "SetArmyOutOfGame(army) -- indicate that the supplied army has been defeated.";
  constexpr const char* kSetArmyEconomyHelpText = "army, mass, energy";
  constexpr const char* kSetArmyUnitCapHelpText = "army, unitCap";
  constexpr const char* kSetArmyAIPersonalityHelpText = "SetArmyAIPersonality(army,personality)";
  constexpr const char* kSetArmyShowScoreHelpText =
    "SetArmyColor(army, bool) - determines if the user should be able to see the army score";
  constexpr const char* kSetArmyStatsSyncArmyHelpText = "Set the army index for which to sync army stats (-1 for none)";
  constexpr const char* kSetArmyPlansHelpText = "army, plans";
  constexpr const char* kSetArmyColorHelpText = "SetArmyColor(army,r,g,b)";
  constexpr const char* kSetAlliedVictoryHelpText = "SetAlliedVictory(army,bool)";
  constexpr const char* kSetAllianceHelpText = "SetAlliance(army1,army2,<Neutral|Enemy|Ally>";
  constexpr const char* kSetAllianceOneWayHelpText = "SetAllianceOneWay(army1,army2,<Neutral|Enemy|Ally>";
  constexpr const char* kSetTerrainTypeLuaDefHelpText = "SetTerrainType(x,z,type)";
  constexpr const char* kSetTerrainTypeRectLuaDefHelpText = "SetTerrainType(rect,type)";
  constexpr const char* kSetTerrainTypeHelpText = "SetTerrainType( x, z, terrainTypeTable )";
  constexpr const char* kSetTerrainTypeRectHelpText = "SetTerrainTypeRect( rect, terrainTypeTable )";
  constexpr const char* kSetPlayableRectHelpText = "SetPlayableRect( minX, minZ, maxX, maxZ )";

  [[nodiscard]] scfa::RRef MakeEAllianceRef(
    moho::EAlliance* const allianceType
  )
  {
    scfa::RRef enumRef{};
    if (allianceType == nullptr) {
      return enumRef;
    }

    static scfa::RType* sEAllianceType = nullptr;
    if (sEAllianceType == nullptr) {
      sEAllianceType = scfa::LookupRType(typeid(moho::EAlliance));
    }

    enumRef.mObj = allianceType;
    enumRef.mType = sEAllianceType;
    return enumRef;
  }

  void SetArmyValidCommandSourceBit(
    CArmyImpl& army,
    const std::int32_t sourceIndex,
    const bool enabled
  ) noexcept
  {
    // `moho::Set` already implements both halves of this, and the reader side
    // -- `BVIntSet::Contains` and `Set::Contains`, which is what
    // `Sim::OkayToMessWith` calls on this very set -- addresses a word as
    // `(value >> 5) - baseWordIndex`. The open-coded copy that stood here
    // computed `value >> (5 - baseWordIndex)` instead: a variable shift, right
    // only for `baseWordIndex == 0`, off by whole words for any other base, and
    // undefined once the base reaches 6. A source bit written into one word and
    // read back from another leaves `OkayToMessWith` answering false, and every
    // command arriving from that source is then dropped before it reaches a
    // unit. `Set::Add`/`Set::Remove` also keep the used-word window and the
    // empty-set case right, which the copy did not.
    BVIntSet& validSources = army.mVarDat.mValidCommandSources;

    const std::uint32_t source = static_cast<std::uint32_t>(sourceIndex);
    if (enabled) {
      (void)validSources.Add(source);
    } else {
      (void)validSources.Remove(source);
    }
  }

  template <int StackIndex>
  [[nodiscard]] std::uint8_t ReadLuaColorByteArg(
    LuaPlus::LuaState* const state
  )
  {
    LuaPlus::LuaStackObject arg(state, StackIndex);
    if (lua_type(state->m_state, StackIndex) != LUA_TNUMBER) {
      arg.TypeError("integer");
    }

    const auto value = fa::TruncateToInt(lua_tonumber(state->m_state, StackIndex));
    return static_cast<std::uint8_t>(value & 0xFF);
  }

  /**
   * Added in our engine implementation (sim_MoveSearchTable): the types of `cells` changed, so the table of where
   * footprints fit forgets what lies there.
   */
  void ForgetTerrainTypes(
    const Sim& sim,
    const std::uint32_t before,
    const scfa::Rect2i& cells
  )
  {
    if (sim.mOGrid != nullptr) {
      sim.mOGrid->mFootprintFits.ForgetTypes(*sim.mMapData, before, cells);
    }
  }
} // namespace

/**
 * Publishes global `SetTerrainType(x,z,type)` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_SetTerrainType_LuaFuncDef()
{
  static CScrLuaBinder binder(
    SimLuaInitSet(), "SetTerrainType", &moho::cfunc_SetTerrainType, nullptr, "<global>", kSetTerrainTypeLuaDefHelpText
  );
  return &binder;
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_SetTerrainTypeL`.
 */
int moho::cfunc_SetTerrainType(
  lua_State* const luaContext
)
{
  return cfunc_SetTerrainTypeL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Reads `(x, z, terrainTypeTable)` from Lua and applies the table `TypeCode`
 * entry through `STIMap::SetTerrainType`.
 */
int moho::cfunc_SetTerrainTypeL(
  LuaPlus::LuaState* const state
)
{
  if (!state || !state->m_state) {
    return 0;
  }

  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 3, kSetTerrainTypeHelpText);

  Sim* const sim = ResolveGlobalSim(rawState);
  STIMap* const map = sim ? sim->mMapData : nullptr;
  if (!map) {
    return 0;
  }

  LuaPlus::LuaStackObject xArg{};
  xArg.m_state = state;
  xArg.m_stackIndex = 1;
  if (lua_type(rawState, 1) != LUA_TNUMBER) {
    LuaPlus::LuaStackObject::TypeError(&xArg, "integer");
  }
  const std::uint32_t x = static_cast<std::uint32_t>(fa::TruncateToInt64(lua_tonumber(rawState, 1)));

  LuaPlus::LuaStackObject zArg{};
  zArg.m_state = state;
  zArg.m_stackIndex = 2;
  if (lua_type(rawState, 2) != LUA_TNUMBER) {
    LuaPlus::LuaStackObject::TypeError(&zArg, "integer");
  }
  const std::uint32_t z = static_cast<std::uint32_t>(fa::TruncateToInt64(lua_tonumber(rawState, 2)));

  lua_pushstring(rawState, "TypeCode");
  lua_gettable(rawState, 3);

  const int typeCodeIndex = lua_gettop(rawState);
  LuaPlus::LuaStackObject typeCodeArg{};
  typeCodeArg.m_state = state;
  typeCodeArg.m_stackIndex = typeCodeIndex;
  if (lua_type(rawState, typeCodeIndex) != LUA_TNUMBER) {
    LuaPlus::LuaStackObject::TypeError(&typeCodeArg, "integer");
  }
  const std::uint8_t terrainType = static_cast<std::uint8_t>(fa::TruncateToInt(lua_tonumber(rawState, typeCodeIndex)));

  const std::uint32_t typesBefore = map->mTerrainTypeRevision;
  map->SetTerrainType(x, z, terrainType);
  const auto cellX = static_cast<std::int32_t>(std::min(x, 0xFFFFu));
  const auto cellZ = static_cast<std::int32_t>(std::min(z, 0xFFFFu));
  ForgetTerrainTypes(*sim, typesBefore, scfa::Rect2i{cellX, cellZ, cellX + 1, cellZ + 1});
  return 0;
}

/**
 * Publishes global `SetTerrainTypeRect(rect,type)` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_SetTerrainTypeRect_LuaFuncDef()
{
  static CScrLuaBinder binder(
    SimLuaInitSet(),
    "SetTerrainTypeRect",
    &moho::cfunc_SetTerrainTypeRect,
    nullptr,
    "<global>",
    kSetTerrainTypeRectLuaDefHelpText
  );
  return &binder;
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_SetTerrainTypeRectL`.
 */
int moho::cfunc_SetTerrainTypeRect(
  lua_State* const luaContext
)
{
  return cfunc_SetTerrainTypeRectL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Reads `(rectTable, terrainTypeTable)` from Lua and writes one clamped
 * terrain-type rectangle into `STIMap::mTerrainType`.
 */
int moho::cfunc_SetTerrainTypeRectL(
  LuaPlus::LuaState* const state
)
{
  if (!state || !state->m_state) {
    return 0;
  }

  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 2, kSetTerrainTypeRectHelpText);

  Sim* const sim = ResolveGlobalSim(rawState);
  STIMap* const map = sim ? sim->mMapData : nullptr;
  if (!map) {
    return 0;
  }

  // Arg#1 converts through SCR_FromLuaCopy<scfa::Rect2<int>>.
  const LuaPlus::LuaObject rectObject(LuaPlus::LuaStackObject(state, 1));
  const scfa::Rect2i rect = SCR_FromLuaCopy<scfa::Rect2<int>>(rectObject);

  lua_pushstring(rawState, "TypeCode");
  lua_gettable(rawState, 2);

  const int typeCodeIndex = lua_gettop(rawState);
  LuaPlus::LuaStackObject typeCodeArg{};
  typeCodeArg.m_state = state;
  typeCodeArg.m_stackIndex = typeCodeIndex;
  if (lua_type(rawState, typeCodeIndex) != LUA_TNUMBER) {
    LuaPlus::LuaStackObject::TypeError(&typeCodeArg, "integer");
  }
  const std::uint8_t terrainType = static_cast<std::uint8_t>(fa::TruncateToInt(lua_tonumber(rawState, typeCodeIndex)));

  const std::uint32_t typesBefore = map->mTerrainTypeRevision;
  map->SetTerrainTypeRect(rect, terrainType);
  const scfa::Rect2i written{
    std::max(rect.x0, 0),
    std::max(rect.z0, 0),
    std::min(rect.x1, map->mTerrainType.width),
    std::min(rect.z1, map->mTerrainType.height)
  };
  ForgetTerrainTypes(*sim, typesBefore, written);
  return 0;
}

/**
 * Reads `(minX, minZ, maxX, maxZ)` from Lua, validates integer lanes,
 * and writes the playable map rectangle through `STIMap::SetPlayableMapRect`.
 */
int moho::cfunc_SetPlayableRectL(
  LuaPlus::LuaState* const state
)
{
  if (!state || !state->m_state) {
    return 0;
  }

  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 4, kSetPlayableRectHelpText);

  LuaPlus::LuaStackObject maxZArg{};
  maxZArg.m_state = state;
  maxZArg.m_stackIndex = 4;
  if (lua_type(rawState, 4) != LUA_TNUMBER) {
    LuaPlus::LuaStackObject::TypeError(&maxZArg, "integer");
  }
  const std::int32_t maxZ = fa::TruncateToInt(lua_tonumber(rawState, 4));

  LuaPlus::LuaStackObject maxXArg{};
  maxXArg.m_state = state;
  maxXArg.m_stackIndex = 3;
  if (lua_type(rawState, 3) != LUA_TNUMBER) {
    LuaPlus::LuaStackObject::TypeError(&maxXArg, "integer");
  }
  const std::int32_t maxX = fa::TruncateToInt(lua_tonumber(rawState, 3));

  LuaPlus::LuaStackObject minZArg{};
  minZArg.m_state = state;
  minZArg.m_stackIndex = 2;
  if (lua_type(rawState, 2) != LUA_TNUMBER) {
    LuaPlus::LuaStackObject::TypeError(&minZArg, "integer");
  }
  const std::int32_t minZ = fa::TruncateToInt(lua_tonumber(rawState, 2));

  LuaPlus::LuaStackObject minXArg{};
  minXArg.m_state = state;
  minXArg.m_stackIndex = 1;
  if (lua_type(rawState, 1) != LUA_TNUMBER) {
    LuaPlus::LuaStackObject::TypeError(&minXArg, "integer");
  }
  const std::int32_t minX = fa::TruncateToInt(lua_tonumber(rawState, 1));

  Sim* const sim = ResolveGlobalSim(rawState);
  STIMap* const map = sim ? sim->mMapData : nullptr;
  if (!map) {
    return 0;
  }

  scfa::Rect2i playableRect{};
  playableRect.x0 = minX;
  playableRect.z0 = minZ;
  playableRect.x1 = maxX;
  playableRect.z1 = maxZ;
  if (!map->SetPlayableMapRect(playableRect)) {
    LuaPlus::LuaState::Error(state, "Tried to set an invalid playable rectangle");
  }

  return 0;
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_SetPlayableRectL`.
 */
int moho::cfunc_SetPlayableRect(
  lua_State* const luaContext
)
{
  return cfunc_SetPlayableRectL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Unwraps Lua callback state and forwards to `cfunc_SetArmyStatsSyncArmyL`.
 */
int moho::cfunc_SetArmyStatsSyncArmy(
  lua_State* const luaContext
)
{
  return cfunc_SetArmyStatsSyncArmyL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes global `SetArmyStatsSyncArmy(army)` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_SetArmyStatsSyncArmy_LuaFuncDef()
{
  static CScrLuaBinder binder(
    SimLuaInitSet(),
    "SetArmyStatsSyncArmy",
    &moho::cfunc_SetArmyStatsSyncArmy,
    nullptr,
    "<global>",
    kSetArmyStatsSyncArmyHelpText
  );
  return &binder;
}

/**
 * Reads one integer and stores it in `Sim::mSyncArmy`.
 */
int moho::cfunc_SetArmyStatsSyncArmyL(
  LuaPlus::LuaState* const state
)
{
  if (!state || !state->m_state) {
    return 0;
  }

  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 1, kSetArmyStatsSyncArmyHelpText);

  LuaPlus::LuaStackObject armyArg(state, 1);
  if (lua_type(rawState, 1) != LUA_TNUMBER) {
    armyArg.TypeError("integer");
  }

  Sim* const sim = ResolveGlobalSim(rawState);
  if (sim) {
    sim->mSyncArmy = fa::TruncateToInt(lua_tonumber(rawState, 1));
  }
  return 0;
}

/**
 * Publishes the sim-lane Lua binder definition for global `SetFocusArmy`.
 */
moho::CScrLuaInitForm* moho::func_SetFocusArmySim_LuaFuncDef()
{
  static CScrLuaBinder binder(
    SimLuaInitSet(), "SetFocusArmy", &moho::cfunc_SetFocusArmySim, nullptr, "<global>", kSetFocusArmySimHelpText
  );
  return &binder;
}

/**
 * Publishes the sim-lane Lua binder definition for global `SetCommandSource`.
 */
moho::CScrLuaInitForm* moho::func_SetCommandSourceSim_LuaFuncDef()
{
  static CScrLuaBinder binder(
    SimLuaInitSet(),
    "SetCommandSource",
    &moho::cfunc_SetCommandSourceSim,
    nullptr,
    "<global>",
    kSetCommandSourceSimHelpText
  );
  return &binder;
}

/**
 * Reads focus-army index from Lua arg #1 and writes the pending driver focus lane.
 */
int moho::cfunc_SetFocusArmySim(
  lua_State* const luaContext
)
{
  if (!luaContext) {
    return 0;
  }

  // Not fa::TruncateToInt: ReconBlip::UpdateVisibility takes the value as an army's index unchecked, and 0x80000000
  // for NaN ends the x64 game there. Here NaN is army 0.
  const int focusArmy = static_cast<int>(lua_tonumber(luaContext, 1));

#if SCFA_SERVER_MODE
  if (sSyncRouting != nullptr) {
    sSyncRouting->SetFocusFromLua(focusArmy);
    return 0;
  }
#endif
  // Added in our engine implementation (issue #720): the window's driver isn't the embedded player's, which shows
  // nothing and has no focus to move.
  if (SIM_EmbeddedRuns()) {
    return 0;
  }
  if (ISTIDriver* activeDriver = WLD_GetDriver()) {
#if SCFA_SERVER_MODE
    // Added in our engine implementation, server mode: under /loopback the session's
    // driver stands in for a server; the focus belongs to the lockstep driver it wraps.
    activeDriver = scfa::remote::client::LockstepDriverOf(activeDriver);
#endif
    if (auto* const simDriver = dynamic_cast<CSimDriver*>(activeDriver)) {
      simDriver->SetPendingFocusArmyRaw(focusArmy);
    } else {
      activeDriver->SetArmyIndex(focusArmy);
    }
  }

  return 0;
}

/**
 * Reads `(armyIndex, sourceIndex, enabled)` from Lua args and toggles the
 * corresponding bit in `CArmyImpl::MohoSetValidCommandSources`.
 */
int moho::cfunc_SetCommandSourceSim(
  lua_State* const luaContext
)
{
  if (!luaContext) {
    return 0;
  }

  const std::int32_t armyIndex = fa::TruncateToInt(lua_tonumber(luaContext, 1));
  const std::int32_t sourceIndex = fa::TruncateToInt(lua_tonumber(luaContext, 2));
  const bool enabled = lua_toboolean(luaContext, 3) != 0;

  Sim* const sim = ResolveGlobalSim(luaContext);
  if (!sim || armyIndex < 0 || static_cast<std::size_t>(armyIndex) >= sim->mArmiesList.size()) {
    return 0;
  }

  CArmyImpl* const army = sim->mArmiesList[static_cast<std::size_t>(armyIndex)];
  if (!army || !army->mVarDat.mValidCommandSources.mWords.start_) {
    return 0;
  }

  // Added in our engine implementation: command sources travel as one byte,
  // 0xFF meaning none (`CMDST_SetCommandSource`), so no real source is outside
  // [0, 0xFF). The bit set grows to the index it is given: an index of 2^31
  // from script allocated 256 MB in every sim.
  if (sourceIndex < 0 || sourceIndex >= 0xFF) {
    return 0;
  }

  SetArmyValidCommandSourceBit(*army, sourceIndex, enabled);
  return 0;
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_SetArmyStartL`.
 */
int moho::cfunc_SetArmyStart(
  lua_State* const luaContext
)
{
  return cfunc_SetArmyStartL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the global Lua binder definition for `SetArmyStart`.
 */
moho::CScrLuaInitForm* moho::func_SetArmyStart_LuaFuncDef()
{
  static CScrLuaBinder binder(
    SimLuaInitSet(), "SetArmyStart", &moho::cfunc_SetArmyStart, nullptr, "<global>", kSetArmyStartHelpText
  );
  return &binder;
}

/**
 * Reads `(army, x, z)` from Lua and forwards one start-position vector to
 * `CArmyImpl::SetArmyStart`.
 */
int moho::cfunc_SetArmyStartL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 3, kSetArmyStartHelpText);

  const LuaPlus::LuaObject armyObject(LuaPlus::LuaStackObject(state, 1));
  CArmyImpl* const army = ARMY_FromLuaState(state, armyObject);

  LuaPlus::LuaStackObject xArg(state, 2);
  if (lua_type(state->m_state, 2) != LUA_TNUMBER) {
    xArg.TypeError("number");
  }

  LuaPlus::LuaStackObject zArg(state, 3);
  if (lua_type(state->m_state, 3) != LUA_TNUMBER) {
    zArg.TypeError("number");
  }

  moho::math::Vector2f startPosition{};
  startPosition.x = static_cast<float>(lua_tonumber(state->m_state, 2));
  startPosition.y = static_cast<float>(lua_tonumber(state->m_state, 3));
  army->SetArmyStart(startPosition);
  return 0;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_SetIgnoreArmyUnitCapL`.
 */
int moho::cfunc_SetIgnoreArmyUnitCap(
  lua_State* const luaContext
)
{
  return cfunc_SetIgnoreArmyUnitCapL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the global Lua binder definition for `SetIgnoreArmyUnitCap`.
 */
moho::CScrLuaInitForm* moho::func_SetIgnoreArmyUnitCap_LuaFuncDef()
{
  static CScrLuaBinder binder(
    SimLuaInitSet(),
    "SetIgnoreArmyUnitCap",
    &moho::cfunc_SetIgnoreArmyUnitCap,
    nullptr,
    "<global>",
    kSetIgnoreArmyUnitCapHelpText
  );
  return &binder;
}

/**
 * Reads `(army, flag)` from Lua and updates unit-cap ignore mode through the
 * army interface.
 */
int moho::cfunc_SetIgnoreArmyUnitCapL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 2, kSetIgnoreArmyUnitCapHelpText);

  const LuaPlus::LuaObject armyObject(LuaPlus::LuaStackObject(state, 1));
  CArmyImpl* const army = ARMY_FromLuaState(state, armyObject);
  LuaPlus::LuaStackObject flagArg(state, 2);
  const bool useUnitCap = flagArg.GetBoolean();
  army->SetUseUnitCap(useUnitCap);
  return 0;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_SetIgnorePlayableRectL`.
 */
int moho::cfunc_SetIgnorePlayableRect(
  lua_State* const luaContext
)
{
  return cfunc_SetIgnorePlayableRectL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the global Lua binder definition for `SetIgnorePlayableRect`.
 */
moho::CScrLuaInitForm* moho::func_SetIgnorePlayableRect_LuaFuncDef()
{
  static CScrLuaBinder binder(
    SimLuaInitSet(),
    "SetIgnorePlayableRect",
    &moho::cfunc_SetIgnorePlayableRect,
    nullptr,
    "<global>",
    kSetIgnorePlayableRectHelpText
  );
  return &binder;
}

/**
 * Reads `(army, flag)` from Lua and updates playable-rect ignore mode through
 * the army interface.
 */
int moho::cfunc_SetIgnorePlayableRectL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 2, kSetIgnorePlayableRectHelpText);

  const LuaPlus::LuaObject armyObject(LuaPlus::LuaStackObject(state, 1));
  CArmyImpl* const army = ARMY_FromLuaState(state, armyObject);
  LuaPlus::LuaStackObject flagArg(state, 2);
  const bool ignorePlayableRect = flagArg.GetBoolean();
  army->SetIgnorePlayableRect(ignorePlayableRect);
  return 0;
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_SetArmyFactionIndexL`.
 */
int moho::cfunc_SetArmyFactionIndex(
  lua_State* const luaContext
)
{
  return cfunc_SetArmyFactionIndexL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the global Lua binder definition for `SetArmyFactionIndex`.
 */
moho::CScrLuaInitForm* moho::func_SetArmyFactionIndex_LuaFuncDef()
{
  static CScrLuaBinder binder(
    SimLuaInitSet(),
    "SetArmyFactionIndex",
    &moho::cfunc_SetArmyFactionIndex,
    nullptr,
    "<global>",
    kSetArmyFactionIndexHelpText
  );
  return &binder;
}

/**
 * Reads `(army, index)` and updates the army faction index lane.
 */
int moho::cfunc_SetArmyFactionIndexL(
  LuaPlus::LuaState* const state
)
{
  if (!state || !state->m_state) {
    return 0;
  }

  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 2, kSetArmyFactionIndexHelpText);

  const LuaPlus::LuaObject armyObject(LuaPlus::LuaStackObject(state, 1));
  CArmyImpl* const army = ARMY_FromLuaState(state, armyObject);

  LuaPlus::LuaStackObject factionArg(state, 2);
  if (lua_type(rawState, 2) != LUA_TNUMBER) {
    factionArg.TypeError("integer");
  }

  if (army != nullptr) {
    army->mVarDat.mFaction = static_cast<std::int32_t>(fa::TruncateToInt64(lua_tonumber(rawState, 2)));
  }
  return 0;
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_SetArmyOutOfGameL`.
 */
int moho::cfunc_SetArmyOutOfGame(
  lua_State* const luaContext
)
{
  return cfunc_SetArmyOutOfGameL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the global Lua binder definition for `SetArmyOutOfGame`.
 */
moho::CScrLuaInitForm* moho::func_SetArmyOutOfGame_LuaFuncDef()
{
  static CScrLuaBinder binder(
    SimLuaInitSet(), "SetArmyOutOfGame", &moho::cfunc_SetArmyOutOfGame, nullptr, "<global>", kSetArmyOutOfGameHelpText
  );
  return &binder;
}

/**
 * Marks one selected army as out-of-game.
 */
int moho::cfunc_SetArmyOutOfGameL(
  LuaPlus::LuaState* const state
)
{
  if (!state || !state->m_state) {
    return 0;
  }

  moho::SCR_ExpectExactArgs(state, 1, kSetArmyOutOfGameHelpText);

  const LuaPlus::LuaObject armyObject(LuaPlus::LuaStackObject(state, 1));
  CArmyImpl* const army = ARMY_FromLuaState(state, armyObject);
  if (army != nullptr) {
    army->mVarDat.mIsOutOfGame = 1u;
  }
  return 0;
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_SetAllianceL`.
 */
int moho::cfunc_SetAlliance(
  lua_State* const luaContext
)
{
  return cfunc_SetAllianceL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the global Lua binder definition for `SetAlliance`.
 */
moho::CScrLuaInitForm* moho::func_SetAlliance_LuaFuncDef()
{
  static CScrLuaBinder binder(
    SimLuaInitSet(), "SetAlliance", &moho::cfunc_SetAlliance, nullptr, "<global>", kSetAllianceHelpText
  );
  return &binder;
}

/**
 * Reads `(army1, army2, relation)` and writes symmetric alliance relation
 * lanes on both armies.
 */
int moho::cfunc_SetAllianceL(
  LuaPlus::LuaState* const state
)
{
  if (!state || !state->m_state) {
    return 0;
  }

  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 3, kSetAllianceHelpText);

  const LuaPlus::LuaObject firstArmyObject(LuaPlus::LuaStackObject(state, 1));
  CArmyImpl* const firstArmy = ARMY_FromLuaState(state, firstArmyObject);

  const LuaPlus::LuaObject secondArmyObject(LuaPlus::LuaStackObject(state, 2));
  CArmyImpl* const secondArmy = ARMY_FromLuaState(state, secondArmyObject);

  EAlliance alliance = ALLIANCE_Neutral;
  scfa::RRef enumRef = MakeEAllianceRef(&alliance);
  const LuaPlus::LuaStackObject allianceArg(state, 3);
  const char* allianceText = lua_tostring(rawState, 3);
  if (allianceText == nullptr) {
    allianceArg.TypeError("string");
    allianceText = "";
  }
  SCR_GetEnum(state, allianceText, enumRef);

  const std::uint32_t secondArmyId = secondArmy ? static_cast<std::uint32_t>(secondArmy->mConstDat.mArmyIndex) : 0u;
  firstArmy->SetAlliance(secondArmyId, static_cast<int>(alliance));

  const std::uint32_t firstArmyId = firstArmy ? static_cast<std::uint32_t>(firstArmy->mConstDat.mArmyIndex) : 0u;
  secondArmy->SetAlliance(firstArmyId, static_cast<int>(alliance));
  return 0;
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_SetAllianceOneWayL`.
 */
int moho::cfunc_SetAllianceOneWay(
  lua_State* const luaContext
)
{
  return cfunc_SetAllianceOneWayL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the global Lua binder definition for `SetAllianceOneWay`.
 */
moho::CScrLuaInitForm* moho::func_SetAllianceOneWay_LuaFuncDef()
{
  static CScrLuaBinder binder(
    SimLuaInitSet(),
    "SetAllianceOneWay",
    &moho::cfunc_SetAllianceOneWay,
    nullptr,
    "<global>",
    kSetAllianceOneWayHelpText
  );
  return &binder;
}

/**
 * Reads `(army1, army2, relation)` and writes one-way alliance relation on
 * the first army only.
 */
int moho::cfunc_SetAllianceOneWayL(
  LuaPlus::LuaState* const state
)
{
  if (!state || !state->m_state) {
    return 0;
  }

  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 3, kSetAllianceOneWayHelpText);

  const LuaPlus::LuaObject firstArmyObject(LuaPlus::LuaStackObject(state, 1));
  CArmyImpl* const firstArmy = ARMY_FromLuaState(state, firstArmyObject);

  const LuaPlus::LuaObject secondArmyObject(LuaPlus::LuaStackObject(state, 2));
  CArmyImpl* const secondArmy = ARMY_FromLuaState(state, secondArmyObject);

  EAlliance alliance = ALLIANCE_Neutral;
  scfa::RRef enumRef = MakeEAllianceRef(&alliance);
  const LuaPlus::LuaStackObject allianceArg(state, 3);
  const char* allianceText = lua_tostring(rawState, 3);
  if (allianceText == nullptr) {
    allianceArg.TypeError("string");
    allianceText = "";
  }
  SCR_GetEnum(state, allianceText, enumRef);

  const std::uint32_t secondArmyId = secondArmy ? static_cast<std::uint32_t>(secondArmy->mConstDat.mArmyIndex) : 0u;
  firstArmy->SetAlliance(secondArmyId, static_cast<int>(alliance));
  return 0;
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_SetAlliedVictoryL`.
 */
int moho::cfunc_SetAlliedVictory(
  lua_State* const luaContext
)
{
  return cfunc_SetAlliedVictoryL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the global Lua binder definition for `SetAlliedVictory`.
 */
moho::CScrLuaInitForm* moho::func_SetAlliedVictory_LuaFuncDef()
{
  static CScrLuaBinder binder(
    SimLuaInitSet(), "SetAlliedVictory", &moho::cfunc_SetAlliedVictory, nullptr, "<global>", kSetAlliedVictoryHelpText
  );
  return &binder;
}

/**
 * Reads `(army, enabled)` and updates `RequestingAlliedVictory` on that army's
 * brain script object.
 */
int moho::cfunc_SetAlliedVictoryL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 2, kSetAlliedVictoryHelpText);

  const LuaPlus::LuaObject armyObject(LuaPlus::LuaStackObject(state, 1));
  CArmyImpl* const army = ARMY_FromLuaState(state, armyObject);
  CAiBrain* const brain = army ? army->GetArmyBrain() : nullptr;
  if (brain == nullptr) {
    return 0;
  }

  const LuaPlus::LuaStackObject enabledArg(state, 2);
  brain->mLuaObj.SetBoolean("RequestingAlliedVictory", enabledArg.GetBoolean());
  return 0;
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_SetArmyEconomyL`.
 */
int moho::cfunc_SetArmyEconomy(
  lua_State* const luaContext
)
{
  return cfunc_SetArmyEconomyL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the global Lua binder definition for `SetArmyEconomy`.
 */
moho::CScrLuaInitForm* moho::func_SetArmyEconomy_LuaFuncDef()
{
  static CScrLuaBinder binder(
    SimLuaInitSet(), "SetArmyEconomy", &moho::cfunc_SetArmyEconomy, nullptr, "<global>", kSetArmyEconomyHelpText
  );
  return &binder;
}

/**
 * Reads `(army, mass, energy)` and adds those deltas to the army stored
 * economy pair.
 */
int moho::cfunc_SetArmyEconomyL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 3, kSetArmyEconomyHelpText);

  const LuaPlus::LuaObject armyObject(LuaPlus::LuaStackObject(state, 1));
  CArmyImpl* const army = ARMY_FromLuaState(state, armyObject);
  CEconomy* const economyInfo = army ? army->GetEconomy() : nullptr;
  if (!economyInfo) {
    return 0;
  }

  LuaPlus::LuaStackObject massArg(state, 2);
  if (lua_type(state->m_state, 2) != LUA_TNUMBER) {
    massArg.TypeError("number");
  }
  const float massDelta = static_cast<float>(lua_tonumber(state->m_state, 2));

  LuaPlus::LuaStackObject energyArg(state, 3);
  if (lua_type(state->m_state, 3) != LUA_TNUMBER) {
    energyArg.TypeError("number");
  }
  const float energyDelta = static_cast<float>(lua_tonumber(state->m_state, 3));

  economyInfo->mResources.energy += 0.0f;
  economyInfo->mResources.mass += massDelta;
  economyInfo->mResources.energy += energyDelta;
  economyInfo->mResources.mass += 0.0f;
  return 0;
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_SetArmyUnitCapL`.
 */
int moho::cfunc_SetArmyUnitCap(
  lua_State* const luaContext
)
{
  return cfunc_SetArmyUnitCapL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the global Lua binder definition for `SetArmyUnitCap`.
 */
moho::CScrLuaInitForm* moho::func_SetArmyUnitCap_LuaFuncDef()
{
  static CScrLuaBinder binder(
    SimLuaInitSet(), "SetArmyUnitCap", &moho::cfunc_SetArmyUnitCap, nullptr, "<global>", kSetArmyUnitCapHelpText
  );
  return &binder;
}

/**
 * Reads `(army, unitCap)` from Lua and updates that army's unit-cap lane.
 */
int moho::cfunc_SetArmyUnitCapL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 2, kSetArmyUnitCapHelpText);

  const LuaPlus::LuaObject armyObject(LuaPlus::LuaStackObject(state, 1));
  CArmyImpl* const army = ARMY_FromLuaState(state, armyObject);

  LuaPlus::LuaStackObject unitCapArg(state, 2);
  if (lua_type(state->m_state, 2) != LUA_TNUMBER) {
    unitCapArg.TypeError("number");
  }

  const float unitCap = static_cast<float>(lua_tonumber(state->m_state, 2));
  army->SetUnitCap(unitCap);
  return 0;
}

/**
 * Reads `(army, personality)` from Lua and updates the army personality lane.
 */
int moho::cfunc_SetArmyAIPersonalityL(
  LuaPlus::LuaState* const state
)
{
  if (!state || !state->m_state) {
    return 0;
  }

  moho::SCR_ExpectExactArgs(state, 2, kSetArmyAIPersonalityHelpText);

  const LuaPlus::LuaObject armyObject(LuaPlus::LuaStackObject(state, 1));
  CArmyImpl* const army = ARMY_FromLuaState(state, armyObject);
  if (!army) {
    return 0;
  }

  LuaPlus::LuaStackObject personalityArg(state, 2);
  const char* personalityName = lua_tostring(state->m_state, 2);
  if (!personalityName) {
    LuaPlus::LuaStackObject::TypeError(&personalityArg, "string");
    personalityName = "";
  }

  if (personalityName[0] != '\0') {
    army->mVarDat.mArmyType.assign(personalityName, 0U, fa::string::npos);
  }
  return 0;
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_SetArmyAIPersonalityL`.
 */
int moho::cfunc_SetArmyAIPersonality(
  lua_State* const luaContext
)
{
  return cfunc_SetArmyAIPersonalityL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the global Lua binder definition for `SetArmyAIPersonality`.
 */
moho::CScrLuaInitForm* moho::func_SetArmyAIPersonality_LuaFuncDef()
{
  static CScrLuaBinder binder(
    SimLuaInitSet(),
    "SetArmyAIPersonality",
    &moho::cfunc_SetArmyAIPersonality,
    nullptr,
    "<global>",
    kSetArmyAIPersonalityHelpText
  );
  return &binder;
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_SetArmyShowScoreL`.
 */
int moho::cfunc_SetArmyShowScore(
  lua_State* const luaContext
)
{
  return cfunc_SetArmyShowScoreL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the global Lua binder definition for `SetArmyShowScore`.
 */
moho::CScrLuaInitForm* moho::func_SetArmyShowScore_LuaFuncDef()
{
  static CScrLuaBinder binder(
    SimLuaInitSet(), "SetArmyShowScore", &moho::cfunc_SetArmyShowScore, nullptr, "<global>", kSetArmyShowScoreHelpText
  );
  return &binder;
}

/**
 * Reads `(army, showScore)` and stores score visibility in the army runtime
 * variable lane.
 */
int moho::cfunc_SetArmyShowScoreL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 2, kSetArmyShowScoreHelpText);

  const LuaPlus::LuaObject armyObject(LuaPlus::LuaStackObject(state, 1));
  CArmyImpl* const army = ARMY_FromLuaState(state, armyObject);

  LuaPlus::LuaStackObject showScoreArg(state, 2);
  const bool showScore = showScoreArg.GetBoolean();
  if (army != nullptr) {
    army->mVarDat.mShowScore = showScore ? 1u : 0u;
  }
  return 0;
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_SetArmyPlansL`.
 */
int moho::cfunc_SetArmyPlans(
  lua_State* const luaContext
)
{
  return cfunc_SetArmyPlansL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Reads `(army, plans)` from Lua and forwards the plans string to
 * `CArmyImpl::SetArmyPlans`.
 */
int moho::cfunc_SetArmyPlansL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 2, kSetArmyPlansHelpText);

  const char* plansText = "";
  if (lua_isstring(state->m_state, 2)) {
    const LuaPlus::LuaStackObject plansArg(state, 2);
    plansText = lua_tostring(state->m_state, 2);
    if (plansText == nullptr) {
      plansArg.TypeError("string");
    }
  }

  const fa::string plansValue(plansText ? plansText : "");
  const LuaPlus::LuaObject armyObject(LuaPlus::LuaStackObject(state, 1));
  CArmyImpl* const army = ARMY_FromLuaState(state, armyObject);
  army->SetArmyPlans(plansValue);
  return 0;
}

/**
 * Publishes the global Lua binder definition for `SetArmyPlans`.
 */
moho::CScrLuaInitForm* moho::func_SetArmyPlans_LuaFuncDef()
{
  static CScrLuaBinder binder(
    SimLuaInitSet(), "SetArmyPlans", &moho::cfunc_SetArmyPlans, nullptr, "<global>", kSetArmyPlansHelpText
  );
  return &binder;
}

/**
 * Reads `(army, r, g, b)` from Lua and writes packed color lanes to the army.
 */
int moho::cfunc_SetArmyColorL(
  LuaPlus::LuaState* const state
)
{
  if (!state || !state->m_state) {
    return 0;
  }

  moho::SCR_ExpectExactArgs(state, 4, kSetArmyColorHelpText);

  const LuaPlus::LuaObject armyObject(LuaPlus::LuaStackObject(state, 1));
  CArmyImpl* const army = ARMY_FromLuaState(state, armyObject);
  if (!army) {
    return 0;
  }

  const std::uint8_t red = ReadLuaColorByteArg<2>(state);
  const std::uint8_t green = ReadLuaColorByteArg<3>(state);
  const std::uint8_t blue = ReadLuaColorByteArg<4>(state);
  const std::uint32_t packedColor = PackOpaqueArmyColor(red, green, blue);
  army->mVarDat.mPlayerColorBgra = packedColor;
  army->mVarDat.mArmyColorBgra = packedColor;
  return 0;
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_SetArmyColorL`.
 */
int moho::cfunc_SetArmyColor(
  lua_State* const luaContext
)
{
  return cfunc_SetArmyColorL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the global Lua binder definition for `SetArmyColor`.
 */
moho::CScrLuaInitForm* moho::func_SetArmyColor_LuaFuncDef()
{
  static CScrLuaBinder binder(
    SimLuaInitSet(), "SetArmyColor", &moho::cfunc_SetArmyColor, nullptr, "<global>", kSetArmyColorHelpText
  );
  return &binder;
}

/**
 * Publishes the global Lua binder definition for `SetPlayableRect`.
 */
moho::CScrLuaInitForm* moho::func_SetPlayableRect_LuaFuncDef()
{
  static CScrLuaBinder binder(
    SimLuaInitSet(), "SetPlayableRect", &moho::cfunc_SetPlayableRect, nullptr, "<global>", kSetPlayableRectHelpText
  );
  return &binder;
}

// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation: the incremental collector a Lua state can be created with (the two UI states),
// Lua 5.1.5's lgc.c on this tree's 5.0 object model (LuaGcIncremental.inl, part of LuaObject.cpp). Every other state
// keeps the shipped stop-the-world collector; for those the inline helpers below cost one byte test.

#include <cstddef>
#include <cstdint>

#include "lua/LuaRuntimeTypes.h"

namespace lua
{
  /**
   * Where a cycle stands (Lua 5.1's `gcstate`), in the order a cycle passes them.
   */
  enum class IncrementalGcPhase : std::uint8_t
  {
    Pause,
    Propagate,
    ForgetKeys, // Added in our engine implementation: dead keys of `t[k] = nil` nodes, before anything is freed
    SweepUserdata,
    SweepStrings,
    SweepThreads,
    SweepObjects,
    Finalize,
  };

  /**
   * Counters of one state's incremental collector, for tests and diagnostics.
   */
  struct IncrementalGcStats
  {
    std::uint64_t cyclesStarted = 0;
    std::uint64_t cyclesFinished = 0;
    std::uint64_t requestedCycles = 0;   // cycles a request started
    std::uint64_t skippedRequests = 0;   // periodic requests passed over: the heap had hardly grown
    std::uint64_t thresholdCycles = 0;   // cycles a step started because the heap passed its threshold
    std::uint64_t steps = 0;             // every bounded step, whatever drove it
    std::uint64_t allocationSteps = 0;   // steps the state's own allocations drove
    std::uint64_t frameSteps = 0;        // steps a frame drove
    std::uint64_t fullCycles = 0;        // whole cycles in one call (collectgarbage())
    std::uint64_t pressureCycles = 0;    // cycles started, or run whole, because the Lua memory range filled up
    std::uint64_t barriers = 0;          // write barriers that found a black object
    std::uint64_t tablePieces = 0;       // pieces of big tables traversed outside the atomic phase
    std::uint64_t tableScansDropped = 0; // big tables stored into while traversed in pieces, left to the atomic phase
    std::uint64_t weakTablesListed = 0;  // the last atomic phase: weak tables with an entry that might go
    std::uint64_t weakTablesCleared = 0; // of them, those it had to go through (the others were checked before it)
    std::uint64_t userdataLooked = 0;    // the last atomic phase: userdata it looked at for finalizers
    std::uint64_t userdataWalks = 0;     // atomic phases that had to walk the whole userdata list
    lu_mem estimate = 0;                 // live bytes after the last sweep (Lua 5.1's `estimate`)
    bool framed = false;
  };

  /**
   * Moves a state just made by `lua_open` onto the incremental collector; false when it cannot be (a state with
   * global userdata, one with its own collector hook, or more incremental states than the table holds).
   */
  bool IncrementalGcEnable(lua_State* L);

  /**
   * Puts a state back on the shipped collector, dropping any cycle under way (`lua_close`, `lua_setglobaluserdata`).
   */
  void IncrementalGcDisable(lua_State* L) noexcept;

  [[nodiscard]] bool IncrementalGcUsed(const lua_State* L) noexcept;
  [[nodiscard]] IncrementalGcPhase IncrementalGcGetPhase(const lua_State* L) noexcept;
  [[nodiscard]] IncrementalGcStats IncrementalGcGetStats(const lua_State* L) noexcept;

  /**
   * Starts a cycle when none is under way. The work comes from later steps.
   */
  void IncrementalGcRequestCycle(lua_State* L);

  /**
   * The UI manager's request, every 5 seconds: IncrementalGcRequestCycle once the heap has grown a quarter over what
   * the last cycle left alive, or when a minute of requests was passed over (kRequestGrowth, kRequestSkips).
   */
  void IncrementalGcPeriodicRequest(lua_State* L);

  /**
   * The displayed state's share of one frame (`seconds` long): the work the cycle under way owes by now, bounded in
   * work and time (see kFrameCycleSeconds). Starts no cycle unless the heap has grown past its threshold, or the
   * memory range all Lua states share (LuaArena.h) comes near its end; all of it taken, it runs a whole cycle at once.
   */
  void IncrementalGcFrameStep(lua_State* L, float seconds);

  /**
   * `CUIManager::SetFrameLuaState`: the state that now gets frames (null: none). The one that stops getting them is
   * found by address only, never read through, and keeps collecting through its allocations, a cycle under way too.
   */
  void IncrementalGcSetDisplayed(lua_State* L) noexcept;

  /**
   * One bounded step of `work` units (Lua 5.1's units, bytes traversed); true when a cycle ended in it.
   */
  bool IncrementalGcStep(lua_State* L, std::size_t work);

  /**
   * Lua 5.1's `luaC_fullgc`: finishes the cycle under way, then runs a whole one. `collectgarbage()` comes here.
   */
  void IncrementalGcFullCycle(lua_State* L);

  /**
   * `lua_IncrementalGC` as it was when the front end's state was made (`USER_GetLuaState`); later states follow it.
   */
  void IncrementalGcLatchUiChoice(bool on) noexcept;
  [[nodiscard]] bool IncrementalGcUiChoice() noexcept;

  namespace igc
  {
    /**
     * The mark bits of a state on this collector (Lua 5.1's lgc.h colours). The shipped collector uses bits 0x01
     * (marked), 0x02 (a userdata's pending finalizer; a table's weak keys), 0x04 (a table's weak values) and 0x10
     * (fixed): 0x02, 0x04 and 0x10 keep their meaning here, and the colours take bits the shipped collector never sets,
     * so no object of a state on the shipped collector is ever black.
     */
    inline constexpr lu_byte kWhite0 = 0x20u;
    inline constexpr lu_byte kWhite1 = 0x40u;
    inline constexpr lu_byte kWhiteBits = kWhite0 | kWhite1;
    inline constexpr lu_byte kBlack = 0x80u;
    inline constexpr lu_byte kColourBits = kWhiteBits | kBlack;
    inline constexpr lu_byte kFinalizerPending = 0x02u; // the shipped meaning, set by luaS_newudata
    inline constexpr lu_byte kTableWeakKeys = 0x02u;    // a table's mode when it was last traversed: Lua 5.1's KEYWEAK
    inline constexpr lu_byte kTableWeakValues = 0x04u;  // and VALUEWEAK
    inline constexpr lu_byte kFinalized = 0x08u;        // Lua 5.1's FINALIZEDBIT: separated for its finalizer
    inline constexpr lu_byte kFixed = 0x10u;            // the shipped meaning: interned names never collected

    // `global_State::incrementalGc`: zero for a state on the shipped collector.
    inline constexpr lu_byte kStateOn = 0x01u;
    inline constexpr lu_byte kStateWhite1 = 0x02u;          // the current white is kWhite1
    inline constexpr lu_byte kStateSweepingStrings = 0x04u; // luaS_resize waits (Lua 5.1's GCSsweepstring check)

    [[nodiscard]] inline bool IsOn(
      const global_State* const g
    ) noexcept
    {
      return g->incrementalGc != 0u;
    }

    [[nodiscard]] inline lu_byte CurrentWhite(
      const global_State* const g
    ) noexcept
    {
      return (g->incrementalGc & kStateWhite1) != 0u ? kWhite1 : kWhite0;
    }

    [[nodiscard]] inline lu_byte OtherWhite(
      const global_State* const g
    ) noexcept
    {
      return CurrentWhite(g) ^ kWhiteBits;
    }

    /**
     * The mark a new object starts with (Lua 5.1's `luaC_white`); `shipped` for a state on the shipped collector.
     */
    [[nodiscard]] inline lu_byte NewObjectMark(
      const global_State* const g,
      const lu_byte shipped = 0u
    ) noexcept
    {
      return IsOn(g) ? CurrentWhite(g) : shipped;
    }

    /**
     * Lua 5.1's `isdead`: not marked by the cycle whose sweep has not reached it yet.
     */
    [[nodiscard]] inline bool IsDead(
      const global_State* const g,
      const GCObject* const object
    ) noexcept
    {
      return (object->gch.marked & OtherWhite(g)) != 0u;
    }

    /**
     * Lua 5.1's `changewhite` for an object found again before the sweep frees it (an interned string, an upvalue).
     */
    inline void ReviveIfDead(
      const global_State* const g,
      GCObject* const object
    ) noexcept
    {
      if (IsOn(g) && IsDead(g, object)) {
        object->gch.marked ^= kWhiteBits;
      }
    }

    /**
     * luaS_resize must not rehash while the sweep walks the buckets.
     */
    [[nodiscard]] inline bool StringSweepInProgress(
      const global_State* const g
    ) noexcept
    {
      return (g->incrementalGc & kStateSweepingStrings) != 0u;
    }

    void BarrierBack(lua_State* L, Table* table) noexcept;
    void BarrierForward(lua_State* L, GCObject* parent, GCObject* child) noexcept;

    /**
     * Lua 5.1's luaF_close with `luaC_linkupval`, for a state on this collector.
     */
    void CloseUpvalues(lua_State* L, LuaPlus::TObject* level);

    /**
     * What `luaC_collectgarbage` does for a state on this collector: an allocation step (Lua 5.1's `luaC_step`).
     */
    void ThresholdReached(lua_State* L);

    /**
     * `lua_setgcthreshold` for a state on this collector: 0 (or a threshold already passed) runs a whole cycle.
     */
    void SetThreshold(lua_State* L, lu_mem threshold);

    /**
     * `object` is about to leave the list at `link` outside the sweep (a restored thread reopening an upvalue).
     */
    void BeforeUnlink(lua_State* L, GCObject** link, GCObject* object) noexcept;
  } // namespace igc
} // namespace lua

/**
 * Added in our engine implementation: a store into `table` (Lua 5.1's `luaC_barriert`). For a state on the shipped
 * collector the black bit is never set, so this is one byte test.
 */
inline void LuaGcBarrierTable(
  lua_State* const L,
  Table* const table
) noexcept
{
  if ((table->marked & lua::igc::kBlack) != 0u) {
    lua::igc::BarrierBack(L, table);
  }
}

/**
 * Added in our engine implementation (lua_GcUpdate): a store into a function, prototype or upvalue. Others may come.
 */
void LuaContainerWritten(const GCObject* object) noexcept;

/**
 * Added in our engine implementation: `value` stored into `parent`, not a table (Lua 5.1's `luaC_barrier`).
 */
inline void LuaGcBarrierValue(
  lua_State* const L,
  GCObject* const parent,
  const LuaPlus::TObject& value
) noexcept
{
  LuaContainerWritten(parent); // whatever `value` is: the one before it may have been an object
  if ((parent->gch.marked & lua::igc::kBlack) != 0u && value.tt >= LUA_TSTRING) {
    lua::igc::BarrierForward(L, parent, static_cast<GCObject*>(value.value.p));
  }
}

/**
 * Added in our engine implementation: `upvalue` stored into `function`, made just now: no sim collection has read it.
 */
inline void LuaGcBarrierNewFunction(
  lua_State* const L,
  GCObject* const function,
  GCObject* const upvalue
) noexcept
{
  if ((function->gch.marked & lua::igc::kBlack) != 0u && upvalue != nullptr) {
    lua::igc::BarrierForward(L, function, upvalue);
  }
}

/**
 * Added in our engine implementation: `child` stored into `parent`, not a table (Lua 5.1's `luaC_objbarrier`).
 */
inline void LuaGcBarrierObject(
  lua_State* const L,
  GCObject* const parent,
  GCObject* const child
) noexcept
{
  LuaContainerWritten(parent);
  if ((parent->gch.marked & lua::igc::kBlack) != 0u && child != nullptr) {
    lua::igc::BarrierForward(L, parent, child);
  }
}

/**
 * Added in our engine implementation: OP_SETUPVAL's store and what the collectors have to know about it.
 */
inline void LuaSetUpvalue(
  lua_State* const L,
  UpVal* const upvalue,
  const LuaPlus::TObject& value
) noexcept
{
  const bool objects = value.tt >= LUA_TSTRING || upvalue->v->tt >= LUA_TSTRING;
  *upvalue->v = value;
  if (objects) {
    LuaGcBarrierValue(L, valtogco(upvalue), value);
  }
}

/**
 * Added in our engine implementation (lua_GcUpdate): the value at `idx` changes in place; if it is one of the running
 * C function's upvalues, the function is written.
 */
inline void LuaNoteUpvalueWritten(
  lua_State* const L,
  const int idx
) noexcept
{
  constexpr int kRegistryIntegerIndexBase = -40000;
  if (idx < LUA_GLOBALSINDEX && idx >= kRegistryIntegerIndexBase) {
    LuaContainerWritten(static_cast<const GCObject*>(L->base[-1].value.p));
  }
}

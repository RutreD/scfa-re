// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/sim/SelectionListener.h"

#include <cstddef>
#include <cstdint>
#include <exception>

#include "scfa/core/utils/Logging.h"
#include "scfa/gal/RenderProfiler.h"
#include "lua/LuaMemAccounting.h"
#include "lua/LuaObject.h"
#include "moho/entity/UserEntity.h"
#include "moho/lua/CScrLuaObjectFactory.h"
#include "moho/sim/CWldSession.h"
#include "moho/sim/SSelectionEvent.h"
#include "moho/unit/Broadcaster.h"
#include "moho/unit/core/IUnit.h"
#include "moho/unit/core/UserUnit.h"

namespace
{
  /**
   * Resolves a UserUnit's embedded `IUnit` base sub-object, matching the
   * `ResolveIUnitBridge` helper in CWldSession.cpp.
   */
  [[nodiscard]] moho::IUnit* ResolveUserUnitBridge(
    moho::UserUnit* const userUnit
  ) noexcept
  {
    return userUnit ? static_cast<moho::IUnit*>(userUnit) : nullptr;
  }

  /**
   * Walks one selection set and appends each unit's Lua handle to `outTable`
   * at 1-based indices.
   */
  void AppendSelectionSetUnitsToLuaSequence(
    const moho::WeakSet<moho::UserEntity>* const selectionSet,
    LuaPlus::LuaObject& outTable
  )
  {
    std::int32_t luaIndex = 1;
    for (moho::UserEntity* const entity : *selectionSet) {
      moho::IUnit* const unitBridge = ResolveUserUnitBridge(entity->IsUserUnit());
      if (unitBridge != nullptr) {
        LuaPlus::LuaObject unitLuaObj = unitBridge->GetLuaObject();
        outTable.SetObject(luaIndex, unitLuaObj);
        ++luaIndex;
      }
    }
  }
} // namespace

namespace moho
{
  /**
   * Re-links this listener node into the provided session-listener lane
   * (the lane anchor is the session selection broadcaster sentinel).
   */
  void SelectionListener::AttachToSessionListenerLane(
    CWldSession* const session
  )
  {
    session->mSelectionBroadcaster.AddListener(this);
  }

  /**
   * Detaches this selection-listener node from its current lane and leaves it
   * self-linked.
   */
  void SelectionListener::DetachFromSessionListenerLane(
    CWldSession* const
  )
  {
    ListUnlink();
  }

  /**
   * Builds four Lua sequence tables from the previous/current/added/removed selection sets carried by `event`, then
   * dispatches them to `/lua/ui/game/gamemain.lua:OnSelectionChanged(prev, current, added, removed)`.
   */
  void SelectionListener::OnEvent(
    const SSelectionEvent event
  )
  {
    CWldSession* const activeSession = WLD_GetSession();
    if (activeSession == nullptr) {
      return;
    }

    LuaPlus::LuaState* const luaState = activeSession->mState;
    if (luaState == nullptr) {
      return;
    }
    // FAF instrumentation (SCFA_GPU_PROFILE): a selection change's UI script, per call, with its allocations.
    const scfa::gal::CpuProfileScope profileSelection("UiSelection");
    const lua::ProfiledAllocationsSince selectionAllocations;

    LuaPlus::LuaObject previousSelectionTable(luaState);
    previousSelectionTable.AssignNewTable(luaState, 0, 0);
    AppendSelectionSetUnitsToLuaSequence(event.mPreviousSelection, previousSelectionTable);

    LuaPlus::LuaObject currentSelectionTable(luaState);
    currentSelectionTable.AssignNewTable(luaState, 0, 0);
    AppendSelectionSetUnitsToLuaSequence(event.mCurrentSelection, currentSelectionTable);

    LuaPlus::LuaObject addedSelectionTable(luaState);
    addedSelectionTable.AssignNewTable(luaState, 0, 0);
    AppendSelectionSetUnitsToLuaSequence(event.mAddedEntities, addedSelectionTable);

    LuaPlus::LuaObject removedSelectionTable(luaState);
    removedSelectionTable.AssignNewTable(luaState, 0, 0);
    AppendSelectionSetUnitsToLuaSequence(event.mRemovedEntities, removedSelectionTable);

    const LuaPlus::LuaObject gameMainModule = SCR_Import(luaState, "/lua/ui/game/gamemain.lua");
    const LuaPlus::LuaObject onSelectionChangedObj = gameMainModule["OnSelectionChanged"];
    if (!onSelectionChangedObj.IsFunction()) {
      onSelectionChangedObj.TypeError("call");
    }

    LuaPlus::LuaFunction onSelectionChangedFn(onSelectionChangedObj);
    try {
      onSelectionChangedFn.Call_Object4(
        previousSelectionTable, currentSelectionTable, addedSelectionTable, removedSelectionTable
      );
    } catch (const std::exception& exception) {
      scfa::Warnf(
        "Failure while running '/lua/ui/game/gamemain.lua:OnSelectionChanged': %s",
        exception.what() != nullptr ? exception.what() : "<unknown>"
      );
    } catch (...) {
      scfa::Warnf("Failure while running '/lua/ui/game/gamemain.lua:OnSelectionChanged': %s", "<unknown>");
    }
    SCFA_PROFILE_COUNT("ui.lua.allocs.selection", selectionAllocations.Blocks());
    SCFA_PROFILE_COUNT("ui.lua.allocbytes.selection", selectionAllocations.Bytes());
  }

  namespace
  {
    /**
     * The engine constructs exactly one `SelectionListener` for the process lifetime.
     */
    SelectionListener& GlobalSelectionListener() noexcept
    {
      static SelectionListener sListener;
      return sListener;
    }

    /**
     * Constructs the process-global `SelectionListener` instance and registers
     * it with the world-session loader's teardown/attach callback vector.
     * Called once during CRT `__xc_a` static initialization.
     *
     * The registry is typed on `ISessionListener`, this listener's primary
     * base, so the registration is an ordinary base conversion: the session
     * loader calls slot 0 (`AttachToSessionListenerLane`) on session creation
     * and slot 1 (`DetachFromSessionListenerLane`) on teardown.
     */
    [[maybe_unused]] const bool kSelectionListenerStaticInit = []() noexcept {
      SelectionListener& listener = GlobalSelectionListener();
      (void)WLD_AddOnTeardownCallback(static_cast<ISessionListener*>(&listener));
      return true;
    }();
  } // namespace
} // namespace moho

// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ui/UiGameEvents.h"

#include <algorithm>
#include <cstdint>
#include <exception>
#include <utility>
#include <vector>

#include "moho/lua/CScrLuaObjectFactory.h"
#include "moho/sim/BuildQueueCommandDecrement.h"
#include "moho/sim/CWldSessionPrivate.h"

namespace moho
{
  namespace
  {
    /**
     * The Lua state of the game whose interface is up.
     */
    LuaPlus::LuaState* sPlayingState = nullptr;

    /**
     * Pushes gamemain.lua's `function`; false, with nothing pushed, when it has none.
     */
    [[nodiscard]] bool PushGameEvent(
      LuaPlus::LuaState* const state,
      const char* const function
    )
    {
      lua_State* const luaState = state->m_state;
      const int top = lua_gettop(luaState);
      // A raw read: a module without the function answers any other with an error.
      SCR_Import(state, "/lua/ui/game/gamemain.lua").PushStack(state);
      lua_pushstring(luaState, function);
      lua_rawget(luaState, -2);
      if (lua_type(luaState, -1) == LUA_TFUNCTION) {
        return true;
      }
      lua_settop(luaState, top);
      return false;
    }

    /**
     * Pushes a list of `units`.
     */
    void PushUnits(
      LuaPlus::LuaState* const state,
      const std::vector<UserUnit*>& units
    )
    {
      LuaPlus::LuaObject list;
      list.AssignNewTable(state, static_cast<int>(units.size()), 0u);
      std::int32_t count = 0;
      for (UserUnit* const unit : units) {
        LuaPlus::LuaObject object = GetIUnitBridge(unit)->GetLuaObject();
        list.SetObject(++count, object);
      }
      list.PushStack(state);
    }

    /**
     * A number that differs when the unit's orders do: which ones, their order, types and counts.
     */
    [[nodiscard]] std::uint64_t OrdersMark(
      UserUnit& unit
    )
    {
      std::uint64_t mark = 14695981039346656037ull; // FNV-1a
      const auto add = [&mark](const std::uint32_t value) {
        mark = (mark ^ value) * 1099511628211ull;
      };
      if (auto* const links = GetUserUnitManagerQueueLinks(unit.GetCommandQueue()); links != nullptr) {
        for (const WeakPtr<UserCommandIssueHelper>& link : *links) {
          if (const UserCommandIssueHelper* const helper = link.GetObjectPtr(); helper != nullptr) {
            add(static_cast<std::uint32_t>(helper->mConstantData.cmd));
            add(static_cast<std::uint32_t>(ResolveCommandIssueHelperCommandType(*helper)));
            add(static_cast<std::uint32_t>(QueuedBuildCommandCount(*helper)));
          }
        }
      }
      return mark;
    }
  } // namespace

  void UI_CallGameEvent(
    LuaPlus::LuaState* const state,
    const char* const function,
    const std::function<int(lua_State*)>& pushArguments
  )
  {
    if (state == nullptr || state->m_state == nullptr) {
      return;
    }
    const int top = lua_gettop(state->m_state);
    try {
      if (PushGameEvent(state, function)) {
        lua_call(state->m_state, pushArguments(state->m_state), 0);
      }
    } catch (const std::exception& error) {
      scfa::Warnf("Failure while running 'gamemain.lua:%s': %s", function, error.what());
    }
    lua_settop(state->m_state, top);
  }

  void UI_SelectedOrdersBeat(
    LuaPlus::LuaState* const state
  )
  {
    using Mark = std::pair<EntId, std::uint64_t>;
    static std::vector<Mark> sMarks; // sorted by unit
    CWldSession* const session = WLD_GetActiveSession();
    sPlayingState = session != nullptr ? session->mState : nullptr;
    if (session == nullptr || state == nullptr || state->m_state == nullptr) {
      sMarks.clear();
      return;
    }

    constexpr const char* kFunction = "OnOrdersChanged";
    const int top = lua_gettop(state->m_state);
    bool wanted = false;
    try {
      wanted = PushGameEvent(state, kFunction);
    } catch (const std::exception&) {
      // A gamemain.lua that doesn't load has no events; the game reports it where it needs the file.
    }
    lua_settop(state->m_state, top);
    if (!wanted) {
      sMarks.clear();
      return;
    }

    fa::vector<UserUnit*> selection{};
    session->GetSelectionUnits(selection);
    std::vector<Mark> marks;
    std::vector<UserUnit*> changed;
    for (UserUnit* const unit : selection) {
      if (unit == nullptr) {
        continue;
      }
      const Mark mark{unit->mParams.mEntityId, OrdersMark(*unit)};
      const auto last = std::ranges::lower_bound(sMarks, mark.first, {}, &Mark::first);
      if (last != sMarks.end() && last->first == mark.first && last->second != mark.second) {
        changed.push_back(unit);
      }
      marks.push_back(mark);
    }
    std::ranges::sort(marks);
    sMarks = std::move(marks);
    if (changed.empty()) {
      return;
    }

    UI_CallGameEvent(state, kFunction, [&](lua_State*) {
      PushUnits(state, changed);
      return 1;
    });
  }

  void UI_GameClosing(
    LuaPlus::LuaState* const state
  )
  {
    // Not for a game given up while it loads: that would load gamemain.lua only now.
    if (std::exchange(sPlayingState, nullptr) == state && state != nullptr) {
      UI_CallGameEvent(state, "OnGameClosing", [](lua_State*) {
        return 0;
      });
    }
  }

  void UI_FilterBoxSelection(
    LuaPlus::LuaState* const state,
    WeakSet<UserEntity>& units
  )
  {
    constexpr const char* kFunction = "FilterBoxSelection";
    if (state == nullptr || state->m_state == nullptr || units.Empty()) {
      return;
    }
    lua_State* const luaState = state->m_state;
    const int top = lua_gettop(luaState);
    try {
      if (PushGameEvent(state, kFunction)) {
        std::vector<UserUnit*> boxed;
        for (UserEntity* const entity : units) {
          if (UserUnit* const unit = entity->IsUserUnit(); unit != nullptr) {
            boxed.push_back(unit);
          }
        }
        PushUnits(state, boxed);
        lua_call(luaState, 1, 1);
        if (lua_type(luaState, -1) == LUA_TTABLE) {
          WeakSet<UserEntity> kept;
          const LuaPlus::LuaObject answer(LuaPlus::LuaStackObject(state, lua_gettop(luaState)));
          for (LuaPlus::LuaTableIterator iter(answer, 1); !iter.m_isDone; iter.Next()) {
            UserUnit* const unit = GetUserUnitOptional(iter.m_valueObj, state);
            if (unit != nullptr && std::ranges::find(boxed, unit) != boxed.end()) {
              (void)kept.Add(unit);
            }
          }
          units = kept;
        }
      }
    } catch (const std::exception& error) {
      scfa::Warnf("Failure while running 'gamemain.lua:%s': %s", kFunction, error.what());
    }
    lua_settop(luaState, top);
  }
} // namespace moho

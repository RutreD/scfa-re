// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "remote/SyncRouting.h"

#include <algorithm>
#include <charconv>
#include <cstdlib>
#include <cstring>
#include <utility>

#include "scfa/core/streams/Stream.h"
#include "scfa/core/utils/Logging.h"
#include "lua/LuaBytes.h"
#include "lua/LuaRuntimeTypes.h"
#include "lua/LuaTableIterator.h"
#include "moho/entity/Entity.h"
#include "moho/entity/EntityCategoryReflection.h"
#include "moho/entity/EntityDb.h"
#include "moho/entity/EntityId.h"
#include "moho/lua/CScrLuaObjectFactory.h"
#include "moho/sim/CArmyImpl.h"
#include "moho/sim/SSTIArmyVariableData.h"
#include "moho/sim/SSTICommandSource.h"
#include "moho/sim/SimDriver.h"
#include "remote/VisibilityOracle.h"
#include "moho/sim/Sim.h"
#include "platform/NanSign.h"

// Added in our engine implementation, server mode: see SyncRouting.h.

namespace scfa::remote
{
  namespace
  {
    using lua_bytes::kTagNumber;
    using lua_bytes::kTagString;
    using lua_bytes::kTagTableBegin;
    using lua_bytes::kTagTableEnd;

    constexpr SSyncIdField kIdFields[] = {
      {"CancelCountdown", "entity", ESyncIdAudience::Owner},    // `lua/SimSync.lua:189`
      {"FloatingEntityText", "entity", ESyncIdAudience::Owner}, // `lua/SimSync.lua:164`
      {"Reclaim", "", ESyncIdAudience::Seen},                   // `lua/sim/Prop.lua:390`
      {"ReleaseIds", "", ESyncIdAudience::Owner},               // `lua/sim/Unit.lua:2173`
      {"StartCountdown", "entity", ESyncIdAudience::Owner},     // `lua/SimSync.lua:177`
      {"UnitData", "", ESyncIdAudience::Owner},                 // `lua/sim/Unit.lua:79`
      {"UserUnitEnhancements", "", ESyncIdAudience::Allies},    // `lua/SimSync.lua:109`
    };

    /**
     * A stream that appends to a vector, for `LuaObject::ToByteStream`.
     */
    class CByteVectorStream final : public scfa::Stream
    {
    public:
      explicit CByteVectorStream(
        std::vector<std::uint8_t>& out
      ) noexcept
        : mOut(out)
      {}

    protected:
      void VirtWrite(
        const char* const data,
        const std::size_t size
      ) override
      {
        mOut.insert(
          mOut.end(), reinterpret_cast<const std::uint8_t*>(data), reinterpret_cast<const std::uint8_t*>(data) + size
        );
      }

    private:
      std::vector<std::uint8_t>& mOut;
    };

    void Encode(
      LuaPlus::LuaObject& value,
      std::vector<std::uint8_t>& out
    )
    {
      CByteVectorStream stream(out);
      (void)value.ToByteStream(stream);
    }

    void AppendString(
      std::vector<std::uint8_t>& out,
      const std::string_view text
    )
    {
      out.push_back(kTagString);
      out.insert(out.end(), text.begin(), text.end());
      out.push_back(0u);
    }

    void AppendNumber(
      std::vector<std::uint8_t>& out,
      const float value
    )
    {
      out.push_back(kTagNumber);
      const float onPc = platform::NanToPc(value); // as LuaObject::ToByteStream writes the whole form
      const auto* const bytes = reinterpret_cast<const std::uint8_t*>(&onPc);
      out.insert(out.end(), bytes, bytes + sizeof(onPc));
    }

    /**
     * An id key of a table written by sim Lua: a string of digits or a number.
     */
    [[nodiscard]] bool ParseId(
      const LuaPlus::LuaObject& key,
      std::uint32_t& id
    )
    {
      if (key.IsNumber()) {
        id = static_cast<std::uint32_t>(key.GetNumber());
        return true;
      }
      if (!key.IsString()) {
        return false;
      }
      const char* const text = key.GetString();
      const char* const end = text + std::strlen(text);
      return std::from_chars(text, end, id).ptr == end;
    }

    CSyncRouter* sActiveRouter = nullptr;

    /**
     * Enters a view for one call, on every way out of it.
     */
    struct SViewScope
    {
      CSyncRouter& router;
      moho::Sim& sim;
      SViewScope(
        CSyncRouter& r,
        moho::Sim& s,
        const std::int32_t view
      )
        : router(r)
        , sim(s)
      {
        router.EnterView(sim, view);
      }
      ~SViewScope()
      {
        router.LeaveView(sim);
      }
    };

    /**
     * Whether an engine function reads only, as a function run once per player must (plan WPR.26): more than one run of
     * a write would change the sim.
     */
    [[nodiscard]] bool ReadsOnly(
      const char* const name
    ) noexcept
    {
      if (name == nullptr) {
        return false;
      }
      for (const char* const prefix : {"Get", "Is", "Can"}) {
        if (std::strncmp(name, prefix, std::strlen(prefix)) == 0) {
          return true;
        }
      }
      for (const char* const known :
           {"insert",
            "remove",
            "getn",
            "getsize",
            "empty",
            "find",
            "pairs",
            "ipairs",
            "next",
            "type",
            "tostring",
            "tonumber",
            "unpack",
            "rawget",
            "getmetatable",
            "setmetatable",
            "assert",
            "import",
            "WARN",
            "LOG",
            "SPEW",
            "_ALERT",
            "format",
            "len",
            "sub",
            "lower",
            "upper",
            "OkayToMessWithArmy",
            "ArmyIsCivilian",
            "ArmyIsOutOfGame",
            "EntityCategoryContains",
            "SyncRecallStatus"}) {
        if (std::strcmp(name, known) == 0) {
          return true;
        }
      }
      return false;
    }

    int RecallResyncThunk(lua_State* state);

    /**
     * Known by what it is, not by a name: a category set's `+`, `-` and `*`, which make a new set, and
     * `ResyncRecallVoting`'s wrapper, a call of this file's own.
     */
    [[nodiscard]] bool IsKnownFunction(
      lua_State* const state,
      lua_Debug* const debug
    )
    {
      lua_getinfo(state, "f", debug);
      const lua_CFunction function = lua_tocfunction(state, -1);
      lua_settop(state, -2);
      return function == &moho::cfunc_EntityCategory__add || function == &moho::cfunc_EntityCategory__sub ||
        function == &moho::cfunc_EntityCategory__mul || function == &RecallResyncThunk;
    }

    void FanOutCallHook(
      lua_State* const state,
      lua_Debug* const debug
    )
    {
      if (
        lua_getinfo(state, "Sn", debug) != 0 && debug->what != nullptr && std::strcmp(debug->what, "C") == 0 &&
        !ReadsOnly(debug->name) && !IsKnownFunction(state, debug) && sActiveRouter != nullptr
      ) {
        sActiveRouter->NoteFanOutViolation(debug->name != nullptr ? debug->name : "?");
      }
    }

    /**
     * The call hook above, for the runs of one function under each player's focus.
     */
    struct SFanOutGuard
    {
      lua_State* state;
      lua_Hook hook;
      int mask;
      int count;
      explicit SFanOutGuard(
        lua_State* const s
      )
        : state(s)
        , hook(lua_gethook(s))
        , mask(lua_gethookmask(s))
        , count(lua_gethookcount(s))
      {
        lua_sethook(state, &FanOutCallHook, LUA_MASKCALL, 0);
      }
      ~SFanOutGuard()
      {
        lua_sethook(state, hook, mask, count);
      }
    };

    void CallOriginal(
      lua_State* const state,
      const int argumentCount,
      const int results
    )
    {
      lua_pushvalue(state, lua_upvalueindex(1));
      for (int argument = 1; argument <= argumentCount; ++argument) {
        lua_pushvalue(state, argument);
      }
      lua_call(state, argumentCount, results);
    }

    /**
     * A function that writes only `Sync`, and writes per-player data only under a real focus: once under each view's
     * focus and once as it stands, for observers (WP6.5).
     */
    int FanOutThunk(
      lua_State* const state
    )
    {
      CSyncRouter* const router = sActiveRouter;
      const int argumentCount = lua_gettop(state);
      if (router != nullptr && router->CurrentSim() != nullptr) {
        moho::Sim& sim = *router->CurrentSim();
        const SFanOutGuard guard(state);
        for (std::size_t view = 0; view < router->ViewCount(); ++view) {
          SViewScope scope(*router, sim, static_cast<std::int32_t>(view));
          CallOriginal(state, argumentCount, 0);
        }
        if (router->FocusForLua() >= 0) {
          return 0; // that view's turn was above; the sim's own table isn't the current one
        }
      }
      CallOriginal(state, argumentCount, 0);
      return 0;
    }

    /**
     * `DoCallback(name, data, units)` (`lua/SimCallbacks.lua:58`), for the callbacks whose writes aren't for their
     * source alone.
     */
    int DoCallbackThunk(
      lua_State* const state
    )
    {
      const int argumentCount = lua_gettop(state);
      CSyncRouter* const router = sActiveRouter;
      const char* const name = argumentCount > 0 && lua_isstring(state, 1) ? lua_tostring(state, 1) : nullptr;
      if (router != nullptr && name != nullptr && std::strcmp(name, kRecallVoteCallback) == 0) {
        // `ArmyRequestRecall` (`lua/sim/Recall.lua:267`) forks the vote's thread, a local function.
        router->SetForkingRecallVote(true);
        struct SEnd
        {
          CSyncRouter& router;
          ~SEnd()
          {
            router.SetForkingRecallVote(false);
          }
        } end{*router};
        CallOriginal(state, argumentCount, 0);
        return 0;
      }
      if (
        router != nullptr && router->CurrentSim() != nullptr && name != nullptr &&
        std::strcmp(name, kPaintingCallback) == 0
      ) {
        moho::Sim& sim = *router->CurrentSim();
        const std::int32_t sourceView = router->SourceView(sim);
        const std::int32_t source = sourceView >= 0 ? router->ViewArmy(static_cast<std::size_t>(sourceView)) : -1;
        const SFanOutGuard guard(state);
        for (std::size_t view = 0; view < router->ViewCount(); ++view) {
          if (router->Allied(sim, view, source)) {
            SViewScope scope(*router, sim, static_cast<std::int32_t>(view));
            CallOriginal(state, argumentCount, 0);
          }
        }
        return 0;
      }
      CallOriginal(state, argumentCount, 0);
      return 0;
    }

    /**
     * A function whose write every client makes, or that filters by the focus itself, run once with the sim's own table
     * and focus -1, also inside a player's command.
     */
    int SimOwnThunk(
      lua_State* const state
    )
    {
      const int argumentCount = lua_gettop(state);
      CSyncRouter* const router = sActiveRouter;
      if (router == nullptr || router->CurrentSim() == nullptr) {
        CallOriginal(state, argumentCount, 0);
        return 0;
      }
      moho::Sim& sim = *router->CurrentSim();
      router->EnterSimOwn(sim);
      struct SLeave
      {
        CSyncRouter& router;
        moho::Sim& sim;
        ~SLeave()
        {
          router.LeaveView(sim);
        }
      } leave{*router, sim};
      CallOriginal(state, argumentCount, 0);
      return 0;
    }

    /**
     * The army (1-based) of a unit's `Army` or a brain's `GetArmyIndex()`; 0 if neither.
     */
    [[nodiscard]] int ArmyOfSelf(
      lua_State* const state,
      const int index
    )
    {
      lua_pushstring(state, "Army");
      lua_gettable(state, index);
      int army = lua_isnumber(state, -1) ? static_cast<int>(lua_tonumber(state, -1)) : 0;
      lua_settop(state, -2);
      if (army != 0) {
        return army;
      }
      lua_pushstring(state, "GetArmyIndex");
      lua_gettable(state, index);
      if (lua_isfunction(state, -1)) {
        lua_pushvalue(state, index);
        lua_call(state, 1, 1);
        army = lua_isnumber(state, -1) ? static_cast<int>(lua_tonumber(state, -1)) : 0;
      }
      lua_settop(state, -2);
      return army;
    }

    /**
     * A method that writes per-player data only under its object's own focus: under each view
     * focused on its owner. `Unit:SendNotifyMessage` (`lua/sim/Unit.lua:4971`) writes only `Sync`.
     */
    int OwnerThunk(
      lua_State* const state
    )
    {
      const int argumentCount = lua_gettop(state);
      CSyncRouter* const router = sActiveRouter;
      const int army =
        router != nullptr && router->CurrentSim() != nullptr && argumentCount > 0 && lua_istable(state, 1)
        ? ArmyOfSelf(state, 1)
        : 0;
      if (army <= 0 || router->ViewOfArmy(army - 1) < 0) {
        const int base = lua_gettop(state);
        CallOriginal(state, argumentCount, LUA_MULTRET);
        return lua_gettop(state) - base;
      }
      moho::Sim& sim = *router->CurrentSim();
      const SFanOutGuard guard(state);
      for (std::size_t view = 0; view < router->ViewCount(); ++view) {
        if (router->ViewArmy(view) == army - 1) {
          SViewScope scope(*router, sim, static_cast<std::int32_t>(view));
          CallOriginal(state, argumentCount, 0);
        }
      }
      return 0;
    }

    /**
     * `DiplomacyHandler(action)` (`lua/SimDiplomacy.lua:6`) writes the action for its target only under the target's
     * focus, and changes alliances: once, under the first view on `action.To`.
     */
    int ActionTargetThunk(
      lua_State* const state
    )
    {
      const int argumentCount = lua_gettop(state);
      CSyncRouter* const router = sActiveRouter;
      int army = 0;
      if (router != nullptr && router->CurrentSim() != nullptr && argumentCount > 0 && lua_istable(state, 1)) {
        lua_pushstring(state, "To");
        lua_gettable(state, 1);
        army = lua_isnumber(state, -1) ? static_cast<int>(lua_tonumber(state, -1)) : 0;
        lua_settop(state, -2);
      }
      const std::int32_t view = army > 0 ? router->ViewOfArmy(army - 1) : -1;
      if (view < 0) {
        CallOriginal(state, argumentCount, 0);
        return 0;
      }
      moho::Sim& sim = *router->CurrentSim();
      {
        SViewScope scope(*router, sim, view);
        CallOriginal(state, argumentCount, 0);
      }
      lua_pushstring(state, "Action");
      lua_gettable(state, 1);
      const char* const kind = lua_isstring(state, -1) ? lua_tostring(state, -1) : "";
      const bool announced = std::strcmp(kind, "accept") == 0 || std::strcmp(kind, "break") == 0;
      lua_settop(state, -2);
      if (announced) {
        lua_pushstring(state, "From");
        lua_gettable(state, 1);
        const int from = lua_isnumber(state, -1) ? static_cast<int>(lua_tonumber(state, -1)) : 0;
        lua_settop(state, -2);
        LuaPlus::LuaObject announce = moho::SCR_Import(sim.mLuaState, "/lua/simdiplomacy.lua")["SyncAnnouncement"];
        if (announce.IsFunction()) {
          const SFanOutGuard guard(state);
          for (std::size_t other = 0; other < router->ViewCount(); ++other) {
            const std::int32_t otherArmy = router->ViewArmy(other);
            if (otherArmy != army - 1 && otherArmy != from - 1) {
              SViewScope scope(*router, sim, static_cast<std::int32_t>(other));
              announce.PushStack(state);
              lua_pushvalue(state, 1);
              lua_call(state, 1, 0);
            }
          }
        }
      }
      return 0;
    }

    /**
     * `lua/sim/Recall.lua`'s writers, called when the code that runs once found that its focus is on the voting team:
     * once under each view of that team.
     */
    int RecallTeamThunk(
      lua_State* const state
    )
    {
      const int argumentCount = lua_gettop(state);
      CSyncRouter* const router = sActiveRouter;
      const std::int32_t focus = router != nullptr ? router->FocusForLua() : -1;
      if (focus < 0 || router->CurrentSim() == nullptr) {
        CallOriginal(state, argumentCount, 0);
        return 0;
      }
      moho::Sim& sim = *router->CurrentSim();
      const SFanOutGuard guard(state);
      for (std::size_t view = 0; view < router->ViewCount(); ++view) {
        if (router->Allied(sim, view, focus)) {
          SViewScope scope(*router, sim, static_cast<std::int32_t>(view));
          CallOriginal(state, argumentCount, 0);
        }
      }
      return 0;
    }

    /**
     * `SyncCloseRecallVote(passed)`: the team's writer, and what the voting thread does for a client off the team when
     * the vote passes (`lua/sim/Recall.lua:195`), which under the requester's focus it doesn't reach.
     */
    int RecallCloseThunk(
      lua_State* const state
    )
    {
      const int argumentCount = lua_gettop(state);
      CSyncRouter* const router = sActiveRouter;
      const std::int32_t focus = router != nullptr ? router->FocusForLua() : -1;
      const bool passed = argumentCount > 0 && lua_toboolean(state, 1) != 0;
      (void)RecallTeamThunk(state);
      if (!passed || focus < 0 || router->CurrentSim() == nullptr) {
        return 0;
      }
      moho::Sim& sim = *router->CurrentSim();
      LuaPlus::LuaState* const luaState = sim.mLuaState;
      LuaPlus::LuaObject brains = luaState->GetGlobals()["ArmyBrains"];
      LuaPlus::LuaObject brain = brains.IsTable() ? brains[static_cast<int32_t>(focus + 1)] : LuaPlus::LuaObject{};
      LuaPlus::LuaObject nickname = brain.IsTable() ? brain["Nickname"] : LuaPlus::LuaObject{};
      LuaPlus::LuaObject announce = moho::SCR_Import(luaState, "/lua/simdiplomacy.lua")["SyncAnnouncement"];
      if (!announce.IsFunction()) {
        return 0;
      }
      LuaPlus::LuaObject announcement;
      announcement.AssignNewTable(luaState, 0, 2u);
      announcement.SetString("Action", "recall");
      announcement.SetString("Team", nickname.IsString() ? nickname.GetString() : "");
      const SFanOutGuard guard(state);
      for (std::size_t view = 0; view < router->ViewCount(); ++view) {
        if (!router->Allied(sim, view, focus)) {
          SViewScope scope(*router, sim, static_cast<std::int32_t>(view));
          announce.PushStack(state);
          announcement.PushStack(state);
          lua_call(state, 1, 0);
        }
      }
      return 0;
    }

    /**
     * `SyncRecallStatus()`: a lockstep client's sim keeps one thread that sends its status as its
     * cooldown runs out. Here each view has a due tick (`RunRecallStatus`).
     */
    int RecallStatusThunk(
      [[maybe_unused]] lua_State* const state
    )
    {
      CSyncRouter* const router = sActiveRouter;
      if (router == nullptr || router->CurrentSim() == nullptr) {
        return 0;
      }
      const moho::Sim& sim = *router->CurrentSim();
      const std::int32_t focus = router->FocusForLua();
      for (std::size_t view = 0; view < router->ViewCount(); ++view) {
        const bool due = focus < 0 ||
          (router->SingleViewRecallStatus() > 0 ? static_cast<std::int32_t>(view) == router->CurrentView()
                                                : router->Allied(sim, view, focus));
        if (due) {
          router->MarkRecallStatus(view);
        }
      }
      return 0;
    }

    /**
     * `ResyncRecallVoting()` writes for the view whose focus is set: its status too, and no other's.
     */
    int RecallResyncThunk(
      lua_State* const state
    )
    {
      const int argumentCount = lua_gettop(state);
      CSyncRouter* const router = sActiveRouter;
      if (router != nullptr) {
        router->AddSingleViewRecallStatus(1);
      }
      struct SEnd
      {
        CSyncRouter* router;
        ~SEnd()
        {
          if (router != nullptr) {
            router->AddSingleViewRecallStatus(-1);
          }
        }
      } end{router};
      CallOriginal(state, argumentCount, 0);
      return 0;
    }

    /**
     * `AIBrain:SetDefeatStatus(status)` (`lua/aibrain.lua:435`) tells `lua/sim/Recall.lua:45` of a defeat through a
     * function it took before there was a router: what that does, for each view on the army's team.
     */
    int RecallDefeatThunk(
      lua_State* const state
    )
    {
      const int argumentCount = lua_gettop(state);
      CSyncRouter* const router = sActiveRouter;
      const bool recalled =
        argumentCount > 1 && lua_isstring(state, 2) && std::strcmp(lua_tostring(state, 2), "Recalled") == 0;
      const int army = router != nullptr && argumentCount > 0 && lua_istable(state, 1) ? ArmyOfSelf(state, 1) : 0;
      CallOriginal(state, argumentCount, 0);
      if (army <= 0 || recalled || router->CurrentSim() == nullptr || !router->RecallResync().IsFunction()) {
        return 0;
      }
      moho::Sim& sim = *router->CurrentSim();
      const SFanOutGuard guard(state);
      for (std::size_t view = 0; view < router->ViewCount(); ++view) {
        if (router->Allied(sim, view, army - 1)) {
          SViewScope scope(*router, sim, static_cast<std::int32_t>(view));
          router->RecallResync().PushStack(state);
          lua_call(state, 0, 0);
        }
      }
      return 0;
    }

    [[nodiscard]] lua_CFunction ThunkOf(
      const ESyncWrap wrap
    ) noexcept
    {
      switch (wrap) {
      case ESyncWrap::FanOut:
        return &FanOutThunk;
      case ESyncWrap::ActionTarget:
        return &ActionTargetThunk;
      case ESyncWrap::Owner:
        return &OwnerThunk;
      case ESyncWrap::DoCallback:
        return &DoCallbackThunk;
      case ESyncWrap::SimOwn:
        return &SimOwnThunk;
      case ESyncWrap::RecallTeam:
        return &RecallTeamThunk;
      case ESyncWrap::RecallClose:
        return &RecallCloseThunk;
      case ESyncWrap::RecallStatus:
        return &RecallStatusThunk;
      case ESyncWrap::RecallResync:
        return &RecallResyncThunk;
      case ESyncWrap::RecallDefeat:
        return &RecallDefeatThunk;
      }
      return nullptr;
    }
  } // namespace

  std::span<const SSyncIdField> SyncIdFields() noexcept
  {
    return kIdFields;
  }

  CSyncRouter::CSyncRouter(
    const std::size_t viewCount
  )
    : mPlayers(viewCount)
  {
    sActiveRouter = this;
    moho::LUA_SetThreadRouting(this);
    for (std::size_t view = 0; view < mPlayers.size(); ++view) {
      mPlayers[view].army = static_cast<std::int32_t>(view);
    }
  }

  CSyncRouter::~CSyncRouter()
  {
    if (sActiveRouter == this) {
      sActiveRouter = nullptr;
      moho::LUA_SetThreadRouting(nullptr);
    }
  }

  std::int32_t CSyncRouter::FocusForLua() const noexcept
  {
    return mFrames.empty() || mFrames.back().view < 0 ? -1
                                                      : mPlayers[static_cast<std::size_t>(mFrames.back().view)].army;
  }

  std::int32_t CSyncRouter::ViewOfArmy(
    const std::int32_t army
  ) const noexcept
  {
    for (std::size_t view = 0; view < mPlayers.size(); ++view) {
      if (mPlayers[view].army == army) {
        return static_cast<std::int32_t>(view);
      }
    }
    return -1;
  }

  std::int32_t CSyncRouter::SourceView(
    const moho::Sim& sim
  ) const
  {
    const auto source = static_cast<unsigned int>(sim.mCurCommandSource);
    for (std::size_t view = 0; view < mPlayers.size(); ++view) {
      if (mPlayers[view].source == static_cast<std::int32_t>(source)) {
        return static_cast<std::int32_t>(view);
      }
    }
    // Before the first sync, or a source no view's client has: the first army it may command
    // (`GetArmyOfCommandSource`, `lua/SimUtils.lua`). One that commands no army is an observer's.
    for (std::size_t army = 0; army < sim.mArmiesList.size(); ++army) {
      const moho::CArmyImpl* const candidate = sim.mArmiesList[army];
      if (candidate != nullptr && candidate->mVarDat.mValidCommandSources.Contains(source)) {
        return ViewOfArmy(static_cast<std::int32_t>(army));
      }
    }
    return -1;
  }

  void CSyncRouter::FollowCommandSources(
    const moho::Sim& sim
  )
  {
    // A session gives humans their sources in army order (`lua/simInit.lua:459-470`, `:480-487`), and
    // an army can hold several: with shared control, its allies' too.
    std::int32_t human = 0;
    for (std::size_t view = 0; view < mPlayers.size() && view < sim.mArmiesList.size(); ++view) {
      SPlayerSync& player = mPlayers[view];
      if (player.source >= 0) {
        if (player.army < 0 || static_cast<std::size_t>(player.army) >= sim.mArmiesList.size()) {
          continue;
        }
        const moho::CArmyImpl* const current = sim.mArmiesList[static_cast<std::size_t>(player.army)];
        const auto source = static_cast<unsigned int>(player.source);
        const bool onFocus = current != nullptr && current->mVarDat.mValidCommandSources.Contains(source);
        const bool left = player.sourceOnFocus && !onFocus;
        player.sourceOnFocus = onFocus;
        if (!left) {
          continue; // a view moved with `SetFocusArmy` isn't holding its source there
        }
        // Gone from its army. A defeat just removes it (`lua/sim/MatchState.lua` `ObserverAfterDeath`); a merge
        // gives it to another.
        bool moved = false;
        for (std::size_t army = 0; army < sim.mArmiesList.size(); ++army) {
          const moho::CArmyImpl* const candidate = sim.mArmiesList[army];
          if (candidate != nullptr && candidate->mVarDat.mValidCommandSources.Contains(source)) {
            MoveView(view, static_cast<std::int32_t>(army));
            moved = true;
            break;
          }
        }
        if (!moved && mSourceGone) {
          mSourceGone(view); // plan WP13.6
        }
        continue;
      }
      const moho::CArmyImpl* const army = sim.mArmiesList[view];
      if (army == nullptr) {
        continue;
      }
      for (std::int32_t source = 0; source < 64; ++source) {
        if (army->mVarDat.mValidCommandSources.Contains(static_cast<unsigned int>(source))) {
          player.source =
            army->mVarDat.mValidCommandSources.Contains(static_cast<unsigned int>(human)) ? human : source;
          player.sourceOnFocus = true;
          ++human;
          break;
        }
      }
    }
  }

  void CSyncRouter::MoveView(
    const std::size_t view,
    const std::int32_t army
  )
  {
    mMoves.emplace_back(view, army);
  }

  void CSyncRouter::RequestResync(
    const std::size_t view
  )
  {
    mResyncs.push_back(view);
  }

  void CSyncRouter::SendScoreHistory(
    const std::size_t view
  )
  {
    mScoreHistories.push_back(view);
  }

  void CSyncRouter::RequestGameEnd(
    std::vector<std::pair<std::int32_t, std::string>> results
  )
  {
    mGameEndResults = std::move(results);
    mGameEndAsked = true;
  }

  void CSyncRouter::SetFocusFromLua(
    const std::int32_t army
  )
  {
    // The server's own filter stays -1. A call with no view's focus set has no client to move.
    if (!mFrames.empty() && mFrames.back().view >= 0) {
      MoveView(static_cast<std::size_t>(mFrames.back().view), army);
    }
  }

  void CSyncRouter::ApplyMovesAndResyncs(
    moho::Sim& sim
  )
  {
    const auto toLuaArmy = [](const std::int32_t army) {
      return army == -1 ? -1 : army + 1;
    };
    for (const auto& [view, army] : mMoves) {
      SPlayerSync& player = mPlayers[view];
      const std::int32_t previous = player.army;
      if (previous == army) {
        continue;
      }
      player.army = army;
      const moho::CArmyImpl* const focused = army >= 0 && static_cast<std::size_t>(army) < sim.mArmiesList.size()
        ? sim.mArmiesList[static_cast<std::size_t>(army)]
        : nullptr;
      player.sourceOnFocus = focused != nullptr && player.source >= 0 &&
        focused->mVarDat.mValidCommandSources.Contains(static_cast<unsigned int>(player.source));
      SViewScope scope(*this, sim, static_cast<std::int32_t>(view));
      try {
        // What `Sim::Sync` calls when a lockstep client's focus changes.
        const LuaPlus::LuaFunction<> note(sim.mLuaState->GetGlobal(kNoteFocusArmyChanged));
        note.Call_Int2(toLuaArmy(army), toLuaArmy(previous));
      } catch (const std::exception& error) {
        scfa::Warnf("sync routing: NoteFocusArmyChanged failed: %s", error.what());
      }
    }
    mMoves.clear();

    for (const std::size_t view : mResyncs) {
      SViewScope scope(*this, sim, static_cast<std::int32_t>(view));
      try {
        // The parts of `OnPostLoad` (`lua/simInit.lua:565`) that write only `Sync`: the others fork
        // threads or re-add objectives, which stay as they are for everyone else.
        for (const char* const module : {"/lua/sim/simuistate.lua", "/lua/simdialogue.lua"}) {
          const LuaPlus::LuaFunction<> onPostLoad(moho::SCR_Import(sim.mLuaState, module)[kOnPostLoad]);
          onPostLoad();
        }
        // Issue #537: what `BeginSession` (`lua/simInit.lua:339-348`, `BeginSessionAI` `:379`) sends once, with
        // the game's first beat, and the UI keeps: a returning player's new process never had that beat. Without
        // the playable area, FAF's score panel (`score.lua:531`, `MapSizeText`) stops half built, and with it
        // `OnFirstUpdate` before the faction skin. The area is the current one (`SetPlayableArea` keeps it in
        // `ScenarioInfo.MapData.PlayableRect`), else the whole map, as `BeginSession` sends it.
        if (!moho::SCR_LuaDoString(
              "local info = ScenarioInfo\n"
              "if not Sync.NewPlayableArea then\n"
              "  local rect = info.MapData and info.MapData.PlayableRect\n"
              "  if rect then Sync.NewPlayableArea = {rect[1], rect[2], rect[3], rect[4]}\n"
              "  else Sync.NewPlayableArea = {0, 0, info.size[1], info.size[2]} end\n"
              "end\n"
              "if not Sync.Restrictions then Sync.Restrictions = import('/lua/game.lua').GetRestrictions() end\n"
              "if Sync.GameHasAIs == nil then Sync.GameHasAIs = info.GameHasAIs end\n",
              sim.mLuaState
            )) {
          scfa::Warnf("sync routing: a view's resync could not send the game's start keys");
        }
        // `simInit` also imports `/lua/simsync.lua`, a second copy of what `doscript` already ran
        // (`:5`), whose `UnitData` and `Sync` are empty and its own. The live ones are the globals, and
        // the global `NoteFocusArmyChanged` sends the view's unit data and allies' enhancements, the
        // latter replacing `simuistate`'s every unit's, and its pings and recall votes.
        // Issue #537: it also writes `Sync.FocusArmyChanged`, here for a focus that didn't change. A
        // returning player's new process applies this beat before its game interface exists, and FAF's
        // UI handlers of that key (`UserSync.lua`: avatars, tabs, ...) then build half an interface, so
        // its score panel and faction skin never came. The key stays as it was before the call: a real
        // move earlier this beat (above) keeps its own.
        const std::int32_t army = toLuaArmy(mPlayers[view].army);
        LuaPlus::LuaObject sync = sim.mLuaState->GetGlobal("Sync");
        const LuaPlus::LuaObject focusChangeBefore = sync.IsTable() ? sync["FocusArmyChanged"] : LuaPlus::LuaObject{};
        const LuaPlus::LuaFunction<> note(sim.mLuaState->GetGlobal(kNoteFocusArmyChanged));
        note.Call_Int2(army, army);
        sync = sim.mLuaState->GetGlobal("Sync");
        if (sync.IsTable()) {
          if (focusChangeBefore.IsNil()) {
            sync.SetNil("FocusArmyChanged");
          } else {
            sync.SetObject("FocusArmyChanged", focusChangeBefore);
          }
        }
      } catch (const std::exception& error) {
        scfa::Warnf("sync routing: a view's resync failed: %s", error.what());
      }
    }
    mResyncs.clear();
  }

  void CSyncRouter::EnterCommand(
    moho::Sim& sim
  )
  {
    EnterView(sim, SourceView(sim));
  }

  void CSyncRouter::EnterSimOwn(
    moho::Sim& sim
  )
  {
    mSim = &sim;
    SFrame frame{-1, LuaPlus::LuaObject{}};
    for (const SFrame& outer : mFrames) {
      if (outer.previousSync.IsTable()) {
        // The outermost saved table is the sim's own.
        LuaPlus::LuaObject globals = sim.mLuaState->GetGlobals();
        frame.previousSync = globals["Sync"];
        globals.SetObject("Sync", outer.previousSync);
        break;
      }
    }
    mFrames.push_back(std::move(frame));
  }

  void CSyncRouter::LeaveCommand(
    moho::Sim& sim
  )
  {
    LeaveView(sim);
  }

  void CSyncRouter::EnterView(
    moho::Sim& sim,
    const std::int32_t view
  )
  {
    mSim = &sim;
    SFrame frame{view, LuaPlus::LuaObject{}};
    if (view >= 0 && static_cast<std::size_t>(view) < mPlayers.size()) {
      SPlayerSync& target = mPlayers[static_cast<std::size_t>(view)];
      LuaPlus::LuaState* const state = sim.mLuaState;
      LuaPlus::LuaObject globals = state->GetGlobals();
      frame.previousSync = globals["Sync"];
      if (!target.context.IsTable()) {
        // As `lua/SimSync.lua:10-19` sets up `Sync`: code writes straight into these four.
        target.context.AssignNewTable(state, 0, 4u);
        for (const char* const key : {"AIBrainData", "UnitData", "ReleaseIds", "Reclaim"}) {
          LuaPlus::LuaObject inner;
          inner.AssignNewTable(state, 0, 0u);
          target.context.SetObject(key, inner);
        }
      }
      target.contextUsed = true;
      globals.SetObject("Sync", target.context);
    } else if (view == kUnviewedThread) {
      LuaPlus::LuaState* const state = sim.mLuaState;
      LuaPlus::LuaObject globals = state->GetGlobals();
      frame.previousSync = globals["Sync"];
      if (!mUnviewedSync.IsTable()) {
        mUnviewedSync.AssignNewTable(state, 0, 4u);
        for (const char* const key : {"AIBrainData", "UnitData", "ReleaseIds", "Reclaim"}) {
          LuaPlus::LuaObject inner;
          inner.AssignNewTable(state, 0, 0u);
          mUnviewedSync.SetObject(key, inner);
        }
      }
      mUnviewedSyncUsed = true;
      globals.SetObject("Sync", mUnviewedSync);
    }
    mFrames.push_back(std::move(frame));
  }

  void CSyncRouter::LeaveView(
    moho::Sim& sim
  )
  {
    SFrame& frame = mFrames.back();
    if (frame.previousSync.IsTable()) {
      LuaPlus::LuaObject globals = sim.mLuaState->GetGlobals();
      globals.SetObject("Sync", frame.previousSync);
    }
    mFrames.pop_back();
  }

  void CSyncRouter::NoteFanOutViolation(
    const char* const name
  )
  {
    ++mFanOutViolations;
    if (std::find(mLoggedKeys.begin(), mLoggedKeys.end(), name) == mLoggedKeys.end()) {
      mLoggedKeys.emplace_back(name);
      scfa::Warnf("sync routing: a function run for each player called '%s', which isn't known to only read", name);
    }
  }

  void CSyncRouter::OnThreadForked(
    lua_State* const parent,
    lua_State* const thread
  )
  {
    if (mForkingRecallVote && lua_gettop(parent) >= 2 && lua_isnumber(parent, 2)) {
      const std::int32_t view = ViewOfArmy(static_cast<std::int32_t>(lua_tonumber(parent, 2)) - 1);
      if (view >= 0) {
        mThreadViews[thread] = view;
      }
      return;
    }
    if (
      mOwnedThreadFunctions.empty() || lua_gettop(parent) < 2 || !lua_istable(parent, 2) ||
      std::find(mOwnedThreadFunctions.begin(), mOwnedThreadFunctions.end(), lua_topointer(parent, 1)) ==
        mOwnedThreadFunctions.end()
    ) {
      return;
    }
    const int army = ArmyOfSelf(parent, 2);
    if (army <= 0) {
      return;
    }
    // An army no view is on (its player moved away, `MoveView`): what a lockstep client focused on another army
    // gets of it, nothing. Run at focus -1 into the sim's own table it would write an observer's line
    // (`lua/aibrain.lua:299`, army 1's warning of a nuclear launch) that every player would then get as well.
    const std::int32_t view = ViewOfArmy(army - 1);
    mThreadViews[thread] = view >= 0 ? view : kUnviewedThread;
  }

  bool CSyncRouter::EnterThread(
    lua_State* const thread
  )
  {
    const auto found = mThreadViews.find(thread);
    if (found == mThreadViews.end() || mSim == nullptr) {
      return false;
    }
    EnterView(*mSim, found->second);
    return true;
  }

  void CSyncRouter::LeaveThread()
  {
    LeaveView(*mSim);
  }

  void CSyncRouter::OnThreadEnded(
    lua_State* const thread
  )
  {
    mThreadViews.erase(thread);
  }

  bool CSyncRouter::Print(
    const fa::string& line
  )
  {
    if (mFrames.empty() || mFrames.back().view < 0) {
      return false;
    }
    mPlayers[static_cast<std::size_t>(mFrames.back().view)].nextPrints.emplace_back(line.c_str());
    return true;
  }

  bool CSyncRouter::WroteUnderFocus(
    const std::size_t view,
    const char* const key
  ) const
  {
    const SPlayerSync& player = mPlayers[view];
    return player.contextUsed && player.context.IsTable() &&
      !const_cast<LuaPlus::LuaObject&>(player.context)[key].IsNil();
  }

  namespace
  {
    /**
     * Issue #577: a save writes each wrapper as the function it wraps (its upvalue); a restored game wraps it again
     * when its first beat's `Sync` comes here.
     */
    bool SaveWrapperAsOriginal(
      const CClosure* const closure,
      LuaPlus::TObject& out
    )
    {
      if (closure == nullptr || closure->nupvalues < 1u) {
        return false;
      }
      for (const SSyncWriter& wrapped : kSyncWriters) {
        if (closure->f == ThunkOf(wrapped.wrap)) {
          out = closure->upvalue[0];
          return true;
        }
      }
      return false;
    }
  } // namespace

  void CSyncRouter::InstallWrappers(
    moho::Sim& sim
  )
  {
    mWrappersInstalled = true;
    gLuaSaveCClosureAs = &SaveWrapperAsOriginal;
    LuaPlus::LuaState* const luaState = sim.mLuaState;
    lua_State* const state = luaState->m_state;
    LuaPlus::LuaObject globals = luaState->GetGlobals();

    for (const SOwnedThread& owned : kOwnedThreads) {
      LuaPlus::LuaObject owner = moho::SCR_Import(luaState, owned.module);
      if (owner.IsTable()) {
        owner = owner[owned.className];
      }
      LuaPlus::LuaObject function = owner.IsTable() ? owner[owned.function] : LuaPlus::LuaObject{};
      if (function.IsFunction()) {
        mOwnedThreadFunctions.push_back(function.m_object.value.p);
      } else {
        scfa::Warnf("sync routing: no %s.%s for its thread to follow", owned.className, owned.function);
      }
    }
    // Before the wrappers go on: these two are called as they are. A session starts with every
    // client's status to send (`init`, `lua/sim/Recall.lua:32`).
    LuaPlus::LuaObject recall = moho::SCR_Import(luaState, "/lua/sim/recall.lua");
    if (recall.IsTable()) {
      mRecallCooldown = recall[kRecallCooldown];
      mRecallCannot = recall[kRecallCannot];
      for (SPlayerSync& player : mPlayers) {
        player.recallStatusTick = static_cast<std::int64_t>(sim.mCurTick) + 1;
      }
    }
    LuaPlus::LuaObject brains = globals["ArmyBrains"];
    if (brains.IsTable()) {
      for (LuaPlus::LuaTableIterator entry(brains, 1); !entry.m_isDone; entry.Next()) {
        LuaPlus::LuaObject brain = entry.GetValue();
        if (!brain.IsTable()) {
          continue;
        }
        LuaPlus::LuaObject armyField = brain["Army"];
        const std::int32_t view =
          armyField.IsNumber() ? ViewOfArmy(static_cast<std::int32_t>(armyField.GetNumber()) - 1) : -1;
        if (view < 0) {
          continue;
        }
        for (const char* const field : kOwnedThreadFields) {
          LuaPlus::LuaObject thread = brain[field];
          if (thread.Type() == LUA_TTHREAD) {
            mThreadViews[static_cast<lua_State*>(thread.m_object.value.p)] = view;
          }
        }
      }
    }

    LuaPlus::LuaObject getVersion = moho::SCR_Import(luaState, "/lua/version.lua")["GetVersion"];
    if (getVersion.IsFunction()) {
      const int top = lua_gettop(state);
      getVersion.PushStack(state);
      lua_call(state, 0, 1);
      const char* const version = lua_isstring(state, -1) ? lua_tostring(state, -1) : nullptr;
      if (version == nullptr || !ActiveSyncPolicyCovers(std::atoi(version))) {
        scfa::Warnf(
          "sync routing: the policy was validated on FAF game versions %s, not %s: keys new since then go to observers "
          "only",
          SyncPolicyGameVersionsText().c_str(),
          version != nullptr ? version : "(none)"
        );
      }
      lua_settop(state, top);
    }

    LuaPlus::LuaObject modules = globals["__modules"];
    std::vector<const SSyncWriter*> toWrap;
    for (const SSyncWriter& wrapped : kSyncWriters) {
      // `import` keeps a module under its lower-case path (`lua/system/import.lua`).
      if (!wrapped.onlyIfLoaded || (modules.IsTable() && modules[wrapped.module].IsTable())) {
        toWrap.push_back(&wrapped);
      }
    }
    for (const SSyncWriter* const entry : toWrap) {
      const SSyncWriter& wrapped = *entry;
      LuaPlus::LuaObject owner = wrapped.module != nullptr ? moho::SCR_Import(luaState, wrapped.module) : globals;
      if (wrapped.className != nullptr && owner.IsTable()) {
        owner = owner[wrapped.className];
      }
      if (!owner.IsTable()) {
        scfa::Warnf(
          "sync routing: no %s to wrap %s in",
          wrapped.className != nullptr ? wrapped.className : wrapped.module,
          wrapped.name
        );
        continue;
      }
      LuaPlus::LuaObject original = owner[wrapped.name];
      if (!original.IsFunction()) {
        scfa::Warnf("sync routing: %s is not a function here, so it isn't wrapped", wrapped.name);
        continue;
      }
      const int top = lua_gettop(state);
      original.PushStack(state);
      lua_pushcclosure(state, ThunkOf(wrapped.wrap), 1);
      LuaPlus::LuaObject thunk(luaState, -1);
      lua_settop(state, top);
      owner.SetObject(wrapped.name, thunk);
      if (wrapped.wrap == ESyncWrap::RecallResync) {
        mRecallResync = thunk;
      }

      // Classes copy their base's functions when they are made, so the classes that exist already
      // hold the original. Those made from now on copy the wrapper.
      if (wrapped.className != nullptr && modules.IsTable()) {
        for (LuaPlus::LuaTableIterator module(modules, 1); !module.m_isDone; module.Next()) {
          LuaPlus::LuaObject moduleTable = module.GetValue();
          if (!moduleTable.IsTable()) {
            continue;
          }
          for (LuaPlus::LuaTableIterator entry(moduleTable, 1); !entry.m_isDone; entry.Next()) {
            LuaPlus::LuaObject candidate = entry.GetValue();
            if (!candidate.IsTable()) {
              continue;
            }
            LuaPlus::LuaObject method = candidate[wrapped.name];
            if (method.IsFunction() && method.m_object.value.p == original.m_object.value.p) {
              candidate.SetObject(wrapped.name, thunk);
            }
          }
        }
      }
    }
  }

  bool CSyncRouter::Allied(
    const moho::Sim& sim,
    const std::size_t view,
    const std::int32_t army
  ) const
  {
    const std::int32_t focus = view < mPlayers.size() ? mPlayers[view].army : -1;
    if (army < 0 || focus < 0 || static_cast<std::size_t>(focus) >= sim.mArmiesList.size()) {
      return false;
    }
    if (focus == army) {
      return true;
    }
    const moho::CArmyImpl* const candidate = sim.mArmiesList[static_cast<std::size_t>(focus)];
    return candidate != nullptr && candidate->mVarDat.mAllies.Contains(static_cast<unsigned int>(army));
  }

  void CSyncRouter::RunRecallStatus(
    moho::Sim& sim
  )
  {
    if (!mRecallCooldown.IsFunction() || !mRecallCannot.IsFunction()) {
      return;
    }
    lua_State* const state = sim.mLuaState->m_state;
    const auto tick = static_cast<std::int64_t>(sim.mCurTick);
    for (std::size_t view = 0; view < mPlayers.size(); ++view) {
      SPlayerSync& player = mPlayers[view];
      if (player.recallStatusTick < 0 || player.recallStatusTick > tick) {
        continue;
      }
      player.recallStatusTick = -1;
      if (player.army < 0) {
        continue;
      }
      // `SyncRecallStatusThread` (`lua/sim/Recall.lua:471`): the status, and when to look again. Its
      // `WaitTicks(math.max(1, cooldown))` yields the count, which the thread step keeps as the count less one
      // (`RunThreadUserFrameStep`, then one less each tick before it runs), so the thread looks again max(1,
      // cooldown - 1) ticks later: a beat before the cooldown ends, and once more when it has.
      SViewScope scope(*this, sim, static_cast<std::int32_t>(view));
      const int top = lua_gettop(state);
      try {
        mRecallCooldown.PushStack(state);
        lua_pushnumber(state, static_cast<float>(player.army + 1));
        lua_call(state, 1, 2);
        if (lua_isnumber(state, -1)) {
          player.recallStatusTick =
            tick + std::max<std::int64_t>(1, static_cast<std::int64_t>(lua_tonumber(state, -1)) - 1);
        }
        mRecallCannot.PushStack(state);
        lua_pushvalue(state, top + 1);
        lua_call(state, 1, 0);
      } catch (const std::exception& error) {
        scfa::Warnf("sync routing: a view's recall status failed: %s", error.what());
      }
      lua_settop(state, top);
    }
  }

  void CSyncRouter::RouteReclaim(
    moho::Sim& sim,
    LuaPlus::LuaObject& key,
    LuaPlus::LuaObject& value
  )
  {
    // The map's own props label themselves when they are made, before the first beat is over.
    const bool first = sim.mCurBeat <= 1u;
    const std::uint32_t everyView = mPlayers.size() >= 32u ? 0xFFFFFFFFu : (std::uint32_t{1} << mPlayers.size()) - 1u;
    if (value.IsTable()) {
      for (LuaPlus::LuaTableIterator entry(value, 1); !entry.m_isDone; entry.Next()) {
        LuaPlus::LuaObject entryKey = entry.GetKey();
        LuaPlus::LuaObject entryValue = entry.GetValue();
        mScratch.clear();
        Encode(entryKey, mScratch);
        Encode(entryValue, mScratch);
        std::uint32_t id = 0;
        if (first || !ParseId(entryKey, id)) {
          if (ParseId(entryKey, id)) {
            mReclaimFirst.push_back(id);
          }
          for (SPlayerSync& view : mPlayers) {
            view.keyBody.insert(view.keyBody.end(), mScratch.begin(), mScratch.end());
          }
          continue;
        }
        SReclaimLabel& label = mReclaim[id];
        if (label.entry.empty() && !label.listed && label.delivered == 0u && !label.gone) {
          if (!mReclaimFirstSorted) {
            std::sort(mReclaimFirst.begin(), mReclaimFirst.end());
            mReclaimFirstSorted = true;
          }
          if (std::binary_search(mReclaimFirst.begin(), mReclaimFirst.end(), id)) {
            label.delivered = everyView;
          }
        }
        label.entry = mScratch;
        label.fresh = true;
        label.gone = !entryValue.IsTable();
        if (!label.gone) {
          LuaPlus::LuaObject position = entryValue["position"];
          if (position.IsTable()) {
            label.x = static_cast<float>(position[1].GetNumber());
            label.y = static_cast<float>(position[2].GetNumber());
            label.z = static_cast<float>(position[3].GetNumber());
          }
        }
        // A wreck that goes before a view saw it was never there for that view.
        label.pending = label.gone ? label.delivered : everyView;
        if (label.pending == 0u) {
          if (!label.listed) {
            mReclaim.erase(id);
          }
          continue;
        }
        if (!label.listed) {
          label.listed = true;
          mReclaimPending.push_back(id);
        }
      }
    }

    // What views may have now. A label still waiting is looked at every few beats: a player doesn't
    // tell a label's delay from a tenth of a second or so, and there can be many of them.
    const auto beat = static_cast<std::uint32_t>(sim.mCurBeat);
    for (std::size_t i = 0; i < mReclaimPending.size();) {
      const std::uint32_t id = mReclaimPending[i];
      SReclaimLabel& label = mReclaim[id];
      if (label.fresh || ((id + beat) & 3u) == 0u) {
        const moho::math::Vector3f position{label.x, label.y, label.z};
        for (std::size_t view = 0; view < mPlayers.size() && view < 32u; ++view) {
          const std::uint32_t bit = std::uint32_t{1} << view;
          if (
            (label.pending & bit) != 0u &&
            (ViewCanSeePoint(sim, mPlayers[view].army, position, false) ||
             ViewCanSeePoint(sim, mPlayers[view].army, position, true))
          ) {
            mPlayers[view].keyBody.insert(mPlayers[view].keyBody.end(), label.entry.begin(), label.entry.end());
            label.pending &= ~bit;
            label.delivered |= bit;
          }
        }
        label.fresh = false;
      }
      if (label.pending == 0u) {
        label.listed = false;
        if (label.gone) {
          mReclaim.erase(id);
        } else {
          label.entry.clear();
          label.entry.shrink_to_fit();
        }
        mReclaimPending[i] = mReclaimPending.back();
        mReclaimPending.pop_back();
        continue;
      }
      ++i;
    }
    CloseKey(key, "Reclaim");
  }

  void CSyncRouter::CloseKey(
    LuaPlus::LuaObject& key,
    const std::string_view name
  )
  {
    // One key's entries, routed one by one, with what the view's own table holds under that key.
    mScratch.clear();
    Encode(key, mScratch);
    for (SPlayerSync& view : mPlayers) {
      view.body.insert(view.body.end(), mScratch.begin(), mScratch.end());
      view.body.push_back(kTagTableBegin);
      view.body.insert(view.body.end(), view.keyBody.begin(), view.keyBody.end());
      if (view.contextUsed) {
        LuaPlus::LuaObject own = view.context[std::string(name).c_str()];
        if (own.IsTable()) {
          for (LuaPlus::LuaTableIterator entry(own, 1); !entry.m_isDone; entry.Next()) {
            LuaPlus::LuaObject entryKey = entry.GetKey();
            LuaPlus::LuaObject entryValue = entry.GetValue();
            Encode(entryKey, view.body);
            Encode(entryValue, view.body);
          }
        }
      }
      view.body.push_back(kTagTableEnd);
      view.keyBody.clear();
    }
  }

  void CSyncRouter::RouteById(
    moho::Sim& sim,
    LuaPlus::LuaObject& key,
    const std::string_view name,
    LuaPlus::LuaObject& value,
    const ESyncRoute route
  )
  {
    const auto ownerEntry = [this](const std::uint32_t id) {
      return std::lower_bound(
        mOwners.begin(),
        mOwners.end(),
        id,
        [](const std::pair<std::uint32_t, std::int32_t>& entry, const std::uint32_t wanted) {
        return entry.first < wanted;
      }
      );
    };
    for (LuaPlus::LuaTableIterator entry(value, 1); !entry.m_isDone; entry.Next()) {
      LuaPlus::LuaObject entryKey = entry.GetKey();
      LuaPlus::LuaObject entryValue = entry.GetValue();
      std::uint32_t id = 0;
      if (!ParseId(entryKey, id)) {
        // Not a unit's: `Sync.UnitData.Chat` (`lua/SimUtils.lua:1455`) is every player's.
        mScratch.clear();
        Encode(entryKey, mScratch);
        Encode(entryValue, mScratch);
        for (SPlayerSync& view : mPlayers) {
          view.keyBody.insert(view.keyBody.end(), mScratch.begin(), mScratch.end());
        }
        continue;
      }
      const moho::Entity* const entity = sim.mEntityDB != nullptr ? sim.mEntityDB->FindEntityById(id) : nullptr;
      // A dead unit's id still says whose it was. A lockstep client gets every unit's death (`false`
      // here, `lua/sim/Unit.lua:2167-2173`) whether it ever saw the unit or not; a player has nothing
      // under another army's id to clear, so that stays with the owner.
      std::int32_t owner = entity != nullptr                              ? entity->GetArmyIndex()
        : moho::ClassifyEntityIdFamily(id) == moho::EEntityIdFamily::Unit ? moho::ExtractEntityIdSourceIndex(id)
                                                                          : -1;
      if (route == ESyncRoute::EntityOwner) {
        const auto found = ownerEntry(id);
        if (found != mOwners.end() && found->first == id) {
          found->second = owner;
        } else {
          mOwners.insert(found, {id, owner});
        }
      } else if (route == ESyncRoute::ReleasedIds) {
        const auto found = ownerEntry(id);
        if (found != mOwners.end() && found->first == id) {
          owner = found->second;
          mOwners.erase(found);
        }
      }

      mScratch.clear();
      Encode(entryValue, mScratch);
      for (std::size_t index = 0; index < mPlayers.size(); ++index) {
        // Focus -1 (a player view after it left every army, plan WP13.6) gets every entity's, as the sim writes them
        // for an observer (`Unit.lua:101` "Let observers get unit data", `SimSync.lua:107` `me == -1`).
        const bool wanted = mPlayers[index].army < 0 ||
          (route == ESyncRoute::EntityAllies ? Allied(sim, index, owner)
                                             : (owner < 0 || mPlayers[index].army == owner));
        if (!wanted) {
          continue;
        }
        std::vector<std::uint8_t>& out = mPlayers[index].keyBody;
        const std::uint32_t viewId = mTranslate ? mTranslate(index, id) : id;
        if (viewId == id) {
          Encode(entryKey, out);
        } else if (entryKey.IsNumber()) {
          AppendNumber(out, static_cast<float>(viewId));
        } else {
          char text[16];
          const int length = std::snprintf(text, sizeof(text), "%u", viewId);
          AppendString(out, std::string_view(text, static_cast<std::size_t>(length)));
        }
        out.insert(out.end(), mScratch.begin(), mScratch.end());
      }
    }
    CloseKey(key, name);
  }

  void CSyncRouter::RouteScore(
    moho::Sim& sim,
    LuaPlus::LuaObject& key,
    LuaPlus::LuaObject& value
  )
  {
    LuaPlus::LuaObject options = sim.mLuaState->GetGlobals()["ScenarioInfo"];
    if (options.IsTable()) {
      options = options["Options"];
    }
    LuaPlus::LuaObject scoreOption = options.IsTable() ? options["Score"] : LuaPlus::LuaObject{};
    const bool hidden = !scoreOption.IsString() || std::strcmp(scoreOption.GetString(), "no") == 0;
    LuaPlus::LuaObject brains = sim.mLuaState->GetGlobals()["ArmyBrains"];

    for (LuaPlus::LuaTableIterator entry(value, 1); !entry.m_isDone; entry.Next()) {
      LuaPlus::LuaObject entryKey = entry.GetKey();
      LuaPlus::LuaObject entryValue = entry.GetValue();
      if (!entryKey.IsNumber() || !entryValue.IsTable()) {
        mScratch.clear();
        Encode(entryKey, mScratch);
        Encode(entryValue, mScratch);
        for (SPlayerSync& view : mPlayers) {
          view.keyBody.insert(view.keyBody.end(), mScratch.begin(), mScratch.end());
        }
        continue;
      }
      const auto army = static_cast<std::int32_t>(entryKey.GetNumber()) - 1;
      LuaPlus::LuaObject general = entryValue["general"];
      LuaPlus::LuaObject score = general.IsTable() ? general["score"] : LuaPlus::LuaObject{};
      const float scoreValue = !hidden && score.IsNumber() ? static_cast<float>(score.GetNumber()) : -1.0f;

      // `lua/sim/score.lua:292-308`: the short form. `brain:IsDefeated()` is the army out of the game,
      // which the score's own `Defeated` can show a beat ahead of.
      const moho::CArmyImpl* const scoreArmy = army >= 0 && static_cast<std::size_t>(army) < sim.mArmiesList.size()
        ? sim.mArmiesList[static_cast<std::size_t>(army)]
        : nullptr;
      LuaPlus::LuaObject defeated = entryValue["Defeated"];
      LuaPlus::LuaObject status = brains.IsTable() ? brains[static_cast<int32_t>(army + 1)] : LuaPlus::LuaObject{};
      status = status.IsTable() ? status["Status"] : LuaPlus::LuaObject{};
      const bool isDefeated = !defeated.IsNil() || (scoreArmy != nullptr && scoreArmy->mVarDat.mIsOutOfGame != 0u) ||
        (status.IsString() &&
         (std::strcmp(status.GetString(), "Defeat") == 0 || std::strcmp(status.GetString(), "Recalled") == 0));
      std::vector<std::uint8_t> shortForm;
      if (isDefeated) {
        AppendString(shortForm, "Defeated");
        shortForm.push_back(3u); // boolean
        shortForm.push_back(1u);
      }
      AppendString(shortForm, "general");
      shortForm.push_back(kTagTableBegin);
      AppendString(shortForm, "score");
      AppendNumber(shortForm, scoreValue);
      shortForm.push_back(kTagTableEnd);

      // The whole form; with score hidden its `general.score` is -1 as well.
      mScratch.clear();
      if (!hidden) {
        Encode(entryValue, mScratch);
      } else {
        mScratch.push_back(kTagTableBegin);
        for (LuaPlus::LuaTableIterator field(entryValue, 1); !field.m_isDone; field.Next()) {
          LuaPlus::LuaObject fieldKey = field.GetKey();
          LuaPlus::LuaObject fieldValue = field.GetValue();
          Encode(fieldKey, mScratch);
          if (!fieldKey.IsString() || std::strcmp(fieldKey.GetString(), "general") != 0 || !fieldValue.IsTable()) {
            Encode(fieldValue, mScratch);
            continue;
          }
          mScratch.push_back(kTagTableBegin);
          for (LuaPlus::LuaTableIterator inner(fieldValue, 1); !inner.m_isDone; inner.Next()) {
            LuaPlus::LuaObject innerKey = inner.GetKey();
            LuaPlus::LuaObject innerValue = inner.GetValue();
            if (innerKey.IsString() && std::strcmp(innerKey.GetString(), "score") == 0) {
              continue;
            }
            Encode(innerKey, mScratch);
            Encode(innerValue, mScratch);
          }
          AppendString(mScratch, "score");
          AppendNumber(mScratch, -1.0f);
          mScratch.push_back(kTagTableEnd);
        }
        mScratch.push_back(kTagTableEnd);
      }
      std::vector<std::uint8_t> whole; // with score hidden: the entry as the sim has it (else `mScratch` is that)
      for (std::size_t index = 0; index < mPlayers.size(); ++index) {
        std::vector<std::uint8_t>& out = mPlayers[index].keyBody;
        Encode(entryKey, out);
        if (mPlayers[index].army < 0) {
          // `score.lua:290-291`: focus -1 gets `ArmyScore` whole, defeated armies and a hidden score too. A player view
          // is there after it left every army (plan WP13.6, `MoveView(view, -1)`), when its `Sync` is focus -1's.
          if (!hidden) {
            out.insert(out.end(), mScratch.begin(), mScratch.end());
          } else {
            if (whole.empty()) {
              Encode(entryValue, whole);
            }
            out.insert(out.end(), whole.begin(), whole.end());
          }
        } else if (!isDefeated && Allied(sim, index, army)) {
          out.insert(out.end(), mScratch.begin(), mScratch.end());
        } else {
          out.push_back(kTagTableBegin);
          out.insert(out.end(), shortForm.begin(), shortForm.end());
          out.push_back(kTagTableEnd);
        }
      }
    }
    CloseKey(key, "Score");
  }

  void CSyncRouter::RouteNukes(
    moho::Sim& sim,
    LuaPlus::LuaObject& key,
    LuaPlus::LuaObject& value
  )
  {
    // `lua/sim/weapons/DefaultProjectileWeapon.lua:1078-1089`: `army` is 0-based, and an enemy gets
    // no location.
    for (LuaPlus::LuaTableIterator entry(value, 1); !entry.m_isDone; entry.Next()) {
      LuaPlus::LuaObject entryKey = entry.GetKey();
      LuaPlus::LuaObject entryValue = entry.GetValue();
      if (!entryValue.IsTable()) {
        continue;
      }
      LuaPlus::LuaObject army = entryValue["army"];
      const std::int32_t launcher = army.IsNumber() ? static_cast<std::int32_t>(army.GetNumber()) : -1;
      mScratch.clear();
      Encode(entryValue, mScratch);
      for (std::size_t index = 0; index < mPlayers.size(); ++index) {
        std::vector<std::uint8_t>& out = mPlayers[index].keyBody;
        Encode(entryKey, out);
        // `DefaultProjectileWeapon.lua:1107` `isObsOrAlly`: focus -1 gets the launch with its target, as an ally does.
        if (mPlayers[index].army < 0 || Allied(sim, index, launcher)) {
          out.insert(out.end(), mScratch.begin(), mScratch.end());
        } else {
          out.push_back(kTagTableBegin);
          AppendString(out, "army");
          AppendNumber(out, static_cast<float>(launcher));
          out.push_back(kTagTableEnd);
        }
      }
    }
    CloseKey(key, "NukeLaunchData");
  }

  void CSyncRouter::RouteChat(
    moho::Sim& sim,
    LuaPlus::LuaObject& key,
    LuaPlus::LuaObject& value
  )
  {
    // Game version 3840's `lua/ChatUtils.lua` `RelayChatMessage` writes a message only on a client whose focus
    // `IsLocalRecipient` lets it through. Here it runs once at focus -1, where every message passes, also for a
    // player's own `SendChatMessage` callback (`SimOwnThunk`), so each view gets what its focus would
    // (`ChatReachesFocus`). The list is numbered again per view: the UI walks it (`ChatController.OnSyncChatMessages`),
    // and a dropped entry must leave no hole.
    const std::string_view name = "ChatMessages";
    mScratch.clear();
    Encode(key, mScratch);
    for (std::size_t index = 0; index < mPlayers.size(); ++index) {
      SPlayerSync& view = mPlayers[index];
      const std::int32_t focus = view.army; // 0-based, -1 an observer
      view.body.insert(view.body.end(), mScratch.begin(), mScratch.end());
      view.body.push_back(kTagTableBegin);
      int next = 1;
      for (LuaPlus::LuaTableIterator entry(value, 1); !entry.m_isDone; entry.Next()) {
        LuaPlus::LuaObject message = entry.GetValue();
        bool wanted = focus < 0;
        if (!wanted && message.IsTable()) {
          LuaPlus::LuaObject fromField = message["From"];
          LuaPlus::LuaObject toField = message["to"];
          const std::int32_t from = fromField.IsNumber() ? static_cast<std::int32_t>(fromField.GetNumber()) - 1 : -1;
          EChatTo to = EChatTo::Other;
          std::int32_t toArmy = -1;
          if (toField.IsString()) {
            to = ChatToOfText(toField.GetString());
          } else if (toField.IsNumber()) {
            to = EChatTo::Army;
            toArmy = static_cast<std::int32_t>(toField.GetNumber()) - 1;
          }
          wanted =
            ChatReachesFocus(focus, from, to, toArmy, to == EChatTo::Allies && from >= 0 && Allied(sim, index, from));
        }
        if (wanted) {
          AppendNumber(view.body, static_cast<float>(next++));
          Encode(message, view.body);
        }
      }
      if (view.contextUsed) {
        LuaPlus::LuaObject own = view.context[std::string(name).c_str()];
        if (own.IsTable()) {
          for (LuaPlus::LuaTableIterator entry(own, 1); !entry.m_isDone; entry.Next()) {
            LuaPlus::LuaObject message = entry.GetValue();
            AppendNumber(view.body, static_cast<float>(next++));
            Encode(message, view.body);
          }
        }
      }
      view.body.push_back(kTagTableEnd);
    }
  }

  void CSyncRouter::RouteScoreAccum(
    LuaPlus::LuaObject& key,
    LuaPlus::LuaObject& value
  )
  {
    mScratch.clear();
    for (LuaPlus::LuaTableIterator entry(value, 1); !entry.m_isDone; entry.Next()) {
      LuaPlus::LuaObject entryKey = entry.GetKey();
      if (entryKey.IsString() && std::strcmp(entryKey.GetString(), "focusArmyIndex") == 0) {
        continue;
      }
      LuaPlus::LuaObject entryValue = entry.GetValue();
      Encode(entryKey, mScratch);
      Encode(entryValue, mScratch);
    }
    for (std::size_t index = 0; index < mPlayers.size(); ++index) {
      std::vector<std::uint8_t>& out = mPlayers[index].keyBody;
      out.insert(out.end(), mScratch.begin(), mScratch.end());
      AppendString(out, "focusArmyIndex");
      AppendNumber(out, static_cast<float>(mPlayers[index].army < 0 ? -1 : mPlayers[index].army + 1));
    }
    CloseKey(key, "ScoreAccum");
  }

  void CSyncRouter::RouteArmyEntries(
    LuaPlus::LuaObject& key,
    const std::string_view name,
    LuaPlus::LuaObject& value
  )
  {
    // `Unit:SendNotifyMessage` (`lua/sim/Unit.lua:4976`) writes its message only where the focus is -1 or the unit's
    // own army, with `army = self.Army`. During play it runs under each view of that army (`OwnerThunk`); a unit made
    // before the first beat's sync wrote it here at focus -1, before the wrappers were on. Each entry goes to the
    // views of the army it names and to observers, after the view's own entries' table, numbered on as one list; a
    // view with no entry gets no key, as a lockstep client of another army writes none.
    const std::string nameText(name);
    mScratch.clear();
    Encode(key, mScratch);
    for (SPlayerSync& view : mPlayers) {
      LuaPlus::LuaObject own = view.contextUsed ? view.context[nameText.c_str()] : LuaPlus::LuaObject{};
      const std::size_t start = view.body.size();
      view.body.insert(view.body.end(), mScratch.begin(), mScratch.end());
      view.body.push_back(kTagTableBegin);
      int next = 1;
      for (LuaPlus::LuaObject* const part : {&value, &own}) {
        if (!part->IsTable()) {
          continue;
        }
        const bool shared = part == &value;
        for (LuaPlus::LuaTableIterator entry(*part, 1); !entry.m_isDone; entry.Next()) {
          LuaPlus::LuaObject entryValue = entry.GetValue();
          if (shared && view.army >= 0) {
            LuaPlus::LuaObject army = entryValue.IsTable() ? entryValue["army"] : LuaPlus::LuaObject{};
            if (!army.IsNumber() || static_cast<std::int32_t>(army.GetNumber()) != view.army + 1) {
              continue;
            }
          }
          AppendNumber(view.body, static_cast<float>(next++));
          Encode(entryValue, view.body);
        }
      }
      if (next == 1) {
        view.body.resize(start);
        continue;
      }
      view.body.push_back(kTagTableEnd);
    }
  }

  void CSyncRouter::RouteKey(
    moho::Sim& sim,
    LuaPlus::LuaObject& key,
    const std::string_view name,
    LuaPlus::LuaObject& value
  )
  {
    bool known = false;
    const ESyncRoute route = RouteOfSyncKey(name, known);
    if (!known) {
      ++mUnknownKeyWrites;
      if (std::find(mLoggedKeys.begin(), mLoggedKeys.end(), name) == mLoggedKeys.end()) {
        mLoggedKeys.emplace_back(name);
        scfa::Warnf("sync routing: Sync key '%s' has no route: observers only", mLoggedKeys.back().c_str());
      }
    }
    if (value.IsTable()) {
      switch (route) {
      case ESyncRoute::EntityOwner:
      case ESyncRoute::EntityAllies:
      case ESyncRoute::ReleasedIds:
        RouteById(sim, key, name, value, route);
        return;
      case ESyncRoute::Score:
        RouteScore(sim, key, value);
        return;
      case ESyncRoute::Reclaim:
        RouteReclaim(sim, key, value);
        return;
      case ESyncRoute::NukeLaunch:
        RouteNukes(sim, key, value);
        return;
      case ESyncRoute::Chat:
        RouteChat(sim, key, value);
        return;
      case ESyncRoute::ArmyEntries:
        RouteArmyEntries(key, name, value);
        return;
      case ESyncRoute::ScoreAccum:
        RouteScoreAccum(key, value);
        return;
      default:
        break;
      }
    }
    if (route == ESyncRoute::Observers) {
      return;
    }
    mScratch.clear();
    Encode(key, mScratch);
    const std::size_t keySize = mScratch.size();
    Encode(value, mScratch);
    const std::string nameText(name);
    for (SPlayerSync& view : mPlayers) {
      LuaPlus::LuaObject own = view.contextUsed ? view.context[nameText.c_str()] : LuaPlus::LuaObject{};
      if (!own.IsTable() || !value.IsTable()) {
        view.body.insert(view.body.end(), mScratch.begin(), mScratch.end());
        continue;
      }
      // The view's own table has this key too: one table with both, its list entries numbered on.
      view.body.insert(view.body.end(), mScratch.begin(), mScratch.begin() + static_cast<std::ptrdiff_t>(keySize));
      view.body.push_back(kTagTableBegin);
      int next = 1;
      for (LuaPlus::LuaObject* const part : {&value, &own}) {
        for (LuaPlus::LuaTableIterator entry(*part, 1); !entry.m_isDone; entry.Next()) {
          LuaPlus::LuaObject entryKey = entry.GetKey();
          LuaPlus::LuaObject entryValue = entry.GetValue();
          if (entryKey.IsNumber()) {
            AppendNumber(view.body, static_cast<float>(next++));
          } else {
            Encode(entryKey, view.body);
          }
          Encode(entryValue, view.body);
        }
      }
      view.body.push_back(kTagTableEnd);
    }
  }

  void CSyncRouter::OnSyncTable(
    moho::Sim& sim,
    LuaPlus::LuaObject& syncTable,
    const moho::SSyncData& packet
  )
  {
    mSim = &sim;
    if (!mWrappersInstalled) {
      InstallWrappers(sim);
    }
    FollowCommandSources(sim);
    if (!mMoves.empty() || !mResyncs.empty()) {
      ApplyMovesAndResyncs(sim);
    }
    RunRecallStatus(sim);
    // Issue #538: the game ends in this beat's `Sync`, written as the sim's own end writes it (`ArmyBrain`'s
    // `table.insert(Sync.GameResult, {index, result})`, then `Sync.GameEnded`), before the table is routed and
    // serialised, so the players and the server's own reading of the beat both see it.
    if (mGameEndAsked && syncTable.IsTable()) {
      mGameEndAsked = false;
      LuaPlus::LuaObject results = syncTable["GameResult"];
      if (!results.IsTable()) {
        results.AssignNewTable(sim.mLuaState, static_cast<std::int32_t>(mGameEndResults.size()), 0u);
        syncTable.SetObject("GameResult", results);
      }
      std::int32_t next = results.GetCount() + 1;
      for (const auto& [army, result] : mGameEndResults) {
        LuaPlus::LuaObject entry(sim.mLuaState);
        entry.AssignNewTable(sim.mLuaState, 2, 0u);
        entry.SetInteger(1, army);
        entry.SetString(2, result.c_str());
        results.SetObject(next++, entry);
      }
      syncTable.SetBoolean("GameEnded", true);
      // The score screen's history, as the sim's end sends it to everyone.
      for (std::size_t view = 0; view < mPlayers.size(); ++view) {
        if (std::find(mScoreHistories.begin(), mScoreHistories.end(), view) == mScoreHistories.end()) {
          mScoreHistories.push_back(view);
        }
      }
      scfa::Logf("sync routing: the server ends the game in this beat's Sync (%zu results)", mGameEndResults.size());
      mGameEndResults.clear();
    }
    for (SPlayerSync& view : mPlayers) {
      view.body.clear();
      view.keyBody.clear();
    }
    if (syncTable.IsTable()) {
      for (LuaPlus::LuaTableIterator entry(syncTable, 1); !entry.m_isDone; entry.Next()) {
        LuaPlus::LuaObject key = entry.GetKey();
        LuaPlus::LuaObject value = entry.GetValue();
        if (key.IsString()) {
          RouteKey(sim, key, key.GetString(), value);
        }
      }
    }

    // Issue #190: the score history for the views owed it (`SendScoreHistory`), unless the beat's table sends it to
    // everyone. `import` keeps the module under its lower-case path (`lua/system/import.lua`).
    LuaPlus::LuaObject scoreData;
    if (!mScoreHistories.empty() && !(syncTable.IsTable() && !syncTable["ScoreAccum"].IsNil())) {
      LuaPlus::LuaObject modules = sim.mLuaState->GetGlobals()["__modules"];
      if (modules.IsTable() && modules["/lua/sim/score.lua"].IsTable()) {
        scoreData = modules["/lua/sim/score.lua"]["scoreData"];
      }
      if (!scoreData.IsTable()) {
        scfa::Warnf("sync routing: the game has no score history (/lua/sim/score.lua scoreData) to send");
      }
    }
    for (const std::size_t index : mScoreHistories) {
      if (index >= mPlayers.size() || !scoreData.IsTable()) {
        continue;
      }
      std::vector<std::uint8_t>& out = mPlayers[index].body;
      AppendString(out, "ScoreAccum");
      out.push_back(kTagTableBegin);
      for (LuaPlus::LuaTableIterator entry(scoreData, 1); !entry.m_isDone; entry.Next()) {
        LuaPlus::LuaObject entryKey = entry.GetKey();
        if (entryKey.IsString() && std::strcmp(entryKey.GetString(), "focusArmyIndex") == 0) {
          continue;
        }
        LuaPlus::LuaObject entryValue = entry.GetValue();
        Encode(entryKey, out);
        Encode(entryValue, out);
      }
      AppendString(out, "focusArmyIndex");
      AppendNumber(out, static_cast<float>(mPlayers[index].army < 0 ? -1 : mPlayers[index].army + 1));
      out.push_back(kTagTableEnd);
    }
    mScoreHistories.clear();

    // What only a view's own table holds, and the beat's table of each view.
    for (SPlayerSync& view : mPlayers) {
      if (view.contextUsed) {
        for (LuaPlus::LuaTableIterator entry(view.context, 1); !entry.m_isDone; entry.Next()) {
          LuaPlus::LuaObject key = entry.GetKey();
          LuaPlus::LuaObject value = entry.GetValue();
          if (!key.IsString()) {
            continue;
          }
          // A key the sim's own table has too came with `RouteKey`, unless that key stops there: a
          // key for observers, which this view's own table may still have an entry of for it.
          bool known = false;
          if (
            syncTable.IsTable() && !syncTable[key.GetString()].IsNil() &&
            RouteOfSyncKey(key.GetString(), known) != ESyncRoute::Observers
          ) {
            continue;
          }
          Encode(key, view.body);
          Encode(value, view.body);
        }
      }
      view.payload.clear();
      view.payload.reserve(view.body.size() + 2u);
      view.payload.push_back(kTagTableBegin);
      view.payload.insert(view.payload.end(), view.body.begin(), view.body.end());
      view.payload.push_back(kTagTableEnd);
    }

    if (!mDumpPrefix.empty()) {
      for (std::size_t index = 0; index < mPlayers.size(); ++index) {
        const std::string path = mDumpPrefix + "_" + std::to_string(index) + ".bin";
        std::FILE* const file = std::fopen(path.c_str(), packet.mCurBeat <= 0 ? "wb" : "ab");
        if (file != nullptr) {
          const std::vector<std::uint8_t>& payload = mPlayers[index].payload;
          const std::uint32_t head[2] = {
            static_cast<std::uint32_t>(packet.mCurBeat), static_cast<std::uint32_t>(payload.size())
          };
          std::fwrite(head, sizeof(head), 1u, file);
          std::fwrite(payload.data(), 1u, payload.size(), file);
          std::fclose(file);
        }
      }
    }

    // Print lines written with no focus reach every player, as they do every lockstep client, after
    // those written under the player's focus.
    for (SPlayerSync& view : mPlayers) {
      view.prints.swap(view.nextPrints);
      view.nextPrints.clear();
      for (const fa::string& line : packet.mPrintField) {
        view.prints.emplace_back(line.c_str());
      }
    }

    // The beat's payloads and print lines are all there (a server sends them now, plan WP11 `LuaSync`).
    if (mPayloadAudit) {
      mPayloadAudit(sim);
    }
    if (mPayloadObserver) {
      mPayloadObserver(sim);
    }

    // The views' own tables are emptied as `Sync` is, by the game's own function.
    LuaPlus::LuaObject globals = sim.mLuaState->GetGlobals();
    bool swapped = false;
    LuaPlus::LuaObject canonical;
    for (SPlayerSync& view : mPlayers) {
      if (view.contextUsed) {
        if (!swapped) {
          canonical = globals["Sync"];
          swapped = true;
        }
        globals.SetObject("Sync", view.context);
        (void)moho::SCR_LuaDoString("ResetSyncTable()", sim.mLuaState);
        view.contextUsed = false;
      }
    }
    if (mUnviewedSyncUsed) {
      if (!swapped) {
        canonical = globals["Sync"];
        swapped = true;
      }
      globals.SetObject("Sync", mUnviewedSync);
      (void)moho::SCR_LuaDoString("ResetSyncTable()", sim.mLuaState);
      mUnviewedSyncUsed = false;
    }
    if (swapped) {
      globals.SetObject("Sync", canonical);
    }
  }
} // namespace scfa::remote

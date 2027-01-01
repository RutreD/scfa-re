// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <atomic>
#include <expected>
#include <initializer_list>
#include <string>
#include <string_view>

#include "lua/LuaObject.h"

namespace moho
{
  class CWldMap;
  class CWldSessionLoaderImpl;
  class RRuleGameRules;
  class STIMap;
  struct SSyncData;
  struct SWldGameData;
  struct SWldSessionInfo;
} // namespace moho

// Added in our engine implementation, server mode: the world session's loading steps that the sim
// needs, for what runs a sim with no world session: headless, and the dedicated server (plan
// WP1.2).

namespace scfa::headless
{
  /**
   * `WLD_DoPreload`, `WLD_DoLoading`: the session loader builds rules, session Lua state and map on
   * its worker thread. The error if the map doesn't load. `loader`: one of the caller's own instead of the game's (the
   * game's sim-speed probe, which runs while the lobby uses the game's); `stop`: when it reads true, the wait ends with
   * an error.
   */
  [[nodiscard]] std::expected<void, std::string> LoadSessionScenario(
    moho::SWldSessionInfo& sessionInfo,
    moho::SWldGameData& gameData,
    moho::CWldSessionLoaderImpl* loader = nullptr,
    const std::atomic<bool>* stop = nullptr
  );

  /**
   * The launch info, completed as `WLD_DoLoading` completes it from the world session. Returns the
   * map it now holds.
   */
  moho::STIMap* CompleteSessionLaunchInfo(
    moho::SWldSessionInfo& sessionInfo,
    moho::RRuleGameRules& rules,
    moho::CWldMap& map,
    LuaPlus::LuaState& sessionState
  );

  /**
   * Whether a packet's encoded `Sync` holds `text`. Leaves the packet's stream at its start.
   */
  [[nodiscard]] bool SyncBytesContain(moho::SSyncData& packet, std::string_view text);

  /**
   * Decodes a packet's `Sync` into `sync` if its bytes hold one of `names`, as most beats need no decoding.
   */
  [[nodiscard]] bool ReadSyncNaming(
    moho::SSyncData& packet,
    LuaPlus::LuaState* state,
    std::initializer_list<std::string_view> names,
    LuaPlus::LuaObject& sync
  );

} // namespace scfa::headless

// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (in-game launcher, WP5b): what the lobby screen does with a player besides reading
// their link (ScfaNet_Links, moho/app/NetDetailsLua.cpp): asking for a reconnect, and the colour of their name.

#include <charconv>
#include <cstdint>
#include <cstdlib>
#include <string>

#include "lua/LuaObject.h"
#include "moho/lua/CScrLuaBinder.h"
#include "moho/lua/CScrLuaInitForm.h"
#include "moho/net/MatchLobbyPeerFeatures.h"
#include "moho/net/NetlinkPeers.h"

namespace
{
  int ReconnectPeerBody(
    lua_State* const L
  )
  {
    // Keep the ID as text all the way back from ScfaNet_Links. Lua numbers can round it to another peer.
    bool requested = false;
    if (lua_type(L, 1) == LUA_TSTRING) {
      const char* const first = lua_tostring(L, 1);
      const char* const last = first + lua_strlen(L, 1);
      std::int64_t id = 0;
      const auto [end, ec] = std::from_chars(first, last, id);
      requested = ec == std::errc{} && end == last && id > 0 && moho::NETLINK_ReconnectPeer(id);
    }
    lua_pushboolean(L, requested ? 1 : 0);
    return 1;
  }

  /**
   * string|nil ScfaNet_PeerStyle(id): the lobby player's own name colour (rrggbb), when they have a proven one.
   */
  int PeerStyleBody(
    lua_State* const L
  )
  {
    const char* const id = lua_isstring(L, 1) ? lua_tostring(L, 1) : nullptr;
    const std::string style =
      id != nullptr ? moho::CMatchLobbyPeerFeatures::CurrentStyleOf(std::atoi(id)) : std::string{};
    if (style.empty()) {
      lua_pushnil(L);
    } else {
      lua_pushstring(L, style.c_str());
    }
    return 1;
  }

  template <int (*Body)(lua_State*)>
  int Binding(
    lua_State* const luaContext
  )
  {
    LuaPlus::LuaState* const state = moho::SCR_ResolveBindingState(luaContext);
    return state != nullptr && state->m_state != nullptr ? Body(state->m_state) : 0;
  }

  void RegisterNetLinksBindings()
  {
    static moho::CScrLuaBinder reconnectPeer(
      moho::SCR_UserLuaInitSet(),
      "ScfaNet_ReconnectPeer",
      &Binding<&ReconnectPeerBody>,
      nullptr,
      "<global>",
      "bool ScfaNet_ReconnectPeer(id) - request a reconnect for one native link using its text ID from ScfaNet_Links."
    );
    static moho::CScrLuaBinder peerStyle(
      moho::SCR_UserLuaInitSet(),
      "ScfaNet_PeerStyle",
      &Binding<&PeerStyleBody>,
      nullptr,
      "<global>",
      "string ScfaNet_PeerStyle(id) - a lobby player's own name colour (rrggbb), or nil."
    );
  }

  struct NetLinksLuaFuncDefBootstrap
  {
    NetLinksLuaFuncDefBootstrap()
    {
      RegisterNetLinksBindings();
    }
  };

  NetLinksLuaFuncDefBootstrap gNetLinksLuaFuncDefBootstrap;
} // namespace

// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (Remastered UI look, Connectivity window): the UI Lua's view of how this game's
// players are linked: whether the game runs on a server or between the players, whether this game runs its peer
// links itself or a launcher's ICE adapter does, each link's numbers as the F11 network panel shows them, and which
// players announced links of their own (EPeerFeature::NativeLinks).

#include <algorithm>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>

#include "lua/LuaObject.h"
#include "moho/app/NetworkPanel.h"
#include "moho/console/CConCommand.h"
#include "moho/lua/CScrLuaBinder.h"
#include "moho/lua/CScrLuaInitForm.h"
#include "moho/net/CClientManagerImpl.h"
#include "moho/net/IClient.h"
#include "moho/net/NetlinkPeers.h"
#include "moho/net/PeerFeatures.h"
#include "moho/sim/CWldSession.h"
#include "moho/sim/ISTIDriver.h"
#include "moho/sim/SimDriver.h"
#include "remote/client/ServerConnect.h"
#include "remote/client/ServerLaneMeter.h"

namespace
{
  void SetString(
    lua_State* const L,
    const char* const key,
    const std::string& value
  )
  {
    lua_pushstring(L, key);
    lua_pushstring(L, value.c_str());
    lua_settable(L, -3);
  }

  void SetNumber(
    lua_State* const L,
    const char* const key,
    const double value
  )
  {
    lua_pushstring(L, key);
    lua_pushnumber(L, static_cast<lua_Number>(value));
    lua_settable(L, -3);
  }

  void SetBoolean(
    lua_State* const L,
    const char* const key,
    const bool value
  )
  {
    lua_pushstring(L, key);
    lua_pushboolean(L, value ? 1 : 0);
    lua_settable(L, -3);
  }

  /**
   * The lane a link's game traffic takes, as the F11 panel names it.
   */
  const char* LaneName(
    const moho::SNetlinkPeerInfo& p
  )
  {
    if (p.gameChannel) {
      return p.gameChannelEncrypted ? "encrypted" : "plain";
    }
    if (p.onLane) {
      return p.laneEncrypted ? "encrypted" : "plain";
    }
    return "off";
  }

  /**
   * table = ScfaNet_Links(): { mode = 'server'|'peer', links = 'native'|'adapter'|'none', steam, peers = { {id, login,
   * state, connected, path, localType, remoteType, rtt, lane, sent, resends, copies, received, lost, loss}, ... },
   * announced = { [client] = bool }, native = { [client] = bool } } (clients 1-based, as GetSessionClients).
   */
  int LinksBody(
    lua_State* const L
  )
  {
    const moho::SNetlinkSnapshot view = moho::NETLINK_GetSnapshot();
    const bool server = scfa::remote::client::CServerLaneMeter::Get().Snapshot().active;
    lua_newtable(L);
    SetString(L, "mode", server ? "server" : "peer");
    SetString(L, "links", view.adapterLinks ? "adapter" : view.mode.empty() ? "none" : "native");
    SetBoolean(L, "steam", view.steamGame);

    lua_pushstring(L, "peers");
    lua_newtable(L);
    int row = 1;
    for (const moho::SNetlinkPeerInfo& p : view.peers) {
      lua_pushnumber(L, static_cast<lua_Number>(row++));
      lua_newtable(L);
      SetString(L, "id", std::to_string(p.id));
      SetString(L, "login", p.login);
      SetString(L, "state", p.state);
      SetBoolean(L, "connected", p.connected);
      const bool relayed = p.Relayed();
      SetString(
        L,
        "path",
        p.onSteam                               ? "steam"
          : !p.connected || p.localType.empty() ? ""
          : relayed                             ? "relayed"
                                                : "direct"
      );
      SetString(L, "pathText", moho::NETPANEL_PathText(p));
      SetNumber(L, "rtt", p.rttMs);
      SetString(L, "lane", LaneName(p));
      SetNumber(L, "sent", static_cast<double>(p.sent));
      SetNumber(L, "resends", static_cast<double>(p.resends));
      SetNumber(L, "copies", static_cast<double>(p.copies));
      SetNumber(L, "received", static_cast<double>(p.received));
      SetNumber(L, "lost", static_cast<double>(p.lost));
      SetNumber(L, "loss", p.received > 0 ? p.lossPercent : -1.0);
      lua_settable(L, -3);
    }
    lua_settable(L, -3);

    lua_pushstring(L, "announced");
    lua_newtable(L);
    lua_pushstring(L, "native");
    lua_newtable(L);
    if (moho::ISTIDriver* const driver = moho::WLD_GetDriver()) {
      if (moho::CClientManagerImpl* const manager = driver->GetClientManager()) {
        std::scoped_lock lock(manager->mLock);
        const moho::IClient* const local = manager->GetLocalClient();
        const int count = static_cast<int>(manager->NumberOfClients());
        for (int i = 0; i < count; ++i) {
          const moho::IClient* const client = manager->GetClient(i);
          if (client == nullptr) {
            continue;
          }
          const bool own = client == local;
          const bool announced = own || (manager->mPeerFeatures && manager->mPeerFeatures->PeerAnnounced(i));
          const bool native = own
            ? moho::NATIVENET_Enabled()
            : manager->mPeerFeatures && manager->mPeerFeatures->PeerSupports(i, moho::EPeerFeature::NativeLinks);
          lua_pushnumber(L, static_cast<lua_Number>(i + 1));
          lua_pushboolean(L, native ? 1 : 0);
          lua_settable(L, -3); // native
          lua_pushnumber(L, static_cast<lua_Number>(i + 1));
          lua_pushboolean(L, announced ? 1 : 0);
          lua_settable(L, -5); // announced
        }
      }
    }
    lua_settable(L, -5); // native into the result
    lua_settable(L, -3); // announced into the result
    return 1;
  }

  int Binding(
    lua_State* const luaContext
  )
  {
    LuaPlus::LuaState* const state = moho::SCR_ResolveBindingState(luaContext);
    return state != nullptr && state->m_state != nullptr ? LinksBody(state->m_state) : 0;
  }

  struct NetDetailsLuaBootstrap
  {
    NetDetailsLuaBootstrap()
    {
      static moho::CScrLuaBinder links(
        moho::SCR_UserLuaInitSet(),
        "ScfaNet_Links",
        &Binding,
        nullptr,
        "<global>",
        "table ScfaNet_Links() - how this game's players are linked: the session's mode, who runs the links, and each "
        "link's numbers."
      );
    }
  };

  NetDetailsLuaBootstrap gNetDetailsLuaBootstrap;
} // namespace

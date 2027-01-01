// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "MatchLobbyLanFiles.h"

#include <cstdlib>

#include "Common.h"
#include "INetConnection.h"
#include "MatchLobby.h"
#include "SPeer.h"
#include "lua/LuaObject.h"
#include "moho/app/OnlineLauncher.h"
#include "moho/lua/CScrLuaBinder.h"
#include "moho/lua/CScrLuaInitForm.h"
#include "moho/lua/CScrLuaObjectFactory.h"
#include "moho/script/CScriptEvent.h"
#include "online/LanFiles.h"
#include "platform/NumberText.h"

// Added in our engine implementation: the map and the sim mods of a LAN game from its host's computer
// (docs/playing/LAN_FILES.md), the lobby's part. The host's script names a port and a key; the address is never taken
// from a message but from the lobby's own link, so a player can't be sent to another computer.

namespace moho
{
  std::string LocalAddressOf(
    const SPeer& peer
  )
  {
    if (peer.peerConnection == nullptr || peer.state != ENetworkPlayerState::kEstablished) {
      return {};
    }
    const std::string address = NET_GetDottedOctetFromUInt32(peer.peerConnection->GetAddr()).c_str();
    return scfa::online::OnLocalNetwork(address) ? address : std::string();
  }

  namespace
  {
    constexpr const char* kFetchFromPeerHelp =
      "id|nil, why = CLobby.FetchFromPeer(self, uid, {kind = 'map' or 'mod', port, key, file, name, title, kib}) - "
      "gets a "
      "map or sim mod that this player gives on the local network (ScfaLanShare_Give); a job for FafLibrary_Job.";

    [[nodiscard]] std::string Text(
      const LuaPlus::LuaObject& table,
      const char* const key
    )
    {
      const LuaPlus::LuaObject value = table[key];
      return value.IsString() ? std::string(value.GetString()) : std::string();
    }

    int FetchFromPeer(
      lua_State* const luaContext
    )
    {
      LuaPlus::LuaState* const state = luaContext ? luaContext->stateUserData : nullptr;
      SCR_ExpectExactArgs(state, 3, kFetchFromPeerHelp);
      const LuaPlus::LuaObject lobbyObject(LuaPlus::LuaStackObject(state, 1));
      const CMatchLobby* const lobby = SCR_FromLua_CMatchLobby(lobbyObject, state);
      const char* const uidText = lua_tostring(state->m_state, 2);
      const int uid = platform::ReadInt(uidText ? uidText : "");
      const LuaPlus::LuaObject asked(LuaPlus::LuaStackObject(state, 3));

      LanFetch fetch;
      for (const SPeer* const peer : lobby->peers.owners()) {
        if (peer->uid == uid) {
          fetch.address = LocalAddressOf(*peer);
        }
      }
      if (asked.IsTable()) {
        fetch.wanted.kind = Text(asked, "kind") == "mod" ? scfa::online::LanKind::Mod : scfa::online::LanKind::Map;
        const LuaPlus::LuaObject port = asked["port"];
        const double number = port.IsNumber() ? port.GetNumber() : 0.0;
        fetch.port = number >= 1.0 && number <= 65535.0 ? static_cast<std::uint16_t>(number) : std::uint16_t{0};
        fetch.key = Text(asked, "key");
        fetch.file = Text(asked, "file");
        fetch.wanted.name = Text(asked, "name");
        fetch.wanted.title = Text(asked, "title");
        const LuaPlus::LuaObject kib = asked["kib"];
        fetch.wanted.most = kib.IsNumber() ? scfa::online::LanBytes(kib.GetNumber()) : 0u;
      }
      const auto job = LIBRARY_FetchFromHost(fetch);
      if (!job) {
        lua_pushnil(state->m_state);
        lua_pushstring(state->m_state, job.error().c_str());
        return 2;
      }
      lua_pushnumber(state->m_state, static_cast<lua_Number>(*job));
      return 1;
    }

    /**
     * Registers the method with the user script state's `CLobby` when the program starts.
     */
    struct SLanFilesLuaMethods
    {
      SLanFilesLuaMethods()
      {
        static CScrLuaBinder fetch(
          SCR_UserLuaInitSet(),
          "FetchFromPeer",
          &FetchFromPeer,
          &CScrLuaMetatableFactory<CMatchLobby>::Instance(),
          "CLobby",
          kFetchFromPeerHelp
        );
      }
    };

    const SLanFilesLuaMethods gLanFilesLuaMethods{};
  } // namespace
} // namespace moho

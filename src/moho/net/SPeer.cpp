// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "SPeer.h"

#include <charconv>

#include "CMessageStream.h"
#include "MatchLobbyMsg.h"
#include "scfa/core/utils/Logging.h"
#include "INetConnection.h"
#include "lua/LuaObject.h"

namespace moho
{
  /**
   * Initializes peer identity/address fields and sentinel ids used by command/client mapping paths.
   */
  SPeer::SPeer(
    const fa::string& playerName_,
    const int32_t uid_,
    const u_long address_,
    const u_short port_,
    INetConnection* connection_,
    const ENetworkPlayerState state_
  )
    : playerName(playerName_)
    , uid(uid_)
    , address(address_)
    , port(port_)
    , state(state_)
    , v2(0.0f)
    , peerConnection(connection_)
    , establishedUids()
    , mCmdSource(0xFFu)
    , mClientInd(-1)
  {}

  /**
   * Destroys `establishedUids`, then `playerName`, then unlinks the peer through its `TDatListItem` base. There is no
   * hand-written body; all three are member and base destruction.
   */
  SPeer::~SPeer() = default;

  /**
   * Formats this peer into `"name" [host:port, uid=n]`.
   */
  fa::string SPeer::ToString() const
  {
    const auto hostname = NET_GetDottedOctetFromUInt32(address);
    return scfa::STR_Printf("\"%s\" [%s:%d, uid=%d]", playerName.c_str(), hostname.c_str(), port, uid);
  }

  /**
   * Builds the Lua peer descriptor including command-link/ping metadata.
   */
  LuaPlus::LuaObject SPeer::ToLua(
    LuaPlus::LuaState* state,
    const SPeer* peer
  )
  {
    LuaPlus::LuaObject out;
    out.AssignNewTable(state, 0, 0);
    out.SetString("name", peer->playerName.c_str());

    // `to_chars` does not terminate, and the buffer is reused below: write
    // the terminator, or a shorter id keeps the previous one's trailing digits.
    char idBuf[kPlayerUidBufSize]{};
    *std::to_chars(idBuf, idBuf + kPlayerUidBufSize - 1, peer->uid).ptr = '\0';
    out.SetString("id", idBuf);

    fa::string peerStatus;
    ENetworkPlayerStateToStr(peer->state, peerStatus);
    out.SetString("status", peerStatus.c_str());

    out.SetNumber("ping", peer->peerConnection->GetPing());
    out.SetNumber("quiet", peer->peerConnection->GetTime());

    LuaPlus::LuaObject establishedPeersTable;
    establishedPeersTable.AssignNewTable(state, 0, 0);
    int index = 1;
    for (const int32_t establishedUid : peer->establishedUids) {
      *std::to_chars(idBuf, idBuf + kPlayerUidBufSize - 1, establishedUid).ptr = '\0';
      establishedPeersTable.SetString(index++, idBuf);
    }

    out.SetObject("establishedPeers", &establishedPeersTable);
    return out;
  }

  /**
   * Serializes this peer as `LOBMSG_NewPeer` and writes it to `connection`.
   */
  void SPeer::SendInfoTo(
    INetConnection* connection
  ) const
  {
    const auto connectionStr = connection->ToString();
    const auto peerStr = ToString();
    scfa::Logf("LOBBY: sending data on peer %s to %s", peerStr.c_str(), connectionStr.c_str());

    CMessage msg(EMatchLobbyMsg::LOBMSG_NewPeer);
    CMessageStream stream(msg, CMessageStream::Access::kReadWrite);
    stream.Write(playerName);
    // 4 bytes, the Windows game's u_long.
    stream.Write(static_cast<std::uint32_t>(address));
    stream.Write(port);
    stream.Write(uid);
    connection->Write(msg);
  }

} // namespace moho

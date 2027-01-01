// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>

#include "Common.h"
#include "platform/Net.h"
#include "scfa/core/containers/String.h"
#include "legacy/containers/Set.h"
#include "lua/LuaObject.h"
#include "moho/containers/TDatList.h"

namespace moho
{
  class INetConnection;

  constexpr auto kPlayerUidBufSize = 16;

  /**
   * Binary symbols in current FA read-clones resolve this layout as
   * `moho::SNetPeer`.
   */
  class SPeer : public TDatListItem<SPeer, void>
  {
  public:
    fa::string playerName;
    int32_t uid{0};
    u_long address{0};
    u_short port{0};
    ENetworkPlayerState state{ENetworkPlayerState::kUnknown};
    float v2{0.0f}; // Constructor-initialized; semantics unresolved in current evidence.
    INetConnection* peerConnection{nullptr};
    fa::set<int32_t> establishedUids;
    uint32_t mCmdSource{0xFFu};
    int32_t mClientInd{-1};

    /**
     * Initializes a peer record and sets default command-source/client index sentinels.
     */
    SPeer(
      const fa::string& playerName,
      int32_t uid,
      u_long address,
      u_short port,
      INetConnection* connection,
      ENetworkPlayerState state
    );

    /**
     * Destroys peer-owned containers/strings and restores detached list-link state.
     */
    ~SPeer();

    /**
     * Formats a human-readable peer endpoint string.
     */
    [[nodiscard]]
    fa::string ToString() const;

    /**
     * Builds a Lua table for peer replication/debug views.
     */
    static LuaPlus::LuaObject ToLua(LuaPlus::LuaState* state, const SPeer* peer);

    /**
     * Sends `LOBMSG_NewPeer` payload for this peer over the provided connection.
     */
    void SendInfoTo(INetConnection* connection) const;
  };
} // namespace moho

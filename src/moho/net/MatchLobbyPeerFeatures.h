// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <string>

#include "PeerFeatures.h"
#include "remote/net/StyleProof.h"

struct lua_State;

namespace moho
{
  class CMatchLobby;
  class SPeer;
  struct CMessage;

  /**
   * Added in our engine implementation: the peer announcement of PeerFeatures.h
   * while players are still in the lobby, where no game link exists yet. It says
   * which players run our engine, and carries each player's signed style
   * (docs/modding/PEER_FEATURES.md). All of it is lobby traffic: the sim and replays never
   * see it. A retail client ignores `LOBMSG_PeerFeatures` and answers nothing.
   */
  class CMatchLobbyPeerFeatures
  {
  public:
    explicit CMatchLobbyPeerFeatures(const CMatchLobby& lobby);
    ~CMatchLobbyPeerFeatures();

    /**
     * Makes the lobby script's slots show proven styles. Nothing when it isn't loaded.
     */
    void InstallSlotStyles(lua_State* state);

    /**
     * Shows `uid`'s style on their slot, when they have one and a slot is drawn.
     */
    void PaintPeer(lua_State* state, std::int32_t uid) const;

    /**
     * A link to `peer` was just established: forget its old state and announce.
     */
    void PeerEstablished(const SPeer& peer);

    /**
     * Takes a peer's `LOBMSG_PeerFeatures`.
     * @return Whether that peer's style has just been proven.
     */
    [[nodiscard]] bool Receive(const SPeer& peer, std::int32_t localUid, CMessage& message);

    /**
     * "rrggbb" for a proven style, empty for none. The local player's comes from their key.
     */
    [[nodiscard]] std::string StyleOf(std::int32_t uid) const;

    /**
     * StyleOf in the lobby that exists now (rrggbb), or empty when there is none or the player has none.
     */
    [[nodiscard]] static std::string CurrentStyleOf(std::int32_t uid);

    /**
     * Whether a player plays with the same flow-field choice as this client (`EPeerFeature::FlowFieldPathing`).
     */
    enum class EFlowFieldAgreement : std::uint8_t
    {
      Unknown, ///< nothing announced yet; a retail client or a build without announcements never does
      Agrees,
      Differs,
    };

    /**
     * This client's choice, read once when the lobby was made (`path_FlowField`), so every player sees one value.
     */
    [[nodiscard]] bool FlowField() const noexcept
    {
      return mFlowField;
    }

    [[nodiscard]] EFlowFieldAgreement FlowFieldAgreement(std::int32_t uid) const;

    /**
     * The features `uid` announced (`PeerFeatureBit`s); 0 for a player that
     * announced nothing.
     */
    [[nodiscard]] std::uint64_t AnnouncedMask(std::int32_t uid) const;

    /**
     * How long ago `uid`'s link was established; zero for a player this client has no link to.
     */
    [[nodiscard]] std::chrono::steady_clock::duration SinceEstablished(std::int32_t uid) const;

    /**
     * True once for `uid`: the first time its flow-field disagreement is reported.
     */
    [[nodiscard]] bool TakeFlowFieldReport(std::int32_t uid);

  private:
    struct SLobbyPeer
    {
      SPeerAnnouncement announcement;
      bool announced{false};
      bool challengeAnswered{false};
      bool awaitingProof{false};
      scfa::remote::net::StyleChallenge challenge{};
      bool hasStyle{false};
      scfa::remote::net::StyleColor style{};
      std::chrono::steady_clock::time_point established{};
      bool flowFieldReported{false};
    };

    void LoadKey();

    const CMatchLobby& mLobby;
    std::map<std::int32_t, SLobbyPeer> mPeers;
    std::unique_ptr<scfa::remote::net::StyleSigningKey> mKey;
    scfa::remote::net::StyleColor mLocalStyle{};
    bool mFlowField{false};
  };
} // namespace moho

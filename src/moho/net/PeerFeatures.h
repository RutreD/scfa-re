// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <utility>
#include <cstddef>
#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "moho/net/RejoinKey.h"

namespace moho
{
  class CClientManagerImpl;
  class CMessageStream;
  class CNetClient;
  struct CMessage;

  /**
   * Added in our engine implementation (issue #285): what a player's engine can
   * do with other players. A feature that needs them to run our engine adds one
   * entry here and asks `CPeerFeatures`; see docs/modding/PEER_FEATURES.md. Values travel
   * as bit positions, so they never change or get reused.
   */
  enum class EPeerFeature : std::uint8_t
  {
    /**
     * `CommandStreamCheck`'s hash after the fields of `CLIMSG_Ack`.
     */
    OrderStreamCheck = 0,
    /**
     * wld_SkewCorrection: this client's display clock keeps to real time.
     */
    SkewCorrection = 1,
    /**
     * net_FastRetransmit: this client acknowledges within net_FastAckDelay.
     */
    FastAck = 2,
    /**
     * Announced in the lobby: this client can prove a style (LobbyPeerFeatures.h).
     */
    SignedStyle = 3,
    /**
     * A client that restarts can take its seat back (issue #275).
     */
    Rejoin = 4,
    /**
     * Built with server mode: this client can play a game whose only sim runs on a game server (`/connectserver`,
     * a launcher's `JoinServer`). Also announced to a launcher that asks (`/gpgnetfeatures`).
     */
    ServerSession = 5,
    /**
     * Experimental flow-field pathing (`path_FlowField`): this client plays its games with it. A game is played
     * only by players who all announce it or all don't (CMatchLobby checks), since it changes what the sim computes.
     */
    FlowFieldPathing = 6,
    /**
     * net_SessionSave: this client takes part in a multiplayer save vote and saves at the agreed beat (issue #575).
     */
    SessionSave = 7,
    /**
     * Announced in the lobby: this client's lobby answers the host's connection test
     * (docs/playing/CONNECTION_TEST.md).
     */
    LobbyConnectionTest = 8,
    /**
     * Every build since instant assist: this client's sim has `EScfaSimFix::InstantAssist`. A game with the lobby
     * option on starts only when every player announces it (CMatchLobby checks).
     */
    InstantAssist = 9,
    /**
     * The game runs its peer links itself (`net_NativeNet`, `/nativenet`), not a launcher's ICE adapter: the in-game
     * Connectivity window says which players' links are their own game's.
     */
    NativeLinks = 10,
    /**
     * Every build since #712: this client records the sim fixes a game plays with in its launch
     * (`kScfaSimFixesOption`). A lobby game records them only when every player announces it; one with a player on
     * FAF's own exe doesn't.
     */
    SimFixRecord = 11,
    /**
     * Every build since Queue Over Reclaim (`ui_QueueOverReclaim`): its placement over a structure one of the player's
     * reclaim orders targets is allowed only in a lockstep game where every player still in it announces this.
     */
    QueueOverReclaim = 12,
    /**
     * Issue #725: this client keeps a seat for each carried player and lets one take it mid-game from a save
     * (announced with `Rejoin`, whose links and save it uses).
     */
    Takeover = 13,
    /**
     * Issue #722: this client can play a lobby game in which only some PCs simulate: it tells the lobby its speed
     * and plays as a simulating or a carried player, as the host's game chooses (MatchLobbyCarry.h).
     */
    CarriedPlayers = 14,
    /**
     * Every build since Queue Over Dying Structures (`ui_QueueOverDying`): its placement over a destroyed structure
     * whose body is still there is allowed only in a lockstep game where every player still in it announces this.
     */
    QueueOverDying = 15,
    /**
     * Every build since the player handicap: this client's sim has `EScfaSimFix::ResourceBonus`. A game with the lobby
     * option on starts only when every player announces it (CMatchLobby checks).
     */
    ResourceBonus = 16,
    /**
     * Every build since building from the edge of the range: this client's sim has `EScfaSimFix::BuildFromReach`. A
     * game with the lobby option on starts only when every player announces it (CMatchLobby checks).
     */
    BuildFromReach = 17,
    /**
     * Announced in the lobby: this client can give the other players of a LAN game the map and the sim mods it hosts,
     * and get them from its host (docs/playing/LAN_FILES.md). A host turns nobody away for a sim mod it can give.
     */
    LanFiles = 18,
    /**
     * Every build since the unit rule fixes: this client's sim has `EScfaSimFix::UnitRuleFixes`. A lobby game records
     * that fix only when every player announces it; a player on an older build turns it off for everyone.
     */
    UnitRuleFixes = 19,
    /**
     * Every build since the order checks: this client's sim has `EScfaSimFix::OrderChecks`, recorded in the same way.
     */
    OrderChecks = 20,
    /**
     * Every build since the balance fixes: this client's sim has `EScfaSimFix::BalanceFixes`. A host that switches
     * them on (`sim_FixBalance`) plays without them when a player's build doesn't announce this.
     */
    BalanceFixes = 21,
    /**
     * Every build since the lobby's weather: this client draws the weather and the time of day a lobby's host picked
     * (docs/playing/LOBBY_WEATHER.md). Only drawn, so it never holds up a launch; the host is told whose game doesn't.
     */
    LobbyWeather = 22,
  };

  /**
   * The feature's name as the lobby script sees it in `CLobby.GetPeers`' `features` table; nullptr for a bit this
   * build doesn't know.
   */
  [[nodiscard]] const char* PeerFeatureName(EPeerFeature feature) noexcept;

  /**
   * The first payload byte of a peer features message; other values are feature traffic.
   */
  inline constexpr std::uint8_t kPeerKindAnnounce = 0;

  /**
   * What one announcement says, in the game and in the lobby alike.
   */
  struct SPeerAnnouncement
  {
    std::uint64_t mask{0};
    std::string build;
    std::uint8_t bits{0}; ///< 32 or 64; 0 from a build that doesn't say
  };

  [[nodiscard]] constexpr std::uint64_t PeerFeatureBit(
    const EPeerFeature feature
  ) noexcept
  {
    return std::uint64_t{1} << std::to_underlying(feature);
  }

  /**
   * The features this build has whatever the session's switches (`ServerSession`), in every announcement.
   */
  [[nodiscard]] std::uint64_t PeerBuildMask() noexcept;

  /**
   * The sim fixes (one bit per `EScfaSimFix`) that came after `SimFixRecord` and that a player who announced
   * `announced` doesn't have. A game with that player leaves them out of its record.
   */
  [[nodiscard]] std::uint32_t SimFixesPeerLacks(std::uint64_t announced) noexcept;

  /**
   * Writes the announcement payload, with this build's name and word size.
   */
  void WritePeerAnnouncement(CMessageStream& stream, std::uint64_t mask);

  /**
   * False when the payload is not an announcement.
   */
  [[nodiscard]] bool ReadPeerAnnouncement(const char* payload, std::size_t size, SPeerAnnouncement& out);

  /**
   * The first payload byte of `CLIMSG_PeerFeatures`. A kind a client doesn't know, it ignores.
   */
  enum class EPeerMessageKind : std::uint8_t
  {
    Announce = 0,
    RejoinBacklog = 1,
    RejoinInfo = 2,
    /**
     * Where a client taking its seat back has got: an `ERejoinStage`, then a float progress.
     */
    RejoinProgress = 3,
    /**
     * How many bytes of recording and save follow (`int32`), so the client can say how far it has got.
     */
    RejoinRecordingSize = 4,
    /**
     * A client's public key for its seat (`RejoinKey.h`), to each peer that announced `Rejoin`.
     */
    RejoinKey = 5,
    /**
     * To a client asking for its seat back: 32 random bytes for it to sign.
     */
    RejoinChallenge = 6,
    /**
     * The answer: the 64-byte signature. Nothing of the game goes out before a good one.
     */
    RejoinProof = 7,
    /**
     * To a client that can't have its seat, just before its link closes, so it can say why: an `ERejoinRefusal`.
     */
    RejoinRefused = 8,
    /**
     * A save vote starts (issue #575): `SessionSave.h` has the four save kinds' fields.
     */
    SaveVoteAsk = 9,
    /**
     * A voter's answer, to every peer.
     */
    SaveVoteAnswer = 10,
    /**
     * Every voter agreed: the beat to save at and the save's id, from the player who asked.
     */
    SaveCommit = 11,
    /**
     * The vote ended without a save, from the player who asked: an `ESaveVoteEnd`.
     */
    SaveVoteEnd = 12,
    /**
     * Issue #725, from the simulating player that sends the save: the kept seat (`uint8`) of a carried player plays
     * from a beat (`int32`) under that player's command source (`uint8`). Every simulating player applies it alike.
     */
    TakeoverAdmit = 13,
    /**
     * Issue #725, to the player taking the seat, with the save: `CClientManagerImpl::WriteTakeoverRoster`.
     */
    TakeoverRoster = 14,
    /**
     * To a client taking its seat back, before `RejoinInfo` and whenever one more leaves: the clients that have left
     * the game, one `uint8` each.
     */
    RejoinLeft = 15,
    /**
     * To a client that plays again on its seat: how long the match has waited for each player in all, the sender and
     * that client included (seat `uint8`, seconds `float`, for each). Its own count ended with its old process.
     */
    RejoinAway = 16,
  };

  /**
   * Why a client can't have its seat back. Sent as a byte, so values never change.
   */
  enum class ERejoinRefusal : std::uint8_t
  {
    /**
     * It could not prove the seat is its player's.
     */
    Key = 0,
    /**
     * The player here voted to eject it.
     */
    Ejected = 1,
    /**
     * Issue #725: the seat it asked for is not one kept for a carried player, or another player is taking it.
     */
    Seat = 2,
    /**
     * It asked this client for a save, and only a client on the same build can load one. It may ask again without.
     */
    Build = 3,
  };

  /**
   * Where a client taking its seat back has got. Sent as a byte, so values never change.
   */
  enum class ERejoinStage : std::uint8_t
  {
    None = 0,
    /**
     * Quiet or its link lost, and it hasn't come back. Known to each peer itself, never sent.
     */
    Lost = 1,
    /**
     * Back on a new link, receiving the game so far.
     */
    Transfer = 2,
    /**
     * Loading the map. The engine's load has no measure of how far it has got.
     */
    Loading = 3,
    /**
     * Running the game so far.
     */
    CatchingUp = 4,
    /**
     * Playing again. The players are told for `kRejoinBackSeconds`.
     */
    Back = 5,
  };

  inline constexpr std::chrono::seconds kRejoinBackSeconds{8};

  struct SRejoinStatus
  {
    ERejoinStage stage{ERejoinStage::None};
    /**
     * 0 to 1, or negative when this stage has no measure yet.
     */
    float progress{-1.0f};
  };

  /**
   * The name `GetSessionClients` gives Lua for `stage`.
   */
  [[nodiscard]] const char* RejoinStageName(ERejoinStage stage);

  /**
   * Added in our engine implementation (issue #285): this client's announcement
   * and what the other clients announced. Everything is under the manager's lock.
   * Nothing here reaches the command stream, so the sim and replays never see it.
   */
  class CPeerFeatures
  {
  public:
    /**
     * How long a player has been away: it may end the wait for them, which every client is told, and no tick reads it.
     */
    // GUARDED(platform):
    // https://github.com/Draiget/scfa-re/blob/master/docs/platforms/system/time.md#clock-of-the-engine
    using Clock = std::chrono::steady_clock;

    explicit CPeerFeatures(std::size_t clientCount);

    /**
     * With net_PeerFeatures on: tells every peer what this client supports.
     */
    void Announce(CClientManagerImpl& manager);

    /**
     * The same to one peer, as a restarted one has forgotten everything.
     */
    void AnnounceTo(CClientManagerImpl& manager, CNetClient& peer) const;

    /**
     * Takes a peer's `CLIMSG_PeerFeatures`.
     */
    void Receive(CClientManagerImpl& manager, CNetClient& client, CMessage& message);

    /**
     * False for a client that has not announced: a retail client never does.
     */
    [[nodiscard]] bool PeerSupports(int clientIndex, EPeerFeature feature) const;
    /**
     * Whether that client announced anything; a retail client never does.
     */
    [[nodiscard]] bool PeerAnnounced(int clientIndex) const;

    /**
     * How long `clientIndex` holds an acknowledgement, in ms: what it announced (`FastAck`), or as
     * this client does when it announced nothing.
     */
    [[nodiscard]] std::int32_t PeerAckDelayMs(int clientIndex) const;

    /**
     * wld_PreciseSharedStart: when this client's ready message was handled here, on the steady
     * clock in microseconds; the first time counts, and 0 means not yet.
     */
    void NoteReady(int clientIndex, std::int64_t handledUs);
    [[nodiscard]] std::int64_t ReadyUs(int clientIndex) const;

    /**
     * Whether this client and every client still in the game support `feature`.
     */
    [[nodiscard]] bool EveryoneSupports(CClientManagerImpl& manager, EPeerFeature feature) const;

    /**
     * `EveryoneSupports` in a lockstep game only: false for a manager with no local client of its own, as a server
     * game's (its players are a roster with no announcements, so `EveryoneSupports` would find no one to ask). With
     * others in the game, only once this client has announced the feature to them too: every player has it, or none.
     */
    [[nodiscard]] bool EveryPlayerSupports(CClientManagerImpl& manager, EPeerFeature feature) const;

    /**
     * Whether `clientIndex` could take its seat back: every client in the game lets it, and one of the others plays the
     * same build, as only that one's save can be loaded.
     */
    [[nodiscard]] bool CanComeBack(CClientManagerImpl& manager, int clientIndex) const;

    /**
     * This client's link to `clientIndex` was lost, and the seat is held.
     */
    void NoteRejoinLost(int clientIndex);
    /**
     * The client has taken its seat back and doesn't play again yet.
     */
    [[nodiscard]] bool ComingBack(int clientIndex) const;

    /**
     * A client came back on a new link.
     */
    void NoteRejoinStarted(int clientIndex);

    /**
     * This client's public key for its seat to `peer`, once per link of that peer.
     */
    void SendKeyTo(CClientManagerImpl& manager, CNetClient& peer);

    /**
     * The player here voted to eject the client on that seat, on the link it had.
     */
    void NoteRejoinEjected(int clientIndex, std::uint32_t address, std::uint16_t port);

    /**
     * The seat whose player was voted out from that address, or -1.
     */
    [[nodiscard]] int FindEjectedSeat(std::uint32_t address, std::uint16_t port) const;

    /**
     * Whether this client knows the seat's public key, and so can test a rejoin at all.
     */
    [[nodiscard]] bool HasRejoinKey(int clientIndex) const;

    /**
     * Issue #725: the key of a seat nobody sits on yet, from the game's configuration. The first key stays.
     */
    void SetSeatKey(int clientIndex, const SRejoinPublicKey& key);

    /**
     * A new random challenge for the client on that seat, which replaces any earlier one.
     */
    [[nodiscard]] SRejoinNonce StartRejoinChallenge(int clientIndex);

    /**
     * Tests an answer to the seat's challenge, which can be used once.
     */
    [[nodiscard]] bool CheckRejoinProof(int clientIndex, int localIndex, const SRejoinSignature& signature);

    /**
     * Whether the client now on that seat has proved it is the seat's player.
     */
    [[nodiscard]] bool RejoinProven(int clientIndex) const;

    /**
     * Where `clientIndex` has got taking its seat back. A client that has said nothing for `kRejoinSilenceSeconds`
     * counts as lost again, which brings the Connectivity dialog and its eject timers back.
     */
    [[nodiscard]] SRejoinStatus RejoinStatus(int clientIndex) const;

    /**
     * How long since `clientIndex` last said where it has got taking its seat back.
     */
    [[nodiscard]] float RejoinSilenceSeconds(int clientIndex) const;

    /**
     * How long the match has waited for `clientIndex` in all, for its players' limit: `away` says whether it waits now,
     * `quietSeconds` since when at the first call of an absence. An absence that ends without a rejoin was a pause in
     * the link and isn't counted.
     */
    float NoteAway(int clientIndex, bool away, float quietSeconds, Clock::time_point now);
    /**
     * What `NoteAway` has counted for the client up to `now`, a pause in its link that may still end left out.
     */
    [[nodiscard]] float AwayTotal(int clientIndex, Clock::time_point now) const;
    /**
     * A player's count for that client, from before this game was started again. The shortest one is used.
     */
    void TakeAwayTotal(int clientIndex, float seconds);
    /**
     * This game plays again on its seat: from now on it takes each player's counts, once. Any other game takes none.
     * Every player also tells their own total, and the shortest counts, so no player can use up somebody else's time.
     */
    void ExpectAwayTotals();

    /**
     * Once every player has announced rejoin: tells a launcher that asked (`/rejoinoffer`) who plays on which seat, and
     * again when one of them leaves; without the others when no player is left who could give the game back. A client
     * taking its seat back tells it once it is back in play. Each beat calls it.
     */
    void OfferRejoinToLauncher(CClientManagerImpl& manager);

    /**
     * Each beat: whoever has to hear that a player has left does, a client on its way back and the launcher.
     */
    void NotePlayersLeft(CClientManagerImpl& manager);

    /**
     * What this client announces, for this session's switches.
     */
    [[nodiscard]] static std::uint64_t LocalMask(const CClientManagerImpl& manager);

  private:
    struct SPeer
    {
      bool announced{false};
      SPeerAnnouncement announcement;
      std::int64_t readyUs{0};
      SRejoinStatus rejoin;
      Clock::time_point rejoinNoted{};
      Clock::duration awayBefore{};            ///< all earlier absences that ended with a rejoin
      std::optional<Clock::duration> awayTold; ///< absences before this game was started again, from `RejoinAway`
      bool owesAwayTotals{false};              ///< its `RejoinAway` counts, once
      std::optional<Clock::time_point> awaySince;
      bool restarted{false}; ///< came back on a new link in this absence
      SRejoinPublicKey key{};
      bool keyKnown{false};
      bool keySent{false};
      SRejoinNonce nonce{};
      bool challenged{false};
      bool proven{false};
      bool ejected{false};
      std::uint32_t ejectedAddress{0};
      std::uint16_t ejectedPort{0};
    };

    /**
     * `RejoinAway` to a client that plays again.
     */
    void SendAwayTotals(CNetClient& peer) const;
    /**
     * Seconds of all absences that are over.
     */
    [[nodiscard]] static float FinishedAway(const SPeer& peer);

    std::vector<SPeer> mPeers;
    /**
     * The features `Announce` has told the peers; none with net_PeerFeatures off.
     */
    std::uint64_t mAnnouncedMask{0};
    /**
     * How many players the launcher was last told of, this one included. They only ever get fewer.
     */
    int mRejoinOffered{0};
    /**
     * How many there were when `NotePlayersLeft` last looked.
     */
    int mPlayers{0};
  };
} // namespace moho

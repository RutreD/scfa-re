// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <chrono>
#include <cstdint>
#include <expected>
#include <memory>
#include <string>
#include <vector>

#include "CMessage.h"
#include "PeerFeatures.h"
#include "scfa/core/streams/PipeStream.h"
#include "legacy/containers/AutoPtr.h"
#include "legacy/containers/String.h"

namespace scfa
{
  class Stream;
}

namespace moho
{
  class ISTIDriver;
  class CClientBase;
  class CClientManagerImpl;
  class CNetClient;
  struct SWldSessionInfo;
  class LaunchInfoBase;

  /**
   * Added in our engine implementation (issue #275): plays a recorded command
   * stream into the clients of a live session, so a client that lost its game
   * catches up and then takes its seat again.
   *
   * A replay session funnels every source through one `CReplayClient`. This
   * splits the recorded stream back into one queue per client instead, so the
   * session has the live roster from the first beat. `CClientBase::UpdateState`
   * merges the queues in client order, the order the stream was recorded in.
   *
   * While catching up nothing this client's driver or UI says leaves the
   * manager, and the driver issues no beats. From the handover beat on the
   * driver issues this client's beats as in any live game.
   */
  class CRejoinFeed
  {
  public:
    /**
     * `handoverBeat` is the last beat whose advance comes from the recording for the local client.
     */
    CRejoinFeed(
      CClientManagerImpl& manager,
      std::unique_ptr<scfa::Stream> recording,
      int handoverBeat,
      bool live,
      int recordingPeer = -1,
      int skipBeats = 0,
      bool takeover = false
    );
    ~CRejoinFeed();

    /**
     * Called at the top of `DoBeat`: queues the recorded beats now due.
     */
    void Pump();

    /**
     * Called by `ProcessClients`: true when `msg` was handled here.
     */
    [[nodiscard]] bool Route(CMessage& msg);

    /**
     * Called on the issue thread after `DoBeat`: true while the driver must not issue beats. On the call that ends
     * that, sets `nextIssueBeat` to the beat the driver issues first.
     */
    [[nodiscard]] bool HoldIssue(int32_t& nextIssueBeat);

    [[nodiscard]] bool CatchingUp() const
    {
      return mCatchingUp;
    }

    /**
     * The beats a sim loaded from a save starts past; 0 without one.
     */
    [[nodiscard]] int32_t SkippedBeats() const
    {
      return mSkippedBeats;
    }

    /**
     * Where this client has got taking its seat back, for its own player and its peers.
     */
    [[nodiscard]] SRejoinStatus Status() const;

    /**
     * Called by `CNetClient::ReceiveMessage`: true when `msg` was taken here.
     */
    [[nodiscard]] bool TakeIncoming(CNetClient& client, CMessage& msg);

  private:
    /**
     * Reads past the beats the save holds, keeping what the clients would have learned.
     */
    void SkipRecordedBeats(int32_t beats);
    /**
     * Tells the peers where this client has got, so their players can see it.
     */
    void ReportStatus();
    /**
     * The live end of catching up: the backlog, then what the peers said meanwhile.
     */
    void FinishCatchUp();
    /**
     * One peer's report. When every peer has reported, settles the cut and tells them.
     */
    void NotePeerReport(const CNetClient& peer, CMessage& msg);
    /**
     * Queues one client's messages from `backlog`, skipping those of beats up to `skipThrough`. Returns the beat it
     * reached.
     */
    int32_t QueueBacklog(
      CClientBase& client,
      scfa::PipeStream& backlog,
      int32_t startBeat,
      int32_t skipThrough,
      int32_t stopAt
    );
    /**
     * Reads one recorded beat: other clients' data into their queues, the local client's into `mHeld`.
     */
    [[nodiscard]] bool ReadRecordedBeat();
    /**
     * Moves one beat of `mHeld` into the local client's queue.
     */
    void DeliverLocalBeat();
    /**
     * The local client's advance from the driver: brings its queue `beatDelta` beats on.
     */
    void DeliverLocalBeats(int32_t beatDelta);
    /**
     * Files "`client` has data through `beat`" on every client but the local one, which hears it from its own queue.
     */
    void NoteAcks(int clientIndex, int32_t beat);
    /**
     * The recording ended: as `CReplayClient::Start` at the end of its stream.
     */
    void EndOfRecording();

    CClientManagerImpl& mManager;
    std::unique_ptr<scfa::Stream> mRecording;
    CClientBase* mLocal;
    CMessage mMessage;
    scfa::PipeStream mHeld;
    int mHeldBeats = 0;
    CClientBase* mRecordedSource = nullptr;
    int32_t mReadBeat = 0;
    int32_t mHandoverBeat;
    bool mCatchingUp = true;
    bool mHandoverPending = false;
    bool mEnded = false;
    int mDriverAdvances = 0;
    int32_t mDriverBeats = 0;
    bool mLive;
    bool mBacklogComplete = false;
    int32_t mMergedBeat = 0;
    int mRecordingPeer;
    int mPeersReported = 0;
    int32_t mSkippedBeats = 0;
    /**
     * Issue #725: this client takes a kept seat. Seats and command sources differ, and some seats have no player.
     */
    bool mTakeover = false;
    bool mTakeoverStuck = false;
    /**
     * A client whose reports and stream this one waits for.
     */
    [[nodiscard]] bool IsPeer(const CClientBase* client) const;
    std::chrono::steady_clock::time_point mReportedAt{};
    std::chrono::steady_clock::time_point mBackAt{};
    /**
     * Added in our engine implementation: the bytes each peer has sent that wait here, against kMaxPeerBytes.
     */
    std::vector<std::size_t> mPeerBytes;
    [[nodiscard]] bool TakesMore(const CNetClient& peer, std::size_t bytes);
    /**
     * Per reporting peer: its dispatched beat, and the queued beat of every client.
     */
    std::vector<int32_t> mPeerDispatched;
    std::vector<std::vector<int32_t>> mPeerQueued;
    /**
     * Per peer, each client's stream position there: where that peer's copy of the client's
     * stream starts. It can be past the peer's dispatched beat after a multi-beat Advance
     * (issue #275). Empty when the peer's build doesn't send it.
     */
    std::vector<std::vector<int32_t>> mPeerStreamDispatched;
    /**
     * [peer][client]: what that peer holds of that client's stream.
     */
    std::vector<std::vector<std::unique_ptr<scfa::PipeStream>>> mBacklog;
    std::vector<std::vector<CMessage>> mHeldIncoming;
  };

  /**
   * Added in our engine implementation (issue #275): the client manager of a session that plays `recording` as client
   * `localSource` of a live game, with the driver taking over at `handoverBeat`.
   */
  [[nodiscard]] CClientManagerImpl* REJOIN_CreateRehearsalManager(
    const LaunchInfoBase& launchInfo,
    std::unique_ptr<scfa::Stream> recording,
    int localSource,
    int handoverBeat,
    int skipBeats = 0
  );

  /**
   * Added in our engine implementation (issue #275), on the issue thread with `mLock` held, with net_RejoinAccept on: a
   * peer that reconnected from its old address gets a new link in place of the old one.
   */
  void REJOIN_ServeRestartedPeers(CClientManagerImpl& manager);

  /**
   * Added in our engine implementation (issue #275), as `manager` ends, before it deletes its clients and destroys its
   * connector: its candidates let go of their links and go, its seats' pending serves go.
   */
  void REJOIN_ForgetManager(CClientManagerImpl& manager);

  /**
   * Added in our engine implementation (issue #275), with `mLock` held: `seat`'s link is gone. A try to come back that
   * it carried gets nothing more.
   */
  void REJOIN_NoteTryEnded(const CNetClient& seat);

  /**
   * Added in our engine implementation (issue #275), with `mLock` held: `seat` has a new link and has not had its
   * backlog yet.
   */
  [[nodiscard]] bool REJOIN_BacklogPending(const CNetClient& seat);

  /**
   * Added in our engine implementation (issue #275), with `mLock` held, as the player here votes to eject `seat` and
   * its link closes: a client on its way back hears why, and so does one that comes back later.
   */
  void REJOIN_NoteSeatEjected(CClientManagerImpl& manager, CNetClient& seat);

  /**
   * Added in our engine implementation (issue #275), with `mLock` held: `peer`, back from a restart, asks for what it
   * lost, or says where its old stream ends.
   */
  void REJOIN_HandlePeerMessage(CClientManagerImpl& manager, CNetClient& peer, CMessage& msg);

  /**
   * Added in our engine implementation (issue #275): `sink` with a copy of everything written to it kept in memory, so
   * a peer back from a restart can be sent the recording.
   */
  [[nodiscard]] std::unique_ptr<scfa::Stream> REJOIN_WrapRecording(std::unique_ptr<scfa::Stream> sink);

  /**
   * Added in our engine implementation (issue #275): what follows on `stream` is
   * the command stream.
   */
  void REJOIN_SealRecordingHeader(scfa::Stream* stream);

  /**
   * Added in our engine implementation (issue #608): `stream` (from `REJOIN_WrapRecording`) starts with a replay that
   * already holds `beats` beats of command stream, written to it as raw bytes (a restored game's replay so far).
   */
  void REJOIN_SealRecordingAt(scfa::Stream* stream, int beats);

  /**
   * Added in our engine implementation (issue #608): a copy of the running game's recording, header and every command
   * written so far, and how many beats it holds. False when this game keeps no copy (`REJOIN_WrapRecording`).
   */
  [[nodiscard]] bool REJOIN_CopyRecording(std::vector<char>& bytes, int& beats);

  /**
   * Added in our engine implementation (issue #275): starts setting up the session of a client taking its seat back:
   * links to `peers`, written `address:port=source,...`, and asks the first one for the game's recording.
   */
  [[nodiscard]] std::expected<void, fa::string>
  REJOIN_BeginSetup(const char* peers, int localSource, unsigned short localPort);

  /**
   * Issue #725: one seat of a game with carried players. `source` is its player's command source, also for a seat
   * kept for a carried player (`kept`), who has it in a simulating player's stream until it takes the seat.
   */
  struct STakeoverSeat
  {
    std::string name;
    int ownerId{0};
    int source{-1};
    bool kept{false};
  };

  /**
   * Added in our engine implementation (issue #725): as `REJOIN_BeginSetup`, for a carried player that becomes a
   * simulating one on kept seat `localSeat`. `peers` is written `address:port=seat,...` and names every simulating
   * player still in the game; the first sends the save. `REJOIN_PollSetup` then gives the session.
   */
  [[nodiscard]] std::expected<void, fa::string>
  REJOIN_BeginTakeover(const char* peers, std::vector<STakeoverSeat> seats, int localSeat, unsigned short localPort);

  /**
   * Added in our engine implementation (issue #275): tells `peer`, on its way back, which players have left the game.
   * Its launcher may still count on one of them, and nobody would answer for that one.
   */
  void REJOIN_SendLeft(const CClientManagerImpl& manager, CNetClient& peer);

  /**
   * Whether `REJOIN_BeginSetup` has started something `REJOIN_PollSetup` hasn't finished.
   */
  [[nodiscard]] bool REJOIN_SetupPending();

  /**
   * Whether the last setup failed because a player won't give the seat (a vote, the wrong key): trying again won't
   * help.
   */
  [[nodiscard]] bool REJOIN_SeatRefused();

  /**
   * Ends a pending setup, as its failure would: the player doesn't wait for it any more.
   */
  void REJOIN_CancelSetup();

  /**
   * How much of the recording has come, 0 to 1, or negative before its size is known.
   */
  [[nodiscard]] float REJOIN_SetupProgress();

  /**
   * One frame of the wait. The session once everything has come; otherwise null,
   * with `*failed` set and `failureReason` filled if it never will.
   */
  [[nodiscard]] fa::auto_ptr<SWldSessionInfo> REJOIN_PollSetup(fa::string* failureReason, bool* failed);

  /**
   * Added in our engine implementation (issue #275): when a save came with this client's seat, makes the session's
   * launch info load it, as `CSavedGame::CreateSinglePlayerSessionInfo` builds a saved game's.
   */
  void REJOIN_PrepareRestore(SWldSessionInfo& sessionInfo);

  /**
   * Added in our engine implementation (issue #725): the recording that came with the save of a player taking a kept
   * seat, header and every command up to the save, and the beats it holds; once. Its own replay goes on from it.
   */
  [[nodiscard]] bool REJOIN_TakeReceivedRecording(std::vector<char>& bytes, int& beats);
  void REJOIN_KeepReceivedRecording(std::vector<char> bytes, int beats);

  /**
   * Added in our engine implementation (issue #275): main thread, each frame: asks `driver` for a save a
   * peer is waiting for.
   */
  void REJOIN_MainFrame(ISTIDriver& driver);
} // namespace moho

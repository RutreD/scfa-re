// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

#include "legacy/thread/Mutex.h"
#include "scfa/core/streams/PipeStream.h"
#include "scfa/core/time/Timer.h"
#include "IClientManager.h"
#include "legacy/containers/Vector.h"
#include "lua/LuaObject.h"
#include "moho/command/ICommandSink.h"
#include "moho/containers/BVIntSet.h"
#include "moho/net/CommandStreamCheck.h"
#include "moho/net/PeerFeatures.h"
#include "moho/net/CRejoinFeed.h"

namespace moho
{
  class INetConnector;
  class INetConnection;
  class CClientBase;
  class CLocalClient;
  class CNullClient;
  class CMessageStream;
  class CClientManagerImpl;

  /**
   * The sending half of the command stream: every `ICommandSink` call becomes
   * one `CMDST_*` message handed to the client manager
   * (`ProcessClients`). `CDecoder` is the receiving half. Owned by
   * `CSimDriver::mMarshaller`, which is the only place one is built.
   */
  class CMarshaller final : public ICommandSink
  {
  public:
    /**
     * Initializes marshaller vtable and binds owner client-manager pointer.
     */
    explicit CMarshaller(CClientManagerImpl* manager);

    /**
     * Marshals `CMDST_SetCommandSource` with 1-byte source id.
     */
    void SetCommandSource(CommandSourceId sourceId) override;

    /**
     * Marshals `CMDST_CommandSourceTerminated` without payload.
     */
    void OnCommandSourceTerminated() override;

    /**
     * Marshals `CMDST_VerifyChecksum` payload (`MD5Digest`, `CSeqNo`).
     */
    void VerifyChecksum(const scfa::MD5Digest& digest, CSeqNo seqNo) override;

    /**
     * Marshals `CMDST_RequestPause` without payload.
     */
    void RequestPause() override;

    /**
     * Marshals `CMDST_Resume` without payload.
     */
    void Resume() override;

    /**
     * Marshals `CMDST_SingleStep` without payload.
     */
    void SingleStep() override;

    /**
     * Marshals `CMDST_CreateUnit` (army byte, blueprint id, position, heading).
     */
    void CreateUnit(uint32_t armyIndex, const RResId& blueprintId, const SCoordsVec2& pos, float heading) override;

    /**
     * Marshals `CMDST_CreateProp` (blueprint id string and world position).
     */
    void CreateProp(const char* blueprintPath, const moho::math::Vector3f& pos) override;

    /**
     * Marshals `CMDST_DestroyEntity` with entity id payload.
     */
    void DestroyEntity(EntId entityId) override;

    /**
     * Marshals `CMDST_WarpEntity` (entity id + transform).
     */
    void WarpEntity(EntId entityId, const VTransform& transform) override;

    /**
     * Marshals `CMDST_ProcessInfoPair` (`EntId` + key/value strings).
     */
    void ProcessInfoPair(EntId entityId, scfa::StrArg key, scfa::StrArg value) override;

    /**
     * Marshals `CMDST_IssueCommand` (entity set + command data + clear flag).
     */
    void IssueCommand(
      const BVSet<EntId, EntIdUniverse>& entities,
      const SSTICommandIssueData& commandData,
      bool clear
    ) override;

    /**
     * Marshals `CMDST_IssueFactoryCommand` (entity set + command data + clear flag).
     */
    void IssueFactoryCommand(
      const BVSet<EntId, EntIdUniverse>& entities,
      const SSTICommandIssueData& commandData,
      bool clear
    ) override;

    /**
     * Marshals `CMDST_IncreaseCommandCount` (`CmdId`, count delta).
     */
    void IncreaseCommandCount(CmdId cmdId, int count) override;

    /**
     * Marshals `CMDST_DecreaseCommandCount` (`CmdId`, count delta).
     */
    void DecreaseCommandCount(CmdId cmdId, int count) override;

    /**
     * Marshals `CMDST_SetCommandTarget` (`CmdId`, target payload).
     */
    void SetCommandTarget(CmdId cmdId, const SSTITarget& target) override;

    /**
     * Marshals `CMDST_SetCommandType` (`CmdId`, command type enum value).
     */
    void SetCommandType(CmdId cmdId, EUnitCommandType type) override;

    /**
     * Marshals `CMDST_SetCommandCells` (`CmdId`, cell list, target position).
     */
    void SetCommandCells(
      CmdId cmdId,
      const scfa::core::FastVector<SOCellPos>& cells,
      const moho::math::Vector3<float>& pos
    ) override;

    /**
     * Marshals `CMDST_RemoveCommandFromQueue` (`CmdId`, unit/entity id).
     */
    void RemoveCommandFromUnitQueue(CmdId cmdId, EntId entityId) override;

    /**
     * Marshals `CMDST_ExecuteLuaInSim` (function string + Lua byte stream).
     */
    void ExecuteLuaInSim(const char* functionName, const LuaPlus::LuaObject& args) override;

    /**
     * Marshals `CMDST_LuaSimCallback` (callback, Lua args, entity set).
     */
    void LuaSimCallback(
      const char* callbackName,
      const LuaPlus::LuaObject& args,
      const BVSet<EntId, EntIdUniverse>& entities
    ) override;

    /**
     * Marshals `CMDST_DebugCommand` (string, world pos, army byte, selected entities).
     */
    void ExecuteDebugCommand(
      const char* commandText,
      const moho::math::Vector3<float>& worldPos,
      uint32_t armyIndex,
      const BVSet<EntId, EntIdUniverse>& entities
    ) override;

    /**
     * Marshals `CMDST_Advance` with beat delta payload.
     */
    void AdvanceBeat(int beatDelta) override;

    /**
     * Marshals `CMDST_EndGame` without payload.
     */
    void EndGame() override;

  private:
    /**
     * Writes count + sorted entity ids from `BVSet<EntId,EntIdUniverse>`.
     */
    void WriteEntIdSet(CMessageStream& stream, const BVSet<EntId, EntIdUniverse>& entities);

    /**
     * Writes `SSTICommandIssueData` wire payload in engine order.
     */
    void WriteCommandData(CMessageStream& stream, const SSTICommandIssueData& commandData);

    /**
     * Writes compact target payload: target type byte + type-specific data.
     */
    void WriteTarget(CMessageStream& stream, const SSTITarget& target);

    /**
     * Writes compact SOCellPos vector payload (count + raw cell array).
     */
    static void WriteCells(CMessageStream& stream, const scfa::core::FastVector<SOCellPos>& cells);

  public:
    CClientManagerImpl* mClientManager{nullptr};
  };

  class CClientManagerImpl : public IClientManager
  {
  public:
    /**
     * Initializes client-manager runtime state, client vector storage, and
     * timing/connectivity lanes.
     */
    CClientManagerImpl(std::size_t clientCount, INetConnector* connector, int gameSpeed, bool adjustableGameSpeed);

    /**
     * Destroys owned clients, tears down connector ownership lanes, and then
     * falls through normal member/base destruction order.
     */
    virtual ~CClientManagerImpl();

    virtual IClient* CreateLocalClient(const char* name, int32_t index, int32_t ownerId, unsigned int sourceId);

    virtual IClient*
    CreateNetClient(const char* name, int32_t index, int32_t ownerId, uint32_t sourceId, INetConnection* connection);

    virtual IClient* CreateReplayClient(scfa::Stream**, BVIntSet* set);

    virtual IClient* CreateNullClient(const char* name, int32_t index, int32_t ownerId, uint32_t sourceId);

    /**
     * Added in our engine implementation (issue #725): the seat kept for a carried player. It has no link and no
     * command source and counts as a player who left, until that player is admitted as a simulating one.
     */
    IClient* CreateAbsentClient(const char* name, int32_t index, int32_t ownerId, int32_t keptForSource = -1);

    virtual INetConnector* GetConnector();

    virtual size_t NumberOfClients();

    virtual IClient* GetClient(int idx);

    virtual IClient* GetClientWithData(int32_t ownerId);

    virtual IClient* GetLocalClient();

    virtual void SetUIInterface(IClientMgrUIInterface*);

    virtual void Cleanup();

    virtual bool IsEveryoneReady();

    virtual void SetSimRate(int rate);

    virtual int GetSimRate();

    virtual int GetSimRateRequested();

    virtual void BroadcastIntParam(int value);

    virtual void ProcessClients(CMessage& msg);

    /**
     * Added in our engine implementation (net_FlushBeats): sends what the connections hold now, without waiting for
     * net_SendDelay.
     */
    void FlushConnections();

    virtual void DoBeat();

    virtual void SelectEvent(HANDLE ev);

    virtual void GetPartiallyQueuedBeat(int& out);

    virtual void GetAvailableBeat(int& out);

    virtual void UpdateStates(int beat);

    virtual SSendStampWindow GetBetween(int since);

    virtual SClientBottleneckInfo GetBottleneckInfo();

    virtual void Debug();

    virtual void Disconnect();

  private:
    /**
     * Returns whether all non-ejected clients have queued data through `beat`.
     * Clients marked `mEjectPending` are treated as non-blocking.
     */
    [[nodiscard]] bool ClientNeedsFullyQueuedBeatsUntil(int beat);

    /**
     * Returns whether every client reports readiness for `beat` via
     * `CClientBase::IsReadyForBeat`.
     */
    [[nodiscard]] bool EveryoneResponsiveSince(int beat);

  public:
    fa::recursive_mutex mLock;
    IClientMgrUIInterface* mInterface{nullptr};
    fa::vector<CClientBase*> mClients;
    INetConnector* mConnector{nullptr};
    CClientBase* mLocalClient{nullptr};
    bool mWeAreReady{false};
    bool mEveryoneIsReady{false};
    int mDispatchedBeat{0};
    int mAvailableBeat{0};
    int mFullyQueuedBeat{0};
    int mPartiallyQueuedBeat{0};
    int mGameSpeedClock{0};
    int mGameSpeedRequester{0};
    int mGameSpeed{0};
    bool mAdjustableGameSpeed{false};
    HANDLE mCurrentEvent{nullptr};
    int gap{0};
    scfa::time::Timer mTimer3;
    SSendStampBuffer mStampBuffer;
    scfa::PipeStream mStream;
    /**
     * The command source `CClientBase::UpdateState` last announced in
     * `mStream`. It is shared by every client and kept across beats, so a
     * `CMDST_SetCommandSource` is written only when the sender changes. 0xFF
     * means none yet.
     */
    CommandSourceId mLastEmittedCommandSource{0xFF};
    /**
     * True while `DoBeat` runs. Clients that receive data while it is set skip
     * `SetEvent`, because `DoBeat` is already draining. Read by
     * `CLocalClient::Process`, `CReplayClient::Process` and the replay thread.
     */
    bool mInDoBeat{false};
    scfa::time::Timer mDispatchedTimer;
    scfa::time::Timer mTimer2;

    /**
     * Added in our engine implementation: compares every player's command
     * stream as each client received it (CommandStreamCheck.h). Null when
     * net_CheckOrderStreams was off as the game began.
     */
    std::unique_ptr<CommandStreamCheck> mStreamCheck;

    /**
     * Added in our engine implementation (issue #285): what this client and the
     * others support. Ask this, and add features to it (docs/modding/PEER_FEATURES.md).
     */
    std::unique_ptr<CPeerFeatures> mPeerFeatures;

    /**
     * Added in our engine implementation (issue #275): set when this session
     * catches up from a recorded command stream, before the driver exists. Null
     * in every other session.
     */
    std::unique_ptr<CRejoinFeed> mRejoinFeed;

    /**
     * Added in our engine implementation (issue #275): true while `mRejoinFeed` keeps the driver from issuing beats;
     * see `CRejoinFeed::HoldIssue`. Takes `mLock`.
     */
    [[nodiscard]] bool RejoinHoldsIssue(int& nextIssueBeat);

    /**
     * Added in our engine implementation (issue #275): this session still plays the
     * recording. Takes `mLock`.
     */
    [[nodiscard]] bool RejoinCatchingUp();

    /**
     * Added in our engine implementation (issue #275): beats a sim loaded from a save starts
     * past. Takes `mLock`.
     */
    [[nodiscard]] int RejoinSkippedBeats();

    /**
     * Added in our engine implementation: called when `mStreamCheck` has new findings (a stream that reached players
     * differently). Logs each and tells the user. With net_CheckOrderStreams 2 no later beat is made available.
     */
    void NoteDivergentOrders();

    /**
     * Added in our engine implementation (issue #717): something waits for a beat and didn't come through the driver,
     * a seat's order for example. The issue thread then issues one while the game stands, as after a driver's order.
     */
    void RequestBeat();

    /**
     * Added in our engine implementation (issue #717): puts a player out and asks for the beat that ends its orders, so
     * a game that stands hears of it too.
     */
    void EjectWithBeat(IClient& client);

    /**
     * Added in our engine implementation (issue #717): whether a beat was asked for since the last call.
     */
    [[nodiscard]] bool TakeBeatRequest() noexcept
    {
      return mBeatRequested.exchange(false);
    }

    /**
     * Added in our engine implementation (wld_PreciseSharedStart): a client's ready message was handled here (the local
     * client's own as it sends it); the time is kept for `EstimateSharedStartUs`.
     */
    void NoteClientReady(int clientIndex);

    /**
     * Added in our engine implementation (wld_PreciseSharedStart): the moment the last player's ready message left its
     * sender, on the steady clock in microseconds.
     */
    [[nodiscard]] std::int64_t EstimateSharedStartUs(bool logDetails = false);

    /**
     * Added in our engine implementation: whether `source` belongs to a client whose own acknowledgement disagreed with
     * the stream this client received from it (`CommandStreamCheck::ProvenAltered`).
     */
    [[nodiscard]] bool OrdersAlteredFrom(CommandSourceId source);

    /**
     * Added in our engine implementation (issue #719): the command sources of the players who take no part in lockstep.
     * A simulating player sends their orders in its own stream, so every client may speak for them, and a client that
     * is ejected doesn't end them. A source leaves the set when its own end is merged into the stream. Empty in every
     * other game.
     */
    BVIntSet mCarriedSources;

    /**
     * Added in our engine implementation (issue #720): the client that last spoke for each carried source in the merged
     * stream, -1 before anyone did. The simulating player that serves a carried player speaks for it, so this says who
     * serves whom, to every player. Read from any thread.
     */
    std::array<std::atomic<std::int8_t>, 256> mCarriedSpeaker;

    /**
     * Added in our engine implementation (issue #723): when set, a client that is ejected keeps its armies: its command
     * sources join `mCarriedSources` at the point of the stream where they would have ended, so the player can come
     * back as a carried one. Set before the game starts, on every player alike.
     */
    bool mEjectedStayCarried = false;

    /**
     * Added in our engine implementation (issue #723): the beat at whose dispatch a source became carried that way, 0
     * for none. The same on every player. Read from any thread.
     */
    std::array<std::atomic<std::int32_t>, 256> mBecameCarriedAtBeat;

    /**
     * Added in our engine implementation (issue #719): the source the local player's own messages go out under, as the
     * marshaller last announced it. `CarriedOrders` returns the stream to it.
     */
    CommandSourceId mLocalStreamSource{0xFF};

    /**
     * Added in our engine implementation (issue #717): `RequestBeat`, for the issue thread.
     */
    std::atomic<bool> mBeatRequested{false};

    /**
     * Added in our engine implementation (issue #719): the carried sources this player has ended itself. Their end is
     * merged some beats later, and until then nothing more is sent for them from here.
     */
    BVIntSet mCarriedEndedHere;

    /**
     * Added in our engine implementation (issue #721): how many of a carried player's orders are in the game at the
     * last dispatched beat, the same on every simulating player; -1 when this one doesn't know. Outside the sim's own
     * state: a player that starts to simulate later gets it with the roster. Read from any thread.
     */
    std::array<std::atomic<std::int64_t>, 256> mCarriedOrdersIn;

    /**
     * Added in our engine implementation (issue #721), with `mLock` held: the carried sources whose player has come to
     * another simulating player last. What it had sent here before is that player's to send again.
     */
    BVIntSet mCarriedElsewhere;

    /**
     * Added in our engine implementation (issue #721), with `mLock` held: how many times this player has said in the
     * stream that a carried player came to it, and hasn't played that yet. An earlier player's word is no news then.
     */
    std::array<std::int32_t, 256> mCarriedArriving{};

    /**
     * Issue #721, with `mLock` held: `client`'s stream had an empty turn under carried `source`.
     */
    void NoteCarriedArrival(const CClientBase& client, CommandSourceId source);

    /**
     * Issue #721: one more of carried `source`'s orders is in the game, or never will be.
     */
    void CountCarriedOrder(CommandSourceId source);

    /**
     * Issue #721: what `CarriedOrdersSettled` waits for: this player's beat, then each other player's.
     */
    struct SOrdersSettling
    {
      std::int32_t ownBeat = 0;
      std::vector<std::int32_t> peerBeats; // per client, -1 until it has played this player's beat
    };

    /**
     * Issue #721: the game's stream has carried player `source` at another simulating player. Takes `mLock`.
     */
    [[nodiscard]] bool CarriedElsewhere(CommandSourceId source);

    /**
     * Issue #721, once this player has said in the stream that a carried player came to it. Takes `mLock`.
     */
    [[nodiscard]] SOrdersSettling BeginOrdersSettling();

    /**
     * Issue #721: how many of carried player `source`'s orders are in the game, once no other simulating player can
     * put one in any more. Nothing before that, and a beat is asked for; -1 when this player doesn't know. Takes
     * `mLock`.
     */
    [[nodiscard]] std::optional<std::int64_t> CarriedOrdersSettled(CommandSourceId source, SOrdersSettling& settling);

    /**
     * Added in our engine implementation (issue #719): sets `mCarriedSources`, before the game starts. Takes `mLock`.
     */
    void SetCarriedSources(const BVIntSet& sources);

    /**
     * Added in our engine implementation (issue #725): a carried player that is being admitted as a simulating one.
     * Its kept seat is live again with no command source, and from `beat` on the seat's own stream carries `source`,
     * which then stops being a carried one. One at a time; seat -1 for none.
     */
    struct SSeatAdmission
    {
      std::int32_t seat = -1;
      CommandSourceId source = 0xFF;
      std::int32_t beat = 0;
    };
    SSeatAdmission mAdmission;

    /**
     * Added in our engine implementation (issue #725): the beat from which a source that was carried has been its own
     * seat's, 0 for none. The same on every player. Read from any thread.
     */
    std::array<std::atomic<std::int32_t>, 256> mBecameSimulatingAtBeat;

    /**
     * Added in our engine implementation (issue #725), with `mLock` held, on every simulating player alike when the
     * admission is announced: the kept seat of carried player `source` counts as a client again, with everything of
     * it through `beat - 1` taken as received and empty. False when the seat can't be admitted.
     */
    [[nodiscard]] bool AdmitSeat(std::int32_t seat, CommandSourceId source, std::int32_t beat);

    /**
     * Added in our engine implementation (issue #725): per seat, the carried command source it is kept for; -1 for a
     * simulating player's seat.
     */
    std::vector<std::int16_t> mSeatSource;

    /**
     * Issue #725, with `mLock` held: `seat` is kept for a player who is still carried, and may be asked for.
     */
    [[nodiscard]] bool TakeoverSeatOpen(std::int32_t seat) const;

    /**
     * Issue #725. Takes `mLock`: carried player `source` is being admitted to its seat, so nobody ends it as gone.
     */
    [[nodiscard]] bool TakeoverPending(CommandSourceId source);

    /**
     * Issue #725, with `mLock` held, on the player that sends the save: what the save doesn't hold of who plays, for
     * the player that takes the admitted seat. `ApplyTakeoverRoster` reads it there; false when it doesn't fit.
     */
    [[nodiscard]] std::vector<char> WriteTakeoverRoster() const;

    /**
     * Issue #725, with `mLock` held, once the game waits at the admitted seat's beat: false when a player that is
     * leaving still has beats to play from there on, which the seat's player has no copy of.
     */
    [[nodiscard]] bool TakeoverFitsLeavingPlayers() const;
    [[nodiscard]] bool ApplyTakeoverRoster(const char* data, std::size_t size);

    /**
     * Added in our engine implementation (issue #725), with `mLock` held: `seat` plays under `source` from `beat`,
     * and `source` is no carried one any more.
     */
    void GiveSeatItsSource(std::int32_t seat, CommandSourceId source, std::int32_t beat);

    /**
     * Added in our engine implementation (issue #719): while one lives, every message the local player's game sends
     * (`ProcessClients`) goes out under carried player `source`. Holds `mLock`, so the player's own orders wait: send
     * through `ProcessClients` or a marshaller of your own, never through the driver, which takes its own lock first.
     */
    class CarriedOrders
    {
    public:
      enum class EPurpose
      {
        Orders,
        /**
         * The player came to this simulating player: an empty turn, which tells the others.
         */
        Arrival,
      };

      CarriedOrders(CClientManagerImpl& manager, CommandSourceId source, EPurpose purpose = EPurpose::Orders);
      ~CarriedOrders();
      CarriedOrders(const CarriedOrders&) = delete;
      CarriedOrders& operator=(const CarriedOrders&) = delete;

      /**
       * False: `source` isn't a carried player's (any more), and what is sent would go out as the local player's own:
       * send nothing.
       */
      [[nodiscard]] bool Active() const noexcept
      {
        return mActive;
      }

      /**
       * Issue #721: one order of the player's that doesn't go into the game; it counts all the same.
       */
      void Skip();

      /**
       * The carried player has left the game: ends its source, as an ejected client's own source is ended.
       */
      void Terminate();

    private:
      CClientManagerImpl& mManager;
      CommandSourceId mSource;
      bool mActive{false};
    };
  };

  /**
   * Allocates and constructs one `CClientManagerImpl`.
   */
  CClientManagerImpl* CLIENT_CreateClientManager(
    std::size_t clientCount,
    INetConnector* connector,
    int gameSpeed,
    bool adjustableGameSpeed
  );

} // namespace moho

// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <optional>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "moho/net/CClientManagerImpl.h"
#include "moho/render/camera/VTransform.h"
#include "moho/sim/ISTIDriver.h"
#include "remote/ServerGameEnd.h"
#include "remote/SpeedLimit.h"
#include "remote/ViewCheck.h"
#include "remote/client/BeatClock.h"
#include "remote/client/BeatSynthesis.h"
#include "remote/client/CommandCookies.h"
#include "remote/client/GameTick.h"
#include "remote/client/InterpBuffer.h"
#include "remote/client/GuessRoute.h"
#include "remote/client/HostChecks.h"
#include "remote/client/OrderKeeper.h"
#include "remote/client/OwnUnitPredictor.h"
#include "remote/client/RemoteClientManager.h"
#include "remote/client/ServerConnect.h"
#include "remote/client/ServerLaneMeter.h"
#include "remote/client/ServerViewClient.h"
#include "remote/client/ShotLead.h"
#include "remote/client/StartOnce.h"
#include "remote/wire/OrdinalTable.h"

// Added in our engine implementation, server mode (plan WP2.8, WP11; research/WP11-network-client-map.md "Session
// start and the sim assumptions"): the driver of a game client in a server session, which has no sim. Every beat's
// `SSyncData` is rebuilt from the server's `View` messages (`CServerViewClient`); commands go to the server as the
// messages a lockstep client broadcasts (`CMarshaller`), in `ESeatMessage::Command` frames on the session's channel;
// the session is ready once this client has loaded, as the server holds the game until every player has (`Loaded`).
//
// What the server doesn't send yet stays empty in the packets (research map: session tables, poses, the lanes nobody
// sends). A command's cookie (`IssueCommand`'s return) is its running number (CommandCookies.h): the server's answer
// (`CommandAnswer`, the beat it went in) comes later and says which data holds it (`TakenCookie`, plan WP3.7).
//
// Plan WP10.9, WPR.14: the packets go to the session through a view buffer (InterpBuffer.h): the display is kept a
// few beats behind the newest view (`GetSimSpeed` steers the session's clock), and when the session's clock reaches a
// tick no view has come for, `HasSyncData` may make one up (BeatSynthesis.h: moving entities carried on, poses and
// everything else held); the real beat then comes as a catch-up beat with no display time of its own.

namespace moho
{
  class CAniPose;
  class CAniSkel;
  class CHeightField;
  struct REntityBlueprint;
  class CSimResources;
  class LaunchInfoBase;
  class RRuleGameRules;
  struct SParticleBuffer;
  struct SSTIArmyConstantData;
} // namespace moho

namespace LuaPlus
{
  class LuaState;
}

namespace scfa::remote::client
{
  struct SHostedEffectSpan;

  class CNetworkSimDriver final : public moho::ISTIDriver
  {
  public:
    /**
     * `rules`: the session's (`CWldSession::mRules`), which outlives the driver. The local client: the session's client
     * index, the player's uid and command source, as the launch info gives them.
     */
    CNetworkSimDriver(
      moho::RRuleGameRules& rules,
      const moho::LaunchInfoBase& launch,
      const char* playerName,
      int clientIndex,
      std::int32_t uid,
      unsigned int sourceId,
      const moho::CHeightField* heights
    );
    ~CNetworkSimDriver() override;

    void DisconnectClients() override;
    void ShutDown() override;
    moho::CClientManagerImpl* GetClientManager() override;
    void NoOp() override;
    void Dispatch() override;
    void IncrementOutstandingRequests() override;
    void DecrementOutstandingRequestsAndSignal() override;
    bool HasSyncData() override;
    void GetSyncData(moho::SSyncData*& outSyncData) override;
    HANDLE GetSyncDataAvailableEvent() override;
    double GetSimSpeed() override;
    void SetArmyIndex(int armyIndex) override;
    void SetGeomCams(const fa::vector<moho::GeomCamera3>& geoCams) override;
    void SetSyncFilterMaskA(const moho::SSyncFilterMaskBlock& block) override;
    void SetSyncFilterMaskB(const moho::SSyncFilterMaskBlock& block) override;
    void SetSyncFilterOptionFlag(bool value) override;
    void RequestPause(std::int32_t* outCommandCookie) override;
    void Resume(std::int32_t* outCommandCookie) override;
    moho::CmdId SingleStep() override;
    moho::CmdId
    CreateUnit(uint32_t armyIndex, const moho::RResId& id, const moho::SCoordsVec2& pos, float heading) override;
    moho::CmdId CreateProp(const char* id, const moho::math::Vector3f& loc) override;
    moho::CmdId DestroyEntity(moho::EntId entityId) override;
    moho::CmdId WarpEntity(moho::EntId entityId, const moho::VTransform& transform) override;
    moho::CmdId ProcessInfoPair(moho::EntId entityId, scfa::StrArg key, scfa::StrArg val) override;
    moho::CmdId IssueCommand(
      const moho::BVSet<moho::EntId, moho::EntIdUniverse>& entities,
      const moho::SSTICommandIssueData& data,
      bool clear
    ) override;
    moho::CmdId IssueFactoryCommand(
      const moho::BVSet<moho::EntId, moho::EntIdUniverse>& entities,
      const moho::SSTICommandIssueData& data,
      bool clear
    ) override;
    moho::CmdId IncreaseCommandCount(moho::CmdId id, int count) override;
    moho::CmdId DecreaseCommandCount(moho::CmdId id, int count) override;
    moho::CmdId SetCommandTarget(moho::CmdId id, const moho::SSTITarget& target) override;
    moho::CmdId SetCommandType(moho::CmdId id, moho::EUnitCommandType type) override;
    moho::CmdId SetCommandCells(
      moho::CmdId id,
      const scfa::core::FastVector<moho::SOCellPos>& cells,
      const moho::math::Vector3<float>& target
    ) override;
    moho::CmdId RemoveCommandFromUnitQueue(moho::CmdId id, moho::EntId unitId) override;
    moho::CmdId ExecuteLuaInSim(const char* lua, const LuaPlus::LuaObject& args) override;
    moho::CmdId LuaSimCallback(
      const char* fnName,
      const LuaPlus::LuaObject& args,
      const moho::BVSet<moho::EntId, moho::EntIdUniverse>& entities
    ) override;
    moho::CmdId ExecuteDebugCommand(
      const char* command,
      const moho::math::Vector3<float>& worldPos,
      uint32_t focusArmy,
      const moho::BVSet<moho::EntId, moho::EntIdUniverse>& entities
    ) override;
    /**
     * No sim on this side: null (`WEmitterWx` and the other callers check).
     */
    moho::Sim* ProcessEvents() override;
    void ReleaseInterlockRef() override;
    void RequestSaveGame(moho::ISaveRequest* request) override;
    void
    DrawNetworkStats(moho::CD3DPrimBatcher* batcher, float anchorX, float anchorY, float scaleX, float scaleY) override;
    [[nodiscard]] moho::CmdId TakenCookie(std::int32_t beat) override;

    [[nodiscard]] const CServerViewClient* Views() const noexcept
    {
      return mViews.get();
    }

  private:
    /**
     * One message from the server for the session, read from the link at `arrival`.
     */
    void Take(const std::vector<std::uint8_t>& message, const SMessageArrival& arrival);
    /**
     * Issue #190: the server's silence as the other players' quiet time, and the UI told once past 3 s.
     */
    void NoteServerQuiet();
    /**
     * The packet for one view: its entity lanes rebuilt, the beat's fields and its Lua `Sync` table (`lua`). `arrival`:
     * of the message that completed it, which the clocks go by (the decode thread's time is no lateness of the link).
     */
    void QueueView(const SViewMessage& view, std::span<const std::uint8_t> lua, const SMessageArrival& arrival);
    /**
     * Views whose beat's `LuaSync` has come, or that the next beat's view proves won't come, become packets. The first
     * `waitFor` of them wait for the decode thread; after those, one that it still has stays for the next call.
     */
    void ReleaseViews(std::size_t waitFor = 0u);
    /**
     * Added in our engine implementation (issue #721): the server's check of the beat just applied against the frames
     * held; frames that differ are asked for whole.
     */
    void CompareWithCheck(const SViewCheck& check);
    /**
     * Added in our engine implementation (issue #721): the player is told when two hosts of this game differ.
     */
    void NoteHostsDiffer();
    /**
     * The server's tables by name (`ContentNames`) into the views; said once when they differ from the client's.
     */
    void UseServerContent(const wire::SContentTables& tables);
    /**
     * Sends one command message (`CMarshaller` built it) as a `Command` frame.
     */
    void SendCommandFrame(moho::CMessage& message);
    /**
     * A queued order the player changes or takes back (`only`: for that unit alone): the frame sent next takes the
     * units that hold it off what was predicted for them, so none is driven on to a place it isn't sent to any more.
     */
    void TakeOffPrediction(moho::CmdId id, std::optional<std::uint32_t> only = std::nullopt);
    /**
     * Issue #721: the orders `mOrders` has to go, as far as the link takes them.
     */
    void SendOrders();
    /**
     * Issue #721: the link has this session now (a message came over it).
     */
    void NoteOrderSession(std::uint32_t session);
    /**
     * Issue #721: the orders that get no answer, or a second one, leave or join the pairing.
     */
    void TakeOrderChange(const COrderKeeper::SChange& change);
    /**
     * Plan WP10.9: the view buffer's switches (`net_ClientInterp*`, `net_ClientExtrapolateBeats`), read live.
     */
    void ConfigureBuffer();
    /**
     * Tells the session how many waiting beats to take at once: none unless the display fell far behind them.
     */
    void UpdateCatchUp();
    /**
     * Plan WP10.9: a view's packet as the buffer stamps it: a catch-up beat gets no display time, and the first beat
     * with display time after made-up ones starts each entity from where the screen showed it.
     */
    void StampView(const SViewMessage& view, moho::SSyncData& packet, const SMessageArrival& arrival);
    /**
     * Added in our engine implementation: keeps a view's beams for the beats made up after it.
     */
    void KeepBeams(moho::SSyncData& packet);
    /**
     * Plan WP10.9: a made-up beat at `stamp`'s display tick, from what the client holds (BeatSynthesis.h).
     */
    void QueueSynthesized(const SBeatStamp& stamp);
    /**
     * docs/servers/CLIENT_SERVER.md "Own units on the client": a real view's own units into the predictor
     * (OwnUnitPredictor.h); units gone from the view are forgotten; issue #795: the view's path lane (wire/PathLane.h),
     * their routes.
     */
    void FeedPredictor(const moho::SSyncData& packet, std::span<const std::uint8_t> paths, bool ticked);
    /**
     * Where the screen will draw own unit `id` when `beat` is shown, the tick before and then (the hosted effects that
     * follow it read these, `CClientEffects::SetLead`); false for any other entity or a unit not led.
     */
    [[nodiscard]] bool
    EffectLead(std::uint32_t id, std::uint32_t beat, moho::VTransform& last, moho::VTransform& cur) const;
    /**
     * Issue #795: the route an own unit takes round what this client knows stands in the way, from the map's blocking
     * terrain and the structures it holds (PredictRoute.h), for the predictor's `RoutePlanner`.
     */
    void GuessRoute(
      std::uint32_t id,
      float fromX,
      float fromZ,
      float toX,
      float toZ,
      std::vector<std::array<float, 2>>& corners
    );
    /**
     * The packet the session takes now: the player's own units at the predictor's places.
     */
    void PredictOwnUnits(
      moho::SSyncData& packet,
      const SBeatStamp& stamp,
      const std::vector<SHostedEffectSpan>& effectSpans
    );
    /**
     * Issue #793: the units the beat erases or deletes leave the session's ids, with what was kept of them.
     */
    void ForgetSessionUnits(const moho::SSyncData& packet);
    /**
     * Led own units' poses placed where the predictor shows them, with the bones of the led beat when the view buffer
     * holds it (`led`: each unit's last and current shown transforms).
     */
    void LeadOwnPoses(
      moho::SSyncData& packet,
      const std::unordered_map<std::uint32_t, std::pair<moho::VTransform, moho::VTransform>>& led,
      bool advanced
    );
    struct SWalkClip;
    /**
     * docs/servers/CLIENT_SERVER.md "Own units on the client": own shots new while units are led start at the lead of
     * the led unit nearest to them (`offsets`), fading over net_ClientPredictShotsMs.
     */
    void LeadOwnShots(moho::SSyncData& packet, const std::vector<SLedOffset>& offsets, bool advanced);
    /**
     * docs/servers/CLIENT_SERVER.md "Own units on the client": a led walking unit's walk clip on `pose` (a copy of the
     * bones of the view at `dataBeat`, -1 when unknown, where the unit stood at `dataPos`).
     */
    void LeadWalk(
      std::uint32_t id,
      const moho::math::Vector3f& dataPos,
      std::int32_t dataBeat,
      const std::pair<moho::VTransform, moho::VTransform>& at,
      moho::CAniPose& pose
    );
    /**
     * `blueprint`'s walk clip bound to `skeleton`, null when it has none this client plays.
     */
    [[nodiscard]] SWalkClip* WalkClipOf(const moho::REntityBlueprint* blueprint, const moho::CAniSkel* skeleton);
    /**
     * The predictor's switches (`net_ClientPredict*`), read live.
     */
    void ConfigurePredictor();
    /**
     * How far past the newest view a command sent now goes in: the median of the last answers' leads.
     */
    [[nodiscard]] std::int32_t PredictLead() const;
    /**
     * Plan WP10.9: the view buffer's state to the network panel.
     */
    void RecordBuffer(double now) const;
    void LogSummary(const char* when) const;
    void LogEffects(const char* when, const SEffectApplyCounts& counts) const;
    /**
     * Plan WP11.4: chat for a roster client goes through the server; for this player's own client, straight to its UI.
     */
    void SendChat(int clientIndex, const scfa::MemBuffer<const char>& data);
    /**
     * A chat line the server relayed, from the client `senderIndex`, to the UI as a lockstep peer's would come.
     */
    void DeliverChat(int senderIndex, std::span<const std::uint8_t> payload);

    moho::RRuleGameRules& mRules;
    CRemoteClientManager mClientManager;
    moho::CMarshaller mMarshaller;
    std::int32_t mPausedByLogged = -1; // the last pause state logged
    double mPauseAskedAt = -1.0;       // when this client asked for a pause no view shows yet (-1: not waiting)
    std::uint64_t mBeatsNotMadeUp = 0; // frames the picture waited instead of making a beat up, a pause on its way
    std::unique_ptr<CServerViewClient> mViews;
    std::optional<wire::SContentTables> mServerContent; // `ContentNames` before `GameInfo`: taken when the views start

    CSpeedMeter mSpeedMeter; // plan WP10.7: what applying a view costs
    static constexpr int kNoFocusGranted = -1000;
    std::int32_t mUid = 0; // the server's uid for this player (issue #577: which save voter is this one)
    std::atomic<int> mFocusGranted{kNoFocusGranted}; // plan WP11.1: the army the server granted; none: GameInfo's
    int mFocusAsked = kNoFocusGranted; // issue #796: the army last asked of the server and not answered yet
    std::chrono::steady_clock::time_point mCamerasSentAt{};
    std::uint64_t mCamerasSent = 0;
    std::mutex mCameraLock;                 // plan WP9.3: `SetGeomCams` and the view's effects may differ in thread
    fa::vector<moho::GeomCamera3> mCameras; // the session's cameras, as `SetGeomCams` last gave them
    std::array<std::uint64_t, kServerLaneCount> mLaneBytes{}; // plan WP10.10: bytes taken by lane (EServerLane order)
    std::uint64_t mEffectLanesLogged = 0;                     // plan WP9.3: beats whose effects counts went to the log
    std::uint64_t mEffectSkipsLogged = 0;
    std::unique_ptr<LuaPlus::LuaState> mEmptySyncLua; // makes the `Sync` table's bytes for a view with no Lua lane
    std::vector<std::uint8_t> mEmptySync;
    /**
     * Every army's constants (index, names, civilian), as the sim's first packet gives them (`Sim::Sync`
     * `mNewGrids`), made from the launch's army setups; given with the first packet, which makes the session's armies.
     */
    std::vector<moho::SSTIArmyConstantData> mArmyConstants;
    bool mArmiesGiven = false;
    /**
     * The session's resource deposits (it takes them from every packet, and its map draws them): an empty set for a
     * packet the view client gave none (the session tables' deposits are the packets' from the first view on).
     */
    std::shared_ptr<moho::CSimResources> mResources;
    const moho::CHeightField* mSeedHeights = nullptr; // copied into the view client when it is made
    std::uint64_t mTablesBad = 0;
    std::uint64_t mRosters = 0;
    wire::SRoster mRosterTold; // the last one: what the player was told about others who fell out
    std::uint64_t mRostersBad = 0;
    std::uint64_t mChatSent = 0;
    std::uint64_t mChatReceived = 0;
    std::uint64_t mChatBad = 0;
    std::deque<std::unique_ptr<moho::SSyncData>> mPackets;
    /**
     * Plan WP10.9, WPR.14: the view buffer (InterpBuffer.h): each packet's stamp (in `mPackets`' order), what made-up
     * beats show (BeatSynthesis.h), and the fields of the last real packet a made-up one repeats.
     */
    CInterpBuffer mInterp;
    CBeatSynthesizer mSynth;
    CGameTick mGameTick;    // the packets' `mCurTick` and `mAdvanced` from the buffer's beat counts
    bool mStanding = false; // the last packet taken was of a beat the game stood in
    // docs/servers/CLIENT_SERVER.md "Own units on the client": the player's own units shown ahead (OwnUnitPredictor.h),
    // the move the next command frame carries (set while `IssueCommand` marshals it), the army whose units it leads,
    // and each led unit's data as the session last got it (a unit a packet doesn't update still gets its led place).
    COwnUnitPredictor mPredict;
    std::optional<COwnUnitPredictor::SSentCommand> mNextCommand;
    std::int32_t mPredictArmy = -1;
    struct SOwnDelivered;
    std::unique_ptr<SOwnDelivered> mOwnDelivered;
    std::int32_t mLeadHeld = -1;         // the lead own units are shown with (beats past the display); -1: none yet
    std::int32_t mLeadDrift = 0;         // display ticks the wanted lead stood above (+) or below (-) it in a row
    std::uint64_t mPosesLed = 0;         // led own units' poses placed where they are shown
    std::uint64_t mPosesAhead = 0;       // of them, with the bones of a view the display hasn't reached
    std::uint64_t mPosesStarted = 0;     // first led poses that went on from other bones, those the screen showed
    std::uint64_t mPosesEnded = 0;       // the data's poses after a lead that went on from other bones, the led pose's
    std::uint64_t mWalksLed = 0;         // of them, with their walk clip moved to the screen's steps (WalkPhase.h)
    std::uint64_t mWalksStarted = 0;     // of those, while the data's bones still stood
    std::uint64_t mShotsLed = 0;         // own shots that started at a led unit's lead
    std::uint64_t mLedMoved = 0;         // led poses placed a step on from the one shown before
    std::uint64_t mLedBonesStill = 0;    // of them, with every bone as the one shown before
    std::uint64_t mWalkLookupsEarly = 0; // walk clip lookups before the UI's Lua had the blueprints
    std::uint64_t mPredictLogged = 0;    // views when the predictor's counts last went to the log
    std::deque<SBeatStamp> mStamps;
    std::deque<std::vector<SHostedEffectSpan>> mEffectSpans; // parallel to `mPackets` / `mStamps`
    std::shared_ptr<const moho::SParticleBuffer> mLastBeams; // the newest view's beams (`KeepBeams`)
    std::int32_t mLastBeamsBeat = -1;                        // beat of `mLastBeams`, for keeping rebased beams in sync
    struct SCarried;
    std::unique_ptr<SCarried> mCarried;
    std::uint64_t mRealTaken = 0;    // real beats the session took
    double mFirstViewAt = -1.0;      // when the first view's packet was ready (the start's hold is bounded)
    std::int32_t mTargetLogged = -1; // the buffer's target as last logged
    std::uint64_t mTargetChangesLogged = 0;
    SInterpConfig mBufferSwitches; // the switches as last read
    bool mBufferConfigured = false;
    /**
     * Added in our engine implementation: the display is taking a backlog of views at once (`UpdateCatchUp`).
     */
    bool mCatchingUp = false;
    std::uint64_t mCatchUps = 0;
    /**
     * Views waiting for their beat's Lua lane (`LuaSync`, sent once the server's `Sync` for the beat is routed).
     */
    struct SPendingView
    {
      std::vector<std::uint8_t> message;
      std::uint32_t beat = 0;
      bool haveLua = false;
      std::vector<std::uint8_t> lua;
      std::optional<SViewCheck> check; // issue #721: the server's of this beat, which comes ahead of its `LuaSync`
      double readGap = 0.0;            // `SMessageArrival::readGap` of the view itself
      std::optional<SMessageArrival> complete; // when nothing more was to come for it; none: not yet

      /**
       * All of the beat was here with the message read at `arrival`; a later one changes nothing.
       */
      void CompleteAt(
        const SMessageArrival& arrival
      )
      {
        if (!complete) {
          complete = arrival;
          complete->readGap = std::max(arrival.readGap, readGap);
        }
      }
    };
    std::deque<SPendingView> mPendingViews;
    std::optional<std::uint32_t> mNewestView; // the beat of the last view taken
    CHeldViewCheck mHeldCheck;                // issue #721: the frames held against the server's checks
    std::map<std::uint32_t, std::vector<std::uint8_t>> mEarlyLua; // a `LuaSync` before its view (the pipeline)
    CStartOnce mStart;
    std::uint64_t mLuaMissing = 0;
    HANDLE mAvailable = nullptr;
    /**
     * Plan WP11.5 (#178): the server's beats as they arrive and as the session shows them, for the log's rates; the
     * display's pace (`GetSimSpeed`) is the view buffer's since plan WP10.9.
     */
    static constexpr std::int64_t kTargetBacklog = 1;
    CBeatClock mClock{kTargetBacklog};
    std::int32_t mLastBeat = -1;
    std::int32_t mServerBeat = -1;
    bool mShutDown = false;
    bool mServerQuietSaid = false;     // issue #190: this stretch of the server's silence was told to the UI
    CServerGameEndRule mServerGameEnd; // when the player reads that the server is gone for good
    bool mGameLeft = false;            // issue #190: the player ended their game (`SessionEndGame`, the score screen)
    std::uint64_t mViewsTaken = 0;
    std::uint64_t mViewsBad = 0;
    std::uint64_t mCommandsSent = 0;
    std::uint64_t mAnswers[3] = {};
    /**
     * Plan WP3.7 (#99): a command's UI edits last until the data shown is of the beat the server applies it in, which
     * its `CommandAnswer` tells later (`mCookies`). Each command sent also remembers the beat shown then; each answer
     * gives how far ahead of it the command went in (the predictor's lead, `PredictLead`).
     */
    CCommandCookies mCookies;
    std::deque<std::int32_t> mSentAtShown; // per command sent, unanswered: the beat shown when it went
    COrderKeeper mOrders;                  // issue #721: the orders not surely in the game yet
    std::deque<std::int32_t> mRecentLeads; // the last answers' beat minus beat shown at sending
    std::int32_t mLargestLead = 0;
    static constexpr std::size_t kLeadWindow = 32;
    std::uint64_t mLuaLanesBad = 0;
    std::uint64_t mPathLanesBad = 0; // issue #795: path lanes that didn't decode
    COwnRouteGuesser mGuesser;       // issue #795: the routes guessed for own units' orders (GuessRoute.h)
    std::uint64_t mLuaTablesLogged = 0;
  };

  /**
   * Plan WP2.8: this player's part of the server's launch, as the session starter worked it out.
   */
  struct SServerLaunch
  {
    std::string playerName;
    int clientIndex = -1;
    std::int32_t uid = 0;
    unsigned int source = 0;
  };

  /**
   * The session starter: the next session is a server session, this player's part of it as given.
   */
  void SetServerLaunch(const SServerLaunch& launch);
  /**
   * A server session's launch was set: `WLD_DoLoading` makes the network driver, not a sim.
   */
  [[nodiscard]] bool HasServerLaunch() noexcept;
  /**
   * Added in our engine implementation (in-game launcher): the server session ended; the next session
   * is a lockstep one.
   */
  void ClearServerLaunch() noexcept;
  /**
   * `WLD_DoLoading`, in a server session: the driver, over the session's rules and its map's heights (may be null).
   */
  [[nodiscard]] moho::ISTIDriver* CreateServerSessionDriver(
    moho::RRuleGameRules& rules,
    const moho::LaunchInfoBase& launch,
    const moho::CHeightField* heights
  );
} // namespace scfa::remote::client

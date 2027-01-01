// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <new>
#include <optional>
#include <string>
#include <vector>

#include "legacy/thread/Condition.h"
#include "legacy/thread/Thread.h"
#include <memory>
#include <memory>
#include "scfa/core/containers/FastVector.h"
#include "scfa/core/containers/Rect2.h"
#include "scfa/core/streams/Stream.h"
#include "scfa/core/time/Timer.h"
#include "ISTIDriver.h"
#include "legacy/containers/AutoPtr.h"
#include "legacy/containers/Deque.h"
#include "legacy/containers/String.h"
#include "legacy/containers/Vector.h"
#include "lua/LuaScriptEnd.h"
#include "moho/command/CmdDefs.h"
#include "moho/command/SSTICommandConstantData.h"
#include "moho/command/SSTICommandVariableData.h"
#include "moho/entity/SSTIEntityVariableData.h"
#include "moho/misc/ISaveRequest.h"
#include "moho/audio/SAudioRequest.h"
#include "moho/net/Common.h"
#include "platform/Platform.h"
#include "SSyncFilter.h"

namespace moho
{
  template <class T>
  class Stats;

  class LaunchInfoBase;
  class CMarshaller;
  class CDecoder;
  struct REntityBlueprint;
  class StatItem;
  class CSimResources;
  class CDebugCanvas;

  /**
   * One replicated unit-variable update record queued by the `Unit` / `ReconBlip`
   * overrides of `SyncInterface` onto `SSyncData::mUnitUpdates`.
   *
   * The record embeds a full `SSTIUnitVariableData` payload, so its complete
   * definition (and that of `QueueUnitVariableUpdate`) lives in SimDriver.cpp,
   * where `moho/unit/core/Unit.h` is includable. Here it is only forward-declared
   * and stored behind the pointer-only `fa::vector<T>` lane, which does not
   * require a complete `T` because `SSyncData`'s ctor/dtor are out-of-line.
   */
  struct SUnitVariableUpdateEntry;
  struct SUnitHotUpdateEntry;
  struct SSTIUnitVariableData;
  struct RMeshBlueprint;
  struct SSTIArmyConstantData;
  struct SSTIArmyVariableData;
  struct SCamShakeParams;
  struct SDecalInfo;
  class CDebugCanvas;
  class CHeightField;
  class CSimResources;
  struct SCamFollowParams;
  struct SDesyncInfo;
  class CAniPose;
  struct SExtraUnitData;

  /**
   * One pose copy: the destination entity's id and a retained handle on the pose to apply. `cfunc_TryCopyPoseL` queues
   * it in `Sim::mPendingPoseCopies`, and `CWldSession::DoBeat` passes the pose to `UserEntity::SetPose`.
   */
  struct SEntityPoseUpdateEntry
  {
    EntId mEntityId = 0;
    std::shared_ptr<CAniPose> mPose;
  };

  /**
   * One pending allied-upgrade notification: the pre-upgrade (source) and
   * post-upgrade (destination) unit ids. Accumulated into
   * `Sim::mAllyUpgradeNotifications` by the `NotifyUpgrade` Lua
   * binding when the destination army is an ally, and drained into the lane
   * below by `Sim::Sync`.
   *
   * Defined here rather than in `Sim.h` for the same reason as the pose entry:
   * the swap needs both sides to name one type.
   */
  struct SUpgradeNotifyPair
  {
    std::int32_t mSourceId = 0;
    std::int32_t mDestId = 0;
  };

  struct SSyncPublishedCommandPacket
  {
    CmdId commandId = 0;
    std::int32_t reserved = 0;
    SSTICommandVariableData variableData{};
  };

  /**
   * Unit-create constant payload mirrored into `SSyncData::mNewUnits`.
   */
  struct SCreateUnitConstantData
  {
    std::uint8_t mBuildStateTag = 0;
    std::shared_ptr<Stats<StatItem>> mStatsRoot;
    std::uint8_t mFake = 0;
  };

  /**
   * One unit/recon create packet queued by `Entity::CreateInterface` overrides.
   */
  struct SCreateUnitParams : SCreateEntityParams
  {
    SCreateUnitConstantData mConstDat{};
  };

  /**
   * One replicated entity-variable update record queued by
   * `Entity::SyncInterface` onto `SSyncData::mEntityUpdates`.
   */
  struct SEntityVariableUpdateEntry
  {
    SEntityVariableUpdateEntry() = default;

    /**
     * Added in our engine implementation (`sim_SyncBuildOnce`): what a default record holds after
     * `mVariableData = data`.
     */
    SEntityVariableUpdateEntry(
      const EntId entityId,
      const SSTIEntityVariableData& data
    )
      : mEntityId(entityId)
      , mVariableData(data)
    {}

    /**
     * Added in our engine implementation (`sim_SyncBuildOnce`): the record of `entityId` whose
     * payload is assigned later.
     */
    SEntityVariableUpdateEntry(
      const EntId entityId,
      const SSTIEntityVariableData::SUnfilled unfilled
    )
      : mEntityId(entityId)
      , mVariableData(unfilled)
    {}

    EntId mEntityId = static_cast<EntId>(0xF0000000u); // EEntityIdSentinel::Invalid
    SSTIEntityVariableData mVariableData{};
  };

#if SCFA_ARCH_64BIT
  /**
   * Added in our engine implementation (sim_SyncEntityDelta, 64-bit): one record of
   * `SSyncData::mEntityHotUpdates`, 124 bytes where a whole `SEntityVariableUpdateEntry` is 272.
   */
  struct SEntityHotUpdateEntry
  {
    EntId mEntityId = 0;
    SSTIEntityHotData mData;
  };
#endif

  /**
   * How many elements the last beat's packet carried in each of its five large
   * lanes. `Sim` keeps one (`mSyncSizes`) and pre-sizes the next packet
   * from it.
   */
  struct SSyncSizes
  {
    std::int32_t mAudioRequests = 0;
    std::int32_t mArmyUpdates = 0;
    std::int32_t mEntityUpdates = 0;
    std::int32_t mUnitUpdates = 0;
    std::int32_t mCommandPackets = 0;
  };

  /**
   * Sync publication payload exchanged from sim thread to driver consumers.
   *
   * size/layout from FA `SSyncData` usage in publish/remove paths.
   */
  struct SSyncData
  {
    int32_t mCurBeat = 0;
    int32_t mFocusArmy = -1;
    int32_t mCurTick = 0;
    bool mAdvanced = false;
    scfa::Stream* mStream = nullptr;
    /**
     * Inline audio-request queue handed straight to
     * `IUserSoundManager::UpdateSoundRequests`, with eight inline requests.
     */
    scfa::core::FastVectorN<SAudioRequest, 8> mAudioRequests;
    fa::vector<SSTIArmyConstantData> mNewGrids;
    fa::vector<SSTIArmyVariableData> mArmyUpdates;
    fa::vector<SCreateEntityParams> mNewEntities;
    fa::vector<SCreateUnitParams> mNewUnits;
    fa::vector<SEntityVariableUpdateEntry> mEntityUpdates;
    fa::vector<SUnitVariableUpdateEntry> mUnitUpdates;
    fa::vector<EntId> mDeleteIds;
    fa::vector<EntId> mEraseIds;
    /**
     * Consumed by `CWldSession::DoBeat` as the new-command run (60-byte records).
     */
    fa::vector<SSTICommandConstantData> mPublishedCommandDescriptors;
    /**
     * Consumed by `CWldSession::DoBeat` as the command-update run (120-byte records).
     */
    fa::vector<SSyncPublishedCommandPacket> mPublishedCommandPackets;
    /**
     * Consumed by `CWldSession::DoBeat` as the delete-command id run.
     */
    fa::vector<CmdId> mPendingCommandEventRemovals;
    /**
     * Consumed by `CWldSession::DoBeat` as the erase-command id run.
     */
    fa::vector<CmdId> mPendingReleasedCommandIds;
    std::shared_ptr<void> mParticleBuffer;
    /**
     * Handed straight to `CDecalManager::AddDecals` / `RemoveDecals` by
     * `CWldSession::DoBeat`; the removal run carries decal handles, not
     * entity ids.
     */
    fa::vector<SDecalInfo> mAddDecals;
    fa::vector<std::uint32_t> mRemoveDecals;
    fa::vector<SCamShakeParams> mCamShakeParams;
    fa::vector<SCamFollowParams> mFollowCameras;
    /**
     * Allied-upgrade notifications for this beat. `Sim::Sync` swaps
     * `Sim::mAllyUpgradeNotifications` into this lane.
     * Previously declared `fa::vector<std::byte> mAuxiliaryVector17` and
     * described as "untouched by `CWldSession::DoBeat`"; the element type is
     * pinned by the swap's source, which is a
     * `fa::vector<SUpgradeNotifyPair>`.
     */
    fa::vector<SUpgradeNotifyPair> mAllyUpgradeNotifications;
    fa::vector<SEntityPoseUpdateEntry> mPoseUpdates;
    fa::vector<scfa::Rect2i> mPlayableRectUpdates;
    fa::vector<SDesyncInfo> mDesyncs;
    int32_t mPausedBy = -1;
    fa::string mSubmitArmyStats;
    bool mGameOver = false;
    bool mFogOfWar = false;
    std::shared_ptr<CHeightField> mTerrainUpdate;
    std::shared_ptr<CSimResources> mSimResources;
    fa::vector<fa::string> mPrintField;
    /**
     * Copied wholesale onto `CWldSession::mSyncExtraUnitData` by
     * `CWldSession::DoBeat` via `fa::vector<SExtraUnitData>::operator=`
     * (`legacy/containers/Vector.h`). Previously mistyped
     * `fa::vector<SyncInlineVector>`; see the field-level note on
     * `CWldSession::mSyncExtraUnitData` (`CWldSession.h`) for the full
     * citation-correction evidence.
     */
    fa::vector<SExtraUnitData> mSyncExtraUnitData;
    std::shared_ptr<CDebugCanvas> mTickDebugCanvas;
    std::shared_ptr<CDebugCanvas> mBeatDebugCanvas;
#if SCFA_ARCH_64BIT
    /**
     * Added in our engine implementation (sim_SyncUnitDelta): unit records that carry only what
     * changes from beat to beat (SUnitHotUpdateEntry, Unit.h); the client applies them after
     * mUnitUpdates.
     */
    fa::vector<SUnitHotUpdateEntry> mUnitHotUpdates;
    /**
     * Added in our engine implementation (sim_SyncEntityDelta): entity records that leave out the
     * members that change rarely (SEntityHotUpdateEntry); the client applies them after mEntityUpdates.
     */
    fa::vector<SEntityHotUpdateEntry> mEntityHotUpdates;
#endif

    /**
     * Initializes one sync-packet payload with zeroed scalar lanes and empty
     * legacy vector containers.
     */
    SSyncData();

    /**
     * Releases every owned sync-packet lane, including hidden publication vectors, shared debug/terrain handles, the
     * inline audio request queue, and the owned stream pointer.
     */
    ~SSyncData();

    /**
     * Returns the element counts of the five large lanes: the audio request fastvector (0x1C stride) and the
     * army (0x160), entity (0xD8), unit (0x238) and published command-packet (0x78) vectors.
     */
    [[nodiscard]] SSyncSizes GetSizes() const;

    /**
     * Reserves each of those five lanes to the given counts. `Sim::Sync` calls
     * it on the fresh packet with the previous beat's sizes.
     */
    void ReserveSizes(const SSyncSizes& sizes);

    void QueuePendingCommandEventRemoval(CmdId commandId);
  };

  /**
   * Added in our engine implementation (`wld_BeatAhead`): hears of every beat on the sim's thread, before the beat is
   * queued. Null where nothing draws.
   */
  extern std::atomic<void (*)(const SSyncData&)> gOnBeatSynced;

  /**
   * Appends one unit-create sync packet to `syncData->mNewUnits` and returns
   * a pointer to the stored element.
   */
  SCreateUnitParams* QueueCreateUnitParams(SSyncData* syncData, const SCreateUnitParams& params);

  /**
   * Appends one default `SEntityVariableUpdateEntry` to `syncData->mEntityUpdates`, then overwrites the record's entity
   * id and assignment-copies the supplied variable payload into it, returning a pointer to the stored element.
   */
  SEntityVariableUpdateEntry*
  QueueEntityVariableUpdate(SSyncData* syncData, EntId entityId, const SSTIEntityVariableData& variableData);

  /**
   * Appends one default `SUnitVariableUpdateEntry` to `syncData->mUnitUpdates` (header word 0xF0000000 in `mEntityId` +
   * default-constructed `SSTIUnitVariableData`).
   */
  SUnitVariableUpdateEntry*
  QueueUnitVariableUpdate(SSyncData* syncData, EntId entityId, const SSTIUnitVariableData& variableData);

  /**
   * Sets the trailing recon-flag word (`SUnitVariableUpdateEntry::mReconFlags`) on a queued unit-update record.
   */
  void SetUnitUpdateReconFlags(SUnitVariableUpdateEntry* entry, std::int32_t reconFlags) noexcept;

  /**
   * Paged deque of pending sync-data payload pointers, matching a
   * `boost::ptr_deque<SSyncData>` binding over `std::deque<SSyncData*>`.
   *
   * This is exactly an `fa::deque<SSyncData*>`, NOT a flat
   * single-array ring buffer; every live element sits behind a `_Map`
   * page-pointer lookup, exactly like every other `fa::deque<T>` user in this
   * codebase.
   */
  struct SSyncDataQueue
  {
    fa::deque<SSyncData*> mSyncdat; // binary field name

    ~SSyncDataQueue();

    bool Empty() const;
    [[nodiscard]] uint32_t Size() const noexcept
    {
      return static_cast<uint32_t>(mSyncdat.size());
    }
    void PushBack(SSyncData* data);
    SSyncData* PopFront();

    /**
     * Destroys and null-clears every live payload currently queued, walking the deque's real page/lane storage via its
     * iterators.
     */
    void DrainLiveRingBufferRange() noexcept;

    void ClearAndDelete();
  };

  /**
   * Pops the front element off the sync-data queue, transfers ownership to the caller, and throws
   * `boost::bad_ptr_container_operation` with the message "'pop_front()' on empty container" when the queue is empty.
   */
  [[nodiscard]] SSyncData* PopFrontSSyncDataPtrDeque(SSyncDataQueue& queue);

  enum class EDriverState : int32_t
  {
    Startup = 0,
    Ready = 1,
    Dispatching = 2,
    WaitingForMainThread = 3,
    Stopped = 4,
    Failed = 5,
  };

  /**
   * Concrete simulation-thread driver.
   *
   * Size:    0x230
   */
  class CSimDriver final : public ISTIDriver
  {
  public:
    /**
     * Initializes driver state, synchronization primitives, marshaller, and startup thread state.
     */
    CSimDriver(
      fa::auto_ptr<scfa::Stream> stream,
      fa::auto_ptr<CClientManagerImpl> clientManager,
      const std::shared_ptr<LaunchInfoBase>& launchInfo,
      uint32_t commandSourceId
    );

    /**
     * Performs full shutdown and releases all owned resources.
     */
    ~CSimDriver() override;

    /**
     * Added in our engine implementation (issue #575): the launch the driver was made with, kept after the driver
     * drops its own once the sim is built.
     */
    [[nodiscard]] std::shared_ptr<LaunchInfoBase> GetLaunchInfo() const;

    /**
     * Slot order matches ISTIDriver; addresses here are CSimDriver override entrypoints.
     */
    void DisconnectClients() override;
    void ShutDown() override;
    CClientManagerImpl* GetClientManager() override;
    void NoOp() override;
    void Dispatch() override;
    void IncrementOutstandingRequests() override;
    void DecrementOutstandingRequestsAndSignal() override;
    bool HasSyncData() override;
    void GetSyncData(SSyncData*& outSyncData) override;
    HANDLE GetSyncDataAvailableEvent() override;
    double GetSimSpeed() override;
    void SetArmyIndex(int armyIndex) override;
    /**
     * Updates pending focus army without lock/event side effects.
     */
    void SetPendingFocusArmyRaw(std::int32_t focusArmy) noexcept;
    void SetGeomCams(const fa::vector<GeomCamera3>& geoCams) override;
    void SetSyncFilterMaskA(const SSyncFilterMaskBlock& block) override;
    void SetSyncFilterMaskB(const SSyncFilterMaskBlock& block) override;
    void SetSyncFilterOptionFlag(bool value) override;
    void RequestPause(std::int32_t* outCommandCookie = nullptr) override;
    void Resume(std::int32_t* outCommandCookie = nullptr) override;
    CmdId SingleStep() override;
    CmdId CreateUnit(uint32_t armyIndex, const RResId& id, const SCoordsVec2& pos, float heading) override;
    CmdId CreateProp(const char* id, const moho::math::Vector3f& loc) override;
    CmdId DestroyEntity(EntId entityId) override;
    CmdId WarpEntity(EntId entityId, const VTransform& transform) override;
    CmdId ProcessInfoPair(EntId entityId, scfa::StrArg key, scfa::StrArg val) override;
    CmdId
    IssueCommand(const BVSet<EntId, EntIdUniverse>& entities, const SSTICommandIssueData& data, bool clear) override;
    CmdId IssueFactoryCommand(
      const BVSet<EntId, EntIdUniverse>& entities,
      const SSTICommandIssueData& data,
      bool clear
    ) override;
    CmdId IncreaseCommandCount(CmdId id, int count) override;
    CmdId DecreaseCommandCount(CmdId id, int count) override;
    CmdId SetCommandTarget(CmdId id, const SSTITarget& target) override;
    CmdId SetCommandType(CmdId id, EUnitCommandType type) override;
    CmdId SetCommandCells(
      CmdId id,
      const scfa::core::FastVector<SOCellPos>& cells,
      const moho::math::Vector3<float>& target
    ) override;
    CmdId RemoveCommandFromUnitQueue(CmdId id, EntId unitId) override;
    CmdId ExecuteLuaInSim(const char* lua, const LuaPlus::LuaObject& args) override;
    CmdId LuaSimCallback(
      const char* fnName,
      const LuaPlus::LuaObject& args,
      const BVSet<EntId, EntIdUniverse>& entities
    ) override;
    CmdId ExecuteDebugCommand(
      const char* command,
      const moho::math::Vector3<float>& worldPos,
      uint32_t focusArmy,
      const BVSet<EntId, EntIdUniverse>& entities
    ) override;
    Sim* ProcessEvents() override;
    void ReleaseInterlockRef() override;
    void RequestSaveGame(ISaveRequest* request) override;
    void DrawNetworkStats(CD3DPrimBatcher* batcher, float anchorX, float anchorY, float scaleX, float scaleY) override;

    /**
     * Added in our engine implementation (dedicated-server plan WPL.4): the body of DrawNetworkStats, defined with the
     * client's drawing code in moho/sim/SimDriverNetworkStats.cpp.
     */
    void DrawNetworkStatsPanel(CD3DPrimBatcher* batcher, float anchorX, float anchorY, float scaleX, float scaleY);

    /**
     * Added in our engine implementation: one player's link as the net graph reads it (beats relative to ours).
     */
    struct SNetGraphPeer
    {
      int mClient = 0; // 0-based, as the client manager counts
      std::string mName;     // as the lobby shows it: a long or taken name is changed there
      std::int32_t mUid = 0; // the player's id, which is also the id of the link to them (SNetlinkPeerInfo::id)
      bool mEjecting = false;
      float mPingMs = 0.0f;
      int mMaxSpeed = 0;
      int mData = 0;   // beats of this player's orders past our last dispatched beat
      int mBehind = 0; // beats this player's dispatch trails ours
      int mAvail = 0;  // beats this player has and has not dispatched
    };

    /**
     * Added in our engine implementation: the lockstep numbers the net graph (net_Graph) samples each beat.
     */
    struct SNetGraphSample
    {
      int mBeat = 0; // the last beat dispatched
      int mPending = 0;
      int mReady = 0;
      int mQueued = 0;
      float mSimStepMs = 0.0f;
      int mTopSpeed = 0;
      int mWantedSpeed = 0;
      int mRealSpeed = 0;
      int mWaitKind = 0; // 0 nothing, 1 readiness, 2 data, 3 ack
      int mWaitBeat = 0;
      std::vector<int> mWaitFor; // 0-based clients the sim waits for
      int mLocalClient = -1;
      std::vector<SNetGraphPeer> mPeers;
    };

    /**
     * Added in our engine implementation: fills `out` with what DrawNetworkStatsPanel shows, as numbers.
     */
    void TakeNetGraphSample(SNetGraphSample& out);

    /**
     * Added in our engine implementation: `sleepMilliseconds` lets shutdown poll the stopping thread faster.
     */
    DWORD PerformNextEvent(DWORD sleepMilliseconds = 100);

    // ---- diagnostics-only readouts (crash report section; no behaviour) ----
    [[nodiscard]] int32_t DiagDispatchBeat() const
    {
      return mDispatchBeat;
    }
    [[nodiscard]] int32_t DiagNextIssueBeat() const
    {
      return mNextIssueBeat;
    }
    [[nodiscard]] EDriverState DiagDriverState() const
    {
      return mState;
    }

    /**
     * Added in our engine implementation (headless, plan WPR.12): the sim, read-only. headless reads a beat's checksum
     * from `Sim::mSimHashes` after taking that beat's packet off the queue.
     */
    [[nodiscard]] const Sim* GetSimForReplayCheck() const noexcept
    {
      return mSim.get();
    }

    /**
     * Added in our engine implementation (multiplayer saves, issue #575): saves the sim once exactly `dispatchBeat`
     * beats have run (`mDispatchBeat`), the same count on every player's machine.
     */
    void RequestSaveGameAtBeat(ISaveRequest* request, int32_t dispatchBeat);

    /**
     * Added in our engine implementation (issue #580): as `RequestSaveGameAtBeat`, but saved before the first dispatch
     * for which `when(mDispatchBeat)` says yes; asked under `mLock` before each dispatch.
     */
    void RequestSaveGameWhen(ISaveRequest* request, std::function<bool(int32_t dispatchBeat)> when);

    /**
     * Added in our engine implementation (issue #575): calls `fn` with the next beat this client will issue, under
     * the lock the issue thread holds while it sends beats, so whatever `fn` sends leaves before any later beat.
     */
    template <class Fn>
    void WithIssueBeat(
      Fn&& fn
    )
    {
      fa::mutex::scoped_lock lock(mLock);
      fn(mNextIssueBeat.load(), mDispatchBeat.load());
    }

  private:
    friend struct SimDriverTestAccess; // tests/server/StandingGameTests.cpp

    /**
     * Runs one dispatch beat, then executes sync publication and sim-rate sampling.
     */
    void ExecuteDispatchStepLocked(fa::mutex::scoped_lock& lock);
    /**
     * Unlocks the driver mutex, runs one `Sim::Sync` publish pass, relocks,
     * verifies historical checksums when available, and enqueues the sync packet.
     */
    void FinalizeSyncDispatchLocked(fa::mutex::scoped_lock& lock);

    /**
     * Body of the driver's "Issue" thread. Beats the client manager, works out how far ahead of the executed beat it
     * may issue - from the negotiated sim rate, or from what the other clients have queued when the sim is blocked.
     */
    void ThreadRun();

    /**
     * Body of the bootstrap thread. Builds the simulation from the launch info, wires the command stream through a
     * fresh decoder, starts the issue thread, publishes the opening sync the frame machine waits on.
     */
    void ThreadCreateSim();

    void MarkFirstConnectionActivityLocked();
    /**
     * Queries the client-manager available beat lane and promotes `mState` to `Dispatching` when the available beat has
     * reached `mDispatchBeat`.
     */
    void PromoteToDispatchingWhenBeatAvailable(int beatQuerySeed);
    /**
     * Stores one driver-state lane and notifies all waiters on `mStateChanged`.
     */
    void SetStateAndNotify(EDriverState state);
    void PreparePendingSaveRequestLocked(fa::mutex::scoped_lock& lock);

    /**
     * Added in our engine implementation (issue #575): queues a `RequestSaveGameAtBeat` request once its beat has
     * come. Under `mLock`.
     */
    void PromoteBeatSaveLocked();

    /**
     * Added in our engine implementation (issue #1336): makes the first of the saves that wait for another one to end
     * the driver's pending one, when it has none.
     */
    void PromoteWaitingSaveLocked();
    /**
     * Local source-side adapter for removed out-param command-cookie returns.
     */
    static void JoinAndDeleteThread(fa::thread*& thread);

  private:
    /**
     * The five owners below are smart pointers, not raw ones. `~CSimDriver`'s
     * body ends after the two `CloseHandle`s. The constructor's unwind funclets
     * destroy the same members through their smart-pointer destructors when a
     * later initialiser throws.
     */
    std::unique_ptr<Sim> mSim;
    fa::auto_ptr<CClientManagerImpl> mClientManager;
    fa::auto_ptr<scfa::Stream> mStream;
    std::shared_ptr<LaunchInfoBase> mLaunchInfo;
    uint32_t mCommandSourceId = 0;
    int32_t mLastDequeuedBeat = -1;
    /**
     * `mDispatchBeat`, `mNextIssueBeat` and `mState` change only with `mLock` held; the Diag readouts take no lock.
     */
    std::atomic<int32_t> mDispatchBeat = 1;
    /**
     * The next beat the issue thread will hand to the marshaller. The command
     * methods hand this same number back to their caller as the "cookie" for
     * the command they just issued - it is the beat that command lands on.
     */
    std::atomic<int32_t> mNextIssueBeat = 1;
    std::unique_ptr<CMarshaller> mMarshaller;
    std::unique_ptr<CDecoder> mDecoder;
    /**
     * Constructed and destroyed in place: `boost::mutex::mutex`, `~mutex`.
     */
    fa::mutex mLock;
    fa::thread* mSimThread = nullptr;
    int32_t mOutstandingRequests = 1;
    scfa::time::Timer mTimer;
    HANDLE mConnectionEvent = nullptr;
    /**
     * Compiler-inserted alignment before 8-byte cycle timestamp.
     */
    int64_t mLastSyncCycleTime = 0;
    bool mStopSimThread = false;
    /**
     * Compiler-inserted alignment before 8-byte cycle timestamp.
     */
    int64_t mFirstCommandCycleTime = 0;
    bool mSimBusy = false;
    /**
     * Compiler-inserted alignment before pointer.
     */
    fa::thread* mCreateSimThread = nullptr;
    bool mStopCreateSimThread = false;
    /**
     * Compiler-inserted alignment before boost::condition.
     */
    fa::condition mStateChanged;
    std::atomic<EDriverState> mState = EDriverState::Startup;
    SSyncDataQueue mSyncDataQueue;
    HANDLE mSyncDataAvailableEvent = nullptr;
    bool mInterlockedMode = false;
    /**
     * Compiler-inserted alignment before int32.
     */
    int32_t mInterlockRefCount = 0;
    SSyncFilter mPendingSyncFilter;
    SSyncFilter mActiveSyncFilter;
    ISaveRequest* mSaveGameRequest = nullptr;
    bool mWantsToSave = false;
    /**
     * Compiler-inserted alignment before 4-byte aligned flag group.
     */
    alignas(4) bool mSaveRequestUsesSuggestedName = false;
    /**
     * Compiler-inserted alignment before string.
     */
    fa::string mPendingSaveName;
    NetSpeeds mSimSpeedSamples;
    int32_t mCurrentSimRate = 10;

  public:
    /**
     * Added in our engine implementation (issue #720): no carried player limits the speed this player reports.
     */
    static constexpr int32_t kNoCarriedSpeedLimit = 0x7FFFFFFF;

    /**
     * Added in our engine implementation (issue #720): the lowest speed the carried players this player hosts can show
     * the game at. The speed this player reports to the lockstep game is never above it, so the game paces to them as
     * it paces to a slow simulating player. Any thread.
     */
    void SetCarriedSpeedLimit(
      const int32_t limit
    ) noexcept
    {
      mCarriedSpeedLimit.store(limit, std::memory_order_relaxed);
    }

    /**
     * Added in our engine implementation: asks the sim's threads to stop, and says whether they have. A beat goes to
     * its end first; a script that holds one for too long is ended (SIM_SetScriptPatience). `ShutDown` waits until it
     * says so, and a window that wants to go on drawing asks once a frame instead (SIM_StopStep).
     */
    [[nodiscard]] bool StopStep();
    [[nodiscard]] double StopSeconds() const noexcept
    {
      return mStopSeconds;
    }
    /**
     * Added in our engine implementation: the network's part of a wait for the sim.
     */
    void BeatClients();

  private:
    std::atomic<int32_t> mCarriedSpeedLimit{kNoCarriedSpeedLimit};
    int32_t mReportedSimRate = 10; // what the lockstep game was last told (`CLIMSG_IntParam`)
    lua::script_end::SWish mEndScripts;
    std::optional<lua::script_end::Request> mEndRequest; // while the sim's scripts have to end
    double mStopSeconds = 0.0;                           // since the first StopStep
    std::int64_t mStopLook = 0;                          // the last one's time
  };

  /**
   * Added in our engine implementation (issue #779): called before a game's session or the lobby's map prefetch loads
   * anything and when the app shuts down, when set. The sim-speed probe (headless/SimProbe.h) sets it to stop its sim.
   */
  extern void (*gStopBackgroundSim)();

  /**
   * Added in our engine implementation: when set, called at the end of the game to end the speed predictions.
   */
  extern void (*gStopSpeedPredictions)();

  /**
   * Factory that transfers stream/client ownership and returns a new `CSimDriver`.
   */
  ISTIDriver* SIM_CreateDriver(
    CClientManagerImpl* clientManager,
    scfa::Stream* stream,
    const std::shared_ptr<LaunchInfoBase>& launchInfo,
    uint32_t commandSourceId
  );

  /**
   * Added in our engine implementation: one step of a stop that nothing waits for. The first asks the sim behind
   * `driver` to stop; true once its threads have, or when it has none here. `ShutDown` then takes no time to speak of.
   * `seconds`, when given, is how long the stop has taken so far.
   */
  [[nodiscard]] bool SIM_StopStep(ISTIDriver* driver, double* seconds = nullptr);

  /**
   * Added in our engine implementation: how long a sim that has to stop may go on before its scripts are ended
   * (LuaScriptEnd.h). A minute, as a server or a replay run still reads what the last beat gives; a player's program
   * takes less.
   */
  void SIM_SetScriptPatience(double seconds);

  /**
   * Added in our engine implementation: what happens to a sim that doesn't stop, not even its scripts: after `seconds`
   * the program calls `giveUp`, which doesn't return. Two minutes and an error window when nobody says otherwise, and
   * never less than two minutes while a save is being written.
   */
  void SIM_SetStopLimit(double seconds, void (*giveUp)());

  /**
   * Added in our engine implementation: takes back what a beat that ended with an error left with the sim workers: they
   * must be free, and off the sim's objects, before anything else uses either. On the thread that ran the beat.
   */
  void SIM_EndBrokenBeat(Sim& sim) noexcept;

  /**
   * Added in our engine implementation: the places of a beat that `sim_BreakIn` names for `sim_BreakAtBeat`.
   */
  enum class EBreakPlace : std::uint8_t
  {
    UnitMoves,   // the units' moves, work is out on the sim workers
    Radar,       // the radar phase on the sim thread, work is out on the sim workers
    RadarWorker, // a piece of the radar phase's work, once a worker has one, or without workers the sim thread
  };

  /**
   * Added in our engine implementation (sim_BreakAtBeat): ends or holds this beat on purpose, when it is the one and
   * `place` the one that `sim_BreakIn` names. A beat may give the radar's workers nothing: then the next one that does.
   */
  void SIM_BreakAtBeat(std::int32_t beat, EBreakPlace place);

  /**
   * Added in our engine implementation: why a driver's sim never gives another beat.
   */
  enum class EDriverFailure : std::uint8_t
  {
    None,
    NoThread, // the system refused a thread it needs
    Error,    // making the sim, or one of its beats, ended with an error
  };

  /**
   * Added in our engine implementation: whether the sim behind `driver` failed, and into `why`, when given, the error's
   * text. `SIM_CreateDriver` returns a driver also when its first thread is refused, so its owner asks this. Any
   * thread.
   */
  [[nodiscard]] EDriverFailure SIM_DriverFailure(const ISTIDriver* driver, std::string* why = nullptr);

  /**
   * Added in our engine implementation: how the issue thread of the driver created next paces
   * beats. Set by the session right before `SIM_CreateDriver`.
   * - Network: the original pacing, for every session with network peers (players or observers).
   * - Replay: a replay; `sim_ReplayLead` applies.
   * - Local: one human client and no network connector (a single-player skirmish or campaign);
   *   `sim_LocalLead` applies.
   */
  enum class ESimSessionPacing : std::uint8_t
  {
    Network,
    Replay,
    Local,
  };

  void SIM_SetSessionPacing(ESimSessionPacing pacing) noexcept;

  /**
   * Added in our engine implementation (game server): keep issuing beats while the sim is paused. A lockstep client
   * waits for some player's beat there, as any command of a player comes with one.
   */
  void SIM_SetIssueWhilePaused(bool issue) noexcept;

  /**
   * Added in our engine implementation: the value `SIM_SetIssueWhilePaused` set last.
   */
  [[nodiscard]] bool SIM_IssueWhilePaused() noexcept;

  /**
   * Added in our engine implementation: the pacing `SIM_SetSessionPacing` last
   * set.
   */
  [[nodiscard]] ESimSessionPacing SIM_GetSessionPacing() noexcept;

  /**
   * Added in our engine implementation: the rate the sim last measured it can hold, from its median
   * beat time, whatever the pacing. 1.0 is speed +0 (100 ms a beat); 0 before its first measure.
   */
  [[nodiscard]] float SIM_GetMeasuredGameRate() noexcept;

  /**
   * Added in our engine implementation: user-side console variables. Outside network sessions the
   * issue thread keeps this many beats issued beyond the last one the main thread has taken off
   * the sync queue (on top of the original rate schedule, see `sim_LeadOnSchedule`), so the sim
   * computes the next beats while the frame renders. The requested speed still holds: the main
   * thread drains the queue on its own clock. 0 restores the original pacing.
   * - `sim_ReplayLead` (replays, default 10): a replay issues no commands, so the lead only
   *   changes how fast it plays, never what it computes.
   * - `sim_LocalLead` (single player, default 2): a command still lands on the next issued beat,
   *   so a larger lead would delay the player's orders by that many beats; keep it small.
   */
  extern int sim_ReplayLead;
  extern int sim_LocalLead;

  /**
   * Added in our engine implementation: user-side console variable, used while a lead applies. 1
   * (default): the issue thread keeps the original rate schedule, run that many beats ahead, so
   * beats keep coming at the requested rate between frames. 0: only the fixed lead past the last
   * dequeued beat, which lets a frame take at most about that many beats and caps the session at
   * lead x frame rate.
   */
  extern int sim_LeadOnSchedule;

  /**
   * Added in our engine implementation: user-side console variables for the display-clock skew correction.
   * - `wld_SkewCorrection` (default 0): 1 announces it to the other players (`net_PeerFeatures`); in
   *   a network game where all of them announce it, `GetSimSpeed` returns how many beats the beat on
   *   screen is ahead of real time (negative when behind), measured tick by tick from the first
   *   tick on screen with paused time left out. `WLD_GetSimRate` then runs the display clock at
   *   `wld_SkewRateAdjustBase^-skew`, within [1 / `wld_SkewRateAdjustMax`, `wld_SkewRateAdjustMax`].
   *   It changes when beats are issued, never what the sim computes.
   * - `wld_SkewMaxLag` (default 2 s): the skew is clamped to this much real time either way.
   * - `wld_SkewLog` (default 0): log the drift every this many seconds.
   * - `wld_PreciseSharedStart` (default 1): in a network session the count is measured against the
   *   moment the last player's ready message left its sender (`CClientManagerImpl::EstimateSharedStartUs`),
   *   which every player times alike, so every player's screen keeps to one schedule; 0 counts
   *   from this client's own first tick on screen, as outside network sessions.
   * - `wld_ReadyAfterFirstFrame` (default 1): this client's ready message waits for the first frame of
   *   the game interface to be drawn; 0 sends it before that frame.
   * - `wld_GraphicsWait` (default 60 s): the loading screen stays until the pipelines known from earlier games are
   *   built, and the ready message (with `wld_ReadyAfterFirstFrame`) waits for a frame whose draws all had theirs,
   *   each at most this long.
   */
  extern int wld_SkewCorrection;
  extern float wld_SkewMaxLag;
  extern int wld_SkewLog;
  extern int wld_PreciseSharedStart;
  extern int wld_ReadyAfterFirstFrame;
  extern float wld_GraphicsWait;

  /**
   * Added in our engine implementation: while a lead paces the session (see above), the sim's measured speed (game time
   * per real time, from its median beat cost) before it is rounded down to a whole rate step; 0 otherwise.
   */
  [[nodiscard]] float SIM_GetLeadSimSpeedEstimate() noexcept;

  /**
   * Added in our engine implementation (dedicated-server plan WPL.4):
   * CSimDriver::DrawNetworkStatsPanel for CSimDriver::DrawNetworkStats.
   * moho/sim/SimDriverNetworkStats.cpp (client) sets it during static initialisation;
   * without a client there is nothing to draw on.
   */
  using SimDriverNetworkStatsDrawHook =
    void (*)(CSimDriver& driver, CD3DPrimBatcher* batcher, float anchorX, float anchorY, float scaleX, float scaleY);
  extern SimDriverNetworkStatsDrawHook sSimDriverNetworkStatsDraw;

  /**
   * Added in our engine implementation (issue #797 follow-up): one line of a text panel and its colour (ARGB).
   */
  struct SNetworkStatsLine
  {
    std::string text;
    std::uint32_t color = 0xFFFFFFFFu;
  };
  /**
   * Added in our engine implementation (issue #797 follow-up): the network stats panel of a game on our servers, as
   * lines of text in the same box, font and corner as the lockstep panel. Set with the hook above; null without a
   * client.
   */
  using NetworkStatsLinesDrawHook = void (*)(
    CD3DPrimBatcher* batcher,
    float anchorX,
    float anchorY,
    float scaleX,
    float scaleY,
    const std::vector<SNetworkStatsLine>& lines
  );
  extern NetworkStatsLinesDrawHook sNetworkStatsLinesDraw;

} // namespace moho

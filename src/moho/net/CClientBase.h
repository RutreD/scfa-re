// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "scfa/core/containers/String.h"
#include "scfa/core/streams/PipeStream.h"
#include "IClient.h"
#include "moho/command/CmdDefs.h"
#include "moho/containers/BVIntSet.h"
#include "moho/sim/SSyncFilter.h"
#include "platform/Platform.h"

namespace moho
{
  class CClientBase;
  class CClientManagerImpl;

  struct SEjectRequest
  {
    /**
     * Initializes one eject-request record from requester and beat fields.
     */
    SEjectRequest(const CClientBase* requester, int afterBeat);

    const CClientBase* mRequester{nullptr};
    int mAfterBeat{0};
  };

  struct SClientBottleneckInfo
  {
    enum Type
    {
      Nothing = 0,
      Readiness = 1,
      Data = 2,
      Ack = 3,
    };

    Type mType{Nothing};
    int mVal{0};
    BVIntSet mSubobj;
    float mFloat{0.0f};
  };

  /**
   * Renders one bottleneck record to a human-readable label: "<type> <mVal>[ (<members>)][ <mFloat>ms]" where <type> is
   * one of "nothing"/"readiness"/"data"/"ack", the member set is comma-joined from `mSubobj`.
   */
  fa::string& FormatBottleneckLabel(const SClientBottleneckInfo& info, fa::string& out);

  class MOHO_EMPTY_BASES CClientBase : public IClient
  {
  public:
    BVIntSet* GetValidCommandSources() override;

    /**
     * Returns the owning client-manager pointer lane.
     */
    [[nodiscard]]
    CClientManagerImpl* GetManager() const;

    /**
     * Returns the readiness bit lane for this client.
     */
    [[nodiscard]]
    bool IsReady() const;

    bool NoEjectionPending() override;

    float GetStatusMetricA() override = 0;

    float GetStatusMetricB() override = 0;

    const fa::vector<int32_t>* GetLatestAcksVector() override;

    void GetLatestBeatDispatchedRemote(uint32_t& out) override;

    void GetAvailableBeatRemote(uint32_t& out) override;

    /**
     * Pure-virtual slot for per-client processing; concrete clients override this
     * and may delegate inbound handling to `CClientBase::Process(...)`.
     */
    void Process(CMessage& msg) override = 0;

    void ReceiveChat(scfa::MemBuffer<const char> data) override;

    void GetQueuedBeat(uint32_t& out) override;

    void Eject() override;

    /**
     * Under the manager lock, fills `out` with the requester client pointer of
     * every pending eject request (`SEjectRequest::mRequester`).
     */
    void CollectEjecters(fa::vector<const CClientBase*>& out) override;

    int32_t GetSimRate() override;

    /**
     * Destroys client runtime members (bitsets, pipe stream, ack/eject vectors,
     * nickname storage) and restores base `IClient` teardown semantics.
     */
    virtual ~CClientBase();

    virtual void Open();

    /**
     * Pure virtual in the base interface, but with a shared debug-dump body
     * used by concrete client debug implementations.
     */
    virtual void Debug();

    CClientBase(
      int clientIndex,
      CClientManagerImpl* manager,
      const char* name,
      int32_t ownerId,
      const BVIntSet& commandSources,
      uint32_t sourceId
    );

    /**
     * Adds or updates an eject request authored by `requester`.
     */
    void AddOrUpdateEjectRequest(const CClientBase* requester, int afterBeat);

    /**
     * Returns the earliest beat among pending eject requests, or `mQueuedBeat` when none exist. Note: Caller is
     * expected to hold `mManager->mLock`.
     */
    void GetMostExpiredEjectRequest(int& outBeat) const;

    /**
     * Removes all eject requests created by `requester`. Note: Caller is expected to hold `mManager->mLock`.
     */
    void RemoveEjectRequestsByRequester(const CClientBase* requester);

    /**
     * Returns whether this client is considered ready to advance to `beat` under current ACK/eject state. Note: Caller
     * is expected to hold `mManager->mLock`.
     */
    bool IsReadyForBeat(int beat) const;

    /**
     * Pumps queued per-client command-stream data up to `beat`, enforces command-source ownership, and forwards
     * authorized packets to output pipe.
     */
    void UpdateState(int beat, CommandSourceId* lastEmittedSource, scfa::PipeStream* outPipe);

    /**
     * Called on the client being ejected: broadcasts its eject with `beat` as
     * the last beat of its data held locally.
     */
    void ProcessEject(CClientManagerImpl* manager, uint32_t beat) const;

  private:
    /**
     * Files an eject request sent by `this` on the client at `targetClientIndex`, with `this` as requester, and
     * notifies the UI when the sender is remote.
     */
    void HandleIncomingEjectRequest(uint8_t targetClientIndex, int32_t afterBeat);

    /**
     * Applies inbound adjustable-speed arbitration. Newer clocks win; ties are
     * broken by lower requester index.
     */
    void ApplyIncomingGameSpeedRequest(int32_t speedClock, int32_t requestedSimRate);

  public:
    CClientManagerImpl* mManager{nullptr};
    BVIntSet mValidCommandSources;
    uint32_t mCommandSourceId{0};
    bool mReady{false};
    scfa::PipeStream mPipe;
    uint32_t mQueuedBeat{0};
    uint32_t mDispatchedBeat{0};
    uint32_t mAvailableBeatRemote{0};
    fa::vector<int32_t> mLatestAckReceived;
    int32_t mLatestBeatDispatchedRemote{0};
    bool mEjectPending{false};
    bool mEjected{false};
    fa::vector<SEjectRequest> mEjectRequests;
    int32_t mSimRate{0};
    /**
     * Added in our engine implementation: this client's end of the game passes with no command source. A replay's
     * client sets it when its recording has run out.
     */
    bool mEndsGameWithoutSource{false};
  };
} // namespace moho

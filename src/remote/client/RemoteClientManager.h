// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

#include "moho/net/CClientBase.h"
#include "moho/net/CClientManagerImpl.h"
#include "remote/wire/Roster.h"

// Added in our engine implementation, server mode (plan WP11.1, WP11.4): the remote client's
// client manager. A lockstep client manager broadcasts each command message (`CMarshaller`
// hands it to `ProcessClients`) to every peer; this one gives it to the connection to the
// server instead, which decodes it with the engine's own `CDecoder`.
//
// It is also what the session's `GetClientManager()` returns: the user code reads the roster,
// the sim rate and the connection state through `IClientManager`'s virtuals only (the ~20 call
// sites, research/WP11.1-command-path.md), so every one of them is answered here. In loopback
// each is the stand-in's answer (the session's own lockstep client manager); the networked form
// answers from the server's `Roster` messages, and chat goes through the server (`Chat`,
// remote/SeatRoster.h, applied by CNetworkSimDriver).

namespace scfa::remote::client
{
  class CRemoteClientManager;

  /**
   * One roster entry as the user code sees a client (`CClientBase`): name, owner, command
   * sources, sim rate, ping and quiet time, connection and ejection votes, all from the server's
   * roster. It has no peer stream of its own: chat for it goes to the server, which relays it.
   */
  class CRosterClient final : public moho::CClientBase
  {
  public:
    using ChatRelay = std::function<void(int clientIndex, scfa::MemBuffer<const char> data)>;

    CRosterClient(CRemoteClientManager& manager, const wire::SRosterEntry& entry, ChatRelay relay);

    /**
     * The server's latest about this client (name, owner and sources included).
     */
    void Update(const wire::SRosterEntry& entry);
    /**
     * Where chat for this client goes from now on.
     */
    void SetRelay(
      ChatRelay relay
    )
    {
      mRelay = std::move(relay);
    }
    [[nodiscard]] const wire::SRosterEntry& Entry() const noexcept
    {
      return mEntry;
    }

    float GetStatusMetricA() override;
    float GetStatusMetricB() override;
    bool NoEjectionPending() override;
    void CollectEjecters(fa::vector<const moho::CClientBase*>& out) override;
    int32_t GetSimRate() override;
    /**
     * A remote client exchanges no peer messages: everything comes through the server.
     */
    void Process(moho::CMessage& msg) override;
    void ReceiveChat(scfa::MemBuffer<const char> data) override;

  private:
    CRemoteClientManager& mOwner;
    wire::SRosterEntry mEntry;
    ChatRelay mRelay;
  };

  class CRemoteClientManager final : public moho::CClientManagerImpl
  {
  public:
    /**
     * Takes each command message, as `CMarshaller` built it, in order.
     */
    using CommandHandler = std::function<void(moho::CMessage& message)>;

    /**
     * `standIn`: the client manager whose answers this one gives (loopback). Null: a server session (plan WP11.4): the
     * clients the session creates become the roster.
     */
    CRemoteClientManager(CommandHandler onCommand, moho::IClientManager* standIn);

    /**
     * A server session: told once, when the session has loaded and is ready (`Cleanup`), to tell the server.
     */
    void SetLoadedHandler(
      std::function<void()> onLoaded
    )
    {
      mOnLoaded = std::move(onLoaded);
    }

    /**
     * A server session: whether it was told.
     */
    [[nodiscard]] bool HasLoaded() const noexcept
    {
      return mReady;
    }

    /**
     * A server session: a view of the game's beat `beat` came. Beat 0 is the game before it starts, which waits until
     * every player has loaded; a player who joins or returns later gets a later beat first, also of a game that stands.
     */
    void NoteView(
      const std::uint32_t beat
    ) noexcept
    {
      mGameBegan = mGameBegan || beat != 0u;
    }
    ~CRemoteClientManager() override;

    /**
     * A command message for the server (the lockstep form sends it to every client).
     */
    void ProcessClients(moho::CMessage& message) override;

    /**
     * The server's roster (WP11.4): from now on the roster questions (clients, the local one, an owner's) are answered
     * from it, and chat for a client goes through `relay`.
     */
    void ApplyRoster(const wire::SRoster& roster, CRosterClient::ChatRelay relay);
    [[nodiscard]] bool HasRoster() const noexcept
    {
      return mHaveRoster;
    }
    /**
     * The roster's clients, those it dropped (disconnected) included.
     */
    [[nodiscard]] std::size_t RosterCount() const noexcept;
    /**
     * Issue #797: chat lines for a client out of the game, not sent.
     */
    void NoteChatToGone() noexcept
    {
      ++mChatToGone;
    }
    [[nodiscard]] std::uint64_t ChatToGone() const noexcept
    {
      return mChatToGone;
    }
    /**
     * The sim rate the server's frames carry (WP11.5): from now on `GetSimRate` answers it.
     */
    void SetServerSimRate(
      int rate
    ) noexcept
    {
      mServerSimRate = rate;
      mHaveServerSimRate = true;
    }
    /**
     * The roster client of a session client index, or null.
     */
    [[nodiscard]] CRosterClient* RosterClient(int index) const noexcept;
    /**
     * Issue #190: how long the server has sent nothing, in milliseconds (0 while it talks). Every other client still
     * connected reports at least that as its quiet time.
     */
    void SetServerQuietMs(
      const float ms
    ) noexcept
    {
      mServerQuietMs = ms;
    }
    [[nodiscard]] float ServerQuietMs() const noexcept
    {
      return mServerQuietMs;
    }
    [[nodiscard]] int LocalIndex() const noexcept
    {
      return mLocalIndex;
    }

    moho::IClient* CreateLocalClient(const char* name, int idx, int32_t ownerId, unsigned int sourceId) override;
    moho::IClient* CreateNetClient(
      const char* name,
      int idx,
      int32_t ownerId,
      unsigned int sourceId,
      moho::INetConnection* connection
    ) override;
    moho::IClient* CreateReplayClient(scfa::Stream** stream, moho::BVIntSet* sources) override;
    moho::IClient* CreateNullClient(const char* name, int idx, int32_t ownerId, unsigned int sourceId) override;
    moho::INetConnector* GetConnector() override;
    size_t NumberOfClients() override;
    moho::IClient* GetClient(int idx) override;
    moho::IClient* GetClientWithData(int32_t ownerId) override;
    moho::IClient* GetLocalClient() override;
    void SetUIInterface(moho::IClientMgrUIInterface* uiInterface) override;
    void Cleanup() override;
    bool IsEveryoneReady() override;
    void SetSimRate(int rate) override;
    int GetSimRate() override;
    int GetSimRateRequested() override;
    void BroadcastIntParam(int value) override;
    void DoBeat() override;
    void SelectEvent(HANDLE ev) override;
    void GetPartiallyQueuedBeat(int& out) override;
    void GetAvailableBeat(int& out) override;
    void UpdateStates(int beat) override;
    moho::SSendStampWindow GetBetween(int since) override;
    moho::SClientBottleneckInfo GetBottleneckInfo() override;
    void Debug() override;
    void Disconnect() override;

  private:
    /**
     * A server session's client: an entry of the roster this side keeps until the server sends one.
     */
    moho::IClient* AddRosterEntry(const char* name, int idx, int32_t ownerId, unsigned int sourceId, bool local);

    CommandHandler mOnCommand;
    moho::IClientManager* mStandIn;
    std::function<void()> mOnLoaded;
    bool mReady = false;     // this side has loaded
    bool mGameBegan = false; // `NoteView`
    bool mHaveRoster = false;
    bool mHaveServerSimRate = false;
    int mServerSimRate = 0;
    int mLocalIndex = -1;
    float mServerQuietMs = 0.0f; // on the game's thread, as the roster
    std::uint64_t mChatToGone = 0;
    std::vector<std::unique_ptr<CRosterClient>> mRoster; // by client index; null where none
  };

  /**
   * Whether a player's game has loaded; nothing for a client of a server's roster, which doesn't say it.
   */
  [[nodiscard]] std::optional<bool> KnownReady(const moho::CClientBase& client);

  /**
   * The roster a server sends, read from a lockstep client manager (in loopback the session's
   * own, standing in for the server). `localIndex`: the receiving client's entry.
   */
  [[nodiscard]] wire::SRoster ReadRoster(moho::IClientManager& manager, int localIndex);
} // namespace scfa::remote::client

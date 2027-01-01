// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>

#include "scfa/core/streams/MemBufferStream.h"
#include "legacy/containers/String.h"

namespace moho
{
  class CClientBase;
  struct SClientBottleneckInfo;

  /**
   * What the client manager tells the user interface about. Every slot has a
   * no-op default; `CWldUiInterface` below is the implementation the game
   * installs.
   */
  class IClientMgrUIInterface
  {
  public:
    ~IClientMgrUIInterface();

    /**
     * Notifies UI that `client` has transitioned to disconnected state.
     */
    virtual void NoteDisconnect(const CClientBase* client);

    /**
     * Notifies UI that `requester` asked to eject `target`.
     */
    virtual void NoteEjectRequest(const CClientBase* target, const CClientBase* requester);

    /**
     * Delivers chat payload bytes received from `sender`. The payload is taken
     * by reference: the default body is `ret 8`, two dwords.
     */
    virtual void ReceiveChat(const CClientBase* sender, const scfa::MemBuffer<const char>& data);

    /**
     * Notifies UI that game speed arbitration selected `gameSpeed`, requested by
     * `client` (`ret 8`).
     */
    virtual void NoteGameSpeedChanged(const CClientBase* client, std::int32_t gameSpeed);

    /**
     * Notifies UI of the client that is holding the game back (`ret 4`).
     */
    virtual void ReportBottleneck(const SClientBottleneckInfo& info);

    virtual void ReportBottleneckCleared();

    /**
     * Added in our engine implementation. Tells the user that `sender`'s orders reached players differently, as found
     * from `reporter`'s acknowledgement (`selfReport`: the sender's own), and whether the game has stopped.
     */
    virtual void NoteOrdersDiffer(const fa::string& sender, const fa::string& reporter, bool selfReport, bool stopped);

    /**
     * Added in our engine implementation (issue #275): a launcher asked (`/rejoinoffer`), and this client could come
     * back to this game. `seats` is `playerId=source,...`. False while the match's options, which say how long it waits
     * for a player, aren't there yet: the caller asks again. The base takes it and does nothing.
     */
    [[nodiscard]] virtual bool NoteRejoinOffer(const fa::string& localSource, const fa::string& seats);
  };

  /**
   * The game's user-interface side of the client manager: posts disconnect
   * notices, chat and game-speed changes to the main thread and forwards
   * bottleneck reports to launcher link. `func_DoPreload` installs the one instance,
   * `sCWldUiInterface`, on the session's client manager.
   */
  class CWldUiInterface final : public IClientMgrUIInterface
  {
  public:
    void NoteDisconnect(const CClientBase* client) override;

    /**
     * Nothing: the override is a bare `ret 8`, separate from the base's.
     */
    void NoteEjectRequest(const CClientBase* target, const CClientBase* requester) override;

    void ReceiveChat(const CClientBase* sender, const scfa::MemBuffer<const char>& data) override;

    void NoteGameSpeedChanged(const CClientBase* client, std::int32_t gameSpeed) override;

    void ReportBottleneck(const SClientBottleneckInfo& info) override;

    void ReportBottleneckCleared() override;

    /**
     * Added in our engine implementation: shows the notice in the chat as a
     * local system line and in the console.
     */
    void NoteOrdersDiffer(const fa::string& sender, const fa::string& reporter, bool selfReport, bool stopped) override;

    [[nodiscard]] bool NoteRejoinOffer(const fa::string& localSource, const fa::string& seats) override;
  };

  /**
   * The installed user-interface side of the client manager.
   * `func_DoPreload` hands its address to `IClientManager::SetUIInterface`.
   */
  extern CWldUiInterface sCWldUiInterface;
} // namespace moho

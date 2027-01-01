// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/net/IClientMgrUIInterface.h"

#include <cstdint>

#include "legacy/containers/String.h"
#include "moho/net/CClientBase.h"

namespace moho
{

  /**
   * Restores the base vtable in `sCWldUiInterface`.
   */
  IClientMgrUIInterface::~IClientMgrUIInterface() = default;

  /**
   * Default UI callback lane for disconnect notifications (no-op in base interface).
   */
  void IClientMgrUIInterface::NoteDisconnect(
    const CClientBase* const client
  )
  {
    (void)client;
  }

  /**
   * Default UI callback lane for eject-request notifications (no-op in base interface).
   */
  void IClientMgrUIInterface::NoteEjectRequest(
    const CClientBase* const target,
    const CClientBase* const requester
  )
  {
    (void)target;
    (void)requester;
  }

  /**
   * Default UI callback lane for inbound chat payload notifications (no-op in base interface).
   */
  void IClientMgrUIInterface::ReceiveChat(
    const CClientBase* const sender,
    const scfa::MemBuffer<const char>& data
  )
  {
    (void)sender;
    (void)data;
  }

  /**
   * Default UI callback lane for game-speed updates (no-op in base interface).
   */
  void IClientMgrUIInterface::NoteGameSpeedChanged(
    const CClientBase* const client,
    const std::int32_t gameSpeed
  )
  {
    (void)client;
    (void)gameSpeed;
  }

  /**
   * Default UI callback lane for bottleneck notifications (no-op in base interface).
   */
  void IClientMgrUIInterface::ReportBottleneck(
    const SClientBottleneckInfo& info
  )
  {
    (void)info;
  }

  /**
   * Default UI callback lane for bottleneck-clear notifications (no-op in base interface).
   */
  void IClientMgrUIInterface::ReportBottleneckCleared() {}

  /**
   * Added in our engine implementation (issue #275): no-op default (see the
   * header).
   */
  bool IClientMgrUIInterface::NoteRejoinOffer(
    const fa::string&,
    const fa::string&
  )
  {
    return true;
  }

  /**
   * Added in our engine implementation: no-op default (see the header).
   */
  void IClientMgrUIInterface::NoteOrdersDiffer(
    const fa::string& sender,
    const fa::string& reporter,
    const bool selfReport,
    const bool stopped
  )
  {
    (void)sender;
    (void)reporter;
    (void)selfReport;
    (void)stopped;
  }

} // namespace moho

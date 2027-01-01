// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <atomic>
#include <cstdint>

#include "NetTransportEnums.h"

namespace moho
{
  extern bool net_DebugCrash;
  extern bool net_LogPackets;
  extern int32_t net_DebugLevel;
  extern int32_t net_PeerFeatures;          // Added in our engine implementation (issue #285), off by default
  extern int32_t net_LobbyPeerFeatures;     // Added in our engine implementation, on by default
  extern int32_t net_LauncherRejoin;        // Added in our engine implementation, on by default
  extern int32_t net_RejoinAccept;          // Added in our engine implementation (issue #275), off by default
  extern int32_t net_SessionSave;           // Added in our engine implementation (issue #575), on by default
  extern int32_t net_SessionSaveTestAsk;    // test switch (issue #575): ask for a save at this beat
  extern int32_t net_SessionSaveTestAnswer; // test switch (issue #575): -1 none, 0 no, 1 yes
  extern int32_t net_SessionSaveTestRehost; // test switch (issue #580): 1 asks to save and rehost once a player drops
  extern int32_t net_RejoinSendRate;        // Added in our engine implementation (issue #275)
  extern int32_t net_RejoinKeyframes;       // Added in our engine implementation (issue #275)
  extern int32_t net_RejoinWindow;          // Added in our engine implementation (issue #275)
  extern int32_t net_RejoinZstd;            // Added in our engine implementation (issue #275)
  extern int32_t net_RejoinFastSave;        // Added in our engine implementation (issue #275)
  extern int32_t net_AckDelay;
  extern int32_t net_SendDelay;
  extern int32_t net_MinResendDelay;
  extern int32_t net_MaxResendDelay;
  extern int32_t net_MaxSendRate;
  extern int32_t net_MaxBacklog;
  extern int32_t net_CompressionMethod;
  extern float net_ResendPingMultiplier;
  extern int32_t net_ResendDelayBias;

  /**
   * Additions made in our engine implementation (see NetConVars.cpp).
   */
  extern int32_t net_CheckOrderStreams;
  extern int32_t net_DebugAlterOrdersTo;
  extern int32_t net_SocketRecvBuffer;
  extern int32_t net_SocketSendBuffer;
  extern int32_t net_NativeNet;
  extern int32_t net_LogBeatWaitMs;
  extern int32_t net_LogTraffic;
  extern int32_t net_LogShownBeatMs;
  extern int32_t net_AdaptiveLagMax;
  /**
   * 1: a beat is sent as soon as it is written, not net_SendDelay later (CMarshaller::AdvanceBeat). Live.
   */
  extern int32_t net_FlushBeats;
  /**
   * 1: offer the game channel on native links (NetGameChannel.h); with a peer that offers it too, connections carry
   * their stream on a net channel. Next link.
   */
  extern int32_t net_GameChannel;
  /**
   * Game channel: how many times each new range goes again while it is unacked, the gap doubling. Next connection.
   */
  extern int32_t net_GameChannelRepeats;
  /**
   * Game channel: the first repeat's gap after the send (ms); each later one twice the gap before. Next connection.
   */
  extern int32_t net_GameChannelRepeatMs;
  /**
   * Game channel: above 0, repeats only for this long after the start and after each loss (ms); 0: always. Next
   * connection.
   */
  extern int32_t net_GameChannelRepeatHoldMs;
  /**
   * Game channel (issue #529): above 0, each connection logs its loss counters (CHANSTATS) this often (s); 0: never.
   * Live.
   */
  extern int32_t net_GameChannelStatsSec;
  /**
   * 1: the order delay (net_Lag) follows the round trip to the slowest peer (LagControl.h), between net_LagMin and
   * net_LagMax; 0 (default): net_Lag as set. Live.
   */
  extern int32_t net_LagAuto;
  extern int32_t net_LagMin;
  extern int32_t net_LagMax;

  /**
   * Totals of every UDP connection in this process, for net_LogTraffic.
   */
  struct NetTrafficTotals
  {
    std::atomic<std::int64_t> packets{0};
    std::atomic<std::int64_t> bytes{0};
    std::atomic<std::int64_t> resends{0};
    std::atomic<std::int64_t> duplicates{0}; // issue #529: net_DuplicateGapMs copies
    std::atomic<std::int64_t> acks{0};
    std::atomic<std::int64_t> pingSamples{0};
    std::atomic<std::int64_t> pingMicrosSum{0};
  };
  extern NetTrafficTotals gNetTraffic;
  /**
   * Set once native links exist; the headless builds have none. Logs what they have sent.
   */
  extern void (*gNetLinkTrafficLog)(int beat);
  extern int32_t net_TestBurstBeat;
  extern int32_t net_TestBurstBytes;
  extern int32_t net_NativeNetWebRtc;
  extern int32_t net_Steam;
  extern int32_t net_NativeNetRedundancy;
  extern int32_t net_NativeNetEncrypt;
  extern int32_t net_NativeNetConsent;
  extern int32_t net_NativeNetAlive;
  extern int32_t net_DuplicateGapMs;
  extern int32_t net_DuplicateLossySeconds;
  extern int32_t net_LateConnectGuard;
  extern int32_t net_ServerReconnect;
  extern int32_t net_ServerFallbackSeconds;
  extern int32_t net_CarriedPlayers; // Added in our engine implementation (issue #722), off by default
  extern int32_t net_CarrySimSpeed;  // Added in our engine implementation (issue #722)
  /**
   * Added in our engine implementation (issue #722): this PC's measured speed for `net_CarrySimSpeed` 0, in its
   * unit; set by what measures it (the speed probe), null where nothing does. 0: not measured.
   */
  extern std::uint32_t (*net_CarryMeasuredSpeed)();
  extern int32_t net_CarryUploadKbps;     // Added in our engine implementation (issue #722)
  extern int32_t net_CarryPort;           // Added in our engine implementation (issue #722)
  extern int32_t net_CarryTunnel;         // Added in our engine implementation (issue #720)
  extern int32_t net_CarrySimulateOwnExe; // Added in our engine implementation (issue #720)
  extern int32_t net_CarryInProcess;      // Added in our engine implementation (issue #720), off by default
  extern int32_t net_KeepSimulating;      // Added in our engine implementation
  extern int32_t net_OwnPrograms;         // Added in our engine implementation, off by default
  extern int32_t net_CarryWatchOtherHost; // Added in our engine implementation (issue #721)
  extern int32_t net_ServerLinkThread;
  extern int32_t net_ServerLinkCongestion;
  extern int32_t net_ServerLinkTimeoutFromAck;
  extern float net_DebugServerLinkLoss;
  extern float net_DebugServerLinkLossRun;
  extern int32_t net_DebugServerLinkDelayMs;
  extern int32_t net_DebugServerLinkJitterMs;
  extern int32_t net_FastRetransmit;
  extern float net_FastResendPings;
  extern int32_t net_FastAckDelay;

  /**
   * Issue #237: net_FastRetransmit, or /fastretransmit on the command line.
   */
  bool NET_FastRetransmitEnabled();
  /**
   * How long a received packet waits for its acknowledgement, in ms: net_AckDelay, or
   * net_FastAckDelay when that is less and net_FastRetransmit is on.
   */
  [[nodiscard]] int32_t NET_AckDelayMs();
  /**
   * Counts early resends; logs the first and every 1000th.
   */
  void NET_CountFastRetransmits(int count);

  /**
   * Added in our engine implementation (wld_PreciseSharedStart): when this client's ready message (`CLIMSG_Ready`) left
   * on the wire (the latest over all UDP connections), in microseconds on the steady clock; 0 before it did.
   */
  [[nodiscard]] std::int64_t NET_GetReadyDepartureUs() noexcept;

  /**
   * Added in our engine implementation (wld_PreciseSharedStart): this client's ready
   * message left just now.
   */
  void NET_NoteReadyLeftNow() noexcept;

  /**
   * Added in our engine implementation (wld_PreciseSharedStart): forget the last
   * session's ready departure.
   */
  void NET_ResetReadyDeparture() noexcept;

  /**
   * Added in our engine implementation (wld_PreciseSharedStart, wld_SkewCorrection):
   * `std::chrono::steady_clock` in microseconds, which every process on the PC reads alike.
   */
  [[nodiscard]] std::int64_t NET_SteadyClockMicroseconds() noexcept;
} // namespace moho

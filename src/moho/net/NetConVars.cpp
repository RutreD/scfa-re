// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/net/NetConVars.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>

#include "scfa/core/utils/Logging.h"
#include "moho/console/CConCommand.h"
#include "moho/misc/StartupHelpers.h"
#include "moho/net/CarryPlan.h"
#include "moho/net/NetlinkPeers.h"

namespace moho
{
  bool net_DebugCrash = false;
  bool net_LogPackets = false;
  int32_t net_DebugLevel = 0;
  /**
   * Initial values are the .data words at those addresses in the shipped PE.
   */
  int32_t net_AckDelay = 25;
  int32_t net_SendDelay = 25;
  int32_t net_MinResendDelay = 100;
  int32_t net_MaxResendDelay = 1000;
  /**
   * Changed in our engine implementation: 65536 each. At 2048 a large order (44,891 deflated bytes in replay
   * 27039808) held every later beat for about 21 s (issue #236, docs/measurements/NETWORK_MEASUREMENTS.md). Only how
   * fast this side sends changes, so retail peers are unaffected.
   */
  int32_t net_MaxSendRate = 65536; // the original game used 2048
  int32_t net_MaxBacklog = 65536;  // the original game used 2048
  int32_t net_CompressionMethod = NETCOMP_Deflate;
  float net_ResendPingMultiplier = 1.0f;
  int32_t net_ResendDelayBias = 25;

  /**
   * Additions made in our engine implementation. Read when a game's client
   * manager is made (`net_CheckOrderStreams`) or for every message sent
   * (`net_DebugAlterOrdersTo`).
   */
  int32_t net_CheckOrderStreams = 1;
  /**
   * Read as a game finishes loading (issue #285).
   */
  int32_t net_PeerFeatures = 0;
  /**
   * Read as a lobby link is established and for each message on it.
   */
  int32_t net_LobbyPeerFeatures = 1;
  /**
   * Read as peers' messages arrive (issue #275).
   */
  int32_t net_RejoinAccept = 0;
  int32_t net_LauncherRejoin = 1; // Read when the in-game launcher starts a FAF match.
  // Read when a save vote starts and when peers announce (issue #575). Needs net_PeerFeatures.
  int32_t net_SessionSave = 1;
  int32_t net_SessionSaveTestAsk = 0;
  int32_t net_SessionSaveTestAnswer = -1;
  int32_t net_SessionSaveTestRehost = 0;
  /**
   * net_MaxSendRate while a peer's history goes out: 2048 bytes a second would
   * keep every player waiting for minutes after a long game.
   */
  int32_t net_RejoinSendRate = 1048576;
  /**
   * Read when a restarted client asks for the game and when a peer answers.
   * Off, the client replays the recording instead. Only a player on the same build can give the save.
   */
  int32_t net_RejoinKeyframes = 1;
  /**
   * Every player waits while the save is made; 0 writes it through the plain archive.
   */
  int32_t net_RejoinFastSave = 1;
  /**
   * Every player waits while the save is packed and sent.
   */
  int32_t net_RejoinZstd = 1;
  /**
   * A link's 32 packets on the way carry 16 KB a round trip, far under net_RejoinSendRate.
   */
  int32_t net_RejoinWindow = 128;
  int32_t net_DebugAlterOrdersTo = -1;
  /**
   * Read when a game's UDP socket is made (NET_MakeUDPConnector); 0 keeps the
   * system's buffer size.
   */
  int32_t net_SocketRecvBuffer = 0;
  int32_t net_SocketSendBuffer = 0;
  /**
   * Issue #237: 1 resends a packet early once the peer has 3 later ones
   * (CNetUDPConnection::FastRetransmitFromMask); 0 waits for the resend timer. Live. On by default:
   * a lost packet comes back about a third sooner (docs/measurements/NETWORK_MEASUREMENTS.md); only this side's
   * timing changes, so retail peers are unaffected.
   */
  int32_t net_FastRetransmit = 1;
  /**
   * Issue #237: with net_FastRetransmit, a packet's first resend is due this
   * many round trips after its send, under net_MinResendDelay and
   * net_ResendDelayBias. The game sends too few packets for acknowledgements to
   * show a loss sooner. A peer that keeps its acknowledgements back gets a round
   * trip, net_AckDelay and 5 ms, but never more than without the switch: one
   * whose announcement lacks EPeerFeature::FastAck, or whose answers show it
   * (LateAnswers.h, issue #1472). Live.
   */
  float net_FastResendPings = 1.15f;
  /**
   * Issue #237: with net_FastRetransmit, a received packet is acknowledged within
   * this many ms, if net_AckDelay is longer. The peer's ping includes the wait,
   * so its timer can't go under the time an acknowledgement takes without it. Live.
   */
  int32_t net_FastAckDelay = 5;
  /**
   * Issue #274: 1 makes the game run every peer link itself with the launcher
   * talking to it directly, no ICE adapter (NetlinkPeers.cpp,
   * docs/network/LAUNCHER_NATIVE_NETWORK.md); 0 is the adapter path. Read when the
   * game reports Idle.
   */
  int32_t net_NativeNet = 0;
  /**
   * Issue #274: in native mode, 1 offers a WebRTC data channel to peers that are
   * our builds too (#239). Read when a link starts.
   */
  int32_t net_NativeNetWebRtc = 0;
  /**
   * In native mode, the game's links over Steam (netlink/SidePath.h): 1 when the host chose it, 2 in every game (also
   * /steamlinks), 0 never. Read when a link starts.
   */
  int32_t net_Steam = 1;
  /**
   * Issue #240: in native mode, with peers running our build, game datagrams go
   * on a redundant lane that repeats each up to this many times until acked;
   * 0 sends them plainly. Read when a link starts.
   */
  int32_t net_NativeNetRedundancy = 2;
  /**
   * Issue #289: in native mode, 1 encrypts that lane with peers that offer it
   * too, with keys agreed per connection; 0 leaves it plain. Read when a link
   * starts.
   */
  int32_t net_NativeNetEncrypt = 1;
  /**
   * In native mode, 1 lets the peer's own authenticated ICE consent checks keep a link alive as answers to ours do
   * (Link.h consentFromRequests); 0 counts only answers, as libjuice is released. Read when a link starts.
   */
  int32_t net_NativeNetConsent = 1;
  /**
   * Issue #529: in native mode, 1 lets any datagram from the peer keep a link alive for the echo watchdog as an echo
   * answer does (Link.h aliveFromData); 0 counts only echo answers, as FAF's Java ICE adapter does. Read when a link
   * starts.
   */
  int32_t net_NativeNetAlive = 1;
  /**
   * Issue #529 (B2): on a connection that carries DATA packets itself (through FAF's ICE adapter, or plain UDP), each
   * new DATA packet goes once more this many ms after its first send while the connection has lost
   * something in the last net_DuplicateLossySeconds (0: always).
   * A resend whose original turns out to have arrived is no loss (issue #1472). The copy has the first send's sequence
   * and serial and answers nothing, so a peer on any build drops it as a repeat and takes no ping sample from it. 0: no
   * copies. Default 20: in lab games through FAF's ICE adapter at 5 % loss on every home connection the time frozen a
   * minute fell from 1.8 s to 0.06 s, for 76 % more bytes sent; a link that loses nothing sends no copies.
   */
  int32_t net_DuplicateGapMs = 20;
  int32_t net_DuplicateLossySeconds = 10;
  /**
   * Issue #529: 1 gives each connection a random handshake nonce (the shipped game leaves it zero) and lets an
   * established connection ignore a newer CONNECT that carries the nonce it already shook hands with: a late copy of
   * one the peer sent before its ANSWER arrived, not a peer that started over. The shipped game ends the connection
   * on it, and while the map loads nothing accepts the new one, so the game never starts. 0: as shipped. Read when a
   * connection is made (the nonce) and per CONNECT (the check).
   */
  int32_t net_LateConnectGuard = 1;
  /**
   * Issue #529: in a server game, a lost link to the server connects again on its own for up to this many seconds
   * (the server keeps the seat 60 s), and a changed address is noticed after 2 s of silence instead of the link's
   * 10 s timeout; 0 leaves a lost link lost. Read when the session connects.
   */
  int32_t net_ServerReconnect = 60;
  /**
   * Issue #721: a game carried by a simulating player (`/fallbackserver`) goes on with its second host once its own
   * has been silent for this many seconds; 0 stays with its host. Read while the game runs.
   */
  int32_t net_ServerFallbackSeconds = 3;
  /**
   * Issue #722: the lobby host's switch for a game in which only the fastest PCs simulate and carry the others
   * (docs/network/CARRIED_PLAYERS_LOBBY.md). Read by the host's lobby whenever a player comes, goes or tells its speed.
   */
  int32_t net_CarriedPlayers = 0;
  /**
   * What this PC tells the lobby about itself for that choice: the game time it simulates per real time late in a
   * game (1000 = real time; 0: not measured, taken as fast enough), its upload in kbit/s, and the port its simulating
   * program serves at. Read when a lobby link comes up.
   */
  int32_t net_CarrySimSpeed = 0;
  std::uint32_t (*net_CarryMeasuredSpeed)() = nullptr;
  int32_t net_CarryUploadKbps = 10000;
  int32_t net_CarryPort = 27350;
  int32_t net_CarryTunnel = 1;
  int32_t net_CarrySimulateOwnExe = kCarrySimulateOwnExeDefault;
  /**
   * Issue #720: 1 runs a simulating PC's simulating part on threads of the game's own process instead of a second
   * program (headless/SimulateInGame.cpp). Read when a game with carried players starts.
   */
  int32_t net_CarryInProcess = 0;
  /**
   * 1: a game's simulating program outlives a crash of the game's window and starts a new one (headless/GameWindow.h).
   */
  int32_t net_KeepSimulating = 1;
  /**
   * The lobby host's switch for a game that carries nobody: 1 lets every PC simulate it in a program beside its window
   * (MakeCarryPlan, ECarryReason::OwnPrograms). Read by the host's lobby whenever a player comes or goes.
   */
  int32_t net_OwnPrograms = 0;
  /**
   * Issue #721: a player with a second host (`/fallbackserver`) takes that host's checks too and compares them with the
   * views it plays from. Read while the game runs.
   */
  int32_t net_CarryWatchOtherHost = 1;
  /**
   * Issue #529: in a server game, 1 reads the link to the server and acknowledges on a thread of its own, so
   * acknowledgements don't wait for the game's frame or a view's decoding (they made the server's resends slower as
   * the game grew); 0 moves the link from the game's thread only. Read when the session connects.
   */
  int32_t net_ServerLinkThread = 1;
  /**
   * Issue #529: in a server game, 1 puts a congestion window on the player's own channel to the server, as the server
   * keeps on its side (on unless `--no-congestion-control`). Without it, a large order on a slow uplink waits in the
   * uplink's queue past the resend timeout, the channel sends it again behind itself, and the acknowledgements of the
   * server's views wait behind all of it (bench, 256 kbit/s uplink, a 44,891-byte order late in a game: views up
   * to 3.3-13.8 s late in 7 of 8 runs without, at most 1.4 s with). 0: no window, as before. Read when the session
   * connects.
   */
  int32_t net_ServerLinkCongestion = 1;
  /**
   * Issue #529: in a server game, 1 runs each resend timeout on the player's channel to the server from the last
   * acknowledgement that brought progress, as TCP does, not from the datagram's own send; on a slow uplink the
   * datagrams still queued behind an order are then not counted lost and sent again while acknowledgements keep coming
   * (bench, 256 kbit/s uplink, a 44,891-byte order, 29 runs: slowest orders 4.1-6.2 s -> 1.2-1.3 s early in a game).
   * 0: from each datagram's send, as before. Read when the session connects.
   */
  int32_t net_ServerLinkTimeoutFromAck = 1;
  /**
   * Issue #529, tests only: in a server game, drop this percentage of the server's datagrams as they arrive, in runs of
   * net_DebugServerLinkLossRun on average, as a lossy downlink would (to watch what the display does with late views
   * on one machine). 0: none. Read when the session connects.
   */
  float net_DebugServerLinkLoss = 0.0f;
  float net_DebugServerLinkLossRun = 1.0f;
  /**
   * Issue #529, tests only: in a server game, hold each of the server's datagrams this many ms after it arrives, plus
   * up to net_DebugServerLinkJitterMs more (uniform, so they reorder), as a slow, jittery downlink would. 0: none. Read
   * when the session connects.
   */
  int32_t net_DebugServerLinkDelayMs = 0;
  int32_t net_DebugServerLinkJitterMs = 0;
  /**
   * Issue #236, diagnostics: log every beat that became available this many ms
   * or more after the one before it (waiting on a peer's data); 0 logs nothing.
   * Live.
   */
  int32_t net_LogBeatWaitMs = 0;
  /**
   * Diagnostics: every this many beats log the UDP connections' totals: packets,
   * bytes, resends, acks and mean ping; 0 logs nothing. Live.
   */
  int32_t net_LogTraffic = 0;
  /**
   * Diagnostics: log a beat the main thread took this many ms or more after the one
   * before it, which is the pause a player sees; 0 logs nothing. Live.
   */
  int32_t net_LogShownBeatMs = 0;
  /**
   * Above 0: a pause this player sees raises their net_Lag a step, up to this many ms, and a
   * long quiet spell lowers it again; 0 keeps net_Lag as set. Live.
   */
  int32_t net_AdaptiveLagMax = 0;
  /**
   * 1: a beat leaves as soon as the issue thread has written it; 0: it waits net_SendDelay like any other data, as
   * shipped. Live.
   */
  int32_t net_FlushBeats = 1;
  /**
   * net_LagAuto (off by default): the order delay from the round trip (LagControl.cpp), within [net_LagMin,
   * net_LagMax] ms, never past the shipped 500 ms. Live.
   */
  int32_t net_LagAuto = 0;
  /**
   * The game channel (NetGameChannel.h): offered on native links, with this many repeats of each new range.
   */
  int32_t net_GameChannel = 1;
  int32_t net_GameChannelRepeats = 5;
  int32_t net_GameChannelRepeatMs = 30;
  int32_t net_GameChannelRepeatHoldMs = 0;
  int32_t net_GameChannelStatsSec = 0;
  int32_t net_LagMin = 100;
  int32_t net_LagMax = 500;
  NetTrafficTotals gNetTraffic;
  void (*gNetLinkTrafficLog)(int beat) = nullptr;
  /**
   * Issue #236, test only: once beat net_TestBurstBeat is available, this game
   * sends net_TestBurstBytes incompressible filler bytes to every peer on the
   * ordered stream, the way a large order burst occupies it; peers drop it.
   * -1 / 0 (the defaults) send nothing.
   */
  int32_t net_TestBurstBeat = -1;
  int32_t net_TestBurstBytes = 0;

  namespace
  {
    TConVar<int32_t> gTConVar_net_FastRetransmit(
      "net_FastRetransmit",
      "1: resend a packet once the peer has received 3 later ones or after net_FastResendPings round trips, and "
      "acknowledge within net_FastAckDelay (default); 0 is as shipped.",
      &net_FastRetransmit
    );

    TConVar<float> gTConVar_net_FastResendPings(
      "net_FastResendPings",
      "With net_FastRetransmit, a packet's first resend is due this many round trips after its send (default 1.15).",
      &net_FastResendPings
    );

    TConVar<int32_t> gTConVar_net_FastAckDelay(
      "net_FastAckDelay",
      "With net_FastRetransmit, acknowledge a received packet within this many ms, if net_AckDelay is longer (default "
      "5).",
      &net_FastAckDelay
    );

    TConVar<int32_t> gTConVar_net_NativeNet(
      "net_NativeNet",
      "1: the game runs every peer link and the launcher talks to it directly (/nativenet); 0 (default) uses the "
      "launcher's ICE adapter.",
      &net_NativeNet
    );

    TConVar<int32_t> gTConVar_net_NativeNetWebRtc(
      "net_NativeNetWebRtc",
      "In native mode, 1: move game datagrams onto a WebRTC data channel with peers running our build; 0 (default): "
      "ICE only.",
      &net_NativeNetWebRtc
    );

    TConVar<int32_t> gTConVar_net_Steam(
      "net_Steam",
      "In native mode, links over Steam with players on our build who have Steam too: 1 (default) in a game its host "
      "runs over Steam, 2 in every game (/steamlinks), 0 never. The other links stay on ICE.",
      &net_Steam
    );

    TConVar<int32_t> gTConVar_net_LogBeatWaitMs(
      "net_LogBeatWaitMs",
      "Log each beat that became available this many ms or more after the previous one; 0 (default) logs nothing.",
      &net_LogBeatWaitMs
    );

    TConVar<int32_t> gTConVar_net_AdaptiveLagMax(
      "net_AdaptiveLagMax",
      "Above 0: pauses raise this player's net_Lag up to this many ms, and quiet spells lower it again; 0 (default) "
      "keeps net_Lag as set.",
      &net_AdaptiveLagMax
    );

    TConVar<int32_t> gTConVar_net_FlushBeats(
      "net_FlushBeats",
      "1 (default): a beat is sent to the other players as soon as it is written; 0: it waits net_SendDelay first, as "
      "shipped.",
      &net_FlushBeats
    );

    TConVar<int32_t> gTConVar_net_GameChannel(
      "net_GameChannel",
      "1 (default): native links offer the game channel, and with a peer that offers it too a connection's stream "
      "goes on a net channel instead of the shipped packets; 0: shipped packets (on the redundant lane).",
      &net_GameChannel
    );

    TConVar<int32_t> gTConVar_net_GameChannelRepeats(
      "net_GameChannelRepeats",
      "Game channel: how many times each new range of the stream goes again while unacked, the gap doubling each time "
      "(default 5).",
      &net_GameChannelRepeats
    );

    TConVar<int32_t> gTConVar_net_GameChannelRepeatMs(
      "net_GameChannelRepeatMs",
      "Game channel: the first repeat of an unacked range goes this many ms after it was sent; each later one after "
      "twice "
      "the gap before (default 30).",
      &net_GameChannelRepeatMs
    );

    TConVar<int32_t> gTConVar_net_GameChannelRepeatHoldMs(
      "net_GameChannelRepeatHoldMs",
      "Game channel: above 0, repeats only for this many ms after the start and after each loss; 0 (default): always.",
      &net_GameChannelRepeatHoldMs
    );

    TConVar<int32_t> gTConVar_net_GameChannelStatsSec(
      "net_GameChannelStatsSec",
      "Game channel: above 0, each connection logs its loss counters (CHANSTATS) this often in seconds; 0 (default): "
      "never.",
      &net_GameChannelStatsSec
    );

    TConVar<int32_t> gTConVar_net_LagAuto(
      "net_LagAuto",
      "1: the order delay follows the round trip to the slowest peer, between net_LagMin and net_LagMax; 0 (default): "
      "net_Lag as set.",
      &net_LagAuto
    );

    TConVar<int32_t>
      gTConVar_net_LagMin("net_LagMin", "With net_LagAuto: the shortest order delay in ms (default 100).", &net_LagMin);

    TConVar<int32_t> gTConVar_net_LagMax(
      "net_LagMax",
      "With net_LagAuto: the longest order delay in ms (default 500, the shipped delay).",
      &net_LagMax
    );

    TConVar<int32_t> gTConVar_net_LogShownBeatMs(
      "net_LogShownBeatMs",
      "Logs a beat the main thread took this many ms or more after the one before it; 0 (default) logs nothing.",
      &net_LogShownBeatMs
    );

    TConVar<int32_t> gTConVar_net_LogTraffic(
      "net_LogTraffic",
      "Every this many beats log the UDP connections' packets, bytes, resends, acks and mean ping; 0 (default) logs "
      "nothing.",
      &net_LogTraffic
    );

    TConVar<int32_t> gTConVar_net_TestBurstBeat(
      "net_TestBurstBeat",
      "Test only: at this beat send net_TestBurstBytes filler bytes to every peer; -1 (default) never.",
      &net_TestBurstBeat
    );

    TConVar<int32_t> gTConVar_net_TestBurstBytes(
      "net_TestBurstBytes",
      "Test only: size of the net_TestBurstBeat burst in bytes (incompressible); 0 (default) sends nothing.",
      &net_TestBurstBytes
    );

    TConVar<int32_t> gTConVar_net_NativeNetRedundancy(
      "net_NativeNetRedundancy",
      "In native mode, repeat each game datagram to peers running our build up to this many times until acked (default "
      "2); 0 sends them plainly.",
      &net_NativeNetRedundancy
    );

    TConVar<int32_t> gTConVar_net_NativeNetConsent(
      "net_NativeNetConsent",
      "In native mode, 1 (default): the peer's own ICE consent checks keep a link alive as answers to ours do, so a "
      "lossy but working link is not dropped; 0: only answers count (libjuice as released).",
      &net_NativeNetConsent
    );

    TConVar<int32_t> gTConVar_net_NativeNetAlive(
      "net_NativeNetAlive",
      "In native mode, 1 (default): any datagram from the peer keeps a link alive as an answer to our echo does, so a "
      "lossy but working link is not dropped after ten echoes in a row are lost; 0: only echo answers count.",
      &net_NativeNetAlive
    );

    TConVar<int32_t> gTConVar_net_DuplicateGapMs(
      "net_DuplicateGapMs",
      "On a connection that sends DATA packets itself (through an ICE adapter or plain UDP): each new DATA packet goes "
      "once more this many ms after its first send, while the connection has resent something lately "
      "(net_DuplicateLossySeconds). The copy keeps its sequence, so any peer drops it as a repeat. Default 20; 0: no "
      "copies.",
      &net_DuplicateGapMs
    );

    TConVar<int32_t> gTConVar_net_DuplicateLossySeconds(
      "net_DuplicateLossySeconds",
      "With net_DuplicateGapMs: copies only while the connection resent a DATA packet in the last this many seconds "
      "(default 10); 0: always.",
      &net_DuplicateLossySeconds
    );

    TConVar<int32_t> gTConVar_net_LateConnectGuard(
      "net_LateConnectGuard",
      "1 (default): each connection has a random handshake nonce, and a connection that is up ignores a late CONNECT "
      "with the nonce it already shook hands with, instead of ending; 0: zero nonce, any newer CONNECT ends it.",
      &net_LateConnectGuard
    );

    TConVar<int32_t> gTConVar_net_ServerReconnect(
      "net_ServerReconnect",
      "In a server game, connect to the server again on its own for up to this many seconds after the link is lost or "
      "the address changes (default 60, the time the server keeps a seat); 0: a lost link ends the game.",
      &net_ServerReconnect
    );

    TConVar<int32_t> gTConVar_net_ServerFallbackSeconds(
      "net_ServerFallbackSeconds",
      "A game carried by a simulating player goes on with its second host (/fallbackserver) once its own has been "
      "silent for this many seconds (default 3); 0: it stays with its host.",
      &net_ServerFallbackSeconds
    );

    TConVar<int32_t> gTConVar_net_CarriedPlayers(
      "net_CarriedPlayers",
      "1: as a lobby's host, let only the fastest PCs simulate when a player's PC is too slow for the game; the other "
      "players are carried by them (every player must run this engine). 0 (default): the lobby's game option Carried "
      "Players decides. Read while the lobby is open.",
      &net_CarriedPlayers
    );

    TConVar<int32_t> gTConVar_net_CarrySimSpeed(
      "net_CarrySimSpeed",
      "What this PC tells a lobby with carried players about its speed: the game time it simulates per real time "
      "late in a game, 1000 = real time. 0 (default): what the speed probe measured at its heaviest step, or, on a "
      "PC it never ran on, not measured and taken as fast enough. Next lobby link.",
      &net_CarrySimSpeed
    );

    TConVar<int32_t> gTConVar_net_CarryUploadKbps(
      "net_CarryUploadKbps",
      "What this PC tells a lobby with carried players about its upload, in kbit/s (default 10000); a simulating PC "
      "is given as many players to carry as 70 % of it takes. Next lobby link.",
      &net_CarryUploadKbps
    );

    TConVar<int32_t> gTConVar_net_CarryPort(
      "net_CarryPort",
      "The UDP port this PC's simulating program serves the players it carries at (default 27350). Next lobby link.",
      &net_CarryPort
    );

    TConVar<int32_t> gTConVar_net_CarryTunnel(
      "net_CarryTunnel",
      "As a lobby's host, for a game with carried players whose lobby links run through a relay: 1 (default) sends the "
      "game's datagrams over the lobby's links; 0 plays a plain P2P game instead; 2 sends them over the lobby's links "
      "in "
      "every lobby (tests). Next plan.",
      &net_CarryTunnel
    );

    TConVar<int32_t> gTConVar_net_CarrySimulateOwnExe(
      "net_CarrySimulateOwnExe",
      "What this PC tells a lobby with carried players: 1 (default in the 64-bit Windows game), its own exe can "
      "simulate for others; 0 (default elsewhere, where no game was played that way yet), it can only be carried. "
      "Next lobby.",
      &net_CarrySimulateOwnExe
    );

    TConVar<int32_t> gTConVar_net_CarryInProcess(
      "net_CarryInProcess",
      "In a game with carried players, on a PC that simulates: 1 runs the simulation on threads of the game's own "
      "process; 0 (default) starts the game's exe a second time for it. Next game.",
      &net_CarryInProcess
    );

    TConVar<int32_t> gTConVar_net_KeepSimulating(
      "net_KeepSimulating",
      "In a game whose simulation runs in a program of its own, a server this PC hosts included: 1 (default), when the "
      "game's window crashes, the simulation goes on and starts a new window, which joins the game again; 0, it ends "
      "with the window. Windows; "
      "over the lobby's links only when the engine makes them itself, not behind a launcher's adapter. Next game.",
      &net_KeepSimulating
    );

    TConVar<int32_t> gTConVar_net_OwnPrograms(
      "net_OwnPrograms",
      "As a lobby's host, or alone against the computer: 1 simulates a game that carries nobody in a program beside "
      "each player's window, so it outlives a crash of the window (net_KeepSimulating); every player must run this "
      "engine, and none may play behind a launcher's adapter. 0 (default): in the game itself. Read while the lobby "
      "is open.",
      &net_OwnPrograms
    );

    TConVar<int32_t> gTConVar_net_CarryWatchOtherHost(
      "net_CarryWatchOtherHost",
      "In a game carried by a simulating player that has a second host (/fallbackserver), 1 (default): take the second "
      "host's checks as well and compare them with the views the game plays from; the player is told when the two "
      "differ. 0: play from the own host's views alone. Read while the game runs.",
      &net_CarryWatchOtherHost
    );

    TConVar<int32_t> gTConVar_net_ServerLinkThread(
      "net_ServerLinkThread",
      "In a server game, 1 (default): read the link to the server and acknowledge on a thread of its own, so the "
      "game's frames don't delay it; 0: only from the game's thread.",
      &net_ServerLinkThread
    );

    TConVar<int32_t> gTConVar_net_ServerLinkCongestion(
      "net_ServerLinkCongestion",
      "In a server game, 1 (default): a congestion window on this player's channel to the server, so a large order on "
      "a slow uplink is not sent again while it still waits to leave; 0: none.",
      &net_ServerLinkCongestion
    );

    TConVar<int32_t> gTConVar_net_ServerLinkTimeoutFromAck(
      "net_ServerLinkTimeoutFromAck",
      "In a server game, 1 (default): the resend timeout on this player's channel to the server runs from the last "
      "acknowledgement that brought progress, so datagrams waiting in a slow uplink are not sent again; 0: from each "
      "datagram's send.",
      &net_ServerLinkTimeoutFromAck
    );

    TConVar<float> gTConVar_net_DebugServerLinkLoss(
      "net_DebugServerLinkLoss",
      "Tests only: in a server game, the percentage of the server's datagrams this client drops as they arrive (0, "
      "the default: none). Read when the session connects.",
      &net_DebugServerLinkLoss
    );

    TConVar<float> gTConVar_net_DebugServerLinkLossRun(
      "net_DebugServerLinkLossRun",
      "Tests only: the mean run of datagrams net_DebugServerLinkLoss drops together (default 1: one at a time).",
      &net_DebugServerLinkLossRun
    );

    TConVar<int32_t> gTConVar_net_DebugServerLinkDelayMs(
      "net_DebugServerLinkDelayMs",
      "Tests only: in a server game, hold each of the server's datagrams this many ms after it arrives (0, the "
      "default: "
      "none). Read when the session connects.",
      &net_DebugServerLinkDelayMs
    );

    TConVar<int32_t> gTConVar_net_DebugServerLinkJitterMs(
      "net_DebugServerLinkJitterMs",
      "Tests only: up to this many ms more, uniform, on top of net_DebugServerLinkDelayMs (0, the default: none).",
      &net_DebugServerLinkJitterMs
    );

    TConVar<int32_t> gTConVar_net_NativeNetEncrypt(
      "net_NativeNetEncrypt",
      "In native mode, 1 (default): encrypt the redundant lane with peers running our build that offer it too; 0 "
      "leaves it plain.",
      &net_NativeNetEncrypt
    );

    TConVar<int32_t> gTConVar_net_PeerFeatures(
      "net_PeerFeatures",
      "1: tell every other player what this engine supports as the game finishes loading "
      "(docs/modding/PEER_FEATURES.md); "
      "0 (default): send nothing, as the original game. Next game.",
      &net_PeerFeatures
    );

    TConVar<int32_t> gTConVar_net_LobbyPeerFeatures(
      "net_LobbyPeerFeatures",
      "1 (default): tell every other player in the lobby what this engine supports (docs/modding/PEER_FEATURES.md); "
      "0: send nothing and ignore theirs, as the original game. Next lobby link.",
      &net_LobbyPeerFeatures
    );

    TConVar<int32_t> gTConVar_net_RejoinAccept(
      "net_RejoinAccept",
      "1: a peer whose link is lost keeps its seat until ejected, and may take it back by restarting with /rejoin; "
      "0 (default) as the original game.",
      &net_RejoinAccept
    );

    TConVar<int32_t> gTConVar_net_LauncherRejoin(
      "net_LauncherRejoin",
      "1 (default): in a FAF match started from the game's own launcher a player whose game crashed can come back, "
      "when "
      "every player's engine lets them (net_PeerFeatures and net_RejoinAccept are on for that match); 0: only what "
      "those two say.",
      &net_LauncherRejoin
    );

    TConVar<int32_t> gTConVar_net_SessionSave(
      "net_SessionSave",
      "1 (default): players of a multiplayer game can save it together, by a vote every active player must agree to, "
      "when every player's engine supports it (net_PeerFeatures); 0: no multiplayer saves.",
      &net_SessionSave
    );

    TConVar<int32_t> gTConVar_net_SessionSaveTestAsk(
      "net_SessionSaveTestAsk",
      "Test switch: this player asks for a multiplayer save once the game has run this many beats; 0 (default) never.",
      &net_SessionSaveTestAsk
    );

    TConVar<int32_t> gTConVar_net_SessionSaveTestAnswer(
      "net_SessionSaveTestAnswer",
      "Test switch: this player answers every save vote by itself, 1 yes or 0 no; -1 (default) asks the player.",
      &net_SessionSaveTestAnswer
    );
    TConVar<int32_t> gTConVar_net_SessionSaveTestRehost(
      "net_SessionSaveTestRehost",
      "Test switch: 1 makes this player ask to save and rehost once another player drops out; 0 (default) never.",
      &net_SessionSaveTestRehost
    );

    TConVar<int32_t> gTConVar_net_RejoinSendRate(
      "net_RejoinSendRate",
      "Bytes per second any one client may be sent while a restarted peer gets the game's history (net_RejoinAccept).",
      &net_RejoinSendRate
    );

    TConVar<int32_t> gTConVar_net_RejoinWindow(
      "net_RejoinWindow",
      "Packets that may be on the way on a link to a restarted peer of the same build; 32 as every other link.",
      &net_RejoinWindow
    );

    TConVar<int32_t> gTConVar_net_RejoinZstd(
      "net_RejoinZstd",
      "1 (default): the save for a restarted peer is packed with zstd; 0: with zlib, as replay keyframes are.",
      &net_RejoinZstd
    );

    TConVar<int32_t> gTConVar_net_RejoinFastSave(
      "net_RejoinFastSave",
      "1 (default): the save for a restarted peer goes through the fast archive; 0: the plain one.",
      &net_RejoinFastSave
    );

    TConVar<int32_t> gTConVar_net_RejoinKeyframes(
      "net_RejoinKeyframes",
      "1 (default): a restarted peer of the same build loads a save of the running game; "
      "0: it replays the game from the start (net_RejoinAccept).",
      &net_RejoinKeyframes
    );

    TConVar<int32_t> gTConVar_net_CheckOrderStreams(
      "net_CheckOrderStreams",
      "Check that each player's orders reached every player alike (CommandStreamCheck): 0 off, 1 report who "
      "(default), 2 report and stop the game. Next game.",
      &net_CheckOrderStreams
    );

    TConVar<int32_t> gTConVar_net_SocketRecvBuffer(
      "net_SocketRecvBuffer",
      "Receive buffer of the game's UDP socket in bytes (SO_RCVBUF); 0 keeps the system default. Next game.",
      &net_SocketRecvBuffer
    );

    TConVar<int32_t> gTConVar_net_SocketSendBuffer(
      "net_SocketSendBuffer",
      "Send buffer of the game's UDP socket in bytes (SO_SNDBUF); 0 keeps the system default. Next game.",
      &net_SocketSendBuffer
    );

    TConVar<int32_t> gTConVar_net_DebugAlterOrdersTo(
      "net_DebugAlterOrdersTo",
      "Test only: alter this client's checksum reports sent to the player with this client index (-1 off).",
      &net_DebugAlterOrdersTo
    );

    TConVar<bool> gTConVar_net_DebugCrash("net_DebugCrash", "If true, crash.", &net_DebugCrash);

    TConVar<int32_t> gTConVar_net_DebugLevel("net_DebugLevel", "Amount of network debug spew", &net_DebugLevel);

    TConVar<int32_t>
      gTConVar_net_AckDelay("net_AckDelay", "Number of milliseconds to delay before sending ACKs", &net_AckDelay);

    TConVar<int32_t>
      gTConVar_net_SendDelay("net_SendDelay", "Number of milliseconds to delay before sending Data", &net_SendDelay);

    TConVar<bool> gTConVar_net_LogPackets("net_LogPackets", "Log all incomming/outgoing packets.", &net_LogPackets);

    TConVar<int32_t> gTConVar_net_MinResendDelay(
      "net_MinResendDelay",
      "Minimum number of milliseconds to delay before resending a packet.",
      &net_MinResendDelay
    );

    TConVar<int32_t> gTConVar_net_MaxResendDelay(
      "net_MaxResendDelay",
      "Maximum number of milliseconds to delay before resending a packet.",
      &net_MaxResendDelay
    );

    TConVar<int32_t> gTConVar_net_MaxSendRate(
      "net_MaxSendRate",
      "Maximum number of bytes to send per second to any one client.",
      &net_MaxSendRate
    );

    TConVar<int32_t> gTConVar_net_MaxBacklog(
      "net_MaxBacklog",
      "Maximum number of bytes to backlog to any one client.",
      &net_MaxBacklog
    );

    TConVar<int32_t> gTConVar_net_CompressionMethod(
      "net_CompressionMethod",
      "Compression method, 0=none, 1=deflate.  Only takes effect when connections are first established.",
      &net_CompressionMethod
    );

    TConVar<float> gTConVar_net_ResendPingMultiplier(
      "net_ResendPingMultiplier",
      "The resend delay is ping*new_ResendPingMultiplier+net_ResendDelayBias.",
      &net_ResendPingMultiplier
    );

    TConVar<int32_t> gTConVar_net_ResendDelayBias(
      "net_ResendDelayBias",
      "The resend delay is ping*new_ResendPingMultiplier+net_ResendDelayBias.",
      &net_ResendDelayBias
    );
  } // namespace

  bool NET_FastRetransmitEnabled()
  {
    // The command line is read once; the console variable stays live.
    static const bool sFromCommandLine = CFG_GetArgOption("/fastretransmit", 0u, nullptr);
    return net_FastRetransmit != 0 || sFromCommandLine;
  }

  /**
   * Here rather than with the links (NetlinkPeers.cpp, client only) so the peer announcement, which every build
   * makes, can say it (EPeerFeature::NativeLinks).
   */
  bool NATIVENET_Enabled()
  {
    // `/nativenet` on the command line: /con runs on the first frame, after
    // the launcher's first messages. Read each time, not kept, as a match the
    // in-game launcher starts sets it for that match only (CFG_SetLaunchArgs).
    return net_NativeNet != 0 || CFG_GetArgOption("/nativenet", 0u, nullptr);
  }

  /**
   * Here for the same reason: a game that comes back to its match sets up its clients in every build (CRejoinFeed.cpp).
   */
  static std::atomic<std::int64_t> sLocalPlayerId{0};

  std::int64_t NETLINK_LocalId()
  {
    return sLocalPlayerId.load();
  }

  void NETLINK_SetLocalId(
    const std::int64_t id
  )
  {
    sLocalPlayerId.store(id);
  }

  int32_t NET_AckDelayMs()
  {
    return NET_FastRetransmitEnabled() ? std::min(net_AckDelay, net_FastAckDelay) : net_AckDelay;
  }

  void NET_CountFastRetransmits(
    const int count
  )
  {
    static std::atomic<std::uint64_t> sTotal{0};
    if (count <= 0) {
      return;
    }
    const std::uint64_t before = sTotal.fetch_add(static_cast<std::uint64_t>(count));
    const std::uint64_t after = before + static_cast<std::uint64_t>(count);
    if (before == 0 || before / 1000 != after / 1000) {
      scfa::Logf("NET: %llu packets resent early so far (net_FastRetransmit)", static_cast<unsigned long long>(after));
    }
  }

  namespace
  {
    std::atomic<std::int64_t> gReadyDepartureUs{0};
  } // namespace

  std::int64_t NET_GetReadyDepartureUs() noexcept
  {
    return gReadyDepartureUs.load(std::memory_order_relaxed);
  }

  void NET_NoteReadyLeftNow() noexcept
  {
    const std::int64_t nowUs = NET_SteadyClockMicroseconds();
    gReadyDepartureUs.store(
      std::max(gReadyDepartureUs.load(std::memory_order_relaxed), nowUs), std::memory_order_relaxed
    );
  }

  void NET_ResetReadyDeparture() noexcept
  {
    gReadyDepartureUs.store(0, std::memory_order_relaxed);
  }

  std::int64_t NET_SteadyClockMicroseconds() noexcept
  {
    return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch())
      .count();
  }
} // namespace moho

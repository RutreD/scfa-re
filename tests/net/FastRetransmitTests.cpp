// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// net_FastRetransmit (issue #237) and net_DuplicateGapMs (issue #529): which of the connection's own actions repairs a
// lost DATA packet, and in which order they come.
//
// Two real CNetUDPConnectors in this process, joined by peer transports (NetPeerTransport.h) that lose the first send
// of one DATA packet and watch every datagram: each DATA packet's first send, its copies (the first send's serial
// again) and its resends (a new serial). The checks are about which of these came and in which order, never about how
// long a run took against another run, so threads that run late make no check fail (issue #823). A timer may be late,
// but not early.
//
//   1. net_FastRetransmit resends a packet by the peer's mask (3 later packets received) or by its own timer, a
//      round trip after the send. Each is checked alone, with copies off and the ordinary resend timer an hour away:
//      for the mask the sender measures no round trip (the link clears what answers its packets), which its timer
//      needs; for the timer the link holds the later packets back until the resend, which the mask needs.
//   2. With copies every DATA packet gets one, and the lost packet's copy repairs it. The link loses the peer's
//      acknowledgements while a copy is still due, so none can come first; copies answer nothing.
//   3. Copies only after a resend (the default gate): none before the first resend, one for every packet after it.
//
// Build: cmake --build --preset clang-x64-release --target scfa_fast_retransmit_tests
// Run:   build\clang-x64-release\tests\scfa_fast_retransmit_tests.exe   (exit code = failures)

#include "NetTestSupport.h"

#include "moho/net/CMessage.h"
#include "moho/net/CNetUDPConnector.h"
#include "moho/net/Common.h"
#include "moho/net/IMessageReceiver.h"
#include "moho/net/INetConnection.h"
#include "moho/net/INetConnector.h"
#include "moho/net/LateAnswers.h"
#include "moho/net/NetConVars.h"
#include "moho/net/NetPeerTransport.h"
#include "moho/net/NetTransportEnums.h"
#include "moho/net/SNetPacket.h"

#include <algorithm>
#include <gtest/gtest.h>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <print>
#include <string>
#include <thread>
#include <utility>
#include <vector>

using namespace moho;

namespace
{
  using Clock = std::chrono::steady_clock;

  void Check(
    const bool ok,
    const char* what
  )
  {
    EXPECT_TRUE(ok) << what;
    std::println("{} {}", ok ? "ok  " : "FAIL", what);
  }

  constexpr unsigned kMessageType = 100;
  constexpr int kArmAt = 20;
  constexpr int kHourMs = 3'600'000;

  /**
   * SNetPacketHeader's fields, as the link reads them from a datagram.
   */
  constexpr std::size_t kSerialOffset = 5;
  constexpr std::size_t kInResponseToOffset = 7;
  constexpr std::size_t kSequenceOffset = 9;
  constexpr std::size_t kPayloadLengthOffset = 13;

  std::uint16_t Read16(
    const unsigned char* bytes,
    const std::size_t offset
  )
  {
    std::uint16_t value = 0;
    std::memcpy(&value, bytes + offset, sizeof(value));
    return value;
  }

  struct Arrivals final : IMessageReceiver
  {
    std::vector<int> order;

    void ReceiveMessage(
      CMessage* message,
      CMessageDispatcher* /*dispatcher*/
    ) override
    {
      int index = -1;
      if (message->GetSize() >= 3 + sizeof(index)) {
        std::memcpy(&index, &message->mBuff[3], sizeof(index));
      }
      order.push_back(index);
    }
  };

  enum class ERepair
  {
    None,
    Copy,
    Resend,
  };

  /**
   * What the link saw of one DATA sequence that A sent.
   */
  struct SSent
  {
    std::vector<std::uint16_t> serials; // the first send's, then each resend's
    bool copyDue = false;               // the connection queues a copy of this one
    int copies = 0;
    int resends = 0;
  };

  /**
   * Both ways of the link between A and B, and what it saw. Its lock is taken inside the connectors' sends, so a
   * thread holding it calls nothing that takes a connector's lock but the sender's own (A's GetPing on A's thread).
   */
  struct Link
  {
    std::mutex mutex;
    INetConnection* from = nullptr; // A's connection, for its ping as the link sees a send

    // What the run asks of the link.
    bool copies = false;                // net_DuplicateGapMs is on
    bool copiesAfterResendOnly = false; // and the default gate holds them until a resend
    bool clearAnswers = false;          // B's datagrams reach A with mInResponseTo 0: A measures no round trip
    bool holdLater = false;             // A's later DATA packets wait until the lost one is sent again
    bool dropAcksWhileCopyDue = false;  // B's datagrams are lost while a copy of A's is due

    // What it saw.
    bool armed = false;
    int lostSequence = -1;
    Clock::time_point lostAt{};
    float pingAtLoss = -1.0f;
    bool lostCopyDue = false; // a resend before the loss opened the gate for its copy
    ERepair repairedBy = ERepair::None;
    Clock::time_point repairedAt{};
    float pingAtRepair = -1.0f;
    bool resendSeen = false;
    std::map<std::uint16_t, SSent> sent;
    std::vector<std::vector<unsigned char>> held;
    int copiesAnswering = 0;    // copies whose mInResponseTo isn't 0
    int answeringDatagrams = 0; // datagrams either way whose mInResponseTo isn't 0, as delivered
    int acksLost = 0;

    bool CopyDue() const
    {
      return std::ranges::any_of(sent, [](const auto& entry) {
        return entry.second.copyDue && entry.second.copies == 0;
      });
    }
  };

  /**
   * A to B: loses the first send of the first new DATA packet once the link is armed, and records every DATA send.
   */
  struct ToB final : INetPeerTransport
  {
    std::shared_ptr<Link> link;
    CNetUDPConnector* to = nullptr;
    std::uint32_t fromAddr = 0;
    std::uint16_t fromPort = 0;

    void SendDatagram(
      const void* data,
      const std::size_t size
    ) override
    {
      const auto* bytes = static_cast<const unsigned char*>(data);
      bool pass = true;
      std::vector<std::vector<unsigned char>> release;
      if (size >= kNetPacketHeaderSize) {
        Link& l = *link;
        std::lock_guard lock(l.mutex);
        const std::uint16_t inResponseTo = Read16(bytes, kInResponseToOffset);
        if (bytes[0] == PT_Data) {
          const std::uint16_t sequence = Read16(bytes, kSequenceOffset);
          const std::uint16_t serial = Read16(bytes, kSerialOffset);
          const auto [it, first] = l.sent.try_emplace(sequence);
          SSent& s = it->second;
          const bool again = std::ranges::find(s.serials, serial) != s.serials.end();
          if (first) {
            s.serials.push_back(serial);
            s.copyDue =
              l.copies && Read16(bytes, kPayloadLengthOffset) != 0 && (!l.copiesAfterResendOnly || l.resendSeen);
            if (l.armed && l.lostSequence < 0) {
              l.lostSequence = sequence;
              l.lostAt = Clock::now();
              l.pingAtLoss = l.from != nullptr ? l.from->GetPing() : -1.0f;
              l.lostCopyDue = s.copyDue;
              pass = false; // lost on the way
            }
          } else if (again) {
            ++s.copies;
            l.copiesAnswering += inResponseTo != 0 ? 1 : 0;
          } else {
            s.serials.push_back(serial);
            ++s.resends;
            l.resendSeen = true;
          }
          if (pass && !first && static_cast<int>(sequence) == l.lostSequence && l.repairedBy == ERepair::None) {
            l.repairedBy = again ? ERepair::Copy : ERepair::Resend;
            l.repairedAt = Clock::now();
            l.pingAtRepair = l.from != nullptr ? l.from->GetPing() : -1.0f;
            release.swap(l.held);
          } else if (pass && l.holdLater && l.lostSequence >= 0 && l.repairedBy == ERepair::None) {
            l.held.emplace_back(bytes, bytes + size);
            pass = false;
          }
        }
        // Only what reaches B can be answered with a ping sample.
        l.answeringDatagrams += pass && inResponseTo != 0 ? 1 : 0;
        for (const std::vector<unsigned char>& h : release) {
          l.answeringDatagrams += Read16(h.data(), kInResponseToOffset) != 0 ? 1 : 0;
        }
      }
      if (pass) {
        NET_DeliverFromPeerTransport(to, fromAddr, fromPort, data, size);
      }
      for (const std::vector<unsigned char>& h : release) {
        NET_DeliverFromPeerTransport(to, fromAddr, fromPort, h.data(), h.size());
      }
    }
  };

  /**
   * B to A: passes B's datagrams, with mInResponseTo cleared or lost while a copy is due if the run asks.
   */
  struct ToA final : INetPeerTransport
  {
    std::shared_ptr<Link> link;
    CNetUDPConnector* to = nullptr;
    std::uint32_t fromAddr = 0;
    std::uint16_t fromPort = 0;

    void SendDatagram(
      const void* data,
      const std::size_t size
    ) override
    {
      std::vector<unsigned char> bytes(
        static_cast<const unsigned char*>(data), static_cast<const unsigned char*>(data) + size
      );
      if (bytes.size() >= kNetPacketHeaderSize) {
        Link& l = *link;
        std::lock_guard lock(l.mutex);
        if (l.dropAcksWhileCopyDue && l.CopyDue()) {
          ++l.acksLost;
          return;
        }
        if (l.clearAnswers) {
          std::memset(bytes.data() + kInResponseToOffset, 0, sizeof(std::uint16_t));
        }
        l.answeringDatagrams += Read16(bytes.data(), kInResponseToOffset) != 0 ? 1 : 0;
      }
      NET_DeliverFromPeerTransport(to, fromAddr, fromPort, bytes.data(), bytes.size());
    }
  };

  /**
   * One way of a handshake: `dropAll` loses every datagram; with `holdConnect` the next CONNECT is kept back (and any
   * after it lost) until Release() delivers it.
   */
  struct HandshakePipe final : INetPeerTransport
  {
    CNetUDPConnector* to = nullptr;
    std::uint32_t fromAddr = 0;
    std::uint16_t fromPort = 0;
    std::atomic<bool> dropAll{false};
    std::atomic<bool> holdConnect{false};
    std::atomic<int> connects{0};
    std::atomic<bool> holding{false};
    std::mutex mutex;
    std::vector<unsigned char> held;

    void SendDatagram(
      const void* data,
      const std::size_t size
    ) override
    {
      const auto* bytes = static_cast<const unsigned char*>(data);
      if (size > 0 && bytes[0] == PT_Connect) {
        connects.fetch_add(1);
        if (holdConnect.load()) {
          std::lock_guard lock(mutex);
          if (held.empty()) {
            held.assign(bytes, bytes + size);
            holding = true;
          }
          return;
        }
      }
      if (dropAll.load()) {
        return;
      }
      NET_DeliverFromPeerTransport(to, fromAddr, fromPort, data, size);
    }

    bool Release()
    {
      std::vector<unsigned char> bytes;
      {
        std::lock_guard lock(mutex);
        bytes.swap(held);
      }
      if (bytes.empty()) {
        return false;
      }
      NET_DeliverFromPeerTransport(to, fromAddr, fromPort, bytes.data(), bytes.size());
      return true;
    }
  };

  void Write(
    INetConnection* c,
    const int index
  )
  {
    CMessage m(MessageType(static_cast<std::uint8_t>(kMessageType)));
    m.Append(reinterpret_cast<const char*>(&index), sizeof(index));
    const std::string filler(40, 'x');
    m.Append(filler.data(), filler.size());
    c->Write(m);
  }

  struct RunSetup
  {
    int intervalMs = 66;
    int count = 40;
    bool fast = false;
    int duplicateGapMs = 0;
    int duplicateLossySeconds = 0;
    bool ordinaryTimerOff = true; // net_MinResendDelay an hour: no resend but the ones under test
    bool clearAnswers = false;
    bool holdLater = false;
    bool dropAcksWhileCopyDue = false;
    int afterRepair = 0; // messages still written after the lost packet is sent again
    bool peerAcksQuickly = false; // what B announced to A (issue #1472)
  };

  struct Result
  {
    bool inOrder = false;
    bool lost = false;
    bool lostCopyDue = false;
    ERepair repairedBy = ERepair::None;
    double repairAfterMs = -1.0; // from the loss to the lost packet's next send
    float pingAtLoss = -1.0f;    // A's ping as the lost packet left, and as it went again
    float pingAtRepair = -1.0f;
    int dataPackets = 0;
    int copiesDue = 0;     // packets the connection had to copy
    int copiesMissing = 0; // of those, packets without a copy
    int copiesNotDue = 0;  // copies of packets the gate held
    int resends = 0;
    int copiesAnswering = 0;
    int answeringDatagrams = 0;
    int acksLost = 0;
    std::int64_t pingSamples = 0; // ping samples both sides took during the run
  };

  /**
   * A sends `count` messages to B, one every `intervalMs`; the first new packet after message kArmAt is lost once.
   */
  Result RunRetransmit(
    const RunSetup& setup
  )
  {
    // Before the connectors exist: their threads read these.
    net_FastRetransmit = setup.fast ? 1 : 0;
    net_DuplicateGapMs = setup.duplicateGapMs;
    net_DuplicateLossySeconds = setup.duplicateLossySeconds;
    net_MinResendDelay = setup.ordinaryTimerOff ? kHourMs : 100;
    Result r;
    const std::int64_t samplesBefore = gNetTraffic.pingSamples.load();
    auto* a = static_cast<CNetUDPConnector*>(NET_MakeUDPConnector(0, {}));
    auto* b = static_cast<CNetUDPConnector*>(NET_MakeUDPConnector(0, {}));
    if (a == nullptr || b == nullptr) {
      return r;
    }
    constexpr std::uint32_t kAddrA = 0xC6336401; // 198.51.100.1
    constexpr std::uint32_t kAddrB = 0xC6336402; // 198.51.100.2
    auto link = std::make_shared<Link>();
    link->copies = setup.duplicateGapMs > 0;
    link->copiesAfterResendOnly = setup.duplicateLossySeconds > 0;
    link->clearAnswers = setup.clearAnswers;
    link->holdLater = setup.holdLater;
    link->dropAcksWhileCopyDue = setup.dropAcksWhileCopyDue;
    auto toB = std::make_shared<ToB>();
    toB->link = link;
    toB->to = b;
    toB->fromAddr = kAddrA;
    toB->fromPort = 1;
    auto toA = std::make_shared<ToA>();
    toA->link = link;
    toA->to = a;
    toA->fromAddr = kAddrB;
    toA->fromPort = 2;
    NET_SetPeerTransport(a, kAddrB, 2, toB);
    NET_SetPeerTransport(b, kAddrA, 1, toA);

    INetConnection* ab = a->Connect(kAddrB, 2);
    INetConnection* ba = b->Accept(kAddrA, 1);
    {
      std::lock_guard lock(link->mutex);
      link->from = ab;
    }
    ab->SetPeerAcksQuickly(setup.peerAcksQuickly);
    Arrivals atB;
    ba->PushReceiver(kMessageType, kMessageType + 1, &atB);

    const Clock::time_point start = Clock::now();
    const auto deadline =
      start + std::chrono::milliseconds(setup.intervalMs * (setup.count + setup.afterRepair) + 10'000);
    int next = 0;
    int afterRepair = 0;
    auto repaired = [&] {
      std::lock_guard lock(link->mutex);
      return link->repairedBy != ERepair::None;
    };
    while (Clock::now() < deadline) {
      const bool wantMore = next < setup.count || (repaired() && afterRepair < setup.afterRepair);
      if (!wantMore && static_cast<int>(atB.order.size()) >= next && (setup.afterRepair == 0 || repaired())) {
        break;
      }
      if (wantMore && Clock::now() >= start + std::chrono::milliseconds(setup.intervalMs * next)) {
        if (next == kArmAt) {
          std::lock_guard lock(link->mutex);
          link->armed = true; // the next DATA packet a sends is lost once
        }
        if (next >= setup.count) {
          ++afterRepair;
        }
        Write(ab, next++);
        a->Push();
      }
      a->Pull();
      b->Pull();
      a->Push();
      b->Push();
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }

    // The last packets' copies are due after B has their messages: wait for them, not for a time.
    while (Clock::now() < deadline) {
      {
        std::lock_guard lock(link->mutex);
        if (!link->CopyDue()) {
          break;
        }
      }
      a->Pull();
      b->Pull();
      a->Push();
      b->Push();
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }

    r.inOrder = static_cast<int>(atB.order.size()) == next && next >= setup.count;
    for (int i = 0; r.inOrder && i < next; ++i) {
      r.inOrder = atB.order[static_cast<std::size_t>(i)] == i;
    }
    {
      std::lock_guard lock(link->mutex);
      r.lost = link->lostSequence >= 0;
      r.lostCopyDue = link->lostCopyDue;
      r.repairedBy = link->repairedBy;
      if (link->repairedBy != ERepair::None) {
        r.repairAfterMs = std::chrono::duration<double, std::milli>(link->repairedAt - link->lostAt).count();
      }
      r.pingAtLoss = link->pingAtLoss;
      r.pingAtRepair = link->pingAtRepair;
      for (const auto& [sequence, s] : link->sent) {
        ++r.dataPackets;
        r.resends += s.resends;
        if (s.copyDue) {
          ++r.copiesDue;
          r.copiesMissing += s.copies == 0 ? 1 : 0;
        } else {
          r.copiesNotDue += s.copies;
        }
      }
      r.copiesAnswering = link->copiesAnswering;
      r.answeringDatagrams = link->answeringDatagrams;
      r.acksLost = link->acksLost;
    }
    r.pingSamples = gNetTraffic.pingSamples.load() - samplesBefore;

    ba->RemoveReceiver(kMessageType, kMessageType + 1, &atB);
    {
      // The ends of both streams pass: B's end isn't lost waiting for A's last copy, with the ordinary timer an hour
      // away.
      std::lock_guard lock(link->mutex);
      link->dropAcksWhileCopyDue = false;
      link->holdLater = false;
    }
    // Both gone before the next run, whose connectors may take their memory, which these pipes deliver to.
    Check(net_test::EndConnected(a, ab, b, ba), "both connectors gone before the next run");
    net_FastRetransmit = 0;
    net_DuplicateGapMs = 0;
    net_DuplicateLossySeconds = 10;
    net_MinResendDelay = 100;
    return r;
  }

  const char* RepairName(
    const ERepair repair
  )
  {
    return repair == ERepair::Copy ? "its copy" : repair == ERepair::Resend ? "a resend" : "nothing";
  }

  void Report(
    const char* label,
    const Result& r
  )
  {
    std::println(
      "  {}: lost {}, sent again by {} {:.1f} ms after the loss (A's ping {:.1f} then {:.1f} ms); {} DATA packets, {} "
      "resends, copies due {} (missing {}), copies not due {}, B's datagrams lost {}",
      label,
      r.lost ? "yes" : "no",
      RepairName(r.repairedBy),
      r.repairAfterMs,
      r.pingAtLoss,
      r.pingAtRepair,
      r.dataPackets,
      r.resends,
      r.copiesDue,
      r.copiesMissing,
      r.copiesNotDue,
      r.acksLost
    );
    Check(r.lost && r.inOrder, "every message arrived once and in order after the loss");
  }
} // namespace

// The peer's mask alone: A measures no round trip, so its own timer can't run, and the ordinary one is an hour away.
// The lost packet is sent again once B reports 3 later packets, which only net_FastRetransmit does; a fast sender (a
// message every 5 ms) gives B those packets soon.
TEST(
  Existing_FastRetransmit,
  ThePeersMaskResendsTheLostPacket
)
{
  ASSERT_TRUE(NET_Init()) << "NET_Init failed";
  RunSetup setup;
  setup.intervalMs = 5;
  setup.count = 80;
  setup.fast = true;
  setup.clearAnswers = true;
  const Result r = RunRetransmit(setup);
  Report("by the mask (message every 5 ms)", r);
  Check(r.repairedBy == ERepair::Resend, "the lost packet was resent");
  Check(r.pingAtLoss == 0.0f && r.pingAtRepair == 0.0f, "A had no round trip: its own timer couldn't resend it");
  Check(r.repairAfterMs + 1.0 >= 5.0, "not before the 5 ms the mask waits after a send");
}

/**
 * The switch's timer alone: the link holds every later DATA packet back until the lost one goes again, so B can report
 * none of them, and the ordinary timer is an hour away. At the game's rate (a message every 66 ms) the timer resends
 * it a round trip after the send (net_FastResendPings of them, at least 10 ms), not earlier.
 */
TEST(
  Existing_FastRetransmit,
  TheRoundTripTimerResendsTheLostPacket
)
{
  ASSERT_TRUE(NET_Init()) << "NET_Init failed";
  RunSetup setup;
  setup.fast = true;
  setup.holdLater = true;
  setup.peerAcksQuickly = true;
  const Result r = RunRetransmit(setup);
  Report("by the timer (message every 66 ms)", r);
  Check(r.repairedBy == ERepair::Resend, "the lost packet was resent");
  Check(r.pingAtLoss > 0.0f, "A had measured a round trip before the loss");
  const double dueMs = std::max(static_cast<double>(r.pingAtLoss) * net_FastResendPings, 10.0);
  std::println("  due {:.1f} ms after the loss", dueMs);
  Check(r.repairAfterMs + 1.0 >= dueMs, "not before its round trip timer");
}

/**
 * Issue #1472: the original game holds an acknowledgement back for up to 25 ms (net_AckDelay). The first resend to a
 * peer known to do so waits that long after the round trip, so it doesn't overtake the answer.
 */
TEST(
  FastRetransmit,
  TheTimerWaitsForAPeerThatAnswersLate
)
{
  ASSERT_TRUE(NET_Init()) << "NET_Init failed";
  RunSetup setup;
  setup.fast = true;
  setup.holdLater = true;
  const Result r = RunRetransmit(setup);
  Report("to a peer that answers late", r);
  EXPECT_EQ(r.repairedBy, ERepair::Resend);
  EXPECT_GT(r.pingAtLoss, 0.0f);
  EXPECT_GE(r.repairAfterMs + 1.0, static_cast<double>(r.pingAtLoss) + net_AckDelay);
}

/**
 * Issue #529 (net_DuplicateGapMs, always on): every DATA packet gets a copy, and the lost packet's copy repairs the
 * loss. B's acknowledgements are lost while a copy is due, so none comes first however late A's thread runs, and the
 * ordinary timer is an hour away. A copy answers nothing (mInResponseTo 0), so it adds no ping sample.
 */
TEST(
  Existing_FastRetransmit,
  EveryPacketGetsACopyAndTheCopyRepairsTheLoss
)
{
  ASSERT_TRUE(NET_Init()) << "NET_Init failed";
  RunSetup setup;
  setup.duplicateGapMs = 20;
  setup.duplicateLossySeconds = 0; // always
  setup.dropAcksWhileCopyDue = true;
  const Result r = RunRetransmit(setup);
  Report("a copy 20 ms after each DATA packet", r);
  std::println(
    "  ping samples {}, datagrams that answer one {}, copies that answer {}",
    static_cast<long long>(r.pingSamples),
    r.answeringDatagrams,
    r.copiesAnswering
  );
  Check(r.repairedBy == ERepair::Copy, "the lost packet's copy repaired it");
  Check(r.copiesDue > 0 && r.copiesMissing == 0, "every DATA packet got its copy");
  Check(r.resends == 0, "no packet was resent");
  Check(r.copiesAnswering == 0, "no copy answers anything");
  Check(r.pingSamples <= r.answeringDatagrams, "ping samples only from datagrams that answer one");
}

/**
 * The default gate (net_DuplicateLossySeconds 10): a packet gets a copy only when it leaves after a resend. The lost
 * packet is the first loss, so it gets none and waits for the ordinary timer, unless a late thread let the timer resend
 * an earlier packet first; then its copy may come before the resend, and either repairs it. A resend opens the gate,
 * and every DATA packet after it gets a copy.
 */
TEST(
  Existing_FastRetransmit,
  CopiesStartAfterTheFirstResend
)
{
  ASSERT_TRUE(NET_Init()) << "NET_Init failed";
  RunSetup setup;
  setup.duplicateGapMs = 20;
  setup.duplicateLossySeconds = 10;
  setup.ordinaryTimerOff = false;
  setup.dropAcksWhileCopyDue = true;
  setup.afterRepair = 5;
  const Result r = RunRetransmit(setup);
  Report("copies after a resend only", r);
  std::println("  a resend before the loss: {}", r.lostCopyDue ? "yes" : "no");
  Check(
    r.lostCopyDue ? r.repairedBy != ERepair::None : r.repairedBy == ERepair::Resend,
    "the lost packet, with no resend before it, was repaired by a resend, not a copy"
  );
  Check(r.copiesNotDue == 0, "no copy of a packet sent before the first resend");
  Check(r.copiesDue > 0 && r.copiesMissing == 0, "every DATA packet after the resend got its copy");
}

namespace
{
  /**
   * The link of RunAnswerAfterResend: it may keep B's answers back, lose a packet, and counts what each message's
   * packets were.
   */
  struct AnswerLink
  {
    std::mutex mutex;
    bool holdAnswers = false; // B's datagrams wait in `answers` for the test
    bool loseFirst = false;   // the next new DATA packet is lost
    bool delayFirst = false;  // the next new DATA packet arrives behind the resend of the one after it
    std::vector<unsigned char> delayed;
    std::uint16_t delayedSequence = 0;
    bool loseResends = false; // and so is every resend
    int resends = 0;
    std::map<std::uint16_t, std::vector<std::uint16_t>> serials; // by sequence, each send's
    std::vector<std::vector<unsigned char>> answers;
  };

  struct AnswerToB final : INetPeerTransport
  {
    std::shared_ptr<AnswerLink> link;
    CNetUDPConnector* to = nullptr;

    void SendDatagram(
      const void* data,
      const std::size_t size
    ) override
    {
      const auto* bytes = static_cast<const unsigned char*>(data);
      std::vector<unsigned char> behind;
      if (size >= kNetPacketHeaderSize && bytes[0] == PT_Data) {
        const std::lock_guard lock(link->mutex);
        std::vector<std::uint16_t>& serials = link->serials[Read16(bytes, kSequenceOffset)];
        const std::uint16_t serial = Read16(bytes, kSerialOffset);
        const bool first = serials.empty();
        const bool resend = !first && std::ranges::find(serials, serial) == serials.end();
        serials.push_back(serial);
        link->resends += resend ? 1 : 0;
        if (first && std::exchange(link->delayFirst, false)) {
          link->delayed.assign(bytes, bytes + size);
          link->delayedSequence = Read16(bytes, kSequenceOffset);
          return;
        }
        if (resend && !link->delayed.empty() && Read16(bytes, kSequenceOffset) != link->delayedSequence) {
          behind = std::exchange(link->delayed, {});
        }
        if ((first && std::exchange(link->loseFirst, false)) || (resend && link->loseResends)) {
          return;
        }
      }
      NET_DeliverFromPeerTransport(to, 0xC6336401, 1, data, size);
      if (!behind.empty()) {
        NET_DeliverFromPeerTransport(to, 0xC6336401, 1, behind.data(), behind.size());
      }
    }
  };

  struct AnswerToA final : INetPeerTransport
  {
    std::shared_ptr<AnswerLink> link;
    CNetUDPConnector* to = nullptr;

    void SendDatagram(
      const void* data,
      const std::size_t size
    ) override
    {
      const auto* bytes = static_cast<const unsigned char*>(data);
      {
        const std::lock_guard lock(link->mutex);
        if (link->holdAnswers) {
          link->answers.emplace_back(bytes, bytes + size);
          return;
        }
      }
      NET_DeliverFromPeerTransport(to, 0xC6336402, 2, data, size);
    }
  };

  /**
   * A resends one packet: it was lost, or B has it and its answer only comes after the resend, or it was lost and an
   * older one, long on its way, arrives behind the resend and is what B's answer names. Then messages go on, each
   * answered when its copy, due after 20 ms, has left or when a quarter of a second brought none, so a slow machine
   * changes nothing. Whether five messages in a row come without a copy, and five with one.
   */
  struct AnswerResult
  {
    bool resent = false;
    bool withoutCopies = false;
    bool withCopies = false;
  };
  enum class EFirstSend
  {
    Arrived,
    Lost,
    LostBehindALateOne,
  };
  AnswerResult RunAnswerAfterResend(
    const EFirstSend first
  )
  {
    net_FastRetransmit = 0;
    net_DuplicateGapMs = 20;
    net_DuplicateLossySeconds = 60; // a loss counts for the whole run
    net_MinResendDelay = 100;
    AnswerResult r;
    auto* a = static_cast<CNetUDPConnector*>(NET_MakeUDPConnector(0, {}));
    auto* b = static_cast<CNetUDPConnector*>(NET_MakeUDPConnector(0, {}));
    if (a == nullptr || b == nullptr) {
      return r;
    }
    const auto link = std::make_shared<AnswerLink>();
    const auto toB = std::make_shared<AnswerToB>();
    toB->link = link;
    toB->to = b;
    const auto toA = std::make_shared<AnswerToA>();
    toA->link = link;
    toA->to = a;
    NET_SetPeerTransport(a, 0xC6336402, 2, toB);
    NET_SetPeerTransport(b, 0xC6336401, 1, toA);
    INetConnection* const ab = a->Connect(0xC6336402, 2);
    INetConnection* const ba = b->Accept(0xC6336401, 1);
    Arrivals atB;
    ba->PushReceiver(kMessageType, kMessageType + 1, &atB);
    int next = 0;
    const auto deliver = [&] {
      std::vector<std::vector<unsigned char>> due;
      {
        const std::lock_guard lock(link->mutex);
        due = std::exchange(link->answers, {});
      }
      for (const std::vector<unsigned char>& answer : due) {
        NET_DeliverFromPeerTransport(a, 0xC6336402, 2, answer.data(), answer.size());
      }
    };
    Write(ab, next++);
    (void)net_test::Pump(a, b, [&] {
      return atB.order.size() == 1u && ab->UnsentBytes() == 0u;
    });

    {
      const std::lock_guard lock(link->mutex);
      link->holdAnswers = true;
      link->loseFirst = first == EFirstSend::Lost;
      link->loseResends = first == EFirstSend::Arrived;
      link->delayFirst = first == EFirstSend::LostBehindALateOne;
      link->resends = 0;
    }
    Write(ab, next++);
    if (first == EFirstSend::LostBehindALateOne) {
      (void)net_test::Pump(a, b, [&] {
        const std::lock_guard lock(link->mutex);
        link->loseFirst = !link->delayed.empty();
        return link->loseFirst;
      });
      Write(ab, next++);
    }
    const int resends = first == EFirstSend::LostBehindALateOne ? 2 : 1;
    r.resent = net_test::Pump(a, b, [&] {
      const std::lock_guard lock(link->mutex);
      return link->resends >= resends && link->delayed.empty() && !link->answers.empty();
    });
    net_MinResendDelay = kHourMs; // no other packet is sent again
    deliver();

    int plain = 0;
    int copied = 0;
    for (int message = 0; message < 60 && !r.withoutCopies && !r.withCopies; ++message) {
      const auto sends = [&] {
        const std::lock_guard lock(link->mutex);
        return std::pair(link->serials.size(), link->serials.rbegin()->second.size());
      };
      const std::size_t before = sends().first;
      Write(ab, next++);
      (void)net_test::Pump(a, b, [&] {
        return sends().first > before;
      });
      const bool copy = net_test::Pump(
                          a,
                          b,
                          [&, sent = Clock::now()] {
        return sends().second > 1u || Clock::now() - sent >= std::chrono::milliseconds(250);
      }
                        ) &&
        sends().second > 1u;
      deliver();
      plain = copy ? 0 : plain + 1;
      copied = copy ? copied + 1 : 0;
      r.withoutCopies = plain >= 5;
      r.withCopies = copied >= 5;
    }

    ba->RemoveReceiver(kMessageType, kMessageType + 1, &atB);
    {
      const std::lock_guard lock(link->mutex);
      link->holdAnswers = false;
      link->loseResends = false;
    }
    deliver();
    net_MinResendDelay = 100;
    Check(net_test::EndConnected(a, ab, b, ba), "both connectors gone before the next run");
    net_DuplicateGapMs = 0;
    net_DuplicateLossySeconds = 10;
    return r;
  }
} // namespace

/**
 * Issue #1472: copies follow a loss, not a resend. A packet whose answer came after its resend had arrived.
 */
TEST(
  FastRetransmit,
  AResendThatWasNotNeededStartsNoCopies
)
{
  ASSERT_TRUE(NET_Init()) << "NET_Init failed";
  const AnswerResult early = RunAnswerAfterResend(EFirstSend::Arrived);
  EXPECT_TRUE(early.resent);
  EXPECT_TRUE(early.withoutCopies);
  const AnswerResult lost = RunAnswerAfterResend(EFirstSend::Lost);
  EXPECT_TRUE(lost.resent);
  EXPECT_TRUE(lost.withCopies);
  const AnswerResult overtaken = RunAnswerAfterResend(EFirstSend::LostBehindALateOne);
  EXPECT_TRUE(overtaken.resent);
  EXPECT_TRUE(overtaken.withCopies);
}

/**
 * Issue #1472: a peer counts as late when a good part of its answers would come behind the quick resend and before the
 * patient one. Losses, which come after both, and a link that is slow all along don't make it one.
 */
TEST(
  LateAnswers,
  AreAShareOfTheAnswers
)
{
  constexpr float kQuick = 69.0f;
  constexpr float kPatient = 90.0f;
  const auto after = [](const int every, const float answerMs) {
    CLateAnswers answers;
    for (int i = 1; i <= 300; ++i) {
      answers.Note(i % every == 0 ? answerMs : 60.0f, kQuick, kPatient);
    }
    return answers.Late();
  };
  EXPECT_TRUE(after(4, 80.0f)); // the original game: a quarter to a third of them
  EXPECT_FALSE(after(50, 80.0f));
  EXPECT_FALSE(after(2, 60.0f));
  EXPECT_FALSE(after(2, 200.0f)); // lost
  CLateAnswers answers;
  for (int i = 0; i < 100; ++i) {
    answers.Note(240.0f, 253.0f, 250.0f); // from 200 ms round trip up the quick resend is the later one
  }
  EXPECT_FALSE(answers.Late());
  int needed = 0;
  while (!answers.Late() && needed < 100) {
    answers.Note(80.0f, kQuick, kPatient);
    ++needed;
  }
  EXPECT_LE(needed, 5);
  int back = 0;
  while (answers.Late() && back < 100) {
    answers.Note(60.0f, kQuick, kPatient);
    ++back;
  }
  EXPECT_LE(back, 32);
}

TEST(
  LateAnswers,
  ToAResentPacketSayWhetherItWasLost
)
{
  // The packet left as 65530, then others, and once more as 4.
  const auto lost = [](const std::uint16_t answered, const float afterMs, const bool toACopy = false) {
    return ShowsALoss(SResendAnswer{65530, 4, answered, toACopy, afterMs, 90.0f});
  };
  EXPECT_FALSE(lost(65530, 95.0f));
  EXPECT_FALSE(lost(2, 95.0f));
  EXPECT_TRUE(lost(4, 140.0f));
  EXPECT_TRUE(lost(9, 140.0f));
  EXPECT_TRUE(lost(65500, 140.0f)); // something older that came late
  EXPECT_TRUE(lost(0, 140.0f));
  EXPECT_TRUE(lost(2, 140.0f, true));
  EXPECT_FALSE(lost(4, 80.0f)); // one answer to both sends
}

/**
 * The connection finds it out by itself: every third answer is later than the others. With net_AckDelay 150 the quick
 * resend and the patient one are more than 100 ms apart, which a slow machine doesn't miss.
 */
TEST(
  LateAnswers,
  AreNoticedByTheConnection
)
{
  ASSERT_TRUE(NET_Init()) << "NET_Init failed";
  net_FastRetransmit = 0;
  net_DuplicateGapMs = 0;
  net_MinResendDelay = kHourMs;
  auto* const a = static_cast<CNetUDPConnector*>(NET_MakeUDPConnector(0, {}));
  auto* const b = static_cast<CNetUDPConnector*>(NET_MakeUDPConnector(0, {}));
  ASSERT_TRUE(a != nullptr && b != nullptr);
  const auto link = std::make_shared<AnswerLink>();
  const auto toB = std::make_shared<AnswerToB>();
  toB->link = link;
  toB->to = b;
  const auto toA = std::make_shared<AnswerToA>();
  toA->link = link;
  toA->to = a;
  NET_SetPeerTransport(a, 0xC6336402, 2, toB);
  NET_SetPeerTransport(b, 0xC6336401, 1, toA);
  INetConnection* const ab = a->Connect(0xC6336402, 2);
  INetConnection* const ba = b->Accept(0xC6336401, 1);
  Arrivals atB;
  ba->PushReceiver(kMessageType, kMessageType + 1, &atB);
  Write(ab, 0);
  (void)net_test::Pump(a, b, [&] {
    return atB.order.size() == 1u && ab->UnsentBytes() == 0u;
  });
  net_AckDelay = 150;
  net_MinResendDelay = 1000; // the patient resend is never later than the shipped one
  const auto* const connection = static_cast<const CNetUDPConnection*>(ab);
  EXPECT_FALSE(connection->PeerAcksLate());
  const auto hold = [&](const bool held) {
    const std::lock_guard lock(link->mutex);
    link->holdAnswers = held;
  };
  hold(true);
  const Clock::time_point end = Clock::now() + std::chrono::seconds(30);
  for (int next = 1; Clock::now() < end && !connection->PeerAcksLate(); ++next) {
    Write(ab, next);
    const Clock::time_point sent = Clock::now();
    const std::chrono::milliseconds wait(next % 3 == 0 ? 270 : 0); // b answers after 150
    (void)net_test::Pump(a, b, [&] {
      if (Clock::now() - sent < wait) {
        return false;
      }
      std::vector<std::vector<unsigned char>> due;
      {
        const std::lock_guard lock(link->mutex);
        due = std::exchange(link->answers, {});
      }
      for (const std::vector<unsigned char>& answer : due) {
        NET_DeliverFromPeerTransport(a, 0xC6336402, 2, answer.data(), answer.size());
      }
      return !due.empty();
    });
  }
  net_AckDelay = 25;
  net_MinResendDelay = 100;
  EXPECT_TRUE(connection->PeerAcksLate());
  ab->SetPeerAcksQuickly(true); // what it announces counts for more
  EXPECT_FALSE(connection->PeerAcksLate());
  hold(false);
  ba->RemoveReceiver(kMessageType, kMessageType + 1, &atB);
  EXPECT_TRUE(net_test::EndConnected(a, ab, b, ba));
}

namespace
{
  struct LateConnectResult
  {
    bool held = false;         // a CONNECT of a's was kept back while b answered
    bool bothUp = false;       // a's first message reached b before that CONNECT
    bool delivered = false;    // the late CONNECT then reached b
    bool bUp = false;          // b's connection to a is still up after it
    bool aliveAfter = false;   // a's next message reached b
    bool pendingAfter = false; // b made a new pending connection for a
  };

  /**
   * Both sides connect to each other, as the game's peers do. b's datagrams are lost at first, so a keeps sending
   * CONNECTs while b answers the first; one of them is kept back, b's ANSWER is let through.
   */
  LateConnectResult RunLateConnect(
    const bool guard
  )
  {
    net_LateConnectGuard = guard ? 1 : 0;
    LateConnectResult r;
    auto* a = static_cast<CNetUDPConnector*>(NET_MakeUDPConnector(0, {}));
    auto* b = static_cast<CNetUDPConnector*>(NET_MakeUDPConnector(0, {}));
    if (a == nullptr || b == nullptr) {
      return r;
    }
    constexpr std::uint32_t kAddrA = 0xC6336401; // 198.51.100.1
    constexpr std::uint32_t kAddrB = 0xC6336402; // 198.51.100.2
    auto toB = std::make_shared<HandshakePipe>();
    toB->to = b;
    toB->fromAddr = kAddrA;
    toB->fromPort = 1;
    auto toA = std::make_shared<HandshakePipe>();
    toA->to = a;
    toA->fromAddr = kAddrB;
    toA->fromPort = 2;
    toA->dropAll = true;
    NET_SetPeerTransport(a, kAddrB, 2, toB);
    NET_SetPeerTransport(b, kAddrA, 1, toA);

    INetConnection* ab = a->Connect(kAddrB, 2);
    INetConnection* ba = b->Connect(kAddrA, 1);
    Arrivals atB;
    ba->PushReceiver(kMessageType, kMessageType + 1, &atB);

    // a's first CONNECT puts b in Answering; wait for a's resend a second later, then keep the next one back.
    (void)net_test::Pump(a, b, [&] {
      return toB->connects.load() >= 2;
    });
    toB->holdConnect = true;
    r.held = net_test::Pump(a, b, [&] {
      return toB->holding.load();
    });
    toA->dropAll = false;
    Write(ab, 0);
    r.bothUp = net_test::Pump(a, b, [&] {
      return atB.order.size() >= 1;
    });

    r.delivered = toB->Release();
    (void)net_test::Pump(a, b, [&, until = Clock::now() + std::chrono::milliseconds(200)] {
      return Clock::now() >= until;
    });
    {
      fa::recursive_mutex::scoped_lock lock{b->lock_};
      r.bUp = static_cast<CNetUDPConnection*>(ba)->GetConnectionState() == kNetStateEstablishing;
    }
    Write(ab, 1);
    r.aliveAfter = net_test::Pump(a, b, [&] {
      return atB.order.size() >= 2;
    });
    u_long pendingAddr = 0;
    u_short pendingPort = 0;
    r.pendingAfter = b->FindNextAddress(pendingAddr, pendingPort);

    ba->RemoveReceiver(kMessageType, kMessageType + 1, &atB);
    (void)net_test::EndConnected(a, ab, b, ba);
    net_LateConnectGuard = 1;
    return r;
  }
} // namespace

// Issue #529 (net_LateConnectGuard): a late CONNECT of the session a connection is already up with. As shipped (0) it
// ends the connection and leaves a pending one that nothing accepts once the game loads; with the guard (the default)
// the connection stays up and carries the next message.
TEST(
  Existing_FastRetransmit,
  LateConnect
)
{
  ASSERT_TRUE(NET_Init()) << "NET_Init failed";
  net_FastRetransmit = 0;
  for (const bool guard : {false, true}) {
    const LateConnectResult r = RunLateConnect(guard);
    std::println(
      "  net_LateConnectGuard {}: held {}, up before {}, delivered {}, b up after {}, next message {}, new pending {}",
      guard ? 1 : 0,
      r.held,
      r.bothUp,
      r.delivered,
      r.bUp,
      r.aliveAfter,
      r.pendingAfter
    );
    Check(r.held && r.bothUp && r.delivered, "a CONNECT kept back, both sides up, then the CONNECT delivered");
    if (guard) {
      Check(r.bUp && r.aliveAfter && !r.pendingAfter, "guard: b's connection stays up and carries the next message");
    } else {
      Check(!r.bUp && !r.aliveAfter && r.pendingAfter, "as shipped: b's connection ends and a pending one is made");
    }
  }
}

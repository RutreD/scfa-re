// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The placer netlink hands to libjuice and libdatachannel (issue #959): each library thread is
// placed once, at its first callback. These tests belong to netlink's own program, whose links
// need no engine; the placer here only counts its calls and remembers the thread it ran on.
// What a placement does to a real thread's class is read back in tests/core/ThreadWorkTests.cpp.

#include "netlink/Link.h"
#include "netlink/ThreadPlacer.h"
#include "netlink/WebRtc.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

using namespace scfa::netlink;

namespace
{
  /**
   * The placer a test hands in: counts its calls and remembers every thread it ran on.
   */
  struct CountingPlacer
  {
    std::atomic<int> calls{0};
    std::atomic<bool> markAfterSend{false}; // set just before the delayed copy is sent
    std::mutex mutex;
    std::set<std::thread::id> threads;
    std::set<std::thread::id> threadsAfterMark; // placed after that mark: the delayed sender's thread is among them

    [[nodiscard]] ThreadPlacer Fn(
      const std::shared_ptr<CountingPlacer>& self
    )
    {
      const auto& keep = self;
      return [keep] {
        ++keep->calls;
        std::lock_guard lock(keep->mutex);
        keep->threads.insert(std::this_thread::get_id());
        if (keep->markAfterSend.load()) {
          keep->threadsAfterMark.insert(std::this_thread::get_id());
        }
      };
    }

    [[nodiscard]] bool Placed(
      const std::thread::id thread
    )
    {
      std::lock_guard lock(mutex);
      return threads.contains(thread);
    }
  };

  /**
   * What onData saw: the thread it ran on, and whether the placer had already run on that thread.
   */
  struct SeenData
  {
    std::shared_ptr<CountingPlacer> placer = std::make_shared<CountingPlacer>();
    std::mutex mutex;
    std::thread::id thread;
    bool placedHere = false;
  };

  auto OnDataOf(
    const std::shared_ptr<SeenData>& seen
  )
  {
    return [seen](const std::uint8_t*, std::size_t) {
      std::lock_guard lock(seen->mutex);
      seen->thread = std::this_thread::get_id();
      seen->placedHere = seen->placer->Placed(seen->thread);
    };
  }

  bool WaitFor(
    const std::function<bool()>& ready,
    const int tries = 1000
  )
  {
    for (int i = 0; i < tries && !ready(); ++i) {
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    return ready();
  }

  /**
   * A ticker that stops and joins itself when its scope ends, so a failed ASSERT (which returns
   * from the test) reports the failure instead of ending on the joinable thread. Declared after
   * the links it ticks, so it ends before them.
   */
  struct Ticker
  {
    std::atomic<bool> stop{false};
    std::thread thread;

    Ticker() = default;
    Ticker(const Ticker&) = delete;
    Ticker& operator=(const Ticker&) = delete;
    ~Ticker()
    {
      Stop();
    }

    template <class F>
    void Start(
      F&& tick
    )
    {
      thread = std::thread([this, tick = std::forward<F>(tick)] {
        while (!stop.load()) {
          tick();
          std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
      });
    }

    void Stop()
    {
      stop = true;
      if (thread.joinable()) {
        thread.join();
      }
    }
  };

  /**
   * The gate a round-4 test's placer waits on (issue #959). Every wait is bounded, so a failed
   * test still ends by itself: the placer gives up after 15 s whatever the test did.
   */
  struct DelayedCopyGate
  {
    std::atomic<bool> armed{false}; // the placer blocks only once armed: libjuice calls it first, unarmed
    std::atomic<bool> entered{false};
    std::atomic<bool> release{false};
    std::atomic<bool> placerReturned{false};
    std::atomic<bool> closeBegan{false};
    std::atomic<bool> closeDone{false};
    std::mutex mutex;
    std::condition_variable changed;

    void Release()
    {
      release.store(true);
      std::lock_guard lock(mutex);
      changed.notify_all();
    }

    bool WaitRelease()
    {
      std::unique_lock lock(mutex);
      return changed.wait_for(lock, std::chrono::seconds(15), [this] {
        return release.load();
      });
    }
  };
} // namespace

TEST(
  NetlinkThreadPlacer,
  PlacedOncePerThread
)
{
  const auto placer = std::make_shared<CountingPlacer>();
  const ThreadPlacer fn = placer->Fn(placer);
  std::thread::id worker;
  std::thread([fn, &worker] {
    PlaceThisThreadOnce(fn);
    PlaceThisThreadOnce(fn);
    worker = std::this_thread::get_id();
  }).join();
  EXPECT_EQ(placer->calls.load(), 1);
  EXPECT_TRUE(placer->Placed(worker));
  EXPECT_NE(worker, std::this_thread::get_id());
  PlaceThisThreadOnce(ThreadPlacer{}); // an empty placer asks for nothing, and must not crash
}

TEST(
  NetlinkThreadPlacer,
  TheJuiceThreadAndTheDelayedSenderArePlaced
)
{
  const auto seen = std::make_shared<SeenData>();
  const auto onData = OnDataOf(seen);
  { // a placer-less pair first, whose delayed copy starts the delayed sender with no placer
    const auto seenFree = std::make_shared<SeenData>();
    const auto onDataFree = OnDataOf(seenFree);
    struct FreeSide
    {
      std::unique_ptr<Link> link;
    };
    FreeSide a;
    FreeSide b;
    const auto callbacksFree = [&onDataFree](FreeSide& other) {
      LinkCallbacks cb;
      cb.onSignal = [&other](const CandidatesMessage& m) {
        other.link->OnSignal(*CandidatesMessageFromJson(ToJson(m)));
      };
      cb.onData = onDataFree;
      return cb;
    };
    LinkOptions oa;
    oa.localId = 1;
    oa.bindAddress = "127.0.0.1"; // no firewall asks about a program that only this computer reaches
    oa.remoteId = 2;
    oa.offerer = true;
    oa.duplicateGapMs = 1;
    LinkOptions ob = oa;
    ob.localId = 2;
    ob.remoteId = 1;
    ob.offerer = false;
    ob.duplicateGapMs = -1;
    a.link = std::make_unique<Link>(oa, callbacksFree(b));
    b.link = std::make_unique<Link>(ob, callbacksFree(a));
    Ticker ticker;
    ticker.Start([&] {
      a.link->Tick();
      b.link->Tick();
    });
    a.link->Start();
    b.link->Start();
    ASSERT_TRUE(
      WaitFor([&] {
      return a.link->IsConnected() && b.link->IsConnected();
    })
    ) << "the placer-less links did not connect";
    const std::uint8_t buf[32] = {};
    ASSERT_TRUE(a.link->Send(buf, sizeof(buf)));
    ASSERT_TRUE(
      WaitFor([&] {
      std::lock_guard lock(seenFree->mutex);
      return seenFree->thread != std::thread::id{};
    })
    ) << "no data arrived";
    ticker.Stop();
    a.link->Close();
    b.link->Close();
  }
  struct Side
  {
    std::unique_ptr<Link> link;
  };
  Side a;
  Side b;
  const auto callbacksFor = [&seen, &onData](Side& other) {
    LinkCallbacks cb;
    cb.onSignal = [&other](const CandidatesMessage& m) {
      other.link->OnSignal(*CandidatesMessageFromJson(ToJson(m)));
    };
    cb.placeThisThread = seen->placer->Fn(seen->placer);
    cb.onData = onData;
    return cb;
  };
  LinkOptions oa;
  oa.localId = 1;
  oa.bindAddress = "127.0.0.1"; // no firewall asks about a program that only this computer reaches
  oa.remoteId = 2;
  oa.offerer = true;
  oa.duplicateGapMs = 1; // the sender's copies go through DelayedSender
  LinkOptions ob = oa;
  ob.localId = 2;
  ob.remoteId = 1;
  ob.offerer = false;
  ob.duplicateGapMs = -1;
  a.link = std::make_unique<Link>(oa, callbacksFor(b));
  b.link = std::make_unique<Link>(ob, callbacksFor(a));
  Ticker ticker;
  ticker.Start([&] {
    a.link->Tick();
    b.link->Tick();
  });
  a.link->Start();
  b.link->Start();
  ASSERT_TRUE(
    WaitFor([&] {
    return a.link->IsConnected() && b.link->IsConnected();
  })
  ) << "the two links did not connect";
  const std::uint8_t buf[32] = {};
  seen->placer->markAfterSend = true; // from here, a placement can only be the delayed sender's
  ASSERT_TRUE(a.link->Send(buf, sizeof(buf)));
  ASSERT_TRUE(
    WaitFor([&] {
    std::lock_guard lock(seen->mutex);
    return seen->thread != std::thread::id{};
  })
  ) << "no data arrived";
  {
    std::lock_guard lock(seen->mutex);
    EXPECT_TRUE(seen->placedHere) << "onData ran on a thread the placer never ran on";
  }
  // The thread that sends the delayed copy is placed when that copy comes due, after the mark
  // above: it is placed then, and it is neither this thread nor the thread onData ran on.
  ASSERT_TRUE(
    WaitFor([&] {
    std::lock_guard lock(seen->placer->mutex);
    return !seen->placer->threadsAfterMark.empty();
  })
  ) << "the delayed sender was never placed";
  {
    std::lock_guard lockSeen(seen->mutex);
    std::lock_guard lockPlacer(seen->placer->mutex);
    EXPECT_EQ(seen->placer->calls.load(), static_cast<int>(seen->placer->threads.size()));
    EXPECT_TRUE(seen->placer->threads.contains(seen->thread));
    bool senderPlaced = false;
    for (const std::thread::id placed : seen->placer->threadsAfterMark) {
      senderPlaced |= placed != std::this_thread::get_id() && placed != seen->thread;
    }
    EXPECT_TRUE(senderPlaced) << "no thread but the caller and the receiving thread was placed after the send";
  }
  ticker.Stop();
  a.link->Close();
  b.link->Close();
}

/**
 * Round 4 (#959): the delayed sender marks its item busy and clears the busy-cancelled flag
 * before it gives the lock up for the placer (src/netlink/Link.cpp, DelayedSender::Loop), so a
 * Close that begins while the placer runs waits instead of destroying the link under the send,
 * and a Close from the placer itself cancels the send without waiting for its own thread.
 *
 * Both tests arm the placer only after the links connect: libjuice calls the same placer on its
 * threads during Start, and those calls must not block. PlaceThisThreadOnce runs a placer once
 * per thread and the delayed sender is one thread for the process, so when an earlier test in
 * this process already placed it, these placers never run here: the delayed copy simply arrives
 * and the test skips. Run alone (--gtest_filter) each test exercises its placer.
 */
TEST(
  NetlinkThreadPlacer,
  DelayedCopyCloseFromAnotherThreadWaitsForThePlacer
)
{
  const auto gate = std::make_shared<DelayedCopyGate>();
  const ThreadPlacer blockingPlacer = [gate] {
    if (!gate->armed.load()) {
      return;
    }
    gate->entered.store(true);
    gate->WaitRelease();
    gate->placerReturned.store(true);
  };
  std::atomic<int> received{0};
  struct Side
  {
    std::unique_ptr<Link> link;
  };
  Side a;
  Side b;
  const auto callbacksFor = [&received](Side& other, const ThreadPlacer& placer) {
    LinkCallbacks cb;
    cb.onSignal = [&other](const CandidatesMessage& m) {
      other.link->OnSignal(*CandidatesMessageFromJson(ToJson(m)));
    };
    cb.placeThisThread = placer;
    cb.onData = [&received](const std::uint8_t*, std::size_t) {
      received.fetch_add(1);
    };
    return cb;
  };
  LinkOptions oa;
  oa.localId = 1;
  oa.bindAddress = "127.0.0.1"; // no firewall asks about a program that only this computer reaches
  oa.remoteId = 2;
  oa.offerer = true;
  oa.duplicateGapMs = 1; // the copies go through DelayedSender, whose thread runs the placer
  LinkOptions ob = oa;
  ob.localId = 2;
  ob.remoteId = 1;
  ob.offerer = false;
  ob.duplicateGapMs = -1;
  a.link = std::make_unique<Link>(oa, callbacksFor(b, blockingPlacer));
  b.link = std::make_unique<Link>(ob, callbacksFor(a, ThreadPlacer{}));
  Ticker ticker;
  ticker.Start([&] {
    a.link->Tick();
    b.link->Tick();
  });
  a.link->Start();
  b.link->Start();
  ASSERT_TRUE(
    WaitFor([&] {
    return a.link->IsConnected() && b.link->IsConnected();
  })
  ) << "the two links did not connect";
  const std::uint8_t buf[32] = {};
  ticker.Stop(); // no echoes from here on: only this send and its delayed copy move the wire totals
  const WireTotals beforeSend = GetWireTotals();
  gate->armed.store(true); // before the send: its delayed copy is due 1 ms later and must find the placer armed
  ASSERT_TRUE(a.link->Send(buf, sizeof(buf)));
  ASSERT_TRUE(
    WaitFor([&] {
    return received.load() >= 1;
  })
  ) << "no data arrived";
  ASSERT_TRUE(
    WaitFor([&] {
    return gate->entered.load() || received.load() >= 2;
  })
  ) << "the delayed copy neither entered the placer nor arrived";
  if (received.load() >= 2 && !gate->entered.load()) {
    a.link->Close();
    b.link->Close();
    GTEST_SKIP()
      << "the delayed sender thread was already placed by an earlier test in this process; run this test alone";
  }
  std::thread closer([&, gate] {
    gate->closeBegan.store(true);
    a.link->Close();
    gate->closeDone.store(true);
  });
  struct CloserGuard
  {
    DelayedCopyGate& gate;
    std::thread& thread;

    CloserGuard(
      DelayedCopyGate& gateIn,
      std::thread& threadIn
    )
      : gate(gateIn)
      , thread(threadIn)
    {}

    ~CloserGuard()
    {
      gate.Release();
      if (thread.joinable()) {
        thread.join();
      }
    }
  };
  [[maybe_unused]] CloserGuard guard(*gate, closer);
  ASSERT_TRUE(
    WaitFor([&] {
    return gate->closeBegan.load();
  })
  ) << "the closing thread never began Close";
  for (int i = 0; i < 15 && !gate->closeDone.load(); ++i) {
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  EXPECT_FALSE(gate->closeDone.load()) << "Close returned while the delayed copy's placer was still blocked";
  gate->Release();
  closer.join();
  EXPECT_TRUE(gate->placerReturned.load());
  EXPECT_EQ(received.load(), 1) << "the delayed copy arrived after Close";
  std::this_thread::sleep_for(std::chrono::milliseconds(300));
  EXPECT_EQ(GetWireTotals().packets, beforeSend.packets + 1) << "the delayed copy was sent after Close returned";
  b.link->Close();
}

TEST(
  NetlinkThreadPlacer,
  DelayedCopyPlacerClosingItsOwnLinkSkipsTheSend
)
{
  const auto gate = std::make_shared<DelayedCopyGate>();
  std::atomic<int> received{0};
  struct Side
  {
    std::unique_ptr<Link> link;
  };
  Side a;
  Side b;
  const ThreadPlacer closingPlacer = [&a, gate] {
    if (!gate->armed.load()) {
      return;
    }
    gate->entered.store(true);
    a.link->Close(); // its own link, from the delayed sender thread: must not wait for itself
    gate->placerReturned.store(true);
  };
  const auto callbacksFor = [&received](Side& other, const ThreadPlacer& placer) {
    LinkCallbacks cb;
    cb.onSignal = [&other](const CandidatesMessage& m) {
      other.link->OnSignal(*CandidatesMessageFromJson(ToJson(m)));
    };
    cb.placeThisThread = placer;
    cb.onData = [&received](const std::uint8_t*, std::size_t) {
      received.fetch_add(1);
    };
    return cb;
  };
  LinkOptions oa;
  oa.localId = 1;
  oa.bindAddress = "127.0.0.1"; // no firewall asks about a program that only this computer reaches
  oa.remoteId = 2;
  oa.offerer = true;
  oa.duplicateGapMs = 1;
  LinkOptions ob = oa;
  ob.localId = 2;
  ob.remoteId = 1;
  ob.offerer = false;
  ob.duplicateGapMs = -1;
  a.link = std::make_unique<Link>(oa, callbacksFor(b, closingPlacer));
  b.link = std::make_unique<Link>(ob, callbacksFor(a, ThreadPlacer{}));
  Ticker ticker;
  ticker.Start([&] {
    a.link->Tick();
    b.link->Tick();
  });
  a.link->Start();
  b.link->Start();
  ASSERT_TRUE(
    WaitFor([&] {
    return a.link->IsConnected() && b.link->IsConnected();
  })
  ) << "the two links did not connect";
  const std::uint8_t buf[32] = {};
  ticker.Stop();
  const WireTotals beforeSend = GetWireTotals();
  gate->armed.store(true); // before the send: its delayed copy is due 1 ms later and must find the placer armed
  ASSERT_TRUE(a.link->Send(buf, sizeof(buf)));
  ASSERT_TRUE(
    WaitFor([&] {
    return received.load() >= 1;
  })
  ) << "no data arrived";
  ASSERT_TRUE(
    WaitFor([&] {
    return gate->placerReturned.load() || received.load() >= 2;
  })
  ) << "the placer neither closed the link nor did the delayed copy arrive";
  if (received.load() >= 2 && !gate->entered.load()) {
    a.link->Close();
    b.link->Close();
    GTEST_SKIP()
      << "the delayed sender thread was already placed by an earlier test in this process; run this test alone";
  }
  EXPECT_TRUE(gate->entered.load()) << "the delayed copy's placer never ran";
  EXPECT_TRUE(gate->placerReturned.load()) << "Close from the placer never returned";
  std::this_thread::sleep_for(std::chrono::milliseconds(300));
  EXPECT_EQ(received.load(), 1) << "the delayed copy arrived after its placer closed the link";
  EXPECT_EQ(GetWireTotals().packets, beforeSend.packets + 1)
    << "the delayed copy was sent after its placer closed the link";
  b.link->Close();
}

TEST(
  NetlinkThreadPlacer,
  TheDataChannelThreadIsPlacedAtItsFirstCallback
)
{
  const auto seen = std::make_shared<SeenData>();
  const auto onData = OnDataOf(seen);
  WebRtcOptions oa;
  oa.localId = 1;
  oa.bindAddress = "127.0.0.1"; // no firewall asks about a program that only this computer reaches
  oa.remoteId = 2;
  oa.offerer = true;
  WebRtcOptions ob = oa;
  ob.localId = 2;
  ob.remoteId = 1;
  ob.offerer = false;
  WebRtcChannel a(oa, onData, nullptr, seen->placer->Fn(seen->placer));
  WebRtcChannel b(ob, onData, nullptr, seen->placer->Fn(seen->placer));
  a.Start();
  b.Start();
  ASSERT_TRUE(
    WaitFor([&] {
    for (const std::string& s : a.TakeSignals()) {
      b.OnSignal(s);
    }
    for (const std::string& s : b.TakeSignals()) {
      a.OnSignal(s);
    }
    return a.IsOpen() && b.IsOpen();
  })
  ) << "the data channels did not open";
  const std::uint8_t buf[8] = {};
  ASSERT_TRUE(a.Send(buf, sizeof(buf)));
  ASSERT_TRUE(
    WaitFor([&] {
    std::lock_guard lock(seen->mutex);
    return seen->thread != std::thread::id{};
  })
  ) << "no data arrived";
  {
    std::lock_guard lock(seen->mutex);
    EXPECT_TRUE(seen->placedHere) << "onData ran on a thread the placer never ran on";
    EXPECT_TRUE(seen->placer->Placed(seen->thread));
  }
  a.Close();
  b.Close();
}

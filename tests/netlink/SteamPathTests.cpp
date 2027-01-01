// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
//
// A link with Steam beside ICE (LinkOptions::steam): two links in this process, ICE over the loopback and a stand-in
// for Steam's connections that can be missing, blocked, cut, or lose the last word of the round that agrees on the
// keys.

#include "netlink/Link.h"
#include "netlink/SidePath.h"
#include "netlink/Signal.h"
#include "remote/net/NetChannel.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <functional>
#include <memory>
#include <mutex>
#include <print>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

using namespace scfa::netlink;

namespace
{
  using Clock = std::chrono::steady_clock;
  using namespace std::chrono_literals;

  class Path;

  /**
   * Steam's side of the two accounts: joins paths that connected to each other and carries their datagrams.
   */
  class Net
  {
  public:
    std::atomic<bool> blocked{false};        ///< no path ever opens
    std::atomic<bool> loseRoundReply{false}; ///< the next reply of the round is lost, and the connection with it
    std::atomic<int> opened{0};

    Net()
      : thread_([this] {
        while (!stop_) {
          Step();
          std::this_thread::sleep_for(1ms);
        }
      })
    {}
    ~Net()
    {
      stop_ = true;
      thread_.join();
    }

    void Add(const std::shared_ptr<Path>& path);
    void Cut();

  private:
    void Step();

    std::mutex mutex_;
    std::vector<std::shared_ptr<Path>> paths_; ///< until they are closed
    std::atomic<bool> stop_{false};
    std::thread thread_;
  };

  class Path final : public ISidePath
  {
  public:
    Path(
      std::string from,
      std::string to,
      std::function<void(const std::uint8_t*, std::size_t)> onData
    )
      : from(std::move(from))
      , to(std::move(to))
      , onData_(std::move(onData))
    {}

    [[nodiscard]] bool IsOpen() const override
    {
      return open;
    }
    [[nodiscard]] bool HasFailed() const override
    {
      return failed;
    }
    bool Send(
      const void* const data,
      const std::size_t size,
      bool
    ) override
    {
      if (!open) {
        return false;
      }
      std::lock_guard lock(mutex);
      const auto* const bytes = static_cast<const std::uint8_t*>(data);
      sent.emplace_back(bytes, bytes + size);
      return true;
    }
    void Close() override
    {
      open = false;
      failed = true;
      std::lock_guard callback(callback_);
      closed_ = true;
    }
    [[nodiscard]] double RoundTripMs() const override
    {
      return 5.0;
    }
    [[nodiscard]] bool IsRelayed() const override
    {
      return true;
    }

    void Deliver(
      const std::vector<std::uint8_t>& datagram
    )
    {
      std::lock_guard callback(callback_);
      if (!closed_) {
        onData_(datagram.data(), datagram.size());
      }
    }

    const std::string from;
    const std::string to;
    std::atomic<bool> open{false};
    std::atomic<bool> failed{false};
    std::mutex mutex; ///< `sent`
    std::vector<std::vector<std::uint8_t>> sent;

  private:
    const std::function<void(const std::uint8_t*, std::size_t)> onData_;
    std::mutex callback_;
    bool closed_ = false;
  };

  void Net::Add(
    const std::shared_ptr<Path>& path
  )
  {
    std::lock_guard lock(mutex_);
    paths_.push_back(path);
  }

  void Net::Cut()
  {
    std::lock_guard lock(mutex_);
    for (const std::shared_ptr<Path>& path : paths_) {
      path->open = false;
      path->failed = true;
    }
  }

  void Net::Step()
  {
    std::vector<std::shared_ptr<Path>> paths;
    {
      std::lock_guard lock(mutex_);
      std::erase_if(paths_, [](const std::shared_ptr<Path>& path) {
        return path->failed.load();
      });
      paths = paths_;
    }
    for (const std::shared_ptr<Path>& path : paths) {
      const auto other = std::ranges::find_if(paths, [&](const std::shared_ptr<Path>& p) {
        return p->from == path->to && p->to == path->from;
      });
      if (other == paths.end() || blocked) {
        if (path->open) {
          path->open = false;
          path->failed = true; // the other end closed it
        }
        continue;
      }
      if (!path->open) {
        path->open = true;
        ++opened;
      }
      std::vector<std::vector<std::uint8_t>> sent;
      {
        std::lock_guard lock(path->mutex);
        sent.swap(path->sent);
      }
      for (const std::vector<std::uint8_t>& datagram : sent) {
        if (path->from == "2" && datagram[0] == 'k' && loseRoundReply.exchange(false)) {
          Cut();
          return;
        }
        (*other)->Deliver(datagram);
      }
    }
  }

  class Source final : public ISidePathSource
  {
  public:
    Source(
      Net& net,
      std::string address
    )
      : net_(net)
      , address_(std::move(address))
    {}
    std::string LocalAddress() override
    {
      return ready ? address_ : std::string();
    }
    bool MayCome() override
    {
      return mayCome;
    }
    std::shared_ptr<ISidePath> Connect(
      const std::string& peerAddress,
      bool,
      std::function<void(const std::uint8_t*, std::size_t)> onData,
      std::function<void(const std::string&)>
    ) override
    {
      auto path = std::make_shared<Path>(address_, peerAddress, std::move(onData));
      net_.Add(path);
      return path;
    }

    std::atomic<bool> ready{true};
    std::atomic<bool> mayCome{true};

  private:
    Net& net_;
    const std::string address_;
  };

  LinkOptions Options()
  {
    LinkOptions o;
    o.bindAddress = "127.0.0.1";
    o.ufragPrefix = kOurUfragPrefix;
    o.redundancy = 2;
    o.encrypt = true;
    o.gameChannel = true;
    o.testSteamHoldMs = 6000;
    o.steamFromPeer = true;
    return o;
  }

  class Pair
  {
  public:
    struct End
    {
      std::unique_ptr<Link> link;
      std::shared_ptr<Source> source;
      std::mutex mutex;
      std::vector<std::uint32_t> received;
      std::atomic<int> steamGames{0};
      std::atomic<int> steamSignals{0};
      std::atomic<bool> toldAddress{false};
      std::string candidates; ///< the last message sent
    };

    Net net;
    End a; ///< the offerer
    End b;
    std::atomic<bool> iceBroken{false}; ///< the candidates lead nowhere

    Pair(
      LinkOptions oa,
      LinkOptions ob,
      const bool steamA,
      const bool steamB
    )
    {
      if (steamA) {
        oa.steam = a.source = std::make_shared<Source>(net, "1");
      }
      if (steamB) {
        ob.steam = b.source = std::make_shared<Source>(net, "2");
      }
      oa.localId = 1;
      oa.remoteId = 2;
      oa.offerer = true;
      ob.localId = 2;
      ob.remoteId = 1;
      ob.offerer = false;
      a.link = std::make_unique<Link>(oa, Callbacks(a, b, "offerer"));
      b.link = std::make_unique<Link>(ob, Callbacks(b, a, "answerer"));
    }
    ~Pair()
    {
      stop_ = true;
      if (ticker_.joinable()) {
        ticker_.join();
      }
      a.link->Close();
      b.link->Close();
    }

    /**
     * The player at `end` is back in a new game after a crash: a new link that knows nothing.
     */
    void ComeBack(
      End& end,
      const bool withSteam,
      const bool hostTells
    )
    {
      stop_ = true;
      ticker_.join();
      stop_ = false;
      LinkOptions options = end.link->GetOptions();
      end.link->Close();
      options.steamWanted = false;
      options.steamFromPeer = hostTells;
      if (!withSteam) {
        options.steam.reset();
      }
      End& other = &end == &a ? b : a;
      end.link = std::make_unique<Link>(options, Callbacks(end, other, &end == &a ? "offerer 2" : "answerer 2"));
      Tick();
      end.link->Start();
    }

    void Start()
    {
      Tick();
      a.link->Start();
      b.link->Start();
    }

    void Tick()
    {
      ticker_ = std::thread([this] {
        while (!stop_) {
          a.link->Tick();
          b.link->Tick();
          std::this_thread::sleep_for(10ms);
        }
      });
    }

    [[nodiscard]] bool BothOnSteam() const
    {
      return a.link->GetStats().onSteam && b.link->GetStats().onSteam;
    }
    /**
     * What a game connection opened now would get: both ends keyed, with keys that fit together.
     */
    [[nodiscard]] bool KeysFit() const
    {
      scfa::remote::net::ChannelKeys atA{};
      scfa::remote::net::ChannelKeys atB{};
      bool keyedA = false;
      bool keyedB = false;
      return a.link->GameChannelOffer(atA, keyedA) && b.link->GameChannelOffer(atB, keyedB) && keyedA && keyedB &&
        std::memcmp(&atA.send, &atB.receive, sizeof(atA.send)) == 0 &&
        std::memcmp(&atA.receive, &atB.send, sizeof(atA.receive)) == 0;
    }
    /**
     * Sends until a datagram of each end has reached the other since the call.
     */
    [[nodiscard]] bool GameFlows(
      const std::chrono::milliseconds most
    )
    {
      const std::uint32_t mark = ++mark_;
      return WaitFor([&] {
        (void)a.link->Send(&mark, sizeof(mark));
        (void)b.link->Send(&mark, sizeof(mark));
        return Has(a, mark) && Has(b, mark);
      }, most);
    }

    static bool WaitFor(
      const std::function<bool()>& done,
      const std::chrono::milliseconds most
    )
    {
      const auto ends = Clock::now() + most;
      while (!done()) {
        if (Clock::now() > ends) {
          return false;
        }
        std::this_thread::sleep_for(10ms);
      }
      return true;
    }

  private:
    static bool Has(
      End& end,
      const std::uint32_t mark
    )
    {
      std::lock_guard lock(end.mutex);
      return std::ranges::contains(end.received, mark);
    }

    LinkCallbacks Callbacks(
      End& self,
      End& other,
      const char* const name
    )
    {
      LinkCallbacks cb;
      cb.onSignal = [this, &self, &other](const CandidatesMessage& m) {
        CandidatesMessage message = m;
        if (iceBroken) {
          for (Candidate& candidate : message.candidates) {
            candidate.ip = "192.0.2.1";
          }
        }
        {
          std::lock_guard lock(self.mutex);
          self.candidates = ToJson(message);
        }
        other.link->OnSignal(*CandidatesMessageFromJson(ToJson(message)));
      };
      cb.onSignalText = [&self, &other](const std::string& json) {
        if (const std::optional<SteamSignal> steam = SteamSignalFromJson(json)) {
          ++self.steamSignals;
          self.toldAddress = self.toldAddress || !steam->address.empty();
          other.link->OnSteamSignal(*steam);
        } else {
          other.link->OnSignalText(json);
        }
      };
      cb.onSteamGame = [&self] {
        ++self.steamGames;
      };
      cb.onLog = [name](const std::string& text) {
        std::println("    {}: {}", name, text);
      };
      cb.onData = [&self](const std::uint8_t* const data, const std::size_t size) {
        std::uint32_t mark = 0;
        if (size == sizeof(mark)) {
          std::memcpy(&mark, data, sizeof(mark));
          std::lock_guard lock(self.mutex);
          self.received.push_back(mark);
        }
      };
      return cb;
    }

    std::uint32_t mark_ = 0;
    std::atomic<bool> stop_{false};
    std::thread ticker_;
  };

  LinkOptions Wanted(
    LinkOptions o
  )
  {
    o.steamWanted = true;
    return o;
  }

  TEST(
    SteamSignalText,
    KeepsWhatItSaysAndIsNotTakenForACandidatesMessage
  )
  {
    SteamSignal signal;
    signal.want = true;
    signal.address = "76561190000000001";
    signal.publicKey = "abc";
    signal.haveYours = true;
    signal.iceKeys = true;
    signal.link = "1f-2";
    const std::string text = ToJson(signal, 5, 6);
    const std::optional<SteamSignal> back = SteamSignalFromJson(text);
    ASSERT_TRUE(back);
    EXPECT_TRUE(back->want && back->haveYours && back->iceKeys);
    EXPECT_EQ(back->address, signal.address);
    EXPECT_EQ(back->publicKey, signal.publicKey);
    EXPECT_EQ(back->link, signal.link);

    EXPECT_FALSE(SteamSignalFromJson("nonsense"));
    EXPECT_FALSE(SteamSignalFromJson(ToJson(CandidatesMessage{})));
    EXPECT_FALSE(SteamSignalFromJson(R"({"steam":5})"));
    // A stranger's wrong types are no crash.
    EXPECT_TRUE(SteamSignalFromJson(R"({"steam":{"want":"x","id":7,"key":[]}})"));
    // The Java adapter refuses fields it doesn't know, so none is there unless asked for.
    EXPECT_FALSE(ToJson(CandidatesMessage{}).contains("fafSteam"));
    EXPECT_FALSE(ToJson(CandidatesMessage{}).contains("fafLink"));
  }

  /**
   * The host chose Steam; the one who joins learns it from the link.
   */
  TEST(
    SteamPath,
    TheGameRunsOverSteamWhenBothHaveIt
  )
  {
    for (const bool hostOffers : {true, false}) {
      Pair pair(hostOffers ? Wanted(Options()) : Options(), hostOffers ? Options() : Wanted(Options()), true, true);
      pair.Start();
      ASSERT_TRUE(Pair::WaitFor([&] {
        return pair.BothOnSteam();
      }, 20s));
      EXPECT_TRUE(pair.GameFlows(5s));
      EXPECT_TRUE(pair.KeysFit());
      const LinkStats a = pair.a.link->GetStats();
      EXPECT_TRUE(a.steamRelayed && a.gameChannelEncrypted);
      EXPECT_EQ(a.steamSent, a.dataSent); // nothing of the game went over ICE
      EXPECT_EQ(a.lastRttMs, 5.0);
      EXPECT_EQ((hostOffers ? pair.b : pair.a).steamGames, 1);
      EXPECT_EQ((hostOffers ? pair.a : pair.b).steamGames, 0);
    }
  }

  TEST(
    SteamPath,
    WithoutAskingItStaysOnIce
  )
  {
    Pair pair(Options(), Options(), true, true);
    pair.Start();
    ASSERT_TRUE(pair.GameFlows(20s));
    std::this_thread::sleep_for(500ms);
    EXPECT_FALSE(pair.a.link->GetStats().onSteam);
    EXPECT_EQ(pair.net.opened, 0);
    EXPECT_TRUE(pair.KeysFit());
  }

  TEST(
    SteamPath,
    APeerWithoutSteamIsReachedOverIce
  )
  {
    for (const bool hostOffers : {true, false}) {
      Pair pair(
        hostOffers ? Wanted(Options()) : Options(), hostOffers ? Options() : Wanted(Options()), hostOffers, !hostOffers
      );
      pair.Start();
      EXPECT_TRUE(pair.GameFlows(20s));
      EXPECT_TRUE(pair.KeysFit());
      // It never gets a message it doesn't know.
      EXPECT_EQ((hostOffers ? pair.a : pair.b).steamSignals, 0);
    }
  }

  /**
   * Only the host's word moves a game to Steam: another player who wants it doesn't learn the account, and doesn't wait
   * long for the no.
   */
  TEST(
    SteamPath,
    APeerWhoIsNotTheHostGetsNoSteamAccount
  )
  {
    for (const bool offererWants : {true, false}) {
      LinkOptions declines = Options();
      declines.steamFromPeer = false;
      Pair pair(offererWants ? Wanted(Options()) : declines, offererWants ? declines : Wanted(Options()), true, true);
      const Clock::time_point begun = Clock::now();
      pair.Start();
      EXPECT_TRUE(pair.GameFlows(20s));
      EXPECT_LT(Clock::now() - begun, 5500ms);
      Pair::End& other = offererWants ? pair.b : pair.a;
      EXPECT_FALSE(other.toldAddress);
      EXPECT_EQ(other.steamGames, 0);
      EXPECT_EQ(pair.net.opened, 0);
      EXPECT_TRUE(pair.KeysFit());
      // Once its own host has said so, it takes part.
      other.link->WantSteam();
      EXPECT_TRUE(Pair::WaitFor([&] {
        return pair.BothOnSteam();
      }, 10s));
      EXPECT_TRUE(pair.GameFlows(5s) && pair.KeysFit());
    }
  }

  /**
   * The Java adapter, as far as our side can tell: no mark in the ufrag.
   */
  TEST(
    SteamPath,
    AForeignPeerGetsNothingOfOurs
  )
  {
    LinkOptions foreign;
    foreign.bindAddress = "127.0.0.1";
    Pair pair(foreign, Wanted(Options()), false, true);
    pair.Start();
    EXPECT_TRUE(pair.GameFlows(20s));
    EXPECT_EQ(pair.b.steamSignals, 0);
    std::lock_guard lock(pair.b.mutex);
    EXPECT_FALSE(pair.b.candidates.contains("fafSteam"));
    EXPECT_FALSE(pair.b.candidates.contains("fafLink"));
  }

  TEST(
    SteamPath,
    SteamThatNeverConnectsLeavesTheGameOnIce
  )
  {
    Pair pair(Wanted(Options()), Options(), true, true);
    pair.net.blocked = true;
    pair.Start();
    EXPECT_TRUE(pair.GameFlows(25s));
    EXPECT_FALSE(pair.BothOnSteam());
    EXPECT_TRUE(pair.KeysFit());
    // It comes after all: the game moves there and keeps the keys its connections stand on.
    pair.net.blocked = false;
    EXPECT_TRUE(Pair::WaitFor([&] {
      return pair.BothOnSteam();
    }, 25s));
    EXPECT_TRUE(pair.GameFlows(5s));
    EXPECT_TRUE(pair.KeysFit());
  }

  TEST(
    SteamPath,
    LosingSteamInTheGameGoesOnOverIceAndBack
  )
  {
    Pair pair(Wanted(Options()), Options(), true, true);
    pair.Start();
    ASSERT_TRUE(Pair::WaitFor([&] {
      return pair.BothOnSteam() && pair.a.link->GetState() == LinkState::Connected &&
        pair.b.link->GetState() == LinkState::Connected;
    }, 25s));
    ASSERT_TRUE(pair.GameFlows(5s));
    pair.net.blocked = true;
    pair.net.Cut();
    ASSERT_TRUE(Pair::WaitFor([&] {
      return !pair.a.link->GetStats().onSteam && !pair.b.link->GetStats().onSteam;
    }, 5s));
    EXPECT_TRUE(pair.a.link->IsConnected() && pair.b.link->IsConnected());
    EXPECT_TRUE(pair.GameFlows(5s));
    EXPECT_TRUE(pair.KeysFit());
    pair.net.blocked = false;
    EXPECT_TRUE(Pair::WaitFor([&] {
      return pair.BothOnSteam();
    }, 25s));
    EXPECT_TRUE(pair.GameFlows(5s));
    EXPECT_TRUE(pair.KeysFit());
  }

  /**
   * Steam alone carries a game whose players can't reach each other directly.
   */
  TEST(
    SteamPath,
    ConnectsWhereIceCannot
  )
  {
    Pair pair(Wanted(Options()), Options(), true, true);
    pair.iceBroken = true;
    pair.Start();
    ASSERT_TRUE(Pair::WaitFor([&] {
      return pair.BothOnSteam();
    }, 20s));
    EXPECT_TRUE(pair.a.link->IsConnected() && pair.b.link->IsConnected());
    EXPECT_NE(pair.a.link->GetState(), LinkState::Connected);
    EXPECT_TRUE(pair.GameFlows(5s));
    EXPECT_TRUE(pair.KeysFit());
  }

  /**
   * One player's game has its result before the other's, which still needs the last beats.
   */
  TEST(
    SteamPath,
    TheFirstResultCutsNobodyOff
  )
  {
    Pair pair(Wanted(Options()), Options(), true, true);
    pair.iceBroken = true;
    pair.Start();
    ASSERT_TRUE(Pair::WaitFor([&] {
      return pair.BothOnSteam();
    }, 20s));
    pair.a.link->SetGameEnded();
    EXPECT_FALSE(Pair::WaitFor([&] {
      return !pair.BothOnSteam();
    }, 1s));
    EXPECT_TRUE(pair.GameFlows(5s));
  }

  /**
   * The answerer settled on Steam's keys, the offerer never heard it and settles on ICE's.
   */
  TEST(
    SteamPath,
    ALostLastWordLeavesBothWithTheSameKeys
  )
  {
    Pair pair(Wanted(Options()), Options(), true, true);
    pair.net.loseRoundReply = true;
    pair.Start();
    ASSERT_TRUE(Pair::WaitFor([&] {
      return !pair.net.loseRoundReply;
    }, 20s));
    pair.net.blocked = true;
    EXPECT_TRUE(pair.GameFlows(25s));
    EXPECT_TRUE(Pair::WaitFor([&] {
      return pair.KeysFit();
    }, 5s));
    pair.net.blocked = false;
    EXPECT_TRUE(Pair::WaitFor([&] {
      return pair.BothOnSteam();
    }, 70s));
    EXPECT_TRUE(pair.KeysFit());
  }

  /**
   * The other's link outlives the crash with the keys of the round before, which the new game never saw.
   */
  TEST(
    SteamPath,
    APlayerWhoComesBackGetsKeysThatFit
  )
  {
    struct Case
    {
      bool offererBack;
      bool withSteam;
      bool hostTells;
    };
    for (const Case c :
         {Case{true, true, true},
          Case{false, true, true},
          Case{true, true, false},
          Case{false, true, false},
          Case{true, false, false},
          Case{false, false, false}}) {
      SCOPED_TRACE(
        std::string(c.offererBack ? "offerer" : "answerer") + (c.withSteam ? ", Steam" : ", no Steam") +
        (c.hostTells ? ", told by the host" : "")
      );
      Pair pair(Wanted(Options()), Wanted(Options()), true, true);
      pair.Start();
      ASSERT_TRUE(Pair::WaitFor([&] {
        return pair.BothOnSteam() && pair.a.link->GetState() == LinkState::Connected;
      }, 25s));
      ASSERT_TRUE(pair.GameFlows(5s) && pair.KeysFit());
      pair.ComeBack(c.offererBack ? pair.a : pair.b, c.withSteam, c.hostTells);
      EXPECT_TRUE(pair.GameFlows(45s));
      EXPECT_TRUE(Pair::WaitFor([&] {
        return pair.KeysFit();
      }, 5s));
      if (c.hostTells) {
        EXPECT_TRUE(Pair::WaitFor([&] {
          return pair.BothOnSteam();
        }, 30s));
        EXPECT_TRUE(pair.GameFlows(5s) && pair.KeysFit());
      } else {
        EXPECT_FALSE(pair.BothOnSteam());
      }
    }
  }

  TEST(
    SteamPath,
    APickedPathIsOneOfIce
  )
  {
    Pair pair(Wanted(Options()), Options(), true, true);
    pair.Start();
    ASSERT_TRUE(Pair::WaitFor([&] {
      return pair.BothOnSteam();
    }, 20s));
    PathChoice direct;
    direct.mode = PathChoice::Mode::NoRelay;
    pair.a.link->Reconnect(direct);
    EXPECT_TRUE(Pair::WaitFor([&] {
      return !pair.a.link->GetStats().onSteam && !pair.b.link->GetStats().onSteam &&
        pair.a.link->GetState() == LinkState::Connected;
    }, 30s));
    EXPECT_TRUE(pair.GameFlows(10s));
    pair.a.link->Reconnect(PathChoice{});
    EXPECT_TRUE(Pair::WaitFor([&] {
      return pair.BothOnSteam();
    }, 60s));
    EXPECT_TRUE(pair.GameFlows(5s));
  }
} // namespace

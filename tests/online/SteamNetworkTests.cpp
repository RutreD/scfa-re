// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
//
// online::SteamNetwork against two stand-in Steam accounts on this computer (FakeSteamNetworking.h).

#include "FakeSteamNetworking.h"

#include "online/SteamNetwork.h"

#include <chrono>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

namespace
{
  using fakesteam::Networking;
  using scfa::netlink::ISidePath;
  using scfa::online::SteamNetwork;
  namespace steamapi = scfa::online::steamapi;

  bool WaitFor(
    const std::function<bool()>& done,
    const std::chrono::milliseconds most = std::chrono::seconds(10)
  )
  {
    const auto ends = std::chrono::steady_clock::now() + most;
    while (!done()) {
      if (std::chrono::steady_clock::now() > ends) {
        return false;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return true;
  }

  struct Received
  {
    std::mutex mutex;
    std::vector<std::string> all;

    std::function<void(const std::uint8_t*, std::size_t)> Taker()
    {
      return [this](const std::uint8_t* const data, const std::size_t size) {
        std::lock_guard lock(mutex);
        all.emplace_back(reinterpret_cast<const char*>(data), size);
      };
    }
    std::size_t Count()
    {
      std::lock_guard lock(mutex);
      return all.size();
    }
  };

  /**
   * The first account from this one on whose port is free: the parts of this program run beside each other, each with
   * accounts of its own.
   */
  std::unique_ptr<Networking> FreeAccount(
    const std::uint64_t first
  )
  {
    constexpr int kTries = 50;
    std::unique_ptr<Networking> account;
    for (int i = 0; i < kTries && (account == nullptr || !account->Bound()); ++i) {
      account = std::make_unique<Networking>(static_cast<int>(first) + i);
    }
    return account;
  }

  class SteamNetworkTest : public ::testing::Test
  {
  protected:
    void SetUp() override
    {
      ASSERT_TRUE(steamA.Bound() && steamB.Bound());
      ASSERT_TRUE(a.Attach(&steamA, &steamA));
      ASSERT_TRUE(b.Attach(&steamB, &steamB));
    }

    /**
     * Before the networks: they outlive every call into them.
     */
    std::unique_ptr<Networking> accountA = FreeAccount(101);
    std::unique_ptr<Networking> accountB = FreeAccount(accountA->Account() - Networking::kFirstAccount + 1);
    Networking& steamA = *accountA;
    Networking& steamB = *accountB;
    Received atA;
    Received atB;
    SteamNetwork a;
    SteamNetwork b;
  };

  TEST_F(
    SteamNetworkTest,
    TwoAccountsTalk
  )
  {
    EXPECT_EQ(a.LocalAddress(), std::to_string(steamA.Account()));
    const std::shared_ptr<ISidePath> toB = a.Connect(b.LocalAddress(), false, atA.Taker(), {});
    ASSERT_NE(toB, nullptr);
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    EXPECT_FALSE(toB->IsOpen()); // only one of the two connected
    EXPECT_FALSE(toB->Send("x", 1, false));

    const std::shared_ptr<ISidePath> toA = b.Connect(a.LocalAddress(), false, atB.Taker(), {});
    ASSERT_NE(toA, nullptr);
    ASSERT_TRUE(WaitFor([&] {
      return toA->IsOpen() && toB->IsOpen();
    }));
    for (int i = 0; i < 200; ++i) {
      EXPECT_TRUE(toB->Send(("a" + std::to_string(i)).c_str(), 1 + std::to_string(i).size(), false));
    }
    EXPECT_TRUE(toA->Send("from b", 6, true));
    ASSERT_TRUE(WaitFor([&] {
      return atB.Count() == 200 && atA.Count() == 1;
    }));
    EXPECT_EQ(atA.all.front(), "from b");
    EXPECT_EQ(atB.all.front(), "a0");
    EXPECT_EQ(atB.all.back(), "a199");
    EXPECT_TRUE(WaitFor([&] {
      return toB->RoundTripMs() == 7.0;
    }));
    EXPECT_TRUE(toB->IsRelayed());
    EXPECT_EQ(steamA.messagesOut, 0); // every message of Steam's was given back
    EXPECT_EQ(steamB.messagesOut, 0);

    toA->Close();
    EXPECT_EQ(steamB.closed, 1);
    EXPECT_FALSE(toA->Send("x", 1, false));
    EXPECT_TRUE(WaitFor([&] {
      return toB->HasFailed();
    }));
    EXPECT_FALSE(toB->IsOpen());
  }

  TEST_F(
    SteamNetworkTest,
    ALostConnectionFails
  )
  {
    const auto toB = a.Connect(b.LocalAddress(), false, atA.Taker(), {});
    const auto toA = b.Connect(a.LocalAddress(), false, atB.Taker(), {});
    ASSERT_TRUE(WaitFor([&] {
      return toA->IsOpen() && toB->IsOpen();
    }));
    steamA.cut = true;
    EXPECT_TRUE(WaitFor([&] {
      return toA->HasFailed() && toB->HasFailed();
    }));
  }

  TEST_F(
    SteamNetworkTest,
    SteamGoingAwayFailsItsConnectionsAndIsAskedNothingMore
  )
  {
    const auto toB = a.Connect(b.LocalAddress(), false, atA.Taker(), {});
    const auto toA = b.Connect(a.LocalAddress(), false, atB.Taker(), {});
    ASSERT_TRUE(WaitFor([&] {
      return toA->IsOpen() && toB->IsOpen();
    }));
    a.Detach();
    EXPECT_TRUE(toB->HasFailed());
    EXPECT_FALSE(toB->Send("x", 1, false));
    toB->Close();
    EXPECT_EQ(steamA.closed, 0); // the interfaces were gone
    EXPECT_EQ(a.GetState(), SteamNetwork::State::Off);
    EXPECT_FALSE(a.MayCome());
    EXPECT_TRUE(a.LocalAddress().empty());
    EXPECT_EQ(a.Connect(std::to_string(steamB.Account()), false, atA.Taker(), {}), nullptr);
    // Steam is back.
    ASSERT_TRUE(a.Attach(&steamA, &steamA));
    EXPECT_TRUE(WaitFor([&] {
      return a.GetState() == SteamNetwork::State::Ready;
    }));
  }

  TEST(
    SteamNetworkState,
    FollowsTheRelaysAndTheAccount
  )
  {
    Networking steam{103};
    steam.relay = 3; // on the way
    SteamNetwork network;
    EXPECT_EQ(network.GetState(), SteamNetwork::State::Off);
    EXPECT_FALSE(network.Attach(nullptr, &steam)); // a client without it
    EXPECT_EQ(network.GetState(), SteamNetwork::State::Off);
    ASSERT_TRUE(network.Attach(&steam, &steam));
    EXPECT_EQ(network.GetState(), SteamNetwork::State::Starting);
    EXPECT_TRUE(network.MayCome());
    EXPECT_TRUE(network.LocalAddress().empty());
    const auto becomes = [&](const SteamNetwork::State state) {
      return WaitFor([&] {
        return network.GetState() == state;
      });
    };
    steam.relay = steamapi::kAvailabilityCurrent;
    EXPECT_TRUE(becomes(SteamNetwork::State::Ready));
    EXPECT_EQ(network.LocalAddress(), std::to_string(steam.Account()));
    steam.certificate = -10; // trying again
    EXPECT_TRUE(becomes(SteamNetwork::State::Starting));
    steam.certificate = -102;
    EXPECT_TRUE(becomes(SteamNetwork::State::Failed));
    EXPECT_FALSE(network.MayCome());
  }

  TEST_F(
    SteamNetworkTest,
    AnAddressThatIsNoOtherAccountIsRefused
  )
  {
    for (const std::string& address :
         {std::string(), std::string("0"), std::string("76561190000000102x"), a.LocalAddress()}) {
      EXPECT_EQ(a.Connect(address, false, atA.Taker(), {}), nullptr) << address;
    }
    EXPECT_EQ(steamA.connections, 0);
  }

  TEST_F(
    SteamNetworkTest,
    APlayerOnRelaysOnlyShowsNoAddressToSteamEither
  )
  {
    ASSERT_NE(a.Connect(b.LocalAddress(), true, atA.Taker(), {}), nullptr);
    EXPECT_TRUE(steamA.relayOnly);
    ASSERT_NE(b.Connect(a.LocalAddress(), false, atB.Taker(), {}), nullptr);
    EXPECT_FALSE(steamB.relayOnly);
  }

  TEST_F(
    SteamNetworkTest,
    TheNetworkMayGoBeforeItsConnections
  )
  {
    std::shared_ptr<ISidePath> path;
    {
      SteamNetwork gone;
      ASSERT_TRUE(gone.Attach(&steamA, &steamA));
      path = gone.Connect(b.LocalAddress(), false, atA.Taker(), {});
      ASSERT_NE(path, nullptr);
    }
    EXPECT_TRUE(path->HasFailed());
    path->Close();
  }
} // namespace

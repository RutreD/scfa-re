// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later

// The switches of a live lockstep player (src/headless/LiveOptions.h), which the simulating program reads from its
// command line and a game that simulates on its own threads from the same arguments (SimulatingProgramArgs).

#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "headless/LiveOptions.h"
#include "online/SimulatingProgram.h"

namespace
{
  using scfa::headless::ReadArgsFrom;
  using scfa::headless::ReadLiveOptions;
  using scfa::headless::SLiveOptions;
} // namespace

TEST(
  LiveOptions,
  ASimulatingPartReadsWhatItsArgumentsSay
)
{
  scfa::online::SimulatingProgramSpec spec;
  spec.matchFile = "out/match.lua";
  spec.uid = 4242;
  spec.listen = "[::]:27350";
  spec.bindAddress = "192.0.2.7";
  spec.signalFolder = "out/signal";
  spec.tunnel = "127.0.0.1:50123";
  spec.folder = "out";
  spec.recording = "gpgnet://127.0.0.1:15000/4242/Player.SCFAreplay";
  spec.engineArgs = {"/init", "init_faf.lua"};
  const auto args = ReadArgsFrom(scfa::online::SimulatingProgramArgs(spec));

  SLiveOptions live;
  bool bad = false;
  const auto read = ReadLiveOptions(args, live, bad);
  ASSERT_TRUE(read.has_value()) << read.error();
  EXPECT_FALSE(bad);
  EXPECT_EQ(live.matchPath, spec.matchFile);
  EXPECT_EQ(live.uid, 4242);
  EXPECT_EQ(live.hostListen, spec.listen);
  EXPECT_EQ(live.bindAddress, spec.bindAddress);
  EXPECT_EQ(live.signalDir, spec.signalFolder);
  EXPECT_EQ(live.tunnel, spec.tunnel);
  EXPECT_EQ(live.recordPath, spec.recording);
  EXPECT_DOUBLE_EQ(live.connectSeconds, 120.0);
  EXPECT_DOUBLE_EQ(live.waitPlayersSeconds, 180.0);
  EXPECT_DOUBLE_EQ(live.ejectSeconds, 10.0);
  EXPECT_TRUE(live.ownSeat);
  EXPECT_TRUE(live.keepEjected);
  // What the arguments leave out keeps its default.
  EXPECT_TRUE(live.ordersPath.empty());
  EXPECT_FALSE(live.forceRelay);
  EXPECT_EQ(live.stopBeat, 0);
  EXPECT_DOUBLE_EQ(live.carriedGoneSeconds, 30.0);
  EXPECT_EQ(live.inGame, nullptr);

  std::string label;
  int pace = 0;
  EXPECT_TRUE(scfa::headless::ReadTextOption(args, "--label", label));
  EXPECT_TRUE(scfa::headless::ReadNumberOption(args, "--pace", pace, bad));
  EXPECT_EQ(label, "sim4242");
  EXPECT_EQ(pace, 100);
  EXPECT_FALSE(bad);
}

TEST(
  LiveOptions,
  APlayersOwnGameNeedsAPlaceToJoinAndGivesTheOrders
)
{
  SLiveOptions live;
  bool bad = false;
  EXPECT_FALSE(ReadLiveOptions(ReadArgsFrom({"--live-uid", "1", "--live-own-seat"}), live, bad).has_value());
  live = {};
  EXPECT_FALSE(
    ReadLiveOptions(
      ReadArgsFrom({"--live-uid", "1", "--live-own-seat", "--live-host-listen", "[::]:1", "--orders", "o.txt"}),
      live,
      bad
    )
      .has_value()
  );
}

TEST(
  LiveOptions,
  ANumberThatIsNoneIsBad
)
{
  SLiveOptions live;
  bool bad = false;
  ASSERT_TRUE(ReadLiveOptions(ReadArgsFrom({"--live-uid", "12x"}), live, bad).has_value());
  EXPECT_TRUE(bad);
  // The player's id has no default.
  bad = false;
  ASSERT_TRUE(ReadLiveOptions(ReadArgsFrom({}), live, bad).has_value());
  EXPECT_TRUE(bad);
}

TEST(
  LiveOptions,
  ASwitchThatTakesTwoValuesNeedsBoth
)
{
  SLiveOptions live;
  bool bad = false;
  ASSERT_TRUE(
    ReadLiveOptions(ReadArgsFrom({"--live-uid", "1", "--live-carried-leave", "7", "900"}), live, bad).has_value()
  );
  EXPECT_EQ(live.carriedLeaveUid, 7);
  EXPECT_EQ(live.carriedLeaveBeat, 900);
  live = {};
  ASSERT_TRUE(ReadLiveOptions(ReadArgsFrom({"--live-uid", "1", "--live-carried-leave", "7"}), live, bad).has_value());
  EXPECT_EQ(live.carriedLeaveUid, 0);
}

// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The decals and sounds lanes (src/remote/wire/DecalSoundLanes.h): their framing, the server's per-army decal routes
// (a decal goes to an army once it may see it and leaves when it may not or is gone, an object id used again is removed
// one beat and added the next, a whole lane after a reconnect) and the client's receiver.

#include <array>
#include <cstdint>
#include <vector>

#include <gtest/gtest.h>

#include "remote/wire/DecalSoundLanes.h"

namespace
{
  using scfa::remote::wire::CDecalLaneReceiver;
  using scfa::remote::wire::CDecalRoutes;
  using scfa::remote::wire::DecodeDecalLane;
  using scfa::remote::wire::DecodeSoundLane;
  using scfa::remote::wire::EncodeDecalLane;
  using scfa::remote::wire::EncodeSoundLane;
  using scfa::remote::wire::SDecalLane;
  using scfa::remote::wire::SDecalRecord;
  using scfa::remote::wire::SLiveDecal;
  using scfa::remote::wire::SSoundLane;

  SDecalRecord Decal(
    const std::uint32_t object
  )
  {
    SDecalRecord decal;
    decal.object = object;
    decal.position = {10.5f, -2.0f, 300.25f};
    decal.size = {4.0f, 1.0f, 4.0f};
    decal.rotation = {0.0f, 1.5f, -0.0f};
    decal.texture1 = 7;
    decal.texture2 = 0;
    decal.type = 3;
    decal.splat = (object & 1u) != 0u;
    decal.lod = 120.0f;
    decal.startTick = object * 100u;
    decal.army = 1;
    decal.fidelity = 2;
    return decal;
  }

  std::vector<std::uint32_t> Objects(
    const std::vector<SDecalRecord>& decals
  )
  {
    std::vector<std::uint32_t> objects;
    for (const SDecalRecord& decal : decals) {
      objects.push_back(decal.object);
    }
    return objects;
  }
} // namespace

TEST(
  DecalSoundLanes,
  EmptyLanesAreNoBytes
)
{
  std::vector<std::uint8_t> bytes;
  EncodeDecalLane(SDecalLane{}, bytes);
  EncodeSoundLane(SSoundLane{}, bytes);
  EXPECT_TRUE(bytes.empty());
  SDecalLane decals;
  decals.removed.push_back(9);
  ASSERT_TRUE(DecodeDecalLane({}, decals));
  EXPECT_TRUE(decals.Empty());
}

TEST(
  DecalSoundLanes,
  DecalLaneRoundTrips
)
{
  SDecalLane lane;
  lane.whole = true;
  lane.removed = {4, 70000};
  lane.added = {Decal(1), Decal(2), Decal(300)};
  std::vector<std::uint8_t> bytes;
  EncodeDecalLane(lane, bytes);
  SDecalLane read;
  ASSERT_TRUE(DecodeDecalLane(bytes, read));
  EXPECT_EQ(read.whole, lane.whole);
  EXPECT_EQ(read.removed, lane.removed);
  EXPECT_EQ(read.added, lane.added);
  // Cut short or with a byte too many, it is damaged.
  bytes.pop_back();
  EXPECT_FALSE(DecodeDecalLane(bytes, read));
  bytes.push_back(2u);
  bytes.push_back(0u);
  EXPECT_FALSE(DecodeDecalLane(bytes, read));
}

TEST(
  DecalSoundLanes,
  SoundLaneRoundTrips
)
{
  SSoundLane lane;
  lane.oneShots = {{5, {1.0f, 2.0f, 3.0f}, 1}, {6, {-1.0f, 0.0f, 9.0f}, 4}};
  lane.loopStarts = {{1, 5}, {200, 6}};
  lane.loopStops = {3};
  std::vector<std::uint8_t> bytes;
  EncodeSoundLane(lane, bytes);
  SSoundLane read;
  ASSERT_TRUE(DecodeSoundLane(bytes, read));
  EXPECT_FALSE(read.whole);
  EXPECT_EQ(read.oneShots, lane.oneShots);
  EXPECT_EQ(read.loopStarts, lane.loopStarts);
  EXPECT_EQ(read.loopStops, lane.loopStops);
  // A count larger than the bytes left is damaged, not a huge allocation.
  const std::vector<std::uint8_t> huge = {0u, 0xFFu, 0xFFu, 0x3Fu};
  EXPECT_FALSE(DecodeSoundLane(huge, read));
}

TEST(
  DecalSoundLanes,
  RoutesFollowEachArmysSight
)
{
  CDecalRoutes routes;
  std::array<SDecalLane, CDecalRoutes::kArmies> lanes;
  const SDecalRecord a = Decal(1);
  const SDecalRecord b = Decal(2);
  const SDecalRecord c = Decal(5);
  constexpr std::uint32_t kArmy0 = 1u;
  constexpr std::uint32_t kArmy1 = 2u;
  constexpr std::uint32_t kPlayers = kArmy0 | kArmy1;

  // Each client's numbers are its own, from 1, in the order it is sent decals. Beat 1: a is seen by both, b only by
  // army 1, c by army 0.
  std::vector<SLiveDecal> live = {
    {1, 10, kArmy0 | kArmy1, &a},
    {2, 10, kArmy1, &b},
    {5, 10, kArmy0, &c},
  };
  routes.Beat(live, kPlayers, 0u, lanes);
  EXPECT_EQ(Objects(lanes[0].added), (std::vector<std::uint32_t>{1, 2}));
  EXPECT_EQ(Objects(lanes[1].added), (std::vector<std::uint32_t>{1, 2}));
  EXPECT_TRUE(lanes[0].removed.empty());
  EXPECT_TRUE(lanes[2].Empty()); // not a player

  // Beat 2: nothing changed, nothing goes.
  routes.Beat(live, kPlayers, 0u, lanes);
  EXPECT_TRUE(lanes[0].Empty());
  EXPECT_TRUE(lanes[1].Empty());

  // Beat 3: army 0 now sees b too; a expires; army 1 keeps b.
  live = {{2, 10, kArmy0 | kArmy1, &b}, {5, 10, kArmy0, &c}};
  routes.Beat(live, kPlayers, 0u, lanes);
  EXPECT_EQ(Objects(lanes[0].added), (std::vector<std::uint32_t>{3}));
  EXPECT_EQ(lanes[0].removed, (std::vector<std::uint32_t>{1}));
  EXPECT_TRUE(lanes[1].added.empty());
  EXPECT_EQ(lanes[1].removed, (std::vector<std::uint32_t>{1}));
  EXPECT_EQ(routes.Held(0), 2u);

  // Beat 4: object 5 is another decal now (made at tick 40): removed this beat, added the next.
  live = {{2, 10, kArmy0 | kArmy1, &b}, {5, 40, kArmy0, &c}};
  routes.Beat(live, kPlayers, 0u, lanes);
  EXPECT_EQ(lanes[0].removed, (std::vector<std::uint32_t>{2}));
  EXPECT_TRUE(lanes[0].added.empty());
  routes.Beat(live, kPlayers, 0u, lanes);
  EXPECT_EQ(Objects(lanes[0].added), (std::vector<std::uint32_t>{4}));
  EXPECT_TRUE(lanes[0].removed.empty());

  // A reconnect: army 1's lane is whole, with everything it may see, under the numbers it had.
  routes.Beat(live, kPlayers, kArmy1, lanes);
  EXPECT_TRUE(lanes[1].whole);
  EXPECT_EQ(Objects(lanes[1].added), (std::vector<std::uint32_t>{2}));
  EXPECT_TRUE(lanes[0].Empty());

  // And one new to it, at the same time as another goes.
  live = {{5, 40, kArmy1, &c}};
  routes.Beat(live, kPlayers, kArmy1, lanes);
  EXPECT_TRUE(lanes[1].whole);
  EXPECT_EQ(Objects(lanes[1].added), (std::vector<std::uint32_t>{3}));
  EXPECT_TRUE(lanes[1].removed.empty());
  EXPECT_EQ(lanes[0].removed, (std::vector<std::uint32_t>{3, 4}));
}

TEST(
  DecalSoundLanes,
  AClientsLaneIsTheSameWhateverElseIsDrawnOutOfItsSight
)
{
  // The sim numbers every army's decals in one row; army 0's lanes mustn't tell how many it isn't shown.
  constexpr std::uint32_t kArmy0 = 1u;
  constexpr std::uint32_t kArmy1 = 2u;
  CDecalRoutes quiet;
  CDecalRoutes busy;
  std::array<SDecalLane, CDecalRoutes::kArmies> quietLanes;
  std::array<SDecalLane, CDecalRoutes::kArmies> busyLanes;
  const SDecalRecord record = Decal(9);
  std::vector<SLiveDecal> quietLive;
  std::vector<SLiveDecal> busyLive;
  std::uint32_t quietNext = 0;
  std::uint32_t busyNext = 0;
  for (std::uint32_t beat = 1; beat < 60; ++beat) {
    for (std::uint32_t i = 0; i < beat % 3u; ++i) {
      busyLive.push_back({++busyNext, beat, kArmy1, &record});
    }
    quietLive.push_back({++quietNext, beat, kArmy0, &record});
    busyLive.push_back({++busyNext, beat, kArmy0 | kArmy1, &record});
    const auto expired = [beat](const SLiveDecal& decal) {
      return decal.created + 7u < beat;
    };
    std::erase_if(quietLive, expired);
    std::erase_if(busyLive, expired);
    const std::uint32_t whole = beat % 25u == 0u ? kArmy0 : 0u;
    quiet.Beat(quietLive, kArmy0 | kArmy1, whole, quietLanes);
    busy.Beat(busyLive, kArmy0 | kArmy1, whole, busyLanes);
    std::vector<std::uint8_t> quietBytes;
    std::vector<std::uint8_t> busyBytes;
    EncodeDecalLane(quietLanes[0], quietBytes);
    EncodeDecalLane(busyLanes[0], busyBytes);
    ASSERT_FALSE(quietBytes.empty()) << "beat " << beat;
    ASSERT_EQ(quietBytes, busyBytes) << "beat " << beat;
  }
}

TEST(
  DecalSoundLanes,
  TwoHostsNumberAClientsDecalsAlike
)
{
  // A carried player goes on from another host's lanes without a whole view: one that sent it a lane whole meanwhile,
  // also on a beat with new decals and one made anew under its id, numbers them as one that didn't.
  constexpr std::uint32_t kArmy0 = 1u;
  CDecalRoutes one;
  CDecalRoutes other;
  std::array<SDecalLane, CDecalRoutes::kArmies> oneLanes;
  std::array<SDecalLane, CDecalRoutes::kArmies> otherLanes;
  const SDecalRecord record = Decal(9);
  std::vector<SLiveDecal> live;
  std::uint32_t next = 0;
  for (std::uint32_t beat = 1; beat < 60; ++beat) {
    live.push_back({++next, beat, kArmy0, &record});
    live.push_back({++next, beat, beat % 2u == 0u ? kArmy0 : 0u, &record});
    std::erase_if(live, [beat](const SLiveDecal& decal) {
      return decal.created + 7u < beat;
    });
    live.front().created = beat; // the oldest one's id, for a new decal
    const bool whole = beat % 9u == 4u;
    one.Beat(live, kArmy0, whole ? kArmy0 : 0u, oneLanes);
    other.Beat(live, kArmy0, 0u, otherLanes);
    if (whole) {
      continue;
    }
    std::vector<std::uint8_t> oneBytes;
    std::vector<std::uint8_t> otherBytes;
    EncodeDecalLane(oneLanes[0], oneBytes);
    EncodeDecalLane(otherLanes[0], otherBytes);
    ASSERT_FALSE(oneBytes.empty()) << "beat " << beat;
    ASSERT_EQ(oneBytes, otherBytes) << "beat " << beat;
  }
}

TEST(
  DecalSoundLanes,
  ReceiverDropsWhatItDoesntHold
)
{
  CDecalLaneReceiver receiver;
  SDecalLane lane;
  lane.added = {Decal(1), Decal(2)};
  std::vector<std::uint32_t> removed;
  std::vector<const SDecalRecord*> added;
  receiver.Apply(lane, removed, added);
  EXPECT_EQ(added.size(), 2u);
  EXPECT_TRUE(removed.empty());

  lane = SDecalLane{};
  lane.removed = {2, 9};
  removed.clear();
  added.clear();
  receiver.Apply(lane, removed, added);
  EXPECT_EQ(removed, (std::vector<std::uint32_t>{2})); // 9 was never held
  EXPECT_EQ(receiver.Held(), 1u);

  // Whole: 1 stays as it is, 3 is new, nothing else is held.
  lane = SDecalLane{};
  lane.whole = true;
  lane.added = {Decal(1), Decal(3)};
  removed.clear();
  added.clear();
  receiver.Apply(lane, removed, added);
  EXPECT_TRUE(removed.empty());
  ASSERT_EQ(added.size(), 1u);
  EXPECT_EQ(added[0]->object, 3u);
  EXPECT_EQ(receiver.Held(), 2u);
}

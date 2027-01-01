// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// What a view's pose lane carries of another army's unit, which its client holds as a blip (src/remote/PoseTracker.h):
// the unit's pose while the view sees it, the last one it saw after that, and never anything of a unit it doesn't see.
// The units are made by hand, without a sim; the lanes are read back as a client reads them. Then who sees a unit by
// its blip (`ViewsSeeingUnit`), which decides all of that.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <vector>

#include <gtest/gtest.h>

#include "moho/ai/IAiReconDB.h"
#include "moho/sim/ReconBlip.h"
#include "remote/AnimationTracks.h"
#include "remote/PoseTracker.h"
#include "remote/VisibilityOracle.h"
#include "remote/wire/BitStream.h"
#include "remote/wire/PoseLane.h"
#include "remote/wire/SessionTables.h"

namespace scfa::remote
{
  /**
   * Units whose poses the test writes: `Refresh` takes them for read.
   */
  struct PoseTrackerTestAccess
  {
    static CPoseTracker::SUnit& AddUnit(
      CPoseTracker& tracker,
      const std::uint32_t id,
      moho::Entity* const entity
    )
    {
      auto unit = std::make_unique<CPoseTracker::SUnit>();
      unit->id = id;
      unit->entity = entity;
      return *tracker.mUnits.emplace_back(std::move(unit));
    }
    static void SkipReads(
      CPoseTracker& tracker
    )
    {
      for (const std::unique_ptr<CPoseTracker::SUnit>& unit : tracker.mUnits) {
        unit->visited = static_cast<std::uint32_t>(tracker.mBeats) + 1u;
      }
    }
    static void Touch(
      CPoseTracker& tracker,
      CPoseTracker::SUnit& unit
    )
    {
      tracker.mTouched.push_back(&unit);
    }
  };
} // namespace scfa::remote

namespace
{
  using scfa::remote::CPoseTracker;
  using scfa::remote::PoseTrackerTestAccess;
  using scfa::remote::SBlipSight;
  using SHeldPose = CPoseTracker::SHeldPose;
  using scfa::remote::TrackTimeAt;
  using scfa::remote::wire::SPoseBone;
  using scfa::remote::wire::SPoseTrack;
  using scfa::remote::wire::SUnitPose;

  constexpr std::uint32_t kUnit = 0x00100007u;
  constexpr std::uint32_t kBlip = 0x30100003u;
  constexpr std::uint32_t kBlipAsNamed = 0x30100000u; // the view's own id of it
  constexpr std::size_t kView = 4;
  constexpr std::size_t kOtherView = 5;
  constexpr std::uint32_t kViewBit = 1u << kView;
  constexpr std::uint32_t kOtherViewBit = 1u << kOtherView;

  /**
   * One client of a view: what its lanes made of the poses it holds.
   */
  struct SClient
  {
    std::size_t view = kView;
    std::vector<SHeldPose> before{};
    std::vector<CPoseTracker::SOwedPose> owed{};
    std::map<std::uint32_t, std::vector<SPoseBone>> poses{};
    std::map<std::uint32_t, std::vector<std::uint8_t>> covered{};
  };

  class PoseTracker : public ::testing::Test
  {
  protected:
    PoseTracker()
      : mUnit(PoseTrackerTestAccess::AddUnit(mTracker, kUnit, Entity()))
    {
      mUnit.sent = std::vector<SPoseBone>(4);
      mUnit.sent[3].visible = false; // an upgrade that isn't built
    }

    /**
     * A beat of the sim: who sees the unit now, if that changed, and whether the unit is still there.
     */
    void Beat(
      const std::optional<std::uint32_t> sight = {},
      const bool alive = true,
      const bool blipGone = false
    )
    {
      PoseTrackerTestAccess::SkipReads(mTracker);
      std::vector<SBlipSight> sights;
      if (sight || blipGone) {
        sights.push_back(
          {.blip = kBlip, .unit = alive ? kUnit : 0u, .views = sight.value_or(0u), .mobile = mMobile, .gone = blipGone}
        );
      }
      const std::uint32_t id = kUnit;
      moho::Entity* const entity = Entity();
      mTracker.Refresh(
        std::span<const std::uint32_t>(&id, alive ? 1u : 0u),
        std::span<moho::Entity* const>(&entity, alive ? 1u : 0u),
        sights,
        false
      );
    }

    /**
     * After `Beat`: the unit moves a bone, as reading its pose finds.
     */
    void Move(
      const std::uint16_t bone,
      const std::int32_t by
    )
    {
      SPoseBone step;
      step.position[0] = by;
      step.rotation = {};
      step.visible = mUnit.sent[bone].visible;
      mUnit.sent[bone].position[0] += by;
      mUnit.changed.push_back(bone);
      mUnit.differences.push_back(step);
      PoseTrackerTestAccess::Touch(mTracker, mUnit);
    }

    /**
     * The view's lane of this beat, applied as a client applies it; what it carried.
     */
    std::vector<SUnitPose> Send(
      SClient& client,
      const bool fresh = false,
      const std::size_t budget = 0,
      scfa::remote::wire::CClientTables* const tables = nullptr
    )
    {
      if (fresh) {
        client.poses.clear();
        client.covered.clear();
      }
      // As `CViewFrames::HeldPoses`.
      std::vector<SHeldPose> held;
      for (const CPoseTracker::SBlip& blip : mTracker.Blips()) {
        const bool seen = ((blip.seeing >> client.view) & 1u) != 0u;
        if (seen || blip.LastSeenBy(client.view) != nullptr) {
          held.push_back({.id = kBlipAsNamed, .simId = blip.id, .seen = seen});
        }
      }
      scfa::remote::wire::BitWriter writer;
      EXPECT_TRUE(mTracker.EncodeViewBudgeted(
        client.view,
        held,
        client.before,
        fresh,
        budget,
        std::vector<float>(held.size()),
        mBeat++,
        client.owed,
        writer,
        tables
      ));
      client.before = held;
      scfa::remote::wire::BitReader reader(writer.Bytes());
      std::vector<SUnitPose> lane;
      EXPECT_TRUE(scfa::remote::wire::DecodePoseLane(reader, lane));
      for (const SUnitPose& pose : lane) {
        std::vector<SPoseBone>& bones = client.poses[pose.id];
        std::vector<std::uint8_t>& covered = client.covered[pose.id];
        if (pose.whole) {
          bones = pose.bones;
          covered.assign(bones.size(), 0u);
        }
        for (const std::uint16_t bone : pose.covered) {
          covered.at(bone) ^= 1u;
        }
        for (std::size_t i = 0; i < pose.indices.size(); ++i) {
          bones.at(pose.indices[i]).position[0] += pose.bones[i].position[0];
        }
      }
      return lane;
    }

    /**
     * Never read: the tracker only compares it.
     */
    [[nodiscard]] moho::Entity* Entity() noexcept
    {
      return reinterpret_cast<moho::Entity*>(&mEntity);
    }

    bool mMobile = false;
    std::uint64_t mEntity = 0;
    CPoseTracker mTracker;
    CPoseTracker::SUnit& mUnit;
    std::uint32_t mBeat = 0;
  };
} // namespace

TEST_F(
  PoseTracker,
  AUnitInSightGoesWholeAndThenItsChanges
)
{
  SClient client;
  Beat(); // on radar at most: the view has the blip, and nothing of the unit's body
  EXPECT_TRUE(Send(client).empty());

  Beat(kViewBit);
  std::vector<SUnitPose> lane = Send(client);
  ASSERT_EQ(lane.size(), 1u);
  EXPECT_EQ(lane[0].id, kBlipAsNamed); // as the client's records name it
  EXPECT_TRUE(lane[0].whole);
  EXPECT_FALSE(client.poses[kBlipAsNamed][3].visible);

  Beat();
  Move(1, 40);
  lane = Send(client);
  ASSERT_EQ(lane.size(), 1u);
  EXPECT_FALSE(lane[0].whole);
  EXPECT_EQ(lane[0].indices, std::vector<std::uint16_t>{1});
  EXPECT_EQ(client.poses[kBlipAsNamed], mUnit.sent);
}

TEST_F(
  PoseTracker,
  AnAnimationsNameGoesByTheClientsNumberWhenItSeesTheUnit
)
{
  scfa::remote::wire::CSessionTableWriters session;
  (void)session.Name("/anotherunits.sca");
  mUnit.tracks.emplace_back().sent.name = session.Name("/walk.sca");
  scfa::remote::wire::CClientTables unseen(session);
  SClient blind;
  Beat(0u);
  EXPECT_TRUE(Send(blind, false, 0, &unseen).empty());
  EXPECT_EQ(unseen.KnownName(mUnit.tracks[0].sent.name), scfa::remote::wire::COrdinalTable::kNone);

  Beat(kViewBit);
  for (const std::size_t budget : {std::size_t{0}, std::size_t{1000}}) {
    scfa::remote::wire::CClientTables tables(session);
    SClient client;
    const std::vector<SUnitPose> lane = Send(client, false, budget, &tables);
    ASSERT_EQ(lane.size(), 1u);
    ASSERT_EQ(lane[0].tracks.size(), 1u);
    EXPECT_EQ(lane[0].tracks[0].name, 0u);

    scfa::remote::wire::CClientTables::SHeld held;
    scfa::remote::wire::BitWriter record;
    ASSERT_TRUE(tables.WriteRecord(held, {}, record));
    scfa::remote::wire::BitReader reader(record.Bytes());
    scfa::remote::wire::CSessionTableReaders read;
    ASSERT_TRUE(read.Read(reader));
    ASSERT_EQ(read.Names().Size(), 1u);
    EXPECT_EQ(*read.Names().Find(0u), "/walk.sca");
  }
}

TEST_F(
  PoseTracker,
  OutOfSightAViewKeepsWhatItSawLast
)
{
  SClient client;
  SClient other{.view = kOtherView};
  Beat(kViewBit | kOtherViewBit);
  (void)Send(client);
  (void)Send(other);
  const std::vector<SPoseBone> seen = mUnit.sent;

  // From the beat the view sees the unit no more, what it does then included.
  Beat(kOtherViewBit);
  Move(0, 100);
  EXPECT_TRUE(Send(client).empty());
  EXPECT_EQ(client.poses[kBlipAsNamed], seen);
  (void)Send(other);
  EXPECT_EQ(other.poses[kBlipAsNamed], mUnit.sent);

  // Nor does a client that comes back find out.
  Beat();
  Move(2, 60);
  (void)Send(other);
  const std::vector<SUnitPose> lane = Send(client, true);
  ASSERT_EQ(lane.size(), 1u);
  EXPECT_TRUE(lane[0].whole);
  EXPECT_EQ(client.poses[kBlipAsNamed], seen);
  Beat();
  EXPECT_TRUE(Send(client).empty());

  // Seen again, it's whole: the client missed what moved.
  Beat(kViewBit | kOtherViewBit);
  EXPECT_TRUE(Send(client).at(0).whole);
  EXPECT_EQ(client.poses[kBlipAsNamed], mUnit.sent);
  (void)Send(other);
  EXPECT_EQ(other.poses[kBlipAsNamed], mUnit.sent);
}

TEST_F(
  PoseTracker,
  AClientStopsPlayingAUnitThatLeavesItsSight
)
{
  mUnit.covered = {0u, 1u, 1u, 0u};
  SClient client;
  Beat(kViewBit);
  (void)Send(client);
  EXPECT_EQ(client.covered[kBlipAsNamed], mUnit.covered);

  Beat(0u);
  Move(1, 30);
  const std::vector<SUnitPose> lane = Send(client, false, 1);
  ASSERT_EQ(lane.size(), 1u);
  EXPECT_FALSE(lane[0].whole);
  EXPECT_TRUE(lane[0].bones.empty());
  EXPECT_EQ(client.covered[kBlipAsNamed], std::vector<std::uint8_t>(4, 0u));
}

TEST_F(
  PoseTracker,
  AMobileUnitOutOfSightIsNotSentAgain
)
{
  mMobile = true;
  mUnit.covered = {0u, 1u, 0u, 0u};
  SClient client;
  Beat(kViewBit);
  (void)Send(client);
  Beat(0u);
  (void)Send(client);
  EXPECT_EQ(client.covered[kBlipAsNamed], std::vector<std::uint8_t>(4, 0u));
  EXPECT_TRUE(Send(client, true).empty()); // no client draws it
  Beat(kViewBit);
  EXPECT_TRUE(Send(client).at(0).whole);
}

TEST_F(
  PoseTracker,
  AUnitGoneOutOfSightLeavesWhatWasSeen
)
{
  SClient client;
  Beat(kViewBit);
  (void)Send(client);
  const std::vector<SPoseBone> seen = mUnit.sent;

  // It leaves the sim: `mUnit` dangles from here on. Its blip stays, and no change of the blip says so.
  Beat({}, false);
  EXPECT_TRUE(Send(client).empty());
  EXPECT_EQ(Send(client, true).size(), 1u);
  EXPECT_EQ(client.poses[kBlipAsNamed], seen);

  Beat({}, false, true);
  EXPECT_TRUE(mTracker.Blips().empty());
  EXPECT_TRUE(Send(client).empty());
}

TEST_F(
  PoseTracker,
  AClientOwedAPoseWhenSightEndsGetsWhatItSawLast
)
{
  SClient client;
  Beat(kViewBit);
  (void)Send(client);
  Beat();
  Move(1, 50);
  client.owed = {{.id = kBlipAsNamed}}; // the budget left this change out
  const std::vector<SPoseBone> seen = mUnit.sent;

  Beat(0u);
  Move(1, 70);
  const std::vector<SUnitPose> lane = Send(client, false, 100000);
  ASSERT_EQ(lane.size(), 1u);
  EXPECT_TRUE(lane[0].whole);
  EXPECT_EQ(client.poses[kBlipAsNamed], seen);
  EXPECT_TRUE(client.owed.empty());
}

TEST_F(
  PoseTracker,
  AClientIsNotToldSinceWhenAnAnimationPlays
)
{
  constexpr float kDuration = 3.7f;
  const auto track = [](const bool looping, const float step, const float ramp) {
    CPoseTracker::STrack out;
    out.sent = {.name = 5, .looping = looping, .time = 0.3f, .step = step, .ramp = ramp};
    scfa::remote::wire::QuantizeTrackTiming(out.sent);
    out.binding.duration = kDuration;
    return out;
  };
  // A turning radar dish, a walker past its start, a gate that opened once.
  mUnit.tracks = {track(true, 0.1f, 0.0f), track(true, 0.02f, 0.008f), track(false, 0.1f, 0.0f)};
  mUnit.covered = {0u, 1u, 1u, 0u};

  constexpr std::uint32_t kSeenAt = 6296;
  for (std::uint32_t beat = 0; beat < kSeenAt; ++beat) {
    Beat();
  }
  Beat(kViewBit);
  SClient client;
  const std::vector<SUnitPose> lane = Send(client);
  ASSERT_EQ(lane.size(), 1u);
  ASSERT_EQ(lane[0].tracks.size(), mUnit.tracks.size());
  for (std::size_t i = 0; i < mUnit.tracks.size(); ++i) {
    const SPoseTrack& server = mUnit.tracks[i].sent;
    const SPoseTrack& sent = lane[0].tracks[i];
    EXPECT_EQ(sent.beatsAgo, 0u);
    EXPECT_LE(sent.time, kDuration + 0.001f); // nor does the time tell how often it went round
    for (std::uint32_t after = 0; after < 500u; after += 7u) {
      float apart = std::fabs(
        TrackTimeAt(sent.time, sent.step, sent.ramp, after, sent.looping, kDuration) -
        TrackTimeAt(server.time, server.step, server.ramp, kSeenAt + after, server.looping, kDuration)
      );
      apart = server.looping ? std::min(apart, kDuration - apart) : apart;
      EXPECT_LT(apart, 0.0005f) << "track " << i << ", " << after << " beats later";
    }
  }

  // While a track still speeds up, only its origin says how: less than a second ago.
  mUnit.tracks = {track(true, 0.02f, 0.008f)};
  mUnit.tracks[0].originBeat = kSeenAt - 3u;
  EXPECT_EQ(Send(client, true).at(0).tracks.at(0).beatsAgo, 3u);
}

namespace
{
  /**
   * A blip as four armies' recon records hold it.
   */
  struct SBlipOfArmies
  {
    std::vector<moho::SPerArmyReconInfo> records = std::vector<moho::SPerArmyReconInfo>(4);
    scfa::remote::SEntityFacts facts{.kind = scfa::remote::SEntityFacts::EKind::Blip};
    bool decoy = false;

    void Hold(
      const std::size_t army,
      const std::uint32_t flags
    )
    {
      records[army].mReconFlags = flags;
      facts.blipNeedsFlush |= std::uint64_t{1} << army;
    }
    /**
     * Who sees the unit: armies 0 to 3, each with a view of its own.
     */
    [[nodiscard]] std::uint32_t Seeing() const
    {
      constexpr scfa::remote::SBlipViewer kViewers[] = {{0, 0x1}, {1, 0x2}, {2, 0x4}, {3, 0x8}};
      return scfa::remote::ViewsSeeingUnit(facts, decoy, records, kViewers);
    }
  };
} // namespace

TEST(
  BlipSight,
  OnlyAnArmyThatSeesTheUnitNowGetsItsPose
)
{
  SBlipOfArmies blip;
  blip.Hold(0, moho::RECON_Radar);
  blip.Hold(1, moho::RECON_Radar | moho::RECON_LOSEver); // seen before, on radar now
  blip.Hold(2, moho::RECON_LOSNow | moho::RECON_LOSEver);
  blip.records[3].mReconFlags = moho::RECON_LOSNow; // left over: that army holds the blip no more
  EXPECT_EQ(blip.Seeing(), 0x4u);

  blip.decoy = true;
  EXPECT_EQ(blip.Seeing(), 0u);
  blip.decoy = false;
  blip.facts.destroyed = true;
  EXPECT_EQ(blip.Seeing(), 0u);
}

TEST(
  BlipSight,
  ATeamSeesByTheRecordItsViewShowsTheBlipBy
)
{
  constexpr scfa::remote::SBlipViewer kTeams[] = {{4, 0x5}, {5, 0xA}}; // armies 0 and 2, 1 and 3
  SBlipOfArmies blip;
  blip.Hold(2, moho::RECON_LOSNow);
  EXPECT_EQ(scfa::remote::BlipRecordArmy(blip.facts, 0x5u), 2);
  EXPECT_EQ(scfa::remote::BlipRecordArmy(blip.facts, 0xAu), -1);
  EXPECT_EQ(scfa::remote::ViewsSeeingUnit(blip.facts, false, blip.records, kTeams), 1u << 4u);

  // The view's record of the blip is army 0's from now on, which says "on radar": no pose beside it.
  blip.Hold(0, moho::RECON_Radar);
  EXPECT_EQ(scfa::remote::BlipRecordArmy(blip.facts, 0x5u), 0);
  EXPECT_EQ(scfa::remote::ViewsSeeingUnit(blip.facts, false, blip.records, kTeams), 0u);
}

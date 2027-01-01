// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The replay that a match records is optional: a file that refuses its first bytes is the same as none (issue #1486),
// and a match that is played again asks for its file again (issue #1487).

#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#include "lua/LuaObject.h"
#include "moho/misc/LaunchInfoBase.h"
#include "moho/misc/ReplaySource.h"
#include "moho/misc/SessionStartup.h"
#include "moho/net/CRejoinFeed.h"
#include "moho/net/NetConVars.h"
#include "moho/sim/CWldMap.h"
#include "moho/sim/CWldSession.h"
#include "moho/sim/RRuleGameRules.h"
#include "moho/sim/WldSessionInfo.h"
#include "scfa/core/streams/Stream.h"

namespace
{
  /**
   * The launch of a small game.
   */
  [[nodiscard]] std::unique_ptr<moho::SWldSessionInfo> MakeLaunch(
    const bool multiplayer = false
  )
  {
    auto info = std::make_unique<moho::SWldSessionInfo>();
    auto launch = std::make_shared<moho::LaunchInfoNew>();
    launch->mScenarioInfo = "{}";
    launch->mInitSeed = 7;
    info->mLaunchInfo = launch;
    info->mMapName = "/maps/test/test.scmap";
    info->mReplayWanted = true;
    info->mIsReplay = false;
    info->mIsMultiplayer = multiplayer;
    info->mClientManager = nullptr;
    info->mSourceId = 255u;
    return info;
  }

  /**
   * Takes `room` bytes, and then refuses, as a file on a full disk does.
   */
  class CSmallDisk final : public scfa::Stream
  {
  public:
    CSmallDisk(
      std::shared_ptr<std::string> taken,
      const std::size_t room
    )
      : mTaken(std::move(taken))
      , mRoom(room)
    {}

    void VirtWrite(
      const char* const data,
      const std::size_t size
    ) override
    {
      if (mTaken->size() + size > mRoom) {
        throw std::runtime_error("There is not enough space on the disk.");
      }
      mTaken->append(data, size);
    }

  private:
    std::shared_ptr<std::string> mTaken;
    std::size_t mRoom;
  };

  constexpr std::size_t kMuchRoom = 1u << 20;
  constexpr std::size_t kLittleRoom = 20u;

  class RecordedReplay : public ::testing::Test
  {
  protected:
    void SetUp() override
    {
      moho::net_RejoinAccept = 0;
      moho::net_SessionSave = 0;
      moho::REPLAY_SetMatchRecording(nullptr);
    }

    void TearDown() override
    {
      moho::net_RejoinAccept = mRejoin;
      moho::net_SessionSave = mSave;
      std::vector<char> bytes;
      int beats = 0;
      (void)moho::REJOIN_TakeReceivedRecording(bytes, beats);
    }

    [[nodiscard]] std::unique_ptr<scfa::Stream> Begin(
      const moho::SWldSessionInfo& match,
      const std::size_t room
    )
    {
      mTaken->clear();
      mRecording = moho::REPLAY_Recording("C:/replays/new.SCFAReplay");
      return moho::VCR_BeginReplay(std::make_unique<CSmallDisk>(mTaken, room), mRecording, match, mStart);
    }

    [[nodiscard]] static std::string Header(
      const moho::SWldSessionInfo& match
    )
    {
      const auto bytes = std::make_shared<std::string>();
      CSmallDisk stream(bytes, kMuchRoom);
      moho::VCR_WriteReplayHeader(stream, match);
      return *bytes;
    }

    /**
     * The copy in memory, for saves and players who come back.
     */
    [[nodiscard]] static std::string InMemory(
      int* const beatsOut = nullptr
    )
    {
      std::vector<char> bytes;
      int beats = 0;
      if (!moho::REJOIN_CopyRecording(bytes, beats)) {
        return "none";
      }
      if (beatsOut != nullptr) {
        *beatsOut = beats;
      }
      return std::string(bytes.begin(), bytes.end());
    }

    [[nodiscard]] static std::string SaveReplaySays()
    {
      const auto saved = moho::REPLAY_SaveMatchRecording("C:/replays/", "kept.SCFAReplay");
      return saved ? "saved" : saved.error();
    }

    const int mRejoin = moho::net_RejoinAccept;
    const int mSave = moho::net_SessionSave;
    std::shared_ptr<std::string> mTaken = std::make_shared<std::string>();
    std::shared_ptr<moho::SMatchRecording> mRecording;
    moho::CMatchStart mStart;
  };

  TEST_F(
    RecordedReplay,
    AFileThatTakesItHasTheHeader
  )
  {
    const auto match = MakeLaunch();
    const auto replay = Begin(*match, kMuchRoom);
    ASSERT_NE(replay, nullptr);
    EXPECT_EQ(*mTaken, Header(*match));
    mStart.Take();
    EXPECT_EQ(SaveReplaySays(), "The replay can be saved once the game has ended.");
  }

  TEST_F(
    RecordedReplay,
    AMatchStartsWithoutAFileThatRefusesTheHeader
  )
  {
    const auto before = moho::REPLAY_Recording("C:/replays/before.SCFAReplay");
    moho::REPLAY_SetMatchRecording(before);
    const auto match = MakeLaunch();
    EXPECT_EQ(Begin(*match, kLittleRoom), nullptr); // as when it can't be opened
    EXPECT_EQ(mRecording->state, moho::ERecordingState::Failed);
    mStart.Take(); // the cut off file is no match's replay: the one before is still the last
    EXPECT_EQ(SaveReplaySays(), "The replay can be saved once the game has ended.");
    EXPECT_EQ(before->state, moho::ERecordingState::Written);
  }

  TEST_F(
    RecordedReplay,
    AMatchThatTakesPlayersBackKeepsItInMemory
  )
  {
    moho::net_RejoinAccept = 1;
    const auto match = MakeLaunch(true);
    const auto replay = Begin(*match, kLittleRoom);
    ASSERT_NE(replay, nullptr);
    EXPECT_EQ(InMemory(), Header(*match));
    replay->Write("more", 4u);
    replay->VirtFlush();
    EXPECT_EQ(InMemory(), Header(*match) + "more");
    EXPECT_LE(mTaken->size(), kLittleRoom);
    mStart.Take();
    EXPECT_EQ(SaveReplaySays(), "This game has no replay on this computer.");
  }

  /**
   * Its saves take the replay so far from the same copy.
   */
  TEST_F(
    RecordedReplay,
    AMatchThatCanBeSavedKeepsItInMemory
  )
  {
    moho::net_SessionSave = 1;
    const auto match = MakeLaunch(true);
    ASSERT_NE(Begin(*match, kLittleRoom), nullptr);
    const auto replay = Begin(*match, kLittleRoom);
    EXPECT_EQ(InMemory(), Header(*match));
    EXPECT_EQ(Begin(*MakeLaunch(), kLittleRoom), nullptr); // a game alone is saved another way
    const auto unopened = moho::VCR_BeginReplay(nullptr, nullptr, *match, mStart);
    ASSERT_NE(unopened, nullptr);
    EXPECT_EQ(InMemory(), Header(*match));
  }

  /**
   * A match that goes on from a save starts its replay with the one so far.
   */
  TEST_F(
    RecordedReplay,
    TheReplaySoFarIsRefusedTheSameWay
  )
  {
    const std::string soFar(5000u, 'r');
    const auto match = MakeLaunch(true);
    for (const int rejoin : {0, 1}) {
      for (const std::size_t room : {kLittleRoom, kMuchRoom}) {
        moho::net_RejoinAccept = rejoin;
        moho::REJOIN_KeepReceivedRecording({soFar.begin(), soFar.end()}, 120);
        const auto replay = Begin(*match, room);
        EXPECT_EQ(replay != nullptr, rejoin != 0 || room == kMuchRoom) << rejoin << " " << room;
        EXPECT_EQ(*mTaken, room == kMuchRoom ? soFar : std::string()) << rejoin << " " << room;
        int beats = 0;
        EXPECT_EQ(InMemory(&beats), replay != nullptr ? soFar : std::string("none")) << rejoin << " " << room;
        EXPECT_EQ(beats, replay != nullptr ? 120 : 0) << rejoin << " " << room;
      }
    }
  }

  /**
   * Matches played one after the other, as Restart Session starts them: each from the one before.
   */
  class RestartedMatch : public RecordedReplay
  {
  protected:
    void SetUp() override
    {
      RecordedReplay::SetUp();
      std::filesystem::remove_all(mFolder);
    }

    void TearDown() override
    {
      std::filesystem::remove_all(mFolder);
      RecordedReplay::TearDown();
    }

    /**
     * Its session, with its replay, if any, closed: that is where the next match finds the file.
     */
    [[nodiscard]] std::unique_ptr<moho::CWldSession> Play(
      moho::SWldSessionInfo& launch
    )
    {
      launch.mLaunchInfo->GetNew()->mInitSeed = ++mSeed;
      mStart.SetRecording(nullptr);
      const fa::auto_ptr<scfa::Stream> replay =
        moho::VCR_CreateReplay(launch, (mFolder / "match.SCFAReplay").string().c_str(), mStart);
      EXPECT_EQ(launch.mIsBeingRecorded, replay.get() != nullptr);
      mStart.Take();
      fa::auto_ptr<LuaPlus::LuaState> state(new LuaPlus::LuaState(LuaPlus::LuaState::LIB_BASE));
      fa::auto_ptr<moho::RRuleGameRules> rules;
      fa::auto_ptr<moho::CWldMap> map(new moho::CWldMap());
      map->mTerrainRes = moho::WLD_CreateHeadlessTerrainRes();
      auto session = std::make_unique<moho::CWldSession>(state, rules, map, launch);
      session->mLaunchInfo = launch.mLaunchInfo; // as the loader gives it to a match that can be restarted
      return session;
    }

    [[nodiscard]] std::string File() const
    {
      std::ifstream file(mFolder / "match.SCFAReplay", std::ios::binary);
      return {std::istreambuf_iterator<char>(file), {}};
    }

    const std::filesystem::path mFolder = std::filesystem::temp_directory_path() / "scfa_restarted_match";
    std::uint32_t mSeed = 100;
  };

  TEST_F(
    RestartedMatch,
    AsksForItsReplayAgainAfterAFileThatCouldntBeWritten
  )
  {
    const auto launch = MakeLaunch();
    auto session = Play(*launch); // there is no such folder
    EXPECT_FALSE(session->IsBeingRecorded);
    EXPECT_EQ(SaveReplaySays(), "This game has no replay on this computer.");

    fa::auto_ptr<moho::SWldSessionInfo> again = moho::WLD_SetupRestart(*session);
    session = Play(*again); // still none
    EXPECT_FALSE(session->IsBeingRecorded);

    std::filesystem::create_directories(mFolder);
    fa::auto_ptr<moho::SWldSessionInfo> third = moho::WLD_SetupRestart(*session);
    session = Play(*third);
    EXPECT_TRUE(session->IsBeingRecorded);
    EXPECT_EQ(File(), Header(*third)); // this match's own, by its seed

    std::filesystem::remove_all(mFolder);
    fa::auto_ptr<moho::SWldSessionInfo> fourth = moho::WLD_SetupRestart(*session);
    session = Play(*fourth);
    EXPECT_FALSE(session->IsBeingRecorded); // what came of the match before says nothing about this one
  }

  TEST_F(
    RestartedMatch,
    IsntRecordedWhenItsLaunchDoesntWantIt
  )
  {
    std::filesystem::create_directories(mFolder);
    const auto launch = MakeLaunch();
    launch->mReplayWanted = false;
    const auto session = Play(*launch);
    EXPECT_FALSE(session->IsBeingRecorded);
    const fa::auto_ptr<moho::SWldSessionInfo> again = moho::WLD_SetupRestart(*session);
    EXPECT_FALSE(Play(*again)->IsBeingRecorded);
    EXPECT_TRUE(std::filesystem::is_empty(mFolder));
  }
} // namespace

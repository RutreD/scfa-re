// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The replay that is watched belongs to its launch: one that never loaded leaves nothing behind for the next game
// (issue #1485).

#include <filesystem>
#include <memory>
#include <string>

#include <gtest/gtest.h>

#include "moho/lua/CScrLuaObjectFactory.h"
#include "moho/misc/LaunchInfoBase.h"
#include "moho/misc/SessionStartup.h"
#include "moho/sim/ReplayTimeline.h"
#include "moho/sim/RRuleGameRules.h"
#include "moho/sim/SimKeyframe.h"
#include "moho/sim/STIMap.h"
#include "moho/sim/WldSessionInfo.h"
#include "scfa/core/streams/FileStream.h"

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
    LuaPlus::LuaState script(LuaPlus::LuaState::LIB_NONE);
    LuaPlus::LuaObject settings;
    settings.AssignNewTable(&script, 0, 0);
    launch->mScenarioInfo = moho::SCR_ToString(settings);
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

  class WatchedReplay : public ::testing::Test
  {
  protected:
    void TearDown() override
    {
      moho::REPLAY_StartNext(nullptr);
    }
  };

  TEST_F(
    WatchedReplay,
    OneThatNeverLoadedLeavesNothing
  )
  {
    const moho::SReplayView view{.path = "C:/replays/old.SCFAReplay", .beats = 900};
    moho::REPLAY_StartNext(&view); // the session before it ends
    EXPECT_EQ(moho::REPLAY_TotalTicks(), 900);
    EXPECT_TRUE(moho::gRuleKeepScriptBlueprints);

    moho::REPLAY_StartNext(nullptr); // its map is missing: back to the menu
    EXPECT_EQ(moho::REPLAY_TotalTicks(), 0);
    EXPECT_FALSE(moho::gRuleKeepScriptBlueprints);

    // A saved match starts at the beat of its save.
    moho::gSimBeatOrigin.store(500);
    const auto match = MakeLaunch(true);
    moho::REPLAY_PrepareSession(*match);
    EXPECT_EQ(moho::gSimBeatOrigin.load(), 500);
  }

  TEST_F(
    WatchedReplay,
    OneThatLoadsStartsAtItsFirstBeat
  )
  {
    const moho::SReplayView first{.path = "C:/replays/a.SCFAReplay", .beats = 900};
    const moho::SReplayView second{.path = "C:/replays/b.SCFAReplay", .beats = 40};
    moho::REPLAY_StartNext(&first);
    moho::REPLAY_StartNext(&second); // opened from the first one
    EXPECT_EQ(moho::REPLAY_TotalTicks(), 40);

    moho::gSimBeatOrigin.store(500);
    const auto replay = MakeLaunch();
    replay->mLaunchInfo->mMap = new moho::STIMap(64u, 64u);
    moho::REPLAY_PrepareSession(*replay);
    EXPECT_EQ(moho::gSimBeatOrigin.load(), 0);
    EXPECT_EQ(moho::REPLAY_TotalTicks(), 40);
  }

  TEST_F(
    WatchedReplay,
    OpeningOneChangesNothingYet
  )
  {
    const moho::SReplayView playing{.path = "C:/replays/a.SCFAReplay", .beats = 900};
    moho::REPLAY_StartNext(&playing);

    const std::string file = (std::filesystem::temp_directory_path() / "scfa_replay_launch_test.SCFAReplay").string();
    {
      scfa::FileStream stream(file.c_str(), scfa::Stream::ModeSend, 0u, 4096);
      moho::VCR_WriteReplayHeader(stream, *MakeLaunch());
      const char advance[] = {0, 7, 0, 33, 0, 0, 0}; // 33 beats
      stream.Write(advance, sizeof(advance));
      stream.VirtFlush();
    }
    fa::string why;
    const fa::auto_ptr<moho::SWldSessionInfo> launch = moho::REPLAY_SetupViewerSession(file.c_str(), &why);
    ASSERT_NE(launch.get(), nullptr) << why.c_str();
    ASSERT_TRUE(launch->mReplayView.has_value());
    EXPECT_EQ(launch->mReplayView->path, file);
    EXPECT_EQ(launch->mReplayView->beats, 33);
    EXPECT_EQ(moho::REPLAY_TotalTicks(), 900); // the one on the screen is still that one

    std::error_code ignored;
    std::filesystem::remove(file, ignored);
  }
} // namespace

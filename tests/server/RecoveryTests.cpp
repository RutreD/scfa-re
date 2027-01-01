// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include <chrono>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "scfa/core/streams/BinaryReader.h"
#include "scfa/core/streams/MemBufferStream.h"
#include "moho/net/CClientManagerImpl.h"
#include "moho/net/CMessage.h"
#include "moho/net/CMessageStream.h"
#include "moho/net/ECmdStreamOp.h"
#include "moho/net/IMessageReceiver.h"
#include "moho/misc/LaunchInfoBase.h"
#include "moho/misc/SessionStartup.h"
#include "moho/sim/WldSessionInfo.h"
#include "server/RecoveryFeed.h"
#include "remote/ServerClient.h"
#include "server/ServerRecovery.h"

namespace
{
  /**
   * A folder of its own under the system's temporary folder, removed at the end.
   */
  struct STempDir
  {
    std::filesystem::path path;

    explicit STempDir(
      const std::string& name
    )
      : path(std::filesystem::temp_directory_path() / ("scfa_recovery_" + name))
    {
      std::filesystem::remove_all(path);
      std::filesystem::create_directories(path);
    }

    ~STempDir()
    {
      std::error_code error;
      std::filesystem::remove_all(path, error);
    }
  };

  void WriteAt(
    const std::filesystem::path& file,
    const std::chrono::seconds age
  )
  {
    std::ofstream(file) << "save";
    std::filesystem::last_write_time(file, std::filesystem::file_time_type::clock::now() - age);
  }
} // namespace

// Issue #196: the autosaves come newest first, by when they were written; a save still being written and other files
// aren't saves.
TEST(
  ServerRecovery,
  AutosavesComeNewestFirst
)
{
  const STempDir dir("order");
  WriteAt(dir.path / "MP_b_server.scfamp", std::chrono::seconds(300));
  WriteAt(dir.path / "MP_a_server.scfamp", std::chrono::seconds(100));
  WriteAt(dir.path / "MP_c_server.scfamp", std::chrono::seconds(200));
  WriteAt(dir.path / "MP_d_server.scfamp.NEW", std::chrono::seconds(10));
  WriteAt(dir.path / "notes.txt", std::chrono::seconds(5));
  const auto saves = scfa::server::AutosavesNewestFirst(dir.path);
  ASSERT_EQ(saves.size(), 3u);
  EXPECT_EQ(saves[0].filename(), "MP_a_server.scfamp");
  EXPECT_EQ(saves[1].filename(), "MP_c_server.scfamp");
  EXPECT_EQ(saves[2].filename(), "MP_b_server.scfamp");
  EXPECT_TRUE(scfa::server::AutosavesNewestFirst(dir.path / "missing").empty());
}

/**
 * Only the newest kAutosavesKept stay; a save being written and other files are left alone.
 */
TEST(
  ServerRecovery,
  KeepsTheNewestAutosaves
)
{
  const STempDir dir("keep");
  for (int i = 0; i < 5; ++i) {
    WriteAt(dir.path / ("MP_" + std::to_string(i) + "_server.scfamp"), std::chrono::seconds(100 * (5 - i)));
  }
  WriteAt(dir.path / "MP_9_server.scfamp.NEW", std::chrono::seconds(1));
  scfa::server::KeepNewestAutosaves(dir.path, scfa::server::kAutosavesKept);
  const auto saves = scfa::server::AutosavesNewestFirst(dir.path);
  ASSERT_EQ(saves.size(), scfa::server::kAutosavesKept);
  EXPECT_EQ(saves[0].filename(), "MP_4_server.scfamp");
  EXPECT_EQ(saves[1].filename(), "MP_3_server.scfamp");
  EXPECT_TRUE(std::filesystem::exists(dir.path / "MP_9_server.scfamp.NEW"));
}

namespace
{
  /**
   * A command stream message as a replay holds it: type, 2 bytes of whole size, payload (moho/net/CMessage.h).
   */
  void Put(
    std::vector<std::uint8_t>& out,
    const std::uint8_t type,
    const std::vector<std::uint8_t>& payload
  )
  {
    const std::size_t size = 3u + payload.size();
    out.push_back(type);
    out.push_back(static_cast<std::uint8_t>(size & 0xFFu));
    out.push_back(static_cast<std::uint8_t>(size >> 8));
    out.insert(out.end(), payload.begin(), payload.end());
  }

  constexpr std::uint8_t kAdvance = 0;
  constexpr std::uint8_t kSetSource = 1;
  constexpr std::uint8_t kVerifyChecksum = 3;
  constexpr std::uint8_t kIssueCommand = 12;

  /**
   * One recorded beat: each player source with a command, the server's source (2) with a checksum.
   */
  void PutBeat(
    std::vector<std::uint8_t>& out,
    const std::uint8_t tag
  )
  {
    Put(out, kSetSource, {0});
    Put(out, kIssueCommand, {tag, 0});
    Put(out, kSetSource, {1});
    Put(out, kIssueCommand, {tag, 1});
    Put(out, kSetSource, {2});
    Put(out, kVerifyChecksum, std::vector<std::uint8_t>(20, tag));
    Put(out, kAdvance, {1, 0, 0, 0});
  }
} // namespace

// Issue #196: the game keeps its old replay up to the save's beat and plays the seats' ops
// after it; the server's own source (its checksums) is left out, and a beat the stop cut off
// isn't played.
TEST(
  ServerRecovery,
  FeedSplitsTheRecordingAfterTheSave
)
{
  std::vector<std::uint8_t> stream;
  for (std::uint8_t beat = 0; beat < 5; ++beat) {
    PutBeat(stream, beat);
  }
  const std::size_t beatBytes = stream.size() / 5u;
  // The stop cut the sixth beat: a command but no Advance.
  Put(stream, kSetSource, {0});
  Put(stream, kIssueCommand, {9, 0});

  const auto feed = scfa::server::CRecoveryFeed::Parse(stream.data(), stream.size(), 2, {0u, 1u});
  ASSERT_TRUE(feed) << feed.error();
  EXPECT_EQ((*feed)->ResumeOffset(), 2u * beatBytes);
  EXPECT_EQ((*feed)->BeatsToPlay(), 3);
  EXPECT_EQ((*feed)->OpCount(), 6u); // two players' commands in beats 3, 4 and 5; no checksums, not the cut beat
  EXPECT_TRUE((*feed)->CatchingUp());

  // From the start: everything the seats sent; past the end: refused.
  const auto whole = scfa::server::CRecoveryFeed::Parse(stream.data(), stream.size(), 0, {0u, 1u});
  ASSERT_TRUE(whole) << whole.error();
  EXPECT_EQ((*whole)->ResumeOffset(), 0u);
  EXPECT_EQ((*whole)->BeatsToPlay(), 5);
  EXPECT_EQ((*whole)->OpCount(), 10u);
  EXPECT_FALSE(scfa::server::CRecoveryFeed::Parse(stream.data(), stream.size(), 6, {0u, 1u}));
}

TEST(
  ServerRecovery,
  ReadsTheLobbysOptionsFromTheReplay
)
{
  auto launch = std::make_shared<moho::LaunchInfoNew>();
  const char scenario[] = {'S', '\0', 'O', 'p', 't', 's', '\0', 'x'}; // the Lua byte form has NULs inside
  launch->mGameMods.assign("mods", 4);
  launch->mScenarioInfo.assign(scenario, sizeof(scenario));
  launch->mCheatsEnabled = true;
  moho::SSTICommandSource source{};
  source.mIndex = 0;
  source.mName.assign("Player", 6);
  source.mTimeouts = -1;
  launch->mCommandSources.mSrcs.push_back(source);
  launch->mStrVec.push_back(fa::string("ARMY_1"));
  launch->mArmyLaunchInfo.resize(1, moho::ArmyLaunchInfo{});
  launch->mInitSeed = 1234;
  moho::SWldSessionInfo session{};
  session.mMapName.assign("/maps/test/test_scenario.lua", 28);
  session.mLaunchInfo = launch;
  scfa::MemBufferStream header{4096u};
  moho::VCR_WriteReplayHeader(header, session);
  const scfa::MemBuffer<const char> written = header.GetConstBuffer();
  const auto* const bytes = reinterpret_cast<const std::uint8_t*>(written.data());
  const std::size_t size = header.GetLength();

  const auto options = scfa::server::ReadRecordedOptions(bytes, size);
  ASSERT_TRUE(options) << options.error();
  EXPECT_EQ(options->scenarioInfo, std::string(scenario, sizeof(scenario)));
  EXPECT_TRUE(options->cheatsEnabled);

  EXPECT_FALSE(scfa::server::ReadRecordedOptions(bytes, 40u)); // cut inside the header
  const std::vector<std::uint8_t> other(size, 'x');
  EXPECT_FALSE(scfa::server::ReadRecordedOptions(other.data(), other.size()));
}

/**
 * A replay goes to FAF's replay server, which reads the header with fixed skips: after the build's NUL 3 bytes
 * ("\r\n" NUL), after the map's NUL 4 bytes ("\r\n\x1a" NUL), then the sim mods' length. With 3 bytes after
 * the map it read the length from the wrong place and saved nothing.
 */
TEST(
  ServerRecovery,
  TheReplayHeaderReadsAsFafsReplayServerReadsIt
)
{
  auto launch = std::make_shared<moho::LaunchInfoNew>();
  launch->mGameMods.assign("mods", 4);
  launch->mScenarioInfo.assign("scenario", 8);
  moho::SWldSessionInfo session{};
  session.mMapName.assign("/maps/test/test.scmap", 21);
  session.mLaunchInfo = launch;
  scfa::MemBufferStream header{4096u};
  moho::VCR_WriteReplayHeader(header, session);
  const scfa::MemBuffer<const char> written = header.GetConstBuffer();
  const std::string bytes(written.data(), header.GetLength());

  std::size_t at = bytes.find('\0') + 1; // the build
  at += 3;                               // "\r\n" NUL
  at = bytes.find('\0', at) + 1;         // "Replay v1.9\r\n" and the map
  ASSERT_LE(at + 4u + 4u + 4u, bytes.size());
  EXPECT_EQ(bytes.substr(at, 4), std::string("\r\n\x1a\0", 4));
  at += 4;
  std::int32_t modsBytes = 0;
  std::memcpy(&modsBytes, bytes.data() + at, sizeof(modsBytes));
  EXPECT_EQ(modsBytes, 4);
  EXPECT_EQ(bytes.substr(at + 4u, 4), "mods");
}

namespace
{
  constexpr std::uint8_t kTerminated = static_cast<std::uint8_t>(moho::ECmdStreamOp::CMDST_CommandSourceTerminated);
  constexpr std::uint8_t kPause = static_cast<std::uint8_t>(moho::ECmdStreamOp::CMDST_RequestPause);
  constexpr std::uint8_t kResume = static_cast<std::uint8_t>(moho::ECmdStreamOp::CMDST_Resume);
  constexpr std::uint8_t kEndGame = static_cast<std::uint8_t>(moho::ECmdStreamOp::CMDST_EndGame);
  constexpr std::uint8_t kAdvanceOp = static_cast<std::uint8_t>(moho::ECmdStreamOp::CMDST_Advance);

  /**
   * The op types the sim gets, in order, with the source named before each.
   */
  class COpsSeen final : public moho::IMessageReceiver
  {
  public:
    void ReceiveMessage(
      moho::CMessage* const message,
      moho::CMessageDispatcher*
    ) override
    {
      const std::uint8_t type = message->GetType().raw();
      if (type == static_cast<std::uint8_t>(moho::ECmdStreamOp::CMDST_SetCommandSource)) {
        moho::CMessageStream stream(*message, moho::CMessageStream::Access::kReadOnly);
        scfa::BinaryReader reader(&stream);
        std::uint8_t source = 0xFFu;
        reader.ReadExact(source);
        current = source;
        return;
      }
      ops.push_back({type, current});
    }

    std::vector<std::pair<std::uint8_t, int>> ops;
    int current = -1;
  };

  struct SRecoveringGame
  {
    explicit SRecoveringGame(
      scfa::server::CRecoveryFeed& feed
    )
      : manager(moho::CLIENT_CreateClientManager(3u, nullptr, 0, false))
    {
      manager->CreateLocalClient("Server", 0, 0, 2u);
      one = &scfa::remote::CServerClient::Create(*manager, "One", 1, 1, 0u);
      two = &scfa::remote::CServerClient::Create(*manager, "Two", 2, 2, 1u);
      manager->PushReceiver(0u, 0x32u, &seen);
      for (scfa::remote::CServerClient* seat : {one, two}) {
        seat->SetBeatHook([&feed](scfa::remote::CServerClient& beatSeat, const std::int32_t beat) {
          feed.Deliver(beatSeat, beat);
        });
      }
    }

    void Beat()
    {
      moho::CMessage advance(moho::ECmdStreamOp::CMDST_Advance);
      moho::CMessageStream stream(advance);
      const std::int32_t beats = 1;
      stream.Write(beats);
      manager->ProcessClients(advance);
      manager->DoBeat();
      int available = 0;
      manager->GetAvailableBeat(available);
      manager->UpdateStates(available);
    }

    COpsSeen seen;
    std::unique_ptr<moho::CClientManagerImpl> manager;
    scfa::remote::CServerClient* one = nullptr;
    scfa::remote::CServerClient* two = nullptr;
  };
} // namespace

// Issue #196: a player who left after the save leaves again in the game, and the
// catch-up still ends: an ejected seat queues no more beats, so it can't wait
// for the last recorded one.
TEST(
  ServerRecovery,
  ASeatEndedOnTheWayDoesntHoldTheCatchUp
)
{
  std::vector<std::uint8_t> stream;
  Put(stream, kSetSource, {0});
  Put(stream, kIssueCommand, {1, 0});
  Put(stream, kSetSource, {1});
  Put(stream, kTerminated, {});
  Put(stream, kAdvance, {1, 0, 0, 0});
  for (std::uint8_t beat = 2; beat <= 3; ++beat) {
    Put(stream, kSetSource, {0});
    Put(stream, kIssueCommand, {beat, 0});
    Put(stream, kAdvance, {1, 0, 0, 0});
  }
  auto feed = scfa::server::CRecoveryFeed::Parse(stream.data(), stream.size(), 0, {0u, 1u}, 2);
  ASSERT_TRUE(feed) << feed.error();
  SRecoveringGame game(**feed);
  for (int beat = 0; beat < 3 && (*feed)->CatchingUp(); ++beat) {
    game.Beat();
  }
  EXPECT_FALSE((*feed)->CatchingUp()) << (*feed)->Report();
  EXPECT_NE((*feed)->Report().find("1 seats ended as recorded"), std::string::npos) << (*feed)->Report();
}

/**
 * The server's own pauses are played again on their beats (a paused sim doesn't tick), under a seat's source; its
 * checksums are not. A recording that ends paused by the server says so, for the new server to resume.
 */
TEST(
  ServerRecovery,
  TheServersPausesArePlayedOnTheirBeats
)
{
  std::vector<std::uint8_t> stream;
  Put(stream, kSetSource, {2});
  Put(stream, kPause, {});
  Put(stream, kVerifyChecksum, std::vector<std::uint8_t>(20, 1));
  Put(stream, kAdvance, {1, 0, 0, 0});
  Put(stream, kSetSource, {2});
  Put(stream, kResume, {});
  Put(stream, kAdvance, {1, 0, 0, 0});
  Put(stream, kAdvance, {1, 0, 0, 0});
  auto feed = scfa::server::CRecoveryFeed::Parse(stream.data(), stream.size(), 0, {0u, 1u}, 2);
  ASSERT_TRUE(feed) << feed.error();
  EXPECT_EQ((*feed)->ServerOpCount(), 2u);
  EXPECT_FALSE((*feed)->EndsPausedByServer());
  SRecoveringGame game(**feed);
  for (int beat = 0; beat < 3; ++beat) {
    game.Beat();
  }
  EXPECT_FALSE((*feed)->CatchingUp());
  // What the sim got: the pause before the first beat, the resume before the second, from seat One's source.
  std::vector<std::pair<std::uint8_t, int>> pauses;
  int advances = 0;
  for (const auto& [type, source] : game.seen.ops) {
    if (type == kAdvanceOp) {
      ++advances;
    } else if (type == kPause || type == kResume) {
      pauses.emplace_back(type, advances * 10 + source);
    } else if (type == kVerifyChecksum) {
      ADD_FAILURE() << "a recorded checksum reached the sim";
    }
  }
  ASSERT_EQ(pauses.size(), 2u);
  EXPECT_EQ(pauses[0], std::make_pair(kPause, 0));   // beat 0, source 0
  EXPECT_EQ(pauses[1], std::make_pair(kResume, 10)); // beat 1, source 0

  std::vector<std::uint8_t> paused;
  Put(paused, kSetSource, {2});
  Put(paused, kPause, {});
  Put(paused, kAdvance, {1, 0, 0, 0});
  const auto endsPaused = scfa::server::CRecoveryFeed::Parse(paused.data(), paused.size(), 0, {0u, 1u}, 2);
  ASSERT_TRUE(endsPaused) << endsPaused.error();
  EXPECT_TRUE((*endsPaused)->EndsPausedByServer());
  // Without the server's source given, its ops are left out as before.
  const auto noServer = scfa::server::CRecoveryFeed::Parse(paused.data(), paused.size(), 0, {0u, 1u});
  ASSERT_TRUE(noServer) << noServer.error();
  EXPECT_EQ((*noServer)->ServerOpCount(), 0u);
}

TEST(
  ServerRecovery,
  AnEndedGameIsntRecovered
)
{
  std::vector<std::uint8_t> stream;
  PutBeat(stream, 1);
  Put(stream, kSetSource, {2});
  Put(stream, kEndGame, {});
  Put(stream, kAdvance, {1, 0, 0, 0});
  const auto feed = scfa::server::CRecoveryFeed::Parse(stream.data(), stream.size(), 0, {0u, 1u}, 2);
  ASSERT_FALSE(feed);
  EXPECT_NE(feed.error().find("had ended"), std::string::npos) << feed.error();
}

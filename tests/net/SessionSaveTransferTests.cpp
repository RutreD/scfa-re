// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// A multiplayer save passed over the lobby link to a player who hasn't got it (moho/net/SessionSave.cpp, issue #576):
// a host and a player in one process, their lobby messages carried through a queue. The player asks for windows of
// pieces, the host sends them, and the player keeps only a file that unpacks as a multiplayer save.

#include "moho/misc/StartupHelpers.h"
#include "moho/net/RejoinKey.h"
#include "moho/net/SessionSave.h"
#include "platform/PlatformDefines.h"
#include "scfa/core/diagnostics/BuildInfo.h"

#include <gtest/gtest.h>

#include <array>
#include <algorithm>
#include <limits>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

using namespace moho;

namespace
{
  constexpr std::int32_t kHost = 1;
  constexpr std::int32_t kPlayer = 2;
  constexpr const char* kId = "00112233445566778899aabbccddeeff";

  struct SMessage
  {
    std::int32_t to;
    std::vector<char> bytes;
  };

  std::deque<SMessage> sQueue;
  std::string sFolder;
  std::size_t sChunks = 0;
  std::size_t sMostInFlight = 0;

  bool QueueSend(
    const std::int32_t uid,
    const char* const payload,
    const std::size_t size
  )
  {
    sQueue.push_back({uid, std::vector<char>(payload, payload + size)});
    if (size > 0u && static_cast<std::uint8_t>(payload[0]) == kLobbySaveChunk) {
      ++sChunks;
    }
    std::size_t inFlight = 0;
    for (const SMessage& message : sQueue) {
      inFlight += !message.bytes.empty() && static_cast<std::uint8_t>(message.bytes[0]) == kLobbySaveChunk ? 1u : 0u;
    }
    sMostInFlight = std::max(sMostInFlight, inFlight);
    return true;
  }

  std::string Folder()
  {
    return sFolder;
  }

  std::size_t sUnsent = 0;

  std::size_t Unsent(
    std::int32_t
  )
  {
    return sUnsent;
  }

  /**
   * A multiplayer save's header for kId, of this build, then bytes that aren't a game.
   */
  std::vector<char> SaveFile(
    const std::int64_t unixTime,
    const std::int32_t army = 0,
    const std::int32_t source = 0
  )
  {
    std::vector<char> info;
    std::vector<char>* to = &info;
    auto raw = [&](const void* p, const std::size_t n) {
      const char* c = static_cast<const char*>(p);
      to->insert(to->end(), c, c + n);
    };
    auto u32 = [&](const std::uint32_t v) {
      raw(&v, sizeof(v));
    };
    auto str = [&](const std::string& s) {
      u32(static_cast<std::uint32_t>(s.size()));
      raw(s.data(), s.size());
    };
    const std::uint8_t id[16] = {
      0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88, 0x99, 0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff
    };
    raw(id, sizeof(id));
    u32(30);  // dispatch beat
    u32(30);  // sim beat
    u32(300); // tick
    const std::uint8_t checksum[16] = {};
    raw(checksum, sizeof(checksum));
    u32(0); // checksum beat
    str(std::string(scfa::diag::BuildCommitShort()) + "/" + std::to_string(sizeof(void*) * 8u));
    raw(&unixTime, sizeof(unixTime));
    str("SCMP_009");
    str("SCMP_009");
    str("Host");
    u32(1); // players
    str("Host");
    u32(1); // owner
    raw(&army, sizeof(army));
    raw(&source, sizeof(source));
    const std::uint8_t connected = 1;
    raw(&connected, sizeof(connected));

    std::vector<char> file;
    to = &file;
    raw("SCFAMPS1", 8);
    u32(1);
    u32(static_cast<std::uint32_t>(info.size()));
    raw(info.data(), info.size());
    file.resize(file.size() + 1300000u, 'x');
    return file;
  }

  /**
   * Delivers queued messages until none is left; each side sees its own save folder.
   */
  void Pump(
    const std::string& hostFolder,
    const std::string& playerFolder
  )
  {
    for (int guard = 0; !sQueue.empty() && guard < 100000; ++guard) {
      SMessage message = std::move(sQueue.front());
      sQueue.pop_front();
      sFolder = message.to == kHost ? hostFolder : playerFolder;
      SESSIONSAVE_LobbyReceive(message.to == kHost ? kPlayer : kHost, message.bytes.data(), message.bytes.size());
    }
  }

  /**
   * Letters that no single code page of Windows has: a profile folder can have any of them.
   */
  const std::filesystem::path kLetters(u8"J\u00fcrgen \u0410\u043b\u0435\u043a\u0441\u0435\u0439 \u6226\u7565");

  class SessionSaveTransfer : public ::testing::Test
  {
  protected:
    void SetUp() override
    {
      const auto root = std::filesystem::temp_directory_path() /
        ("scfa_mpsave_transfer_" + std::to_string(::testing::UnitTest::GetInstance()->random_seed()) + "_" +
         ::testing::UnitTest::GetInstance()->current_test_info()->name());
      std::filesystem::remove_all(root);
      std::filesystem::create_directories(root / kLetters / "host");
      std::filesystem::create_directories(root / kLetters / "player");
      mHost = DISK_PathText(root / kLetters / "host");
      mPlayer = DISK_PathText(root / kLetters / "player");
      mRoot = root;
      sQueue.clear();
      sChunks = 0;
      sMostInFlight = 0;
      gSessionSaveLobbySend = &QueueSend;
      gSessionSaveFolder = &Folder;
      gSessionSaveLobbyUnsent = &Unsent;
      sUnsent = 0;
      SESSIONSAVE_LobbyClosed();
    }

    void TearDown() override
    {
      SESSIONSAVE_LobbyClosed();
      gSessionSaveLobbySend = nullptr;
      gSessionSaveFolder = nullptr;
      gSessionSaveLobbyUnsent = nullptr;
      std::error_code ignored;
      std::filesystem::remove_all(mRoot, ignored);
    }

    [[nodiscard]] std::string HostPath() const
    {
      return DISK_PathText(DISK_PathFromText(mHost.c_str()) / "MP_test.scfamp");
    }

    void WriteHost(
      const std::vector<char>& file
    ) const
    {
      std::ofstream out(DISK_PathFromText(HostPath().c_str()), std::ios::binary);
      out.write(file.data(), static_cast<std::streamsize>(file.size()));
    }

    /**
     * What lobby player `uid` asks the host for: a window of the save from `offset`.
     */
    static void Want(
      const std::int32_t uid,
      const std::uint64_t offset
    )
    {
      std::vector<char> want{static_cast<char>(kLobbySaveWant)};
      for (int i = 0; i < 16; ++i) {
        want.push_back(static_cast<char>(i * 0x11));
      }
      const char* const at = reinterpret_cast<const char*>(&offset);
      want.insert(want.end(), at, at + sizeof(offset));
      SESSIONSAVE_LobbyReceive(uid, want.data(), want.size());
    }

    std::filesystem::path mRoot;
    std::string mHost;
    std::string mPlayer;
  };
} // namespace

TEST_F(
  SessionSaveTransfer,
  AHostWithoutTheSaveSaysSo
)
{
  sFolder = mPlayer;
  std::string why;
  ASSERT_TRUE(SESSIONSAVE_StartFetch(kHost, kId, why)) << why;
  EXPECT_EQ(SESSIONSAVE_FetchState().phase, "fetching");
  Pump(mHost, mPlayer);
  const SSaveFetchState state = SESSIONSAVE_FetchState();
  EXPECT_EQ(state.phase, "failed");
  EXPECT_NE(state.text.find("hasn't got it"), std::string::npos) << state.text;
  EXPECT_EQ(sChunks, 0u);
}

TEST_F(
  SessionSaveTransfer,
  ABadIdIsRefusedBeforeAnythingIsSent
)
{
  std::string why;
  EXPECT_FALSE(SESSIONSAVE_StartFetch(kHost, "not an id", why));
  EXPECT_FALSE(why.empty());
  EXPECT_TRUE(sQueue.empty());
}

TEST_F(
  SessionSaveTransfer,
  NoLobbyNoFetch
)
{
  gSessionSaveLobbySend = nullptr;
  std::string why;
  EXPECT_FALSE(SESSIONSAVE_StartFetch(kHost, kId, why));
  EXPECT_FALSE(why.empty());
}

TEST_F(
  SessionSaveTransfer,
  PiecesComeInWindowsAndADamagedFileIsNotKept
)
{
  // The host's file: a multiplayer save header that names the save, then bytes that don't unpack. SESSIONSAVE_ReadInfo
  // reads only the header, so the host sends it; the player has to refuse it after the last piece. Far more than one
  // window of pieces, so the player has to ask again.
  const std::vector<char> file = SaveFile(1);
  WriteHost(file);
  SMultiplayerSaveInfo read;
  ASSERT_TRUE(SESSIONSAVE_ReadInfo(HostPath(), read));

  std::string why;
  ASSERT_TRUE(SESSIONSAVE_Arm(HostPath(), {}, why)) << why;
  sFolder = mPlayer;
  ASSERT_TRUE(SESSIONSAVE_StartFetch(kHost, kId, why)) << why;
  Pump(mHost, mPlayer);

  const SSaveFetchState state = SESSIONSAVE_FetchState();
  EXPECT_EQ(state.total, file.size());
  EXPECT_EQ(state.phase, "failed");
  EXPECT_NE(state.text.find("damaged"), std::string::npos) << state.text;
  // 60,000-byte pieces, at most 8 on the way at once.
  EXPECT_EQ(sChunks, (file.size() + 59999u) / 60000u);
  EXPECT_LE(sMostInFlight, 8u);
  EXPECT_GT(sChunks, 8u);
  // Nothing was kept: the player's folder has no save, not even a half-written one.
  std::size_t kept = 0;
  for (const auto& entry : std::filesystem::directory_iterator(DISK_PathFromText(mPlayer.c_str()))) {
    (void)entry;
    ++kept;
  }
  EXPECT_EQ(kept, 0u);
}

TEST_F(
  SessionSaveTransfer,
  OnlyTheSaveBeingRestoredIsGivenOut
)
{
  WriteHost(SaveFile(1));
  std::string why;
  ASSERT_TRUE(SESSIONSAVE_Arm(HostPath(), {}, why)) << why;
  sFolder = mHost;
  const std::array<std::uint8_t, 16> other{0x42};
  std::vector<char> want{static_cast<char>(kLobbySaveWant)};
  want.insert(want.end(), other.begin(), other.end());
  want.resize(want.size() + sizeof(std::uint64_t), 0);
  SESSIONSAVE_LobbyReceive(kPlayer, want.data(), want.size());
  EXPECT_EQ(sChunks, 0u);
  ASSERT_EQ(sQueue.size(), 1u);
  EXPECT_EQ(static_cast<std::uint8_t>(sQueue.front().bytes[0]), kLobbySaveNone);
}

TEST_F(
  SessionSaveTransfer,
  APlayerWhoTakesNothingGetsNoMore
)
{
  WriteHost(SaveFile(1));
  std::string why;
  ASSERT_TRUE(SESSIONSAVE_Arm(HostPath(), {}, why)) << why;
  sFolder = mHost;
  Want(kPlayer, 0u);
  EXPECT_EQ(sChunks, 8u);
  // Their link still holds more than two windows: whatever they ask, nothing is added.
  sUnsent = 2'000'000u;
  for (int i = 0; i < 1000; ++i) {
    Want(kPlayer, 0u);
  }
  EXPECT_EQ(sChunks, 8u);
  sUnsent = 0u;
  Want(kPlayer, 480000u);
  EXPECT_EQ(sChunks, 16u);
}

TEST_F(
  SessionSaveTransfer,
  ADateNoCalendarHasDoesNotEndTheGame
)
{
  for (const std::int64_t when :
       {std::int64_t{-1},
        std::numeric_limits<std::int64_t>::min(),
        std::numeric_limits<std::int64_t>::max(),
        std::int64_t{32535244800},
        std::int64_t{1} << 40}) {
    WriteHost(SaveFile(when));
    std::string why;
    ASSERT_TRUE(SESSIONSAVE_Arm(HostPath(), {}, why)) << why;
    SESSIONSAVE_LobbyClosed(); // the host's copy of the file is another one now
    sFolder = mPlayer;
    ASSERT_TRUE(SESSIONSAVE_StartFetch(kHost, kId, why)) << why;
    Pump(mHost, mPlayer);
    EXPECT_NE(SESSIONSAVE_FetchState().text.find("damaged"), std::string::npos) << when;
  }
}

TEST_F(
  SessionSaveTransfer,
  AnArmyOrSourceOutOfRangeIsNoSave
)
{
  SMultiplayerSaveInfo info;
  WriteHost(SaveFile(1, -1, -1));
  EXPECT_TRUE(SESSIONSAVE_ReadInfo(HostPath(), info));
  for (const std::int32_t bad : {-2, 255, 1000000, std::numeric_limits<std::int32_t>::min()}) {
    WriteHost(SaveFile(1, bad, 0));
    EXPECT_FALSE(SESSIONSAVE_ReadInfo(HostPath(), info)) << bad;
    WriteHost(SaveFile(1, 0, bad));
    EXPECT_FALSE(SESSIONSAVE_ReadInfo(HostPath(), info)) << bad;
  }
}

/**
 * What a player's own game makes of the asking player's "everyone agreed" (SESSIONSAVE_CheckCommit). Players 0 to 3;
 * 0 asks, 1 is this game, 3 dropped out unless a test says otherwise.
 */
namespace
{
  SSaveCommitView Rehost()
  {
    SSaveCommitView view;
    view.local = 1;
    view.initiator = 0;
    view.voters = {0, 1, 2};
    view.answers = {1, 1, 1, -1};
    view.active = {0, 1, 2};
    view.rehost = true;
    view.dropped = {3};
    view.lost = {3};
    return view;
  }
} // namespace

TEST(
  SessionSaveCommit,
  EveryoneAgreedAndTheDroppedPlayerIsGone
)
{
  EXPECT_EQ(SESSIONSAVE_CheckCommit(Rehost()), ESaveCommitCheck::Go);
  SSaveCommitView save = Rehost();
  save.rehost = false;
  save.dropped = {};
  save.lost = {};
  EXPECT_EQ(SESSIONSAVE_CheckCommit(save), ESaveCommitCheck::Go);
}

TEST(
  SessionSaveCommit,
  APlayerStillInTheGameIsNotThrownOut
)
{
  // Named as dropped, but this game hears from them.
  SSaveCommitView view = Rehost();
  view.active = {0, 1, 2, 3};
  view.lost = {};
  EXPECT_NE(SESSIONSAVE_CheckCommit(view), ESaveCommitCheck::Go);
  // The same with a second player who really is gone.
  view.dropped = {2, 3};
  view.voters = {0, 1};
  view.lost = {3};
  EXPECT_NE(SESSIONSAVE_CheckCommit(view), ESaveCommitCheck::Go);
  // This player, by name, or nobody at all.
  view = Rehost();
  view.dropped = {1};
  EXPECT_EQ(SESSIONSAVE_CheckCommit(view), ESaveCommitCheck::Refuse);
  view.dropped = {};
  EXPECT_EQ(SESSIONSAVE_CheckCommit(view), ESaveCommitCheck::Refuse);
}

TEST(
  SessionSaveCommit,
  TheAskersWordIsNoAnswer
)
{
  // This player hasn't answered, or said no: the asking player can't have everyone's yes.
  SSaveCommitView view = Rehost();
  view.answers[1] = -1;
  EXPECT_EQ(SESSIONSAVE_CheckCommit(view), ESaveCommitCheck::Refuse);
  view.answers[1] = 0;
  EXPECT_EQ(SESSIONSAVE_CheckCommit(view), ESaveCommitCheck::Refuse);
  // Left out of the voters, so never asked.
  view = Rehost();
  view.voters = {0, 2};
  view.answers[1] = -1;
  EXPECT_EQ(SESSIONSAVE_CheckCommit(view), ESaveCommitCheck::Refuse);
  // Another player's answer isn't here yet, or they were left out: wait for it.
  view = Rehost();
  view.answers[2] = -1;
  EXPECT_EQ(SESSIONSAVE_CheckCommit(view), ESaveCommitCheck::Wait);
  view = Rehost();
  view.voters = {0, 1};
  EXPECT_EQ(SESSIONSAVE_CheckCommit(view), ESaveCommitCheck::Wait);
  view.voters = {0, 1, 2, 200};
  EXPECT_EQ(SESSIONSAVE_CheckCommit(view), ESaveCommitCheck::Wait);
  // Another player said no.
  view = Rehost();
  view.answers[2] = 0;
  EXPECT_EQ(SESSIONSAVE_CheckCommit(view), ESaveCommitCheck::Refuse);
}

/**
 * A restore's lobby numbers command sources by slot; the restore puts them back in the saved numbering by name
 * (SESSIONSAVE_SavedSourceNumbers, issue #580).
 */
namespace
{
  std::vector<SMultiplayerSavePlayer> FourSaved(
    const bool bConnected
  )
  {
    std::vector<SMultiplayerSavePlayer> players(4);
    const char* const names[] = {"A", "B", "C", "D"};
    for (int index = 0; index < 4; ++index) {
      players[static_cast<std::size_t>(index)].name = names[index];
      players[static_cast<std::size_t>(index)].army = index;
      players[static_cast<std::size_t>(index)].sourceIndex = index;
    }
    players[1].connected = bConnected;
    return players;
  }
} // namespace

TEST(
  SessionSaveSourceNumbers,
  EveryoneBackKeepsTheLobbyNumbers
)
{
  std::vector<std::uint32_t> empty;
  const auto toSaved = SESSIONSAVE_SavedSourceNumbers(FourSaved(true), {"A", "B", "C", "D"}, {}, empty);
  EXPECT_EQ(toSaved, (std::vector<std::uint32_t>{0, 1, 2, 3}));
  EXPECT_TRUE(empty.empty());
}

TEST(
  SessionSaveSourceNumbers,
  ADroppedSeatLeftEmptyKeepsItsNumberForNobody
)
{
  // B dropped before the save and nobody took the seat: the lobby has three sources, C and D would move down a number.
  std::vector<std::uint32_t> empty;
  const auto toSaved = SESSIONSAVE_SavedSourceNumbers(FourSaved(false), {"A", "C", "D"}, {}, empty);
  EXPECT_EQ(toSaved, (std::vector<std::uint32_t>{0, 2, 3}));
  EXPECT_EQ(empty, (std::vector<std::uint32_t>{1}));
}

TEST(
  SessionSaveSourceNumbers,
  SomeoneElseInADroppedSeatGetsItsNumber
)
{
  std::vector<std::uint32_t> empty;
  const auto toSaved = SESSIONSAVE_SavedSourceNumbers(FourSaved(false), {"A", "E", "C", "D"}, {{"B", "E"}}, empty);
  EXPECT_EQ(toSaved, (std::vector<std::uint32_t>{0, 1, 2, 3}));
  EXPECT_TRUE(empty.empty());
}

TEST(
  SessionSaveSourceNumbers,
  APlayerConnectedAtTheSaveMustBeThere
)
{
  std::vector<std::uint32_t> empty;
  EXPECT_THROW((void)SESSIONSAVE_SavedSourceNumbers(FourSaved(true), {"A", "C", "D"}, {}, empty), std::runtime_error);
}

TEST(
  SessionSaveSourceNumbers,
  SlotOrderDoesNotMatterAndNewObserversComeLast
)
{
  std::vector<std::uint32_t> empty;
  const auto toSaved = SESSIONSAVE_SavedSourceNumbers(FourSaved(true), {"C", "A", "Watcher", "D", "B"}, {}, empty);
  EXPECT_EQ(toSaved, (std::vector<std::uint32_t>{2, 0, 4, 3, 1}));
  EXPECT_TRUE(empty.empty());
}

TEST(
  SessionSaveSourceNumbers,
  ASavedNumberOutOfRangeOrTakenTwiceIsRefused
)
{
  std::vector<std::uint32_t> empty;
  auto players = FourSaved(true);
  players[3].sourceIndex = 1000000;
  EXPECT_THROW((void)SESSIONSAVE_SavedSourceNumbers(players, {"A", "B", "C", "D"}, {}, empty), std::runtime_error);
  players[3].sourceIndex = 1;
  EXPECT_THROW((void)SESSIONSAVE_SavedSourceNumbers(players, {"A", "B", "C", "D"}, {}, empty), std::runtime_error);
}

/**
 * The key of a seat lies in the folder for temporary files, below the player's profile folder.
 */
TEST_F(
  SessionSaveTransfer,
  TheKeyOfASeatIsFoundAgainInSuchAFolder
)
{
  const std::filesystem::path folder = mRoot / kLetters;
#if SCFA_PLATFORM_WINDOWS
  const wchar_t* const set = _wgetenv(L"TMP");
  const std::wstring before = set != nullptr ? set : L"";
  ASSERT_EQ(_wputenv_s(L"TMP", folder.c_str()), 0);
#else
  const char* const set = std::getenv("TMPDIR");
  const std::string before = set != nullptr ? set : "";
  ASSERT_EQ(setenv("TMPDIR", folder.c_str(), 1), 0);
#endif
  const bool made = REJOIN_CreateKey();
  const SRejoinPublicKey first = REJOIN_PublicKey();
  const bool found = REJOIN_LoadKey();
#if SCFA_PLATFORM_WINDOWS
  (void)_wputenv_s(L"TMP", before.c_str());
#else
  (void)(set != nullptr ? setenv("TMPDIR", before.c_str(), 1) : unsetenv("TMPDIR"));
#endif
  EXPECT_TRUE(made);
  EXPECT_TRUE(found);
  EXPECT_EQ(REJOIN_PublicKey(), first);
  EXPECT_TRUE(std::filesystem::exists(folder / "scfa_rejoin_seat.key"));
}

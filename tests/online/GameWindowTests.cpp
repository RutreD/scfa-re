// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later

// A game whose window crashed (net_KeepSimulating): how its simulating program starts a new window
// (src/headless/GameWindow.h) and with which arguments (scfa::online::WindowStartText).

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#include "headless/GameWindow.h"
#include "headless/LiveOptions.h"
#include "online/SimulatingProgram.h"
#include "platform/PlatformDefines.h"
#include "platform/Process.h"
#include "platform/ProgramWatch.h"
#include "update/Utf8Path.h"

namespace
{
  using scfa::headless::CGameWindow;
  using platform::process::WatchedProgram;
  using scfa::headless::CWindowRestarts;
  using scfa::online::WindowSeat;
  using scfa::online::WindowStartText;
  using Words = std::vector<std::string>;

  const WindowSeat kSeat{"127.0.0.1:27350", "secret", 4242, ""};
  const Words kSeatWords{"/connectserver", "127.0.0.1:27350", "/servertoken", "secret", "/serveruid", "4242"};

  /**
   * The new window's words after a crash of one started with `current`: without the program and the seat.
   */
  Words Kept(
    const Words& current
  )
  {
    Words words = CGameWindow::Words(WindowStartText("game.exe", current, kSeat));
    EXPECT_EQ(words.front(), "game.exe");
    EXPECT_GE(words.size(), kSeatWords.size() + 1);
    const auto seat = words.end() - static_cast<std::ptrdiff_t>(kSeatWords.size());
    EXPECT_TRUE(std::equal(seat, words.end(), kSeatWords.begin()));
    return Words(words.begin() + 1, seat);
  }
} // namespace

TEST(
  GameWindow,
  ANewWindowKeepsWhatItsSessionDidNotBegin
)
{
  const Words own{"/init", "init_faf.lua", "/windowed", "1920", "1080", "/nosound", "/d3d12"};
  EXPECT_EQ(Kept(own), own);
}

TEST(
  GameWindow,
  ANewWindowDropsTheOldOnesSessionWithItsValues
)
{
  EXPECT_EQ(
    Kept({"/simulate",  "m.lua",       "/simulatelisten",
          "[::]:1",     "/windowed",   "1920",
          "1080",       "/HostGame",   "udp",
          "6112",       "me",          "my game",
          "SCMP_009",   "/gpgnet",     "127.0.0.1:7237",
          "/ownserver", "scmp_009",    "1",
          "/nosound",   "/savereplay", "gpgnet://x/1/me.SCFAreplay"}),
    (Words{"/windowed", "1920", "1080", "/nosound"})
  );
}

TEST(
  GameWindow,
  ANewWindowLeavesTheCrashedOnesLogAlone
)
{
  const Words kept = Kept({"/log", "game.log", "/nosound"});
  EXPECT_EQ(kept, (Words{"/log", "game.window.log", "/nosound"}));
  // A third window's log is the second's again: only the one that is not a new window's is kept.
  EXPECT_EQ(Kept({"/log", "a b/game"}).back(), moho::PathToUtf8(moho::PathFromUtf8("a b/game.window")));
}

TEST(
  GameWindow,
  ANewWindowKnowsTheSecondSimulatingPc
)
{
  WindowSeat seat = kSeat;
  seat.fallback = "192.0.2.9:27350";
  const Words words = CGameWindow::Words(WindowStartText("game.exe", {}, seat));
  ASSERT_GE(words.size(), 2u);
  EXPECT_EQ(words[words.size() - 2], "/fallbackserver");
  EXPECT_EQ(words.back(), seat.fallback);
}

TEST(
  GameWindow,
  ANewWindowGetsTheFilesTheGameIsOnByNow
)
{
  using scfa::online::WithInitFile;
  EXPECT_EQ(WithInitFile({"/Init", "faf.lua", "/nosound"}, "nomads.lua"), (Words{"/nosound", "/init", "nomads.lua"}));
  EXPECT_EQ(WithInitFile({"/nosound"}, "faf.lua"), (Words{"/nosound", "/init", "faf.lua"}));
  EXPECT_EQ(WithInitFile({"/init"}, "faf.lua"), (Words{"/init", "faf.lua"}));
}

TEST(
  GameWindow,
  TheStartFileSaysWhoseWindowItIs
)
{
  const std::filesystem::path file = std::filesystem::temp_directory_path() / "scfa_window_seat_test.txt";
  const auto seatOf = [&file](const std::string& text) {
    std::ofstream(file, std::ios::binary | std::ios::trunc) << text;
    return CGameWindow::SeatOf(moho::PathToUtf8(file));
  };
  EXPECT_EQ(seatOf(WindowStartText("game.exe", {"/nosound"}, kSeat)), kSeat.uid);
  EXPECT_EQ(seatOf("game.exe\n/nosound"), 0);
  EXPECT_EQ(seatOf("game.exe\n/serveruid"), 0);
  std::filesystem::remove(file);
  EXPECT_EQ(CGameWindow::SeatOf(moho::PathToUtf8(file)), 0);
}

TEST(
  GameWindow,
  AWindowThatFailsAtOnceIsNotStartedForEver
)
{
  CWindowRestarts restarts;
  EXPECT_TRUE(restarts.Again(900.0));
  EXPECT_TRUE(restarts.Again(5.0));
  EXPECT_TRUE(restarts.Again(5.0));
  EXPECT_FALSE(restarts.Again(5.0));

  CWindowRestarts longLived;
  for (int i = 0; i < 20; ++i) { // each of them played for a while
    EXPECT_TRUE(longLived.Again(CWindowRestarts::kQuickSeconds));
  }
}

TEST(
  GameWindow,
  OnlyACrashBringsANewWindow
)
{
  using scfa::headless::WindowCrashed;
  // 0xCFFFFFFF: a frozen window that its player closed when Windows asked.
  for (const std::uint32_t crash :
       {0xC0000005u, 0xC00000FDu, 0xC0000374u, 0xC0000409u, 0xE06D7363u, 0x80000003u, 0x887A0005u, 0xCFFFFFFFu, 3u}) {
    EXPECT_TRUE(WindowCrashed(crash)) << std::hex << crash;
  }
  // Closed, ended by the launcher or the task manager, by Ctrl+C, by a debugger, with the sign-out.
  for (const std::uint32_t end : {0u, 1u, 0xC000013Au, 0x40010004u, 0xC000026Bu}) {
    EXPECT_FALSE(WindowCrashed(end)) << std::hex << end;
  }
}

TEST(
  GameWindow,
  TheLastNewWindowShowsItsCrashWhileNoOtherWouldCome
)
{
  CWindowRestarts restarts;
  EXPECT_TRUE(restarts.Again(5.0));
  EXPECT_EQ(restarts.NextMustLive(), 0.0); // whenever that one crashes, another comes
  EXPECT_TRUE(restarts.Again(5.0));
  EXPECT_EQ(restarts.NextMustLive(), CWindowRestarts::kQuickSeconds);
  EXPECT_TRUE(restarts.Again(CWindowRestarts::kQuickSeconds));
  EXPECT_EQ(restarts.NextMustLive(), 0.0);
}

TEST(
  GameWindow,
  TheSimulatingProgramIsToldTheWindow
)
{
  scfa::online::SimulatingProgramSpec spec;
  spec.uid = 4242;
  spec.listen = "[::]:27350";
  spec.window = 1234;
  spec.windowStartFile = "out/window.txt";
  scfa::headless::SLiveOptions live;
  bool bad = false;
  const auto read =
    scfa::headless::ReadLiveOptions(scfa::headless::ReadArgsFrom(scfa::online::SimulatingProgramArgs(spec)), live, bad);
  ASSERT_TRUE(read.has_value()) << read.error();
  EXPECT_FALSE(bad);
  EXPECT_EQ(live.window, 1234);
  EXPECT_EQ(live.windowStart, spec.windowStartFile);

  spec.window = 0;
  spec.windowStartFile.clear();
  live = {};
  ASSERT_TRUE(
    scfa::headless::ReadLiveOptions(scfa::headless::ReadArgsFrom(scfa::online::SimulatingProgramArgs(spec)), live, bad)
      .has_value()
  );
  EXPECT_EQ(live.window, 0);
}

#if SCFA_PLATFORM_WINDOWS
namespace
{
  constexpr int kAborted = 3; // what abort() ends a program with

  class GameWindowRuns : public ::testing::Test
  {
  protected:
    void SetUp() override
    {
      const char* const shell = std::getenv("ComSpec");
      ASSERT_NE(shell, nullptr);
      mShell = shell;
      mFolder = std::filesystem::temp_directory_path() /
        ("scfa_window_" + std::to_string(platform::process::CurrentProcessId()));
      std::filesystem::create_directories(mFolder);
    }

    void TearDown() override
    {
      std::error_code ignored;
      std::filesystem::remove_all(mFolder, ignored);
    }

    /**
     * A window that ends with `code` once the file "gate" exists, so that it can be watched before it ends.
     */
    std::unique_ptr<platform::process::Child> Window(
      const int code
    )
    {
      const std::string script = moho::PathToUtf8(mFolder / "window.cmd");
      std::ofstream(mFolder / "window.cmd")
        << "@echo off\r\n:again\r\nif not exist gate goto again\r\nexit " << code << "\r\n";
      auto child = platform::process::Child::Spawn(
        mShell, {"/c", script}, moho::PathToUtf8(mFolder), moho::PathToUtf8(mFolder / "out.txt"), true
      );
      EXPECT_TRUE(child.has_value()) << child.error();
      return child ? std::move(*child) : nullptr;
    }

    void EndWindow()
    {
      std::ofstream(mFolder / "gate") << "x";
    }

    /**
     * How to start a window that ends with `code` at once.
     */
    std::string StartFile(
      const int code
    )
    {
      const std::filesystem::path file = mFolder / "start.txt";
      std::ofstream(file, std::ios::binary) << mShell << "\n/c\nexit\n" << code;
      return moho::PathToUtf8(file);
    }

    /**
     * The next thing that happens to the window.
     */
    static CGameWindow::SNews Next(
      CGameWindow& window,
      const std::string& cantGoOn = {}
    )
    {
      const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(20);
      while (std::chrono::steady_clock::now() < until) {
        if (CGameWindow::SNews news = window.Look(cantGoOn); news.what != CGameWindow::ENews::None) {
          return news;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
      }
      return {};
    }

    std::string mShell;
    std::filesystem::path mFolder;
  };
} // namespace

TEST_F(
  GameWindowRuns,
  ACrashedWindowGetsANewOneAndAClosedOneEndsTheGame
)
{
  const auto first = Window(kAborted);
  ASSERT_NE(first, nullptr);
  CGameWindow window(static_cast<unsigned long>(first->Id()), StartFile(0));
  EXPECT_EQ(window.Look().what, CGameWindow::ENews::None);
  EndWindow();
  const CGameWindow::SNews crashed = Next(window);
  EXPECT_EQ(crashed.what, CGameWindow::ENews::Restarted) << crashed.text;
  const CGameWindow::SNews closed = Next(window); // the new one ends with 0
  EXPECT_EQ(closed.what, CGameWindow::ENews::Gone) << closed.text;
  EXPECT_NE(closed.text.find("closed"), std::string::npos) << closed.text;
}

TEST_F(
  GameWindowRuns,
  AWindowEndedByTheLauncherEndsTheGame
)
{
  const auto first = Window(1);
  ASSERT_NE(first, nullptr);
  CGameWindow window(static_cast<unsigned long>(first->Id()), StartFile(0));
  EndWindow();
  const CGameWindow::SNews news = Next(window);
  EXPECT_EQ(news.what, CGameWindow::ENews::Gone);
  EXPECT_NE(news.text.find("ended (0x1)"), std::string::npos) << news.text;
}

TEST_F(
  GameWindowRuns,
  AWindowTheGameCantDoWithoutEndsIt
)
{
  const auto first = Window(kAborted);
  ASSERT_NE(first, nullptr);
  CGameWindow window(static_cast<unsigned long>(first->Id()), StartFile(0));
  const std::string why = "player 12 was reached through it only";
  EXPECT_EQ(window.Look(why).what, CGameWindow::ENews::None); // while it runs that doesn't matter
  // The window reads this when it crashes: with nobody to start another one, it shows its crash dialog.
  EXPECT_TRUE(WatchedProgram::EndsWithWatched(WatchedProgram::OwnId()));
  EndWindow();
  const CGameWindow::SNews news = Next(window, why);
  EXPECT_EQ(news.what, CGameWindow::ENews::Gone);
  EXPECT_NE(news.text.find(why), std::string::npos) << news.text;
}

TEST_F(
  GameWindowRuns,
  AWindowThatGetsAnotherOneIsToldSo
)
{
  EXPECT_FALSE(WatchedProgram::EndsWithWatched(static_cast<unsigned long>(-4))); // no such program
  const auto first = Window(0);
  ASSERT_NE(first, nullptr);
  CGameWindow window(static_cast<unsigned long>(first->Id()), StartFile(0));
  WatchedProgram::SayEndsWithWatched(true); // as before the last link to a player came up
  EXPECT_EQ(window.Look().what, CGameWindow::ENews::None);
  EXPECT_FALSE(WatchedProgram::EndsWithWatched(WatchedProgram::OwnId()));
  EndWindow();
  EXPECT_EQ(Next(window).what, CGameWindow::ENews::Gone);
}

TEST_F(
  GameWindowRuns,
  WindowsThatCrashAtOnceEndTheGame
)
{
  const auto first = Window(kAborted);
  ASSERT_NE(first, nullptr);
  CGameWindow window(static_cast<unsigned long>(first->Id()), StartFile(kAborted));
  EndWindow();
  int started = 0;
  CGameWindow::SNews news = Next(window);
  for (; news.what == CGameWindow::ENews::Restarted; news = Next(window)) {
    ++started;
  }
  EXPECT_EQ(news.what, CGameWindow::ENews::Gone);
  EXPECT_EQ(started, CWindowRestarts::kMostQuick - 1);
}

TEST_F(
  GameWindowRuns,
  AWindowNoOneCanStartAgainEndsTheGame
)
{
  const auto first = Window(kAborted);
  ASSERT_NE(first, nullptr);
  CGameWindow window(static_cast<unsigned long>(first->Id()), moho::PathToUtf8(mFolder / "none.txt"));
  EndWindow();
  EXPECT_EQ(Next(window).what, CGameWindow::ENews::Gone);
}
#endif

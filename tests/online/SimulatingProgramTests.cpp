// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later

// The simulating program a player's game runs beside itself in a game with carried players
// (src/online/SimulatingProgram.h): its arguments, the line that says it serves, and what it refuses to start with.

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#include "online/SimulatingProgram.h"
#include "platform/PlatformDefines.h"
#include "platform/Process.h"

#if SCFA_PLATFORM_LINUX && !SCFA_PLATFORM_ANDROID // prctl(PR_SET_CHILD_SUBREAPER) is Linux's alone
#include <csignal>

#include <sys/prctl.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace
{
  using scfa::online::SimulatingProgramSpec;

  SimulatingProgramSpec Spec()
  {
    SimulatingProgramSpec spec;
    spec.program = "headless_live_x64.exe";
    spec.matchFile = "match.lua";
    spec.uid = 4242;
    spec.listen = "[::]:27350";
    spec.signalFolder = "out/signal";
    spec.folder = "out";
    spec.engineArgs = {"/init", "init_faf.lua"};
    return spec;
  }

  /**
   * The value that follows `option` in `args`, or "<none>".
   */
  std::string After(
    const std::vector<std::string>& args,
    const std::string& option
  )
  {
    const auto at = std::ranges::find(args, option);
    return at != args.end() && at + 1 != args.end() ? *(at + 1) : std::string("<none>");
  }

  bool Has(
    const std::vector<std::string>& args,
    const std::string& option
  )
  {
    return std::ranges::find(args, option) != args.end();
  }
} // namespace

TEST(
  SimulatingProgram,
  ItsArgumentsNameTheMatchThePlayerAndWhereItServes
)
{
  const std::vector<std::string> args = scfa::online::SimulatingProgramArgs(Spec());
  EXPECT_EQ(After(args, "--live-match"), "match.lua");
  EXPECT_EQ(After(args, "--live-uid"), "4242");
  EXPECT_EQ(After(args, "--live-host-listen"), "[::]:27350");
  EXPECT_EQ(After(args, "--live-signal-dir"), "out/signal");
  EXPECT_EQ(After(args, "--pace"), "100");
  EXPECT_EQ(After(args, "--live-eject-seconds"), "10");
  EXPECT_EQ(After(args, "--live-wait-players"), "180");
  EXPECT_EQ(After(args, "/init"), "init_faf.lua");
  // Its own player's game joins it, and a program the others put out leaves its player in the game.
  EXPECT_TRUE(Has(args, "--live-own-seat"));
  EXPECT_TRUE(Has(args, "--live-keep-ejected"));
  // No schedule of its own: the player's game gives the orders.
  EXPECT_FALSE(Has(args, "--orders"));
  EXPECT_FALSE(Has(args, "--live-bind"));
  EXPECT_FALSE(Has(args, "--stop-beat"));
  EXPECT_NE(After(args, "--record").find("game.scfareplay"), std::string::npos);
  EXPECT_EQ(After(args, "/log"), scfa::online::SimulatingProgramLog(Spec()));
}

TEST(
  SimulatingProgram,
  TheRecordingGoesWhereTheGamesReplayWould
)
{
  scfa::online::SimulatingProgramSpec spec = Spec();
  spec.recording = "gpgnet://127.0.0.1:15000/4242/Player.SCFAreplay";
  const std::vector<std::string> args = scfa::online::SimulatingProgramArgs(spec);
  EXPECT_EQ(After(args, "--record"), spec.recording);
  EXPECT_FALSE(Has(args, "--record-seal")); // Save Replay has nothing to copy there
  spec.recording = "replays/LastGame.SCFAReplay";
  spec.recordingSeal = "out/replay.seal";
  EXPECT_EQ(After(scfa::online::SimulatingProgramArgs(spec), "--record-seal"), spec.recordingSeal);
  // Its log and output stay in its own folder.
  EXPECT_EQ(After(args, "/log"), scfa::online::SimulatingProgramLog(Spec()));
}

TEST(
  SimulatingProgram,
  TheLinksStartFromTheGivenAddress
)
{
  SimulatingProgramSpec spec = Spec();
  spec.bindAddress = "192.0.2.7";
  EXPECT_EQ(After(scfa::online::SimulatingProgramArgs(spec), "--live-bind"), "192.0.2.7");
}

TEST(
  SimulatingProgram,
  ItsLinksGoThroughTheGameWhenTheGameCarriesThem
)
{
  SimulatingProgramSpec spec = Spec();
  const std::vector<std::string> own = scfa::online::SimulatingProgramArgs(spec);
  EXPECT_EQ(std::ranges::find(own, std::string("--live-tunnel")), own.end());
  spec.tunnel = "127.0.0.1:50123";
  EXPECT_EQ(After(scfa::online::SimulatingProgramArgs(spec), "--live-tunnel"), "127.0.0.1:50123");
}

TEST(
  SimulatingProgram,
  ItMakesLinksOfItsOwnBesideTheGamesWhenTold
)
{
  SimulatingProgramSpec spec = Spec();
  spec.tunnel = "127.0.0.1:50123";
  const std::vector<std::string> without = scfa::online::SimulatingProgramArgs(spec);
  for (const char* const option : {"--live-own-links", "--live-ice-servers", "--live-relay"}) {
    EXPECT_EQ(std::ranges::find(without, std::string(option)), without.end()) << option;
  }
  spec.ownLinks = true;
  spec.iceServersFile = "out/ice.json";
  spec.forceRelay = true;
  const std::vector<std::string> args = scfa::online::SimulatingProgramArgs(spec);
  EXPECT_NE(std::ranges::find(args, std::string("--live-own-links")), args.end());
  EXPECT_NE(std::ranges::find(args, std::string("--live-relay")), args.end());
  EXPECT_EQ(After(args, "--live-ice-servers"), "out/ice.json");
}

TEST(
  SimulatingProgram,
  ItServesOnceItSaysSo
)
{
  EXPECT_FALSE(scfa::online::SimulatingProgramServes("LIVE: link to 1002 up after 4.54 s"));
  EXPECT_TRUE(
    scfa::online::SimulatingProgramServes(
      "LIVE: hosting 3 carried player(s) at 192.0.2.7:27321, 1 of them this player's from the start"
    )
  );
}

TEST(
  SimulatingProgram,
  ItDoesNotStartWithoutItsProgramOrItsMatch
)
{
  const std::filesystem::path folder = std::filesystem::temp_directory_path() / "scfa-simulating-program-test";
  std::error_code ignored;
  std::filesystem::create_directories(folder, ignored);
  SimulatingProgramSpec spec = Spec();
  spec.folder = (folder / "out").string();
  spec.signalFolder = (folder / "out" / "signal").string();
  spec.program = (folder / "no-such-program").string();
  const auto noProgram = scfa::online::SimulatingProgram::Start(spec);
  ASSERT_FALSE(noProgram.has_value());
  EXPECT_NE(noProgram.error().find("no simulating program"), std::string::npos) << noProgram.error();

  // A file that exists stands for the program; the match is the one missing now.
  const std::filesystem::path stand = folder / "stand-in";
  std::ofstream(stand) << "x";
  spec.program = stand.string();
  spec.matchFile = (folder / "no-such-match.lua").string();
  const auto noMatch = scfa::online::SimulatingProgram::Start(spec);
  ASSERT_FALSE(noMatch.has_value());
  EXPECT_NE(noMatch.error().find("no match file"), std::string::npos) << noMatch.error();
}

TEST(
  SimulatingProgram,
  ItIsToldWhichGameItEndsWith
)
{
  const std::vector<std::string> args = scfa::online::SimulatingProgramArgs(Spec());
#if SCFA_PLATFORM_POSIX
  EXPECT_EQ(After(args, "--live-parent"), std::to_string(platform::process::CurrentProcessId()));
#else
  EXPECT_FALSE(Has(args, "--live-parent")); // the child's job object ends it
#endif
}

#if SCFA_PLATFORM_POSIX && !SCFA_PLATFORM_ANDROID // a shell script stands for the program; an Android app starts none
TEST(
  SimulatingProgram,
  ItStartsServesAndEndsWhenStopped
)
{
  const std::filesystem::path folder = std::filesystem::temp_directory_path() / "scfa simulating program test";
  std::error_code ignored;
  std::filesystem::remove_all(folder, ignored);
  std::filesystem::create_directories(folder);
  const std::filesystem::path script = folder / "stand-in.sh";
  std::ofstream(script) << "#!/bin/sh\n"
                           "for a in \"$@\"; do echo \"arg $a\"; done\n"
                           "echo 'LIVE: hosting 1 carried player(s) at 127.0.0.1:27350'\n"
                           "echo 'last words' >&2\n"
                           "exec sleep 60\n";
  std::filesystem::permissions(script, std::filesystem::perms::owner_all);
  SimulatingProgramSpec spec = Spec();
  spec.program = script.string();
  spec.matchFile = (folder / "the match.lua").string();
  std::ofstream(spec.matchFile) << "x";
  spec.folder = (folder / "out").string();
  spec.signalFolder = (folder / "out" / "signal").string();

  const auto started = scfa::online::SimulatingProgram::Start(spec);
  ASSERT_TRUE(started.has_value()) << started.error();
  scfa::online::SimulatingProgram& program = **started;
  const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(30);
  while ((!program.Serving() || program.LastOutputLine() != "last words") && std::chrono::steady_clock::now() < until) {
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  EXPECT_TRUE(program.Serving());
  EXPECT_EQ(program.LastOutputLine(), "last words"); // both of its streams reach the file
  EXPECT_TRUE(program.Running());
  // A path with spaces is still one argument.
  std::ifstream output(program.OutputFile());
  bool matchSeen = false;
  for (std::string line; std::getline(output, line);) {
    matchSeen = matchSeen || line == "arg " + spec.matchFile;
  }
  EXPECT_TRUE(matchSeen);

  program.Stop();
  EXPECT_FALSE(program.Running());
  std::filesystem::remove_all(folder, ignored);
}
#endif

#if SCFA_PLATFORM_LINUX && !SCFA_PLATFORM_ANDROID // prctl(PR_SET_CHILD_SUBREAPER) is Linux's alone
TEST(
  ChildProcess,
  EndsWhenTheProgramThatStartedItIsKilled
)
{
  const std::filesystem::path folder = std::filesystem::temp_directory_path() / "scfa-child-parent-test";
  std::error_code ignored;
  std::filesystem::remove_all(folder, ignored);
  std::filesystem::create_directories(folder);
  const std::string log = (folder / "child.out").string();
  // The child whose parent died becomes this test's, which can wait for it then.
  ASSERT_EQ(::prctl(PR_SET_CHILD_SUBREAPER, 1), 0);
  const pid_t game = ::fork();
  ASSERT_GE(game, 0);
  if (game == 0) {
    const auto child =
      platform::process::Child::Spawn("/bin/sh", {"-c", "echo started; exec sleep 60"}, folder.string(), log);
    if (!child) {
      ::_exit(1);
    }
    // Killed only once the child runs its own program: its request for the signal has been made by then.
    for (int i = 0; i < 1000; ++i) {
      if (std::filesystem::file_size(log, ignored) > 0 && !ignored) {
        (void)::kill(::getpid(), SIGKILL);
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    ::_exit(1);
  }
  int status = 0;
  ASSERT_EQ(::waitpid(game, &status, 0), game);
  EXPECT_TRUE(WIFSIGNALED(status) && WTERMSIG(status) == SIGKILL);
  // Other tests' programs may end here too: the one this test waits for is the one the signal ended.
  bool ended = false;
  const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(10);
  while (!ended && std::chrono::steady_clock::now() < until) {
    if (::waitpid(-1, &status, WNOHANG) > 0) {
      ended = WIFSIGNALED(status) && WTERMSIG(status) == SIGTERM;
      continue;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  (void)::prctl(PR_SET_CHILD_SUBREAPER, 0);
  EXPECT_TRUE(ended) << "no child was ended by SIGTERM within 10 s of its parent being killed";
  std::filesystem::remove_all(folder, ignored);
}
#endif

// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
/**
 * Save Replay copies the match that was played, from where its recording really went (issue #1473).
 *
 * It once put the file's name together from the profile and LastGame, and gave the player an older match whenever the
 * last one was recorded somewhere else or not at all. The tests of moho/misc/ReplaySource.h hold what it does; these
 * rules hold that the game asks it: the script's function names no file, every match that loads forgets the one before
 * it where its recording opens, and that counts from where a session takes the simulation (issue #1477): a load given
 * up once became the last match. The last rule is about a replay that is watched (issue #1485): one that never loaded
 * once stayed behind in the viewer. tests/sim/ReplayLaunchTests.cpp holds what the viewer does with its launch.
 */

#include "Rules.h"

using namespace rules;

namespace
{
  constexpr const char* kSave = "src/moho/sim/UserLuaFiles.cpp";
  constexpr const char* kSession = "src/moho/sim/WldSessionControl.cpp";
  constexpr const char* kKeepsEarly = "sEarlySim.matchStart = std::move(matchStart);";
  constexpr const char* kHandsOver = "matchStart = std::move(sEarlySim.matchStart);";
  constexpr const char* kOpens = "src/moho/misc/SessionStartup.cpp";

  Breaches SaveReplayAsksForTheMatchsOwnFile(
    const Texts& texts
  )
  {
    constexpr const char* kWhy = "the player gets an older match under the name of the one just played";
    Breaches breaches;
    const std::string& save = texts.at(kSave);
    if (save.contains("LastGame") || !save.contains("REPLAY_SaveMatchRecording(")) {
      breaches.push_back(
        {kSave, 1, "Save Replay goes by the name LastGame", kWhy, "Copy with REPLAY_SaveMatchRecording"}
      );
    }
    const std::string& session = texts.at(kSession);
    const std::string open = "VCR_CreateReplay(";
    const std::size_t at = session.find(open);
    const std::size_t forgets = session.find("matchStart.SetRecording(nullptr)");
    if (
      at == std::string::npos || forgets == std::string::npos || forgets > at ||
      session.find(open, at + 1) != std::string::npos
    ) {
      breaches.push_back(
        {kSession,
         1,
         "a recording opens without OpenReplaySink",
         kWhy,
         "Open every session's recording in OpenReplaySink, which forgets the last match's first"}
      );
    }
    return breaches;
  }

  Breaches AMatchIsTheLastOneOnceASessionTakesIt(
    const Texts& texts
  )
  {
    constexpr const char* kWhy = "Save Replay copies a load that was given up as if it had been played";
    constexpr const char* kWhatToDo = "Hold it in a CMatchStart, and let only WLD_DoLoading take it, after the driver";
    Breaches breaches;
    for (const char* const file : {kSession, kOpens}) {
      if (texts.at(file).contains("REPLAY_SetMatchRecording(")) {
        breaches.push_back({file, 1, "a recording is the last match's before a session has it", kWhy, kWhatToDo});
      }
    }
    const std::string& session = texts.at(kSession);
    const std::string take = ".Take();";
    const std::size_t at = session.find(take);
    static const std::regex kTaken(R"(sSimDriver\.reset\(driver\);\s+matchStart\.Take\(\);)");
    if (!std::regex_search(session, kTaken) || session.find(take, at + 1) != std::string::npos) {
      breaches.push_back({kSession, 1, "a match is taken somewhere else than with its driver", kWhy, kWhatToDo});
    }
    for (const char* const move : {kKeepsEarly, kHandsOver}) {
      if (!session.contains(move)) {
        breaches.push_back(
          {kSession,
           1,
           "a match whose simulation started early never becomes the last one",
           "the player gets an older match under the name of the one just played",
           "Let its CMatchStart go with the driver: into sEarlySim, and from there to the session"}
        );
      }
    }
    return breaches;
  }

  Breaches AReplayGivenUpIsNotHandedOn(
    const Texts& texts
  )
  {
    constexpr const char* kWhy = "a replay that never loaded resets the next saved match's first beat";
    Breaches breaches;
    const std::string& session = texts.at(kSession);
    static const std::regex kDropped(
      R"(WLD_TeardownAndStartFrontEnd\(\)\s*\{[^{}]*abandoned\(gPendingWldSessionInfo\.release\(\)\);\s+WLD_Teardown\(\);)"
    );
    if (!std::regex_search(session, kDropped)) {
      breaches.push_back(
        {kSession,
         1,
         "the way to the menu ends the session while the launch still waits",
         kWhy,
         "Take the launch out of gPendingWldSessionInfo before WLD_Teardown"}
      );
    }
    static const std::regex kHandedOn(R"(void WLD_Teardown\(\)\s*\{[\s\S]*?\n  \})");
    std::smatch teardown;
    if (
      !std::regex_search(session, teardown, kHandedOn) || !teardown.str().contains("REPLAY_StartNext(NextReplay());")
    ) {
      breaches.push_back(
        {kSession,
         1,
         "a session ends without a word to the viewer",
         kWhy,
         "Call REPLAY_StartNext(NextReplay()) in WLD_Teardown"}
      );
    }
    static const std::regex kForgotten(R"(delete driver;[^{}]*\{\s*loader->ForgetScenarios\(\);)");
    if (!std::regex_search(session, kForgotten)) {
      breaches.push_back(
        {kSession,
         1,
         "a load given up after its simulation started is handed out again",
         "its rules may have no blueprints any more, so the next game or replay of that map starts without them",
         "Call ForgetScenarios where DropEarlySim deletes the driver"}
      );
    }
    return breaches;
  }

  const Texts& Engine()
  {
    static const Texts texts = [] {
      Texts all;
      Read(all, "src/moho/sim", std::regex(R"(.*/(UserLuaFiles|WldSessionControl)\.cpp)"));
      Read(all, "src/moho/misc", std::regex(R"(.*/SessionStartup\.cpp)"));
      return all;
    }();
    return texts;
  }

  TEST(
    ReplaySaveRules,
    SaveReplayAsksForTheMatchsOwnFile
  )
  {
    const Breaches breaches = SaveReplayAsksForTheMatchsOwnFile(Engine());
    EXPECT_TRUE(breaches.empty()) << Tell(breaches);
  }

  TEST(
    ReplaySaveRules,
    SaveReplayAsksForTheMatchsOwnFile_FindsEachMistake
  )
  {
    ExpectFound(
      SaveReplayAsksForTheMatchsOwnFile,
      Planted(Engine(), kSave, "", "const fa::string last = Loc(state, \"<LOC Engine0030>LastGame\");\n"),
      kSave,
      "LastGame"
    );
    ExpectFound(
      SaveReplayAsksForTheMatchsOwnFile,
      Planted(Engine(), kSession, "", "void Planted() { sink = VCR_CreateReplay(info, name); }\n"),
      kSession,
      "OpenReplaySink"
    );
    ExpectFound(
      SaveReplayAsksForTheMatchsOwnFile,
      Planted(Engine(), kSession, "matchStart.SetRecording(nullptr);", ""),
      kSession,
      "OpenReplaySink"
    );
  }

  TEST(
    ReplaySaveRules,
    AMatchIsTheLastOneOnceASessionTakesIt
  )
  {
    const Breaches breaches = AMatchIsTheLastOneOnceASessionTakesIt(Engine());
    EXPECT_TRUE(breaches.empty()) << Tell(breaches);
  }

  TEST(
    ReplaySaveRules,
    AMatchIsTheLastOneOnceASessionTakesIt_FindsEachMistake
  )
  {
    ExpectFound(
      AMatchIsTheLastOneOnceASessionTakesIt,
      Planted(Engine(), kOpens, "", "void Planted() { REPLAY_SetMatchRecording(std::move(recording)); }\n"),
      kOpens,
      "before a session has it"
    );
    ExpectFound(
      AMatchIsTheLastOneOnceASessionTakesIt,
      Planted(Engine(), kSession, "", "void Planted() { sEarlySim.matchStart.Take(); }\n"),
      kSession,
      "somewhere else"
    );
    ExpectFound(
      AMatchIsTheLastOneOnceASessionTakesIt,
      Planted(Engine(), kSession, "matchStart.Take();", ""),
      kSession,
      "somewhere else"
    );
    for (const char* const move : {kKeepsEarly, kHandsOver}) {
      ExpectFound(
        AMatchIsTheLastOneOnceASessionTakesIt, Planted(Engine(), kSession, move, ""), kSession, "started early"
      );
    }
  }

  TEST(
    ReplaySaveRules,
    AReplayGivenUpIsNotHandedOn
  )
  {
    const Breaches breaches = AReplayGivenUpIsNotHandedOn(Engine());
    EXPECT_TRUE(breaches.empty()) << Tell(breaches);
  }

  TEST(
    ReplaySaveRules,
    AReplayGivenUpIsNotHandedOn_FindsEachMistake
  )
  {
    ExpectFound(
      AReplayGivenUpIsNotHandedOn,
      Planted(Engine(), kSession, "abandoned(gPendingWldSessionInfo.release());", "abandoned;"),
      kSession,
      "still waits"
    );
    ExpectFound(
      AReplayGivenUpIsNotHandedOn,
      Planted(Engine(), kSession, "REPLAY_StartNext(NextReplay()); // Added", "// Added"),
      kSession,
      "without a word"
    );
    ExpectFound(
      AReplayGivenUpIsNotHandedOn,
      Planted(Engine(), kSession, "loader->ForgetScenarios();", ""),
      kSession,
      "handed out again"
    );
  }
} // namespace

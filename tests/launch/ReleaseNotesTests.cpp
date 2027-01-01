// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
//
// What a release tells its players and FAF's (tools/release/check/ReleaseNotes.h, FafNotes.h): which notes of the
// commits go where, in which order and under which name. release-notes.cmake has the same with the real Git.
#include "tools/release/check/FafNotes.h"
#include "tools/release/check/ReleaseNotes.h"

#include <array>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <regex>
#include <string>
#include <string_view>
#include <vector>

#include <gtest/gtest.h>

namespace
{
  using scfa::release::Failure;
  using scfa::release::Words;
  namespace notes = scfa::release::notes;

  /**
   * A commit with the first line <subject> and the lines <more> below.
   */
  notes::Commit CommitOf(
    const std::string& subject,
    const std::string& more,
    const Words& paths = {}
  )
  {
    return {"abc1234", subject, subject + "\n\n" + more + "\n", paths};
  }

  notes::Changes ChangesOf(
    const std::vector<notes::Commit>& commits
  )
  {
    return notes::ChangesOf("2026.12.005", "2026.12.004", commits);
  }

  /**
   * The entries as `<area>/<type>/<text>`.
   */
  Words Told(
    const notes::Changes& changes
  )
  {
    Words told;
    for (const notes::Area& area : changes.areas) {
      for (const notes::Entry& entry : area.entries) {
        told.push_back(area.name + "/" + entry.type + "/" + entry.text);
      }
    }
    return told;
  }

  Words TextsOf(
    const std::vector<notes::FafNote>& found
  )
  {
    Words texts;
    for (const notes::FafNote& note : found) {
      texts.push_back(note.text);
    }
    return texts;
  }

  scfa::online::JsonNode Json(
    const std::string& text
  )
  {
    auto json = scfa::online::ParseJson(text);
    EXPECT_TRUE(json.has_value()) << text;
    return json ? *json : scfa::online::JsonNode{};
  }

  TEST(
    NotesText,
    ALineEndsWhereUnicodeSaysSo
  )
  {
    EXPECT_EQ(notes::Lines("a\nb\r\nc\rd\n"), (Words{"a", "b", "c", "d"}));
    EXPECT_EQ(
      notes::Lines(
        "a\v"
        "b\f"
        "c\x1C"
        "d\xC2\x85"
        "e\xE2\x80\xA8"
        "f\xE2\x80\xA9"
        "g"
      ),
      (Words{"a", "b", "c", "d", "e", "f", "g"})
    );
    EXPECT_EQ(notes::Lines("\n\na"), (Words{"", "", "a"}));
    EXPECT_EQ(
      notes::Lines(
        "a\xE2\x80\x93"
        "b\tc\x1F"
      ),
      (Words{"a\xE2\x80\x93"
             "b\tc\x1F"})
    ); // a dash and a tab end none
    EXPECT_EQ(notes::Lines(""), Words{});
    EXPECT_EQ(notes::WithPlainLines("a\r\nb\rc\n\r"), "a\nb\nc\n\n");
  }

  TEST(
    NotesText,
    LettersOfSeveralBytesStayWhole
  )
  {
    EXPECT_EQ(notes::Stripped(" \t\xC2\xA0\xE3\x80\x80 \xC3\xA9t\xC3\xA9 \xE2\x80\x8A\n"), "\xC3\xA9t\xC3\xA9");
    EXPECT_EQ(notes::Stripped("\xC3\xA0"), "\xC3\xA0"); // its last byte alone would be a blank
    EXPECT_EQ(notes::Stripped(" \n "), "");
    EXPECT_EQ(notes::Letters("\xC3\xA9t\xC3\xA9 \xE2\x80\x94 \xF0\x9F\x9A\x80"), 7u);
  }

  TEST(
    NotesText,
    AWordIsFoundOnlyAsAWordOfItsOwn
  )
  {
    constexpr std::array<std::string_view, 2> words{"launcher", "our server"};
    for (const char* const text :
         {"The Launcher waits.",
          "LAUNCHER",
          "(launcher)",
          "launcher\xE2\x80\x99s sound", // an apostrophe
          "The launcher\xE2\x80\x94once",
          "\xEF\xBB\xBFLauncher", // a mark of the byte order, which no word goes on with
          "relaunchers and a launcher",
          "On our server, too"}) {
      EXPECT_TRUE(notes::HasWords(text, words)) << text;
    }
    for (const char* const text :
         {"Launchers", "launcher_x", "our  server", "\xC3\xBClauncher", "launcher\xC3\xA9", ""}) {
      EXPECT_FALSE(notes::HasWords(text, words)) << text;
    }
  }

  TEST(
    NotesText,
    TheCommitsOfALogAreReadWhole
  )
  {
    using namespace std::string_literals;
    const std::vector<notes::Commit> commits = notes::ReadLog(
      "\0a1\x01One two\x01One\r\ntwo\r\n\r\nPlayer-Note: \xC3\x89t\xC3\xA9.\n\x01\n\n"
      "data/one.lua\nsrc/two.cpp\n\0b2\x01Three\x01Three\n\x01\n"s
    );
    ASSERT_EQ(commits.size(), 2u);
    EXPECT_EQ(commits[0].hash, "a1");
    EXPECT_EQ(commits[0].subject, "One two");
    EXPECT_EQ(commits[0].message, "One\ntwo\n\nPlayer-Note: \xC3\x89t\xC3\xA9.\n");
    EXPECT_EQ(commits[0].paths, (Words{"data/one.lua", "src/two.cpp"}));
    EXPECT_EQ(commits[1].subject, "Three");
    EXPECT_EQ(commits[1].paths, Words{});
    EXPECT_TRUE(notes::ReadLog("").empty());
  }

  TEST(
    ReleaseHeadings,
    TheScopeOfACommitPicksOne
  )
  {
    EXPECT_EQ(notes::HeadingFor("perf(ui): icons draw in one call"), "Speed");
    EXPECT_EQ(notes::HeadingFor("feat(launcher)!: a sound for a found match"), "Launcher");
    EXPECT_EQ(notes::HeadingFor("fix( weird , SIM ): units stop at the edge"), "Gameplay");
    EXPECT_EQ(notes::HeadingFor("fix(diagnostics,android): a crash leaves where"), "Crash and desync reports");
    for (const char* const line : {
           "fix(weird): x", "fix: x", "fix(): x", "Fix(ui): x", " fix(ui): x", "fix(ui) x", "Merge pull request #1", ""
         }) {
      EXPECT_EQ(notes::HeadingFor(line), "Other changes") << line;
    }
  }

  TEST(
    ReleaseHeadings,
    AreThoseOfTheChangelog
  )
  {
    std::ifstream in(std::filesystem::path(SCFA_SOURCE_DIR) / "tools/docs/changelog.py", std::ios::binary);
    const std::string text{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    static const std::regex row(R"re(\n    \("([^"]+)", \(([^)]*)\)\))re");
    static const std::regex name(R"re("([^"]+)")re");
    const auto headings = notes::Headings();
    std::size_t rows = 0;
    for (std::sregex_iterator at(text.begin(), text.end(), row), end; at != end; ++at, ++rows) {
      ASSERT_LT(rows, headings.size());
      EXPECT_EQ((*at)[1].str(), headings[rows].title);
      const std::string scopes = (*at)[2];
      Words named;
      for (std::sregex_iterator one(scopes.begin(), scopes.end(), name); one != end; ++one) {
        named.push_back((*one)[1]);
      }
      EXPECT_EQ(named, Words(headings[rows].scopes.begin(), headings[rows].scopes.end())) << headings[rows].title;
    }
    EXPECT_EQ(rows, headings.size()) << "a heading of the release's notes is not in tools/docs/changelog.py";
  }

  TEST(
    ReleasePages,
    EachNoteHasItsAreaAndItsType
  )
  {
    const std::vector<notes::Commit> commits{
      CommitOf("feat(render): sky", "Player-Note: A sky with clouds."),
      CommitOf("fix(render): shadows", "  player-note:\tShadows stay sharp.  "),
      CommitOf("perf(render): fewer draws", "Player-Note: Big battles draw faster."),
      CommitOf("feat(ui): menu", "Player-Note: [Removed]\t The old menu."),
      CommitOf("docs: words", "Player-Note: [sic] is no type."),
      CommitOf("feat(render): lights", "Player-Note: none\nApi-Note: CreateLight takes a table."),
      CommitOf(
        "fix(ui): again", "Player-Note: Big battles draw faster.\nPlayer-Note: N/A..\nPlayer-Note:\nPlayer-Note: -"
      ),
    };
    EXPECT_EQ(
      Told(ChangesOf(commits)),
      (Words{
        "Speed/faster/Big battles draw faster.",
        "Interface/removed/The old menu.",
        "Graphics/new/A sky with clouds.",
        "Graphics/fixed/Shadows stay sharp.",
        "Lua API and mods/new/CreateLight takes a table.",
        "Other changes/changed/[sic] is no type.",
      })
    );
  }

  TEST(
    ReleasePages,
    ASquashMergeGivesEachOfItsNotes
  )
  {
    const std::vector<notes::Commit> commits{
      CommitOf("feat(ui): panel (#1)", "* one\n\nPlayer-Note: One.\n\n* two\n\nPlayer-Note: [fixed] Two."),
      CommitOf("fix(ui): panel", "Player-Note: One."),
    };
    EXPECT_EQ(Told(ChangesOf(commits)), (Words{"Interface/new/One.", "Interface/fixed/Two."}));
    EXPECT_EQ(notes::PlayerNotes(commits), (Words{"- One.", "- Two.", "- One."}));
    EXPECT_EQ(notes::PlayerPage("2026.12.011", "2026.12.010", {"- A note."}), "## scfa-re 2026.12.011\n\n- A note.\n");
    EXPECT_EQ(
      notes::PlayerPage("2026.12.011", "2026.12.010", {}),
      "## scfa-re 2026.12.011\n\nNo player-facing changes since 2026.12.010.\n"
    );
  }

  const std::string kData = R"({"version": "2026.12.005", "previous": "2026.12.004", "areas": [
    {"name": "Graphics", "intro": "On Vulkan.", "entries": [
      {"type": "note", "text": "Drawing only."},
      {"type": "fixed", "text": "Shadows stay sharp.", "commits": ["abc1234"]},
      {"type": "new", "text": "**A sky.** With clouds (#7)."}]},
    {"name": "Speed", "entries": [{"type": "faster", "text": "Big games."}]}]})";

  TEST(
    ReleasePages,
    TheListOfAVersionHasNewFirstAndRemarksLast
  )
  {
    // Badges as Markdown: the launchers that are installed show the page, and an HTML tag as it is.
    const std::string whole = "## What changed since 2026.12.004\n\n### Graphics\n\nOn Vulkan.\n\n"
                              "- ![New](https://img.shields.io/badge/New-1a7f37) **A sky.** With clouds (#7).\n"
                              "- ![Fixed](https://img.shields.io/badge/Fixed-bc4c00) Shadows stay sharp.\n"
                              "- Drawing only.\n\n"
                              "### Speed\n\n- ![Faster](https://img.shields.io/badge/Faster-8250df) Big games.\n";
    const notes::Changes changes = notes::ChangesIn(Json(kData));
    EXPECT_EQ(notes::WhatChanged(changes, whole.size()), whole);
    const std::string cut = notes::WhatChanged(changes, whole.size() - 1);
    EXPECT_TRUE(cut.ends_with(
      "- Drawing only.\n\n### Speed\n\n\n1 more in [the "
      "changelog](https://github.com/Draiget/scfa-re/blob/master/docs/changelog/2026.12.005.md).\n"
    )) << cut;
    EXPECT_TRUE(
      notes::WhatChanged(changes, 60)
        .ends_with(
          "\n\n4 more in [the "
          "changelog](https://github.com/Draiget/scfa-re/blob/master/docs/changelog/2026.12.005.md).\n"
        )
    );
    EXPECT_EQ(
      notes::WhatChanged(notes::ChangesOf("1", "", {}), 1000), "## What changed\n\nNo player-facing changes.\n"
    );
  }

  TEST(
    ReleasePages,
    AListWithAGapGoesToNobody
  )
  {
    EXPECT_THROW(static_cast<void>(notes::ChangesIn(Json(R"({"version": "1"})"))), Failure);
    for (const char* const entry : {R"({"type": "quicker", "text": "x"})", R"({"type": "new", "text": " "})", "{}"}) {
      const std::string data =
        std::format(R"({{"version": "1", "areas": [{{"name": "Speed", "entries": [{}]}}]}})", entry);
      EXPECT_THROW(static_cast<void>(notes::ChangesIn(Json(data))), Failure) << entry;
    }
  }

  TEST(
    ReleasePages,
    ThePackagesForNewerProcessorsAreNamed
  )
  {
    const std::string zeros(64, '0');
    std::string digests;
    for (const char* const name :
         {"scfa-engine-1.2-x64-x86-64-v3.zip",
          "scfa-engine-1.2-linux-x64-x86-64-v3.tar.gz",
          "scfa-engine-1.2-x64.zip",
          "scfa-engine-1.2-linux-x64.tar.gz",
          "scfa-engine-1.2-macos-arm64.zip",
          "scfa-engine-102-x64-x86-64-v3.zip",
          "scfa-engine-1.2-x64-x86-64-v3.zip.txt"}) {
      digests += zeros + "  " + name + "\n";
    }
    using Found = std::vector<std::pair<std::string, std::string>>;
    EXPECT_EQ(
      notes::ForNewerProcessors("1.2", digests),
      (Found{
        {"scfa-engine-1.2-x64-x86-64-v3.zip", "x86-64-v3"}, {"scfa-engine-1.2-linux-x64-x86-64-v3.tar.gz", "x86-64-v3"}
      })
    );
  }

  TEST(
    ReleasePages,
    SayWhatAPlayerOfTheMacAppNeeds
  )
  {
    const std::string app = "scfa-engine-1-macos-arm64.zip";
    const std::string unchecked = notes::Joined(notes::MacLines("1", app, false));
    EXPECT_TRUE(unchecked.contains("**Open Anyway**"));
    EXPECT_TRUE(unchecked.contains("https://support.apple.com/"));
    for (const char* const harm : {"spctl", "xattr", "sudo", "quarantine"}) { // nobody is told to end the protection
      EXPECT_FALSE(unchecked.contains(harm)) << harm;
    }
    EXPECT_FALSE(notes::Joined(notes::MacLines("1", app, true)).contains("Open Anyway"));
    EXPECT_TRUE(notes::Joined(notes::MacLines("1", "", false)).contains("no Mac app"));
  }

  notes::Release Built()
  {
    notes::Release release;
    release.tag = "2026.12.005";
    release.commit = "0123456789abcdef0123456789abcdef01234567";
    release.previous = "2026.12.004";
    release.digests = "0  scfa-engine-2026.12.005-x64.zip";
    release.commits = {CommitOf("fix: older", ""), CommitOf("fix: newer", "")};
    release.changed = "## What changed\n\nNothing.\n";
    return release;
  }

  TEST(
    ReleasePages,
    ThePageSaysWhatWasChecked
  )
  {
    notes::Release release = Built();
    const std::string nightly = notes::ReleasePage(release);
    EXPECT_TRUE(nightly.starts_with(
      "A nightly build of master at [`0123456`](https://github.com/Draiget/scfa-re/commit/" + release.commit +
      "). It has had no testing beyond the checks below.\n\n## What changed\n\nNothing.\n\n[All commits since "
      "2026.12.004 (2)]"
      "(https://github.com/Draiget/scfa-re/compare/2026.12.004...2026.12.005)\n\n## Checks\n\n"
      "Built by hand: no parity run is tied to this build.\n\n## Install\n"
    )) << nightly;
    EXPECT_TRUE(nightly.ends_with("\nSHA-256:\n\n```\n0  scfa-engine-2026.12.005-x64.zip\n```\n"));
    EXPECT_FALSE(nightly.contains("Android"));
    EXPECT_FALSE(nightly.contains("fix: newer")); // the links above lead to the commits

    release.isRelease = true;
    release.note = "A word of ours; and another.";
    release.run = "7";
    release.runPage = "https://run";
    release.report =
      Json(R"({"counts": {"not-run": 1, "pass": 2, "crash": 0, "expected-desync": 3}, "regressions": []})");
    release.list = Json(
      R"({"faf_game_versions": {"tested": [3841], "replay_checked": [3835, 3841], "oldest": 3600, "latest": 3842}})"
    );
    const std::string text = notes::ReleasePage(release);
    EXPECT_TRUE(text.starts_with("Release 2026.12.005, built from master at [`0123456`]"));
    EXPECT_TRUE(text.contains(
      "\n\n[Each change with its commit](https://github.com/Draiget/scfa-re/blob/master/docs/changelog/2026.12.005.md) "
      "· [All commits since 2026.12.004 (2)](https://github.com/Draiget/scfa-re/compare/2026.12.004...2026.12.005)\n\n"
    )) << text;
    EXPECT_TRUE(text.contains(
      "\nPassed the [replay parity run](https://run) on Linux x64: 2 pass, 3 expected desync, 1 not-run. What is "
    )) << text;
    EXPECT_TRUE(text.contains(
      "\n\n**Tested on FAF game version 3841** (the replay parity run above). This build's replay checks cover game "
      "versions 3835, 3841, and it carries the engine patches of 3600 to 3842.\n\nA word of ours; and another.\n\n"
    )) << text;

    release.report = Json(R"({"counts": {"desync": 2}, "regressions": [28139736, 5]})");
    EXPECT_TRUE(
      notes::ReleasePage(release).contains(
        "\n**Built despite new failures in** the [replay parity run](https://run) on Linux x64: 2 desync. New "
        "failures: "
        "28139736, 5. What is "
      )
    );
    release.report = Json("{}");
    EXPECT_THROW(static_cast<void>(notes::ReleasePage(release)), Failure);
  }

  TEST(
    ReleasePages,
    ThePageStaysShortEnoughForGitHub
  )
  {
    notes::Release release = Built();
    release.commits.assign(300, CommitOf("fix: " + std::string(987, 'x'), "")); // as text alone it would be refused
    release.changed = std::string(notes::kMostOfChanges, 'y');
    const std::string page = notes::ReleasePage(release);
    // More than GitHub's comparison shows.
    EXPECT_TRUE(
      page.contains("[All commits since 2026.12.004 (300)](https://github.com/Draiget/scfa-re/commits/2026.12.005)\n")
    );
    EXPECT_LT(notes::Letters(page), 125'000u);
  }

  const std::vector<notes::Commit> kForFaf{
    CommitOf("fix(sim): units stop at the edge", "Player-Note: Units stop at the map's edge again."),
    CommitOf("perf(path): faster paths", "Player-Note: Big games run faster."),
    CommitOf("feat(launcher): a sound", "Player-Note: A sound for a found match."),
    CommitOf("fix(net): a link", "Player-Note: In games on our servers, units no longer jump."),
    CommitOf("fix(render): shadows", "Player-Note: [fixed] Shadows no longer flicker."),
    CommitOf("feat(ui): a panel", "Player-Note: none"),
    CommitOf("feat(ai): a plan", "Player-Note: The AI builds more engineers."),
    CommitOf("fix(android): touch", "Player-Note: It keeps the zoom."),
    CommitOf("perf(sim): again", "Player-Note: Big games run faster."),
  };

  TEST(
    FafNotes,
    OurLauncherOurServersAndOtherSystemsAreLeftOut
  )
  {
    EXPECT_EQ(
      TextsOf(notes::NotesForFaf(kForFaf)),
      (Words{
        "Units stop at the map's edge again.",
        "Big games run faster.",
        "Shadows no longer flicker.",
        "The AI builds more engineers.",
      })
    );
  }

  TEST(
    FafNotes,
    ACommitToOurCopyOfFafsLuaAloneIsLeftOut
  )
  {
    const std::vector<notes::Commit> commits{
      CommitOf(
        "fix(ui): orders",
        "Player-Note: A tooltip no longer stays.",
        {"data/fa-lua/patches/orders.patch", "data/fa-lua/files/x/lua/ui/game/orders.lua"}
      ),
      CommitOf(
        "fix(ui): score",
        "Player-Note: The score panel stays quiet.",
        {"data/scfa/lua/ui/game/score.lua", "data/fa-lua/patches/score.patch"}
      ),
      CommitOf("fix(ui): input", "Player-Note: Input boxes follow the UI scale.", {"src/moho/ui/CMauiEdit.cpp"}),
    };
    EXPECT_EQ(
      TextsOf(notes::NotesForFaf(commits)), (Words{"The score panel stays quiet.", "Input boxes follow the UI scale."})
    );
  }

  TEST(
    FafNotes,
    TheCategoriesAreThoseOfFafsChangelog
  )
  {
    // FAForever/fa, changelog/template.md, in its order; Performance has its own snippets there.
    const auto categories = notes::FafCategories();
    EXPECT_EQ(
      Words(categories.begin(), categories.end()),
      (Words{"Bug Fixes", "Balance", "Features", "Graphics", "AI", "Performance", "Other Changes"})
    );
    EXPECT_EQ(notes::FafCategoryFor("perf(ui): icons"), "Performance");
    EXPECT_EQ(notes::FafCategoryFor("fix(render): shadows"), "Graphics");
    EXPECT_EQ(notes::FafCategoryFor("feat(ai): a plan"), "AI");
    EXPECT_EQ(notes::FafCategoryFor("fix(sim): edge"), "Bug Fixes");
    EXPECT_EQ(notes::FafCategoryFor("feat(ui): panel"), "Features");
    EXPECT_EQ(notes::FafCategoryFor("docs: words"), "Other Changes");
  }

  TEST(
    FafNotes,
    ADraftReadsBack
  )
  {
    const std::string text = notes::FafDraft("2026.12.005", "2026.12.004", notes::NotesForFaf(kForFaf));
    EXPECT_TRUE(
      text.contains("-->\n\n# Summary\n\n## Bug Fixes\n\n- Units stop at the map's edge again.\n\n## Graphics\n\n")
    ) << text;
    EXPECT_TRUE(text.ends_with("\n## Graphics\n\n- Shadows no longer flicker.\n")) << text;
    const notes::FafFile file = notes::ReadFafFile(text);
    EXPECT_EQ(file.previous, "2026.12.004");
    ASSERT_EQ(file.summary.size(), 4u);
    EXPECT_EQ(file.summary[0].title, "Bug Fixes");
    EXPECT_EQ(file.summary[1].title, "Graphics");
    EXPECT_EQ(file.summary[2].title, "AI");
    EXPECT_EQ(file.summary[3].title, "Performance");
    ASSERT_EQ(file.details.size(), 3u);
    EXPECT_EQ(file.details[0].title, "Speed");
    EXPECT_EQ(file.details[0].notes, Words{"Big games run faster."});
    EXPECT_EQ(notes::ReadFafFile(notes::FafDraft("1", "", {})).previous, "");
  }

  TEST(
    FafNotes,
    ACutSummaryAndAWrappedNoteAreRead
  )
  {
    const notes::FafFile file = notes::ReadFafFile(
      "<!-- one\n## x --><!-- two -->\r\n# Summary\r\n\r\n## Bug Fixes\r\n\r\n- Units stop\r\n  at the edge.\r\n\r\n"
      "## Graphics\r\n\r\n# All changes since 2026.12.004\r\n\r\n## Gameplay\r\n\r\n- Units stop at the edge.\r\n"
    );
    ASSERT_EQ(file.summary.size(), 1u);
    EXPECT_EQ(file.summary[0].title, "Bug Fixes");
    EXPECT_EQ(file.summary[0].notes, Words{"Units stop at the edge."});
    ASSERT_EQ(file.details.size(), 1u);
    EXPECT_EQ(file.details[0].notes, Words{"Units stop at the edge."});
    EXPECT_EQ(file.previous, "2026.12.004");
  }

  TEST(
    FafNotes,
    ALineThatBelongsNowhereIsRefused
  )
  {
    const auto why = [](const std::string& text) -> std::string {
      try {
        static_cast<void>(notes::ReadFafFile(text));
      } catch (const Failure& failure) {
        return failure.what();
      }
      return "";
    };
    EXPECT_EQ(
      why("# Summary\n\n## Speed\n\n- Faster.\n"),
      "line 3: 'Speed' is not one of FAF's categories (Bug Fixes, Balance, Features, Graphics, AI, Performance, Other "
      "Changes)"
    );
    EXPECT_EQ(why("# Summary\n\n- Faster.\n"), "line 3: a note outside a section");
    EXPECT_EQ(why("# Notes\n"), "line 1: '# Notes' is neither '# Summary' nor '# All changes ...'");
    EXPECT_EQ(why("## AI\n"), "line 1: '## AI' comes before '# Summary'");
    EXPECT_EQ(why("# Summary\n## AI\nwords\n"), "line 3: 'words' is not a heading or a '- ' note");
  }

  TEST(
    FafNotes,
    TheFilesForFafSayTheSame
  )
  {
    const notes::FafFile file = notes::ReadFafFile(
      "# Summary\n\n## Performance\n\n- Big \"games\" run \xC3\xA0 la carte.\n\n# All changes since 2026.12.004\n\n"
      "## Speed\n\n- Big games run faster.\n- Replays load sooner.\n"
    );
    EXPECT_EQ(notes::CountOf(file.summary), 1u);
    EXPECT_EQ(notes::CountOf(file.details), 2u);
    EXPECT_EQ(
      notes::FafJson("2026.12.005", "https://page", file),
      R"({
  "schema": 1,
  "tag": "2026.12.005",
  "previous": "2026.12.004",
  "release_url": "https://page",
  "summary": [
    {
      "category": "Performance",
      "notes": [
        "Big \"games\" run )"
      "\xC3\xA0"
      R"( la carte."
      ]
    }
  ],
  "details": [
    {
      "heading": "Speed",
      "notes": [
        "Big games run faster.",
        "Replays load sooner."
      ]
    }
  ]
}
)"
    );
    EXPECT_EQ(
      notes::FafPage("2026.12.005", "https://page", file),
      "## Engine 2026.12.005\n\n### Performance\n\n- Big \"games\" run \xC3\xA0 la carte.\n\n"
      "<details><summary>All changes since 2026.12.004</summary>\n\n#### Speed\n\n- Big games run faster.\n"
      "- Replays load sooner.\n\n</details>\n\nRelease: https://page\n"
    );
    const notes::FafFile empty = notes::ReadFafFile("# Summary\n\n# All changes\n");
    EXPECT_TRUE(notes::FafJson("1", "p", empty).contains("\"previous\": null,"));
    EXPECT_TRUE(notes::FafJson("1", "p", empty).ends_with("\"summary\": [],\n  \"details\": []\n}\n"));
    EXPECT_EQ(notes::FafPage("1", "p", empty), "## Engine 1\n\nNo changes for FAF's players.\n");
  }
} // namespace

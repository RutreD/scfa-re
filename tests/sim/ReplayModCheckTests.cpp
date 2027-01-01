// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include <algorithm>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include <gtest/gtest.h>

#include "headless/ReplayModCheck.h"

// Added in our engine implementation: a replay is played only with the mod versions it was recorded with.

namespace
{
  using scfa::headless::MODCHECK_Differences;
  using scfa::headless::MODCHECK_UidOf;
  using scfa::headless::SReplayMod;

  constexpr const char* kRecordedUid = "fnewm028-v294-55b4-92b6-64398e7ge43f";
  constexpr const char* kOtherUid = "fnewm028-v293-55b4-92b6-64398e7ge43f";

  [[nodiscard]] std::string ModInfo(
    const std::string& uid,
    const int version
  )
  {
    return "name = \"M28AI\"\nuid = \"" + uid + "\"\nversion = " + std::to_string(version) +
      "\ndescription = \"An AI\"\nui_only = false\n";
  }

  /**
   * The mod folders of one machine: location -> mod_info.lua text.
   */
  [[nodiscard]] scfa::headless::ModInfoReader Folders(
    std::map<std::string, std::string> folders
  )
  {
    return [folders = std::move(folders)](const std::string& location, std::string& text) {
      const auto found = folders.find(location);
      if (found == folders.end()) {
        return false;
      }
      text = found->second;
      return true;
    };
  }

  const std::vector<SReplayMod> kRecorded{{"M28AI", kRecordedUid, "294", "/mods/m28ai"}};
} // namespace

TEST(
  ReplayModCheck,
  TheRecordedVersionInItsFolderIsAccepted
)
{
  EXPECT_EQ(MODCHECK_Differences(kRecorded, Folders({{"/mods/m28ai", ModInfo(kRecordedUid, 294)}})), "");
}

TEST(
  ReplayModCheck,
  AnotherVersionInTheFolderIsNamedWithBothUids
)
{
  const std::string report = MODCHECK_Differences(kRecorded, Folders({{"/mods/m28ai", ModInfo(kOtherUid, 293)}}));

  EXPECT_NE(report.find("mod M28AI"), std::string::npos) << report;
  EXPECT_NE(report.find("version 294"), std::string::npos) << report;
  EXPECT_NE(report.find(kRecordedUid), std::string::npos) << report;
  EXPECT_NE(report.find(std::string("/mods/m28ai holds uid ") + kOtherUid), std::string::npos) << report;
}

TEST(
  ReplayModCheck,
  AMissingFolderIsReported
)
{
  const std::string report = MODCHECK_Differences(kRecorded, Folders({}));

  EXPECT_NE(report.find("/mods/m28ai has no mod_info.lua"), std::string::npos) << report;
}

TEST(
  ReplayModCheck,
  EveryDifferingModGetsItsOwnLine
)
{
  const std::vector<SReplayMod> recorded{
    {"M28AI", kRecordedUid, "294", "/mods/m28ai"},
    {"Rings", "rings-1", "1", "/mods/rings"},
    {"Gone", "gone-7", "7", "/mods/gone"},
  };
  const std::string report = MODCHECK_Differences(
    recorded, Folders({{"/mods/m28ai", ModInfo(kOtherUid, 293)}, {"/mods/rings", ModInfo("rings-1", 1)}})
  );

  EXPECT_EQ(std::count(report.begin(), report.end(), '\n'), 2) << report;
  EXPECT_NE(report.find("mod M28AI"), std::string::npos) << report;
  EXPECT_NE(report.find("mod Gone"), std::string::npos) << report;
  EXPECT_EQ(report.find("mod Rings"), std::string::npos) << report;
}

TEST(
  ReplayModCheck,
  AUidThatDiffersOnlyInLetterCaseIsTheSameMod
)
{
  const std::vector<SReplayMod> recorded{{"Rings", "ABCD-ef01", "1", "/mods/rings"}};

  EXPECT_EQ(MODCHECK_Differences(recorded, Folders({{"/mods/rings", ModInfo("abcd-EF01", 1)}})), "");
}

TEST(
  ReplayModCheck,
  AModRecordedWithoutUidOrFolderIsNotCompared
)
{
  const std::vector<SReplayMod> recorded{{"NoUid", "", "1", "/mods/nouid"}, {"NoFolder", "x-1", "1", ""}};

  EXPECT_EQ(MODCHECK_Differences(recorded, Folders({})), "");
}

TEST(
  ReplayModCheck,
  AFolderWhoseUidCannotBeReadIsNotRefused
)
{
  EXPECT_EQ(MODCHECK_Differences(kRecorded, Folders({{"/mods/m28ai", "name = \"M28AI\"\n"}})), "");
  EXPECT_EQ(MODCHECK_Differences(kRecorded, Folders({{"/mods/m28ai", "uid = MakeUid()\n"}})), "");
}

TEST(
  ReplayModCheck,
  TheUidIsReadAsLuaWouldAssignIt
)
{
  EXPECT_EQ(MODCHECK_UidOf("uid = \"a-1\"\n"), "a-1");
  EXPECT_EQ(MODCHECK_UidOf("\xEF\xBB\xBFname = 'x'\r\n  uid='b-2'\r\nversion = 3\r\n"), "b-2");
  EXPECT_EQ(MODCHECK_UidOf("name = \"x\"\nuid\t=\t\"c-3\" -- the id\n"), "c-3");
  // The last top-level assignment is the one in effect.
  EXPECT_EQ(MODCHECK_UidOf("uid = \"old\"\nuid = \"new\"\n"), "new");
  EXPECT_EQ(MODCHECK_UidOf("name = \"x\"\n"), "");
  EXPECT_EQ(MODCHECK_UidOf(""), "");
  EXPECT_EQ(MODCHECK_UidOf("uid = \"unfinished\n"), "");
  EXPECT_EQ(MODCHECK_UidOf("guid = \"no\"\nuidx = \"no\"\ninfo.uid = \"no\"\n"), "");
  // Lua needs no line of its own for an assignment, nor one line for it.
  EXPECT_EQ(MODCHECK_UidOf("name = \"x\" uid = \"d-4\" version = 1\n"), "d-4");
  EXPECT_EQ(MODCHECK_UidOf("name = \"x\"; uid\n  =\n  \"e-5\"\n"), "e-5");
}

TEST(
  ReplayModCheck,
  AUidInsideACommentAStringOrATableIsNotTheMods
)
{
  EXPECT_EQ(MODCHECK_UidOf("-- uid = \"commented\"\nuid = \"real\"\n"), "real");
  EXPECT_EQ(MODCHECK_UidOf("uid = \"real\"\n--[[\nuid = \"block\"\n]]\n"), "real");
  EXPECT_EQ(MODCHECK_UidOf("uid = \"real\"\ndescription = [[\nuid = \"text\"\n]]\n"), "real");
  EXPECT_EQ(MODCHECK_UidOf("uid = \"real\"\n--[[ a [[ nested ]]\nuid = \"block\"\n]]\n"), "real");
  EXPECT_EQ(MODCHECK_UidOf("uid = \"real\"\nrequires = {\n  uid = \"nested\",\n}\n"), "real");
  // A line comment that only mentions a long bracket opens none.
  EXPECT_EQ(MODCHECK_UidOf("-- see [[ the wiki\nuid = \"real\"\n"), "real");
  // Nor does one inside a quoted string, or a quote inside a comment.
  EXPECT_EQ(MODCHECK_UidOf("description = \"use [[ and -- freely\"\nuid = \"real\"\n"), "real");
  EXPECT_EQ(MODCHECK_UidOf("-- don't stop here\nuid = \"real\"\n"), "real");
  EXPECT_EQ(MODCHECK_UidOf("description = \"a \\\" quote\"\nuid = \"real\"\n"), "real");
}

TEST(
  ReplayModCheck,
  BrokenTextEndsWithoutAUid
)
{
  for (const char* const text :
       {"[[",
        "--[[",
        "\"\\",
        "'",
        "u",
        "uid",
        "uid =",
        "uid = ",
        "uid = \"",
        "uid = '\\",
        "{{{{",
        "}}}}",
        "--",
        "-",
        "["}) {
    EXPECT_EQ(MODCHECK_UidOf(text), "") << text;
  }
  // A zero byte is text like any other, in the file and in the uid.
  EXPECT_EQ(MODCHECK_UidOf(std::string_view("uid = \"a\0b\"\n", 12)), std::string("a\0b", 3));
}

TEST(
  ReplayModCheck,
  TheUidOfAModInfoAsModsPublishThemIsRead
)
{
  // The shape of a published mod's file: the other kind of quote and a URL inside a string, empty tables after it.
  const std::string text =
    "name = \"Example AI\"\nuid = \"example0-v328-55b4-92b6-64398e7ge43f\"\nversion = 328\n"
    "copyright = \"CC BY-NC-SA 4.0 Deed\"\n"
    "description = \"An AI. Customise it with the 'Example prefix' game options -- see "
    "https://example.org/topic/1/devlog-v1\"\n"
    "author = \"someone\"\nurl = \"\"\nicon = \"/mods/ExampleAI/icon.jpg\"\nselectable = true\nenabled = true\n"
    "exclusive = false\nui_only = false\nrequires = { }\nrequiresNames = { }\nconflicts = { }\nbefore = { }\n"
    "after = { }\n";

  EXPECT_EQ(MODCHECK_UidOf(text), "example0-v328-55b4-92b6-64398e7ge43f");
  EXPECT_EQ(
    MODCHECK_Differences(
      {{"Example AI", "example0-v328-55b4-92b6-64398e7ge43f", "328", "/mods/exampleai"}},
      Folders({{"/mods/exampleai", text}})
    ),
    ""
  );
}

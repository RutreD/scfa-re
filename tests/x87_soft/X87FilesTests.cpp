// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Engine addition (#262): what the recorders of tests/x87_reference compute for hours is written whole or not at all
// (tools/x87-oracle/X87Files.h). The files are in memory: these tests write nothing to a disk.

#include "X87Cases.h"
#include "X87Files.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

using namespace x87_reference;

namespace
{
  using Texts = std::vector<std::string>;

  /**
   * Files in memory, with the failures a disk can have.
   */
  class MemoryFiles final : public Files
  {
  public:
    std::map<std::string, std::string> files;
    std::set<std::string> folders;
    std::size_t room = 1'000'000; ///< bytes that still fit
    bool refusesNewFiles = false;
    bool failsToClose = false;
    bool failsToRename = false;

    bool Create(
      const std::string& name
    ) override
    {
      EXPECT_TRUE(mOpen.empty()) << mOpen << " was not closed";
      if (refusesNewFiles || files.contains(name) || folders.contains(name)) {
        return false;
      }
      files[name] = "";
      mOpen = name;
      return true;
    }

    std::size_t Append(
      const std::string_view text
    ) override
    {
      const std::size_t taken = std::min(room, text.size());
      files.at(mOpen) += text.substr(0, taken);
      room -= taken;
      return taken;
    }

    bool Close() override
    {
      EXPECT_FALSE(mOpen.empty());
      mOpen.clear();
      return !failsToClose;
    }

    std::string Rename(
      const std::string& from,
      const std::string& to
    ) override
    {
      EXPECT_TRUE(mOpen.empty()) << "an open file has no complete text";
      if (failsToRename || folders.contains(to)) {
        return "refused";
      }
      files[to] = files.at(from);
      files.erase(from);
      return "";
    }

    bool Remove(
      const std::string& name
    ) override
    {
      EXPECT_NE(mOpen, name) << "Windows removes no open file";
      return files.erase(name) == 1;
    }

    bool IsFolder(
      const std::string& path
    ) override
    {
      return folders.contains(path);
    }

  private:
    std::string mOpen;
  };

  const std::map<std::string, std::string> kOld{{"digests.txt", "old"}};
} // namespace

TEST(
  X87Files,
  ACompleteTextTakesTheName
)
{
  MemoryFiles disk;
  EXPECT_TRUE(WriteFile(disk, "digests.txt", "old"));
  EXPECT_EQ(disk.files, kOld);
  EXPECT_TRUE(WriteFile(disk, "digests.txt", "new"));
  EXPECT_EQ(disk.files, (std::map<std::string, std::string>{{"digests.txt", "new"}}));
}

TEST(
  X87Files,
  AFailureKeepsTheOldFileAndNothingElse
)
{
  MemoryFiles full;
  full.files = kOld;
  full.room = 2;
  EXPECT_FALSE(WriteFile(full, "digests.txt", "new"));
  EXPECT_EQ(full.files, kOld);

  MemoryFiles failsLate;
  failsLate.files = kOld;
  failsLate.failsToClose = true;
  EXPECT_FALSE(WriteFile(failsLate, "digests.txt", "new"));
  EXPECT_EQ(failsLate.files, kOld);

  MemoryFiles closed;
  closed.files = kOld;
  closed.refusesNewFiles = true;
  EXPECT_FALSE(WriteFile(closed, "digests.txt", "new"));
  EXPECT_FALSE(WriteFile(closed, "", "new"));
  EXPECT_EQ(closed.files, kOld);
}

TEST(
  X87Files,
  ACompleteTextThatCannotTakeTheNameIsKept
)
{
  MemoryFiles disk;
  disk.files = kOld;
  disk.failsToRename = true;
  EXPECT_FALSE(WriteFile(disk, "digests.txt", "new"));
  EXPECT_EQ(disk.files.at("digests.txt"), "old");
  ASSERT_EQ(disk.files.size(), 2u);
  const auto kept = std::ranges::find_if(disk.files, [](const auto& file) {
    return file.first != "digests.txt";
  });
  EXPECT_TRUE(kept->first.starts_with("digests.txt.") && kept->first.ends_with(".unfinished")) << kept->first;
  EXPECT_EQ(kept->second, "new");
}

TEST(
  X87Files,
  AskingLeavesEverythingAsItWas
)
{
  MemoryFiles disk;
  disk.files = kOld;
  disk.folders = {"taken"};
  EXPECT_TRUE(CanWriteFile(disk, "digests.txt"));
  EXPECT_TRUE(CanWriteFile(disk, "another.txt"));
  EXPECT_FALSE(CanWriteFile(disk, "taken"));
  EXPECT_FALSE(CanWriteFile(disk, ""));
  disk.refusesNewFiles = true;
  EXPECT_FALSE(CanWriteFile(disk, "digests.txt"));
  EXPECT_EQ(disk.files, kOld);
}

TEST(
  X87Files,
  NothingIsComputedForAFileThatCannotBeWritten
)
{
  MemoryFiles disk;
  disk.folders = {"taken"};
  int computed = 0;
  const auto compute = [&] {
    ++computed;
    return std::optional(Texts{"a", "b"});
  };
  EXPECT_EQ(WriteComputed(disk, {"first", "taken"}, compute), 1);
  EXPECT_EQ(WriteComputed(disk, {"taken", "second"}, compute), 1);
  EXPECT_EQ(computed, 0);
  EXPECT_TRUE(disk.files.empty());

  EXPECT_EQ(WriteComputed(disk, {"first", "second"}, compute), 0);
  EXPECT_EQ(computed, 1);
  EXPECT_EQ(disk.files, (std::map<std::string, std::string>{{"first", "a"}, {"second", "b"}}));
}

TEST(
  X87Files,
  WhatWasComputedIsWrittenAsFarAsItCanBe
)
{
  MemoryFiles disk;
  const auto fillsTheDisk = [&] {
    disk.room = 1;
    return std::optional(Texts{"too long", "b"});
  };
  EXPECT_EQ(WriteComputed(disk, {"first", "second"}, fillsTheDisk), 1);
  EXPECT_FALSE(disk.files.contains("first"));

  MemoryFiles other;
  other.files = kOld;
  const auto takesTheFirstName = [&] {
    other.folders = {"first"};
    return std::optional(Texts{"a", "b"});
  };
  EXPECT_EQ(WriteComputed(other, {"first", "digests.txt"}, takesTheFirstName), 1);
  EXPECT_EQ(other.files.at("digests.txt"), "b") << "one file that fails must not cost the other";

  other.files = kOld;
  other.folders.clear();
  EXPECT_EQ(
    WriteComputed(
      other,
      {"digests.txt"},
      [] {
    return std::optional<Texts>();
  }
    ),
    2
  );
  EXPECT_EQ(other.files, kOld);
}

TEST(
  X87Files,
  ARehearsalReplacesNoRecordingAndIsMarked
)
{
  EXPECT_EQ(ResultPath("folder", "digests-sinf", false), "folder/digests-sinf.txt");
  EXPECT_EQ(ResultPath("folder", "digests-sinf", true), "folder/rehearsal-digests-sinf.txt");
  EXPECT_EQ(ResultMark(false), "");
  std::string error;
  EXPECT_FALSE(ParseDigests(ResultMark(true), error));
  EXPECT_FALSE(ParseHardCases(ResultMark(true), error));

  MemoryFiles disk;
  disk.files = {{"folder/hard-cases.txt", "Intel's"}};
  const auto compute = [] {
    return std::optional(Texts{"list", "cases"});
  };
  const std::vector<std::string> names = {"mismatches", "hard-cases"};
  EXPECT_EQ(WriteResults(disk, "folder", names, true, compute), 0);
  EXPECT_EQ(
    disk.files,
    (std::map<std::string, std::string>{
      {"folder/hard-cases.txt", "Intel's"},
      {"folder/rehearsal-hard-cases.txt", ResultMark(true) + "cases"},
      {"folder/rehearsal-mismatches.txt", ResultMark(true) + "list"}
    })
  );
  EXPECT_EQ(WriteResults(disk, "folder", names, false, compute), 0);
  EXPECT_EQ(disk.files.at("folder/hard-cases.txt"), "cases");

  // Not the root of the disk.
  const auto before = disk.files;
  EXPECT_EQ(WriteResults(disk, "", names, false, compute), 1);
  EXPECT_EQ(disk.files, before);
}

// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "adapters/outbound/tree/DiskTree.h"
#include "adapters/outbound/tree/FileState.h"
#include "temporary-folder/TemporaryFolder.h"

#include <gtest/gtest.h>

#include <sstream>

using namespace architecture_guard;

namespace
{
  std::vector<std::string> NamesIn(
    const std::string& text
  )
  {
    std::istringstream names(text);
    return NamesFrom(names);
  }
} // namespace

TEST(
  ArchitectureGuardDiskTree,
  TakesTheNamesAsGitWritesThem
)
{
  using namespace std::string_literals;
  EXPECT_EQ(NamesIn("b\0a b\0b\0c\nd\0"s), (std::vector<std::string>{"a b", "b", "c\nd"}));
  EXPECT_EQ(NamesIn(""), std::vector<std::string>{});
  EXPECT_THROW(NamesIn("a\0b"s), std::runtime_error) << "whoever wrote it was stopped";
}

TEST(
  ArchitectureGuardDiskTree,
  TellsAFileFromWhatIsNone
)
{
  const TemporaryFolder folder;
  const std::string name = "a/\xc3\xa4.h"; // a name with a letter outside ASCII, as git writes it
  folder.Write("a/\xc3\xa4.h", "int a;\r\n");
  DiskTree tree(folder.Path(), {name});
  EXPECT_EQ(tree.Names(), std::vector<std::string>{name});
  EXPECT_EQ(tree.Look(name).kind, FileKind::Plain);
  EXPECT_EQ(tree.Text(name), "int a;\r\n");
  EXPECT_EQ(tree.Look("a").kind, FileKind::Link) << "a folder, as a project inside the project is one";
  EXPECT_EQ(tree.Look("b").kind, FileKind::Gone);
  EXPECT_EQ(tree.Text("b"), std::nullopt);
}

TEST(
  ArchitectureGuardFileState,
  IsAnotherOneWhenAnyMarkDiffers
)
{
  const FileMarks marks{"1.2", 6, 100, FileTime(std::chrono::seconds(1000))};
  constexpr FileTime kLater(std::chrono::hours(1));
  // The binding names each mark: one that is added has to be added here.
  const auto differs = [&](auto change) {
    auto other = marks;
    auto& [place, size, written, changed] = other;
    change(place, size, written, changed);
    return StateFrom(other, kLater) != StateFrom(marks, kLater);
  };
  EXPECT_FALSE(differs([](auto&...) {}));
  EXPECT_TRUE(differs([](auto& place, auto&...) {
    place = "1.3";
  }));
  EXPECT_TRUE(differs([](auto&, auto& size, auto&...) {
    ++size;
  }));
  EXPECT_TRUE(differs([](auto&, auto&, auto& written, auto&) {
    ++written;
  }));
  EXPECT_TRUE(differs([](auto&, auto&, auto&, auto& changed) {
    changed += FileTime::duration(1);
  }));
}

TEST(
  ArchitectureGuardFileState,
  IsUnknownUntilTheClockHasMovedOnAfterTheChange
)
{
  const FileMarks marks{"1.2", 6, 100, FileTime(std::chrono::seconds(1000))};
  EXPECT_EQ(StateFrom(marks, marks.changed), "");
  EXPECT_EQ(StateFrom(marks, marks.changed + kRest), "");
  EXPECT_NE(StateFrom(marks, marks.changed + kRest + FileTime::duration(1)), "");
}

TEST(
  ArchitectureGuardFileState,
  HasTheMarksOfAFileFromTheSystem
)
{
  const TemporaryFolder folder;
  const auto file = folder.Write("a.h", "int a;");
  const auto first = MarksOf(file);
  const auto other = MarksOf(folder.Write("b.h", "int a;"));
  ASSERT_TRUE(first && other);
  EXPECT_NE(first->place, other->place);
  EXPECT_EQ(first->size, 6);

  // Whoever writes a file and puts an old time back does not reach the time of the change.
  const auto old = std::filesystem::last_write_time(file) - std::chrono::years(10);
  std::filesystem::last_write_time(file, old);
  const auto after = MarksOf(file);
  std::filesystem::last_write_time(file, old + std::chrono::hours(1));
  const auto again = MarksOf(file);
  ASSERT_TRUE(after && again);
  EXPECT_EQ(after->place, first->place);
  EXPECT_NE(after->written, first->written);
  EXPECT_NE(after->written, again->written);
  EXPECT_GE(after->changed, first->changed);

  EXPECT_FALSE(MarksOf(folder.Path() / "c.h"));
  EXPECT_FALSE(MarksOf(folder.Path()));
  EXPECT_EQ(StateOfFile(folder.Path() / "c.h"), "");
}

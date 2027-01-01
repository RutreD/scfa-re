// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "core/facts/kinds/includes/IncludeFact.h"
#include "core/facts/kinds/words/WordFact.h"
#include "core/facts/table/FactTable.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <limits>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

using namespace architecture_guard;

namespace
{
  /**
   * The cells come from a table of the same pool.
   */
  class SameNames final : public CountedNames
  {
    Name Named(
      const FactCell number
    ) override
    {
      return Name{number};
    }
  };
} // namespace

TEST(
  ArchitectureGuardFacts,
  AFileKeepsItsFactsTogetherWhateverTheOrder
)
{
  NamePool names;
  FactShelf shelf;
  auto& table = shelf.Table<WordFact>();
  const FileId one{1};
  const FileId two{2};
  for (int line = 1; line <= 40; ++line) {
    table.Add(line % 2 ? one : two, {names.Keep("word"), line, false});
  }
  ASSERT_EQ(shelf.Of<WordFact>(one).size(), 20u);
  ASSERT_EQ(shelf.Of<WordFact>(two).size(), 20u);
  for (int at = 0; at < 20; ++at) {
    EXPECT_EQ(shelf.Of<WordFact>(one)[at].line, 2 * at + 1);
    EXPECT_EQ(shelf.Of<WordFact>(two)[at].line, 2 * at + 2);
  }
  EXPECT_TRUE(shelf.Of<WordFact>(FileId{0}).empty());
  EXPECT_TRUE(shelf.Of<WordFact>(FileId{3}).empty());
  EXPECT_TRUE(shelf.Of<IncludeFact>(one).empty());
  EXPECT_EQ(shelf.Kinds(), 1u);
}

TEST(
  ArchitectureGuardFacts,
  ATableGivesAndTakesItsFactsAsNumbers
)
{
  NamePool names;
  names.Keep("another word");
  FactShelf shelf;
  shelf.Table<IncludeFact>().Add(FileId{0}, {names.Keep("a/b.h"), -7});
  std::vector<FactCell> cells;
  shelf.At(0).Write(FileId{0}, cells);
  ASSERT_EQ(cells.size(), 3U);

  SameNames same;
  FactTable<IncludeFact> table;
  table.Take(FileId{4}, cells, same);
  ASSERT_EQ(table.Of(FileId{4}).size(), 1U);
  EXPECT_EQ(names.Spelled(table.Of(FileId{4})[0].path), "a/b.h");
  EXPECT_EQ(table.Of(FileId{4})[0].line, -7);

  EXPECT_TRUE(table.Fits(cells, names.Size()));
  EXPECT_TRUE(table.Fits({}, 0)) << "no fact at all";
  EXPECT_FALSE(table.Fits(cells, 1)) << "a name that nobody counts";
  EXPECT_FALSE(table.Fits(std::span(cells).first(2), names.Size())) << "a fact that is cut";
  cells.insert(cells.end(), {0, 1, 2});
  EXPECT_FALSE(table.Fits(cells, names.Size())) << "a second fact, whose yes-or-no is neither";
}

namespace
{
  /**
   * A fact with a field of each kind of number, among them the widest.
   */
  struct NumbersFact
  {
    static constexpr std::string_view kKind = "numbers";

    std::uint64_t most;
    std::int64_t least;
    std::uint8_t small;
    bool said;

    auto Fields()
    {
      return std::tie(most, least, small, said);
    }
  };
} // namespace

TEST(
  ArchitectureGuardFacts,
  ANumberKeepsItsWidth
)
{
  using Most = std::numeric_limits<std::uint64_t>;
  using Least = std::numeric_limits<std::int64_t>;
  FactTable<NumbersFact> table;
  table.Add(FileId{0}, {Most::max(), Least::min(), 255, true});
  std::vector<FactCell> cells;
  table.Write(FileId{0}, cells);
  ASSERT_EQ(cells.size(), 6U) << "two for each number of 64 bits";
  ASSERT_TRUE(table.Fits(cells, 0));
  SameNames same;
  table.Take(FileId{1}, cells, same);
  EXPECT_EQ(table.Of(FileId{1})[0].most, Most::max());
  EXPECT_EQ(table.Of(FileId{1})[0].least, Least::min());
  EXPECT_EQ(table.Of(FileId{1})[0].small, 255);
  EXPECT_TRUE(table.Of(FileId{1})[0].said);
  EXPECT_FALSE(table.Fits(std::vector<FactCell>{0, 0, 0, 0, 256, 0}, 0)) << "wider than its field";
  EXPECT_FALSE(table.Fits(std::vector<FactCell>{0, 0, 0, 0, 0, 2}, 0)) << "neither yes nor no";

  // What a table could not give back as it was does not compile.
  static_assert(IsFieldOfAFact<Name> && IsFieldOfAFact<bool> && IsFieldOfAFact<int> && IsFieldOfAFact<std::uint64_t>);
  static_assert(!IsFieldOfAFact<double> && !IsFieldOfAFact<const char*> && !IsFieldOfAFact<std::string_view>);
  static_assert(!IsFieldOfAFact<FileId> && !IsFieldOfAFact<std::string>);
}

namespace
{
  /**
   * Two kinds that somebody gave one name, as somebody does who copies a kind to begin another.
   */
  struct FirstOfTwoFact
  {
    static constexpr std::string_view kKind = "one name";
    int line;
    auto Fields()
    {
      return std::tie(line);
    }
  };

  struct SecondOfTwoFact
  {
    static constexpr std::string_view kKind = "one name";
    bool said;
    auto Fields()
    {
      return std::tie(said);
    }
  };
} // namespace

TEST(
  ArchitectureGuardFacts,
  TwoKindsCannotHaveOneName
)
{
  FactShelf shelf;
  shelf.Table<FirstOfTwoFact>().Add(FileId{0}, {1});
  EXPECT_THROW(shelf.Table<SecondOfTwoFact>(), std::logic_error);
  EXPECT_THROW(shelf.Of<SecondOfTwoFact>(FileId{0}), std::logic_error);
  EXPECT_EQ(shelf.Of<FirstOfTwoFact>(FileId{0}).size(), 1U);
}

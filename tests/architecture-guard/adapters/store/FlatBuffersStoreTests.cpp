// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "adapters/outbound/store/FlatBuffersStore.h"
#include "adapters/outbound/store/StoredBytesOnDisk.h"
#include "core/facts/kinds/includes/IncludeFact.h"
#include "core/facts/kinds/words/WordFact.h"
#include "project-in-memory/BytesInMemory.h"
#include "temporary-folder/TemporaryFolder.h"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <iterator>
#include <utility>
#include <vector>

using namespace architecture_guard;

namespace
{
  const KeptFile kFirst{"a b.h", "state 1", FileId{0}};
  const KeptFile kSecond{"c.h", "state 2", FileId{1}};

  struct Facts
  {
    Facts()
    {
      shelf.Table<IncludeFact>();
      shelf.Table<WordFact>();
    }

    NamePool names;
    FactShelf shelf;
  };

  void KeepTwo(
    StoredBytes& place,
    const std::string& program = "program 1",
    const std::string_view word = "a word"
  )
  {
    Facts facts;
    facts.shelf.Table<IncludeFact>().Add(kFirst.id, {facts.names.Keep(""), 7});
    facts.shelf.Table<WordFact>().Add(kFirst.id, {facts.names.Keep(word), 9, true});
    FlatBuffersStore(place, program).Keep(std::vector{kFirst, kSecond}, facts.names, facts.shelf);
  }

  /**
   * Whether the first file comes back; when it does, it must be whole.
   */
  bool ComesBack(
    StoredBytes& place,
    const std::string& program = "program 1"
  )
  {
    Facts facts;
    FlatBuffersStore store(place, program);
    const KeptFile now{kFirst.path, kFirst.state, FileId{5}}; // another run, another number
    if (!store.Open(facts.names, facts.shelf)->Recall(now)) {
      return false;
    }
    EXPECT_EQ(facts.shelf.Of<IncludeFact>(now.id).size(), 1U);
    EXPECT_EQ(facts.names.Spelled(facts.shelf.Of<IncludeFact>(now.id)[0].path), "");
    EXPECT_EQ(facts.shelf.Of<IncludeFact>(now.id)[0].line, 7);
    EXPECT_EQ(facts.shelf.Of<WordFact>(now.id).size(), 1U);
    EXPECT_EQ(facts.names.Spelled(facts.shelf.Of<WordFact>(now.id)[0].word), "a word");
    EXPECT_TRUE(facts.shelf.Of<WordFact>(now.id)[0].text);
    return true;
  }

  /**
   * `text` with the digest that its bytes have now, as somebody would write it who means to.
   */
  std::string Sealed(
    std::string text
  )
  {
    // The root is a number at the start, its row of offsets lies before it, and the digest is its first field.
    const auto number = [&](const std::size_t at, const std::size_t size) {
      std::uint32_t value = 0;
      std::memcpy(&value, text.data() + at, size);
      return value;
    };
    const auto root = number(0, 4);
    const auto digest = root + number(root - number(root, 4) + 4, 2);
    std::uint64_t value = 0xcbf29ce484222325;
    text.replace(digest, sizeof(value), sizeof(value), '\0');
    for (const char sign : text) {
      value = (value ^ static_cast<unsigned char>(sign)) * 0x100000001b3;
    }
    std::memcpy(text.data() + digest, &value, sizeof(value));
    return text;
  }
} // namespace

TEST(
  ArchitectureGuardStore,
  GivesBackTheFactsOfAFileThatIsAsItWas
)
{
  BytesInMemory place;
  EXPECT_FALSE(ComesBack(place)) << "nothing kept yet";
  KeepTwo(place);
  EXPECT_TRUE(ComesBack(place));
  EXPECT_FALSE(ComesBack(place, "program 2")) << "another program may read other facts";

  Facts facts;
  FlatBuffersStore store(place, "program 1");
  EXPECT_TRUE(store.Open(facts.names, facts.shelf)->Recall(kSecond)) << "a file without facts is known too";
  EXPECT_FALSE(store.Open(facts.names, facts.shelf)->Recall({kFirst.path, "state 3", FileId{0}}));
  EXPECT_FALSE(store.Open(facts.names, facts.shelf)->Recall({"d.h", kFirst.state, FileId{0}}));
}

TEST(
  ArchitectureGuardStore,
  GivesBackNothingFromAFileThatIsNotWhole
)
{
  BytesInMemory place;
  KeepTwo(place);
  const auto whole = place.bytes;
  for (std::size_t length = 0; length < whole.size(); ++length) {
    place.bytes = whole.substr(0, length);
    EXPECT_FALSE(ComesBack(place)) << "cut after " << length;
  }
  place.bytes = whole;
  EXPECT_TRUE(ComesBack(place));
}

TEST(
  ArchitectureGuardStore,
  KeepsFactsInAFileAndNothingBesideIt
)
{
  const TemporaryFolder folder;
  StoredBytesOnDisk file(folder.Path() / "facts");
  EXPECT_FALSE(ComesBack(file)) << "no file yet";
  KeepTwo(file, "program 0");
  KeepTwo(file); // in place of the first
  EXPECT_TRUE(ComesBack(file));
  EXPECT_TRUE(file.Read(1).All().empty()) << "more than somebody wants to have";
  StoredBytesOnDisk nowhere(folder.Path() / "no such folder" / "facts");
  KeepTwo(nowhere);
  EXPECT_FALSE(ComesBack(nowhere));
  EXPECT_EQ(std::distance(std::filesystem::directory_iterator(folder.Path()), {}), 1);
}

TEST(
  ArchitectureGuardStore,
  GivesBackNothingWhenOneFactIsOfNoKindOnTheShelf
)
{
  BytesInMemory place;
  KeepTwo(place);
  NamePool names;
  FactShelf shelf;
  shelf.Table<IncludeFact>(); // and none for words
  FlatBuffersStore store(place, "program 1");
  EXPECT_FALSE(store.Open(names, shelf)->Recall(kSecond)) << "though this file has no such fact";
  EXPECT_FALSE(store.Open(names, shelf)->Recall(kFirst));
  EXPECT_TRUE(shelf.Of<IncludeFact>(kFirst.id).empty()) << "nothing half taken stays";
}

TEST(
  ArchitectureGuardStore,
  GivesBackEachTextAsItWas
)
{
  BytesInMemory place;
  for (const std::string_view word :
       {std::string_view("two\nlines"), std::string_view("two\x1f cells"), std::string_view("a\0b", 3)}) {
    KeepTwo(place, "program 1", word);
    Facts facts;
    FlatBuffersStore store(place, "program 1");
    ASSERT_TRUE(store.Open(facts.names, facts.shelf)->Recall(kFirst));
    EXPECT_EQ(facts.names.Spelled(facts.shelf.Of<WordFact>(kFirst.id)[0].word), word);
  }
}

TEST(
  ArchitectureGuardStore,
  GivesBackNothingFromAFileWithAnotherByte
)
{
  BytesInMemory place;
  KeepTwo(place);
  const auto whole = place.bytes;
  EXPECT_EQ(Sealed(whole), whole) << "the digest of these tests is that of the store";
  for (std::size_t at = 0; at < whole.size(); ++at) {
    auto text = whole;
    text[at] ^= 1;
    place.bytes = text;
    Facts facts;
    FlatBuffersStore store(place, "program 1");
    EXPECT_FALSE(store.Open(facts.names, facts.shelf)->Recall(kFirst)) << at;
    EXPECT_FALSE(store.Open(facts.names, facts.shelf)->Recall(kSecond)) << at;
  }
  place.bytes = whole + std::string(1, '\0');
  EXPECT_FALSE(ComesBack(place)) << "something behind the end";
  place.bytes = whole;
  EXPECT_TRUE(ComesBack(place));
}

TEST(
  ArchitectureGuardStore,
  GivesBackNothingFromAnotherVersionOfTheSchema
)
{
  BytesInMemory place;
  KeepTwo(place);
  auto text = place.bytes;
  ASSERT_EQ(text.substr(4, 3), "AGF") << "where FlatBuffers has the identifier of a schema";
  ++text[7];
  place.bytes = Sealed(text);
  EXPECT_FALSE(ComesBack(place));
}

/**
 * The digest is right in each case, so that nothing but the verifier and the look at the facts can refuse.
 */
TEST(
  ArchitectureGuardStore,
  ReadsNothingBesideAFileWhoseOffsetsAreWrong
)
{
  BytesInMemory place;
  KeepTwo(place);
  const auto whole = place.bytes;
  // What lies before leads to the digest: without it nobody could seal the file.
  const std::size_t behindTheRoot = static_cast<unsigned char>(whole[0]) + 4U;
  std::size_t refused = 0;
  for (std::size_t at = behindTheRoot; at < whole.size(); ++at) {
    for (const int sign : {0x00, 0x01, 0x7f, 0xff}) {
      auto text = whole;
      text[at] = static_cast<char>(sign);
      place.bytes = Sealed(text);
      Facts facts;
      FlatBuffersStore store(place, "program 1");
      refused += store.Open(facts.names, facts.shelf)->Recall(kFirst) ? 0U : 1U;
      for (const auto& fact : facts.shelf.Of<WordFact>(kFirst.id)) {
        EXPECT_LT(static_cast<std::size_t>(fact.word), facts.names.Size()) << at;
      }
    }
  }
  EXPECT_GT(refused, 0U);
}

TEST(
  ArchitectureGuardStore,
  GivesBackTextsWhereTheyLieInTheFile
)
{
  BytesInMemory place;
  Facts facts;
  for (const std::string_view word : {"one word", "another word"}) {
    facts.shelf.Table<WordFact>().Add(kFirst.id, {facts.names.Keep(word), 1, false});
  }
  facts.shelf.Table<WordFact>().Add(kSecond.id, {facts.names.Keep("of the second file"), 1, false});
  FlatBuffersStore(place, "program 1").Keep(std::vector{kFirst, kSecond}, facts.names, facts.shelf);
  const auto content = place.bytes;

  Facts again;
  FlatBuffersStore store(place, "program 1");
  ASSERT_TRUE(store.Open(again.names, again.shelf)->Recall(kFirst));
  EXPECT_EQ(again.names.Size(), 2U) << "a name that only another file says is not taken";
  const auto words = again.shelf.Of<WordFact>(kFirst.id);
  const auto one = again.names.Spelled(words[0].word);
  const auto another = again.names.Spelled(words[1].word);
  EXPECT_EQ(
    another.data() - one.data(),
    static_cast<std::ptrdiff_t>(content.find("another word")) - static_cast<std::ptrdiff_t>(content.find("one word"))
  ) << "a copy would lie elsewhere";
}

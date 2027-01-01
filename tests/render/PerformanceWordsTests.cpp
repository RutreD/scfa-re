// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The performance panel in the languages of the interface (src/moho/render/PerformanceWords.h, issue #1223).

#include <algorithm>
#include <format>
#include <fstream>
#include <functional>
#include <iterator>
#include <regex>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include <gtest/gtest.h>

#include "../CppText.h"
#include "moho/render/PerformanceReading.h"

namespace
{
  using namespace moho::perfpanel;

  std::vector<Word> All()
  {
    std::vector<Word> all(Labels().begin(), Labels().end());
    all.insert(all.end(), OtherWords().begin(), OtherWords().end());
    return all;
  }

  /**
   * The room a text takes, in letters: one of Chinese or Korean is as wide as two.
   */
  std::size_t WidthOf(
    const std::string& text
  )
  {
    std::size_t width = 0;
    for (const char c : text) {
      const auto byte = static_cast<unsigned char>(c);
      width += (byte & 0xC0u) == 0x80u ? 0U : byte >= 0xE3u ? 2U : 1U;
    }
    return width;
  }

  std::multiset<std::string> PlacesOf(
    const std::string& text
  )
  {
    static const std::regex place(R"(\{\d\})");
    std::multiset<std::string> places;
    for (std::sregex_iterator at(text.begin(), text.end(), place), end; at != end; ++at) {
      places.insert(at->str());
    }
    return places;
  }

  TEST(
    PerformanceWords,
    EachTextIsThereInEachLanguageWithItsNumbers
  )
  {
    std::set<std::string> known;
    for (const Word& word : All()) {
      EXPECT_TRUE(known.insert(word.english).second) << word.english << " is there twice";
      for (std::size_t index = 0; index < kLanguages.size(); ++index) {
        ASSERT_NE(word.texts[index], nullptr) << word.english << ": " << kLanguages[index];
        EXPECT_STRNE(word.texts[index], "") << word.english << ": " << kLanguages[index];
        EXPECT_EQ(PlacesOf(word.texts[index]), PlacesOf(word.english)) << word.texts[index];
      }
    }
  }

  using Lines = std::vector<std::string>;

  struct Asked
  {
    std::size_t texts = 0; ///< that a player reads
    Lines wrong;           ///< with their lines
  };

  /**
   * The texts of a C++ source that have no row in the table: they would stay English in every language.
   */
  Asked Untranslated(
    const std::string_view code
  )
  {
    static const std::set<std::string, std::less<>> known = [] {
      std::set<std::string, std::less<>> texts{"FPS", "CPU", "GPU", "RAM", "VRAM", "ms", "MB", "kB/s", "-", ""};
      for (const Word& word : All()) {
        texts.insert(word.english);
      }
      return texts;
    }();
    // A text with a word in it: two letters side by side, and no format of printf nor an include.
    static const std::regex word("[A-Za-z]{2}");
    static const std::regex other(R"(^[a-z0-9/]+\.h$|%[.0-9]*[a-z]|^moho/|^ ms$)", std::regex::icase);
    Asked asked;
    cpp_text::Reader reader(code);
    while (const auto piece = reader.Next()) {
      if (piece->kind == cpp_text::Kind::Open) {
        asked.wrong.push_back(std::format("{}: this never ends: {}", piece->line, piece->whole.substr(0, 40)));
      }
      const std::string_view text = piece->inside;
      if (
        piece->kind != cpp_text::Kind::Text || !std::regex_search(text.begin(), text.end(), word) ||
        std::regex_search(text.begin(), text.end(), other)
      ) {
        continue;
      }
      ++asked.texts;
      if (!known.contains(text)) {
        asked.wrong.push_back(std::format("{}: {}", piece->line, text));
      }
    }
    return asked;
  }

  TEST(
    PerformanceWords,
    EachTextOfTheRowsIsInTheTable
  )
  {
    std::ifstream file(std::string(SCFA_SOURCE_DIR) + "/src/moho/render/PerformanceReading.cpp", std::ios::binary);
    ASSERT_TRUE(file.good());
    const std::string code{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    const Asked asked = Untranslated(code);
    EXPECT_EQ(asked.wrong, Lines{});
    EXPECT_GT(asked.texts, 80U) << "the search found hardly any text: it no longer fits the code";
    // The same source with one text more, and one that breaks off.
    EXPECT_EQ(Untranslated("Row{\"Nobody translated this\"};\n" + code).wrong, (Lines{"1: Nobody translated this"}));
    EXPECT_EQ(Untranslated("\nRow{\"Frame;\n" + code).wrong, (Lines{"2: this never ends: \"Frame;"}));
  }

  /**
   * A comment may quote what it likes, of either kind, and signs of a comment within a text are part of it.
   */
  TEST(
    PerformanceWords,
    OnlyTextsOfTheCodeAreAskedFor
  )
  {
    EXPECT_EQ(Untranslated("/** only \"fast enough\" */ // or \"too slow\", \\\n and \"the same\"\n").texts, 0U);
    EXPECT_EQ(
      Untranslated("/* \"one\" */\"two // words\"/* \"three\" */ R\"x(/* four \"five\")x\"").wrong,
      (Lines{"1: two // words", "1: /* four \"five\""})
    );
  }

  /**
   * The first column is as wide as the widest label, and the panel may take a quarter of the screen's width.
   */
  TEST(
    PerformanceWords,
    NoLanguageMakesTheColumnsWider
  )
  {
    for (const Word& label : Labels()) {
      for (const char* const text : label.texts) {
        EXPECT_LE(WidthOf(text), 17U) << text;
      }
    }
    for (const Word& word : OtherWords()) {
      for (const char* const text : word.texts) {
        EXPECT_LE(WidthOf(text), 40U) << text;
      }
    }
  }

  TEST(
    PerformanceWords,
    TheRowsAreInTheLanguageAndTheNumbersStay
  )
  {
    Reading reading;
    reading.fps = 50.0;
    reading.frameMs = 20.0;
    reading.limit = Limit::FrameLimit;
    reading.frameLimit = 50.0;
    reading.cpuShare = 0.5;
    reading.cpuCores = 4.0;
    reading.cores = 8;
    const std::vector<Row> english = BuildRows(reading);
    const std::vector<Row> german = BuildRows(reading, Page::Overview, Words("DE"));
    ASSERT_EQ(english.size(), german.size());
    const auto find = [](const std::vector<Row>& rows, const std::string& label) {
      const auto row = std::ranges::find(rows, label, &Row::label);
      return row == rows.end() ? Row{} : *row;
    };
    EXPECT_EQ(find(english, "Limited by").words, "Frame rate limit");
    EXPECT_EQ(find(german, "Grenze").words, "Bildratenbegrenzung");
    EXPECT_EQ(find(german, "Grund").words, "Auf 50 FPS gesetzt");
    EXPECT_EQ(find(german, "CPU").whole, "4.0 / 8 Kerne");
    EXPECT_EQ(find(german, "FPS").number, find(english, "FPS").number);
    const std::vector<Pair> small = BuildCompact(reading, Words("de"));
    EXPECT_EQ(small.back().left.label, "Grenze");
    EXPECT_EQ(small.back().left.number, "FPS-Limit");
  }

  TEST(
    PerformanceWords,
    ANameIsNoTextAndALanguageWithoutTextsIsEnglish
  )
  {
    EXPECT_EQ(Words("us")("Ping"), "Ping");
    EXPECT_EQ(Words("xx")("Reason"), "Reason");
    EXPECT_EQ(Words("ru")("Super"), "Super") << "a word of the system's that the table does not have";
    EXPECT_EQ(Words().Filled("Now for {1}, {2} s", {"{2}", "3.0"}), "Now for {2}, 3.0 s");

    Reading reading;
    reading.inGame = true;
    reading.scene.players = {{.name = "Data", .speed = 2.0}};
    const std::vector<Row> rows = BuildRows(reading, Page::Simulation, Words("de"));
    EXPECT_TRUE(std::ranges::contains(rows, std::string("Data"), &Row::label)) << "a player of that name";
  }
} // namespace

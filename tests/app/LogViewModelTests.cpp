// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later

#include <gtest/gtest.h>

#include <string>
#include <string_view>
#include <vector>

#include "moho/app/LogViewModel.h"

TEST(
  LogViewModel,
  SingleLineForwardAndBackwardExtraction
)
{
  const std::vector<std::string> lines = {
    "INFO: Sim started on tick 10",
    "WARNING: Low memory",
  };
  const auto getLine = [&](const std::size_t i) -> std::string_view {
    return lines[i];
  };

  moho::LogTextSelection sel;
  EXPECT_FALSE(sel.HasCaret());
  EXPECT_FALSE(sel.HasSelection());

  // Collapsed caret is not a selection.
  sel.SetCaret({0uz, 6uz});
  EXPECT_TRUE(sel.HasCaret());
  EXPECT_FALSE(sel.HasSelection());
  EXPECT_EQ(sel.ExtractText(lines.size(), getLine), "");

  // Forward within line 0: "Sim started".
  sel.ExtendTo({0uz, 17uz});
  EXPECT_TRUE(sel.HasSelection());
  EXPECT_EQ(sel.ExtractText(lines.size(), getLine), "Sim started");

  // Backward within line 0: anchor after cursor.
  sel.SetRange({0uz, 17uz}, {0uz, 6uz});
  EXPECT_EQ(sel.OrderedRange().start, (moho::LogTextPos{0uz, 6uz}));
  EXPECT_EQ(sel.OrderedRange().end, (moho::LogTextPos{0uz, 17uz}));
  EXPECT_EQ(sel.ExtractText(lines.size(), getLine), "Sim started");
}

TEST(
  LogViewModel,
  MultiLineForwardBackwardAndEmptyLines
)
{
  const std::vector<std::string> lines = {
    "INFO: alpha beta",
    "",
    "ERROR: gamma delta",
    "DEBUG: tail",
  };
  const auto getLine = [&](const std::size_t i) -> std::string_view {
    return lines[i];
  };

  moho::LogTextSelection sel;
  sel.SetRange({0uz, 6uz}, {2uz, 12uz});
  EXPECT_EQ(sel.ExtractText(lines.size(), getLine), "alpha beta\n\nERROR: gamma");

  // Backward multi-line matches forward extraction.
  sel.SetRange({2uz, 12uz}, {0uz, 6uz});
  EXPECT_EQ(sel.ExtractText(lines.size(), getLine), "alpha beta\n\nERROR: gamma");

  // SelectAll & Clear.
  sel.SelectAll(lines.size(), lines.back().size());
  EXPECT_EQ(sel.ExtractText(lines.size(), getLine), "INFO: alpha beta\n\nERROR: gamma delta\nDEBUG: tail");

  sel.Clear();
  EXPECT_FALSE(sel.HasCaret());
  EXPECT_FALSE(sel.HasSelection());
  EXPECT_EQ(sel.ExtractText(lines.size(), getLine), "");
}

TEST(
  LogViewModel,
  Utf8BoundaryClampingAndHitTesting
)
{
  // UTF-8 bytes: "A" (1) + "Б" (D0 91, 2) + "🚀" (F0 9F 9A 80, 4) + "Z" (1) = 8 bytes.
  const std::string line = "A\xD0\x91\xF0\x9F\x9A\x80Z";
  ASSERT_EQ(line.size(), 8uz);

  EXPECT_EQ(moho::ClampToUtf8Boundary(line, 0uz), 0uz);
  EXPECT_EQ(moho::ClampToUtf8Boundary(line, 1uz), 1uz);
  EXPECT_EQ(moho::ClampToUtf8Boundary(line, 2uz), 1uz); // mid "Б" snaps back to lead byte 1
  EXPECT_EQ(moho::ClampToUtf8Boundary(line, 3uz), 3uz);
  EXPECT_EQ(moho::ClampToUtf8Boundary(line, 5uz), 3uz); // mid "🚀" snaps back to lead byte 3
  EXPECT_EQ(moho::ClampToUtf8Boundary(line, 7uz), 7uz);
  EXPECT_EQ(moho::ClampToUtf8Boundary(line, 99uz), 8uz);

  // Mid-byte selection bounds clamp cleanly without splitting codepoints.
  const std::vector<std::string> lines{line};
  moho::LogTextSelection sel;
  sel.SetRange({0uz, 2uz}, {0uz, 6uz});
  EXPECT_EQ(
    sel.ExtractText(
      lines.size(),
      [&](const std::size_t i) {
    return std::string_view(lines[i]);
  }
    ),
    "\xD0\x91"
  );

  // 10px per codepoint uniform width model: boundaries at X = 0, 10 ("A"), 20 ("Б"), 30 ("🚀"), 40 ("Z").
  const auto measurePrefix = [&](const std::size_t prefixLen) -> float {
    return static_cast<float>(moho::CountUtf8Codepoints(std::string_view(line).substr(0uz, prefixLen))) * 10.0f;
  };

  EXPECT_EQ(moho::FindUtf8ByteOffsetAtX(line, -5.0f, measurePrefix), 0uz);
  EXPECT_EQ(moho::FindUtf8ByteOffsetAtX(line, 4.0f, measurePrefix), 0uz);
  EXPECT_EQ(moho::FindUtf8ByteOffsetAtX(line, 6.0f, measurePrefix), 1uz);
  EXPECT_EQ(moho::FindUtf8ByteOffsetAtX(line, 14.0f, measurePrefix), 1uz);
  EXPECT_EQ(moho::FindUtf8ByteOffsetAtX(line, 16.0f, measurePrefix), 3uz);
  EXPECT_EQ(moho::FindUtf8ByteOffsetAtX(line, 26.0f, measurePrefix), 7uz);
  EXPECT_EQ(moho::FindUtf8ByteOffsetAtX(line, 36.0f, measurePrefix), 8uz);
  EXPECT_EQ(moho::FindUtf8ByteOffsetAtX(line, 200.0f, measurePrefix), 8uz);
}

TEST(
  LogViewModel,
  WordBoundsResolveIdentifiersPunctuationWhitespaceAndCyrillic
)
{
  const std::string line = "INFO: lua_func(arg1, \"Привет\")";

  // Clicking on "lua_func" (byte 8 = 'f').
  const auto [idStart, idEnd] = moho::FindWordBoundsUtf8(line, 8uz);
  EXPECT_EQ(line.substr(idStart, idEnd - idStart), "lua_func");

  // Clicking on ':' or space between INFO: and lua_func.
  const auto [colonStart, colonEnd] = moho::FindWordBoundsUtf8(line, 4uz);
  EXPECT_EQ(line.substr(colonStart, colonEnd - colonStart), ":");
  const auto [wsStart, wsEnd] = moho::FindWordBoundsUtf8(line, 5uz);
  EXPECT_EQ(line.substr(wsStart, wsEnd - wsStart), " ");

  // Clicking inside Cyrillic word "Привет".
  const std::size_t cyrOffset = line.find("\xD0\x9F");
  ASSERT_NE(cyrOffset, std::string::npos);
  const auto [cyrStart, cyrEnd] = moho::FindWordBoundsUtf8(line, cyrOffset + 3uz);
  EXPECT_EQ(line.substr(cyrStart, cyrEnd - cyrStart), "\xD0\x9F\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5\xD1\x82");

  // Empty line & past-end offset safety.
  EXPECT_EQ(moho::FindWordBoundsUtf8("", 0uz), (std::pair<std::size_t, std::size_t>{0uz, 0uz}));
  const auto [tailStart, tailEnd] = moho::FindWordBoundsUtf8(line, line.size() + 10uz);
  EXPECT_EQ(line.substr(tailStart, tailEnd - tailStart), "\")");
}

TEST(
  LogViewModel,
  FrontTrimAndOutOfRangeClamping
)
{
  moho::LogTextSelection sel;

  // Completely dropped by front trim -> cleared.
  sel.SetRange({1uz, 2uz}, {4uz, 8uz});
  sel.AdjustForFrontTrim(5uz);
  EXPECT_FALSE(sel.HasCaret());
  EXPECT_FALSE(sel.HasSelection());

  // Partially trimmed -> trimmed endpoint clamped to {0, 0}, surviving endpoint shifted down.
  sel.SetRange({3uz, 5uz}, {8uz, 4uz});
  sel.AdjustForFrontTrim(5uz);
  EXPECT_TRUE(sel.HasSelection());
  EXPECT_EQ(sel.Anchor(), (moho::LogTextPos{0uz, 0uz}));
  EXPECT_EQ(sel.Cursor(), (moho::LogTextPos{3uz, 4uz}));

  // Out-of-bounds line index extraction clamps cleanly to available lines.
  const std::vector<std::string> lines{"first", "second"};
  EXPECT_EQ(
    sel.ExtractText(
      lines.size(),
      [&](const std::size_t i) {
    return std::string_view(lines[i]);
  }
    ),
    "first\nsecond"
  );
}

TEST(
  LogViewModel,
  WrapLogLineHandlesEmptySoftBreaksIndentedReplayAndUtf8
)
{
  const auto fitUpTo10Chars = [](const std::string_view rem) -> std::size_t {
    std::size_t count = 0uz;
    std::size_t pos = 0uz;
    while (pos < rem.size() && count < 10uz) {
      pos = (std::min)(pos + moho::Utf8CharLength(static_cast<unsigned char>(rem[pos])), rem.size());
      ++count;
    }
    return pos;
  };

  std::vector<moho::WrappedLogRow> rows;

  // Empty line emits one empty segment.
  moho::WrapLogLineUtf8(0uz, "", fitUpTo10Chars, rows);
  ASSERT_EQ(rows.size(), 1uz);
  EXPECT_EQ(rows[0].logicalLine, 0uz);
  EXPECT_EQ(rows[0].byteStart, 0uz);
  EXPECT_EQ(rows[0].byteEnd, 0uz);
  EXPECT_TRUE(rows[0].isLastSegment);

  // Short line stays one segment.
  rows.clear();
  moho::WrapLogLineUtf8(1uz, "INFO: ok", fitUpTo10Chars, rows);
  ASSERT_EQ(rows.size(), 1uz);
  EXPECT_EQ(rows[0].byteStart, 0uz);
  EXPECT_EQ(rows[0].byteEnd, 8uz);
  EXPECT_TRUE(rows[0].isLastSegment);

  // Soft break on whitespace; indented replay line ("      longword") must NOT break into an empty spaces row.
  rows.clear();
  const std::string indented = "        superlongtoken";
  moho::WrapLogLineUtf8(2uz, indented, fitUpTo10Chars, rows);
  ASSERT_EQ(rows.size(), 3uz);
  EXPECT_EQ(indented.substr(rows[0].byteStart, rows[0].byteEnd - rows[0].byteStart), "        su");
  EXPECT_FALSE(rows[0].isLastSegment);
  EXPECT_EQ(indented.substr(rows[1].byteStart, rows[1].byteEnd - rows[1].byteStart), "perlongtok");
  EXPECT_FALSE(rows[1].isLastSegment);
  EXPECT_EQ(indented.substr(rows[2].byteStart, rows[2].byteEnd - rows[2].byteStart), "en");
  EXPECT_TRUE(rows[2].isLastSegment);

  // Soft break prefers whitespace, then path/punctuation delimiters, while preserving UTF-8 codepoints.
  rows.clear();
  const std::string sentence = "INFO: \xD0\x9F\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5\xD1\x82 \xD0\xBC\xD0\xB8\xD1\x80/a/b";
  moho::WrapLogLineUtf8(3uz, sentence, fitUpTo10Chars, rows);
  ASSERT_GE(rows.size(), 2uz);
  EXPECT_EQ(rows.front().byteStart, 0uz);
  EXPECT_EQ(rows.back().byteEnd, sentence.size());
  EXPECT_TRUE(rows.back().isLastSegment);
  for (std::size_t i = 0uz; i + 1uz < rows.size(); ++i) {
    EXPECT_EQ(rows[i].byteEnd, rows[i + 1uz].byteStart);
    EXPECT_EQ(moho::ClampToUtf8Boundary(sentence, rows[i].byteEnd), rows[i].byteEnd);
  }
}

TEST(
  LogViewModel,
  FindVisualRowMapsPositionsAndWrapEndAffinity
)
{
  const std::vector<moho::WrappedLogRow> rows = {
    {0uz, 0uz, 10uz, false},
    {0uz, 10uz, 18uz, true},
    {1uz, 0uz, 0uz, true},
    {2uz, 0uz, 7uz, true},
  };

  EXPECT_EQ(moho::FindVisualRowForPos(rows, {0uz, 0uz}), 0uz);
  EXPECT_EQ(moho::FindVisualRowForPos(rows, {0uz, 9uz}), 0uz);
  EXPECT_EQ(moho::FindVisualRowForPos(rows, {0uz, 10uz}, false), 1uz);
  EXPECT_EQ(moho::FindVisualRowForPos(rows, {0uz, 10uz}, true), 0uz);
  EXPECT_EQ(moho::FindVisualRowForPos(rows, {0uz, 18uz}, false), 1uz);
  EXPECT_EQ(moho::FindVisualRowForPos(rows, {0uz, 18uz}, true), 1uz);
  EXPECT_EQ(moho::FindVisualRowForPos(rows, {1uz, 0uz}), 2uz);
  EXPECT_EQ(moho::FindVisualRowForPos(rows, {2uz, 5uz}), 3uz);
  EXPECT_EQ(moho::FindVisualRowForPos(rows, {9uz, 0uz}), 3uz);
}

TEST(
  LogViewModel,
  CaretCharAndWordMovementRespectUtf8AndLineBoundaries
)
{
  const std::vector<std::string> lines = {
    "A\xD0\x91 cd",
    "ef_12  \xD0\x9F\xD1\x80!",
  };
  const auto getLine = [&](const std::size_t i) -> std::string_view {
    return lines[i];
  };

  // Char Right through "A" -> "Б" (2 bytes) -> " " -> "c" -> "d" -> next line {1, 0}.
  moho::LogTextPos p{0uz, 0uz};
  p = moho::MoveRightCharUtf8(p, lines.size(), getLine);
  EXPECT_EQ(p, (moho::LogTextPos{0uz, 1uz}));
  p = moho::MoveRightCharUtf8(p, lines.size(), getLine);
  EXPECT_EQ(p, (moho::LogTextPos{0uz, 3uz}));
  p = moho::MoveRightCharUtf8(p, lines.size(), getLine);
  EXPECT_EQ(p, (moho::LogTextPos{0uz, 4uz}));
  p = moho::MoveRightCharUtf8(p, lines.size(), getLine);
  EXPECT_EQ(p, (moho::LogTextPos{0uz, 5uz}));
  p = moho::MoveRightCharUtf8(p, lines.size(), getLine);
  EXPECT_EQ(p, (moho::LogTextPos{0uz, 6uz}));
  p = moho::MoveRightCharUtf8(p, lines.size(), getLine);
  EXPECT_EQ(p, (moho::LogTextPos{1uz, 0uz}));

  // Char Left back across line boundary and UTF-8 char.
  p = moho::MoveLeftCharUtf8(p, lines.size(), getLine);
  EXPECT_EQ(p, (moho::LogTextPos{0uz, 6uz}));
  p = moho::MoveLeftCharUtf8({0uz, 3uz}, lines.size(), getLine);
  EXPECT_EQ(p, (moho::LogTextPos{0uz, 1uz}));
  EXPECT_EQ(moho::MoveLeftCharUtf8({0uz, 0uz}, lines.size(), getLine), (moho::LogTextPos{0uz, 0uz}));

  // Word Right / Left on line 1: "ef_12  Пр!".
  EXPECT_EQ(moho::MoveRightWordUtf8({1uz, 0uz}, lines.size(), getLine), (moho::LogTextPos{1uz, 7uz}));
  EXPECT_EQ(moho::MoveRightWordUtf8({1uz, 7uz}, lines.size(), getLine), (moho::LogTextPos{1uz, 11uz}));
  EXPECT_EQ(moho::MoveRightWordUtf8({1uz, 11uz}, lines.size(), getLine), (moho::LogTextPos{1uz, 12uz}));
  EXPECT_EQ(moho::MoveRightWordUtf8({1uz, 12uz}, lines.size(), getLine), (moho::LogTextPos{1uz, 12uz}));

  EXPECT_EQ(moho::MoveLeftWordUtf8({1uz, 12uz}, lines.size(), getLine), (moho::LogTextPos{1uz, 11uz}));
  EXPECT_EQ(moho::MoveLeftWordUtf8({1uz, 11uz}, lines.size(), getLine), (moho::LogTextPos{1uz, 7uz}));
  EXPECT_EQ(moho::MoveLeftWordUtf8({1uz, 7uz}, lines.size(), getLine), (moho::LogTextPos{1uz, 0uz}));
  EXPECT_EQ(moho::MoveLeftWordUtf8({1uz, 0uz}, lines.size(), getLine), (moho::LogTextPos{0uz, 6uz}));
}

TEST(
  LogViewModel,
  TimestampAndSeverityPrefixStrippingAndTracebackDetection
)
{
  EXPECT_EQ(moho::StripOptionalLogTimestamp("[12:34:56] WARNING: test"), "WARNING: test");
  EXPECT_EQ(moho::StripOptionalLogTimestamp("[12:34:5] WARNING: test"), "[12:34:5] WARNING: test");
  EXPECT_EQ(moho::StripOptionalLogTimestamp("INFO: plain"), "INFO: plain");

  EXPECT_EQ(moho::StripSeverityPrefix("[01:02:03] ERROR: boom"), "boom");
  EXPECT_EQ(moho::StripSeverityPrefix("WARNING: stack traceback:"), "stack traceback:");
  EXPECT_EQ(moho::StripSeverityPrefix("DEBUG:   indented"), "  indented");

  EXPECT_TRUE(moho::IsTracebackHeaderLine("WARNING: stack traceback:"));
  EXPECT_TRUE(moho::IsTracebackHeaderLine("[21:05:10] ERROR: stack traceback:"));
  EXPECT_FALSE(moho::IsTracebackHeaderLine("WARNING:  PROPS NUM = 5182"));

  EXPECT_TRUE(moho::IsIndentedStackFrameLine("[21:05:10] WARNING:         ...file.lua(10): in main"));
  EXPECT_TRUE(moho::IsIndentedStackFrameLine("WARNING: \tfile.lua(10): in main"));
  EXPECT_FALSE(moho::IsIndentedStackFrameLine("WARNING:  PROPS NUM = 5182"));
  EXPECT_FALSE(moho::IsIndentedStackFrameLine("INFO: ok"));
}

TEST(
  LogViewModel,
  LogBlockRangeAndSeverityBlockNavigation
)
{
  struct TestEntry
  {
    std::uint32_t category;
    bool isContinuation;
    std::string text;
  };
  // Categories: 1=Info, 2=Warning, 3=Error.
  const std::vector<TestEntry> entries = {
    {1u, false, "INFO: boot"},
    {2u, false, "[10:00:01] WARNING: first warn"},
    {2u, false, "[10:00:01] WARNING: stack traceback:"},
    {2u, false, "[10:00:01] WARNING:         a.lua(12): in f"},
    {1u, false, "INFO: mid"},
    {3u, false, "ERROR: fatal"},
    {3u, true, "       crash details line 2"},
    {2u, false, "WARNING: standalone warn"},
    {2u, false, "WARNING:  PROPS NUM = 5182"},
    {2u, false, "WARNING:   unrelated indented warn"},
    {1u, false, "INFO: end"},
  };
  const auto getCategory = [&](const std::size_t i) {
    return entries[i].category;
  };
  const auto getIsContinuation = [&](const std::size_t i) {
    return entries[i].isContinuation;
  };
  const auto getLine = [&](const std::size_t i) -> std::string_view {
    return entries[i].text;
  };

  // Clicking any line inside warning block [1..3] returns full [1..3].
  EXPECT_EQ(
    moho::FindLogBlockRange(entries.size(), 1uz, getCategory, getIsContinuation, getLine),
    (std::pair<std::size_t, std::size_t>{1uz, 3uz})
  );
  EXPECT_EQ(
    moho::FindLogBlockRange(entries.size(), 2uz, getCategory, getIsContinuation, getLine),
    (std::pair<std::size_t, std::size_t>{1uz, 3uz})
  );
  EXPECT_EQ(
    moho::FindLogBlockRange(entries.size(), 3uz, getCategory, getIsContinuation, getLine),
    (std::pair<std::size_t, std::size_t>{1uz, 3uz})
  );

  // Clicking standalone warning [7] or indented-without-traceback [8], [9] stays single-line.
  EXPECT_EQ(
    moho::FindLogBlockRange(entries.size(), 7uz, getCategory, getIsContinuation, getLine),
    (std::pair<std::size_t, std::size_t>{7uz, 7uz})
  );
  EXPECT_EQ(
    moho::FindLogBlockRange(entries.size(), 8uz, getCategory, getIsContinuation, getLine),
    (std::pair<std::size_t, std::size_t>{8uz, 8uz})
  );
  EXPECT_EQ(
    moho::FindLogBlockRange(entries.size(), 9uz, getCategory, getIsContinuation, getLine),
    (std::pair<std::size_t, std::size_t>{9uz, 9uz})
  );

  // Clicking inside multi-line single-call error block [5..6] stays [5..6].
  EXPECT_EQ(
    moho::FindLogBlockRange(entries.size(), 6uz, getCategory, getIsContinuation, getLine),
    (std::pair<std::size_t, std::size_t>{5uz, 6uz})
  );

  // Block start detection ignores traceback continuations, but counts indented non-traceback warnings separately.
  EXPECT_TRUE(moho::IsSeverityBlockStart(1uz, 2u, getCategory, getIsContinuation, getLine));
  EXPECT_FALSE(moho::IsSeverityBlockStart(2uz, 2u, getCategory, getIsContinuation, getLine));
  EXPECT_FALSE(moho::IsSeverityBlockStart(3uz, 2u, getCategory, getIsContinuation, getLine));
  EXPECT_TRUE(moho::IsSeverityBlockStart(7uz, 2u, getCategory, getIsContinuation, getLine));
  EXPECT_TRUE(moho::IsSeverityBlockStart(8uz, 2u, getCategory, getIsContinuation, getLine));
  EXPECT_TRUE(moho::IsSeverityBlockStart(9uz, 2u, getCategory, getIsContinuation, getLine));

  // Regression: hiding Info lines around "WARNING:  PROPS NUM = 5182" keeps exact same warning block count.
  const auto countWarnings = [&](const bool includeInfo) {
    std::vector<TestEntry> filtered;
    for (const TestEntry& entry : entries) {
      if (includeInfo || entry.category != 1u) {
        filtered.push_back(entry);
      }
    }
    const auto fCat = [&](const std::size_t i) {
      return filtered[i].category;
    };
    const auto fCont = [&](const std::size_t i) {
      return filtered[i].isContinuation;
    };
    const auto fLine = [&](const std::size_t i) -> std::string_view {
      return filtered[i].text;
    };
    std::size_t count = 0uz;
    for (std::size_t i = 0uz; i < filtered.size(); ++i) {
      if (moho::IsSeverityBlockStart(i, 2u, fCat, fCont, fLine)) {
        ++count;
      }
    }
    return count;
  };
  EXPECT_EQ(countWarnings(true), 4uz);
  EXPECT_EQ(countWarnings(false), 4uz);

  // Without origin: picks most recent block start.
  EXPECT_EQ(
    moho::FindNextSeverityBlock(entries.size(), 0uz, false, 2u, true, getCategory, getIsContinuation, getLine),
    std::optional<std::size_t>(9uz)
  );
  EXPECT_EQ(
    moho::FindNextSeverityBlock(entries.size(), 0uz, false, 3u, true, getCategory, getIsContinuation, getLine),
    std::optional<std::size_t>(5uz)
  );

  // Forward & backward stepping with wrap-around, skipping traceback continuations.
  EXPECT_EQ(
    moho::FindNextSeverityBlock(entries.size(), 1uz, true, 2u, true, getCategory, getIsContinuation, getLine),
    std::optional<std::size_t>(7uz)
  );
  EXPECT_EQ(
    moho::FindNextSeverityBlock(entries.size(), 9uz, true, 2u, true, getCategory, getIsContinuation, getLine),
    std::optional<std::size_t>(1uz)
  );
  EXPECT_EQ(
    moho::FindNextSeverityBlock(entries.size(), 7uz, true, 2u, false, getCategory, getIsContinuation, getLine),
    std::optional<std::size_t>(1uz)
  );
  EXPECT_EQ(
    moho::FindNextSeverityBlock(entries.size(), 1uz, true, 2u, false, getCategory, getIsContinuation, getLine),
    std::optional<std::size_t>(9uz)
  );

  // Missing category returns nullopt.
  EXPECT_EQ(
    moho::FindNextSeverityBlock(entries.size(), 0uz, false, 99u, true, getCategory, getIsContinuation, getLine),
    std::nullopt
  );
}

TEST(
  LogViewModel,
  SelectionStatsCountLinesAndUtf8Codepoints
)
{
  const std::vector<std::string> lines = {
    "A\xD0\x91",         // "AБ" (2 codepoints, 3 bytes)
    "cd",                // 2 codepoints
    "\xF0\x9F\x9A\x80Z", // "🚀Z" (2 codepoints, 5 bytes)
  };
  const auto getLine = [&](const std::size_t i) -> std::string_view {
    return lines[i];
  };

  moho::LogTextSelection sel;
  auto stats = moho::ComputeSelectionStats(sel, lines.size(), getLine);
  EXPECT_EQ(stats.lineCount, 0uz);
  EXPECT_EQ(stats.charCount, 0uz);

  // Single line "Б" (2 bytes, 1 codepoint).
  sel.SetRange({0uz, 1uz}, {0uz, 3uz});
  stats = moho::ComputeSelectionStats(sel, lines.size(), getLine);
  EXPECT_EQ(stats.lineCount, 1uz);
  EXPECT_EQ(stats.charCount, 1uz);

  // Multi-line across all 3 lines ("Б\ncd\n🚀" = 1 + 1 + 2 + 1 + 1 = 6 codepoints, 3 lines).
  sel.SetRange({0uz, 1uz}, {2uz, 4uz});
  stats = moho::ComputeSelectionStats(sel, lines.size(), getLine);
  EXPECT_EQ(stats.lineCount, 3uz);
  EXPECT_EQ(stats.charCount, 6uz);
}

TEST(
  LogViewModel,
  FilterNormalizationMatchesLongPrefixedAndMultilineLines
)
{
  EXPECT_EQ(moho::CollapseLogWhitespace("  foo \t bar \r\n\n baz  "), "foo bar baz");
  EXPECT_EQ(moho::CollapseLogWhitespace("   \t\r\n  "), "");

  // Classic substring match in raw text.
  EXPECT_TRUE(
    moho::MatchesLogFilterNormalized(
      moho::CollapseLogWhitespace("*debug:"), "*debug: army 1 started", "info: *debug: army 1 started"
    )
  );

  // Long (>255 chars) prefixed line copied directly from the output pane (timestamp + severity + raw).
  const std::string longRaw =
    "sim_parallelpath: 500 phases, 196 searches run ahead, 8 left to a record (140 stopped at a dirty cluster, 8 "
    "finders written after), barriers that waited: cluster 1, lua 0, unit grid 0; 44 taken (194 expansions), at the "
    "turn not started 3, still running 127; refused: inputs 0, answers 0, dirty 0, budget 0; checked 0, mismatches 0";
  const std::string longDisplay = "[00:35:52] info: " + longRaw;
  EXPECT_GT(longDisplay.size(), 300uz);
  EXPECT_TRUE(moho::MatchesLogFilterNormalized(moho::CollapseLogWhitespace(longDisplay), longRaw, longDisplay));

  // Multi-line log record with continuation indentation spaces as displayed in output pane.
  const std::string multiRaw = "failure running '/lua/options.lua'\nstack traceback:\n\t...options.lua(3361): in f";
  const std::string multiDisplay = "[00:29:39] warning: failure running '/lua/options.lua'\n"
                                   "                    stack traceback:\n"
                                   "                    \t...options.lua(3361): in f";
  const std::string pastedQuery = "[00:29:39] warning: failure running '/lua/options.lua'\n"
                                  "stack traceback:\n"
                                  "...options.lua(3361)\n";
  EXPECT_TRUE(moho::MatchesLogFilterNormalized(moho::CollapseLogWhitespace(pastedQuery), multiRaw, multiDisplay));

  // Non-matching query returns false; empty/whitespace query returns true.
  EXPECT_FALSE(moho::MatchesLogFilterNormalized("nonexistent phrase", longRaw, longDisplay));
  EXPECT_TRUE(moho::MatchesLogFilterNormalized("", longRaw, longDisplay));
}

/**
 * A full history drops as many old lines as a merge adds, so the window finds the new ones by the count, not the size.
 */
TEST(
  LogViewModel,
  MergeAtTheCapKeepsTheSizeAndTheNewLinesAreTheLast
)
{
  std::vector<int> history = {1, 2, 3};
  std::vector<int> pending = {4, 5};
  EXPECT_EQ(moho::MergeIntoCappedLog(history, pending, 5uz), 2uz);
  EXPECT_EQ(history, (std::vector<int>{1, 2, 3, 4, 5}));
  EXPECT_TRUE(pending.empty());

  const std::size_t sizeBefore = history.size();
  pending = {6, 7};
  const std::size_t added = moho::MergeIntoCappedLog(history, pending, 5uz);
  EXPECT_EQ(history.size(), sizeBefore);
  EXPECT_EQ(history, (std::vector<int>{3, 4, 5, 6, 7}));
  EXPECT_EQ(moho::FirstUnshownLogLine(history.size(), added), 3uz);

  // Merged while paused: the counts add up, and more than the history holds shows all of it.
  pending = {8};
  std::size_t unshown = added + moho::MergeIntoCappedLog(history, pending, 5uz);
  EXPECT_EQ(history, (std::vector<int>{4, 5, 6, 7, 8}));
  EXPECT_EQ(moho::FirstUnshownLogLine(history.size(), unshown), 2uz);
  pending = {9, 10, 11, 12, 13, 14};
  unshown += moho::MergeIntoCappedLog(history, pending, 5uz);
  EXPECT_EQ(history, (std::vector<int>{9, 10, 11, 12, 13, 14}));
  EXPECT_EQ(moho::FirstUnshownLogLine(history.size(), unshown), 0uz);

  pending.clear();
  EXPECT_EQ(moho::MergeIntoCappedLog(history, pending, 5uz), 0uz);
  EXPECT_EQ(moho::FirstUnshownLogLine(history.size(), 0uz), history.size());
}

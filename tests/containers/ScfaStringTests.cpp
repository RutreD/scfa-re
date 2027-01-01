// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The scfa string helpers (src/scfa/core/containers/String.h, String.cpp): UTF-8 walking and
// coding, tokens, word starts, prefix and case tests, wildcards, filenames, printf.

#include <gtest/gtest.h>

#include <cstddef>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

#include "scfa/core/containers/String.h"

#if SCFA_PLATFORM_WINDOWS
#include <Windows.h>
#endif

namespace
{
  /**
   * "a", "é" (2 bytes), "€" (3 bytes), U+1F600 (4 bytes).
   */
  constexpr const char kMixed[] = "a\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80";

  [[nodiscard]] char Fold(
    const char c
  )
  {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
  }

  /**
   * '*' matches any run, '?' one character.
   */
  [[nodiscard]] bool ReferenceMatch(
    const char* const t,
    const char* const p,
    const bool fold
  )
  {
    if (*p == '*') {
      return ReferenceMatch(t, p + 1, fold) || (*t != '\0' && ReferenceMatch(t + 1, p, fold));
    }
    if (*t == '\0') {
      return *p == '\0';
    }
    if (*p == '?' || (fold ? Fold(*p) == Fold(*t) : *p == *t)) {
      return ReferenceMatch(t + 1, p + 1, fold);
    }
    return false;
  }

  /**
   * A star that ends the pattern takes the rest of the text (issue #530).
   */
  [[nodiscard]] bool ReferenceMatchCaseSensitive(
    const char* t,
    const char* p
  )
  {
    const char* starPattern = nullptr;
    const char* starText = nullptr;
    for (;;) {
      if (*p == '*') {
        ++p;
        if (*p == '\0') {
          return true;
        }
        starPattern = p;
        starText = t;
        continue;
      }
      if (*t == '\0') {
        return *p == '\0';
      }
      if (*p == '?' || *p == *t) {
        ++p;
        ++t;
        continue;
      }
      if (starPattern == nullptr) {
        return false;
      }
      p = starPattern;
      t = ++starText;
    }
  }

  /**
   * Some continuation of `t` matches `p`.
   */
  [[nodiscard]] bool ReferenceValidPrefix(
    const char* const t,
    const char* const p,
    const bool fold
  )
  {
    if (*t == '\0') {
      return true;
    }
    if (*p == '*') {
      return ReferenceValidPrefix(t, p + 1, fold) || ReferenceValidPrefix(t + 1, p, fold);
    }
    if (*p == '\0') {
      return false;
    }
    if (*p == '?' || (fold ? Fold(*p) == Fold(*t) : *p == *t)) {
      return ReferenceValidPrefix(t + 1, p + 1, fold);
    }
    return false;
  }

  [[nodiscard]] std::string RandomOf(
    std::mt19937& rng,
    const char* const alphabet,
    const std::size_t alphabetSize,
    const std::size_t maxLength
  )
  {
    std::string out;
    for (std::size_t n = rng() % (maxLength + 1); n > 0; --n) {
      out.push_back(alphabet[rng() % alphabetSize]);
    }
    return out;
  }
} // namespace

TEST(
  ScfaString,
  Utf8LengthsAndOffsets
)
{
  EXPECT_EQ(scfa::STR_Utf8Len(kMixed), 4);
  EXPECT_EQ(scfa::STR_Utf8Len(""), 0);
  EXPECT_EQ(scfa::STR_Utf8ByteOffset(kMixed, 0), 0);
  EXPECT_EQ(scfa::STR_Utf8ByteOffset(kMixed, 1), 1);
  EXPECT_EQ(scfa::STR_Utf8ByteOffset(kMixed, 2), 3);
  EXPECT_EQ(scfa::STR_Utf8ByteOffset(kMixed, 3), 6);
  EXPECT_EQ(scfa::STR_Utf8ByteOffset(kMixed, 4), 10);
  EXPECT_EQ(scfa::STR_Utf8ByteOffset(kMixed, 9), 10);

  const char* p = kMixed;
  std::vector<std::ptrdiff_t> forward;
  while (*p != '\0') {
    p = scfa::STR_NextUtf8Char(p);
    forward.push_back(p - kMixed);
  }
  EXPECT_EQ(forward, (std::vector<std::ptrdiff_t>{1, 3, 6, 10}));
  EXPECT_EQ(scfa::STR_NextUtf8Char(p), p);

  std::vector<std::ptrdiff_t> backward;
  while (p != kMixed) {
    p = scfa::STR_PreviousUtf8Char(p, kMixed);
    backward.push_back(p - kMixed);
  }
  EXPECT_EQ(backward, (std::vector<std::ptrdiff_t>{6, 3, 1, 0}));
  EXPECT_EQ(scfa::STR_PreviousUtf8Char(kMixed, kMixed), kMixed);
}

TEST(
  ScfaString,
  Utf8SubString
)
{
  EXPECT_EQ(scfa::STR_Utf8SubString(kMixed, 1, 2).view(), "\xC3\xA9\xE2\x82\xAC");
  EXPECT_EQ(scfa::STR_Utf8SubString("abc", 1, 5).view(), "bc");
  EXPECT_EQ(scfa::STR_Utf8SubString("abc", 3, 1).view(), "");
  EXPECT_EQ(scfa::STR_Utf8SubString("abc", 0, 0).view(), "");
  EXPECT_THROW((void)scfa::STR_Utf8SubString("abc", 4, 1), std::out_of_range);
}

/**
 * Fixed bytes for the first and the last code point of each length: going there and back alone would hide two faults
 * that cancel out.
 */
TEST(
  ScfaString,
  EncodesAndDecodesTheEdgesOfEachLength
)
{
  constexpr struct
  {
    char32_t codePoint;
    const char* utf8;
  } kEdges[] = {
    {0x1, "\x01"},
    {0x7F, "\x7F"},
    {0x80, "\xC2\x80"},
    {0x7FF, "\xDF\xBF"},
    {0x800, "\xE0\xA0\x80"},
    {0xD7FF, "\xED\x9F\xBF"},
    {0xE000, "\xEE\x80\x80"},
    {0xFFFF, "\xEF\xBF\xBF"},
    {0x10000, "\xF0\x90\x80\x80"},
    {0x1F600, "\xF0\x9F\x98\x80"},
    {0x4E000, "\xF1\x8E\x80\x80"},
    {0x10FFFF, "\xF4\x8F\xBF\xBF"},
  };
  for (const auto& [codePoint, utf8] : kEdges) {
    SCOPED_TRACE(static_cast<unsigned int>(codePoint));
    char buffer[5]{};
    EXPECT_EQ(scfa::STR_EncodeUtf8Char(buffer, codePoint, buffer + 4), buffer + std::strlen(utf8));
    EXPECT_STREQ(buffer, utf8);
    char32_t decoded = 0;
    EXPECT_EQ(scfa::STR_DecodeUtf8Char(utf8, decoded), utf8 + std::strlen(utf8));
    EXPECT_EQ(static_cast<unsigned int>(decoded), static_cast<unsigned int>(codePoint));
  }
}

/**
 * Halves of a surrogate pair included: one alone keeps its three bytes, as in a file name of Windows.
 */
template <class Unit>
void EveryCodePointComesBack()
{
  for (char32_t codePoint = 1; codePoint <= 0x10FFFF; ++codePoint) {
    const scfa::CodePointUnits<Unit> units{codePoint};
    ASSERT_EQ(units.count, sizeof(Unit) == 2 && codePoint > 0xFFFF ? 2 : 1);
    const Unit text[] = {units.data[0], units.data[1], Unit{}};
    const fa::string utf8 = scfa::STR_UnitsToUtf8(text);
    const std::size_t size = codePoint < 0x80 ? 1 : (codePoint < 0x800 ? 2 : (codePoint < 0x10000 ? 3 : 4));
    ASSERT_EQ(utf8.size(), size) << static_cast<unsigned int>(codePoint);
    ASSERT_TRUE(scfa::STR_Utf8ToUnits<Unit>(utf8.c_str()) == text) << static_cast<unsigned int>(codePoint);
  }
}

TEST(
  ScfaString,
  EveryCodePointComesBackThroughUnitsOf16And32Bits
)
{
  EveryCodePointComesBack<char16_t>();
  EveryCodePointComesBack<char32_t>();
  EveryCodePointComesBack<wchar_t>();
}

TEST(
  ScfaString,
  HalvesOfAPairJoinOnlyInTheirOrder
)
{
  const auto throughUtf8 = [](const std::u16string& text) {
    return std::string(scfa::STR_UnitsToUtf8(text.c_str()).view());
  };
  EXPECT_EQ(throughUtf8({0xD83D, 0xDE00}), "\xF0\x9F\x98\x80");
  EXPECT_EQ(throughUtf8({0xD83D}), "\xED\xA0\xBD");
  EXPECT_EQ(throughUtf8({0xDE00, 0xD83D}), "\xED\xB8\x80\xED\xA0\xBD");
  EXPECT_EQ(
    throughUtf8({0xD83D, 'a', 0xDE00}),
    "\xED\xA0\xBD"
    "a\xED\xB8\x80"
  );
  EXPECT_EQ(throughUtf8({0xD83D, 0xD83D, 0xDE00}), "\xED\xA0\xBD\xF0\x9F\x98\x80");
}

TEST(
  ScfaString,
  AValueThatIsNoCodePointBecomesTheReplacementCharacter
)
{
  const char32_t text[] = {0x110000, 'a', 0xFFFFFFFF, 0};
  EXPECT_EQ(
    scfa::STR_UnitsToUtf8(text).view(),
    "\xEF\xBF\xBD"
    "a\xEF\xBF\xBD"
  );
  char32_t decoded = 0;
  const char beyond[] = "\xF7\xBF\xBF\xBF";
  EXPECT_EQ(scfa::STR_DecodeUtf8Char(beyond, decoded), beyond + 4);
  EXPECT_EQ(static_cast<unsigned int>(decoded), 0xFFFDu);
}

TEST(
  ScfaString,
  EncodeStopsAtTheLimit
)
{
  char buffer[4]{};
  EXPECT_EQ(scfa::STR_EncodeUtf8Char(buffer, 0x1F600, buffer + 3), buffer);
  EXPECT_EQ(scfa::STR_EncodeUtf8Char(buffer, 0x20AC, buffer + 2), buffer);
  EXPECT_EQ(scfa::STR_EncodeUtf8Char(buffer, 0xE9, buffer + 1), buffer);
  EXPECT_EQ(scfa::STR_EncodeUtf8Char(buffer, 'a', buffer), buffer);
  EXPECT_EQ(buffer[0], '\0');
  EXPECT_EQ(scfa::STR_EncodeUtf8Char(buffer, 'a', nullptr), buffer + 1);
}

TEST(
  ScfaString,
  DecodeStopsAtATruncatedSequence
)
{
  constexpr struct
  {
    const char* text;
    int taken;
    unsigned int value;
  } kCut[] = {
    {"\xC3", 1, 0xC0},
    {"\xE2", 1, 0x2000},
    {"\xE2\x82", 2, 0x2080},
    {"\xF0\x9F", 2, 0x1F000},
    {"\xF0\x9F\x98", 3, 0x1F600},
    {"\xF1", 1, 0x40000},
    {"\xE2z", 1, 0x2000},
    {"\x80", 1, 0xFF80}, // no first byte of a character
    {"z", 1, 'z'},
  };
  for (const auto& [text, taken, value] : kCut) {
    SCOPED_TRACE(value);
    char32_t c = 0;
    EXPECT_EQ(scfa::STR_DecodeUtf8Char(text, c), text + taken);
    EXPECT_EQ(static_cast<unsigned int>(c), value);
  }
}

TEST(
  ScfaString,
  WideAndUtf8Conversions
)
{
  const std::wstring wide = L"abc \x00E9\x20AC\x0416\xFFFD";
  const fa::string utf8 = scfa::STR_WideToUtf8(wide.c_str());
  EXPECT_EQ(utf8.view(), "abc \xC3\xA9\xE2\x82\xAC\xD0\x96\xEF\xBF\xBD");
  EXPECT_EQ(scfa::STR_Utf8ToWide(utf8.c_str()), wide);
  EXPECT_TRUE(scfa::STR_WideToUtf8(nullptr).empty());
  EXPECT_TRUE(scfa::STR_Utf8ToWide(nullptr).empty());
}

#if SCFA_PLATFORM_WINDOWS
/**
 * Added in our engine implementation (issue #833): a path's text is UTF-8; text that isn't is read in the code page.
 */
TEST(
  ScfaString,
  PathTextReadsUtf8ElseTheCodePage
)
{
  EXPECT_EQ(scfa::STR_PathTextToWide("C:/J\xC3\xBCrgen/\xD1\x8F"), std::wstring(L"C:/J\x00FCrgen/\x044F"));
  EXPECT_EQ(scfa::STR_PathTextToWide("C:/plain"), std::wstring(L"C:/plain"));
  EXPECT_EQ(scfa::STR_PathTextToWide("C:/\xF0\x9F\x98\x80/a"), std::wstring(L"C:/\xD83D\xDE00/a"));
  EXPECT_EQ(scfa::STR_PathTextToWide("C:/\xED\xA0\xBD\xED\xB8\x80/a"), std::wstring(L"C:/\xD83D\xDE00/a"))
    << "a pair as versions before #1462 wrote it";
  EXPECT_EQ(scfa::STR_PathTextToWide("C:/\xED\xA0\xBD/\xF0\x9F\x98\x80"), std::wstring(L"C:/\xD83D/\xD83D\xDE00"))
    << "half of a pair alone, beside a whole one";
  EXPECT_TRUE(scfa::STR_PathTextToWide("").empty());
  EXPECT_TRUE(scfa::STR_PathTextToWide(nullptr).empty());
  const char* const codePageText = "C:/J\xFCrgen"; // not UTF-8: "ü" as code page 1252 writes it
  wchar_t expected[32] = {};
  const int count = ::MultiByteToWideChar(CP_ACP, 0, codePageText, -1, expected, 32);
  ASSERT_GT(count, 0);
  EXPECT_EQ(scfa::STR_PathTextToWide(codePageText), std::wstring(expected));
}
#endif

TEST(
  ScfaString,
  Tokens
)
{
  const char* find = "  a,b,,c ";
  fa::string token;
  ASSERT_TRUE(scfa::STR_GetToken(find, " ,", token));
  EXPECT_EQ(token.view(), "a");
  ASSERT_TRUE(scfa::STR_GetToken(find, " ,", token));
  EXPECT_EQ(token.view(), "b");
  ASSERT_TRUE(scfa::STR_GetToken(find, " ,", token));
  EXPECT_EQ(token.view(), "c");
  EXPECT_FALSE(scfa::STR_GetToken(find, " ,", token));
  EXPECT_EQ(find, nullptr);
  EXPECT_TRUE(token.empty());

  fa::vector<fa::string> tokens;
  scfa::STR_GetTokens("/maps/SCMP_001//scenario.lua", "/", tokens);
  ASSERT_EQ(tokens.size(), 3u);
  EXPECT_EQ(tokens[0].view(), "maps");
  EXPECT_EQ(tokens[1].view(), "SCMP_001");
  EXPECT_EQ(tokens[2].view(), "scenario.lua");
  fa::vector<fa::string> none;
  scfa::STR_GetTokens("///", "/", none);
  EXPECT_TRUE(none.empty());
}

TEST(
  ScfaString,
  WordStarts
)
{
  fa::string text("hello brave world");
  EXPECT_EQ(scfa::STR_GetNextWordStartIndex(text, 0), 6);
  EXPECT_EQ(scfa::STR_GetNextWordStartIndex(text, 6), 12);
  EXPECT_EQ(scfa::STR_GetNextWordStartIndex(text, 12), 17);
  EXPECT_EQ(scfa::STR_GetNextWordStartIndex(text, 40), 17);
  EXPECT_EQ(scfa::STR_GetWordStartIndex(text, 8), 6);
  EXPECT_EQ(scfa::STR_GetWordStartIndex(text, 6), 0);
  EXPECT_EQ(scfa::STR_GetWordStartIndex(text, 12), 6);
  EXPECT_EQ(scfa::STR_GetWordStartIndex(text, 17), 12);
  fa::string single("x");
  EXPECT_EQ(scfa::STR_GetWordStartIndex(single, 1), 0);
  fa::string empty;
  EXPECT_EQ(scfa::STR_GetNextWordStartIndex(empty, 0), 0);
}

TEST(
  ScfaString,
  PrefixesAndSuffixes
)
{
  EXPECT_TRUE(scfa::STR_EndsWith("abc", "bc"));
  EXPECT_FALSE(scfa::STR_EndsWith("abc", "abc"));
  EXPECT_TRUE(scfa::STR_EndsWith("abc", ""));
  EXPECT_FALSE(scfa::STR_EndsWith("", ""));
  EXPECT_FALSE(scfa::STR_EndsWith("abc", "xbc"));
  EXPECT_TRUE(scfa::STR_EndsWithNoCase("file.LUA", ".lua"));
  EXPECT_FALSE(scfa::STR_EndsWithNoCase(".lua", ".LUA"));
  EXPECT_TRUE(scfa::STR_StartsWith("abc", "ab"));
  EXPECT_TRUE(scfa::STR_StartsWith("abc", ""));
  EXPECT_TRUE(scfa::STR_StartsWith("abc", "abc"));
  EXPECT_FALSE(scfa::STR_StartsWith("ab", "abc"));
  EXPECT_TRUE(scfa::STR_StartsWithNoCase("/LUA/x", "/lua/"));
  EXPECT_FALSE(scfa::STR_StartsWithNoCase("/lux", "/lua"));
}

TEST(
  ScfaString,
  CaseInsensitiveComparisons
)
{
  EXPECT_TRUE(scfa::STR_EqualsNoCaseN("ABCdef", "abcXYZ", 3));
  EXPECT_FALSE(scfa::STR_EqualsNoCaseN("ABCdef", "abcXYZ", 4));
  EXPECT_TRUE(scfa::STR_EqualsNoCaseN(nullptr, nullptr, 0));
  EXPECT_FALSE(scfa::STR_EqualsNoCaseN(nullptr, "a", 1));
  EXPECT_TRUE(scfa::STR_EqualsNoCaseN("ab", "AB", 5));
  EXPECT_FALSE(scfa::STR_EqualsNoCaseN("ab", "abc", 5));

  EXPECT_EQ(scfa::STR_CompareNoCase("abc", "ABC"), 0);
  EXPECT_LT(scfa::STR_CompareNoCase("abc", "ABD"), 0);
  EXPECT_GT(scfa::STR_CompareNoCase("b", "A"), 0);
  EXPECT_EQ(scfa::STR_CompareNoCase(nullptr, nullptr), 0);
  EXPECT_EQ(scfa::STR_CompareNoCase(nullptr, "a"), -1);
  EXPECT_EQ(scfa::STR_CompareNoCase("a", nullptr), 1);

  EXPECT_TRUE(scfa::STR_EqualsNoCase("Hello", "hELLO"));
  EXPECT_FALSE(scfa::STR_EqualsNoCase("Hello", "Hell"));
  EXPECT_TRUE(scfa::STR_EqualsNoCase(nullptr, nullptr));
  EXPECT_FALSE(scfa::STR_EqualsNoCase("a", nullptr));

  EXPECT_TRUE(scfa::STR_ContainsNoCase("Hello World", "O wO"));
  EXPECT_FALSE(scfa::STR_ContainsNoCase("Hello World", "xyz"));
  EXPECT_TRUE(scfa::STR_ContainsNoCase("abc", ""));
  EXPECT_TRUE(scfa::STR_ContainsNoCase(nullptr, nullptr));
  EXPECT_FALSE(scfa::STR_ContainsNoCase(nullptr, "a"));
}

TEST(
  ScfaString,
  FileNameOrderIsCaseInsensitiveWithACaseTieBreak
)
{
  EXPECT_TRUE(scfa::STR_FileNameOrderLess("abc", "ABD"));
  EXPECT_FALSE(scfa::STR_FileNameOrderLess("ABD", "abc"));
  EXPECT_TRUE(scfa::STR_FileNameOrderLess("ABC", "abc"));
  EXPECT_FALSE(scfa::STR_FileNameOrderLess("abc", "ABC"));
  EXPECT_FALSE(scfa::STR_FileNameOrderLess("abc", "abc"));
  EXPECT_TRUE(scfa::STR_FileNameOrderLess("ab", "abc"));
  // Letters compare as upper case, so '_' (0x5F) sorts after them.
  EXPECT_TRUE(scfa::STR_FileNameOrderLess("a_", "a_b"));
  EXPECT_TRUE(scfa::STR_FileNameOrderLess("az", "a_"));
  std::mt19937 rng(9);
  const char alphabet[] = {'a', 'B', 'b', '_', 'A'};
  for (int i = 0; i < 5000; ++i) {
    const std::string a = RandomOf(rng, alphabet, sizeof(alphabet), 4);
    const std::string b = RandomOf(rng, alphabet, sizeof(alphabet), 4);
    const bool less = scfa::STR_FileNameOrderLess(a.c_str(), b.c_str());
    const bool greater = scfa::STR_FileNameOrderLess(b.c_str(), a.c_str());
    ASSERT_FALSE(less && greater) << a << " " << b;
    ASSERT_EQ(!less && !greater, a == b) << a << " " << b;
  }
}

TEST(
  ScfaString,
  IdentifiersAndNumbers
)
{
  EXPECT_TRUE(scfa::STR_IsIdent("_a1"));
  EXPECT_TRUE(scfa::STR_IsIdent("Z"));
  EXPECT_FALSE(scfa::STR_IsIdent(""));
  EXPECT_FALSE(scfa::STR_IsIdent("1a"));
  EXPECT_FALSE(scfa::STR_IsIdent("a-b"));

  EXPECT_EQ(scfa::STR_ParseUInt32("123"), 123);
  EXPECT_EQ(scfa::STR_ParseUInt32("0x1F"), 31);
  EXPECT_EQ(scfa::STR_ParseUInt32("0X1f"), 31);
  EXPECT_EQ(scfa::STR_ParseUInt32("12abc"), 12);
  EXPECT_EQ(scfa::STR_ParseUInt32(nullptr), 0);
  EXPECT_EQ(scfa::STR_Xtoi("ff"), 255);
  EXPECT_EQ(scfa::STR_Xtoi("7fffFFFF"), 0x7FFFFFFF);
  // The digit loop shifts before it looks at the character.
  EXPECT_EQ(scfa::STR_Xtoi("1g"), 16);
  EXPECT_EQ(scfa::STR_Xtoi(""), 0);
  EXPECT_EQ(scfa::STR_Xtoi(nullptr), 0);

  for (const char c : {' ', '\t', '\n', '\r', '\f', '\v'}) {
    EXPECT_TRUE(scfa::STR_IsAsciiWhitespace(c)) << static_cast<int>(c);
  }
  EXPECT_FALSE(scfa::STR_IsAsciiWhitespace('a'));
  EXPECT_FALSE(scfa::STR_IsAsciiWhitespace('\0'));
  EXPECT_EQ(scfa::STR_GetWhitespaceCharacters().view(), " \n\t\r");
}

TEST(
  ScfaString,
  WildcardTargetedCases
)
{
  EXPECT_TRUE(scfa::STR_MatchWildcard("abc", "abc"));
  EXPECT_FALSE(scfa::STR_MatchWildcard("abc", "abd"));
  EXPECT_TRUE(scfa::STR_MatchWildcard("abc", "a?c"));
  EXPECT_TRUE(scfa::STR_MatchWildcard("units.lua", "*.lua"));
  EXPECT_TRUE(scfa::STR_MatchWildcard("abc", "a*c"));
  EXPECT_FALSE(scfa::STR_MatchWildcard("ABC", "abc"));
  // A star that ends the pattern takes the rest of the text.
  EXPECT_TRUE(scfa::STR_MatchWildcard("abc", "*"));
  EXPECT_TRUE(scfa::STR_MatchWildcard("abc", "a*"));
  EXPECT_TRUE(scfa::STR_MatchWildcard("a", "a*"));
  EXPECT_TRUE(scfa::STR_MatchWildcard("", "*"));
  EXPECT_TRUE(scfa::STR_MatchWildcard("mod_info.lua", "*.*"));
  EXPECT_TRUE(scfa::STR_MatchWildcard("a.b.c", "*.*"));
  EXPECT_FALSE(scfa::STR_MatchWildcard("readme", "*.*"));
  EXPECT_TRUE(scfa::STR_MatchWildcard("units_db.lua", "units*"));
  EXPECT_FALSE(scfa::STR_MatchWildcard("unit", "units*"));
  // '?' takes a whole UTF-8 character in the case-sensitive matcher.
  EXPECT_TRUE(scfa::STR_MatchWildcard("\xC3\xA9", "?"));
  EXPECT_TRUE(scfa::STR_MatchWildcard("x\xE2\x82\xACy", "x?y"));
  EXPECT_FALSE(scfa::STR_MatchWildcard(nullptr, "*"));
  EXPECT_FALSE(scfa::STR_MatchWildcard("a", nullptr));

  // The case-insensitive matcher lets a trailing star take the rest.
  EXPECT_TRUE(scfa::STR_MatchWildcard("ABC", "a*", false));
  EXPECT_TRUE(scfa::STR_MatchWildcard("Units.LUA", "*.lua", false));
  EXPECT_FALSE(scfa::STR_MatchWildcard("Units.LUA", "*.lux", false));

  EXPECT_TRUE(scfa::STR_WildcardValidPrefix("ab", "abc"));
  EXPECT_FALSE(scfa::STR_WildcardValidPrefix("abd", "abc"));
  EXPECT_TRUE(scfa::STR_WildcardValidPrefix("abc", "*x"));
  EXPECT_TRUE(scfa::STR_WildcardValidPrefix("", "abc"));
  EXPECT_TRUE(scfa::STR_WildcardValidPrefix("AB", "abc", false));
  EXPECT_FALSE(scfa::STR_WildcardValidPrefix(nullptr, "a"));
}

TEST(
  ScfaString,
  CaseSensitiveWildcardMatchesItsReference
)
{
  std::mt19937 rng(10);
  const char textAlphabet[] = {'a', 'b', 'A'};
  const char patternAlphabet[] = {'a', 'b', 'A', '?', '*'};
  for (int i = 0; i < 30000; ++i) {
    const std::string text = RandomOf(rng, textAlphabet, sizeof(textAlphabet), 6);
    const std::string pattern = RandomOf(rng, patternAlphabet, sizeof(patternAlphabet), 5);
    ASSERT_EQ(
      scfa::STR_MatchWildcard(text.c_str(), pattern.c_str()), ReferenceMatchCaseSensitive(text.c_str(), pattern.c_str())
    ) << "'"
      << text << "' against '" << pattern << "'";
    ASSERT_EQ(
      scfa::STR_MatchWildcard(text.c_str(), pattern.c_str()), ReferenceMatch(text.c_str(), pattern.c_str(), false)
    ) << "'"
      << text << "' against '" << pattern << "'";
  }
}

TEST(
  ScfaString,
  CaseInsensitiveWildcardMatchesItsReference
)
{
  std::mt19937 rng(11);
  const char textAlphabet[] = {'a', 'b', 'A'};
  const char patternAlphabet[] = {'a', 'b', 'B', '?', '*'};
  for (int i = 0; i < 30000; ++i) {
    const std::string text = RandomOf(rng, textAlphabet, sizeof(textAlphabet), 6);
    const std::string pattern = RandomOf(rng, patternAlphabet, sizeof(patternAlphabet), 5);
    ASSERT_EQ(
      scfa::STR_MatchWildcard(text.c_str(), pattern.c_str(), false), ReferenceMatch(text.c_str(), pattern.c_str(), true)
    ) << "'"
      << text << "' against '" << pattern << "'";
    ASSERT_EQ(
      scfa::STR_WildcardValidPrefix(text.c_str(), pattern.c_str(), false),
      ReferenceValidPrefix(text.c_str(), pattern.c_str(), true)
    ) << "prefix '"
      << text << "' of '" << pattern << "'";
  }
}

TEST(
  ScfaString,
  ReplaceWithinTheCapacity
)
{
  fa::string path("a\\b\\c");
  EXPECT_EQ(scfa::STR_Replace(path, "\\", "/", 1u), 2);
  EXPECT_EQ(path.view(), "a/b/c");
  fa::string unchanged("a\\b");
  EXPECT_EQ(scfa::STR_Replace(unchanged, "\\", "/", 0u), 0);
  EXPECT_EQ(unchanged.view(), "a\\b");
  fa::string stamp("12:34:56");
  EXPECT_EQ(scfa::STR_Replace(stamp, ":", "", 1u), 2);
  EXPECT_EQ(stamp.view(), "123456");
  fa::string grown("aaa");
  EXPECT_EQ(scfa::STR_Replace(grown, "a", "aa", 1u), 3);
  EXPECT_EQ(grown.view(), "aaaaaa");
  fa::string none("abc");
  EXPECT_EQ(scfa::STR_Replace(none, "x", "y", 1u), 0);
}

/**
 * Bug: STR_Replace calls a string replace that grows the buffer. fa::string::replace returns
 * false instead when the result does not fit the current capacity, and STR_Replace ignores
 * that: the text stays and the count still goes up. Minimal input: "xx" with "x" ->
 * "yyyyyyyyyy" gives "yyyyyyyyyyx" and 2.
 */
TEST(
  ScfaString,
  DISABLED_ReplaceGrowsPastTheCapacity
)
{
  fa::string s("xx");
  EXPECT_EQ(scfa::STR_Replace(s, "x", "yyyyyyyyyy", 1u), 2);
  EXPECT_EQ(s.view(), std::string(20, 'y'));
}

TEST(
  ScfaString,
  ChopTrimAndCase
)
{
  EXPECT_EQ(scfa::STR_Chop("abc", 'c').view(), "ab");
  EXPECT_EQ(scfa::STR_Chop("abc", 'x').view(), "abc");
  EXPECT_EQ(scfa::STR_Chop("abc", '\0').view(), "ab");
  EXPECT_EQ(scfa::STR_Chop("", 'c').view(), "");
  EXPECT_EQ(scfa::STR_Chop(nullptr, 'c').view(), "");

  EXPECT_EQ(scfa::STR_TrimWhitespace("  \t a b \r\n").view(), "a b");
  EXPECT_EQ(scfa::STR_TrimWhitespace(" \t\r\n ").view(), "");
  EXPECT_EQ(scfa::STR_TrimWhitespace("x").view(), "x");
  EXPECT_TRUE(scfa::STR_TrimWhitespace(nullptr).empty());

  const bool lowerInPlace = scfa::str_LowerInPlace;
  for (const bool inPlace : {true, false}) {
    scfa::str_LowerInPlace = inPlace;
    EXPECT_EQ(scfa::STR_ToLower("MiXeD Case 123 \xC4").view(), "mixed case 123 \xC4") << inPlace;
    EXPECT_EQ(scfa::STR_ToLower("A Much Longer Text Than Fifteen").view(), "a much longer text than fifteen")
      << inPlace;
  }
  scfa::str_LowerInPlace = lowerInPlace;
  EXPECT_EQ(scfa::STR_ToUpper("MiXeD case 123").view(), "MIXED CASE 123");
}

TEST(
  ScfaString,
  FilenameHelpers
)
{
  fa::string mixed("Maps\\Foo/BAR.Scmap");
  scfa::STR_NormalizeFilenameLowerSlash(mixed);
  EXPECT_EQ(mixed.view(), "maps/foo/bar.scmap");
  std::string stdMixed("Maps\\Foo/BAR.Scmap");
  scfa::STR_NormalizeFilenameLowerSlash(stdMixed);
  EXPECT_EQ(stdMixed, "maps/foo/bar.scmap");

  const bool lowerInPlace = scfa::str_LowerInPlace;
  for (const bool inPlace : {true, false}) {
    scfa::str_LowerInPlace = inPlace;
    fa::string canon;
    scfa::STR_CanonizeFilename(&canon, "Maps/Foo\\Bar.SCMAP");
    EXPECT_EQ(canon.view(), "maps\\foo\\bar.scmap") << inPlace;
    scfa::STR_CanonizeFilename(&canon, nullptr);
    EXPECT_TRUE(canon.empty()) << inPlace;
  }
  scfa::str_LowerInPlace = lowerInPlace;

  // A source inside the string itself: the whole text, then a tail of it.
  fa::string self("Some/Long/Path/Name.LUA");
  scfa::STR_CanonizeFilename(&self, self.c_str());
  EXPECT_EQ(self.view(), "some\\long\\path\\name.lua");
  scfa::STR_CanonizeFilename(&self, self.c_str() + 10);
  EXPECT_EQ(self.view(), "path\\name.lua");
  scfa::STR_CanonizeFilename(nullptr, "x");

  fa::string init;
  EXPECT_EQ(scfa::STR_InitFilename(&init, "A/B"), &init);
  EXPECT_EQ(init.view(), "a\\b");
  fa::string set;
  EXPECT_EQ(scfa::STR_SetFilename(&set, "C/D"), &set);
  EXPECT_EQ(set.view(), "c\\d");
  fa::string copy;
  EXPECT_EQ(scfa::STR_CopyFilename(&copy, &init), &copy);
  EXPECT_EQ(copy.view(), "a\\b");
  EXPECT_EQ(scfa::STR_InitFilename(nullptr, "x"), nullptr);
}

TEST(
  ScfaString,
  PrintfAtAndPastTheStackBuffer
)
{
  EXPECT_EQ(scfa::STR_Printf("%d-%s", 42, "x").view(), "42-x");
  EXPECT_EQ(scfa::STR_Printf("").view(), "");
  const fa::string exact = scfa::STR_Printf("%0255d", 7);
  EXPECT_EQ(exact.size(), 255u);
  const fa::string past = scfa::STR_Printf("%0256d", 7);
  EXPECT_EQ(past.size(), 256u);
  const fa::string long1000 = scfa::STR_Printf("%01000d", 5);
  ASSERT_EQ(long1000.size(), 1000u);
  EXPECT_EQ(long1000.view(), std::string(999, '0') + "5");
}

// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// fa::string and fa::scoped_string (src/legacy/containers/String.h, String.cpp) against
// std::string.

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <functional>
#include <random>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "legacy/containers/String.h"
#include "scfa/core/utils/Global.h"

namespace
{
  [[nodiscard]] std::string Text(
    const std::size_t n,
    const char first = 'a'
  )
  {
    std::string out;
    for (std::size_t i = 0; i < n; ++i) {
      out.push_back(static_cast<char>(first + static_cast<char>(i % 26u)));
    }
    return out;
  }

  /**
   * The invariants every fa::string keeps, whatever its contents.
   */
  [[nodiscard]] ::testing::AssertionResult IsWellFormed(
    const fa::string& s
  )
  {
    if (!s.basic_sanity()) {
      return ::testing::AssertionFailure() << "basic_sanity() is false";
    }
    if (s.capacity() < 15u) {
      return ::testing::AssertionFailure() << "capacity " << s.capacity() << " below the inline 15";
    }
    if (s.is_sso() != (s.capacity() == 15u)) {
      return ::testing::AssertionFailure() << "is_sso() disagrees with capacity " << s.capacity();
    }
    if (s.c_str()[s.size()] != '\0') {
      return ::testing::AssertionFailure() << "no terminator at size " << s.size();
    }
    if (s.data() != s.c_str()) {
      return ::testing::AssertionFailure() << "data() and c_str() differ";
    }
    return ::testing::AssertionSuccess();
  }

  [[nodiscard]] std::size_t Pick(
    std::mt19937& rng,
    const std::size_t maxInclusive
  )
  {
    return std::uniform_int_distribution<std::size_t>(0, maxInclusive)(rng);
  }
} // namespace

TEST(
  FaString,
  DefaultIsEmptyAndInline
)
{
  const fa::string s;
  EXPECT_TRUE(s.empty());
  EXPECT_EQ(s.size(), 0u);
  EXPECT_EQ(s.capacity(), 15u);
  EXPECT_TRUE(s.is_sso());
  EXPECT_STREQ(s.c_str(), "");
  EXPECT_TRUE(IsWellFormed(s));
}

TEST(
  FaString,
  ConstructorsAtTheInlineBoundary
)
{
  for (const std::size_t n : {0u, 1u, 14u, 15u, 16u, 17u, 100u}) {
    SCOPED_TRACE(n);
    const std::string text = Text(n);
    const fa::string fromChars(text.c_str());
    const fa::string fromView(std::string_view{text});
    const fa::string fromPointerAndSize(text.data(), n);
    const fa::string fromRange(text.data(), text.data() + n);
    for (const fa::string* s : {&fromChars, &fromView, &fromPointerAndSize, &fromRange}) {
      EXPECT_EQ(s->view(), text);
      EXPECT_TRUE(IsWellFormed(*s));
      // Up to 15 characters inline; past that, the heap block is exactly the size.
      EXPECT_EQ(s->capacity(), n <= 15u ? 15u : n);
    }
  }
  const fa::string fromNull(static_cast<const char*>(nullptr));
  EXPECT_TRUE(fromNull.empty());
  const fa::string fromNullRange(nullptr, 5uz);
  EXPECT_TRUE(fromNullRange.empty());
  const char* const text = "abc";
  const fa::string backwards(text + 2, text);
  EXPECT_TRUE(backwards.empty());
}

TEST(
  FaString,
  CopyAndAssignBetweenInlineAndHeap
)
{
  const fa::string shortText("short");
  const fa::string longText(Text(40));
  for (const fa::string* source : {&shortText, &longText}) {
    for (const fa::string* start : {&shortText, &longText}) {
      fa::string target(*start);
      EXPECT_EQ(target.view(), start->view());
      target = *source;
      EXPECT_EQ(target.view(), source->view());
      EXPECT_TRUE(IsWellFormed(target));
      if (!source->is_sso()) {
        EXPECT_NE(target.c_str(), source->c_str());
      }
    }
  }
  fa::string self(Text(30));
  const fa::string& alias = self;
  self = alias;
  EXPECT_EQ(self.view(), Text(30));
  fa::string& mutableAlias = self;
  self = std::move(mutableAlias);
  EXPECT_EQ(self.view(), Text(30));
}

TEST(
  FaString,
  MoveLeavesTheSourceEmptyAndInline
)
{
  fa::string heap(Text(50));
  const char* const storage = heap.c_str();
  fa::string moved(std::move(heap));
  EXPECT_EQ(moved.c_str(), storage);
  EXPECT_TRUE(heap.empty());
  EXPECT_TRUE(heap.is_sso());
  EXPECT_TRUE(IsWellFormed(heap));

  fa::string target("x");
  target = std::move(moved);
  EXPECT_EQ(target.c_str(), storage);
  EXPECT_TRUE(moved.empty());
  heap = "reused";
  EXPECT_EQ(heap.view(), "reused");
}

TEST(
  FaString,
  GrowthFollowsMsvc8
)
{
  // MSVC8's _Grow: the new capacity is need | 15, or capacity + capacity / 2 when need | 15
  // is less than half again the old capacity.
  fa::string s;
  std::vector<std::size_t> capacities{s.capacity()};
  for (int i = 0; i < 200; ++i) {
    ASSERT_TRUE(s.push_back('x'));
    if (capacities.back() != s.capacity()) {
      capacities.push_back(s.capacity());
    }
  }
  EXPECT_EQ(capacities, (std::vector<std::size_t>{15, 31, 47, 70, 105, 157, 235}));
  EXPECT_EQ(s.size(), 200u);
}

TEST(
  FaString,
  SelfAppendAcrossTheInlineBoundary
)
{
  fa::string s("abcdefghij");
  s += s;
  EXPECT_EQ(s.view(), "abcdefghijabcdefghij");
  s.append(s.c_str() + 5, 10);
  EXPECT_EQ(s.view(), "abcdefghijabcdefghijfghijabcde");
  s += s;
  EXPECT_EQ(s.size(), 60u);
  EXPECT_EQ(s.view().substr(30), "abcdefghijabcdefghijfghijabcde");
  EXPECT_TRUE(IsWellFormed(s));
}

TEST(
  FaString,
  RandomOpsMatchStdString
)
{
  for (unsigned seed = 1; seed <= 6; ++seed) {
    std::mt19937 rng(seed);
    fa::string s;
    std::string ref;
    for (int step = 0; step < 3000; ++step) {
      const unsigned op = rng() % 20u;
      SCOPED_TRACE(::testing::Message() << "seed " << seed << " step " << step << " op " << op);
      const std::string piece = Text(Pick(rng, 20), static_cast<char>('A' + rng() % 26u));
      switch (op) {
      case 0:
        ASSERT_TRUE(s.append(piece.data(), piece.size()));
        ref += piece;
        break;
      case 1:
        ASSERT_TRUE(s.append(std::string_view{piece}));
        ref += piece;
        break;
      case 2: {
        const std::size_t count = Pick(rng, 20);
        ASSERT_TRUE(s.append(count, '#'));
        ref.append(count, '#');
        break;
      }
      case 3:
        ASSERT_TRUE(s.push_back('z'));
        ref.push_back('z');
        break;
      case 4:
        s += piece.c_str();
        ref += piece;
        break;
      case 5: {
        const fa::string other(piece.c_str());
        s += other;
        ref += piece;
        break;
      }
      case 6: {
        const std::size_t pos = Pick(rng, ref.size() + 2);
        const std::size_t count = (rng() & 1u) != 0u ? fa::string::npos : Pick(rng, 10);
        s.erase(pos, count);
        if (pos < ref.size()) {
          ref.erase(pos, count);
        }
        break;
      }
      case 7: {
        const std::size_t n = Pick(rng, ref.size() + 30);
        ASSERT_TRUE(s.resize(n, '-'));
        ref.resize(n, '-');
        break;
      }
      case 8:
        if (rng() % 4u == 0u) {
          s.clear();
          ref.clear();
        }
        break;
      case 9: {
        const std::size_t n = Pick(rng, 200);
        s.reserve(n);
        ASSERT_GE(s.capacity(), std::min<std::size_t>(n, fa::string::maxCapGuard));
        break;
      }
      case 10: {
        // replace never grows: it reports false and leaves the text when the result doesn't fit.
        const std::size_t pos = Pick(rng, ref.size());
        const std::size_t count = Pick(rng, 8);
        const std::size_t removed = std::min(count, ref.size() - pos);
        const bool fits = ref.size() - removed + piece.size() <= s.capacity();
        ASSERT_EQ(s.replace(pos, count, piece), fits);
        if (fits) {
          ref.replace(pos, count, piece);
        }
        break;
      }
      case 11: {
        const std::size_t count = Pick(rng, 25);
        s.assign(count, '*');
        ref.assign(count, '*');
        break;
      }
      case 12:
        s.assign(piece.data(), piece.size());
        ref = piece;
        break;
      case 13: {
        const fa::string source(piece.c_str());
        const std::size_t pos = Pick(rng, piece.size());
        const std::size_t count = (rng() & 1u) != 0u ? fa::string::npos : Pick(rng, 10);
        s.assign(source, pos, count);
        ref = piece.substr(pos, count);
        break;
      }
      case 14:
        s = piece.c_str();
        ref = piece;
        break;
      case 15:
        s.assign(ref.size(), 'r');
        ref.assign(ref.size(), 'r');
        break;
      case 16: {
        const std::size_t from = Pick(rng, ref.size() + 2);
        const std::size_t length = (rng() & 1u) != 0u ? fa::string::npos : Pick(rng, 12);
        const fa::string sub = s.substr(from, length);
        ASSERT_EQ(sub.view(), from < ref.size() ? ref.substr(from, length) : std::string());
        ASSERT_TRUE(IsWellFormed(sub));
        break;
      }
      case 17:
        s += s;
        ref += ref;
        if (ref.size() > 2000) {
          s.clear();
          ref.clear();
        }
        break;
      case 18: {
        const fa::string copy(s);
        s = copy + piece.c_str();
        ref += piece;
        break;
      }
      default: {
        const fa::string other(piece.c_str());
        s = other + std::string_view{"|"} + s;
        ref = piece + "|" + ref;
        if (ref.size() > 2000) {
          s.clear();
          ref.clear();
        }
        break;
      }
      }
      ASSERT_EQ(s.view(), ref);
      ASSERT_EQ(s.to_std(), ref);
      ASSERT_EQ(s.size(), ref.size());
      ASSERT_EQ(s.empty(), ref.empty());
      ASSERT_TRUE(IsWellFormed(s));
    }
  }
}

TEST(
  FaString,
  FindMatchesStdString
)
{
  std::mt19937 rng(77);
  for (int step = 0; step < 3000; ++step) {
    std::string text;
    const std::size_t length = Pick(rng, 40);
    for (std::size_t i = 0; i < length; ++i) {
      text.push_back(static_cast<char>('a' + rng() % 3u));
    }
    std::string needle;
    const std::size_t needleLength = Pick(rng, 4);
    for (std::size_t i = 0; i < needleLength; ++i) {
      needle.push_back(static_cast<char>('a' + rng() % 3u));
    }
    const std::size_t pos = Pick(rng, length + 2);
    const fa::string s(text.c_str());
    SCOPED_TRACE(::testing::Message() << "'" << text << "' find '" << needle << "' from " << pos);
    ASSERT_EQ(s.find(std::string_view{needle}, pos), text.find(needle, pos));
    ASSERT_EQ(s.find(needle.data(), pos, needle.size()), text.find(needle.data(), pos, needle.size()));
    if (pos <= length) {
      ASSERT_EQ(s.find(needle.empty() ? 'a' : needle[0], pos), text.find(needle.empty() ? 'a' : needle[0], pos));
    }
  }
  const fa::string s("abc");
  EXPECT_EQ(s.find('a', 4), fa::string::npos);
  EXPECT_EQ(s.find(nullptr, 0, 2), fa::string::npos);
  EXPECT_EQ(s.find(nullptr, 1, 0), 1u);
}

TEST(
  FaString,
  CompareAndEquality
)
{
  std::mt19937 rng(5);
  for (int step = 0; step < 2000; ++step) {
    const std::string a = Text(Pick(rng, 5), static_cast<char>('a' + rng() % 2u));
    const std::string b = Text(Pick(rng, 5), static_cast<char>('a' + rng() % 2u));
    const fa::string lhs(a.c_str());
    const fa::string rhs(b.c_str());
    const int expected = a.compare(b);
    const auto sign = [](const int v) {
      return (v > 0) - (v < 0);
    };
    ASSERT_EQ(sign(lhs.compare(std::string_view{b})), sign(expected)) << a << " vs " << b;
    ASSERT_EQ(sign(lhs.compare(b.c_str())), sign(expected));
    ASSERT_EQ(lhs < rhs, a < b);
    ASSERT_EQ(lhs == rhs, a == b);
    ASSERT_EQ(lhs == std::string_view{b}, a == b);
    ASSERT_EQ(std::string_view{b} == lhs, a == b);
    ASSERT_EQ(lhs == b.c_str(), a == b);
    ASSERT_EQ(b.c_str() == lhs, a == b);
    const std::size_t pos = Pick(rng, a.size() + 1);
    const std::size_t count = (rng() & 1u) != 0u ? fa::string::npos : Pick(rng, 4);
    if (pos <= a.size()) {
      ASSERT_EQ(sign(lhs.compare(pos, count, std::string_view{b})), sign(a.compare(pos, count, b)));
      ASSERT_EQ(sign(lhs.compare(pos, count, b.data(), b.size())), sign(a.compare(pos, count, b)));
    }
  }
  const fa::string empty;
  EXPECT_TRUE(empty == static_cast<const char*>(nullptr));
  EXPECT_EQ(empty.compare(static_cast<const char*>(nullptr)), 0);
  EXPECT_EQ(fa::string("ab").compare(0, 2, nullptr, 3), 1);
}

TEST(
  FaString,
  EqualsNoCaseFoldsAsciiOnly
)
{
  const fa::string s("Hello World");
  EXPECT_TRUE(s.equals_no_case("hello world"));
  EXPECT_TRUE(s.equals_no_case(std::string_view{"HELLO WORLD"}));
  EXPECT_FALSE(s.equals_no_case("hello worl"));
  EXPECT_FALSE(s.equals_no_case(static_cast<const char*>(nullptr)));
  EXPECT_TRUE(fa::string().equals_no_case(static_cast<const char*>(nullptr)));
  EXPECT_FALSE(fa::string("\xC4").equals_no_case("\xE4"));
}

TEST(
  FaString,
  AssignWithAPositionPastTheEndThrows
)
{
  const fa::string source("abc");
  fa::string target("keep");
  EXPECT_THROW(target.assign(source, 4), std::out_of_range);
  target.assign(source, 3);
  EXPECT_TRUE(target.empty());
  target.assign(source, 1, 1);
  EXPECT_EQ(target.view(), "b");
}

TEST(
  FaString,
  AssignFromItselfWithAnOffset
)
{
  fa::string s(Text(30));
  s.assign(s, 10, 5);
  EXPECT_EQ(s.view(), Text(30).substr(10, 5));
  s.assign(s, 1);
  EXPECT_EQ(s.view(), Text(30).substr(11, 4));
  s.assign(s, 4);
  EXPECT_TRUE(s.empty());
}

TEST(
  FaString,
  ResetAndAssignReleasesTheOldBuffer
)
{
  fa::string s(Text(40));
  const fa::string source("tiny");
  s.reset_and_assign(source);
  EXPECT_EQ(s.view(), "tiny");
  EXPECT_TRUE(s.is_sso());
  fa::string& alias = s;
  s.reset_and_assign(alias);
  EXPECT_EQ(s.view(), "tiny");
}

TEST(
  FaString,
  OwnedAssignmentsGiveExactCapacities
)
{
  fa::string s("abc");
  s.assign_owned(std::string_view{Text(20)});
  EXPECT_EQ(s.view(), Text(20));
  EXPECT_EQ(s.capacity(), 20u);
  s.assign_owned("x");
  EXPECT_EQ(s.view(), "x");
  EXPECT_TRUE(s.is_sso());
  s.assign_owned_strong(std::string_view{Text(33)});
  EXPECT_EQ(s.capacity(), 33u);
  s.assign_owned_strong(s.view().substr(3, 4)); // a view of itself, copied before the swap
  EXPECT_EQ(s.view(), Text(33).substr(3, 4));
  s.assign_owned_strong(static_cast<const char*>(nullptr));
  EXPECT_TRUE(s.empty());
  EXPECT_TRUE(IsWellFormed(s));
}

TEST(
  FaString,
  CopiesOfEveryLengthPairMatchStdString
)
{
  // Both sides inline, in a block, and a short text left in a block.
  for (std::size_t from = 0; from <= 40; ++from) {
    for (std::size_t to = 0; to <= 40; ++to) {
      for (int shrunk = 0; shrunk < 2; ++shrunk) {
        const std::string sourceText = Text(to, 'k');
        fa::string source(Text(shrunk != 0 ? 60 : to, 'k').c_str());
        if (shrunk != 0) {
          source.erase(to); // the text is short, the block stays
        }
        ASSERT_EQ(source.view(), sourceText);

        fa::string target(Text(from).c_str());
        const std::size_t capacityBefore = target.capacity();
        const char* const storageBefore = target.c_str();
        target = source;
        ASSERT_EQ(target.view(), sourceText) << from << " <- " << to;
        ASSERT_TRUE(IsWellFormed(target));
        if (to <= capacityBefore && to != 0) {
          // What fits stays in the storage the string had.
          ASSERT_EQ(target.c_str(), storageBefore) << from << " <- " << to;
          ASSERT_EQ(target.capacity(), capacityBefore);
        }
        ASSERT_NE(target.c_str(), source.c_str());

        const fa::string copied(source);
        ASSERT_EQ(copied.view(), sourceText);
        ASSERT_TRUE(IsWellFormed(copied));
        ASSERT_EQ(copied.capacity(), to <= 15 ? 15u : to); // a copy takes no more than the text needs
        ASSERT_TRUE(copied == source);
        ASSERT_FALSE(copied < source);
      }
    }
  }
}

TEST(
  FaString,
  ZeroedStorageReadsAsEmpty
)
{
  // Engine structs are cleared as raw memory before their strings are built; such a string reads as empty.
  alignas(fa::string) unsigned char raw[sizeof(fa::string)] = {};
  const fa::string& zeroed = *reinterpret_cast<const fa::string*>(raw);
  const fa::string empty;
  EXPECT_FALSE(zeroed.basic_sanity());
  EXPECT_TRUE(zeroed.empty());
  EXPECT_STREQ(zeroed.data(), "");
  EXPECT_STREQ(zeroed.c_str(), "");
  EXPECT_EQ(zeroed.view(), std::string_view{});
  EXPECT_TRUE(zeroed == empty);
  EXPECT_TRUE(empty == zeroed);
  EXPECT_TRUE(zeroed == "");
  EXPECT_TRUE(zeroed == std::string_view{});
  EXPECT_FALSE(zeroed == "a");
  EXPECT_EQ(zeroed.compare(""), 0);
  EXPECT_LT(zeroed.compare("a"), 0);
  EXPECT_FALSE(zeroed < empty);
  EXPECT_TRUE(zeroed < fa::string("a"));
  EXPECT_TRUE(zeroed.to_std().empty());
  EXPECT_EQ(zeroed[0], '\0');
  EXPECT_EQ(zeroed.size(), 0u);
  EXPECT_FALSE(empty < zeroed);
  EXPECT_TRUE(zeroed.equals_no_case(""));
  EXPECT_FALSE(zeroed.equals_no_case("a"));
  EXPECT_EQ(zeroed.find('a'), fa::string::npos);
  EXPECT_EQ(zeroed.find(std::string_view{"a"}), fa::string::npos);
  EXPECT_FALSE(zeroed.contains('a'));
  EXPECT_TRUE(zeroed.starts_with(std::string_view{}));
  EXPECT_FALSE(zeroed.ends_with('a'));
  EXPECT_TRUE(zeroed.substr(0, 4).empty());
  // The engine hashes a string through its view.
  EXPECT_EQ(std::hash<std::string_view>{}(zeroed.view()), std::hash<std::string_view>{}(empty.view()));

  const fa::string copied(zeroed);
  EXPECT_TRUE(copied.empty());
  EXPECT_TRUE(IsWellFormed(copied));
  const fa::scoped_string scopedCopy(zeroed);
  EXPECT_TRUE(scopedCopy.empty());
  EXPECT_TRUE(IsWellFormed(scopedCopy));
  for (const char* const before : {"", "short", "text that is longer than fifteen"}) {
    SCOPED_TRACE(before);
    fa::string assigned(before);
    assigned = zeroed;
    EXPECT_TRUE(assigned.empty());
    EXPECT_TRUE(IsWellFormed(assigned));

    fa::string piece(before);
    piece.assign(zeroed, 0);
    EXPECT_TRUE(piece.empty());
    EXPECT_TRUE(IsWellFormed(piece));

    fa::string reset(before);
    reset.reset_and_assign(zeroed);
    EXPECT_TRUE(reset.empty());
    EXPECT_TRUE(IsWellFormed(reset));

    fa::string owned(before);
    owned.assign_owned(zeroed.view());
    EXPECT_TRUE(owned.empty());
    EXPECT_TRUE(IsWellFormed(owned));

    fa::string appended(before);
    appended += zeroed;
    EXPECT_EQ(appended.view(), std::string_view{before});
    EXPECT_TRUE(IsWellFormed(appended));
    EXPECT_EQ((appended + zeroed).view(), std::string_view{before});
    EXPECT_EQ((zeroed + appended).view(), std::string_view{before});
  }
}

TEST(
  FaString,
  ZeroedStorageTakesAText
)
{
  // The other direction: a text assigned into storage that was cleared and never built.
  for (const std::size_t n : {0u, 1u, 15u, 16u, 100u}) {
    SCOPED_TRACE(n);
    const std::string text = Text(n);
    const fa::string source(text.data(), n);
    {
      alignas(fa::string) unsigned char raw[sizeof(fa::string)] = {};
      fa::string& target = *reinterpret_cast<fa::string*>(raw);
      target = source;
      EXPECT_EQ(target.view(), text);
      EXPECT_TRUE(IsWellFormed(target));
      target.~string();
    }
    {
      alignas(fa::string) unsigned char raw[sizeof(fa::string)] = {};
      fa::string& target = *reinterpret_cast<fa::string*>(raw);
      target.assign(text.data(), n);
      EXPECT_EQ(target.view(), text);
      // An empty text leaves cleared storage as it is.
      EXPECT_TRUE(n == 0u || IsWellFormed(target));
      target.~string();
    }
    {
      alignas(fa::string) unsigned char raw[sizeof(fa::string)] = {};
      fa::string& target = *reinterpret_cast<fa::string*>(raw);
      target = text.c_str();
      EXPECT_EQ(target.view(), text);
      // An empty text leaves cleared storage as it is.
      EXPECT_TRUE(n == 0u || IsWellFormed(target));
      target.~string();
    }
  }
}

namespace
{
  /**
   * The bytes the engine's allocator counts as taken; exact for large blocks.
   */
  [[nodiscard]] std::size_t LiveHeapBytes()
  {
    scfa::HeapStats stats{};
    scfa::GetHeapInfo(&stats);
    return stats.inUse + stats.inSmallBlocks;
  }
} // namespace

// A short assign onto a long string used to write the characters over the pointer to its block,
// which nothing freed afterwards.
TEST(
  FaString,
  ShortAssignOverALongStringLosesNoBlock
)
{
#if __has_feature(thread_sanitizer)
  GTEST_SKIP() << "cannot work here: ThreadSanitizer brings its own new and delete (src/scfa/core/utils/Global.cpp)";
#endif
  constexpr std::size_t kLong = 4u << 20;
  const std::string longText(kLong, 'x');
  const std::size_t before = LiveHeapBytes();
  {
    fa::string s(longText.data(), longText.size());
    EXPECT_GE(LiveHeapBytes(), before + kLong / 2);
    s.assign("short", 5);
    EXPECT_EQ(s.view(), "short");
    EXPECT_TRUE(IsWellFormed(s));
  }
  EXPECT_LT(LiveHeapBytes(), before + kLong / 2) << "the long block is still taken";
  {
    fa::string s(longText.data(), longText.size());
    s.assign(s.c_str() + 7, 3); // a short piece of itself
    EXPECT_EQ(s.view(), "xxx");
  }
  EXPECT_LT(LiveHeapBytes(), before + kLong / 2);
}

/**
 * assign_owned released the old text before it copied the new one, so a piece of the string
 * itself was read after the free (a heap string) or after its first byte was cleared (inline).
 */
TEST(
  FaString,
  OwnedAssignOfAPieceOfItself
)
{
  for (const std::size_t length : {8u, 15u, 40u, 200u}) {
    for (const std::size_t from : {0u, 1u, 5u}) {
      for (const std::size_t count : {0u, 1u, 3u, 15u, 16u, 30u, 190u}) {
        if (from + count > length) {
          continue;
        }
        SCOPED_TRACE(::testing::Message() << "length " << length << " from " << from << " count " << count);
        const std::string text = Text(length);
        fa::string s(text.c_str());
        s.assign_owned(s.view().substr(from, count));
        EXPECT_EQ(s.view(), text.substr(from, count));
        EXPECT_TRUE(IsWellFormed(s));

        fa::string viaAssign(text.c_str());
        viaAssign.assign(viaAssign.c_str() + from, count);
        EXPECT_EQ(viaAssign.view(), text.substr(from, count));
        EXPECT_TRUE(IsWellFormed(viaAssign));

        fa::string viaStrong(text.c_str());
        viaStrong.assign_owned_strong(viaStrong.view().substr(from, count));
        EXPECT_EQ(viaStrong.view(), text.substr(from, count));
      }
      SCOPED_TRACE(::testing::Message() << "length " << length << " tail from " << from);
      const std::string text = Text(length);
      fa::string viaChars(text.c_str());
      viaChars = viaChars.c_str() + from;
      EXPECT_EQ(viaChars.view(), text.substr(from));
    }
  }
}

/**
 * replace moved the tail before it read the replacement, so a replacement taken from the string
 * itself was read from where it no longer stood.
 */
TEST(
  FaString,
  ReplaceWithAPieceOfItself
)
{
  std::mt19937 rng(91);
  for (int step = 0; step < 4000; ++step) {
    const std::string text = Text(Pick(rng, 40), static_cast<char>('a' + rng() % 20u));
    fa::string s(text.c_str());
    s.reserve(text.size() + Pick(rng, 40));
    const std::size_t pos = Pick(rng, text.size());
    const std::size_t count = Pick(rng, 10);
    const std::size_t from = Pick(rng, text.size());
    const std::size_t length = Pick(rng, text.size() - from);
    SCOPED_TRACE(
      ::testing::Message() << "step " << step << " '" << text << "' replace(" << pos << ", " << count << ") with ["
                           << from << ", +" << length << ")"
    );
    std::string ref = text;
    const std::size_t removed = std::min(count, ref.size() - pos);
    const bool fits = ref.size() - removed + length <= s.capacity();
    ASSERT_EQ(s.replace(pos, count, s.view().substr(from, length)), fits);
    if (fits) {
      ref.replace(pos, count, text.substr(from, length));
    }
    ASSERT_EQ(s.view(), ref);
    ASSERT_TRUE(IsWellFormed(s));
  }
}

TEST(
  FaString,
  TidyKeepsAPrefixInline
)
{
  fa::string s(Text(30));
  s.tidy(true, 5u);
  EXPECT_EQ(s.view(), Text(5));
  EXPECT_TRUE(s.is_sso());
}

TEST(
  FaString,
  ConcatenationOperators
)
{
  const fa::string a("abc");
  const fa::string b(Text(20));
  EXPECT_EQ((a + b).view(), "abc" + Text(20));
  EXPECT_EQ((a + std::string_view{"de"}).view(), "abcde");
  EXPECT_EQ((a + "xy").view(), "abcxy");
  EXPECT_EQ((a + static_cast<const char*>(nullptr)).view(), "abc");
  fa::string c;
  c += 'q';
  c += static_cast<const char*>(nullptr);
  EXPECT_EQ(c.view(), "q");
  EXPECT_EQ(static_cast<std::string_view>(c), "q");
  EXPECT_EQ(fa::string("ab")[1], 'b');
}

TEST(
  FaString,
  ZeroAndHighBytesAreOrdinaryCharacters
)
{
  std::mt19937 rng(11);
  const auto bytes = [&rng](const std::size_t n) {
    static constexpr char kBytes[] = {'\0', 'a', '\x7F', '\x80', '\xD0', '\xFF'};
    std::string out;
    for (std::size_t i = 0; i < n; ++i) {
      out.push_back(kBytes[rng() % sizeof(kBytes)]);
    }
    return out;
  };
  for (int step = 0; step < 5000; ++step) {
    SCOPED_TRACE(step);
    // Short ones differ early or are prefixes of each other; long ones have a block of their own.
    std::string refA = bytes(rng() % 4u + (step % 2 == 0 ? 0u : 16u));
    const std::string refB = (rng() % 3u) == 0u ? refA.substr(0, rng() % (refA.size() + 1u)) : bytes(rng() % 20u);
    fa::string a;
    fa::string b;
    a.assign_owned(std::string_view{refA});
    b.assign_owned(std::string_view{refB});
    ASSERT_EQ(a.view(), refA);
    ASSERT_EQ(a == b, refA == refB);
    ASSERT_EQ(a < b, refA < refB);
    ASSERT_EQ(a.compare(b.view()) < 0, refA.compare(refB) < 0);
    ASSERT_EQ(a.compare(b.view()) > 0, refA.compare(refB) > 0);
    const fa::string copy(a);
    ASSERT_EQ(copy.view(), refA);
    ASSERT_TRUE(a.append(b.data(), b.size()));
    refA += refB;
    ASSERT_EQ(a.view(), refA);
    ASSERT_EQ(a.c_str()[a.size()], '\0');
  }
}

TEST(
  FaString,
  ScopedStringOwnsItsCopy
)
{
  const fa::scoped_string fromChars("hello");
  EXPECT_EQ(fromChars.view(), "hello");
  const fa::scoped_string fromView(std::string_view{Text(25)});
  EXPECT_EQ(fromView.view(), Text(25));
  const fa::string plain(Text(18));
  fa::scoped_string fromString(plain);
  EXPECT_EQ(fromString.view(), Text(18));
  EXPECT_NE(fromString.c_str(), plain.c_str());
  fa::scoped_string copy(fromString);
  EXPECT_EQ(copy.view(), Text(18));

  const char* const storage = copy.c_str();
  fa::scoped_string moved(std::move(copy));
  EXPECT_EQ(moved.c_str(), storage);
  EXPECT_TRUE(copy.empty());

  copy = fromChars;
  EXPECT_EQ(copy.view(), "hello");
  copy = plain;
  EXPECT_EQ(copy.view(), Text(18));
  const fa::scoped_string& alias = copy;
  copy = alias;
  EXPECT_EQ(copy.view(), Text(18));
  copy = std::move(moved);
  EXPECT_EQ(copy.c_str(), storage);
  EXPECT_TRUE(moved.empty());
}

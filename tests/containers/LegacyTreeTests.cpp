// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// fa::set, fa::multiset, fa::map, fa::multimap (src/legacy/containers/Set.h, Map.h, RbTree.h)
// against their std:: counterparts, with the red-black invariants checked after every step.

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <random>
#include <set>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include "ContainerTestTypes.h"
#include "legacy/containers/Map.h"
#include "legacy/containers/Set.h"

namespace
{
  using scfa_container_tests::Values;

  template <class V>
  using RbNode = fa::detail::rb_node<V>;

  struct SetKey
  {
    [[nodiscard]] static const int& operator()(
      const int& v
    ) noexcept
    {
      return v;
    }
  };

  struct MapKey
  {
    template <class Pair>
    [[nodiscard]] static const int& operator()(
      const Pair& v
    ) noexcept
    {
      return v.first;
    }
  };

  using fa::detail::rb_links;

  template <class V, class KeyOf, class Less>
  struct RbWalk
  {
    const rb_links* head;
    KeyOf keyOf;
    Less less;
    std::size_t count = 0;
    int blackHeight = -1;
    const rb_links* first = nullptr;
    const rb_links* previous = nullptr;
    std::string error;

    RbWalk(
      const rb_links* const h,
      const KeyOf k,
      const Less l
    )
      : head(h)
      , keyOf(k)
      , less(l)
    {}

    [[nodiscard]] static const V& ValueOf(
      const rb_links* const n
    )
    {
      return static_cast<const RbNode<V>*>(n)->value;
    }

    void Walk(
      const rb_links* const n,
      const rb_links* const parent,
      const int blacks
    )
    {
      if (!error.empty()) {
        return;
      }
      if (n == nullptr) {
        if (blackHeight < 0) {
          blackHeight = blacks;
        } else if (blackHeight != blacks) {
          error = "two paths with different black counts";
        }
        return;
      }
      if (n->is_header()) {
        error = "a node whose next link is itself";
        return;
      }
      if (n->parent() != parent) {
        error = "a child whose parent link is wrong";
        return;
      }
      if (!n->is_black() && (fa::detail::rb_is_red(n->left) || fa::detail::rb_is_red(n->right))) {
        error = "a red node with a red child";
        return;
      }
      const int below = blacks + (n->is_black() ? 1 : 0);
      Walk(n->left, n, below);
      if (!error.empty()) {
        return;
      }
      if (previous != nullptr) {
        if (less(keyOf(ValueOf(n)), keyOf(ValueOf(previous)))) {
          error = "keys out of order";
          return;
        }
        if (previous->next != n) {
          error = "a next link that is not the next node in order";
          return;
        }
      }
      if (first == nullptr) {
        first = n;
      }
      previous = n;
      ++count;
      Walk(n->right, n, below);
    }
  };

  /**
   * The red-black, header and order-link invariants of an fa tree whose `end()` stands on `headNode`: colours,
   * black heights, parent links, key order, the header's root, smallest and largest, every `next`, and the size.
   */
  template <class V, class KeyOf, class Less = std::less<int>>
  [[nodiscard]] ::testing::AssertionResult IsValidRbTree(
    const RbNode<V>* const headNode,
    const std::size_t size,
    const KeyOf keyOf,
    const Less less = Less{}
  )
  {
    const rb_links* const head = headNode;
    if (head == nullptr || !head->is_header()) {
      return ::testing::AssertionFailure() << "the head's next link is not the head";
    }
    if (!head->is_black()) {
      return ::testing::AssertionFailure() << "the head is not black";
    }
    const rb_links* const root = head->parent();
    if (size == 0) {
      if (root != nullptr || head->left != head || head->right != head) {
        return ::testing::AssertionFailure() << "an empty tree's head has a root, a smallest or a largest node";
      }
      return ::testing::AssertionSuccess();
    }
    if (root == nullptr) {
      return ::testing::AssertionFailure() << "no root for size " << size;
    }
    if (!root->is_black()) {
      return ::testing::AssertionFailure() << "the root is red";
    }
    RbWalk<V, KeyOf, Less> walk{head, keyOf, less};
    walk.Walk(root, head, 0);
    if (!walk.error.empty()) {
      return ::testing::AssertionFailure() << walk.error;
    }
    if (walk.count != size) {
      return ::testing::AssertionFailure() << walk.count << " nodes for size " << size;
    }
    if (head->left != walk.first || head->right != walk.previous) {
      return ::testing::AssertionFailure() << "the head's smallest or largest link is stale";
    }
    if (walk.previous->next != head) {
      return ::testing::AssertionFailure() << "the largest node's next link is not the head";
    }
    return ::testing::AssertionSuccess();
  }

  template <class Map>
  [[nodiscard]] std::vector<std::pair<int, int>> Pairs(
    const Map& m
  )
  {
    std::vector<std::pair<int, int>> out;
    for (auto it = m.begin(); it != m.end(); ++it) {
      out.emplace_back(it->first, it->second);
    }
    return out;
  }

  template <class Set>
  [[nodiscard]] std::vector<int> StdValues(
    const Set& s
  )
  {
    return std::vector<int>(s.begin(), s.end());
  }

  [[nodiscard]] std::size_t Pick(
    std::mt19937& rng,
    const std::size_t maxInclusive
  )
  {
    return std::uniform_int_distribution<std::size_t>(0, maxInclusive)(rng);
  }

  /**
   * The position of `it` from `begin`, or -1 for `end`.
   */
  template <class It>
  [[nodiscard]] std::ptrdiff_t Offset(
    It begin,
    const It it,
    const It end
  )
  {
    return it == end ? -1 : std::distance(begin, it);
  }

  void RunSetRandomOps(
    const unsigned seed,
    const int steps,
    const unsigned keyRange
  )
  {
    std::mt19937 rng(seed);
    fa::set<int> s;
    fa::set<int> other;
    std::set<int> ref;
    std::set<int> otherRef;
    for (int step = 0; step < steps; ++step) {
      const unsigned op = rng() % 13u;
      const int key = static_cast<int>(rng() % keyRange);
      SCOPED_TRACE(::testing::Message() << "seed " << seed << " step " << step << " op " << op << " key " << key);
      switch (op) {
      case 0:
      case 1: {
        const auto result = s.insert(key);
        const auto expected = ref.insert(key);
        ASSERT_EQ(result.second, expected.second);
        ASSERT_EQ(*result.first, key);
        break;
      }
      case 2: {
        const auto result = s.insert(key + 0);
        ASSERT_EQ(result.second, ref.insert(key).second);
        ASSERT_EQ(*result.first, key);
        break;
      }
      case 3: {
        const auto result = s.emplace(key);
        ASSERT_EQ(result.second, ref.insert(key).second);
        ASSERT_EQ(*result.first, key);
        break;
      }
      case 4:
        ASSERT_EQ(static_cast<std::size_t>(s.erase(key)), ref.erase(key));
        break;
      case 5: {
        const auto it = s.find(key);
        ASSERT_EQ(it == s.end(), !ref.contains(key));
        if (it != s.end()) {
          const auto next = s.erase(it);
          const auto refNext = ref.erase(ref.find(key));
          ASSERT_EQ(Offset(s.begin(), next, s.end()), Offset(ref.begin(), refNext, ref.end()));
        }
        break;
      }
      case 6: {
        const int a = static_cast<int>(rng() % keyRange);
        const int lo = std::min(a, key);
        const int hi = std::max(a, key);
        const auto next = s.erase(s.lower_bound(lo), s.lower_bound(hi));
        ref.erase(ref.lower_bound(lo), ref.lower_bound(hi));
        ASSERT_TRUE(next == s.lower_bound(hi));
        break;
      }
      case 7: {
        ASSERT_EQ(static_cast<std::size_t>(s.count(key)), ref.count(key));
        ASSERT_EQ(Offset(s.begin(), s.find(key), s.end()), Offset(ref.begin(), ref.find(key), ref.end()));
        ASSERT_EQ(Offset(s.begin(), s.lower_bound(key), s.end()), Offset(ref.begin(), ref.lower_bound(key), ref.end()));
        ASSERT_EQ(Offset(s.begin(), s.upper_bound(key), s.end()), Offset(ref.begin(), ref.upper_bound(key), ref.end()));
        const auto range = s.equal_range(key);
        const auto refRange = ref.equal_range(key);
        ASSERT_EQ(Offset(s.begin(), range.first, s.end()), Offset(ref.begin(), refRange.first, ref.end()));
        ASSERT_EQ(Offset(s.begin(), range.second, s.end()), Offset(ref.begin(), refRange.second, ref.end()));
        break;
      }
      case 8: {
        std::vector<int> keys;
        for (std::size_t i = Pick(rng, 6); i > 0; --i) {
          keys.push_back(static_cast<int>(rng() % keyRange));
        }
        s.insert(keys.begin(), keys.end());
        ref.insert(keys.begin(), keys.end());
        break;
      }
      case 9:
        if (rng() % 10u == 0u) {
          s.clear();
          ref.clear();
        }
        break;
      case 10:
        other = s;
        otherRef = ref;
        break;
      case 11:
        s.swap(other);
        std::swap(ref, otherRef);
        break;
      default:
        s = std::move(other);
        ref = otherRef;
        otherRef.clear();
        ASSERT_TRUE(other.empty());
        break;
      }
      ASSERT_EQ(Values(s), StdValues(ref));
      ASSERT_EQ(Values(other), StdValues(otherRef));
      ASSERT_EQ(static_cast<std::size_t>(s.size()), ref.size());
      ASSERT_EQ(s.empty(), ref.empty());
      ASSERT_TRUE(IsValidRbTree(s.end().node(), s.size(), SetKey{}));
      ASSERT_TRUE(IsValidRbTree(other.end().node(), other.size(), SetKey{}));
    }
  }
} // namespace

TEST(
  FaSet,
  EmptySet
)
{
  const fa::set<int> s;
  EXPECT_TRUE(s.empty());
  EXPECT_EQ(s.size(), 0u);
  EXPECT_TRUE(s.begin() == s.end());
  EXPECT_TRUE(s.find(1) == s.end());
  EXPECT_TRUE(s.lower_bound(1) == s.end());
  EXPECT_EQ(s.count(1), 0u);
  EXPECT_TRUE(IsValidRbTree(s.end().node(), 0, SetKey{}));
}

TEST(
  FaSet,
  RandomOpsMatchStdSetSmallKeyRange
)
{
  for (unsigned seed = 1; seed <= 3; ++seed) {
    RunSetRandomOps(seed, 3000, 40u);
  }
}

TEST(
  FaSet,
  RandomOpsMatchStdSetLargeKeyRange
)
{
  for (unsigned seed = 11; seed <= 12; ++seed) {
    RunSetRandomOps(seed, 3000, 100000u);
  }
}

TEST(
  FaSet,
  SequentialInsertAndEraseKeepTheTreeBalanced
)
{
  fa::set<int> s;
  for (int i = 0; i < 2000; ++i) {
    ASSERT_TRUE(s.insert(i).second);
  }
  ASSERT_TRUE(IsValidRbTree(s.end().node(), s.size(), SetKey{}));
  for (int i = 2999; i >= 2000; --i) {
    ASSERT_TRUE(s.insert(i).second);
  }
  ASSERT_TRUE(IsValidRbTree(s.end().node(), s.size(), SetKey{}));
  for (int i = 0; i < 3000; i += 2) {
    ASSERT_EQ(s.erase(i), 1u);
  }
  ASSERT_TRUE(IsValidRbTree(s.end().node(), s.size(), SetKey{}));
  EXPECT_EQ(s.size(), 1500u);
  EXPECT_EQ(*s.begin(), 1);
  auto last = s.end();
  --last;
  EXPECT_EQ(*last, 2999);
}

TEST(
  FaSet,
  IteratorsStayValidAcrossOtherInsertsAndErases
)
{
  fa::set<int> s;
  for (int i = 0; i < 200; ++i) {
    s.insert(i);
  }
  std::vector<const int*> addresses;
  for (int i = 1; i < 200; i += 2) {
    addresses.push_back(&*s.find(i));
  }
  for (int i = 0; i < 200; i += 2) {
    s.erase(i);
  }
  for (int i = 1000; i < 2000; ++i) {
    s.insert(i);
  }
  std::size_t index = 0;
  for (int i = 1; i < 200; i += 2, ++index) {
    ASSERT_EQ(&*s.find(i), addresses[index]) << i;
  }
}

TEST(
  FaSet,
  IterationBothWays
)
{
  fa::set<int> s;
  for (const int k : {5, 3, 9, 1, 7}) {
    s.insert(k);
  }
  std::vector<int> backwards;
  auto it = s.end();
  while (it != s.begin()) {
    --it;
    backwards.push_back(*it);
  }
  EXPECT_EQ(backwards, (std::vector<int>{9, 7, 5, 3, 1}));
  auto post = s.begin();
  EXPECT_EQ(*post++, 1);
  EXPECT_EQ(*post--, 3);
  EXPECT_EQ(*post, 1);
}

TEST(
  FaSet,
  EraseOfTheEndThrows
)
{
  fa::set<int> s;
  s.insert(1);
  EXPECT_THROW(s.erase(s.end()), std::out_of_range);
  EXPECT_EQ(s.size(), 1u);
}

TEST(
  FaSet,
  EraseOfEverythingClearsAndCanBeReused
)
{
  fa::set<int> s;
  for (int i = 0; i < 50; ++i) {
    s.insert(i);
  }
  EXPECT_TRUE(s.erase(s.begin(), s.end()) == s.end());
  EXPECT_TRUE(s.empty());
  EXPECT_TRUE(IsValidRbTree(s.end().node(), 0, SetKey{}));
  s.insert(4);
  EXPECT_EQ(Values(s), std::vector<int>{4});
}

TEST(
  FaSet,
  CopyMoveSwapAndSelfAssignment
)
{
  const std::vector<int> keys{4, 8, 15, 16, 23, 42};
  fa::set<int> a(keys.begin(), keys.end());
  const fa::set<int> copy(a);
  EXPECT_EQ(Values(copy), keys);
  EXPECT_TRUE(IsValidRbTree(copy.end().node(), copy.size(), SetKey{}));

  const fa::set<int>& alias = a;
  a = alias;
  EXPECT_EQ(Values(a), keys);

  fa::set<int> moved(std::move(a));
  EXPECT_EQ(Values(moved), keys);
  EXPECT_TRUE(a.empty());
  EXPECT_TRUE(IsValidRbTree(a.end().node(), 0, SetKey{}));
  a.insert(1);

  moved.swap(a);
  EXPECT_EQ(Values(moved), std::vector<int>{1});
  EXPECT_EQ(Values(a), keys);
  fa::set<int>& mutableAlias = a;
  a = std::move(mutableAlias);
  EXPECT_EQ(Values(a), keys);
}

TEST(
  FaSet,
  CustomComparator
)
{
  fa::set<int, std::greater<int>> s;
  for (const int k : {3, 1, 2}) {
    s.insert(k);
  }
  EXPECT_EQ(Values(s), (std::vector<int>{3, 2, 1}));
  EXPECT_TRUE(IsValidRbTree(s.end().node(), s.size(), SetKey{}, std::greater<int>{}));
  EXPECT_EQ(*s.lower_bound(2), 2);
  EXPECT_EQ(*s.upper_bound(2), 1);
}

// --- multiset ----------------------------------------------------------------------------------

TEST(
  FaMultiset,
  RandomOpsMatchStdMultiset
)
{
  for (unsigned seed = 1; seed <= 3; ++seed) {
    std::mt19937 rng(seed);
    fa::multiset<int> s;
    std::multiset<int> ref;
    for (int step = 0; step < 3000; ++step) {
      const unsigned op = rng() % 7u;
      const int key = static_cast<int>(rng() % 30u);
      SCOPED_TRACE(::testing::Message() << "seed " << seed << " step " << step << " op " << op);
      switch (op) {
      case 0:
      case 1: {
        const auto it = s.insert(key);
        ASSERT_EQ(*it, key);
        ref.insert(key);
        break;
      }
      case 2: {
        // A hint anywhere: the insert must still land in order.
        auto hint = s.begin();
        std::advance(hint, static_cast<std::ptrdiff_t>(Pick(rng, ref.size())));
        const auto it = s.insert(hint, key);
        ASSERT_EQ(*it, key);
        ref.insert(key);
        break;
      }
      case 3:
        if (!ref.empty()) {
          const std::size_t index = Pick(rng, ref.size() - 1);
          auto it = s.begin();
          std::advance(it, static_cast<std::ptrdiff_t>(index));
          auto refIt = ref.begin();
          std::advance(refIt, static_cast<std::ptrdiff_t>(index));
          ASSERT_EQ(*it, *refIt);
          const auto next = s.erase(it);
          const auto refNext = ref.erase(refIt);
          ASSERT_EQ(Offset(s.begin(), next, s.end()), Offset(ref.begin(), refNext, ref.end()));
        }
        break;
      case 4: {
        const std::size_t first = Pick(rng, ref.size());
        const std::size_t last = first + Pick(rng, ref.size() - first);
        auto a = s.begin();
        std::advance(a, static_cast<std::ptrdiff_t>(first));
        auto b = s.begin();
        std::advance(b, static_cast<std::ptrdiff_t>(last));
        auto ra = ref.begin();
        std::advance(ra, static_cast<std::ptrdiff_t>(first));
        auto rb = ref.begin();
        std::advance(rb, static_cast<std::ptrdiff_t>(last));
        s.erase(a, b);
        ref.erase(ra, rb);
        break;
      }
      case 5:
        if (rng() % 10u == 0u) {
          s.clear();
          ref.clear();
        }
        break;
      default: {
        fa::multiset<int> moved(std::move(s));
        ASSERT_TRUE(s.empty());
        s.swap(moved);
        break;
      }
      }
      ASSERT_EQ(Values(s), StdValues(ref));
      ASSERT_EQ(static_cast<std::size_t>(s.size()), ref.size());
      ASSERT_TRUE(IsValidRbTree(s.end().node(), s.size(), SetKey{}));
    }
  }
}

/**
 * A copy once re-inserted the source's values with the unique insert and lost every equal key.
 */
TEST(
  FaMultiset,
  CopyKeepsDuplicates
)
{
  fa::multiset<int> s;
  s.insert(1);
  s.insert(1);
  const fa::multiset<int> copy(s);
  EXPECT_EQ(Values(copy), (std::vector<int>{1, 1}));
  EXPECT_TRUE(IsValidRbTree(copy.end().node(), copy.size(), SetKey{}));
  fa::multiset<int> assigned;
  assigned.insert(9);
  assigned = s;
  EXPECT_EQ(Values(assigned), (std::vector<int>{1, 1}));
  EXPECT_TRUE(IsValidRbTree(assigned.end().node(), assigned.size(), SetKey{}));
}

// --- map ---------------------------------------------------------------------------------------

TEST(
  FaMap,
  RandomOpsMatchStdMap
)
{
  for (unsigned seed = 1; seed <= 4; ++seed) {
    std::mt19937 rng(seed);
    fa::map<int, int> m;
    fa::map<int, int> other;
    std::map<int, int> ref;
    std::map<int, int> otherRef;
    for (int step = 0; step < 3000; ++step) {
      const unsigned op = rng() % 16u;
      const int key = static_cast<int>(rng() % 60u);
      const int value = static_cast<int>(rng() % 1000u);
      SCOPED_TRACE(::testing::Message() << "seed " << seed << " step " << step << " op " << op << " key " << key);
      switch (op) {
      case 0:
        m[key] += value;
        ref[key] += value;
        break;
      case 1: {
        const auto result = m.insert({key, value});
        const auto expected = ref.insert({key, value});
        ASSERT_EQ(result.second, expected.second);
        ASSERT_EQ(result.first->first, key);
        ASSERT_EQ(result.first->second, expected.first->second);
        break;
      }
      case 2: {
        auto hint = m.begin();
        std::advance(hint, static_cast<std::ptrdiff_t>(Pick(rng, ref.size())));
        const auto it = m.insert(hint, {key, value});
        ASSERT_EQ(it->first, key);
        ref.insert({key, value});
        ASSERT_EQ(it->second, ref[key]);
        break;
      }
      case 3: {
        // A hint at the right place: lower_bound and the end.
        const auto hint = (rng() & 1u) != 0u ? m.lower_bound(key) : m.end();
        const auto it = m.insert(hint, {key, value});
        ASSERT_EQ(it->first, key);
        ref.insert({key, value});
        break;
      }
      case 4: {
        const auto result = m.emplace(key, value);
        ASSERT_EQ(result.second, ref.emplace(key, value).second);
        break;
      }
      case 5:
        ASSERT_EQ(m.erase(key), ref.erase(key));
        break;
      case 6: {
        const auto it = m.find(key);
        ASSERT_EQ(it == m.end(), !ref.contains(key));
        if (it != m.end()) {
          const auto next = m.erase(it);
          const auto refNext = ref.erase(ref.find(key));
          ASSERT_EQ(Offset(m.begin(), next, m.end()), Offset(ref.begin(), refNext, ref.end()));
        }
        break;
      }
      case 7: {
        const int a = static_cast<int>(rng() % 60u);
        const int lo = std::min(a, key);
        const int hi = std::max(a, key);
        m.erase(m.lower_bound(lo), m.upper_bound(hi));
        ref.erase(ref.lower_bound(lo), ref.upper_bound(hi));
        break;
      }
      case 8: {
        const auto found = ref.find(key);
        int* const got = m.try_get(key);
        ASSERT_EQ(got == nullptr, found == ref.end());
        if (got != nullptr) {
          ASSERT_EQ(*got, found->second);
          ASSERT_EQ(m.at(key), found->second);
          m.at(key) = value;
          found->second = value;
        }
        const fa::map<int, int>& constMap = m;
        ASSERT_EQ(constMap.try_get(key) == nullptr, found == ref.end());
        break;
      }
      case 9: {
        const fa::map<int, int>& constMap = m;
        const std::map<int, int>& constRef = ref;
        ASSERT_EQ(m.count(key), ref.count(key));
        ASSERT_EQ(
          Offset(constMap.begin(), constMap.find(key), constMap.end()),
          Offset(constRef.begin(), constRef.find(key), constRef.end())
        );
        ASSERT_EQ(Offset(m.begin(), m.lower_bound(key), m.end()), Offset(ref.begin(), ref.lower_bound(key), ref.end()));
        ASSERT_EQ(Offset(m.begin(), m.upper_bound(key), m.end()), Offset(ref.begin(), ref.upper_bound(key), ref.end()));
        const auto range = constMap.equal_range(key);
        const auto refRange = ref.equal_range(key);
        ASSERT_EQ(
          Offset(constMap.begin(), range.first, constMap.end()), Offset(ref.begin(), refRange.first, ref.end())
        );
        ASSERT_EQ(
          Offset(constMap.begin(), range.second, constMap.end()), Offset(ref.begin(), refRange.second, ref.end())
        );
        break;
      }
      case 10:
        if (rng() % 10u == 0u) {
          m.clear();
          ref.clear();
        }
        break;
      case 11:
        other = m;
        otherRef = ref;
        break;
      case 12:
        m.swap(other);
        std::swap(ref, otherRef);
        break;
      case 13:
        m = std::move(other);
        ref = otherRef;
        otherRef.clear();
        ASSERT_TRUE(other.empty());
        break;
      default:
        for (auto it = m.begin(); it != m.end(); ++it) {
          it->second += 1;
        }
        for (auto& entry : ref) {
          entry.second += 1;
        }
        break;
      }
      ASSERT_EQ(Pairs(m), Pairs(ref));
      ASSERT_EQ(Pairs(other), Pairs(otherRef));
      ASSERT_EQ(m.size(), ref.size());
      ASSERT_TRUE(IsValidRbTree(m.end().node(), m.size(), MapKey{}));
      ASSERT_TRUE(IsValidRbTree(other.end().node(), other.size(), MapKey{}));
    }
  }
}

TEST(
  FaMap,
  SubscriptInsertsAValueInitialisedEntry
)
{
  fa::map<int, int> m;
  EXPECT_EQ(m[5], 0);
  EXPECT_EQ(m.size(), 1u);
  m[5] = 9;
  EXPECT_EQ(m[5], 9);
  EXPECT_EQ(m.size(), 1u);
}

TEST(
  FaMap,
  CopyIsDeepAndEqual
)
{
  fa::map<int, int> m;
  for (int i = 0; i < 100; ++i) {
    m[i * 3 % 101] = i;
  }
  fa::map<int, int> copy(m);
  EXPECT_EQ(Pairs(copy), Pairs(m));
  copy[1000] = 1;
  EXPECT_EQ(m.count(1000), 0u);
  const fa::map<int, int>& alias = copy;
  copy = alias;
  EXPECT_EQ(copy.size(), 101u);
  EXPECT_TRUE(IsValidRbTree(copy.end().node(), copy.size(), MapKey{}));
}

// --- multimap ----------------------------------------------------------------------------------

TEST(
  FaMultimap,
  RandomOpsMatchStdMultimap
)
{
  for (unsigned seed = 1; seed <= 3; ++seed) {
    std::mt19937 rng(seed);
    fa::multimap<int, int> m;
    std::multimap<int, int> ref;
    for (int step = 0; step < 3000; ++step) {
      const unsigned op = rng() % 8u;
      const int key = static_cast<int>(rng() % 25u);
      const int value = step;
      SCOPED_TRACE(::testing::Message() << "seed " << seed << " step " << step << " op " << op << " key " << key);
      switch (op) {
      case 0:
      case 1:
      case 2: {
        // Without a hint an equal key goes after the ones already there, as in std::.
        const auto it = m.insert({key, value});
        ASSERT_EQ(it->second, value);
        ref.insert({key, value});
        break;
      }
      case 3:
        ASSERT_EQ(m.erase(key), ref.erase(key));
        break;
      case 4: {
        const auto it = m.find(key);
        ASSERT_EQ(it == m.end(), !ref.contains(key));
        if (it != m.end()) {
          ASSERT_EQ(it->first, key);
          ASSERT_EQ(Offset(m.begin(), it, m.end()), Offset(ref.begin(), ref.lower_bound(key), ref.end()));
          const auto next = m.erase(it);
          const auto refNext = ref.erase(ref.lower_bound(key));
          ASSERT_EQ(Offset(m.begin(), next, m.end()), Offset(ref.begin(), refNext, ref.end()));
        }
        break;
      }
      case 5: {
        ASSERT_EQ(m.count(key), ref.count(key));
        const auto range = m.equal_range(key);
        const auto refRange = ref.equal_range(key);
        ASSERT_EQ(Offset(m.begin(), range.first, m.end()), Offset(ref.begin(), refRange.first, ref.end()));
        ASSERT_EQ(Offset(m.begin(), range.second, m.end()), Offset(ref.begin(), refRange.second, ref.end()));
        ASSERT_EQ(Offset(m.begin(), m.upper_bound(key), m.end()), Offset(ref.begin(), ref.upper_bound(key), ref.end()));
        break;
      }
      case 6:
        m.erase(m.lower_bound(key), m.upper_bound(key + 3));
        ref.erase(ref.lower_bound(key), ref.upper_bound(key + 3));
        break;
      default:
        if (rng() % 10u == 0u) {
          m.clear();
          ref.clear();
        }
        break;
      }
      ASSERT_EQ(Pairs(m), Pairs(ref));
      ASSERT_EQ(m.size(), ref.size());
      ASSERT_TRUE(IsValidRbTree(m.end().node(), m.size(), MapKey{}));
    }
  }
}

TEST(
  FaMultimap,
  HintedInsertsKeepTheKeysInOrder
)
{
  std::mt19937 rng(17);
  fa::multimap<int, int> m;
  std::multimap<int, int> ref;
  for (int step = 0; step < 3000; ++step) {
    const int key = static_cast<int>(rng() % 20u);
    auto hint = m.begin();
    std::advance(hint, static_cast<std::ptrdiff_t>(Pick(rng, ref.size())));
    const auto it = m.insert(hint, {key, step});
    ASSERT_EQ(it->first, key);
    ASSERT_EQ(it->second, step);
    ref.insert({key, step});
    ASSERT_TRUE(IsValidRbTree(m.end().node(), m.size(), MapKey{})) << "step " << step;
  }
  std::vector<std::pair<int, int>> got = Pairs(m);
  std::vector<std::pair<int, int>> expected = Pairs(ref);
  std::sort(got.begin(), got.end());
  std::sort(expected.begin(), expected.end());
  EXPECT_EQ(got, expected);
}

TEST(
  FaMultimap,
  MoveAndSwap
)
{
  fa::multimap<int, int> a;
  a.insert({1, 1});
  a.insert({1, 2});
  fa::multimap<int, int> b(std::move(a));
  EXPECT_TRUE(a.empty());
  EXPECT_EQ(Pairs(b), (std::vector<std::pair<int, int>>{{1, 1}, {1, 2}}));
  a.insert({2, 0});
  a.swap(b);
  EXPECT_EQ(a.size(), 2u);
  EXPECT_EQ(b.size(), 1u);
  b = std::move(a);
  EXPECT_EQ(b.size(), 2u);
  EXPECT_TRUE(a.empty());
}

/**
 * Equal keys survive a copy, in their order (see FaMultiset.CopyKeepsDuplicates).
 */
TEST(
  FaMultimap,
  CopyKeepsDuplicates
)
{
  fa::multimap<int, int> m;
  m.insert({1, 1});
  m.insert({1, 2});
  const fa::multimap<int, int> copy(m);
  EXPECT_EQ(Pairs(copy), (std::vector<std::pair<int, int>>{{1, 1}, {1, 2}}));
}

// --- behaviour the engine's callers see ---------------------------------------------------------

namespace
{
  /**
   * An element that writes its key into a log when it is destroyed.
   */
  struct Logged
  {
    static inline std::vector<int> destroyed;

    int key = 0;

    explicit Logged(
      const int k
    ) noexcept
      : key(k)
    {}

    Logged(
      const Logged& other
    ) noexcept
      : key(other.key)
    {}

    ~Logged()
    {
      destroyed.push_back(key);
    }

    friend bool operator<(
      const Logged& a,
      const Logged& b
    ) noexcept
    {
      return a.key < b.key;
    }
  };

  [[nodiscard]] std::vector<int> Descending(
    const int count
  )
  {
    std::vector<int> keys;
    for (int k = count - 1; k >= 0; --k) {
      keys.push_back(k);
    }
    return keys;
  }

  void FillShuffled(
    fa::set<Logged>& s,
    const int count,
    const unsigned seed
  )
  {
    std::vector<int> keys;
    for (int k = 0; k < count; ++k) {
      keys.push_back(k);
    }
    std::mt19937 rng(seed);
    std::shuffle(keys.begin(), keys.end(), rng);
    for (const int k : keys) {
      s.insert(Logged(k));
    }
  }

  /**
   * Where an insert of `key` without a hint lands in the ordered `model`: behind every equal key.
   */
  [[nodiscard]] std::size_t PositionBehindEqualKeys(
    const std::vector<std::pair<int, int>>& model,
    const int key
  )
  {
    std::size_t behind = 0;
    while (behind < model.size() && !(key < model[behind].first)) {
      ++behind;
    }
    return behind;
  }

  /**
   * Where a hinted insert of `key` into the ordered `model` lands, as an index: right before the hinted element
   * when the key fits there, else right behind it when it fits there, else behind every equal key.
   */
  [[nodiscard]] std::size_t HintedPosition(
    const std::vector<std::pair<int, int>>& model,
    const std::size_t hint,
    const int key
  )
  {
    const std::size_t count = model.size();
    if (count == 0) {
      return 0;
    }
    if (hint == 0) {
      if (!(model[0].first < key)) {
        return 0;
      }
    } else if (hint == count) {
      if (!(key < model[count - 1].first)) {
        return count;
      }
    } else {
      if (!(model[hint].first < key) && !(key < model[hint - 1].first)) {
        return hint;
      }
      if (!(key < model[hint].first) && (hint + 1 == count || !(model[hint + 1].first < key))) {
        return hint + 1;
      }
    }
    return PositionBehindEqualKeys(model, key);
  }
} // namespace

TEST(
  FaTree,
  ClearAndDestructorDestroyTheLargestKeyFirst
)
{
  {
    fa::set<Logged> s;
    FillShuffled(s, 100, 3u);
    Logged::destroyed.clear();
    s.clear();
    EXPECT_EQ(Logged::destroyed, Descending(100));

    FillShuffled(s, 37, 4u);
    Logged::destroyed.clear();
    EXPECT_TRUE(s.erase(s.begin(), s.end()) == s.end());
    EXPECT_EQ(Logged::destroyed, Descending(37)) << "erasing everything is a clear";

    FillShuffled(s, 64, 5u);
    fa::set<Logged> other;
    FillShuffled(other, 3, 6u);
    Logged::destroyed.clear();
    s = other;
    EXPECT_EQ(Logged::destroyed, Descending(64)) << "copy assignment clears first";

    FillShuffled(other, 20, 7u);
    Logged::destroyed.clear();
    s = std::move(other);
    EXPECT_EQ(Logged::destroyed, Descending(3)) << "move assignment clears first";
    Logged::destroyed.clear();
  }
  EXPECT_EQ(Logged::destroyed, Descending(20)) << "the destructor";

  // Equal keys: the one inserted last goes first.
  {
    fa::multimap<int, Logged> m;
    for (int serial = 0; serial < 30; ++serial) {
      m.insert(std::pair<const int, Logged>(serial % 3, Logged(serial)));
    }
    Logged::destroyed.clear();
  }
  std::vector<int> expected;
  for (int key = 2; key >= 0; --key) {
    for (int serial = 27 + key; serial >= 0; serial -= 3) {
      expected.push_back(serial);
    }
  }
  EXPECT_EQ(Logged::destroyed, expected);
  Logged::destroyed.clear();
}

TEST(
  FaTree,
  APartialEraseDestroysInAscendingOrder
)
{
  fa::set<Logged> s;
  FillShuffled(s, 50, 9u);
  const auto ten = s.find(Logged(10));
  const auto twenty = s.find(Logged(20));
  Logged::destroyed.clear();
  s.erase(ten, twenty);
  std::vector<int> expected;
  for (int k = 10; k < 20; ++k) {
    expected.push_back(k);
  }
  EXPECT_EQ(Logged::destroyed, expected);

  s.erase(s.begin(), twenty);
  Logged::destroyed.clear();
  s.erase(s.begin(), std::prev(s.end()));
  expected.clear();
  for (int k = 20; k < 49; ++k) {
    expected.push_back(k);
  }
  EXPECT_EQ(Logged::destroyed, expected) << "a range that starts at the first element but stops before the end";

  fa::multimap<int, Logged> m;
  for (int serial = 0; serial < 12; ++serial) {
    m.insert(std::pair<const int, Logged>(serial % 3, Logged(serial)));
  }
  Logged::destroyed.clear();
  EXPECT_EQ(m.erase(1), 4u);
  EXPECT_EQ(Logged::destroyed, (std::vector<int>{1, 4, 7, 10})) << "equal keys go in insertion order";
  m.clear();
  s.clear();
  Logged::destroyed.clear();
}

TEST(
  FaTree,
  SteppingOffTheEnds
)
{
  fa::set<int> s;
  auto it = s.end();
  ++it;
  EXPECT_TRUE(it == s.end()) << "++end() of an empty set";
  --it;
  EXPECT_TRUE(it == s.end()) << "--end() of an empty set";

  for (const int k : {4, 2, 6}) {
    s.insert(k);
  }
  it = s.end();
  ++it;
  EXPECT_TRUE(it == s.end()) << "++end() stays";
  EXPECT_TRUE(it++ == s.end());
  EXPECT_TRUE(it == s.end());
  --it;
  EXPECT_EQ(*it, 6) << "--end() is the last element";
  ++it;
  EXPECT_TRUE(it == s.end());
  it = s.begin();
  --it;
  EXPECT_TRUE(it == s.end()) << "--begin() is end()";

  const fa::set<int>& constSet = s;
  fa::set<int>::const_iterator last = constSet.end();
  --last;
  EXPECT_EQ(*last, 6);
  ++last;
  ++last;
  EXPECT_TRUE(last == constSet.end());
}

TEST(
  FaTree,
  EndAndElementsKeepTheirPlaceInMemory
)
{
  fa::map<int, int> a;
  const auto endOfA = a.end();
  for (int k = 0; k < 100; ++k) {
    a[k * 7 % 100] = k;
    ASSERT_TRUE(a.end() == endOfA) << "end() after an insert";
  }
  const auto seven = a.find(7);
  const std::pair<const int, int>* const sevenAt = &*seven;
  for (int k = 0; k < 100; ++k) {
    if (k != 7) {
      a.erase(k);
    }
    ASSERT_TRUE(a.end() == endOfA) << "end() after an erase";
  }
  EXPECT_EQ(&*a.begin(), sevenAt);
  EXPECT_TRUE(std::next(seven) == endOfA);
  a.clear();
  EXPECT_TRUE(a.end() == endOfA) << "end() after clear()";
  EXPECT_TRUE(a.begin() == endOfA);

  // A swap and a move hand over the elements and the end with them; the source gets an end of its own.
  a[1] = 10;
  a[2] = 20;
  const auto one = a.find(1);
  fa::map<int, int> b;
  b[9] = 90;
  const auto nine = b.find(9);
  const auto endOfB = b.end();
  a.swap(b);
  EXPECT_TRUE(b.end() == endOfA);
  EXPECT_TRUE(a.end() == endOfB);
  EXPECT_TRUE(b.find(1) == one);
  EXPECT_TRUE(a.find(9) == nine);
  EXPECT_TRUE(std::next(one, 2) == b.end());
  EXPECT_TRUE(std::next(nine) == a.end());

  fa::map<int, int> c(std::move(b));
  EXPECT_TRUE(c.end() == endOfA);
  EXPECT_TRUE(c.find(1) == one);
  EXPECT_TRUE(b.empty());
  EXPECT_FALSE(b.end() == endOfA);
  EXPECT_TRUE(b.begin() == b.end());
  b[5] = 50;
  EXPECT_EQ(c.size(), 2u);

  fa::map<int, int> d;
  d[3] = 30;
  d = std::move(c);
  EXPECT_TRUE(d.end() == endOfA);
  EXPECT_TRUE(d.find(1) == one);
  EXPECT_TRUE(std::next(one, 2) == d.end());
  EXPECT_TRUE(c.empty());
  EXPECT_TRUE(c.begin() == c.end());
}

TEST(
  FaMap,
  ElementsKeepTheirAddressUnderRandomOps
)
{
  for (unsigned seed = 1; seed <= 3; ++seed) {
    std::mt19937 rng(seed);
    fa::map<int, int> m;
    std::map<int, const std::pair<const int, int>*> where;
    for (int step = 0; step < 4000; ++step) {
      const unsigned op = rng() % 8u;
      const int key = static_cast<int>(rng() % 150u);
      SCOPED_TRACE(::testing::Message() << "seed " << seed << " step " << step << " op " << op << " key " << key);
      switch (op) {
      case 0:
      case 1: {
        const auto result = m.insert({key, step});
        ASSERT_EQ(result.second, !where.contains(key));
        where.emplace(key, &*result.first);
        break;
      }
      case 2:
        m[key] += 1;
        where.emplace(key, &*m.find(key));
        break;
      case 3: {
        auto hint = m.begin();
        std::advance(hint, static_cast<std::ptrdiff_t>(Pick(rng, m.size())));
        const auto it = m.insert(hint, {key, step});
        where.emplace(key, &*it);
        break;
      }
      case 4:
        ASSERT_EQ(static_cast<std::size_t>(m.erase(key)), where.erase(key));
        break;
      case 5: {
        const auto it = m.find(key);
        if (it != m.end()) {
          m.erase(it);
          where.erase(key);
        }
        break;
      }
      case 6: {
        const auto first = m.lower_bound(key);
        const auto last = m.lower_bound(key + 4);
        m.erase(first, last);
        where.erase(where.lower_bound(key), where.lower_bound(key + 4));
        break;
      }
      default: {
        // A move and a swap keep every node where it is.
        fa::map<int, int> moved(std::move(m));
        m.swap(moved);
        break;
      }
      }
      ASSERT_EQ(static_cast<std::size_t>(m.size()), where.size());
      auto expected = where.begin();
      for (auto it = m.begin(); it != m.end(); ++it, ++expected) {
        ASSERT_EQ(it->first, expected->first);
        ASSERT_EQ(&*it, expected->second) << "the element of key " << it->first << " moved";
      }
    }
  }
}

TEST(
  FaMultimap,
  AHintedInsertLandsWhereItsRulesSay
)
{
  for (unsigned seed = 1; seed <= 4; ++seed) {
    std::mt19937 rng(seed);
    fa::multimap<int, int> m;
    std::vector<std::pair<int, int>> model;
    for (int step = 0; step < 4000; ++step) {
      const unsigned op = rng() % 10u;
      const int key = static_cast<int>(rng() % 12u);
      SCOPED_TRACE(::testing::Message() << "seed " << seed << " step " << step << " op " << op << " key " << key);
      if (op < 5u) {
        const std::size_t hint = Pick(rng, model.size());
        const std::size_t at = HintedPosition(model, hint, key);
        const auto it = m.insert(std::next(m.begin(), static_cast<std::ptrdiff_t>(hint)), {key, step});
        ASSERT_EQ(static_cast<std::size_t>(std::distance(m.begin(), it)), at) << "hint " << hint;
        model.insert(model.begin() + static_cast<std::ptrdiff_t>(at), {key, step});
      } else if (op < 7u) {
        const std::size_t at = PositionBehindEqualKeys(model, key);
        const auto it = m.insert({key, step});
        ASSERT_EQ(static_cast<std::size_t>(std::distance(m.begin(), it)), at);
        model.insert(model.begin() + static_cast<std::ptrdiff_t>(at), {key, step});
      } else if (op < 9u) {
        if (!model.empty()) {
          const std::size_t index = Pick(rng, model.size() - 1);
          m.erase(std::next(m.begin(), static_cast<std::ptrdiff_t>(index)));
          model.erase(model.begin() + static_cast<std::ptrdiff_t>(index));
        }
      } else {
        const auto removed = std::erase_if(model, [key](const std::pair<int, int>& entry) {
          return entry.first == key;
        });
        ASSERT_EQ(static_cast<std::size_t>(m.erase(key)), static_cast<std::size_t>(removed));
      }
      ASSERT_EQ(Pairs(m), model);
      ASSERT_TRUE(IsValidRbTree(m.end().node(), m.size(), MapKey{}));
    }
  }
}

// -----------------------------------------------------------------------------
// Tree node allocation: per-tree slabs on 64-bit (SlabAllocator.h), std::allocator on 32-bit
// -----------------------------------------------------------------------------

TEST(
  FaTree,
  DefaultAllocatorMatchesArchitecture
)
{
#if SCFA_ARCH_64BIT
  EXPECT_TRUE((std::is_same_v<fa::set<int>::allocator_type, fa::local_slab_allocator<int, 32>>));
  EXPECT_TRUE((std::is_same_v<fa::multiset<int>::allocator_type, fa::local_slab_allocator<int, 32>>));
  EXPECT_TRUE((
    std::is_same_v<fa::map<int, int>::allocator_type, fa::local_slab_allocator<std::pair<const int, int>, 32>>
  ));
  EXPECT_TRUE((
    std::is_same_v<fa::multimap<int, int>::allocator_type, fa::local_slab_allocator<std::pair<const int, int>, 32>>
  ));
#else
  EXPECT_TRUE((std::is_same_v<fa::set<int>::allocator_type, std::allocator<int>>));
  EXPECT_TRUE((std::is_same_v<fa::multiset<int>::allocator_type, std::allocator<int>>));
  EXPECT_TRUE((std::is_same_v<fa::map<int, int>::allocator_type, std::allocator<std::pair<const int, int>>>));
  EXPECT_TRUE((std::is_same_v<fa::multimap<int, int>::allocator_type, std::allocator<std::pair<const int, int>>>));
#endif
}

TEST(
  FaTree,
  StdAllocatorTreeKeepsItsSize
)
{
  // The comparator and std::allocator are both empty bases; neither may add storage (on 32-bit Windows that
  // needs empty_bases on rb_tree).
  using StdSet = fa::set<int, std::less<int>, std::allocator<int>>;
  using StdMap = fa::map<int, int, std::less<int>, std::allocator<std::pair<const int, int>>>;
  constexpr std::size_t kFields = 2u * sizeof(void*);
  EXPECT_LE(sizeof(StdSet), kFields + sizeof(void*));
  EXPECT_EQ(sizeof(StdSet), sizeof(StdMap));
}

TEST(
  FaTree,
  ANodeIsItsLinksThenItsValue
)
{
  // The key lies right behind the links, so a lookup step reads one place; and every other node of a tree with
  // std::allocator is as large as the links and the value together.
  fa::map<int, int> m;
  m[1] = 2;
  const auto it = m.begin();
  EXPECT_EQ(
    reinterpret_cast<const char*>(&*it) - reinterpret_cast<const char*>(it.links()),
    static_cast<std::ptrdiff_t>(sizeof(fa::detail::rb_links))
  );
  EXPECT_EQ(sizeof(fa::detail::rb_links), 4u * sizeof(void*));
  EXPECT_EQ(sizeof(RbNode<std::pair<const int, int>>), sizeof(fa::detail::rb_links) + 8u);
  EXPECT_EQ(sizeof(RbNode<void*>), 5u * sizeof(void*));
}

namespace
{
  struct alignas(
    32
  ) Wide32
  {
    int value = 0;
  };
} // namespace

TEST(
  FaTree,
  NodesOfAnOverAlignedValueAreAligned
)
{
  fa::map<int, Wide32> m;
  for (int i = 0; i < 100; ++i) {
    m[i].value = i;
  }
  for (const auto& entry : m) {
    ASSERT_EQ(reinterpret_cast<std::uintptr_t>(&entry.second) % alignof(Wide32), 0u) << entry.first;
    ASSERT_EQ(entry.second.value, entry.first);
  }
}

#if SCFA_ARCH_64BIT
namespace
{
  using SlabAlloc = fa::local_slab_allocator<std::uint64_t, 32>;
} // namespace

TEST(
  FaTree,
  DefaultAllocatorTreeKeepsItsSize
)
{
  // A pointer to the header, a 32-bit count and the allocator, without padding.
  EXPECT_EQ(sizeof(SlabAlloc), 4u * sizeof(void*));
  EXPECT_EQ(sizeof(fa::set<int>), sizeof(void*) + sizeof(std::uint32_t) + sizeof(SlabAlloc));
  EXPECT_EQ(sizeof(fa::map<int, int>), sizeof(fa::set<int>));
  EXPECT_EQ(sizeof(fa::multimap<int, int>), sizeof(fa::set<int>));
}

TEST(
  FaTree,
  SlabAllocatorOwnsNothingBeforeItsFirstNode
)
{
  SlabAlloc alloc;
  if (!alloc.slabs_on()) {
    GTEST_SKIP() << "tree slabs are off (/treeslabs 0 or SCFA_TREESLABS=0)";
  }
  EXPECT_EQ(alloc.total_slabs(), 0u) << "an empty tree must not hold a slab";
  EXPECT_EQ(alloc.active_allocations(), 0u);
  std::uint64_t* const first = alloc.allocate(1);
  EXPECT_EQ(alloc.total_slabs(), 1u);
  EXPECT_EQ(alloc.active_allocations(), 1u);
  alloc.deallocate(first, 1);
  EXPECT_EQ(alloc.active_allocations(), 0u);
}

TEST(
  FaTree,
  SlabAllocatorFillsSlabsAndReusesFreedNodes
)
{
  SlabAlloc alloc;
  if (!alloc.slabs_on()) {
    GTEST_SKIP() << "tree slabs are off (/treeslabs 0 or SCFA_TREESLABS=0)";
  }
  std::vector<std::uint64_t*> nodes;
  const auto allocateNodes = [&](const int count) {
    for (int i = 0; i < count; ++i) {
      nodes.push_back(alloc.allocate(1));
    }
  };
  allocateNodes(4);
  EXPECT_EQ(alloc.total_slabs(), 1u) << "4 nodes fit the first slab";
  for (std::size_t i = 1; i < 4; ++i) {
    EXPECT_EQ(nodes[i], nodes[i - 1] + 1) << "a slab's nodes are handed out front to back";
  }
  allocateNodes(1);
  EXPECT_EQ(alloc.total_slabs(), 2u) << "the 5th node opens the second, of 8";
  allocateNodes(7 + 16 + 32);
  EXPECT_EQ(alloc.total_slabs(), 4u) << "slabs of 4, 8, 16 and 32";
  allocateNodes(1 + 31);
  EXPECT_EQ(alloc.total_slabs(), 5u) << "a slab stays at 32";
  for (std::size_t i = 0; i < nodes.size(); ++i) {
    *nodes[i] = i; // no two nodes overlap
  }
  for (std::size_t i = 0; i < nodes.size(); ++i) {
    EXPECT_EQ(*nodes[i], i);
  }

  // Freed nodes come back last-freed first, before any node that was never handed out.
  std::uint64_t* const freedFirst = nodes[5];
  std::uint64_t* const freedSecond = nodes[40];
  alloc.deallocate(freedFirst, 1);
  alloc.deallocate(freedSecond, 1);
  EXPECT_EQ(alloc.allocate(1), freedSecond);
  EXPECT_EQ(alloc.allocate(1), freedFirst);
  EXPECT_EQ(alloc.total_slabs(), 5u);
  EXPECT_EQ(alloc.active_allocations(), nodes.size());

  alloc.purge();
  EXPECT_EQ(alloc.total_slabs(), 0u);
  EXPECT_EQ(alloc.active_allocations(), 0u);
  std::uint64_t* const again = alloc.allocate(1);
  EXPECT_EQ(alloc.total_slabs(), 1u) << "a purged allocator starts over";
  alloc.deallocate(again, 1);
}

TEST(
  FaTree,
  SlabAllocatorArraysGoToTheHeap
)
{
  SlabAlloc alloc;
  std::uint64_t* const block = alloc.allocate(4);
  EXPECT_EQ(alloc.total_slabs(), 0u);
  EXPECT_EQ(alloc.active_allocations(), 0u);
  alloc.deallocate(block, 4);
}

TEST(
  FaTree,
  SlabAllocatorCopiesAreFreshAndMovesCarryTheNodes
)
{
  SlabAlloc alloc;
  if (!alloc.slabs_on()) {
    GTEST_SKIP() << "tree slabs are off (/treeslabs 0 or SCFA_TREESLABS=0)";
  }
  std::uint64_t* const first = alloc.allocate(1);
  std::uint64_t* const second = alloc.allocate(1);
  EXPECT_TRUE(alloc == alloc);

  const SlabAlloc copy(alloc);
  EXPECT_FALSE(copy == alloc) << "a copy has its own pool and can't free the original's nodes";
  EXPECT_EQ(copy.active_allocations(), 0u);

  SlabAlloc moved(std::move(alloc));
  EXPECT_EQ(moved.active_allocations(), 2u);
  EXPECT_EQ(moved.total_slabs(), 1u);
  EXPECT_EQ(alloc.active_allocations(), 0u);
  EXPECT_EQ(alloc.total_slabs(), 0u);
  std::uint64_t* const third = moved.allocate(1);
  EXPECT_EQ(third, second + 1) << "the moved allocator goes on in the slab it took over";
  EXPECT_EQ(alloc.allocate(1) == third + 1, false) << "the source starts a slab of its own";
  EXPECT_EQ(alloc.total_slabs(), 1u);
  alloc.purge();
  moved.deallocate(third, 1);
  moved.deallocate(second, 1);
  moved.deallocate(first, 1);
  EXPECT_EQ(moved.active_allocations(), 0u);
}
#endif

TEST(
  FaTree,
  DefaultAllocatorTreeMatchesStdSetThroughCopyMoveAndSwap
)
{
  std::mt19937 rng(469u);
  std::uniform_int_distribution<int> key(0, 999);
  fa::set<int> a;
  fa::set<int> b;
  std::set<int> refA;
  std::set<int> refB;
  for (int i = 0; i < 4000; ++i) {
    const int k = key(rng);
    if ((i % 3) == 0) {
      EXPECT_EQ(a.erase(k), refA.erase(k));
    } else {
      a.insert(k);
      refA.insert(k);
    }
    const int k2 = key(rng);
    b.insert(k2);
    refB.insert(k2);
  }
  EXPECT_TRUE(std::equal(a.begin(), a.end(), refA.begin(), refA.end()));

  fa::set<int> copied(a);
  EXPECT_TRUE(std::equal(copied.begin(), copied.end(), refA.begin(), refA.end()));
  copied.insert(5000);
  EXPECT_EQ(a.count(5000), 0u) << "the copy owns its own nodes";

  a.swap(b);
  EXPECT_TRUE(std::equal(a.begin(), a.end(), refB.begin(), refB.end()));
  EXPECT_TRUE(std::equal(b.begin(), b.end(), refA.begin(), refA.end()));

  fa::set<int> moved(std::move(a));
  EXPECT_TRUE(std::equal(moved.begin(), moved.end(), refB.begin(), refB.end()));
  moved.insert(-1);
  b = std::move(moved);
  EXPECT_EQ(b.count(-1), 1u);
  EXPECT_EQ(b.size(), refB.size() + 1u);

  fa::map<int, std::string> m;
  for (int i = 0; i < 100; ++i) {
    m[i] = std::to_string(i);
  }
  fa::map<int, std::string> m2;
  m2 = m;
  for (int i = 0; i < 100; i += 2) {
    m.erase(i);
  }
  EXPECT_EQ(m.size(), 50u);
  EXPECT_EQ(m2.size(), 100u);
  EXPECT_EQ(m2[42], "42");
}

// --- one search for unique keys ----------------------------------------------------------------

namespace
{
  /**
   * Orders like `std::less<int>`, but is not it: trees with it take the general paths.
   */
  struct OtherIntLess
  {
    [[nodiscard]] bool operator()(
      const int a,
      const int b
    ) const noexcept
    {
      return a < b;
    }
  };

  enum class Colour : int
  {
    Red,
    Green
  };

  static_assert(fa::detail::rb_is_builtin_order<std::less<int>, int>);
  static_assert(fa::detail::rb_is_builtin_order<std::less<std::uint32_t>, std::uint32_t>);
  static_assert(fa::detail::rb_is_builtin_order<std::less<Colour>, Colour>);
  static_assert(fa::detail::rb_is_builtin_order<std::less<const int*>, const int*>);
  static_assert(!fa::detail::rb_is_builtin_order<OtherIntLess, int>);
  static_assert(!fa::detail::rb_is_builtin_order<std::less<std::uint32_t>, std::int32_t>);
  static_assert(!fa::detail::rb_is_builtin_order<std::less<float>, float>, "NaN keys do not order");
  static_assert(!fa::detail::rb_is_builtin_order<std::less<std::string>, std::string>);
  static_assert(!fa::detail::rb_is_builtin_order<std::greater<int>, int>);

  /**
   * Empty when the trees under `a` and `b` have the same shape, colours and keys; else what differs first.
   */
  template <class V, class KeyOf>
  [[nodiscard]] std::string ShapeDifference(
    const rb_links* const a,
    const rb_links* const b,
    const KeyOf keyOf
  )
  {
    if (a == nullptr || b == nullptr) {
      return a == b ? std::string() : std::string("a child on one side only");
    }
    const int keyA = keyOf(static_cast<const RbNode<V>*>(a)->value);
    const int keyB = keyOf(static_cast<const RbNode<V>*>(b)->value);
    if (keyA != keyB) {
      return "keys " + std::to_string(keyA) + " and " + std::to_string(keyB) + " at the same place";
    }
    if (a->is_black() != b->is_black()) {
      return "two colours for key " + std::to_string(keyA);
    }
    std::string below = ShapeDifference<V, KeyOf>(a->left, b->left, keyOf);
    if (below.empty()) {
      below = ShapeDifference<V, KeyOf>(a->right, b->right, keyOf);
    }
    return below;
  }

  /**
   * Counts how its objects come to be.
   */
  struct Built
  {
    static inline int byDefault = 0;
    static inline int byCopy = 0;
    int value = 7;

    Built() noexcept
    {
      ++byDefault;
    }
    Built(
      const Built& other
    ) noexcept
      : value(other.value)
    {
      ++byCopy;
    }
    Built& operator=(const Built&) noexcept = default;
  };
} // namespace

TEST(
  FaMap,
  OneSearchAndGeneralPathsBuildTheSameTree
)
{
  using Value = std::pair<const int, int>;
  for (unsigned seed = 1; seed <= 4; ++seed) {
    std::mt19937 rng(seed * 7919u);
    fa::map<int, int> fast;
    fa::map<int, int, OtherIntLess> general;
    std::map<int, int> ref;
    static_assert(fa::detail::rb_tree<fa::detail::rb_map_traits<int, int>>::one_search);
    static_assert(!fa::detail::rb_tree<fa::detail::rb_map_traits<int, int, OtherIntLess>>::one_search);
    for (int step = 0; step < 4000; ++step) {
      const unsigned op = rng() % 8u;
      const int key = static_cast<int>(rng() % 90u);
      const int value = static_cast<int>(rng() % 1000u);
      SCOPED_TRACE(::testing::Message() << "seed " << seed << " step " << step << " op " << op << " key " << key);
      switch (op) {
      case 0:
      case 1: {
        const std::size_t before = ref.size();
        int& got = fast[key];
        const bool fresh = ref.find(key) == ref.end();
        ASSERT_EQ(got, fresh ? 0 : ref[key]) << "a new entry starts at zero";
        got += value;
        general[key] += value;
        ref[key] += value;
        ASSERT_EQ(ref.size(), before + (fresh ? 1u : 0u));
        break;
      }
      case 2:
      case 3: {
        const std::size_t erased = ref.erase(key);
        ASSERT_EQ(fast.erase(key), erased);
        ASSERT_EQ(general.erase(key), erased);
        break;
      }
      case 4: {
        ASSERT_EQ(fast.count(key), ref.count(key));
        ASSERT_EQ(general.count(key), ref.count(key));
        const auto range = fast.equal_range(key);
        const auto generalRange = general.equal_range(key);
        const auto refRange = ref.equal_range(key);
        ASSERT_EQ(Offset(fast.begin(), range.first, fast.end()), Offset(ref.begin(), refRange.first, ref.end()));
        ASSERT_EQ(Offset(fast.begin(), range.second, fast.end()), Offset(ref.begin(), refRange.second, ref.end()));
        ASSERT_EQ(
          Offset(general.begin(), generalRange.first, general.end()), Offset(ref.begin(), refRange.first, ref.end())
        );
        ASSERT_EQ(
          Offset(general.begin(), generalRange.second, general.end()), Offset(ref.begin(), refRange.second, ref.end())
        );
        const fa::map<int, int>& constFast = fast;
        const auto constRange = constFast.equal_range(key);
        ASSERT_TRUE(constRange.first == range.first);
        ASSERT_TRUE(constRange.second == range.second);
        break;
      }
      case 5:
        fast.insert({key, value});
        general.insert({key, value});
        ref.insert({key, value});
        break;
      case 6: {
        const auto it = fast.find(key);
        if (it != fast.end()) {
          fast.erase(it);
          general.erase(general.find(key));
          ref.erase(key);
        }
        break;
      }
      default:
        if (rng() % 40u == 0u) {
          fast.clear();
          general.clear();
          ref.clear();
        }
        break;
      }
      ASSERT_EQ(Pairs(fast), Pairs(ref));
      ASSERT_EQ(Pairs(general), Pairs(ref));
      ASSERT_TRUE(IsValidRbTree(fast.end().node(), fast.size(), MapKey{}));
      ASSERT_TRUE(IsValidRbTree(general.end().node(), general.size(), MapKey{}));
      const rb_links* const generalRoot = general.end().links()->parent();
      const std::string difference =
        ShapeDifference<Value, MapKey>(fast.end().links()->parent(), generalRoot, MapKey{});
      ASSERT_EQ(difference, "");
    }
  }
}

TEST(
  FaSet,
  OneSearchAndGeneralPathsBuildTheSameTree
)
{
  for (unsigned seed = 1; seed <= 4; ++seed) {
    std::mt19937 rng(seed * 104729u);
    fa::set<int> fast;
    fa::set<int, OtherIntLess> general;
    std::set<int> ref;
    for (int step = 0; step < 4000; ++step) {
      const unsigned op = rng() % 6u;
      const int key = static_cast<int>(rng() % 90u);
      SCOPED_TRACE(::testing::Message() << "seed " << seed << " step " << step << " op " << op << " key " << key);
      switch (op) {
      case 0:
      case 1:
        fast.insert(key);
        general.insert(key);
        ref.insert(key);
        break;
      case 2:
      case 3: {
        const std::size_t erased = ref.erase(key);
        ASSERT_EQ(static_cast<std::size_t>(fast.erase(key)), erased);
        ASSERT_EQ(static_cast<std::size_t>(general.erase(key)), erased);
        break;
      }
      case 4: {
        ASSERT_EQ(static_cast<std::size_t>(fast.count(key)), ref.count(key));
        ASSERT_EQ(static_cast<std::size_t>(general.count(key)), ref.count(key));
        const auto range = fast.equal_range(key);
        const auto generalRange = general.equal_range(key);
        const auto refRange = ref.equal_range(key);
        ASSERT_EQ(Offset(fast.begin(), range.first, fast.end()), Offset(ref.begin(), refRange.first, ref.end()));
        ASSERT_EQ(Offset(fast.begin(), range.second, fast.end()), Offset(ref.begin(), refRange.second, ref.end()));
        ASSERT_EQ(
          Offset(general.begin(), generalRange.first, general.end()), Offset(ref.begin(), refRange.first, ref.end())
        );
        ASSERT_EQ(
          Offset(general.begin(), generalRange.second, general.end()), Offset(ref.begin(), refRange.second, ref.end())
        );
        break;
      }
      default:
        if (rng() % 40u == 0u) {
          fast.clear();
          general.clear();
          ref.clear();
        }
        break;
      }
      ASSERT_EQ(Values(fast), StdValues(ref));
      ASSERT_EQ(Values(general), StdValues(ref));
      ASSERT_TRUE(IsValidRbTree(fast.end().node(), fast.size(), SetKey{}));
      ASSERT_TRUE(IsValidRbTree(general.end().node(), general.size(), SetKey{}));
      const rb_links* const generalRoot = general.end().links()->parent();
      const std::string difference = ShapeDifference<int, SetKey>(fast.end().links()->parent(), generalRoot, SetKey{});
      ASSERT_EQ(difference, "");
    }
  }
}

TEST(
  FaMap,
  ASubscriptMissBuildsItsValueOnceAndAHitBuildsNone
)
{
  fa::map<int, Built> m;
  Built::byDefault = 0;
  Built::byCopy = 0;
  EXPECT_EQ(m[3].value, 7);
  EXPECT_EQ(Built::byDefault, 1);
  EXPECT_EQ(Built::byCopy, 0) << "the value is built in its node";

  Built* const first = &m[3];
  m[3].value = 11;
  m[1].value = 5;
  m[9].value = 6;
  EXPECT_EQ(Built::byDefault, 3);
  EXPECT_EQ(Built::byCopy, 0);
  EXPECT_EQ(&m[3], first);
  EXPECT_EQ(m[3].value, 11);
  EXPECT_EQ(Built::byDefault, 3) << "a present key builds nothing";
  EXPECT_EQ(m.size(), 3u);
}

// --- copies ------------------------------------------------------------------------------------

TEST(
  FaMultimap,
  ACopyOfRandomContentKeepsEveryEntryInOrder
)
{
  using Value = std::pair<const int, int>;
  std::mt19937 rng(8191u);
  for (int round = 0; round < 40; ++round) {
    fa::multimap<int, int> m;
    std::multimap<int, int> ref;
    const int count = static_cast<int>(rng() % 300u);
    for (int i = 0; i < count; ++i) {
      const int key = static_cast<int>(rng() % 25u);
      m.insert({key, i});
      ref.insert({key, i});
      if (rng() % 5u == 0u && !ref.empty()) {
        const int gone = static_cast<int>(rng() % 25u);
        m.erase(gone);
        ref.erase(gone);
      }
    }
    const fa::multimap<int, int> copy(m);
    fa::multimap<int, int> assigned;
    assigned.insert({3, 3});
    assigned = m;
    ASSERT_EQ(Pairs(copy), Pairs(ref));
    ASSERT_EQ(Pairs(assigned), Pairs(ref));
    ASSERT_EQ(Pairs(m), Pairs(ref)) << "the source is untouched";
    ASSERT_TRUE(IsValidRbTree(copy.end().node(), copy.size(), MapKey{}));
    ASSERT_TRUE(IsValidRbTree(assigned.end().node(), assigned.size(), MapKey{}));

    // The copy has the shape that inserting the entries one by one in their order gives.
    fa::multimap<int, int> rebuilt;
    for (const auto& entry : ref) {
      rebuilt.insert(entry);
    }
    const rb_links* const rebuiltRoot = rebuilt.end().links()->parent();
    const std::string difference = ShapeDifference<Value, MapKey>(copy.end().links()->parent(), rebuiltRoot, MapKey{});
    ASSERT_EQ(difference, "");
  }
}

TEST(
  FaSet,
  ACopyHasTheShapeOfAscendingInserts
)
{
  std::mt19937 rng(127u);
  for (int round = 0; round < 40; ++round) {
    fa::set<int> s;
    std::set<int> ref;
    const int count = static_cast<int>(rng() % 400u);
    for (int i = 0; i < count; ++i) {
      const int key = static_cast<int>(rng() % 1000u);
      s.insert(key);
      ref.insert(key);
    }
    const fa::set<int> copy(s);
    fa::set<int> rebuilt;
    for (const int key : ref) {
      rebuilt.insert(key);
    }
    ASSERT_EQ(Values(copy), StdValues(ref));
    ASSERT_TRUE(IsValidRbTree(copy.end().node(), copy.size(), SetKey{}));
    const rb_links* const rebuiltRoot = rebuilt.end().links()->parent();
    const std::string difference = ShapeDifference<int, SetKey>(copy.end().links()->parent(), rebuiltRoot, SetKey{});
    ASSERT_EQ(difference, "");
  }
}

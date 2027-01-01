// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// fa::vector (src/legacy/containers/Vector.h) against std::vector, and the vector<bool> word
// helpers in fa::detail that the terrain edit buffer and the reflection of vector<bool> use.

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <list>
#include <new>
#include <random>
#include <stdexcept>
#include <type_traits>
#include <vector>

#include "ContainerTestTypes.h"
#include "legacy/containers/Vector.h"

namespace
{
  using scfa_container_tests::Tracked;
  using scfa_container_tests::TrackedCopyRelocated;
  using scfa_container_tests::Values;

  /**
   * A trivially copyable element wider than one word, for the memmove paths.
   */
  struct Pod12
  {
    int value;
    int twice;
    int negated;
  };

  template <class Vec>
  using ElemOf = std::remove_pointer_t<typename Vec::iterator>;

  template <class E>
  [[nodiscard]] E Make(
    const int v
  )
  {
    if constexpr (std::is_same_v<E, int>) {
      return v;
    } else if constexpr (std::is_same_v<E, Pod12>) {
      return Pod12{v, 2 * v, -v};
    } else {
      return E(v);
    }
  }

  template <class E>
  [[nodiscard]] long LiveCount()
  {
    if constexpr (requires { E::live; }) {
      return E::live;
    } else {
      return 0;
    }
  }

  template <class E>
  [[nodiscard]] long BadAccesses()
  {
    if constexpr (requires { E::badAccesses; }) {
      return E::badAccesses;
    } else {
      return 0;
    }
  }

  template <class E>
  void ResetCounters()
  {
    if constexpr (requires { E::ResetCounters(); }) {
      E::ResetCounters();
    }
  }

  template <class E>
  [[nodiscard]] bool CountsLiveObjects()
  {
    return requires { E::live; };
  }

  [[nodiscard]] std::size_t Pick(
    std::mt19937& rng,
    const std::size_t maxInclusive
  )
  {
    return std::uniform_int_distribution<std::size_t>(0, maxInclusive)(rng);
  }

  /**
   * Drives `Vec` and a std::vector<int> of the element values with the same seeded operations
   * and compares them after every step. A second vector takes part through copy, move and swap.
   */
  template <class Vec>
  void RunRandomOps(
    const unsigned seed,
    const int steps
  )
  {
    using E = ElemOf<Vec>;
    ResetCounters<E>();
    {
      std::mt19937 rng(seed);
      Vec v;
      Vec other;
      std::vector<int> ref;
      std::vector<int> otherRef;
      for (int step = 0; step < steps; ++step) {
        const unsigned op = rng() % 22u;
        const int value = static_cast<int>(rng() % 1000u);
        SCOPED_TRACE(::testing::Message() << "seed " << seed << " step " << step << " op " << op);
        switch (op) {
        case 0: {
          const E e = Make<E>(value);
          v.push_back(e);
          ref.push_back(value);
          break;
        }
        case 1:
          v.push_back(Make<E>(value));
          ref.push_back(value);
          break;
        case 2:
          if constexpr (std::is_same_v<E, Pod12>) {
            v.emplace_back(Make<E>(value));
          } else {
            v.emplace_back(value);
          }
          ref.push_back(value);
          break;
        case 3:
          // pop_back on an empty fa::vector does nothing.
          v.pop_back();
          if (!ref.empty()) {
            ref.pop_back();
          }
          break;
        case 4: {
          const std::size_t pos = Pick(rng, ref.size());
          const auto it = v.insert(v.begin() + pos, Make<E>(value));
          ASSERT_EQ(it, v.begin() + pos);
          ref.insert(ref.begin() + static_cast<std::ptrdiff_t>(pos), value);
          break;
        }
        case 5: {
          const std::size_t pos = Pick(rng, ref.size());
          const std::size_t count = Pick(rng, 5);
          const auto it = v.insert(v.begin() + pos, count, Make<E>(value));
          ASSERT_EQ(it, v.begin() + pos);
          ref.insert(ref.begin() + static_cast<std::ptrdiff_t>(pos), count, value);
          break;
        }
        case 6: {
          const std::size_t pos = Pick(rng, ref.size());
          const std::size_t count = Pick(rng, 6);
          std::vector<E> source;
          std::vector<int> sourceValues;
          for (std::size_t i = 0; i < count; ++i) {
            source.push_back(Make<E>(value + static_cast<int>(i)));
            sourceValues.push_back(value + static_cast<int>(i));
          }
          const E* const first = source.data();
          const auto it = v.insert(v.begin() + pos, first, first + count);
          ASSERT_EQ(it, v.begin() + pos);
          ref.insert(ref.begin() + static_cast<std::ptrdiff_t>(pos), sourceValues.begin(), sourceValues.end());
          break;
        }
        case 7:
          if (!ref.empty()) {
            const std::size_t pos = Pick(rng, ref.size() - 1);
            const auto it = v.erase(v.begin() + pos);
            ASSERT_EQ(it, v.begin() + pos);
            ref.erase(ref.begin() + static_cast<std::ptrdiff_t>(pos));
          }
          break;
        case 8: {
          const std::size_t first = Pick(rng, ref.size());
          const std::size_t last = first + Pick(rng, ref.size() - first);
          const auto it = v.erase(v.begin() + first, v.begin() + last);
          ASSERT_EQ(it, v.begin() + first);
          ref.erase(ref.begin() + static_cast<std::ptrdiff_t>(first), ref.begin() + static_cast<std::ptrdiff_t>(last));
          break;
        }
        case 9: {
          const std::size_t n = Pick(rng, ref.size() + 8);
          v.resize(n);
          ref.resize(n, 0);
          break;
        }
        case 10: {
          const std::size_t n = Pick(rng, ref.size() + 8);
          v.resize(n, Make<E>(value));
          ref.resize(n, value);
          break;
        }
        case 11:
          if (rng() % 8u == 0u) {
            const std::size_t capacity = v.capacity();
            v.clear();
            ref.clear();
            ASSERT_EQ(v.capacity(), capacity);
          }
          break;
        case 12: {
          const std::size_t n = Pick(rng, ref.size() + 40);
          v.reserve(n);
          ASSERT_GE(v.capacity(), n);
          break;
        }
        case 13: {
          const std::size_t count = Pick(rng, ref.size() + 6);
          std::vector<E> source;
          std::vector<int> sourceValues;
          for (std::size_t i = 0; i < count; ++i) {
            source.push_back(Make<E>(value - static_cast<int>(i)));
            sourceValues.push_back(value - static_cast<int>(i));
          }
          v.assign(source.data(), count);
          ref = sourceValues;
          break;
        }
        case 14: {
          const std::size_t count = Pick(rng, 10);
          v.assign(count, Make<E>(value));
          ref.assign(count, value);
          break;
        }
        case 15:
          other = v;
          otherRef = ref;
          break;
        case 16:
          v.swap(other);
          std::swap(ref, otherRef);
          break;
        case 17:
          v = std::move(other);
          ref = otherRef;
          otherRef.clear();
          ASSERT_TRUE(other.empty());
          ASSERT_EQ(other.capacity(), 0u);
          break;
        case 18:
          if (!ref.empty()) {
            // The value refers into the vector itself; insert copies it first.
            const std::size_t pos = Pick(rng, ref.size());
            const std::size_t from = Pick(rng, ref.size() - 1);
            const int expected = ref[from];
            v.insert(v.begin() + pos, v[from]);
            ref.insert(ref.begin() + static_cast<std::ptrdiff_t>(pos), expected);
          }
          break;
        case 19:
          if (!ref.empty()) {
            const std::size_t from = Pick(rng, ref.size() - 1);
            const int expected = ref[from];
            if ((rng() & 1u) != 0u) {
              v.push_back(v[from]);
            } else {
              v.emplace_back(v[from]);
            }
            ref.push_back(expected);
          }
          break;
        case 20: {
          const std::size_t pos = Pick(rng, ref.size());
          const std::size_t count = Pick(rng, 3);
          if (!ref.empty() && count != 0u) {
            const std::size_t from = Pick(rng, ref.size() - 1);
            const int expected = ref[from];
            v.insert(v.begin() + pos, count, v[from]);
            ref.insert(ref.begin() + static_cast<std::ptrdiff_t>(pos), count, expected);
          }
          break;
        }
        default:
          if (!ref.empty()) {
            ASSERT_EQ(Values(&v.front(), &v.front() + 1), std::vector<int>{ref.front()});
            ASSERT_EQ(Values(&v.back(), &v.back() + 1), std::vector<int>{ref.back()});
          }
          break;
        }
        ASSERT_EQ(Values(v), ref);
        ASSERT_EQ(Values(other), otherRef);
        ASSERT_EQ(v.size(), ref.size());
        ASSERT_EQ(v.empty(), ref.empty());
        ASSERT_LE(v.size(), v.capacity());
        if (CountsLiveObjects<E>()) {
          ASSERT_EQ(LiveCount<E>(), static_cast<long>(v.size() + other.size()));
        }
        ASSERT_EQ(BadAccesses<E>(), 0);
      }
    }
    EXPECT_EQ(LiveCount<E>(), 0);
    EXPECT_EQ(BadAccesses<E>(), 0);
  }

  template <class Vec>
  [[nodiscard]] std::vector<std::size_t> CapacitiesWhilePushing(
    const int count,
    const bool emplace
  )
  {
    Vec v;
    std::vector<std::size_t> capacities;
    for (int i = 0; i < count; ++i) {
      if (emplace) {
        v.emplace_back(i);
      } else {
        const int value = i;
        v.push_back(value);
      }
      if (capacities.empty() || capacities.back() != v.capacity()) {
        capacities.push_back(v.capacity());
      }
    }
    return capacities;
  }
} // namespace

TEST(
  FaVector,
  EmptyVectorHasNoStorage
)
{
  const fa::vector<int> v;
  EXPECT_TRUE(v.empty());
  EXPECT_EQ(v.size(), 0u);
  EXPECT_EQ(v.capacity(), 0u);
  EXPECT_EQ(v.data(), nullptr);
  EXPECT_EQ(v.begin(), v.end());
}

TEST(
  FaVector,
  HoldsOnlyItsThreeRangePointers
)
{
  EXPECT_EQ(sizeof(fa::vector<int>), 3 * sizeof(void*));
}

TEST(
  FaVector,
  GrowthAddsHalfTheCapacity
)
{
  // MSVC8's growth: the new capacity is cap + cap / 2, or the size needed when that is more.
  const std::vector<std::size_t> expected{1, 2, 3, 4, 6, 9, 13, 19, 28, 42};
  EXPECT_EQ(CapacitiesWhilePushing<fa::vector<int>>(30, false), expected);
  EXPECT_EQ(CapacitiesWhilePushing<fa::vector<int>>(30, true), expected);
  EXPECT_EQ((CapacitiesWhilePushing<fa::vector<int>>(30, false)), expected);
}

TEST(
  FaVector,
  InsertGrowsToTheLargerOfHalfAndNeed
)
{
  fa::vector<int> v;
  v.insert(v.end(), 10u, 1);
  EXPECT_EQ(v.capacity(), 10u);
  v.insert(v.end(), 1u, 2);
  EXPECT_EQ(v.capacity(), 15u);
  v.insert(v.begin(), 20u, 3);
  EXPECT_EQ(v.capacity(), 31u);
  EXPECT_EQ(v.size(), 31u);
}

TEST(
  FaVector,
  Constructors
)
{
  const fa::vector<int> sized(3);
  EXPECT_EQ(Values(sized), (std::vector<int>{0, 0, 0}));
  EXPECT_EQ(sized.capacity(), 3u);

  const fa::vector<int> filled(4, 7);
  EXPECT_EQ(Values(filled), (std::vector<int>{7, 7, 7, 7}));

  const std::list<int> source{5, 6, 7};
  const fa::vector<int> ranged(source.begin(), source.end());
  EXPECT_EQ(Values(ranged), (std::vector<int>{5, 6, 7}));

  const std::vector<int> stdSource{1, 2, 3, 4, 5};
  const fa::vector<int> converted(stdSource);
  EXPECT_EQ(Values(converted), stdSource);
  EXPECT_EQ(converted.to_std(), stdSource);

  const fa::vector<int> empty(0, 1);
  EXPECT_EQ(empty.data(), nullptr);
  EXPECT_EQ(empty.capacity(), 0u);

  fa::vector<int> copied(filled);
  EXPECT_EQ(Values(copied), Values(filled));
  EXPECT_NE(copied.data(), filled.data());

  int* const storage = copied.data();
  fa::vector<int> moved(std::move(copied));
  EXPECT_EQ(moved.data(), storage);
  EXPECT_EQ(copied.data(), nullptr);
  EXPECT_EQ(copied.capacity(), 0u);
  EXPECT_EQ(Values(moved), (std::vector<int>{7, 7, 7, 7}));
}

TEST(
  FaVector,
  CopyAssignmentCoversEveryCapacityCase
)
{
  fa::vector<int> target;
  const fa::vector<int> small(2, 1);
  const fa::vector<int> big(9, 2);
  const fa::vector<int> none;

  target = big; // grows from nothing
  EXPECT_EQ(Values(target), Values(big));
  const std::size_t capacity = target.capacity();

  target = small; // shrinks in place
  EXPECT_EQ(Values(target), Values(small));
  EXPECT_EQ(target.capacity(), capacity);

  target = big; // grows within the capacity
  EXPECT_EQ(Values(target), Values(big));
  EXPECT_EQ(target.capacity(), capacity);

  target = none; // empties and keeps the capacity
  EXPECT_TRUE(target.empty());
  EXPECT_EQ(target.capacity(), capacity);
}

TEST(
  FaVector,
  SelfAssignmentKeepsTheContents
)
{
  fa::vector<Tracked> v;
  for (int i = 0; i < 5; ++i) {
    v.emplace_back(i);
  }
  const fa::vector<Tracked>& alias = v;
  v = alias;
  EXPECT_EQ(Values(v), (std::vector<int>{0, 1, 2, 3, 4}));
  fa::vector<Tracked>& mutableAlias = v;
  v = std::move(mutableAlias);
  EXPECT_EQ(Values(v), (std::vector<int>{0, 1, 2, 3, 4}));
  EXPECT_EQ(Tracked::badAccesses, 0);
}

TEST(
  FaVector,
  EraseReturnsTheNextPosition
)
{
  fa::vector<int> v;
  for (int i = 0; i < 8; ++i) {
    v.push_back(i);
  }
  // The erase runs in its own statement: end() moves with it.
  int* next = v.erase(v.begin());
  EXPECT_EQ(next, v.begin());
  EXPECT_EQ(Values(v), (std::vector<int>{1, 2, 3, 4, 5, 6, 7}));
  next = v.erase(v.end() - 1);
  EXPECT_EQ(next, v.end());
  EXPECT_EQ(Values(v), (std::vector<int>{1, 2, 3, 4, 5, 6}));
  next = v.erase(v.begin() + 2, v.begin() + 4);
  EXPECT_EQ(next, v.begin() + 2);
  EXPECT_EQ(Values(v), (std::vector<int>{1, 2, 5, 6}));
  next = v.erase(v.begin() + 1, v.begin() + 1);
  EXPECT_EQ(next, v.begin() + 1);
  EXPECT_EQ(Values(v), (std::vector<int>{1, 2, 5, 6}));
  next = v.erase(v.begin(), v.end());
  EXPECT_EQ(next, v.end());
  EXPECT_TRUE(v.empty());
}

TEST(
  FaVector,
  InsertWithinAndPastTheCapacity
)
{
  fa::vector<int> v;
  v.reserve(10);
  for (int i = 0; i < 4; ++i) {
    v.push_back(i);
  }
  const int* const storage = v.data();
  // Fewer new elements than the tail behind the position, then more.
  v.insert(v.begin() + 1, 2u, 9);
  EXPECT_EQ(Values(v), (std::vector<int>{0, 9, 9, 1, 2, 3}));
  v.insert(v.begin() + 5, 3u, 8);
  EXPECT_EQ(Values(v), (std::vector<int>{0, 9, 9, 1, 2, 8, 8, 8, 3}));
  EXPECT_EQ(v.data(), storage);

  const int extra[] = {40, 41, 42};
  v.insert(v.begin() + 2, extra, extra + 3);
  EXPECT_EQ(Values(v), (std::vector<int>{0, 9, 40, 41, 42, 9, 1, 2, 8, 8, 8, 3}));
  EXPECT_NE(v.data(), storage);
  EXPECT_EQ(v.insert(v.begin() + 3, extra, extra), v.begin() + 3);
  EXPECT_EQ(v.insert(v.begin() + 3, 0u, 5), v.begin() + 3);
  EXPECT_EQ(v.size(), 12u);
}

namespace
{
  /**
   * Links itself at the head of a chain when it is built or copied, as the engine's weak pointers and Lua objects do.
   * It has no move of its own.
   */
  struct ChainLinked
  {
    static inline ChainLinked* head = nullptr;
    ChainLinked* next = nullptr;
    int value = 0;

    explicit ChainLinked(
      const int v
    ) noexcept
      : value(v)
    {
      Link();
    }
    ChainLinked(
      const ChainLinked& other
    ) noexcept
      : value(other.value)
    {
      Link();
    }
    ChainLinked& operator=(
      const ChainLinked& other
    ) noexcept
    {
      value = other.value;
      return *this;
    }
    ~ChainLinked() noexcept
    {
      ChainLinked** cursor = &head;
      while (*cursor != this) {
        cursor = &(*cursor)->next;
      }
      *cursor = next;
    }

    void Link() noexcept
    {
      next = head;
      head = this;
    }

    [[nodiscard]] static std::vector<int> Chain()
    {
      std::vector<int> out;
      for (const ChainLinked* node = head; node != nullptr; node = node->next) {
        out.push_back(node->value);
      }
      return out;
    }
  };
} // namespace

TEST(
  FaVector,
  GrowthLinksTheNewElementAfterTheCarriedOnes
)
{
  // The order of a chain that elements link themselves into is part of what a growing vector does: the carried
  // elements link first, in their order, then the new one.
  for (const int how : {0, 1, 2}) {
    SCOPED_TRACE(how);
    {
      fa::vector<ChainLinked> v;
      v.reserve(3);
      v.emplace_back(0);
      v.emplace_back(1);
      v.emplace_back(2);
      ASSERT_EQ(v.size(), v.capacity());
      ASSERT_EQ(ChainLinked::Chain(), (std::vector<int>{2, 1, 0}));
      if (how == 0) {
        v.emplace_back(3);
      } else if (how == 1) {
        const ChainLinked extra(3);
        v.push_back(extra);
      } else {
        v.push_back(ChainLinked(3));
      }
      EXPECT_EQ(ChainLinked::Chain(), (std::vector<int>{3, 2, 1, 0}));

      // With room nothing is carried.
      v.emplace_back(4);
      EXPECT_EQ(ChainLinked::Chain(), (std::vector<int>{4, 3, 2, 1, 0}));
    }
    EXPECT_TRUE(ChainLinked::Chain().empty());
  }
}

namespace
{
  /**
   * As ChainLinked, and an assignment links again at the head, as WeakPtr's does for another owner. It has no move.
   */
  struct ChainRelinked : ChainLinked
  {
    using ChainLinked::ChainLinked;
    ChainRelinked(const ChainRelinked&) noexcept = default;
    ChainRelinked& operator=(
      const ChainRelinked& other
    ) noexcept
    {
      value = other.value;
      ChainLinked** cursor = &head;
      while (*cursor != this) {
        cursor = &(*cursor)->next;
      }
      *cursor = next;
      Link();
      return *this;
    }
  };
} // namespace

TEST(
  FaVector,
  InsertionWithRoomLinksTheTailFromItsEnd
)
{
  // The tail goes up from its end and the new element comes last, so the chain ends in the elements' order.
  fa::vector<ChainRelinked> v;
  v.reserve(8);
  for (int value = 0; value < 4; ++value) {
    v.emplace_back(value);
  }
  {
    const ChainRelinked extra(9);
    v.insert(v.begin() + 1, extra);
    EXPECT_EQ(ChainLinked::Chain(), (std::vector<int>{9, 1, 2, 3, 9, 0})); // the second 9 is `extra`
  }
  EXPECT_EQ(ChainLinked::Chain(), (std::vector<int>{9, 1, 2, 3, 0}));
  {
    const ChainRelinked extra(7);
    v.insert(v.begin() + 4, 2, extra); // longer than the tail
    EXPECT_EQ(v.size(), 7u);
  }
  EXPECT_EQ(ChainLinked::Chain(), (std::vector<int>{7, 7, 3, 9, 1, 2, 0}));
}

namespace
{
  /**
   * Counts its copies; a move is free.
   */
  struct CopyCounted
  {
    static inline long copies = 0;
    int value = 0;

    CopyCounted() noexcept = default;
    explicit CopyCounted(
      const int v
    ) noexcept
      : value(v)
    {}
    CopyCounted(
      const CopyCounted& other
    ) noexcept
      : value(other.value)
    {
      ++copies;
    }
    CopyCounted(
      CopyCounted&& other
    ) noexcept
      : value(other.value)
    {}
    CopyCounted& operator=(
      const CopyCounted& other
    ) noexcept
    {
      value = other.value;
      ++copies;
      return *this;
    }
    CopyCounted& operator=(
      CopyCounted&& other
    ) noexcept
    {
      value = other.value;
      return *this;
    }
  };
} // namespace

TEST(
  FaVector,
  FillsCopyOnlyTheNewElements
)
{
  const auto values = [](const fa::vector<CopyCounted>& v) {
    std::vector<int> out;
    for (const CopyCounted& e : v) {
      out.push_back(e.value);
    }
    return out;
  };

  fa::vector<CopyCounted> v;
  v.reserve(32);
  for (int i = 0; i < 4; ++i) {
    v.emplace_back(i);
  }

  // The value's own copy and one per new element; the tail behind the position moves.
  CopyCounted::copies = 0;
  v.insert(v.begin() + 1, 3u, CopyCounted(9));
  EXPECT_EQ(CopyCounted::copies, 4);
  EXPECT_EQ(values(v), (std::vector<int>{0, 9, 9, 9, 1, 2, 3}));

  CopyCounted::copies = 0;
  v.insert(v.begin() + 6, CopyCounted(8));
  EXPECT_EQ(CopyCounted::copies, 2);
  EXPECT_EQ(values(v), (std::vector<int>{0, 9, 9, 9, 1, 2, 8, 3}));

  // resize(n) copies its one default value into each new element.
  CopyCounted::copies = 0;
  v.resize(v.size() + 5);
  EXPECT_EQ(CopyCounted::copies, 5);
  EXPECT_EQ(values(v), (std::vector<int>{0, 9, 9, 9, 1, 2, 8, 3, 0, 0, 0, 0, 0}));

  CopyCounted::copies = 0;
  v.assign(4u, CopyCounted(7));
  EXPECT_EQ(CopyCounted::copies, 5);
  EXPECT_EQ(values(v), (std::vector<int>{7, 7, 7, 7}));

  // A full vector takes the new element as one copy; the old ones move to the new block.
  fa::vector<CopyCounted> full;
  full.reserve(2);
  full.emplace_back(1);
  full.emplace_back(2);
  const CopyCounted extra(3);
  CopyCounted::copies = 0;
  full.push_back(extra);
  EXPECT_EQ(CopyCounted::copies, 1);
  EXPECT_EQ(values(full), (std::vector<int>{1, 2, 3}));
}

TEST(
  FaVector,
  DestroysEachElementOnce
)
{
  Tracked::ResetCounters();
  {
    fa::vector<Tracked> v;
    for (int i = 0; i < 20; ++i) {
      v.emplace_back(i);
    }
    EXPECT_EQ(Tracked::live, 20);
    v.erase(v.begin() + 3, v.begin() + 8);
    EXPECT_EQ(Tracked::live, 15);
    v.resize(4);
    EXPECT_EQ(Tracked::live, 4);
    v.resize(10, Tracked(5));
    EXPECT_EQ(Tracked::live, 10);
    v.pop_back();
    EXPECT_EQ(Tracked::live, 9);
    v.clear();
    EXPECT_EQ(Tracked::live, 0);
    for (int i = 0; i < 6; ++i) {
      v.emplace_back(i);
    }
    EXPECT_EQ(Values(v), (std::vector<int>{0, 1, 2, 3, 4, 5}));
  }
  EXPECT_EQ(Tracked::live, 0);
  EXPECT_EQ(Tracked::badAccesses, 0);
}

TEST(
  FaVector,
  TidyFreesAndReleaseHandsTheStorageOver
)
{
  fa::vector<int> v(5, 3);
  v.tidy();
  EXPECT_EQ(v.capacity(), 0u);
  EXPECT_EQ(v.data(), nullptr);

  v.assign(3u, 4);
  int* const storage = v.data();
  v.release_storage_without_free();
  EXPECT_EQ(v.data(), nullptr);
  EXPECT_EQ(v.size(), 0u);
  EXPECT_EQ(storage[0], 4);
  ::operator delete(storage);
}

TEST(
  FaVector,
  UncheckedPushAndPopMoveOnlyTheEnd
)
{
  fa::vector<int> v;
  v.reserve(4);
  v.push_back(1);
  v.push_back(2);
  v.push_back(3);
  v.pop_back_no_destroy();
  EXPECT_EQ(v.size(), 2u);
  v.push_back_no_construct();
  EXPECT_EQ(v.size(), 3u);
  EXPECT_EQ(v[2], 3);
  EXPECT_EQ(v.ptr_at(1), v.data() + 1);
}

TEST(
  FaVector,
  TooLongRequestsThrow
)
{
  fa::vector<int> v(2, 1);
  EXPECT_THROW(v.reserve(fa::vector<int>::max_size() + 1), std::length_error);
  EXPECT_THROW(v.insert(v.begin(), fa::vector<int>::max_size(), 0), std::length_error);
  EXPECT_EQ(Values(v), (std::vector<int>{1, 1}));
  EXPECT_THROW((void)fa::detail::allocate_checked<int>(0x40000000u), std::bad_alloc);
  EXPECT_EQ(fa::vector<int>::max_size(), 0xFFFFFFFFu / sizeof(int));
}

TEST(
  FaVector,
  ConversionsToAndFromStd
)
{
  fa::vector<int> v;
  v.assign(std::vector<int>{3, 1, 4, 1, 5});
  EXPECT_EQ(v.to_std(), (std::vector<int>{3, 1, 4, 1, 5}));
  v.assign(std::vector<int>{9});
  EXPECT_EQ(v.to_std(), (std::vector<int>{9}));
}

TEST(
  FaVector,
  PushBackOfAnOwnElementAtCapacity
)
{
  Tracked::ResetCounters();
  {
    fa::vector<Tracked> v;
    for (int i = 0; i < 4; ++i) {
      v.emplace_back(10 + i);
    }
    ASSERT_EQ(v.size(), v.capacity());
    v.push_back(v[1]);
    EXPECT_EQ(Values(v), (std::vector<int>{10, 11, 12, 13, 11}));
  }
  EXPECT_EQ(Tracked::badAccesses, 0);
}

/**
 * emplace_back and push_back(T&&) grew the storage before they built the new element, so an
 * argument that refers into the vector was read after it was destroyed and freed.
 */
TEST(
  FaVector,
  EmplaceBackOfAnOwnElementAtCapacity
)
{
  Tracked::ResetCounters();
  {
    fa::vector<Tracked> v;
    for (int i = 0; i < 4; ++i) {
      v.emplace_back(10 + i);
    }
    ASSERT_EQ(v.size(), v.capacity());
    v.emplace_back(v[1]);
    EXPECT_EQ(Values(v), (std::vector<int>{10, 11, 12, 13, 11}));
  }
  EXPECT_EQ(Tracked::badAccesses, 0);
  EXPECT_EQ(Tracked::live, 0);
}

TEST(
  FaVector,
  MovingPushBackOfAnOwnElementAtCapacity
)
{
  Tracked::ResetCounters();
  {
    fa::vector<Tracked> v;
    for (int i = 0; i < 4; ++i) {
      v.emplace_back(10 + i);
    }
    ASSERT_EQ(v.size(), v.capacity());
    v.push_back(std::move(v[1]));
    EXPECT_EQ(Values(v), (std::vector<int>{10, Tracked::kMovedFrom, 12, 13, 11}));
    ASSERT_EQ(v.size(), v.capacity() - 1);
    v.emplace_back(std::move(v[2]));
    EXPECT_EQ(Values(v), (std::vector<int>{10, Tracked::kMovedFrom, Tracked::kMovedFrom, 13, 11, 12}));
  }
  EXPECT_EQ(Tracked::badAccesses, 0);
  EXPECT_EQ(Tracked::live, 0);

  // The same for an element that is copied into the new block (its move may throw).
  TrackedCopyRelocated::ResetCounters();
  {
    fa::vector<TrackedCopyRelocated> v;
    for (int i = 0; i < 4; ++i) {
      v.emplace_back(10 + i);
    }
    ASSERT_EQ(v.size(), v.capacity());
    v.emplace_back(v[3]);
    v.push_back(std::move(v[0]));
    EXPECT_EQ(Values(v), (std::vector<int>{TrackedCopyRelocated::kMovedFrom, 11, 12, 13, 13, 10}));
  }
  EXPECT_EQ(TrackedCopyRelocated::badAccesses, 0);
  EXPECT_EQ(TrackedCopyRelocated::live, 0);
}

TEST(
  FaVector,
  RandomOpsMatchStdVectorInt
)
{
  for (unsigned seed = 1; seed <= 4; ++seed) {
    RunRandomOps<fa::vector<int>>(seed, 2500);
  }
}

TEST(
  FaVector,
  RandomOpsMatchStdVectorWithoutProxy
)
{
  RunRandomOps<fa::vector<int>>(11, 2500);
  RunRandomOps<fa::vector<Tracked>>(12, 2500);
}

TEST(
  FaVector,
  RandomOpsMatchStdVectorWideTrivialElement
)
{
  for (unsigned seed = 21; seed <= 23; ++seed) {
    RunRandomOps<fa::vector<Pod12>>(seed, 2500);
  }
}

TEST(
  FaVector,
  RandomOpsMatchStdVectorTrackedElement
)
{
  for (unsigned seed = 31; seed <= 34; ++seed) {
    RunRandomOps<fa::vector<Tracked>>(seed, 2500);
  }
}

TEST(
  FaVector,
  RandomOpsMatchStdVectorCopyRelocatedElement
)
{
  for (unsigned seed = 41; seed <= 43; ++seed) {
    RunRandomOps<fa::vector<TrackedCopyRelocated>>(seed, 2500);
  }
}

// --- vector<bool> word helpers ------------------------------------------------------------------

namespace
{
  using Cursor = fa::detail::vector_bool_word_cursor;
  using WordStorage = fa::detail::vector_bool_storage;

  [[nodiscard]] long GlobalBit(
    const std::uint32_t* const base,
    const Cursor& c
  )
  {
    return static_cast<long>(c.word - base) * 32 + static_cast<long>(c.bit);
  }

  [[nodiscard]] Cursor CursorAt(
    std::uint32_t* const base,
    const long bit
  )
  {
    return Cursor{base + bit / 32, static_cast<std::uint32_t>(bit % 32)};
  }

  [[nodiscard]] void* AllocateWords(
    const unsigned int count
  )
  {
    return ::operator new(static_cast<std::size_t>(count) * sizeof(std::uint32_t));
  }

  [[nodiscard]] WordStorage StorageWithRoomFor(
    const unsigned int count
  )
  {
    WordStorage storage{};
    storage.begin = static_cast<std::uint32_t*>(AllocateWords(count));
    storage.end = storage.begin;
    storage.capacityEnd = storage.begin + count;
    return storage;
  }

  [[nodiscard]] std::vector<std::uint32_t> WordsOf(
    const WordStorage& storage
  )
  {
    return std::vector<std::uint32_t>(storage.begin, storage.end);
  }

  void EraseWords(
    WordStorage* const storage,
    std::uint32_t* const first,
    std::uint32_t* const last
  )
  {
    storage->end = std::copy(last, storage->end, first);
  }

  void ThrowTooLong()
  {
    throw std::length_error("vector<bool> overlong");
  }
} // namespace

TEST(
  FaVectorBool,
  AdvanceMatchesBitIndices
)
{
  std::uint32_t words[8]{};
  std::mt19937 rng(7);
  for (int step = 0; step < 5000; ++step) {
    const long from = static_cast<long>(rng() % 257u);
    const long to = static_cast<long>(rng() % 257u);
    SCOPED_TRACE(::testing::Message() << "from " << from << " to " << to);
    Cursor c = CursorAt(words, from);
    (void)fa::detail::AdvanceCursorBits(&c, static_cast<int>(to - from));
    ASSERT_EQ(GlobalBit(words, c), to);
    ASSERT_LT(c.bit, 32u);
  }
}

TEST(
  FaVectorBool,
  InsertFillWordsMatchesStdInsert
)
{
  std::mt19937 rng(12);
  WordStorage storage = StorageWithRoomFor(0u);
  std::vector<std::uint32_t> ref;
  for (int step = 0; step < 3000; ++step) {
    const std::size_t pos = Pick(rng, ref.size());
    const std::size_t count = Pick(rng, 4);
    const std::uint32_t fill = static_cast<std::uint32_t>(rng());
    SCOPED_TRACE(::testing::Message() << "step " << step << " pos " << pos << " count " << count);
    const std::size_t capacityBefore = static_cast<std::size_t>(storage.capacityEnd - storage.begin);
    std::uint32_t* const at =
      fa::detail::InsertFillWords(&storage, storage.begin + pos, count, fill, ThrowTooLong, AllocateWords);
    ref.insert(ref.begin() + static_cast<std::ptrdiff_t>(pos), count, fill);
    ASSERT_EQ(at, storage.begin + pos);
    ASSERT_EQ(WordsOf(storage), ref);
    const std::size_t capacity = static_cast<std::size_t>(storage.capacityEnd - storage.begin);
    if (capacityBefore < ref.size()) {
      ASSERT_EQ(capacity, std::max(capacityBefore + capacityBefore / 2, ref.size()));
    } else {
      ASSERT_EQ(capacity, capacityBefore);
    }
    if (ref.size() > 200) {
      const std::size_t first = Pick(rng, ref.size());
      EraseWords(&storage, storage.begin + first, storage.end);
      ref.resize(first);
      ASSERT_EQ(WordsOf(storage), ref);
    }
  }
  EXPECT_THROW(
    (void)fa::detail::InsertFillWords(&storage, storage.begin, 0x3FFFFFFFu, 1u, ThrowTooLong, AllocateWords),
    std::length_error
  );
  ::operator delete(storage.begin);
}

TEST(
  FaVectorBool,
  ResizeWordStorageGrowsWithFillAndErasesTheTail
)
{
  const auto growWords =
    [](WordStorage* const s, std::uint32_t* const at, const std::size_t count, const std::uint32_t fill) {
    (void)fa::detail::InsertFillWords(s, at, count, fill, ThrowTooLong, AllocateWords);
  };
  WordStorage storage = StorageWithRoomFor(2u);

  EXPECT_EQ(fa::detail::ResizeWordStorage(&storage, 3u, 0xABu, growWords, EraseWords), 3u);
  EXPECT_EQ(WordsOf(storage), (std::vector<std::uint32_t>{0xAB, 0xAB, 0xAB}));
  EXPECT_EQ(fa::detail::ResizeWordStorage(&storage, 5u, 0x11u, growWords, EraseWords), 5u);
  EXPECT_EQ(WordsOf(storage), (std::vector<std::uint32_t>{0xAB, 0xAB, 0xAB, 0x11, 0x11}));
  EXPECT_EQ(fa::detail::ResizeWordStorage(&storage, 1u, 0x22u, growWords, EraseWords), 1u);
  EXPECT_EQ(WordsOf(storage), (std::vector<std::uint32_t>{0xAB}));
  EXPECT_EQ(fa::detail::ResizeWordStorage(&storage, 1u, 0x22u, growWords, EraseWords), 1u);
  EXPECT_EQ(WordsOf(storage), (std::vector<std::uint32_t>{0xAB}));
  ::operator delete(storage.begin);
}

// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The path search's order of expansion, and so every path, rests on the heap leaving each entry and handle in the
// same slot, ties included, so the check is slot for slot after every operation.

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <random>
#include <vector>

#include "scfa/core/algorithms/AStarSearch.h"
#include "moho/sim/SOCellPos.h"

namespace
{
  using Heap = scfa::AStarOpenHeap<moho::SOCellPos>;
  using Node = Heap::node_type;

  struct ReferenceHeap
  {
    struct Entry
    {
      float priority;
      Node* node;
      std::int32_t handle;
    };

    std::vector<Entry> entries;
    std::vector<std::int32_t> indexByHandle;
    std::int32_t freeHandle = -1;

    void Swap(
      const std::size_t a,
      const std::size_t b
    )
    {
      const Entry saved = entries[a];
      entries[a] = entries[b];
      entries[b] = saved;
      indexByHandle[static_cast<std::size_t>(entries[a].handle)] = static_cast<std::int32_t>(a);
      indexByHandle[static_cast<std::size_t>(entries[b].handle)] = static_cast<std::int32_t>(b);
    }

    void SiftUp(
      std::size_t index
    )
    {
      while (index != 0) {
        const std::size_t parent = (index - 1) / 2;
        if (entries[index].priority > entries[parent].priority) {
          break;
        }
        Swap(parent, index);
        index = parent;
      }
    }

    void SiftDown(
      std::size_t index,
      const std::size_t count
    )
    {
      for (;;) {
        const std::size_t left = 2 * index + 1;
        if (left >= count) {
          break;
        }
        std::size_t smallest = index;
        if (entries[index].priority > entries[left].priority) {
          smallest = left;
        }
        const std::size_t right = left + 1;
        if (right < count && entries[smallest].priority > entries[right].priority) {
          smallest = right;
        }
        if (smallest == index) {
          break;
        }
        Swap(index, smallest);
        index = smallest;
      }
    }

    std::int32_t Push(
      const float priority,
      Node* const node
    )
    {
      const std::size_t at = entries.size();
      std::int32_t handle;
      if (freeHandle == -1) {
        handle = static_cast<std::int32_t>(indexByHandle.size());
        indexByHandle.push_back(static_cast<std::int32_t>(at));
      } else {
        handle = freeHandle;
        freeHandle = indexByHandle[static_cast<std::size_t>(handle)];
        indexByHandle[static_cast<std::size_t>(handle)] = static_cast<std::int32_t>(at);
      }
      entries.push_back(Entry{priority, node, handle});
      SiftUp(at);
      return handle;
    }

    void Pop()
    {
      const std::size_t count = entries.size();
      const std::size_t last = count - 1;
      if (count != 1) {
        Swap(last, 0);
        SiftDown(0, last);
      }
      const std::int32_t released = entries[last].handle;
      indexByHandle[static_cast<std::size_t>(released)] = freeHandle;
      freeHandle = released;
      entries.resize(last);
    }

    void UpdatePriority(
      const std::int32_t handle,
      const float priority
    )
    {
      const std::size_t index = static_cast<std::size_t>(indexByHandle[static_cast<std::size_t>(handle)]);
      const float previous = entries[index].priority;
      entries[index].priority = priority;
      if (previous > priority) {
        SiftUp(index);
      } else {
        SiftDown(index, entries.size());
      }
    }
  };

  void ExpectSame(
    const Heap& heap,
    const ReferenceHeap& reference,
    const int step
  )
  {
    ASSERT_EQ(heap.Entries().size(), reference.entries.size()) << "step " << step;
    for (std::size_t i = 0; i < reference.entries.size(); ++i) {
      const Heap::Entry& got = heap.Entries()[i];
      const ReferenceHeap::Entry& want = reference.entries[i];
      ASSERT_EQ(got.mNode, want.node) << "step " << step << " slot " << i;
      ASSERT_EQ(got.mHandle, want.handle) << "step " << step << " slot " << i;
      ASSERT_EQ(got.mPriority, want.priority) << "step " << step << " slot " << i;
    }
    ASSERT_EQ(heap.IndexByHandle().size(), reference.indexByHandle.size()) << "step " << step;
    for (std::size_t i = 0; i < reference.indexByHandle.size(); ++i) {
      ASSERT_EQ(heap.IndexByHandle()[i], reference.indexByHandle[i]) << "step " << step << " handle " << i;
    }
    ASSERT_EQ(heap.FreeHandle(), reference.freeHandle) << "step " << step;
  }

  /**
   * `levels` distinct priorities, so most comparisons meet a tie.
   */
  void RunSeeded(
    const unsigned seed,
    const int levels,
    const int steps,
    const bool flipSwitch = false
  )
  {
    std::mt19937 rng(seed);
    std::vector<Node> nodes(static_cast<std::size_t>(steps) + 1);
    Heap heap;
    ReferenceHeap reference;
    std::vector<std::int32_t> live; // handles still in both heaps
    std::size_t nextNode = 0;
    std::uniform_int_distribution<int> priorityLevel(0, levels - 1);
    std::uniform_int_distribution<int> op(0, 9);

    for (int step = 0; step < steps; ++step) {
      if (flipSwitch) {
        // sim_PathFastSearch typed in the console between two heap operations of one search.
        scfa::gAStarFastSearch = (rng() % 2u) == 0u;
      }
      const int choice = op(rng);
      if (choice < 5 || live.empty()) {
        const float priority = static_cast<float>(priorityLevel(rng)) * 0.5f;
        Node* const node = &nodes[nextNode++];
        const std::int32_t handle = heap.Push(priority, node);
        ASSERT_EQ(handle, reference.Push(priority, node)) << "step " << step;
        live.push_back(handle);
      } else if (choice < 8) {
        const std::int32_t top = reference.entries[0].handle;
        ASSERT_EQ(heap.top(), reference.entries[0].node) << "step " << step;
        (void)heap.Pop();
        reference.Pop();
        for (std::size_t i = 0; i < live.size(); ++i) {
          if (live[i] == top) {
            live[i] = live.back();
            live.pop_back();
            break;
          }
        }
      } else {
        const std::int32_t handle = live[std::uniform_int_distribution<std::size_t>(0, live.size() - 1)(rng)];
        const float priority = static_cast<float>(priorityLevel(rng)) * 0.5f;
        heap.UpdatePriority(handle, priority);
        reference.UpdatePriority(handle, priority);
      }
      ExpectSame(heap, reference, step);
    }
  }
} // namespace

TEST(
  AStarOpenHeap,
  MatchesBinarySwapHeapWithManyTies
)
{
  for (unsigned seed = 1; seed <= 40; ++seed) {
    RunSeeded(seed, 4, 3000);
  }
}

TEST(
  AStarOpenHeap,
  MatchesBinarySwapHeapWithFewTies
)
{
  for (unsigned seed = 100; seed <= 120; ++seed) {
    RunSeeded(seed, 1000, 3000);
  }
}

TEST(
  AStarOpenHeap,
  MatchesBinarySwapHeapDrainedToEmpty
)
{
  // Long runs that empty the heap now and then exercise the single-entry pop and handle reuse.
  for (unsigned seed = 200; seed <= 210; ++seed) {
    std::mt19937 rng(seed);
    std::vector<Node> nodes(4000);
    Heap heap;
    ReferenceHeap reference;
    std::size_t nextNode = 0;
    for (int round = 0; round < 50; ++round) {
      const int pushes = std::uniform_int_distribution<int>(1, 60)(rng);
      for (int i = 0; i < pushes && nextNode < nodes.size(); ++i) {
        const float priority = static_cast<float>(std::uniform_int_distribution<int>(0, 3)(rng));
        ASSERT_EQ(heap.Push(priority, &nodes[nextNode]), reference.Push(priority, &nodes[nextNode]));
        ++nextNode;
        ExpectSame(heap, reference, round);
      }
      while (!reference.entries.empty()) {
        ASSERT_EQ(heap.top(), reference.entries[0].node);
        (void)heap.Pop();
        reference.Pop();
        ExpectSame(heap, reference, round);
      }
    }
  }
}

TEST(
  AStarOpenHeap,
  SwitchedOffRunsTheSwapHeap
)
{
  scfa::gAStarFastSearch = false;
  for (unsigned seed = 300; seed <= 310; ++seed) {
    RunSeeded(seed, 4, 3000);
  }
  scfa::gAStarFastSearch = true;
}

TEST(
  AStarOpenHeap,
  SwitchFlippedBetweenOperationsKeepsTheBinarysSlots
)
{
  // Each operation leaves the same slots and handles either way.
  for (unsigned seed = 400; seed <= 420; ++seed) {
    RunSeeded(seed, 4, 3000, true);
  }
  scfa::gAStarFastSearch = true;
}

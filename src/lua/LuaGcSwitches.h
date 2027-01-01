// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>

/**
 * Added in our engine implementation: the switches of the shipped collector's mark and sweep.
 */
namespace moho
{
  /**
   * Added in our engine implementation (`lua_GcPrefetch`): the shipped collector's table
   * traversal and sweep ask for the objects a few slots ahead before they reach them. The same
   * marks, frees and order.
   */
  extern bool lua_GcPrefetch;

  /**
   * Added in our engine implementation (`lua_GcSweepShadow`): a serial sweep of the main
   * object list keeps the addresses of the objects that survive it, in list order, and the
   * next serial sweep asks for the object 16 places ahead from that copy instead of only the
   * next one. The walk still follows the list's own links, so the frees and their order are
   * the same.
   */
  extern bool lua_GcSweepShadow;

  /**
   * Added in our engine implementation (`lua_GcSweepLanes`, 64-bit): the parallel sweep's classification
   * (`lua_ParallelSweep`, and the userdata separation of `lua_ParallelMark`) walks N list chunks per job
   * in turn, one object of each, so the cache misses of the chunks overlap instead of following one chain
   * (0: one at a time; N: N, at most 32; -1: the chunks shared evenly over the pool's threads). Every
   * chunk is still walked in list order into its own records: the same frees in the same order.
   */
  extern int lua_GcSweepLanes;

  /**
   * Added in our engine implementation (`lua_GcSweepLanesPrefetch`, with lua_GcSweepLanes): a lane
   * also asks for its next object as it steps to it.
   */
  extern bool lua_GcSweepLanesPrefetch;

  /**
   * Added in our engine implementation (`lua_GcRootPrefetch`): the walk over the root LuaState's
   * LuaObjects (serial and parallel mark) asks for the object held 6 nodes ahead along the list; the
   * walk itself follows the list, so it marks the same in the same order.
   */
  extern bool lua_GcRootPrefetch;

  /**
   * Added in our engine implementation (`lua_GcMarkBatch`): a parallel mark participant takes up
   * to N gray objects off its stack at once and asks for their slot arrays together before
   * traversing them (0/1: one at a time). The parallel mark's order is free already; the marked
   * set is the same.
   */
  extern int lua_GcMarkBatch;

  /**
   * Added in our engine implementation (`lua_GcReplayKernel`, with lua_GcCleanLists, x64): the serial
   * mark's replay of a table's recorded edges tests and sets the marks inline with the bitmap in
   * locals instead of a call per edge; the same marks and gray pushes in the same order.
   */
  extern bool lua_GcReplayKernel;

  /**
   * Added in our engine implementation (`lua_GcUpdate`, 64-bit, with sim workers or `lua_GcUpdateAlone`): a sim
   * collection brings the last collection's marks up to date instead of marking the heap again (LuaGcUpdate.inl). The
   * same objects kept and freed in the same order.
   */
  extern bool lua_GcUpdate;
  /**
   * Added in our engine implementation (`lua_GcUpdateAlone`): `lua_GcUpdate` also without sim workers.
   */
  extern bool lua_GcUpdateAlone;
  /**
   * Added in our engine implementation (`lua_GcSetFinalizers`, with `lua_GcUpdate`): when all the userdata that a
   * collection finalizes are sets of unit types, the collection's threads run their finalizers together. The same
   * blocks freed, and those with a number of `SimBlockLane` in the same order.
   */
  extern bool lua_GcSetFinalizers;
  /**
   * For tests: how many finalizers ran that way.
   */
  extern std::atomic<std::size_t> gLuaGcSetsFinalized;
  /**
   * Added in our engine implementation (`lua_GcSweepAfter`, with `lua_GcUpdate`): a sim collection leaves the dead
   * tables, functions and upvalues to a thread of its own, and their memory goes back at the end of the so many-th
   * step after it (0: in the collection). The same objects freed; new ones may get other addresses.
   */
  extern int lua_GcSweepAfter;
  /**
   * Added in our engine implementation (`lua_GcMarkAtLoad`, with `lua_GcUpdate`): the load of a sim ends with a mark
   * that changes nothing in the heap, so that the first two collections after it only bring the marks up to date.
   */
  extern bool lua_GcMarkAtLoad;
  /**
   * Added in our engine implementation (`lua_GcBetweenYields`, Linux and Android): the thread between two collections
   * doesn't take the processor from the sim's thread that wakes it, but waits for its turn. The same work done.
   */
  extern bool lua_GcBetweenYields;
  /**
   * For tests: how many sweeps were finished after their collection.
   */
  extern std::atomic<std::size_t> gLuaGcSweepsAfter;
  /**
   * For tests: the next one runs out of memory, before it has freed anything (1) or after (2).
   */
  extern std::atomic<int> gLuaGcSweepAfterFails;
  /**
   * For tests: how many 256 KB pieces its edge lists may take; past it a collection marks the shipped way.
   */
  extern unsigned int gLuaGcUpdateListSegments;
  /**
   * What its tables and lists may take together on a computer with `memory` bytes (0: unknown): half on an 8 GB phone.
   */
  [[nodiscard]] constexpr std::size_t LuaGcUpdateMaxBytes(
    const std::uint64_t memory
  ) noexcept
  {
    constexpr std::uint64_t kMost = std::uint64_t{512} << 20;
    return static_cast<std::size_t>(memory == 0u || memory / 32u > kMost ? kMost : memory / 32u);
  }
  /**
   * For tests: that many bytes instead; 0: by this computer's memory.
   */
  extern std::atomic<std::size_t> gLuaGcUpdateBytes;
  /**
   * For tests: microseconds its thread between two collections loses before every piece of its work.
   */
  extern std::atomic<int> gLuaGcUpdateHoldUs;
  extern std::atomic<int> gLuaGcUpdateHoldGiveBackUs; // the same within each piece that gives memory back
  /**
   * For tests: that thread's tidying runs out of memory at the so many-th list it moves; 0: only when it really does.
   */
  extern std::atomic<int> gLuaGcUpdateTidyFails;
  /**
   * `lua_GcUpdate` since the start, in every heap: its collections, those that marked everything, those it left to the
   * shipped mark because something failed, rounds it ended early to get the threads that had left back to work.
   */
  struct SLuaGcUpdateStats
  {
    long collections = 0;
    long fullMarks = 0;
    long failures = 0;
    long spreads = 0;
    long rereads = 0;        // lists whose new objects came from the links, as the log did not have them all
    long checked = 0;        // lua_GcCheck: collections whose kept data were compared with the heap
    long unchecked = 0;      // and those that had given theirs up by then
    std::size_t memory = 0;  // bytes of its tables and lists now
    std::size_t scratch = 0; // bytes that only the size of a collection asks for: vectors, room for freed addresses
    std::size_t room = 0;    // of these, the room: blocks of 2 MB
    long giveBacks = 0;      // times that a large collection's share of them went back
    std::int64_t byKeys = 0; // collections that looked for the keys they know in the table of array lengths
    std::int64_t alone = 0;  // collections without workers
    std::int64_t lost = 0;   // objects that lost their mark for a while, as their parent let go of them
  };
  [[nodiscard]] SLuaGcUpdateStats LuaGcUpdateGetStats() noexcept;

  /**
   * Added in our engine implementation, debugging aid (`lua_GcCheck`, default off): every sim
   * collection is compared with a separate reference walk of the heap, object by object
   * (LuaGcReference.inl).
   */
  extern bool lua_GcCheck;

  /**
   * Added in our engine implementation (`lua_GcSideMarks`, x64): a serial sim collection keeps
   * its marks in a bitmap beside the heap rather than in the objects (LuaGcSideMarks.inl). The
   * same marks and frees.
   */
  extern bool lua_GcSideMarks;

  /**
   * Added in our engine implementation (`lua_GcCleanLists`, with `lua_GcSideMarks`): a table
   * not written since its last traversal is traversed from a list of what that traversal did
   * (LuaGcSideMarks.inl). `lua_GcCleanListsCheck` compares every list with the table's slots.
   */
  extern bool lua_GcCleanLists;
  extern bool lua_GcCleanListsCheck;
  /**
   * With lua_GcCleanLists: a replay asks ahead for the header of each child it will gray.
   */
  extern bool lua_GcCleanListsPrefetch;
  /**
   * With lua_GcCleanLists: a replay asks ahead for each child's mark bit (prefetches only).
   */
  extern bool lua_GcReplayLookAhead;

  /**
   * Added in our engine implementation (`lua_GcSweepSkipLive`, with lua_GcSideMarks and
   * lua_GcSweepShadow): the sweep of the main object list never reads a survivor the bitmap marks
   * (LuaObjectPlusRefs.inl).
   */
  extern bool lua_GcSweepSkipLive;

  /**
   * Added in our engine implementation (`lua_GcLeafSkip`, with lua_GcCleanLists): a replay marks
   * a clean child table with nothing to traverse without graying or reading it
   * (LuaGcSideMarks.inl).
   */
  extern bool lua_GcLeafSkip;

  /**
   * Added in our engine implementation (`lua_GcGrayPrefetch`, with lua_GcSideMarks): popping a
   * table from the gray stack asks for the header of the object below it.
   */
  extern bool lua_GcGrayPrefetch;
} // namespace moho

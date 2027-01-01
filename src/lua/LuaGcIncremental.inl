// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Part of LuaObject.cpp, included there: the incremental collector a state can be created with (LuaGcIncremental.h).
//
// Ported from Lua 5.1.5's lgc.c (the collector: colours, gray lists, atomic phase, sweep, finalizers, barriers) and
// the parts of lfunc.c (luaF_close, luaF_findupval) and lstring.c (luaS_newlstr's revival) it needs, onto this tree's
// Lua 5.0.1 objects: separate userdata and thread lists, finalizers that are the payload's destructor, the LuaPlus
// root list, and the shipped collector's removed-key and weak-table rules.
//
// Lua 5.1.5 is under this licence:
//
// Copyright (C) 1994-2012 Lua.org, PUC-Rio.
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in
// all copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
// THE SOFTWARE.

namespace lua::igc
{
  namespace
  {
    /**
     * Lua 5.1's pacing (lgc.c, luaconf.h). Work is counted in its units: bytes traversed, kSweepCost per object swept,
     * kFinalizeCost per finalizer. Sizes are the x86 ones `nblocks` counts (LuaMemAccounting.h).
     */
    constexpr lu_mem kStepSize = 1024u;    // GCSTEPSIZE: allocation between two allocation steps
    constexpr lu_mem kStepMul = 200u;      // LUAI_GCMUL: an allocation step does this % of kStepSize in work
    constexpr lu_mem kPause = 200u;        // LUAI_GCPAUSE: the next cycle starts at this % of the live heap
    constexpr lu_mem kSweepMax = 40u;      // GCSWEEPMAX: objects one sweep step visits
    constexpr lu_mem kSweepCost = 10u;     // GCSWEEPCOST
    constexpr lu_mem kFinalizeCost = 100u; // GCFINALIZECOST
    constexpr int kStringBuckets = 16;     // string-table buckets one sweep step visits (Lua 5.1: 1)

    /**
     * Added in our engine implementation: the periodic request (the UI manager's, every 5 seconds) starts a cycle only
     * once the heap is kRequestGrowth % over what the last cycle left alive, or after kRequestSkips requests in a row
     * were passed over (a minute). A cycle marks the whole live heap whatever it frees, so a UI that makes little
     * garbage is marked less often; the minute still frees what dead userdata hold on the C++ side.
     */
    constexpr lu_mem kRequestGrowth = 25u;
    constexpr unsigned kRequestSkips = 11u;

    /**
     * Added in our engine implementation: the frame pacing. A cycle owes its cycleWork (Lua 5.1's GCSTEPMUL share,
     * twice the heap; a cycle does about half of it) evenly over kFrameCycleSeconds of frames, so it ends in about 8 s
     * at any frame rate, and a request that comes while it runs is dropped. A frame step does what is owed by then
     * less what every step of the cycle has done, at most kMaxFrameWork and kFrameTimeShare of the smoothed frame time
     * (within the step limits); a long frame's debt goes to the frames after it. Past kFrameCycleSeconds the time
     * limit grows by kMaxStepSeconds a second, up to kLateStepSeconds.
     */
    constexpr double kFrameCycleSeconds = 16.0;
    constexpr lu_mem kMinFrameWork = 4u * 1024u; // less than this owed waits for the next frame
    constexpr lu_mem kMaxFrameWork = 1024u * 1024u;
    constexpr double kFrameTimeShare = 0.02;
    constexpr double kMinStepSeconds = 0.0002;
    constexpr double kMaxStepSeconds = 0.0005;
    constexpr double kLateStepSeconds = 0.003;
    constexpr double kSmoothedFrameLimit = 0.1;     // a longer frame counts as this long in the smoothed frame time
    constexpr double kRefusedCycleSeconds = 30.0;   // between whole cycles after a refused allocation, in frame time
    constexpr lu_mem kPressureGrowth = 48u << 20u;  // a cycle starts after this much once the range is mostly taken
    constexpr lu_mem kClockCheckWork = 16u * 1024u; // a frame step reads the clock after this much work

    // Added in our engine implementation: a table with more slots than this (array and hash part) is traversed in
    // pieces of this many slots, one piece per single step, so no step waits for a whole big table.
    constexpr int kTablePieceSlots = 2048;
    constexpr lu_mem kForgetPieceWork = 64u * 1024u; // node bytes one ForgetKeys step looks at
    constexpr lu_mem kCheckPieceWork = 32u * 1024u;  // slot bytes one weak-table check step looks at
    constexpr int kUserdataCheckPiece = 256;         // userdata one check step looks at
    constexpr std::size_t kTrailAhead = 24;          // LuaObjects a root walk prefetches ahead from its trail
    constexpr std::size_t kTrailResync = 8;          // trail entries a walk skips to find its place again
    constexpr std::size_t kMarkQueue = 16;           // values reached and not yet looked at (a power of two)
    constexpr int kStringBucketsAhead = 12;          // string-table buckets the sweep prefetches ahead

    constexpr lu_mem kMaxThreshold = 0xFFFFFFFFu; // LuaGcThresholdReached compares 32-bit counts

    constexpr int kTagMethodMode = 2; // __mode's slot in tmname (luaT_eventname)
    constexpr lu_byte kWeakKeys = kTableWeakKeys;
    constexpr lu_byte kWeakValues = kTableWeakValues;
    constexpr lu_byte kShippedMarked = 0x01u;   // the shipped collector's mark bit
    constexpr lu_byte kShippedOpenUpvalue = 1u; // luaF_findupval's mark for an open upvalue on the shipped collector

    /**
     * What a table's traversal found for the atomic phase and the ForgetKeys phase.
     */
    struct TableFindings
    {
      bool clearable = false;   // a weak entry ClearWeakTables may remove
      bool removedKeys = false; // a `t[k] = nil` node with a collectable key
    };

    /**
     * Added in our engine implementation: the big table whose traversal is under way, one piece per step.
     */
    struct TableScan
    {
      Table* table = nullptr;
      const TObject* array = nullptr;
      const Node* node = nullptr;
      int sizeArray = 0;
      int lsizeNode = 0;
      int left = 0; // slots still to traverse, counted down: array slots below sizeArray, nodes above
      bool weakKeys = false;
      bool weakValues = false;
      TableFindings found{};
    };

    /**
     * An unreached userdata with a finalizer, as the check before the atomic phase found it on `rootudata`.
     */
    struct UserdataCandidate
    {
      GCObject** link = nullptr; // the link that pointed at it then
      GCObject* object = nullptr;
    };

    /**
     * A LuaObject a root walk visited and the collectable value it held: what the next walk prefetches.
     */
    struct RootTrailEntry
    {
      const void* node = nullptr;
      const void* value = nullptr;
    };

    /**
     * One state's collector (the fields Lua 5.1 keeps in global_State).
     */
    struct Collector
    {
      global_State* g = nullptr;
      IncrementalGcPhase phase = IncrementalGcPhase::Pause;
      GCObject* gray = nullptr;
      GCObject* grayAgain = nullptr;
      /**
       * Lua 5.1's `weak` list, as a vector: a weak table stays black and a barrier may put it on grayAgain through
       * its gclist. Only the tables with an entry ClearWeakTables may remove are kept.
       */
      std::vector<Table*> weakTables;
      /**
       * Added in our engine implementation: the check before the atomic phase. weakTables[0, weakChecked) were looked
       * at once marking had nothing gray left, and those with an entry that could go are in weakCandidates.
       */
      std::size_t weakChecked = 0;
      std::vector<Table*> weakCandidates;
      /**
       * The same for userdata: `rootudata` from userdataBoundary on was looked at (new ones are linked before it).
       */
      std::vector<UserdataCandidate> userdataCandidates;
      GCObject* userdataBoundary = nullptr;
      GCObject** userdataCheckLink = nullptr; // where the check goes on; null before it began
      bool userdataChecked = false;
      std::vector<RootTrailEntry> rootTrail;     // the last root walk, in list order
      std::vector<RootTrailEntry> rootTrailNext; // the walk under way
      bool rootTrailMarked = false;              // rootTrail is this cycle's first walk: its values are marked
      // Added in our engine implementation (lua_GcPrefetch): values reached but not yet looked at. A value's header
      // is asked for when it is reached and read kMarkQueue values later, so the cache misses of marking overlap.
      // Empty whenever the program runs (FlushMarks).
      std::array<GCObject*, kMarkQueue> markQueue{};
      std::size_t markQueueAt = 0;
      std::size_t markQueued = 0;
      bool queueMarks = false;
      /**
       * Added in our engine implementation: tables whose traversal found `t[k] = nil` nodes with a collectable key.
       * The ForgetKeys phase forgets the keys that died (the shipped collector's ForgetDeadRemovedKeys).
       */
      std::vector<Table*> removedKeyTables;
      std::size_t forgetIndex = 0;
      TableScan scan{};
      int sweepString = 0;
      GCObject** sweepLink = nullptr;
      lu_mem estimate = 0;
      lu_mem debt = 0;
      lu_mem cycleWork = 0;
      lu_mem cycleDone = 0;      // work every step of this cycle has done
      double cycleSeconds = 0.0; // frame time since the cycle began
      double smoothedFrame = 1.0 / 60.0;
      unsigned requestsSkipped = 0; // periodic requests passed over since the last cycle began
      // What the last frame saw of the memory range (LuaArena.h), and the frame time since a refusal ran a cycle.
      std::uint32_t arenaPressure = 0;
      std::uint32_t arenaRefusals = 0;
      double refusedSeconds = kRefusedCycleSeconds;
      bool busy = false;
      IncrementalGcStats stats{};
    };

    /**
     * Added in our engine implementation: which global_State owns which collector, found by address alone.
     */
    constexpr std::size_t kMaxCollectors = 64;
    std::array<std::atomic<const global_State*>, kMaxCollectors> sOwners{};
    std::array<Collector*, kMaxCollectors> sCollectors{};
    std::mutex sRegistryMutex;
    std::atomic<const global_State*> sDisplayed{nullptr};
    std::atomic<int> sUiChoice{-1};
    std::atomic<std::size_t> sLastFound{0}; // the slot Find matched last: every step looks a state up

    [[nodiscard]] Collector* Find(
      const global_State* const g
    ) noexcept
    {
      if (g == nullptr) {
        return nullptr;
      }
      const std::size_t hint = sLastFound.load(std::memory_order_relaxed);
      if (sOwners[hint].load(std::memory_order_acquire) == g) {
        return sCollectors[hint];
      }
      for (std::size_t index = 0; index < kMaxCollectors; ++index) {
        if (sOwners[index].load(std::memory_order_acquire) == g) {
          sLastFound.store(index, std::memory_order_relaxed);
          return sCollectors[index];
        }
      }
      return nullptr;
    }

    /**
     * Runs on scope exit: a step that threw (a finalizer) leaves the collector usable.
     */
    struct BusyScope
    {
      explicit BusyScope(
        Collector& collector
      ) noexcept
        : mCollector(collector)
      {
        mCollector.busy = true;
      }
      ~BusyScope()
      {
        mCollector.busy = false;
      }
      BusyScope(const BusyScope&) = delete;
      BusyScope& operator=(const BusyScope&) = delete;

    private:
      Collector& mCollector;
    };

    /**
     * Lua 5.1's colour macros (lgc.h, lgc.c).
     */
    [[nodiscard]] bool IsWhite(
      const GCObject* const object
    ) noexcept
    {
      return (object->gch.marked & kWhiteBits) != 0u;
    }

    [[nodiscard]] bool IsGray(
      const GCObject* const object
    ) noexcept
    {
      return (object->gch.marked & kColourBits) == 0u;
    }

    [[nodiscard]] bool IsBlack(
      const GCObject* const object
    ) noexcept
    {
      return (object->gch.marked & kBlack) != 0u;
    }

    void WhiteToGray(
      GCObject* const object
    ) noexcept
    {
      object->gch.marked = static_cast<lu_byte>(object->gch.marked & ~kWhiteBits);
    }

    void GrayToBlack(
      GCObject* const object
    ) noexcept
    {
      object->gch.marked = static_cast<lu_byte>(object->gch.marked | kBlack);
    }

    void BlackToGray(
      GCObject* const object
    ) noexcept
    {
      object->gch.marked = static_cast<lu_byte>(object->gch.marked & ~kBlack);
    }

    void MakeWhite(
      const global_State* const g,
      GCObject* const object
    ) noexcept
    {
      object->gch.marked = static_cast<lu_byte>((object->gch.marked & ~kColourBits) | CurrentWhite(g));
    }

    [[nodiscard]] GCObject* GrayNext(
      GCObject* const object
    ) noexcept
    {
      switch (object->gch.tt) {
      case LUA_TTABLE:
        return object->h.gclist;
      case LUA_CFUNCTION:
        return object->cl.c.gclist;
      case LUA_TFUNCTION:
        return object->cl.l.gclist;
      case LUA_TTHREAD:
        return object->th.gclist;
      case LUA_TPROTO:
        return object->p.gclist;
      default:
        return nullptr;
      }
    }

    void SetGrayNext(
      GCObject* const object,
      GCObject* const next
    ) noexcept
    {
      switch (object->gch.tt) {
      case LUA_TTABLE:
        object->h.gclist = next;
        break;
      case LUA_CFUNCTION:
        object->cl.c.gclist = next;
        break;
      case LUA_TFUNCTION:
        object->cl.l.gclist = next;
        break;
      case LUA_TTHREAD:
        object->th.gclist = next;
        break;
      case LUA_TPROTO:
        object->p.gclist = next;
        break;
      default:
        break;
      }
    }

    void ReallyMark(Collector& c, GCObject* object);

    /**
     * Lua 5.1's `markobject`, through the mark queue: `object` is looked at kMarkQueue reached values later.
     */
    void MarkObject(
      Collector& c,
      GCObject* const object
    )
    {
      if (object == nullptr) {
        return;
      }
      if (!c.queueMarks) {
        if (IsWhite(object)) {
          ReallyMark(c, object);
        }
        return;
      }
      __builtin_prefetch(object);
      GCObject*& slot = c.markQueue[c.markQueueAt];
      c.markQueueAt = (c.markQueueAt + 1u) & (kMarkQueue - 1u);
      GCObject* const due = slot;
      slot = object;
      if (due == nullptr) {
        ++c.markQueued;
      } else if (IsWhite(due)) {
        ReallyMark(c, due); // may reach more: the slot is already taken over
      }
    }

    /**
     * Lua 5.1's `markvalue`.
     */
    void MarkValue(
      Collector& c,
      const TObject& value
    )
    {
      if (value.tt >= LUA_TSTRING) {
        MarkObject(c, static_cast<GCObject*>(value.value.p));
      }
    }

    /**
     * Looks at every value still in the mark queue, and at what those reach. Marking is complete only after this.
     */
    void FlushMarks(
      Collector& c
    )
    {
      while (c.markQueued != 0u) {
        for (GCObject*& slot : c.markQueue) {
          if (GCObject* const due = slot; due != nullptr) {
            slot = nullptr;
            --c.markQueued;
            if (IsWhite(due)) {
              ReallyMark(c, due);
            }
          }
        }
      }
    }

    /**
     * Lua 5.1's `reallymarkobject`. A userdata has nothing to traverse but its metatable; an open upvalue stays gray.
     */
    void ReallyMark(
      Collector& c,
      GCObject* const object
    )
    {
      WhiteToGray(object);
      switch (object->gch.tt) {
      case LUA_TSTRING:
        return;
      case LUA_TUSERDATA:
        GrayToBlack(object);
        MarkObject(c, valtogco(object->u.metatable));
        return;
      case LUA_TUPVALUE: {
        UpVal* const upvalue = &object->uv;
        MarkValue(c, *upvalue->v);
        if (upvalue->v == &upvalue->value) {
          GrayToBlack(object);
        }
        return;
      }
      case LUA_CFUNCTION:
      case LUA_TFUNCTION:
      case LUA_TTABLE:
      case LUA_TTHREAD:
      case LUA_TPROTO:
        SetGrayNext(object, c.gray);
        c.gray = object;
        return;
      default:
        return;
      }
    }

    /**
     * The default metatables: one shared by everything without its own, one per type tag.
     */
    void MarkGlobalMetatables(
      Collector& c
    )
    {
      MarkValue(c, c.g->_defaultmeta);
      for (const TObject& slot : c.g->_defaultmetatypes) {
        MarkValue(c, slot);
      }
    }

    constexpr std::size_t kNotInTrail = ~std::size_t{0};

    /**
     * Added in our engine implementation: finds `node` in the trail at `at` or a little after it (LuaObjects are
     * destroyed between walks; new ones are linked at the head and are not in it), moves `at` past it and prefetches
     * what the trail holds kTrailAhead entries on. Returns its place, or kNotInTrail. A walk that lost its place looks
     * further ahead for it at its 1st, 2nd, 4th... miss.
     */
    [[nodiscard]] std::size_t FollowTrail(
      const std::vector<RootTrailEntry>& trail,
      std::size_t& at,
      const void* const node,
      std::size_t& misses
    ) noexcept
    {
      constexpr std::size_t kFarResync = 1024;
      const std::size_t size = trail.size();
      const std::size_t nearEnd = std::min(size, at + kTrailResync);
      std::size_t found = at;
      while (found < nearEnd && trail[found].node != node) {
        ++found;
      }
      if (found >= nearEnd) {
        found = kNotInTrail;
        if (++misses; (misses & (misses - 1u)) == 0u) {
          const std::size_t farEnd = std::min(size, at + kFarResync);
          for (found = nearEnd; found < farEnd && trail[found].node != node; ++found) {}
          if (found >= farEnd) {
            found = kNotInTrail;
          }
        }
      }
      if (found != kNotInTrail) {
        at = found + 1u;
        misses = 0u;
      }
      if (at + kTrailAhead < size) {
        __builtin_prefetch(trail[at + kTrailAhead].node);
      }
      return found;
    }

    /**
     * What `LuaPlusGCFunction` marks for the shipped collector: every value a LuaObject of the root state holds.
     * `again` is the atomic phase's walk, for what C++ assigned since the cycle's first walk.
     */
    void MarkLuaPlusRoots(
      Collector& c,
      const bool again
    )
    {
      if (c.g->userGCFunction != &LuaPlusGCFunction || c.g->mainthread == nullptr) {
        return;
      }
      LuaPlus::LuaState* const root = c.g->mainthread->stateUserData;
      if (root == nullptr || root != root->m_rootState) {
        return;
      }
      const void* const tail = &root->m_tailObject;
      // Added in our engine implementation (lua_GcPrefetch). The list is walked through its links, which nothing can
      // ask for ahead, so each walk leaves a trail: the LuaObjects it met, in order, and the value each held. Most are
      // met again by the next walk, which prefetches them from the trail. And the atomic phase's walk passes over a
      // LuaObject that still holds the value the cycle's first walk marked for it: marking never takes a mark back.
      // An address in the trail is never read through (its LuaObject may be gone), only prefetched and compared.
      const bool useTrail = c.queueMarks;
      const bool marked = again && c.rootTrailMarked;
      const std::vector<RootTrailEntry>& trail = c.rootTrail;
      std::vector<RootTrailEntry>& walked = c.rootTrailNext;
      walked.clear();
      std::size_t at = 0;
      std::size_t misses = 0;
      for (LuaPlus::LuaObject* node = root->m_headObject.m_next;
           node != nullptr && static_cast<const void*>(node) != tail;
           node = node->m_next) {
        const TObject& value = node->m_object;
        GCObject* const held = value.tt >= LUA_TSTRING ? static_cast<GCObject*>(value.value.p) : nullptr;
        if (useTrail) {
          const std::size_t found = FollowTrail(trail, at, node, misses);
          walked.push_back({node, held});
          if (marked && found != kNotInTrail && trail[found].value == held) {
            continue;
          }
        }
        MarkObject(c, held);
      }
      c.rootTrail.swap(walked);
      c.rootTrailMarked = useTrail && !again;
    }

    [[nodiscard]] lu_mem TableSize(
      const Table* const h
    ) noexcept
    {
      return kLuaX86Size<Table> + kLuaX86Size<TObject> * static_cast<lu_mem>(h->sizearray) +
        kLuaX86Size<Node> * (lu_mem{1u} << h->lsizenode);
    }

    /**
     * One side (key or value) of a table entry: a strong side is marked. A weak side's string is marked as well, as
     * strings are never cleared from weak tables (Lua 5.1's `iscleared`); another collectable one may be cleared.
     */
    void MarkSide(
      Collector& c,
      const TObject& value,
      const bool weak,
      TableFindings& found
    )
    {
      if (!weak) {
        MarkValue(c, value);
      } else if (value.tt == LUA_TSTRING) {
        MarkObject(c, static_cast<GCObject*>(value.value.p));
      } else if (value.tt > LUA_TSTRING) {
        found.clearable = true;
      }
    }

    /**
     * Lua 5.1's `traversetable` loops over slots [first, last) of `h`: array slots, then nodes (index - sizearray).
     */
    void ScanTableSlots(
      Collector& c,
      Table* const h,
      const int first,
      const int last,
      const bool weakKeys,
      const bool weakValues,
      TableFindings& found
    )
    {
      const int sizeArray = h->sizearray;
      const int arrayFirst = std::min(first, sizeArray);
      for (int index = std::min(last, sizeArray); index > arrayFirst; --index) {
        MarkSide(c, h->array[index - 1], weakValues, found);
      }
      const int nodeFirst = std::max(first, sizeArray) - sizeArray;
      for (int index = std::max(last, sizeArray) - sizeArray; index > nodeFirst; --index) {
        const Node& node = h->node[index - 1];
        if (node.i_val.tt == LUA_TNIL) {
          found.removedKeys = found.removedKeys || node.KeyTag() >= LUA_TSTRING;
          continue;
        }
        MarkSide(c, node.Key(), weakKeys, found);
        MarkSide(c, node.i_val, weakValues, found);
        // ClearWeakTables also removes an entry whose value is a userdata separated for its finalizer.
        found.clearable = found.clearable || (weakKeys && node.i_val.tt == LUA_TUSERDATA);
      }
    }

    void FinishTable(
      Collector& c,
      Table* const h,
      const TableFindings& found
    )
    {
      if (found.clearable) {
        c.weakTables.push_back(h);
      }
      if (found.removedKeys) {
        c.removedKeyTables.push_back(h);
      }
    }

    /**
     * Lua 5.1's `traversetable`, except that a weak table stays black (see Atomic) and a big one outside the atomic
     * phase is traversed in pieces (ContinueTableScan). Returns the work done.
     */
    lu_mem TraverseTable(
      Collector& c,
      Table* const h,
      const bool whole
    )
    {
      const int slots = h->sizearray + (1 << h->lsizenode);
      bool weakKeys = false;
      bool weakValues = false;
      Table* const metatable = h->metatable;
      MarkObject(c, valtogco(metatable));
      if (metatable != nullptr && (metatable->flags & (1 << kTagMethodMode)) == 0) {
        const TObject* const mode = luaT_gettm(metatable, kTagMethodMode, c.g->tmname[kTagMethodMode]);
        if (mode != nullptr && mode->tt == LUA_TSTRING) {
          const char* const modeText = static_cast<TString*>(mode->value.p)->str;
          weakKeys = std::strchr(modeText, 'k') != nullptr;
          weakValues = std::strchr(modeText, 'v') != nullptr;
        }
      }
      // The mode of this traversal, which ClearWeakTables goes by: a table no longer weak keeps no weak bit.
      h->marked = static_cast<lu_byte>(h->marked & ~(kWeakKeys | kWeakValues));
      h->marked = static_cast<lu_byte>(h->marked | (weakKeys ? kWeakKeys : 0u) | (weakValues ? kWeakValues : 0u));
      if (whole || slots <= kTablePieceSlots) {
        TableFindings found{};
        ScanTableSlots(c, h, 0, slots, weakKeys, weakValues, found);
        FinishTable(c, h, found);
        return TableSize(h);
      }
      c.scan = TableScan{h, h->array, h->node, h->sizearray, h->lsizenode, slots, weakKeys, weakValues, {}};
      return kLuaX86Size<Table>;
    }

    /**
     * Added in our engine implementation: the next piece of the big table under way; returns the work done.
     */
    lu_mem ContinueTableScan(
      Collector& c
    )
    {
      // The table is black from the start, so a store into it, in a piece done or not, takes the barrier and sends it
      // to grayAgain, where the atomic phase traverses it whole; the scan then stops here. Until then it is the one
      // black object that may hold white ones, and the atomic phase waits for its scan to end (AtomicIsNext).
      TableScan& scan = c.scan;
      Table* const h = scan.table;
      if (!IsBlack(valtogco(h))) {
        scan.table = nullptr; // a store sent it to grayAgain
        ++c.stats.tableScansDropped;
        return kSweepCost;
      }
      if (
        h->array != scan.array || h->node != scan.node || h->sizearray != scan.sizeArray ||
        h->lsizenode != scan.lsizeNode
      ) {
        // Resized with no store seen: traversed whole in the atomic phase rather than trusted.
        BlackToGray(valtogco(h));
        SetGrayNext(valtogco(h), c.grayAgain);
        c.grayAgain = valtogco(h);
        scan.table = nullptr;
        ++c.stats.tableScansDropped;
        return kSweepCost;
      }
      ++c.stats.tablePieces;
      const int first = std::max(0, scan.left - kTablePieceSlots);
      ScanTableSlots(c, h, first, scan.left, scan.weakKeys, scan.weakValues, scan.found);
      const lu_mem arraySlots =
        static_cast<lu_mem>(std::max(0, std::min(scan.left, scan.sizeArray) - std::min(first, scan.sizeArray)));
      const lu_mem nodeSlots = static_cast<lu_mem>(scan.left - first) - arraySlots;
      scan.left = first;
      if (first == 0) {
        FinishTable(c, h, scan.found);
        scan.table = nullptr;
      }
      return kLuaX86Size<TObject> * arraySlots + kLuaX86Size<Node> * nodeSlots;
    }

    /**
     * Lua 5.1's `traverseproto`: every mark is conditional, as a prototype may be half built.
     */
    void TraverseProto(
      Collector& c,
      Proto* const f
    )
    {
      MarkObject(c, valtogco(f->source));
      for (int index = 0; index < f->sizek; ++index) {
        MarkValue(c, f->k[index]);
      }
      for (int index = 0; index < f->sizeupvalues; ++index) {
        MarkObject(c, valtogco(f->upvalues[index]));
      }
      for (int index = 0; index < f->sizep; ++index) {
        MarkObject(c, valtogco(f->p[index]));
      }
      for (int index = 0; index < f->sizelocvars; ++index) {
        MarkObject(c, valtogco(f->locvars[index].varname));
      }
    }

    /**
     * Lua 5.1's `traverseclosure`: a C closure's upvalue values; a Lua closure's environment, prototype and upvalues.
     */
    void TraverseClosure(
      Collector& c,
      GCObject* const object
    )
    {
      if (object->gch.tt == LUA_CFUNCTION) {
        CClosure* const closure = &object->cl.c;
        for (int index = 0; index < closure->nupvalues; ++index) {
          MarkValue(c, closure->upvalue[index]);
        }
        return;
      }
      LClosure* const closure = &object->cl.l;
      MarkValue(c, closure->g);
      MarkObject(c, valtogco(closure->p));
      for (int index = 0; index < closure->nupvalues; ++index) {
        MarkObject(c, valtogco(closure->upvals[index]));
      }
    }

    /**
     * Lua 5.1's `traversestack`, with the shipped collector's stack trim (`ShrinkThreadStacksIfSparse`).
     */
    void TraverseThread(
      Collector& c,
      lua_State* const thread
    )
    {
      MarkValue(c, thread->_gt);
      if (thread->stack == nullptr || thread->base_ci == nullptr) {
        return;
      }
      TObject* limit = thread->top;
      for (CallInfo* ci = thread->base_ci; ci <= thread->ci; ++ci) {
        if (limit < ci->top) {
          limit = ci->top;
        }
      }
      TObject* slot = thread->stack;
      for (; slot < thread->top; ++slot) {
        MarkValue(c, *slot);
      }
      for (; slot <= limit; ++slot) {
        slot->tt = LUA_TNIL;
        slot->value.p = nullptr;
      }
      ShrinkThreadStacksIfSparse(limit, thread);
    }

    /**
     * Added in our engine implementation (lua_GcPrefetch): asks for what the traversal of `object` reads first.
     */
    void PrefetchBody(
      const GCObject* const object
    ) noexcept
    {
      switch (object->gch.tt) {
      case LUA_TTABLE:
        __builtin_prefetch(object->h.node + ((1 << object->h.lsizenode) - 1)); // its walk starts at the last node
        __builtin_prefetch(object->h.array + std::max(object->h.sizearray - 1, 0));
        break;
      case LUA_TTHREAD:
        __builtin_prefetch(object->th.stack);
        break;
      case LUA_TPROTO:
        __builtin_prefetch(object->p.k);
        break;
      default:
        break;
      }
    }

    /**
     * Lua 5.1's `propagatemark`: traverses one gray object and returns the work. A thread goes back to gray; a big
     * table is only begun unless `whole`.
     */
    lu_mem PropagateMark(
      Collector& c,
      const bool whole
    )
    {
      GCObject* const object = c.gray;
      GrayToBlack(object);
      c.gray = GrayNext(object);
      if (c.gray != nullptr && c.queueMarks) {
        PrefetchBody(c.gray); // what the next one's traversal reads first, while this one is traversed
      }
      switch (object->gch.tt) {
      case LUA_TTABLE:
        return TraverseTable(c, &object->h, whole);
      case LUA_CFUNCTION:
        TraverseClosure(c, object);
        return sizeCclosure(object->cl.c.nupvalues).accounted;
      case LUA_TFUNCTION:
        TraverseClosure(c, object);
        return sizeLclosure(object->cl.l.nupvalues).accounted;
      case LUA_TTHREAD: {
        lua_State* const thread = &object->th;
        SetGrayNext(object, c.grayAgain);
        c.grayAgain = object;
        BlackToGray(object);
        TraverseThread(c, thread);
        return kLuaX86Size<lua_State> + kLuaX86Size<TObject> * static_cast<lu_mem>(thread->stacksize) +
          kLuaX86Size<CallInfo> * static_cast<lu_mem>(thread->size_ci);
      }
      case LUA_TPROTO: {
        Proto* const f = &object->p;
        TraverseProto(c, f);
        return kLuaX86Size<Proto> + 4u * static_cast<lu_mem>(f->sizecode) + 4u * static_cast<lu_mem>(f->sizep) +
          kLuaX86Size<TObject> * static_cast<lu_mem>(f->sizek) + 4u * static_cast<lu_mem>(f->sizelineinfo) +
          kLuaX86Size<LocVar> * static_cast<lu_mem>(f->sizelocvars) + 4u * static_cast<lu_mem>(f->sizeupvalues);
      }
      default:
        return 0u;
      }
    }

    lu_mem PropagateAll(
      Collector& c
    )
    {
      lu_mem work = 0u;
      for (;;) {
        if (c.gray == nullptr) {
          FlushMarks(c);
          if (c.gray == nullptr) {
            return work;
          }
        }
        work += PropagateMark(c, true);
      }
    }

    /**
     * Lua 5.1's `remarkupvals`: an open upvalue a closure reached keeps its value, even when its thread was not.
     * `droppedOnly`: every thread that lives is marked by now, and its stack with it.
     */
    void RemarkUpvalues(
      Collector& c,
      const bool droppedOnly = false
    )
    {
      const auto remark = [&c](lua_State* const thread) {
        for (GCObject* object = thread->openupval; object != nullptr; object = object->gch.next) {
          if (IsGray(object)) {
            MarkValue(c, *object->uv.v);
          }
        }
      };
      remark(c.g->mainthread);
      for (GCObject* object = c.g->rootgc1; object != nullptr; object = object->gch.next) {
        if (object->gch.tt == LUA_TTHREAD && (!droppedOnly || IsWhite(object))) {
          remark(&object->th);
        }
      }
    }

    /**
     * `PropagateAll`, and again for the upvalues of dropped threads until nothing new comes of them: functions reached
     * late, and chains of such threads. Lua 5.1 asks only once.
     */
    lu_mem PropagateAllAndRemark(
      Collector& c
    )
    {
      lu_mem work = PropagateAll(c);
      for (;;) {
        RemarkUpvalues(c, true);
        const lu_mem more = PropagateAll(c);
        if (more == 0u) {
          return work;
        }
        work += more;
      }
    }

    /**
     * An unreached userdata whose payload's destructor has not run.
     */
    [[nodiscard]] bool WantsFinalizer(
      const GCObject* const object
    ) noexcept
    {
      return IsWhite(object) && (object->gch.marked & kFinalizerPending) != 0u;
    }

    /**
     * Lua 5.1's `luaC_separateudata`: an unreached userdata whose payload has a destructor moves to `tmudata`, after
     * those already waiting (the shipped collector's order), and counts as finalized from here on.
     */
    lu_mem SeparateUserdata(
      Collector& c
    )
    {
      global_State* const g = c.g;
      GCObject* collected = nullptr;
      GCObject** lastCollected = &collected;
      lu_mem deadmem = 0u;
      const bool prefetch = moho::lua_GcPrefetch;
      const auto take = [&deadmem, &lastCollected](GCObject** const link, GCObject* const current) {
        deadmem += sizeudata(current->u.type).accounted;
        current->gch.marked = static_cast<lu_byte>((current->gch.marked & ~kFinalizerPending) | kFinalized);
        *link = current->gch.next;
        current->gch.next = nullptr;
        *lastCollected = current;
        lastCollected = &current->gch.next;
      };
      // Takes what is wanted from `link` up to `stop` (or the end) and returns the link that points there.
      std::uint64_t looked = 0;
      const auto walk = [&take, &looked, prefetch](GCObject** link, const GCObject* const stop) {
        for (GCObject* current = *link; current != nullptr && current != stop; current = *link) {
          ++looked;
          if (prefetch && current->gch.next != nullptr) {
            __builtin_prefetch(current->gch.next);
          }
          if (WantsFinalizer(current)) {
            take(link, current);
          } else {
            link = &current->gch.next;
          }
        }
        return link;
      };

      // Added in our engine implementation: after UserdataCheckStep only two kinds can be wanted: a userdata made
      // since the check began (linked before its first one) and a candidate it found, as marking never takes a mark
      // back. A list that is not as the check left it is walked whole, as Lua 5.1 does.
      bool whole = !c.userdataChecked;
      if (!whole) {
        GCObject** const boundaryLink = walk(&g->rootudata, c.userdataBoundary);
        whole = *boundaryLink != c.userdataBoundary;
        // The candidates in list order. One taken hands its link to the candidate that came right after it; the
        // first userdata of the check was found through `rootudata` itself.
        GCObject** movedFrom = &g->rootudata;
        GCObject** movedTo = boundaryLink;
        const std::size_t count = whole ? 0u : c.userdataCandidates.size();
        for (std::size_t index = 0; index < count; ++index) {
          if (prefetch && index + 4u < count) {
            __builtin_prefetch(c.userdataCandidates[index + 4u].object);
          }
          const UserdataCandidate& candidate = c.userdataCandidates[index];
          GCObject** const link = candidate.link == movedFrom ? movedTo : candidate.link;
          if (*link != candidate.object) {
            whole = true;
            break;
          }
          movedFrom = nullptr;
          ++looked;
          if (WantsFinalizer(candidate.object)) {
            movedFrom = &candidate.object->gch.next;
            movedTo = link;
            take(link, candidate.object);
          }
        }
      }
      if (whole) {
        (void)walk(&g->rootudata, nullptr);
        ++c.stats.userdataWalks;
      }
      c.stats.userdataLooked = looked;
      *lastCollected = g->tmudata;
      g->tmudata = collected;
      return deadmem;
    }

    /**
     * Added in our engine implementation: a piece of the userdata check before the atomic phase; returns the work.
     */
    lu_mem UserdataCheckStep(
      Collector& c
    )
    {
      if (c.userdataCheckLink == nullptr) {
        c.userdataBoundary = c.g->rootudata;
        c.userdataCheckLink = &c.g->rootudata;
      }
      const bool prefetch = moho::lua_GcPrefetch;
      GCObject** link = c.userdataCheckLink;
      int left = kUserdataCheckPiece;
      for (GCObject* current = *link; current != nullptr && left != 0; current = *link, --left) {
        if (prefetch && current->gch.next != nullptr) {
          __builtin_prefetch(current->gch.next);
        }
        if (WantsFinalizer(current)) {
          c.userdataCandidates.push_back({link, current});
        }
        link = &current->gch.next;
      }
      c.userdataCheckLink = link;
      c.userdataChecked = *link == nullptr;
      return kSweepCost * static_cast<lu_mem>(kUserdataCheckPiece - left + 1);
    }

    /**
     * Lua 5.1's `marktmu`: what a finalizer will see stays alive.
     */
    void MarkPendingFinalizers(
      Collector& c
    )
    {
      for (GCObject* object = c.g->tmudata; object != nullptr; object = object->gch.next) {
        MakeWhite(c.g, object); // may be marked, if left from an earlier cycle
        ReallyMark(c, object);
      }
    }

    /**
     * Lua 5.1's `iscleared`: whether a weak entry goes. Strings stay (the traversal marked them, MarkSide); a userdata
     * separated for its finalizer leaves weak values but stays as a key.
     */
    [[nodiscard]] bool IsCleared(
      const TObject& value,
      const bool isKey
    )
    {
      if (value.tt <= LUA_TSTRING || value.value.p == nullptr) {
        return false;
      }
      const GCObject* const object = static_cast<const GCObject*>(value.value.p);
      return IsWhite(object) || (value.tt == LUA_TUSERDATA && !isKey && (object->gch.marked & kFinalized) != 0u);
    }

    /**
     * Lua 5.1's `cleartable` for one weak table, with the shipped collector's dead key (LUA_TNONE) for a removed
     * entry. With `clear` off nothing is changed: true says the table holds an entry that would go.
     */
    bool ClearWeakTable(
      Table* const h,
      const bool clear
    )
    {
      if ((h->marked & (kWeakKeys | kWeakValues)) == 0u) {
        return false; // traversed again in the atomic phase, and no longer weak
      }
      bool any = false;
      if ((h->marked & kWeakValues) != 0u) {
        for (int index = h->sizearray; index != 0; --index) {
          TObject& slot = h->array[index - 1];
          if (IsCleared(slot, false)) {
            if (!clear) {
              return true;
            }
            any = true;
            slot.tt = LUA_TNIL;
          }
        }
      }
      for (int index = 1 << h->lsizenode; index != 0; --index) {
        Node& node = h->node[index - 1];
        if (node.i_val.tt != LUA_TNIL && (IsCleared(node.Key(), true) || IsCleared(node.i_val, false))) {
          if (!clear) {
            return true;
          }
          any = true;
          node.i_val.tt = LUA_TNIL;
          if (node.KeyTag() >= LUA_TSTRING) {
            node.SetKeyTag(LUA_TNONE);
          }
        }
      }
      return any;
    }

    /**
     * The listed weak tables from `first` on. A table listed twice is cleared twice, to the same result.
     */
    void ClearWeakTables(
      const std::vector<Table*>& tables,
      const std::size_t first
    )
    {
      const bool prefetch = moho::lua_GcPrefetch;
      const std::size_t count = tables.size();
      for (std::size_t index = first; index < count; ++index) {
        if (prefetch && index + 2u < count) {
          __builtin_prefetch(tables[index + 2u]);
        }
        (void)ClearWeakTable(tables[index], true);
      }
    }

    /**
     * Added in our engine implementation: a piece of the weak-table check before the atomic phase; returns the work.
     * A listed table with no entry that would go now has none in the atomic phase either, unless it is stored into,
     * and then its barrier has it traversed and listed again: marking never takes a mark back.
     */
    lu_mem WeakCheckStep(
      Collector& c
    )
    {
      const bool prefetch = moho::lua_GcPrefetch;
      lu_mem work = kSweepCost;
      while (c.weakChecked < c.weakTables.size() && work < kCheckPieceWork) {
        if (prefetch && c.weakChecked + 2u < c.weakTables.size()) {
          __builtin_prefetch(c.weakTables[c.weakChecked + 2u]);
        }
        Table* const h = c.weakTables[c.weakChecked++];
        if (ClearWeakTable(h, false)) {
          c.weakCandidates.push_back(h);
        }
        work += TableSize(h);
      }
      return work;
    }

    /**
     * Added in our engine implementation, the shipped collector's `ForgetDeadRemovedKeys`: a `t[k] = nil` node whose
     * key died is no longer found by that key, as a new object at the same address must not match it.
     */
    void ForgetDeadRemovedKeys(
      const global_State* const g,
      Table* const h
    )
    {
      for (int index = 1 << h->lsizenode; index != 0; --index) {
        Node& node = h->node[index - 1];
        if (node.i_val.tt != LUA_TNIL || node.KeyTag() < LUA_TSTRING) {
          continue;
        }
        const GCObject* const key = static_cast<const GCObject*>(node.KeyValue().p);
        if (key != nullptr && IsDead(g, key) && (key->gch.marked & kFixed) == 0u) {
          node.SetKeyTag(LUA_TNONE);
        }
      }
    }

    /**
     * Changed in our engine implementation: the next cycle starts once the heap grew (kPause - 100) % of the live
     * estimate since this cycle ended, as the shipped collector's twice the heap after its sweep.
     */
    void SetPauseThreshold(
      Collector& c
    ) noexcept
    {
      // Lua 5.1's kPause % of the estimate would count what the program allocated during the sweep as growth already.
      const std::uint64_t threshold = std::uint64_t{c.g->nblocks} + std::uint64_t{c.estimate} / 100u * (kPause - 100u);
      c.g->GCthreshold = static_cast<lu_mem>(std::min<std::uint64_t>(threshold, kMaxThreshold));
    }

    void StartSweep(
      Collector& c
    ) noexcept
    {
      c.phase = IncrementalGcPhase::SweepUserdata;
      c.sweepLink = &c.g->rootudata;
      c.sweepString = 0;
    }

    /**
     * Drops the weak tables listed and what the checks before the atomic phase found.
     */
    void ResetChecks(
      Collector& c
    ) noexcept
    {
      c.weakTables.clear();
      c.weakChecked = 0;
      c.weakCandidates.clear();
      c.userdataCandidates.clear();
      c.userdataBoundary = nullptr;
      c.userdataCheckLink = nullptr;
      c.userdataChecked = false;
    }

    /**
     * Lua 5.1's `atomic`: the marking that must not be interleaved with the program, then the flip of the white.
     * Changed in our engine implementation: weak tables are not traversed again, and removed keys wait (ForgetKeys).
     */
    lu_mem Atomic(
      Collector& c,
      lua_State* const L
    )
    {
      // Lua 5.1 keeps a weak table gray after its traversal (its gclist is on the weak list, which a barrier would
      // break) and so traverses every weak table again here. Here a weak table goes black like any other and is
      // listed in a vector. That is enough because every store into a table, its metatable included, calls
      // LuaGcBarrierTable next to LuaTableWritten (whose coverage lua_GcCleanLists' check mode checks for the
      // shipped collector): a weak table stored into after its traversal goes to grayAgain and is traversed again
      // below, and one not stored into still holds what its traversal saw. That traversal marked its strong side and
      // its strings, and listed it for ClearWeakTables if anything else on its weak side could go. A metatable's
      // `__mode` changed while the table is unchanged takes effect at the table's next traversal.
      //
      // Of the listed tables only two kinds are cleared here: those WeakCheckStep found an entry to remove in, and
      // those listed after its check (by the traversals below, or never checked). SeparateUserdata works the same way.
      global_State* const g = c.g;
      RemarkUpvalues(c);
      lu_mem work = PropagateAll(c);
      MarkObject(c, valtogco(L)); // the running thread
      MarkValue(c, g->_registry);
      MarkGlobalMetatables(c);
      MarkLuaPlusRoots(c, true); // the LuaObjects C++ assigned since the cycle began
      work += PropagateAll(c);
      c.gray = c.grayAgain; // threads, and tables a barrier sent back
      c.grayAgain = nullptr;
      work += PropagateAllAndRemark(c);
      lu_mem finalizedSize = SeparateUserdata(c);
      MarkPendingFinalizers(c);
      const lu_mem finalizedWork = PropagateAllAndRemark(c);
      finalizedSize += finalizedWork;
      work += finalizedWork;
      c.stats.weakTablesListed = c.weakTables.size();
      c.stats.weakTablesCleared = c.weakCandidates.size() + (c.weakTables.size() - c.weakChecked);
      ClearWeakTables(c.weakCandidates, 0u);
      ClearWeakTables(c.weakTables, c.weakChecked);
      ResetChecks(c);
      g->incrementalGc ^= kStateWhite1; // the flip: whatever is still white is dead
      global_reads::Forget(g);          // lua_GlobalCache: before the sweep frees anything
      c.phase = IncrementalGcPhase::ForgetKeys;
      c.forgetIndex = 0;
      c.estimate = g->nblocks > finalizedSize ? g->nblocks - finalizedSize : 0u;
      return work;
    }

    /**
     * Added in our engine implementation: ForgetDeadRemovedKeys over the listed tables in pieces, after the flip and
     * before the sweep frees anything. Until then no dead key's memory is reused, and the program holds no dead key.
     */
    lu_mem ForgetKeysStep(
      Collector& c
    )
    {
      lu_mem work = kSweepCost;
      while (c.forgetIndex < c.removedKeyTables.size() && work < kForgetPieceWork) {
        Table* const h = c.removedKeyTables[c.forgetIndex++];
        ForgetDeadRemovedKeys(c.g, h);
        work += kLuaX86Size<Node> * (lu_mem{1u} << h->lsizenode);
      }
      if (c.forgetIndex >= c.removedKeyTables.size()) {
        c.removedKeyTables.clear();
        c.forgetIndex = 0;
        StartSweep(c);
      }
      return work;
    }

    /**
     * Drops the lists of the marking under way.
     */
    void ResetMarking(
      Collector& c
    ) noexcept
    {
      c.gray = nullptr;
      c.grayAgain = nullptr;
      c.markQueue.fill(nullptr);
      c.markQueueAt = 0;
      c.markQueued = 0;
      c.rootTrailMarked = false;
      ResetChecks(c);
      c.removedKeyTables.clear();
      c.forgetIndex = 0;
      c.scan = TableScan{};
    }

    /**
     * Lua 5.1's `markroot`: a new cycle.
     */
    void MarkRoot(
      Collector& c,
      lua_State* const L
    )
    {
      global_State* const g = c.g;
      ResetMarking(c);
      c.queueMarks = moho::lua_GcPrefetch;
      c.requestsSkipped = 0;
      c.cycleDone = 0u;
      c.cycleSeconds = 0.0;
      MarkObject(c, valtogco(g->mainthread));
      MarkValue(c, g->mainthread->_gt);
      MarkValue(c, g->_registry);
      MarkGlobalMetatables(c);
      MarkObject(c, valtogco(L));
      MarkLuaPlusRoots(c, false);
      FlushMarks(c);
      c.phase = IncrementalGcPhase::Propagate;
      c.cycleWork = std::max(c.estimate, g->nblocks) / 100u * kStepMul;
      ++c.stats.cyclesStarted;
    }

    /**
     * Lua 5.1's `sweeplist` over a thread's open upvalues, all of them.
     */
    void SweepOpenUpvalues(
      Collector& c,
      lua_State* const L,
      lua_State* const thread
    )
    {
      const lu_byte dead = OtherWhite(c.g);
      GCObject** link = &thread->openupval;
      for (GCObject* current = *link; current != nullptr; current = *link) {
        if ((current->gch.marked & dead) == 0u) {
          MakeWhite(c.g, current);
          link = &current->gch.next;
        } else {
          *link = current->gch.next;
          freeobj(current, L);
        }
      }
    }

    /**
     * Lua 5.1's `sweeplist`: up to `count` objects from `link`; returns where it stopped. Counts what it freed.
     */
    GCObject** SweepList(
      Collector& c,
      lua_State* const L,
      GCObject** link,
      lu_mem count,
      int* const freed
    )
    {
      const lu_byte dead = OtherWhite(c.g);
      const lu_byte white = CurrentWhite(c.g);
      const bool prefetch = moho::lua_GcPrefetch;
      for (GCObject* current = *link; current != nullptr && count != 0u; current = *link, --count) {
        if (prefetch && current->gch.next != nullptr) {
          __builtin_prefetch(current->gch.next); // as the shipped sweep: the next header is on its way
        }
        if (current->gch.tt == LUA_TTHREAD) {
          SweepOpenUpvalues(c, L, &current->th);
        }
        const lu_byte marked = current->gch.marked;
        if ((marked & dead) == 0u || (marked & kFixed) != 0u) {
          if ((marked & kColourBits) != white) {
            MakeWhite(c.g, current); // made after the flip, it already is: its line stays clean
          }
          link = &current->gch.next;
        } else {
          *link = current->gch.next;
          freeobj(current, L);
          ++*freed;
        }
      }
      return link;
    }

    /**
     * Lua 5.1's `checkSizes`, with the shipped collector's limits.
     */
    void CheckSizes(
      lua_State* const L
    )
    {
      global_State* const g = L->l_G;
      if (g->strt.nuse < g->strt.size / 4 && g->strt.size > 64) {
        luaS_resize(L, g->strt.size / 2);
      }
      if (g->buff.buffsize > 64u) {
        const lu_mem newSize = g->buff.buffsize >> 1;
        g->buff.buffer = luaM_reallocvector<char>(L, g->buff.buffer, g->buff.buffsize, newSize);
        g->buff.buffsize = newSize;
      }
    }

    /**
     * Lua 5.1's `GCTM`, with the shipped collector's finalizer: the userdata goes back on its list and its payload's
     * destructor runs, hooks off and the next collection held off while it does.
     */
    void RunOneFinalizer(
      Collector& c,
      lua_State* const L
    )
    {
      global_State* const g = c.g;
      GCObject* const udata = g->tmudata;
      g->tmudata = udata->gch.next;
      udata->gch.next = g->rootudata;
      g->rootudata = udata;
      MakeWhite(g, udata);

      scfa::RType* const type = udata->u.type;
      if (type == nullptr || type->dtrFunc_ == nullptr) {
        return;
      }
      const lu_byte savedAllowHook = g->allowhook;
      const lu_mem savedThreshold = g->GCthreshold;
      g->allowhook = 0;
      g->GCthreshold = std::min(2u * g->nblocks, kMaxThreshold);
      ++L->top; // the slot that holds the userdata while its destructor runs, as luaC_callGCTM keeps it
      TObject* const slot = L->top - 1;
      slot->value.p = udata;
      slot->tt = static_cast<int>(udata->gch.tt);
      try {
        type->dtrFunc_(udata->u.Payload());
      } catch (...) {
        --L->top;
        g->allowhook = savedAllowHook;
        g->GCthreshold = savedThreshold;
        throw;
      }
      --L->top;
      g->allowhook = savedAllowHook;
      g->GCthreshold = savedThreshold;
    }

    void FinishCycle(
      Collector& c
    ) noexcept
    {
      c.phase = IncrementalGcPhase::Pause;
      c.debt = 0u;
      c.stats.estimate = c.estimate;
      ++c.stats.cyclesFinished;
    }

    /**
     * Lua 5.1's `singlestep`: one piece of work; returns what it cost.
     */
    lu_mem SingleStep(
      Collector& c,
      lua_State* const L
    )
    {
      global_State* const g = c.g;
      switch (c.phase) {
      case IncrementalGcPhase::Pause:
        MarkRoot(c, L);
        ++c.stats.thresholdCycles;
        return 0u;

      case IncrementalGcPhase::Propagate:
        if (c.scan.table != nullptr) {
          return ContinueTableScan(c);
        }
        if (c.gray == nullptr) {
          FlushMarks(c);
        }
        if (c.gray != nullptr) {
          return PropagateMark(c, false);
        }
        // Nothing gray is left: the checks that keep the atomic phase short, then the atomic phase.
        if (c.weakChecked < c.weakTables.size()) {
          return WeakCheckStep(c);
        }
        if (!c.userdataChecked) {
          return UserdataCheckStep(c);
        }
        return Atomic(c, L);

      case IncrementalGcPhase::ForgetKeys:
        return ForgetKeysStep(c);

      case IncrementalGcPhase::SweepUserdata: {
        const lu_mem before = g->nblocks;
        int freed = 0;
        c.sweepLink = SweepList(c, L, c.sweepLink, kSweepMax, &freed);
        if (*c.sweepLink == nullptr) {
          c.phase = IncrementalGcPhase::SweepStrings;
          c.sweepString = 0;
          g->incrementalGc |= kStateSweepingStrings;
        }
        c.estimate -= std::min(c.estimate, before > g->nblocks ? before - g->nblocks : 0u);
        return kSweepMax * kSweepCost;
      }

      case IncrementalGcPhase::SweepStrings: {
        // Changed in our engine implementation: kStringBuckets buckets a step rather than Lua 5.1's one, at the same
        // cost each, so the step overhead is not paid per bucket.
        const lu_mem before = g->nblocks;
        const int end = std::min(g->strt.size, c.sweepString + kStringBuckets);
        const int buckets = end - c.sweepString;
        const bool prefetch = moho::lua_GcPrefetch;
        int freed = 0;
        for (; c.sweepString < end; ++c.sweepString) {
          if (prefetch && c.sweepString + kStringBucketsAhead < g->strt.size) {
            __builtin_prefetch(g->strt.hash[c.sweepString + kStringBucketsAhead]); // null for an empty bucket
          }
          (void)SweepList(c, L, &g->strt.hash[c.sweepString], ~lu_mem{0u}, &freed);
        }
        g->strt.nuse -= freed;
        if (c.sweepString >= g->strt.size) {
          g->incrementalGc = static_cast<lu_byte>(g->incrementalGc & ~kStateSweepingStrings);
          c.phase = IncrementalGcPhase::SweepThreads;
          c.sweepLink = &g->rootgc1;
        }
        c.estimate -= std::min(c.estimate, before > g->nblocks ? before - g->nblocks : 0u);
        return kSweepCost * static_cast<lu_mem>(std::max(buckets, 1));
      }

      case IncrementalGcPhase::SweepThreads: {
        const lu_mem before = g->nblocks;
        int freed = 0;
        c.sweepLink = SweepList(c, L, c.sweepLink, kSweepMax, &freed);
        if (*c.sweepLink == nullptr) {
          // The main thread is on no list: Lua 5.1 sweeps it first in rootgc.
          SweepOpenUpvalues(c, L, g->mainthread);
          MakeWhite(g, valtogco(g->mainthread));
          c.phase = IncrementalGcPhase::SweepObjects;
          c.sweepLink = &g->rootgc;
        }
        c.estimate -= std::min(c.estimate, before > g->nblocks ? before - g->nblocks : 0u);
        return kSweepMax * kSweepCost;
      }

      case IncrementalGcPhase::SweepObjects: {
        const lu_mem before = g->nblocks;
        int freed = 0;
        c.sweepLink = SweepList(c, L, c.sweepLink, kSweepMax, &freed);
        if (*c.sweepLink == nullptr) {
          c.sweepLink = nullptr;
          CheckSizes(L);
          c.phase = IncrementalGcPhase::Finalize;
        }
        c.estimate -= std::min(c.estimate, before > g->nblocks ? before - g->nblocks : 0u);
        return kSweepMax * kSweepCost;
      }

      case IncrementalGcPhase::Finalize:
        if (g->tmudata != nullptr) {
          RunOneFinalizer(c, L);
          c.estimate -= std::min(c.estimate, kFinalizeCost);
          return kFinalizeCost;
        }
        FinishCycle(c);
        return 0u;
      }
      return 0u;
    }

    [[nodiscard]] bool AtomicIsNext(
      const Collector& c
    ) noexcept
    {
      return c.phase == IncrementalGcPhase::Propagate && c.gray == nullptr && c.markQueued == 0u &&
        c.scan.table == nullptr && c.weakChecked >= c.weakTables.size() && c.userdataChecked;
    }

    /**
     * Runs steps worth `work` units, or until the cycle ends or `deadline` (if any) passes; true when it ended here.
     * Changed in our engine implementation: the start of a cycle and the atomic phase each end the step they are in.
     */
    bool RunSteps(
      Collector& c,
      lua_State* const L,
      const lu_mem work,
      const std::chrono::steady_clock::time_point* const deadline
    )
    {
      std::int64_t left = static_cast<std::int64_t>(std::min<std::uint64_t>(work, std::uint64_t{1} << 40));
      lu_mem sinceClock = 0u;
      bool first = true;
      do {
        const bool cycleStart = c.phase == IncrementalGcPhase::Pause;
        const bool atomic = AtomicIsNext(c);
        if (atomic && !first) {
          return false; // the atomic phase starts the next step
        }
        const lu_mem cost = SingleStep(c, L);
        first = false;
        c.cycleDone += cost;
        left -= static_cast<std::int64_t>(cost);
        if (c.phase == IncrementalGcPhase::Pause) {
          return true;
        }
        if (cycleStart || atomic) {
          return false;
        }
        if (deadline != nullptr && (sinceClock += cost) >= kClockCheckWork) {
          sinceClock = 0u;
          if (std::chrono::steady_clock::now() >= *deadline) {
            return false;
          }
        }
      } while (left > 0);
      return false;
    }

    /**
     * RunSteps, then the mark queue is emptied: the program runs next, and no black object may hold a value still
     * waiting in the queue.
     */
    bool RunWork(
      Collector& c,
      lua_State* const L,
      const lu_mem work,
      const std::chrono::steady_clock::time_point* const deadline = nullptr
    )
    {
      const bool ended = RunSteps(c, L, work, deadline);
      FlushMarks(c);
      return ended;
    }

    /**
     * After work outside an allocation step: the next allocation step comes kStepSize on, or at the pause threshold.
     */
    void ArmThreshold(
      Collector& c
    ) noexcept
    {
      if (c.phase == IncrementalGcPhase::Pause) {
        SetPauseThreshold(c);
      } else {
        c.g->GCthreshold = std::min(c.g->nblocks + kStepSize, kMaxThreshold);
      }
    }

    /**
     * Lua 5.1's `luaC_fullgc`.
     */
    void FullCycle(
      Collector& c,
      lua_State* const L
    )
    {
      if (c.phase == IncrementalGcPhase::Pause || c.phase == IncrementalGcPhase::Propagate) {
        // Sweep everything back to white without a flip: nothing is dead yet, so nothing is freed.
        ResetMarking(c);
        StartSweep(c);
      }
      while (c.phase != IncrementalGcPhase::Finalize && c.phase != IncrementalGcPhase::Pause) {
        (void)SingleStep(c, L);
      }
      MarkRoot(c, L);
      while (c.phase != IncrementalGcPhase::Pause) {
        (void)SingleStep(c, L);
      }
      SetPauseThreshold(c);
      ++c.stats.fullCycles;
    }

    /**
     * Every object of the state, open upvalues and those waiting for their finalizer included.
     */
    template <class Visit>
    void ForEachObject(
      global_State* const g,
      Visit&& visit
    )
    {
      const auto visitList = [&visit](GCObject* object) {
        for (; object != nullptr; object = object->gch.next) {
          visit(object, false);
          if (object->gch.tt == LUA_TTHREAD) {
            for (GCObject* upvalue = object->th.openupval; upvalue != nullptr; upvalue = upvalue->gch.next) {
              visit(upvalue, true);
            }
          }
        }
      };
      for (int index = 0; index < g->strt.size; ++index) {
        visitList(g->strt.hash[index]);
      }
      visitList(g->rootgc);
      visitList(g->rootgc1);
      visitList(g->rootudata);
      visitList(g->tmudata);
      visit(valtogco(g->mainthread), false);
      for (GCObject* upvalue = g->mainthread->openupval; upvalue != nullptr; upvalue = upvalue->gch.next) {
        visit(upvalue, true);
      }
    }
  } // namespace

  void BarrierBack(
    lua_State* const L,
    Table* const table
  ) noexcept
  {
    GCObject* const object = valtogco(table);
    Collector* const c = Find(L->l_G);
    if (c == nullptr) {
      BlackToGray(object);
      return;
    }
    ++c->stats.barriers;
    if (c->phase == IncrementalGcPhase::Propagate) {
      // Lua 5.1's luaC_barrierback: the table is traversed again in the atomic phase.
      BlackToGray(object);
      SetGrayNext(object, c->grayAgain);
      c->grayAgain = object;
    } else {
      // A sweep has not reached it yet: white now, the sweep keeps it, the next cycle scans it.
      MakeWhite(c->g, object);
    }
  }

  void BarrierForward(
    lua_State* const L,
    GCObject* const parent,
    GCObject* const child
  ) noexcept
  {
    if (!IsWhite(child)) {
      return;
    }
    Collector* const c = Find(L->l_G);
    if (c == nullptr) {
      BlackToGray(parent);
      return;
    }
    ++c->stats.barriers;
    if (c->phase == IncrementalGcPhase::Propagate) {
      ReallyMark(*c, child); // Lua 5.1's luaC_barrierf: restore the invariant
      FlushMarks(*c);
    } else {
      MakeWhite(c->g, parent); // during the sweep: white, so no further barrier
    }
  }

  void CloseUpvalues(
    lua_State* const L,
    TObject* const level
  )
  {
    global_State* const g = L->l_G;
    const Collector* const c = Find(g);
    for (GCObject* object = L->openupval; object != nullptr; object = L->openupval) {
      UpVal* const upvalue = &object->uv;
      if (upvalue->v < level) {
        return;
      }
      L->openupval = object->gch.next;
      if (IsDead(g, object)) {
        freeobj(object, L); // no closure reached it (Lua 5.1's luaF_close)
        continue;
      }
      const bool reached = IsGray(object);
      upvalue->value = *upvalue->v;
      upvalue->v = &upvalue->value;
      luaC_link(L, object, LUA_TUPVALUE); // current white
      // Lua 5.1's luaC_linkupval: a closure reached it while open, so the closed one is black and its value marked.
      if (reached && c != nullptr && c->phase == IncrementalGcPhase::Propagate) {
        object->gch.marked = static_cast<lu_byte>((object->gch.marked & ~kColourBits) | kBlack);
        LuaGcBarrierValue(L, object, upvalue->value);
      }
    }
  }

  void ThresholdReached(
    lua_State* const L
  )
  {
    Collector* const c = Find(L->l_G);
    if (c == nullptr || c->busy) {
      return;
    }
    RunLuaCallGate(nullptr); // finalizers may reach the engine, as for the shipped collector
    const BusyScope busy(*c);
    global_State* const g = c->g;
    ++c->stats.steps;
    ++c->stats.allocationSteps;
    // Lua 5.1's luaC_step.
    if (g->nblocks > g->GCthreshold) {
      c->debt += g->nblocks - g->GCthreshold;
    }
    (void)RunWork(*c, L, kStepSize / 100u * kStepMul);
    if (c->phase != IncrementalGcPhase::Pause) {
      if (c->debt < kStepSize) {
        g->GCthreshold = std::min(g->nblocks + kStepSize, kMaxThreshold);
      } else {
        c->debt -= kStepSize;
        g->GCthreshold = std::min(g->nblocks, kMaxThreshold);
      }
    } else {
      SetPauseThreshold(*c);
    }
  }

  void BeforeUnlink(
    lua_State* const L,
    GCObject** const link,
    GCObject* const object
  ) noexcept
  {
    // A sweep that stopped at the link inside `object` goes on from the link that pointed at it.
    if (Collector* const c = Find(L->l_G); c != nullptr && c->sweepLink == &object->gch.next) {
      c->sweepLink = link;
    }
  }

  void SetThreshold(
    lua_State* const L,
    const lu_mem threshold
  )
  {
    Collector* const c = Find(L->l_G);
    if (c == nullptr || c->busy) {
      return;
    }
    if (threshold <= L->l_G->nblocks) {
      IncrementalGcFullCycle(L);
    } else if (c->phase == IncrementalGcPhase::Pause) {
      L->l_G->GCthreshold = std::min(threshold, kMaxThreshold);
    }
  }
} // namespace lua::igc

bool lua::IncrementalGcEnable(
  lua_State* const L
)
{
  using namespace lua::igc;
  global_State* const g = L->l_G;
  if (IsOn(g)) {
    return true;
  }
  if (g->globalUserData != nullptr || (g->userGCFunction != nullptr && g->userGCFunction != &LuaPlusGCFunction)) {
    return false;
  }

  auto* const collector = new Collector{};
  collector->g = g;
  collector->estimate = g->nblocks;
  {
    const std::scoped_lock lock(sRegistryMutex);
    std::size_t slot = kMaxCollectors;
    for (std::size_t index = 0; index < kMaxCollectors; ++index) {
      if (sOwners[index].load(std::memory_order_relaxed) == nullptr) {
        slot = index;
        break;
      }
    }
    if (slot == kMaxCollectors) {
      delete collector;
      return false;
    }
    sCollectors[slot] = collector;
    sOwners[slot].store(g, std::memory_order_release);
  }

  // Every object made so far gets the current white; the shipped bits it keeps are the fixed, weak and finalizer ones.
  g->incrementalGc = kStateOn;
  ForEachObject(g, [g](GCObject* const object, bool) {
    object->gch.marked =
      static_cast<lu_byte>((object->gch.marked & ~(kShippedMarked | kColourBits | kFinalized)) | CurrentWhite(g));
  });
  return true;
}

void lua::IncrementalGcDisable(
  lua_State* const L
) noexcept
{
  using namespace lua::igc;
  global_State* const g = L->l_G;
  if (!IsOn(g)) {
    return;
  }
  // Back to the shipped bits: no colour, open upvalues marked as luaF_findupval marks them there.
  ForEachObject(g, [](GCObject* const object, const bool openUpvalue) {
    object->gch.marked =
      openUpvalue ? kShippedOpenUpvalue : static_cast<lu_byte>(object->gch.marked & ~(kColourBits | kFinalized));
  });
  g->incrementalGc = 0u;
  if (sDisplayed.load(std::memory_order_relaxed) == g) {
    sDisplayed.store(nullptr, std::memory_order_relaxed);
  }

  Collector* collector = nullptr;
  {
    const std::scoped_lock lock(sRegistryMutex);
    for (std::size_t index = 0; index < kMaxCollectors; ++index) {
      if (sOwners[index].load(std::memory_order_relaxed) == g) {
        sOwners[index].store(nullptr, std::memory_order_release);
        collector = sCollectors[index];
        sCollectors[index] = nullptr;
        break;
      }
    }
  }
  delete collector;
}

bool lua::IncrementalGcUsed(
  const lua_State* const L
) noexcept
{
  return L != nullptr && L->l_G != nullptr && lua::igc::IsOn(L->l_G);
}

lua::IncrementalGcPhase lua::IncrementalGcGetPhase(
  const lua_State* const L
) noexcept
{
  const auto* const c = L != nullptr ? lua::igc::Find(L->l_G) : nullptr;
  return c != nullptr ? c->phase : IncrementalGcPhase::Pause;
}

lua::IncrementalGcStats lua::IncrementalGcGetStats(
  const lua_State* const L
) noexcept
{
  const auto* const c = L != nullptr ? lua::igc::Find(L->l_G) : nullptr;
  if (c == nullptr) {
    return {};
  }
  IncrementalGcStats stats = c->stats;
  stats.framed = lua::igc::sDisplayed.load(std::memory_order_relaxed) == c->g;
  return stats;
}

void lua::IncrementalGcRequestCycle(
  lua_State* const L
)
{
  using namespace lua::igc;
  Collector* const c = L != nullptr ? Find(L->l_G) : nullptr;
  if (c == nullptr || c->busy || c->g->gcTraversalLockDepth != 0 || c->phase != IncrementalGcPhase::Pause) {
    return;
  }
  const BusyScope busy(*c);
  MarkRoot(*c, L);
  ++c->stats.requestedCycles;
  ArmThreshold(*c);
}

void lua::IncrementalGcPeriodicRequest(
  lua_State* const L
)
{
  using namespace lua::igc;
  Collector* const c = L != nullptr ? Find(L->l_G) : nullptr;
  if (c == nullptr || c->busy || c->g->gcTraversalLockDepth != 0 || c->phase != IncrementalGcPhase::Pause) {
    return;
  }
  const std::uint64_t grown = std::uint64_t{c->estimate} + std::uint64_t{c->estimate} / 100u * kRequestGrowth;
  if (c->requestsSkipped < kRequestSkips && std::uint64_t{c->g->nblocks} < grown) {
    ++c->requestsSkipped;
    ++c->stats.skippedRequests;
    return;
  }
  IncrementalGcRequestCycle(L);
}

bool lua::IncrementalGcStep(
  lua_State* const L,
  const std::size_t work
)
{
  using namespace lua::igc;
  Collector* const c = L != nullptr ? Find(L->l_G) : nullptr;
  if (c == nullptr || c->busy || c->g->gcTraversalLockDepth != 0) {
    return false;
  }
  if (c->phase == IncrementalGcPhase::Pause && !LuaGcThresholdReached(c->g)) {
    return false; // between cycles a step waits for a request or for the heap to grow
  }
  RunLuaCallGate(nullptr);
  const BusyScope busy(*c);
  ++c->stats.steps;
  const bool ended = RunWork(*c, L, static_cast<lu_mem>(work));
  ArmThreshold(*c);
  return ended;
}

#if INTPTR_MAX != INT32_MAX // order/containers-and-sorting#pointers-as-keys-of-a-script
namespace lua::igc
{
  /**
   * Added in our engine implementation: garbage goes before the memory range of all Lua states is full. Past three
   * quarters a cycle starts with each step of its growth and with each kPressureGrowth of this heap's own.
   */
  void AnswerArenaPressure(
    Collector& c,
    lua_State* const L,
    const double frame
  )
  {
    c.refusedSeconds += frame;
    const std::uint32_t pressure = gArenaPressure.load(std::memory_order_relaxed);
    if (pressure == 0u) {
      return;
    }
    const std::uint32_t refusals = gArenaRefusals.load(std::memory_order_relaxed);
    const bool filled = pressure != c.arenaPressure;
    // What the range has taken it keeps, so once it is full only the heap's own growth tells how much waits.
    const bool grown = std::uint64_t{c.g->nblocks} > std::uint64_t{c.estimate} + kPressureGrowth;
    const bool refused = refusals != c.arenaRefusals && c.refusedSeconds >= kRefusedCycleSeconds;
    if ((!filled && !grown && !refused) || c.busy || c.g->gcTraversalLockDepth != 0) {
      return;
    }
    if (refused || (filled && pressure >= kArenaAllTaken)) {
      // One whole cycle in this frame: a pause, but the next request may be the one that finds no room.
      c.arenaPressure = pressure;
      c.arenaRefusals = refusals;
      c.refusedSeconds = 0.0;
      ++c.stats.pressureCycles;
      IncrementalGcFullCycle(L);
    } else if (c.phase == IncrementalGcPhase::Pause) {
      c.arenaPressure = pressure; // while a cycle runs this waits: what died since it began needs the next one
      ++c.stats.pressureCycles;
      IncrementalGcRequestCycle(L);
    }
  }
} // namespace lua::igc
#endif

void lua::IncrementalGcFrameStep(
  lua_State* const L,
  const float seconds
)
{
  using namespace lua::igc;
  Collector* const c = L != nullptr ? Find(L->l_G) : nullptr;
  if (c == nullptr) {
    return;
  }
  const double frame = seconds > 0.0f ? static_cast<double>(seconds) : 0.0;
  c->smoothedFrame += (std::min(frame, kSmoothedFrameLimit) - c->smoothedFrame) / 16.0;
#if INTPTR_MAX != INT32_MAX // order/containers-and-sorting#pointers-as-keys-of-a-script
  AnswerArenaPressure(*c, L, frame);
#endif
  if (c->phase == IncrementalGcPhase::Pause) {
    if (!LuaGcThresholdReached(c->g)) {
      return; // between cycles a frame costs this test
    }
    const std::uint64_t stepsBefore = c->stats.steps;
    (void)IncrementalGcStep(L, kMinFrameWork); // the heap has grown past its threshold: the cycle's first step
    if (c->stats.steps != stepsBefore) {
      ++c->stats.frameSteps;
    }
    return;
  }

  // What the cycle owes by now (kFrameCycleSeconds), less what its steps have done.
  c->cycleSeconds += frame;
  const double owed =
    static_cast<double>(c->cycleWork) * (c->cycleSeconds / kFrameCycleSeconds) - static_cast<double>(c->cycleDone);
  if (owed < static_cast<double>(kMinFrameWork) || c->busy || c->g->gcTraversalLockDepth != 0) {
    return;
  }
  const lu_mem work = owed >= static_cast<double>(kMaxFrameWork) ? kMaxFrameWork : static_cast<lu_mem>(owed);
  const double late = c->cycleSeconds - kFrameCycleSeconds;
  const double limit = late > 0.0 ? std::min(kLateStepSeconds, kMaxStepSeconds * (1.0 + late))
                                  : std::clamp(c->smoothedFrame * kFrameTimeShare, kMinStepSeconds, kMaxStepSeconds);
  RunLuaCallGate(nullptr);
  const BusyScope busy(*c);
  ++c->stats.steps;
  ++c->stats.frameSteps;
  const auto deadline = std::chrono::steady_clock::now() +
    std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(limit));
  (void)RunWork(*c, L, work, &deadline);
  ArmThreshold(*c);
}

void lua::IncrementalGcFullCycle(
  lua_State* const L
)
{
  using namespace lua::igc;
  Collector* const c = L != nullptr ? Find(L->l_G) : nullptr;
  if (c == nullptr || c->busy) {
    return;
  }
  RunLuaCallGate(nullptr);
  const BusyScope busy(*c);
  ++c->stats.steps;
  FullCycle(*c, L);
}

void lua::IncrementalGcSetDisplayed(
  lua_State* const L
) noexcept
{
  using namespace lua::igc;
  global_State* const next = L != nullptr && L->l_G != nullptr && IsOn(L->l_G) ? L->l_G : nullptr;
  const global_State* const previous = sDisplayed.exchange(next, std::memory_order_relaxed);
  if (previous == next || previous == nullptr) {
    return;
  }
  // The state that stops getting frames: found by address (it may be gone), its next allocation step soon.
  if (Collector* const c = Find(previous); c != nullptr && c->phase != IncrementalGcPhase::Pause) {
    c->g->GCthreshold = std::min(c->g->GCthreshold, std::min(c->g->nblocks + kStepSize, kMaxThreshold));
  }
}

void lua::IncrementalGcLatchUiChoice(
  const bool on
) noexcept
{
  int expected = -1;
  (void)lua::igc::sUiChoice.compare_exchange_strong(expected, on ? 1 : 0, std::memory_order_relaxed);
}

bool lua::IncrementalGcUiChoice() noexcept
{
  return lua::igc::sUiChoice.load(std::memory_order_relaxed) == 1;
}

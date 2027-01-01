// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Part of LuaObject.cpp, included at the end of LuaObjectLoadGc.inl: `lua_GcSideMarks`.

/**
 * Added in our engine implementation (`lua_GcSideMarks`, x64): a serial sim collection keeps its
 * mark bits in a bitmap beside the heap, one bit per 16 bytes of the Lua range (LuaArena.h), instead
 * of bit 0 of each object's `marked` byte.
 *
 * What the shipped collector computes stays the same: the same objects are marked, through the same
 * traversal (the same gray order, weak lists, stack trims and removed-key nodes), the same objects
 * are freed in the same order, and nothing allocates from Lua. What changes is where a mark lives:
 * - testing whether a child is marked reads the bitmap, not the child: a string is never touched at
 *   all (it has nothing to traverse), and an object reached again is not read again;
 * - the sweep keeps an object whose bit is set without writing its header, so the live heap is no
 *   longer dirtied by every collection; the bitmap is cleared in one pass afterwards.
 *
 * Header bits that are not the mark keep their meaning: weak modes (2, 4), a userdata's pending
 * finalizer (2) and the fixed strings (0x10). Upvalues keep their header mark, because
 * `traverselclosure` reads it to know an open or freshly closed upvalue. An object outside the range
 * (none is expected) falls back to its header bit, which the sweep reads as before.
 *
 * Between collections every bit is clear, and no object other than an upvalue has header bit 0 set
 * (each sweep clears it), which is what makes the bitmap alone the mark.
 */
extern "C++" {
namespace side_marks
{
  /**
   * During a collection that marks in the bitmap. Per thread: the user VM collects on another thread
   * with the shipped marks meanwhile.
   */
  inline thread_local bool sActive = false;
  inline bool sDirty = false; // bits may be set (a collection did not reach End)
  inline std::uintptr_t sBase = 0;
  inline std::size_t sBits = 0;
  inline std::vector<std::uint64_t, lua::LargeBufferAllocator<std::uint64_t>> sWords;

  [[nodiscard]] inline bool HeaderTestAndSet(
    GCObject* const object
  ) noexcept
  {
    if ((object->gch.marked & 0x11u) != 0u) {
      return false;
    }
    object->gch.marked |= 1u;
    return true;
  }

  /**
   * Marks `object`; true when it was not marked before.
   */
  [[nodiscard]] inline bool TestAndSet(
    GCObject* const object
  ) noexcept
  {
    const std::size_t index = (reinterpret_cast<std::uintptr_t>(object) - sBase) >> 4;
    if (index >= sBits) [[unlikely]] {
      return HeaderTestAndSet(object);
    }
    std::uint64_t& word = sWords[index >> 6];
    const std::uint64_t bit = std::uint64_t{1} << (index & 63u);
    if ((word & bit) != 0u) {
      return false;
    }
    word |= bit;
    return true;
  }

  /**
   * The mark of `object` in this collection (bit 0 for objects outside the range).
   */
  [[nodiscard]] inline bool Test(
    const GCObject* const object
  ) noexcept
  {
    const std::size_t index = (reinterpret_cast<std::uintptr_t>(object) - sBase) >> 4;
    if (index >= sBits) [[unlikely]] {
      return (object->gch.marked & 0x11u) != 0u;
    }
    return (sWords[index >> 6] & (std::uint64_t{1} << (index & 63u))) != 0u;
  }

  inline void PrefetchBit(
    const void* const object
  ) noexcept
  {
    const std::size_t index = (reinterpret_cast<std::uintptr_t>(object) - sBase) >> 4;
    if (index < sBits) {
      __builtin_prefetch(&sWords[index >> 6]);
    }
  }

  /**
   * A set bit, for an object inside the range (false outside it: the header holds that mark).
   */
  [[nodiscard]] inline bool MarkedInRange(
    const GCObject* const object
  ) noexcept
  {
    const std::size_t index = (reinterpret_cast<std::uintptr_t>(object) - sBase) >> 4;
    return index < sBits && (sWords[index >> 6] & (std::uint64_t{1} << (index & 63u))) != 0u;
  }

  /**
   * The sweep's rule (sweeplist with limit 0, FAF's weak-mode mask) with the bitmap's mark.
   */
  [[nodiscard]] inline bool KeptBySweep(
    const GCObject* const object
  ) noexcept
  {
    return (object->gch.marked & 0xF9u) != 0u || Test(object);
  }

  /**
   * The heaps the sim thread swept: what it keeps between two collections (lua_GcCleanLists, lua_GcLeafSkip,
   * lua_GcSweepSkipLive) is about them. Written by the sim thread, and by whoever closes one.
   */
  inline std::array<std::atomic<const global_State*>, 8> sHeaps{};
  inline std::atomic<bool> sMoreHeaps{false}; // than fit: from then on every heap counts as one of them

  [[nodiscard]] inline bool Knows(
    const global_State* const g
  ) noexcept
  {
    return sMoreHeaps.load(std::memory_order_relaxed) || std::ranges::any_of(sHeaps, [g](const auto& heap) {
      return heap.load(std::memory_order_relaxed) == g;
    });
  }

  inline void NoteHeap(
    const global_State* const g
  ) noexcept
  {
    if (Knows(g)) {
      return;
    }
    for (std::atomic<const global_State*>& heap : sHeaps) {
      if (heap.load(std::memory_order_relaxed) == nullptr) {
        heap.store(g, std::memory_order_relaxed);
        return;
      }
    }
    sMoreHeaps.store(true, std::memory_order_relaxed);
  }

  /**
   * `g` closes.
   */
  inline void ForgetHeap(
    const global_State* const g
  ) noexcept
  {
    for (std::atomic<const global_State*>& heap : sHeaps) {
      if (heap.load(std::memory_order_relaxed) == g) {
        heap.store(nullptr, std::memory_order_relaxed);
      }
    }
  }

  /**
   * Starts a collection that marks in the bitmap; false when this one cannot (then nothing changed).
   */
  [[nodiscard]] bool Begin(
    lua_State* const state
  )
  {
#if INTPTR_MAX == INT32_MAX // lua_GcSideMarks
    (void)state;
    return false;
#else
    if (!moho::lua_GcSideMarks || !moho::IsSimThread()) {
      return false;
    }
    global_State* const g = state->l_G;
    // A hook other than LuaPlus's would mark through the header.
    if (g->userGCFunction != nullptr && g->userGCFunction != &LuaPlusGCFunction) {
      return false;
    }
    std::uintptr_t base = 0;
    std::size_t bytes = 0;
    lua::ArenaUsedRange(base, bytes);
    const std::size_t bits = bytes >> 4;
    const std::size_t words = (bits + 63u) / 64u;
    if (sDirty) {
      std::fill(sWords.begin(), sWords.end(), std::uint64_t{0});
    }
    if (sWords.size() < words) {
      sWords.resize(words, 0u);
    }
    sBase = base;
    sBits = bits;
    sActive = true;
    sDirty = true;
    NoteHeap(g);
    return true;
#endif
  }

  /**
   * After the sweep: clears the bits for the next collection.
   */
  void End() noexcept
  {
    if (!sActive) {
      return;
    }
    const std::size_t words = (sBits + 63u) / 64u;
    std::fill(sWords.begin(), sWords.begin() + static_cast<std::ptrdiff_t>(words), std::uint64_t{0});
    sActive = false;
    sDirty = false;
  }

  /**
   * `reallymarkobject` after the mark is set: links what has something to traverse into the gray list.
   */
  inline void Gray(
    GCState* const st,
    GCObject* const object
  ) noexcept
  {
    switch (object->gch.tt) {
    case LUA_TTABLE:
      object->h.gclist = st->tmark;
      st->tmark = object;
      return;
    case LUA_CFUNCTION:
    case LUA_TFUNCTION:
      object->cl.c.gclist = st->tmark;
      st->tmark = object;
      return;
    case LUA_TUSERDATA: {
      // reallymarkobject's userdata case: the metatable is marked and traversed, if any.
      Table* const metatable = object->u.metatable;
      if (metatable != nullptr && TestAndSet(valtogco(metatable))) {
        Gray(st, valtogco(metatable));
      }
      return;
    }
    case LUA_TTHREAD:
      object->th.gclist = st->tmark;
      st->tmark = object;
      return;
    case LUA_TPROTO:
      object->p.gclist = st->tmark;
      st->tmark = object;
      return;
    default:
      return;
    }
  }

  /**
   * `if (!ismarked(o)) reallymarkobject(st, o)` for an object of unknown type.
   */
  inline void MarkObject(
    GCState* const st,
    GCObject* const object
  ) noexcept
  {
    if (object != nullptr && TestAndSet(object)) {
      Gray(st, object);
    }
  }

  /**
   * The same for a value: a string's own tag says it has nothing to traverse, so it is not read.
   */
  inline void MarkValue(
    GCState* const st,
    const TObject& slot
  ) noexcept
  {
    if (slot.tt >= LUA_TSTRING) {
      auto* const object = static_cast<GCObject*>(slot.value.p);
      if (object != nullptr && TestAndSet(object) && slot.tt != LUA_TSTRING) {
        Gray(st, object);
      }
    }
  }

  /**
   * Added in our engine implementation (`lua_GcLeafSkip`, with lua_GcCleanLists): tables whose
   * traversal does nothing but test their metatable's mark. A table nobody wrote since its last
   * traversal, whose list was empty (no collectable slot, no removed key) and whose metatable is the
   * one most such tables share (the vector metatable in a game), gets a bit in this bitmap beside the
   * heap. When a list replay reaches such a child for the first time and that metatable is already
   * marked, the child's own traversal would only find the metatable marked: so its bit is set and it
   * is not grayed at all, which spares reading it. The gray order is the same as without the skip, as
   * the skipped traversal pushes nothing.
   *
   * A table's first store after a collection clears its bit (LuaTableFirstWrite), a side-marks sweep
   * clears the bit of every table it frees, and anything else that frees tables (a sweep without the
   * side marks, closing a state) invalidates the whole bitmap. The bitmap covers the largest Lua range
   * (16 MB, zero pages until used) and is never moved, so a store on any thread can clear its bit.
   */
  namespace leaf
  {
#if INTPTR_MAX != INT32_MAX // lua_GcLeafSkip
    constexpr std::size_t kBits = (std::size_t{2} << 30) >> 4;
    /**
     * kBits / 64 words, taken once; another thread's first write to a table may come at that moment.
     */
    inline std::atomic<std::uint64_t*> sWords{nullptr};
    inline std::uintptr_t sBase = 0; // set before `sWords`
    inline std::atomic<bool> sValid{false};
    inline bool sActive = false;              // this collection sets and uses bits (sim thread)
    inline const Table* sMetatable = nullptr; // the metatable a bit stands for
    struct Candidate
    {
      const Table* metatable;
      std::uint64_t tables;
    };
    inline std::array<Candidate, 8> sCandidates{}; // empty-list tables by metatable, this collection
    inline std::uint64_t sSkipped = 0;
    inline std::uint64_t sSet = 0;
    /**
     * One past the highest word a bit was ever set in since the last clear (sim thread): a clear zeroes only the
     * words below it, so the 16 MB reserve is committed only as far as the Lua range reaches.
     */
    inline std::size_t sWordsUsed = 0;

    /**
     * Zeroes every word that can hold a set bit (sim thread; another thread may be clearing one meanwhile).
     */
    inline void ZeroUsed() noexcept
    {
      std::uint64_t* const words = sWords.load(std::memory_order_relaxed);
      for (std::size_t word = 0; word < sWordsUsed; ++word) {
        std::atomic_ref<std::uint64_t>(words[word]).store(0u, std::memory_order_relaxed);
      }
      sWordsUsed = 0;
    }

    [[nodiscard]] inline std::size_t Index(
      const void* const object
    ) noexcept
    {
      return (reinterpret_cast<std::uintptr_t>(object) - sBase) >> 4;
    }

    [[nodiscard]] inline bool Test(
      const void* const object
    ) noexcept
    {
      std::uint64_t* const words = sWords.load(std::memory_order_acquire);
      if (words == nullptr) {
        return false;
      }
      const std::size_t index = Index(object);
      return index < kBits &&
        (std::atomic_ref<std::uint64_t>(words[index >> 6]).load(std::memory_order_relaxed) &
         (std::uint64_t{1} << (index & 63u))) != 0u;
    }

    inline void Set(
      const void* const object
    ) noexcept
    {
      const std::size_t index = Index(object);
      std::uint64_t* const words = sWords.load(std::memory_order_relaxed);
      if (words != nullptr && index < kBits) {
        (void)std::atomic_ref<std::uint64_t>(words[index >> 6])
          .fetch_or(std::uint64_t{1} << (index & 63u), std::memory_order_relaxed);
        if ((index >> 6) >= sWordsUsed) {
          sWordsUsed = (index >> 6) + 1u;
        }
      }
    }

    inline void Clear(
      const void* const object
    ) noexcept
    {
      if (Test(object)) {
        const std::size_t index = Index(object);
        (void)std::atomic_ref<std::uint64_t>(sWords.load(std::memory_order_relaxed)[index >> 6])
          .fetch_and(~(std::uint64_t{1} << (index & 63u)), std::memory_order_relaxed);
      }
    }

    /**
     * Any thread: the bits may name freed tables.
     */
    inline void Invalidate() noexcept
    {
      sValid.store(false, std::memory_order_relaxed);
    }

    /**
     * At the start of a sim collection with the side marks and lists.
     */
    void Begin() noexcept
    {
      sActive = moho::lua_GcLeafSkip;
      if (!sActive) {
        return;
      }
      if (sWords.load(std::memory_order_relaxed) == nullptr) {
        std::size_t bytes = 0;
        lua::ArenaUsedRange(sBase, bytes);
        auto* const words = static_cast<std::uint64_t*>(lua::LargeBufferAllocate(kBits / 8u)); // zeroed, never freed
        if (words == nullptr) {
          sActive = false;
          return;
        }
        sWords.store(words, std::memory_order_release);
      }
      if (!sValid.exchange(true, std::memory_order_relaxed)) {
        ZeroUsed();
        sMetatable = nullptr;
      }
      sCandidates = {};
      sSkipped = 0;
      sSet = 0;
    }

    /**
     * A non-weak table whose traversal found nothing to list.
     */
    inline void NoteEmpty(
      const Table* const h
    ) noexcept
    {
      if (!sActive) {
        return;
      }
      const Table* const metatable = h->metatable;
      if (metatable == sMetatable) {
        Set(h);
        ++sSet;
      }
      Candidate* smallest = &sCandidates[0];
      for (Candidate& candidate : sCandidates) {
        if (candidate.metatable == metatable || candidate.metatable == nullptr) {
          candidate.metatable = metatable;
          ++candidate.tables;
          return;
        }
        if (candidate.tables < smallest->tables) {
          smallest = &candidate;
        }
      }
      smallest->metatable = metatable; // space-saving count: a frequent one cannot be crowded out
      ++smallest->tables;
    }

    /**
     * At the end of the mark: the metatable for the next collection is the one most such tables
     * share; if it changes, every bit is dropped.
     */
    void End() noexcept
    {
      if (!sActive) {
        return;
      }
      sActive = false;
      // The tables skipped this collection count for the current metatable: they were not traversed.
      std::uint64_t currentTables = sSkipped;
      for (const Candidate& candidate : sCandidates) {
        if (candidate.metatable == sMetatable) {
          currentTables += candidate.tables;
        }
      }
      const Candidate* best = nullptr;
      for (const Candidate& candidate : sCandidates) {
        if (
          candidate.metatable != nullptr && candidate.metatable != sMetatable && candidate.tables > currentTables &&
          (best == nullptr || candidate.tables > best->tables)
        ) {
          best = &candidate;
        }
      }
      if (best != nullptr && (sMetatable == nullptr || best->tables > currentTables + 4096u)) {
        ZeroUsed();
        sMetatable = best->metatable;
      }
    }
#else
    inline bool sActive = false;
    inline const Table* sMetatable = nullptr;
    inline std::uint64_t sSkipped = 0;
    [[nodiscard]] inline bool Test(
      const void* const
    ) noexcept
    {
      return false;
    }
    inline void Clear(
      const void* const
    ) noexcept
    {}
    inline void Invalidate() noexcept {}
    inline void Begin() noexcept {}
    inline void NoteEmpty(
      const Table* const
    ) noexcept
    {}
    inline void End() noexcept {}
#endif
  } // namespace leaf

  /**
   * Added in our engine implementation (`lua_GcCleanLists`, with the side marks): what a table's
   * traversal does with its slots, kept as a list beside the heap, so that a table nobody wrote since
   * its last traversal is traversed from the list instead of from its array and hash nodes.
   *
   * The list holds, in the order the slot walk performs them, every operation of that walk: mark a
   * string, mark (and maybe gray) another object, note a node whose key was removed. Replaying it
   * performs exactly those operations in exactly that order, so the gray list, and with it the order
   * in which threads are traversed (and their stacks trimmed, which allocates), is unchanged. A
   * table's own metatable and its weak mode are still read every time; a weak table is never listed.
   *
   * `Table::gcFlags` bit 0 is set by every store into a table's slots or metatable
   * (`LuaTableWritten`), and by `luaH_new`; bits 1..7 name the list buffer the table's offset
   * (`gcListLow`/`gcListHigh`, 24 bits) points into. Each listed collection writes a new buffer
   * (the replayed lists are copied, the others recorded from their slots) in traversal order, so
   * the next collection reads it nearly front to back. A table without collectable slots gets no
   * buffer space at all (kEmpty). `lua_GcCleanListsCheck` compares each replayed list with a walk
   * of the table's slots.
   */
  namespace lists
  {
#if INTPTR_MAX != INT32_MAX // lua_GcCleanLists
    constexpr std::uint32_t kInvalid = 0xFFFFFFu;
    constexpr std::uint32_t kEmpty = 0xFFFFFEu;
    constexpr std::uint32_t kMaxOffset = 0xFFFFFDu;
    /**
     * An entry is a value's 32 pointer bits (8-aligned) with its kind in the low 3 bits: what the
     * value's tag says, so graying it needs no read of the object.
     */
    constexpr std::uint32_t kString = 0u;
    constexpr std::uint32_t kTable = 1u;
    constexpr std::uint32_t kClosure = 2u; // C or Lua: both keep gclist at cl.c.gclist
    constexpr std::uint32_t kThread = 3u;
    constexpr std::uint32_t kOther = 4u; // userdata (its metatable is read) and anything else
    constexpr std::uint32_t kRemoved = 7u;

    [[nodiscard]] constexpr std::uint32_t KindOf(
      const int tt
    ) noexcept
    {
      switch (tt) {
      case LUA_TSTRING:
        return kString;
      case LUA_TTABLE:
        return kTable;
      case LUA_CFUNCTION:
      case LUA_TFUNCTION:
        return kClosure;
      case LUA_TTHREAD:
        return kThread;
      default:
        return kOther;
      }
    }
    constexpr lu_byte kDirty = 1u;

    inline bool sActive = false; // this collection replays and records (sim thread, with the side marks)
    inline bool sCheck = false;
    inline bool sPrefetchGray = true; // lua_GcCleanListsPrefetch, read at Begin
    inline bool sLookAhead = false;   // lua_GcReplayLookAhead, read at Begin
    inline lu_byte sGeneration = 0; // of sCurrent; 0: no buffer yet
    inline std::atomic<bool> sStale{false};   // a collection that kept no lists went between
    inline const global_State* sOf = nullptr; // the heap of the last collection that kept lists
    inline lu_byte sNextGeneration = 0;
    using Buffer = std::vector<std::uint32_t, lua::LargeBufferAllocator<std::uint32_t>>;
    inline Buffer sCurrent;
    inline Buffer sNext;
    /**
     * A clean table's list stays where it is, and new lists are appended to sCurrent; only when more
     * than half of sCurrent is garbage (lists of tables since written or freed) does a collection
     * copy every list it uses into sNext, in traversal order, under a new generation.
     */
    inline bool sCompacting = false;
    inline std::size_t sLive = 0;     // entries the running collection's tables use
    inline std::size_t sLiveLast = 0; // the same for the last collection

    [[nodiscard]] inline Buffer& Out() noexcept
    {
      return sCompacting ? sNext : sCurrent;
    }
    struct Counts
    {
      std::uint64_t replayed = 0, recorded = 0, empty = 0, entries = 0, mismatches = 0;
    };
    inline Counts sCounts;
    inline long sReported = 0;
    inline long sCollection = 0;
    /**
     * Check mode: tables replayed with no list, by metatable (for the leaf-skip measurement).
     */
    inline std::unordered_map<const Table*, std::uint64_t> sLeafMetatables;
    inline const Table* sDefaultMetatable = nullptr;
    /**
     * Check mode: a hash of everything in a table's slots (numbers included), by table.
     */
    inline std::unordered_map<const Table*, std::uint64_t> sContent;
    inline std::uint64_t sContentChanged = 0;

    [[nodiscard]] inline std::uint32_t Offset(
      const Table* const h
    ) noexcept
    {
      return static_cast<std::uint32_t>(h->gcListLow) | (static_cast<std::uint32_t>(h->gcListHigh) << 8);
    }

    inline void SetList(
      Table* const h,
      const std::uint32_t offset
    ) noexcept
    {
      h->gcListLow = static_cast<lu_byte>(offset & 0xFFu);
      h->gcListHigh = static_cast<std::uint16_t>(offset >> 8);
      h->gcFlags = static_cast<lu_byte>(sNextGeneration << 1); // clean, listed in the new buffer; clears bit 7
    }

    [[nodiscard]] inline std::uint32_t Encode(
      const void* const pointer,
      const std::uint32_t tag
    ) noexcept
    {
      return lua::PointerBits(pointer) | tag;
    }

    /**
     * The slot walk's operations on a table that is not weak, in its order.
     */
    template <class Op>
    inline void ForEachOp(
      Table* const h,
      Op&& op
    )
    {
      for (int index = h->sizearray; index != 0; --index) {
        const TObject& slot = h->array[index - 1];
        if (slot.tt >= LUA_TSTRING && slot.value.p != nullptr) {
          op(Encode(slot.value.p, KindOf(slot.tt)));
        }
      }
      for (int index = 1 << h->lsizenode; index != 0; --index) {
        Node* const node = &h->node[index - 1];
        if (node->i_val.tt != LUA_TNIL) {
          const int keyTag = node->KeyTag();
          if (keyTag >= LUA_TSTRING && node->KeyValue().p != nullptr) {
            op(Encode(node->KeyValue().p, KindOf(keyTag)));
          }
          if (node->i_val.tt >= LUA_TSTRING && node->i_val.value.p != nullptr) {
            op(Encode(node->i_val.value.p, KindOf(node->i_val.tt)));
          }
        } else if (node->KeyTag() >= LUA_TSTRING) {
          op(Encode(node, kRemoved));
        }
      }
    }

    /**
     * Check mode: a child lua_GcLeafSkip did not traverse must have had nothing to do.
     */
    void CheckLeaf(
      Table* const h
    )
    {
      std::size_t ops = 0;
      ForEachOp(h, [&ops](const std::uint32_t) {
        ++ops;
      });
      if ((h->gcFlags & 1u) == 0u && static_cast<const Table*>(h->metatable) == leaf::sMetatable && ops == 0u) {
        return;
      }
      ++sCounts.mismatches;
      if (++sReported <= 100) {
        scfa::Warnf(
          "[GCLISTS] collection %ld: table %p skipped as a leaf but written %d, metatable %s, %zu operations",
          sCollection,
          static_cast<void*>(h),
          h->gcFlags & 1,
          static_cast<const Table*>(h->metatable) == leaf::sMetatable ? "the leaf one" : "another",
          ops
        );
      }
    }

    /**
     * One operation, as the slot walk performs it (MarkValue / the removed-key note).
     */
    inline void Run(
      GCState* const st,
      const std::uint32_t entry
    )
    {
      void* const pointer = lua::PointerFromBits(entry & ~7u);
      auto* const object = static_cast<GCObject*>(pointer);
      switch (entry & 7u) {
      case kString:
        (void)TestAndSet(object);
        break;
      case kTable: // Gray's cases, without reading the type from the object
        if (TestAndSet(object)) {
          if (leaf::sActive && leaf::Test(object) && MarkedInRange(valtogco(const_cast<Table*>(leaf::sMetatable)))) {
            ++leaf::sSkipped; // lua_GcLeafSkip: its traversal would push and change nothing
            if (sCheck) {
              CheckLeaf(&object->h);
            }
            break;
          }
          object->h.gclist = st->tmark;
          st->tmark = object;
        }
        break;
      case kClosure:
        if (TestAndSet(object)) {
          object->cl.c.gclist = st->tmark;
          st->tmark = object;
        }
        break;
      case kThread:
        if (TestAndSet(object)) {
          object->th.gclist = st->tmark;
          st->tmark = object;
        }
        break;
      case kRemoved:
        tRemovedKeyNodes.push_back(static_cast<Node*>(pointer));
        break;
      default:
        if (TestAndSet(object)) {
          Gray(st, object);
        }
        break;
      }
    }

    /**
     * The bitmap's fields, read once per replayed table (lua_GcReplayKernel).
     */
    struct Marks
    {
      std::uintptr_t base;
      std::size_t count;
      std::uint64_t* words;
      std::uintptr_t bias; // lua::gArenaBias: an entry's address is bias + (entry & ~7)
    };

    [[nodiscard]] inline Marks CurrentMarks() noexcept
    {
      return Marks{sBase, sBits, sWords.data(), lua::gArenaBias};
    }

    /**
     * Added in our engine implementation (`lua_GcReplayKernel`): `Run` for one entry with the bitmap in locals and the
     * mark tested and set here, so the common entries (strings, tables, closures, threads) cost no call.
     */
    [[gnu::always_inline]] inline void RunFast(
      GCState* const st,
      const std::uint32_t entry,
      const Marks& marks
    )
    {
      const std::uint32_t kind = entry & 7u;
      if (kind > kThread) [[unlikely]] { // kOther, kRemoved
        Run(st, entry);
        return;
      }
      const std::uintptr_t address = marks.bias + (entry & ~7u);
      const std::size_t index = (address - marks.base) >> 4;
      if (index >= marks.count) [[unlikely]] {
        Run(st, entry);
        return;
      }
      std::uint64_t& word = marks.words[index >> 6];
      const std::uint64_t bit = std::uint64_t{1} << (index & 63u);
      if (kind == kString) {
        word |= bit; // a string only gets its mark: set it without testing (the same bit either way)
        return;
      }
      if ((word & bit) != 0u) {
        return; // marked already: Run does nothing for these kinds either
      }
      word |= bit;
      auto* const object = reinterpret_cast<GCObject*>(address);
      switch (kind) {
      case kTable:
        if (leaf::sActive && leaf::Test(object) && MarkedInRange(valtogco(const_cast<Table*>(leaf::sMetatable)))) {
          ++leaf::sSkipped; // lua_GcLeafSkip, as in Run
          if (sCheck) {
            CheckLeaf(&object->h);
          }
          return;
        }
        object->h.gclist = st->tmark;
        st->tmark = object;
        return;
      case kClosure:
        object->cl.c.gclist = st->tmark;
        st->tmark = object;
        return;
      default: // kThread
        object->th.gclist = st->tmark;
        st->tmark = object;
        return;
      }
    }

    /**
     * Any thread: that collection may have emptied weak slots without a word to the tables' lists.
     */
    inline void Invalidate() noexcept
    {
      sStale.store(true, std::memory_order_relaxed);
    }

    void Begin(
      const global_State* const g
    ) noexcept
    {
      sActive = moho::lua_GcCleanLists;
      if (!sActive) {
        return;
      }
      sCheck = moho::lua_GcCleanListsCheck;
      sPrefetchGray = moho::lua_GcCleanListsPrefetch;
      sLookAhead = moho::lua_GcReplayLookAhead;
      const bool another = std::exchange(sOf, g) != g; // whose tables may name a generation that has come round again
      const bool stale = sStale.exchange(false, std::memory_order_relaxed) || another;
      sCompacting = stale || sGeneration == 0u || sCurrent.size() > 2u * sLiveLast + 65536u;
      if (sCompacting) {
        sNextGeneration = static_cast<lu_byte>(sGeneration % kTableListBuffers + 1u);
        sNext.clear();
        sNext.reserve(sLiveLast + sLiveLast / 8u + 4096u);
      } else {
        sNextGeneration = sGeneration;
      }
      if (stale) {
        sGeneration = 0; // no table's list counts: each is recorded from its slots
      }
      sLive = 0;
      sCounts = Counts{};
      ++sCollection;
    }

    /**
     * After the mark: the new buffer becomes the current one.
     */
    void End() noexcept
    {
      if (!sActive) {
        return;
      }
      if (sCompacting) {
        sCurrent.swap(sNext);
        Buffer().swap(sNext); // the old buffer is not needed until the next compaction: give its memory back
        sGeneration = sNextGeneration;
      }
      sLiveLast = sLive;
      sActive = false;
      if (sCheck && sCollection % 25 == 1 && !sLeafMetatables.empty()) {
        std::vector<std::pair<std::uint64_t, const Table*>> byCount;
        for (const auto& [metatable, tables] : sLeafMetatables) {
          byCount.emplace_back(tables, metatable);
        }
        std::sort(byCount.rbegin(), byCount.rend()); // host order only: a log line
        char line[512];
        int used =
          std::snprintf(line, sizeof(line), "[GCLISTS] collection %ld: no-list tables by metatable:", sCollection);
        for (std::size_t index = 0; index < byCount.size() && index < 6u && used > 0 && used < 400; ++index) {
          used += std::snprintf(
            line + used,
            sizeof(line) - static_cast<std::size_t>(used),
            " %p=%llu%s",
            static_cast<const void*>(byCount[index].second),
            static_cast<unsigned long long>(byCount[index].first),
            byCount[index].second == sDefaultMetatable ? "(default)" : ""
          );
        }
        scfa::Logf("%s (of %zu metatables)", line, byCount.size());
      }
      sLeafMetatables.clear();
      if (lua::GcTimer::Current() != nullptr) { // SCFA_LUAGC_TIMING: what the replay did this collection
        scfa::Logf(
          "[LUAGC-L] replayed=%llu recorded=%llu empty=%llu entries=%llu leafskipped=%llu kernel=%d",
          static_cast<unsigned long long>(sCounts.replayed),
          static_cast<unsigned long long>(sCounts.recorded),
          static_cast<unsigned long long>(sCounts.empty),
          static_cast<unsigned long long>(sCounts.entries),
          static_cast<unsigned long long>(leaf::sSkipped),
          moho::lua_GcReplayKernel ? 1 : 0
        );
      }
      if (sCheck && (sCounts.mismatches != 0u || sCollection % 25 == 1)) {
        scfa::Logf(
          "[GCLISTS] collection %ld: replayed %llu, recorded %llu, empty %llu, entries %llu, mismatches %llu, "
          "changed unmarked %llu, leaf skipped %llu",
          sCollection,
          static_cast<unsigned long long>(sCounts.replayed),
          static_cast<unsigned long long>(sCounts.recorded),
          static_cast<unsigned long long>(sCounts.empty),
          static_cast<unsigned long long>(sCurrent.size()),
          static_cast<unsigned long long>(sCounts.mismatches),
          static_cast<unsigned long long>(sContentChanged),
          static_cast<unsigned long long>(leaf::sSkipped)
        );
      }
    }

    /**
     * A removed-key node whose key the last collection found dead (ForgetDeadRemovedKeys) is no
     * longer one: the slot walk skips it, and so does the replay. Nothing else changes a listed table.
     */
    [[nodiscard]] inline bool StillRemoved(
      const std::uint32_t entry
    ) noexcept
    {
      return static_cast<const Node*>(lua::PointerFromBits(entry & ~7u))->KeyTag() >= LUA_TSTRING;
    }

    [[nodiscard]] inline std::uint64_t ContentHash(
      const Table* const h
    ) noexcept
    {
      std::uint64_t hash = 0x12345u;
      const auto mix = [&hash](const void* const data, const std::size_t bytes) {
        const auto* const p = static_cast<const unsigned char*>(data);
        for (std::size_t i = 0; i < bytes; ++i) {
          hash = (hash ^ p[i]) * 0x100000001B3ull;
        }
      };
      const Table* const metatable = h->metatable;
      mix(&metatable, sizeof(metatable));
      mix(&h->sizearray, sizeof(h->sizearray));
      mix(&h->lsizenode, sizeof(h->lsizenode));
      // A nil slot's payload bits mean nothing; the shared empty node (`g->dummynode`) of every table
      // without a hash part even has its key bits rewritten by `newkey` before a rehash.
      for (int index = 0; index < h->sizearray; ++index) {
        const TObject& slot = h->array[index];
        if (slot.tt == LUA_TNIL) {
          mix(&slot.tt, sizeof(slot.tt));
        } else {
          mix(&slot, sizeof(slot));
        }
      }
      for (int index = 0; index < (1 << h->lsizenode); ++index) {
        const Node& node = h->node[index];
        const int keyTag = node.KeyTag();
        if (node.i_val.tt == LUA_TNIL) {
          continue; // free, dead, or a removed key (whose key the collector may kill: ForgetDeadRemovedKeys)
        }
        mix(&keyTag, sizeof(keyTag));
        mix(&node.KeyValue(), sizeof(node.KeyValue()));
        mix(&node.i_val, sizeof(node.i_val));
      }
      return hash;
    }

    /**
     * Check mode: a table taken as unwritten whose slots changed anyway (numbers too).
     */
    void CheckContent(
      const Table* const h,
      const bool clean
    )
    {
      const std::uint64_t hash = ContentHash(h);
      const auto found = sContent.find(h);
      if (clean && found != sContent.end() && found->second != hash) {
        ++sContentChanged;
        if (++sReported <= 100) {
          scfa::Warnf(
            "[GCLISTS] collection %ld: table %p (array %d, nodes %d) changed without LuaTableWritten",
            sCollection,
            static_cast<const void*>(h),
            h->sizearray,
            1 << h->lsizenode
          );
        }
      }
      sContent[h] = hash;
    }

    void CheckReplay(
      Table* const h,
      const std::uint32_t* const entries,
      const std::uint32_t count
    )
    {
      CheckContent(h, true);
      std::vector<std::uint32_t> listed;
      for (std::uint32_t index = 0; index < count; ++index) {
        if ((entries[index] & 7u) != kRemoved || StillRemoved(entries[index])) {
          listed.push_back(entries[index]);
        }
      }
      std::vector<std::uint32_t> slots;
      ForEachOp(h, [&](const std::uint32_t entry) {
        slots.push_back(entry);
      });
      if (listed == slots) {
        return;
      }
      ++sCounts.mismatches;
      if (++sReported <= 100) {
        scfa::Warnf(
          "[GCLISTS] collection %ld: table %p written without LuaTableWritten: list %zu operations, slots %zu",
          sCollection,
          static_cast<void*>(h),
          listed.size(),
          slots.size()
        );
      }
    }

    /**
     * Traverses a table that is not weak from its list, or from its slots while recording one.
     */
    void Traverse(
      GCState* const st,
      Table* const h
    )
    {
      const lu_byte flags = h->gcFlags;
      const std::uint32_t offset = Offset(h);
      if (
        (flags & kDirty) == 0u && ((flags >> 1) & kTableListBuffers) == sGeneration && sGeneration != 0u &&
        offset != kInvalid
      ) {
        if (offset == kEmpty) {
          ++sCounts.empty;
          if (sCheck) {
            CheckReplay(h, nullptr, 0u);
            ++sLeafMetatables[static_cast<const Table*>(h->metatable)];
          }
          SetList(h, kEmpty);
          leaf::NoteEmpty(h);
          return;
        }
        const std::uint32_t count = offset < sCurrent.size() ? sCurrent[offset] : 0u;
        if (offset + std::size_t{1} + count <= sCurrent.size()) {
          std::uint32_t* const entries = sCurrent.data() + offset + 1u;
          ++sCounts.replayed;
          sCounts.entries += count;
          if (sCheck) {
            CheckReplay(h, entries, count);
          }
          // Compacting: copied into the new buffer. Otherwise in place, rewritten only if a removed
          // key was found dead since (kept <= index, so the rewrite never passes the read).
          Buffer& out = sNext;
          const std::size_t newOffset = sCompacting ? out.size() : offset;
          if (sCompacting) {
            out.push_back(0u);
          }
          std::uint32_t kept = 0;
          constexpr std::uint32_t kAhead = 8u;
          const bool kernel = moho::lua_GcReplayKernel;
          // Read once per table: the loop's stores (mark words, gray links, entries) may alias these globals,
          // so the compiler reloaded them for every entry.
          const bool compacting = sCompacting;
          const bool prefetchGray = sPrefetchGray;
          const Marks marks = CurrentMarks();
          const auto lookAhead = [&marks, prefetchGray](const std::uint32_t ahead) {
            // The bit of the entry kAhead further on, and, for a child this replay will gray, its
            // header (the gray link is stored there and the pop reads it soon after).
            const std::uint32_t kind = ahead & 7u;
            if (kind == kRemoved) {
              return;
            }
            const std::uint32_t bits = ahead & ~7u;
            if (bits == 0u) {
              return;
            }
            const std::uintptr_t address = marks.bias + bits;
            const std::size_t bit = (address - marks.base) >> 4;
            const bool grayKind = prefetchGray && kind >= kTable && kind <= kThread;
            if (bit < marks.count) {
              const std::uint64_t* const word = &marks.words[bit >> 6];
              __builtin_prefetch(word);
              if (grayKind && (*word & (std::uint64_t{1} << (bit & 63u))) == 0u) {
                __builtin_prefetch(reinterpret_cast<const void*>(address), 1);
              }
            } else if (grayKind) {
              __builtin_prefetch(reinterpret_cast<const void*>(address), 1);
            }
          };
          const std::uint32_t lookEnd = sLookAhead && count > kAhead ? count - kAhead : 0u;
          if (kernel && !compacting) {
            // The common case: the list is rewritten in place only after a removed key was dropped.
            for (std::uint32_t index = 0; index < count; ++index) {
              if (index < lookEnd) {
                lookAhead(entries[index + kAhead]);
              }
              const std::uint32_t entry = entries[index];
              if ((entry & 7u) == kRemoved && !StillRemoved(entry)) {
                continue;
              }
              RunFast(st, entry, marks);
              if (kept != index) {
                entries[kept] = entry;
              }
              ++kept;
            }
          } else {
            for (std::uint32_t index = 0; index < count; ++index) {
              if (index < lookEnd) {
                lookAhead(entries[index + kAhead]);
              }
              const std::uint32_t entry = entries[index];
              if ((entry & 7u) == kRemoved && !StillRemoved(entry)) {
                continue;
              }
              if (kernel) {
                RunFast(st, entry, marks);
              } else {
                Run(st, entry);
              }
              if (compacting) {
                out.push_back(entry);
              } else if (kept != index) {
                entries[kept] = entry;
              }
              ++kept;
            }
          }
          if (kept == 0u) {
            if (sCompacting) {
              out.pop_back();
            }
            SetList(h, kEmpty);
            leaf::NoteEmpty(h);
          } else if (newOffset <= kMaxOffset) {
            (sCompacting ? out[newOffset] : sCurrent[offset]) = kept;
            sLive += kept + 1u;
            SetList(h, static_cast<std::uint32_t>(newOffset));
          } else {
            h->gcFlags |= kDirty; // buffer full: from the slots next time
          }
          return;
        }
        // An offset past the buffer cannot happen; walk the slots.
      }

      Buffer& out = Out();
      const std::size_t newOffset = out.size();
      ++sCounts.recorded;
      if (sCheck) {
        CheckContent(h, false);
      }
      out.push_back(0u);
      ForEachOp(h, [st, &out](const std::uint32_t entry) {
        Run(st, entry);
        out.push_back(entry);
      });
      const std::size_t count = out.size() - newOffset - 1u;
      if (count == 0u) {
        out.pop_back();
        SetList(h, kEmpty);
        leaf::NoteEmpty(h);
      } else if (newOffset <= kMaxOffset) {
        out[newOffset] = static_cast<std::uint32_t>(count);
        sLive += count + 1u;
        SetList(h, static_cast<std::uint32_t>(newOffset));
      } else {
        h->gcFlags |= kDirty;
      }
    }
#else
    inline bool sActive = false;
    inline const Table* sDefaultMetatable = nullptr;
    inline void Invalidate() noexcept {}
    inline void Begin(
      const global_State* const
    ) noexcept
    {}
    inline void End() noexcept {}
    inline void Traverse(
      GCState* const,
      Table* const
    )
    {}
#endif
  } // namespace lists

  /**
   * Any thread, before a sweep without the side marks: what they keep by table no longer describes the heap.
   */
  inline void Invalidate() noexcept
  {
    lists::Invalidate();
    leaf::Invalidate();
  }

  /**
   * `traversetable`.
   */
  void TraverseTable(
    GCState* const st,
    Table* const h
  )
  {
    constexpr int kLuaTagMethodMode = 2; // see traversetable

    Table* const metatable = h->metatable;
    bool weakkey = false;
    bool weakvalue = false;
    if (TestAndSet(valtogco(metatable))) {
      Gray(st, valtogco(metatable));
    }

    if ((metatable->flags & 4) == 0 && sKeepWeakTablesOf.load(std::memory_order_relaxed) != st->g) {
      const TObject* const mode = luaT_gettm(metatable, kLuaTagMethodMode, st->g->tmname[kLuaTagMethodMode]);
      if (mode != nullptr && mode->tt == LUA_TSTRING) {
        const char* const modeText = static_cast<TString*>(mode->value.p)->str;
        weakkey = std::strchr(modeText, 'k') != nullptr;
        weakvalue = std::strchr(modeText, 'v') != nullptr;
      }
    }

    if (weakkey || weakvalue) {
      h->marked &= static_cast<lu_byte>(~0x6u);
      if (weakkey) {
        h->marked |= 0x2u;
      }
      if (weakvalue) {
        h->marked |= 0x4u;
      }

      GCObject** const weaklist = weakkey ? (weakvalue ? &st->wkv : &st->wk) : &st->wv;
      h->gclist = *weaklist;
      *weaklist = valtogco(h);
      h->gcFlags |= 1u;          // lua_GcCleanLists: never listed while weak
      leaf::Clear(h);            // lua_GcLeafSkip: nor skipped
    } else if (lists::sActive) { // lua_GcCleanLists
      lists::Traverse(st, h);
      return;
    }

    // As lua_GcPrefetch in traversetable, except that what a child needs is its bit, not its header.
    constexpr int kPrefetchAhead = 8;
    const bool prefetch = moho::lua_GcPrefetch;

    if (!weakvalue) {
      for (int index = h->sizearray; index != 0; --index) {
        if (prefetch && index > kPrefetchAhead) {
          const TObject& ahead = h->array[index - 1 - kPrefetchAhead];
          if (ahead.tt >= LUA_TSTRING) {
            PrefetchBit(static_cast<const GCObject*>(ahead.value.p));
          }
        }
        MarkValue(st, h->array[index - 1]);
      }
    }

    for (int index = 1 << h->lsizenode; index != 0; --index) {
      if (prefetch && index > kPrefetchAhead) {
        const Node& ahead = h->node[index - 1 - kPrefetchAhead];
        if (ahead.i_val.tt != LUA_TNIL) {
          if (!weakkey && ahead.KeyTag() >= LUA_TSTRING) {
            PrefetchBit(static_cast<const GCObject*>(ahead.KeyValue().p));
          }
          if (!weakvalue && ahead.i_val.tt >= LUA_TSTRING) {
            PrefetchBit(static_cast<const GCObject*>(ahead.i_val.value.p));
          }
        }
      }
      Node* const node = &h->node[index - 1];
      if (node->i_val.tt != LUA_TNIL) {
        if (!weakkey) {
          MarkValue(st, node->Key());
        }
        if (!weakvalue) {
          MarkValue(st, node->i_val);
        }
      } else if (node->KeyTag() >= LUA_TSTRING) {
        tRemovedKeyNodes.push_back(node);
      }
    }
  }

  /**
   * `traverseproto`.
   */
  void TraverseProto(
    GCState* const st,
    Proto* const f
  )
  {
    (void)TestAndSet(valtogco(f->source));
    for (int index = 0; index < f->sizek; ++index) {
      const TObject& constant = f->k[index];
      if (constant.tt == LUA_TSTRING) {
        (void)TestAndSet(static_cast<GCObject*>(constant.value.p));
      }
    }
    for (int index = 0; index < f->sizeupvalues; ++index) {
      (void)TestAndSet(valtogco(f->upvalues[index]));
    }
    for (int index = 0; index < f->sizep; ++index) {
      Proto* const nested = f->p[index];
      if (TestAndSet(valtogco(nested))) {
        Gray(st, valtogco(nested));
      }
    }
    for (int index = 0; index < f->sizelocvars; ++index) {
      TString* const varname = f->locvars[index].varname;
      const auto nameBits = reinterpret_cast<std::uintptr_t>(varname);
      if (nameBits < 0x00100000u || (nameBits & 3u) != 0u) {
        continue; // as traverseproto (its [LOCVARBAD] probe stays there)
      }
      (void)TestAndSet(valtogco(varname));
    }
  }

  /**
   * `traversecclosure`.
   */
  void TraverseCClosure(
    GCState* const st,
    CClosure* const cl
  )
  {
    for (int index = 0; index < cl->nupvalues; ++index) {
      MarkValue(st, cl->upvalue[index]);
    }
  }

  /**
   * `traverselclosure`; upvalues keep their header mark (see above).
   */
  void TraverseLClosure(
    GCState* const st,
    LClosure* const cl
  )
  {
    MarkValue(st, cl->g);
    if (cl->p != nullptr && TestAndSet(valtogco(cl->p))) {
      Gray(st, valtogco(cl->p));
    }
    for (int index = 0; index < cl->nupvalues; ++index) {
      UpVal* const upvalue = cl->upvals[index];
      if (upvalue != nullptr && upvalue->marked == 0) {
        MarkValue(st, upvalue->value);
        upvalue->marked = 1u;
      } else if (upvalue != nullptr && NamedUpvalues::IsOpen(upvalue)) {
        st->named->Note(upvalue);
      }
    }
  }

  /**
   * `traversestack`, stack trim included.
   */
  void TraverseStack(
    lua_State* const L1,
    GCState* const st
  )
  {
    MarkValue(st, L1->_gt);

    CallInfo* const baseCi = L1->base_ci;
    CallInfo* const currentCi = L1->ci;
    TObject* lim = L1->top;
    for (CallInfo* ci = baseCi; ci <= currentCi; ++ci) {
      if (lim < ci->top) {
        lim = ci->top;
      }
    }
    for (TObject* object = L1->stack; object < L1->top; ++object) {
      MarkValue(st, *object);
    }
    for (TObject* object = L1->top; object <= lim; ++object) {
      object->tt = LUA_TNIL;
      object->value.p = nullptr;
    }
    ShrinkThreadStacksIfSparse(lim, L1);
  }

  /**
   * Added in our engine implementation (`lua_GcRootPrefetch`): the walk over the root LuaState's
   * LuaObjects reads each node, then the object it holds (its mark, and its header when it is not a
   * string). A second pointer runs `kAhead` nodes in front along the same list and asks for the object
   * held there, so those reads overlap instead of following one another. The walk itself is the list's
   * own, in its order: the same marks in the same order.
   *
   * (A copy of the last walk's nodes to ask for nodes ahead was tried and dropped: about 375,000 links
   * per 70-tick interval for a list of about 75,000 nodes leave the copy out of step.)
   */
  namespace root_prefetch
  {
    constexpr std::size_t kAhead = 6u;

    /**
     * The last walk on this thread, for SCFA_LUAGC_TIMING (Report).
     */
    inline thread_local std::size_t tWalked = 0;
    inline thread_local long long tTicks = 0;
    inline thread_local bool tFresh = false;

    /**
     * Calls `mark(node)` for every LuaObject of `rootState` in list order, as the plain walk does.
     * `prefetchTarget(object, isString)` is called for the object held by the node `kAhead` places on.
     */
    template <class Mark, class PrefetchTarget>
    void Walk(
      LuaState* const rootState,
      Mark&& mark,
      PrefetchTarget&& prefetchTarget
    )
    {
      LuaObject* const tail = reinterpret_cast<LuaObject*>(&rootState->m_tailObject);
      const bool timing = lua::GcTimer::Current() != nullptr;
      const long long start = timing ? lua::GcTimer::Now() : 0;
      std::size_t walked = 0;
      if (!moho::lua_GcRootPrefetch) {
        for (LuaObject* node = rootState->m_headObject.m_next; node != tail; node = node->m_next) {
          mark(node);
          ++walked;
        }
      } else {
        LuaObject* ahead = rootState->m_headObject.m_next;
        for (std::size_t k = 0; k < kAhead && ahead != tail; ++k) {
          ahead = ahead->m_next;
        }
        for (LuaObject* node = rootState->m_headObject.m_next; node != tail; node = node->m_next) {
          if (ahead != tail) {
            const auto& held = ahead->m_object;
            if (held.tt >= LUA_TSTRING && held.value.p != nullptr) {
              prefetchTarget(static_cast<GCObject*>(held.value.p), held.tt == LUA_TSTRING);
            }
            ahead = ahead->m_next;
          }
          mark(node);
          ++walked;
        }
      }
      tWalked = walked;
      tTicks = timing ? lua::GcTimer::Now() - start : 0;
      tFresh = true;
    }

    /**
     * SCFA_LUAGC_TIMING: one line about the last root walk on this thread.
     */
    inline void Report() noexcept
    {
      if (lua::GcTimer::Current() == nullptr || !tFresh) {
        return;
      }
      tFresh = false;
      scfa::Logf(
        "[LUAGC-R] prefetch=%d walked=%zu walk=%.3f",
        moho::lua_GcRootPrefetch ? 1 : 0,
        tWalked,
        lua::GcTimer::TicksToMs(tTicks)
      );
    }
  } // namespace root_prefetch

  /**
   * `LuaPlusGCFunction`: the root LuaState's LuaObjects.
   */
  void MarkLuaPlusObjects(
    GCState* const st
  )
  {
    if (st == nullptr || st->L == nullptr) {
      return;
    }
    auto* const state = static_cast<LuaState*>(st->L->stateUserData);
    if (state == nullptr || state != state->m_rootState) {
      return;
    }
    root_prefetch::Walk(state, [st](LuaObject* const node) {
      MarkValue(st, node->m_object);
    }, [](GCObject* const object, const bool isString) {
      PrefetchBit(object);
      if (!isString) {
        __builtin_prefetch(object);
      }
    });
  }

  /**
   * `propagatemarks`.
   */
  void Propagate(
    GCState* const st
  )
  {
    const bool prefetchNext = moho::lua_GcGrayPrefetch;
    while (st->tmark != nullptr) {
      GCObject* const current = st->tmark;
      switch (current->gch.tt) {
      case LUA_TTABLE:
        st->tmark = current->h.gclist;
        if (prefetchNext && st->tmark != nullptr) {
          // lua_GcGrayPrefetch: the object below on the gray stack is popped next unless this
          // traversal pushes; its header is on its way meanwhile.
          __builtin_prefetch(st->tmark);
        }
        TraverseTable(st, &current->h);
        break;
      case LUA_CFUNCTION:
        st->tmark = current->cl.c.gclist;
        TraverseCClosure(st, &current->cl.c);
        break;
      case LUA_TFUNCTION:
        st->tmark = current->cl.c.gclist;
        TraverseLClosure(st, &current->cl.l);
        break;
      case LUA_TTHREAD:
        st->tmark = current->th.gclist;
        TraverseStack(&current->th, st);
        if (current->th.l_G->userGCFunction != nullptr) { // LuaPlusGCFunction (Begin checked)
          st->L = &current->th;
          MarkLuaPlusObjects(st);
        }
        break;
      case LUA_TPROTO:
        st->tmark = current->p.gclist;
        TraverseProto(st, &current->p);
        break;
      default:
        break;
      }
    }
  }

  /**
   * `markroot`.
   */
  void MarkRoot(
    GCState* const st,
    lua_State* const state
  )
  {
    global_State* const globalState = state->l_G;
    global_State* const gcGlobals = st->g;
    MarkValue(st, globalState->_defaultmeta);
    for (const TObject& slot : globalState->_defaultmetatypes) {
      MarkValue(st, slot);
    }
    MarkValue(st, globalState->_registry);
    TraverseStack(gcGlobals->mainthread, st);
    if (state != gcGlobals->mainthread) {
      MarkObject(st, valtogco(state));
    }
    if (globalState->userGCFunction != nullptr) {
      st->L = gcGlobals->mainthread;
      MarkLuaPlusObjects(st);
    }
  }

  /**
   * `cleartablekeys`: a string key is marked (kept), any other unmarked key goes.
   */
  void ClearTableKeys(
    GCObject* tableList
  )
  {
    for (; tableList != nullptr; tableList = static_cast<GCObject*>(tableList->h.gclist)) {
      Table* const table = &tableList->h;
      for (int nodeIndex = 1 << table->lsizenode; nodeIndex != 0; --nodeIndex) {
        Node& node = table->node[nodeIndex - 1];
        const LuaPlus::TObject keySlot = node.Key();
        if (keySlot.tt < LUA_TSTRING || keySlot.value.p == nullptr) {
          continue;
        }
        auto* const keyObject = static_cast<GCObject*>(keySlot.value.p);
        if (keySlot.tt == LUA_TSTRING) {
          (void)TestAndSet(keyObject);
        } else if (!Test(keyObject)) {
          node.i_val.tt = LUA_TNIL;
          node.SetKeyTag(LUA_TNONE);
        }
      }
    }
  }

  /**
   * `cleartablevalues`: a string value is marked (kept), any other unmarked value goes.
   */
  void ClearTableValues(
    GCObject* tableList
  )
  {
    for (; tableList != nullptr; tableList = static_cast<GCObject*>(tableList->h.gclist)) {
      Table* const table = &tableList->h;
      for (int arrayIndex = table->sizearray; arrayIndex != 0; --arrayIndex) {
        LuaPlus::TObject& valueSlot = table->array[arrayIndex - 1];
        if (valueSlot.tt < LUA_TSTRING || valueSlot.value.p == nullptr) {
          continue;
        }
        auto* const valueObject = static_cast<GCObject*>(valueSlot.value.p);
        if (valueSlot.tt == LUA_TSTRING) {
          (void)TestAndSet(valueObject);
        } else if (!Test(valueObject)) {
          valueSlot.tt = LUA_TNIL;
        }
      }
      for (int nodeIndex = 1 << table->lsizenode; nodeIndex != 0; --nodeIndex) {
        Node& node = table->node[nodeIndex - 1];
        LuaPlus::TObject& valueSlot = node.i_val;
        if (valueSlot.tt < LUA_TSTRING || valueSlot.value.p == nullptr) {
          continue;
        }
        auto* const valueObject = static_cast<GCObject*>(valueSlot.value.p);
        if (valueSlot.tt == LUA_TSTRING) {
          (void)TestAndSet(valueObject);
        } else if (!Test(valueObject)) {
          const bool hasCollectableKey = node.KeyTag() >= LUA_TSTRING;
          valueSlot.tt = LUA_TNIL;
          if (hasCollectableKey) {
            node.SetKeyTag(LUA_TNONE);
          }
        }
      }
    }
  }

  /**
   * `sweeplist(list, nullptr, state, 0)`: a survivor's header is written only if it carries bit 0.
   */
  int SweepList(
    GCObject** const listHeadLink,
    lua_State* const state
  )
  {
    GCObject** currentLink = listHeadLink;
    GCObject* current = *currentLink;
    int reclaimedCount = 0;
    const bool prefetch = moho::lua_GcPrefetch;
    while (current != nullptr) {
      if (prefetch) {
        __builtin_prefetch(current->gch.next);
      }
      const lu_byte markByte = current->gch.marked;
      if ((markByte & 0xF9u) != 0u || Test(current)) {
        if ((markByte & 1u) != 0u) {
          current->gch.marked = static_cast<lu_byte>(markByte & 0xFEu);
        }
        currentLink = &current->gch.next;
      } else {
        *currentLink = current->gch.next;
        ++reclaimedCount;
        leaf::Clear(current);
        freeobj(current, state);
      }
      current = *currentLink;
    }
    return reclaimedCount;
  }
} // namespace side_marks
} // extern "C++"

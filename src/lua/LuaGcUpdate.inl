// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Part of LuaObject.cpp, included from LuaObjectVm.inl: `lua_GcUpdate`.

/**
 * Added in our engine implementation (`lua_GcUpdate`, 64-bit, with sim workers or `lua_GcUpdateAlone`): a sim
 * collection brings the last collection's marks up to date instead of marking the heap again. The objects kept, set
 * aside for their finalizer and freed, their order, the weak-table entries cleared and the removed keys forgotten are
 * those of the full mark.
 *
 * Kept beside the heap between collections, for the one heap this names (`sHeap`):
 * - a mark bit per object, set for what the last collection kept through a reference;
 * - the edge lists: every strong reference a marked container held when it was last read (its default metatable left
 *   out, as that is a root);
 * - per object, its parent (the container or root it was marked through), its count (how often it stands in the lists
 *   of marked containers) and whether a LuaObject names it;
 * - the three object lists as arrays, the weak tables, and the slots `t[k] = nil` emptied whose key is an object.
 *
 * One collection:
 * 1. Containers that may have changed are read again: what the write hooks reported, every thread, and the functions
 *    that named an upvalue still open. Only the edges that differ from the old list change a count. A child whose edge
 *    to its parent is gone loses its parent; so do the children of roots that are gone and what was held for a
 *    finalizer. Of the LuaObjects only the new ones are read, those before `sMarker` in their list; the others tell
 *    when their value goes (LuaObjectLinks.h).
 * 2. What hangs below such a child loses its mark, and its list leaves the counts. A parent is always marked before its
 *    child, so parents never form a ring, and everything still marked hangs on a chain of references that exist now.
 *    Call that set K.
 * 3. An unmarked object with a count, or that a LuaObject names, is marked again. Those are found first, all of
 *    them, against K's counts alone; only then does marking go on from them and from the roots. They are all marked
 *    before anything is walked: a coroutine reached first would else become the parent of what it only has on its stack
 *    now, and all below that would lose its mark again when it goes on. The search in 6 prefers other parents as well.
 * 4. The weak-table clears, the userdata set aside and their marks, as the shipped mark orders them. After both
 *    markings `KeepDroppedValues` asks for locals of dropped coroutines that functions use. The sets of unit types,
 *    which die by the thousands, get no mark or count of their own (`HoldSet`), and finalized they go straight into the
 *    kept list, from where the next collection frees them without reading them.
 * 5. The sweep asks only what lost its mark, what is new and what its header kept: everything else is marked, and stays
 *    where it is. New survivors are linked in front and get their slots in the array, those gone leave holes. The
 *    collectors free what goes together, and `ArenaFreeGathered` leaves the allocator's free lists as one free after
 *    the other would. The memory for the freed addresses stands ready beside the heap: thousands of page faults in
 *    several threads at once would make them wait for each other.
 * 6. Between two collections a thread of its own (`sBackground`) finds a parent in K for what step 3 marked by count,
 *    and tidies the memory of the lists and arrays, piece by piece. The next collection takes over between two pieces,
 *    and leaves undone what is left. That can't change what is kept: without a parent, an object loses its mark in
 *    step 1 and gets it back in step 3.
 *
 * The threads of a round share surplus work. One without work for a while leaves, as whoever holds work also finishes
 * it; none yields its core, since a busy machine gives that to another program for a whole time slice, with the round
 * waiting for its end. Work that begins with a few objects and then grows can so be left with too few threads: whoever
 * notices ends the round, everybody puts what they hold into the pool, and the next round starts from there with all.
 *
 * Why step 3 finds all: an unmarked object that is reachable has a first unmarked one on its path from a root. A root
 * names that one, or a marked container does. If the container is in K, the count says so, and the object either lost
 * its mark in step 2 or was first named by a list read in step 1: both are asked. If not, it was walked in step 3.
 * Why the parent has to be in K: two objects marked by count could otherwise become each other's parents and stay for
 * ever.
 *
 * The sweep of the longest list, `rootgc`, can run after the step (`lua_GcSweepAfter`). The marks are final and what is
 * dead stays so, as nothing names it any more: the thread between two collections splits the list and gathers the dead
 * blocks while the sim goes on, and the sim's thread takes both over at the end of a later step, always the same one.
 * Until then `rootgc` starts anew, and no script or count can tell the difference (LuaGcSweepAfter.h): whoever asks
 * ends the sweep first. The limit until then is lower than the true one, so that a collection it causes comes in time.
 * Strings stay in the step, as a dead one can be asked for by its text; so do userdata and coroutines, which are few.
 *
 * Anything else that changes the heap's lists or frees objects (a load, a closed state, a collection of another path,
 * one that threw) makes the kept data unknown (`Invalidate`, `sRootListEpoch`): the next collection starts from empty
 * marks, which is a full mark through the same code. A heap's first collection, and any that follows another
 * heap's, is left to the shipped mark: many a state has no second one, and until the next the thread brings the memory
 * for the marks and lists into place, which a full mark would otherwise do page by page. Of two heaps in turn the
 * larger one has that memory, and neither is marked here.
 *
 * The memory beside the heap goes when the heap closes, when the switch goes off, and when a mark found no room. What
 * only a load or a full mark needed, the thread between two collections gives back when it was idle for a while
 * (`ScratchNeeds`).
 */
extern "C++" {
namespace gc_update
{
#if INTPTR_MAX != INT32_MAX   // lua_GcUpdate
  using Bits = std::uint32_t; // an object's address (lua::PointerBits); in an edge the low three bits are flags
  using Ref = std::uint32_t;  // an edge list: segment << 16 | word

  constexpr Bits kEdgeString = 1u;  // nothing to walk: its header is never read
  constexpr Bits kEdgeUpvalue = 2u; // may be open (such an upvalue is not marked)
  constexpr Bits kAddress = ~Bits{7u};

  constexpr Bits kParentNone = 0u;
  constexpr Bits kParentStatic = 8u;   // registry, default metatables, the running thread
  constexpr Bits kParentObject = 16u;  // the root state's LuaObjects
  constexpr Bits kParentHeld = 24u;    // kept for its finalizer, or a string a weak table names
  constexpr Bits kParentUnknown = 32u; // marked by count: some container of K
  constexpr Bits kLeaving = 1u;        // on a container as a parent: is the reference still there? (step 1)
  constexpr Bits kSeen = 1u;           // on a root as a parent: the reference is still there (step 1)

  constexpr Ref kNoList = 0u;    // not read yet
  constexpr Ref kEmptyList = 1u; // read, no edges

  // An index per 32 bytes: no two objects start closer together (each is more than 24 bytes and takes a block of 32).
  constexpr std::size_t kIndexShift = 5u;
  static_assert(offsetof(TString, str) >= 24u && sizeof(Udata) > 24u && sizeof(UpVal) > 24u);
  constexpr std::size_t kRangeBits = (std::size_t{2} << 30) >> kIndexShift; // the largest Lua range
  constexpr std::size_t kChunkShift = 18u;                                  // entries per chunk: 8 MB of heap
  constexpr std::size_t kChunkEntries = std::size_t{1} << kChunkShift;
  constexpr std::size_t kGatherPiece = std::size_t{1} << 16; // for the addresses of freed blocks, four bytes each
  constexpr std::size_t kGatherBlock = std::size_t{2} << 20;
  constexpr std::size_t kGatherPieces = kGatherBlock / kGatherPiece; // per block
  constexpr std::size_t kChunksPerGather = 4u;                       // of heap: enough for blocks of 64 bytes
  constexpr std::size_t kSegmentWords = std::size_t{1} << 16;
  constexpr std::size_t kSegmentBytes = kSegmentWords * sizeof(std::uint32_t);
  constexpr std::size_t kMaxSegments = 4096u;
  constexpr std::size_t kSpareSegments = 8u;    // kept ready, so that a collection takes no new memory
  constexpr std::size_t kSegmentsPerChunk = 4u; // of heap: what its lists need, about
  constexpr std::size_t kListHeader = 3u;       // owner (bit 0: a thread; 0: dropped), count, next piece
  constexpr std::size_t kMaxWritten = std::size_t{1} << 22;
  constexpr std::size_t kWrittenReady = std::size_t{1} << 18; // more than are written between two collections of a game
  constexpr int kBigTable = 8192;                             // slots: larger tables are read in ranges
  constexpr int kSlotsPerRange = 8192;
  constexpr std::size_t kSentinels = 32u;
  constexpr std::size_t kSmallWork = 2000u; // items of about 50 ns: below it the threads take longer to wake

  /**
   * What the entries and lists may take together; the shipped mark runs beyond it.
   */
  [[nodiscard]] std::size_t MaxSideBytes() noexcept
  {
    static const std::size_t bytes = moho::LuaGcUpdateMaxBytes(platform::process::MemoryOfTheComputer());
    const std::size_t asked = moho::gLuaGcUpdateBytes.load(std::memory_order_relaxed);
    return asked != 0u ? asked : bytes;
  }

  std::atomic<std::size_t> sVectorBytes{0}; // of all `Vector`s

  /**
   * Counts what the vectors here take. Large blocks are the system's own, so that they go back to it at once.
   */
  template <class T>
  struct CountedAllocator
  {
    using value_type = T;
    static constexpr std::size_t kLarge = alignof(T) <= alignof(std::max_align_t) ? std::size_t{2} << 20 : SIZE_MAX;

    CountedAllocator() noexcept = default;
    template <class U>
    CountedAllocator(
      const CountedAllocator<U>&
    ) noexcept
    {}
    [[nodiscard]] T* allocate(
      const std::size_t count
    )
    {
      const std::size_t bytes = count * sizeof(T);
      T* const block =
        bytes >= kLarge ? static_cast<T*>(lua::LargeBufferAllocate(bytes)) : std::allocator<T>().allocate(count);
      if (block == nullptr) {
        scfa::MemoryRefused::Throw(bytes);
      }
      sVectorBytes.fetch_add(bytes, std::memory_order_relaxed);
      return block;
    }
    void deallocate(
      T* const block,
      const std::size_t count
    ) noexcept
    {
      const std::size_t bytes = count * sizeof(T);
      sVectorBytes.fetch_sub(bytes, std::memory_order_relaxed);
      if (bytes >= kLarge) {
        lua::LargeBufferFree(block, bytes);
      } else {
        std::allocator<T>().deallocate(block, count);
      }
    }
    template <class U>
    [[nodiscard]] bool operator==(
      const CountedAllocator<U>&
    ) const noexcept
    {
      return true;
    }
  };
  template <class T>
  using Vector = std::vector<T, CountedAllocator<T>>;

  struct Entry
  {
    Bits parent;
    Ref list;
    std::uint32_t count; // times a marked container's list names it
    std::uint32_t place; // its slot in its KeptList
  };
  static_assert(sizeof(Entry) == 16u);

  struct Segment
  {
    std::uint32_t* words = nullptr;
    std::uint32_t used = 0;                // written by its one writer
    std::atomic<std::uint32_t> dropped{0}; // words of dropped lists
    bool open = false;                     // a participant still writes into it
  };

  struct WeakTable
  {
    Bits table;
    std::uint32_t mode; // kWeakKey, kWeakValue
  };
  constexpr std::uint32_t kWeakKey = 1u;
  constexpr std::uint32_t kWeakValue = 2u;

  struct RemovedKey
  {
    Bits node;
    Bits owner;
  };

  /**
   * An object without a mark that `parent` names (0 or kParentUnknown: not known which container does).
   */
  struct Named
  {
    Bits edge;
    Bits parent;
  };

  [[nodiscard]] bool MoreGatherMemory(lua::ArenaFreeMemory& memory) noexcept;

  /**
   * Changes of counts on their way: most go to a few objects (class tables, common strings), and those add up here.
   */
  class CountChanges
  {
  public:
    void Add(Bits edge, std::int32_t change) noexcept;
    void Flush() noexcept;

  private:
    struct Slot
    {
      Bits object;
      std::int32_t change;
    };
    static void Apply(const Slot& slot) noexcept;

    std::array<Slot, 1024> mSlots{};
    bool mDirty = false;
  };

  /**
   * One thread's share of a collection; its writer stays open between collections.
   */
  struct alignas(
    128
  ) Participant
  {
    Vector<Bits> gray;
    Vector<Bits> lost;      // children without a parent
    Vector<Bits> undecided; // lost their mark (edges)
    Vector<Named> named;    // new edges to something unmarked
    Vector<Named> rescued;  // of those two, what K names
    Vector<Bits> unknown;   // marked with kParentUnknown
    Vector<Bits> recent;    // containers marked in this collection
    Vector<Bits> twice;     // named by one more LuaObject
    Vector<Bits> staticChildren;
    Vector<Bits> held;
    Vector<Bits> aside;                                              // userdata set aside, but for sets of unit types
    Vector<Bits> heldMetatables;                                     // of those sets
    Vector<Bits> functions;                                          // functions that name an open upvalue
    Vector<Bits> weakWritten;                                        // weak tables a clear took a strong edge from
    Vector<Bits> shrink;                                             // threads whose stack is to be trimmed
    std::array<Vector<Bits>, sweep_boundaries::kListCount> suspects; // unmarked, by the list they are on
    Vector<Bits> strings;                                            // the same, strings
    Vector<Bits> byHeader;
    Vector<WeakTable> weak;      // read in this collection
    Vector<WeakTable> weakKept;  // marked, for the next one
    Vector<WeakTable> weakKeys;  // marked, their keys to be cleared
    Vector<WeakTable> weakLater; // not marked before the userdata set aside
    Vector<Bits> weakEmpty;      // of those kept, weak-value tables that hold nothing
    Vector<WeakTable> modes;     // metatables with a `__mode`, first seen
    Vector<RemovedKey> removed;
    Vector<RemovedKey> removedKept;
    Vector<Bits> dying;   // scratch: what goes from the part being freed
    Vector<Bits> leaving; // scratch of `Exchange`
    Vector<Bits> added;
    Vector<Bits> before;
    Vector<Bits> after;
    CountChanges counts;
    lua::ArenaFreeMemory gather{nullptr, nullptr, &MoreGatherMemory};
    std::uint32_t segment = 0; // the one being written; 0: none
    std::size_t walked = 0;
    long long busy = 0; // SCFA_LUAGC_TIMING: this round's ticks, without the waits
    long long waited = 0;
    bool modeChanged = false;
    std::size_t asideBytes = 0; // of the sets of unit types this thread set aside
  };

  /**
   * One of the collector's lists as an array, oldest object first. An object keeps its slot until it goes.
   */
  struct KeptList
  {
    Vector<Bits> slots;          // 0: a hole; the last one is not
    Vector<std::uint64_t> going; // a bit per slot, all clear between uses
    Vector<Bits> byHeader;       // unmarked objects their header kept
    std::size_t holes = 0;
    std::size_t asked = 0;     // this collection asks every slot from here on
    std::size_t finalized = 0; // of those so many hold sets of unit types that the last one finalized: no place yet

    [[nodiscard]] Bits Top() const noexcept
    {
      return slots.empty() ? 0u : slots.back();
    }
  };

  // What `sBackground`'s thread works with is `no_destroy`: the thread may still run when the program ends.

  /**
   * The heap the kept data is about. Null, set under `sBackground`'s lock: the memory they take is given back.
   */
  std::atomic<const global_State*> sHeap{nullptr};
  lu_mem sHeapBlocks = 0;              // its `nblocks` at its last collection
  const global_State* sLast = nullptr; // the last heap a sim collection was about; only compared
  unsigned sInARow = 0;                // collections of it so far with no other heap's in between
  // So many until a smaller heap gets the larger one's memory. A state collects itself twice in a row as it opens and
  // is filled, so two say nothing; one that goes on alone (the larger heap is of a game nobody plays on) gets it soon.
  constexpr unsigned kTakesOverAfter = 8u;
  std::atomic<bool> sValid{false};
  constinit thread_local bool sActive = false;        // this collection marks here
  std::atomic<const global_State*> sStepped{nullptr}; // the heap whose sim last ended a step; only compared
  bool sSweeping = false; // a sweep that did not reach its end leaves it set: the arrays are not the lists
  std::uint64_t sEpoch = 0;

  std::uint64_t* sMarks = nullptr;    // kRangeBits bits each
  std::uint64_t* sWritten = nullptr;  // reported by the hooks since the last collection
  std::uint64_t* sMode = nullptr;     // tables that serve as a metatable
  std::uint64_t* sNew = nullptr;      // the background job's: containers marked in the last collection
  std::uint64_t* sByObject = nullptr; // what a LuaObject names
  std::size_t sWordsUsed = 0;
  std::atomic<std::size_t> sChunksReady{0};  // of the side tables, from the first one: in memory
  std::atomic<std::size_t> sChunksWanted{0}; // what the heap needs, and some more
  std::atomic<bool> sFollows{false};         // the side tables grow with the heap
  std::size_t sChunksUsed = 0;               // by this collection
  std::size_t sChunksWritten = 0;            // by any since the last full mark: the others are empty
  std::array<Entry*, kRangeBits / kChunkEntries> sEntries{};
  std::array<std::byte*, kRangeBits / kChunkEntries / kChunksPerGather> sGatherMemory{}; // kGatherBlock each
  std::atomic<std::size_t> sGatherReady{0};                                              // of them, from the first one
  std::size_t sGatherWanted = sGatherMemory.size(); // no more than that stand ready
  Bits sBase = 0;

  std::array<Segment*, kMaxSegments> sSegments{}; // [0] is never handed out
  std::uint32_t sSegmentCount = 1;
  [[clang::no_destroy]] Vector<std::uint32_t> sFreeSegments;
  [[clang::no_destroy]] std::mutex sSegmentLock;
  std::size_t sSegmentLimit = kMaxSegments;
  bool sClearing = false; // the weak clears have begun

  Bits* sWrittenList = nullptr; // kMaxWritten
  std::atomic<std::uint32_t> sWrittenCount{0};

  [[clang::no_destroy]] Vector<Participant> sParticipants;
  [[clang::no_destroy]] std::array<KeptList, sweep_boundaries::kListCount> sKept;
  std::size_t sStringCount = 0; // interned after the last collection
  bool sAskAll = false;         // `MarkLoaded` made the marks: the next collection asks every object whether it goes
  std::size_t sWalked = 0;      // containers it gave a mark
  [[clang::no_destroy]] Vector<Bits> sStringsByHeader;
  [[clang::no_destroy]] Vector<Bits> sStringSuspects;
  [[clang::no_destroy]] std::array<Vector<Bits>, sweep_boundaries::kListCount> sSuspects;
  [[clang::no_destroy]] Vector<Bits> sUndecided;
  [[clang::no_destroy]] Vector<Bits> sUnknown; // what the background job has to find a parent for
  [[clang::no_destroy]] Vector<Bits> sRecent;
  [[clang::no_destroy]] Vector<Bits> sFunctions;
  [[clang::no_destroy]] Vector<Bits> sGone; // what LuaObjects named that have gone since the last collection
  [[clang::no_destroy]] std::unordered_map<Bits, std::uint32_t> sTwice; // how many more LuaObjects name it; few
  std::mutex sTwiceLock;
  [[clang::no_destroy]] Vector<Bits> sStaticChildren;
  [[clang::no_destroy]] Vector<lua_State*> sDropped; // threads without a mark that have open upvalues
  [[clang::no_destroy]] Vector<Bits> sKeptOfDropped; // their upvalues and values marked by this collection
  [[clang::no_destroy]] Vector<Bits> sAside; // the userdata this collection finalizes, in order; for AskAhead only
  bool sSetsAside = false;                   // all of `sAside` are sets of unit types, not finalized yet
  [[clang::no_destroy]] Vector<Bits> sHeld;
  [[clang::no_destroy]] Vector<WeakTable> sWeak; // marked weak tables, but for:
  [[clang::no_destroy]] Vector<Bits> sWeakEmpty; // weak-value tables without an entry, nothing to clear until written
  [[clang::no_destroy]] Vector<WeakTable> sModes;
  [[clang::no_destroy]] Vector<RemovedKey> sRemoved;
  Bits sMainBits = 0;                                // the main thread
  Ref sMainList = kNoList;                           // the main thread's edges: it is walked, but not marked
  Table* sDefaultMetatables[2] = {nullptr, nullptr}; // a table's and a userdata's
  std::array<LuaObject*, kSentinels> sSentinels{};   // empty LuaObjects that split the root state's list
  LuaObject* sMarker = nullptr;                      // one more: what stands before it is new
  std::atomic<const LuaState*> sObjectsOf{nullptr};  // the root state whose LuaObjects are signed; only compared
  std::atomic<const bool*> sCollector{nullptr};      // the thread that signed them, as its `sActive`; only compared
  // LuaGcUpdateGetStats
  std::atomic<long> sCollections{0};
  std::atomic<long> sFullMarks{0};
  std::atomic<long> sFailures{0};
  std::atomic<long> sSpreads{0};
  std::atomic<std::int64_t> sAlone{0};
  std::atomic<std::int64_t> sLost{0};
  std::atomic<long> sRereads{0};
  std::atomic<std::int64_t> sByKeys{0};
  std::atomic<long> sChecked{0};
  std::atomic<long> sUnchecked{0};
  std::atomic<std::size_t> sMemory{0};    // of the tables and lists, but for `sMarks`, which stay
  std::atomic<std::size_t> sGiveBacks{0}; // of `Between`'s last step

  // ---- the side tables

  // The compiler's own atomics where every object passes: Microsoft's <atomic> gives its functions a processor feature
  // that our x64 build does not name (cmpxchg16b), so LLVM 23 inlines none of them and each access would be a call.

  /**
   * Zeroed memory for the tables and lists beside the heap; null when there is none.
   */
  template <class T>
  [[nodiscard]] T* TakeMemory(
    const std::size_t bytes
  ) noexcept
  {
    void* const block = lua::LargeBufferAllocate(bytes);
    sMemory.fetch_add(block != nullptr ? bytes : 0u, std::memory_order_relaxed);
    return static_cast<T*>(block);
  }

  /**
   * Puts the pages of `count` items in memory and changes nothing: other threads may be writing there. A page has no
   * memory before its first write, and compilers may drop a plain store of 0 or make a load of an atomic `or` with 0.
   */
  template <class T>
  void MakePages(
    T* const items,
    const std::size_t count
  ) noexcept
  {
    constexpr std::size_t kPage = 4096u;
    for (std::size_t at = 0; at < count; at += kPage / sizeof(T)) {
      T zero{};
      (void)std::atomic_ref<T>(items[at]).compare_exchange_strong(zero, T{}, std::memory_order_relaxed);
    }
  }

  template <class T>
  void GiveBack(
    T*& block,
    const std::size_t bytes
  ) noexcept
  {
    if (block != nullptr) {
      lua::LargeBufferFree(block, bytes);
      block = nullptr;
      sMemory.fetch_sub(bytes, std::memory_order_relaxed);
    }
  }

  [[nodiscard]] inline GCObject* ObjectOf(
    const Bits edge
  ) noexcept
  {
    return static_cast<GCObject*>(lua::PointerFromBits(edge & kAddress));
  }

  [[nodiscard]] inline std::size_t IndexOf(
    const Bits edge
  ) noexcept
  {
    return static_cast<std::size_t>((edge - sBase) >> kIndexShift);
  }

  [[nodiscard]] inline Entry& EntryOf(
    const Bits edge
  ) noexcept
  {
    const std::size_t index = IndexOf(edge);
    return sEntries[index >> kChunkShift][index & (kChunkEntries - 1u)];
  }

  [[nodiscard]] inline Bits LoadParent(
    Entry& entry
  ) noexcept
  {
    return __atomic_load_n(&entry.parent, __ATOMIC_RELAXED);
  }

  inline void StoreParent(
    Entry& entry,
    const Bits parent
  ) noexcept
  {
    __atomic_store_n(&entry.parent, parent, __ATOMIC_RELAXED);
  }

  /**
   * A new list for a container while other threads ask for its memory ahead (`AskForReread`): whoever sees the list
   * sees its segment, too.
   */
  inline void StoreList(
    Ref& list,
    const Ref now
  ) noexcept
  {
    __atomic_store_n(&list, now, __ATOMIC_RELEASE);
  }

  [[nodiscard]] inline bool TestBit(
    std::uint64_t* const words,
    const std::size_t index
  ) noexcept
  {
    return (__atomic_load_n(&words[index >> 6], __ATOMIC_RELAXED) >> (index & 63u) & 1u) != 0u;
  }

  bool sHelped = false; // this collection has workers: a round can call them

  /**
   * True for the one caller that set it.
   */
  [[nodiscard]] inline bool SetBit(
    std::uint64_t* const words,
    const std::size_t index
  ) noexcept
  {
    const std::uint64_t bit = std::uint64_t{1} << (index & 63u);
    return (__atomic_fetch_or(&words[index >> 6], bit, __ATOMIC_RELAXED) & bit) == 0u;
  }

  inline void ClearBit(
    std::uint64_t* const words,
    const std::size_t index
  ) noexcept
  {
    (void)__atomic_fetch_and(&words[index >> 6], ~(std::uint64_t{1} << (index & 63u)), __ATOMIC_RELAXED);
  }

  [[nodiscard]] inline bool Marked(
    const Bits edge
  ) noexcept
  {
    return TestBit(sMarks, IndexOf(edge));
  }

  void CountChanges::Apply(
    const Slot& slot
  ) noexcept
  {
    (void)__atomic_fetch_add(&EntryOf(slot.object).count, static_cast<std::uint32_t>(slot.change), __ATOMIC_RELAXED);
  }

  void CountChanges::Add(
    const Bits edge,
    const std::int32_t change
  ) noexcept
  {
    const Bits object = edge & kAddress;
    Slot& slot = mSlots[(object >> 4) * 2654435761u >> 22];
    if (slot.object != object) {
      if (slot.change != 0) {
        Apply(slot);
      }
      slot = Slot{object, 0};
      __builtin_prefetch(&EntryOf(object), 1); // here by the time it is added
      mDirty = true;
    }
    slot.change += change;
  }

  /**
   * Every participant flushes before anyone reads a count.
   */
  void CountChanges::Flush() noexcept
  {
    if (!mDirty) {
      return;
    }
    for (Slot& slot : mSlots) {
      if (slot.change != 0) {
        Apply(slot);
      }
      slot = Slot{};
    }
    mDirty = false;
  }

  /**
   * The sweep's rule (sweeplist with limit 0, FAF's weak-mode mask) with the bitmap's mark.
   */
  [[nodiscard]] bool KeptBySweep(
    const GCObject* const object
  ) noexcept
  {
    return (object->gch.marked & 0xF9u) != 0u || Marked(lua::PointerBits(object));
  }

  // ---- the write hooks

  /**
   * Reports `object`, of any heap and on any thread, as written. Only objects of the kept heap have a mark: another
   * heap never touches what is shared, and what has no mark is read whole when it is reached.
   */
  void NoteWritten(
    const void* const object
  ) noexcept
  {
    if (!sValid.load(std::memory_order_acquire)) { // else the marks are those `Mark` finished with
      return;
    }
    // The whole address: a host's own block can lie outside the range.
    const std::uintptr_t index = (reinterpret_cast<std::uintptr_t>(object) - lua::gArenaBias - sBase) >> kIndexShift;
    if (index >= kRangeBits || !TestBit(sMarks, index) || !SetBit(sWritten, index)) {
      return;
    }
    const Bits bits = lua::PointerBits(object);
    const std::uint32_t at = sWrittenCount.fetch_add(1u, std::memory_order_relaxed);
    if (at < kMaxWritten) {
      std::atomic_ref<Bits>(sWrittenList[at]).store(bits, std::memory_order_relaxed);
    } else {
      sValid.store(false, std::memory_order_relaxed);
    }
  }

  /**
   * A userdata of `g` got another metatable. A call of its own, as lua::gc_log::Note.
   */
  [[gnu::noinline]] void NoteUserdataWritten(
    const global_State* const g,
    const GCObject* const userdata
  ) noexcept
  {
    if (sHeap.load(std::memory_order_relaxed) == g) {
      NoteWritten(userdata);
    }
  }

  /**
   * Any thread: the kept data no longer describes the heap; the next collection marks it in full.
   */
  void Invalidate() noexcept
  {
    sValid.store(false, std::memory_order_relaxed);
  }

  /**
   * Any thread, before other code than this file's frees objects of `g` or takes them off their list. Whoever hands
   * the heap back to the sim thread orders this before its next collection, as it does the heap's own words.
   */
  void ObjectsGoUnseen(
    const global_State* const g
  ) noexcept
  {
    if (sHeap.load(std::memory_order_relaxed) == g) {
      Invalidate(); // no more: the thread between two collections may be in the side data
      gLuaLengthsFollowed.store(nullptr, std::memory_order_relaxed);
    }
    if (sStepped.load(std::memory_order_relaxed) == g) {
      sStepped.store(nullptr, std::memory_order_relaxed); // it may be closing, and the next one get its address
    }
  }

  /**
   * The table in which `luaL_setn` notes the length of every table that `table.insert` or `table.setn` had: the tables
   * are weak keys, the lengths numbers. With a navigation mesh it has 300,000 keys and more, and reading it whole for
   * each clear costs more than all other weak tables. So its keys are followed: after a clear all of them have a mark,
   * and the next one can lose only those noted since and those that lost their mark. A write that is not `luaL_setn`'s
   * is reported as any table's, and that clear reads it whole.
   */
  struct Lengths
  {
    std::mutex lock;
    Vector<Bits> added; // new keys since the last clear
    int searches = 0;   // of the whole table in this heap, for what else it may hold

    /**
     * Any thread: the next clear reads it whole.
     */
    void Drop() noexcept
    {
      gLuaLengthsFollowed.store(nullptr, std::memory_order_relaxed);
      const std::lock_guard guard(lock);
      added.clear();
    }
  };
  [[clang::no_destroy]] Lengths sLengths;

  /**
   * `luaL_setn` stored a length for a table that had none. False: it isn't followed any more.
   */
  [[nodiscard]] bool NoteNewLength(
    const Table* const lengths,
    const TObject& key
  ) noexcept
  {
    constexpr std::size_t kMost = std::size_t{1} << 20;
    const std::lock_guard guard(sLengths.lock);
    if (gLuaLengthsFollowed.load(std::memory_order_relaxed) != lengths) { // another heap has taken over
      return false;
    }
    try {
      const scfa::MayBeRefused without(scfa::RefusableRequest::ScriptCollector);
      if (key.tt == LUA_TTABLE && sLengths.added.size() < kMost) {
        sLengths.added.push_back(lua::PointerBits(key.value.p));
        return true;
      }
    } catch (const std::bad_alloc&) {} // not followed any more, as with a full list
    gLuaLengthsFollowed.store(nullptr, std::memory_order_relaxed);
    sLengths.added.clear();
    return false;
  }

  // ---- edge lists

  [[nodiscard]] inline std::uint32_t* ListAt(
    const Ref list
  ) noexcept
  {
    return sSegments[list >> 16]->words + (list & 0xFFFFu);
  }

  template <class Visit>
  inline void EachEdge(
    Ref list,
    Visit&& visit
  )
  {
    while (list > kEmptyList) {
      const std::uint32_t* const words = ListAt(list);
      const std::uint32_t count = words[1];
      for (std::uint32_t index = 0; index < count; ++index) {
        visit(words[kListHeader + index]);
      }
      list = words[2];
    }
  }

  /**
   * With the clears begun there is no way back to the shipped mark, so the limit no longer counts.
   */
  [[nodiscard]] std::size_t SegmentLimit() noexcept
  {
    return sClearing ? kMaxSegments : sSegmentLimit;
  }

  /**
   * One more segment, on no list yet. The caller holds the lock, or is alone.
   */
  [[nodiscard]] std::uint32_t NewSegment()
  {
    if (sSegmentCount >= SegmentLimit()) {
      if (sClearing) { // half of the weak tables are cleared: there is no way back, and it is not the memory
        scfa::Die("lua_GcUpdate: the lists of the marks are full");
      }
      scfa::MemoryRefused::Throw(0);
    }
    auto segment = std::make_unique<Segment>();
    segment->words = TakeMemory<std::uint32_t>(kSegmentBytes);
    if (segment->words == nullptr) {
      scfa::MemoryRefused::Throw(kSegmentBytes);
    }
    sSegments[sSegmentCount] = segment.release();
    return sSegmentCount++;
  }

  /**
   * One more segment to write to, its pages in memory. The caller is alone.
   */
  void AddFreeSegment()
  {
    const std::uint32_t index = NewSegment();
    MakePages(sSegments[index]->words, kSegmentWords);
    sFreeSegments.push_back(index);
  }

  void OpenSegment(
    Participant& p
  )
  {
    const std::lock_guard lock(sSegmentLock);
    if (p.segment != 0u) {
      sSegments[p.segment]->open = false;
      p.segment = 0u;
    }
    std::uint32_t index = 0;
    if (!sFreeSegments.empty()) {
      index = sFreeSegments.back();
      sFreeSegments.pop_back();
    } else {
      index = NewSegment();
    }
    Segment& segment = *sSegments[index];
    segment.used = 0;
    segment.dropped.store(0u, std::memory_order_relaxed);
    segment.open = true;
    p.segment = index;
  }

  /**
   * Writes one container's edge list, in as many pieces as segments ask for.
   */
  class ListWriter
  {
  public:
    ListWriter(
      Participant& p,
      const Bits owner
    )
      : mParticipant(p)
      , mOwner(owner)
    {}

    [[gnu::always_inline]] void Add(
      const Bits edge
    )
    {
      if (mNext == mEnd) [[unlikely]] {
        NewPiece();
      }
      *mNext++ = edge;
    }

    /**
     * The list's first piece; `last` gets the last one.
     */
    [[nodiscard]] Ref Finish(
      Ref* const last = nullptr
    )
    {
      ClosePiece();
      if (last != nullptr) {
        *last = mPiece;
      }
      return mFirst != kNoList ? mFirst : kEmptyList;
    }

    /**
     * Whether what was written is `list` again: then its place is free again, and there is nothing to finish.
     */
    [[nodiscard]] bool TakeBackIfSame(
      const Ref list
    ) noexcept
    {
      if (mFirst == kNoList) {
        return list <= kEmptyList;
      }
      ClosePiece();
      const std::uint32_t* const written = ListAt(mPiece);
      if (mFirst != mPiece || list <= kEmptyList) {
        return false;
      }
      const std::uint32_t* const words = ListAt(list);
      if (
        words[1] != written[1] || words[2] != kNoList ||
        std::memcmp(words + kListHeader, written + kListHeader, words[1] * sizeof(Bits)) != 0
      ) {
        return false;
      }
      sSegments[mPiece >> 16]->used = mPiece & 0xFFFFu;
      return true;
    }

  private:
    [[gnu::noinline]] void NewPiece()
    {
      constexpr std::size_t kSmallestPiece = kListHeader + 13u;
      ClosePiece();
      Segment* segment = mParticipant.segment != 0u ? sSegments[mParticipant.segment] : nullptr;
      if (segment == nullptr || segment->used + kSmallestPiece > kSegmentWords) {
        OpenSegment(mParticipant);
        segment = sSegments[mParticipant.segment];
      }
      const Ref piece = (mParticipant.segment << 16) | segment->used;
      std::uint32_t* const words = segment->words + segment->used;
      words[0] = mOwner;
      words[1] = 0u;
      words[2] = kNoList;
      if (mPiece != kNoList) {
        ListAt(mPiece)[2] = piece;
      } else {
        mFirst = piece;
      }
      mPiece = piece;
      mNext = words + kListHeader;
      mEnd = segment->words + kSegmentWords;
    }

    void ClosePiece() noexcept
    {
      if (mNext == nullptr) {
        return;
      }
      Segment& segment = *sSegments[mPiece >> 16];
      std::uint32_t* const words = ListAt(mPiece);
      words[1] = static_cast<std::uint32_t>(mNext - words - kListHeader);
      segment.used = static_cast<std::uint32_t>(mNext - segment.words);
      mNext = mEnd = nullptr;
    }

    Participant& mParticipant;
    Bits mOwner;
    Ref mFirst = kNoList;
    Ref mPiece = kNoList;
    std::uint32_t* mNext = nullptr;
    std::uint32_t* mEnd = nullptr;
  };

  void DropPiece(
    const Ref piece
  ) noexcept
  {
    std::uint32_t* const words = ListAt(piece);
    std::atomic_ref<std::uint32_t>(words[0]).store(0u, std::memory_order_relaxed);
    (void)sSegments[piece >> 16]->dropped.fetch_add(
      words[1] + static_cast<std::uint32_t>(kListHeader), std::memory_order_relaxed
    );
  }

  void DropList(
    Ref list
  ) noexcept
  {
    while (list > kEmptyList) {
      const Ref next = ListAt(list)[2];
      DropPiece(list);
      list = next;
    }
  }
  // ---- reading an object

  [[nodiscard]] inline Bits EdgeOf(
    const TObject& slot
  ) noexcept
  {
    if (slot.tt < LUA_TSTRING) {
      return 0u;
    }
    const Bits bits = lua::PointerBits(static_cast<GCObject*>(slot.value.p));
    return bits == 0u ? 0u : (slot.tt == LUA_TSTRING ? bits | kEdgeString : bits);
  }

  /**
   * `luaT_gettm(metatable, TM_MODE)` as the parallel mark asks it: a miss is remembered in the metatable's flags.
   */
  [[nodiscard]] std::uint32_t ModeOf(
    const global_State* const g,
    Table* const metatable
  )
  {
    constexpr int kModeBit = 1 << parallel_mark::kLuaTagMethodMode;
    if ((__atomic_load_n(&metatable->flags, __ATOMIC_RELAXED) & kModeBit) != 0) {
      return 0u;
    }
    const TObject* const mode = luaH_getstr(metatable, g->tmname[parallel_mark::kLuaTagMethodMode]);
    if (mode->tt == LUA_TNIL) {
      (void)std::atomic_ref<int8_t>(metatable->flags)
        .fetch_or(static_cast<int8_t>(kModeBit), std::memory_order_relaxed);
      return 0u;
    }
    if (mode->tt != LUA_TSTRING) {
      return 0u;
    }
    const char* const text = static_cast<TString*>(mode->value.p)->str;
    return (std::strchr(text, 'k') != nullptr ? kWeakKey : 0u) | (std::strchr(text, 'v') != nullptr ? kWeakValue : 0u);
  }

  [[nodiscard]] inline int SlotCount(
    const Table* const h
  ) noexcept
  {
    return h->sizearray + (1 << h->lsizenode);
  }

  /**
   * The strong references of the slots [begin, end), array first, and the slots with a removed key.
   */
  template <class Sink>
  void ReadSlots(
    Participant& p,
    Table* const h,
    const std::uint32_t mode,
    const int begin,
    const int end,
    Sink&& sink
  )
  {
    const int array = h->sizearray;
    if ((mode & kWeakValue) == 0u) {
      for (int index = begin; index < std::min(end, array); ++index) {
        if (const Bits edge = EdgeOf(h->array[index]); edge != 0u) {
          sink(edge);
        }
      }
    }
    if (mode == (kWeakKey | kWeakValue)) {
      return; // nothing strong, and the key clear sees every node
    }
    const bool keys = (mode & kWeakKey) == 0u;
    for (int index = std::max(begin - array, 0); index < end - array; ++index) {
      Node& node = h->node[index];
      if (node.i_val.tt != LUA_TNIL) {
        if (keys) {
          if (const Bits edge = EdgeOf(node.Key()); edge != 0u) {
            sink(edge);
          }
        }
        if ((mode & kWeakValue) == 0u) {
          if (const Bits edge = EdgeOf(node.i_val); edge != 0u) {
            sink(edge);
          }
        }
      } else if (keys && node.KeyTag() >= LUA_TSTRING) {
        p.removed.push_back(RemovedKey{lua::PointerBits(&node), lua::PointerBits(h)});
      }
    }
  }

  /**
   * What reading a table does besides its slots: the metatable, the weak modes, the written flag. Returns the mode.
   */
  template <class Sink>
  std::uint32_t ReadTableHead(
    const global_State* const g,
    Participant& p,
    Table* const h,
    Sink&& sink
  )
  {
    Table* const metatable = h->metatable;
    if (metatable != sDefaultMetatables[0]) {
      sink(lua::PointerBits(metatable));
    }
    const std::uint32_t mode = ModeOf(g, metatable);
    if (
      const std::size_t index = IndexOf(lua::PointerBits(metatable));
      !TestBit(sMode, index) && SetBit(sMode, index) && mode != 0u
    ) {
      p.modes.push_back(WeakTable{lua::PointerBits(metatable), mode});
    }
    if (mode != 0u) {
      h->marked = static_cast<lu_byte>(
        (h->marked & ~0x6u) | ((mode & kWeakKey) != 0u ? 0x2u : 0u) | ((mode & kWeakValue) != 0u ? 0x4u : 0u)
      );
      p.weak.push_back(WeakTable{lua::PointerBits(h), mode});
    }
    h->gcFlags = 0u; // the next store reports it; no list buffer has number 0, so lua_GcCleanLists reads the slots
    return mode;
  }

  /**
   * Every reference of a container that is not a table.
   */
  template <class Sink>
  void ReadOther(
    GCObject* const object,
    Sink&& sink
  )
  {
    const auto value = [&sink](const TObject& slot) {
      if (const Bits edge = EdgeOf(slot); edge != 0u) {
        sink(edge);
      }
    };
    const auto string = [&sink](const TString* const text) {
      sink(lua::PointerBits(text) | kEdgeString);
    };
    switch (object->gch.tt) {
    case LUA_CFUNCTION:
      for (int index = 0; index < object->cl.c.nupvalues; ++index) {
        value(object->cl.c.upvalue[index]);
      }
      return;
    case LUA_TFUNCTION: {
      LClosure* const cl = &object->cl.l;
      value(cl->g);
      if (cl->p != nullptr) {
        sink(lua::PointerBits(cl->p));
      }
      for (int index = 0; index < cl->nupvalues; ++index) {
        if (cl->upvals[index] != nullptr) {
          sink(lua::PointerBits(cl->upvals[index]) | kEdgeUpvalue);
        }
      }
      return;
    }
    case LUA_TUPVALUE:
      value(object->uv.value);
      return;
    case LUA_TUSERDATA:
      if (object->u.metatable != nullptr && object->u.metatable != sDefaultMetatables[1]) {
        sink(lua::PointerBits(object->u.metatable));
      }
      return;
    case LUA_TTHREAD: {
      const lua_State* const thread = &object->th;
      value(thread->_gt);
      for (const TObject* slot = thread->stack; slot < thread->top; ++slot) {
        value(*slot);
      }
      return;
    }
    case LUA_TPROTO: {
      const Proto* const f = &object->p;
      if (f->source != nullptr) {
        string(f->source);
      }
      for (int index = 0; index < f->sizek; ++index) {
        if (f->k[index].tt == LUA_TSTRING) {
          value(f->k[index]);
        }
      }
      for (int index = 0; index < f->sizeupvalues; ++index) {
        if (f->upvalues[index] != nullptr) {
          string(f->upvalues[index]);
        }
      }
      for (int index = 0; index < f->sizep; ++index) {
        if (f->p[index] != nullptr) {
          sink(lua::PointerBits(f->p[index]));
        }
      }
      for (int index = 0; index < f->sizelocvars; ++index) {
        // traverseproto skips the same malformed names (and reports them).
        const auto name = reinterpret_cast<std::uintptr_t>(f->locvars[index].varname);
        if (name >= 0x00100000u && (name & 3u) == 0u) {
          string(f->locvars[index].varname);
        }
      }
      return;
    }
    default:
      return;
    }
  }

  /**
   * Every reference of a container, and what reading a table notes besides.
   */
  template <class Sink>
  void ReadInto(
    const global_State* const g,
    Participant& p,
    GCObject* const object,
    Sink&& sink
  )
  {
    if (object->gch.tt == LUA_TTABLE) {
      Table* const h = &object->h;
      const std::uint32_t mode = ReadTableHead(g, p, h, sink);
      ReadSlots(p, h, mode, 0, SlotCount(h), sink);
    } else {
      ReadOther(object, sink);
    }
  }

  /**
   * Reads a container whole into a new list, telling `sink` every edge.
   */
  template <class Sink>
  [[nodiscard]] Ref ReadContainer(
    const global_State* const g,
    Participant& p,
    GCObject* const object,
    Sink&& sink
  )
  {
    const Bits bits = lua::PointerBits(object);
    ListWriter list(p, object->gch.tt == LUA_TTHREAD ? bits | 1u : bits);
    ReadInto(g, p, object, [&](const Bits edge) {
      list.Add(edge);
      sink(edge);
    });
    return list.Finish();
  }
  // ---- marking

  /**
   * `if (!ismarked(o)) mark(o)`: the one caller that marks it becomes its parent and walks it.
   */
  [[gnu::always_inline]] inline bool Claim(
    Participant& p,
    const Bits edge,
    const Bits parent
  )
  {
    const std::size_t index = IndexOf(edge);
    if (TestBit(sMarks, index)) [[likely]] {
      return false;
    }
    if ((edge & kEdgeUpvalue) != 0u && ObjectOf(edge)->gch.marked != 0u) {
      return false; // open: traverselclosure leaves it to its thread's stack
    }
    if (!SetBit(sMarks, index)) {
      return false;
    }
    StoreParent(EntryOf(edge), parent);
    if ((edge & kEdgeString) == 0u) {
      p.gray.push_back(edge & kAddress);
      p.recent.push_back(edge & kAddress);
    }
    return true;
  }

  /**
   * `traversestack` for a marked thread (or the main one): the nil tail, and whether to trim it later.
   */
  void ClearThreadTail(
    Participant& p,
    lua_State* const thread
  )
  {
    if (parallel_mark::ThreadNeedsSimThread(thread, parallel_mark::ClearThreadStackTail(thread))) {
      p.shrink.push_back(lua::PointerBits(thread));
    }
  }

  /**
   * Walks a marked object, from its list if it has one, else from the object; its edges count from now on.
   */
  void Walk(
    const global_State* const g,
    Participant& p,
    const Bits bits
  )
  {
    ++p.walked;
    GCObject* const object = ObjectOf(bits);
    if (object == valtogco(g->mainthread)) {
      return; // a root of its own, with sMainList
    }
    Entry& entry = EntryOf(bits);
    bool open = false;
    const auto claim = [&p, &open, bits](const Bits edge) {
      p.counts.Add(edge, 1);
      (void)Claim(p, edge, bits);
      open = open || ((edge & kEdgeUpvalue) != 0u && !Marked(edge));
    };
    if (entry.list != kNoList) {
      EachEdge(entry.list, claim);
      return;
    }
    const lu_byte type = object->gch.tt;
    if (type == LUA_TUSERDATA) {
      if (object->u.metatable == nullptr || object->u.metatable == sDefaultMetatables[1]) {
        return; // its one reference is a root
      }
    }
    entry.list = ReadContainer(g, p, object, claim);
    if (open) {
      p.functions.push_back(bits); // no store tells when the upvalue closes
    }
    if (type == LUA_TTHREAD) {
      ClearThreadTail(p, &object->th);
    }
  }

  [[clang::no_destroy]] Vector<Bits> sPool;

  /**
   * Work shared between the participants of one round.
   */
  struct Shared
  {
    std::mutex mutex;
    Vector<Bits>& pool = sPool; // keeps its memory
    std::atomic<std::size_t> poolSize{0};
    std::atomic<bool> failed{false}; // a participant threw: the round is void, nobody waits for its work
    std::atomic<bool> again{false};  // the round ends early with work in the pool: see `Participate`
    std::atomic<std::size_t> here{0};
    int busy = 0;
    int rounds = 0;

    Shared()
    {
      pool.clear();
    }

    /**
     * True when there is a round to run: the first one, and one after each that ended early.
     */
    [[nodiscard]] bool NextRound() noexcept
    {
      if (rounds++ == 0) {
        return true;
      }
      const bool early = again.exchange(false, std::memory_order_relaxed);
      sSpreads += early ? 1 : 0;
      return early;
    }

    /**
     * `work` for ForAll: what an early end left is for all threads.
     */
    [[nodiscard]] std::size_t Work(
      const std::size_t work
    ) const noexcept
    {
      return rounds == 1 ? work : kSmallWork;
    }

    /**
     * Puts what every participant's `member` holds into the pool, before a round.
     */
    void Fill(
      Vector<Bits> Participant::* const member
    )
    {
      for (Participant& p : sParticipants) {
        pool.insert(pool.end(), (p.*member).begin(), (p.*member).end());
        (p.*member).clear();
      }
      poolSize.store(pool.size(), std::memory_order_relaxed);
    }
  };

  /**
   * One participant of a round: `source(p)` hands out the round's own work until it returns false, `visit(p, bits)`
   * takes an object off the gray stack.
   */
  template <class Source, class Visit>
  void ParticipateUnguarded(
    Participant& p,
    Vector<Bits>& gray,
    Shared& shared,
    Source&& source,
    Visit&& visit
  )
  {
    constexpr std::size_t kShareAbove = 32u;
    constexpr std::size_t kBatch = 16u;
    constexpr unsigned kPatience = 600u;        // pauses: 10 to 30 microseconds
    constexpr std::size_t kSpreadAfter = 1500u; // objects, about 100 microseconds: a round's start costs less
    constexpr int kMaxRounds = 32;
    {
      const std::lock_guard lock(shared.mutex);
      ++shared.busy;
      ++shared.here;
    }
    const auto leave = [&shared] {
      shared.here.fetch_sub(1u, std::memory_order_relaxed);
    };
    std::size_t visited = 0;
    bool holding = true;
    bool sourceLeft = true;
    unsigned waited = 0;
    long long waitStart = 0;
    const bool timed = p.busy != 0;
    for (;;) {
      if (shared.failed.load(std::memory_order_relaxed)) {
        return;
      }
      if (shared.again.load(std::memory_order_relaxed)) {
        const std::lock_guard lock(shared.mutex);
        shared.pool.insert(shared.pool.end(), gray.begin(), gray.end());
        gray.clear();
        shared.poolSize.store(shared.pool.size(), std::memory_order_relaxed);
        shared.busy -= holding ? 1 : 0;
        if (timed && !holding) {
          p.waited += lua::GcTimer::Now() - waitStart;
        }
        leave();
        return; // `source` keeps what it has left for the next round
      }
      if (gray.empty()) {
        if (sourceLeft) {
          sourceLeft = source(p);
          continue;
        }
        if (holding || waited % 16u == 0u) {
          const std::lock_guard lock(shared.mutex);
          if (holding) {
            holding = false;
            --shared.busy;
            waitStart = timed ? lua::GcTimer::Now() : 0;
          }
          if (!shared.pool.empty()) {
            const std::size_t take = std::max<std::size_t>(1u, shared.pool.size() / (sParticipants.size() + 1u));
            gray.assign(shared.pool.end() - static_cast<std::ptrdiff_t>(take), shared.pool.end());
            shared.pool.resize(shared.pool.size() - take);
            shared.poolSize.store(shared.pool.size(), std::memory_order_relaxed);
            ++shared.busy;
            holding = true;
            waited = 0;
            if (timed) {
              p.waited += lua::GcTimer::Now() - waitStart;
            }
            continue;
          }
          if (shared.busy == 0) {
            waited = kPatience;
          }
        }
        if (++waited > kPatience) {
          if (timed) {
            p.waited += lua::GcTimer::Now() - waitStart;
          }
          leave();
          return;
        }
        platform::SpinPause();
        continue;
      }

      std::array<Bits, kBatch> taken{};
      const std::size_t count = std::min(kBatch, gray.size());
      for (std::size_t index = 0; index < count; ++index) {
        taken[index] = gray.back();
        gray.pop_back();
        __builtin_prefetch(ObjectOf(taken[index]));
        __builtin_prefetch(&EntryOf(taken[index]));
      }
      for (std::size_t index = 0; index < count; ++index) {
        visit(p, taken[index]);
      }
      visited += count;

      if (gray.size() <= kShareAbove || !sHelped) {
        continue;
      }
      if (shared.poolSize.load(std::memory_order_relaxed) != 0u) {
        if (
          visited >= kSpreadAfter && shared.here.load(std::memory_order_relaxed) * 2u < sParticipants.size() &&
          shared.rounds < kMaxRounds
        ) {
          shared.again.store(true, std::memory_order_relaxed);
        }
      } else {
        const std::lock_guard lock(shared.mutex);
        const std::size_t give = gray.size() / 2u;
        shared.pool.insert(shared.pool.end(), gray.end() - static_cast<std::ptrdiff_t>(give), gray.end());
        gray.resize(gray.size() - give);
        shared.poolSize.store(shared.pool.size(), std::memory_order_relaxed);
      }
    }
  }

  /**
   * `ParticipateUnguarded`; what it throws (memory for a list) ends the round for everyone and goes to the caller.
   */
  template <class Source, class Visit>
  void Participate(
    Participant& p,
    Vector<Bits>& gray,
    Shared& shared,
    Source&& source,
    Visit&& visit
  )
  {
    try {
      ParticipateUnguarded(p, gray, shared, source, visit);
    } catch (...) {
      shared.failed.store(true, std::memory_order_relaxed);
      throw;
    }
  }

  /**
   * Hands out [0, count) in runs of `grain` to whoever asks.
   */
  struct Counter
  {
    std::size_t count = 0;
    std::size_t grain = 1;
    std::atomic<std::size_t> next{0};

    [[nodiscard]] bool Take(
      std::size_t& begin,
      std::size_t& end
    ) noexcept
    {
      if (next.load(std::memory_order_relaxed) >= count) {
        return false;
      }
      begin = next.fetch_add(grain, std::memory_order_relaxed);
      end = std::min(count, begin + grain);
      return begin < count;
    }

    template <class Body>
    void Run(
      Body&& body
    )
    {
      std::size_t begin = 0;
      std::size_t end = 0;
      while (Take(begin, end)) {
        for (std::size_t index = begin; index < end; ++index) {
          body(index);
        }
      }
    }
  };

  /**
   * One collection; its times are for SCFA_LUAGC_TIMING only.
   */
  struct Collection
  {
    global_State* g = nullptr;
    lua_State* state = nullptr;
    GcWorkerPoolInfo pool;
    const char* full = nullptr; // why it marks everything
    std::size_t undecided = 0;
    std::size_t rescued = 0;
    std::size_t written = 0;
    std::size_t gone = 0;  // LuaObjects read before
    std::size_t fresh = 0; // new objects the sweep split
    std::size_t walked = 0;
    std::size_t freed = 0;
    std::size_t freedThreads = 0;
    struct SLap
    {
      const char* name;
      long long wall;
      long long busy; // each round's longest share, added up
      long long mean; // and its mean one
    };
    Vector<SLap> laps;
    long long last = 0;
    long long busy = 0;
    long long mean = 0;
    int rounds = 0;
    int alone = 0;      // rounds the sim thread ran by itself
    bool after = false; // after the step: one thread runs every round, whatever its work

    void Lap(
      const char* const name
    )
    {
      if (last != 0) {
        const long long now = lua::GcTimer::Now();
        laps.push_back(SLap{name, now - last, busy, mean});
        last = now;
        busy = 0;
        mean = 0;
      }
    }
  };
  Collection sNow;

  /**
   * A round: `body` runs once per participant, on as many threads as are free; with little `work` (items of about
   * 50 ns) only once, so it takes everything from what the participants share.
   */
  template <class Body>
  void ForAll(
    Collection& now,
    const std::size_t work,
    Body&& body
  )
  {
    const bool timed = now.last != 0;
    const auto run = [&body, timed](Participant& p) {
      if (!timed) {
        body(p);
        return;
      }
      p.waited = 0;
      p.busy = lua::GcTimer::Now();
      body(p);
      p.busy = lua::GcTimer::Now() - p.busy - p.waited;
    };
    ++now.rounds;
    if (now.after || !now.pool.IsParallel() || work < kSmallWork) {
      ++now.alone;
      run(sParticipants[0]);
      now.busy += sParticipants[0].busy;
      sParticipants[0].busy = 0;
      return;
    }
    now.pool.ParallelFor(sParticipants.size(), 1u, [&run](const std::size_t begin, const std::size_t end) {
      for (std::size_t index = begin; index < end; ++index) {
        run(sParticipants[index]);
      }
    });
    if (timed) {
      long long longest = 0;
      long long sum = 0;
      for (Participant& p : sParticipants) {
        longest = std::max(longest, p.busy);
        sum += p.busy;
        p.busy = 0;
      }
      now.busy += longest;
      now.mean += sum / static_cast<long long>(sParticipants.size());
    }
  }

  /**
   * Moves every participant's `member` behind `target`.
   */
  template <class T>
  void Gather(
    Vector<T>& target,
    Vector<T> Participant::* const member
  )
  {
    for (Participant& p : sParticipants) {
      Vector<T>& part = p.*member;
      target.insert(target.end(), part.begin(), part.end());
      part.clear();
    }
  }

  /**
   * `Participate` on every participant's gray stack; `work` is the source's, see ForAll.
   */
  template <class Source>
  void MarkRound(
    Collection& now,
    const std::size_t work,
    Source&& source
  )
  {
    Shared shared;
    const global_State* const g = now.g;
    while (shared.NextRound()) {
      ForAll(now, shared.Work(work), [&](Participant& p) {
        Participate(p, p.gray, shared, source, [g](Participant& self, const Bits bits) {
          Walk(g, self, bits);
        });
        p.counts.Flush();
      });
    }
  }

  // ---- step 1: what changed

  /**
   * A list's edges in one piece; `flat` takes them when it lies in several.
   */
  [[nodiscard]] std::span<const Bits> EdgesOf(
    const Ref list,
    Vector<Bits>& flat
  )
  {
    if (list <= kEmptyList) {
      return {};
    }
    const std::uint32_t* const words = ListAt(list);
    if (words[2] == kNoList) {
      return {words + kListHeader, words[1]};
    }
    flat.clear();
    EachEdge(list, [&flat](const Bits edge) {
      flat.push_back(edge);
    });
    return flat;
  }

  /**
   * `owner`, which is marked, has the edges of `now` in place of those of `old`: only what differs is touched.
   */
  void Exchange(
    Participant& p,
    const Ref old,
    const Ref now,
    const Bits owner
  )
  {
    const std::span<const Bits> before = EdgesOf(old, p.before);
    const std::span<const Bits> after = EdgesOf(now, p.after);
    p.leaving.clear();
    p.added.clear();
    const auto leaves = [&p, owner](const Bits edge) {
      p.counts.Add(edge, -1);
      Entry& entry = EntryOf(edge);
      if (LoadParent(entry) == owner) {
        StoreParent(entry, owner | kLeaving);
        p.leaving.push_back(edge);
      }
    };
    std::size_t a = 0;
    std::size_t b = 0;
    std::size_t aEnd = before.size();
    std::size_t bEnd = after.size();
    while (aEnd != 0u && bEnd != 0u && before[aEnd - 1u] == after[bEnd - 1u]) {
      --aEnd;
      --bEnd;
    }
    while (a < aEnd && b < bEnd) {
      if (before[a] == after[b]) {
        ++a;
        ++b;
      } else if (a + 1u < aEnd && before[a + 1u] == after[b]) {
        leaves(before[a++]);
      } else if (b + 1u < bEnd && before[a] == after[b + 1u]) {
        p.added.push_back(after[b++]);
      } else {
        leaves(before[a++]);
        p.added.push_back(after[b++]);
      }
    }
    for (; a < aEnd; ++a) {
      leaves(before[a]);
    }
    p.added.insert(
      p.added.end(), after.begin() + static_cast<std::ptrdiff_t>(b), after.begin() + static_cast<std::ptrdiff_t>(bEnd)
    );

    for (const Bits edge : p.added) {
      p.counts.Add(edge, 1);
      if (Entry& entry = EntryOf(edge); LoadParent(entry) == (owner | kLeaving)) {
        StoreParent(entry, owner);
      }
      if (!Marked(edge)) {
        p.named.push_back(Named{edge, owner});
      }
    }
    for (const Bits edge : p.leaving) {
      if (Entry& entry = EntryOf(edge); LoadParent(entry) == (owner | kLeaving)) {
        StoreParent(entry, kParentNone);
        p.lost.push_back(edge);
      }
    }
  }

  /**
   * Reads a marked container again.
   */
  void Reread(
    const global_State* const g,
    Participant& p,
    GCObject* const object,
    Ref& list
  )
  {
    const Bits bits = lua::PointerBits(object);
    const Ref old = list;
    ListWriter writer(p, object->gch.tt == LUA_TTHREAD ? bits | 1u : bits);
    bool open = false;
    ReadInto(g, p, object, [&](const Bits edge) {
      writer.Add(edge);
      if ((edge & kEdgeUpvalue) != 0u && !Marked(edge)) {
        p.named.push_back(Named{edge, bits}); // open at the last collection, perhaps closed since
        open = true;
      }
    });
    if (open) {
      p.functions.push_back(bits);
    }
    if (writer.TakeBackIfSame(old)) {
      return;
    }
    const Ref now = writer.Finish();
    StoreList(list, now);
    Exchange(p, old, now, bits);
    DropList(old);
  }

  /**
   * Whether a function, upvalue or prototype still has exactly the edges of its list. `open(edge)`: an upvalue without
   * a mark.
   */
  template <class Open>
  [[nodiscard]] bool SameEdges(
    GCObject* const object,
    Ref list,
    Open&& open
  )
  {
    std::uint32_t at = 0;
    bool same = list != kNoList;
    ReadOther(object, [&](const Bits edge) {
      while (list > kEmptyList && at == ListAt(list)[1]) {
        list = ListAt(list)[2];
        at = 0;
      }
      same = same && list > kEmptyList && ListAt(list)[kListHeader + at] == edge;
      ++at;
      if ((edge & kEdgeUpvalue) != 0u && !Marked(edge)) {
        open(edge);
      }
    });
    if (!same) {
      return false;
    }
    return list <= kEmptyList || (at == ListAt(list)[1] && ListAt(list)[2] == kNoList);
  }

  /**
   * A big table, read in ranges of slots by whoever has time; the last one to finish a range compares the lists.
   */
  struct BigTable
  {
    struct SRange
    {
      Ref first = kNoList;
      Ref last = kNoList;
    };
    Bits table = 0;
    std::uint32_t mode = 0;
    Ref head = kEmptyList;
    Vector<SRange> ranges;
    std::atomic<std::size_t> next{0};
    std::atomic<std::size_t> left{0};
  };

  struct BigTables
  {
    std::mutex lock;
    std::deque<BigTable> tables;

    void Add(
      const global_State* const g,
      Participant& p,
      const Bits bits
    )
    {
      Table* const h = &ObjectOf(bits)->h;
      ListWriter list(p, bits);
      const std::uint32_t mode = ReadTableHead(g, p, h, [&list](const Bits edge) {
        list.Add(edge);
      });
      const std::lock_guard guard(lock);
      BigTable& big = tables.emplace_back();
      big.table = bits;
      big.mode = mode;
      big.head = list.Finish();
      big.ranges.resize(static_cast<std::size_t>((SlotCount(h) + kSlotsPerRange - 1) / kSlotsPerRange));
      big.left.store(big.ranges.size(), std::memory_order_relaxed);
    }

    /**
     * Whoever adds a table also runs this afterwards, so none is left.
     */
    void Run(
      Participant& p
    )
    {
      for (std::size_t at = 0;; ++at) {
        BigTable* big = nullptr;
        {
          const std::lock_guard guard(lock);
          if (at >= tables.size()) {
            return;
          }
          big = &tables[at];
        }
        for (;;) {
          const std::size_t index = big->next.fetch_add(1u, std::memory_order_relaxed);
          if (index >= big->ranges.size()) {
            break;
          }
          Table* const h = &ObjectOf(big->table)->h;
          const int begin = static_cast<int>(index) * kSlotsPerRange;
          ListWriter list(p, big->table);
          ReadSlots(p, h, big->mode, begin, std::min(begin + kSlotsPerRange, SlotCount(h)), [&list](const Bits edge) {
            list.Add(edge);
          });
          big->ranges[index].first = list.Finish(&big->ranges[index].last);
          if (big->left.fetch_sub(1u, std::memory_order_acq_rel) == 1u) {
            Join(p, *big);
          }
        }
      }
    }

    static void Join(
      Participant& p,
      const BigTable& big
    )
    {
      Ref first = big.head;
      Ref last = first; // the head's one edge fits one piece
      for (const BigTable::SRange& range : big.ranges) {
        if (range.first <= kEmptyList) {
          continue;
        }
        if (first <= kEmptyList) {
          first = range.first;
        } else {
          ListAt(last)[2] = range.first;
        }
        last = range.last;
      }
      Entry& entry = EntryOf(big.table);
      const Ref old = entry.list;
      Exchange(p, old, first, big.table);
      StoreList(entry.list, first);
      DropList(old);
    }
  };

  /**
   * Asks for a container that is read again soon: its entry and header first, then with `further` what those lead to.
   */
  inline void AskForReread(
    const Bits bits,
    const bool further
  ) noexcept
  {
    if (!moho::lua_GcPrefetch) {
      return;
    }
    const Entry& entry = EntryOf(bits);
    const GCObject* const object = ObjectOf(bits);
    if (!further) {
      __builtin_prefetch(&entry);
      __builtin_prefetch(object);
      __builtin_prefetch(reinterpret_cast<const char*>(object) + 64);
      return;
    }
    // Another thread may be giving the container a new list (`StoreList`); either one's memory will do.
    if (const Ref list = __atomic_load_n(&entry.list, __ATOMIC_ACQUIRE); list > kEmptyList) {
      const std::uint32_t* const words = ListAt(list);
      __builtin_prefetch(words);
      __builtin_prefetch(words + 16);
    }
    if (object->gch.tt == LUA_TTABLE) {
      __builtin_prefetch(object->h.node);
      __builtin_prefetch(object->h.array);
    } else if (object->gch.tt == LUA_TTHREAD) {
      const char* const stack = reinterpret_cast<const char*>(object->th.stack);
      for (std::size_t line = 0; line < 4u; ++line) {
        __builtin_prefetch(stack + line * 64u, 1);
      }
      __builtin_prefetch(object->th.base_ci);
      __builtin_prefetch(reinterpret_cast<const char*>(object->th.base_ci) + 64);
      __builtin_prefetch(object->th.stateUserData);
    }
  }

  void RereadWritten(
    const global_State* const g,
    Participant& p,
    BigTables& big,
    const Bits bits
  )
  {
    if (!Marked(bits)) {
      return; // the collection has taken it back already
    }
    GCObject* const object = ObjectOf(bits);
    if (object->gch.tt == LUA_TTABLE) {
      Table* const h = &object->h;
      if (TestBit(sMode, IndexOf(bits))) {
        std::uint32_t before = 0;
        for (const WeakTable& known : sModes) {
          before = known.table == bits ? known.mode : before;
        }
        p.modeChanged = p.modeChanged || ModeOf(g, h) != before;
      }
      if (SlotCount(h) > kBigTable) {
        big.Add(g, p, bits);
        return;
      }
    }
    Reread(g, p, object, EntryOf(bits).list);
  }

  /**
   * Whether the write hooks reported `bits` since the last collection (its slots may be gone).
   */
  [[nodiscard]] inline bool WasWritten(
    const Bits bits
  ) noexcept
  {
    return TestBit(sWritten, IndexOf(bits));
  }

  // ---- the root state's LuaObjects

  [[nodiscard]] LuaState* RootStateOf(
    const global_State* const g
  ) noexcept
  {
    auto* const root = static_cast<LuaState*>(g->mainthread->stateUserData);
    return g->userGCFunction != nullptr && root != nullptr && root == root->m_rootState ? root : nullptr;
  }

  /**
   * Another back link; the sign stays.
   */
  void SetBackLink(
    LuaObject& object,
    LuaObject** const link
  ) noexcept
  {
    const bool isSigned = lua::object_links::IsSigned(object);
    object.m_prev = link;
    if (isSigned) {
      lua::object_links::Sign(object);
    }
  }

  void LinkSentinel(
    LuaObject* const sentinel,
    LuaObject** const link
  ) noexcept
  {
    LuaObject* const next = *link;
    sentinel->m_next = next;
    sentinel->m_prev = link;
    *link = sentinel;
    SetBackLink(*next, &sentinel->m_next);
  }

  void UnlinkSentinel(
    LuaObject* const sentinel
  ) noexcept
  {
    if (sentinel->m_state != nullptr) {
      LuaObject** const link = lua::object_links::BackLink(*sentinel);
      *link = sentinel->m_next;
      SetBackLink(*sentinel->m_next, link);
      sentinel->m_next = nullptr;
      sentinel->m_prev = nullptr;
      sentinel->m_state = nullptr;
    }
  }

  void DropSentinels() noexcept
  {
    for (LuaObject* const sentinel : sSentinels) {
      if (sentinel != nullptr) {
        UnlinkSentinel(sentinel);
      }
    }
  }

  /**
   * Leaves the marker and the sentinels in another state's list, which may be another thread's by now, for that state
   * to reset when it closes. They are few: a process has one sim, and heaps collected in turn never get here.
   */
  void LeaveObjectsOfAnother(
    const LuaState* const root
  ) noexcept
  {
    if (root != sObjectsOf.load(std::memory_order_relaxed)) {
      sSentinels.fill(nullptr);
      sMarker = nullptr;
    }
  }

  /**
   * lua::object_links::UnlinkSigned. Only the collecting thread writes the list: another one, or no room for the list,
   * leaves the kept data unknown. A collection of another heap may miss that, as it keeps nothing of this one.
   */
  void NoteObjectGone(
    const LuaObject& object
  ) noexcept
  {
    if (!sValid.load(std::memory_order_relaxed) || object.m_state != sObjectsOf.load(std::memory_order_relaxed)) {
      return;
    }
    if (sCollector.load(std::memory_order_relaxed) != &sActive) {
      Invalidate();
      return;
    }
    if (const Bits edge = EdgeOf(object.m_object); edge != 0u) {
      try {
        const scfa::MayBeRefused without(scfa::RefusableRequest::ScriptCollector);
        sGone.push_back(edge);
      } catch (const std::bad_alloc&) {
        sValid.store(false, std::memory_order_relaxed);
      }
    }
  }

  /**
   * A second LuaObject that names something is rare: those are counted in a table of their own, one thread at a time.
   */
  void CountTwice()
  {
    for (Participant& p : sParticipants) {
      for (const Bits object : p.twice) {
        ++sTwice[object];
      }
      p.twice.clear();
    }
  }

  /**
   * Whether another LuaObject still names what one that has gone named.
   */
  [[nodiscard]] bool StillNamed(
    const Bits object
  )
  {
    if (const auto more = sTwice.find(object); more != sTwice.end()) {
      const std::lock_guard lock(sTwiceLock);
      if (more->second != 0u) {
        --more->second;
        return true;
      }
    }
    ClearBit(sByObject, IndexOf(object));
    return false;
  }

  /**
   * The list of LuaObjects, or the new ones of it, cut at the sentinels and walked in pieces.
   */
  struct RootWalk
  {
    LuaState* root = nullptr;
    struct Piece
    {
      LuaObject* first = nullptr;
      const LuaObject* stop = nullptr;
      Vector<Bits> edges;
      Vector<LuaObject*> every; // each kNotedth node, to place the sentinels again
      std::size_t nodes = 0;
    };
    Vector<Piece> pieces;
    static constexpr std::size_t kNoted = 128u;

    /**
     * `onlyNew`: what stands before `sMarker`.
     */
    void Plan(
      const global_State* const g,
      const bool onlyNew
    )
    {
      root = RootStateOf(g);
      LeaveObjectsOfAnother(root);
      for (Piece& piece : pieces) {
        piece.edges.clear();
        piece.every.clear();
        piece.nodes = 0;
      }
      if (root == nullptr) {
        pieces.clear();
        return;
      }
      if (onlyNew) {
        pieces.resize(1u);
        pieces.front().first = root->m_headObject.m_next;
        pieces.front().stop = sMarker;
        return;
      }
      // The sentinels still in this list, in list order (sSentinels is kept so).
      Vector<LuaObject*> cuts;
      for (LuaObject* const sentinel : sSentinels) {
        if (sentinel != nullptr && sentinel->m_state == root) {
          cuts.push_back(sentinel);
        }
      }
      pieces.resize(cuts.size() + 1u);
      LuaObject* first = root->m_headObject.m_next;
      for (std::size_t index = 0; index < cuts.size(); ++index) {
        pieces[index].first = first;
        pieces[index].stop = cuts[index];
        first = cuts[index]->m_next;
      }
      pieces.back().first = first;
      pieces.back().stop = reinterpret_cast<const LuaObject*>(&root->m_tailObject);
    }

    void Run(
      Participant& p,
      const std::size_t index
    )
    {
      Piece& piece = pieces[index];
      for (LuaObject* node = piece.first; node != piece.stop; node = node->m_next) {
        __builtin_prefetch(node->m_next, 1);
        if (const Bits edge = EdgeOf(node->m_object); edge != 0u) {
          piece.edges.push_back(edge);
          if (!SetBit(sByObject, IndexOf(edge))) {
            p.twice.push_back(edge & kAddress);
          }
        }
        lua::object_links::Sign(*node);
        if (++piece.nodes % kNoted == 0u) {
          piece.every.push_back(node);
        }
      }
    }

    [[nodiscard]] std::size_t Nodes() const noexcept
    {
      std::size_t nodes = 0;
      for (const Piece& piece : pieces) {
        nodes += piece.nodes;
      }
      return nodes;
    }

    /**
     * The next LuaObject stands before `sMarker`.
     */
    void PlaceMarker()
    {
      sObjectsOf.store(root, std::memory_order_relaxed);
      sCollector.store(&sActive, std::memory_order_relaxed);
      if (root == nullptr) {
        return;
      }
      if (sMarker == nullptr) {
        sMarker = new LuaObject(); // never deleted, as the sentinels
      }
      UnlinkSentinel(sMarker);
      sMarker->m_state = root;
      LinkSentinel(sMarker, &root->m_headObject.m_next);
    }

    /**
     * Places the sentinels evenly again when the longest piece has grown to twice its share.
     */
    void Balance()
    {
      if (root == nullptr) {
        return;
      }
      std::size_t total = 0;
      std::size_t longest = 0;
      std::size_t noted = 0;
      for (const Piece& piece : pieces) {
        total += piece.nodes;
        longest = std::max(longest, piece.nodes);
        noted += piece.every.size();
      }
      if (noted < 2u * kSentinels || longest * kSentinels < 2u * total) {
        return;
      }
      DropSentinels();
      std::size_t seen = 0;
      std::size_t placed = 0;
      for (const Piece& piece : pieces) {
        for (LuaObject* const node : piece.every) {
          ++seen;
          if (placed < kSentinels && seen * (kSentinels + 1u) >= noted * (placed + 1u)) {
            LuaObject*& sentinel = sSentinels[placed];
            if (sentinel == nullptr) {
              sentinel = new LuaObject(); // never deleted: a closing state still resets it
            }
            sentinel->m_state = root;
            LinkSentinel(sentinel, &node->m_next);
            ++placed;
          }
        }
      }
    }
  };
  [[clang::no_destroy]] RootWalk sRootWalk;

  // ---- the object lists as arrays

  /**
   * A stretch of a list, newest first, read by one thread.
   */
  struct ListPart
  {
    Vector<Bits> objects;
    bool ended = true;
  };

  /**
   * The objects from `head` up to `stop`, from their links: a part from each of `starts`, which are on the way in this
   * order. False: they are not, and the parts say nothing.
   */
  [[nodiscard]] bool ReadLinks(
    const GcWorkerPoolInfo& pool,
    GCObject* const head,
    const std::vector<GCObject*>& starts,
    const GCObject* const stop,
    Vector<ListPart>& parts
  )
  {
    parts.clear();
    parts.resize(starts.size() + 1u);
    pool.ParallelFor(parts.size(), 1u, [&](const std::size_t begin, const std::size_t end) {
      for (std::size_t index = begin; index < end; ++index) {
        ListPart& part = parts[index];
        GCObject* object = index == 0u ? head : starts[index - 1u];
        const GCObject* const partEnd = index < starts.size() ? starts[index] : stop;
        for (; object != partEnd; object = object->gch.next) {
          if (object == nullptr || object == stop) {
            part.ended = false;
            break;
          }
          part.objects.push_back(lua::PointerBits(object));
        }
      }
    });
    return std::all_of(parts.begin(), parts.end(), [](const ListPart& part) {
      return part.ended;
    });
  }

  /**
   * `list` from its links, whole (after the kept data became unknown); this collection asks every slot.
   */
  void ReadList(
    const GcWorkerPoolInfo& pool,
    const global_State* const g,
    const sweep_boundaries::EList list,
    GCObject* const head
  )
  {
    Vector<ListPart> parts;
    if (!ReadLinks(pool, head, parallel_sweep::ListStarts(g, list), nullptr, parts)) { // another list's boundaries
      (void)ReadLinks(pool, head, {}, nullptr, parts);
    }
    std::size_t size = 0;
    for (const ListPart& part : parts) {
      size += part.objects.size();
    }
    KeptList& kept = sKept[list];
    kept.slots.resize(size);
    kept.going.assign(size / 64u + 1u, 0u);
    kept.byHeader.clear();
    kept.holes = 0;
    kept.asked = 0;
    kept.finalized = 0;
    Vector<std::size_t> ends; // one past the slot of each part's first object
    for (std::size_t at = size; const ListPart& part : parts) {
      ends.push_back(at);
      at -= part.objects.size();
    }
    pool.ParallelFor(parts.size(), 1u, [&](const std::size_t begin, const std::size_t end) {
      for (std::size_t index = begin; index < end; ++index) {
        std::size_t place = ends[index];
        for (const Bits bits : parts[index].objects) {
          --place;
          kept.slots[place] = bits;
          EntryOf(bits).place = static_cast<std::uint32_t>(place);
        }
      }
    });
  }

  void ReadStrings(
    const GcWorkerPoolInfo& pool,
    const global_State* const g
  )
  {
    constexpr std::size_t kBuckets = 4096u; // per part
    const std::size_t size = static_cast<std::size_t>(g->strt.size);
    Vector<Vector<Bits>> parts((size + kBuckets - 1u) / kBuckets);
    pool.ParallelFor(parts.size(), 1u, [&](const std::size_t begin, const std::size_t end) {
      for (std::size_t part = begin; part < end; ++part) {
        const std::size_t stop = std::min(size, (part + 1u) * kBuckets);
        for (std::size_t bucket = part * kBuckets; bucket < stop; ++bucket) {
          for (GCObject* object = g->strt.hash[bucket]; object != nullptr; object = object->gch.next) {
            parts[part].push_back(lua::PointerBits(object));
          }
        }
      }
    });
    sStringSuspects.clear();
    for (const Vector<Bits>& part : parts) {
      sStringSuspects.insert(sStringSuspects.end(), part.begin(), part.end());
    }
  }

  bool sLinkedElsewhere = false; // since the last collection, by another thread than the sim

  /**
   * How many objects every thread together linked into a list since the last sweep; -1: nobody counted them.
   */
  [[nodiscard]] std::size_t LinkedSinceSweep(
    const global_State* const g,
    const sweep_boundaries::EList list
  ) noexcept
  {
    const sweep_boundaries::HeapBoundaries* const b = sweep_boundaries::FindBoundaries(g);
    return b == nullptr ? static_cast<std::size_t>(-1)
                        : (b->linked[list].size() + 1u) * sweep_boundaries::kObjectsPerBoundary - b->countdown[list];
  }

  /**
   * The objects linked into one list since the last collection, newest first.
   */
  struct ListView
  {
    Vector<Bits> fresh;
    std::vector<GCObject*> log; // instead of `fresh`: the log itself, oldest first
    GCObject* head = nullptr;
    std::atomic<bool> broken{false};

    [[nodiscard]] std::size_t Size() const noexcept
    {
      return log.empty() ? fresh.size() : log.size();
    }

    [[nodiscard]] Bits At(
      const std::size_t index
    ) const noexcept
    {
      return log.empty() ? fresh[index] : lua::PointerBits(log[log.size() - 1u - index]);
    }

    void Clear() noexcept
    {
      fresh.clear();
      log.clear();
    }

    void Plan(
      const global_State* const g,
      const sweep_boundaries::EList list,
      GCObject* const listHead
    )
    {
      Clear();
      head = listHead;
      broken.store(false, std::memory_order_relaxed);
      lua::gc_log::Log& made = lua::gc_log::Current();
      bool elsewhere = made.g != g;
      if (list == sweep_boundaries::kListObjects) {
        link_log::Log& log = link_log::tLog;
        elsewhere = elsewhere || log.g != g || log.objects.size() != LinkedSinceSweep(g, list);
        if (!elsewhere) {
          this->log.swap(log.objects);
        }
        log.objects.clear();
      } else {
        elsewhere = elsewhere || sLinkedElsewhere;
        std::vector<Bits>& linked = made.made[list];
        fresh.assign(linked.rbegin(), linked.rend());
        linked.clear();
      }
      const Bits first = Size() != 0u ? At(0u) : sKept[list].Top();
      broken.store(elsewhere || lua::PointerBits(head) != first, std::memory_order_relaxed);
      if (moho::lua_GcCheck && !elsewhere) {
        Check(0u, Size(), sKept[list]);
        if (broken.load(std::memory_order_relaxed)) {
          scfa::Warnf("[GCCHECK] lua_GcUpdate: the log of new objects of list %d misses some", static_cast<int>(list));
        }
      }
    }

    /**
     * lua_GcCheck: the links of fresh[begin, end), with which these and the array are the list.
     */
    void Check(
      const std::size_t begin,
      const std::size_t end,
      const KeptList& kept
    ) noexcept
    {
      for (std::size_t index = begin; index < end; ++index) {
        if (index + 8u < end) {
          __builtin_prefetch(ObjectOf(At(index + 8u)));
        }
        const Bits next = index + 1u < Size() ? At(index + 1u) : kept.Top();
        if (lua::PointerBits(ObjectOf(At(index))->gch.next) != next) {
          broken.store(true, std::memory_order_relaxed);
          return;
        }
      }
    }

    /**
     * The log does not have them all (another thread linked something, or it was full): the new objects from the
     * links.
     */
    void Repair(
      const GcWorkerPoolInfo& pool,
      const global_State* const g,
      const sweep_boundaries::EList list
    )
    {
      if (!broken.load(std::memory_order_relaxed)) {
        return;
      }
      Clear();
      const Bits top = sKept[list].Top();
      const GCObject* const stop = top != 0u ? ObjectOf(top) : nullptr;
      if (head == stop) {
        return;
      }
      ++sRereads;
      std::vector<GCObject*> starts;
      if (
        const sweep_boundaries::HeapBoundaries* const b = sweep_boundaries::FindBoundaries(g);
        b != nullptr && list == sweep_boundaries::kListObjects
      ) { // nothing leaves this list between two sweeps
        starts.assign(b->linked[list].rbegin(), b->linked[list].rend());
      }
      Vector<ListPart> parts;
      if (!ReadLinks(pool, head, starts, stop, parts) && !ReadLinks(pool, head, {}, stop, parts)) {
        throw std::logic_error("lua_GcUpdate: the survivors are not on their list");
      }
      for (const ListPart& part : parts) {
        fresh.insert(fresh.end(), part.objects.begin(), part.objects.end());
      }
    }
  };
  [[clang::no_destroy]] std::array<ListView, sweep_boundaries::kListCount> sViews;

  // ---- between two collections

  /**
   * How much scratch memory the collections need. What a load or a full mark made large goes back when none of the
   * next `kIdle` needs a quarter of it: soon enough to matter, and a second large one finds it still there.
   */
  struct ScratchNeeds
  {
    static constexpr int kIdle = 8;

    std::size_t grownFor = 0; // objects of the largest collection since the last time
    std::size_t largest = 0;  // of those since the last that needed a quarter of it
    std::size_t pieces = 0;   // of gather memory, by this collection
    std::size_t mostPieces = 0;
    int idle = 0;
    bool giveBack = false; // for `Between`

    void NotePieces(
      const std::size_t used
    ) noexcept
    {
      pieces = std::max(pieces, used);
    }

    /**
     * After a collection that dealt with so many objects.
     */
    void Note(
      const std::size_t objects
    ) noexcept
    {
      const std::size_t used = std::exchange(pieces, 0u);
      if (used > sGatherWanted * kGatherPieces) {
        sGatherWanted = GatherBlocksFor(used);
      }
      if (objects * 4u >= grownFor) { // what a give-back that was cut off has left stays, too
        sGatherWanted = std::max(sGatherWanted, GatherBlocksFor(used));
        Restart(std::max(grownFor, objects));
        return;
      }
      largest = std::max(largest, objects);
      mostPieces = std::max(mostPieces, used);
      if (giveBack || ++idle == kIdle) {
        sGatherWanted = GatherBlocksFor(mostPieces);
        giveBack = true;
      }
    }

    /**
     * Everything went back. Until then a collection is measured by the one the memory is from.
     */
    void NoteGiven() noexcept
    {
      Restart(largest);
    }

    void Restart(
      const std::size_t objects
    ) noexcept
    {
      grownFor = objects;
      largest = mostPieces = 0;
      idle = 0;
      giveBack = false;
    }

    /**
     * Half as much again, so that the next collections find enough.
     */
    [[nodiscard]] static std::size_t GatherBlocksFor(
      const std::size_t pieces
    ) noexcept
    {
      return std::min(sGatherMemory.size(), (pieces + pieces / 2u) / kGatherPieces + 1u);
    }
  };
  ScratchNeeds sNeeds;

  /**
   * How many of `sGatherMemory` are to stand ready now.
   */
  [[nodiscard]] std::size_t GatherBlocks() noexcept
  {
    const std::size_t chunks = sChunksReady.load(std::memory_order_relaxed);
    return std::min(sGatherWanted, (chunks + kChunksPerGather - 1u) / kChunksPerGather);
  }

  /**
   * One more block of gather memory; without `pages` they come with their first use. False: no room.
   */
  [[nodiscard]] bool PlaceGather(
    const bool pages
  ) noexcept
  {
    const std::size_t at = sGatherReady.load(std::memory_order_relaxed);
    sGatherMemory[at] = TakeMemory<std::byte>(kGatherBlock);
    if (sGatherMemory[at] == nullptr) {
      return false;
    }
    if (pages) {
      MakePages(reinterpret_cast<std::uint64_t*>(sGatherMemory[at]), kGatherBlock / sizeof(std::uint64_t));
    }
    sGatherReady.store(at + 1u, std::memory_order_relaxed);
    return true;
  }

  /**
   * Gives back the memory of vectors that use under a quarter of it, from the `at`-th on. False: none left.
   */
  [[nodiscard]] bool GiveBackVectors(std::size_t& at);

  [[clang::no_destroy]] Participant sTidier; // the background job's writer

  /**
   * The work of step 6 in pieces, each far below a millisecond. It reads no Lua object: only the side tables, which
   * nothing else touches until a collection takes them. What isn't done by then may stay undone.
   */
  class Between
  {
  public:
    void Begin() noexcept
    {
      BeginTidying();
      if (sUnknown.empty()) {
        sRecent.clear();
      } else {
        mStep = EStep::Recent;
      }
    }

    /**
     * Only the memory of the lists and arrays.
     */
    void BeginTidying() noexcept
    {
      mStep = EStep::Segments;
      mAt = 0;
    }

    [[nodiscard]] bool Done() const noexcept
    {
      return mStep == EStep::Done;
    }

    void RunPiece() noexcept
    {
      try {
        const scfa::MayBeRefused without(scfa::RefusableRequest::ScriptCollector);
        switch (mStep) {
        case EStep::Recent:
          NoteRecent();
          break;
        case EStep::Search:
          SearchSegment();
          break;
        case EStep::Segments:
          TidySegment();
          break;
        case EStep::Spare:
          MakeSpare();
          break;
        case EStep::Arrays:
          TidyArray();
          break;
        case EStep::Scratch:
          GiveBackScratch();
          break;
        case EStep::Done:
          break;
        }
      } catch (...) { // memory
        Invalidate();
        GiveUp();
      }
    }

    void RunAll() noexcept
    {
      while (!Done()) {
        RunPiece();
      }
    }

    /**
     * `RunAll` for a collection's own thread, but for the memory to give back: that waits for the background thread.
     */
    void RunTidying() noexcept
    {
      while (!Done() && mStep != EStep::Scratch) {
        RunPiece();
      }
      mStep = EStep::Done;
    }

    /**
     * Ends the work where it is, with the side tables as a collection may find them.
     */
    void GiveUp() noexcept
    {
      if (mStep == EStep::Recent || mStep == EStep::Search) {
        ForgetRecent();
      } else if (mStep == EStep::Arrays && mList < sKept.size() && mAt != mOut) {
        Vector<Bits>& slots = sKept[mList].slots; // what moved left as many holes behind it as it closed
        std::fill(
          slots.begin() + static_cast<std::ptrdiff_t>(mOut), slots.begin() + static_cast<std::ptrdiff_t>(mAt), 0u
        );
      }
      mStep = EStep::Done;
    }

  private:
    enum class EStep
    {
      Recent,
      Search,
      Segments,
      Spare,
      Arrays,
      Scratch,
      Done
    };

    static constexpr std::size_t kFilterBits = std::size_t{1} << 18; // 32 KB: most edges end here
    static constexpr std::size_t kPiece = std::size_t{1} << 14;      // objects or slots

    void NoteRecent()
    {
      if (mAt == 0) {
        mFilter.assign(kFilterBits / 64u, 0u);
        for (const Bits edge : sUnknown) {
          const std::size_t bit = IndexOf(edge) & (kFilterBits - 1u);
          mFilter[bit >> 6] |= std::uint64_t{1} << (bit & 63u);
        }
        mLeft = sUnknown.size();
        mThreads = false;
      }
      const std::size_t end = std::min(sRecent.size(), mAt + kPiece);
      for (; mAt < end; ++mAt) {
        (void)SetBit(sNew, IndexOf(sRecent[mAt]));
      }
      if (mAt == sRecent.size()) {
        mStep = EStep::Search;
        mAt = 1;
      }
    }

    /**
     * Gives the objects marked by count that one segment names a parent: a container of K, so one marked before them.
     */
    void SearchSegment()
    {
      if (mAt < sSegmentCount && mLeft != 0u) {
        const std::uint32_t* words = sSegments[mAt]->words;
        const std::uint32_t* const stop = words + sSegments[mAt]->used;
        ++mAt;
        while (words < stop) {
          const Bits owner = words[0] & kAddress;
          const bool thread = (words[0] & 1u) != 0u;
          const std::uint32_t* const list = words + kListHeader;
          const std::uint32_t* const end = list + words[1];
          words = end;
          if (owner == 0u || (thread && !mThreads)) {
            continue; // what a coroutine names it lets go soon: only when nothing else names it
          }
          for (const std::uint32_t* edge = list; edge < end; ++edge) {
            const std::size_t bit = IndexOf(*edge) & (kFilterBits - 1u);
            if ((mFilter[bit >> 6] >> (bit & 63u) & 1u) == 0u) [[likely]] {
              continue;
            }
            if (
              Entry& entry = EntryOf(*edge); entry.parent == kParentUnknown &&
              (owner == sMainBits || (Marked(owner) && !TestBit(sNew, IndexOf(owner))))
            ) {
              entry.parent = owner;
              --mLeft;
            }
          }
        }
        return;
      }
      if (!std::exchange(mThreads, true) && mLeft != 0u) {
        mAt = 1;
        return;
      }
      ForgetRecent();
      BeginTidying();
    }

    void ForgetRecent() noexcept
    {
      std::memset(sNew, 0, sWordsUsed * sizeof(std::uint64_t));
      sRecent.clear();
    }

    /**
     * Empties the next segment that is mostly dropped lists.
     */
    void TidySegment()
    {
      if (mAt == 0) {
        mAt = 1;
        mCount = sSegmentCount;
      }
      for (; mAt < mCount; ++mAt) {
        Segment& segment = *sSegments[mAt];
        const std::uint32_t dropped = segment.dropped.load(std::memory_order_relaxed);
        if (segment.open || segment.used == 0u || dropped * 2u <= segment.used) {
          continue;
        }
        for (std::uint32_t at = 0; at < segment.used;) {
          const std::uint32_t* const words = segment.words + at;
          at += static_cast<std::uint32_t>(kListHeader) + words[1];
          if (words[0] == 0u) {
            continue;
          }
          const Bits owner = words[0] & kAddress;
          Ref& list = owner == sMainBits ? sMainList : EntryOf(owner).list;
          const Ref old = list;
          ListWriter copy(sTidier, words[0]);
          EachEdge(old, [&copy](const Bits edge) {
            copy.Add(edge);
          });
          if (
            moho::gLuaGcUpdateTidyFails.load(std::memory_order_relaxed) > 0 &&
            moho::gLuaGcUpdateTidyFails.fetch_sub(1, std::memory_order_relaxed) == 1
          ) {
            scfa::MemoryRefused::Throw(0);
          }
          list = copy.Finish();
          DropList(old); // with all its pieces, this one among them
        }
        segment.used = 0;
        segment.dropped.store(0u, std::memory_order_relaxed);
        sFreeSegments.push_back(static_cast<std::uint32_t>(mAt++));
        return;
      }
      mStep = EStep::Spare;
    }

    void MakeSpare()
    {
      if (sFreeSegments.size() < kSpareSegments && sSegmentCount < SegmentLimit()) {
        AddFreeSegment();
        return;
      }
      if (sGatherReady.load(std::memory_order_relaxed) < GatherBlocks() && PlaceGather(true)) {
        return;
      }
      mStep = EStep::Arrays;
      mList = 0;
      mAt = mOut = 0;
    }

    /**
     * Closes the holes of an array when they are a quarter of it, and leaves room for what comes.
     */
    void TidyArray()
    {
      KeptList& kept = sKept[mList];
      Vector<Bits>& slots = kept.slots;
      if (mAt != 0u || (kept.holes > 4096u && kept.holes * 4u > slots.size())) {
        const std::size_t end = std::min(slots.size(), mAt + kPiece);
        for (; mAt < end; ++mAt) {
          if (const Bits bits = slots[mAt]; bits != 0u) {
            slots[mOut] = bits;
            EntryOf(bits).place = static_cast<std::uint32_t>(mOut);
            ++mOut;
          }
        }
        if (mAt != slots.size()) {
          return;
        }
        slots.resize(mOut);
        kept.holes = 0;
        mAt = mOut; // for `GiveUp`, should the memory below run out
      }
      if (slots.capacity() < slots.size() + slots.size() / 4u) {
        const std::size_t size = slots.size();
        slots.resize(size + size / 2u); // written, so that the pages are there, not only reserved
        slots.resize(size);
        const std::size_t going = kept.going.size();
        kept.going.resize(slots.capacity() / 64u + 1u);
        kept.going.resize(going);
      }
      mAt = mOut = 0;
      if (++mList == sKept.size()) {
        mStep = sNeeds.giveBack ? EStep::Scratch : EStep::Done;
      }
    }

    /**
     * Gives back what only far larger collections used, one block per piece.
     */
    void GiveBackScratch()
    {
      if (const int hold = moho::gLuaGcUpdateHoldGiveBackUs.load(std::memory_order_relaxed); hold > 0) {
        std::this_thread::sleep_for(std::chrono::microseconds(hold));
      }
      if (const std::size_t ready = sGatherReady.load(std::memory_order_relaxed); ready > sGatherWanted) {
        sGatherReady.store(ready - 1u, std::memory_order_relaxed);
        GiveBack(sGatherMemory[ready - 1u], kGatherBlock);
        return;
      }
      if (GiveBackVectors(mAt)) {
        return;
      }
      sNeeds.NoteGiven();
      ++sGiveBacks;
      mStep = EStep::Done;
    }

    EStep mStep = EStep::Done;
    std::size_t mAt = 0; // the step's next object, segment or slot
    std::size_t mCount = 0;
    std::size_t mLeft = 0; // objects without a parent
    bool mThreads = false; // the second pass, for those only coroutines name
    std::size_t mList = 0;
    std::size_t mOut = 0;
    Vector<std::uint64_t> mFilter;
  };
  [[clang::no_destroy]] Between sBetween;

  constexpr std::size_t kChunksAhead = 2u; // 16 MB of heap
  constexpr std::size_t kChunkBytes = kChunkEntries * sizeof(Entry);
  std::size_t sPagesTouched = 0; // of the chunk after the ready ones

  /**
   * Room for the side tables of one more chunk. False: none left.
   */
  [[nodiscard]] bool PlaceChunk() noexcept
  {
    const std::size_t chunk = sChunksReady.load(std::memory_order_relaxed);
    if (chunk >= sEntries.size() || (chunk + 1u) * kChunkBytes > MaxSideBytes()) {
      return false;
    }
    if (sEntries[chunk] == nullptr) {
      sEntries[chunk] = TakeMemory<Entry>(kChunkBytes);
    }
    return sEntries[chunk] != nullptr;
  }

  void FinishChunk() noexcept
  {
    sPagesTouched = 0;
    sChunksReady.fetch_add(1u, std::memory_order_relaxed);
  }

  /**
   * Puts the next pages of the side tables ahead of the heap in memory. False: none left.
   */
  [[nodiscard]] bool TouchAhead() noexcept
  {
    constexpr std::size_t kPage = 4096u;
    constexpr std::size_t kPagesPerPiece = 64u;
    constexpr std::size_t kEntryPages = kChunkBytes / kPage;
    if (!PlaceChunk()) {
      return false;
    }
    const std::size_t chunk = sChunksReady.load(std::memory_order_relaxed);
    if (const std::size_t pages = std::min(kEntryPages - sPagesTouched, kPagesPerPiece); pages != 0u) {
      auto* const words = reinterpret_cast<std::uint32_t*>(sEntries[chunk]);
      MakePages(words + sPagesTouched * (kPage / sizeof(*words)), pages * (kPage / sizeof(*words)));
      sPagesTouched += pages;
      return true;
    }
    if (sSegmentCount <= (chunk + 1u) * kSegmentsPerChunk && sSegmentCount < SegmentLimit()) {
      try {
        const scfa::MayBeRefused without(scfa::RefusableRequest::ScriptCollector);
        AddFreeSegment();
      } catch (const std::bad_alloc&) {
        return false;
      }
      return true;
    }
    constexpr std::size_t kWords = kChunkEntries / 64u;
    for (std::uint64_t* const words : {sMarks, sWritten, sMode, sNew}) {
      MakePages(words + chunk * kWords, kWords);
    }
    if (chunk == 0u) {
      MakePages(sWrittenList, kWrittenReady);
    }
    FinishChunk();
    if (sGatherReady.load(std::memory_order_relaxed) < GatherBlocks()) {
      (void)PlaceGather(true);
    }
    return true;
  }

  void NoteGrowth(std::size_t committedBytes) noexcept;

  void ReleasePiece() noexcept;
  void SweepObjects() noexcept;

  /**
   * The thread between two collections: the work each one leaves, the side tables for a heap that grows, so that no
   * collection waits for thousands of page faults, and their release. A collection waits only for the piece this
   * thread is in. Nobody ends the thread: with no heap to follow it sleeps, until the next game or the program's end.
   */
  class Background
  {
  public:
    /**
     * After a collection: the thread goes on with the work it leaves (`work`), or only with the side tables ahead of
     * the heap.
     */
    void Start(
      const bool work
    )
    {
      if (work) {
        sBetween.Begin();
      }
      const bool started = HasThread();
      if (!started) {
        sBetween.RunAll();
      }
      Rest(started);
      if (started) {
        lua::gArenaGrown.store(&NoteGrowth, std::memory_order_release);
      }
    }

    /**
     * After a collection that left `SweepObjects`: the thread does that and nothing else until `TakeSweep`. False: it
     * doesn't run.
     */
    [[nodiscard]] bool StartSweep()
    {
      if (!HasThread()) {
        return false;
      }
      {
        const std::lock_guard lock(mMutex);
        mSweep = true;
      }
      Rest(true);
      return true;
    }

    /**
     * `Take` after `StartSweep`: whether the thread has swept. It has not if it got no core by now.
     */
    [[nodiscard]] bool TakeSweep()
    {
      (void)Take();
      return !std::exchange(mSweep, false);
    }

    /**
     * After a collection that left nothing new here.
     */
    void Rest() noexcept
    {
      Rest(mThread.joinable());
    }

    /**
     * After a collection that has no use for the memory, nor will the next ones.
     */
    void RestWithoutHeap() noexcept
    {
      {
        const std::lock_guard lock(mMutex);
        DropHeap();
      }
      Rest();
    }

    /**
     * Any thread: `g` closes. A collection of another heap that runs meanwhile may have taken the memory over.
     */
    void Release(
      const global_State* const g
    ) noexcept
    {
      {
        const std::lock_guard lock(mMutex);
        if (sHeap.load(std::memory_order_relaxed) != g) {
          return;
        }
        DropHeap();
        ReleaseWithoutThread();
      }
      mWake.notify_all();
    }

    /**
     * From here to `Start` or `Rest` the thread stands still. Returns whether its work was done; else the caller goes
     * on with it or gives it up.
     */
    [[nodiscard]] bool Take()
    {
      mHurry.store(true, std::memory_order_relaxed);
      std::unique_lock lock(mMutex);
      mDone.wait(lock, [this] {
        return !mBusy;
      });
      mState = EState::Taken;
      mHurry.store(false, std::memory_order_relaxed);
      return sBetween.Done();
    }

    /**
     * `Take` for a collection. Parents that weren't looked for cost it some work, nothing else; the lists' memory is
     * tidied here when the thread has had no time for it several collections in a row.
     */
    void TakeForCollection()
    {
      constexpr int kMostMissed = 4;
      if (Take()) {
        mMissed = 0;
        return;
      }
      sBetween.GiveUp();
      if (++mMissed == kMostMissed) {
        mMissed = 0;
        sBetween.BeginTidying();
        sBetween.RunTidying();
      }
    }

    void Grow()
    {
      {
        const std::lock_guard lock(mMutex); // or the thread could miss it on its way to sleep
      }
      mWake.notify_all();
    }

  private:
    enum class EState
    {
      Runs,
      Taken // by a collection
    };

    [[nodiscard]] bool HasThread()
    {
      if (!mThread.joinable()) {
        // The placement comes from here, so that the thread builds no static object (see CSimWorkerPool::Impl::Start).
        using moho::EThreadRole;
        const moho::SThreadPlacement placement = moho::PlacementFor(EThreadRole::SimCollector);
        try {
          mThread = std::thread([this, placement] {
            Main(placement);
          });
        } catch (const std::system_error&) {
          return false;
        }
      }
      return true;
    }

    void Rest(
      const bool started
    ) noexcept
    {
      {
        const std::lock_guard lock(mMutex);
        mStarted = started;
        mYield = moho::lua_GcBetweenYields;
        mState = EState::Runs;
        ReleaseWithoutThread();
      }
      mWake.notify_all();
    }

    // The next four: the caller holds the lock.

    void DropHeap() noexcept
    {
      Invalidate();
      sFollows.store(false, std::memory_order_relaxed);
      sChunksWanted.store(0u, std::memory_order_relaxed);
      sHeap.store(nullptr, std::memory_order_relaxed);
    }

    [[nodiscard]] bool HasMemoryToRelease() const noexcept
    {
      return mState == EState::Runs && sHeap.load(std::memory_order_relaxed) == nullptr &&
        sMemory.load(std::memory_order_relaxed) != 0u;
    }

    void ReleaseWithoutThread() noexcept
    {
      while (!mStarted && HasMemoryToRelease()) {
        ReleasePiece();
      }
    }

    [[nodiscard]] bool HasWork() const noexcept
    {
      if (mState != EState::Runs || mHurry.load(std::memory_order_relaxed)) {
        return false;
      }
      if (sHeap.load(std::memory_order_relaxed) == nullptr) {
        return HasMemoryToRelease();
      }
      return mSweep || !sBetween.Done() ||
        sChunksReady.load(std::memory_order_relaxed) < sChunksWanted.load(std::memory_order_relaxed);
    }

    /**
     * `lua_GcBetweenYields`, asked before each piece. The sim's thread wakes this one inside its step, and on a full
     * machine the system gives the woken one the processor at once: the step then waits for a whole piece of work.
     */
    void ChooseClaim(
      [[maybe_unused]] const bool yields
    ) noexcept
    {
#if SCFA_PLATFORM_LINUX // system/threads-and-programs#urgency-of-a-thread
      // SCHED_BATCH: its share stays equal, only the claim at a wake goes.
      using platform::posix::ThreadWork;
      if (yields != mYields && platform::posix::SetThreadWork(yields ? ThreadWork::Loader : ThreadWork::Sim)) {
        mYields = yields;
      }
#endif
    }

    void Main(
      const moho::SThreadPlacement placement
    )
    {
      scfa::SetThreadName(0xFFFFFFFFu, "SimGcBetween");
      moho::PlaceCurrentThread(placement);
      std::unique_lock lock(mMutex);
      for (;;) {
        mWake.wait(lock, [this] {
          return HasWork();
        });
        if (const int hold = moho::gLuaGcUpdateHoldUs.load(std::memory_order_relaxed); hold > 0) { // it gets no core
          lock.unlock();
          std::this_thread::sleep_for(std::chrono::microseconds(hold));
          lock.lock();
          if (!HasWork()) {
            continue;
          }
        }
        mBusy = true;
        const bool release = HasMemoryToRelease();
        const bool sweep = !release && std::exchange(mSweep, false);
        const bool yields = mYield;
        lock.unlock();
        ChooseClaim(yields);
        if (release) {
          ReleasePiece();
        } else if (sweep) {
          SweepObjects();
        } else if (!sBetween.Done()) {
          sBetween.RunPiece();
        } else if (!TouchAhead()) {
          sChunksWanted.store(0u, std::memory_order_relaxed);
        }
        lock.lock();
        mBusy = false;
        if (mHurry.load(std::memory_order_relaxed)) {
          mDone.notify_all();
        }
      }
    }

    std::mutex mMutex;
    std::condition_variable mWake;
    std::condition_variable mDone;
    std::atomic<bool> mHurry{false}; // a collection waits
    bool mBusy = false;              // with a piece
    bool mStarted = false;
    bool mSweep = false; // to be done, before anything else
    bool mYield = false; // `lua_GcBetweenYields` as the sim's thread last saw it
    int mMissed = 0;     // collections in a row that found the work undone
    EState mState = EState::Runs;
    std::thread mThread;
    /**
     * The thread's own: what `ChooseClaim` last asked for.
     */
    [[maybe_unused]] bool mYields = false;
  };
  [[clang::no_destroy]] Background sBackground;

  /**
   * The new objects are no longer noted.
   */
  void DropLog() noexcept
  {
    lua::gc_log::Log& made = lua::gc_log::Current();
    if (link_log::tLog.g == made.g) {
      link_log::tLog = link_log::Log();
    }
    made = lua::gc_log::Log();
    lua::gc_log::gHeap.store(nullptr, std::memory_order_relaxed);
    lua::gc_log::gLog.store(nullptr, std::memory_order_relaxed);
  }

  /**
   * `g` closes: the memory of what was kept about it goes. Its marks stay behind, and what comes to those addresses
   * next must not be taken for its objects.
   */
  void Forget(
    const global_State* const g
  ) noexcept
  {
    if (lua::gc_log::Current().g == g) {
      DropLog();
    }
    if (sHeap.load(std::memory_order_relaxed) == g) {
      sLengths.Drop();
      sBackground.Release(g);
    }
  }

  /**
   * `lua::gArenaGrown`
   */
  void NoteGrowth(
    const std::size_t committedBytes
  ) noexcept
  {
    const std::size_t chunks =
      std::min(sEntries.size(), (committedBytes >> (kIndexShift + kChunkShift)) + 1u + kChunksAhead);
    if (chunks > sChunksWanted.load(std::memory_order_relaxed) && sFollows.load(std::memory_order_relaxed)) {
      sChunksWanted.store(chunks, std::memory_order_relaxed);
      sBackground.Grow();
    }
  }

  // ---- one collection

  /**
   * The tables that no hook uses.
   */
  void GiveBackTables() noexcept
  {
    GiveBack(sMode, kRangeBits / 8u);
    GiveBack(sNew, kRangeBits / 8u);
    GiveBack(sByObject, kRangeBits / 8u);
  }

  [[nodiscard]] bool AllocateTables()
  {
    if (sNew != nullptr) {
      return true;
    }
    // Given back never, so not counted as memory of the heap: a hook on another thread may be using them.
    if (sMarks == nullptr) {
      sMarks = static_cast<std::uint64_t*>(lua::LargeBufferAllocate(kRangeBits / 8u));
    }
    if (sWritten == nullptr) {
      sWritten = static_cast<std::uint64_t*>(lua::LargeBufferAllocate(kRangeBits / 8u));
    }
    if (sWrittenList == nullptr) {
      sWrittenList = static_cast<Bits*>(lua::LargeBufferAllocate(kMaxWritten * sizeof(Bits)));
    }
    sMode = TakeMemory<std::uint64_t>(kRangeBits / 8u);
    sNew = TakeMemory<std::uint64_t>(kRangeBits / 8u);
    sByObject = TakeMemory<std::uint64_t>(kRangeBits / 8u);
    if (
      sMarks == nullptr || sWritten == nullptr || sMode == nullptr || sNew == nullptr || sByObject == nullptr ||
      sWrittenList == nullptr
    ) {
      GiveBackTables();
      return false;
    }
    return true;
  }

  /**
   * The side tables over the range as far as it is used now. False when memory is short, or they would take too much.
   */
  [[nodiscard]] bool CoverRange()
  {
    std::uintptr_t base = 0;
    std::size_t bytes = 0;
    lua::ArenaUsedRange(base, bytes);
    if (const Bits bits = lua::PointerBits(reinterpret_cast<const void*>(base)); sBase != bits) {
      sBase = bits; // once: the hooks read it on any thread
    }
    const std::size_t used = (bytes + (std::size_t{1} << kIndexShift) - 1u) >> kIndexShift;
    if (used > kRangeBits || used * sizeof(Entry) + sSegmentCount * kSegmentBytes > MaxSideBytes()) {
      return false;
    }
    sChunksUsed = (used + kChunkEntries - 1u) >> kChunkShift;
    while (sChunksReady.load(std::memory_order_relaxed) < sChunksUsed) {
      if (!PlaceChunk()) { // its pages come with their first use
        return false;
      }
      FinishChunk();
    }
    while (sGatherReady.load(std::memory_order_relaxed) < GatherBlocks() && PlaceGather(false)) {}
    sWordsUsed = std::max(sWordsUsed, (used + 63u) / 64u);
    return true;
  }

  // ---- what the sweep keeps beside the lists

  /**
   * What goes from one stretch of a list, in list order.
   */
  struct SweepPart
  {
    Vector<Bits> dead; // unless it is freed at once
    // What freeing coroutines leaves to the sim's thread: upvalues to link, and the wrappers `coroutine.resume` made.
    Vector<Bits> closed;
    Vector<LuaPlus::LuaState*> wrappers;
    std::size_t live = 0;
    lu_mem refund = 0; // of `nblocks`, for what was freed
  };
  [[clang::no_destroy]] Vector<SweepPart> sSweepParts;
  [[clang::no_destroy]] Vector<lua::ArenaFreeList> sGathered; // by part
  std::atomic<std::size_t> sGatherNext{0};                    // the next free piece of `sGatherMemory`
  [[clang::no_destroy]] std::mutex sGatherLock;
  [[clang::no_destroy]] Vector<std::unique_ptr<std::byte[]>> sGatherMore; // beyond it: blocks far smaller than usual
  Bits* sStays = nullptr;                                                 // each part's survivors at the part's start
  std::size_t sStaysSize = 0;

  /**
   * Calls `visit` with every vector that a large collection makes large and a small one needs little of.
   */
  template <class Visit>
  void EachScratch(
    Visit&& visit
  )
  {
    const auto each = [&visit](auto&... vectors) {
      (visit(vectors), ...);
    };
    const auto participant = [&](Participant& p) {
      each(p.gray, p.lost, p.undecided, p.named, p.rescued, p.unknown, p.recent, p.twice, p.staticChildren);
      each(p.held, p.functions, p.weakWritten, p.shrink, p.strings, p.byHeader, p.weak, p.weakKept, p.weakKeys);
      each(p.weakLater, p.weakEmpty, p.modes, p.removed, p.removedKept, p.dying, p.leaving, p.added, p.before, p.after);
      for (Vector<Bits>& suspects : p.suspects) {
        visit(suspects);
      }
    };
    for (Participant& p : sParticipants) {
      participant(p);
    }
    participant(sTidier);
    for (ListView& view : sViews) {
      each(view.fresh, view.log);
    }
    for (Vector<Bits>& suspects : sSuspects) {
      visit(suspects);
    }
    for (SweepPart& part : sSweepParts) {
      each(part.dead, part.closed, part.wrappers);
    }
    for (RootWalk::Piece& piece : sRootWalk.pieces) {
      each(piece.edges, piece.every);
    }
    // Not `sAside` and `sGone`: the sim's thread uses them while this one gives the others back.
    each(sUndecided, sUnknown, sRecent, sFunctions, sStaticChildren, sKeptOfDropped, sHeld);
    each(sWeak, sWeakEmpty, sModes, sRemoved, sStringsByHeader, sStringSuspects, sPool);
  }

  [[nodiscard]] bool GiveBackVectors(
    std::size_t& at
  )
  {
    constexpr std::size_t kSmall = std::size_t{1} << 12;
    constexpr std::size_t kPiece = std::size_t{1} << 19;
    // What the first ones hold means nothing between two collections.
    if (sStays != nullptr) {
      GiveBack(sStays, std::exchange(sStaysSize, 0u) * sizeof(Bits));
      return true;
    }
    std::size_t given = 0;
    if (sSweepParts.capacity() != 0u) {
      for (; !sSweepParts.empty() && given < kPiece; sSweepParts.pop_back()) {
        given += sSweepParts.back().dead.capacity() * sizeof(Bits);
      }
      if (sSweepParts.empty()) {
        sSweepParts = Vector<SweepPart>();
        sGathered = Vector<lua::ArenaFreeList>();
      }
      return true;
    }
    {
      const std::lock_guard guard(sLengths.lock); // the sim's thread adds to them
      if (
        Vector<Bits>& added = sLengths.added;
        at == 0u && added.capacity() > kSmall && added.size() * 4u < added.capacity()
      ) {
        given = added.capacity() * sizeof(Bits);
        added.shrink_to_fit();
      }
    }
    std::size_t index = 0;
    EachScratch([&](auto& vector) {
      const std::size_t bytes = vector.capacity() * sizeof(vector[0]);
      if (index++ >= at && given < kPiece && bytes > kSmall && vector.size() * 4u < vector.capacity()) {
        vector.shrink_to_fit();
        at = index;
        given += bytes;
      }
    });
    return given != 0u;
  }

  /**
   * What `Between` gives back when it was idle for long.
   */
  [[nodiscard]] std::size_t ScratchBytes() noexcept
  {
    return sVectorBytes.load(std::memory_order_relaxed) + sGatherReady.load(std::memory_order_relaxed) * kGatherBlock;
  }

  /**
   * Gives back some of the memory beside the heap, the last of it when `sMemory` is 0.
   */
  void ReleasePiece() noexcept
  {
    constexpr int kSegmentsPerPiece = 32;
    sBetween.GiveUp();
    sFreeSegments.clear();
    for (std::size_t chunk = sEntries.size(); chunk-- > 0u;) {
      if (sEntries[chunk] != nullptr) {
        GiveBack(sEntries[chunk], kChunkBytes);
        sChunksReady.store(std::min(sChunksReady.load(std::memory_order_relaxed), chunk), std::memory_order_relaxed);
        sChunksWritten = std::min(sChunksWritten, chunk);
        sPagesTouched = 0;
        return;
      }
    }
    if (const std::size_t ready = sGatherReady.load(std::memory_order_relaxed); ready != 0u) {
      sGatherReady.store(ready - 1u, std::memory_order_relaxed);
      GiveBack(sGatherMemory[ready - 1u], kGatherBlock);
      return;
    }
    sGatherWanted = sGatherMemory.size();
    sNeeds = {};
    if (sStays != nullptr) {
      GiveBack(sStays, std::exchange(sStaysSize, 0u) * sizeof(Bits));
      return;
    }
    for (int count = 0; sSegmentCount > 1u; ++count) {
      if (count == kSegmentsPerPiece) {
        return;
      }
      Segment*& segment = sSegments[--sSegmentCount];
      GiveBack(segment->words, kSegmentBytes);
      delete segment;
      segment = nullptr;
    }
    const auto empty = [](auto&... kept) {
      ((kept = std::remove_reference_t<decltype(kept)>()), ...); // `= {}` would keep a vector's memory
    };
    empty(sFreeSegments, sParticipants, sTidier, sKept, sStringsByHeader, sStringSuspects, sSuspects, sUndecided);
    empty(
      sUnknown, sRecent, sFunctions, sGone, sTwice, sStaticChildren, sAside, sHeld, sWeak, sWeakEmpty, sModes, sRemoved
    );
    empty(sPool, sRootWalk, sSweepParts, sGathered, sGatherMore);
    {
      const std::lock_guard guard(sLengths.lock);
      empty(sLengths.added);
    }
    for (ListView& view : sViews) {
      empty(view.fresh, view.log);
    }
    GiveBackTables();
  }

  /**
   * A mark found no room for its lists, or the side tables would take too much. A try can cost a full mark, so the next
   * one waits until the heap is a quarter smaller, or the lists may take more.
   */
  lu_mem sNoRoomFrom = 0; // `nblocks` from which on none is made; 0: there was room
  std::size_t sNoRoomLimit = 0;

  [[nodiscard]] bool HasRoom(
    const global_State* const g
  ) noexcept
  {
    return sNoRoomFrom == 0u || g->nblocks < sNoRoomFrom || moho::gLuaGcUpdateListSegments > sNoRoomLimit;
  }

  void NoteNoRoom(
    const global_State* const g
  ) noexcept
  {
    sNoRoomFrom = g->nblocks - g->nblocks / 4u;
    sNoRoomLimit = moho::gLuaGcUpdateListSegments;
  }

  /**
   * Everything unknown: empty marks and lists, the arrays read from the heap's own lists.
   */
  void Reset(
    Collection& now,
    const char* const reason
  )
  {
    global_State* const g = now.g;
    now.full = reason;
    sAskAll = false; // as everything is asked after such a mark anyway
    sWalked = 0u;
    ++sFullMarks;
    now.pool.ParallelFor(sChunksWritten, 1u, [](const std::size_t begin, const std::size_t end) {
      for (std::size_t chunk = begin; chunk < end; ++chunk) {
        std::memset(sEntries[chunk], 0, kChunkBytes);
      }
    });
    sChunksWritten = sChunksUsed;
    for (std::uint64_t* const words : {sMode, sNew, sByObject}) {
      std::memset(words, 0, sWordsUsed * sizeof(std::uint64_t));
    }
    // Another heap's hook may be at its own objects' bits, and set one of them when these marks were that heap's: the
    // count goes first, so that a bit set after its word was cleared has its place in the list, and is taken back.
    sWrittenCount.store(0u, std::memory_order_seq_cst);
    for (std::uint64_t* const words : {sMarks, sWritten}) {
      for (std::size_t word = 0; word < sWordsUsed; ++word) {
        std::atomic_ref<std::uint64_t>(words[word]).store(0u, std::memory_order_relaxed);
      }
    }
    sFreeSegments.clear();
    for (std::uint32_t index = sSegmentCount; index-- > 1u;) {
      sSegments[index]->open = false;
      sSegments[index]->used = 0;
      sSegments[index]->dropped.store(0u, std::memory_order_relaxed);
      sFreeSegments.push_back(index);
    }
    for (Participant& p : sParticipants) {
      p = Participant{};
    }
    sTidier = Participant{};
    sUndecided.clear();
    sUnknown.clear();
    sRecent.clear();
    sFunctions.clear();
    sGone.clear();
    sTwice.clear();
    sStaticChildren.clear();
    sHeld.clear();
    sWeak.clear();
    sWeakEmpty.clear();
    sLengths.Drop();
    sLengths.searches = 0;
    sModes.clear();
    sRemoved.clear();
    sStringsByHeader.clear();
    for (Vector<Bits>& suspects : sSuspects) {
      suspects.clear();
    }
    sMainList = kNoList;
    sDefaultMetatables[0] = DefaultTableMetatable(g);
    sDefaultMetatables[1] = DefaultUserdataMetatable(g);

    lua::gc_log::Log& made = lua::gc_log::Current();
    for (std::vector<Bits>& linked : made.made) {
      linked.clear();
    }
    link_log::tLog.objects.clear();
    made.g = g;
    lua::gc_log::gHeap.store(g, std::memory_order_relaxed);
    lua::gc_log::gLog.store(&made, std::memory_order_relaxed);
    sLinkedElsewhere = false;
    ReadList(now.pool, g, sweep_boundaries::kListUserdata, g->rootudata);
    ReadList(now.pool, g, sweep_boundaries::kListThreads, g->rootgc1);
    ReadList(now.pool, g, sweep_boundaries::kListObjects, g->rootgc);
    sStringCount = static_cast<std::size_t>(-1); // asks for all of them
  }

  template <class Visit>
  void EachStaticRoot(
    const Collection& now,
    Visit&& visit
  )
  {
    const auto value = [&visit](const TObject& slot) {
      if (const Bits edge = EdgeOf(slot); edge != 0u) {
        visit(edge);
      }
    };
    const global_State* const g = now.g;
    value(g->_defaultmeta);
    for (const TObject& slot : g->_defaultmetatypes) {
      value(slot);
    }
    value(g->_registry);
    if (now.state != g->mainthread) {
      visit(lua::PointerBits(now.state));
    }
  }

  /**
   * Steps 1 and 2. False: a metatable's `__mode` changed, so this collection has to start over in full.
   */
  [[nodiscard]] bool TakeBack(
    Collection& now
  )
  {
    global_State* const g = now.g;
    now.written = sWrittenCount.load(std::memory_order_relaxed);
    for (KeptList& kept : sKept) {
      kept.asked = sAskAll ? 0u : kept.slots.size() - kept.finalized;
    }
    sRootWalk.Plan(g, true);

    // The fixed roots.
    EachStaticRoot(now, [](const Bits edge) {
      if (Entry& entry = EntryOf(edge); entry.parent == kParentStatic) {
        entry.parent = kParentStatic | kSeen;
      }
    });
    std::erase_if(sStaticChildren, [](const Bits child) {
      Entry& entry = EntryOf(child);
      if (entry.parent == (kParentStatic | kSeen)) {
        entry.parent = kParentStatic;
        return false;
      }
      if (entry.parent == kParentStatic) {
        entry.parent = kParentNone;
        sParticipants[0].lost.push_back(child);
      }
      return true;
    });

    const Vector<Bits>& threads = sKept[sweep_boundaries::kListThreads].slots;
    Counter written{now.written, 32u, {}};
    Counter functions{sFunctions.size(), 64u, {}};
    Counter threadNext{threads.size() + 1u, 32u, {}};
    Counter pieces{sRootWalk.pieces.size(), 1u, {}};
    Counter held{sHeld.size(), 1024u, {}};
    Counter unknown{sUnknown.size(), 1024u, {}};
    BigTables big;
    const std::size_t work = now.written * 4u + sFunctions.size() + threads.size() * 8u + sGone.size() + sHeld.size();
    ForAll(now, work, [&](Participant& p) {
      // The long pieces of work first, so that no thread is left with one at the end.
      pieces.Run([&p](const std::size_t index) {
        sRootWalk.Run(p, index);
      });
      threadNext.Run([&](const std::size_t index) {
        if (index + 8u < threads.size() && threads[index + 8u] != 0u && Marked(threads[index + 8u])) {
          AskForReread(threads[index + 8u], false);
        }
        if (index + 3u < threads.size() && threads[index + 3u] != 0u && Marked(threads[index + 3u])) {
          AskForReread(threads[index + 3u], true);
        }
        if (index == threads.size()) {
          Reread(g, p, valtogco(g->mainthread), sMainList);
          ClearThreadTail(p, g->mainthread);
        } else if (threads[index] != 0u && Marked(threads[index])) {
          Reread(g, p, ObjectOf(threads[index]), EntryOf(threads[index]).list);
          ClearThreadTail(p, &ObjectOf(threads[index])->th);
        }
      });
      written.Run([&](const std::size_t index) {
        if (index + 8u < now.written) {
          AskForReread(sWrittenList[index + 8u], false);
        }
        if (index + 3u < now.written && Marked(sWrittenList[index + 3u])) {
          AskForReread(sWrittenList[index + 3u], true);
        }
        RereadWritten(g, p, big, sWrittenList[index]);
      });
      big.Run(p);
      functions.Run([&](const std::size_t index) {
        if (index + 8u < sFunctions.size()) {
          __builtin_prefetch(ObjectOf(sFunctions[index + 8u]));
        }
        const Bits bits = sFunctions[index];
        if (WasWritten(bits)) {
          return; // read with the written ones
        }
        bool open = false;
        const bool same = SameEdges(ObjectOf(bits), EntryOf(bits).list, [&](const Bits edge) {
          p.named.push_back(Named{edge, bits}); // see Reread
          open = true;
        });
        if (!same) {
          Reread(g, p, ObjectOf(bits), EntryOf(bits).list);
        } else if (open) {
          p.functions.push_back(bits);
        }
      });
      const auto orphan = [&p](const Bits edge, const Bits parent) {
        if (Entry& entry = EntryOf(edge); LoadParent(entry) == parent) {
          StoreParent(entry, kParentNone);
          p.lost.push_back(edge);
        }
      };
      held.Run([&](const std::size_t index) {
        orphan(sHeld[index], kParentHeld);
      });
      unknown.Run([&](const std::size_t index) {
        orphan(sUnknown[index], kParentUnknown); // the search found none
      });
      big.Run(p);
      p.counts.Flush();
    });
    sHeld.clear();
    sUnknown.clear();
    sFunctions.clear(); // those with an open upvalue are in the participants' lists
    CountTwice();
    now.gone = sGone.size();
    now.Lap("reread");
    for (const Participant& p : sParticipants) {
      if (p.modeChanged) {
        return false;
      }
    }

    // Step 2: a child without a parent takes the mark from all below it.
    Counter gone{sGone.size(), 256u, {}}; // after the new LuaObjects are known: one may name the same
    Shared shared;
    shared.Fill(&Participant::lost);
    const std::size_t below = sGone.size() * 2u + shared.pool.size() * 8u;
    while (shared.NextRound()) {
      ForAll(now, shared.Work(below), [&](Participant& p) {
        gone.Run([&](const std::size_t index) {
          if (index + 8u < sGone.size()) {
            __builtin_prefetch(&EntryOf(sGone[index + 8u]), 1);
          }
          const Bits edge = sGone[index];
          if (StillNamed(edge & kAddress)) {
            return;
          }
          if (Entry& entry = EntryOf(edge); LoadParent(entry) == kParentObject) {
            StoreParent(entry, kParentNone);
            p.lost.push_back(edge);
          }
        });
        Participate(p, p.lost, shared, [](Participant&) {
          return false;
        }, [](Participant& self, const Bits edge) {
          ClearBit(sMarks, IndexOf(edge));
          self.undecided.push_back(edge);
          if ((edge & kEdgeString) != 0u) {
            return;
          }
          const Bits owner = edge & kAddress;
          EachEdge(EntryOf(owner).list, [&self, owner](const Bits child) {
            self.counts.Add(child, -1);
            if (Entry& entry = EntryOf(child); LoadParent(entry) == owner) {
              StoreParent(entry, kParentNone);
              self.lost.push_back(child);
            }
          });
        });
        p.counts.Flush();
      });
    }
    sGone.clear();
    std::erase_if(sTwice, [](const auto& more) {
      return more.second == 0u;
    });
    Gather(sUndecided, &Participant::undecided);
    now.undecided = sUndecided.size();
    sLost += static_cast<std::int64_t>(now.undecided);
    now.Lap("take back");
    return true;
  }

  /**
   * Step 3: what K names, found before anything is marked, then the marking from there and from the roots.
   */
  void MarkFromRoots(
    Collection& now
  )
  {
    global_State* const g = now.g;
    const Bits mainBits = lua::PointerBits(g->mainthread);
    Vector<Named> rescued;
    if (now.full == nullptr) {
      Vector<Named> named;
      Gather(named, &Participant::named);
      Counter lostNext{sUndecided.size(), 256u, {}};
      Counter namedNext{named.size(), 256u, {}};
      ForAll(now, sUndecided.size() + named.size(), [&](Participant& p) {
        const auto ask = [&p, mainBits](const Bits edge, const Bits owner) {
          if (Marked(edge)) {
            return;
          }
          const bool byObject = TestBit(sByObject, IndexOf(edge));
          if (!byObject && EntryOf(edge).count == 0u) {
            return;
          }
          if ((edge & kEdgeUpvalue) != 0u && ObjectOf(edge)->gch.marked != 0u) {
            return; // open
          }
          const bool known = owner != 0u && (owner == mainBits || Marked(owner));
          p.rescued.push_back(Named{edge, known ? owner : byObject ? kParentObject : kParentUnknown});
        };
        lostNext.Run([&](const std::size_t index) {
          if (index + 16u < sUndecided.size()) {
            __builtin_prefetch(&EntryOf(sUndecided[index + 16u]));
          }
          ask(sUndecided[index], 0u);
        });
        namedNext.Run([&](const std::size_t index) {
          ask(named[index].edge, named[index].parent);
        });
      });
      Gather(rescued, &Participant::rescued);
      now.rescued = rescued.size();
      now.Lap("rescue");
    } else {
      GCObject* const object = valtogco(g->mainthread);
      Participant& first = sParticipants[0];
      sMainList = ReadContainer(g, first, object, [&first, mainBits](const Bits edge) {
        first.counts.Add(edge, 1);
        (void)Claim(first, edge, mainBits);
      });
      ClearThreadTail(first, &object->th);
      sRootWalk.Plan(g, false);
    }

    Participant& first = sParticipants[0];
    EachStaticRoot(now, [&first](const Bits edge) {
      if (Claim(first, edge, kParentStatic)) {
        first.staticChildren.push_back(edge);
      }
    });
    std::size_t rootWork = 0;
    for (const RootWalk::Piece& piece : sRootWalk.pieces) {
      rootWork += piece.edges.size() / 4u;
    }
    Counter pieces{sRootWalk.pieces.size(), 1u, {}};
    Counter rescuedNext{rescued.size(), 32u, {}};
    MarkRound(now, now.full != nullptr ? kSmallWork : rootWork + rescued.size() * 8u, [&](Participant& p) {
      std::size_t begin = 0;
      std::size_t end = 0;
      // All of them before anything is walked: a coroutine reached first would become the parent of what it only has on
      // its stack now, and when it goes on, all below that loses its mark again.
      while (rescuedNext.Take(begin, end)) {
        for (std::size_t index = begin; index < end; ++index) {
          if (Claim(p, rescued[index].edge, rescued[index].parent) && rescued[index].parent == kParentUnknown) {
            p.unknown.push_back(rescued[index].edge);
          }
        }
      }
      if (pieces.Take(begin, end)) { // first: a root is a parent that needs no search
        if (now.full != nullptr) {
          sRootWalk.Run(p, begin);
        }
        for (const Bits edge : sRootWalk.pieces[begin].edges) {
          (void)Claim(p, edge, kParentObject);
        }
        return true;
      }
      if (rescuedNext.Take(begin, end)) {
        for (std::size_t index = begin; index < end; ++index) {
          if (Claim(p, rescued[index].edge, rescued[index].parent) && rescued[index].parent == kParentUnknown) {
            p.unknown.push_back(rescued[index].edge);
          }
        }
        return true;
      }
      return false;
    });
    if (now.full != nullptr) {
      CountTwice();
      sRootWalk.Balance();
    }
    sRootWalk.PlaceMarker();
    now.Lap("mark");
  }

  /**
   * NamedUpvalues::MarkValues with the counts in place of notes: whether a list names an upvalue. `search` once, after
   * the first marking; later marks only take threads away. In the thread list's order, as the shipped mark goes: that
   * is the order they are closed in, and so the one of the object list.
   */
  void KeepDroppedValues(
    Collection& now,
    const bool search
  )
  {
    if (search) {
      sDropped.clear();
      sKeptOfDropped.clear();
      const auto ask = [](const Bits bits) {
        if (bits != 0u && !Marked(bits) && !KeptBySweep(ObjectOf(bits)) && ObjectOf(bits)->th.openupval != nullptr) {
          sDropped.push_back(&ObjectOf(bits)->th);
        }
      };
      std::ranges::for_each(sViews[sweep_boundaries::kListThreads].fresh, ask);
      const Vector<Bits>& threads = sKept[sweep_boundaries::kListThreads].slots;
      std::for_each(threads.rbegin(), threads.rend(), ask); // the last slot is the first on the list
    }
    Participant& first = sParticipants[0];
    for (std::size_t marked = 1u; marked != 0u;) {
      marked = 0;
      for (lua_State* const thread : sDropped) {
        if (KeptBySweep(valtogco(thread))) {
          continue;
        }
        for (GCObject* object = thread->openupval; object != nullptr; object = object->gch.next) {
          if (EntryOf(lua::PointerBits(object)).count == 0u) {
            continue;
          }
          if (const Bits edge = EdgeOf(*object->uv.v); edge != 0u && Claim(first, edge, kParentUnknown)) {
            first.unknown.push_back(edge);
            sKeptOfDropped.push_back(edge);
            ++marked;
          }
        }
      }
      if (marked != 0u) {
        MarkRound(now, marked * 8u, [](Participant&) {
          return false;
        });
      }
    }
  }

  /**
   * NamedUpvalues::Close, after the last marking: from here on they are objects like any other.
   */
  void CloseDropped(
    Collection& now
  )
  {
    Participant& first = sParticipants[0];
    std::size_t closed = 0;
    for (lua_State* const thread : sDropped) {
      if (KeptBySweep(valtogco(thread))) {
        continue;
      }
      NamedUpvalues::CloseOf(thread, [](const GCObject* const object) {
        return EntryOf(lua::PointerBits(object)).count != 0u;
      }, [&](GCObject* const object) {
        luaC_link(now.state, object, LUA_TUPVALUE);
        const Bits edge = lua::PointerBits(object) | kEdgeUpvalue;
        if (Claim(first, edge, kParentUnknown)) {
          first.unknown.push_back(edge);
          sKeptOfDropped.push_back(edge);
          ++closed;
        }
      });
    }
    sDropped.clear();
    if (closed != 0u) {
      MarkRound(now, closed, [](Participant&) {
        return false;
      });
    }
  }

  // ---- the lists: what stays and what goes

  /**
   * New objects per part: few enough that what is read to split them still lies in the cache when it is freed.
   */
  constexpr std::size_t kPerSweepPart = 4096u;
  constexpr std::size_t kThreadsPerPart = 512u; // each is three blocks, and there are far fewer of them

  inline void LinkTo(
    const Bits object,
    const Bits next
  ) noexcept
  {
    __atomic_store_n(&ObjectOf(object)->gch.next, next != 0u ? ObjectOf(next) : nullptr, __ATOMIC_RELAXED);
  }

  /**
   * Memory for the addresses of what is freed, from what stands ready beside the heap.
   */
  [[nodiscard]] bool MoreGatherMemory(
    lua::ArenaFreeMemory& memory
  ) noexcept
  {
    const std::size_t piece = sGatherNext.fetch_add(1u, std::memory_order_relaxed);
    if (const std::size_t block = piece / kGatherPieces; block < sGatherReady.load(std::memory_order_relaxed)) {
      memory.next = sGatherMemory[block] + piece % kGatherPieces * kGatherPiece;
    } else {
      try {
        const scfa::MayBeRefused without(scfa::RefusableRequest::ScriptCollector);
        const std::lock_guard lock(sGatherLock);
        memory.next = sGatherMore.emplace_back(std::make_unique_for_overwrite<std::byte[]>(kGatherPiece)).get();
      } catch (const std::bad_alloc&) {
        return false;
      }
    }
    memory.end = memory.next + kGatherPiece;
    return true;
  }

  struct Gathering
  {
    lua::ArenaFreeList& list;
    lua::ArenaFreeMemory& memory;
  };

  void __cdecl GatherFreed(
    void* const block,
    const int /*bytes*/,
    void* const gathering
  )
  {
    static_cast<Gathering*>(gathering)->list.Add(block, static_cast<Gathering*>(gathering)->memory);
  }

  constexpr std::size_t kBlocksAhead = 8u;

  /**
   * `luaE_freethread` for what goes from one part, but for what other coroutines share: `FinishThreads` does that.
   */
  void FreeThreads(
    const Vector<Bits>& dead,
    SweepPart& part,
    lua_State* const state
  )
  {
    for (std::size_t index = 0; index < dead.size(); ++index) {
      if (index + 2u * kBlocksAhead < dead.size()) {
        const char* const ahead = reinterpret_cast<const char*>(ObjectOf(dead[index + 2u * kBlocksAhead]));
        __builtin_prefetch(ahead, 1);
        __builtin_prefetch(ahead + sizeof(lua_State) - 1u);
      }
      if (index + kBlocksAhead < dead.size()) {
        const lua_State& ahead = ObjectOf(dead[index + kBlocksAhead])->th;
        __builtin_prefetch(ahead.stack, 1);
        __builtin_prefetch(ahead.base_ci, 1);
      }
      lua_State* const thread = &ObjectOf(dead[index])->th;
      LuaPlus::LuaState* const wrapper = thread->stateUserData;
      if (wrapper != nullptr && wrapper->m_luaTask == nullptr) {
        part.wrappers.push_back(wrapper);
        wrapper->m_state = nullptr; // it outlives the coroutine by a moment
      }
      while (GCObject* const object = thread->openupval) {
        part.closed.push_back(lua::PointerBits(object));
        thread->openupval = object->gch.next;
        object->uv.value = *object->uv.v;
        object->uv.v = &object->uv.value;
      }
      FreeThreadBlocks(state, thread);
    }
  }

  std::atomic<const scfa::RType*> sSetType{nullptr}; // of a set of unit types

  /**
   * Those among a part's dead objects that are finalized sets of unit types: they are freed without being read.
   */
  struct FinalizedRun
  {
    std::size_t begin = 0;
    std::size_t end = 0;
  };

  /**
   * `freeobj` for what goes from one part, with an allocator that only gathers: these objects' freeing touches nothing
   * but their own blocks. `JoinFreed` gives the blocks back.
   */
  void FreePart(
    Participant& p,
    const std::size_t at,
    const bool threads,
    const FinalizedRun finalized
  )
  {
    global_State gathering{};
    gathering.freeFunc = &GatherFreed;
    Gathering into{sGathered[at], p.gather};
    gathering.memData = &into;
    lua_State state{};
    state.l_G = &gathering;
    Vector<Bits>& dead = p.dying;
    if (threads) {
      FreeThreads(dead, sSweepParts[at], &state);
      dead.clear();
    }
    for (std::size_t index = 0; index < dead.size(); ++index) {
      if (index == finalized.begin && index != finalized.end) {
        const LuaBlockSize size = sizeudata(sSetType.load(std::memory_order_relaxed));
        for (; index < finalized.end; ++index) {
          if (index + 2u * kBlocksAhead < finalized.end) {
            __builtin_prefetch(ObjectOf(dead[index + 2u * kBlocksAhead]), 1);
          }
          (void)luaM_reallocblock(&state, ObjectOf(dead[index]), size, {0u, 0u});
        }
        --index;
        continue;
      }
      if (index + 2u * kBlocksAhead < dead.size()) {
        __builtin_prefetch(ObjectOf(dead[index + 2u * kBlocksAhead]));
      }
      if (index + kBlocksAhead < dead.size()) {
        if (const GCObject* const ahead = ObjectOf(dead[index + kBlocksAhead]); ahead->gch.tt == LUA_TTABLE) {
          __builtin_prefetch(ahead->h.array, 1);
          __builtin_prefetch(ahead->h.node, 1);
        }
      }
      freeobj(ObjectOf(dead[index]), &state);
    }
    dead.clear();
    sSweepParts[at].refund = gathering.nblocks; // counted down from 0
  }

  /**
   * The blocks of the parts [0, parts) go back in the lists' order.
   */
  void JoinFreed(
    const Collection& now,
    const std::size_t parts
  )
  {
    for (std::size_t at = 0; at < parts; ++at) {
      now.g->nblocks += std::exchange(sSweepParts[at].refund, 0u);
    }
    lua::ArenaFreeGathered(sGathered.data(), parts);
    for (Participant& p : sParticipants) {
      p.gather.next = p.gather.end = nullptr;
    }
    sNeeds.NotePieces(sGatherNext.exchange(0u, std::memory_order_relaxed));
    sGatherMore.clear();
  }

  /**
   * The rest of `FreeThreads` for the parts [0, parts), in the list's order.
   */
  void FinishThreads(
    lua_State* const state,
    const std::size_t parts
  )
  {
    for (std::size_t at = 0; at < parts; ++at) {
      SweepPart& part = sSweepParts[at];
      for (const Bits bits : part.closed) {
        luaC_link(state, ObjectOf(bits), LUA_TUPVALUE);
      }
      part.closed.clear();
      for (LuaPlus::LuaState* const wrapper : part.wrappers) {
        delete wrapper;
      }
      part.wrappers.clear();
    }
  }

  /**
   * What `SplitList` is asked to do besides splitting.
   */
  struct SplitPlan
  {
    bool last = false;    // the collection's last question to this list: note what stays without a mark
    bool freeing = false; // free what goes at once (`FreePart`)
    bool chain = false;   // link what goes from each part, in its order
  };

  /**
   * What goes joins its part, linked to the one before it if `chain` says so.
   */
  inline void AddDead(
    Vector<Bits>& dead,
    const Bits bits,
    const bool chain
  )
  {
    if (chain && !dead.empty()) {
      ObjectOf(dead.back())->gch.next = ObjectOf(bits);
    }
    dead.push_back(bits);
  }

  /**
   * Asks whether an object goes; some questions also do something with it, as `p`.
   */
  template <class Goes>
  [[nodiscard]] inline bool Asks(
    Goes&& goes,
    Participant& p,
    const Bits bits
  )
  {
    if constexpr (std::is_invocable_v<Goes, Participant&, Bits>) {
      return goes(p, bits);
    } else {
      return goes(bits);
    }
  }

  /**
   * Splits one part of the new objects of a list: what goes, and what stays, linked to each other.
   */
  template <class Goes>
  void SplitFresh(
    Participant& p,
    const ListView& fresh,
    const std::size_t at,
    const std::size_t perPart,
    Vector<Bits>& dead,
    const bool chain,
    Goes&& goes
  )
  {
    SweepPart& part = sSweepParts[at];
    const std::size_t start = at * perPart;
    const std::size_t stop = std::min(fresh.Size(), start + perPart);
    Bits* out = sStays + start;
    Bits before = 0; // the last that stayed
    bool gap = false;
    for (std::size_t index = start; index < stop; ++index) {
      if (const Bits ahead = index + 16u < stop ? fresh.At(index + 16u) : 0u; ahead != 0u && !Marked(ahead)) {
        __builtin_prefetch(ObjectOf(ahead)); // its header decides
      }
      const Bits bits = fresh.At(index);
      if (Asks(goes, p, bits)) {
        AddDead(dead, bits, chain);
        gap = true;
        continue;
      }
      *out++ = bits;
      if (gap && before != 0u) {
        LinkTo(before, bits);
      }
      before = bits;
      gap = false;
    }
    part.live = static_cast<std::size_t>(out - sStays) - start;
  }

  /**
   * Splits a list into what stays and what `goes`. Returns how many of `sSweepParts` hold, in list order, what goes.
   * `also(p)` runs in the first round.
   */
  template <class Goes, class Also>
  std::size_t SplitList(
    Collection& now,
    const sweep_boundaries::EList list,
    GCObject*& head,
    const SplitPlan plan,
    Goes&& goes,
    const std::size_t alsoWork,
    Also&& also
  )
  {
    KeptList& kept = sKept[list];
    Vector<Bits>& slots = kept.slots;
    ListView& fresh = sViews[list];
    const std::size_t made = fresh.Size();
    const bool threads = list == sweep_boundaries::kListThreads;
    const std::size_t perPart = threads ? kThreadsPerPart : kPerSweepPart;
    const std::size_t wordsPerPart = perPart / 64u; // of `KeptList::going`
    const std::size_t size = slots.size();
    const std::size_t words = size / 64u + 1u;
    const std::size_t freshParts = (made + perPart - 1u) / perPart;
    const std::size_t mostParts = freshParts + (words + wordsPerPart - 1u) / wordsPerPart;
    if (sSweepParts.size() < mostParts) {
      sSweepParts.resize(mostParts + mostParts / 2u);
      sGathered.resize(sSweepParts.size());
    }
    for (std::size_t at = 0; at < mostParts; ++at) {
      sSweepParts[at].dead.clear();
      sSweepParts[at].closed.clear(); // empty, unless the sweep before threw
      sSweepParts[at].wrappers.clear();
      sSweepParts[at].live = 0;
      sSweepParts[at].refund = 0;
    }
    if (sStaysSize < made) {
      GiveBack(sStays, std::exchange(sStaysSize, 0u) * sizeof(Bits));
      const std::size_t most = made + made / 2u;
      sStays = TakeMemory<Bits>(most * sizeof(Bits)); // each part touches its own
      if (sStays == nullptr) {
        scfa::MemoryRefused::Throw(most * sizeof(Bits));
      }
      sStaysSize = most;
    }
    if (kept.going.size() < words) {
      kept.going.resize(words);
    }

    Vector<Bits> byHeader;
    if (plan.last) {
      byHeader.swap(kept.byHeader);
    }
    const Vector<Bits>& oldByHeader = plan.last ? byHeader : kept.byHeader;
    const Vector<Bits>& suspects = sSuspects[list];
    Counter freshNext{freshParts, 1u, {}};
    Counter suspectNext{suspects.size(), 128u, {}};
    Counter headerNext{oldByHeader.size(), 128u, {}};
    const bool known = plan.last;                               // that nothing in their headers keeps the finalized
    const std::size_t passed = plan.last ? 0u : kept.finalized; // these wait for no finalizer
    const std::size_t from = kept.asked + passed;
    Counter slotNext{size - from, 1024u, {}};
    std::atomic<std::size_t> found{0};
    const std::size_t work = made * 3u + suspects.size() * 2u + oldByHeader.size() * 2u + (size - from) + alsoWork;
    ForAll(now, work, [&](Participant& p) {
      freshNext.Run([&](const std::size_t at) {
        SplitFresh(p, fresh, at, perPart, plan.freeing ? p.dying : sSweepParts[at].dead, plan.chain, goes);
        if (plan.freeing) {
          FreePart(p, at, threads, {});
        }
      });
      std::size_t count = 0;
      const auto ask = [&](const Bits bits, const std::size_t place) {
        if (Asks(goes, p, bits)) {
          count += SetBit(kept.going.data(), place) ? 1u : 0u;
        } else if (plan.last) {
          if (place - kept.asked < kept.finalized) {
            EntryOf(bits).place = static_cast<std::uint32_t>(place);
          }
          if (!Marked(bits)) {
            p.byHeader.push_back(bits);
          }
        }
      };
      const auto askObject = [&](const Bits bits) {
        // Another object's slot: this one is new on the list again, or was set aside.
        if (const std::size_t place = EntryOf(bits).place; place < kept.asked && slots[place] == bits) {
          ask(bits, place);
        }
      };
      suspectNext.Run([&](const std::size_t index) {
        if (index + 8u < suspects.size()) {
          __builtin_prefetch(ObjectOf(suspects[index + 8u]));
        }
        askObject(suspects[index]);
      });
      headerNext.Run([&](const std::size_t index) {
        askObject(oldByHeader[index]);
      });
      slotNext.Run([&](const std::size_t index) {
        const std::size_t place = from + index;
        if (
          (!known || index + 16u >= kept.finalized) && place + 16u < size && slots[place + 16u] != 0u &&
          !Marked(slots[place + 16u])
        ) {
          __builtin_prefetch(ObjectOf(slots[place + 16u]));
        }
        if (known && index < kept.finalized) {
          if (moho::lua_GcCheck && (ObjectOf(slots[place])->gch.marked & 0xF9u) != 0u) {
            scfa::Warnf("[GCCHECK] lua_GcUpdate: a finalized set has a mark in its header");
          }
          if (!Marked(slots[place])) {
            count += SetBit(kept.going.data(), place) ? 1u : 0u;
            return;
          }
        }
        if (slots[place] != 0u) {
          ask(slots[place], place);
        }
      });
      (void)found.fetch_add(count, std::memory_order_relaxed);
      also(p);
    });

    const std::size_t going = found.load(std::memory_order_relaxed);
    const std::size_t parts = going != 0u ? mostParts : freshParts;
    Vector<std::size_t> ends(freshParts); // one past the slot of the part's first survivor
    std::size_t live = 0;
    for (std::size_t at = freshParts; at-- != 0u;) {
      live += sSweepParts[at].live;
      ends[at] = size + live;
    }
    if (plan.last) {
      now.fresh += made;
      now.freed += made - live + going;
      now.freedThreads += threads ? made - live + going : 0u;
    }
    slots.resize(size + live);
    const auto isHole = [&](const std::size_t place) {
      return slots[place] == 0u || (kept.going[place >> 6] >> (place & 63u) & 1u) != 0u;
    };
    Counter placeNext{freshParts, 1u, {}};
    Counter partNext{parts - freshParts, 1u, {}};
    ForAll(now, live + going * 3u, [&](Participant& p) {
      partNext.Run([&](const std::size_t at) {
        Vector<Bits>& dead = plan.freeing ? p.dying : sSweepParts[freshParts + at].dead;
        const std::size_t stop = words - at * wordsPerPart;
        const std::size_t start = stop > wordsPerPart ? stop - wordsPerPart : 0u;
        std::size_t done = size; // everything from here on is linked
        FinalizedRun run;
        for (std::size_t word = stop; word-- > start;) {
          for (std::uint64_t bits = kept.going[word]; bits != 0u;) {
            const unsigned bit = 63u - static_cast<unsigned>(std::countl_zero(bits));
            bits &= ~(std::uint64_t{1} << bit);
            const std::size_t place = word * 64u + bit;
            if (known && place - kept.asked < kept.finalized) {
              run.begin = run.begin == run.end ? dead.size() : run.begin;
              run.end = dead.size() + 1u;
            }
            AddDead(dead, slots[place], plan.chain);
            if (place >= done) {
              continue;
            }
            // Across the holes around it the one above now comes before the one below. Holes that reach into another
            // part are linked by both, the same way.
            std::size_t above = place + 1u;
            while (above < size && isHole(above)) {
              ++above;
            }
            done = place;
            while (done != 0u && isHole(done - 1u)) {
              --done;
            }
            if (above < size) {
              LinkTo(slots[above], done != 0u ? slots[done - 1u] : 0u);
            }
          }
        }
        if (plan.freeing) {
          FreePart(p, freshParts + at, threads, run);
        }
      });
      placeNext.Run([&](const std::size_t at) {
        std::size_t place = ends[at];
        for (std::size_t index = 0; index < sSweepParts[at].live; ++index) {
          const Bits bits = sStays[at * perPart + index];
          --place;
          slots[place] = bits;
          EntryOf(bits).place = static_cast<std::uint32_t>(place);
          if (plan.last && !Marked(bits)) {
            p.byHeader.push_back(bits);
          }
        }
      });
    });
    if (plan.last) {
      kept.finalized = 0;
      Gather(kept.byHeader, &Participant::byHeader);
    }
    if (going != 0u) {
      for (std::size_t word = 0; word < words; ++word) {
        for (std::uint64_t bits = std::exchange(kept.going[word], 0u); bits != 0u; bits &= bits - 1u) {
          slots[word * 64u + static_cast<unsigned>(std::countr_zero(bits))] = 0u;
        }
      }
      kept.holes += going;
    }

    // The new survivors in front of the highest old one that stays.
    std::size_t top = size;
    while (top != 0u && slots[top - 1u] == 0u) {
      --top;
    }
    const Bits below = top != 0u ? slots[top - 1u] : 0u;
    Bits first = 0;
    Bits before = 0; // across the parts, the empty ones left out
    for (std::size_t at = 0; at < freshParts; ++at) {
      const std::size_t count = sSweepParts[at].live;
      if (count == 0u) {
        continue;
      }
      const Bits* const stays = sStays + at * perPart;
      if (before != 0u) {
        LinkTo(before, stays[0]);
      } else {
        first = stays[0];
      }
      before = stays[count - 1u];
    }
    if (before != 0u) {
      LinkTo(before, below);
    } else {
      first = below;
      slots.resize(top);
      kept.holes -= size - top;
    }
    head = first != 0u ? ObjectOf(first) : nullptr;
    kept.asked = plan.last ? slots.size() : std::min(kept.asked, std::min(size, slots.size()));
    fresh.Clear();
    return parts;
  }

  // ---- step 4

  constexpr std::uint32_t kClearKeys = 1u;
  constexpr std::uint32_t kClearValues = 2u;

  struct ClearJob
  {
    Bits table;
    std::uint32_t mode;
    std::uint32_t clear;
    int begin;
    int end;
  };

  /**
   * Marks a string a weak table names, and says whether `edge` (not 0) has a mark now.
   */
  [[nodiscard]] inline bool KeptInWeak(
    Participant& p,
    const Bits edge
  )
  {
    if (Marked(edge)) {
      return true;
    }
    if ((edge & kEdgeString) == 0u) {
      const GCObject* const object = ObjectOf(edge);
      return object->gch.tt == LUA_TUSERDATA && (object->gch.marked & 0x1u) != 0u; // see `HoldSet`
    }
    if (Claim(p, edge, kParentHeld)) {
      p.held.push_back(edge);
    }
    return true;
  }

  /**
   * `cleartablekeys` and `cleartablevalues` for a range of one table's slots.
   */
  void ClearRange(
    Participant& p,
    const ClearJob& job
  )
  {
    Table* const h = &ObjectOf(job.table)->h;
    bool lost = false; // an edge of its strong side
    if ((job.clear & kClearValues) != 0u) {
      for (int index = job.begin; index < std::min(job.end, h->sizearray); ++index) {
        TObject& slot = h->array[index];
        if (const Bits edge = EdgeOf(slot); edge != 0u && !KeptInWeak(p, edge)) {
          slot.tt = LUA_TNIL;
        }
      }
    }
    for (int index = std::max(job.begin - h->sizearray, 0); index < job.end - h->sizearray; ++index) {
      Node& node = h->node[index];
      if ((job.clear & kClearKeys) != 0u) {
        if (const Bits edge = EdgeOf(node.Key()); edge != 0u && !KeptInWeak(p, edge)) {
          lost = lost || EdgeOf(node.i_val) != 0u;
          node.i_val.tt = LUA_TNIL;
          node.SetKeyTag(LUA_TNONE);
        }
      }
      if ((job.clear & kClearValues) != 0u) {
        if (const Bits edge = EdgeOf(node.i_val); edge != 0u && !KeptInWeak(p, edge)) {
          const bool objectKey = node.KeyTag() >= LUA_TSTRING;
          node.i_val.tt = LUA_TNIL;
          if (objectKey) {
            node.SetKeyTag(LUA_TNONE);
            lost = true;
          }
        }
      }
    }
    if (lost && job.mode != (kWeakKey | kWeakValue)) {
      p.weakWritten.push_back(job.table);
    }
  }

  /**
   * `ClearRange` for a whole small table whose references are all weak. False: it holds nothing any more.
   */
  [[nodiscard]] bool ClearValues(
    Participant& p,
    const Bits table
  )
  {
    Table* const h = &ObjectOf(table)->h;
    bool lost = false; // an edge of its strong side
    bool holds = false;
    for (int index = 0; index < h->sizearray; ++index) {
      TObject& slot = h->array[index];
      if (const Bits edge = EdgeOf(slot); edge != 0u && !KeptInWeak(p, edge)) {
        slot.tt = LUA_TNIL;
      }
      holds = holds || slot.tt != LUA_TNIL;
    }
    for (int index = 0; index < 1 << h->lsizenode; ++index) {
      Node& node = h->node[index];
      if (const Bits edge = EdgeOf(node.i_val); edge != 0u && !KeptInWeak(p, edge)) {
        const bool objectKey = node.KeyTag() >= LUA_TSTRING;
        node.i_val.tt = LUA_TNIL;
        if (objectKey) {
          node.SetKeyTag(LUA_TNONE);
          lost = true;
        }
      }
      holds = holds || node.i_val.tt != LUA_TNIL;
    }
    if (lost) {
      p.weakWritten.push_back(table);
    }
    return holds;
  }

  /**
   * Tables of many slots to clear, in ranges for whoever has time.
   */
  class WeakRanges
  {
  public:
    /**
     * Clears a small table whole; the caller runs `Drain` later in the same round.
     */
    void Clear(
      Participant& p,
      const WeakTable& weak,
      const std::uint32_t clear
    )
    {
      const int slots = SlotCount(&ObjectOf(weak.table)->h);
      if (slots <= kSlotsPerRange) {
        ClearRange(p, ClearJob{weak.table, weak.mode, clear, 0, slots});
        return;
      }
      const std::lock_guard guard(mLock);
      for (int begin = 0; begin < slots; begin += kSlotsPerRange) {
        mRanges.push_back(ClearJob{weak.table, weak.mode, clear, begin, std::min(begin + kSlotsPerRange, slots)});
      }
    }

    void Drain(
      Participant& p
    )
    {
      for (;;) {
        ClearJob job{};
        {
          const std::lock_guard guard(mLock);
          if (mRanges.empty()) {
            return;
          }
          job = mRanges.back();
          mRanges.pop_back();
        }
        ClearRange(p, job);
      }
    }

  private:
    std::mutex mLock;
    Vector<ClearJob> mRanges;
  };

  /**
   * Clears the values of a marked table with weak values only, and keeps it for the next collection. One without an
   * entry has nothing to clear until a store reports it: its removed keys are in `sRemoved`.
   */
  void ClearAndKeep(
    Participant& p,
    WeakRanges& ranges,
    const WeakTable& weak
  )
  {
    if (SlotCount(&ObjectOf(weak.table)->h) > kSlotsPerRange) {
      ranges.Clear(p, weak, kClearValues);
    } else if (!ClearValues(p, weak.table)) {
      p.weakEmpty.push_back(weak.table);
      return;
    }
    p.weakKept.push_back(weak);
  }

  /**
   * lua_GcCheck: asks the tables of `sWeakEmpty` as if they weren't known to be empty.
   */
  void CheckWeakEmpty(
    const global_State* const g
  )
  {
    std::vector<Bits> listed(sWeakEmpty.begin(), sWeakEmpty.end());
    fa::sort(listed.data(), listed.data() + listed.size(), std::less<>());
    std::size_t wrong = listed.size() - static_cast<std::size_t>(std::ranges::unique(listed).begin() - listed.begin());
    for (const Bits bits : sWeakEmpty) {
      if (!Marked(bits)) {
        ++wrong;
        continue;
      }
      const Table* const h = &ObjectOf(bits)->h;
      bool holds = false;
      for (int index = 0; index < h->sizearray; ++index) {
        holds = holds || h->array[index].tt != LUA_TNIL;
      }
      for (int index = 0; index < 1 << h->lsizenode; ++index) {
        holds = holds || h->node[index].i_val.tt != LUA_TNIL;
      }
      wrong += holds || ModeOf(g, h->metatable) != kWeakValue ? 1u : 0u;
    }
    if (wrong != 0u) {
      scfa::Warnf(
        "[GCCHECK] lua_GcUpdate: %zu of %zu weak tables said to be empty are wrong there", wrong, sWeakEmpty.size()
      );
    }
  }

  /**
   * The first weak clear (the values of weak-value tables marked so far); what lost its mark and hasn't got it back is
   * sorted by the list it is on in the same round.
   */
  void ClearWeakValues(
    Collection& now
  )
  {
    // A weak table written since the last collection was read again, and is in the participants' lists.
    Vector<WeakTable> old;
    old.swap(sWeak);
    Vector<WeakTable> fresh;
    Gather(fresh, &Participant::weak);
    WeakRanges ranges;
    Counter oldNext{old.size(), 64u, {}};
    Counter freshNext{fresh.size(), 64u, {}};
    Counter suspectNext{sUndecided.size(), 256u, {}};
    ForAll(now, (old.size() + fresh.size()) * 4u + sUndecided.size(), [&](Participant& p) {
      const auto visit = [&](const Vector<WeakTable>& tables, const std::size_t index) {
        if (index + 8u < tables.size()) {
          __builtin_prefetch(ObjectOf(tables[index + 8u].table));
        }
        const WeakTable& weak = tables[index];
        if (!Marked(weak.table)) {
          p.weakLater.push_back(weak);
          return;
        }
        if (weak.mode == kWeakValue) {
          ClearAndKeep(p, ranges, weak);
          return;
        }
        p.weakKept.push_back(weak);
        if ((weak.mode & kWeakValue) != 0u) {
          ranges.Clear(p, weak, kClearValues);
        }
        if ((weak.mode & kWeakKey) != 0u) {
          p.weakKeys.push_back(weak);
        }
      };
      oldNext.Run([&](const std::size_t index) {
        if (!WasWritten(old[index].table)) {
          visit(old, index);
        }
      });
      freshNext.Run([&](const std::size_t index) {
        visit(fresh, index);
      });
      suspectNext.Run([&](const std::size_t index) {
        if (index + 16u < sUndecided.size() && !Marked(sUndecided[index + 16u])) {
          __builtin_prefetch(ObjectOf(sUndecided[index + 16u]));
        }
        const Bits edge = sUndecided[index];
        if (Marked(edge)) {
          return;
        }
        if ((edge & kEdgeString) != 0u) {
          p.strings.push_back(edge & kAddress);
          return;
        }
        const lu_byte type = ObjectOf(edge)->gch.tt;
        p.suspects
          [type == LUA_TUSERDATA   ? sweep_boundaries::kListUserdata
             : type == LUA_TTHREAD ? sweep_boundaries::kListThreads
                                   : sweep_boundaries::kListObjects]
            .push_back(edge & kAddress);
      });
      ranges.Drain(p);
    });
    sUndecided.clear();
    sStringSuspects.clear();
    Gather(sStringSuspects, &Participant::strings);
    for (int list = 0; list < sweep_boundaries::kListCount; ++list) {
      sSuspects[list].clear();
      for (Participant& p : sParticipants) {
        sSuspects[list].insert(sSuspects[list].end(), p.suspects[list].begin(), p.suspects[list].end());
        p.suspects[list].clear();
      }
    }
  }

  /**
   * Clears the entries of `lengths` whose keys, of `keys` [begin, end), have no mark. Several threads may: which of
   * two that find the same entry clears it, its tag says.
   */
  void ClearLengths(
    Table* const lengths,
    const Bits* const begin,
    const Bits* const end
  )
  {
    constexpr std::size_t kAtOnce = 16u;
    std::array<Node*, kAtOnce> places{};
    std::array<const void*, kAtOnce> dead{};
    for (const Bits* next = begin; next < end;) {
      std::size_t count = 0;
      for (; next < end && count < kAtOnce; ++next) {
        if (*next != 0u && !Marked(*next)) {
          TObject key;
          key.tt = LUA_TTABLE;
          key.value.p = ObjectOf(*next);
          places[count] = luaH_mainposition(lengths, &key);
          dead[count] = ObjectOf(*next);
          __builtin_prefetch(places[count], 1);
          ++count;
        }
      }
      for (std::size_t at = 0; at < count; ++at) {
        for (Node* node = places[at]; node != nullptr;) {
          std::atomic_ref<std::uint32_t> tag(node->keyTagAndLink);
          const std::uint32_t word = tag.load(std::memory_order_relaxed);
          if (node->KeyValue().p == dead[at] && (word & Node::kKeyTagMask) == LUA_TTABLE) {
            if ((tag.fetch_or(Node::kDeadKeyTag, std::memory_order_relaxed) & Node::kKeyTagMask) != Node::kDeadKeyTag) {
              node->i_val.tt = LUA_TNIL;
            }
            break;
          }
          const std::int32_t distance = static_cast<std::int32_t>(word) >> Node::kLinkShift;
          node = distance != 0 ? node + distance : nullptr;
        }
      }
    }
  }

  /**
   * After a clear that read the table of lengths whole: follows it from here on, if it holds nothing but lengths of
   * tables and its own `__mode`. A script that got hold of it could store anything.
   */
  void FollowLengths(
    const global_State* const g
  )
  {
    constexpr int kMostSearches = 8;
    const TObject* const registered = luaH_getnum(static_cast<Table*>(g->_registry.value.p), 2);
    if (registered->tt != LUA_TTABLE || sLengths.searches == kMostSearches) {
      return;
    }
    ++sLengths.searches;
    Table* const lengths = static_cast<Table*>(registered->value.p);
    const TString* const modeName = g->tmname[parallel_mark::kLuaTagMethodMode];
    bool known = Marked(lua::PointerBits(lengths)) && ModeOf(g, lengths->metatable) == kWeakKey;
    for (int index = 0; index < lengths->sizearray; ++index) {
      known = known && lengths->array[index].tt == LUA_TNIL;
    }
    for (int index = 0; known && index < 1 << lengths->lsizenode; ++index) {
      const Node& node = lengths->node[index];
      known = node.i_val.tt == LUA_TNIL ? node.KeyTag() < LUA_TSTRING
        : node.KeyTag() == LUA_TTABLE   ? node.i_val.tt == LUA_TNUMBER
                                        : node.KeyTag() == LUA_TSTRING && node.KeyValue().p == modeName;
    }
    if (known) {
      gLuaLengthsFollowed.store(lengths, std::memory_order_relaxed);
    }
  }

  /**
   * lua_GcCheck: a key of the table of lengths without a mark, which reading it whole would have cleared.
   */
  void CheckLengths(
    const Table* const lengths
  )
  {
    std::size_t wrong = 0;
    for (int index = 0; index < 1 << lengths->lsizenode; ++index) {
      const Node& node = lengths->node[index];
      wrong += node.KeyTag() == LUA_TTABLE && !Marked(EdgeOf(node.Key())) ? 1u : 0u;
      wrong += node.i_val.tt != LUA_TNIL && node.KeyTag() == LUA_TNONE ? 1u : 0u;
    }
    if (wrong != 0u) {
      scfa::Warnf("[GCCHECK] lua_GcUpdate: %zu lengths of dead tables stay", wrong);
    }
  }

  /**
   * The second one: the keys of weak-key tables, and all of what was marked through the userdata set aside. What was
   * written of the empty tables was read again, and is kept with those.
   */
  void ClearWeakRest(
    Collection& now
  )
  {
    Vector<WeakTable> keys;
    Gather(keys, &Participant::weakKeys);
    Vector<WeakTable> later;
    Gather(later, &Participant::weakLater);
    Gather(later, &Participant::weak);
    // The table of lengths by the keys it may lose, unless reading it whole is less work.
    Table* lengths = const_cast<Table*>(gLuaLengthsFollowed.load(std::memory_order_relaxed));
    const Vector<Bits>& added = sLengths.added;
    const Vector<Bits>& suspects = sSuspects[sweep_boundaries::kListObjects];
    const std::size_t known = keys.size();
    if (lengths != nullptr) {
      const Bits bits = lua::PointerBits(lengths);
      const auto read = [bits](const WeakTable& weak) {
        return weak.table == bits;
      };
      if (WasWritten(bits) || !std::ranges::any_of(keys, read)) {
        sLengths.Drop();
        lengths = nullptr;
      } else if ((added.size() + suspects.size()) * 2u < static_cast<std::size_t>(SlotCount(lengths))) {
        std::erase_if(keys, read);
      }
    }
    const bool byKeys = keys.size() != known;
    if (byKeys) { // its `__mode`, see `KeptInWeak`
      ++sByKeys;
      const TString* const modeName = now.g->tmname[parallel_mark::kLuaTagMethodMode];
      (void)KeptInWeak(sParticipants[0], lua::PointerBits(modeName) | kEdgeString);
    }
    Counter addedNext{byKeys ? added.size() : 0u, 256u, {}};
    Counter suspectNext{byKeys ? suspects.size() : 0u, 256u, {}};
    WeakRanges ranges;
    Counter keyNext{keys.size(), 64u, {}};
    Counter laterNext{later.size(), 64u, {}};
    Counter emptyNext{sWeakEmpty.size(), 1024u, {}};
    std::atomic<bool> gone{false};
    std::size_t work = (keys.size() + later.size()) * 4u + sWeakEmpty.size() / 16u;
    work += byKeys ? (added.size() + suspects.size()) / 4u : 0u;
    for (std::size_t index = 0; index < keys.size() && work < kSmallWork; ++index) {
      work += static_cast<std::size_t>(SlotCount(&ObjectOf(keys[index].table)->h)); // few tables, but perhaps big ones
    }
    ForAll(now, work, [&](Participant& p) {
      keyNext.Run([&](const std::size_t index) {
        if (index + 8u < keys.size()) {
          __builtin_prefetch(ObjectOf(keys[index + 8u].table));
        }
        ranges.Clear(p, keys[index], kClearKeys);
      });
      laterNext.Run([&](const std::size_t index) {
        if (const WeakTable& weak = later[index]; Marked(weak.table)) {
          if (weak.mode == kWeakValue) {
            ClearAndKeep(p, ranges, weak);
            return;
          }
          p.weakKept.push_back(weak);
          ranges.Clear(
            p,
            weak,
            ((weak.mode & kWeakKey) != 0u ? kClearKeys : 0u) | ((weak.mode & kWeakValue) != 0u ? kClearValues : 0u)
          );
        }
      });
      emptyNext.Run([&](const std::size_t index) {
        if (Bits& bits = sWeakEmpty[index]; WasWritten(bits) || !Marked(bits)) {
          bits = 0u;
          gone.store(true, std::memory_order_relaxed);
        }
      });
      std::size_t begin = 0;
      std::size_t end = 0;
      while (addedNext.Take(begin, end)) {
        ClearLengths(lengths, added.data() + begin, added.data() + end);
      }
      while (suspectNext.Take(begin, end)) {
        ClearLengths(lengths, suspects.data() + begin, suspects.data() + end);
      }
      ranges.Drain(p);
    });
    if (lengths == nullptr) {
      FollowLengths(now.g);
    } else {
      sLengths.added.clear();
      if (moho::lua_GcCheck) {
        CheckLengths(lengths);
      }
    }
    if (gone.load(std::memory_order_relaxed)) {
      std::erase(sWeakEmpty, 0u);
    }
    if (moho::lua_GcCheck) {
      CheckWeakEmpty(now.g);
    }
    Gather(sWeakEmpty, &Participant::weakEmpty);
    Gather(sWeak, &Participant::weakKept);
  }

  [[nodiscard]] inline bool IsSet(
    const GCObject* const object
  ) noexcept
  {
    const scfa::RType* const type = object->u.type;
    if (type == sSetType.load(std::memory_order_relaxed)) [[likely]] {
      return true;
    }
    const scfa::RType* known = nullptr;
    return type->dtrFunc_ == &moho::EntityCategoryTypeInfo::Destruct &&
      (sSetType.compare_exchange_strong(known, type, std::memory_order_relaxed) || known == type);
  }

  /**
   * A set of unit types is set aside for its finalizer, with the mark in its header alone: it names nothing but its
   * metatable. With thousands of them per collection that saves this one and the next several walks over them.
   */
  void HoldSet(
    Participant& p,
    GCObject* const object
  )
  {
    if (Table* const metatable = object->u.metatable; metatable != nullptr && metatable != sDefaultMetatables[1]) {
      const Bits edge = lua::PointerBits(metatable);
      if (!Marked(edge) && (p.heldMetatables.empty() || p.heldMetatables.back() != edge)) {
        p.heldMetatables.push_back(edge);
      }
    }
    object->gch.marked |= 1u; // the header's mark, until its finalizer runs: one of the others may collect
    p.asideBytes += static_cast<std::size_t>(LuaX86PayloadSize(object->u.type)); // see `SetAside`
  }

  /**
   * `luaC_separateudata` over the arrays, and the marks of what it set aside. Returns the dead bytes it counts.
   */
  [[nodiscard]] std::size_t SetAside(
    Collection& now
  )
  {
    global_State* const g = now.g;
    const bool sets = moho::lua_GcSetFinalizers;
    std::atomic<bool> mixed{false};
    const auto goes = [sets, &mixed](Participant& p, const Bits bits) {
      GCObject* const object = ObjectOf(bits);
      if (Marked(bits) || (object->gch.marked & 0x13u) != 0x02u) {
        return false;
      }
      if (sets && IsSet(object)) {
        HoldSet(p, object);
      } else {
        p.aside.push_back(bits);
        if (!IsSet(object)) {
          mixed.store(true, std::memory_order_relaxed);
        }
      }
      return true;
    };
    SplitPlan plan;
    plan.chain = true;
    const std::size_t parts =
      SplitList(now, sweep_boundaries::kListUserdata, g->rootudata, plan, goes, 0u, [](Participant&) {});

    sAside.clear();
    for (std::size_t at = 0; at < parts; ++at) {
      const Vector<Bits>& dead = sSweepParts[at].dead;
      if (dead.empty()) {
        continue;
      }
      (sAside.empty() ? g->tmudata : ObjectOf(sAside.back())->gch.next) = ObjectOf(dead.front());
      sAside.insert(sAside.end(), dead.begin(), dead.end());
    }
    if (!sAside.empty()) {
      ObjectOf(sAside.back())->gch.next = nullptr;
    }
    Vector<Bits> others;
    Gather(others, &Participant::aside);
    sSetsAside = !sAside.empty() && !mixed.load(std::memory_order_relaxed);
    Vector<Bits> metatables;
    Gather(metatables, &Participant::heldMetatables);
    for (const Bits edge : metatables) {
      if (Claim(sParticipants[0], edge, kParentHeld)) {
        sParticipants[0].held.push_back(edge);
      }
    }
    std::size_t setBytes = 0;
    for (Participant& p : sParticipants) {
      setBytes += std::exchange(p.asideBytes, 0u);
    }
    now.Lap("separate");

    std::atomic<std::size_t> bytes{setBytes};
    Counter next{others.size(), 64u, {}};
    MarkRound(now, others.size() * 3u, [&](Participant& p) {
      std::size_t begin = 0;
      std::size_t end = 0;
      if (!next.Take(begin, end)) {
        return false;
      }
      std::size_t sum = 0;
      for (std::size_t index = begin; index < end; ++index) {
        if (index + 8u < others.size()) {
          __builtin_prefetch(ObjectOf(others[index + 8u]), 1);
        }
        GCObject* const object = ObjectOf(others[index]);
        // The payload's x86 size: deadmem is charged against nblocks (LuaMemAccounting.h).
        sum += static_cast<std::size_t>(LuaX86PayloadSize(object->u.type));
        object->gch.marked |= 1u; // as in `HoldSet`
        if (Claim(p, others[index], kParentHeld)) {
          p.held.push_back(others[index]);
        }
      }
      (void)bytes.fetch_add(sum, std::memory_order_relaxed);
      return true;
    });
    return bytes.load(std::memory_order_relaxed);
  }

  /**
   * What `dead` holds without a mark needs no list any more.
   */
  void DropListsOfDead(
    const Vector<Bits>& dead,
    Counter& next
  ) noexcept
  {
    next.Run([&dead](const std::size_t index) {
      if (index + 8u < dead.size()) {
        __builtin_prefetch(&EntryOf(dead[index + 8u]), 1);
      }
      const Bits bits = dead[index];
      if (Marked(bits)) {
        return;
      }
      Entry& entry = EntryOf(bits);
      DropList(entry.list);
      entry.list = kNoList;
      ClearBit(sMode, IndexOf(bits));
    });
  }

  /**
   * Step 4, and what the marks being final settles: removed keys, dropped lists, the kept lists for next time.
   */
  [[nodiscard]] std::size_t FinishMarks(
    Collection& now
  )
  {
    ClearWeakValues(now);
    now.Lap("weak 1");
    const std::size_t deadBytes = SetAside(now);
    KeepDroppedValues(now, false);
    CloseDropped(now);
    now.Lap("set aside");
    ClearWeakRest(now);
    now.Lap("weak 2");

    // ForgetDeadRemovedKeys, and the lists of what this collection frees.
    Vector<RemovedKey> freshRemoved;
    Gather(freshRemoved, &Participant::removed);
    Counter oldKeys{sRemoved.size(), 1024u, {}};
    Counter freshKeys{freshRemoved.size(), 1024u, {}};
    std::array<Counter, sweep_boundaries::kListObjects> suspectNext{
      Counter{sSuspects[0].size(), 256u, {}}, Counter{sSuspects[1].size(), 256u, {}}
    };
    // Those of the objects can wait for their sweep: until then nothing takes a dead one's address.
    static_assert(sweep_boundaries::kListObjects + 1 == sweep_boundaries::kListCount);
    ForAll(now, sRemoved.size() + freshRemoved.size() + sSuspects[0].size() + sSuspects[1].size(), [&](Participant& p) {
      const auto forget = [&p](const RemovedKey& key) {
        if (!Marked(key.owner)) {
          return;
        }
        Node* const node = static_cast<Node*>(lua::PointerFromBits(key.node));
        const Bits edge = EdgeOf(node->Key());
        if (edge == 0u) {
          return; // a weak clear took it
        }
        if (!Marked(edge) && (ObjectOf(edge)->gch.marked & 0x11u) == 0u) {
          node->SetKeyTag(LUA_TNONE);
          return;
        }
        p.removedKept.push_back(key);
      };
      oldKeys.Run([&](const std::size_t index) {
        if (index + 8u < sRemoved.size()) {
          __builtin_prefetch(lua::PointerFromBits(sRemoved[index + 8u].node));
        }
        if (!WasWritten(sRemoved[index].owner)) { // else read again, and the slot may be gone
          forget(sRemoved[index]);
        }
      });
      freshKeys.Run([&](const std::size_t index) {
        forget(freshRemoved[index]);
      });
      for (int list = 0; list < sweep_boundaries::kListObjects; ++list) {
        DropListsOfDead(sSuspects[list], suspectNext[list]);
      }
    });
    sRemoved.clear();
    Gather(sRemoved, &Participant::removedKept);
    sAskAll = false; // `TakeBack` has told the lists

    const Bits mainBits = lua::PointerBits(now.g->mainthread);
    Gather(sFunctions, &Participant::functions);
    std::erase_if(sFunctions, [](const Bits bits) {
      return !Marked(bits);
    });
    Gather(sModes, &Participant::modes);
    std::erase_if(sModes, [](const WeakTable& mode) {
      return !Marked(mode.table);
    });
    Gather(sStaticChildren, &Participant::staticChildren);
    Gather(sHeld, &Participant::held);
    Gather(sUnknown, &Participant::unknown);
    if (now.full == nullptr || !sUnknown.empty()) {
      Gather(sRecent, &Participant::recent);
    } else {
      for (Participant& p : sParticipants) {
        p.recent.clear(); // nothing was marked by count
      }
    }

    // The stacks to trim, in list order; the main thread's first, as the root it is.
    Vector<Bits> shrink;
    Gather(shrink, &Participant::shrink);
    std::erase_if(shrink, [mainBits](const Bits bits) {
      return bits != mainBits && !Marked(bits);
    });
    if (!shrink.empty()) {
      std::sort(shrink.begin(), shrink.end()); // only searched below; the trims go in list order
      if (std::binary_search(shrink.begin(), shrink.end(), mainBits)) {
        parallel_mark::FinishThreadStack(now.g->mainthread);
      }
      const auto trim = [&shrink, mainBits](const Bits bits) {
        if (bits != 0u && bits != mainBits && std::binary_search(shrink.begin(), shrink.end(), bits)) {
          parallel_mark::FinishThreadStack(&ObjectOf(bits)->th);
        }
      };
      for (const Bits bits : sViews[sweep_boundaries::kListThreads].fresh) {
        trim(bits);
      }
      const Vector<Bits>& threads = sKept[sweep_boundaries::kListThreads].slots;
      std::for_each(threads.rbegin(), threads.rend(), trim);
    }

    now.Lap("settle");
    return deadBytes;
  }

  /**
   * What the thread between two collections does once a collection that was left to the shipped mark is over: next to
   * that mark it would only take a CPU and the memory's bandwidth from it.
   */
  enum class EAfterShipped
  {
    Nothing,
    Rest,          // the memory stays as it is
    PrepareTables, // for the next collection of the same heap
    GiveMemoryBack
  };
  EAfterShipped sAfterShipped = EAfterShipped::Nothing;

  /**
   * The shipped mark and sweep of a collection `Mark` declined are through.
   */
  void AfterShipped()
  {
    if (!moho::IsSimThread()) {
      return;
    }
    switch (std::exchange(sAfterShipped, EAfterShipped::Nothing)) {
    case EAfterShipped::Nothing:
      break;
    case EAfterShipped::Rest:
      sBackground.Rest();
      break;
    case EAfterShipped::PrepareTables: {
      std::uintptr_t base = 0;
      std::size_t bytes = 0;
      lua::ArenaUsedRange(base, bytes);
      NoteGrowth(bytes);
      sBackground.Start(false);
      break;
    }
    case EAfterShipped::GiveMemoryBack:
      sBackground.RestWithoutHeap();
      break;
    }
  }

  /**
   * Whether the marks of `g` can be kept beside it; then there are tables for them.
   */
  [[nodiscard]] bool CanFollow(
    const global_State* const g
  )
  {
    return sKeepWeakTablesOf.load(std::memory_order_relaxed) != g &&
      g->tmudata == nullptr && // else inside a finalizer, with others waiting: the shipped mark's
      (g->userGCFunction == nullptr || g->userGCFunction == &LuaPlusGCFunction) &&
      g->reallocFunc == &luaHelper_ReallocFunction && // else a host's own allocator: blocks outside the range
      AllocateTables();
  }

  void LimitSegments() noexcept
  {
    sSegmentLimit =
      std::min({kMaxSegments, std::size_t{moho::gLuaGcUpdateListSegments}, MaxSideBytes() / kSegmentBytes});
  }

  /**
   * `now` is a mark of `state`'s heap with these threads.
   */
  void Bind(
    Collection& now,
    lua_State* const state,
    const GcWorkerPoolInfo& pool
  )
  {
    now.g = state->l_G;
    now.state = state;
    now.pool = pool;
    if (sParticipants.size() < pool.workerCount + 1u) {
      Vector<Participant> grown(pool.workerCount + 1u);
      std::move(sParticipants.begin(), sParticipants.end(), grown.begin());
      sParticipants = std::move(grown);
    }
  }

  constinit thread_local char tThisThread = 0;         // only its address is used
  std::atomic<const char*> sSweepAfterThread{nullptr}; // the thread that runs the heap of `lua::gSweepAfterOf`

  /**
   * `mark` by updating the last collection's; false when this one cannot, with nothing changed.
   */
  [[nodiscard]] bool Mark(
    lua_State* const state,
    std::size_t& deadBytes
  )
  {
    sActive = false;
    global_State* const g = state->l_G;
    if (!moho::IsSimThread()) {
      return false;
    }
    if (lua::gSweepAfterOf.load(std::memory_order_acquire) != nullptr) { // another heap's: what is kept is still its
      if (sSweepAfterThread.load(std::memory_order_relaxed) != &tThisThread) {
        return false;
      }
      lua::FinishTheSweepAfter();
    }
    Collection& now = sNow;
    now = Collection{};
    now.last = lua::GcTimer::Current() != nullptr ? lua::GcTimer::Now() : 0;
    const GcWorkerPoolInfo pool = parallel_mark::GetActiveGcPool();
    const bool wanted = moho::lua_GcUpdate && (pool.IsParallel() || moho::lua_GcUpdateAlone) && HasRoom(g);
    sBackground.TakeForCollection();
    now.Lap("wait");
    const bool possible = wanted && CanFollow(g);
    sFollows.store(possible, std::memory_order_relaxed);
    LimitSegments();
    // Two of one heap in a row: a state's first is often its only one (the states of a game's start), and with another
    // heap's in between every one would mark everything.
    const global_State* const kept = sHeap.load(std::memory_order_relaxed);
    sInARow = std::exchange(sLast, g) == g ? sInARow + 1u : 1u;
    const bool again = sInARow > 1u;
    const bool first = possible && (kept != g || !again);
    const bool covered = possible && !first && CoverRange();
    if (!covered) {
      Invalidate();
      if (lua::gc_log::Current().g != nullptr) {
        DropLog();
      }
      if (first && sInARow < kTakesOverAfter && kept != nullptr && kept != g && g->nblocks < sHeapBlocks) {
        sAfterShipped = EAfterShipped::Rest; // the memory stays the larger heap's
      } else if (first) {
        sHeap.store(g, std::memory_order_relaxed);
        sHeapBlocks = g->nblocks;
        sAfterShipped = EAfterShipped::PrepareTables;
      } else if (possible || !wanted) {
        if (possible) {
          NoteNoRoom(g);
        }
        sAfterShipped = EAfterShipped::GiveMemoryBack;
      } else { // only this time
        sAfterShipped = EAfterShipped::Rest;
      }
      return false;
    }

    Bind(now, state, pool);
    sHelped = pool.IsParallel();
    ++sCollections;
    sAlone += sHelped ? 0 : 1;

    // Until this collection is through, the kept data is unknown: whatever throws leaves it so.
    const std::uint64_t epoch = sweep_shadow::sRootListEpoch.load(std::memory_order_relaxed);
    const bool valid = sValid.exchange(false, std::memory_order_relaxed);
    const char* unknown = nullptr;
    if (!valid) {
      unknown = "invalidated";
    } else if (sEpoch != epoch) {
      unknown = "lists changed";
    } else if (lua::gc_log::gLog.load(std::memory_order_relaxed) != &lua::gc_log::Current()) {
      unknown = "the sim's thread changed";
    } else if (sSweeping) {
      unknown = "a sweep that threw";
    } else if (sWrittenCount.load(std::memory_order_relaxed) > kMaxWritten) {
      unknown = "too many writes";
    } else if (
      sDefaultMetatables[0] != DefaultTableMetatable(g) || sDefaultMetatables[1] != DefaultUserdataMetatable(g)
    ) {
      unknown = "default metatable";
    } else if (
      const LuaState* const root = RootStateOf(g); root != sObjectsOf.load(std::memory_order_relaxed) ||
      (root != nullptr && (sMarker == nullptr || sMarker->m_state != root))
    ) {
      unknown = "another list of LuaObjects";
    }
    sSweeping = false;
    sLinkedElsewhere = lua::gc_log::gLinkedElsewhere.exchange(false, std::memory_order_relaxed);
    sHeapBlocks = g->nblocks;
    sMainBits = lua::PointerBits(g->mainthread);
    sEpoch = epoch;
    // Up to the weak clears only the side data and the nil tails of stacks have changed, so whatever fails here (memory
    // for a list, an object outside the range) leaves this collection to the shipped mark, the next one to a full one.
    try {
      const scfa::MayBeRefused without(scfa::RefusableRequest::ScriptCollector);
      if (unknown == nullptr) {
        sChunksWritten = std::max(sChunksWritten, sChunksUsed);
      }
      if (unknown == nullptr && !TakeBack(now)) {
        unknown = "a changed mode";
      }
      if (unknown != nullptr) {
        Reset(now, unknown);
        now.Lap("reset");
      }
      sViews[sweep_boundaries::kListUserdata].Plan(g, sweep_boundaries::kListUserdata, g->rootudata);
      sViews[sweep_boundaries::kListThreads].Plan(g, sweep_boundaries::kListThreads, g->rootgc1);
      sViews[sweep_boundaries::kListUserdata].Repair(pool, g, sweep_boundaries::kListUserdata);
      sViews[sweep_boundaries::kListThreads].Repair(pool, g, sweep_boundaries::kListThreads);
      MarkFromRoots(now);
      KeepDroppedValues(now, true);
    } catch (const std::exception& error) {
      ++sFailures;
      if (sFailures <= 10) {
        scfa::Warnf("lua_GcUpdate: %s, this collection marks the shipped way", error.what());
      }
      if (dynamic_cast<const std::bad_alloc*>(&error) != nullptr) {
        NoteNoRoom(g);
        DropLog();
        sAfterShipped = EAfterShipped::GiveMemoryBack;
      } else {
        sAfterShipped = EAfterShipped::Rest;
      }
      return false;
    }
    sNoRoomFrom = 0;
    sValid.store(true, std::memory_order_release); // FinishMarks reports tables for the next collection
    sClearing = true;
    try {
      deadBytes = FinishMarks(now);
      sClearing = false;
    } catch (...) {
      sClearing = false;
      Invalidate();
      sBackground.Rest();
      throw;
    }
    sActive = true;
    return true;
  }

  /**
   * The finalizers' loop is at the `index`-th userdata of `g`: asks for one a little ahead.
   */
  [[gnu::noinline]] void AskAhead(
    const global_State* const g,
    const std::size_t index
  ) noexcept
  {
    constexpr std::size_t kAhead = 6u;
    if (lua::gc_log::Current().g == g && index + kAhead < sAside.size()) {
      const char* const object = reinterpret_cast<const char*>(ObjectOf(sAside[index + kAhead]));
      __builtin_prefetch(object, 1);
      __builtin_prefetch(object + 64, 1);
    }
  }

  /**
   * The words of a dead set of unit types, null when they lie inside it.
   */
  [[nodiscard]] unsigned int* WordsOutside(
    GCObject* const object
  ) noexcept
  {
    scfa::core::FastVectorN<unsigned int, 2>& words =
      static_cast<moho::EntityCategorySet*>(object->u.Payload())->mBits.mWords;
    return words.UsingInlineStorage() ? nullptr : words.start_;
  }

  /**
   * lua_GcCheck: what the finalizers one by one would leave: the userdata list, its boundaries, the sets themselves (a
   * script can still find one as a key of a weak table), and the order in which the storages that may hold a number
   * go.
   */
  struct FinalizersOneByOne
  {
    std::vector<const GCObject*> list; // the new head first
    std::vector<const unsigned int*> noted;
    std::vector<GCObject*> boundaries;
    std::vector<std::array<std::byte, sizeof(moho::EntityCategorySet)>> payloads; // in the order of the finalizers
    std::size_t countdown = 0;
    std::size_t made = 0;

    bool kept = false; // they went into the kept list instead of the log

    explicit FinalizersOneByOne(
      const global_State* const g,
      const bool keeps
    )
      : kept(keeps)
    {
      list.push_back(g->rootudata);
      const sweep_boundaries::HeapBoundaries* const b = sweep_boundaries::FindBoundaries(g);
      if (b != nullptr) {
        boundaries = b->linked[sweep_boundaries::kListUserdata];
        countdown = b->countdown[sweep_boundaries::kListUserdata];
      }
      made = Noted().size();
      for (GCObject* object = g->tmudata; object != nullptr; object = object->gch.next) {
        list.insert(list.begin() + (list.size() - 1u), object);
        // A finalized set is empty: no storage, the rest as it was.
        auto* const set = static_cast<moho::EntityCategorySet*>(object->u.Payload());
        auto& payload = payloads.emplace_back();
        std::memcpy(payload.data(), set, sizeof(*set));
        const auto* const words = reinterpret_cast<const std::byte*>(&set->mBits.mWords.start_);
        std::memset(payload.data() + (words - reinterpret_cast<const std::byte*>(set)), 0, 3u * sizeof(void*));
        if (
          const unsigned int* const outside = WordsOutside(object);
          outside != nullptr && moho::SimBlockLane::MayHoldNumber(outside)
        ) {
          noted.push_back(outside);
        }
        if (b != nullptr && --countdown == 0u) {
          countdown = sweep_boundaries::kObjectsPerBoundary;
          boundaries.push_back(object);
        }
      }
      std::reverse(list.begin(), list.end() - 1);
    }

    [[nodiscard]] std::span<const Bits> Noted() const noexcept
    {
      if (kept) {
        return sKept[sweep_boundaries::kListUserdata].slots;
      }
      return lua::gc_log::Current().made[lua::gc_log::kUserdata];
    }

    void Compare(
      const global_State* const g,
      const std::vector<const unsigned int*>& went
    ) const
    {
      const GCObject* object = g->rootudata;
      std::size_t wrong = 0;
      bool emptied = true;
      for (std::size_t index = 0; index < list.size(); ++index) {
        if (object != list[index] || (index + 1u < list.size() && (object->gch.marked & 0x3u) != 0u)) {
          ++wrong;
          break;
        }
        if (index + 1u < list.size()) {
          const auto& payload = payloads[payloads.size() - 1u - index];
          emptied = emptied && std::memcmp(payload.data(), &object->u + 1, payload.size()) == 0;
        }
        object = object != nullptr ? object->gch.next : nullptr;
      }
      const std::span<const Bits> log = Noted();
      bool logged = log.size() == made + list.size() - 1u;
      for (std::size_t index = 0; logged && index + 1u < list.size(); ++index) {
        logged = log[log.size() - 1u - index] == lua::PointerBits(list[index]);
      }
      const sweep_boundaries::HeapBoundaries* const b = sweep_boundaries::FindBoundaries(g);
      const bool bounds = b == nullptr ||
        (b->countdown[sweep_boundaries::kListUserdata] == countdown &&
         b->linked[sweep_boundaries::kListUserdata] == boundaries);
      if (wrong != 0u || !emptied || !logged || !bounds || went != noted) {
        scfa::Warnf(
          "[GCCHECK] lua_GcSetFinalizers: %zu sets finalized together: list %s, sets %s, log %s, boundaries %s, order "
          "of "
          "the numbered storages %s",
          list.size() - 1u,
          wrong != 0u ? "different" : "same",
          emptied ? "same" : "different",
          logged ? "same" : "different",
          bounds ? "same" : "different",
          went != noted ? "different" : "same"
        );
      }
    }
  };

  /**
   * `luaC_callGCTM` when all that wait are sets of unit types: their finalizer runs no script and only gives a block
   * of memory back, so the collection's threads share them. False: nothing is done.
   */
  [[nodiscard]] bool FinalizeSets(
    lua_State* const state
  )
  {
    constexpr std::size_t kPerPart = 512u;
    global_State* const g = state->l_G;
    // Every Lua state comes here, on its own thread; what follows is the sim's.
    if (!moho::IsSimThread()) {
      return false;
    }
    constexpr std::size_t kFew = 512u; // below it the threads take longer to wake
    if (sHeap.load(std::memory_order_relaxed) != g || !std::exchange(sSetsAside, false)) {
      return false;
    }
    const std::size_t count = sAside.size();
    lua::gc_log::Log& log = lua::gc_log::Current();
    // Only while the thread between two collections has a sweep to do does it leave the kept lists alone.
    KeptList& kept = sKept[sweep_boundaries::kListUserdata];
    const bool keeps = lua::gSweepAfterOf.load(std::memory_order_relaxed) == g;
    if (
      !moho::lua_GcSetFinalizers || count < kFew || g->tmudata != ObjectOf(sAside.front()) || log.g != g ||
      lua::gc_log::gLog.load(std::memory_order_relaxed) != &log
    ) {
      return false;
    }
    // Everything that needs memory comes first.
    static std::vector<GCObject*> sNoted; // the sets whose storage may hold a number, each part's from its own start
    static std::vector<std::size_t> sNotedOf;
    const std::size_t parts = (count + kPerPart - 1u) / kPerPart;
    std::vector<Bits>& made = log.made[lua::gc_log::kUserdata];
    sweep_boundaries::HeapBoundaries* const b = sweep_boundaries::FindBoundaries(g);
    std::optional<FinalizersOneByOne> expected;
    try {
      const scfa::MayBeRefused without(scfa::RefusableRequest::ScriptCollector);
      sNoted.resize(std::max(sNoted.size(), count));
      sNotedOf.assign(parts, 0u);
      if (keeps) {
        kept.slots.reserve(kept.slots.size() + count);
      }
      made.reserve(made.size() + count);
      if (b != nullptr) {
        std::vector<GCObject*>& linked = b->linked[sweep_boundaries::kListUserdata];
        linked.reserve(linked.size() + count / sweep_boundaries::kObjectsPerBoundary + 1u);
      }
      if (moho::lua_GcCheck) {
        expected.emplace(g, keeps);
      }
    } catch (const std::bad_alloc&) {
      return false;
    }

    GCObject* const before = g->rootudata;
    std::atomic<bool> plain{true}; // nothing but a mark keeps them
    const auto part = [count, before, &plain](const std::size_t at) {
      const std::size_t start = at * kPerPart;
      const std::size_t stop = std::min(count, start + kPerPart);
      std::size_t noted = start;
      for (std::size_t index = start; index < stop; ++index) {
        if (index + 12u < stop) {
          const char* const ahead = reinterpret_cast<const char*>(ObjectOf(sAside[index + 12u]));
          __builtin_prefetch(ahead, 1);
          __builtin_prefetch(ahead + 64);
        }
        if (index + 6u < stop) {
          if (const unsigned int* const words = WordsOutside(ObjectOf(sAside[index + 6u])); words != nullptr) {
            __builtin_prefetch(words, 1);
          }
        }
        GCObject* const object = ObjectOf(sAside[index]);
        object->gch.next = index != 0u ? ObjectOf(sAside[index - 1u]) : before; // each goes in front of the list
        object->gch.marked &= 0xFCu;
        if ((object->gch.marked & 0xF9u) != 0u) {
          plain.store(false, std::memory_order_relaxed);
        }
        if (
          const unsigned int* const words = WordsOutside(object);
          words != nullptr && moho::SimBlockLane::MayHoldNumber(words)
        ) {
          sNoted[noted++] = object;
        } else {
          moho::EntityCategoryTypeInfo::Destruct(object->u.Payload());
        }
      }
      sNotedOf[at] = noted - start;
    };
    sNow.pool.ParallelFor(parts, 1u, [&part](const std::size_t begin, const std::size_t end) {
      for (std::size_t at = begin; at < end; ++at) {
        part(at);
      }
    });

    // The numbers go back in the order of the finalizers, as the last one returned is the next one taken.
    std::vector<const unsigned int*> went;
    for (std::size_t at = 0; at < parts; ++at) {
      for (std::size_t index = 0; index < sNotedOf[at]; ++index) {
        GCObject* const object = sNoted[at * kPerPart + index];
        if (expected.has_value()) {
          went.push_back(WordsOutside(object));
        }
        moho::EntityCategoryTypeInfo::Destruct(object->u.Payload());
      }
    }
    g->tmudata = nullptr;
    g->rootudata = ObjectOf(sAside.back());
    state->top->value.p = g->rootudata; // the slot that held each while its finalizer ran
    state->top->tt = LUA_TUSERDATA;
    if (keeps && plain.load(std::memory_order_relaxed)) {
      kept.slots.insert(kept.slots.end(), sAside.begin(), sAside.end());
      kept.finalized = count;
    } else {
      made.insert(made.end(), sAside.begin(), sAside.end());
    }
    if (b != nullptr) { // NoteLinked for each
      std::size_t& countdown = b->countdown[sweep_boundaries::kListUserdata];
      std::size_t at = countdown - 1u;
      for (; at < count; at += sweep_boundaries::kObjectsPerBoundary) {
        b->linked[sweep_boundaries::kListUserdata].push_back(ObjectOf(sAside[at]));
      }
      countdown = at - count + 1u;
    }
    (void)moho::gLuaGcSetsFinalized.fetch_add(count, std::memory_order_relaxed);
    if (expected.has_value()) {
      expected->Compare(g, went);
    }
    return true;
  }

  void FreeParts(
    lua_State* const state,
    const std::size_t parts
  )
  {
    for (std::size_t at = 0; at < parts; ++at) {
      const Vector<Bits>& dead = sSweepParts[at].dead;
      for (std::size_t index = 0; index < dead.size(); ++index) {
        if (index + 12u < dead.size()) {
          __builtin_prefetch(ObjectOf(dead[index + 12u]));
        }
        freeobj(ObjectOf(dead[index]), state);
      }
    }
  }

  void SweepStrings(
    lua_State* const state
  )
  {
    global_State* const g = state->l_G;
    std::vector<Bits>& fresh = lua::gc_log::Current().made[lua::gc_log::kStrings];
    if (sStringCount + fresh.size() == static_cast<std::size_t>(g->strt.nuse)) {
      sStringSuspects.insert(sStringSuspects.end(), sStringsByHeader.begin(), sStringsByHeader.end());
      sStringSuspects.insert(sStringSuspects.end(), fresh.begin(), fresh.end());
    } else {
      sRereads += sStringCount != static_cast<std::size_t>(-1) ? 1 : 0;
      ReadStrings(sNow.pool, g);
    }
    fresh.clear();
    sStringsByHeader.clear();
    Vector<std::uint32_t> buckets;
    for (std::size_t index = 0; index < sStringSuspects.size(); ++index) {
      if (index + 16u < sStringSuspects.size() && !Marked(sStringSuspects[index + 16u])) {
        __builtin_prefetch(ObjectOf(sStringSuspects[index + 16u]));
      }
      const Bits bits = sStringSuspects[index];
      if (Marked(bits)) {
        continue;
      }
      const TString* const string = &ObjectOf(bits)->ts;
      if ((string->marked & 0xF9u) != 0u) {
        sStringsByHeader.push_back(bits);
        continue;
      }
      buckets.push_back(string->hash & static_cast<lu_hash>(g->strt.size - 1));
    }
    std::sort(buckets.begin(), buckets.end()); // bucket numbers, equal ones dropped: one order on every host
    buckets.erase(std::unique(buckets.begin(), buckets.end()), buckets.end());
    for (const std::uint32_t bucket : buckets) {
      GCObject** link = &g->strt.hash[bucket];
      while (GCObject* const object = *link) {
        if (KeptBySweep(object)) {
          link = &object->gch.next;
        } else {
          *link = object->gch.next;
          --g->strt.nuse;
          freeobj(object, state);
        }
      }
    }
    sStringCount = static_cast<std::size_t>(g->strt.nuse);
  }

  /**
   * SCFA_LUAGC_TIMING: this collection's laps, its longest shares (what a lap has beyond them is waiting), its sizes.
   */
  void LogTimes(
    const Collection& now
  )
  {
    std::string walls;
    std::string shares;
    std::string means;
    char piece[64];
    for (const auto& [name, wall, busy, mean] : now.laps) {
      std::snprintf(piece, sizeof(piece), " %s=%.3f", name, lua::GcTimer::TicksToMs(wall));
      walls += piece;
      std::snprintf(piece, sizeof(piece), " %s=%.3f", name, lua::GcTimer::TicksToMs(busy));
      shares += piece;
      std::snprintf(piece, sizeof(piece), " %s=%.3f", name, lua::GcTimer::TicksToMs(mean));
      means += piece;
    }
    std::size_t listWords = 0;
    std::size_t droppedWords = 0;
    for (std::uint32_t index = 1; index < sSegmentCount; ++index) {
      listWords += sSegments[index]->used;
      droppedWords += sSegments[index]->dropped.load(std::memory_order_relaxed);
    }
    std::size_t entries = 0;
    for (const Entry* const chunk : sEntries) {
      entries += chunk != nullptr ? kChunkBytes : 0u;
    }
    std::size_t arrays = sGatherReady.load(std::memory_order_relaxed) * kGatherBlock;
    for (const KeptList& kept : sKept) {
      arrays += kept.slots.capacity() * sizeof(Bits);
    }
    const long n = sCollections.load();
    scfa::Logf("[LUAGC-U] n=%ld full=%d%s", n, now.full != nullptr ? 1 : 0, walls.c_str());
    scfa::Logf("[LUAGC-W] n=%ld rounds=%d alone=%d%s", n, now.rounds, now.alone, shares.c_str());
    scfa::Logf("[LUAGC-X] n=%ld%s", n, means.c_str());
    if (now.full != nullptr) {
      scfa::Logf("[LUAGC-F] n=%ld marks everything: %s", n, now.full);
    }
    using namespace sweep_boundaries;
    scfa::Logf(
      "[LUAGC-V] n=%ld fresh=%zu freed=%zu coroutines=%zu written=%zu newObjects=%zu gone=%zu twice=%zu undecided=%zu "
      "rescued=%zu searched=%zu "
      "walked=%zu functions=%zu "
      "weak=%zu removed=%zu segments=%u free=%zu words=%zu dropped=%zu entriesMB=%zu listsMB=%zu arraysMB=%zu "
      "bitsMB=%zu vectorsMB=%zu givebacks=%zu "
      "udata=%zu threads=%zu objects=%zu holes=%zu strings=%zu",
      n,
      now.fresh,
      now.freed,
      now.freedThreads,
      now.written,
      sRootWalk.Nodes(),
      now.gone,
      sTwice.size(),
      now.undecided,
      now.rescued,
      sUnknown.size(),
      now.walked,
      sFunctions.size(),
      sWeak.size() + sWeakEmpty.size(),
      sRemoved.size(),
      sSegmentCount,
      sFreeSegments.size(),
      listWords,
      droppedWords,
      entries >> 20,
      sSegmentCount * kSegmentBytes >> 20,
      arrays >> 20,
      4u * sWordsUsed * sizeof(std::uint64_t) >> 20,
      sVectorBytes.load() >> 20,
      sGiveBacks.load(),
      sKept[kListUserdata].slots.size(),
      sKept[kListThreads].slots.size(),
      sKept[kListObjects].slots.size(),
      sKept[kListObjects].holes,
      sStringCount
    );
  }

  /**
   * The sweep's question to an object of a list.
   */
  constexpr auto kGoes = [](const Bits bits) {
    return !Marked(bits) && (ObjectOf(bits)->gch.marked & 0xF9u) == 0u;
  };

  /**
   * The parallel sweep, should it run next, finds its boundaries.
   */
  void NoteSurvivors(
    sweep_boundaries::HeapBoundaries& boundaries,
    const int list
  )
  {
    const Vector<Bits>& slots = sKept[list].slots;
    for (std::size_t at = slots.size(); at > sweep_boundaries::kObjectsPerBoundary;) {
      at -= sweep_boundaries::kObjectsPerBoundary;
      while (at != 0u && slots[at] == 0u) {
        --at;
      }
      if (slots[at] != 0u) {
        boundaries.survivors[list].push_back(ObjectOf(slots[at]));
      }
    }
  }

  void __cdecl KeepBlock(
    void*,
    int,
    void*
  )
  {}

  /**
   * lua_GcCheck: what the sweep of the object list in the step would leave.
   */
  struct SweepInStep
  {
    std::vector<const GCObject*> list;
    lu_mem refund = 0;

    explicit SweepInStep(
      GCObject* const head
    )
    {
      global_State counting{};
      counting.freeFunc = &KeepBlock;
      lua_State state{};
      state.l_G = &counting;
      for (GCObject* object = head; object != nullptr; object = object->gch.next) {
        if (kGoes(lua::PointerBits(object))) {
          freeobj(object, &state);
        } else {
          list.push_back(object);
        }
      }
      refund = counting.nblocks;
    }

    void Compare(
      const GCObject* object,
      const lu_mem refunded
    ) const
    {
      const KeptList& kept = sKept[sweep_boundaries::kListObjects];
      std::size_t place = kept.slots.size();
      std::size_t same = 0;
      bool arrays = true;
      for (; object != nullptr && same < list.size() && object == list[same]; object = object->gch.next, ++same) {
        while (place != 0u && kept.slots[place - 1u] == 0u) {
          --place;
        }
        arrays = arrays && place-- != 0u && kept.slots[place] == lua::PointerBits(object) &&
          EntryOf(lua::PointerBits(object)).place == place;
      }
      if (object != nullptr || same != list.size() || !arrays || refunded != refund) {
        scfa::Warnf(
          "[GCCHECK] lua_GcSweepAfter: %zu objects stay, the list has them %s after %zu, the array %s, freed %lld "
          "bytes of %lld",
          list.size(),
          object != nullptr || same != list.size() ? "different" : "all",
          same,
          arrays ? "the same" : "others",
          -static_cast<long long>(static_cast<std::make_signed_t<lu_mem>>(refunded)),
          -static_cast<long long>(static_cast<std::make_signed_t<lu_mem>>(refund))
        );
      }
    }
  };

  /**
   * The sweep of the object list that a collection left for the steps after it.
   */
  struct SweepAfter
  {
    global_State* g = nullptr;
    GCObject* head = nullptr; // its list, until it is split
    std::size_t parts = 0;
    bool failed = false;   // for want of memory
    bool begun = false;    // and by then blocks were freed
    bool timed = false;    // SCFA_LUAGC_TIMING
    long long busy = 0;    // the ticks it took, on whichever thread
    std::size_t least = 0; // bytes of what surely stays
    bool limited = false;  // `LimitAfter` has run
    lu_mem blocks = 0;     // and `nblocks` then
    std::size_t deadUserdata = 0;
    int steps = 0; // that ended since
    std::unique_ptr<const SweepInStep> expected;
  };
  [[clang::no_destroy]] SweepAfter sAfter;

  /**
   * Whether `g`'s last collection left its object list to be swept.
   */
  [[nodiscard]] inline bool SweepsAfter(
    const global_State* const g
  ) noexcept
  {
    return lua::gSweepAfterOf.load(std::memory_order_relaxed) == g;
  }

  /**
   * The split and the freeing, on the thread between two collections, or on the heap's own if that one got no core. It
   * touches the links of what stays, the blocks of what goes, and what is kept beside the heap.
   */
  void SweepObjects() noexcept
  {
    const long long start = sAfter.timed ? lua::GcTimer::Now() : 0;
    const int rounds = sNow.rounds;
    const int fails = moho::gLuaGcSweepAfterFails.exchange(0, std::memory_order_relaxed);
    try {
      const scfa::MayBeRefused without(scfa::RefusableRequest::ScriptCollector);
      if (fails == 1) {
        scfa::MemoryRefused::Throw(0);
      }
      const Vector<Bits>& suspects = sSuspects[sweep_boundaries::kListObjects];
      Counter dropNext{suspects.size(), 256u, {}};
      sAfter.parts = SplitList(
        sNow,
        sweep_boundaries::kListObjects,
        sAfter.head,
        SplitPlan{true, true},
        kGoes,
        suspects.size(),
        [&](Participant&) {
        DropListsOfDead(suspects, dropNext);
      }
      );
      if (fails == 2) {
        scfa::MemoryRefused::Throw(0);
      }
    } catch (...) {
      sAfter.failed = true;
      sAfter.begun = sNow.rounds != rounds;
    }
    sAfter.busy = sAfter.timed ? lua::GcTimer::Now() - start : 0;
  }

  /**
   * The oldest of the objects made since the step, which `newest` leads to.
   */
  [[nodiscard]] GCObject* OldestOf(
    const global_State* const g,
    GCObject* const newest
  ) noexcept
  {
    const link_log::Log& log = link_log::tLog;
    if (log.g == g && !log.objects.empty() && log.objects.front()->gch.next == nullptr) {
      return log.objects.front();
    }
    GCObject* object = newest;
    while (object->gch.next != nullptr) {
      object = object->gch.next;
    }
    return object;
  }

  /**
   * SCFA_LUAGC_TIMING: what a collection left for later steps cost the sim thread there, and the other thread.
   */
  void LogSweepAfter(
    const bool swept,
    const long long start,
    const long long waited
  )
  {
    const long long sim = lua::GcTimer::Now() - start;
    scfa::Logf(
      "[LUAGC-A] n=%ld steps=%d sim=%.3f thread=%.3f wait=%.3f",
      sCollections.load(),
      sAfter.steps,
      lua::GcTimer::TicksToMs(sim),
      lua::GcTimer::TicksToMs(swept ? sAfter.busy : 0),
      lua::GcTimer::TicksToMs(waited)
    );
  }

  /**
   * `LuaGcSweepAfter.h`: the heap's own thread takes over what the sweep left. `workers`: the sim's may help.
   */
  void FinishSweep(
    const bool workers
  ) noexcept
  {
    struct Leaves // last of all: until then no other thread's collection touches what is kept
    {
      ~Leaves()
      {
        sSweepAfterThread.store(nullptr, std::memory_order_relaxed);
        lua::gSweepAfterOf.store(nullptr, std::memory_order_release);
      }
    } const leaves;
    SweepAfter& sweep = sAfter;
    global_State* const g = sweep.g;
    const long long start = sweep.timed ? lua::GcTimer::Now() : 0;
    const bool swept = sBackground.TakeSweep();
    const long long waited = sweep.timed ? lua::GcTimer::Now() - start : 0;
    if (!swept) {
      sNow.pool = parallel_mark::GetActiveGcPool();
      sNow.after = !workers || !sNow.pool.IsParallel();
      SweepObjects();
    }
    sNow.after = false;
    GCObject* const made = g->rootgc;
    const auto linkMade = [g, made](GCObject* const head) {
      if (made != nullptr) {
        OldestOf(g, made)->gch.next = head;
      }
      g->rootgc = made != nullptr ? made : head;
    };
    if (std::exchange(sweep.failed, false)) { // `sSweeping` stays: the next collection marks everything
      scfa::Warnf("lua_GcSweepAfter: no memory for the sweep of the object list");
      if (!sweep.begun) {
        linkMade(sweep.head);
      } else { // some of the list is freed: nothing walks it again, and what stays of it is never freed
        JoinFreed(sNow, sSweepParts.size());
      }
      sweep.expected = nullptr;
      sBackground.Rest();
      return;
    }

    const lu_mem before = g->nblocks;
    JoinFreed(sNow, sweep.parts);
    const lu_mem refund = g->nblocks - before;
    if (sweep.limited) {
      g->GCthreshold = LuaGcThresholdAfter(sweep.blocks + refund, sweep.deadUserdata);
      ++moho::gLuaGcSweepsAfter;
    }
    if (const auto expected = std::exchange(sweep.expected, nullptr); expected != nullptr) {
      expected->Compare(sweep.head, refund);
    }
    linkMade(sweep.head);
    if (sweep_boundaries::HeapBoundaries* const boundaries = sweep_boundaries::FindBoundaries(g)) {
      NoteSurvivors(*boundaries, sweep_boundaries::kListObjects);
    }
    sSweeping = false;
    sNeeds.Note(std::max({sNow.fresh, sNow.freed, sNow.walked}));
    sBackground.Start(true);
    if (sweep.timed) {
      LogSweepAfter(swept, start, waited);
    }
  }

  /**
   * After `checkSizes`: the true limit needs the bytes of what is dead. Until then one that is not above it: with
   * L the bytes that stay at least, as many new ones as L less the dead userdata never reach the true one.
   */
  void LimitAfter(
    global_State* const g,
    const std::size_t deadUserdata
  ) noexcept
  {
    if (!SweepsAfter(g)) {
      return;
    }
    sAfter.limited = true;
    sAfter.blocks = g->nblocks;
    sAfter.deadUserdata = deadUserdata;
    const std::size_t least = std::min<std::size_t>(sAfter.least, 0x10000000u);
    g->GCthreshold = g->nblocks + (least > deadUserdata ? least - deadUserdata : 0u);
  }

  void StepEnded(
    const global_State* const g
  ) noexcept
  {
    sStepped.store(g, std::memory_order_relaxed);
    if (SweepsAfter(g) && ++sAfter.steps >= moho::lua_GcSweepAfter) {
      FinishSweep(true);
    }
  }

  /**
   * The four sweeps of a collection `Mark` marked: the same frees in the same order as `sweeplist`'s. The last of them
   * may be left for later (`SweepsAfter`).
   */
  void Sweep(
    lua_State* const state
  )
  {
    using namespace sweep_boundaries;
    Collection& now = sNow;
    global_State* const g = state->l_G;
    sSweeping = true; // until the arrays are the lists again
    side_marks::Invalidate();
    ForgetWhatSerialCollectionsKeep(g); // the survivors' copy of a thread that was the sim's

    // A host's own free function sees every block, and the event log counts every call: both one by one.
    const bool together = g->freeFunc == &luaHelper_FreeFunction && !lua::GcEventLogEnabled();
    const SplitPlan plan{true, together};
    // Only for the heap of a sim that runs: its steps end the sweep.
    bool after = together && moho::lua_GcSweepAfter > 0 && sStepped.load(std::memory_order_relaxed) == g;
    const auto giveBack = [&](const std::size_t parts) {
      if (together) {
        JoinFreed(now, parts);
      } else {
        FreeParts(state, parts);
      }
    };
    const std::size_t written = std::min<std::size_t>(sWrittenCount.load(std::memory_order_relaxed), kMaxWritten);
    Counter writtenNext{written, 1024u, {}};
    std::size_t parts = SplitList(now, kListUserdata, g->rootudata, plan, kGoes, written, [&](Participant&) {
      writtenNext.Run([](const std::size_t index) {
        ClearBit(sWritten, IndexOf(sWrittenList[index]));
      });
    });
    now.Lap("split udata");
    giveBack(parts);
    // From here on the hooks report for the next collection.
    sWrittenCount.store(0u, std::memory_order_relaxed);
    Vector<Bits> weakWritten;
    Gather(weakWritten, &Participant::weakWritten);
    for (const Bits bits : weakWritten) {
      ObjectOf(bits)->h.gcFlags |= 1u;
      NoteWritten(ObjectOf(bits));
    }
    now.Lap("sweep udata");
    SweepStrings(state);
    now.Lap("sweep strings");

    // Freed threads close their upvalues, which puts them in front of rootgc: those go by sweeplist's rule.
    ListView& objects = sViews[kListObjects];
    objects.Plan(g, kListObjects, g->rootgc);
    GCObject* const classified = g->rootgc;
    objects.Repair(now.pool, g, kListObjects);
    now.Lap("read objects");
    if (g->lstate != nullptr && g->lstate != g->mainthread && kGoes(lua::PointerBits(g->lstate))) {
      g->lstate = g->mainthread;
    }
    parts = SplitList(now, kListThreads, g->rootgc1, plan, kGoes, 0u, [](Participant&) {});
    now.Lap("split threads");
    giveBack(parts);
    if (together) {
      FinishThreads(state, parts);
    }
    now.Lap("free threads");

    Vector<Bits> closed; // newest first
    GCObject* object = g->rootgc;
    while (object != classified) {
      GCObject* const next = object->gch.next;
      if (KeptBySweep(object)) {
        closed.push_back(lua::PointerBits(object));
      } else {
        freeobj(object, state);
      }
      object = next;
    }
    g->rootgc = classified;
    after = after && closed.empty(); // always: `CloseDropped` has closed those in use
    if (!after) {
      Counter dropNext{sSuspects[kListObjects].size(), 256u, {}};
      parts = SplitList(now, kListObjects, g->rootgc, plan, kGoes, sSuspects[kListObjects].size(), [&](Participant&) {
        DropListsOfDead(sSuspects[kListObjects], dropNext);
      });
      KeptList& kept = sKept[kListObjects];
      for (; !closed.empty(); closed.pop_back()) {
        const Bits bits = closed.back();
        LinkTo(bits, kept.Top());
        EntryOf(bits).place = static_cast<std::uint32_t>(kept.slots.size());
        kept.slots.push_back(bits);
        kept.asked = kept.slots.size();
        if (!Marked(bits)) {
          kept.byHeader.push_back(bits);
        }
        g->rootgc = ObjectOf(bits);
      }
      now.Lap("split objects");
      giveBack(parts);
      now.Lap("free");
    }

    HeapBoundaries* const boundaries = ClaimBoundaries(g);
    for (int list = 0; boundaries != nullptr && list < kListCount; ++list) {
      if (list != kListObjects || !after) {
        NoteSurvivors(*boundaries, list);
      }
    }
    for (const lua::gc_log::EKind kind : {lua::gc_log::kUserdata, lua::gc_log::kThreads}) {
      lua::gc_log::Current().made[kind].clear();
    }
    sweep_shadow::Forget(g);
    link_log::tLog.g = g; // from here on, this thread logs what is linked into rootgc
    link_log::tLog.objects.clear();
    sActive = false;
    for (Participant& p : sParticipants) {
      now.walked += std::exchange(p.walked, 0u);
    }
    const bool timed = now.last != 0;
    if (timed) {
      now.Lap("rest");
      LogTimes(now);
      now.last = 0;
    }
    if (!after) {
      sSweeping = false;
      sNeeds.Note(std::max({now.fresh, now.freed, now.walked}));
      sBackground.Start(true);
      return;
    }

    // At least the old objects stay that nothing asks.
    constexpr std::size_t kSmallest =
      std::min({kLuaX86Size<Table>, kLuaX86Size<UpVal>, kLuaX86Size<Proto>, kLuaX86LClosureHeader});
    const KeptList& kept = sKept[kListObjects];
    const std::size_t asked = kept.holes + kept.byHeader.size() + sSuspects[kListObjects].size();
    sAfter.g = g;
    sAfter.head = classified;
    std::size_t stay = kept.asked > asked ? kept.asked - asked : 0u;
    if (const std::size_t walked = now.full != nullptr ? now.walked : std::exchange(sWalked, 0u); kept.asked == 0u) {
      // Everything is asked, but each container with a mark stays: those walked, but for what lost its mark since, and
      // the userdata and coroutines among them, which are on the other lists or, as the main one, on none.
      const std::size_t others =
        now.undecided + sKept[kListUserdata].slots.size() + sKept[kListThreads].slots.size() + 1u;
      stay = walked > others ? walked - others : 0u;
    }
    sAfter.least = stay * kSmallest;
    sAfter.limited = false;
    sAfter.steps = 0;
    // With the check every other one ends here, so that the checks behind the sweep see what it left.
    const bool here = moho::lua_GcCheck && (sCollections.load() & 1) != 0;
    sAfter.timed = timed && !here; // else it is in this collection's time
    sAfter.expected = moho::lua_GcCheck ? std::make_unique<const SweepInStep>(classified) : nullptr;
    g->rootgc = nullptr;
    now.after = true;
    sSweepAfterThread.store(&tThisThread, std::memory_order_relaxed);
    lua::gSweepAfterOf.store(g, std::memory_order_release);
    if (!sBackground.StartSweep() || here) {
      FinishSweep(true);
    }
  }

  /**
   * `lua_GcMarkAtLoad`: gives `state`'s heap the marks and lists that a collection would leave, outside of any. Nothing
   * in it is cleared, set aside, closed or freed: what has no mark is left to the next collection, which brings these
   * marks up to date and then asks every object. False when it can't; the next two collections then are as without it.
   */
  bool MarkLoaded(
    lua_State* const state
  )
  {
    global_State* const g = state->l_G;
    if (!moho::IsSimThread() || lua::gSweepAfterOf.load(std::memory_order_acquire) != nullptr) {
      return false;
    }
    const GcWorkerPoolInfo pool = parallel_mark::GetActiveGcPool();
    if (!moho::lua_GcUpdate || !(pool.IsParallel() || moho::lua_GcUpdateAlone) || !HasRoom(g)) {
      return false;
    }
    const long long start = lua::GcTimer::Now();
    sBackground.TakeForCollection();
    Invalidate();
    if (!CanFollow(g)) {
      sBackground.Rest();
      return false;
    }
    Collection& now = sNow;
    now = Collection{};
    sFollows.store(true, std::memory_order_relaxed);
    LimitSegments();
    sHeap.store(g, std::memory_order_relaxed);
    sHeapBlocks = g->nblocks;
    sLast = g; // it counts as the first of two collections in a row
    sInARow = 1u;
    if (!CoverRange()) {
      NoteNoRoom(g);
      sBackground.RestWithoutHeap();
      return false;
    }
    Bind(now, state, pool);
    sHelped = pool.IsParallel();
    sSweeping = false;
    sMainBits = lua::PointerBits(g->mainthread);
    sEpoch = sweep_shadow::sRootListEpoch.load(std::memory_order_relaxed);
    try {
      const scfa::MayBeRefused without(scfa::RefusableRequest::ScriptCollector);
      Reset(now, "a load");
      MarkFromRoots(now);
      Gather(sWeak, &Participant::weak); // none is cleared yet: the next collection goes through all of them
      Gather(sRemoved, &Participant::removed);
      Gather(sFunctions, &Participant::functions);
      Gather(sModes, &Participant::modes);
      Gather(sStaticChildren, &Participant::staticChildren);
      for (Participant& p : sParticipants) {
        p.recent.clear();
        p.shrink.clear(); // every thread is read again by the next one
        now.walked += std::exchange(p.walked, 0u);
      }
      sweep_shadow::Forget(g);
      if (sweep_boundaries::HeapBoundaries* const boundaries = sweep_boundaries::ClaimBoundaries(g)) {
        for (int list = 0; list < sweep_boundaries::kListCount; ++list) {
          NoteSurvivors(*boundaries, list);
        }
      }
    } catch (const std::exception& error) {
      ++sFailures;
      scfa::Warnf("lua_GcMarkAtLoad: %s, the next collections mark everything", error.what());
      DropLog();
      if (dynamic_cast<const std::bad_alloc*>(&error) != nullptr) {
        NoteNoRoom(g);
        sBackground.RestWithoutHeap();
      } else {
        sBackground.Rest();
      }
      return false;
    }
    link_log::tLog.g = g; // from here on, this thread logs what is linked into rootgc
    link_log::tLog.objects.clear();
    sNoRoomFrom = 0;
    sAskAll = true;
    sWalked = now.walked;
    sValid.store(true, std::memory_order_release);
    sBackground.Start(true);
    scfa::Logf("lua_GcMarkAtLoad: %zu objects, %.1f ms", sWalked, lua::GcTimer::TicksToMs(lua::GcTimer::Now() - start));
    return true;
  }

  /**
   * lua_GcCheck: the arrays are the lists, object for object, and the counts are what the lists of what is marked add
   * up to. Data given up since the sweep may be half changed (a tidying without room): nobody reads them again.
   */
  void CheckArrays(
    const global_State* const g
  )
  {
    bool searched = sBackground.Take();
    if (!searched && (sCollections.load() & 1) != 0) {
      sBetween.RunAll();
      searched = true;
    } else if (!searched) {
      sBetween.GiveUp(); // both ways are compared
    }
    const bool valid = sValid.load(std::memory_order_acquire);
    const long number = valid ? ++sChecked : ++sUnchecked;
    if (!valid || number % 50 == 1) {
      scfa::Logf(
        "[GCCHECK-U] collection %ld: kept data %s, %ld compared and %ld given up so far",
        sCollections.load(),
        valid ? "compared" : "given up",
        sChecked.load(),
        sUnchecked.load()
      );
    }
    if (!valid) {
      sBackground.Rest();
      return;
    }
    GCObject* const heads[] = {g->rootudata, g->rootgc1, g->rootgc};
    for (int list = 0; list < sweep_boundaries::kListCount; ++list) {
      const Vector<Bits>& slots = sKept[list].slots;
      std::size_t place = slots.size();
      std::size_t objects = 0;
      bool same = true;
      for (GCObject* object = heads[list]; object != nullptr; object = object->gch.next, ++objects) {
        do {
          same = same && place != 0u;
          place -= place != 0u ? 1u : 0u;
        } while (same && slots[place] == 0u);
        same = same && slots[place] == lua::PointerBits(object) && EntryOf(slots[place]).place == place;
      }
      if (!same || objects + sKept[list].holes != slots.size()) {
        scfa::Warnf(
          "[GCCHECK] lua_GcUpdate: list %d holds %zu objects, the array %zu and %zu holes, %s",
          list,
          objects,
          slots.size(),
          sKept[list].holes,
          same ? "same prefix" : "different"
        );
      }
    }

    // What no store reported: the lists of functions, prototypes and upvalues against the objects, and what the
    // LuaObjects name against `sByObject` and `sTwice`.
    std::size_t unreported = 0;
    for (GCObject* object = g->rootgc; object != nullptr; object = object->gch.next) {
      const Bits bits = lua::PointerBits(object);
      if (object->gch.tt != LUA_TTABLE && Marked(bits) && !WasWritten(bits)) {
        unreported += SameEdges(object, EntryOf(bits).list, [](Bits) {}) ? 0u : 1u;
      }
    }
    std::unordered_map<Bits, std::uint32_t> named;
    if (LuaState* const root = RootStateOf(g); root != nullptr) {
      const LuaObject* const tail = reinterpret_cast<const LuaObject*>(&root->m_tailObject);
      for (const LuaObject* node = sMarker; node != tail; node = node->m_next) { // the older ones: finalizers made new
        if (const Bits edge = EdgeOf(node->m_object); edge != 0u) {
          ++named[edge & kAddress];
        }
      }
      for (const Bits edge : sGone) {
        ++named[edge & kAddress];
      }
    }
    std::size_t misnamed = 0;
    for (const auto& [object, times] : named) {
      const auto more = sTwice.find(object);
      misnamed +=
        TestBit(sByObject, IndexOf(object)) && times == 1u + (more != sTwice.end() ? more->second : 0u) ? 0u : 1u;
    }
    std::size_t byObject = 0;
    for (std::size_t word = 0; word < sWordsUsed; ++word) {
      byObject += static_cast<std::size_t>(std::popcount(sByObject[word]));
    }
    if (unreported != 0u || misnamed != 0u || byObject != named.size()) {
      scfa::Warnf(
        "[GCCHECK] lua_GcUpdate: %zu functions, prototypes or upvalues changed unreported; LuaObjects name %zu "
        "objects, "
        "%zu noted, %zu another number of times",
        unreported,
        named.size(),
        byObject,
        misnamed
      );
    }

    Vector<std::uint32_t> counts(sWordsUsed * 64u);
    std::size_t strangers = 0; // lists of what isn't marked
    for (std::uint32_t segment = 1; segment < sSegmentCount; ++segment) {
      const std::uint32_t* words = sSegments[segment]->words;
      for (const std::uint32_t* const stop = words + sSegments[segment]->used; words < stop;) {
        const Bits owner = words[0] & kAddress;
        const std::uint32_t* const list = words + kListHeader;
        words = list + words[1];
        if (owner == 0u) {
          continue;
        }
        strangers += owner == sMainBits || Marked(owner) ? 0u : 1u;
        for (const std::uint32_t* edge = list; edge < words; ++edge) {
          ++counts[IndexOf(*edge)];
        }
      }
    }
    std::size_t wrong = 0;
    std::size_t orphans = 0;
    std::size_t firstWrong = 0;
    for (std::size_t index = 0; index < counts.size(); ++index) {
      const Entry* const chunk = sEntries[index >> kChunkShift];
      const Entry entry = chunk != nullptr ? chunk[index & (kChunkEntries - 1u)] : Entry{};
      if (entry.count != counts[index]) {
        firstWrong = wrong++ == 0u ? index : firstWrong;
      }
      const bool marked = TestBit(sMarks, index);
      // The search takes containers of K alone. What a dropped coroutine's function named may have none there: then it
      // loses its mark at the next collection's start, and gets it back.
      const bool parentless = entry.parent == kParentNone ||
        (entry.parent == kParentUnknown &&
         (!marked || (searched && !std::ranges::contains(sKeptOfDropped, index, IndexOf))));
      orphans += marked == parentless ? 1u : 0u;
    }
    if (wrong != 0u || orphans != 0u || strangers != 0u) {
      scfa::Warnf(
        "[GCCHECK] lua_GcUpdate: %zu counts differ from the lists (first: %u, the lists have %u), %zu objects' parents "
        "don't fit their marks, %zu lists belong to nothing marked",
        wrong,
        wrong != 0u ? sEntries[firstWrong >> kChunkShift][firstWrong & (kChunkEntries - 1u)].count : 0u,
        wrong != 0u ? counts[firstWrong] : 0u,
        orphans,
        strangers
      );
    }
    sBackground.Rest();
  }
#else
  constexpr bool sActive = false;
  inline void NoteWritten(
    const void*
  ) noexcept
  {}
  inline void NoteUserdataWritten(
    const global_State*,
    const GCObject*
  ) noexcept
  {}
  inline void NoteObjectGone(
    const LuaObject&
  ) noexcept
  {}
  [[nodiscard]] inline bool NoteNewLength(
    const Table*,
    const TObject&
  ) noexcept
  {
    return false;
  }
  inline void Invalidate() noexcept {}
  inline void ObjectsGoUnseen(
    const global_State*
  ) noexcept
  {}
  inline void Forget(
    const global_State*
  ) noexcept
  {}
  [[nodiscard]] inline bool KeptBySweep(
    const GCObject*
  ) noexcept
  {
    return false;
  }
  [[nodiscard]] inline bool Mark(
    lua_State*,
    std::size_t&
  ) noexcept
  {
    return false;
  }
  inline void AfterShipped() noexcept {}
  [[nodiscard]] inline bool SweepsAfter(
    const global_State*
  ) noexcept
  {
    return false;
  }
  inline void LimitAfter(
    const global_State*,
    std::size_t
  ) noexcept
  {}
  inline void FinishSweep(
    bool
  ) noexcept
  {}
  [[nodiscard]] inline bool MarkLoaded(
    lua_State* const
  ) noexcept
  {
    return false;
  }

  inline void StepEnded(
    const global_State*
  ) noexcept
  {}
  inline void Sweep(
    lua_State*
  ) noexcept
  {}
  inline void AskAhead(
    const global_State*,
    std::size_t
  ) noexcept
  {}
  [[nodiscard]] inline bool FinalizeSets(
    lua_State*
  )
  {
    return false;
  }
  inline void CheckArrays(
    const global_State*
  ) noexcept
  {}
#endif
} // namespace gc_update

std::atomic<const global_State*> lua::gSweepAfterOf{nullptr};

void lua::FinishTheSweepAfter() noexcept
{
  gc_update::FinishSweep(false); // anywhere in a step
}

void lua::SimStepEnded(
  const LuaPlus::LuaState* const state
) noexcept
{
  if (state != nullptr && state->m_state != nullptr) {
    gc_update::StepEnded(state->m_state->l_G);
  }
}

bool lua::MarkLoadedHeap(
  const LuaPlus::LuaState* const state
)
{
  return moho::lua_GcMarkAtLoad && state != nullptr && state->m_state != nullptr &&
    gc_update::MarkLoaded(state->m_state);
}

[[gnu::noinline]] void lua::object_links::UnlinkSigned(
  LuaObject& object
) noexcept
{
  gc_update::NoteObjectGone(object);
  *BackLink(object) = object.m_next;
  object.m_next->m_prev = object.m_prev; // with the sign
}

moho::SLuaGcUpdateStats moho::LuaGcUpdateGetStats() noexcept
{
#if INTPTR_MAX != INT32_MAX // lua_GcUpdate
  return {
    gc_update::sCollections.load(),
    gc_update::sFullMarks.load(),
    gc_update::sFailures.load(),
    gc_update::sSpreads.load(),
    gc_update::sRereads.load(),
    gc_update::sChecked.load(),
    gc_update::sUnchecked.load(),
    gc_update::sMemory.load(),
    gc_update::ScratchBytes(),
    gc_update::sGatherReady.load() * gc_update::kGatherBlock,
    static_cast<long>(gc_update::sGiveBacks.load()),
    gc_update::sByKeys.load(),
    gc_update::sAlone.load(),
    gc_update::sLost.load()
  };
#else
  return {};
#endif
}
} // extern "C++"

// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Part of LuaObject.cpp, included there: LuaPlus references and object pools.

/**
 * Runs `seed` (root marking) and `propagatemarks` serially into the reference, then puts
 * every mark byte back, so the parallel path starts from the same heap.
 */
template <class Seed>
void TakeReference(
  global_State* const g,
  const int pass,
  Seed&& seed
)
{
  MarkReference& ref = sReference;
  ref.collection = sCollection.load(std::memory_order_relaxed);
  ref.pass = pass;
  CollectObjects(g, ref.objects);
  ReadMarks(ref.objects, ref.before);
  GCState st{};
  NamedUpvalues named;
  st.named = &named;
  seed(st);
  propagatemarks(&st);
  ReadMarks(ref.objects, ref.serial);
  ListToVector(st.wk, ref.weak[0]);
  ListToVector(st.wv, ref.weak[1]);
  ListToVector(st.wkv, ref.weak[2]);
  WriteMarks(ref.objects, ref.before);
}

void CompareWeak(
  const char* const name,
  const std::vector<GCObject*>& serial,
  std::vector<Table*> parallel
)
{
  std::sort(parallel.begin(), parallel.end());
  std::vector<GCObject*> par(parallel.size());
  for (std::size_t index = 0; index < parallel.size(); ++index) {
    par[index] = valtogco(parallel[index]);
  }
  if (par != serial && Report()) {
    scfa::Warnf(
      "[GCVERIFY] collection %ld pass %d weak list %s: serial %zu tables, parallel %zu",
      sReference.collection,
      sReference.pass,
      name,
      serial.size(),
      par.size()
    );
  }
}

/**
 * Compares the parallel propagation's marks (and weak sets) with the reference.
 */
void CompareReference(
  const std::vector<Table*>* const weakSets,
  const std::size_t weakBase[3]
)
{
  MarkReference& ref = sReference;
  std::vector<lu_byte> now;
  ReadMarks(ref.objects, now);
  std::size_t differing = 0;
  for (std::size_t index = 0; index < now.size(); ++index) {
    if (now[index] == ref.serial[index]) {
      continue;
    }
    ++differing;
    if (differing <= 20u && Report()) {
      const GCObject* const object = ref.objects[index];
      scfa::Warnf(
        "[GCVERIFY] collection %ld pass %d: %s %p before=%02X serial=%02X parallel=%02X",
        ref.collection,
        ref.pass,
        TypeName(object->gch.tt),
        static_cast<const void*>(object),
        ref.before[index],
        ref.serial[index],
        now[index]
      );
    }
  }
  if (differing != 0u && Report()) {
    scfa::Warnf("[GCVERIFY] collection %ld pass %d: %zu mark bytes differ", ref.collection, ref.pass, differing);
  }
  const char* const names[3] = {"wk", "wv", "wkv"};
  for (int kind = 0; kind < 3; ++kind) {
    const std::size_t base = std::min(weakBase[kind], weakSets[kind].size());
    std::vector<Table*> added(weakSets[kind].begin() + static_cast<std::ptrdiff_t>(base), weakSets[kind].end());
    CompareWeak(names[kind], ref.weak[kind], std::move(added));
  }
}

/**
 * After the whole mark: no marked weak table may still hold an unmarked collectable.
 */
void CheckWeakInvariant(
  global_State* const g
)
{
  constexpr int kLuaTagMethodMode = 2;
  std::size_t bad = 0;
  for (GCObject* object = g->rootgc; object != nullptr; object = object->gch.next) {
    if (object->gch.tt != LUA_TTABLE || (object->gch.marked & 1u) == 0u) {
      continue;
    }
    Table* const h = &object->h;
    const TObject* const mode = luaH_getstr(h->metatable, g->tmname[kLuaTagMethodMode]);
    if (mode->tt != LUA_TSTRING) {
      continue;
    }
    const char* const modeText = static_cast<TString*>(mode->value.p)->str;
    const bool weakkey = std::strchr(modeText, 'k') != nullptr;
    const bool weakvalue = std::strchr(modeText, 'v') != nullptr;
    const auto dead = [](const TObject& slot) {
      return slot.tt >= LUA_TSTRING && slot.value.p != nullptr &&
        (static_cast<GCObject*>(slot.value.p)->gch.marked & 1u) == 0u;
    };
    if (weakvalue) {
      for (int index = 0; index < h->sizearray; ++index) {
        if (dead(h->array[index])) {
          ++bad;
          if (Report()) {
            scfa::Warnf(
              "[GCVERIFY] collection %ld: weak table %p array[%d] holds unmarked %s %p (marked=%02X)",
              sCollection.load(),
              static_cast<void*>(h),
              index,
              TypeName(h->array[index].tt),
              static_cast<void*>(h->array[index].value.p),
              static_cast<GCObject*>(h->array[index].value.p)->gch.marked
            );
          }
        }
      }
    }
    for (int index = 0; index < (1 << h->lsizenode); ++index) {
      const Node& node = h->node[index];
      if (node.i_val.tt == LUA_TNIL) {
        continue;
      }
      const TObject nodeKey = node.Key();
      if ((weakkey && dead(nodeKey)) || (weakvalue && dead(node.i_val))) {
        ++bad;
        if (Report()) {
          scfa::Warnf(
            "[GCVERIFY] collection %ld: weak table %p (mode %s, marked=%02X) node %d key %s %p (marked=%02X) value %s",
            sCollection.load(),
            static_cast<void*>(h),
            modeText,
            h->marked,
            index,
            TypeName(nodeKey.tt),
            static_cast<void*>(nodeKey.value.p),
            nodeKey.tt >= LUA_TSTRING ? static_cast<GCObject*>(nodeKey.value.p)->gch.marked : 0,
            TypeName(node.i_val.tt)
          );
        }
      }
    }
  }
  if (bad != 0u && Report()) {
    scfa::Warnf(
      "[GCVERIFY] collection %ld: %zu weak entries left pointing at unmarked objects", sCollection.load(), bad
    );
  }
}

/**
 * Live closures holding an open upvalue into the stack of a thread this collection frees.
 */
void CheckDeadThreadUpvalues(
  global_State* const g
)
{
  std::vector<std::pair<const TObject*, const TObject*>> deadStacks;
  for (GCObject* object = g->rootgc1; object != nullptr; object = object->gch.next) {
    if (object->gch.tt == LUA_TTHREAD && object->gch.marked == 0u && object->th.openupval != nullptr) {
      deadStacks.emplace_back(object->th.stack, object->th.stack + object->th.stacksize);
    }
  }
  if (deadStacks.empty()) {
    return;
  }
  std::size_t hits = 0;
  for (GCObject* object = g->rootgc; object != nullptr; object = object->gch.next) {
    if (object->gch.tt != LUA_TFUNCTION || (object->gch.marked & 1u) == 0u) {
      continue;
    }
    LClosure& closure = object->cl.l;
    for (int index = 0; index < closure.nupvalues; ++index) {
      const UpVal* const upvalue = closure.upvals[index];
      if (upvalue == nullptr || upvalue->v == &upvalue->value) {
        continue;
      }
      for (const auto& [begin, end] : deadStacks) {
        if (upvalue->v >= begin && upvalue->v < end) {
          ++hits;
          break;
        }
      }
    }
  }
  if (hits != 0u && Report()) {
    scfa::Warnf(
      "[GCVERIFY] collection %ld: %zu live closure upvalues point into %zu dead thread stacks",
      sCollection.load(),
      hits,
      deadStacks.size()
    );
  }
}

/**
 * The root state's LuaObject list: every back-link must point at its node.
 */
void CheckLuaObjectList(
  global_State* const g
)
{
  auto* const rootState = static_cast<LuaState*>(g->mainthread->stateUserData);
  if (rootState == nullptr || rootState != rootState->m_rootState) {
    return;
  }
  LuaObject* const tail = reinterpret_cast<LuaObject*>(&rootState->m_tailObject);
  LuaObject** expectedPrev = &rootState->m_headObject.m_next;
  std::size_t count = 0;
  for (LuaObject* node = rootState->m_headObject.m_next; node != tail; node = node->m_next) {
    if (node == nullptr) {
      if (Report()) {
        scfa::Warnf(
          "[GCVERIFY] collection %ld: LuaObject list ends in null after %zu nodes", sCollection.load(), count
        );
      }
      return;
    }
    if (lua::object_links::BackLink(*node) != expectedPrev) {
      if (Report()) {
        scfa::Warnf(
          "[GCVERIFY] collection %ld: LuaObject %p at %zu has a bad back-link",
          sCollection.load(),
          static_cast<void*>(node),
          count
        );
      }
      return;
    }
    expectedPrev = &node->m_next;
    ++count;
  }
}
} // namespace gc_verify
} // namespace

namespace
{
  /**
   * Added in our engine implementation (`lua_ParallelMark`): the propagation half of a
   * stop-the-world mark, run on the sim worker pool while the sim thread waits.
   *
   * The set of objects marked is reachability, which does not depend on traversal order, so the
   * workers reach exactly the objects `propagatemarks` would. What has to come out the same:
   * - Mark bits: an object is claimed by a compare-and-swap of its mark byte that mirrors the
   *   serial test `(marked & 0x11) == 0`, so each gray object is traversed exactly once, and the
   *   bits a traversal leaves are the serial ones.
   * - Weak tables: each worker links the weak tables it traverses onto its own lists, which are
   *   then appended to the collector's. Their order is never observed (clearing works table by
   *   table, and only marks the strings it finds).
   * - Threads: `traversestack` clears and may shrink a stack (an allocation) and the LuaPlus GC
   *   hook walks the root state's objects, so threads are handed back and traversed on the sim
   *   thread, serially, between parallel rounds.
   * - Metatable mode lookups record a missing `__mode` in the metatable's `flags` cache, as
   *   `luaT_gettm` does; that bit is set atomically here.
   * Nothing on a worker allocates, calls Lua, or touches the allocation counters, so memory
   * accounting and the collection trigger points are unchanged.
   */
  namespace parallel_mark
  {
    constexpr lu_byte kMarkedBit = 0x01u;
    constexpr lu_byte kReachableMask = 0x11u;
    constexpr int kLuaTagMethodMode = 2;

    [[nodiscard]] lu_byte LoadMark(
      lu_byte& marked
    ) noexcept
    {
      return std::atomic_ref<lu_byte>(marked).load(std::memory_order_relaxed);
    }

    /**
     * `if ((marked & 0x11) == 0) marked |= 1;` as one atomic step: true for the one caller that marked it.
     */
    [[nodiscard]] bool Claim(
      lu_byte& marked
    ) noexcept
    {
      std::atomic_ref<lu_byte> ref(marked);
      lu_byte value = ref.load(std::memory_order_relaxed);
      while ((value & kReachableMask) == 0u) {
        if (ref.compare_exchange_weak(value, static_cast<lu_byte>(value | kMarkedBit), std::memory_order_relaxed)) {
          return true;
        }
      }
      return false;
    }

    void SetBits(
      lu_byte& marked,
      const lu_byte bits
    ) noexcept
    {
      (void)std::atomic_ref<lu_byte>(marked).fetch_or(bits, std::memory_order_relaxed);
    }

    struct WorkerLists
    {
      std::vector<GCObject*> gray;     // claimed, not yet traversed
      std::vector<lua_State*> threads; // threads whose stacks were marked; finished later on the sim thread
      std::vector<UpVal*> named;       // open upvalues of its functions, see NamedUpvalues
      GCObject* wk = nullptr;
      GCObject* wv = nullptr;
      GCObject* wkv = nullptr;
      GCObject* wkTail = nullptr; // the first table linked onto each list, which stays its last
      GCObject* wvTail = nullptr;
      GCObject* wkvTail = nullptr;
      std::vector<Table*> weakTables[3]; // the same tables by list (EWeakList), for the clear
      std::vector<Node*> removedKeys;    // see ForgetDeadRemovedKeys
      // SCFA_LUAGC_TIMING only (Round::timing): this participant's share of the round.
      long long busyTicks = 0; // traversing (and the root walk)
      long long idleTicks = 0; // waiting for shared work
      long long rootTicks = 0; // the LuaPlus root walk
      long long lockTicks = 0; // taking and giving shared work under the lock
      std::size_t traversed = 0;
      std::size_t takes = 0;
      std::size_t gives = 0;
    };

    enum EWeakList : int
    {
      kWeakKeys = 0,   // wk
      kWeakValues = 1, // wv
      kWeakBoth = 2    // wkv
    };

    /**
     * The weak tables of one collection, by list, gathered from the participants. Owned by the
     * collection (`mark`), never shared: every Lua VM collects on its own thread (the user VM on
     * the main thread while the sim VM marks on the sim workers), so a process-wide set would be
     * emptied or appended to by another VM's collection mid-mark, and the weak tables it lost
     * would keep entries for objects the sweep then frees.
     */
    struct WeakSets
    {
      std::vector<Table*> tables[3];
      std::vector<Node*> removedKeys; // see ForgetDeadRemovedKeys
    };

    /**
     * Work shared between the participants: donated gray objects, and how many hold work.
     */
    struct SharedWork
    {
      std::mutex mutex;
      std::vector<GCObject*> pool;
      std::atomic<std::size_t> poolSize{0};
      int busy = 0;
    };

    struct Round
    {
      global_State* g = nullptr;
      std::vector<WorkerLists> workers;
      SharedWork shared;
      LuaState* rootObjects = nullptr; // first round: the LuaPlus objects of this LuaState are roots too
      bool timing = false;             // SCFA_LUAGC_TIMING: participants count their busy and idle time
#if defined(SCFA_WORKER_ORDER_CHECK)
      bool inTurn = false; // sim_WorkerOrderCheck: the participants run one after another, on one thread
#endif
    };

#if defined(SCFA_WORKER_ORDER_CHECK)
    /**
     * `sim_WorkerOrderCheck`: participants that run in turn cannot wait for one that comes later, so nobody counts as
     * holding work before the first starts. Out of line and `noexcept`: the stored profile knows the caller's shape.
     */
    [[gnu::noinline]] void NoteTurns(
      Round& round,
      const EGcPoolKind kind
    ) noexcept
    {
      round.inTurn = kind != EGcPoolKind::User && moho::sim_WorkerOrderCheck > 0;
      if (round.inTurn) {
        round.shared.busy = 0;
      }
    }

    /**
     * The participant that walks the LuaPlus objects starts: in turn it counts itself as holding work only now.
     */
    [[gnu::noinline]] void CountRootWalkerIn(
      Round& round
    ) noexcept
    {
      if (round.inTurn) {
        const std::lock_guard lock(round.shared.mutex);
        ++round.shared.busy;
      }
    }
#endif

    /**
     * After a successful claim: queue the object for traversal (reallymarkobject's switch).
     */
    void QueueClaimed(
      WorkerLists& lists,
      GCObject* object
    )
    {
      for (;;) {
        switch (object->gch.tt) {
        case LUA_TTABLE:
        case LUA_CFUNCTION:
        case LUA_TFUNCTION:
        case LUA_TPROTO:
          lists.gray.push_back(object);
          return;
        case LUA_TTHREAD:
          lists.gray.push_back(object); // its stack is marked like any gray object
          return;
        case LUA_TUSERDATA: {
          // A userdata has nothing to traverse but its metatable, marked in place.
          auto* const metatable = valtogco(object->u.metatable);
          if (metatable == nullptr || !Claim(metatable->gch.marked)) {
            return;
          }
          object = metatable;
          continue;
        }
        default:
          return;
        }
      }
    }

    void MarkObject(
      WorkerLists& lists,
      GCObject* const object
    )
    {
      if (object != nullptr && (LoadMark(object->gch.marked) & kReachableMask) == 0u && Claim(object->gch.marked)) {
        QueueClaimed(lists, object);
      }
    }

    void MarkValue(
      WorkerLists& lists,
      const TObject& slot
    )
    {
      if (slot.tt >= LUA_TSTRING) {
        MarkObject(lists, static_cast<GCObject*>(slot.value.p));
      }
    }

    /**
     * `traversetable`.
     */
    void TraverseTable(
      Round& round,
      WorkerLists& lists,
      Table* const h
    )
    {
      Table* const metatable = h->metatable;
      MarkObject(lists, valtogco(metatable));

      bool weakkey = false;
      bool weakvalue = false;
      const auto flags = std::atomic_ref<int8_t>(metatable->flags).load(std::memory_order_relaxed);
      if ((flags & (1 << kLuaTagMethodMode)) == 0 && sKeepWeakTablesOf.load(std::memory_order_relaxed) != round.g) {
        const TObject* const mode = luaH_getstr(metatable, round.g->tmname[kLuaTagMethodMode]);
        if (mode->tt == LUA_TNIL) {
          // luaT_gettm's miss: cache the absence in the metatable.
          (void)std::atomic_ref<int8_t>(metatable->flags)
            .fetch_or(static_cast<int8_t>(1 << kLuaTagMethodMode), std::memory_order_relaxed);
        } else if (mode->tt == LUA_TSTRING) {
          const char* const modeText = static_cast<TString*>(mode->value.p)->str;
          weakkey = std::strchr(modeText, 'k') != nullptr;
          weakvalue = std::strchr(modeText, 'v') != nullptr;
        }
      }

      if (weakkey || weakvalue) {
        std::atomic_ref<lu_byte> marked(h->marked);
        (void)marked.fetch_and(static_cast<lu_byte>(~0x6u), std::memory_order_relaxed);
        (void)marked.fetch_or(
          static_cast<lu_byte>((weakkey ? 0x2u : 0u) | (weakvalue ? 0x4u : 0u)), std::memory_order_relaxed
        );
        const EWeakList kind = weakkey ? (weakvalue ? kWeakBoth : kWeakKeys) : kWeakValues;
        GCObject** const weaklist = kind == kWeakBoth ? &lists.wkv : (kind == kWeakKeys ? &lists.wk : &lists.wv);
        GCObject** const weaktail =
          kind == kWeakBoth ? &lists.wkvTail : (kind == kWeakKeys ? &lists.wkTail : &lists.wvTail);
        if (*weaklist == nullptr) {
          *weaktail = valtogco(h);
        }
        h->gclist = *weaklist;
        *weaklist = valtogco(h);
        lists.weakTables[kind].push_back(h);
      }

      if (!weakvalue) {
        for (int index = h->sizearray; index != 0; --index) {
          MarkValue(lists, h->array[index - 1]);
        }
      }

      for (int index = 1 << h->lsizenode; index != 0; --index) {
        const Node& node = h->node[index - 1];
        if (node.i_val.tt != LUA_TNIL) {
          if (!weakkey) {
            MarkValue(lists, node.Key());
          }
          if (!weakvalue) {
            MarkValue(lists, node.i_val);
          }
        } else if (node.KeyTag() >= LUA_TSTRING) {
          lists.removedKeys.push_back(const_cast<Node*>(&node));
        }
      }
    }

    /**
     * `traverseproto`.
     */
    void TraverseProto(
      WorkerLists& lists,
      Proto* const f
    )
    {
      SetBits(f->source->marked, kMarkedBit);
      for (int index = 0; index < f->sizek; ++index) {
        const TObject& constant = f->k[index];
        if (constant.tt == LUA_TSTRING) {
          SetBits(static_cast<TString*>(constant.value.p)->marked, kMarkedBit);
        }
      }
      for (int index = 0; index < f->sizeupvalues; ++index) {
        SetBits(f->upvalues[index]->marked, kMarkedBit);
      }
      for (int index = 0; index < f->sizep; ++index) {
        MarkObject(lists, valtogco(f->p[index]));
      }
      for (int index = 0; index < f->sizelocvars; ++index) {
        TString* const varname = f->locvars[index].varname;
        // traverseproto skips the same malformed names (and reports them).
        const auto nameBits = reinterpret_cast<std::uintptr_t>(varname);
        if (nameBits < 0x00100000u || (nameBits & 3u) != 0u) {
          continue;
        }
        SetBits(varname->marked, kMarkedBit);
      }
    }

    /**
     * `traverselclosure`.
     */
    void TraverseLuaClosure(
      WorkerLists& lists,
      LClosure* const cl
    )
    {
      MarkValue(lists, cl->g);
      MarkObject(lists, valtogco(cl->p));
      for (int index = 0; index < cl->nupvalues; ++index) {
        UpVal* const upvalue = cl->upvals[index];
        if (upvalue == nullptr) {
          continue;
        }
        std::atomic_ref<lu_byte> marked(upvalue->marked);
        lu_byte expected = 0u;
        if (
          marked.load(std::memory_order_relaxed) == 0u &&
          marked.compare_exchange_strong(expected, static_cast<lu_byte>(1u), std::memory_order_relaxed)
        ) {
          MarkValue(lists, upvalue->value);
        } else if (
          NamedUpvalues::IsOpen(upvalue) && (marked.load(std::memory_order_relaxed) & NamedUpvalues::kNamed) == 0u &&
          (marked.fetch_or(NamedUpvalues::kNamed, std::memory_order_relaxed) & NamedUpvalues::kNamed) == 0u
        ) {
          lists.named.push_back(upvalue);
        }
      }
    }

    /**
     * `traversestack`'s marking half: the thread's globals and its live stack slots.
     */
    void MarkThreadStack(
      WorkerLists& lists,
      lua_State* const thread
    )
    {
      MarkValue(lists, thread->_gt);
      for (const TObject* slot = thread->stack; slot < thread->top; ++slot) {
        MarkValue(lists, *slot);
      }
    }

    /**
     * `traversestack`'s middle: the unused tail of the stack, up to the highest frame top, is cleared to nil.
     */
    [[nodiscard]] TObject* ClearThreadStackTail(
      lua_State* const thread
    )
    {
      TObject* lim = thread->top;
      for (const CallInfo* ci = thread->base_ci; ci <= thread->ci; ++ci) {
        if (lim < ci->top) {
          lim = ci->top;
        }
      }
      for (TObject* slot = thread->top; slot <= lim; ++slot) {
        slot->tt = LUA_TNIL;
        slot->value.p = nullptr;
      }
      return lim;
    }

    /**
     * Whether `ShrinkThreadStacksIfSparse` would reallocate a marked thread's call infos or stack (the same tests),
     * which only the sim thread may do. Always inlined, or Traverse loses its counts in the profile.
     */
    [[nodiscard, gnu::always_inline]] inline bool ThreadNeedsSimThread(
      lua_State* const thread,
      const TObject* const lim
    )
    {
      const unsigned callInfoCapacity = thread->size_ci;
      if (
        4 * (thread->ci - thread->base_ci) < static_cast<std::ptrdiff_t>(callInfoCapacity) && callInfoCapacity > 0x10u
      ) {
        return true;
      }
      if (4 * (lim - thread->stack) < thread->stacksize && thread->stacksize > 90) {
        return true;
      }
      const auto hook = thread->l_G->userGCFunction;
      if (hook == nullptr) {
        return false;
      }
      if (hook != &LuaPlusGCFunction) {
        return true;
      }
      const auto* const state = static_cast<const LuaState*>(thread->stateUserData);
      return state != nullptr && state == state->m_rootState;
    }

    /**
     * `traversestack`'s last step, on the sim thread once marking is done: an oversized stack is shrunk, which
     * reallocates it, so no worker may be reading it. (The tail clear is repeated; it writes nil over nil.)
     */
    void FinishThreadStack(
      lua_State* const thread
    )
    {
      ShrinkThreadStacksIfSparse(ClearThreadStackTail(thread), thread);
    }

    /**
     * The LuaPlus GC hook's walk (`LuaPlusGCFunction`): every LuaObject of the root LuaState is a root.
     */
    void MarkRootObjects(
      Round& round,
      WorkerLists& lists,
      LuaState* const rootState
    )
    {
      constexpr std::size_t kShareAbove = 64u;
      SharedWork& shared = round.shared;
      // lua_GcRootPrefetch: the same walk, with the objects held a few nodes ahead asked for (the mark is claimed
      // in the object's header here, strings included).
      side_marks::root_prefetch::Walk(rootState, [&lists, &shared](LuaObject* const node) {
        MarkValue(lists, node->m_object);
        if (lists.gray.size() > kShareAbove && shared.poolSize.load(std::memory_order_relaxed) == 0u) {
          const std::lock_guard lock(shared.mutex);
          const std::size_t give = lists.gray.size() / 2u;
          shared.pool.insert(shared.pool.end(), lists.gray.end() - static_cast<std::ptrdiff_t>(give), lists.gray.end());
          lists.gray.resize(lists.gray.size() - give);
          shared.poolSize.store(shared.pool.size(), std::memory_order_relaxed);
        }
      }, [](GCObject* const object, bool) {
        __builtin_prefetch(object, 1);
      });
    }

    void Traverse(
      Round& round,
      WorkerLists& lists,
      GCObject* const object
    )
    {
      switch (object->gch.tt) {
      case LUA_TTABLE:
        TraverseTable(round, lists, &object->h);
        break;
      case LUA_TTHREAD: {
        // Marking reads [stack, top) and the clear writes past top: one thread, one participant.
        lua_State* const thread = &object->th;
        MarkThreadStack(lists, thread);
        if (ThreadNeedsSimThread(thread, ClearThreadStackTail(thread))) {
          lists.threads.push_back(thread);
        }
        break;
      }
      case LUA_CFUNCTION:
        for (int index = 0; index < object->cl.c.nupvalues; ++index) {
          MarkValue(lists, object->cl.c.upvalue[index]);
        }
        break;
      case LUA_TFUNCTION:
        TraverseLuaClosure(lists, &object->cl.l);
        break;
      case LUA_TPROTO:
        TraverseProto(lists, &object->p);
        break;
      default:
        break;
      }
    }

    constexpr std::size_t kMaxMarkBatch = 32u;

    /**
     * `lua_GcMarkBatch`, at most kMaxMarkBatch (0 or 1: one object at a time).
     */
    [[nodiscard]] inline std::size_t MarkBatch() noexcept
    {
      const int setting = moho::lua_GcMarkBatch;
      return setting <= 1 ? 1u : std::min<std::size_t>(static_cast<std::size_t>(setting), kMaxMarkBatch);
    }

    /**
     * Asks for the first lines of what traversing `object` reads after its header.
     */
    inline void PrefetchSlots(
      GCObject* const object
    ) noexcept
    {
      if (object->gch.tt == LUA_TTABLE) {
        const Table& h = object->h;
        __builtin_prefetch(h.metatable);
        if (h.sizearray > 0) {
          __builtin_prefetch(h.array);
        }
        __builtin_prefetch(h.node + ((1 << h.lsizenode) - 1));
      } else if (object->gch.tt == LUA_TFUNCTION) {
        __builtin_prefetch(object->cl.l.p);
      }
    }

    /**
     * One participant: drain local work, share surplus, take shared work, until none is left
     * anywhere. `startsBusy`: this participant is already counted in `busy`.
     */
    void Participate(
      Round& round,
      WorkerLists& lists,
      const bool startsBusy = false
    )
    {
      constexpr std::size_t kShareAbove = 64u;
      SharedWork& shared = round.shared;
      bool holdingWork = startsBusy;
      const bool timing = round.timing; // SCFA_LUAGC_TIMING only
      long long mark = timing ? lua::GcTimer::Now() : 0;
      bool idle = false;
      // Charges the time since the last switch to busy or idle (timing only).
      const auto charge = [&](const bool nowIdle) {
        if (timing) {
          const long long now = lua::GcTimer::Now();
          (idle ? lists.idleTicks : lists.busyTicks) += now - mark;
          mark = now;
          idle = nowIdle;
        }
      };
      for (;;) {
        if (lists.gray.empty()) {
          const long long lockStart = timing ? lua::GcTimer::Now() : 0;
          std::unique_lock lock(shared.mutex);
          if (holdingWork) {
            holdingWork = false;
            --shared.busy;
          }
          if (!shared.pool.empty()) {
            const std::size_t take = std::max<std::size_t>(1u, shared.pool.size() / 2u);
            lists.gray.assign(shared.pool.end() - static_cast<std::ptrdiff_t>(take), shared.pool.end());
            shared.pool.resize(shared.pool.size() - take);
            shared.poolSize.store(shared.pool.size(), std::memory_order_relaxed);
            ++shared.busy;
            holdingWork = true;
            if (timing) {
              ++lists.takes;
              lists.lockTicks += lua::GcTimer::Now() - lockStart;
              charge(false);
            }
          } else if (shared.busy == 0) {
            lock.unlock();
            charge(false);
            return;
          } else {
            lock.unlock();
            if (timing && !idle) {
              charge(true);
            }
            std::this_thread::yield();
            continue;
          }
        }

        if (const std::size_t batch = MarkBatch(); batch > 1u && lists.gray.size() > 1u) {
          // lua_GcMarkBatch: up to `batch` objects off the top at once, their slot arrays asked for
          // together, then traversed (what they push goes on top and comes after the batch).
          std::array<GCObject*, kMaxMarkBatch> taken{};
          const std::size_t count = std::min(batch, lists.gray.size());
          for (std::size_t k = 0; k < count; ++k) {
            taken[k] = lists.gray.back();
            lists.gray.pop_back();
            PrefetchSlots(taken[k]);
          }
          for (std::size_t k = 0; k < count; ++k) {
            Traverse(round, lists, taken[k]);
          }
          if (timing) {
            lists.traversed += count;
          }
        } else {
          GCObject* const object = lists.gray.back();
          lists.gray.pop_back();
          Traverse(round, lists, object);
          if (timing) {
            ++lists.traversed;
          }
        }

        if (lists.gray.size() > kShareAbove && shared.poolSize.load(std::memory_order_relaxed) == 0u) {
          const long long lockStart = timing ? lua::GcTimer::Now() : 0;
          const std::lock_guard lock(shared.mutex);
          const std::size_t give = lists.gray.size() / 2u;
          shared.pool.insert(shared.pool.end(), lists.gray.end() - static_cast<std::ptrdiff_t>(give), lists.gray.end());
          lists.gray.resize(lists.gray.size() - give);
          shared.poolSize.store(shared.pool.size(), std::memory_order_relaxed);
          if (timing) {
            ++lists.gives;
            lists.lockTicks += lua::GcTimer::Now() - lockStart;
          }
        }
      }
    }

    /**
     * Puts the weak-table list `list` (linked through gclist, ending at `tail`) in front of `target`.
     */
    void PrependList(
      GCObject*& target,
      GCObject* const list,
      GCObject* const tail
    )
    {
      if (list == nullptr) {
        return;
      }
      tail->h.gclist = target;
      target = list;
    }

    /**
     * The gray object after `object` on a serial gray list.
     */
    [[nodiscard]] GCObject* NextGray(
      GCObject* const object
    ) noexcept
    {
      switch (object->gch.tt) {
      case LUA_TTABLE:
        return object->h.gclist;
      case LUA_CFUNCTION:
      case LUA_TFUNCTION:
        return object->cl.c.gclist;
      case LUA_TTHREAD:
        return object->th.gclist;
      case LUA_TPROTO:
        return object->p.gclist;
      default:
        return nullptr;
      }
    }

    [[nodiscard]] GcWorkerPoolInfo GetActiveGcPool() noexcept
    {
      if (moho::IsSimThread()) {
        if (
          !moho::IsSimWorkerThread() && moho::lua_ParallelMark && moho::CSimWorkerPool::ParallelEnabled() &&
          moho::CSimWorkerPool::Get().WorkerCount() > 0u
        ) {
          return SimGcPool();
        }
      } else {
        const auto& disp = moho::sUserGcDispatcher;
        if (
          disp.parallelFor != nullptr && disp.workerCount != nullptr && disp.enabledFlag != nullptr &&
          *disp.enabledFlag && disp.workerCount() > 0u
        ) {
          return {EGcPoolKind::User, disp.workerCount()};
        }
      }
      return {EGcPoolKind::None, 0u};
    }

    [[nodiscard]] bool Enabled() noexcept
    {
      return GetActiveGcPool().IsParallel();
    }
  } // namespace parallel_mark

  /**
   * `propagatemarks`, on the active worker pool when `parallel_mark` allows (see `parallel_mark`); serially otherwise.
   * The parallel path gathers the weak tables it traverses into `weakSets`.
   */
  void PropagateMarksForCollection(
    GCState* const st,
    const bool parallel,
    parallel_mark::WeakSets& weakSets,
    LuaState* rootObjects = nullptr
  )
  {
    using namespace parallel_mark;
    if (!parallel) {
      propagatemarks(st);
      return;
    }

    const GcWorkerPoolInfo pool = GetActiveGcPool();
    Round round;
    round.g = st->g;
    round.workers.resize(pool.workerCount + 1u);
    round.timing = lua::GcTimer::Current() != nullptr;

    while (st->tmark != nullptr || rootObjects != nullptr) {
      // The serial gray list (claimed objects linked through gclist) seeds the round.
      round.shared.pool.clear();
      for (GCObject* object = st->tmark; object != nullptr;) {
        GCObject* const next = NextGray(object);
        round.shared.pool.push_back(object);
        object = next;
      }
      st->tmark = nullptr;
      round.shared.poolSize.store(round.shared.pool.size(), std::memory_order_relaxed);
      // A participant walking the LuaPlus objects counts as holding work until it is done.
      round.shared.busy = rootObjects != nullptr ? 1 : 0;
#if defined(SCFA_WORKER_ORDER_CHECK)
      NoteTurns(round, pool.kind);
#endif
      round.rootObjects = rootObjects;
      rootObjects = nullptr;

      GcDetailLaps lap; // SCFA_LUAGC_TIMING only
      pool.ParallelFor(round.workers.size(), 1u, [&round](const std::size_t begin, const std::size_t end) {
        for (std::size_t index = begin; index < end; ++index) {
          if (index == 0u && round.rootObjects != nullptr) {
#if defined(SCFA_WORKER_ORDER_CHECK)
            CountRootWalkerIn(round);
#endif
            const long long rootStart = round.timing ? lua::GcTimer::Now() : 0;
            MarkRootObjects(round, round.workers[index], round.rootObjects);
            if (round.timing) {
              round.workers[index].rootTicks += lua::GcTimer::Now() - rootStart;
              round.workers[index].busyTicks += lua::GcTimer::Now() - rootStart;
            }
            Participate(round, round.workers[index], true);
          } else {
            Participate(round, round.workers[index]);
          }
        }
      });
      round.rootObjects = nullptr;
      lap("par");
      side_marks::root_prefetch::Report(); // SCFA_LUAGC_TIMING only
      if (round.timing) {                  // SCFA_LUAGC_TIMING: one line per participant of this round
        for (std::size_t index = 0; index < round.workers.size(); ++index) {
          WorkerLists& w = round.workers[index];
          scfa::Logf(
            "[LUAGC-W] p=%zu busy=%.3f idle=%.3f root=%.3f lock=%.3f traversed=%zu takes=%zu gives=%zu",
            index,
            lua::GcTimer::TicksToMs(w.busyTicks),
            lua::GcTimer::TicksToMs(w.idleTicks),
            lua::GcTimer::TicksToMs(w.rootTicks),
            lua::GcTimer::TicksToMs(w.lockTicks),
            w.traversed,
            w.takes,
            w.gives
          );
          w.busyTicks = w.idleTicks = w.rootTicks = w.lockTicks = 0;
          w.traversed = w.takes = w.gives = 0;
        }
      }

      // The rest of the traversal of the threads that need it, serially: stack shrink and the
      // GC hook. Whatever the hook reaches is gray on st and makes another round.
      for (WorkerLists& lists : round.workers) {
        PrependList(st->wk, lists.wk, lists.wkTail);
        PrependList(st->wv, lists.wv, lists.wvTail);
        PrependList(st->wkv, lists.wkv, lists.wkvTail);
        lists.wk = lists.wv = lists.wkv = nullptr;
        lists.wkTail = lists.wvTail = lists.wkvTail = nullptr;
        for (int kind = 0; kind < 3; ++kind) {
          std::vector<Table*>& gathered = weakSets.tables[kind];
          gathered.insert(gathered.end(), lists.weakTables[kind].begin(), lists.weakTables[kind].end());
          lists.weakTables[kind].clear();
        }
        weakSets.removedKeys.insert(weakSets.removedKeys.end(), lists.removedKeys.begin(), lists.removedKeys.end());
        lists.removedKeys.clear();
        st->named->noted.insert(st->named->noted.end(), lists.named.begin(), lists.named.end());
        lists.named.clear();
        for (lua_State* const thread : lists.threads) {
          FinishThreadStack(thread);
          if (thread->l_G->userGCFunction != nullptr) {
            st->L = thread;
            thread->l_G->userGCFunction(st);
          }
        }
        lists.threads.clear();
      }
      lap("threads");
    }
  }

  /**
   * Added in our engine implementation (`lua_ParallelMark`): `cleartablekeys` /
   * `cleartablevalues` over several weak table lists at once, one table per job on the sim worker
   * pool.
   *
   * Clearing a table writes only that table's own slots and reads other objects' mark bits,
   * which nothing changes during the clear except one thing: a string key or value is marked
   * (`marked |= 1`) so weak tables never drop strings. That bit is set atomically here, and since
   * the clear tests it only after setting it, which table sets it first does not matter. Every
   * table is on exactly one weak list, so the jobs never share a table.
   */
  namespace parallel_weak
  {
    enum EClear : unsigned
    {
      kKeys = 1u,
      kValues = 2u
    };

    struct WeakList
    {
      const std::vector<Table*>* tables; // as gathered by the parallel mark (parallel_mark::WeakSets)
      unsigned clear;                    // EClear bits; with both, keys are cleared first as the serial calls do
    };

    void MarkStringSlot(
      const TObject& slot
    ) noexcept
    {
      if (slot.tt == LUA_TSTRING && slot.value.p != nullptr) {
        (void)std::atomic_ref<lu_byte>(static_cast<TString*>(slot.value.p)->marked)
          .fetch_or(1u, std::memory_order_relaxed);
      }
    }

    [[nodiscard]] bool IsUnmarkedObject(
      const TObject& slot
    ) noexcept
    {
      if (slot.tt < LUA_TSTRING) {
        return false;
      }
      auto* const object = static_cast<GCObject*>(slot.value.p);
      return object != nullptr &&
        (std::atomic_ref<lu_byte>(object->gch.marked).load(std::memory_order_relaxed) & 1u) == 0u;
    }

    /**
     * `cleartablekeys` for one table.
     */
    void ClearKeys(
      Table* const table
    ) noexcept
    {
      for (int nodeIndex = 1 << table->lsizenode; nodeIndex != 0; --nodeIndex) {
        Node& node = table->node[nodeIndex - 1];
        const TObject nodeKey = node.Key();
        MarkStringSlot(nodeKey);
        if (IsUnmarkedObject(nodeKey)) {
          node.i_val.tt = LUA_TNIL;
          node.SetKeyTag(LUA_TNONE);
        }
      }
    }

    /**
     * `cleartablevalues` for one table.
     */
    void ClearValues(
      Table* const table
    ) noexcept
    {
      for (int arrayIndex = table->sizearray; arrayIndex != 0; --arrayIndex) {
        TObject& slot = table->array[arrayIndex - 1];
        MarkStringSlot(slot);
        if (IsUnmarkedObject(slot)) {
          slot.tt = LUA_TNIL;
        }
      }
      for (int nodeIndex = 1 << table->lsizenode; nodeIndex != 0; --nodeIndex) {
        Node& node = table->node[nodeIndex - 1];
        MarkStringSlot(node.i_val);
        if (IsUnmarkedObject(node.i_val)) {
          const bool hasCollectableKey = node.KeyTag() >= LUA_TSTRING;
          node.i_val.tt = LUA_TNIL;
          if (hasCollectableKey) {
            node.SetKeyTag(LUA_TNONE);
          }
        }
      }
    }

    struct Job
    {
      Table* table;
      unsigned clear;
    };

    /**
     * Clears every table of `lists`, as the serial calls would in the order given.
     */
    void Clear(
      std::initializer_list<WeakList> lists
    )
    {
      std::vector<Job> jobs;
      for (const WeakList& list : lists) {
        for (Table* const table : *list.tables) {
          jobs.push_back(Job{table, list.clear});
        }
      }
      parallel_mark::GetActiveGcPool().ParallelFor(
        jobs.size(), 8u, [&jobs](const std::size_t begin, const std::size_t end) {
        for (std::size_t index = begin; index < end; ++index) {
          if ((jobs[index].clear & kKeys) != 0u) {
            ClearKeys(jobs[index].table);
          }
          if ((jobs[index].clear & kValues) != 0u) {
            ClearValues(jobs[index].table);
          }
        }
      }
      );
    }
  } // namespace parallel_weak

  /**
   * `markroot`, except that with `lua_ParallelMark` the LuaPlus GC hook's walk over the root LuaState's objects is not
   * run here but returned, for `PropagateMarksForCollection` to run on a worker alongside the propagation.
   */
  [[nodiscard]] LuaState* MarkRootForCollection(
    GCState* const st,
    lua_State* const state,
    const bool parallel
  )
  {
    global_State* const g = state->l_G;
    lua_State* const mainthread = st->g->mainthread;
    auto* const rootState = static_cast<LuaState*>(mainthread->stateUserData);
    const bool deferHook = parallel && g->userGCFunction == &LuaPlusGCFunction && rootState != nullptr &&
      rootState == rootState->m_rootState;
    if (!deferHook) {
      markroot(st, state);
      return nullptr;
    }

    // markroot up to its hook call.
    const auto markSlot = [st](const TObject& slot) {
      if (slot.tt >= LUA_TSTRING) {
        auto* const object = static_cast<GCObject*>(slot.value.p);
        if ((object->gch.marked & 0x11u) == 0u) {
          reallymarkobject(st, object);
        }
      }
    };
    markSlot(g->_defaultmeta);
    for (const TObject& slot : g->_defaultmetatypes) {
      markSlot(slot);
    }
    markSlot(g->_registry);
    traversestack(mainthread, st);
    if (state != mainthread && (state->marked & 0x11u) == 0u) {
      reallymarkobject(st, valtogco(state));
    }
    st->L = mainthread;
    return rootState;
  }

  /**
   * Added in our engine implementation (`lua_ParallelSweep`): the sweep of a sim collection with
   * the list walking done on the sim worker pool.
   *
   * `sweeplist` walks a GC list, clears the mark bit of each live object and unlinks and frees
   * each dead one. The walk is a pointer chase over every object in the heap; the frees are what
   * the result depends on (allocator state, `nblocks`, string-table use), so they stay on the sim
   * thread in the original order: userdata list, string buckets 0..size-1, `rootgc1`, `rootgc`,
   * each front to back. What moves to the workers:
   * - Classification. Each chunk of a list is walked by one participant, which records every
   *   dead object together with the last live object before it in the chunk (the link the serial
   *   sweep would unlink it through), and every live object.
   * - Mark reset. The live objects' mark bits are cleared from those records, in parallel. No
   *   free reads another object's mark, so doing this before the frees changes nothing.
   * The sim thread then replays the dead records in list order, `*link = dead->next; freeobj`,
   * loading the next few dead objects ahead of time since it knows which they are.
   *
   * Lists are split into chunks at `sweep_boundaries`. A chunk walk that runs off the end of its
   * list without meeting the next boundary voids the whole parallel attempt before anything has
   * changed, and the serial sweep runs instead.
   *
   * Objects linked into `rootgc` during the sweep itself (a dead thread freed from `rootgc1`
   * closes its open upvalues, `luaF_close` -> `luaC_link`) sit in front of the classified head;
   * the replay sweeps that prefix with the serial rule first, as `sweeplist` would.
   */
  namespace parallel_sweep
  {
    using namespace sweep_boundaries;

    constexpr lu_byte kMarkedBit = 0x01u;
    constexpr int kStringBucketsPerChunk = 4096;

    /**
     * One dead object and the link the serial sweep would unlink it through.
     */
    struct DeadRecord
    {
      LuaPlus::ObjectPointer<GCObject> object;
      LuaPlus::ObjectPointer<GCObject>
        lastLive; // last live object before it in the chunk; null: the chunk's entry link
      LuaPlus::ObjectPointer<GCObject*>
        headLink; // string buckets: the bucket head; null: the link carried in from the previous chunk
    };

    /**
     * A stretch of one GC list (or a range of string buckets) classified by one participant.
     */
    struct Chunk
    {
      GCObject* first = nullptr; // first object of the stretch (list chunks)
      GCObject* stop = nullptr;  // first object of the next stretch; null: the list end
      int bucketBegin = 0;       // string chunks: [bucketBegin, bucketEnd)
      int bucketEnd = 0;
      bool strings = false;
      bool reachedStop = true;
      GCObject* lastLive = nullptr;
      std::vector<DeadRecord> dead;
      std::vector<LuaPlus::ObjectPointer<GCObject>> live;
    };

    /**
     * Where one list's chunks are in the chunk array.
     */
    struct ListPlan
    {
      GCObject** headLink = nullptr;
      GCObject* classifiedHead = nullptr; // the list head when classification ran
      std::size_t chunkBegin = 0;
      std::size_t chunkEnd = 0;
    };

    /**
     * Kept between collections so the per-chunk records do not reallocate every sweep.
     */
    std::vector<Chunk> sSimChunks;
    std::vector<Chunk> sUserChunks;

    [[nodiscard]] inline std::vector<Chunk>& GetChunks() noexcept
    {
      return moho::IsSimThread() ? sSimChunks : sUserChunks;
    }

    [[nodiscard]] GcWorkerPoolInfo GetActiveGcPool() noexcept
    {
      if (moho::IsSimThread()) {
        if (
          !moho::IsSimWorkerThread() && moho::lua_ParallelSweep && moho::CSimWorkerPool::ParallelEnabled() &&
          moho::CSimWorkerPool::Get().WorkerCount() > 0u
        ) {
          return SimGcPool();
        }
      } else {
        const auto& disp = moho::sUserGcDispatcher;
        if (
          disp.parallelFor != nullptr && disp.workerCount != nullptr && disp.sweepEnabledFlag != nullptr &&
          *disp.sweepEnabledFlag && disp.workerCount() > 0u
        ) {
          return {EGcPoolKind::User, disp.workerCount()};
        }
      }
      return {EGcPoolKind::None, 0u};
    }

    [[nodiscard]] bool Enabled() noexcept
    {
      return GetActiveGcPool().IsParallel();
    }

    /**
     * What a classification pass takes off its list.
     */
    enum class EPass
    {
      kSweep,   // sweeplist: anything not marked above the limit (also records the survivors)
      kSeparate // luaC_separateudata: unreachable userdata that still want finalising
    };

    /**
     * One object of a chunk's walk: into the chunk's live or dead records.
     */
    inline void ClassifyObject(
      Chunk& chunk,
      GCObject* const object,
      GCObject** const headLink,
      const int limit,
      const EPass pass
    )
    {
      constexpr lu_byte kReachableMask = 0x11u;
      constexpr lu_byte kWantsFinaliserMask = 0x02u;
      const lu_byte marked = object->gch.marked;
      // The sweep ignores the weak-mode bits, as sweeplist does
      // (weakgcmarkerFix).
      const bool remove = pass == EPass::kSweep
        ? static_cast<int>(marked & 0xF9u) <= limit
        : (marked & kReachableMask) == 0u && (marked & kWantsFinaliserMask) != 0u;
      if (!remove) {
        if (pass == EPass::kSweep) {
          chunk.live.push_back(object);
        }
        chunk.lastLive = object;
      } else {
        chunk.dead.push_back(DeadRecord{object, chunk.lastLive, headLink});
      }
    }

    void Classify(
      Chunk& chunk,
      const int limit,
      const stringtable& strings,
      const EPass pass = EPass::kSweep
    )
    {
      chunk.reachedStop = true;
      chunk.lastLive = nullptr;
      chunk.dead.clear();
      chunk.live.clear();

      const auto visit = [&](GCObject* const object, GCObject** const headLink) {
        ClassifyObject(chunk, object, headLink, limit, pass);
      };

      if (chunk.strings) {
        for (int bucket = chunk.bucketBegin; bucket < chunk.bucketEnd; ++bucket) {
          chunk.lastLive = nullptr;
          for (GCObject* object = strings.hash[bucket]; object != nullptr; object = object->gch.next) {
            visit(object, &strings.hash[bucket]);
          }
        }
        return;
      }

      for (GCObject* object = chunk.first; object != chunk.stop; object = object->gch.next) {
        if (object == nullptr) {
          chunk.reachedStop = false; // the boundaries are not on this list in this order
          return;
        }
        visit(object, nullptr);
      }
    }

    /**
     * The most list chunks one job of the parallel classification walks in turn (`lua_GcSweepLanes`).
     */
    constexpr std::size_t kMaxSweepLanes = 32u;

    /**
     * How many chunks one job walks in turn, from `lua_GcSweepLanes`: 0 = one at a time (the plain walk), N = N (at
     * most 32), -1 = adaptive: the chunks shared evenly over the pool's threads, the sim thread included, at most 32.
     */
    [[nodiscard]] std::size_t SweepLanes(
      const std::size_t chunkCount,
      const unsigned int workerCount
    ) noexcept
    {
      const int setting = moho::lua_GcSweepLanes;
      if (setting == 0) {
        return 0u;
      }
      if (setting < 0) {
        const std::size_t threads = static_cast<std::size_t>(workerCount) + 1u;
        return std::clamp<std::size_t>((chunkCount + threads - 1u) / threads, 1u, kMaxSweepLanes);
      }
      return std::min<std::size_t>(static_cast<std::size_t>(setting), kMaxSweepLanes);
    }

    /**
     * `Classify` for the chunks [begin, end) of one job. With `lua_GcSweepLanes` the job's list chunks are walked
     * `lanes` at a time, one object of each per round, so their cache misses overlap.
     */
    void ClassifyJob(
      std::vector<Chunk>& chunks,
      const std::size_t begin,
      const std::size_t end,
      const std::size_t laneCount,
      const int limit,
      const stringtable& strings,
      const EPass pass = EPass::kSweep
    )
    {
      if (laneCount == 0u) {
        for (std::size_t index = begin; index < end; ++index) {
          Classify(chunks[index], limit, strings, pass);
        }
        return;
      }
      struct Lane
      {
        Chunk* chunk;
        GCObject* object;
      };
      std::array<Lane, kMaxSweepLanes> lanes{};
      std::size_t active = 0;
      std::size_t pending = begin;
      // The job's next list chunk, its records reset (string chunks are classified on the way).
      const auto take = [&]() -> Chunk* {
        while (pending < end) {
          Chunk& chunk = chunks[pending++];
          if (chunk.strings) {
            Classify(chunk, limit, strings, pass);
            continue;
          }
          chunk.reachedStop = true;
          chunk.lastLive = nullptr;
          chunk.dead.clear();
          chunk.live.clear();
          return &chunk;
        }
        return nullptr;
      };
      while (active < laneCount) {
        Chunk* const chunk = take();
        if (chunk == nullptr) {
          break;
        }
        lanes[active++] = Lane{chunk, chunk->first};
      }
      const bool prefetch = moho::lua_GcSweepLanesPrefetch;
      while (active > 0u) {
        for (std::size_t lane = 0; lane < active;) {
          Lane& walk = lanes[lane];
          GCObject* const object = walk.object;
          if (object == walk.chunk->stop || object == nullptr) {
            walk.chunk->reachedStop = object == walk.chunk->stop;
            if (Chunk* const next = take(); next != nullptr) {
              walk = Lane{next, next->first};
            } else {
              walk = lanes[--active];
            }
            continue;
          }
          ClassifyObject(*walk.chunk, object, nullptr, limit, pass);
          walk.object = object->gch.next;
          if (prefetch && walk.object != nullptr) {
            __builtin_prefetch(walk.object);
          }
          ++lane;
        }
      }
    }

    [[nodiscard]] Chunk& NextChunk(
      std::vector<Chunk>& chunks,
      std::size_t& used
    )
    {
      if (used == chunks.size()) {
        chunks.emplace_back();
      }
      return chunks[used++];
    }

    /**
     * Splits the list at `headLink` into chunks at `starts` (objects on it, in list order).
     */
    void AddListChunks(
      std::vector<Chunk>& chunks,
      std::size_t& used,
      ListPlan& plan,
      GCObject** const headLink,
      const std::vector<GCObject*>& starts
    )
    {
      plan.headLink = headLink;
      plan.classifiedHead = *headLink;
      plan.chunkBegin = used;
      GCObject* first = *headLink;
      for (GCObject* const start : starts) {
        Chunk& chunk = NextChunk(chunks, used);
        chunk.strings = false;
        chunk.first = first;
        chunk.stop = start;
        first = start;
      }
      Chunk& last = NextChunk(chunks, used);
      last.strings = false;
      last.first = first;
      last.stop = nullptr;
      plan.chunkEnd = used;
    }

    /**
     * The replay knows which objects it frees next: start loading them (and their links) early.
     */
    void PrefetchAhead(
      const std::vector<DeadRecord>& dead,
      const std::size_t at
    ) noexcept
    {
      constexpr std::size_t kPrefetchDistance = 8u;
      if (at + kPrefetchDistance < dead.size()) {
        const DeadRecord& ahead = dead[at + kPrefetchDistance];
        __builtin_prefetch(static_cast<GCObject*>(ahead.object), 0, 3);
        if (ahead.lastLive != nullptr) {
          __builtin_prefetch(static_cast<GCObject*>(ahead.lastLive), 0, 3);
        }
      }
    }

    /**
     * Replays one list's dead records in list order; returns the objects freed.
     */
    int ReplayList(
      lua_State* const state,
      const ListPlan& plan,
      std::vector<Chunk>& chunks,
      const int limit
    )
    {
      int freed = 0;

      // Objects linked in front of the classified head since classification: the serial rule.
      GCObject** carry = plan.headLink;
      for (GCObject* object = *carry; object != plan.classifiedHead; object = *carry) {
        const lu_byte markByte = object->gch.marked;
        if (static_cast<int>(markByte & 0xF9u) > limit) { // as sweeplist (weakgcmarkerFix)
          object->gch.marked = static_cast<lu_byte>(markByte & 0xFEu);
          carry = &object->gch.next;
        } else {
          *carry = object->gch.next;
          ++freed;
          freeobj(object, state);
        }
      }

      for (std::size_t index = plan.chunkBegin; index < plan.chunkEnd; ++index) {
        const Chunk& chunk = chunks[index];
        const std::vector<DeadRecord>& dead = chunk.dead;
        for (std::size_t at = 0; at < dead.size(); ++at) {
          PrefetchAhead(dead, at);
          const DeadRecord& record = dead[at];
          GCObject** const link = record.lastLive != nullptr ? &record.lastLive->gch.next : carry;
          *link = record.object->gch.next;
          ++freed;
          freeobj(record.object, state);
        }
        if (chunk.lastLive != nullptr) {
          carry = &chunk.lastLive->gch.next;
        }
      }
      return freed;
    }

    /**
     * Replays the string chunks' dead records, bucket by bucket; returns the strings freed.
     */
    int ReplayStrings(
      lua_State* const state,
      const std::vector<Chunk>& chunks,
      const std::size_t begin,
      const std::size_t end
    )
    {
      int freed = 0;
      for (std::size_t index = begin; index < end; ++index) {
        const std::vector<DeadRecord>& dead = chunks[index].dead;
        for (std::size_t at = 0; at < dead.size(); ++at) {
          PrefetchAhead(dead, at);
          const DeadRecord& record = dead[at];
          GCObject** const link =
            record.lastLive != nullptr ? &record.lastLive->gch.next : static_cast<GCObject**>(record.headLink);
          *link = record.object->gch.next;
          ++freed;
          freeobj(record.object, state);
        }
      }
      return freed;
    }

    /**
     * The boundaries of `list` in list order: objects linked at its head since the last sweep (newest first), then that
     * sweep's survivors.
     */
    [[nodiscard]] std::vector<GCObject*> ListStarts(
      const global_State* const g,
      const EList list
    )
    {
      std::vector<GCObject*> starts;
      HeapBoundaries* const b = FindBoundaries(g);
      if (b == nullptr) {
        return starts;
      }
      const std::vector<GCObject*>& linked = b->linked[list];
      const std::vector<GCObject*>& survivors = b->survivors[list];
      starts.reserve(linked.size() + survivors.size());
      starts.assign(linked.rbegin(), linked.rend());
      starts.insert(starts.end(), survivors.begin(), survivors.end());

      if (list == kListUserdata && g->tmudata != nullptr && !starts.empty()) {
        std::vector<GCObject*> separated;
        for (GCObject* object = g->tmudata; object != nullptr; object = object->gch.next) {
          separated.push_back(object);
        }
        std::sort(separated.begin(), separated.end());
        std::erase_if(starts, [&separated](GCObject* const start) {
          return std::binary_search(separated.begin(), separated.end(), start);
        });
      }
      return starts;
    }

    /**
     * SCFA_LUAGC_TIMING detail of one parallel sweep.
     */
    void ReportSweep(
      lua::GcTimer& timer,
      const std::vector<Chunk>& chunks,
      const std::array<ListPlan, kListCount>& lists,
      const std::size_t stringBegin,
      const std::size_t stringEnd,
      const long long classifyTicks,
      const long long clearTicks,
      const long long replayTicks
    )
    {
      std::size_t live = 0;
      std::size_t dead = 0;
      const auto describe = [&](const char* const name, const std::size_t begin, const std::size_t end) {
        std::size_t objects = 0;
        std::size_t longest = 0;
        for (std::size_t index = begin; index < end; ++index) {
          const std::size_t length = chunks[index].live.size() + chunks[index].dead.size();
          live += chunks[index].live.size();
          dead += chunks[index].dead.size();
          objects += length;
          longest = std::max(longest, length);
        }
        scfa::Logf("[LUAGC-T]   %s: chunks=%zu objects=%zu longest=%zu", name, end - begin, objects, longest);
      };
      describe("userdata", lists[kListUserdata].chunkBegin, lists[kListUserdata].chunkEnd);
      describe("strings", stringBegin, stringEnd);
      describe("threads", lists[kListThreads].chunkBegin, lists[kListThreads].chunkEnd);
      describe("objects", lists[kListObjects].chunkBegin, lists[kListObjects].chunkEnd);
      timer.NoteSweep(classifyTicks, clearTicks, replayTicks, live, dead);
    }

    /**
     * The parallel sweep. Returns false, having changed nothing, when it cannot run (the caller
     * then sweeps serially).
     */
    [[nodiscard]] bool Sweep(
      lua_State* const state
    )
    {
      constexpr int kLimit = 0; // luaC_collectgarbage keeps anything with a mark bit set
      global_State* const g = state->l_G;
      std::vector<Chunk>& chunks = GetChunks();
      std::size_t used = 0;

      std::array<ListPlan, kListCount> lists{};
      AddListChunks(chunks, used, lists[kListUserdata], &g->rootudata, ListStarts(g, kListUserdata));

      const std::size_t stringBegin = used;
      for (int bucket = 0; bucket < g->strt.size; bucket += kStringBucketsPerChunk) {
        Chunk& chunk = NextChunk(chunks, used);
        chunk.strings = true;
        chunk.bucketBegin = bucket;
        chunk.bucketEnd = std::min(bucket + kStringBucketsPerChunk, g->strt.size);
      }
      const std::size_t stringEnd = used;

      AddListChunks(chunks, used, lists[kListThreads], &g->rootgc1, ListStarts(g, kListThreads));
      AddListChunks(chunks, used, lists[kListObjects], &g->rootgc, ListStarts(g, kListObjects));

      const GcWorkerPoolInfo pool = GetActiveGcPool();
      if (!pool.IsParallel()) {
        return false;
      }
      const stringtable& strings = g->strt;
      lua::GcTimer* const timer = lua::GcTimer::Current(); // SCFA_LUAGC_TIMING only
      const long long classifyStart = timer != nullptr ? lua::GcTimer::Now() : 0;
      try {
        const scfa::MayBeRefused without(scfa::RefusableRequest::ScriptCollector);
        const std::size_t lanes = SweepLanes(used, pool.workerCount);
        const std::size_t grain = std::max<std::size_t>(lanes, 1u);
        pool.ParallelFor(used, grain, [&chunks, &strings, lanes](const std::size_t begin, const std::size_t end) {
          ClassifyJob(chunks, begin, end, lanes, kLimit, strings);
        });
      } catch (...) { // only the record vectors allocate; nothing has changed yet
        Forget(g);
        return false;
      }

      for (std::size_t index = 0; index < used; ++index) {
        if (!chunks[index].reachedStop) {
          scfa::Warnf("lua_ParallelSweep: chunk boundaries out of date, sweeping serially");
          Forget(g);
          return false;
        }
      }

      if (gc_verify::Enabled()) { // lua_GcVerify: the classification against a serial walk
        const auto check =
          [&](const char* const name, std::vector<GCObject*> walked, const std::size_t begin, const std::size_t end) {
          std::vector<GCObject*> recorded;
          std::size_t badMark = 0;
          for (std::size_t index = begin; index < end; ++index) {
            // The weak-mode bits do not count (sweeplist masks them, weakgcmarkerFix).
            for (GCObject* const object : chunks[index].live) {
              recorded.push_back(object);
              badMark += (object->gch.marked & 0xF9u) == 0u ? 1u : 0u;
            }
            for (const DeadRecord& record : chunks[index].dead) {
              recorded.push_back(record.object);
              badMark += (record.object->gch.marked & 0xF9u) != 0u ? 1u : 0u;
            }
          }
          std::sort(walked.begin(), walked.end());
          std::sort(recorded.begin(), recorded.end());
          if ((walked != recorded || badMark != 0u) && gc_verify::Report()) {
            scfa::Warnf(
              "[GCVERIFY] collection %ld sweep %s: walked %zu recorded %zu misclassified %zu",
              gc_verify::sCollection.load(),
              name,
              walked.size(),
              recorded.size(),
              badMark
            );
          }
        };
        const auto walk = [](GCObject* object) {
          std::vector<GCObject*> out;
          for (; object != nullptr; object = object->gch.next) {
            out.push_back(object);
          }
          return out;
        };
        check("userdata", walk(g->rootudata), lists[kListUserdata].chunkBegin, lists[kListUserdata].chunkEnd);
        check("threads", walk(g->rootgc1), lists[kListThreads].chunkBegin, lists[kListThreads].chunkEnd);
        check("objects", walk(g->rootgc), lists[kListObjects].chunkBegin, lists[kListObjects].chunkEnd);
        std::vector<GCObject*> strings;
        for (int bucket = 0; bucket < g->strt.size; ++bucket) {
          for (GCObject* object = g->strt.hash[bucket]; object != nullptr; object = object->gch.next) {
            strings.push_back(object);
          }
        }
        check("strings", std::move(strings), stringBegin, stringEnd);
      }

      const long long clearStart = timer != nullptr ? lua::GcTimer::Now() : 0;
      pool.ParallelFor(used, 1u, [&chunks](const std::size_t begin, const std::size_t end) {
        for (std::size_t index = begin; index < end; ++index) {
          for (GCObject* const object : chunks[index].live) {
            object->gch.marked = static_cast<lu_byte>(object->gch.marked & ~kMarkedBit);
          }
        }
      });

      const long long replayStart = timer != nullptr ? lua::GcTimer::Now() : 0;
      (void)ReplayList(state, lists[kListUserdata], chunks, kLimit);
      g->strt.nuse -= ReplayStrings(state, chunks, stringBegin, stringEnd);
      (void)ReplayList(state, lists[kListThreads], chunks, kLimit);
      (void)ReplayList(state, lists[kListObjects], chunks, kLimit);

      if (timer != nullptr) {
        const long long replayEnd = lua::GcTimer::Now();
        ReportSweep(
          *timer,
          chunks,
          lists,
          stringBegin,
          stringEnd,
          clearStart - classifyStart,
          replayStart - clearStart,
          replayEnd - replayStart
        );
      }

      // Boundaries for the next sweep: every Nth survivor of each list, in list order. Whatever
      // was linked during this sweep is behind or among them already.
      HeapBoundaries* const b = ClaimBoundaries(g);
      for (int list = 0; b != nullptr && list < kListCount; ++list) {
        std::vector<GCObject*>& survivors = b->survivors[list];
        std::size_t countdown = kObjectsPerBoundary;
        for (std::size_t index = lists[list].chunkBegin; index < lists[list].chunkEnd; ++index) {
          for (GCObject* const object : chunks[index].live) {
            if (--countdown == 0u) {
              countdown = kObjectsPerBoundary;
              survivors.push_back(object);
            }
          }
        }
      }
      return true;
    }

    /**
     * `luaC_separateudata` with the userdata list classified on the sim worker pool (`lua_ParallelMark`; it splits the
     * list at the `lua_ParallelSweep` boundaries).
     */
    [[nodiscard]] bool SeparateUserdata(
      lua_State* const state,
      size_t& deadmem
    )
    {
      global_State* const g = state->l_G;
      std::vector<Chunk>& chunks = GetChunks();
      std::size_t used = 0;
      ListPlan plan{};
      AddListChunks(chunks, used, plan, &g->rootudata, ListStarts(g, kListUserdata));

      const GcWorkerPoolInfo pool = parallel_mark::GetActiveGcPool();
      if (!pool.IsParallel()) {
        return false;
      }
      const stringtable& strings = g->strt;
      try {
        const scfa::MayBeRefused without(scfa::RefusableRequest::ScriptCollector);
        const std::size_t lanes = SweepLanes(used, pool.workerCount);
        const std::size_t grain = std::max<std::size_t>(lanes, 1u);
        pool.ParallelFor(used, grain, [&chunks, &strings, lanes](const std::size_t begin, const std::size_t end) {
          ClassifyJob(chunks, begin, end, lanes, 0, strings, EPass::kSeparate);
        });
      } catch (...) { // only the record vectors allocate; nothing has changed yet
        return false;
      }
      for (std::size_t index = 0; index < used; ++index) {
        if (!chunks[index].reachedStop) {
          scfa::Warnf("lua_ParallelMark: userdata boundaries out of date, separating serially");
          Forget(g);
          return false;
        }
      }

      GCObject* collected = nullptr;
      GCObject** lastCollected = &collected;
      GCObject** carry = plan.headLink;
      deadmem = 0;
      for (std::size_t index = plan.chunkBegin; index < plan.chunkEnd; ++index) {
        const Chunk& chunk = chunks[index];
        const std::vector<DeadRecord>& separated = chunk.dead;
        for (std::size_t at = 0; at < separated.size(); ++at) {
          PrefetchAhead(separated, at);
          GCObject* const object = separated[at].object;
          GCObject** const link = separated[at].lastLive != nullptr ? &separated[at].lastLive->gch.next : carry;
          // The payload's x86 size: deadmem is charged against nblocks (x64 port, LuaMemAccounting.h).
          deadmem += static_cast<size_t>(LuaX86PayloadSize(object->u.type));
          *link = object->gch.next;
          object->gch.next = nullptr;
          *lastCollected = object;
          lastCollected = &object->gch.next;
        }
        if (chunk.lastLive != nullptr) {
          carry = &chunk.lastLive->gch.next;
        }
      }

      *lastCollected = g->tmudata;
      g->tmudata = collected;
      return true;
    }
  } // namespace parallel_sweep

  /**
   * Added in our engine implementation (`lua_GcSweepShadow`): the serial sweep of `rootgc` waits
   * on memory for every object, because the next object's address is in the one before it. The
   * survivors of the last serial sweep, kept here in list order, are the same objects in the same
   * order behind whatever was linked at the head since (see `sweep_boundaries`), so the sweep can
   * ask for the object `kAhead` places further on before it gets there.
   *
   * The copy only feeds prefetches. The walk follows the list's own links and frees exactly what
   * `sweeplist` frees, in its order; a stale copy (another sweep ran in between, another VM swept
   * on this thread) only makes the prefetches miss. Per thread, as each thread sweeps its own VM.
   */
  namespace sweep_shadow
  {
    constexpr std::size_t kAhead = 16u;

    struct Shadow
    {
      const global_State* g = nullptr;
      std::vector<GCObject*> survivors; // the last serial sweep's, in list order
      std::vector<GCObject*> next;      // filled by the running sweep, then swapped in
      std::uint64_t epoch = 0;          // sRootListEpoch when `survivors` was taken
    };

    thread_local Shadow tShadow;

    /**
     * Bumped by anything other than a sweep that unlinks objects from a `rootgc` list (a thread's
     * deserialization reopening an upvalue, `luaC_sweep` closing a state), on whatever thread it runs:
     * a copy taken before then no longer describes the list (lua_GcSweepSkipLive relies on it).
     */
    inline std::atomic<std::uint64_t> sRootListEpoch{0};

    void RootListChanged() noexcept
    {
      sRootListEpoch.fetch_add(1u, std::memory_order_relaxed);
    }

    /**
     * Makes the next sweep of `g` on this thread start from nothing (another sweep freed objects).
     */
    void Forget(
      const global_State* const g
    ) noexcept
    {
      if (tShadow.g == g) {
        tShadow.g = nullptr;
        tShadow.survivors.clear();
      }
    }

    /**
     * `sweeplist(&g->rootgc, nullptr, state, 0)` with prefetches from the last survivors. `kSideMarks`:
     * the mark is the bitmap's or the header's (lua_GcSideMarks), and a survivor's header is written
     * only if it carries bit 0.
     */
    template <bool kSideMarks = false>
    void SweepRootObjects(
      lua_State* const state
    )
    {
      global_State* const g = state->l_G;
      Shadow& shadow = tShadow;
      if (shadow.g != g) {
        shadow.survivors.clear();
        shadow.g = g;
      }
      shadow.epoch = sRootListEpoch.load(std::memory_order_relaxed); // the copy this walk takes is exact
      if (moho::IsSimThread()) {
        side_marks::NoteHeap(g); // lua_GcSweepSkipLive may use the copy at the next collection
      }

      const std::vector<GCObject*>& previous = shadow.survivors;
      const std::size_t count = previous.size();
      std::vector<GCObject*>& kept = shadow.next;
      kept.clear();
      kept.reserve(count + count / 4u + 1024u);

      for (std::size_t k = 0; k < kAhead && k < count; ++k) {
        __builtin_prefetch(previous[k]);
      }

      std::size_t position = 0; // the next entry of `previous` the walk should meet
      GCObject** link = &g->rootgc;
      GCObject* current = *link;
      while (current != nullptr) {
        if (position < count && previous[position] == current) {
          ++position;
          if (position + kAhead - 1u < count) {
            __builtin_prefetch(previous[position + kAhead - 1u]);
          }
        } else {
          __builtin_prefetch(current->gch.next); // linked since the last sweep: no copy to read ahead
        }

        // sweeplist's rule with limit 0, FAF's weak-mode mask included.
        const lu_byte markByte = current->gch.marked;
        if constexpr (kSideMarks) {
          if ((markByte & 0xF9u) != 0u || side_marks::Test(current)) {
            if ((markByte & 1u) != 0u) {
              current->gch.marked = static_cast<lu_byte>(markByte & 0xFEu);
            }
            kept.push_back(current);
            link = &current->gch.next;
          } else {
            *link = current->gch.next;
            side_marks::leaf::Clear(current);
            freeobj(current, state);
          }
          current = *link;
          continue;
        }
        if ((markByte & 0xF9u) != 0u) {
          current->gch.marked = static_cast<lu_byte>(markByte & 0xFEu);
          kept.push_back(current);
          link = &current->gch.next;
        } else {
          *link = current->gch.next;
          freeobj(current, state);
        }
        current = *link;
      }

      shadow.survivors.swap(kept);
    }

    thread_local Shadow tUdataShadow;

    /**
     * With lua_GcSideMarks: `sweeplist(&g->rootudata, nullptr, state, 0)` with prefetches from the last survivors of
     * this list, as SweepRootObjects does for the main list.
     */
    void SweepUserdata(
      lua_State* const state
    )
    {
      global_State* const g = state->l_G;
      Shadow& shadow = tUdataShadow;
      if (shadow.g != g) {
        shadow.survivors.clear();
        shadow.g = g;
      }
      const std::vector<GCObject*>& previous = shadow.survivors;
      const std::size_t count = previous.size();
      std::vector<GCObject*>& kept = shadow.next;
      kept.clear();
      kept.reserve(count + count / 4u + 256u);
      for (std::size_t k = 0; k < kAhead && k < count; ++k) {
        __builtin_prefetch(previous[k]);
      }
      std::size_t position = 0;
      GCObject** link = &g->rootudata;
      GCObject* current = *link;
      while (current != nullptr) {
        // Userdata set aside for finalizing since the copy was taken are missing from the list: look a
        // few entries on to find the walk's place again.
        for (std::size_t skip = 1; skip <= 8u && position + skip < count && previous[position] != current; ++skip) {
          if (previous[position + skip] == current) {
            position += skip;
          }
        }
        if (position < count && previous[position] == current) {
          ++position;
          if (position + kAhead - 1u < count) {
            __builtin_prefetch(previous[position + kAhead - 1u]);
          }
        } else {
          __builtin_prefetch(current->gch.next);
        }
        const lu_byte markByte = current->gch.marked;
        if ((markByte & 0xF9u) != 0u || side_marks::Test(current)) {
          if ((markByte & 1u) != 0u) {
            current->gch.marked = static_cast<lu_byte>(markByte & 0xFEu);
          }
          kept.push_back(current);
          link = &current->gch.next;
        } else {
          *link = current->gch.next;
          freeobj(current, state);
        }
        current = *link;
      }
      shadow.survivors.swap(kept);
    }

    /**
     * Added in our engine implementation: the survivors of one sweep, written into `list` over its old entries. Not
     * `push_back`: where the stored profile takes the sweep for code that never runs, that is a call for every object.
     */
    class SurvivorWriter
    {
    public:
      SurvivorWriter(
        std::vector<GCObject*>& list,
        const std::size_t expected
      )
        : mList(list)
      {
        if (mList.size() < expected) {
          mList.resize(expected);
        }
        Restart();
      }

      [[gnu::always_inline]] void Add(
        GCObject* const object
      )
      {
        if (mNext == mEnd) [[unlikely]] {
          Grow();
        }
        *mNext++ = object;
      }

      /**
       * Cuts the list behind the last survivor; nothing is added after it until Restart.
       */
      void Finish()
      {
        mList.resize(static_cast<std::size_t>(mNext - mList.data()));
      }

      void Restart() noexcept
      {
        mNext = mList.data();
        mEnd = mNext + mList.size();
      }

    private:
      [[gnu::noinline]] void Grow()
      {
        const std::size_t count = mList.size();
        mList.resize(count + count / 2u + 1024u);
        mNext = mList.data() + count;
        mEnd = mList.data() + mList.size();
      }

      std::vector<GCObject*>& mList;
      GCObject** mNext = nullptr;
      GCObject** mEnd = nullptr;
    };

    /**
     * Added in our engine implementation (`lua_GcSweepSkipLive`, with lua_GcSideMarks and lua_GcSweepShadow):
     * `sweeplist(&g->rootgc, nullptr, state, 0)` that never reads a survivor the bitmap marks.
     */
    void SweepRootObjectsSkipLive(
      lua_State* const state
    )
    {
      global_State* const g = state->l_G;
      Shadow& shadow = tShadow;
      const std::uint64_t epoch = sRootListEpoch.load(std::memory_order_relaxed);
      if (shadow.g != g || shadow.epoch != epoch) {
        shadow.survivors.clear();
        shadow.g = g;
      }
      const std::vector<GCObject*>& previous = shadow.survivors;
      const std::size_t count = previous.size();
      SurvivorWriter kept(shadow.next, count + count / 4u + 1024u);

      GCObject** link = &g->rootgc;
      const auto step = [&](GCObject* const object) {
        const lu_byte markByte = object->gch.marked;
        if ((markByte & 0xF9u) != 0u || side_marks::Test(object)) {
          if ((markByte & 1u) != 0u) {
            object->gch.marked = static_cast<lu_byte>(markByte & 0xFEu);
          }
          kept.Add(object);
          link = &object->gch.next;
        } else {
          *link = object->gch.next;
          side_marks::leaf::Clear(object);
          freeobj(object, state);
        }
      };

      // The objects linked since the last sweep, newest first; the link log holds them oldest first.
      link_log::Log& log = link_log::tLog;
      const std::vector<GCObject*>& linked = log.objects;
      std::size_t logged = log.g == g ? linked.size() : 0u; // entries of `linked` not met yet
      for (std::size_t k = 1; k <= kAhead && k <= logged; ++k) {
        __builtin_prefetch(linked[logged - k]);
      }
      GCObject* current = *link;
      while (current != nullptr && (count == 0u || current != previous[0])) {
        if (logged != 0u && linked[logged - 1u] == current) {
          --logged;
          if (logged >= kAhead) {
            __builtin_prefetch(linked[logged - kAhead]);
          }
        } else {
          __builtin_prefetch(current->gch.next);
        }
        step(current);
        current = *link;
      }

      if (current != nullptr) {
        // The last sweep's survivors.
        std::size_t index = 0;
        for (; index < count; ++index) {
          if (index + kAhead < count && !side_marks::MarkedInRange(previous[index + kAhead])) {
            __builtin_prefetch(previous[index + kAhead]); // it will be read
          }
          GCObject* const object = previous[index];
          if (side_marks::MarkedInRange(object)) {
            kept.Add(object);
            link = &object->gch.next;
            continue;
          }
          if (*link != object) {
            break;
          }
          step(object);
        }
        if (index < count) {
          // Not the list the copy describes: walk the rest by its links from the head.
          static long sReported = 0;
          if (++sReported <= 10) {
            scfa::Warnf("lua_GcSweepSkipLive: the survivor copy is out of date, sweeping by the links");
          }
          kept.Finish();
          std::vector<GCObject*> done(shadow.next);
          std::sort(done.begin(), done.end()); // host order: searched, never walked
          kept.Restart();
          link = &g->rootgc;
          for (current = *link; current != nullptr; current = *link) {
            if (std::binary_search(done.begin(), done.end(), current)) {
              kept.Add(current);
              link = &current->gch.next;
            } else {
              step(current);
            }
          }
        } else {
          for (current = *link; current != nullptr; current = *link) { // nothing, normally
            step(current);
          }
        }
      }

      kept.Finish();
      shadow.survivors.swap(shadow.next);
      shadow.epoch = epoch;
      log.g = g; // from here on, this thread logs what is linked into this heap
      log.objects.clear();
    }
  } // namespace sweep_shadow

  /**
   * Added in our engine implementation: in every collection of `g` before its sweep, on any thread. What the sim's
   * serial collections keep doesn't hold after one on another thread, nor on a thread that has become the sim's since.
   */
  void ForgetWhatSerialCollectionsKeep(
    const global_State* const g
  ) noexcept
  {
    static std::atomic<const void*> sSimThread{nullptr}; // tells the threads apart
    const void* const thread = &sweep_shadow::tShadow;
    const bool sim = moho::IsSimThread();
    if (sim ? sSimThread.exchange(thread, std::memory_order_relaxed) != thread : side_marks::Knows(g)) {
      side_marks::Invalidate();
      sweep_shadow::RootListChanged();
    }
  }

  /**
   * The four `sweeplist` calls of `luaC_collectgarbage`, on the sim worker pool when
   * `lua_ParallelSweep` allows (see `parallel_sweep`); serially otherwise.
   */
  void SweepForCollection(
    lua_State* const state
  )
  {
    if (side_marks::sActive) { // Added in our engine implementation: lua_GcSideMarks (a serial collection)
      sweep_boundaries::Forget(state->l_G);
      sweep_shadow::SweepUserdata(state); // the userdata list, with prefetches from its last survivors
      global_State* const g = state->l_G;
      for (int index = 0; index < g->strt.size; ++index) {
        // Each bucket's first string is the walk's first wait: ask for the one 16 buckets on now.
        if (index + 16 < g->strt.size && g->strt.hash[index + 16] != nullptr) {
          __builtin_prefetch(g->strt.hash[index + 16]);
        }
        g->strt.nuse -= side_marks::SweepList(&g->strt.hash[index], state);
      }
      (void)side_marks::SweepList(&g->rootgc1, state);
      if (moho::lua_GcSweepShadow && moho::lua_GcSweepSkipLive) {
        sweep_shadow::SweepRootObjectsSkipLive(state);
        if (moho::lua_GcCheck) { // the survivor copy must be the list, object for object
          std::size_t index = 0;
          bool same = true;
          const std::vector<GCObject*>& survivors = sweep_shadow::tShadow.survivors;
          for (GCObject* object = g->rootgc; object != nullptr; object = object->gch.next, ++index) {
            same = same && index < survivors.size() && survivors[index] == object;
          }
          if (!same || index != survivors.size()) {
            scfa::Warnf(
              "[GCCHECK] lua_GcSweepSkipLive: the list holds %zu objects, the survivor copy %zu, %s",
              index,
              survivors.size(),
              same ? "same prefix" : "different"
            );
          }
        }
      } else if (moho::lua_GcSweepShadow) {
        sweep_shadow::SweepRootObjects<true>(state);
      } else {
        sweep_shadow::Forget(g);
        (void)side_marks::SweepList(&g->rootgc, state);
      }
      return;
    }
    if (moho::IsSimThread()) {
      side_marks::Invalidate(); // Added in our engine implementation: a sweep that doesn't drop lua_GcLeafSkip's bits
    }
    if (parallel_sweep::Enabled() && parallel_sweep::Sweep(state)) {
      sweep_shadow::Forget(state->l_G);
      return;
    }

    sweep_boundaries::Forget(state->l_G); // a serial sweep frees boundary objects
    (void)sweeplist(&state->l_G->rootudata, nullptr, state, 0);
    sweepstrings(state, 0);
    (void)sweeplist(&state->l_G->rootgc1, nullptr, state, 0);
    if (moho::lua_GcSweepShadow) {
      sweep_shadow::SweepRootObjects(state);
    } else {
      sweep_shadow::Forget(state->l_G);
      (void)sweeplist(&state->l_G->rootgc, nullptr, state, 0);
    }
  }
} // namespace

// ---------------------------------------------------------------------------
// Lua state construction.
//
// This block is the bootstrap the prebuilt LuaPlus lib used to own. Everything
// here is defined with C linkage at namespace scope so it displaces the lib's
// copies at link time.
// ---------------------------------------------------------------------------

namespace
{
  /**
   * Added in our engine implementation (#534): the first failed Lua allocation of the process logs what the heap held,
   * so a report from a live game shows which VM and which block sizes filled it.
   */
  void ReportFirstAllocationFailure(
    const lua_State* const state,
    const lu_mem size
  )
  {
#if INTPTR_MAX != INT32_MAX // order/containers-and-sorting#pointers-as-keys-of-a-script
    lua::gArenaRefusals.fetch_add(1u, std::memory_order_relaxed);
#endif
    static std::atomic_flag reported = ATOMIC_FLAG_INIT;
    if (reported.test_and_set(std::memory_order_relaxed)) {
      return;
    }
    const global_State* const globalState = (state != nullptr) ? state->l_G : nullptr;
    scfa::Warnf(
      "Lua allocation of %llu bytes failed; this VM counts %llu bytes in x86 sizes, next collection at %llu",
      static_cast<unsigned long long>(size),
      static_cast<unsigned long long>((globalState != nullptr) ? globalState->nblocks : 0u),
      static_cast<unsigned long long>((globalState != nullptr) ? globalState->GCthreshold : 0u)
    );
#if INTPTR_MAX != INT32_MAX // order/containers-and-sorting#pointers-as-keys-of-a-script
    const lua::ArenaUsage usage = lua::ArenaReadUsage();
    constexpr double kMiB = 1024.0 * 1024.0;
    scfa::Warnf(
      "Lua heap: reserved %.1f MiB, committed %.1f MiB, small-block spans %.1f MiB (%.1f MiB of it free on the "
      "shared lists), free large runs %.1f MiB in %zu",
      static_cast<double>(usage.reservedBytes) / kMiB,
      static_cast<double>(usage.committedBytes) / kMiB,
      static_cast<double>(usage.smallSpanBytes) / kMiB,
      static_cast<double>(usage.smallFreeBytes) / kMiB,
      static_cast<double>(usage.freeRunBytes) / kMiB,
      usage.freeRuns
    );
    // The size classes holding the most spans: spans never leave the class they were carved for.
    // The order only sorts these log lines; nothing in the simulation reads it.
    std::array<std::uint32_t, lua::ArenaUsage::kClasses> order{};
    for (std::uint32_t index = 0; index < order.size(); ++index) {
      order[index] = index;
    }
    constexpr std::size_t kShown = 6;
    std::partial_sort(order.begin(), order.begin() + kShown, order.end(), [&usage](const auto a, const auto b) {
      return usage.classSpans[a] > usage.classSpans[b];
    });
    constexpr double kSpanMiB = 64.0 / 1024.0;
    for (std::size_t rank = 0; rank < kShown && usage.classSpans[order[rank]] != 0u; ++rank) {
      const std::uint32_t sizeClass = order[rank];
      scfa::Warnf(
        "Lua heap: %u-byte blocks hold %.1f MiB of spans, %.1f MiB of it free on the shared lists",
        usage.classBytes[sizeClass],
        static_cast<double>(usage.classSpans[sizeClass]) * kSpanMiB,
        static_cast<double>(usage.classFreeBlocks[sizeClass]) * usage.classBytes[sizeClass] / kMiB
      );
    }
#endif
  }
} // namespace

// luaM_realloc, f_luaopen and lua_open all raise lua_MemError on allocation
// failure. The project compiles with /EHc, under which the compiler assumes an
// extern "C" function never throws and warns (C4297) when one does. The
// assumption is wrong for these three; switching the project to /EHs would
// express that globally, so the suppression is scoped to this block rather than
// papered over per-call.
#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(disable : 4297)
#endif
extern "C" {
/**
 * Both hooks reach the engine's small-block allocator, and both of those are engine code, not CRT.
 */
void* __cdecl realloc_0(void* pblock, std::size_t newsize);
void __cdecl free_crt(void* ptr);

/**
 * Resizes one Lua block on the CRT heap. Only `ptr` and `size` reach the call - the bookkeeping arguments exist for
 * allocator instrumentation this build never installs.
 */
void* __cdecl luaHelper_ReallocFunction(
  void* const ptr,
  [[maybe_unused]] const int oldsize,
  const int size,
  void* const /*data*/,
  const char* const /*allocName*/,
  const unsigned int /*flags*/
)
{
#if INTPTR_MAX == INT32_MAX // order/containers-and-sorting#pointers-as-keys-of-a-script
  return realloc_0(ptr, static_cast<std::size_t>(size));
#else
  return lua::ArenaReallocate(ptr, static_cast<std::size_t>(oldsize), static_cast<std::size_t>(size));
#endif
}

/**
 * Releases one Lua block back to the CRT heap.
 */
void __cdecl luaHelper_FreeFunction(
  void* const ptr,
  const int /*oldsize*/,
  void* const /*data*/
)
{
#if INTPTR_MAX == INT32_MAX // order/containers-and-sorting#pointers-as-keys-of-a-script
  free_crt(ptr);
#else
  lua::ArenaFree(ptr);
#endif
}

/**
 * Allocator hooks and tuning knobs
 */
ReallocFunction luaHelper_Realloc = &luaHelper_ReallocFunction;
FreeFunction luaHelper_Free = &luaHelper_FreeFunction;
void* luaHelper_memData = nullptr;
int lua_minimumnumstrings = 0x1F;
int lua_minimumauxspace = 0;

/**
 * The VM's single allocation choke point. A zero `size` frees, anything else resizes through the global_State's realloc
 * hook, and either way the allocated-byte counter is adjusted by the same delta. Note the counter update runs even on
 * the error paths, not an oversight here. x64 port: the counter moves by `accountedOldSize`/`accountedSize`, the sizes
 * the x86 binary allocated, so collections run at the same points on every build (LuaMemAccounting.h); on x86 they
 * equal `oldsize`/`size`. noexcept(false) is load-bearing: /EHc makes the compiler assume an extern "C" function cannot
 * throw, and this one does.
 */
void* luaM_realloc(
  lua_State* const state,
  void* const block,
  const lu_mem oldsize,
  const lu_mem size,
  const lu_mem accountedOldSize,
  const lu_mem accountedSize
)
{
  // The largest block the allocator will attempt; anything at or above
  // this is reported rather than passed on.
  constexpr lu_mem kMaxBlockSize = 0xFFFFFFFDu;

  void* result = nullptr;

  if (size == 0) {
    if (block == nullptr) {
      return nullptr;
    }

    global_State* const globalState = state->l_G;
    globalState->freeFunc(block, static_cast<int>(oldsize), globalState->memData);
  } else if (size >= kMaxBlockSize) {
    luaG_runerror(state, "memory allocation error: block too big");
    result = block;
  } else {
    global_State* const globalState = state->l_G;
    result = globalState->reallocFunc(
      block, static_cast<int>(oldsize), static_cast<int>(size), globalState->memData, nullptr, state->allocFlags
    );

    if (result == nullptr) {
      ReportFirstAllocationFailure(state, size);
      throw lua_MemError(lua::lua_Error(state, LUA_ERRMEM, "memory is out"));
    }
  }

  if (state != nullptr) {
    state->l_G->nblocks -= accountedOldSize;
    state->l_G->nblocks += accountedSize;
    // FAF instrumentation (SCFA_GPU_PROFILE).
    if (state->l_G == lua::gProfiledAllocations.state && size > oldsize) {
      lua::gProfiledAllocations.blocks += block == nullptr ? 1U : 0U;
      lua::gProfiledAllocations.bytes += size - oldsize;
    }
    // x64 port test mode (plan 4.1a).
    lua::GcEventLogCountRealloc(state->l_G);
  }

  return result;
}

/**
 * Doubles an array's element count (starting from `MINSIZEARRAY` = 4 when it was empty), clamped to `limit`, and
 * reallocates the backing block through `luaM_realloc`.
 */
void* luaM_growaux(
  lua_State* const state,
  void* const block,
  int* const size,
  const int sizeElems,
  const int accountedSizeElems,
  const int limit,
  const char* const what
)
{
  constexpr int kMinSizeArray = 4;

  int newSize = *size * 2;
  if (newSize < kMinSizeArray) {
    newSize = kMinSizeArray;
  } else if (*size >= limit / 2) {
    if (*size >= limit - kMinSizeArray) {
      luaG_runerror(state, what);
    }
    newSize = limit;
  }

  void* const newBlock = luaM_realloc(
    state,
    block,
    static_cast<lu_mem>(sizeElems * *size),
    static_cast<lu_mem>(sizeElems * newSize),
    static_cast<lu_mem>(accountedSizeElems * *size),
    static_cast<lu_mem>(accountedSizeElems * newSize)
  );
  *size = newSize;
  return newBlock;
}

/**
 * Writes each argument to stdout, tab-separated, newline-terminated. Each value is rendered by calling the *global*
 * `tostring` - looked up once up front - so a script that replaces it changes what print produces.
 */
int luaB_print(
  lua_State* const state
)
{
  const int argumentCount = lua_gettop(state);

  lua_pushstring(state, "tostring");
  lua_gettable(state, LUA_GLOBALSINDEX);

  for (int argument = 1; argument <= argumentCount; ++argument) {
    lua_pushvalue(state, -1);
    lua_pushvalue(state, argument);
    lua_call(state, 1, 1);

    const char* const text = lua_tostring(state, -1);
    if (text == nullptr) {
      return luaL_error(state, "`tostring' must return a string to `print'");
    }

    if (argument > 1) {
      std::fputs("\t", stdout);
    }

    std::fputs(text, stdout);
    lua_settop(state, -2);
  }

  std::fputs("\n", stdout);
  return 0;
}

// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Part of LuaObject.cpp, included in front of its namespace.

/**
 * Added in our engine implementation: the locals of dropped coroutines that a function still uses.
 *
 * While a coroutine's frame lives, a local that a function captured is an open upvalue: it stands on the thread's
 * list and points into the thread's stack, and a mark leaves it to the thread. When a collection frees the thread, that
 * list is closed into the heap's objects and swept with them. The function would go on using a freed upvalue, and the
 * upvalue's value was perhaps held by that stack alone.
 *
 * So a mark notes every open upvalue a function names. Of those whose thread it did not reach, the value is marked and
 * what hangs below it, again after the marks of the userdata set aside. At the end they are closed there and then, as
 * marked objects. With no such upvalue nothing is marked, linked or freed differently. lua_GcUpdate does the same, and
 * asks its counts instead of notes (`gc_update::KeepDroppedValues`).
 */
struct NamedUpvalues
{
  /**
   * In an open upvalue's mark byte, only while one mark runs. Meanwhile the marking thread and its pool alone read that
   * byte, and no other test of theirs asks for this bit: 0 or not (an open upvalue has 1 as well), 0x01, 0x11, and the
   * sweeps' 0xF9 afterwards. Saves, keyframes and the crash dump don't read the byte.
   */
  static constexpr lu_byte kNamed = 0x04u;

  std::vector<UpVal*> noted;
  std::vector<lua_State*> dropped; // threads without a mark that have open upvalues, when they were searched
  bool searched = false;

  NamedUpvalues() = default;
  NamedUpvalues(const NamedUpvalues&) = delete;
  NamedUpvalues& operator=(const NamedUpvalues&) = delete;

  /**
   * Nothing has been freed yet: the sweep comes after the mark.
   */
  ~NamedUpvalues()
  {
    for (UpVal* const upvalue : noted) {
      upvalue->marked = static_cast<lu_byte>(upvalue->marked & ~kNamed);
    }
  }

  [[nodiscard]] static bool IsOpen(
    const UpVal* const upvalue
  ) noexcept
  {
    return upvalue->v != &upvalue->value;
  }

  void Note(
    UpVal* const upvalue
  )
  {
    if ((upvalue->marked & kNamed) == 0u) {
      upvalue->marked = static_cast<lu_byte>(upvalue->marked | kNamed);
      noted.push_back(upvalue);
    }
  }

  /**
   * Once a propagation is through: `mark(value)` for each noted upvalue of a thread the sweep will free. True when one
   * of them marked something new. `kept(object)` is the sweep's test.
   */
  template <class Kept, class Mark>
  [[nodiscard]] bool MarkValues(
    const global_State* const g,
    Kept&& kept,
    Mark&& mark
  )
  {
    if (noted.empty()) {
      return false;
    }
    if (!searched) { // later marks only take threads away
      searched = true;
      for (GCObject* object = g->rootgc1; object != nullptr; object = object->gch.next) {
        if (object->gch.tt == LUA_TTHREAD && object->th.openupval != nullptr && !kept(object)) {
          dropped.push_back(&object->th);
        }
      }
    }
    bool any = false;
    for (lua_State* const thread : dropped) {
      if (kept(valtogco(thread))) {
        continue;
      }
      for (GCObject* object = thread->openupval; object != nullptr; object = object->gch.next) {
        if ((object->gch.marked & kNamed) != 0u && mark(*object->uv.v)) {
          any = true;
        }
      }
    }
    return any;
  }

  /**
   * After the last propagation: closes them, and `link(object)` puts each on the heap's list as a marked object.
   * `luaE_freethread` finds only the others.
   */
  template <class Kept, class Link>
  void Close(
    Kept&& kept,
    Link&& link
  )
  {
    for (lua_State* const thread : dropped) {
      if (!kept(valtogco(thread))) {
        CloseOf(thread, [](const GCObject* const object) {
          return (object->gch.marked & kNamed) != 0u;
        }, link);
      }
    }
  }

  /**
   * `luaF_close` for the open upvalues of `thread` that are `wanted`; `link(object)` puts each on its new list.
   */
  template <class Wanted, class Link>
  static void CloseOf(
    lua_State* const thread,
    Wanted&& wanted,
    Link&& link
  )
  {
    for (GCObject** at = &thread->openupval; *at != nullptr;) {
      GCObject* const object = *at;
      if (!wanted(object)) {
        at = &object->gch.next;
        continue;
      }
      *at = object->gch.next;
      object->uv.value = *object->uv.v;
      object->uv.v = &object->uv.value;
      link(object);
    }
  }
};

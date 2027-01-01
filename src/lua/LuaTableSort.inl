// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (lua_FastSort): table.sort's quicksort with direct reads of the array and the
// stack, and with a frame opened here for an order function written in Lua. Included by LuaObject.cpp after
// LuaObjectVm.inl. LuaTableAuxSort (LuaObjectTableMathLib.inl) has the same comparisons, writes and stack slots.

extern "C++" {
namespace table_sort
{
  /**
   * t[n], onto the stack. The frame of table.sort has the table at base[0] and the order function or nil at base[1]. An
   * order function can move the stack and change the table, so both are looked up again for each element.
   */
  [[clang::always_inline]] static inline void Push(
    lua_State* const L,
    const int n
  )
  {
    Table* const table = static_cast<Table*>(L->base[0].value.p);
    *L->top = (n >= 1 && n <= table->sizearray) ? table->array[n - 1] : *luaH_getnum(table, n);
    ++L->top; // luaL_checkstack has made room
  }

  /**
   * t[i] = the value on top, t[j] = the one below; both are popped.
   */
  static inline void Set2(
    lua_State* const L,
    const int i,
    const int j
  )
  {
    for (const int n : {i, j}) {
      Table* const table = static_cast<Table*>(L->base[0].value.p);
      LuaTableWritten(table); // lua_GcCleanLists
      LuaGcBarrierTable(L, table);
      TObject* const slot = (n >= 1 && n <= table->sizearray) ? &table->array[n - 1] : luaH_setnum(L, table, n);
      *slot = L->top[-1];
      --L->top;
    }
  }

  /**
   * What luaD_call does when the called function fails: back to the caller's frame, with the message at `func`.
   */
  static void Unwind(
    lua_State* const L,
    const ptrdiff_t func,
    const ptrdiff_t frame,
    const std::uint16_t nestedCalls,
    const lu_byte allowHook,
    const char* const message
  )
  {
    StkId const errorSlot = L->stack + func;
    luaF_close(L, errorSlot);
    (void)PushLuaStringAtStackSlot(L, errorSlot, message);
    L->ci = L->base_ci + frame;
    L->base = L->ci->base;
    L->nCcalls = nestedCalls;
    L->l_G->allowhook = allowHook;
    (void)luaD_refreshstacklimit(L);
  }

  /**
   * luaD_call(L, func, 1) for a Lua function below its two arguments. What needs more than a frame goes there.
   */
  [[gnu::noinline]] static void CallOrder(
    lua_State* const L,
    StkId const func
  )
  {
    constexpr int kMaxCCalls = 200; // luaD_call's
    Proto* const proto = (func->tt == LUA_TFUNCTION) ? static_cast<GCObject*>(func->value.p)->cl.l.p : nullptr;
    CallInfo* const ci = L->ci + 1;
    if (
      proto == nullptr || proto->is_vararg != 0 || ci == L->end_ci || L->stack_last - L->top <= proto->maxstacksize ||
      L->nCcalls + 1 >= kMaxCCalls || moho::lua_LeanInterpreterCheck || !moho::lua_LeanInterpreter
    ) [[unlikely]] {
      (void)luaD_call(L, func, 1);
      return;
    }

    const ptrdiff_t funcOffset = func - L->stack;
    const ptrdiff_t frame = L->ci - L->base_ci;
    const std::uint16_t nestedCalls = L->nCcalls;
    const lu_byte allowHook = L->l_G->allowhook;
    ++L->nCcalls;
    ci->base = func + 1;
    ci->top = ci->base + proto->maxstacksize;
    ci->savedpc = proto->code;
    ci->tailcalls = 0;
    ci->state = 0;
    ci->pc = nullptr;
    ci->reserved0 = 0;
    ci->reserved1 = 0;
    ci->reserved2 = 0;
    LuaClearSlots(L->top, ci->top);
    L->ci = ci;
    L->base = ci->base;
    L->top = ci->top;
    try {
      luaD_poscall(L, 1, luaV_execute(L));
    } catch (const fa::exception& error) {
      Unwind(L, funcOffset, frame, nestedCalls, allowHook, error.what());
      throw;
    } catch (const std::exception& error) {
      Unwind(L, funcOffset, frame, nestedCalls, allowHook, error.what());
      throw;
    }
    --L->nCcalls;
    luaC_checkGC(L);
  }

  /**
   * LuaSortCompare for two slots at the top of the stack.
   */
  [[clang::always_inline]] static inline bool Less(
    lua_State* const L,
    StkId const left,
    StkId const right
  )
  {
    const TObject* const order = L->base + 1;
    if (order->tt == LUA_TNIL) {
      if (left->tt == LUA_TNUMBER && right->tt == LUA_TNUMBER) {
        return right->value.n > left->value.n;
      }
      return luaV_lessthan(L, left, right) != 0;
    }
    StkId const func = L->top;
    func[0] = *order;
    func[1] = *left;
    func[2] = *right;
    L->top = func + 3;
    CallOrder(L, func);
    --L->top;
    return !LuaIsFalse(L->top);
  }

  /**
   * LuaTableAuxSort, step for step.
   */
  static void Sort(
    lua_State* const L,
    int lower,
    int upper
  )
  {
    while (lower < upper) {
      Push(L, lower);
      Push(L, upper);
      if (Less(L, L->top - 1, L->top - 2)) {
        Set2(L, lower, upper);
      } else {
        L->top -= 2;
      }
      if (upper - lower == 1) {
        break;
      }

      const int middle = (lower + upper) / 2;
      Push(L, middle);
      Push(L, lower);
      if (Less(L, L->top - 2, L->top - 1)) {
        Set2(L, middle, lower);
      } else {
        --L->top;
        Push(L, upper);
        if (Less(L, L->top - 1, L->top - 2)) {
          Set2(L, middle, upper);
        } else {
          L->top -= 2;
        }
      }
      if (upper - lower == 2) {
        break;
      }

      const int pivotSlot = upper - 1;
      Push(L, middle); // the pivot, which stays below what the loop compares
      *L->top = L->top[-1];
      ++L->top;
      Push(L, pivotSlot);
      Set2(L, middle, pivotSlot);

      int i = lower;
      int j = pivotSlot;
      for (;;) {
        Push(L, ++i);
        while (Less(L, L->top - 1, L->top - 2)) {
          if (i > upper) {
            luaL_error(L, "invalid order function for sorting");
          }
          --L->top;
          Push(L, ++i);
        }
        Push(L, --j);
        while (Less(L, L->top - 3, L->top - 1)) {
          if (j < lower) {
            luaL_error(L, "invalid order function for sorting");
          }
          --L->top;
          Push(L, --j);
        }
        if (j < i) {
          break;
        }
        Set2(L, i, j);
      }

      L->top -= 3;
      Push(L, pivotSlot);
      Push(L, i);
      Set2(L, pivotSlot, i);

      const bool rightIsSmaller = i - lower >= upper - i;
      const int recurseLower = rightIsSmaller ? i + 1 : lower;
      const int recurseUpper = rightIsSmaller ? upper : i - 1;
      if (rightIsSmaller) {
        upper = i - 1;
      } else {
        lower = i + 1;
      }
      Sort(L, recurseLower, recurseUpper);
    }
  }
} // namespace table_sort
} // extern "C++"

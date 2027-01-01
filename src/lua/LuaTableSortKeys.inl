// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (lua_SortByKeys): table.sort with an order function that only compares the same
// number of its two arguments, as `return a.Distance < b.Distance`. Included by LuaObject.cpp after LuaTableSort.inl.
//
// The function is read once instead of run for each comparison: where it takes its numbers from, and which way round it
// compares them. Then each element's number is read once, and the quicksort of table.sort runs over the numbers: the
// same comparisons in the same order, so the same table, also for equal numbers and NaN. No script, allocation or
// collection happens between reading the numbers and writing the table, so nothing can change a number meanwhile.
//
// To read what an order function compares, and an element's number once, are ideas of LOUD and Paul Mertens; this is
// our own code for them.

extern "C++" {
namespace table_sort
{
  /**
   * Where an order function takes an argument's number from: the argument itself (no steps), or a field of it, or a
   * field of that one's table, and so on. Each step's name or index is a constant of the function.
   */
  struct KeyPath
  {
    static constexpr int kMostSteps = 4;

    int argument = 0;
    int steps = 0;
    std::array<int, kMostSteps> constants{};

    [[nodiscard]] bool SameSteps(
      const KeyPath& other
    ) const noexcept
    {
      return steps == other.steps && constants == other.constants;
    }
  };

  /**
   * Follows the bytecode of an order function without running it.
   */
  class OrderReader
  {
  public:
    explicit OrderReader(
      const Proto& proto
    ) noexcept
      : mProto(proto)
    {}

    /**
     * True when the function is `key(a) < key(b)`, or with `descending` `key(b) < key(a)`, and nothing else.
     */
    [[nodiscard]] bool Read(
      KeyPath& key,
      bool& descending
    ) noexcept
    {
      if (mProto.is_vararg != 0 || mProto.numparams != 2 || mProto.maxstacksize > kMostRegisters) {
        return false;
      }
      mRegisters[0] = {Holds::Key, {.argument = 0}};
      mRegisters[1] = {Holds::Key, {.argument = 1}};
      for (int pc = 0; pc < mProto.sizecode; ++pc) {
        const Instruction i = lua::joined_ops::Plain(mProto.code[pc]);
        switch (LuaGetOpcode(i)) {
        case kOpMove:
          mRegisters[LuaGetArgA(i)] = mRegisters[LuaGetArgB(i)];
          break;
        case kOpGetTable:
          if (!Step(i)) {
            return false;
          }
          break;
        case kOpLt:
          return Compares(i, pc, key, descending);
        default:
          return false;
        }
      }
      return false;
    }

  private:
    static constexpr int kMostRegisters = 32;

    enum class Holds
    {
      Nothing,
      Key,
      False,
      True,
    };

    struct Register
    {
      Holds holds = Holds::Nothing;
      KeyPath key{};
    };

    [[nodiscard]] bool Step(
      const Instruction i
    ) noexcept
    {
      Register from = mRegisters[LuaGetArgB(i)];
      const int constant = LuaGetArgC(i) - kLuaMaxStack;
      if (from.holds != Holds::Key || from.key.steps == KeyPath::kMostSteps || constant < 0) {
        return false;
      }
      const int tag = mProto.k[constant].tt;
      if (tag != LUA_TSTRING && tag != LUA_TNUMBER) {
        return false;
      }
      from.key.constants[static_cast<std::size_t>(from.key.steps++)] = constant;
      mRegisters[LuaGetArgA(i)] = from;
      return true;
    }

    [[nodiscard]] bool Compares(
      const Instruction i,
      const int pc,
      KeyPath& key,
      bool& descending
    ) const noexcept
    {
      if (LuaGetArgB(i) >= kLuaMaxStack || LuaGetArgC(i) >= kLuaMaxStack) {
        return false;
      }
      const Register& left = mRegisters[LuaGetArgB(i)];
      const Register& right = mRegisters[LuaGetArgC(i)];
      if (
        left.holds != Holds::Key || right.holds != Holds::Key || left.key.argument == right.key.argument ||
        !left.key.SameSteps(right.key)
      ) {
        return false;
      }
      // The jump behind the comparison is taken when the comparison gives what A says, and passed over otherwise.
      const int jumped = pc + 2 + LuaGetArgSBx(mProto.code[pc + 1]);
      const int passed = pc + 2;
      const bool jumpsWhenLess = LuaGetArgA(i) != 0;
      if (!Answers(jumpsWhenLess ? jumped : passed, true) || !Answers(jumpsWhenLess ? passed : jumped, false)) {
        return false;
      }
      key = left.key;
      descending = left.key.argument == 1;
      return true;
    }

    /**
     * True when the function returns exactly `answer` from `pc` on.
     */
    [[nodiscard]] bool Answers(
      int pc,
      const bool answer
    ) const noexcept
    {
      int loaded = -1; // the register of the last boolean, and that boolean
      bool value = false;
      for (int left = mProto.sizecode; left > 0 && pc >= 0 && pc < mProto.sizecode; --left) {
        const Instruction i = lua::joined_ops::Plain(mProto.code[pc]);
        switch (LuaGetOpcode(i)) {
        case kOpLoadBool:
          loaded = LuaGetArgA(i);
          value = LuaGetArgB(i) != 0;
          pc += LuaGetArgC(i) != 0 ? 2 : 1;
          break;
        case kOpJmp:
          pc += 1 + LuaGetArgSBx(i);
          break;
        case kOpReturn:
          return LuaGetArgB(i) == 2 && LuaGetArgA(i) == loaded && value == answer;
        default:
          return false;
        }
      }
      return false;
    }

    const Proto& mProto;
    std::array<Register, kMostRegisters> mRegisters{};
  };

  /**
   * The number that `key` finds from `element`; false where a value on the way is absent or no table, or is `list`
   * itself, whose elements move.
   */
  [[nodiscard]] static inline bool ReadKey(
    const TObject* element,
    const Table* const list,
    const Proto& proto,
    const KeyPath& key,
    float& number
  ) noexcept
  {
    for (int step = 0; step < key.steps; ++step) {
      if (element->tt != LUA_TTABLE || element->value.p == list) {
        return false;
      }
      auto* const table = static_cast<Table*>(element->value.p);
      const TObject* const name = &proto.k[key.constants[static_cast<std::size_t>(step)]];
      element =
        name->tt == LUA_TSTRING ? luaH_getstr(table, static_cast<TString*>(name->value.p)) : luaH_get(table, name);
    }
    if (element->tt != LUA_TNUMBER) { // nil too: an `__index` may stand behind it
      return false;
    }
    number = element->value.n;
    return true;
  }

  /**
   * Asks for the memory of elements that ReadKey comes to soon, as they lie anywhere: the table, then the node of the
   * field with that hash.
   */
  static inline void AskAhead(
    const TObject* const elements,
    const int left,
    const std::uint32_t hash
  ) noexcept
  {
    constexpr int kTables = 12;
    constexpr int kNodes = 6;
    if (left > kTables && elements[kTables].tt == LUA_TTABLE) {
      __builtin_prefetch(static_cast<const void*>(elements[kTables].value.p));
    }
    if (left > kNodes && elements[kNodes].tt == LUA_TTABLE) {
      const auto* const table = static_cast<Table*>(elements[kNodes].value.p);
      __builtin_prefetch(static_cast<const Node*>(table->node) + (hash & LuaHashMask(table)));
    }
  }

  /**
   * An element in the quicksort over numbers: its number, and where in the table it stood.
   */
  struct KeyedElement
  {
    float key;
    std::uint32_t place; // 0-based
  };

  /**
   * What table.sort leaves on the stack above its two arguments, by places in the table. A partition is never the last
   * step: one of its sides has two elements or more, and sorting that side starts with a comparison at base[4].
   */
  struct LeftOnStack
  {
    std::uint32_t second = 0; // base[2] and base[3]
    std::uint32_t third = 0;
    std::array<std::uint32_t, 2> beforePivot{}; // the last comparison called at base[4], and the last at base[5]
    std::array<std::uint32_t, 2> behindPivot{};
  };

  /**
   * LuaTableAuxSort over the numbers, step for step. The first element is `items[1]`.
   *
   * The two inner loops need no check of their limits: the pivot stands at `pivotSlot` and isn't less than itself, and
   * the first element isn't greater than the pivot after the median of three, whichever of them is NaN.
   */
  static void SortKeys(
    KeyedElement* const items,
    int lower,
    int upper,
    LeftOnStack& left
  )
  {
    const auto less = [](const KeyedElement& a, const KeyedElement& b) {
      return b.key > a.key;
    };
    const auto compared = [&left, less](const KeyedElement& a, const KeyedElement& b) { // called at base[4]
      left.beforePivot = {a.place, b.place};
      return less(a, b);
    };
    while (lower < upper) {
      left.second = items[lower].place;
      left.third = items[upper].place;
      if (compared(items[upper], items[lower])) {
        std::swap(items[lower], items[upper]);
      }
      if (upper - lower == 1) {
        break;
      }

      const int middle = (lower + upper) / 2;
      left.second = items[middle].place;
      left.third = items[lower].place;
      if (compared(items[middle], items[lower])) {
        std::swap(items[middle], items[lower]);
      } else {
        left.third = items[upper].place;
        if (compared(items[upper], items[middle])) {
          std::swap(items[middle], items[upper]);
        }
      }
      if (upper - lower == 2) {
        break;
      }

      const int pivotSlot = upper - 1;
      const KeyedElement pivot = items[middle];
      std::swap(items[middle], items[pivotSlot]);
      int i = lower;
      int j = pivotSlot;
      for (;;) {
        while (less(items[++i], pivot)) {}
        while (less(pivot, items[--j])) {}
        if (j < i) {
          break;
        }
        std::swap(items[i], items[j]);
      }
      left.behindPivot = {pivot.place, items[j].place};
      std::swap(items[pivotSlot], items[i]);

      const bool rightIsSmaller = i - lower >= upper - i;
      const int recurseLower = rightIsSmaller ? i + 1 : lower;
      const int recurseUpper = rightIsSmaller ? upper : i - 1;
      if (rightIsSmaller) {
        upper = i - 1;
      } else {
        lower = i + 1;
      }
      SortKeys(items, recurseLower, recurseUpper, left);
    }
  }

  /**
   * Sorts all of t[1..count] by its numbers, or changes nothing and returns false.
   */
  [[nodiscard]] static bool SortByKeys(
    lua_State* const L,
    const int count
  )
  {
    constexpr int kFewest = 8;        // with fewer, the two real comparisons below are most of all of them
    constexpr int kMostCCalls = 200;  // luaD_call's
    constexpr int kLastFrame = 5 + 3; // the order function and its arguments at base[5]
    const TObject* const order = L->base + 1;
    Table* const list = static_cast<Table*>(L->base[0].value.p);
    if (
      count < kFewest || count > list->sizearray || order->tt != LUA_TFUNCTION || L->l_G->hookmask != 0 ||
      LuaGcThresholdReached(L->l_G) || moho::lua_LeanInterpreterCheck || !moho::lua_LeanInterpreter
    ) {
      return false;
    }
    const Proto& proto = *static_cast<GCObject*>(order->value.p)->cl.l.p;
    KeyPath key;
    bool descending = false;
    if (
      L->ci + 1 == L->end_ci || L->stack_last - (L->base + kLastFrame) <= proto.maxstacksize ||
      L->nCcalls + 1 >= kMostCCalls || !OrderReader(proto).Read(key, descending)
    ) {
      return false;
    }

    // Nothing here sorts again before the end, so a thread needs one of each.
    static thread_local std::vector<KeyedElement> items;
    static thread_local std::vector<TObject> copied;
    items.resize(static_cast<std::size_t>(count) + 1u); // from 1 on, as the table
    const TObject* const field = key.steps != 0 ? &proto.k[key.constants[0]] : nullptr;
    const std::uint32_t hash = field != nullptr && field->tt == LUA_TSTRING
      ? static_cast<std::uint32_t>(static_cast<const TString*>(field->value.p)->hash)
      : 0u;
    for (int n = 0; n < count; ++n) {
      if (field != nullptr) {
        AskAhead(&list->array[n], count - n, hash);
      }
      float number = 0.0f;
      if (!ReadKey(&list->array[n], list, proto, key, number)) {
        return false;
      }
      items[static_cast<std::size_t>(n) + 1u] = {descending ? -number : number, static_cast<std::uint32_t>(n)};
    }
    copied.assign(&list->array[0], &list->array[0] + count);
    const TObject* const elements = copied.data();

    LeftOnStack left;
    SortKeys(items.data(), 1, count, left);

    moho::gLuaSortsByKeys.fetch_add(1u, std::memory_order_relaxed);
    LuaTableWritten(list); // lua_GcCleanLists
    LuaGcBarrierTable(L, list);
    for (int n = 0; n < count; ++n) {
      list->array[n] = elements[items[static_cast<std::size_t>(n) + 1u].place];
    }

    // A collection keeps what it finds in the slots above, so they get what the calls would have left there: the last
    // comparison of each place runs. It only reads.
    const auto run = [L, elements](const int at, const std::array<std::uint32_t, 2>& arguments) {
      StkId const func = L->base + at;
      func[0] = L->base[1];
      func[1] = elements[arguments[0]];
      func[2] = elements[arguments[1]];
      L->top = func + 3;
      CallOrder(L, func);
    };
    run(5, left.behindPivot);
    run(4, left.beforePivot);
    L->base[2] = elements[left.second];
    L->base[3] = elements[left.third];
    L->top = L->base + 2;
    return true;
  }
} // namespace table_sort

static void LuaTableFastSort(
  lua_State* const state,
  const int count
)
{
  if (!moho::lua_SortByKeys || !table_sort::SortByKeys(state, count)) {
    table_sort::Sort(state, 1, count);
  }
}
} // extern "C++"

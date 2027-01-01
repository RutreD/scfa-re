// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Part of LuaObject.cpp, included there: the table and math libraries (ltablib, lmathlib).

/**
 * table.concat(t, sep, i, j) - joins t[i..j] with sep, defaulting to the
 * whole array part and an empty separator.
 */
int LuaTableConcat(
  lua_State* const state
)
{
  std::size_t separatorLength = 0;
  const char* const separator = luaL_optlstring(state, 2, "", &separatorLength);
  int first = fa::TruncateToInt(luaL_optnumber(state, 3, 1.0));
  int last = fa::TruncateToInt(luaL_optnumber(state, 4, 0.0));

  luaL_checktype(state, 1, LUA_TTABLE);
  if (last == 0) {
    last = luaL_getn(state, 1);
  }

  luaL_Buffer buffer;
  luaL_buffinit(state, &buffer);
  for (; first <= last; ++first) {
    lua_rawgeti(state, 1, first);
    if (lua_isstring(state, -1) == 0) {
      luaL_argerror(state, 1, "table contains non-strings");
    }
    luaL_addvalue(&buffer);
    if (first != last) {
      luaL_addlstring(&buffer, separator, separatorLength);
    }
  }

  luaL_pushresult(&buffer);
  return 1;
}

/**
 * Compares two stack slots the way the sort was asked to: through the comparator parked at index 2 when there is one,
 * and with lua_lessthan when index 2 is nil.
 */
[[nodiscard]] bool LuaSortCompare(
  lua_State* const state,
  const int leftIndex,
  const int rightIndex
)
{
  if (lua_type(state, 2) == LUA_TNIL) {
    return lua_lessthan(state, leftIndex, rightIndex) != 0;
  }

  lua_pushvalue(state, 2);
  lua_pushvalue(state, leftIndex < 0 ? leftIndex - 1 : leftIndex);
  lua_pushvalue(state, rightIndex < 0 ? rightIndex - 2 : rightIndex);
  LuaCallUnprotected(state, 2, 1);
  const bool result = lua_toboolean(state, -1) != 0;
  lua_settop(state, -2);
  return result;
}

/**
 * Writes the two values on top of the stack into t[i] and t[j].
 */
void LuaSortSet2(
  lua_State* const state,
  const int i,
  const int j
)
{
  lua_rawseti(state, 1, i);
  lua_rawseti(state, 1, j);
}

/**
 * Quicksort over t[l..u]: orders the ends, medians the middle into u-1 as the pivot, partitions around it, then
 * recurses into the smaller half and loops on the larger one.
 */
void LuaTableAuxSort(
  lua_State* const state,
  int lower,
  int upper
)
{
  while (lower < upper) {
    lua_rawgeti(state, 1, lower);
    lua_rawgeti(state, 1, upper);
    if (LuaSortCompare(state, -1, -2)) {
      LuaSortSet2(state, lower, upper);
    } else {
      lua_settop(state, -3);
    }

    if (upper - lower == 1) {
      break;
    }

    const int middle = (lower + upper) / 2;
    lua_rawgeti(state, 1, middle);
    lua_rawgeti(state, 1, lower);
    if (LuaSortCompare(state, -2, -1)) {
      LuaSortSet2(state, middle, lower);
    } else {
      lua_settop(state, -2);
      lua_rawgeti(state, 1, upper);
      if (LuaSortCompare(state, -1, -2)) {
        LuaSortSet2(state, middle, upper);
      } else {
        lua_settop(state, -3);
      }
    }

    if (upper - lower == 2) {
      break;
    }

    lua_rawgeti(state, 1, middle);
    lua_pushvalue(state, -1);
    const int pivotSlot = upper - 1;
    lua_rawgeti(state, 1, pivotSlot);
    LuaSortSet2(state, middle, pivotSlot);

    int i = lower;
    int j = pivotSlot;
    for (;;) {
      lua_rawgeti(state, 1, ++i);
      while (LuaSortCompare(state, -1, -2)) {
        if (i > upper) {
          luaL_error(state, "invalid order function for sorting");
        }
        lua_settop(state, -2);
        lua_rawgeti(state, 1, ++i);
      }

      lua_rawgeti(state, 1, --j);
      while (LuaSortCompare(state, -3, -1)) {
        if (j < lower) {
          luaL_error(state, "invalid order function for sorting");
        }
        lua_settop(state, -2);
        lua_rawgeti(state, 1, --j);
      }

      if (j < i) {
        break;
      }
      LuaSortSet2(state, i, j);
    }

    lua_settop(state, -4);
    lua_rawgeti(state, 1, pivotSlot);
    lua_rawgeti(state, 1, i);
    LuaSortSet2(state, pivotSlot, i);

    int recurseLower = 0;
    int recurseUpper = 0;
    if (i - lower >= upper - i) {
      recurseLower = i + 1;
      recurseUpper = upper;
      upper = i - 1;
    } else {
      recurseLower = lower;
      recurseUpper = i - 1;
      lower = i + 1;
    }
    LuaTableAuxSort(state, recurseLower, recurseUpper);
  }
}

/**
 * table.sort(t [, comp]). Note there is no type check on the comparator: the fork accepts any callable and
 * LuaSortCompare only asks whether index 2 is nil.
 */
int LuaTableSort(
  lua_State* const state
)
{
  luaL_checktype(state, 1, LUA_TTABLE);
  const int count = luaL_getn(state, 1);
  luaL_checkstack(state, 40, "");
  lua_settop(state, 2);
  if (moho::lua_FastSort) {
    LuaTableFastSort(state, count);
  } else {
    LuaTableAuxSort(state, 1, count);
  }
  return 0;
}

/**
 * The "table" library registration array, terminated by the null row. This
 * table is the source-level invocation for every function in it.
 */
const luaL_reg kLuaTableLibrary[] = {
  {"concat", &LuaTableConcat},
  {"foreach", &LuaTableForEach},
  {"foreachi", &LuaTableForEachIndexed},
  {"getn", &LuaTableGetN},
  {"setn", &LuaTableSetN},
  {"sort", &LuaTableSort},
  {"insert", &LuaTableInsert},
  {"remove", &LuaTableRemove},
  {nullptr, nullptr}
};

/**
 * table.getsize(t): counts the non-nil values in the array part and in the hash part, pushed as a number; 0 when
 * argument 1 is missing or not a table.
 */
int LuaTableGetSize(
  lua_State* const state
)
{
  lua_Number size = 0.0f;
  const TObject* const argument = state->base;
  if (argument < state->top && argument->tt == LUA_TTABLE) {
    const Table* const table = static_cast<const Table*>(argument->value.p);
    const auto isPresent = [](const TObject& value) {
      return value.tt != LUA_TNIL;
    };

    int count = 0;
    if (table->lsizenode != 0) {
      const Node* const nodes = table->node;
      count += static_cast<int>(std::count_if(nodes, nodes + (1 << table->lsizenode), [&](const Node& node) {
        return isPresent(node.i_val);
      }));
    }
    count +=
      static_cast<int>(std::count_if(static_cast<TObject*>(table->array), table->array + table->sizearray, isPresent));
    size = static_cast<lua_Number>(count);
  }

  lua_pushnumber(state, size);
  return 1;
}

/**
 * table.empty(t): true unless the hash part (walked only when `lsizenode != 0`) or the array part holds a non-nil
 * value; also true when argument 1 is missing or not a table.
 */
int LuaTableEmpty(
  lua_State* const state
)
{
  bool isEmpty = true;
  const TObject* const argument = state->base;
  if (argument < state->top && argument->tt == LUA_TTABLE) {
    const Table* const table = static_cast<const Table*>(argument->value.p);
    const auto isPresent = [](const TObject& value) {
      return value.tt != LUA_TNIL;
    };

    if (table->lsizenode != 0) {
      const Node* const nodes = table->node;
      isEmpty = std::none_of(nodes, nodes + (1 << table->lsizenode), [&](const Node& node) {
        return isPresent(node.i_val);
      });
    }
    if (isEmpty) {
      isEmpty = std::none_of(static_cast<TObject*>(table->array), table->array + table->sizearray, isPresent);
    }
  }

  lua_pushboolean(state, isEmpty ? 1 : 0);
  return 1;
}

/**
 * table.unpack(t [, i [, j]]): pushes t[i]..t[j] raw, i defaulting to 1 and j to lua_getn(t) (both truncated from
 * lua_Number), and returns the count; nothing when i > j.
 */
int LuaTableUnpack(
  lua_State* const state
)
{
  luaL_checktype(state, 1, LUA_TTABLE);
  const int length = lua_getn(state, 1);
  // Not fa::TruncateToInt: from the original's 0x80000000 this would unpack 2^31 entries.
  int index = static_cast<int>(luaL_optnumber(state, 2, 1.0f));
  const int last = fa::TruncateToInt(luaL_optnumber(state, 3, static_cast<lua_Number>(length)));
  if (last < index) {
    return 0;
  }

  // The span of two ints: a wrapped count would pass the stack check below and write past the stack.
  const std::int64_t span = static_cast<std::int64_t>(last) - index + 1;
  const int count = static_cast<int>(std::min<std::int64_t>(span, std::numeric_limits<int>::max() / 2));
  luaL_checkstack(state, count, "too many results to unpack");
  for (; index <= last; ++index) {
    lua_rawgeti(state, 1, index);
  }
  return count;
}

/**
 * Builds a new table presized to `source`'s array size and `1 << lsizenode`, records it in `visited` under `source`,
 * then copies every entry in iteration order.
 */
LuaObject DeepCopyLuaTable(
  const LuaObject& source,
  LuaObject& visited
)
{
  Ensure(source.m_state != nullptr, "m_state");
  Ensure(source.IsTable(), "IsTable()");

  const Table* const sourceTable = static_cast<const Table*>(source.m_object.value.p);
  LuaObject copy;
  copy.AssignNewTable(source.m_state, sourceTable->sizearray, static_cast<std::uint32_t>(1u << sourceTable->lsizenode));
  visited.SetObject(source, copy);

  for (LuaTableIterator it(source, 1); it; it.Next()) {
    const LuaObject key = it.GetKey();
    const LuaObject value = it.GetValue();

    const LuaObject alreadyCopied = visited.GetByObject(value);
    if (!alreadyCopied.IsNil()) {
      copy.SetObject(key, alreadyCopied);
      continue;
    }

    Ensure(value.m_state != nullptr, "m_state");
    const LuaObject copiedValue = value.IsTable() ? DeepCopyLuaTable(value, visited) : LuaObject(value);
    copy.SetObject(key, copiedValue);
  }

  return copy;
}

/**
 * Deep-copies a table through a fresh `visited` table (so shared and cyclic
 * sub-tables keep their topology); any other value is returned as is.
 */
LuaObject DeepCopyLuaObject(
  const LuaObject& source
)
{
  Ensure(source.m_state != nullptr, "m_state");
  if (!source.IsTable()) {
    return source;
  }

  LuaObject visited;
  visited.AssignNewTable(source.m_state, 0, 0u);
  return DeepCopyLuaTable(source, visited);
}

/**
 * table.clone(v): pushes a deep copy of argument 1.
 */
int LuaTableClone(
  lua_State* const state
)
{
  const LuaObject source(state->stateUserData, 1);
  const LuaObject copy = DeepCopyLuaObject(source);
  copy.PushStack(state);
  return 1;
}

/**
 * The four rows FAF adds to the "table" library, in image order.
 */
const luaL_reg kFafTableLibraryExtensions[] = {
  {"getsize", &LuaTableGetSize},
  {"empty", &LuaTableEmpty},
  {"unpack", &LuaTableUnpack},
  {"clone", &LuaTableClone},
  {nullptr, nullptr}
};

/**
 * Opens the "table" library. The vendored library did export its own copy, compiled against stock tag numbering - it is
 * no longer linked as of 2026-09-23, but the rename stands on the linkage argument alone.
 */
int LuaOpenTable(
  lua_State* const state
)
{
  luaL_openlib(state, "table", kLuaTableLibrary, 0);
  luaL_openlib(state, "table", kFafTableLibraryExtensions, 0);
  return 1;
}

/**
 * Opens the "string" library and then makes that same table the default metatable for every string value, which is what
 * lets `("x"):upper()` and `s:sub(1,2)` resolve without a per-string metatable.
 */
int LuaOpenString(
  lua_State* const state
)
{
  luaL_openlib(state, "string", kLuaStringLibrary, 0);
  lua_pushstring(state, "string");
  lua_gettable(state, LUA_GLOBALSINDEX);
  lua_setdefaultmetatable(state, LUA_TSTRING);
  return 1;
}

/**
 * Bridges one Lua numeric value into `frexp` mantissa/exponent extraction
 * and returns the mantissa lane as `double`.
 */
double LuaFrexpMantissaBridgeA(
  const lua_Number value,
  int* const exponentOut
)
{
  if (exponentOut == nullptr) {
    errno = EINVAL;
    return 0.0;
  }

  return fa::frexp(static_cast<double>(value), exponentOut);
}

/**
 * Bridges one Lua numeric value plus exponent lane into `ldexp`.
 */
double LuaLdexpBridgeA(
  const lua_Number value,
  const int exponent
)
{
  return std::ldexp(static_cast<double>(value), exponent);
}

/**
 * Secondary dispatch lane into the Lua `frexp` bridge helper.
 */
double LuaFrexpMantissaBridgeB(
  const lua_Number value,
  int* const exponentOut
)
{
  return LuaFrexpMantissaBridgeA(value, exponentOut);
}

/**
 * Secondary dispatch lane into the Lua `ldexp` bridge helper.
 */
double LuaLdexpBridgeB(
  const lua_Number value,
  const int exponent
)
{
  return LuaLdexpBridgeA(value, exponent);
}

/**
 * Promotes one Lua numeric value to `double`, applies `ceil`, and returns
 * the x87-compatible double-precision result lane.
 */
double LuaCeilBridge(
  const lua_Number value
)
{
  return std::ceil(static_cast<double>(value));
}

/**
 * Computes `abs(arg1)` after Lua numeric argument validation and pushes
 * one Lua numeric result.
 */
int math_abs(
  lua_State* const state
)
{
  const lua_Number value = luaL_checknumber(state, 1);
  lua_pushnumber(state, static_cast<lua_Number>(platform::Abs(static_cast<double>(value))));
  return 1;
}

/**
 * Computes `sin(arg1)` after Lua numeric argument validation and pushes one Lua numeric result. DETERMINISM NOTE, whose
 * low-order bits are implementation defined rather than IEEE-specified, and which differ between AMD and Intel.
 */
int math_sin(
  lua_State* const state
)
{
  const lua_Number value = luaL_checknumber(state, 1);
  lua_pushnumber(state, static_cast<lua_Number>(fa::sinf(value)));
  return 1;
}

/**
 * Computes `cos(arg1)` after Lua numeric argument validation and pushes
 * one Lua numeric result.
 */
int math_cos(
  lua_State* const state
)
{
  const lua_Number value = luaL_checknumber(state, 1);
  lua_pushnumber(state, static_cast<lua_Number>(fa::cosf(value)));
  return 1;
}

/**
 * Computes `tan(arg1)` after Lua numeric argument validation and pushes
 * one Lua numeric result.
 */
int math_tan(
  lua_State* const state
)
{
  const lua_Number value = luaL_checknumber(state, 1);
  lua_pushnumber(state, static_cast<lua_Number>(fa::tanf(value)));
  return 1;
}

/**
 * Computes `acos(arg1)` after Lua numeric argument validation and pushes
 * one Lua numeric result.
 */
int math_acos(
  lua_State* const state
)
{
  const lua_Number value = luaL_checknumber(state, 1);
  lua_pushnumber(state, fa::acosf(value));
  return 1;
}

/**
 * Computes `atan(arg1)` (x87 `fpatan` lane with denominator `1.0`) and
 * pushes one Lua numeric result.
 */
int math_atan(
  lua_State* const state
)
{
  const lua_Number value = luaL_checknumber(state, 1);
  lua_pushnumber(state, static_cast<lua_Number>(fa::atanf(value)));
  return 1;
}

/**
 * Computes `atan2(arg1, arg2)` with Lua numeric argument validation and
 * pushes one Lua numeric result.
 */
int math_atan2(
  lua_State* const state
)
{
  const lua_Number numerator = luaL_checknumber(state, 1);
  const lua_Number denominator = luaL_checknumber(state, 2);
  lua_pushnumber(state, static_cast<lua_Number>(fa::atan2f(numerator, denominator)));
  return 1;
}

/**
 * Computes `ceil(arg1)` with Lua numeric argument validation and pushes one
 * resulting Lua number.
 */
int math_ceil(
  lua_State* const state
)
{
  const lua_Number value = luaL_checknumber(state, 1);
  lua_pushnumber(state, static_cast<lua_Number>(LuaCeilBridge(value)));
  return 1;
}

/**
 * Computes `floor(arg1)` with Lua numeric argument validation and pushes
 * one resulting Lua number.
 */
int math_floor(
  lua_State* const state
)
{
  const lua_Number value = luaL_checknumber(state, 1);
  lua_pushnumber(state, static_cast<lua_Number>(std::floor(static_cast<double>(value))));
  return 1;
}

/**
 * Computes `fmod(arg1, arg2)` with Lua numeric argument checks and pushes
 * one Lua numeric result.
 */
int math_mod(
  lua_State* const state
)
{
  const lua_Number left = luaL_checknumber(state, 1);
  const lua_Number right = luaL_checknumber(state, 2);
  // The MSVC8 CRT `fmod`, which returns +0 for a -0 dividend where the current
  // CRT keeps -0.
  lua_pushnumber(state, static_cast<lua_Number>(fa::fmod(static_cast<double>(left), static_cast<double>(right))));
  return 1;
}

/**
 * Computes `sqrt(arg1)` with Lua numeric argument validation and pushes
 * one Lua numeric result.
 */
int math_sqrt(
  lua_State* const state
)
{
  const lua_Number value = luaL_checknumber(state, 1);
  lua_pushnumber(state, static_cast<lua_Number>(std::sqrt(static_cast<double>(value))));
  return 1;
}

/**
 * Computes `pow(arg1, arg2)` with Lua numeric argument checks and pushes
 * one Lua numeric result.
 */
int math_pow(
  lua_State* const state
)
{
  const lua_Number base = luaL_checknumber(state, 1);
  const lua_Number exponent = luaL_checknumber(state, 2);
  lua_pushnumber(state, static_cast<lua_Number>(fa::pow(static_cast<double>(base), static_cast<double>(exponent))));
  return 1;
}

/**
 * Computes natural logarithm for arg-1 (`ln`) and pushes one Lua numeric
 * result.
 */
int math_log(
  lua_State* const state
)
{
  const lua_Number value = luaL_checknumber(state, 1);
  lua_pushnumber(state, static_cast<lua_Number>(fa::IntrinsicLn(value))); // fldln2; fyl2x
  return 1;
}

/**
 * Computes base-10 logarithm for arg-1 and pushes one Lua numeric result.
 */
int math_log10(
  lua_State* const state
)
{
  const lua_Number value = luaL_checknumber(state, 1);
  lua_pushnumber(state, static_cast<lua_Number>(fa::IntrinsicLog10(value))); // fldlg2; fyl2x
  return 1;
}

/**
 * Computes exponential (`e^arg1`) and pushes one Lua numeric result.
 */
int math_exp(
  lua_State* const state
)
{
  const lua_Number value = luaL_checknumber(state, 1);
  lua_pushnumber(state, static_cast<lua_Number>(fa::IntrinsicExp(value))); // f2xm1/fscale expansion
  return 1;
}

/**
 * Converts radians (arg-1) to degrees and pushes one Lua numeric result.
 */
int math_deg(
  lua_State* const state
)
{
  const lua_Number value = luaL_checknumber(state, 1);
  // `fmul dword ptr` on the x87 stack: a product in the denormal range rounds
  // twice, unlike one SSE multiply.
  lua_pushnumber(state, fa::MultiplyX87(value, 57.29578f));
  return 1;
}

/**
 * Converts degrees (arg-1) to radians and pushes one Lua numeric result.
 */
int math_rad(
  lua_State* const state
)
{
  const lua_Number value = luaL_checknumber(state, 1);
  lua_pushnumber(state, fa::MultiplyX87(value, 0.017453292f));
  return 1;
}

/**
 * Computes `frexp(arg1, &exp)` and pushes both mantissa and exponent as Lua
 * numeric results.
 */
int math_frexp(
  lua_State* const state
)
{
  int exponent = 0;
  const lua_Number value = luaL_checknumber(state, 1);
  const lua_Number mantissa = static_cast<lua_Number>(LuaFrexpMantissaBridgeB(value, &exponent));
  lua_pushnumber(state, mantissa);
  lua_pushnumber(state, static_cast<lua_Number>(exponent));
  return 2;
}

/**
 * Computes `ldexp(arg1, int(arg2))` with Lua numeric argument checks and
 * returns the result as one Lua number.
 */
int math_ldexp(
  lua_State* const state
)
{
  const int exponent = fa::TruncateToInt(luaL_checknumber(state, 2));
  const lua_Number value = luaL_checknumber(state, 1);
  lua_pushnumber(state, static_cast<lua_Number>(LuaLdexpBridgeB(value, exponent)));
  return 1;
}

/**
 * Returns the minimum numeric value across all Lua arguments.
 */
int math_min(
  lua_State* const state
)
{
  const int valueCount = lua_gettop(state);
  lua_Number currentMinimum = luaL_checknumber(state, 1);

  for (int index = 2; index <= valueCount; ++index) {
    const lua_Number value = luaL_checknumber(state, index);
    if (currentMinimum > value) {
      currentMinimum = value;
    }
  }

  lua_pushnumber(state, currentMinimum);
  return 1;
}

/**
 * Returns the maximum numeric value across all Lua arguments.
 */
int math_max(
  lua_State* const state
)
{
  const int valueCount = lua_gettop(state);
  lua_Number currentMaximum = luaL_checknumber(state, 1);

  for (int index = 2; index <= valueCount; ++index) {
    const lua_Number value = luaL_checknumber(state, index);
    if (value > currentMaximum) {
      currentMaximum = value;
    }
  }

  lua_pushnumber(state, currentMaximum);
  return 1;
}

/**
 * Where math.random is on this thread. Windows' rand starts each thread from 1.
 */
thread_local std::uint32_t sRandomState = 1u;

/**
 * The next number of Windows' rand, on every system: 0 to 0x7FFF.
 */
[[nodiscard]] int NextRandom() noexcept
{
  sRandomState = sRandomState * 214013u + 2531011u;
  return static_cast<int>((sRandomState >> 16u) & 0x7FFFu);
}

/**
 * Reads one numeric seed argument, truncates it to integer seed lane, and
 * starts the numbers of math.random from it.
 */
int math_randomseed(
  lua_State* const state
)
{
  // `fistp qword` (truncating), low dword kept - so negative and >= 2^32 seeds
  // wrap modulo 2^32 rather than hitting a float-to-unsigned conversion that is
  // undefined for them, and NaN, infinities and values beyond int64 seed 0 (the
  // integer indefinite's low dword).
  const auto seed = static_cast<unsigned int>(fa::TruncateToInt64(luaL_checknumber(state, 1)));
  sRandomState = seed;
  return 0;
}

/**
 * Computes `asin(arg1)` after Lua numeric argument validation and pushes
 * one Lua numeric result.
 */
int math_asin(
  lua_State* const state
)
{
  const lua_Number value = luaL_checknumber(state, 1);
  // `_CIasin` with the float on the x87 stack.
  lua_pushnumber(state, fa::AsinfX87(value));
  return 1;
}

/**
 * The scale the engine applies to NextRandom() to reach [0,1).
 *
 * This is 0x38000100, which is NOT 1/32768 (that would be 0x38000000) - the
 * fork's constant is a hair larger. Kept bit-exact rather than "corrected",
 * because `math.random` feeds simulation code and any drift here desyncs.
 */
constexpr float kLuaRandomScale = 3.0518509447574615e-05f;

/**
 * Lua's three-form `math.random`: no argument yields the raw [0,1) sample, one argument `u` yields an integer in [1,u],
 * and two arguments `l,u` yield an integer in [l,u].
 *
 * GUARDED(sim-parity): the simulation draws from its own random numbers.
 * - **Place:** https://github.com/Draiget/scfa-re/blob/master/docs/platforms/math/math-library.md#random-numbers
 * - **Differs:** each system's rand has its own sequence, so this function has that of Windows. It starts anew on each
 *   thread and is in no saved game.
 * - **Right:** the simulation's stream, which is saved and compared.
 * - **Use:** Random in a script. The game's own lua/system/config.lua puts it in the place of math.random. In the
 *   engine CRandomStream.
 * - **Never:** std::rand, std::random_device; math.random in a state of the simulation that did not load that file.
 * - **Test:** LuaMathLib.RandomHasTheSequenceOfWindows
 */
int math_random(
  lua_State* const state
)
{
  const float sample = static_cast<float>(NextRandom() % 0x7FFF) * kLuaRandomScale;

  const int argumentCount = lua_gettop(state);
  if (argumentCount == 0) {
    lua_pushnumber(state, sample);
    return 1;
  }

  if (argumentCount == 1) {
    const int upper = fa::TruncateToInt(luaL_checknumber(state, 1));
    if (upper < 1) {
      luaL_argerror(state, 1, "interval is empty");
    }
    const float scaled = fa::MultiplyIntegerX87(upper, sample);
    const float picked = std::floor(scaled);
    lua_pushnumber(state, picked + 1.0f);
    return 1;
  }

  if (argumentCount != 2) {
    luaL_error(state, "wrong number of arguments");
  }

  const int lower = fa::TruncateToInt(luaL_checknumber(state, 1));
  const int upper = fa::TruncateToInt(luaL_checknumber(state, 2));
  if (lower > upper) {
    luaL_argerror(state, 2, "interval is empty");
  }
  const auto span =
    static_cast<std::int32_t>(static_cast<std::uint32_t>(upper) - static_cast<std::uint32_t>(lower) + 1u);
  const float scaled = fa::MultiplyIntegerX87(span, sample);
  const float picked = std::floor(scaled);
  // `fiadd lower` adds the exact integer and rounds once to single.
  lua_pushnumber(state, static_cast<float>(static_cast<double>(picked) + static_cast<double>(lower)));
  return 1;
}

/**
 * The `math` library registration table.
 */
const luaL_reg kLuaMathLib[] = {
  {"abs", math_abs},     {"sin", math_sin},     {"cos", math_cos},       {"tan", math_tan},
  {"asin", math_asin},   {"acos", math_acos},   {"atan", math_atan},     {"atan2", math_atan2},
  {"ceil", math_ceil},   {"floor", math_floor}, {"mod", math_mod},       {"frexp", math_frexp},
  {"ldexp", math_ldexp}, {"sqrt", math_sqrt},   {"min", math_min},       {"max", math_max},
  {"log", math_log},     {"log10", math_log10}, {"exp", math_exp},       {"deg", math_deg},
  {"pow", math_pow},     {"rad", math_rad},     {"random", math_random}, {"randomseed", math_randomseed},
  {nullptr, nullptr},
};

/**
 * Registers the `math` library, then adds two entries the registration table cannot express: the `pi` constant, and
 * `__pow` installed into the *globals* table rather than into `math`, which is what makes the `^` operator work.
 */
int LuaOpenMath(
  lua_State* const state
)
{
  luaL_openlib(state, "math", kLuaMathLib, 0);

  lua_pushlstring(state, "pi", 2u);
  lua_pushnumber(state, 3.1415927410125732f);
  lua_settable(state, -3);

  lua_pushlstring(state, "__pow", 5u);
  lua_pushcclosure(state, math_pow, 0);
  lua_settable(state, LUA_GLOBALSINDEX);
  return 1;
}

/**
 * Raises a Lua error from arg-1 and optionally prefixes source/line
 * context using arg-2 stack level.
 */
int luaB_error(
  lua_State* const state
)
{
  const int level = fa::TruncateToInt(luaL_optnumber(state, 2, 1.0f));
  luaL_checkany(state, 1);
  if (lua_isstring(state, 1) != 0 && level != 0) {
    luaL_where(state, level);
    lua_pushvalue(state, 1);
    lua_concat(state, 2);
    return lua_error(state);
  }

  lua_pushvalue(state, 1);
  return lua_error(state);
}

/**
 * Pushes the last Win32 error as a Lua string. Falls back to a formatted numeric message when FormatMessage itself
 * fails, so the caller always ends up with exactly one string on the stack.
 */
void PushLastSystemError(
  lua_State* const state
)
{
  const DWORD lastError = ::GetLastError();
  CHAR buffer[128];
  if (
    ::FormatMessageA(
      FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
      nullptr,
      lastError,
      0,
      buffer,
      static_cast<DWORD>(sizeof(buffer)),
      nullptr
    ) != 0
  ) {
    lua_pushstring(state, buffer);
  } else {
    lua_pushfstring(state, "system error %d\n", lastError);
  }
}

/**
 * `loadlib(path, symbol)` - loads a DLL and wraps the named export as a Lua C closure carrying the module handle as its
 * one upvalue, so the module stays alive as long as the closure does.
 */
int LuaLoadLib(
  lua_State* const state
)
{
  const char* const path = luaL_checklstring(state, 1, nullptr);
  const char* const symbol = luaL_checklstring(state, 2, nullptr);

  const HMODULE module = ::LoadLibraryA(path);
  if (module != nullptr) {
    if (auto* const entry = reinterpret_cast<lua_CFunction>(::GetProcAddress(module, symbol)); entry != nullptr) {
      lua_pushlightuserdata(state, module);
      lua_pushcclosure(state, entry, 1);
      return 1;
    }
  }

  lua_pushnil(state);
  PushLastSystemError(state);
  lua_pushstring(state, (module != nullptr) ? "init" : "open");
  if (module != nullptr) {
    ::FreeLibrary(module);
  }
  return 3;
}

/**
 * Installs `loadlib` straight into the globals table. Unlike the other openers there is no library table and no return
 * value - it pushes nothing and reports zero results.
 */
int LuaOpenLoadLib(
  lua_State* const state
)
{
  lua_pushstring(state, "loadlib");
  lua_pushcclosure(state, LuaLoadLib, 0);
  lua_settable(state, LUA_GLOBALSINDEX);
  return 0;
}

/**
 * Returns arg-1 metatable when present; if protected `__metatable` exists,
 * returns that field instead.
 */
int luaB_getmetatable(
  lua_State* const state
)
{
  luaL_checkany(state, 1);
  if (lua_getmetatable(state, 1) == 0) {
    lua_pushnil(state);
    return 1;
  }

  (void)luaL_getmetafield(state, 1, "__metatable");
  return 1;
}

void getfunc(
  lua_State* const state
)
{
  if (lua_isfunction(state, 1) != 0) {
    lua_pushvalue(state, 1);
    return;
  }

  ::lua_Debug activationRecord{};
  const int level = fa::TruncateToInt(luaL_optnumber(state, 1, 1.0f));
  if (level < 0) {
    luaL_argerror(state, 1, "level must be non-negative");
  }
  if (lua_getstack(state, level, &activationRecord) == 0) {
    luaL_argerror(state, 1, "invalid level");
  }

  lua_getinfo(state, "f", &activationRecord);
  if (lua_isnil(state, -1) != 0) {
    luaL_error(state, "no function environment for tail call at level %d", level);
  }
}

/**
 * Resolves target function (object or stack level), then returns its
 * effective environment (`__fenv` override when present).
 */
int luaB_getfenv(
  lua_State* const state
)
{
  getfunc(state);
  lua_getfenv(state, -1);
  lua_pushlstring(state, "__fenv", 6u);
  lua_rawget(state, -2);
  if (lua_type(state, -1) == LUA_TNIL) {
    lua_settop(state, -2);
  }
  return 1;
}

/**
 * Requires two arguments, compares them with raw-equality semantics, and
 * pushes one boolean result.
 */
int luaB_rawequal(
  lua_State* const state
)
{
  luaL_checkany(state, 1);
  luaL_checkany(state, 2);
  lua_pushboolean(state, lua_rawequal(state, 1, 2));
  return 1;
}

/**
 * Requires table + key arguments, performs one raw table lookup, and
 * returns the retrieved value.
 */
int luaB_rawget(
  lua_State* const state
)
{
  luaL_checktype(state, 1, LUA_TTABLE);
  luaL_checkany(state, 2);
  lua_rawget(state, 1);
  return 1;
}

/**
 * Requires table/key/value arguments, performs one raw table write, and
 * returns the table lane.
 */
int luaB_rawset(
  lua_State* const state
)
{
  luaL_checktype(state, 1, LUA_TTABLE);
  luaL_checkany(state, 2);
  luaL_checkany(state, 3);
  lua_rawset(state, 1);
  return 1;
}

/**
 * Pushes current GC count and threshold as numeric values.
 */
int luaB_gcinfo(
  lua_State* const state
)
{
  lua_pushnumber(state, static_cast<lua_Number>(lua_getgccount(state)));
  lua_pushnumber(state, static_cast<lua_Number>(lua_getgcthreshold(state)));
  return 2;
}

// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Part of LuaObject.cpp, included there: the string library (lstrlib).

/**
 * Repeats arg-1 string arg-2 times and pushes the concatenated result.
 */
int str_rep(
  lua_State* const state
)
{
  size_t textLength = 0u;
  const char* const text = luaL_checklstring(state, 1, &textLength);
  const int repeatCount = fa::TruncateToInt(luaL_checknumber(state, 2)); // an endless count is no text

  // Changed in our engine implementation: a string that a 32-bit game's memory has no room for is refused, not built
  // until the memory is full; no text at all is ready at once.
  constexpr unsigned int kLongestText = 0x10000000u; // 256 MB
  if (repeatCount <= 0 || textLength == 0u) {
    lua_pushlstring(state, "", 0u);
    return 1;
  }
  if (textLength > kLongestText / static_cast<unsigned int>(repeatCount)) {
    return luaL_error(state, "resulting string too large");
  }

  luaL_Buffer buffer{};
  luaL_buffinit(state, &buffer);
  for (int repeatIndex = 0; repeatIndex < repeatCount; ++repeatIndex) {
    luaL_addlstring(&buffer, text, textLength);
  }

  luaL_pushresult(&buffer);
  return 1;
}

/**
 * Appends one Lua bytecode dump chunk into a `luaL_Buffer` sink and returns success (`1`) to the dump producer.
 * Signature is `lua_Chunkwriter`'s, which is how `str_dump` hands it to `lua_dump`.
 */
int writer(
  lua_State* const,
  const void* const chunk,
  const size_t chunkSize,
  void* const sink
)
{
  luaL_addlstring(static_cast<luaL_Buffer*>(sink), static_cast<const char*>(chunk), chunkSize);
  return 1;
}

/**
 * Returns one byte value from arg-1 at optional arg-2 position, honoring
 * Lua's negative-index adjustment and out-of-range empty-result behavior.
 */
int str_byte(
  lua_State* const state
)
{
  size_t textLength = 0u;
  const char* const text = luaL_checklstring(state, 1, &textLength);

  int position = fa::TruncateToInt(luaL_optnumber(state, 2, 1.0f));
  if (position < 0) {
    position += static_cast<int>(textLength) + 1;
  }

  if (position <= 0 || static_cast<size_t>(position) > textLength) {
    return 0;
  }

  lua_pushnumber(state, static_cast<float>(static_cast<unsigned char>(text[position - 1])));
  return 1;
}

/**
 * Finds one pattern in source text with optional plain/anchored modes and
 * returns `(start,end,captures...)` or `nil` when no match exists.
 */
int str_find(
  lua_State* const state
)
{
  size_t sourceLength = 0u;
  const char* const sourceText = luaL_checklstring(state, 1, &sourceLength);
  size_t patternLength = 0u;
  const char* pattern = luaL_checklstring(state, 2, &patternLength);

  int startIndex = fa::TruncateToInt(luaL_optnumber(state, 3, 1.0f));
  if (startIndex < 0) {
    startIndex += static_cast<int>(sourceLength) + 1;
  }

  std::size_t init = 0u;
  if (startIndex - 1 >= 0) {
    init = static_cast<std::size_t>(startIndex - 1);
    if (init > sourceLength) {
      init = sourceLength;
    }
  }

  if (lua_toboolean(state, 4) != 0 || std::strpbrk(pattern, "^$*+?.([%-") == nullptr) {
    const char* const found = lmemfind(patternLength, sourceText + init, sourceLength - init, pattern);
    if (found != nullptr) {
      const std::size_t matchStart = static_cast<std::size_t>(found - sourceText);
      lua_pushnumber(state, static_cast<float>(matchStart + 1u));
      lua_pushnumber(state, static_cast<float>(matchStart + patternLength));
      return 2;
    }

    lua_pushnil(state);
    return 1;
  }

  int anchor = 0;
  if (*pattern == '^') {
    ++pattern;
    anchor = 1;
  }

  const char* searchCursor = sourceText + init;
  MatchState matchState{};
  matchState.state = state;
  matchState.srcInit = sourceText;
  matchState.srcEnd = sourceText + sourceLength;

  while (true) {
    matchState.level = 0;
    const char* const matchEnd = match(&matchState, searchCursor, pattern);
    if (matchEnd != nullptr) {
      lua_pushnumber(state, static_cast<float>(searchCursor - sourceText + 1));
      lua_pushnumber(state, static_cast<float>(matchEnd - sourceText));
      return push_captures(nullptr, nullptr, &matchState) + 2;
    }

    const char* const priorCursor = searchCursor++;
    if (priorCursor >= matchState.srcEnd || anchor != 0) {
      lua_pushnil(state);
      return 1;
    }
  }
}

/**
 * Advances legacy `%gfind` iterator state over source/pattern upvalues and
 * returns next capture tuple while updating closure start offset.
 */
int gfind_aux(
  lua_State* const state
)
{
  const char* const sourceText = lua_tostring(state, lua_upvalueindex(1));
  const size_t sourceLength = lua_strlen(state, lua_upvalueindex(1));
  const char* const pattern = lua_tostring(state, lua_upvalueindex(2));

  MatchState matchState{};
  matchState.state = state;
  matchState.srcInit = sourceText;
  matchState.srcEnd = sourceText + sourceLength;

  const int startOffset = static_cast<int>(lua_tonumber(state, lua_upvalueindex(3)));
  const char* sourceCursor = sourceText + startOffset;
  if (sourceCursor > matchState.srcEnd) {
    return 0;
  }

  const char* matchEnd = nullptr;
  while (true) {
    matchState.level = 0;
    matchEnd = match(&matchState, sourceCursor, pattern);
    if (matchEnd != nullptr) {
      break;
    }

    ++sourceCursor;
    if (sourceCursor > matchState.srcEnd) {
      return 0;
    }
  }

  int newStart = static_cast<int>(matchEnd - sourceText);
  if (matchEnd == sourceCursor) {
    ++newStart;
  }

  lua_pushnumber(state, static_cast<float>(newStart));
  lua_replace(state, lua_upvalueindex(3));
  return push_captures(sourceCursor, matchEnd, &matchState);
}

/**
 * Validates source/pattern string arguments and returns one closure iterator
 * with `(source, pattern, startIndex)` captured upvalues.
 */
int gfind(
  lua_State* const state
)
{
  luaL_checklstring(state, 1, nullptr);
  luaL_checklstring(state, 2, nullptr);
  lua_settop(state, 2);
  lua_pushnumber(state, 0.0f);
  lua_pushcclosure(state, gfind_aux, 3);
  return 1;
}

/**
 * Builds one replacement segment for `%gsub`: either expands replacement
 * string capture escapes (`%1`..`%9`) or calls replacement function/value.
 */
void add_s(
  MatchState* const matchState,
  luaL_Buffer* const buffer,
  const char* const sourceStart,
  const char* const sourceEnd
)
{
  lua_State* const state = matchState->state;
  if (lua_isstring(state, 3) != 0) {
    const char* const replacement = lua_tostring(state, 3);
    const size_t replacementLength = lua_strlen(state, 3);
    for (size_t replacementIndex = 0; replacementIndex < replacementLength; ++replacementIndex) {
      if (replacement[replacementIndex] == '%') {
        const unsigned char replacementChar = static_cast<unsigned char>(replacement[++replacementIndex]);
        if (std::isdigit(replacementChar) != 0) {
          const int captureIndex = static_cast<int>(replacement[replacementIndex] - '1');
          if (
            captureIndex < 0 || captureIndex >= matchState->level ||
            matchState->captures[captureIndex].len == CAP_UNFINISHED
          ) {
            luaL_error(matchState->state, "invalid capture index");
          }

          push_onecapture(captureIndex, matchState);
          luaL_addvalue(buffer);
        } else {
          if (buffer->p >= reinterpret_cast<char*>(&buffer[1])) {
            luaL_prepbuffer(buffer);
          }
          *buffer->p++ = replacement[replacementIndex];
        }
      } else {
        if (buffer->p >= reinterpret_cast<char*>(&buffer[1])) {
          luaL_prepbuffer(buffer);
        }
        *buffer->p++ = replacement[replacementIndex];
      }
    }
    return;
  }

  lua_pushvalue(state, 3);
  const int captureCount = push_captures(sourceStart, sourceEnd, matchState);
  lua_call(state, captureCount, 1);
  if (lua_isstring(state, -1) != 0) {
    luaL_addvalue(buffer);
    return;
  }

  lua_settop(state, -2);
}

/**
 * Replaces up to `n` matches of a pattern in the subject, driving `add_s` for each one, and returns the rebuilt string
 * plus the substitution count.
 */
int str_gsub(
  lua_State* const state
)
{
  size_t sourceLength = 0u;
  const char* sourceCursor = luaL_checklstring(state, 1, &sourceLength);
  const char* pattern = luaL_checklstring(state, 2, nullptr);

  const int maxSubstitutions = fa::TruncateToInt(luaL_optnumber(state, 4, static_cast<lua_Number>(sourceLength + 1u)));

  int anchor = 0;
  if (*pattern == '^') {
    ++pattern;
    anchor = 1;
  }

  int substitutionCount = 0;
  if (lua_gettop(state) < 3 || (lua_isstring(state, 3) == 0 && (lua_type(state, 3) | 1) != LUA_TFUNCTION)) {
    luaL_argerror(state, 3, "string or function expected");
  }

  luaL_Buffer buffer{};
  luaL_buffinit(state, &buffer);

  MatchState matchState{};
  matchState.state = state;
  matchState.srcInit = sourceCursor;
  matchState.srcEnd = sourceCursor + sourceLength;

  if (maxSubstitutions > 0) {
    do {
      matchState.level = 0;
      const char* const matchEnd = match(&matchState, sourceCursor, pattern);
      if (matchEnd != nullptr) {
        ++substitutionCount;
        add_s(&matchState, &buffer, sourceCursor, matchEnd);
      }

      if (matchEnd != nullptr && matchEnd > sourceCursor) {
        sourceCursor = matchEnd;
      } else {
        // An empty match, or none: copy one byte across and step
        // past it, so the scan cannot stall on a zero-width hit.
        if (sourceCursor >= matchState.srcEnd) {
          break;
        }

        if (buffer.p >= reinterpret_cast<char*>(&buffer + 1)) {
          luaL_prepbuffer(&buffer);
        }

        *buffer.p++ = *sourceCursor++;
      }
    } while (anchor == 0 && substitutionCount < maxSubstitutions);
  }

  luaL_addlstring(&buffer, sourceCursor, static_cast<size_t>(matchState.srcEnd - sourceCursor));
  luaL_pushresult(&buffer);
  lua_pushnumber(state, static_cast<lua_Number>(substitutionCount));
  return 2;
}

/**
 * Builds a string from its numeric arguments, one byte each, rejecting any
 * value that does not survive a round trip through `unsigned char`.
 */
int str_char(
  lua_State* const state
)
{
  const int argumentCount = lua_gettop(state);

  luaL_Buffer buffer{};
  luaL_buffinit(state, &buffer);

  for (int argumentIndex = 1; argumentIndex <= argumentCount; ++argumentIndex) {
    const int value = fa::TruncateToInt(luaL_checknumber(state, argumentIndex));
    if (static_cast<int>(static_cast<unsigned char>(value)) != value) {
      luaL_argerror(state, argumentIndex, "invalid value");
    }

    if (buffer.p >= reinterpret_cast<char*>(&buffer + 1)) {
      luaL_prepbuffer(&buffer);
    }

    *buffer.p++ = static_cast<char>(value);
  }

  luaL_pushresult(&buffer);
  return 1;
}

/**
 * Serializes a Lua function to a bytecode string by driving `lua_dump`
 * through `writer`, which appends each chunk into the buffer.
 */
int str_dump(
  lua_State* const state
)
{
  luaL_checktype(state, 1, LUA_TFUNCTION);

  luaL_Buffer buffer{};
  luaL_buffinit(state, &buffer);
  if (lua_dump(state, writer, &buffer) == 0) {
    luaL_error(state, "unable to dump given function");
  }

  luaL_pushresult(&buffer);
  return 1;
}

/**
 * The `%Q` quoter - this engine's addition next to stock `%q`. Where `%q` emits `\000`-style decimal escapes and passes
 * every other byte through.
 */
void luaI_addquotedbinary(
  lua_State* const state,
  const int argumentIndex,
  luaL_Buffer* const buffer
)
{
  char* const bufferEnd = reinterpret_cast<char*>(&buffer[1]);
  size_t remainingLength = 0u;
  const char* source = luaL_checklstring(state, argumentIndex, &remainingLength);

  if (buffer->p >= bufferEnd) {
    luaL_prepbuffer(buffer);
  }

  *buffer->p++ = '"';

  // Emits one backslash plus `escaped` - the two-step check is what keeps a
  // pair from straddling a buffer boundary.
  const auto addEscapePair = [buffer, bufferEnd](const char escaped) {
    if (buffer->p >= bufferEnd) {
      luaL_prepbuffer(buffer);
    }

    *buffer->p++ = '\\';
    if (buffer->p >= bufferEnd) {
      luaL_prepbuffer(buffer);
    }

    *buffer->p++ = escaped;
  };

  for (; remainingLength != 0u; ++source) {
    --remainingLength;

    switch (*source) {
    case '\a':
      addEscapePair('a');
      break;
    case '\b':
      addEscapePair('b');
      break;
    case '\t':
      addEscapePair('t');
      break;
    case '\n':
      addEscapePair('n');
      break;
    case '\v':
      addEscapePair('v');
      break;
    case '\f':
      addEscapePair('f');
      break;
    case '\r':
      addEscapePair('r');
      break;

    case '"':
    case '\\':
      addEscapePair(*source);
      break;

    default:
      if (std::isprint(static_cast<unsigned char>(*source)) != 0) {
        if (buffer->p >= bufferEnd) {
          luaL_prepbuffer(buffer);
        }

        *buffer->p++ = *source;
      } else {
        char hexEscape[12]{};
        std::snprintf(hexEscape, sizeof(hexEscape), "\\x%02x", static_cast<unsigned char>(*source));
        luaL_addstring(buffer, hexEscape);
      }
      break;
    }
  }

  if (buffer->p >= bufferEnd) {
    luaL_prepbuffer(buffer);
  }

  *buffer->p++ = '"';
}

/**
 * Longest `%`-directive this build will assemble, including the leading `%`
 * and the trailing NUL: `scanformat`'s own bound.
 */
constexpr int kMaxFormatSpecifier = 20;

/**
 * Largest single formatted item `str_format_helper` will `sprintf`, taken from
 * its 0x200-byte scratch buffer.
 */
constexpr int kMaxFormatItem = 512;

const char* scanformat(
  const char* const specifier,
  lua_State* const state,
  char* const form,
  int* const hasPrecision
)
{
  static constexpr const char* kFormatFlags = "-+ #0";

  const char* cursor = specifier;
  if (std::strchr(kFormatFlags, *cursor) != nullptr) {
    do {
      ++cursor;
    } while (std::strchr(kFormatFlags, *cursor) != nullptr);
  }

  if (std::isdigit(static_cast<unsigned char>(*cursor)) != 0) {
    ++cursor;
  }

  if (std::isdigit(static_cast<unsigned char>(*cursor)) != 0) {
    ++cursor;
  }

  if (*cursor == '.') {
    ++cursor;
    *hasPrecision = 1;
    if (std::isdigit(static_cast<unsigned char>(*cursor)) != 0) {
      ++cursor;
    }

    if (std::isdigit(static_cast<unsigned char>(*cursor)) != 0) {
      ++cursor;
    }
  }

  if (std::isdigit(static_cast<unsigned char>(*cursor)) != 0) {
    luaL_error(state, "invalid format (width or precision too long)");
  }

  const int scannedLength = static_cast<int>(cursor - specifier);
  if (scannedLength + 2 > kMaxFormatSpecifier) {
    luaL_error(state, "invalid format (too long)");
  }

  form[0] = '%';
  std::strncpy(form + 1, specifier, static_cast<size_t>(scannedLength) + 1u);
  form[scannedLength + 2] = '\0';
  return cursor;
}

/**
 * A number argument with the bits that the script holds, for its text and for its bytes (`%bf`, `%bF`)
 * (https://github.com/Draiget/scfa-re/issues/978).
 */
[[nodiscard]] static float ScriptNumber(
  lua_State* const state,
  const int argumentIndex
)
{
  return platform::NanToPc(static_cast<float>(luaL_checknumber(state, argumentIndex)));
}

/**
 * The body of `string.format`, split out so callers can supply their own buffer and first-argument index. Beyond stock
 * Lua 5.0 this build adds two conversions: - `%b<T>`, which appends the argument as raw little-endian bytes with
 */
int str_format_helper(
  luaL_Buffer* const buffer,
  lua_State* const state,
  int argumentIndex
)
{
  size_t specifierLength = 0u;
  const char* specifier = luaL_checklstring(state, argumentIndex, &specifierLength);
  const char* const specifierEnd = specifier + specifierLength;

  luaL_buffinit(state, buffer);
  while (specifier < specifierEnd) {
    if (*specifier != '%') {
      if (buffer->p >= reinterpret_cast<char*>(&buffer[1])) {
        luaL_prepbuffer(buffer);
      }

      *buffer->p++ = *specifier++;
      continue;
    }

    ++specifier;
    if (*specifier == '%') {
      if (buffer->p >= reinterpret_cast<char*>(&buffer[1])) {
        luaL_prepbuffer(buffer);
      }

      *buffer->p++ = *specifier++;
      continue;
    }

    int hasPrecision = 0;
    if (std::isdigit(static_cast<unsigned char>(*specifier)) != 0 && specifier[1] == '$') {
      luaL_error(state, "obsolete option (d$) to `format'");
    }

    ++argumentIndex;

    char form[kMaxFormatSpecifier]{};
    char item[kMaxFormatItem]{};
    specifier = scanformat(specifier, state, form, &hasPrecision);

    const char conversion = *specifier++;
    switch (conversion) {
    case 'c':
      (void)platform::WriteCharacter(
        item, sizeof(item), form, fa::TruncateToInt(luaL_checknumber(state, argumentIndex))
      );
      break;

    case 'd':
    case 'i':
      std::snprintf(item, sizeof(item), form, fa::TruncateToInt(luaL_checknumber(state, argumentIndex)));
      break;

    case 'o':
    case 'u':
    case 'x':
    case 'X':
      (void)platform::WriteUnsigned(
        item, sizeof(item), form, static_cast<unsigned int>(fa::TruncateToInt64(luaL_checknumber(state, argumentIndex)))
      );
      break;

    case 'e':
    case 'E':
    case 'f':
    case 'g':
    case 'G':
      // The NaN text of Windows (platform/NumberText.h).
      (void)platform::WriteNumber(item, sizeof(item), form, static_cast<double>(ScriptNumber(state, argumentIndex)));
      break;

    case 'q':
      luaI_addquoted(state, argumentIndex, buffer);
      continue;

    case 'Q':
      luaI_addquotedbinary(state, argumentIndex, buffer);
      continue;

    case 'b': {
      // The pack scratch: eight bytes cleared up front, the widest
      // operand written over them, then item[0] zeroed by the shared
      // tail so `strlen` adds nothing more.
      std::memset(item + 1, 0, 8u);

      const char packWidth = *specifier++;
      // Pack lanes: scalar bits written into the byte scratch item for
      // luaL_addlstring — raw buffer IO by design.
      switch (packWidth) {
      case 'F': {
        const double packed = static_cast<double>(ScriptNumber(state, argumentIndex));
        // Pack lane: scalar bits written into the byte scratch item for luaL_addlstring.
        std::memcpy(item, &packed, sizeof(packed));
        luaL_addlstring(buffer, item, sizeof(packed));
        break;
      }

      case 'f': {
        const float packed = ScriptNumber(state, argumentIndex);
        // Pack lane: scalar bits written into the byte scratch item for luaL_addlstring.
        std::memcpy(item, &packed, sizeof(packed));
        luaL_addlstring(buffer, item, sizeof(packed));
        break;
      }

      case 'd': {
        const std::int32_t packed =
          static_cast<std::int32_t>(fa::TruncateToInt64(luaL_checknumber(state, argumentIndex)));
        // Pack lane: scalar bits written into the byte scratch item for luaL_addlstring.
        std::memcpy(item, &packed, sizeof(packed));
        luaL_addlstring(buffer, item, sizeof(packed));
        break;
      }

      case 'w': {
        const std::int16_t packed =
          static_cast<std::int16_t>(fa::TruncateToInt(luaL_checknumber(state, argumentIndex)));
        // Pack lane: scalar bits written into the byte scratch item for luaL_addlstring.
        std::memcpy(item, &packed, sizeof(packed));
        luaL_addlstring(buffer, item, sizeof(packed));
        break;
      }

      case 'b': {
        const char packed = static_cast<char>(fa::TruncateToInt(luaL_checknumber(state, argumentIndex)));
        item[0] = packed;
        luaL_addlstring(buffer, item, 1u);
        break;
      }

      default:
        break;
      }

      item[0] = '\0';
      break;
    }

    case 's': {
      size_t textLength = 0u;
      const char* const text = luaL_checklstring(state, argumentIndex, &textLength);
      if (hasPrecision == 0 && textLength >= 100u) {
        // Too long to survive the scratch buffer, and with no
        // precision to trim it there is nothing to format: push the
        // value itself instead.
        lua_pushvalue(state, argumentIndex);
        luaL_addvalue(buffer);
        continue;
      }

      (void)platform::WriteText(item, sizeof(item), form, text);
      break;
    }

    default:
      luaL_error(state, "invalid option to `format'");
      return 0;
    }

    luaL_addlstring(buffer, item, std::strlen(item));
  }

  return 1;
}

/**
 * `string.format`: runs the shared helper over a local buffer starting at
 * argument 1 and pushes the result.
 */
int str_format(
  lua_State* const state
)
{
  luaL_Buffer buffer{};
  const int status = str_format_helper(&buffer, state, 1);
  if (status == 0) {
    return status;
  }

  luaL_pushresult(&buffer);
  return 1;
}

/**
 * `string.lualex`, this engine's own entry: resolves the backslash escapes a Lua source lexer would, so a string that
 * arrived with its escapes still literal (from a data file, say) can be turned into the bytes it denotes.
 */
int str_lualex(
  lua_State* const state
)
{
  size_t sourceLength = 0u;
  const char* const source = luaL_checklstring(state, 1, &sourceLength);

  luaL_Buffer buffer{};
  luaL_buffinit(state, &buffer);

  char* const bufferEnd = reinterpret_cast<char*>(&buffer + 1);
  const auto prepIfFull = [&buffer, bufferEnd]() {
    if (buffer.p >= bufferEnd) {
      luaL_prepbuffer(&buffer);
    }
  };

  for (size_t index = 0u; index < sourceLength; ++index) {
    if (source[index] != '\\') {
      prepIfFull();
      *buffer.p++ = source[index];
      continue;
    }

    switch (source[++index]) {
    case 'a':
      prepIfFull();
      *buffer.p++ = '\a';
      break;
    case 'b':
      prepIfFull();
      *buffer.p++ = '\b';
      break;
    case 'f':
      prepIfFull();
      *buffer.p++ = '\f';
      break;
    case 'n':
      prepIfFull();
      *buffer.p++ = '\n';
      break;
    case 'r':
      prepIfFull();
      *buffer.p++ = '\r';
      break;
    case 't':
      prepIfFull();
      *buffer.p++ = '\t';
      break;
    case 'v':
      prepIfFull();
      *buffer.p++ = '\v';
      break;

    case 'x': {
      const int firstHex = std::tolower(static_cast<unsigned char>(source[++index]));
      if (std::isdigit(firstHex) == 0 && (firstHex < 'a' || firstHex > 'f')) {
        // Not an escape after all: back up and pass the `x` through.
        --index;
        prepIfFull();
        *buffer.p++ = 'x';
        break;
      }

      int hexValue = 0;
      int hexCursor = 0;
      int lookahead = 0;
      do {
        const int digit = std::tolower(static_cast<unsigned char>(source[hexCursor]));
        if (std::isdigit(digit) != 0) {
          hexValue = 16 * hexValue + (digit - '0');
        } else if (static_cast<unsigned int>(digit - 'a') <= 5u) {
          hexValue = 16 * hexValue + (digit - 'a' + 10);
        }

        lookahead = std::tolower(static_cast<unsigned char>(source[hexCursor + 1]));
        hexCursor += 2;
      } while ((hexCursor < 2 && std::isdigit(lookahead) != 0) || (lookahead >= 'a' && lookahead <= 'f'));

      prepIfFull();
      *buffer.p++ = static_cast<char>(hexValue);
      prepIfFull();
      *buffer.p++ = static_cast<char>(hexValue >> 8);
      break;
    }

    default:
      if (std::isdigit(static_cast<unsigned char>(source[index])) != 0) {
        int decimalValue = 0;
        int digitCount = 0;
        do {
          decimalValue = 10 * decimalValue + (source[index] - '0');
          ++digitCount;
          ++index;
        } while (digitCount < 3 && std::isdigit(static_cast<unsigned char>(source[index])) != 0);

        prepIfFull();
        *buffer.p++ = static_cast<char>(decimalValue);
      } else {
        prepIfFull();
        *buffer.p++ = source[index];
      }
      break;
    }
  }

  luaL_pushresult(&buffer);
  return 1;
}

/**
 * The `lstrlib` registration table, terminated by the null row.
 *
 * Twelve are stock Lua 5.0; `lualex` is this engine's, and sits last.
 * `gmatch` is absent, as it should be for 5.0.
 *
 * This table is the source-level invocation for every function in it -
 * `luaopen_string` hands it to `luaL_openlib`, which installs them by
 * address.
 */
const luaL_reg kLuaStringLibrary[] = {
  {"len", &str_len},
  {"sub", &str_sub},
  {"lower", &str_lower},
  {"upper", &str_upper},
  {"char", &str_char},
  {"rep", &str_rep},
  {"byte", &str_byte},
  {"format", &str_format},
  {"dump", &str_dump},
  {"find", &str_find},
  {"gfind", &gfind},
  {"gsub", &str_gsub},
  {"lualex", &str_lualex},
  {nullptr, nullptr}
};

/**
 * Calls f(i, t[i]) for 1..getn(t), stopping at and returning the first
 * non-nil result.
 */
int LuaTableForEachIndexed(
  lua_State* const state
)
{
  luaL_checktype(state, 1, LUA_TTABLE);
  const int count = luaL_getn(state, 1);

  for (int index = 1; index <= count; ++index) {
    lua_pushvalue(state, 2);
    lua_pushnumber(state, static_cast<lua_Number>(index));
    lua_rawgeti(state, 1, index);
    LuaCallUnprotected(state, 2, 1);
    if (lua_type(state, -1) != LUA_TNIL) {
      return 1;
    }
    lua_settop(state, -2);
  }

  return 0;
}

/**
 * Calls f(k, v) for every pair, stopping at and returning the first non-nil
 * result.
 */
int LuaTableForEach(
  lua_State* const state
)
{
  luaL_checktype(state, 1, LUA_TTABLE);

  lua_pushnil(state);
  while (lua_next(state, 1) != 0) {
    lua_pushvalue(state, 2);
    lua_pushvalue(state, -3);
    lua_pushvalue(state, -3);
    LuaCallUnprotected(state, 2, 1);
    if (lua_type(state, -1) != LUA_TNIL) {
      return 1;
    }
    lua_settop(state, -3);
  }

  return 0;
}

int LuaTableGetN(
  lua_State* const state
)
{
  luaL_checktype(state, 1, LUA_TTABLE);
  lua_pushnumber(state, static_cast<lua_Number>(luaL_getn(state, 1)));
  return 1;
}

int LuaTableSetN(
  lua_State* const state
)
{
  luaL_checktype(state, 1, LUA_TTABLE);
  const auto count = fa::TruncateToInt(luaL_checknumber(state, 2));
  luaL_setn(state, 1, count);
  return 0;
}

const TString* FindInternedString(lua_State* state, const char* key); // LuaObjectBaseLib.inl

/**
 * Pushes the registry's weak-keyed table of array sizes, creating it on first use. Weak keys mean a table recorded here
 * does not keep itself alive just by having had its length cached.
 */
static void getsizes(
  lua_State* const state
)
{
  constexpr int kRegistrySizesKey = 2;

  lua_rawgeti(state, LUA_REGISTRYINDEX, kRegistrySizesKey);
  if (lua_type(state, -1) != LUA_TNIL) {
    return;
  }

  lua_settop(state, -2);
  lua_newtable(state);
  lua_pushvalue(state, -1);
  (void)lua_setmetatable(state, -2);
  lua_pushlstring(state, "__mode", 6u);
  lua_pushlstring(state, "k", 1u);
  lua_rawset(state, -3);
  lua_pushvalue(state, -1);
  lua_rawseti(state, LUA_REGISTRYINDEX, kRegistrySizesKey);
}

/**
 * Added in our engine implementation: the slot of t's (stack index 1) length in the side table, or null when t has an
 * `n` field, the side table or "n" is missing, or the length is not a number >= 0. Reads only.
 */
const TObject* LuaRecordedLengthSlot(
  lua_State* const state,
  Table** const sizesOut,
  const TString** const nKeyOut
)
{
  const TString* const nKey = FindInternedString(state, "n");
  if (nKey == nullptr) {
    return nullptr;
  }
  Table* const table = static_cast<Table*>(state->base->value.p);
  if (luaH_getstr(table, const_cast<TString*>(nKey))->tt != LUA_TNIL) {
    return nullptr;
  }
  auto* const registryTable = static_cast<Table*>(state->l_G->_registry.value.p);
  const TObject* const sizesObject = luaH_getnum(registryTable, 2);
  if (sizesObject->tt != LUA_TTABLE) {
    return nullptr;
  }
  Table* const sizes = static_cast<Table*>(sizesObject->value.p);
  const TObject* const recordedObject = luaH_get(sizes, state->base);
  if (recordedObject->tt != LUA_TNUMBER || fa::TruncateToInt(recordedObject->value.n) < 0) {
    return nullptr;
  }
  *sizesOut = sizes;
  *nKeyOut = nKey;
  return recordedObject;
}

/**
 * Added in our engine implementation: writes table `table` into stack slot `slot` without moving the top.
 */
void LuaSetTableObject(
  TObject* const slot,
  Table* const table
)
{
  slot->tt = LUA_TTABLE;
  slot->value.p = table;
}

/**
 * Added in our engine implementation: lua_pushlstring(state, "n", 1) after its collector check has already run.
 */
void LuaPushNAfterCheck(
  lua_State* const state
)
{
  TString* const interned = luaS_newlstr(state, "n", 1u);
  TObject* const top = state->top;
  top->tt = static_cast<int>(interned->tt);
  top->value.p = interned;
  api_incr_top(state);
}

/**
 * Added in our engine implementation: luaL_getn(state, 1) whose first collector check has already run.
 */
int LuaGetnAfterCheck(
  lua_State* const state
)
{
  LuaPushNAfterCheck(state);
  lua_rawget(state, 1);
  int recorded = fa::TruncateToInt(lua_tonumber(state, -1));
  if (recorded == 0 && lua_isnumber(state, -1) == 0) {
    recorded = -1;
  }
  lua_settop(state, -2);
  if (recorded >= 0) {
    return recorded;
  }

  getsizes(state);
  lua_pushvalue(state, 1);
  lua_rawget(state, -2);
  recorded = fa::TruncateToInt(lua_tonumber(state, -1));
  if (recorded == 0 && lua_isnumber(state, -1) == 0) {
    recorded = -1;
  }
  lua_settop(state, -3);
  if (recorded >= 0) {
    return recorded;
  }

  int index = 1;
  lua_rawgeti(state, 1, index);
  while (lua_type(state, -1) != LUA_TNIL) {
    lua_settop(state, -2);
    lua_rawgeti(state, 1, ++index);
  }
  lua_settop(state, -2);
  return index - 1;
}

/**
 * Added in our engine implementation: luaL_setn(state, 1, n) whose first collector check has already run.
 */
void LuaSetnAfterCheck(
  lua_State* const state,
  const int n
)
{
  LuaPushNAfterCheck(state);
  lua_rawget(state, 1);
  int recorded = fa::TruncateToInt(lua_tonumber(state, -1));
  if (recorded == 0 && lua_isnumber(state, -1) == 0) {
    recorded = -1;
  }
  lua_settop(state, -2);

  if (recorded < 0) {
    getsizes(state);
    lua_pushvalue(state, 1);
    lua_pushnumber(state, static_cast<lua_Number>(n));
    LuaRawSetLength(state);
    lua_settop(state, -2);
    return;
  }

  lua_pushlstring(state, "n", 1u);
  lua_pushnumber(state, static_cast<lua_Number>(n));
  lua_rawset(state, 1);
}

/**
 * The position table.insert and table.remove move entries from. Not fa::TruncateToInt as elsewhere: from its 0x80000000
 * for NaN or a number past the int range the move goes through 2^31 slots, and the game hangs, as the original does.
 * Here NaN is position 0, and a larger number the largest int.
 */
[[nodiscard]] int LuaTablePosition(
  const lua_Number position
) noexcept
{
  return static_cast<int>(position);
}

/**
 * Added in our engine implementation: the lowest int is where -inf ends up, and a shift of the entries down to it
 * never ends.
 */
void RequireTablePosition(
  lua_State* const state,
  const int position
)
{
  if (position == std::numeric_limits<int>::min()) {
    luaL_argerror(state, 2, "position out of range");
  }
}

/**
 * Added in our engine implementation (lua_FastTableLength): luaL_getn + luaL_setn for a table whose length the side
 * table holds, with one lookup each and the same checks, slot, flags and barriers; false for the original path.
 */
bool LuaTableInsertFast(
  lua_State* const state,
  int valueIndex
)
{
  Table* sizes = nullptr;
  const TString* nKey = nullptr;
  const TObject* recordedObject = LuaRecordedLengthSlot(state, &sizes, &nKey);
  if (recordedObject == nullptr) {
    return false; // decided before any collector check: the original path runs untouched
  }

  // luaL_getn's lua_pushlstring("n"). A check that did nothing freed nothing, so the lookup still holds.
  global_State* const globalState = state->l_G;
  const lu_mem blocksBeforeGetn = globalState->nblocks;
  const lu_mem thresholdBeforeGetn = globalState->GCthreshold;
  luaC_checkGC(state);
  if (globalState->nblocks != blocksBeforeGetn || globalState->GCthreshold != thresholdBeforeGetn) {
    recordedObject = LuaRecordedLengthSlot(state, &sizes, &nKey);
  }
  int currentCount = 0;
  if (recordedObject != nullptr) {
    currentCount = fa::TruncateToInt(recordedObject->value.n);
    // The slots above the top as luaL_getn leaves them: the caller's frame may later mark them.
    LuaSetTableObject(state->top, sizes);
    state->top[1] = *recordedObject;
  } else {
    currentCount = LuaGetnAfterCheck(state);
  }

  int newCount = currentCount + 1;
  int position = 0;
  if (valueIndex == 2) {
    position = currentCount + 1;
  } else {
    position = LuaTablePosition(luaL_checknumber(state, 2));
    if (position > newCount) {
      newCount = position;
    }
    valueIndex = 3;
  }
  RequireTablePosition(state, position);

  if (recordedObject == nullptr) {
    luaL_setn(state, 1, newCount);
  } else {
    // luaL_setn's lua_pushlstring("n"). When the collector did nothing here the slot is still t's and "n" still
    // interned; otherwise the rest of luaL_setn runs as written.
    const lu_mem blocksBefore = globalState->nblocks;
    const lu_mem thresholdBefore = globalState->GCthreshold;
    luaC_checkGC(state);
    if (globalState->nblocks != blocksBefore || globalState->GCthreshold != thresholdBefore) {
      LuaSetnAfterCheck(state, newCount);
    } else {
      // luaH_set finds the same slot and clears the flags, as in LuaRawSetLength.
      sizes->flags = 0;
      TObject* const recordedSlot = const_cast<TObject*>(recordedObject);
      recordedSlot->tt = LUA_TNUMBER;
      recordedSlot->value.n = static_cast<lua_Number>(newCount);
      LuaLengthWritten(sizes, state->base, false);
      LuaGcBarrierTable(state, sizes); // Added in our engine implementation
      // The slots above the top as luaL_setn leaves them.
      LuaSetTableObject(state->top, sizes);
      state->top[1] = *state->base;
      state->top[2].tt = LUA_TNUMBER;
      state->top[2].value.n = static_cast<lua_Number>(newCount);
    }
  }

  for (int slot = newCount - 1; slot >= position; --slot) {
    lua_rawgeti(state, 1, slot);
    lua_rawseti(state, 1, slot + 1);
  }

  lua_pushvalue(state, valueIndex);
  lua_rawseti(state, 1, position);
  return true;
}

/**
 * table.insert(t, v) appends; table.insert(t, pos, v) shifts everything from pos up one and writes v there. Inserting
 * past the end grows n to the given position.
 */
int LuaTableInsert(
  lua_State* const state
)
{
  int valueIndex = lua_gettop(state);
  luaL_checktype(state, 1, LUA_TTABLE);
  if (moho::lua_FastTableLength && LuaTableInsertFast(state, valueIndex)) {
    return 0;
  }

  const int currentCount = luaL_getn(state, 1);
  int newCount = currentCount + 1;
  int position = 0;

  if (valueIndex == 2) {
    position = currentCount + 1;
  } else {
    position = LuaTablePosition(luaL_checknumber(state, 2));
    if (position > newCount) {
      newCount = position;
    }
    valueIndex = 3;
  }
  RequireTablePosition(state, position);

  luaL_setn(state, 1, newCount);
  for (int slot = newCount - 1; slot >= position; --slot) {
    lua_rawgeti(state, 1, slot);
    lua_rawseti(state, 1, slot + 1);
  }

  lua_pushvalue(state, valueIndex);
  lua_rawseti(state, 1, position);
  return 0;
}

/**
 * Removes t[pos] (default n), shifts the tail down, and returns the removed
 * value. An empty table returns nothing at all.
 */
int LuaTableRemove(
  lua_State* const state
)
{
  luaL_checktype(state, 1, LUA_TTABLE);

  const int count = luaL_getn(state, 1);
  const int position = LuaTablePosition(luaL_optnumber(state, 2, static_cast<lua_Number>(count)));
  if (count <= 0) {
    return 0;
  }
  RequireTablePosition(state, position);

  luaL_setn(state, 1, count - 1);
  lua_rawgeti(state, 1, position);
  for (int slot = position; slot < count; ++slot) {
    lua_rawgeti(state, 1, slot + 1);
    lua_rawseti(state, 1, slot);
  }

  lua_pushnil(state);
  lua_rawseti(state, 1, count);
  return 1;
}

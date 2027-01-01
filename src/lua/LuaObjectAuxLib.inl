// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Part of LuaObject.cpp, included there: library opening and the auxiliary library (lauxlib).

/**
 * Reports a coroutine as "running" when it is the calling thread, "suspended" while it still has a frame or stack to
 * resume into, and "dead" once it has neither.
 */
int luaB_costatus(
  lua_State* const state
)
{
  lua_State* const coroutine = lua_tothread(state, 1);
  if (coroutine == nullptr) {
    luaL_argerror(state, 1, "coroutine expected");
  }

  if (state == coroutine) {
    lua_pushlstring(state, "running", 7u);
    return 1;
  }

  lua_Debug frame{};
  if (lua_getstack(coroutine, 0, &frame) != 0 || lua_gettop(coroutine) != 0) {
    lua_pushlstring(state, "suspended", 9u);
    return 1;
  }

  lua_pushlstring(state, "dead", 4u);
  return 1;
}

/**
 * Converts argument 1 to a number. Base 10 accepts anything Lua already considers numeric; any other base parses a
 * string with `strtoul` and requires the whole remainder to be blank. Returns nil on failure.
 */
int luaB_tonumber(
  lua_State* const state
)
{
  constexpr int kDecimalBase = 10;
  constexpr int kMinBase = 2;
  constexpr int kMaxBase = 36;

  const int base = fa::TruncateToInt(luaL_optnumber(state, 2, static_cast<lua_Number>(kDecimalBase)));

  if (base == kDecimalBase) {
    luaL_checkany(state, 1);
    if (lua_isnumber(state, 1) != 0) {
      lua_pushnumber(state, lua_tonumber(state, 1));
      return 1;
    }
  } else {
    const char* const text = luaL_checklstring(state, 1, nullptr);
    if (base < kMinBase || base > kMaxBase) {
      luaL_argerror(state, 2, "base out of range");
    }

    char* end = nullptr;
    const std::uint32_t value = platform::ReadUnsigned(text, &end, base);
    if (text != end) {
      while (std::isspace(static_cast<unsigned char>(*end)) != 0) {
        ++end;
      }

      if (*end == '\0') {
        lua_pushnumber(state, static_cast<lua_Number>(value));
        return 1;
      }
    }
  }

  lua_pushnil(state);
  return 1;
}

/**
 * Resolves the package search path: the global `LUA_PATH` wins, then the environment variable of the same name, and
 * failing both a built-in "current directory" pattern.
 */
static const char* getpath(
  lua_State* const state
)
{
  lua_pushstring(state, "LUA_PATH");
  lua_gettable(state, LUA_GLOBALSINDEX);
  const char* const scriptPath = lua_tostring(state, -1);
  lua_settop(state, -2);

  if (scriptPath != nullptr) {
    return scriptPath;
  }

  const char* const environmentPath = std::getenv("LUA_PATH");
  if (environmentPath == nullptr) {
    return "?;?.lua";
  }

  return environmentPath;
}

/**
 * Installs a new environment table on a function. A `__fenv` key in the current environment marks it protected and
 * refuses the change. Level 0 targets the running thread's own globals rather than a function.
 */
int luaB_setfenv(
  lua_State* const state
)
{
  luaL_checktype(state, 2, LUA_TTABLE);
  getfunc(state);

  lua_getfenv(state, -1);
  lua_pushlstring(state, "__fenv", 6u);
  lua_rawget(state, -2);
  if (lua_type(state, -1) != LUA_TNIL) {
    luaL_error(state, "`setfenv' cannot change a protected environment");
  }

  lua_settop(state, -3);
  lua_pushvalue(state, 2);

  if (lua_isnumber(state, 1) != 0 && lua_tonumber(state, 1) == 0.0) {
    lua_replace(state, LUA_GLOBALSINDEX);
    return 0;
  }

  if (lua_setfenv(state, -2) == 0) {
    luaL_error(state, "`setfenv' cannot change environment of given function");
  }

  return 0;
}

/**
 * Renders argument 1 as a string. A `__tostring` metamethod wins outright; otherwise each tag gets its own form, and
 * userdata is described through the reflection system - type name, address and lexical value.
 */
int luaB_tostring(
  lua_State* const state
)
{
  constexpr std::size_t kRenderBufferSize = 512;

  luaL_checkany(state, 1);
  if (luaL_callmeta(state, 1, "__tostring") != 0) {
    return 1;
  }

  char rendered[kRenderBufferSize];

  switch (lua_type(state, 1)) {
  case LUA_TNIL:
    lua_pushlstring(state, "nil", 3u);
    return 1;
  case LUA_TBOOLEAN:
    lua_pushstring(state, lua_toboolean(state, 1) ? "true" : "false");
    return 1;
  case LUA_TNUMBER:
    lua_pushstring(state, lua_tostring(state, 1));
    return 1;
  case LUA_TSTRING:
    lua_pushvalue(state, 1);
    return 1;
  case LUA_TUPVALUE:
    lua_pushlstring(state, "upval", 5u);
    return 1;
  case LUA_TLIGHTUSERDATA:
    std::snprintf(rendered, sizeof(rendered), "pointer: %p", lua_tolightuserdata(state, 1));
    break;
  case LUA_TTABLE:
    std::snprintf(rendered, sizeof(rendered), "table: %p", lua_topointer(state, 1));
    break;
  case LUA_CFUNCTION:
    std::snprintf(rendered, sizeof(rendered), "cfunction: %p", lua_topointer(state, 1));
    break;
  case LUA_TFUNCTION:
    std::snprintf(rendered, sizeof(rendered), "function: %p", lua_topointer(state, 1));
    break;
  case LUA_TTHREAD:
    std::snprintf(rendered, sizeof(rendered), "thread: %p", static_cast<void*>(lua_tothread(state, 1)));
    break;
  case LUA_TUSERDATA: {
    scfa::RRef reference{};
    GetRRefFromUserdata(&reference, state, 1);
    const fa::string lexical = reference.GetLexical();
    std::snprintf(
      rendered, sizeof(rendered), "userdata: %.80s at %p = %.80s", reference.GetName(), reference.mObj, lexical.c_str()
    );
    break;
  }
  case LUA_TPROTO: {
    const Proto* const proto = static_cast<const Proto*>(state->base->value.p);
    std::snprintf(rendered, sizeof(rendered), "code: %.200s(%d)", proto->source->str, proto->lineDefined);
    break;
  }
  default:
    rendered[0] = '\0';
    break;
  }

  lua_pushstring(state, rendered);
  return 1;
}

/**
 * Loads a package once. Already-loaded names come straight back out of `_LOADED`; otherwise each ';'-separated template
 * in the search path is tried in turn until one loads.
 */
int luaB_require(
  lua_State* const state
)
{
  constexpr int kFileNotFound = 2;

  int status = kFileNotFound;

  luaL_checklstring(state, 1, nullptr);
  lua_settop(state, 1);
  lua_pushstring(state, "_LOADED");
  lua_gettable(state, LUA_GLOBALSINDEX);
  if (lua_type(state, 2) != LUA_TTABLE) {
    luaL_error(state, "`_LOADED' is not a table");
  }

  const char* path = getpath(state);
  lua_pushvalue(state, 1);
  lua_rawget(state, 2);

  if (!lua_toboolean(state, -1)) {
    while (status == kFileNotFound) {
      lua_settop(state, 3);
      if (*path == '\0') {
        break;
      }

      const char* component = path;
      if (*component == ';') {
        ++component;
      }

      const char* end = std::strchr(component, ';');
      if (end == nullptr) {
        end = component + std::strlen(component);
      }

      lua_pushlstring(state, component, static_cast<size_t>(end - component));
      if (end == nullptr) {
        break;
      }

      path = end;
      pushcomposename(state);
      status = luaL_loadfile(state, lua_tostring(state, -1));
    }

    if (status != 0) {
      if (status != kFileNotFound) {
        const char* const reason = lua_tostring(state, -1);
        luaL_error(state, "error loading package `%s' (%s)", lua_tostring(state, 1), reason);
      }

      const char* const searched = getpath(state);
      luaL_error(state, "could not load package `%s' from path `%s'", lua_tostring(state, 1), searched);
    }

    lua_pushstring(state, "_REQUIREDNAME");
    lua_gettable(state, LUA_GLOBALSINDEX);
    lua_insert(state, -2);
    lua_pushvalue(state, 1);
    lua_pushstring(state, "_REQUIREDNAME");
    lua_insert(state, -2);
    lua_settable(state, LUA_GLOBALSINDEX);

    lua_call(state, 0, 1);

    lua_insert(state, -2);
    lua_pushstring(state, "_REQUIREDNAME");
    lua_insert(state, -2);
    lua_settable(state, LUA_GLOBALSINDEX);

    if (lua_type(state, -1) == LUA_TNIL) {
      lua_pushboolean(state, 1);
      lua_replace(state, -2);
    }

    lua_pushvalue(state, 1);
    lua_pushvalue(state, -2);
    lua_rawset(state, 2);
  }

  return 1;
}

/**
 * The global functions `base_open` registers straight into the globals table.
 */
const luaL_reg base_funcs[]{
  {"error", luaB_error},
  {"getmetatable", luaB_getmetatable},
  {"setmetatable", luaB_setmetatable},
  {"getfenv", luaB_getfenv},
  {"setfenv", luaB_setfenv},
  {"next", luaB_next},
  {"ipairs", luaB_ipairs},
  {"pairs", luaB_pairs},
  {"print", luaB_print},
  {"tonumber", luaB_tonumber},
  {"tostring", luaB_tostring},
  {"type", luaB_type},
  {"assert", luaB_assert},
  {"unpack", luaB_unpack},
  {"rawequal", luaB_rawequal},
  {"rawget", luaB_rawget},
  {"rawset", luaB_rawset},
  {"pcall", luaB_pcall},
  {"collectgarbage", luaB_collectgarbage},
  {"gcinfo", luaB_gcinfo},
  {"loadfile", luaB_loadfile},
  {"dofile", luaB_dofile},
  {"loadstring", luaB_loadstring},
  {"require", luaB_require},
  {nullptr, nullptr},
};

/**
 * The `coroutine` table's contents.
 */
const luaL_reg co_funcs[]{
  {"create", luaB_cocreate},
  {"wrap", luaB_cowrap},
  {"resume", luaB_coresume},
  {"yield", luaB_yield},
  {"status", luaB_costatus},
  {nullptr, nullptr},
};

/**
 * Opens the base library into the globals table itself - `_G` names it, `_VERSION` records the dialect - and installs
 * `newproxy`, whose upvalue is a weak-keyed table remembering which proxies it created.
 */
static void base_open(
  lua_State* const state
)
{
  lua_pushlstring(state, "_G", 2u);
  lua_pushvalue(state, LUA_GLOBALSINDEX);
  luaL_openlib(state, nullptr, base_funcs, 0);

  lua_pushlstring(state, "_VERSION", 8u);
  lua_pushlstring(state, "Lua 5.0.1", 9u);
  lua_rawset(state, -3);

  lua_pushlstring(state, "newproxy", 8u);
  lua_newtable(state);
  lua_pushvalue(state, -1);
  lua_setmetatable(state, -2);
  lua_pushlstring(state, "__mode", 6u);
  lua_pushlstring(state, "k", 1u);
  lua_rawset(state, -3);
  lua_pushcclosure(state, luaB_newproxy, 1);
  lua_rawset(state, -3);

  lua_rawset(state, -1);
}

/**
 * Opens the base library and the `coroutine` table, then seeds `_LOADED`. Note what it does *not* do: the prebuilt
 * LuaPlus asks for a default metatable here through lua_getdefaultmetatable.
 */
int luaopen_base(
  lua_State* const state
)
{
  base_open(state);
  luaL_openlib(state, "coroutine", co_funcs, 0);

  lua_newtable(state);
  lua_pushstring(state, "_LOADED");
  lua_insert(state, -2);
  lua_settable(state, LUA_REGISTRYINDEX);
  return 0;
}

/**
 * luaV_gettable and the two paths below are mutually recursive: a metatable
 * whose __index is itself a table sends the lookup back around.
 */
const TObject* luaV_getnotable(lua_State* state, const TObject* t, const TObject* key, int loop);
const TObject* luaV_index(lua_State* state, const TObject* t, const TObject* key, int loop);

/**
 * Starts an empty string buffer. `lvl` counts the partial strings parked
 * on the Lua stack, which is how the buffer grows past its fixed array.
 */
void luaL_buffinit(
  lua_State* const state,
  luaL_Buffer* const buffer
)
{
  buffer->L = state;
  buffer->p = buffer->buffer;
  buffer->lvl = 0;
}

/**
 * Flushes whatever the array holds onto the Lua stack and hands it back empty. An already-empty buffer is left alone,
 * so no zero-length string is pushed.
 */
char* luaL_prepbuffer(
  luaL_Buffer* const buffer
)
{
  if (buffer->p != buffer->buffer) {
    lua_pushlstring(buffer->L, buffer->buffer, static_cast<size_t>(buffer->p - buffer->buffer));
    ++buffer->lvl;
    buffer->p = buffer->buffer;
    adjuststack(buffer);
  }

  return buffer->buffer;
}

/**
 * Appends `l` bytes, flushing whenever the array fills.
 */
void luaL_addlstring(
  luaL_Buffer* const buffer,
  const char* s,
  size_t l
)
{
  for (; l != 0u; --l, ++s) {
    if (buffer->p >= reinterpret_cast<char*>(buffer + 1) && buffer->p != buffer->buffer) {
      lua_pushlstring(buffer->L, buffer->buffer, static_cast<size_t>(buffer->p - buffer->buffer));
      ++buffer->lvl;
      buffer->p = buffer->buffer;
      adjuststack(buffer);
    }

    *buffer->p++ = *s;
  }
}

/**
 * Appends a NUL-terminated string.
 */
void luaL_addstring(
  luaL_Buffer* const buffer,
  const char* const s
)
{
  luaL_addlstring(buffer, s, std::strlen(s));
}

/**
 * Appends the value on top of the Lua stack. One that fits is copied into the array; one that does not is left on the
 * stack as its own level, with any pending array contents pushed underneath it first so the pieces stay in order.
 */
void luaL_addvalue(
  luaL_Buffer* const buffer
)
{
  lua_State* const state = buffer->L;
  const size_t valueLength = lua_strlen(state, -1);
  const size_t freeSpace = sizeof(buffer->buffer) - static_cast<size_t>(buffer->p - buffer->buffer);

  if (valueLength > freeSpace) {
    if (buffer->p != buffer->buffer) {
      lua_pushlstring(buffer->L, buffer->buffer, static_cast<size_t>(buffer->p - buffer->buffer));
      ++buffer->lvl;
      buffer->p = buffer->buffer;
      // Slide the flushed piece below the value being added.
      lua_insert(state, -2);
    }

    ++buffer->lvl;
    adjuststack(buffer);
    return;
  }

  // Raw blob append of a Lua string into the growable marshal buffer.
  std::copy_n(lua_tostring(state, -1), valueLength, buffer->p);
  buffer->p += valueLength;
  lua_settop(state, -2);
}

/**
 * Returns the index of `name` in a NULL-terminated list, or -1.
 */
int luaL_findstring(
  const char* const name,
  const char* const* const list
)
{
  for (int index = 0; list[index] != nullptr; ++index) {
    if (std::strcmp(list[index], name) == 0) {
      return index;
    }
  }

  return -1;
}

/**
 * Creates a metatable registered under `tname` and leaves it on the stack, or returns 0 with the existing one if the
 * name is taken.
 */
int luaL_newmetatable(
  lua_State* const state,
  const char* const tname
)
{
  lua_pushstring(state, tname);
  lua_rawget(state, LUA_REGISTRYINDEX);
  if (lua_type(state, -1) != LUA_TNIL) {
    return 0;
  }

  lua_settop(state, -2);
  lua_newtable(state);

  lua_pushstring(state, tname);
  lua_pushvalue(state, -2);
  lua_rawset(state, LUA_REGISTRYINDEX);

  lua_pushvalue(state, -1);
  lua_pushstring(state, tname);
  lua_rawset(state, LUA_REGISTRYINDEX);
  return 1;
}

/**
 * Calls a metamethod with the object as its only argument, leaving the one
 * result. Returns 0 untouched when there is no such metamethod.
 */
int luaL_callmeta(
  lua_State* const state,
  int obj,
  const char* const event
)
{
  if (static_cast<unsigned int>(obj) >= 0xFFFFD8F1u || obj == 0) {
    obj += lua_gettop(state) + 1;
  }

  const int found = luaL_getmetafield(state, obj, event);
  if (found == 0) {
    return found;
  }

  lua_pushvalue(state, obj);
  lua_call(state, 1, 1);
  return 1;
}

/**
 * Raises a bad-argument error naming the offending position and function. A method call shifts the numbering, because
 * `self` is argument one - so a complaint about it is reported as bad self rather than argument 0.
 */
int luaL_argerror(
  lua_State* const state,
  int narg,
  const char* const extramsg
)
{
  lua_Debug ar{};
  (void)lua_getstack(state, 0, &ar);
  (void)lua_getinfo(state, "n", &ar);

  if (std::strcmp(ar.namewhat, "method") == 0 && --narg == 0) {
    luaL_error(state, "calling `%s' on bad self (%s)", ar.name, extramsg);
  }

  if (ar.name == nullptr) {
    ar.name = "?";
  }

  luaL_error(state, "bad argument #%d to `%s' (%s)", narg, ar.name, extramsg);
}

/**
 * Stores the value on top of the stack in table `t` and returns an integer key for it. Slot 1 heads a free list
 * threaded through the table itself, so released references are reused before the table grows.
 */
int luaL_ref(
  lua_State* const state,
  int t
)
{
  constexpr int kFreeListSlot = 1;
  constexpr int kFirstReference = 3;
  constexpr int kRefNil = -1;

  if (static_cast<unsigned int>(t) >= 0xFFFFD8F1u || t == 0) {
    t += lua_gettop(state) + 1;
  }

  if (lua_type(state, -1) == LUA_TNIL) {
    lua_settop(state, -2);
    return kRefNil;
  }

  lua_rawgeti(state, t, kFreeListSlot);
  const int recycled = static_cast<int>(lua_tonumber(state, -1));
  lua_settop(state, -2);

  if (recycled != 0) {
    // Pop the head of the free list and re-point slot 1 at its successor.
    lua_rawgeti(state, t, recycled);
    lua_rawseti(state, t, kFreeListSlot);
    lua_rawseti(state, t, recycled);
    return recycled;
  }

  int next = luaL_getn(state, t);
  if (next < kFirstReference) {
    next = kFirstReference;
  }

  ++next;
  luaL_setn(state, t, next);
  lua_rawseti(state, t, next);
  return next;
}

/**
 * Releases a reference by pushing its slot onto the free list headed at
 * slot 1. Negative references - LUA_REFNIL and LUA_NOREF - are ignored.
 */
void luaL_unref(
  lua_State* const state,
  int t,
  const int ref
)
{
  constexpr int kFreeListSlot = 1;

  if (ref < 0) {
    return;
  }

  if (static_cast<unsigned int>(t) >= 0xFFFFD8F1u || t == 0) {
    t += lua_gettop(state) + 1;
  }

  lua_rawgeti(state, t, kFreeListSlot);
  lua_rawseti(state, t, ref);
  lua_pushnumber(state, static_cast<lua_Number>(ref));
  lua_rawseti(state, t, kFreeListSlot);
}

/**
 * Names the `local_number`-th local that is live at `pc`. Locals are stored in the order they come into scope, so the
 * walk stops as soon as one starts after `pc`.
 */
const char* luaF_getlocalname(
  const Proto* const proto,
  int local_number,
  const int pc
)
{
  for (int index = 0; index < proto->sizelocvars; ++index) {
    const LocVar& local = proto->locvars[index];
    if (local.startpc > pc) {
      break;
    }

    if (pc < local.endpc && --local_number == 0) {
      return local.varname->str;
    }
  }

  return nullptr;
}

/**
 * Creates a coroutine sharing the parent's global state and globals table, with its own stack. It goes on the secondary
 * GC root list, not the main one.
 */
lua_State* luaE_newthread(
  lua_State* const state
)
{
  auto* const thread = luaM_new<lua_State>(state);

  thread->next = state->l_G->rootgc1;
  state->l_G->rootgc1 = valtogco(thread);
  sweep_boundaries::NoteLinked(
    state->l_G, sweep_boundaries::kListThreads, valtogco(thread)
  ); // Added in our engine implementation: lua_ParallelSweep, and lua_GcUpdate
  lua::gc_log::Note(state->l_G, lua::gc_log::kThreads, valtogco(thread));

  thread->marked = lua::igc::NewObjectMark(state->l_G); // Added in our engine implementation: 0, or the white
  thread->stack = nullptr;
  thread->stacksize = 0;
  thread->openupval = nullptr;
  thread->size_ci = 0;
  thread->nCcalls = 0;
  thread->ci = nullptr;
  thread->base_ci = nullptr;
  thread->stateUserData = nullptr;
  thread->_gt.tt = LUA_TNIL;
  thread->tt = LUA_TTHREAD;
  thread->l_G = state->l_G;

  lua_stack_init(state, thread);
  thread->_gt = state->_gt;
  return thread;
}

/**
 * A coroutine's three blocks: the call infos, the stack and the thread itself.
 */
static void FreeThreadBlocks(
  lua_State* const state,
  lua_State* const thread
)
{
  luaM_freearray<CallInfo>(state, thread->base_ci, static_cast<lu_mem>(thread->size_ci));
  luaM_freearray<TObject>(state, thread->stack, static_cast<lu_mem>(thread->stacksize));
  luaM_freelem<lua_State>(state, thread);
}

/**
 * Destroys a coroutine: closes its upvalues, then releases its call-info
 * array, its stack, and the thread object, all charged to the parent.
 */
void luaE_freethread(
  lua_State* const state,
  lua_State* const thread
)
{
  // `lstate` names the currently-executing thread and is only ever the main
  // thread or one that is live: `luaV_execute` sets it on entry and puts the
  // previous one back on exit. Collecting the thread it happens to name breaks
  // that, and every later `GetActiveCState()` then hands out a freed
  // `lua_State` whose `top` points into whatever the allocator did with the
  // block - the observed fault was a push through a `top` sitting in the
  // uncommitted tail of a heap segment.
  global_State* const globalState = state->l_G;
  if (globalState != nullptr && globalState->lstate == thread) {
    globalState->lstate = globalState->mainthread;
  }

  // Added in our engine implementation: a coroutine's wrapper (`BindCoroutineState`) has no other
  // owner. A ForkThread state belongs to its task and clears `stateUserData` when it dies.
  if (thread->stateUserData != nullptr) {
    if (thread->stateUserData->m_luaTask == nullptr) {
      delete thread->stateUserData;
      thread->stateUserData = nullptr;
    }
  }

  luaF_close(thread, thread->stack);
  FreeThreadBlocks(state, thread);
}

/**
 * Binds a stream to its reader. The buffer starts empty, so the first read
 * pulls a block.
 */
void luaZ_init(
  ZIO* const stream,
  const lua_Chunkreader reader,
  void* const data,
  const char* const name
)
{
  stream->reader = reader;
  stream->readerData = data;
  stream->chunkName = name;
  stream->remainingBytes = 0;
  stream->cursor = nullptr;
}

/**
 * Pulls the next block from the reader and returns its first byte, already
 * consumed. An empty or absent block is end of stream.
 */
int luaZ_fill(
  ZIO* const stream
)
{
  size_t available = 0;
  const char* const block = stream->reader(nullptr, stream->readerData, &available);

  if (block == nullptr || available == 0u) {
    return kLuaEndOfStream;
  }

  stream->remainingBytes = available - 1u;
  stream->cursor = block + 1;
  return static_cast<unsigned char>(*block);
}

/**
 * Peeks the next byte without consuming it. Refilling consumes one, so it is
 * pushed back.
 */
int luaZ_lookahead(
  ZIO* const stream
)
{
  if (stream->remainingBytes == 0) {
    if (luaZ_fill(stream) == kLuaEndOfStream) {
      return kLuaEndOfStream;
    }

    ++stream->remainingBytes;
    --stream->cursor;
  }

  return static_cast<unsigned char>(*stream->cursor);
}
/**
 * Formats a string onto the Lua stack. The API entry gives the collector a
 * chance to run first, which the internal luaO_pushvfstring does not.
 */
const char* lua_pushvfstring(
  lua_State* const state,
  const char* const fmt,
  va_list argp
)
{
  luaC_checkGC(state);
  return luaO_pushvfstring(state, fmt, argp);
}

/**
 * The varargs form of lua_pushvfstring.
 */
const char* lua_pushfstring(
  lua_State* const state,
  const char* const fmt,
  ...
)
{
  va_list argp;
  va_start(argp, fmt);
  luaC_checkGC(state);
  const char* const result = luaO_pushvfstring(state, fmt, argp);
  va_end(argp);
  return result;
}

/**
 * Reads a stack slot as a string, converting a number in place if that is what is there.
 */
const char* lua_tostring(
  lua_State* const state,
  const int idx
)
{
  TObject* object = nullptr;
  if (idx <= 0) {
    object = negindex(state, idx);
  } else {
    object = &state->base[idx - 1];
    if (object >= state->top) {
      return nullptr;
    }
  }

  if (object == nullptr) {
    return nullptr;
  }

  if (object->tt == LUA_TSTRING) {
    return static_cast<const TString*>(object->value.p)->str;
  }

  const char* result = nullptr;
  LuaNoteUpvalueWritten(state, idx); // Added in our engine implementation
  if (luaV_tostring(state, object) != 0) {
    result = static_cast<const TString*>(object->value.p)->str;
  }

  luaC_checkGC(state);
  return result;
}

/**
 * Defined in LuaParser.cpp, alongside f_parser and SParser.
 */
int luaD_protectedparser(lua_State* L, ZIO* z, int bin);

/**
 * Compiles a chunk pulled from `reader`. One byte of lookahead decides whether it is precompiled - a leading ESC marks
 * a binary chunk - so source and bytecode load through the same entry point.
 */
int lua_load(
  lua_State* const state,
  const lua_Chunkreader reader,
  void* const data,
  const char* chunkname
)
{
  constexpr int kLuaSignatureFirstByte = 0x1B;

  if (chunkname == nullptr) {
    chunkname = "?";
  }

  ZIO stream;
  luaZ_init(&stream, reader, data, chunkname);
  const int first = luaZ_lookahead(&stream);
  return luaD_protectedparser(state, &stream, first == kLuaSignatureFirstByte);
}

/**
 * The other direction from `lua_load`: takes the function on top of the stack and writes its compiled form out through
 * `writer`.
 */
int lua_dump(
  lua_State* const state,
  const lua_Chunkwriter writer,
  void* const data
)
{
  const TObject* const function = state->top - 1;
  if (function->tt != LUA_TFUNCTION) {
    return 0;
  }

  const Closure* const closure = static_cast<const Closure*>(function->value.p);
  if (closure->l.nupvalues != 0) {
    return 0;
  }

  LuaPlus::luaU_dump(state, closure->l.p, writer, data);
  return 1;
}

/**
 * One block of a file being loaded. luaL_loadfile keeps this on its own
 * stack and hands it to lua_load as the reader's state.
 */
struct LuaLoadFileState
{
  FILE* f;
  char buff[512];
};

/**
 * The whole of a string being loaded, handed over in one go.
 */
struct LuaLoadStringState
{
  const char* s;
  size_t size;
};

/**
 * Reader for luaL_loadfile: hands over one buffer's worth at a time.
 */
const char* getWF(
  lua_State* const state,
  void* const data,
  size_t* const size
)
{
  (void)state;
  auto* const lf = static_cast<LuaLoadFileState*>(data);
  if (std::feof(lf->f) != 0) {
    return nullptr;
  }

  *size = std::fread(lf->buff, 1u, sizeof(lf->buff), lf->f);
  return (*size > 0u) ? lf->buff : nullptr;
}

/**
 * Reader for luaL_loadbuffer: the whole string once, then end of stream.
 */
const char* getS(
  lua_State* const state,
  void* const data,
  size_t* const size
)
{
  (void)state;
  auto* const ls = static_cast<LuaLoadStringState*>(data);
  if (ls->size == 0u) {
    return nullptr;
  }

  *size = ls->size;
  ls->size = 0u;
  return ls->s;
}

/**
 * Replaces the pushed chunk name with "cannot read <file>: <reason>" and
 * reports it as a file error. The name is skipped past its `@` marker.
 */
int errfile(
  lua_State* const state,
  const int fnameindex
)
{
  const char* const filename = lua_tostring(state, fnameindex) + 1;
  lua_pushfstring(state, "cannot read %s: %s", filename, std::strerror(errno));
  lua_remove(state, fnameindex);
  return LUA_ERRFILE;
}

/**
 * Loads a chunk from a file, or from stdin when `filename` is null. The chunk name is pushed first so an error can name
 * the file even if opening it failed.
 */
int luaL_loadfile(
  lua_State* const state,
  const char* const filename
)
{
  const int fnameindex = lua_gettop(state) + 1; // where the chunk name lands

  LuaLoadFileState lf;
  if (filename != nullptr) {
    lua_pushfstring(state, "@%s", filename);
    lf.f = LuaIoPath(filename).Open("r"); // LuaObjectIoLib.inl: POSIX paths as Windows finds them, Windows UTF-8
  } else {
    lua_pushlstring(state, "=stdin", 6u);
    lf.f = stdin;
  }

  if (lf.f == nullptr) {
    return errfile(state, fnameindex);
  }

  const int first = std::getc(lf.f);
  /**
   * `std::ungetc(first, lf.f)` below compiles to these two out-of-line MSVC8
   * CRT stdio bodies. Reached from this call site (the classic `luaL_loadfile`
   * shebang-line peek: read one byte, push it back, then decide text- vs
   * binary-mode reopen) and from the `io.read(0)`-style peek at `LuaObject.cpp`
   * ~line 6112.
   */
  std::ungetc(first, lf.f);
  if (std::isspace(first) == 0 && std::isprint(first) == 0 && lf.f != stdin) {
    std::fclose(lf.f);
    lf.f = LuaIoPath(filename).Open("rb");
    if (lf.f == nullptr) {
      return errfile(state, fnameindex);
    }
  }

  const int status = lua_load(state, getWF, &lf, lua_tostring(state, -1));

  const int readstatus = std::ferror(lf.f);
  if (lf.f != stdin) {
    std::fclose(lf.f);
  }
  if (readstatus != 0) {
    lua_settop(state, fnameindex); // drop whatever the load left behind
    return errfile(state, fnameindex);
  }

  lua_remove(state, fnameindex);
  return status;
}

/**
 * Loads a chunk from memory.
 */
int luaL_loadbuffer(
  lua_State* const state,
  const char* const buff,
  const size_t size,
  const char* const name
)
{
  LuaLoadStringState ls;
  ls.s = buff;
  ls.size = size;
  return lua_load(state, getS, &ls, name);
}

/**
 * Copies `n` bytes out of the stream, pulling blocks as needed. Returns 0 on success, or how many bytes were still
 * wanted when the stream ended - so a non-zero result is a short read, not a count.
 */
size_t luaZ_read(
  ZIO* const stream,
  void* buffer,
  size_t n
)
{
  while (n != 0u) {
    if (stream->remainingBytes == 0) {
      if (luaZ_fill(stream) == kLuaEndOfStream) {
        return n;
      }

      ++stream->remainingBytes;
      --stream->cursor;
    }

    const size_t chunk = (n <= stream->remainingBytes) ? n : stream->remainingBytes;
    // Byte-stream chunk copy from the reader cursor.
    std::copy_n(static_cast<const char*>(stream->cursor), chunk, static_cast<char*>(buffer));

    stream->remainingBytes -= chunk;
    stream->cursor += chunk;
    buffer = static_cast<char*>(buffer) + chunk;
    n -= chunk;
  }

  return 0u;
}

/**
 * Reserves stack room or raises "stack overflow", naming what wanted it.
 */
void luaL_checkstack(
  lua_State* const state,
  const int space,
  const char* const message
)
{
  if (lua_checkstack(state, space) == 0) {
    luaL_error(state, "stack overflow (%s)", message);
  }
}

/**
 * Pushes the registry entry a named metatable was registered under.
 */
void luaL_getmetatable(
  lua_State* const state,
  const char* const tname
)
{
  lua_pushstring(state, tname);
  lua_rawget(state, LUA_REGISTRYINDEX);
}

/**
 * Allocates a Lua closure sized for `nelems` upvalues, links it for collection, and captures the environment it was
 * created in. The prototype and the upvalue array are filled in by the caller.
 */
Closure* luaF_newLclosure(
  lua_State* const state,
  const int nelems,
  const TObject* const environment
)
{
  auto* const closure = static_cast<Closure*>(luaM_reallocblock(state, nullptr, {0u, 0u}, sizeLclosure(nelems)));

  luaC_link(state, valtogco(closure), LUA_TFUNCTION);

  closure->l.g = *environment;
  closure->l.nupvalues = static_cast<lu_byte>(nelems);
  return closure;
}

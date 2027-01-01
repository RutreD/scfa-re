// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// lua_TailDispatch, a function for each instruction, beside the loop: what leaves the interpreter in the middle of an
// instruction (errors, C++ exceptions, yields, hooks, a stack that moves) gives the same text, a call from Lua to Lua
// takes no native stack, and a crash report's walk gets from inside an instruction to the C++ code that ran the script.

#include "LuaTestSupport.h"

#include "lua/LuaRuntimeTypes.h"
#include "platform/PlatformDefines.h"
#include "scfa/core/utils/Logging.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

#if SCFA_PLATFORM_WINDOWS
#include <Windows.h>
#else
#include "platform/posix/Backtrace.h"
#include "platform/posix/FatalSignals.h"

#include <csetjmp>
#include <csignal>
#endif

#if defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
#define SCFA_TEST_SANITIZED 1
#endif
#endif
#if !defined(SCFA_TEST_SANITIZED) && (!SCFA_PLATFORM_WINDOWS || SCFA_ARCH_X64)
#define SCFA_TEST_FAULTS 1
#endif

namespace moho
{
  extern bool lua_LeanInterpreter;
  extern bool lua_TailDispatch;
} // namespace moho

namespace
{
  std::vector<std::uintptr_t> gStackSeen; // where the native stack was at each call of `here`
  std::array<void*, 256> gFrames{};       // the last walk
  int gFrameCount = 0;
  /**
   * Whether a walk out of the interpreter works there is not shown yet: no machine with it was at hand.
   */
  constexpr bool kWalkNotShown = SCFA_PLATFORM_ANDROID && SCFA_ARCH_ARM64;
  void* gRanFrom = nullptr; // the return address of the C++ function that ran the script
  void* const kBadAddress = reinterpret_cast<void*>(std::uintptr_t{0x40});

  int Here(
    lua_State* const
  )
  {
    // With a sanitizer a local variable may lie outside the native stack, so ask for the frame itself.
    const auto frame = reinterpret_cast<std::uintptr_t>(__builtin_frame_address(0));
    gStackSeen.push_back(frame);
    return 0;
  }

  int ThrowCpp(
    lua_State* const L
  )
  {
    throw std::runtime_error(std::string("thrown by C++: ") + lua_tostring(L, 1));
  }

  /**
   * `active()`: whether the thread that called is the one the collector and the crash report take as running.
   */
  int Active(
    lua_State* const L
  )
  {
    lua_pushboolean(L, L->l_G->lstate == L ? 1 : 0);
    return 1;
  }

  int Raise(
    lua_State* const L
  )
  {
    lua_settop(L, 1);
    return lua_error(L);
  }

  int Walk(
    lua_State* const
  )
  {
#if SCFA_PLATFORM_WINDOWS
    gFrameCount = ::RtlCaptureStackBackTrace(0, 200, gFrames.data(), nullptr);
#else
    gFrameCount = platform::posix::Backtrace(gFrames.data(), static_cast<int>(gFrames.size()));
#endif
    return 0;
  }

  /**
   * `spoil(f)`: the first upvalue of `f` points nowhere, so the next read of it faults inside its instruction.
   */
  int Spoil(
    lua_State* const L
  )
  {
    static_cast<GCObject*>(L->base[0].value.p)->cl.l.upvals[0]->v = static_cast<LuaPlus::TObject*>(kBadAddress);
    return 0;
  }

  /**
   * `outer(f, has)`: `f` loses its outer variables, or gets them back.
   */
  int Outer(
    lua_State* const L
  )
  {
    LClosure& function = static_cast<GCObject*>(L->base[0].value.p)->cl.l;
    function.nupvalues = lua_toboolean(L, 2) != 0 ? function.p->nups : lu_byte{0};
    return 0;
  }

  /**
   * The log's lines about functions that lack an outer variable.
   */
  class MissingOuterLines final : public scfa::LogTarget
  {
  public:
    MissingOuterLines()
      : scfa::LogTarget(true)
    {}

    void OnMessage(
      const scfa::LogSeverity,
      const fa::string& message,
      const fa::vector<fa::string>&,
      const int
    ) override
    {
      const std::string text = message.c_str();
      if (text.find("the function lacks an outer variable") != std::string::npos) {
        lines += text + '\n';
      }
    }

    std::string lines;
  };

  /**
   * A value that says it is a table and has no memory behind it.
   */
  int BadTable(
    lua_State* const L
  )
  {
    lua_pushnil(L);
    L->top[-1].tt = LUA_TTABLE;
    L->top[-1].value.p = kBadAddress;
    return 1;
  }

  void AddFunctions(
    lua_State* const L
  )
  {
    struct Entry
    {
      const char* name;
      lua_CFunction function;
    };
    for (const Entry entry :
         {Entry{"here", &Here},
          Entry{"throwcpp", &ThrowCpp},
          Entry{"raise", &Raise},
          Entry{"active", &Active},
          Entry{"walk", &Walk},
          Entry{"spoil", &Spoil},
          Entry{"outer", &Outer},
          Entry{"badtable", &BadTable}}) {
      lua_pushstring(L, entry.name);
      lua_pushcclosure(L, entry.function, 0);
      lua_settable(L, LUA_GLOBALSINDEX);
    }
  }

  bool WalkReachedTheCaller()
  {
    return std::find(gFrames.begin(), gFrames.begin() + gFrameCount, gRanFrom) != gFrames.begin() + gFrameCount;
  }

  /**
   * Runs the function on the stack's top and notes where it was called from.
   */
  [[gnu::noinline]] void RunFromHere(
    lua_State* const L
  )
  {
    gRanFrom = __builtin_return_address(0);
    lua_call(L, 0, 0);
    gFrameCount += 0; // the call above is no tail call
  }

#if defined(SCFA_TEST_FAULTS)
#if SCFA_PLATFORM_WINDOWS
  /**
   * The walk a crash report makes, from the state of the processor at the fault.
   */
  int WalkFault(
    const EXCEPTION_POINTERS* const fault
  )
  {
    if (fault->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION) {
      return EXCEPTION_CONTINUE_SEARCH;
    }
    CONTEXT context = *fault->ContextRecord;
    for (gFrameCount = 0; gFrameCount < 200 && context.Rip != 0; ++gFrameCount) {
      gFrames[static_cast<std::size_t>(gFrameCount)] = reinterpret_cast<void*>(context.Rip);
      DWORD64 image = 0;
      if (RUNTIME_FUNCTION* const entry = ::RtlLookupFunctionEntry(context.Rip, &image, nullptr); entry != nullptr) {
        void* handler = nullptr;
        DWORD64 frame = 0;
        (void)::RtlVirtualUnwind(UNW_FLAG_NHANDLER, image, context.Rip, entry, &context, &handler, &frame, nullptr);
      } else { // a function without a frame: the return address is on top
        context.Rip = *reinterpret_cast<const DWORD64*>(context.Rsp);
        context.Rsp += 8;
      }
    }
    return EXCEPTION_EXECUTE_HANDLER;
  }

  bool Faults(
    lua_State* const L
  )
  {
    __try {
      RunFromHere(L);
    } __except (WalkFault(GetExceptionInformation())) {
      return true;
    }
    return false;
  }
#else
  sigjmp_buf gAfterFault;

  void OnFault(
    int,
    siginfo_t*,
    void*
  )
  {
    gFrameCount = platform::posix::Backtrace(gFrames.data(), static_cast<int>(gFrames.size()));
    siglongjmp(gAfterFault, 1);
  }

  bool Faults(
    lua_State* const L
  )
  {
    constexpr std::array signals{SIGSEGV, SIGBUS};
    std::array<struct sigaction, signals.size()> earlier{};
    EXPECT_EQ(platform::posix::TakeSignals(&OnFault, 0, signals, earlier), 0);
    volatile bool faulted = true;
    if (sigsetjmp(gAfterFault, 1) == 0) {
      RunFromHere(L);
      faulted = false;
    }
    for (std::size_t index = 0; index < signals.size(); ++index) {
      platform::posix::GiveSignalBack(signals[index], earlier[index]);
    }
    return faulted;
  }
#endif
#endif

  constexpr const char* kScript = R"lua(
    local out = {}
    local function show(v)
      if type(v) == 'table' or type(v) == 'function' or type(v) == 'thread' or type(v) == 'userdata' then return type(v) end
      return type(v) .. '=' .. tostring(v)
    end
    local function note(name, ...)
      local text = name .. ':'
      for i = 1, arg.n do text = text .. ' ' .. show(arg[i]) end
      table.insert(out, text)
    end
    -- twice: the second time in a coroutine, whose calls return the short way, as no variable of its own is captured
    local function case(name, f, ...)
      note(name, pcall(f, unpack(arg)))
      note(name .. ' after', 1 + 1, type(out))
      note(name .. ' apart', coroutine.resume(coroutine.create(function() return pcall(f, unpack(arg)) end)))
    end
    local none, tab, text = nil, {}, 'x'

    -- an error in the middle of each kind of instruction
    case('index', function() local a = 1 return none.x end)
    case('index number', function() return none[3] end)
    case('global index', function() return nothere.x end)
    case('self', function() return none:method() end)
    case('store', function() none.x = 1 end)
    case('nil key', function() tab[nil] = 1 end)
    case('nan key', function() tab[0/0] = 1 end)
    case('add', function() return tab + 1 end)
    case('sub', function() return 1 - text end)
    case('mul', function() return tab * tab end)
    case('div', function() return none / 2 end)
    case('minus', function() return -tab end)
    case('concat', function() return 'a' .. 'b' .. tab end)
    case('less', function() return tab < 1 end)
    case('less equal', function() return 'a' <= 1 end)
    case('call', function() none() end)
    case('call twice', function() local function f() tab.missing() end f() end)
    case('tail call', function() return none() end)
    case('for start', function() for i = tab, 2 do end end)
    case('for limit', function() for i = 1, tab do end end)
    case('for step', function() for i = 1, 2, 'z' do end end)
    case('for in', function() for k in 5 do end end)

    -- the line that an error names, with calls and other instructions on the lines around it
    local lines = { 'b = none.x', 'b = none[1]', 'b = nothere.x', 'b = none:go()', 'none.x = 1', 'tab[nil] = 1', 'b = tab + 1',
      'b = 1 - tab', 'b = tab * 2', 'b = 2 / tab', 'b = -tab', 'b = "a" .. tab', 'b = tab < 1', 'b = 1 <= tab', 'none()', 'b = tab.x()',
      'b = up.x.y', 'for i = tab, 2 do end', 'for k in 5 do end', 'b = angry.key', 'b = angry[2]', 'angry.key = 1', 'b = angry + 1',
      'b = angry()', 'raise("here")', 'b = tostring(raise("there"))' }
    angry = setmetatable({}, { __index = function(t, k) raise('no index') end, __newindex = function() raise('no store') end,
      __add = function() raise('no sum') end, __call = function() raise('no call') end })
    for i = 1, table.getn(lines) do
      local source = 'local up, tab, none = {}, {}, nil\nreturn function()\nlocal a = tostring(1)\nlocal b = a\n' .. lines[i] ..
        '\nb = tostring(b)\na = b\nend'
      local ok, why = pcall(loadstring(source, '=lines')())
      note('line ' .. i, ok, why)
    end

    -- as many results as the caller takes, from Lua to Lua
    local function no() end
    local function two(a) return a, a + 1 end
    local function five() local a, b = two(1) return a, b, two(7), two(8) end
    local function count(...) return arg.n, arg[1], arg[arg.n] end
    local function pass(a) return two(a) end
    case('open results', function() -- nothing in here is captured, for the short return
      local t = { two(1), five() }
      local a, b, c, d = pass(3)
      return count(no()), count(1, no()), count(two(5)), count(five()), count(0, five()), count(pass(6)), table.getn(t), a, b, c, d,
        count(count(five()))
    end)

    -- thrown by a C function, some calls down, and by a metamethod
    local function down(n, f, v) if n == 0 then f(v) else down(n - 1, f, v) end return n end
    case('error', down, 5, error, 'by error')
    case('raise', down, 5, raise, 'by lua_error')
    case('raise table', function() local ok, e = pcall(down, 3, raise, { code = 7 }) return ok, e.code end)
    case('raise nil', down, 2, raise, nil)
    local angry = setmetatable({}, { __index = function(t, k) raise('no ' .. tostring(k)) end,
      __newindex = function(t, k, v) raise('not ' .. tostring(k)) end, __add = function() raise('no sum') end,
      __concat = function() raise('no text') end, __lt = function() raise('no order') end,
      __eq = function() raise('no equal') end, __call = function(self, a) raise('no call ' .. tostring(a)) end,
      __unm = function() raise('no minus') end })
    local other = setmetatable({}, getmetatable(angry))
    case('meta index', function() return angry.key end)
    case('meta index number', function() return angry[2] end)
    case('meta store', function() angry.key = 1 end)
    case('meta add', function() return angry + 1 end)
    case('meta concat', function() return 'a' .. angry end)
    case('meta less', function() return angry < other end)
    case('meta equal', function() return angry == other end)
    case('meta call', function() return angry(4) end)
    case('meta minus', function() return -angry end)
    case('nested', function()
      local a, b = pcall(function() local c, d = pcall(raise, 'inner') raise('outer after ' .. tostring(d)) end)
      return a, b
    end)
    local upvalue = 0
    case('open upvalues', function()
      local a, f = 1, nil
      local ok = pcall(function() local b = 5 f = function() b = b + 1 a = a + 1 return a + b end raise('leaves b open') end)
      return ok, f(), f(), a
    end)

    -- yields out of a call, a loop's iterator, a method and a tail call; and where none can be
    case('yield', function()
      local co = coroutine.create(function(a, b)
        local c = coroutine.yield(a + b)
        local d, e = coroutine.yield(c * 2)
        for i = 1, 3 do d = d + coroutine.yield(i, d) end
        return 'done', d, e
      end)
      local text = ''
      for i = 1, 8 do
        local r = { coroutine.resume(co, i, i + 1) }
        for k = 1, table.getn(r) do text = text .. ' ' .. tostring(r[k]) end
        text = text .. ' ' .. coroutine.status(co) .. ';'
      end
      return text
    end)
    case('yield in a method', function()
      local object = { n = 3 }
      function object:step(v) self.n = self.n + coroutine.yield(self.n) + v return self.n end
      local co = coroutine.wrap(function() for i = 1, 3 do object:step(i) end return object:step(10) end)
      return co(), co(1), co(2), co(3), co(4)
    end)
    case('yield as iterator', function()
      local co = coroutine.wrap(function() for i = 1, 5 do coroutine.yield(i, i * i) end end)
      local sum = 0
      for i, square in co do sum = sum + square end
      return sum
    end)
    case('yield in a metamethod', function()
      local t = setmetatable({}, { __index = function(t, k) return coroutine.yield(k) end })
      local co = coroutine.create(function() return t.key end)
      return coroutine.resume(co)
    end)
    case('error in a coroutine', function()
      local co = coroutine.create(function() coroutine.yield(1) down(4, raise, 'in it') end)
      local a, b = coroutine.resume(co)
      local c, d = coroutine.resume(co)
      return a, b, c, d, coroutine.status(co), coroutine.resume(co)
    end)
    case('yield by a tail call', function()
      local function ask(a, b) return coroutine.yield(a, b) end
      local function again(a) return ask(a, 'again') end
      local co = coroutine.create(function(a)
        for i = 1, 4 do local b, c = again(a) a = a * 2 + b + (c or 0) end
        return ask(a, 'last')
      end)
      local text = ''
      for i = 1, 7 do
        local r = { coroutine.resume(co, i, i > 3 and i or nil) }
        for k = 1, table.getn(r) do text = text .. ' ' .. tostring(r[k]) end
        text = text .. ' ' .. coroutine.status(co) .. ';'
      end
      return text
    end)
    case('many coroutines', function()
      local all, sum = {}, 0
      for i = 1, 200 do all[i] = coroutine.wrap(function(n) while true do n = n + coroutine.yield(n) end end) end
      for round = 1, 5 do for i = 1, 200 do sum = sum + all[i](i) end end
      return sum
    end)

    -- the running thread, after errors three Lua calls down
    case('active', function()
      local function three() raise('third') end
      local function two() three() end
      local function one() two() end
      local a = active()
      local ok, why = pcall(one)
      local b = active()
      local co = coroutine.create(function()
        local c = active()
        local bad = pcall(one)
        coroutine.yield(c, bad, active())
        one()
      end)
      local r = { coroutine.resume(co) }
      local d = active()
      local s = { coroutine.resume(co) }
      return a, ok, why, b, r[1], r[2], r[3], r[4], d, s[1], s[2], active()
    end)

    -- the stack and the list of frames grow, and move, in the middle of calls
    local function deep(n, a) if n == 0 then return 0 end local b, c = a, n local r = deep(n - 1, b) return r + c - b end
    case('deep', deep, 3000, 1)
    case('deep in a coroutine', function() return coroutine.wrap(function() return deep(3000, 2) end)() end)
    case('deep with an open upvalue', function()
      local seen = 0
      local function f(n) local mine = n local g = function() mine = mine + 1 return mine end if n > 0 then f(n - 1) end seen = seen + g() end
      f(1500)
      return seen
    end)
    case('many arguments', function()
      local t = {} for i = 1, 3000 do t[i] = i end
      local function count(...) local s = 0 for i = 1, arg.n do s = s + arg[i] end return s, arg.n end
      return count(unpack(t))
    end)
    case('many results', function() local t = {} for i = 1, 3000 do t[i] = i end local r = { unpack(t) } return table.getn(r), r[3000] end)
    case('no end', function()
      local depth = 0
      local function f() depth = depth + 1 return 1 + f() end
      local ok, why = pcall(f)
      return ok, why, depth
    end)
    case('no end, twice, with arguments', function()
      local depth = 0
      local function f(a, b, c) depth = depth + 1 local d, e, g = a, b, c f(d, e, g) return a end
      local a, b = pcall(f, 1, 2, 3)
      local first = depth
      local c, d = pcall(f, 1, 2, 3)
      return a, b, first, c, d, depth
    end)
    case('no end in a coroutine', function()
      local depth = 0
      local function f() depth = depth + 1 return 1 + f() end
      local ok, why = coroutine.resume(coroutine.create(f))
      return ok, why, depth
    end)
    case('no end, by a metamethod', function()
      local depth = 0
      local t = setmetatable({}, { __index = function(t, k) depth = depth + 1 return t[k + 1] end })
      local ok, why = pcall(function() return t[1] end)
      return ok, why, depth
    end)
    case('tail calls', function() local function f(n) if n == 0 then return 'end' end return f(n - 1) end return f(100000) end)

    -- hooks that start and stop inside the instructions
    local function traced(mask, count, f)
      local trace, n = {}, 0
      debug.sethook(function(what, line) n = n + 1 if n <= 60 then trace[n] = what .. (line or '') end end, mask, count)
      pcall(f)
      debug.sethook()
      return n, table.concat(trace, ' ')
    end
    local function work() local s = 0 for i = 1, 3 do s = s + i end for k in { 1, 2 } do s = s + k end return s .. 'e' end
    note('hook lines', traced('l', 0, work))
    note('hook counts', traced('', 1, work))
    note('hook calls', traced('cr', 0, function() work() work() end))
    note('hook all', traced('crl', 3, function() work() raise('stops') end))
    case('error in a hook', function()
      debug.sethook(function() debug.sethook() raise('by the hook') end, 'l')
      local a = 1
      a = a + 1
      return a
    end)
    debug.sethook()
    return table.concat(out, '\n')
  )lua";

  /**
   * Reads by number of what a table lacks, of nil and of what is no table, with and without something behind them.
   */
  constexpr const char* kAbsentScript = R"lua(
    local out = {}
    local holes, sparse, empty, none = { 1, nil, 3 }, {}, {}, nil
    for _, k in { -30, -1, 0, 0.5, 7, 1000, 16777216, 3e9 } do sparse[k] = 'at ' .. k end
    sparse[7] = nil -- its place stays
    local keys = { -31, -30, -1, 0, -0, 0.5, 0.25, 1, 1.5, 2, 3, 4, 7, 8, 1000, 1001, 16777216, 3e9, -3e9, 1e30, 1 / 0, -1 / 0, 0 / 0 }
    local function read(name)
      for i = 1, table.getn(keys) do
        local k = keys[i]
        table.insert(out, name .. i .. ' ' .. tostring(holes[k]) .. ' ' .. tostring(sparse[k]) .. ' ' .. tostring(empty[k])
          .. ' ' .. tostring(none[k]) .. ' ' .. tostring(sparse[k][k]) .. ' ' .. tostring(none.x))
        none = none[k] -- into the variable that is read
      end
    end
    read('plain ')
    read('again ')
    local of_tables, of_nil = getmetatable(holes), getmetatable(nil)
    local function behind(value, name)
      of_tables.__index = value
      read(name .. ' tables ')
      of_tables.__index = nil
      read(name .. ' tables after ')
      -- in what nil has by its type, and behind that
      of_nil.__index = value
      read(name .. ' in nil ')
      of_nil[8] = 'kept by nil'
      read(name .. ' in nil, 8 too ')
      of_nil.__index = nil
      read(name .. ' 8 in nil ')
      local over = getmetatable(of_nil)
      setmetatable(of_nil, { __index = value })
      read(name .. ' behind nil, 8 in it ')
      of_nil[8] = nil
      read(name .. ' behind nil ')
      setmetatable(of_nil, over)
      read(name .. ' nil after ')
      -- between two reads of one loop
      local mine = { {}, {} }
      setmetatable(of_nil, mine[1])
      local row = setmetatable({}, mine[2])
      for i = 1, 9 do
        table.insert(out, name .. ' loop ' .. i .. ' ' .. tostring(none[4]) .. ' ' .. tostring(row[4]) .. ' ' .. tostring(row[0]))
        if i == 3 then mine[1].__index = value elseif i == 5 then mine[2].__index = value
        elseif i == 6 then mine[1].__index = nil elseif i == 8 then mine[2].__index = nil end
      end
      setmetatable(of_nil, over)
    end
    behind(setmetatable({ [4] = 'four', [8] = 'eight', [-31] = 'low' }, {}), 'table')
    behind(function(t, k) return k == 4 and 'called' or nil end, 'function')
    setmetatable(empty, { __index = function(t, k) return type(t) .. k end })
    setmetatable(sparse, { __index = holes })
    read('own ')
    -- the last two are userdata, as the engine's objects: with what their type has, and with something of its own
    local others = { 'x', 5, true, print, read, coroutine.create(read), newproxy(), newproxy(true) }
    for i = 1, table.getn(others) do
      local it, of = others[i], getmetatable(others[i])
      local name, numbers = type(it) .. ' ' .. i, { 1, 2, 0, -1, 0.5, 1e30, 0 / 0 }
      local function from(when)
        for j = 1, table.getn(numbers) do
          table.insert(out, name .. when .. j .. ' ' .. tostring(it[numbers[j]]))
        end
      end
      local function with(value, what)
        of.__index = value
        from(what .. ' asked ')
        of[1] = 'kept by ' .. name
        from(what .. ' asked, 1 kept ')
        of.__index = nil
        from(' 1 kept ')
        local over = getmetatable(of)
        setmetatable(of, { __index = value })
        from(what .. ' behind, 1 kept ')
        of[1] = nil
        from(what .. ' behind ')
        setmetatable(of, over)
        from(' plain ')
      end
      from(' first ')
      with(setmetatable({ 'one behind ' .. name, [0] = 'zero' }, {}), ' table')
      with(function(t, k) return type(t) .. ' asks for ' .. k end, ' function')
    end
    return table.concat(out, '\n')
  )lua";

  /**
   * Every line and count that hooks report, set and cleared inside calls in the middle of a line.
   */
  constexpr const char* kHookScript = R"lua(
    local trace = {}
    local function rec(what, line) table.insert(trace, what .. (line or '')) end
    local function mark(name) table.insert(trace, '<' .. name .. '>') end
    local modes = { { 'l', 0 }, { '', 1 }, { '', 3 }, { 'l', 1 }, { 'l', 4 }, { 'crl', 2 } }
    for m = 1, table.getn(modes) do
      local mask, count = modes[m][1], modes[m][2]
      local function on(v) debug.sethook(rec, mask, count) return v or 0 end
      local function off(v) debug.sethook() return v or 0 end
      mark('mode' .. m)

      -- set in the middle of a line, the rest of which and the next lines run in the frame that asked
      local function middle()
        local a = 1 + on(2) * 3 + 4
        a = a + 1
        local b = off(a) + 1 b = b + 2
        b = b * 2
        return a + b
      end
      middle()

      -- cleared and set again in one frame, on one line and on others
      mark('again')
      local function again(n)
        local a = on() + off() + on() + off()
        a = a + on()
        a = a + off() a = a + on() a = a + 1
        for i = 1, n do a = a + i if i == 2 then off() elseif i == 3 then on() end end
        a = a + off()
        a = a + 1
        return a
      end
      again(5)

      -- set two calls down, left on through both returns
      mark('returns')
      local function inner(x)
        x = x + 1
        local y = x + on(1) + 2
        y = y + 1
        return y
      end
      local function outer(x)
        local z = inner(x) + 1
        z = z + inner(z) + off()
        z = z + 2
        local w = inner(z) + inner(z)
        return w + 1
      end
      local s = outer(1) + 1
      s = s + 1
      off()
      s = s + 1

      -- through a tail call, a metamethod, an iterator, pcall and an error
      mark('others')
      local function tail(x) return inner(x) end
      local t = setmetatable({}, { __index = function(t, k) return on(k) end, __add = function(a, b) return off(7) end })
      s = s + tail(2)
      s = s + 1
      off()
      s = s + t[5] + 1
      s = s + (t + 1)
      s = s + 1
      for k in function(_, k) if not k then return on(1) + 1 elseif k == 2 then return off(3) + 3 end end do
        s = s + k
        s = s - 1
      end
      off()
      local ok = pcall(function() local x = on(1) x = x + 1 raise('gone') end)
      s = s + 1
      s = s + 2
      off()

      -- a coroutine that yields with the hook on
      mark('coroutine')
      local co = coroutine.wrap(function(a)
        a = a + on(1)
        local b = coroutine.yield(a)
        b = b + 1
        off()
        coroutine.yield(b)
        return on(1)
      end)
      s = s + co(1)
      s = s + 1
      s = s + co(2) + 1
      s = s + co()
      s = s + 1
      off()
      mark(tostring(s))
    end
    return table.concat(trace, ' ')
  )lua";

  class LuaTailDispatch : public scfa_lua_tests::LuaFixture
  {
  protected:
    /**
     * The text of `source` in a state of its own.
     */
    static std::string TextOf(
      const char* const source,
      const bool tail
    )
    {
      moho::lua_TailDispatch = tail;
      LuaPlus::LuaState fresh{LuaPlus::LuaState::LIB_BASE};
      lua_State* const L = fresh.GetCState();
      AddFunctions(L);
      const std::string text(source);
      if (luaL_loadbuffer(L, text.data(), text.size(), "=test") != 0 || LuaCallProtected(L, 0, 1) != 0) {
        const char* const error = lua_tostring(L, -1);
        return std::string("failed: ") + (error != nullptr ? error : "?");
      }
      const char* const result = lua_tostring(L, -1);
      return result != nullptr ? result : "nothing";
    }

    void TearDown() override
    {
      moho::lua_TailDispatch = tail_;
      moho::lua_LeanInterpreter = lean_;
      LuaFixture::TearDown();
    }

  private:
    bool tail_ = moho::lua_TailDispatch;
    bool lean_ = moho::lua_LeanInterpreter;
  };

  TEST_F(
    LuaTailDispatch,
    LeavingInTheMiddleOfAnInstructionIsTheSame
  )
  {
    const std::string loop = TextOf(kScript, false);
    ASSERT_GT(loop.size(), 5000u) << loop;
    ASSERT_NE(loop.rfind("failed: ", 0), 0u) << loop;
    EXPECT_EQ(loop, TextOf(kScript, true));
  }

  TEST_F(
    LuaTailDispatch,
    ANumberThatATableLacksReadsTheSame
  )
  {
    const std::string loop = TextOf(kAbsentScript, false);
    ASSERT_GT(loop.size(), 5000u) << loop;
    ASSERT_NE(loop.rfind("failed: ", 0), 0u) << loop;
    for (const char* const seen :
         {"four",
          "eight",
          "low",
          "called",
          "kept by nil",
          "table8",
          "kept by string 1",
          "kept by number 2",
          "kept by boolean 3",
          "kept by cfunction 4",
          "kept by function 5",
          "kept by thread 6",
          "kept by userdata 7",
          "kept by userdata 8",
          "one behind number 2",
          "one behind userdata 8",
          "userdata asks for 2",
          "table asks for 2"}) {
      EXPECT_NE(loop.find(seen), std::string::npos) << seen;
    }
    EXPECT_EQ(loop, TextOf(kAbsentScript, true));
  }

  TEST_F(
    LuaTailDispatch,
    HooksReportTheSameLinesAndCounts
  )
  {
    const std::string loop = TextOf(kHookScript, false);
    ASSERT_GT(loop.size(), 5000u) << loop;
    ASSERT_NE(loop.rfind("failed: ", 0), 0u) << loop;
    EXPECT_EQ(loop, TextOf(kHookScript, true));
    moho::lua_LeanInterpreter = false;
    EXPECT_EQ(loop, TextOf(kHookScript, false)); // and as the interpreter from before either
  }

  /**
   * An outer variable that a function lacks reads as nil and is not written, and the log says so once for each place,
   * whichever form got there first.
   */
  TEST_F(
    LuaTailDispatch,
    AMissingOuterVariableIsReportedOnceByBoth
  )
  {
    const std::string source = R"(
local kept = 1
local function get()
  local value = 'before'
  value = kept
  return value
end
local function set(value)
  kept = value
end
outer(get, false)
outer(set, false)
local without = tostring(get()) .. tostring(get())
set(5)
set(6)
outer(get, true)
outer(set, true)
local with = tostring(get())
set(7)
return without .. ' ' .. with .. ' ' .. tostring(get()))";
    LuaPlus::LuaState fresh{LuaPlus::LuaState::LIB_BASE};
    lua_State* const L = fresh.GetCState();
    AddFunctions(L);
    MissingOuterLines log;
    for (const bool tail : {false, true}) {
      ASSERT_EQ(luaL_loadbuffer(L, source.data(), source.size(), "=test"), 0); // stays, so each round has its own code
      for (const bool first : {true, false}) {
        moho::lua_TailDispatch = tail == first;
        log.lines.clear();
        lua_pushvalue(L, -1);
        ASSERT_EQ(LuaCallProtected(L, 0, 1), 0) << lua_tostring(L, -1);
        EXPECT_STREQ(lua_tostring(L, -1), "nilnil 1 7") << "lua_TailDispatch=" << moho::lua_TailDispatch;
        const std::string expected = first
          ? "Lua: =test(5): the function lacks an outer variable that it reads, so it takes nil\n"
            "Lua: =test(9): the function lacks an outer variable that it sets, so the value is lost\n"
          : "";
        EXPECT_EQ(log.lines, expected) << "lua_TailDispatch=" << moho::lua_TailDispatch;
        lua_settop(L, -2);
      }
    }
  }

  /**
   * A C++ exception that no pcall takes: it gets to the C++ code that ran the script, and Lua works after it.
   */
  TEST_F(
    LuaTailDispatch,
    ACppExceptionGetsThrough
  )
  {
    for (const bool tail : {false, true}) {
      moho::lua_TailDispatch = tail;
      LuaPlus::LuaState fresh{LuaPlus::LuaState::LIB_BASE};
      lua_State* const L = fresh.GetCState();
      AddFunctions(L);
      const lua_State* const active = L->l_G->lstate;
      const std::ptrdiff_t frame = L->ci - L->base_ci;
      const int top = lua_gettop(L);
      const std::string source =
        "local function f(n) if n == 0 then throwcpp('deep') end return 1 + f(n - 1) end f(20)";
      ASSERT_EQ(luaL_loadbuffer(L, source.data(), source.size(), "=test"), 0);
      std::string caught;
      try {
        lua_call(L, 0, 0);
      } catch (const std::runtime_error& error) {
        caught = error.what();
      }
      EXPECT_EQ(caught, "thrown by C++: deep") << "lua_TailDispatch=" << tail;
      EXPECT_EQ(L->l_G->lstate, active) << "lua_TailDispatch=" << tail;
      L->ci = L->base_ci + frame; // the frames that the exception left open
      L->base = L->ci->base;
      lua_settop(L, top);
      const std::string after = "return 'still ' .. 6 * 7";
      ASSERT_EQ(luaL_loadbuffer(L, after.data(), after.size(), "=test"), 0);
      ASSERT_EQ(LuaCallProtected(L, 0, 1), 0);
      EXPECT_STREQ(lua_tostring(L, -1), "still 42") << "lua_TailDispatch=" << tail;
    }
  }

  /**
   * Calls from Lua to Lua stay in the same native frame, and so do a million instructions in a row.
   */
  TEST_F(
    LuaTailDispatch,
    LuaCallsTakeNoNativeStack
  )
  {
    for (const bool tail : {false, true}) {
      gStackSeen.clear();
      EXPECT_EQ(
        TextOf(
          "local function f(n) here() if n > 0 then f(n - 1) end here() end f(2000) "
          "local s = 0 for i = 1, 300000 do s = s + 1 if s > 5 then s = 0 end end here() return 'ran'",
          tail
        ),
        "ran"
      );
      ASSERT_EQ(gStackSeen.size(), 4003u);
      const auto [lowest, highest] = std::minmax_element(gStackSeen.begin(), gStackSeen.end());
      EXPECT_LT(*highest - *lowest, 2000u) << "lua_TailDispatch=" << tail; // less than a byte for each of the calls
    }
  }

  /**
   * The walk from a C function that a script called, some Lua and C calls down.
   */
  TEST_F(
    LuaTailDispatch,
    AStackWalkGetsPastTheInstructions
  )
  {
    if (SCFA_PLATFORM_WINDOWS && !SCFA_ARCH_X64) {
      GTEST_SKIP() << "cannot work here: x86 has no such functions to get past, and the walk needs frame pointers";
    }
    if (kWalkNotShown) {
      GTEST_SKIP() << "not shown to work on Android arm64, whose unwinder is the C++ runtime's";
    }
    for (const bool tail : {false, true}) {
      moho::lua_TailDispatch = tail;
      LuaPlus::LuaState fresh{LuaPlus::LuaState::LIB_BASE};
      lua_State* const L = fresh.GetCState();
      AddFunctions(L);
      for (const std::string source :
           {"walk()",
            "local function f(n) if n == 0 then walk() else f(n - 1) end return n end f(5)",
            "pcall(function() table.foreach({ 1 }, function() walk() end) end)",
            "local t = setmetatable({}, { __index = function() walk() return 1 end }) local a = t.x",
            "for k in function() walk() end do end"}) {
        gFrameCount = 0;
        ASSERT_EQ(luaL_loadbuffer(L, source.data(), source.size(), "=test"), 0);
        RunFromHere(L);
        EXPECT_GT(gFrameCount, 4) << source;
        EXPECT_TRUE(WalkReachedTheCaller()) << source << " lua_TailDispatch=" << tail << ", frames " << gFrameCount;
      }
    }
  }

  /**
   * The same from a fault inside an instruction, as the crash report walks it.
   */
  TEST_F(
    LuaTailDispatch,
    AWalkFromAFaultInAnInstructionGetsOut
  )
  {
#if !defined(SCFA_TEST_FAULTS)
    GTEST_SKIP() << "cannot work here: a sanitizer takes the fault itself, and x86 has no such functions";
#else
    if (kWalkNotShown) {
      GTEST_SKIP() << "not shown to work on Android arm64, whose unwinder has to get out of a signal handler";
    }
    for (const bool tail : {false, true}) {
      for (const std::string source :
           {"local u = 1 local function f() local a = 2 return u end spoil(f) f()",
            "local t = badtable() local a = t.x",
            "local t = badtable() local function f(n) if n == 0 then return t.y end return 1 + f(n - 1) end f(4)",
            "local t = badtable() t.x = 5",
            "local t = badtable() local a = t[2]",
            "local t = badtable() t:method()"}) {
        moho::lua_TailDispatch = tail;
        // Kept: a fault leaves the state half changed, and closing it would read what was spoiled.
        auto* const broken = new LuaPlus::LuaState(LuaPlus::LuaState::LIB_BASE);
        static std::vector<LuaPlus::LuaState*> sBroken;
        sBroken.push_back(broken);
        lua_State* const L = broken->GetCState();
        AddFunctions(L);
        gFrameCount = 0;
        ASSERT_EQ(luaL_loadbuffer(L, source.data(), source.size(), "=test"), 0);
        ASSERT_TRUE(Faults(L)) << source;
        EXPECT_GT(gFrameCount, 2) << source;
        EXPECT_TRUE(WalkReachedTheCaller()) << source << " lua_TailDispatch=" << tail << ", frames " << gFrameCount;
      }
    }
#endif
  }
} // namespace

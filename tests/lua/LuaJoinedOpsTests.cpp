// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// lua_JoinedOps, instructions that run as one: random programs do the same with it and without it, down to the text and
// the line of each error, what lies on every stack, what a hook sees and how much memory is in use after each step.

#include "LuaTestSupport.h"

#include "lua/LuaJoinedOps.h"
#include "lua/LuaRuntimeTypes.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <cstdlib>
#include <initializer_list>
#include <string>
#include <utility>

namespace moho
{
  extern bool lua_LeanInterpreter;
  extern bool lua_TailDispatch;
  extern bool lua_JoinedOps;
  extern bool lua_QuickReturns;
  extern bool lua_TypeTests;
  extern bool lua_DeepIndex;
  extern bool lua_LoopAhead;
} // namespace moho

namespace
{
  namespace joined = lua::joined_ops;

  std::string gTrace; // what the running program did

  /**
   * The value for the trace: what differs from run to run, an address, is left out.
   */
  void Say(
    const LuaPlus::TObject& value
  )
  {
    switch (value.tt) {
    case LUA_TNIL:
      gTrace += '-';
      break;
    case LUA_TBOOLEAN:
      gTrace += value.value.b != 0 ? 'T' : 'F';
      break;
    case LUA_TNUMBER:
      gTrace += std::to_string(std::bit_cast<std::uint32_t>(static_cast<float>(value.value.n)));
      break;
    case LUA_TSTRING:
      gTrace += static_cast<const GCObject*>(value.value.p)->ts.str;
      break;
    default:
      gTrace += static_cast<char>('a' + value.tt);
      break;
    }
    gTrace += ' ';
  }

  /**
   * `note(...)`: its arguments and the memory in use.
   */
  int Note(
    lua_State* const L
  )
  {
    for (const LuaPlus::TObject* value = L->base; value < L->top; ++value) {
      Say(*value);
    }
    gTrace += '#' + std::to_string(L->l_G->nblocks) + '/' + std::to_string(L->l_G->GCthreshold) + '\n';
    return 0;
  }

  /**
   * `stack(...)`: every value of the running thread's stack, registers that nothing reads any more among them.
   */
  int Stack(
    lua_State* const L
  )
  {
    gTrace += "stack " + std::to_string(L->ci - L->base_ci) + ": ";
    for (const LuaPlus::TObject* value = L->stack; value < L->top; ++value) {
      Say(*value);
    }
    gTrace += '\n';
    lua_settop(L, 1); // it returns its first argument
    return 1;
  }

  /**
   * `collect()`: a whole collection now.
   */
  int Collect(
    lua_State* const L
  )
  {
    lua_setgcthreshold(L, 0);
    return 0;
  }

  /**
   * A random program: functions that read tables in every form that is joined, and in the ones around them.
   */
  class Writer
  {
  public:
    explicit Writer(
      const std::uint64_t seed
    )
      : state_(seed * 0x9E3779B97F4A7C15u + 1u)
    {}

    std::string Program()
    {
      text_ = kStart;
      const int functions = 3 + To(5);
      for (int f = 1; f <= functions; ++f) {
        Function(f);
      }
      text_ += "local count = " + std::to_string(functions) + kEnd;
      return text_;
    }

  private:
    /**
     * What the functions work on. `odd` has methods that are called in the middle of a read, a sum and a comparison:
     * one fails, one collects, one waits inside a coroutine, which is an error there.
     */
    static constexpr const char* kStart = R"lua(
function empty() end
weak = setmetatable({}, { __mode = 'v' })
local base = { a = 1, b = 'two', c = true, [3] = 'three' }
local odd = setmetatable({}, {
  __index = function(t, k)
    note('index', k)
    if k == 'b' then error('no b') elseif k == 'c' then collect() return { a = 1, 2, c = false }
    elseif k == 'd' then coroutine.yield('in the middle') elseif k == 2 then return base end
    stack()
    return k
  end,
  __add = function(x, y) stack() return 7 end,
  __lt = function(x, y) note('less') return type(x) == 'table' end,
  __eq = function(x, y) note('equal') return true end,
  __call = function(self, x) stack('called') return x, self end,
})
local behind = setmetatable({ a = 5 }, { __index = base })
local far = setmetatable({}, { __index = behind })
local last = setmetatable({}, { __index = setmetatable({}, { __index = odd }) })
base.t, base.u = { a = base, b = behind, c = far, 1, 2, behind, d = false }, odd
behind.t = { base, far, odd, 4, d = last, a = { a = true, b = 'b', 1, 2, 3 }, c = { false, true } }
g1, g2, g3, g4 = base, behind, 3, 'a'
fs, deep = {}, 0
g5 = { 1, 3, 2, 'a', 'b', a = 2, b = 'c', c = 3 }
local u1, u2, u3, u4, u5 = behind, 'a', 2, base, g5
)lua";
    static constexpr const char* kEnd = R"lua(
for round = 1, 3 do
  local hooked = 0
  if round == 2 then debug.sethook(function(what, line)
    hooked = hooked + 1
    if hooked < 400 then note(what, line or 0) end
  end, 'crl', 3) end
  for i = 1, count * 2 do
    if fs[i] then for _, args in { { base, 1, 'a' }, { behind, 'a', 2 }, { odd, 2, base }, { far, 'c', true }, { u5, 3, 'b' } } do
      deep = 0
      note(i, pcall(fs[i], args[1], args[2], args[3]))
      deep = 0
      local co = coroutine.create(fs[i])
      local ok, x, y = coroutine.resume(co, args[1], args[2], args[3])
      for again = 1, 3 do
        note('co', coroutine.status(co), ok, x, y)
        if coroutine.status(co) ~= 'suspended' then break end
        ok, x, y = coroutine.resume(co, args[again], again)
      end
    end end
  end
  debug.sethook()
  for i = 2, count, 2 do
    local code = string.dump(fs[i])
    note(string.len(code), code)
    fs[i + count] = loadstring(code)
  end
  collect()
  note('kept', weak[1], weak[2], weak[3], weak[4], weak[5])
end
)lua";

    int To(
      const int most
    ) // 1..most
    {
      state_ ^= state_ << 13u;
      state_ ^= state_ >> 7u;
      state_ ^= state_ << 17u;
      return static_cast<int>((state_ >> 16u) % static_cast<std::uint64_t>(most)) + 1;
    }

    std::string Of(
      const std::initializer_list<const char*> choices
    )
    {
      return *(choices.begin() + To(static_cast<int>(choices.size())) - 1);
    }

    std::string Local()
    {
      return "v" + std::to_string(To(kLocals));
    }

    std::string Table()
    {
      switch (To(10)) {
      case 1:
      case 2:
        return Of({"u1", "u4", "u5"});
      case 3:
        return Of({"g1", "g2"});
      default:
        return Local();
      }
    }

    std::string Key()
    {
      switch (To(6)) {
      case 1:
      case 2:
      case 3:
        return Of({".a", ".b", ".c", ".d", ".t", ".u", ".t", ".a"});
      case 4:
        return Of({"[1]", "[2]", "[3]", "[4]", "[0]", "[1.5]"});
      case 5:
        return "[" + Of({"u2", "u3", "g3", "g4", "'a'", "true"}) + "]";
      default:
        return "[" + Local() + "]";
      }
    }

    std::string Read()
    {
      std::string text = Table() + Key();
      while (To(3) == 1) {
        text += Key();
      }
      return text;
    }

    std::string Argument()
    {
      return To(3) == 1 ? Of({"1", "'a'", "true", "nil", "2.5", "'10'"}) : To(4) == 1 ? Read() : Local();
    }

    std::string Call()
    {
      const std::string arguments = To(4) == 1 ? "" : To(2) == 1 ? Argument() : Argument() + ", " + Argument();
      switch (To(7)) {
      case 1:
        return "stack(" + arguments + ")";
      case 2:
        return "type(" + Argument() + ")";
      case 3:
        return "fs[" + std::to_string(To(4)) + "](" + arguments + ")";
      case 4:
        return "empty(" + arguments + ")";
      case 5:
        return Local() + "(" + arguments + ")";
      case 6:
        return "inner(" + arguments + ")";
      default:
        return "coroutine.yield(" + arguments + ")";
      }
    }

    std::string Sum()
    {
      const std::string left = To(3) == 1 ? Of({"u3", "g3", "'4'"}) : Local();
      return left + " + " + (To(2) == 1 ? std::to_string(To(3)) : Local());
    }

    std::string Value()
    {
      switch (To(9)) {
      case 1:
      case 2:
      case 3:
        return Read();
      case 4:
        return Sum();
      case 5:
        return Call();
      case 6:
        return "(" + Table() + ")[" + Sum() + "]";
      case 7:
        return Of({"true", "false", "nil", "1", "2", "'a'", "'b'", "{ 1, 2, a = 1 }"});
      case 8:
        return Of({"u1", "u2", "u3", "g1", "g2", "g3"});
      default:
        return Local();
      }
    }

    std::string Condition()
    {
      switch (To(8)) {
      case 1:
      case 2:
        return (To(4) == 1 ? "not " : "") + Read();
      case 3:
        return (To(2) == 1 ? Read() : Local()) + Of({" == ", " ~= "}) + Of({"true", "false"});
      case 4:
        return Sum() + Of({" < ", " > ", " <= "}) + (To(2) == 1 ? "3" : Local());
      case 5:
        return Read() + Of({" and ", " or "}) + Read();
      case 6:
        return Value() + Of({" == ", " ~= "}) + Value();
      case 7:
        return "type(" + Argument() + ")" + Of({" == ", " ~= "}) + Of({"'table'", "'number'", "'nil'", "1", "u2"});
      default:
        return Local();
      }
    }

    void Line(
      const std::string& line
    )
    {
      text_ += line;
      text_ += To(5) == 1 ? ' ' : '\n'; // some lines hold more than one statement
    }

    void Statement(
      const int depth
    )
    {
      switch (To(depth > 2 ? 10 : 15)) {
      case 1:
      case 2:
      case 3:
        Line(Local() + " = " + Value());
        break;
      case 4:
        Line(Local() + ", " + Local() + " = " + Value() + ", " + Value());
        break;
      case 5:
        Line("pcall(function() local v7, v8 = v2, v3 " + Local() + " = " + Read() + " end)");
        break;
      case 6:
        Line("do local x = " + Call() + " " + Local() + " = x end");
        break;
      case 7:
        // Only a fixed key: where a table's address puts it decides when the other table grows.
        Line("u5" + Of({".a", ".b", ".t", ".e", "[1]", "[4]", "[6]", "[7]", "[0]", "[true]"}) + " = " + Local());
        break;
      case 8:
        Line("weak[" + std::to_string(To(5)) + "] = { " + Local() + " }");
        break;
      case 9:
        Line(Of({"stack()", "note(v1, v2, v3)", "collect()", "note(debug.getlocal(1, 2))"}));
        break;
      case 10: { // the value that `or` keeps goes to another register than the one just read
        const std::string read = Local();
        Line(read + " = " + Read() + " " + Local() + " = " + read + Of({" or ", " and "}) + Value());
        break;
      }
      case 11:
      case 12:
      case 13:
        Line("if " + Condition() + " then");
        Block(depth + 1);
        if (To(2) == 1) {
          Line("else");
          Block(depth + 1);
        }
        Line("end");
        break;
      case 14:
        Line("for i = 1, " + std::to_string(To(4)) + " do " + Local() + " = " + Of({"i", "u5[i]", "u5[i + 1]"}));
        Block(depth + 1);
        Line("end");
        break;
      default:
        Line("while " + Condition() + " do turns = turns + 1 if turns > 6 then break end");
        Block(depth + 1);
        Line("end");
        break;
      }
    }

    void Block(
      const int depth
    )
    {
      for (int n = To(3); n > 0; --n) {
        Statement(depth);
      }
    }

    void Function(
      const int index
    )
    {
      Line("fs[" + std::to_string(index) + "] = function(v1, v2, v3)");
      if (index % 2 == 0) { // one without outer variables, which string.dump takes
        Line("local u1, u2, u3, u4, u5 = g2, g4, g3, g1, g5");
      }
      Line("deep = deep + 1 if deep > 12 then deep = 0 error({}) end");
      Line("local v4, v5, v6, turns = u1, u2, u3, 0");
      Line(
        "local function inner(x, y) " + Local() + " = x " + Of({"return true", "return y", "u3 = y return u3", ""}) +
        " end"
      );
      for (int n = 3 + To(6); n > 0; --n) {
        Statement(0);
      }
      Line(To(3) == 1 ? "return " + Of({"true", "false"}) : To(2) == 1 ? "return " + Call() : "return " + Value());
      Line("end");
    }

    static constexpr int kLocals = 6;
    std::uint64_t state_;
    std::string text_;
  };

  /**
   * How a program runs; it is loaded with the jump table on, as the game does.
   */
  enum class Runner
  {
    Tail,
    Loop,
    First,
  };

  class LuaJoinedOps : public ::testing::Test
  {
  protected:
    /**
     * What `source` did, in a state of its own; counts the joined opcodes of its code in `seen`.
     */
    std::string TraceOf(
      const std::string& source,
      const bool on,
      const Runner runner = Runner::Tail,
      std::array<int, 64>* const seen = nullptr
    )
    {
      gTrace.clear();
      moho::lua_JoinedOps = on;
      moho::lua_QuickReturns = on;
      moho::lua_TypeTests = on;
      moho::lua_DeepIndex = on;
      moho::lua_TailDispatch = true;
      moho::lua_LeanInterpreter = true;
      LuaPlus::LuaState fresh{LuaPlus::LuaState::LIB_BASE};
      lua_State* const L = fresh.GetCState();
      for (const auto& [name, function] :
           {std::pair<const char*, lua_CFunction>{"note", &Note}, {"stack", &Stack}, {"collect", &Collect}}) {
        lua_pushstring(L, name);
        lua_pushcclosure(L, function, 0);
        lua_settable(L, LUA_GLOBALSINDEX);
      }
      if (luaL_loadbuffer(L, source.data(), source.size(), "=test") != 0) {
        return std::string("not loaded: ") + lua_tostring(L, -1);
      }
      if (seen != nullptr) {
        Count(static_cast<const GCObject*>(L->top[-1].value.p)->cl.l.p, *seen);
      }
      moho::lua_TailDispatch = runner == Runner::Tail;
      moho::lua_LeanInterpreter = runner != Runner::First;
      if (LuaCallProtected(L, 0, 0) != 0) {
        const char* const error = lua_tostring(L, -1);
        gTrace += std::string("stopped: ") + (error != nullptr ? error : "?");
      }
      return gTrace;
    }

    static void Count(
      const Proto* const proto,
      std::array<int, 64>& seen
    )
    {
      for (int pc = 0; pc < proto->sizecode; ++pc) {
        ++seen[proto->code[pc] & 0x3Fu];
      }
      for (int n = 0; n < proto->sizep; ++n) {
        Count(proto->p[n], seen);
      }
    }

    /**
     * The first line that differs, with the ones before it.
     */
    static std::string Difference(
      const std::string& off,
      const std::string& on
    )
    {
      std::size_t at = 0;
      while (at < off.size() && at < on.size() && off[at] == on[at]) {
        ++at;
      }
      const std::size_t from = at < 200 ? 0 : at - 200;
      return "off: " + off.substr(from, 320) + "\n on: " + on.substr(from, 320);
    }

    void TearDown() override
    {
      moho::lua_JoinedOps = joined_;
      moho::lua_QuickReturns = returns_;
      moho::lua_TypeTests = types_;
      moho::lua_DeepIndex = deep_;
      moho::lua_LoopAhead = ahead_;
      moho::lua_TailDispatch = tail_;
      moho::lua_LeanInterpreter = lean_;
    }

  private:
    bool joined_ = moho::lua_JoinedOps;
    bool returns_ = moho::lua_QuickReturns;
    bool types_ = moho::lua_TypeTests;
    bool deep_ = moho::lua_DeepIndex;
    bool ahead_ = moho::lua_LoopAhead;
    bool tail_ = moho::lua_TailDispatch;
    bool lean_ = moho::lua_LeanInterpreter;
  };

  TEST_F(
    LuaJoinedOps,
    RandomProgramsDoTheSame
  )
  {
    if (SCFA_ARCH_64BIT == 0) {
      GTEST_SKIP() << "32-bit builds join nothing";
    }
    // SCFA_LUA_PROGRAMS=<count> plays more of them.
    const char* const asked = std::getenv("SCFA_LUA_PROGRAMS");
    const int programs = asked != nullptr ? std::atoi(asked) : 200;
    std::array<int, 64> seen{};
    std::array<int, 64> plain{};
    std::size_t longest = 0;
    for (int seed = 1; seed <= programs; ++seed) {
      const std::string source = Writer(static_cast<std::uint64_t>(seed)).Program();
      for (const Runner runner : {Runner::Tail, Runner::Loop, Runner::First}) {
        const std::string off = TraceOf(source, false, runner, &plain);
        const std::string on = TraceOf(source, true, runner, &seen);
        ASSERT_NE(off.rfind("not loaded", 0), 0u) << off << "\n" << source;
        ASSERT_TRUE(off == TraceOf(source, false, runner)) << "program " << seed << " differs from itself";
        ASSERT_TRUE(off == on) << "program " << seed << ", runner " << static_cast<int>(runner) << "\n"
                               << Difference(off, on);
        longest = std::max(longest, off.size());
        ASSERT_EQ(off.find("stopped: "), std::string::npos) // each program runs to its end
          << "program " << seed << ": " << off.substr(off.size() < 600 ? 0 : off.size() - 600);
      }
    }
    EXPECT_GT(longest, 20000u);
    for (int op = joined::kFirst; op < joined::kNone; ++op) {
      EXPECT_GT(seen[static_cast<std::size_t>(op)], 0) << "no program has the joined opcode " << op;
      EXPECT_EQ(plain[static_cast<std::size_t>(op)], 0) << op;
    }
  }

  /**
   * The names that a loop's body reads first from its value (lua_LoopAhead), of the first loop in the chunk `source`.
   */
  std::string NamesOfLoop(
    const std::string& source
  )
  {
    LuaPlus::LuaState fresh{LuaPlus::LuaState::LIB_BASE};
    lua_State* const L = fresh.GetCState();
    if (luaL_loadbuffer(L, source.data(), source.size(), "=test") != 0) {
      return std::string("not loaded: ") + lua_tostring(L, -1);
    }
    const Proto* const proto = static_cast<const GCObject*>(L->top[-1].value.p)->cl.l.p;
    for (int pc = 0; pc + 1 < proto->sizecode; ++pc) {
      const Instruction loop = proto->code[pc];
      const Instruction jump = proto->code[pc + 1];
      if ((loop & 0x3Fu) != joined::kLoopOpcode) {
        continue;
      }
      EXPECT_EQ(joined::Plain(loop), loop & ~joined::kLoopNameBits);
      EXPECT_EQ(joined::Plain(jump), jump & ~joined::kJumpNameBits);
      std::string names;
      for (const Instruction constant :
           {(loop & joined::kLoopNameBits) >> joined::kLoopNameShift,
            (jump & joined::kJumpNameBits) >> joined::kJumpNameShift}) {
        if (constant != 0u) {
          names +=
            std::string(names.empty() ? "" : " ") + static_cast<const TString*>(proto->k[constant - 1u].value.p)->str;
        }
      }
      return names;
    }
    return "no loop";
  }

  /**
   * lua_LoopAhead: a loop knows which names to load ahead, and runs as without them whatever its body does to the list.
   */
  TEST_F(
    LuaJoinedOps,
    LoopsThatLoadAhead
  )
  {
    if (SCFA_ARCH_64BIT == 0) {
      GTEST_SKIP() << "32-bit builds join nothing";
    }
    moho::lua_JoinedOps = true;
    moho::lua_TailDispatch = true;
    for (const bool on : {true, false}) {
      moho::lua_LoopAhead = on;
      for (const auto& [source, names] : std::initializer_list<std::pair<const char*, const char*>>{
             {"for _, v in t do if not v.dead and v.army == 1 then f(v.last) end end", "dead army"},
             {"for _, v in t do local w = v f(w.id, w.id, v.at) end", "id at"},
             {"for _, v in t do v:go() end", "go"},
             {"for k, v in t do f(k.id) v = nil f(v.id) end", ""},
             {"for k, v in t do for l, w in v do f(w.id) end f(v.at) end", "id"}, // the inner one's comes first
             {"for k, v in t do f(v[1], v[k], v) end", ""},
             {"for k in t do f(k.id) end", ""},
             {"for k, v, w in t do f(v.id) end", ""},
           }) {
        EXPECT_EQ(NamesOfLoop(source), on ? names : "") << source;
      }
    }

    // Names behind the 255th constant don't fit: none of them, or only the first, is noted.
    moho::lua_LoopAhead = true;
    std::string constants = "local x ";
    std::string seen;
    for (int count = 0; count < 270; ++count) {
      const std::string names = NamesOfLoop(constants + "for _, v in t do f(v.id, v.at) end");
      if (!seen.ends_with("|" + names)) {
        seen += "|" + names;
      }
      constants += "x = 'c" + std::to_string(count) + "' ";
    }
    EXPECT_EQ(seen, "|id at|id|");
    const std::string source = R"(
      local function new(n) return { id = n, at = { n }, army = math.mod(n, 3) } end
      local function list(n) local t = {} for i = 1, n do t[i] = new(i) end return t end
      for size = 0, 22 do
        for what = 1, 9 do
          local t, sum = list(size), 0
          for k, v in t do
            sum = sum + v.id + (v.army or 0)
            if what == 1 then t[k] = nil
            elseif what == 2 and t[k + 1] then t[k + 1] = 5
            elseif what == 3 and t[k + 3] then t[k + 3] = new(100) collect()
            elseif what == 4 and k == 3 then for i = k + 1, size do t[i] = nil end collect()
            elseif what == 5 then v = nil
            elseif what == 6 and k == 9 then break
            elseif what == 7 then for l, w in t do sum = sum + w.army if l > k then break end end
            elseif what == 8 and t[k + 2] then t[k + 2] = { id = 7 }
            elseif what == 9 and k == 2 then for i = k + 2, size do t[i] = false end
            end
            if t[k + 1] == 5 then t[k + 1] = nil end
            if t[k + 1] == false then break end
          end
          note(size, what, sum)
          collect()
        end
      end
      local odd = { new(1), 2, 'x', { id = 3, army = 1 }, n = { id = 4 }, { id = 5 }, true }
      for k, v in odd do if type(v) == 'table' then note(k, v.id, v.army) end end
      for k, v in setmetatable({ new(1), {}, new(3) }, { __index = odd }) do note(k, v.id, v.army) end
    )";
    for (const Runner runner : {Runner::Tail, Runner::Loop, Runner::First}) {
      moho::lua_LoopAhead = false;
      const std::string off = TraceOf(source, true, runner);
      EXPECT_EQ(off.find("stopped"), off.npos) << off.substr(off.size() < 300 ? 0 : off.size() - 300);
      moho::lua_LoopAhead = true;
      const std::string on = TraceOf(source, true, runner);
      EXPECT_TRUE(off == on) << Difference(off, on);
    }
  }

  /**
   * A compiled chunk from somewhere else may hold opcodes that Lua has no meaning for: they do nothing, as without the
   * switch, and never run as joined ones.
   */
  TEST_F(
    LuaJoinedOps,
    ForeignOpcodesAreNotJoined
  )
  {
    std::array<unsigned char, 64> code{};
    for (unsigned int opcode = 0; opcode < 64; ++opcode) {
      code[opcode] = static_cast<unsigned char>(joined::Plain(opcode));
      EXPECT_LT(code[opcode] < joined::kFirst ? 0 : code[opcode] - joined::kNone, 1);
    }
    for (const bool on : {false, true}) {
      moho::lua_JoinedOps = on;
      for (int op = joined::kFirst; op < 64; ++op) {
        std::array<Instruction, 2> words{static_cast<Instruction>(op) | 0x01000000u, 31u};
        Proto proto{};
        proto.code = words.data();
        proto.sizecode = static_cast<int>(words.size());
        joined::Join(&proto);
        EXPECT_EQ(words[0] & 0x3Fu, static_cast<Instruction>(joined::kNone)) << op;
        EXPECT_EQ(words[0] >> 6u, 0x01000000u >> 6u) << op;
      }
    }
  }
} // namespace

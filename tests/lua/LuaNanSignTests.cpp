// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// A NaN has the same bits in a script on every machine (https://github.com/Draiget/scfa-re/issues/978).

#include <array>
#include <bit>
#include <cstdint>
#include <format>
#include <string>
#include <utility>

#include <gtest/gtest.h>

#include "LuaTestSupport.h"
#include "../platform/NanSignRule.h"
#include "moho/math/Vector3f.h"
#include "platform/NanSign.h"
#include "scfa/core/algorithms/MD5.h"

namespace moho
{
  extern bool lua_LeanInterpreter; // LuaObjectBaseLib.inl
}

namespace
{
  using namespace nan_sign_tests;

  /**
   * Each test runs on both interpreters.
   */
  class LuaNanSign : public scfa_lua_tests::LuaFixture, public ::testing::WithParamInterface<bool>
  {
  protected:
    void SetUp() override
    {
      mPrevious = std::exchange(moho::lua_LeanInterpreter, GetParam());
      scfa_lua_tests::LuaFixture::SetUp();
    }
    void TearDown() override
    {
      scfa_lua_tests::LuaFixture::TearDown();
      moho::lua_LeanInterpreter = mPrevious;
    }

  private:
    bool mPrevious = false;
  };
  INSTANTIATE_TEST_SUITE_P(Interpreters, LuaNanSign, ::testing::Bool(), [](const auto& info) {
    return info.param ? "Lean" : "Full";
  });

  /**
   * The number that a script holds, read past every gate.
   */
  [[nodiscard]] std::uint32_t Held(
    LuaPlus::LuaState& holder,
    const char* const name
  )
  {
    const LuaPlus::LuaObject object = holder.GetGlobal(name);
    EXPECT_EQ(object.m_object.tt, LUA_TNUMBER) << name;
    return Bits(object.m_object.value.n);
  }

  /**
   * Puts the bits into the script as they are.
   */
  void Hold(
    LuaPlus::LuaState& holder,
    const char* const name,
    const std::uint32_t bits
  )
  {
    LuaPlus::LuaObject object;
    object.AssignNumber(&holder, 0.0);
    object.m_object.value.n = std::bit_cast<float>(bits);
    holder.GetGlobals().SetObject(name, object);
    ASSERT_EQ(Held(holder, name), bits);
  }

  TEST_P(
    LuaNanSign,
    EachOperationGivesTheBitsOfAPc
  )
  {
    // As a chunk of its own per operation, so that the interpreter runs its instruction for it.
    for (const char operation : {'+', '-', '*', '/'}) {
      Run(std::format("function op_{}(a, b) r = a {} b end", static_cast<int>(operation), operation));
    }
    for (const std::uint32_t a : kNumbers) {
      for (const std::uint32_t b : kNumbers) {
        Hold(state, "a", a);
        Hold(state, "b", b);
        const float x = std::bit_cast<float>(a);
        const float y = std::bit_cast<float>(b);
        for (const char operation : {'+', '-', '*', '/'}) {
          Run(std::format("op_{}(a, b)", static_cast<int>(operation)));
          const float result = operation == '+' ? x + y : operation == '-' ? x - y : operation == '*' ? x * y : x / y;
          // The interpreter adds and multiplies with the right operand first.
          const bool swapped = operation == '+' || operation == '*';
          if (a != b && std::isnan(x) && std::isnan(y)) {
            EXPECT_TRUE(Held(state, "r") == a || Held(state, "r") == b)
              << "one of the two goes on: the compiler's choice";
            continue;
          }
          EXPECT_EQ(Held(state, "r"), OnPc(result, swapped ? b : a, swapped ? a : b))
            << std::format("{:08X} {} {:08X} gave {:08X}", a, operation, b, Held(state, "r"));
        }
      }
    }
  }

  TEST_P(
    LuaNanSign,
    TheMathLibraryGivesTheBitsOfAPc
  )
  {
    struct Call
    {
      const char* script;
      std::uint32_t expected;
    };
    // Infinity and zero by names: a script has no literal for the first.
    Hold(state, "inf", 0x7F800000u);
    Hold(state, "made", 0xFFC00000u);
    Hold(state, "mark", 0x7FC00000u);
    Hold(state, "signal", 0x7F800001u);
    for (const Call& call : {
           Call{"r = signal + 1", 0x7FC00001u}, // an operation makes a signalling NaN quiet
           Call{"r = 2 * signal", 0x7FC00001u},
           Call{"r = 0 / 0", 0xFFC00000u},
           Call{"r = inf - inf", 0xFFC00000u},
           Call{"r = inf * 0", 0xFFC00000u},
           Call{"r = -(0 / 0)", 0xFFC00000u}, // the original subtracts from -0.0
           Call{"r = -mark", 0x7FC00000u},
           Call{"r = math.sqrt(-1)", 0xFFC00000u},
           Call{"r = math.sin(inf)", 0xFFC00000u},
           Call{"r = math.cos(inf)", 0xFFC00000u},
           // As the C library of Windows x64. On 32-bit Windows its own answers (tests/sim_math/known_windows-x86.txt).
           Call{"r = math.mod(1, 0)", SCFA_ARCH_X86 ? 0xFFC00000u : 0x7FC00000u},
           Call{"r = math.abs(made)", 0x7FC00000u},
           Call{"r = math.abs(mark)", 0x7FC00000u},
           Call{"r = math.floor(made)", 0xFFC00000u},
           Call{"r = math.floor(mark)", 0x7FC00000u},
           Call{"r = math.ceil(mark)", 0x7FC00000u},
           Call{"r = math.sqrt(mark)", 0x7FC00000u},
           Call{"r = tonumber(made)", 0xFFC00000u},
           Call{"r = tonumber(mark)", 0x7FC00000u},
           Call{"r = math.max(mark)", 0x7FC00000u},
           Call{"r = math.min(made)", 0xFFC00000u},
         }) {
      Run(call.script);
      EXPECT_EQ(Held(state, "r"), call.expected) << call.script << std::format(" gave {:08X}", Held(state, "r"));
    }
  }

  /**
   * A script can hand a text or a string's bytes on, to a table's key or to another player.
   */
  TEST_P(
    LuaNanSign,
    TextAndBytesOfANumberAreThoseOfAPc
  )
  {
    Hold(state, "made", 0xFFC00000u); // what an operation without a result gives
    Hold(state, "none", 0x7FC00000u); // the engine's own "no value"
    Run(R"(
      assert(string.format('%f', made) == '-nan(ind)' and tostring(made) == '-nan(ind)', string.format('%f', made))
      assert(string.format('%f', none) == 'nan' and tostring(none) == 'nan', string.format('%f', none))
      local function Byte(number, at) return string.byte(string.format('%bf', number), at) end
      assert(Byte(made, 4) == 255 and Byte(made, 3) == 192 and Byte(made, 1) == 0)
      assert(Byte(none, 4) == 127 and Byte(none, 3) == 192 and Byte(none, 1) == 0)
    )");
  }

  /**
   * FAF's scripts have such forms, "v%02s" for the version of a mod.
   */
  TEST_P(
    LuaNanSign,
    ATextIsFilledUpWithZeros
  )
  {
    Run(R"(
      local function Same(form, value, text)
        local got = string.format(form, value)
        assert(got == text, form .. ' gave ' .. got)
      end
      Same('v%02s', 7, 'v07')
      Same('%05s|', 'ab', '000ab|')
      Same('%-05s|', 'ab', 'ab   |')
      Same('%5s|', 'ab', '   ab|')
      Same('%05.1s|', 'ab', '0000a|')
      Same('%03c', 65, '00A')
      Same('%#.0f', 1 / 0, 'i.nf')
      assert(tonumber('0x', 16) == nil and tonumber('0x1f', 16) == 31)
    )");
  }

  TEST_P(
    LuaNanSign,
    TheEngineHandsOverTheBitsOfAPc
  )
  {
    // volatile: the processor makes it, not the compiler.
    volatile float infinity = std::bit_cast<float>(0x7F800000u);
    volatile float zero = 0.0f;
    const float made = infinity * zero;
    LuaPlus::LuaObject globals = state.GetGlobals();
    globals.SetNumber("r", made);
    EXPECT_EQ(Held(state, "r"), 0xFFC00000u);
    globals.SetNumber("r", platform::kPositiveNaN);
    EXPECT_EQ(Held(state, "r"), 0x7FC00000u);
    globals.SetNumber("r", -platform::kPositiveNaN);
    EXPECT_EQ(Held(state, "r"), 0xFFC00000u);
    lua_pushnumber(L(), made);
    lua_setglobal(L(), "r");
    EXPECT_EQ(Held(state, "r"), 0xFFC00000u);
    // There and back, for every NaN that a script can hold.
    for (const std::uint32_t bits : kNumbers) {
      Hold(state, "a", bits);
      const float inEngine = static_cast<float>(state.GetGlobal("a").GetNumber());
      EXPECT_EQ(Bits(platform::NanToPc(inEngine)), bits);
      globals.SetNumber("r", inEngine);
      EXPECT_EQ(Held(state, "r"), bits);
    }
  }

  /**
   * Floats reach the checksum through UpdateFloats alone, or the build stops.
   */
  template <typename Context, typename Data>
  concept TakesTheBytesOf = requires(Context context, const Data* data) { context.Update(data, sizeof(Data)); };
  static_assert(TakesTheBytesOf<scfa::MD5Context, std::uint32_t>);
  static_assert(!TakesTheBytesOf<scfa::MD5Context, float>);
  static_assert(!TakesTheBytesOf<scfa::MD5Context, moho::math::Vector3f>);
} // namespace

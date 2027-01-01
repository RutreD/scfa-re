// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Engine addition (#262): the software x87 gives an Intel CPU's bits for the inputs of
// tests/x87_reference/hard-cases.txt, those that come closest to a rounding boundary. The full comparison is
// scfa_x87_soft_digest's: https://github.com/Draiget/scfa-re/blob/master/docs/development/X87_MATH.md#checks

#include "X87Cases.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <utility>

using namespace x87_reference;

namespace
{
  /**
   * tests/x87_reference/hard-cases.txt as a string literal: cmake/ScfaX87.cmake writes the header.
   */
  constexpr std::string_view kHardCases =
#include <x87-hard-cases.inc>
    ;

  TEST(
    X87HardCases,
    SoftwareGivesIntelsBits
  )
  {
    std::string error;
    const auto cases = ParseHardCases(kHardCases, error);
    ASSERT_TRUE(cases) << error;
    ASSERT_FALSE(cases->empty());

    std::map<std::string_view, int> different;
    for (const HardCase& hard : *cases) {
      const Routine& routine = *hard.routine;
      ASSERT_TRUE(hard.recorded) << routine.name << ' ' << Describe(routine, hard.in) << " has no result of Intel's";
      Outputs software{};
      routine.evaluate(kSoftware, hard.in, software);
      if (std::equal(software.begin(), software.begin() + routine.outputs.size(), hard.out.begin())) {
        continue;
      }
      if (++different[routine.name] <= 5) {
        ADD_FAILURE() << routine.name << ' ' << Describe(routine, hard.in) << ": Intel "
                      << Hex(routine.outputs, hard.out) << ", software " << Hex(routine.outputs, software);
      }
    }
    for (const auto& [name, count] : different) {
      ADD_FAILURE() << name << ": " << count << " results differ from Intel's";
    }
  }

  TEST(
    X87HardCases,
    NoInputIsThereTwice
  )
  {
    std::string error;
    const auto cases = ParseHardCases(kHardCases, error);
    ASSERT_TRUE(cases) << error;
    std::set<std::pair<const Routine*, Inputs>> seen;
    for (const HardCase& hard : *cases) {
      EXPECT_TRUE(seen.emplace(hard.routine, hard.in).second)
        << hard.routine->name << ' ' << Describe(*hard.routine, hard.in);
    }
  }

  /**
   * Their results show whether a processor is an Intel one. fpatan_asin, fpatan_acos and atan2f_edges run the game's
   * code too, so a change to that must not make the recorder refuse the processor.
   */
  TEST(
    X87HardCases,
    OnlyBareInstructionsJudgeTheProcessor
  )
  {
    std::set<std::string_view> instructions;
    for (const Routine& routine : Routines()) {
      if (IsInstruction(routine)) {
        instructions.insert(routine.name);
      }
    }
    EXPECT_EQ(
      instructions,
      (std::set<std::string_view>{"fsin", "fcos", "fptan", "f2xm1", "fyl2x_ln2", "fyl2x_lg2", "fyl2x", "fpatan"})
    );
  }

  /**
   * exp gives 0, 1 or infinity for most floats: such a case comes close to a boundary without testing one.
   */
  TEST(
    X87HardCases,
    ExpHasCasesWhoseResultCanChange
  )
  {
    std::string error;
    const auto cases = ParseHardCases(kHardCases, error);
    ASSERT_TRUE(cases) << error;
    const auto varies = [](const HardCase& hard) {
      const float result = std::bit_cast<float>(static_cast<std::uint32_t>(hard.out[0]));
      return hard.routine->name == "exp" && std::isfinite(result) && result != 0 && result != 1;
    };
    EXPECT_GE(std::ranges::count_if(*cases, varies), 160);
  }

  /**
   * No routine stores the whole register of an arctangent. Two add a float to it: where the two cancel down to the
   * register's last bit, the result shows that bit, which every rounded one hides.
   */
  TEST(
    X87HardCases,
    SumsThatCancelShowTheRegistersLastBit
  )
  {
    std::string error;
    const auto cases = ParseHardCases(kHardCases, error);
    ASSERT_TRUE(cases) << error;
    const auto shows = [](const HardCase& hard, const std::size_t arctangent) {
      const auto lane = [&](const std::size_t i) {
        return std::bit_cast<float>(static_cast<std::uint32_t>(hard.in[i]));
      };
      const float y = lane(arctangent);
      const float x = lane(arctangent + 1);
      if (y == 0 || !std::isfinite(y) || !std::isfinite(x)) {
        return false;
      }
      const Extended result = fa::x87::testing::Fpatan(fa::x87::testing::Fld(y), fa::x87::testing::Fld(x));
      const double lastBit = std::ldexp(1.0, (result.signExponent & 0x7FFF) - 16383 - 63);
      const float stored = std::bit_cast<float>(static_cast<std::uint32_t>(hard.out[0]));
      return lastBit >= 0x1p-149 && stored != 0 && std::fabs(stored) < 0x1p24 * lastBit;
    };
    std::map<std::string_view, int> shown;
    for (const HardCase& hard : *cases) {
      if (hard.routine->name == "atan2_difference") {
        shown["atan2_difference"] += shows(hard, 2) ? 1 : 0;
      } else if (hard.routine->name == "atan2_plus") {
        shown["atan2_plus"] += shows(hard, 0) ? 1 : 0;
      }
    }
    EXPECT_GE(shown["atan2_difference"], 160);
    EXPECT_GE(shown["atan2_plus"], 160);
  }

  TEST(
    X87HardCases,
    RehearsalFilesAreRefused
  )
  {
    std::string error;
    EXPECT_FALSE(ParseHardCases(std::string(kRehearsalLine) + "\n", error));
    EXPECT_FALSE(ParseDigests(std::string(kRehearsalLine) + "\n", error));
  }

  /**
   * fptan pushes no 1.0 above an operand from 2^63 up, so the recorder would read the wrong registers.
   */
  TEST(
    X87HardCases,
    OperandsThatFptanDoesNotTakeAreRefused
  )
  {
    std::string error;
    for (const std::string operand : {"403E", "C03E", "7FFF", "FFFF"}) {
      EXPECT_FALSE(ParseHardCases("routine fptan\n8000000000000000 " + operand + " = ?\n", error)) << operand;
      EXPECT_TRUE(error.contains("2^63")) << error;
    }
    EXPECT_TRUE(ParseHardCases("routine fptan\nFFFFFFFFFFFFFFFF 403D = ?\nFFFFFFFFFFFFFFFF C03D = ?\n", error))
      << error;
    EXPECT_TRUE(ParseHardCases("routine fsin\n8000000000000000 403E = ?\n", error)) << error;
  }

  TEST(
    X87HardCases,
    ValuesWiderThanTheirFieldAreRefused
  )
  {
    std::string error;
    EXPECT_TRUE(ParseHardCases("routine sinf\nFFFFFFFF = ?\n", error)) << error;
    EXPECT_FALSE(ParseHardCases("routine sinf\n100000000 = ?\n", error));
    EXPECT_FALSE(ParseHardCases("routine sinf\n00000000 = 100000000\n", error));
    EXPECT_TRUE(ParseHardCases("routine fsin\n8000000000000000 3FFF = ?\n", error)) << error;
    EXPECT_FALSE(ParseHardCases("routine fsin\n8000000000000000 13FFF = ?\n", error));
  }

  /**
   * The set exists for ratios that are exact ties: one that is not would check nothing at the boundary.
   */
  TEST(
    X87Cases,
    SubnormalTiesLieHalfwayBetweenTwoFloats
  )
  {
    const CaseSet* const set = FindCaseSet("atan2f_subnormal_ties");
    ASSERT_NE(set, nullptr);
    std::uint64_t cases = 0;
    std::uint64_t wrong = 0;
    ForEachCase(*set, set->blocks - 1, [&](const Inputs& in) {
      const double y = std::fabs(std::bit_cast<float>(static_cast<std::uint32_t>(in[0])));
      const double x = std::bit_cast<float>(static_cast<std::uint32_t>(in[1]));
      const double units = y / x * 0x1p150; // exact: the quotient has 24 bits at most
      const bool odd = units < 0x1p24 && std::fmod(units, 2.0) == 1.0;
      wrong += odd && std::isfinite(x) && units * 0x1p-150 * x == y ? 0 : 1;
      ++cases;
    });
    EXPECT_GT(cases, set->casesPerBlock);
    EXPECT_EQ(wrong, 0u);
  }
} // namespace

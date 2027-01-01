// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (#262): the software x87 (legacy/math/X87Soft.h) on any
// target. The x87 unit itself is the reference in tools/x87-oracle/X87Oracle.cpp (x86-64); these
// check what needs none: the double fast path equals the exact model wherever it is taken, the
// x87's special values, and results the x87 is known to give.

#include "X87Engine.h"
#include "legacy/math/X87Soft.h"

#include <gtest/gtest.h>

#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>

namespace
{
  std::uint32_t Bits(
    const float v
  )
  {
    return std::bit_cast<std::uint32_t>(v);
  }
  std::uint64_t Bits(
    const double v
  )
  {
    return std::bit_cast<std::uint64_t>(v);
  }
  float FromBits(
    const std::uint32_t b
  )
  {
    return std::bit_cast<float>(b);
  }

  /**
   * Random floats: any bit pattern, or values in the game's ranges, or near powers of two.
   */
  class Inputs
  {
  public:
    float Next()
    {
      std::uint64_t z = (mState += 0x9E3779B97F4A7C15ull);
      z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
      z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
      z ^= z >> 31;
      switch (z & 3) {
      case 0:
        return FromBits(static_cast<std::uint32_t>(z >> 32));
      case 1:
        return (static_cast<float>(z >> 40) * 0x1p-24f - 0.5f) * 2048.0f;
      case 2:
        return (static_cast<float>(z >> 40) * 0x1p-24f - 0.5f) * 4.0f;
      default: {
        const auto base = Bits(std::ldexp(1.0f, static_cast<int>((z >> 8) % 80) - 40));
        return FromBits(base + static_cast<std::uint32_t>(static_cast<std::int32_t>((z >> 40) & 7) - 4));
      }
      }
    }

  private:
    std::uint64_t mState = 12345;
  };

  constexpr std::uint32_t kIndefinite = 0xFFC00000u;
} // namespace

// The float arithmetic of the routines without a transcendental instruction must equal the exact model.
TEST(
  X87Soft,
  FastPathMatchesExactModel
)
{
  Inputs in;
  for (int i = 0; i < 2'000'000; ++i) {
    const float h[6] = {in.Next(), in.Next(), in.Next(), in.Next(), in.Next(), in.Next()};
    ASSERT_EQ(
      Bits(x87_tests::AsUnit<&fa::x87::BilinearHeight>(h[0], h[1], h[2], h[3], h[4], h[5])),
      Bits(fa::x87::testing::BilinearHeightExact(h[0], h[1], h[2], h[3], h[4], h[5]))
    ) << std::hex
      << Bits(h[0]) << " " << Bits(h[1]) << " " << Bits(h[2]) << " " << Bits(h[3]) << " " << Bits(h[4]) << " "
      << Bits(h[5]);

    const float lanes[3] = {h[0], h[1], h[2]};
    ASSERT_EQ(
      Bits(x87_tests::AsUnit<&fa::x87::VectorLengthZYX>(lanes)), Bits(fa::x87::testing::VectorLengthZYXExact(lanes))
    ) << std::hex
      << Bits(h[0]) << " " << Bits(h[1]) << " " << Bits(h[2]);

    float box[15];
    for (float& lane : box) {
      lane = in.Next();
    }
    ASSERT_EQ(
      Bits(x87_tests::AsUnit<&fa::x87::BoxRadiusOnAxis>(box, lanes)),
      Bits(fa::x87::testing::BoxRadiusOnAxisExact(box, lanes))
    );

    const float target[3] = {h[3], h[4], h[5]};
    float fast[3];
    float exact[3];
    const float lengthSq = in.Next();
    x87_tests::AsUnitInto<&fa::x87::ScaleVectorToLengthOf>(fast, lanes, target, lengthSq);
    fa::x87::testing::ScaleVectorToLengthOfExact(exact, lanes, target, lengthSq);
    for (int lane = 0; lane < 3; ++lane) {
      ASSERT_EQ(Bits(fast[lane]), Bits(exact[lane]));
    }

    const auto word = static_cast<std::uint32_t>(Bits(h[3]) * 2654435761u);
    ASSERT_EQ(
      Bits(x87_tests::AsUnit<&fa::x87::TwisterWordInRange>(h[0], h[1], word)),
      Bits(fa::x87::testing::TwisterWordInRangeExact(h[0], h[1], word))
    );
  }
}

/**
 * sinf/cosf's double fast path must give the exact model's float whenever it answers.
 */
TEST(
  X87Soft,
  TrigFastPathMatchesExactModel
)
{
  Inputs in;
  for (int i = 0; i < 4'000'000; ++i) {
    const float x = in.Next();
    ASSERT_EQ(Bits(x87_tests::AsUnit<&fa::x87::Sinf>(x)), Bits(fa::x87::testing::SinfExact(x))) << std::hex << Bits(x);
    ASSERT_EQ(Bits(x87_tests::AsUnit<&fa::x87::Cosf>(x)), Bits(fa::x87::testing::CosfExact(x))) << std::hex << Bits(x);
  }
}

/**
 * fistp: nearest-even, the integer indefinite outside int32 and for NaN.
 */
TEST(
  X87Soft,
  RoundToInt
)
{
  EXPECT_EQ(fa::x87::RoundToInt(2.5f), 2);
  EXPECT_EQ(fa::x87::RoundToInt(3.5f), 4);
  EXPECT_EQ(fa::x87::RoundToInt(-2.5f), -2);
  EXPECT_EQ(fa::x87::RoundToInt(2147483520.0f), 2147483520);
  EXPECT_EQ(fa::x87::RoundToInt(2147483648.0f), static_cast<std::int32_t>(0x80000000u));
  EXPECT_EQ(fa::x87::RoundToInt(-2147483648.0f), static_cast<std::int32_t>(0x80000000u));
  EXPECT_EQ(fa::x87::RoundToInt(std::numeric_limits<float>::quiet_NaN()), static_cast<std::int32_t>(0x80000000u));
}

/**
 * The trigonometric instructions' special operands and range.
 */
TEST(
  X87Soft,
  TrigonometrySpecialValues
)
{
  EXPECT_EQ(Bits(x87_tests::AsUnit<&fa::x87::Sinf>(0.0f)), 0u);
  EXPECT_EQ(Bits(x87_tests::AsUnit<&fa::x87::Sinf>(-0.0f)), 0x80000000u);
  EXPECT_EQ(x87_tests::AsUnit<&fa::x87::Cosf>(0.0f), 1.0f);
  EXPECT_EQ(Bits(x87_tests::AsUnit<&fa::x87::Sinf>(std::numeric_limits<float>::infinity())), kIndefinite);
  // |x| >= 2^63: out of range, the operand comes back unchanged (fsin), the indefinite (fptan).
  EXPECT_EQ(x87_tests::AsUnit<&fa::x87::Sinf>(0x1p63f), 0x1p63f);
  EXPECT_EQ(x87_tests::AsUnit<&fa::x87::Cosf>(-0x1p70f), -0x1p70f);
  EXPECT_EQ(Bits(x87_tests::AsUnit<&fa::x87::Tanf>(0x1p63f)), kIndefinite);
  // Exact in float.
  EXPECT_EQ(x87_tests::AsUnit<&fa::x87::Sinf>(0x1p-30f), 0x1p-30f);
  EXPECT_EQ(x87_tests::AsUnit<&fa::x87::Cosf>(0x1p-30f), 1.0f);
}

/**
 * fpatan's table (no invalid case) and its ordinary values.
 */
TEST(
  X87Soft,
  Atan2SpecialValues
)
{
  constexpr float kInf = std::numeric_limits<float>::infinity();
  EXPECT_EQ(Bits(x87_tests::AsUnit<&fa::x87::Atan2f>(0.0f, 1.0f)), 0u);
  EXPECT_EQ(Bits(x87_tests::AsUnit<&fa::x87::Atan2f>(-0.0f, 1.0f)), 0x80000000u);
  EXPECT_EQ(x87_tests::AsUnit<&fa::x87::Atan2f>(0.0f, -0.0f), static_cast<float>(M_PI));
  EXPECT_EQ(x87_tests::AsUnit<&fa::x87::Atan2f>(1.0f, 0.0f), static_cast<float>(M_PI_2));
  EXPECT_EQ(x87_tests::AsUnit<&fa::x87::Atan2f>(kInf, kInf), static_cast<float>(M_PI_4));
  EXPECT_EQ(x87_tests::AsUnit<&fa::x87::Atan2f>(-kInf, -kInf), static_cast<float>(-3.0 * M_PI_4));
  EXPECT_EQ(x87_tests::AsUnit<&fa::x87::Atan2f>(1.0f, 1.0f), static_cast<float>(M_PI_4));
  EXPECT_EQ(x87_tests::AsUnit<&fa::x87::Atan2f>(1.0f, -1.0f), static_cast<float>(3.0 * M_PI_4));
}

/**
 * The logarithm and exponential lanes on exact cases.
 */
TEST(
  X87Soft,
  LogExpExactCases
)
{
  EXPECT_EQ(Bits(x87_tests::AsUnit<&fa::x87::IntrinsicLn>(1.0f)), 0u);
  EXPECT_EQ(x87_tests::AsUnit<&fa::x87::IntrinsicLog10>(1.0f), 0.0f);
  EXPECT_EQ(x87_tests::AsUnit<&fa::x87::IntrinsicExp>(0.0f), 1.0f);
  EXPECT_EQ(Bits(x87_tests::AsUnit<&fa::x87::IntrinsicLn>(-1.0f)), kIndefinite);
  EXPECT_EQ(x87_tests::AsUnit<&fa::x87::IntrinsicLn>(0.0f), -std::numeric_limits<float>::infinity());
  EXPECT_EQ(x87_tests::AsUnit<&fa::x87::Pow>(2.0, 10.0), 1024.0);
  EXPECT_EQ(x87_tests::AsUnit<&fa::x87::Pow>(3.0, 2.0), 9.0);
  EXPECT_EQ(x87_tests::AsUnit<&fa::x87::IntrinsicLog10>(100.0f), 2.0f);
}

TEST(
  X87Soft,
  KnownRetailResults
)
{
  // math.asin(0x3F052EAA) through _CIasin's x87 body at _PC_24.
  EXPECT_EQ(
    Bits(static_cast<float>(x87_tests::AsUnit<&fa::x87::Asin>(static_cast<double>(FromBits(0x3F052EAAu))))), 0x3F0C1118u
  );
  // VectorLengthZYX of a tiny vector keeps the extended exponent until the store.
  const float tiny[3] = {1e-25f, 1e-25f, 1e-25f};
  EXPECT_EQ(
    Bits(x87_tests::AsUnit<&fa::x87::VectorLengthZYX>(tiny)), Bits(fa::x87::testing::VectorLengthZYXExact(tiny))
  );
}

/**
 * Results of an Intel Core i7-8700B's x87 unit that the correctly rounded arctangent misses: fpatan's
 * own last bit decides which double they are stored as: https://github.com/Draiget/scfa-re/issues/623
 */
TEST(
  X87Soft,
  ArctangentIsIntelsNotTheCorrectlyRoundedOne
)
{
  struct Case
  {
    std::uint64_t x;
    std::uint64_t result;
  };
  constexpr Case kAcos[] = {
    {0x3FE69DD838F4325Aull, 0x3FE925E770B6EE0Bull},
    {0x3FDB059980000000ull, 0x3FF2289436058461ull},
    {0x3FE36EF660000000ull, 0x3FED6170F41499AEull},
  };
  for (const auto& [x, result] : kAcos) {
    EXPECT_EQ(Bits(x87_tests::AsUnit<&fa::x87::Acos>(std::bit_cast<double>(x))), result) << std::hex << x;
  }
  constexpr Case kAsin[] = {
    {0x3E61236FE0000000ull, 0x3E61236FF1236FEFull},
    // The two that also need the series summed in two halves, as the microcode does.
    {0x3F99CA0CC0000000ull, 0x3F99CABF6A3C1F10ull},
    {0x3FA7D85A20000000ull, 0x3FA7DA8F8705F4AAull},
  };
  for (const auto& [x, result] : kAsin) {
    EXPECT_EQ(Bits(x87_tests::AsUnit<&fa::x87::Asin>(std::bit_cast<double>(x))), result) << std::hex << x;
  }
}

/**
 * Whole registers an Intel x87 unit leaves, on operands where a correctly rounded instruction leaves
 * another 64th bit. Recorded by softfpu's author:
 * https://github.com/robertothais/softfpu/blob/ad4975304554a005e373601792739bed129bb78a/tests/transcendental.rs
 */
TEST(
  X87Soft,
  InstructionsGiveIntelsRegisters
)
{
  using fa::x87::testing::Extended;
  struct Case
  {
    Extended operand;
    Extended result;
  };
  const auto expectAll = [](const char* name, Extended (*instruction)(Extended), const auto& cases) {
    for (const auto& [operand, result] : cases) {
      const Extended actual = instruction(operand);
      EXPECT_EQ(actual.significand, result.significand) << name << std::hex << " " << operand.significand;
      EXPECT_EQ(actual.signExponent, result.signExponent) << name << std::hex << " " << operand.significand;
    }
  };
  constexpr Case kFsin[] = {
    {{0xE9765CDF019AB251ull, 0xC01B}, {0x9FBD929B152497B9ull, 0xBFFD}},
    {{0xDB3720960A7E1BF0ull, 0xC01D}, {0xDB285DC784540A99ull, 0xBFFE}},
    {{0x845EB4B35B8EE94Full, 0x3FE5}, {0x845EB4B35B8EE7D5ull, 0x3FE5}},
    {{0xE89768578D141E5Eull, 0x3FDF}, {0xE89768578D141E5Dull, 0x3FDF}},
  };
  expectAll("fsin", fa::x87::testing::Fsin, kFsin);
  constexpr Case kFcos[] = {
    {{0xDE52BF76933E9F2Cull, 0x3FFE}, {0xA560EFB1C671746Dull, 0x3FFE}},
    {{0x8000000000000002ull, 0x3FDF}, {0xFFFFFFFFFFFFFFFFull, 0x3FFE}},
    {{0xC0AA5F13B9A92F03ull, 0x3FE2}, {0xFFFFFFFFFFFFFFB7ull, 0x3FFE}},
    {{0x8207E040F4302943ull, 0xBFE5}, {0xFFFFFFFFFFFFF7BFull, 0x3FFE}},
  };
  expectAll("fcos", fa::x87::testing::Fcos, kFcos);
  constexpr Case kFptan[] = {
    {{0x9B58E231F50C4D86ull, 0x3FE6}, {0x9B58E231F50C6098ull, 0x3FE6}},
    {{0xA6216E4B2BD370C2ull, 0xC00B}, {0xB0ADA7EE7C965390ull, 0xBFFE}},
    {{0xF2C234F72C23469Bull, 0x3FE0}, {0xF2C234F72C23469Full, 0x3FE0}},
  };
  expectAll("fptan", fa::x87::testing::Fptan, kFptan);
  constexpr Case kF2xm1[] = {
    {{0x8B42E0FCEBBACE3Bull, 0xBFC1}, {0xC10E9CC1C2FACBDBull, 0xBFC0}},
    {{0x8000000000000002ull, 0x3FEF}, {0xB17255775C04061Bull, 0x3FEE}},
    {{0xCE98DD67563088A9ull, 0x3FAE}, {0x8F33C47EC5501419ull, 0x3FAE}},
    {{0x8000000000000001ull, 0x3FFD}, {0xC1BF828C6DC54B7Cull, 0x3FFC}},
    {{0xBCBAF3FAA347D5C5ull, 0x3FFD}, {0x950C984AB8ED700Cull, 0x3FFD}},
    {{0xF3F0936D928F5260ull, 0xBFFD}, {0x90007154901314B2ull, 0xBFFD}},
    {{0xCFA3FC26F9E2E41Eull, 0xBFFE}, {0xDC2FAE47FE9E35F3ull, 0xBFFD}},
  };
  expectAll("f2xm1", fa::x87::testing::F2xm1, kF2xm1);
  struct PairCase
  {
    Extended x;
    Extended y;
    Extended result;
  };
  constexpr PairCase kFyl2x[] = {
    {{0xA91E483F54221CA3ull, 0x3FCF}, {0x8000000000000000ull, 0x3FFF}, {0xBE64773D9459E4A8ull, 0xC004}},
    {{0xF0C990A343B24D60ull, 0x4410}, {0x8000000000000000ull, 0x3FFF}, {0x823D2BF50B6E2848ull, 0x4009}},
    {{0xD5306C9CE3052A82ull, 0x3DF1}, {0x9A4E8C9921CC4ADDull, 0xBFFD}, {0x9E4DE9B26FEF778Cull, 0x4006}},
  };
  for (const auto& [x, y, result] : kFyl2x) {
    const Extended actual = fa::x87::testing::Fyl2x(y, x);
    EXPECT_EQ(actual.significand, result.significand) << "fyl2x" << std::hex << " " << x.significand;
    EXPECT_EQ(actual.signExponent, result.signExponent) << "fyl2x" << std::hex << " " << x.significand;
  }
  // Every quadrant, with |y| above and below |x|.
  constexpr PairCase kFpatan[] = {
    {{0xA9E7E2F305047761ull, 0x3FE9}, {0xDDD5C8E335BF5700ull, 0xBFEB}, {0xB0D88D628E7B0764ull, 0xBFFF}},
    {{0xCF2C4DAECE248B6Dull, 0xC011}, {0xB1FEEDF5DC299489ull, 0xC014}, {0xDB8E0EA10B80B6BAull, 0xBFFF}},
    {{0xBD78E2F13659A7EBull, 0xBFE9}, {0xD4BD330BABE24478ull, 0xBFE9}, {0x93192CCB0C6D07A2ull, 0xC000}},
    {{0xCE86B8B823A84122ull, 0xBFED}, {0xAFAB3DD5CD5A6712ull, 0x3FEC}, {0xAF5385429562B9F7ull, 0x4000}},
    {{0xA34269B74A2691F9ull, 0x400B}, {0xBCC1D627B1E45F1Full, 0xC00A}, {0x862EE68E4EFD9453ull, 0xBFFE}},
    {{0x9707E6EBA8715B08ull, 0x400E}, {0x83F5263AF66F80C9ull, 0x400B}, {0xDEC99AA044C018B3ull, 0x3FFB}},
  };
  for (const auto& [x, y, result] : kFpatan) {
    const Extended actual = fa::x87::testing::Fpatan(y, x);
    EXPECT_EQ(actual.significand, result.significand) << "fpatan" << std::hex << " " << x.significand;
    EXPECT_EQ(actual.signExponent, result.signExponent) << "fpatan" << std::hex << " " << x.significand;
  }
}

/**
 * Registers that an Intel Core i7-8700B leaves, chosen by changing one value or step of the procedure at a time:
 * each change tried that any of 1,183,660 recordings shows, one of these shows. This includes one unit in the last
 * place of a table entry from 2 on, of pi, pi/2, the remainder, its square and every step after the series, another
 * order of the tail's factors, one chain in place of the series' two halves, and another limit of the table or the
 * series. Most inner terms of the series weigh less and show only larger changes, listed in
 * https://github.com/Draiget/scfa-re/blob/master/docs/development/X87_MATH.md#steps-of-fpatan.
 * Entry 1 is taken only where the smaller magnitude is 3/64 of the larger, and the direct series gives the same there.
 */
TEST(
  X87Soft,
  ArctangentsAreIntels
)
{
  using fa::x87::testing::Extended;
  struct Case
  {
    Extended y;
    Extended x;
    Extended result;
  };
  constexpr Case kCases[] = {
    {{0xC27E882F7A443F15ull, 0x3FFB}, {0xEAF72DCC21CC6C59ull, 0x3FFF}, {0xD3B78855294AD1DEull, 0x3FFA}},
    {{0x9FBE60F72792BB03ull, 0x3FFF}, {0xDC35B86AECF3953Dull, 0x3FFC}, {0xB33858AA10309629ull, 0x3FFF}},
    {{0xE371570000000000ull, 0x3FFA}, {0xA553550000000000ull, 0x3FFF}, {0xAFFC1254AFCD083Dull, 0x3FFA}},
    {{0xEA6A970000000000ull, 0x3FFA}, {0xA1C3540000000000ull, 0x3FFF}, {0xB95CD2B6F9729FBEull, 0x3FFA}},
    {{0x8E30450000000000ull, 0x3FFD}, {0x88C9370000000000ull, 0xBFFF}, {0xB8CA3849AAE47243ull, 0x4000}},
    {{0x85E5A60000000000ull, 0x3FFE}, {0xC9AF5F0000000000ull, 0x3FFF}, {0xA418C1EB8CA0B0E5ull, 0x3FFD}},
    {{0xD32411D7B7925DB8ull, 0x3FF9}, {0x8DDA2F1BB2E3C721ull, 0x3FF9}, {0xFAAE579D39C52F37ull, 0x3FFE}},
    {{0xAC592D0000000000ull, 0x3FFC}, {0xBF2E430000000000ull, 0x3FFF}, {0xE5D0272019E6C759ull, 0x3FFB}},
    {{0xEF2C76B1F08D269Bull, 0x3FFA}, {0xC1322B3205D1C12Aull, 0x3FFF}, {0x9E621142A66FEF0Dull, 0x3FFA}},
    {{0xDBBD6BDC53D0E5CEull, 0x3FFA}, {0xF1102380B7B9EC16ull, 0x3FFF}, {0xE94AE4FCA0A8E1EFull, 0x3FF9}},
    {{0x9B567C25AF8D4D39ull, 0x400C}, {0xE4F685A58620CDC8ull, 0x400E}, {0xAC0B26B8CB436DDFull, 0x3FFC}},
    {{0xB6C2D80A3C30E3EDull, 0x4001}, {0x8C107DAB26F2F49Dull, 0xC000}, {0xF7E6B20DF03E57CFull, 0x3FFF}},
    {{0xB1194C03B8C0D5C3ull, 0xC00C}, {0xE116D9C721453957ull, 0xC00D}, {0xB1131CF1386419E3ull, 0xC000}},
    {{0x910F660624EF4CC6ull, 0x3FFC}, {0xEA028B80CEA9BF4Bull, 0x3FFF}, {0x9E60056020D54D1Eull, 0x3FFB}},
    {{0xB855B80000000000ull, 0x3FFB}, {0xF1233F0000000000ull, 0x3FFF}, {0xC38C268662E1256Cull, 0x3FFA}},
    {{0xEA4063179CED25F0ull, 0xBFEE}, {0xAD496BB9CE32A04Aull, 0x3FEE}, {0xEF13644371FF8991ull, 0xBFFE}},
    {{0xBF95D0E942ECAA5Cull, 0x3FF2}, {0xE55B244762D11423ull, 0x3FF2}, {0xB2270DF81091CEFBull, 0x3FFE}},
    {{0xEC2966E16C2D74CFull, 0xC000}, {0xEEA73D5F12036D5Dull, 0x4000}, {0xC7B7F65471BC650Dull, 0xBFFE}},
    {{0xB09F4A3D145650DBull, 0xBFF4}, {0x9BF867DB71934135ull, 0xBFF4}, {0x92D3DA34908C66A1ull, 0xC000}},
    {{0x9A98A24A54DE3D30ull, 0x4002}, {0xF9797D7DC3EB257Bull, 0x4003}, {0x99D64A35EC9FE467ull, 0x3FFD}},
    {{0xE9E625998A3B381Full, 0x4005}, {0xA320BCA678F3ABEBull, 0x4005}, {0xF63867954B3D9DA3ull, 0x3FFE}},
    {{0xBE43C17F1C1BA0C7ull, 0x3FFD}, {0xD73E6C0A89A81FFCull, 0x3FFE}, {0xD512EFBD136BCFD1ull, 0x3FFD}},
    {{0xF36273B9A91AF78Cull, 0xC002}, {0x8E1592E53813D3CEull, 0x4006}, {0xDA6D430354A5161Aull, 0xBFFB}},
    {{0xD58103AF48D6F909ull, 0xBFF9}, {0xEA3D84BBDA63CA10ull, 0x3FF9}, {0xBD36DB992878B0BEull, 0xBFFE}},
    {{0xC1B602B7551B496Dull, 0xBFFA}, {0xB4B9F08A4F7B5366ull, 0x3FFC}, {0x860C1B3C26DC77DEull, 0xBFFD}},
    {{0xF3011E90844A6B21ull, 0x4003}, {0x91432DCBAD724516ull, 0x4006}, {0xD315C9BEF4A5EF71ull, 0x3FFC}},
    {{0x8538045A09945AF7ull, 0x3FEE}, {0xA453E107A9D8D560ull, 0x3FEE}, {0xAE64CA772D8793F2ull, 0x3FFE}},
    {{0x81F93044AEB13FB2ull, 0x3FFC}, {0xEBF3967A0CF184CBull, 0x3FFC}, {0x80E4FAAA653B255Dull, 0x3FFE}},
    {{0xFCF687A3E12CE204ull, 0xBFFD}, {0xEBDFDA8CBB410BC9ull, 0x3FFE}, {0xFC024D25C06EBAADull, 0xBFFD}},
    {{0xF1042B4AFF3C3CCDull, 0x400F}, {0xF0F7B2511809B504ull, 0x4010}, {0xED6DD1CA7E167A16ull, 0x3FFD}},
    {{0xC68700A0357B8E1Bull, 0x3FF2}, {0xBA0590334BAF2932ull, 0x3FF2}, {0xD1625936BDD666A1ull, 0x3FFE}},
    {{0x873431B148ED59B7ull, 0xBFEF}, {0xD3146B0854C65148ull, 0x3FEF}, {0x91D75B6883A36F47ull, 0xBFFE}},
    {{0x9ACDCE41C5C4DAC8ull, 0x4007}, {0xC510B5B2C1D55DB2ull, 0x4007}, {0xAA7628C3D2114D54ull, 0x3FFE}},
    {{0x994E799DCA711C60ull, 0x3FF4}, {0xD19C00C3D9D0B705ull, 0x3FF4}, {0xA1A8FFCAA782A331ull, 0x3FFE}},
    {{0xE3B68CF5E80646AEull, 0x4010}, {0xF0DF8D35463CF753ull, 0x4011}, {0xE2139619A76364D9ull, 0x3FFD}},
    {{0xBD5D590195B1F690ull, 0xC00F}, {0xC60A0B1F0AAE5B4Eull, 0x400F}, {0xC354A4AD464AEC52ull, 0xBFFE}},
    {{0x949B4B10F36FCFE2ull, 0xBFED}, {0xFD5C461E4150F9E2ull, 0x3FED}, {0x87CC93B958BC5DA2ull, 0xBFFE}},
    {{0xE5C518B2D63175A8ull, 0x3FF2}, {0x906C0484E3CAEA79ull, 0x3FF4}, {0xC1D23DD3E53CE0DBull, 0x3FFD}},
    {{0xCED010317D215888ull, 0x3FFC}, {0x965FC85BFFEAD0E1ull, 0x3FFF}, {0xAE564174E948536Bull, 0x3FFC}},
    {{0xF0D4B046BB364FD6ull, 0x3FFF}, {0xCF132428AC00B2FBull, 0x3FFF}, {0xDC519A51896AE2DAull, 0x3FFE}},
    {{0xF536DF9B4DE53C3Full, 0x4011}, {0xF255AAE940718F26ull, 0x4013}, {0xFDB823BA08BAFA08ull, 0x3FFC}},
    {{0x852D1B965CD18E94ull, 0x4001}, {0xAC9CF3AB659C6431ull, 0x4002}, {0xBC816E1DF39E4DADull, 0x3FFD}},
    {{0x8428828FB44968A8ull, 0xBFFF}, {0x9709B9C8CE0AC0C0ull, 0x4002}, {0xDF1CF5F3783E1BF0ull, 0xBFFB}},
    {{0xF3AF960000000000ull, 0x3FFA}, {0xA65C3B0000000000ull, 0x3FFF}, {0xBB5D59788DDDFCD5ull, 0x3FFA}},
    {{0xAC3C210B9962FF32ull, 0x3FFD}, {0x834538F626925A5Dull, 0x3FFF}, {0xA2482B1821D560E4ull, 0x3FFD}},
    {{0xDC8919B1827F8E57ull, 0x3FED}, {0xF228C4412E978347ull, 0x3FF0}, {0xE8241BDD591C4820ull, 0x3FFB}},
    {{0xED8BEAE87B030037ull, 0xBFCA}, {0xDC1CADF01482DC7Cull, 0x3FF2}, {0x8A2378B050AFB3F5ull, 0xBFD7}},
    {{0x8401439C032DED4Aull, 0x3FCA}, {0x8FB1EE534EB3FE67ull, 0x3FF2}, {0xEB2C698F967DCF84ull, 0x3FD6}},
    {{0xEA8D6810415DF6E3ull, 0xBFF7}, {0x90D1D8A5C0DD173Dull, 0xBFF8}, {0x9D7F61586E505679ull, 0xC000}},
    {{0xA832777B2902ACC8ull, 0x4001}, {0xCA5D9B8CB4260EACull, 0x4001}, {0xB186023C4945A340ull, 0x3FFE}},
    {{0xDD848FAD63B7EA3Full, 0x4007}, {0xF9CA830468254F68ull, 0x4006}, {0x87591C13478BDFCEull, 0x3FFF}},
    {{0xBAC470FA356EC616ull, 0xBFFE}, {0x9F8DFF393124E524ull, 0x4001}, {0x94C6718225E1C2C4ull, 0xBFFC}},
    {{0xEDC2497F875DFC1Dull, 0xC003}, {0xB951A0F4F7099194ull, 0x4004}, {0x92038DB5FB254E8Aull, 0xBFFE}},
    {{0x8D3018E226C35744ull, 0x3FFB}, {0xD69E8CF93A899E42ull, 0x3FFA}, {0xEBBFC61A34196B62ull, 0x3FFE}},
    {{0xA4C83C2A04C27EB0ull, 0xC008}, {0xF7E87B15E7AD2340ull, 0xC009}, {0xB486DE105CB5584Eull, 0xC000}},
    {{0xEC1A68FF6102651Full, 0x3FF6}, {0xD889C5CF837158DBull, 0xBFF8}, {0xB807B2D401AE6E77ull, 0x4000}},
    {{0xBD47D0CD018CF0F1ull, 0xBFED}, {0xB0CA5EB92D5F4F5Eull, 0xBFEC}, {0x807E32F7114AC9A3ull, 0xC000}},
    {{0xFAC311FE6635E709ull, 0x4001}, {0xF25ACB692B01827Bull, 0xC001}, {0x95B494AC6E533769ull, 0x4000}},
    {{0x87735BD34D95115Eull, 0x4005}, {0xF925F08C1F27B0B5ull, 0x4004}, {0xD3C38C65D1419896ull, 0x3FFE}},
    {{0xDCA1473E36CA00F4ull, 0xBFEB}, {0xA9DDE04FBD9EDBFCull, 0xBFEB}, {0x8E85E6D78A786B3Dull, 0xC000}},
    {{0xDA9C8AF70A442F5Full, 0xBFEA}, {0xC7E11D39D66FAF2Bull, 0x3FEB}, {0x801C1023195F1E33ull, 0xBFFE}},
    {{0x867135B39991496Aull, 0x4005}, {0x8F1EABEF89EEBB2Dull, 0xC005}, {0x98CBF245DCDF20F8ull, 0x4000}},
    {{0xF577FCB0A867BC26ull, 0x3FF3}, {0xF51AAA762F495FF3ull, 0x3FF4}, {0xEDB12C061191D9CCull, 0x3FFD}},
    {{0x9A9E14D2B98CC259ull, 0x3FEF}, {0xB7344E6FA9A06EBDull, 0x3FF1}, {0xD4EE67C46E871D35ull, 0x3FFC}},
    {{0xED3D84E287E23BD4ull, 0x3FFD}, {0xC9FB593A90BF1D94ull, 0xBFFE}, {0xA713B42B56E5A06Aull, 0x4000}},
    {{0xC386CE3CC1D62BD5ull, 0x3FF3}, {0xE5201FD9736C82E8ull, 0x3FF4}, {0xCE7C673E1FF474D6ull, 0x3FFD}},
    {{0xCFCC5321F4CD9FB4ull, 0x3FF2}, {0x982424DF1B530F7Eull, 0xBFF3}, {0xA2B7210CC63B9CA2ull, 0x4000}},
    {{0x853AC0E6CD00D4EEull, 0x3FF7}, {0xD58A6ABC94B235EDull, 0x3FF7}, {0x8ECCD2E77530FA67ull, 0x3FFE}},
    {{0xDFF4A6B81DC89927ull, 0xC003}, {0xA20715958C6B34E1ull, 0x4003}, {0xF1C9BC8FA27B5EF3ull, 0xBFFE}},
    {{0xEE272C135B2FE597ull, 0x3FF3}, {0xED6DAA62021A86AAull, 0x3FF3}, {0xC973B5C4F23F50A1ull, 0x3FFE}},
    // Halfway between two entries, at 19/64: the lower one.
    {{0xDE6A1E5AC8016180ull, 0x400B}, {0x840F0205E6C0D1E4ull, 0x400A}, {0xA41F6C61718A36B9ull, 0x3FFF}},
    {{0xDC8ED599109FB380ull, 0xBFFA}, {0x82F4CED2E1DED294ull, 0x3FF9}, {0xA41F6C61718A36B9ull, 0xBFFF}},
    // Not recorded, but what the procedure's one last rounding gives: the bits far below decide a halfway sum.
    {{0x8000000000000000ull, 0x3FFF}, {0xFFFFFFFFFFFFFFFFull, 0x3FBD}, {0xC90FDAA22168C235ull, 0x3FFF}},
  };
  for (const auto& [y, x, result] : kCases) {
    const Extended angle = fa::x87::testing::Fpatan(y, x);
    EXPECT_EQ(angle.significand, result.significand) << std::hex << y.significand << " " << x.significand;
    EXPECT_EQ(angle.signExponent, result.signExponent) << std::hex << y.significand << " " << x.significand;
  }
}

/**
 * 2^-16382 is the smallest normal operand; f2xm1 of it is a denormal, whose exponent field is 0.
 */
TEST(
  X87Soft,
  DenormalResultHasExponentFieldZero
)
{
  const auto result = fa::x87::testing::F2xm1({0x8000000000000000ull, 1});
  EXPECT_EQ(result.significand, 0x58B90BFBE8E7BCD6ull);
  EXPECT_EQ(result.signExponent, 0);
}

/**
 * The register form takes infinity as the processor encodes it: y log2(infinity) is infinite.
 */
TEST(
  X87Soft,
  RegisterInfinityStaysInfinite
)
{
  const auto result = fa::x87::testing::Fyl2x({0x8000000000000000ull, 16383}, {0x8000000000000000ull, 0x7FFF});
  EXPECT_EQ(result.significand, 0x8000000000000000ull);
  EXPECT_EQ(result.signExponent, 0x7FFF);
}

/**
 * y log2(x) keeps the register's exponent range where the product leaves a double's.
 */
TEST(
  X87Soft,
  PowExtremeExponents
)
{
  constexpr double kInf = std::numeric_limits<double>::infinity();
  EXPECT_EQ(x87_tests::AsUnit<&fa::x87::Pow>(3.0, 1.7e308), kInf);
  EXPECT_EQ(x87_tests::AsUnit<&fa::x87::Pow>(3.0, -1.7e308), 0.0);
  EXPECT_EQ(x87_tests::AsUnit<&fa::x87::Pow>(0.3, 1.7e308), 0.0);
  EXPECT_EQ(x87_tests::AsUnit<&fa::x87::Pow>(0x1.8p1000, 1.5e306), kInf);
  EXPECT_EQ(x87_tests::AsUnit<&fa::x87::Pow>(3.0, 0x1p-1074), 1.0);
  // Powers of two are exact, so only the store rounds: denormals to the last one, then 2^-1075, a tie that gives 0.
  for (int y = -1080; y <= 1030; ++y) {
    EXPECT_EQ(x87_tests::AsUnit<&fa::x87::Pow>(2.0, y), std::ldexp(1.0, y)) << y;
  }
}

/**
 * fpatan adds its series down to 2^-40: the addend cancels all but the series' first term.
 */
TEST(
  X87Soft,
  ArctangentSeriesReachesSmallRatios
)
{
  EXPECT_EQ(x87_tests::AsUnit<&fa::x87::Atan2Plus>(0x1.fffffep-32f, 1.0f, -0x1.fffffep-32f), -0x1p-95f);
}

/**
 * Every result matches across a sweep of ordinary angles to well within a float's ulp, a check
 * of the kernels' arithmetic independent of the hardware.
 */
TEST(
  X87Soft,
  KernelsAgreeWithDoubleMath
)
{
  for (int i = -4000; i <= 4000; ++i) {
    const float x = static_cast<float>(i) * 0.00731f;
    EXPECT_NEAR(x87_tests::AsUnit<&fa::x87::Sinf>(x), std::sin(static_cast<double>(x)), 1e-6) << x;
    EXPECT_NEAR(x87_tests::AsUnit<&fa::x87::Cosf>(x), std::cos(static_cast<double>(x)), 1e-6) << x;
    EXPECT_NEAR(x87_tests::AsUnit<&fa::x87::Atan2f>(x, 1.5f), std::atan2(static_cast<double>(x), 1.5), 1e-6) << x;
    if (x > 0.0f) {
      EXPECT_NEAR(x87_tests::AsUnit<&fa::x87::IntrinsicLn>(x), std::log(static_cast<double>(x)), 1e-6) << x;
    }
    if (std::fabs(x) < 20.0f) {
      const double e = std::exp(static_cast<double>(x));
      EXPECT_NEAR(x87_tests::AsUnit<&fa::x87::IntrinsicExp>(x), e, e * 1e-6) << x;
    }
  }
}

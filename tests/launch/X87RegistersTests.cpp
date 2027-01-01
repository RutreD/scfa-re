// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: tools/x87-registers/X87Registers.h on lines as llvm-objdump prints them, with the
// fault and without. The first case is code of a 32-bit engine that was wrong on a Mac.
#include "x87-registers/X87Registers.h"

#include <gtest/gtest.h>

namespace
{
  /**
   * The lines of `text` as the reader sees them.
   */
  x87::Reader Read(
    const std::string_view text
  )
  {
    x87::Reader reader;
    for (std::size_t begin = 0; begin < text.size();) {
      const std::size_t end = std::min(text.find('\n', begin), text.size());
      reader.Line(text.substr(begin, end - begin));
      begin = end + 1;
    }
    return reader;
  }

  /**
   * How many faults one x87 calculation has with `after` behind it.
   */
  std::size_t After(
    const std::string_view after,
    const std::string_view calculation = "fpatan"
  )
  {
    std::string text = "  401000:      \t";
    text += calculation;
    text += "\n  401002:      \tfstp\tdword ptr [esi + 0x64]\n  401005:      \t";
    text += after;
    return Read(text).Finds().size();
  }
} // namespace

// The two angles of a shot: the root in xmm0 is needed again after the first fpatan.
TEST(
  X87Registers,
  OfTheWrongShotAreFound
)
{
  const x87::Reader reader = Read(R"(
00401000 <.text>:
  8a28df:      	movsd	xmm0, qword ptr [esi + 0xd8]
  8a28e7:      	cvtsd2ss	xmm0, xmm0
  8a28fd:      	addss	xmm1, xmm0
  8a291a:      	fld	dword ptr [esi + 0x2c]
  8a291d:      	fpatan
  8a291f:      	fstp	dword ptr [esi + 0x64]
  8a2922:      	movss	xmm2, dword ptr [esi + 0x64]    # xmm2 = mem[0],zero,zero,zero
  8a2927:      	subss	xmm3, xmm0
  8a2947:      	fpatan
  8a2949:      	fstp	dword ptr [esi + 0x64]
  8a294c:      	movss	xmm1, dword ptr [esi + 0x64]
)");
  EXPECT_EQ(reader.Calculations(), 2U);
  ASSERT_EQ(reader.Finds().size(), 1U);
  EXPECT_NE(reader.Finds()[0].calculation.find("8a291d"), std::string::npos);
  EXPECT_NE(reader.Finds()[0].read.find("8a2927"), std::string::npos);
}

TEST(
  X87Registers,
  AreFoundInEachKindOfRead
)
{
  EXPECT_EQ(After("addss\txmm1, dword ptr [esi]"), 1U);
  EXPECT_EQ(After("ucomiss\txmm1, dword ptr [esi]"), 1U);
  EXPECT_EQ(After("movss\tdword ptr [esi], xmm7"), 1U);
  EXPECT_EQ(After("movaps\txmm1, xmm2"), 1U);
  EXPECT_EQ(After("cvtsd2ss\txmm0, xmm0"), 1U);
  EXPECT_EQ(After("xorps\txmm0, xmm1"), 1U);
}

TEST(
  X87Registers,
  AreFoundAfterEachCalculation
)
{
  for (const char* const calculation :
       {"fpatan",
        "fptan",
        "fsin",
        "fcos",
        "fsincos",
        "fyl2x",
        "fyl2xp1",
        "f2xm1",
        "fscale",
        "frndint",
        "fprem",
        "fprem1",
        "fsqrt",
        "fdiv\tdword ptr [esi]",
        "fdivr\tst, st(1)",
        "fdivp\tst(1), st",
        "fdivrp\tst(1), st",
        "fidiv\tdword ptr [esi]",
        "fidivr\tdword ptr [esi]"}) {
    EXPECT_EQ(After("addss\txmm1, xmm2", calculation), 1U) << calculation;
  }
}

/**
 * What the compiler writes itself, and what does not calculate.
 */
TEST(
  X87Registers,
  AreNotAskedForAfterOtherInstructions
)
{
  for (const char* const other :
       {"fld\tdword ptr [esi]", "fistp\tdword ptr [esi]", "fadd\tdword ptr [esi]", "fldcw\tword ptr [esi]"}) {
    EXPECT_EQ(After("addss\txmm1, xmm2", other), 0U) << other;
  }
}

TEST(
  X87Registers,
  AreRightOnceWritten
)
{
  EXPECT_EQ(After("movss\txmm1, dword ptr [esi]\n  401009:      \taddss\txmm1, xmm1"), 0U);
  EXPECT_EQ(After("xorps\txmm1, xmm1\n  401009:      \taddss\txmm1, xmm1"), 0U);
  EXPECT_EQ(After("cvtsi2ss\txmm1, eax\n  401009:      \tmovss\tdword ptr [esi], xmm1"), 0U);
  EXPECT_EQ(After("mov\teax, dword ptr [esi]"), 0U);
  for (const char* const load : // the size of what is read is no register, whatever follows its "xmm"
       {"movaps\txmm0, xmmword ptr [esi]",
        "movups\txmm3, xmmword ptr [esp + 0x24]",
        "movapd\txmm7, xmmword ptr [0xd3af00]"}) {
    EXPECT_EQ(After(load), 0U) << load;
  }
}

/**
 * Many instructions replace a part of a register. What they leave is as old as before.
 */
TEST(
  X87Registers,
  AreFoundInThePartThatWasNotWritten
)
{
  const auto written = [](const std::string& by, const std::string& read) {
    return After(by + "\n  401009:      \t" + read);
  };
  for (const char* const half : // the lower half of xmm1 is new, the upper one is not
       {"movsd\txmm1, xmm2",
        "movlps\txmm1, qword ptr [esi]",
        "movlpd\txmm1, qword ptr [esi]",
        "cvtsi2sd\txmm1, eax",
        "cvtss2sd\txmm1, dword ptr [esi]",
        "sqrtsd\txmm1, qword ptr [esi]"}) {
    const std::string first =
      std::string(half).ends_with("xmm2") ? "movsd\txmm2, qword ptr [esi]\n  401007:      \t" : "";
    EXPECT_EQ(written(first + half, "movhpd\tqword ptr [edx], xmm1"), 1U) << half;
    EXPECT_EQ(written(first + half, "addps\txmm1, xmmword ptr [edx]"), 1U) << half;
    EXPECT_EQ(written(first + half, "movsd\tqword ptr [edx], xmm1"), 0U) << half;
    EXPECT_EQ(written(first + half, "addsd\txmm1, xmm1"), 0U) << half;
  }
  for (const char* const lowest : // only the lowest quarter is new
       {"movss\txmm1, xmm2",
        "cvtsi2ss\txmm1, eax",
        "cvtsd2ss\txmm1, qword ptr [esi]",
        "sqrtss\txmm1, dword ptr [esi]",
        "rcpss\txmm1, dword ptr [esi]"}) {
    const std::string first =
      std::string(lowest).ends_with("xmm2") ? "movss\txmm2, dword ptr [esi]\n  401007:      \t" : "";
    EXPECT_EQ(written(first + lowest, "movsd\tqword ptr [edx], xmm1"), 1U) << lowest;
    EXPECT_EQ(written(first + lowest, "movaps\txmmword ptr [edx], xmm1"), 1U) << lowest;
    EXPECT_EQ(written(first + lowest, "mulss\txmm1, xmm1"), 0U) << lowest;
  }
  for (const char* const upper : {"movhps\txmm1, qword ptr [esi]", "movhpd\txmm1, qword ptr [esi]"}) {
    EXPECT_EQ(written(upper, "movss\tdword ptr [edx], xmm1"), 1U) << upper;
    EXPECT_EQ(written(upper, "movhpd\tqword ptr [edx], xmm1"), 0U) << upper;
  }
  // A half that goes from one register to another: xmm2 is new, or only its lower half is.
  const std::string whole = "movaps\txmm2, xmmword ptr [esi]\n  401007:      \t";
  const std::string half = "movlps\txmm2, qword ptr [esi]\n  401007:      \t";
  EXPECT_EQ(written(whole + "movhlps\txmm1, xmm2", "movhpd\tqword ptr [edx], xmm1"), 1U);
  EXPECT_EQ(written(whole + "movhlps\txmm1, xmm2", "movlpd\tqword ptr [edx], xmm1"), 0U);
  EXPECT_EQ(After(half + "movhlps\txmm1, xmm2"), 1U);
  EXPECT_EQ(written(whole + "movlhps\txmm1, xmm2", "movlpd\tqword ptr [edx], xmm1"), 1U);
  EXPECT_EQ(written(whole + "movlhps\txmm1, xmm2", "movhpd\tqword ptr [edx], xmm1"), 0U);
  EXPECT_EQ(After(half + "movlhps\txmm1, xmm2"), 0U);
  // What reads only the part that is new, and what reads more.
  EXPECT_EQ(After(half + "cvtsd2ss\txmm1, xmm2"), 0U);
  EXPECT_EQ(After(half + "cvtps2pd\txmm1, xmm2"), 0U);
  EXPECT_EQ(After(half + "cvtpd2ps\txmm1, xmm2"), 1U);
  EXPECT_EQ(After(half + "ucomisd\txmm2, qword ptr [edx]"), 0U);
  EXPECT_EQ(After(half + "pabsd\txmm2, xmm2"), 1U);
  // Two halves make a whole one, and a load clears what it does not fill.
  EXPECT_EQ(
    written("movlps\txmm1, qword ptr [esi]\n  401007:      \tmovhps\txmm1, qword ptr [edi]", "addps\txmm1, xmm1"), 0U
  );
  EXPECT_EQ(written("movss\txmm1, dword ptr [esi]", "movaps\txmmword ptr [edx], xmm1"), 0U);
  EXPECT_EQ(written("movd\txmm1, eax", "movaps\txmmword ptr [edx], xmm1"), 0U);
}

/**
 * The limit that X87Registers.h names: one straight piece of code.
 */
TEST(
  X87Registers,
  AreNotFollowedOverAJump
)
{
  EXPECT_EQ(After("jne\t0x401020 <.text+0x20>\n  401007:      \taddss\txmm1, xmm2"), 0U);
  EXPECT_EQ(After("call\t0x401020 <.text+0x20>\n  40100a:      \taddss\txmm1, xmm2"), 0U);
  EXPECT_EQ(After("ret\n\n00401010 <other>:\n  401010:      \taddss\txmm1, xmm2"), 0U);
  EXPECT_EQ(After("nop\n\n00401010 <other>:\n  401010:      \taddss\txmm1, xmm2"), 0U);
}

/**
 * Another form of the disassembly must not pass for a program without a fault: the program then says so and fails.
 */
TEST(
  X87Registers,
  OfATextThatIsNoDisassemblyAreNotRead
)
{
  EXPECT_EQ(Read("").Calculations(), 0U);
  EXPECT_EQ(Read("llvm-objdump: error: 'headless.exe': No such file or directory\n").Calculations(), 0U);
}

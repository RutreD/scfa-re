// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "platform/PlatformDefines.h"

#if SCFA_ARCH_X86 // math/rounding#x87-in-software

/**
 * One block of x87 instructions of the 32-bit engine, in AT&T syntax:
 *
 * ```cpp
 * SCFA_X87(
 *   "flds %[x]\n"
 *   "fsqrt\n"
 *   "fstps %[result]\n",
 *   ([result] "=m"(result)),
 *   [x] "m"(x)
 * );
 * ```
 *
 * First the instructions, then the results in parentheses (`()` for none), then the operands. A pointer is an operand
 * `"r"`; the block may read and write what it points to. A result that is stored before the last operand is read gets
 * `"=&m"`. In this syntax `fsub` and `fsubr`, and `fdiv` and `fdivr`, also with `p`, have each other's name when their
 * destination is `%%st(1)` to `%%st(7)`.
 *
 * GUARDED(sim-parity): the block names `xmm0` to `xmm7` as overwritten, so the compiler needs no value there after it.
 *
 * - Why: Rosetta runs the 32-bit game under Wine on a Mac with Apple silicon. When x87 had read a value that SSE had
 *   stored just before, SSE arithmetic after the block computed with a wrong register. Seen after `fpatan`, `fptan`,
 *   `fprem`, `fprem1`, `fsqrt` and `fdiv`, with each of the eight registers; not after the other instructions tried.
 * - Evidence: ThinLTO inlined `fa::atan2f` into `CalculateFiringPitch`. The root of the discriminant stayed in `xmm0`,
 *   and the low arc of a Seraphim scout became 1.294 instead of 0.136 radians. In replay 28013263 the state left the
 *   right program's at beat 1336, and the recorded checksum of beat 1350 failed. The same bytes in a small program:
 *   20,000 of 20,000 results wrong under Rosetta, none on the processors of Intel and AMD tried.
 * - So the tests of tests/sim_math/X87BlockTests.cpp pass on a processor also without the names. Only Rosetta decides.
 * - Cost: the compiler loads a value again that it needs after the block. ThinLTO may still inline the block.
 * - Guard: tests/launch/OptimizeRules.cpp finds an x87 block that is written without this macro.
 */
#define SCFA_X87(code, results, ...)                                                                                   \
  __asm__ __volatile__(code                                                                                            \
                       : SCFA_X87_LIST results                                                                         \
                       : __VA_ARGS__                                                                                   \
                       : "memory",                                                                                     \
                         "cc",                                                                                         \
                         "st",                                                                                         \
                         "st(1)",                                                                                      \
                         "st(2)",                                                                                      \
                         "st(3)",                                                                                      \
                         "st(4)",                                                                                      \
                         "st(5)",                                                                                      \
                         "st(6)",                                                                                      \
                         "st(7)",                                                                                      \
                         "xmm0",                                                                                       \
                         "xmm1",                                                                                       \
                         "xmm2",                                                                                       \
                         "xmm3",                                                                                       \
                         "xmm4",                                                                                       \
                         "xmm5",                                                                                       \
                         "xmm6",                                                                                       \
                         "xmm7")

/**
 * The results of `SCFA_X87` without their parentheses.
 */
#define SCFA_X87_LIST(...) __VA_ARGS__

#endif

# x87 math

The 2007 game computed parts of its simulation on the x87 floating-point unit, and those results decide what every player's machine computes. This page describes how the engine gives the same bits on a processor without that unit, and in less time on one that has it.

- [Layers](#layers)
- [Reference: Intel](#reference-intel)
- [The procedures](#the-procedures)
- [Fast paths](#fast-paths)
- [Compiler settings](#compiler-settings)
- [Measured agreement](#measured-agreement)
- [Checks](#checks)
- [Not proved](#not-proved)

## Layers

| Layer | Responsibility | Owner |
|---|---|---|
| Routine interface | The names and signatures the simulation calls | [`X87Routines.h`](https://github.com/Draiget/scfa-re/blob/master/src/legacy/math/X87Routines.h) |
| Hardware routines | The retail instruction sequences on an x87 unit | [`X87Math64.S`](https://github.com/Draiget/scfa-re/blob/master/src/legacy/math/X87Math64.S), and [`X87Math64.asm`](https://github.com/Draiget/scfa-re/blob/master/src/legacy/math/X87Math64.asm) on Windows |
| Software routines | The same sequences, instruction by instruction, without the unit | [`x87`](https://github.com/Draiget/scfa-re/tree/master/src/legacy/math/x87), behind [`X87Soft.h`](https://github.com/Draiget/scfa-re/blob/master/src/legacy/math/X87Soft.h) |
| Selection | One of the two per build: software where the target has no x87 unit, or with `SCFA_SOFT_X87` | [`ScfaX87.cmake`](https://github.com/Draiget/scfa-re/blob/master/cmake/ScfaX87.cmake) |
| Both, on x86-64 | The software's fast paths where the processor has a fused multiply-add, the unit elsewhere: [x86-64 with FMA](#x86-64-with-fma) | [`X87Fma.h`](https://github.com/Draiget/scfa-re/blob/master/src/legacy/math/X87Fma.h), [`X87SoftFma.cpp`](https://github.com/Draiget/scfa-re/blob/master/src/legacy/math/x87/X87SoftFma.cpp) |
| Entry points | The conditions around the routines: domain errors, signs, conversions to integers | [`X87Math.cpp`](https://github.com/Draiget/scfa-re/blob/master/src/legacy/math/X87Math.cpp) |

Inside the software routines:

| Folder | Responsibility | Files |
|---|---|---|
| [`x87/common`](https://github.com/Draiget/scfa-re/tree/master/src/legacy/math/x87/common) | What the folders below rest on: wide integers, the bits of a `double`, the host's operations, Intel's constants | `HostFp.h`, `IeeeBits.h`, `IntelConstants.h`, `LaneOrder.h`, `WideInt.h` |
| [`x87/intel`](https://github.com/Draiget/scfa-re/tree/master/src/legacy/math/x87/intel) | An x87 register (`Ext`: a 64-bit significand, extended exponent, NaN rules), its conversions and its arithmetic, which rounds each exact result once | `Register.h`, `Round.h`, `Convert.h`, `Arithmetic.h` |
| | The transcendental instructions: Intel's own procedures (`microcode`) on finite operands, with their register widths and roundings, and the fixed results for zeros, infinities and NaNs | `MicroOps.h`, `Trig.h`, `Atan.h`, `Log.h`, `Exp.h` |
| [`x87/model`](https://github.com/Draiget/scfa-re/tree/master/src/legacy/math/x87/model) | The retail instruction sequences on those registers. They define every result | `Trig.h`, `Angles.h`, `LogExp.h`, `Arithmetic.h` |
| [`x87/fast`](https://github.com/Draiget/scfa-re/tree/master/src/legacy/math/x87/fast) | The approximations, one file each with its constants | `TrigKernel.h`, `AtanKernel.h`, `AtanTables.h`, `LogKernel.h`, `LogTable.h`, `ExpKernel.h`, `Binary64.h`, `Constants.h` |
| | The errors and margins of the approximations, and whether one settles the stored result | `ErrorBound.h`, `Decide.h`, `Round24.h` |
| | The routines in a few operations of the processor. Each gives the model's bits or declines | `TrigAttempt.h`, `AnglesAttempt.h`, `LogExpAttempt.h`, `ArithmeticAttempt.h` |
| [`x87`](https://github.com/Draiget/scfa-re/tree/master/src/legacy/math/x87) | The entry points: the fast routine first, then the model | `X87SoftTrig.cpp`, `X87SoftAngles.cpp`, `X87SoftLogExp.cpp`, `X87SoftArithmetic.cpp` |
| | The fast routines once more, for an x86-64 processor with a fused multiply-add | `X87SoftFma.cpp` |

`fast` and the two folders of the model never include each other, so an error in one side cannot hide in the other, which it is compared with. [`X87Includes.h`](https://github.com/Draiget/scfa-re/blob/master/cmake/gates/X87Includes.h) checks it, and that each file is included only where it belongs. The tests also compile each header alone.

## Reference: Intel

Addition, subtraction, multiplication, division and square root have, where the operation is valid, one correctly rounded result for a given precision and rounding control, so every x87 unit without a fault agrees on it. The transcendental instructions do not: their last bit depends on the processor. Of the first 131,072 `acos` inputs of `scfa_math_dump`, Intel and AMD EPYC store a different `double` for four ([measurement](https://github.com/Draiget/scfa-re/issues/623#issuecomment-7686008278)).

The reference is Intel, because [`golden.txt`](https://github.com/Draiget/scfa-re/blob/master/tests/math_dump/golden.txt) holds Intel's results. The outputs AMD gives instead are listed in [`cpu_variants.txt`](https://github.com/Draiget/scfa-re/blob/master/tests/math_dump/cpu_variants.txt).

Intel's transcendental instructions are not correctly rounded in their 64th bit, so a more accurate function does not reproduce them. The software follows the procedure instead of the mathematical function.

## The procedures

Registers hold 67-bit significands. Every operation truncates to 67 bits unless a step says "at 64 bits", which means rounded to nearest, ties to even. The instruction's result is rounded once, at 64 bits.

A *chain* evaluates a polynomial from its highest term: each product is truncated, each sum rounded at 64 bits. *Two halves* means one chain for the even terms and one for the odd, both in the square of the variable.

Zeros, infinities and NaNs never enter these procedures; the instruction's fixed results for them are returned first.

### `fpatan`, step by step

1. **Quotient.** `n / d` is the smaller magnitude over the larger, so `t = n / d` is in [0, 1].
2. **Table entry.** `k` is `32 t` rounded to the nearest integer, halves down. Below `t = 3/64`, `k = 0`.
3. **Remainder.** `r = (t - k/32) / (1 + t k/32)`. Numerator and denominator are formed exactly and truncated, then divided. For `k = 0`, `r` is the truncated quotient.
4. **Square.** `w = r²`, with one factor cut to its top 64 bits and the product rounded to nearest at **64 bits**. `w2 = w²`, truncated.
5. **Series.** Two halves, each evaluated from its highest term, every sum in them truncated:

   | | `even` | `odd` |
   |---|---|---|
   | `k = 0` | `c3 + w2 (c7 + w2 c11)` | `c5 + w2 (c9 + w2 c13)` |
   | `k > 0` | `c3 + w2 c7` | `c5 + w2 c9` |

   The two rows use different coefficients. The series is skipped when `|r|` is below 2^-40.
6. **Tail.** `even + odd w`, rounded to nearest-even at **64 bits**, times the truncated product `w r`.
7. **Angle.** `atan(k/32) + (r + tail)`, taken from pi/2 or pi as the quadrant needs. The last addition is rounded once, to nearest-even at **64 bits**.

### `fsin`, `fcos`, `fptan`

1. **Tiny.** Below 2^-68 the angle is its own sine and tangent, and its cosine is 1.
2. **Reduction.** `|x| = N pi/2 + r` with pi truncated after 64 fraction bits and `N` the nearest integer. `r` is exact. `N mod 4` selects the function and the sign.
3. **`|r| < 1/4`.** `q = r²`.
   - `fsin`, `fcos`: the series in two halves, with `q²` formed from `q` and `q` cut to 64 bits. Sine is `r + r s`, `s` rounded at 64 bits; cosine is `1 + s`.
   - `fptan`: the same coefficients in one chain each.
4. **`|r| >= 1/4`.** `b` is the middle of `r`'s interval, 1/16 wide below 1/2 and 1/8 above. With `d = r - b`, sine is `sin b + (sin b (cos d - 1) + cos b sin d)`; cosine is formed alike.
5. **`fptan`.** Sine and cosine are truncated, then divided; the quotient is the result.

### `f2xm1`

1. **Below 2^-68** the result is `x ln 2`.
2. **`|x| < 1/4`.** `t = x ln 2`. Its square multiplies `t` truncated by `t` rounded at 64 bits. The result is `t + (t²/2 + (even + odd))`, the inner sums at 64 bits.
3. **`|x| >= 1/4`.** `c` is the middle of `x`'s interval, 1/64 wide below 1/2 and 1/32 above. The result is `(2^c - 1) + 2^c (2^(x - c) - 1)`, with `2^c - 1` from a table.

### `fyl2x`

1. **`7/8 < x < 9/8`.** `z = 2 log2(e) (x - 1) / (x + 1)`, and `log2 x = z + z s` with the series `s` in two halves. The product `z s` joins the sum unrounded.
2. **Otherwise** `x = 2^E m`, and `c` is the middle of `m`'s 1/32 interval. `log2 x` is `E + log2 c` plus a series in `v = 2 (m - c) / (m + c)`. The table holds `log2 c` as a 40-bit part, which `E` joins exactly, and a trailing part.
3. **Result.** `log2 x`, truncated, times `y`, rounded once.

### Sources

- The table and coefficients of `fpatan`, and pi, are the Pentium's constant ROM as [read from the chip by Ken Shirriff](https://www.righto.com/2025/01/pentium-floating-point-ROM.html). Its order of operations and its roundings were found by fitting candidate procedures to measured results, not read from a document of Intel's.
- The steps and constants of the other five instructions follow [softfpu](https://github.com/robertothais/softfpu/blob/ad4975304554a005e373601792739bed129bb78a/doc/transcendentals.md). [Its survey](https://x87survey.org/results) reports the same registers from every Intel processor tested, from the Pentium to Arrow Lake, and different ones from AMD's.

<details>
<summary>softfpu's licence</summary>

```text
MIT License

Copyright (c) 2026 Roberto Thais

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

</details>

## Fast paths

A routine with a transcendental instruction first runs in `double` arithmetic. The result is an approximation `v` with a known bound on its distance from the instruction's own result `Q`.

1. The routine finds the midpoint between the two stored values around `v`.
2. If `v` is farther from it than the bound, `Q` lies on the same side, so both round to the same stored value. That value is returned.
3. Otherwise the routine declines, and the exact routine runs.

This is [Ziv's strategy](https://doi.org/10.1145/114697.116813). A routine with several rounded steps decides at each of them. Infinities, NaNs and operands outside the kernels' range always go to the exact routine, and so do denormal results where the store is the rounding that is decided. So does a zero, except where the result follows from it exactly: an angle of zero, alone, in a product or in a blend, a heading along an axis, and `Pow` with a whole power of two as its result or a power of two with an exponent of whole halves. `IntrinsicExp` answers arguments up to 87 in size, whose results are normal floats.

The bound covers three errors: the kernel's own, the roundings after it, and 2^-62 per instruction for the distance between `Q` and the true function.

The fast paths need a fused multiply-add instruction, because the bounds assume one rounding. A build for a processor without it, such as baseline x86-64, runs the exact routines only. The x86-64 engine has the fast paths a second time, for the processors that have the instruction: [x86-64 with FMA](#x86-64-with-fma).

### The kernels

A stored `float` needs an approximation good to about 2^-40: at that bound some thirty calls in a million are too close to a midpoint, and each costs a few hundred cycles, so 0.01 cycles a call. What is more exact than that is work without a use. Every kernel therefore computes in single doubles, without the low halves of an exact calculation, except where a sum may cancel most of the result or the result is stored as a `double`.

| Kernel | How | Tables |
|---|---|---|
| Sine, cosine | The angle less a multiple of pi/2, then one polynomial of five terms. The row of the quadrant holds its coefficients, the choice of sine or cosine, and the sign, so nothing is selected or negated afterwards. For both at once, the same with two rows in the two lanes of a register | 256 bytes, 512 for both |
| Arctangent | The operands turned back by the nearest of 34 angles, `t = (y cos g - x sin g) / (x cos g + y sin g)`. The angle is chosen by the difference of the two floats' bits, which is nearly the logarithm of their quotient, so there is one division and no exchange of the operands. An `x` below 2^-122 in size, zero excepted, is declined: a denormal `y` looks larger than it is there and would get a turn beyond its angle. Then `g` plus a polynomial of three terms, four for a sum | 1,088 bytes |
| Arccosine, arcsine | The same turn. The operands already lie on a circle whose radius differs from 1 by the root's rounding alone, so it needs no division: both are scaled by that difference, and the turned sine goes into a polynomial of three terms | the same |
| Logarithm | The factor `1/c` of one of 64 intervals and a polynomial of four terms, six for the exponent of a power | 1,024 bytes |
| Power | 128 steps an octave and a polynomial of three terms. The step's octave is added to the exponent as an integer | 1,024 bytes |

The coefficients give the least largest error over the kernel's range (Remez exchange), not the Taylor series: the same terms are worth six to nine bits more.

### Error bounds

A margin bounds the distance to the value that the exact routine hands to the same rounding. Margins are relative, or in units of the last place of the approximated `double` (ulps). An ulp is 2^-53 to 2^-52 of the value, so a margin of n ulps guarantees only n · 2^-53. The errors below are in units of 2^-53, relative.

| Routines | Error to cover | Margin |
|---|---:|---|
| `Sinf`, `Cosf`, `SinCosf` | 694.1 | 1,024 ulps |
| `Tanf` | 750.1 | 1,024 ulps |
| `SinTimesCos`, `CosTimesCos` | 1,389.1 | 2,048 ulps |
| `SinOfProductTimes`, `SlerpSphericalBlend` | 695.1 at each decision | 1,024 ulps |
| `Atan2f` | 3,132.1 | 8,192 ulps |
| `Acosf`, `Asinf` | 989.1 | 1,024 ulps |
| `Atan2Plus`, `Atan2Difference` | 60.8 of the angle, 2 of the sum | 2^-47 of the angle and 2^-51.9 of the sum |
| `Atan2Difference`, second attempt | 2^-61.83, relative, for each angle | 1 ulp of the first angle's high half, then 2^-61.75 of the second and 2^-51.9 of the difference |
| `IntrinsicLn`, `IntrinsicLog10`, `ScaledLnQuotient` | 3,086.6 | 8,192 ulps |
| `IntrinsicLnQuotient` | 6,169.1 | 8,192 ulps |
| `IntrinsicExp` | 1.5 for the argument, 3,806.1 for the power | 4 ulps, 8,192 ulps |
| `Pow` | 12.7 for the exponent, 3,806.1 for the power | 2^-49.3, 8,192 ulps |
| `Acos`, `Asin` | 2^-61.83, relative | 2^-61.75 |

A margin that is a power of two is one addition and one comparison of the bits above it.

Each error is a sum. The terms are constants beside the margins in [`ErrorBound.h`](https://github.com/Draiget/scfa-re/blob/master/src/legacy/math/x87/fast/ErrorBound.h), rounded up, and the compiler checks every sum against its margin.

Derived, by a forward error analysis:

- **Truncation** of the polynomials: 47 for the sine, 690 for the cosine, 3,074 for the arctangent (2.7 for a sum), 924 for the arccosine and arcsine with the second order of their scaling, 3,075 for the logarithm (0.1 for a power's exponent) and 3,802 for the power. The errors are evaluated at 95 digits over the kernel's range, relative to the result.
- **Evaluation and tables:** the roundings of the polynomial and of the table's entries, bounded over small intervals of the reduced operand, with every table entry: 4.0 for the sine, 3.6 for the cosine, 57.4 for the arctangent, 64.5 for the arccosine and arcsine, 8.5 for the logarithm, 2.1 for the power. `ErrorBound.h` rounds them up.
- **Reduction:** one rounding, counted above. The fast and the exact routine take the same exact remainder by Intel's 66-bit pi. Near an odd multiple of pi/4 they may choose neighbouring quadrants, which shifts the angle by 2^-68.7.

Measured:

- **The instructions:** 2^-62 each, against the true function; the evidence is below.

The allowance is measured, not derived. The second attempt of `Atan2Difference` and the `double` `Acos` and `Asin` rest on it. The margin of every other decision of an instruction's result would hold more than 100 times as much.

The measured 2^-62 allowance is about twice what the instructions need:

- `fpatan` lies within 2^-63.67 of the true arctangent on every case measured: every float for `asin`, and 400 million random operands.
- `fsin`, `fcos`, `fptan`, `fyl2x` and `f2xm1` are at most one unit in the 64th bit from the correctly rounded value, which is less than 2^-62. Measured on 490 million operands spread over the floats and, for `fyl2x`, random doubles.

`Acosf` and `Asinf` stand for the double routine followed by a store as a float, two roundings after the instruction's. They need no extra margin: the ends of a float's rounding interval are doubles, so the store as a double never carries a value across one.

### Arithmetic routines

A register keeps 24 bits and a 15-bit exponent. A `float` operation keeps the same 24 bits, so the two differ only where a step leaves the `float` range. The routines check their results for that instead of reading the processor's status flags: a compiler may evaluate an operation on constants itself, and then no flag is raised.

- **Sums** lose nothing at the lower end: a sum of two floats that is denormal is exact.
- **Products and quotients** may lose bits when the result is 2^-126 or smaller and no operand is zero. 2^-126 itself counts, since a smaller value can round up to it. Such a loss changes no sum that is 2^-100 or larger.
- **Overflow** shows as an infinity or a NaN in the result.

A routine whose check fails runs again on registers.

### Stored products

`fa::MultiplyStored`, `fa::MultiplyAddStored` and `fa::DotStored` ([`X87Float.h`](https://github.com/Draiget/scfa-re/blob/master/src/legacy/math/X87Float.h)) are for a product, a product plus an addend, and a sum of two or three products that is stored as a `float` at once. They compute in `float` arithmetic and apply the rules above to the result: each product is above 2^-126 or has a zero operand, and the stored sum is finite. An inner sum that leaves the `float` range and comes back into it on a register is an infinity or a NaN here, so the check fails for it too. Then the same expression is evaluated on `fa::X87Float`, as it was before. The helpers have no switch, like `fa::AddStored`: there is no input for which they give other bits.

The [geometry queries](https://github.com/Draiget/scfa-re/blob/master/src/moho/math/GeomQueries.cpp) use them for their dot products, scaled vectors and squared distances to a box. Nanoseconds per call, the least of 6 runs and their range, each run over the same 2,048 cases: boxes with centres within 500 of the origin and extents from 0.5 to 5, half of them turned about the vertical axis, points within 8 of the box's centre, spheres of radius 0.5 to 3, segments 1 to 20 long. Both columns end with the same checksum over the results.

| Query | x86-64, Linux, Xeon Gold 6144: before | After | 32-bit Windows program, Xeon E5-2690 v2: before | After |
|---|---:|---:|---:|---:|
| Distance from a point to a box | 136 (136-152) | 81 (81-104) | 275 (275-362) | 129 (129-194) |
| A box against a sphere | 74 (74-84) | 39 (39-53) | 133 (133-198) | 72 (72-132) |
| A point in a box | 32 (32-37) | 19 (19-22) | 60 (60-83) | 33 (33-48) |
| Distance from a point to a segment | 58 (58-68) | 40 (40-45) | 139 (139-165) | 61 (61-82) |
| A segment against a box | 155 (155-204) | 111 (111-139) | 285 (285-447) | 190 (190-203) |
| A segment against a sphere | 66 (66-81) | 48 (48-59) | 136 (136-192) | 93 (93-110) |
| A line against a box | 108 (108-128) | 70 (70-89) | 205 (205-304) | 141 (141-177) |
| Two flat boxes | 93 (93-102) | 46 (46-59) | 172 (172-258) | 82 (82-127) |

The 32-bit program was compiled with the engine's own options for that platform, without a recorded profile and without link-time optimization. A dot product of two vectors was 148 instructions with a conversion to `double`, a multiplication and a rounding by integer operations for each step; it is 80, of which about 40 run when the check holds. Not measured: ARM64, and x86-64 on Windows.

### Calls that reach the exact routine

Measured on an Apple M4 with the processor's own counters, only on its performance cores.

Operands spread evenly over the ranges a game uses, 16.8 million per row.

| Routine | Calls per million that the fast path leaves | Cycles of one such call |
|---|---:|---:|
| `Sinf` | 4.0 | 302 |
| `Cosf` | 4.2 | 288 |
| `Tanf` | 3.9 | 436 |
| `Acos`, a `double` | 3321 | 565 |
| `Asin`, a `double` | 3332 | 599 |
| `Acosf` | 5.0 | 503 |
| `Asinf` | 4.4 | 509 |
| `Atan2f` | 29.7 | 352 |
| `Atan2Plus` | 0.4 | 360 |
| `Atan2Difference` | 31.2 | 66 (its second attempt) |
| `Pow` | 42.3 | 779 |
| `IntrinsicExp` | 34.5 | 455 |
| `IntrinsicLn` | 31.1 | not measured |
| `IntrinsicLog10` | 31.4 | 324 |
| `IntrinsicLnQuotient` | 31.1 | 699 |
| `ScaledLnQuotient` | 32.2 | 411 |
| `SinTimesCos` | 6.8 | 578 |
| `CosTimesCos` | 7.5 | 587 |
| `SinOfProductTimes` | 3.9 | 330 |
| `SlerpSphericalBlend` | 12.5 | 1085 |
| The arithmetic routines | 0 | - |

Operands a game repeats, one million per row. Cycles are the average of a whole call.

| Operands | Calls per million that reach the exact routine | Cycles |
|---|---:|---:|
| Equal headings | 1,454 | 78 |
| Equal headings, one scaled | 1,400 | 82 |
| Headings within 1e-4 rad | 4 | 21 |
| Headings within 1e-6 rad | 124 | 65 |
| One heading along an axis | 0 | 24 |
| Both headings along +z | 0 | 23 |
| `Sinf` of 0 | 0 | 5 |
| `Atan2f` along an axis | 0 | 12 |
| `Acosf` of 0 | 0 | 9 |
| `Acosf` of 1 and -1 | 500,000 | 22 |
| `SinTimesCos`, sine of 0 | 0 | 10 |
| `SinOfProductTimes`, zero factor | 0 | 9 |
| `Pow`, 2^k to whole halves | 0 | 20 |
| `Pow`, whole numbers to 2 or 0.5 | 0 | 16 |
| `Pow`, any to 0 | 0 | 15 |
| Slerp at t = 0 or 1 | 10 | 24 |

- **A length of zero** is a unit told to stop. Its factor is an exact zero, not a lost value. The exact routine takes about 190 cycles for it, so a step of its own answers it. That step lies in a separate function: the test for it costs a call with any other length nothing. `X87Fast.ZeroLengthsAndHeadingsKeepTheirSigns` and `X87Fast.StructuredOperandsStayWithinBudget` guard it.
- **What still reaches the exact routine** costs too little per call for another step. In the general ranges that is at most 0.02 cycles per call, except about 2 for the `double` `Acos` and `Asin`, which the engine does not call.
- **Not measured:** how often a game passes each of these operands.

### Keeping the margins

- **Decision:** each margin in [`ErrorBound.h`](https://github.com/Draiget/scfa-re/blob/master/src/legacy/math/x87/fast/ErrorBound.h) is at least the sum of the errors above. It is never fitted to the inputs that happen to pass.
- **Measurement:** `scfa_x87_fast_proof` compares every result with the exact routine's. With `--without-margin` it must report differences.
- **Guard:** `X87Fast.KernelsStayWithinTheirMargins` measures the errors of the arctangent and the logarithm on operands of every size: a kernel beyond its margin gives a wrong bit only near a midpoint, which 20 million random operands can miss. `X87Fast.HardCasesKeepTheExactBits` holds inputs that each routine must decline. Most give a wrong result without the margin. The others lie close to a midpoint and still have to be declined. `X87Fast.UndecidedCallsStayWithinBudget` holds the number of calls that decline, so a margin that grows is seen too.
- **To change it:** derive the new bound, run the whole proof, then update the margin, this table and the guards together.

### x86-64 with FMA

An x86-64 engine computes on the x87 unit, whose routines with a transcendental instruction take 24 to 94 ns a call on a Xeon Gold 6144. The fast paths above take 8 to 32 ns there, the `double` arccosine 50, and give the same bits. They need a fused multiply-add, which the build may not assume of every processor. So the x86-64 engine carries the fast paths beside the unit's routines, and takes them where the processor it runs on has the instruction. `sim_FmaMath` turns them off.

| Decision | Why | Refused |
|---|---|---|
| The instruction belongs to the functions of one file, [`X87SoftFma.cpp`](https://github.com/Draiget/scfa-re/blob/master/src/legacy/math/x87/X87SoftFma.cpp): `target("fma")` on them, by `#pragma clang attribute` around the includes of `fast` and around the entry points | No option of the build names a processor, so the settings and their checks stay as they are, and every other function runs on every x86-64 processor | `-mfma` for the file: [`never.cmake`](https://github.com/Draiget/scfa-re/blob/master/cmake/settings/never.cmake) refuses it, and it would also reach the functions of the C++ library that the file shares with others |
| The same marks give those functions internal linkage | The linker keeps one copy of an inline function for the whole program. Without the mark that is the copy with the instruction, in the routines for every processor, or the copy that calls the C library's `fma`, here | a second namespace for the headers of `fast` |
| What a fast path leaves undecided goes to the exact model | The model gives Intel's bits on every processor, as it does without an x87 unit | the unit's routine, which would make a result depend on whether the fast path declined |
| An entry point of [`X87Math.cpp`](https://github.com/Draiget/scfa-re/blob/master/src/legacy/math/X87Math.cpp) compares two bytes, the switch and the processor's answer, and jumps to the fast routine or to the unit's | A predicted branch costs under half a nanosecond: a sine takes 9.1 ns called directly and 9.5 ns through the entry point, and the switch needs no second mechanism | a pointer for each routine, which is an indirect call on each use; the callers compiled twice, which are hundreds of functions |
| A processor without FMA3 or AVX, or a system that does not save the YMM registers, keeps the unit's routines | `cpuid` and `xgetbv` say so once, at the start | - |
| An AMD processor with the instruction takes the fast paths too | It then stores Intel's bits, as an ARM64 processor does, where its own unit rounds some last bits in another way ([Reference: Intel](#reference-intel)). Players on AMD and on Intel processors then compute the same | the unit on AMD, which keeps today's difference between the two |

**The switch and AMD.** On an Intel processor `sim_FmaMath` changes no result. On an AMD processor it chooses between Intel's bits and that processor's own, so it is the one switch that can change a result there, and a game against the 2007 program on another AMD processor is the case for turning it off.

**Which routines.** All that the fast paths have, and `fmod`, whose remainder is one fused operation. Each is faster than what ran before it. That is the x87 unit for all but `fmod`: an x86-64 engine never took a remainder on the unit, it calls the C library's `fmod`, so the first column of the two `fmod` rows is that routine.

| Function of `X87Math.h` | x87 unit | Fast path | Switch off |
|---|---:|---:|---:|
| `sinf` | 39.0 (39.0-40.4) | 9.5 (9.5-9.7) | 38.0 (38.0-39.9) |
| `cosf` | 38.3 (38.3-40.4) | 9.3 (9.3-9.5) | 39.1 (39.1-40.6) |
| `SinCosX87` | 78.9 (78.9-80.5) | 11.0 (11.0-11.2) | 78.1 (78.1-80.4) |
| `tanf` | 47.8 (47.8-49.5) | 11.4 (11.4-11.8) | 46.4 (46.4-48.9) |
| `atan2f` | 47.2 (47.2-49.8) | 15.5 (15.5-16.2) | 45.8 (45.8-48.5) |
| `acosf` | 57.0 (57.0-58.7) | 16.5 (16.5-17.2) | 58.3 (58.3-61.2) |
| `AsinfX87` | 57.4 (57.4-59.6) | 15.8 (15.8-16.2) | 59.1 (59.1-61.0) |
| `acos`, a `double` | 56.9 (56.9-58.3) | 49.5 (49.5-50.8) | 55.0 (55.0-58.3) |
| `Atan2Difference` | 93.5 (93.5-95.2) | 31.8 (31.8-32.2) | 91.3 (91.3-96.5) |
| `Atan2Plus` | 50.1 (50.1-51.1) | 19.6 (19.6-20.2) | 48.5 (48.5-50.3) |
| `pow` | 59.5 (59.5-60.9) | 25.4 (25.4-26.6) | 60.1 (60.1-61.1) |
| `pow` to 2 | 64.9 (64.9-66.7) | 32.0 (32.0-33.2) | 66.4 (66.4-68.3) |
| `IntrinsicExp` | 35.9 (35.9-37.1) | 9.4 (9.4-11.5) | 36.1 (36.1-37.1) |
| `IntrinsicLn` | 23.7 (23.7-24.5) | 8.0 (8.0-8.7) | 23.6 (23.6-24.5) |
| `fmod`, a number up to 1000 by a turn | 34.5 (34.5-49.4) | 7.3 (7.3-13.9) | 36.7 (36.7-44.8) |
| `fmod`, an angle within a turn by a turn | 7.1 (7.1-13.0) | 3.8 (3.8-6.5) | 3.7 (3.7-6.5) |
| `SinTimesCos` | 76.2 (76.2-78.5) | 16.2 (16.2-17.1) | 76.5 (76.5-79.4) |
| `CosTimesCos` | 77.9 (77.9-79.9) | 15.3 (15.3-16.6) | 76.8 (76.8-79.1) |
| `sinf`, each call waiting for the one before | 39.8 (39.8-41.3) | 15.3 (15.3-15.9) | 40.2 (40.2-41.7) |

Nanoseconds a call in a loop of 4,096 calls with operands of usual size, independent of each other but in the last row: the least of six runs, and their range in brackets. The three programs ran in turn on one core of a Xeon Gold 6144 that other work shared. "x87 unit" is the engine before the change, "Switch off" the unit's routine behind the compare.

The operands are spread evenly: angles between -2 pi and 2 pi for the sine, cosine and tangent, numbers between -1 and 1 for the arccosine and arcsine, between -1000 and 1000 for the arctangents' first vector, and for `fmod` a number between -1000 and 1000, or an angle between -pi and pi, divided by 2 pi. The two `fmod` rows were measured later than the others, on a busier machine, with the rule for a dividend below its divisor in the engine (below, "The same rules in front of the unit"): the rule answers the second row in both positions of `sim_FmaMath`, and 0.6 % of the first row's operands. A first measurement of `fmod` without that rule, with the first row's operands, gave 44.1 (44.1-45.3), 9.8 (9.8-10.6) and 45.0 (45.0-47.4).

**What a game sends most.** Three routines get operands in a game that no kernel decides, because the result is a zero or a vector has no direction. In one game (replay 26943656) `Atan2Plus` got a zero `y` with an `x` ahead and no offset in 95 of 100 calls, `Atan2Difference` a second vector of two zeros in 27, and `ScaledLnQuotient` equal operands in 51. The exact model answered them, in more time than the unit takes. The entry points of [`X87SoftFma.cpp`](https://github.com/Draiget/scfa-re/blob/master/src/legacy/math/x87/X87SoftFma.cpp) now decide them first, by the instructions' own rules: `fpatan` gives a zero `y` back for every `x` that is not negative, a zero too, and `fyl2x` gives +0 for 1.

| Operands | x87 unit | Fast path without the rule | With it |
|---|---:|---:|---:|
| `Atan2Plus`, zero `y` ahead, no offset | 35.8 (35.8-40.5) | 27.5 (27.5-42.9) | 4.3 (4.3-6.1) |
| `Atan2Plus`, 95 of 100 such | 36.0 (36.0-38.9) | 26.6 (26.6-42.6) | 4.3 (4.3-7.3) |
| `Atan2Plus`, usual operands | 45.2 (45.2-50.6) | 13.9 (13.9-19.7) | 13.7 (13.7-22.5) |
| `Atan2Difference`, second vector zero | 78.9 (78.9-83.6) | 287.1 (287.1-394.0) | 12.6 (12.6-19.5) |
| `Atan2Difference`, 27 of 100 such | 84.6 (84.6-92.4) | 97.8 (97.8-119.6) | 24.1 (24.1-31.3) |
| `Atan2Difference`, usual operands | 87.2 (87.2-92.7) | 24.2 (24.2-30.8) | 25.5 (25.5-35.3) |
| `ScaledLnQuotient`, equal operands | 37.2 (37.2-40.8) | 46.7 (46.7-69.5) | 3.8 (3.8-6.4) |
| `ScaledLnQuotient`, 51 of 100 such | 31.5 (31.5-34.7) | 39.0 (39.0-55.0) | 12.7 (12.7-15.3) |
| `ScaledLnQuotient`, usual operands | 25.7 (25.7-27.7) | 10.6 (10.6-13.9) | 11.9 (11.9-17.3) |

Nanoseconds a call, measured as the table above; the machine was busier, so the ranges are wider. With the rules, 6,326 of the 37.9 million calls that the routines of `X87Fma.h` got in that game reached the exact model: 4,776 calls of `Atan2Difference` with a NaN operand, 894 others of it, 246 of `Atan2f`, 217 of `Atan2Plus`, 175 of `Acosf` and 18 of the rest. A NaN keeps the model: the unit's rules for it are not worth a copy for one call in a hundred.

**The same rules in front of the unit.** The rules are the instructions' own, so they hold for the unit and for its software as well. [`X87Math.cpp`](https://github.com/Draiget/scfa-re/blob/master/src/legacy/math/X87Math.cpp) asks them before it runs the unit's routine (the 32-bit engine, an x86-64 processor without FMA3, `sim_FmaMath` 0), and [`X87MathSoft.h`](https://github.com/Draiget/scfa-re/blob/master/src/legacy/math/X87MathSoft.h) before it calls the software's (ARM64). `fmod` has a rule too: a dividend smaller than its divisor is the remainder, which is the case of an angle that is within a turn already. `sim_KnownMathAnswers` turns the four off.

| Operands, on the x87 unit | Before | Switch off | On |
|---|---:|---:|---:|
| `Atan2Plus`, zero `y` ahead, no offset | 35.2 (35.2-37.7) | 36.1 (36.1-40.4) | 4.1 (4.1-5.2) |
| `Atan2Plus`, 95 of 100 such | 35.0 (35.0-39.9) | 32.2 (32.2-38.3) | 5.5 (5.5-7.7) |
| `Atan2Plus`, usual operands | 45.2 (45.2-48.7) | 44.9 (44.9-48.8) | 44.6 (44.6-52.5) |
| `Atan2Difference`, second vector zero | 74.6 (74.6-80.7) | 72.2 (72.2-81.5) | 44.6 (44.6-50.3) |
| `Atan2Difference`, 27 of 100 such | 82.1 (82.1-89.8) | 79.8 (79.8-88.2) | 74.1 (74.1-82.0) |
| `Atan2Difference`, usual operands | 83.1 (83.1-90.0) | 81.8 (81.8-90.3) | 81.0 (81.0-90.6) |
| `ScaledLnQuotient`, equal operands | 33.4 (33.4-38.4) | 33.5 (33.5-39.7) | 3.8 (3.8-5.9) |
| `ScaledLnQuotient`, 51 of 100 such | 30.3 (30.3-33.9) | 30.5 (30.5-32.6) | 17.1 (17.1-21.1) |
| `ScaledLnQuotient`, usual operands | 25.1 (25.1-28.3) | 25.2 (25.2-27.9) | 26.8 (26.8-30.2) |
| `fmod`, an angle within a turn by a turn | 7.1 (7.1-13.0) | 8.4 (8.4-13.9) | 3.7 (3.7-6.5) |
| `fmod`, a number up to 1000 by a turn | 34.5 (34.5-49.4) | 38.4 (38.4-46.4) | 36.7 (36.7-44.8) |

Nanoseconds a call with `sim_FmaMath` 0 on a Xeon Gold 6144, measured as the tables above; other work had every core of the machine, so the ranges are wide. "Before" is the engine without the rules. `Atan2Difference` without a second direction still computes the first angle on the unit. With usual operands the rules cost their compares, which only `ScaledLnQuotient` shows: 1.6 ns, where the operands of a game save 13. On x86-64 the remainder never was the unit's: without a fast path it is the C library's `fmod`.

**Four box axes at once.** The collision of two boxes projects both on 15 axes. `BoxRadiiOnAxes` takes four of them in SSE arithmetic, which every x86-64 processor has, where the unit's routine takes one a call and loads the control word twice: 13.2 ns an axis (13.2-13.7 in six runs) against 5.0 (5.0-5.9), measured as the table above. The fifteenth axis is projected twice to fill the last four. `sim_SseBoxRadius` turns it off, and each of the four then takes the unit's routine: 10.9 ns an axis (10.9-12.6).

**Windows.** The Windows x64 engine is one set of objects, so [`src/CMakeLists.txt`](https://github.com/Draiget/scfa-re/blob/master/src/CMakeLists.txt) adds the software's five files to it. They are compiled with the engine's options (`/fp:precise` without contraction, ThinLTO, the recorded profile) and not with the software's own rows of `cmake/settings`, which stay for the systems that compute on the software alone. The exact model's 128-bit division and conversion come from the compiler's runtime, `clang_rt.builtins-x86_64.lib`, which the Windows linker is not given by itself. Link-time optimization does not move a function with `target("fma")` into a caller without it: in the linked `headless_x64.exe` each of the 500 fused instructions lies in a routine of `fa::x87::fma`, in `RetryAtan2Difference`, which only they call, or in the C runtime's own FMA3 routines.

The Windows programs ran on two processors. On a Core i9-10980XE, which has FMA3, `scfa_x87_fma_tests` passes and so does `scfa_sim_math_tests`, whose `FmaMathMatchesAnIntelX87Unit` compares the fast paths with that processor's own unit and whose golden file has no differing case of 25,233. On a Xeon E5-2690 v2, which has none, the tests of the fast paths skip, `scfa_x87_fma_check` refuses to run, and the engine computes on the unit as before.

| Function of `X87Math.h`, Windows | Switch off | Fast path |
|---|---:|---:|
| `sinf` | 32.7 (32.7-36.2) | 5.4 (5.4-8.6) |
| `cosf` | 32.6 (32.6-38.0) | 5.4 (5.4-8.4) |
| `SinCosX87` | 67.3 (67.3-77.0) | 8.2 (8.2-12.5) |
| `tanf` | 41.2 (41.2-43.8) | 6.3 (6.3-10.8) |
| `atan2f` | 41.2 (41.2-44.1) | 8.3 (8.3-8.4) |
| `acosf` | 51.3 (51.3-54.3) | 9.1 (9.1-14.7) |
| `acos`, a `double` | 51.1 (51.1-53.8) | 36.4 (36.4-41.4) |
| `Atan2Difference` | 83.3 (83.3-85.2) | 21.7 (21.7-23.4) |
| `Atan2Plus` | 43.8 (43.8-44.0) | 13.4 (13.4-20.6) |
| `pow` | 49.7 (49.7-59.3) | 19.7 (19.7-28.8) |
| `IntrinsicExp` | 28.7 (28.7-30.4) | 5.7 (5.7-8.4) |
| `IntrinsicLn` | 19.7 (19.7-21.3) | 4.4 (4.4-6.6) |
| `fmod` | 6.9 (6.9-9.5) | 5.0 (5.0-7.7) |
| `SinTimesCos` | 66.3 (66.3-69.0) | 9.2 (9.2-14.9) |
| `sinf`, each call waiting for the one before | 36.0 (36.0-37.1) | 14.5 (14.5-14.8) |
| a box axis, four at once | 6.0 (6.0-10.5) | 3.6 (3.6-6.5) |

Nanoseconds a call with operands of usual size, on one core of a Core i9-10980XE in the engine's own release build: the least of six runs with the switches off and on in turn, and their range. "Switch off" is the unit's routine behind the compare. One box axis in its own call of the unit, as before, takes 6.6 ns there. `fmod` divides a number between -1000 and 1000 by 2 pi here; its "Switch off" is the Windows C library's `fmod`, and the row was measured before the rule for a dividend below its divisor, which 0.6 % of these operands meet. An angle within a turn was not measured on Windows.

**Checks.**

| Check | What it compares | Result |
|---|---|---|
| `scfa_x87_fma_check --stored tests/x87_reference/digests.txt` | The routines of `X87Fma.h` on every case of the 27 sets that hold them, with Intel's stored digests | 56,716,508,982 cases, no block differs |
| `scfa_x87_fma_check --unit` | The same cases with the x87 unit of the machine, which must be Intel's | by hand: on a Xeon Gold 6144 no block of the 56,716,508,982 cases differs |
| `scfa_x87_fma_check --own` | `SinCosf` with `Sinf` and `Cosf`, `Acosf` and `Asinf` with the `double` routines rounded, on every float; `SmallRemainder` with the C library's `fmod` on 201,326,592 pairs | no difference |
| [`scfa_x87_fma_tests`](https://github.com/Draiget/scfa-re/blob/master/tests/x87_soft/X87FmaTests.cpp) | [`hard-cases.txt`](https://github.com/Draiget/scfa-re/blob/master/tests/x87_reference/hard-cases.txt) with Intel's bits, 20,000 cases of each set with the model, the pairs above on a sample, and 6.1 million operands of the three routines above with the model: zeros, vectors without a direction and equal operands in every place | passes; with the simulation's other tests, on a processor with FMA |
| `SimKernels.FmaMathMatchesAnIntelX87Unit` | 32 functions of `X87Math.h` with the switch on and off, on every 4,099th float; `Atan2Plus`, `Atan2Difference` and `ScaledLnQuotient` on every combination of 26 values with zeros, infinities and NaNs | passes; with the simulation's other tests, on an Intel processor with FMA |
| `KnownMathAnswers.AreTheUnits` | `Atan2Plus`, `Atan2Difference`, `ScaledLnQuotient` and `fmod` with `sim_KnownMathAnswers` on and off: every combination of 32 values with zeros, denormals, infinities and NaNs, 200,000 random rounds, and each float of a sample in the 19 places that a rule reads | passes; with the simulation's other tests, on the unit and on the software. By hand on all 2^32 floats in each place (`SCFA_KNOWN_PART`, eight parts): no difference on the unit of a Xeon Gold 6144 as an x86-64 program, nor on that of a Xeon E5-2690 v2 as the 32-bit `scfa_x87_block_tests` |
| `KnownMathAnswers.ARemainderInRangeIsTheLibrarys` | `fmod` of a dividend smaller than its divisor with the dividend and with the C library's `fmod`, on two million pairs, in both positions of `sim_FmaMath` | passes; with the simulation's other tests |
| `SimKernels.SseBoxRadiusMatchesX87` | The four radii with the unit's on a million boxes: of usual size, at the ends of the float range, with zeros, infinities and NaNs | passes; with the simulation's other tests |
| `x87_layers` | No other file of `legacy/math` names a processor's feature, every header of `fast` is included inside the marks, and `X87Math.cpp` asks the processor before each call | passes; with those tests, and when the engine is built |

## Speed of the exact model

The exact model decides what a fast path cannot, so its time matters for those calls and for processors without a fused multiply-add.

| Routine | Cycles per call |
|---|---:|
| `Sinf`, `Cosf` | 325 |
| `Tanf` | 492 |
| `Atan2f` | 352 |
| `Acos` | 530 |
| `IntrinsicLn` | 344 |
| `IntrinsicExp` | 428 |
| `Pow` | 734 |

Measured on an Apple M4 with `scfa_x87_stage_bench`, whose rows named `model` call the exact routines: the least of five runs, each call waiting for the one before.

- **Division:** [`WideInt.h`](https://github.com/Draiget/scfa-re/blob/master/src/legacy/math/x87/common/WideInt.h) multiplies by one reciprocal, after [Möller and Granlund](https://doi.org/10.1109/TC.2010.143). A quotient takes 17 ns. The compiler's 128-bit `/` is a library call on these processors and is needed twice for one: 196 ns. **shape** ([Compiler settings](#compiler-settings)) fails when the logarithm calls it.
- **Rounding:** a product's top bit has two possible places, and a sum loses no bits while the exponents are within 60, so neither needs the general case.
- **Exactness:** each step gives the same register as the general case. The division's test checks quotient * divisor + remainder, which only the right result satisfies.

## Compiler settings

The settings below exist for speed. None changes a stored bit, and none needs an instruction that a supported processor lacks. Those with the effect "none" stay on for compilers, processors and callers not measured here.

The rows `FOR x87` in [`cmake/settings`](https://github.com/Draiget/scfa-re/blob/master/cmake/settings/fast.cmake) are the only place of the options that these files have for themselves. [`cmake/ScfaX87Codegen.cmake`](https://github.com/Draiget/scfa-re/blob/master/cmake/ScfaX87Codegen.cmake) gives them to the entry files, as properties. They follow the options of the target and the directory, so they win over them, and every target that compiles them gets the same ones.

**Nothing to pass.** The build sets these options itself, in every configuration and with every preset. It stops when one is missing or cancelled, also by `CMAKE_CXX_FLAGS` of your own.

| Build | x87 math |
|---|---|
| macOS and Android on ARM64 | The software, with its fast paths |
| Windows, Linux and Android on x86 | The processor's x87 unit |
| Windows, Linux and Android on x86-64 | The x87 unit, and the software's fast paths on a processor with a fused multiply-add: [x86-64 with FMA](#x86-64-with-fma) |
| Linux and Android on x86-64 with `SCFA_SOFT_X87=ON` ([`ScfaX87.cmake`](https://github.com/Draiget/scfa-re/blob/master/cmake/ScfaX87.cmake)) | The software without its fast paths, because baseline x86-64 has no fused multiply-add. For comparisons, not for play |

The Windows build never computes on the software alone, so it refuses `SCFA_SOFT_X87`. On x86-64 it compiles the software's files into the engine, beside the unit's routines, for the fast paths. Options that change floating-point results stop the configuration of every other build: [`ScfaCodegen.cmake`](https://github.com/Draiget/scfa-re/blob/master/cmake/ScfaCodegen.cmake).

Measured on an Apple M4 with the best of repeated, interleaved runs, on the fast paths of [`43069fd`](https://github.com/Draiget/scfa-re/commit/43069fdbb9536a6ea7d38a00575184da957fb011). The kernels that replaced those take about half the time, so the share a setting saves can differ now. "None" means that the machine code is the same or the time differs by less than the noise of about 2 %.

| Setting | Purpose | Measured effect | Guard |
|---|---|---|---|
| Constants loaded from aligned tables (`Loaded()`, `Constants`) | A compiler tuned for a processor that fuses `mov` and `movk` [builds each constant from up to five instructions](https://github.com/llvm/llvm-project/issues/229238) instead of one load | `IntrinsicExp` 3.07 to 2.79 ns, `IntrinsicLn` 2.21 to 1.94, `IntrinsicLnQuotient` 3.19 to 2.71, `SinTimesCos` 4.90 to 4.40, `SlerpSphericalBlend` 14.9 to 14.0 | shape |
| Entries and rows of the tables as large as a power of two, tables aligned to 128 | A lookup touches one cache line | none | `static_assert` beside each kernel's constants |
| Forwards in `X87MathSoft.h` | The engine calls the routine itself, not through two functions | With the tables, through the engine's names: `sinf` 2.95 to 2.58 ns, `IntrinsicLn` 2.58 to 1.87, `IntrinsicExp` 3.75 to 2.70 | layers |
| `Tanf`, `Pow`, `SinOfProductTimes`, `SinCosf` and `Atan2Difference` end in a jump to a cold function with their own operands (`X87SoftTrig.cpp` and the other entry files) | The common path keeps nothing across a call and stores no register. The rare path, at most 24 of a million random calls, computes again | Cycles per call: `Tanf` 14.1 to 12.5, `Pow` 19.2 to 18.5, `SinOfProductTimes` 14.1 to 13.2, `SinCosf` and `Atan2Difference` the same with 6 and 9 instructions fewer | shape |
| `ScaleVectorToLength`, `ScaleVectorMaxLength` and `ScaleVectorToLengthOf` leave a length of zero to such a function | The test for it costs a call of any other length nothing | Cycles per call: 10.1 to 8.8, 10.5 to 9.4 and 11.1 to 10.8. A length of zero takes 11 instead of 186 in the exact routine | shape |
| `RoundToInt` in `X87Soft.h` | Its body is shorter than a call | 1.33 to 0.62 ns, with the forward | layers |
| `noexcept` on the C names of `X87Routines.h` | A `noexcept` caller needs no landing pad and no stack frame | not measured alone; applies to the x87 unit's routines too | `static_assert` in `X87Math.cpp` |
| `hot` on the routines, `cold` on the exact fallbacks | The fast paths lie together, the exact model elsewhere | none | shape, layers |
| `-O3` | The compiler's highest level that keeps IEEE arithmetic | none | commands |
| `-mllvm -inline-threshold=5000` | The exact model in few functions, in the cold section | Against the compiler's own limit, the exact routines that use a transcendental instruction take 4 to 11 % fewer cycles: `IntrinsicLn` 363 to 344, `IntrinsicExp` 479 to 428, `Pow` 788 to 734. A limit of 2500 gains less, one of 10000 no more. The fast paths: none | commands |
| `-gline-tables-only` (release) | A profiler tells the kernels inlined into a routine apart | none: the code is the same byte for byte, also with ThinLTO and for Windows. Shipped programs stay as they are: the Android package is stripped, the Linux one has the x87 unit's routines | commands |
| `-fno-math-errno` | No call beside a square root's instruction | none: the kernels use builtins without `errno` | commands |
| `-falign-functions=64`, `-falign-loops=32` | Code starts on a fetch boundary | none | commands |
| `-funroll-loops` | For the exact model's loops | none | commands |
| `-fvisibility=hidden`, `-fno-semantic-interposition` (ELF) | Calls between the files are direct, and those inside one can be inlined | none | commands |
| `-fno-plt` (ELF, x86-64) | The compiler runtime is called without a jump in between | not measured | commands |
| `-fno-stack-protector`, `-ftrivial-auto-var-init=uninitialized` | No canary and no fill of locals, which a distribution or the NDK may turn on | none | commands |
| `-mno-outline` (ARM64) | No shared instruction sequence becomes a call | The fast paths: none. Without it Apple's clang moves parts of five rare cases, `TanfRare` among them, into ten shared functions | commands |

Settings that keep the bits, not the speed:

| Setting | Purpose | Guard |
|---|---|---|
| `-ffp-contract=off` last, and `#pragma clang fp contract(off)` in each header with arithmetic | No fused multiply-add the kernels did not write. The option also covers every engine file, as `X87MathSoft.h` puts a sum of squares into its callers and the pragma does not stop `-ffp-contract=fast`. The same check refuses every option there that may change a result, such as `-funsafe-math-optimizations` | commands, layers |
| `fa::AddStored` and `fa::SubtractStored` ([`X87Float.h`](https://github.com/Draiget/scfa-re/blob/master/src/legacy/math/X87Float.h)) for a sum that is stored at once | One float operation gives a finite sum the x87's bits, but ARM64 makes `inf - inf` 0x7FC00000 and the x87 0xFFC00000. A result that is not finite is formed as the register forms it | `X87Fast.StoredSumsKeepTheRegistersBits` |
| `fa::MultiplyStored`, `fa::MultiplyAddStored` and `fa::DotStored` ([`X87Float.h`](https://github.com/Draiget/scfa-re/blob/master/src/legacy/math/X87Float.h)) for products that are stored at once | `float` arithmetic gives the register's bits while each product is above 2^-126 or has a zero operand and the stored sum is finite. Any other case is evaluated on `fa::X87Float` | `StoredSteps.TheEdgesHaveTheRegistersBits` and `StoredSteps.AreTheRegisters` against `fa::X87Float` on x86-64, 32-bit Windows and ARM64, `X87Rounding.StoredProductsAndSumsRoundEachStepOnce` against exact arithmetic |
| No fast-math option | The kernels split numbers into exact sums, which such an option cancels | `#error` in `HostFp.h`, commands |
| No kernel reads the processor's floating-point flags | The compiler may fold the operation that sets a flag: with its body visible, a `VectorLengthZYX` that read the flags gave infinity for {2^65, 0, 0} | layers, `x87_visible`, `x87_thinlto` |
| A fused multiply-add on every ARM64 build | Without its macro the results stay right and every call takes the exact model | `static_assert` in `HostFp.h`, `X87Fast.UndecidedCallsStayWithinBudget` |
| A product that a minus follows goes through `platform::Product` ([`NanSign.h`](https://github.com/Draiget/scfa-re/blob/master/src/platform/NanSign.h)) | On ARM64 the compiler would else make one `fnmul` of both. With a recorded profile it copies `Atan2f` and `Acosf` into their callers, and there [the check for a NaN's sign](https://github.com/Draiget/scfa-re/blob/master/cmake/ScfaCheckNanSign.cmake) cannot tell it from a wrong minus. The bits and the count of instructions stay | that check, with every optimized ARM64 build of `headless`, the server and the game client |

The guards run with the other tests. **commands** and **layers** also run before the simulation is compiled, so with every program that contains it. **shape** also runs with every optimized ARM64 build of `headless` and of the game client.

- **commands**: `x87_compile_commands` ([`ScfaCheckX87Commands.cmake`](https://github.com/Draiget/scfa-re/blob/master/cmake/ScfaCheckX87Commands.cmake)) reads the final command of every target that compiles the kernels. A missing option fails, and so does a later one that cancels it, any other option in the command of a file the simulation links, a processor option for these files alone, and an option set in a file whose change does not start [the workflow](#the-workflow).
- **layers**: `x87_includes` ([`X87Includes.h`](https://github.com/Draiget/scfa-re/blob/master/cmake/gates/X87Includes.h)) checks which files include the kernels, and `x87_layers` ([`ScfaCheckX87Layers.cmake`](https://github.com/Draiget/scfa-re/blob/master/cmake/ScfaCheckX87Layers.cmake)) the marks in the sources.
- **shape**: `x87_codegen_shape` ([`ScfaCheckX87Shape.cmake`](https://github.com/Draiget/scfa-re/blob/master/cmake/ScfaCheckX87Shape.cmake), ARM64, optimized builds) reads the machine code. Each routine has a budget of instructions and of constants built from integers, calls nothing but cold functions, and has no stack frame unless it is listed. With a recorded profile an ELF compiler lays a fallback that a game runs often enough beside the hot code, so there its mark in the sources counts: `RedoBoxRadii` runs once in 500 calls of `BoxRadiiOnAxes`, and still 8.5 million times in the six games of the profile. The exact logarithm calls no division of the compiler's runtime. With link-time optimization it compiles the bitcode of each file as the linker does. `x87_codegen_shape_thinlto` does the same with the files of `x87_thinlto`, so a build without link-time optimization checks that code too. A routine with fewer than half of its budget fails too: its common path has moved into the function for rare inputs.
- **bits**: `x87_visible` and `x87_thinlto` compare the routines with the exact model where the compiler sees their bodies and constant operands.

### Left out

| Setting | Reason |
|---|---|
| `-march=native`, `-mfma`, a newer `-march` for Android | The build would stop on a supported processor. For Android the code is also the same. The fast paths for x86-64 get the instruction as an attribute of their functions instead: [x86-64 with FMA](#x86-64-with-fma) |
| `-Xclang -target-feature -Xclang -fuse-literals`, `-mcpu=generic` on macOS | They cure the constants as well, but by a name inside the compiler or another CPU's instruction order. With the tables the first adds nothing |
| Fast-math options, `-ffp-contract=fast` | They change stored bits |
| `-ffp-exception-behavior=strict` for the whole file | Nothing reads the flags |
| The kernels inline in the engine's callers, from a header | They would be compiled with each caller's options. With link-time optimization the linker inlines a routine that is short enough, compiled with its own |
| `-mcpu`, `-mtune` or `-march` for these files alone | Link-time optimization inlines a function only into one with the same processor options. With `-mcpu=apple-m1` here, LLVM's clang, whose own default also tunes for a newer chip, kept `Sinf`, `Cosf`, `Tanf`, `Atan2f`, `IntrinsicExp` and `IntrinsicLn` as calls: 13 to 18 instructions more per call |
| Marks from a profile | A profile without link-time optimization changes no transcendental routine's time: the exact paths are already out of the way |
| `preserve_most` on the exact routines | The fast paths jump to them last, with nothing left to preserve |
| `-falign-jumps` | Clang ignores it |
| `-fomit-frame-pointer` | The fast paths have no frame. The exact ones would vanish from crash reports |
| `-fno-plt` on ARM64 | Calls of the compiler runtime would load an address first |
| `-mcmodel=tiny` | The program is larger than the megabyte it allows |

## Measured agreement

Results of an Intel Core i7-8700B against the software:

| Inputs | Compared | Count | Different |
|---|---|---:|---:|
| `fpatan`, `t < 3/64` ([first run](https://github.com/SergiusDu/scfa-re/actions/runs/49205910810), [second run](https://github.com/SergiusDu/scfa-re/actions/runs/49352433855)) | 64-bit register | 747,620 | 0 |
| `fpatan`, `t >= 3/64` ([first run](https://github.com/SergiusDu/scfa-re/actions/runs/49205910810), [second run](https://github.com/SergiusDu/scfa-re/actions/runs/49352433855)) | 64-bit register | 194,118 | 0 |
| `fpatan`, results close to a rounding edge ([run](https://github.com/SergiusDu/scfa-re/actions/runs/50907316973)) | 64-bit register | 256,000 | 0 |
| `fpatan`, operands on which the last candidate procedures disagree ([run](https://github.com/SergiusDu/scfa-re/actions/runs/50910440622)) | 64-bit register | 59 | 0 |
| `asin` ([run](https://github.com/SergiusDu/scfa-re/actions/runs/49352433855)) | stored `double` | 594,594 | 0 |
| The 58 sets of [Checks](#checks) ([first run](https://github.com/SergiusDu/scfa-re/actions/runs/50927101886), [second run](https://github.com/SergiusDu/scfa-re/actions/runs/50934490022), [third run](https://github.com/SergiusDu/scfa-re/actions/runs/50953102835)) | registers and stored results | the tables there | 0 |
| [`hard-cases.txt`](https://github.com/Draiget/scfa-re/blob/master/tests/x87_reference/hard-cases.txt) ([run](https://github.com/SergiusDu/scfa-re/actions/runs/50994456826)) | registers and stored results | 13,934 | 0 |

The rounding-edge results were used to find the procedure. The 59 operands were chosen afterwards, from 655,618,000 random ones, to tell the remaining candidates apart.

The other instructions against [softfpu's recordings of Intel hardware](https://github.com/robertothais/softfpu/blob/ad4975304554a005e373601792739bed129bb78a/tests/transcendental.rs), whole registers, finite operands, rounding to nearest. "Correctly rounded" is a function evaluated to about 106 bits and rounded once:

| Instruction | Compared | Different | Different if correctly rounded |
|---|---:|---:|---:|
| `fsin` | 2,582 | 0 | 91 |
| `fcos` | 2,651 | 0 | 127 |
| `fptan` | 2,057 | 0 | 133 |
| `f2xm1` | 2,084 | 0 | 113 |
| `fyl2x` | 1,664 | 0 | 122 |

## Checks

The checks compare the software with stored results of an Intel processor, so they need no x87 unit and never use the one of the machine they run on.

| Check | What it compares | Runs |
|---|---|---|
| [`scfa_x87_soft_tests`](https://github.com/Draiget/scfa-re/blob/master/tests/x87_soft/X87SoftTests.cpp) | [`hard-cases.txt`](https://github.com/Draiget/scfa-re/blob/master/tests/x87_reference/hard-cases.txt): inputs closest to a rounding boundary and sums that cancel down to the last bit of `fpatan`'s register, with Intel's bits; special values; the routines without a transcendental instruction against the exact ones | with the simulation's other tests |
| `scfa_x87_soft_digest --check tests/x87_reference/digests.txt` | Every set below with Intel's digests, one per block of inputs. It names each block that differs | [`x87-reference.yml`](https://github.com/Draiget/scfa-re/blob/master/.github/workflows/x87-reference.yml), or by hand |
| [`scfa_x87_workflow_tests`](https://github.com/Draiget/scfa-re/blob/master/tests/x87_soft/X87WorkflowTests.cpp) | The workflow with what it must do: [The workflow](#the-workflow) | at the start of that workflow, and with the build's other tests |
| [`scfa_x87_fast_tests`](https://github.com/Draiget/scfa-re/blob/master/tests/x87_soft/X87FastTests.cpp) | The fast paths against the exact routines, each helper against exact integer arithmetic, and the entry points in `X87Math.cpp` | with the simulation's other tests |
| `x87_visible`, `x87_thinlto` | The fast paths against the exact routines where the compiler sees bodies and constants together | with the simulation's other tests |
| `x87_compile_commands`, `x87_layers`, `x87_includes`, `x87_codegen_shape`, `x87_codegen_shape_thinlto` | How the software is compiled: [Compiler settings](#compiler-settings) | with those tests, and when the engine is built |
| `scfa_x87_soft_calls_gate` | The software routines' object calls no math library | at each build of the engine in which that object changed |
| `scfa_sim_libm_gate` ([`MathCalls.h`](https://github.com/Draiget/scfa-re/blob/master/cmake/gates/MathCalls.h)) | The simulation's object files call no `sin`, `cos`, `pow` and the like of the system, neither in a function, in code that runs at start-up, nor by an address in data. Reviewed calls stand in [`libm_allowlist.txt`](../../tests/linux/libm_allowlist.txt), one list for every system: the names of Windows are translated. It first has to refuse the calls of [`LibmGatePlanted.cpp`](../../tests/linux/LibmGatePlanted.cpp), so a check that sees nothing stops the build too | before each program with the simulation is linked, but in a debug build, one that records a profile and, for `headless` on Windows, one that hashes calls |
| `scfa_x87_fast_proof` | Fast paths against exact routines: all 2^32 floats for one-argument routines; for the rest random operands and operands close to a rounding midpoint | by hand, after a change of a fast path or a margin |
| `scfa_x87_helper_sweep` | The helpers of `scfa_x87_fast_tests` over their whole domain | by hand, after a change of one |
| [`scfa_x87_fma_tests`](https://github.com/Draiget/scfa-re/blob/master/tests/x87_soft/X87FmaTests.cpp) | The fast paths for x86-64 with Intel's bits of `hard-cases.txt`, and with the model on a sample of every set | with the simulation's other tests, on an x86-64 processor with FMA |
| `scfa_x87_fma_check` | Those fast paths with Intel's digests (`--stored`), with the x87 unit of an Intel processor (`--unit`), and with each other (`--own`): [x86-64 with FMA](#x86-64-with-fma) | by hand, after a change of a fast path, a margin or `X87SoftFma.cpp` |
| `scfa_math_dump --check tests/math_dump/golden.txt` | Block hashes of the simulation's math against retail's | with `ctest`, where it is built; a shorter check with each build of `scfa_math_dump` |

### How the gates run

A gate is a check that stops the build. It runs when something that it reads has changed, and looks at what has changed alone. It must never let a build pass because of an answer that belongs to other files, another list or other tools.

```mermaid
flowchart LR
  O[objects] --> G
  L[reviewed calls] --> G
  T[compiler, nm, objdump] --> G
  F[(facts: what each object calls)] <--> G[scfa_gates]
  G --> S[stamp]
  S --> P[the program is linked]
```

| Part | What it alone answers for |
|---|---|
| [`ScfaGates.cmake`](../../cmake/ScfaGates.cmake), `scfa_gate()` | When a gate runs: its inputs, its command, its stamp |
| [`MathCalls.cpp`](../../cmake/gates/MathCalls.cpp) | What an object calls, and what it may |
| [`X87Includes.cpp`](../../cmake/gates/X87Includes.cpp) | Which source includes the software |
| [`Gates.cpp`](../../cmake/gates/Gates.cpp) | Files, processes and threads. On Android's builds it is compiled for the machine that builds |

| Case | What happens | Shown by |
|---|---|---|
| Nothing changed | No gate starts | the build itself: Ninja has no work |
| One object changed, or is new | That one is looked at | `MathGate.LooksAtTheChangedObjectAloneAndRefusesItsCall` |
| An object has other bytes, but the size of the old one | It is looked at: the digest of its bytes says what it is | `MathGate.SeesOtherBytesOfTheSameSize` |
| An object is replaced by hand and keeps the time of the old one | Not seen: Ninja starts a gate, as every step, by the times of its files. A compile, also one out of the cache, starts it | known hole |
| An object changes while a tool reads it | The build stops, and nothing is kept | `MathGate.StopsWhenAnObjectChangesWhileItIsRead` |
| The list of objects is cut | The build stops: its last line is missing | `MathGate.TheListOfObjectsIsWholeOrNothing` |
| An object is renamed or deleted | The first needs no look, the second is forgotten | `MathGate.ANewARenamedAndADeletedObject` |
| The list of reviewed calls changes | It is compared with the facts of every object | `MathGate.AChangedListIsComparedWithEveryObjectAndReadsNone` |
| The program, a tool or the target changes | Every object is looked at again | `MathGate.AnotherProgramToolOrTargetLooksAtEverythingAgain` |
| A gate refuses | It refuses at each build until the cause is gone: its stamp is deleted before it looks | `MathGate.RefusesAgainWhatNobodyCured` |
| A build ends half way, or two write at once | A file of facts is replaced whole or not at all. Its last line has the digest of the rest, and facts that do not fit it count for nothing | `MathGate.ACheckThatEndedHalfWayLeavesNothingThatCounts`, `FactsThatSomethingElseChangedCountForNothing` |
| A gate no longer sees what is planted | The build stops, and nothing is kept | `MathGate.StopsWhenItNoLongerSeesWhatIsPlanted` |

| Decision | Why | Refused |
|---|---|---|
| One step for all objects, with facts for each | To start a tool takes longer than to read an object: 856 objects take one `llvm-nm` 0.07 s, and 856 steps 0.92 s, on an Apple M4 | a Ninja step for each object |
| Facts are kept, not verdicts | The verdict is made anew of all facts each time, so a list or a refusal needs no second look | a mark "passed" for each object |
| A digest names an object | Ninja also starts a gate because a compile ran, whatever time its object has. A look that finds nothing new, digests included, takes 0.05 s | size and time |
| Every source is read for the includes | All of them take less time than to keep what each one says | facts for each source |

### Steps of `fpatan`

`X87Soft.ArctangentsAreIntels`, one of the `scfa_x87_soft_tests`, holds registers Intel leaves, and one computed case at the end for the last rounding. The recorded ones were chosen by changing one value or step of the procedure at a time and comparing with 1,183,660 recordings: the first three rows of [Measured agreement](#measured-agreement) without 14,078 samples of the first run. Every change tried that any of those recordings shows, these cases show too.

| Changed alone | Smallest power of two shown, in units of the last place, magnitude up / down |
|---|---|
| table entry from 2 on, pi, pi/2, remainder, `w`, outer sum of `even`, outer sum of `odd` for `k = 0`, every step of the tail and the angle | 1 / 1 |
| `c3` in both rows, `c5` for `k = 0` | 1 / 1 |
| `k = 0`: `c7`, `c9`, `c11`, `c13` | 2^11 / 2^9, 2^19 / 2^16, 2^31 / 2^29, 2^37 / 2^34 |
| `k > 0`: `c5`, `c7`, `c9` | 2^8 / 2^10, 2^23 / 2^24, 2^34 / 2^37 |
| `w2` | 2^11 / 2^9 |
| every other product or sum of `even` and `odd` | a product like the coefficient in it, a sum like the coefficient added, within a factor of 2 |

The coefficients and steps were changed by every power of two up to 2^61, and each from the listed one on shows. Only powers of two were tried throughout; a few sizes between them pass, because later roundings can lead back to Intel's register. Also shown: halves up, another limit of the table or the series, no cut of a factor in `w`, the other row's coefficients, one chain in place of the two halves, and another order of the tail's or the angle's operations. **Not shown** by any recording: the powers of two below the listed ones, and rounding to nearest in place of truncation inside `w2`, `even` and `odd`, the outer sum of `even` excepted.

### Every input

| Set | Inputs | Count of each |
|---|---|---:|
| `sinf`, `cosf`, `tanf`, `round_to_int`, `exp`, `ln`, `log10`, `asin`, `acos` | every `float`, the stored result | 4,294,967,296 |
| `ln_quotient_by_10` | `ln_quotient(x, 10)` for every `float` x, the stored result. 10 is the only base the simulation passes | 4,294,967,296 |
| `pow_of_10` | `pow(10, y)` for every `float` y, the stored result. The x87 routine takes doubles. Lua's `math.pow` calls it, and [`SimDriver.cpp`](https://github.com/Draiget/scfa-re/blob/master/src/moho/sim/SimDriver.cpp) for the length of a beat on the clock | 4,294,967,296 |
| `pow_squared`, `pow_square_root` | `pow(x, 2)` and `pow(x, 0.5)` for every `float` x, the stored result. Lua scripts may pass `pow` any arguments | 4,294,967,296 |
| `atan2f_over_1` | `atan2f(y, 1)` for every `float` y, the stored result: `atanf` | 4,294,967,296 |
| `fsin`, `fcos`, `fptan` | every 24-bit operand from 2^-298, the smallest product of two floats, to 2^63, where the instruction stops; the 64-bit register | 6,056,574,976 |
| `fyl2x_ln2`, `fyl2x_lg2` | every 24-bit positive operand from 2^-277 to 2^277, the range of a quotient of two floats; the register | 4,647,288,832 |
| `f2xm1` | every 24-bit operand from 2^-70 to 1; the register. Smaller ones cannot reach a result: `exp` and `pow` add 1 at 24 bits | 1,174,405,120 |
| `fpatan_asin`, `fpatan_acos` | the two registers `asin` and `acos` form from every `float` between -1 and 1 but 0, and from the 24-bit doubles between the denormal ones; the register | 2,499,805,184 |
| `fyl2x_log2` | every positive finite `float` x that is not a power of two, each with two y; the register | 4,278,189,524 |
| `fyl2x_log2_of_powers` | every normal power of two of a register but 1 (32,765), and infinity, each with four y; the register. For the powers they tell the whole number E from a logarithm one unit smaller or larger, except where \|E\| is a power of two: there all three give the same result for every y | 131,064 |
| `atan2f_edges` | every pair of floats, by ratio, whose `fpatan` lies within 32 units of the 64th bit of a value halfway between two floats; the register and the stored `float` | 390,946 |
| `atan2f_subnormal_ties` | every pair of floats, by ratio, whose y/x lies exactly halfway between two denormal floats. The arctangent is less by under one unit of the 64th bit, so the register decides which one is stored; the register and the stored `float` | 76,236,820 |

**`pow` from every `float`.** `fyl2x` gives y times a 67-bit log2(x), rounded once to 64 bits. For each x, `fyl2x_log2` takes one y whose product lies just below a rounding boundary and one just above. If the registers agree at both, Intel's log2(x) lies closer to the software's than one unit of its last bit, however many bits it has. In a test of 4,270,810 of these y, a change of 2^-20 of a unit already showed. With `f2xm1`, that settles `pow(x, y)` for every such x and any y, under two assumptions: the processor's log2(x) has 67 bits, as in the published procedure, and it does not depend on y. Without the first, a smaller difference could still show at some other y. `fyl2x_products` samples both, with 16 random 64-bit y for each of 4,193,213 x. The powers of two, whose logarithm is a whole number, have their own set, `fyl2x_log2_of_powers`.

**Why two sets for `atan2f`.** From 2^-24 up, an arctangent differs enough from y/x to come within a few units of a halfway value: `atan2f_edges` has those pairs. Below, it is y/x less at most a unit or so, and a ratio of two 24-bit numbers that is not itself a halfway value lies far from one. Only the denormal results, which have fewer than 24 bits, have ratios that equal a halfway value.

**Limits of `atan2f_edges`.** The pairs are where one wrong unit is most likely to change a stored `float`. It does not compare the registers of other pairs. The software's own `fptan` and `fpatan` select the pairs, so a change to either can change the digest by changing the inputs.

These also settle routines with several arguments whose only inexact step without one correct result is an instruction above: `sin_times_cos`, `cos_times_cos`, `sin_of_product_times`, `slerp_spherical_blend` and `scaled_ln_quotient`. The routine gives the instruction a `float`, or a product or quotient rounded to 24 bits. All its other steps are additions, multiplications, divisions and square roots, which have one correct result.

### Samples

Each is a fixed sample of 67,108,864 inputs unless stated, the same on every machine. It is not a proof.

- `atan2f`, `atan2_difference`, `atan2_plus`, `pow`, `fpatan`, `fyl2x`: two free operands, too many to enumerate.
- `fpatan_asin_of_doubles`, `fpatan_acos_of_doubles`: the same as registers, every one of the 53 bits random.
- `fyl2x_log2_of_doubles`: the two y above for 33,554,432 random doubles x, as `pow` takes them.
- `fsin_full_width`, `fcos_full_width`, `fptan_full_width`, `f2xm1_full_width`: 64-bit operands. The simulation gives these instructions 24 bits at most, so this checks the procedures, not a result it can meet.
- `fyl2x_log2_near_one`: x from 7/8 to 9/8, where the logarithm is a series without a table. All floats but 1 (3,145,727), then 13,631,488 random 64-bit x over every binade of \|x - 1\|, each with two y.
- `fyl2x_products`: the assumption above, 67,091,408 inputs.
- `asin_of_doubles`, `acos_of_doubles`: arguments that are not a `float`.
- Every other routine with several arguments, as a second check of the steps around the instructions.

### The workflow

`x87-reference.yml` starts when a pull request, or a push to master, changes a file its checks are built from: the software x87, its reference data, the checks, or the compiler and settings. Other changes do not start it, and neither do `scfa_x87_oracle` and `scfa_x87_hard_cases`, whose results are stored. It has no schedule. It builds the checks for ARM64, runs `scfa_x87_workflow_tests`, then divides the blocks of every set among as many machines as `scfa_x87_soft_digest --parts` names: the fewest parts that give no machine more cases than it may take (`kCasesPerMachine` in [`X87Parts.h`](https://github.com/Draiget/scfa-re/blob/master/tools/x87-oracle/X87Parts.h)).

**No comparison without a change.** The build job also builds `scfa_x87_soft_digest` from the base: a pull request's target branch, or master before the push. If the two programs and the two `digests.txt` are equal byte for byte, as after a comment or a rename, no machine compares. If anything fails there, or a person started the workflow, all parts run.

**A change of the workflow itself.** One that takes the workflow's own file out of `paths` does not start it. So [`linux-client.yml`](https://github.com/Draiget/scfa-re/blob/master/.github/workflows/linux-client.yml), which runs all tests, starts on that file too, and `scfa_x87_workflow_tests` holds the entry in both lists.

**Large changes.** GitHub compares `paths` with the first 3,000 changed files only ([documentation](https://docs.github.com/en/actions/reference/workflows-and-actions/workflow-syntax#onpushpull_requestpull_request_targetpathspaths-ignore)). After a larger change, start the workflow by hand on a branch of this repository: `gh workflow run x87-reference.yml --ref <branch>`.

`scfa_x87_workflow_tests` fails when:

| Rule | Broken by |
|---|---|
| The `paths` of both triggers are the files the checks are built from, and no others: the sources and headers as the compiler lists them (`ninja -t deps`), the toolchain files as CMake lists them (`build.ninja`) | a new source, header or toolchain file that is not in the list; the test names it |
| A change starts the workflow, or a person does | another trigger, or a condition that narrows one |
| The matrix takes the parts the program names, and they hold every block of every set once, in at most 12 jobs. The list is empty only when the base has the same program and digests | a list written by hand, a command that names single sets, more cases than 12 machines may take, another base, a failure that gives an empty list, a manual start that skips |
| No job or step can be skipped or fail unseen, except the comparison when the list is empty | `exclude`, `include` or `continue-on-error`, an `if` on a step, another condition on a job, another shell, a new job, a concurrency group that pushes share |
| `digests.txt` has the sets of `X87Cases.cpp`, all of them and no others | a set added without Intel's results |
| The files of `scfa_x87_soft` are compiled once, for the simulation and the checks. Only `x87_thinlto`, a test, compiles them again | another target that compiles one |

In the workflow the rule that the files of `scfa_x87_soft` are compiled once reads the ARM64 build it compares, where the simulation must run the software and not the x87 unit.

**`ScfaPosix.cmake` is not in `paths`.** It changes often, and rarely the x87 math. A flag it adds to the software, even a known one such as `-O3` behind `-O2`, stops every build that compiles it, before the compiler runs: the software has the options of `ScfaCodegen.cmake`, the toolchain and `ScfaX87Codegen.cmake` only, in their order ([Compiler settings](#compiler-settings), **commands**).

**`X87Math.cpp` is not in `paths`.** Without an x87 unit it calls the routines above, and what it adds to them is comparisons, sign changes and operations with one correct result: products, sums, `nearbyint`. Its calls of the C library are not x87 math. `scfa_sim_math_tests` checks samples through this file. Code there that computes an x87 result in another way needs a check of its own.

### Recording Intel's results

`scfa_x87_oracle` runs the hardware routines on an Intel processor and refuses any other: AMD's `fpatan` gives other bits, and Rosetta and QEMU compute the x87 in software. An emulator can take an Intel processor's name, so before it writes a file the tool also runs the bare instructions on the hard cases recorded before, and refuses at the first other bit.

`--rehearse` as the last argument runs it on any processor. Its files are named `rehearsal-...`, so none takes the place of a recording, and their first line makes every check refuse them. Both recorders ask whether their files can be written before they compute for hours, and give only a complete file its name (`scfa_x87_files_tests`).

1. Choose the hard cases, when they should change: `scfa_x87_hard_cases <output> [<cases to add>...]`. With the present file as the cases to add, no case and no recorded result is lost.
2. On Intel, `scfa_x87_oracle fill <hard cases> <folder>`, and `scfa_x87_oracle record <set> <folder>` for each set that `scfa_x87_soft_digest --list` names.
3. Read each `mismatches-<set>.txt`: it lists the inputs for which the software gave other bits.
4. Join the `digests-<set>.txt` files into `tests/x87_reference/digests.txt`, one for each set, and copy `hard-cases.txt` there.

## Not proved

- **Angles from 2^63 up.** `fsin`, `fcos` and `fptan` return them unchanged, so `scfa_x87_hard_cases` does not rank them. The sets of the routines with one argument and the random samples of the others contain them.
- **All inputs.** `fpatan` and `fyl2x` take two 64-bit significands, too many to enumerate. "Every input" above names the operands compared in full. For the others the procedures are supported by the measurements and samples, not by a proof.
- **Other Intel processors.** All 58 sets come from one model, a Core i7-8700B. A Core Ultra 7 265KF gave the same digests for 14 of them, 59,408,121,856 cases, and the same results for 6,783 hard cases of the bare instructions, [measured by M3RT1N99](https://github.com/Draiget/scfa-re/pull/928#issuecomment-8022503747) with a program of his own. The other 44 sets ran on the first model alone. `golden.txt` also passes on the Intel processors named in [`cpu_variants.txt`](https://github.com/Draiget/scfa-re/blob/master/tests/math_dump/cpu_variants.txt).
- **Fast paths with several operands.** `Pow`, `Acos`, `Asin`, the `Atan2` routines and the products have too many operands to enumerate. They rest on the error bounds, checked on random operands and on operands close to a midpoint.
- **The fast paths on other x86-64 processors.** The whole sets of stored cases ran on one, a Xeon Gold 6144; the tests and recorded games also on a Core i9-10980XE. Both are Intel's. The arithmetic is IEEE's, which every processor rounds alike, but no AMD processor has run the engine with them.
- **Arithmetic routines.** `BilinearHeight`, `BoxRadiusOnAxis`, the vector scalings and lengths rest on the argument about the `float` range, checked on operands at the edges of that range.

// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <math.h>

/**
 * Force-included into every x86 engine translation unit (src/CMakeLists.txt).
 *
 * The simulation runs with the x87 precision-control field at `_PC_24`
 * (platform::SetX87PrecisionControl). Under that control word the CRT's
 * `sqrt` - the call Debug makes, and the `fsqrt` the original x87 binary
 * executed - rounds its result to 24 bits. /O2 implies /Oi, and with /Oi
 * MSVC replaces `sqrt(double)` by `__libm_sse2_sqrt_precise`, an SSE2
 * `sqrtsd` that ignores the x87 control word, so the two configurations
 * produced different doubles for the same input (every one of 2,000,000
 * sampled inputs differed under `_PC_24`; none did under `_PC_53`).
 *
 * `#pragma function` keeps `sqrt` a call to the CRT function while leaving
 * every other /Oi intrinsic in place. With it, sqrt, sin, cos, tan, asin,
 * acos, atan, atan2, exp, log, log10, pow, fmod and floor - double and float
 * forms - are bit-identical between a /Od translation unit and an /O2 one
 * under both precision settings. Dropping /Oi instead (`/Oi-`) is worse: the
 * optimizer then keeps call results on the x87 stack and rounds follow-on
 * arithmetic to 24 bits, which broke log/log10 parity in the same test.
 *
 * GUARDED(sim-parity): a square root of the 32-bit build rounds as the x87 control word says.
 * - **Place:** https://github.com/Draiget/scfa-re/blob/master/docs/platforms/math/rounding.md#square-root-on-x86
 * - **Differs:** the compiler puts the SSE instruction in place of the call, and that one does not read the control
 *   word.
 * - **Right:** the call.
 * - **Use:** std::sqrt; cmake/settings/exact.cmake gives this header to every file.
 * - **Never:** an option that brings the instruction back.
 * - **Test:** cmake/ScfaCheckSettings.cmake, at each build
 */
#if SCFA_ARCH_X86
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wignored-pragma-intrinsic"
#pragma function(sqrt)
#pragma clang diagnostic pop
#endif

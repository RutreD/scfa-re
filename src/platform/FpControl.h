// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "PlatformDefines.h"

#include <cstdint>

#if SCFA_ARCH_X86 || SCFA_ARCH_X64
#include <xmmintrin.h>
#endif
#if SCFA_PLATFORM_WINDOWS && SCFA_ARCH_X64
#include <cmath> // _set_FMA3_enable (the UCRT declares it for x64 only)
#endif

/**
 * Added in our engine implementation: the floating-point control registers simulation threads run
 * under, per processor, for the code that copies or checks them (the worker pools' SFpuControlState,
 * the desync recorder, legacy/math's CRT lane gate).
 *
 * x86, x86-64   MXCSR: rounding, flush-to-zero, denormals-are-zero, exception masks. Every thread of
 * the Windows x64 game runs at 0x1F80 (round to nearest, exceptions masked, no FTZ/DAZ). The x87
 * control word is x86's alone (platform/X87Precision.h). ARM64         FPCR: rounding (RMode),
 * flush-to-zero (FZ), default NaN (DN), alternate handling (AH), trap enables. The simulation runs at
 * 0: round to nearest, IEEE denormals, NaN propagation, no traps - the arm64 counterpart of 0x1F80. A
 * new thread starts at 0 on macOS (the kernel's default, not the creator's value) and with its
 * creator's value on Linux (Android), as POSIX's pthread_create has it, which is 0 for every thread
 * the engine starts; nothing in the changes made in our engine implementation it.
 */
namespace platform
{
#if SCFA_ARCH_X86 || SCFA_ARCH_X64
  /**
   * MXCSR's control bits (rounding, FTZ, DAZ, exception masks); the low six are sticky flags.
   */
  inline constexpr std::uint32_t kMxcsrControlMask = 0xFFC0u;
  /**
   * The Windows x64 game threads' MXCSR.
   */
  inline constexpr std::uint32_t kSimMxcsr = 0x1F80u;

  [[nodiscard]] inline std::uint32_t ReadMxcsr() noexcept
  {
    return _mm_getcsr();
  }

  inline void WriteMxcsr(
    const std::uint32_t value
  ) noexcept
  {
    _mm_setcsr(value);
  }
#endif

#if SCFA_ARCH_ARM64
  /**
   * The simulation's FPCR: round to nearest, no flush-to-zero, no default NaN, no traps.
   */
  inline constexpr std::uint64_t kSimFpcr = 0;

  [[nodiscard]] inline std::uint64_t ReadFpcr() noexcept
  {
    return __builtin_arm_rsr64("fpcr");
  }

  inline void WriteFpcr(
    const std::uint64_t value
  ) noexcept
  {
    __builtin_arm_wsr64("fpcr", value);
  }
#endif

  /**
   * Loads the simulation's floating-point control state on the calling thread where the processor has one register for
   * it: FPCR on ARM64. x86's MXCSR is already the game's on every thread.
   *
   * GUARDED(sim-parity): each thread that computes for the simulation has its rounding mode.
   * - **Place:** https://github.com/Draiget/scfa-re/blob/master/docs/platforms/math/rounding.md#control-registers
   * - **Differs:** x86 has a control word for x87 and MXCSR for SSE, ARM64 one FPCR for both, and a new thread starts
   *   with the system's own.
   * - **Right:** to nearest, 24 bits on x87, denormals kept.
   * - **Use:** platform::SetUpSimulationThread for a new thread of the simulation; a job of the worker pool gets it
   *   from SFpuControlState, too.
   * - **Never:** _controlfp, _mm_setcsr or fesetround beside them.
   * - **Test:** LinuxToolchain.NewThreadStartsAtDefaultFpcr, LinuxToolchain.NoFtzOrDazByDefault
   */
  inline void LoadSimFloatingPointControl() noexcept
  {
#if SCFA_ARCH_ARM64
    WriteFpcr(kSimFpcr);
#endif
  }

  /**
   * Added in our engine implementation: the Windows x64 C runtime's math functions (sin, cos, acos, asin, atan2, pow,
   * ...) take an FMA3 code path on processors that have FMA3.
   *
   * GUARDED(sim-parity): the functions of the Windows library take the same way on every processor.
   * - **Place:**
   *   https://github.com/Draiget/scfa-re/blob/master/docs/platforms/math/math-library.md#fma3-in-the-windows-library
   * - **Differs:** on Windows x64 they have another code path for processors with FMA3, which rounds otherwise.
   * - **Right:** the path without FMA3.
   * - **Use:** this function at the start of each program that runs the simulation.
   * - **Never:** a new program without it.
   * - **Test:** CrtMathPath.BaselinePathAfterUseBaselineCrtMath, which only Windows x64 can fail
   */
  inline void UseBaselineCrtMath() noexcept
  {
#if SCFA_PLATFORM_WINDOWS && SCFA_ARCH_X64
    (void)_set_FMA3_enable(0);
#endif
  }
} // namespace platform

// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation: error reporting shared by the gal
// backends added for Direct3D 11, Direct3D 12 and Vulkan.

#include <Windows.h>

namespace scfa::gal::backend
{
  /**
   * Throws a `scfa::gal::Error` naming `file` and `line`.
   */
  [[noreturn]] void ThrowError(const char* file, int line, const char* message);

  /**
   * Throws a `scfa::gal::Error` carrying the HRESULT in hex and as text.
   */
  [[noreturn]] void ThrowHresult(const char* file, int line, HRESULT result);

  /**
   * Diagnostics: true when SCFA_GAL_FAIL_SETUP asks the backend named `name` ("d3d12", "vulkan") to fail its device
   * creation - the value `1` (every backend) or a list naming it ("d3d12,vulkan").
   */
  [[nodiscard]] bool SetupFailureRequested(const char* name);

  /**
   * The viewport origin shift that gives Direct3D 9's rasterization rules: D3D9 puts pixel centres on integer
   * coordinates, Direct3D 10+ and Vulkan on halves.
   */
  [[nodiscard]] float Direct3D9PixelCentreShift() noexcept;

  /**
   * Whether an effect technique begins with back faces culled, as the D3D10 state pack (`CreateState2`) has it, instead
   * of Direct3D 9's begin state (`PipelineStateD3D9::BeginTechnique`), which culls nothing.
   */
  [[nodiscard]] bool Direct3D10TechniqueCull() noexcept;

  /**
   * `ThrowHresult` when `result` failed.
   */
  inline void CheckHresult(
    const char* const file,
    const int line,
    const HRESULT result
  )
  {
    if (FAILED(result)) {
      ThrowHresult(file, line, result);
    }
  }
} // namespace scfa::gal::backend

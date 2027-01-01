// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// CrtRuntimeExportedHelpers.cpp
//
// The CRT helpers the engine calls by name. The build takes the CRT from the
// toolchain, so only these, whose engine-specific names the toolchain doesn't
// supply, are defined here.

#include <cstdlib>
#include <cwchar>
#include <cwctype>
#include <stdexcept>

/**
 * Raises the standard "container too long" length error. The parameter must be spelled `const char*`.
 */
[[noreturn]] void EngineThrowContainerTooLong(
  const char* message
)
{
  throw std::length_error(message);
}

// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "SourceLines.h"

/**
 * Platform guards in C and C++ code ask src/platform/PlatformDefines.h, nothing else, so that a new system or processor
 * needs one change there and none in the code.
 *
 * A preprocessor test (#if, #elif, #ifdef, #ifndef, #elifdef, #elifndef) is refused when it names:
 *
 * 1. a compiler's platform macro (_WIN32, __linux__, __ANDROID__, __APPLE__ and the like): `#ifdef _WIN32` is
 *    `#if SCFA_PLATFORM_WINDOWS`, `#ifndef _WIN32` is `#if !SCFA_PLATFORM_WINDOWS`.
 * 2. a compiler's processor macro (_M_X64, __x86_64__, __aarch64__ and the like): SCFA_ARCH_X86, SCFA_ARCH_X64,
 *    SCFA_ARCH_ARM64, SCFA_ARCH_64BIT (8-byte pointers) or SCFA_ARCH_X87. Most code that named _M_X64 means
 *    SCFA_ARCH_64BIT, which ARM64 shares.
 * 3. SCFA_PLATFORM_LINUX, SCFA_PLATFORM_MACOS or SCFA_PLATFORM_ANDROID without a comment on the same line. Code that
 *    every POSIX system shares tests SCFA_PLATFORM_POSIX; code for something that only one system has says what:
 *    `#if SCFA_PLATFORM_LINUX // MSG_NOSIGNAL; macOS sets SO_NOSIGPIPE`.
 * 4. one of the names of before 2026-12-08, FAFRE_PLATFORM_* and FAFRE_ARCH_*.
 *
 * A pull request is asked only about the lines that it adds.
 */
namespace scfa::gates::platform_macros
{
  [[nodiscard]] const source::LineRule& Rule();
} // namespace scfa::gates::platform_macros

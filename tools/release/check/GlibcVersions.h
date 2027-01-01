// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "Bytes.h"

/**
 * The versions of the GNU C library that a program or library for Linux needs.
 *
 * A Linux that has none of them does not start the program, except where the need is marked weak: the loader then goes
 * on, and the functions of that version come from another library that has them without a version. The package for
 * Linux makes those of Microsoft's shader compiler weak and brings such a library (tools/release/linux/package.sh,
 * glibc_compat.c), so that the game starts on the oldest glibc that players have. On a newer one nothing changes.
 * From Julian Cooper's faf-re fork, https://github.com/Draiget/scfa-re/issues/394.
 */
namespace scfa::release::glibc
{
  /**
   * What a file needs.
   */
  struct Answer
  {
    Words weakened;     ///< the needs that are weak now, "<library> <version>"
    Words refused;      ///< those newer than allowed and not weak
    std::string newest; ///< the newest of the others, "" without any
  };

  /**
   * Looks at a file for x86-64 or arm64; with <weaken> its needs newer than <allowed> are made weak in <bytes>.
   */
  [[nodiscard]] Answer Look(std::string& bytes, const std::string& allowed, bool weaken);
} // namespace scfa::release::glibc

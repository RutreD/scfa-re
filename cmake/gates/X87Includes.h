// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "System.h"

#include <string>
#include <string_view>

/**
 * Which files may include which headers of the software x87 (legacy/math/x87).
 *
 * Kernels compiled into another file get that file's options, so only the folders whose commands
 * cmake/ScfaCheckX87Commands.cmake reads may do so, and the engine reaches the math through X87Math.h alone.
 *
 * Inside legacy/math/x87 the fast paths and the model of Intel's procedures never include each other, so that an error
 * in one cannot reach the other, which it is compared with. The entry files, which join them, include all.
 *
 * It reads every source, as a new include can stand in any of them: all of them take less time than to keep what each
 * one said. So it runs when a source changed, and not else:
 * https://github.com/Draiget/scfa-re/blob/master/docs/development/X87_MATH.md#how-the-gates-run
 */
namespace scfa::gates::x87
{
  /**
   * The includes of one file that it may not have, a line for each.
   */
  [[nodiscard]] Words Wrong(std::string_view file, std::string_view text);

  /**
   * The same of <files>, by their paths from <root>. @throws Failure when one of them cannot be read.
   */
  [[nodiscard]] Words Check(System& system, const std::string& root, const Words& files);
} // namespace scfa::gates::x87

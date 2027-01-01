// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The effect files of the game, for the tests that apply our changes to them. They are not part of this repository:
// SCFA_STOCK_FX_DIR names a folder with them, the `effects` folder of FAF's game repository or of effects.nx2.
#pragma once

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string>

#include "platform/EnvNames.h"

namespace stock_effects
{
  /**
   * What a program that is no GoogleTest one returns when it was asked for the checks and has no files (ctest's
   * SKIP_RETURN_CODE).
   */
  inline constexpr int kSkipped = 77;

  /**
   * Why a test is skipped, for GTEST_SKIP.
   */
  inline constexpr const char* kNoFolder = "SCFA_STOCK_FX_DIR names no folder with the game's effect files";

  /**
   * The text of one effect file with LF line ends, or nothing without the folder: the test is then skipped, not passed.
   * A folder that lacks the file ends the program with an error, so a machine that has the files cannot miss a check.
   */
  [[nodiscard]] inline std::string Read(
    const char* const name
  )
  {
    const char* const folder = std::getenv(SCFA_ENV("STOCK_FX_DIR"));
    if (folder == nullptr || *folder == '\0') {
      return {};
    }
    std::ifstream file(std::string(folder) + "/" + name, std::ios::binary);
    std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    std::erase(text, '\r');
    if (text.empty()) {
      std::printf("FAIL: SCFA_STOCK_FX_DIR is %s, and %s is not there\n", folder, name);
      std::fflush(stdout);
      std::exit(1);
    }
    return text;
  }
} // namespace stock_effects

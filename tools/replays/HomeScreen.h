// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Engine addition: https://github.com/Draiget/scfa-re/issues/908

#include "Home.h"

#include <cstddef>
#include <string>
#include <string_view>

namespace scfa::replays
{
  /**
   * Cuts a line to <width> characters that are seen: colours take no room.
   */
  [[nodiscard]] std::string Fit(std::string_view line, std::size_t width);

  /**
   * All that the console shows, from the files alone, so that it is the same for a runner in another program.
   * @param where Where the runner is, and what the key q does. @param message What the last key did.
   */
  [[nodiscard]] std::string
  Screen(Home& home, const std::string& where, const std::string& message, std::size_t width, std::size_t height);
} // namespace scfa::replays

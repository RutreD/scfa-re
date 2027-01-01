// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Watches another program of 64-bit Windows from outside, for scfa_sampler (Main.cpp).
#pragma once

#include <chrono>
#include <expected>
#include <string>
#include <vector>

#include "Calls.h"

namespace scfa::sampler
{
  /**
   * What was seen of a program.
   */
  struct Watched
  {
    struct Minute
    {
      double seconds = 0;
      unsigned long long frames = 0;
      double mainMs = 0; // processor time of the thread "main"
    };

    struct Thread
    {
      std::string name; // "main", "sim", the one it gave itself, or "thread <number>"
      double cpuSeconds = 0;
    };

    Profile profile;
    double seconds = 0;
    bool hasSymbols = false; // its .pdb was found, so its functions have names
    bool countsFrames = false;
    std::vector<Minute> minutes;
    std::vector<Thread> threads;
    unsigned long long rounds = 0; // that looked at both "main" and "sim"
    unsigned long long onlyMain = 0;
    unsigned long long onlySim = 0;
    unsigned long long both = 0;
  };

  /**
   * Looks at the threads of a program about 220 times a second until it ends or `most` is over. It looks at the main
   * and the sim thread, and at the six that used the most processor time in the last second and at least a tenth of a
   * processor. `process` needs the rights to ask, to read and to wait.
   */
  [[nodiscard]] std::expected<Watched, std::string>
  Watch(void* process, unsigned long id, std::chrono::steady_clock::duration most);
} // namespace scfa::sampler

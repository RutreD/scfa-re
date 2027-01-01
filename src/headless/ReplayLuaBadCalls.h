// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <expected>
#include <string>

// Added in our engine implementation: headless `--lua-bad-calls <plan>`. In a running game it calls every engine
// function a simulation script can reach with bad arguments, to find the calls that end the process instead of
// raising a Lua error. The plan and the script that makes the calls come from tools/lua-badcalls (its README says how
// to run it and read the result).
//
// The game plays to the plan's beat, and the calls then run at the start of that beat on the sim's thread. Where the
// system has fork(), each group of calls runs in a copy of the process, which ticks a few beats after them; a copy
// that crashes or stops answering names the call, and the calls behind it run in a new copy. Elsewhere, and with
// `only` in the plan, the calls run in this process, which is how a crash found before is looked at in a debugger.

namespace scfa::headless
{
  /**
   * Reads the plan and asks the sim for its thread at the plan's beat; the program ends when the calls are done.
   */
  [[nodiscard]] std::expected<void, std::string> LUABAD_Start(const std::string& planPath);
} // namespace scfa::headless

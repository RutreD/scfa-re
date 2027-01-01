// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <expected>
#include <functional>
#include <string>
#include <vector>

#include "headless/LiveLockstep.h"

// Added in our engine implementation (issue #720): the switches of a live lockstep player (`--live-match` and what goes
// with it), read from the command line of a program of its own, or from the same list of arguments when a game plays it
// on threads of its own process (headless/SimulateInGame.cpp). Both take the same names and values.

namespace scfa::headless
{
  /**
   * Whether the switch `name` is given with `count` values after it, which go to `values` when it isn't null. As
   * `CFG_GetArgOption` answers for a program's command line.
   */
  using ArgReader = std::function<bool(const char* name, std::size_t count, std::vector<std::string>* values)>;

  /**
   * Reads switches from `args`, a list as `scfa::online::SimulatingProgramArgs` makes it.
   */
  [[nodiscard]] ArgReader ReadArgsFrom(std::vector<std::string> args);

  /**
   * The text after the switch `name`; false, with `value` unchanged, when it isn't given.
   */
  [[nodiscard]] bool ReadTextOption(const ArgReader& args, const char* name, std::string& value);
  /**
   * The whole number after the switch `name`; `bad` is set when what follows it is no number.
   */
  [[nodiscard]] bool ReadNumberOption(const ArgReader& args, const char* name, int& value, bool& bad);

  /**
   * Every switch of a live player into `live`; an error for switches that don't go together.
   */
  [[nodiscard]] std::expected<void, std::string> ReadLiveOptions(const ArgReader& args, SLiveOptions& live, bool& bad);
} // namespace scfa::headless

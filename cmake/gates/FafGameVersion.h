// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "System.h"

#include <optional>
#include <string>
#include <string_view>
#include <utility>

/**
 * FAF's game version must lie in the range the engine supports, before FAF deploys it.
 *
 * FAF's game version moves with each FAF release: mod_info.lua of FAForever/fa holds it on `develop` and on every
 * deploy branch. The engine supports SCFA_FAF_GAME_VERSION_OLDEST to SCFA_FAF_GAME_VERSION_LATEST of
 * src/moho/sim/FafGameVersionNumber.h. A live game on newer game files only logs a warning, but the engine refuses to
 * play replays of those games, so a FAF release has to be matched by an engine release before or with it.
 *
 * cmake/gates/Check.cmake gets the files of the branches, as CMake has HTTPS on every system.
 */
namespace scfa::gates::faf_version
{
  inline constexpr std::string_view kHeader = "src/moho/sim/FafGameVersionNumber.h";

  /**
   * The oldest and the latest version of the header's text. @throws Failure when it lacks one.
   */
  [[nodiscard]] std::pair<int, int> SupportedRange(std::string_view header);

  /**
   * The `version = N` of a mod_info.lua, nothing when it has none.
   */
  [[nodiscard]] std::optional<int> ModVersion(std::string_view modInfo);

  struct Answer
  {
    /**
     * What each branch has, a line for each, and what the engine supports.
     */
    Words seen;
    /**
     * The branches that are ahead of the engine.
     */
    Words refused;
  };

  /**
   * Compares the branches with the header of the checkout at <root>. <branches> has "<branch>=<its mod_info.lua>" for
   * each, and "<branch>=" for one that does not exist. @throws Failure when a file cannot be read or has no version.
   */
  [[nodiscard]] Answer Check(System& system, const std::string& root, const Words& branches);
} // namespace scfa::gates::faf_version

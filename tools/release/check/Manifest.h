// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "Bytes.h"
#include "online/Json.h"

#include <cstdint>
#include <map>
#include <optional>

/**
 * release.json, the list of a release: each file with its digest, which one is for which system, and the versions of
 * FAF's game that it was tested with. The game and scfa-re-setup pick, check and install a release by it, once its
 * signature is right (src/update/ReleaseSigning.h, tools/release/README.md).
 */
namespace scfa::release::manifest
{
  /**
   * What a release's list is made of.
   */
  struct Release
  {
    std::string tag;
    std::string commit;
    std::string mark;    ///< "faf-develop" for the release chosen for FAF Develop, whose job refuses one without it
    std::string written; ///< when, as 2026-12-25T14:39:02Z
    std::string run;     ///< the replay checks' own number at GitHub, "" without
    std::map<std::string, std::string> digests; ///< by a file's name
    std::map<std::string, std::uint64_t> sizes; ///< of those that are there
    std::vector<int> compared;                  ///< versions of FAF's game that this commit's replay checks play
    int oldest = 0;                             ///< the first version of it whose changes the engine carries
    int latest = 0;                             ///< and the last
    std::optional<online::JsonNode> report;     ///< of the replay checks of this commit
  };

  /**
   * The digests of SHA256SUMS.txt by the files' names.
   */
  [[nodiscard]] std::map<std::string, std::string> DigestsIn(const std::string& sums);

  /**
   * The oldest and the latest version in src/moho/sim/FafGameVersionNumber.h.
   */
  void ReadRange(const std::string& header, Release& release);

  /**
   * The packages of <names> that nobody has played the recorded games with (cmake/settings/released.cmake).
   */
  [[nodiscard]] Words Unproved(const Words& names);

  /**
   * The list as text. @throws Failure for a package that nobody has played with, and for a mark that is none.
   */
  [[nodiscard]] std::string Write(const Release& release);

  /**
   * A line that says what the list holds.
   */
  [[nodiscard]] std::string Summary(const Release& release);
} // namespace scfa::release::manifest

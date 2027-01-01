// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Engine addition: https://github.com/Draiget/scfa-re/issues/942

#include "Notes.h"
#include "online/Json.h"

#include <optional>

/**
 * The page of a nightly or a release: what changed, entry by entry with its type, the replay checks that it passed,
 * links to every commit, how to install it, and the digests of its files. Beside it player-notes.md, the short list
 * that FAF Develop's changelog shows (https://github.com/Draiget/scfa-re/issues/323).
 */
namespace scfa::release::notes
{
  /**
   * Letters that the list of changes may take: GitHub refuses a page of more than 125,000, and the rest is short.
   */
  inline constexpr std::size_t kMostOfChanges = 100'000;

  struct Entry
  {
    std::string type; ///< new, changed, faster, fixed, removed, or note for a remark on its area
    std::string text;
  };

  struct Area
  {
    std::string name;
    std::string intro;
    std::vector<Entry> entries;
  };

  /**
   * What a version changed for the players.
   */
  struct Changes
  {
    std::string version;
    std::string previous; ///< "" when there was none
    std::vector<Area> areas;
  };

  /**
   * Those that the commits tell of in `Player-Note: ...` and `Api-Note: ...`, oldest commit first, each once.
   */
  [[nodiscard]] Changes
  ChangesOf(const std::string& version, const std::string& previous, const std::vector<Commit>& commits);

  /**
   * Those that a person has read through, docs/changelog/data/<version>.json. @throws Failure for one with a gap
   */
  [[nodiscard]] Changes ChangesIn(const online::JsonNode& data);

  /**
   * The entries as the page shows them. Past <most> letters the list stops and links its page.
   */
  [[nodiscard]] std::string WhatChanged(const Changes& changes, std::size_t most);

  struct Release
  {
    std::string tag;
    std::string commit;
    std::string previous; ///< the nightly or release before it
    bool isRelease = false;
    std::string note;                       ///< a line of whoever started it
    std::string run;                        ///< the replay checks' own number at GitHub, "" without
    std::string runPage;                    ///< and their page
    bool notarized = false;                 ///< Apple has checked the Mac app
    std::string digests;                    ///< SHA256SUMS.txt
    std::optional<online::JsonNode> report; ///< of the replay checks
    std::optional<online::JsonNode> list;   ///< release.json (Manifest.h)
    std::vector<Commit> commits;            ///< since <previous>, oldest first
    std::string changed;                    ///< WhatChanged
  };

  /**
   * (name, processors) of each package in <digests> that only some computers run (cmake/settings/processors.cmake).
   */
  [[nodiscard]] std::vector<std::pair<std::string, std::string>>
  ForNewerProcessors(const std::string& tag, const std::string& digests);

  /**
   * What a player with a Mac has to know.
   */
  [[nodiscard]] Words MacLines(const std::string& tag, const std::string& digests, bool notarized);

  /**
   * What the notes in the commits say, one a line, as `- ...`.
   */
  [[nodiscard]] Words PlayerNotes(const std::vector<Commit>& commits);

  /**
   * player-notes.md.
   */
  [[nodiscard]] std::string PlayerPage(const std::string& tag, const std::string& previous, const Words& notes);

  /**
   * notes.md.
   */
  [[nodiscard]] std::string ReleasePage(const Release& release);
} // namespace scfa::release::notes

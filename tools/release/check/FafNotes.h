// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Engine addition: https://github.com/Draiget/scfa-re/issues/942

#include "Notes.h"

/**
 * The notes for FAF: what a release for FAF changes for FAF's players, as a short summary under the categories of
 * FAF's own changelog and the whole list under our headings (tools/release/README.md, "Notes for FAF").
 *
 * FAF ships the program for Windows alone, started by its own client, with the lobby of its own Lua. So a note is left
 * out when its commit or its words say that it is of our launcher, our servers or another system, and when its commit
 * changed nothing but our copy of FAF's Lua fixes.
 */
namespace scfa::release::notes
{
  /**
   * The categories of FAF's changelog (FAForever/fa, changelog/template.md), in its order.
   */
  [[nodiscard]] std::span<const std::string_view> FafCategories();

  [[nodiscard]] std::string_view FafCategoryFor(const std::string& subject);

  struct FafNote
  {
    std::string subject; ///< the first line of its commit
    std::string text;
  };

  /**
   * Those that FAF's players get, oldest commit first, each once.
   */
  [[nodiscard]] std::vector<FafNote> NotesForFaf(const std::vector<Commit>& commits);

  /**
   * The file that a person then cuts down. <previous> is "" when no release went to FAF before.
   */
  [[nodiscard]] std::string
  FafDraft(const std::string& tag, const std::string& previous, const std::vector<FafNote>& notes);

  struct FafSection
  {
    std::string title;
    Words notes;
  };

  /**
   * What such a file says.
   */
  struct FafFile
  {
    std::string previous;
    std::vector<FafSection> summary; ///< by FAF's categories
    std::vector<FafSection> details; ///< by our headings
  };

  /**
   * @throws Failure for a category that FAF does not have, and for a line that is in no section
   */
  [[nodiscard]] FafFile ReadFafFile(std::string_view text);

  /**
   * How many notes <sections> have.
   */
  [[nodiscard]] std::size_t CountOf(const std::vector<FafSection>& sections);

  /**
   * faf-notes.json, which FAF's changelog generator reads from the release at <page>.
   */
  [[nodiscard]] std::string FafJson(const std::string& tag, const std::string& page, const FafFile& file);

  /**
   * faf-notes.md, the same for the text of a release.
   */
  [[nodiscard]] std::string FafPage(const std::string& tag, const std::string& page, const FafFile& file);
} // namespace scfa::release::notes

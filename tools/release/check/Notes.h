// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Engine addition: https://github.com/Draiget/scfa-re/issues/942

#include "Bytes.h"

#include <span>
#include <utility>

/**
 * What the notes of a release (ReleaseNotes.h) and those for FAF (FafNotes.h) are made of: the commits, their lines
 * `Player-Note: ...` (CONTRIBUTING.md, "Player notes"), and the heading that a commit's scope puts a note under.
 *
 * All text is UTF-8. A line ends, and a blank is, what Unicode says: a note can hold any letter.
 */
namespace scfa::release::notes
{
  /**
   * <text> with LF at the end of each line, whichever system wrote it.
   */
  [[nodiscard]] std::string WithPlainLines(std::string_view text);

  /**
   * The lines of <text>, without their ends.
   */
  [[nodiscard]] Words Lines(std::string_view text);

  [[nodiscard]] std::string Joined(const Words& lines);

  /**
   * <text> without the blanks around it.
   */
  [[nodiscard]] std::string Stripped(std::string_view text);

  /**
   * How many letters <text> has, where one may be several bytes: GitHub counts a text's length so.
   */
  [[nodiscard]] std::size_t Letters(std::string_view text);

  /**
   * <text> with small letters for A to Z.
   */
  [[nodiscard]] std::string Lower(std::string_view text);

  /**
   * Whether one of <phrases>, in small letters, stands in <text> as words of its own, however they are written there.
   */
  [[nodiscard]] bool HasWords(std::string_view text, std::span<const std::string_view> phrases);

  struct Commit
  {
    std::string hash;    ///< short
    std::string subject; ///< as Git shows it
    std::string message;
    Words paths; ///< that it changed, when they were asked for
  };

  /**
   * The commits that tools/release/Release.cmake (read_log) had Git write.
   */
  [[nodiscard]] std::vector<Commit> ReadLog(std::string_view log);

  /**
   * What `fix(ui,net): ...` says of its commit.
   */
  struct Subject
  {
    std::string type; ///< "" when the line has another form
    Words scopes;     ///< in small letters
  };
  [[nodiscard]] Subject SubjectOf(const std::string& line);

  struct Heading
  {
    std::string_view title;
    std::span<const std::string_view> scopes;
  };

  inline constexpr std::string_view kSpeed = "Speed"; ///< takes each `perf`, whatever its scope
  inline constexpr std::string_view kOther = "Other changes";

  /**
   * The headings but kOther, in the order in which players read them. tools/docs/changelog.py has the same.
   */
  [[nodiscard]] std::span<const Heading> Headings();

  /**
   * The one for a commit with the first line <subject>.
   */
  [[nodiscard]] std::string_view HeadingFor(const std::string& subject);

  /**
   * What stands behind <mark>, such as "Player-Note:", in a line that begins with it; "" for any other line.
   */
  [[nodiscard]] std::string NoteIn(std::string_view line, std::string_view mark);

  /**
   * Whether <note> tells a player something, and is not "" or a "none".
   */
  [[nodiscard]] bool Tells(std::string_view note);

  /**
   * The type that a note such as "[removed] The old menu." opens with, "" without, and the rest.
   */
  [[nodiscard]] std::pair<std::string, std::string> TypeAndText(const std::string& note);
} // namespace scfa::release::notes

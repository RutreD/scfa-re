// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "System.h"

#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

/**
 * What the rules about source lines share: which files and lines they are asked about, and how a find is told.
 *
 * A rule is a unit of its own that says which files it covers and why it refuses a line. PlatformMacros.h,
 * NothrowNew.h and SharedFields.h are such rules; LicenseLine.h asks about whole files.
 */
namespace scfa::gates::source
{
  /**
   * A place that a rule refuses.
   */
  struct Find
  {
    std::string path;
    std::size_t line = 0;
    std::string reason;

    bool operator==(const Find&) const = default;
  };
  using Finds = std::vector<Find>;

  struct LineRule
  {
    /**
     * The folders that git is asked about, without a slash at the end.
     */
    Words folders;
    /**
     * Whether the rule covers a file, by its path from the root.
     */
    std::function<bool(std::string_view path)> covers;
    /**
     * Why a line is refused, nothing when it is not.
     */
    std::function<std::optional<std::string>(std::string_view line)> refuses;
    /**
     * A line that has to be refused: a rule that lets it pass sees nothing, and its check stops.
     */
    std::string planted;
  };

  /**
   * Which lines a check is asked about.
   */
  struct Question
  {
    /**
     * The root of the checkout.
     */
    std::string root;
    /**
     * One file by its path from the root, "" for all that git tracks.
     */
    std::string file;
    /**
     * Only the lines that <head> adds since it left <base>; both "" for whole files.
     */
    std::string base;
    std::string head;
  };

  /**
   * The lines of a text by their numbers from 1, without their ends.
   */
  [[nodiscard]] std::vector<std::string_view> LinesOf(std::string_view text);

  /**
   * The lines that `git diff --unified=0` adds, by file.
   */
  [[nodiscard]] std::map<std::string, std::vector<std::pair<std::size_t, std::string>>>
  AddedLines(std::string_view diff);

  /**
   * What git tracks below <folders> and the checkout still has, by path from the root.
   */
  [[nodiscard]] Words TrackedFiles(System& system, const std::string& root, const Words& folders);

  /**
   * Whether <path> ends with one of <endings>.
   */
  [[nodiscard]] bool EndsWithOneOf(std::string_view path, const Words& endings);

  /**
   * All that <rule> refuses, in the order of the paths. @throws Failure when a file or git cannot be read.
   */
  [[nodiscard]] Finds Check(System& system, const LineRule& rule, const Question& question);

  /**
   * A find as a compiler writes it, or as GitHub shows it beside the line.
   */
  [[nodiscard]] std::string Told(const Find& find, bool onGitHub);
} // namespace scfa::gates::source

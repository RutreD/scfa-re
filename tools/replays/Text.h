// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Engine addition: https://github.com/Draiget/scfa-re/issues/908

#include "online/Json.h"

#include <concepts>
#include <cstddef>
#include <initializer_list>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace scfa::replays
{
  using online::JsonNode;
  using Words = std::vector<std::string>;

  /**
   * Why the program can't go on, or why one replay couldn't be got ready.
   */
  class Failure : public std::runtime_error
  {
  public:
    using std::runtime_error::runtime_error;
  };

  // ---- Text ----

  /**
   * What stands at the places of <pattern> in <line>, wherever the line has it; nothing when it doesn't. A place is
   * %d (a whole number), %f (digits and points), %w (letters, digits and _), %x (32 hexadecimal digits) or %s
   * (anything, as much as fits).
   */
  [[nodiscard]] std::optional<std::vector<std::string_view>> Match(std::string_view line, std::string_view pattern);
  /**
   * What it returns points into the line, so that one must live longer than the call.
   */
  template <std::same_as<std::string> Text>
  std::optional<std::vector<std::string_view>> Match(Text&& line, std::string_view pattern) = delete;

  /**
   * The whole number that <text> is; Failure when it is none.
   */
  [[nodiscard]] long long WholeOf(std::string_view text);
  [[nodiscard]] double NumberOf(std::string_view text);

  [[nodiscard]] std::string Lower(std::string_view text);
  [[nodiscard]] std::string_view Strip(std::string_view text);
  [[nodiscard]] Words Split(std::string_view text, char separator);
  /**
   * The lines of <text> without their ends.
   */
  [[nodiscard]] std::vector<std::string_view> Lines(std::string_view text);
  template <std::same_as<std::string> Text>
  std::vector<std::string_view> Lines(Text&& text) = delete;
  [[nodiscard]] std::string Join(const Words& words, std::string_view between);
  /**
   * The first <count> characters of <text>, which is UTF-8.
   */
  [[nodiscard]] std::string Left(const std::string& text, std::size_t count);
  /**
   * <bytes>, one character each, as UTF-8: the game writes names as it got them.
   */
  [[nodiscard]] std::string FromLatin1(std::string_view bytes);
  /**
   * 1:02:03 or 2:03, for game and wall times.
   */
  [[nodiscard]] std::string Clock(double seconds);
  [[nodiscard]] std::string Megabytes(double bytes, double unit = 1048576.0);

  /**
   * Prints a line at once, so that who reads the log sees how far it is.
   */
  void Say(const std::string& line);

  // ---- JSON ----

  [[nodiscard]] JsonNode Whole(long long value);
  /**
   * A number that is written with a point also when it is whole.
   */
  [[nodiscard]] JsonNode Real(double value);
  /**
   * <value> with <digits> behind the point.
   */
  [[nodiscard]] JsonNode Rounded(double value, int digits);
  [[nodiscard]] JsonNode Object(std::initializer_list<std::pair<std::string, JsonNode>> members);
  /**
   * <text>, or null when there is none.
   */
  [[nodiscard]] JsonNode TextOrNull(const std::optional<std::string>& text);

  /**
   * Sets the member <name>, in its place when it is there already.
   */
  void Set(JsonNode& object, const std::string& name, JsonNode value);
  /**
   * The member <name>; Failure when there is none.
   */
  [[nodiscard]] const JsonNode& Need(const JsonNode& object, const std::string& name);
  [[nodiscard]] long long WholeIn(const JsonNode& object, const std::string& name);
  /**
   * Whether <node> is there and says something: not null, false, 0 or empty.
   */
  [[nodiscard]] bool Says(const JsonNode* node);

  /**
   * <node> on one line, in ASCII; with <step>, one value a line, each level so many spaces further in.
   */
  [[nodiscard]] std::string Written(const JsonNode& node, std::optional<std::size_t> step = std::nullopt);
} // namespace scfa::replays

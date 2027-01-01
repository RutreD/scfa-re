// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// The JSON of a bench run and of the model's answers, on the reader the launcher uses (src/online/Json.h). An answer's
// members stand in the order of their names, and each figure that is no count has a point: 75.0.

#include "online/Json.h"

#include <cstddef>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace scfa::netmodel
{
  using online::JsonNode;

  /**
   * The member `key`, nullptr when `node` is none or has none.
   */
  [[nodiscard]] const JsonNode* Member(const JsonNode* node, const std::string& key);
  /**
   * The member's number, nullopt when it is missing or of another kind.
   */
  [[nodiscard]] std::optional<double> NumberAt(const JsonNode& node, const std::string& key);
  [[nodiscard]] double NumberAt(const JsonNode& node, const std::string& key, double fallback);
  /**
   * Whether the member is a number other than 0; `fallback` when it is no number.
   */
  [[nodiscard]] bool FlagAt(const JsonNode& node, const std::string& key, bool fallback = false);
  /**
   * The member's text, nullptr when it is missing or of another kind.
   */
  [[nodiscard]] const std::string* TextAt(const JsonNode& node, const std::string& key);
  /**
   * The numbers of an array member; empty when it is missing.
   */
  [[nodiscard]] std::vector<double> NumbersAt(const JsonNode& node, const std::string& key);

  /**
   * Sets the member `key` of an object, in place of the one that it has.
   */
  void Put(JsonNode& object, const std::string& key, JsonNode value);
  /**
   * Sets the member `key` of an object that has none.
   */
  void PutMissing(JsonNode& object, const std::string& key, JsonNode value);

  /**
   * `x` as a figure; null for one that is not finite.
   */
  [[nodiscard]] JsonNode Figure(double x);
  [[nodiscard]] JsonNode Count(std::size_t n);
  /**
   * An object with its members in the order of their names.
   */
  [[nodiscard]] JsonNode Named(std::vector<std::pair<std::string, JsonNode>> members);
  /**
   * `node` over several lines, two spaces for each level.
   */
  [[nodiscard]] std::string ToLines(const JsonNode& node);
} // namespace scfa::netmodel

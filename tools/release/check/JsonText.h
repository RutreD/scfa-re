// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Engine addition: https://github.com/Draiget/scfa-re/issues/942

#include "online/Json.h"

#include <algorithm>
#include <cstddef>
#include <string>
#include <utility>
#include <vector>

namespace scfa::release
{
  enum class Order
  {
    AsGiven,
    ByName,
  };

  /**
   * <node> with one value a line, each level <step> spaces further in: people read these files too.
   */
  [[nodiscard]] inline std::string Indented(
    const online::JsonNode& node,
    std::size_t step,
    Order order,
    std::size_t depth = 0
  )
  {
    const bool object = node.kind == online::JsonNode::Kind::Object;
    const std::size_t count = object ? node.members.size() : node.items.size();
    if ((!object && node.kind != online::JsonNode::Kind::Array) || count == 0) {
      return online::ToJson(node);
    }
    std::vector<std::pair<std::string, online::JsonNode>> members = node.members;
    if (order == Order::ByName) {
      std::ranges::stable_sort(members, {}, &std::pair<std::string, online::JsonNode>::first);
    }
    std::string text(1, object ? '{' : '[');
    for (std::size_t index = 0; index < count; ++index) {
      text += (index == 0 ? "\n" : ",\n") + std::string((depth + 1) * step, ' ');
      if (object) {
        text += online::ToJson(online::JsonString(members[index].first)) + ": ";
      }
      text += Indented(object ? members[index].second : node.items[index], step, order, depth + 1);
    }
    return text + "\n" + std::string(depth * step, ' ') + (object ? '}' : ']');
  }
} // namespace scfa::release

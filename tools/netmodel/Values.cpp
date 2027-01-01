// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later

#include "netmodel/Values.h"

#include "netmodel/Numbers.h"

#include <algorithm>
#include <cmath>

namespace scfa::netmodel
{
  namespace
  {
    void WriteLines(
      std::string& out,
      const JsonNode& node,
      const std::size_t level
    )
    {
      const bool object = node.kind == JsonNode::Kind::Object;
      const std::size_t count = object ? node.members.size() : node.items.size();
      if (count == 0) { // a plain value, [] or {}
        out += online::ToJson(node);
        return;
      }
      out += object ? "{" : "[";
      for (std::size_t i = 0; i < count; ++i) {
        out += (i == 0 ? "\n" : ",\n") + std::string(2 * (level + 1), ' ');
        if (object) {
          out += online::ToJson(online::JsonString(node.members[i].first)) + ": ";
        }
        WriteLines(out, object ? node.members[i].second : node.items[i], level + 1);
      }
      out += "\n" + std::string(2 * level, ' ') + (object ? "}" : "]");
    }
  } // namespace

  const JsonNode* Member(
    const JsonNode* const node,
    const std::string& key
  )
  {
    return node != nullptr ? node->Get(key) : nullptr;
  }

  std::optional<double> NumberAt(
    const JsonNode& node,
    const std::string& key
  )
  {
    const JsonNode* const value = node.Get(key);
    return value != nullptr && value->kind == JsonNode::Kind::Number ? std::optional(value->number) : std::nullopt;
  }

  double NumberAt(
    const JsonNode& node,
    const std::string& key,
    const double fallback
  )
  {
    return node.Number(key, fallback);
  }

  bool FlagAt(
    const JsonNode& node,
    const std::string& key,
    const bool fallback
  )
  {
    return node.Number(key, fallback ? 1.0 : 0.0) != 0.0;
  }

  const std::string* TextAt(
    const JsonNode& node,
    const std::string& key
  )
  {
    const JsonNode* const value = node.Get(key);
    return value != nullptr && value->kind == JsonNode::Kind::String ? &value->text : nullptr;
  }

  std::vector<double> NumbersAt(
    const JsonNode& node,
    const std::string& key
  )
  {
    std::vector<double> numbers;
    if (const JsonNode* const value = node.Get(key); value != nullptr) {
      for (const JsonNode& item : value->items) {
        if (item.kind == JsonNode::Kind::Number) {
          numbers.push_back(item.number);
        }
      }
    }
    return numbers;
  }

  void Put(
    JsonNode& object,
    const std::string& key,
    JsonNode value
  )
  {
    const auto same = std::ranges::find(object.members, key, &std::pair<std::string, JsonNode>::first);
    if (same != object.members.end()) {
      same->second = std::move(value);
      return;
    }
    const auto after = std::ranges::find_if(object.members, [&](const auto& member) {
      return member.first > key;
    });
    object.members.emplace(after, key, std::move(value));
  }

  void PutMissing(
    JsonNode& object,
    const std::string& key,
    JsonNode value
  )
  {
    if (object.Get(key) == nullptr) {
      object.members.emplace_back(key, std::move(value));
    }
  }

  JsonNode Figure(
    const double x
  )
  {
    if (!std::isfinite(x)) {
      return {};
    }
    JsonNode node = online::JsonNumber(x);
    node.text = Shortest(x, 1e-5);
    if (const std::size_t e = node.text.find('e'); e != std::string::npos && node.text[e + 1] != '-') {
      node.text.insert(e + 1, "+"); // 1e+17, as in stored answers
    }
    return node;
  }

  JsonNode Count(
    const std::size_t n
  )
  {
    return online::JsonNumber(static_cast<double>(n));
  }

  JsonNode Named(
    std::vector<std::pair<std::string, JsonNode>> members
  )
  {
    std::ranges::sort(members, {}, &std::pair<std::string, JsonNode>::first);
    return online::JsonObject(std::move(members));
  }

  std::string ToLines(
    const JsonNode& node
  )
  {
    std::string out;
    WriteLines(out, node, 0);
    return out;
  }
} // namespace scfa::netmodel

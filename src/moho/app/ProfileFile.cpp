// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later

#include "moho/app/ProfileFile.h"

#include <algorithm>
#include <cmath>
#include <optional>
#include <utility>
#include <vector>

#include "lua/LuaObject.h"
#include "online/Json.h"

namespace
{
  using scfa::online::JsonNode;

  /**
   * Preferences nest a handful deep; this keeps a table that holds itself from going on for ever.
   */
  constexpr int kDeepest = 32;

  std::string TextAt(
    lua_State* const L,
    const int index
  )
  {
    return std::string(lua_tostring(L, index), lua_strlen(L, index));
  }

  std::expected<std::optional<JsonNode>, std::string> NodeOf(lua_State* L, int index, int depth);

  std::expected<std::optional<JsonNode>, std::string> TableNode(
    lua_State* const L,
    const int table,
    const int depth
  )
  {
    if (depth > kDeepest || lua_checkstack(L, 8) == 0) {
      return std::unexpected("the profile's tables are nested too deep");
    }
    std::vector<std::pair<double, JsonNode>> numbered;
    std::vector<std::pair<std::string, JsonNode>> named;
    lua_pushnil(L);
    while (lua_next(L, table) != 0) {
      auto value = NodeOf(L, lua_gettop(L), depth + 1);
      if (!value) {
        lua_pop(L, 2);
        return value;
      }
      const int keyType = lua_type(L, -2);
      if (value->has_value() && keyType == LUA_TNUMBER) {
        numbered.emplace_back(lua_tonumber(L, -2), std::move(**value));
      } else if (value->has_value() && keyType == LUA_TSTRING) {
        std::string key = TextAt(L, -2);
        if (key.starts_with('#')) {
          key.insert(0, 1, '#');
        }
        named.emplace_back(std::move(key), std::move(**value));
      }
      lua_pop(L, 1);
    }
    const auto byKey = [](const auto& left, const auto& right) {
      return left.first < right.first;
    };
    std::sort(numbered.begin(), numbered.end(), byKey);
    std::sort(named.begin(), named.end(), byKey);
    bool list = named.empty() && !numbered.empty();
    for (std::size_t i = 0; list && i < numbered.size(); ++i) {
      list = numbered[i].first == static_cast<double>(i + 1);
    }
    if (list) {
      std::vector<JsonNode> items;
      items.reserve(numbered.size());
      for (auto& [key, value] : numbered) {
        items.push_back(std::move(value));
      }
      return scfa::online::JsonArray(std::move(items));
    }
    for (auto& [key, value] : numbered) {
      named.emplace_back("#" + scfa::online::ToJson(scfa::online::JsonNumber(key)), std::move(value));
    }
    return scfa::online::JsonObject(std::move(named));
  }

  /**
   * The value at `index`, or nothing for one that preferences don't hold.
   */
  std::expected<std::optional<JsonNode>, std::string> NodeOf(
    lua_State* const L,
    const int index,
    const int depth
  )
  {
    switch (lua_type(L, index)) {
    case LUA_TBOOLEAN:
      return scfa::online::JsonBool(lua_toboolean(L, index) != 0);
    case LUA_TNUMBER: {
      const double number = lua_tonumber(L, index);
      if (!std::isfinite(number)) {
        return std::nullopt;
      }
      return scfa::online::JsonNumber(number);
    }
    case LUA_TSTRING:
      return scfa::online::JsonString(TextAt(L, index));
    case LUA_TTABLE:
      return TableNode(L, index, depth);
    default:
      return std::nullopt;
    }
  }

  void PushNode(lua_State* L, const JsonNode& node);

  /**
   * An object's key as TableNode wrote it.
   */
  void PushKey(
    lua_State* const L,
    const std::string& key
  )
  {
    if (!key.starts_with('#')) {
      lua_pushlstring(L, key.data(), key.size());
      return;
    }
    const auto number = scfa::online::ParseJson(key.substr(1));
    if (number && number->kind == JsonNode::Kind::Number && std::isfinite(number->number)) {
      lua_pushnumber(L, static_cast<lua_Number>(number->number));
      return;
    }
    lua_pushlstring(L, key.data() + 1, key.size() - 1);
  }

  void PushNode(
    lua_State* const L,
    const JsonNode& node
  )
  {
    switch (node.kind) {
    case JsonNode::Kind::Bool:
      lua_pushboolean(L, node.boolean ? 1 : 0);
      return;
    case JsonNode::Kind::Number:
      lua_pushnumber(L, static_cast<lua_Number>(node.number));
      return;
    case JsonNode::Kind::String:
      lua_pushlstring(L, node.text.data(), node.text.size());
      return;
    case JsonNode::Kind::Array: {
      lua_newtable(L);
      int index = 1;
      for (const JsonNode& item : node.items) {
        PushNode(L, item);
        lua_rawseti(L, -2, index++);
      }
      return;
    }
    case JsonNode::Kind::Object:
      lua_newtable(L);
      for (const auto& [key, value] : node.members) {
        PushKey(L, key);
        PushNode(L, value);
        lua_rawset(L, -3);
      }
      return;
    case JsonNode::Kind::Null:
      lua_pushnil(L);
      return;
    }
  }

  [[nodiscard]] bool Shallow(
    const JsonNode& node,
    const int depth = 0
  )
  {
    if (depth > kDeepest) {
      return false;
    }
    const auto shallow = [depth](const JsonNode& child) {
      return Shallow(child, depth + 1);
    };
    return std::ranges::all_of(node.items, shallow) && std::ranges::all_of(node.members, [&](const auto& member) {
      return shallow(member.second);
    });
  }
} // namespace

std::expected<std::string, std::string> moho::profile_file::TableText(
  lua_State* const L,
  const int index
)
{
  const auto node = TableNode(L, index, 0);
  if (!node) {
    return std::unexpected(node.error());
  }
  return scfa::online::ToJson(**node);
}

std::expected<void, std::string> moho::profile_file::PushTable(
  lua_State* const L,
  const std::string& text
)
{
  const auto node = scfa::online::ParseJson(text);
  if (!node) {
    return std::unexpected("no profile file: " + node.error());
  }
  if (node->kind != JsonNode::Kind::Object || !Shallow(*node) || lua_checkstack(L, 3 * kDeepest) == 0) {
    return std::unexpected("no profile file");
  }
  PushNode(L, *node);
  return {};
}

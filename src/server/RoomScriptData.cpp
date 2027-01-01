// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "server/RoomScriptData.h"

#include <cstddef>
#include <algorithm>
#include <array>
#include <cstring>
#include <span>
#include <string>
#include <string_view>
#include <unordered_set>

// Added in our engine implementation, dedicated server: see RoomScriptData.h.

namespace scfa::server
{
  namespace
  {
    constexpr std::uint8_t kTableEnd = 5;

    /**
     * A table key as Lua tells keys apart (0 and -0 are one key, and so are any two bytes for true). Empty for a
     * table: each is a key of its own.
     */
    [[nodiscard]] std::string KeyIdentity(
      const SLuaBytesValue& key
    )
    {
      std::string identity(1u, static_cast<char>(key.kind));
      switch (key.kind) {
      case SLuaBytesValue::EKind::Number: {
        float number = 0.0f;
        std::memcpy(&number, key.raw, sizeof(float));
        if (number == 0.0f) {
          number = 0.0f;
        }
        identity.append(reinterpret_cast<const char*>(&number), sizeof(float));
        return identity;
      }
      case SLuaBytesValue::EKind::Boolean:
        identity.push_back(key.raw[0] != 0u ? '1' : '0');
        return identity;
      case SLuaBytesValue::EKind::String:
        return identity + key.text;
      case SLuaBytesValue::EKind::Nil:
        return identity;
      case SLuaBytesValue::EKind::Table:
        break;
      }
      return {};
    }

    [[nodiscard]] bool Parse(
      const std::span<const std::uint8_t> bytes,
      std::size_t& at,
      SLuaBytesValue& out,
      const int depth
    )
    {
      if (at >= bytes.size() || depth > kLuaBytesMaxDepth) {
        return false;
      }
      const std::uint8_t tag = bytes[at++];
      switch (tag) {
      case static_cast<std::uint8_t>(SLuaBytesValue::EKind::Number):
        if (bytes.size() - at < 4u) {
          return false;
        }
        out.kind = SLuaBytesValue::EKind::Number;
        std::memcpy(out.raw, bytes.data() + at, 4u);
        at += 4u;
        return true;
      case static_cast<std::uint8_t>(SLuaBytesValue::EKind::String): {
        const auto end = std::find(bytes.begin() + static_cast<std::ptrdiff_t>(at), bytes.end(), std::uint8_t{0});
        if (end == bytes.end()) {
          return false;
        }
        const auto stop = static_cast<std::size_t>(end - bytes.begin());
        out.kind = SLuaBytesValue::EKind::String;
        out.text.assign(reinterpret_cast<const char*>(bytes.data() + at), stop - at);
        at = stop + 1u;
        return true;
      }
      case static_cast<std::uint8_t>(SLuaBytesValue::EKind::Nil):
        out.kind = SLuaBytesValue::EKind::Nil;
        return true;
      case static_cast<std::uint8_t>(SLuaBytesValue::EKind::Boolean):
        if (at >= bytes.size()) {
          return false;
        }
        out.kind = SLuaBytesValue::EKind::Boolean;
        out.raw[0] = bytes[at++];
        return true;
      case static_cast<std::uint8_t>(SLuaBytesValue::EKind::Table): {
        out.kind = SLuaBytesValue::EKind::Table;
        // A key written twice: Lua keeps the last value, a reader here would take the first. `ToByteStream` never
        // writes one, so such a table is refused.
        std::unordered_set<std::string> seen;
        while (at < bytes.size() && bytes[at] != kTableEnd) {
          SLuaBytesValue key;
          SLuaBytesValue value;
          if (!Parse(bytes, at, key, depth + 1) || !Parse(bytes, at, value, depth + 1)) {
            return false;
          }
          if (std::string identity = KeyIdentity(key); !identity.empty() && !seen.insert(std::move(identity)).second) {
            return false;
          }
          out.keys.push_back(std::move(key));
          out.values.push_back(std::move(value));
        }
        if (at >= bytes.size()) {
          return false;
        }
        ++at; // the end of the table
        return true;
      }
      default:
        return false;
      }
    }
  } // namespace

  SLuaBytesValue* SLuaBytesValue::Field(
    const std::string_view key
  ) noexcept
  {
    if (kind != EKind::Table) {
      return nullptr;
    }
    for (std::size_t i = 0; i < keys.size(); ++i) {
      if (keys[i].IsString(key)) {
        return &values[i];
      }
    }
    return nullptr;
  }

  bool SetTableNumber(
    const std::span<const std::uint8_t> bytes,
    const std::string_view key,
    const float value,
    std::vector<std::uint8_t>& out
  )
  {
    SLuaBytesValue table;
    if (!ParseLuaBytes(bytes, table)) {
      return false;
    }
    SLuaBytesValue* const field = table.Field(key);
    if (field == nullptr || field->kind != SLuaBytesValue::EKind::Number) {
      return false;
    }
    static_assert(sizeof(float) == sizeof(field->raw));
    std::memcpy(field->raw, &value, sizeof(float)); // as `ToByteStream` writes a number: the float's bytes
    out.clear();
    WriteLuaBytes(table, out);
    return true;
  }

  bool ParseLuaBytes(
    const std::span<const std::uint8_t> bytes,
    SLuaBytesValue& out
  )
  {
    std::size_t at = 0;
    out = SLuaBytesValue{};
    return Parse(bytes, at, out, 0) && at == bytes.size();
  }

  void WriteLuaBytes(
    const SLuaBytesValue& value,
    std::vector<std::uint8_t>& out
  )
  {
    out.push_back(static_cast<std::uint8_t>(value.kind));
    switch (value.kind) {
    case SLuaBytesValue::EKind::Number:
      out.insert(out.end(), value.raw, value.raw + 4);
      return;
    case SLuaBytesValue::EKind::String:
      out.insert(out.end(), value.text.begin(), value.text.end());
      out.push_back(0u);
      return;
    case SLuaBytesValue::EKind::Nil:
      return;
    case SLuaBytesValue::EKind::Boolean:
      out.push_back(value.raw[0]);
      return;
    case SLuaBytesValue::EKind::Table:
      for (std::size_t i = 0; i < value.keys.size(); ++i) {
        WriteLuaBytes(value.keys[i], out);
        WriteLuaBytes(value.values[i], out);
      }
      out.push_back(kTableEnd);
      return;
    }
  }

  namespace
  {
    /**
     * A number's value (the float `ToByteStream` wrote) as a whole number; nothing for anything else.
     */
    [[nodiscard]] std::optional<int> WholeNumber(
      const SLuaBytesValue* const value
    )
    {
      if (value == nullptr || value->kind != SLuaBytesValue::EKind::Number) {
        return std::nullopt;
      }
      float number = 0.0f;
      std::memcpy(&number, value->raw, sizeof(float));
      if (!(number >= -1.0e6f && number <= 1.0e6f) || number != static_cast<float>(static_cast<int>(number))) {
        return std::nullopt;
      }
      return static_cast<int>(number);
    }

    /**
     * A slot's `Country` (FAF's lobby script, from /country) as an upper-case code of 2 or 3 letters, else empty.
     */
    [[nodiscard]] std::string CountryOf(
      SLuaBytesValue* const options
    )
    {
      if (options == nullptr || options->kind != SLuaBytesValue::EKind::Table) {
        return {};
      }
      const SLuaBytesValue* const country = options->Field("Country");
      if (
        country == nullptr || country->kind != SLuaBytesValue::EKind::String || country->text.size() < 2u ||
        country->text.size() > 3u
      ) {
        return {};
      }
      std::string code;
      for (const char letter : country->text) {
        if ((letter < 'a' || letter > 'z') && (letter < 'A' || letter > 'Z')) {
          return {};
        }
        code.push_back(static_cast<char>(letter >= 'a' ? letter - 'a' + 'A' : letter));
      }
      return code;
    }

    /**
     * A player's `OwnerID` (lobby.lua keeps peer ids as strings); nothing when it isn't a uid.
     */
    [[nodiscard]] std::optional<std::int32_t> OwnerOf(
      SLuaBytesValue* const options
    )
    {
      if (options == nullptr || options->kind != SLuaBytesValue::EKind::Table) {
        return std::nullopt;
      }
      SLuaBytesValue* const owner = options->Field("OwnerID");
      if (owner != nullptr && owner->kind == SLuaBytesValue::EKind::String) {
        if (
          owner->text.empty() || owner->text.size() > 10u ||
          owner->text.find_first_not_of("0123456789") != std::string::npos
        ) {
          return std::nullopt;
        }
        const long long uid = std::stoll(owner->text);
        return uid > 0 && uid <= 0x7fffffffLL ? std::optional<std::int32_t>(static_cast<std::int32_t>(uid))
                                              : std::nullopt;
      }
      if (const std::optional<int> uid = WholeNumber(owner); uid && *uid > 0) {
        return *uid;
      }
      return std::nullopt;
    }
  } // namespace

  SLobbyFacts ReadLobbyFacts(
    const std::span<const std::uint8_t> payload
  )
  {
    SLobbyFacts facts;
    SLuaBytesValue root;
    if (!ParseLuaBytes(payload, root) || root.kind != SLuaBytesValue::EKind::Table) {
      return facts;
    }
    const SLuaBytesValue* const type = root.Field("Type");
    if (type == nullptr || type->kind != SLuaBytesValue::EKind::String) {
      return facts;
    }
    if (type->IsString("PlayerOptions")) {
      SLuaBytesValue* const options = root.Field("Options");
      const SLuaBytesValue* const ready =
        options != nullptr && options->kind == SLuaBytesValue::EKind::Table ? options->Field("Ready") : nullptr;
      if (ready != nullptr && ready->kind == SLuaBytesValue::EKind::Boolean) {
        facts.ready = ready->raw[0] != 0u;
      }
      facts.slot = WholeNumber(root.Field("Slot"));
    } else if (type->IsString("SlotAssigned") || type->IsString("SlotMove")) {
      const std::optional<int> slot = WholeNumber(root.Field(type->IsString("SlotMove") ? "NewSlot" : "Slot"));
      if (const std::optional<std::int32_t> owner = OwnerOf(root.Field("Options")); owner && slot) {
        facts.seats.emplace_back(*owner, *slot);
      }
      if (const std::optional<std::int32_t> owner = OwnerOf(root.Field("Options")); owner) {
        if (std::string country = CountryOf(root.Field("Options")); !country.empty()) {
          facts.countries.emplace_back(*owner, std::move(country));
        }
      }
    } else if (type->IsString("GameInfo")) {
      SLuaBytesValue* const info = root.Field("GameInfo");
      SLuaBytesValue* const players =
        info != nullptr && info->kind == SLuaBytesValue::EKind::Table ? info->Field("PlayerOptions") : nullptr;
      if (players != nullptr && players->kind == SLuaBytesValue::EKind::Table) {
        for (std::size_t i = 0; i < players->keys.size(); ++i) {
          const std::optional<int> slot = WholeNumber(&players->keys[i]);
          if (const std::optional<std::int32_t> owner = OwnerOf(&players->values[i]); owner && slot) {
            facts.seats.emplace_back(*owner, *slot);
            if (std::string country = CountryOf(&players->values[i]); !country.empty()) {
              facts.countries.emplace_back(*owner, std::move(country));
            }
          }
        }
      }
    }
    return facts;
  }

  EPlayerScript LimitPlayerScript(
    std::vector<std::uint8_t>& payload
  )
  {
    // What can't be read here, a recipient's Lua may still read: it doesn't go on.
    SLuaBytesValue root;
    if (!ParseLuaBytes(payload, root) || root.kind != SLuaBytesValue::EKind::Table) {
      return EPlayerScript::Refused;
    }
    const SLuaBytesValue* const type = root.Field("Type");
    if (type == nullptr || type->kind != SLuaBytesValue::EKind::String) {
      return EPlayerScript::Refused;
    }
    // What FAF's lobby and our additions to it send from a player who isn't the host, and that changes nothing the
    // organiser set. Any other type is a request to change something, or the host's to send.
    constexpr std::array<std::string_view, 6> kPlayerTypes = {
      "PublicChat", "PrivateChat", "CPUBenchmark", "SetAvailableMods", "MissingMap", "ScfaRestoreHave"
    };
    if (std::ranges::any_of(kPlayerTypes, [&](const std::string_view one) {
      return type->IsString(one);
    })) {
      return EPlayerScript::Unchanged;
    }
    // `PlayerOptions` keeps a player's Ready; `AddPlayer` what their lobby says about them when they join.
    constexpr std::array<std::string_view, 1> kReady = {"Ready"};
    constexpr std::array<std::string_view, 15> kJoining = {
      "PlayerName",
      "OwnerID",
      "Human",
      "PlayerColor",
      "Faction",
      "PlayerClan",
      "PL",
      "NG",
      "MEAN",
      "DEV",
      "Country",
      "Version",
      "GameType",
      "Commit",
      "Ready",
    };
    const bool joining = type->IsString("AddPlayer");
    if (!joining && !type->IsString("PlayerOptions")) {
      return EPlayerScript::Refused;
    }
    const std::span<const std::string_view> allowed =
      joining ? std::span<const std::string_view>(kJoining) : std::span<const std::string_view>(kReady);
    SLuaBytesValue* const options = root.Field(joining ? "PlayerOptions" : "Options");
    if (options == nullptr || options->kind != SLuaBytesValue::EKind::Table) {
      return EPlayerScript::Refused;
    }
    SLuaBytesValue kept;
    kept.kind = SLuaBytesValue::EKind::Table;
    for (std::size_t i = 0; i < options->keys.size(); ++i) {
      if (std::ranges::any_of(allowed, [&](const std::string_view one) {
        return options->keys[i].IsString(one);
      })) {
        kept.keys.push_back(std::move(options->keys[i]));
        kept.values.push_back(std::move(options->values[i]));
      }
    }
    const bool changed = kept.keys.size() != options->keys.size();
    *options = std::move(kept);
    if (options->keys.empty()) {
      return EPlayerScript::Refused;
    }
    if (!changed) {
      return EPlayerScript::Unchanged;
    }
    payload.clear();
    WriteLuaBytes(root, payload);
    return EPlayerScript::Rewritten;
  }

  bool PinGameOptions(
    std::vector<std::uint8_t>& payload,
    const SPinnedOptions& pinned
  )
  {
    if (pinned.empty()) {
      return false;
    }
    SLuaBytesValue root;
    if (!ParseLuaBytes(payload, root) || root.kind != SLuaBytesValue::EKind::Table) {
      return false;
    }
    const SLuaBytesValue* const type = root.Field("Type");
    SLuaBytesValue* options = nullptr;
    bool everyKey = false;
    if (type != nullptr && type->IsString("GameOptions")) {
      options = root.Field("Options");
    } else if (type != nullptr && type->IsString("GameInfo")) {
      if (SLuaBytesValue* const info = root.Field("GameInfo"); info != nullptr) {
        options = info->Field("GameOptions");
        everyKey = true;
      }
    }
    if (options == nullptr || options->kind != SLuaBytesValue::EKind::Table) {
      return false;
    }

    bool changed = false;
    std::vector<std::uint8_t> written;
    for (const auto& [key, bytes] : pinned) {
      SLuaBytesValue wanted;
      if (!ParseLuaBytes(bytes, wanted)) {
        continue;
      }
      if (SLuaBytesValue* const have = options->Field(key); have != nullptr) {
        written.clear();
        WriteLuaBytes(*have, written);
        if (written != bytes) {
          *have = std::move(wanted);
          changed = true;
        }
      } else if (everyKey) {
        SLuaBytesValue name;
        name.kind = SLuaBytesValue::EKind::String;
        name.text = key;
        options->keys.push_back(std::move(name));
        options->values.push_back(std::move(wanted));
        changed = true;
      }
    }
    if (changed) {
      payload.clear();
      WriteLuaBytes(root, payload);
    }
    return changed;
  }
} // namespace scfa::server

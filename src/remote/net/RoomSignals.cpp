// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "remote/net/RoomSignals.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <utility>

#include "remote/net/Datagram.h"

// Added in our engine implementation, server mode: see RoomSignals.h.

namespace scfa::remote::net
{
  namespace
  {
    void WriteText(
      ByteWriter& writer,
      const std::string& text
    )
    {
      writer.Varint(text.size());
      writer.Bytes(reinterpret_cast<const std::uint8_t*>(text.data()), text.size());
    }

    [[nodiscard]] bool ReadText(
      ByteReader& reader,
      const std::size_t limit,
      std::string& out
    )
    {
      const std::uint64_t size = reader.Varint();
      if (!reader.Ok() || size > limit) {
        return false;
      }
      const std::uint8_t* const bytes = reader.Bytes(static_cast<std::size_t>(size));
      if (bytes == nullptr && size != 0u) {
        return false;
      }
      out.assign(reinterpret_cast<const char*>(bytes), static_cast<std::size_t>(size));
      return reader.Ok();
    }
  } // namespace

  std::vector<std::uint8_t> EncodeRoomSignal(
    const SRoomSignal& signal
  )
  {
    std::vector<std::uint8_t> message;
    ByteWriter writer(message);
    writer.Byte(std::to_underlying(signal.kind));
    writer.Byte(signal.flags);
    writer.Varint(static_cast<std::uint64_t>(signal.uid < 0 ? 0 : signal.uid));
    WriteText(
      writer, signal.name.size() <= kLobbySignalMaxName ? signal.name : signal.name.substr(0, kLobbySignalMaxName)
    );
    WriteText(
      writer, signal.text.size() <= kLobbySignalMaxText ? signal.text : signal.text.substr(0, kLobbySignalMaxText)
    );
    return message;
  }

  bool DecodeRoomSignal(
    const std::span<const std::uint8_t> message,
    SRoomSignal& out
  )
  {
    ByteReader reader(message.data(), message.size());
    const std::uint8_t kind = reader.Byte();
    out.flags = reader.Byte();
    const std::uint64_t uid = reader.Varint();
    if (
      !reader.Ok() || kind < std::to_underlying(ERoomSignal::Host) || kind > std::to_underlying(ERoomSignal::Handoff) ||
      uid > 0x7FFFFFFFu
    ) {
      return false;
    }
    out.kind = static_cast<ERoomSignal>(kind);
    out.uid = static_cast<std::int32_t>(uid);
    return ReadText(reader, kLobbySignalMaxName, out.name) && ReadText(reader, kLobbySignalMaxText, out.text) &&
      reader.AtEnd();
  }

  std::vector<std::uint8_t> EncodeLaunchRequest(
    const std::span<const std::uint8_t> configuration
  )
  {
    std::vector<std::uint8_t> message;
    message.reserve(1u + configuration.size());
    message.push_back(kLobbyLaunchRequest);
    message.insert(message.end(), configuration.begin(), configuration.end());
    return message;
  }

  bool IsLaunchRequest(
    const std::span<const std::uint8_t> message,
    std::span<const std::uint8_t>& configuration
  )
  {
    if (message.size() < 2u || message[0] != kLobbyLaunchRequest) {
      return false;
    }
    configuration = message.subspan(1);
    return true;
  }

  std::vector<std::uint8_t> EncodeMapPick(
    const std::string_view scenario
  )
  {
    std::vector<std::uint8_t> message;
    message.reserve(1u + scenario.size());
    message.push_back(kLobbyMapPick);
    message.insert(message.end(), scenario.begin(), scenario.end());
    return message;
  }

  bool IsMapPick(
    const std::span<const std::uint8_t> message,
    std::string& scenario
  )
  {
    if (message.size() < 2u || message[0] != kLobbyMapPick || message.size() - 1u > kLobbySignalMaxText) {
      return false;
    }
    scenario.assign(message.begin() + 1, message.end());
    return true;
  }

  bool ChangesLobbySetup(
    const std::string_view type,
    const std::span<const std::string> options
  )
  {
    constexpr std::array<std::string_view, 11> kAlways = {
      "SetColor",
      "SlotAssigned",
      "SlotMove",
      "SwapPlayers",
      "ClearSlot",
      "SlotClosed",
      "SlotClosedSpawnMex",
      "ConvertPlayerToObserver",
      "ConvertObserverToPlayer",
      "ModsChanged",
      "AutoTeams"
    };
    if (type == "GameOptions" || type == "PlayerOptions") {
      // `BadMap` says whether the player has the map: their game sends it when the map's download ends.
      return std::ranges::any_of(options, [game = type == "GameOptions"](const std::string& key) {
        return game ? key != "Title" : key != "Ready" && key != "BadMap";
      });
    }
    return std::ranges::find(kAlways, type) != kAlways.end();
  }

  std::vector<std::uint8_t> EncodeSetupChange()
  {
    return {kLobbySetupChange};
  }

  bool IsSetupChange(
    const std::span<const std::uint8_t> message
  )
  {
    return message.size() == 1u && message[0] == kLobbySetupChange;
  }

  std::string MapFolderOf(
    const std::string_view scenario
  )
  {
    constexpr std::string_view kMaps = "/maps/";
    constexpr std::string_view kScenario = "_scenario.lua";
    const auto same = [](const std::string_view text, const std::string_view lower) {
      return std::ranges::equal(text, lower, [](const char a, const char b) {
        return std::tolower(static_cast<unsigned char>(a)) == b;
      });
    };
    if (scenario.size() <= kMaps.size() + kScenario.size() || !same(scenario.substr(0, kMaps.size()), kMaps)) {
      return {};
    }
    const std::string_view path = scenario.substr(kMaps.size());
    const std::size_t slash = path.find('/');
    if (slash == std::string_view::npos) {
      return {};
    }
    const std::string_view folder = path.substr(0, slash);
    const std::string_view file = path.substr(slash + 1);
    if (
      folder.empty() || folder == "." || folder == ".." || file.size() <= kScenario.size() ||
      path.find_first_of(std::string_view("\\:\0", 3)) != std::string_view::npos ||
      file.find('/') != std::string_view::npos || !same(file.substr(file.size() - kScenario.size()), kScenario)
    ) {
      return {};
    }
    return std::string(folder);
  }
} // namespace scfa::remote::net

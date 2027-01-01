// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "platform/linux/DrmConnectors.h"

#include <algorithm>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <system_error>
#include <vector>

#include "platform/Edid.h"

namespace platform::window
{
  using scfa::view::Connection;

  namespace
  {
    struct Connected
    {
      Connection connection = Connection::Unknown;
      Edid edid;
    };

    [[nodiscard]] std::vector<Connected> ConnectedDisplays(
      const std::filesystem::path& folder
    )
    {
      std::vector<Connected> found;
      std::error_code error;
      for (std::filesystem::directory_iterator entry(folder, error), end; !error && entry != end;
           entry.increment(error)) {
        std::string status;
        std::ifstream(entry->path() / "status") >> status;
        if (status != "connected") {
          continue;
        }
        std::ifstream file(entry->path() / "edid", std::ios::binary);
        const std::vector<std::uint8_t> bytes{std::istreambuf_iterator<char>(file), {}};
        found.push_back({ConnectionOf(entry->path().filename().string()), ReadEdid(bytes).value_or(Edid{})});
      }
      return found;
    }
  } // namespace

  Connection ConnectionOf(
    const std::string_view connector
  ) noexcept
  {
    const std::string_view kind = connector.substr(connector.find('-') + 1); // behind the card's number
    if (kind.starts_with("eDP") || kind.starts_with("LVDS") || kind.starts_with("DSI")) {
      return Connection::BuiltIn;
    }
    return kind.starts_with("DP-") ? Connection::DisplayPort : Connection::Unknown;
  }

  void AddFromConnectors(
    const std::filesystem::path& folder,
    scfa::view::DisplayRecord& display
  )
  {
    std::vector<Connected> found = ConnectedDisplays(folder);
    if (found.size() > 1) {
      // X11 writes the inches behind it, and a compositor of Wayland may write the maker before it.
      const auto isNamed = [&](const Connected& one) {
        return !one.edid.name.empty() && display.name.contains(one.edid.name);
      };
      // The panels of many laptops have no name. A display that is none of the named ones is such a panel.
      const bool named = std::ranges::any_of(found, isNamed);
      std::erase_if(found, [&](const Connected& one) {
        return named ? !isNamed(one) : !one.edid.name.empty();
      });
    }
    if (found.empty()) {
      return;
    }
    display.connection = found.front().connection;
    for (const Connected& one : found) { // two displays of one name
      if (one.connection != display.connection) {
        display.connection = Connection::Unknown;
      }
    }
    if (!found.front().edid.name.empty() || found.front().edid.millimetres != scfa::view::Extent{}) {
      display.millimetres = found.front().edid.millimetres;
    }
  }
} // namespace platform::window

// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: the FAF servers and the game's sign-in
// folder (FafServers.h).

#include "update/FafServers.h"

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <system_error>

#include "platform/EnvNames.h"
#include "platform/PlatformDefines.h"
#include "update/Utf8Path.h"

namespace scfa::update
{
  namespace
  {
    constexpr FafServer kServers[] = {
      {"main",
       "main",
       "FAF",
       "https://hydra.faforever.com",
       "https://api.faforever.com",
       "https://user.faforever.com",
       "https://content.faforever.com",
       "https://replay.faforever.com",
       "https://direct.faforever.com",
       "wss://chat.faforever.com",
       "https://scfare-master.draiget.dev",
       "game.token",
       "game.account"},
      {"test",
       "test",
       "FAF test server",
       "https://hydra.faforever.xyz",
       "https://api.faforever.xyz",
       "https://user.faforever.xyz",
       "https://content.faforever.xyz",
       "https://replay.faforever.xyz",
       "https://direct.faforever.xyz",
       "wss://chat.faforever.xyz",
       "https://scfare-master.draiget.dev",
       "game-test.token",
       "game-test.account"},
      {"main-ru",
       "main",
       "FAF via Russia",
       "https://hydra.ru.faforever.com",
       "https://api.ru.faforever.com",
       "https://user.ru.faforever.com",
       "https://content.ru.faforever.com",
       "https://replay.ru.faforever.com",
       "https://direct.ru.faforever.com",
       "wss://chat.ru.faforever.com",
       "https://scfare-master-ru.draiget.dev",
       "game.token",
       "game.account"},
      {"test-ru",
       "test",
       "FAF test server via Russia",
       "https://hydra.ru.faforever.xyz",
       "https://api.ru.faforever.xyz",
       "https://user.ru.faforever.xyz",
       "https://content.ru.faforever.xyz",
       "https://replay.ru.faforever.xyz",
       "https://direct.ru.faforever.xyz",
       "wss://chat.ru.faforever.xyz",
       "https://scfare-master-ru.draiget.dev",
       "game-test.token",
       "game-test.account"},
    };

    std::string Setting(
      const char* const name
    )
    {
      const char* const value = std::getenv(name);
      return value != nullptr ? value : "";
    }
  } // namespace

  std::span<const FafServer> FafServers() noexcept
  {
    return kServers;
  }

  const FafServer& FafServerNamed(
    const std::string_view name
  ) noexcept
  {
    for (const FafServer& server : kServers) {
      if (name == server.name) {
        return server;
      }
    }
    return kServers[0];
  }

  std::string ContentUrlOn(
    const FafServer& server,
    const std::string& url
  )
  {
    for (const FafServer& other : kServers) {
      const std::string from = std::string(other.content) + "/";
      if (std::string_view(other.base) == server.base && url.starts_with(from)) {
        return std::string(server.content) + "/" + url.substr(from.size());
      }
    }
    return url;
  }

  std::string ServiceUrlOn(
    const FafServer& server,
    const std::string& url
  )
  {
    // ".faforever.com" or ".ru.faforever.com": what follows the service's name in an entry's addresses.
    const auto zoneOf = [](const FafServer& entry) {
      return std::string_view(entry.content).substr(std::string_view("https://content").size());
    };
    const std::size_t scheme = url.find("://");
    if (scheme == std::string::npos) {
      return url;
    }
    const std::size_t from = scheme + 3;
    const std::size_t end = std::min(url.find_first_of(":/?#", from), url.size());
    const std::string_view host = std::string_view(url).substr(from, end - from);
    const std::size_t dot = host.find('.');
    if (dot == 0 || dot == std::string_view::npos) {
      return url;
    }
    for (const FafServer& other : kServers) {
      if (std::string_view(other.base) == server.base && host.substr(dot) == zoneOf(other)) {
        return url.substr(0, from + dot) + std::string(zoneOf(server)) + url.substr(end);
      }
    }
    return url;
  }

  std::string ReadServerChoice(
    const std::filesystem::path& dataFolder
  )
  {
    std::ifstream in(dataFolder / "server.txt", std::ios::binary);
    std::string name;
    std::getline(in, name);
    while (!name.empty() && (name.back() == '\r' || name.back() == ' ')) {
      name.pop_back();
    }
    return name.empty() ? std::string("main") : name;
  }

  std::filesystem::path GameDataFolder()
  {
    std::filesystem::path base;
    for (const char* name : {"LOCALAPPDATA", "XDG_DATA_HOME"}) {
      if (std::filesystem::path folder = moho::PathFromEnv(name); !folder.empty()) {
        base = std::move(folder);
        break;
      }
    }
    if (base.empty()) {
      const std::filesystem::path home = moho::PathFromEnv("HOME");
      base = (home.empty() ? std::filesystem::path(".") : home) / ".local" / "share";
    }
    const std::filesystem::path folder = base / "scfa-re" / "online";
    const std::filesystem::path old = base / "faf-re" / "online";
    std::error_code error;
    if (!std::filesystem::exists(folder, error) && std::filesystem::is_directory(old, error)) {
      std::filesystem::create_directories(folder.parent_path(), error);
      std::filesystem::rename(old, folder, error);
      if (error) {
        return old;
      }
    }
    return folder;
  }

  std::filesystem::path GameCacheFolder()
  {
#if SCFA_PLATFORM_ANDROID // a phone's storage fills up; a desktop has no system that would empty this folder
    static const std::filesystem::path folder = CacheFolderIn(moho::PathFromEnv("XDG_CACHE_HOME"), GameDataFolder());
    return folder;
#else
    return GameDataFolder();
#endif
  }

  std::filesystem::path CacheFolderIn(
    const std::filesystem::path& cache,
    const std::filesystem::path& data
  )
  {
    if (cache.empty()) {
      return data;
    }
    const std::filesystem::path folder = cache / "scfa-re" / "online";
    for (const char* name : {"gamefiles", "map_generator", "partial", "replays", "thumbnails"}) {
      std::error_code error;
      if (!std::filesystem::is_directory(data / name, error)) {
        continue;
      }
      std::filesystem::create_directories(folder, error);
      std::filesystem::rename(data / name, folder / name, error);
      if (error) {
        // It is in the cache already, or can't go there: it can be had again.
        std::filesystem::remove_all(data / name, error);
      }
    }
    return folder;
  }

  scfa::online::FafEndpoints GameEndpoints(
    const FafServer& server
  )
  {
    scfa::online::FafEndpoints endpoints;
    endpoints.oauthUrl = server.oauth;
    endpoints.apiUrl = server.api;
    if (const std::string oauth = Setting(SCFA_ENV("ONLINE_OAUTH")); !oauth.empty()) {
      endpoints.oauthUrl = oauth;
    }
    if (const std::string api = Setting(SCFA_ENV("ONLINE_API")); !api.empty()) {
      endpoints.apiUrl = api;
    }
    endpoints.scopes = "openid offline public_profile lobby";
    endpoints.tokenDescription = "scfa-re game login";
    endpoints.approveWho = "the game";
    return endpoints;
  }
} // namespace scfa::update

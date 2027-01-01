// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (issue #1355): the download from Steam against the live servers, which the tests
// (tests/setup/SteamPipeTests.cpp) replace with stand-ins:
//
//   list <app>                         the app's depots and the content servers, without an account
//   get <app> <folder> [connections]   a free app's files, without an account (1007: Steam's own runtime)
//   manifest <file>                    a manifest kept by a Steam client (its depotcache folder)

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string>

#include "steampipe/Game.h"
#include "update/Utf8Path.h"

namespace
{
  int Failed(
    const std::string& why
  )
  {
    std::fprintf(stderr, "error: %s\n", why.c_str());
    return 1;
  }

  int ShowManifest(
    const std::string& path
  )
  {
    std::ifstream in(moho::PathFromUtf8(path), std::ios::binary);
    const std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const auto manifest = scfa::steam::ReadManifest(bytes, {});
    if (!manifest) {
      return Failed(manifest.error());
    }
    std::uint64_t size = 0;
    std::size_t chunks = 0;
    for (const auto& file : manifest->files) {
      size += file.size;
      chunks += file.chunks.size();
    }
    std::printf(
      "depot %u, manifest %llu: %zu files, %zu parts, %llu bytes\n",
      manifest->depot,
      static_cast<unsigned long long>(manifest->id),
      manifest->files.size(),
      chunks,
      static_cast<unsigned long long>(size)
    );
    return 0;
  }
} // namespace

int main(
  const int argc,
  char** const argv
)
{
  const std::string what = argc > 1 ? argv[1] : "";
  if (what == "manifest" && argc == 3) {
    return ShowManifest(argv[2]);
  }
  if (!(what == "list" && argc == 3) && !(what == "get" && (argc == 4 || argc == 5))) {
    return Failed("scfa-steam-probe list <app> | get <app> <folder> [connections] | manifest <file>");
  }
  const auto app = static_cast<std::uint32_t>(std::strtoul(argv[2], nullptr, 10));
  scfa::steam::Session session;
  if (const auto connected = session.Connect(); !connected) {
    return Failed(connected.error().detail);
  }
  if (const auto signedIn = session.LogOn(nullptr); !signedIn) {
    return Failed(signedIn.error().detail);
  }
  if (what == "list") {
    const auto depots = session.Depots(app);
    if (!depots) {
      return Failed(depots.error().detail);
    }
    for (const auto& depot : *depots) {
      std::printf(
        "depot %u: manifest %llu, %llu bytes %s\n",
        depot.id,
        static_cast<unsigned long long>(depot.manifest),
        static_cast<unsigned long long>(depot.size),
        depot.language.c_str()
      );
      const auto key = session.KeyOf(app, depot.id);
      std::printf("  key: %s\n", key ? "given" : key.error().detail.c_str());
    }
    const auto servers = session.ContentServers(app);
    if (!servers) {
      return Failed(servers.error().detail);
    }
    for (const auto& server : *servers) {
      std::printf("%s\n", server.c_str());
    }
    return 0;
  }
  const auto plan = scfa::steam::PlanGame(session, app, {});
  session.Close();
  if (!plan) {
    return Failed(plan.error().detail);
  }
  std::printf("%zu files, %llu bytes\n", plan->files.size(), static_cast<unsigned long long>(plan->size));
  const auto start = std::chrono::steady_clock::now();
  scfa::steam::Watch watch;
  if (argc == 5) {
    watch.connections = static_cast<unsigned>(std::atoi(argv[4]));
  }
  const auto done = scfa::steam::DownloadGame(*plan, moho::PathFromUtf8(argv[3]), watch);
  if (!done) {
    return Failed(done.error().detail);
  }
  std::printf("done in %.1f s\n", std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count());
  return 0;
}

// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (issue #1355): Forged Alliance's files from Steam, for a player who owns the game
// there and has it on no computer at hand: scfa-re-setup (tools/setup) and the Android app's first start use it. Steam
// gives a depot's key only to an account that owns the game.

#include <atomic>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

#include "steampipe/Content.h"
#include "steampipe/Failure.h"
#include "steampipe/Session.h"

namespace scfa::steam
{
  /**
   * Supreme Commander: Forged Alliance on Steam.
   */
  inline constexpr std::uint32_t kForgedAlliance = 9420;

  /**
   * Which of a game's files to take.
   */
  struct Choice
  {
    /**
     * Steam's name of the player's language ("german"): its texts, and speech where the game has it. English always
     * comes too, as the game falls back to it.
     */
    std::string language = "english";
    /**
     * The folders at the game's top to take, in lowercase; empty: everything.
     */
    std::vector<std::string> folders;
  };

  /**
   * A file to have, and the depot it comes from.
   */
  struct PlannedFile
  {
    ManifestFile file;
    std::size_t depot = 0; ///< into Plan::depots
  };

  struct PlannedDepot
  {
    std::uint32_t id = 0;
    DepotKey key{};
  };

  /**
   * What to download, and from where. It needs no connection to Steam any more.
   */
  struct Plan
  {
    std::vector<PlannedDepot> depots;
    std::vector<PlannedFile> files;
    std::vector<std::string> servers; ///< "https://host", the best first
    std::uint64_t size = 0;           ///< of all files
  };

  struct Progress
  {
    std::uint64_t done = 0; ///< bytes of the files in place, those found on disk too
    std::uint64_t total = 0;
    bool checking = false; ///< still looking at what an earlier download left
  };

  struct Watch
  {
    /**
     * Called a few times a second from the thread that called DownloadGame.
     */
    std::function<void(const Progress&)> progress;
    const std::atomic<bool>* stop = nullptr;
    /**
     * Bytes of the disk to leave free.
     */
    std::uint64_t keepFree = 256ULL << 20;
    unsigned connections = 16;
    /**
     * How often a part of a file is asked for before the download gives up, over all servers.
     */
    int tries = 10;
    /**
     * The wait after the first failure; each further one doubles it, up to 30 times this.
     */
    std::chrono::milliseconds firstWait{500};
  };

  /**
   * The files of `app` in `choice`, from a connection that is signed in.
   */
  [[nodiscard]] std::expected<Plan, Failure>
  PlanGame(Session& session, std::uint32_t app, const Choice& choice, const std::atomic<bool>* stop = nullptr);

  /**
   * Adds a depot's files to `plan` as `choice` wants them. A path that is there already, in any case, is replaced, as
   * Steam lays a language's depot over the game's; folders keep the spelling they came with first.
   */
  void AddDepot(Plan& plan, const PlannedDepot& depot, Manifest manifest, const Choice& choice);

  /**
   * Brings `folder` to `plan`. What is there already is checked part by part and kept where it is right, so a download
   * that broke off goes on, and one that is whole is only checked. Every part's SHA-1 is checked before it is written.
   */
  [[nodiscard]] std::expected<void, Failure>
  DownloadGame(const Plan& plan, const std::filesystem::path& folder, const Watch& watch);
} // namespace scfa::steam

// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

/**
 * Added in our engine implementation: a download that survives the network. The launcher's downloads (FAF's game
 * files, this engine's updates, maps, mods, replays) go into a part file that keeps what came. A failed name
 * lookup (DNS), a refused or reset connection, a link that went quiet, or a busy server (5xx, 429) is tried again
 * after a wait that grows (2, 4, 8, 16 s, then every 30 s), and each new try asks only for the rest (an HTTP Range
 * request). A server that answers the whole file anyway starts the part over. The part stays when the download
 * gives up, so the next check goes on from it.
 */

#include <atomic>
#include <chrono>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <string>

#include "platform/Http.h"

namespace moho
{
  /**
   * What a download says while it runs, and how it is stopped. Every member is optional.
   */
  struct DownloadWatch
  {
    /**
     * The bytes of the whole file so far: what the part held when it went on, and what came since.
     */
    std::atomic<std::uint64_t>* received = nullptr;
    /**
     * The whole file's size, once an answer said it; else 0.
     */
    std::atomic<std::uint64_t>* total = nullptr;
    /**
     * Set from another thread: the download ends at its next read or within 100 ms of a wait ("stopped").
     */
    const std::atomic<bool>* stop = nullptr;
    /**
     * Before each wait: why the last try failed and when the next one goes. Once a try brings bytes again: an empty
     * text.
     */
    std::function<void(const std::string& why, std::chrono::steady_clock::time_point next)> waiting;
    /**
     * The HTTP status of a refusal that ended the download (a 403 or 410 of FAF's content server: the file's download
     * permission ran out), else left as it was.
     */
    long* refusal = nullptr;
  };

  /**
   * How patient a download is.
   */
  struct DownloadPolicy
  {
    /**
     * A read that brings nothing for this long fails the try (a link that went dead without a word).
     */
    int idleTimeoutMs = 30000;
    /**
     * Tries in a row that bring no byte before the download gives up.
     */
    int quietTries = 8;
    std::chrono::milliseconds firstWait{2000};
    std::chrono::milliseconds longestWait{30000};
    /**
     * More bytes than this end the download, whatever the server sends or says; 0: as many as come.
     */
    std::uint64_t most = 0;
  };

  /**
   * Downloads `call` (a GET) into `part`, going on from what `part` holds. `identity` names what is downloaded (its
   * checksum, else its link) and is kept beside the part (`part` + ".id"): a part of something else starts over.
   */
  [[nodiscard]] std::expected<void, std::string> DOWNLOAD_ToPart(
    platform::http::Call call,
    const std::filesystem::path& part,
    const std::string& identity,
    const DownloadWatch& watch,
    const DownloadPolicy& policy = {}
  );

  /**
   * Removes `part` and the identity kept beside it.
   */
  void DOWNLOAD_DropPart(const std::filesystem::path& part);
} // namespace moho

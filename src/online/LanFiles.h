// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation: the map and the sim mods of a LAN game from the computer of its host
// (docs/playing/LAN_FILES.md). The host packs each into one archive and gives it with Share to phone's server
// (PhoneShare.h); this is what the other side asks for it and how it looks at what came. Everything here comes from
// another computer, so each size, count, name and kind of file has its limit before anything is written.

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "online/ModInfo.h"
#include "online/OwnNetworks.h"
#include "online/Zip.h"

namespace scfa::online
{
  /**
   * The most a map or mod may be, packed and unpacked.
   */
  inline constexpr std::uint64_t kLanMostBytes = 512ull * 1024 * 1024;
  /**
   * Its files and the folders they are in.
   */
  inline constexpr std::size_t kLanMostFiles = 20000;
  /**
   * The bytes of a file's path in it, its folder's name included: Windows takes 260 with everything before that.
   */
  inline constexpr std::size_t kLanMostPath = 240;
  /**
   * How much larger than its files an archive can be: the headers and names of so many.
   */
  inline constexpr std::uint64_t kLanArchiveMore = 16ull * 1024 * 1024;
  /**
   * How much of a mod's name goes through the lobby, in bytes (Text in lanshare.lua).
   */
  inline constexpr std::size_t kLanNameBytes = 200;

  enum class LanKind
  {
    Map,
    Mod,
  };

  /**
   * Whether an IPv4 address in dots is on a local network: in 10/8, 172.16/12, 192.168/16, 169.254/16 or 127/8, or in
   * the network of one of this computer's own addresses, `own`. A home network can have a range of the internet's, and
   * so do programs that join computers to a network of their own (Radmin VPN: 26/8).
   */
  [[nodiscard]] bool OnLocalNetwork(std::string_view address, std::span<const OwnNetwork> own);

  /**
   * The same with this computer's networks as they were at most ten seconds ago.
   */
  [[nodiscard]] bool OnLocalNetwork(std::string_view address);

  /**
   * Whether a file of a map or mod goes over the network: only kinds that the game reads from one, no program.
   */
  [[nodiscard]] bool LanFileKind(std::string_view name);

  /**
   * The one folder that `entries` are in, or why they are not taken: nothing or too much, a file twice (in any case),
   * outside that folder or with a name that no file here should have, one whose kind doesn't belong there, compiled Lua
   * (a crafted chunk can run native code, lua_AllowPrecompiledChunks), or not a map's (`folder`, in any case, with its
   * scenario file) or a mod's (with its mod_info.lua and no other one: the game reads each it finds, at any depth, as a
   * mod, and one with the same uid in the first one's place). `folder` is empty for a mod. The host asks it too, before
   * it offers them.
   */
  [[nodiscard]] std::expected<std::string, std::string>
  CheckLanFiles(const std::vector<ZipEntry>& entries, LanKind kind, const std::string& folder);

  /**
   * A size for the lobby's messages, whose numbers are floats: KiB, rounded up. In bytes every size over 16 MB would
   * arrive as another one.
   */
  [[nodiscard]] std::uint32_t LanKib(std::uint64_t bytes);
  /**
   * The bytes of such a size from another player; 0 for what is none, or more than a map or mod may be.
   */
  [[nodiscard]] std::uint64_t LanBytes(double kib);

  /**
   * What this computer lacks, and for a mod what the player agreed to.
   */
  struct LanWanted
  {
    LanKind kind = LanKind::Map;
    std::string name;       ///< the map's folder, or the mod's uid
    std::string title;      ///< the mod's name in the question, kLanNameBytes of it; for the player
    std::uint64_t most = 0; ///< its files' bytes, as the host said
  };

  struct LanContent
  {
    std::string root; ///< the one folder they are in
    std::vector<ZipEntry> entries;
    std::string modInfo; ///< the text of the mod's mod_info.lua that was read
  };

  /**
   * The files of the archive that a host gave, or why they aren't what was wanted, also once `stop` is set.
   */
  [[nodiscard]] std::expected<LanContent, std::string>
  OpenLanArchive(const std::string& zip, const LanWanted& wanted, const std::atomic<bool>* stop = nullptr);

  /**
   * A file that a host gives: where it is, and its size there.
   */
  struct LanFile
  {
    std::string url;
    std::uint64_t size = 0;
  };

  /**
   * Asks the share at `address`:`port` with its `key` for the file `name` (LocalSend's prepare-download). Waits for the
   * whole answer, some seconds at most and until `stop` is set, so for a thread of its own. Follows no redirect: the
   * host doesn't choose another computer.
   */
  [[nodiscard]] std::expected<LanFile, std::string> AskForLanFile(
    const std::string& address,
    std::uint16_t port,
    const std::string& key,
    const std::string& name,
    const std::atomic<bool>* stop = nullptr
  );
} // namespace scfa::online

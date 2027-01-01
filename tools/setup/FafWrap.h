// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// scfa-faf-wrap decides which game FAF's Java client starts (docs/network/LEGACY_GPGNET.md). The client's setting
// "Command Line Format for Executable" puts it in front of the game's command line:
//
//   "C:\ProgramData\FAForever\bin_x64\scfa-faf-wrap.exe" %s
//
// so it gets FAF's exe and the game's arguments. A game or replay that the engine beside it plays goes to that engine,
// anything else to FAF's exe unchanged. The client goes on writing and patching FAF's exe; the engine is never touched.

#include <expected>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace scfa::fafwrap
{
  /**
   * Names an engine exe to start in place of the one beside the wrapper (tests, a build of one's own).
   */
  inline constexpr char kEngineEnv[] = "SCFA_FAF_WRAP_ENGINE";

  /**
   * What an engine's version resource says (src/moho/app/MohoVersion.rc).
   */
  struct EngineFacts
  {
    std::string mods;      ///< ScfaLegacyGpgNet: the featured mods it takes from the client, comma-separated
    int oldestVersion = 0; ///< FafOldestGameVersion: the oldest FAF game version it plays
    int latestVersion = 0; ///< FafGameVersion: the newest one whose engine patches it has
  };

  /**
   * Reads an engine's facts; nothing when the file has none.
   */
  using ReadEngine = std::function<std::optional<EngineFacts>(const std::filesystem::path& engine)>;

  /**
   * What the wrapper starts.
   */
  struct Plan
  {
    std::filesystem::path exe;
    std::vector<std::string> args;
    bool engine = false; ///< the engine beside the wrapper, not FAF's exe
    std::string reason;  ///< why, for the log
  };

  /**
   * Picks the game for one start. `args` is the wrapper's command line without its own name: FAF's exe, then the game's
   * arguments. `engine` is the engine's exe.
   */
  [[nodiscard]] std::expected<Plan, std::string>
  Decide(const std::vector<std::string>& args, const std::filesystem::path& engine, const ReadEngine& read);

  /**
   * The first of the comma-separated `mods` whose init file `init` is: named init_<mod>.lua, or with the bytes of the
   * init_<mod>.lua beside it (the client copies the featured mod's file to init.lua). Empty when it is none of them.
   */
  [[nodiscard]] std::string ModOfInit(const std::filesystem::path& init, std::string_view mods);

  /**
   * The arguments for the log, without what names a player: the country, the clan and the replay's file or address.
   */
  [[nodiscard]] std::string LogArgs(const std::vector<std::string>& args);
} // namespace scfa::fafwrap

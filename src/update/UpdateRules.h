// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation: the updater's decisions (moho/app/LauncherUpdates.cpp) and the startup check of
// how the game was started (moho/app/OutsideLaunch.cpp) as functions of their inputs alone, so
// tests/online/UpdateRulesTests.cpp covers them without a network, a Lua state or an installed game.

#include <expected>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "online/Json.h"

namespace moho
{
  /**
   * This engine's releases on GitHub, newest first. Fixed, so nothing outside the game can point it elsewhere.
   */
  inline constexpr const char* kReleasesUrl = "https://api.github.com/repos/Draiget/scfa-re/releases?per_page=20";

  /**
   * "2026.11.016" and "2026.11.016-nightly": a build of a release itself, which installs others over it.
   */
  [[nodiscard]] bool IsReleaseVersion(std::string_view version);

  /**
   * Whether release `a` came out before release `b`; a nightly comes before the release of its number.
   */
  [[nodiscard]] bool IsOlderRelease(std::string_view a, std::string_view b);

  /**
   * Whether the staged release `tag` is of no use to the `running` build: both are releases, and it isn't newer.
   */
  [[nodiscard]] bool IsStaleStage(std::string_view tag, std::string_view running);

  /**
   * Where release files may come from: this engine's release downloads on GitHub, and nowhere else.
   */
  [[nodiscard]] bool AllowedReleaseUrl(std::string_view url);

  /**
   * release.json's entry with `field` == `value`: its file name and SHA-256 (lowercase).
   */
  [[nodiscard]] std::expected<std::pair<std::string, std::string>, std::string>
  ManifestFile(const scfa::online::JsonNode& manifest, const std::string& field, const std::string& value);

  /**
   * release.json's tag when one of its game files (an entry that is neither a package nor a setup) has SHA-256 `sha256`
   * (hex, any case), else why not. By content, not by name: a launcher may start the exe under another name.
   */
  [[nodiscard]] std::expected<std::string, std::string>
  ReleaseListsFile(const std::string& manifestText, std::string_view sha256);

  /**
   * What startup knows about how the game was started (moho/app/OutsideLaunch.cpp).
   */
  struct OutsideLaunchFacts
  {
    bool handoff = false;       ///< `/scfahandoff`: a launcher hands the game its sign-in and the game to play
    bool gpgnet = false;        ///< `/gpgnet`: the FAF client's ICE adapter runs the lobby over GPGNet (legacy)
    bool nativeNet = false;     ///< `/nativenet`: the game's own network
    bool serverSession = false; ///< `/connectserver`: a game on our server, which takes over startup
    bool rejoin = false;        ///< `/rejoin`: back to a match after a crash (issue #275)
    bool testBuild = false;     ///< a build for the multiplayer test rigs (SCFA_EXTERNAL_LAUNCH_LINK)
    std::expected<std::string, std::string> release = std::unexpected(std::string()); ///< tag, or why not a release
  };

  /**
   * Why the game won't start as it was started, or nothing. A start with `/gpgnet` (the legacy launch through the FAF
   * client's ICE adapter) is taken for any featured mod and any build, but never together with a handoff, `/nativenet`,
   * `/rejoin` or `/connectserver`.
   */
  [[nodiscard]] std::optional<std::string> OutsideLaunchRefusal(const OutsideLaunchFacts& facts);

  /**
   * Added in our engine implementation (issue #712): whether FAF's client started the game, from the real command line
   * `args`: an allowed legacy launch, or `/nobugreport` (every start by FAF's client) or `/replay`, without the
   * switches the in-game launcher's own restarts add.
   */
  [[nodiscard]] bool StartedByFafClient(bool legacyLaunchAllowed, const std::vector<std::string>& args);

  /**
   * The switch the game's own restarts pass on while FAF's client can be signed in beside it: a restart drops the
   * replay that said so (OnlineLauncher.cpp RestartOnInit, LauncherUpdates.cpp).
   */
  inline constexpr const char* kBesideFafClientArg = "/scfa_beside_faf_client";

  /**
   * Whether FAF's client can be signed in to FAF beside this game, from the same command line: it started the game, and
   * for a match, a replay or a map, or it did so before the game restarted itself (kBesideFafClientArg). Its offline
   * game without a map starts from its sign-in screen, before it has a session, with the switches of a start by hand
   * (README.md, "Install by hand").
   */
  [[nodiscard]] bool FafClientMayBeSignedIn(bool legacyLaunchAllowed, const std::vector<std::string>& args);
} // namespace moho

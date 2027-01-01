// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (in-game launcher plan, .plans/ingame-launcher, WP4-WP5): the in-game launcher's
// online service in the game client. FAF's sign-in and lobby (scfa_online) and a match the launcher starts inside the
// running game: its switches as runtime launch values (CFG_SetLaunchArgs), the launcher link side (GameLink), the
// replay relay, and the way back to the launcher when the match ends. Nothing here runs, and nothing goes to the
// network, until the launcher's Lua calls one of its functions (FafOnline_*), so a game another launcher started
// behaves as it always did.

#include <atomic>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <string>
#include <vector>

#include "online/LanFiles.h"
#include "online/ReturnPlan.h"

namespace moho
{
  /**
   * The service's step on the main thread, each frame: the lobby's messages, a match's start and end.
   */
  void ONLINE_Frame();

  /**
   * For ExitApplication. While a match the in-game launcher started runs, quitting ends that match and brings the
   * player back to the launcher instead: in launcher mode a finished game never quits.
   */
  [[nodiscard]] bool ONLINE_CanReturnToLauncher();
  [[nodiscard]] bool ONLINE_ReturnToLauncherInsteadOfQuitting();

  /**
   * Whether the launcher keeps the server game that runs, so that the player can come back to it later.
   */
  [[nodiscard]] bool ONLINE_ServerMatchKept();

  /**
   * Ends the service (its threads, the lobby connection), before launcher link goes at the program's end.
   */
  void ONLINE_Shutdown();

  /**
   * After ONLINE_Shutdown, once the window is gone: waits for a request or a viewer that takes its time to end.
   */
  void ONLINE_JoinThreads();

  /**
   * Ends the sharing to phones and the download of the app for them (LauncherPhoneShare.cpp). Not on Android.
   */
  void PHONESHARE_Shutdown();

  /**
   * The lobby of a game on a game server is on another map now (its scenario file): when this player hosts that server,
   * the master server's list shows the new map from its next renewal on.
   */
  void ONLINE_HostedMapChanged(const std::string& scenario);

  // For the way back to a match (PeerReturn.cpp).

  /**
   * What the launcher's FAF connection knows of `match`; `keyThere` is left to the caller.
   */
  [[nodiscard]] scfa::online::ReturnFacts ONLINE_ReturnFacts(const scfa::online::RunningMatch& match);
  /**
   * Asks FAF for `match` back and for its ICE servers; ONLINE_Frame then starts the way back.
   */
  [[nodiscard]] std::expected<void, std::string> ONLINE_BeginReturn(const scfa::online::RunningMatch& match);
  /**
   * The match is no longer returned to: its file, its key and what the launcher noted of it go.
   */
  void ONLINE_ForgetReturn(const scfa::online::RunningMatch& match);
  /**
   * PEERRETURN_SetupFailed's.
   */
  [[nodiscard]] bool ONLINE_ReturnFailed(const std::string& why);

  // For the launcher's replays and mods (LauncherLibrary.cpp).

  /**
   * Where the launcher keeps its files: %LOCALAPPDATA%, $XDG_DATA_HOME or ~/.local/share, then scfa-re/online
   * (scfa-re/online before 2026-12-08, moved over).
   */
  [[nodiscard]] std::filesystem::path ONLINE_DataFolder();
  /**
   * Where it keeps what it can download or make again: the app's cache on Android, else ONLINE_DataFolder().
   */
  [[nodiscard]] std::filesystem::path ONLINE_CacheFolder();
  /**
   * FAF's API (https://api.faforever.com, the test server's, or a test stack's).
   */
  [[nodiscard]] std::string ONLINE_ApiBase();
  /**
   * The chosen FAF server's content server (mods, map pictures): https://content.faforever.com or the test one.
   */
  [[nodiscard]] std::string ONLINE_ContentBase();
  /**
   * A link to FAF's content server as the chosen server's addresses reach it (scfa::update::ContentUrlOn).
   */
  [[nodiscard]] std::string ONLINE_ContentUrl(const std::string& url);
  /**
   * A link to any of FAF's services, the same way (scfa::update::ServiceUrlOn).
   */
  [[nodiscard]] std::string ONLINE_ServiceUrl(const std::string& url);
  /**
   * Whether FAF is reached through its relay in Russia, not at its usual addresses.
   */
  [[nodiscard]] bool ONLINE_ThroughRelay();
  /**
   * The chosen FAF server's replay host: https://replay.faforever.com or the test one.
   */
  [[nodiscard]] std::string ONLINE_ReplayBase();
  /**
   * The chosen FAF server's website, whose news the launcher shows: https://direct.faforever.com or the test one.
   */
  [[nodiscard]] std::string ONLINE_WebsiteBase();
  /**
   * The player's FAF access token, refreshed when near its end; for a worker thread. The error when not signed in.
   */
  [[nodiscard]] std::expected<std::string, std::string> ONLINE_AccessToken();
  /**
   * The FAF init file the game runs on (its folder is FAF's bin folder); empty when it isn't on FAF's files.
   */
  [[nodiscard]] std::filesystem::path ONLINE_InitFile();
  /**
   * That file, and while the game runs on a replay's own game files also the one it goes back to.
   */
  [[nodiscard]] std::vector<std::filesystem::path> ONLINE_InitFiles();

  /**
   * Mounts the maps that are in the app's cache (Android, FetchedFiles.h), which FAF's init file doesn't know.
   */
  void LIBRARY_MountFetchedMaps();

  /**
   * At the start, after the init file: the maps and mods an earlier version put where no start looks for them, back
   * among the player's and mounted (fetched::BringBack). Not with a FAF client's vault, which never had that fault.
   */
  void LIBRARY_BringBackVault();

  /**
   * At the start, after LIBRARY_BringBackVault: the player's replays and saved games from the folders that earlier
   * versions named in the game's language (fetched::BringSaves).
   */
  void LIBRARY_BringBackSaves();

  /**
   * Stops the library's downloads and searches (LauncherLibrary.cpp), before the service they sign in with goes.
   */
  void LIBRARY_Shutdown();

  /**
   * A library job (LauncherLibrary.cpp) as LIBRARY_PollJob finds it.
   */
  struct LibraryJobState
  {
    bool done = false;   ///< finished: `failed` says how
    bool failed = false; ///< then `message` says why
    std::uint64_t received = 0;
    std::uint64_t total = 0; ///< 0: not known (yet)
    std::string message;     ///< done: a map's folder; failed: why
    std::string waiting;     ///< a download waiting for the network: why
    std::string step;        ///< a generated map's job: "java", "generator" or "making"
  };

  /**
   * The folder the player's maps are in, the downloaded and generated ones among them.
   */
  [[nodiscard]] std::filesystem::path LIBRARY_MapsFolder();
  /**
   * Whether the game's file system has a map in the folder `folder`: a <name>_scenario.lua in /maps/<folder>.
   */
  [[nodiscard]] bool LIBRARY_HasMap(const std::string& folder);
  /**
   * Starts getting the map `folder` as FAF's client does before a game: a generated map (neroxis_map_generator_...) is
   * made by FAF's map generator.
   */
  [[nodiscard]] std::expected<int, std::string> LIBRARY_FetchMap(const std::string& folder);

  /**
   * A map or sim mod of a LAN game, and where its host gives it (online/LanFiles.h).
   */
  struct LanFetch
  {
    scfa::online::LanWanted wanted;
    std::string address; ///< the host's, as the lobby's own link has it
    std::uint16_t port = 0;
    std::string key;
    std::string file; ///< the share's name for it
  };

  /**
   * Starts getting it, installed beside what the player has and usable at once: a job as LIBRARY_FetchMap's.
   */
  [[nodiscard]] std::expected<int, std::string> LIBRARY_FetchFromHost(const LanFetch& fetch);
  /**
   * A map or mod packed for the other players of a LAN game.
   */
  struct LanArchive
  {
    std::uint64_t packed = 0;   ///< the archive's bytes
    std::uint64_t unpacked = 0; ///< its files'
    std::string name;           ///< a mod's, as its mod_info.lua has it
  };

  /**
   * The map's or mod's folder packed into the file `archive`, or why the other players wouldn't take it
   * (online/LanFiles.h). Reads and packs all of it, so for a thread of its own, which `stop` ends at the next file.
   */
  [[nodiscard]] std::expected<LanArchive, std::string> LIBRARY_PackForLan(
    const std::filesystem::path& folder,
    scfa::online::LanKind kind,
    const std::filesystem::path& archive,
    const std::atomic<bool>& stop
  );
  /**
   * The replay file the game plays for `path`: the path itself, or for FAF's .fafreplay the replay stream inside it,
   * written to the launcher's downloads; the error when it can't be read.
   */
  [[nodiscard]] std::expected<std::string, std::string> LIBRARY_PlayableReplay(const std::string& path);
  /**
   * The job `id` now; on the main thread. A finished map is mounted at /maps/<folder> here, and a finished or failed
   * job is forgotten after this answer.
   */
  [[nodiscard]] LibraryJobState LIBRARY_PollJob(int id);

  /**
   * Ends the update and game files downloads (moho/app/LauncherUpdates.cpp).
   */
  void UPDATES_Shutdown();

  /**
   * The init file whose game files this game has: UTF-8 path; empty when it ran none of FAF's.
   */
  [[nodiscard]] std::string ONLINE_LoadedInitFile();

  // What goes on once the player has left the app on a phone (moho/app/BackgroundRule.h), on the main thread.

  /**
   * Whether the launcher waits for an answer the player asked for: a sign-in in the browser, a match, a server's lobby.
   */
  [[nodiscard]] bool ONLINE_Asking();
  /**
   * Whether a map, a mod or a replay is being downloaded or unpacked.
   */
  [[nodiscard]] bool LIBRARY_Downloading();
  /**
   * Whether an update or FAF's game files are being downloaded.
   */
  [[nodiscard]] bool UPDATES_Downloading();
  /**
   * Whether an update of FAF's game files is being looked for or downloaded, or waits to go into place.
   */
  [[nodiscard]] bool UPDATES_GameFilesPending();
} // namespace moho

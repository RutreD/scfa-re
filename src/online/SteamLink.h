// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

/**
 * Added in our engine implementation (issue #560): the game known to the Steam client running on the same computer, as
 * Supreme Commander: Forged Alliance (Steam app 9420). Steam then shows the player "In-Game", counts the time played,
 * and its overlay (Shift+Tab) draws over the game.
 *
 * No Steamworks library ships with the engine. It loads what the installed Steam client itself gives games: its
 * steamclient library, through the versioned ISteamClient interface (CreateInterface "SteamClient020"), and on Windows
 * Steam's overlay renderer (GameOverlayRenderer64.dll / GameOverlayRenderer.dll), which hooks the graphics device
 * created after it. Valve's steam_api does the same inside every Steam game (SteamAPI_Init): the game's app id in
 * the environment (SteamAppId, SteamGameId), a pipe to Steam and the signed-in user on it. The interface layouts are
 * Valve's public headers (ValveSoftware/source-sdk-2013 src/public/steam: isteamclient.h, isteamapps.h; the callback
 * message from the Steamworks SDK's steam_api_internal.h).
 *
 * On Linux and macOS the overlay renderer has to be preloaded when the process starts (LD_PRELOAD of
 * <Steam>/ubuntu12_64/gameoverlayrenderer.so), which a launcher does, as Steam does for its own launches; the engine
 * sets the app id and the switch of Steam's Vulkan overlay layer (ENABLE_VK_LAYER_VALVE_steam_overlay_1).
 *
 * Everything runs on the caller's thread. The steamclient and overlay libraries stay loaded until the process ends:
 * the overlay keeps hooks into the device, and steam_api never unloads them either.
 */

#include <cstdint>
#include <functional>
#include <optional>
#include <string>

namespace scfa::online
{
  /**
   * Supreme Commander: Forged Alliance on Steam (its steam_appid.txt).
   */
  inline constexpr std::uint32_t kForgedAllianceSteamAppId = 9420;

  /**
   * What the running Steam client gives games, for this process's word size.
   */
  struct SteamClientFiles
  {
    std::string clientLibrary;  ///< steamclient64.dll / steamclient.dll / steamclient.so / steamclient.dylib
    std::string overlayLibrary; ///< GameOverlayRenderer64.dll / GameOverlayRenderer.dll; empty off Windows
    std::uint32_t process = 0;  ///< the client's process id on Windows; 0 elsewhere
  };

  /**
   * The Steam client running on this computer, from what it leaves for games: on Windows the registry
   * (HKCU\Software\Valve\Steam\ActiveProcess, else the install's InstallPath and SteamPID). Another Windows
   * account's Steam is none: it refuses every pipe, and Steam's library ends the process on some refusals.
   */
  [[nodiscard]] std::optional<SteamClientFiles> FindRunningSteam();

  /**
   * Pipes one Steam process may refuse before a link stops asking it. Now and then a refusal makes Steam's library end
   * the game ("Fatal assert; application exiting", exit code 1), so an unanswering Steam isn't asked for ever.
   */
  inline constexpr int kSteamPipeTries = 3;

  class SteamLink
  {
  public:
    enum class State
    {
      Off,       ///< not connected yet, or disconnected
      NoSteam,   ///< no steamclient to load, or it gave no interface or pipe
      NoAccount, ///< Steam runs but no user is signed in
      NotOwned,  ///< the signed-in account doesn't own the game
      Connected, ///< Steam shows the player in the game
      Lost,      ///< Steam closed while connected
    };

    explicit SteamLink(std::uint32_t appId);
    ~SteamLink();

    SteamLink(const SteamLink&) = delete;
    SteamLink& operator=(const SteamLink&) = delete;

    void SetLog(std::function<void(const char*)> log);

    /**
     * The game's app id in the environment, for this process and the ones it starts (SteamAppId, SteamGameId), and with
     * the overlay, the switch of Steam's Vulkan overlay layer. Before LoadOverlay and Connect.
     */
    void PrepareEnvironment(bool overlay);

    /**
     * Loads Steam's overlay renderer unless one is in the process already (Steam started the game, or a launcher that
     * Steam's overlay is in started it). Before any graphics device; true when the overlay is in the process.
     */
    bool LoadOverlay(const SteamClientFiles& files);

    /**
     * A pipe to Steam and its signed-in user, then the account's licence for the game; Connected, or why not.
     */
    State Connect(const SteamClientFiles& files);

    /**
     * Takes what Steam sent (each frame or so): the overlay opening and closing, Steam closing (then Lost).
     */
    void Poll();

    /**
     * Gives the pipe back, so Steam no longer shows the game.
     */
    void Disconnect();

    /**
     * An interface of the connected Steam client by its version name, for this pipe and user (Steam's networking);
     * null when not connected or unknown to it. Good until the connection ends: SetBeforeRelease.
     */
    [[nodiscard]] void* Interface(const char* version);

    /**
     * Poll found that the player clicked Join on a friend's invite, or on a friend: whose (0: nobody's), its text.
     */
    void SetOnJoin(std::function<void(std::uint64_t person, std::string text)> onJoin);

    /**
     * Called just before the pipe and user are given back, when Steam closes or on Disconnect.
     */
    void SetBeforeRelease(std::function<void()> beforeRelease);

    [[nodiscard]] State GetState() const
    {
      return state_;
    }
    /**
     * True once this Steam process refused kSteamPipeTries pipes: Connect no longer asks it, only a new one.
     */
    [[nodiscard]] bool GaveUpOn(
      const SteamClientFiles& files
    ) const
    {
      return files.process != 0 && files.process == refusingProcess_ && refusedPipes_ >= kSteamPipeTries;
    }
    [[nodiscard]] bool OverlayLoaded() const
    {
      return overlayLoaded_;
    }
    /**
     * Whether the player has the overlay open now (Steam's GameOverlayActivated).
     */
    [[nodiscard]] bool OverlayOpen() const
    {
      return overlayOpen_;
    }

  private:
    void Log(const std::string& line) const;
    bool LoadClient(const std::string& path);

    std::uint32_t appId_;
    std::function<void(const char*)> log_;
    std::function<void()> beforeRelease_;
    std::function<void(std::uint64_t, std::string)> onJoin_;
    State state_ = State::Off;
    bool overlayLoaded_ = false;
    bool overlayOpen_ = false;

    std::string clientPath_;
    void* clientModule_ = nullptr;
    void* client_ = nullptr; ///< ISteamClient020
    void* getCallback_ = nullptr;
    void* freeCallback_ = nullptr;
    std::uint32_t refusingProcess_ = 0; ///< the Steam process refusedPipes_ counts for
    int refusedPipes_ = 0;
    std::int32_t pipe_ = 0;
    std::int32_t user_ = 0;
  };

  /**
   * A state's name for the log: "off", "no Steam", ...
   */
  [[nodiscard]] const char* SteamStateName(SteamLink::State state);
} // namespace scfa::online

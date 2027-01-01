// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

/**
 * Added in our engine implementation (issue #561): the launcher's game shown on the player's Discord profile, and
 * friends joining it from there. It talks to the Discord app running on the same computer through Discord's local
 * RPC: frames of an 8-byte header (opcode and length, little-endian 32-bit each) and a JSON body, over the pipe or
 * socket named discord-ipc-0 to -9 (platform/LocalSocket.h). Discord's archived reference library
 * (discord/discord-rpc) speaks the same: a handshake with the application id, SET_ACTIVITY, SUBSCRIBE to
 * ACTIVITY_JOIN and ACTIVITY_JOIN_REQUEST, and SEND_ACTIVITY_JOIN_INVITE to let a friend who asked in.
 *
 * Nothing runs until Start(). With no Discord app running it tries again now and then, from half a second up to a
 * minute apart, and costs nothing else. One thread of its own does every read and write.
 */

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace scfa::online
{
  /**
   * What Discord shows under the player's name; empty fields are left out.
   */
  struct DiscordActivity
  {
    std::string state;          ///< the line under details: "Hosting", "Waiting", "Playing"
    std::string details;        ///< "faf | Friday night 4v4"
    std::int64_t startTime = 0; ///< seconds since 1970 UTC: Discord counts the time since; 0 shows none
    std::string largeImage;     ///< an art asset's name in the Discord application
    std::string largeText;
    std::string smallImage;
    std::string smallText;
    std::string partyId; ///< the game; with a size Discord shows "(2 of 8)"
    int partySize = 0;
    int partyMax = 0;
    std::string joinSecret; ///< empty: no Join button

    bool operator==(const DiscordActivity&) const = default;
  };

  /**
   * FAF's Discord application, the one FAF's Java client shows its games under (its application.yml).
   */
  inline constexpr const char* kFafDiscordApplicationId = "464069837237518357";

  /**
   * Where the Discord app listens on this platform, in the order to try them.
   */
  [[nodiscard]] std::vector<std::string> DiscordAddresses();

  /**
   * One frame of Discord's local RPC: opcode, length (little-endian 32-bit each), the JSON body.
   */
  [[nodiscard]] std::string DiscordFrame(std::uint32_t opcode, const std::string& json);

  /**
   * The SET_ACTIVITY command; no activity clears what the player shows.
   */
  [[nodiscard]] std::string
  DiscordActivityCommand(const std::optional<DiscordActivity>& activity, unsigned long pid, const std::string& nonce);

  /**
   * The join secret for a FAF game, as FAF's Java client writes it ({"gameId":<uid>}), so its players can join too.
   */
  [[nodiscard]] std::string DiscordJoinSecret(const std::string& gameUid);

  /**
   * The FAF game a join secret names (its uid's digits); nothing for a secret of another form.
   */
  [[nodiscard]] std::optional<std::string> DiscordJoinGame(const std::string& secret);

  class DiscordPresence
  {
  public:
    enum class State
    {
      Off,       ///< not started, or stopped
      Looking,   ///< no Discord app answered yet; tried again later
      Connected, ///< Discord said READY
    };

    /**
     * `addresses` empty: DiscordAddresses().
     */
    explicit DiscordPresence(std::string applicationId, std::vector<std::string> addresses = {});
    ~DiscordPresence();

    DiscordPresence(const DiscordPresence&) = delete;
    DiscordPresence& operator=(const DiscordPresence&) = delete;

    void SetLog(std::function<void(const char*)> log);

    void Start();
    /**
     * Clears what the player shows (when connected) and ends the thread.
     */
    void Stop();

    /**
     * What to show; nothing clears it. Sent when it changes, and again after Discord comes back.
     */
    void SetActivity(std::optional<DiscordActivity> activity);

    /**
     * Whether friends may join through Discord: then Discord's Join clicks come in (TakeJoinSecrets) and a friend's
     * "Ask to Join" is let in at once, as FAF's Java client does; off, asks are turned down and nothing comes in.
     */
    void SetAcceptJoins(bool accept);

    /**
     * The join secrets of Join clicks since the last call, oldest first.
     */
    [[nodiscard]] std::vector<std::string> TakeJoinSecrets();

    [[nodiscard]] State GetState() const;
    /**
     * The Discord user READY named; empty before.
     */
    [[nodiscard]] std::string UserName() const;

  private:
    void Run();

    std::string applicationId_;
    std::vector<std::string> addresses_;
    std::function<void(const char*)> log_;

    mutable std::mutex lock_;
    std::optional<DiscordActivity> wanted_;
    bool acceptJoins_ = false;
    std::vector<std::string> joins_;
    State state_ = State::Off;
    std::string userName_;

    std::atomic<bool> stop_{false};
    std::thread worker_;
  };
} // namespace scfa::online

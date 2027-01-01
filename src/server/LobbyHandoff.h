// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Added in our engine implementation, dedicated server (issue #854): a server that runs a lobby alone
// (`--lobby-only`) hands its players over to a game server. The host's launch, once checked, is written to a file and
// its players are held here. The operator starts a game server with that file and gives each player's place there
// (`handoff`), or says why there is none (`handoff_failed`). The lobby goes on in the meantime.
//
// Pure logic: the caller sends the messages and says what time it is.

namespace scfa::server
{
  class CLobbyHandoff
  {
  public:
    /**
     * How long an operator has to come up with a game server: one may have to be made first.
     */
    static constexpr double kWaitSeconds = 600.0;
    /**
     * How long the players have to leave for the game server, once told where it is.
     */
    static constexpr double kLeaveSeconds = 30.0;

    enum class EState : std::uint8_t
    {
      Open,    // no launch is held
      Waiting, // for the players' places
      Sent,    // the players were told
    };

    /**
     * A player's place on the game server, as its operator gives it.
     */
    struct SPlace
    {
      std::string address; // host:port
      std::string token;
    };

    [[nodiscard]] EState State() const noexcept
    {
      return mState;
    }
    /**
     * Counts the launches held, from 1: an answer to an earlier one, which was called off, isn't taken for this one.
     */
    [[nodiscard]] std::int64_t Number() const noexcept
    {
      return mNumber;
    }
    [[nodiscard]] const std::map<std::int32_t, std::optional<SPlace>>& Players() const noexcept
    {
      return mPlayers;
    }

    /**
     * Holds a checked launch of `players` with `inLobby` there. False when one is held already, or without players.
     */
    bool Hold(const std::vector<std::int32_t>& players, const std::vector<std::int32_t>& inLobby, double now);
    /**
     * Why an answer to launch `number` comes too late or too early. Empty: it is the one that waits.
     */
    [[nodiscard]] std::string NotWaiting(std::int64_t number) const;
    /**
     * A player's place for launch `number`. Empty, or why it isn't taken.
     */
    [[nodiscard]] std::string Give(std::int64_t number, std::int64_t uid, SPlace place);
    /**
     * Every player of the held launch has a place.
     */
    [[nodiscard]] bool Complete() const noexcept;
    /**
     * The players were told their places.
     */
    void Sent(double now) noexcept;
    /**
     * The held launch is off; the lobby goes on.
     */
    void Drop() noexcept;
    /**
     * Why a held launch can't go on with who is in the lobby now, or with the time that passed. Empty: it can.
     */
    [[nodiscard]] std::string OffBecause(const std::vector<std::int32_t>& inLobby, double now) const;
    /**
     * Why it can't go on once the lobby changed the game's setup: the game server was given the one before.
     */
    static constexpr std::string_view kSetupChanged = "the game's setup was changed";
    /**
     * The players were told, and each has left or had the time to: the lobby's server is done.
     */
    [[nodiscard]] bool Done(const std::vector<std::int32_t>& inLobby, double now) const;

  private:
    EState mState = EState::Open;
    std::int64_t mNumber = 0;
    std::map<std::int32_t, std::optional<SPlace>> mPlayers; // by uid
    std::vector<std::int32_t> mWasIn;                       // who was in the lobby at the launch
    double mSince = 0.0;                                    // when the state began
  };
} // namespace scfa::server

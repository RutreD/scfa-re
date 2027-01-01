// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include <memory>
#include "legacy/containers/String.h"
#include "legacy/containers/Vector.h"

// Added in our engine implementation (plan WP2.7): the launch-info half of
// `CMatchLobby::LaunchGame`, factored out so the lobby and a game server build a session's
// launch info, army order, command sources and seed with one piece of code. Who the
// participants are, and how each is given a client index and a command source, is the
// caller's (`ILaunchParticipants`): the lobby answers with its peers exactly as before, a
// server with its match roster.

namespace LuaPlus
{
  class LuaObject;
  class LuaState;
} // namespace LuaPlus

namespace moho
{
  class LaunchInfoNew;
  struct SSTICommandSource;

  /**
   * The bookkeeping `CMatchLobby::AssignClientIndex` and `CMatchLobby::AssignCommandSource` do on peers.
   */
  class ILaunchParticipants
  {
  public:
    virtual ~ILaunchParticipants() = default;

    [[nodiscard]] virtual std::int32_t LocalUid() const = 0;

    /**
     * Options for an army with no player behind it: `GetDefaultPlayerOptions` in `lobbyComm.lua`.
     */
    [[nodiscard]] virtual LuaPlus::LuaObject DefaultPlayerOptions(LuaPlus::LuaState* state);

    /**
     * Called once, just before the first player is assigned: where the lobby's original
     * `LaunchGame` began the part that cleans up its peers when it throws.
     */
    virtual void BeginAssignments() {}

    /**
     * Gives `ownerId` the next client index the first time it is named (`localIndex` for the
     * local participant); `name` is the config's name for one not known yet.
     */
    virtual void
    AssignClientIndex(std::int32_t& clientIndex, std::int32_t ownerId, const char* name, std::int32_t& localIndex) = 0;

    /**
     * `ownerId`'s command source, appending one to `commandSources` the first time.
     */
    virtual std::uint32_t AssignCommandSource(
      std::int32_t timeouts,
      std::int32_t ownerId,
      fa::vector<SSTICommandSource>& commandSources,
      std::uint32_t& localSource
    ) = 0;
  };

  /**
   * Added in our engine implementation (issue #719): a player whose game doesn't simulate. `hostUid`'s game sends its
   * orders in its own lockstep stream, so the player has a command source and an army but no lockstep client.
   */
  struct SLaunchCarried
  {
    std::int32_t uid = 0;
    std::int32_t hostUid = 0;
    /**
     * Filled by `BuildLaunchInfo`:
     */
    fa::string name;
    std::uint32_t commandSource = 0xFFu;
    std::int32_t army = -1; // -1: an observer
    // Issue #725: the client seat kept for this player, past the simulating players', should it simulate later.
    std::int32_t seat = -1;
  };

  /**
   * Added in our engine implementation (issue #719): whether a carry plan fits a game with these human `owners`: each
   * carried player is in it once and isn't the local player, and its host is in it and simulates.
   */
  [[nodiscard]] bool
  CarryPlanFits(std::span<const SLaunchCarried> carry, std::span<const std::int32_t> owners, std::int32_t localUid);

  struct SLaunchBuild
  {
    /**
     * Non-null: the launch failed before anything was assigned; the `LaunchFailed` reason.
     */
    const char* failure = nullptr;
    std::shared_ptr<LaunchInfoNew> launchInfo;
    fa::string mapName;
    std::int32_t clientCount = 0; // client indices handed out
    std::int32_t seatCount = 0;   // those, and one seat kept for each carried player (issue #725)
    std::int32_t localClientIndex = -1;
    std::uint32_t localSourceId = 0xFFu;
    std::vector<SLaunchCarried> carried; // the carry plan, with each player's source and army
  };

  /**
   * Builds a session's launch info from a lobby game config (`CMatchLobby.LaunchGame(gameConfig)`'s table) as
   * `CMatchLobby::LaunchGame` does: scenario info with the options, army order by slot, civilian armies.
   */
  [[nodiscard]] SLaunchBuild BuildLaunchInfo(
    const LuaPlus::LuaObject& gameConfig,
    ILaunchParticipants& participants,
    std::int32_t seed,
    bool isMultiplayer,
    LuaPlus::LuaState* state,
    std::span<const SLaunchCarried> carry = {}
  );

  /**
   * One participant of a roster.
   */
  struct SLaunchClient
  {
    std::int32_t uid = 0;
    fa::string name;                     // the command source takes this name
    std::int32_t clientIndex = -1;       // -1: not assigned
    std::uint32_t commandSource = 0xFFu; // 0xFF: none
  };

  /**
   * Participants from a list (a game server's match roster, a test): the same rules as the
   * lobby's peers, a participant the config names that the list lacks being added at the end.
   */
  class CLaunchRoster final : public ILaunchParticipants
  {
  public:
    CLaunchRoster(std::int32_t localUid, fa::string localName, std::vector<SLaunchClient> remotes);

    [[nodiscard]] std::int32_t LocalUid() const override
    {
      return mLocalUid;
    }
    /**
     * What `lobbyComm.lua` returns, as a roster's Lua state has no `import` to read it with.
     */
    [[nodiscard]] LuaPlus::LuaObject DefaultPlayerOptions(LuaPlus::LuaState* state) override;
    void AssignClientIndex(
      std::int32_t& clientIndex,
      std::int32_t ownerId,
      const char* name,
      std::int32_t& localIndex
    ) override;
    std::uint32_t AssignCommandSource(
      std::int32_t timeouts,
      std::int32_t ownerId,
      fa::vector<SSTICommandSource>& commandSources,
      std::uint32_t& localSource
    ) override;

    [[nodiscard]] const std::vector<SLaunchClient>& Remotes() const noexcept
    {
      return mRemotes;
    }

  private:
    [[nodiscard]] SLaunchClient* Find(std::int32_t uid) noexcept;

    std::int32_t mLocalUid;
    fa::string mLocalName;
    std::vector<SLaunchClient> mRemotes;
  };
  /**
   * The armies players and AIs can have on a map, one for each start spot: its scenario's "FFA" team.
   */
  [[nodiscard]] fa::vector<fa::string> ScenarioArmies(const LuaPlus::LuaObject& scenarioInfo);

  /**
   * The game speed a launch asks for, as `CMatchLobby::LaunchGame` reads `GameOptions.GameSpeed`.
   */
  struct SLaunchSpeed
  {
    int speed = 0;
    bool adjustable = false;
  };

  [[nodiscard]] SLaunchSpeed ReadLaunchSpeed(const LuaPlus::LuaObject& gameOptions);

  /**
   * Added in our engine implementation: a launch failure in words, for the log and the player. `failure` is
   * `SLaunchBuild::failure`.
   */
  [[nodiscard]] std::string LaunchFailureText(const char* failure, const std::string& scenarioFile, bool keysAsText);

} // namespace moho

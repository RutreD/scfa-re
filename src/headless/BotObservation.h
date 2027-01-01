// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "legacy/containers/AutoPtr.h"

// Added in our engine implementation (neural bot, milestone M1): headless's `--bot-obs`. A
// replay played with `--focus <army>` writes what that army's player had to decide on, and
// what they decided:
//
// - the view: built only from the sync packets the sim publishes for the focus army, which
//   are what a lockstep client focused on that army receives (remote/VisibilityOracle.h).
//   Another army's unit, an ally's too, arrives only as a recon blip, and is written at the
//   three levels the UI shows it: the generic icon's class (structure, land, naval, air)
//   while detected; the unit's own strategic icon and its owner once seen (intel bit 0x10,
//   `PickUnitStrategicIconTexture`); its exact blueprint while its mesh is drawn
//   (RECON_LOSNow; a structure once seen, RECON_LOSEver). Its health only while in sight
//   now. Known fakes (0x20), whose icon the UI suppresses, are left out. Other armies'
//   economies, which every client receives, are left out too.
// - the decisions: every command that army's command sources sent, decoded from the replay
//   stream with a decoder of its own (the sim's decoder hands it each message first). Orders
//   keep only the army's own units. A command is tagged with the beat it runs in, whose
//   packet first shows it: the driver publishes beat 0 before any Advance message, and each
//   Advance runs one more beat. A sample holds the commands of the beats up to its own, all
//   decoded before its packet existed, so the file is the same whatever the sim's lead.
//
// One JSON object per line: a header, then one sample every `every` beats with the commands
// sent since the last one. tools/neural-bot reads it. A sample's view already shows its own
// commands running, so the view a command was decided on is an earlier line's. An own unit's
// row ends with what its player sees of its state: its first order, how many wait, paused,
// fire state, switches, shield, fuel, missiles, cargo, heading, and the mass and energy it makes
// and uses. `shield` is the bar the UI draws, which also fills while a broken shield recharges.
// An order on a wreck, rock or tree ends with its place, "at":[x, z].
// A script order (an enhancement) carries
// its Lua table, and a sim callback its arguments when it names units of the army; the others
// are chat, pings and the UI's own bookkeeping, and may hold names. What the team shares and
// the script tells the UI (wrecks, sight, allies' economy, nuke warnings) is BotTeamView.h's.
// Nothing here writes to the sim; the sim's checksums and published state are the same with
// and without it.

namespace moho
{
  class CDecoder;
  class RRuleGameRules;
  struct CMessage;
  struct SSyncData;
} // namespace moho

namespace LuaPlus
{
  class LuaState;
}

namespace scfa
{
  class Stream;
}

namespace scfa::headless
{
  class CBotCommandRecorder;
  class CBotTeamView;

  class CBotObservation
  {
  public:
    CBotObservation(moho::RRuleGameRules& rules, int army, std::vector<std::uint32_t> sources, int every);
    ~CBotObservation();

    CBotObservation(const CBotObservation&) = delete;
    CBotObservation& operator=(const CBotObservation&) = delete;

    /**
     * Opens `path` and writes the header line. False when it can't be written.
     */
    [[nodiscard]] bool Open(const std::string& path, const std::string& replayPath);
    /**
     * Watches every message the sim's decoder receives and the team's sight from now on (both have one observer).
     */
    void Install();
    void Uninstall();

    /**
     * One published beat, on the thread that takes packets off the driver.
     */
    void OnPacket(const moho::SSyncData& packet);
    /**
     * Writes the commands not yet written and closes the file. The observer stays installed until destruction.
     */
    void Finish();

    [[nodiscard]] std::string Summary() const;

  private:
    struct SEntity
    {
      std::string blueprint;
      std::string icon; // the blueprint's strategic icon name
      bool blip = false;
      bool mobile = true;          // as the client's UserUnit::IsMobile
      bool blueprintMobile = true; // as REntityBlueprint::IsMobile, which picks the generic icon
      std::int32_t layer = 0;
      bool dead = false;
      std::int32_t visibilityMode = 0;
      std::uint32_t recon = 0;
      float x = 0.0f;
      float y = 0.0f;
      float z = 0.0f;
      float health = 0.0f;
      float maxHealth = 0.0f;
      float fraction = 1.0f;
      float workProgress = 0.0f;
      bool beingBuilt = false;
      bool busy = false;
      std::vector<std::int32_t> commands; // own units only, as the sim last published them
      std::uint32_t scriptBits = 0;
      std::int32_t fireState = 0;
      std::int32_t tacticalMissiles = 0;
      std::int32_t nukes = 0;
      float fuel = -1.0f;
      float shield = 0.0f;
      float heading = 0.0f;        // radians, 0 along +z, as the script's GetHeading
      std::uint32_t carrier = 0;   // the entity it is attached to
      std::array<float, 2> made{}; // mass and energy per second
      std::array<float, 2> used{};
      bool paused = false;
      bool repeatQueue = false;
      bool hasFocus = false;
    };

    /**
     * An order the sim published: what the first entry of a unit's queue is and where it leads.
     */
    struct SOrder
    {
      std::int32_t type = 0;
      bool onGround = false;
      float x = 0.0f;
      float z = 0.0f;
    };

    static void Observe(const moho::CMessage& message, void* context);
    void OnMessage(const moho::CMessage& message);
    void WriteSample(const moho::SSyncData& packet);
    void WriteCommands(int upToBeat, std::string& line);
    void TakeOrders(const moho::SSyncData& packet);
    void AppendOwnState(const SEntity& entity, int cargo, std::string& line) const;
    [[nodiscard]] bool TypeKnown(const SEntity& entity) const noexcept;
    [[nodiscard]] bool ContactShown(const SEntity& entity) const noexcept;
    [[nodiscard]] bool InSightNow(const SEntity& entity) const noexcept;
    [[nodiscard]] bool IconKnown(const SEntity& entity) const noexcept;
    [[nodiscard]] static const char* GenericClass(const SEntity& entity) noexcept;

    int mArmy;
    std::vector<std::uint32_t> mSources;
    int mEvery;
    std::FILE* mFile = nullptr;

    std::unordered_map<std::uint32_t, SEntity> mEntities;
    std::unordered_map<std::int32_t, SOrder> mOrders; // by command id, while the sim keeps the order
    std::string mEconomy;                             // the focus army's last economy, as JSON
    std::string mPlayableRect;                        // set when the packet changes it, written once

    std::unique_ptr<CBotCommandRecorder> mRecorder;
    std::unique_ptr<LuaPlus::LuaState> mLuaState; // the decoder's own, apart from the sim's
    fa::auto_ptr<scfa::Stream> mNoRecording;
    std::unique_ptr<moho::CDecoder> mDecoder;
    std::unique_ptr<CBotTeamView> mTeam;
    bool mInside = false;
    bool mInstalled = false;

    std::uint64_t mSamples = 0;
    std::uint64_t mOwnRows = 0;
    std::uint64_t mContactRows = 0;
    std::uint64_t mKnownContactRows = 0;
    std::uint64_t mIconContactRows = 0;
    std::uint64_t mCommandsWritten = 0;
    std::atomic<std::uint64_t> mDecodeErrors{0}; // messages this observation's decoder threw on (sim's thread)
  };
} // namespace scfa::headless

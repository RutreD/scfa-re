// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <unordered_map>
#include <utility>
#include <span>
#include <string>
#include <vector>

#include "remote/client/CommandLaneApplier.h"
#include "remote/client/EffectHosting.h"
#include "remote/client/EffectLaneApplier.h"
#include "remote/client/SyncRebuilder.h"
#include "remote/client/ViewMerge.h"
#include "remote/wire/ArmyLane.h"
#include "remote/wire/DecalSoundLanes.h"
#include "remote/wire/EntityFrame.h"

// Added in our engine implementation, server mode (plan WP11, WP12.1; research/WP11-network-client-map.md): the client
// half of a server's views, with no sim behind it. It reads the server's `GameInfo` and `View` messages
// (net/GameLinks.h), merges each view's own and team frames, rebuilds the beat's entity lanes into a fresh `SSyncData`
// (`CSyncRebuilder`) and keeps the army and grid lanes as this client holds them. The game client's network driver and
// the probe's `--rebuild` share it.

namespace moho
{
  class CHeightField;
  class HSound;
  class RRuleGameRules;
  struct SSyncData;
} // namespace moho

namespace scfa::remote::client
{
  /**
   * `GameInfo`: the map's size, the player's army (-1: none), command source, and whether the game has fog of war (as
   * the sim's beats carry it into `ren_FogOfWar`; a server without the byte means on, as every game but "none").
   */
  struct SServerGameInfo
  {
    float mapSizeX = 0.0f;
    float mapSizeZ = 0.0f;
    std::int32_t army = -1;
    std::uint32_t source = 0;
    bool fogOfWar = true;
  };

  /**
   * Reads a whole `GameInfo` message (its kind byte first).
   */
  [[nodiscard]] bool ReadGameInfo(std::span<const std::uint8_t> message, SServerGameInfo& out);

  /**
   * One `View` message, as spans into its bytes: beat, entity counts, then the five lanes.
   */
  struct SViewMessage
  {
    std::uint32_t beat = 0;
    std::uint64_t ownEntities = 0;
    std::uint64_t teamEntities = 0;
    std::span<const std::uint8_t> own;
    std::span<const std::uint8_t> team;
    std::span<const std::uint8_t> armies;
    std::span<const std::uint8_t> grids;
    std::span<const std::uint8_t> lua;
    std::span<const std::uint8_t> poses; // plan WP8.1: the sixth lane, when the server sends poses
    bool hasPoses = false;
    std::span<const std::uint8_t> effects;  // plan WP9.1 step 3: the seventh (wire/EffectLane.h); empty: no op
    std::span<const std::uint8_t> commands; // plan WP5.14: the eighth (wire/CommandLane.h); empty: no change
    bool hasCommands = false;               // the server sends command records
    std::span<const std::uint8_t> decals;   // the ninth (wire/DecalSoundLanes.h); empty: no change
    std::span<const std::uint8_t> sounds;   // the tenth; empty: no sound
    std::int32_t pausedBy = -1;             // the eleventh: who paused the game (`SSyncData::mPausedBy`), or -1
    std::int8_t ticked = -1;                // and whether the sim ticked in the beat (wire/BeatState.h); -1: not said
    std::int32_t stood = -1;                // and the beats the game has stood so far; -1: not said
    std::span<const std::uint8_t> movement; // lane 13: land movement attachments by effect op index
    std::span<const std::uint8_t> paths;    // #795, the twelfth: own units' paths (wire/PathLane.h); empty: no change
    std::uint32_t lanesSkipped = 0;         // lanes after those this build knows, skipped
  };

  /**
   * Reads a whole `View` message (its kind byte first); its lanes must end at the message's last byte. Lanes after the
   * beat-state lane, from a newer server, are skipped.
   */
  [[nodiscard]] bool ReadViewMessage(std::span<const std::uint8_t> message, SViewMessage& out);

  /**
   * One `SessionTables` message, its record as a span into its bytes.
   */
  struct STablesMessage
  {
    std::uint32_t beat = 0;
    bool reset = false;
    std::span<const std::uint8_t> record; // empty with a reset
  };

  /**
   * Reads a whole `SessionTables` message (its kind byte first).
   */
  [[nodiscard]] bool ReadTablesMessage(std::span<const std::uint8_t> message, STablesMessage& out);

  /**
   * Plan WP9.3: a client that doesn't run effects yet only keeps and counts them (`CEffectLaneApplier::SetHorizon`),
   * and can't tell when one's lifetime ends, so one no op has named for this many beats is forgotten.
   */
  inline constexpr std::uint32_t kCountedEffectBeats = 600;

  struct SServerViewStats
  {
    std::uint64_t views = 0;
    std::uint64_t applied = 0;
    std::uint64_t frameFailures = 0; // own or team frame not decoding, or not applying
    std::uint64_t armyLanes = 0;
    std::uint64_t armyFailures = 0;
    std::uint64_t gridLanes = 0;
    std::uint64_t gridFailures = 0;
    std::uint64_t blueprintsKnown = 0;
    /**
     * The server's tables by name (`ContentNames`), once taken: how many of their blueprints and meshes this client's
     * rules don't have (entities naming those aren't shown).
     */
    bool serverContent = false;
    std::uint64_t blueprintsMissing = 0;
    std::uint64_t meshesMissing = 0;
    std::string missingExamples; // the first few of those blueprints, by name
    std::uint64_t tableRecords = 0;
    std::uint64_t tableFailures = 0;
    std::uint64_t tableResets = 0;
    std::uint64_t poseLanes = 0;
    std::uint64_t poseFailures = 0; // pose lanes that didn't decode
    std::uint64_t poseBytes = 0;
    std::uint64_t effectFailures = 0; // effects lanes that didn't decode
    std::uint64_t commandBytes = 0;   // plan WP5.14: the command-records lanes
    std::uint64_t decalsAdded = 0;    // decals and sounds lanes: what they gave the beats' packets
    std::uint64_t splatsAdded = 0;
    std::uint64_t decalsRemoved = 0;
    std::uint64_t oneShots = 0;
    std::uint64_t loopStarts = 0;
    std::uint64_t decalSoundFailures = 0; // lanes that didn't decode, or named a sound or name not in the tables
  };

  class CServerViewClient
  {
  public:
    /**
     * `rules`: the client's own, from its own load of the match's map and mods; must outlive this.
     */
    CServerViewClient(moho::RRuleGameRules& rules, const SServerGameInfo& info);

    /**
     * The server's blueprint and mesh tables (a `ContentNames` message): the views' ordinals are read through their
     * names from then on, so content that differs from the server's names the same blueprints. False when they are the
     * tables already in use (a reconnect sends them again).
     */
    bool UseServerContent(moho::RRuleGameRules& rules, const wire::SContentTables& tables);

    /**
     * One view into `packet`'s entity lanes (a fresh packet: nothing else to start from), and its army and grid lanes.
     */
    bool Apply(const SViewMessage& view, moho::SSyncData& packet);

    /**
     * Queues decoding and merging of one view's own and team frames on a background thread (strict FIFO order).
     * Must be matched with `Apply` for the same beat in arrival order.
     */
    void QueueDecode(std::uint32_t beat, std::span<const std::uint8_t> own, std::span<const std::uint8_t> team);

    /**
     * Whether `beat` can be passed to `Apply` without waiting on the async decode worker (either no decoder is
     * active, the decoded result for `beat` is already queued, or the worker is completely idle).
     */
    [[nodiscard]] bool IsDecodeReady(std::uint32_t beat) const noexcept;

    /**
     * False when the system refused the decode thread: `Apply` decodes each view itself then.
     */
    [[nodiscard]] bool DecodesAhead() const noexcept
    {
      return mDecoder != nullptr;
    }

    /**
     * What the decode thread spent on the view last applied, hashes included; 0 when `Apply` decoded it itself.
     */
    [[nodiscard]] double DecodeMs() const noexcept
    {
      return mDecodeMs;
    }

    /**
     * Joins the background decode thread if running.
     */
    void StopDecoder() noexcept;
    /**
     * A `SessionTables` message (plan WP11 step 4): the sounds, names, deposits and terrain edits the views after it
     * name. A reset forgets the tables: the server sends every record again from the first.
     */
    bool ApplyTables(const STablesMessage& tables);
    /**
     * The heights this client's terrain starts from (its own load of the map): the server's terrain edits are applied
     * to a copy, which each beat's packet then carries as the sim's field would.
     */
    void SeedTerrain(
      const moho::CHeightField& heights
    )
    {
      mRebuilder->SeedTerrain(heights);
    }
    [[nodiscard]] const wire::CSessionTableReaders& Tables() const noexcept
    {
      return *mTables;
    }

    [[nodiscard]] const SServerGameInfo& Info() const noexcept
    {
      return mInfo;
    }
    [[nodiscard]] const std::vector<wire::SArmyRecord>& Armies() const noexcept
    {
      return mArmies;
    }
    [[nodiscard]] const std::vector<wire::SGridSlot>& Grids() const noexcept
    {
      return mGrids;
    }
    [[nodiscard]] const SServerViewStats& Stats() const noexcept
    {
      return mStats;
    }
    [[nodiscard]] const SRebuildStats& RebuildStats() const noexcept
    {
      return mRebuilder->Stats();
    }
    /**
     * Plan WP10.9: what the client holds, as the session was last given it (for a made-up beat).
     */
    [[nodiscard]] const CSyncRebuilder& Rebuilder() const noexcept
    {
      return *mRebuilder;
    }
    /**
     * The last merged frame shown.
     */
    [[nodiscard]] const wire::SViewFrame* Shown() const noexcept
    {
      return mRebuilder->Baseline();
    }
    [[nodiscard]] std::uint64_t BlipsLeftOut() const noexcept
    {
      return mDecoder != nullptr ? mAsyncBlipsLeftOut : mMerger.BlipsLeftOut();
    }
    /**
     * Issue #721: the hashes of the frames held after the view last applied, for the server's `ViewCheck`. The decode
     * thread, which may hold later frames by now, works them out on the beats that a server checks (`ChecksBeat`) and
     * for a whole view; none for another beat.
     */
    [[nodiscard]] std::optional<SFrameHashes> HeldHashes() const noexcept
    {
      return mDecoder != nullptr ? mAsyncHeld : std::optional<SFrameHashes>(mMerger.HeldHashes());
    }
    /**
     * Plan WP9.3: each view's effects lane, applied after its frames: entities checked against the frame shown (or the
     * one before, for an emitter placed at an entity the view removed), blueprints against the client's rules.
     */
    [[nodiscard]] const CEffectLaneApplier& Effects() const noexcept
    {
      return *mEffects;
    }
    /**
     * Plan WP5.14: each view's command-records lane, into its packet's command lists (`CWldSession::DoBeat` keeps the
     * command helpers from them, as from a lockstep sim's).
     */
    [[nodiscard]] const CCommandLaneApplier& Commands() const noexcept
    {
      return *mCommands;
    }

    /**
     * Plan WP9.3 (hosting): from now on the effects lane makes real effects (EffectHosting.h): the sim's effect classes
     * run on this client over `world`'s cameras and map, tick once each view, and their particles.
     */
    void HostEffects(moho::RRuleGameRules& rules, SEffectHostWorld world);
    /**
     * The hosted effects (`HostEffects`), or null.
     */
    [[nodiscard]] const CClientEffects* Hosted() const noexcept
    {
      return mHosted.get();
    }
    [[nodiscard]] CClientEffects* Hosted() noexcept
    {
      return mHosted.get();
    }
    /**
     * Where the hosted effects that follow an own unit place it (`CClientEffects::SetLead`).
     */
    void SetEffectLead(CClientEffects::LeadFn lead);
    /**
     * Added in our engine implementation: `applied(view, packet)` once a view's frame is in `packet`, before its
     * effects tick, so what the effects ask about own units (`SetEffectLead`) already knows that frame.
     */
    void SetFrameAppliedHandler(
      std::function<void(const SViewMessage&, const moho::SSyncData&)> applied
    )
    {
      mFrameApplied = std::move(applied);
    }

    ~CServerViewClient();

  private:
    /**
     * The decals and sounds lanes into the packet's `mAddDecals`, `mRemoveDecals` and `mAudioRequests`.
     */
    void ApplyDecalsAndSounds(const SViewMessage& view, moho::SSyncData& packet);
    /**
     * Whether the frame shown holds an entity with this id; `orRemoved`: or the one before it did.
     */
    [[nodiscard]] bool HoldsEntity(std::int32_t id, bool orRemoved) const;

    using SEffectTarget = CEffectCountTarget<
      std::function<bool(std::int32_t, bool)>,
      std::function<bool(moho::EEffectOp, const std::string&)>>;

    SServerGameInfo mInfo;
    wire::SFrameCodec mCodec{};
    std::uint64_t mContentHash = 0; // of the blueprint and mesh tables in use (the client's own at first)
    std::unique_ptr<wire::CSessionTableReaders> mTables;
    std::unique_ptr<CSyncRebuilder> mRebuilder;
    CViewFrameMerger mMerger;
    wire::SViewFrame mMerged; // each view's merged frame, written over the one shown before the last
    std::vector<wire::SArmyRecord> mArmies;
    bool mHaveArmies = false;
    std::vector<wire::SGridSlot> mGrids;
    std::vector<wire::SUnitPose> mPoses; // this view's pose lane, while it's applied
    SServerViewStats mStats;
    std::vector<std::uint32_t> mPreviousIds; // the ids of the frame shown before the view being applied
    std::unique_ptr<SEffectTarget> mEffectTarget;
    std::unique_ptr<CClientEffects> mHosted; // `HostEffects`; declared before the applier that drives it
    std::unique_ptr<CEffectLaneApplier> mEffects;
    std::unique_ptr<CCommandLaneApplier> mCommands;
    CClientEffects::LeadFn mEffectLead; // `SetEffectLead`, kept for `HostEffects`
    std::function<void(const SViewMessage&, const moho::SSyncData&)> mFrameApplied; // `SetFrameAppliedHandler`
    wire::CDecalLaneReceiver mDecals;
    /**
     * The sim's loops as this client plays them: a handle of its own for each (the user side keeps the cue in it).
     */
    std::unordered_map<std::uint32_t, moho::HSound*> mLoops;
    std::vector<std::pair<std::uint32_t, moho::HSound*>> mStoppedLoops; // freed some beats after their stop
    struct SAsyncDecoder;
    std::unique_ptr<SAsyncDecoder> mDecoder;
    bool mDecoderRefused = false;           // the system gave no thread for it: not asked for again
    std::uint64_t mAsyncBlipsLeftOut = 0;   // cached from the decode thread on the main thread
    double mDecodeMs = 0.0;                 // `DecodeMs`
    std::optional<SFrameHashes> mAsyncHeld; // `HeldHashes`, from the decode thread
  };
} // namespace scfa::remote::client

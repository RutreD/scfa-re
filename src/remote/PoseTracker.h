// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

#include "remote/AnimationTracks.h"
#include "remote/wire/PoseLane.h"

// Added in our engine implementation, server mode (plan WP8.1, research/WP8-pose-lane.md): the units' animation poses
// for a server's views. Once a beat, on the sim thread, every unit's current pose is compared bone by bone with what
// was last sent of it; a bone that moved past the tolerance (research/M0.3-changed-bones.md: 0.001 in position,
// 0.0001 in a quaternion component) or changed its flags is sent and becomes the new value. Every client that held
// the unit since holds those values, so each view's lane is that beat's changed bones of the units its client held
// last beat, and every bone of a unit new to it. The pipeline's threads read the beat's results until the next beat's
// `Refresh`.
//
// A player holds another army's unit as a blip, whose poses go as a lockstep client gets them from the army's recon
// record (`CAiReconDBImpl::RefreshBlip`): the unit's while the army sees it, and from the beat it doesn't, the last
// one it saw. The record keeps that for as long as the blip lives, also when the unit is gone. A blip whose unit the
// army never saw has none.

namespace moho
{
  class CAniActor;
  class CAniPose;
  class Entity;
  class Unit;
} // namespace moho

namespace scfa::remote::wire
{
  class CClientTables;
  class CSessionTableWriters;
} // namespace scfa::remote::wire

namespace scfa::remote
{
  struct SBlipSight;

  class CPoseTracker
  {
  public:
    CPoseTracker() = default;
    CPoseTracker(const CPoseTracker&) = delete;
    CPoseTracker& operator=(const CPoseTracker&) = delete;
    ~CPoseTracker();

    /**
     * #118: from now on the animation step tells this tracker which bones it changed (`moho::gAniPoseUpdatedHook`),
     * while they're in cache on the pose jobs' threads; `Refresh` then reads only those. One tracker per process.
     */
    void InstallHook();
    /**
     * A bone's local transform and flags as last read, to skip the ones that didn't change at all.
     */
    struct SRawBone
    {
      float transform[7]; // the `VTransform` as stored
      std::uint32_t flags;
    };

    struct SUnit;

    /**
     * Plan WP8.5: an animation a unit's animation manipulator plays, as every client holding the unit plays it
     * (`sent`, its `beatsAgo` unused: `originBeat` instead, which no client is told), and what the server keeps to
     * play it the same way.
     */
    struct STrack
    {
      wire::SPoseTrack sent;
      std::uint32_t originBeat = 0; // the tracker's beat `sent.time` is the time of
      SAnimBinding binding;
      float lastActual = 0.0f; // the manipulator's time last beat, for the step
      float lastStep = 0.0f;   // the step it took last beat, for the ramp
      // The animation's game path while `sent.name` waits for its id: the beat's new names get their ids after the
      // units are read, in unit order, so two machines give one name the same id (issue #718).
      std::string pendingName;
    };

    /**
     * What the animation hook reads and writes of one unit, during the sim's tick (the pipeline's threads never read
     * it): the bones as last read, a bit per bone whose raw value changed since, and whether the hook saw an update.
     */
    struct SHookState
    {
      std::vector<SRawBone> raw;
      std::vector<std::uint64_t> dirty;              // a bit per bone that moved past the tolerance: `pending` holds it
      std::vector<wire::SPoseBone> mirror;           // `SUnit::sent` as of the last beat (the hook's own copy)
      std::vector<wire::SPoseBone> pending;          // a marked bone's quantised value, for `Refresh`
      const void* skeleton = nullptr;                // the hook only marks a pose of this skeleton and `raw`'s size
      const moho::CAniActor* indexedUnder = nullptr; // its key in the hook's index, if any
      SUnit* owner = nullptr;                        // the unit (units keep their addresses)
      bool queued = false;                           // in this beat's list of marked units
    };

    struct SUnit
    {
      std::uint32_t id = 0;
      moho::Entity* entity = nullptr;
      moho::Unit* unit = nullptr;               // null: not a unit
      const void* skeleton = nullptr;           // the skeleton of the pose read last
      const moho::CAniActor* actor = nullptr;   // the actor read last
      std::uint8_t quietReads = 0;              // reads in a row with no enabled manipulator (past 2: not read)
      std::vector<wire::SPoseBone> sent;        // every bone as the clients that held the unit since hold it
      std::unique_ptr<SHookState> hook;         // its own address: the hook's index points at it while units move
      std::vector<std::uint16_t> changed;       // this beat's, ascending
      std::vector<wire::SPoseBone> differences; // each changed bone's step from what the clients held
      bool reset = false;                       // this beat: every client gets it whole (a new unit, or a new skeleton)
      std::uint32_t visited = 0;                // the beat (+1) `ReadAll` last listed it in
      bool dropped = false;                     // left the sim this beat; freed after the beat's read
      // Plan WP8.5, with `EnableTracks`: the animations its clients play, and a byte per bone they take from them
      // (its `sent` value is then what they held when it was covered). This beat: whether `tracks` changed, and
      // the bones whose covered byte flipped (ascending).
      std::vector<STrack> tracks;
      std::vector<std::uint8_t> covered;
      bool tracksChanged = false;
      bool namesPending = false;     // a track's `pendingName` is set
      bool tracksTimingOnly = false; // with `tracksChanged`: the same tracks, new timing
      bool stillBefore = true;       // last beat its clients' playback moved no bone (no tracks, or all at step 0)
      std::vector<std::uint16_t> flips;
    };

    /**
     * A unit as the views that see it no more saw it last.
     */
    struct SLastSeen
    {
      std::uint32_t views = 0;            // a bit per view slot
      std::vector<wire::SPoseBone> bones; // a mobile unit's: none, as it isn't drawn out of sight
      std::vector<std::uint16_t> covered; // the bones their clients played then, ascending
    };

    /**
     * A real blip whose unit some view saw.
     */
    struct SBlip
    {
      std::uint32_t id = 0;        // the sim's
      const SUnit* unit = nullptr; // null: gone
      bool mobile = false;
      std::uint32_t seeing = 0;    // the views that see the unit now, a bit per view slot
      std::vector<SLastSeen> last; // the other views that saw it, each in one of them

      /**
       * What `view` saw last of the unit, if it doesn't see it now; null when it never did.
       */
      [[nodiscard]] const SLastSeen* LastSeenBy(std::size_t view) const noexcept;
    };

    /**
     * This beat's units (as `CSharedUnitStats::Refresh` takes them: family-0 ids ascending and their entities) and
     * the changes in who sees which by its blip, on the sim thread; reads the units' poses on the sim's workers with
     * `parallel`.
     */
    void Refresh(
      std::span<const std::uint32_t> ids,
      std::span<moho::Entity* const> entities,
      std::span<const SBlipSight> sights,
      bool parallel
    );
    /**
     * The blips of this beat, by ascending id.
     */
    [[nodiscard]] std::span<const SBlip> Blips() const noexcept
    {
      return mBlips;
    }

    /**
     * Plan WP8.5 (stage B), before the first beat: the clients play the units' animations themselves. Each beat a
     * unit's animation manipulators (enabled, every bone on) become its tracks.
     */
    void EnableTracks(
      wire::CSessionTableWriters& names
    ) noexcept
    {
      mNames = &names;
    }
    [[nodiscard]] bool TracksOn() const noexcept
    {
      return mNames != nullptr;
    }
    /**
     * Since the first beat: unit-beats played from tracks, bone-beats covered, track lists sent (changes).
     */
    [[nodiscard]] std::uint64_t TotalTrackedUnits() const noexcept
    {
      return mTotalTrackedUnits;
    }
    [[nodiscard]] std::uint64_t TotalCoveredBones() const noexcept
    {
      return mTotalCoveredBones;
    }
    [[nodiscard]] std::uint64_t TotalTrackChanges() const noexcept
    {
      return mTotalTrackChanges;
    }
    /**
     * Since the first beat: enabled animation manipulators not played as tracks (manipulator-beats), by why.
     */
    [[nodiscard]] std::uint64_t TotalSkippedTracks(
      const std::size_t why
    ) const noexcept
    {
      return why < mSkippedTracks.size() ? mSkippedTracks[why].load(std::memory_order_relaxed) : 0u;
    }

    /**
     * A unit a view's client holds, or a blip of `Blips` whose unit the view sees or saw.
     */
    struct SHeldPose
    {
      std::uint32_t id = 0;    // the client's, which the lane names it by (a blip's is the view's own)
      std::uint32_t simId = 0; // the sim's
      std::uint32_t slot = 0;  // a blip's record in the view's frame builder
      bool seen = true;        // the client gets the unit's poses as they change; false: it keeps the last one seen
    };

    /**
     * The lane of view slot `view`: the units and blips of `held` (what its client holds after this beat, by ascending
     * `id`) with a pose; whole for one not in `heldBefore` (last beat's), reset this beat, seen again, or with `fresh`
     * (a client that holds nothing). `tables`: the client's, for its ids of the animations' names
     * (`wire::EncodePoseLane`).
     */
    [[nodiscard]] bool EncodeView(
      std::size_t view,
      std::span<const SHeldPose> held,
      std::span<const SHeldPose> heldBefore,
      bool fresh,
      wire::BitWriter& out,
      wire::CClientTables* tables = nullptr
    ) const;

    /**
     * Plan WP8.2's check: `held`'s bones as last sent (what a client of `view` in step holds), empty for none. From any
     * thread between `Refresh` calls.
     */
    [[nodiscard]] std::span<const wire::SPoseBone> SentPose(std::size_t view, const SHeldPose& held) const noexcept;
    /**
     * Plan WP8.5's check: its covered bones as such a client holds them (empty: none). As `SentPose`.
     */
    [[nodiscard]] std::span<const std::uint8_t> SentCovered(std::size_t view, const SHeldPose& held) const noexcept;

    /**
     * Plan WP8.2: a unit whose pose changes a client didn't get, and the beat since when.
     */
    struct SOwedPose
    {
      std::uint32_t id = 0; // `SHeldPose::id`
      std::uint32_t since = 0;
      bool still = false; // plan WP8.5: the client's playback of it moves no bone (as it last held it)
    };
    /**
     * Plan WP8.2: an owed unit this many beats old goes ahead of every camera-ordered one.
     */
    static constexpr std::uint32_t kOwedMaxBeats = 20;

    /**
     * Plan WP8.2, research/WP8.2-pose-budget.md: `EncodeView` within `budgetBytes` a beat. `priority` has a key per
     * `held` unit, lower first (the view's camera order).
     */
    [[nodiscard]] bool EncodeViewBudgeted(
      std::size_t view,
      std::span<const SHeldPose> held,
      std::span<const SHeldPose> heldBefore,
      bool fresh,
      std::size_t budgetBytes,
      std::span<const float> priority,
      std::uint32_t beat,
      std::vector<SOwedPose>& owed,
      wire::BitWriter& out,
      wire::CClientTables* tables = nullptr
    ) const;

    /**
     * Units with a pose now (counted on asking); bones changed this beat.
     */
    [[nodiscard]] std::size_t PosedUnits() const noexcept;
    [[nodiscard]] std::size_t ChangedBones() const noexcept
    {
      return mChangedBones;
    }
    /**
     * Since the first beat: bones changed, and beats.
     */
    [[nodiscard]] std::uint64_t TotalChangedBones() const noexcept
    {
      return mTotalChangedBones;
    }
    [[nodiscard]] std::uint64_t Beats() const noexcept
    {
      return mBeats;
    }
    /**
     * Since the first beat: unit-beats read from the hook's marks (the rest were read whole or skipped).
     */
    [[nodiscard]] std::uint64_t TotalHookedUnits() const noexcept
    {
      return mTotalHookedUnits;
    }

  private:
    friend struct PoseTrackerTestAccess;

    /**
     * Beats over which every unit is read whole once anyway (catches what the hook can't see).
     */
    static constexpr std::uint32_t kSweepBeats = 16;
    /**
     * A unit the hook marked: its marked bones' values move over.
     */
    static void TakeMarks(SUnit& unit);
    /**
     * A unit read from the sim: new, or this beat's share of the sweep.
     */
    static void ReadUnit(SUnit& unit);
    /**
     * Every bone of `pose` into `unit`, whole (new, or another skeleton).
     */
    static void ReadWhole(SUnit& unit, const moho::CAniPose& pose);
    /**
     * Plan WP8.5: whether playing `tracks` moves no bone (none, or every one at step 0 without a ramp).
     */
    [[nodiscard]] static bool PlaybackStill(std::span<const STrack> tracks) noexcept;
    /**
     * Plan WP8.5: whether `unit` is read with its tracks (it has some, or its actor an animation manipulator).
     */
    [[nodiscard]] bool WantsTracks(const SUnit& unit) const noexcept;
    /**
     * Plan WP8.5: `ReadUnit` with the unit's tracks: every bone read, a covered one sent only when it flips.
     */
    void ReadUnitTracks(SUnit& unit, std::uint32_t beat);
    /**
     * A unit's bones and playback in a lane entry: whole, or this beat's changes (false: nothing to send).
     */
    [[nodiscard]] bool FillPose(const SUnit& unit, bool whole, wire::SUnitPose& pose) const;

    /**
     * Where the pose of a held unit or blip comes from this beat: neither, the client gets none.
     */
    struct SPoseSource
    {
      const SUnit* unit = nullptr;     // the unit as read this beat
      const SLastSeen* last = nullptr; // a blip's unit as the view last saw it
    };
    [[nodiscard]] SPoseSource SourceOf(std::size_t view, const SHeldPose& held) const noexcept;
    /**
     * The same for `held` by ascending ids: `unitAt` starts at 0 and stays between calls.
     */
    [[nodiscard]] SPoseSource NextSourceOf(std::size_t view, const SHeldPose& held, std::size_t& unitAt) const noexcept;
    /**
     * What a client gets of a held unit or blip.
     */
    enum class ESend : std::uint8_t
    {
      Nothing,
      Drop, // it must let go of the pose it holds
      Stop, // it must stop the animations it plays of a unit it sees no more
      Pose
    };
    /**
     * `held`'s lane entry. `before`: its entry in what the client held last beat, null when it holds no pose of it
     * (or nothing at all); `owed`: the client missed changes.
     */
    [[nodiscard]] ESend FillEntry(
      const SPoseSource& source,
      const SHeldPose& held,
      const SHeldPose* before,
      bool owed,
      wire::SUnitPose& pose
    ) const;
    /**
     * `moho::gAniPoseUpdatedHook`: marks the bones of a known actor's pose that changed.
     */
    static void OnPoseUpdated(const moho::CAniActor& actor);
    /**
     * A unit leaves the hook's index (sim thread, between ticks).
     */
    void Unindex(SUnit& unit);
    /**
     * `Refresh`'s parts: who lost sight of which unit, with the poses still last beat's;
     */
    void TakeLostSights(std::span<const SBlipSight> sights);
    /**
     * this beat's units over last beat's;
     */
    void Merge(std::span<const std::uint32_t> ids, std::span<moho::Entity* const> entities);
    /**
     * who sees which unit now;
     */
    void TakeNewSights(std::span<const SBlipSight> sights);
    /**
     * then every unit's pose read.
     */
    void ReadAll(bool parallel);
    /**
     * `views` see `blip`'s unit no more: it stays as its clients hold it since last beat.
     */
    static void LoseSight(SBlip& blip, std::uint32_t views);
    [[nodiscard]] std::vector<SBlip>::iterator BlipAt(std::uint32_t id);
    [[nodiscard]] const SUnit* FindUnit(std::uint32_t id) const noexcept;

    /**
     * Ascending ids. Each unit has its own address, so a beat whose units come and go moves only pointers.
     */
    std::vector<std::unique_ptr<SUnit>> mUnits;
    std::vector<std::unique_ptr<SUnit>> mNext;
    std::vector<SBlip> mBlips;                                        // ascending ids
    std::unordered_map<const moho::CAniActor*, SHookState*> mByActor; // read by the hook during ticks
    bool mHooked = false;
    /**
     * #118: units the hook marked this tick (each once), so a beat visits only these, new units and a sweep share.
     */
    std::vector<SUnit*> mMarked; // sized to the units before each tick
    std::atomic<std::size_t> mMarkedCount{0};
    std::vector<SUnit*> mNewUnits; // made by this beat's merge
    std::vector<SUnit*> mTouched;  // last beat's units with changes, to clear
    struct SWork
    {
      SUnit* unit;
      bool marked;
    };
    std::vector<SWork> mWork;
    bool mFirstRead = true;
    std::uint64_t mTotalHookedUnits = 0;          // unit-beats whose bones came from the hook's marks
    wire::CSessionTableWriters* mNames = nullptr; // plan WP8.5: `EnableTracks`
    std::uint32_t mBeat = 0;                      // the beat of the last `Refresh` (tracks' origins count from it)
    std::atomic<std::uint64_t> mTrackedUnits{0};
    std::atomic<std::uint64_t> mCoveredBones{0};
    std::atomic<std::uint64_t> mTrackChanges{0};
    std::array<std::atomic<std::uint64_t>, 3> mSkippedTracks{}; // no frames, done (disabled on signal), masked
    std::uint64_t mTotalTrackedUnits = 0;
    std::uint64_t mTotalCoveredBones = 0;
    std::uint64_t mTotalTrackChanges = 0;
    std::size_t mChangedBones = 0;
    std::uint64_t mTotalChangedBones = 0;
    std::uint64_t mBeats = 0;
  };
} // namespace scfa::remote

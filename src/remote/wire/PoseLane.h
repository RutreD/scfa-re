// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <vector>

#include "remote/wire/BitStream.h"

// Added in our engine implementation, server mode (plan WP8.1, research/WP8-pose-lane.md): the pose lane of a server's
// view. For the units the player's client holds, their animation bones: every bone of a unit new to the client (or
// whose skeleton changed), then each beat the bones that moved past the tolerance.
//
// A bone is quantised (`QuantizeBone`): its local position in steps of 1/2048 (half of M0.3's 0.001 tolerance),
// each quaternion component in steps of 1/16384, and two flags. A whole unit's bones go as these values; a changed
// bone as its difference from the value its client holds (every client that held the unit since holds the same:
// the server's last sent), so a bone that moved a little costs a byte a component.
//
// Lane: varuint unit count; per unit, in ascending id order: varuint id step from the previous (the first from 0),
// 1 bit whole; whole: varuint bone count, then every bone in index order; else varuint bone count, then per bone a
// varuint index step from the previous (+1, the first from 0) and the bone's difference. A bone: 7 zigzag varuints
// (position x, y, z, rotation x, y, z, w), then 1 bit visible and 1 bit skip interpolation (whole: their values;
// a difference: their new values too).
//
// Plan WP8.5 (stage B, Entities 14): after a unit's whole bit (before its bones), 1 bit saying its animation playback
// follows. Playback: 1 bit
// tracks; with it, varuint track count and per track varuint name (the client's name table id of the animation's
// path), 1 bit looping, 1 bit overwrite, the animation time at its origin beat and its step a beat (exact floats), and
// varuint beats from the origin beat back from this view's; then varuint count and the bone index steps (+1, the
// first from 0) of `covered`. The client plays the tracks itself (remote/AnimationTracks.h) and takes a covered bone
// from its own playback; every other bone is the lane's value as above. Whole: the tracks and covered bones as they
// are (no playback bit: none), and the bones' values leave out the covered ones. Else: the tracks replace the
// client's when the bit is set, and `covered` lists the bones whose covered flag flips. A covered bone is held as its
// playback's quantised value each beat (visible, interpolated), so a bone that stops being covered goes as the
// difference from that.

namespace scfa::remote::wire
{
  class CClientTables; // wire/SessionTables.h

  inline constexpr float kPosePositionSteps = 2048.0f;  // per unit of local position
  inline constexpr float kPoseRotationSteps = 16384.0f; // per unit of a quaternion component

  /**
   * A quantised bone, or (in a changed unit) its difference from the client's.
   */
  struct SPoseBone
  {
    std::array<std::int32_t, 3> position{};
    std::array<std::int32_t, 4> rotation{0, 0, 0, static_cast<std::int32_t>(kPoseRotationSteps)};
    bool visible = true;
    bool skipInterp = false;

    [[nodiscard]] bool operator==(const SPoseBone&) const noexcept = default;
  };

  /**
   * A bone's local transform and flags, quantised.
   */
  [[nodiscard]] SPoseBone
  QuantizeBone(const float position[3], const float rotation[4], bool visible, bool skipInterp) noexcept;
  /**
   * The values back (the quaternion normalised).
   */
  void DequantizeBone(const SPoseBone& bone, float position[3], float rotation[4]) noexcept;

  /**
   * Plan WP8.5: one animation a unit plays, as the client plays it (remote/AnimationTracks.h).
   */
  struct SPoseTrack
  {
    std::uint32_t name = 0; // the session's id of the animation's path; a client reads its own (`CClientTables`)
    bool looping = false;
    bool overwrite = false;
    float time = 0.0f;          // the animation time at the origin beat
    float step = 0.0f;          // seconds the animation time moves a beat
    float ramp = 0.0f;          // seconds the step grows each beat for `kTrackRampBeats` (AnimationTracks.h)
    std::uint32_t beatsAgo = 0; // the origin beat, counted back from the lane's beat

    [[nodiscard]] bool operator==(const SPoseTrack&) const noexcept = default;
  };

  /**
   * Steps of a track's time (seconds), and of its step and ramp (seconds a beat), on the wire.
   */
  inline constexpr float kTrackTimeSteps = 8192.0f;
  inline constexpr float kTrackStepSteps = 65536.0f;

  /**
   * `track`'s time, step and ramp as the wire carries them (what a client decodes): the server keeps these.
   */
  void QuantizeTrackTiming(SPoseTrack& track) noexcept;

  struct SUnitPose
  {
    static constexpr std::uint32_t kMaxBones = 1024;
    static constexpr std::uint32_t kMaxTracks = 32;

    std::uint32_t id = 0;
    bool whole = false;
    std::vector<std::uint16_t> indices; // without `whole`: the bones that go, ascending
    std::vector<SPoseBone> bones;       // `whole`: every bone's values; else one difference per index
    // Plan WP8.5. `whole`: the unit's tracks and covered bones. Else: `tracks` replaces the client's with
    // `hasTracks`, and `covered` lists the bones whose covered flag flips. Ascending.
    bool hasTracks = false;
    bool timingOnly = false; // with `hasTracks`, not whole: the tracks are the client's, only their timing is new
    std::vector<SPoseTrack> tracks;
    std::vector<std::uint16_t> covered;

    [[nodiscard]] bool operator==(const SUnitPose&) const noexcept = default;
  };

  inline constexpr std::uint32_t kMaxPoseUnits = 1u << 16;

  /**
   * `units` in ascending id order; false (nothing to trust in `out`) on a malformed one. The tracks' names go by the
   * client's ids of them, which `tables` gives; null writes the tracks' own.
   */
  [[nodiscard]] bool EncodePoseLane(std::span<const SUnitPose> units, BitWriter& out, CClientTables* tables = nullptr);
  [[nodiscard]] bool DecodePoseLane(BitReader& in, std::vector<SUnitPose>& out);
} // namespace scfa::remote::wire

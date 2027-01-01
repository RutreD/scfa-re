// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "remote/wire/PoseLane.h"

#include <cmath>
#include <limits>

#include "remote/wire/SessionTables.h"

// Added in our engine implementation, server mode: see PoseLane.h.

namespace scfa::remote::wire
{
  namespace
  {
    [[nodiscard]] std::uint32_t ZigZag(
      const std::int32_t value
    ) noexcept
    {
      return (static_cast<std::uint32_t>(value) << 1) ^ static_cast<std::uint32_t>(value >> 31);
    }

    [[nodiscard]] std::int32_t UnZigZag(
      const std::uint32_t value
    ) noexcept
    {
      return static_cast<std::int32_t>(value >> 1) ^ -static_cast<std::int32_t>(value & 1u);
    }

    /**
     * `value * steps` rounded, clamped to a range a zigzag varuint holds (and NaN to 0).
     */
    [[nodiscard]] std::int32_t Quantize(
      const float value,
      const float steps
    ) noexcept
    {
      const double scaled = static_cast<double>(value) * steps;
      if (!(scaled == scaled)) {
        return 0;
      }
      constexpr double kLimit = static_cast<double>(1 << 30);
      return static_cast<std::int32_t>(std::llround(scaled < -kLimit ? -kLimit : (scaled > kLimit ? kLimit : scaled)));
    }

    void WriteBone(
      const SPoseBone& bone,
      BitWriter& out
    )
    {
      for (const std::int32_t value : bone.position) {
        out.WriteVarUint(ZigZag(value));
      }
      for (const std::int32_t value : bone.rotation) {
        out.WriteVarUint(ZigZag(value));
      }
      out.WriteBool(bone.visible);
      out.WriteBool(bone.skipInterp);
    }

    [[nodiscard]] bool ReadBone(
      BitReader& in,
      SPoseBone& bone
    )
    {
      for (std::int32_t& value : bone.position) {
        value = UnZigZag(in.ReadVarUint());
      }
      for (std::int32_t& value : bone.rotation) {
        value = UnZigZag(in.ReadVarUint());
      }
      bone.visible = in.ReadBool();
      bone.skipInterp = in.ReadBool();
      return in.Ok();
    }
    /**
     * Plan WP8.5: a unit's playback after its bones (PoseLane.h); false on a malformed one.
     */
    [[nodiscard]] bool WritePlayback(
      const SUnitPose& unit,
      BitWriter& out,
      CClientTables* const tables
    )
    {
      if (unit.tracks.size() > SUnitPose::kMaxTracks || (!unit.hasTracks && !unit.tracks.empty())) {
        return false;
      }
      const bool any = unit.hasTracks || !unit.covered.empty();
      out.WriteBool(any);
      if (!any) {
        return true;
      }
      out.WriteBool(unit.hasTracks);
      if (unit.hasTracks) {
        if (unit.whole && unit.timingOnly) {
          return false;
        }
        out.WriteBool(unit.timingOnly);
        out.WriteVarUint(static_cast<std::uint32_t>(unit.tracks.size()));
        for (const SPoseTrack& track : unit.tracks) {
          if (!unit.timingOnly) {
            out.WriteVarUint(tables != nullptr ? tables->Name(track.name) : track.name);
            out.WriteBool(track.looping);
            out.WriteBool(track.overwrite);
          }
          out.WriteVarUint(ZigZag(Quantize(track.time, kTrackTimeSteps)));
          out.WriteVarUint(ZigZag(Quantize(track.step, kTrackStepSteps)));
          out.WriteVarUint(ZigZag(Quantize(track.ramp, kTrackStepSteps)));
          out.WriteVarUint(track.beatsAgo);
        }
      }
      if (unit.covered.size() > SUnitPose::kMaxBones) {
        return false;
      }
      out.WriteVarUint(static_cast<std::uint32_t>(unit.covered.size()));
      std::uint32_t next = 0;
      for (const std::uint16_t index : unit.covered) {
        if (index < next) {
          return false;
        }
        out.WriteVarUint(index - next);
        next = static_cast<std::uint32_t>(index) + 1u;
      }
      return true;
    }

    [[nodiscard]] bool ReadPlayback(
      BitReader& in,
      SUnitPose& unit
    )
    {
      if (!in.ReadBool()) {
        return in.Ok();
      }
      unit.hasTracks = in.ReadBool();
      if (unit.hasTracks) {
        unit.timingOnly = in.ReadBool();
        const std::uint32_t count = in.ReadVarUint();
        if (!in.Ok() || count > SUnitPose::kMaxTracks || (unit.whole && unit.timingOnly)) {
          return false;
        }
        unit.tracks.resize(count);
        for (SPoseTrack& track : unit.tracks) {
          if (!unit.timingOnly) {
            track.name = in.ReadVarUint();
            track.looping = in.ReadBool();
            track.overwrite = in.ReadBool();
          }
          track.time = static_cast<float>(UnZigZag(in.ReadVarUint())) / kTrackTimeSteps;
          track.step = static_cast<float>(UnZigZag(in.ReadVarUint())) / kTrackStepSteps;
          track.ramp = static_cast<float>(UnZigZag(in.ReadVarUint())) / kTrackStepSteps;
          track.beatsAgo = in.ReadVarUint();
        }
      }
      const std::uint32_t covered = in.ReadVarUint();
      if (!in.Ok() || covered > SUnitPose::kMaxBones) {
        return false;
      }
      std::uint32_t next = 0;
      for (std::uint32_t i = 0; i < covered; ++i) {
        const std::uint32_t index = next + in.ReadVarUint();
        if (!in.Ok() || index >= SUnitPose::kMaxBones) {
          return false;
        }
        unit.covered.push_back(static_cast<std::uint16_t>(index));
        next = index + 1u;
      }
      return in.Ok();
    }
  } // namespace

  void QuantizeTrackTiming(
    SPoseTrack& track
  ) noexcept
  {
    track.time = static_cast<float>(Quantize(track.time, kTrackTimeSteps)) / kTrackTimeSteps;
    track.step = static_cast<float>(Quantize(track.step, kTrackStepSteps)) / kTrackStepSteps;
    track.ramp = static_cast<float>(Quantize(track.ramp, kTrackStepSteps)) / kTrackStepSteps;
  }

  SPoseBone QuantizeBone(
    const float position[3],
    const float rotation[4],
    const bool visible,
    const bool skipInterp
  ) noexcept
  {
    SPoseBone bone;
    for (std::size_t i = 0; i < 3; ++i) {
      bone.position[i] = Quantize(position[i], kPosePositionSteps);
    }
    for (std::size_t i = 0; i < 4; ++i) {
      bone.rotation[i] = Quantize(rotation[i], kPoseRotationSteps);
    }
    bone.visible = visible;
    bone.skipInterp = skipInterp;
    return bone;
  }

  void DequantizeBone(
    const SPoseBone& bone,
    float position[3],
    float rotation[4]
  ) noexcept
  {
    for (std::size_t i = 0; i < 3; ++i) {
      position[i] = static_cast<float>(bone.position[i]) / kPosePositionSteps;
    }
    float length = 0.0f;
    for (std::size_t i = 0; i < 4; ++i) {
      rotation[i] = static_cast<float>(bone.rotation[i]) / kPoseRotationSteps;
      length += rotation[i] * rotation[i];
    }
    if (length > 0.0f) {
      const float scale = 1.0f / std::sqrt(length);
      for (std::size_t i = 0; i < 4; ++i) {
        rotation[i] *= scale;
      }
    } else {
      rotation[0] = rotation[1] = rotation[2] = 0.0f;
      rotation[3] = 1.0f;
    }
  }

  bool EncodePoseLane(
    const std::span<const SUnitPose> units,
    BitWriter& out,
    CClientTables* const tables
  )
  {
    if (units.size() > kMaxPoseUnits) {
      return false;
    }
    out.WriteVarUint(static_cast<std::uint32_t>(units.size()));
    std::uint32_t lastId = 0;
    bool first = true;
    for (const SUnitPose& unit : units) {
      if (
        (!first && unit.id <= lastId) || unit.bones.size() > SUnitPose::kMaxBones ||
        (!unit.whole && unit.indices.size() != unit.bones.size())
      ) {
        return false;
      }
      out.WriteVarUint(first ? unit.id : unit.id - lastId);
      lastId = unit.id;
      first = false;
      out.WriteBool(unit.whole);
      if (!WritePlayback(unit, out, tables)) {
        return false;
      }
      out.WriteVarUint(static_cast<std::uint32_t>(unit.bones.size()));
      std::uint32_t next = 0; // the index a step of 0 names
      std::size_t coveredAt = 0;
      for (std::size_t i = 0; i < unit.bones.size(); ++i) {
        if (!unit.whole) {
          if (unit.indices[i] < next) {
            return false;
          }
          out.WriteVarUint(unit.indices[i] - next);
          next = static_cast<std::uint32_t>(unit.indices[i]) + 1u;
        } else {
          // Plan WP8.5: a whole unit's covered bone has no value (the client plays it).
          while (coveredAt < unit.covered.size() && unit.covered[coveredAt] < i) {
            ++coveredAt;
          }
          if (coveredAt < unit.covered.size() && unit.covered[coveredAt] == i) {
            continue;
          }
        }
        WriteBone(unit.bones[i], out);
      }
    }
    return true;
  }

  bool DecodePoseLane(
    BitReader& in,
    std::vector<SUnitPose>& out
  )
  {
    out.clear();
    const std::uint32_t count = in.ReadVarUint();
    if (!in.Ok() || count > kMaxPoseUnits) {
      return false;
    }
    out.reserve(count);
    std::uint32_t lastId = 0;
    for (std::uint32_t u = 0; u < count; ++u) {
      SUnitPose& unit = out.emplace_back();
      const std::uint32_t step = in.ReadVarUint();
      if (u != 0u && step == 0u) {
        return false;
      }
      unit.id = u == 0u ? step : lastId + step;
      if (u != 0u && unit.id <= lastId) {
        return false; // wrapped
      }
      lastId = unit.id;
      unit.whole = in.ReadBool();
      if (!ReadPlayback(in, unit)) {
        return false;
      }
      const std::uint32_t bones = in.ReadVarUint();
      if (!in.Ok() || bones > SUnitPose::kMaxBones) {
        return false;
      }
      unit.bones.resize(bones);
      std::uint32_t next = 0;
      std::size_t coveredAt = 0;
      for (std::uint32_t b = 0; b < bones; ++b) {
        if (!unit.whole) {
          const std::uint32_t index = next + in.ReadVarUint();
          if (!in.Ok() || index >= SUnitPose::kMaxBones) {
            return false;
          }
          unit.indices.push_back(static_cast<std::uint16_t>(index));
          next = index + 1u;
        } else {
          while (coveredAt < unit.covered.size() && unit.covered[coveredAt] < b) {
            ++coveredAt;
          }
          if (coveredAt < unit.covered.size() && unit.covered[coveredAt] == b) {
            unit.bones[b] = SPoseBone{}; // covered: no value on the wire
            continue;
          }
        }
        if (!ReadBone(in, unit.bones[b])) {
          return false;
        }
      }
    }
    return in.Ok();
  }
} // namespace scfa::remote::wire

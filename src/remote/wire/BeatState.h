// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>
#include <span>
#include <vector>

#include "remote/net/Datagram.h"
#include "remote/wire/EffectLane.h"

// Added in our engine implementation, server mode: the eleventh lane of a `View` message, the beat's state. A plain
// running beat sends none, except in a whole view of a game that has stood before. Otherwise: a varint, who paused the
// game (the command source + 1, 0 for nobody), then a varint of bits, bit 0 set when the sim ticked in the beat (a beat
// stepped by hand while the game is paused ticks; a beat after the game is over doesn't, though nobody paused), then a
// varint, the beats of the game so far in which the sim did not tick (the beat less the sim's tick). A server from
// before the bits sends the first varint alone, and only while the game is paused; one from before the count sends two.
// A client from before either reads what it knows and leaves the rest.

namespace scfa::remote::wire
{
  struct SBeatState
  {
    std::int32_t pausedBy = -1; // the command source that paused the game, or -1
    std::int8_t ticked = -1;    // 1: the sim ticked in the beat, 0: it didn't, -1: the server doesn't say
    std::int32_t stood = -1;    // beats so far in which the sim didn't tick (beat - sim tick), -1: not said

    [[nodiscard]] bool operator==(const SBeatState& other) const noexcept = default;
  };

  /**
   * Appends the lane's bytes: nothing for a beat nobody paused that ticked, unless it goes in a whole view (`fresh`,
   * whose client may have just joined) and the game has stood before. A negative `stood` isn't written.
   */
  inline void WriteBeatState(
    const std::int32_t pausedBy,
    const bool ticked,
    const std::int32_t stood,
    const bool fresh,
    std::vector<std::uint8_t>& out
  )
  {
    if (pausedBy < 0 && ticked && !(fresh && stood > 0)) {
      return;
    }
    net::ByteWriter writer(out);
    writer.Varint(pausedBy < 0 ? 0u : static_cast<std::uint64_t>(pausedBy) + 1u);
    writer.Varint(ticked ? 1u : 0u);
    if (stood >= 0) {
      writer.Varint(static_cast<std::uint64_t>(stood));
    }
  }

  /**
   * Reads the lane; an empty one is a running beat. False on bytes that don't decode.
   */
  [[nodiscard]] inline bool ReadBeatState(
    const std::span<const std::uint8_t> bytes,
    SBeatState& out
  ) noexcept
  {
    out = SBeatState{};
    if (bytes.empty()) {
      return true;
    }
    net::ByteReader reader(bytes.data(), bytes.size());
    const std::uint64_t pausedBy = reader.Varint();
    if (!reader.Ok() || pausedBy > 0x7FFFFFFFu) {
      return false;
    }
    out.pausedBy = static_cast<std::int32_t>(pausedBy) - 1;
    if (!reader.AtEnd()) {
      const std::uint64_t bits = reader.Varint();
      if (!reader.Ok()) {
        return false;
      }
      out.ticked = (bits & 1u) != 0u ? 1 : 0;
    }
    if (!reader.AtEnd()) {
      const std::uint64_t stood = reader.Varint();
      if (!reader.Ok() || stood > 0x7FFFFFFFu) {
        return false;
      }
      out.stood = static_cast<std::int32_t>(stood);
    }
    return true;
  }

  /**
   * Whether the sim ticked in a beat: as its state lane says, and for a server that doesn't say, when nobody paused
   * the game and the beat's effects lane isn't the unticked one.
   */
  [[nodiscard]] inline bool BeatTicked(
    const SBeatState& state,
    const std::span<const std::uint8_t> effectsLane
  ) noexcept
  {
    if (state.ticked >= 0) {
      return state.ticked != 0;
    }
    return state.pausedBy < 0 && !IsUntickedEffectLane(effectsLane);
  }
} // namespace scfa::remote::wire

// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <vector>

#include "remote/net/Datagram.h"
#include "remote/net/GameLinks.h"
#include "remote/wire/EntityFrame.h"

// Added in our engine implementation (issue #721): the `ViewCheck` message (net/GameLinks.h) as both sides use it. The
// server says which frames a player holds after a beat's view, as two hashes; the player works the same two out of the
// frames it holds.

namespace scfa::remote
{
  /**
   * A server checks what its players hold every this many beats: a damaged frame goes unnoticed under a second.
   */
  inline constexpr std::uint32_t kCheckEveryBeats = 8;
  /**
   * A simulating player checks the players it carries this often: a player with two hosts learns within 0.2 s that they
   * differ. Each check is 19 bytes and, on either side, about 0.1 ms per 1,000 records held.
   */
  inline constexpr std::uint32_t kCarriedCheckEveryBeats = 2;
  /**
   * The most records of a player's frame and its team's together for a check on the beats between: 0.8 ms on the thread
   * that draws. 48,000 records take about 5 ms, so a player who holds more is checked every `kCheckEveryBeats`.
   */
  inline constexpr std::size_t kMostRecordsCheckedOften = 8'000;

  /**
   * Whether a server that checks every `often` beats checks frames of `records` records together after `beat`.
   */
  [[nodiscard]] constexpr bool ChecksBeat(
    const std::uint64_t beat,
    const std::uint32_t often,
    const std::size_t records
  ) noexcept
  {
    return beat % kCheckEveryBeats == 0u || (beat % often == 0u && records <= kMostRecordsCheckedOften);
  }

  /**
   * What a player holds after a beat's view: the hash of its own frame and of its team's (0 without one).
   */
  struct SFrameHashes
  {
    std::uint64_t own = 0;
    std::uint64_t team = 0;

    bool operator==(const SFrameHashes&) const = default;
  };

  struct SViewCheck
  {
    std::uint64_t beat = 0;
    SFrameHashes held;
  };

  /**
   * A frame's hash: the sum of its records' (`wire::HashRecord`), so their order doesn't matter.
   */
  [[nodiscard]] inline std::uint64_t HashOfFrame(
    const wire::SViewFrame& frame
  ) noexcept
  {
    std::uint64_t hash = 0;
    for (const wire::SEntityRecord& record : frame.entities) {
      hash += wire::HashRecord(record);
    }
    return hash;
  }

  /**
   * A whole `ViewCheck` message: its kind, the beat as a varint, then the two hashes.
   */
  [[nodiscard]] inline std::vector<std::uint8_t> EncodeViewCheck(
    const SViewCheck& check
  )
  {
    std::vector<std::uint8_t> message;
    net::ByteWriter writer(message);
    writer.Byte(static_cast<std::uint8_t>(net::ESeatMessage::ViewCheck));
    writer.Varint(check.beat);
    std::array<std::uint8_t, 2 * sizeof(std::uint64_t)> hashes{};
    std::memcpy(hashes.data(), &check.held.own, sizeof(std::uint64_t));
    std::memcpy(hashes.data() + sizeof(std::uint64_t), &check.held.team, sizeof(std::uint64_t));
    writer.Bytes(hashes.data(), hashes.size());
    return message;
  }

  /**
   * Reads a whole `ViewCheck` message (its kind byte first); none when it isn't one or is cut short.
   */
  [[nodiscard]] inline std::optional<SViewCheck> DecodeViewCheck(
    const std::span<const std::uint8_t> message
  )
  {
    if (message.size() < 2u || message[0] != static_cast<std::uint8_t>(net::ESeatMessage::ViewCheck)) {
      return std::nullopt;
    }
    net::ByteReader reader(message.data() + 1, message.size() - 1u);
    SViewCheck check;
    check.beat = reader.Varint();
    const std::uint8_t* const hashes = reader.Bytes(2 * sizeof(std::uint64_t));
    if (!reader.Ok() || hashes == nullptr) {
      return std::nullopt;
    }
    std::memcpy(&check.held.own, hashes, sizeof(std::uint64_t));
    std::memcpy(&check.held.team, hashes + sizeof(std::uint64_t), sizeof(std::uint64_t));
    return check;
  }
} // namespace scfa::remote

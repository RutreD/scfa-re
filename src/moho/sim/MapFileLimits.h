// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include "scfa/core/streams/BinaryReader.h"
#include "scfa/core/streams/Stream.h"

// Added in our engine implementation: a map file's own sizes, held against the file before memory is taken for them.
// A file that says more than it holds ends as one cut short does, with `BinaryReader::PrematureEOF`.

namespace moho
{
  /**
   * The longest side of a map, in cells: four times the largest one the game has (81 km, 4096).
   */
  constexpr std::uint32_t kMaxMapSide = 16384u;

  /**
   * The bytes from the reader's place to the stream's end.
   */
  [[nodiscard]] inline std::uint64_t MAP_BytesLeft(
    const scfa::BinaryReader& reader
  )
  {
    scfa::Stream* const stream = const_cast<scfa::Stream*>(reader.stream());
    const std::uint64_t at = stream->VirtTell(scfa::Stream::ModeReceive);
    const std::uint64_t end = stream->VirtSeek(scfa::Stream::ModeReceive, scfa::Stream::OriginEnd, 0);
    stream->VirtSeek(scfa::Stream::ModeReceive, scfa::Stream::OriginBegin, static_cast<std::int64_t>(at));
    return end > at ? end - at : 0u;
  }

  /**
   * Throws unless `count` things of at least `each` bytes can still follow.
   */
  inline void MAP_RequireBytes(
    const scfa::BinaryReader& reader,
    const std::uint64_t count,
    const std::uint64_t each = 1u
  )
  {
    // Small blocks are not worth the seeks: a read past the end throws by itself, before much memory is taken.
    constexpr std::uint64_t kNotWorthChecking = 64u * 1024u;
    if (count <= kNotWorthChecking / each) {
      return;
    }
    if (count > MAP_BytesLeft(reader) / each) {
      throw scfa::BinaryReader::PrematureEOF();
    }
  }

  /**
   * The most clouds a map's sky draws: what their buffer holds.
   */
  constexpr std::size_t kMaxSkyClouds = 1024u;

  /**
   * Whether a sky dome of `width` by `height` parts can be drawn: its indices are 16 bits.
   */
  [[nodiscard]] constexpr bool MAP_IsSkyMesh(
    const std::int32_t width,
    const std::int32_t height
  )
  {
    return width > 0 && height > 0 && std::int64_t{height} * (std::int64_t{width} + 1) + 1 <= 0x10000;
  }

  /**
   * Throws unless a map of `width` by `height` cells is possible and its height samples can follow.
   */
  inline void MAP_RequireSize(
    const scfa::BinaryReader& reader,
    const std::uint32_t width,
    const std::uint32_t height
  )
  {
    if (width == 0u || height == 0u || width > kMaxMapSide || height > kMaxMapSide) {
      throw scfa::BinaryReader::PrematureEOF();
    }
    MAP_RequireBytes(reader, (std::uint64_t{width} + 1u) * (std::uint64_t{height} + 1u), sizeof(std::uint16_t));
  }
} // namespace moho

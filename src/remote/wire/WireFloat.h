// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <bit>
#include <cstdint>

#include "platform/NanSign.h"

/**
 * Added in our engine implementation (server mode, issue #978): the bits of a float in the server's messages and in the
 * sum of a record. They are a PC's on every processor, so a server and its players, and two servers of one game, agree
 * whatever they run on. Every lane writes, reads, compares and sums its floats by these two.
 */
namespace scfa::remote::wire
{
  /**
   * The bits of the engine's `value` as a message or a sum holds them: a PC's.
   */
  [[nodiscard]] inline std::uint32_t FloatToWire(
    const float value
  ) noexcept
  {
    return std::bit_cast<std::uint32_t>(platform::NanToPc(value));
  }

  /**
   * The engine's float from the `bits` of a message, which are a PC's.
   */
  [[nodiscard]] inline float FloatFromWire(
    const std::uint32_t bits
  ) noexcept
  {
    return platform::NanFromPc(std::bit_cast<float>(bits));
  }
} // namespace scfa::remote::wire

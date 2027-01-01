// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation: a QR code of a short text, for the launcher's Share to phone tab, whose code a
// phone's camera reads (docs/playing/PHONE_SHARE.md). Byte mode at error correction level M, versions 1 to 9 (up to 180
// bytes), laid out as ISO/IEC 18004 has it.

#include <cstdint>
#include <expected>
#include <string>
#include <string_view>
#include <vector>

namespace scfa::online
{
  struct QrCode
  {
    /**
     * Modules on a side: 17 + 4 * version.
     */
    int size = 0;
    int version = 0;
    /**
     * The data mask, 0 to 7.
     */
    int mask = 0;
    /**
     * Row by row, 1 for a dark module.
     */
    std::vector<std::uint8_t> modules;

    [[nodiscard]] bool Dark(
      const int x,
      const int y
    ) const
    {
      return modules[static_cast<std::size_t>(y) * size + x] != 0;
    }
  };

  /**
   * The most bytes a code holds (version 9 at level M).
   */
  inline constexpr std::size_t kQrMaxBytes = 180;

  /**
   * `text`'s bytes in the smallest version that holds them, with `mask` or, at -1, the mask of the lowest penalty
   * (the standard's four rules). Longer than kQrMaxBytes, or a mask out of range: why not.
   */
  [[nodiscard]] std::expected<QrCode, std::string> EncodeQr(std::string_view text, int mask = -1);
} // namespace scfa::online

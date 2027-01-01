// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "platform/Edid.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <numeric>

namespace platform::window
{
  std::optional<Edid> ReadEdid(
    const std::span<const std::uint8_t> bytes
  )
  {
    constexpr std::size_t kBlock = 128;
    constexpr std::array<std::uint8_t, 8> kStart{0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00};
    if (bytes.size() < kBlock || !std::ranges::equal(bytes.first(kStart.size()), kStart)) {
      return std::nullopt;
    }
    const std::span<const std::uint8_t> block = bytes.first(kBlock);
    if (std::accumulate(block.begin(), block.end(), 0U) % 256U != 0) {
      return std::nullopt;
    }

    Edid edid;
    edid.millimetres = {block[21] * 10, block[22] * 10}; // whole centimetres
    if (block[21] == 0 || block[22] == 0) {
      edid.millimetres = {}; // one of them alone is a shape in another form
    }
    bool firstTiming = true;
    for (std::size_t at = 54; at < 126; at += 18) {
      const std::span<const std::uint8_t> entry = block.subspan(at, 18);
      if (entry[0] != 0 || entry[1] != 0) {
        // The size of the picture in the display's own mode, in millimetres.
        const scfa::view::Extent exact{entry[12] | ((entry[14] & 0xF0) << 4), entry[13] | ((entry[14] & 0x0F) << 8)};
        if (firstTiming && exact.width > 0 && exact.height > 0) {
          edid.millimetres = exact;
        }
        firstTiming = false;
      } else if (entry[3] == 0xFC) {
        const std::span<const std::uint8_t> text = entry.subspan(5);
        edid.name.assign(text.begin(), std::ranges::find(text, std::uint8_t{'\n'}));
        edid.name.erase(edid.name.find_last_not_of(" \0") + 1);
      }
    }
    return edid;
  }
} // namespace platform::window

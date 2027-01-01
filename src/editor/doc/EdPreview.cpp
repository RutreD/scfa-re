// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "editor/doc/EdPreview.h"

#include <cstring>

namespace scfa::editor
{
  namespace
  {
    void AppendWord(
      std::vector<char>& out,
      const std::uint32_t value
    )
    {
      char bytes[4];
      std::memcpy(bytes, &value, 4);
      out.insert(out.end(), bytes, bytes + 4);
    }

    void AppendFloat(
      std::vector<char>& out,
      const float value
    )
    {
      std::uint32_t word = 0;
      std::memcpy(&word, &value, 4);
      AppendWord(out, word);
    }
  } // namespace

  std::vector<char> PreviewRecord(
    const float mapWidth,
    const float mapDepth,
    const std::vector<std::uint32_t>& pixels
  )
  {
    constexpr std::uint32_t kSide = kPreviewSide;
    std::vector<char> out;
    AppendWord(out, 0xBEEFFEEDu);
    AppendWord(out, 2u);
    AppendFloat(out, mapWidth);
    AppendFloat(out, mapDepth);
    out.push_back(0); // the name: empty, in UTF-16
    out.push_back(0);
    AppendWord(out, 0u); // no tag/value pairs

    // The DDS: the classic 124-byte header (caps, height, width, pixel format), 32-bit BGRA, no mips.
    std::vector<char> dds;
    dds.insert(dds.end(), {'D', 'D', 'S', ' '});
    AppendWord(dds, 124u);
    AppendWord(dds, 0x1007u);
    AppendWord(dds, kSide);
    AppendWord(dds, kSide);
    for (int i = 0; i < 2 + 1 + 11; ++i) {
      AppendWord(dds, 0u); // pitch, depth, mip count, reserved
    }
    AppendWord(dds, 32u);
    AppendWord(dds, 0x41u); // RGB with alpha
    AppendWord(dds, 0u);
    AppendWord(dds, 32u);
    AppendWord(dds, 0x00FF0000u);
    AppendWord(dds, 0x0000FF00u);
    AppendWord(dds, 0x000000FFu);
    AppendWord(dds, 0xFF000000u);
    AppendWord(dds, 0x1000u); // a texture
    for (int i = 0; i < 4; ++i) {
      AppendWord(dds, 0u);
    }
    std::vector<std::uint32_t> body = pixels;
    body.resize(static_cast<std::size_t>(kSide) * kSide, 0xFF000000u);
    const auto* const bytes = reinterpret_cast<const char*>(body.data());
    dds.insert(dds.end(), bytes, bytes + body.size() * 4);

    AppendWord(out, static_cast<std::uint32_t>(dds.size()));
    out.insert(out.end(), dds.begin(), dds.end());
    return out;
  }
} // namespace scfa::editor

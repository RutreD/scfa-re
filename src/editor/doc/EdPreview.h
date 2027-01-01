// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>
#include <vector>

namespace scfa::editor
{
  /**
   * The lobby preview's side in pixels.
   */
  constexpr int kPreviewSide = 256;

  /**
   * The `.scmap` preview chunk (RWldMapPreviewChunk's layout, version 2) holding `pixels` (kPreviewSide squared,
   * 0xAARRGGBB) as a 32-bit BGRA DDS with the classic header, for a map of that size.
   */
  [[nodiscard]] std::vector<char>
  PreviewRecord(float mapWidth, float mapDepth, const std::vector<std::uint32_t>& pixels);
} // namespace scfa::editor

// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>
#include <filesystem>
#include <vector>

namespace scfa::editor
{
  /**
   * A normal map's pixels (0xAARRGGBB) turned into a grey relief lit from the north-west (FAF Studio's
   * normalpreview.lua): bumps read as bumps, which the raw blue-purple picture hides.
   */
  void NormalRelief(std::vector<std::uint32_t>& pixels);

  /**
   * The eight strata masks as one set of files: `<base>_1<ext>` .. `<base>_8<ext>` beside `file`.
   */
  [[nodiscard]] std::filesystem::path MaskSetFile(const std::filesystem::path& file, int layer);
  /**
   * The set's base from one of its files (`masks_3.png` -> `masks.png`; any other name stays).
   */
  [[nodiscard]] std::filesystem::path MaskSetBase(const std::filesystem::path& file);
} // namespace scfa::editor

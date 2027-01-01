// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation: the updated look's drawings of the game's controls (data/scfa/svg, one SVG file
// for each) and the launcher's icons (data/scfa/modules/lua/ui/launcher/icons.lua), compiled into the vector pack
// (UiVecPack.h) when the interface first asks for them. A drawing names the colours that differ between the factions
// (`$glow`), so one file does for all four; a faction's pictures are named svg/<faction>/<file> in the pack.

#include <expected>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "moho/ui/UiVecSvg.h"

namespace moho
{
  /**
   * `text` with each colour it names in the light of `faction`; one that is not known is taken as UEF. An error names
   * a colour that there is not.
   */
  [[nodiscard]] std::expected<std::string, std::string>
  UiDrawingInColors(std::string_view text, std::string_view faction);

  /**
   * Whether a drawing fills its control. One that keeps its proportions is not for the pack, which stretches it.
   */
  [[nodiscard]] bool UiDrawingStretches(std::string_view text);

  /**
   * The SVG document of a launcher's icon: `body` on a 24-unit square, its lines 2 units wide in the control's colour.
   */
  [[nodiscard]] std::string UiIconDocument(std::string_view body);

  /**
   * Whether there is a pack to draw from; makes one of what is there so far. The pictures that Lua makes while the
   * interface runs need it too.
   */
  bool UI_EnsureVecPack();

  /**
   * The launcher's icons, by name and body, for the pack. The same ones again change nothing.
   */
  void UI_SetPackIcons(std::span<const std::pair<std::string, std::string>> icons);

  /**
   * Has the drawings of `faction` in the pack, read from the mounted files the first time.
   */
  void UI_AddFactionDrawings(std::string_view faction);

  /**
   * Whether picture `name` ("svg/uef/...") was read but cannot be drawn; the log says why.
   */
  [[nodiscard]] bool UI_DrawingFailed(std::string_view name);
} // namespace moho

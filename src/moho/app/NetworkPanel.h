// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (issue #322): the network panel. It shows the
// game's own peer links (native mode #274) and lets the player act on them:
// reconnect a peer, pick its path (relay only, no relay, one TURN server), read
// and copy the network log, copy diagnostics, open the log folder. The renderer
// draws it in the same pass as the debug overlays, so it shows in the lobby, in a
// game and in fullscreen; the viewport hands it the mouse clicks that land on it.
// Switch: net_ShowPanel (console), or Ctrl+Shift+F11. The ICE adapter's debug
// window used to show this; with no adapter the game does.

#include <algorithm>
#include <cmath>
#include <optional>
#include <string>

namespace moho
{
  class CD3DPrimBatcher;
  struct SNetlinkPeerInfo;

  extern bool net_ShowPanel;

  /**
   * "relayed (relay/host)", "direct (host/srflx)", or "-" while not connected: the
   * panel's path column, also used by the tray icon (#321).
   */
  [[nodiscard]] std::string NETPANEL_PathText(const SNetlinkPeerInfo& peer);

  /**
   * The panel's scale from Menu Settings' scfa_menu_ice_scale (a percent; 0, unset or not finite follows ui_scale) and
   * the profile's ui_scale (1 when unset); each clamped to what its option offers.
   */
  [[nodiscard]] inline float NETPANEL_Scale(
    const std::optional<double> panelPercent,
    const std::optional<double> uiScale
  )
  {
    if (panelPercent && std::isfinite(*panelPercent) && *panelPercent > 0.0) {
      return std::clamp(static_cast<float>(*panelPercent) / 100.0f, 0.5f, 3.0f);
    }
    return uiScale && std::isfinite(*uiScale) ? std::clamp(static_cast<float>(*uiScale), 0.5f, 4.0f) : 1.0f;
  }

  struct SNetworkPanelLayout
  {
    static constexpr int kLogLines = 18;
    /**
     * In addition to the title and tabs: two gaps, the path, a gap, the log controls and the footer.
     */
    static constexpr int kExtraRows = 6;

    float fit;
    int columns;
    int rows;

    [[nodiscard]] int LogLines(
      const int headerRows
    ) const
    {
      return std::clamp(rows - headerRows - kExtraRows, 1, kLogLines);
    }
  };

  /**
   * Use a full log page as the height reference on every tab. Live data only changes the rows we draw.
   */
  [[nodiscard]] inline SNetworkPanelLayout NETPANEL_Layout(
    const float availableWidth,
    const float availableHeight,
    const float fontWidth,
    const float fontRow,
    const float padding
  )
  {
    constexpr float kMinFit = 0.5f;
    constexpr int kFullRows = 2 + SNetworkPanelLayout::kExtraRows + SNetworkPanelLayout::kLogLines;
    const float edges = 2.0f * padding;
    const int preferred = std::clamp(static_cast<int>((availableWidth - edges) / fontWidth), 80, 120);
    // On a very narrow window wrap buttons and shorten text instead of shrinking below half the requested size.
    const int columns = std::clamp(static_cast<int>((availableWidth / kMinFit - edges) / fontWidth), 0, preferred);
    const float width = static_cast<float>(columns) * fontWidth + edges;
    const float height = static_cast<float>(kFullRows) * fontRow + edges;
    const float fit = std::clamp(std::min(availableWidth / width, availableHeight / height), kMinFit, 1.0f);
    // Keep the last row when dividing by the height fit would round 26 down to 25.999998.
    const int rows = static_cast<int>((availableHeight / fit - edges) / fontRow + 0.0001f);
    return {fit, columns, rows};
  }

  struct SNetworkPanelPage
  {
    int scroll;
    int limit;
    int first;
    int last; // exclusive
  };

  /**
   * Lists start at the top, the log at its newest line. The list can shrink between a scroll and the next draw.
   */
  [[nodiscard]] inline SNetworkPanelPage NETPANEL_Page(
    const int total,
    const int pageRows,
    const int requestedScroll,
    const bool fromEnd
  )
  {
    const int count = std::min(pageRows, total);
    const int limit = total - count;
    const int scroll = std::clamp(requestedScroll, 0, limit);
    const int first = fromEnd ? limit - scroll : scroll;
    return {scroll, limit, first, first + count};
  }

  /**
   * Draws the panel when net_ShowPanel is on. The batcher's projection is the
   * head's screen space (REN_DebugStuff sets it). Render thread.
   */
  void NETPANEL_Draw(CD3DPrimBatcher* batcher, float headWidth, float headHeight);

  /**
   * Plan WP10.10: a server-mode game's bytes from the server by lane, right-aligned to `right` from `top`, where the
   * lockstep driver draws its network stats (ren_ShowNetworkStats). Nothing before the game's first view.
   */
  void NETPANEL_DrawServerLanes(CD3DPrimBatcher* batcher, float right, float top);

  /**
   * Flips net_ShowPanel (the key). Any thread.
   */
  void NETPANEL_Toggle();

  /**
   * A mouse message for the game window (WD3DViewport::MSWWindowProc): `x`, `y` in the picture's pixels, `notches`
   * the wheel's turn as the system gave it: a touchpad's are far below one.
   */
  [[nodiscard]] bool NETPANEL_OnMouse(void* window, unsigned message, int x, int y, float notches);
} // namespace moho

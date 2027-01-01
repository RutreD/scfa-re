// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (Remastered UI look): the glass behind the interface's panels. The design lays
// every glass panel on a blurred copy of the world; the interface's Lua reports where its glass panels are each
// frame (ScfaUi_Backdrop), and before the interface is drawn the world inside those shapes is replaced by a blurred
// copy of itself (a quarter-size copy blurred with the bloom's own blur).

#include <algorithm>
#include <cmath>
#include <vector>

namespace moho
{
  class ID3DRenderTarget;

  /**
   * ui_GlassBlur: 1 (default) blurs the world behind the Remastered UI look' glass panels; 0 draws it sharp.
   */
  extern int ui_GlassBlur;

  /**
   * One glass panel in head pixels: its rectangle and the cut of each corner (top left, then clockwise).
   */
  struct UiBackdropArea
  {
    float left = 0.0f;
    float top = 0.0f;
    float right = 0.0f;
    float bottom = 0.0f;
    float cut[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    bool gentle = false; ///< a weaker blur, through which a battle stays recognizable (the launcher over its own)
  };

  /**
   * All the glass is cut from one blurred picture: one area that asks for the weaker blur gives it to every one.
   */
  [[nodiscard]] inline bool UI_GentleBackdrop(
    const std::vector<UiBackdropArea>& areas
  )
  {
    return std::ranges::any_of(areas, &UiBackdropArea::gentle);
  }

  struct UiBackdropRect
  {
    int left = 0;
    int top = 0;
    int right = 0;
    int bottom = 0;
  };

  /**
   * The rectangles that cover `area` inside a `width` x `height` head: whole rows in its middle, and bands `step`
   * pixels tall along its cut corners, each as wide as the shape at the band's middle; empty and clipped parts left
   * out.
   */
  [[nodiscard]] inline std::vector<UiBackdropRect> UI_BackdropRects(
    const UiBackdropArea& area,
    const int width,
    const int height,
    const int step
  )
  {
    std::vector<UiBackdropRect> rects;
    const float w = area.right - area.left;
    const float h = area.bottom - area.top;
    if (!(w > 0.0f) || !(h > 0.0f) || !std::isfinite(w) || !std::isfinite(h) || width <= 0 || height <= 0) {
      return rects;
    }
    float cut[4];
    for (int i = 0; i < 4; ++i) {
      cut[i] = std::clamp(area.cut[i], 0.0f, std::max(w, h)); // a cut wider than a thin strip removes its end
    }
    const auto insets = [&](const float y, float& left, float& right) {
      const float fromTop = y - area.top;
      const float fromBottom = area.bottom - y;
      left = std::max(std::max(cut[0] - fromTop, 0.0f), std::max(cut[3] - fromBottom, 0.0f));
      right = std::max(std::max(cut[1] - fromTop, 0.0f), std::max(cut[2] - fromBottom, 0.0f));
    };
    // only the rows on the head are walked, however far the area reaches past it
    const float rowTop = std::clamp(area.top, 0.0f, static_cast<float>(height));
    const float rowBottom = std::clamp(area.bottom, 0.0f, static_cast<float>(height));
    const int top = static_cast<int>(std::lround(rowTop));
    const int bottom = static_cast<int>(std::lround(rowBottom));
    // the cut bands, in head rows: from the area's own top and bottom edges
    const int topBand = static_cast<int>(std::ceil(area.top + std::max(cut[0], cut[1]))) - top;
    const int bottomBand = bottom - static_cast<int>(std::floor(area.bottom - std::max(cut[2], cut[3])));
    const int rowStep = std::max(step, 1);
    for (int y = top; y < bottom;) {
      int next = y + rowStep;
      if (y >= top + topBand && y < bottom - bottomBand) {
        next = bottom - bottomBand; // the straight middle in one piece
      }
      next = std::min(next, bottom);
      float left = 0.0f;
      float right = 0.0f;
      insets(0.5f * static_cast<float>(y + next), left, right);
      UiBackdropRect rect{
        static_cast<int>(std::lround(area.left + left)),
        std::max(y, 0),
        static_cast<int>(std::lround(area.right - right)),
        std::min(next, height),
      };
      rect.left = std::max(rect.left, 0);
      rect.right = std::min(rect.right, width);
      if (rect.left < rect.right && rect.top < rect.bottom) {
        rects.push_back(rect);
      }
      y = next;
    }
    return rects;
  }

  /**
   * `area` scaled and moved as drawn: a point p goes to p * (scaleX, scaleY) + (x, y); its cuts shrink with it.
   */
  [[nodiscard]] inline UiBackdropArea UI_MovedBackdropArea(
    const UiBackdropArea& area,
    const float scaleX,
    const float scaleY,
    const float x,
    const float y
  )
  {
    UiBackdropArea moved = area;
    moved.left = area.left * scaleX + x;
    moved.right = area.right * scaleX + x;
    moved.top = area.top * scaleY + y;
    moved.bottom = area.bottom * scaleY + y;
    for (float& cut : moved.cut) {
      cut *= (std::min)(scaleX, scaleY);
    }
    return moved;
  }

  /**
   * The blur follows the transitions of the panels' controls: called once a UI tick, after they have advanced.
   */
  void UI_MoveBackdropAreas();

  /**
   * The glass panels of the next frames, replacing the last list (empty: none).
   */
  void UI_SetBackdropAreas(std::vector<UiBackdropArea> areas);

  /**
   * The panels are where they were: the last areas stay for another frame.
   */
  void UI_KeepBackdropAreas();

  /**
   * Whether the last frame drew a world behind the interface (none in the menus, so no glass is blurred there).
   */
  void UI_NoteWorldDrawn(bool drawn);
  [[nodiscard]] bool UI_WorldDrawn();

  /**
   * Blurs the world inside the glass panels on `head`'s back buffer; called once the world is drawn.
   */
  void REN_RenderUiBackdrop(int head);

  /**
   * Makes the coming REN_RenderUiBackdrop's blur ahead, from the world's own picture before that is scaled up to the
   * head: `world` holds the head's whole view in its top left `width` x `height` pixels of `targetWidth` x
   * `targetHeight`. Read from the head, the blur cuts the head's drawing in two, and a GPU that draws in tiles writes
   * out and reads back the whole screen for that. Nothing happens without glass panels or with `ui_GlassFromWorld` 0.
   */
  void
  REN_BlurUiBackdropAhead(int head, ID3DRenderTarget& world, int width, int height, int targetWidth, int targetHeight);

  /**
   * The backdrop's targets belong to a device that is going away.
   */
  void REN_ReleaseUiBackdrop();
} // namespace moho

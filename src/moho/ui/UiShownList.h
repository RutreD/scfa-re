// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation: the shown controls of a root's depth-sorted draw list, kept between frames, so
// the frame's per-frame walks (the depth refresh and the three draw passes) visit what is on screen instead of every
// control (the launcher keeps some 10,000, most on hidden pages). Any shown/hidden change and any rebuild of a draw
// list make every kept list stale; a root changed since its list was sorted (invalidated) has none.

#include <cstdint>
#include <vector>

namespace moho
{
  class CMauiControl;

  /**
   * `ui_ShownList`: 1 (the default) walks the kept list of shown controls, 0 every control.
   */
  extern int ui_ShownList;

  /**
   * `ui_PassLists`: 1 (the default) keeps each draw pass's shown controls, 0 only the whole list.
   */
  extern bool ui_PassLists;

  /**
   * `ui_DepthDirty`: 1 (the default) refreshes the depth of only the shown controls whose layout changed.
   */
  extern bool ui_DepthDirty;

  /**
   * `ui_LayoutCache`: 1 (the default) keeps each control's layout values; ui_DepthDirty works only with it on.
   */
  extern bool ui_LayoutCache;

  /**
   * `ui_DepthDirtyVerify`: 1 checks each such refresh against a read of every shown control (slower).
   */
  extern bool ui_DepthDirtyVerify;

  /**
   * The generation `root`'s kept list was last built at; 0 when it has none.
   */
  [[nodiscard]] std::uint64_t UI_ShownListGeneration(const CMauiControl* root) noexcept;

  /**
   * A control's hidden flag changed, or a draw list was rebuilt: kept lists are stale.
   */
  void UI_ShownListStale() noexcept;

  /**
   * How often UI_ShownListStale was called.
   */
  [[nodiscard]] std::uint64_t UI_ShownListChanges() noexcept;

  /**
   * A control was made under `root`: it is on no list yet, so the root's next depth refresh walks every control,
   * which finds it as the walk always did (its depth changes, and the draw list is rebuilt).
   */
  void UI_ShownListControlAdded(const CMauiControl* root) noexcept;

  /**
   * True once after UI_ShownListControlAdded(`root`): this depth refresh must walk every control.
   */
  [[nodiscard]] bool UI_ShownListTakeWalk(const CMauiControl* root) noexcept;

  /**
   * The shown controls of `root`'s draw list in draw order, with those a hide transition still draws, built again
   * when stale; nullptr when the switch is off
   * or the list can't stand for the tree now (root invalidated, or no draw list yet).
   */
  [[nodiscard]] const std::vector<CMauiControl*>* UI_ShownList(CMauiControl* root);

  /**
   * UI_ShownList with only the controls of the draw pass `drawMask` (1, 4 or 8), or all with `ui_PassLists` 0.
   */
  [[nodiscard]] const std::vector<CMauiControl*>* UI_ShownListOfPass(CMauiControl* root, std::int32_t drawMask);
} // namespace moho

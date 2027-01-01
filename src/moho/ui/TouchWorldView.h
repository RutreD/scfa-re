// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (issue #480): what the touch controls ask of the world view
// (docs/playing/TOUCH_CONTROLS.md), defined in CUIWorldViewEvents.cpp. Places are the window's pixels. What the last
// frame saw holds on any thread; the rest looks at FAF's UI and runs on the main thread.

namespace moho
{
  class UserEntity;
  class UserUnit;

  /**
   * Whether a building's ghost waits to be placed, as the last frame saw it.
   */
  [[nodiscard]] bool UI_PlacingBuilding() noexcept;
  /**
   * Whether a game's world is there behind the game's UI, as the last frame saw it: not in the menus. After its end
   * too, as the player still looks around; the score screen says itself whose its fingers are (Touch_SetFingers).
   */
  [[nodiscard]] bool UI_GamePlaying() noexcept;
  /**
   * Whether a press here would come to a world view, not stay with the UI over it.
   */
  [[nodiscard]] bool UI_WorldViewAt(float x, float y);
  /**
   * Whether a building's ghost waits now at this place over the world, where the pointer is with it.
   */
  [[nodiscard]] bool UI_GhostWaitsAt(float x, float y);
  /**
   * Where a finger's tap here clicks (docs/playing/TOUCH_CONTROLS.md "Tap help"): the small control it meant, if one is
   * within `reach`, at the pixel of it nearest to the tap; otherwise where it landed.
   */
  [[nodiscard]] bool UI_TapTarget(float x, float y, float reach, float smallSide, float* targetX, float* targetY);
  /**
   * Gives up the drag of an order's waypoint, if one is under way: the order stays where it is.
   */
  void UI_CancelCommandDrag();
  /**
   * From now on the main map's cursor is also on an enemy's unit (`enemies`) or a wreck (`wrecks`) up to `reach` beside
   * it, where nothing is within ui_SelectTolerance, or with `enemies` an enemy's wall alone: a finger beside one means
   * it, never a wall. 0: as for a mouse.
   */
  void UI_SetCursorPull(float reach, bool enemies, bool wrecks);
  /**
   * Whether the cursor can be on this unit or prop, by what it is and what the player sees of it.
   */
  [[nodiscard]] bool UI_CursorPicks(UserEntity& entity);
  /**
   * Gives up the line of buildings being drawn, if one is, with nothing built and no preview left.
   */
  void UI_CancelBuildDrag();
  /**
   * The order a click on the ground at this world place gives in the build mode FAF's UI is in, whose building stands
   * on its cells there, wherever the camera looks: nothing in another mode, or where FAF refuses the ground. `append`
   * adds it to what the selected builders do, as Shift does.
   */
  void UI_BuildAt(float x, float y, float z, bool append);
  /**
   * The order that the right button's click on the ground at this world place gives the selection, or the left one's in
   * the order mode FAF's UI is in, wherever the camera looks; nothing in a mode of another kind. `append` adds it to
   * what the units do, as Shift does.
   */
  void UI_OrderAt(float x, float y, float z, bool append);
  /**
   * The attack that the right button's click on this unit gives the selection, wherever the camera looks: false where
   * such a click is no attack. `append` as above.
   */
  bool UI_AttackOn(UserUnit& target, bool append);
} // namespace moho

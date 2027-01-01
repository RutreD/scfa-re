// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>
#include <vector>

/**
 * Added in our engine implementation (ui_NativeLayout, F3): the layout of the declarative interface layer
 * (/scfa/modules/lua/ui/core/ui.lua) solved in one pass instead of a chain of Lua closures.
 *
 * Each node's horizontal and vertical axis has at most one rule for its near edge (left or top), one for its far edge
 * (right or bottom) and a size; ui.lua picks them in the order Place does. The arithmetic is LayoutHelpers': an offset
 * in layout units becomes floor(units * scale), and a node's missing edge or size follows Maui's defaults
 * (near = far - size, far = near + size, size = far - near). Numbers are floats, as the game's Lua numbers are, and
 * every step rounds as Lua's would. Pure: no engine headers, unit-tested in tests/ui/UiLayoutSolverTests.cpp.
 */
namespace moho::ui
{
  struct UiLayoutAxis
  {
    enum class Near : std::uint8_t
    {
      None,           // not set by the layout: `inputNear` (an outside rule or the control's own)
      ParentIn,       // AtLeftIn / AtTopIn: the parent's near edge, or floor(it + offset * scale) for a nonzero offset
      NodeNear,       // alignLeft / alignTop: the node's near edge + Scale(offset)
      NodeFar,        // rightOf / below: the node's far edge + Scale(offset)
      ParentFarMinus, // topFromBottom: the parent's far edge - Scale(offset)
      NodeNearMinus,  // topAbove: the node's near edge - Scale(offset)
      CenterInParent, // centerX: floor(parent near + (parent size - size) * 0.5 [+ offset * scale])
      CenterOnNode,   // centerYOn / centerIn: floor(node near + (node size - size) * 0.5)
    };
    enum class Far : std::uint8_t
    {
      None,          // the default: near + size
      ParentIn,      // AtRightIn / AtBottomIn: the parent's far edge, or floor(it - offset * scale)
      NodeNearMinus, // leftOf / bottomAbove: the node's near edge - Scale(offset)
      NodeFarMinus,  // alignRight / alignBottom: the node's far edge - Scale(offset)
    };

    Near nearRule = Near::None;
    int nearNode = -1;
    float nearOffset = 0.0f;
    bool nearOffsetGiven = false; // CenterInParent: LayoutHelpers adds the offset term only when one is given
    Far farRule = Far::None;
    int farNode = -1;
    float farOffset = 0.0f;
    bool sizeGiven = false; // SetWidth / SetHeight: floor(size * scale)
    float size = 0.0f;
    bool sizeFromInput = false; // the control keeps its own size (a text's advance), whatever its edges
    // What the control has without the layout, read by ui.lua where the axis needs it: its near edge when no near
    // rule sets it, its size when neither a size nor both edges set it.
    float inputNear = 0.0f;
    float inputSize = 0.0f;
  };

  struct UiLayoutNode
  {
    int parent = -1; // another node, or -1 for the root rectangle
    UiLayoutAxis axis[2];
  };

  struct UiLayoutRect
  {
    float nearEdge[2] = {}; // left, top
    float farEdge[2] = {};  // right, bottom
    float size[2] = {};     // width, height
  };

  /**
   * Solves every node. `root` holds the root rectangle (the build's parent) as near/far/size. False when a rule names
   * a node out of range or the rules go round in a circle (ui.lua then lays the dialog out with its closures).
   */
  [[nodiscard]] bool SolveUiLayout(
    const std::vector<UiLayoutNode>& nodes,
    const UiLayoutRect& root,
    float scale,
    std::vector<UiLayoutRect>& out
  );
} // namespace moho::ui

// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ui/UiLayoutSolver.h"

#include <cmath>
#include <cstddef>

// Each Lua operation rounds to a float on its own; a fused multiply-add would round once and move edges by a pixel.
#pragma clang fp contract(off)

namespace moho::ui
{
  namespace
  {
    enum class Part : std::uint8_t
    {
      Near,
      Far,
      Size,
    };

    enum class State : std::uint8_t
    {
      Open,
      Busy,
      Done,
    };

    class Solver
    {
    public:
      Solver(
        const std::vector<UiLayoutNode>& nodes,
        const UiLayoutRect& root,
        const float scale,
        std::vector<UiLayoutRect>& out
      )
        : mNodes(nodes)
        , mRoot(root)
        , mScale(scale)
        , mOut(out)
        , mState(nodes.size() * 6u, State::Open)
      {
        mOut.assign(nodes.size(), UiLayoutRect{});
      }

      bool Run()
      {
        for (std::size_t i = 0; i < mNodes.size(); ++i) {
          for (int axis = 0; axis < 2; ++axis) {
            for (const Part part : {Part::Near, Part::Far, Part::Size}) {
              float value = 0.0f;
              if (!Get(static_cast<int>(i), axis, part, value)) {
                return false;
              }
            }
          }
        }
        return true;
      }

    private:
      /**
       * LayoutHelpers.ScaleNumber
       */
      [[nodiscard]] float Scaled(
        const float units
      ) const
      {
        const float scaled = units * mScale;
        return std::floor(scaled);
      }

      float& Slot(
        const int node,
        const int axis,
        const Part part
      )
      {
        UiLayoutRect& rect = mOut[static_cast<std::size_t>(node)];
        return part == Part::Near ? rect.nearEdge[axis] : (part == Part::Far ? rect.farEdge[axis] : rect.size[axis]);
      }

      /**
       * The parent's edge or size: the root rectangle's, or the parent node's.
       */
      bool Parent(
        const int node,
        const int axis,
        const Part part,
        float& value
      )
      {
        const int parent = mNodes[static_cast<std::size_t>(node)].parent;
        if (parent < 0) {
          value =
            part == Part::Near ? mRoot.nearEdge[axis] : (part == Part::Far ? mRoot.farEdge[axis] : mRoot.size[axis]);
          return true;
        }
        return Get(parent, axis, part, value);
      }

      bool Other(
        const int other,
        const int axis,
        const Part part,
        float& value
      )
      {
        if (other < 0 || static_cast<std::size_t>(other) >= mNodes.size()) {
          return false;
        }
        return Get(other, axis, part, value);
      }

      bool Get(
        const int node,
        const int axis,
        const Part part,
        float& value
      )
      {
        State& state = mState
          [(static_cast<std::size_t>(node) * 6u) + (static_cast<std::size_t>(axis) * 3u) +
           static_cast<std::size_t>(part)];
        if (state == State::Done) {
          value = Slot(node, axis, part);
          return true;
        }
        if (state == State::Busy) {
          return false; // the rules go round in a circle
        }
        state = State::Busy;
        float result = 0.0f;
        const bool solved = part == Part::Near ? NearOf(node, axis, result)
          : part == Part::Far                  ? FarOf(node, axis, result)
                                               : SizeOf(node, axis, result);
        if (!solved) {
          return false;
        }
        Slot(node, axis, part) = result;
        state = State::Done;
        value = result;
        return true;
      }

      bool NearOf(
        const int node,
        const int axis,
        float& value
      )
      {
        const UiLayoutAxis& rule = mNodes[static_cast<std::size_t>(node)].axis[axis];
        float base = 0.0f;
        switch (rule.nearRule) {
        case UiLayoutAxis::Near::None: {
          if (rule.farRule == UiLayoutAxis::Far::None) {
            value = rule.inputNear;
            return true;
          }
          float farValue = 0.0f;
          float size = 0.0f;
          if (!Get(node, axis, Part::Far, farValue) || !Get(node, axis, Part::Size, size)) {
            return false;
          }
          value = farValue - size;
          return true;
        }
        case UiLayoutAxis::Near::ParentIn:
          if (!Parent(node, axis, Part::Near, base)) {
            return false;
          }
          if (rule.nearOffset == 0.0f) {
            value = base;
            return true;
          }
          {
            const float offset = rule.nearOffset * mScale;
            const float sum = base + offset;
            value = std::floor(sum);
          }
          return true;
        case UiLayoutAxis::Near::NodeNear:
          if (!Other(rule.nearNode, axis, Part::Near, base)) {
            return false;
          }
          value = base + Scaled(rule.nearOffset);
          return true;
        case UiLayoutAxis::Near::NodeFar:
          if (!Other(rule.nearNode, axis, Part::Far, base)) {
            return false;
          }
          value = base + Scaled(rule.nearOffset);
          return true;
        case UiLayoutAxis::Near::ParentFarMinus:
          if (!Parent(node, axis, Part::Far, base)) {
            return false;
          }
          value = base - Scaled(rule.nearOffset);
          return true;
        case UiLayoutAxis::Near::NodeNearMinus:
          if (!Other(rule.nearNode, axis, Part::Near, base)) {
            return false;
          }
          value = base - Scaled(rule.nearOffset);
          return true;
        case UiLayoutAxis::Near::CenterInParent:
        case UiLayoutAxis::Near::CenterOnNode: {
          const bool inParent = rule.nearRule == UiLayoutAxis::Near::CenterInParent;
          float outerSize = 0.0f;
          float size = 0.0f;
          const bool got = inParent
            ? (Parent(node, axis, Part::Near, base) && Parent(node, axis, Part::Size, outerSize))
            : (Other(rule.nearNode, axis, Part::Near, base) && Other(rule.nearNode, axis, Part::Size, outerSize));
          if (!got || !Get(node, axis, Part::Size, size)) {
            return false;
          }
          const float spare = outerSize - size;
          const float half = spare * 0.5f;
          float sum = base + half;
          if (inParent && rule.nearOffsetGiven) {
            const float offset = rule.nearOffset * mScale;
            sum = sum + offset;
          }
          value = std::floor(sum);
          return true;
        }
        }
        return false;
      }

      bool FarOf(
        const int node,
        const int axis,
        float& value
      )
      {
        const UiLayoutAxis& rule = mNodes[static_cast<std::size_t>(node)].axis[axis];
        float base = 0.0f;
        switch (rule.farRule) {
        case UiLayoutAxis::Far::None: {
          float nearValue = 0.0f;
          float size = 0.0f;
          if (!Get(node, axis, Part::Near, nearValue) || !Get(node, axis, Part::Size, size)) {
            return false;
          }
          value = nearValue + size;
          return true;
        }
        case UiLayoutAxis::Far::ParentIn:
          if (!Parent(node, axis, Part::Far, base)) {
            return false;
          }
          if (rule.farOffset == 0.0f) {
            value = base;
            return true;
          }
          {
            const float offset = rule.farOffset * mScale;
            const float difference = base - offset;
            value = std::floor(difference);
          }
          return true;
        case UiLayoutAxis::Far::NodeNearMinus:
          if (!Other(rule.farNode, axis, Part::Near, base)) {
            return false;
          }
          value = base - Scaled(rule.farOffset);
          return true;
        case UiLayoutAxis::Far::NodeFarMinus:
          if (!Other(rule.farNode, axis, Part::Far, base)) {
            return false;
          }
          value = base - Scaled(rule.farOffset);
          return true;
        }
        return false;
      }

      bool SizeOf(
        const int node,
        const int axis,
        float& value
      )
      {
        const UiLayoutAxis& rule = mNodes[static_cast<std::size_t>(node)].axis[axis];
        if (rule.sizeGiven) {
          value = Scaled(rule.size);
          return true;
        }
        if (rule.sizeFromInput) {
          value = rule.inputSize;
          return true;
        }
        // Maui's default, far - near, only where both edges come from rules that don't need the size
        const bool nearFromRule = rule.nearRule != UiLayoutAxis::Near::None &&
          rule.nearRule != UiLayoutAxis::Near::CenterInParent && rule.nearRule != UiLayoutAxis::Near::CenterOnNode;
        if (nearFromRule && rule.farRule != UiLayoutAxis::Far::None) {
          float nearValue = 0.0f;
          float farValue = 0.0f;
          if (!Get(node, axis, Part::Near, nearValue) || !Get(node, axis, Part::Far, farValue)) {
            return false;
          }
          value = farValue - nearValue;
          return true;
        }
        value = rule.inputSize;
        return true;
      }

      const std::vector<UiLayoutNode>& mNodes;
      const UiLayoutRect& mRoot;
      float mScale;
      std::vector<UiLayoutRect>& mOut;
      std::vector<State> mState;
    };
  } // namespace

  bool SolveUiLayout(
    const std::vector<UiLayoutNode>& nodes,
    const UiLayoutRect& root,
    const float scale,
    std::vector<UiLayoutRect>& out
  )
  {
    Solver solver(nodes, root, scale, out);
    return solver.Run();
  }
} // namespace moho::ui

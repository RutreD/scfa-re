// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: Lua's shape layer tables read into UiShapeLayer (UiShape.h).

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>

#include "lua/LuaObject.h"
#include "moho/lua/SCR_Color.h"
#include "moho/ui/UiShape.h"

namespace moho
{
  namespace
  {
    /**
     * A shape's numbers are design units around a control: anything past this is a mistake, and a NaN or a huge
     * value would give a quad that covers the screen (or none) every frame.
     */
    constexpr float kMaxMagnitude = 16384.0f;
    /**
     * Widths and blurs set how far a shape's quad reaches past its box (UiShapeBuild).
     */
    constexpr float kMaxReach = 256.0f;

    bool Usable(
      const float v
    )
    {
      return std::isfinite(v) && std::fabs(v) <= kMaxMagnitude;
    }

    float Saturate(
      const float v
    )
    {
      return std::clamp(v, 0.0f, 1.0f);
    }

    int Absolute(
      lua_State* const L,
      const int index
    )
    {
      return index < 0 ? lua_gettop(L) + index + 1 : index;
    }

    /**
     * Pushes `table[key]`.
     */
    void PushField(
      lua_State* const L,
      const int table,
      const char* const key
    )
    {
      lua_pushstring(L, key);
      lua_rawget(L, table);
    }

    bool NumberField(
      lua_State* const L,
      const int table,
      const char* const key,
      float& out,
      std::string& why
    )
    {
      PushField(L, table, key);
      bool ok = true;
      if (lua_isnumber(L, -1)) {
        out = static_cast<float>(lua_tonumber(L, -1));
        if (!Usable(out)) {
          why = std::string("'") + key + "' must be a finite number within 16384";
          ok = false;
        }
      } else if (!lua_isnil(L, -1)) {
        why = std::string("'") + key + "' must be a number";
        ok = false;
      }
      lua_pop(L, 1);
      return ok;
    }

    bool ParseColorAt(
      lua_State* const L,
      const int index,
      const char* const key,
      std::uint32_t& out,
      std::string& why
    )
    {
      const char* const text = lua_isstring(L, index) ? lua_tostring(L, index) : nullptr;
      if (text == nullptr || !SCR_ParseColor(text, &out)) {
        why = std::string("'") + key + "' must be a colour";
        return false;
      }
      return true;
    }

    bool ColorField(
      lua_State* const L,
      const int table,
      const char* const key,
      std::uint32_t& out,
      std::string& why
    )
    {
      PushField(L, table, key);
      bool ok = true;
      if (!lua_isnil(L, -1)) {
        ok = ParseColorAt(L, lua_gettop(L), key, out, why);
      }
      lua_pop(L, 1);
      return ok;
    }

    /**
     * A number, or a table of up to `count` numbers, into `out`; a single number fills every slot.
     */
    bool NumbersField(
      lua_State* const L,
      const int table,
      const char* const key,
      float* const out,
      const int count,
      int* const read,
      std::string& why
    )
    {
      PushField(L, table, key);
      bool ok = true;
      if (lua_isnumber(L, -1)) {
        const auto v = static_cast<float>(lua_tonumber(L, -1));
        if (!Usable(v)) {
          lua_pop(L, 1);
          why = std::string("'") + key + "' must be a finite number within 16384";
          return false;
        }
        std::fill(out, out + count, v);
        if (read != nullptr) {
          *read = count;
        }
      } else if (lua_istable(L, -1)) {
        const int list = lua_gettop(L);
        int n = 0;
        for (; n < count; ++n) {
          lua_rawgeti(L, list, n + 1);
          if (lua_isnil(L, -1)) {
            lua_pop(L, 1);
            break;
          }
          if (!lua_isnumber(L, -1) || !Usable(static_cast<float>(lua_tonumber(L, -1)))) {
            lua_pop(L, 1);
            why = std::string("'") + key + "' must hold finite numbers within 16384";
            ok = false;
            break;
          }
          out[n] = static_cast<float>(lua_tonumber(L, -1));
          lua_pop(L, 1);
        }
        if (read != nullptr) {
          *read = n;
        }
      } else if (!lua_isnil(L, -1)) {
        why = std::string("'") + key + "' must be a number or a table of numbers";
        ok = false;
      }
      lua_pop(L, 1);
      return ok;
    }
  } // namespace

  bool UiShapeLayerFromLua(
    lua_State* const L,
    const int index,
    UiShapeLayer& layer,
    std::string& why
  )
  {
    const int t = Absolute(L, index);
    if (!lua_istable(L, t)) {
      why = "a shape layer must be a table";
      return false;
    }
    layer = UiShapeLayer{};

    PushField(L, t, "kind");
    if (lua_isstring(L, -1)) {
      const char* const kind = lua_tostring(L, -1);
      if (std::strcmp(kind, "box") == 0) {
        layer.mKind = UiShapeKind::Box;
      } else if (std::strcmp(kind, "line") == 0) {
        layer.mKind = UiShapeKind::Line;
      } else if (std::strcmp(kind, "circle") == 0) {
        layer.mKind = UiShapeKind::Circle;
      } else {
        lua_pop(L, 1);
        why = std::string("unknown shape kind '") + kind + "'";
        return false;
      }
    } else if (!lua_isnil(L, -1)) {
      lua_pop(L, 1);
      why = "'kind' must be 'box', 'line' or 'circle'";
      return false;
    }
    lua_pop(L, 1);

    float inset = 0.0f;
    if (!NumberField(L, t, "inset", inset, why)) {
      return false;
    }
    std::fill(layer.mInset, layer.mInset + 4, inset);
    static constexpr const char* kEdges[4] = {"l", "t", "r", "b"};
    for (int i = 0; i < 4; ++i) {
      if (!NumberField(L, t, kEdges[i], layer.mInset[i], why)) {
        return false;
      }
    }

    if (!NumberField(L, t, "w", layer.mBoxWidth, why) || !NumberField(L, t, "h", layer.mBoxHeight, why)) {
      return false;
    }

    float corners[4] = {};
    if (!NumbersField(L, t, "cut", corners, 4, nullptr, why)) {
      return false;
    }
    float rounds[4] = {};
    if (!NumbersField(L, t, "round", rounds, 4, nullptr, why)) {
      return false;
    }
    for (int i = 0; i < 4; ++i) {
      layer.mCorners[i] = rounds[i] > 0.0f ? -rounds[i] : std::max(corners[i], 0.0f);
    }

    float notch[2] = {};
    int notchCount = 0;
    if (!NumbersField(L, t, "notch", notch, 2, &notchCount, why)) {
      return false;
    }
    if (notchCount == 2) {
      layer.mNotchHalf = std::max(notch[0], 0.0f);
      layer.mNotchDepth = std::max(notch[1], 0.0f);
    }

    // fill: one colour, { top, bottom }, or { top, middle, bottom } with the middle at `fillMidAt` (0.5)
    PushField(L, t, "fill");
    if (lua_istable(L, -1)) {
      const int list = lua_gettop(L);
      std::uint32_t stops[3] = {};
      int count = 0;
      bool ok = true;
      for (; count < 3 && ok; ++count) {
        lua_rawgeti(L, list, count + 1);
        if (lua_isnil(L, -1)) {
          lua_pop(L, 1);
          break;
        }
        ok = ParseColorAt(L, lua_gettop(L), "fill", stops[count], why);
        lua_pop(L, 1);
      }
      lua_pop(L, 1);
      if (!ok || count == 0) {
        if (ok) {
          why = "'fill' needs at least one colour";
        }
        return false;
      }
      layer.mFillTop = stops[0];
      layer.mFillBottom = stops[count - 1];
      if (count == 3) {
        layer.mFillMid = stops[1];
        layer.mFillMidAt = 0.5f;
      }
    } else if (!lua_isnil(L, -1)) {
      const bool ok = ParseColorAt(L, lua_gettop(L), "fill", layer.mFillTop, why);
      lua_pop(L, 1);
      if (!ok) {
        return false;
      }
      layer.mFillBottom = layer.mFillTop;
    } else {
      lua_pop(L, 1);
    }
    if (!NumberField(L, t, "fillMidAt", layer.mFillMidAt, why)) {
      return false;
    }

    float washAlpha = 1.0f;
    if (
      !ColorField(L, t, "scan", layer.mScanColor, why) || !NumberField(L, t, "scanPeriod", layer.mScanPeriod, why) ||
      !NumberField(L, t, "line", layer.mCoreWidth, why) || !ColorField(L, t, "core", layer.mCoreColor, why) ||
      !ColorField(L, t, "glow", layer.mGlowColor, why) || !NumberField(L, t, "halo", layer.mHaloWidth, why) ||
      !NumberField(L, t, "intensity", layer.mGlow, why) || !NumberField(L, t, "wash", layer.mWashWidth, why) ||
      !ColorField(L, t, "washColor", layer.mWashColor, why) || !NumberField(L, t, "washAlpha", washAlpha, why) ||
      !NumberField(L, t, "washBlur", layer.mWashBlur, why) || !NumberField(L, t, "haloBlur", layer.mHaloBlur, why) ||
      !NumberField(L, t, "edge", layer.mEdgeWidth, why) || !ColorField(L, t, "edgeColor", layer.mEdgeColor, why) ||
      !NumberField(L, t, "shadow", layer.mShadowBlur, why) ||
      !NumberField(L, t, "shadowDrop", layer.mShadowDrop, why) ||
      !NumberField(L, t, "shadowAlpha", layer.mShadowAlpha, why) || !NumberField(L, t, "alpha", layer.mAlpha, why)
    ) {
      return false;
    }
    for (float* const width :
         {&layer.mCoreWidth,
          &layer.mHaloWidth,
          &layer.mHaloBlur,
          &layer.mWashWidth,
          &layer.mWashBlur,
          &layer.mEdgeWidth,
          &layer.mShadowBlur}) {
      *width = std::clamp(*width, 0.0f, kMaxReach);
    }
    layer.mShadowDrop = std::clamp(layer.mShadowDrop, -kMaxReach, kMaxReach);
    if (layer.mWashWidth > 0.0f && layer.mWashColor == 0u) {
      layer.mWashColor = layer.mGlowColor; // the light the tube gives off
    }
    const float washA = static_cast<float>(layer.mWashColor >> 24u) * Saturate(washAlpha);
    layer.mWashColor = (layer.mWashColor & 0x00FFFFFFu) | (static_cast<std::uint32_t>(washA + 0.5f) << 24u);
    if (layer.mCoreWidth > 0.0f && layer.mCoreColor == 0u) {
      layer.mCoreColor = layer.mGlowColor; // one colour for a plain line
    }

    float anchor[2] = {};
    if (!NumbersField(L, t, "anchor", anchor, 2, nullptr, why)) {
      return false;
    }
    for (int i = 0; i < 4; ++i) {
      layer.mAnchors[i * 2] = Saturate(anchor[0]);
      layer.mAnchors[i * 2 + 1] = Saturate(anchor[1]);
    }
    // points: flat numbers from the layer's anchor, or one table per point { x, y[, anchorX, anchorY] }
    const int maxPoints = layer.mKind == UiShapeKind::Circle ? 3 : 8;
    int pointValues = 0;
    PushField(L, t, "points");
    bool perPoint = false;
    if (lua_istable(L, -1)) {
      lua_rawgeti(L, -1, 1);
      perPoint = lua_istable(L, -1);
      lua_pop(L, 1);
    }
    if (perPoint) {
      if (layer.mKind == UiShapeKind::Circle) {
        lua_pop(L, 1);
        why = "a circle takes 'points' = { x, y, radius }";
        return false;
      }
      const int list = lua_gettop(L);
      for (int i = 0; i < 4; ++i) {
        lua_rawgeti(L, list, i + 1);
        if (!lua_istable(L, -1)) {
          lua_pop(L, 1);
          break;
        }
        const int point = lua_gettop(L);
        float values[4] = {0.0f, 0.0f, layer.mAnchors[i * 2], layer.mAnchors[i * 2 + 1]};
        int read = 0;
        for (; read < 4; ++read) {
          lua_rawgeti(L, point, read + 1);
          const bool number = lua_isnumber(L, -1) != 0 && Usable(static_cast<float>(lua_tonumber(L, -1)));
          if (number) {
            values[read] = static_cast<float>(lua_tonumber(L, -1));
          }
          lua_pop(L, 1);
          if (!number) {
            break;
          }
        }
        lua_pop(L, 1); // the point
        if (read < 2) {
          lua_pop(L, 1); // the list
          why = "each point needs { x, y[, anchorX, anchorY] }";
          return false;
        }
        layer.mPoints[i * 2] = values[0];
        layer.mPoints[i * 2 + 1] = values[1];
        layer.mAnchors[i * 2] = Saturate(values[2]);
        layer.mAnchors[i * 2 + 1] = Saturate(values[3]);
        pointValues += 2;
      }
      lua_pop(L, 1); // the list
    } else {
      lua_pop(L, 1);
      if (!NumbersField(L, t, "points", layer.mPoints, maxPoints, &pointValues, why)) {
        return false;
      }
    }
    if (layer.mKind == UiShapeKind::Line) {
      layer.mPointCount = pointValues / 2;
      if (layer.mPointCount < 2) {
        why = "a line needs 'points' with at least two points";
        return false;
      }
    } else if (layer.mKind == UiShapeKind::Circle && pointValues != 3) {
      why = "a circle needs 'points' = { x, y, radius }";
      return false;
    }
    return true;
  }
} // namespace moho

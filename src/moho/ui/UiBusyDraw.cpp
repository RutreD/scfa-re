// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: the busy spinner's drawing and switch (UiBusy.h).

#include "moho/ui/UiBusy.h"
#include "platform/NanSign.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <limits>
#include <string>

#include "lua/LuaObject.h"
#include "moho/console/TConVarbool.h"
#include "moho/lua/CScrLuaBinder.h"
#include "moho/lua/CScrLuaInitForm.h"
#include "moho/render/d3d/CD3DFont.h"
#include "moho/render/font/MsdfTextGpuRenderer.h"
#include "moho/ui/UiPrivate.h"
#include "moho/ui/UiPlacement.h"
#include "moho/ui/UiShape.h"
#include "moho/script/CScriptEvent.h"

namespace moho
{
  bool ui_BusyIndicator = false;

  TConVar<bool> gTConVar_ui_BusyIndicator(
    "ui_BusyIndicator",
    "While slow frames (over 0.2 s each) fill 0.7 s of the last second, the engine draws a small box with a turning "
    "spinner and a line under the Diplomacy tab (1); 0, the default, never draws it: the controls show their own "
    "work instead. For diagnosing slow frames.",
    &ui_BusyIndicator
  );

  namespace
  {
    [[nodiscard]] double SteadySeconds()
    {
      using Clock = std::chrono::steady_clock;
      return std::chrono::duration<double>(Clock::now().time_since_epoch()).count();
    }

    [[nodiscard]] std::uint32_t WithAlpha(
      const std::uint32_t rgb,
      const float alpha
    )
    {
      const auto a = static_cast<std::uint32_t>(std::lround(std::clamp(alpha, 0.0f, 1.0f) * 255.0f));
      return (a << 24) | (rgb & 0x00FFFFFFu);
    }

    /**
     * A filled circle centred at x, y (screen pixels) of `radius`.
     */
    [[nodiscard]] UiShapeLayer Dot(
      const float x,
      const float y,
      const float radius,
      const std::uint32_t color
    )
    {
      UiShapeLayer layer;
      layer.mKind = UiShapeKind::Circle;
      layer.mPoints[0] = x;
      layer.mPoints[1] = y;
      layer.mPoints[2] = radius;
      layer.mFillTop = color;
      layer.mFillBottom = color;
      return layer;
    }
    /**
     * What Lua told the engine (ScfaUi_BusyBox): the control the box hangs under, the words, the look.
     */
    struct BusyBoxSpec
    {
      WeakPtr<CMauiControl> mAnchor;
      std::string mText = "Catching up: the main thread is lagging";
      bool mRemastered = false;
      std::uint32_t mLight = 0xFF8ED3DEu;
    };

    BusyBoxSpec& Spec()
    {
      static BusyBoxSpec spec; // the interface's thread only
      return spec;
    }

    /**
     * ScfaUi_BusyBox(control|nil, text, remastered, lightArgb)
     */
    int BusyBoxBody(
      LuaPlus::LuaState* const state
    )
    {
      lua_State* const L = state->m_state;
      BusyBoxSpec& spec = Spec();
      CMauiControl* control = nullptr;
      if (lua_istable(L, 1)) {
        control = SCR_FromLua_CMauiControl(LuaPlus::LuaObject(LuaPlus::LuaStackObject(state, 1)), state);
      }
      spec.mAnchor.ResetFromObject(control);
      if (const char* const text = lua_tostring(L, 2); text != nullptr) {
        spec.mText = text;
      }
      spec.mRemastered = lua_toboolean(L, 3) != 0;
      if (lua_isnumber(L, 4)) {
        spec.mLight = static_cast<std::uint32_t>(static_cast<std::int64_t>(lua_tonumber(L, 4)));
      }
      return 0;
    }

    int BusyBoxBinding(
      lua_State* const luaContext
    )
    {
      LuaPlus::LuaState* const state = SCR_ResolveBindingState(luaContext);
      return state != nullptr && state->m_state != nullptr ? BusyBoxBody(state) : 0;
    }

    CScrLuaBinder sBusyBoxBinder(
      SCR_UserLuaInitSet(),
      "ScfaUi_BusyBox",
      &BusyBoxBinding,
      nullptr,
      "<global>",
      "ScfaUi_BusyBox(control, text, remastered, lightArgb) - where the box the engine shows while the window stalls "
      "hangs (under control; the screen's top middle when nil), its words and its look."
    );

    [[nodiscard]] bool Queue(
      MsdfTextGpuRenderer& renderer,
      CD3DPrimBatcher& batcher,
      const UiShapeLayer& layer,
      const float alpha
    )
    {
      UiShapeQuad quad;
      return UiShapeBuild(layer, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, quad) &&
        renderer.QueueShape(batcher, quad, WithAlpha(0xFFFFFFu, alpha));
    }
  } // namespace

  void UI_DrawBusyIndicator(
    const int head,
    CD3DPrimBatcher& batcher,
    const float width,
    const float height
  )
  {
    static UiBusyState sState; // the interface draws on one thread, head 0 once a frame
    if (head != 0) {
      return;
    }
    const double now = SteadySeconds();
    const float alpha = sState.OnFrame(now);
    MsdfTextGpuRenderer& renderer = MsdfTextGpuRenderer::Get();
    if (!ui_BusyIndicator || alpha <= 0.0f || !renderer.IsActive() || width <= 0.0f || height <= 0.0f) {
      return;
    }
    const BusyBoxSpec& spec = Spec();
    const float scale = std::max(UiShapeGlobalScale(), 0.5f);
    // the box's top middle: under the anchor (Diplomacy), at its place even while it is hidden; else the screen's top
    float cx = std::floor(width * 0.5f);
    float top = std::floor(80.0f * scale);
    if (CMauiControl* const anchor = spec.mAnchor.GetObjectPtr(); anchor != nullptr) {
      const UiPlacement placement = UI_PlacementInUnits(anchor);
      const float left = anchor->Layout(moho::CMauiControl::kLayoutLeft) * placement.mScale + placement.mX;
      const float right = anchor->Layout(moho::CMauiControl::kLayoutRight) * placement.mScale + placement.mX;
      const float bottom = anchor->Layout(moho::CMauiControl::kLayoutBottom) * placement.mScale + placement.mY;
      if (std::isfinite(left) && std::isfinite(right) && std::isfinite(bottom)) {
        cx = std::floor((left + right) * 0.5f);
        top = std::floor(bottom + 6.0f * scale);
      }
    }
    static CountedPtr<CD3DFont> sFont;
    static int sFontPoints = 0;
    const int points = std::max(1, static_cast<int>(std::lround(12.0f * scale)));
    if (sFont.tex == nullptr || sFontPoints != points) {
      sFont = CD3DFont::Create(points, "Arial");
      sFontPoints = points;
    }
    CD3DFont* const font = sFont.tex;
    if (font == nullptr) {
      return;
    }
    const float textWidth = font->GetAdvance(spec.mText.c_str(), -1);
    const float pad = std::floor(10.0f * scale);
    const float ring = 7.0f * scale; // the spinner's radius
    const float boxHeight = std::floor(26.0f * scale);
    const float boxWidth = std::floor(pad + ring * 2.0f + 8.0f * scale + textWidth + pad);
    const float left = std::floor(std::clamp(cx - boxWidth * 0.5f, 0.0f, std::max(0.0f, width - boxWidth)));
    top = std::clamp(top, 0.0f, std::max(0.0f, height - boxHeight));

    UiShapeLayer box;
    box.mKind = UiShapeKind::Box;
    box.mInset[0] = left;
    box.mInset[1] = top;
    box.mBoxWidth = boxWidth;
    box.mBoxHeight = boxHeight;
    if (spec.mRemastered) {
      // glass in the side's light: a dark fill, a dark rim and the light's line along the outline
      const float cut = 6.0f * scale;
      box.mCorners[0] = box.mCorners[1] = box.mCorners[2] = box.mCorners[3] = cut;
      box.mFillTop = WithAlpha(0x0A161Bu, 0.92f);
      box.mFillBottom = WithAlpha(0x05090Cu, 0.92f);
      box.mEdgeColor = WithAlpha(0x000000u, 0.6f);
      box.mEdgeWidth = 1.0f;
      box.mCoreColor = spec.mLight;
      box.mGlowColor = spec.mLight;
      box.mCoreWidth = 1.2f * scale;
      box.mHaloWidth = 4.0f * scale;
      box.mHaloBlur = 2.5f * scale;
      box.mGlow = 0.6f;
    } else {
      // the original look's dark panel with a grey rim
      box.mFillTop = box.mFillBottom = WithAlpha(0x000000u, 0.8f);
      box.mEdgeColor = 0xFF5A6A70u;
      box.mEdgeWidth = std::max(1.0f, std::floor(scale));
    }
    if (!Queue(renderer, batcher, box, alpha)) {
      return;
    }
    // the spinner, small, left of the words
    constexpr float kTwoPi = 6.28318531f;
    const float sx = left + pad + ring;
    const float sy = top + boxHeight * 0.5f;
    const std::uint32_t dotRgb = spec.mRemastered ? (spec.mLight & 0x00FFFFFFu) : 0xE6E6E6u;
    for (int i = 0; i < kUiBusyDots; ++i) {
      const float angle = kTwoPi * static_cast<float>(i) / static_cast<float>(kUiBusyDots) - kTwoPi * 0.25f;
      const UiShapeLayer dot = Dot(
        sx + std::cos(angle) * ring,
        sy + std::sin(angle) * ring,
        1.4f * scale,
        WithAlpha(dotRgb, UiBusyDotAlpha(i, now))
      );
      if (!Queue(renderer, batcher, dot, alpha)) {
        return;
      }
    }
    // the words, centred on the box's height
    const float baseline = std::floor(sy + (font->mAscent - (font->mHeight - font->mAscent)) * 0.5f);
    const Vector3f origin{std::floor(sx + ring + 8.0f * scale), baseline, 0.0f};
    (void)font->Render(
      spec.mText.c_str(),
      &batcher,
      origin,
      Vector3f{1.0f, 0.0f, 0.0f},
      Vector3f{0.0f, -1.0f, 0.0f},
      WithAlpha(spec.mRemastered ? 0xEEF4F5u : 0xE0E0E0u, alpha),
      1.0f,
      platform::kPositiveNaN
    );
  }
} // namespace moho

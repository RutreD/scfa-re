// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ui/UiPrivate.h"

#include <cmath>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "moho/misc/FileWaitHandleSet.h"
#include "moho/render/font/MsdfFontCheck.h"
#include "moho/render/font/MsdfFontRegistry.h"
#include "moho/render/font/MsdfTextGpuRenderer.h"

namespace
{
  constexpr const char* kInternalCreateTextHelpText = "InternalCreateText(luaobj,parent)";
  constexpr const char* kCMauiTextSetNewFontHelpText = "Text:SetNewFont(family, pointsize)";
  constexpr const char* kCMauiTextGetTextHelpText = "string Text:GetText()";
  constexpr const char* kCMauiTextSetNewColorHelpText = "Text:SetNewColor(color)";
  constexpr const char* kCMauiTextSetDropShadowHelpText = "Text:SetDropShadow(bool)";
  constexpr const char* kCMauiTextSetCenteredHorizontallyHelpText = "Text:SetCenteredHorizontally(bool)";
  constexpr const char* kCMauiTextSetCenteredVerticallyHelpText = "Text:SetCenteredVertically(bool)";
  constexpr const char* kCMauiTextSetNewClipToWidthHelpText =
    "SetNewClipToWidth(bool) - will cause the control to only render as many charachters as fit in its width";
  constexpr const char* kCMauiTextSetTextHelpText = "CMauiText:SetText(text)";
  constexpr const char* kCMauiTextGetStringAdvanceHelpText =
    "number Text:GetAdvance(string) - get the advance of a string using the same font as the text control";
  constexpr const char* kCMauiTextSetTextScaleHelpText =
    "Text:SetTextScale(scale[, pivotX, pivotY]) - draw the text larger or smaller without moving the layout. The "
    "pivots say which point of the control stays put, 0 to 1 across it; the middle by default";
  constexpr const char* kCMauiTextGetTextScaleHelpText = "number Text:GetTextScale()";
  constexpr const char* kCMauiTextSetEllipsisHelpText =
    "Text:SetEllipsis(bool) - with SetClipToWidth, a text wider than the control ends in '...' at the last whole "
    "character that fits, instead of being cut through a letter";
  constexpr const char* kLoadFontHelpText =
    "string LoadFont(path) - load a .ttf or .otf under /mods/<mod>/fonts/ and return the family to pass to SetFont, "
    "or nil when it is refused";

  /**
   * Added in our engine implementation: a text control's draw scale. Only
   * controls with a scale are here, so the rest pay one load per draw.
   */
  struct STextScale
  {
    float mScale = 1.0f;
    float mPivotX = 0.5f;
    float mPivotY = 0.5f;
  };
  std::map<const moho::CMauiText*, STextScale> sTextScales;

  constexpr float kMaxTextScale = 64.0f;

  /**
   * Added in our engine implementation: the shortened text of a control with SetEllipsis, kept until its text, width
   * or font change. Only such controls are here.
   */
  struct STextEllipsis
  {
    std::string mSource;
    std::string mShown;
    float mWidth = -1.0f;
    const moho::CD3DFont* mFont = nullptr;
  };
  std::map<const moho::CMauiText*, STextEllipsis> sTextEllipses;

  /**
   * The text cut to `width` with "..." after the last whole UTF-8 character that fits; the text itself when it fits.
   */
  void FitEllipsis(
    STextEllipsis& fit,
    moho::CD3DFont* const font,
    const char* const text,
    const float width
  )
  {
    fit.mSource = text;
    fit.mWidth = width;
    fit.mFont = font;
    fit.mShown = fit.mSource;
    if (!(width > 0.0f) || font->GetAdvance(text, 0) <= width) {
      return;
    }
    constexpr const char* kDots = "...";
    // the byte offsets where a character starts; the longest prefix ending before one of them that fits with the dots
    std::vector<std::size_t> starts;
    for (std::size_t at = 1; at < fit.mSource.size(); ++at) {
      if ((static_cast<unsigned char>(fit.mSource[at]) & 0xC0u) != 0x80u) {
        starts.push_back(at);
      }
    }
    std::size_t low = 0;
    std::size_t high = starts.size();
    while (low < high) {
      const std::size_t middle = (low + high + 1) / 2;
      const std::string trial = fit.mSource.substr(0, starts[middle - 1]) + kDots;
      if (font->GetAdvance(trial.c_str(), 0) <= width) {
        low = middle;
      } else {
        high = middle - 1;
      }
    }
    std::size_t keep = low > 0 ? starts[low - 1] : 0;
    while (keep > 0 && fit.mSource[keep - 1] == ' ') {
      --keep;
    }
    fit.mShown = fit.mSource.substr(0, keep) + kDots;
  }

} // namespace

scfa::RType* moho::CMauiText::sType = nullptr;

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_InternalCreateTextL`.
 */
int moho::cfunc_InternalCreateText(
  lua_State* const luaContext
)
{
  return cfunc_InternalCreateTextL(ResolveBindingState(luaContext));
}

/**
 * Publishes the global `InternalCreateText(...)` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_InternalCreateText_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "InternalCreateText",
    &moho::cfunc_InternalCreateText,
    nullptr,
    "<global>",
    kInternalCreateTextHelpText
  );
  return &binder;
}

/**
 * Reads `(luaobj,parent)`, constructs one `CMauiText`, dispatches `OnInit`,
 * and pushes the created control object.
 */
int moho::cfunc_InternalCreateTextL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 2, kInternalCreateTextHelpText);

  LuaPlus::LuaObject parentObject(LuaPlus::LuaStackObject(state, 2));
  CMauiControl* const parentControl = SCR_FromLua_CMauiControl(parentObject, state);

  LuaPlus::LuaObject luaObject(LuaPlus::LuaStackObject(state, 1));
  auto* const text = AllocateZeroedUiObject<CMauiText>(0x194u);
  new (text) CMauiText(&luaObject, parentControl);
  text->DoInit();
  text->mLuaObj.PushStack(state);
  return 1;
}

/**
 * Constructs one text control from Lua object + parent lanes and initializes
 * text/font/lazy-var runtime fields.
 */
moho::CMauiText::CMauiText(
  LuaPlus::LuaObject* const luaObject,
  CMauiControl* const parent
)
  : CMauiControl(luaObject, parent, "text")
  , mFont(nullptr)
  , mText()
  , mColor(0xFFFFFFFFu)
  , mDropShadow(false)
  , mClipToWidth(false)
  , mCenteredHorizontally(false)
  , mCenteredVertically(false)
  , mTextAdvanceLV(LuaStateOf(luaObject))
  , mFontAscentLV(LuaStateOf(luaObject))
  , mFontDescentLV(LuaStateOf(luaObject))
  , mFontExternalLeadingLV(LuaStateOf(luaObject))
{
  LuaPlus::LuaObject& controlLuaObject = mLuaObj;
  controlLuaObject.SetObject("TextAdvance", &mTextAdvanceLV);
  controlLuaObject.SetObject("FontAscent", &mFontAscentLV);
  controlLuaObject.SetObject("FontDescent", &mFontDescentLV);
  controlLuaObject.SetObject("FontExternalLeading", &mFontExternalLeadingLV);
}

/**
 * Destroys the four lazy-var LuaObject lanes (external-leading, descent, ascent, text-advance), tidies the cached text
 * string, releases the intrusive font reference, then falls through to the base CMauiControl destructor.
 */
moho::CMauiText::~CMauiText()
{
  // `mFont` is a raw pointer here, so the release runs from the body, ahead of
  // them.
  ReleaseIntrusiveFont(mFont);
  sTextScales.erase(this);
  sTextEllipses.erase(this);
}

/**
 * Rebinds text font lane and refreshes cached text/font metric lazy-vars.
 */
void moho::CMauiText::SetNewFont(
  CD3DFont* const font
)
{
  LookChanged();
  AssignIntrusiveFont(mFont, font);

  if (mFont != nullptr) {
    const float advance = mFont->GetAdvance(mText.c_str(), 0);
    CScriptLazyVar_float::SetValue(&mTextAdvanceLV, advance);
    CScriptLazyVar_float::SetValue(&mFontAscentLV, mFont->mAscent);
    CScriptLazyVar_float::SetValue(&mFontDescentLV, mFont->mDescent);
    CScriptLazyVar_float::SetValue(&mFontExternalLeadingLV, mFont->mExternalLeading);
  } else {
    CScriptLazyVar_float::SetValue(&mTextAdvanceLV, 0.0f);
    CScriptLazyVar_float::SetValue(&mFontAscentLV, 0.0f);
    CScriptLazyVar_float::SetValue(&mFontDescentLV, 0.0f);
    CScriptLazyVar_float::SetValue(&mFontExternalLeadingLV, 0.0f);
  }
}

/**
 * Stores one new text lane and refreshes cached text-advance width when a
 * font is bound.
 */
void moho::CMauiText::SetText(
  const char* const text
)
{
  const char* const safeText = text != nullptr ? text : "";
  if (std::strcmp(mText.c_str(), safeText) != 0) {
    LookChanged();
  }
  mText.assign_owned(safeText);

  if (mFont != nullptr) {
    const float advance = mFont->GetAdvance(mText.c_str(), 0);
    CScriptLazyVar_float::SetValue(&mTextAdvanceLV, advance);
  }
}

/**
 * Logs this text control label, color lane, and current text payload.
 */
void moho::CMauiText::Dump()
{
  CMauiControl::Dump();

  scfa::Logf("CMauiText");
  scfa::Logf("Color = %#08X", mColor);
  scfa::Logf("Text = %s", mText.c_str());
}

/**
 * Renders this text control's string. Horizontal origin is centered (and back-shifted by half the measured advance)
 * when mCenteredHorizontally is set, otherwise the left edge.
 */
void moho::CMauiText::DoRender(
  CD3DPrimBatcher* const primBatcher,
  const std::int32_t drawMask
)
{
  (void)drawMask;

  CD3DFont* const font = mFont;
  if (font == nullptr) {
    return;
  }

  const char* text = mText.c_str();

  // Added in our engine implementation (issue #304): a mod's font gets its own metrics when its atlas arrives,
  // after Lua laid out this control with the default font's, so the values Lua reads catch up here.
  if (font->IsModFont()) {
    const float advance = font->GetAdvance(text, 0);
    if (
      advance != CScriptLazyVar_float::GetValue(&mTextAdvanceLV) ||
      font->mAscent != CScriptLazyVar_float::GetValue(&mFontAscentLV)
    ) {
      SetNewFont(font);
    }
  }

  if (*text == '\0') {
    return; // nothing to draw
  }

  // Added in our engine implementation: SetEllipsis ends a text too wide for its clipped control in "...".
  if (mClipToWidth && !sTextEllipses.empty()) {
    const auto ellipsis = sTextEllipses.find(this);
    if (ellipsis != sTextEllipses.end()) {
      STextEllipsis& fit = ellipsis->second;
      const float width = Layout(kLayoutWidth);
      if (fit.mWidth != width || fit.mFont != font || fit.mSource != mText) {
        FitEllipsis(fit, font, text, width);
      }
      text = fit.mShown.c_str();
    }
  }

  // Horizontal origin.
  float originX;
  if (mCenteredHorizontally) {
    const float advance = font->GetAdvance(text, 0);
    const float left = Layout(kLayoutLeft);
    originX = Layout(kLayoutWidth) * 0.5f + left - 0.5f * advance;
  } else {
    originX = Layout(kLayoutLeft);
  }

  // Baseline Y.
  float baselineY;
  if (mCenteredVertically) {
    const float centeredAscent = font->mAscent - font->mInternalLeading;
    const float top = Layout(kLayoutTop);
    baselineY = Layout(kLayoutHeight) * 0.5f + 0.5f * centeredAscent + top;
  } else {
    const float top = Layout(kLayoutTop);
    baselineY = font->mAscent + top;
  }

  // Added in our engine implementation: `SetTextScale`. The text grows around its pivot in the control, without
  // touching the layout.
  float textScale = 1.0f;
  float pivotX = 0.0f;
  float pivotY = 0.0f;
  if (!sTextScales.empty()) {
    const auto scaled = sTextScales.find(this);
    if (scaled != sTextScales.end()) {
      textScale = scaled->second.mScale;
      if (textScale <= 0.0f) {
        return;
      }
      pivotX = Layout(kLayoutLeft) + Layout(kLayoutWidth) * scaled->second.mPivotX;
      pivotY = Layout(kLayoutTop) + Layout(kLayoutHeight) * scaled->second.mPivotY;
      originX = pivotX + (originX - pivotX) * textScale;
      baselineY = pivotY + (baselineY - pivotY) * textScale;
    }
  }

  const moho::math::Vector3f xAxis{textScale, 0.0f, 0.0f};
  const moho::math::Vector3f yAxis{0.0f, -textScale, 0.0f};

  // Optional drop shadow, offset by (+1, +1).
  if (mDropShadow) {
    const std::uint32_t shadowColor = this->AdjustARGBAlpha(mColor & 0xFF000000u);
    const float shadowMaxAdvance = mClipToWidth ? Layout(kLayoutWidth) : scfa::NaN;
    const moho::math::Vector3f shadowOrigin{originX + textScale, baselineY + textScale, 0.0f};
    if (!mRetainedShadow) {
      mRetainedShadow = std::make_shared<MsdfRetainedText>();
    }
    (void)font->RenderRetained(
      *mRetainedShadow, text, primBatcher, shadowOrigin, xAxis, yAxis, shadowColor, shadowMaxAdvance
    );
  }

  // Main text run.
  const float maxAdvance = mClipToWidth ? Layout(kLayoutWidth) : scfa::NaN;

  const float alphaScaled = mAlpha * -255.0f;
  const std::uint32_t alphaMagnitude = static_cast<std::uint32_t>(static_cast<std::int64_t>(alphaScaled));
  const std::uint32_t color = (mColor & 0x00FFFFFFu) - (alphaMagnitude << 24);

  const moho::math::Vector3f origin{originX, baselineY, 0.0f};
  if (!mRetainedText) {
    mRetainedText = std::make_shared<MsdfRetainedText>();
  }
  (void)font->RenderRetained(*mRetainedText, text, primBatcher, origin, xAxis, yAxis, color, maxAdvance);
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_CMauiTextSetNewFontL`.
 */
int moho::cfunc_CMauiTextSetNewFont(
  lua_State* const luaContext
)
{
  return cfunc_CMauiTextSetNewFontL(ResolveBindingState(luaContext));
}

/**
 * Publishes the `CMauiText:SetNewFont(...)` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CMauiTextSetNewFont_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "SetNewFont",
    &moho::cfunc_CMauiTextSetNewFont,
    &moho::CScrLuaMetatableFactory<moho::CMauiText>::Instance(),
    "CMauiText",
    kCMauiTextSetNewFontHelpText
  );
  return &binder;
}

/**
 * Reads one `CMauiText` plus `(family, pointsize)`, creates one font, and
 * applies it to text runtime lanes.
 */
int moho::cfunc_CMauiTextSetNewFontL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 3, kCMauiTextSetNewFontHelpText);

  LuaPlus::LuaObject textObject(LuaPlus::LuaStackObject(state, 1));
  CMauiText* const textControl = SCR_FromLua_CMauiText(textObject, state);

  LuaPlus::LuaStackObject familyArg(state, 2);
  const char* const familyName = lua_tostring(state->m_state, 2);
  if (familyName == nullptr) {
    LuaPlus::LuaStackObject::TypeError(&familyArg, "string");
  }

  LuaPlus::LuaStackObject pointSizeArg(state, 3);
  if (lua_type(state->m_state, 3) != LUA_TNUMBER) {
    LuaPlus::LuaStackObject::TypeError(&pointSizeArg, "integer");
  }
  const int pointSize = static_cast<int>(lua_tonumber(state->m_state, 3));

  moho::CountedPtr<CD3DFont> createdFont = CD3DFont::Create(pointSize, familyName);
  if (createdFont.tex != nullptr) {
    textControl->SetNewFont(createdFont.tex);
    lua_settop(state->m_state, 1);
  } else {
    lua_pushnil(state->m_state);
    (void)lua_gettop(state->m_state);
  }

  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_CMauiTextSetTextL`.
 */
int moho::cfunc_CMauiTextSetText(
  lua_State* const luaContext
)
{
  return cfunc_CMauiTextSetTextL(ResolveBindingState(luaContext));
}

/**
 * Publishes the `CMauiText:SetText(...)` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CMauiTextSetText_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "SetText",
    &moho::cfunc_CMauiTextSetText,
    &moho::CScrLuaMetatableFactory<moho::CMauiText>::Instance(),
    "CMauiText",
    kCMauiTextSetTextHelpText
  );
  return &binder;
}

/**
 * Reads one `CMauiText` plus text string and updates control text and cached
 * text advance.
 */
int moho::cfunc_CMauiTextSetTextL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 2, kCMauiTextSetTextHelpText);

  LuaPlus::LuaObject textControlObject(LuaPlus::LuaStackObject(state, 1));
  CMauiText* const textControl = SCR_FromLua_CMauiText(textControlObject, state);

  LuaPlus::LuaStackObject textArg(state, 2);
  const char* text = lua_tostring(state->m_state, 2);
  if (text == nullptr) {
    LuaPlus::LuaStackObject::TypeError(&textArg, "string");
    text = "";
  }

  textControl->SetText(text);
  lua_settop(state->m_state, 1);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_CMauiTextGetTextL`.
 */
int moho::cfunc_CMauiTextGetText(
  lua_State* const luaContext
)
{
  return cfunc_CMauiTextGetTextL(ResolveBindingState(luaContext));
}

/**
 * Publishes the `CMauiText:GetText()` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CMauiTextGetText_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "GetText",
    &moho::cfunc_CMauiTextGetText,
    &moho::CScrLuaMetatableFactory<moho::CMauiText>::Instance(),
    "CMauiText",
    kCMauiTextGetTextHelpText
  );
  return &binder;
}

/**
 * Reads one `CMauiText` and returns its current text lane.
 */
int moho::cfunc_CMauiTextGetTextL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 1, kCMauiTextGetTextHelpText);

  LuaPlus::LuaObject textObject(LuaPlus::LuaStackObject(state, 1));
  const CMauiText* const textControl = SCR_FromLua_CMauiText(textObject, state);
  lua_pushstring(state->m_state, textControl->mText.c_str());
  (void)lua_gettop(state->m_state);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_CMauiTextSetNewColorL`.
 */
int moho::cfunc_CMauiTextSetNewColor(
  lua_State* const luaContext
)
{
  return cfunc_CMauiTextSetNewColorL(ResolveBindingState(luaContext));
}

/**
 * Publishes the `CMauiText:SetNewColor(...)` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CMauiTextSetNewColor_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "SetNewColor",
    &moho::cfunc_CMauiTextSetNewColor,
    &moho::CScrLuaMetatableFactory<moho::CMauiText>::Instance(),
    "CMauiText",
    kCMauiTextSetNewColorHelpText
  );
  return &binder;
}

/**
 * Reads one `CMauiText` plus color arg and updates text color lane.
 */
int moho::cfunc_CMauiTextSetNewColorL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 2, kCMauiTextSetNewColorHelpText);

  LuaPlus::LuaObject textObject(LuaPlus::LuaStackObject(state, 1));
  CMauiText* const textControl = SCR_FromLua_CMauiText(textObject, state);

  LuaPlus::LuaObject colorObject(LuaPlus::LuaStackObject(state, 2));
  const std::uint32_t color = SCR_DecodeColor(state, colorObject);
  if (textControl->mColor != color) {
    textControl->LookChanged();
  }
  textControl->mColor = color;
  lua_settop(state->m_state, 1);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CMauiTextSetDropShadowL`.
 */
int moho::cfunc_CMauiTextSetDropShadow(
  lua_State* const luaContext
)
{
  return cfunc_CMauiTextSetDropShadowL(ResolveBindingState(luaContext));
}

/**
 * Publishes the `CMauiText:SetDropShadow(...)` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CMauiTextSetDropShadow_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "SetDropShadow",
    &moho::cfunc_CMauiTextSetDropShadow,
    &moho::CScrLuaMetatableFactory<moho::CMauiText>::Instance(),
    "CMauiText",
    kCMauiTextSetDropShadowHelpText
  );
  return &binder;
}

/**
 * Reads one `CMauiText` plus bool and updates drop-shadow lane.
 */
int moho::cfunc_CMauiTextSetDropShadowL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 2, kCMauiTextSetDropShadowHelpText);

  LuaPlus::LuaObject textObject(LuaPlus::LuaStackObject(state, 1));
  CMauiText* const textControl = SCR_FromLua_CMauiText(textObject, state);

  LuaPlus::LuaStackObject dropShadowArg(state, 2);
  textControl->LookChanged();
  textControl->mDropShadow = LuaPlus::LuaStackObject::GetBoolean(&dropShadowArg);
  lua_settop(state->m_state, 1);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CMauiTextSetCenteredHorizontallyL`.
 */
int moho::cfunc_CMauiTextSetCenteredHorizontally(
  lua_State* const luaContext
)
{
  return cfunc_CMauiTextSetCenteredHorizontallyL(ResolveBindingState(luaContext));
}

/**
 * Publishes the `CMauiText:SetCenteredHorizontally(...)` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CMauiTextSetCenteredHorizontally_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "SetCenteredHorizontally",
    &moho::cfunc_CMauiTextSetCenteredHorizontally,
    &moho::CScrLuaMetatableFactory<moho::CMauiText>::Instance(),
    "CMauiText",
    kCMauiTextSetCenteredHorizontallyHelpText
  );
  return &binder;
}

/**
 * Reads one `CMauiText` plus bool and updates horizontal-centering lane.
 */
int moho::cfunc_CMauiTextSetCenteredHorizontallyL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 2, kCMauiTextSetCenteredHorizontallyHelpText);

  LuaPlus::LuaObject textObject(LuaPlus::LuaStackObject(state, 1));
  CMauiText* const textControl = SCR_FromLua_CMauiText(textObject, state);

  LuaPlus::LuaStackObject centeredArg(state, 2);
  textControl->LookChanged();
  textControl->mCenteredHorizontally = LuaPlus::LuaStackObject::GetBoolean(&centeredArg);
  lua_settop(state->m_state, 1);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CMauiTextSetCenteredVerticallyL`.
 */
int moho::cfunc_CMauiTextSetCenteredVertically(
  lua_State* const luaContext
)
{
  return cfunc_CMauiTextSetCenteredVerticallyL(ResolveBindingState(luaContext));
}

/**
 * Publishes the `CMauiText:SetCenteredVertically(...)` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CMauiTextSetCenteredVertically_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "SetCenteredVertically",
    &moho::cfunc_CMauiTextSetCenteredVertically,
    &moho::CScrLuaMetatableFactory<moho::CMauiText>::Instance(),
    "CMauiText",
    kCMauiTextSetCenteredVerticallyHelpText
  );
  return &binder;
}

/**
 * Reads one `CMauiText` plus bool and updates vertical-centering lane.
 */
int moho::cfunc_CMauiTextSetCenteredVerticallyL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 2, kCMauiTextSetCenteredVerticallyHelpText);

  LuaPlus::LuaObject textObject(LuaPlus::LuaStackObject(state, 1));
  CMauiText* const textControl = SCR_FromLua_CMauiText(textObject, state);

  LuaPlus::LuaStackObject centeredArg(state, 2);
  textControl->LookChanged();
  textControl->mCenteredVertically = LuaPlus::LuaStackObject::GetBoolean(&centeredArg);
  lua_settop(state->m_state, 1);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CMauiTextGetStringAdvanceL`.
 */
int moho::cfunc_CMauiTextGetStringAdvance(
  lua_State* const luaContext
)
{
  return cfunc_CMauiTextGetStringAdvanceL(ResolveBindingState(luaContext));
}

/**
 * Publishes the `CMauiText:GetStringAdvance(...)` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CMauiTextGetStringAdvance_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "GetStringAdvance",
    &moho::cfunc_CMauiTextGetStringAdvance,
    &moho::CScrLuaMetatableFactory<moho::CMauiText>::Instance(),
    "CMauiText",
    kCMauiTextGetStringAdvanceHelpText
  );
  return &binder;
}

/**
 * Reads one `CMauiText` plus string arg and returns measured text advance
 * from the text-control font lane.
 */
int moho::cfunc_CMauiTextGetStringAdvanceL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 2, kCMauiTextGetStringAdvanceHelpText);

  LuaPlus::LuaObject textControlObject(LuaPlus::LuaStackObject(state, 1));
  CMauiText* const textControl = SCR_FromLua_CMauiText(textControlObject, state);

  LuaPlus::LuaStackObject textArg(state, 2);
  const char* const text = lua_tostring(state->m_state, 2);
  if (text == nullptr) {
    LuaPlus::LuaStackObject::TypeError(&textArg, "string");
  }

  CD3DFont* const font = textControl->mFont;
  const float advance = font != nullptr ? font->GetAdvance(text, 0) : 0.0f;
  lua_pushnumber(state->m_state, advance);
  (void)lua_gettop(state->m_state);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CMauiTextSetNewClipToWidthL`.
 */
int moho::cfunc_CMauiTextSetNewClipToWidth(
  lua_State* const luaContext
)
{
  return cfunc_CMauiTextSetNewClipToWidthL(ResolveBindingState(luaContext));
}

/**
 * Publishes the `CMauiText:SetNewClipToWidth(...)` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CMauiTextSetNewClipToWidth_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "SetNewClipToWidth",
    &moho::cfunc_CMauiTextSetNewClipToWidth,
    &moho::CScrLuaMetatableFactory<moho::CMauiText>::Instance(),
    "CMauiText",
    kCMauiTextSetNewClipToWidthHelpText
  );
  return &binder;
}

/**
 * Reads one `CMauiText` plus bool and updates clip-to-width lane.
 */
int moho::cfunc_CMauiTextSetNewClipToWidthL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 2, kCMauiTextSetNewClipToWidthHelpText);

  LuaPlus::LuaObject textObject(LuaPlus::LuaStackObject(state, 1));
  CMauiText* const textControl = SCR_FromLua_CMauiText(textObject, state);

  LuaPlus::LuaStackObject clipArg(state, 2);
  textControl->LookChanged();
  textControl->mClipToWidth = LuaPlus::LuaStackObject::GetBoolean(&clipArg);
  lua_settop(state->m_state, 1);
  return 1;
}

int moho::cfunc_CMauiTextSetTextScale(
  lua_State* const luaContext
)
{
  return cfunc_CMauiTextSetTextScaleL(ResolveBindingState(luaContext));
}

/**
 * Added in our engine implementation: `Text:SetTextScale(scale[, pivotX, pivotY])`. A mod on the shipped game checks
 * that the method exists. Costs no new font, unlike calling SetFont with each size, so it can change every frame.
 */
moho::CScrLuaInitForm* moho::func_CMauiTextSetTextScale_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "SetTextScale",
    &moho::cfunc_CMauiTextSetTextScale,
    &moho::CScrLuaMetatableFactory<moho::CMauiText>::Instance(),
    "CMauiText",
    kCMauiTextSetTextScaleHelpText
  );
  return &binder;
}

int moho::cfunc_CMauiTextSetTextScaleL(
  LuaPlus::LuaState* const state
)
{
  const int argumentCount = lua_gettop(state->m_state);
  moho::SCR_ExpectExactArgs(state, argumentCount == 2 ? 2 : 4, kCMauiTextSetTextScaleHelpText);

  LuaPlus::LuaObject textObject(LuaPlus::LuaStackObject(state, 1));
  CMauiText* const textControl = SCR_FromLua_CMauiText(textObject, state);

  STextScale scale{};
  const auto readNumber = [state](const int index) {
    LuaPlus::LuaStackObject argument(state, index);
    if (lua_type(state->m_state, index) != LUA_TNUMBER) {
      LuaPlus::LuaStackObject::TypeError(&argument, "number");
    }
    return static_cast<float>(lua_tonumber(state->m_state, index));
  };
  scale.mScale = readNumber(2);
  if (argumentCount == 4) {
    scale.mPivotX = readNumber(3);
    scale.mPivotY = readNumber(4);
  }
  if (!std::isfinite(scale.mScale) || !std::isfinite(scale.mPivotX) || !std::isfinite(scale.mPivotY)) {
    scale = STextScale{};
  }
  scale.mScale = (std::min)((std::max)(scale.mScale, 0.0f), kMaxTextScale);

  textControl->LookChanged();
  if (scale.mScale == 1.0f) {
    sTextScales.erase(textControl);
  } else {
    sTextScales[textControl] = scale;
  }
  lua_settop(state->m_state, 1);
  return 1;
}

int moho::cfunc_CMauiTextGetTextScale(
  lua_State* const luaContext
)
{
  return cfunc_CMauiTextGetTextScaleL(ResolveBindingState(luaContext));
}

moho::CScrLuaInitForm* moho::func_CMauiTextGetTextScale_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "GetTextScale",
    &moho::cfunc_CMauiTextGetTextScale,
    &moho::CScrLuaMetatableFactory<moho::CMauiText>::Instance(),
    "CMauiText",
    kCMauiTextGetTextScaleHelpText
  );
  return &binder;
}

int moho::cfunc_CMauiTextGetTextScaleL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 1, kCMauiTextGetTextScaleHelpText);
  LuaPlus::LuaObject textObject(LuaPlus::LuaStackObject(state, 1));
  const CMauiText* const textControl = SCR_FromLua_CMauiText(textObject, state);
  const auto scaled = sTextScales.find(textControl);
  lua_pushnumber(state->m_state, scaled != sTextScales.end() ? scaled->second.mScale : 1.0f);
  (void)lua_gettop(state->m_state);
  return 1;
}

int moho::cfunc_CMauiTextSetEllipsis(
  lua_State* const luaContext
)
{
  return cfunc_CMauiTextSetEllipsisL(ResolveBindingState(luaContext));
}

/**
 * Added in our engine implementation: `Text:SetEllipsis(bool)`; only the controls that ask pay for it.
 */
moho::CScrLuaInitForm* moho::func_CMauiTextSetEllipsis_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "SetEllipsis",
    &moho::cfunc_CMauiTextSetEllipsis,
    &moho::CScrLuaMetatableFactory<moho::CMauiText>::Instance(),
    "CMauiText",
    kCMauiTextSetEllipsisHelpText
  );
  return &binder;
}

int moho::cfunc_CMauiTextSetEllipsisL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 2, kCMauiTextSetEllipsisHelpText);
  LuaPlus::LuaObject textObject(LuaPlus::LuaStackObject(state, 1));
  CMauiText* const textControl = SCR_FromLua_CMauiText(textObject, state);
  textControl->LookChanged();
  LuaPlus::LuaStackObject onArg(state, 2);
  if (LuaPlus::LuaStackObject::GetBoolean(&onArg)) {
    (void)sTextEllipses[textControl];
  } else {
    sTextEllipses.erase(textControl);
  }
  lua_settop(state->m_state, 1);
  return 1;
}

int moho::cfunc_LoadFont(
  lua_State* const luaContext
)
{
  return cfunc_LoadFontL(ResolveBindingState(luaContext));
}

/**
 * Added in our engine implementation (issue #304): `LoadFont(path)`. In the user Lua state only, never the sim's.
 * Docs for mod authors are in docs/modding/MOD_FONTS.md.
 */
moho::CScrLuaInitForm* moho::func_LoadFont_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(), "LoadFont", &moho::cfunc_LoadFont, nullptr, "<global>", kLoadFontHelpText
  );
  return &binder;
}

int moho::cfunc_LoadFontL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 1, kLoadFontHelpText);
  LuaPlus::LuaStackObject pathArg(state, 1);
  const char* const path = lua_tostring(state->m_state, 1);
  if (path == nullptr) {
    LuaPlus::LuaStackObject::TypeError(&pathArg, "string");
    return 0;
  }

  std::string family;
  if (!ren_ModFonts) {
    scfa::Warnf("MSDF: mod font %s refused: ren_ModFonts is off", path);
  } else if (auto allowed = MSDF_IsAllowedModFontPath(path); !allowed) {
    scfa::Warnf("MSDF: mod font %s refused: %s", path, allowed.error().c_str());
  } else {
    FILE_EnsureWaitHandleSet();
    FWaitHandleSet* const waitHandleSet = FILE_GetWaitHandleSet();
    fa::string mountedPath{};
    SDiskFileInfo info{};
    if (waitHandleSet != nullptr && waitHandleSet->mHandle != nullptr) {
      (void)waitHandleSet->mHandle->FindFile(&mountedPath, path, &info);
    }
    if (mountedPath.empty()) {
      scfa::Warnf("MSDF: mod font %s refused: no such file", path);
    } else if (info.mFileSize > kMsdfMaxFontBytes) {
      scfa::Warnf("MSDF: mod font %s refused: the file is over the size limit", path);
    } else {
      scfa::MemBuffer<char> fontBytes = DISK_ReadFile(mountedPath.c_str());
      if (fontBytes.mBegin == nullptr) {
        scfa::Warnf("MSDF: mod font %s refused: it can't be read", path);
      } else {
        family =
          MSDF_RegisterModFont(path, fontBytes.mBegin, static_cast<std::size_t>(fontBytes.mEnd - fontBytes.mBegin));
      }
    }
  }

  if (family.empty()) {
    lua_pushnil(state->m_state);
  } else {
    lua_pushstring(state->m_state, family.c_str());
  }
  return 1;
}

/**
 * Returns the cached reflection descriptor for `CMauiText`, resolved via
 * RTTI on first use.
 */
scfa::RType* moho::CMauiText::GetClass() const
{
  if (!sType) {
    sType = scfa::LookupRType(typeid(CMauiText));
  }
  return sType;
}

/**
 * Packs `{this, GetClass()}` as a reflection reference handle.
 */
scfa::RRef moho::CMauiText::GetDerivedObjectRef()
{
  return scfa::MakeSelfRef(this);
}

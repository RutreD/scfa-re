// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ui/UiPrivate.h"
#include "moho/lua/CScrLuaObjectFactory.h"
#include "moho/lua/SCR_Color.h"
#include "moho/render/font/MsdfTextGpuRenderer.h"
#include "moho/ui/UiShape.h"
#include "moho/ui/UiShapeFallback.h"
#include "moho/ui/UiDrawings.h"
#include "moho/ui/UiVecLuaPictures.h"
#include "moho/ui/UiVecPack.h"
#include "scfa/core/utils/Logging.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

namespace
{
  constexpr const char* kInternalCreateBitmapHelpText =
    "InternalCreateBitmap(luaobj,parent) -- for internal use by CreateBitmap()";
  constexpr const char* kCMauiBitmapSetNewTextureHelpText = "Bitmap:SetNewTexture(filename(s), border=1)";
  constexpr const char* kCMauiBitmapInternalSetSolidColorHelpText = "Bitmap:InternalSetSolidColor(color)";
  constexpr const char* kCMauiBitmapSetUVHelpText = "Bitmap:SetUV(float u0, float v0, float u1, float v1)";
  constexpr const char* kCMauiBitmapUseAlphaHitTestHelpText = "UseAlphaHitTest(bool)";
  constexpr const char* kCMauiBitmapSetTiledHelpText = "SetTiled(bool)";
  constexpr const char* kCMauiBitmapLoopHelpText = "Loop(bool)";
  constexpr const char* kCMauiBitmapPlayHelpText = "Play()";
  constexpr const char* kCMauiBitmapStopHelpText = "Stop()";
  constexpr const char* kCMauiBitmapSetFrameHelpText = "SetFrame(int)";
  constexpr const char* kCMauiBitmapGetFrameHelpText = "int GetFrame()";
  constexpr const char* kCMauiBitmapSetFrameRateHelpText = "CMauiBitmap:SetFrameRate(frameRate)";
  constexpr const char* kCMauiBitmapSetForwardPatternHelpText = "SetForwardPattern()";
  constexpr const char* kCMauiBitmapSetBackwardPatternHelpText = "SetBackwardPattern()";
  constexpr const char* kCMauiBitmapSetPingPongPatternHelpText = "SetPingPongPattern()";
  constexpr const char* kCMauiBitmapSetLoopPingPongPatternHelpText = "SetLoopPingPongPattern()";
  constexpr const char* kCMauiBitmapSetFramePatternHelpText = "SetFramePattern(pattern)";
  constexpr const char* kCMauiBitmapShareTexturesHelpText =
    "ShareTextures(bitmap) - allows two bitmaps to use the same textures";

  /**
   * Appends one texture batch entry to the bitmap's legacy vector lane.
   */
  void AppendBitmapTextureBatch(
    fa::vector<std::shared_ptr<moho::CD3DBatchTexture>>& textureBatches,
    const std::shared_ptr<moho::CD3DBatchTexture>& texture
  )
  {
    textureBatches.push_back(texture);
  }
} // namespace

scfa::RType* moho::CMauiBitmap::sType = nullptr;

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CMauiBitmapSetNewTextureL`.
 */
int moho::cfunc_CMauiBitmapSetNewTexture(
  lua_State* const luaContext
)
{
  return cfunc_CMauiBitmapSetNewTextureL(ResolveBindingState(luaContext));
}

/**
 * Publishes the `CMauiBitmap:SetNewTexture(...)` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CMauiBitmapSetNewTexture_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "SetNewTexture",
    &moho::cfunc_CMauiBitmapSetNewTexture,
    &moho::CScrLuaMetatableFactory<moho::CMauiBitmap>::Instance(),
    "CMauiBitmap",
    kCMauiBitmapSetNewTextureHelpText
  );
  return &binder;
}

/**
 * Rebuilds one bitmap texture-batch sequence from one filename or filename
 * table and reapplies default forward frame pattern.
 */
int moho::cfunc_CMauiBitmapSetNewTextureL(
  LuaPlus::LuaState* const state
)
{
  const int argumentCount = lua_gettop(state->m_state);
  if (argumentCount < 2 || argumentCount > 3) {
    LuaPlus::LuaState::Error(
      state, "%s\n  accepts %d to %d arguments, but received %d", kCMauiBitmapSetNewTextureHelpText, 2, 3, argumentCount
    );
  }

  LuaPlus::LuaObject bitmapObject(LuaPlus::LuaStackObject(state, 1));
  CMauiBitmap* const bitmap = SCR_FromLua_CMauiBitmap(bitmapObject, state);

  bitmap->LookChanged();
  bitmap->mTextureBatches.clear();
  bitmap->SetFrame(0);

  int border = 1;
  if (argumentCount >= 3) {
    LuaPlus::LuaStackObject borderArg(state, 3);
    if (lua_type(state->m_state, 3) != LUA_TNUMBER) {
      LuaPlus::LuaStackObject::TypeError(&borderArg, "integer");
    }
    border = static_cast<int>(lua_tonumber(state->m_state, 3));
  }
  const auto borderLane = static_cast<std::uint32_t>(border);

  if (lua_isstring(state->m_state, 2) != 0) {
    LuaPlus::LuaStackObject textureArg(state, 2);
    const char* texturePath = lua_tostring(state->m_state, 2);
    if (texturePath == nullptr) {
      LuaPlus::LuaStackObject::TypeError(&textureArg, "string");
      texturePath = "";
    }

    std::shared_ptr<CD3DBatchTexture> texture = CD3DBatchTexture::FromFile(texturePath, borderLane);
    if (texture) {
      bitmap->SetTexture(texture);
    } else {
      bitmap->SetTexture(CD3DBatchTexture::FromSolidColor(0xFFAAAA00u));
    }

    bitmap->SetDebugName(scfa::STR_Printf("Bitmap path = %s", texturePath));
  } else if (lua_type(state->m_state, 2) == LUA_TTABLE) {
    LuaPlus::LuaObject frameTableObject(LuaPlus::LuaStackObject(state, 2));
    const int frameCount = frameTableObject.GetCount();
    for (int frameIndex = 1; frameIndex <= frameCount; ++frameIndex) {
      LuaPlus::LuaObject frameObject = frameTableObject[frameIndex];
      const char* texturePath = frameObject.GetString();
      const char* const pathText = texturePath != nullptr ? texturePath : "";

      std::shared_ptr<CD3DBatchTexture> texture = CD3DBatchTexture::FromFile(pathText, borderLane);
      if (texture) {
        bitmap->SetTexture(texture);
      } else {
        bitmap->SetTexture(CD3DBatchTexture::FromSolidColor(0xFFAAAA00u));
      }

      const fa::string frameText = scfa::STR_Printf("Frame %d = %s\n", frameIndex, pathText);
      fa::string debugName = bitmap->GetDebugName();
      debugName += frameText;
      bitmap->SetDebugName(debugName);
    }
  }

  bitmap->SetForwardPattern();
  lua_settop(state->m_state, 1);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CMauiBitmapInternalSetSolidColorL`.
 */
int moho::cfunc_CMauiBitmapInternalSetSolidColor(
  lua_State* const luaContext
)
{
  return cfunc_CMauiBitmapInternalSetSolidColorL(ResolveBindingState(luaContext));
}

/**
 * Publishes the `CMauiBitmap:InternalSetSolidColor(...)` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CMauiBitmapInternalSetSolidColor_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "InternalSetSolidColor",
    &moho::cfunc_CMauiBitmapInternalSetSolidColor,
    &moho::CScrLuaMetatableFactory<moho::CMauiBitmap>::Instance(),
    "CMauiBitmap",
    kCMauiBitmapInternalSetSolidColorHelpText
  );
  return &binder;
}

/**
 * Resolves one bitmap plus one color argument, rebuilds one solid-color
 * texture frame, and refreshes debug name text.
 */
int moho::cfunc_CMauiBitmapInternalSetSolidColorL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 2, kCMauiBitmapInternalSetSolidColorHelpText);

  LuaPlus::LuaObject bitmapObject(LuaPlus::LuaStackObject(state, 1));
  CMauiBitmap* const bitmap = SCR_FromLua_CMauiBitmap(bitmapObject, state);

  bitmap->LookChanged();
  bitmap->mTextureBatches.clear();
  bitmap->SetFrame(0);

  LuaPlus::LuaObject colorObject(LuaPlus::LuaStackObject(state, 2));
  const std::uint32_t rgba = SCR_DecodeColor(state, colorObject);
  const std::shared_ptr<CD3DBatchTexture> solidTexture = CD3DBatchTexture::FromSolidColor(rgba);
  bitmap->SetTexture(solidTexture);
  bitmap->SetForwardPattern();

  LuaPlus::LuaStackObject colorTextArg(state, 2);
  const char* colorText = lua_tostring(state->m_state, 2);
  if (colorText == nullptr) {
    LuaPlus::LuaStackObject::TypeError(&colorTextArg, "string");
    colorText = "";
  }

  fa::string debugName("Bitmap is a solid color ");
  debugName += colorText;
  bitmap->SetDebugName(debugName);

  lua_settop(state->m_state, 1);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_CMauiBitmapSetUVL`.
 */
int moho::cfunc_CMauiBitmapSetUV(
  lua_State* const luaContext
)
{
  return cfunc_CMauiBitmapSetUVL(ResolveBindingState(luaContext));
}

/**
 * Publishes the `CMauiBitmap:SetUV(...)` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CMauiBitmapSetUV_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "SetUV",
    &moho::cfunc_CMauiBitmapSetUV,
    &moho::CScrLuaMetatableFactory<moho::CMauiBitmap>::Instance(),
    "CMauiBitmap",
    kCMauiBitmapSetUVHelpText
  );
  return &binder;
}

/**
 * Clamps one bitmap UV quad `(u0,v0,u1,v1)` to `[0,1]` and writes the
 * runtime UV lanes.
 */
static moho::CMauiBitmap* func_SetBitmapUvClamped(
  moho::CMauiBitmap* const bitmap,
  const float u0,
  const float v0,
  const float u1,
  const float v1
) noexcept
{
  const auto clamp01 = [](const float value) noexcept -> float {
    if (value >= 1.0f) {
      return 1.0f;
    }
    if (value < 0.0f) {
      return 0.0f;
    }
    return value;
  };

  bitmap->LookChanged();
  bitmap->mU0 = clamp01(u0);
  bitmap->mV0 = clamp01(v0);
  bitmap->mU1 = clamp01(u1);
  bitmap->mV1 = clamp01(v1);
  return bitmap;
}

/**
 * Reads one bitmap plus `(u0,v0,u1,v1)` lanes, clamps each to `[0,1]`, and
 * updates UV runtime lanes.
 */
int moho::cfunc_CMauiBitmapSetUVL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 5, kCMauiBitmapSetUVHelpText);

  LuaPlus::LuaObject bitmapObject(LuaPlus::LuaStackObject(state, 1));
  CMauiBitmap* const bitmap = SCR_FromLua_CMauiBitmap(bitmapObject, state);

  LuaPlus::LuaStackObject v1Arg(state, 5);
  if (lua_type(state->m_state, 5) != LUA_TNUMBER) {
    LuaPlus::LuaStackObject::TypeError(&v1Arg, "number");
  }
  float v1 = static_cast<float>(lua_tonumber(state->m_state, 5));

  LuaPlus::LuaStackObject u1Arg(state, 4);
  if (lua_type(state->m_state, 4) != LUA_TNUMBER) {
    LuaPlus::LuaStackObject::TypeError(&u1Arg, "number");
  }
  float u1 = static_cast<float>(lua_tonumber(state->m_state, 4));

  LuaPlus::LuaStackObject v0Arg(state, 3);
  if (lua_type(state->m_state, 3) != LUA_TNUMBER) {
    LuaPlus::LuaStackObject::TypeError(&v0Arg, "number");
  }
  float v0 = static_cast<float>(lua_tonumber(state->m_state, 3));

  LuaPlus::LuaStackObject u0Arg(state, 2);
  if (lua_type(state->m_state, 2) != LUA_TNUMBER) {
    LuaPlus::LuaStackObject::TypeError(&u0Arg, "number");
  }
  float u0 = static_cast<float>(lua_tonumber(state->m_state, 2));

  (void)func_SetBitmapUvClamped(bitmap, u0, v0, u1, v1);

  lua_settop(state->m_state, 1);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CMauiBitmapUseAlphaHitTestL`.
 */
int moho::cfunc_CMauiBitmapUseAlphaHitTest(
  lua_State* const luaContext
)
{
  return cfunc_CMauiBitmapUseAlphaHitTestL(ResolveBindingState(luaContext));
}

/**
 * Publishes the `CMauiBitmap:UseAlphaHitTest(...)` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CMauiBitmapUseAlphaHitTest_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "UseAlphaHitTest",
    &moho::cfunc_CMauiBitmapUseAlphaHitTest,
    &moho::CScrLuaMetatableFactory<moho::CMauiBitmap>::Instance(),
    "CMauiBitmap",
    kCMauiBitmapUseAlphaHitTestHelpText
  );
  return &binder;
}

/**
 * Reads one `CMauiBitmap` plus one boolean lane and updates alpha-hit-test
 * state.
 */
int moho::cfunc_CMauiBitmapUseAlphaHitTestL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 2, kCMauiBitmapUseAlphaHitTestHelpText);

  LuaPlus::LuaObject bitmapObject(LuaPlus::LuaStackObject(state, 1));
  CMauiBitmap* const bitmap = SCR_FromLua_CMauiBitmap(bitmapObject, state);

  LuaPlus::LuaStackObject enabledArg(state, 2);
  (void)SetBitmapAlphaHitTestEnabled(bitmap, enabledArg.GetBoolean());

  lua_settop(state->m_state, 1);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_CMauiBitmapSetTiledL`.
 */
int moho::cfunc_CMauiBitmapSetTiled(
  lua_State* const luaContext
)
{
  return cfunc_CMauiBitmapSetTiledL(ResolveBindingState(luaContext));
}

/**
 * Publishes the `CMauiBitmap:SetTiled(...)` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CMauiBitmapSetTiled_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "SetTiled",
    &moho::cfunc_CMauiBitmapSetTiled,
    &moho::CScrLuaMetatableFactory<moho::CMauiBitmap>::Instance(),
    "CMauiBitmap",
    kCMauiBitmapSetTiledHelpText
  );
  return &binder;
}

/**
 * Reads one `CMauiBitmap` plus one boolean lane and updates tiled-render
 * state.
 */
int moho::cfunc_CMauiBitmapSetTiledL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 2, kCMauiBitmapSetTiledHelpText);

  LuaPlus::LuaObject bitmapObject(LuaPlus::LuaStackObject(state, 1));
  CMauiBitmap* const bitmap = SCR_FromLua_CMauiBitmap(bitmapObject, state);

  LuaPlus::LuaStackObject tiledArg(state, 2);
  (void)SetBitmapTiledEnabled(bitmap, tiledArg.GetBoolean());

  lua_settop(state->m_state, 1);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_CMauiBitmapLoopL`.
 */
int moho::cfunc_CMauiBitmapLoop(
  lua_State* const luaContext
)
{
  return cfunc_CMauiBitmapLoopL(ResolveBindingState(luaContext));
}

/**
 * Publishes the `CMauiBitmap:Loop(...)` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CMauiBitmapLoop_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "Loop",
    &moho::cfunc_CMauiBitmapLoop,
    &moho::CScrLuaMetatableFactory<moho::CMauiBitmap>::Instance(),
    "CMauiBitmap",
    kCMauiBitmapLoopHelpText
  );
  return &binder;
}

/**
 * Reads one `CMauiBitmap` plus one boolean lane and updates looping state.
 */
int moho::cfunc_CMauiBitmapLoopL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 2, kCMauiBitmapLoopHelpText);

  LuaPlus::LuaObject bitmapObject(LuaPlus::LuaStackObject(state, 1));
  CMauiBitmap* const bitmap = SCR_FromLua_CMauiBitmap(bitmapObject, state);

  LuaPlus::LuaStackObject loopArg(state, 2);
  (void)SetBitmapLoopEnabled(bitmap, loopArg.GetBoolean());

  lua_settop(state->m_state, 1);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_CMauiBitmapPlayL`.
 */
int moho::cfunc_CMauiBitmapPlay(
  lua_State* const luaContext
)
{
  return cfunc_CMauiBitmapPlayL(ResolveBindingState(luaContext));
}

/**
 * Publishes the `CMauiBitmap:Play()` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CMauiBitmapPlay_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "Play",
    &moho::cfunc_CMauiBitmapPlay,
    &moho::CScrLuaMetatableFactory<moho::CMauiBitmap>::Instance(),
    "CMauiBitmap",
    kCMauiBitmapPlayHelpText
  );
  return &binder;
}

/**
 * Starts animated playback when this bitmap has more than one texture batch.
 */
int moho::cfunc_CMauiBitmapPlayL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 1, kCMauiBitmapPlayHelpText);

  LuaPlus::LuaObject bitmapObject(LuaPlus::LuaStackObject(state, 1));
  CMauiBitmap* const bitmap = SCR_FromLua_CMauiBitmap(bitmapObject, state);

  (void)EnableBitmapAnimationIfMultipleTextures(bitmap);

  lua_settop(state->m_state, 1);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_CMauiBitmapStopL`.
 */
int moho::cfunc_CMauiBitmapStop(
  lua_State* const luaContext
)
{
  return cfunc_CMauiBitmapStopL(ResolveBindingState(luaContext));
}

/**
 * Publishes the `CMauiBitmap:Stop()` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CMauiBitmapStop_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "Stop",
    &moho::cfunc_CMauiBitmapStop,
    &moho::CScrLuaMetatableFactory<moho::CMauiBitmap>::Instance(),
    "CMauiBitmap",
    kCMauiBitmapStopHelpText
  );
  return &binder;
}

/**
 * Stops animated playback and dispatches `OnAnimationStopped` when this
 * bitmap has active multi-frame texture state.
 */
int moho::cfunc_CMauiBitmapStopL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 1, kCMauiBitmapStopHelpText);

  LuaPlus::LuaObject bitmapObject(LuaPlus::LuaStackObject(state, 1));
  CMauiBitmap* const bitmap = SCR_FromLua_CMauiBitmap(bitmapObject, state);

  bitmap->StopAnimationPlayback();

  lua_settop(state->m_state, 1);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CMauiBitmapSetFrameL`.
 */
int moho::cfunc_CMauiBitmapSetFrame(
  lua_State* const luaContext
)
{
  return cfunc_CMauiBitmapSetFrameL(ResolveBindingState(luaContext));
}

/**
 * Publishes the `CMauiBitmap:SetFrame(...)` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CMauiBitmapSetFrame_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "SetFrame",
    &moho::cfunc_CMauiBitmapSetFrame,
    &moho::CScrLuaMetatableFactory<moho::CMauiBitmap>::Instance(),
    "CMauiBitmap",
    kCMauiBitmapSetFrameHelpText
  );
  return &binder;
}

/**
 * Reads one `CMauiBitmap` plus frame index and applies clamped frame
 * selection.
 */
int moho::cfunc_CMauiBitmapSetFrameL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 2, kCMauiBitmapSetFrameHelpText);

  LuaPlus::LuaObject bitmapObject(LuaPlus::LuaStackObject(state, 1));
  CMauiBitmap* const bitmap = SCR_FromLua_CMauiBitmap(bitmapObject, state);

  LuaPlus::LuaStackObject frameArg(state, 2);
  if (lua_type(state->m_state, 2) != LUA_TNUMBER) {
    LuaPlus::LuaStackObject::TypeError(&frameArg, "integer");
  }

  const int frameIndex = static_cast<int>(lua_tonumber(state->m_state, 2));
  bitmap->SetFrame(frameIndex);

  lua_settop(state->m_state, 1);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_CMauiBitmapGetFrameL`.
 */
int moho::cfunc_CMauiBitmapGetFrame(
  lua_State* const luaContext
)
{
  return cfunc_CMauiBitmapGetFrameL(ResolveBindingState(luaContext));
}

/**
 * Publishes the `CMauiBitmap:GetFrame()` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CMauiBitmapGetFrame_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "GetFrame",
    &moho::cfunc_CMauiBitmapGetFrame,
    &moho::CScrLuaMetatableFactory<moho::CMauiBitmap>::Instance(),
    "CMauiBitmap",
    kCMauiBitmapGetFrameHelpText
  );
  return &binder;
}

/**
 * Reads one `CMauiBitmap` and pushes current frame index lane.
 */
int moho::cfunc_CMauiBitmapGetFrameL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 1, kCMauiBitmapGetFrameHelpText);

  LuaPlus::LuaObject bitmapObject(LuaPlus::LuaStackObject(state, 1));
  CMauiBitmap* const bitmap = SCR_FromLua_CMauiBitmap(bitmapObject, state);
  const int frameIndex = ReadBitmapCurrentFrame(bitmap);

  lua_pushnumber(state->m_state, static_cast<float>(frameIndex));
  (void)lua_gettop(state->m_state);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CMauiBitmapSetFrameRateL`.
 */
int moho::cfunc_CMauiBitmapSetFrameRate(
  lua_State* const luaContext
)
{
  return cfunc_CMauiBitmapSetFrameRateL(ResolveBindingState(luaContext));
}

/**
 * Publishes the `CMauiBitmap:SetFrameRate(...)` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CMauiBitmapSetFrameRate_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "SetFrameRate",
    &moho::cfunc_CMauiBitmapSetFrameRate,
    &moho::CScrLuaMetatableFactory<moho::CMauiBitmap>::Instance(),
    "CMauiBitmap",
    kCMauiBitmapSetFrameRateHelpText
  );
  return &binder;
}

/**
 * Updates one bitmap frame-duration lane from `frameRate` as `1.0f / fps`.
 */
static moho::CMauiBitmap* func_SetBitmapFrameRate(
  moho::CMauiBitmap* const bitmap,
  const float frameRate
) noexcept
{
  bitmap->mFrameDurationSeconds = 1.0f / frameRate;
  return bitmap;
}

/**
 * Reads one `CMauiBitmap` plus numeric frame-rate and updates its
 * frame-duration lane (`1.0 / fps`).
 */
int moho::cfunc_CMauiBitmapSetFrameRateL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 2, kCMauiBitmapSetFrameRateHelpText);

  LuaPlus::LuaObject bitmapObject(LuaPlus::LuaStackObject(state, 1));
  CMauiBitmap* const bitmap = SCR_FromLua_CMauiBitmap(bitmapObject, state);

  LuaPlus::LuaStackObject frameRateArg(state, 2);
  if (lua_type(state->m_state, 2) != LUA_TNUMBER) {
    LuaPlus::LuaStackObject::TypeError(&frameRateArg, "number");
  }

  const float frameRate = static_cast<float>(lua_tonumber(state->m_state, 2));
  (void)func_SetBitmapFrameRate(bitmap, frameRate);

  lua_settop(state->m_state, 1);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CMauiBitmapSetForwardPatternL`.
 */
int moho::cfunc_CMauiBitmapSetForwardPattern(
  lua_State* const luaContext
)
{
  return cfunc_CMauiBitmapSetForwardPatternL(ResolveBindingState(luaContext));
}

/**
 * Publishes the `CMauiBitmap:SetForwardPattern()` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CMauiBitmapSetForwardPattern_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "SetForwardPattern",
    &moho::cfunc_CMauiBitmapSetForwardPattern,
    &moho::CScrLuaMetatableFactory<moho::CMauiBitmap>::Instance(),
    "CMauiBitmap",
    kCMauiBitmapSetForwardPatternHelpText
  );
  return &binder;
}

/**
 * Resolves one bitmap and rebuilds its forward frame pattern.
 */
int moho::cfunc_CMauiBitmapSetForwardPatternL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 1, kCMauiBitmapSetForwardPatternHelpText);

  LuaPlus::LuaObject bitmapObject(LuaPlus::LuaStackObject(state, 1));
  CMauiBitmap* const bitmap = SCR_FromLua_CMauiBitmap(bitmapObject, state);
  bitmap->SetForwardPattern();

  lua_settop(state->m_state, 1);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CMauiBitmapSetBackwardPatternL`.
 */
int moho::cfunc_CMauiBitmapSetBackwardPattern(
  lua_State* const luaContext
)
{
  return cfunc_CMauiBitmapSetBackwardPatternL(ResolveBindingState(luaContext));
}

/**
 * Publishes the `CMauiBitmap:SetBackwardPattern()` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CMauiBitmapSetBackwardPattern_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "SetBackwardPattern",
    &moho::cfunc_CMauiBitmapSetBackwardPattern,
    &moho::CScrLuaMetatableFactory<moho::CMauiBitmap>::Instance(),
    "CMauiBitmap",
    kCMauiBitmapSetBackwardPatternHelpText
  );
  return &binder;
}

/**
 * Resolves one bitmap and rebuilds its backward frame pattern.
 */
int moho::cfunc_CMauiBitmapSetBackwardPatternL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 1, kCMauiBitmapSetBackwardPatternHelpText);

  LuaPlus::LuaObject bitmapObject(LuaPlus::LuaStackObject(state, 1));
  CMauiBitmap* const bitmap = SCR_FromLua_CMauiBitmap(bitmapObject, state);
  bitmap->SetBackwardPattern();

  lua_settop(state->m_state, 1);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CMauiBitmapSetPingPongPatternL`.
 */
int moho::cfunc_CMauiBitmapSetPingPongPattern(
  lua_State* const luaContext
)
{
  return cfunc_CMauiBitmapSetPingPongPatternL(ResolveBindingState(luaContext));
}

/**
 * Publishes the `CMauiBitmap:SetPingPongPattern()` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CMauiBitmapSetPingPongPattern_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "SetPingPongPattern",
    &moho::cfunc_CMauiBitmapSetPingPongPattern,
    &moho::CScrLuaMetatableFactory<moho::CMauiBitmap>::Instance(),
    "CMauiBitmap",
    kCMauiBitmapSetPingPongPatternHelpText
  );
  return &binder;
}

/**
 * Resolves one bitmap and rebuilds its ping-pong frame pattern.
 */
int moho::cfunc_CMauiBitmapSetPingPongPatternL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 1, kCMauiBitmapSetPingPongPatternHelpText);

  LuaPlus::LuaObject bitmapObject(LuaPlus::LuaStackObject(state, 1));
  CMauiBitmap* const bitmap = SCR_FromLua_CMauiBitmap(bitmapObject, state);
  bitmap->SetPingPongPattern();

  lua_settop(state->m_state, 1);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CMauiBitmapSetLoopPingPongPatternL`.
 */
int moho::cfunc_CMauiBitmapSetLoopPingPongPattern(
  lua_State* const luaContext
)
{
  return cfunc_CMauiBitmapSetLoopPingPongPatternL(ResolveBindingState(luaContext));
}

/**
 * Publishes the `CMauiBitmap:SetLoopPingPongPattern()` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CMauiBitmapSetLoopPingPongPattern_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "SetLoopPingPongPattern",
    &moho::cfunc_CMauiBitmapSetLoopPingPongPattern,
    &moho::CScrLuaMetatableFactory<moho::CMauiBitmap>::Instance(),
    "CMauiBitmap",
    kCMauiBitmapSetLoopPingPongPatternHelpText
  );
  return &binder;
}

/**
 * Resolves one bitmap and rebuilds its loop ping-pong frame pattern.
 */
int moho::cfunc_CMauiBitmapSetLoopPingPongPatternL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 1, kCMauiBitmapSetLoopPingPongPatternHelpText);

  LuaPlus::LuaObject bitmapObject(LuaPlus::LuaStackObject(state, 1));
  CMauiBitmap* const bitmap = SCR_FromLua_CMauiBitmap(bitmapObject, state);
  bitmap->SetLoopPingPongPattern();

  lua_settop(state->m_state, 1);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CMauiBitmapSetFramePatternL`.
 */
int moho::cfunc_CMauiBitmapSetFramePattern(
  lua_State* const luaContext
)
{
  return cfunc_CMauiBitmapSetFramePatternL(ResolveBindingState(luaContext));
}

/**
 * Publishes the `CMauiBitmap:SetFramePattern(...)` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CMauiBitmapSetFramePattern_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "SetFramePattern",
    &moho::cfunc_CMauiBitmapSetFramePattern,
    &moho::CScrLuaMetatableFactory<moho::CMauiBitmap>::Instance(),
    "CMauiBitmap",
    kCMauiBitmapSetFramePatternHelpText
  );
  return &binder;
}

/**
 * Resolves one bitmap plus frame-index table and rebuilds frame-pattern lanes.
 */
int moho::cfunc_CMauiBitmapSetFramePatternL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 2, kCMauiBitmapSetFramePatternHelpText);

  LuaPlus::LuaObject bitmapObject(LuaPlus::LuaStackObject(state, 1));
  CMauiBitmap* const bitmap = SCR_FromLua_CMauiBitmap(bitmapObject, state);

  if (lua_type(state->m_state, 2) == LUA_TTABLE) {
    LuaPlus::LuaObject frameTableObject(LuaPlus::LuaStackObject(state, 2));
    const int frameCount = frameTableObject.GetCount();

    fa::vector<std::int32_t> framePattern{};
    if (frameCount > 0) {
      framePattern.reserve(static_cast<std::size_t>(frameCount));
    }

    for (int frameIndex = 1; frameIndex <= frameCount; ++frameIndex) {
      LuaPlus::LuaObject frameObject = frameTableObject[frameIndex];
      framePattern.push_back(frameObject.GetInteger());
    }

    bitmap->SetFramePattern(framePattern);
  } else {
    scfa::Warnf("Bitmap:SetFramePattern needs an array of integers!");
  }

  lua_settop(state->m_state, 1);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CMauiBitmapShareTexturesL`.
 */
int moho::cfunc_CMauiBitmapShareTextures(
  lua_State* const luaContext
)
{
  return cfunc_CMauiBitmapShareTexturesL(ResolveBindingState(luaContext));
}

/**
 * Publishes the `CMauiBitmap:ShareTextures(...)` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CMauiBitmapShareTextures_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "ShareTextures",
    &moho::cfunc_CMauiBitmapShareTextures,
    &moho::CScrLuaMetatableFactory<moho::CMauiBitmap>::Instance(),
    "CMauiBitmap",
    kCMauiBitmapShareTexturesHelpText
  );
  return &binder;
}

/**
 * Reads two `CMauiBitmap` controls and shares texture-batch lanes from source
 * into destination bitmap runtime state.
 */
int moho::cfunc_CMauiBitmapShareTexturesL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 2, kCMauiBitmapShareTexturesHelpText);

  LuaPlus::LuaObject destinationObject(LuaPlus::LuaStackObject(state, 1));
  CMauiBitmap* const destinationBitmap = SCR_FromLua_CMauiBitmap(destinationObject, state);

  LuaPlus::LuaObject sourceObject(LuaPlus::LuaStackObject(state, 2));
  CMauiBitmap* const sourceBitmap = SCR_FromLua_CMauiBitmap(sourceObject, state);

  destinationBitmap->ShareTextures(sourceBitmap);
  lua_settop(state->m_state, 1);
  return 1;
}

// --- FAF community binary-patch addition: Bitmap:SetColorMask.
// block; it ships only via FA-Binary-Patches (section/MauiBitmap.cpp).

int moho::cfunc_CMauiBitmapSetColorMask(
  lua_State* const luaContext
)
{
  return cfunc_CMauiBitmapSetColorMaskL(ResolveBindingState(luaContext));
}

moho::CScrLuaInitForm* moho::func_CMauiBitmapSetColorMask_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "SetColorMask",
    &moho::cfunc_CMauiBitmapSetColorMask,
    &moho::CScrLuaMetatableFactory<moho::CMauiBitmap>::Instance(),
    "CMauiBitmap",
    "Bitmap:SetColorMask(color)"
  );
  return &binder;
}

int moho::cfunc_CMauiBitmapSetColorMaskL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 2, "SetColorMask");

  LuaPlus::LuaObject bitmapObject(LuaPlus::LuaStackObject(state, 1));
  CMauiBitmap* const bitmap = SCR_FromLua_CMauiBitmap(bitmapObject, state);
  if (bitmap == nullptr) {
    return 0;
  }

  // The patch hands `lua_tostring` straight to TryConvertToColor; a value that is
  // not a string reports as an unknown colour here instead of reading null.
  const char* const colorText = lua_tostring(state->m_state, 2);
  std::uint32_t color = 0u;
  if (colorText == nullptr || !SCR_ParseColor(colorText, &color)) {
    luaL_error(state->m_state, "Invalid color: %s", colorText != nullptr ? colorText : "nil");
  }

  // The colour replaces the vertex colour's RGB; its alpha (SetAlpha) stays.
  const std::uint32_t vertexColor = (bitmap->mVertexAlpha & 0xFF000000u) | (color & 0x00FFFFFFu);
  if (bitmap->mVertexAlpha != vertexColor) {
    bitmap->LookChanged();
  }
  bitmap->mVertexAlpha = vertexColor;
  return 0;
}

// --- Added in our engine implementation: Bitmap:SetShapes (moho/ui/UiShape.h).

namespace moho
{
  extern int ui_BatcherWho; // CMauiFrame.cpp
} // namespace moho

namespace
{
  using RetainInputs = std::uint32_t[12];

  /**
   * Added in our engine implementation: queues the bitmap's record again when `inputs` made it, else runs `queue`
   * (which queues the pieces anew) recording into it. True when the pieces were drawn either way.
   */
  template <class Queue>
  bool QueueRetained(
    moho::CD3DPrimBatcher& batcher,
    moho::CMauiBitmap& bitmap,
    const RetainInputs& inputs,
    Queue&& queue
  )
  {
    moho::MsdfTextGpuRenderer& renderer = moho::MsdfTextGpuRenderer::Get();
    if (!moho::ui_RetainedDraw) {
      bitmap.mRetained.reset();
      return queue();
    }
    const bool same = std::memcmp(bitmap.mRetainedInputs, inputs, sizeof(RetainInputs)) == 0;
    if (same && bitmap.mRetained && renderer.Replay(batcher, *bitmap.mRetained)) {
      return true;
    }
    if (!bitmap.mRetained) {
      bitmap.mRetained = std::make_shared<moho::MsdfRetained>();
    }
    std::memcpy(bitmap.mRetainedInputs, inputs, sizeof(RetainInputs));
    renderer.BeginRetain(*bitmap.mRetained, batcher);
    const bool drawn = queue();
    renderer.EndRetain(drawn);
    return drawn;
  }

  std::uint32_t Bits(
    const float value
  )
  {
    return std::bit_cast<std::uint32_t>(value);
  }
} // namespace

bool moho::CMauiBitmap::DrawShapeLayers(
  CD3DPrimBatcher* const primBatcher
)
{
  MsdfTextGpuRenderer& renderer = MsdfTextGpuRenderer::Get();
  if (primBatcher == nullptr) {
    return false;
  }
  if (!renderer.IsActive()) {
    UI_ShapesUnavailable(this); // Lua puts a picture back (UiShapeFallback.h)
    return false;
  }
  const float left = Layout(kLayoutLeft);
  const float top = Layout(kLayoutTop);
  const float right = Layout(kLayoutRight);
  const float bottom = Layout(kLayoutBottom);
  const float scale = mShapeScale * UiShapeGlobalScale();
  // QueueShape fails only when the pass can't draw (not its technique, or off), so the first layer fails and nothing
  // was drawn twice; a full buffer is flushed inside it
  const RetainInputs inputs = {
    1u, Bits(left), Bits(top), Bits(right), Bits(bottom), Bits(scale), mVertexAlpha, mShapeSerial, 0u, 0u, 0u, 0u
  };
  const bool ok = QueueRetained(*primBatcher, *this, inputs, [&] {
    return QueueShapeLayers(*primBatcher, left, top, right, bottom, scale);
  });
  if (!ok) {
    UI_ShapesUnavailable(this);
  }
  return ok;
}

bool moho::CMauiBitmap::QueueShapeLayers(
  CD3DPrimBatcher& batcher,
  const float left,
  const float top,
  const float right,
  const float bottom,
  const float scale
)
{
  MsdfTextGpuRenderer& renderer = MsdfTextGpuRenderer::Get();
  CD3DPrimBatcher* const primBatcher = &batcher;
  // Added in our engine implementation: every layer built first, so two filled boxes too large for the raster cache
  // (a window's glass and its tint) can shade their shared middle in one pass (UiShapeMergeMiddle).
  static std::vector<UiShapeQuad> sQuads; // the UI draws on one thread
  const auto queue = [&](const std::vector<UiShapeLayer>& layers, const bool stackable) {
    sQuads.clear();
    for (const UiShapeLayer& layer : layers) {
      UiShapeQuad quad;
      if (UiShapeBuild(layer, left, top, right, bottom, scale, quad)) {
        sQuads.push_back(quad);
      }
    }
    const auto tooLarge = [](const UiShapeQuad& quad) {
      const int w = static_cast<int>(std::ceil(quad.mRight) - std::floor(quad.mLeft));
      const int h = static_cast<int>(std::ceil(quad.mBottom) - std::floor(quad.mTop));
      return !UiRasterCache::FitsIn(UiRasterCache::kLargeSize, w, h);
    };
    // Added in our engine implementation (ren_UiShapeStacks): layers that each fit the cache whole are kept and read
    // as one piece (a plot changes too often to keep)
    if (
      stackable && sQuads.size() >= 2u && std::none_of(sQuads.begin(), sQuads.end(), tooLarge) &&
      renderer.QueueShapeStack(*primBatcher, sQuads.data(), sQuads.size(), mVertexAlpha)
    ) {
      return true;
    }
    for (std::size_t i = 0; i < sQuads.size(); ++i) {
      // the next filled layer over this one, with only hollow ones between
      std::size_t j = i + 1;
      while (j < sQuads.size() && sQuads[j].mHasHole) {
        ++j;
      }
      float middle[4];
      if (
        ren_UiShapeMergeMiddles && j < sQuads.size() && tooLarge(sQuads[i]) && tooLarge(sQuads[j]) &&
        UiShapeMergeMiddle(sQuads[i], sQuads.data() + i + 1, j - i - 1, sQuads[j], middle)
      ) {
        if (!renderer.QueueShape(*primBatcher, sQuads[i], mVertexAlpha, middle)) {
          return false;
        }
        for (std::size_t k = i + 1; k < j; ++k) {
          if (!renderer.QueueShape(*primBatcher, sQuads[k], mVertexAlpha)) {
            return false;
          }
        }
        if (!renderer.QueueShape(*primBatcher, sQuads[j], mVertexAlpha, middle, &sQuads[i])) {
          return false;
        }
        i = j;
        continue;
      }
      if (!renderer.QueueShape(*primBatcher, sQuads[i], mVertexAlpha)) {
        return false;
      }
    }
    return true;
  };
  bool ok = queue(mShapeLayers, true);
  if (ok && !mPlots.empty() && scale > 0.0f) {
    static std::vector<UiShapeLayer> sPlotLayers; // the UI draws on one thread
    for (const UiPlot& plot : mPlots) {
      UiPlotLayers(plot, (right - left) / scale, (bottom - top) / scale, sPlotLayers);
      ok = ok && queue(sPlotLayers, false);
    }
  }
  return ok;
}

namespace
{
  std::vector<moho::WeakPtr<moho::CScriptObject>> sShapeFallbacks;
} // namespace

void moho::UI_ShapesUnavailable(
  CMauiBitmap* const bitmap
)
{
  if (bitmap == nullptr || (bitmap->mShapeLayers.empty() && bitmap->mPlots.empty())) {
    return;
  }
  bitmap->mShapeLayers.clear();
  bitmap->mPlots.clear();
  bitmap->ShapesChanged();
  sShapeFallbacks.emplace_back(static_cast<CScriptObject*>(bitmap));
}

void moho::UI_RunShapeFallbacks()
{
  if (sShapeFallbacks.empty()) {
    return;
  }
  std::vector<WeakPtr<CScriptObject>> pending;
  pending.swap(sShapeFallbacks);
  for (const WeakPtr<CScriptObject>& weak : pending) {
    if (CScriptObject* const object = weak.GetObjectPtr(); object != nullptr) {
      object->RunScript("OnShapesUnavailable");
    }
  }
}

bool moho::CMauiBitmap::DrawPicture(
  CD3DPrimBatcher* const primBatcher
)
{
  if (primBatcher == nullptr || mVecPicture < 0) {
    return false;
  }
  const float left = Layout(kLayoutLeft);
  const float top = Layout(kLayoutTop);
  const float right = Layout(kLayoutRight);
  const float bottom = Layout(kLayoutBottom);
  // the bitmap's alpha times the picture colour's
  const std::uint32_t alpha = ((mVecColor >> 24u) * (mVertexAlpha >> 24u) + 127u) / 255u;
  const std::uint32_t color = (alpha << 24u) | (mVecColor & 0x00ffffffu);
  const RetainInputs inputs = {
    2u,
    Bits(left),
    Bits(top),
    Bits(right),
    Bits(bottom),
    color,
    static_cast<std::uint32_t>(mVecPicture),
    Bits(mVecStroke),
    UI_VecPackGeneration(),
    0u,
    0u,
    0u
  };
  return QueueRetained(*primBatcher, *this, inputs, [&] {
    return MsdfTextGpuRenderer::Get().QueuePicture(
      *primBatcher, static_cast<std::uint32_t>(mVecPicture), left, top, right, bottom, color, mVecStroke
    );
  });
}

int moho::cfunc_CMauiBitmapSetPicture(
  lua_State* const luaContext
)
{
  LuaPlus::LuaState* const state = ResolveBindingState(luaContext);
  lua_State* const L = state->m_state;
  const int argc = lua_gettop(L);
  if (argc < 2 || argc > 4) {
    luaL_error(L, "Bitmap:SetPicture(name|nil[, color[, strokeScale]])");
  }
  LuaPlus::LuaObject bitmapObject(LuaPlus::LuaStackObject(state, 1));
  CMauiBitmap* const bitmap = SCR_FromLua_CMauiBitmap(bitmapObject, state);
  if (bitmap == nullptr) {
    return 0;
  }
  bitmap->LookChanged();
  if (lua_isnil(L, 2)) {
    bitmap->mVecPicture = -1;
    lua_pushboolean(L, 0);
    return 1;
  }
  if (!lua_isstring(L, 2)) {
    luaL_error(L, "Bitmap:SetPicture: the name must be a string");
  }
  std::uint32_t color = 0xffffffffu;
  if (argc >= 3 && !lua_isnil(L, 3) && (!lua_isstring(L, 3) || !SCR_ParseColor(lua_tostring(L, 3), &color))) {
    luaL_error(L, "Bitmap:SetPicture: the colour must be a colour string");
  }
  float stroke = 1.0f;
  if (argc >= 4 && !lua_isnil(L, 4)) {
    stroke = lua_isnumber(L, 4) ? static_cast<float>(lua_tonumber(L, 4)) : -1.0f;
    if (!(stroke > 0.0f && stroke <= 8.0f)) {
      luaL_error(L, "Bitmap:SetPicture: the stroke scale must be a number above 0 and at most 8");
    }
  }
  // true when the picture will be drawn by the GPU; false: the caller keeps its texture
  int index = -1;
  if (UI_EnsureVecPack()) {
    const std::shared_ptr<const UiVecPack> pack = UI_GetVecPack();
    if (const UiVecPicture* const picture = pack->Find(lua_tostring(L, 2)); picture != nullptr) {
      index = static_cast<int>(picture - pack->Pictures().data());
    }
  }
  bitmap->mVecPicture = index;
  bitmap->mVecColor = color;
  bitmap->mVecStroke = stroke;
  lua_pushboolean(L, index >= 0 && MsdfTextGpuRenderer::Get().IsActive() ? 1 : 0);
  return 1;
}

moho::CScrLuaInitForm* moho::func_CMauiBitmapSetPicture_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "SetPicture",
    &moho::cfunc_CMauiBitmapSetPicture,
    &moho::CScrLuaMetatableFactory<moho::CMauiBitmap>::Instance(),
    "CMauiBitmap",
    "bool Bitmap:SetPicture(name|nil[, color[, strokeScale]]) - a picture of the interface's vector pack drawn by the "
    "GPU in place of the texture, `color` its currentColor, its strokes `strokeScale` times as wide; false when it "
    "can't be (no pack, no such picture, no GPU path): the texture stays"
  );
  return &binder;
}

int moho::cfunc_CMauiBitmapSetShapes(
  lua_State* const luaContext
)
{
  LuaPlus::LuaState* const state = ResolveBindingState(luaContext);
  lua_State* const L = state->m_state;
  const int argc = lua_gettop(L);
  if (argc < 2 || argc > 3) {
    luaL_error(L, "Bitmap:SetShapes(layers|nil[, scale]) takes 1 or 2 arguments");
  }
  LuaPlus::LuaObject bitmapObject(LuaPlus::LuaStackObject(state, 1));
  CMauiBitmap* const bitmap = SCR_FromLua_CMauiBitmap(bitmapObject, state);
  if (bitmap == nullptr) {
    return 0;
  }
  std::vector<UiShapeLayer> layers;
  if (lua_istable(L, 2)) {
    for (int i = 1;; ++i) {
      lua_rawgeti(L, 2, i);
      if (lua_isnil(L, -1)) {
        lua_pop(L, 1);
        break;
      }
      UiShapeLayer layer;
      std::string why;
      if (!UiShapeLayerFromLua(L, -1, layer, why)) {
        lua_pop(L, 1);
        luaL_error(L, "Bitmap:SetShapes layer %d: %s", i, why.c_str());
      }
      lua_pop(L, 1);
      layers.push_back(layer);
    }
  } else if (!lua_isnil(L, 2)) {
    luaL_error(L, "Bitmap:SetShapes(layers|nil[, scale]): layers must be a table or nil");
  }
  float scale = 1.0f;
  if (argc == 3 && lua_isnumber(L, 3)) {
    scale = static_cast<float>(lua_tonumber(L, 3));
  }
  bitmap->mShapeLayers = std::move(layers);
  bitmap->ShapesChanged();
  bitmap->mShapeScale = std::isfinite(scale) && scale > 0.0f && scale <= 64.0f ? scale : 1.0f;
  return 0;
}

int moho::cfunc_CMauiBitmapSetPlot(
  lua_State* const luaContext
)
{
  LuaPlus::LuaState* const state = ResolveBindingState(luaContext);
  lua_State* const L = state->m_state;
  const int argc = lua_gettop(L);
  if (argc < 2 || argc > 7) {
    luaL_error(L, "Bitmap:SetPlot(nil) or Bitmap:SetPlot(values, top, lineColor, lineWidth[, fillColor[, slots]])");
  }
  LuaPlus::LuaObject bitmapObject(LuaPlus::LuaStackObject(state, 1));
  CMauiBitmap* const bitmap = SCR_FromLua_CMauiBitmap(bitmapObject, state);
  if (bitmap == nullptr) {
    return 0;
  }
  if (lua_isnil(L, 2)) {
    bitmap->mPlots.clear();
    bitmap->ShapesChanged();
    return 0;
  }
  if (!lua_istable(L, 2) || argc < 5) {
    luaL_error(L, "Bitmap:SetPlot(values, top, lineColor, lineWidth[, fillColor[, slots]]): values must be a table");
  }
  UiPlot plot;
  constexpr int kMaxValues = 1024;
  for (int i = 1; i <= kMaxValues; ++i) {
    lua_rawgeti(L, 2, i);
    if (lua_isnil(L, -1)) {
      lua_pop(L, 1);
      break;
    }
    const float v = lua_isnumber(L, -1) ? static_cast<float>(lua_tonumber(L, -1)) : 0.0f;
    lua_pop(L, 1);
    plot.mValues.push_back(std::isfinite(v) ? v : 0.0f);
  }
  const auto number = [&](const int index, const float fallback, const float low, const float high) {
    const float v = lua_isnumber(L, index) ? static_cast<float>(lua_tonumber(L, index)) : fallback;
    return std::isfinite(v) ? std::clamp(v, low, high) : fallback;
  };
  const auto color = [&](const int index) {
    std::uint32_t c = 0u;
    if (
      index <= argc && !lua_isnil(L, index) && (!lua_isstring(L, index) || !SCR_ParseColor(lua_tostring(L, index), &c))
    ) {
      luaL_error(L, "Bitmap:SetPlot: argument %d must be a colour", index - 1);
    }
    return c;
  };
  plot.mTop = number(3, 1.0f, 0.0f, 1.0e9f);
  plot.mLineColor = color(4);
  plot.mLineWidth = number(5, 1.0f, 0.0f, 64.0f);
  plot.mFillColor = color(6);
  plot.mSlots = argc >= 7 ? static_cast<int>(number(7, 0.0f, 0.0f, static_cast<float>(kMaxValues))) : 0;
  bitmap->mPlots.clear();
  bitmap->mPlots.push_back(std::move(plot));
  bitmap->ShapesChanged();
  return 0;
}

int moho::cfunc_CMauiBitmapSetBars(
  lua_State* const luaContext
)
{
  LuaPlus::LuaState* const state = ResolveBindingState(luaContext);
  lua_State* const L = state->m_state;
  if (lua_gettop(L) != 2 || (!lua_isnil(L, 2) && !lua_istable(L, 2))) {
    luaL_error(L, "Bitmap:SetBars(nil) or Bitmap:SetBars({left, top, width, height, color, ...})");
  }
  LuaPlus::LuaObject bitmapObject(LuaPlus::LuaStackObject(state, 1));
  CMauiBitmap* const bitmap = SCR_FromLua_CMauiBitmap(bitmapObject, state);
  if (bitmap == nullptr) {
    return 0;
  }
  bitmap->mPlots.clear();
  bitmap->ShapesChanged();
  if (lua_isnil(L, 2)) {
    return 0;
  }
  // screen pixels in, design units kept: the layers are scaled back to pixels when drawn
  const float scale = bitmap->mShapeScale * UiShapeGlobalScale();
  UiPlot plot;
  constexpr int kMaxBars = 1024;
  for (int i = 0; i < kMaxBars; ++i) {
    float values[4] = {};
    lua_rawgeti(L, 2, i * 5 + 1);
    if (lua_isnil(L, -1)) {
      lua_pop(L, 1);
      break;
    }
    lua_pop(L, 1);
    for (int k = 0; k < 4; ++k) {
      lua_rawgeti(L, 2, i * 5 + 1 + k);
      const float v = lua_isnumber(L, -1) ? static_cast<float>(lua_tonumber(L, -1)) : 0.0f;
      lua_pop(L, 1);
      values[k] = std::isfinite(v) ? v / scale : 0.0f;
    }
    std::uint32_t color = 0u;
    lua_rawgeti(L, 2, i * 5 + 5);
    if (!lua_isstring(L, -1) || !SCR_ParseColor(lua_tostring(L, -1), &color)) {
      luaL_error(L, "Bitmap:SetBars: bar %d's colour must be a colour", i + 1);
    }
    lua_pop(L, 1);
    plot.mBars.push_back({values[0], values[1], values[2], values[3], color});
  }
  bitmap->mPlots.push_back(std::move(plot));
  return 0;
}

moho::CScrLuaInitForm* moho::func_CMauiBitmapSetBars_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "SetBars",
    &moho::cfunc_CMauiBitmapSetBars,
    &moho::CScrLuaMetatableFactory<moho::CMauiBitmap>::Instance(),
    "CMauiBitmap",
    "Bitmap:SetBars(bars|nil) - filled rectangles drawn as GPU shapes where the GPU can, five values each: left, top, "
    "width, height in screen pixels from the bitmap's top-left, and a colour; replaces a SetPlot graph"
  );
  return &binder;
}

moho::CScrLuaInitForm* moho::func_CMauiBitmapSetPlot_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "SetPlot",
    &moho::cfunc_CMauiBitmapSetPlot,
    &moho::CScrLuaMetatableFactory<moho::CMauiBitmap>::Instance(),
    "CMauiBitmap",
    "Bitmap:SetPlot(values|nil, top, lineColor, lineWidth[, fillColor[, slots]]) - a line graph across the bitmap "
    "drawn "
    "as GPU shapes where the GPU can: values spread evenly, the last at the right edge over `slots` places, `top` at "
    "the top; widths in design units"
  );
  return &binder;
}

moho::CScrLuaInitForm* moho::func_CMauiBitmapSetShapes_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "SetShapes",
    &moho::cfunc_CMauiBitmapSetShapes,
    &moho::CScrLuaMetatableFactory<moho::CMauiBitmap>::Instance(),
    "CMauiBitmap",
    "Bitmap:SetShapes(layers|nil[, scale]) - vector layers drawn in place of the texture where the GPU can, each "
    "{ kind = 'box'|'line'|'circle', l, t, r, b, w, h, cut, round, notch, fill, scan, line, core, glow, halo, "
    "haloBlur, "
    "intensity, wash, washColor, washAlpha, washBlur, edge, edgeColor, shadow, shadowAlpha, shadowDrop, alpha, points, "
    "anchor }, lengths in design units times scale"
  );
  return &binder;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_InternalCreateBitmapL`.
 */
int moho::cfunc_InternalCreateBitmap(
  lua_State* const luaContext
)
{
  return cfunc_InternalCreateBitmapL(ResolveBindingState(luaContext));
}

/**
 * Publishes the global `InternalCreateBitmap(...)` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_InternalCreateBitmap_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "InternalCreateBitmap",
    &moho::cfunc_InternalCreateBitmap,
    nullptr,
    "<global>",
    kInternalCreateBitmapHelpText
  );
  return &binder;
}

/**
 * Reads `(luaobj,parent)`, constructs one `CMauiBitmap`, dispatches `OnInit`,
 * and pushes the created control object.
 */
int moho::cfunc_InternalCreateBitmapL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 2, kInternalCreateBitmapHelpText);

  LuaPlus::LuaObject parentObject(LuaPlus::LuaStackObject(state, 2));
  CMauiControl* const parentControl = SCR_FromLua_CMauiControl(parentObject, state);

  LuaPlus::LuaObject luaObject(LuaPlus::LuaStackObject(state, 1));
  // real object size has to be spelled out here.
  auto* const bitmap = AllocateZeroedUiObject<CMauiBitmap>(0x18Cu);
  new (bitmap) CMauiBitmap(&luaObject, parentControl);
  bitmap->DoInit();
  bitmap->mLuaObj.PushStack(state);
  return 1;
}
namespace
{
  [[nodiscard]] std::int32_t GetBitmapTextureBatchCount(
    const moho::CMauiBitmap* const bitmap
  ) noexcept
  {
    const std::shared_ptr<moho::CD3DBatchTexture>* const textureStart = bitmap->mTextureBatches.begin();
    return textureStart != nullptr ? static_cast<std::int32_t>(bitmap->mTextureBatches.end() - textureStart) : 0;
  }

  /**
   * Stores one alpha-hit-test boolean lane into one bitmap runtime view.
   */
  moho::CMauiBitmap* SetBitmapAlphaHitTestEnabled(
    moho::CMauiBitmap* const bitmap,
    const bool enabled
  ) noexcept
  {
    bitmap->mUseAlphaHitTest = enabled;
    return bitmap;
  }

  /**
   * Stores one tiled-render boolean lane into one bitmap runtime view.
   */
  moho::CMauiBitmap* SetBitmapTiledEnabled(
    moho::CMauiBitmap* const bitmap,
    const bool enabled
  ) noexcept
  {
    if (bitmap->mIsTiled != enabled) {
      bitmap->LookChanged();
    }
    bitmap->mIsTiled = enabled;
    return bitmap;
  }

  /**
   * Stores one loop-enabled boolean lane into one bitmap runtime view.
   */
  moho::CMauiBitmap* SetBitmapLoopEnabled(
    moho::CMauiBitmap* const bitmap,
    const bool enabled
  ) noexcept
  {
    bitmap->mDoLoop = enabled;
    return bitmap;
  }

  /**
   * Reads one current-frame index lane from one bitmap runtime view.
   */
  std::int32_t ReadBitmapCurrentFrame(
    const moho::CMauiBitmap* const bitmap
  ) noexcept
  {
    return bitmap->mCurrentFrame;
  }

  /**
   * Enables bitmap animation/frame updates when there are at least two queued
   * textures; returns remaining texture-slot count.
   */
  std::uint32_t EnableBitmapAnimationIfMultipleTextures(
    moho::CMauiBitmap* const bitmap
  ) noexcept
  {
    const auto* const batchCursor = bitmap->mTextureBatches.end();
    if (batchCursor == nullptr) {
      return 0u;
    }

    const std::uint32_t remainingSlots =
      static_cast<std::uint32_t>(bitmap->mTextureBatches.capacity() - bitmap->mTextureBatches.size());
    if (remainingSlots > 1u) {
      bitmap->mIsPlaying = true;
      bitmap->SetNeedsFrameUpdate(true);
    }
    return remainingSlots;
  }
} // namespace

/**
 * Constructs one bitmap control from Lua object + parent, initializes texture
 * sequence/state lanes, and binds bitmap width/height lazy-vars into Lua.
 */
moho::CMauiBitmap::CMauiBitmap(
  LuaPlus::LuaObject* const luaObject,
  CMauiControl* const parent
)
  : CMauiControl(luaObject, parent, "Bitmap")
  , mBitmapWidthLV(LuaStateOf(luaObject))
  , mBitmapHeightLV(LuaStateOf(luaObject))
{
  mU1 = 1.0f;
  mV1 = 1.0f;
  mU0 = 0.0f;
  mV0 = 0.0f;
  mHitMask = nullptr;
  mUseAlphaHitTest = false;
  mIsTiled = false;
  mFrameDurationSeconds = 1.0f / 12.0f;
  mIsPlaying = false;
  mDoLoop = false;
  mCurrentFrame = 0;
  mCurrentFrameTimeSeconds = 0.0f;

  LuaPlus::LuaObject& controlLuaObject = mLuaObj;
  controlLuaObject.SetObject("BitmapWidth", &mBitmapWidthLV);
  controlLuaObject.SetObject("BitmapHeight", &mBitmapHeightLV);
}

/**
 * Deletes the hit mask. The rest is member destruction - the frame pattern,
 * both lazy vars and the texture batches - before `~CMauiControl`.
 */
moho::CMauiBitmap::~CMauiBitmap()
{
  delete mHitMask;
  mHitMask = nullptr;
}

/**
 * Applies base bounds hit-testing first, then uses packed hit-mask lanes when
 * present; otherwise optionally checks texture alpha at the texel drawn there.
 */
bool moho::CMauiBitmap::HitTest(
  const float x,
  const float y
)
{
  const bool baseHit = CMauiControl::HitTest(x, y);
  if (!baseHit) {
    return false;
  }

  const float localX = x - Layout(kLayoutLeft);
  const float localY = y - Layout(kLayoutTop);

  const scfa::BitArray2D* const hitMask = mHitMask;
  if (hitMask != nullptr) {
    const int sampleX = static_cast<int>(localX);
    const int sampleY = static_cast<int>(localY);
    const std::uint32_t bitMask = 1u << (static_cast<std::uint32_t>(sampleY) & 0x1Fu);
    const int wordRow = static_cast<int>(static_cast<std::uint32_t>(sampleY) >> 5u);
    const int wordIndex = sampleX + (hitMask->width * wordRow);
    return (hitMask->ptr[wordIndex] & static_cast<std::int32_t>(bitMask)) != 0;
  }

  if (!mUseAlphaHitTest) {
    return baseHit;
  }

  // Changed in our engine implementation: without a texture, which DoRender allows for too, the whole bitmap is hit.
  // The original read the first of no frames.
  if (mFrames.empty() || mTextureBatches.empty()) {
    return baseHit;
  }
  const std::shared_ptr<CD3DBatchTexture>& texture = mTextureBatches[mFrames[mCurrentFrame]];
  if (!texture) {
    return baseHit;
  }

  // Changed in our engine implementation: the texel DoRender draws at the point. The original took the screen pixel
  // for it, so a bitmap drawn larger than its texture (the interface's scale) was asked for texels outside it.
  const auto texelAt =
    [this](const float at, const float drawn, const std::uint32_t texels, const float uv0, const float uv1) {
    const float size = static_cast<float>(texels);
    const float texel = mIsTiled ? std::fmod(at, size) : (uv0 * drawn + at * (uv1 - uv0)) * size / drawn;
    return static_cast<std::uint32_t>(std::max(0.0f, std::min(size - 1.0f, texel)));
  };
  const std::uint32_t texelX = texelAt(localX, Layout(kLayoutRight) - Layout(kLayoutLeft), texture->mWidth, mU0, mU1);
  const std::uint32_t texelY = texelAt(localY, Layout(kLayoutBottom) - Layout(kLayoutTop), texture->mHeight, mV0, mV1);
  return texture->GetAlphaAt(texelX, texelY) != 0u;
}

/**
 * Added in our engine implementation: true when DoRender would draw one solid texture colour, opaque and untinted in
 * alpha, over the whole of the given rectangle, so nothing drawn under it in the same pass can show.
 */
bool moho::CMauiBitmap::CoversOpaquely(
  const float left,
  const float top,
  const float right,
  const float bottom
)
{
  if (
    !mShapeLayers.empty() || !mPlots.empty() || mVecPicture >= 0 || mTextureBatches.empty() || mCurrentFrame < 0 ||
    mCurrentFrame >= static_cast<std::int32_t>(mFrames.size())
  ) {
    return false;
  }
  const std::int32_t frameIndex = mFrames[mCurrentFrame];
  if (frameIndex < 0 || frameIndex >= static_cast<std::int32_t>(mTextureBatches.size())) {
    return false;
  }
  const CD3DBatchTexture* const texture = mTextureBatches[frameIndex].get();
  if (
    texture == nullptr || !texture->mSolid || (texture->mSolidColor >> 24u) != 0xFFu || (mVertexAlpha >> 24u) != 0xFFu
  ) {
    return false;
  }
  return Layout(kLayoutLeft) <= left && Layout(kLayoutTop) <= top && Layout(kLayoutRight) >= right &&
    Layout(kLayoutBottom) >= bottom;
}

/**
 * Renders the current animation frame's texture batch over the control bounds, as a tiled quad when tiling is enabled
 * or a UV-clipped quad otherwise. No-op when no frames/textures are bound.
 */
void moho::CMauiBitmap::DoRender(
  CD3DPrimBatcher* const primBatcher,
  const std::int32_t drawMask
)
{
  (void)drawMask;

  // Added in our engine implementation: vector layers, where the instanced interface pass can draw them;
  // elsewhere the texture (when Lua set one) stands in.
  if ((!mShapeLayers.empty() || !mPlots.empty()) && DrawShapeLayers(primBatcher)) {
    return;
  }
  if (mVecPicture >= 0 && DrawPicture(primBatcher)) {
    return;
  }

  if (mFrames.empty() || mTextureBatches.empty()) {
    return;
  }

  const std::int32_t frameIndex = mFrames[mCurrentFrame];
  if (!mTextureBatches[frameIndex]) {
    return;
  }

  const float bottom = Layout(kLayoutBottom);
  const float right = Layout(kLayoutRight);
  const float top = Layout(kLayoutTop);
  const float left = Layout(kLayoutLeft);

  scfa::Rect2f destRect;
  destRect.x0 = left;
  destRect.z0 = top;
  destRect.x1 = right;
  destRect.z1 = bottom;

  const std::shared_ptr<CD3DBatchTexture> texture = mTextureBatches[frameIndex];
  // Added in our engine implementation (ui_CoverCull): transparent black changes no pixel under any blend the
  // interface draws with, so it isn't drawn.
  if (ui_CoverCull && texture->mSolid && texture->mSolidColor == 0u) {
    return;
  }
  // Added in our engine implementation (ui_CoverCull): a bitmap without width or height covers no pixel, as an empty
  // status bar; drawn, it still took a draw of its own.
  if (ui_CoverCull && (right == left || bottom == top)) {
    return;
  }
  const std::uint32_t vertexColor = mVertexAlpha;

  // Added in our engine implementation: a picture drawn from a design SVG file that the vector pack holds is drawn
  // on the GPU from the pack, filling the bitmap as the texture would (untinted, not tiled, whole or the part SetUV
  // names, as a slider's lit part up to its knob).
  const bool whole = mU0 == 0.0f && mV0 == 0.0f && mU1 == 1.0f && mV1 == 1.0f;
  const bool part = mU0 >= 0.0f && mV0 >= 0.0f && mU1 <= 1.0f && mV1 <= 1.0f && mU1 > mU0 && mV1 > mV0;
  const float uv[4] = {mU0, mV0, mU1, mV1};
  if (
    ren_UiSvgPictures && !texture->mVecSource.empty() && !mIsTiled && (vertexColor & 0x00ffffffu) == 0x00ffffffu &&
    (whole || part) && UI_EnsureVecPack()
  ) {
    bool drawn = false;
    if (texture->mVecSource.front() == '#') {
      // a picture the interface's Lua made (UiVecLuaPictures.h), named by its serial
      const auto serial = static_cast<std::uint32_t>(std::strtoul(texture->mVecSource.c_str() + 1, nullptr, 10));
      const RetainInputs inputs = {
        3u,
        Bits(left),
        Bits(top),
        Bits(right),
        Bits(bottom),
        vertexColor,
        serial,
        whole ? 1u : 0u,
        Bits(mU0),
        Bits(mV0),
        Bits(mU1),
        Bits(mV1)
      };
      drawn = serial != 0u && QueueRetained(*primBatcher, *this, inputs, [&] {
        return MsdfTextGpuRenderer::Get().QueuePicture(
          *primBatcher, 0u, left, top, right, bottom, vertexColor, 1.0f, serial, whole ? nullptr : uv
        );
      });
    } else {
      const std::shared_ptr<const UiVecPack> pack = UI_GetVecPack();
      if (texture->mVecGeneration != UI_VecPackGeneration()) {
        const UiVecPicture* const picture = pack ? pack->Find(texture->mVecSource) : nullptr;
        texture->mVecPicture = picture != nullptr ? static_cast<std::int32_t>(picture - pack->Pictures().data()) : -1;
        texture->mVecGeneration = UI_VecPackGeneration();
      }
      // the picture is named by its index in this generation of the pack; the uv decides the part shown
      const RetainInputs inputs = {
        4u ^ (UI_VecPackGeneration() << 3u),
        Bits(left),
        Bits(top),
        Bits(right),
        Bits(bottom),
        vertexColor,
        static_cast<std::uint32_t>(texture->mVecPicture),
        whole ? 1u : 0u,
        Bits(mU0),
        Bits(mV0),
        Bits(mU1),
        Bits(mV1)
      };
      drawn = texture->mVecPicture >= 0 && QueueRetained(*primBatcher, *this, inputs, [&] {
        return MsdfTextGpuRenderer::Get().QueuePicture(
          *primBatcher,
          static_cast<std::uint32_t>(texture->mVecPicture),
          left,
          top,
          right,
          bottom,
          vertexColor,
          1.0f,
          0u,
          whole ? nullptr : uv
        );
      });
    }
    if (drawn) {
      return;
    }
  }
  // Added in our engine implementation (ui_BatcherWho): why a picture with a vector form is drawn as its texture
  if (ui_BatcherWho > 0 && !texture->mVecSource.empty()) {
    scfa::Logf(
      "ui_BatcherWho: vector form %s not drawn: pictures on %d, tiled %d, colour %08x, uv %g %g %g %g, picture %d",
      texture->mVecSource.c_str(),
      ren_UiSvgPictures ? 1 : 0,
      mIsTiled ? 1 : 0,
      vertexColor,
      mU0,
      mV0,
      mU1,
      mV1,
      texture->mVecSource.front() == '#'
        ? UI_LuaVecIndex(static_cast<std::uint32_t>(std::strtoul(texture->mVecSource.c_str() + 1, nullptr, 10)))
        : texture->mVecPicture
    );
  } else if (ui_BatcherWho > 0) {
    scfa::Logf("ui_BatcherWho: no vector form for this texture (%dx%d)", texture->mWidth, texture->mHeight);
  }
  primBatcher->SetTexture(texture);

  if (mIsTiled) {
    scfa::Rect2f tileRect;
    tileRect.x0 = 0.0f;
    tileRect.z0 = 0.0f;
    tileRect.x1 = (right - left) / static_cast<float>(texture->mWidth);
    tileRect.z1 = (bottom - top) / static_cast<float>(texture->mHeight);
    DRAW_TiledQuad(primBatcher, destRect, tileRect, destRect, vertexColor);
  } else {
    scfa::Rect2f uvRect;
    uvRect.x0 = mU0;
    uvRect.z0 = mV0;
    uvRect.x1 = mU1;
    uvRect.z1 = mV1;
    DRAW_ClippedQuad(primBatcher, destRect, uvRect, destRect, vertexColor);
  }
  // Added in our engine implementation (ui_KeptBlocks): a quad left in the batcher isn't in the instanced list
  if (!primBatcher->mVertices.empty()) {
    MsdfTextGpuRenderer::Get().PieceNotKept();
  }
}

/**
 * Copies texture-batch lanes from `sourceBitmap` into this bitmap and refreshes
 * bitmap width/height lazy-vars from frame `0`.
 */
void moho::CMauiBitmap::ShareTextures(
  CMauiBitmap* const sourceBitmap
)
{

  LookChanged();
  mTextureBatches = sourceBitmap->mTextureBatches;

  const std::shared_ptr<CD3DBatchTexture>* const textureStart = mTextureBatches.begin();
  CScriptLazyVar_float::SetValue(&mBitmapWidthLV, static_cast<float>(textureStart->get()->mWidth));
  CScriptLazyVar_float::SetValue(&mBitmapHeightLV, static_cast<float>(textureStart->get()->mHeight));
}

/**
 * Appends one texture lane to this bitmap texture-batch list and updates width
 * and height lazy-vars for single-frame paths.
 */
void moho::CMauiBitmap::SetTexture(
  const std::shared_ptr<CD3DBatchTexture>& texture
)
{
  LookChanged();
  AppendBitmapTextureBatch(mTextureBatches, texture);

  const std::shared_ptr<CD3DBatchTexture>* const textureStart = mTextureBatches.begin();
  if (textureStart != nullptr && (mTextureBatches.end() - textureStart) == 1) {
    CScriptLazyVar_float::SetValue(&mBitmapWidthLV, static_cast<float>(texture->mWidth));
    CScriptLazyVar_float::SetValue(&mBitmapHeightLV, static_cast<float>(texture->mHeight));
    return;
  }

  const std::shared_ptr<CD3DBatchTexture>* const parentTexture = mTextureBatches.begin();
  const CD3DBatchTexture* const addedTexture = texture.get();
  if (addedTexture->mWidth != (*parentTexture)->mWidth || addedTexture->mHeight != (*parentTexture)->mHeight) {
    scfa::Warnf(
      "CMauiBitmap:SetTexture - bitmap #%d in the sequence differs in width or height from the parent.",
      GetBitmapTextureBatchCount(this)
    );
  }
}

/**
 * Rebuilds frame-pattern lanes from caller-provided frame indices, warning on
 * negative or out-of-range values.
 */
void moho::CMauiBitmap::SetFramePattern(
  const fa::vector<std::int32_t>& framePattern
)
{
  LookChanged();
  mFrames.clear();

  const std::int32_t textureCount = GetBitmapTextureBatchCount(this);
  const std::int32_t* const frameStart = framePattern.begin();
  if (frameStart == nullptr) {
    return;
  }

  const std::int32_t frameCount = static_cast<std::int32_t>(framePattern.end() - frameStart);
  for (std::int32_t frameCursor = 0; frameCursor < frameCount; ++frameCursor) {
    const std::int32_t requestedFrame = frameStart[frameCursor];
    if (requestedFrame >= 0) {
      if (requestedFrame > textureCount - 1) {
        scfa::Warnf(
          "Bitmap:SetFramePattern - Frame index %d in the frame pattern exceeds the number of textures(%d).",
          requestedFrame,
          textureCount
        );
      }
    } else {
      scfa::Warnf("Bitmap:SetFramePattern - Frame pattern contains negative frame index %d.", requestedFrame);
    }

    std::int32_t clampedFrame = textureCount - 1;
    if (requestedFrame < clampedFrame) {
      clampedFrame = requestedFrame;
    }
    if (clampedFrame < 0) {
      clampedFrame = 0;
    }
    mFrames.push_back(clampedFrame);
  }
}

/**
 * Rebuilds frame-pattern lanes to play texture batches forward.
 */
void moho::CMauiBitmap::SetForwardPattern()
{
  LookChanged();
  mFrames.clear();

  const std::int32_t textureCount = GetBitmapTextureBatchCount(this);
  for (std::int32_t frameIndex = 0; frameIndex < textureCount; ++frameIndex) {
    mFrames.push_back(frameIndex);
  }
}

/**
 * Rebuilds frame-pattern lanes to play texture batches backward.
 */
void moho::CMauiBitmap::SetBackwardPattern()
{
  LookChanged();
  mFrames.clear();

  const std::int32_t textureCount = GetBitmapTextureBatchCount(this);
  for (std::int32_t remaining = textureCount; remaining > 0; --remaining) {
    mFrames.push_back(remaining - 1);
  }
}

/**
 * Rebuilds one ping-pong frame sequence that returns to frame `0`.
 */
void moho::CMauiBitmap::SetPingPongPattern()
{
  LookChanged();
  mFrames.clear();

  const std::int32_t textureCount = GetBitmapTextureBatchCount(this);
  if (textureCount <= 0) {
    return;
  }

  for (std::int32_t frameIndex = 0; frameIndex < textureCount; ++frameIndex) {
    mFrames.push_back(frameIndex);
  }

  if (textureCount == 1) {
    return;
  }

  for (std::int32_t frameIndex = textureCount - 2; frameIndex >= 0; --frameIndex) {
    mFrames.push_back(frameIndex);
  }
}

/**
 * Rebuilds one loop-friendly ping-pong sequence that excludes endpoint
 * duplicates.
 */
void moho::CMauiBitmap::SetLoopPingPongPattern()
{
  LookChanged();
  mFrames.clear();

  const std::int32_t textureCount = GetBitmapTextureBatchCount(this);
  for (std::int32_t frameIndex = 0; frameIndex < textureCount; ++frameIndex) {
    mFrames.push_back(frameIndex);
  }

  if (textureCount <= 2) {
    return;
  }

  for (std::int32_t frameIndex = textureCount - 2; frameIndex > 0; --frameIndex) {
    mFrames.push_back(frameIndex);
  }
}

/**
 * Stops animated playback and dispatches `OnAnimationStopped` when active
 * multi-frame texture state is present.
 */
void moho::CMauiBitmap::StopAnimationPlayback()
{
  const auto* const batchBegin = mTextureBatches.begin();
  if (batchBegin == nullptr) {
    return;
  }

  const std::ptrdiff_t batchCount = mTextureBatches.end() - batchBegin;
  if (batchCount <= 1) {
    return;
  }

  mIsPlaying = false;
  SetNeedsFrameUpdate(false);
  RunScript("OnAnimationStopped");
}

/**
 * Clamps requested frame index to available frame range and stores it.
 */
std::int32_t moho::CMauiBitmap::SetFrame(
  const std::int32_t frameIndex
)
{

  std::int32_t selectedFrame = 0;
  const std::int32_t* const frameStart = mFrames.begin();
  if (frameStart != nullptr) {
    const std::int32_t frameCount = static_cast<std::int32_t>(mFrames.end() - frameStart);
    if (frameCount > 0) {
      selectedFrame = frameCount - 1;
    }
  }

  if (frameIndex < selectedFrame) {
    selectedFrame = frameIndex;
  }
  if (selectedFrame < 0) {
    selectedFrame = 0;
  }

  if (mCurrentFrame != selectedFrame) {
    LookChanged();
  }
  mCurrentFrame = selectedFrame;
  return selectedFrame;
}

/**
 * Dispatches the bitmap `OnFrame` script callback, advances the frame timer when playback is active, and wraps back to
 * frame-end handling once the current frame duration is exceeded.
 */
void moho::CMauiBitmap::Frame(
  const float deltaSeconds
)
{
  RunScriptNum("OnFrame", deltaSeconds);

  if (!mIsPlaying) {
    return;
  }

  const float nextFrameTime = deltaSeconds + mCurrentFrameTimeSeconds;
  mCurrentFrameTimeSeconds = nextFrameTime;
  if (nextFrameTime <= mFrameDurationSeconds) {
    return;
  }

  mCurrentFrameTimeSeconds = 0.0f;
  OnPatternEnd();
}

/**
 * Advances frame-pattern playback, handles loop/end behavior, and emits
 * `OnAnimationFinished`/`OnAnimationFrame` callbacks.
 */
void moho::CMauiBitmap::OnPatternEnd()
{
  const std::int32_t* const frameStart = mFrames.begin();
  if (frameStart == nullptr) {
    return;
  }

  const std::int32_t frameCount = static_cast<std::int32_t>(mFrames.end() - frameStart);
  if (frameCount <= 1) {
    return;
  }

  LookChanged();
  ++mCurrentFrame;
  if (mCurrentFrame < 0) {
    mCurrentFrame = 0;
  }

  const std::int32_t* const currentFrameStart = mFrames.begin();
  const std::int32_t currentFrameCount =
    currentFrameStart != nullptr ? static_cast<std::int32_t>(mFrames.end() - currentFrameStart) : 0;
  if (mCurrentFrame >= currentFrameCount) {
    if (mDoLoop) {
      mCurrentFrame = 0;
    } else {
      const std::int32_t* const terminalFrameStart = mFrames.begin();
      const std::int32_t terminalFrameCount =
        terminalFrameStart != nullptr ? static_cast<std::int32_t>(mFrames.end() - terminalFrameStart) : 0;
      mCurrentFrame = terminalFrameCount - 1;
      mIsPlaying = false;
      SetNeedsFrameUpdate(false);
    }

    RunScript("OnAnimationFinished");
  }

  CallbackInt("OnAnimationFrame", mCurrentFrame);
}

/**
 * Logs base CMauiControl state, then logs CMauiBitmap-specific texture batch count, current bitmap width/height (from
 * script lazy vars), UV rectangle, alpha hit-test flag, animation frame count, frame rate, playback state.
 */
void moho::CMauiBitmap::Dump()
{
  CMauiControl::Dump();
  scfa::Logf("CMauiBitmap");

  const int textureCount = static_cast<int>(mTextureBatches.size());

  const float bitmapHeight = CScriptLazyVar_float::GetValue(&mBitmapHeightLV);
  const float bitmapWidth = CScriptLazyVar_float::GetValue(&mBitmapWidthLV);
  scfa::Logf("Texture count = %d Width = %.3f Height = %.3f", textureCount, bitmapWidth, bitmapHeight);
  scfa::Logf("uv = %.3f,%.3f %.3f,%.3f", mU0, mV0, mU1, mV1);

  const char* const alphaHitTest = mUseAlphaHitTest ? "true" : "false";
  scfa::Logf("Alpha Hit Test is %s", alphaHitTest);

  const char* const playing = mIsPlaying ? "true" : "false";
  const int frameCount = static_cast<int>(mFrames.size());
  scfa::Logf(
    "Frames = %d Frame rate = %.3f Playing = %s Current Frame = %d",
    frameCount,
    mFrameDurationSeconds,
    playing,
    mCurrentFrame
  );
}

/**
 * Returns the cached reflection descriptor for `CMauiBitmap`, resolved via
 * RTTI on first use.
 */
scfa::RType* moho::CMauiBitmap::GetClass() const
{
  if (!sType) {
    sType = scfa::LookupRType(typeid(CMauiBitmap));
  }
  return sType;
}

/**
 * Packs `{this, GetClass()}` as a reflection reference handle.
 */
scfa::RRef moho::CMauiBitmap::GetDerivedObjectRef()
{
  return scfa::MakeSelfRef(this);
}

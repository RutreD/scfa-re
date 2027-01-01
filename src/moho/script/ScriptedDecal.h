// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include <memory>

#include "scfa/core/reflection/Reflection.h"
#include "moho/lua/CScrLuaBinderFwd.h"
#include "moho/misc/WeakPtr.h"
#include "moho/script/CScriptObject.h"
#include "moho/math/Vector2.h"
#include "moho/math/Vector3.h"

struct lua_State;

namespace LuaPlus
{
  class LuaState;
} // namespace LuaPlus

namespace moho
{
  class CameraImpl;
  class CWldSession;
  class CWldTerrainDecal;
  class IDecalManager;
  class RD3DTextureResource;

  class ScriptedDecal : public CScriptObject
  {
  public:
    /**
     * Initializes one scripted decal from the active world session and the
     * supplied Lua object payload.
     */
    ScriptedDecal(CWldSession* session, LuaPlus::LuaObject luaObject);

    ~ScriptedDecal() override;

    [[nodiscard]]
    scfa::RType* GetClass() const override;

    scfa::RRef GetDerivedObjectRef() override;

    /**
     * Stores one world-space position, re-centres the decal quad on it at the current heading, and republishes the
     * terrain decal's transform. Invalid (NaN) positions are dropped without touching any lane.
     */
    void SetPosition(const moho::math::Vector3f& worldPosition);

    /**
     * Projects one screen-space point onto the terrain through the world
     * camera and applies the resulting world-space position.
     */
    void SetPositionByScreen(const moho::math::Vector2f& screenPoint);

    /**
     * Resizes both this decal and the terrain decal it owns, then reapplies
     * the current position so the quad stays centred on it.
     */
    void SetScale(const moho::math::Vector3f& scale);

    /**
     * Added in our engine implementation: Lua `UserDecal:SetOrientation`.
     */
    void SetOrientation(float heading);

    /**
     * Loads one texture by path and rebuilds this decal's terrain decal around it: the previous decal is handed back to
     * the manager, a fresh one is created with the texture bound into name slot 0, distance fade disabled.
     */
    void SetTexture(const char* texturePath);

  public:
    static scfa::RType* sType;

    /**
     * The terrain decal this scripted decal drives, held weakly: the decal
     * manager owns it, and `CWldTerrainDecal`'s own teardown blanks this lane
     * through its `WeakObject` base.
     */
    WeakPtr<CWldTerrainDecal> mDecal;
    std::shared_ptr<RD3DTextureResource> mDynamicTexture;
    IDecalManager* mDecalManager;
    CameraImpl* mWorldCamera;
    moho::math::Vector3f mScale;
    /**
     * The point the decal is centred on. The engine keeps the centre instead
     * and gives the terrain decal the corner.
     */
    moho::math::Vector3f mWorldPosition;

    /**
     * Added in our engine implementation: the heading `SetOrientation` gave, in
     * radians. Kept here because `SetTexture` replaces the terrain decal.
     */
    float mHeading;
  };

  /**
   * Unwraps Lua callback state and forwards to `cfunc__c_CreateDecalL`.
   */
  int cfunc__c_CreateDecal(lua_State* luaContext);

  /**
   * Publishes the global Lua binder definition for `_c_CreateDecal`.
   */
  CScrLuaInitForm* func__c_CreateDecal_LuaFuncDef();

  /**
   * Creates one scripted decal from the active world session and returns its
   * Lua object, or nil when no session is active.
   */
  int cfunc__c_CreateDecalL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback context and forwards to `cfunc_ScriptedDecalSetTextureL`.
   */
  int cfunc_ScriptedDecalSetTexture(lua_State* luaContext);

  /**
   * Publishes the `ScriptedDecal:SetTexture(path)` Lua binder.
   */
  CScrLuaInitForm* func_ScriptedDecalSetTexture_LuaFuncDef();

  /**
   * Validates one scripted decal plus one texture-path string, then applies the texture.
   */
  int cfunc_ScriptedDecalSetTextureL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback context and forwards to `cfunc_ScriptedDecalSetScaleL`.
   */
  int cfunc_ScriptedDecalSetScale(lua_State* luaContext);

  /**
   * Publishes the `ScriptedDecal:SetScale(scaleVec3)` Lua binder.
   */
  CScrLuaInitForm* func_ScriptedDecalSetScale_LuaFuncDef();

  /**
   * Reads one scale vector, updates runtime decal scale lanes, and reapplies position.
   */
  int cfunc_ScriptedDecalSetScaleL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback context and forwards to
   * `cfunc_ScriptedDecalSetPositionByScreenL`.
   */
  int cfunc_ScriptedDecalSetPositionByScreen(lua_State* luaContext);

  /**
   * Publishes the `ScriptedDecal:SetPositionByScreen(screenPoint)` Lua binder.
   */
  CScrLuaInitForm* func_ScriptedDecalSetPositionByScreen_LuaFuncDef();

  /**
   * Converts one screen-space point via world camera projection and applies it.
   */
  int cfunc_ScriptedDecalSetPositionByScreenL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback context and forwards to `cfunc_ScriptedDecalSetPositionL`.
   */
  int cfunc_ScriptedDecalSetPosition(lua_State* luaContext);

  /**
   * Publishes the `ScriptedDecal:SetPosition(worldPoint)` Lua binder.
   */
  CScrLuaInitForm* func_ScriptedDecalSetPosition_LuaFuncDef();

  /**
   * Reads one world-space vector argument and applies it via `ScriptedDecal::SetPosition`.
   */
  int cfunc_ScriptedDecalSetPositionL(LuaPlus::LuaState* state);

  /**
   * Added in our engine implementation.
   *
   * Unwraps Lua callback context and forwards to `cfunc_ScriptedDecalSetOrientationL`.
   */
  int cfunc_ScriptedDecalSetOrientation(lua_State* luaContext);

  /**
   * Added in our engine implementation.
   *
   * Publishes the `ScriptedDecal:SetOrientation(heading)` Lua binder.
   */
  CScrLuaInitForm* func_ScriptedDecalSetOrientation_LuaFuncDef();

  /**
   * Added in our engine implementation.
   *
   * Reads one heading in radians and applies it via `ScriptedDecal::SetOrientation`.
   */
  int cfunc_ScriptedDecalSetOrientationL(LuaPlus::LuaState* state);

  /**
   * Unwraps Lua callback context and forwards to `cfunc_ScriptedDecalDestroyL`.
   */
  int cfunc_ScriptedDecalDestroy(lua_State* luaContext);

  /**
   * Publishes the `ScriptedDecal:Destroy()` Lua binder.
   */
  CScrLuaInitForm* func_ScriptedDecalDestroy_LuaFuncDef();

  /**
   * Resolves one scripted decal object and destroys it through virtual delete lane.
   */
  int cfunc_ScriptedDecalDestroyL(LuaPlus::LuaState* state);
} // namespace moho

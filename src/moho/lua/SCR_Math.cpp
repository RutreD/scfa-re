// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/lua/SCR_Math.h"
#include "moho/lua/CScrLuaObjectFactory.h"
#include "moho/lua/CScrLuaInitForm.h"

#include <cmath>

#include "legacy/math/X87Math.h"
#include "lua/LuaObject.h"
#include "moho/entity/Entity.h"
#include "moho/lua/CScrLuaBinder.h"
#include "moho/lua/SCR_FromLua.h"
#include "moho/lua/SCR_ToLua.h"
#include "moho/math/MathReflection.h"
#include "moho/math/QuaternionMath.h"

namespace
{
  constexpr const char* kVectorHelpText = "Create a vector (x,y,z)";
  constexpr const char* kVector2HelpText = "Create a vector (x,y)";
  constexpr const char* kPointVectorHelpText = "Create a point vector(px,py,pz, vx,vy,vz)";
  constexpr const char* kOrientFromDirHelpText = "quaternion OrientFromDir(vector)";
  constexpr const char* kEulerToQuaternionHelpText =
    "quaternion EulerToQuaternion(float roll, float pitch, float yaw) - converts euler angles to a quaternion";
  constexpr const char* kMinLerpHelpText =
    "quaternion MinLerp(float alpha, quaternion L, quaternion R) - returns minimal lerp between L and R";
  constexpr const char* kMinSlerpHelpText =
    "quaternion MinSlerp(float alpha, quaternion L, quaternion R) - returns minimal slerp between L and R";
  constexpr const char* kRectHelpText = "Create a 2d Rectangle (x0,y0,x1,y1)";
  constexpr const char* kVDist3HelpText = "Distance between two 3d points (v1,v2)";
  constexpr const char* kVDist3SqHelpText = "Square of Distance between two 3d points (v1,v2)";
  constexpr const char* kVDist2HelpText = "Distance between two 2d points (x1,y1,x2,y2)";
  constexpr const char* kVDist2SqHelpText = "Square of Distance between two 2d points (x1,y1,x2,y2)";
  constexpr const char* kVDotHelpText = "Dot product of two vectors";
  constexpr const char* kVDiffHelpText = "Difference of two vectors";
  constexpr const char* kVAddHelpText = "Addition of two vectors";
  constexpr const char* kVMultHelpText = "Multiplication of vector with scalar";
  constexpr const char* kVPerpDotHelpText = "Perp dot product of two vectors";
  constexpr const char* kMathIRoundHelpText = "Round a number to the nearest integer";
  constexpr const char* kMathLerpHelpText =
    "MATH_Lerp(s, a, b) or MATH_Lerp(s, sMin, sMax, a, b) -> number -- linear interpolation from a (at s=0 or "
    "s=sMin) to b (at s=1 or s=sMax)";

  /**
   * Leaves the stack as found. FAF hot-patch reader for a Lua vector argument: a non-table value is the zero vector; a
   * table's raw `[1]`, `[2]`, `[3]` (`lua_rawgeti`, no `__index`) are read with `lua_tonumber`.
   */
  [[nodiscard]] moho::math::Vector3f ReadLuaVector3OrZero(
    lua_State* const luaState,
    const int stackIndex
  )
  {
    moho::math::Vector3f vector{0.0f, 0.0f, 0.0f};
    if (!lua_istable(luaState, stackIndex)) {
      return vector;
    }

    lua_pushvalue(luaState, stackIndex);
    lua_rawgeti(luaState, -1, 1);
    vector.x = lua_tonumber(luaState, -1);
    lua_rawgeti(luaState, -2, 2);
    vector.y = lua_tonumber(luaState, -1);
    lua_rawgeti(luaState, -3, 3);
    vector.z = lua_tonumber(luaState, -1);
    lua_pop(luaState, 4);
    return vector;
  }

} // namespace

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_OrientFromDirL`.
 */
int moho::cfunc_OrientFromDir(
  lua_State* const luaContext
)
{
  return cfunc_OrientFromDirL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Implements global `OrientFromDir(vector)` and returns a quaternion Lua
 * object.
 */
int moho::cfunc_OrientFromDirL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 1, kOrientFromDirHelpText);

  LuaPlus::LuaStackObject argument(state, 1);
  LuaPlus::LuaObject directionObject(argument);
  moho::math::Vector3f direction{};
  SCR_FromLuaCopy<moho::math::Vector3<float>>(&directionObject, &direction);

  const moho::math::Quaternionf orientation = moho::COORDS_Orient(direction);
  LuaPlus::LuaObject luaOrientation = SCR_ToLua<moho::math::Quaternion<float>>(state, orientation);
  luaOrientation.PushStack(state);
  return 1;
}

/**
 * Publishes the global Lua binder definition for `OrientFromDir`.
 */
moho::CScrLuaInitForm* moho::func_OrientFromDir_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_CoreLuaInitSet(), "OrientFromDir", &moho::cfunc_OrientFromDir, nullptr, "<global>", kOrientFromDirHelpText
  );
  return &binder;
}

/**
 * Startup thunk that forwards registration to `func_OrientFromDir_LuaFuncDef`.
 */
moho::CScrLuaInitForm* moho::register_OrientFromDir_LuaFuncDef()
{
  return func_OrientFromDir_LuaFuncDef();
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_EulerToQuaternionL`.
 */
int moho::cfunc_EulerToQuaternion(
  lua_State* const luaContext
)
{
  return cfunc_EulerToQuaternionL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Implements global `EulerToQuaternion(float roll, float pitch, float yaw)`
 * and returns a quaternion Lua object.
 */
int moho::cfunc_EulerToQuaternionL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 3, kEulerToQuaternionHelpText);

  LuaPlus::LuaStackObject rollArg(state, 1);
  if (lua_type(state->m_state, 1) != LUA_TNUMBER) {
    LuaPlus::LuaStackObject::TypeError(&rollArg, "number");
  }
  const float roll = static_cast<float>(lua_tonumber(state->m_state, 1));

  LuaPlus::LuaStackObject pitchArg(state, 2);
  if (lua_type(state->m_state, 2) != LUA_TNUMBER) {
    LuaPlus::LuaStackObject::TypeError(&pitchArg, "number");
  }
  const float pitch = static_cast<float>(lua_tonumber(state->m_state, 2));

  LuaPlus::LuaStackObject yawArg(state, 3);
  if (lua_type(state->m_state, 3) != LUA_TNUMBER) {
    LuaPlus::LuaStackObject::TypeError(&yawArg, "number");
  }
  const float yaw = static_cast<float>(lua_tonumber(state->m_state, 3));

  const VEulers3 eulerAngles{roll, pitch, yaw};
  const moho::math::Quaternionf orientation = moho::EulerToQuaternion(eulerAngles);
  LuaPlus::LuaObject luaOrientation = SCR_ToLua<moho::math::Quaternion<float>>(state, orientation);
  luaOrientation.PushStack(state);
  return 1;
}

/**
 * Publishes the global Lua binder definition for `EulerToQuaternion`.
 */
moho::CScrLuaInitForm* moho::func_EulerToQuaternion_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_CoreLuaInitSet(),
    "EulerToQuaternion",
    &moho::cfunc_EulerToQuaternion,
    nullptr,
    "<global>",
    kEulerToQuaternionHelpText
  );
  return &binder;
}

/**
 * Startup thunk that forwards registration to
 * `func_EulerToQuaternion_LuaFuncDef`.
 */
moho::CScrLuaInitForm* moho::register_EulerToQuaternion_LuaFuncDef()
{
  return func_EulerToQuaternion_LuaFuncDef();
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_MinLerpL`.
 */
int moho::cfunc_MinLerp(
  lua_State* const luaContext
)
{
  return cfunc_MinLerpL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Implements global `MinLerp(float alpha, quaternion L, quaternion R)` and
 * returns the shortest-path normalized lerp of the input quaternions.
 */
int moho::cfunc_MinLerpL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 3, kMinLerpHelpText);

  LuaPlus::LuaStackObject alphaArg(state, 1);
  if (lua_type(state->m_state, 1) != LUA_TNUMBER) {
    LuaPlus::LuaStackObject::TypeError(&alphaArg, "number");
  }
  const float alpha = static_cast<float>(lua_tonumber(state->m_state, 1));

  LuaPlus::LuaStackObject leftArg(state, 2);
  LuaPlus::LuaObject leftObject(leftArg);
  moho::math::Quaternionf left{};
  SCR_FromLuaCopy<moho::math::Quaternion<float>>(&leftObject, &left);

  LuaPlus::LuaStackObject rightArg(state, 3);
  LuaPlus::LuaObject rightObject(rightArg);
  moho::math::Quaternionf right{};
  SCR_FromLuaCopy<moho::math::Quaternion<float>>(&rightObject, &right);

  // QuatLERP(q1 = R, q2 = L, out, alpha).
  moho::math::Quaternionf interpolated{};
  (void)moho::QuatLERP(&right, &left, &interpolated, alpha);
  LuaPlus::LuaObject luaOrientation = SCR_ToLua<moho::math::Quaternion<float>>(state, interpolated);
  luaOrientation.PushStack(state);
  return 1;
}

/**
 * Publishes the global Lua binder definition for `MinLerp`.
 */
moho::CScrLuaInitForm* moho::func_MinLerp_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_CoreLuaInitSet(), "MinLerp", &moho::cfunc_MinLerp, nullptr, "<global>", kMinLerpHelpText
  );
  return &binder;
}

/**
 * Startup thunk that forwards registration to `func_MinLerp_LuaFuncDef`.
 */
moho::CScrLuaInitForm* moho::register_MinLerp_LuaFuncDef()
{
  return func_MinLerp_LuaFuncDef();
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_MinSlerpL`.
 */
int moho::cfunc_MinSlerp(
  lua_State* const luaContext
)
{
  return cfunc_MinSlerpL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Implements global `MinSlerp(float alpha, quaternion L, quaternion R)` and
 * returns the shortest-path spherical interpolation of the input quaternions.
 */
int moho::cfunc_MinSlerpL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 3, kMinSlerpHelpText);

  LuaPlus::LuaStackObject alphaArg(state, 1);
  if (lua_type(state->m_state, 1) != LUA_TNUMBER) {
    LuaPlus::LuaStackObject::TypeError(&alphaArg, "number");
  }
  const float alpha = static_cast<float>(lua_tonumber(state->m_state, 1));

  LuaPlus::LuaStackObject leftArg(state, 2);
  LuaPlus::LuaObject leftObject(leftArg);
  moho::math::Quaternionf left{};
  SCR_FromLuaCopy<moho::math::Quaternion<float>>(&leftObject, &left);

  LuaPlus::LuaStackObject rightArg(state, 3);
  LuaPlus::LuaObject rightObject(rightArg);
  moho::math::Quaternionf right{};
  SCR_FromLuaCopy<moho::math::Quaternion<float>>(&rightObject, &right);

  // SLERP(q2 = R, q1 = L, out, alpha).
  moho::math::Quaternionf interpolated{};
  (void)moho::SLERP(&right, &left, &interpolated, alpha);
  LuaPlus::LuaObject luaOrientation = SCR_ToLua<moho::math::Quaternion<float>>(state, interpolated);
  luaOrientation.PushStack(state);
  return 1;
}

/**
 * Publishes the global Lua binder definition for `MinSlerp`.
 */
moho::CScrLuaInitForm* moho::func_MinSlerp_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_CoreLuaInitSet(), "MinSlerp", &moho::cfunc_MinSlerp, nullptr, "<global>", kMinSlerpHelpText
  );
  return &binder;
}

/**
 * Startup thunk that forwards registration to `func_MinSlerp_LuaFuncDef`.
 */
moho::CScrLuaInitForm* moho::register_MinSlerp_LuaFuncDef()
{
  return func_MinSlerp_LuaFuncDef();
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_VectorL`.
 */
int moho::cfunc_Vector(
  lua_State* const luaContext
)
{
  return cfunc_VectorL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Implements global `Vector(x, y, z)` and returns a Vector3f Lua object.
 */
int moho::cfunc_VectorL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 3, kVectorHelpText);

  LuaPlus::LuaStackObject xArg(state, 1);
  if (lua_type(state->m_state, 1) != LUA_TNUMBER) {
    LuaPlus::LuaStackObject::TypeError(&xArg, "number");
  }
  const float x = static_cast<float>(lua_tonumber(state->m_state, 1));

  LuaPlus::LuaStackObject yArg(state, 2);
  if (lua_type(state->m_state, 2) != LUA_TNUMBER) {
    LuaPlus::LuaStackObject::TypeError(&yArg, "number");
  }
  const float y = static_cast<float>(lua_tonumber(state->m_state, 2));

  LuaPlus::LuaStackObject zArg(state, 3);
  if (lua_type(state->m_state, 3) != LUA_TNUMBER) {
    LuaPlus::LuaStackObject::TypeError(&zArg, "number");
  }
  const float z = static_cast<float>(lua_tonumber(state->m_state, 3));

  const moho::math::Vector3f vector{x, y, z};
  LuaPlus::LuaObject vectorObject = SCR_ToLua(state, vector);
  vectorObject.PushStack(state);
  return 1;
}

/**
 * Publishes the global Lua binder definition for `Vector`.
 */
moho::CScrLuaInitForm* moho::func_Vector_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_CoreLuaInitSet(), "Vector", &moho::cfunc_Vector, nullptr, "<global>", kVectorHelpText
  );
  return &binder;
}

/**
 * Startup thunk that forwards registration to `func_Vector_LuaFuncDef`.
 */
moho::CScrLuaInitForm* moho::register_Vector_LuaFuncDef()
{
  return func_Vector_LuaFuncDef();
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_Vector2L`.
 */
int moho::cfunc_Vector2(
  lua_State* const luaContext
)
{
  return cfunc_Vector2L(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Implements global `Vector2(x, y)` and returns a Vector2f Lua object.
 */
int moho::cfunc_Vector2L(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 2, kVector2HelpText);

  LuaPlus::LuaStackObject xArg(state, 1);
  if (lua_type(state->m_state, 1) != LUA_TNUMBER) {
    LuaPlus::LuaStackObject::TypeError(&xArg, "number");
  }

  LuaPlus::LuaStackObject yArg(state, 2);
  if (lua_type(state->m_state, 2) != LUA_TNUMBER) {
    LuaPlus::LuaStackObject::TypeError(&yArg, "number");
  }

  const moho::math::Vector2<float> vector2{
    static_cast<float>(lua_tonumber(state->m_state, 1)), static_cast<float>(lua_tonumber(state->m_state, 2))
  };
  LuaPlus::LuaObject vectorObject = SCR_ToLua<moho::math::Vector2<float>>(state, vector2);
  vectorObject.PushStack(state);
  return 1;
}

/**
 * Publishes the global Lua binder definition for `Vector2`.
 */
moho::CScrLuaInitForm* moho::func_Vector2_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_CoreLuaInitSet(), "Vector2", &moho::cfunc_Vector2, nullptr, "<global>", kVector2HelpText
  );
  return &binder;
}

/**
 * Startup thunk that forwards registration to `func_Vector2_LuaFuncDef`.
 */
moho::CScrLuaInitForm* moho::register_Vector2_LuaFuncDef()
{
  return func_Vector2_LuaFuncDef();
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_PointVectorL`.
 */
int moho::cfunc_PointVector(
  lua_State* const luaContext
)
{
  return cfunc_PointVectorL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Implements global `PointVector(px, py, pz, vx, vy, vz)` and returns one
 * `SPointVector` Lua object.
 */
int moho::cfunc_PointVectorL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 6, kPointVectorHelpText);

  moho::SPointVector pointVector{};
  for (int index = 1; index <= 6; ++index) {
    LuaPlus::LuaStackObject arg(state, index);
    if (lua_type(state->m_state, index) != LUA_TNUMBER) {
      LuaPlus::LuaStackObject::TypeError(&arg, "number");
    }
  }

  pointVector.point.x = static_cast<float>(lua_tonumber(state->m_state, 1));
  pointVector.point.y = static_cast<float>(lua_tonumber(state->m_state, 2));
  pointVector.point.z = static_cast<float>(lua_tonumber(state->m_state, 3));
  pointVector.vector.x = static_cast<float>(lua_tonumber(state->m_state, 4));
  pointVector.vector.y = static_cast<float>(lua_tonumber(state->m_state, 5));
  pointVector.vector.z = static_cast<float>(lua_tonumber(state->m_state, 6));

  LuaPlus::LuaObject pointVectorObject = SCR_ToLua<moho::SPointVector>(state, pointVector);
  pointVectorObject.PushStack(state);
  return 1;
}

/**
 * Publishes the global Lua binder definition for `PointVector`.
 */
moho::CScrLuaInitForm* moho::func_PointVector_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_CoreLuaInitSet(), "PointVector", &moho::cfunc_PointVector, nullptr, "<global>", kPointVectorHelpText
  );
  return &binder;
}

/**
 * Startup thunk that forwards registration to `func_PointVector_LuaFuncDef`.
 */
moho::CScrLuaInitForm* moho::register_PointVector_LuaFuncDef()
{
  return func_PointVector_LuaFuncDef();
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_RectL`.
 */
int moho::cfunc_Rect(
  lua_State* const luaContext
)
{
  return cfunc_RectL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Implements global `Rect(x0, y0, x1, y1)` and returns a Rect2f Lua table.
 */
int moho::cfunc_RectL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 4, kRectHelpText);

  LuaPlus::LuaStackObject x0Arg(state, 1);
  if (lua_type(state->m_state, 1) != LUA_TNUMBER) {
    LuaPlus::LuaStackObject::TypeError(&x0Arg, "number");
  }

  LuaPlus::LuaStackObject y0Arg(state, 2);
  if (lua_type(state->m_state, 2) != LUA_TNUMBER) {
    LuaPlus::LuaStackObject::TypeError(&y0Arg, "number");
  }

  LuaPlus::LuaStackObject x1Arg(state, 3);
  if (lua_type(state->m_state, 3) != LUA_TNUMBER) {
    LuaPlus::LuaStackObject::TypeError(&x1Arg, "number");
  }

  LuaPlus::LuaStackObject y1Arg(state, 4);
  if (lua_type(state->m_state, 4) != LUA_TNUMBER) {
    LuaPlus::LuaStackObject::TypeError(&y1Arg, "number");
  }

  scfa::Rect2<float> rect{
    static_cast<float>(lua_tonumber(state->m_state, 1)),
    static_cast<float>(lua_tonumber(state->m_state, 2)),
    static_cast<float>(lua_tonumber(state->m_state, 3)),
    static_cast<float>(lua_tonumber(state->m_state, 4)),
  };

  LuaPlus::LuaObject rectObject = SCR_ToLua(state, rect);
  rectObject.PushStack(state);
  return 1;
}

/**
 * Publishes the global Lua binder definition for `Rect`.
 */
moho::CScrLuaInitForm* moho::func_Rect_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_CoreLuaInitSet(), "Rect", &moho::cfunc_Rect, nullptr, "<global>", kRectHelpText
  );
  return &binder;
}

/**
 * Startup thunk that forwards registration to `func_Rect_LuaFuncDef`.
 */
moho::CScrLuaInitForm* moho::register_Rect_LuaFuncDef()
{
  return func_Rect_LuaFuncDef();
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_VDist3L`.
 */
int moho::cfunc_VDist3(
  lua_State* const luaContext
)
{
  return cfunc_VDist3L(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Returns the Euclidean 3D distance between two Lua vectors. The replacement raises `luaL_error("%s\n  expected %d
 * args, but got %d", "VDist3", 2, n)` on a wrong argument count.
 */
int moho::cfunc_VDist3L(
  LuaPlus::LuaState* const state
)
{
  lua_State* const luaState = state->m_state;
  const int argumentCount = lua_gettop(luaState);
  if (argumentCount != 2) {
    luaL_error(luaState, "%s\n  requires %d args, but got %d", "VDist3", 2, argumentCount);
    return 0;
  }

  const moho::math::Vector3f left = ReadLuaVector3OrZero(luaState, 1);
  const moho::math::Vector3f right = ReadLuaVector3OrZero(luaState, 2);

  const float dx = left.x - right.x;
  const float dy = left.y - right.y;
  const float dz = left.z - right.z;
  lua_pushnumber(luaState, std::sqrt((dx * dx) + (dy * dy) + (dz * dz)));
  return 1;
}

/**
 * Publishes the global Lua binder definition for `VDist3`.
 */
moho::CScrLuaInitForm* moho::func_VDist3_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_CoreLuaInitSet(), "VDist3", &moho::cfunc_VDist3, nullptr, "<global>", kVDist3HelpText
  );
  return &binder;
}

/**
 * Startup thunk that forwards registration to `func_VDist3_LuaFuncDef`.
 */
moho::CScrLuaInitForm* moho::register_VDist3_LuaFuncDef()
{
  return func_VDist3_LuaFuncDef();
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_VDist3SqL`.
 */
int moho::cfunc_VDist3Sq(
  lua_State* const luaContext
)
{
  return cfunc_VDist3SqL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Validates two `Vector3f` Lua arguments and returns squared 3D distance.
 */
int moho::cfunc_VDist3SqL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 2, kVDist3SqHelpText);

  LuaPlus::LuaStackObject rightArg(state, 2);
  LuaPlus::LuaObject rightObject(rightArg);
  moho::math::Vector3f right{};
  SCR_FromLuaCopy<moho::math::Vector3<float>>(&rightObject, &right);

  LuaPlus::LuaStackObject leftArg(state, 1);
  LuaPlus::LuaObject leftObject(leftArg);
  moho::math::Vector3f left{};
  SCR_FromLuaCopy<moho::math::Vector3<float>>(&leftObject, &left);

  const float dx = left.x - right.x;
  const float dy = left.y - right.y;
  const float dz = left.z - right.z;
  lua_pushnumber(state->m_state, (dx * dx) + (dy * dy) + (dz * dz));
  (void)lua_gettop(state->m_state);
  return 1;
}

/**
 * Publishes the global Lua binder definition for `VDist3Sq`.
 */
moho::CScrLuaInitForm* moho::func_VDist3Sq_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_CoreLuaInitSet(), "VDist3Sq", &moho::cfunc_VDist3Sq, nullptr, "<global>", kVDist3SqHelpText
  );
  return &binder;
}

/**
 * Startup thunk that forwards registration to `func_VDist3Sq_LuaFuncDef`.
 */
moho::CScrLuaInitForm* moho::register_VDist3Sq_LuaFuncDef()
{
  return func_VDist3Sq_LuaFuncDef();
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_VDist2L`.
 */
int moho::cfunc_VDist2(
  lua_State* const luaContext
)
{
  return cfunc_VDist2L(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Validates `(x1, y1, x2, y2)` number arguments and returns Euclidean
 * 2D distance.
 */
int moho::cfunc_VDist2L(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 4, kVDist2HelpText);

  LuaPlus::LuaStackObject y1Arg(state, 2);
  if (lua_type(state->m_state, 2) != LUA_TNUMBER) {
    LuaPlus::LuaStackObject::TypeError(&y1Arg, "number");
  }
  const float y1 = static_cast<float>(lua_tonumber(state->m_state, 2));

  LuaPlus::LuaStackObject x1Arg(state, 1);
  if (lua_type(state->m_state, 1) != LUA_TNUMBER) {
    LuaPlus::LuaStackObject::TypeError(&x1Arg, "number");
  }
  const float x1 = static_cast<float>(lua_tonumber(state->m_state, 1));

  LuaPlus::LuaStackObject y2Arg(state, 4);
  if (lua_type(state->m_state, 4) != LUA_TNUMBER) {
    LuaPlus::LuaStackObject::TypeError(&y2Arg, "number");
  }
  const float y2 = static_cast<float>(lua_tonumber(state->m_state, 4));

  LuaPlus::LuaStackObject x2Arg(state, 3);
  if (lua_type(state->m_state, 3) != LUA_TNUMBER) {
    LuaPlus::LuaStackObject::TypeError(&x2Arg, "number");
  }
  const float x2 = static_cast<float>(lua_tonumber(state->m_state, 3));

  const float dy = y1 - y2;
  const float dx = x1 - x2;
  const float distance = std::sqrt((dy * dy) + (dx * dx));
  lua_pushnumber(state->m_state, distance);
  (void)lua_gettop(state->m_state);
  return 1;
}

/**
 * Publishes the global Lua binder definition for `VDist2`.
 */
moho::CScrLuaInitForm* moho::func_VDist2_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_CoreLuaInitSet(), "VDist2", &moho::cfunc_VDist2, nullptr, "<global>", kVDist2HelpText
  );
  return &binder;
}

/**
 * Startup thunk that forwards registration to `func_VDist2_LuaFuncDef`.
 */
moho::CScrLuaInitForm* moho::register_VDist2_LuaFuncDef()
{
  return func_VDist2_LuaFuncDef();
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_VDist2SqL`.
 */
int moho::cfunc_VDist2Sq(
  lua_State* const luaContext
)
{
  return cfunc_VDist2SqL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Validates `(x1, y1, x2, y2)` number arguments and returns squared 2D
 * distance.
 */
int moho::cfunc_VDist2SqL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 4, kVDist2SqHelpText);

  LuaPlus::LuaStackObject y1Arg(state, 2);
  if (lua_type(state->m_state, 2) != LUA_TNUMBER) {
    LuaPlus::LuaStackObject::TypeError(&y1Arg, "number");
  }
  const float y1 = static_cast<float>(lua_tonumber(state->m_state, 2));

  LuaPlus::LuaStackObject x1Arg(state, 1);
  if (lua_type(state->m_state, 1) != LUA_TNUMBER) {
    LuaPlus::LuaStackObject::TypeError(&x1Arg, "number");
  }
  const float x1 = static_cast<float>(lua_tonumber(state->m_state, 1));

  LuaPlus::LuaStackObject y2Arg(state, 4);
  if (lua_type(state->m_state, 4) != LUA_TNUMBER) {
    LuaPlus::LuaStackObject::TypeError(&y2Arg, "number");
  }
  const float y2 = static_cast<float>(lua_tonumber(state->m_state, 4));

  LuaPlus::LuaStackObject x2Arg(state, 3);
  if (lua_type(state->m_state, 3) != LUA_TNUMBER) {
    LuaPlus::LuaStackObject::TypeError(&x2Arg, "number");
  }
  const float x2 = static_cast<float>(lua_tonumber(state->m_state, 3));

  const float dy = y1 - y2;
  const float dx = x1 - x2;
  lua_pushnumber(state->m_state, (dy * dy) + (dx * dx));
  (void)lua_gettop(state->m_state);
  return 1;
}

/**
 * Publishes the global Lua binder definition for `VDist2Sq`.
 */
moho::CScrLuaInitForm* moho::func_VDist2Sq_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_CoreLuaInitSet(), "VDist2Sq", &moho::cfunc_VDist2Sq, nullptr, "<global>", kVDist2SqHelpText
  );
  return &binder;
}

/**
 * Startup thunk that forwards registration to `func_VDist2Sq_LuaFuncDef`.
 */
moho::CScrLuaInitForm* moho::register_VDist2Sq_LuaFuncDef()
{
  return func_VDist2Sq_LuaFuncDef();
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_VDotL`.
 */
int moho::cfunc_VDot(
  lua_State* const luaContext
)
{
  return cfunc_VDotL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Validates two `Vector3f` Lua arguments and returns their dot product.
 */
int moho::cfunc_VDotL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 2, kVDotHelpText);

  LuaPlus::LuaStackObject rightArg(state, 2);
  LuaPlus::LuaObject rightObject(rightArg);
  moho::math::Vector3f right{};
  SCR_FromLuaCopy<moho::math::Vector3<float>>(&rightObject, &right);

  LuaPlus::LuaStackObject leftArg(state, 1);
  LuaPlus::LuaObject leftObject(leftArg);
  moho::math::Vector3f left{};
  SCR_FromLuaCopy<moho::math::Vector3<float>>(&leftObject, &left);

  // Summing x first rounds differently.
  const float dot = ((left.z * right.z) + (left.y * right.y)) + (left.x * right.x);
  lua_pushnumber(state->m_state, dot);
  (void)lua_gettop(state->m_state);
  return 1;
}

/**
 * Publishes the global Lua binder definition for `VDot`.
 */
moho::CScrLuaInitForm* moho::func_VDot_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_CoreLuaInitSet(), "VDot", &moho::cfunc_VDot, nullptr, "<global>", kVDotHelpText
  );
  return &binder;
}

/**
 * Startup thunk that forwards registration to `func_VDot_LuaFuncDef`.
 */
moho::CScrLuaInitForm* moho::register_VDot_LuaFuncDef()
{
  return func_VDot_LuaFuncDef();
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_VDiffL`.
 */
int moho::cfunc_VDiff(
  lua_State* const luaContext
)
{
  return cfunc_VDiffL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Validates two `Vector3f` Lua arguments and returns their difference.
 */
int moho::cfunc_VDiffL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 2, kVDiffHelpText);

  LuaPlus::LuaStackObject rightArg(state, 2);
  LuaPlus::LuaObject rightObject(rightArg);
  moho::math::Vector3f right{};
  SCR_FromLuaCopy<moho::math::Vector3<float>>(&rightObject, &right);

  LuaPlus::LuaStackObject leftArg(state, 1);
  LuaPlus::LuaObject leftObject(leftArg);
  moho::math::Vector3f left{};
  SCR_FromLuaCopy<moho::math::Vector3<float>>(&leftObject, &left);

  const moho::math::Vector3f result{left.x - right.x, left.y - right.y, left.z - right.z};
  LuaPlus::LuaObject luaResult = SCR_ToLua<moho::math::Vector3<float>>(state, result);
  luaResult.PushStack(state);
  return 1;
}

/**
 * Publishes the global Lua binder definition for `VDiff`.
 */
moho::CScrLuaInitForm* moho::func_VDiff_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_CoreLuaInitSet(), "VDiff", &moho::cfunc_VDiff, nullptr, "<global>", kVDiffHelpText
  );
  return &binder;
}

/**
 * Startup thunk that forwards registration to `func_VDiff_LuaFuncDef`.
 */
moho::CScrLuaInitForm* moho::register_VDiff_LuaFuncDef()
{
  return func_VDiff_LuaFuncDef();
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_VAddL`.
 */
int moho::cfunc_VAdd(
  lua_State* const luaContext
)
{
  return cfunc_VAddL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Validates two `Vector3f` Lua arguments and returns their sum.
 */
int moho::cfunc_VAddL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 2, kVAddHelpText);

  LuaPlus::LuaStackObject rightArg(state, 2);
  LuaPlus::LuaObject rightObject(rightArg);
  moho::math::Vector3f right{};
  SCR_FromLuaCopy<moho::math::Vector3<float>>(&rightObject, &right);

  LuaPlus::LuaStackObject leftArg(state, 1);
  LuaPlus::LuaObject leftObject(leftArg);
  moho::math::Vector3f left{};
  SCR_FromLuaCopy<moho::math::Vector3<float>>(&leftObject, &left);

  const moho::math::Vector3f result{left.x + right.x, left.y + right.y, left.z + right.z};
  LuaPlus::LuaObject luaResult = SCR_ToLua<moho::math::Vector3<float>>(state, result);
  luaResult.PushStack(state);
  return 1;
}

/**
 * Publishes the global Lua binder definition for `VAdd`.
 */
moho::CScrLuaInitForm* moho::func_VAdd_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_CoreLuaInitSet(), "VAdd", &moho::cfunc_VAdd, nullptr, "<global>", kVAddHelpText
  );
  return &binder;
}

/**
 * Startup thunk that forwards registration to `func_VAdd_LuaFuncDef`.
 */
moho::CScrLuaInitForm* moho::register_VAdd_LuaFuncDef()
{
  return func_VAdd_LuaFuncDef();
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_VMultL`.
 */
int moho::cfunc_VMult(
  lua_State* const luaContext
)
{
  return cfunc_VMultL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Multiplies one `Vector3f` by one scalar and returns the resulting vector.
 */
int moho::cfunc_VMultL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 2, kVMultHelpText);

  LuaPlus::LuaStackObject vectorArg(state, 1);
  LuaPlus::LuaObject vectorObject(vectorArg);
  moho::math::Vector3f vector{};
  SCR_FromLuaCopy<moho::math::Vector3<float>>(&vectorObject, &vector);

  LuaPlus::LuaStackObject scalarArg(state, 2);
  if (lua_type(state->m_state, 2) != LUA_TNUMBER) {
    LuaPlus::LuaStackObject::TypeError(&scalarArg, "number");
  }

  const float scalar = static_cast<float>(lua_tonumber(state->m_state, 2));
  const moho::math::Vector3f result{vector.x * scalar, vector.y * scalar, vector.z * scalar};
  LuaPlus::LuaObject luaResult = SCR_ToLua<moho::math::Vector3<float>>(state, result);
  luaResult.PushStack(state);
  return 1;
}

/**
 * Publishes the global Lua binder definition for `VMult`.
 */
moho::CScrLuaInitForm* moho::func_VMult_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_CoreLuaInitSet(), "VMult", &moho::cfunc_VMult, nullptr, "<global>", kVMultHelpText
  );
  return &binder;
}

/**
 * Startup thunk that forwards registration to `func_VMult_LuaFuncDef`.
 */
moho::CScrLuaInitForm* moho::register_VMult_LuaFuncDef()
{
  return func_VMult_LuaFuncDef();
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_VPerpDotL`.
 */
int moho::cfunc_VPerpDot(
  lua_State* const luaContext
)
{
  return cfunc_VPerpDotL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Computes the 2D perpendicular-dot lane from two vectors:
 * `x1 * z2 - x2 * z1`.
 */
int moho::cfunc_VPerpDotL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 2, kVPerpDotHelpText);

  LuaPlus::LuaStackObject secondVectorArg(state, 2);
  LuaPlus::LuaObject secondVectorObject(secondVectorArg);
  moho::math::Vector3f secondVector{};
  SCR_FromLuaCopy<moho::math::Vector3<float>>(&secondVectorObject, &secondVector);

  LuaPlus::LuaStackObject firstVectorArg(state, 1);
  LuaPlus::LuaObject firstVectorObject(firstVectorArg);
  moho::math::Vector3f firstVector{};
  SCR_FromLuaCopy<moho::math::Vector3<float>>(&firstVectorObject, &firstVector);

  const float perpDot = (firstVector.x * secondVector.z) - (secondVector.x * firstVector.z);
  lua_pushnumber(state->m_state, perpDot);
  (void)lua_gettop(state->m_state);
  return 1;
}

/**
 * Publishes the global Lua binder definition for `VPerpDot`.
 */
moho::CScrLuaInitForm* moho::func_VPerpDot_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_CoreLuaInitSet(), "VPerpDot", &moho::cfunc_VPerpDot, nullptr, "<global>", kVPerpDotHelpText
  );
  return &binder;
}

/**
 * Startup thunk that forwards registration to `func_VPerpDot_LuaFuncDef`.
 */
moho::CScrLuaInitForm* moho::register_VPerpDot_LuaFuncDef()
{
  return func_VPerpDot_LuaFuncDef();
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_MATH_IRoundL`.
 */
int moho::cfunc_MATH_IRound(
  lua_State* const luaContext
)
{
  return cfunc_MATH_IRoundL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Converts one numeric Lua argument to an integer lane and returns it as a
 * Lua number.
 */
int moho::cfunc_MATH_IRoundL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 1, kMathIRoundHelpText);

  LuaPlus::LuaStackObject numberArg(state, 1);
  if (lua_type(state->m_state, 1) != LUA_TNUMBER) {
    LuaPlus::LuaStackObject::TypeError(&numberArg, "number");
  }

  // Blueprint Lua sizes engineer build overlays from this (MATH_IRound(0.9) must
  // be 1).
  const float value = static_cast<float>(lua_tonumber(state->m_state, 1));
  lua_pushnumber(state->m_state, static_cast<float>(fa::RoundToInt(value)));
  (void)lua_gettop(state->m_state);
  return 1;
}

/**
 * Publishes the global Lua binder definition for `MATH_IRound`.
 */
moho::CScrLuaInitForm* moho::func_MATH_IRound_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_CoreLuaInitSet(), "MATH_IRound", &moho::cfunc_MATH_IRound, nullptr, "<global>", kMathIRoundHelpText
  );
  return &binder;
}

/**
 * Startup thunk that forwards registration to `func_MATH_IRound_LuaFuncDef`.
 */
moho::CScrLuaInitForm* moho::register_MATH_IRound_LuaFuncDef()
{
  return func_MATH_IRound_LuaFuncDef();
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_MATH_lerpL`.
 */
int moho::cfunc_MATH_lerp(
  lua_State* const luaContext
)
{
  return cfunc_MATH_lerpL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Implements `MATH_Lerp` Lua overloads:
 * `(s, a, b)` and `(s, sMin, sMax, a, b)`.
 */
int moho::cfunc_MATH_lerpL(
  LuaPlus::LuaState* const state
)
{
  const int argumentCount = lua_gettop(state->m_state);
  if (argumentCount < 3 || argumentCount > 5) {
    LuaPlus::LuaState::Error(
      state, "%s\n  accepts %d to %d arguments, but received %d", kMathLerpHelpText, 3, 5, argumentCount
    );
  }

  const int resolvedArgumentCount = lua_gettop(state->m_state);
  if (resolvedArgumentCount == 3) {
    LuaPlus::LuaStackObject upperBoundArg(state, 3);
    if (lua_type(state->m_state, 3) != LUA_TNUMBER) {
      LuaPlus::LuaStackObject::TypeError(&upperBoundArg, "number");
    }
    const float upperBound = static_cast<float>(lua_tonumber(state->m_state, 3));

    LuaPlus::LuaStackObject lowerBoundArg(state, 2);
    if (lua_type(state->m_state, 2) != LUA_TNUMBER) {
      LuaPlus::LuaStackObject::TypeError(&lowerBoundArg, "number");
    }
    const float lowerBound = static_cast<float>(lua_tonumber(state->m_state, 2));

    LuaPlus::LuaStackObject interpolationArg(state, 1);
    if (lua_type(state->m_state, 1) != LUA_TNUMBER) {
      LuaPlus::LuaStackObject::TypeError(&interpolationArg, "number");
    }
    const float interpolation = static_cast<float>(lua_tonumber(state->m_state, 1));

    const float result = lowerBound + (upperBound - lowerBound) * interpolation;
    lua_pushnumber(state->m_state, result);
    (void)lua_gettop(state->m_state);
    return 1;
  }

  if (resolvedArgumentCount == 5) {
    LuaPlus::LuaStackObject upperBoundArg(state, 5);
    const float upperBound = static_cast<float>(upperBoundArg.ToNumber());

    LuaPlus::LuaStackObject lowerBoundArg(state, 4);
    const float lowerBound = static_cast<float>(lowerBoundArg.ToNumber());

    LuaPlus::LuaStackObject maximumInterpolationArg(state, 3);
    LuaPlus::LuaStackObject minimumInterpolationArg(state, 2);
    LuaPlus::LuaStackObject interpolationArg(state, 1);

    const float interpolation = static_cast<float>(interpolationArg.ToNumber());
    const float minimumInterpolation = static_cast<float>(minimumInterpolationArg.ToNumber());
    const float normalizedNumerator = interpolation - minimumInterpolation;
    const float normalizedDenominator = static_cast<float>(maximumInterpolationArg.ToNumber()) - minimumInterpolation;

    const float result = lowerBound + (upperBound - lowerBound) * (normalizedNumerator / normalizedDenominator);
    lua_pushnumber(state->m_state, result);
    (void)lua_gettop(state->m_state);
    return 1;
  }

  lua_pushnil(state->m_state);
  (void)lua_gettop(state->m_state);
  return 1;
}

/**
 * Publishes the global Lua binder definition for `MATH_Lerp`.
 */
moho::CScrLuaInitForm* moho::func_MATH_Lerp_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_CoreLuaInitSet(), "MATH_Lerp", &moho::cfunc_MATH_lerp, nullptr, "<global>", kMathLerpHelpText
  );
  return &binder;
}

/**
 * Startup thunk that forwards registration to `func_MATH_Lerp_LuaFuncDef`.
 */
moho::CScrLuaInitForm* moho::register_MATH_Lerp_LuaFuncDef()
{
  return func_MATH_Lerp_LuaFuncDef();
}

namespace
{
  /**
   * Drives this file's Lua binder registrations.
   *
   * Nothing in this tree reproduces that array, so a thunk that no source line
   * names is simply never run - the binder is never constructed, the form never
   * joins its init-form set, and the global it publishes is missing at runtime
   * with no diagnostic beyond FAF's own "access to nonexistent global
   * variable".
   *
   * This object is that call, and it is also the source-level invocation
   * that keeps the thunks out of the linker's dead-strip.
   */
  struct SCRMathLuaBinderBootstrap
  {
    SCRMathLuaBinderBootstrap()
    {
      (void)::moho::register_OrientFromDir_LuaFuncDef();
      (void)::moho::register_EulerToQuaternion_LuaFuncDef();
      (void)::moho::register_MinLerp_LuaFuncDef();
      (void)::moho::register_MinSlerp_LuaFuncDef();
      (void)::moho::register_Vector_LuaFuncDef();
      (void)::moho::register_Vector2_LuaFuncDef();
      (void)::moho::register_PointVector_LuaFuncDef();
      (void)::moho::register_Rect_LuaFuncDef();
      (void)::moho::register_VDist3_LuaFuncDef();
      (void)::moho::register_VDist3Sq_LuaFuncDef();
      (void)::moho::register_VDist2_LuaFuncDef();
      (void)::moho::register_VDist2Sq_LuaFuncDef();
      (void)::moho::register_VDot_LuaFuncDef();
      (void)::moho::register_VDiff_LuaFuncDef();
      (void)::moho::register_VAdd_LuaFuncDef();
      (void)::moho::register_VMult_LuaFuncDef();
      (void)::moho::register_VPerpDot_LuaFuncDef();
      (void)::moho::register_MATH_IRound_LuaFuncDef();
      (void)::moho::register_MATH_Lerp_LuaFuncDef();
    }
  };

  const SCRMathLuaBinderBootstrap gSCRMathLuaBinderBootstrap{};
} // namespace

// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/lua/CScrLuaInitForm.h"
#include "moho/math/AxisAlignedBounds.h"
#include "moho/render/camera/CameraImpl.h"
#include "legacy/math/X87Math.h"

#include <utility>
#include <Windows.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <cstdint>
#include <cstring>
#include <limits>
#include <new>
#include <span>
#include <stdexcept>
#include <typeinfo>

#include "scfa/core/containers/FastVector.h"
#include "scfa/core/reflection/Reflection.h"
#include "lua/LuaObject.h"
#include "moho/collision/CColPrimitiveBox3f.h"
#include "moho/entity/Entity.h"
#include "moho/entity/UserEntity.h"
#include "moho/lua/CScrLuaBinder.h"
#include "moho/lua/CScrLuaObjectFactory.h"
#include "moho/lua/SCR_FromLua.h"
#include "moho/lua/SCR_ToLua.h"
#include "moho/console/CConCommand.h"
#include "moho/misc/WeakPtr.h"
#include "moho/sim/COGrid.h"
#include "moho/ui/GriffCameraClear.h"
#include "moho/task/CTaskEvent.h"
#include "moho/math/MathReflection.h"
#include "moho/render/camera/SpringDamper.h"
#include "moho/math/Vector3f.h"
#include "scfa/core/time/Timer.h"
#include "moho/math/QuaternionMath.h"
#include "moho/math/Angle.h"
#include "moho/mesh/Mesh.h"
#include "moho/render/RCamManager.h"
#include "moho/render/camera/CameraTrackingListener.h"
#include "moho/script/CScriptObject.h"
#include "moho/unit/Broadcaster.h"
#include "moho/script/CScriptEvent.h"
#include "moho/sim/CWldSession.h"
#include "moho/sim/STIMap.h"
#include "moho/sim/UserArmy.h"

namespace moho
{
  int cfunc_GetCameraL(LuaPlus::LuaState* state);
  extern float cam_NearZoom;
  extern float cam_NearPitch;
  extern float cam_ZoomAmount;
  extern float cam_ZoomSpeedLarge;
  extern float cam_ZoomSpeedSmall;
  extern float cam_NearFOV;
  extern float cam_FarFOV;
  extern float cam_FarPitch;
  extern float cam_SpinSpeed;
  extern float cam_MinSpinPitch;
  extern float cam_ShakeMult;
  extern float cam_EntityBoxExpand;
  extern float ren_BorderSize;
  extern bool cam_Free;
  extern float cam_PanSpeed;
  int cfunc_CameraImplMoveToRegionL(LuaPlus::LuaState* state);
  int cfunc_CameraImplReset(lua_State* luaContext);
  int cfunc_CameraImplResetL(LuaPlus::LuaState* state);
  int cfunc_CameraImplTrackEntities(lua_State* luaContext);
  int cfunc_CameraImplTrackEntitiesL(LuaPlus::LuaState* state);
  int cfunc_CameraImplTargetEntities(lua_State* luaContext);
  int cfunc_CameraImplTargetEntitiesL(LuaPlus::LuaState* state);
  int cfunc_CameraImplNoseCam(lua_State* luaContext);
  int cfunc_CameraImplNoseCamL(LuaPlus::LuaState* state);
  int cfunc_CameraImplHoldRotation(lua_State* luaContext);
  int cfunc_CameraImplHoldRotationL(LuaPlus::LuaState* state);
  int cfunc_CameraImplRevertRotation(lua_State* luaContext);
  int cfunc_CameraImplRevertRotationL(LuaPlus::LuaState* state);
  int cfunc_CameraImplGetZoom(lua_State* luaContext);
  int cfunc_CameraImplGetZoomL(LuaPlus::LuaState* state);
  int cfunc_CameraImplGetFocusPosition(lua_State* luaContext);
  int cfunc_CameraImplGetFocusPositionL(LuaPlus::LuaState* state);
  int cfunc_CameraImplSaveSettings(lua_State* luaContext);
  int cfunc_CameraImplSaveSettingsL(LuaPlus::LuaState* state);
  int cfunc_CameraImplRestoreSettings(lua_State* luaContext);
  int cfunc_CameraImplRestoreSettingsL(LuaPlus::LuaState* state);
  int cfunc_CameraImplUseGameClock(lua_State* luaContext);
  int cfunc_CameraImplUseGameClockL(LuaPlus::LuaState* state);
  int cfunc_CameraImplUseSystemClock(lua_State* luaContext);
  int cfunc_CameraImplUseSystemClockL(LuaPlus::LuaState* state);
  int cfunc_CameraImplEnableEaseInOut(lua_State* luaContext);
  int cfunc_CameraImplEnableEaseInOutL(LuaPlus::LuaState* state);
  int cfunc_CameraImplDisableEaseInOut(lua_State* luaContext);
  int cfunc_CameraImplDisableEaseInOutL(LuaPlus::LuaState* state);
} // namespace moho

namespace
{
  constexpr const char* kLuaExpectedBetweenArgsWarning = "%s\n  accepts %d to %d arguments, but received %d";
  constexpr const char* kGetCameraName = "GetCamera";
  constexpr const char* kGetCameraHelpText = "GetCamera(name)";
  constexpr const char* kGlobalLuaClassName = "<global>";
  constexpr const char* kCameraImplLuaClassName = "CameraImpl";
  constexpr const char* kCameraImplResetName = "Reset";
  constexpr const char* kCameraImplResetHelpText = "Camera:Reset()";
  constexpr const char* kCameraImplSnapToName = "SnapTo";
  constexpr const char* kCameraImplSnapToHelpText = "Camera:SnapTo(position, orientationHPR, zoom)";
  constexpr const char* kCameraImplTrackEntitiesName = "TrackEntities";
  constexpr const char* kCameraImplTrackEntitiesHelpText = "Camera:TrackEntities(ents,zoom,seconds)";
  constexpr const char* kCameraImplTargetEntitiesName = "TargetEntities";
  constexpr const char* kCameraImplTargetEntitiesHelpText = "Camera:TargetEntities(ents,zoom,seconds)";
  constexpr const char* kCameraImplNoseCamName = "NoseCam";
  constexpr const char* kCameraImplNoseCamHelpText = "Camera:NoseCam(ent,pitchAdjust,zoom,seconds,transition)";
  constexpr const char* kCameraImplHoldRotationName = "HoldRotation";
  constexpr const char* kCameraImplHoldRotationHelpText = "Camera:HoldRotation()";
  constexpr const char* kCameraImplRevertRotationName = "RevertRotation";
  constexpr const char* kCameraImplRevertRotationHelpText = "Camera:RevertRotation()";
  constexpr const char* kCameraImplMoveToName = "MoveTo";
  constexpr const char* kCameraImplMoveToHelpText = "Camera:MoveTo(position, orientationHPR, zoom, seconds)";
  constexpr const char* kCameraImplMoveToPositionHelpText =
    "Camera:MoveToPosition(position, [seconds], [zoom], [heading], [pitch]) - moves there and keeps the zoom, heading "
    "and pitch that aren't given. Engine addition.";
  constexpr const char* kCameraImplMoveToRegionName = "MoveToRegion";
  constexpr const char* kCameraImplMoveToRegionHelpText = "Camera:MoveTo(region[,seconds])";
  constexpr const char* kCameraImplGetZoomName = "GetZoom";
  constexpr const char* kCameraImplGetZoomHelpText = "Camera:GetZoom()";
  constexpr const char* kCameraImplGetFocusPositionName = "GetFocusPosition";
  constexpr const char* kCameraImplGetFocusPositionHelpText = "Camera:GetFocusPosition()";
  constexpr const char* kCameraImplSaveSettingsName = "SaveSettings";
  constexpr const char* kCameraImplSaveSettingsHelpText = "Camera:SaveSettings()";
  constexpr const char* kCameraImplRestoreSettingsName = "RestoreSettings";
  constexpr const char* kCameraImplRestoreSettingsHelpText = "Camera:RestoreSettings(settings)";
  constexpr const char* kCameraImplGetMinZoomName = "GetMinZoom";
  constexpr const char* kCameraImplGetMinZoomHelpText = "Camera:GetMinZoom()";
  constexpr const char* kCameraImplGetTargetZoomName = "GetTargetZoom";
  constexpr const char* kCameraImplGetTargetZoomHelpText = "Camera:GetTargetZoom()";
  constexpr const char* kCameraImplGetMaxZoomName = "GetMaxZoom";
  constexpr const char* kCameraImplGetMaxZoomHelpText = "Camera:GetMaxZoom()";
  constexpr const char* kCameraImplSetZoomHelpText = "Camera:SetZoom(zoom,seconds)";
  constexpr const char* kCameraImplSetTargetZoomName = "SetTargetZoom";
  constexpr const char* kCameraImplSetTargetZoomHelpText = "Camera:SetTargetZoom(zoom)";
  constexpr const char* kCameraImplSetMaxZoomMultName = "SetMaxZoomMult";
  constexpr const char* kCameraImplSetMaxZoomMultHelpText =
    "Camera:SetMaxZoomMult() - set zoom scale to allow zooming past or before the point where map fills control";
  constexpr const char* kCameraImplUseGameClockName = "UseGameClock";
  constexpr const char* kCameraImplUseGameClockHelpText = "Camera:UseGameClock()";
  constexpr const char* kCameraImplUseSystemClockName = "UseSystemClock";
  constexpr const char* kCameraImplUseSystemClockHelpText = "Camera:UseSystemClock()";
  constexpr const char* kCameraImplEnableEaseInOutName = "EnableEaseInOut";
  constexpr const char* kCameraImplEnableEaseInOutHelpText = "Camera:EnableEaseInOut()";
  constexpr const char* kCameraImplDisableEaseInOutName = "DisableEaseInOut";
  constexpr const char* kCameraImplDisableEaseInOutHelpText = "Camera:DisableEaseInOut()";
  constexpr const char* kCameraImplSetAccModeName = "SetAccMode";
  constexpr const char* kCameraImplSetAccModeHelpText = "Camera:SetAccMode(accTypeName)";
  constexpr const char* kCameraImplSpinName = "Spin";
  constexpr const char* kCameraImplSpinHelpText = "Camera:Spin(headingRate[,zoomRate])";
  constexpr float kDegreesToRadians = 0.017453292f;
  [[maybe_unused]] constexpr float kHalfPi = 1.5707964f;
  constexpr float kTwoPi = 6.2831855f;
  constexpr float kCameraSpinPitchUpperBound = 1.5607964f;
  constexpr std::int32_t kCameraTargetTypeLocation = 0;
  constexpr std::int32_t kCameraTargetTypeBox = 1;
  constexpr std::int32_t kCameraTargetTypeEntity = 2;
  constexpr std::int32_t kCameraTargetTypeNoseCam = 3;
  constexpr std::int32_t kCameraTargetTypeHermite = 4;
  constexpr std::int32_t kCameraTimeSourceSystem = 0;
  constexpr std::int32_t kCameraTimeSourceGame = 1;
  constexpr std::int32_t kCameraAccTypeLinear = 0;
  constexpr std::int32_t kCameraAccTypeFastInSlowOut = 1;
  constexpr std::int32_t kCameraAccTypeSlowInOut = 2;
  constexpr const char* kCameraAccTypeLinearName = "Linear";
  constexpr const char* kCameraAccTypeFastInSlowOutName = "FastInSlowOut";
  constexpr const char* kCameraAccTypeSlowInOutName = "SlowInOut";

  using moho::CameraTimeSource;

  class GameTimeSource final : public CameraTimeSource
  {
  public:
    /**
     * Returns active world-session game time (`(tick + partialTick) * 0.1f`)
     * or zero when no world-session is active.
     */
    float Time() override;

    /**
     * `GameTimeSource` adds no data members of its own -- exactly what a
     * defaulted destructor produces for a derived class with no extra state.
     */
    ~GameTimeSource() override = default;
  };

  class SystemTimeSource final : public CameraTimeSource
  {
  public:
    /**
     * Returns elapsed wall-clock time in seconds from the global system timer.
     */
    float Time() override;

    /**
     * `SystemTimeSource` adds no data members of its own -- exactly what a
     * defaulted destructor produces for a derived class with no extra state.
     */
    ~SystemTimeSource() override = default;
  };

  /**
   * Returns active world-session game time (`(tick + partialTick) * 0.1f`)
   * or zero when no world-session is active.
   */
  float GameTimeSource::Time()
  {
    const moho::CWldSession* const activeSession = moho::WLD_GetActiveSession();
    if (activeSession == nullptr) {
      return 0.0f;
    }

    return (static_cast<float>(activeSession->mGameTick) + activeSession->mTimeSinceLastTick) * 0.1f;
  }

  /**
   * Returns elapsed wall-clock time in seconds from the global system timer.
   */
  float SystemTimeSource::Time()
  {
    return scfa::time::GetSystemTimer().ElapsedSeconds();
  }

  /**
   * Stops entity tracking notifications when needed and resets camera target
   * mode/timing lanes back to untargeted location mode.
   */
  [[nodiscard]] moho::UserEntity* FindSessionEntityById(
    moho::CWldSession* const session,
    const std::int32_t entityId
  )
  {
    return session != nullptr ? session->LookupEntityId(static_cast<moho::EntId>(entityId)) : nullptr;
  }

  void AppendLuaEntityIdArrayToSelectionSet(
    LuaPlus::LuaState* const state,
    const int tableArgIndex,
    moho::WeakSet<moho::UserEntity>& outSet
  )
  {
    lua_State* const rawState = state->m_state;
    const int count = static_cast<int>(lua_getn(rawState, tableArgIndex));
    if (count < 1) {
      return;
    }

    moho::CWldSession* const session = moho::WLD_GetActiveSession();
    for (int entryIndex = 1; entryIndex <= count; ++entryIndex) {
      lua_rawgeti(rawState, tableArgIndex, entryIndex);
      const int stackIndex = lua_gettop(rawState);
      const char* const entityIdText = lua_tostring(rawState, stackIndex);
      if (entityIdText == nullptr) {
        const LuaPlus::LuaStackObject valueArg(state, stackIndex);
        valueArg.TypeError("string");
      }

      const int entityId = entityIdText != nullptr ? std::atoi(entityIdText) : 0;
      if (moho::UserEntity* const entity = FindSessionEntityById(session, entityId); entity != nullptr) {
        (void)outSet.Add(entity);
      }
    }
  }

  [[nodiscard]] moho::UserEntity* ActiveCameraTargetEntity(
    const moho::CameraImpl& camera
  ) noexcept
  {
    using TargetList = fa::list<moho::WeakPtr<moho::UserEntity>>;
    const TargetList::const_iterator active = camera.mActiveTarget;
    if (active == TargetList::const_iterator{} || active == camera.mTargetEntities.end()) {
      return nullptr;
    }
    return active->GetObjectPtr();
  }

  [[nodiscard]] float HeadingFromEntityOrientation(
    const moho::math::Quaternionf& orientation
  ) noexcept
  {
    const float headingNumerator = ((orientation.z * orientation.x) + (orientation.y * orientation.w)) * 2.0f;
    const float headingDenominator = 1.0f - ((orientation.y * orientation.y + orientation.x * orientation.x) * 2.0f);
    return static_cast<float>(std::atan2(headingNumerator, headingDenominator));
  }

  [[nodiscard]] float PitchFromEntityOrientation(
    const moho::math::Quaternionf& orientation
  ) noexcept
  {
    float pitchCarrier = ((orientation.w * orientation.z) - (orientation.y * orientation.x)) * -2.0f;
    if (pitchCarrier >= 1.0f) {
      pitchCarrier = 1.0f;
    } else if (pitchCarrier < -1.0f) {
      pitchCarrier = -1.0f;
    }

    const float sqrtTerm = std::sqrt(1.0f - pitchCarrier);
    const float poly =
      pitchCarrier * ((pitchCarrier * ((pitchCarrier * -0.018729299f) + 0.074261002f)) - 0.21211439f) + 1.5707288f;
    return moho::kHalfPi - (sqrtTerm * poly);
  }

  /**
   * Builds one per-frame camera shake offset from center/range/time/magnitude
   * lanes and scales it by `cam_ShakeMult`.
   */
  moho::math::Vector3f* func_CameraImplUpdateShake(
    const moho::math::Vector3f* const cameraOffset,
    moho::math::Vector3f* const outShakeOffset,
    moho::SCamShakeState* const shakeParams
  )
  {
    if (shakeParams->mElapsed >= shakeParams->mDuration) {
      outShakeOffset->x = 0.0f;
      outShakeOffset->y = 0.0f;
      outShakeOffset->z = 0.0f;
      return outShakeOffset;
    }

    moho::math::Vector3f shakeDirection{};
    shakeDirection.x = shakeParams->mCenter.x - cameraOffset->x;
    shakeDirection.y = 0.0f;
    shakeDirection.z = shakeParams->mCenter.z - cameraOffset->z;

    const float centerDistance = moho::math::Vector3f::Normalize(&shakeDirection);
    if (centerDistance < 10.0f) {
      shakeDirection.x = static_cast<float>(moho::MathGlobalRandomRange(-1.0f, 1.0f));
      shakeDirection.y = 0.0f;
      shakeDirection.z = static_cast<float>(moho::MathGlobalRandomRange(-1.0f, 1.0f));
      (void)moho::math::Vector3f::Normalize(&shakeDirection);
    }

    float distanceFactor = centerDistance / shakeParams->mMaxRange;
    if (distanceFactor >= 1.0f) {
      distanceFactor = 1.0f;
    }

    const float magnitude = (1.0f - (shakeParams->mElapsed / shakeParams->mDuration)) *
      (((shakeParams->mMagnitudeAtMaxRange - shakeParams->mMagnitudeAtCenter) * distanceFactor) +
       shakeParams->mMagnitudeAtCenter);
    const float radialAmount =
      static_cast<float>(moho::MathGlobalRandomUnitScaled(magnitude)) * shakeParams->mScale * 0.5f;
    const float tangentialAmount = static_cast<float>(moho::MathGlobalRandomRange(-magnitude, magnitude)) * 0.25f;

    outShakeOffset->x =
      ((shakeDirection.x * radialAmount) + (shakeDirection.z * tangentialAmount)) * moho::cam_ShakeMult;
    outShakeOffset->y = ((shakeDirection.y * radialAmount) + (tangentialAmount * 0.0f)) * moho::cam_ShakeMult;
    outShakeOffset->z =
      ((shakeDirection.z * radialAmount) + ((0.0f - shakeDirection.x) * tangentialAmount)) * moho::cam_ShakeMult;
    return outShakeOffset;
  }

} // namespace

namespace moho
{
  CScrLuaMetatableFactory<CameraImpl> CScrLuaMetatableFactory<CameraImpl>::sInstance{};

  CScrLuaMetatableFactory<CameraImpl>& CScrLuaMetatableFactory<CameraImpl>::Instance()
  {
    return sInstance;
  }

  LuaPlus::LuaObject CScrLuaMetatableFactory<CameraImpl>::Create(
    LuaPlus::LuaState* const state
  )
  {
    return SCR_CreateSimpleMetatable(state);
  }

  /**
   * Returns cached `CameraImpl` metatable object from Lua object-factory
   * storage.
   */
  LuaPlus::LuaObject* func_CreateLuaCameraImpl(
    LuaPlus::LuaObject* const object,
    LuaPlus::LuaState* const state
  )
  {
    return SCR_WriteMetatable<CameraImpl>(object, state);
  }
} // namespace moho

/**
 * Removes this camera from `RCamManager` ownership; the `Broadcaster` base's destructor then unlinks the tracking ring.
 */
moho::RCamCamera::~RCamCamera()
{
  if (RCamManager* const manager = CAM_GetManager(); manager != nullptr) {
    manager->ForgetCamera(this);
  }
}

/**
 * Builds one runtime camera in place over the block that
 * `RCamManager::CreateCamera` allocates. Self-links the `RCamCamera`
 * broadcaster base, constructs the `CScriptEvent` sub-object, copies the
 * camera name into `mName`, binds the terrain `STIMap`,
 * constructs the embedded `GeomCamera3`, and zero-seeds every camera state lane
 * (mode flags, zoom/pivot lanes, timed-move / Hermite transition deltas, and
 * the camera-shake parameter block with its scale seeded to 1.0). Allocates the
 * intrusive target-entity list head sentinel, nulls both `ITimeSource` slots and
 * installs a fresh `SystemTimeSource` (index 0) and `GameTimeSource` (index 1),
 * primes the three inline frustum weak-vector lanes, seeds the max-zoom
 * multiplier (1.4) and vertical-zoom metric scale (1.0), publishes the camera's
 * Lua object through `CScriptObject::CreateLuaObject`, then applies the default
 * unit viewport and runs one `CameraReset` to snap the initial basis.
 *
 * Sole caller: `RCamManager::CreateCamera` (in src/moho/render/RCamManager.cpp),
 * which placement-constructs this object.
 */
scfa::RType* moho::CameraImpl::sType = nullptr;

scfa::RType* moho::CameraImpl::StaticGetClass()
{
  if (!sType) {
    sType = scfa::LookupRType(typeid(CameraImpl));
  }
  return sType;
}

scfa::RType* moho::CameraImpl::GetClass() const
{
  return StaticGetClass();
}

moho::CameraImpl::CameraImpl(
  const scfa::StrArg name,
  const STIMap& map,
  LuaPlus::LuaState* const state
)
  : RCamCamera()
  , CScriptEvent()
  // `std::string::string(name, strlen(name))` and the embedded solid-frustum camera's default constructor.
  , mName(name, std::strlen(name))
  , mCam()
{
  // `RCamCamera` (vtable + broadcaster ring) and
  // `CScriptEvent` are both real C++ bases and already fully
  // constructed by the initializer list above.

  // Bind terrain-map context.
  mTerrainMap = const_cast<moho::STIMap*>(&map);

  // Scalar state lanes seeded by the constructor.
  mVerticalZoomMetricScale = 1.0f;
  mIsOrtho = 0u;
  mIsRotated = 0u;
  mRevertRotation = 0u;
  mRevertHeadingVelocity = 0.0f;
  mRevertPitchVelocity = 0.0f;
  mTargetZoom = 0.0f;
  mZoom = 0.0f;
  mPivot.x = 0.0f;
  mPivot.y = 0.0f;

  // Default to the wall-clock (System) time source and null both slots before
  // installing them.
  mTimeSource = kCameraTimeSourceSystem;
  mTimeSources[0] = nullptr;
  mTimeSources[1] = nullptr;
  mLastFrameTime = 0.0f;

  // Timed-move / Hermite transition delta lanes (all zero at construction).
  mTimedMoveOffset = moho::math::Vector3f{0.0f, 0.0f, 0.0f};
  mTimedMoveZoom = 0.0f;
  mTimedMoveDuration = 0.0f;
  mTimedMoveTransitionParam = 0.0f;
  mTimedMoveStartTime = 0.0f;
  mTimedMovePitch = 0.0f;
  mTimedMoveHeading = 0.0f;
  mHermiteOffsetStartDelta = moho::math::Vector3f{0.0f, 0.0f, 0.0f};
  mHermiteOffsetEndDelta = moho::math::Vector3f{0.0f, 0.0f, 0.0f};
  mHermiteHeadingStartDelta = 0.0f;
  mHermiteHeadingEndDelta = 0.0f;
  mHermitePitchStartDelta = 0.0f;
  mHermitePitchEndDelta = 0.0f;
  mHermiteZoomStartDelta = 0.0f;
  mHermiteZoomEndDelta = 0.0f;

  // Camera-shake parameter block: zero every field, seed the shake scale to 1.0.
  mCamShakeParams.mCenter = moho::math::Vector3f{0.0f, 0.0f, 0.0f};
  mCamShakeParams.mMaxRange = 0.0f;
  mCamShakeParams.mMagnitudeAtCenter = 0.0f;
  mCamShakeParams.mMagnitudeAtMaxRange = 0.0f;
  mCamShakeParams.mDuration = 0.0f;
  mCamShakeParams.mElapsed = 0.0f;
  mCamShakeParams.mScale = 1.0f;

  mCanShake = 1u;
  mAccType = kCameraAccTypeLinear;
  mFrustumCacheTimer = 0.0f;
  mFrustumCacheZoomMark = 0.0f;

  // Max-zoom multiplier.
  mMaxZoomMult = 1.4f;

  // Install the two heap-owned time sources.
  mTimeSources[0] = new SystemTimeSource();
  mTimeSources[1] = new GameTimeSource();

  // Publish the camera's script-side Lua object. Publishing through a detached,
  // non-base `CScriptEvent` (as an earlier) reports the narrower dynamic type
  // instead, and every `SCR_FromLua_CameraImpl` upcast for that camera fails
  // with "Incorrect type of game object."
  {
    LuaPlus::LuaObject luaArg3{};
    LuaPlus::LuaObject luaArg2{};
    LuaPlus::LuaObject luaArg1{};
    LuaPlus::LuaObject luaMetatable{};
    func_CreateLuaCameraImpl(&luaMetatable, state);
    static_cast<moho::CScriptObject*>(this)->CreateLuaObject(luaMetatable, luaArg1, luaArg2, luaArg3);
  }

  // Default unit viewport (origin {0,0}, extent {1,1}) then snap the basis.
  const moho::math::Vector2f viewportOrigin{0.0f, 0.0f};
  const moho::math::Vector2f viewportSize{1.0f, 1.0f};
  CameraSetViewport(viewportOrigin, viewportSize);
  CameraReset();
}

/**
 * Reverses construction of one runtime camera. Detaches each of the three inline frustum/spotter weak-vector lanes from
 * their tracked entity owners and releases any heap-grown storage. `mTargetEntities` goes as a member (then the head).
 */
moho::CameraImpl::~CameraImpl()
{
  // Detach the three inline weak-vector lanes (entity-tracker lists) used by
  // CameraImpl: the per-frame army-units-in-frustum cache first, then
  // the two rotating spotter lanes.
  mArmyUnitsInFrustum.ResetStorageToInline();
  mFrustumLaneB.ResetStorageToInline();
  mFrustumLaneA.ResetStorageToInline();

  // Release both heap-owned `CameraTimeSource` slots via their virtual
  // scalar-deleting destructor (vtable slot 1). Only indices 0 and 1 are
  // populated (`SystemTimeSource` and `GameTimeSource`); index 2 is unused.
  for (auto*& source : std::span{mTimeSources, 2}) {
    delete source;
    source = nullptr;
  }

  // The embedded `GeomCamera3` (which releases solid-frustum heap storage) and
  // the `mName` `fa::string` are destroyed by the compiler after this body
  // returns, because both are members.

  // `CScriptEvent` and `RCamCamera` (forgetting this camera
  // from the global manager and rejoining the broadcaster sentinel -- see
  // `RCamCamera::~RCamCamera`) are both real bases now and tear down
  // automatically, in reverse construction order, once this body returns.
}

/**
 * Applies one camera acceleration mode token to runtime lane `mAccType`.
 */
void moho::CameraImpl::CameraSetAccType(
  const fa::string& accType
)
{
  if (_stricmp(accType.c_str(), kCameraAccTypeLinearName) == 0) {
    mAccType = kCameraAccTypeLinear;
    return;
  }

  if (_stricmp(accType.c_str(), kCameraAccTypeFastInSlowOutName) == 0) {
    mAccType = kCameraAccTypeFastInSlowOut;
    return;
  }

  if (_stricmp(accType.c_str(), kCameraAccTypeSlowInOutName) == 0) {
    mAccType = kCameraAccTypeSlowInOut;
  }
}

/**
 * Applies heading/pitch spin deltas from one 2D input vector using the current
 * zoom metric scale, then normalizes heading and clamps pitch.
 */
void moho::CameraImpl::CameraSpin(
  const moho::math::Vector2f& spinDelta
)
{
  // `mCam.viewport.r[3].z` is the viewport WIDTH in pixels ({X, Y, Width, Height}, the
  // same lanes `GeomCamera3::Unproject` reads). Spin is normalised per pixel of drag
  // so that a full-width sweep turns the same amount at any resolution. This divided
  // by `mVerticalZoomMetricScale` (the ~1.33 aspect ratio) instead, making
  // every mouse pixel rotate the camera roughly 770x too far.
  const float spinScale = (cam_SpinSpeed / mCam.viewport.r[3].z) * kDegreesToRadians;
  const float headingDelta = spinDelta.x * spinScale;
  const float pitchDelta = spinDelta.y * spinScale;

  mIsRotated = 1u;
  mRevertRotation = 0u;
  mRevertHeadingVelocity = 0.0f;
  mRevertPitchVelocity = 0.0f;

  CameraSetHeading(moho::NormalizeAngleSignedRadians(mHeading - headingDelta));

  float pitch = mFarPitch + pitchDelta;
  if (pitch > kCameraSpinPitchUpperBound) {
    pitch = kCameraSpinPitchUpperBound;
  }
  if (pitch < cam_MinSpinPitch) {
    pitch = cam_MinSpinPitch;
  }

  CameraSetPitch(pitch);
}

/**
 * Applies exponential zoom scaling from one input delta and clamps the
 * resulting near-zoom lane against min/max zoom bounds.
 */
void moho::CameraImpl::CameraZoom(
  const float zoomDelta
)
{
  mNearZoom = std::exp2((-cam_ZoomAmount) * zoomDelta) * mNearZoom;

  const float maxZoom = GetMaxZoom();
  float clampedZoom = mNearZoom;
  if (maxZoom <= clampedZoom) {
    clampedZoom = maxZoom;
  }
  if (cam_NearZoom > clampedZoom) {
    clampedZoom = cam_NearZoom;
  }

  mNearZoom = clampedZoom;
}

/**
 * Arms rotated mode, clears revert state, and stores current pitch lane.
 */
void moho::CameraImpl::CameraSetPitch(
  const float pitchRadians
)
{
  mIsRotated = 1u;
  mRevertRotation = 0u;
  mRevertHeadingVelocity = 0.0f;
  mRevertPitchVelocity = 0.0f;
  mFarPitch = pitchRadians;
}

/**
 * Arms rotated mode, clears revert state, and stores current heading lane.
 */
void moho::CameraImpl::CameraSetHeading(
  const float headingRadians
)
{
  mIsRotated = 1u;
  mRevertRotation = 0u;
  mRevertHeadingVelocity = 0.0f;
  mRevertPitchVelocity = 0.0f;
  mHeading = headingRadians;
}

/**
 * Arms camera rotation hold mode and clears any pending revert flag.
 */
void moho::CameraImpl::CameraHoldRotation()
{
  mIsRotated = 1u;
  mRevertRotation = 0u;
  mRevertHeadingVelocity = 0.0f;
  mRevertPitchVelocity = 0.0f;
}

/**
 * Schedules a rotation revert when the camera is currently in rotated mode.
 */
void moho::CameraImpl::CameraRevertRotation()
{
  if (mIsRotated == 0u) {
    return;
  }

  if (mRevertRotation == 0u) {
    mRevertHeadingVelocity = 0.0f;
    mRevertPitchVelocity = 0.0f;
  }
  mRevertRotation = 1u;
  if (mTargetType != kCameraTargetTypeEntity) {
    mTargetType = kCameraTargetTypeLocation;
  }
}

/**
 * Parks the screen-space point the next zoom or spin should pivot around. The
 * whole body is two float stores - which is exactly `CameraImpl::mPivot`.
 */
void moho::CameraImpl::CameraSetPivot(
  const moho::math::Vector2f& pivot
)
{
  mPivot.x = pivot.X();
  mPivot.y = pivot.Y();
}

/**
 * Resets runtime camera orientation/target lanes to map-centered defaults.
 */
void moho::CameraImpl::CameraReset()
{

  mFarFov = cam_FarFOV * kDegreesToRadians;
  mHeading = kPi;
  mIsRotated = 0u;
  mRevertRotation = 0u;
  mRevertHeadingVelocity = 0.0f;
  mRevertPitchVelocity = 0.0f;
  // The far pitch is stored into both the far-pitch and current-pitch
  // lanes, the nose-cam adjust is zeroed, and the
  // heading-zoom lane gets the same pi constant as the heading, so a Hermite
  // transition started right after a reset holds the
  // current heading and pitch instead of swinging to 0.
  mFarPitch = cam_FarPitch * kDegreesToRadians;
  mCurrentPitch = mFarPitch;
  mNoseCamPitchAdjust = 0.0f;
  mHeadingZoom = kPi;
  mEnableEaseInOut = 1u;

  mTargetLocation = {};
  if (const STIMap* const terrainMap = mTerrainMap; terrainMap != nullptr) {
    if (const CHeightField* const heightField = terrainMap->GetHeightField(); heightField != nullptr) {
      mTargetLocation.x = static_cast<float>(heightField->width - 1) * 0.5f;
      mTargetLocation.z = static_cast<float>(heightField->height - 1) * 0.5f;
      float targetElevation = heightField->GetElevation(mTargetLocation.x, mTargetLocation.z);
      if (terrainMap->IsWaterEnabled()) {
        const float waterElevation = terrainMap->GetWaterElevation();
        if (waterElevation > targetElevation) {
          targetElevation = waterElevation;
        }
      }
      mTargetLocation.y = targetElevation;
    }
  }

  mNearZoom = GetMaxZoom();
  mHeadingRate = 0.0f;
  mZoomRate = 0.0f;
  mTargetType = kCameraTargetTypeLocation;
  mTargetTime = 0u;
  mTargetTimeLeft = 0.0f;
  mOffset = mTargetLocation;
  mTargetZoom = mNearZoom;
}

/**
 * Promotes one follow target into the active camera target list when the
 * current entity-id gate still matches.
 */
void moho::CameraImpl::CameraFollow(
  const SCamFollowParams& followParams
)
{
  UserEntity* const currentTarget = GetTargetEntity();
  if (
    currentTarget == nullptr ||
    currentTarget->mParams.mEntityId != static_cast<std::uint32_t>(followParams.mCurrentEntityId)
  ) {
    return;
  }

  CWldSession* const session = WLD_GetActiveSession();
  if (session == nullptr) {
    return;
  }

  UserEntity* const nextTarget = FindSessionEntityById(session, followParams.mTargetEntityId);
  if (nextTarget == nullptr) {
    return;
  }

  // The new node goes in at the end and becomes the active target.
  mActiveTarget = mTargetEntities.insert(mTargetEntities.end(), WeakPtr<UserEntity>(nextTarget));

  mTargetTimeLeft = followParams.mTargetTimeLeft;
}

/**
 * Overrides `CScriptEvent::GetDerivedObjectRef` (which packs only the `CScriptEvent` sub-object) to pack
 * `{this, GetClass()}` for the complete `CameraImpl` object instead.
 */
scfa::RRef moho::CameraImpl::GetDerivedObjectRef()
{
  return scfa::MakeSelfRef(this);
}

/**
 * Returns the camera runtime name-string buffer.
 */
const char* moho::CameraImpl::CameraGetName() const
{
  return mName.c_str();
}

/**
 * Returns one read-only view of the embedded camera transform/projection state.
 */
const moho::GeomCamera3& moho::CameraImpl::CameraGetView() const
{
  return mCam;
}

/**
 * Stores viewport origin/extent lanes in camera state, rebuilds normalized row-2 viewport coefficients from row-1 using
 * inverse width, and updates camera zoom metric scale from viewport aspect ratio.
 */
void moho::CameraImpl::CameraSetViewport(
  const moho::math::Vector2f& viewportOrigin,
  const moho::math::Vector2f& viewportSize
)
{
  VMatrix4& viewport = mCam.viewport;

  viewport.r[3].x = viewportOrigin.x;
  viewport.r[3].y = viewportOrigin.y;
  viewport.r[3].z = viewportSize.x;
  viewport.r[3].w = viewportSize.y;

  const float inverseViewportWidth = 1.0f / viewport.r[3].z;
  viewport.r[2].x = viewport.r[1].x * inverseViewportWidth;
  viewport.r[2].y = viewport.r[1].y * inverseViewportWidth;
  viewport.r[2].z = viewport.r[1].z * inverseViewportWidth;
  viewport.r[2].w = viewport.r[1].w * inverseViewportWidth;

  mVerticalZoomMetricScale = viewportSize.x / viewportSize.y;
}

/**
 * Stores orthographic-camera mode flag lane.
 */
void moho::CameraImpl::CameraSetOrtho(
  const bool enabled
)
{
  mIsOrtho = static_cast<std::uint8_t>(enabled ? 1 : 0);
}

/**
 * Stores the active runtime time-source selector in the camera runtime view.
 */
void moho::CameraImpl::SetTimeSource(
  const ECamTimeSource timeSource
)
{
  mTimeSource = std::to_underlying(timeSource);
}

/**
 * Returns orthographic-camera mode flag lane.
 */
bool moho::CameraImpl::CameraIsOrtho()
{
  return mIsOrtho != 0;
}

/**
 * Returns current camera viewport origin and viewport size lanes.
 */
void moho::CameraImpl::CameraGetViewport(
  moho::math::Vector2f& viewportOrigin,
  moho::math::Vector2f& viewportSize
) const
{
  const VMatrix4& viewport = mCam.viewport;
  viewportOrigin.x = viewport.r[3].x;
  viewportOrigin.y = viewport.r[3].y;
  viewportSize.x = viewport.r[3].z;
  viewportSize.y = viewport.r[3].w;
}

/**
 * Returns current camera zoom lane.
 */
float moho::CameraImpl::CameraGetZoom() const
{
  return mZoom;
}

/**
 * Returns current camera heading lane in radians.
 */
float moho::CameraImpl::CameraGetHeading() const
{
  return mHeading;
}

/**
 * Returns current camera pitch lane in radians.
 */
float moho::CameraImpl::CameraGetPitch() const
{
  return mFarPitch;
}

/**
 * Returns whether rotated-camera mode is currently enabled.
 */
bool moho::CameraImpl::CameraIsRotated() const
{
  return mIsRotated != 0;
}

/**
 * Projects one world-space point through the embedded camera view and
 * returns screen-space coordinates.
 */
moho::math::Vector2f moho::CameraImpl::Project(
  const moho::math::Vector3f& worldPoint
) const
{
  return mCam.Project(worldPoint);
}

/**
 * Builds one world-space ray from a screen-space point using the embedded
 * camera view/projection/viewport lanes.
 */
moho::GeomLine3 moho::CameraImpl::Unproject(
  const moho::math::Vector2f& screenPoint
) const
{
  return mCam.Unproject(screenPoint);
}

/**
 * Unprojects one screen-space point and resolves the terrain/water surface
 * intersection point on the active map.
 */
moho::math::Vector3f moho::CameraImpl::CameraScreenToSurface(
  const moho::math::Vector2f& screenPoint
) const
{
  const GeomLine3 worldRay = Unproject(screenPoint);
  return mTerrainMap->SurfaceIntersection(worldRay, nullptr);
}

/**
 * Updates embedded camera LOD scale used by projection/unprojection lanes.
 */
void moho::CameraImpl::SetLODScale(
  const float scale
)
{
  mCam.SetLODScale(scale);
}

/**
 * Enables or disables camera-shake application for this camera runtime.
 */
void moho::CameraImpl::CanShake(
  const bool canShake
)
{
  mCanShake = canShake ? 1u : 0u;
}

/**
 * Arms camera shake params when shaking is enabled and either the previous
 * shake finished or incoming shake has stronger minimum magnitude.
 */
void moho::CameraImpl::CameraShake(
  const SCamShakeParams& shakeParams
)
{
  if (mCanShake == 0u) {
    return;
  }

  if (
    mCamShakeParams.mElapsed < mCamShakeParams.mDuration &&
    shakeParams.mMagnitudeAtCenter <= mCamShakeParams.mMagnitudeAtCenter
  ) {
    return;
  }

  mCamShakeParams.mCenter = shakeParams.mCenter;
  mCamShakeParams.mMaxRange = shakeParams.mMaxRange;
  mCamShakeParams.mMagnitudeAtCenter = shakeParams.mMagnitudeAtCenter;
  mCamShakeParams.mMagnitudeAtMaxRange = shakeParams.mMagnitudeAtMaxRange;
  mCamShakeParams.mDuration = shakeParams.mDuration;
  mCamShakeParams.mElapsed = 0.0f;
}

/**
 * Returns current live entity target when target mode is entity/nose-cam.
 */
moho::UserEntity* moho::CameraImpl::GetTargetEntity() const
{
  if (mTargetType != kCameraTargetTypeEntity && mTargetType != kCameraTargetTypeNoseCam) {
    return nullptr;
  }

  return ActiveCameraTargetEntity(*this);
}

/**
 * Returns current target-position lane by value.
 */
moho::math::Vector3f moho::CameraImpl::GetTargetPosition() const
{
  return mTargetLocation;
}

/**
 * One-line accessor returning the camera's unfiltered "every unit currently in frustum" lane (`mFrustumLaneB`).
 */
scfa::core::FastVectorInline<moho::WeakPtr<moho::UserEntity>>* moho::CameraImpl::GetAllUnitsInFrustum()
{
  return &mFrustumLaneB;
}

/**
 * Returns one cached weak-vector view of focus-army units currently in camera
 * frustum.
 */
scfa::core::FastVectorInline<moho::WeakPtr<moho::UserEntity>>* moho::CameraImpl::GetArmyUnitsInFrustum()
{
  return &mArmyUnitsInFrustum;
}

/**
 * Returns one read-only camera target/offset vector lane.
 */
const moho::math::Vector3f& moho::CameraImpl::CameraGetOffset() const
{
  return mOffset;
}

/**
 * Returns the active camera target-zoom scalar.
 */
float moho::CameraImpl::CameraGetTargetZoom() const
{
  return mTargetZoom;
}

/**
 * Computes max zoom from terrain dimensions, playable-rect policy, border size,
 * and camera zoom-multiplier runtime lanes.
 */
float moho::CameraImpl::GetMaxZoom() const
{
  const STIMap* const terrainMap = mTerrainMap;
  const CHeightField* const heightField = terrainMap != nullptr ? terrainMap->GetHeightField() : nullptr;

  int minX = 0;
  int minZ = 0;
  int maxX = (heightField != nullptr) ? (heightField->width - 1) : 0;
  int maxZ = (heightField != nullptr) ? (heightField->height - 1) : 0;

  bool useWholeMapBounds = false;
  if (const CWldSession* const session = WLD_GetActiveSession(); session != nullptr) {
    const int focusArmyIndex = session->FocusArmy;
    if (focusArmyIndex >= 0) {
      const std::size_t vectorIndex = static_cast<std::size_t>(focusArmyIndex);
      UserArmy* const focusArmy =
        (vectorIndex < session->userArmies.size()) ? session->userArmies[vectorIndex] : nullptr;
      useWholeMapBounds = (focusArmy != nullptr && focusArmy->mVarDat.mUseWholeMap != 0u);
    }
  }

  if (!useWholeMapBounds && terrainMap != nullptr) {
    minX = terrainMap->mPlayableRect.x0;
    minZ = terrainMap->mPlayableRect.z0;
    maxX = terrainMap->mPlayableRect.x1;
    maxZ = terrainMap->mPlayableRect.z1;
  }

  const float borderSize = moho::ren_BorderSize;
  const float maxZoomMult = mMaxZoomMult;
  const float horizontalExtent = (static_cast<float>(maxX - minX) + borderSize) * maxZoomMult;
  const float verticalExtent = (static_cast<float>(maxZ - minZ) + borderSize) * maxZoomMult * mVerticalZoomMetricScale;
  return std::max(verticalExtent, horizontalExtent);
}

/**
 * Projects one offset vector into the camera viewport LOD-metric row.
 */
float moho::CameraImpl::LODMetric(
  const moho::math::Vector3f& offset
) const
{
  const Vector4f& row = CameraGetView().viewport.r[1];
  return offset.x * row.x + offset.y * row.y + offset.z * row.z + row.w;
}

/**
 * Hands back the sound/all-entities frustum cache -- the lane `CacheCameraFrustumUnits` above fills
 * with every live entity inside the current camera view.
 */
scfa::core::FastVectorInline<moho::WeakPtr<moho::UserEntity>>& moho::CameraImpl::GetAllSoundEntitiesInFrustum()
{
  return mFrustumLaneA;
}

/**
 * Updates one runtime multiplier lane used by max-zoom gating.
 */
void moho::CameraImpl::SetMaxZoomMult(
  const float maxZoomMult
)
{
  mMaxZoomMult = maxZoomMult;
}

/**
 * Builds one target-centered AABB using half of current near-zoom for X/Z
 * extent while preserving the target Y lane in both min/max bounds.
 */
moho::math::AxisAlignedBox3f moho::CameraImpl::GetViewBox() const
{
  const float halfZoom = mNearZoom * 0.5f;

  moho::math::AxisAlignedBox3f viewBox{};
  viewBox.Min.x = mTargetLocation.x - halfZoom;
  viewBox.Min.y = mTargetLocation.y;
  viewBox.Min.z = mTargetLocation.z - halfZoom;
  viewBox.Max.x = mTargetLocation.x + halfZoom;
  viewBox.Max.y = mTargetLocation.y;
  viewBox.Max.z = mTargetLocation.z + halfZoom;
  return viewBox;
}

/**
 * Seeds timed-move state lanes for position/zoom/pitch/heading transition.
 */
void moho::CameraImpl::TimedMoveInit(
  const float seconds,
  const float transitionParam
)
{
  mTimedMoveOffset = {0.0f, 0.0f, 0.0f};
  mTimedMoveZoom = 0.0f;
  mTimedMoveStartTime = 0.0f;
  mTimedMovePitch = 0.0f;
  mTimedMoveHeading = 0.0f;
  mTimedMoveDuration = seconds;
  mTimedMoveTransitionParam = transitionParam;

  if (seconds > 0.0f) {
    CameraTimeSource* const timeSource = mTimeSources[mTimeSource];
    mTimedMoveStartTime = timeSource != nullptr ? timeSource->Time() : 0.0f;
    mTimedMoveOffset = mOffset;
    mTimedMoveZoom = mTargetZoom;
    mTimedMovePitch = mFarPitch;
    mTimedMoveHeading = moho::NormalizeAngleSignedRadians(mHeading);
    // Its complete-object offset changes with native pointer width.
    mTriggered = false;
  }
}

/**
 * The angle, moved by whole turns to within half a turn of the reference heading, however many turns that heading has
 * made.
 */
[[nodiscard]] static float NormalizeQuadrantRelative(
  const float angleRadians,
  const float referenceRadians
) noexcept
{
  return referenceRadians + moho::NormalizeAngleSignedRadians(angleRadians - referenceRadians);
}

/**
 * Derives Hermite delta lanes for target offset/heading/pitch/zoom when
 * ease-in/out mode is disabled.
 */
void moho::CameraImpl::SetupHermite()
{
  if (mEnableEaseInOut != 0u) {
    return;
  }

  mHermiteOffsetStartDelta.x = mTargetLocation.x - mTimedMoveOffset.x;
  mHermiteOffsetStartDelta.y = mTargetLocation.y - mTimedMoveOffset.y;
  mHermiteOffsetStartDelta.z = mTargetLocation.z - mTimedMoveOffset.z;
  mHermiteOffsetEndDelta = mHermiteOffsetStartDelta;

  const float headingDelta = mHeadingZoom - mTimedMoveHeading;
  mHermiteHeadingStartDelta = headingDelta;
  mHermiteHeadingEndDelta = headingDelta;

  const float pitchDelta = mCurrentPitch - mTimedMovePitch;
  mHermitePitchStartDelta = pitchDelta;
  mHermitePitchEndDelta = pitchDelta;

  const float zoomDelta = mNearZoom - mTimedMoveZoom;
  mHermiteZoomStartDelta = zoomDelta;
  mHermiteZoomEndDelta = zoomDelta;
}

namespace
{
  namespace camera_clear = moho::griff::camera_clear;

  /**
   * Added in our engine implementation (issue #480, docs/playing/TOUCH_CONTROLS.md "Past the map's edges"): how near
   * the world camera's focus may come to the map's edges at `zoom`.
   */
  [[nodiscard]] camera_clear::Spans ClearSpans(
    const moho::CameraImpl& camera,
    const float zoom,
    const float spanX,
    const float spanZ
  )
  {
    const camera_clear::Spans own{spanX, spanX, spanZ, spanZ};
    // Griff switched off in a game (another touch scheme): its margins stay measured but no longer apply.
    if (
      !camera_clear::gApplies.load() || camera_clear::gWorldCamera.None() ||
      std::strcmp(camera.mName.c_str(), "WorldCamera") != 0
    ) {
      return own;
    }
    const moho::GeomCamera3& view = camera.mCam;
    const float width = view.viewport.r[3].z;
    const float height = view.viewport.r[3].w;
    if (!(width > 0.0f && height > 0.0f)) {
      return own;
    }
    // The view's width at the focus as the frame drew it.
    const float drawnZoom = 2.0f * camera.mZoom * std::tan(camera.mFarFov * 0.5f);
    const auto through = [&view, width, height](const float partX, const float partY) {
      const moho::GeomLine3 ray = view.Unproject(
        moho::math::Vector2f(view.viewport.r[3].x + partX * width, view.viewport.r[3].y + partY * height)
      );
      return camera_clear::Ray{ray.pos.x, ray.pos.y, ray.pos.z, ray.dir.x, ray.dir.y, ray.dir.z};
    };
    return camera_clear::ClearSpans(
      camera_clear::gWorldCamera, zoom, drawnZoom, camera.mTargetLocation.y, camera.mOffset.y, spanX, spanZ, through
    );
  }
} // namespace

/**
 * Clamps target X/Z to map or playable-rect bounds using zoom-proportional extents. Added in our engine implementation
 * (issue #480): the world camera's, less where the game's panels would cover the map's edges (ClearSpans).
 */
void moho::CameraImpl::ClampTargetPos()
{
  STIMap* const stiMap = mTerrainMap;
  if (stiMap == nullptr) {
    return;
  }

  int minX = 0;
  int minZ = 0;
  int maxX = 0;
  int maxZ = 0;
  if (const CHeightField* const field = stiMap->mHeightField.get(); field != nullptr) {
    maxX = field->width - 1;
    maxZ = field->height - 1;
  }

  if (const CWldSession* const session = WLD_GetActiveSession(); session != nullptr) {
    const int focusArmyIndex = session->FocusArmy;
    bool useWholeMap = false;
    if (focusArmyIndex >= 0) {
      const std::size_t vectorIndex = static_cast<std::size_t>(focusArmyIndex);
      UserArmy* const focusArmy =
        (vectorIndex < session->userArmies.size()) ? session->userArmies[vectorIndex] : nullptr;
      useWholeMap = (focusArmy != nullptr && focusArmy->mVarDat.mUseWholeMap != 0u);
    }

    if (!useWholeMap) {
      minX = stiMap->mPlayableRect.x0;
      minZ = stiMap->mPlayableRect.z0;
      maxX = stiMap->mPlayableRect.x1;
      maxZ = stiMap->mPlayableRect.z1;
    }
  }

  const float maxZoom = GetMaxZoom();
  float clampedZoom = mTargetZoom;
  if (maxZoom <= clampedZoom) {
    clampedZoom = maxZoom;
  }
  if (clampedZoom < 0.0f) {
    clampedZoom = 0.0f;
  }

  const float halfSpanX = (clampedZoom / maxZoom) * (static_cast<float>(maxX - minX) * 0.5f);
  const float halfSpanZ = (clampedZoom / maxZoom) * (static_cast<float>(maxZ - minZ) * 0.5f);
  const camera_clear::Spans spans = ClearSpans(*this, clampedZoom, halfSpanX, halfSpanZ);
  const float maxTargetX = static_cast<float>(maxX) - spans.maxX;
  const float minTargetX = static_cast<float>(minX) + spans.minX;

  float targetX = mTargetLocation.x;
  if (maxTargetX <= targetX) {
    targetX = maxTargetX;
  }
  if (minTargetX > targetX) {
    targetX = minTargetX;
  }
  mTargetLocation.x = targetX;

  const float maxTargetZ = static_cast<float>(maxZ) - spans.maxZ;
  const float minTargetZ = static_cast<float>(minZ) + spans.minZ;

  float targetZ = mTargetLocation.z;
  if (maxTargetZ <= targetZ) {
    targetZ = maxTargetZ;
  }
  if (minTargetZ > targetZ) {
    targetZ = minTargetZ;
  }
  mTargetLocation.z = targetZ;
}

namespace moho
{
  /**
   * FAF FA-Binary-Patches #170 switch: 1 brings back the terrain snap of the free camera's focus.
   */
  bool cam_FreeClampFocus = false;
  TConVar<bool> gTConVar_cam_FreeClampFocus(
    "cam_FreeClampFocus",
    "With cam_Free on, still snap the camera focus to the terrain under the view ray, as the original engine "
    "did (the camera jumps when the ray meets a hill). 0, the default, leaves a free camera where it is.",
    &cam_FreeClampFocus
  );
} // namespace moho

/**
 * Projects one heading/pitch ray from current offset and snaps focus to the terrain/water surface hit when valid.
 * Leaves a free camera (cam_Free) alone, per FAF FA-Binary-Patches #170.
 */
void moho::CameraImpl::ClampFocusPos()
{
  // FAF FA-Binary-Patches #170 (Camera Terrain Bounce Fix): a free camera keeps its focus. The
  // original moved it to wherever the heading/pitch ray first met the terrain, so a free camera
  // whose ray hit a hill snapped behind the hill (cam_FreeClampFocus 1 restores that).
  if (cam_Free && !cam_FreeClampFocus) {
    return;
  }

  STIMap* const stiMap = mTerrainMap;
  if (stiMap == nullptr) {
    return;
  }

  moho::GeomLine3 line{};
  line.pos = mOffset;
  const float cosPitch = std::cos(mFarPitch);
  line.closest = scfa::nInf;
  line.farthest = scfa::pInf;
  line.dir.x = std::sin(mHeading) * cosPitch;
  line.dir.y = -std::sin(mFarPitch);
  line.dir.z = cosPitch * std::cos(mHeading);

  moho::CColHitResult hit{};
  const moho::math::Vector3f clampedFocus = stiMap->SurfaceIntersection(line, &hit);
  if (std::isfinite(clampedFocus.x) && std::isfinite(clampedFocus.y) && std::isfinite(clampedFocus.z)) {
    mOffset = clampedFocus;
  }
}

/**
 * Recomputes far-FOV from logarithmic zoom interpolation between near/far
 * camera zoom envelopes.
 */
void moho::CameraImpl::CalculateFOV()
{
  const float logMaxZoom = std::log(GetMaxZoom());
  const float logTargetZoom = std::log(mTargetZoom);
  const float logNearZoom = std::log(moho::cam_NearZoom);

  float clampedLogZoom = (logMaxZoom <= logTargetZoom) ? logMaxZoom : logTargetZoom;
  if (logNearZoom > clampedLogZoom) {
    clampedLogZoom = logNearZoom;
  }

  mFarFov = ((((clampedLogZoom - logNearZoom) / (logMaxZoom - logNearZoom)) * (moho::cam_FarFOV - moho::cam_NearFOV)) +
             moho::cam_NearFOV) *
    kDegreesToRadians;
}

namespace
{
  /**
   * Returns the log-zoom-interpolated camera pitch in radians. The blend lane reads `mTargetZoom` so callers must
   * already have applied the per-frame zoom slew before invoking.
   */
  [[nodiscard]] float LogZoomInterpolatedPitchRadians(
    const moho::CameraImpl& camera,
    const float maxZoom
  ) noexcept
  {
    const float logMaxZoom = std::log(maxZoom);
    const float logTargetZoom = std::log(camera.mTargetZoom);
    const float logNearZoom = std::log(moho::cam_NearZoom);

    float clampedLogZoom = (logMaxZoom <= logTargetZoom) ? logMaxZoom : logTargetZoom;
    if (logNearZoom > clampedLogZoom) {
      clampedLogZoom = logNearZoom;
    }

    return (((clampedLogZoom - logNearZoom) / (logMaxZoom - logNearZoom)) * (moho::cam_FarPitch - moho::cam_NearPitch) +
            moho::cam_NearPitch) *
      kDegreesToRadians;
  }
} // namespace

/**
 * Advances camera target-zoom along a log-space slew toward `mNearZoom`, optionally pivot-shifts the focus when zooming
 * out of Location/Hermite targeting, recomputes FOV.
 */
void moho::CameraImpl::UpdateBasis(
  const float interpolationAlpha,
  const float frameSeconds
)
{
  const float startTargetZoom = mTargetZoom;

  // Move target-zoom in log2 space toward mNearZoom at a slew rate proportional
  // to the absolute log-distance plus a constant floor, both scaled by frame
  // seconds.
  const float logStart = std::log2(startTargetZoom);
  const float logTarget = std::log2(mNearZoom);
  const float logDelta = logTarget - logStart;
  const float logDeltaMagnitude = std::fabs(logDelta);

  float clampedMagnitude = logDeltaMagnitude;
  const float allowedStep = ((clampedMagnitude * moho::cam_ZoomSpeedLarge) + moho::cam_ZoomSpeedSmall) * frameSeconds;
  if (clampedMagnitude > allowedStep) {
    clampedMagnitude = allowedStep;
  }

  const float signedStep = std::copysign(clampedMagnitude, logDelta);
  mTargetZoom = std::exp2(logStart + signedStep);

  // Clamp target-zoom into [cam_NearZoom, GetMaxZoom()] unless rotated mode is
  // armed (rotated mode lets the user temporarily exceed the gameplay zoom
  // envelope without snap-back).
  if (mIsRotated == 0u) {
    const float maxZoomLane = GetMaxZoom();
    float clampedZoom = mTargetZoom;
    if (maxZoomLane <= clampedZoom) {
      clampedZoom = maxZoomLane;
    }
    if (moho::cam_NearZoom > clampedZoom) {
      clampedZoom = moho::cam_NearZoom;
    }
    mTargetZoom = clampedZoom;
  }

  // When zooming out of a stationary target (Location/Hermite), shift the
  // focus point along the screen-space pivot ray so the pivot world point
  // stays under the screen pivot through the zoom transition.
  const std::int32_t shiftAnchorType = mTargetType;
  if (
    (shiftAnchorType == kCameraTargetTypeLocation || shiftAnchorType == kCameraTargetTypeHermite) &&
    startTargetZoom > mTargetZoom
  ) {
    moho::GeomLine3 pivotRay = mCam.Unproject(mPivot);
    pivotRay.closest = scfa::nInf;

    moho::CColHitResult hit{};
    if (STIMap* const stiMap = mTerrainMap; stiMap != nullptr) {
      const moho::math::Vector3f pivotSurfacePoint = stiMap->SurfaceIntersection(pivotRay, &hit);
      if (moho::IsValidVector3f(pivotSurfacePoint)) {
        float zoomScale = mTargetZoom;
        if (startTargetZoom <= zoomScale) {
          zoomScale = startTargetZoom;
        }
        if (zoomScale < 0.0f) {
          zoomScale = 0.0f;
        }
        const float scale = zoomScale / startTargetZoom;

        mTargetLocation.x = ((mTargetLocation.x - pivotSurfacePoint.x) * scale) + pivotSurfacePoint.x;
        mTargetLocation.y = ((mTargetLocation.y - pivotSurfacePoint.y) * scale) + pivotSurfacePoint.y;
        mTargetLocation.z = ((mTargetLocation.z - pivotSurfacePoint.z) * scale) + pivotSurfacePoint.z;
      }
    }
  }

  if (!moho::cam_Free) {
    ClampTargetPos();
  }
  mOffset = mTargetLocation;
  CalculateFOV();

  // Heading / pitch resolution branches by target type.
  const std::int32_t targetTypeAfterFov = mTargetType;

  if (targetTypeAfterFov == kCameraTargetTypeNoseCam) {
    UserEntity* const noseTarget = GetTargetEntity();
    const VTransform interpolated = noseTarget->GetInterpolatedTransform(interpolationAlpha);
    const moho::math::Quaternionf orient = interpolated.orient_;

    // Heading is the Y-axis yaw extracted from the quaternion:
    //   atan2(2*(w*y + x*z), 1 - 2*(x*x + y*y))
    const float orientX = orient.x;
    const float orientY = orient.y;
    const float orientZ = orient.z;
    const float orientW = orient.w;
    mHeading = std::atan2(
      ((orientW * orientY) + (orientX * orientZ)) * 2.0f, 1.0f - (((orientX * orientX) + (orientY * orientY)) * 2.0f)
    );
    mFarPitch = moho::COORDS_Pitch(orient) + mNoseCamPitchAdjust;
    ClampFocusPos();
    return;
  }

  if (targetTypeAfterFov == kCameraTargetTypeHermite) {
    mHeading = mHeadingZoom;
    mFarPitch = mCurrentPitch;
    ClampFocusPos();
    return;
  }

  constexpr float kRevertRotationHalflife = 0.08f;
  constexpr float kRevertSnapAngle = 0.005f;

  if (mIsRotated != 0u) {
    if (mRevertRotation == 0u) {
      ClampFocusPos();
      return;
    }

    // Smoothly return pitch and heading toward their defaults independent of frame rate.
    const float interpolatedPitch = LogZoomInterpolatedPitchRadians(*this, GetMaxZoom());
    // Added in our engine implementation: the nearest south, so the turns of Camera:Spin are not unwound.
    const float headingTarget = NormalizeQuadrantRelative(kPi, mHeading);
    moho::StepCriticallyDampedSpring(
      mFarPitch, mRevertPitchVelocity, interpolatedPitch, kRevertRotationHalflife, frameSeconds
    );
    moho::StepCriticallyDampedSpring(
      mHeading, mRevertHeadingVelocity, headingTarget, kRevertRotationHalflife, frameSeconds
    );

    if (
      std::fabs(mHeading - headingTarget) >= kRevertSnapAngle ||
      std::fabs(mFarPitch - interpolatedPitch) >= kRevertSnapAngle
    ) {
      ClampFocusPos();
      return;
    }

    // Both lanes settled — snap heading to +pi, pitch to the interpolated
    // value, and clear the rotation flags and velocities.
    mHeading = kPi;
    mFarPitch = interpolatedPitch;
    mRevertRotation = 0u;
    mRevertHeadingVelocity = 0.0f;
    mRevertPitchVelocity = 0.0f;
    mIsRotated = 0u;
    ClampFocusPos();
    return;
  }

  // Non-rotated mode: pitch tracks the log-zoom-interpolated camera pitch.
  mFarPitch = LogZoomInterpolatedPitchRadians(*this, GetMaxZoom());
  ClampFocusPos();
}

/**
 * Per-frame entity-target tracking update — see header docstring for the target-type dispatch summary. Invoked from
 * `CameraImpl::Frame` immediately before `UpdateBasis`.
 */
void moho::CameraImpl::UpdateTargets(
  const float interpolationAlpha,
  const float frameSeconds
)
{
  // Tracked-target countdown: when armed, decay toward zero and dispatch
  // TargetNextEntity through the virtual lane when it hits zero so the next
  // queued entity becomes active (or fallback behavior fires when empty).
  if (mTargetTime != 0u) {
    float remainingTime = mTargetTimeLeft - frameSeconds;
    if (remainingTime < 0.0f) {
      remainingTime = 0.0f;
    }
    mTargetTimeLeft = remainingTime;
    if (remainingTime == 0.0f) {
      TargetNextEntity();
    }
  }

  const std::int32_t targetType = mTargetType;
  if (targetType < kCameraTargetTypeEntity) {
    return;
  }

  if (targetType <= kCameraTargetTypeNoseCam) {
    UserEntity* const targetEntity = GetTargetEntity();
    if (targetEntity == nullptr) {
      // Live entity vanished: arm a tracking-stop broadcast for single-entity
      // entity-mode follow, demote target type to Location, and schedule a
      // rotation revert when we were previously in rotated mode.
      mTargetTime = 1u;
      const bool wasEntityMode = (mTargetType == kCameraTargetTypeEntity);
      if (wasEntityMode && mTargetEntities.size() <= 1) {
        BroadcastEvent(SCameraTracking{mName, 0});
      }
      const bool wasRotated = (mIsRotated != 0u);
      mTargetType = kCameraTargetTypeLocation;
      if (wasRotated) {
        if (mRevertRotation == 0u) {
          mRevertHeadingVelocity = 0.0f;
          mRevertPitchVelocity = 0.0f;
        }
        mRevertRotation = 1u;
      }
      return;
    }

    // Live entity: snap the target lane to its interpolated world transform
    // each frame so the camera focus follows.
    const VTransform interpolated = targetEntity->GetInterpolatedTransform(interpolationAlpha);
    mTargetLocation = interpolated.pos_;

    if (mTargetType == kCameraTargetTypeNoseCam) {
      // NoseCam: derive pitch from the entity orientation plus the saved
      // pitch adjust into `mCurrentPitch`, and derive heading by extracting
      // the standard quaternion yaw.
      const moho::math::Quaternionf& orient = interpolated.orient_;
      mCurrentPitch = moho::COORDS_Pitch(orient) + mNoseCamPitchAdjust;

      const float orientX = orient.x;
      const float orientY = orient.y;
      const float orientZ = orient.z;
      const float orientW = orient.w;
      const float headingFromQuat = std::atan2(
        ((orientW * orientY) + (orientX * orientZ)) * 2.0f, 1.0f - (((orientX * orientX) + (orientY * orientY)) * 2.0f)
      );
      // Added in our engine implementation: wrapped against last frame's target, not the start of the timed move, so a
      // unit that turns through the opposite of that start does not jump a full turn.
      mHeadingZoom = NormalizeQuadrantRelative(headingFromQuat, mHeadingZoom);
    }
    return;
  }

  if (targetType == kCameraTargetTypeHermite) {
    // Hermite spin lane: integrate heading at the cached angular rate (rev/s
    // -> rad via 2pi) and zoom at the linear rate, both scaled by delta.
    mHeadingZoom += mHeadingRate * frameSeconds * kTwoPi;
    mNearZoom += mZoomRate * frameSeconds;
  }
  // Location/Box: nothing to do.
}

/**
 * Advances one runtime camera for the current sim/frame delta pair. When the camera is bound to the game clock, the
 * frame delta is recomputed from the game-time source against the last frame's time.
 */
void moho::CameraImpl::Frame(
  const float interpolationAlpha,
  float frameSeconds
)
{
  CameraTimeSource* const gameTimeSource = mTimeSources[kCameraTimeSourceGame];

  // Game-clock cameras derive the per-frame delta from the game-time source
  // rather than the passed-in frame seconds.
  if (mTimeSource == kCameraTimeSourceGame) {
    frameSeconds = gameTimeSource->Time() - mLastFrameTime;
  }

  // Advance the shake elapsed timer, clamped to the shake duration; flip the
  // shake phase sign each frame.
  float shakeElapsed = mCamShakeParams.mElapsed + frameSeconds;
  if (mCamShakeParams.mDuration <= shakeElapsed) {
    shakeElapsed = mCamShakeParams.mDuration;
  }
  mCamShakeParams.mElapsed = shakeElapsed;
  mCamShakeParams.mScale = -mCamShakeParams.mScale;

  UpdateTargets(interpolationAlpha, frameSeconds);

  if (mTimedMoveDuration <= 0.0f) {
    UpdateBasis(interpolationAlpha, frameSeconds);
  } else {
    InterpolateBasis(interpolationAlpha, frameSeconds);
  }

  UpdateCoords(interpolationAlpha, frameSeconds);
  CacheCameraFrustumUnits(frameSeconds);

  // Record the game-clock time for next frame's game-delta computation.
  mLastFrameTime = gameTimeSource->Time();
}

namespace
{
  /**
   * Hermite basis polynomials evaluated at parameter `t` in [0,1] - 3t^2 + 1
   * (start value) h10 =      t^3 - 2t^2 + t (start tangent) h01 =      t^3 -
   * t^2     (end tangent) h11 = -2t^3 + 3t^2       (end value)
   */
  struct CameraHermiteWeights
  {
    float startValue;
    float startTangent;
    float endTangent;
    float endValue;
  };

  [[nodiscard]] CameraHermiteWeights MakeCameraHermiteWeights(
    const float t
  ) noexcept
  {
    const float tt = t * t;
    const float ttt = tt * t;
    CameraHermiteWeights weights{};
    weights.startValue = ((ttt * 2.0f) - (tt * 3.0f)) + 1.0f;
    weights.startTangent = (ttt - (tt * 2.0f)) + t;
    weights.endTangent = ttt - tt;
    weights.endValue = (tt * 3.0f) - (ttt * 2.0f);
    return weights;
  }

  /**
   * Signals the camera's embedded `CScriptEvent` (a `CTaskEvent`) sub-object at
   * That a timed transition has completed.
   */
  void EventSetSignaledCameraTransition(
    moho::CameraImpl& camera,
    const bool signaled
  ) noexcept
  {
    // Is where the compiler puts it: `CameraImpl : public RCamCamera,
    // public CScriptEvent` with `sizeof(RCamCamera) == 0x0C`, so CScriptEvent is
    // the second base. Take it by cast rather than by adding 0x0C.
    static_cast<moho::CScriptEvent&>(camera).EventSetSignaled(signaled);
  }
} // namespace

/**
 * Drives one active timed-move / Hermite camera transition for the current frame. Computes the linear transition
 * progress from the active time source, refreshes the entity target location when following an entity.
 */
void moho::CameraImpl::InterpolateBasis(
  const float interpolationAlpha,
  const float /*frameSeconds*/
)
{
  // Linear transition progress = (now - startTime) / duration along the active
  // time source.
  CameraTimeSource* const timeSource = mTimeSources[mTimeSource];
  float progress = (timeSource->Time() - mTimedMoveStartTime) / mTimedMoveDuration;

  // Entity-follow transitions keep the target location pinned to the live
  // entity each frame.
  if (mTargetType == kCameraTargetTypeEntity) {
    if (UserEntity* const targetEntity = GetTargetEntity(); targetEntity != nullptr) {
      const VTransform interpolated = targetEntity->GetInterpolatedTransform(interpolationAlpha);
      mTargetLocation = interpolated.pos_;
    }
  }

  if (progress >= 1.0f) {
    // Transition complete: snap to the cached endpoint state.
    mOffset = mTargetLocation;
    const bool isBoxTransition = (mTargetType == kCameraTargetTypeHermite + kCameraTargetTypeBox);
    mTimedMoveDuration = 0.0f;
    mTargetZoom = mNearZoom;
    if (!isBoxTransition) {
      EventSetSignaledCameraTransition(*this, true);
    }
    if (mTargetType == kCameraTargetTypeHermite || mTargetType == kCameraTargetTypeNoseCam) {
      // Both lanes end on the move's end values, as the blend below does at t = 1: mHeading takes mHeadingZoom and
      // mFarPitch takes mCurrentPitch. mTimedMovePitch is the pitch the move started from; ending on it tilted the
      // camera back at the end of every scripted move.
      mIsRotated = 1u;
      mHeading = mHeadingZoom;
      mFarPitch = mCurrentPitch;
    }
  } else {
    // NoseCam transitions use a separate (shorter) transition-parameter
    // duration to drive the acceleration curve.
    float curveInput = progress;
    if (mTargetType == kCameraTargetTypeNoseCam) {
      float noseProgress = 1.0f;
      if (mTimedMoveTransitionParam > 0.0f) {
        CameraTimeSource* const noseSource = mTimeSources[mTimeSource];
        noseProgress = (noseSource->Time() - mTimedMoveStartTime) / mTimedMoveTransitionParam;
        if (noseProgress > 1.0f) {
          noseProgress = 1.0f;
        }
      }
      curveInput = noseProgress;
    }

    // Acceleration-shaped progress: ease-out (FastInSlowOut) or ease-in-out
    // (SlowInOut). Linear acceleration leaves the parameter untouched.
    float shapedProgress = curveInput;
    if (mAccType == kCameraAccTypeFastInSlowOut) {
      shapedProgress = std::sin(curveInput * kHalfPi);
    } else if (mAccType == kCameraAccTypeSlowInOut) {
      shapedProgress = (progress < 0.5f) ? (1.0f - std::cos(curveInput * kPi)) * 0.5f
                                         : (std::sin((curveInput - 0.5f) * kPi) * 0.5f) + 0.5f;
    }

    const float t = shapedProgress;
    const CameraHermiteWeights w = MakeCameraHermiteWeights(t);

    // Targeted (Hermite/NoseCam) transitions Hermite-blend heading and pitch
    // between the cached transition endpoints. The blend control points are
    // (startValue, startTangent, endTangent, endValue):
    //   far-pitch : mTimedMovePitch / mHermitePitchStartDelta /
    //               mHermitePitchEndDelta / mCurrentPitch
    //   heading   : mTimedMoveHeading / mHermiteHeadingStartDelta /
    //               mHermiteHeadingEndDelta / mHeadingZoom
    if (mTargetType == kCameraTargetTypeHermite || mTargetType == kCameraTargetTypeNoseCam) {
      mFarPitch = (mHermitePitchEndDelta * w.endTangent) + (mHermitePitchStartDelta * w.startTangent) +
        (mTimedMovePitch * w.startValue) + (mCurrentPitch * w.endValue);

      mHeading = (mTimedMoveHeading * w.startValue) + (mHermiteHeadingStartDelta * w.startTangent) +
        (mHermiteHeadingEndDelta * w.endTangent) + (mHeadingZoom * w.endValue);
      mIsRotated = 1u;
    }

    // Target-zoom is always Hermite-blended between the cached zoom endpoints:
    //   startValue=mTimedMoveZoom, startTangent=mHermiteZoomStartDelta,
    //   endTangent=mHermiteZoomEndDelta, endValue=mNearZoom.
    mTargetZoom = (mHermiteZoomStartDelta * w.startTangent) + (mTimedMoveZoom * w.startValue) +
      (mHermiteZoomEndDelta * w.endTangent) + (mNearZoom * w.endValue);

    // Offset is Hermite-blended between the cached offset endpoints:
    //   startValue=mTimedMoveOffset, startTangent=mHermiteOffsetEndDelta,
    //   endTangent=mHermiteOffsetStartDelta, endValue=mTargetLocation.
    mOffset.x = (mTimedMoveOffset.x * w.startValue) + (mTargetLocation.x * w.endValue) +
      (mHermiteOffsetEndDelta.x * w.startTangent) + (mHermiteOffsetStartDelta.x * w.endTangent);
    mOffset.y = (mTimedMoveOffset.y * w.startValue) + (mTargetLocation.y * w.endValue) +
      (mHermiteOffsetEndDelta.y * w.startTangent) + (mHermiteOffsetStartDelta.y * w.endTangent);
    mOffset.z = (mTimedMoveOffset.z * w.startValue) + (mTargetLocation.z * w.endValue) +
      (mHermiteOffsetEndDelta.z * w.startTangent) + (mHermiteOffsetStartDelta.z * w.endTangent);
  }

  // Non-targeted transitions (Location/Box) derive the far-pitch from the
  // log-zoom interpolation lane (matches CalculateFOV's blend domain).
  if (
    mTargetType != kCameraTargetTypeHermite && mTargetType != kCameraTargetTypeNoseCam &&
    mTargetType != kCameraTargetTypeEntity
  ) {
    const float logMaxZoom = std::log(GetMaxZoom());
    const float logTargetZoom = std::log(mTargetZoom);
    const float logNearZoom = std::log(moho::cam_NearZoom);
    float clampedLogZoom = (logMaxZoom <= logTargetZoom) ? logMaxZoom : logTargetZoom;
    if (logNearZoom > clampedLogZoom) {
      clampedLogZoom = logNearZoom;
    }
    mFarPitch =
      (((clampedLogZoom - logNearZoom) / (logMaxZoom - logNearZoom)) * (moho::cam_FarPitch - moho::cam_NearPitch) +
       moho::cam_NearPitch) *
      kDegreesToRadians;
  }

  CalculateFOV();

  // Snap the interpolated offset onto the terrain/water surface along the
  // heading/pitch ray.
  STIMap* const stiMap = mTerrainMap;
  moho::GeomLine3 line{};
  const float cosPitch = std::cos(mFarPitch);
  line.pos = mOffset;
  line.closest = 0.0f;
  line.farthest = scfa::pInf;
  line.dir.x = std::sin(mHeading) * cosPitch;
  line.dir.y = -std::sin(mFarPitch);
  line.dir.z = cosPitch * std::cos(mHeading);

  moho::CColHitResult hit{};
  const moho::math::Vector3f surfacePoint = stiMap->SurfaceIntersection(line, &hit);
  if (moho::IsValidVector3f(surfacePoint)) {
    mOffset = surfacePoint;
  }

  // When the transition has finished, demote Hermite/Box transitions to
  // Location mode (Entity/NoseCam stay tracked).
  if (progress >= 1.0f) {
    if (mTargetType != kCameraTargetTypeNoseCam && mTargetType != kCameraTargetTypeEntity) {
      mTargetType = kCameraTargetTypeLocation;
    }
  }
}

/**
 * Pans the camera target location across the ground plane by a 2D screen delta, unless the UI is in non-interactive
 * (NIS) cinematic mode.
 */
void moho::CameraImpl::CameraPan(
  const moho::math::Vector2f& panDelta
)
{
  // Skip panning entirely while the UI is in NIS (non-interactive scripted)
  // mode, as reported by the gamemain UI module.
  LuaPlus::LuaObject gameMain = moho::SCR_Import(mLuaObj.m_state, "/lua/ui/game/gamemain.lua");
  LuaPlus::LuaFunction isNisMode{gameMain["IsNISMode"]};
  if (isNisMode.Call_x_Bool()) {
    return;
  }

  // Panning releases any active entity target.
  TargetNothing();

  const moho::GeomCamera3& cam = mCam;
  const float viewportWidth = cam.viewport.r[3].z;
  const float inverseViewportWidth = 1.0f / viewportWidth;

  // Right axis = inverse-view row 0; ground-flattened forward axis = inverse-
  // view row 1 with Y zeroed and renormalized.
  const Vector4f& rightAxis = cam.inverseView.r[0];
  const Vector4f& forwardRow = cam.inverseView.r[1];

  moho::math::Vector3f flattenedForward{};
  flattenedForward.x = forwardRow.x;
  flattenedForward.y = 0.0f;
  flattenedForward.z = forwardRow.z;
  (void)moho::math::Vector3f::Normalize(&flattenedForward);

  // X delta moves along the (negated) right axis.
  const float panX = (mTargetZoom * inverseViewportWidth) * moho::cam_PanSpeed * panDelta.x;
  mTargetLocation.x -= panX * rightAxis.x;
  mTargetLocation.y -= panX * rightAxis.y;
  mTargetLocation.z -= panX * rightAxis.z;

  // Y delta moves along the flattened forward axis.
  const float panY = (mTargetZoom * inverseViewportWidth) * moho::cam_PanSpeed * panDelta.y;
  mTargetLocation.x += flattenedForward.x * panY;
  mTargetLocation.y += flattenedForward.y * panY;
  mTargetLocation.z += flattenedForward.z * panY;
}

namespace
{
  /**
   * Added in our engine implementation (M5): `ren_FrustumCacheLodUnits` /
   * `ren_FrustumCacheLodInterval`, user-side. Rebuilding a camera's in-view unit lists links a
   * weak pointer per unit per list, which at tens of thousands of units in view (the minimap, a
   * zoomed-out view) costs a large share of a frame. When the last rebuild held at least
   * `ren_FrustumCacheLodUnits` entities (0 = never), the lists are rebuilt every
   * `ren_FrustumCacheLodInterval` seconds instead of every 0.5 s. A near-zoom change still
   * refreshes after 0.2 s; dead units are skipped by every reader in between.
   */
  int ren_FrustumCacheLodUnits = 20000;
  float ren_FrustumCacheLodInterval = 2.0f;

  moho::TConVar<int> gTConVar_ren_FrustumCacheLodUnits(
    "ren_FrustumCacheLodUnits",
    "Entities in a camera's view from which its in-view unit lists refresh every "
    "ren_FrustumCacheLodInterval seconds instead of every 0.5 s (0 = always 0.5 s).",
    &ren_FrustumCacheLodUnits
  );

  moho::TConVar<float> gTConVar_ren_FrustumCacheLodInterval(
    "ren_FrustumCacheLodInterval",
    "Refresh interval in seconds for ren_FrustumCacheLodUnits.",
    &ren_FrustumCacheLodInterval
  );

  [[nodiscard]] float FrustumCacheRefreshInterval(
    const std::size_t cachedEntities
  )
  {
    constexpr float kRefreshSeconds = 0.5f;
    if (ren_FrustumCacheLodUnits > 0 && cachedEntities >= static_cast<std::size_t>(ren_FrustumCacheLodUnits)) {
      return std::max(kRefreshSeconds, ren_FrustumCacheLodInterval);
    }
    return kRefreshSeconds;
  }
} // namespace

namespace
{
  /**
   * Added in our engine implementation (`ui_IconRecords`): see
   * CAM_FrustumUnitsRebuildCount. Main thread only.
   */
  std::uint64_t gFrustumUnitsRebuilds = 0u;
} // namespace

std::uint64_t moho::CAM_FrustumUnitsRebuildCount() noexcept
{
  return gFrustumUnitsRebuilds;
}

/**
 * Periodically rebuilds the three cached "units in camera frustum" weak-vector lanes (all-entities, all-units,
 * focus-army units).
 */
void moho::CameraImpl::CacheCameraFrustumUnits(
  const float deltaFrame
)
{
  moho::CWldSession* const session = moho::WLD_GetActiveSession();
  if (session == nullptr) {
    return;
  }

  // Frame-time gate: refresh the cache only every ~0.5s, or every ~0.2s when
  // the near-zoom has changed since the last refresh.
  const float elapsed = mFrustumCacheTimer + deltaFrame;
  mFrustumCacheTimer = elapsed;
  const bool nearZoomChanged = (mFrustumCacheZoomMark != mNearZoom);
  if (!(elapsed > FrustumCacheRefreshInterval(mFrustumLaneA.size()) || (nearZoomChanged && elapsed > 0.2f))) {
    return;
  }

  mFrustumCacheZoomMark = mNearZoom;
  mFrustumCacheTimer = 0.0f;
  ++gFrustumUnitsRebuilds; // Added in our engine implementation, see CAM_FrustumUnitsRebuildCount

  // Clear all three cached lanes (detaching any still-tracked weak refs and
  // releasing heap-grown storage) before the rebuild.
  mFrustumLaneA.ResetStorageToInline();
  mFrustumLaneB.ResetStorageToInline();
  mArmyUnitsInFrustum.ResetStorageToInline();

  UserArmy* const focusArmy = session->GetFocusArmy();

  // Collect every unit/entity intersecting the current camera view.
  scfa::fastvector<UserEntity*> unitsInView;
  auto* const spatialDb = session->GetEntitySpatialDbStorage();
  auto* const cameraView = const_cast<moho::GeomCamera3*>(&CameraGetView());
  spatialDb->CollectInView(cameraView, unitsInView, static_cast<EEntityType>(ENTITYTYPE_Unit | ENTITYTYPE_Entity));

  for (UserEntity* const entity : unitsInView) {
    if (entity == nullptr) {
      continue;
    }
    // Skip entities flagged dead this frame.
    if (entity->mVariableData.mIsDead != 0u) {
      continue;
    }

    // Every live in-view entity goes into the sound/all-entities lane.
    mFrustumLaneA.push_back(WeakPtr<UserEntity>(entity));

    // Units (entities that resolve to a `UserUnit`) also go into the all-units
    // lane (virtual `IsUserUnit`, vtable slot 3).
    if (entity->IsUserUnit() != nullptr) {
      mFrustumLaneB.push_back(WeakPtr<UserEntity>(entity));

      // Units owned by the current focus army also go into the focus-army lane.
      if (focusArmy == entity->mArmy) {
        mArmyUnitsInFrustum.push_back(WeakPtr<UserEntity>(entity));
      }
    }
  }
}

namespace
{
  /**
   * Turns a `COORDS_Orient` look quaternion into the view orientation, by post-multiplying a half turn about +Y:
   * `look * (w=0, x=0, y=1, z=0)`. `UpdateCoords` open-codes this in both branches with the roll factor folded to zero.
   */
  [[nodiscard]] moho::math::Quaternionf ViewOrientFromLook(
    const moho::math::Quaternionf& look
  ) noexcept
  {
    moho::math::Quaternionf orient{};
    orient.w = -look.y;
    orient.x = -look.z;
    orient.y = look.w;
    orient.z = look.x;
    return orient;
  }

} // namespace

/**
 * Rebuilds the embedded `GeomCamera3` view transform and projection from the current camera state for one frame.
 * Converts the target-zoom into a world eye distance (`mZoom = targetZoom / tan(farFov/2) / 2`).
 */
void moho::CameraImpl::UpdateCoords(
  const float /*interpolationAlpha*/,
  const float /*frameSeconds*/
)
{
  const float targetZoom = mTargetZoom;

  // Eye distance: convert the target zoom (vertical world extent) into a camera
  // distance using the current vertical FOV, then halve it.
  const float eyeDistance = targetZoom / std::tan(mFarFov * 0.5f) / 2.0f;
  mZoom = eyeDistance;

  // Near clip = max(eyeDistance * 0.01, 0.01); far clip = eyeDistance + 17000.
  float nearScale = eyeDistance * 0.0099999998f;
  if (nearScale < 0.0099999998f) {
    nearScale = 0.0099999998f;
  }
  const float nearClip = -nearScale;
  const float farClip = -(eyeDistance + 17000.0f);

  moho::VTransform viewTransform{};
  moho::VMatrix4 projection{};

  if (mIsOrtho != 0u) {
    // Orthographic mode: fixed top-down look (heading=pi, pitch=pi/2) and a
    // hand-built orthographic projection sized to the target zoom and its
    // metric-scaled vertical extent.
    const float verticalExtent = targetZoom / mVerticalZoomMetricScale;

    const moho::math::Quaternionf look = moho::COORDS_Orient(kPi, kHalfPi);
    viewTransform.orient_ = ViewOrientFromLook(look);

    const moho::math::Vector3f eyeAxis = moho::QuatForwardAxis(viewTransform.orient_);
    viewTransform.pos_.x = mOffset.x + (eyeAxis.x * eyeDistance);
    viewTransform.pos_.y = mOffset.y + (eyeAxis.y * eyeDistance);
    viewTransform.pos_.z = mOffset.z + (eyeAxis.z * eyeDistance);

    // Orthographic projection rows (row-vector convention).
    projection.r[0] = Vector4f{};
    projection.r[1] = Vector4f{};
    projection.r[2] = Vector4f{};
    projection.r[3] = Vector4f{};
    projection.r[0].x = 2.0f / ((targetZoom * 0.5f) - (targetZoom * -0.5f));
    projection.r[1].y = 2.0f / ((verticalExtent * 0.5f) - (verticalExtent * -0.5f));
    projection.r[2].z = 1.0f / (farClip - nearClip);
    projection.r[3].x = (((targetZoom * -0.5f) + (targetZoom * 0.5f)) / ((targetZoom * -0.5f) - (targetZoom * 0.5f))) -
      (1.0f / static_cast<float>(static_cast<int>(targetZoom)));
    projection.r[3].y =
      (((verticalExtent * -0.5f) + (verticalExtent * 0.5f)) / ((verticalExtent * -0.5f) - (verticalExtent * 0.5f))) +
      (1.0f / static_cast<float>(static_cast<int>(verticalExtent)));
    projection.r[3].z = nearClip / (nearClip - farClip);
    projection.r[3].w = 1.0f;
  } else {
    // Perspective mode: build the orientation quaternion from heading/pitch.
    const moho::math::Quaternionf orient = moho::COORDS_Orient(mHeading, mFarPitch);
    viewTransform.orient_ = ViewOrientFromLook(orient);

    // Eye position = offset + rotated forward axis (from the quaternion) scaled
    // by the eye distance, before shake.
    const moho::math::Vector3f eyeAxis = moho::QuatForwardAxis(viewTransform.orient_);
    const float eyeX = mOffset.x + (eyeAxis.x * eyeDistance);
    const float eyeY = mOffset.y + (eyeAxis.y * eyeDistance);
    const float eyeZ = mOffset.z + (eyeAxis.z * eyeDistance);

    // Apply per-frame camera shake to the eye position.
    moho::math::Vector3f shakeOffset{};
    moho::math::Vector3f* const shake = func_CameraImplUpdateShake(&mOffset, &shakeOffset, &mCamShakeParams);
    viewTransform.pos_.x = shake->x + eyeX;
    viewTransform.pos_.y = shake->y + eyeY;
    viewTransform.pos_.z = shake->z + eyeZ;

    // D3D-style perspective projection from the current FOV, clip planes, and
    // vertical metric scale (used as the aspect lane).
    projection = moho::VEC_D3DProjectionMatrixFOV(mFarFov, mFarFov, nearClip, farClip, mVerticalZoomMetricScale);
  }

  mCam.Init(viewTransform, projection);
}

/**
 * Stops entity-tracking mode and returns camera targeting to location mode
 * with cleared target-time lanes.
 */
void moho::CameraImpl::TargetNothing()
{
  if (mTargetType == kCameraTargetTypeEntity) {
    BroadcastEvent(moho::SCameraTracking{mName, 0});
  }

  mTargetType = kCameraTargetTypeLocation;
  mTargetTime = 0u;
  mTargetTimeLeft = 0.0f;
}

/**
 * Targets one world-space location with optional timed transition and
 * immediate focus/FOV update when `seconds == 0`.
 */
void moho::CameraImpl::TargetLocation(
  const moho::math::Vector3f& position,
  const float seconds
)
{
  if (mTargetType == kCameraTargetTypeEntity) {
    BroadcastEvent(SCameraTracking{mName, 0});
  }

  TimedMoveInit(seconds, 0.0f);

  mTargetLocation = position;
  mTargetType = kCameraTargetTypeLocation;

  if (seconds == 0.0f) {
    mTargetZoom = mNearZoom;
    ClampTargetPos();
    mOffset = mTargetLocation;
    ClampFocusPos();
    CalculateFOV();
  } else {
    SetupHermite();
  }
}

/**
 * Targets one world-space AABB, derives focus/near-zoom lanes from box bounds,
 * and optionally applies immediate focus+FOV clamping.
 */
void moho::CameraImpl::TargetBox(
  const moho::math::AxisAlignedBox3f& targetBox,
  const float seconds
)
{
  if (mTargetType == kCameraTargetTypeEntity) {
    BroadcastEvent(SCameraTracking{mName, 0});
  }

  TimedMoveInit(seconds, 0.0f);

  mTargetBox = targetBox;
  mTargetLocation.x = (mTargetBox.Min.x + mTargetBox.Max.x) * 0.5f;
  mTargetLocation.y = (mTargetBox.Min.y + mTargetBox.Max.y) * 0.5f;
  mTargetLocation.z = (mTargetBox.Min.z + mTargetBox.Max.z) * 0.5f;

  float nearZoom = mTargetBox.Max.x - mTargetBox.Min.x;
  const float depthSpan = mTargetBox.Max.z - mTargetBox.Min.z;
  if (depthSpan > nearZoom) {
    nearZoom = depthSpan;
  }

  mNearZoom = nearZoom;
  mTargetType = kCameraTargetTypeBox;

  if (seconds == 0.0f) {
    mTargetZoom = nearZoom;
    ClampTargetPos();
    mOffset = mTargetLocation;
    ClampFocusPos();
    CalculateFOV();
  } else {
    SetupHermite();
  }
}

/**
 * Builds one world-space AABB from the entity's interpolated mesh-instance box (or from the invalid Box3f sentinel when
 * no mesh is attached), expands it on the X/Z axes by `cam_EntityBoxExpand`.
 */
void moho::CameraImpl::TargetEntityBox(
  UserEntity* const entity,
  const float seconds
)
{
  const moho::math::Box3f* sourceBox = nullptr;
  if (
    MeshInstance* const meshInstance = (entity != nullptr) ? entity->mMeshInstance : nullptr; meshInstance != nullptr
  ) {
    meshInstance->UpdateInterpolatedFields();
    sourceBox = &meshInstance->box;
  } else {
    sourceBox = &Invalid<moho::math::Box3f>();
  }

  const moho::math::Box3f orientedBox(*sourceBox);
  moho::math::AxisAlignedBox3f expandedBox{};
  expandedBox = moho::AxisAlignedBoundsFromBox(orientedBox);

  expandedBox.Max.x += cam_EntityBoxExpand;
  expandedBox.Max.z += cam_EntityBoxExpand;
  expandedBox.Min.x -= cam_EntityBoxExpand;
  expandedBox.Min.z -= cam_EntityBoxExpand;

  this->TargetBox(expandedBox, seconds);

  if (seconds == 0.0f) {
    this->TargetNothing();
  }
}

/**
 * Replaces the camera target weak-list from one entity weak-set, seeds timed move toward the first target entity, and
 * optionally enters/clears entity-tracking mode with broadcaster notifications.
 */
void moho::CameraImpl::TargetEntities(
  const WeakSet<UserEntity>& entities,
  const bool trackEntities,
  const float zoom,
  const float seconds
)
{

  mTargetTimeLeft = 0.0f;
  mTargetTime = 0u;
  mTargetEntities.clear();
  for (UserEntity* const entity : entities) {
    if (entity != nullptr) {
      mTargetEntities.push_back(WeakPtr<UserEntity>(entity));
    }
  }

  mActiveTarget = mTargetEntities.begin();
  if (mTargetEntities.size() == 0) {
    return;
  }

  TimedMoveInit(seconds, 0.0f);

  const UserEntity* const targetEntity = ActiveCameraTargetEntity(*this);
  if (targetEntity == nullptr) {
    return;
  }

  mTargetLocation = targetEntity->mVariableData.mCurTransform.pos_;
  mNearZoom = zoom;

  if (trackEntities) {
    mTargetType = kCameraTargetTypeEntity;
    BroadcastEvent(SCameraTracking{mName, 1});
  } else {
    if (mTargetType == kCameraTargetTypeEntity) {
      BroadcastEvent(SCameraTracking{mName, 0});
    }
    mTargetType = kCameraTargetTypeLocation;
  }

  SetupHermite();
}

/**
 * Advances active entity-target cursor to the next live weak target entry,
 * removing stale weak-link nodes and broadcasting tracking stop/start updates.
 */
void moho::CameraImpl::TargetNextEntity()
{
  if (mTargetEntities.size() == 0) {
    return;
  }

  while (true) {
    if (mActiveTarget == decltype(mActiveTarget){}) {
      mActiveTarget = mTargetEntities.end();
    }
    if (mActiveTarget != mTargetEntities.end()) {
      ++mActiveTarget;
    }
    if (mActiveTarget == mTargetEntities.end()) {
      mActiveTarget = mTargetEntities.begin();
    }

    const UserEntity* const activeEntity = ActiveCameraTargetEntity(*this);
    if (activeEntity != nullptr) {
      mTargetType = kCameraTargetTypeEntity;
      mTargetTimeLeft = 0.0f;
      mTargetTime = 0u;
      BroadcastEvent(SCameraTracking{mName, 1});
      return;
    }

    BroadcastEvent(SCameraTracking{mName, 0});

    // The dead target's node goes; the cursor moves to the one after it.
    mActiveTarget = mTargetEntities.erase(mActiveTarget);
    if (mTargetEntities.size() == 0) {
      return;
    }
  }
}

/**
 * Replaces target weak-list, seeds timed transition by `seconds` and `transition`, then aligns camera
 * heading/pitch/zoom to the first entity's current transform plus pitch-adjust lane.
 */
void moho::CameraImpl::TargetNoseCam(
  const WeakSet<UserEntity>& entities,
  const float pitchAdjust,
  const float zoom,
  const float seconds,
  const float transition
)
{
  if (mTargetType == kCameraTargetTypeEntity) {
    BroadcastEvent(SCameraTracking{mName, 0});
  }

  mTargetTimeLeft = 0.0f;
  mTargetTime = 0u;
  mTargetEntities.clear();
  for (UserEntity* const entity : entities) {
    if (entity != nullptr) {
      mTargetEntities.push_back(WeakPtr<UserEntity>(entity));
    }
  }

  mActiveTarget = mTargetEntities.begin();
  if (mTargetEntities.size() == 0) {
    return;
  }

  TimedMoveInit(seconds, transition);

  const UserEntity* const targetEntity = ActiveCameraTargetEntity(*this);
  if (targetEntity == nullptr) {
    return;
  }

  const VTransform& targetTransform = targetEntity->mVariableData.mCurTransform;
  mTargetLocation = targetTransform.pos_;
  mHeadingZoom = NormalizeQuadrantRelative(HeadingFromEntityOrientation(targetTransform.orient_), mTimedMoveHeading);
  mCurrentPitch = PitchFromEntityOrientation(targetTransform.orient_) + pitchAdjust;
  mNearZoom = zoom;
  mNoseCamPitchAdjust = pitchAdjust;
  mFarPitch = mCurrentPitch;
  mTargetType = kCameraTargetTypeNoseCam;
  mHeading = mHeadingZoom;
  mTargetZoom = mNearZoom;
  mOffset = mTargetLocation;
  ClampFocusPos();
  CalculateFOV();
}

/**
 * Targets one world-space location plus heading/pitch/zoom lanes and either
 * applies the result immediately or seeds Hermite transition state.
 */
void moho::CameraImpl::TargetManual(
  const moho::math::Vector3f& position,
  const float heading,
  const float pitch,
  const float zoom,
  const float seconds
)
{
  if (mTargetType == kCameraTargetTypeEntity) {
    BroadcastEvent(SCameraTracking{mName, 0});
  }

  TimedMoveInit(seconds, 0.0f);

  mCurrentPitch = pitch;
  mHeadingZoom = NormalizeQuadrantRelative(heading, mTimedMoveHeading);
  mNearZoom = zoom;
  mTargetLocation = position;

  if (seconds == 0.0f) {
    mTargetType = kCameraTargetTypeLocation;
    mHeading = mHeadingZoom;
    mFarPitch = mCurrentPitch;
    mTargetZoom = mNearZoom;
    mOffset = mTargetLocation;
    mIsRotated = 1u;
    ClampFocusPos();
    CalculateFOV();
  } else {
    mTargetType = kCameraTargetTypeHermite;
    SetupHermite();
  }
}

/**
 * Re-applies manual targeting at the current target position while keeping the active heading and far-pitch lanes and
 * substituting a new zoom/seconds pair.
 */
void moho::CameraImpl::SetZoom(
  const float zoom,
  const float seconds
)
{
  TargetManual(mTargetLocation, mHeading, mFarPitch, zoom, seconds);
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_GetCameraL`.
 */
int moho::cfunc_GetCamera(
  lua_State* const luaContext
)
{
  return cfunc_GetCameraL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes global Lua binder metadata for `GetCamera(name)`.
 */
moho::CScrLuaInitForm* moho::func_GetCamera_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(), kGetCameraName, &moho::cfunc_GetCamera, nullptr, kGlobalLuaClassName, kGetCameraHelpText
  );
  return &binder;
}

/**
 * Resolves one camera name from Lua and pushes the camera script object or
 * nil when no camera matches.
 */
int moho::cfunc_GetCameraL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 1, kGetCameraHelpText);

  const LuaPlus::LuaStackObject cameraNameArg(state, 1);
  const char* const cameraName = lua_tostring(rawState, 1);
  if (cameraName == nullptr) {
    cameraNameArg.TypeError("string");
  }

  RCamManager* const manager = CAM_GetManager();
  CameraImpl* const camera = manager->GetCamera(cameraName);
  if (camera != nullptr) {
    camera->mLuaObj.PushStack(state);
  } else {
    lua_pushnil(rawState);
    (void)lua_gettop(rawState);
  }
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_CameraImplSnapToL`.
 */
int moho::cfunc_CameraImplSnapTo(
  lua_State* const luaContext
)
{
  return cfunc_CameraImplSnapToL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes Lua binder metadata for `CameraImpl:SnapTo`.
 */
moho::CScrLuaInitForm* moho::func_CameraImplSnapTo_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    kCameraImplSnapToName,
    &moho::cfunc_CameraImplSnapTo,
    &CScrLuaMetatableFactory<CameraImpl>::Instance(),
    kCameraImplLuaClassName,
    kCameraImplSnapToHelpText
  );
  return &binder;
}

/**
 * Validates `Camera:SnapTo(position, orientationHPR, zoom)`, resolves Lua
 * camera/vector payloads, and applies an immediate manual camera target.
 */
int moho::cfunc_CameraImplSnapToL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 4, kCameraImplSnapToHelpText);

  const LuaPlus::LuaObject cameraObject(LuaPlus::LuaStackObject(state, 1));
  CameraImpl* const camera = SCR_FromLua_CameraImpl(cameraObject, state);

  const LuaPlus::LuaObject positionObject(LuaPlus::LuaStackObject(state, 2));
  const moho::math::Vector3f targetPosition = SCR_FromLuaCopy<moho::math::Vector3f>(positionObject);

  const LuaPlus::LuaObject orientationObject(LuaPlus::LuaStackObject(state, 3));
  const moho::math::Vector3f orientationHpr = SCR_FromLuaCopy<moho::math::Vector3f>(orientationObject);

  const LuaPlus::LuaStackObject zoomArg(state, 4);
  if (lua_type(rawState, 4) != LUA_TNUMBER) {
    zoomArg.TypeError("number");
  }
  const float targetZoom = static_cast<float>(lua_tonumber(rawState, 4));

  camera->TargetManual(targetPosition, orientationHpr.x, orientationHpr.y, targetZoom, 0.0f);
  return 0;
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_CameraImplMoveToL`.
 */
int moho::cfunc_CameraImplMoveTo(
  lua_State* const luaContext
)
{
  return cfunc_CameraImplMoveToL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CameraImplMoveToRegionL`.
 */
int moho::cfunc_CameraImplMoveToRegion(
  lua_State* const luaContext
)
{
  return cfunc_CameraImplMoveToRegionL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes Lua binder metadata for `CameraImpl:MoveToRegion`.
 */
moho::CScrLuaInitForm* moho::func_CameraImplMoveToRegion_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    kCameraImplMoveToRegionName,
    &moho::cfunc_CameraImplMoveToRegion,
    &CScrLuaMetatableFactory<CameraImpl>::Instance(),
    kCameraImplLuaClassName,
    kCameraImplMoveToRegionHelpText
  );
  return &binder;
}

/**
 * Validates `Camera:MoveTo(region[,seconds])`, quantizes region corners to terrain grid cell centers, samples corner
 * elevations, and targets one world box transition.
 */
int moho::cfunc_CameraImplMoveToRegionL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  const int argumentCount = lua_gettop(rawState);
  if (argumentCount < 2 || argumentCount > 3) {
    LuaPlus::LuaState::Error(
      state, kLuaExpectedBetweenArgsWarning, kCameraImplMoveToRegionHelpText, 2, 3, argumentCount
    );
  }

  const LuaPlus::LuaObject cameraObject(LuaPlus::LuaStackObject(state, 1));
  CameraImpl* const camera = SCR_FromLua_CameraImpl(cameraObject, state);

  const LuaPlus::LuaObject regionObject(LuaPlus::LuaStackObject(state, 2));
  const scfa::Rect2f regionRect = SCR_FromLuaCopy<scfa::Rect2f>(regionObject);

  float transitionSeconds = 0.0f;
  if (argumentCount > 2) {
    const LuaPlus::LuaStackObject secondsArg(state, 3);
    if (lua_type(rawState, 3) != LUA_TNUMBER) {
      secondsArg.TypeError("number");
    }
    transitionSeconds = static_cast<float>(lua_tonumber(rawState, 3));
  }

  const std::int16_t startXCell = static_cast<std::int16_t>(std::lrintf(regionRect.x0 - 0.5f));
  const std::int16_t startZCell = static_cast<std::int16_t>(std::lrintf(regionRect.z0 - 0.5f));
  const std::int16_t endXCell = static_cast<std::int16_t>(std::lrintf(regionRect.x1 - 0.5f));
  const std::int16_t endZCell = static_cast<std::int16_t>(std::lrintf(regionRect.z1 - 0.5f));

  const float startX = static_cast<float>(startXCell) + 0.5f;
  const float startZ = static_cast<float>(startZCell) + 0.5f;
  const float endX = static_cast<float>(endXCell) + 0.5f;
  const float endZ = static_cast<float>(endZCell) + 0.5f;

  const CHeightField* const heightField = camera->mTerrainMap->mHeightField.get();
  const float startElevation = heightField->GetElevation(startX, startZ);
  const float endElevation = heightField->GetElevation(endX, endZ);

  moho::math::AxisAlignedBox3f targetBox{};
  targetBox.Min.x = startX;
  targetBox.Min.y = startElevation;
  targetBox.Min.z = startZ;
  targetBox.Max.x = endX;
  targetBox.Max.y = endElevation;
  targetBox.Max.z = endZ;
  camera->TargetBox(targetBox, transitionSeconds);
  return 0;
}

/**
 * Validates `Camera:MoveTo(position, orientationHPR, zoom, seconds)`, resolves typed camera/vector payloads from Lua,
 * and dispatches manual camera targeting with heading/pitch plus zoom/time lanes.
 */
int moho::cfunc_CameraImplMoveToL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 5, kCameraImplMoveToHelpText);

  const LuaPlus::LuaObject cameraObject(LuaPlus::LuaStackObject(state, 1));
  CameraImpl* const camera = SCR_FromLua_CameraImpl(cameraObject, state);

  const LuaPlus::LuaObject positionObject(LuaPlus::LuaStackObject(state, 2));
  const moho::math::Vector3f targetPosition = SCR_FromLuaCopy<moho::math::Vector3f>(positionObject);

  const LuaPlus::LuaObject orientationObject(LuaPlus::LuaStackObject(state, 3));
  const moho::math::Vector3f orientationHpr = SCR_FromLuaCopy<moho::math::Vector3f>(orientationObject);

  const LuaPlus::LuaStackObject zoomObject(state, 4);
  if (lua_type(state->m_state, 4) != LUA_TNUMBER) {
    zoomObject.TypeError("number");
  }
  const float targetZoom = static_cast<float>(lua_tonumber(state->m_state, 4));

  const LuaPlus::LuaStackObject secondsObject(state, 5);
  if (lua_type(state->m_state, 5) != LUA_TNUMBER) {
    secondsObject.TypeError("number");
  }
  const float transitionSeconds = static_cast<float>(lua_tonumber(state->m_state, 5));

  camera->TargetManual(targetPosition, orientationHpr.x, orientationHpr.y, targetZoom, transitionSeconds);
  return 0;
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_CameraImplSetZoomL`.
 */
int moho::cfunc_CameraImplSetZoom(
  lua_State* const luaContext
)
{
  return cfunc_CameraImplSetZoomL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes Lua binder metadata for `CameraImpl:SetZoom`.
 */
moho::CScrLuaInitForm* moho::func_CameraImplSetZoom_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "SetZoom",
    &moho::cfunc_CameraImplSetZoom,
    &CScrLuaMetatableFactory<CameraImpl>::Instance(),
    kCameraImplLuaClassName,
    kCameraImplSetZoomHelpText
  );
  return &binder;
}

/**
 * Validates `Camera:SetZoom(zoom,seconds)`, keeps current target position and heading/pitch lanes, and dispatches
 * manual camera targeting with new zoom and transition seconds.
 */
int moho::cfunc_CameraImplSetZoomL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 3, kCameraImplSetZoomHelpText);

  const LuaPlus::LuaObject cameraObject(LuaPlus::LuaStackObject(state, 1));
  CameraImpl* const camera = SCR_FromLua_CameraImpl(cameraObject, state);

  const LuaPlus::LuaStackObject secondsArg(state, 3);
  if (lua_type(rawState, 3) != LUA_TNUMBER) {
    secondsArg.TypeError("number");
  }
  const float transitionSeconds = static_cast<float>(lua_tonumber(rawState, 3));

  const LuaPlus::LuaStackObject zoomArg(state, 2);
  if (lua_type(rawState, 2) != LUA_TNUMBER) {
    zoomArg.TypeError("number");
  }
  const float targetZoom = static_cast<float>(lua_tonumber(rawState, 2));

  camera->SetZoom(targetZoom, transitionSeconds);
  return 0;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CameraImplSetTargetZoomL`.
 */
int moho::cfunc_CameraImplSetTargetZoom(
  lua_State* const luaContext
)
{
  return cfunc_CameraImplSetTargetZoomL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes Lua binder metadata for `CameraImpl:SetTargetZoom`.
 */
moho::CScrLuaInitForm* moho::func_CameraImplSetTargetZoom_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    kCameraImplSetTargetZoomName,
    &moho::cfunc_CameraImplSetTargetZoom,
    &CScrLuaMetatableFactory<CameraImpl>::Instance(),
    kCameraImplLuaClassName,
    kCameraImplSetTargetZoomHelpText
  );
  return &binder;
}

/**
 * Validates `Camera:SetTargetZoom(zoom)` and updates one runtime near-zoom
 * lane directly from Lua.
 */
int moho::cfunc_CameraImplSetTargetZoomL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 2, kCameraImplSetTargetZoomHelpText);

  const LuaPlus::LuaObject cameraObject(LuaPlus::LuaStackObject(state, 1));
  CameraImpl* const camera = SCR_FromLua_CameraImpl(cameraObject, state);

  const LuaPlus::LuaStackObject targetZoomArg(state, 2);
  if (lua_type(rawState, 2) != LUA_TNUMBER) {
    targetZoomArg.TypeError("number");
  }

  camera->mNearZoom = static_cast<float>(lua_tonumber(rawState, 2));
  return 0;
}

namespace
{
  /**
   * Added in our engine implementation: moves the camera to a position and keeps the zoom, heading and pitch that the
   * script leaves out or gives as nil.
   */
  int cfunc_CameraImplMoveToPosition(
    lua_State* const luaContext
  )
  {
    LuaPlus::LuaState* const state = moho::SCR_ResolveBindingState(luaContext);
    lua_State* const rawState = state->m_state;
    const int argumentCount = lua_gettop(rawState);
    if (argumentCount < 2 || argumentCount > 6) {
      LuaPlus::LuaState::Error(
        state,
        "%s\n  accepts %d to %d arguments, but received %d",
        kCameraImplMoveToPositionHelpText,
        2,
        6,
        argumentCount
      );
    }
    const LuaPlus::LuaObject cameraObject(LuaPlus::LuaStackObject(state, 1));
    moho::CameraImpl* const camera = moho::SCR_FromLua_CameraImpl(cameraObject, state);
    const LuaPlus::LuaObject positionObject(LuaPlus::LuaStackObject(state, 2));
    const auto position = moho::SCR_FromLuaCopy<moho::math::Vector3f>(positionObject);

    const auto numberOr = [&](const int argument, const float kept) {
      if (argument > argumentCount || lua_type(rawState, argument) == LUA_TNIL) {
        return kept;
      }
      return static_cast<float>(LuaPlus::LuaStackObject(state, argument).GetNumber());
    };
    const float seconds = numberOr(3, 0.0f);
    const float zoom = numberOr(4, camera->CameraGetTargetZoom());
    const float heading = numberOr(5, camera->mHeading);
    const float pitch = numberOr(6, camera->mFarPitch);
    if (
      std::isfinite(position.x) && std::isfinite(position.y) && std::isfinite(position.z) && std::isfinite(seconds) &&
      std::isfinite(zoom) && std::isfinite(heading) && std::isfinite(pitch)
    ) {
      camera->TargetManual(position, heading, pitch, zoom, seconds);
    }
    return 0;
  }
} // namespace

moho::CScrLuaInitForm* moho::func_CameraImplMoveToPosition_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "MoveToPosition",
    &cfunc_CameraImplMoveToPosition,
    &CScrLuaMetatableFactory<CameraImpl>::Instance(),
    kCameraImplLuaClassName,
    kCameraImplMoveToPositionHelpText
  );
  return &binder;
}

/**
 * Publishes Lua binder metadata for `CameraImpl:MoveTo`.
 */
moho::CScrLuaInitForm* moho::func_CameraImplMoveTo_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    kCameraImplMoveToName,
    &moho::cfunc_CameraImplMoveTo,
    &CScrLuaMetatableFactory<CameraImpl>::Instance(),
    kCameraImplLuaClassName,
    kCameraImplMoveToHelpText
  );
  return &binder;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CameraImplGetMinZoomL`.
 */
int moho::cfunc_CameraImplGetMinZoom(
  lua_State* const luaContext
)
{
  return cfunc_CameraImplGetMinZoomL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes Lua binder metadata for `CameraImpl:GetMinZoom`.
 */
moho::CScrLuaInitForm* moho::func_CameraImplGetMinZoom_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    kCameraImplGetMinZoomName,
    &moho::cfunc_CameraImplGetMinZoom,
    &CScrLuaMetatableFactory<CameraImpl>::Instance(),
    kCameraImplLuaClassName,
    kCameraImplGetMinZoomHelpText
  );
  return &binder;
}

/**
 * Validates `Camera:GetMinZoom()`, pushes the global near-zoom value, and
 * returns one Lua result.
 */
int moho::cfunc_CameraImplGetMinZoomL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 1, kCameraImplGetMinZoomHelpText);

  lua_pushnumber(rawState, cam_NearZoom);
  (void)lua_gettop(rawState);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CameraImplSetMaxZoomMultL`.
 */
int moho::cfunc_CameraImplSetMaxZoomMult(
  lua_State* const luaContext
)
{
  return cfunc_CameraImplSetMaxZoomMultL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes Lua binder metadata for `CameraImpl:SetMaxZoomMult`.
 */
moho::CScrLuaInitForm* moho::func_CameraImplSetMaxZoomMult_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    kCameraImplSetMaxZoomMultName,
    &moho::cfunc_CameraImplSetMaxZoomMult,
    &CScrLuaMetatableFactory<CameraImpl>::Instance(),
    kCameraImplLuaClassName,
    kCameraImplSetMaxZoomMultHelpText
  );
  return &binder;
}

/**
 * Validates `Camera:SetMaxZoomMult(mult)` and applies one max-zoom multiplier
 * through the camera virtual lane.
 */
int moho::cfunc_CameraImplSetMaxZoomMultL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 2, kCameraImplSetMaxZoomMultHelpText);

  const LuaPlus::LuaObject cameraObject(LuaPlus::LuaStackObject(state, 1));
  CameraImpl* const camera = SCR_FromLua_CameraImpl(cameraObject, state);

  const LuaPlus::LuaStackObject maxZoomMultArg(state, 2);
  if (lua_type(rawState, 2) != LUA_TNUMBER) {
    maxZoomMultArg.TypeError("number");
  }

  camera->SetMaxZoomMult(static_cast<float>(lua_tonumber(rawState, 2)));
  return 0;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CameraImplSetAccModeL`.
 */
int moho::cfunc_CameraImplSetAccMode(
  lua_State* const luaContext
)
{
  return cfunc_CameraImplSetAccModeL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Validates `Camera:SetAccMode(accTypeName)`, resolves typed camera payload and one string acceleration token from Lua,
 * then dispatches `CameraImpl::CameraSetAccType`.
 */
int moho::cfunc_CameraImplSetAccModeL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 2, kCameraImplSetAccModeHelpText);

  const LuaPlus::LuaObject cameraObject(LuaPlus::LuaStackObject(state, 1));
  CameraImpl* const camera = SCR_FromLua_CameraImpl(cameraObject, state);

  const LuaPlus::LuaStackObject modeObject(state, 2);
  const char* const modeText = lua_tostring(state->m_state, 2);
  if (modeText == nullptr) {
    modeObject.TypeError("string");
  }

  fa::string accTypeName{};
  accTypeName.assign_owned(modeText != nullptr ? modeText : "");
  camera->CameraSetAccType(accTypeName);
  return 0;
}

/**
 * Publishes Lua binder metadata for `CameraImpl:SetAccMode`.
 */
moho::CScrLuaInitForm* moho::func_CameraImplSetAccMode_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    kCameraImplSetAccModeName,
    &moho::cfunc_CameraImplSetAccMode,
    &CScrLuaMetatableFactory<CameraImpl>::Instance(),
    kCameraImplLuaClassName,
    kCameraImplSetAccModeHelpText
  );
  return &binder;
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_CameraImplSpinL`.
 */
int moho::cfunc_CameraImplSpin(
  lua_State* const luaContext
)
{
  return cfunc_CameraImplSpinL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Reads heading plus optional zoom spin rates from Lua and updates camera spin
 * control lanes.
 */
int moho::cfunc_CameraImplSpinL(
  LuaPlus::LuaState* const state
)
{
  const int argumentCount = lua_gettop(state->m_state);
  if (argumentCount < 2 || argumentCount > 3) {
    LuaPlus::LuaState::Error(state, kLuaExpectedBetweenArgsWarning, kCameraImplSpinHelpText, 2, 3, argumentCount);
  }

  lua_settop(state->m_state, 3);

  const LuaPlus::LuaObject cameraObject(LuaPlus::LuaStackObject(state, 1));
  CameraImpl* const camera = SCR_FromLua_CameraImpl(cameraObject, state);

  float zoomRate = 0.0f;
  if (lua_type(state->m_state, 3) != LUA_TNIL) {
    const LuaPlus::LuaStackObject zoomRateArg(state, 3);
    if (lua_type(state->m_state, 3) != LUA_TNUMBER) {
      zoomRateArg.TypeError("number");
    }
    zoomRate = static_cast<float>(lua_tonumber(state->m_state, 3));
  }

  const LuaPlus::LuaStackObject headingRateArg(state, 2);
  if (lua_type(state->m_state, 2) != LUA_TNUMBER) {
    headingRateArg.TypeError("number");
  }

  camera->mHeadingRate = static_cast<float>(lua_tonumber(state->m_state, 2));
  camera->mZoomRate = zoomRate;
  camera->mIsRotated = true;
  camera->mTargetType = kCameraTargetTypeHermite;
  return 0;
}

/**
 * Publishes Lua binder metadata for `CameraImpl:Spin`.
 */
moho::CScrLuaInitForm* moho::func_CameraImplSpin_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    kCameraImplSpinName,
    &moho::cfunc_CameraImplSpin,
    &CScrLuaMetatableFactory<CameraImpl>::Instance(),
    kCameraImplLuaClassName,
    kCameraImplSpinHelpText
  );
  return &binder;
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_CameraImplResetL`.
 */
int moho::cfunc_CameraImplReset(
  lua_State* const luaContext
)
{
  return cfunc_CameraImplResetL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Validates `Camera:Reset()`, resolves one camera payload, and invokes
 * `CameraImpl::CameraReset`.
 */
int moho::cfunc_CameraImplResetL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 1, kCameraImplResetHelpText);

  const LuaPlus::LuaObject cameraObject(LuaPlus::LuaStackObject(state, 1));
  CameraImpl* const camera = SCR_FromLua_CameraImpl(cameraObject, state);
  camera->CameraReset();
  return 0;
}

/**
 * Publishes Lua binder metadata for `CameraImpl:Reset`.
 */
moho::CScrLuaInitForm* moho::func_CameraImplReset_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    kCameraImplResetName,
    &moho::cfunc_CameraImplReset,
    &CScrLuaMetatableFactory<CameraImpl>::Instance(),
    kCameraImplLuaClassName,
    kCameraImplResetHelpText
  );
  return &binder;
}

/**
 * Publishes Lua binder metadata for `CameraImpl:TrackEntities`.
 */
moho::CScrLuaInitForm* moho::func_CameraImplTrackEntities_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    kCameraImplTrackEntitiesName,
    &moho::cfunc_CameraImplTrackEntities,
    &CScrLuaMetatableFactory<CameraImpl>::Instance(),
    kCameraImplLuaClassName,
    kCameraImplTrackEntitiesHelpText
  );
  return &binder;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CameraImplTrackEntitiesL`.
 */
int moho::cfunc_CameraImplTrackEntities(
  lua_State* const luaContext
)
{
  return cfunc_CameraImplTrackEntitiesL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Validates `Camera:TrackEntities(ents,zoom,seconds)`, resolves one camera plus weak-set of session entities from Lua
 * string IDs, and dispatches tracked-entity targeting.
 */
int moho::cfunc_CameraImplTrackEntitiesL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 4, kCameraImplTrackEntitiesHelpText);

  const LuaPlus::LuaObject cameraObject(LuaPlus::LuaStackObject(state, 1));
  CameraImpl* const camera = SCR_FromLua_CameraImpl(cameraObject, state);

  const LuaPlus::LuaStackObject secondsArg(state, 4);
  if (lua_type(rawState, 4) != LUA_TNUMBER) {
    secondsArg.TypeError("number");
  }
  const float seconds = static_cast<float>(lua_tonumber(rawState, 4));

  const LuaPlus::LuaStackObject zoomArg(state, 3);
  if (lua_type(rawState, 3) != LUA_TNUMBER) {
    zoomArg.TypeError("number");
  }
  const float zoom = static_cast<float>(lua_tonumber(rawState, 3));

  WeakSet<UserEntity> entitySet;
  AppendLuaEntityIdArrayToSelectionSet(state, 2, entitySet);

  camera->TargetEntities(entitySet, true, zoom, seconds);
  return 0;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CameraImplTargetEntitiesL`.
 */
int moho::cfunc_CameraImplTargetEntities(
  lua_State* const luaContext
)
{
  return cfunc_CameraImplTargetEntitiesL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Validates `Camera:TargetEntities(ents,zoom,seconds)`, resolves one camera plus weak-set of session entities from Lua
 * string IDs, and dispatches non-tracking multi-entity targeting.
 */
int moho::cfunc_CameraImplTargetEntitiesL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 4, kCameraImplTargetEntitiesHelpText);

  const LuaPlus::LuaObject cameraObject(LuaPlus::LuaStackObject(state, 1));
  CameraImpl* const camera = SCR_FromLua_CameraImpl(cameraObject, state);

  const LuaPlus::LuaStackObject secondsArg(state, 4);
  if (lua_type(rawState, 4) != LUA_TNUMBER) {
    secondsArg.TypeError("number");
  }
  const float seconds = static_cast<float>(lua_tonumber(rawState, 4));

  const LuaPlus::LuaStackObject zoomArg(state, 3);
  if (lua_type(rawState, 3) != LUA_TNUMBER) {
    zoomArg.TypeError("number");
  }
  const float zoom = static_cast<float>(lua_tonumber(rawState, 3));

  WeakSet<UserEntity> entitySet;
  AppendLuaEntityIdArrayToSelectionSet(state, 2, entitySet);

  camera->TargetEntities(entitySet, false, zoom, seconds);
  return 0;
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_CameraImplNoseCamL`.
 */
int moho::cfunc_CameraImplNoseCam(
  lua_State* const luaContext
)
{
  return cfunc_CameraImplNoseCamL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Validates `Camera:NoseCam(ent,pitchAdjust,zoom,seconds,transition)`, resolves one target entity by string ID, and
 * dispatches nose-camera target alignment.
 */
int moho::cfunc_CameraImplNoseCamL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 6, kCameraImplNoseCamHelpText);

  const LuaPlus::LuaObject cameraObject(LuaPlus::LuaStackObject(state, 1));
  CameraImpl* const camera = SCR_FromLua_CameraImpl(cameraObject, state);

  const LuaPlus::LuaStackObject entityIdArg(state, 2);
  const char* const entityIdText = lua_tostring(rawState, 2);
  if (entityIdText == nullptr) {
    entityIdArg.TypeError("string");
  }

  WeakSet<UserEntity> entitySet;
  const int entityId = entityIdText != nullptr ? std::atoi(entityIdText) : 0;
  if (UserEntity* const entity = FindSessionEntityById(moho::WLD_GetActiveSession(), entityId); entity != nullptr) {
    (void)entitySet.Add(entity);
  }

  const LuaPlus::LuaStackObject transitionArg(state, 6);
  if (lua_type(rawState, 6) != LUA_TNUMBER) {
    transitionArg.TypeError("number");
  }
  const float transition = static_cast<float>(lua_tonumber(rawState, 6));

  const LuaPlus::LuaStackObject secondsArg(state, 5);
  if (lua_type(rawState, 5) != LUA_TNUMBER) {
    secondsArg.TypeError("number");
  }
  const float seconds = static_cast<float>(lua_tonumber(rawState, 5));

  const LuaPlus::LuaStackObject zoomArg(state, 4);
  if (lua_type(rawState, 4) != LUA_TNUMBER) {
    zoomArg.TypeError("number");
  }
  const float zoom = static_cast<float>(lua_tonumber(rawState, 4));

  const LuaPlus::LuaStackObject pitchAdjustArg(state, 3);
  if (lua_type(rawState, 3) != LUA_TNUMBER) {
    pitchAdjustArg.TypeError("number");
  }
  const float pitchAdjust = static_cast<float>(lua_tonumber(rawState, 3));

  camera->TargetNoseCam(entitySet, pitchAdjust, zoom, seconds, transition);
  return 0;
}

/**
 * Publishes Lua binder metadata for `CameraImpl:TargetEntities`.
 */
moho::CScrLuaInitForm* moho::func_CameraImplTargetEntities_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    kCameraImplTargetEntitiesName,
    &moho::cfunc_CameraImplTargetEntities,
    &CScrLuaMetatableFactory<CameraImpl>::Instance(),
    kCameraImplLuaClassName,
    kCameraImplTargetEntitiesHelpText
  );
  return &binder;
}

/**
 * Publishes Lua binder metadata for `CameraImpl:NoseCam`.
 */
moho::CScrLuaInitForm* moho::func_CameraImplNoseCam_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    kCameraImplNoseCamName,
    &moho::cfunc_CameraImplNoseCam,
    &CScrLuaMetatableFactory<CameraImpl>::Instance(),
    kCameraImplLuaClassName,
    kCameraImplNoseCamHelpText
  );
  return &binder;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CameraImplHoldRotationL`.
 */
int moho::cfunc_CameraImplHoldRotation(
  lua_State* const luaContext
)
{
  return cfunc_CameraImplHoldRotationL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Validates `Camera:HoldRotation()`, resolves one camera payload, and applies
 * hold-rotation runtime flags.
 */
int moho::cfunc_CameraImplHoldRotationL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 1, kCameraImplHoldRotationHelpText);

  const LuaPlus::LuaObject cameraObject(LuaPlus::LuaStackObject(state, 1));
  CameraImpl* const camera = SCR_FromLua_CameraImpl(cameraObject, state);
  camera->CameraHoldRotation();
  return 0;
}

/**
 * Publishes Lua binder metadata for `CameraImpl:HoldRotation`.
 */
moho::CScrLuaInitForm* moho::func_CameraImplHoldRotation_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    kCameraImplHoldRotationName,
    &moho::cfunc_CameraImplHoldRotation,
    &CScrLuaMetatableFactory<CameraImpl>::Instance(),
    kCameraImplLuaClassName,
    kCameraImplHoldRotationHelpText
  );
  return &binder;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CameraImplRevertRotationL`.
 */
int moho::cfunc_CameraImplRevertRotation(
  lua_State* const luaContext
)
{
  return cfunc_CameraImplRevertRotationL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Validates `Camera:RevertRotation()`, resolves one camera payload, and
 * invokes `CameraImpl::CameraRevertRotation`.
 */
int moho::cfunc_CameraImplRevertRotationL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 1, kCameraImplRevertRotationHelpText);

  const LuaPlus::LuaObject cameraObject(LuaPlus::LuaStackObject(state, 1));
  CameraImpl* const camera = SCR_FromLua_CameraImpl(cameraObject, state);
  camera->CameraRevertRotation();
  return 0;
}

/**
 * Publishes Lua binder metadata for `CameraImpl:RevertRotation`.
 */
moho::CScrLuaInitForm* moho::func_CameraImplRevertRotation_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    kCameraImplRevertRotationName,
    &moho::cfunc_CameraImplRevertRotation,
    &CScrLuaMetatableFactory<CameraImpl>::Instance(),
    kCameraImplLuaClassName,
    kCameraImplRevertRotationHelpText
  );
  return &binder;
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_CameraImplGetZoomL`.
 */
int moho::cfunc_CameraImplGetZoom(
  lua_State* const luaContext
)
{
  return cfunc_CameraImplGetZoomL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Validates `Camera:GetZoom()`, resolves one camera payload, and pushes the
 * current target-zoom scalar.
 */
int moho::cfunc_CameraImplGetZoomL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 1, kCameraImplGetZoomHelpText);

  const LuaPlus::LuaObject cameraObject(LuaPlus::LuaStackObject(state, 1));
  CameraImpl* const camera = SCR_FromLua_CameraImpl(cameraObject, state);
  lua_pushnumber(rawState, camera->CameraGetTargetZoom());
  (void)lua_gettop(rawState);
  return 1;
}

/**
 * Publishes Lua binder metadata for `CameraImpl:GetZoom`.
 */
moho::CScrLuaInitForm* moho::func_CameraImplGetZoom_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    kCameraImplGetZoomName,
    &moho::cfunc_CameraImplGetZoom,
    &CScrLuaMetatableFactory<CameraImpl>::Instance(),
    kCameraImplLuaClassName,
    kCameraImplGetZoomHelpText
  );
  return &binder;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CameraImplGetFocusPositionL`.
 */
int moho::cfunc_CameraImplGetFocusPosition(
  lua_State* const luaContext
)
{
  return cfunc_CameraImplGetFocusPositionL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Resolves one camera object and pushes its focus-position vector payload.
 */
int moho::cfunc_CameraImplGetFocusPositionL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 1, kCameraImplGetFocusPositionHelpText);

  const LuaPlus::LuaObject cameraObject(LuaPlus::LuaStackObject(state, 1));
  CameraImpl* const camera = SCR_FromLua_CameraImpl(cameraObject, state);
  LuaPlus::LuaObject focusPositionObject = SCR_ToLua<moho::math::Vector3<float>>(state, camera->CameraGetOffset());
  focusPositionObject.PushStack(state);
  return 1;
}

/**
 * Publishes Lua binder metadata for `CameraImpl:GetFocusPosition`.
 */
moho::CScrLuaInitForm* moho::func_CameraImplGetFocusPosition_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    kCameraImplGetFocusPositionName,
    &moho::cfunc_CameraImplGetFocusPosition,
    &CScrLuaMetatableFactory<CameraImpl>::Instance(),
    kCameraImplLuaClassName,
    kCameraImplGetFocusPositionHelpText
  );
  return &binder;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CameraImplSaveSettingsL`.
 */
int moho::cfunc_CameraImplSaveSettings(
  lua_State* const luaContext
)
{
  return cfunc_CameraImplSaveSettingsL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Captures one camera snapshot table (`Focus`, `Zoom`, `Pitch`, `Heading`)
 * from the current camera runtime and returns it to Lua.
 */
int moho::cfunc_CameraImplSaveSettingsL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 1, kCameraImplSaveSettingsHelpText);

  const LuaPlus::LuaObject cameraObject(LuaPlus::LuaStackObject(state, 1));
  CameraImpl* const camera = SCR_FromLua_CameraImpl(cameraObject, state);

  LuaPlus::LuaObject settingsObject;
  settingsObject.AssignNewTable(state, 0, 0);

  LuaPlus::LuaObject focusObject = SCR_ToLua<moho::math::Vector3<float>>(state, camera->CameraGetOffset());
  settingsObject.SetObject("Focus", focusObject);
  settingsObject.SetNumber("Zoom", camera->CameraGetTargetZoom());
  settingsObject.SetNumber("Pitch", camera->mFarPitch);
  settingsObject.SetNumber("Heading", camera->mHeading);
  settingsObject.PushStack(state);
  return 1;
}

/**
 * Publishes Lua binder metadata for `CameraImpl:SaveSettings`.
 */
moho::CScrLuaInitForm* moho::func_CameraImplSaveSettings_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    kCameraImplSaveSettingsName,
    &moho::cfunc_CameraImplSaveSettings,
    &CScrLuaMetatableFactory<CameraImpl>::Instance(),
    kCameraImplLuaClassName,
    kCameraImplSaveSettingsHelpText
  );
  return &binder;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CameraImplRestoreSettingsL`.
 */
int moho::cfunc_CameraImplRestoreSettings(
  lua_State* const luaContext
)
{
  return cfunc_CameraImplRestoreSettingsL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Reads one saved camera snapshot table (`Focus`, `Zoom`, `Pitch`, `Heading`), restores manual target state
 * immediately, then clears timed targeting and reapplies rotation-revert semantics.
 */
int moho::cfunc_CameraImplRestoreSettingsL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 2, kCameraImplRestoreSettingsHelpText);

  const LuaPlus::LuaObject cameraObject(LuaPlus::LuaStackObject(state, 1));
  CameraImpl* const camera = SCR_FromLua_CameraImpl(cameraObject, state);

  lua_pushstring(rawState, "Focus");
  lua_rawget(rawState, 2);
  const LuaPlus::LuaObject focusObject(LuaPlus::LuaStackObject(state, lua_gettop(rawState)));

  lua_pushstring(rawState, "Zoom");
  lua_rawget(rawState, 2);
  const int zoomIndex = lua_gettop(rawState);
  const LuaPlus::LuaStackObject zoomArg(state, zoomIndex);
  if (lua_type(rawState, zoomIndex) != LUA_TNUMBER) {
    zoomArg.TypeError("number");
  }
  const float zoom = static_cast<float>(lua_tonumber(rawState, zoomIndex));

  lua_pushstring(rawState, "Pitch");
  lua_rawget(rawState, 2);
  const int pitchIndex = lua_gettop(rawState);
  const LuaPlus::LuaStackObject pitchArg(state, pitchIndex);
  if (lua_type(rawState, pitchIndex) != LUA_TNUMBER) {
    pitchArg.TypeError("number");
  }
  const float pitch = static_cast<float>(lua_tonumber(rawState, pitchIndex));

  lua_pushstring(rawState, "Heading");
  lua_rawget(rawState, 2);
  const int headingIndex = lua_gettop(rawState);
  const LuaPlus::LuaStackObject headingArg(state, headingIndex);
  if (lua_type(rawState, headingIndex) != LUA_TNUMBER) {
    headingArg.TypeError("number");
  }
  const float heading = static_cast<float>(lua_tonumber(rawState, headingIndex));

  const moho::math::Vector3f focus = SCR_FromLuaCopy<moho::math::Vector3f>(focusObject);
  camera->TargetManual(focus, heading, pitch, zoom, 0.0f);
  camera->TargetNothing();
  camera->CameraRevertRotation();
  return 0;
}

/**
 * Publishes Lua binder metadata for `CameraImpl:RestoreSettings`.
 */
moho::CScrLuaInitForm* moho::func_CameraImplRestoreSettings_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    kCameraImplRestoreSettingsName,
    &moho::cfunc_CameraImplRestoreSettings,
    &CScrLuaMetatableFactory<CameraImpl>::Instance(),
    kCameraImplLuaClassName,
    kCameraImplRestoreSettingsHelpText
  );
  return &binder;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CameraImplGetTargetZoomL`.
 */
int moho::cfunc_CameraImplGetTargetZoom(
  lua_State* const luaContext
)
{
  return cfunc_CameraImplGetTargetZoomL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes Lua binder metadata for `CameraImpl:GetTargetZoom`.
 */
moho::CScrLuaInitForm* moho::func_CameraImplGetTargetZoom_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    kCameraImplGetTargetZoomName,
    &moho::cfunc_CameraImplGetTargetZoom,
    &CScrLuaMetatableFactory<CameraImpl>::Instance(),
    kCameraImplLuaClassName,
    kCameraImplGetTargetZoomHelpText
  );
  return &binder;
}

/**
 * Validates `Camera:GetTargetZoom()`, resolves typed camera payload, pushes
 * current near-zoom lane, and returns one Lua result.
 */
int moho::cfunc_CameraImplGetTargetZoomL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 1, kCameraImplGetTargetZoomHelpText);

  const LuaPlus::LuaObject cameraObject(LuaPlus::LuaStackObject(state, 1));
  CameraImpl* const camera = SCR_FromLua_CameraImpl(cameraObject, state);

  lua_pushnumber(rawState, camera->mNearZoom);
  (void)lua_gettop(rawState);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CameraImplGetMaxZoomL`.
 */
int moho::cfunc_CameraImplGetMaxZoom(
  lua_State* const luaContext
)
{
  return cfunc_CameraImplGetMaxZoomL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes Lua binder metadata for `CameraImpl:GetMaxZoom`.
 */
moho::CScrLuaInitForm* moho::func_CameraImplGetMaxZoom_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    kCameraImplGetMaxZoomName,
    &moho::cfunc_CameraImplGetMaxZoom,
    &CScrLuaMetatableFactory<CameraImpl>::Instance(),
    kCameraImplLuaClassName,
    kCameraImplGetMaxZoomHelpText
  );
  return &binder;
}

/**
 * Validates `Camera:GetMaxZoom()`, resolves typed camera payload, queries
 * runtime max zoom through virtual lane, and returns one Lua result.
 */
int moho::cfunc_CameraImplGetMaxZoomL(
  LuaPlus::LuaState* const state
)
{
  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 1, kCameraImplGetMaxZoomHelpText);

  const LuaPlus::LuaObject cameraObject(LuaPlus::LuaStackObject(state, 1));
  CameraImpl* const camera = SCR_FromLua_CameraImpl(cameraObject, state);

  lua_pushnumber(rawState, camera->GetMaxZoom());
  (void)lua_gettop(rawState);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CameraImplUseGameClockL`.
 */
int moho::cfunc_CameraImplUseGameClock(
  lua_State* const luaContext
)
{
  return cfunc_CameraImplUseGameClockL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Validates `Camera:UseGameClock()`, resolves one camera payload, and switches
 * camera timing to game-clock mode.
 */
int moho::cfunc_CameraImplUseGameClockL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 1, kCameraImplUseGameClockHelpText);

  const LuaPlus::LuaObject cameraObject(LuaPlus::LuaStackObject(state, 1));
  CameraImpl* const camera = SCR_FromLua_CameraImpl(cameraObject, state);
  camera->SetTimeSource(static_cast<ECamTimeSource>(kCameraTimeSourceGame));
  return 0;
}

/**
 * Publishes Lua binder metadata for `CameraImpl:UseGameClock`.
 */
moho::CScrLuaInitForm* moho::func_CameraImplUseGameClock_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    kCameraImplUseGameClockName,
    &moho::cfunc_CameraImplUseGameClock,
    &CScrLuaMetatableFactory<CameraImpl>::Instance(),
    kCameraImplLuaClassName,
    kCameraImplUseGameClockHelpText
  );
  return &binder;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CameraImplUseSystemClockL`.
 */
int moho::cfunc_CameraImplUseSystemClock(
  lua_State* const luaContext
)
{
  return cfunc_CameraImplUseSystemClockL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Validates `Camera:UseSystemClock()`, resolves one camera payload, and
 * switches camera timing to system-clock mode.
 */
int moho::cfunc_CameraImplUseSystemClockL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 1, kCameraImplUseSystemClockHelpText);

  const LuaPlus::LuaObject cameraObject(LuaPlus::LuaStackObject(state, 1));
  CameraImpl* const camera = SCR_FromLua_CameraImpl(cameraObject, state);
  camera->SetTimeSource(static_cast<ECamTimeSource>(kCameraTimeSourceSystem));
  return 0;
}

/**
 * Publishes Lua binder metadata for `CameraImpl:UseSystemClock`.
 */
moho::CScrLuaInitForm* moho::func_CameraImplUseSystemClock_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    kCameraImplUseSystemClockName,
    &moho::cfunc_CameraImplUseSystemClock,
    &CScrLuaMetatableFactory<CameraImpl>::Instance(),
    kCameraImplLuaClassName,
    kCameraImplUseSystemClockHelpText
  );
  return &binder;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CameraImplEnableEaseInOutL`.
 */
int moho::cfunc_CameraImplEnableEaseInOut(
  lua_State* const luaContext
)
{
  return cfunc_CameraImplEnableEaseInOutL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Validates `Camera:EnableEaseInOut()`, resolves one camera payload, and
 * enables ease-in/out targeting behavior.
 */
int moho::cfunc_CameraImplEnableEaseInOutL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 1, kCameraImplEnableEaseInOutHelpText);

  const LuaPlus::LuaObject cameraObject(LuaPlus::LuaStackObject(state, 1));
  CameraImpl* const camera = SCR_FromLua_CameraImpl(cameraObject, state);
  camera->mEnableEaseInOut = 1u;
  return 0;
}

/**
 * Publishes Lua binder metadata for `CameraImpl:EnableEaseInOut`.
 */
moho::CScrLuaInitForm* moho::func_CameraImplEnableEaseInOut_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    kCameraImplEnableEaseInOutName,
    &moho::cfunc_CameraImplEnableEaseInOut,
    &CScrLuaMetatableFactory<CameraImpl>::Instance(),
    kCameraImplLuaClassName,
    kCameraImplEnableEaseInOutHelpText
  );
  return &binder;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CameraImplDisableEaseInOutL`.
 */
int moho::cfunc_CameraImplDisableEaseInOut(
  lua_State* const luaContext
)
{
  return cfunc_CameraImplDisableEaseInOutL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Validates `Camera:DisableEaseInOut()`, resolves one camera payload, and
 * disables ease-in/out targeting behavior.
 */
int moho::cfunc_CameraImplDisableEaseInOutL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 1, kCameraImplDisableEaseInOutHelpText);

  const LuaPlus::LuaObject cameraObject(LuaPlus::LuaStackObject(state, 1));
  CameraImpl* const camera = SCR_FromLua_CameraImpl(cameraObject, state);
  camera->mEnableEaseInOut = 0u;
  return 0;
}

/**
 * Publishes Lua binder metadata for `CameraImpl:DisableEaseInOut`.
 */
moho::CScrLuaInitForm* moho::func_CameraImplDisableEaseInOut_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    kCameraImplDisableEaseInOutName,
    &moho::cfunc_CameraImplDisableEaseInOut,
    &CScrLuaMetatableFactory<CameraImpl>::Instance(),
    kCameraImplLuaClassName,
    kCameraImplDisableEaseInOutHelpText
  );
  return &binder;
}

namespace
{
  /**
   * Drives this file's Lua binder definitions.
   *
   * Each `func_*_LuaFuncDef` builds a function-local `CScrLuaBinder` and links
   * it into its init-form set.
   *
   * This object is that call, and the source-level invocation that keeps these
   * definitions off the linker's dead-strip list.
   */
  struct CameraImplLuaFuncDefBootstrap
  {
    CameraImplLuaFuncDefBootstrap()
    {
      (void)::moho::func_GetCamera_LuaFuncDef();
      (void)::moho::func_CameraImplSnapTo_LuaFuncDef();
      (void)::moho::func_CameraImplMoveToRegion_LuaFuncDef();
      (void)::moho::func_CameraImplSetZoom_LuaFuncDef();
      (void)::moho::func_CameraImplSetTargetZoom_LuaFuncDef();
      (void)::moho::func_CameraImplMoveTo_LuaFuncDef();
      (void)::moho::func_CameraImplMoveToPosition_LuaFuncDef(); // Added in our engine implementation
      (void)::moho::func_CameraImplGetMinZoom_LuaFuncDef();
      (void)::moho::func_CameraImplSetMaxZoomMult_LuaFuncDef();
      (void)::moho::func_CameraImplSetAccMode_LuaFuncDef();
      (void)::moho::func_CameraImplSpin_LuaFuncDef();
      (void)::moho::func_CameraImplReset_LuaFuncDef();
      (void)::moho::func_CameraImplTrackEntities_LuaFuncDef();
      (void)::moho::func_CameraImplTargetEntities_LuaFuncDef();
      (void)::moho::func_CameraImplNoseCam_LuaFuncDef();
      (void)::moho::func_CameraImplHoldRotation_LuaFuncDef();
      (void)::moho::func_CameraImplRevertRotation_LuaFuncDef();
      (void)::moho::func_CameraImplGetZoom_LuaFuncDef();
      (void)::moho::func_CameraImplGetFocusPosition_LuaFuncDef();
      (void)::moho::func_CameraImplSaveSettings_LuaFuncDef();
      (void)::moho::func_CameraImplRestoreSettings_LuaFuncDef();
      (void)::moho::func_CameraImplGetTargetZoom_LuaFuncDef();
      (void)::moho::func_CameraImplGetMaxZoom_LuaFuncDef();
      (void)::moho::func_CameraImplUseGameClock_LuaFuncDef();
      (void)::moho::func_CameraImplUseSystemClock_LuaFuncDef();
      (void)::moho::func_CameraImplEnableEaseInOut_LuaFuncDef();
      (void)::moho::func_CameraImplDisableEaseInOut_LuaFuncDef();
    }
  };

  const CameraImplLuaFuncDefBootstrap gCameraImplLuaFuncDefBootstrap{};
} // namespace

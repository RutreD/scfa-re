// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include "scfa/core/containers/FastVector.h"
#include "scfa/core/containers/String.h"
#include "moho/lua/CScrLuaObjectFactory.h"
#include "moho/math/Vector2f.h"
#include "moho/render/camera/GeomCamera3.h"
#include "moho/script/CScriptEvent.h"
#include "moho/misc/WeakSet.h"
#include "moho/unit/Broadcaster.h"
#include "moho/math/AxisAlignedBox3.h"
#include "moho/math/Vector3.h"

struct lua_State;

namespace LuaPlus
{
  class LuaState;
}

namespace scfa
{
  class RRef;
  class RType;
} // namespace scfa

namespace moho
{
  struct SCameraTracking;
  class CScrLuaInitForm;
  class STIMap;
  class UserEntity;
  enum ECamTimeSource : std::int32_t;

  struct SCamShakeParams
  {
    moho::math::Vector3f mCenter{};
    float mMaxRange = 0.0f;
    /**
     * Shake magnitude at the epicentre. Named `mMinMagnitude` until the
     * falloff was read: it interpolates from this field towards the other
     * magnitude with distance, so this field is what a listener standing on
     * the epicentre gets and is the LARGER of the two in normal use. The
     * `ShakeCamera` Lua binding passes its `maxIntensity` argument here.
     */
    float mMagnitudeAtCenter = 0.0f;
    /**
     * Shake magnitude out at `mMaxRange`; the binding's `minIntensity`.
     */
    float mMagnitudeAtMaxRange = 0.0f;
    float mDuration = 0.0f;
  };

  struct SCamFollowParams
  {
    std::int32_t mCurrentEntityId = 0;
    std::int32_t mTargetEntityId = 0;
    float mTargetTimeLeft = 0.0f;
  };

  /**
   * The live shake a camera is playing: the `SCamShakeParams` payload the
   * producer in `Entity.cpp` hands over, plus the two lanes only the camera
   * keeps. Deriving means there is one declaration of the payload and the
   * offsets cannot drift apart again -- which is how the old duplicate's
   * `mMinMagnitude`/`mMaxMagnitude` spelling came to disagree with the
   * producer in the first place.
   */
  struct SCamShakeState : SCamShakeParams
  {
    float mElapsed = 0.0f;
    float mScale = 0.0f;
  };

  /**
   * Abstract time source behind `CameraImpl::mTimeSources`. Two concrete
   * implementations live in `CameraImpl.cpp` and are heap-allocated into the
   * two slots: system time at index 0, game time at index 1.
   */
  class CameraTimeSource
  {
  public:
    /**
     * VTable slot 0, queried as `mTimeSources[mTimeSource]->Time()`.
     */
    virtual float Time() = 0;

    /**
     * VTable slot 1: the scalar-deleting destructor the `eh vector destructor iterator` lane in
     * `CameraImpl::~CameraImpl` dispatches through.
     */
    virtual ~CameraTimeSource() = default;
  };

  /**
   * The polymorphic camera-manager base `CameraImpl` derives from. Adds nothing but
   * a vtable over its `Broadcaster<SCameraTracking>` base; `CScriptEvent` follows
   * it in every `CameraImpl` instance.
   *
   * The destructor's own body (removing this camera from `RCamManager`
   * ownership; the base's destructor then unlinks the ring) lives in
   * `CameraImpl.cpp` and runs automatically, chained
   * after `CameraImpl::~CameraImpl`'s body, via ordinary C++ base-destructor
   * chaining -- it is never called explicitly.
   */
  class RCamCamera : public Broadcaster<SCameraTracking>
  {
  public:
    virtual ~RCamCamera();

    [[nodiscard]] virtual const char* CameraGetName() const = 0;

    [[nodiscard]] virtual const GeomCamera3& CameraGetView() const = 0;

    virtual void
    CameraSetViewport(const moho::math::Vector2f& viewportOrigin, const moho::math::Vector2f& viewportSize) = 0;

    virtual void CameraGetViewport(moho::math::Vector2f& viewportOrigin, moho::math::Vector2f& viewportSize) const = 0;

    [[nodiscard]] virtual moho::math::Vector2f Project(const moho::math::Vector3f& worldPoint) const = 0;

    [[nodiscard]] virtual GeomLine3 Unproject(const moho::math::Vector2f& screenPoint) const = 0;

    [[nodiscard]] virtual moho::math::Vector3f CameraScreenToSurface(const moho::math::Vector2f& screenPoint) const = 0;

    virtual void CameraReset() = 0;

    virtual void TargetNothing() = 0;

    virtual void TargetLocation(const moho::math::Vector3f& position, float seconds) = 0;

    virtual void TargetEntityBox(UserEntity* entity, float seconds) = 0;

    virtual void TargetEntities(const WeakSet<UserEntity>& entities, bool trackEntities, float zoom, float seconds) = 0;

    virtual void TargetBox(const moho::math::AxisAlignedBox3f& targetBox, float seconds) = 0;

    virtual void
    TargetManual(const moho::math::Vector3f& position, float heading, float pitch, float zoom, float seconds) = 0;

    [[nodiscard]] virtual UserEntity* GetTargetEntity() const = 0;

    virtual void CameraFollow(const SCamFollowParams& followParams) = 0;

    virtual void TargetNextEntity() = 0;

    [[nodiscard]] virtual const moho::math::Vector3f& CameraGetOffset() const = 0;

    [[nodiscard]] virtual float CameraGetTargetZoom() const = 0;

    [[nodiscard]] virtual float GetMaxZoom() const = 0;

    virtual void SetMaxZoomMult(float maxZoomMult) = 0;

    [[nodiscard]] virtual float CameraGetZoom() const = 0;

    [[nodiscard]] virtual float CameraGetPitch() const = 0;

    [[nodiscard]] virtual float CameraGetHeading() const = 0;

    virtual void CameraSetPitch(float pitchRadians) = 0;

    virtual void CameraSetHeading(float headingRadians) = 0;

    virtual void CameraSpin(const moho::math::Vector2f& spinDelta) = 0;

    [[nodiscard]] virtual bool CameraIsRotated() const = 0;

    virtual void CameraRevertRotation() = 0;

    virtual void CameraSetPivot(const moho::math::Vector2f& pivot) = 0;

    virtual void CameraZoom(float zoomDelta) = 0;

    virtual void CameraPan(const moho::math::Vector2f& panDelta) = 0;

    virtual void CameraSetOrtho(bool enabled) = 0;

    [[nodiscard]] virtual bool CameraIsOrtho() = 0;

    [[nodiscard]] virtual float LODMetric(const moho::math::Vector3f& offset) const = 0;

    virtual void SetLODScale(float scale) = 0;

    virtual void CanShake(bool canShake) = 0;

    virtual void CameraShake(const SCamShakeParams& shakeParams) = 0;

    [[nodiscard]] virtual scfa::core::FastVectorInline<WeakPtr<UserEntity>>& GetAllSoundEntitiesInFrustum() = 0;

    [[nodiscard]] virtual scfa::core::FastVectorInline<WeakPtr<UserEntity>>* GetAllUnitsInFrustum() = 0;

    [[nodiscard]] virtual scfa::core::FastVectorInline<WeakPtr<UserEntity>>* GetArmyUnitsInFrustum() = 0;

    [[nodiscard]] virtual moho::math::AxisAlignedBox3f GetViewBox() const = 0;

    [[nodiscard]] virtual moho::math::Vector3f GetTargetPosition() const = 0;

  protected:
    /**
     * `CameraImpl`'s constructor used to call this a second time as
     * `InitializeCameraBroadcasterLane`.
     */
    RCamCamera() = default;
  };

  class CameraImpl : public RCamCamera, public CScriptEvent
  {
  public:
    /**
     * Cached reflection descriptor for `CameraImpl`, lazily resolved by
     * `StaticGetClass()`/`GetClass()`.
     */
    static scfa::RType* sType;

    [[nodiscard]] static scfa::RType* StaticGetClass();

    /**
     * Overrides `CScriptEvent::GetClass` (which would otherwise report the
     * `CScriptEvent` base's own reflected type) to report `CameraImpl`'s.
     */
    [[nodiscard]] scfa::RType* GetClass() const override;

    /**
     * Builds one runtime camera instance bound to terrain-map context and
     * optional Lua state ownership.
     */
    CameraImpl(scfa::StrArg name, const STIMap& map, LuaPlus::LuaState* luaState);

    /**
     * Tears down one runtime camera in reverse construction order. Unlinks each of the three frustum/spotter inline
     * weak-vector lanes from their tracked `UserEntity` owners and releases any heap-grown storage.
     */
    ~CameraImpl() override;

    /**
     * Overrides `CScriptEvent::GetDerivedObjectRef` to pack `{this, GetClass()}` (the complete `CameraImpl` object, not
     * just the `CScriptEvent` sub-object `CScriptEvent::GetDerivedObjectRef` would report) as a reflected object.
     */
    [[nodiscard]] scfa::RRef GetDerivedObjectRef() override;

    /**
     * Advances one camera runtime for the current sim/frame delta pair. When the camera follows the game clock,
     * recomputes the frame delta from the game-time source against the last frame's recorded time.
     */
    void Frame(float interpolationAlpha, float frameSeconds);

    /**
     * Advances camera target-zoom along its log-space slew curve, optionally pivot-shifts the target focus toward the
     * screen pivot when zooming out of Location/Hermite targeting, refreshes the camera FOV.
     */
    void UpdateBasis(float interpolationAlpha, float frameSeconds);

    /**
     * Advances entity-target tracking lanes for one Frame tick. Decrements the tracked-target countdown timer
     * (`mTargetTimeLeft`) when armed and dispatches `TargetNextEntity` when it elapses.
     */
    void UpdateTargets(float interpolationAlpha, float frameSeconds);

    /**
     * Drives one active timed-move / Hermite camera transition for the current frame. Computes linear transition
     * progress from the active time source, refreshes the entity target when following.
     */
    void InterpolateBasis(float interpolationAlpha, float frameSeconds);

    /**
     * Rebuilds the embedded `GeomCamera3` view transform and projection from the current camera state: converts
     * target-zoom into an eye distance, derives near/far clip planes.
     */
    void UpdateCoords(float interpolationAlpha, float frameSeconds);

    /**
     * Periodically rebuilds the three cached "units in camera frustum" weak lists (all-entities, all-units, focus-army
     * units), gated by a frame-time accumulator.
     */
    void CacheCameraFrustumUnits(float deltaFrame);

    /**
     * Applies one acceleration mode token (`Linear`, `FastInSlowOut`,
     * `SlowInOut`) into the camera runtime acceleration lane.
     */
    void CameraSetAccType(const fa::string& accType);

    [[nodiscard]] const char* CameraGetName() const override;
    [[nodiscard]] const GeomCamera3& CameraGetView() const override;
    /**
     * Updates camera viewport origin/size lanes, rebuilds viewport row-2
     * normalization from row-1, and refreshes zoom-metric aspect scaling.
     */
    void
    CameraSetViewport(const moho::math::Vector2f& viewportOrigin, const moho::math::Vector2f& viewportSize) override;
    /**
     * Returns current camera viewport origin and viewport size lanes.
     */
    void CameraGetViewport(moho::math::Vector2f& viewportOrigin, moho::math::Vector2f& viewportSize) const override;
    /**
     * Projects one world-space point through the embedded camera view and
     * returns screen-space coordinates.
     */
    [[nodiscard]] moho::math::Vector2f Project(const moho::math::Vector3f& worldPoint) const override;
    /**
     * Builds one world-space ray from a screen-space point using the embedded
     * camera view/projection/viewport lanes.
     */
    [[nodiscard]] GeomLine3 Unproject(const moho::math::Vector2f& screenPoint) const override;
    /**
     * Unprojects one screen-space point and resolves the terrain/water surface
     * intersection point on the active map.
     */
    [[nodiscard]] moho::math::Vector3f CameraScreenToSurface(const moho::math::Vector2f& screenPoint) const override;
    /**
     * Resets runtime camera orientation/target lanes to map-centered defaults.
     */
    void CameraReset() override;
    /**
     * Stops entity tracking broadcasts when needed, resets target mode to
     * location, and clears target-time lanes.
     */
    void TargetNothing() override;
    /**
     * Targets one world-space location with optional timed transition and
     * immediate focus/FOV update when `seconds == 0`.
     */
    void TargetLocation(const moho::math::Vector3f& position, float seconds) override;
    /**
     * Targets one entity by expanding its mesh-instance interpolated AABB on the X/Z axes by `cam_EntityBoxExpand` and
     * dispatches through `TargetBox`.
     */
    void TargetEntityBox(UserEntity* entity, float seconds) override;
    /**
     * Replaces camera target weak-list from one entity weak-set, then starts
     * tracked or untracked multi-entity target behavior.
     */
    void TargetEntities(const WeakSet<UserEntity>& entities, bool trackEntities, float zoom, float seconds) override;
    /**
     * Targets one world-space AABB, derives focus/near-zoom lanes from box
     * bounds, and optionally applies immediate focus+FOV clamping.
     */
    void TargetBox(const moho::math::AxisAlignedBox3f& targetBox, float seconds) override;
    /**
     * Targets one world-space location plus heading/pitch/zoom lanes and
     * either applies the result immediately or seeds Hermite transition state.
     */
    void
    TargetManual(const moho::math::Vector3f& position, float heading, float pitch, float zoom, float seconds) override;
    /**
     * Returns current live entity target when target mode is entity/nose-cam.
     */
    [[nodiscard]] UserEntity* GetTargetEntity() const override;
    /**
     * Promotes one follow target into the active camera target list when the
     * current entity-id gate still matches.
     */
    void CameraFollow(const SCamFollowParams& followParams) override;
    /**
     * Advances active entity-target cursor to the next live weak target,
     * prunes stale weak nodes, and emits tracking stop/start notifications.
     */
    void TargetNextEntity() override;
    /**
     * Returns the world-camera offset vector used by listener metric updates.
     */
    [[nodiscard]] const moho::math::Vector3f& CameraGetOffset() const override;
    [[nodiscard]] float CameraGetTargetZoom() const override;
    [[nodiscard]] float GetMaxZoom() const override;
    /**
     * Updates one runtime multiplier that scales the max zoom limit.
     */
    void SetMaxZoomMult(float maxZoomMult) override;
    /**
     * Returns current camera zoom lane.
     */
    [[nodiscard]] float CameraGetZoom() const override;
    /**
     * Returns current camera pitch lane in radians.
     */
    [[nodiscard]] float CameraGetPitch() const override;
    /**
     * Returns current camera heading lane in radians.
     */
    [[nodiscard]] float CameraGetHeading() const override;
    /**
     * Arms rotated mode, clears revert state, and stores current pitch lane.
     */
    void CameraSetPitch(float pitchRadians) override;
    /**
     * Arms rotated mode, clears revert state, and stores current heading lane.
     */
    void CameraSetHeading(float headingRadians) override;
    /**
     * Applies heading/pitch spin deltas from one 2D input vector using
     * zoom-scaled spin speed and clamps pitch to valid camera limits.
     */
    void CameraSpin(const moho::math::Vector2f& spinDelta) override;
    /**
     * Returns whether rotated-camera mode is currently enabled.
     */
    [[nodiscard]] bool CameraIsRotated() const override;
    /**
     * Schedules a rotation revert when the camera is currently in rotated mode.
     */
    void CameraRevertRotation() override;
    /**
     * Parks the screen-space point the next zoom/spin should pivot around.
     */
    void CameraSetPivot(const moho::math::Vector2f& pivot) override;
    /**
     * Scales near-zoom exponentially from wheel/input delta and clamps it to
     * `[cam_NearZoom, GetMaxZoom()]`.
     */
    void CameraZoom(float zoomDelta) override;
    /**
     * Pans the camera target location across the ground plane by a 2D input delta, unless the UI is in non-interactive
     * (NIS) mode.
     */
    void CameraPan(const moho::math::Vector2f& panDelta) override;
    /**
     * Stores orthographic-camera mode flag lane.
     */
    void CameraSetOrtho(bool enabled) override;
    /**
     * Returns orthographic-camera mode flag lane.
     */
    [[nodiscard]] bool CameraIsOrtho() override;
    [[nodiscard]] float LODMetric(const moho::math::Vector3f& offset) const override;
    /**
     * Updates embedded camera LOD scale used by projection/unprojection lanes.
     */
    void SetLODScale(float scale) override;
    /**
     * Enables or disables camera-shake application for this camera runtime.
     */
    void CanShake(bool canShake) override;
    /**
     * Arms camera shake params when shaking is enabled and either the previous
     * shake finished or incoming shake has stronger minimum magnitude.
     */
    void CameraShake(const SCamShakeParams& shakeParams) override;
    /**
     * Returns the first of the three frustum caches `CacheCameraFrustumUnits` rebuilds -- every live entity currently
     * inside the camera view, held as weak references.
     */
    [[nodiscard]] scfa::core::FastVectorInline<WeakPtr<UserEntity>>& GetAllSoundEntitiesInFrustum() override;
    /**
     * One-line accessor returning the camera's *unfiltered* "every unit currently in frustum" weak-vector lane
     * (`mFrustumLaneB`) - as opposed to `GetArmyUnitsInFrustum()` below (slot 41).
     */
    [[nodiscard]] scfa::core::FastVectorInline<WeakPtr<UserEntity>>* GetAllUnitsInFrustum() override;
    /**
     * Returns one cached weak-vector view of focus-army units currently in
     * camera frustum.
     */
    [[nodiscard]] scfa::core::FastVectorInline<WeakPtr<UserEntity>>* GetArmyUnitsInFrustum() override;
    /**
     * Returns an axis-aligned box centered on the target location with half
     * extents derived from half of the current near-zoom lane.
     */
    [[nodiscard]] moho::math::AxisAlignedBox3f GetViewBox() const override;
    /**
     * Returns current target-position lane by value.
     */
    [[nodiscard]] moho::math::Vector3f GetTargetPosition() const override;

    /**
     * Arms camera rotation hold mode and clears any pending revert flag.
     */
    void CameraHoldRotation();

    /**
     * Re-applies manual targeting at the current target position while keeping the active heading and far-pitch lanes
     * and substituting a new zoom/seconds pair.
     */
    void SetZoom(float zoom, float seconds);

    /**
     * Targets one entity list in nose-camera mode with pitch-adjust, zoom,
     * transition seconds, and transition parameter lanes.
     */
    void
    TargetNoseCam(const WeakSet<UserEntity>& entities, float pitchAdjust, float zoom, float seconds, float transition);

    /**
     * Seeds timed-move state lanes for position/zoom/pitch/heading transition.
     */
    void TimedMoveInit(float seconds, float transitionParam);

    /**
     * Derives Hermite delta lanes for target offset/heading/pitch/zoom when
     * ease-in/out mode is disabled.
     */
    void SetupHermite();

    /**
     * Clamps target X/Z to map or playable-rect bounds using zoom-proportional
     * extents.
     */
    void ClampTargetPos();

    /**
     * Projects one heading/pitch ray from current offset and snaps focus to the
     * terrain/water surface hit when valid.
     */
    void ClampFocusPos();

    /**
     * Recomputes far-FOV from logarithmic zoom interpolation between near/far
     * camera zoom envelopes.
     */
    void CalculateFOV();

    /**
     * Stores the active runtime time-source selector in the camera runtime
     * view.
     */
    void SetTimeSource(ECamTimeSource timeSource);

    // -------------------------------------------------------------------------
    // Layout. These lanes were reached through a `CameraImpl`
    // reinterpret_cast until 2026-09-21; they are the class's own state and
    // are declared here. The `LuaObject` the old view carried is
    // `CScriptObject::mLuaObj`, inherited.
    // -------------------------------------------------------------------------

    fa::string mName{};
    STIMap* mTerrainMap = nullptr;
    GeomCamera3 mCam{};
    float mVerticalZoomMetricScale = 0.0f;
    std::uint8_t mIsOrtho = 0;
    std::uint8_t mIsRotated = 0;
    std::uint8_t mRevertRotation = 0;
    float mRevertHeadingVelocity = 0.0f;
    float mRevertPitchVelocity = 0.0f;
    float mFarFov = 0.0f;
    float mFarPitch = 0.0f;
    float mCurrentPitch = 0.0f;
    float mHeading = 0.0f;
    float mHeadingZoom = 0.0f;
    float mTargetZoom = 0.0f;
    float mNearZoom = 0.0f;
    float mZoom = 0.0f;
    moho::math::Vector3f mOffset{};
    moho::math::Vector2f mPivot{};
    float mHeadingRate = 0.0f;
    float mZoomRate = 0.0f;
    std::int32_t mTargetType = 0;
    moho::math::Vector3f mTargetLocation{};
    moho::math::AxisAlignedBox3f mTargetBox{};
    /**
     * The entities the camera is framing or following. Each node's value is a
     * `WeakPtr` pushed onto its entity's chain: `push_back`, `clear`.
     */
    fa::list<WeakPtr<UserEntity>> mTargetEntities;
    /**
     * The entity being followed; a default iterator until the first target.
     */
    fa::list<WeakPtr<UserEntity>>::iterator mActiveTarget;
    float mTargetTimeLeft = 0.0f;
    std::uint8_t mTargetTime = 0;
    std::int32_t mTimeSource = 0;
    CameraTimeSource* mTimeSources[2]{}; // System=0, Game=1
    float mLastFrameTime = 0.0f;
    std::uint8_t mEnableEaseInOut = 0;
    float mNoseCamPitchAdjust = 0.0f;
    moho::math::Vector3f mTimedMoveOffset{};
    float mTimedMoveZoom = 0.0f;
    float mTimedMoveDuration = 0.0f;
    float mTimedMoveTransitionParam = 0.0f;
    float mTimedMoveStartTime = 0.0f;
    float mTimedMovePitch = 0.0f;
    float mTimedMoveHeading = 0.0f;
    moho::math::Vector3f mHermiteOffsetStartDelta{};
    moho::math::Vector3f mHermiteOffsetEndDelta{};
    float mHermiteHeadingStartDelta = 0.0f;
    float mHermiteHeadingEndDelta = 0.0f;
    float mHermitePitchStartDelta = 0.0f;
    float mHermitePitchEndDelta = 0.0f;
    float mHermiteZoomStartDelta = 0.0f;
    float mHermiteZoomEndDelta = 0.0f;
    SCamShakeState mCamShakeParams{};
    std::uint8_t mCanShake = 0;
    std::int32_t mAccType = 0;
    float mFrustumCacheTimer = 0.0f;
    float mFrustumCacheZoomMark = 0.0f;

    /**
     * The three frustum weak-entity lanes. The constructor points each lane's
     * `mView` at its own `mInlineStorage[0]` sentinel; the destructor walks
     * each lane in reverse and detaches every still-tracked weak entity owner
     * before releasing heap-grown storage. They are plain aggregates, so the
     * compiler emits neither construction nor destruction for them and that
     * explicit wiring is real source.
     */
    scfa::core::FastVectorN<WeakPtr<UserEntity>, 40> mFrustumLaneA;
    scfa::core::FastVectorN<WeakPtr<UserEntity>, 40> mFrustumLaneB;
    scfa::core::FastVectorN<WeakPtr<UserEntity>, 40> mArmyUnitsInFrustum;
    float mMaxZoomMult = 0.0f;
  };

  template <>
  class CScrLuaMetatableFactory<CameraImpl> final : public CScrLuaObjectFactory
  {
  public:
    [[nodiscard]]
    static CScrLuaMetatableFactory& Instance();

  protected:
    LuaPlus::LuaObject Create(LuaPlus::LuaState* state) override;

  private:
    static CScrLuaMetatableFactory sInstance;
  };

  /**
   * Returns cached `CameraImpl` metatable object from Lua object-factory
   * storage.
   */
  LuaPlus::LuaObject* func_CreateLuaCameraImpl(LuaPlus::LuaObject* object, LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_GetCameraL`.
   */
  int cfunc_GetCamera(lua_State* luaContext);

  /**
   * Publishes global Lua binder metadata for `GetCamera(name)`.
   */
  CScrLuaInitForm* func_GetCamera_LuaFuncDef();

  /**
   * Resolves one camera name from Lua and pushes the camera script object or
   * nil when no camera matches.
   */
  int cfunc_GetCameraL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_CameraImplSnapToL`.
   */
  int cfunc_CameraImplSnapTo(lua_State* luaContext);

  /**
   * Publishes Lua binder metadata for `CameraImpl:SnapTo`.
   */
  CScrLuaInitForm* func_CameraImplSnapTo_LuaFuncDef();

  /**
   * Validates `Camera:SnapTo(position, orientationHPR, zoom)`, resolves Lua
   * payloads, and dispatches immediate manual camera targeting.
   */
  int cfunc_CameraImplSnapToL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CameraImplMoveToL`.
   */
  int cfunc_CameraImplMoveTo(lua_State* luaContext);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CameraImplMoveToRegionL`.
   */
  int cfunc_CameraImplMoveToRegion(lua_State* luaContext);

  /**
   * Publishes Lua binder metadata for `CameraImpl:MoveToRegion`.
   */
  CScrLuaInitForm* func_CameraImplMoveToRegion_LuaFuncDef();

  /**
   * Validates `Camera:MoveTo(region[,seconds])`, quantizes region corners to terrain grid cell centers, samples corner
   * elevations, and targets one world box transition.
   */
  int cfunc_CameraImplMoveToRegionL(LuaPlus::LuaState* state);

  /**
   * Validates `Camera:MoveTo(position, orientationHPR, zoom, seconds)`, resolves typed camera/vector payloads from Lua,
   * and dispatches the manual camera-target lane.
   */
  int cfunc_CameraImplMoveToL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CameraImplSetZoomL`.
   */
  int cfunc_CameraImplSetZoom(lua_State* luaContext);

  /**
   * Publishes Lua binder metadata for `CameraImpl:SetZoom`.
   */
  CScrLuaInitForm* func_CameraImplSetZoom_LuaFuncDef();

  /**
   * Validates `Camera:SetZoom(zoom,seconds)`, keeps current target position and heading/pitch lanes, and dispatches
   * manual camera targeting with new zoom and transition seconds.
   */
  int cfunc_CameraImplSetZoomL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CameraImplSetTargetZoomL`.
   */
  int cfunc_CameraImplSetTargetZoom(lua_State* luaContext);

  /**
   * Publishes Lua binder metadata for `CameraImpl:SetTargetZoom`.
   */
  CScrLuaInitForm* func_CameraImplSetTargetZoom_LuaFuncDef();

  /**
   * Validates `Camera:SetTargetZoom(zoom)` and updates one runtime near-zoom
   * lane directly from Lua.
   */
  int cfunc_CameraImplSetTargetZoomL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CameraImplSetMaxZoomMultL`.
   */
  int cfunc_CameraImplSetMaxZoomMult(lua_State* luaContext);

  /**
   * Publishes Lua binder metadata for `CameraImpl:SetMaxZoomMult`.
   */
  CScrLuaInitForm* func_CameraImplSetMaxZoomMult_LuaFuncDef();

  /**
   * Validates `Camera:SetMaxZoomMult(mult)` and applies one max-zoom
   * multiplier through the camera virtual lane.
   */
  int cfunc_CameraImplSetMaxZoomMultL(LuaPlus::LuaState* state);

  /**
   * Publishes Lua binder metadata for `CameraImpl:MoveTo`.
   */
  CScrLuaInitForm* func_CameraImplMoveTo_LuaFuncDef();

  /**
   * Added in our engine implementation: publishes `Camera:MoveToPosition(position, ...)`.
   */
  CScrLuaInitForm* func_CameraImplMoveToPosition_LuaFuncDef();

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_CameraImplResetL`.
   */
  int cfunc_CameraImplReset(lua_State* luaContext);

  /**
   * Validates `Camera:Reset()`, resolves one camera payload, and invokes
   * `CameraImpl::CameraReset`.
   */
  int cfunc_CameraImplResetL(LuaPlus::LuaState* state);

  /**
   * Publishes Lua binder metadata for `CameraImpl:Reset`.
   */
  CScrLuaInitForm* func_CameraImplReset_LuaFuncDef();

  /**
   * Publishes Lua binder metadata for `CameraImpl:TrackEntities`.
   */
  CScrLuaInitForm* func_CameraImplTrackEntities_LuaFuncDef();

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CameraImplTrackEntitiesL`.
   */
  int cfunc_CameraImplTrackEntities(lua_State* luaContext);

  /**
   * Validates `Camera:TrackEntities(ents,zoom,seconds)` and dispatches tracked
   * multi-entity targeting.
   */
  int cfunc_CameraImplTrackEntitiesL(LuaPlus::LuaState* state);

  /**
   * Publishes Lua binder metadata for `CameraImpl:TargetEntities`.
   */
  CScrLuaInitForm* func_CameraImplTargetEntities_LuaFuncDef();

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CameraImplTargetEntitiesL`.
   */
  int cfunc_CameraImplTargetEntities(lua_State* luaContext);

  /**
   * Validates `Camera:TargetEntities(ents,zoom,seconds)` and dispatches
   * untracked multi-entity targeting.
   */
  int cfunc_CameraImplTargetEntitiesL(LuaPlus::LuaState* state);

  /**
   * Publishes Lua binder metadata for `CameraImpl:NoseCam`.
   */
  CScrLuaInitForm* func_CameraImplNoseCam_LuaFuncDef();

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_CameraImplNoseCamL`.
   */
  int cfunc_CameraImplNoseCam(lua_State* luaContext);

  /**
   * Validates `Camera:NoseCam(ent,pitchAdjust,zoom,seconds,transition)` and
   * dispatches nose-camera targeting.
   */
  int cfunc_CameraImplNoseCamL(LuaPlus::LuaState* state);

  /**
   * Publishes Lua binder metadata for `CameraImpl:HoldRotation`.
   */
  CScrLuaInitForm* func_CameraImplHoldRotation_LuaFuncDef();

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CameraImplHoldRotationL`.
   */
  int cfunc_CameraImplHoldRotation(lua_State* luaContext);

  /**
   * Validates `Camera:HoldRotation()`, resolves one camera payload, and
   * applies hold-rotation runtime flags.
   */
  int cfunc_CameraImplHoldRotationL(LuaPlus::LuaState* state);

  /**
   * Publishes Lua binder metadata for `CameraImpl:RevertRotation`.
   */
  CScrLuaInitForm* func_CameraImplRevertRotation_LuaFuncDef();

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CameraImplRevertRotationL`.
   */
  int cfunc_CameraImplRevertRotation(lua_State* luaContext);

  /**
   * Validates `Camera:RevertRotation()`, resolves one camera payload, and
   * invokes `CameraImpl::CameraRevertRotation`.
   */
  int cfunc_CameraImplRevertRotationL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CameraImplGetMinZoomL`.
   */
  int cfunc_CameraImplGetMinZoom(lua_State* luaContext);

  /**
   * Publishes Lua binder metadata for `CameraImpl:GetMinZoom`.
   */
  CScrLuaInitForm* func_CameraImplGetMinZoom_LuaFuncDef();

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CameraImplGetZoomL`.
   */
  int cfunc_CameraImplGetZoom(lua_State* luaContext);

  /**
   * Publishes Lua binder metadata for `CameraImpl:GetZoom`.
   */
  CScrLuaInitForm* func_CameraImplGetZoom_LuaFuncDef();

  /**
   * Validates `Camera:GetZoom()`, resolves one camera payload, and pushes the
   * current target-zoom scalar.
   */
  int cfunc_CameraImplGetZoomL(LuaPlus::LuaState* state);

  /**
   * Publishes Lua binder metadata for `CameraImpl:GetFocusPosition`.
   */
  CScrLuaInitForm* func_CameraImplGetFocusPosition_LuaFuncDef();

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CameraImplSaveSettingsL`.
   */
  int cfunc_CameraImplSaveSettings(lua_State* luaContext);

  /**
   * Publishes Lua binder metadata for `CameraImpl:SaveSettings`.
   */
  CScrLuaInitForm* func_CameraImplSaveSettings_LuaFuncDef();

  /**
   * Captures one camera snapshot table (`Focus`, `Zoom`, `Pitch`, `Heading`)
   * from the current camera runtime and returns it to Lua.
   */
  int cfunc_CameraImplSaveSettingsL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CameraImplRestoreSettingsL`.
   */
  int cfunc_CameraImplRestoreSettings(lua_State* luaContext);

  /**
   * Publishes Lua binder metadata for `CameraImpl:RestoreSettings`.
   */
  CScrLuaInitForm* func_CameraImplRestoreSettings_LuaFuncDef();

  /**
   * Reads one saved camera snapshot table (`Focus`, `Zoom`, `Pitch`, `Heading`), restores manual target state
   * immediately, then clears timed targeting and reapplies rotation-revert semantics.
   */
  int cfunc_CameraImplRestoreSettingsL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CameraImplGetTargetZoomL`.
   */
  int cfunc_CameraImplGetTargetZoom(lua_State* luaContext);

  /**
   * Publishes Lua binder metadata for `CameraImpl:GetTargetZoom`.
   */
  CScrLuaInitForm* func_CameraImplGetTargetZoom_LuaFuncDef();

  /**
   * Validates `Camera:GetTargetZoom()`, resolves typed camera payload, pushes
   * current near-zoom lane, and returns one Lua result.
   */
  int cfunc_CameraImplGetTargetZoomL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CameraImplGetMaxZoomL`.
   */
  int cfunc_CameraImplGetMaxZoom(lua_State* luaContext);

  /**
   * Publishes Lua binder metadata for `CameraImpl:GetMaxZoom`.
   */
  CScrLuaInitForm* func_CameraImplGetMaxZoom_LuaFuncDef();

  /**
   * Validates `Camera:GetMaxZoom()`, resolves typed camera payload, queries
   * runtime max zoom through virtual lane, and returns one Lua result.
   */
  int cfunc_CameraImplGetMaxZoomL(LuaPlus::LuaState* state);

  /**
   * Validates `Camera:GetMinZoom()`, pushes the global near-zoom value, and
   * returns one Lua result.
   */
  int cfunc_CameraImplGetMinZoomL(LuaPlus::LuaState* state);

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CameraImplSetAccModeL`.
   */
  int cfunc_CameraImplSetAccMode(lua_State* luaContext);

  /**
   * Validates `Camera:SetAccMode(accTypeName)`, resolves typed camera payload and one string mode token from Lua, then
   * dispatches `CameraImpl::CameraSetAccType`.
   */
  int cfunc_CameraImplSetAccModeL(LuaPlus::LuaState* state);

  /**
   * Publishes Lua binder metadata for `CameraImpl:SetAccMode`.
   */
  CScrLuaInitForm* func_CameraImplSetAccMode_LuaFuncDef();

  /**
   * Unwraps raw Lua callback context and forwards to `cfunc_CameraImplSpinL`.
   */
  int cfunc_CameraImplSpin(lua_State* luaContext);

  /**
   * Reads heading/optional zoom spin rates from Lua and arms camera spin target
   * lanes for Hermite targeting.
   */
  int cfunc_CameraImplSpinL(LuaPlus::LuaState* state);

  /**
   * Publishes Lua binder metadata for `CameraImpl:Spin`.
   */
  CScrLuaInitForm* func_CameraImplSpin_LuaFuncDef();

  /**
   * Publishes Lua binder metadata for `CameraImpl:UseGameClock`.
   */
  CScrLuaInitForm* func_CameraImplUseGameClock_LuaFuncDef();

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CameraImplUseGameClockL`.
   */
  int cfunc_CameraImplUseGameClock(lua_State* luaContext);

  /**
   * Validates `Camera:UseGameClock()`, resolves one camera payload, and
   * switches camera timing to game-clock mode.
   */
  int cfunc_CameraImplUseGameClockL(LuaPlus::LuaState* state);

  /**
   * Publishes Lua binder metadata for `CameraImpl:UseSystemClock`.
   */
  CScrLuaInitForm* func_CameraImplUseSystemClock_LuaFuncDef();

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CameraImplUseSystemClockL`.
   */
  int cfunc_CameraImplUseSystemClock(lua_State* luaContext);

  /**
   * Validates `Camera:UseSystemClock()`, resolves one camera payload, and
   * switches camera timing to system-clock mode.
   */
  int cfunc_CameraImplUseSystemClockL(LuaPlus::LuaState* state);

  /**
   * Publishes Lua binder metadata for `CameraImpl:EnableEaseInOut`.
   */
  CScrLuaInitForm* func_CameraImplEnableEaseInOut_LuaFuncDef();

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CameraImplEnableEaseInOutL`.
   */
  int cfunc_CameraImplEnableEaseInOut(lua_State* luaContext);

  /**
   * Validates `Camera:EnableEaseInOut()`, resolves one camera payload, and
   * enables ease-in/out targeting behavior.
   */
  int cfunc_CameraImplEnableEaseInOutL(LuaPlus::LuaState* state);

  /**
   * Publishes Lua binder metadata for `CameraImpl:DisableEaseInOut`.
   */
  CScrLuaInitForm* func_CameraImplDisableEaseInOut_LuaFuncDef();

  /**
   * Unwraps raw Lua callback context and forwards to
   * `cfunc_CameraImplDisableEaseInOutL`.
   */
  int cfunc_CameraImplDisableEaseInOut(lua_State* luaContext);

  /**
   * Validates `Camera:DisableEaseInOut()`, resolves one camera payload, and
   * disables ease-in/out targeting behavior.
   */
  int cfunc_CameraImplDisableEaseInOutL(LuaPlus::LuaState* state);

  /**
   * Registers `camera` as the world camera by splicing its Broadcaster subobject
   * into the process-global camera-tracking-listener registry.
   */
  void func_SetWorldCamera(CameraImpl* camera);

  /**
   * Added in our engine implementation (`ui_IconRecords`): how many times any camera has rebuilt its cached in-frustum
   * lists (`CameraImpl::CacheCameraFrustumUnits`).
   */
  [[nodiscard]] std::uint64_t CAM_FrustumUnitsRebuildCount() noexcept;
} // namespace moho

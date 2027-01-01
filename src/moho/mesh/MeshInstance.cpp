// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/mesh/MeshPrivate.h"
#include "platform/NanSign.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "moho/console/CConCommand.h"
#include "moho/render/UnitWet.h"

namespace moho
{

  [[nodiscard]] float REN_GetSimDeltaSeconds();

} // namespace moho

namespace
{
  [[nodiscard]] float NanValue() noexcept
  {
    return platform::kPositiveNaN;
  }

  [[nodiscard]] bool FloatEqual(
    const float lhs,
    const float rhs
  ) noexcept
  {
    return lhs == rhs;
  }

  [[nodiscard]] bool Vec3EqualExact(
    const moho::math::Vector3f& lhs,
    const moho::math::Vector3f& rhs
  ) noexcept
  {
    return FloatEqual(lhs.x, rhs.x) && FloatEqual(lhs.y, rhs.y) && FloatEqual(lhs.z, rhs.z);
  }

  [[nodiscard]] bool QuatEqualExact(
    const moho::math::Quaternionf& lhs,
    const moho::math::Quaternionf& rhs
  ) noexcept
  {
    return FloatEqual(lhs.w, rhs.w) && FloatEqual(lhs.x, rhs.x) && FloatEqual(lhs.y, rhs.y) && FloatEqual(lhs.z, rhs.z);
  }

  [[nodiscard]] float Clamp01(
    const float value
  ) noexcept
  {
    return std::clamp(value, 0.0f, 1.0f);
  }

  /**
   * Multiplies local mesh bounds by per-axis instance scale.
   */
  [[nodiscard]] moho::math::AxisAlignedBox3f ScaleLocalMeshBounds(
    const moho::math::Vector3f& scale,
    const moho::math::AxisAlignedBox3f& localBounds
  ) noexcept
  {
    moho::math::AxisAlignedBox3f scaled{};
    scaled.Min.x = scale.x * localBounds.Min.x;
    scaled.Min.y = scale.y * localBounds.Min.y;
    scaled.Min.z = scale.z * localBounds.Min.z;
    scaled.Max.x = scale.x * localBounds.Max.x;
    scaled.Max.y = scale.y * localBounds.Max.y;
    scaled.Max.z = scale.z * localBounds.Max.z;
    return scaled;
  }

  /**
   * Merges two AABB lanes into one min/min + max/max result.
   */
  [[nodiscard]] moho::math::AxisAlignedBox3f MergeAxisAlignedBounds(
    const moho::math::AxisAlignedBox3f& first,
    const moho::math::AxisAlignedBox3f& second
  ) noexcept
  {
    moho::math::AxisAlignedBox3f merged = second;
    merged.Min.x = std::min(first.Min.x, merged.Min.x);
    merged.Min.y = std::min(first.Min.y, merged.Min.y);
    merged.Min.z = std::min(first.Min.z, merged.Min.z);
    merged.Max.x = std::max(first.Max.x, merged.Max.x);
    merged.Max.y = std::max(first.Max.y, merged.Max.y);
    merged.Max.z = std::max(first.Max.z, merged.Max.z);
    return merged;
  }

  /**
   * Builds a world-space oriented box from a quaternion + a local AABB (`[xMin, yMin, zMin, xMax, yMax, zMax]` packed
   * as 6 floats) plus the world-space position lane that follows the quaternion in memory (interpolated mesh position).
   */
  void BuildOrientedBoxFromLocalAabb(
    const moho::math::Quaternionf& orientation,
    const moho::math::Vector3f& worldPosition,
    const float xMinL,
    const float yMinL,
    const float zMinL,
    const float xMaxL,
    const float yMaxL,
    const float zMaxL,
    moho::math::Box3f& dest
  ) noexcept
  {
    moho::VAxes3 axes{orientation};

    const float halfX = (xMaxL - xMinL) * 0.5f;
    const float halfY = (yMaxL - yMinL) * 0.5f;
    const float halfZ = (zMaxL - zMinL) * 0.5f;

    const float centerLX = (xMinL + xMaxL) * 0.5f;
    const float centerLY = (yMinL + yMaxL) * 0.5f;
    const float centerLZ = (zMinL + zMaxL) * 0.5f;

    const float worldOffsetX = axes.vZ.x * centerLZ + axes.vY.x * centerLY + axes.vX.x * centerLX;
    const float worldOffsetY = axes.vZ.y * centerLZ + axes.vY.y * centerLY + axes.vX.y * centerLX;
    const float worldOffsetZ = axes.vZ.z * centerLZ + axes.vY.z * centerLY + axes.vX.z * centerLX;

    dest.Center.x = worldPosition.x + worldOffsetX;
    dest.Center.y = worldPosition.y + worldOffsetY;
    dest.Center.z = worldPosition.z + worldOffsetZ;

    dest.Axis[0] = axes.vX;
    dest.Axis[1] = axes.vY;
    dest.Axis[2] = axes.vZ;

    dest.Extent[0] = halfX;
    dest.Extent[1] = halfY;
    dest.Extent[2] = halfZ;
  }

  constexpr std::int32_t kMeshSpatialDbRoutingMask = 0x800;

  [[nodiscard]] moho::VTransform IdentityTransform() noexcept
  {
    moho::VTransform transform{};
    transform.orient_.w = 1.0f;
    transform.orient_.x = 0.0f;
    transform.orient_.y = 0.0f;
    transform.orient_.z = 0.0f;
    transform.pos_.x = 0.0f;
    transform.pos_.y = 0.0f;
    transform.pos_.z = 0.0f;
    return transform;
  }

  [[nodiscard]] std::shared_ptr<const moho::CAniSkel> ResolveInitialPoseSkeleton(
    const std::shared_ptr<moho::Mesh>& mesh,
    const bool isStaticPose
  )
  {
    if (!isStaticPose || !mesh) {
      return moho::CAniSkel::GetDefaultSkeleton();
    }

    const std::shared_ptr<moho::RScmResource> resource = mesh->GetResource(0);
    if (!resource) {
      return moho::CAniSkel::GetDefaultSkeleton();
    }

    const std::shared_ptr<const moho::CAniSkel> skeleton = resource->GetSkeleton();
    if (skeleton) {
      return skeleton;
    }

    return moho::CAniSkel::GetDefaultSkeleton();
  }

  [[nodiscard]] float ComputeSpatialDissolveCutoff(
    const std::shared_ptr<moho::Mesh>& mesh
  )
  {
    if (!mesh) {
      return -1.0f;
    }

    moho::MeshLOD* const* const begin = mesh->lods.begin();
    moho::MeshLOD* const* const end = mesh->lods.end();
    if (!begin || !end || begin == end) {
      return -1.0f;
    }

    const moho::MeshLOD* const lastLod = *(end - 1);
    if (!lastLod || lastLod->cutoff <= 0.0f) {
      return -1.0f;
    }

    // Added in our engine implementation (ren_WreckLod): the view decides by size how far a wreck is drawn.
    if (mesh->isWreck) {
      return -1.0f;
    }

    return lastLod->cutoff + moho::ren_MeshDissolve;
  }
} // namespace

namespace moho
{

  std::uint8_t MeshInstance::sFrameCounter = 0;
  float MeshInstance::sCurrentInterpolant = 0.0f;
  std::uint32_t MeshInstance::sFrameSerial = 0;

  /**
   * Advances the global mesh frame counter and snapshots the current render
   * frame interpolation value.
   */
  void MeshInstance::SetCurrentInterpolant()
  {
    ++sFrameCounter;
    ++sFrameSerial;
    sCurrentInterpolant = REN_GetSimDeltaSeconds();
  }

  MeshInstance::MeshInstance(
    const moho::math::Vector3f& scaleArg,
    SpatialDB<MeshInstance>* const spatialDbStorage,
    const std::int32_t gameTickArg,
    const std::int32_t colorArg,
    const bool isStaticPoseArg,
    const std::shared_ptr<Mesh> meshArg
  )
    : TDatListItem<MeshInstance, void>()
    , db()
    , mesh(meshArg)
    , color(colorArg)
    , meshColor(0.0f)
    , visibilityCamera(nullptr)
    , isHidden(0)
    , isReflected(1)
    , gameTick(gameTickArg)
    , uniformScale(1.0f)
    , scale(scaleArg)
    , endTransform(IdentityTransform())
    , startTransform(IdentityTransform())
    , curOrientation(1.0f, 0.0f, 0.0f, 0.0f)
    , interpolatedPosition(0.0f, 0.0f, 0.0f)
    , scroll1(0.0f, 0.0f)
    , scroll2(0.0f, 0.0f)
    , hasStanceUpdatePending(1)
    , isStaticPose(static_cast<std::uint8_t>(isStaticPoseArg ? 1 : 0))
    , isLocked(0)
    , poseStill(0)
    , startPose()
    , endPose()
    , curPose()
    , dissolve(1.0f)
    , parameters(0.0f)
    , fractionCompleteParameter(1.0f)
    , fractionHealthParameter(1.0f)
    , lifetimeParameter(0.0f)
    , auxiliaryParameter(0.0f)
    , frameCounter(0xFFu)
    , interpolationStateFresh(0)
    , currInterpolant(-1.0f)
    , sphere{}
    , xMin(NanValue())
    , yMin(NanValue())
    , zMin(NanValue())
    , xMax(NanValue())
    , yMax(NanValue())
    , zMax(NanValue())
    , box{}
    , renderMinX(NanValue())
    , renderMinY(NanValue())
    , renderMinZ(NanValue())
    , renderMaxX(NanValue())
    , renderMaxY(NanValue())
    , renderMaxZ(NanValue())
    , boundsValid(1)
  {
    sphere.Center = {NanValue(), NanValue(), NanValue()};
    sphere.Radius = NanValue();
    const std::shared_ptr<const CAniSkel> skeleton = ResolveInitialPoseSkeleton(meshArg, isStaticPoseArg);
    curPose.reset(new CAniPose(skeleton, 1.0f));

    db.Register(spatialDbStorage, this, kMeshSpatialDbRoutingMask);
    const float dissolveCutoff = ComputeSpatialDissolveCutoff(meshArg);
    db.UpdateDissolveCutoff(dissolveCutoff);
  }

  MeshInstance::~MeshInstance()
  {
    FarTrees::Get().Remove(*this);
    UnitWet::Get().Remove(*this);
    // The rest is member destruction, `db` (its inlined `if (mDb)` unregister),
    // then the TDatListItem base's unlink.
  }

  std::shared_ptr<Mesh> MeshInstance::GetMesh() const
  {
    return mesh;
  }

  /**
   * Stores one per-instance hidden/cull visibility flag.
   */
  void MeshInstance::Cull(
    const bool hidden
  )
  {
    isHidden = hidden ? 1u : 0u;
  }

  /**
   * Stores one per-instance render scale vector.
   */
  void MeshInstance::SetScale(
    const moho::math::Vector3f& scaleArg
  )
  {
    scale = scaleArg;
    FarTrees::Changed(*this);
  }

  /**
   * Stores one packed per-instance color value.
   */
  void MeshInstance::SetColor(
    const std::uint32_t colorArg
  )
  {
    color = static_cast<std::int32_t>(colorArg);
    FarTrees::Changed(*this);
  }

  /**
   * Resets mesh LOD batch handles for this instance when a mesh owner exists.
   */
  void MeshInstance::ResetBatches()
  {
    Mesh* const meshObject = mesh.get();
    if (meshObject != nullptr) {
      meshObject->ResetBatches();
    }
  }

  /**
   * Clamps and stores dissolve value in `[0.0f, 1.0f]`.
   */
  void MeshInstance::SetDissolve(
    const float dissolveAmount
  )
  {
    float clampedValue = 1.0f;
    if (dissolveAmount < 1.0f) {
      clampedValue = dissolveAmount;
    }

    if (clampedValue < 0.0f) {
      dissolve = 0.0f;
      return;
    }
    dissolve = clampedValue;
  }

  /**
   * Applies start/end stance transforms, flags interpolation refresh, and
   * marks stance/bounds state dirty when transform data changed.
   */
  void MeshInstance::SetStance(
    const VTransform& startTransformArg,
    const VTransform& endTransformArg
  )
  {
    if (ApplyStance(startTransformArg, endTransformArg)) {
      RepublishStanceBounds();
    }
  }

  bool MeshInstance::ApplyStance(
    const VTransform& startTransformArg,
    const VTransform& endTransformArg
  )
  {
    const bool changed = !Vec3EqualExact(endTransform.pos_, endTransformArg.pos_) ||
      !QuatEqualExact(endTransform.orient_, endTransformArg.orient_) ||
      !Vec3EqualExact(startTransform.pos_, startTransformArg.pos_) ||
      !QuatEqualExact(startTransform.orient_, startTransformArg.orient_);
    if (!changed) {
      hasStanceUpdatePending = 0;
      return false;
    }

    hasStanceUpdatePending = 1;
    endTransform = endTransformArg;
    startTransform = startTransformArg;
    FarTrees::Changed(*this);
    frameCounter = sFrameCounter;
    currInterpolant = -1.0f;
    boundsValid = 1;
    stancesSinceDrawn = static_cast<std::uint8_t>(std::min(stancesSinceDrawn + 1, 0xFF));
    return true;
  }

  void MeshInstance::RepublishStanceBounds()
  {
    db.UpdateBounds(GetSweptAlignedBox());
  }

  /**
   * Freezes the mesh at the end pose of its stance and invalidates interpolation on unlock.
   */
  void MeshInstance::LockPose(
    const bool lockPose
  )
  {
    const std::uint8_t lockValue = lockPose ? 1u : 0u;
    if (isLocked == lockValue) {
      return;
    }

    isLocked = lockValue;
    if (lockPose) {
      // UpdateInterpolatedFields leaves curPose alone while locked, and a mesh made or last drawn before this sync
      // holds no pose of this place yet. endPose is only read: the simulation's animation actor can still own it.
      if (curPose && endPose) {
        curPose->CopyPose(endPose.get(), false);
      }
    } else {
      frameCounter = sFrameCounter;
      currInterpolant = -1.0f;
      poseStill = 0;
    }
  }

  /**
   * Applies the static-pose stance lane used by UserEntity updates, including
   * pose-handle assignment and optional transform/bounds refresh.
   */
  void MeshInstance::SetStance(
    const VTransform& startTransformArg,
    const VTransform& endTransformArg,
    const bool forceRefresh,
    std::shared_ptr<CAniPose> startPoseArg,
    std::shared_ptr<CAniPose> endPoseArg
  )
  {
    // Republish the swept bounds into this instance's spatial-db entry
    // (GetSweptAlignedBox, then UpdateBounds on `db`).
    // Without it the entry keeps the NaN box the ctor gave it,
    // `MeshRenderer::Batch`'s CollectAllInVolume never matches the instance,
    // and the mesh is never drawn at all.
    if (ApplyStance(startTransformArg, endTransformArg, forceRefresh, startPoseArg, endPoseArg)) {
      RepublishStanceBounds();
    }
  }

  bool MeshInstance::ApplyStance(
    const VTransform& startTransformArg,
    const VTransform& endTransformArg,
    const bool forceRefresh,
    const std::shared_ptr<CAniPose>& startPoseArg,
    const std::shared_ptr<CAniPose>& endPoseArg
  )
  {
    if (isStaticPose == 0) {
      return ApplyStance(startTransformArg, endTransformArg);
    }

    // Added in our engine implementation: two armies that remember the same building share its mesh, which stays locked
    // when the view changes from one to the other. Each saw the building last in a pose of its own.
    const bool otherMemory = isLocked != 0u && endPoseArg != nullptr && endPoseArg != endPose;
    startPose = startPoseArg;
    endPose = endPoseArg;
    if (otherMemory && curPose) {
      curPose->CopyPose(endPose.get(), false);
    }

    frameCounter = sFrameCounter;
    currInterpolant = -1.0f;
    hasStanceUpdatePending = 1;
    poseStill = 0;

    const bool changed = !Vec3EqualExact(endTransform.pos_, endTransformArg.pos_) ||
      !QuatEqualExact(endTransform.orient_, endTransformArg.orient_) ||
      !Vec3EqualExact(startTransform.pos_, startTransformArg.pos_) ||
      !QuatEqualExact(startTransform.orient_, startTransformArg.orient_);
    if (!changed && !forceRefresh) {
      return false;
    }

    endTransform = endTransformArg;
    startTransform = startTransformArg;
    boundsValid = 1;
    stancesSinceDrawn = static_cast<std::uint8_t>(std::min(stancesSinceDrawn + 1, 0xFF));
    return true;
  }

  bool ren_MeshPoseStill = true;
  namespace
  {
    TConVar<bool> gTConVar_ren_MeshPoseStill(
      "ren_MeshPoseStill",
      "A unit's pose is blended once while its start and end poses match (1, the default), or each frame (0). Read "
      "when a "
      "pose is blended.",
      &ren_MeshPoseStill
    );

    /**
     * Whether blending the two poses gives the same result at any interpolant.
     */
    [[nodiscard]] bool PosesMatch(
      const CAniPose& first,
      const CAniPose& second,
      const std::int32_t bones
    )
    {
      if (&first == &second) {
        return true;
      }
      if (
        first.mMaxOffset != second.mMaxOffset ||
        std::memcmp(&first.mLocalTransform, &second.mLocalTransform, sizeof(VTransform)) != 0
      ) {
        return false;
      }
      const std::int32_t count = std::min({
        static_cast<std::int32_t>(first.mBones.end() - first.mBones.begin()),
        static_cast<std::int32_t>(second.mBones.end() - second.mBones.begin()),
        bones,
      });
      for (std::int32_t index = 0; index < count; ++index) {
        const CAniPoseBone& a = first.mBones.begin()[index];
        const CAniPoseBone& b = second.mBones.begin()[index];
        if (
          a.mCompositeIsLocal != b.mCompositeIsLocal || a.mVisible != b.mVisible ||
          std::memcmp(&a.mLocalTransform, &b.mLocalTransform, sizeof(VTransform)) != 0
        ) {
          return false;
        }
      }
      return true;
    }
  } // namespace

  /**
   * Recomputes interpolated transform fields for the current global interpolant. When a stance update is pending.
   */
  void MeshInstance::UpdateInterpolatedFields()
  {
    // SetStance resets currInterpolant to -1.0f but leaves frameCounter/
    // interpolationStateFresh untouched, so the second half is what lets a
    // fresh stance be picked up even on a call where sCurrentInterpolant
    // already happens to equal that reset sentinel.
    if (sCurrentInterpolant == currInterpolant || (frameCounter == sFrameCounter && interpolationStateFresh != 0u)) {
      return;
    }

    float interpolation = uniformScale * sCurrentInterpolant;
    currInterpolant = sCurrentInterpolant;
    interpolationStateFresh = 1;
    interpolation = Clamp01(interpolation);

    const bool placedBefore = placedFrame != 0u;
    const bool newFrame = placedFrame != sFrameSerial;
    if (newFrame) {
      lastOrientation = curOrientation;
      lastPosition = interpolatedPosition;
      lastFrame = placedFrame;
      placedFrame = sFrameSerial;
    }

    const moho::math::Vector3f startPos = startTransform.pos_;
    const moho::math::Vector3f endPos = endTransform.pos_;
    interpolatedPosition.x = endPos.x + (startPos.x - endPos.x) * interpolation;
    interpolatedPosition.y = endPos.y + (startPos.y - endPos.y) * interpolation;
    interpolatedPosition.z = endPos.z + (startPos.z - endPos.z) * interpolation;

    moho::math::Quaternionf blendedOrientation{};
    QuatLERP(&startTransform.orient_, &endTransform.orient_, &blendedOrientation, interpolation);
    curOrientation = blendedOrientation;
    if (!placedBefore) {
      lastOrientation = curOrientation;
      lastPosition = interpolatedPosition;
    }

    if (hasStanceUpdatePending == 0) {
      return;
    }

    // Guarded anyway, matching GetSweptAlignedBox's own established pattern in
    // this class.
    const std::shared_ptr<RScmResource> resource = mesh ? mesh->GetResource(0) : std::shared_ptr<RScmResource>{};
    if (!resource) {
      return;
    }

    // Re-blend the skinned pose from start/end at the current interpolant so
    // `curPose` - which HardwareMeshBatch::FillBatch reads directly to fill
    // the GPU skinning palette (FillInstanceBonePalettes) - tracks the
    // instance's live animation state. Only static-pose (real unit)
    // instances that are not locked carry start/end pose handles (see
    // MeshInstance::SetStance's pose-carrying overload).
    //
    // Changed in our engine implementation (ren_MeshPoseStill): a unit that stands still gets two matching poses
    // from the sim, and blending those gives the same pose every frame. One blend per stance is enough, which also
    // keeps the bones' composite transforms from being rebuilt. The sim never writes a pose it has published.
    // Added in our engine implementation, server mode: a server session's client gets no poses until the pose lane
    // (plan WP8.3), so a unit's start and end pose can be null; it keeps the pose it has.
    if (
      isStaticPose != 0u && isLocked == 0u && (poseStill == 0u || !ren_MeshPoseStill) && startPose && endPose && curPose
    ) {
      const std::int32_t skinBoneCount = static_cast<std::int32_t>(resource->mFile->mSkinBoneCount);
      curPose->InterpolatePose(interpolation, startPose.get(), endPose.get(), skinBoneCount);
      poseStill = (ren_MeshPoseStill && PosesMatch(*startPose, *endPose, skinBoneCount)) ? 1u : 0u;
    }

    float maxScale = scale.x;
    if (scale.y > maxScale) {
      maxScale = scale.y;
    }
    if (scale.z > maxScale) {
      maxScale = scale.z;
    }

    float radius = maxScale * resource->mSize * 0.5f;
    const float maxOffset = curPose->mMaxOffset;
    if (maxOffset > radius) {
      radius = maxOffset;
    }
    // curPose->mMaxOffset starts at -infinity (CAniPose's ctor default) and is
    // only ever raised by InterpolatePose, so this really tests "has a pose
    // blend ever actually run for this instance".
    const bool maxOffsetUnset = maxOffset <= scfa::nInf;

    sphere.Center = interpolatedPosition;
    if (!maxOffsetUnset) {
      sphere.Center.y += maxOffset;
    }
    sphere.Radius = radius;

    // Rebuild the world oriented box (and its derived AABB) from the mesh
    // resource's own local bounds scaled by the instance, not by recentering
    // whatever xMin..zMax happened to hold before, matching
    // MeshInstance::GetSweptAlignedBox's already-correct pattern.
    const moho::math::AxisAlignedBox3f scaledLocalBounds = ScaleLocalMeshBounds(scale, resource->mBounds);
    BuildOrientedBoxFromLocalAabb(
      curOrientation,
      interpolatedPosition,
      scaledLocalBounds.Min.x,
      scaledLocalBounds.Min.y,
      scaledLocalBounds.Min.z,
      scaledLocalBounds.Max.x,
      scaledLocalBounds.Max.y,
      scaledLocalBounds.Max.z,
      box
    );

    moho::math::AxisAlignedBox3f fromOrientedBox{};
    fromOrientedBox = moho::AxisAlignedBoundsFromBox(box);
    xMin = fromOrientedBox.Min.x;
    yMin = fromOrientedBox.Min.y;
    zMin = fromOrientedBox.Min.z;
    xMax = fromOrientedBox.Max.x;
    yMax = fromOrientedBox.Max.y;
    zMax = fromOrientedBox.Max.z;
    stancesSinceDrawn = 0;
  }

  /**
   * Refreshes interpolation state and copies current interpolated position.
   */
  moho::math::Vector3f MeshInstance::GetInterpolatedPos() const
  {
    MeshInstance& self = *const_cast<MeshInstance*>(this);
    self.UpdateInterpolatedFields();
    return self.interpolatedPosition;
  }

  /**
   * Refreshes the skeleton-debug pose and returns it as an additional shared reference.
   */
  std::shared_ptr<CAniPose> MeshInstance::ComputeDebugPose()
  {
    if (isStaticPose == 0u || isLocked != 0u) {
      return std::shared_ptr<CAniPose>{};
    }

    const std::shared_ptr<RScmResource> resource = mesh->GetResource(0);
    const std::int32_t boneCount = static_cast<std::int32_t>(resource->mFile->mBoneTotalCount);

    curPose->InterpolatePose(currInterpolant, startPose.get(), endPose.get(), boneCount);
    return curPose;
  }

  /**
   * Returns cached swept AABB lanes; when stale, rebuilds sweep from start/end
   * stance OBBs using scaled mesh-resource bounds.
   */
  moho::math::AxisAlignedBox3f MeshInstance::GetSweptAlignedBox() const
  {
    MeshInstance& self = *const_cast<MeshInstance*>(this);
    if (self.boundsValid != 0u) {
      const std::shared_ptr<RScmResource> resource =
        self.mesh ? self.mesh->GetResource(0) : std::shared_ptr<RScmResource>{};
      if (resource) {
        const moho::math::AxisAlignedBox3f scaledLocalBounds = ScaleLocalMeshBounds(self.scale, resource->mBounds);

        moho::math::Box3f endOriented{};
        BuildOrientedBoxFromLocalAabb(
          self.endTransform.orient_,
          self.endTransform.pos_,
          scaledLocalBounds.Min.x,
          scaledLocalBounds.Min.y,
          scaledLocalBounds.Min.z,
          scaledLocalBounds.Max.x,
          scaledLocalBounds.Max.y,
          scaledLocalBounds.Max.z,
          endOriented
        );

        moho::math::Box3f startOriented{};
        BuildOrientedBoxFromLocalAabb(
          self.startTransform.orient_,
          self.startTransform.pos_,
          scaledLocalBounds.Min.x,
          scaledLocalBounds.Min.y,
          scaledLocalBounds.Min.z,
          scaledLocalBounds.Max.x,
          scaledLocalBounds.Max.y,
          scaledLocalBounds.Max.z,
          startOriented
        );

        moho::math::AxisAlignedBox3f endBounds{};
        endBounds = moho::AxisAlignedBoundsFromBox(endOriented);

        moho::math::AxisAlignedBox3f startBounds{};
        startBounds = moho::AxisAlignedBoundsFromBox(startOriented);

        const moho::math::AxisAlignedBox3f sweptBounds = MergeAxisAlignedBounds(endBounds, startBounds);
        self.renderMinX = sweptBounds.Min.x;
        self.renderMinY = sweptBounds.Min.y;
        self.renderMinZ = sweptBounds.Min.z;
        self.renderMaxX = sweptBounds.Max.x;
        self.renderMaxY = sweptBounds.Max.y;
        self.renderMaxZ = sweptBounds.Max.z;
      }

      self.boundsValid = 0u;
    }

    moho::math::AxisAlignedBox3f result{};
    result.Min.x = self.renderMinX;
    result.Min.y = self.renderMinY;
    result.Min.z = self.renderMinZ;
    result.Max.x = self.renderMaxX;
    result.Max.y = self.renderMaxY;
    result.Max.z = self.renderMaxZ;
    return result;
  }

  moho::math::AxisAlignedBox3f MeshInstance::GetSweptAndDrawnBox() const
  {
    const moho::math::AxisAlignedBox3f swept = GetSweptAlignedBox();
    const moho::math::AxisAlignedBox3f drawn{{xMin, yMin, zMin}, {xMax, yMax, zMax}};
    const auto finite = [](const moho::math::AxisAlignedBox3f& bounds) {
      return std::isfinite(bounds.Min.x) && std::isfinite(bounds.Min.y) && std::isfinite(bounds.Min.z) &&
        std::isfinite(bounds.Max.x) && std::isfinite(bounds.Max.y) && std::isfinite(bounds.Max.z);
    };
    // A box many stances old (not drawn: off screen, a replay's fast-forward) isn't what the screen shows, and one
    // never built holds NaN.
    if (stancesSinceDrawn > kDrawnBoxStances || !finite(drawn) || !finite(swept)) {
      return swept;
    }
    return MergeAxisAlignedBounds(swept, drawn);
  }
} // namespace moho

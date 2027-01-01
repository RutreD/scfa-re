// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ui/SelectionDragger.h"
#include "platform/NanSign.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <memory>
#include <vector>

#include "scfa/core/containers/FastVector.h"
#include "scfa/core/utils/Logging.h"
#include "moho/collision/CGeomSolid3.h"
#include "moho/entity/UserEntity.h"
#include "moho/mesh/Mesh.h"
#include "moho/misc/ID3DDeviceResources.h"
#include "moho/render/CWldTerrainDecal.h"
#include "moho/render/CWldTerrainDecalTYPETypeInfo.h"
#include "moho/render/SelectionBracketRenderer.h"
#include "moho/render/camera/CameraImpl.h"
#include "moho/render/d3d/CD3DDevice.h"
#include "moho/render/d3d/CD3DPrimBatcher.h"
#include "moho/render/textures/CD3DBatchTexture.h"
#include "moho/entity/Entity.h"
#include "moho/math/QuaternionMath.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/sim/COGrid.h"
#include "moho/sim/CWldSession.h"
#include "moho/sim/PlannedFactoryProxy.h"
#include "moho/terrain/splat/CWldSplat.h"
#include "moho/ui/UiGameEvents.h"
#include "moho/ui/UiPlacement.h"
#include "moho/unit/core/IUnit.h"
#include "moho/unit/core/UserUnit.h"
#include "platform/touch/Numbers.h"

namespace
{
  /**
   * Screen-space distance (in pixels) the cursor has to travel before a press
   * stops being a click and latches into a rubber-band selection.
   */
  constexpr float kSelectionDragStretchThresholdPixels = 4.0f;

  /**
   * Half-thickness (in pixels) of each of the four rubber-band border bars, so
   * the drawn frame is two pixels wide.
   */
  constexpr float kSelectionRectBorderHalfWidthPixels = 1.0f;

  /**
   * Translucent black fill of the rubber-band rectangle.
   */
  constexpr std::uint32_t kSelectionRectFillColor = 0x30000000u;

  /**
   * Near-opaque white frame around the rubber-band rectangle.
   */
  constexpr std::uint32_t kSelectionRectBorderColor = 0xA0FFFFFFu;

  /**
   * Per-vertex modulator for every rubber-band quad: the batcher takes the
   * bound solid-colour texture unmodified.
   */
  constexpr std::uint32_t kSelectionRectVertexColor = 0xFFFFFFFFu;

  /**
   * Emits one axis-aligned screen-space rectangle as a single prim-batcher quad. Every `DrawQuad` inside
   * `SelectionDragger2D::Render` builds its four corners in the same order.
   */
  void DrawSelectionRectQuad(
    moho::CD3DPrimBatcher& batcher,
    const float x0,
    const float y0,
    const float x1,
    const float y1
  )
  {
    batcher.DrawQuad(
      moho::Vector3f(x0, y0, 0.0f),
      moho::Vector3f(x1, y0, 0.0f),
      moho::Vector3f(x1, y1, 0.0f),
      moho::Vector3f(x0, y1, 0.0f),
      kSelectionRectVertexColor
    );
  }

  /**
   * Added in our engine implementation (issue #480): the closed line of Griff Enhanced's lasso, in the look of the
   * box's frame. Each side is a quad with its corners in DrawSelectionRectQuad's order.
   */
  void DrawLasso(
    moho::CD3DPrimBatcher& batcher,
    const moho::griff::lasso::Line& line
  )
  {
    batcher.SetTexture(moho::CD3DBatchTexture::FromSolidColor(kSelectionRectBorderColor));
    const std::vector<moho::griff::lasso::Point>& points = line.Points();
    const float halfWidth = kSelectionRectBorderHalfWidthPixels / moho::UI_PicturePixelAsDrawn();
    for (std::size_t at = 0; at < points.size(); ++at) {
      const moho::griff::lasso::Point& from = points[at];
      const moho::griff::lasso::Point& to = points[(at + 1) % points.size()];
      const float length = static_cast<float>(platform::touch::Hypot(to.x - from.x, to.y - from.y));
      if (length <= 0) {
        continue;
      }
      const float acrossX = -(to.y - from.y) / length * halfWidth;
      const float acrossY = (to.x - from.x) / length * halfWidth;
      batcher.DrawQuad(
        moho::Vector3f(from.x + acrossX, from.y + acrossY, 0.0f),
        moho::Vector3f(to.x + acrossX, to.y + acrossY, 0.0f),
        moho::Vector3f(to.x - acrossX, to.y - acrossY, 0.0f),
        moho::Vector3f(from.x - acrossX, from.y - acrossY, 0.0f),
        kSelectionRectVertexColor
      );
    }
  }

  /**
   * Added in our engine implementation (issue #480): whether the lasso goes around this unit, by the place of its
   * strategic icon: the middle of its body, or a building's feet.
   */
  [[nodiscard]] bool LassoTakes(
    const moho::griff::lasso::Line& line,
    const moho::UserEntity& entity,
    const moho::SelectionDragger& dragger
  )
  {
    moho::math::Vector3f place = entity.GetInterpolatedPosition(dragger.mSess->mTimeSinceLastTick);
    if (const moho::REntityBlueprint* const blueprint = entity.mParams.mBlueprint; blueprint != nullptr) {
      place.y += moho::StrategicIconLift(entity, *blueprint);
    }
    const moho::math::Vector2f screen = dragger.mCam->CameraGetView().Project(place);
    return line.GoesAround(screen.x, screen.y);
  }

  [[nodiscard]] float InvalidSelectionScreenCoord() noexcept
  {
    static bool initialized = false;
    static float invalidCoord = 0.0f;
    if (!initialized) {
      initialized = true;
      invalidCoord = platform::kPositiveNaN;
    }
    return invalidCoord;
  }

  /**
   * Removes dragged weak-set entries that the owning world session cannot select, while preserving the cheat override
   * path handled by `CWldSession::CanSelectUnit`.
   */
  void PruneDraggedSelectionToSelectableUnits(
    moho::WeakSet<moho::UserEntity>& selection,
    moho::CWldSession& session
  )
  {
    for (auto it = selection.begin(); it != selection.end();) {
      // Added in our engine implementation (`ui_FactoryPreOrders`): a box never takes a planned
      // factory; a click does.
      moho::UserEntity* const entity = *it;
      if (session.CanSelectUnit(entity) && !moho::PlannedFactoryManager::IsPlannedProxyUnit(entity->IsUserUnit())) {
        ++it;
      } else {
        it = selection.Erase(it);
      }
    }
  }

  /**
   * How many live entries of `set` `other` also holds: `other.Find` per entry, counted when the result is not `other`'s
   * head. Its only caller is `DragRelease`'s shift arm, which compares the count with the dragged set's size.
   */
  [[nodiscard]] std::size_t CountEntitiesAlsoIn(
    const moho::WeakSet<moho::UserEntity>& set,
    const moho::WeakSet<moho::UserEntity>& other
  )
  {
    std::size_t count = 0;
    for (moho::UserEntity* const entity : set) {
      if (other.Find(entity) != other.end()) {
        ++count;
      }
    }
    return count;
  }

  /**
   * Texture shared by the 3D dragger's two highlight decals, and also the
   * name bound into each decal's slot-0 name lane.
   *
   * inside `SelectionDragger3D::SetTextures` - twice as the `GetTexture` path
   * and twice as the `SetName` payload.
   */
  constexpr const char* kSelectionHighlightDecalTexturePath = "/textures/ui/common/game/selection/selection.dds";

  /**
   * Creates one terrain highlight decal of the requested type through the decal manager, binds it into `decalSlot`, and
   * forces it into the always-visible state the dragger needs: unrestricted fidelity.
   */
  void CreateHighlightDecal(
    moho::IDecalManager& decalManager,
    moho::WeakPtr<moho::CWldTerrainDecal>& decalSlot,
    const moho::EWldTerrainDecalType decalType
  )
  {
    decalSlot.Set(decalManager.LoadDecal(nullptr));

    decalSlot.GetObjectPtr()->mFidelity = 0;
    decalSlot.GetObjectPtr()->mType = decalType;
    decalSlot.GetObjectPtr()->SetName(kSelectionHighlightDecalTexturePath, 0);
    decalSlot.GetObjectPtr()->mNearCutoff = 0.0f;
    decalSlot.GetObjectPtr()->mCutoffLOD = std::numeric_limits<float>::max();
    decalSlot.GetObjectPtr()->mEntry.UpdateDissolveCutoff(std::numeric_limits<float>::max());
    decalSlot.GetObjectPtr()->EnableFlatOptimization(false);
  }

  /**
   * Points one highlight decal at the current drag box: horizontal scale from the heading-aligned drag delta (vertical
   * scale pinned to 1.0), origin at the drag anchor, and a pure yaw rotation matching the camera.
   */
  void ApplyHighlightDecalTransform(
    moho::WeakPtr<moho::CWldTerrainDecal>& decalSlot,
    const moho::math::Vector3f& alignedDragExtent,
    const moho::math::Vector3f& anchorPosition,
    const float headingRotation
  )
  {
    moho::CWldTerrainDecal* const decal = decalSlot.GetObjectPtr();

    decal->mScale.x = alignedDragExtent.x;
    decal->mScale.y = 1.0f;
    decal->mScale.z = alignedDragExtent.z;

    decal->mPosition.x = anchorPosition.x;
    decal->mPosition.y = anchorPosition.y;
    decal->mPosition.z = anchorPosition.z;

    decal->mOrientation.x = 0.0f;
    decal->mOrientation.y = headingRotation;
    decal->mOrientation.z = 0.0f;

    decal->Update();
  }
  /**
   * Added in our engine implementation (`ui_FactoryPreOrders`): a click that is not a drag selects the
   * planned factory under the cursor (with shift, adds or removes it).
   */
  [[nodiscard]] bool SelectPlannedFactoryUnderClick(
    moho::CWldSession& session,
    moho::CameraImpl* const camera,
    const moho::SMauiEventData& eventData
  )
  {
    auto& planned = moho::PlannedFactoryManager::Get();
    if (!moho::IsFactoryPreOrdersEnabled() || planned.GetCount() == 0u) {
      return false;
    }
    moho::UserEntity* const hovered = session.GetHoveredUserEntity();
    moho::UserUnit* const hoveredUnit = hovered != nullptr ? hovered->IsUserUnit() : nullptr;
    if (hoveredUnit != nullptr && !moho::PlannedFactoryManager::IsPlannedProxyUnit(hoveredUnit)) {
      return false;
    }

    moho::PlannedUnitProxy* hit = planned.FindByUserUnit(hoveredUnit);
    if (hit == nullptr && camera != nullptr) {
      const moho::MouseInfo& cursor = session.GetCursorInfo();
      const bool hasGround = cursor.mHitValid != 0;
      const moho::Vector3f ground{cursor.mMouseWorldPos.x, cursor.mMouseWorldPos.y, cursor.mMouseWorldPos.z};
      hit = planned.PickAt(
        camera->CameraGetView(),
        hasGround ? &ground : nullptr,
        static_cast<float>(eventData.mMousePos.x),
        static_cast<float>(eventData.mMousePos.y),
        40.0f
      );
    }
    if (hit == nullptr || hit->mUserUnit == nullptr) {
      return false;
    }

    moho::PlannedFactoryManager::SelectByClick(session, *hit, (eventData.mModifiers & moho::MEM_Shift) != 0u);
    return true;
  }
} // namespace

namespace moho
{
  /**
   * Initializes session/camera lanes, captures drag-start screen coordinates from
   * `CWldSession::mCursorInfo.mMouseScreenPos`.
   */
  SelectionDragger::SelectionDragger(
    CameraImpl* const camera,
    CWldSession* const session
  )
    : mSess(session)
    , mCam(camera)
    , mX0(0.0f)
    , mY0(0.0f)
    , mPos(Invalid<moho::math::Vector3f>())
  {
    if (session == nullptr) {
      return;
    }

    if (session->mCursorInfo.mHitValid != 0u) {
      mPos = session->mCursorInfo.mMouseWorldPos;
    }

    mX0 = session->mCursorInfo.mMouseScreenPos.x;
    mY0 = session->mCursorInfo.mMouseScreenPos.y;
  }

  /**
   * Nothing of its own. Kept out-of-line so the address annotation has a
   * definition to sit on.
   */
  SelectionDragger::~SelectionDragger() = default;

  /**
   * Runs dragger cleanup and conditionally frees this object when bit 0 of
   * `deleteFlags` is set.
   */
  SelectionDragger* SelectionDragger::DeleteWithFlag(
    const std::uint8_t deleteFlags
  ) noexcept
  {
    this->~SelectionDragger();
    if ((deleteFlags & 1u) != 0u) {
      ::operator delete(this);
    }
    return this;
  }

  std::vector<std::uint32_t> CargoHologramsInSolid(
    const CGeomSolid3& solid
  )
  {
    std::vector<std::uint32_t> entityIds;
    if (!ui_TransportPreOrders) {
      return entityIds;
    }
    for (const auto& [entityId, hologramPosition] : UserUnit::GetAllSelectionBracketPositionOverrides()) {
      // A unit-sized sphere at the hologram, so a box edge through its middle still takes it.
      if (solid.Intersects(moho::math::Sphere3f(hologramPosition, 1.0f))) {
        entityIds.push_back(entityId);
      }
    }
    std::sort(entityIds.begin(), entityIds.end());
    return entityIds;
  }

  namespace
  {
    /**
     * Added in our engine implementation (`ui_TransportPreOrders`): adds to `out` the focus army's
     * living carried units whose drop hologram lies in `solid`.
     */
    void AddCargoHologramUnits(
      const CGeomSolid3& solid,
      CWldSession& session,
      WeakSet<UserEntity>& out
    )
    {
      for (const std::uint32_t entityId : CargoHologramsInSolid(solid)) {
        UserEntity* const entity = session.LookupEntityId(static_cast<EntId>(entityId));
        if (
          entity != nullptr && entity->IsUserUnit() != nullptr && entity->mVariableData.mIsDead == 0 &&
          entity->mArmy == session.GetFocusUserArmy() &&
          UserUnit::IsAttachmentParentRef(entity->mVariableData.mAttachmentParentRef)
        ) {
          (void)out.Add(entity);
          UserUnit::MarkCargoPicked(entityId);
        }
      }
    }
  } // namespace

  /**
   * Forwards the release event through this dragger's own `DragMove`. If the dragger never produced an active drag,
   * releases the plain click-selection path instead.
   */
  void SelectionDragger::DragRelease(
    const SMauiEventData* const eventData
  )
  {
    DragMove(eventData);

    if (!HasActiveSelectionDrag()) {
      if (SelectPlannedFactoryUnderClick(*mSess, mCam, *eventData)) {
        return;
      }
      mSess->ReleaseDrag(eventData->mModifiers);
      return;
    }

    WeakSet<UserEntity> draggedSelection;
    CollectSelectionDraggerEntities(draggedSelection, *this);

    if ((eventData->mModifiers & MEM_Shift) != 0u) {
      // Added in our engine implementation (`ui_TransportPreOrders`): a box that takes no unit takes
      // the cargo whose drop hologram it covers. A box with units in it - transports included. A lasso takes units
      // alone.
      if (draggedSelection.Empty() && Lasso() == nullptr) {
        AddCargoHologramUnits(BuildSelectionSolid(), *mSess, draggedSelection);
      }

      WeakSet<UserEntity> currentSelection(mSess->GetSelection());

      // Every dragged entity was already selected -- a shift band-box over an
      // existing selection deselects it.
      if (CountEntitiesAlsoIn(draggedSelection, currentSelection) >= draggedSelection.Size()) {
        WeakSet<UserEntity> keptSelection;
        for (UserEntity* const entity : currentSelection) {
          if (draggedSelection.Find(entity) == draggedSelection.end()) {
            (void)keptSelection.Add(entity);
          }
        }
        mSess->SetSelection(keptSelection);
      } else {
        // At least one dragged entity was new: select the union.
        draggedSelection.Add(currentSelection.begin(), currentSelection.end());
        UI_FilterBoxSelection(mSess->mState, draggedSelection); // Added in our engine implementation
        mSess->SetSelection(draggedSelection);
      }
    } else {
      // No modifier: group intersected entities into per-priority buckets and
      // select the first non-empty one. Buckets are indexed 1-based (bucket 0
      // is never used), so `priorityBuckets[i]` holds priority `i + 1`; a new
      // bucket is a copy of an empty set.
      fa::vector<WeakSet<UserEntity>> priorityBuckets;
      const CGeomSolid3 selectionSolid = BuildSelectionSolid();

      for (UserEntity* const entity : draggedSelection) {
        UserUnit* const unit = entity->IsUserUnit();
        if (unit == nullptr) {
          continue;
        }

        const IUnit* const unitBridge = GetIUnitBridge(unit);
        // Skip stationary entities that are actively mid-upgrade.
        if (!unitBridge->IsMobile() && unitBridge->IsUnitState(UNITSTATE_BeingUpgraded)) {
          continue;
        }

        MeshInstance* const meshInstance = unit->mMeshInstance;
        if (meshInstance == nullptr) {
          continue;
        }

        meshInstance->UpdateInterpolatedFields();
        moho::math::Box3f scoredBox = meshInstance->box;

        const RUnitBlueprint* const blueprint = unitBridge->GetBlueprint();
        scoredBox.Extent[1] *= blueprint->mSelectionMeshScaleX;
        scoredBox.Extent[2] *= blueprint->mSelectionMeshScaleY;
        scoredBox.Extent[0] *= blueprint->mSelectionMeshScaleZ;

        if (selectionSolid.Intersects(scoredBox)) {
          const bool forceLowPriority =
            unit->mVariableData.mIsBeingBuilt == 1u && unit->IsInCategory(fa::string("LOWSELECTPRIO", 13u));
          const std::int32_t priority = forceLowPriority ? 6 : blueprint->General.SelectionPriority;
          const std::uint32_t bucketIndex = (priority > 1) ? static_cast<std::uint32_t>(priority) : 1u;

          if (priorityBuckets.size() < bucketIndex) {
            priorityBuckets.resize(bucketIndex);
          }
          (void)priorityBuckets[bucketIndex - 1u].Add(unit);
        }
      }

      WeakSet<UserEntity> resultSelection;
      for (const WeakSet<UserEntity>& bucket : priorityBuckets) {
        if (!bucket.Empty()) {
          resultSelection.Add(bucket.begin(), bucket.end());
          break;
        }
      }

      // Added in our engine implementation (`ui_TransportPreOrders`): see the
      // shift branch above.
      if (resultSelection.Empty() && Lasso() == nullptr) {
        AddCargoHologramUnits(selectionSolid, *mSess, resultSelection);
      }

      UI_FilterBoxSelection(mSess->mState, resultSelection); // Added in our engine implementation
      mSess->SetSelection(resultSelection);
    }
  }

  /**
   * Scalar-deleting-destructor variant.
   */
  SelectionDragger2D* SelectionDragger2D::DeleteWithFlag(
    const std::uint8_t deleteFlags
  ) noexcept
  {
    this->~SelectionDragger2D();
    if ((deleteFlags & 1u) != 0u) {
      ::operator delete(this);
    }
    return this;
  }

  /**
   * Initializes 2D dragger endpoint lanes from the shared invalid-screen
   * sentinel and clears stretch activity state.
   */
  SelectionDragger2D::SelectionDragger2D(
    CameraImpl* const camera,
    CWldSession* const session
  )
    : SelectionDragger(camera, session)
    , mStretch(0)
    , mX1(InvalidSelectionScreenCoord())
    , mY1(InvalidSelectionScreenCoord())
  {
    if (const float leastWidth = griff::lasso::gLeastWidth.load(); leastWidth > 0) {
      mLine = std::make_unique<griff::lasso::Line>(leastWidth);
      mLine->Add(mX0, mY0);
      if (const moho::math::Vector3f start = mCam->CameraScreenToSurface({mX0, mY0}); IsValidVector3f(start)) {
        mPlaces.push_back(start);
        mSeenBy = mCam->CameraGetView().viewProjection;
      }
    }
  }

  /**
   * Derived-destructor body for `SelectionDragger2D`. The base `~SelectionDragger()` chains automatically afterwards to
   * unlink the intrusive selection-link list and restore the IMauiDragger base vtable.
   */
  SelectionDragger2D::~SelectionDragger2D()
  {
    sSelectionBrackets.Clear();
  }

  void SelectionDragger2D::FollowCamera()
  {
    // A press that is still a click stays on the glass: under a camera that moves it would become a drag.
    if (mPlaces.empty() || !HasActiveSelectionDrag()) {
      return;
    }
    const GeomCamera3& view = mCam->CameraGetView();
    if (std::memcmp(&view.viewProjection, &mSeenBy, sizeof(mSeenBy)) == 0) {
      return;
    }
    mSeenBy = view.viewProjection;
    // The finger's last place, which was on the screen a frame ago.
    const moho::math::Vector3f last = mPlaces.back();
    const float lastDistance = griff::lasso::DistanceFromPlane(view.viewProjection, last);
    mLine->Clear();
    for (const moho::math::Vector3f& place : mPlaces) {
      const float part =
        griff::lasso::SeenPart(lastDistance, griff::lasso::DistanceFromPlane(view.viewProjection, place));
      const moho::math::Vector2f screen = view.Project(last + ((place - last) * part));
      mLine->Add(screen.x, screen.y);
    }
    mX0 = mLine->Points().front().x;
    mY0 = mLine->Points().front().y;
  }

  /**
   * Stores the event's cursor position as the drag-end corner, latches `mStretch` once the straight-line drag distance
   * passes the click threshold.
   */
  void SelectionDragger2D::DragMove(
    const SMauiEventData* const eventData
  )
  {
    FollowCamera();
    mX1 = eventData->mMousePos.x;
    mY1 = eventData->mMousePos.y;
    if (mLine != nullptr) {
      mLine->Add(mX1, mY1);
    }
    if (!mPlaces.empty()) {
      if (const moho::math::Vector3f place = mCam->CameraScreenToSurface({mX1, mY1}); IsValidVector3f(place)) {
        mPlaces.push_back(place);
      }
    }

    const float dragX = mX0 - mX1;
    const float dragY = mY0 - mY1;
    const bool stretchedPastClick = std::sqrt((dragX * dragX) + (dragY * dragY)) > kSelectionDragStretchThresholdPixels;
    // Latching `or`, not an assignment: once a drag has stretched it stays
    // stretched even if the cursor returns to the press point.
    mStretch = static_cast<std::uint8_t>(mStretch | (stretchedPastClick ? 1u : 0u));

    WeakSet<UserEntity> draggedSelection;
    CollectSelectionDraggerEntities(draggedSelection, *this);

    // Drop last frame's brackets, then add everything the drag covers.
    sSelectionBrackets.Clear();
    for (UserEntity* const entity : draggedSelection) {
      (void)sSelectionBrackets.Add(entity);
    }
  }

  /**
   * Draws the rubber-band rectangle. Nothing is emitted until the drag has stretched past the click threshold.
   * Otherwise the drag endpoints are canonicalized into a screen rectangle, one translucent black quad fills it.
   */
  void SelectionDragger2D::Render(
    CD3DPrimBatcher* const batcher
  )
  {
    if (!HasActiveSelectionDrag()) {
      return;
    }
    FollowCamera();
    if (const griff::lasso::Line* const lasso = Lasso(); lasso != nullptr) {
      DrawLasso(*batcher, *lasso);
      return;
    }

    // Screen space: y grows downward, so the smaller y is the top edge.
    const float left = std::min(mX1, mX0);
    const float right = std::max(mX1, mX0);
    const float top = std::min(mY1, mY0);
    const float bottom = std::max(mY1, mY0);

    batcher->SetTexture(CD3DBatchTexture::FromSolidColor(kSelectionRectFillColor));
    DrawSelectionRectQuad(*batcher, left, bottom, right, top);

    // Changed in our engine implementation: as thin in a picture that is enlarged to its window (InterfaceInWindow).
    const float edge = kSelectionRectBorderHalfWidthPixels / UI_PicturePixelAsDrawn();
    batcher->SetTexture(CD3DBatchTexture::FromSolidColor(kSelectionRectBorderColor));
    DrawSelectionRectQuad(*batcher, left - edge, top + edge, right + edge, top - edge);
    DrawSelectionRectQuad(*batcher, left - edge, bottom + edge, right + edge, bottom - edge);
    DrawSelectionRectQuad(*batcher, left - edge, bottom - edge, left + edge, top + edge);
    DrawSelectionRectQuad(*batcher, right - edge, bottom - edge, right + edge, top + edge);
  }

  /**
   * Canonicalizes drag endpoints into a min/max screen rectangle and unprojects that rectangle into a world-space solid
   * through the active camera.
   */
  CGeomSolid3 SelectionDragger2D::BuildSelectionSolid() const
  {
    scfa::Rect2f screenRect{};
    screenRect.x0 = std::min(mX0, mX1);
    screenRect.x1 = std::max(mX0, mX1);
    screenRect.z0 = std::min(mY0, mY1);
    screenRect.z1 = std::max(mY0, mY1);
    if (const griff::lasso::Line* const lasso = Lasso(); lasso != nullptr) {
      // The box around the lasso, of whose units CollectSelectionDraggerEntities leaves those it goes around.
      const griff::lasso::Bounds& bounds = lasso->Box();
      screenRect = {.x0 = bounds.left, .z0 = bounds.top, .x1 = bounds.right, .z1 = bounds.bottom};
    }
    return mCam->CameraGetView().Unproject(screenRect);
  }

  /**
   * Returns whether the dragger has stretched beyond the click threshold and
   * should produce a selection volume.
   */
  bool SelectionDragger2D::HasActiveSelectionDrag() const
  {
    return mStretch != 0u;
  }

  const griff::lasso::Line* SelectionDragger2D::Lasso() const
  {
    return mLine != nullptr && mLine->Loops() ? mLine.get() : nullptr;
  }

  /**
   * Chains the `SelectionDragger` base constructor, installs this class's own vtable.
   */
  SelectionDragger3D::SelectionDragger3D(
    CameraImpl* const camera,
    CWldSession* const session
  )
    : SelectionDragger(camera, session)
    , mStretch(0)
    , mDragEndPos(Invalid<moho::math::Vector3f>())
    , mAlbedoDecal()
    , mWaterAlbedoDecal()
    , mHighlightTexture()
    , mDecalManager(session->mWldMap->mTerrainRes->GetDecalManager())
  {}

  /**
   * Derived-destructor body for the 3D selection dragger. Hands each live highlight decal back to the cached decal
   * manager.
   */
  SelectionDragger3D::~SelectionDragger3D()
  {
    auto* const decalManager = static_cast<CDecalManager*>(mDecalManager);

    if (CWldTerrainDecal* const albedoDecal = mAlbedoDecal.GetObjectPtr()) {
      decalManager->DestroyDecal(albedoDecal);
    }

    if (CWldTerrainDecal* const waterAlbedoDecal = mWaterAlbedoDecal.GetObjectPtr()) {
      decalManager->DestroyDecal(waterAlbedoDecal);
    }

    sSelectionBrackets.Clear();
  }

  /**
   * Scalar-deleting-destructor variant for `SelectionDragger3D` - delegates to the destructor chain and conditionally
   * releases the object's heap storage when bit 0 of `deleteFlags` is set.
   */
  SelectionDragger3D* SelectionDragger3D::DeleteWithFlag(
    const std::uint8_t deleteFlags
  ) noexcept
  {
    this->~SelectionDragger3D();
    if ((deleteFlags & 1u) != 0u) {
      ::operator delete(this);
    }
    return this;
  }

  /**
   * One pointer-drag step of the volumetric dragger. Latches `mStretch` once the cursor has travelled past the click
   * threshold, then unprojects the cursor onto the terrain surface.
   */
  void SelectionDragger3D::DragMove(
    const SMauiEventData* const eventData
  )
  {
    const float cursorX = eventData->mMousePos.x;
    const float cursorY = eventData->mMousePos.y;

    const float dragX = cursorX - mX0;
    const float dragY = cursorY - mY0;
    const bool stretchedPastClick = std::sqrt((dragX * dragX) + (dragY * dragY)) > kSelectionDragStretchThresholdPixels;
    // Latching `or`, not an assignment: once a drag has stretched it stays
    // stretched even if the cursor comes back.
    mStretch = static_cast<std::uint8_t>(mStretch | (stretchedPastClick ? 1u : 0u));

    moho::math::Vector2f cursorPoint{};
    cursorPoint.x = cursorX;
    cursorPoint.y = cursorY;

    const moho::math::Vector3f surfacePoint = mCam->CameraScreenToSurface(cursorPoint);
    if (!IsValidVector3f(surfacePoint)) {
      return;
    }

    if (!IsValidVector3f(mPos)) {
      // First surface-valid sample of this drag: anchor it and stop.
      mPos.x = surfacePoint.x;
      mPos.y = surfacePoint.y;
      mPos.z = surfacePoint.z;
      return;
    }

    mDragEndPos.x = surfacePoint.x;
    mDragEndPos.y = surfacePoint.y;
    mDragEndPos.z = surfacePoint.z;

    SetTextures();

    // The decals are yaw-rotated *against* the camera, and the drag delta is
    // rotated into that same frame, so the box stays screen-aligned however the
    // camera is turned. `BuildSelectionSolid` reaches the same frame from the
    // other direction - it orients by `+heading` and rotates the delta by the
    // conjugate.
    const float headingRotation = -mCam->CameraGetHeading();

    moho::math::Vector3f worldDelta{};
    worldDelta.x = mDragEndPos.x - mPos.x;
    worldDelta.y = mDragEndPos.y - mPos.y;
    worldDelta.z = mDragEndPos.z - mPos.z;

    const moho::math::Quaternionf headingOrientation = COORDS_Orient(headingRotation, 0.0f);

    moho::math::Vector3f alignedDragExtent{};
    MultQuadVec(&alignedDragExtent, &worldDelta, &headingOrientation);

    ApplyHighlightDecalTransform(mAlbedoDecal, alignedDragExtent, mPos, headingRotation);
    ApplyHighlightDecalTransform(mWaterAlbedoDecal, alignedDragExtent, mPos, headingRotation);

    WeakSet<UserEntity> draggedSelection;
    CollectSelectionDraggerEntities(draggedSelection, *this);

    ClearSelectionBrackets();
    for (UserEntity* const entity : draggedSelection) {
      (void)sSelectionBrackets.Add(entity);
    }
  }

  /**
   * Lazily brings up this dragger's two terrain highlight decals. Returns immediately once `mAlbedoDecal` resolves to a
   * live decal, so the per-motion `DragMove` call only ever builds them once.
   */
  void SelectionDragger3D::SetTextures()
  {
    // Load the weak slot, apply its `-4` downcast, and bail when the result is
    // non-null. `mAlbedoDecal` and `mWaterAlbedoDecal` are always created
    // together, so testing the first covers both.
    if (mAlbedoDecal.GetObjectPtr() != nullptr) {
      return;
    }

    ID3DDeviceResources::TextureResourceHandle highlightTexture;
    D3D_GetDevice()->GetResources()->GetTexture(highlightTexture, kSelectionHighlightDecalTexturePath, nullptr, true);
    mHighlightTexture = highlightTexture;

    // `mDecalManager` is the `IDecalManager*` the terrain resource handed out.
    // Both are declared on the interface, so they dispatch through it directly.
    IDecalManager& decalManager = *mDecalManager;

    CreateHighlightDecal(decalManager, mAlbedoDecal, WldTerrainDecalType_Albedo);
    CreateHighlightDecal(decalManager, mWaterAlbedoDecal, WldTerrainDecalType_WaterAlbedo);

    // Water first, then land: each call moves its decal to index 0, so issuing
    // them in this order leaves the land decal frontmost.
    decalManager.MoveDecalToFront(mWaterAlbedoDecal.GetObjectPtr());
    decalManager.MoveDecalToFront(mAlbedoDecal.GetObjectPtr());
  }

  /**
   * Empty override - the 3D dragger draws its highlight through terrain decals
   * updated by `DragMove`, not through the shared prim batcher.
   */
  void SelectionDragger3D::Render(
    CD3DPrimBatcher*
  )
  {}

  /**
   * Builds one oriented world-space box between the inherited `mPos` (the drag anchor, latched once by `DragMove`) and
   * `mDragEndPos` (the endpoint `DragMove` rewrites on every later sample): orients a 3x3 frame from the active.
   */
  CGeomSolid3 SelectionDragger3D::BuildSelectionSolid() const
  {
    const moho::math::Quaternionf headingOrientation = COORDS_Orient(mCam->CameraGetHeading(), 0.0f);

    // Scalar-first conjugate: keep `.w`, negate `.x/.y/.z`.
    moho::math::Quaternionf inverseHeadingOrientation{};
    inverseHeadingOrientation.w = headingOrientation.w;
    inverseHeadingOrientation.x = -0.0f - headingOrientation.x;
    inverseHeadingOrientation.y = -0.0f - headingOrientation.y;
    inverseHeadingOrientation.z = -0.0f - headingOrientation.z;

    moho::math::Vector3f worldDelta{};
    worldDelta.x = mDragEndPos.x - mPos.x;
    worldDelta.y = mDragEndPos.y - mPos.y;
    worldDelta.z = mDragEndPos.z - mPos.z;

    moho::math::Vector3f localDelta{};
    MultQuadVec(&localDelta, &worldDelta, &inverseHeadingOrientation);

    moho::math::Box3f box{};
    box.Center.x = (mDragEndPos.x + mPos.x) * 0.5f;
    box.Center.y = (mDragEndPos.y + mPos.y) * 0.5f;
    box.Center.z = (mDragEndPos.z + mPos.z) * 0.5f;
    QuatToMatrix(&headingOrientation, box.Axis);
    box.Extent[0] = std::fabs(localDelta.x * 0.5f);
    box.Extent[1] = std::numeric_limits<float>::max();
    box.Extent[2] = std::fabs(localDelta.z * 0.5f);

    return CGeomSolid3(box);
  }

  /**
   * Returns whether the drag latched active (`mStretch`) and the current
   * cursor world position is valid.
   */
  bool SelectionDragger3D::HasActiveSelectionDrag() const
  {
    return mStretch != 0u && IsValidVector3f(mPos);
  }

  /**
   * Builds a temporary drag volume, gathers unit entities from the session spatial DB, imports them into
   * `outSelection`, and prunes anything the session is not allowed to select.
   */
  void CollectSelectionDraggerEntities(
    WeakSet<UserEntity>& outSelection,
    SelectionDragger& dragger
  )
  {
    if (!dragger.HasActiveSelectionDrag()) {
      return;
    }

    CGeomSolid3 selectionSolid = dragger.BuildSelectionSolid();
    // Heap-backed: `CollectInVolume` takes the base `scfa::fastvector<T>&`,
    // whose grow path frees `start_` without an `originalVec_` test. See the
    // note in CWldSession::DoBeat.
    scfa::fastvector<UserEntity*> collectedEntities;

    auto* const spatialDb = dragger.mSess->GetEntitySpatialDbStorage();
    (void)spatialDb->CollectInVolume(collectedEntities, ENTITYTYPE_Unit, &selectionSolid);

    if (const griff::lasso::Line* const lasso = dragger.Lasso(); lasso != nullptr) {
      for (UserEntity* const entity : collectedEntities) {
        if (LassoTakes(*lasso, *entity, dragger)) {
          (void)outSelection.Add(entity);
        }
      }
    } else {
      outSelection.Add(collectedEntities.begin(), collectedEntities.end());
    }
    PruneDraggedSelectionToSelectableUnits(outSelection, *dragger.mSess);
  }
} // namespace moho

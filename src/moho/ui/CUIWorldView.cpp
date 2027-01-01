// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ui/UiRuntimeTypes.h"
#include "scfa/gal/RenderProfiler.h"

#include <cmath>
#include <cstdint>

#include "scfa/core/containers/Rect2.h"
#include "scfa/core/reflection/Reflection.h"
#include "moho/containers/SCoordsVec2.h"
#include "moho/ui/GriffSkirts.h"
#include "moho/ui/EMauiKeyCodeTypeInfo.h"
#include "legacy/containers/List.h"
#include "moho/math/Segment3.h"
#include "moho/math/GeomQueries.h"
#include "moho/mesh/Mesh.h"
#include "moho/render/ProjectileArcRenderer.h"
#include "moho/render/camera/CameraImpl.h"
#include "moho/render/camera/GeomCamera3.h"
#include "moho/render/d3d/CD3DPrimBatcher.h"
#include "moho/render/textures/CD3DBatchTexture.h"
#include "moho/resource/blueprints/RMeshBlueprint.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/sim/CWldMap.h"
#include "moho/sim/CWldSession.h"
#include "moho/command/CommandManager.h"
#include "moho/command/CommandIssueHelper.h"
#include "moho/entity/REntityBlueprintTypeInfo.h"
#include "moho/sim/STIMap.h"
#include "moho/unit/core/UserUnit.h"

namespace moho
{

  /**
   * Draws every world-space overlay this view owns for one frame, strategic icons, projectile icons and arcs, mesh
   * previews, command splats, the economy readout, and finally the command graph through slot 2.
   */
  void CUIWorldView::Render(
    CD3DPrimBatcher* const batcher,
    const int gameTick,
    const float tickFraction,
    const float frameSeconds
  )
  {
    if (!mCameraRotationActive && !cam_Free) {
      if (mEnableResourceRendering) {
        GeomCamera3* const resourceView = const_cast<GeomCamera3*>(&mCamera->CameraGetView());
        if (UI_RenResources) {
          mWldSession->RenderResources(resourceView, batcher);
        }
      }

      // (An earlier pass recorded this dispatch as side-effect-only.)
      mWldSession->RenderStrategicIcons(mCamera.get(), batcher, tickFraction, IsMiniMap());
    }

    {
      const scfa::gal::RenderProfileScope profileProjectileIcons("ProjectileIcons"); // FAF instrumentation
      mWldSession->RenderProjectileIcons(mCamera.get(), batcher, tickFraction, frameSeconds);
    }

    if (UI_RenProjectileArcs) {
      const scfa::gal::RenderProfileScope profileProjectileArcs("ProjectileArcs"); // FAF instrumentation
      RenderProjectileArcs(mWldSession, const_cast<GeomCamera3*>(&mCamera->CameraGetView()), batcher, tickFraction);
    }

    (void)mCamera->CameraGetView();
    mWldSession->RenderMeshPreviews();

    const scfa::gal::RenderProfileScope profileCommandOverlays("CommandOverlays"); // FAF instrumentation
    mWldSession->DrawCommandSplats(const_cast<GeomCamera3*>(&mCamera->CameraGetView()), batcher);

    mWldSession->DrawEconomyOverlay(mCamera.get(), batcher, tickFraction);

    RenderCommandGraph(batcher, gameTick, tickFraction, frameSeconds);

    RenderWorldShapes(batcher);
  }

  /**
   * Per-frame pre-render hook: re-runs the build-drag preview so the ghost meshes under the cursor track this frame's
   * command mode and drag endpoints. Minimap views have no build drag, so they skip it.
   */
  void CUIWorldView::Func1()
  {
    if (mIsMiniMap) {
      return;
    }

    mBuildDrag.UpdateDragPreview();
  }

  /**
   * Returns the camera this view renders through.
   */
  CameraImpl* CUIWorldView::GetCamera()
  {
    return mCamera.get();
  }

  /**
   * Forwards to the camera's view payload.
   */
  GeomCamera3* CUIWorldView::GetCameraView()
  {
    return const_cast<GeomCamera3*>(&mCamera->CameraGetView());
  }

  /**
   * Forwards to the camera's positional offset lane.
   */
  moho::math::Vector3f* CUIWorldView::GetCameraOffset()
  {
    return const_cast<moho::math::Vector3f*>(&mCamera->CameraGetOffset());
  }

  float CUIWorldView::CameraGetTargetZoom()
  {
    return mCamera->CameraGetTargetZoom();
  }

  float CUIWorldView::GetMaxZoom()
  {
    return mCamera->GetMaxZoom();
  }

  float CUIWorldView::CameraGetZoom()
  {
    return mCamera->CameraGetZoom();
  }

  bool CUIWorldView::IsMiniMap()
  {
    return mIsMiniMap;
  }

  /**
   * Stores the orthographic toggle and mirrors it onto the camera. Going
   * orthographic disables camera shake; leaving it re-enables shake.
   */
  void CUIWorldView::SetOrthographic(
    const bool orthographicEnabled
  )
  {
    mOrthographic = orthographicEnabled;

    if (!mCamera) {
      return;
    }

    mCamera->CameraSetOrtho(orthographicEnabled);
    mCamera->CanShake(!orthographicEnabled);
  }

  /**
   * Returns the stored orthographic toggle, so an orthographic view reports
   * "can shake".
   */
  bool CUIWorldView::CanShake()
  {
    return mOrthographic;
  }

  /**
   * Ramer-Douglas-Peucker simplification of one path span. Finds the sampled point lying furthest from the straight
   * line between `first` and `last`.
   */
  void SimplifyPathSpan(
    const fa::vector<moho::math::Vector3f>& points,
    const std::int32_t first,
    const std::int32_t last,
    fa::list<moho::math::Vector3f>& simplified,
    const fa::list<moho::math::Vector3f>::iterator insertBefore,
    const float tolerance
  )
  {
    const moho::math::Segment3f span = moho::math::MakeSegment3fFromEndpoints(points[first], points[last]);

    std::int32_t farthest = -1;
    float farthestDistance = 0.0f;
    for (std::int32_t index = first + 1; index < last; ++index) {
      const float distance = moho::math::DistanceVector3Segment3(points[index], span);
      if (distance > farthestDistance) {
        farthestDistance = distance;
        farthest = index;
      }
    }

    if (farthestDistance <= tolerance) {
      return;
    }

    const fa::list<moho::math::Vector3f>::iterator inserted = simplified.insert(insertBefore, points[farthest]);
    SimplifyPathSpan(points, first, farthest, simplified, inserted, tolerance);
    SimplifyPathSpan(points, farthest, last, simplified, insertBefore, tolerance);
  }

  /**
   * Picks the unit a path preview should be drawn for: the deepest one in the selection, measured by its blueprint's Z
   * size.
   */
  UserUnit* PickPathPreviewSubject(
    WeakSet<UserEntity>& selection
  )
  {
    UserUnit* subject = nullptr;
    float deepest = 0.0f;

    for (UserEntity* const entity : selection) {
      if (UserUnit* const unit = entity->IsUserUnit(); unit != nullptr) {
        const RUnitBlueprint* const blueprint = unit->GetBlueprint();
        if (
          blueprint != nullptr && blueprint->Physics.ResolvedFootprint != nullptr && !unit->IsBeingBuilt() &&
          blueprint->mSizeZ > deepest
        ) {
          deepest = blueprint->mSizeZ;
          subject = unit;
        }
      }
    }

    return subject;
  }

  /**
   * Structure-skirt adjacency test used by the build-drag adjacency-bonus highlighter: true when rectangle `a`'s
   * footprint touches or overlaps rectangle `b`'s along either axis.
   */
  [[nodiscard]] bool AreSkirtsAdjacent(
    const scfa::Rect2f& a,
    const scfa::Rect2f& b
  ) noexcept
  {
    if (std::fabs(a.x0 - b.x1) < 1.0f || std::fabs(a.x1 - b.x0) < 1.0f) {
      return (a.z0 >= b.z0 && b.z1 >= a.z1) || (b.z0 >= a.z0 && a.z1 >= b.z1);
    }

    const float zFront = std::fabs(a.z0 - b.z1);
    const float zBack = std::fabs(a.z1 - b.z0);
    return ((zFront >= 0.0f && zFront < 1.0f) || (zBack >= 0.0f && zBack < 1.0f)) &&
      ((a.x0 >= b.x0 && b.x1 >= a.x1) || (b.x0 >= a.x0 && a.x1 >= b.x1));
  }

  /**
   * Draws every mobile unit in the camera frustum with a translucent skirt outline (0xD800D800).
   */
  void DrawBuildDragAdjacencyHighlights(
    CBuildDragPreview& buildDrag,
    CD3DPrimBatcher* const batcher,
    CameraImpl* const camera
  )
  {
    constexpr std::uint32_t kDefaultSkirtColor = 0xD800D800u;
    constexpr std::uint32_t kAdjacentSkirtColor = 0xFF00FF00u;

    (void)batcher->Setup("TAlphaBlendLinearSampleNoDepth");
    batcher->SetViewProjMatrix(camera->CameraGetView());
    batcher->SetTexture(CD3DBatchTexture::FromSolidColor(0xFFFFFFFFu));

    if (buildDrag.mMeshes.size() != buildDrag.mBlueprints.size()) {
      return;
    }

    CHeightField* const heightField = buildDrag.mSession->mWldMap->mTerrainRes->GetHeightField();
    const std::size_t previewCount = buildDrag.mMeshes.size();

    for (const WeakPtr<UserEntity>& weakRef : *camera->GetArmyUnitsInFrustum()) {
      UserEntity* const entity = weakRef.GetObjectPtr();
      if (entity == nullptr) {
        continue;
      }

      UserUnit* const unit = entity->IsUserUnit();
      if (unit == nullptr) {
        continue;
      }

      IUnit* const iunit = GetIUnitBridge(unit);
      if (iunit->IsDead() || iunit->DestroyQueued()) {
        continue;
      }

      const RUnitBlueprint* const unitBlueprint = iunit->GetBlueprint();
      if (unitBlueprint == nullptr || unitBlueprint->IsMobile()) { // null: a server game's unit the client can't name
        continue;
      }

      const moho::math::Vector3f& unitPosition = iunit->GetPosition();
      if (
        camera->CameraGetView().viewport.ProjectViewportDepthRow1(unitPosition) >=
        buildDrag.mActiveBuildMesh->mIconFadeInZoom
      ) {
        continue;
      }

      std::uint32_t color = kDefaultSkirtColor;
      for (std::size_t i = 0; i < previewCount; ++i) {
        MeshInstance* const previewMesh = buildDrag.mMeshes[i].get();
        if (previewMesh->color != static_cast<std::int32_t>(kDefaultSkirtColor)) {
          continue;
        }

        const moho::math::Vector3f previewPos = previewMesh->GetInterpolatedPos();
        const scfa::Rect2f previewSkirt =
          buildDrag.mBlueprints[i]->GetSkirtRect(SCoordsVec2{previewPos.x, previewPos.z});
        scfa::Rect2f unitSkirt{};
        (void)unit->GetSkirt(&unitSkirt);

        if (AreSkirtsAdjacent(previewSkirt, unitSkirt) && unit->DoOnDetectAdjacencyBonusFor(buildDrag.mBlueprints[i])) {
          color = kAdjacentSkirtColor;
          previewMesh->color = static_cast<std::int32_t>(kAdjacentSkirtColor);
          break;
        }
      }

      DrawUnitSkirt(
        heightField,
        iunit->GetBlueprint(),
        camera->CameraGetView(),
        iunit->GetPosition(),
        buildDrag.mSession,
        batcher,
        color
      );
    }

    for (std::size_t i = 0; i < buildDrag.mMeshes.size(); ++i) {
      MeshInstance* const previewMesh = buildDrag.mMeshes[i].get();
      previewMesh->UpdateInterpolatedFields();
      DrawUnitSkirt(
        heightField,
        buildDrag.mBlueprints[i],
        camera->CameraGetView(),
        previewMesh->interpolatedPosition,
        buildDrag.mSession,
        batcher,
        static_cast<std::uint32_t>(previewMesh->color)
      );
    }

    batcher->Flush();
  }

  /**
   * Added in our engine implementation (issue #480, docs/playing/TOUCH_CONTROLS.md "The draft"): what FAF's build mode
   * draws while it is armed, for the touch scheme Griff's draft (griff::skirts::gDraft), which ends that mode.
   */
  void DrawDraftSkirts(
    CameraImpl* const camera,
    CWldSession* const session,
    CD3DPrimBatcher* const batcher
  )
  {
    griff::skirts::Draft draft;
    if (griff::skirts::gDraft == nullptr || !griff::skirts::gDraft(draft) || draft.mesh == nullptr) {
      return;
    }

    const GeomCamera3& view = camera->CameraGetView();
    if (!MAUI_KeyIsDown(MKEY_SHIFT)) {
      DrawAllUnitSkirts(batcher, session, view);
    }

    (void)batcher->Setup("TAlphaBlendLinearSampleNoDepth");
    batcher->SetViewProjMatrix(view);
    batcher->SetTexture(CD3DBatchTexture::FromSolidColor(0xFFFFFFFFu));

    CHeightField* const heightField = session->mWldMap->mTerrainRes->GetHeightField();
    for (const WeakPtr<UserEntity>& weakRef : *camera->GetArmyUnitsInFrustum()) {
      UserEntity* const entity = weakRef.GetObjectPtr();
      UserUnit* const unit = entity != nullptr ? entity->IsUserUnit() : nullptr;
      if (unit == nullptr) {
        continue;
      }

      IUnit* const iunit = GetIUnitBridge(unit);
      const RUnitBlueprint* const unitBlueprint = iunit->GetBlueprint(); // null as in DrawBuildDragAdjacencyHighlights
      if (iunit->IsDead() || iunit->DestroyQueued() || unitBlueprint == nullptr || unitBlueprint->IsMobile()) {
        continue;
      }

      const moho::math::Vector3f& unitPosition = iunit->GetPosition();
      if (view.viewport.ProjectViewportDepthRow1(unitPosition) >= draft.mesh->mIconFadeInZoom) {
        continue;
      }

      scfa::Rect2f unitSkirt{};
      (void)unit->GetSkirt(&unitSkirt);
      const std::uint32_t color =
        griff::skirts::Light(draft.buildings, [unit, &unitSkirt](const griff::skirts::Building& building) {
        return AreSkirtsAdjacent(building.blueprint->GetSkirtRect(SCoordsVec2{building.x, building.z}), unitSkirt) &&
          unit->DoOnDetectAdjacencyBonusFor(building.blueprint);
      });

      DrawUnitSkirt(heightField, iunit->GetBlueprint(), view, unitPosition, session, batcher, color);
    }

    for (const griff::skirts::Building& building : draft.buildings) {
      DrawUnitSkirt(
        heightField,
        building.blueprint,
        view,
        moho::math::Vector3f{building.x, building.y, building.z},
        session,
        batcher,
        building.color
      );
    }

    batcher->Flush();
  }

  /**
   * The build-drag overlay pass, called once per frame from `CUIWorldView::RenderCommandGraph` regardless of whether
   * the command graph itself is showing.
   */
  void DrawCommandGraph(
    CameraImpl* const camera,
    CBuildDragPreview& buildDrag,
    CD3DPrimBatcher* const batcher
  )
  {
    // Held for the whole pass and released on the way out.
    const std::shared_ptr<UICommandGraph> graph = buildDrag.mSession->GetCommandGraph(false);
    const bool graphActive = static_cast<bool>(graph);

    if (buildDrag.mQueuedGhostsHidden != graphActive) {
      buildDrag.mQueuedGhostsHidden = graphActive;
      for (auto& [cmdId, mesh] : buildDrag.mPreviewPositions) {
        mesh->isHidden = buildDrag.mQueuedGhostsHidden;
      }
    }

    if (buildDrag.mSession->GetCursorInfo().mHitValid && !buildDrag.mPreviewInvalid) {
      CommandModeData mode{};
      (void)buildDrag.mSession->GetLeftMouseButtonAction(&mode, &buildDrag.mSession->CursorInfo(), 0);

      if (!MAUI_KeyIsDown(MKEY_SHIFT)) {
        DrawAllUnitSkirts(batcher, buildDrag.mSession, camera->CameraGetView());
      }

      DrawBuildDragAdjacencyHighlights(buildDrag, batcher, camera);

      if (mode.mMode == COMMOD_BuildAnchored) {
        fa::vector<UserUnit*> selection{};
        buildDrag.mSession->GetSelectionUnits(selection);

        for (UserUnit* const unit : selection) {
          const RUnitBlueprint* const blueprint = GetIUnitBridge(unit)->GetBlueprint();
          const float buildAssistRadius = blueprint->Economy.MaxBuildDistance;
          if (buildAssistRadius > 0.0f) {
            DRAW_Circle(
              batcher,
              0.0f,
              GetIUnitBridge(unit)->GetPosition(),
              moho::math::Vector3f{0.0f, 1.0f, 0.0f},
              0.0f,
              0u,
              0u,
              nullptr,
              false,
              buildAssistRadius
            );
            batcher->Flush();
            break;
          }
        }
      }
      // `mode` going out of scope here runs CommandModeData::~CommandModeData(),
      // which unlinks mMouseDragStart/mMouseDragEnd.
    } else {
      // Added in our engine implementation (issue #480): the touch scheme Griff's draft, where FAF's build
      // mode draws nothing.
      DrawDraftSkirts(camera, buildDrag.mSession, batcher);
    }
  }

  /**
   * With Shift held on a non-minimap view, takes and caches a strong hold on the session's command graph (creating it
   * if need be).
   */
  void CUIWorldView::RenderCommandGraph(
    CD3DPrimBatcher* const batcher,
    const std::int32_t gameTick,
    const float tickFraction,
    [[maybe_unused]] const float frameSeconds
  )
  {
    const bool shiftDown = MAUI_KeyIsDown(MKEY_SHIFT);
    // Added in our engine implementation (`ui_TransportPreOrders`): with Shift up, pending
    // transport pre-orders are drawn by a graph of their own; the session's command graph stays
    // Shift-only.
    const bool hasPreOrders = UserUnit::HasAnyTransportPreOrders();
    if (!mIsMiniMap && !shiftDown && hasPreOrders) {
      mWldSession->RenderPreOrderGraph(mCamera->CameraGetView(), batcher, gameTick, tickFraction);
    } else if (!hasPreOrders) {
      CWldSession::ReleasePreOrderGraph();
    }

    if (!mIsMiniMap && shiftDown) {
      if (!mComGraph) {
        mComGraph = mWldSession->GetCommandGraph(/*allowCreate=*/true);
      }

      mWldSession->RenderCommandGraph(mCamera->CameraGetView(), batcher, gameTick, tickFraction);
      DrawAllUnitSkirts(batcher, mWldSession, mCamera->CameraGetView());
    } else {
      // Dropping the hold is what lets the graph - and the `UnitPlace` ghost
      // mesh hanging off each of its draw nodes - be destroyed once no other
      // view or drag holds it.
      mComGraph.reset();
    }

    if (!mIsMiniMap) {
      DrawCommandGraph(mCamera.get(), mBuildDrag, batcher);
    }
  }

  /**
   * Subdivides one Hermite spline span between two command-graph anchors (`p0`..`p1`, tangents `t0`/`t1`, already
   * scaled by the caller's smoothness radius) into `ui_CurveSegments+1` samples (minimum 2, verified against the raw.
   */
  void EmitHermiteRibbonSegments(
    CD3DPrimBatcher& batcher,
    const moho::math::Vector3f& p0,
    const moho::math::Vector3f& p1,
    const moho::math::Vector3f& t0,
    const moho::math::Vector3f& t1,
    const float width,
    const std::uint32_t color,
    const float uStart,
    const float aspectRatio
  )
  {
    std::int32_t segmentCount = ui_CurveSegments + 1;
    if (segmentCount < 2) {
      segmentCount = 2;
    }

    const float halfWidth = width * 0.5f;
    const float step = 1.0f / static_cast<float>(segmentCount - 1);

    moho::math::Vector3f prevPos{0.0f, 0.0f, 0.0f};
    moho::math::Vector3f prevTangent{0.0f, 0.0f, 0.0f};
    float u = uStart;

    for (std::int32_t i = 0; i < segmentCount; ++i) {
      const float t = static_cast<float>(i) * step;
      const float t2 = t * t;
      const float t3 = t2 * t;

      const float h00 = (2.0f * t3 - 3.0f * t2) + 1.0f;
      const float h01 = 3.0f * t2 - 2.0f * t3;
      const float h10 = (t3 - 2.0f * t2) + t;
      const float h11 = t3 - t2;

      const moho::math::Vector3f pos{
        (h00 * p0.x + h01 * p1.x) + (h10 * t0.x + h11 * t1.x),
        (h00 * p0.y + h01 * p1.y) + (h10 * t0.y + h11 * t1.y),
        (h00 * p0.z + h01 * p1.z) + (h10 * t0.z + h11 * t1.z),
      };

      const float dh00 = (6.0f * t2) - (6.0f * t);
      const float dh01 = (6.0f * t) - (6.0f * t2);
      const float dh10 = (3.0f * t2) - (4.0f * t) + 1.0f;
      const float dh11 = (3.0f * t2) - (2.0f * t);

      const moho::math::Vector3f deriv{
        (dh00 * p0.x + dh01 * p1.x) + (dh10 * t0.x + dh11 * t1.x),
        (dh00 * p0.y + dh01 * p1.y) + (dh10 * t0.y + dh11 * t1.y),
        (dh00 * p0.z + dh01 * p1.z) + (dh10 * t0.z + dh11 * t1.z),
      };

      const float derivLen = std::sqrt((deriv.x * deriv.x + deriv.z * deriv.z) + deriv.y * deriv.y);
      moho::math::Vector3f tangent{0.0f, 0.0f, 0.0f};
      if (derivLen > 0.000001f) {
        const float invLen = 1.0f / derivLen;
        tangent = {deriv.x * invLen, deriv.y * invLen, deriv.z * invLen};
      }

      const float prevU = u;
      const float dx = pos.x - prevPos.x;
      const float dz = pos.z - prevPos.z;
      const float dy = pos.y - prevPos.y;
      u = std::sqrt((dx * dx + dz * dz) + dy * dy) * (1.0f / width) * aspectRatio + u;

      if (i != 0) {
        const moho::math::Vector3f offset{tangent.z * halfWidth, 0.0f, -tangent.x * halfWidth};
        const moho::math::Vector3f prevOffset{prevTangent.z * halfWidth, 0.0f, -prevTangent.x * halfWidth};

        const CD3DPrimBatcher::Vertex curPlus{pos.x + offset.x, pos.y + offset.y, pos.z + offset.z, color, u, 0.0f};
        const CD3DPrimBatcher::Vertex curMinus{pos.x - offset.x, pos.y - offset.y, pos.z - offset.z, color, u, 1.0f};
        const CD3DPrimBatcher::Vertex prevPlus{
          prevPos.x + prevOffset.x, prevPos.y + prevOffset.y, prevPos.z + prevOffset.z, color, prevU, 0.0f
        };
        const CD3DPrimBatcher::Vertex prevMinus{
          prevPos.x - prevOffset.x, prevPos.y - prevOffset.y, prevPos.z - prevOffset.z, color, prevU, 1.0f
        };

        batcher.DrawQuad(prevPlus, prevMinus, curMinus, curPlus);
      }

      prevPos = pos;
      prevTangent = tangent;
    }
  }

} // namespace moho

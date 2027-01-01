// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/render/SelectionBracketRenderer.h"

#include <cmath>
#include <cstddef>
#include <utility>
#include <vector>

#include <memory>
#include "moho/collision/CColPrimitiveBox3f.h"
#include "moho/sim/PlannedFactoryProxy.h"
#include "moho/entity/REntityBlueprint.h"
#include "moho/entity/UserEntity.h"
#include "moho/math/QuaternionMath.h"
#include "moho/mesh/Mesh.h"
#include "moho/misc/WeakPtr.h"
#include "moho/app/UserWorkerPool.h"
#include "moho/render/ScreenCover.h"
#include "moho/render/SelectionBracketGpuRenderer.h"
#include "moho/render/SelectionBracketParams.h"
#include "moho/render/camera/GeomCamera3.h"
#include "moho/render/d3d/CD3DDevice.h"
#include "moho/render/d3d/CD3DPrimBatcher.h"
#include "moho/render/textures/CD3DBatchTexture.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/sim/CWldSession.h"
#include "moho/sim/UserArmy.h"
#include "moho/ui/SelectionDragger.h"
#include "moho/unit/core/IUnit.h"
#include "moho/unit/core/UserUnit.h"

#include "moho/math/Box3.h"

namespace moho
{
  TDatListItem<BlinkyBox, void> sBlinkyBoxes{};

  /**
   * Console toggle for the whole world-view selection pass; `func_RenUI` tests
   * it once and returns immediately when it is clear. On by default.
   */
  bool ren_SelectBoxes = true;
} // namespace moho

namespace
{
  /**
   * The epsilon `func_DrawSelectionBrackets` compares `|mSelectionThickness|`
   * against before preferring the blueprint's value over
   * `ren_SelectBracketSize`.
   */
  constexpr float kSelectionThicknessEpsilon = 1.0e-5f;

  /**
   * , the shared bracket atlas every selected entity is drawn with.
   */
  constexpr const char* kSelectionBracketTexturePath =
    "/textures/ui/common/game/selection/selection_brackets_player.dds";

  /**
   * , the prim-batcher effect + technique the pass runs under.
   */
  constexpr const char* kSelectionBracketTechnique = "TAlphaBlendLinearSample";
  constexpr const char* kSelectionBracketEffectFile = "primbatcher";

  /**
   * One of the four selection-bracket corners: which `moho::math::Box3f` ground-plane
   * vertex it sits on, and the top-left corner of its quarter of the 2x2
   * bracket atlas.
   *
   * `moho::math::Box3f::ComputeVertices` writes
   * `-X-Y-Z, +X-Y-Z, +X+Y-Z, -X+Y-Z, -X-Y+Z, +X-Y+Z, +X+Y+Z, -X+Y+Z`; the pass
   * flattens the Y extent to zero first, so indices 0/1/5/4 are the four ground
   * corners in counter-clockwise order.
   */
  struct SelectionBracketCorner
  {
    std::size_t boxVertexIndex;
    float atlasU0;
    float atlasV0;
  };

  constexpr SelectionBracketCorner kSelectionBracketCorners[4] = {
    {0u, 0.0f, 0.0f},
    {1u, 0.5f, 0.0f},
    {5u, 0.5f, 0.5f},
    {4u, 0.0f, 0.5f},
  };

  /**
   * Half the bracket atlas, i.e. the UV span of one corner tile.
   */
  constexpr float kSelectionBracketAtlasHalf = 0.5f;

  /**
   * Projects one world point through a camera's viewport row 2 - the lane the renderer keeps its world-units-per-pixel
   * denominator in, the sibling of `VMatrix4::ProjectViewportDepthRow1`.
   */
  [[nodiscard]] float ProjectViewportPixelScaleRow(
    const moho::VMatrix4& viewport,
    const moho::math::Vector3f& point
  ) noexcept
  {
    const moho::Vector4f& row = viewport.r[2];
    return (row.x * point.x) + (row.y * point.y) + (row.z * point.z) + row.w;
  }

  void DrawSelectionSetBrackets(
    const moho::WeakSet<moho::UserEntity>& selection,
    moho::CD3DPrimBatcher& batcher,
    const moho::GeomCamera3& camera,
    const float interpolationAlpha
  )
  {
    for (moho::UserEntity* const entity : selection) {
      // Added in our engine implementation (`ui_FactoryPreOrders`): a planned factory has no mesh; RenUI
      // draws its brackets.
      if (entity != nullptr && moho::PlannedFactoryManager::IsPlannedProxyUnit(entity->IsUserUnit())) {
        continue;
      }
      moho::DrawSelectionBrackets(entity, &batcher, &camera, interpolationAlpha);
    }
  }

  std::vector<moho::SelectionBracketInstance> sInstances; ///< both sets' brackets, for the GPU path
  bool sInstancesBuilt = false;                           ///< `CoverWorldUi` built them for the next `RenUI`

  /**
   * Added in our engine implementation (`ren_GpuSelectBrackets`): builds both sets' brackets on workers into
   * `sInstances` - the session selection, then `sSelectionBrackets`, the order the batcher draws them in.
   */
  void BuildSelectionSetInstances(
    moho::CWldSession& session,
    const moho::GeomCamera3& camera,
    const float interpolationAlpha
  )
  {
    static std::vector<moho::UserEntity*> sEntities;
    static std::vector<std::uint8_t> sBuilt;
    sEntities.clear();
    for (moho::UserEntity* const entity : session.mSelection) {
      if (entity != nullptr && moho::PlannedFactoryManager::IsPlannedProxyUnit(entity->IsUserUnit())) {
        continue;
      }
      sEntities.push_back(entity);
    }
    for (moho::UserEntity* const entity : moho::sSelectionBrackets) {
      sEntities.push_back(entity);
    }
    const std::size_t count = sEntities.size();
    sInstances.resize(count);
    sBuilt.assign(count, 0U);
    if (count == 0u) {
      return;
    }

    // The first entity on this thread: it runs the one-shot import of the Lua tuning table.
    sBuilt[0] = moho::BuildSelectionBracketGeometry(sEntities[0], &camera, interpolationAlpha, sInstances[0]) ? 1U : 0U;
    const auto buildRange = [&](const std::size_t begin, const std::size_t end) {
      for (std::size_t i = std::max<std::size_t>(begin, 1u); i < end; ++i) {
        sBuilt[i] =
          moho::BuildSelectionBracketGeometry(sEntities[i], &camera, interpolationAlpha, sInstances[i]) ? 1U : 0U;
      }
    };
    constexpr std::size_t kParallelBracketMin = 256u;
    constexpr std::size_t kParallelBracketChunk = 256u;
    if (count >= kParallelBracketMin && moho::CUserWorkerPool::ConfiguredWorkerCount() != 0u) {
      moho::CUserWorkerPool::Get().ParallelFor(count, kParallelBracketChunk, buildRange);
    } else {
      buildRange(0u, count);
    }

    // An entity that drew nothing on the batcher has no record.
    std::size_t kept = 0u;
    for (std::size_t i = 0; i < count; ++i) {
      if (sBuilt[i] != 0U) {
        sInstances[kept++] = sInstances[i];
      }
    }
    sInstances.resize(kept);
  }

  /**
   * Added in our engine implementation (`ren_GpuSelectBrackets`): both sets' brackets with one instanced draw.
   */
  bool DrawSelectionSetBracketsOnGpu(
    moho::CWldSession& session,
    moho::CD3DPrimBatcher& batcher,
    const moho::GeomCamera3& camera,
    const float interpolationAlpha,
    const std::shared_ptr<moho::CD3DBatchTexture>& texture,
    const bool built
  )
  {
    moho::SelectionBracketGpuRenderer& renderer = moho::SelectionBracketGpuRenderer::Get();
    if (!renderer.IsActive()) {
      return false;
    }
    if (!built) {
      BuildSelectionSetInstances(session, camera, interpolationAlpha);
    }
    return renderer.Draw(batcher, &camera, texture, moho::ren_SelectColor, sInstances);
  }

  /**
   * Draws one entity's brackets with its own per-army bracket texture, the shape shared by the hover pass and the
   * blinky-box pass. A blueprint without a bracket texture draws nothing.
   */
  void DrawArmyColouredBrackets(
    moho::UserEntity* const entity,
    const moho::UserArmy* const viewingArmy,
    moho::CD3DPrimBatcher& batcher,
    const moho::GeomCamera3& camera,
    const float interpolationAlpha
  )
  {
    if (entity == nullptr) {
      return;
    }

    const std::shared_ptr<moho::CD3DBatchTexture> bracketTexture = entity->GetSelectionBracketTexture(viewingArmy);
    if (!bracketTexture) {
      return;
    }

    batcher.SetTexture(bracketTexture);
    moho::DrawSelectionBrackets(entity, &batcher, &camera, interpolationAlpha);
  }

  /**
   * Advances one blinky box by `elapsedSeconds` and reports whether it is in its visible half-cycle afterwards. The
   * flag flips whenever the running cycle time passes the current phase's length.
   */
  [[nodiscard]] bool AdvanceBlinkyBoxCycle(
    moho::BlinkyBox& box,
    const float elapsedSeconds
  ) noexcept
  {
    const bool wasOff = box.mIsOn == 0u;

    box.mCurDuration += elapsedSeconds;
    const float cycleTime = box.mCurCycleTime + elapsedSeconds;
    box.mCurCycleTime = cycleTime;

    const float phaseLength = wasOff ? box.mOffTime : box.mOnTime;
    if (cycleTime > phaseLength) {
      box.mIsOn = wasOff ? 1u : 0u;
      box.mCurCycleTime = cycleTime - phaseLength;
    }

    return box.mIsOn != 0u;
  }

  /**
   * Whether the hovered entity already has a blinky box of its own. When it
   * does, the hover pass is skipped so the two bracket layers do not stack.
   */
  [[nodiscard]] bool IsEntityBlinking(
    const moho::UserEntity* const entity
  ) noexcept
  {
    for (const auto* node = moho::sBlinkyBoxes.mNext; node != &moho::sBlinkyBoxes; node = node->mNext) {
      const auto* const box = static_cast<const moho::BlinkyBox*>(node);
      if (box->mUnit.GetObjectPtr() == entity) {
        return true;
      }
    }
    return false;
  }
} // namespace

namespace moho
{
  /**
   * See the declaration.
   */
  bool BuildSelectionBracketGeometry(
    UserEntity* const entity,
    const GeomCamera3* const camera,
    const float interpolationAlpha,
    SelectionBracketInstance& out
  )
  {
    if (entity == nullptr) {
      return false;
    }

    // One-shot latch. The first bracket drawn in the process imports the Lua
    // tuning table; the 1-byte token it hands back becomes the "already
    // imported" sentinel, and whatever was published before (null on the first
    // pass) is released.
    if (SelectionParamsSentinel() == nullptr) {
      void* const importedToken = LoadLuaSelectionParams(::operator new(1u));
      void* const previousToken = SelectionParamsSentinel();
      SelectionParamsSentinel() = importedToken;
      ::operator delete(previousToken);
    }

    MeshInstance* const meshInstance = entity->mMeshInstance;
    if (meshInstance != nullptr) {
      meshInstance->UpdateInterpolatedFields();
    }

    moho::math::Box3f selectionBox = meshInstance != nullptr ? meshInstance->box : Invalid<moho::math::Box3f>();

    float selectionSizeX = ren_SelectionSizeFudge * selectionBox.Extent[0];
    float selectionSizeZ = ren_SelectionSizeFudge * selectionBox.Extent[2];
    moho::math::Vector3f selectionCenterOffset{0.0f, 0.0f, 0.0f};

    // Dispatched through vtable slot 2, the *const* `IsUserUnit` overload, so
    // the lookup goes through a const view of the entity.
    const UserEntity& constEntity = *entity;
    bool hasPositionOverride = false;
    moho::math::Vector3f overridePosition{0.0f, 0.0f, 0.0f};
    if (const UserUnit* const unit = constEntity.IsUserUnit(); unit != nullptr) {
      if (unit->HasSelectionBracketPositionOverride()) {
        hasPositionOverride = true;
        overridePosition = unit->GetSelectionBracketPositionOverride();
      }
      const RUnitBlueprint* const blueprint = GetIUnitBridge(unit)->GetBlueprint();

      if (blueprint->mSelectionSizeX > 0.0f) {
        selectionSizeX = blueprint->mSelectionSizeX * ren_UnitSelectionScale;
      }
      if (blueprint->mSelectionSizeZ > 0.0f) {
        selectionSizeZ = blueprint->mSelectionSizeZ * ren_UnitSelectionScale;
      }

      if (
        blueprint->mSelectionCenterOffsetX != 0.0f || blueprint->mSelectionCenterOffsetY != 0.0f ||
        blueprint->mSelectionCenterOffsetZ != 0.0f
      ) {
        const VTransform interpolated = constEntity.GetInterpolatedTransform(interpolationAlpha);
        const moho::math::Vector3f blueprintOffset{
          blueprint->mSelectionCenterOffsetX, blueprint->mSelectionCenterOffsetY, blueprint->mSelectionCenterOffsetZ
        };
        (void)MultQuadVec(&selectionCenterOffset, &blueprintOffset, &interpolated.orient_);
      }
    }

    const float maxSelectionSize = selectionSizeZ > selectionSizeX ? selectionSizeZ : selectionSizeX;

    // `fabs` on both sides, so a negative blueprint thickness is honoured -
    // only a near-zero one falls back to the console default.
    const REntityBlueprint* const entityBlueprint = entity->mParams.mBlueprint;
    float bracketThickness = ren_SelectBracketSize;
    if (std::fabs(entityBlueprint->mSelectionThickness) >= kSelectionThicknessEpsilon) {
      bracketThickness = entityBlueprint->mSelectionThickness;
    }

    // The on-screen size floor. The denominator is built from the entity's
    // *current* transform, not the interpolated one.
    const float viewportPixelScale = ProjectViewportPixelScaleRow(
      camera->viewport, hasPositionOverride ? overridePosition : entity->mVariableData.mCurTransform.pos_
    );
    if (ren_SelectBracketMinPixelSize > ((maxSelectionSize * bracketThickness) / viewportPixelScale)) {
      bracketThickness = (ren_SelectBracketMinPixelSize * viewportPixelScale) / maxSelectionSize;
    }

    if (hasPositionOverride) {
      if (selectionSizeX <= 0.0f) {
        selectionSizeX = 1.0f;
      }
      if (selectionSizeZ <= 0.0f) {
        selectionSizeZ = 1.0f;
      }
    }

    // Flatten the box onto the ground plane at the entity's interpolated
    // height, offset by the rotated blueprint centre.
    selectionBox.Extent[0] = selectionSizeX;
    selectionBox.Extent[1] = 0.0f;
    selectionBox.Extent[2] = selectionSizeZ;
    if (hasPositionOverride) {
      selectionBox.Axis[0] = moho::math::Vector3f{1.0f, 0.0f, 0.0f};
      selectionBox.Axis[1] = moho::math::Vector3f{0.0f, 1.0f, 0.0f};
      selectionBox.Axis[2] = moho::math::Vector3f{0.0f, 0.0f, 1.0f};
      selectionBox.Center = overridePosition;
      selectionBox.Center.y += ren_SelectionHeightFudge;
    } else {
      selectionBox.Center.x = selectionBox.Center.x + selectionCenterOffset.x;
      selectionBox.Center.y = constEntity.GetInterpolatedTransform(interpolationAlpha).pos_.y +
        ren_SelectionHeightFudge + selectionCenterOffset.y;
      selectionBox.Center.z = selectionBox.Center.z + selectionCenterOffset.z;
    }

    moho::math::Vector3f boxVertices[8]{};
    selectionBox.ComputeVertices(boxVertices);

    // The four corners of one bracket tile, sized by the bracket thickness and
    // rotated into the entity's current orientation.
    const float positiveExtent = maxSelectionSize * bracketThickness;
    const float negativeExtent = (-0.0f - bracketThickness) * maxSelectionSize;
    const float flatExtent = maxSelectionSize * 0.0f;

    const moho::math::Vector3f localTileCorners[4] = {
      {negativeExtent, flatExtent, negativeExtent},
      {positiveExtent, flatExtent, negativeExtent},
      {positiveExtent, flatExtent, positiveExtent},
      {negativeExtent, flatExtent, positiveExtent},
    };

    static const moho::math::Quaternionf sIdentityQuaternion = moho::math::Quaternionf::Identity();
    const moho::math::Quaternionf& orientation =
      hasPositionOverride ? sIdentityQuaternion : entity->mVariableData.mCurTransform.orient_;
    moho::math::Vector3f tileCornerOffsets[4]{};
    for (std::size_t corner = 0; corner < 4u; ++corner) {
      (void)MultQuadVec(&tileCornerOffsets[corner], &localTileCorners[corner], &orientation);
    }

    for (std::size_t bracket = 0; bracket < 4u; ++bracket) {
      const moho::math::Vector3f& boxCorner = boxVertices[kSelectionBracketCorners[bracket].boxVertexIndex];
      out.mGroundCorners[bracket][0] = boxCorner.x;
      out.mGroundCorners[bracket][1] = boxCorner.y;
      out.mGroundCorners[bracket][2] = boxCorner.z;
      out.mTileOffsets[bracket][0] = tileCornerOffsets[bracket].x;
      out.mTileOffsets[bracket][1] = tileCornerOffsets[bracket].y;
      out.mTileOffsets[bracket][2] = tileCornerOffsets[bracket].z;
    }
    return true;
  }

  namespace
  {
    /**
     * Added in our engine implementation (`ui_FactoryPreOrders`): the bracket geometry of a planned factory, which has
     * no mesh: the blueprint's selection size around the planned spot, sized like `BuildSelectionBracketGeometry`.
     */
    void BuildPlannedFactoryBracketGeometry(
      const PlannedUnitProxy& proxy,
      const GeomCamera3& camera,
      SelectionBracketInstance& out
    )
    {
      float selectionSizeX = 4.0f;
      float selectionSizeZ = 4.0f;
      float bracketThickness = ren_SelectBracketSize;
      if (proxy.mBlueprint != nullptr) {
        if (proxy.mBlueprint->mSelectionSizeX > 0.0f) {
          selectionSizeX = proxy.mBlueprint->mSelectionSizeX * ren_UnitSelectionScale;
        }
        if (proxy.mBlueprint->mSelectionSizeZ > 0.0f) {
          selectionSizeZ = proxy.mBlueprint->mSelectionSizeZ * ren_UnitSelectionScale;
        }
        if (std::fabs(proxy.mBlueprint->mSelectionThickness) >= kSelectionThicknessEpsilon) {
          bracketThickness = proxy.mBlueprint->mSelectionThickness;
        }
      }
      const float maxSelectionSize = std::max(selectionSizeX, selectionSizeZ);

      const moho::math::Vector3f pos{proxy.mPosition.x, proxy.mPosition.y, proxy.mPosition.z};
      const float viewportPixelScale = ProjectViewportPixelScaleRow(camera.viewport, pos);
      if (
        viewportPixelScale > 0.0f &&
        ren_SelectBracketMinPixelSize > ((maxSelectionSize * bracketThickness) / viewportPixelScale)
      ) {
        bracketThickness = (ren_SelectBracketMinPixelSize * viewportPixelScale) / maxSelectionSize;
      }

      moho::math::Box3f selectionBox;
      selectionBox.Axis[0] = moho::math::Vector3f(1.0f, 0.0f, 0.0f);
      selectionBox.Axis[1] = moho::math::Vector3f(0.0f, 1.0f, 0.0f);
      selectionBox.Axis[2] = moho::math::Vector3f(0.0f, 0.0f, 1.0f);
      selectionBox.Extent[0] = selectionSizeX;
      selectionBox.Extent[1] = 0.0f;
      selectionBox.Extent[2] = selectionSizeZ;
      selectionBox.Center = moho::math::Vector3f(pos.x, pos.y + ren_SelectionHeightFudge, pos.z);

      moho::math::Vector3f boxVertices[8]{};
      selectionBox.ComputeVertices(boxVertices);

      const float positiveExtent = maxSelectionSize * bracketThickness;
      const float negativeExtent = -bracketThickness * maxSelectionSize;
      const moho::math::Vector3f tileCorners[4] = {
        {negativeExtent, 0.0f, negativeExtent},
        {positiveExtent, 0.0f, negativeExtent},
        {positiveExtent, 0.0f, positiveExtent},
        {negativeExtent, 0.0f, positiveExtent},
      };
      for (std::size_t bracket = 0; bracket < 4u; ++bracket) {
        const moho::math::Vector3f& boxCorner = boxVertices[kSelectionBracketCorners[bracket].boxVertexIndex];
        out.mGroundCorners[bracket][0] = boxCorner.x;
        out.mGroundCorners[bracket][1] = boxCorner.y;
        out.mGroundCorners[bracket][2] = boxCorner.z;
        out.mTileOffsets[bracket][0] = tileCorners[bracket].x;
        out.mTileOffsets[bracket][1] = tileCorners[bracket].y;
        out.mTileOffsets[bracket][2] = tileCorners[bracket].z;
      }
    }

    void DrawBracketQuads(
      const SelectionBracketInstance& geometry,
      CD3DPrimBatcher* const batcher
    )
    {
      for (std::size_t bracketIndex = 0; bracketIndex < 4u; ++bracketIndex) {
        const SelectionBracketCorner& bracket = kSelectionBracketCorners[bracketIndex];
        const float* const boxCorner = geometry.mGroundCorners[bracketIndex];

        CD3DPrimBatcher::Vertex quad[4]{};
        for (std::size_t corner = 0; corner < 4u; ++corner) {
          quad[corner].mX = boxCorner[0] + geometry.mTileOffsets[corner][0];
          quad[corner].mY = boxCorner[1] + geometry.mTileOffsets[corner][1];
          quad[corner].mZ = boxCorner[2] + geometry.mTileOffsets[corner][2];
          quad[corner].mColor = ren_SelectColor;
        }

        quad[0].mU = bracket.atlasU0;
        quad[0].mV = bracket.atlasV0;
        quad[1].mU = bracket.atlasU0 + kSelectionBracketAtlasHalf;
        quad[1].mV = bracket.atlasV0;
        quad[2].mU = bracket.atlasU0 + kSelectionBracketAtlasHalf;
        quad[2].mV = bracket.atlasV0 + kSelectionBracketAtlasHalf;
        quad[3].mU = bracket.atlasU0;
        quad[3].mV = bracket.atlasV0 + kSelectionBracketAtlasHalf;

        batcher->DrawQuad(quad[0], quad[1], quad[2], quad[3]);
      }
    }
  } // namespace

  void DrawSelectionBrackets(
    UserEntity* const entity,
    CD3DPrimBatcher* const batcher,
    const GeomCamera3* const camera,
    const float interpolationAlpha
  )
  {
    SelectionBracketInstance geometry{};
    if (!BuildSelectionBracketGeometry(entity, camera, interpolationAlpha, geometry)) {
      return;
    }

    for (std::size_t bracketIndex = 0; bracketIndex < 4u; ++bracketIndex) {
      const SelectionBracketCorner& bracket = kSelectionBracketCorners[bracketIndex];
      const float* const boxCorner = geometry.mGroundCorners[bracketIndex];

      CD3DPrimBatcher::Vertex quad[4]{};
      for (std::size_t corner = 0; corner < 4u; ++corner) {
        quad[corner].mX = boxCorner[0] + geometry.mTileOffsets[corner][0];
        quad[corner].mY = boxCorner[1] + geometry.mTileOffsets[corner][1];
        quad[corner].mZ = boxCorner[2] + geometry.mTileOffsets[corner][2];
        quad[corner].mColor = ren_SelectColor;
      }

      quad[0].mU = bracket.atlasU0;
      quad[0].mV = bracket.atlasV0;
      quad[1].mU = bracket.atlasU0 + kSelectionBracketAtlasHalf;
      quad[1].mV = bracket.atlasV0;
      quad[2].mU = bracket.atlasU0 + kSelectionBracketAtlasHalf;
      quad[2].mV = bracket.atlasV0 + kSelectionBracketAtlasHalf;
      quad[3].mU = bracket.atlasU0;
      quad[3].mV = bracket.atlasV0 + kSelectionBracketAtlasHalf;

      batcher->DrawQuad(quad[0], quad[1], quad[2], quad[3]);
    }
  }

  /**
   * See the declaration.
   */
  void RenUI(
    CWldSession* const session,
    const GeomCamera3* const camera,
    CD3DPrimBatcher* const batcher,
    const float interpolationAlpha,
    const float elapsedSeconds
  )
  {
    const bool built = std::exchange(sInstancesBuilt, false);
    if (session == nullptr || !ren_SelectBoxes) {
      return;
    }

    batcher->SetViewMatrix(camera->view);
    batcher->SetProjectionMatrix(camera->projection);

    // The shared-texture pass runs whenever *either* set still holds a live
    // entry.
    if (!session->mSelection.Empty() || !sSelectionBrackets.Empty()) {
      const std::shared_ptr<CD3DBatchTexture> playerBrackets =
        CD3DBatchTexture::FromFile(kSelectionBracketTexturePath, 1u);

      (void)batcher->Setup(kSelectionBracketTechnique);
      batcher->SetTexture(playerBrackets);

      if (!DrawSelectionSetBracketsOnGpu(*session, *batcher, *camera, interpolationAlpha, playerBrackets, built)) {
        DrawSelectionSetBrackets(session->mSelection, *batcher, *camera, interpolationAlpha);
        DrawSelectionSetBrackets(sSelectionBrackets, *batcher, *camera, interpolationAlpha);
      }

      batcher->Flush();
    }

    // Added in our engine implementation (`ui_FactoryPreOrders`): the selected planned
    // factories' brackets.
    if (
      const std::vector<PlannedUnitProxy*> proxies = PlannedFactoryManager::Get().GetSelectedProxies(*session);
      !proxies.empty()
    ) {
      const std::shared_ptr<CD3DBatchTexture> playerBrackets =
        CD3DBatchTexture::FromFile(kSelectionBracketTexturePath, 1u);
      (void)batcher->Setup(kSelectionBracketTechnique);
      batcher->SetTexture(playerBrackets);
      for (const PlannedUnitProxy* const proxy : proxies) {
        SelectionBracketInstance geometry{};
        BuildPlannedFactoryBracketGeometry(*proxy, *camera, geometry);
        DrawBracketQuads(geometry, batcher);
      }
      batcher->Flush();
    }

    // The hovered unit gets its own army-coloured brackets, but only when it is
    // not already blinking and not already part of the selection.
    UserEntity* const hoveredEntity = session->GetHoveredUserEntity();
    if (
      !IsEntityBlinking(hoveredEntity) && hoveredEntity != nullptr &&
      !PlannedFactoryManager::IsPlannedProxyUnit(hoveredEntity->IsUserUnit())
    ) {
      if (
        session->mSelection.Find(hoveredEntity) == session->mSelection.end() && hoveredEntity->IsUserUnit() != nullptr
      ) {
        const std::shared_ptr<CD3DBatchTexture> bracketTexture =
          hoveredEntity->GetSelectionBracketTexture(session->GetFocusArmy());

        if (bracketTexture) {
          // The hover pass re-selects the effect and technique on the device
          // itself and clears the batcher's composite rebuild flag before
          // drawing.
          CD3DDevice* const device = D3D_GetDevice();
          (void)device->SelectFxFile(kSelectionBracketEffectFile);
          (void)device->SelectTechnique(kSelectionBracketTechnique);
          batcher->mRebuildComposite = 0u;

          batcher->SetTexture(bracketTexture);
          DrawSelectionBrackets(hoveredEntity, batcher, camera, interpolationAlpha);
          batcher->Flush();
        }
      }
    }

    // Tick the blinky-box ring, dropping dead or expired entries and drawing
    // the ones currently lit.
    if (sBlinkyBoxes.mNext == &sBlinkyBoxes) {
      return;
    }

    CD3DDevice* const device = D3D_GetDevice();
    (void)device->SelectFxFile(kSelectionBracketEffectFile);
    (void)device->SelectTechnique(kSelectionBracketTechnique);
    batcher->mRebuildComposite = 0u;

    auto* node = sBlinkyBoxes.mNext;
    while (node != &sBlinkyBoxes) {
      auto* const box = static_cast<BlinkyBox*>(node);
      UserEntity* const blinkingEntity = box->mUnit.GetObjectPtr();

      if (blinkingEntity == nullptr || box->mCurDuration > box->mTotalTime) {
        // Expired or dead entries are spliced out and reset to a self-linked
        // singleton.
        node = box->ListUnlink();
        continue;
      }

      if (AdvanceBlinkyBoxCycle(*box, elapsedSeconds)) {
        DrawArmyColouredBrackets(
          box->mUnit.GetObjectPtr(), session->GetFocusArmy(), *batcher, *camera, interpolationAlpha
        );
      }

      node = node->mNext;
    }

    batcher->Flush();
  }

  void CoverWorldUi(
    CWldSession* const session,
    const GeomCamera3& camera,
    const float interpolationAlpha,
    ScreenCover& cover
  )
  {
    sInstancesBuilt = false;
    if (session == nullptr || !ren_SelectBoxes) {
      return;
    }
    if (!session->mSelection.Empty() || !sSelectionBrackets.Empty()) {
      if (!SelectionBracketGpuRenderer::Get().IsActive()) {
        cover.AddWholeView(); // the batcher builds them as it draws
        return;
      }
      BuildSelectionSetInstances(*session, camera, interpolationAlpha);
      sInstancesBuilt = true;
      for (const SelectionBracketInstance& brackets : sInstances) {
        if (cover.IsWholeView()) {
          return;
        }
        cover.AddTiles(brackets.mGroundCorners, brackets.mTileOffsets);
      }
    }
    for (const PlannedUnitProxy* const proxy : PlannedFactoryManager::Get().GetSelectedProxies(*session)) {
      SelectionBracketInstance brackets{};
      BuildPlannedFactoryBracketGeometry(*proxy, camera, brackets);
      cover.AddTiles(brackets.mGroundCorners, brackets.mTileOffsets);
    }
    // The hovered unit and the blinking ones, whether or not they show in this frame.
    const auto addEntity = [&](UserEntity* const entity) {
      SelectionBracketInstance brackets{};
      if (BuildSelectionBracketGeometry(entity, &camera, interpolationAlpha, brackets)) {
        cover.AddTiles(brackets.mGroundCorners, brackets.mTileOffsets);
      }
    };
    if (
      UserEntity* const hovered = session->GetHoveredUserEntity(); hovered != nullptr &&
      hovered->IsUserUnit() != nullptr && !PlannedFactoryManager::IsPlannedProxyUnit(hovered->IsUserUnit())
    ) {
      addEntity(hovered);
    }
    for (const auto* node = sBlinkyBoxes.mNext; node != &sBlinkyBoxes; node = node->mNext) {
      addEntity(static_cast<const BlinkyBox*>(node)->mUnit.GetObjectPtr());
    }
  }

  /**
   * Empties `sSelectionBrackets` in place, keeping its head sentinel.
   *
   * The set's whole-tree erase inlined: `_Erase(head->mParent)`.
   */
  void ClearSelectionBrackets()
  {
    sSelectionBrackets.Clear();
  }
} // namespace moho

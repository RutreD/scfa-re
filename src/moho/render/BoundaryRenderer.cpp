// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/render/BoundaryRenderer.h"

#include <cstdint>

#include <memory>
#include "scfa/gal/Device.hpp"
#include "scfa/gal/DeviceContext.hpp"
#include "scfa/gal/DrawIndexedContext.hpp"
#include "scfa/gal/Head.hpp"
#include "scfa/gal/Effect.hpp"
#include "scfa/gal/EffectTechnique.hpp"
#include "scfa/gal/EffectVariable.hpp"
#include "legacy/containers/String.h"
#include "moho/render/ScreenCover.h"
#include "moho/render/VisionRenderer.h"
#include "moho/render/camera/GeomCamera3.h"
#include "moho/sim/CWldSession.h"
#include "moho/sim/STIMap.h"
#include "moho/math/AxisAlignedBox3.h"
#include "moho/math/Vector3.h"

namespace
{
  /**
   * Vertical span the boundary wall is extruded over. Both values are read from
   * rodata by `RenderPlayableBoundary`.
   */
  constexpr float kBoundaryVolumeFloor = -256.0f;
  constexpr float kBoundaryVolumeCeiling = 250.0f;

  /**
   * Squared world-unit tolerance under which a playable-rect edge counts as
   * coincident with the map edge.
   */
  constexpr float kBoundaryEdgeMatchToleranceSq = 0.001f;

  /**
   * Corner count and index count of the unit box the boundary shader casts.
   */
  constexpr int kBoundaryBoxVertexCount = 8;
  constexpr int kBoundaryBoxIndexCount = 36;

  [[nodiscard]] bool BoundaryEdgesDiffer(
    const float mapEdge,
    const float playableEdge
  ) noexcept
  {
    const float delta = mapEdge - playableEdge;
    return (delta * delta) >= kBoundaryEdgeMatchToleranceSq;
  }

  /**
   * The playable area and the map, both extruded over the wall's height, and whether they differ at any edge.
   */
  struct BoundaryVolumes
  {
    moho::math::AxisAlignedBox3f playable;
    moho::math::AxisAlignedBox3f map;
    float highestGround = 0.0f;
    bool differ = false;
  };

  [[nodiscard]] BoundaryVolumes BoundaryVolumesOf(
    const moho::STIMap& map
  )
  {
    const scfa::Rect2i& playableRect = map.mPlayableRect;
    BoundaryVolumes volumes{};
    volumes.playable = moho::math::AxisAlignedBox3f{
      moho::math::Vector3f{
        static_cast<float>(playableRect.x0), kBoundaryVolumeFloor, static_cast<float>(playableRect.z0)
      },
      moho::math::Vector3f{
        static_cast<float>(playableRect.x1), kBoundaryVolumeCeiling, static_cast<float>(playableRect.z1)
      }
    };
    volumes.map = map.GetBounds3D();
    volumes.highestGround = volumes.map.Max.y;
    volumes.map.Min.y = kBoundaryVolumeFloor;
    volumes.map.Max.y = kBoundaryVolumeCeiling;
    volumes.differ = BoundaryEdgesDiffer(volumes.map.Min.x, volumes.playable.Min.x) ||
      BoundaryEdgesDiffer(volumes.map.Max.x, volumes.playable.Max.x) ||
      BoundaryEdgesDiffer(volumes.map.Min.z, volumes.playable.Min.z) ||
      BoundaryEdgesDiffer(volumes.map.Max.z, volumes.playable.Max.z);
    return volumes;
  }

  /**
   * Binds the `"vision"` effect with the named technique, uploads the camera matrices plus the volume's
   * center/half-extent as `boxCenter` / `boxExtent`.
   */
  void CastBoundaryVolume(
    moho::BoxRenderer& body,
    const moho::math::AxisAlignedBox3f& volume,
    const unsigned int headIndex,
    const moho::GeomCamera3& camera,
    const fa::string& techniqueName
  )
  {
    auto* const device = scfa::gal::Device::GetInstance();

    static_cast<void>(device->GetDeviceContext()->GetHead(headIndex));

    const std::shared_ptr<scfa::gal::Effect> effect = moho::AcquireVisionBaseEffect();

    const std::shared_ptr<scfa::gal::EffectTechnique> technique = effect->GetTechnique(techniqueName.c_str());
    const std::shared_ptr<scfa::gal::EffectVariable> viewMatrix = effect->GetVariable("viewMatrix");
    const std::shared_ptr<scfa::gal::EffectVariable> projMatrix = effect->GetVariable("projMatrix");
    const std::shared_ptr<scfa::gal::EffectVariable> boxCenter = effect->GetVariable("boxCenter");
    const std::shared_ptr<scfa::gal::EffectVariable> boxExtent = effect->GetVariable("boxExtent");

    const float center[3] = {
      (volume.Min.x + volume.Max.x) * 0.5f, (volume.Min.y + volume.Max.y) * 0.5f, (volume.Min.z + volume.Max.z) * 0.5f
    };
    const float halfExtent[3] = {
      (volume.Max.x - volume.Min.x) * 0.5f, (volume.Max.y - volume.Min.y) * 0.5f, (volume.Max.z - volume.Min.z) * 0.5f
    };

    viewMatrix->SetMatrix4x4(&camera.view);
    projMatrix->SetMatrix4x4(&camera.projection);
    boxCenter->SetFloatArray(3u, center);
    boxExtent->SetFloatArray(3u, halfExtent);

    device->SetVertexDeclaration(body.mGeometry.mVertexFormat);
    device->SetVertexBuffer(0u, body.mGeometry.mVertexBuffer, 1, 0);
    device->SetBufferIndices(body.mGeometry.mIndexBuffer);

    const int passCount = technique->BeginTechnique();
    for (int pass = 0; pass < passCount; ++pass) {
      technique->BeginPass(pass);

      const scfa::gal::DrawIndexedContext draw{
        scfa::gal::DrawContext::TOPOLOGY_TRIANGLELIST, kBoundaryBoxVertexCount, kBoundaryBoxIndexCount, 0, 0
      };
      static_cast<void>(device->DrawIndexedPrimitive(&draw));

      technique->EndPass();
    }
    technique->EndTechnique();
  }
} // namespace

namespace moho
{
  BoundaryRenderer::BoundaryRenderer()
    : mBoundaryRendererBody()
    , mFrame()
  {}

  BoundaryRenderer::~BoundaryRenderer() = default;

  void BoundaryRenderer::Init(
    BoxRenderer* const boundaryRendererBody
  )
  {
    if (!boundaryRendererBody) {
      return;
    }

    boundaryRendererBody->InitializeGeometryResources();
  }

  void BoundaryRenderer::Init()
  {
    Init(&mBoundaryRendererBody);
  }

  /**
   * Renders the playable-area boundary wall for one head, skipping the pass when the playable rect and the terrain
   * bounds coincide on all four horizontal edges.
   */
  void RenderPlayableBoundary(
    const unsigned int headIndex,
    BoundaryRenderer& boundary,
    CWldSession& session,
    const GeomCamera3& camera
  )
  {
    auto* const device = scfa::gal::Device::GetInstance();
    const scfa::gal::Head& head = device->GetDeviceContext()->GetHead(headIndex);

    const BoundaryVolumes volumes = BoundaryVolumesOf(*session.GetSTIMap());
    if (!volumes.differ) {
      return;
    }

    device->Clear(false, false, true, 0xFFFFFFFFu, 1.0f, 0);

    // Outer shell clockwise, playable shell counter-clockwise: the two casts
    // leave exactly the ring between them marked in the stencil buffer.
    const fa::string outerTechnique{"CastBoundaryCW"};
    CastBoundaryVolume(boundary.mBoundaryRendererBody, volumes.map, headIndex, camera, outerTechnique);

    const fa::string innerTechnique{"CastBoundaryCCW"};
    CastBoundaryVolume(boundary.mBoundaryRendererBody, volumes.playable, headIndex, camera, innerTechnique);

    const auto headWidth = static_cast<std::int32_t>(head.mWidth);
    const auto headHeight = static_cast<std::int32_t>(head.mHeight);

    boundary.mFrame.InitTransformedVerts(static_cast<float>(headWidth), static_cast<float>(headHeight));
    boundary.mFrame.mName = "Boundary";
    boundary.mFrame.Render(headWidth, headHeight);
  }

  void CoverPlayableBoundary(
    const CWldSession& session,
    ScreenCover& cover
  )
  {
    const BoundaryVolumes volumes = BoundaryVolumesOf(*session.GetSTIMap());
    // The two volumes end at the same height, with opposite depth biases: ground that reaches up to there could be
    // marked anywhere.
    constexpr float kClearBelowCeiling = 50.0f;
    if (volumes.differ && volumes.highestGround > kBoundaryVolumeCeiling - kClearBelowCeiling) {
      cover.AddWholeView();
    } else if (volumes.differ) {
      CoverBoxAround(cover, &volumes.map.Min.x, &volumes.map.Max.x, &volumes.playable.Min.x, &volumes.playable.Max.x);
    }
  }
} // namespace moho

// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/render/Silhouette.h"

#include <new>

#include "moho/misc/ID3DDeviceResources.h"
#include "moho/render/ID3DVertexSheet.h"
#include "moho/render/ScreenQuadVertexSheet.h"
#include "moho/render/d3d/CD3DVertexSheet.h"
#include "moho/render/d3d/CD3DDevice.h"
#include "moho/mesh/Mesh.h"
#include "moho/render/camera/GeomCamera3.h"

namespace moho
{
  namespace
  {
    constexpr std::int32_t kSilhouetteQuadPrimitiveToken = 5;  // D3DPT_TRIANGLESTRIP
    constexpr std::int32_t kSilhouetteQuadLastVertexIndex = 3; // four-vertex quad
  } // namespace

  /**
   * Releases the owned vertex sheet during destruction.
   */
  Silhouette::~Silhouette() = default;

  /**
   * Rebuilds the silhouette pass's full-screen quad for the current primary head size. Releases the previous sheet,
   * allocates a fresh four-vertex one, and scales the unit quad out to the head's pixel dimensions.
   */
  void Silhouette::Init()
  {
    mQuadVertexSheet.reset();

    CD3DDevice* const device = D3D_GetDevice();
    ID3DDeviceResources* const resources = device->GetResources();

    CD3DVertexFormat* const vertexFormat = resources->GetVertexFormat(kScreenQuadVertexFormatToken);
    mQuadVertexSheet.reset(resources->NewVertexSheet(kScreenQuadStreamUsage, kScreenQuadVertexCount, vertexFormat));

    const auto headWidth = static_cast<float>(static_cast<unsigned int>(device->GetHeadWidth(0U)));
    const auto headHeight = static_cast<float>(static_cast<unsigned int>(device->GetHeadHeight(0U)));

    // Only the smaller extent is compressed; the larger one keeps 1.0.
    const float textureScaleU = (headWidth <= headHeight) ? (headWidth / headHeight) : 1.0f;
    const float textureScaleV = (headHeight <= headWidth) ? (headHeight / headWidth) : 1.0f;

    FillScreenQuadVertexSheet(*mQuadVertexSheet, headWidth, headHeight, textureScaleU, textureScaleV);
  }

} // namespace moho
namespace moho
{
  /**
   * Renders the silhouette overlay into `renderTargetIndex`: binds the target and the camera's viewport rectangle, lets
   * the mesh renderer lay down the occluder and outline passes.
   */
  void Silhouette::Render(
    const GeomCamera3& camera,
    const std::int32_t renderTargetIndex
  )
  {
    MeshRenderer* const renderer = MeshRenderer::GetInstance();
    CD3DDevice* const device = D3D_GetDevice();

    // Row 3 of the camera's viewport matrix carries (x, y, width, height).
    const auto& viewportRect = camera.viewport.r[3];

    device->SetRenderTarget2(renderTargetIndex, false, 0, 1.0f, 0);

    moho::math::Vector2i viewportPos{static_cast<int>(viewportRect.x), static_cast<int>(viewportRect.y)};
    moho::math::Vector2i viewportSize{static_cast<int>(viewportRect.z), static_cast<int>(viewportRect.w)};
    device->SetViewport(&viewportPos, &viewportSize, 0.0f, 1.0f);

    renderer->RenderSilhouette(camera);

    device->SelectFxFile("frame");
    device->SelectTechnique("TSilhouette");

    SD3DVertexRange quadView{};
    quadView.sheet = mQuadVertexSheet.get();
    quadView.startVertex = 0;
    quadView.baseVertex = 0;
    quadView.endVertex = kSilhouetteQuadLastVertexIndex;

    std::int32_t primitiveType = kSilhouetteQuadPrimitiveToken;
    (void)device->DrawPrimitiveList(&quadView, &primitiveType);
  }
} // namespace moho

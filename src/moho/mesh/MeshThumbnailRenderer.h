// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include <memory>
#include "scfa/core/containers/Rect2.h"
#include "moho/mesh/MeshThumbnail.h"
#include "moho/math/Vector3.h"

namespace scfa::gal
{
  class Texture;
}

namespace moho
{
  class ID3DDepthStencil;
  class ID3DRenderTarget;
  class ID3DTextureSheet;
  class TextureD3D9;
  class MeshInstance;
  struct RMeshBlueprint;

  struct MeshThumbnailNode
  {
    MeshThumbnailNode* next;
    MeshThumbnailNode* prev;
    MeshThumbnail value;
  };

  struct MeshThumbnailQueue
  {
    void* proxy;
    MeshThumbnailNode* head;
    std::uint32_t size;
  };

  class MeshThumbnailRenderer
  {
  public:
    /**
     * Initializes thumbnail renderer resources and both intrusive request queues.
     */
    MeshThumbnailRenderer();

    /**
     * Releases render-target state and tears down pending/completed request queues.
     */
    virtual ~MeshThumbnailRenderer();

    /**
     * Assigns one monotonic request id, snapshots request payload, and pushes it
     * onto the pending thumbnail queue.
     */
    [[nodiscard]] std::uint32_t EnqueuePreparedRequest(
      MeshInstance* meshInstance,
      const GeomCamera3& camera,
      const moho::math::Quaternionf& orientation,
      std::uint32_t color,
      const scfa::Rect2f& outputRect,
      const std::shared_ptr<ID3DTextureSheet>& outputSheet
    );

    /**
     * Builds a mesh instance from blueprint input, derives one thumbnail camera
     * transform, then forwards to prepared-request enqueue.
     */
    [[nodiscard]] std::uint32_t PushRequest(
      const RMeshBlueprint* blueprint,
      const moho::math::Quaternionf& orientation,
      std::uint32_t color,
      const moho::math::Vector3f& viewOffsetHint,
      const std::shared_ptr<ID3DTextureSheet>& outputSheet,
      const scfa::Rect2f& outputRect
    );

    /**
     * Processes all currently pending requests and moves successfully rendered
     * entries to the completed queue.
     */
    void ProcessPendingRequests();

    /**
     * Releases render-target/depth-stencil ownership and marks targets as uninitialized.
     */
    void ReleaseTargets();

  private:
    /**
     * Lazily initializes thumbnail texture/render-target/depth-stencil resources.
     */
    void EnsureTargets();

    /**
     * Renders one queued thumbnail entry and writes it into the destination texture sheet.
     */
    [[nodiscard]] bool RenderThumbnail(MeshThumbnail& request);

    void ClearQueue(MeshThumbnailQueue& queue);

  public:
    std::uint8_t mRenderResourcesInitialized;
    /**
     * The read-back copy of the colour target, 512 x 512 (EnsureTargets).
     */
    std::shared_ptr<scfa::gal::Texture> mThumbnailTexture;
    std::shared_ptr<ID3DRenderTarget> mColorTarget;
    std::shared_ptr<ID3DDepthStencil> mDepthStencil;
    std::uint32_t mNextRequestId;
    MeshThumbnailQueue mPendingRequests;
    MeshThumbnailQueue mCompletedRequests;
  };

  /**
   * Forwards one thumbnail request into the active global viewport renderer queue.
   */
  [[nodiscard]] std::uint32_t REN_RequestThumbnail(
    const RMeshBlueprint* blueprint,
    const moho::math::Quaternionf& orientation,
    std::uint32_t color,
    const moho::math::Vector3f& viewOffsetHint,
    std::shared_ptr<ID3DTextureSheet> outputSheet,
    const scfa::Rect2f& outputRect
  );
} // namespace moho

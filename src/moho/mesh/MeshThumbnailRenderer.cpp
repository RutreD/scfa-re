// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "MeshThumbnailRenderer.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <new>
#include <stdexcept>

#include "moho/mesh/Mesh.h"
#include "scfa/core/utils/Logging.h"
#include "moho/render/d3d/CD3DDevice.h"
#include "moho/render/ID3DTextureSheet.h"
#include "moho/render/ID3DRenderTarget.h"
#include "moho/misc/ID3DDeviceResources.h"
#include "scfa/gal/TextureContext.h"
#include "scfa/gal/Device.hpp"
#include "moho/render/WRenViewport.h"

namespace
{
  constexpr std::uint32_t kThumbnailSurfaceSize = 0x200;

  [[nodiscard]] bool Finite(
    const float value
  ) noexcept
  {
    return std::isfinite(value);
  }

  [[nodiscard]] bool HasFiniteBounds(
    const moho::MeshInstance& meshInstance
  ) noexcept
  {
    return Finite(meshInstance.xMin) && Finite(meshInstance.yMin) && Finite(meshInstance.zMin) &&
      Finite(meshInstance.xMax) && Finite(meshInstance.yMax) && Finite(meshInstance.zMax);
  }

  /**
   * Allocates one intrusive queue-head node and initializes the head as a
   * self-linked sentinel.
   */
  [[nodiscard]] moho::MeshThumbnailNode* CreateQueueHead()
  {
    moho::MeshThumbnailNode* const head = new moho::MeshThumbnailNode{};
    head->next = head;
    head->prev = head;
    return head;
  }

  void DetachNode(
    moho::MeshThumbnailNode* const node
  ) noexcept
  {
    node->prev->next = node->next;
    node->next->prev = node->prev;
    node->next = node;
    node->prev = node;
  }

  /**
   * Increments queue size and throws `length_error` when size overflows.
   */
  void IncrementQueueSizeOrThrow(
    std::uint32_t& size
  )
  {
    if (size == std::numeric_limits<std::uint32_t>::max()) {
      throw std::length_error("list<T> overlong");
    }

    ++size;
  }

  /**
   * Guarded copy-construct wrapper the release binary used when a queue node had just been allocated: when the
   * destination slot is non-null.
   */
  moho::MeshThumbnail* ConstructMeshThumbnailInAllocatedSlot(
    moho::MeshThumbnail* const destination,
    const moho::MeshThumbnail& source
  )
  {
    if (destination == nullptr) {
      return destination;
    }

    return ::new (destination) moho::MeshThumbnail(source);
  }

  /**
   * Allocates one node and inserts it before `position`. The freshly allocated node is value-initialized.
   */
  void InsertBefore(
    moho::MeshThumbnailQueue& queue,
    moho::MeshThumbnailNode* const position,
    const moho::MeshThumbnail& value
  )
  {
    moho::MeshThumbnailNode* const node = new moho::MeshThumbnailNode{};
    node->value.~MeshThumbnail();
    (void)ConstructMeshThumbnailInAllocatedSlot(&node->value, value);

    node->next = position;
    node->prev = position->prev;
    position->prev->next = node;
    position->prev = node;
    IncrementQueueSizeOrThrow(queue.size);
  }

  /**
   * The camera derivation inside MeshThumbnailRenderer::PushRequest. Frames the mesh for a thumbnail. Looks at the
   * bounds centre from ten bounding-sphere radii away along the caller's hint direction.
   */
  [[nodiscard]] moho::GeomCamera3 BuildThumbnailCamera(
    const moho::MeshInstance* const meshInstance,
    const moho::math::Vector3f& viewOffsetHint
  )
  {
    moho::GeomCamera3 camera{};

    // A missing or non-finite instance has no bounds to frame; the unit box
    // keeps the derivation below well-defined.
    moho::math::AxisAlignedBox3f bounds{};
    bounds.Min = moho::math::Vector3f(-0.5f, -0.5f, -0.5f);
    bounds.Max = moho::math::Vector3f(0.5f, 0.5f, 0.5f);
    if (meshInstance != nullptr && HasFiniteBounds(*meshInstance)) {
      bounds.Min = moho::math::Vector3f(meshInstance->xMin, meshInstance->yMin, meshInstance->zMin);
      bounds.Max = moho::math::Vector3f(meshInstance->xMax, meshInstance->yMax, meshInstance->zMax);
    }

    const moho::math::Vector3f center(
      (bounds.Min.X() + bounds.Max.X()) * 0.5f,
      (bounds.Min.Y() + bounds.Max.Y()) * 0.5f,
      (bounds.Min.Z() + bounds.Max.Z()) * 0.5f
    );

    // Bounding-sphere radius: the distance from the centre to the max corner.
    const float dx = bounds.Max.X() - center.X();
    const float dy = bounds.Max.Y() - center.Y();
    const float dz = bounds.Max.Z() - center.Z();
    const float radius = std::sqrt((dx * dx) + (dy * dy) + (dz * dz));

    const float eyeDistance = radius * 10.0f;
    const moho::math::Vector3f eye(
      viewOffsetHint.x * eyeDistance, viewOffsetHint.y * eyeDistance, viewOffsetHint.z * eyeDistance
    );
    const moho::math::Vector3f up(0.0f, 1.0f, 0.0f);

    camera.LookAt(eye, center, up);

    moho::math::AxisAlignedBox3f projected{};
    (void)moho::ProjectBoxByMatrix(&camera.view, &bounds, &projected);

    const float nearMagnitude = std::fabs(projected.Max.Z());
    const float farMagnitude = std::fabs(projected.Min.Z());
    const float nearDepth = std::min(nearMagnitude, farMagnitude);
    const float farDepth = std::max(nearMagnitude, farMagnitude);

    const float projectedWidth = projected.Max.X() - projected.Min.X();
    const float projectedHeight = projected.Max.Y() - projected.Min.Y();
    const float extent = std::max(projectedWidth, projectedHeight);

    if (moho::ren_ThumbnailFov > 0.0f) {
      // The map editor's perspective icon: the bounding sphere just inside the
      // field of view, seen from the hint's direction.
      const float fov = std::clamp(moho::ren_ThumbnailFov, 1.0f, 120.0f) * 3.14159265f / 180.0f;
      const float hintLength = std::sqrt(
        viewOffsetHint.x * viewOffsetHint.x + viewOffsetHint.y * viewOffsetHint.y + viewOffsetHint.z * viewOffsetHint.z
      );
      const float scale = hintLength > 0.0f ? 1.0f / hintLength : 1.0f;
      const float distance = std::max(radius, 0.01f) / std::sin(fov * 0.5f) * 1.05f;
      const moho::math::Vector3f near3(
        center.X() + viewOffsetHint.x * scale * distance,
        center.Y() + viewOffsetHint.y * scale * distance,
        center.Z() + viewOffsetHint.z * scale * distance
      );
      moho::GeomCamera3 perspective{};
      perspective.LookAt(near3, center, up);
      perspective.ViewInitPerspective(fov, fov, std::max(0.01f, distance - radius * 1.5f), distance + radius * 1.5f);
      return perspective;
    }
    camera.ViewInitOrtho(static_cast<std::int32_t>(extent), static_cast<std::int32_t>(extent), nearDepth, farDepth);
    return camera;
  }

} // namespace

namespace moho
{
  /**
   * Copies one texture-sheet shared-pointer lane and forwards the thumbnail
   * request into the active global viewport thumbnail-renderer queue.
   */
  std::uint32_t REN_RequestThumbnail(
    const RMeshBlueprint* const blueprint,
    const moho::math::Quaternionf& orientation,
    const std::uint32_t color,
    const moho::math::Vector3f& viewOffsetHint,
    std::shared_ptr<ID3DTextureSheet> outputSheet,
    const scfa::Rect2f& outputRect
  )
  {
    std::shared_ptr<ID3DTextureSheet> retainedOutputSheet(outputSheet);
    return ren_Viewport->mThumbnailRenderer.PushRequest(
      blueprint, orientation, color, viewOffsetHint, retainedOutputSheet, outputRect
    );
  }

  /**
   * Initializes thumbnail renderer resources and both intrusive request queues.
   */
  MeshThumbnailRenderer::MeshThumbnailRenderer()
    : mRenderResourcesInitialized(0)
    , mThumbnailTexture()
    , mColorTarget()
    , mDepthStencil()
    , mNextRequestId(0)
    , mPendingRequests{}
    , mCompletedRequests{}
  {
    mPendingRequests.proxy = nullptr;
    mPendingRequests.head = CreateQueueHead();
    mPendingRequests.size = 0;

    try {
      mCompletedRequests.proxy = nullptr;
      mCompletedRequests.head = CreateQueueHead();
      mCompletedRequests.size = 0;
    } catch (...) {
      delete mPendingRequests.head;
      mPendingRequests.head = nullptr;
      throw;
    }
  }

  /**
   * Releases render-target state and tears down pending/completed request queues.
   */
  MeshThumbnailRenderer::~MeshThumbnailRenderer()
  {
    ReleaseTargets();

    ClearQueue(mCompletedRequests);
    delete mCompletedRequests.head;
    mCompletedRequests.head = nullptr;
    mCompletedRequests.proxy = nullptr;

    ClearQueue(mPendingRequests);
    delete mPendingRequests.head;
    mPendingRequests.head = nullptr;
    mPendingRequests.proxy = nullptr;
  }

  /**
   * Lazily initializes thumbnail texture/render-target/depth-stencil resources.
   */
  void MeshThumbnailRenderer::EnsureTargets()
  {
    if (mRenderResourcesInitialized != 0) {
      return;
    }

    // Three 512 x 512 surfaces. The read-back texture through the gal device's CreateTexture with a
    // context of source 2, usage 3, format 2, one mip level; the colour target (format 2) and the depth-stencil
    // (format 3) through the device resources' CreateRenderTarget and CreateDepthStencil.
    CD3DDevice* const device = D3D_GetDevice();
    if (device == nullptr || device->GetResources() == nullptr || device->GetGalDevice() == nullptr) {
      return;
    }
    ID3DDeviceResources* const resources = device->GetResources();
    scfa::gal::TextureContext context;
    context.source_ = 2;
    context.usage_ = 3;
    context.format_ = 2;
    context.mipmapLevels_ = 1;
    context.width_ = kThumbnailSurfaceSize;
    context.height_ = kThumbnailSurfaceSize;
    mThumbnailTexture = device->GetGalDevice()->CreateTexture(&context);
    ID3DDeviceResources::RenderTargetHandle colorTarget;
    (void)resources->CreateRenderTarget(colorTarget, kThumbnailSurfaceSize, kThumbnailSurfaceSize, 2);
    mColorTarget = colorTarget;
    ID3DDeviceResources::DepthStencilHandle depthStencil;
    (void)resources->CreateDepthStencil(depthStencil, kThumbnailSurfaceSize, kThumbnailSurfaceSize, 3);
    mDepthStencil = depthStencil;
    mRenderResourcesInitialized = 1;
  }

  /**
   * Releases render-target/depth-stencil ownership and marks targets as uninitialized.
   */
  void MeshThumbnailRenderer::ReleaseTargets()
  {
    mThumbnailTexture.reset();
    mColorTarget.reset();
    mDepthStencil.reset();
    mRenderResourcesInitialized = 0;
  }

  /**
   * Assigns one monotonic request id, snapshots request payload, and pushes it
   * onto the pending thumbnail queue.
   */
  std::uint32_t MeshThumbnailRenderer::EnqueuePreparedRequest(
    MeshInstance* const meshInstance,
    const GeomCamera3& camera,
    const moho::math::Quaternionf& orientation,
    const std::uint32_t color,
    const scfa::Rect2f& outputRect,
    const std::shared_ptr<ID3DTextureSheet>& outputSheet
  )
  {
    const std::uint32_t requestId = mNextRequestId++;
    MeshThumbnail request(camera, requestId, meshInstance, orientation, color, outputRect, outputSheet);
    InsertBefore(mPendingRequests, mPendingRequests.head, request);
    return requestId;
  }

  /**
   * Builds a mesh instance from blueprint input, derives one thumbnail camera
   * transform, then forwards to prepared-request enqueue.
   */
  std::uint32_t MeshThumbnailRenderer::PushRequest(
    const RMeshBlueprint* const blueprint,
    const moho::math::Quaternionf& orientation,
    const std::uint32_t color,
    const moho::math::Vector3f& viewOffsetHint,
    const std::shared_ptr<ID3DTextureSheet>& outputSheet,
    const scfa::Rect2f& outputRect
  )
  {
    MeshInstance* meshInstance = nullptr;
    MeshRenderer* const meshRenderer = MeshRenderer::GetInstance();
    if (meshRenderer != nullptr && blueprint != nullptr) {
      const moho::math::Vector3f unitScale{1.0f, 1.0f, 1.0f};
      meshInstance = meshRenderer->CreateMeshInstance(
        0, static_cast<std::int32_t>(color), blueprint, unitScale, false, std::shared_ptr<MeshMaterial>()
      );
    }

    if (meshInstance != nullptr) {
      meshInstance->UpdateInterpolatedFields();
    }

    const GeomCamera3 camera = BuildThumbnailCamera(meshInstance, viewOffsetHint);
    return EnqueuePreparedRequest(meshInstance, camera, orientation, color, outputRect, outputSheet);
  }

  /**
   * Processes all currently pending requests and moves successfully rendered
   * entries to the completed queue.
   */
  void MeshThumbnailRenderer::ProcessPendingRequests()
  {
    if (mPendingRequests.head == nullptr || mPendingRequests.size == 0) {
      return;
    }

    EnsureTargets();

    MeshThumbnailNode* node = mPendingRequests.head->next;
    while (node != mPendingRequests.head) {
      MeshThumbnailNode* const next = node->next;
      if (RenderThumbnail(node->value)) {
        InsertBefore(mCompletedRequests, mCompletedRequests.head, node->value);
      }

      DetachNode(node);
      if (mPendingRequests.size > 0) {
        --mPendingRequests.size;
      }
      delete node;
      node = next;
    }
  }

  /**
   * Renders one queued thumbnail entry and writes it into the destination texture sheet.
   */
  bool MeshThumbnailRenderer::RenderThumbnail(
    MeshThumbnail& request
  )
  {
    if (request.meshInstance == nullptr) {
      return false;
    }

    VTransform stance{};
    stance.orient_ = request.orientation;
    stance.pos_ = {0.0f, 0.0f, 0.0f};
    request.meshInstance->SetStance(stance, stance);

    MeshRenderer* const meshRenderer = MeshRenderer::GetInstance();
    if (meshRenderer != nullptr && mColorTarget && mDepthStencil) {
      meshRenderer->RenderThumbnail(request.camera, request.meshInstance, mColorTarget.get(), mDepthStencil.get());
    }

    delete request.meshInstance;
    request.meshInstance = nullptr;

    // The colour target read back into the thumbnail texture (GetRenderTargetData), then that
    // copied into the output sheet's rectangle (UpdateSurface, no source rect): the rectangle is the
    // request's 0..1 rect times the sheet's dimensions.
    const std::shared_ptr<ID3DTextureSheet> sheet = request.outputSheet;
    scfa::gal::Device* const gal = scfa::gal::Device::GetInstance();
    if (sheet && mColorTarget && mThumbnailTexture && gal != nullptr) {
      moho::math::Vector3f dimensions{};
      (void)sheet->GetDimensions(&dimensions);
      RECT destination{};
      destination.left = static_cast<LONG>(request.outputRect.x0 * dimensions.x);
      destination.top = static_cast<LONG>(request.outputRect.z0 * dimensions.y);
      destination.right = static_cast<LONG>(request.outputRect.x1 * dimensions.x);
      destination.bottom = static_cast<LONG>(request.outputRect.z1 * dimensions.y);
      ID3DRenderTarget::SurfaceHandle surface;
      (void)mColorTarget->GetSurface(surface);
      gal->GetRenderTargetData(surface, mThumbnailTexture);
      ID3DTextureSheet::TextureHandle texture;
      (void)sheet->GetTexture(texture);
      gal->UpdateSurface(mThumbnailTexture, texture, nullptr, &destination);
    }
    return true;
  }

  void MeshThumbnailRenderer::ClearQueue(
    MeshThumbnailQueue& queue
  )
  {
    if (queue.head == nullptr) {
      queue.size = 0;
      return;
    }

    MeshThumbnailNode* node = queue.head->next;
    while (node != queue.head) {
      MeshThumbnailNode* const next = node->next;
      DetachNode(node);
      delete node;
      node = next;
    }

    queue.head->next = queue.head;
    queue.head->prev = queue.head;
    queue.size = 0;
  }

} // namespace moho

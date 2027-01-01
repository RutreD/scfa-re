// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/render/RangeGpuRenderer.h"

#include "scfa/gal/Device.hpp"
#include "scfa/gal/GpuDriven.h"
#include "scfa/gal/IndexBuffer.hpp"
#include "scfa/gal/VertexBuffer.hpp"
#include "moho/console/CConCommand.h"
#include "moho/render/GpuPathSettings.h"
#include "moho/render/RangeGpuShader.h"
#include "moho/render/RangeRenderer.h"
#include "moho/render/camera/GeomCamera3.h"

namespace moho
{
  int ren_GpuRanges = -1;

  TConVar<int> gTConVar_ren_GpuRanges(
    "ren_GpuRanges",
    "Stencil range rings with one instanced draw per batch from a GPU buffer instead of the range effect. "
    "-1 (auto, the default) turns it on where the backend has verified this path, 1 wherever it can, 0 never.",
    &ren_GpuRanges
  );

  namespace
  {
    struct RangeConstants
    {
      scfa::gal::Matrix view;
      scfa::gal::Matrix projection;
      std::uint32_t firstPayload;
      std::uint32_t unused[3];
    };
    static_assert(sizeof(RangeConstants) == 144, "RangeConstants");
    static_assert(sizeof(SRangeExtractionPayload) == 16, "payloads are uploaded as RangePayload");

    /**
     * Floats per ring-template vertex: position, then the inner/outer radius coefficients.
     */
    constexpr std::uint32_t kCylinderVertexFloats = 5U;
  } // namespace

  RangeGpuRenderer& RangeGpuRenderer::Get()
  {
    static RangeGpuRenderer sRenderer;
    return sRenderer;
  }

  bool RangeGpuRenderer::IsActive()
  {
    if (!GpuPathEnabled(ren_GpuRanges, scfa::gal::kGpuPathRanges, scfa::gal::kGpuFeatureVertexPulling)) {
      return false;
    }
    scfa::gal::Device* const device = scfa::gal::Device::GetInstance();
    if (device == nullptr) {
      return false;
    }
    if (device != mDevice) {
      mDevice = device;
      mProgram.reset();
      mCylinder.reset();
      mCylinderSource = nullptr;
      mCylinderGeneration = ~0ULL;
      mPayloadStream.Reset();
      mPayloadBuffer = nullptr;
      mSupported = false;
      if ((device->GetGpuDrivenFeatures() & scfa::gal::kGpuFeatureVertexPulling) != 0U) {
        scfa::gal::GpuProgramDesc desc{};
        desc.name = "CastRange";
        desc.source = kRangeGpuShaderSource;
        desc.sourceBytes = sizeof(kRangeGpuShaderSource) - 1U;
        desc.vertexEntry = "CastRangeVS";
        desc.pixelEntry = "CastRangePS";
        // range.fx "Cast": no colour writes, cull none, depth test less without writes, two-sided
        // stencil counting z-failures (+1 clockwise, -1 counter-clockwise, wrapping) into the low
        // seven bits, skipping pixels whose bit 7 is set (ref 0xFF, mask 0x80, notequal); a skipped
        // clockwise face zeroes the low bits.
        desc.blend = scfa::gal::GpuBlend::Opaque;
        desc.colorWriteMask = 0x00U;
        desc.depthTest = true;
        desc.depthWrite = false;
        desc.depthFunc = scfa::gal::GpuCompare::Less;
        desc.depthClip = true;
        desc.cullBackFaces = false;
        desc.stencil.enable = true;
        desc.stencil.readMask = 0x80U;
        desc.stencil.writeMask = 0x7FU;
        desc.stencil.reference = 0xFFU;
        desc.stencil.front = {
          scfa::gal::GpuStencilOp::Zero,
          scfa::gal::GpuStencilOp::Increment,
          scfa::gal::GpuStencilOp::Keep,
          scfa::gal::GpuCompare::NotEqual
        };
        desc.stencil.back = {
          scfa::gal::GpuStencilOp::Keep,
          scfa::gal::GpuStencilOp::Decrement,
          scfa::gal::GpuStencilOp::Keep,
          scfa::gal::GpuCompare::NotEqual
        };
        mProgram = device->CreateGpuProgram(desc);
        mSupported = mProgram != nullptr;
      }
    }
    return mSupported;
  }

  bool RangeGpuRenderer::RefreshCylinder(
    RangeRenderer& renderer
  )
  {
    scfa::gal::VertexBuffer* const source = renderer.mGeometry.mVertexBuffer.get();
    if (source == nullptr) {
      return false;
    }
    // The buffer's address alone does not say the template is the same: `Init` frees the old buffer
    // and the new one, written for the next map's heights, can land at that address.
    const std::uint64_t generation = RangeRenderer::TemplateGeneration();
    if (source == mCylinderSource && generation == mCylinderGeneration && mCylinder != nullptr) {
      return true;
    }
    // The ring template exactly as `RangeRenderer::Init` wrote it: read back from the buffer the
    // effect path draws, so it carries the same map heights.
    const auto vertexCount = static_cast<std::uint32_t>(renderer.mVertexCount);
    const void* const vertices = source->Lock(0U, 0U, scfa::gal::MohoD3DLockFlags::ReadOnly);
    if (vertices == nullptr) {
      return false;
    }
    scfa::gal::GpuBufferDesc desc{};
    desc.name = "RangeCylinder";
    desc.stride = sizeof(float);
    desc.capacity = vertexCount * kCylinderVertexFloats;
    mCylinder = mDevice->CreateGpuBuffer(desc);
    if (mCylinder != nullptr) {
      mDevice->UpdateGpuBuffer(*mCylinder, 0U, desc.capacity, vertices);
    }
    source->Unlock();
    mCylinderSource = source;
    mCylinderGeneration = generation;
    return mCylinder != nullptr;
  }

  bool RangeGpuRenderer::Upload(
    RangeRenderer& renderer,
    const std::span<const SRangeExtractionPayload> payloads
  )
  {
    if (!mSupported || mDevice == nullptr || renderer.mGeometry.mIndexBuffer == nullptr || !RefreshCylinder(renderer)) {
      return false;
    }
    if (payloads.empty()) {
      return true;
    }
    mPayloadBuffer = mPayloadStream.Update(payloads.data(), payloads.size());
    return mPayloadBuffer != nullptr;
  }

  void RangeGpuRenderer::Cast(
    const RangeRenderer& renderer,
    const GeomCamera3& camera,
    const std::uint32_t first,
    const std::uint32_t count
  )
  {
    if (count == 0U || mPayloadBuffer == nullptr) {
      return;
    }
    RangeConstants constants{};
    constants.view = camera.view;
    constants.projection = camera.projection;
    constants.firstPayload = first;

    scfa::gal::GpuDrawCall call{};
    call.program = mProgram.get();
    call.bindings.constants = &constants;
    call.bindings.constantBytes = sizeof(constants);
    call.bindings.readBuffers[0] = mCylinder.get();
    call.bindings.readBuffers[1] = mPayloadBuffer;
    call.indexBuffer = renderer.mGeometry.mIndexBuffer.get();
    call.vertexCountPerInstance = static_cast<std::uint32_t>(renderer.mIndexCount);
    call.instanceCount = count;
    mDevice->DrawGpuProgram(call);
  }
} // namespace moho

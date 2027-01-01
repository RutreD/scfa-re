// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/render/GroundInterface.h"

#include <utility>

#include "scfa/core/utils/Logging.h"
#include "scfa/gal/DepthStencilTarget.hpp"
#include "scfa/gal/DepthStencilTargetContext.hpp"
#include "scfa/gal/Device.hpp"
#include "scfa/gal/GpuDriven.h"
#include "moho/console/CConCommand.h"
#include "moho/math/IVector2.h"
#include "moho/math/VMatrix4.h"
#include "moho/misc/ID3DDeviceResources.h"
#include "moho/render/BoundDepthSupport.h"
#include "moho/render/ID3DDepthStencil.h"
#include "moho/render/camera/EyeRelative.h"
#include "moho/render/d3d/CD3DDepthStencil.h"
#include "moho/render/d3d/CD3DDevice.h"

namespace moho
{
  /**
   * Added in our engine implementation: see GroundInterface.h.
   */
  static int ren_GroundInterface = 1;

  namespace
  {
    TConVar<int> gTConVar_ren_GroundInterface(
      "ren_GroundInterface",
      "Direct3D 12 and Vulkan: with grass, snow, ambient occlusion, bounce light or cloud shadows on, range rings draw "
      "over them (under units, as ever) and grass does not hide order lines. 1 on (default), 0 the plain order.",
      &ren_GroundInterface
    );

    constexpr std::uint32_t kDepthFormat = 3U; // the head's own depth and stencil format

    constexpr char kShaderSource[] = R"hlsl(
cbuffer GroundConstants : register(b0)
{
    row_major float4x4 InverseViewProjection; // without the camera's position: world - eye = p.xyz / p.w
    float4 View; // the view's left, top, width, height in pixels
};
StructuredBuffer<float> Kept : register(t0);
RWStructuredBuffer<float> KeptOut : register(u0);
Texture2D<float4> Frame : register(t4);
#ifdef __spirv__
[[vk::binding(10, 0)]]
#endif
Texture2D<float> SceneDepth : register(t6);

static const float kStanding = 2.0; // past any depth: something stands here

uint KeptAt(float2 pixel)
{
    const uint2 local = (uint2)clamp(pixel - View.xy, 0.0, View.zw - 1.0);
    return local.y * (uint)View.z + local.x;
}

[numthreads(8, 8, 1)]
void CopyDepthCS(uint3 id : SV_DispatchThreadID)
{
    if (any(id.xy >= (uint2)View.zw)) {
        return;
    }
    KeptOut[id.y * (uint)View.z + id.x] = SceneDepth.Load(int3(int2(View.xy) + int2(id.xy), 0));
}

float DistanceAt(uint2 pixel, float depth)
{
    const float2 local = (float2(pixel) + 0.5) / View.zw;
    const float4 p = mul(float4(local.x * 2.0 - 1.0, 1.0 - local.y * 2.0, depth, 1.0), InverseViewProjection);
    return length(p.xyz / p.w);
}

// Something stands on the ground where the frame is now nearer than the terrain was, by more than snow raises it.
[numthreads(8, 8, 1)]
void MarkUnitsCS(uint3 id : SV_DispatchThreadID)
{
    if (any(id.xy >= (uint2)View.zw)) {
        return;
    }
    const uint index = id.y * (uint)View.z + id.x;
    const float terrain = KeptOut[index];
    const float now = SceneDepth.Load(int3(int2(View.xy) + int2(id.xy), 0));
    if (now < terrain) {
        const float far = DistanceAt(id.xy, terrain);
        if (far - DistanceAt(id.xy, now) > 0.12 + far * 0.0005) {
            KeptOut[index] = kStanding;
        }
    }
}

float4 ViewVS(uint vertexId : SV_VertexID) : SV_Position
{
    const float2 corner = float2((vertexId << 1) & 2, vertexId & 2);
    return float4(corner * float2(2.0, -2.0) + float2(-1.0, 1.0), 0.0, 1.0);
}

float PutDepthPS(float4 position : SV_Position) : SV_Depth
{
    return Kept[KeptAt(position.xy)];
}

float4 RestoreUnitsPS(float4 position : SV_Position) : SV_Target
{
    if (Kept[KeptAt(position.xy)] < 1.5) {
        discard;
    }
    return Frame.Load(int3(int2(position.xy), 0));
}
)hlsl";

    struct GroundConstants
    {
      VMatrix4 inverseViewProjection;
      float view[4];
    };
    static_assert(sizeof(GroundConstants) == 80, "GroundConstants matches the shader's cbuffer");

    [[nodiscard]] GroundConstants ConstantsFor(
      const int view[4]
    )
    {
      GroundConstants constants{};
      for (int i = 0; i < 4; ++i) {
        constants.view[i] = static_cast<float>(view[i]);
      }
      return constants;
    }
  } // namespace

  GroundInterface& GroundInterface::Get()
  {
    static GroundInterface sGroundInterface;
    return sGroundInterface;
  }

  bool GroundInterface::IsActive()
  {
    if (ren_GroundInterface <= 0) {
      return false;
    }
    scfa::gal::Device* const device = scfa::gal::Device::GetInstance();
    if (device == nullptr) {
      return false;
    }
    if (device != mDevice) {
      *this = GroundInterface();
      mDevice = device;
      constexpr std::uint32_t kNeeded = scfa::gal::kGpuFeatureVertexPulling | scfa::gal::kGpuFeatureCompute;
      if (BackendReadsBoundDepth(*device) && (device->GetGpuDrivenFeatures() & kNeeded) == kNeeded) {
        scfa::gal::GpuProgramDesc compute{};
        compute.source = kShaderSource;
        compute.sourceBytes = sizeof(kShaderSource) - 1U;
        compute.name = "GroundCopyDepth";
        compute.computeEntry = "CopyDepthCS";
        mCopyProgram = device->CreateGpuProgram(compute);
        compute.name = "GroundMarkUnits";
        compute.computeEntry = "MarkUnitsCS";
        mMarkProgram = device->CreateGpuProgram(compute);

        scfa::gal::GpuProgramDesc draw{};
        draw.source = kShaderSource;
        draw.sourceBytes = sizeof(kShaderSource) - 1U;
        draw.vertexEntry = "ViewVS";
        draw.name = "GroundPutDepth";
        draw.pixelEntry = "PutDepthPS";
        draw.colorWriteMask = 0U;
        draw.depthTest = true;
        draw.depthWrite = true;
        draw.depthFunc = scfa::gal::GpuCompare::Always;
        mDepthProgram = device->CreateGpuProgram(draw);
        draw.name = "GroundRestoreUnits";
        draw.pixelEntry = "RestoreUnitsPS";
        draw.colorWriteMask = 0x0FU;
        draw.depthTest = false;
        draw.depthWrite = false;
        mRestoreProgram = device->CreateGpuProgram(draw);
      }
      mSupported =
        mCopyProgram != nullptr && mMarkProgram != nullptr && mDepthProgram != nullptr && mRestoreProgram != nullptr;
    }
    return mSupported;
  }

  void GroundInterface::BeginView(
    const int head,
    const int x,
    const int y,
    const int width,
    const int height
  )
  {
    mHead = head;
    mView[0] = x;
    mView[1] = y;
    mView[2] = width;
    mView[3] = height;
    mTerrainKept = false;
    mBelowKept = false;
  }

  void GroundInterface::ReleaseTargets()
  {
    mDepth.reset();
    mBelowKept = false;
  }

  bool GroundInterface::CopyDepth(
    std::shared_ptr<scfa::gal::GpuBuffer>& into,
    std::uint32_t& capacity
  )
  {
    if (mHead < 0 || mView[2] < 8 || mView[3] < 8) {
      return false;
    }
    const std::uint32_t needed = static_cast<std::uint32_t>(mView[2]) * static_cast<std::uint32_t>(mView[3]);
    if (into == nullptr || capacity < needed) {
      scfa::gal::GpuBufferDesc desc{};
      desc.name = "GroundDepth";
      desc.stride = sizeof(float);
      desc.capacity = needed;
      desc.shaderWrite = true;
      into = mDevice->CreateGpuBuffer(desc);
      capacity = into != nullptr ? needed : 0U;
      if (into == nullptr) {
        return false;
      }
    }
    const GroundConstants constants = ConstantsFor(mView);
    scfa::gal::GpuDispatch copy{};
    copy.program = mCopyProgram.get();
    copy.bindings.constants = &constants;
    copy.bindings.constantBytes = sizeof(constants);
    copy.bindings.writeBuffers[0] = into.get();
    copy.bindings.readBoundDepth = true;
    copy.groupsX = (static_cast<std::uint32_t>(mView[2]) + 7U) / 8U;
    copy.groupsY = (static_cast<std::uint32_t>(mView[3]) + 7U) / 8U;
    mDevice->DispatchGpuProgram(copy);
    return true;
  }

  bool GroundInterface::KeepTerrain()
  {
    mTerrainKept = mSupported && CopyDepth(mTerrain, mTerrainCapacity);
    return mTerrainKept;
  }

  void GroundInterface::MarkUnits(
    const GeomCamera3& camera
  )
  {
    if (!mTerrainKept) {
      return;
    }
    GroundConstants constants = ConstantsFor(mView);
    constants.inverseViewProjection = EyeRelativeInverseViewProjection(camera);
    scfa::gal::GpuDispatch mark{};
    mark.program = mMarkProgram.get();
    mark.bindings.constants = &constants;
    mark.bindings.constantBytes = sizeof(constants);
    mark.bindings.writeBuffers[0] = mTerrain.get();
    mark.bindings.readBoundDepth = true;
    mark.groupsX = (static_cast<std::uint32_t>(mView[2]) + 7U) / 8U;
    mark.groupsY = (static_cast<std::uint32_t>(mView[3]) + 7U) / 8U;
    mDevice->DispatchGpuProgram(mark);
  }

  void GroundInterface::BindView(
    ID3DDepthStencil* const depth
  ) const
  {
    CD3DDevice* const device = D3D_GetDevice();
    device->SetRenderTarget1(device->mRenderTargetLocks[mHead].get(), depth, false, 0, 1.0f, 0);
    math::Vector2i position(mView[0], mView[1]);
    math::Vector2i size(mView[2], mView[3]);
    device->SetViewport(&position, &size, 0.0f, 1.0f);
  }

  void GroundInterface::KeepBelowGrass()
  {
    CD3DDevice* const device = D3D_GetDevice();
    if (!mSupported || device == nullptr || mHead < 0 || device->mDepthStencilLocks[mHead] == nullptr) {
      return;
    }
    ID3DDepthStencil::SurfaceHandle head{};
    (void)device->mDepthStencilLocks[mHead]->GetSurface(head);
    if (!head || head->GetContext() == nullptr || !CopyDepth(mBelow, mBelowCapacity)) {
      return;
    }
    const std::uint32_t width = head->GetContext()->width_;
    const std::uint32_t height = head->GetContext()->height_;
    if (mDepth == nullptr || mDepthWidth != width || mDepthHeight != height) {
      mDepth.reset();
      // sampled: the one-pass range rings (RangeFieldRenderer) read the bound depth
      const scfa::gal::DepthStencilTargetContext context(width, height, kDepthFormat, true);
      if (const ID3DDepthStencil::SurfaceHandle surface = scfa::gal::DepthStencilTarget::Create(context)) {
        mDepth = std::make_shared<CD3DDepthStencil>(device, surface);
      }
      mDepthWidth = width;
      mDepthHeight = height;
      if (mDepth == nullptr) {
        scfa::Warnf("Ground interface: no %ux%u depth target; grass hides order lines", width, height);
        return;
      }
    }
    BindView(mDepth.get());
    mDevice->Clear(false, false, true, 0U, 1.0f, 0); // the rings count in the stencil from 0
    const GroundConstants constants = ConstantsFor(mView);
    scfa::gal::GpuDrawCall put{};
    put.program = mDepthProgram.get();
    put.bindings.constants = &constants;
    put.bindings.constantBytes = sizeof(constants);
    put.bindings.readBuffers[0] = mBelow.get();
    put.vertexCountPerInstance = 3U;
    put.instanceCount = 1U;
    mDevice->DrawGpuProgram(put);
    BindView(device->mDepthStencilLocks[mHead].get());
    mBelowKept = true;
  }

  void GroundInterface::RestoreUnits(
    scfa::gal::RenderTarget& frame
  )
  {
    if (!mTerrainKept) {
      return;
    }
    const GroundConstants constants = ConstantsFor(mView);
    scfa::gal::GpuDrawCall restore{};
    restore.program = mRestoreProgram.get();
    restore.bindings.constants = &constants;
    restore.bindings.constantBytes = sizeof(constants);
    restore.bindings.readBuffers[0] = mTerrain.get();
    restore.bindings.targets[0] = &frame;
    restore.vertexCountPerInstance = 3U;
    restore.instanceCount = 1U;
    mDevice->DrawGpuProgram(restore);
  }

  GroundInterface::DepthScope::DepthScope()
  {
    GroundInterface& ground = Get();
    CD3DDevice* const device = D3D_GetDevice();
    if (!ground.mBelowKept || ground.mDepth == nullptr || device == nullptr) {
      return;
    }
    // swapped in the head's own slot, so a pass that binds the head again keeps it
    mSaved = std::exchange(device->mDepthStencilLocks[ground.mHead], ground.mDepth);
    ground.BindView(ground.mDepth.get());
  }

  GroundInterface::DepthScope::~DepthScope()
  {
    if (mSaved == nullptr) {
      return;
    }
    GroundInterface& ground = Get();
    CD3DDevice* const device = D3D_GetDevice();
    device->mDepthStencilLocks[ground.mHead] = std::move(mSaved);
    ground.BindView(device->mDepthStencilLocks[ground.mHead].get());
  }
} // namespace moho

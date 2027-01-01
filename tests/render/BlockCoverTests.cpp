// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later

// Added in our engine implementation (ren_HitMarksRate): a colour worked out for a block of 2x2 pixels tells which of
// them take it (CoverOfBlock, src/moho/render/SnowBlocks.h). A Direct3D 12 device draws with a colour for each block,
// and only the pixel named may change: the software one, or a graphics card. Skipped where none can shade so.

#include <cstdint>
#include <utility>

#include <gtest/gtest.h>

#include <d3d12.h>
#include <d3dcompiler.h>
#include <dxgi1_4.h>
#include <wrl/client.h>

#include "moho/render/SnowBlocks.h"

using Microsoft::WRL::ComPtr;

namespace
{
  constexpr UINT kSide = 8U;
  constexpr UINT kRow = D3D12_TEXTURE_DATA_PITCH_ALIGNMENT;

  /**
   * One root constant: which pixel of its block a colour is for, as snowblocks::Packed.
   */
  constexpr char kShader[] = SCFA_SNOW_BLOCKS_HLSL R"hlsl(
cbuffer Turn : register(b0) { float turn; };
float4 VS(uint id : SV_VertexID) : SV_Position { return float4(id == 1 ? 3 : -1, id == 2 ? -3 : 1, 0, 1); }
float4 PS(float4 position : SV_Position, out uint covers : SV_Coverage) : SV_Target
{
    covers = CoverOfBlock(PlaceInBlock(turn));
    return OfABlock(position) ? 1.0 : 0.5;
}
)hlsl";

  /**
   * The software device where it can shade blocks, else the first graphics card that can; null when none can.
   */
  [[nodiscard]] ComPtr<ID3D12Device> DeviceThatShadesInBlocks()
  {
    ComPtr<IDXGIFactory4> factory;
    if (FAILED(::CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) {
      return nullptr;
    }
    const auto open = [](IDXGIAdapter* const adapter) {
      ComPtr<ID3D12Device> device;
      D3D12_FEATURE_DATA_D3D12_OPTIONS6 options{};
      const bool shades = SUCCEEDED(::D3D12CreateDevice(adapter, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device))) &&
        SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS6, &options, sizeof(options))) &&
        options.VariableShadingRateTier >= D3D12_VARIABLE_SHADING_RATE_TIER_2;
      return shades ? device : nullptr;
    };
    ComPtr<IDXGIAdapter> adapter;
    if (SUCCEEDED(factory->EnumWarpAdapter(IID_PPV_ARGS(&adapter)))) {
      if (ComPtr<ID3D12Device> device = open(adapter.Get()); device != nullptr) {
        return device;
      }
    }
    for (UINT i = 0U; factory->EnumAdapters(i, adapter.ReleaseAndGetAddressOf()) == S_OK; ++i) {
      if (ComPtr<ID3D12Device> device = open(adapter.Get()); device != nullptr) {
        return device;
      }
    }
    return nullptr;
  }
} // namespace

TEST(
  SnowBlockCover,
  EachBitIsItsPixel
)
{
  const ComPtr<ID3D12Device> device = DeviceThatShadesInBlocks();
  if (device == nullptr) {
    GTEST_SKIP() << "no Direct3D 12 device here shades by a picture of rates";
  }

  ComPtr<ID3DBlob> vertex;
  ComPtr<ID3DBlob> pixel;
  ComPtr<ID3DBlob> errors;
  constexpr std::size_t kLength = sizeof(kShader) - 1U;
  ASSERT_HRESULT_SUCCEEDED(
    D3DCompile(kShader, kLength, "cover", nullptr, nullptr, "VS", "vs_5_0", 0U, 0U, &vertex, &errors)
  );
  ASSERT_HRESULT_SUCCEEDED(
    D3DCompile(kShader, kLength, "cover", nullptr, nullptr, "PS", "ps_5_0", 0U, 0U, &pixel, &errors)
  );
  D3D12_ROOT_PARAMETER parameter{};
  parameter.ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
  parameter.Constants.Num32BitValues = 1U;
  D3D12_ROOT_SIGNATURE_DESC signatureDesc{};
  signatureDesc.NumParameters = 1U;
  signatureDesc.pParameters = &parameter;
  ComPtr<ID3DBlob> packed;
  ASSERT_HRESULT_SUCCEEDED(
    ::D3D12SerializeRootSignature(&signatureDesc, D3D_ROOT_SIGNATURE_VERSION_1, &packed, &errors)
  );
  ComPtr<ID3D12RootSignature> signature;
  ASSERT_HRESULT_SUCCEEDED(
    device->CreateRootSignature(0U, packed->GetBufferPointer(), packed->GetBufferSize(), IID_PPV_ARGS(&signature))
  );
  D3D12_GRAPHICS_PIPELINE_STATE_DESC pipelineDesc{};
  pipelineDesc.pRootSignature = signature.Get();
  pipelineDesc.VS = {vertex->GetBufferPointer(), vertex->GetBufferSize()};
  pipelineDesc.PS = {pixel->GetBufferPointer(), pixel->GetBufferSize()};
  pipelineDesc.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
  pipelineDesc.SampleMask = 0xFFFFFFFFU;
  pipelineDesc.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
  pipelineDesc.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
  pipelineDesc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
  pipelineDesc.NumRenderTargets = 1U;
  pipelineDesc.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
  pipelineDesc.SampleDesc.Count = 1U;
  ComPtr<ID3D12PipelineState> pipeline;
  ASSERT_HRESULT_SUCCEEDED(device->CreateGraphicsPipelineState(&pipelineDesc, IID_PPV_ARGS(&pipeline)));

  D3D12_HEAP_PROPERTIES heap{};
  heap.Type = D3D12_HEAP_TYPE_DEFAULT;
  D3D12_RESOURCE_DESC targetDesc{};
  targetDesc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
  targetDesc.Width = kSide;
  targetDesc.Height = kSide;
  targetDesc.DepthOrArraySize = 1U;
  targetDesc.MipLevels = 1U;
  targetDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
  targetDesc.SampleDesc.Count = 1U;
  targetDesc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
  ComPtr<ID3D12Resource> target;
  ASSERT_HRESULT_SUCCEEDED(device->CreateCommittedResource(
    &heap, D3D12_HEAP_FLAG_NONE, &targetDesc, D3D12_RESOURCE_STATE_RENDER_TARGET, nullptr, IID_PPV_ARGS(&target)
  ));
  const D3D12_DESCRIPTOR_HEAP_DESC viewsDesc{D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 1U, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0U};
  ComPtr<ID3D12DescriptorHeap> views;
  ASSERT_HRESULT_SUCCEEDED(device->CreateDescriptorHeap(&viewsDesc, IID_PPV_ARGS(&views)));
  const D3D12_CPU_DESCRIPTOR_HANDLE view = views->GetCPUDescriptorHandleForHeapStart();
  device->CreateRenderTargetView(target.Get(), nullptr, view);
  heap.Type = D3D12_HEAP_TYPE_READBACK;
  D3D12_RESOURCE_DESC resultDesc{};
  resultDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
  resultDesc.Width = static_cast<UINT64>(kRow) * kSide * 4U;
  resultDesc.Height = 1U;
  resultDesc.DepthOrArraySize = 1U;
  resultDesc.MipLevels = 1U;
  resultDesc.SampleDesc.Count = 1U;
  resultDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
  ComPtr<ID3D12Resource> result;
  ASSERT_HRESULT_SUCCEEDED(device->CreateCommittedResource(
    &heap, D3D12_HEAP_FLAG_NONE, &resultDesc, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&result)
  ));

  ComPtr<ID3D12CommandQueue> queue;
  ComPtr<ID3D12CommandAllocator> allocator;
  ComPtr<ID3D12GraphicsCommandList5> list;
  ComPtr<ID3D12Fence> fence;
  const D3D12_COMMAND_QUEUE_DESC queueDesc{};
  ASSERT_HRESULT_SUCCEEDED(device->CreateCommandQueue(&queueDesc, IID_PPV_ARGS(&queue)));
  ASSERT_HRESULT_SUCCEEDED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator)));
  ASSERT_HRESULT_SUCCEEDED(
    device->CreateCommandList(0U, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), pipeline.Get(), IID_PPV_ARGS(&list))
  );
  ASSERT_HRESULT_SUCCEEDED(device->CreateFence(0U, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)));

  const D3D12_VIEWPORT viewport{0.0f, 0.0f, static_cast<float>(kSide), static_cast<float>(kSide), 0.0f, 1.0f};
  const D3D12_RECT scissor{0, 0, static_cast<LONG>(kSide), static_cast<LONG>(kSide)};
  list->SetGraphicsRootSignature(signature.Get());
  list->RSSetViewports(1U, &viewport);
  list->RSSetScissorRects(1U, &scissor);
  list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
  list->RSSetShadingRate(D3D12_SHADING_RATE_2X2, nullptr);
  for (UINT turn = 0U; turn < 4U; ++turn) {
    constexpr float kBlack[4]{};
    list->OMSetRenderTargets(1U, &view, FALSE, nullptr);
    list->ClearRenderTargetView(view, kBlack, 0U, nullptr);
    const float packedPlace = moho::snowblocks::Packed({turn & 1U, turn >> 1U});
    list->SetGraphicsRoot32BitConstants(0U, 1U, &packedPlace, 0U);
    list->DrawInstanced(3U, 1U, 0U, 0U);
    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Transition = {
      target.Get(),
      D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,
      D3D12_RESOURCE_STATE_RENDER_TARGET,
      D3D12_RESOURCE_STATE_COPY_SOURCE
    };
    list->ResourceBarrier(1U, &barrier);
    D3D12_TEXTURE_COPY_LOCATION from{};
    from.pResource = target.Get();
    from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    D3D12_TEXTURE_COPY_LOCATION to{};
    to.pResource = result.Get();
    to.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    to.PlacedFootprint = {
      static_cast<UINT64>(kRow) * kSide * turn, {DXGI_FORMAT_R8G8B8A8_UNORM, kSide, kSide, 1U, kRow}
    };
    list->CopyTextureRegion(&to, 0U, 0U, 0U, &from, nullptr);
    std::swap(barrier.Transition.StateBefore, barrier.Transition.StateAfter);
    list->ResourceBarrier(1U, &barrier);
  }
  ASSERT_HRESULT_SUCCEEDED(list->Close());
  ID3D12CommandList* const lists[] = {list.Get()};
  queue->ExecuteCommandLists(1U, lists);
  ASSERT_HRESULT_SUCCEEDED(queue->Signal(fence.Get(), 1U));
  ASSERT_HRESULT_SUCCEEDED(fence->SetEventOnCompletion(1U, nullptr)); // no event: returns when it is reached

  void* mapped = nullptr;
  ASSERT_HRESULT_SUCCEEDED(result->Map(0U, nullptr, &mapped));
  const auto* const bytes = static_cast<const std::uint8_t*>(mapped);
  for (UINT turn = 0U; turn < 4U; ++turn) {
    for (UINT y = 0U; y < kSide; ++y) {
      for (UINT x = 0U; x < kSide; ++x) {
        const bool named = (x & 1U) == (turn & 1U) && (y & 1U) == turn >> 1U;
        // 255: the colour was one for a block
        EXPECT_EQ(bytes[(turn * kSide + y) * kRow + 4U * x], named ? 255U : 0U)
          << "turn " << turn << ", pixel " << x << ", " << y;
      }
    }
  }
  result->Unmap(0U, nullptr);
}

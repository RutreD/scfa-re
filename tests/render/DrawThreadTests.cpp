// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later

// Added in our engine implementation: d3d_DrawThread (scfa/gal/backends/d3d12/CommandRecorderD3D12.h). The same frames
// recorded straight into the command list and through the second thread, on the software Direct3D 12 device: the
// pictures must be the same byte for byte, a failure must reach the frame thread, and nothing recorded may be lost.

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

#include <gtest/gtest.h>

#include <d3d12.h>
#include <d3dcompiler.h>
#include <dxgi1_4.h>
#include <wrl/client.h>

#include "scfa/gal/backends/d3d12/CommandRecorderD3D12.h"
#include "scfa/gal/backends/d3d12/ShowAhead.h"

using Microsoft::WRL::ComPtr;
using scfa::gal::d3d12::CommandRecorder;

namespace
{
  constexpr UINT kSize = 64U;
  constexpr UINT kPitch = 256U;
  constexpr UINT kFrames = 6U;
  constexpr UINT kDraws = 3000U;
  constexpr UINT64 kPictureBytes = static_cast<UINT64>(kPitch) * kSize;
  constexpr UINT kWorkBytes = 4096U;
  constexpr UINT64 kFrameBytes =
    kPictureBytes + kWorkBytes + kPitch * 4U; // the picture, the compute work, its copy's row

  constexpr char kShader[] = R"(
cbuffer Colour : register(b0) { float4 colour; };
float4 VS(uint id : SV_VertexID) : SV_Position { return float4(id == 1 ? 3 : -1, id == 2 ? -3 : 1, 0, 1); }
float4 PS(float4 position : SV_Position) : SV_Target { return float4(colour.rgb, 0.4) + position.xyxy * 0.001; }
float4 MeshVS(float3 position : POSITION, float shift : SHIFT) : SV_Position { return float4(position + shift, 1); }

ByteAddressBuffer read : register(t0);
RWByteAddressBuffer work : register(u0);
[numthreads(16, 1, 1)]
void CS(uint id : SV_DispatchThreadID)
{
  work.Store(id * 4, work.Load(id * 4) * 3 + read.Load(id % 64 * 4) + asuint(colour.x) + id);
}
)";

  D3D12_RESOURCE_DESC BufferDesc(
    const UINT64 bytes
  )
  {
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    desc.Width = bytes;
    desc.Height = 1U;
    desc.DepthOrArraySize = 1U;
    desc.MipLevels = 1U;
    desc.SampleDesc.Count = 1U;
    desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    return desc;
  }

  /**
   * A software device with what one small frame needs.
   */
  struct Gpu
  {
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12Fence> fence;
    std::array<ComPtr<ID3D12CommandAllocator>, kFrames + 1U> allocators;
    ComPtr<ID3D12GraphicsCommandList> list;
    ComPtr<ID3D12RootSignature> signature;
    ComPtr<ID3D12PipelineState> pipeline;
    ComPtr<ID3D12DescriptorHeap> targets;
    ComPtr<ID3D12Resource> target;
    ComPtr<ID3D12Resource> colours; // upload memory, 256 bytes a draw
    ComPtr<ID3D12Resource> result;  // readback memory, `kFrameBytes` a frame
    // What the other kinds of call need: compute work on a buffer, a small mesh with depth, indirect draws, a query.
    ComPtr<ID3D12RootSignature> workSignature;
    ComPtr<ID3D12PipelineState> workPipeline;
    ComPtr<ID3D12PipelineState> meshPipeline;
    ComPtr<ID3D12CommandSignature> indirect;
    ComPtr<ID3D12DescriptorHeap> tables;
    ComPtr<ID3D12DescriptorHeap> depths;
    ComPtr<ID3D12Resource> depth;
    ComPtr<ID3D12Resource> work;
    ComPtr<ID3D12Resource> workCopy;
    ComPtr<ID3D12Resource> mesh; // upload memory: 3 corners, 2 shifts, 3 indices, the indirect arguments
    ComPtr<ID3D12QueryHeap> queries;

    ComPtr<ID3D12Resource> Buffer(
      const D3D12_HEAP_TYPE type,
      const UINT64 bytes,
      const D3D12_RESOURCE_STATES state,
      const D3D12_RESOURCE_FLAGS flags = D3D12_RESOURCE_FLAG_NONE
    ) const
    {
      D3D12_HEAP_PROPERTIES heap{};
      heap.Type = type;
      D3D12_RESOURCE_DESC desc = BufferDesc(bytes);
      desc.Flags = flags;
      ComPtr<ID3D12Resource> buffer;
      EXPECT_HRESULT_SUCCEEDED(
        device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, state, nullptr, IID_PPV_ARGS(&buffer))
      );
      return buffer;
    }

    bool Make()
    {
      ComPtr<IDXGIFactory4> factory;
      ComPtr<IDXGIAdapter> warp;
      if (
        FAILED(::CreateDXGIFactory1(IID_PPV_ARGS(&factory))) || FAILED(factory->EnumWarpAdapter(IID_PPV_ARGS(&warp))) ||
        FAILED(::D3D12CreateDevice(warp.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device)))
      ) {
        return false;
      }
      const D3D12_COMMAND_QUEUE_DESC queueDesc{};
      EXPECT_HRESULT_SUCCEEDED(device->CreateCommandQueue(&queueDesc, IID_PPV_ARGS(&queue)));
      EXPECT_HRESULT_SUCCEEDED(device->CreateFence(0U, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)));
      for (ComPtr<ID3D12CommandAllocator>& allocator : allocators) {
        EXPECT_HRESULT_SUCCEEDED(
          device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator))
        );
      }
      EXPECT_HRESULT_SUCCEEDED(
        device->CreateCommandList(0U, D3D12_COMMAND_LIST_TYPE_DIRECT, allocators[0].Get(), nullptr, IID_PPV_ARGS(&list))
      );
      MakePipeline();
      MakeTarget();
      colours = Buffer(D3D12_HEAP_TYPE_UPLOAD, 256ULL * kDraws, D3D12_RESOURCE_STATE_GENERIC_READ);
      result = Buffer(D3D12_HEAP_TYPE_READBACK, kFrameBytes * kFrames, D3D12_RESOURCE_STATE_COPY_DEST);
      MakeWork();
      MakeMesh();
      std::uint8_t* bytes = nullptr;
      EXPECT_HRESULT_SUCCEEDED(colours->Map(0U, nullptr, reinterpret_cast<void**>(&bytes)));
      for (UINT draw = 0U; draw < kDraws; ++draw) {
        const float colour[4] = {
          static_cast<float>(draw % 7U) / 7.0f,
          static_cast<float>(draw % 11U) / 11.0f,
          static_cast<float>(draw % 13U) / 13.0f,
          1.0f
        };
        std::memcpy(bytes + static_cast<std::size_t>(draw) * 256U, colour, sizeof(colour));
      }
      colours->Unmap(0U, nullptr);
      return !::testing::Test::HasFailure();
    }

    void MakePipeline()
    {
      D3D12_ROOT_PARAMETER parameter{};
      parameter.ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
      const D3D12_ROOT_SIGNATURE_DESC signatureDesc{
        1U, &parameter, 0U, nullptr, D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT
      };
      ComPtr<ID3DBlob> blob;
      EXPECT_HRESULT_SUCCEEDED(
        ::D3D12SerializeRootSignature(&signatureDesc, D3D_ROOT_SIGNATURE_VERSION_1, &blob, nullptr)
      );
      EXPECT_HRESULT_SUCCEEDED(
        device->CreateRootSignature(0U, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&signature))
      );
      const ComPtr<ID3DBlob> vertex = Compile("VS", "vs_5_0");
      const ComPtr<ID3DBlob> pixel = Compile("PS", "ps_5_0");
      D3D12_GRAPHICS_PIPELINE_STATE_DESC desc{};
      desc.pRootSignature = signature.Get();
      desc.VS = {vertex->GetBufferPointer(), vertex->GetBufferSize()};
      desc.PS = {pixel->GetBufferPointer(), pixel->GetBufferSize()};
      // The order of the draws shows in the picture: each is mixed over the ones before it.
      D3D12_RENDER_TARGET_BLEND_DESC& blend = desc.BlendState.RenderTarget[0];
      blend.BlendEnable = TRUE;
      blend.SrcBlend = D3D12_BLEND_BLEND_FACTOR;
      blend.DestBlend = D3D12_BLEND_INV_SRC_ALPHA;
      blend.BlendOp = D3D12_BLEND_OP_ADD;
      blend.SrcBlendAlpha = D3D12_BLEND_ONE;
      blend.DestBlendAlpha = D3D12_BLEND_ZERO;
      blend.BlendOpAlpha = D3D12_BLEND_OP_ADD;
      blend.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
      desc.SampleMask = ~0U;
      desc.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
      desc.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
      desc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
      desc.NumRenderTargets = 1U;
      desc.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
      desc.SampleDesc.Count = 1U;
      EXPECT_HRESULT_SUCCEEDED(device->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(&pipeline)));

      const ComPtr<ID3DBlob> meshVertex = Compile("MeshVS", "vs_5_0");
      desc.VS = {meshVertex->GetBufferPointer(), meshVertex->GetBufferSize()};
      const D3D12_INPUT_ELEMENT_DESC elements[] = {
        {"POSITION", 0U, DXGI_FORMAT_R32G32B32_FLOAT, 0U, 0U, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0U},
        {"SHIFT", 0U, DXGI_FORMAT_R32_FLOAT, 1U, 0U, D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA, 1U},
      };
      desc.InputLayout = {elements, 2U};
      desc.DSVFormat = DXGI_FORMAT_D24_UNORM_S8_UINT;
      desc.DepthStencilState.DepthEnable = TRUE;
      desc.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
      desc.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS;
      desc.DepthStencilState.StencilEnable = TRUE;
      desc.DepthStencilState.StencilReadMask = 0xFFU;
      desc.DepthStencilState.FrontFace = {
        D3D12_STENCIL_OP_KEEP, D3D12_STENCIL_OP_KEEP, D3D12_STENCIL_OP_KEEP, D3D12_COMPARISON_FUNC_EQUAL
      };
      desc.DepthStencilState.BackFace = desc.DepthStencilState.FrontFace;
      EXPECT_HRESULT_SUCCEEDED(device->CreateGraphicsPipelineState(&desc, IID_PPV_ARGS(&meshPipeline)));
    }

    static ComPtr<ID3DBlob> Compile(
      const char* const entry,
      const char* const profile
    )
    {
      ComPtr<ID3DBlob> code;
      EXPECT_HRESULT_SUCCEEDED(
        ::D3DCompile(kShader, sizeof(kShader) - 1U, nullptr, nullptr, nullptr, entry, profile, 0U, 0U, &code, nullptr)
      );
      return code;
    }

    void MakeWork()
    {
      const D3D12_DESCRIPTOR_RANGE range{D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 1U, 0U, 0U, 0U};
      D3D12_ROOT_PARAMETER parameters[3]{};
      parameters[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
      parameters[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
      parameters[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
      parameters[2].DescriptorTable = {1U, &range};
      const D3D12_ROOT_SIGNATURE_DESC signatureDesc{3U, parameters, 0U, nullptr, D3D12_ROOT_SIGNATURE_FLAG_NONE};
      ComPtr<ID3DBlob> blob;
      EXPECT_HRESULT_SUCCEEDED(
        ::D3D12SerializeRootSignature(&signatureDesc, D3D_ROOT_SIGNATURE_VERSION_1, &blob, nullptr)
      );
      EXPECT_HRESULT_SUCCEEDED(
        device->CreateRootSignature(0U, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&workSignature))
      );
      const ComPtr<ID3DBlob> code = Compile("CS", "cs_5_0");
      D3D12_COMPUTE_PIPELINE_STATE_DESC desc{};
      desc.pRootSignature = workSignature.Get();
      desc.CS = {code->GetBufferPointer(), code->GetBufferSize()};
      EXPECT_HRESULT_SUCCEEDED(device->CreateComputePipelineState(&desc, IID_PPV_ARGS(&workPipeline)));
      work = Buffer(
        D3D12_HEAP_TYPE_DEFAULT, kWorkBytes, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS
      );
      workCopy = Buffer(D3D12_HEAP_TYPE_DEFAULT, kWorkBytes, D3D12_RESOURCE_STATE_COMMON);
      const D3D12_DESCRIPTOR_HEAP_DESC heapDesc{
        D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 1U, D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, 0U
      };
      EXPECT_HRESULT_SUCCEEDED(device->CreateDescriptorHeap(&heapDesc, IID_PPV_ARGS(&tables)));
      D3D12_UNORDERED_ACCESS_VIEW_DESC view{};
      view.Format = DXGI_FORMAT_R32_TYPELESS;
      view.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
      view.Buffer.NumElements = kWorkBytes / 4U;
      view.Buffer.Flags = D3D12_BUFFER_UAV_FLAG_RAW;
      device->CreateUnorderedAccessView(work.Get(), nullptr, &view, tables->GetCPUDescriptorHandleForHeapStart());
      const D3D12_QUERY_HEAP_DESC queryDesc{D3D12_QUERY_HEAP_TYPE_TIMESTAMP, 1U, 0U};
      EXPECT_HRESULT_SUCCEEDED(device->CreateQueryHeap(&queryDesc, IID_PPV_ARGS(&queries)));
    }

    /**
     * What `mesh` holds.
     */
    struct Mesh
    {
      float corners[3][3] = {{-0.9f, -0.9f, 0.3f}, {0.2f, 0.8f, 0.6f}, {0.7f, -0.7f, 0.4f}};
      float shifts[2] = {0.0f, 0.15f};
      std::uint32_t indices[3] = {0U, 1U, 2U};
      D3D12_DRAW_INDEXED_ARGUMENTS draws[2] = {{3U, 1U, 0U, 0, 1U}, {3U, 2U, 0U, 0, 0U}};
      std::uint32_t drawCount = 2U;
    };

    void MakeMesh()
    {
      mesh = Buffer(D3D12_HEAP_TYPE_UPLOAD, sizeof(Mesh), D3D12_RESOURCE_STATE_GENERIC_READ);
      void* bytes = nullptr;
      EXPECT_HRESULT_SUCCEEDED(mesh->Map(0U, nullptr, &bytes));
      const Mesh contents{};
      std::memcpy(bytes, &contents, sizeof(contents));
      mesh->Unmap(0U, nullptr);
      D3D12_INDIRECT_ARGUMENT_DESC argument{};
      argument.Type = D3D12_INDIRECT_ARGUMENT_TYPE_DRAW_INDEXED;
      const D3D12_COMMAND_SIGNATURE_DESC desc{sizeof(D3D12_DRAW_INDEXED_ARGUMENTS), 1U, &argument, 0U};
      EXPECT_HRESULT_SUCCEEDED(device->CreateCommandSignature(&desc, nullptr, IID_PPV_ARGS(&indirect)));

      D3D12_HEAP_PROPERTIES heap{};
      heap.Type = D3D12_HEAP_TYPE_DEFAULT;
      D3D12_RESOURCE_DESC depthDesc = target->GetDesc();
      depthDesc.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
      depthDesc.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
      EXPECT_HRESULT_SUCCEEDED(device->CreateCommittedResource(
        &heap, D3D12_HEAP_FLAG_NONE, &depthDesc, D3D12_RESOURCE_STATE_DEPTH_WRITE, nullptr, IID_PPV_ARGS(&depth)
      ));
      const D3D12_DESCRIPTOR_HEAP_DESC heapDesc{
        D3D12_DESCRIPTOR_HEAP_TYPE_DSV, 1U, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0U
      };
      EXPECT_HRESULT_SUCCEEDED(device->CreateDescriptorHeap(&heapDesc, IID_PPV_ARGS(&depths)));
      device->CreateDepthStencilView(depth.Get(), nullptr, depths->GetCPUDescriptorHandleForHeapStart());
    }

    void MakeTarget()
    {
      D3D12_HEAP_PROPERTIES heap{};
      heap.Type = D3D12_HEAP_TYPE_DEFAULT;
      D3D12_RESOURCE_DESC desc = BufferDesc(kSize);
      desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
      desc.Height = kSize;
      desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
      desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
      desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
      EXPECT_HRESULT_SUCCEEDED(device->CreateCommittedResource(
        &heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_RENDER_TARGET, nullptr, IID_PPV_ARGS(&target)
      ));
      const D3D12_DESCRIPTOR_HEAP_DESC heapDesc{
        D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 1U, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0U
      };
      EXPECT_HRESULT_SUCCEEDED(device->CreateDescriptorHeap(&heapDesc, IID_PPV_ARGS(&targets)));
      device->CreateRenderTargetView(target.Get(), nullptr, targets->GetCPUDescriptorHandleForHeapStart());
    }

    void Wait(
      const std::uint64_t serial
    ) const
    {
      EXPECT_HRESULT_SUCCEEDED(fence->SetEventOnCompletion(serial, nullptr)); // no event: returns when it is reached
    }

    [[nodiscard]] std::vector<std::uint8_t> Pictures() const
    {
      std::vector<std::uint8_t> pictures(kFrameBytes * kFrames);
      void* bytes = nullptr;
      EXPECT_HRESULT_SUCCEEDED(result->Map(0U, nullptr, &bytes));
      std::memcpy(pictures.data(), bytes, pictures.size());
      result->Unmap(0U, nullptr);
      return pictures;
    }
  };

  D3D12_RESOURCE_BARRIER Change(
    ID3D12Resource* const resource,
    const D3D12_RESOURCE_STATES before,
    const D3D12_RESOURCE_STATES after
  )
  {
    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Transition = {resource, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, before, after};
    return barrier;
  }

  /**
   * The kinds of call `RecordFrame` leaves out: compute, a mesh with depth and stencil, indirect draws, buffer copies.
   */
  void RecordOtherCalls(
    CommandRecorder& recorder,
    const Gpu& gpu,
    const UINT frame
  )
  {
    ID3D12DescriptorHeap* const heaps[1] = {gpu.tables.Get()};
    recorder.SetDescriptorHeaps(1U, heaps);
    D3D12_RESOURCE_BARRIER barrier =
      Change(gpu.work.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
    recorder.ResourceBarrier(1U, &barrier);
    // More barriers than a block of the stream holds: the record gets a block of its own.
    D3D12_RESOURCE_BARRIER apart{};
    apart.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
    apart.UAV.pResource = gpu.work.Get();
    const std::vector<D3D12_RESOURCE_BARRIER> many(5000U, apart);
    const D3D12_GPU_VIRTUAL_ADDRESS colours = gpu.colours->GetGPUVirtualAddress();
    recorder.SetComputeRootSignature(gpu.workSignature.Get());
    recorder.SetPipelineState(gpu.workPipeline.Get());
    recorder.SetComputeRootDescriptorTable(2U, gpu.tables->GetGPUDescriptorHandleForHeapStart());
    for (UINT turn = 0U; turn < 4U; ++turn) {
      recorder.SetComputeRootConstantBufferView(0U, colours + 256ULL * (frame + turn + 1U));
      recorder.SetComputeRootShaderResourceView(1U, colours + 256ULL * turn);
      recorder.Dispatch(kWorkBytes / 4U / 16U, 1U, 1U);
      recorder.ResourceBarrier(turn == 0U ? static_cast<UINT>(many.size()) : 1U, many.data());
    }

    const D3D12_CPU_DESCRIPTOR_HANDLE view = gpu.targets->GetCPUDescriptorHandleForHeapStart();
    const D3D12_CPU_DESCRIPTOR_HANDLE depth = gpu.depths->GetCPUDescriptorHandleForHeapStart();
    recorder.OMSetRenderTargets(1U, &view, FALSE, &depth);
    constexpr D3D12_CLEAR_FLAGS kBoth = D3D12_CLEAR_FLAG_DEPTH | D3D12_CLEAR_FLAG_STENCIL;
    recorder.ClearDepthStencilView(depth, kBoth, 1.0f, 1U, 0U, nullptr);
    const D3D12_RECT half{0, 0, static_cast<LONG>(kSize), static_cast<LONG>(20U + frame * 4U)};
    recorder.ClearDepthStencilView(depth, D3D12_CLEAR_FLAG_STENCIL, 1.0f, 2U, 1U, &half);
    const D3D12_RECT whole{0, 0, static_cast<LONG>(kSize), static_cast<LONG>(kSize)};
    recorder.RSSetScissorRects(1U, &whole);
    recorder.SetGraphicsRootSignature(gpu.signature.Get());
    recorder.SetPipelineState(gpu.meshPipeline.Get());
    recorder.SetGraphicsRootConstantBufferView(0U, colours + 256ULL * (frame + 40U));
    recorder.IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    const D3D12_GPU_VIRTUAL_ADDRESS mesh = gpu.mesh->GetGPUVirtualAddress();
    const D3D12_VERTEX_BUFFER_VIEW vertices[2] = {
      {mesh + offsetof(Gpu::Mesh, corners), sizeof(Gpu::Mesh::corners), sizeof(float) * 3U},
      {mesh + offsetof(Gpu::Mesh, shifts), sizeof(Gpu::Mesh::shifts), sizeof(float)},
    };
    recorder.IASetVertexBuffers(0U, 2U, vertices);
    const D3D12_INDEX_BUFFER_VIEW indices{
      mesh + offsetof(Gpu::Mesh, indices), sizeof(Gpu::Mesh::indices), DXGI_FORMAT_R32_UINT
    };
    recorder.IASetIndexBuffer(&indices);
    recorder.OMSetStencilRef(2U);
    recorder.DrawIndexedInstanced(3U, 2U, 0U, 0, 0U);
    recorder.OMSetStencilRef(1U);
    recorder.ExecuteIndirect(
      gpu.indirect.Get(), 2U, gpu.mesh.Get(), offsetof(Gpu::Mesh, draws), gpu.mesh.Get(), offsetof(Gpu::Mesh, drawCount)
    );

    recorder.EndQuery(gpu.queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 0U);
    barrier = Change(gpu.work.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
    recorder.ResourceBarrier(1U, &barrier);
    barrier = Change(gpu.workCopy.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST);
    recorder.ResourceBarrier(1U, &barrier);
    recorder.CopyResource(gpu.workCopy.Get(), gpu.work.Get());
    const UINT64 place = kFrameBytes * frame + kPictureBytes;
    recorder.CopyBufferRegion(gpu.result.Get(), place, gpu.work.Get(), 0U, kWorkBytes);
    barrier = Change(gpu.workCopy.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COPY_SOURCE);
    recorder.ResourceBarrier(1U, &barrier);
    recorder.CopyBufferRegion(gpu.result.Get(), place + kWorkBytes, gpu.workCopy.Get(), 64U * frame, kPitch);
    // The time itself differs in every run, so it goes where the pictures aren't compared: over the copy's last bytes.
    recorder.ResolveQueryData(
      gpu.queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 0U, 1U, gpu.result.Get(), kFrameBytes * (frame + 1U) - 8U
    );
    const D3D12_RESOURCE_BARRIER back[2] = {
      Change(gpu.work.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_COMMON),
      Change(gpu.workCopy.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_COMMON),
    };
    recorder.ResourceBarrier(2U, back);
  }

  /**
   * Draws, copies and barriers of one frame, through the recorder.
   */
  void RecordFrame(
    CommandRecorder& recorder,
    const Gpu& gpu,
    const UINT frame
  )
  {
    const D3D12_CPU_DESCRIPTOR_HANDLE view = gpu.targets->GetCPUDescriptorHandleForHeapStart();
    const FLOAT clear[4] = {0.1f * static_cast<float>(frame), 0.2f, 0.3f, 1.0f};
    recorder.OMSetRenderTargets(1U, &view, FALSE, nullptr);
    recorder.ClearRenderTargetView(view, clear, 0U, nullptr);
    const D3D12_VIEWPORT viewport{0.0f, 0.0f, static_cast<float>(kSize), static_cast<float>(kSize), 0.0f, 1.0f};
    for (UINT draw = 0U; draw < kDraws; ++draw) {
      // Set again for every draw, as the device does, so that the filter has something to leave out.
      recorder.SetGraphicsRootSignature(gpu.signature.Get());
      recorder.SetPipelineState(gpu.pipeline.Get());
      recorder.IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
      recorder.RSSetViewports(1U, &viewport);
      const LONG x = static_cast<LONG>((draw * 5U + frame) % 40U);
      const LONG y = static_cast<LONG>((draw * 3U) % 48U);
      const D3D12_RECT scissor{x, y, x + 24, y + 16};
      recorder.RSSetScissorRects(1U, &scissor);
      const FLOAT factor[4] = {0.5f, 0.25f * static_cast<float>(draw % 4U), 0.75f, 1.0f};
      recorder.OMSetBlendFactor(factor);
      recorder.SetGraphicsRootConstantBufferView(0U, gpu.colours->GetGPUVirtualAddress() + 256ULL * (draw / 2U));
      recorder.DrawInstanced(3U, 1U, 0U, 0U);
    }
    RecordOtherCalls(recorder, gpu, frame);
    D3D12_RESOURCE_BARRIER barrier =
      Change(gpu.target.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE);
    recorder.ResourceBarrier(1U, &barrier);
    D3D12_TEXTURE_COPY_LOCATION from{};
    from.pResource = gpu.target.Get();
    from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    D3D12_TEXTURE_COPY_LOCATION to{};
    to.pResource = gpu.result.Get();
    to.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    to.PlacedFootprint = {kFrameBytes * frame, {DXGI_FORMAT_R8G8B8A8_UNORM, kSize, kSize, 1U, kPitch}};
    recorder.CopyTextureRegion(&to, 0U, 0U, 0U, &from, nullptr);
    std::swap(barrier.Transition.StateBefore, barrier.Transition.StateAfter);
    recorder.ResourceBarrier(1U, &barrier);
  }

  enum class Way
  {
    Direct,
    Thread,
    TurnedEveryFrame,
  };

  /**
   * All frames one way; the last one is left to Shutdown when `leaveLast`.
   */
  std::vector<std::uint8_t> Play(
    const Way way,
    const bool filtering,
    const bool leaveLast = false
  )
  {
    Gpu gpu;
    if (!gpu.Make()) {
      return {};
    }
    CommandRecorder recorder;
    recorder.Initialize(gpu.list.Get(), gpu.queue.Get(), gpu.fence.Get());
    recorder.SetThreaded(way == Way::Thread);
    recorder.SetFiltering(filtering);
    for (UINT frame = 0U; frame < kFrames; ++frame) {
      RecordFrame(recorder, gpu, frame);
      EXPECT_HRESULT_SUCCEEDED(recorder.Close());
      recorder.Execute();
      EXPECT_HRESULT_SUCCEEDED(recorder.Signal(frame + 1U));
      EXPECT_HRESULT_SUCCEEDED(recorder.Reset(gpu.allocators[frame + 1U].Get(), nullptr));
      if (way == Way::TurnedEveryFrame) {
        recorder.SetThreaded(frame % 2U == 0U);
        EXPECT_EQ(recorder.Threaded(), frame % 2U == 0U);
      }
    }
    if (!leaveLast) {
      recorder.Drain();
      EXPECT_HRESULT_SUCCEEDED(recorder.TakeError());
    }
    recorder.Shutdown();
    gpu.Wait(kFrames);
    std::vector<std::uint8_t> pictures = gpu.Pictures();
    for (UINT frame = 1U; frame <= kFrames; ++frame) {
      std::uint64_t& time = *reinterpret_cast<std::uint64_t*>(pictures.data() + kFrameBytes * frame - 8U);
      EXPECT_NE(time, 0U) << "the time of frame " << frame;
      time = 0U;
    }
    return pictures;
  }
} // namespace

// The Windows job on GitHub sets the name, so that there the device can't be missing unnoticed.
#define NO_DEVICE()                                                                                                    \
  if (::GetEnvironmentVariableA("SCFA_WARP12_NEEDED", nullptr, 0U) != 0U) {                                            \
    FAIL() << "no software Direct3D 12 device";                                                                        \
  }                                                                                                                    \
  GTEST_SKIP() << "no software Direct3D 12 device"

TEST(
  DrawThread,
  SamePicturesOnEitherThread
)
{
  const std::vector<std::uint8_t> direct = Play(Way::Direct, false);
  if (direct.empty() && !HasFailure()) {
    NO_DEVICE();
  }
  ASSERT_FALSE(direct.empty());
  // The frames differ from each other, so one that is lost or drawn twice shows.
  EXPECT_NE(std::memcmp(direct.data(), direct.data() + kFrameBytes, kPictureBytes), 0);
  EXPECT_NE(std::memcmp(direct.data() + kPictureBytes, direct.data() + kFrameBytes + kPictureBytes, kWorkBytes), 0);
  for (const bool filtering : {false, true}) {
    EXPECT_EQ(direct, Play(Way::Direct, filtering)) << "direct, filtering " << filtering;
    EXPECT_EQ(direct, Play(Way::Thread, filtering)) << "thread, filtering " << filtering;
    EXPECT_EQ(direct, Play(Way::TurnedEveryFrame, filtering)) << "turned every frame, filtering " << filtering;
  }
  EXPECT_EQ(direct, Play(Way::Thread, true, true)) << "the end left to Shutdown";
}

TEST(
  DrawThread,
  FailuresReachTheFrameThread
)
{
  Gpu gpu;
  if (!gpu.Make()) {
    NO_DEVICE();
  }
  CommandRecorder recorder;
  recorder.Initialize(gpu.list.Get(), gpu.queue.Get(), gpu.fence.Get());
  recorder.SetThreaded(true);
  EXPECT_HRESULT_SUCCEEDED(recorder.Close());
  static_cast<void>(recorder.Close()); // a closed list can't be closed again: the second thread finds that out
  recorder.Execute();                  // left out, as the frame thread stops before it when it records itself
  static_cast<void>(recorder.Signal(1U));
  recorder.Drain();
  gpu.Wait(1U); // whoever waits for the submission still gets on
  EXPECT_EQ(gpu.device->GetDeviceRemovedReason(), S_OK);
  EXPECT_HRESULT_FAILED(recorder.TakeError());
  EXPECT_HRESULT_SUCCEEDED(recorder.TakeError()) << "reported once";
}

namespace
{
  /**
   * What a call in the stream saw.
   */
  struct Seen
  {
    ID3D12Fence* fence = nullptr;
    DWORD thread = 0U;
    unsigned int calls = 0U;
    unsigned int executed = 0U;
    bool signalled = false; // the signal recorded behind the call had already been made
  };

  void Look(
    void* const context,
    const bool executed
  ) noexcept
  {
    auto& seen = *static_cast<Seen*>(context);
    seen.thread = ::GetCurrentThreadId();
    ++seen.calls;
    seen.executed += executed ? 1U : 0U;
    seen.signalled = seen.signalled || seen.fence->GetCompletedValue() >= seen.calls;
  }
} // namespace

TEST(
  DrawThread,
  ACallRunsBehindItsListAndBeforeItsSignal
)
{
  for (const bool threaded : {false, true}) {
    Gpu gpu;
    if (!gpu.Make()) {
      NO_DEVICE();
    }
    Seen seen;
    seen.fence = gpu.fence.Get();
    CommandRecorder recorder;
    recorder.Initialize(gpu.list.Get(), gpu.queue.Get(), gpu.fence.Get());
    recorder.SetThreaded(threaded);
    for (UINT frame = 0U; frame < kFrames; ++frame) {
      RecordFrame(recorder, gpu, frame);
      EXPECT_HRESULT_SUCCEEDED(recorder.Close());
      recorder.Execute();
      recorder.Call(&Look, &seen);
      EXPECT_HRESULT_SUCCEEDED(recorder.Signal(frame + 1U));
      EXPECT_HRESULT_SUCCEEDED(recorder.Reset(gpu.allocators[frame + 1U].Get(), nullptr));
    }
    recorder.Drain();
    EXPECT_HRESULT_SUCCEEDED(recorder.TakeError());
    gpu.Wait(kFrames);
    EXPECT_EQ(seen.calls, kFrames);
    EXPECT_EQ(seen.executed, kFrames);
    EXPECT_FALSE(seen.signalled) << "threaded " << threaded;
    EXPECT_EQ(seen.thread != ::GetCurrentThreadId(), threaded);
    // A list that was left out is told to the call, which still runs: somebody waits for it.
    EXPECT_HRESULT_SUCCEEDED(recorder.Close());
    if (threaded) {
      static_cast<void>(recorder.Close());
      recorder.Execute();
      recorder.Call(&Look, &seen);
      recorder.Drain();
      EXPECT_EQ(seen.calls, kFrames + 1U);
      EXPECT_EQ(seen.executed, kFrames);
      EXPECT_HRESULT_FAILED(recorder.TakeError());
    }
    recorder.Shutdown();
  }
}

TEST(
  DrawThread,
  ShowsAFrameAheadOnlyWhenNothingElseTimesIt
)
{
  using scfa::gal::d3d12::ShowAheadState;
  using scfa::gal::d3d12::ShowsAhead;
  const ShowAheadState plain{.setting = 1, .threaded = true};
  EXPECT_TRUE(ShowsAhead(plain));
  ShowAheadState state = plain;
  state.setting = 0;
  EXPECT_FALSE(ShowsAhead(state));
  state = plain;
  state.threaded = false;
  EXPECT_FALSE(ShowsAhead(state));
  for (bool ShowAheadState::* const other :
       {&ShowAheadState::paced, &ShowAheadState::vsync, &ShowAheadState::fullscreen, &ShowAheadState::measured}) {
    state = plain;
    state.*other = true;
    EXPECT_FALSE(ShowsAhead(state));
  }
}

TEST(
  DrawThread,
  NeedsFourCpusUnlessAlwaysAskedFor
)
{
  using scfa::gal::d3d12::DrawThreadWanted;
  EXPECT_FALSE(DrawThreadWanted(0, 64U));
  EXPECT_FALSE(DrawThreadWanted(1, 0U)); // unknown
  EXPECT_FALSE(DrawThreadWanted(1, 3U));
  EXPECT_TRUE(DrawThreadWanted(1, 4U));
  EXPECT_TRUE(DrawThreadWanted(2, 1U));
}

TEST(
  DrawThread,
  CountsTheCpusTheGameMayUse
)
{
  DWORD_PTR before = 0U;
  DWORD_PTR all = 0U;
  ASSERT_NE(::GetProcessAffinityMask(::GetCurrentProcess(), &before, &all), FALSE);
  if (before == 0U) {
    GTEST_SKIP() << "Windows names no CPUs of a process in several processor groups";
  }
  ASSERT_NE(::SetProcessAffinityMask(::GetCurrentProcess(), before & (~before + 1U)), FALSE);
  EXPECT_EQ(scfa::gal::d3d12::UsableCpus(), 1U);
  ASSERT_NE(::SetProcessAffinityMask(::GetCurrentProcess(), before), FALSE);
  EXPECT_EQ(scfa::gal::d3d12::UsableCpus(), static_cast<unsigned int>(std::popcount(before)));
}

TEST(
  DrawThread,
  SignalsWithoutTheThreadOnceItIsDrained
)
{
  Gpu gpu;
  if (!gpu.Make()) {
    NO_DEVICE();
  }
  ASSERT_EQ(::_putenv_s("SCFA_D3D12_LIST_TIME", "1"), 0); // counts what the second thread replays
  CommandRecorder recorder;
  recorder.Initialize(gpu.list.Get(), gpu.queue.Get(), gpu.fence.Get());
  ASSERT_EQ(::_putenv_s("SCFA_D3D12_LIST_TIME", ""), 0);
  recorder.SetThreaded(true);
  EXPECT_HRESULT_SUCCEEDED(recorder.Close());
  recorder.Execute();
  recorder.Drain();
  EXPECT_EQ(recorder.TakeTiming().calls, 2U);
  // The frame's own signal: a second thread without a CPU can't hold up who waits for it.
  EXPECT_HRESULT_SUCCEEDED(recorder.Signal(1U));
  gpu.Wait(1U);
  recorder.Drain();
  EXPECT_EQ(recorder.TakeTiming().calls, 0U);
  // With commands still in the stream the signal goes behind them.
  EXPECT_HRESULT_SUCCEEDED(recorder.Reset(gpu.allocators[1U].Get(), nullptr));
  EXPECT_HRESULT_SUCCEEDED(recorder.Close());
  recorder.Execute();
  EXPECT_HRESULT_SUCCEEDED(recorder.Signal(2U));
  recorder.Drain();
  EXPECT_EQ(recorder.TakeTiming().calls, 4U);
  gpu.Wait(2U);
  EXPECT_HRESULT_SUCCEEDED(recorder.TakeError());
}

// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Host tests of ren_LightLayer's shaders (which call draws is in LightLayerPlanTests.cpp): the real HLSL of
// LightLayerShader.h and DynamicLightsShader.h runs on a software Direct3D 11 device (WARP), over level ground with a
// box on it. The points are packed and unpacked, light put into them by hand must reach the frame as the separate
// passes' blends put it there, and the lamps in the layer are compared with the lamps' own pass. With ren_LightFuse the
// layer's draw also puts the clouds' shadows of SkySimShader.h on the frame, compared with the two draws after each
// other.

#define NOMINMAX
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <DirectXMath.h>
#include <DirectXPackedVector.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "moho/render/DynamicLightsShader.h"
#include "moho/render/LightLayerShader.h"
#include "moho/render/QuadShare.h"
#include "moho/render/RayPoints.h"
#include "moho/render/RayPointsShader.h"
#include "moho/render/SkySimShader.h"

using Microsoft::WRL::ComPtr;

namespace
{
  /**
   * Odd sizes: the last blocks of the grid are cut by the view's edge.
   */
  constexpr int kWidth = 401;
  constexpr int kHeight = 243;
  constexpr int kLeft = 5; // the view's place in the target
  constexpr int kTop = 3;
  constexpr int kTargetWidth = kWidth + kLeft + 1; // room for the view at even pixels too
  constexpr int kTargetHeight = kHeight + kTop + 1;
  constexpr float kEye[3] = {500.0f, 60.0f, 460.0f};
  constexpr float kBoxLow[3] = {495.0f, 0.0f, 500.0f};
  constexpr float kBoxHigh[3] = {503.0f, 5.0f, 508.0f};
  constexpr float kFalloff = 6.25f; // ren_DynLightsBright 0.4: well seen on a frame of 0 to 1
  constexpr float kNight = 3.0f;    // open ground has four times this light at noon

  // cbuffer LayerConstants, as LightLayer.cpp fills it.
  struct LayerConstants
  {
    float inverseViewProjection[16]{};
    float viewRect[4]{kLeft, kTop, kWidth, kHeight};
    float bufferSize[4]{};
    float params[4]{};
    float rayGrid[4]{};
    float lamps[8]{4.0f, 0.7f, 1.0f, 1.0f, 0.0f}; // the fifth: the falloff on bright pixels
  };
  static_assert(sizeof(LayerConstants) == 160);

  /**
   * cbuffer LightConstants, as DynamicLights.cpp fills it.
   */
  struct LightConstants
  {
    float inverseViewProjection[16]{};
    float viewRect[4]{kLeft, kTop, kWidth, kHeight};
    float bufferSize[4]{};
    float eye[4]{kEye[0], kEye[1], kEye[2], 0.0f};
    float params[4]{4.0f, 0.0f, 0.7f, 1.0f};
    float limits[4]{1.0f, 0.0f, 0.0f, 0.0f};
    float lights[moho::kDynamicLightSlots * 2][4]{};
    std::uint32_t drawTiles[moho::kDynamicLightTileWords]{};
    std::uint32_t computeTiles[moho::kDynamicLightTileWords]{};
    float night[4]{};
    float rayGrid[4]{};
  };

  struct Scene
  {
    std::vector<float> depth;                // of the whole target
    std::vector<std::uint8_t> box;           // of the view's pixels: 1 on the box, 2 the sky
    std::vector<std::array<float, 4>> frame; // of the whole target
    float inverse[16]{};
    float spacing = 0.0f; // world units a pixel at distance 1
  };

  [[nodiscard]] Scene MakeScene()
  {
    using namespace DirectX;
    const XMVECTOR towards = XMVectorSet(0.0f, -0.8f, 0.62f, 0.0f);
    const XMMATRIX turned = XMMatrixLookToLH(XMVectorZero(), towards, XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f));
    const XMMATRIX projection =
      XMMatrixPerspectiveFovLH(0.9f, static_cast<float>(kWidth) / static_cast<float>(kHeight), 1.0f, 2000.0f);
    const XMMATRIX both = XMMatrixMultiply(turned, projection);
    const XMMATRIX inverse = XMMatrixInverse(nullptr, both);
    Scene scene;
    scene.depth.assign(static_cast<std::size_t>(kTargetWidth * kTargetHeight), 1.0f);
    scene.box.assign(static_cast<std::size_t>(kWidth * kHeight), 2U);
    scene.frame.resize(scene.depth.size());
    for (std::size_t pixel = 0; pixel < scene.frame.size(); ++pixel) {
      // colours from near black to white, all in 8 bits
      const auto level = [pixel](const std::size_t by) {
        return static_cast<float>(pixel * by % 256U) / 255.0f;
      };
      scene.frame[pixel] = {level(7U), level(13U), level(29U), 0.25f};
    }
    for (int y = 0; y < kHeight; ++y) {
      for (int x = 0; x < kWidth; ++x) {
        const float ndcX = (static_cast<float>(x) + 0.5f) / kWidth * 2.0f - 1.0f;
        const float ndcY = 1.0f - (static_cast<float>(y) + 0.5f) / kHeight * 2.0f;
        XMFLOAT3 ray{};
        XMStoreFloat3(&ray, XMVector3TransformCoord(XMVectorSet(ndcX, ndcY, 1.0f, 1.0f), inverse));
        const float to[3] = {ray.x, ray.y, ray.z};
        float along = to[1] < 0.0f ? -kEye[1] / to[1] : 1.0e30f;
        bool box = false;
        float in = 0.0f;
        float out = 1.0e30f;
        for (int axis = 0; axis < 3; ++axis) {
          const float a = (kBoxLow[axis] - kEye[axis]) / to[axis];
          const float b = (kBoxHigh[axis] - kEye[axis]) / to[axis];
          in = std::max(in, std::min(a, b));
          out = std::min(out, std::max(a, b));
        }
        if (in < out && in > 0.0f && in < along) {
          along = in;
          box = true;
        }
        if (along >= 1.0f || x < 20) {
          continue; // the sky: a strip of it on the left
        }
        XMFLOAT3 clip{};
        XMStoreFloat3(
          &clip, XMVector3TransformCoord(XMVectorSet(to[0] * along, to[1] * along, to[2] * along, 1.0f), both)
        );
        scene.depth[static_cast<std::size_t>((y + kTop) * kTargetWidth + x + kLeft)] = clip.z;
        scene.box[static_cast<std::size_t>(y * kWidth + x)] = box ? 1U : 0U;
      }
    }
    XMStoreFloat4x4(reinterpret_cast<XMFLOAT4X4*>(scene.inverse), inverse);
    scene.spacing = 2.0f / (XMVectorGetY(projection.r[1]) * kHeight);
    return scene;
  }

  struct Buffer
  {
    ComPtr<ID3D11Buffer> buffer;
    ComPtr<ID3D11UnorderedAccessView> write;
    ComPtr<ID3D11ShaderResourceView> read;
  };

  using Picture = std::vector<std::array<float, 4>>; // the view's pixels

  struct Runner
  {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    bool ready = false;

    Runner()
    {
      D3D_FEATURE_LEVEL level{};
      ready = SUCCEEDED(D3D11CreateDevice(
        nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0U, nullptr, 0U, D3D11_SDK_VERSION, &device, &level, &context
      ));
    }

    [[nodiscard]] static ComPtr<ID3DBlob> Compile(
      const std::string& source,
      const char* const entry,
      const char* const profile
    )
    {
      ComPtr<ID3DBlob> code;
      ComPtr<ID3DBlob> errors;
      if (
        FAILED(
          D3DCompile(source.data(), source.size(), "layer", nullptr, nullptr, entry, profile, 0U, 0U, &code, &errors)
        )
      ) {
        ADD_FAILURE() << entry << ": " << (errors ? static_cast<const char*>(errors->GetBufferPointer()) : "?");
      }
      return code;
    }

    [[nodiscard]] Buffer MakeBuffer(
      const std::uint32_t stride,
      const std::uint32_t elements
    ) const
    {
      const std::vector<std::uint32_t> unset(elements * stride / 4U, 0x7FC00000U); // shows a read nothing wrote
      D3D11_BUFFER_DESC desc{};
      desc.ByteWidth = elements * stride;
      desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
      desc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
      desc.StructureByteStride = stride;
      D3D11_SUBRESOURCE_DATA data{};
      data.pSysMem = unset.data();
      Buffer made;
      device->CreateBuffer(&desc, &data, &made.buffer);
      device->CreateUnorderedAccessView(made.buffer.Get(), nullptr, &made.write);
      device->CreateShaderResourceView(made.buffer.Get(), nullptr, &made.read);
      return made;
    }

    template <class T>
    [[nodiscard]] ComPtr<ID3D11Buffer> MakeConstants(
      const T& constants
    ) const
    {
      D3D11_BUFFER_DESC desc{};
      desc.ByteWidth = sizeof(T);
      desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
      D3D11_SUBRESOURCE_DATA data{};
      data.pSysMem = &constants;
      ComPtr<ID3D11Buffer> made;
      device->CreateBuffer(&desc, &data, &made);
      return made;
    }

    [[nodiscard]] ComPtr<ID3D11ShaderResourceView> MakeTexture(
      const void* const texels,
      const DXGI_FORMAT format,
      const std::uint32_t texelBytes
    ) const
    {
      D3D11_TEXTURE2D_DESC desc{};
      desc.Width = kTargetWidth;
      desc.Height = kTargetHeight;
      desc.MipLevels = 1;
      desc.ArraySize = 1;
      desc.Format = format;
      desc.SampleDesc.Count = 1;
      desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
      D3D11_SUBRESOURCE_DATA data{};
      data.pSysMem = texels;
      data.SysMemPitch = desc.Width * texelBytes;
      ComPtr<ID3D11Texture2D> texture;
      ComPtr<ID3D11ShaderResourceView> read;
      device->CreateTexture2D(&desc, &data, &texture);
      device->CreateShaderResourceView(texture.Get(), nullptr, &read);
      return read;
    }

    template <class T>
    void Dispatch(
      const std::string& source,
      const char* const entry,
      const T& constants,
      const Buffer& terms,
      const Scene* const scene,
      const std::uint32_t across,
      const std::uint32_t down
    ) const
    {
      const ComPtr<ID3DBlob> code = Compile(source, entry, "cs_5_0");
      if (code == nullptr) {
        return;
      }
      ComPtr<ID3D11ComputeShader> shader;
      device->CreateComputeShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &shader);
      const ComPtr<ID3D11Buffer> bound = MakeConstants(constants);
      context->ClearState();
      context->CSSetShader(shader.Get(), nullptr, 0U);
      context->CSSetConstantBuffers(0, 1, bound.GetAddressOf());
      if (scene != nullptr) {
        const ComPtr<ID3D11ShaderResourceView> depth =
          MakeTexture(scene->depth.data(), DXGI_FORMAT_R32_FLOAT, sizeof(float));
        context->CSSetShaderResources(6, 1, depth.GetAddressOf());
      }
      context->CSSetUnorderedAccessViews(0, 1, terms.write.GetAddressOf(), nullptr);
      context->Dispatch((across + 7U) / 8U, (down + 7U) / 8U, 1U);
      context->ClearState();
    }

    /**
     * LayerOpenCS over `points`, or LayerOpenSharedCS (`shared`): which of the cells between them no light reaches.
     */
    template <class T>
    void FindOpen(
      const std::string& source,
      const T& constants,
      const Buffer& points,
      const Buffer& open,
      const std::uint32_t across,
      const std::uint32_t down,
      const bool shared = false
    ) const
    {
      const ComPtr<ID3DBlob> code = shared
        ? Compile(source + moho::kLightLayerOpenSharedShaderSource, "LayerOpenSharedCS", "cs_5_0")
        : Compile(source, "LayerOpenCS", "cs_5_0");
      if (code == nullptr) {
        return;
      }
      ComPtr<ID3D11ComputeShader> shader;
      device->CreateComputeShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &shader);
      const ComPtr<ID3D11Buffer> bound = MakeConstants(constants);
      context->ClearState();
      context->CSSetShader(shader.Get(), nullptr, 0U);
      context->CSSetConstantBuffers(0, 1, bound.GetAddressOf());
      context->CSSetShaderResources(0, 1, points.read.GetAddressOf());
      context->CSSetUnorderedAccessViews(1, 1, open.write.GetAddressOf(), nullptr);
      const std::uint32_t each = shared ? moho::kLayerOpenShared : 8U;
      context->Dispatch((across + each - 1U) / each, (down + each - 1U) / each, 1U);
      context->ClearState();
    }

    [[nodiscard]] ComPtr<ID3D11Resource> Staging(
      ID3D11Resource* const from,
      D3D11_MAPPED_SUBRESOURCE& mapped
    ) const
    {
      ComPtr<ID3D11Resource> staging;
      ComPtr<ID3D11Texture2D> texture;
      if (SUCCEEDED(from->QueryInterface(IID_PPV_ARGS(&texture)))) {
        D3D11_TEXTURE2D_DESC desc{};
        texture->GetDesc(&desc);
        desc.BindFlags = 0U;
        desc.Usage = D3D11_USAGE_STAGING;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ComPtr<ID3D11Texture2D> copy;
        device->CreateTexture2D(&desc, nullptr, &copy);
        staging = copy;
      } else {
        ComPtr<ID3D11Buffer> buffer;
        from->QueryInterface(IID_PPV_ARGS(&buffer));
        D3D11_BUFFER_DESC desc{};
        buffer->GetDesc(&desc);
        desc.BindFlags = 0U;
        desc.MiscFlags = 0U;
        desc.Usage = D3D11_USAGE_STAGING;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ComPtr<ID3D11Buffer> copy;
        device->CreateBuffer(&desc, nullptr, &copy);
        staging = copy;
      }
      context->CopyResource(staging.Get(), from);
      EXPECT_TRUE(SUCCEEDED(context->Map(staging.Get(), 0U, D3D11_MAP_READ, 0U, &mapped)));
      return staging;
    }

    /**
     * What a composite leaves of the scene's frame; `twice` blends 2 * output * frame, else the output replaces it.
     */
    template <class T>
    [[nodiscard]] Picture Composite(
      const std::string& source,
      const char* const vertexEntry,
      const char* const pixelEntry,
      const T& constants,
      const Buffer& terms,
      const Scene& scene,
      const bool twice,
      const int left = kLeft,
      const int top = kTop
    ) const
    {
      const ComPtr<ID3DBlob> vertexCode = Compile(source, vertexEntry, "vs_5_0");
      const ComPtr<ID3DBlob> pixelCode = Compile(source, pixelEntry, "ps_5_0");
      if (vertexCode == nullptr || pixelCode == nullptr) {
        return {};
      }
      ComPtr<ID3D11VertexShader> vertex;
      ComPtr<ID3D11PixelShader> pixel;
      device->CreateVertexShader(vertexCode->GetBufferPointer(), vertexCode->GetBufferSize(), nullptr, &vertex);
      device->CreatePixelShader(pixelCode->GetBufferPointer(), pixelCode->GetBufferSize(), nullptr, &pixel);

      std::vector<std::uint32_t> bytes;
      for (const std::array<float, 4>& color : scene.frame) {
        std::uint32_t packed = 0U;
        for (int channel = 0; channel < 4; ++channel) {
          packed |= static_cast<std::uint32_t>(std::lround(color[static_cast<std::size_t>(channel)] * 255.0f))
            << (8 * channel);
        }
        bytes.push_back(packed);
      }
      D3D11_TEXTURE2D_DESC desc{};
      desc.Width = kTargetWidth;
      desc.Height = kTargetHeight;
      desc.MipLevels = 1;
      desc.ArraySize = 1;
      desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
      desc.SampleDesc.Count = 1;
      desc.BindFlags = D3D11_BIND_RENDER_TARGET;
      D3D11_SUBRESOURCE_DATA data{};
      data.pSysMem = bytes.data();
      data.SysMemPitch = desc.Width * 4U;
      ComPtr<ID3D11Texture2D> target;
      ComPtr<ID3D11RenderTargetView> targetWrite;
      device->CreateTexture2D(&desc, &data, &target);
      device->CreateRenderTargetView(target.Get(), nullptr, &targetWrite);
      const ComPtr<ID3D11ShaderResourceView> copy = MakeTexture(bytes.data(), DXGI_FORMAT_R8G8B8A8_UNORM, 4U);

      // GpuBlend::MultiplyDouble and GpuBlend::Opaque with the passes' write mask.
      D3D11_BLEND_DESC blendDesc{};
      blendDesc.RenderTarget[0].BlendEnable = twice ? TRUE : FALSE;
      blendDesc.RenderTarget[0].SrcBlend = D3D11_BLEND_DEST_COLOR;
      blendDesc.RenderTarget[0].DestBlend = D3D11_BLEND_SRC_COLOR;
      blendDesc.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
      blendDesc.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
      blendDesc.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ZERO;
      blendDesc.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
      blendDesc.RenderTarget[0].RenderTargetWriteMask = 0x07U;
      ComPtr<ID3D11BlendState> blend;
      device->CreateBlendState(&blendDesc, &blend);

      const ComPtr<ID3D11Buffer> bound = MakeConstants(constants);
      context->ClearState();
      context->OMSetRenderTargets(1, targetWrite.GetAddressOf(), nullptr);
      context->OMSetBlendState(blend.Get(), nullptr, 0xFFFFFFFFU);
      const D3D11_VIEWPORT viewport{static_cast<float>(left), static_cast<float>(top), kWidth, kHeight, 0.0f, 1.0f};
      context->RSSetViewports(1, &viewport);
      context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
      context->VSSetShader(vertex.Get(), nullptr, 0U);
      context->PSSetShader(pixel.Get(), nullptr, 0U);
      context->PSSetConstantBuffers(0, 1, bound.GetAddressOf());
      context->PSSetShaderResources(0, 1, terms.read.GetAddressOf());
      if (!twice) {
        context->PSSetShaderResources(4, 1, copy.GetAddressOf());
      }
      context->Draw(3, 0);

      D3D11_MAPPED_SUBRESOURCE mapped{};
      const ComPtr<ID3D11Resource> staging = Staging(target.Get(), mapped);
      Picture picture;
      for (int y = 0; y < kHeight; ++y) {
        const std::uint8_t* const row =
          static_cast<const std::uint8_t*>(mapped.pData) + static_cast<std::size_t>(y + top) * mapped.RowPitch;
        for (int x = 0; x < kWidth; ++x) {
          const std::uint8_t* const at = row + static_cast<std::size_t>(x + left) * 4U;
          picture.push_back({at[0] / 255.0f, at[1] / 255.0f, at[2] / 255.0f, at[3] / 255.0f});
        }
      }
      context->Unmap(staging.Get(), 0U);
      return picture;
    }
  };

  [[nodiscard]] std::string LayerSource()
  {
    return std::string(moho::kRayPointsShaderHelpers) + moho::kLightLayerShaderHelpers + moho::kQuadShareShaderHelpers +
      moho::kLightLayerShaderSource;
  }

  [[nodiscard]] LayerConstants LayerFor(
    const Scene& scene,
    const std::uint32_t step
  )
  {
    LayerConstants constants;
    std::copy(std::begin(scene.inverse), std::end(scene.inverse), constants.inverseViewProjection);
    constants.bufferSize[0] = static_cast<float>(moho::RayPointsAlong(kWidth, step));
    constants.bufferSize[1] = static_cast<float>(moho::RayPointsAlong(kHeight, step));
    constants.params[0] = 1.0f; // the frame has 8 bits a channel
    constants.rayGrid[0] = static_cast<float>(step);
    constants.rayGrid[1] = constants.rayGrid[2] = step > 2U ? static_cast<float>(step / 2U) : 0.0f;
    constants.rayGrid[3] = static_cast<float>(step) * scene.spacing;
    return constants;
  }

  /**
   * The points of `scene` with their surfaces, as LayerSurfaceCS leaves them.
   */
  [[nodiscard]] Buffer Surfaces(
    const Runner& runner,
    const Scene& scene,
    const std::uint32_t step
  )
  {
    const std::uint32_t across = moho::RayPointsAlong(kWidth, step);
    const std::uint32_t down = moho::RayPointsAlong(kHeight, step);
    Buffer points = runner.MakeBuffer(16U, moho::RayPointElements(across * down, step));
    runner.Dispatch(LayerSource(), "LayerSurfaceCS", LayerFor(scene, step), points, &scene, across, down);
    return points;
  }

  /**
   * Light put into every point: on level ground `ground`'s, on the box's sides and top none.
   */
  [[nodiscard]] std::string FillSource(
    const char* const ambient,
    const char* const lamps,
    const char* const bounce
  )
  {
    return LayerSource() + "[numthreads(8, 8, 1)] void FillCS(uint3 id : SV_DispatchThreadID) {\n" +
      "if (id.x >= (uint)BufferSize.x || id.y >= (uint)BufferSize.y) return;\n" +
      "const uint index = id.y * (uint)BufferSize.x + id.x;\n" + "const uint4 p = LayerTerms[index];\n" +
      "LayerTerms[index] = uint4((p.x & 0x00FFFFFFu) | ((uint)round(" + ambient + " * 255.0) << 24), p.y, LayerColor(" +
      bounce + "), LayerColor(" + lamps + "));\n}\n";
  }

  /**
   * The lamps' curve as LightsOverPS has it.
   */
  [[nodiscard]] std::array<float, 3> Over(
    const std::array<float, 3>& lit,
    const std::array<float, 3>& light,
    const float falloff
  )
  {
    const float litTop = std::max({lit[0], lit[1], lit[2]});
    const float top = std::max({lit[0] * light[0], lit[1] * light[1], lit[2] * light[2]});
    const float share = 1.0f / (1.0f + falloff * litTop * litTop);
    const float room = std::min(0.7f * std::max(1.0f - litTop, 0.0f), share * std::max(litTop, 0.2f));
    const float fill = room * (1.0f - std::exp(-top / std::max(room, 0.001f)));
    std::array<float, 3> out{};
    for (std::size_t channel = 0; channel < 3U; ++channel) {
      out[channel] = lit[channel] + lit[channel] * light[channel] * (fill / std::max(top, 0.0001f));
    }
    return out;
  }
} // namespace

TEST(
  LightLayerPoints,
  KeepWhatIsPackedIntoThem
)
{
  const Runner runner;
  ASSERT_TRUE(runner.ready);
  // For each of 4096 points: the worst of its facing, its plane as a share of the distance, its ambient light, its
  // roughness and a colour's channels as a share of their value.
  const std::string source = std::string(moho::kRayPointsShaderHelpers) + moho::kLightLayerShaderHelpers + R"hlsl(
RWStructuredBuffer<float4> Out : register(u0);
float Noise(uint n) { n = (n ^ 61u) ^ (n >> 16); n *= 9u; n ^= n >> 4; n *= 0x27d4eb2du; n ^= n >> 15; return (n & 0xFFFFFFu) / 16777216.0; }
[numthreads(8, 8, 1)]
void PackCS(uint3 id : SV_DispatchThreadID)
{
    const uint index = id.y * 64 + id.x;
    float3 normal = float3(Noise(index * 5), Noise(index * 5 + 1), Noise(index * 5 + 2)) * 2.0 - 1.0;
    normal = index == 0 ? float3(0, 1, 0) : index == 1 ? float3(0, 0, -1) : normalize(normal + 1.0e-3);
    const float distance = exp2(Noise(index * 5 + 3) * 11.0);
    const float3 seen = normalize(float3(Noise(index + 9000), -Noise(index + 9001), Noise(index + 9002)) + 0.01) * distance;
    const float ambient = Noise(index * 5 + 4);
    const float rough = Noise(index + 7000);
    const uint4 p = LayerPoint(normal, rough, ambient, seen, distance);
    const float3 kept = LayerNormal(p.x);
    const float plane = ((int)p.y >> 16) * (1.0 / 32767.0) * f16tof32(p.y & 0xFFFFu);
    const float3 color = float3(exp2(Noise(index + 1) * 12.0 - 8.0), exp2(Noise(index + 2) * 12.0 - 8.0), exp2(Noise(index + 3) * 12.0 - 8.0));
    const float3 error = abs(LayerLight(LayerColor(color)) - color) / color;
    Out[index] = float4(length(kept - normal), abs(dot(kept, seen) - plane) / distance,
                        max(abs(LayerAmbient(p.x) - ambient), abs(((p.x >> 20) & 15u) / 15.0 - rough) / 17.0),
                        max(max(error.x, error.y), error.z * 0.5));
}
[numthreads(1, 1, 1)]
void EdgeCS(uint3 id : SV_DispatchThreadID)
{
    const uint4 sky = LayerSky();
    const float3 ground = LayerNormal(LayerSurface(float3(0, 1, 0), 0.0, 1.0));
    Out[0] = float4(LayerLight(LayerColor(float3(0, 0, 0))).x, LayerAmbient(LayerSurface(float3(0, 1, 0), 1.0, 1.0)),
                    ground.y, LayerWeight(sky.xy, float3(3.0, -50.0, 40.0), 64.1, 0.003));
    Out[1] = float4(LayerLight(LayerColor(float3(1.0e9, 1.0, 1.0e9))), LayerWeight(LayerPoint(float3(0, 1, 0), 0.0, 1.0,
                    float3(0, -50, 40), 64.03).xy, float3(3.0, -50.0, 40.0), 64.1, 0.003));
}
)hlsl";
  const Buffer out = runner.MakeBuffer(16U, 4096U);
  const float none[4]{};
  runner.Dispatch(source, "PackCS", none, out, nullptr, 64U, 64U);
  D3D11_MAPPED_SUBRESOURCE mapped{};
  std::array<float, 4> worst{};
  {
    const ComPtr<ID3D11Resource> staging = runner.Staging(out.buffer.Get(), mapped);
    const auto* const values = static_cast<const float*>(mapped.pData);
    for (std::size_t value = 0; value < 4096U * 4U; ++value) {
      ASSERT_TRUE(std::isfinite(values[value])) << value;
      worst[value % 4U] = std::max(worst[value % 4U], values[value]);
    }
    runner.context->Unmap(staging.Get(), 0U);
  }
  std::printf("worst: facing %.5f, plane %.7f, light %.5f, colour %.4f\n", worst[0], worst[1], worst[2], worst[3]);
  EXPECT_LT(worst[0], 0.005f);  // a quarter of a degree
  EXPECT_LT(worst[1], 2.0e-5f); // RayPointWeightOn's tolerance is over 1.0e-3 of the distance
  EXPECT_LE(worst[2], 0.5f / 255.0f + 1.0e-5f);
  EXPECT_LT(worst[3], 1.0f / 128.0f + 1.0e-3f);

  runner.Dispatch(source, "EdgeCS", none, out, nullptr, 1U, 1U);
  const ComPtr<ID3D11Resource> staging = runner.Staging(out.buffer.Get(), mapped);
  const auto* const values = static_cast<const float*>(mapped.pData);
  EXPECT_EQ(values[0], 0.0f);
  EXPECT_EQ(values[1], 1.0f);
  EXPECT_EQ(values[2], 1.0f);    // level ground faces straight up
  EXPECT_LT(values[3], 2.0e-4f); // the sky counts for nothing
  EXPECT_TRUE(std::isfinite(values[4]) && values[4] > 5.0e4f);
  EXPECT_EQ(values[5], 1.0f);
  EXPECT_GT(values[7], 0.9f); // a neighbour in the same plane counts in full
  runner.context->Unmap(staging.Get(), 0U);
}

TEST(
  LightLayerDraw,
  PutsTheLightOnTheFrameAsTheSeparatePassesDo
)
{
  const Runner runner;
  ASSERT_TRUE(runner.ready);
  const Scene scene = MakeScene();
  const float ambient = 153.0f / 255.0f;
  const std::array<float, 3> lamps{0.75f, 0.5f, 0.25f};
  const std::array<float, 3> bounce{0.125f, 0.25f, 1.5f}; // blue over what an 8-bit blend holds
  for (const std::uint32_t step : {2U, 3U, 4U, 8U}) {
    for (const bool lit : {false, true}) {
      const std::uint32_t across = moho::RayPointsAlong(kWidth, step);
      const std::uint32_t down = moho::RayPointsAlong(kHeight, step);
      LayerConstants constants = LayerFor(scene, step);
      constants.lamps[4] = step > 2U ? kFalloff : 0.0f; // with and without the falloff
      const Buffer points = Surfaces(runner, scene, step);
      runner.Dispatch(
        FillSource("0.6", lit ? "float3(0.75, 0.5, 0.25)" : "float3(0, 0, 0)", "float3(0.125, 0.25, 1.5)"),
        "FillCS",
        constants,
        points,
        nullptr,
        across,
        down
      );
      const Picture picture = runner.Composite(
        LayerSource(), "LayerVS", lit ? "LayerOverPS" : "LayerFactorPS", constants, points, scene, !lit
      );
      ASSERT_EQ(picture.size(), scene.box.size());
      float worst = 0.0f;
      for (int y = 0; y < kHeight; ++y) {
        for (int x = 0; x < kWidth; ++x) {
          const auto pixel = static_cast<std::size_t>(y * kWidth + x);
          const std::array<float, 4>& before =
            scene.frame[static_cast<std::size_t>((y + kTop) * kTargetWidth + x + kLeft)];
          std::array<float, 3> expected{before[0], before[1], before[2]};
          if (scene.box[pixel] != 2U) {
            for (float& channel : expected) {
              channel *= ambient; // GpuBlend::Multiply
            }
            if (lit) {
              expected = Over(expected, lamps, constants.lamps[4]);
            }
            for (std::size_t channel = 0; channel < 3U; ++channel) { // GpuBlend::Brighten into 8 bits
              expected[channel] = std::min(expected[channel] * (1.0f + std::min(bounce[channel], 1.0f)), 1.0f);
            }
          }
          for (std::size_t channel = 0; channel < 3U; ++channel) {
            worst = std::max(worst, std::abs(picture[pixel][channel] - expected[channel]));
          }
          ASSERT_EQ(picture[pixel][3], 64.0f / 255.0f); // the glow amount stays
        }
      }
      std::printf("step %u, lamps %s: at most %.5f from the separate passes\n", step, lit ? "lit" : "out", worst);
      EXPECT_LE(worst, 1.01f / 255.0f);
    }
  }
}

TEST(
  LightLayerDraw,
  LampsLookAsInTheirOwnPass
)
{
  const Runner runner;
  ASSERT_TRUE(runner.ready);
  const Scene scene = MakeScene();
  LightConstants own;
  std::copy(std::begin(scene.inverse), std::end(scene.inverse), own.inverseViewProjection);
  const float lights[3][8] = {
    {499.0f, 7.0f, 497.0f, 24.0f, 1.2f, 0.7f, 0.3f, 0.0f}, // beside the box
    {515.0f, 3.0f, 495.0f, 18.0f, 0.3f, 0.6f, 1.4f, 0.0f},
    {490.0f, 9.0f, 512.0f, 30.0f, 0.5f, 0.5f, 0.5f, 0.0f},
  };
  std::copy(&lights[0][0], &lights[0][0] + 24, &own.lights[0][0]);
  own.eye[3] = 3.0f;
  const std::uint32_t half[2] = {(kWidth + 1U) / 2U, (kHeight + 1U) / 2U};
  own.bufferSize[0] = static_cast<float>(half[0]);
  own.bufferSize[1] = static_cast<float>(half[1]);
  const Buffer samples = runner.MakeBuffer(16U, half[0] * half[1]);
  const std::string ownSource = moho::kDynamicLightsShaderSource;
  runner.Dispatch(ownSource, "LightsCS", own, samples, &scene, half[0], half[1]);
  const Picture full = runner.Composite(ownSource, "LightsCompositeVS", "LightsOverPS", own, samples, scene, false);
  own.limits[3] = kFalloff;
  const Picture less = runner.Composite(ownSource, "LightsCompositeVS", "LightsOverPS", own, samples, scene, false);
  // By night the same lights go further on dark ground, on the brightness it has at noon; faint ones, as most here, by
  // little.
  std::fill(std::begin(own.night), std::begin(own.night) + 3, kNight);
  const Picture dark = runner.Composite(ownSource, "LightsCompositeVS", "LightsOverPS", own, samples, scene, false);
  std::fill(std::begin(own.night), std::end(own.night), 0.0f);
  double darkByDay = 0.0;
  double darkByNight = 0.0;
  double fullAdded = 0.0;
  double lessAdded = 0.0;
  for (std::size_t pixel = 0; pixel < full.size(); ++pixel) {
    const std::size_t at = (pixel / kWidth + kTop) * kTargetWidth + pixel % kWidth + kLeft;
    ASSERT_LE(less[pixel][1], full[pixel][1]);
    fullAdded += static_cast<double>(full[pixel][1]) - scene.frame[at][1];
    lessAdded += static_cast<double>(less[pixel][1]) - scene.frame[at][1];
    ASSERT_GE(dark[pixel][1], less[pixel][1] - 6.0f / 255.0f); // a softer colour can take a little of one channel
    const std::array<float, 4>& plain = scene.frame[at];
    if (std::max({plain[0], plain[1], plain[2]}) < 0.25f) {
      for (std::size_t channel = 0; channel < 3U; ++channel) {
        darkByDay += static_cast<double>(less[pixel][channel]) - plain[channel];
        darkByNight += static_cast<double>(dark[pixel][channel]) - plain[channel];
      }
    }
  }
  std::printf("the falloff leaves %.3f of the light\n", lessAdded / fullAdded);
  EXPECT_LT(lessAdded, fullAdded * 0.97);
  std::printf("by night dark ground gets %.3f times the light\n", darkByNight / darkByDay);
  EXPECT_GT(darkByNight, darkByDay * 1.1);
  const std::string layerLamps = std::string("#define SCFA_RAY_POINTS 1\n#define SCFA_LIGHT_LAYER 1\n") +
    moho::kRayPointsShaderHelpers + moho::kLightLayerShaderHelpers + moho::kDynamicLightsShaderSource;
  for (const std::uint32_t step : {2U, 3U, 4U}) {
    for (const int look : {0, 1, 2}) { // without the falloff, with it, and with it by night
      const bool falls = look > 0;
      const Picture& before = look == 2 ? dark : (falls ? less : full);
      const std::uint32_t across = moho::RayPointsAlong(kWidth, step);
      const std::uint32_t down = moho::RayPointsAlong(kHeight, step);
      LayerConstants layer = LayerFor(scene, step);
      layer.lamps[4] = falls ? kFalloff : 0.0f;
      std::fill(std::begin(layer.lamps) + 5, std::end(layer.lamps), look == 2 ? kNight : 0.0f);
      const Buffer points = Surfaces(runner, scene, step);
      LightConstants constants = own;
      constants.bufferSize[0] = layer.bufferSize[0];
      constants.bufferSize[1] = layer.bufferSize[1];
      std::copy(std::begin(layer.rayGrid), std::end(layer.rayGrid), constants.rayGrid);
      runner.Dispatch(layerLamps, "LightsCS", constants, points, &scene, across, down);
      const Picture after = runner.Composite(LayerSource(), "LayerVS", "LayerOverPS", layer, points, scene, false);
      ASSERT_EQ(after.size(), before.size());
      double mean = 0.0;
      double added = 0.0;
      int off = 0;
      for (std::size_t pixel = 0; pixel < after.size(); ++pixel) {
        const auto x = static_cast<int>(pixel) % kWidth;
        const auto y = static_cast<int>(pixel) / kWidth;
        const std::array<float, 4>& plain =
          scene.frame[static_cast<std::size_t>((y + kTop) * kTargetWidth + x + kLeft)];
        float worst = 0.0f;
        for (std::size_t channel = 0; channel < 3U; ++channel) {
          const float apart = std::abs(after[pixel][channel] - before[pixel][channel]);
          worst = std::max(worst, apart);
          mean += apart;
          added += static_cast<double>(before[pixel][channel]) - plain[channel];
        }
        off += worst > 8.0f / 255.0f ? 1 : 0;
        if (scene.box[pixel] == 2U) {
          ASSERT_EQ(after[pixel][0], plain[0]); // no light on the sky
        }
      }
      mean /= static_cast<double>(after.size()) * 3.0;
      added /= static_cast<double>(after.size()) * 3.0;
      std::printf(
        "step %u, falloff %s%s: lamps add %.5f a channel, the layer's differ by %.5f, %d of %d pixels by over 8/255\n",
        step,
        falls ? "on" : "off",
        look == 2 ? " by night" : "",
        added,
        mean,
        off,
        static_cast<int>(after.size())
      );
      EXPECT_GT(added, 0.005);
      EXPECT_LT(mean, added * 0.03); // 0.04 to 0.05 in a layer without the falloff
      EXPECT_LT(off, static_cast<int>(after.size()) / 100);
    }
  }
}

/**
 * Under strong lamps by night dark ground shows its look at noon and bright ground a little over half of it, whichever
 * way the lamps get onto the frame: by their own pass, or in the layer, every pixel alone or four together.
 */
TEST(
  LightLayerDraw,
  LampsLeaveBrightGroundDarkAtNight
)
{
  struct Ground
  {
    float now;
    float limit;
  };
  constexpr float kTimes = 4.0f; // the light open ground has at noon over the night's, less one
  const Runner runner;
  ASSERT_TRUE(runner.ready);
  Scene scene = MakeScene();
  const std::uint32_t half[2] = {(kWidth + 1U) / 2U, (kHeight + 1U) / 2U};
  LightConstants own;
  std::copy(std::begin(scene.inverse), std::end(scene.inverse), own.inverseViewProjection);
  const float light[8] = {515.0f, 6.0f, 495.0f, 40.0f, 90.0f, 90.0f, 90.0f, 0.0f};
  std::copy(std::begin(light), std::end(light), &own.lights[0][0]);
  own.eye[3] = 1.0f;
  own.bufferSize[0] = static_cast<float>(half[0]);
  own.bufferSize[1] = static_cast<float>(half[1]);
  own.limits[3] = kFalloff;
  std::fill(std::begin(own.night), std::begin(own.night) + 3, kTimes);
  constexpr int kEven[2] = {kLeft + 1, kTop + 1};
  LayerConstants layer = LayerFor(scene, 2U);
  layer.viewRect[0] = static_cast<float>(kEven[0]);
  layer.viewRect[1] = static_cast<float>(kEven[1]);
  layer.lamps[4] = kFalloff;
  std::fill(std::begin(layer.lamps) + 5, std::end(layer.lamps), kTimes);
  for (const Ground& ground : {Ground{0.06f, 0.96f}, Ground{0.15f, 0.58f}}) { // shown as 0.3 and as 0.75 at noon
    std::fill(scene.frame.begin(), scene.frame.end(), std::array<float, 4>{ground.now, ground.now, ground.now, 0.25f});
    const float most = ground.limit * ground.now * (1.0f + kTimes);
    const auto brightest = [](const Picture& picture) {
      float top = 0.0f;
      for (const std::array<float, 4>& color : picture) {
        top = std::max({top, color[0], color[1], color[2]});
      }
      return top;
    };
    const Buffer samples = runner.MakeBuffer(16U, half[0] * half[1]);
    const std::string source = moho::kDynamicLightsShaderSource;
    runner.Dispatch(source, "LightsCS", own, samples, &scene, half[0], half[1]);
    const Picture passed = runner.Composite(source, "LightsCompositeVS", "LightsOverPS", own, samples, scene, false);
    const Buffer points = Surfaces(runner, scene, 2U);
    const char* const strong = "float3(40.0, 40.0, 40.0)";
    runner.Dispatch(
      FillSource("1.0", strong, "float3(0.0, 0.0, 0.0)"), "FillCS", layer, points, nullptr, half[0], half[1]
    );
    const auto draw = [&](const char* const entry) {
      return runner.Composite(LayerSource(), "LayerVS", entry, layer, points, scene, false, kEven[0], kEven[1]);
    };
    const Picture alone = draw("LayerOverPS");
    const Picture shared = draw("LayerOverInQuadsPS");
    for (const Picture* const picture : {&passed, &alone, &shared}) {
      EXPECT_LE(brightest(*picture), most + 1.5f / 255.0f) << ground.now;
      EXPECT_GE(brightest(*picture), 0.88f * most) << ground.now;
    }
    EXPECT_NEAR(brightest(passed), brightest(alone), 2.5f / 255.0f) << ground.now;
    ASSERT_EQ(alone.size(), shared.size());
    for (std::size_t pixel = 0; pixel < alone.size(); ++pixel) {
      ASSERT_NEAR(alone[pixel][0], shared[pixel][0], 1.5f / 255.0f) << pixel;
    }
  }
}

TEST(
  LightLayerQuads,
  ShareOnlyBlocksBetweenTheSamePoints
)
{
  for (const int step : {2, 3, 4, 6}) {
    for (const int place : {0, 1, 2}) {
      for (const int corner : {0, 5, 6}) {
        // the first of the 4x4 points around a pixel, as LayerAt finds it
        const auto first = [&](const int pixel) {
          return static_cast<int>(std::floor(static_cast<float>(pixel - corner - place) / static_cast<float>(step)));
        };
        bool same = true;
        for (int block = 8; block < 60; block += 2) {
          same = same && first(block) == first(block + 1);
        }
        const bool shares = moho::QuadsShareSamples(corner, 0, step, place, 0);
        EXPECT_TRUE(same || !shares) << "step " << step << ", place " << place << ", view at " << corner;
        EXPECT_EQ(shares, step != 3 && place != 1 && corner != 5);
        EXPECT_EQ(shares, moho::QuadsShareSamples(0, corner, step, 0, place));
      }
    }
  }
  EXPECT_FALSE(moho::QuadsShareSamples(0, 0, 0, 0, 0));
}

/**
 * Every point has light of its own, up to a lamp's 60, so a point left out, taken twice or weighed for another pixel
 * shows; the two ways may only differ by the rounding of their sums.
 */
TEST(
  LightLayerQuads,
  GiveTheLightEveryPixelGathersAlone
)
{
  const Runner runner;
  ASSERT_TRUE(runner.ready);
  Scene scene = MakeScene();
  for (int y = 0; y < kHeight; ++y) {
    for (int x = 25 + y % 2; x < kWidth; x += 25) { // gaps a pixel wide: the sky in every place of a block
      scene.depth[static_cast<std::size_t>((y + kTop) * kTargetWidth + x + kLeft)] = 1.0f;
      scene.box[static_cast<std::size_t>(y * kWidth + x)] = 2U;
    }
  }
  const std::string apart = LayerSource() + R"hlsl(
float3 ApartOf(float3 a, float3 b)
{
    return abs(a - b) / max(max(a, b), 0.01);
}
// How far the two are apart as shares of the light: 255 is a thousandth. Blue is 1 where the pixel has light at all.
float4 ApartPS(float4 position : SV_Position) : SV_Target
{
    float ambient[2];
    float3 lamps[2];
    float3 bounce[2];
    LayerAt(position, ambient[0], lamps[0], bounce[0]);
    LayerAtInQuads(position, ambient[1], lamps[1], bounce[1]);
    const float3 light = max(ApartOf(lamps[0], lamps[1]), ApartOf(bounce[0], bounce[1]));
    return float4(ApartOf(ambient[0].xxx, ambient[1].xxx).x * 1000.0, max(light.x, max(light.y, light.z)) * 1000.0,
                  lamps[1].x > 0.0 && bounce[1].y > 0.0 && ambient[1] < 1.0 ? 1.0 : 0.0, 1.0);
}
)hlsl";
  for (const std::uint32_t step : {2U, 4U, 6U, 8U}) {
    for (const float place : {0.0f, 2.0f}) {
      const std::uint32_t across = moho::RayPointsAlong(kWidth, step);
      const std::uint32_t down = moho::RayPointsAlong(kHeight, step);
      if (place >= static_cast<float>(step)) {
        continue;
      }
      LayerConstants constants = LayerFor(scene, step);
      constants.rayGrid[1] = place;
      constants.rayGrid[2] = step > 2U ? 2.0f - place : 0.0f; // a moving grid's place differs by axis
      constants.params[0] = 0.0f;                             // bounce light is not cut at 1
      const Buffer points = runner.MakeBuffer(16U, moho::RayPointElements(across * down, step));
      runner.Dispatch(LayerSource(), "LayerSurfaceCS", constants, points, &scene, across, down);
      runner.Dispatch(
        FillSource(
          "frac(index * 0.618)",
          "(float3(frac(index * 0.37), frac(index * 0.73), frac(index * 0.11)) * 60.0 + 0.01)",
          "(float3(frac(index * 0.29), frac(index * 0.83), frac(index * 0.47)) * 2.0 + 0.01)"
        ),
        "FillCS",
        constants,
        points,
        nullptr,
        across,
        down
      );
      constexpr int kEven[2] = {kLeft + 1, kTop + 1};
      constants.viewRect[0] = static_cast<float>(kEven[0]);
      constants.viewRect[1] = static_cast<float>(kEven[1]);
      ASSERT_TRUE(
        moho::QuadsShareSamples(
          kEven[0],
          kEven[1],
          static_cast<int>(step),
          static_cast<int>(constants.rayGrid[1]),
          static_cast<int>(constants.rayGrid[2])
        )
      );
      const Picture picture =
        runner.Composite(apart, "LayerVS", "ApartPS", constants, points, scene, false, kEven[0], kEven[1]);
      ASSERT_EQ(picture.size(), scene.box.size());
      float worst = 0.0f;
      int lit = 0;
      for (std::size_t pixel = 0; pixel < picture.size(); ++pixel) {
        worst = std::max({worst, picture[pixel][0], picture[pixel][1]});
        lit += picture[pixel][2] > 0.5f ? 1 : 0;
        if (scene.box[pixel] == 2U) {
          ASSERT_EQ(picture[pixel][2], 0.0f); // the sky keeps its colour beside lit ground
        }
      }
      std::printf("step %u, place %.0f: at most %.6f of the light apart\n", step, place, worst * 1.0e-3f);
      EXPECT_LT(worst, 0.1f); // a ten-thousandth
      EXPECT_GT(lit, kWidth * kHeight * 9 / 10);

      // and what the two passes leave of the frame
      for (const bool over : {false, true}) {
        const auto draw = [&](const char* const entry) {
          return runner.Composite(LayerSource(), "LayerVS", entry, constants, points, scene, !over, kEven[0], kEven[1]);
        };
        const Picture alone = draw(over ? "LayerOverPS" : "LayerFactorPS");
        const Picture shared = draw(over ? "LayerOverInQuadsPS" : "LayerFactorInQuadsPS");
        ASSERT_EQ(alone.size(), shared.size());
        int off = 0;
        for (std::size_t pixel = 0; pixel < alone.size(); ++pixel) {
          for (std::size_t channel = 0; channel < 4U; ++channel) {
            const float difference = std::abs(alone[pixel][channel] - shared[pixel][channel]);
            ASSERT_LT(difference, 1.5f / 255.0f) << pixel;
            off += difference > 0.0f ? 1 : 0;
          }
        }
        EXPECT_LT(off, kWidth * kHeight / 1000);
      }
    }
  }
}

// --- ren_LightFuse ------------------------------------------------------------------------------------------------

namespace
{
  enum class Onto
  {
    Replace, // GpuBlend::Opaque
    Times,   // GpuBlend::Multiply
    Twice,   // GpuBlend::MultiplyDouble
  };

  /**
   * One of the draws that follow each other onto the frame.
   */
  struct Pass
  {
    std::string source;
    const char* vertex;
    const char* pixel;
    std::vector<float> constants;
    ID3D11ShaderResourceView* reads[3]{};
    Onto onto = Onto::Replace;
  };

  /**
   * The view's pixels after `passes` in turn on the scene's frame, of half floats or 8 bits a channel.
   */
  [[nodiscard]] Picture DrawInTurn(
    const Runner& runner,
    const Scene& scene,
    const std::vector<Pass>& passes,
    const bool hdr,
    const int left,
    const int top
  )
  {
    using DirectX::PackedVector::XMConvertFloatToHalf;
    using DirectX::PackedVector::XMConvertHalfToFloat;
    std::vector<std::uint16_t> halves;
    std::vector<std::uint8_t> bytes;
    for (const std::array<float, 4>& color : scene.frame) {
      for (const float channel : color) {
        halves.push_back(XMConvertFloatToHalf(channel * 1.7f)); // some of it over white
        bytes.push_back(static_cast<std::uint8_t>(std::lround(channel * 255.0f)));
      }
    }
    const void* const texels = hdr ? static_cast<const void*>(halves.data()) : bytes.data();
    const DXGI_FORMAT format = hdr ? DXGI_FORMAT_R16G16B16A16_FLOAT : DXGI_FORMAT_R8G8B8A8_UNORM;
    const UINT texelBytes = hdr ? 8U : 4U;
    const ComPtr<ID3D11ShaderResourceView> copy = runner.MakeTexture(texels, format, texelBytes);
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = kTargetWidth;
    desc.Height = kTargetHeight;
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = format;
    desc.SampleDesc.Count = 1;
    desc.BindFlags = D3D11_BIND_RENDER_TARGET;
    D3D11_SUBRESOURCE_DATA data{};
    data.pSysMem = texels;
    data.SysMemPitch = desc.Width * texelBytes;
    ComPtr<ID3D11Texture2D> target;
    ComPtr<ID3D11RenderTargetView> targetWrite;
    runner.device->CreateTexture2D(&desc, &data, &target);
    runner.device->CreateRenderTargetView(target.Get(), nullptr, &targetWrite);
    for (const Pass& pass : passes) {
      const ComPtr<ID3DBlob> vertexCode = Runner::Compile(pass.source, pass.vertex, "vs_5_0");
      const ComPtr<ID3DBlob> pixelCode = Runner::Compile(pass.source, pass.pixel, "ps_5_0");
      if (vertexCode == nullptr || pixelCode == nullptr) {
        return {};
      }
      ComPtr<ID3D11VertexShader> vertex;
      ComPtr<ID3D11PixelShader> pixel;
      runner.device->CreateVertexShader(vertexCode->GetBufferPointer(), vertexCode->GetBufferSize(), nullptr, &vertex);
      runner.device->CreatePixelShader(pixelCode->GetBufferPointer(), pixelCode->GetBufferSize(), nullptr, &pixel);
      D3D11_BUFFER_DESC constantDesc{};
      constantDesc.ByteWidth = static_cast<UINT>(pass.constants.size() * sizeof(float));
      constantDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
      D3D11_SUBRESOURCE_DATA constantData{};
      constantData.pSysMem = pass.constants.data();
      ComPtr<ID3D11Buffer> constants;
      runner.device->CreateBuffer(&constantDesc, &constantData, &constants);
      D3D11_BLEND_DESC blendDesc{};
      D3D11_RENDER_TARGET_BLEND_DESC& state = blendDesc.RenderTarget[0];
      state.BlendEnable = pass.onto != Onto::Replace;
      state.SrcBlend = pass.onto == Onto::Twice ? D3D11_BLEND_DEST_COLOR : D3D11_BLEND_ZERO;
      state.DestBlend = D3D11_BLEND_SRC_COLOR;
      state.BlendOp = state.BlendOpAlpha = D3D11_BLEND_OP_ADD;
      state.SrcBlendAlpha = D3D11_BLEND_ONE;
      state.DestBlendAlpha = D3D11_BLEND_ZERO;
      state.RenderTargetWriteMask = 0x07U;
      ComPtr<ID3D11BlendState> blend;
      runner.device->CreateBlendState(&blendDesc, &blend);
      ID3D11DeviceContext* const context = runner.context.Get();
      context->ClearState();
      context->OMSetRenderTargets(1, targetWrite.GetAddressOf(), nullptr);
      context->OMSetBlendState(blend.Get(), nullptr, 0xFFFFFFFFU);
      const D3D11_VIEWPORT viewport{static_cast<float>(left), static_cast<float>(top), kWidth, kHeight, 0.0f, 1.0f};
      context->RSSetViewports(1, &viewport);
      context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
      context->VSSetShader(vertex.Get(), nullptr, 0U);
      context->PSSetShader(pixel.Get(), nullptr, 0U);
      context->PSSetConstantBuffers(0, 1, constants.GetAddressOf());
      context->PSSetShaderResources(0, 3, pass.reads);
      if (pass.onto == Onto::Replace) {
        context->PSSetShaderResources(4, 1, copy.GetAddressOf());
      }
      context->Draw(3, 0);
    }
    D3D11_MAPPED_SUBRESOURCE mapped{};
    const ComPtr<ID3D11Resource> staging = runner.Staging(target.Get(), mapped);
    Picture picture;
    for (int y = 0; y < kHeight; ++y) {
      const std::uint8_t* const row =
        static_cast<const std::uint8_t*>(mapped.pData) + static_cast<std::size_t>(y + top) * mapped.RowPitch;
      for (int x = 0; x < kWidth; ++x) {
        const std::uint8_t* const at = row + static_cast<std::size_t>(x + left) * texelBytes;
        std::array<float, 4>& color = picture.emplace_back();
        for (std::size_t channel = 0; channel < 4U; ++channel) {
          color[channel] = hdr ? XMConvertHalfToFloat(reinterpret_cast<const std::uint16_t*>(at)[channel])
                               : static_cast<float>(at[channel]) / 255.0f;
        }
      }
    }
    runner.context->Unmap(staging.Get(), 0U);
    return picture;
  }

  /**
   * What a pass reads: the elements of `values`.
   */
  template <class T>
  [[nodiscard]] ComPtr<ID3D11ShaderResourceView> Elements(
    const Runner& runner,
    const std::vector<T>& values
  )
  {
    D3D11_BUFFER_DESC desc{};
    desc.ByteWidth = static_cast<UINT>(values.size() * sizeof(T));
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    desc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
    desc.StructureByteStride = sizeof(T);
    D3D11_SUBRESOURCE_DATA data{};
    data.pSysMem = values.data();
    ComPtr<ID3D11Buffer> buffer;
    ComPtr<ID3D11ShaderResourceView> read;
    runner.device->CreateBuffer(&desc, &data, &buffer);
    runner.device->CreateShaderResourceView(buffer.Get(), nullptr, &read);
    return read;
  }

  [[nodiscard]] std::vector<std::uint32_t> ReadElements(
    const Runner& runner,
    const Buffer& buffer
  )
  {
    D3D11_BUFFER_DESC desc{};
    buffer.buffer->GetDesc(&desc);
    D3D11_MAPPED_SUBRESOURCE mapped{};
    const ComPtr<ID3D11Resource> staging = runner.Staging(buffer.buffer.Get(), mapped);
    const auto* const first = static_cast<const std::uint32_t*>(mapped.pData);
    std::vector<std::uint32_t> values(first, first + desc.ByteWidth / 4U);
    runner.context->Unmap(staging.Get(), 0U);
    return values;
  }

  template <class T>
  [[nodiscard]] std::vector<float> Floats(
    const T& constants
  )
  {
    std::vector<float> values(sizeof(T) / sizeof(float));
    std::memcpy(values.data(), &constants, sizeof(T));
    return values;
  }

  [[nodiscard]] std::string FusedSource()
  {
    return LayerSource() + moho::kLightLayerFusedShaderSource;
  }

  /**
   * The clouds' factor on the frame for every second pixel, as CloudShadowCS leaves it: soft patches, none between.
   */
  [[nodiscard]] std::vector<std::array<float, 4>> CloudTerms()
  {
    constexpr int kAcross = (kWidth + 1) / 2;
    constexpr int kDown = (kHeight + 1) / 2;
    std::vector<std::array<float, 4>> terms;
    for (int y = 0; y < kDown; ++y) {
      for (int x = 0; x < kAcross; ++x) {
        const float cloud = std::sin(static_cast<float>(x) * 0.07f) * std::cos(static_cast<float>(y) * 0.09f);
        const float shade = (x + y) % 41 == 0 ? 0.3f : 0.4f * std::max(cloud - 0.1f, 0.0f); // and hard edges
        terms.push_back({shade, 1.0f, 1.0f - shade, 0.0f});
      }
    }
    return terms;
  }

  /**
   * Points whose light lies in patches, with open ground between them.
   */
  [[nodiscard]] std::string PatchesSource(
    const bool lamps
  )
  {
    return FillSource(
      "((id.x / 17 + id.y / 13) % 3 == 0 ? frac(index * 0.618) : 1.0)",
      lamps ? "((id.x / 11 + id.y / 23) % 5 == 0 ? float3(2.5, 1.0, frac(index * 0.73)) : 0.0)" : "float3(0, 0, 0)",
      "((id.x / 29 + id.y / 9) % 4 == 0 ? float3(frac(index * 0.29), 0.4, frac(index * 0.47) * 2.0) : 0.0)"
    );
  }
} // namespace

// A cell is open when none of its sixteen points takes or gives light, also in the cells before the first point and
// past the last, whose points past the view are its last ones again.
TEST(
  LightLayerFused,
  FindsTheCellsWithoutLight
)
{
  const Runner runner;
  ASSERT_TRUE(runner.ready);
  const Scene scene = MakeScene();
  for (const std::uint32_t step : {2U, 3U, 4U, 7U}) {
    const auto across = static_cast<int>(moho::RayPointsAlong(kWidth, step));
    const auto down = static_cast<int>(moho::RayPointsAlong(kHeight, step));
    LayerConstants constants = LayerFor(scene, step);
    const Buffer points = Surfaces(runner, scene, step);
    runner.Dispatch(
      PatchesSource(true),
      "FillCS",
      constants,
      points,
      nullptr,
      static_cast<std::uint32_t>(across),
      static_cast<std::uint32_t>(down)
    );
    const std::uint32_t blocksAcross =
      moho::LayerOpenBlocks(static_cast<std::uint32_t>(across), moho::kLayerOpenAcross);
    const std::uint32_t blocksDown = moho::LayerOpenBlocks(static_cast<std::uint32_t>(down), moho::kLayerOpenDown);
    const Buffer open = runner.MakeBuffer(4U, blocksAcross * blocksDown);
    runner.FindOpen(FusedSource(), constants, points, open, blocksAcross, blocksDown);
    const std::vector<std::uint32_t> stored = ReadElements(runner, points);
    const std::vector<std::uint32_t> bits = ReadElements(runner, open);
    int found = 0;
    for (int cellY = 0; cellY <= down; ++cellY) {
      for (int cellX = 0; cellX <= across; ++cellX) {
        bool expected = true;
        for (int point = 0; point < 16; ++point) {
          const int px = std::clamp(cellX - 2 + point % 4, 0, across - 1);
          const int py = std::clamp(cellY - 2 + point / 4, 0, down - 1);
          const std::uint32_t* const at = &stored[static_cast<std::size_t>(py * across + px) * 4U];
          expected = expected && (at[0] >> 24U) == 255U && at[2] == 0U && at[3] == 0U;
        }
        const std::uint32_t block =
          static_cast<std::uint32_t>(cellY / 4) * blocksAcross + static_cast<std::uint32_t>(cellX / 8);
        const bool is = ((bits[block] >> (cellY % 4 * 8 + cellX % 8)) & 1U) != 0U;
        ASSERT_EQ(is, expected) << "step " << step << ", cell " << cellX << ", " << cellY;
        found += is ? 1 : 0;
      }
    }
    std::printf("step %u: %d of %d cells are open\n", step, found, (across + 1) * (down + 1));
    EXPECT_GT(found, 20);
    EXPECT_LT(found, (across + 1) * (down + 1) * 9 / 10);
  }
}

/**
 * Cells that share the points they read are the same cells, for every rest a view's points leave in a group of 32x16.
 */
TEST(
  LightLayerFused,
  FindsTheSameCellsWithSharedReads
)
{
  const Runner runner;
  ASSERT_TRUE(runner.ready);
  LayerConstants constants{};
  struct Size
  {
    std::uint32_t across;
    std::uint32_t down;
  };
  for (const Size size :
       {Size{1U, 1U},
        Size{3U, 2U},
        Size{23U, 11U},
        Size{24U, 12U},
        Size{31U, 15U},
        Size{32U, 16U},
        Size{33U, 17U},
        Size{61U, 47U},
        Size{95U, 64U},
        Size{120U, 67U}}) {
    constants.bufferSize[0] = static_cast<float>(size.across);
    constants.bufferSize[1] = static_cast<float>(size.down);
    const Buffer points = runner.MakeBuffer(16U, size.across * size.down);
    runner.Dispatch(PatchesSource(true), "FillCS", constants, points, nullptr, size.across, size.down);
    const std::uint32_t blocksAcross = moho::LayerOpenBlocks(size.across, moho::kLayerOpenAcross);
    const std::uint32_t blocksDown = moho::LayerOpenBlocks(size.down, moho::kLayerOpenDown);
    const Buffer alone = runner.MakeBuffer(4U, blocksAcross * blocksDown);
    const Buffer shared = runner.MakeBuffer(4U, blocksAcross * blocksDown);
    runner.FindOpen(FusedSource(), constants, points, alone, blocksAcross, blocksDown);
    runner.FindOpen(FusedSource(), constants, points, shared, blocksAcross, blocksDown, true);
    EXPECT_EQ(ReadElements(runner, alone), ReadElements(runner, shared)) << size.across << " x " << size.down;
  }
}

/**
 * One draw with the clouds' shadows in it leaves the frame of the two draws after each other: with and without lamps,
 * with and without clouds, for views and points whose pixels share their reads and for others.
 */
TEST(
  LightLayerFused,
  LeavesTheFrameOfTheTwoDraws
)
{
  const Runner runner;
  ASSERT_TRUE(runner.ready);
  Scene scene = MakeScene();
  for (int y = 0; y < kHeight; ++y) {
    for (int x = 25 + y % 2; x < kWidth; x += 25) { // the sky in every place of a block
      scene.depth[static_cast<std::size_t>((y + kTop) * kTargetWidth + x + kLeft)] = 1.0f;
    }
  }
  const std::vector<std::array<float, 4>> cloudTerms = CloudTerms();
  const ComPtr<ID3D11ShaderResourceView> clouds = Elements(runner, cloudTerms);
  struct Case
  {
    std::uint32_t step;
    float place;
    bool even;
    bool lamps;
    bool hdr;
  };
  for (const Case& on :
       {Case{4U, 0.0f, true, false, true},
        Case{4U, 2.0f, true, false, true},
        Case{4U, 2.0f, true, true, true},
        Case{4U, 2.0f, true, true, false},
        Case{2U, 0.0f, true, false, true},
        Case{2U, 0.0f, true, true, false},
        Case{3U, 1.0f, true, false, true},
        Case{3U, 1.0f, false, true, true},
        Case{4U, 2.0f, false, false, true},
        Case{2U, 0.0f, false, true, false}}) {
    const std::uint32_t across = moho::RayPointsAlong(kWidth, on.step);
    const std::uint32_t down = moho::RayPointsAlong(kHeight, on.step);
    LayerConstants constants = LayerFor(scene, on.step);
    constants.rayGrid[1] = constants.rayGrid[2] = on.place;
    constants.params[0] = on.hdr ? 0.0f : 1.0f;
    constants.lamps[2] = on.hdr ? 1.6f : 1.0f;
    const Buffer points = runner.MakeBuffer(16U, moho::RayPointElements(across * down, on.step));
    runner.Dispatch(LayerSource(), "LayerSurfaceCS", constants, points, &scene, across, down);
    runner.Dispatch(PatchesSource(on.lamps), "FillCS", constants, points, nullptr, across, down);
    const int left = kLeft + (on.even ? 1 : 0);
    const int top = kTop + (on.even ? 1 : 0);
    constants.viewRect[0] = static_cast<float>(left);
    constants.viewRect[1] = static_cast<float>(top);
    const bool quads = moho::QuadsShareSamples(
      left, top, static_cast<int>(on.step), static_cast<int>(on.place), static_cast<int>(on.place)
    );
    EXPECT_EQ(quads, on.even && on.step != 3U);
    const std::uint32_t blocksAcross = moho::LayerOpenBlocks(across, moho::kLayerOpenAcross);
    const std::uint32_t blocksDown = moho::LayerOpenBlocks(down, moho::kLayerOpenDown);
    const Buffer open = runner.MakeBuffer(4U, blocksAcross * blocksDown);
    runner.FindOpen(FusedSource(), constants, points, open, blocksAcross, blocksDown);

    const Onto onto = on.lamps ? Onto::Replace : Onto::Twice;
    const Pass layer{
      LayerSource(),
      "LayerVS",
      on.lamps ? (quads ? "LayerOverInQuadsPS" : "LayerOverPS") : (quads ? "LayerFactorInQuadsPS" : "LayerFactorPS"),
      Floats(constants),
      {points.read.Get()},
      onto
    };
    // the sky's constants: the matrix, then the view's place, all this pass reads
    std::vector<float> sky(464U / sizeof(float), 0.0f);
    std::copy(std::begin(constants.viewRect), std::end(constants.viewRect), sky.begin() + 16);
    const Pass cloudy{moho::kSkySimShaderSource, "SkyVS", "CloudShadowPS", sky, {nullptr, clouds.Get()}, Onto::Times};
    const auto fused = [&](const bool withClouds, const bool withOpen) {
      LayerConstants own = constants;
      own.params[1] = withClouds ? 1.0f : 0.0f;
      own.params[2] = withOpen ? 1.0f : 0.0f;
      return Pass{
        FusedSource(),
        "LayerVS",
        on.lamps ? (quads ? "LayerOverFusedInQuadsPS" : "LayerOverFusedPS")
                 : (quads ? "LayerFactorFusedInQuadsPS" : "LayerFactorFusedPS"),
        Floats(own),
        {points.read.Get(), withOpen ? open.read.Get() : nullptr, withClouds ? clouds.Get() : nullptr},
        onto
      };
    };
    const Picture light = DrawInTurn(runner, scene, {layer}, on.hdr, left, top);
    const Picture lightAlone = DrawInTurn(runner, scene, {fused(false, true)}, on.hdr, left, top);
    const Picture both = DrawInTurn(runner, scene, {layer, cloudy}, on.hdr, left, top);
    const Picture atOnce = DrawInTurn(runner, scene, {fused(true, true)}, on.hdr, left, top);
    const Picture unmarked = DrawInTurn(runner, scene, {fused(true, false)}, on.hdr, left, top); // ren_LightFuse 1
    ASSERT_EQ(light.size(), scene.box.size());
    ASSERT_EQ(lightAlone.size(), light.size());
    ASSERT_EQ(both.size(), light.size());
    ASSERT_EQ(atOnce.size(), light.size());
    ASSERT_EQ(unmarked.size(), light.size());
    float worst = 0.0f;
    float worstAlone = 0.0f;
    float shade = 0.0f;
    int shaded = 0;
    int lit = 0;
    for (std::size_t pixel = 0; pixel < light.size(); ++pixel) {
      const std::array<float, 4>& before = scene.frame
                                             [(pixel / kWidth + static_cast<std::size_t>(top)) * kTargetWidth +
                                              pixel % kWidth + static_cast<std::size_t>(left)];
      for (std::size_t channel = 0; channel < 4U; ++channel) {
        // a half float keeps eleven bits of a colour, so over white the last of them is worth more
        const float least = std::max(1.0f, both[pixel][channel]);
        worstAlone = std::max(worstAlone, std::abs(light[pixel][channel] - lightAlone[pixel][channel]));
        worst = std::max(worst, std::abs(both[pixel][channel] - atOnce[pixel][channel]) / least);
        worst = std::max(worst, std::abs(both[pixel][channel] - unmarked[pixel][channel]) / least);
        shade = std::max(shade, std::abs(light[pixel][channel] - atOnce[pixel][channel]));
      }
      shaded += std::abs(light[pixel][1] - both[pixel][1]) > 4.0f / 255.0f ? 1 : 0;
      lit += std::abs(light[pixel][1] - before[1] * (on.hdr ? 1.7f : 1.0f)) > 4.0f / 255.0f ? 1 : 0;
    }
    std::printf(
      "step %u, place %.0f, %s, lamps %s, %s: %.3f of 255 apart with clouds, %.3f without\n",
      on.step,
      on.place,
      quads ? "in quads" : "alone",
      on.lamps ? "lit" : "out",
      on.hdr ? "half floats" : "8 bits",
      worst * 255.0f,
      worstAlone * 255.0f
    );
    EXPECT_LE(worst, on.hdr ? 0.5f / 255.0f : 1.01f / 255.0f);
    EXPECT_LE(worstAlone, 0.01f / 255.0f);
    EXPECT_GT(shade, 0.2f); // the shadows are in the one draw
    EXPECT_GT(shaded, kWidth * kHeight / 10);
    EXPECT_GT(lit, kWidth * kHeight / 10);
  }
}

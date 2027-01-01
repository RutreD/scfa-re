// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Host tests of ren_RayPoints' filter (the grid's are in RayPointsGridTests.cpp): the real HLSL of the traced ambient
// light (AmbientOcclusionShader.h with RayPointsShader.h) runs on a software Direct3D 11 device (WARP) over a depth
// buffer of ground and boxes placed by hand. That device traces no rays, so a light known at every place of the world
// stands in for them, and what the composite gives each pixel is compared with that pixel's own light.

#define NOMINMAX
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <DirectXMath.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "moho/render/AmbientOcclusionShader.h"
#include "moho/render/QuadShare.h"
#include "moho/render/RayPoints.h"
#include "moho/render/RayPointsShader.h"
#include "moho/render/RayRoofsShader.h"

using Microsoft::WRL::ComPtr;

namespace
{
  /**
   * Odd sizes: the last blocks of a coarse grid are cut by the view's edge.
   */
  constexpr int kWidth = 641;
  constexpr int kHeight = 363;
  constexpr int kLeft = 5; // the view's place in the target
  constexpr int kTop = 3;

  struct Point
  {
    float x, y, z;
  };

  struct Box
  {
    Point low, high;
  };

  constexpr Point kLookAt{497.0f, 1.0f, 505.0f};
  constexpr Point kBack{3.0f, 59.0f, -45.0f}; // from there to the eye, 74 units
  // A tank's hull, a wall one unit thick, a mast thinner than two points are apart.
  constexpr std::array<Box, 3> kBoxes{
    Box{{492.0f, 0.0f, 500.0f}, {498.0f, 3.0f, 506.0f}},
    Box{{503.0f, 0.0f, 495.0f}, {504.0f, 6.0f, 515.0f}},
    Box{{487.0f, 0.0f, 510.0f}, {487.2f, 8.0f, 510.2f}},
  };

  /**
   * The ground's height: flat, or hills up to `hills` high drawn as two triangles a world unit, as the terrain is.
   */
  [[nodiscard]] float GroundAt(
    const float hills,
    const float x,
    const float z
  )
  {
    if (hills <= 0.0f) {
      return 0.0f;
    }
    const float i = std::floor(x);
    const float j = std::floor(z);
    const float u = x - i;
    const float v = z - j;
    const auto corner = [hills](const float a, const float b) {
      return hills * 0.5f * (1.0f + std::sin(a * 0.45f) * std::sin(b * 0.35f));
    };
    const float a = corner(i, j);
    const float d = corner(i + 1.0f, j + 1.0f);
    return u > v ? a + u * (corner(i + 1.0f, j) - a) + v * (d - corner(i + 1.0f, j))
                 : a + v * (corner(i, j + 1.0f) - a) + u * (d - corner(i, j + 1.0f));
  }

  /**
   * Where the ray from `from` along `to` first meets the ground or a box: its length in `to`, 0 the sky.
   */
  [[nodiscard]] float Meet(
    const Point& from,
    const float hills,
    const Point& to
  )
  {
    float nearest = 1.0e30f;
    if (to.y < 0.0f) {
      nearest = -from.y / to.y;
      for (int turn = 0; hills > 0.0f && turn < 40; ++turn) {
        nearest = (GroundAt(hills, from.x + to.x * nearest, from.z + to.z * nearest) - from.y) / to.y;
      }
    }
    for (const Box& box : kBoxes) {
      float in = 0.0f;
      float out = 1.0e30f;
      const float eye[3] = {from.x, from.y, from.z};
      const float direction[3] = {to.x, to.y, to.z};
      const float low[3] = {box.low.x, box.low.y, box.low.z};
      const float high[3] = {box.high.x, box.high.y, box.high.z};
      for (int axis = 0; axis < 3; ++axis) {
        const float a = (low[axis] - eye[axis]) / direction[axis];
        const float b = (high[axis] - eye[axis]) / direction[axis];
        in = std::max(in, std::min(a, b));
        out = std::min(out, std::max(a, b));
      }
      if (in < out && in > 0.0f) {
        nearest = std::min(nearest, in);
      }
    }
    return nearest < 1.0e29f ? nearest : 0.0f;
  }

  /**
   * The light at a place: units take none away, the ground loses up to 0.6 of it over two units around the hull.
   */
  [[nodiscard]] float LightAt(
    const Point& at
  )
  {
    if (at.y > 0.05f) {
      return 1.0f;
    }
    const float dx = std::max({kBoxes[0].low.x - at.x, 0.0f, at.x - kBoxes[0].high.x});
    const float dz = std::max({kBoxes[0].low.z - at.z, 0.0f, at.z - kBoxes[0].high.z});
    return 0.4f + 0.6f * std::min(std::sqrt(dx * dx + dz * dz) / 2.0f, 1.0f);
  }

  /**
   * LightAt, for the shader.
   */
  constexpr char kLight[] = R"hlsl(
float TracedOcclusion(float3 center, float3 normal, float spin, float distance)
{
    if (Contact.w > 0.0) {
        return 0.5 + Contact.w * (spin / 6.2831853 - 0.5); // what a few rays leave of noise
    }
    if (center.y > 0.05) {
        return 1.0;
    }
    const float2 away = max(max(float2(492.0, 500.0) - center.xz, center.xz - float2(498.0, 506.0)), 0.0);
    return 0.4 + 0.6 * min(length(away) / 2.0, 1.0);
}
)hlsl";

  /**
   * cbuffer AoConstants, as AmbientOcclusionRenderer.cpp fills it.
   */
  struct Constants
  {
    float inverseViewProjection[16]{};
    float viewRect[4]{};
    float bufferSize[4]{};
    float eye[4]{};
    float radius = 2.0f;
    float intensity = 1.0f;
    float projScale = 0.0f;
    float bias = 0.25f;
    float fadeStart = 900.0f;
    float fadeEnd = 1000.0f;
    float kernelOff = 0.0f;
    float sunShare = 0.0f;
    float viewProjection[16]{};
    float sun[4]{};
    float contact[4]{};
    float terrainGrid[4]{};
    float terrainShadowSize[4]{};
    float shadowMatrix[16]{};
    float shadowParams[4]{};
    float shadowCascades[36]{};
    float rayParams[4]{1.0f, 6.0f, 0.0f, 0.0f};
    float rayGrid[4]{};
    float roofs[16]{};
  };
  static_assert(sizeof(Constants) == 592);

  struct Scene
  {
    std::vector<float> depth; // of the whole target
    std::vector<float> light; // of the view's pixels, 1 for the sky
    std::vector<float> high;  // how far above the ground they are, -1 for the sky
    std::vector<float> gtao;  // GTAO's result (two numbers a pixel, shadowParams[2] says its size), or none
    Constants constants;
    int left = kLeft; // the view's place in the target
    int top = kTop;
  };

  /**
   * The boxes on ground with `hills`, seen from `distance` times the usual one.
   */
  [[nodiscard]] Scene MakeScene(
    const float hills = 0.0f,
    const float distance = 1.0f,
    const int left = kLeft,
    const int top = kTop
  )
  {
    const Point eye{kLookAt.x + kBack.x * distance, kLookAt.y + kBack.y * distance, kLookAt.z + kBack.z * distance};
    using namespace DirectX;
    // A part of a 3840x2160 view: a pixel is as wide there, so the points are as far apart in the world.
    const float fieldOfView = 2.0f * std::atan(std::tan(0.5f * 1.1f) * static_cast<float>(kHeight) / 2160.0f);
    const XMVECTOR towards = XMVectorSet(-kBack.x, -kBack.y, -kBack.z, 0.0f);
    const XMMATRIX view =
      XMMatrixLookToLH(XMVectorSet(eye.x, eye.y, eye.z, 1.0f), towards, XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f));
    // Without the eye's place, as EyeRelativeInverseViewProjection.
    const XMMATRIX turned = XMMatrixLookToLH(XMVectorZero(), towards, XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f));
    const XMMATRIX projection =
      XMMatrixPerspectiveFovLH(fieldOfView, static_cast<float>(kWidth) / static_cast<float>(kHeight), 1.0f, 2000.0f);
    const XMMATRIX inverse = XMMatrixInverse(nullptr, XMMatrixMultiply(turned, projection));

    Scene scene;
    scene.left = left;
    scene.top = top;
    scene.depth.assign(static_cast<std::size_t>((kWidth + scene.left) * (kHeight + scene.top)), 1.0f);
    scene.light.assign(static_cast<std::size_t>(kWidth * kHeight), 1.0f);
    scene.high.assign(scene.light.size(), -1.0f);
    for (int y = 0; y < kHeight; ++y) {
      for (int x = 0; x < kWidth; ++x) {
        const float ndcX = (static_cast<float>(x) + 0.5f) / kWidth * 2.0f - 1.0f;
        const float ndcY = 1.0f - (static_cast<float>(y) + 0.5f) / kHeight * 2.0f;
        XMFLOAT3 ray{};
        XMStoreFloat3(&ray, XMVector3TransformCoord(XMVectorSet(ndcX, ndcY, 1.0f, 1.0f), inverse));
        const float along = Meet(eye, hills, {ray.x, ray.y, ray.z});
        if (along <= 0.0f || along >= 1.0f) {
          continue; // the sky, or past the far plane
        }
        const Point at{eye.x + ray.x * along, eye.y + ray.y * along, eye.z + ray.z * along};
        XMFLOAT3 clip{};
        XMStoreFloat3(
          &clip,
          XMVector3TransformCoord(
            XMVectorSet(ray.x * along, ray.y * along, ray.z * along, 1.0f), XMMatrixMultiply(turned, projection)
          )
        );
        scene.depth[static_cast<std::size_t>((y + scene.top) * (kWidth + scene.left) + x + scene.left)] = clip.z;
        const auto pixel = static_cast<std::size_t>(y * kWidth + x);
        scene.light[pixel] = LightAt(at);
        scene.high[pixel] = std::max(at.y, 0.0f);
      }
    }
    XMStoreFloat4x4(reinterpret_cast<XMFLOAT4X4*>(scene.constants.inverseViewProjection), inverse);
    XMStoreFloat4x4(reinterpret_cast<XMFLOAT4X4*>(scene.constants.viewProjection), XMMatrixMultiply(view, projection));
    const float rect[4] = {static_cast<float>(scene.left), static_cast<float>(scene.top), kWidth, kHeight};
    std::copy(std::begin(rect), std::end(rect), scene.constants.viewRect);
    scene.constants.eye[0] = eye.x;
    scene.constants.eye[1] = eye.y;
    scene.constants.eye[2] = eye.z;
    scene.constants.projScale = XMVectorGetY(projection.r[1]) * kHeight * 0.25f;
    scene.constants.contact[2] = 0.75f;
    return scene;
  }

  struct Programs
  {
    ComPtr<ID3D11ComputeShader> compute;
    ComPtr<ID3D11VertexShader> vertex;
    ComPtr<ID3D11PixelShader> pixel;
  };

  struct Runner
  {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    Programs fine;
    Programs coarse;
    Programs fineCut; // with the reads and lookups the switches leave out
    Programs coarseCut;
    Programs standard; // the kernel that reads the screen's depth, and the same with the blur in blocks (ren_AoQuads)
    Programs quads;
    bool ready = false;

    Runner()
    {
      D3D_FEATURE_LEVEL level{};
      if (
        FAILED(D3D11CreateDevice(
          nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0U, nullptr, 0U, D3D11_SDK_VERSION, &device, &level, &context
        ))
      ) {
        std::printf("no WARP device\n");
        return;
      }
      ready = Build(false, false, fine) && Build(true, false, coarse) && Build(false, true, fineCut) &&
        Build(true, true, coarseCut) && Compile(moho::kAmbientOcclusionShaderSource, "AoCompositePS", standard) &&
        Compile(std::string("#define SCFA_AO_QUADS 1\n") + moho::kQuadShareShaderHelpers +
                  moho::kAmbientOcclusionShaderSource,
                "AoCompositeInQuadsPS",
                quads);
    }

    [[nodiscard]] bool Build(
      const bool points,
      const bool cut,
      Programs& programs
    )
    {
      // The branch that traces is compiled in without the ray declarations, which this compiler doesn't know.
      std::string body = moho::kAmbientOcclusionShaderSource;
      const std::string guard = "#ifdef SCFA_RAY_QUERY\n    if (RayParams.x > 0.0) {";
      const std::size_t at = body.find(guard);
      if (at == std::string::npos) {
        std::printf("the traced branch moved\n");
        return false;
      }
      body.replace(at, guard.size(), "#if 1\n    if (RayParams.x > 0.0) {");
      const std::size_t entry = body.find("[numthreads(8, 8, 1)]\nvoid AoCS");
      if (entry == std::string::npos) {
        std::printf("the entry moved\n");
        return false;
      }
      body.insert(entry, kLight);
      const std::string source =
        (cut ? std::string("#define SCFA_RAY_ROOFS 1\n#define SCFA_AO_READ_ONCE 1\n") + moho::kRayRoofsShaderHelpers
             : std::string()) +
        (points ? std::string("#define SCFA_RAY_POINTS 1\n") + moho::kRayPointsShaderHelpers : std::string()) + body;
      return Compile(source, "AoCompositePS", programs);
    }

    [[nodiscard]] bool Compile(
      const std::string& source,
      const char* const composite,
      Programs& programs
    )
    {
      const auto compile = [&source](const char* const entry, const char* const profile) {
        ComPtr<ID3DBlob> code;
        ComPtr<ID3DBlob> errors;
        if (
          FAILED(
            D3DCompile(source.data(), source.size(), "points", nullptr, nullptr, entry, profile, 0U, 0U, &code, &errors)
          )
        ) {
          std::printf(
            "compile %s failed: %s\n", entry, errors ? static_cast<const char*>(errors->GetBufferPointer()) : "?"
          );
          return ComPtr<ID3DBlob>();
        }
        return code;
      };
      const ComPtr<ID3DBlob> compute = compile("AoCS", "cs_5_0");
      const ComPtr<ID3DBlob> vertex = compile("AoCompositeVS", "vs_5_0");
      const ComPtr<ID3DBlob> pixel = compile(composite, "ps_5_0");
      if (compute == nullptr || vertex == nullptr || pixel == nullptr) {
        return false;
      }
      device->CreateComputeShader(compute->GetBufferPointer(), compute->GetBufferSize(), nullptr, &programs.compute);
      device->CreateVertexShader(vertex->GetBufferPointer(), vertex->GetBufferSize(), nullptr, &programs.vertex);
      device->CreatePixelShader(pixel->GetBufferPointer(), pixel->GetBufferSize(), nullptr, &programs.pixel);
      return programs.compute != nullptr && programs.vertex != nullptr && programs.pixel != nullptr;
    }

    /**
     * The light the pass gives each pixel of the view, a point every `step` pixels at (`placeX`, `placeY`) of its
     * block.
     */
    [[nodiscard]] std::vector<float> Draw(
      const Scene& scene,
      const std::uint32_t step,
      const std::uint32_t placeX = 0U,
      const std::uint32_t placeY = 0U,
      const bool cut = false,
      const Programs* const own = nullptr
    )
    {
      const bool points = step > 2U;
      const Programs& programs = own != nullptr ? *own : points ? (cut ? coarseCut : coarse) : (cut ? fineCut : fine);
      const std::uint32_t across = moho::RayPointsAlong(kWidth, step);
      const std::uint32_t down = moho::RayPointsAlong(kHeight, step);
      Constants constants = scene.constants;
      constants.bufferSize[0] = static_cast<float>(across);
      constants.bufferSize[1] = static_cast<float>(down);
      if (points) {
        constants.rayGrid[0] = static_cast<float>(step);
        constants.rayGrid[1] = static_cast<float>(placeX);
        constants.rayGrid[2] = static_cast<float>(placeY);
        constants.rayGrid[3] = static_cast<float>(step) / (constants.projScale * 2.0f);
      }

      D3D11_TEXTURE2D_DESC depthDesc{};
      depthDesc.Width = kWidth + scene.left;
      depthDesc.Height = kHeight + scene.top;
      depthDesc.MipLevels = 1;
      depthDesc.ArraySize = 1;
      depthDesc.Format = DXGI_FORMAT_R32_FLOAT;
      depthDesc.SampleDesc.Count = 1;
      depthDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
      D3D11_SUBRESOURCE_DATA depthData{};
      depthData.pSysMem = scene.depth.data();
      depthData.SysMemPitch = depthDesc.Width * sizeof(float);
      ComPtr<ID3D11Texture2D> depth;
      ComPtr<ID3D11ShaderResourceView> depthRead;
      device->CreateTexture2D(&depthDesc, &depthData, &depth);
      device->CreateShaderResourceView(depth.Get(), nullptr, &depthRead);

      // GTAO's result, of its own size.
      ComPtr<ID3D11Texture2D> gtao;
      ComPtr<ID3D11ShaderResourceView> gtaoRead;
      if (!scene.gtao.empty()) {
        const auto scale = static_cast<UINT>(constants.shadowParams[2]);
        D3D11_TEXTURE2D_DESC gtaoDesc = depthDesc;
        gtaoDesc.Width = (depthDesc.Width + scale - 1U) / scale;
        gtaoDesc.Height = (depthDesc.Height + scale - 1U) / scale;
        gtaoDesc.Format = DXGI_FORMAT_R32G32_FLOAT;
        D3D11_SUBRESOURCE_DATA gtaoData{};
        gtaoData.pSysMem = scene.gtao.data();
        gtaoData.SysMemPitch = gtaoDesc.Width * 2U * sizeof(float);
        device->CreateTexture2D(&gtaoDesc, &gtaoData, &gtao);
        device->CreateShaderResourceView(gtao.Get(), nullptr, &gtaoRead);
      }

      // The size the renderer asks for, filled with numbers that show where one is read that nothing wrote.
      const std::uint32_t stride = points ? 16U : 8U;
      const std::uint32_t elements = points ? moho::RayPointElements(across * down, step) : across * down * 4U;
      const std::vector<std::uint32_t> unset(elements * stride / 4U, 0x7FC00000U); // not a number
      D3D11_BUFFER_DESC termsDesc{};
      termsDesc.ByteWidth = elements * stride;
      termsDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
      termsDesc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
      termsDesc.StructureByteStride = stride;
      D3D11_SUBRESOURCE_DATA termsData{};
      termsData.pSysMem = unset.data();
      ComPtr<ID3D11Buffer> terms;
      ComPtr<ID3D11UnorderedAccessView> termsWrite;
      ComPtr<ID3D11ShaderResourceView> termsRead;
      device->CreateBuffer(&termsDesc, &termsData, &terms);
      device->CreateUnorderedAccessView(terms.Get(), nullptr, &termsWrite);
      device->CreateShaderResourceView(terms.Get(), nullptr, &termsRead);

      D3D11_BUFFER_DESC constantsDesc{};
      constantsDesc.ByteWidth = sizeof(constants);
      constantsDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
      D3D11_SUBRESOURCE_DATA constantsData{};
      constantsData.pSysMem = &constants;
      ComPtr<ID3D11Buffer> bound;
      device->CreateBuffer(&constantsDesc, &constantsData, &bound);

      context->ClearState();
      context->CSSetShader(programs.compute.Get(), nullptr, 0U);
      context->CSSetConstantBuffers(0, 1, bound.GetAddressOf());
      context->CSSetShaderResources(5, 1, gtaoRead.GetAddressOf());
      context->CSSetShaderResources(6, 1, depthRead.GetAddressOf());
      context->CSSetUnorderedAccessViews(0, 1, termsWrite.GetAddressOf(), nullptr);
      context->Dispatch((across + 7U) / 8U, (down + 7U) / 8U, 1U);
      context->ClearState();

      D3D11_TEXTURE2D_DESC frameDesc = depthDesc;
      frameDesc.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
      frameDesc.BindFlags = D3D11_BIND_RENDER_TARGET;
      ComPtr<ID3D11Texture2D> frame;
      ComPtr<ID3D11RenderTargetView> frameWrite;
      device->CreateTexture2D(&frameDesc, nullptr, &frame);
      device->CreateRenderTargetView(frame.Get(), nullptr, &frameWrite);
      context->OMSetRenderTargets(1, frameWrite.GetAddressOf(), nullptr);
      const D3D11_VIEWPORT viewport{
        static_cast<float>(scene.left), static_cast<float>(scene.top), kWidth, kHeight, 0.0f, 1.0f
      };
      context->RSSetViewports(1, &viewport);
      context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
      context->VSSetShader(programs.vertex.Get(), nullptr, 0U);
      context->PSSetShader(programs.pixel.Get(), nullptr, 0U);
      context->PSSetConstantBuffers(0, 1, bound.GetAddressOf());
      context->PSSetShaderResources(0, 1, termsRead.GetAddressOf());
      context->PSSetShaderResources(5, 1, gtaoRead.GetAddressOf());
      context->Draw(3, 0);

      D3D11_TEXTURE2D_DESC readDesc = frameDesc;
      readDesc.BindFlags = 0U;
      readDesc.Usage = D3D11_USAGE_STAGING;
      readDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
      ComPtr<ID3D11Texture2D> staging;
      device->CreateTexture2D(&readDesc, nullptr, &staging);
      context->CopyResource(staging.Get(), frame.Get());
      D3D11_MAPPED_SUBRESOURCE mapped{};
      std::vector<float> light;
      if (FAILED(context->Map(staging.Get(), 0U, D3D11_MAP_READ, 0U, &mapped))) {
        return light;
      }
      light.reserve(static_cast<std::size_t>(kWidth * kHeight));
      for (int y = 0; y < kHeight; ++y) {
        const auto* const row = reinterpret_cast<const float*>(
          static_cast<const std::uint8_t*>(mapped.pData) + static_cast<std::size_t>(y + scene.top) * mapped.RowPitch
        );
        for (int x = 0; x < kWidth; ++x) {
          light.push_back(row[(x + scene.left) * 4]);
        }
      }
      context->Unmap(staging.Get(), 0U);
      return light;
    }
  };

  struct Errors
  {
    double mean = 0.0;   // over all pixels
    double hull = 0.0;   // mean over the hull's and the wall's pixels: the ground's shade on them
    double ground = 0.0; // mean over the shaded ground
    int off = 0;         // pixels more than 0.1 from their own light
    int bad = 0;         // not a number
  };

  [[nodiscard]] Errors Compare(
    const Scene& scene,
    const std::vector<float>& light
  )
  {
    Errors errors;
    int hull = 0;
    int ground = 0;
    for (std::size_t pixel = 0; pixel < scene.light.size(); ++pixel) {
      if (!std::isfinite(light[pixel])) {
        ++errors.bad;
        continue;
      }
      const double error = std::abs(static_cast<double>(light[pixel]) - scene.light[pixel]);
      errors.mean += error;
      errors.off += error > 0.1 ? 1 : 0;
      if (scene.high[pixel] > 0.05f) {
        errors.hull += error;
        ++hull;
      } else if (scene.high[pixel] >= 0.0f && scene.light[pixel] < 1.0f) {
        errors.ground += error;
        ++ground;
      }
    }
    errors.mean /= static_cast<double>(scene.light.size());
    errors.hull /= std::max(hull, 1);
    errors.ground /= std::max(ground, 1);
    return errors;
  }

  /**
   * How much the light varies over the view, as a standard deviation.
   */
  [[nodiscard]] double Spread(
    const Scene& scene,
    const std::vector<float>& light
  )
  {
    double sum = 0.0;
    double squares = 0.0;
    int count = 0;
    for (std::size_t pixel = 0; pixel < light.size(); ++pixel) {
      if (scene.high[pixel] >= 0.0f) {
        sum += light[pixel];
        squares += static_cast<double>(light[pixel]) * light[pixel];
        ++count;
      }
    }
    const double mean = sum / std::max(count, 1);
    return std::sqrt(std::max(squares / std::max(count, 1) - mean * mean, 0.0));
  }
} // namespace

TEST(
  RayPointsFilter,
  GivesEachPixelItsOwnSurfacesLight
)
{
  Runner runner;
  ASSERT_TRUE(runner.ready);
  const Scene scene = MakeScene();
  const Errors second = Compare(scene, runner.Draw(scene, 2U));
  std::printf(
    "step 2:          mean %.5f, units %.5f, shaded ground %.5f, %d pixels off by over 0.1\n",
    second.mean,
    second.hull,
    second.ground,
    second.off
  );
  ASSERT_EQ(second.bad, 0);
  for (const std::uint32_t step : {3U, 4U, 5U, 8U}) {
    for (const std::uint32_t place : {0U, step / 2U}) {
      const Errors errors = Compare(scene, runner.Draw(scene, step, place, place));
      std::printf(
        "step %u, place %u: mean %.5f, units %.5f, shaded ground %.5f, %d pixels off by over 0.1\n",
        step,
        place,
        errors.mean,
        errors.hull,
        errors.ground,
        errors.off
      );
      EXPECT_EQ(errors.bad, 0);
      if (step <= 4U) {
        // The ground's shade stays off the units better than on the finer grid, which tells surfaces apart by camera
        // distance alone.
        EXPECT_LT(errors.hull, second.hull);
        EXPECT_LT(errors.off, second.off);
        EXPECT_LT(errors.ground, second.ground * 2.0);
      }
    }
  }
}

/**
 * ren_AoReadOnce, and the sun's reach looked up only where something occludes (ren_RayRoofs).
 */
TEST(
  RayPointsFilter,
  GivesTheSameLightWithoutTheReadsLeftOut
)
{
  Runner runner;
  ASSERT_TRUE(runner.ready);
  Scene scene = MakeScene(1.0f);
  scene.constants.sunShare = 0.75f;
  scene.constants.shadowParams[0] = 1.0f;
  scene.constants.shadowMatrix[15] = 1.0f; // every point in the middle of a shadow map that isn't there: 0 reaches it
  scene.constants.sun[1] = 1.0f;
  for (const float fadeEnd : {1000.0f, 75.0f}) { // everywhere, and only on the nearer part of the view
    scene.constants.fadeStart = fadeEnd - 5.0f;
    scene.constants.fadeEnd = fadeEnd;
    for (const std::uint32_t step : {2U, 3U, 4U}) {
      const std::vector<float> before = runner.Draw(scene, step);
      const std::vector<float> after = runner.Draw(scene, step, 0U, 0U, true);
      ASSERT_EQ(before.size(), after.size());
      float worst = 0.0f;
      for (std::size_t pixel = 0; pixel < before.size(); ++pixel) {
        ASSERT_TRUE(std::isfinite(after[pixel])) << pixel;
        worst = std::max(worst, std::abs(before[pixel] - after[pixel]));
      }
      std::printf("step %u, gone at %.0f: at most %.8f apart\n", step, fadeEnd, worst);
      EXPECT_LE(worst, 1.0e-5f);
    }
  }
}

/**
 * The kernel that reads the screen's depth: the blur whose pixels share their reads gives the same light, at the view's
 * odd right and lower edges too.
 */
TEST(
  StandardOcclusion,
  GivesTheSameLightWithTheBlurInBlocks
)
{
  Runner runner;
  ASSERT_TRUE(runner.ready);
  for (const float hills : {0.0f, 6.0f}) {
    for (const float distance : {1.0f, 3.0f}) {
      Scene scene = MakeScene(hills, distance, 6, 4);
      scene.constants.rayParams[0] = 0.0f;
      scene.constants.sunShare = 0.75f;
      const float sun[4] = {0.48f, 0.64f, 0.6f, 0.35f};
      std::copy(std::begin(sun), std::end(sun), scene.constants.sun);
      scene.constants.contact[0] = 1.5f;
      scene.constants.contact[1] = 0.25f;
      const std::vector<float> before = runner.Draw(scene, 2U, 0U, 0U, false, &runner.standard);
      const std::vector<float> after = runner.Draw(scene, 2U, 0U, 0U, false, &runner.quads);
      ASSERT_EQ(before.size(), after.size());
      int shaded = 0;
      float worst = 0.0f;
      for (std::size_t pixel = 0; pixel < before.size(); ++pixel) {
        ASSERT_TRUE(std::isfinite(before[pixel]) && std::isfinite(after[pixel])) << pixel;
        shaded += before[pixel] < 0.95f ? 1 : 0;
        worst = std::max(worst, std::abs(before[pixel] - after[pixel]));
      }
      std::printf("hills %.0f, distance %.0f: %d pixels shaded, at most %.8f apart\n", hills, distance, shaded, worst);
      EXPECT_GT(shaded, 100);
      EXPECT_LE(worst, 1.0e-4f);
    }
  }
}

/**
 * The same with GTAO's result handed over: at full size every pixel takes its own value of it, at half size the terms
 * do.
 */
TEST(
  StandardOcclusion,
  GivesTheSameLightWithTheBlurInBlocksOverGtao
)
{
  Runner runner;
  ASSERT_TRUE(runner.ready);
  for (const int scale : {1, 2}) {
    Scene scene = MakeScene(6.0f, 1.0f, 6, 4);
    scene.constants.rayParams[0] = 0.0f;
    scene.constants.shadowParams[1] = 1.0f;
    scene.constants.shadowParams[2] = static_cast<float>(scale);
    scene.constants.shadowParams[3] = 1.0f;
    scene.constants.kernelOff = scale == 1 ? 1.0f : 0.0f;
    const int across = (kWidth + scene.left + scale - 1) / scale;
    const int down = (kHeight + scene.top + scale - 1) / scale;
    for (int at = 0; at < across * down; ++at) { // another value for each pixel, none of them fully open
      scene.gtao.push_back((0.35f + 0.6f * static_cast<float>(at * 37 % 101) / 101.0f) / 1.25f);
      scene.gtao.push_back(0.0f);
    }
    const std::vector<float> before = runner.Draw(scene, 2U, 0U, 0U, false, &runner.standard);
    const std::vector<float> after = runner.Draw(scene, 2U, 0U, 0U, false, &runner.quads);
    ASSERT_EQ(before.size(), after.size());
    float worst = 0.0f;
    float apart = 0.0f; // how far two pixels of one block are from each other
    int shaded = 0;
    for (std::size_t pixel = 0; pixel < before.size(); ++pixel) {
      ASSERT_TRUE(std::isfinite(before[pixel]) && std::isfinite(after[pixel])) << pixel;
      worst = std::max(worst, std::abs(before[pixel] - after[pixel]));
      apart = std::max(apart, pixel % 2U == 1U ? std::abs(after[pixel] - after[pixel - 1U]) : 0.0f);
      shaded += before[pixel] < 0.95f ? 1 : 0;
    }
    std::printf("GTAO at 1/%d: %d pixels shaded, at most %.8f apart\n", scale, shaded, worst);
    EXPECT_GT(shaded, 1000);
    EXPECT_LE(worst, 1.0e-4f);
    if (scale == 1) {
      EXPECT_GT(apart, 0.2f); // each pixel's own value came through the blur
    }
  }
}

TEST(
  RayPointsFilter,
  SmoothsTheRaysNoiseOverHills
)
{
  Runner runner;
  ASSERT_TRUE(runner.ready);
  for (const float distance : {0.4f, 1.0f, 4.0f}) {
    for (const float hills : {0.0f, 1.0f, 3.0f}) {
      Scene scene = MakeScene(hills, distance);
      scene.constants.contact[3] = 0.4f;
      const double second = Spread(scene, runner.Draw(scene, 2U));
      const double fourth = Spread(scene, runner.Draw(scene, 4U, 2U, 2U));
      std::printf(
        "%3.0f units away, hills %.0f high: noise left %.4f, every 4th pixel %.4f\n",
        74.0f * distance,
        hills,
        second,
        fourth
      );
      EXPECT_LT(fourth, second * 1.5);
    }
  }
}

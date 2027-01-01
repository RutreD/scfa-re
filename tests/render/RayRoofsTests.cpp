// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Host tests of ren_RayRoofs (src/moho/render/RayRoofs.h): the real HLSL of RayRoofsShader.h runs on a software
// Direct3D 11 device (WARP) for rays over hills with boxes turned every way on them, and each ray it would leave out is
// followed here through every triangle: none may meet one. That keeps the picture; how many it leaves out is the gain.

#define NOMINMAX
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <random>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "moho/render/RayRoofs.h"
#include "moho/render/RayRoofsShader.h"

using Microsoft::WRL::ComPtr;

namespace
{
  using Vector = std::array<float, 3>;
  using Triangle = std::array<Vector, 3>;

  /**
   * The traced ground: raw heights, one sample every `step` cells and at the far edge, as RayScene::AddTerrain.
   */
  struct Ground
  {
    int cells = 0;
    int step = 1;
    std::vector<int> at;                // the samples' places along an axis
    std::vector<std::uint16_t> heights; // of the samples

    [[nodiscard]] int Squares() const
    {
      return static_cast<int>(at.size()) - 1;
    }
    [[nodiscard]] Vector Corner(
      const int x,
      const int z
    ) const
    {
      const std::uint16_t raw = heights[static_cast<std::size_t>(z) * at.size() + static_cast<std::size_t>(x)];
      return {
        static_cast<float>(at[static_cast<std::size_t>(x)]),
        static_cast<float>(raw) / 128.0f,
        static_cast<float>(at[static_cast<std::size_t>(z)])
      };
    }
  };

  [[nodiscard]] Ground MakeGround(
    const int cells,
    const int step,
    const float hills
  )
  {
    Ground ground;
    ground.cells = cells;
    ground.step = step;
    for (int x = 0; x < cells; x += step) {
      ground.at.push_back(x);
    }
    ground.at.push_back(cells);
    for (const int z : ground.at) {
      for (const int x : ground.at) {
        const float height = 20.0f +
          hills * (std::sin(static_cast<float>(x) * 0.11f) + std::cos(static_cast<float>(z) * 0.07f + 1.0f)) +
          (x > 60 && x < 64 ? hills * 3.0f : 0.0f); // a wall of ground
        ground.heights.push_back(static_cast<std::uint16_t>(std::lround(height * 128.0f)));
      }
    }
    return ground;
  }

  struct Piece
  {
    float transform[3][4]{};
    moho::RayPieceBounds bounds;
  };

  struct Ray
  {
    Vector origin{};
    float reach = 0.0f;
    Vector direction{};
    float from = 0.0f;
  };
  static_assert(sizeof(Ray) == 32);

  [[nodiscard]] bool Meets(
    const Ray& ray,
    const Triangle& triangle
  )
  {
    double edge1[3];
    double edge2[3];
    double to[3];
    for (std::size_t k = 0; k < 3U; ++k) {
      edge1[k] = static_cast<double>(triangle[1][k]) - triangle[0][k];
      edge2[k] = static_cast<double>(triangle[2][k]) - triangle[0][k];
      to[k] = static_cast<double>(ray.origin[k]) - triangle[0][k];
    }
    const auto cross = [](const double* const a, const double* const b) {
      return std::array<double, 3>{a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
    };
    const double way[3] = {ray.direction[0], ray.direction[1], ray.direction[2]};
    const std::array<double, 3> p = cross(way, edge2);
    const double determinant = edge1[0] * p[0] + edge1[1] * p[1] + edge1[2] * p[2];
    if (std::abs(determinant) < 1.0e-12) {
      return false;
    }
    const double u = (to[0] * p[0] + to[1] * p[1] + to[2] * p[2]) / determinant;
    const std::array<double, 3> q = cross(to, edge1);
    const double v = (way[0] * q[0] + way[1] * q[1] + way[2] * q[2]) / determinant;
    const double t = (edge2[0] * q[0] + edge2[1] * q[1] + edge2[2] * q[2]) / determinant;
    return u >= -1.0e-6 && v >= -1.0e-6 && u + v <= 1.0 + 1.0e-6 && t >= ray.from && t <= ray.reach;
  }

  [[nodiscard]] bool MeetsGround(
    const Ray& ray,
    const Ground& ground
  )
  {
    const int squares = ground.Squares();
    const auto square = [&](const float place) {
      return std::clamp(static_cast<int>(std::floor(place / static_cast<float>(ground.step))), 0, squares - 1);
    };
    const float endX = ray.origin[0] + ray.direction[0] * ray.reach;
    const float endZ = ray.origin[2] + ray.direction[2] * ray.reach;
    const int left = square(std::min(ray.origin[0], endX) - 0.1f);
    const int right = square(std::max(ray.origin[0], endX) + 0.1f);
    const int bottom = square(std::max(ray.origin[2], endZ) + 0.1f);
    for (int z = square(std::min(ray.origin[2], endZ) - 0.1f); z <= bottom; ++z) {
      for (int x = left; x <= right; ++x) {
        const Vector a = ground.Corner(x, z);
        const Vector b = ground.Corner(x + 1, z);
        const Vector c = ground.Corner(x, z + 1);
        const Vector d = ground.Corner(x + 1, z + 1);
        if (Meets(ray, {a, c, b}) || Meets(ray, {b, c, d})) {
          return true;
        }
      }
    }
    return false;
  }

  [[nodiscard]] Vector Placed(
    const Piece& piece,
    const int corner
  )
  {
    const float local[3] = {
      (corner & 1) != 0 ? piece.bounds.high[0] : piece.bounds.low[0],
      (corner & 2) != 0 ? piece.bounds.high[1] : piece.bounds.low[1],
      (corner & 4) != 0 ? piece.bounds.high[2] : piece.bounds.low[2],
    };
    Vector out{};
    for (std::size_t axis = 0; axis < 3U; ++axis) {
      const float* const row = piece.transform[axis];
      out[axis] = row[0] * local[0] + row[1] * local[1] + row[2] * local[2] + row[3];
    }
    return out;
  }

  [[nodiscard]] bool MeetsPieces(
    const Ray& ray,
    const std::vector<Piece>& pieces
  )
  {
    constexpr int kFaces[6][4] = {{0, 1, 2, 3}, {4, 5, 6, 7}, {0, 1, 4, 5}, {2, 3, 6, 7}, {0, 2, 4, 6}, {1, 3, 5, 7}};
    for (const Piece& piece : pieces) {
      for (const int (&face)[4] : kFaces) {
        const Vector a = Placed(piece, face[0]);
        const Vector b = Placed(piece, face[1]);
        const Vector c = Placed(piece, face[2]);
        const Vector d = Placed(piece, face[3]);
        if (Meets(ray, {a, b, c}) || Meets(ray, {b, c, d})) {
          return true;
        }
      }
    }
    return false;
  }

  /**
   * Boxes of up to a building's size, turned about every axis: over the first `within` units, each third over
   * `spread`.
   */
  [[nodiscard]] std::vector<Piece> MakePieces(
    std::mt19937& random,
    const int count,
    const float within,
    const float spread
  )
  {
    std::uniform_real_distribution<float> unit(0.0f, 1.0f);
    std::vector<Piece> pieces;
    for (int index = 0; index < count; ++index) {
      const float place = index % 3 == 2 ? spread : within;
      Piece piece;
      const float a = unit(random) * 6.2831853f;
      const float b = unit(random) * 6.2831853f;
      const float scale = 0.05f + unit(random) * 0.2f;
      const float ca = std::cos(a);
      const float sa = std::sin(a);
      const float cb = std::cos(b);
      const float sb = std::sin(b);
      const float turned[3][3] = {{ca, -sa * cb, sa * sb}, {sa, ca * cb, -ca * sb}, {0.0f, sb, cb}};
      for (int row = 0; row < 3; ++row) {
        for (int column = 0; column < 3; ++column) {
          piece.transform[row][column] = turned[row][column] * scale;
        }
      }
      piece.transform[0][3] = unit(random) * place;
      piece.transform[1][3] = 18.0f + unit(random) * 6.0f;
      piece.transform[2][3] = unit(random) * place;
      for (int axis = 0; axis < 3; ++axis) {
        piece.bounds.low[axis] = -unit(random) * 12.0f;
        piece.bounds.high[axis] = piece.bounds.low[axis] + 1.0f + unit(random) * 24.0f;
      }
      pieces.push_back(piece);
    }
    return pieces;
  }

  void FillGround(
    moho::RayRoofs& roofs,
    const Ground& ground
  )
  {
    const int squares = ground.Squares();
    roofs.StartGround(squares, squares, static_cast<float>(ground.step));
    roofs.TraceGround(true);
    constexpr int kTile = 64;
    for (int tz = 0; tz < squares; tz += kTile) {
      for (int tx = 0; tx < squares; tx += kTile) {
        const int across = std::min(kTile, squares - tx);
        const int down = std::min(kTile, squares - tz);
        std::vector<std::uint16_t> corners;
        for (int z = 0; z <= down; ++z) {
          for (int x = 0; x <= across; ++x) {
            corners.push_back(ground.heights[static_cast<std::size_t>(tz + z) * ground.at.size() + tx + x]);
          }
        }
        roofs.SetGround(tx, tz, across, down, corners.data());
      }
    }
  }

  void Write(
    std::vector<std::uint32_t>& elements,
    const std::array<moho::RayRoofs::Run, 2>& runs
  )
  {
    for (const moho::RayRoofs::Run& run : runs) {
      ASSERT_LE(run.first + run.count, elements.size());
      if (run.count != 0U) {
        std::memcpy(elements.data() + run.first, run.data, run.count * sizeof(std::uint32_t));
      }
    }
  }

  void FillMeshes(
    moho::RayRoofs& roofs,
    const std::vector<Piece>& pieces,
    const float narrowest = 1.0f
  )
  {
    roofs.ClearMeshes();
    for (const Piece& piece : pieces) {
      roofs.AddMesh(piece.transform, piece.bounds);
    }
    roofs.FinishMeshes(narrowest);
  }

  /**
   * The buffer as the engine fills it.
   */
  [[nodiscard]] std::vector<std::uint32_t> Elements(
    moho::RayRoofs& roofs
  )
  {
    std::vector<std::uint32_t> elements(roofs.Capacity(), 0xCDCDCDCDU);
    Write(elements, roofs.TakeGround(true));
    EXPECT_LE(roofs.Meshes().size(), elements.size() * 2U);
    if (!roofs.Meshes().empty()) {
      std::memcpy(elements.data(), roofs.Meshes().data(), roofs.Meshes().size() * sizeof(std::uint16_t));
    }
    return elements;
  }

  class Runner
  {
  public:
    Runner()
    {
      D3D_FEATURE_LEVEL level{};
      if (
        FAILED(D3D11CreateDevice(
          nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0U, nullptr, 0U, D3D11_SDK_VERSION, &mDevice, &level, &mContext
        ))
      ) {
        return;
      }
      const std::string source =
        std::string("#define SCFA_RAY_ROOFS_CLOSER 1\n") + moho::kRayRoofsShaderHelpers + R"hlsl(
cbuffer Grids : register(b0)
{
    float4 GroundRoofs;
    float4 GroundRoofsSize;
    float4 MeshRoofs;
    float4 MeshRoofsSize;
    float4 GroundRoofsCloser;
    float4 GroundRoofsCloserSize;
    float4 MeshRoofsCloser;
    float4 MeshRoofsCloserSize;
    uint4 Count;
};
struct Ray { float3 origin; float reach; float3 direction; float from; };
StructuredBuffer<Ray> Rays : register(t0);
RWStructuredBuffer<uint> Out : register(u0);
[numthreads(64, 1, 1)]
void MissCS(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= Count.x) {
        return;
    }
    const Ray ray = Rays[id.x];
    const bool ground = RayMissesRoofs(ray.origin, ray.direction, ray.from, ray.reach, GroundRoofs, GroundRoofsSize);
    const bool meshes = RayMissesRoofs(ray.origin, ray.direction, ray.from, ray.reach, MeshRoofs, MeshRoofsSize);
    const bool groundTwice = RAY_MISSES_ROOFS(ray.origin, ray.direction, ray.from, ray.reach, Ground);
    const bool meshesTwice = RAY_MISSES_ROOFS(ray.origin, ray.direction, ray.from, ray.reach, Mesh);
    Out[id.x] = (ground ? 1u : 0u) | (meshes ? 2u : 0u) | (groundTwice ? 4u : 0u) | (meshesTwice ? 8u : 0u);
}
)hlsl";
      ComPtr<ID3DBlob> code;
      ComPtr<ID3DBlob> errors;
      if (
        FAILED(D3DCompile(
          source.data(), source.size(), "roofs", nullptr, nullptr, "MissCS", "cs_5_0", 0U, 0U, &code, &errors
        ))
      ) {
        ADD_FAILURE() << (errors ? static_cast<const char*>(errors->GetBufferPointer()) : "?");
        return;
      }
      mDevice->CreateComputeShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &mShader);
    }

    [[nodiscard]] bool Ready() const
    {
      return mShader != nullptr;
    }

    /**
     * For each ray: bit 0 it misses the ground's roofs, bit 1 the meshes', bits 2 and 3 the same with `closer` too.
     */
    [[nodiscard]] std::vector<std::uint32_t> Misses(
      const std::vector<Ray>& rays,
      const std::vector<std::uint32_t>& elements,
      const moho::RayRoofGrids& grids,
      const moho::RayRoofGrids& closer = {}
    ) const
    {
      struct Constants
      {
        moho::RayRoofGrids grids;
        moho::RayRoofGrids closer;
        std::uint32_t count[4]{};
      } constants;
      constants.grids = grids;
      constants.closer = closer;
      constants.count[0] = static_cast<std::uint32_t>(rays.size());
      D3D11_BUFFER_DESC desc{};
      desc.ByteWidth = sizeof(constants);
      desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
      D3D11_SUBRESOURCE_DATA data{};
      data.pSysMem = &constants;
      ComPtr<ID3D11Buffer> bound;
      mDevice->CreateBuffer(&desc, &data, &bound);
      const ComPtr<ID3D11ShaderResourceView> rayView = View(rays.data(), sizeof(Ray), rays.size());
      const ComPtr<ID3D11ShaderResourceView> roofView = View(elements.data(), sizeof(std::uint32_t), elements.size());

      desc = {};
      desc.ByteWidth = static_cast<UINT>(rays.size() * sizeof(std::uint32_t));
      desc.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
      desc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
      desc.StructureByteStride = sizeof(std::uint32_t);
      ComPtr<ID3D11Buffer> out;
      ComPtr<ID3D11UnorderedAccessView> write;
      mDevice->CreateBuffer(&desc, nullptr, &out);
      mDevice->CreateUnorderedAccessView(out.Get(), nullptr, &write);
      mContext->ClearState();
      mContext->CSSetShader(mShader.Get(), nullptr, 0U);
      mContext->CSSetConstantBuffers(0, 1, bound.GetAddressOf());
      mContext->CSSetShaderResources(0, 1, rayView.GetAddressOf());
      mContext->CSSetShaderResources(3, 1, roofView.GetAddressOf());
      mContext->CSSetUnorderedAccessViews(0, 1, write.GetAddressOf(), nullptr);
      mContext->Dispatch(static_cast<UINT>((rays.size() + 63U) / 64U), 1U, 1U);

      desc.BindFlags = 0U;
      desc.MiscFlags = 0U;
      desc.Usage = D3D11_USAGE_STAGING;
      desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
      ComPtr<ID3D11Buffer> staging;
      mDevice->CreateBuffer(&desc, nullptr, &staging);
      mContext->CopyResource(staging.Get(), out.Get());
      D3D11_MAPPED_SUBRESOURCE mapped{};
      if (FAILED(mContext->Map(staging.Get(), 0U, D3D11_MAP_READ, 0U, &mapped))) {
        return {};
      }
      const auto* const values = static_cast<const std::uint32_t*>(mapped.pData);
      std::vector<std::uint32_t> result(values, values + rays.size());
      mContext->Unmap(staging.Get(), 0U);
      return result;
    }

  private:
    [[nodiscard]] ComPtr<ID3D11ShaderResourceView> View(
      const void* const from,
      const std::size_t stride,
      const std::size_t count
    ) const
    {
      D3D11_BUFFER_DESC desc{};
      desc.ByteWidth = static_cast<UINT>(stride * count);
      desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
      desc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
      desc.StructureByteStride = static_cast<UINT>(stride);
      D3D11_SUBRESOURCE_DATA data{};
      data.pSysMem = from;
      ComPtr<ID3D11Buffer> buffer;
      ComPtr<ID3D11ShaderResourceView> view;
      mDevice->CreateBuffer(&desc, &data, &buffer);
      mDevice->CreateShaderResourceView(buffer.Get(), nullptr, &view);
      return view;
    }

    ComPtr<ID3D11Device> mDevice;
    ComPtr<ID3D11DeviceContext> mContext;
    ComPtr<ID3D11ComputeShader> mShader;
  };

  /**
   * Rays as the kernels send them, from a little above the ground upwards, and every fifth one anywhere at all.
   */
  [[nodiscard]] std::vector<Ray> MakeRays(
    std::mt19937& random,
    const Ground& ground,
    const float reach,
    const std::size_t count
  )
  {
    std::uniform_real_distribution<float> unit(0.0f, 1.0f);
    std::vector<Ray> rays;
    const auto size = static_cast<float>(ground.cells);
    while (rays.size() < count) {
      Ray ray;
      const bool wild = rays.size() % 5U == 0U;
      ray.reach = reach;
      ray.origin[0] = unit(random) * (size + 20.0f) - 10.0f;
      ray.origin[2] = unit(random) * (size + 20.0f) - 10.0f;
      if (rays.size() % 7U == 0U) { // on the cells' edges
        ray.origin[0] = std::round(ray.origin[0]);
        ray.origin[2] = std::round(ray.origin[2]);
      }
      const int x = std::clamp(static_cast<int>(ray.origin[0]) / ground.step, 0, ground.Squares());
      const int z = std::clamp(static_cast<int>(ray.origin[2]) / ground.step, 0, ground.Squares());
      ray.origin[1] = ground.Corner(x, z)[1] + (wild ? unit(random) * 12.0f - 3.0f : 0.1f + unit(random) * 0.6f);
      const float up = std::sqrt(1.0f - unit(random) * 0.95f);
      const float turn = unit(random) * 6.2831853f;
      const float flat = std::sqrt(std::max(1.0f - up * up, 0.0f));
      ray.direction = {flat * std::cos(turn), wild && unit(random) < 0.4f ? -up : up, flat * std::sin(turn)};
      ray.from = rays.size() % 2U == 0U ? 0.01f : 0.3f / std::max(ray.direction[1], 0.2f);
      if (ray.from < reach) {
        rays.push_back(ray);
      }
    }
    return rays;
  }
} // namespace

TEST(
  RayRoofs,
  LeaveOutOnlyRaysThatMeetNothing
)
{
  const Runner runner;
  ASSERT_TRUE(runner.Ready());
  std::mt19937 random(12345U);
  struct Case
  {
    int cells;
    int step;
    float hills;
    int pieces;
    float spread;
  };
  // Gentle ground; steep ground; ground sampled every third cell with a cut last square; meshes far beyond the ground,
  // for cells wider than a unit.
  for (const Case& scene :
       {Case{150, 1, 0.4f, 60, 150.0f},
        Case{150, 1, 5.0f, 60, 150.0f},
        Case{200, 3, 1.5f, 40, 200.0f},
        Case{130, 1, 1.0f, 30, 900.0f}}) {
    const Ground ground = MakeGround(scene.cells, scene.step, scene.hills);
    const std::vector<Piece> pieces = MakePieces(random, scene.pieces, static_cast<float>(scene.cells), scene.spread);
    moho::RayRoofs roofs;
    FillGround(roofs, ground);
    FillMeshes(roofs, pieces);
    const std::vector<std::uint32_t> elements = Elements(roofs);
    for (const float reach : {2.0f, 10.0f}) {
      const std::vector<Ray> rays = MakeRays(random, ground, reach, 60000U);
      const std::vector<std::uint32_t> misses = runner.Misses(rays, elements, roofs.For(reach));
      ASSERT_EQ(misses.size(), rays.size());
      int groundHits = 0;
      int meshHits = 0;
      int groundOut = 0;
      int meshOut = 0;
      int wrong = 0;
      for (std::size_t index = 0; index < rays.size(); ++index) {
        const bool meetsGround = MeetsGround(rays[index], ground);
        const bool meetsPieces = MeetsPieces(rays[index], pieces);
        const bool leftOutGround = (misses[index] & 1U) != 0U;
        const bool leftOutPieces = (misses[index] & 2U) != 0U;
        groundHits += meetsGround ? 1 : 0;
        meshHits += meetsPieces ? 1 : 0;
        groundOut += leftOutGround ? 1 : 0;
        meshOut += leftOutPieces ? 1 : 0;
        wrong += (meetsGround && leftOutGround) || (meetsPieces && leftOutPieces) ? 1 : 0;
      }
      std::printf(
        "hills %.1f, a sample every %d, reach %2.0f: ground met by %5d, left out for %5d; meshes met by %5d, left out "
        "for %5d of %zu\n",
        scene.hills,
        scene.step,
        reach,
        groundHits,
        groundOut,
        meshHits,
        meshOut,
        rays.size()
      );
      EXPECT_EQ(wrong, 0);
      EXPECT_GT(groundHits, 100);
      EXPECT_GT(meshHits, 20);
      EXPECT_GT(meshOut, static_cast<int>(rays.size() / 3U));
      if (scene.hills < 1.0f) {
        EXPECT_GT(groundOut, static_cast<int>(rays.size() / 2U));
      }
    }
  }
}

/**
 * A second look in narrower cells rules out more rays, and none that meets anything (ren_RayRoofsCloser).
 */
TEST(
  RayRoofs,
  ACloserLookLeavesOutMoreAndOnlyRaysThatMeetNothing
)
{
  const Runner runner;
  ASSERT_TRUE(runner.Ready());
  std::mt19937 random(4711U);
  struct Case
  {
    int cells;
    int step;
    float hills;
    float spread;
    bool halves; // the meshes lie close enough together for cells of half a unit
  };
  for (const Case& scene :
       {Case{110, 1, 0.8f, 105.0f, true},
        Case{110, 1, 5.0f, 105.0f, true},
        Case{111, 2, 1.5f, 105.0f, true},
        Case{200, 3, 1.5f, 200.0f, false},
        Case{130, 1, 1.0f, 900.0f, false}}) {
    const Ground ground = MakeGround(scene.cells, scene.step, scene.hills);
    const std::vector<Piece> pieces = MakePieces(random, 60, static_cast<float>(scene.cells) - 5.0f, scene.spread);
    moho::RayRoofs roofs;
    FillGround(roofs, ground);
    FillMeshes(roofs, pieces, 0.5f);
    const std::vector<std::uint32_t> elements = Elements(roofs);
    for (const float reach : {2.0f, 10.0f}) {
      const moho::RayRoofGrids closer = roofs.Closer(reach);
      // Bounce light's rays find cells of a square for the ground, ambient light's have those already.
      EXPECT_EQ(closer.ground.size[3] > 0.0f, reach > 4.0f * static_cast<float>(scene.step)) << reach;
      if (scene.halves) {
        EXPECT_FLOAT_EQ(closer.meshes.place[2], reach > 4.0f ? 1.0f : 2.0f);
        EXPECT_GT(closer.meshes.size[3], 0.0f);
      }
      const std::vector<Ray> rays = MakeRays(random, ground, reach, 40000U);
      const std::vector<std::uint32_t> misses = runner.Misses(rays, elements, roofs.For(reach), closer);
      ASSERT_EQ(misses.size(), rays.size());
      int out[4]{};
      int wrong = 0;
      int lost = 0; // ruled out by the first look alone, but not by the two
      for (std::size_t index = 0; index < rays.size(); ++index) {
        const std::uint32_t miss = misses[index];
        for (std::uint32_t bit = 0U; bit < 4U; ++bit) {
          out[bit] += static_cast<int>((miss >> bit) & 1U);
        }
        lost += (miss & 3U & ~(miss >> 2U)) != 0U ? 1 : 0;
        wrong += ((miss & 4U) != 0U && MeetsGround(rays[index], ground)) ||
            ((miss & 8U) != 0U && MeetsPieces(rays[index], pieces))
          ? 1
          : 0;
      }
      std::printf(
        "hills %.1f, a sample every %d, reach %2.0f: ground left out for %5d, then %5d; meshes for %5d, then %5d of "
        "%zu\n",
        scene.hills,
        scene.step,
        reach,
        out[0],
        out[2],
        out[1],
        out[3],
        rays.size()
      );
      EXPECT_EQ(wrong, 0);
      EXPECT_EQ(lost, 0);
      if (closer.ground.size[3] > 0.0f) {
        EXPECT_GT(out[2], out[0]);
      } else {
        EXPECT_EQ(out[2], out[0]);
      }
      if (closer.meshes.size[3] > 0.0f) {
        EXPECT_GT(out[3], out[1]);
      } else {
        EXPECT_EQ(out[3], out[1]);
      }
    }
  }
}

TEST(
  RayRoofs,
  TraceEverythingTheyDoNotKnow
)
{
  const Runner runner;
  ASSERT_TRUE(runner.Ready());
  std::mt19937 random(7U);
  const Ground ground = MakeGround(100, 1, 0.4f);
  std::vector<Ray> rays = MakeRays(random, ground, 2.0f, 2000U);
  for (Ray& ray : rays) { // over the ground
    ray.origin[0] = std::clamp(ray.origin[0], 5.0f, 95.0f);
    ray.origin[2] = std::clamp(ray.origin[2], 5.0f, 95.0f);
  }
  const auto count = [&](moho::RayRoofs& roofs, const std::uint32_t bit) {
    const std::vector<std::uint32_t> misses = runner.Misses(rays, Elements(roofs), roofs.For(2.0f), roofs.Closer(2.0f));
    return std::count_if(misses.begin(), misses.end(), [bit](const std::uint32_t miss) {
      return (miss & bit) != 0U;
    });
  };

  moho::RayRoofs roofs;
  roofs.StartGround(100, 100, 1.0f); // no tile of it yet
  roofs.TraceGround(true);
  roofs.ClearMeshes();
  roofs.FinishMeshes();
  EXPECT_EQ(count(roofs, 1U | 4U), 0);
  EXPECT_EQ(count(roofs, 2U), static_cast<std::ptrdiff_t>(rays.size())); // no mesh: nothing to meet
  roofs.TraceGround(false);
  EXPECT_EQ(count(roofs, 1U), static_cast<std::ptrdiff_t>(rays.size())); // no ground in the scene

  roofs.TraceGround(true);
  roofs.StartGround(5000, 5000, 1.0f); // more than the map holds
  EXPECT_EQ(count(roofs, 1U), 0);

  Piece piece = MakePieces(random, 1, 50.0f, 50.0f)[0];
  piece.transform[0][3] = NAN;
  FillMeshes(roofs, {piece}, 0.5f);
  EXPECT_EQ(count(roofs, 2U | 8U), 0);
}

TEST(
  RayRoofs,
  AChangedTileWritesWhatAWholeMapWould
)
{
  Ground ground = MakeGround(200, 1, 1.0f);
  moho::RayRoofs kept;
  FillGround(kept, ground);
  std::vector<std::uint32_t> elements(kept.Capacity(), 0U);
  Write(elements, kept.TakeGround(true));

  // One tile rises and falls in places, its edges with it.
  std::vector<std::uint16_t> corners;
  for (int z = 64; z <= 128; ++z) {
    for (int x = 128; x <= 192; ++x) {
      std::uint16_t& height = ground.heights[static_cast<std::size_t>(z) * ground.at.size() + x];
      height = static_cast<std::uint16_t>(height + (x * 7 + z * 3) % 400 - 200);
      corners.push_back(height);
    }
  }
  // The tiles that share its edges are rebuilt with it.
  moho::RayRoofs fresh;
  FillGround(fresh, ground);
  const auto tile = [&](const int tx, const int tz) {
    std::vector<std::uint16_t> own;
    const int across = std::min(64, 200 - tx);
    const int down = std::min(64, 200 - tz);
    for (int z = 0; z <= down; ++z) {
      for (int x = 0; x <= across; ++x) {
        own.push_back(ground.heights[static_cast<std::size_t>(tz + z) * ground.at.size() + tx + x]);
      }
    }
    kept.SetGround(tx, tz, across, down, own.data());
  };
  kept.SetGround(128, 64, 64, 64, corners.data());
  for (const int tz : {0, 64, 128}) {
    for (const int tx : {64, 128, 192}) {
      tile(tx, tz);
    }
  }
  Write(elements, kept.TakeGround(false));
  std::vector<std::uint32_t> whole(fresh.Capacity(), 0U);
  Write(whole, fresh.TakeGround(true));
  EXPECT_EQ(elements, whole);

  const std::array<moho::RayRoofs::Run, 2> nothing = kept.TakeGround(false);
  EXPECT_EQ(nothing[0].count + nothing[1].count, 0U);
}

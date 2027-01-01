// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/terrain/water/WaterOcean.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <random>
#include <string>
#include <vector>

#include "scfa/core/utils/Logging.h"
#include "scfa/gal/Device.hpp"
#include "scfa/gal/DeviceContext.hpp"
#include "scfa/gal/EffectVariable.hpp"
#include "scfa/gal/GpuDriven.h"
#include "scfa/gal/OutputContext.hpp"
#include "scfa/gal/RenderProfiler.h"
#include "scfa/gal/RenderTarget.hpp"
#include "scfa/gal/RenderTargetContext.hpp"
#include "moho/console/CConCommand.h"
#include "moho/misc/ID3DDeviceResources.h"
#include "moho/render/d3d/CD3DDevice.h"
#include "moho/render/d3d/CD3DDeviceResources.h"
#include "moho/render/d3d/ShaderVar.h"
#include "moho/render/textures/CD3DDynamicTextureSheet.h"

namespace moho::water
{
  int ren_WaterOcean = 0;
  static int ren_WaterOceanHeight = 100;
  static int ren_WaterOceanLength = 40;
  static int ren_WaterOceanChop = 100;
  static int ren_WaterOceanFoam = 100;
  static int ren_WaterOceanNormal = 100;
  static int ren_WaterOceanHullCalm = 100;

  static TConVar<int> gTConVar_ren_WaterOcean(
    "ren_WaterOcean",
    "Direct3D 12 and Vulkan, with ren_WaterSim and ren_WaterGrid: an ocean whose waves come from a wind-sea spectrum "
    "transformed by an FFT (1); 0 the wave simulation's own swell. The water effect is built again when it changes",
    &ren_WaterOcean
  );
  static TConVar<int> gTConVar_ren_WaterOceanHeight(
    "ren_WaterOceanHeight",
    "ren_WaterOcean: height of the open sea, percent of a significant wave height of one world unit (100)",
    &ren_WaterOceanHeight
  );
  static TConVar<int> gTConVar_ren_WaterOceanLength(
    "ren_WaterOceanLength",
    "ren_WaterOcean: the wave length the sea's energy peaks at, world units (40)",
    &ren_WaterOceanLength
  );
  static TConVar<int> gTConVar_ren_WaterOceanChop(
    "ren_WaterOceanChop",
    "ren_WaterOcean: how far the crests are pulled together (sharp crests, flat troughs), percent (100)",
    &ren_WaterOceanChop
  );
  static TConVar<int> gTConVar_ren_WaterOceanFoam(
    "ren_WaterOceanFoam",
    "ren_WaterOcean: whitecaps where the surface folds, percent (100); 0 none",
    &ren_WaterOceanFoam
  );
  static TConVar<int> gTConVar_ren_WaterOceanNormal(
    "ren_WaterOceanNormal",
    "ren_WaterOcean: how strongly the ocean's slopes bend the water's normal, percent (100)",
    &ren_WaterOceanNormal
  );
  static TConVar<int> gTConVar_ren_WaterOceanHullCalm(
    "ren_WaterOceanHullCalm",
    "ren_WaterOcean: the water at a hull stays at the sea's level, percent of the hull's radius around it (100); 0 "
    "waves lift the water at hulls too",
    &ren_WaterOceanHullCalm
  );

  namespace
  {
    using namespace scfa::gal;

    constexpr std::uint32_t kN = 256; // samples per side of a cascade
    constexpr std::uint32_t kCascades = 3;
    constexpr std::uint32_t kTileSide = kN + 2; // a cascade in the atlas, with one wrapped texel each side
    constexpr std::uint32_t kAtlasW = kTileSide * kCascades;
    constexpr std::uint32_t kAtlasH =
      kTileSide * 2U;                     // row 0: displacement x, height, displacement z, fold; row 1: slopes, foam
    constexpr std::uint32_t kFormat = 9U; // RGBA16F render target (DxgiFormats.cpp)
    constexpr float kLength[kCascades] = {192.0f, 48.0f, 12.0f}; // world units a cascade repeats over
    constexpr float kGravity =
      3.2f; // world units / s^2: the deep-water dispersion of the wave simulation (sqrt(3.2 k))
    constexpr float kPeriod = 256.0f; // seconds the sea repeats over (the frequencies are multiples of 2 pi / period)
    constexpr std::size_t kMaxHulls = 16;

    struct OceanConstants
    {
      float a[4]; // time (s, within the period), crest pull (lambda), foam kept this frame, fold that starts foam
      float b[4]; // gravity, 2 pi / period, foam gain, unused
      float l[4]; // the length of each cascade, unused
    };

    constexpr char kOceanSource[] = R"HLSL(
cbuffer OceanConstants : register(b0)
{
    float4 oA;
    float4 oB;
    float4 oL;
};

StructuredBuffer<float4> In0 : register(t0);
RWStructuredBuffer<float4> Out0 : register(u0);

// two banks of four complex signals of one row (or column) of 256: the FFT goes from one bank to the other each stage
groupshared float2 gF[2][4][256];

float2 CMul(float2 a, float2 b)
{
    return float2(a.x * b.x - a.y * b.y, a.x * b.y + a.y * b.x);
}

// An inverse FFT of 256 points in place over bank 0 (radix 2, Stockham: the result is in natural order). Thread t does
// butterfly (t & 127) of signals 2 (t >> 7) and 2 (t >> 7) + 1. Eight stages: the result ends in bank 0.
void InverseFft(uint t)
{
    uint b = t & 127u;
    uint s0 = (t >> 7) * 2u;
    [unroll] for (uint stage = 0u; stage < 8u; ++stage)
    {
        uint src = stage & 1u;
        uint dst = src ^ 1u;
        uint p = 1u << stage;
        uint k = b & (p - 1u);
        float angle = 3.14159265 * (float)k / (float)p;
        float2 w = float2(cos(angle), sin(angle));
        uint o = (b << 1) - k;
        [unroll] for (uint j = 0u; j < 2u; ++j)
        {
            uint s = s0 + j;
            float2 u0 = gF[src][s][b];
            float2 u1 = CMul(gF[src][s][b + 128u], w);
            gF[dst][s][o] = u0 + u1;
            gF[dst][s][o + p] = u0 - u1;
        }
        GroupMemoryBarrierWithGroupSync();
    }
}

// One row of one cascade: the spectrum moved to the time, its derivatives, packed two real fields to a complex signal
// (A + iB of two Hermitian spectra transforms to a + ib), and the transform along x.
[numthreads(256, 1, 1)]
void OceanRowsCS(uint3 gid : SV_GroupID, uint t : SV_GroupIndex)
{
    uint c = gid.y;
    uint row = gid.x;
    uint idx = (c * 256u + row) * 256u + t;
    float len = c == 0u ? oL.x : (c == 1u ? oL.y : oL.z);
    float2 kv = (float2((float)t, (float)row) - 128.0) * (6.2831853 / len);
    float kl = length(kv);
    float4 h0 = In0[idx];
    float omega = floor(sqrt(oB.x * kl) / oB.y) * oB.y;   // a multiple of 2 pi / period: the sea repeats exactly
    float phase = omega * oA.x;
    float cs = cos(phase);
    float sn = sin(phase);
    float2 h = float2(h0.x * cs - h0.y * sn, h0.x * sn + h0.y * cs) + float2(h0.z * cs + h0.w * sn, h0.w * cs - h0.z * sn);
    float2 ih = float2(-h.y, h.x);
    float invk = kl > 1.0e-6 ? 1.0 / kl : 0.0;
    float2 dx = -ih * (kv.x * invk);   // horizontal displacement: -i k / |k| h
    float2 dz = -ih * (kv.y * invk);
    float2 sx = ih * kv.x;             // slope: i k h
    float2 sz = ih * kv.y;
    float2 dxx = h * (kv.x * kv.x * invk);   // derivatives of the displacement (the fold of the surface)
    float2 dzz = h * (kv.y * kv.y * invk);
    float2 dxz = h * (kv.x * kv.y * invk);
    gF[0][0][t] = h + float2(-dx.y, dx.x);
    gF[0][1][t] = dz + float2(-sx.y, sx.x);
    gF[0][2][t] = sz + float2(-dxx.y, dxx.x);
    gF[0][3][t] = dzz + float2(-dxz.y, dxz.x);
    GroupMemoryBarrierWithGroupSync();
    InverseFft(t);
    Out0[idx * 2u] = float4(gF[0][0][t], gF[0][1][t]);
    Out0[idx * 2u + 1u] = float4(gF[0][2][t], gF[0][3][t]);
}

// One column of one cascade: the transform along z, the sign of the centred spectrum, and the result: displacement x,
// height, displacement z, fold (the Jacobian of the displaced surface); slope x, slope z, foam (kept over frames).
[numthreads(256, 1, 1)]
void OceanColumnsCS(uint3 gid : SV_GroupID, uint t : SV_GroupIndex)
{
    uint c = gid.y;
    uint col = gid.x;
    uint idx = (c * 256u + t) * 256u + col;
    float4 a = In0[idx * 2u];
    float4 b = In0[idx * 2u + 1u];
    gF[0][0][t] = a.xy;
    gF[0][1][t] = a.zw;
    gF[0][2][t] = b.xy;
    gF[0][3][t] = b.zw;
    GroupMemoryBarrierWithGroupSync();
    InverseFft(t);
    float sgn = ((col + t) & 1u) != 0u ? -1.0 : 1.0;
    float2 r0 = gF[0][0][t] * sgn;
    float2 r1 = gF[0][1][t] * sgn;
    float2 r2 = gF[0][2][t] * sgn;
    float2 r3 = gF[0][3][t] * sgn;
    float lam = oA.y;
    float jacobian = (1.0 + lam * r2.y) * (1.0 + lam * r3.x) - lam * lam * r3.y * r3.y;
    float foam = Out0[idx * 2u + 1u].z * oA.z;
    foam = max(foam, saturate((oA.w - jacobian) * oB.z));
    Out0[idx * 2u] = float4(r0.y * lam, r0.x, r1.x * lam, jacobian);
    Out0[idx * 2u + 1u] = float4(r1.y, r2.x, foam, 0.0);
}

float4 OceanVS(uint id : SV_VertexID) : SV_Position
{
    float2 uv = float2((id << 1) & 2, id & 2);
    return float4(uv * 2.0 - 1.0, 0.0, 1.0);
}

// The atlas the water effect samples: each cascade with one wrapped texel on each side, so a bilinear tap wraps.
float4 OceanCopyPS(float4 position : SV_Position) : SV_Target
{
    uint2 p = uint2(position.xy);
    uint c = p.x / 258u;
    uint lx = (p.x % 258u + 255u) % 256u;
    uint r = p.y / 258u;
    uint lz = (p.y % 258u + 255u) % 256u;
    return In0[((c * 256u + lz) * 256u + lx) * 2u + r];
}
)HLSL";

    struct EffectVars
    {
      ShaderVar atlas{};
      ShaderVar field{};
      ShaderVar params{};
      ShaderVar sizes{};
      ShaderVar hulls{};
      EffectVars()
      {
        RegisterShaderVar("waterOcean", &atlas, "water2");
        RegisterShaderVar("waterOceanField", &field, "water2");
        RegisterShaderVar("waterOceanParams", &params, "water2");
        RegisterShaderVar("waterOceanSizes", &sizes, "water2");
        RegisterShaderVar("waterOceanHulls", &hulls, "water2");
      }
    };

    struct OceanState
    {
      EffectVars vars;
      Device* device = nullptr;
      std::shared_ptr<GpuProgram> rows;
      std::shared_ptr<GpuProgram> columns;
      std::shared_ptr<GpuProgram> copy;
      std::shared_ptr<GpuBuffer> spectrum;
      std::shared_ptr<GpuBuffer> transformed;
      std::shared_ptr<GpuBuffer> result;
      std::shared_ptr<RenderTarget> atlas;
      bool failed = false;
      /**
       * the spectrum the buffer holds
       */
      float spectrumSeed = -1.0f;
      float spectrumWind = -100.0f;
      int spectrumHeight = -1;
      int spectrumLength = -1;
      /**
       * the open-water field: one B8G8R8A8 texel per 2 x 2 unit block (red: how much of the open sea's waves the place
       * has), made on the CPU with the shore field and turned into a texture when the ocean runs
       */
      std::vector<std::uint32_t> fieldTexels;
      std::uint32_t fieldW = 0U;
      std::uint32_t fieldH = 0U;
      std::uint32_t fieldRevision = 0U;
      std::uint32_t fieldTextureRevision = ~0U;
      ID3DDeviceResources::DynamicTextureSheetHandle fieldTexture;
      std::vector<float> hulls; // x, z, radius per hull of this frame
      bool builtWanted = false; // the switch the water effect was last built for
      bool built = false;       // the water effect has been built once
      bool patched = false;     // and has the ocean patch
      bool loggedOn = false;
    };

    OceanState& GetOcean()
    {
      static OceanState* const state = new OceanState(); // the effect unlinks its shader vars on its own schedule
      return *state;
    }

    DeviceApi ActiveApi()
    {
      Device* const device = Device::GetInstance();
      const DeviceContext* const context = device != nullptr ? device->GetDeviceContext() : nullptr;
      return context != nullptr ? context->mDeviceType : DeviceApi::Unset;
    }

    float Smoothstep(
      const float a,
      const float b,
      const float x
    )
    {
      const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f);
      return t * t * (3.0f - 2.0f * t);
    }

    /**
     * The wind sea as a directional JONSWAP spectrum, a Gaussian draw per wave number, scaled so that the significant
     * height (four standard deviations of the surface) is the one asked for.
     */
    std::vector<float> BuildSpectrum(
      const float seed,
      const float windAngle,
      const float significantHeight,
      const float peakLength
    )
    {
      std::vector<float> data(static_cast<std::size_t>(kCascades) * kN * kN * 4U, 0.0f);
      std::vector<float> re(static_cast<std::size_t>(kCascades) * kN * kN, 0.0f);
      std::vector<float> im(re.size(), 0.0f);
      const float kp = 6.2831853f / std::max(peakLength, 1.0f);
      const float wp = std::sqrt(kGravity * kp);
      // the band of each cascade: from its own longest wave (0 for the first) to six waves of the next cascade
      float bandLo[kCascades];
      float bandHi[kCascades];
      for (std::uint32_t c = 0; c < kCascades; ++c) {
        bandLo[c] = c == 0U ? 0.0f : bandHi[c - 1U];
        bandHi[c] = c + 1U < kCascades ? 6.0f * 6.2831853f / kLength[c + 1U] : 1.0e9f;
      }
      std::mt19937 rng(static_cast<std::uint32_t>(seed * 7919.0f) ^ 0x6f63ea6eU);
      std::normal_distribution<float> gauss(0.0f, 1.0f);
      double variance = 0.0;
      for (std::uint32_t c = 0; c < kCascades; ++c) {
        const float dk = 6.2831853f / kLength[c];
        for (std::uint32_t m = 0; m < kN; ++m) {
          for (std::uint32_t n = 0; n < kN; ++n) {
            const float kx = (static_cast<float>(n) - 128.0f) * dk;
            const float kz = (static_cast<float>(m) - 128.0f) * dk;
            const float k = std::sqrt(kx * kx + kz * kz);
            const float xr = gauss(rng);
            const float xi = gauss(rng);
            if (!(k >= bandLo[c] && k < bandHi[c]) || k < 1.0e-6f) {
              continue;
            }
            const float w = std::sqrt(kGravity * k);
            // JONSWAP in frequency (gamma 3.3), to wave numbers (d omega / dk = g / (2 omega), and 1 / k for the polar
            // to the plane)
            const float sigma = w <= wp ? 0.07f : 0.09f;
            const float r = std::exp(-((w - wp) * (w - wp)) / (2.0f * sigma * sigma * wp * wp));
            const float jonswap = std::pow(w, -5.0f) * std::exp(-1.25f * std::pow(wp / w, 4.0f)) * std::pow(3.3f, r);
            const float energy = jonswap * (kGravity / (2.0f * w)) / k;
            // spread about the wind: cos^(2s) of half the angle, s = 8 (little runs against the wind)
            const float theta = std::atan2(kz, kx) - windAngle;
            const float spread = std::pow(std::fabs(std::cos(0.5f * theta)), 16.0f);
            // the shortest ripples fade (a tenth of a unit is below a pixel at any zoom the game has)
            const float shortCut = std::exp(-(k * 0.03f) * (k * 0.03f));
            const float amplitude = std::sqrt(std::max(energy * spread * shortCut, 0.0f)) * dk * 0.70710678f;
            const std::size_t at = (static_cast<std::size_t>(c) * kN + m) * kN + n;
            re[at] = xr * amplitude;
            im[at] = xi * amplitude;
            variance += 2.0 * (static_cast<double>(re[at]) * re[at] + static_cast<double>(im[at]) * im[at]);
          }
        }
      }
      const float target = 0.25f * significantHeight;
      const float scale = variance > 0.0 ? target / static_cast<float>(std::sqrt(variance)) : 0.0f;
      for (std::uint32_t c = 0; c < kCascades; ++c) {
        for (std::uint32_t m = 0; m < kN; ++m) {
          for (std::uint32_t n = 0; n < kN; ++n) {
            const std::size_t at = (static_cast<std::size_t>(c) * kN + m) * kN + n;
            const std::size_t mirror =
              (static_cast<std::size_t>(c) * kN + ((kN - m) & (kN - 1U))) * kN + ((kN - n) & (kN - 1U));
            data[at * 4U + 0U] = re[at] * scale;
            data[at * 4U + 1U] = im[at] * scale;
            data[at * 4U + 2U] = re[mirror] * scale;
            data[at * 4U + 3U] = -im[mirror] * scale;
          }
        }
      }
      return data;
    }

    bool EnsureResources(
      OceanState& o,
      Device& device
    )
    {
      if (o.device != &device) {
        o.rows.reset();
        o.columns.reset();
        o.copy.reset();
        o.spectrum.reset();
        o.transformed.reset();
        o.result.reset();
        o.atlas.reset();
        o.spectrumSeed = -1.0f;
        o.failed = false;
        o.device = &device;
      }
      if (o.failed) {
        return false;
      }
      if (o.rows == nullptr || o.columns == nullptr || o.copy == nullptr) {
        GpuProgramDesc rows;
        rows.name = "WaterOceanRows";
        rows.source = kOceanSource;
        rows.sourceBytes = sizeof(kOceanSource) - 1U;
        rows.computeEntry = "OceanRowsCS";
        o.rows = device.CreateGpuProgram(rows);
        GpuProgramDesc columns = rows;
        columns.name = "WaterOceanColumns";
        columns.computeEntry = "OceanColumnsCS";
        o.columns = device.CreateGpuProgram(columns);
        GpuProgramDesc copy;
        copy.name = "WaterOceanCopy";
        copy.source = kOceanSource;
        copy.sourceBytes = sizeof(kOceanSource) - 1U;
        copy.vertexEntry = "OceanVS";
        copy.pixelEntry = "OceanCopyPS";
        copy.blend = GpuBlend::Opaque;
        copy.sampler = GpuSampler::PointClamp;
        o.copy = device.CreateGpuProgram(copy);
        if (o.rows == nullptr || o.columns == nullptr || o.copy == nullptr) {
          scfa::Warnf("Water ocean disabled: its GPU programs did not compile");
          o.failed = true;
          return false;
        }
      }
      if (o.spectrum == nullptr) {
        GpuBufferDesc spectrum;
        spectrum.name = "WaterOceanSpectrum";
        spectrum.stride = 16U;
        spectrum.capacity = kCascades * kN * kN;
        o.spectrum = device.CreateGpuBuffer(spectrum);
        GpuBufferDesc work;
        work.name = "WaterOceanRowsOut";
        work.stride = 16U;
        work.capacity = kCascades * kN * kN * 2U;
        work.shaderWrite = true;
        o.transformed = device.CreateGpuBuffer(work);
        work.name = "WaterOceanResult";
        o.result = device.CreateGpuBuffer(work);
        if (o.spectrum == nullptr || o.transformed == nullptr || o.result == nullptr) {
          scfa::Warnf("Water ocean disabled: its GPU buffers could not be created");
          o.failed = true;
          return false;
        }
        const std::vector<float> zeros(static_cast<std::size_t>(kCascades) * kN * kN * 2U * 4U, 0.0f);
        device.UpdateGpuBuffer(*o.result, 0U, kCascades * kN * kN * 2U, zeros.data());
        o.spectrumSeed = -1.0f;
      }
      if (o.atlas == nullptr) {
        const RenderTargetContext context(kAtlasW, kAtlasH, kFormat);
        o.atlas = device.CreateRenderTarget(&context);
        if (o.atlas == nullptr) {
          scfa::Warnf("Water ocean disabled: no %ux%u RGBA16F render target", kAtlasW, kAtlasH);
          o.failed = true;
          return false;
        }
        scfa::Logf("Water ocean: %u cascades of %ux%u, atlas %ux%u RGBA16F", kCascades, kN, kN, kAtlasW, kAtlasH);
      }
      return true;
    }

    bool EnsureFieldTexture(
      OceanState& o
    )
    {
      if (o.fieldTexels.empty()) {
        return false;
      }
      if (o.fieldTexture != nullptr && o.fieldTextureRevision == o.fieldRevision) {
        return true;
      }
      o.fieldTexture.reset();
      CD3DDevice* const device = D3D_GetDevice();
      ID3DDeviceResources* const resources = device != nullptr ? device->GetResources() : nullptr;
      if (resources == nullptr) {
        return false;
      }
      ID3DDeviceResources::DynamicTextureSheetHandle sheet{};
      // gal format 2: B8G8R8A8; a managed sheet keeps its contents through a device reset
      (void)resources->NewDynamicTextureSheet(sheet, static_cast<int>(o.fieldW), static_cast<int>(o.fieldH), 2);
      std::uint32_t pitch = 0U;
      void* bits = nullptr;
      if (!sheet || !sheet->Lock(&pitch, &bits) || bits == nullptr) {
        scfa::Warnf("Water ocean: the open-water field texture could not be made");
        o.fieldTextureRevision = o.fieldRevision; // not again every frame
        return false;
      }
      auto* const row0 = static_cast<std::uint8_t*>(bits);
      for (std::uint32_t z = 0; z < o.fieldH; ++z) {
        auto* const row = reinterpret_cast<std::uint32_t*>(row0 + static_cast<std::size_t>(z) * pitch);
        std::copy_n(o.fieldTexels.data() + static_cast<std::size_t>(z) * o.fieldW, o.fieldW, row);
      }
      sheet->Unlock();
      o.fieldTexture = sheet;
      o.fieldTextureRevision = o.fieldRevision;
      return true;
    }
  } // namespace

  bool OceanWanted(
    const DeviceApi api
  )
  {
    return ren_WaterOcean != 0 && ren_WaterSim != 0 && (api == DeviceApi::Direct3D12 || api == DeviceApi::Vulkan);
  }

  bool ApplyOceanLive()
  {
    OceanState& o = GetOcean();
    if (!o.built) {
      return false; // the water effect is built with the right patch when it is first made
    }
    const bool wanted = OceanWanted(ActiveApi());
    if (wanted == o.builtWanted) {
      return false;
    }
    CD3DDevice* const device = D3D_GetDevice();
    ID3DDeviceResources* const resources = device != nullptr ? device->GetResources() : nullptr;
    if (resources == nullptr) {
      return false;
    }
    o.builtWanted = wanted; // first: a failed rebuild must not repeat every frame
    const bool rebuilt = static_cast<CD3DDeviceResources*>(resources)->ReloadEffectNamed("water2");
    scfa::Logf(
      "Water ocean: water2.fx rebuilt %s the ocean (%s)",
      wanted ? "with" : "without",
      rebuilt ? "ok" : "the effect could not be rebuilt"
    );
    return rebuilt;
  }

  bool OceanActive()
  {
    const OceanState& o = GetOcean();
    return ren_WaterOcean != 0 && o.patched && !o.failed;
  }

  void SetOceanPatched(
    const bool wanted,
    const bool patched
  )
  {
    OceanState& o = GetOcean();
    o.built = true;
    o.builtWanted = wanted;
    o.patched = patched;
  }

  void OceanNoteHull(
    const float x,
    const float z,
    const float radius
  )
  {
    OceanState& o = GetOcean();
    if (ren_WaterOcean == 0 || !o.patched || o.hulls.size() >= 3U * 256U) {
      return;
    }
    o.hulls.push_back(x);
    o.hulls.push_back(z);
    o.hulls.push_back(radius);
  }

  void BuildOceanField(
    const std::vector<float>& shore,
    const std::uint32_t samplesX,
    const std::uint32_t samplesZ,
    const std::function<bool(float, float, float&)>& levelAt,
    const std::function<float(float, float)>& groundAt
  )
  {
    OceanState& o = GetOcean();
    const std::size_t samples = static_cast<std::size_t>(samplesX) * samplesZ;
    if (samplesX < 3U || samplesZ < 3U || shore.size() < 2U * samples) {
      o.fieldTexels.clear();
      return;
    }
    const std::uint32_t w = (samplesX - 1U) >> 1U;
    const std::uint32_t h = (samplesZ - 1U) >> 1U;
    o.fieldTexels.assign(static_cast<std::size_t>(w) * h, 0U);
    for (std::uint32_t bz = 0; bz < h; ++bz) {
      for (std::uint32_t bx = 0; bx < w; ++bx) {
        const std::uint32_t sx = std::min(bx * 2U + 1U, samplesX - 1U);
        const std::uint32_t sz = std::min(bz * 2U + 1U, samplesZ - 1U);
        const float x = static_cast<float>(sx);
        const float z = static_cast<float>(sz);
        float level = 0.0f;
        if (!levelAt(x, z, level)) {
          continue;
        }
        const float depth = level - groundAt(x, z);
        const std::size_t at = static_cast<std::size_t>(sz) * samplesX + sx;
        const float dist = shore[at];
        const float fetch = shore[samples + at];
        // the fetch of the wind: a lake or a lee shore has no room for the open sea's waves (the wave simulation's
        // own calm, WaterSimulation.cpp ShoreOpen)
        const float calm = 0.08f + 0.92f * Smoothstep(25.0f, 160.0f, fetch);
        // shallow water: the waves shrink over the last units of depth and hand over to the surf at the beach
        const float shallow = Smoothstep(0.15f, 4.0f, depth) * Smoothstep(1.0f, 10.0f, dist);
        const float amplitude = std::clamp(calm * shallow, 0.0f, 1.0f);
        const float nearShore = 1.0f - Smoothstep(4.0f, 40.0f, dist);
        const auto byte = [](const float v) {
          return static_cast<std::uint32_t>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f));
        };
        // B8G8R8A8 in memory order b, g, r, a: red the amplitude, green the nearness of the shore, blue the depth
        // (a tenth of a unit to 25)
        o.fieldTexels[static_cast<std::size_t>(bz) * w + bx] = byte(std::clamp(depth / 25.0f, 0.0f, 1.0f)) |
          (byte(nearShore) << 8U) | (byte(amplitude) << 16U) | (255U << 24U);
      }
    }
    o.fieldW = w;
    o.fieldH = h;
    ++o.fieldRevision;
    scfa::Logf("Water ocean: open-water field of %ux%u blocks made", w, h);
  }

  void OceanOff()
  {
    OceanState& o = GetOcean();
    o.hulls.clear();
    if (o.vars.params.Exists()) {
      const float off[4] = {0.0f, 0.0f, 0.0f, 0.0f};
      o.vars.params.mEffectVariable->SetVector(off);
    }
  }

  void StepOcean(
    Device& device,
    const float time,
    const float seed,
    const float windAngle,
    const float cameraHeight,
    const float centreX,
    const float centreZ
  )
  {
    OceanState& o = GetOcean();
    if (ren_WaterOcean == 0 || !o.patched || !o.vars.params.Exists()) {
      OceanOff();
      return;
    }
    if (!EnsureResources(o, device) || !EnsureFieldTexture(o)) {
      OceanOff();
      return;
    }
    const RenderProfileScope profile("WaterOcean");
    const int height = std::max(ren_WaterOceanHeight, 0);
    const int length = std::clamp(ren_WaterOceanLength, 4, 180);
    if (
      o.spectrumSeed != seed || o.spectrumWind != windAngle || o.spectrumHeight != height || o.spectrumLength != length
    ) {
      const std::vector<float> spectrum =
        BuildSpectrum(seed, windAngle, 0.01f * static_cast<float>(height), static_cast<float>(length));
      device.UpdateGpuBuffer(*o.spectrum, 0U, kCascades * kN * kN, spectrum.data());
      o.spectrumSeed = seed;
      o.spectrumWind = windAngle;
      o.spectrumHeight = height;
      o.spectrumLength = length;
      scfa::Logf(
        "Water ocean: spectrum made (significant height %.2f, peak length %d, wind %.2f rad)",
        0.01f * static_cast<float>(height),
        length,
        windAngle
      );
    }
    // the foam fades with the game's time (a paused game keeps it)
    static float sLastTime = -1.0f;
    const float dt = sLastTime >= 0.0f ? std::clamp(time - sLastTime, 0.0f, 0.5f) : 0.0f;
    sLastTime = time;
    OceanConstants constants{};
    constants.a[0] = std::fmod(std::max(time, 0.0f), kPeriod);
    constants.a[1] = 0.01f * static_cast<float>(std::clamp(ren_WaterOceanChop, 0, 300));
    constants.a[2] = std::exp(-dt / 2.5f); // whitecaps fade in a few seconds
    constants.a[3] = 0.55f;                // the surface folds below this Jacobian: a breaking crest
    constants.b[0] = kGravity;
    constants.b[1] = 6.2831853f / kPeriod;
    constants.b[2] = 4.0f;
    constants.l[0] = kLength[0];
    constants.l[1] = kLength[1];
    constants.l[2] = kLength[2];
    {
      GpuDispatch rows;
      rows.program = o.rows.get();
      rows.bindings.constants = &constants;
      rows.bindings.constantBytes = sizeof(constants);
      rows.bindings.readBuffers[0] = o.spectrum.get();
      rows.bindings.writeBuffers[0] = o.transformed.get();
      rows.groupsX = kN;
      rows.groupsY = kCascades;
      device.DispatchGpuProgram(rows);
      GpuDispatch columns;
      columns.program = o.columns.get();
      columns.bindings.constants = &constants;
      columns.bindings.constantBytes = sizeof(constants);
      columns.bindings.readBuffers[0] = o.transformed.get();
      columns.bindings.writeBuffers[0] = o.result.get();
      columns.groupsX = kN;
      columns.groupsY = kCascades;
      device.DispatchGpuProgram(columns);
    }
    {
      const std::shared_ptr<DepthStencilTarget> noDepth;
      const OutputContext target(o.atlas, noDepth);
      device.ClearTarget(&target);
      D3DVIEWPORT9 viewport{};
      viewport.Width = kAtlasW;
      viewport.Height = kAtlasH;
      viewport.MaxZ = 1.0f;
      device.SetViewport(&viewport);
      GpuDrawCall call;
      call.program = o.copy.get();
      call.bindings.constants = &constants;
      call.bindings.constantBytes = sizeof(constants);
      call.bindings.readBuffers[0] = o.result.get();
      call.vertexCountPerInstance = 3U;
      call.instanceCount = 1U;
      device.DrawGpuProgram(call);
    }

    // the hulls nearest the middle of the view keep the water at the sea's level around them (the shader takes 16)
    float hullData[kMaxHulls * 4U] = {};
    {
      const std::size_t count = o.hulls.size() / 3U;
      std::vector<std::size_t> order(count);
      for (std::size_t i = 0; i < count; ++i) {
        order[i] = i;
      }
      const auto distance = [&](const std::size_t i) {
        const float dx = o.hulls[i * 3U] - centreX;
        const float dz = o.hulls[i * 3U + 1U] - centreZ;
        return dx * dx + dz * dz;
      };
      std::sort(order.begin(), order.end(), [&](const std::size_t a, const std::size_t b) {
        return distance(a) < distance(b);
      });
      const float calm = 0.01f * static_cast<float>(std::max(ren_WaterOceanHullCalm, 0));
      for (std::size_t i = 0; i < std::min(count, kMaxHulls) && calm > 0.0f; ++i) {
        const std::size_t h = order[i];
        const float radius = std::max(o.hulls[h * 3U + 2U] * 1.2f * calm, 0.5f);
        hullData[i * 4U + 0U] = o.hulls[h * 3U + 0U];
        hullData[i * 4U + 1U] = o.hulls[h * 3U + 1U];
        hullData[i * 4U + 2U] = 1.0f / (radius * radius);
        hullData[i * 4U + 3U] = 1.0f;
      }
      o.hulls.clear();
    }
    // the lift is held back in a view from high above (the play zoom), where the hulls are small
    const float liftCap = 1.0f - 0.4f * Smoothstep(80.0f, 300.0f, cameraHeight);
    const float params[4] = {
      1.0f,
      liftCap,
      0.01f * static_cast<float>(std::max(ren_WaterOceanNormal, 0)),
      0.01f * static_cast<float>(std::max(ren_WaterOceanFoam, 0))
    };
    const float sizes[4] = {1.0f / kLength[0], 1.0f / kLength[1], 1.0f / kLength[2], 0.0f};
    o.vars.params.mEffectVariable->SetVector(params);
    if (o.vars.sizes.Exists()) {
      o.vars.sizes.mEffectVariable->SetVector(sizes);
    }
    if (o.vars.hulls.Exists()) {
      o.vars.hulls.mEffectVariable->SetVectorArray(static_cast<std::uint32_t>(kMaxHulls), hullData);
    }
    if (o.vars.atlas.Exists()) {
      o.vars.atlas.mEffectVariable->SetRenderTarget(o.atlas);
    }
    if (o.vars.field.Exists()) {
      o.vars.field.GetTexture(o.fieldTexture);
    }
    if (!o.loggedOn) {
      o.loggedOn = true;
      scfa::Logf("Water ocean: on (%u hull slots)", static_cast<unsigned>(kMaxHulls));
    }
  }

  void ReleaseOcean()
  {
    OceanState& o = GetOcean();
    o.rows.reset();
    o.columns.reset();
    o.copy.reset();
    o.spectrum.reset();
    o.transformed.reset();
    o.result.reset();
    o.atlas.reset();
    o.fieldTexture.reset();
    o.fieldTextureRevision = ~0U;
    o.device = nullptr;
    o.failed = false;
    o.spectrumSeed = -1.0f;
  }

  // ------------------------------------------------------------------------------------------------ the effect patch
  namespace
  {
    constexpr const char* kOceanDeclarations = R"HLSL(
// ---- FAF ocean (WaterOcean.cpp, ren_WaterOcean): three FFT cascades of a wind-sea spectrum ----
texture waterOcean;        // the atlas: per cascade (258 x 258 with a wrapped border) displacement x, height, displacement z, fold; below it slope x, slope z, foam
sampler2D waterOceanSampler = sampler_state
{
    Texture   = (waterOcean);
    MipFilter = NONE;
    MinFilter = LINEAR;
    MagFilter = LINEAR;
    AddressU  = CLAMP;
    AddressV  = CLAMP;
};
texture waterOceanField;   // per 2 x 2 unit block: red how much of the open sea's waves, green the nearness of the shore, blue the depth
sampler2D waterOceanFieldSampler = sampler_state
{
    Texture   = (waterOceanField);
    MipFilter = NONE;
    MinFilter = LINEAR;
    MagFilter = LINEAR;
    AddressU  = CLAMP;
    AddressV  = CLAMP;
};
float4 waterOceanParams;   // x: 1 = on, y: how much of the height lifts the grid, z: how much the slopes bend the normal, w: whitecaps
float4 waterOceanSizes;    // 1 / the length each cascade repeats over
float4 waterOceanHulls[16]; // x, z, 1 / radius^2, 1 = a hull: the water stays at the sea's level there

float4 ScfaOceanTap(float cascade, float row, float2 xz, float invLength)
{
    float2 f = frac(xz * invLength) * 256.0;
    float2 uv = float2((cascade * 258.0 + 1.5 + f.x) / 774.0, (row * 258.0 + 1.5 + f.y) / 516.0);
    return tex2Dlod(waterOceanSampler, float4(uv, 0, 0));
}

float ScfaOceanAmplitude(float2 xz)
{
    return tex2Dlod(waterOceanFieldSampler, float4(xz / waterGridParams.zw, 0, 0)).r;
}

float ScfaOceanHullCalm(float2 xz)
{
    float calm = 1.0;
    [unroll] for (int i = 0; i < 16; ++i)
    {
        float4 h = waterOceanHulls[i];
        float2 d = xz - h.xy;
        float r2 = dot(d, d) * h.z;
        calm = min(calm, lerp(1.0, smoothstep(0.35, 1.0, r2), h.w));
    }
    return calm;
}

// where the ocean moves a vertex of the projected grid: the two longer cascades (the third is ripples for the normal)
float3 ScfaOceanOffset(float2 xz)
{
    float amp = ScfaOceanAmplitude(xz) * ScfaOceanHullCalm(xz);
    float4 d = ScfaOceanTap(0.0, 0.0, xz, waterOceanSizes.x) + ScfaOceanTap(1.0, 0.0, xz, waterOceanSizes.y);
    return float3(d.x, d.y * waterOceanParams.y, d.z) * amp;
}

// slope x, slope z, whitecaps, amplitude at a place of the undisplaced surface; footprint: the world size of a pixel
// (a cascade whose samples are much smaller than a pixel fades, it would only shimmer)
float4 ScfaOceanSurface(float2 xz, float footprint)
{
    float amp = ScfaOceanAmplitude(xz);
    float4 r = float4(0, 0, 0, amp);
    float3 fade = 1.0 - smoothstep(0.75, 3.0, footprint * waterOceanSizes.xyz * 256.0);
    float4 s0 = ScfaOceanTap(0.0, 1.0, xz, waterOceanSizes.x);
    float4 s1 = ScfaOceanTap(1.0, 1.0, xz, waterOceanSizes.y);
    float4 s2 = ScfaOceanTap(2.0, 1.0, xz, waterOceanSizes.z);
    r.xy = (s0.xy * fade.x + s1.xy * fade.y + s2.xy * fade.z) * amp;
    r.z = saturate(max(s0.z * fade.x, s1.z * fade.y)) * amp;
    return r;
}

)HLSL";

    /**
     * The normal and whitecaps of the ocean, in a water pixel shader that has `N` (y up) and the grid's uv of the
     * undisplaced surface (the vertex shader sets it before the ocean moves the vertex).
     */
    constexpr const char* kOceanPixelHlsl =
      "\n    float4 scfaOcean = float4(0.0, 0.0, 0.0, 0.0);"
      "\n    float2 scfaOceanXz = inV.mTexUV * waterGridParams.zw;"
      "\n    float scfaOceanFoot = length(fwidth(scfaOceanXz));"
      "\n    if (waterOceanParams.x > 0.5 && waterGridParams.x > 0.5)"
      "\n    {"
      "\n        scfaOcean = ScfaOceanSurface(scfaOceanXz, scfaOceanFoot);"
      "\n        N = normalize(N + float3(-scfaOcean.x, 0.0, -scfaOcean.y) * waterOceanParams.z);"
      "\n    }";

    std::size_t CountOf(
      const std::string& text,
      const std::string& needle
    )
    {
      std::size_t n = 0;
      for (std::size_t p = text.find(needle); p != std::string::npos; p = text.find(needle, p + needle.size())) {
        ++n;
      }
      return n;
    }
  } // namespace

  SimPatchResult PatchWaterOcean(
    std::string& source
  )
  {
    SimPatchResult result;
    const std::string grid = "\t\tinTexUV = inPos.xz / waterGridParams.zw;\n";
    const std::string normal = " * waterGridParams2.y * 0.9);";
    const std::string foam = "float scfaFoam = ScfaWaterFoam(ViewPosition.xz - inV.mViewVec.xz);";
    const std::string declarationsEnd = "float3 ScfaWaterGridPosition(float2 uv, float elevation)";
    if (
      CountOf(source, grid) != 1 || CountOf(source, normal) != 1 || CountOf(source, foam) != 1 ||
      CountOf(source, declarationsEnd) != 1 || source.find("ScfaOceanTap") != std::string::npos ||
      source.find(normal) > source.find(foam)
    ) {
      result.error = "the anchors of the wave simulation's patch were not found exactly once in the expected order";
      return result;
    }
    std::string text = source;
    // the foam first (it comes last in the text, so the earlier places do not move)
    text.insert(text.find(foam) + foam.size(), "\n    scfaFoam = max(scfaFoam, scfaOcean.z * waterOceanParams.w);");
    text.insert(text.find(normal) + normal.size(), kOceanPixelHlsl);
    // the grid: its uv stays the undisplaced place (the pixel shader reads the ocean there), then the ocean moves it
    text.insert(
      text.find(grid) + grid.size(),
      "\t\tif (waterOceanParams.x > 0.5)\n"
      "\t\t{\n"
      "\t\t\tinPos.xyz += ScfaOceanOffset(inPos.xz);\n"
      "\t\t}\n"
    );
    text.insert(text.find(declarationsEnd), kOceanDeclarations);
    source = std::move(text);
    result.patched = true;
    return result;
  }

  SimPatchResult PatchWaterDetailOcean(
    std::string& source
  )
  {
    SimPatchResult result;
    const std::string bend = "\n    N = normalize(N + float3(scfaBend.x, 0.0, scfaBend.y));";
    const std::string foam = "float scfaFoam = ScfaWaterFoam(worldPos.xz);";
    if (
      CountOf(source, bend) != 1 || CountOf(source, foam) != 1 || source.find(bend) > source.find(foam) ||
      source.find("scfaOceanXz") != std::string::npos
    ) {
      result.error = "the anchors of the wave simulation's patch of WaterHdPS were not found exactly once in order";
      return result;
    }
    std::string text = source;
    text.insert(text.find(foam) + foam.size(), "\n    scfaFoam = max(scfaFoam, scfaOcean.z * waterOceanParams.w);");
    text.insert(text.find(bend) + bend.size(), kOceanPixelHlsl);
    source = std::move(text);
    result.patched = true;
    return result;
  }
} // namespace moho::water

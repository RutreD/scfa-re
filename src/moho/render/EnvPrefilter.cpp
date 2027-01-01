// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/render/EnvPrefilter.h"
#include "platform/EnvNames.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>

#include "scfa/core/utils/Logging.h"
#include "scfa/gal/backends/common/ImageCodec.h"
#include "legacy/containers/String.h"
#include "moho/console/CConCommand.h"
#include "moho/misc/FileWaitHandleSet.h"

namespace moho
{
  int ren_EnvPrefilter = 0;

  namespace
  {
    TConVar<int> gTConVar_ren_EnvPrefilter(
      "ren_EnvPrefilter",
      "Pre-filter the map's environment cubes at map load: each mip level blurred for the GGX roughness FAF's mesh.fx "
      "reads it for, and the diffuse level holding the sky's irradiance, so rough metal no longer mirrors a sharp sky. "
      "1 on, 0 (the default) the cubes as shipped. Takes effect at the next map load.",
      &ren_EnvPrefilter
    );

    constexpr float kPi = 3.14159265f;

    struct Vec3
    {
      float x;
      float y;
      float z;
    };

    Vec3 Normalize(
      const Vec3 v
    )
    {
      const float length = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
      return length > 1.0e-12f ? Vec3{v.x / length, v.y / length, v.z / length} : Vec3{0.0f, 0.0f, 1.0f};
    }

    /**
     * Direction through texel centre (u, v in -1..1) of D3D cube face 0..5 (+X, -X, +Y, -Y, +Z, -Z).
     */
    Vec3 FaceDirection(
      const int face,
      const float u,
      const float v
    )
    {
      switch (face) {
      case 0:
        return Normalize({1.0f, -v, -u});
      case 1:
        return Normalize({-1.0f, -v, u});
      case 2:
        return Normalize({u, 1.0f, v});
      case 3:
        return Normalize({u, -1.0f, -v});
      case 4:
        return Normalize({u, -v, 1.0f});
      default:
        return Normalize({-u, -v, -1.0f});
      }
    }

    /**
     * The face and texel coordinates (0..1) a direction falls on.
     */
    void DirectionToFace(
      const Vec3 d,
      int& face,
      float& s,
      float& t
    )
    {
      const float ax = std::fabs(d.x);
      const float ay = std::fabs(d.y);
      const float az = std::fabs(d.z);
      float u = 0.0f;
      float v = 0.0f;
      float m = 1.0f;
      if (ax >= ay && ax >= az) {
        m = ax;
        face = d.x > 0.0f ? 0 : 1;
        u = d.x > 0.0f ? -d.z : d.z;
        v = -d.y;
      } else if (ay >= az) {
        m = ay;
        face = d.y > 0.0f ? 2 : 3;
        u = d.x;
        v = d.y > 0.0f ? d.z : -d.z;
      } else {
        m = az;
        face = d.z > 0.0f ? 4 : 5;
        u = d.z > 0.0f ? d.x : -d.x;
        v = -d.y;
      }
      s = (u / m) * 0.5f + 0.5f;
      t = (v / m) * 0.5f + 0.5f;
    }

    /**
     * One level of the linear-light pyramid: six faces of size x size RGB.
     */
    struct Level
    {
      int size = 0;
      std::array<std::vector<float>, 6> faces;
    };

    void Fetch(
      const Level& level,
      const Vec3 d,
      float out[3]
    )
    {
      int face = 0;
      float s = 0.0f;
      float t = 0.0f;
      DirectionToFace(d, face, s, t);
      // Bilinear within the face (clamped at its edges).
      const float fx = std::clamp(s * static_cast<float>(level.size) - 0.5f, 0.0f, static_cast<float>(level.size - 1));
      const float fy = std::clamp(t * static_cast<float>(level.size) - 0.5f, 0.0f, static_cast<float>(level.size - 1));
      const int x0 = static_cast<int>(fx);
      const int y0 = static_cast<int>(fy);
      const int x1 = std::min(x0 + 1, level.size - 1);
      const int y1 = std::min(y0 + 1, level.size - 1);
      const float ax = fx - static_cast<float>(x0);
      const float ay = fy - static_cast<float>(y0);
      const std::vector<float>& f = level.faces[static_cast<std::size_t>(face)];
      for (int c = 0; c < 3; ++c) {
        const auto at = [&](const int x, const int y) {
          return f
            [(static_cast<std::size_t>(y) * static_cast<std::size_t>(level.size) + static_cast<std::size_t>(x)) * 3U +
             static_cast<std::size_t>(c)];
        };
        out[c] = (at(x0, y0) * (1.0f - ax) + at(x1, y0) * ax) * (1.0f - ay) +
          (at(x0, y1) * (1.0f - ax) + at(x1, y1) * ax) * ay;
      }
    }

    float RadicalInverse(
      std::uint32_t bits
    )
    {
      bits = (bits << 16U) | (bits >> 16U);
      bits = ((bits & 0x55555555U) << 1U) | ((bits & 0xAAAAAAAAU) >> 1U);
      bits = ((bits & 0x33333333U) << 2U) | ((bits & 0xCCCCCCCCU) >> 2U);
      bits = ((bits & 0x0F0F0F0FU) << 4U) | ((bits & 0xF0F0F0F0U) >> 4U);
      bits = ((bits & 0x00FF00FFU) << 8U) | ((bits & 0xFF00FF00U) >> 8U);
      return static_cast<float>(bits) * 2.3283064365386963e-10f;
    }

    /**
     * A tangent frame round n.
     */
    void Frame(
      const Vec3 n,
      Vec3& tx,
      Vec3& ty
    )
    {
      const Vec3 up = std::fabs(n.z) < 0.999f ? Vec3{0.0f, 0.0f, 1.0f} : Vec3{1.0f, 0.0f, 0.0f};
      tx = Normalize({up.y * n.z - up.z * n.y, up.z * n.x - up.x * n.z, up.x * n.y - up.y * n.x});
      ty = {n.y * tx.z - n.z * tx.y, n.z * tx.x - n.x * tx.z, n.x * tx.y - n.y * tx.x};
    }

    constexpr std::uint32_t kSamples = 96U;

    /**
     * GGX pre-filter for direction n (= view = reflection, the split-sum assumption): importance-sampled half vectors,
     * weighted by N.L, each read from the pyramid level whose texel covers the sample's solid angle.
     */
    void PrefilterGgx(
      const std::vector<Level>& pyramid,
      const Vec3 n,
      const float roughness,
      float out[3]
    )
    {
      Vec3 tx{};
      Vec3 ty{};
      Frame(n, tx, ty);
      const float a = roughness * roughness;
      const float a2 = a * a;
      const float topTexel = 4.0f * kPi / (6.0f * static_cast<float>(pyramid[0].size * pyramid[0].size));
      float sum[3] = {0.0f, 0.0f, 0.0f};
      float weight = 0.0f;
      for (std::uint32_t i = 0; i < kSamples; ++i) {
        const float e1 = (static_cast<float>(i) + 0.5f) / static_cast<float>(kSamples);
        const float e2 = RadicalInverse(i);
        const float phi = 2.0f * kPi * e2;
        const float cosTheta = std::sqrt((1.0f - e1) / (1.0f + (a2 - 1.0f) * e1));
        const float sinTheta = std::sqrt(std::max(0.0f, 1.0f - cosTheta * cosTheta));
        const Vec3 h = Normalize({
          tx.x * sinTheta * std::cos(phi) + ty.x * sinTheta * std::sin(phi) + n.x * cosTheta,
          tx.y * sinTheta * std::cos(phi) + ty.y * sinTheta * std::sin(phi) + n.y * cosTheta,
          tx.z * sinTheta * std::cos(phi) + ty.z * sinTheta * std::sin(phi) + n.z * cosTheta,
        });
        const float vh = n.x * h.x + n.y * h.y + n.z * h.z;
        const Vec3 l{2.0f * vh * h.x - n.x, 2.0f * vh * h.y - n.y, 2.0f * vh * h.z - n.z};
        const float nl = n.x * l.x + n.y * l.y + n.z * l.z;
        if (nl <= 0.0f) {
          continue;
        }
        // pdf of l = D * nh / (4 vh); here n = v so nh = vh, pdf = D / 4.
        const float d = a2 / (kPi * std::pow(cosTheta * cosTheta * (a2 - 1.0f) + 1.0f, 2.0f));
        const float sampleAngle = 1.0f / (static_cast<float>(kSamples) * std::max(d * 0.25f, 1.0e-6f));
        const float mip =
          std::clamp(0.5f * std::log2(sampleAngle / topTexel) + 1.0f, 0.0f, static_cast<float>(pyramid.size() - 1));
        const auto level = static_cast<std::size_t>(std::lround(mip));
        float c[3];
        Fetch(pyramid[level], l, c);
        for (int k = 0; k < 3; ++k) {
          sum[k] += c[k] * nl;
        }
        weight += nl;
      }
      for (int k = 0; k < 3; ++k) {
        out[k] = weight > 0.0f ? sum[k] / weight : 0.0f;
      }
    }

    /**
     * Cosine-weighted irradiance round n, read from a small level of the pyramid.
     */
    void Irradiance(
      const Level& level,
      const Vec3 n,
      float out[3]
    )
    {
      Vec3 tx{};
      Vec3 ty{};
      Frame(n, tx, ty);
      float sum[3] = {0.0f, 0.0f, 0.0f};
      constexpr std::uint32_t kIrradianceSamples = 128U;
      for (std::uint32_t i = 0; i < kIrradianceSamples; ++i) {
        const float e1 = (static_cast<float>(i) + 0.5f) / static_cast<float>(kIrradianceSamples);
        const float e2 = RadicalInverse(i);
        const float r = std::sqrt(e1);
        const float phi = 2.0f * kPi * e2;
        const float z = std::sqrt(std::max(0.0f, 1.0f - e1));
        const Vec3 l = Normalize({
          tx.x * r * std::cos(phi) + ty.x * r * std::sin(phi) + n.x * z,
          tx.y * r * std::cos(phi) + ty.y * r * std::sin(phi) + n.y * z,
          tx.z * r * std::cos(phi) + ty.z * r * std::sin(phi) + n.z * z,
        });
        float c[3];
        Fetch(level, l, c);
        for (int k = 0; k < 3; ++k) {
          sum[k] += c[k];
        }
      }
      for (int k = 0; k < 3; ++k) {
        out[k] = sum[k] / static_cast<float>(kIrradianceSamples);
      }
    }
  } // namespace

  bool ENV_PrefilterCube(
    const char* const path,
    std::vector<std::uint8_t>& out
  )
  {
    out.clear();
    const auto started = std::chrono::steady_clock::now();
    FILE_EnsureWaitHandleSet();
    fa::string resolved{};
    (void)FILE_GetWaitHandleSet()->mHandle->FindFile(&resolved, path, nullptr);
    if (resolved.empty()) {
      return false;
    }
    const scfa::MemBuffer<const char> file = DISK_MemoryMapFile(resolved.c_str());
    if (file.mBegin == nullptr || file.mEnd <= file.mBegin) {
      return false;
    }
    scfa::gal::imaging::ImageCodec* const codec = scfa::gal::imaging::ImageCodec::Instance();
    if (codec == nullptr) {
      return false;
    }
    scfa::gal::imaging::DecodeOptions options{};
    options.format = DXGI_FORMAT_R8G8B8A8_UNORM;
    scfa::gal::imaging::Image image;
    if (
      FAILED(codec->Decode(file.mBegin, static_cast<std::size_t>(file.mEnd - file.mBegin), options, image)) ||
      !image.cube || image.arraySize != 6U || image.width != image.height || image.width < 8U ||
      image.format != DXGI_FORMAT_R8G8B8A8_UNORM
    ) {
      return false;
    }

    // The top level in linear light, and its box pyramid down to 1x1.
    const int size = static_cast<int>(image.width);
    std::vector<Level> pyramid(1);
    pyramid[0].size = size;
    for (int face = 0; face < 6; ++face) {
      const scfa::gal::imaging::Image::Subresource& top =
        image.subresources[static_cast<std::size_t>(face) * image.mipLevels];
      std::vector<float>& f = pyramid[0].faces[static_cast<std::size_t>(face)];
      f.resize(static_cast<std::size_t>(size) * static_cast<std::size_t>(size) * 3U);
      for (int y = 0; y < size; ++y) {
        const std::uint8_t* const row = image.bytes.data() + top.offset + static_cast<std::size_t>(y) * top.rowPitch;
        for (int x = 0; x < size; ++x) {
          for (int c = 0; c < 3; ++c) {
            f[(static_cast<std::size_t>(y) * static_cast<std::size_t>(size) + static_cast<std::size_t>(x)) * 3U +
              static_cast<std::size_t>(c)] = std::pow(static_cast<float>(row[x * 4 + c]) / 255.0f, 2.2f);
          }
        }
      }
    }
    while (pyramid.back().size > 1) {
      const Level& from = pyramid.back();
      Level next;
      next.size = from.size / 2;
      for (int face = 0; face < 6; ++face) {
        const std::vector<float>& f = from.faces[static_cast<std::size_t>(face)];
        std::vector<float>& g = next.faces[static_cast<std::size_t>(face)];
        g.resize(static_cast<std::size_t>(next.size) * static_cast<std::size_t>(next.size) * 3U);
        for (int y = 0; y < next.size; ++y) {
          for (int x = 0; x < next.size; ++x) {
            for (int c = 0; c < 3; ++c) {
              const auto at = [&](const int xx, const int yy) {
                return f
                  [(static_cast<std::size_t>(yy) * static_cast<std::size_t>(from.size) + static_cast<std::size_t>(xx)) *
                     3U +
                   static_cast<std::size_t>(c)];
              };
              g[(static_cast<std::size_t>(y) * static_cast<std::size_t>(next.size) + static_cast<std::size_t>(x)) * 3U +
                static_cast<std::size_t>(c)] =
                0.25f * (at(2 * x, 2 * y) + at(2 * x + 1, 2 * y) + at(2 * x, 2 * y + 1) + at(2 * x + 1, 2 * y + 1));
            }
          }
        }
      }
      pyramid.push_back(std::move(next));
    }

    // The output: the full chain. Mip m stands for roughness (m - log2(size / 256)) / 10; the diffuse mip is the
    // one mesh.fx reads at lod 5 on that scale.
    const auto levels = static_cast<std::uint32_t>(pyramid.size());
    const float offset = std::log2(static_cast<float>(size) / 256.0f);
    const int irradianceMip = std::clamp(static_cast<int>(std::lround(5.0f + offset)), 1, static_cast<int>(levels) - 1);
    scfa::gal::imaging::Image result;
    result.Allocate(DXGI_FORMAT_R8G8B8A8_UNORM, image.width, image.height, levels, 6U);
    result.cube = true;
    const Level& irradianceSource = pyramid[std::min<std::size_t>(pyramid.size() - 1U, 4U)];

    const auto buildFace = [&](const int face) {
      for (std::uint32_t mip = 0; mip < levels; ++mip) {
        const int s = pyramid[mip].size;
        const scfa::gal::imaging::Image::Subresource& sub =
          result.subresources[static_cast<std::size_t>(face) * levels + mip];
        const float roughness = std::clamp((static_cast<float>(mip) - offset) / 10.0f, 0.0f, 1.0f);
        for (int y = 0; y < s; ++y) {
          std::uint8_t* const row = result.bytes.data() + sub.offset + static_cast<std::size_t>(y) * sub.rowPitch;
          for (int x = 0; x < s; ++x) {
            float c[3];
            if (mip == 0U) {
              const std::vector<float>& f = pyramid[0].faces[static_cast<std::size_t>(face)];
              for (int k = 0; k < 3; ++k) {
                c[k] =
                  f[(static_cast<std::size_t>(y) * static_cast<std::size_t>(s) + static_cast<std::size_t>(x)) * 3U +
                    static_cast<std::size_t>(k)];
              }
            } else {
              const Vec3 n = FaceDirection(
                face,
                2.0f * (static_cast<float>(x) + 0.5f) / static_cast<float>(s) - 1.0f,
                2.0f * (static_cast<float>(y) + 0.5f) / static_cast<float>(s) - 1.0f
              );
              if (static_cast<int>(mip) == irradianceMip) {
                Irradiance(irradianceSource, n, c);
              } else if (roughness <= 0.02f) {
                Fetch(pyramid[mip], n, c);
              } else {
                PrefilterGgx(pyramid, n, roughness, c);
              }
            }
            for (int k = 0; k < 3; ++k) {
              row[x * 4 + k] = static_cast<std::uint8_t>(
                std::lround(std::clamp(std::pow(std::max(c[k], 0.0f), 1.0f / 2.2f), 0.0f, 1.0f) * 255.0f)
              );
            }
            row[x * 4 + 3] = 255U;
          }
        }
      }
    };
    std::array<std::thread, 6> workers;
    for (int face = 0; face < 6; ++face) {
      workers[static_cast<std::size_t>(face)] = std::thread(buildFace, face);
    }
    for (std::thread& worker : workers) {
      worker.join();
    }

    if (FAILED(scfa::gal::imaging::ImageCodec::WriteDds(result, out)) || out.empty()) {
      out.clear();
      return false;
    }
    // SCFA_ENVPREFILTER_DUMP=<folder>: the result is also written there as <file name>, to check the levels.
    char dumpFolder[512] = {};
    std::size_t dumpLength = 0U;
    if (
      ::getenv_s(&dumpLength, dumpFolder, sizeof(dumpFolder), SCFA_ENV("ENVPREFILTER_DUMP")) == 0 && dumpLength > 1U
    ) {
      const char* const slash = std::strrchr(path, '/');
      const std::string dumpPath = std::string(dumpFolder) + "/" + (slash != nullptr ? slash + 1 : path);
      if (std::FILE* const dump = std::fopen(dumpPath.c_str(), "wb"); dump != nullptr) {
        (void)std::fwrite(out.data(), 1U, out.size(), dump);
        (void)std::fclose(dump);
      }
    }
    scfa::Logf(
      "EnvPrefilter: %s %dx%d, %u levels (diffuse at %d), pre-filtered in %.0f ms (ren_EnvPrefilter)",
      path,
      size,
      size,
      levels,
      irradianceMip,
      std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count()
    );
    return true;
  }
} // namespace moho

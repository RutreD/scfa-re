// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (dedicated-server plan WPL.4, WPR.11):
// CWldTerrainRes, the terrain resource the client loads, draws and edits (sky, lighting,
// strata, water, normal maps, decals), and the map preview's save, moved unchanged out
// of moho/sim/CWldMap.cpp. The simulation keeps CWldMap, its props and preview, and
// IWldTerrainRes; without a client it loads maps into
// moho/sim/WldTerrainResHeadless.cpp's resource.
#include "moho/terrain/CWldTerrainRes.h"
#include "moho/terrain/HeightDiff.h"
#include "platform/EnvNames.h"
#include "legacy/math/X87Math.h"
#include <cstdio>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <mutex>
#include <new>
#include <stdexcept>
#include <string>
#include <system_error>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#include "scfa/core/containers/BitArray2D.h"
#include "scfa/core/containers/String.h"
#include "scfa/core/memory/MemoryRefusal.h"
#include "scfa/core/streams/BinaryReader.h"
#include "scfa/core/streams/BinaryWriter.h"
#include "scfa/core/streams/Stream.h"
#include "scfa/gal/Device.hpp"
#include "scfa/gal/Error.hpp"
#include "scfa/gal/DeviceContext.hpp"
#include "lua/LuaObject.h"
#include "scfa/core/utils/Logging.h"
#include "legacy/containers/Map.h"
#include "legacy/containers/Vector.h"
#include "moho/misc/FileWaitHandleSet.h"
#include "moho/misc/ID3DDeviceResources.h"
#include "moho/misc/StartupHelpers.h"
#include "moho/math/Vector4f.h"
#include "moho/math/MathReflection.h"
#include "moho/math/QuaternionMath.h"
#include "moho/app/UserWorkerPool.h"
#include "moho/console/CConCommand.h"
#include "moho/console/CVarAccess.h"
#include "moho/render/Cartographic.h"
#include "moho/render/EnvPrefilter.h"
#include "moho/render/environment/Environment.h"
#include "moho/render/RCamManager.h"
#include "moho/render/camera/CameraImpl.h"
#include "moho/render/SkyDome.h"
#include "moho/render/lighting/MapGroundColour.h"
#include "moho/render/d3d/CD3DDevice.h"
#include "moho/render/d3d/CD3DEffectTechnique.h"
#include "moho/render/d3d/RD3DTextureResource.h"
#include "moho/render/textures/CD3DDynamicTextureSheet.h"
#include "moho/render/textures/DXTCodec.h"
#include "moho/sim/CBackgroundTaskControl.h"
#include "moho/sim/CWldSession.h"
#include "moho/sim/MapFileLimits.h"
#include "moho/sim/SimWorkerPool.h"
#include "moho/sim/STIMap.h"
#include "moho/sim/UserArmy.h"
#include "moho/terrain/StratumMaskSize.h"
#include "moho/sim/WldSessionInfo.h"
#include "moho/terrain/StratumMaterial.h"
#include "moho/terrain/splat/CWldSplat.h"
#include "moho/terrain/water/CWaterShaderProperties.h"
#include "moho/terrain/water/WaterBodySurfaces.h"
#include "moho/terrain/water/WaveSystem.h"
#include "platform/SimulationThread.h"

/**
 * Added in our engine implementation: helpers shared with the file these
 * functions came from.
 */
namespace
{
  [[maybe_unused]] constexpr std::uint32_t kWorldMapFileMagic = 0x1A70614DU; // 'Map' + 0x1A
  [[maybe_unused]] constexpr std::uint32_t kWorldMapFileVersion = 2U;
  /**
   * The two header lanes are staged adjacently on the stack and flushed by a
   * single 8-byte `BinaryWriter::Write`, so they are modelled as one record
   * rather than two separate scalar writes.
   */
  struct SWorldMapFileHeader
  {
    std::uint32_t mMagic;
    std::uint32_t mVersion;
  };

  [[nodiscard]] std::int32_t ClampWaterMapSampleCoordinate(
    const std::int32_t coordinate,
    const std::int32_t upperInclusive
  ) noexcept
  {
    if (coordinate < 0) {
      return 0;
    }
    if (coordinate > upperInclusive) {
      return upperInclusive;
    }
    return coordinate;
  }

  void CloneTerrainDynamicTextureForEdit(
    std::shared_ptr<moho::CD3DDynamicTextureSheet>& slot,
    const bool archiveMode
  )
  {
    moho::CD3DDevice* const device = moho::D3D_GetDevice();
    if (device == nullptr) {
      return;
    }

    std::shared_ptr<moho::CD3DDynamicTextureSheet> replacement;
    (void)device->CreateDynamicTextureSheetFromSource(replacement, slot, 2, archiveMode);
    slot = replacement;
  }
  [[nodiscard]] bool IntelRectVisibleOrGridMissing(
    const moho::CIntelGrid* const grid,
    const scfa::Rect2i& rect
  )
  {
    return grid == nullptr || grid->IsVisible(rect, false);
  }
  [[nodiscard]] float SampleTerrainHeightWordScaled(
    const moho::CHeightField& field,
    const std::int32_t x,
    const std::int32_t z
  ) noexcept
  {
    constexpr float kHeightWordScale = 0.0078125f;
    const std::int32_t sampleX = ClampWaterMapSampleCoordinate(x, field.width - 1);
    const std::int32_t sampleZ = ClampWaterMapSampleCoordinate(z, field.height - 1);
    const std::size_t index =
      static_cast<std::size_t>(sampleX) + static_cast<std::size_t>(sampleZ) * static_cast<std::size_t>(field.width);
    return static_cast<float>(field.data[index]) * kHeightWordScale;
  }
  /**
   * Re-encodes one retained texture sheet through `CD3DDevice::CreateDynamicTextureSheetFromSource` in archive mode and
   * streams the resulting sheet with `ID3DTextureSheet::SaveToArchive`.
   */
  void SaveTerrainSheetToArchive(
    scfa::BinaryWriter& writer,
    const std::shared_ptr<moho::ID3DTextureSheet>& sourceSheet,
    const int formatToken
  )
  {
    moho::CD3DDevice* const device = moho::D3D_GetDevice();

    std::shared_ptr<moho::CD3DDynamicTextureSheet> archiveSheet;
    (void)device->CreateDynamicTextureSheetFromSource(archiveSheet, sourceSheet, formatToken, true);

    (void)archiveSheet->SaveToArchive(writer.stream(), true);
  }
  [[nodiscard]] std::shared_ptr<moho::CD3DDynamicTextureSheet> ShareAsDynamicSheet(
    const std::shared_ptr<moho::ID3DTextureSheet>& mask
  ) noexcept
  {
    return std::static_pointer_cast<moho::CD3DDynamicTextureSheet>(mask);
  }

  void AdoptDynamicSheetAsStratumMask(
    std::shared_ptr<moho::ID3DTextureSheet>& mask,
    const std::shared_ptr<moho::CD3DDynamicTextureSheet>& sheet
  ) noexcept
  {
    mask = sheet;
  }
  [[nodiscard]] std::int32_t AlignDownTo4(
    const std::int32_t value
  ) noexcept
  {
    return value & ~3;
  }
  [[nodiscard]] std::int32_t AlignUpTo4(
    const std::int32_t value
  ) noexcept
  {
    return (value + 3) & ~3;
  }
  /**
   * The loaded mask's size, 0 x 0 without one.
   */
  void SavedMaskExtent(
    moho::ID3DTextureSheet* const loaded,
    std::int32_t& width,
    std::int32_t& height
  )
  {
    width = 0;
    height = 0;
    if (loaded != nullptr) {
      moho::math::Vector3f dimensions{};
      (void)loaded->GetDimensions(&dimensions);
      width = static_cast<std::int32_t>(dimensions.x);
      height = static_cast<std::int32_t>(dimensions.y);
    }
  }

  /**
   * Debug only (SCFA_STRATUM_MASK_TEST): writes a fine pattern into a stratum mask sheet, standing in for a mapper's
   * high-resolution mask.
   */
  void FillStratumMaskTestPattern(
    moho::CD3DDynamicTextureSheet* const sheet,
    const int variant
  )
  {
    if (sheet == nullptr) {
      return;
    }
    std::int32_t width = 0;
    std::int32_t height = 0;
    SavedMaskExtent(sheet, width, height);
    std::uint32_t pitchBytes = 0;
    void* mappedBits = nullptr;
    if (!sheet->Lock(&pitchBytes, &mappedBits) || mappedBits == nullptr) {
      scfa::Logf("Terrain: the stratum mask test pattern cannot be written (the sheet is not lockable)");
      return;
    }
    for (std::int32_t y = 0; y < height; ++y) {
      auto* const row = reinterpret_cast<std::uint32_t*>(
        static_cast<std::uint8_t*>(mappedBits) + static_cast<std::size_t>(y) * pitchBytes
      );
      for (std::int32_t x = 0; x < width; ++x) {
        const int tile = ((x >> 6) + (y >> 6) + variant) & 3;
        std::uint32_t r = 0;
        std::uint32_t g = 0;
        std::uint32_t b = 0;
        switch (tile) {
        case 0:
          b = (x & 1) != 0 ? 255u : 0u;
          break;
        case 1:
          g = (y & 1) != 0 ? 255u : 0u;
          break;
        case 2:
          r = (((x >> 2) ^ (y >> 2)) & 1) != 0 ? 255u : 0u;
          break;
        default:
          b = ((x + y) & 1) != 0 ? 255u : 0u;
          break;
        }
        row[x] = (r << 16) | (g << 8) | b;
      }
    }
    (void)sheet->Unlock();
    scfa::Logf("Terrain: stratum mask test pattern written into a %dx%d mask", width, height);
  }
  /**
   * Builds one terrain tier AABB directly from heightfield min/max words and
   * per-tier world-space step sizes.
   */
  [[nodiscard]] moho::math::AxisAlignedBox3f BuildTerrainTierBoundsFromHeightfield(
    const moho::CHeightField& field,
    const std::int32_t tier,
    const std::int32_t tierX,
    const std::int32_t tierZ
  ) noexcept
  {
    const moho::SMinMax<std::uint16_t> minMax = field.GetTierBoundsUWord(tier, tierX, tierZ);
    const float minY = static_cast<float>(minMax.min) * 0.0078125f;
    const float maxY = static_cast<float>(minMax.max) * 0.0078125f;

    const std::uint32_t safeTier = tier > 0 ? static_cast<std::uint32_t>(tier) : 0u;
    const std::uint32_t tierStep = 1u << safeTier;

    const std::uint32_t widthClamp = field.width > 0 ? static_cast<std::uint32_t>(field.width - 1) : 0u;
    const std::uint32_t heightClamp = field.height > 0 ? static_cast<std::uint32_t>(field.height - 1) : 0u;

    const std::uint32_t stepXWord = tierStep < widthClamp ? tierStep : widthClamp;
    const std::uint32_t stepZWord = tierStep < heightClamp ? tierStep : heightClamp;

    const float stepX = static_cast<float>(stepXWord);
    const double stepZ = static_cast<double>(stepZWord);

    moho::math::AxisAlignedBox3f out{};
    out.Min.x = static_cast<float>(tierX) * stepX;
    out.Max.x = static_cast<float>(tierX + 1) * stepX;
    out.Min.z = static_cast<float>(static_cast<double>(tierZ) * stepZ);
    out.Max.z = static_cast<float>(stepZ * static_cast<double>(tierZ + 1));
    out.Min.y = minY;
    out.Max.y = maxY;
    return out;
  }
  [[nodiscard]] std::int32_t CeilHalfCoordinate(
    const std::int32_t coordinate
  ) noexcept
  {
    return static_cast<std::int32_t>(std::ceil(static_cast<float>(coordinate) * 0.5f));
  }
  /**
   * `CloneTerrainDynamicTextureForEdit` for a stratum-mask lane.
   */
  void CloneStratumMaskForEdit(
    std::shared_ptr<moho::ID3DTextureSheet>& mask,
    const bool archiveMode
  )
  {
    std::shared_ptr<moho::CD3DDynamicTextureSheet> sheet = ShareAsDynamicSheet(mask);
    CloneTerrainDynamicTextureForEdit(sheet, archiveMode);
    AdoptDynamicSheetAsStratumMask(mask, sheet);
  }
  [[nodiscard]] std::uint8_t EncodeNormalLaneByte(
    const float lane
  ) noexcept
  {
    int encoded = static_cast<int>((lane + 1.0f) * 128.0f);
    if (encoded < 0) {
      encoded = 0;
    } else if (encoded > 255) {
      encoded = 255;
    }
    return static_cast<std::uint8_t>(encoded);
  }
  void EnsureTerrainEditWordCount(
    moho::TerrainEditWordBuffer& editWordBuffer,
    const std::size_t desiredWordCount,
    const std::uint32_t fillWord
  )
  {
    auto throwTooLong = []() {
      throw std::length_error("vector<bool> overlong");
    };

    auto allocateWords = [](const unsigned int wordCount) -> void* {
      return ::operator new(static_cast<std::size_t>(wordCount) * sizeof(std::uint32_t));
    };

    auto growWords = [&throwTooLong, &allocateWords](
                       fa::detail::vector_bool_storage* const storage,
                       std::uint32_t* const insertAt,
                       const std::size_t count,
                       const std::uint32_t value
                     ) {
      (void)fa::detail::InsertFillWords(storage, insertAt, count, value, throwTooLong, allocateWords);
    };

    auto eraseWords =
      [](fa::detail::vector_bool_storage* const storage, std::uint32_t* const first, std::uint32_t* const last) {
      if (first == last) {
        return;
      }

      if (last != storage->end) {
        const std::size_t tailWordCount = static_cast<std::size_t>(storage->end - last);
        std::memmove(first, last, tailWordCount * sizeof(std::uint32_t));
      }

      storage->end -= static_cast<std::ptrdiff_t>(last - first);
    };

    (void)fa::detail::ResizeWordStorage(&editWordBuffer, desiredWordCount, fillWord, growWords, eraseWords);
  }
  [[nodiscard]] std::int32_t FloorHalfCoordinate(
    const std::int32_t coordinate
  ) noexcept
  {
    return static_cast<std::int32_t>(std::floor(static_cast<float>(coordinate) * 0.5f));
  }
  /**
   * Elevation lane written for all three water planes when the map has no
   * water.
   */
  constexpr float kNoWaterElevationSentinel = -10000.0f;
  constexpr float kTerrainHeightSampleScale = 0.0078125f; // 1/128
  constexpr int kTerrainMaskSheetFormat = 2;
  /**
   * `CD3DDevice::CreateDynamicTextureSheetFromSource` format tokens used by the
   * terrain save path: 12 for the raw normal-map/water-map planes, 2 for the
   * two stratum masks.
   */
  constexpr int kTerrainRawSheetFormat = 12;
  /**
   * Header of the terrain payload that `CWldTerrainRes::Save` appends after the
   * preview chunk.
   */
  constexpr std::int32_t kTerrainSaveVersion = 60;
  // ---- Added in our engine implementation: the water map at a finer resolution, for rendering only ----
  // The water map has a texel for every 2 x 2 cells, and its shore flag is "a corner of the four is land": a lake's
  // edge is a staircase of 2-unit steps, a texel out from the real shore. With `ren_WaterHiRes` texels a cell (0, the
  // default, keeps the map's own; the map editor turns it on) the renderers get a second water map whose every texel
  // reads the ground's bilinear height there: the shore flag is "the ground here is above its water", the depth byte
  // the depth here, foam and flatness from the half resolution masks. What is saved and what the masks paint is the
  // half resolution map, untouched; the sim never reads either. RebuildWaterMapRect marks the cells it rebuilt and
  // GetWaterMap refreshes those before handing the finer map out. Ported from the FAF Studio editor's CWldMap patch,
  // with each texel's own water level (water bodies) from WaterOfBlock.
  float gWaterHiResTexels = 0.0f;

  struct WaterHiRes
  {
    std::shared_ptr<moho::CD3DDynamicTextureSheet> sheet;
    std::int32_t texelsPerCell = 0;
    bool dirtyAll = true;
    /**
     * Dirty cells, inclusive, apart: a stroke and its mirrored copies are far from each other, and one box around
     * them would rebuild half the map. Past 16 the nearest two merge.
     */
    std::vector<scfa::Rect2i> dirty;
    /**
     * When it was last refreshed: an edit's refreshes come at most every 100 ms (the hand-over to the GPU is the
     * whole texture each time); the last change always lands.
     */
    std::chrono::steady_clock::time_point refreshed{};
  };

  std::mutex gWaterHiResLock;
  std::unordered_map<const moho::CWldTerrainRes*, WaterHiRes> gWaterHiRes;

  void MarkWaterHiResDirty(
    const moho::CWldTerrainRes* const res,
    const std::int32_t x0,
    const std::int32_t z0,
    const std::int32_t x1,
    const std::int32_t z1
  )
  {
    if (gWaterHiResTexels < 0.5f || x1 < x0 || z1 < z0) {
      return;
    }
    const std::lock_guard<std::mutex> lock(gWaterHiResLock);
    const auto found = gWaterHiRes.find(res);
    if (found == gWaterHiRes.end() || found->second.dirtyAll) {
      return; // built whole the first time it is asked for
    }
    WaterHiRes& st = found->second;
    // UpdateWaterMap() marks the whole map with x1 = z1 = 0x7FFFFFFF: kept in range, so a cell's margin can't wrap.
    constexpr std::int32_t kMost = 1 << 20;
    scfa::Rect2i rect{};
    rect.x0 = std::clamp(x0, 0, kMost);
    rect.z0 = std::clamp(z0, 0, kMost);
    rect.x1 = std::clamp(x1, 0, kMost);
    rect.z1 = std::clamp(z1, 0, kMost);
    // One that overlaps (or touches) a kept rect grows it; else it is kept apart.
    for (scfa::Rect2i& kept : st.dirty) {
      if (rect.x0 <= kept.x1 + 1 && kept.x0 <= rect.x1 + 1 && rect.z0 <= kept.z1 + 1 && kept.z0 <= rect.z1 + 1) {
        kept.x0 = std::min(kept.x0, rect.x0);
        kept.z0 = std::min(kept.z0, rect.z0);
        kept.x1 = std::max(kept.x1, rect.x1);
        kept.z1 = std::max(kept.z1, rect.z1);
        return;
      }
    }
    st.dirty.push_back(rect);
    if (st.dirty.size() > 16u) {
      scfa::Rect2i& a = st.dirty[st.dirty.size() - 2];
      const scfa::Rect2i& b = st.dirty.back();
      a.x0 = std::min(a.x0, b.x0);
      a.z0 = std::min(a.z0, b.z0);
      a.x1 = std::max(a.x1, b.x1);
      a.z1 = std::max(a.z1, b.z1);
      st.dirty.pop_back();
    }
  }

  void ForgetWaterHiRes(
    const moho::CWldTerrainRes* const res
  )
  {
    const std::lock_guard<std::mutex> lock(gWaterHiResLock);
    gWaterHiRes.erase(res);
  }

  /**
   * How long a refresh took: computing the texels, and handing them to the GPU (the unlock).
   */
  struct WaterHiResTimes
  {
    double fillMs = 0.0;
    double uploadMs = 0.0;
  };

  /**
   * The texels of each cell rect (inclusive), a cell more each side (the bilinear taps reach over the border), under
   * one lock of the sheet.
   */
  WaterHiResTimes FillWaterHiRes(
    const moho::CWldTerrainRes& res,
    WaterHiRes& st,
    const std::vector<scfa::Rect2i>& rects
  )
  {
    WaterHiResTimes times;
    const moho::STIMap* const map = res.mMap;
    const moho::CHeightField* const field = map != nullptr ? map->mHeightField.get() : nullptr;
    if (st.sheet.get() == nullptr || field == nullptr || rects.empty()) {
      return times;
    }
    const std::int32_t cellsX = field->width - 1;
    const std::int32_t cellsZ = field->height - 1;
    const std::int32_t k = st.texelsPerCell;
    const std::int32_t halfWidth = std::max(1, cellsX >> 1);
    const std::int32_t halfHeight = std::max(1, cellsZ >> 1);
    std::uint32_t pitchBytes = 0;
    void* mappedBits = nullptr;
    const auto started = std::chrono::steady_clock::now();
    // The sheet keeps its texels between locks (the backends' CPU copy), so only the dirty ones are written.
    if (!st.sheet->Lock(&pitchBytes, &mappedBits)) {
      return times;
    }
    auto* const bits = static_cast<std::uint8_t*>(mappedBits);
    const float inv = 1.0f / static_cast<float>(k);
    for (const scfa::Rect2i& rect : rects) {
      const std::int32_t cx0 = std::max(0, rect.x0 - 1);
      const std::int32_t cz0 = std::max(0, rect.z0 - 1);
      const std::int32_t cx1 = std::min(cellsX - 1, rect.x1 + 1);
      const std::int32_t cz1 = std::min(cellsZ - 1, rect.z1 + 1);
      if (cx1 < cx0 || cz1 < cz0) {
        continue;
      }
      const std::int32_t tz0 = cz0 * k;
      const std::int32_t tz1 = (cz1 + 1) * k - 1;
      const std::int32_t tx0 = cx0 * k;
      const std::int32_t tx1 = (cx1 + 1) * k - 1;
      const auto rows = [&](const std::size_t begin, const std::size_t end) {
        for (std::size_t index = begin; index < end; ++index) {
          const std::int32_t tz = tz0 + static_cast<std::int32_t>(index);
          const float z = (static_cast<float>(tz) + 0.5f) * inv;
          const std::int32_t iz = static_cast<std::int32_t>(std::floor(z));
          const float fz = z - static_cast<float>(iz);
          const std::int32_t halfZ = std::min(halfHeight - 1, iz >> 1);
          auto* const out = reinterpret_cast<std::uint32_t*>(bits + static_cast<std::size_t>(tz) * pitchBytes);
          for (std::int32_t tx = tx0; tx <= tx1; ++tx) {
            const float x = (static_cast<float>(tx) + 0.5f) * inv;
            const std::int32_t ix = static_cast<std::int32_t>(std::floor(x));
            const float fx = x - static_cast<float>(ix);
            const float h00 = SampleTerrainHeightWordScaled(*field, ix, iz);
            const float h10 = SampleTerrainHeightWordScaled(*field, ix + 1, iz);
            const float h01 = SampleTerrainHeightWordScaled(*field, ix, iz + 1);
            const float h11 = SampleTerrainHeightWordScaled(*field, ix + 1, iz + 1);
            const float h = (h00 * (1.0f - fx) + h10 * fx) * (1.0f - fz) + (h01 * (1.0f - fx) + h11 * fx) * fz;
            // This texel's water: the sea's, or the water body its 2 x 2 block belongs to.
            const moho::SWaterOfBlock water = moho::WaterOfBlock(*map, ix & ~1, iz & ~1);
            const float depthDenominator = water.level - water.abyss;
            float depthByte = depthDenominator != 0.0f ? ((water.level - h) / depthDenominator) * 255.0f : 0.0f;
            depthByte = std::clamp(depthByte, 0.0f, 255.0f);
            const std::int32_t halfX = std::min(halfWidth - 1, ix >> 1);
            const std::size_t maskIndex =
              static_cast<std::size_t>(halfX) + static_cast<std::size_t>(halfZ) * static_cast<std::size_t>(halfWidth);
            std::uint32_t packed = 0;
            if (res.mWaterFoam != nullptr) {
              packed |= static_cast<std::uint32_t>(res.mWaterFoam[maskIndex]) << 24u;
            }
            if (res.mWaterFlatness != nullptr) {
              packed |= static_cast<std::uint32_t>(res.mWaterFlatness[maskIndex]) << 16u;
            }
            if (h < water.level) {
              packed |= static_cast<std::uint32_t>(static_cast<std::uint8_t>(depthByte)) << 8u;
            } else {
              packed |= 0xFFu;
            }
            out[tx] = packed;
          }
        }
      };
      const auto count = static_cast<std::size_t>(tz1 - tz0 + 1);
      if (
        count * static_cast<std::size_t>(tx1 - tx0 + 1) >= 65536u &&
        moho::CUserWorkerPool::ConfiguredWorkerCount() != 0u
      ) {
        moho::CUserWorkerPool::Get().ParallelFor(count, 16, rows);
      } else {
        rows(0, count);
      }
    }
    const auto filled = std::chrono::steady_clock::now();
    (void)st.sheet->Unlock();
    times.fillMs = std::chrono::duration<double, std::milli>(filled - started).count();
    times.uploadMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - filled).count();
    return times;
  }

  /**
   * The finer water map (made and brought up to date here), or null for the map's own half resolution one.
   */
  [[nodiscard]] std::shared_ptr<moho::CD3DDynamicTextureSheet> WaterHiResSheet(
    const moho::CWldTerrainRes& res
  )
  {
    const float want = gWaterHiResTexels;
    const std::lock_guard<std::mutex> lock(gWaterHiResLock);
    if (want < 0.5f) {
      gWaterHiRes.erase(&res);
      return {};
    }
    const moho::CHeightField* const field = res.mMap != nullptr ? res.mMap->mHeightField.get() : nullptr;
    if (field == nullptr || res.mWaterMapTexture.get() == nullptr) {
      return {};
    }
    const std::int32_t cellsX = field->width - 1;
    const std::int32_t cellsZ = field->height - 1;
    std::int32_t k = std::clamp(static_cast<std::int32_t>(want + 0.5f), 1, 4);
    while (k > 1 && (cellsX * k > 4096 || cellsZ * k > 4096)) {
      --k;
    }
    if (cellsX * k > 4096 || cellsZ * k > 4096 || cellsX < 2 || cellsZ < 2) {
      return {}; // a map this big keeps its half resolution water map
    }
    WaterHiRes& st = gWaterHiRes[&res];
    if (st.sheet.get() == nullptr || st.texelsPerCell != k) {
      moho::CD3DDevice* const device = moho::D3D_GetDevice();
      moho::ID3DDeviceResources* const resources = device != nullptr ? device->GetResources() : nullptr;
      if (resources == nullptr) {
        return {};
      }
      moho::ID3DDeviceResources::DynamicTextureSheetHandle sheet;
      st.sheet = resources->NewDynamicTextureSheet(sheet, cellsX * k, cellsZ * k, 2);
      if (st.sheet.get() == nullptr) {
        gWaterHiRes.erase(&res);
        return {};
      }
      st.texelsPerCell = k;
      st.dirtyAll = true;
    }
    if (st.dirtyAll) {
      scfa::Rect2i all{};
      all.x0 = 0;
      all.z0 = 0;
      all.x1 = cellsX - 1;
      all.z1 = cellsZ - 1;
      const WaterHiResTimes times = FillWaterHiRes(res, st, {all});
      st.dirtyAll = false;
      st.dirty.clear();
      scfa::Logf(
        "Water map for rendering: %d x %d (%d texels a cell), built in %.0f ms and handed over in %.0f ms",
        cellsX * k,
        cellsZ * k,
        k,
        times.fillMs,
        times.uploadMs
      );
    } else if (!st.dirty.empty() && std::chrono::steady_clock::now() - st.refreshed >= std::chrono::milliseconds(100)) {
      st.refreshed = std::chrono::steady_clock::now();
      const WaterHiResTimes times = FillWaterHiRes(res, st, st.dirty);
      // An edit's refresh is a frame's work: one that takes long is worth knowing about.
      if (times.fillMs + times.uploadMs >= 4.0) {
        std::int64_t cells = 0;
        for (const scfa::Rect2i& rect : st.dirty) {
          const std::int64_t w = std::min(rect.x1, cellsX - 1) - rect.x0 + 1;
          const std::int64_t h = std::min(rect.z1, cellsZ - 1) - rect.z0 + 1;
          cells += std::max<std::int64_t>(0, w) * std::max<std::int64_t>(0, h);
        }
        scfa::Logf(
          "Water map for rendering: %zu rects, %lld cells refreshed in %.1f ms and handed over in %.1f ms",
          st.dirty.size(),
          static_cast<long long>(cells),
          times.fillMs,
          times.uploadMs
        );
      }
      st.dirty.clear();
    }
    return st.sheet;
  }

  /**
   * Added in our engine implementation (water bodies, .plans/water-levels/PLAN.md):
   * `RebuildWaterMapRect` for a map with bodies. Each texel takes the level and abyss of its own
   * water (`WaterOfBlock`), so a lake gets its depth and shoreline as the sea does, and a dry
   * body none. Only the texels `RebuildWaterMapRect` would write are written, with the same
   * packing.
   */
  void RebuildWaterMapRectWithBodies(
    moho::CWldTerrainRes& terrainRes,
    const scfa::Rect2i& updateRect
  )
  {
    const moho::STIMap& map = *terrainRes.mMap;
    const moho::CHeightField& field = *map.mHeightField.get();
    const std::int32_t halfX0 = std::max(updateRect.x0, 0) >> 1;
    const std::int32_t halfZ0 = std::max(updateRect.z0, 0) >> 1;
    const std::int32_t halfX1 = std::min(updateRect.x1, field.width - 1) >> 1;
    const std::int32_t halfZ1 = std::min(updateRect.z1, field.height - 1) >> 1;
    const auto halfMapWidth = static_cast<std::uint32_t>(static_cast<std::uint32_t>(field.width - 1) >> 1u);
    // The pixel buffer exists only between EnterEditMode and the end of the load; outside it
    // there is nothing to write into (the caller enters edit mode first).
    const auto texelCount = static_cast<std::size_t>(halfMapWidth) * static_cast<std::size_t>((field.height - 1) >> 1);
    if (
      terrainRes.mEditWordBuffer.begin == nullptr || terrainRes.mWaterFoam == nullptr ||
      terrainRes.mWaterFlatness == nullptr ||
      static_cast<std::size_t>(terrainRes.mEditWordBuffer.capacityEnd - terrainRes.mEditWordBuffer.begin) < texelCount
    ) {
      scfa::Warnf("Water bodies: the water map has no pixel buffer to rebuild");
      return;
    }

    for (std::int32_t halfZ = halfZ0; halfZ < halfZ1; ++halfZ) {
      const std::int32_t worldZ = halfZ * 2;
      for (std::int32_t halfX = halfX0; halfX < halfX1; ++halfX) {
        const std::int32_t worldX = halfX * 2;
        const std::uint32_t pixelIndex =
          static_cast<std::uint32_t>(halfX) + static_cast<std::uint32_t>(halfZ) * halfMapWidth;
        const moho::SWaterOfBlock water = moho::WaterOfBlock(map, worldX, worldZ);

        const float h00 = SampleTerrainHeightWordScaled(field, worldX, worldZ);
        const float h10 = SampleTerrainHeightWordScaled(field, worldX + 2, worldZ);
        const float h01 = SampleTerrainHeightWordScaled(field, worldX, worldZ + 2);
        const float h11 = SampleTerrainHeightWordScaled(field, worldX + 2, worldZ + 2);

        std::uint32_t packedSample = 0;
        packedSample |= static_cast<std::uint32_t>(terrainRes.mWaterFoam[pixelIndex]) << 24u;
        packedSample |= static_cast<std::uint32_t>(terrainRes.mWaterFlatness[pixelIndex]) << 16u;
        // Unlike the sea-only map, a texel with any corner above its water gets no depth: the
        // shaders sample this texture bilinearly, and the terrain shader's own test against a
        // single WaterElevation (the highest level here) can't stop a shore texel's depth from
        // colouring the bank above a lower water. Depth then fades out within the shore texel.
        const float level = water.level;
        const bool anyAbove = level < h00 || level < h10 || level < h01 || level < h11;
        if (!anyAbove && (level > h00 || level > h10 || level > h01 || level > h11)) {
          const float depthByte = std::clamp(((level - h00) / (level - water.abyss)) * 255.0f, 0.0f, 255.0f);
          packedSample |= static_cast<std::uint32_t>(static_cast<std::uint8_t>(depthByte)) << 8u;
        }
        if (anyAbove) {
          packedSample |= 0xFFu;
        }
        terrainRes.mEditWordBuffer.begin[pixelIndex] = packedSample;
      }
    }

    terrainRes.UpdateTexture(terrainRes.mWaterMapTexture, terrainRes.mEditWordBuffer.begin);
  }

  void RebuildWaterMapRect(
    moho::CWldTerrainRes& terrainRes,
    const scfa::Rect2i& updateRect
  )
  {
    // The finer water map (ren_WaterHiRes) follows, rebuilt there when a renderer next asks for it.
    MarkWaterHiResDirty(&terrainRes, updateRect.x0, updateRect.z0, updateRect.x1, updateRect.z1);
    constexpr float kNoWaterElevation = -10000.0f;
    moho::STIMap* const map = terrainRes.mMap;
    if (map->HasWaterBodies()) {
      RebuildWaterMapRectWithBodies(terrainRes, updateRect);
      return;
    }
    moho::CHeightField* const field = map->mHeightField.get();

    const std::int32_t maxZ = field->height - 1;
    const std::int32_t maxX = field->width - 1;

    std::int32_t x0 = updateRect.x0;
    std::int32_t z0 = updateRect.z0;
    std::int32_t x1 = updateRect.x1;
    std::int32_t z1 = updateRect.z1;

    if (x0 < 0) {
      x0 = 0;
    }
    if (x1 >= maxX) {
      x1 = maxX;
    }
    if (z0 < 0) {
      z0 = 0;
    }
    if (z1 >= maxZ) {
      z1 = maxZ;
    }

    const float waterElevation = map->mWaterEnabled != 0u ? map->mWaterElevation : kNoWaterElevation;
    const float waterAbyssElevation = map->mWaterEnabled != 0u ? map->mWaterElevationAbyss : kNoWaterElevation;

    const std::int32_t halfX0 = x0 >> 1;
    const std::int32_t halfX1 = x1 >> 1;
    const std::int32_t halfZ0 = z0 >> 1;
    const std::int32_t halfZ1 = z1 >> 1;

    const std::uint32_t halfMapWidth = static_cast<std::uint32_t>(static_cast<std::uint32_t>(field->width - 1) >> 1u);

    if (halfZ0 < halfZ1) {
      for (std::int32_t halfZ = halfZ0; halfZ < halfZ1; ++halfZ) {
        if (halfX0 >= halfX1) {
          continue;
        }

        const std::int32_t worldZ = halfZ * 2;
        const float depthDenominator = waterElevation - waterAbyssElevation;
        std::uint32_t pixelIndex =
          static_cast<std::uint32_t>(halfX0) + static_cast<std::uint32_t>(halfZ) * halfMapWidth;
        std::int32_t worldX = halfX0 * 2;

        for (std::int32_t halfX = halfX0; halfX < halfX1; ++halfX) {
          const float h00 = SampleTerrainHeightWordScaled(*field, worldX, worldZ);
          const float h10 = SampleTerrainHeightWordScaled(*field, worldX + 2, worldZ);
          const float h01 = SampleTerrainHeightWordScaled(*field, worldX, worldZ + 2);
          const float h11 = SampleTerrainHeightWordScaled(*field, worldX + 2, worldZ + 2);

          std::uint32_t packedSample = 0;
          packedSample |= static_cast<std::uint32_t>(terrainRes.mWaterFoam[pixelIndex]) << 24u;
          packedSample |= static_cast<std::uint32_t>(terrainRes.mWaterFlatness[pixelIndex]) << 16u;

          float depthByte = ((waterElevation - h00) / depthDenominator) * 255.0f;
          if (depthByte >= 255.0f) {
            depthByte = 255.0f;
          }
          if (depthByte < 0.0f) {
            depthByte = 0.0f;
          }

          if (waterElevation > h00 || waterElevation > h10 || waterElevation > h01 || waterElevation > h11) {
            packedSample |= static_cast<std::uint32_t>(static_cast<std::uint8_t>(depthByte)) << 8u;
          }

          if (waterElevation < h00 || waterElevation < h10 || waterElevation < h01 || waterElevation < h11) {
            packedSample |= 0xFFu;
          }

          terrainRes.mEditWordBuffer.begin[pixelIndex] = packedSample;
          ++pixelIndex;
          worldX += 2;
        }
      }
    }

    terrainRes.UpdateTexture(terrainRes.mWaterMapTexture, terrainRes.mEditWordBuffer.begin);
  }
  /**
   * One-shot resolve of the terrain stratum shader's "composite" capability.
   */
  void ResolveTerrainCompositeShaderUsage(
    moho::StratumMaterial& strata
  )
  {
    if (strata.byte0 != 0) {
      return;
    }

    moho::CD3DDevice* const device = moho::D3D_GetDevice();
    moho::ID3DDeviceResources* const resources = device->GetResources();
    moho::CD3DEffect* const terrainEffect = resources->FindEffect("terrain");

    const fa::string defaultUsage{"undefined", 9U};
    const fa::string usageAnnotationName{"usage", 5U};
    const fa::string usage = terrainEffect->GetStringAnnotation(strata.mShaderName, usageAnnotationName, defaultUsage);

    // compare(0, size(), "composite", 9) != 0 -> the shader did not declare
    // itself composite.
    const bool notComposite = usage.compare(0U, usage.size(), "composite", 9U) != 0;

    if (notComposite) {
      scfa::Warnf(
        "terrain shader '%s' is not marked as 'composite,' falling back to TTerrain", strata.mShaderName.c_str()
      );
      strata.byte1 = 0;
      strata.mShaderName.tidy(false, 0U);
      (void)strata.mShaderName.assign("TTerrain", 8U);
    }

    strata.byte0 = 1;
  }
  void SaveStratumLayer(
    scfa::BinaryWriter& writer,
    const moho::CStratumMaterial& layer
  )
  {
    writer.WriteString(layer.mPath);
    writer.Write(layer.mSize);
  }
  [[nodiscard]] bool ShouldSyncDirtyRectInCameraBounds(
    const scfa::Rect2i& dirtyRect,
    const scfa::Rect2i& cameraRect
  ) noexcept
  {
    const bool fullyContained = dirtyRect.x0 >= cameraRect.x0 && dirtyRect.x1 <= cameraRect.x1 &&
      dirtyRect.z0 >= cameraRect.z0 && dirtyRect.z1 <= cameraRect.z1;
    if (fullyContained) {
      return true;
    }

    return dirtyRect.Overlaps(cameraRect);
  }
  struct TerrainNormalEncodeBlock
  {
    std::uint8_t mNormalX[16]{};
    std::uint8_t mNormalZ[16]{};
  };
  /**
   * The real binary splits this into two functions. It then iterates every ally (bitset membership test against
   * `focusArmy`'s ally mask).
   */
  [[nodiscard]] bool TerrainRectVisibleForFocusArmy(
    const scfa::Rect2i& rect,
    const moho::UserArmy* const focusArmy
  )
  {
    if (focusArmy == nullptr) {
      return true;
    }

    const moho::CIntelGrid* const visionGrid = focusArmy->mVisionReconGrid.get();
    if (visionGrid == nullptr || !moho::console::RenderFogOfWarEnabled()) {
      return true;
    }

    const moho::CIntelGrid* const waterGrid = focusArmy->mWaterReconGrid.get();
    if (visionGrid->IsVisible(rect, false) || waterGrid->IsVisible(rect, false)) {
      return true;
    }

    const moho::CWldSession* const session = focusArmy->mSession;
    if (session == nullptr) {
      return false;
    }

    for (std::size_t armyIndex = 0; armyIndex < session->userArmies.size(); ++armyIndex) {
      moho::UserArmy* const alliedArmy = session->userArmies[armyIndex];
      if (alliedArmy == nullptr || !alliedArmy->IsAlly(focusArmy->mArmyIndex)) {
        continue;
      }

      if (
        IntelRectVisibleOrGridMissing(alliedArmy->mVisionReconGrid.get(), rect) ||
        IntelRectVisibleOrGridMissing(alliedArmy->mWaterReconGrid.get(), rect)
      ) {
        return true;
      }
    }

    return false;
  }
  void TickLoadingProgress(
    moho::CBackgroundTaskControl& loadControl
  )
  {
    if (loadControl.mHandle != nullptr) {
      loadControl.mHandle->UpdateLoadingProgress();
    }
  }

  /**
   * Reads one length-prefixed payload (u32 size, then that many bytes) from the map stream.
   */
  [[nodiscard]] std::vector<char> ReadSizedPayload(
    scfa::BinaryReader& reader
  )
  {
    std::uint32_t payloadSize = 0;
    reader.ReadExact(payloadSize);
    moho::MAP_RequireBytes(reader, payloadSize);
    std::vector<char> payload(payloadSize);
    if (payloadSize != 0u) {
      reader.Read(payload.data(), payload.size());
    }
    return payload;
  }

  /**
   * Legacy skip-list: two discarded dwords + a finite skip countdown, each
   * seeking one record forward.
   */
  void SkipLegacyRecordList(
    scfa::BinaryReader& reader
  )
  {
    std::uint32_t discardedA = 0;
    std::uint32_t discardedB = 0;
    std::int32_t skipCount = 0;
    reader.ReadExact(discardedA);
    reader.ReadExact(discardedB);
    reader.ReadExact(skipCount);
    for (; skipCount > 0; --skipCount) {
      std::int32_t recordSize = 0;
      reader.ReadExact(recordSize);
      recordSize = std::max(recordSize, 0); // never back to a record already skipped
      reader.stream()->VirtSeek(scfa::Stream::ModeReceive, scfa::Stream::OriginCurr, recordSize);
    }
  }

  /**
   * One 4x4 block of the normal map, as two DXT words.
   */
  void EncodeNormalBlock(
    const moho::CHeightField& field,
    const std::int32_t x,
    const std::int32_t z,
    std::uint64_t* const out
  )
  {
    TerrainNormalEncodeBlock block{};

    for (std::int32_t sampleRow = 0; sampleRow < 4; ++sampleRow) {
      const std::int32_t rowOffset = sampleRow * 4;
      for (std::int32_t sampleCol = 0; sampleCol < 4; ++sampleCol) {
        const float worldX = static_cast<float>(x + sampleCol) + 0.5f;
        const float worldZ = static_cast<float>(z + sampleRow) + 0.5f;
        const moho::math::Vector3f normal = field.GetNormal(worldX, worldZ);
        const std::int32_t sampleIndex = rowOffset + sampleCol;
        block.mNormalX[sampleIndex] = EncodeNormalLaneByte(normal.x);
        block.mNormalZ[sampleIndex] = EncodeNormalLaneByte(normal.z);
      }
    }

    out[0] = moho::DXT_EncodeAlphaBlock(block.mNormalX, 1, 4);
    out[1] = moho::DXT_EncodeGreenBlock(block.mNormalZ);
  }
} // namespace

namespace moho
{
  /**
   * Test aid: the sun's elevation (degrees above the horizon, 0 = the map's own sun) and compass heading.
   */
  float ren_SunTestElevation = 0.0f;
  float ren_SunTestAzimuth = 0.0f;
  namespace
  {
    TConVar<float> gTConVar_ren_SunTestElevation(
      "ren_SunTestElevation",
      "Test: the sun's elevation in degrees (0 = the map's own sun).",
      &ren_SunTestElevation
    );
    TConVar<float> gTConVar_ren_SunTestAzimuth(
      "ren_SunTestAzimuth",
      "Test: the sun's compass heading in degrees, with ren_SunTestElevation.",
      &ren_SunTestAzimuth
    );

    [[nodiscard]] moho::math::Vector3f Three(
      const float v[3]
    ) noexcept
    {
      moho::math::Vector3f out;
      out.x = v[0];
      out.y = v[1];
      out.z = v[2];
      return out;
    }
  } // namespace
} // namespace moho

namespace moho
{
  /**
   * Added in our engine implementation: the map loader encodes the normal map, so that `Finalize`
   * on the render thread only copies it. Encoding there held the loading screen still for 6.7 s on
   * an 81 km map.
   */
  bool ren_NormalMapOnLoader = true;

  /**
   * Added in our engine implementation: a whole-map normal map rebuild after the map is finished (a replay seek puts
   * the keyframe's heights back) encodes only the parts whose heights differ from the ones last encoded. Off encodes
   * the whole map, which held a seek's frame for about 0.3 s.
   */
  bool ren_NormalMapDiff = true;

  int ren_StratumMaskMax = kStratumMaskCeiling;

  namespace
  {
    TConVar<int> gTConVar_ren_StratumMaskMax(
      "ren_StratumMaskMax",
      "The largest stratum mask size in texels per side (default 8192; 2048 on any map, 4096 only from a 40 km map, "
      "8192 only on an 81 km "
      "one: see StratumMaskSize.h). A mask a mapper saved larger than half the map's size keeps its resolution up to "
      "this. 0 resamples "
      "every mask to half the map's size, as the shipped game does. Read as a map's terrain finishes loading.",
      &ren_StratumMaskMax
    );

    TConVar<bool> gTConVar_ren_NormalMapDiff(
      "ren_NormalMapDiff",
      "A whole-map terrain normal map rebuild after the map is finished (a replay seek) encodes only where the heights "
      "changed since they were last encoded (1, the default), or the whole map (0). Rendering only.",
      &ren_NormalMapDiff
    );
    TConVar<bool> gTConVar_ren_NormalMapOnLoader(
      "ren_NormalMapOnLoader",
      "The map loader encodes the terrain normal map (1, the default), or the first frame after a map "
      "load does as in the original (0). Read when a map loads.",
      &ren_NormalMapOnLoader
    );
    TConVar<float> gTConVar_ren_WaterHiRes(
      "ren_WaterHiRes",
      "Texels a cell of the water map the renderers use (1 to 4; at most 4096 a side): lake shores follow the ground "
      "instead of 2-unit steps. 0 (the default) keeps the map's own half resolution water map. Rendering only.",
      &gWaterHiResTexels
    );
  } // namespace
} // namespace moho

namespace
{
  /**
   * Beside the terrain object.
   */
  struct PrebuiltNormalMap
  {
    std::int32_t blocksWide = 0;
    std::int32_t blocksHigh = 0;
    std::vector<std::uint64_t> words;
    std::size_t threads = 1u; // that encoded them, the loader's own among them
  };

  std::mutex sPrebuiltNormalMapsLock;

  [[nodiscard]] std::unordered_map<const moho::CWldTerrainRes*, PrebuiltNormalMap>& PrebuiltNormalMaps()
  {
    // Never destroyed: a terrain object can outlive the other statics.
    static auto* const maps = new std::unordered_map<const moho::CWldTerrainRes*, PrebuiltNormalMap>();
    return *maps;
  }

  void DropPrebuiltNormalMap(
    const moho::CWldTerrainRes* const owner
  )
  {
    const std::lock_guard<std::mutex> lock(sPrebuiltNormalMapsLock);
    PrebuiltNormalMaps().erase(owner);
  }

  [[nodiscard]] PrebuiltNormalMap TakePrebuiltNormalMap(
    const moho::CWldTerrainRes* const owner
  )
  {
    const std::lock_guard<std::mutex> lock(sPrebuiltNormalMapsLock);
    auto& maps = PrebuiltNormalMaps();
    const auto found = maps.find(owner);
    if (found == maps.end()) {
      return {};
    }
    PrebuiltNormalMap taken = std::move(found->second);
    maps.erase(found);
    return taken;
  }

  /**
   * Beside the terrain object: the heights its normal map was last encoded from (ren_NormalMapDiff). A sample is
   * kept only once every normal texel it feeds was encoded again, so a doubt can only cost an encode, never a stale
   * normal.
   */
  struct EncodedHeights
  {
    std::int32_t width = 0;
    std::int32_t height = 0;
    std::vector<std::uint16_t> samples;
  };

  std::mutex sEncodedHeightsLock;

  [[nodiscard]] std::unordered_map<const moho::CWldTerrainRes*, EncodedHeights>& EncodedHeightMaps()
  {
    // Never destroyed: a terrain object can outlive the other statics.
    static auto* const maps = new std::unordered_map<const moho::CWldTerrainRes*, EncodedHeights>();
    return *maps;
  }

  void DropEncodedHeights(
    const moho::CWldTerrainRes* const owner
  )
  {
    const std::lock_guard<std::mutex> lock(sEncodedHeightsLock);
    EncodedHeightMaps().erase(owner);
  }

  [[nodiscard]] bool NormalMapDiffOn()
  {
    static const bool startupOff = moho::CFG_GetArgOption("/nonormalmapdiff", 0u, nullptr);
    return moho::ren_NormalMapDiff && !startupOff;
  }

  /**
   * After the normal texels of `rect` (map texels, inclusive ends as NotifyMapChange gets them) were encoded from
   * `field`: the samples whose every texel is now current are kept. A texel t reads samples t and t + 1.
   */
  void RememberEncodedHeights(
    const moho::CWldTerrainRes* const owner,
    moho::CHeightField& field,
    const scfa::Rect2i& rect
  )
  {
    if (!NormalMapDiffOn()) {
      DropEncodedHeights(owner);
      return;
    }
    const std::int32_t width = field.Width();
    const std::int32_t height = field.Height();
    const bool whole = rect.x0 <= 0 && rect.z0 <= 0 && rect.x1 >= width - 1 && rect.z1 >= height - 1;
    const std::lock_guard<std::mutex> lock(sEncodedHeightsLock);
    auto& maps = EncodedHeightMaps();
    auto found = maps.find(owner);
    if (found == maps.end() || found->second.width != width || found->second.height != height) {
      if (!whole) {
        return; // nothing known of the rest yet
      }
      EncodedHeights fresh{};
      fresh.width = width;
      fresh.height = height;
      fresh.samples.resize(static_cast<std::size_t>(width) * static_cast<std::size_t>(height));
      found = maps.insert_or_assign(owner, std::move(fresh)).first;
    }
    const std::int32_t x0 = whole ? 0 : (std::max)(rect.x0 + 1, 0);
    const std::int32_t z0 = whole ? 0 : (std::max)(rect.z0 + 1, 0);
    const std::int32_t x1 = whole ? width - 1 : (std::min)(rect.x1 - 1, width - 1);
    const std::int32_t z1 = whole ? height - 1 : (std::min)(rect.z1 - 1, height - 1);
    if (x0 > x1 || z0 > z1) {
      return;
    }
    for (std::int32_t z = z0; z <= z1; ++z) {
      std::memcpy(
        found->second.samples.data() + static_cast<std::size_t>(z) * static_cast<std::size_t>(width) + x0,
        field.GetArrayAt(x0, z),
        static_cast<std::size_t>(x1 - x0 + 1) * sizeof(std::uint16_t)
      );
    }
  }

  /**
   * The parts of the map whose heights differ from the ones last encoded (HeightDiff.h). False when nothing was kept
   * for this map, or the parts add up to more than a quarter of it (the parallel whole-map encode is then faster).
   */
  [[nodiscard]] bool ChangedSinceEncoded(
    const moho::CWldTerrainRes* const owner,
    moho::CHeightField& field,
    std::vector<scfa::Rect2i>& out
  )
  {
    out.clear();
    if (!NormalMapDiffOn()) {
      return false;
    }
    const std::int32_t width = field.Width();
    const std::int32_t height = field.Height();
    const std::lock_guard<std::mutex> lock(sEncodedHeightsLock);
    const auto& maps = EncodedHeightMaps();
    const auto found = maps.find(owner);
    if (found == maps.end() || found->second.width != width || found->second.height != height) {
      return false;
    }
    return moho::terrain::ChangedHeightParts(found->second.samples.data(), field.GetArrayAt(0, 0), width, height, out);
  }

  [[nodiscard]] bool NormalMapOnLoaderOn()
  {
    static const bool startupOff = moho::CFG_GetArgOption("/nonormalmaponloader", 0u, nullptr);
    return moho::ren_NormalMapOnLoader && !startupOff;
  }

  /**
   * The whole map's normal blocks, encoded by the calling thread and a few helpers. Rows go to whichever thread is
   * free; only the calling thread reports progress, as that is where an abort throws.
   */
  [[nodiscard]] PrebuiltNormalMap EncodeNormalMapInParallel(
    const moho::CHeightField& field,
    moho::CBackgroundTaskControl& loadControl
  )
  {
    PrebuiltNormalMap built{};
    built.blocksWide = AlignUpTo4(field.width - 1) / 4;
    built.blocksHigh = AlignUpTo4(field.height - 1) / 4;
    built.words.resize(static_cast<std::size_t>(built.blocksWide) * static_cast<std::size_t>(built.blocksHigh) * 2u);

    std::atomic<std::int32_t> nextRow{0};
    const auto encodeRows = [&](const bool reportProgress) {
      for (;;) {
        const std::int32_t row = nextRow.fetch_add(1);
        if (row >= built.blocksHigh) {
          return;
        }
        std::uint64_t* out = built.words.data() + static_cast<std::size_t>(row) * built.blocksWide * 2u;
        for (std::int32_t column = 0; column < built.blocksWide; ++column, out += 2) {
          EncodeNormalBlock(field, column * 4, row * 4, out);
        }
        if (reportProgress) {
          TickLoadingProgress(loadControl);
        }
      }
    };

    struct Helpers
    {
      std::atomic<std::int32_t>& nextRow;
      std::int32_t rowCount;
      std::vector<std::thread> threads;
      ~Helpers()
      {
        nextRow.store(rowCount);
        for (std::thread& thread : threads) {
          thread.join();
        }
      }
    } helpers{nextRow, built.blocksHigh, {}};

    const std::uint32_t threadCount = std::clamp(std::thread::hardware_concurrency() / 2u, 1u, 4u);
    try {
      for (std::uint32_t i = 1u; i < threadCount; ++i) {
        moho::CheckWorkerStartLimit(helpers.threads.size());
        helpers.threads.emplace_back([&encodeRows] {
          // As the loader and render threads run, so the texture comes out the same.
          platform::SetUpSimulationThread();
          encodeRows(false);
        });
      }
    } catch (const std::system_error&) {
      // Fewer helpers; this thread encodes the rows that are left.
    }
    built.threads = helpers.threads.size() + 1u;
    encodeRows(true);
    for (std::thread& thread : helpers.threads) {
      thread.join();
    }
    helpers.threads.clear();
    return built;
  }

  /**
   * Runs on the map loader thread (`EncodeNormalMapInParallel`), so `Finalize` only copies.
   */
  void PrebuildNormalMap(
    const moho::CWldTerrainRes* const owner,
    const moho::CHeightField& field,
    moho::CBackgroundTaskControl& loadControl
  )
  {
    if (!NormalMapOnLoaderOn() || field.width <= 1 || field.height <= 1) {
      return;
    }
    const auto start = std::chrono::steady_clock::now();
    PrebuiltNormalMap built = EncodeNormalMapInParallel(field, loadControl);

    scfa::Logf(
      "Terrain: normal map encoded on the loader in %.2f s, %zu threads",
      std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count(),
      built.threads
    );

    const std::lock_guard<std::mutex> lock(sPrebuiltNormalMapsLock);
    PrebuiltNormalMaps()[owner] = std::move(built);
  }
} // namespace

namespace moho
{
  extern float ren_SyncTerrainLOD;

  /**
   * Appends one `{key,name}` environment-lookup pair into the destination
   * vector and returns the inserted slot.
   */
  [[nodiscard]] moho::TerrainEnvironmentLookupPair* AppendEnvironmentLookupPair(
    moho::TerrainEnvironmentLookupPairs& outPairs,
    const moho::TerrainEnvironmentLookupPair& pair
  )
  {
    outPairs.push_back(pair);
    return outPairs.empty() ? nullptr : &outPairs.back();
  }

  /**
   * Fills the terrain-resource object's scalar lighting/fog/hypsometric defaults and nulls its raw owning-pointer
   * lanes.
   */
  CWldTerrainRes::CWldTerrainRes()
  {
    mBool = 0;
    mEditMode = 0;

    mLightingMultiplier = 1.5f;
    mSunDirection.x = 0.70700002f;
    mSunDirection.y = 0.70700002f;
    mSunDirection.z = 0.0f;
    mSunAmbience.x = 0.2f;
    mSunAmbience.y = 0.2f;
    mSunAmbience.z = 0.2f;
    mSunColor.x = 1.0f;
    mSunColor.y = 1.0f;
    mSunColor.z = 1.0f;
    mShadowFillColor.x = 0.69999999f;
    mShadowFillColor.y = 0.69999999f;
    mShadowFillColor.z = 0.75f;
    mSpecularColor.x = 0.0f;
    mSpecularColor.y = 0.0f;
    mSpecularColor.z = 0.0f;
    mSpecularColor.w = 0.0f;
    mBloom = 0.079999998f;
    mTopographicSamples = 20;
    mImagerElevationOffset = 0.0f;

    mEditWordBuffer.begin = nullptr;
    mEditWordBuffer.end = nullptr;
    mEditWordBuffer.capacityEnd = nullptr;

    mWaterFoam = nullptr;
    mWaterFlatness = nullptr;
    mWaterDepthBias = nullptr;
    mDebugDirtyTerrain = nullptr;

    mDecalManager = nullptr;

    mHypsometricColor[0] = 0xFF0E3EFFu;
    mHypsometricColor[1] = 0xFF215CFFu;
    mHypsometricColor[2] = 0xFF4785FFu;
    mHypsometricColor[3] = 0xFF4C9D32u;
    mHypsometricColor[4] = 0xFFFFFFFFu;
  }

  /**
   * Releases the terrain-resource object's raw owning-pointer lanes: the decal manager's virtual delete, the debug
   * dirty-terrain bitmap, the three water mask buffers and the edit-word buffer's block.
   */
  CWldTerrainRes::~CWldTerrainRes()
  {
    DropPrebuiltNormalMap(this); // Added in our engine implementation, for a map loaded and never drawn
    DropEncodedHeights(this);
    ForgetWaterHiRes(this); // Added in our engine implementation: the finer water map (ren_WaterHiRes)

    // mDecalManager: virtual scalar-deleting dtor dispatch (delete p).
    if (mDecalManager != nullptr) {
      delete mDecalManager;
      mDecalManager = nullptr;
    }

    if (mDebugDirtyTerrain != nullptr) {
      mDebugDirtyTerrain->~BitArray2D();
      ::operator delete(mDebugDirtyTerrain);
    }

    ::operator delete[](mWaterDepthBias);
    ::operator delete[](mWaterFlatness);
    ::operator delete[](mWaterFoam);

    if (mEditWordBuffer.begin != nullptr) {
      ::operator delete(mEditWordBuffer.begin);
    }
    mEditWordBuffer.begin = nullptr;
    mEditWordBuffer.end = nullptr;
    mEditWordBuffer.capacityEnd = nullptr;
  }

  /**
   * Emits the version-2 preview chunk that `RWldMapPreviewChunk::Load` reads back: magic, version, preview
   * width/height, the preview name as UTF-16 including its terminator, and an empty metadata table.
   */
  bool RWldMapPreviewChunk::Save(
    scfa::BinaryWriter& writer
  )
  {
    constexpr std::uint32_t kPreviewHeaderMagic = 0xBEEFFEEDU;
    constexpr std::uint32_t kPreviewChunkVersion = 2U;
    constexpr std::uint32_t kPreviewMetadataEntryCount = 0U;
    // Image-format token handed to the GAL texture-save lane.
    constexpr int kPreviewImageFormatToken = 4;

    writer.Write(kPreviewHeaderMagic);
    writer.Write(kPreviewChunkVersion);
    writer.Write(mPreviewSize.x);
    writer.Write(mPreviewSize.y);

    // The name goes out as UTF-16 with its NUL. Changed in our engine implementation: on every system, where wchar_t
    // of macOS and Linux wrote four bytes for each letter, which Load took for the end of the name.
    const std::u16string previewNameWide = scfa::STR_Utf8ToUnits<char16_t>(mPreviewName.c_str());
    writer.Write(previewNameWide.c_str(), (previewNameWide.size() + 1U) * sizeof(char16_t));

    writer.Write(kPreviewMetadataEntryCount);

    // Probe the sheet for a live runtime texture. The probed handle is released
    // before the branch is taken, so it is scoped.
    bool hasRuntimeTexture = false;
    if (mPreviewTexture.get() != nullptr) {
      ID3DTextureSheet::TextureHandle probedTexture{};
      hasRuntimeTexture = mPreviewTexture->GetTexture(probedTexture).get() != nullptr;
    }
    if (!hasRuntimeTexture) {
      return false;
    }

    scfa::MemBuffer<char> encodedTexture{};
    fa::string imageFormatName{"", 0uz};

    // The return value is discarded - the call only forces the D3D device
    // online before the GAL singleton is queried.
    (void)D3D_GetDevice();

    auto* const device = scfa::gal::Device::GetInstance();
    if (device != nullptr) {
      ID3DTextureSheet::TextureHandle texture{};
      mPreviewTexture->GetTexture(texture);
      device->SaveTexture(texture, imageFormatName, kPreviewImageFormatToken, &encodedTexture);
    }

    const std::uint32_t encodedByteCount = static_cast<std::uint32_t>(encodedTexture.Size());
    writer.Write(encodedByteCount);
    writer.Write(encodedTexture.data(), encodedByteCount);
    return true;
  }

  /**
   * Copies playable map bounds from terrain-res internal storage into `outRect`
   * and returns `&outRect`.
   */
  const scfa::Rect2i* CWldTerrainRes::GetPlayableMapRect(
    scfa::Rect2i& outRect
  ) const
  {
    outRect = mMap->mPlayableRect;
    return &outRect;
  }

  /**
   * Writes one playable-map rectangle through the owned terrain map and emits
   * warning text when bounds are invalid.
   */
  bool CWldTerrainRes::SetPlayableMapRect(
    const scfa::Rect2i& rect
  )
  {
    STIMap* const map = mMap;
    if (map == nullptr) {
      return false;
    }

    const bool setOk = map->SetPlayableMapRect(rect);
    if (!setOk) {
      scfa::Warnf("Attempting to set an invalid playable area");
      return false;
    }

    return true;
  }

  /**
   * Returns true when `worldPos` lies within the terrain playable rectangle.
   */
  bool CWldTerrainRes::IsInPlayableRect(
    const moho::math::Vector3f& worldPos
  )
  {
    const STIMap* const map = mMap;
    const scfa::Rect2i& playableRect = map->mPlayableRect;

    return static_cast<float>(playableRect.x0) <= worldPos.x && static_cast<float>(playableRect.z0) <= worldPos.z &&
      worldPos.x <= static_cast<float>(playableRect.x1) && worldPos.z <= static_cast<float>(playableRect.z1);
  }

  /**
   * Stores terrain background texture path and resolves the corresponding D3D
   * texture resource handle.
   */
  void CWldTerrainRes::SetBackground(
    const fa::string& texturePath
  )
  {
    mBackgroundFile = texturePath;

    ID3DDeviceResources::TextureResourceHandle texture{};
    if (CD3DDevice* const device = D3D_GetDevice(); device != nullptr) {
      if (ID3DDeviceResources* const resources = device->GetResources(); resources != nullptr) {
        resources->GetTexture(texture, texturePath.c_str(), 0, true);
      }
    }

    mBackgroundTexture = texture;
  }

  /**
   * Stores terrain skycube texture path and resolves the corresponding D3D
   * texture resource handle.
   */
  void CWldTerrainRes::SetSkycube(
    const fa::string& texturePath
  )
  {
    mSkycubeFile = texturePath;

    ID3DDeviceResources::TextureResourceHandle texture{};
    if (CD3DDevice* const device = D3D_GetDevice(); device != nullptr) {
      if (ID3DDeviceResources* const resources = device->GetResources(); resources != nullptr) {
        resources->GetTexture(texture, texturePath.c_str(), 0, true);
      }
    }

    mSkycubeTexture = texture;
  }

  /**
   * Returns one retained shared texture handle for terrain background.
   */
  std::shared_ptr<ID3DTextureSheet> CWldTerrainRes::GetBackground() const
  {
    return std::static_pointer_cast<ID3DTextureSheet>(mBackgroundTexture);
  }

  /**
   * Returns one retained shared texture handle for terrain skycube.
   */
  std::shared_ptr<ID3DTextureSheet> CWldTerrainRes::GetSkycube() const
  {
    return std::static_pointer_cast<ID3DTextureSheet>(mSkycubeTexture);
  }

  /**
   * see the header -- returns the stored path by reference.
   */
  const fa::string& CWldTerrainRes::GetBackgroundFile() const
  {
    return mBackgroundFile;
  }

  /**
   * see the header -- returns the stored path by reference.
   */
  const fa::string& CWldTerrainRes::GetSkycubeFile() const
  {
    return mSkycubeFile;
  }

  /**
   * Resolves one environment texture path, then upserts it into terrain environment-lookup storage under the provided
   * environment key: the real binary always resolves the D3D texture handle first.
   */
  void CWldTerrainRes::AddEnvLookup(
    const fa::string& environmentKey,
    const fa::string& texturePath
  )
  {
    ID3DDeviceResources::TextureResourceHandle texture;
    if (CD3DDevice* const device = D3D_GetDevice(); device != nullptr) {
      if (ID3DDeviceResources* const resources = device->GetResources(); resources != nullptr) {
        resources->GetTexture(texture, texturePath.c_str(), 0, true);
      }
    }

    moho::TerrainEnvironmentLookupMap& map = mEnvLookup;
    map[environmentKey] = moho::TerrainEnvironmentLookupEntry(texturePath, texture);
  }

  /**
   * Removes one environment-lookup entry by key when the key exists.
   */
  void CWldTerrainRes::RemoveEnvLookup(
    const fa::string& environmentKey
  )
  {
    moho::TerrainEnvironmentLookupMap& map = mEnvLookup;
    (void)map.erase(environmentKey);
  }

  /**
   * Returns one environment texture by key, with `<default>` fallback.
   */
  std::shared_ptr<ID3DTextureSheet> CWldTerrainRes::GetEnvLookup(
    const fa::string& environmentKey
  ) const
  {
    const moho::TerrainEnvironmentLookupMap& map = mEnvLookup;

    moho::TerrainEnvironmentLookupMap::const_iterator entry = map.find(environmentKey);
    if (entry == map.end()) {
      entry = map.find(fa::string("<default>"));
    }

    if (entry == map.end()) {
      return {};
    }
    return std::static_pointer_cast<ID3DTextureSheet>(entry->second.mTexture);
  }

  /**
   * Clears and rebuilds one destination list with all environment map
   * key/name pairs in RB-tree iteration order.
   */
  void CWldTerrainRes::EnumerateEnvLookup(
    TerrainEnvironmentLookupPairs& outPairs
  ) const
  {
    (void)outPairs.erase(outPairs.begin(), outPairs.end());

    const moho::TerrainEnvironmentLookupMap& map = mEnvLookup;
    for (const auto& [key, value] : map) {
      (void)AppendEnvironmentLookupPair(outPairs, moho::TerrainEnvironmentLookupPair{key, value.mEnvironmentName});
    }
  }

  /**
   * Clears all nodes rooted at the environment-lookup tree root and resets
   * head links/size to the empty-map sentinel state.
   */
  void CWldTerrainRes::ClearEnvLookup()
  {
    mEnvLookup.clear();
  }

  /**
   * Returns the terrain runtime boolean lane.
   */
  bool CWldTerrainRes::GetBool() const
  {
    return mBool != 0;
  }

  /**
   * Returns mutable access to terrain cartographic runtime state.
   */
  Cartographic& CWldTerrainRes::GetCartographic()
  {
    return mCartographic;
  }

  /**
   * Returns read-only access to terrain cartographic runtime state.
   */
  const Cartographic& CWldTerrainRes::GetCartographic() const
  {
    return mCartographic;
  }

  /**
   * Returns mutable access to terrain skydome runtime state.
   */
  SkyDome& CWldTerrainRes::GetSkyDome()
  {
    return mSkyDome;
  }

  /**
   * Returns read-only access to terrain skydome runtime state.
   */
  const SkyDome& CWldTerrainRes::GetSkyDome() const
  {
    return mSkyDome;
  }

  /**
   * Sets the active topographic sample-count lane.
   */
  void CWldTerrainRes::SetTopographicSamples(
    const std::int32_t sampleCount
  )
  {
    mTopographicSamples = sampleCount;
  }

  /**
   * Returns the active topographic sample-count lane.
   */
  std::int32_t CWldTerrainRes::GetTopographicSamples() const
  {
    return mTopographicSamples;
  }

  /**
   * Writes one indexed hypsometric color lane.
   */
  void CWldTerrainRes::SetHypsometricColor(
    const std::int32_t colorIndex,
    const std::uint32_t colorValue
  )
  {
    mHypsometricColor[static_cast<std::size_t>(colorIndex)] = colorValue;
  }

  /**
   * Returns one indexed hypsometric color lane.
   */
  std::uint32_t CWldTerrainRes::GetHypsometricColor(
    const std::int32_t colorIndex
  ) const
  {
    return mHypsometricColor[static_cast<std::size_t>(colorIndex)];
  }

  /**
   * Sets the terrain imager elevation offset lane.
   */
  void CWldTerrainRes::SetImagerElevationOffset(
    const float elevationOffset
  )
  {
    mImagerElevationOffset = elevationOffset;
  }

  /**
   * Returns the terrain imager elevation offset lane.
   */
  float CWldTerrainRes::GetImagerElevationOffset() const
  {
    return mImagerElevationOffset;
  }

  /**
   * Returns the owned terrain wave-system object.
   */
  WaveSystem* CWldTerrainRes::GetWaveSystem()
  {
    return &mWaveSystem;
  }

  /**
   * Returns one retained shared texture handle for the terrain water map.
   */
  std::shared_ptr<ID3DTextureSheet> CWldTerrainRes::GetWaterMap() const
  {
    // Added in our engine implementation: the finer water map for rendering when
    // `ren_WaterHiRes` asks for one.
    if (const std::shared_ptr<CD3DDynamicTextureSheet> fine = WaterHiResSheet(*this); fine.get() != nullptr) {
      return std::static_pointer_cast<ID3DTextureSheet>(fine);
    }
    return std::static_pointer_cast<ID3DTextureSheet>(mWaterMapTexture);
  }

  /**
   * Returns half-resolution terrain water-map dimensions derived from current
   * heightfield extents.
   */
  moho::math::Vector2f CWldTerrainRes::GetWaterMapSize() const
  {
    const CHeightField* const field = mMap->mHeightField.get();
    const std::int32_t waterMapWidth = (field->width - 1) >> 1;
    const std::int32_t waterMapHeight = (field->height - 1) >> 1;
    return {static_cast<float>(waterMapWidth), static_cast<float>(waterMapHeight)};
  }

  /**
   * Forwards one camera/timestep update into terrain wave simulation.
   */
  void CWldTerrainRes::UpdateWaveSystem(
    const GeomCamera3& camera,
    const float elapsedSeconds,
    const std::int32_t tick
  )
  {
    mWaveSystem.Update(camera, elapsedSeconds, tick);
  }

  /**
   * Returns debug dirty-region bitmask storage.
   */
  scfa::BitArray2D* CWldTerrainRes::GetDebugDirtyTerrain()
  {
    return mDebugDirtyTerrain;
  }

  /**
   * Returns the debug dirty-rectangle list lane.
   */
  const TerrainDirtyRectList& CWldTerrainRes::GetDebugDirtyRects() const
  {
    return mDebugDirtyRects;
  }

  /**
   * Returns number of active normal-map tile handles.
   */
  std::int32_t CWldTerrainRes::GetNormalMapCount()
  {
    if (mNormalMap.begin() == nullptr) {
      return 0;
    }
    return static_cast<std::int32_t>(mNormalMap.size());
  }

  /**
   * dispatched by `CWldMap::MapNew`. Rebuilds every terrain-resource lane for a brand-new chart: replaces the owned
   * `STIMap`, reloads terrain types from Lua, refreshes the whole heightfield bound/error hierarchy.
   */
  bool CWldTerrainRes::Reset(
    const SChartSize chartSize,
    LuaPlus::LuaState* const state
  )
  {

    // The single stack-resident progress handle is zeroed at entry and reused
    // for both `InitNormalMap` and `EnterEditMode` - both `lea` the same frame
    // slot.
    CBackgroundTaskControl loadControl{};
    loadControl.mHandle = nullptr;

    DropPrebuiltNormalMap(this); // Added in our engine implementation: the map it was encoded from goes below
    DropEncodedHeights(this);

    // The device-resource lane is captured once up front and reused for every
    // texture allocation below.
    ID3DDeviceResources* const resources = D3D_GetDevice()->GetResources();

    // A fresh sim map for the requested chart replaces the previously owned
    // one, which is destroyed only after the swap.
    auto* const newMap =
      new STIMap(static_cast<std::uint32_t>(chartSize.mWidth), static_cast<std::uint32_t>(chartSize.mHeight));
    STIMap* const previousMap = mMap;
    mMap = newMap;
    delete previousMap;

    mMap->LoadTerrainTypes(state);

    // Refresh the full bound/error hierarchy. Both calls re-chase
    // `mMap->mHeightField` and pass an unbounded rectangle.
    scfa::Rect2i wholeField{};
    wholeField.x0 = 0;
    wholeField.z0 = 0;
    wholeField.x1 = 0x7FFFFFFF;
    wholeField.z1 = 0x7FFFFFFF;
    mMap->mHeightField.get()->UpdateBounds(wholeField);
    mMap->mHeightField.get()->UpdateError(wholeField);

    // Half-resolution debug dirty mask, swapped then freed.
    const std::int32_t halfWidth = chartSize.mWidth / 2;
    const std::int32_t halfHeight = chartSize.mHeight / 2;
    auto* const newDirtyTerrain =
      new scfa::BitArray2D(static_cast<unsigned int>(halfWidth), static_cast<unsigned int>(halfHeight));
    scfa::BitArray2D* const previousDirtyTerrain = mDebugDirtyTerrain;
    mDebugDirtyTerrain = newDirtyTerrain;
    delete previousDirtyTerrain;

    // Default sky/background art, each built as a transient `std::string` from
    // a literal + explicit length.
    SetBackground(fa::string("/textures/environment/defaultbackground.dds", 43u));
    SetSkycube(fa::string("/textures/environment/defaultskycube.dds", 40u));

    CWldTerrainRes::ClearEnvLookup();

    // Reinstate the single `<default>` environment entry. Note the texture
    // request passes the string literal directly, not the `std::string` that is
    // handed to the entry constructor.
    {
      const fa::string defaultEnvironmentName("/textures/environment/defaultenvcube.dds", 40u);
      const fa::string defaultEnvironmentKey("<default>", 9u);

      ID3DDeviceResources::TextureResourceHandle defaultEnvironmentTexture;
      resources->GetTexture(defaultEnvironmentTexture, "/textures/environment/defaultenvcube.dds", nullptr, true);

      const TerrainEnvironmentLookupEntry defaultEnvironment(defaultEnvironmentName, defaultEnvironmentTexture);
      mEnvLookup[defaultEnvironmentKey] = defaultEnvironment;
    }

    InitNormalMap(loadControl);
    SetStratumDefaults();

    // Stratum masks live at half chart resolution; both lanes are recomputed
    // from the arguments rather than reused.
    mStrata.mStratumMaskWidth = static_cast<std::uint32_t>(halfWidth);
    mStrata.mStratumMaskHeight = static_cast<std::uint32_t>(halfHeight);

    // Stratum mask 0 - the returned handle is assigned into the member, the
    // temporary released, and only then is the member cleared.
    {
      ID3DDeviceResources::DynamicTextureSheetHandle sheet;
      AdoptDynamicSheetAsStratumMask(
        mStrata.mStratumMask0, resources->NewDynamicTextureSheet(sheet, halfWidth, halfHeight, 2)
      );
    }
    ClearTexture(ShareAsDynamicSheet(mStrata.mStratumMask0));

    // Stratum mask 1 - sized from the lanes just written.
    {
      ID3DDeviceResources::DynamicTextureSheetHandle sheet;
      AdoptDynamicSheetAsStratumMask(
        mStrata.mStratumMask1,
        resources->NewDynamicTextureSheet(
          sheet, static_cast<int>(mStrata.mStratumMaskWidth), static_cast<int>(mStrata.mStratumMaskHeight), 2
        )
      );
    }
    ClearTexture(ShareAsDynamicSheet(mStrata.mStratumMask1));

    {
      ID3DDeviceResources::DynamicTextureSheetHandle sheet;
      mWaterMapTexture = resources->NewDynamicTextureSheet(sheet, halfWidth, halfHeight, 2);
    }
    ClearTexture(mWaterMapTexture);

    // The water masks are sized from the sheet the driver actually handed back,
    // not from the requested extent.
    moho::math::Vector3f waterMapDimensions{};
    mWaterMapTexture->GetDimensions(&waterMapDimensions);

    // Fixed lighting / sun / shadow / fog defaults.
    mLightingMultiplier = 1.5f;
    mSunDirection.x = 0.70700002f;
    mSunDirection.y = 0.70700002f;
    mSunDirection.z = 0.0f;
    mSunAmbience.x = 0.2f;
    mSunAmbience.y = 0.2f;
    mSunAmbience.z = 0.2f;
    mSunColor.x = 1.0f;
    mSunColor.y = 1.0f;
    mSunColor.z = 1.0f;
    mShadowFillColor.x = 0.69999999f;
    mShadowFillColor.y = 0.69999999f;
    mShadowFillColor.z = 0.75f;
    mSpecularColor.x = 0.0f;
    mSpecularColor.y = 0.0f;
    mSpecularColor.z = 0.0f;
    mSpecularColor.w = 0.0f;
    mBloom = 0.079999998f;
    mFogInfo.mColorR = 1.0f;
    mFogInfo.mColorG = 1.0f;
    mFogInfo.mColorB = 1.0f;
    mFogInfo.mStart = 0.0f;
    mFogInfo.mEnd = 1000.0f;

    SetWaterDefaults();
    CreateWaterMasks(static_cast<std::int32_t>(waterMapDimensions.x), static_cast<std::int32_t>(waterMapDimensions.y));

    // One edit-mode cycle republishes the freshly created dynamic textures into
    // the runtime instances the renderer samples.
    EnterEditMode(loadControl);
    ExitEditMode();

    // Swap in a decal manager bound to this terrain, then destroy the previous
    // one through its virtual destructor.
    CDecalManager* const newDecalManager = CDecalManager::Create(this);
    CDecalManager* const previousDecalManager = mDecalManager;
    mDecalManager = newDecalManager;
    delete previousDecalManager;

    // The sky dome is centred on the XZ midpoint of the fresh world bounds with a
    // zero Y origin, its radius being the XZ half- diagonal divided by cos(72
    // degrees), and its elevation taken from the map's water plane when water is
    // enabled (otherwise the terrain floor).
    const moho::math::AxisAlignedBox3f bounds = GetWorldBounds();
    const float centerZ = (bounds.Min.z + bounds.Max.z) * 0.5f;
    const float centerX = (bounds.Min.x + bounds.Max.x) * 0.5f;
    const float halfExtentZ = bounds.Max.z - centerZ;
    const float halfExtentX = bounds.Max.x - centerX;

    const double halfExtentZSquared = static_cast<double>(halfExtentZ) * static_cast<double>(halfExtentZ);
    const double halfExtentXSquared = static_cast<double>(halfExtentX) * static_cast<double>(halfExtentX);
    const float domeRadius =
      static_cast<float>(std::sqrt(halfExtentZSquared + halfExtentXSquared) / std::cos(0x1.41b2f6p+0));

    const STIMap* const map = mMap;
    const float domeElevation = map->mWaterEnabled != 0 ? map->mWaterElevation : bounds.Min.y;

    const moho::math::Vector3f domeOrigin{centerX, 0.0f, centerZ};
    mSkyDome.SetupHorizonAndCirrus(domeOrigin, domeElevation, domeRadius);

    return true;
  }

  /**
   * Returns world bounds computed from the terrain heightfield hierarchy.
   */
  moho::math::AxisAlignedBox3f CWldTerrainRes::GetWorldBounds() const
  {
    const CHeightField* const field = mMap->mHeightField.get();
    if (field == nullptr) {
      return moho::math::AxisAlignedBox3f{};
    }

    const CHeightFieldTier* const firstTier = field->mGrids.begin();
    const std::int32_t tierCount =
      firstTier != nullptr ? static_cast<std::int32_t>(field->mGrids.end() - firstTier) : 0;
    return BuildTerrainTierBoundsFromHeightfield(*field, tierCount, 0, 0);
  }

  /**
   * Returns terrain lighting multiplier.
   */
  float CWldTerrainRes::GetLightingMultiplier() const
  {
    return mLightingMultiplier;
  }

  /**
   * Sets terrain lighting multiplier.
   */
  void CWldTerrainRes::SetLightingMultiplier(
    const float& multiplier
  )
  {
    mLightingMultiplier = multiplier;
  }

  /**
   * Returns sun direction vector.
   */
  moho::math::Vector3f CWldTerrainRes::GetSunDirection() const
  {
    // Test aid (ren_SunTestElevation): a sun at a chosen height and compass heading, whatever the map says.
    if (ren_SunTestElevation > 0.0f) {
      const float elevation = ren_SunTestElevation * 0.0174532925f;
      const float azimuth = ren_SunTestAzimuth * 0.0174532925f;
      moho::math::Vector3f sun;
      sun.x = std::cos(elevation) * std::sin(azimuth);
      sun.y = std::sin(elevation);
      sun.z = std::cos(elevation) * std::cos(azimuth);
      return sun;
    }
    // Added in our engine implementation: the light of the hour while a day runs on this map (Environment.h).
    if (const environment::Sky* const sky = Environment::SkyNow(this)) {
      return Three(sky->light.direction);
    }
    return mSunDirection;
  }

  /**
   * Sets sun direction vector.
   */
  void CWldTerrainRes::SetSunDirection(
    const moho::math::Vector3f& direction
  )
  {
    mSunDirection = direction;
  }

  /**
   * Returns sun ambience vector.
   */
  moho::math::Vector3f CWldTerrainRes::GetSunAmbience() const
  {
    if (const environment::Sky* const sky = Environment::SkyNow(this)) {
      return Three(sky->light.ambience);
    }
    return mSunAmbience;
  }

  /**
   * Sets sun ambience vector.
   */
  void CWldTerrainRes::SetSunAmbience(
    const moho::math::Vector3f& ambience
  )
  {
    mSunAmbience = ambience;
  }

  /**
   * Returns terrain specular color vector.
   */
  Vector4f CWldTerrainRes::GetSpecularColor() const
  {
    if (const environment::Sky* const sky = Environment::SkyNow(this)) {
      // what shines by the sun shines as much less as the hour's light is weaker
      Vector4f specular = mSpecularColor;
      specular.x *= sky->strength;
      specular.y *= sky->strength;
      specular.z *= sky->strength;
      return specular;
    }
    return mSpecularColor;
  }

  /**
   * Sets terrain specular color vector.
   */
  void CWldTerrainRes::SetSpecularColor(
    const Vector4f& color
  )
  {
    mSpecularColor = color;
  }

  /**
   * Returns terrain bloom strength lane.
   */
  float CWldTerrainRes::GetBloom() const
  {
    return mBloom;
  }

  /**
   * Sets terrain bloom strength lane.
   */
  void CWldTerrainRes::SetBloom(
    const float bloom
  )
  {
    mBloom = bloom;
  }

  /**
   * Returns read-only terrain fog parameter block.
   */
  const SFogInfo& CWldTerrainRes::GetFogInfo() const
  {
    return mFogInfo;
  }

  /**
   * Updates primary terrain fog parameter lanes.
   */
  void CWldTerrainRes::SetFogInfo(
    const SFogInfo& fogInfo
  )
  {
    mFogInfo.mColorR = fogInfo.mColorR;
    mFogInfo.mColorG = fogInfo.mColorG;
    mFogInfo.mColorB = fogInfo.mColorB;
    mFogInfo.mStart = fogInfo.mStart;
    mFogInfo.mEnd = fogInfo.mEnd;
  }

  /**
   * Returns sun color vector.
   */
  moho::math::Vector3f CWldTerrainRes::GetSunColor() const
  {
    if (const environment::Sky* const sky = Environment::SkyNow(this)) {
      return Three(sky->light.colour);
    }
    return mSunColor;
  }

  /**
   * Sets sun color vector.
   */
  void CWldTerrainRes::SetSunColor(
    const moho::math::Vector3f& color
  )
  {
    mSunColor = color;
  }

  /**
   * Returns shadow-fill color vector.
   */
  moho::math::Vector3f CWldTerrainRes::GetShadowFillColor() const
  {
    if (const environment::Sky* const sky = Environment::SkyNow(this)) {
      return Three(sky->light.shadowFill);
    }
    return mShadowFillColor;
  }

  /**
   * Sets shadow-fill color vector.
   */
  void CWldTerrainRes::SetShadowFillColor(
    const moho::math::Vector3f& color
  )
  {
    mShadowFillColor = color;
  }

  /**
   * Toggles world-map water rendering/logic enabled flag.
   */
  void CWldTerrainRes::WaterEnabled(
    const bool enabled
  )
  {
    mMap->mWaterEnabled = static_cast<std::uint8_t>(enabled ? 1u : 0u);
  }

  /**
   * Sets world-map surface water elevation.
   */
  void CWldTerrainRes::SetWaterElevation(
    const float elevation
  )
  {
    mMap->mWaterElevation = elevation;
  }

  /**
   * Sets world-map deep-water threshold elevation.
   */
  void CWldTerrainRes::SetWaterElevationDeep(
    const float elevation
  )
  {
    mMap->mWaterElevationDeep = elevation;
  }

  /**
   * Sets world-map abyss-water threshold elevation.
   */
  void CWldTerrainRes::SetWaterElevationAbyss(
    const float elevation
  )
  {
    mMap->mWaterElevationAbyss = elevation;
  }

  /**
   * Copies one water-shader property block into terrain state.
   */
  void CWldTerrainRes::SetWaterShaderProperties(
    const CWaterShaderProperties& properties
  )
  {
    if (&properties != &mWaterShaderProperties) {
      mWaterShaderProperties.~CWaterShaderProperties();
      new (&mWaterShaderProperties) CWaterShaderProperties(properties);
    }
  }

  /**
   * Returns mutable pointer to the owned water-shader property block.
   */
  CWaterShaderProperties* CWldTerrainRes::GetWaterShaderProperties()
  {
    return &mWaterShaderProperties;
  }

  /**
   * Returns terrain water-foam mask buffer.
   */
  std::uint8_t* CWldTerrainRes::GetWaterFoam()
  {
    return mWaterFoam;
  }

  /**
   * Returns terrain water-flatness mask buffer.
   */
  std::uint8_t* CWldTerrainRes::GetWaterFlatness()
  {
    return mWaterFlatness;
  }

  /**
   * see the header -- the third water mask, alongside the foam
   * and flatness masks either side of it.
   */
  std::uint8_t* CWldTerrainRes::GetWaterDepthBias()
  {
    return mWaterDepthBias;
  }

  /**
   * Returns true when terrain-resource edit mode is enabled.
   */
  bool CWldTerrainRes::IsInEditMode() const
  {
    return mEditMode != 0;
  }

  /**
   * Enables terrain edit mode, prepares packed edit-word storage, clones
   * editable stratum/water textures, then rebuilds full water-map contents.
   */
  void CWldTerrainRes::EnterEditMode(
    CBackgroundTaskControl& loadControl
  )
  {
    (void)loadControl;

    mEditMode = 1;

    const CHeightField* const field = mMap->mHeightField.get();
    const std::int64_t cellCount =
      static_cast<std::int64_t>(field->width - 1) * static_cast<std::int64_t>(field->height - 1);
    const std::size_t wordCount = cellCount > 0 ? static_cast<std::size_t>(cellCount >> 2) : 0u;
    EnsureTerrainEditWordCount(mEditWordBuffer, wordCount, 0u);

    CloneStratumMaskForEdit(mStrata.mStratumMask0, false);
    CloneStratumMaskForEdit(mStrata.mStratumMask1, false);
    CloneTerrainDynamicTextureForEdit(mWaterMapTexture, false);

    scfa::Rect2i fullRect{
      static_cast<std::int32_t>(0x80000000u), static_cast<std::int32_t>(0x80000000u), 0x7FFFFFFF, 0x7FFFFFFF
    };
    UpdateWaterMap(fullRect);
  }

  /**
   * Flushes packed edit-word pixels into water-map texture, clears edit-mode
   * flag, and restores runtime texture instances.
   */
  void CWldTerrainRes::ExitEditMode()
  {

    UpdateTexture(mWaterMapTexture, mEditWordBuffer.begin);

    mEditMode = 0;
    if (mEditWordBuffer.begin != mEditWordBuffer.end) {
      mEditWordBuffer.end = mEditWordBuffer.begin;
    }

    CloneStratumMaskForEdit(mStrata.mStratumMask0, true);
    CloneStratumMaskForEdit(mStrata.mStratumMask1, true);
    CloneTerrainDynamicTextureForEdit(mWaterMapTexture, true);
  }

  /**
   * Returns terrain decal-manager lane.
   */
  IDecalManager* CWldTerrainRes::GetDecalManager()
  {
    return mDecalManager;
  }

  /**
   * Reallocates water foam/flatness/depth-bias mask lanes and initializes each
   * lane to binary default fill values (0x00/0xFF/0x7F).
   */
  void CWldTerrainRes::CreateWaterMasks(
    const std::int32_t width,
    const std::int32_t height
  )
  {
    const std::uint32_t maskSizeBytes = static_cast<std::uint32_t>(width * height);

    auto* const newWaterFoam = static_cast<std::uint8_t*>(::operator new(maskSizeBytes));
    std::uint8_t* const oldWaterFoam = mWaterFoam;
    mWaterFoam = newWaterFoam;
    ::operator delete[](oldWaterFoam);
    std::memset(mWaterFoam, 0, maskSizeBytes);

    auto* const newWaterFlatness = static_cast<std::uint8_t*>(::operator new(maskSizeBytes));
    std::uint8_t* const oldWaterFlatness = mWaterFlatness;
    mWaterFlatness = newWaterFlatness;
    ::operator delete[](oldWaterFlatness);
    std::memset(mWaterFlatness, 0xFF, maskSizeBytes);

    auto* const newWaterDepthBias = static_cast<std::uint8_t*>(::operator new(maskSizeBytes));
    std::uint8_t* const oldWaterDepthBias = mWaterDepthBias;
    mWaterDepthBias = newWaterDepthBias;
    ::operator delete[](oldWaterDepthBias);
    std::memset(mWaterDepthBias, 0x7F, maskSizeBytes);
  }

  /**
   * Rebuilds the full water-map texture area by forwarding sentinel bounds to
   * the rectangle lane.
   */
  void CWldTerrainRes::UpdateWaterMap()
  {
    scfa::Rect2i fullRect{};
    fullRect.x0 = static_cast<std::int32_t>(0x80000000u);
    fullRect.z0 = static_cast<std::int32_t>(0x80000000u);
    fullRect.x1 = 0x7FFFFFFF;
    fullRect.z1 = 0x7FFFFFFF;
    UpdateWaterMap(fullRect);
  }

  /**
   * Rebuilds one caller-provided rectangle of the water-map texture.
   */
  void CWldTerrainRes::UpdateWaterMap(
    const scfa::Rect2i& rect
  )
  {
    RebuildWaterMapRect(*this, rect);
  }

  /**
   * Rebuilds one caller-provided rectangle of the water-map texture while
   * preserving the original (unused) background-task-control signature lane.
   */
  void CWldTerrainRes::UpdateWaterMap(
    CBackgroundTaskControl& loadControl,
    const scfa::Rect2i& rect
  )
  {
    (void)loadControl;
    RebuildWaterMapRect(*this, rect);
  }

  /**
   * Computes normal-map tile dimensions/count, allocates one dynamic texture
   * per tile, then rebuilds full normal-map coverage.
   */
  void CWldTerrainRes::InitNormalMap(
    CBackgroundTaskControl& loadControl
  )
  {
    CHeightField* const field = mMap->mHeightField.get();

    const std::int32_t widthMinusOne = field->width - 1;
    const std::int32_t heightMinusOne = field->height - 1;

    const std::int32_t tileWidth = (widthMinusOne <= 2048) ? widthMinusOne : 2048;
    const std::int32_t tileHeight = (heightMinusOne <= 2048) ? heightMinusOne : 2048;

    mNormalMapWidth = tileWidth;
    mNormalMapHeight = tileHeight;

    if (tileWidth <= 0 || tileHeight <= 0 || widthMinusOne <= 0 || heightMinusOne <= 0) {
      mNormalMap.resize(0u, std::shared_ptr<CD3DDynamicTextureSheet>{});
      return;
    }

    const std::size_t tileCountX = static_cast<std::size_t>((tileWidth + widthMinusOne - 1) / tileWidth);
    const std::size_t tileCountY = static_cast<std::size_t>((tileHeight + heightMinusOne - 1) / tileHeight);
    const std::size_t tileCount = tileCountX * tileCountY;

    mNormalMap.resize(tileCount, std::shared_ptr<CD3DDynamicTextureSheet>{});

    moho::CD3DDevice* const device = moho::D3D_GetDevice();
    moho::ID3DDeviceResources* const resources = device != nullptr ? device->GetResources() : nullptr;

    for (std::size_t i = 0; i < tileCount; ++i) {
      std::shared_ptr<CD3DDynamicTextureSheet> texture{};
      if (resources != nullptr) {
        (void)resources->NewDynamicTextureSheet(texture, tileWidth, tileHeight, 12);
      }

      mNormalMap[i] = texture;
      if (mNormalMap[i].get() == nullptr) {
        throw scfa::gal::Error{};
      }
    }

    scfa::Rect2i fullRect{};
    fullRect.x0 = 0;
    fullRect.z0 = 0;
    fullRect.x1 = widthMinusOne;
    fullRect.z1 = heightMinusOne;
    UpdateNormalMap(loadControl, fullRect);
  }

  /**
   * Syncs queued dirty terrain rectangles from a source heightfield into the
   * active map field for camera-visible regions and updates dirty/error lanes.
   */
  void CWldTerrainRes::SyncTerrain(
    const CHeightField* const source
  )
  {
    RCamManager* const cameraManager = CAM_GetManager();
    CameraImpl* const camera = cameraManager != nullptr ? cameraManager->GetCamera("WorldCamera") : nullptr;
    if (camera == nullptr || camera->CameraGetTargetZoom() > ren_SyncTerrainLOD) {
      return;
    }

    CHeightField* const field = mMap->mHeightField.get();
    const moho::math::AxisAlignedBox3f cameraAabb = field->ConvexIntersection(camera->CameraGetView().solid2);

    scfa::Rect2i cameraRect{};
    cameraRect.x0 = static_cast<std::int32_t>(std::floor(cameraAabb.Min.x));
    cameraRect.z0 = static_cast<std::int32_t>(std::floor(cameraAabb.Min.z));
    cameraRect.x1 = static_cast<std::int32_t>(std::ceil(cameraAabb.Max.x));
    cameraRect.z1 = static_cast<std::int32_t>(std::ceil(cameraAabb.Max.z));

    UserArmy* const focusArmy = WLD_GetActiveSession()->GetFocusArmy();

    moho::TerrainDirtyRectList& dirtyList = mDebugDirtyRects;
    auto current = dirtyList.begin();
    auto kept = dirtyList.begin(); // Changed in our engine implementation: what stays is moved up, so the rest goes in
                                   // one step at the end

    bool syncedAnyRect = false;
    scfa::Rect2i syncedBounds{};

    while (current != dirtyList.end()) {
      const scfa::Rect2i dirtyRect = *current;

      if (
        ShouldSyncDirtyRectInCameraBounds(dirtyRect, cameraRect) && TerrainRectVisibleForFocusArmy(dirtyRect, focusArmy)
      ) {
        const std::int32_t sourceOffset = dirtyRect.x0 + dirtyRect.z0 * field->width;
        field->SetElevationRectRaw(dirtyRect, source->data + sourceOffset, field->width);

        mDebugDirtyTerrain->FillRect(
          dirtyRect.x0 / 2,
          dirtyRect.z0 / 2,
          (dirtyRect.x1 / 2) - (dirtyRect.x0 / 2),
          (dirtyRect.z1 / 2) - (dirtyRect.z0 / 2),
          false
        );

        field->UpdateBounds(dirtyRect);

        if (syncedAnyRect) {
          if (syncedBounds.x0 > dirtyRect.x0) {
            syncedBounds.x0 = dirtyRect.x0;
          }
          if (syncedBounds.x1 < dirtyRect.x1) {
            syncedBounds.x1 = dirtyRect.x1;
          }
          if (syncedBounds.z0 > dirtyRect.z0) {
            syncedBounds.z0 = dirtyRect.z0;
          }
          if (syncedBounds.z1 < dirtyRect.z1) {
            syncedBounds.z1 = dirtyRect.z1;
          }
        } else {
          syncedBounds = dirtyRect;
          syncedAnyRect = true;
        }

        ++current;
        continue;
      }

      *kept = dirtyRect;
      ++kept;
      ++current;
    }
    dirtyList.erase(kept, dirtyList.end());

    if (syncedAnyRect) {
      DropPrebuiltNormalMap(this);
      field->UpdateError(syncedBounds);
    }
  }

  /**
   * Rebuilds one caller-provided normal-map rectangle with a null progress lane.
   */
  void CWldTerrainRes::UpdateNormalMap(
    const scfa::Rect2i& rect
  )
  {
    CBackgroundTaskControl loadControl{};
    loadControl.mHandle = nullptr;
    UpdateNormalMap(loadControl, rect);
  }

  /**
   * Rebuilds one clipped normal-map rectangle across all normal-map tiles and
   * encodes each 4x4 block to DXT payload lanes.
   */
  void CWldTerrainRes::UpdateNormalMap(
    CBackgroundTaskControl& loadControl,
    const scfa::Rect2i& rect
  )
  {
    const std::int32_t tileWidth = mNormalMapWidth;
    const std::int32_t tileHeight = mNormalMapHeight;
    if (tileWidth <= 0 || tileHeight <= 0) {
      return;
    }

    CHeightField* const field = mMap->mHeightField.get();
    if (field == nullptr || field->width <= 1 || field->height <= 1) {
      return;
    }

    // Added in our engine implementation (ren_NormalMapOnLoader): a whole-map rebuild takes what
    // the loader encoded.
    PrebuiltNormalMap prebuilt{};
    if (rect.x0 <= 0 && rect.z0 <= 0 && rect.x1 >= field->width - 1 && rect.z1 >= field->height - 1) {
      prebuilt = TakePrebuiltNormalMap(this);
      if (
        prebuilt.blocksWide != AlignUpTo4(field->width - 1) / 4 ||
        prebuilt.blocksHigh != AlignUpTo4(field->height - 1) / 4
      ) {
        prebuilt = {};
      }
      // None, or the map changed since the loader encoded it (a map start that flattens building
      // skirts finalizes the terrain here): the same encoding, on this thread and a few helpers.
      if (prebuilt.words.empty() && NormalMapOnLoaderOn()) {
        const auto start = std::chrono::steady_clock::now();
        prebuilt = EncodeNormalMapInParallel(*field, loadControl);
        scfa::Logf(
          "Terrain: normal map encoded in %.2f s (whole map, in parallel)",
          std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count()
        );
      }
    }

    const std::size_t tileCount = mNormalMap.size();
    std::size_t tileIndex = 0u;

    for (std::int32_t tileZBase = 0; tileZBase < field->height - 1; tileZBase += tileHeight) {
      const std::int32_t tileZEnd = tileZBase + tileHeight;
      for (std::int32_t tileXBase = 0; tileXBase < field->width - 1; tileXBase += tileWidth, ++tileIndex) {
        if (tileIndex >= tileCount) {
          return;
        }

        const std::int32_t tileXEnd = tileXBase + tileWidth;

        std::int32_t clippedX0 = tileXBase;
        if (clippedX0 < rect.x0) {
          clippedX0 = rect.x0;
        }
        std::int32_t clippedX1 = tileXEnd;
        if (clippedX1 > rect.x1) {
          clippedX1 = rect.x1;
        }

        std::int32_t clippedZ0 = tileZBase;
        if (clippedZ0 < rect.z0) {
          clippedZ0 = rect.z0;
        }
        std::int32_t clippedZ1 = tileZEnd;
        if (clippedZ1 > rect.z1) {
          clippedZ1 = rect.z1;
        }

        if (clippedX0 >= clippedX1 || clippedZ0 >= clippedZ1) {
          continue;
        }

        std::shared_ptr<CD3DDynamicTextureSheet> texture = mNormalMap[tileIndex];
        CD3DDynamicTextureSheet* const sheet = texture.get();
        if (sheet == nullptr) {
          continue;
        }

        scfa::Rect2i lockRect{};
        lockRect.x0 = AlignDownTo4(clippedX0 - tileXBase);
        lockRect.z0 = AlignDownTo4(clippedZ0 - tileZBase);
        lockRect.x1 = AlignUpTo4(clippedX1 - tileXBase);
        lockRect.z1 = AlignUpTo4(clippedZ1 - tileZBase);

        std::uint32_t pitchBytes = 0;
        void* mappedBits = nullptr;
        if (!sheet->LockRect(reinterpret_cast<const RECT*>(&lockRect), &pitchBytes, &mappedBits)) {
          continue;
        }

        auto* blockRowBytes = static_cast<std::uint8_t*>(mappedBits);
        for (std::int32_t localZ = lockRect.z0; localZ < lockRect.z1; localZ += 4) {
          auto* blockOutput = reinterpret_cast<std::uint64_t*>(blockRowBytes);
          if (!prebuilt.words.empty()) {
            // Tile bases are multiples of 2048, so a tile's blocks sit on the map's block grid.
            const std::size_t sourceBlock = static_cast<std::size_t>((tileZBase + localZ) / 4) * prebuilt.blocksWide +
              static_cast<std::size_t>((tileXBase + lockRect.x0) / 4);
            std::memcpy(
              blockOutput,
              prebuilt.words.data() + sourceBlock * 2u,
              static_cast<std::size_t>((lockRect.x1 - lockRect.x0) / 4) * 2u * sizeof(std::uint64_t)
            );
          } else {
            for (std::int32_t localX = lockRect.x0; localX < lockRect.x1; localX += 4) {
              EncodeNormalBlock(*field, tileXBase + localX, tileZBase + localZ, blockOutput);
              blockOutput += 2;

              TickLoadingProgress(loadControl);
            }
          }

          blockRowBytes += pitchBytes;
        }

        (void)sheet->Unlock();
      }
    }
    RememberEncodedHeights(this, *field, rect); // Added in our engine implementation (ren_NormalMapDiff)
  }

  /**
   * For one terrain map-change rectangle, updates normal-map content, appends the rect into the debug dirty-rect list,
   * and marks the half-resolution dirty area in the debug terrain bit-array.
   */
  void CWldTerrainRes::NotifyMapChange(
    const scfa::Rect2i& rect
  )
  {
    if (!GetBool()) {
      // The map just changed, so what the loader encoded no longer holds.
      DropPrebuiltNormalMap(this);
      if (Finalize()) {
        return;
      }
    }

    // Added in our engine implementation (ren_NormalMapDiff): the whole map again after it was finished (a replay
    // seek) is encoded only where its heights changed since the last encode.
    std::vector<scfa::Rect2i> parts;
    CHeightField* const field = mMap != nullptr ? mMap->mHeightField.get() : nullptr;
    const bool whole =
      field != nullptr && rect.x0 <= 0 && rect.z0 <= 0 && rect.x1 >= field->width - 1 && rect.z1 >= field->height - 1;
    if (whole && ChangedSinceEncoded(this, *field, parts)) {
      for (const scfa::Rect2i& part : parts) {
        UpdateNormalMap(part);
      }
      scfa::Logf("Terrain: normal map encoded again in %zu changed part(s) of the map", parts.size());
    } else {
      UpdateNormalMap(rect);
    }

    mDebugDirtyRects.push_back(rect);

    const std::int32_t halfX0 = FloorHalfCoordinate(rect.x0);
    const std::int32_t halfX1 = CeilHalfCoordinate(rect.x1);
    const std::int32_t halfZ0 = FloorHalfCoordinate(rect.z0);
    const std::int32_t halfZ1 = CeilHalfCoordinate(rect.z1);

    mDebugDirtyTerrain->FillRect(halfX0, halfZ0, halfX1 - halfX0, halfZ1 - halfZ0, true);
  }

  void CWldTerrainRes::NotifyMapChanges(
    const scfa::Rect2i* const rects,
    const std::size_t count
  )
  {
    // Until the terrain is finalized, each change goes the original way (the first one finalizes).
    std::size_t next = 0;
    while (next < count && !GetBool()) {
      NotifyMapChange(rects[next]);
      ++next;
    }
    if (count - next < 2u) {
      for (; next < count; ++next) {
        NotifyMapChange(rects[next]);
      }
      return;
    }

    // A whole-map rectangle keeps UpdateNormalMap's own path, which can take the loader's encoding.
    const CHeightField* const field = mMap->mHeightField.get();
    std::vector<scfa::Rect2i> batch;
    batch.reserve(count - next);
    for (std::size_t i = next; i < count; ++i) {
      const scfa::Rect2i& rect = rects[i];
      if (
        field != nullptr && rect.x0 <= 0 && rect.z0 <= 0 && rect.x1 >= field->width - 1 && rect.z1 >= field->height - 1
      ) {
        UpdateNormalMap(rect);
      } else {
        batch.push_back(rect);
      }
    }
    UpdateNormalMapRects(batch.data(), batch.size());

    for (std::size_t i = next; i < count; ++i) {
      const scfa::Rect2i& rect = rects[i];
      mDebugDirtyRects.push_back(rect);
      const std::int32_t halfX0 = FloorHalfCoordinate(rect.x0);
      const std::int32_t halfX1 = CeilHalfCoordinate(rect.x1);
      const std::int32_t halfZ0 = FloorHalfCoordinate(rect.z0);
      const std::int32_t halfZ1 = CeilHalfCoordinate(rect.z1);
      mDebugDirtyTerrain->FillRect(halfX0, halfZ0, halfX1 - halfX0, halfZ1 - halfZ0, true);
    }
  }

  void CWldTerrainRes::UpdateNormalMapRects(
    const scfa::Rect2i* const rects,
    const std::size_t count
  )
  {
    const std::int32_t tileWidth = mNormalMapWidth;
    const std::int32_t tileHeight = mNormalMapHeight;
    CHeightField* const field = mMap->mHeightField.get();
    if (
      count == 0u || tileWidth <= 0 || tileHeight <= 0 || field == nullptr || field->width <= 1 || field->height <= 1
    ) {
      return;
    }

    // As UpdateNormalMap: the same tiles, clips and 4x4 alignment, per rectangle.
    std::vector<scfa::Rect2i> local; // a tile's rectangles, in its own block-aligned coordinates
    const std::size_t tileCount = mNormalMap.size();
    std::size_t tileIndex = 0u;
    for (std::int32_t tileZBase = 0; tileZBase < field->height - 1; tileZBase += tileHeight) {
      const std::int32_t tileZEnd = tileZBase + tileHeight;
      for (std::int32_t tileXBase = 0; tileXBase < field->width - 1; tileXBase += tileWidth, ++tileIndex) {
        if (tileIndex >= tileCount) {
          return;
        }
        const std::int32_t tileXEnd = tileXBase + tileWidth;

        local.clear();
        scfa::Rect2i lockRect{};
        for (std::size_t i = 0; i < count; ++i) {
          const scfa::Rect2i& rect = rects[i];
          const std::int32_t clippedX0 = std::max(tileXBase, rect.x0);
          const std::int32_t clippedX1 = std::min(tileXEnd, rect.x1);
          const std::int32_t clippedZ0 = std::max(tileZBase, rect.z0);
          const std::int32_t clippedZ1 = std::min(tileZEnd, rect.z1);
          if (clippedX0 >= clippedX1 || clippedZ0 >= clippedZ1) {
            continue;
          }
          scfa::Rect2i blocks{};
          blocks.x0 = AlignDownTo4(clippedX0 - tileXBase);
          blocks.z0 = AlignDownTo4(clippedZ0 - tileZBase);
          blocks.x1 = AlignUpTo4(clippedX1 - tileXBase);
          blocks.z1 = AlignUpTo4(clippedZ1 - tileZBase);
          if (local.empty()) {
            lockRect = blocks;
          } else {
            lockRect.x0 = std::min(lockRect.x0, blocks.x0);
            lockRect.z0 = std::min(lockRect.z0, blocks.z0);
            lockRect.x1 = std::max(lockRect.x1, blocks.x1);
            lockRect.z1 = std::max(lockRect.z1, blocks.z1);
          }
          local.push_back(blocks);
        }
        if (local.empty()) {
          continue;
        }

        std::shared_ptr<CD3DDynamicTextureSheet> texture = mNormalMap[tileIndex];
        CD3DDynamicTextureSheet* const sheet = texture.get();
        if (sheet == nullptr) {
          continue;
        }
        std::uint32_t pitchBytes = 0;
        void* mappedBits = nullptr;
        if (!sheet->LockRect(reinterpret_cast<const RECT*>(&lockRect), &pitchBytes, &mappedBits)) {
          continue;
        }
        auto* const lockBase = static_cast<std::uint8_t*>(mappedBits);
        for (const scfa::Rect2i& blocks : local) {
          for (std::int32_t localZ = blocks.z0; localZ < blocks.z1; localZ += 4) {
            auto* blockOutput = reinterpret_cast<std::uint64_t*>(
                                  lockBase + static_cast<std::size_t>((localZ - lockRect.z0) / 4) * pitchBytes
                                ) +
              static_cast<std::size_t>((blocks.x0 - lockRect.x0) / 4) * 2u;
            for (std::int32_t localX = blocks.x0; localX < blocks.x1; localX += 4) {
              EncodeNormalBlock(*field, tileXBase + localX, tileZBase + localZ, blockOutput);
              blockOutput += 2;
            }
          }
        }
        (void)sheet->Unlock();
      }
    }
    for (std::size_t i = 0; i < count; ++i) {
      RememberEncodedHeights(this, *field, rects[i]); // Added in our engine implementation (ren_NormalMapDiff)
    }
  }

  /**
   * Locks one dynamic texture sheet and copies packed RGBA source rows into
   * each destination pitch row before unlocking.
   */
  void CWldTerrainRes::UpdateTexture(
    std::shared_ptr<CD3DDynamicTextureSheet> textureSheet,
    const std::uint32_t* const sourcePixels
  )
  {
    CD3DDynamicTextureSheet* const sheet = textureSheet.get();
    if (sheet == nullptr || sourcePixels == nullptr) {
      return;
    }

    moho::math::Vector3f dimensions{};
    (void)sheet->GetDimensions(&dimensions);

    const std::int32_t height = static_cast<std::int32_t>(dimensions.y);
    const std::size_t bytesPerRow =
      sizeof(std::uint32_t) * static_cast<std::size_t>(static_cast<std::int32_t>(dimensions.x));

    std::uint32_t pitchBytes = 0;
    void* mappedBits = nullptr;
    if (!sheet->Lock(&pitchBytes, &mappedBits)) {
      return;
    }

    auto* destinationRow = static_cast<std::uint8_t*>(mappedBits);
    const auto* sourceRow = reinterpret_cast<const std::uint8_t*>(sourcePixels);

    for (std::int32_t row = 0; row < height; ++row) {
      // Raw GPU upload: pixel row blob into the pitched locked surface.
      std::copy_n(
        reinterpret_cast<const std::uint32_t*>(sourceRow),
        bytesPerRow / sizeof(std::uint32_t),
        reinterpret_cast<std::uint32_t*>(destinationRow)
      );
      destinationRow += pitchBytes;
      sourceRow += bytesPerRow;
    }

    (void)sheet->Unlock();
  }

  /**
   * Clears one lockable texture-sheet payload to zero over every mapped row.
   */
  void CWldTerrainRes::ClearTexture(
    std::shared_ptr<CD3DDynamicTextureSheet> textureSheet
  )
  {
    CD3DDynamicTextureSheet* const sheet = textureSheet.get();
    if (sheet == nullptr) {
      return;
    }

    std::uint32_t pitchBytes = 0;
    void* mappedBits = nullptr;
    if (!sheet->Lock(&pitchBytes, &mappedBits)) {
      return;
    }

    moho::math::Vector3f dimensions{};
    (void)sheet->GetDimensions(&dimensions);
    const std::int32_t height = static_cast<std::int32_t>(dimensions.y);

    auto* rowBytes = static_cast<std::uint8_t*>(mappedBits);
    for (std::int32_t row = 0; row < height; ++row) {
      std::memset(rowBytes, 0, pitchBytes);
      rowBytes += pitchBytes;
    }

    (void)sheet->Unlock();
  }

  /**
   * Updates one channel lane in a locked terrain RGBA texture from
   * caller-supplied byte-mask rows over `[rowStart,rowEnd) x [columnStart,columnEnd)`.
   */
  void CWldTerrainRes::UpdateTextureChannel(
    const std::int32_t rowStart,
    const std::int32_t columnEnd,
    std::shared_ptr<CD3DDynamicTextureSheet> textureSheet,
    const std::int32_t columnStart,
    const std::int32_t rowEnd,
    const std::uint32_t channelMask,
    const std::uint32_t channelShift,
    const std::uint8_t* const sourceMask
  )
  {
    CD3DDynamicTextureSheet* const sheet = textureSheet.get();
    if (sheet == nullptr) {
      return;
    }

    moho::math::Vector3f dimensions{};
    (void)sheet->GetDimensions(&dimensions);
    const std::int32_t textureWidth = static_cast<std::int32_t>(dimensions.x);

    std::uint32_t pitchBytes = 0;
    void* mappedBits = nullptr;
    if (!sheet->Lock(&pitchBytes, &mappedBits)) {
      return;
    }

    const std::int32_t pitchTexels = static_cast<std::int32_t>(pitchBytes >> 2u);
    auto* const destinationPixels = static_cast<std::uint32_t*>(mappedBits);

    if (rowStart < rowEnd) {
      const std::uint8_t* sourceRow = sourceMask + (rowStart * textureWidth);
      for (std::int32_t row = rowStart; row < rowEnd; ++row) {
        if (columnStart < columnEnd) {
          for (std::int32_t column = columnStart; column < columnEnd; ++column) {
            std::uint32_t* const destinationPixel = &destinationPixels[column + (pitchTexels * row)];
            const std::uint32_t channelValue = static_cast<std::uint32_t>(sourceRow[column]) << channelShift;
            *destinationPixel = (*destinationPixel & channelMask) | channelValue;
          }
        }
        sourceRow += textureWidth;
      }
    }

    (void)sheet->Unlock();
  }

  /**
   * Locks one packed RGBA texture, extracts one caller-selected channel lane
   * from each texel, writes unpacked bytes row-by-row, then unlocks.
   */
  void CWldTerrainRes::GetTextureChannel(
    std::shared_ptr<CD3DDynamicTextureSheet> textureSheet,
    const std::uint32_t channelMask,
    const std::uint32_t channelShift,
    std::uint8_t* const outChannelData
  )
  {
    CD3DDynamicTextureSheet* const sheet = textureSheet.get();

    moho::math::Vector3f dimensions{};
    (void)sheet->GetDimensions(&dimensions);
    const std::int32_t width = static_cast<std::int32_t>(dimensions.x);
    const std::int32_t height = static_cast<std::int32_t>(dimensions.y);

    std::uint32_t pitchBytes = 0;
    void* mappedBits = nullptr;
    if (sheet->Lock(&pitchBytes, &mappedBits)) {
      const std::int32_t pitchTexels = static_cast<std::int32_t>(pitchBytes >> 2u);
      const std::uint8_t* sourceRow = static_cast<const std::uint8_t*>(mappedBits);
      std::uint8_t* destinationRow = outChannelData;

      if (height > 0) {
        const std::uint32_t sourceRowBytes = static_cast<std::uint32_t>(pitchTexels) * sizeof(std::uint32_t);
        for (std::int32_t row = 0; row < height; ++row) {
          if (width > 0) {
            auto* sourcePixel = reinterpret_cast<const std::uint32_t*>(sourceRow);
            for (std::int32_t column = 0; column < width; ++column) {
              const std::uint32_t channelValue = (sourcePixel[column] & channelMask) >> channelShift;
              destinationRow[column] = static_cast<std::uint8_t>(channelValue);
            }
          }

          sourceRow += sourceRowBytes;
          destinationRow += width;
        }
      }

      (void)sheet->Unlock();
    }
  }

  /**
   * Selects one packed channel lane from stratum texture 0/1 and forwards one
   * byte-mask rectangle update through `UpdateTextureChannel`.
   */
  void CWldTerrainRes::UpdateStratumMask(
    const std::int32_t stratumIndex,
    const std::uint8_t* const sourceMask,
    const std::int32_t columnStart,
    const std::int32_t rowStart,
    const std::int32_t columnEnd,
    const std::int32_t rowEnd
  )
  {
    static constexpr std::uint32_t kChannelMask[4] = {
      0xFF00FFFFu,
      0xFFFF00FFu,
      0xFFFFFF00u,
      0x00FFFFFFu,
    };
    static constexpr std::uint32_t kChannelShift[4] = {16u, 8u, 0u, 24u};

    const std::int32_t channel = static_cast<std::int32_t>(static_cast<std::uint32_t>(stratumIndex) & 3u);

    const std::shared_ptr<CD3DDynamicTextureSheet> targetTexture = ((stratumIndex / 4) != 0)
      ? ShareAsDynamicSheet(mStrata.mStratumMask1)
      : ShareAsDynamicSheet(mStrata.mStratumMask0);

    UpdateTextureChannel(
      rowStart, columnEnd, targetTexture, columnStart, rowEnd, kChannelMask[channel], kChannelShift[channel], sourceMask
    );
  }

  /**
   * see the header -- the whole-mask form of the overload above.
   */
  void CWldTerrainRes::UpdateStratumMask(
    const std::int32_t stratumIndex,
    const std::uint8_t* const sourceMask
  )
  {
    UpdateStratumMask(stratumIndex, sourceMask, 0, 0, mStrata.mStratumMaskWidth, mStrata.mStratumMaskHeight);
  }

  /**
   * Selects one stratum-mask texture/channel lane and forwards unpacking to
   * `GetTextureChannel`.
   */
  void CWldTerrainRes::GetStratumMask(
    const std::int32_t stratumIndex,
    std::uint8_t* const outMask
  )
  {
    // The channel itself, not UpdateStratumMask's keep-the-others masks: with
    // those every read came back 0.
    static constexpr std::uint32_t kChannelMask[4] = {
      0x00FF0000u,
      0x0000FF00u,
      0x000000FFu,
      0xFF000000u,
    };
    static constexpr std::uint32_t kChannelShift[4] = {16u, 8u, 0u, 24u};

    const std::int32_t channel = static_cast<std::int32_t>(static_cast<std::uint32_t>(stratumIndex) & 3u);
    const std::shared_ptr<CD3DDynamicTextureSheet> sourceTexture = ((stratumIndex / 4) != 0)
      ? ShareAsDynamicSheet(mStrata.mStratumMask1)
      : ShareAsDynamicSheet(mStrata.mStratumMask0);

    GetTextureChannel(sourceTexture, kChannelMask[channel], kChannelShift[channel], outMask);
  }

  /**
   * Builds shader-ready UV scale/offset lanes and texture ownership for one
   * normal-map tile index.
   */
  SNormalMapInfo CWldTerrainRes::GetNormalMapInfo(
    const std::int32_t index
  ) const
  {
    SNormalMapInfo outInfo{};

    const std::int32_t mapWidthMinusOne = mMap->mHeightField->width - 1;
    const std::int32_t mapHeightMinusOne = mMap->mHeightField->height - 1;

    const std::int32_t normalMapTilesPerRow = static_cast<std::int32_t>(
      static_cast<std::uint32_t>(mapWidthMinusOne) / static_cast<std::uint32_t>(mNormalMapWidth)
    );

    const std::int32_t tileIndexX = index % normalMapTilesPerRow;
    const std::int32_t tileIndexY = index / normalMapTilesPerRow;

    outInfo.mTileOriginX = static_cast<float>(mNormalMapWidth) * static_cast<float>(tileIndexX);
    outInfo.mTileOriginY = static_cast<float>(mNormalMapHeight) * static_cast<float>(tileIndexY);
    outInfo.mTexture = mNormalMap[index];

    outInfo.mXResolution =
      static_cast<float>(static_cast<double>(static_cast<std::uint32_t>(mapWidthMinusOne)) / mNormalMapWidth);
    outInfo.mYResolution =
      static_cast<float>(static_cast<double>(static_cast<std::uint32_t>(mapHeightMinusOne)) / mNormalMapHeight);

    outInfo.mScaleBiasX = 0.0f;
    outInfo.mScaleBiasY = 1.0f;
    outInfo.mOffsetScaleX = (-0.0f - outInfo.mTileOriginX) / static_cast<float>(mNormalMapWidth);
    outInfo.mOffsetScaleY = (-0.0f - outInfo.mTileOriginY) / static_cast<float>(mNormalMapHeight);
    outInfo.mOffsetScaleZ = 0.0f;
    outInfo.mOffsetScaleW = 0.0f;
    outInfo.mWidth = static_cast<float>(mNormalMapWidth);
    outInfo.mHeight = static_cast<float>(mNormalMapHeight);
    return outInfo;
  }

  /**
   * Reinitializes terrain water-shader parameters to their default property payload by constructing one default
   * property block and replacing the currently owned instance.
   */
  void CWldTerrainRes::SetWaterDefaults()
  {
    CWaterShaderProperties defaults{};
    SetWaterShaderProperties(defaults);
  }

  /**
   * Returns mutable access to the owned terrain stratum-material set.
   */
  StratumMaterial& CWldTerrainRes::GetStratumMaterial()
  {
    return mStrata;
  }

  /**
   * Replaces current terrain strata with default descriptors, then reapplies
   * map-size scaling to each configured layer.
   */
  void CWldTerrainRes::SetStratumDefaults()
  {
    mStrata = StratumMaterial{};
    mStrata.SetSizeTo(this);
  }

  /**
   * Writes the whole terrain payload of a `.scmap`, mirroring the read order of `IWldTerrainRes::Load`: format version,
   * heightfield extents/scale/samples, the resolved composite-shader flag plus shader/background/skycube names.
   */
  bool CWldTerrainRes::Save(
    scfa::BinaryWriter& writer
  )
  {
    STIMap& map = *mMap;
    const CHeightField& heightField = *map.mHeightField.get();

    // Version, cell extents (samples - 1), the fixed 1/128 sample scale, then
    // the raw 16-bit height grid.
    writer.Write(kTerrainSaveVersion);
    writer.Write(heightField.width - 1);
    writer.Write(heightField.height - 1);
    writer.Write(kTerrainHeightSampleScale);
    writer.Write(
      heightField.data,
      static_cast<std::size_t>(heightField.width) * static_cast<std::size_t>(heightField.height) * sizeof(std::uint16_t)
    );

    // Latch the shader's composite capability before persisting it.
    ResolveTerrainCompositeShaderUsage(mStrata);
    writer.Write(mStrata.byte1);
    writer.WriteString(mStrata.mShaderName);
    writer.WriteString(mBackgroundFile);
    writer.WriteString(mSkycubeFile);

    // Entry count, then key/environment-name pairs in in-order tree traversal.
    writer.Write(static_cast<std::uint32_t>(mEnvLookup.size()));
    for (const auto& [key, value] : mEnvLookup) {
      writer.WriteString(key);
      writer.WriteString(value.mEnvironmentName);
    }

    writer.Write(mLightingMultiplier);

    writer.Write(mSunDirection.x);
    writer.Write(mSunDirection.y);
    writer.Write(mSunDirection.z);

    writer.Write(mSunAmbience.x);
    writer.Write(mSunAmbience.y);
    writer.Write(mSunAmbience.z);

    writer.Write(mSunColor.x);
    writer.Write(mSunColor.y);
    writer.Write(mSunColor.z);

    writer.Write(mShadowFillColor.x);
    writer.Write(mShadowFillColor.y);
    writer.Write(mShadowFillColor.z);

    writer.Write(mSpecularColor.x);
    writer.Write(mSpecularColor.y);
    writer.Write(mSpecularColor.z);
    writer.Write(mSpecularColor.w);

    writer.Write(mBloom);

    writer.Write(mFogStartDistance);
    writer.Write(mFogCutoffDistance);
    writer.Write(mFogMinClamp);
    writer.Write(mFogMaxClamp);
    writer.Write(mFogCurveExponent);

    // The three water planes fall back to the -10000 sentinel whenever the map
    // has water disabled.
    writer.Write(map.mWaterEnabled);
    writer.Write(map.mWaterEnabled != 0 ? map.mWaterElevation : kNoWaterElevationSentinel);
    writer.Write(map.mWaterEnabled != 0 ? map.mWaterElevationDeep : kNoWaterElevationSentinel);
    writer.Write(map.mWaterEnabled != 0 ? map.mWaterElevationAbyss : kNoWaterElevationSentinel);

    mWaterShaderProperties.Save(writer);
    mWaveSystem.Save(writer);

    writer.Write(mTopographicSamples);
    writer.Write(mHypsometricColor[0]);
    writer.Write(mHypsometricColor[1]);
    writer.Write(mHypsometricColor[2]);
    writer.Write(mHypsometricColor[3]);
    writer.Write(mHypsometricColor[4]);
    writer.Write(mImagerElevationOffset);

    SaveTexturing(writer);

    // Normal-map tile grid, then one archived sheet per tile.
    writer.Write(mNormalMapWidth);
    writer.Write(mNormalMapHeight);

    const moho::TerrainNormalMapHandleArray& normalMap = mNormalMap;
    const std::int32_t normalMapSheetCount = static_cast<std::int32_t>(normalMap.size());
    writer.Write(normalMapSheetCount);
    for (std::int32_t sheetIndex = 0; sheetIndex < normalMapSheetCount; ++sheetIndex) {
      SaveTerrainSheetToArchive(writer, normalMap[sheetIndex], kTerrainRawSheetFormat);
    }

    SaveTerrainSheetToArchive(writer, mStrata.mStratumMask0, kTerrainMaskSheetFormat);
    SaveTerrainSheetToArchive(writer, mStrata.mStratumMask1, kTerrainMaskSheetFormat);

    // The water map is stored as a one-element sheet array. A map that wasn't drawn yet still has the one of its file.
    const std::shared_ptr<ID3DTextureSheet> waterMap = mLoadedWaterMap ? mLoadedWaterMap : mWaterMapTexture;
    constexpr std::int32_t kWaterMapSheetCount = 1;
    writer.Write(kWaterMapSheetCount);
    SaveTerrainSheetToArchive(writer, waterMap, kTerrainRawSheetFormat);

    // The three per-texel water byte planes have half the map's resolution, as Load reads them. The water map of a file
    // can have another size, which it keeps until the map is drawn.
    const moho::math::Vector2f waterMapSize = GetWaterMapSize();
    const std::size_t waterPlaneBytes =
      static_cast<std::size_t>(static_cast<std::int32_t>(waterMapSize.x * waterMapSize.y));

    writer.Write(mWaterFoam, waterPlaneBytes);
    writer.Write(mWaterFlatness, waterPlaneBytes);
    writer.Write(mWaterDepthBias, waterPlaneBytes);

    const TerrainTypeGrid& terrainTypeGrid = map.mTerrainType;
    writer.Write(
      terrainTypeGrid.data,
      static_cast<std::size_t>(terrainTypeGrid.width) * static_cast<std::size_t>(terrainTypeGrid.height)
    );

    mSkyDome.Save(writer);
    mCartographic.WriteDecals(writer);
    return true;
  }

  /**
   * Serializes stratum-layer texture path/size lanes in save-order, then
   * delegates decal-manager persistence.
   */
  void CWldTerrainRes::SaveTexturing(
    scfa::BinaryWriter& writer
  )
  {
    const StratumMaterial& strata = mStrata;

    SaveStratumLayer(writer, strata.mLowerAlbedoTexture);
    SaveStratumLayer(writer, strata.mStratum0AlbedoTexture);
    SaveStratumLayer(writer, strata.mStratum1AlbedoTexture);
    SaveStratumLayer(writer, strata.mStratum2AlbedoTexture);
    SaveStratumLayer(writer, strata.mStratum3AlbedoTexture);
    SaveStratumLayer(writer, strata.mStratum4AlbedoTexture);
    SaveStratumLayer(writer, strata.mStratum5AlbedoTexture);
    SaveStratumLayer(writer, strata.mStratum6AlbedoTexture);
    SaveStratumLayer(writer, strata.mStratum7AlbedoTexture);
    SaveStratumLayer(writer, strata.mUpperAlbedoTexture);
    SaveStratumLayer(writer, strata.mLowerNormalTexture);
    SaveStratumLayer(writer, strata.mStratum0NormalTexture);
    SaveStratumLayer(writer, strata.mStratum1NormalTexture);
    SaveStratumLayer(writer, strata.mStratum2NormalTexture);
    SaveStratumLayer(writer, strata.mStratum3NormalTexture);
    SaveStratumLayer(writer, strata.mStratum4NormalTexture);
    SaveStratumLayer(writer, strata.mStratum5NormalTexture);
    SaveStratumLayer(writer, strata.mStratum6NormalTexture);
    SaveStratumLayer(writer, strata.mStratum7NormalTexture);

    mDecalManager->Save(writer);
  }

  /**
   * Deserializes one terrain stratum layer descriptor: reads a NUL-terminated string from the stream into a temporary,
   * assigns it into the layer's path (outLayer.mPath).
   */
  void CWldTerrainRes::LoadLayer(
    CStratumMaterial& outLayer,
    scfa::BinaryReader& reader
  )
  {
    // Binary reads the string into a temporary, then assign()s the full range
    // into outLayer.mPath; the temporary is destroyed inline. RAII on `scratch`
    // reproduces that exactly.
    fa::string scratch;
    reader.ReadString(&scratch);
    outLayer.mPath.assign(scratch, 0u, 0xFFFFFFFFu);

    reader.ReadExact(outLayer.mSize);
  }

  /**
   * Loads the terrain strata/texturing state from the map stream. For map versions >= 54 it delegates to LoadLayer for
   * each of the twenty stratum layers (albedo-first / normal-second).
   */
  void CWldTerrainRes::LoadTexturing(
    scfa::BinaryReader& reader,
    const std::uint32_t version
  )
  {
    StratumMaterial& strata = mStrata;

    if (version < 54) {
      // Legacy flat texturing layout.
      fa::string scratch;

      // Discarded shader-name string and a discarded 4-byte lane.
      reader.ReadString(&scratch);
      {
        std::uint32_t discardedLane = 0;
        reader.ReadExact(discardedLane);
      }

      // Lower + Lower-normal paths, then their sizes.
      reader.ReadString(&scratch);
      strata.mLowerAlbedoTexture.mPath.assign(scratch, 0u, 0xFFFFFFFFu);
      reader.ReadString(&scratch);
      strata.mLowerNormalTexture.mPath.assign(scratch, 0u, 0xFFFFFFFFu);
      reader.ReadExact(strata.mLowerAlbedoTexture.mSize);
      reader.ReadExact(strata.mLowerNormalTexture.mSize);

      // Stratum 0 albedo/normal paths, then sizes.
      reader.ReadString(&scratch);
      strata.mStratum0AlbedoTexture.mPath.assign(scratch, 0u, 0xFFFFFFFFu);
      reader.ReadString(&scratch);
      strata.mStratum0NormalTexture.mPath.assign(scratch, 0u, 0xFFFFFFFFu);
      reader.ReadExact(strata.mStratum0AlbedoTexture.mSize);
      reader.ReadExact(strata.mStratum0NormalTexture.mSize);

      // Stratum 1 albedo/normal paths, then sizes.
      reader.ReadString(&scratch);
      strata.mStratum1AlbedoTexture.mPath.assign(scratch, 0u, 0xFFFFFFFFu);
      reader.ReadString(&scratch);
      strata.mStratum1NormalTexture.mPath.assign(scratch, 0u, 0xFFFFFFFFu);
      reader.ReadExact(strata.mStratum1AlbedoTexture.mSize);
      reader.ReadExact(strata.mStratum1NormalTexture.mSize);

      // Stratum 2 albedo/normal paths, then sizes.
      reader.ReadString(&scratch);
      strata.mStratum2AlbedoTexture.mPath.assign(scratch, 0u, 0xFFFFFFFFu);
      reader.ReadString(&scratch);
      strata.mStratum2NormalTexture.mPath.assign(scratch, 0u, 0xFFFFFFFFu);
      reader.ReadExact(strata.mStratum2AlbedoTexture.mSize);
      reader.ReadExact(strata.mStratum2NormalTexture.mSize);

      // Stratum 3 albedo/normal paths, then sizes.
      reader.ReadString(&scratch);
      strata.mStratum3AlbedoTexture.mPath.assign(scratch, 0u, 0xFFFFFFFFu);
      reader.ReadString(&scratch);
      strata.mStratum3NormalTexture.mPath.assign(scratch, 0u, 0xFFFFFFFFu);
      reader.ReadExact(strata.mStratum3AlbedoTexture.mSize);
      reader.ReadExact(strata.mStratum3NormalTexture.mSize);

      // Upper albedo path, discarded upper-normal path string, upper size,
      // and a discarded trailing 4-byte lane.
      reader.ReadString(&scratch);
      strata.mUpperAlbedoTexture.mPath.assign(scratch, 0u, 0xFFFFFFFFu);
      reader.ReadString(&scratch);
      reader.ReadExact(strata.mUpperAlbedoTexture.mSize);
      {
        std::uint32_t discardedLane = 0;
        reader.ReadExact(discardedLane);
      }
    } else {
      // Version >= 54: per-layer LoadLayer, albedo layers first then normals.
      LoadLayer(strata.mLowerAlbedoTexture, reader);
      LoadLayer(strata.mStratum0AlbedoTexture, reader);
      LoadLayer(strata.mStratum1AlbedoTexture, reader);
      LoadLayer(strata.mStratum2AlbedoTexture, reader);
      LoadLayer(strata.mStratum3AlbedoTexture, reader);
      LoadLayer(strata.mStratum4AlbedoTexture, reader);
      LoadLayer(strata.mStratum5AlbedoTexture, reader);
      LoadLayer(strata.mStratum6AlbedoTexture, reader);
      LoadLayer(strata.mStratum7AlbedoTexture, reader);
      LoadLayer(strata.mUpperAlbedoTexture, reader);
      LoadLayer(strata.mLowerNormalTexture, reader);
      LoadLayer(strata.mStratum0NormalTexture, reader);
      LoadLayer(strata.mStratum1NormalTexture, reader);
      LoadLayer(strata.mStratum2NormalTexture, reader);
      LoadLayer(strata.mStratum3NormalTexture, reader);
      LoadLayer(strata.mStratum4NormalTexture, reader);
      LoadLayer(strata.mStratum5NormalTexture, reader);
      LoadLayer(strata.mStratum6NormalTexture, reader);
      LoadLayer(strata.mStratum7NormalTexture, reader);
    }

    mDecalManager->Load(reader, version);
  }

  /**
   * The terrain-resource load keystone. Reads the versioned map payload: header (version/width/height/heightScale),
   * builds the STIMap + heightfield samples, a fresh decal manager, optional rescale, terrain types, bounds/error.
   */
  bool CWldTerrainRes::Load(
    scfa::BinaryReader& reader,
    LuaPlus::LuaState* const state,
    CBackgroundTaskControl& loadControl
  )
  {
    // Added in our engine implementation (issue #1415): every size is held against the file before it is asked for, so
    // a refusal is no fault of the map.
    const scfa::RefusalEndsGame refusals;

    // The stratum-mask utility sheets are resolved through the device-resources
    // object captured at entry (mirrors the SetBackground/SetSkycube idiom), not
    // the water-map block's D3D_GetDevice() static singleton.
    CD3DDevice* const entryDevice = D3D_GetDevice();
    ID3DDeviceResources* const maskResources = entryDevice != nullptr ? entryDevice->GetResources() : nullptr;

    // Header: version gate, then width/height/heightScale.
    std::uint32_t version = 0;
    reader.ReadExact(version);
    if (version < 0x33u) {
      return false;
    }

    std::uint32_t mapWidth = 0;
    std::uint32_t mapHeight = 0;
    float heightScale = 0.0f;
    reader.ReadExact(mapWidth);
    reader.ReadExact(mapHeight);
    reader.ReadExact(heightScale);
    MAP_RequireSize(reader, mapWidth, mapHeight);
    TickLoadingProgress(loadControl);

    // Build a fresh STIMap and adopt it, destroying any previous map.
    {
      STIMap* const oldMap = mMap;
      mMap = new STIMap(mapWidth, mapHeight);
      if (oldMap != nullptr) {
        oldMap->~STIMap();
        ::operator delete(oldMap);
      }
    }

    // Heightfield samples: width*height uint16 values read straight into data.
    CHeightField* const field = mMap->mHeightField.get();
    reader.Read(field->data, static_cast<std::size_t>(2 * field->width * field->height));

    // Fresh decal manager (destroy the previous through its virtual dtor).
    {
      CDecalManager* const oldDecalManager = mDecalManager;
      mDecalManager = CDecalManager::Create(this);
      if (oldDecalManager != nullptr) {
        delete oldDecalManager;
      }
    }

    // Optional rescale when the stored scale differs from the 1/128 default.
    if (heightScale != 0.0078125f) {
      field->Rescale(heightScale * 128.0f);
    }

    mMap->LoadTerrainTypes(state);
    TickLoadingProgress(loadControl);

    // Full-rect bounds + error refresh (the call passes 0..0x7FFFFFFF, which the
    // error pass clamps to the valid heightfield extent).
    scfa::Rect2i fullRect{};
    fullRect.x0 = 0;
    fullRect.z0 = 0;
    fullRect.x1 = 0x7FFFFFFF;
    fullRect.z1 = 0x7FFFFFFF;
    mMap->mHeightField.get()->UpdateBounds(fullRect);
    TickLoadingProgress(loadControl);
    mMap->mHeightField.get()->UpdateError(loadControl, fullRect);
    TickLoadingProgress(loadControl);

    // Debug dirty-terrain bitmap sized to half resolution.
    {
      scfa::BitArray2D* const oldDirty = mDebugDirtyTerrain;
      mDebugDirtyTerrain =
        new scfa::BitArray2D(static_cast<std::int32_t>(mapWidth) / 2, static_cast<std::int32_t>(mapHeight) / 2);
      if (oldDirty != nullptr) {
        oldDirty->~BitArray2D();
        ::operator delete(oldDirty);
      }
    }

    // Fog defaults installed before the streamed floats overwrite most lanes.
    mFogStartDistance = 1.0f;
    mFogCutoffDistance = 1.0f;
    mFogMinClamp = 1.0f;
    mFogMaxClamp = 0.0f;
    mFogCurveExponent = 1000.0f;

    // Stratum shader byte1 (version-gated), shader name, background, skycube.
    mStrata.byte1 = version < 0x36u ? std::uint8_t{0} : reader.ReadChar();
    {
      fa::string shaderName;
      reader.ReadString(&shaderName);
      mStrata.mShaderName.assign(shaderName, 0u, 0xFFFFFFFFu);
    }
    mStrata.byte0 = 0;
    {
      fa::string backgroundPath;
      reader.ReadString(&backgroundPath);
      SetBackground(backgroundPath);
    }
    {
      fa::string skycubePath;
      reader.ReadString(&skycubePath);
      SetSkycube(skycubePath);
    }

    LoadEnvironmentLookups(reader, version);

    LoadLightingAndFog(reader);

    // Water enable byte + three water elevations (stored on the map).
    mMap->mWaterEnabled = reader.ReadChar() != 0;
    reader.ReadExact(mMap->mWaterElevation);
    reader.ReadExact(mMap->mWaterElevationDeep);
    reader.ReadExact(mMap->mWaterElevationAbyss);

    mWaterShaderProperties.Load(version, reader);
    mWaveSystem.Load(
      static_cast<std::int32_t>(version),
      static_cast<std::int32_t>(mapHeight),
      static_cast<std::int32_t>(mapWidth),
      reader
    );
    TickLoadingProgress(loadControl);

    LoadMapPalette(reader, version);

    LoadTexturing(reader, version);
    TickLoadingProgress(loadControl);

    SkipLegacyRecordList(reader);
    TickLoadingProgress(loadControl);

    LoadStratumMasks(reader, version, maskResources, loadControl);
    LoadWaterMapSheets(reader, loadControl);

    // Water masks (foam / flatness / depth-bias) sized to half resolution, read
    // as raw grids straight into their freshly allocated lanes.
    const std::int32_t maskTileX = (mMap->mHeightField.get()->width - 1) >> 1;
    const std::int32_t maskTileY = (mMap->mHeightField.get()->height - 1) >> 1;
    const std::size_t maskBytes = static_cast<std::size_t>(maskTileX * maskTileY);
    CreateWaterMasks(maskTileX, maskTileY);
    reader.Read(mWaterFoam, maskBytes);
    reader.Read(mWaterFlatness, maskBytes);
    reader.Read(mWaterDepthBias, maskBytes);
    TickLoadingProgress(loadControl);

    // Terrain-type grid: raw read into the map terrain-type storage.
    {
      STIMap* const map = mMap;
      const std::size_t terrainTypeBytes = static_cast<std::size_t>(map->mTerrainType.width * map->mTerrainType.height);
      reader.Read(map->mTerrainType.data, terrainTypeBytes);
    }

    // Legacy album/normal strings discarded on pre-0x35 maps.
    if (version < 0x35u) {
      fa::string discardedAlbum;
      fa::string discardedNormal;
      reader.ReadString(&discardedAlbum);
      reader.ReadString(&discardedNormal);
    }

    LoadOrDeriveSkyDome(reader, version);

    // Cartographic decals from 0x3B onward.
    if (version >= 0x3Bu) {
      mCartographic.ReadDecals(version, reader);
    }

    PrebuildNormalMap(this, *mMap->mHeightField.get(), loadControl); // Added in our engine implementation

    return true;
  }

  /**
   * Part of Load.
   * Environment lookups: single <default> pair before 0x37, else counted loop.
   */
  void CWldTerrainRes::LoadEnvironmentLookups(
    scfa::BinaryReader& reader,
    const std::uint32_t version
  )
  {
    if (version < 0x37u) {
      const fa::string defaultKey("<default>");
      fa::string environmentName;
      reader.ReadString(&environmentName);
      AddEnvLookup(defaultKey, environmentName);
    } else {
      std::int32_t envCount = 0;
      reader.ReadExact(envCount);
      for (; envCount > 0; --envCount) {
        fa::string environmentKey;
        fa::string environmentName;
        reader.ReadString(&environmentKey);
        reader.ReadString(&environmentName);
        AddEnvLookup(environmentKey, environmentName);
      }
    }
    PrefilterEnvLookups();
  }

  /**
   * Added in our engine implementation (ren_EnvPrefilter, EnvPrefilter.h): every distinct cube of the lookup,
   * pre-filtered once.
   */
  void CWldTerrainRes::PrefilterEnvLookups()
  {
    if (ren_EnvPrefilter == 0) {
      return;
    }
    CD3DDevice* const device = D3D_GetDevice();
    ID3DDeviceResources* const resources = device != nullptr ? device->GetResources() : nullptr;
    if (resources == nullptr) {
      return;
    }
    fa::map<fa::string, ID3DDeviceResources::TextureResourceHandle> built;
    for (auto& entry : mEnvLookup) {
      const fa::string path = entry.second.mEnvironmentName;
      if (built.find(path) == built.end()) {
        ID3DDeviceResources::TextureResourceHandle texture;
        std::vector<std::uint8_t> dds;
        if (ENV_PrefilterCube(path.c_str(), dds)) {
          const fa::string location = path + "#prefiltered";
          resources->GetTextureSheet(texture, location.c_str(), dds.data(), dds.size());
        } else {
          scfa::Logf("EnvPrefilter: %s kept as shipped (not a readable cube) (ren_EnvPrefilter)", path.c_str());
        }
        built[path] = texture;
      }
      const ID3DDeviceResources::TextureResourceHandle& texture = built[path];
      if (texture) {
        entry.second.mTexture = texture;
      }
    }
  }

  /**
   * Part of Load. 24 streamed
   * lighting/sun/ambience/color/shadow/specular/bloom/fog floats.
   */
  void CWldTerrainRes::LoadLightingAndFog(
    scfa::BinaryReader& reader
  )
  {
    reader.ReadExact(mLightingMultiplier);
    reader.ReadExact(mSunDirection.x);
    reader.ReadExact(mSunDirection.y);
    reader.ReadExact(mSunDirection.z);
    reader.ReadExact(mSunAmbience.x);
    reader.ReadExact(mSunAmbience.y);
    reader.ReadExact(mSunAmbience.z);
    reader.ReadExact(mSunColor.x);
    reader.ReadExact(mSunColor.y);
    reader.ReadExact(mSunColor.z);
    reader.ReadExact(mShadowFillColor.x);
    reader.ReadExact(mShadowFillColor.y);
    reader.ReadExact(mShadowFillColor.z);
    reader.ReadExact(mSpecularColor.x);
    reader.ReadExact(mSpecularColor.y);
    reader.ReadExact(mSpecularColor.z);
    reader.ReadExact(mSpecularColor.w);
    reader.ReadExact(mBloom);
    reader.ReadExact(mFogStartDistance);
    reader.ReadExact(mFogCutoffDistance);
    reader.ReadExact(mFogMinClamp);
    reader.ReadExact(mFogMaxClamp);
    reader.ReadExact(mFogCurveExponent);
  }

  /**
   * Part of Load. Topographic samples + hypsometric palette + imager offset.
   */
  void CWldTerrainRes::LoadMapPalette(
    scfa::BinaryReader& reader,
    const std::uint32_t version
  )
  {
    if (version < 0x38u) {
      mTopographicSamples = 20;
      mHypsometricColor[0] = 0xFF0E3EFFu;
      mHypsometricColor[1] = 0xFF215CFFu;
      mHypsometricColor[2] = 0xFF4785FFu;
      mHypsometricColor[3] = 0xFF4C9D32u;
      mHypsometricColor[4] = 0xFFFFFFFFu;
    } else {
      reader.ReadExact(mTopographicSamples);
      reader.ReadExact(mHypsometricColor[0]);
      reader.ReadExact(mHypsometricColor[1]);
      reader.ReadExact(mHypsometricColor[2]);
      reader.ReadExact(mHypsometricColor[3]);
      reader.ReadExact(mHypsometricColor[4]);
    }
    if (version >= 0x39u) {
      reader.ReadExact(mImagerElevationOffset);
    }
  }

  /**
   * Part of Load. Stratum mask sheets. Since 0x36 the two utility masks are named sheets; legacy maps carry a per-index
   * mask loop (only index 0 is adopted).
   */
  void CWldTerrainRes::LoadStratumMasks(
    scfa::BinaryReader& reader,
    const std::uint32_t version,
    ID3DDeviceResources* const maskResources,
    CBackgroundTaskControl& loadControl
  )
  {
    if (version >= 0x36u) {
      {
        std::vector<char> payload = ReadSizedPayload(reader);
        ID3DDeviceResources::TextureResourceHandle sheet{};
        if (maskResources != nullptr) {
          maskResources->GetTextureSheet(sheet, "_utilitya_mask.dds", payload.data(), payload.size());
        }
        mStrata.mStratumMask0 = sheet;
      }
      TickLoadingProgress(loadControl);
      {
        std::vector<char> payload = ReadSizedPayload(reader);
        ID3DDeviceResources::TextureResourceHandle sheet{};
        if (maskResources != nullptr) {
          maskResources->GetTextureSheet(sheet, "_utilityb_mask.dds", payload.data(), payload.size());
        }
        mStrata.mStratumMask1 = sheet;
      }
      TickLoadingProgress(loadControl);
    } else {
      std::int32_t maskCount = 0;
      reader.ReadExact(maskCount);
      for (std::int32_t maskIndex = 0; maskIndex < maskCount; ++maskIndex) {
        std::vector<char> payload = ReadSizedPayload(reader);
        if (maskIndex == 0) {
          ID3DDeviceResources::TextureResourceHandle sheetA{};
          ID3DDeviceResources::TextureResourceHandle sheetB{};
          if (maskResources != nullptr) {
            maskResources->GetTextureSheet(sheetA, "_utilitya_mask.dds", payload.data(), payload.size());
            maskResources->GetTextureSheet(sheetB, "_utilityb_mask.dds", payload.data(), payload.size());
          }
          mStrata.mStratumMask0 = sheetA;
          mStrata.mStratumMask1 = sheetB;
        }
        TickLoadingProgress(loadControl);
      }
    }
  }

  /**
   * Part of Load. Water-map utility sheets, indexed `_utilityc%d.dds`. Index 0 becomes the live water-map texture
   * (resolved through the D3D_GetDevice() singleton).
   */
  void CWldTerrainRes::LoadWaterMapSheets(
    scfa::BinaryReader& reader,
    CBackgroundTaskControl& loadControl
  )
  {
    std::int32_t waterMapCount = 0;
    reader.ReadExact(waterMapCount);
    for (std::int32_t waterMapIndex = 0; waterMapIndex < waterMapCount; ++waterMapIndex) {
      std::vector<char> payload = ReadSizedPayload(reader);

      const fa::string sheetLocation = scfa::STR_Printf("_utilityc%d.dds", waterMapIndex);
      if (waterMapIndex == 0) {
        CD3DDevice* const device = D3D_GetDevice();
        ID3DDeviceResources* const resources = device != nullptr ? device->GetResources() : nullptr;
        ID3DDeviceResources::TextureResourceHandle sheet{};
        if (resources != nullptr) {
          resources->GetTextureSheet(sheet, sheetLocation.c_str(), payload.data(), payload.size());
        }
        mLoadedWaterMap = sheet;
      }
      TickLoadingProgress(loadControl);
    }
  }

  /**
   * Part of Load.
   * Skydome: loaded directly from 0x3A onward, else derived from world bounds.
   */
  void CWldTerrainRes::LoadOrDeriveSkyDome(
    scfa::BinaryReader& reader,
    const std::uint32_t version
  )
  {
    if (version >= 0x3Au) {
      mSkyDome.Load(version, reader);
    } else {
      const moho::math::AxisAlignedBox3f bounds = GetWorldBounds();
      const float centerX = (bounds.Max.x + bounds.Min.x) * 0.5f;
      const float centerY = (bounds.Min.y + bounds.Max.y) * 0.5f;
      const float centerZ = (bounds.Max.z + bounds.Min.z) * 0.5f;
      const float halfX = bounds.Max.x - centerX;
      const float halfY = bounds.Min.y - centerY;
      // The same widened-float 72 degrees.
      const float domeRadius = static_cast<float>(std::sqrt(halfX * halfX + halfY * halfY) / std::cos(0x1.41b2f6p+0));
      const float sunElevation = mMap->mWaterEnabled ? mMap->mWaterElevation : bounds.Min.y;

      const moho::math::Vector3f domeOrigin{centerX, centerY, centerZ};
      mSkyDome.SetupHorizonAndCirrus(domeOrigin, sunElevation, domeRadius);
    }
  }

  /**
   * Second IWldTerrainRes virtual. Marks the resource not-ready, derives the half-resolution stratum-mask tile size
   * from the heightfield, allocates the two dynamic stratum-mask sheets and the water-map sheet.
   */
  bool CWldTerrainRes::Finalize()
  {
    const scfa::RefusalEndsGame refusals; // Added in our engine implementation (issue #1415): as in Load

    mBool = 0;

    CBackgroundTaskControl loadControl{};

    CD3DDevice* const device = D3D_GetDevice();
    ID3DDeviceResources* const resources = device->GetResources();

    const CHeightField* const field = mMap->mHeightField.get();
    const std::int32_t maskTileX = (field->width - 1) >> 1;
    const std::int32_t maskTileY = (field->height - 1) >> 1;

    // Added in our engine implementation (StratumMaskSize.h): a stratum mask keeps the resolution it was saved with. A
    // mask below half the map's size is still raised to it, as before; above it the sheet takes the mask's own size,
    // but at most StratumMaskExtent allows for the map's size (ren_StratumMaskMax). Both masks get one size, the larger
    // of the two: mStratumMaskWidth/Height describe both, and the readers and writers of the masks (the editor's too)
    // rely on it.
    const std::int32_t mapCellsX = field->width - 1;
    const std::int32_t mapCellsY = field->height - 1;
    std::int32_t saved0Width = 0;
    std::int32_t saved0Height = 0;
    std::int32_t saved1Width = 0;
    std::int32_t saved1Height = 0;
    SavedMaskExtent(mStrata.mStratumMask0.get(), saved0Width, saved0Height);
    SavedMaskExtent(mStrata.mStratumMask1.get(), saved1Width, saved1Height);

    // SCFA_STRATUM_MASK_TEST=1 fills the loaded masks with a fine test pattern before they are copied: the resolution
    // the copy keeps is then visible on any map.
    if (
      const char* const testSwitch = std::getenv(SCFA_ENV("STRATUM_MASK_TEST"));
      testSwitch != nullptr && testSwitch[0] != '\0' && testSwitch[0] != '0'
    ) {
      // The loaded sheets are not lockable: the pattern goes into a lockable sheet of the same size that takes the
      // loaded one's place as the source of the copy below.
      const auto substitute = [resources](
                                std::shared_ptr<ID3DTextureSheet>& mask,
                                const std::int32_t width,
                                const std::int32_t height,
                                const int variant
                              ) {
        if (width <= 0 || height <= 0) {
          return;
        }
        std::shared_ptr<CD3DDynamicTextureSheet> sheet;
        resources->NewDynamicTextureSheet(sheet, width, height, 2);
        if (sheet.get() == nullptr) {
          return;
        }
        FillStratumMaskTestPattern(sheet.get(), variant);
        AdoptDynamicSheetAsStratumMask(mask, sheet);
      };
      substitute(mStrata.mStratumMask0, saved0Width, saved0Height, 0);
      substitute(mStrata.mStratumMask1, saved1Width, saved1Height, 1);
    }

    const std::int32_t maskWidth =
      StratumMaskExtent(std::max(saved0Width, saved1Width), maskTileX, mapCellsX, ren_StratumMaskMax);
    const std::int32_t maskHeight =
      StratumMaskExtent(std::max(saved0Height, saved1Height), maskTileY, mapCellsY, ren_StratumMaskMax);
    scfa::Logf(
      "Terrain: stratum masks %dx%d (saved in the map as %dx%d and %dx%d; half the map is %dx%d, the most %dx%d)",
      maskWidth,
      maskHeight,
      saved0Width,
      saved0Height,
      saved1Width,
      saved1Height,
      maskTileX,
      maskTileY,
      StratumMaskExtent(kStratumMaskCeiling, maskTileX, mapCellsX, ren_StratumMaskMax),
      StratumMaskExtent(kStratumMaskCeiling, maskTileY, mapCellsY, ren_StratumMaskMax)
    );

    mStrata.mStratumMaskWidth = static_cast<std::uint32_t>(maskWidth);
    mStrata.mStratumMaskHeight = static_cast<std::uint32_t>(maskHeight);

    // Stratum mask 0: create a dynamic sheet of the mask's size, blit the current mask
    // surface into it, then adopt it as the live mask.
    std::shared_ptr<CD3DDynamicTextureSheet> newSheet;
    resources->NewDynamicTextureSheet(newSheet, maskWidth, maskHeight, 2);
    if (newSheet.get() == nullptr) {
      throw scfa::gal::Error{};
    }
    D3D_GetDevice()->UpdateSurface(mStrata.mStratumMask0.get(), newSheet.get(), nullptr, nullptr);
    AdoptDynamicSheetAsStratumMask(mStrata.mStratumMask0, newSheet);

    // Stratum mask 1: same pattern, reusing the temporary sheet slot.
    std::shared_ptr<CD3DDynamicTextureSheet> spareSheet;
    resources->NewDynamicTextureSheet(spareSheet, maskWidth, maskHeight, 2);
    newSheet = spareSheet;
    spareSheet.reset();
    if (newSheet.get() == nullptr) {
      throw scfa::gal::Error{};
    }
    D3D_GetDevice()->UpdateSurface(mStrata.mStratumMask1.get(), newSheet.get(), nullptr, nullptr);
    AdoptDynamicSheetAsStratumMask(mStrata.mStratumMask1, newSheet);
    newSheet.reset();

    // Water map: create a full-res (format 12) dynamic sheet, blit the current
    // water surface into it, then adopt it.
    resources->NewDynamicTextureSheet(spareSheet, maskTileX, maskTileY, 12);
    if (spareSheet.get() == nullptr) {
      throw scfa::gal::Error{};
    }
    ID3DTextureSheet* const waterMap = mLoadedWaterMap ? mLoadedWaterMap.get() : mWaterMapTexture.get();
    D3D_GetDevice()->UpdateSurface(waterMap, spareSheet.get(), nullptr, nullptr);
    mLoadedWaterMap.reset();
    mWaterMapTexture = spareSheet;
    spareSheet.reset();

    InitNormalMap(loadControl);
    EnterEditMode(loadControl);
    ExitEditMode();

    mBool = 1;
    return mBool != 0;
  }

} // namespace moho

namespace
{
  /**
   * Added in our engine implementation (dedicated-server plan WPL.4): WLD_CreateTerrainRes's resource
   * (moho/sim/CWldMap.cpp), what it allocated before the move.
   */
  moho::IWldTerrainRes* CreateClientTerrainRes()
  {
    return new moho::CWldTerrainRes();
  }

  [[maybe_unused]] const bool gTerrainResFactorySet = (moho::sTerrainResFactory = &CreateClientTerrainRes, true);

  /**
   * Added in our engine implementation (dedicated-server plan WPL.4): RWldMapPreviewChunk::Load's preview texture
   * (moho/sim/CWldMap.cpp), the device-resources calls it made before the move.
   */
  std::shared_ptr<moho::ID3DTextureSheet> LoadMapPreviewTexture(
    char* const payload,
    const std::size_t payloadSize
  )
  {
    constexpr const char* kPreviewSheetLocation = "_mappreview.dds";
    constexpr const char* kFallbackPreviewTexture = "/textures/engine/b_fails_to_load.dds";

    moho::ID3DDeviceResources::TextureResourceHandle previewTexture{};
    moho::CD3DDevice* const device = moho::D3D_GetDevice();
    moho::ID3DDeviceResources* const resources = device->GetResources();
    if (payloadSize != 0U) {
      resources->GetTextureSheet(previewTexture, kPreviewSheetLocation, static_cast<void*>(payload), payloadSize);
      // Added in our engine implementation: the ground's colour, for the light it throws up onto units.
      moho::lighting::NoteMapPreviewColour(
        static_cast<moho::ID3DTextureSheet*>(previewTexture.get()),
        reinterpret_cast<const std::uint8_t*>(payload),
        payloadSize
      );
    } else {
      resources->GetTexture(previewTexture, kFallbackPreviewTexture, 0, true);
    }
    return std::static_pointer_cast<moho::ID3DTextureSheet>(previewTexture);
  }

  [[maybe_unused]] const bool gPreviewTextureLoadSet = (moho::sPreviewTextureLoad = &LoadMapPreviewTexture, true);
} // namespace

namespace moho
{

} // namespace moho

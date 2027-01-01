// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/render/GrassCover.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "scfa/core/utils/Logging.h"
#include "scfa/gal/Device.hpp"
#include "scfa/gal/DeviceContext.hpp"
#include "scfa/gal/GpuDriven.h"
#include "scfa/gal/IndexBuffer.hpp"
#include "scfa/gal/IndexBufferContext.hpp"
#include "moho/console/CConCommand.h"
#include "moho/math/VMatrix4.h"
#include "scfa/gal/RenderProfiler.h"
#include "moho/misc/FileWaitHandleSet.h"
#include "moho/misc/ID3DDeviceResources.h"
#include "moho/math/IVector2.h"
#include "moho/render/BoundDepthSupport.h"
#include "moho/render/GrassCoverBounds.h"
#include "moho/render/GrassCoverShader.h"
#include "moho/render/GroundHeights.h"
#include "moho/render/GroundLight.h"
#include "moho/render/GrassBlades.h"
#include "moho/render/GroundPlantsShader.h"
#include "moho/render/GroundStonesShader.h"
#include "moho/render/WRenViewport.h"
#include "moho/render/Weather.h"
#include "moho/render/environment/Environment.h"
#include "moho/render/lights/LightTexture.h"
#include "moho/render/d3d/CD3DDevice.h"
#include "moho/render/d3d/CD3DRenderTarget.h"
#include "moho/render/camera/EyeRelative.h"
#include "moho/render/camera/GeomCamera3.h"
#include "moho/sim/CWldMap.h"
#include "moho/sim/STIMap.h"
#include "moho/terrain/StratumMaskRange.h"
#include "moho/terrain/StratumMaterial.h"
#include "moho/terrain/TerrainTessellation.h"
#include "moho/render/ID3DTextureSheet.h"

namespace moho
{
  /**
   * Added in our engine implementation (ren_Grass): see GrassCover.h.
   */
  int ren_Grass = 0;
  float ren_GrassHeight = 0.3f;
  int ren_GrassDebug = 0;
  float ren_GrassDensity = 0.85f;
  float ren_GrassCell = 0.1f;
  float ren_GrassMinPixels = 2.0f;
  float ren_GrassWind = 0.15f;
  float ren_GrassCarpet = 0.7f;
  int ren_GrassStones = 1;
  int ren_GrassPlants = 1;
  int ren_GrassFrameDirect = 1;
  int ren_GrassDecalCopies = 1;
  int ren_GrassCarpetFar = 1;
  int ren_GrassCullView = 1;
  int ren_GrassBladeIndices = 1;
  int ren_GrassCarpetTiles = 1;

  namespace
  {
    TConVar<int> gTConVar_ren_Grass(
      "ren_Grass",
      "Direct3D 12 and Vulkan: tufts of grass blades on grassy ground near the camera, coloured from the ground, "
      "swaying in the wind. 1 on, 0 off (default).",
      &ren_Grass
    );
    TConVar<float> gTConVar_ren_GrassHeight(
      "ren_GrassHeight",
      "ren_Grass: the tallest tuft in world units (0.3 the default; a small tank is about 0.5 tall). Clamped to "
      "0.02-0.6.",
      &ren_GrassHeight
    );
    TConVar<int> gTConVar_ren_GrassStones(
      "ren_GrassStones",
      "ren_Grass: small stones on bare ground and, on snow, snow-capped stones and broken ice, drawn with the tufts "
      "(1 the default, 0 off).",
      &ren_GrassStones
    );
    TConVar<int> gTConVar_ren_GrassPlants(
      "ren_GrassPlants",
      "ren_Grass: weeds, ferns, spiky and dry clumps and flowers among the tufts, each in patches of its own (1 the "
      "default, 0 off).",
      &ren_GrassPlants
    );
    TConVar<int> gTConVar_ren_GrassDebug(
      "ren_GrassDebug",
      "ren_Grass: 1 draws every tuft magenta (stones and ice cyan, plants yellow), to see where the pass puts them; 0 "
      "off "
      "(default).",
      &ren_GrassDebug
    );
    TConVar<float> gTConVar_ren_GrassDensity(
      "ren_GrassDensity",
      "ren_Grass: the share of cells on fully grassy ground that hold a tuft (0.85 the default, 0-1).",
      &ren_GrassDensity
    );
    TConVar<float> gTConVar_ren_GrassCell(
      "ren_GrassCell",
      "ren_Grass: the side of a grass cell, one tuft or none, nearest the camera, in world units (0.1 the default, at "
      "least 0.03); each ring further out has cells twice the size.",
      &ren_GrassCell
    );
    TConVar<float> gTConVar_ren_GrassMinPixels(
      "ren_GrassMinPixels",
      "ren_Grass: a tuft whose full height covers fewer pixels than this is not drawn (2 the default, at least 0.5); "
      "below 10 pixels a tuft fades to the ground's colour and below 14 grows sparser and wider; "
      "with the camera far enough that every tuft is under it, the pass does nothing.",
      &ren_GrassMinPixels
    );
    TConVar<float> gTConVar_ren_GrassCarpet(
      "ren_GrassCarpet",
      "ren_Grass: how strongly grassy ground past the tufts (too small to read, or the camera above them) is shaded as "
      "a meadow of lush and dry patches and clumps, so grass reads from high up; 0 off, 1 full (0.7 the default).",
      &ren_GrassCarpet
    );
    TConVar<float> gTConVar_ren_GrassWind(
      "ren_GrassWind",
      "ren_Grass: how far the wind bends the blades, as a share of their height (0.15 the default, 0 still).",
      &ren_GrassWind
    );

    TConVar<int> gTConVar_ren_GrassFrameDirect(
      "ren_GrassFrameDirect",
      "ren_Grass: the grass reads the lit frame itself (1, the default); 0 copies the whole frame first. The same "
      "picture.",
      &ren_GrassFrameDirect
    );
    TConVar<int> gTConVar_ren_GrassDecalCopies(
      "ren_GrassDecalCopies",
      "ren_Grass: the marks of where decals lie take one copy of the ground, and none when nothing is drawn on it (1, "
      "the default); 0 makes two copies every frame. The picture is the same.",
      &ren_GrassDecalCopies
    );
    TConVar<int> gTConVar_ren_GrassCarpetFar(
      "ren_GrassCarpetFar",
      "ren_GrassCarpet: worked out only in the part of the picture whose ground can be far enough to have it (1, the "
      "default); 0 over the whole view. The same picture.",
      &ren_GrassCarpetFar
    );
    TConVar<int> gTConVar_ren_GrassCullView(
      "ren_GrassCullView",
      "ren_Grass: looks for tufts only on the ground the view can show (1, the default); 0 on the whole square round "
      "the camera. The same tufts.",
      &ren_GrassCullView
    );
    TConVar<int> gTConVar_ren_GrassBladeIndices(
      "ren_GrassBladeIndices",
      "ren_Grass: each corner of a blade of grass is worked out once (1, the default); 0 once for every triangle that "
      "meets there. The same picture.",
      &ren_GrassBladeIndices
    );
    TConVar<int> gTConVar_ren_GrassCarpetTiles(
      "ren_GrassCarpetTiles",
      "ren_GrassCarpet: only the tiles of 16x16 pixels with some carpet in them are drawn, and ground white with snow "
      "is told by its colour before the map is read (1, the default); 0 every pixel far enough. The same picture.",
      &ren_GrassCarpetTiles
    );

    constexpr std::uint32_t kMaxRings = 8U;
    /**
     * A ring reaches this many of its cells out from the eye (its square is twice that and one across).
     */
    constexpr std::uint32_t kRingCellsOut = 256U;
    /**
     * The most tufts in the list (32 bytes each), and the stones behind them (the shader's two STONE_ capacities).
     */
    constexpr std::uint32_t kMaxTufts = 1U << 19U;
    constexpr std::uint32_t kMaxStones = 65536U;
    /**
     * and the plants behind those (twice the shader's PLANT_CAPACITY)
     */
    constexpr std::uint32_t kMaxPlants = 32768U;
    /**
     * and what the cells of the nearest rings remember of their ground, two cells an element (GrassRemember)
     */
    constexpr std::uint32_t kMemoryRings = 5U;
    constexpr std::uint32_t kMemoryElements = kMemoryRings * kRingCellsOut * 2U * kRingCellsOut;
    /**
     * A cell's memory follows its ground with this time constant, seconds, but by no more than this share a frame: what
     * it evens out, the anti-aliasing's offset, changes every frame however long a frame takes.
     */
    constexpr double kMemorySeconds = 0.16;
    constexpr double kMemoryMostAFrame = 0.08;
    /**
     * The draws in the argument buffer, after one free place: the stones and their shadows, small on screen and near,
     * then the plants and theirs, leaves and stalks, then the tufts, with room for the numbers of an indexed draw.
     */
    constexpr std::uint32_t kDrawArgs = 11U;
    constexpr std::uint32_t kDrawArgsBytes = 16U;
    constexpr std::uint32_t kTuftArgs = 9U * kDrawArgsBytes; // the shader's GRASS_TUFT_ARGS

    struct GrassConstants
    {
      VMatrix4 inverseViewProjection;
      VMatrix4 viewProjection;
      float viewRect[4];
      float eye[4];
      float grid[4];
      float field[4];
      float tuft[4];
      float wind[4];
      float look[4];
      float rings[4];
      float strata[4];
      float layers[12];
      float sun[4];
      float memory[4];
      float shade[4];
      float stony[12];
      float hour[4];
      float snowShade[4];
      float carpetWithout[GrassCarpetCut::kBands][2];
    };
    static_assert(sizeof(GrassConstants) == 704, "GrassConstants matches the shader's cbuffer");

    /**
     * Whether the mounted folders and archives have a file at the game path.
     */
    bool FileIsThere(
      const char* const path
    )
    {
      fa::string found{};
      if (FWaitHandleSet* const files = FILE_GetWaitHandleSet(); files != nullptr && files->mHandle != nullptr) {
        files->mHandle->FindFile(&found, path, nullptr);
      }
      return !found.empty();
    }

    /**
     * Whether a terrain layer is snow or ice, by its file's name.
     */
    bool IsSnowLayer(
      const fa::string& path
    )
    {
      std::string name(path.c_str());
      name.erase(0, name.find_last_of("/\\") + 1U);
      std::transform(name.begin(), name.end(), name.begin(), [](const unsigned char c) {
        return static_cast<char>(std::tolower(c));
      });
      return name.find("snow") != std::string::npos || name.rfind("ice", 0) == 0 ||
        name.find("_ice") != std::string::npos;
    }

    /**
     * What a terrain layer's texture looks like by itself, without the light and the weather on it.
     */
    struct LayerColour
    {
      float rgb[3] = {0.5f, 0.5f, 0.5f};
      float green = 0.0f; // how much it reads as grass (the shader's GrassLikeness), 0 to 1
      bool sand = false;  // sand or red earth: warm and coloured, where grey stones look strewn there by mistake
    };

    const LayerColour& ColourOfLayer(
      const fa::string& path
    )
    {
      static std::unordered_map<std::string, LayerColour> sKnown;
      const auto [entry, fresh] = sKnown.try_emplace(path.c_str());
      LayerColour& colour = entry->second;
      if (!fresh) {
        return colour;
      }
      fa::string found{};
      if (FWaitHandleSet* const files = FILE_GetWaitHandleSet(); files != nullptr && files->mHandle != nullptr) {
        files->mHandle->FindFile(&found, path.c_str(), nullptr);
      }
      lights::Rgba8Image image;
      if (!found.empty()) {
        const auto file = DISK_MemoryMapFile(found.c_str());
        const std::size_t size = file.Size();
        if (size > 0U) {
          (void)lights::DecodeDds(reinterpret_cast<const std::uint8_t*>(file.GetPtr(0U, 0U)), size, 16U, image);
        }
      }
      const std::size_t texels = image.rgba.size() / 4U;
      if (texels == 0U) {
        return colour;
      }
      double sum[3] = {0.0, 0.0, 0.0};
      for (std::size_t texel = 0U; texel < texels; ++texel) {
        for (std::size_t channel = 0U; channel < 3U; ++channel) {
          sum[channel] += image.rgba[texel * 4U + channel];
        }
      }
      for (std::size_t channel = 0U; channel < 3U; ++channel) {
        colour.rgb[channel] = static_cast<float>(sum[channel] / (255.0 * static_cast<double>(texels)));
      }
      const float r = colour.rgb[0];
      const float g = colour.rgb[1];
      const float b = colour.rgb[2];
      const float high = std::max({r, g, b, 0.001f});
      const float saturation = (high - std::min({r, g, b})) / high;
      const auto share = [](const float value) {
        return std::clamp(value, 0.0f, 1.0f);
      };
      colour.green =
        share((g - b) / (high * 0.18f)) * share((g - r * 0.8f) / (high * 0.12f)) * share((saturation - 0.12f) / 0.12f);
      colour.sand = saturation > 0.375f && r - g * 0.95f > high * 0.03f;
      return colour;
    }
  } // namespace

  GrassCover& GrassCover::Get()
  {
    static GrassCover sGrassCover;
    return sGrassCover;
  }

  bool GrassCover::IsActive()
  {
    if (ren_Grass <= 0) {
      return false;
    }
    scfa::gal::Device* const device = scfa::gal::Device::GetInstance();
    if (device == nullptr) {
      return false;
    }
    if (device != mDevice) {
      *this = GrassCover();
      mDevice = device;
      constexpr std::uint32_t kNeeded =
        scfa::gal::kGpuFeatureVertexPulling | scfa::gal::kGpuFeatureCompute | scfa::gal::kGpuFeatureIndirectDraw;
      if (BackendReadsBoundDepth(*device) && (device->GetGpuDrivenFeatures() & kNeeded) == kNeeded) {
        scfa::gal::GpuProgramDesc compute{};
        compute.source = kGrassCoverShaderSource;
        compute.sourceBytes = sizeof(kGrassCoverShaderSource) - 1U;
        compute.name = "GrassClear";
        compute.computeEntry = "GrassClearCS";
        mClear = device->CreateGpuProgram(compute);
        compute.name = "GrassCull";
        compute.computeEntry = "GrassCullCS";
        mCull = device->CreateGpuProgram(compute);
        compute.name = "GrassDecalMask";
        compute.computeEntry = "GrassDecalMaskCS";
        mMaskProgram = device->CreateGpuProgram(compute);
        compute.name = "GrassCarpet";
        compute.computeEntry = "GrassCarpetCS";
        mCarpetProgram = device->CreateGpuProgram(compute);
        compute.name = "GrassCarpetGround";
        compute.computeEntry = "GrassCarpetGroundCS";
        mCarpetGround = device->CreateGpuProgram(compute);
        compute.name = "GrassCarpetTiles";
        compute.computeEntry = "GrassCarpetTilesCS";
        mCarpetTiles = device->CreateGpuProgram(compute);

        scfa::gal::GpuProgramDesc draw{};
        draw.name = "Grass";
        draw.source = kGrassCoverShaderSource;
        draw.sourceBytes = sizeof(kGrassCoverShaderSource) - 1U;
        draw.vertexEntry = "GrassVS";
        draw.pixelEntry = "GrassPS";
        draw.blend = scfa::gal::GpuBlend::Opaque;
        draw.colorWriteMask = 0x07U; // alpha is the glow amount and the water mask
        draw.depthTest = true;
        draw.depthWrite = true;
        draw.depthFunc = scfa::gal::GpuCompare::LessEqual;
        draw.cullBackFaces = false;
        mDraw = device->CreateGpuProgram(draw);

        // the stones read the cull's list and constants, so their shaders follow the grass's in one source
        static const std::string sStoneSource = std::string(kGrassCoverShaderSource) + kGroundStonesShaderSource;
        draw.source = sStoneSource.c_str();
        draw.sourceBytes = sStoneSource.size();
        draw.sampler = scfa::gal::GpuSampler::LinearWrap;
        for (int list = 0; list < 2; ++list) {
          draw.name = list != 0 ? "GroundStonesNear" : "GroundStones";
          draw.vertexEntry = list != 0 ? "StoneNearVS" : "StoneVS";
          draw.pixelEntry = "StonePS";
          draw.blend = scfa::gal::GpuBlend::Opaque;
          draw.depthWrite = true;
          mStoneDraw[list] = device->CreateGpuProgram(draw);
          draw.name = list != 0 ? "GroundStoneShadowsNear" : "GroundStoneShadows";
          draw.vertexEntry = list != 0 ? "StoneShadowNearVS" : "StoneShadowVS";
          draw.pixelEntry = "StoneShadowPS";
          draw.blend = scfa::gal::GpuBlend::Multiply;
          draw.depthWrite = false;
          mStoneShadowDraw[list] = device->CreateGpuProgram(draw);
        }
        static const std::string sPlantSource = sStoneSource + kGroundPlantsShaderSource;
        draw.source = sPlantSource.c_str();
        draw.sourceBytes = sPlantSource.size();
        for (int list = 0; list < 2; ++list) {
          draw.name = list != 0 ? "GroundPlantStalks" : "GroundPlantLeaves";
          draw.vertexEntry = list != 0 ? "PlantStalksVS" : "PlantLeavesVS";
          draw.pixelEntry = "PlantPS";
          draw.blend = scfa::gal::GpuBlend::Opaque;
          draw.depthWrite = true;
          mPlantDraw[list] = device->CreateGpuProgram(draw);
          draw.name = list != 0 ? "GroundPlantStalkShadows" : "GroundPlantLeafShadows";
          draw.vertexEntry = list != 0 ? "PlantStalksShadowVS" : "PlantLeavesShadowVS";
          draw.pixelEntry = "PlantShadowPS";
          draw.blend = scfa::gal::GpuBlend::Multiply;
          draw.depthWrite = false;
          mPlantShadowDraw[list] = device->CreateGpuProgram(draw);
        }

        scfa::gal::GpuProgramDesc carpet{};
        carpet.name = "GrassCarpetDraw";
        carpet.source = kGrassCoverShaderSource;
        carpet.sourceBytes = sizeof(kGrassCoverShaderSource) - 1U;
        carpet.vertexEntry = "GrassCarpetVS";
        carpet.pixelEntry = "GrassCarpetPS";
        carpet.blend = scfa::gal::GpuBlend::MultiplyDouble;
        carpet.colorWriteMask = 0x07U; // alpha is the glow amount and the water mask
        carpet.depthTest = false;
        carpet.depthWrite = false;
        carpet.cullBackFaces = false;
        mCarpetDraw = device->CreateGpuProgram(carpet);
        carpet.name = "GrassCarpetTilesDraw";
        carpet.vertexEntry = "GrassCarpetTilesVS";
        mCarpetTilesDraw = device->CreateGpuProgram(carpet);

        scfa::gal::GpuBufferDesc args{};
        args.name = "GrassDrawArgs";
        args.kind = scfa::gal::GpuBufferKind::IndirectArgs;
        args.stride = kDrawArgsBytes;
        args.capacity = kDrawArgs;
        args.shaderWrite = true;
        mArgs = device->CreateGpuBuffer(args);
        mTuftIndices = MakeTuftIndices();
      }
      mSupported = mClear != nullptr && mCull != nullptr && mDraw != nullptr && mArgs != nullptr;
      if (mSupported) {
        scfa::Logf("Grass: on this renderer (ren_Grass)");
      } else {
        scfa::Logf("Grass: not on this renderer (ren_Grass needs Direct3D 12 or Vulkan)");
      }
    }
    return mSupported;
  }

  std::shared_ptr<scfa::gal::IndexBuffer> GrassCover::MakeTuftIndices() const
  {
    constexpr auto kIndices = GrassTuftIndices();
    scfa::gal::IndexBufferContext context{};
    context.size_ = static_cast<std::uint32_t>(kIndices.size());
    context.format_ = 1U; // 16 bits
    context.type_ = 1U;
    std::shared_ptr<scfa::gal::IndexBuffer> buffer = mDevice->CreateIndexBuffer(&context);
    if (buffer != nullptr) {
      std::int16_t* const storage = buffer->Lock(0U, 0U, static_cast<scfa::gal::MohoD3DLockFlags>(0));
      const bool open = storage != nullptr;
      if (open) {
        std::copy(kIndices.begin(), kIndices.end(), storage);
      }
      buffer->Unlock();
      if (!open) {
        buffer.reset();
      }
    }
    return buffer;
  }

  bool GrassCover::LoadPlantTextures()
  {
    if (!mPlantTexturesTried) {
      mPlantTexturesTried = true;
      constexpr const char* kPaths[4] = {
        "/env/common/props/clutter01_albedo.dds",
        "/env/evergreen/props/bush/eg_fern01_albedo.dds",
        "/env/common/props/clutter02_albedo.dds",
        "/env/common/props/clutter03_albedo.dds",
      };
      CD3DDevice* const device = D3D_GetDevice();
      ID3DDeviceResources* const resources = device != nullptr ? device->GetResources() : nullptr;
      for (std::size_t index = 0U; resources != nullptr && index < 4U; ++index) {
        ID3DDeviceResources::TextureResourceHandle sheet;
        if (FileIsThere(kPaths[index])) {
          resources->GetTexture(sheet, kPaths[index], nullptr, true);
        }
        if (sheet != nullptr) {
          sheet->GetTexture(mPlantTextures[index]);
        }
        if (mPlantTextures[index] == nullptr) {
          scfa::Warnf("Grass: no texture %s, so no plants", kPaths[index]);
        }
      }
    }
    const auto there = [](const auto& part) {
      return part != nullptr;
    };
    return std::all_of(std::begin(mPlantDraw), std::end(mPlantDraw), there) &&
      std::all_of(std::begin(mPlantShadowDraw), std::end(mPlantShadowDraw), there) &&
      std::all_of(std::begin(mPlantTextures), std::end(mPlantTextures), there);
  }

  bool GrassCover::LoadStoneTextures()
  {
    if (!mStoneTexturesTried) {
      mStoneTexturesTried = true;
      // rock, sandstone and crusted snow, each from the first file there is
      constexpr const char* kPaths[3][2] = {
        {"/env/evergreen2/layers/evrock006_albedo.dds", "/env/evergreen2/layers/eg_rock_albedo.dds"},
        {"/env/desert/layers/des_rock03_albedo.dds", "/env/desert/layers/des_rock_albedo.dds"},
        {"/env/newrealms/layers/ice_05_albedo.dds", "/env/paradise/layers/snow001_albedo.dds"},
      };
      CD3DDevice* const device = D3D_GetDevice();
      ID3DDeviceResources* const resources = device != nullptr ? device->GetResources() : nullptr;
      for (std::size_t index = 0U; resources != nullptr && index < 3U; ++index) {
        for (const char* const path : kPaths[index]) {
          if (!FileIsThere(path)) {
            continue;
          }
          ID3DDeviceResources::TextureResourceHandle sheet;
          resources->GetTexture(sheet, path, nullptr, true);
          if (sheet != nullptr) {
            sheet->GetTexture(mStoneTextures[index]);
          }
          break;
        }
        if (mStoneTextures[index] == nullptr) {
          scfa::Warnf("Grass: no texture %s, so no stones", kPaths[index][0]);
        }
      }
    }
    return mStoneDraw[0] != nullptr && mStoneDraw[1] != nullptr && mStoneShadowDraw[0] != nullptr &&
      mStoneShadowDraw[1] != nullptr && mStoneTextures[0] != nullptr && mStoneTextures[1] != nullptr &&
      mStoneTextures[2] != nullptr;
  }

  void GrassCover::BeginFrame(
    const int head,
    const int x,
    const int y,
    const int width,
    const int height,
    const int targetWidth,
    const int targetHeight
  )
  {
    mHead = head;
    mTargetWidth = targetWidth;
    mTargetHeight = targetHeight;
    mView[0] = x;
    mView[1] = y;
    mView[2] = width;
    mView[3] = height;
    mCapturedBefore = false;
    mBareGround = false;
    mMaskValid = false;
  }

  void GrassCover::ReleaseTargets()
  {
    mBeforeDecals.reset();
    mAfterDecals.reset();
    std::fill(std::begin(mStoneTextures), std::end(mStoneTextures), nullptr);
    mStoneTexturesTried = false;
    std::fill(std::begin(mPlantTextures), std::end(mPlantTextures), nullptr);
    mPlantTexturesTried = false;
    mCapturedBefore = false;
    mMaskValid = false;
  }

  bool GrassCover::CopyHead(
    std::shared_ptr<CD3DRenderTarget>& into
  )
  {
    CD3DDevice* const device = D3D_GetDevice();
    if (device == nullptr || mHead < 0 || mView[2] < 8 || mView[3] < 8) {
      return false;
    }
    // The size of what the head's lock holds: the mask reads the copies at the pixels the ground was drawn to.
    const int width = mTargetWidth > 0 ? mTargetWidth : device->GetHeadWidth(static_cast<unsigned int>(mHead));
    const int height = mTargetHeight > 0 ? mTargetHeight : device->GetHeadHeight(static_cast<unsigned int>(mHead));
    // made again when that size changed (another head, a window resized without a device reset, a render scale)
    if (into != nullptr && (width != mCopyWidth || height != mCopyHeight)) {
      mBeforeDecals.reset();
      mAfterDecals.reset();
    }
    mCopyWidth = width;
    mCopyHeight = height;
    if (into == nullptr) {
      constexpr int kHeadTargetFormat = 2; // the viewport's own head copies' format
      if (ID3DDeviceResources* const resources = device->GetResources(); resources != nullptr) {
        resources->CreateRenderTarget(into, width, height, kHeadTargetFormat);
      }
      if (into == nullptr) {
        return false;
      }
    }
    std::shared_ptr<ID3DRenderTarget> headTarget{};
    device->GetWriterLock1(headTarget, mHead);
    device->SetViewRect(headTarget.get(), into.get(), nullptr, nullptr);
    // the copy rebinds targets: the head and its view back, as the terrain pass had them
    device->SetRenderTarget2(mHead, false, 0, 1.0f, 0);
    device->SetColorWriteState(true, false);
    math::Vector2i position(mView[0], mView[1]);
    math::Vector2i size(mView[2], mView[3]);
    device->SetViewport(&position, &size, 0.0f, 1.0f);
    return true;
  }

  bool GrassCover::ReadsFrame()
  {
    return ren_GrassFrameDirect > 0;
  }

  void GrassCover::CaptureBeforeDecals(
    const bool decals
  )
  {
    if (ren_Grass <= 0 || !mSupported || mMaskProgram == nullptr) {
      return;
    }
    mBareGround = !decals && ren_GrassDecalCopies > 0;
    mCapturedBefore = !mBareGround && CopyHead(mBeforeDecals);
  }

  void GrassCover::CaptureBeforeMarks()
  {
    if (mBareGround) {
      mBareGround = false;
      mCapturedBefore = CopyHead(mBeforeDecals);
    }
  }

  void GrassCover::CaptureAfterDecals()
  {
    mBareGround = false;
    if (!mCapturedBefore || ren_Grass <= 0 || !mSupported || mMaskProgram == nullptr) {
      return;
    }
    mCapturedBefore = false;
    // The ground with its decals is what the target holds now; read in place unless it has another size than the copy.
    ID3DRenderTarget::SurfaceHandle after{};
    if (ren_GrassDecalCopies > 0) {
      std::shared_ptr<ID3DRenderTarget> headTarget{};
      if (D3D_GetDevice()->GetWriterLock1(headTarget, mHead); headTarget) {
        (void)headTarget->GetSurface(after);
      }
      if (
        after &&
        (after->GetContext()->width_ != static_cast<std::uint32_t>(mCopyWidth) ||
         after->GetContext()->height_ != static_cast<std::uint32_t>(mCopyHeight))
      ) {
        after.reset();
      }
    }
    const bool inPlace = static_cast<bool>(after);
    if (!inPlace && !CopyHead(mAfterDecals)) {
      return;
    }
    const auto across = static_cast<std::uint32_t>(mView[2] + 1) / 2U;
    const auto down = static_cast<std::uint32_t>(mView[3] + 1) / 2U;
    const std::uint32_t needed = across * down;
    if (mMask == nullptr || needed > mMaskCapacity) {
      scfa::gal::GpuBufferDesc desc{};
      desc.name = "GrassDecalMask";
      desc.stride = sizeof(float);
      desc.capacity = needed;
      desc.shaderWrite = true;
      mMask = mDevice->CreateGpuBuffer(desc);
      mMaskCapacity = (mMask != nullptr) ? needed : 0U;
      if (mMask == nullptr) {
        return;
      }
    }
    ID3DRenderTarget::SurfaceHandle before{};
    (void)mBeforeDecals->GetSurface(before);
    if (!inPlace) {
      (void)mAfterDecals->GetSurface(after);
    }
    if (!before || !after) {
      return;
    }
    GrassConstants constants{};
    constants.viewRect[0] = static_cast<float>(mView[0]);
    constants.viewRect[1] = static_cast<float>(mView[1]);
    constants.viewRect[2] = static_cast<float>(mView[2]);
    constants.viewRect[3] = static_cast<float>(mView[3]);
    constants.look[0] = inPlace ? 1.0f : 0.0f;
    scfa::gal::GpuDispatch mask{};
    mask.program = mMaskProgram.get();
    mask.bindings.constants = &constants;
    mask.bindings.constantBytes = sizeof(constants);
    mask.bindings.writeBuffers[0] = mMask.get();
    mask.bindings.targets[0] = before.get();
    mask.bindings.targets[1] = after.get();
    mask.groupsX = (across + 7U) / 8U;
    mask.groupsY = (down + 7U) / 8U;
    mDevice->DispatchGpuProgram(mask);
    mMaskValid = true;
  }

  namespace
  {
    /**
     * How far a tuft still covers ren_GrassMinPixels, and how high the eye is over the ground or water below it.
     */
    struct TuftReach
    {
      float reach;
      float above;
      float minPixels;
      float pixelsPerUnit; // at distance 1
    };

    TuftReach ReachOf(
      const GeomCamera3& camera,
      CHeightField& field,
      const float waterLevel,
      const int height
    )
    {
      const float tallest = std::clamp(ren_GrassHeight, 0.02f, 0.6f);
      const float minPixels = std::max(ren_GrassMinPixels, 0.5f);
      const float pixelsPerUnit = camera.projection.r[1].y * static_cast<float>(height) * 0.5f;
      const auto& eye = camera.inverseView.r[3];
      const std::int32_t sampleX = std::clamp(static_cast<std::int32_t>(eye.x), 0, field.Width() - 1);
      const std::int32_t sampleZ = std::clamp(static_cast<std::int32_t>(eye.z), 0, field.Height() - 1);
      const float ground = static_cast<float>(*field.GetArrayAt(sampleX, sampleZ)) * (1.0f / 128.0f);
      const float above = std::max(eye.y - std::max(ground, waterLevel), 0.0f);
      return {tallest * pixelsPerUnit / minPixels, above, minPixels, pixelsPerUnit};
    }
  } // namespace

  namespace
  {
    /**
     * The carpet begins at this share of the tufts' reach (the shader's CARPET_FROM): nearer, the tufts are the grass.
     */
    constexpr float kCarpetFrom = 0.2f;

    /**
     * Added in our engine implementation: the longest way from the eye to level ground `above` under it through the
     * view's four corners; infinite when a corner looks over the horizon.
     */
    [[nodiscard]] float FarthestGround(
      const scfa::gal::Matrix& fromClip,
      const float above
    )
    {
      float farthest = 0.0f;
      for (int corner = 0; corner < 4; ++corner) {
        const float nx = (corner & 1) != 0 ? 1.0f : -1.0f;
        const float ny = (corner & 2) != 0 ? 1.0f : -1.0f;
        const auto& r = fromClip.r;
        const float w = nx * r[0].w + ny * r[1].w + 0.5f * r[2].w + r[3].w;
        const float dx = (nx * r[0].x + ny * r[1].x + 0.5f * r[2].x + r[3].x) / w;
        const float dy = (nx * r[0].y + ny * r[1].y + 0.5f * r[2].y + r[3].y) / w;
        const float dz = (nx * r[0].z + ny * r[1].z + 0.5f * r[2].z + r[3].z) / w;
        const float length = std::hypot(dx, dy, dz);
        if (!std::isfinite(length) || !(dy < -1.0e-3f * length)) {
          return std::numeric_limits<float>::infinity();
        }
        farthest = std::max(farthest, above * length / -dy);
      }
      return farthest;
    }
  } // namespace

  bool GrassCover::TuftsInReach(
    const GeomCamera3& camera,
    CHeightField& field,
    const float waterLevel,
    const int height
  )
  {
    const TuftReach at = ReachOf(camera, field, waterLevel, height);
    return std::isfinite(at.reach) && at.above < at.reach && ren_GrassDensity > 0.0f;
  }

  void GrassCover::Render(
    const GeomCamera3& camera,
    scfa::gal::RenderTarget& frame,
    CHeightField& field,
    StratumMaterial* const strata,
    const float waterLevel,
    scfa::gal::GpuBuffer* const sunOnGround,
    const int x,
    const int y,
    const int width,
    const int height
  )
  {
    if (!mSupported || width < 8 || height < 8) {
      return;
    }
    const float tallest = std::clamp(ren_GrassHeight, 0.02f, 0.6f);
    const float density = std::clamp(ren_GrassDensity, 0.0f, 1.0f);
    if (density <= 0.0f) {
      return;
    }
    const auto [reach, above, minPixels, pixelsPerUnit] = ReachOf(camera, field, waterLevel, height);
    const float eyeX = camera.inverseView.r[3].x;
    const float eyeY = camera.inverseView.r[3].y;
    const float eyeZ = camera.inverseView.r[3].z;
    GroundHeights& heights = GroundHeights::Get();
    if (!std::isfinite(reach) || reach <= 0.0f || !heights.Upload(*mDevice, field)) {
      return;
    }
    if (mHeightsShape != heights.Shape()) {
      mHeightsShape = heights.Shape();
      mTufts.reset(); // another map: the cells' memory of this one goes
    }
    // The square round the eye within reach of it over the ground below; no tufts with the camera higher than that
    // (the carpet still shades the meadow).
    const float carpetStrength = std::clamp(ren_GrassCarpet, 0.0f, 1.0f);
    bool tufts = above < reach;
    if (!tufts && (carpetStrength <= 0.0f || mCarpetProgram == nullptr || mCarpetDraw == nullptr)) {
      return;
    }
    const float half = tufts ? std::sqrt(reach * reach - above * above) : 0.0f;
    if (tufts && mTufts == nullptr) {
      scfa::gal::GpuBufferDesc desc{};
      desc.name = "GrassTufts";
      desc.stride = 8U * sizeof(float);
      desc.capacity = kMaxTufts + kMaxStones + kMaxPlants + kMemoryElements;
      desc.shaderWrite = true;
      mTufts = mDevice->CreateGpuBuffer(desc);
      mTuftCapacity = (mTufts != nullptr) ? kMaxTufts : 0U;
      tufts = mTufts != nullptr;
    }
    const float baseCell = std::max(ren_GrassCell, 0.03f);

    GrassConstants constants{};
    constants.inverseViewProjection = EyeRelativeInverseViewProjection(camera);
    constants.viewProjection = camera.viewProjection;
    constants.viewRect[0] = static_cast<float>(x);
    constants.viewRect[1] = static_cast<float>(y);
    constants.viewRect[2] = static_cast<float>(width);
    constants.viewRect[3] = static_cast<float>(height);
    constants.eye[0] = eyeX;
    constants.eye[1] = eyeY;
    constants.eye[2] = eyeZ;
    constants.eye[3] = pixelsPerUnit;
    constants.field[0] = static_cast<float>(heights.Across());
    constants.field[1] = static_cast<float>(heights.Down());
    constants.field[2] = waterLevel;
    constants.field[3] = static_cast<float>(mTuftCapacity);
    constants.tuft[0] = tallest;
    constants.tuft[1] = density;
    constants.tuft[2] = reach;
    // the wind's clock: wall time, so the grass sways with the game paused as trees do in a breeze
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    constants.tuft[3] = static_cast<float>(std::fmod(seconds, 3600.0));
    constants.memory[0] = static_cast<float>(
      std::min(1.0 - std::exp(-std::clamp(seconds - mDrawnAt, 0.0, 1.0) / kMemorySeconds), kMemoryMostAFrame)
    );
    constants.memory[1] = static_cast<float>(kMemoryRings);
    mDrawnAt = seconds;
    constants.wind[0] = 0.866f; // the snow's wind (Weather::RenderGroundSnow)
    constants.wind[1] = 0.5f;
    constants.wind[2] = std::max(ren_GrassWind, 0.0f);
    constants.wind[3] = minPixels;
    constants.look[0] = ren_GrassDebug > 0 ? 1.0f : 0.0f;
    // Added in our engine implementation (docs/modding/MAP_ENVIRONMENT.md): what grows where is read from the
    // ground's colour in the map's own light, or meadows and snow would change with the hour of the day.
    std::copy_n(Environment::Get().GroundShare(), 3, std::begin(constants.hour));
    // the map's sun, so stones and ice (GrassVS) are shaded on their facets; w: whether they are drawn
    if (IWldTerrainRes* const terrain = REN_GetTerrainRes(); terrain != nullptr) {
      moho::math::Vector3f sun = terrain->GetSunDirection();
      sun.Normalize();
      constants.sun[0] = sun.X();
      constants.sun[1] = sun.Y();
      constants.sun[2] = sun.Z();
      const std::array<float, 3> left = GroundLightInShadow(*terrain);
      std::copy(left.begin(), left.end(), std::begin(constants.shade));
      // lying snow is lit in its own way, whichever lighting the ground has
      const std::array<float, 3> onSnow = Weather::Get().SnowCover() > 0.0f ? Weather::SnowInShadow(*terrain) : left;
      std::copy(onSnow.begin(), onSnow.end(), std::begin(constants.snowShade));
    } else {
      constants.sun[1] = 1.0f;
      std::fill(std::begin(constants.shade), std::end(constants.shade), 0.5f);
      std::fill(std::begin(constants.snowShade), std::end(constants.snowShade), 0.5f);
    }
    constants.shade[3] = sunOnGround != nullptr ? 1.0f : 0.0f;
    scfa::gal::GpuBuffer* const sunTerms = sunOnGround != nullptr ? sunOnGround : heights.Buffer();
    const bool stones = ren_GrassStones > 0 && tufts && LoadStoneTextures();
    const bool plants = ren_GrassPlants > 0 && tufts && LoadPlantTextures();
    constants.sun[3] = (stones ? 1.0f : 0.0f) + (plants ? 2.0f : 0.0f);
    constants.rings[0] = baseCell;
    constants.rings[1] = half;
    constants.rings[3] = static_cast<float>(heights.Stride());
    // the decal marks only when they are this view's: same head and the same rectangle
    const bool maskHere =
      mMaskValid && mMask != nullptr && mView[0] == x && mView[1] == y && mView[2] == width && mView[3] == height;
    constants.rings[2] = maskHere ? 1.0f : 0.0f;

    // The map's layer masks and what each layer is, so a tuft grows where the paint is grass and not where the lit
    // colour looks green (a shadow over a meadow would take the grass away).
    ID3DTextureSheet::TextureHandle maskA{};
    ID3DTextureSheet::TextureHandle maskB{};
    if (strata != nullptr && strata->mStratumMask0 != nullptr) {
      (void)strata->mStratumMask0->GetTexture(maskA);
      if (strata->mStratumMask1 != nullptr) {
        (void)strata->mStratumMask1->GetTexture(maskB);
      }
    }
    if (maskA != nullptr) {
      const CStratumMaterial* const layers[9] = {
        &strata->mLowerAlbedoTexture,
        &strata->mStratum0AlbedoTexture,
        &strata->mStratum1AlbedoTexture,
        &strata->mStratum2AlbedoTexture,
        &strata->mStratum3AlbedoTexture,
        &strata->mStratum4AlbedoTexture,
        &strata->mStratum5AlbedoTexture,
        &strata->mStratum6AlbedoTexture,
        &strata->mStratum7AlbedoTexture,
      };
      bool snowLayers = false;
      bool nameless[9]{}; // the name doesn't tell what the layer is
      for (std::size_t index = 0U; index < 9U; ++index) {
        const float relief = layers[index]->mPath.empty() ? 0.5f : TERRAIN_LayerRelief(layers[index]->mPath);
        constants.layers[index] = IsSnowLayer(layers[index]->mPath) ? 2.0f
          : relief <= 0.0f                                          ? 1.0f
          : relief >= 1.0f                                          ? 0.0f
                                                                    : -1.0f;
        snowLayers = snowLayers || constants.layers[index] > 1.5f;
        // A layer whose name doesn't tell is what its own texture looks like, not what the lit frame shows there:
        // an explosion's or a beam's light on a meadow would take the grass away with the green.
        nameless[index] = constants.layers[index] < 0.0f;
        if (nameless[index] && !layers[index]->mPath.empty()) {
          constants.layers[index] = std::clamp((ColourOfLayer(layers[index]->mPath).green - 0.25f) / 0.35f, 0.0f, 1.0f);
        }
      }
      // white ground hides the grass only where there can be snow: a bright light on a meadow is none
      constants.layers[11] = snowLayers || Weather::Get().SnowCover() > 0.0f ? 1.0f : 0.0f;
      if (snowLayers) {
        // The map's own snow is ground, lit as the ground is, until the weather's snow has covered it.
        const float covered = std::clamp((Weather::Get().SnowCover() - 0.25f) / 0.35f, 0.0f, 1.0f);
        for (std::size_t channel = 0U; channel < 3U; ++channel) {
          constants.snowShade[channel] = std::lerp(constants.shade[channel], constants.snowShade[channel], covered);
        }
      }
      // where stones lie (the shader's Stony): thick on rock, sand and dirt, half that where the name doesn't tell,
      // none on what is green or snow
      float sandColour[3] = {0.0f, 0.0f, 0.0f};
      for (std::size_t index = 0U; index < 9U; ++index) {
        if (layers[index]->mPath.empty() || (!nameless[index] && constants.layers[index] > 0.5f)) {
          continue;
        }
        const LayerColour& colour = ColourOfLayer(layers[index]->mPath);
        // olive sand and brown rock read a little green
        const float green = std::clamp((colour.green - 0.3f) / 0.5f, 0.0f, 1.0f);
        constants.stony[index] = (nameless[index] ? 1.0f : 2.0f) * (1.0f - green);
        if (colour.sand) {
          constants.stony[index] += 4.0f;
          for (std::size_t channel = 0U; channel < 3U; ++channel) {
            sandColour[channel] += colour.rgb[channel];
          }
        }
      }
      const float brightest = std::max({sandColour[0], sandColour[1], sandColour[2], 0.001f});
      for (std::size_t channel = 0U; channel < 3U; ++channel) {
        constants.stony[9U + channel] = brightest > 0.001f ? sandColour[channel] / brightest : 1.0f;
      }
      constants.strata[0] = 1.0f;
      constants.strata[1] = static_cast<float>(std::max(field.Width() - 1, 1));
      constants.strata[2] = static_cast<float>(std::max(field.Height() - 1, 1));
      const std::string_view shader(strata->mShaderName.c_str());
      constants.strata[3] = static_cast<float>(TERRAIN_RemappedStrata(shader));
      constants.layers[9] = TERRAIN_EighthStratumIsLayer(shader) ? 1.0f : 0.0f;
      // the second mask only where the shader draws by it: a map of the original shaders may hold anything there
      constants.layers[10] = maskB != nullptr && TERRAIN_BlendsSecondMask(shader) ? 1.0f : 0.0f;
      // Once per map: how the grass reads the layers (1 grass, 0 bare, 2 snow, between 0 and 1 how green the texture
      // of a layer is whose name doesn't tell, -1 a layer without a texture, which counts for nothing).
      char summary[240]{};
      (void)std::snprintf(
        summary,
        sizeof(summary),
        "shader %s, remapped 0x%02X, eighth stratum %s, layers %g %g %g %g %g %g %g %g %g, "
        "stones %.2g %.2g %.2g %.2g %.2g %.2g %.2g %.2g %.2g",
        strata->mShaderName.c_str(),
        static_cast<unsigned>(TERRAIN_RemappedStrata(shader)),
        constants.layers[9] > 0.5f ? "a layer" : "roughness",
        constants.layers[0],
        constants.layers[1],
        constants.layers[2],
        constants.layers[3],
        constants.layers[4],
        constants.layers[5],
        constants.layers[6],
        constants.layers[7],
        constants.layers[8],
        constants.stony[0],
        constants.stony[1],
        constants.stony[2],
        constants.stony[3],
        constants.stony[4],
        constants.stony[5],
        constants.stony[6],
        constants.stony[7],
        constants.stony[8]
      );
      static std::string sLoggedLayers;
      if (sLoggedLayers != summary) {
        sLoggedLayers = summary;
        scfa::Logf("Grass: grows by the map's layers: %s", summary);
      }
    }

    // The meadow past the tufts. Nothing of it in a view whose ground is all near enough for the tufts to be read (with
    // room for ground that lies lower than the eye's own): the pass is left out, as at play height looking down.
    bool carpetHere = carpetStrength > 0.0f && mCarpetProgram != nullptr && mCarpetDraw != nullptr &&
      !(tufts && FarthestGround(constants.inverseViewProjection, above) * 1.15f < kCarpetFrom * reach);
    // tufts and carpet only grow above the water
    const float lowest = std::max(heights.Lowest(), waterLevel);
    GrassCarpetCut carpetCut = GrassCarpetWhole(width, height);
    if (carpetHere && ren_GrassCarpetFar > 0) {
      const double from = static_cast<double>(kCarpetFrom) * reach;
      carpetCut = GrassCarpetFarPart(&constants.inverseViewProjection.r[0].x, eyeY, lowest, from, width, height);
      carpetHere = carpetCut.last > 0;
    }
    const bool carpetTiles = ren_GrassCarpetTiles > 0 && mCarpetTiles != nullptr && mCarpetTilesDraw != nullptr;
    // a tint and a depth per 2x2 pixels, then a mark per 16x16
    const std::uint32_t carpetBlocks =
      ((static_cast<std::uint32_t>(width) + 1U) / 2U) * ((static_cast<std::uint32_t>(height) + 1U) / 2U) * 2U +
      ((static_cast<std::uint32_t>(width) + 15U) / 16U) * ((static_cast<std::uint32_t>(height) + 15U) / 16U);
    if (carpetHere && (mCarpet == nullptr || mCarpetCapacity < carpetBlocks)) {
      scfa::gal::GpuBufferDesc desc{};
      desc.name = "GrassCarpet";
      desc.stride = sizeof(std::uint32_t);
      desc.capacity = carpetBlocks;
      desc.shaderWrite = true;
      mCarpet = mDevice->CreateGpuBuffer(desc);
      mCarpetCapacity = (mCarpet != nullptr) ? carpetBlocks : 0U;
      carpetHere = mCarpet != nullptr;
    }
    scfa::gal::GpuDispatch carpet{};
    if (carpetHere) {
      carpet.program = carpetTiles ? mCarpetTiles.get() : mCarpetProgram.get();
      carpet.bindings.constants = &constants;
      carpet.bindings.constantBytes = sizeof(constants);
      carpet.bindings.writeBuffers[0] = mCarpet.get();
      carpet.bindings.readBuffers[1] = heights.Buffer();
      carpet.bindings.readBuffers[2] = maskHere ? mMask.get() : heights.Buffer();
      carpet.bindings.readBuffers[3] = sunTerms;
      carpet.bindings.targets[0] = &frame;
      carpet.bindings.textures[1] = maskA.get();
      carpet.bindings.extraTexture = maskB != nullptr ? maskB.get() : maskA.get();
      carpet.bindings.readBoundDepth = true;
      carpet.groupsX = (static_cast<std::uint32_t>(width) + 15U) / 16U; // a thread per 2x2 pixels
      carpet.groupsY = (static_cast<std::uint32_t>(GrassCarpetBlockRows(carpetCut.last, height)) + 7U) / 8U;
    }
    // The tufts are drawn into the frame before the carpet is worked out, so what it needs of the ground's colour (only
    // where that can be snow, or without the map's layers) is kept first when the frame is read and not a copy.
    const bool groundKept = carpetHere && tufts && ReadsFrame() && mCarpetGround != nullptr &&
      (constants.strata[0] < 0.5f || constants.layers[11] > 0.0f);
    std::memcpy(constants.carpetWithout, carpetCut.without, sizeof(constants.carpetWithout));
    if (groundKept) {
      constants.grid[1] = static_cast<float>(carpetCut.rows);
      const scfa::gal::RenderProfileScope profile("GrassCarpetGround");
      scfa::gal::GpuDispatch ground = carpet;
      ground.program = mCarpetGround.get();
      ground.bindings.readBoundDepth = false;
      mDevice->DispatchGpuProgram(ground);
    }

    if (tufts) {
      scfa::gal::GpuDispatch clear{};
      clear.program = mClear.get();
      clear.bindings.constants = &constants;
      clear.bindings.constantBytes = sizeof(constants);
      clear.bindings.writeBuffers[0] = mTufts.get();
      clear.bindings.writeBuffers[1] = mArgs.get();
      mDevice->DispatchGpuProgram(clear);

      // Rings round the eye, each twice as wide as the one inside it with cells twice the size, so the tufts lie about
      // as many pixels apart near and far; each ring takes the cells between the inner ring's radius and its own.
      float inner = 0.0f;
      std::uint32_t rings = 0U;
      const float eye[3] = {eyeX, eyeY, eyeZ};
      const GrassGround inView =
        GrassGroundInView(&constants.inverseViewProjection.r[0].x, eye, lowest, heights.Highest(), reach);
      for (std::uint32_t ring = 0U; ring < kMaxRings && inner < half; ++ring) {
        const float cell = baseCell * static_cast<float>(1U << ring);
        const float outer = std::min(cell * static_cast<float>(kRingCellsOut), half);
        const std::uint32_t side = static_cast<std::uint32_t>(std::ceil(2.0f * outer / cell)) + 1U;
        const double first[2] = {std::floor((eyeX - outer) / cell), std::floor((eyeZ - outer) / cell)};
        GrassCells cells{{first[0], first[1]}, {side, side}};
        if (ren_GrassCullView > 0) {
          cells = GrassCellsIn(inView, first, side, cell);
        }
        constants.grid[0] = static_cast<float>(cells.first[0]);
        constants.grid[1] = static_cast<float>(cells.first[1]);
        constants.grid[2] = static_cast<float>(std::max(cells.count[0], cells.count[1]));
        constants.grid[3] = cell;
        constants.look[1] = inner;
        constants.look[2] = outer;
        constants.look[3] = static_cast<float>(ring);

        scfa::gal::GpuDispatch cull{};
        cull.program = mCull.get();
        cull.bindings.constants = &constants;
        cull.bindings.constantBytes = sizeof(constants);
        cull.bindings.writeBuffers[0] = mTufts.get();
        cull.bindings.writeBuffers[1] = mArgs.get();
        cull.bindings.readBuffers[1] = heights.Buffer();
        cull.bindings.readBuffers[2] = maskHere ? mMask.get() : heights.Buffer();
        cull.bindings.readBuffers[3] = sunTerms;
        cull.bindings.targets[0] = &frame;
        cull.bindings.textures[1] = maskA.get();
        cull.bindings.extraTexture = maskB != nullptr ? maskB.get() : maskA.get();
        cull.bindings.readBoundDepth = true;
        cull.groupsX = (cells.count[0] + 7U) / 8U;
        cull.groupsY = (cells.count[1] + 7U) / 8U;
        if (cull.groupsX > 0U && cull.groupsY > 0U) {
          mDevice->DispatchGpuProgram(cull);
        }
        inner = outer;
        ++rings;
      }

      if (ren_GrassDebug > 0) {
        static auto sLoggedAt = std::chrono::steady_clock::time_point{};
        if (const auto now = std::chrono::steady_clock::now(); now - sLoggedAt > std::chrono::seconds(1)) {
          sLoggedAt = now;
          scfa::Logf(
            "Grass: reach %.1f, eye %.1f above the ground, %u rings out to %.1f, cells from %.3f, %.0f pixels a unit "
            "at "
            "1",
            reach,
            above,
            rings,
            inner,
            baseCell,
            pixelsPerUnit
          );
        }
      }

      scfa::gal::GpuDrawCall draw{};
      draw.program = mDraw.get();
      draw.bindings.constants = &constants;
      draw.bindings.constantBytes = sizeof(constants);
      draw.bindings.readBuffers[0] = mTufts.get();
      draw.indirectArgs = mArgs.get();
      if (stones) {
        const scfa::gal::RenderProfileScope profileStones("GroundStones"); // render profile: stones and their shadows
        scfa::gal::GpuDrawCall stone = draw;
        stone.bindings.readBuffers[1] = heights.Buffer();
        stone.bindings.readBuffers[3] = sunTerms;
        for (std::uint32_t list = 0U; list < 2U; ++list) {
          stone.program = mStoneShadowDraw[list].get();
          stone.indirectArgsOffset = (2U + list * 2U) * kDrawArgsBytes;
          mDevice->DrawGpuProgram(stone);
        }
        stone.bindings.textures[0] = mStoneTextures[0].get();
        stone.bindings.textures[1] = mStoneTextures[1].get();
        stone.bindings.extraTexture = mStoneTextures[2].get();
        for (std::uint32_t list = 0U; list < 2U; ++list) {
          stone.program = mStoneDraw[list].get();
          stone.indirectArgsOffset = (1U + list * 2U) * kDrawArgsBytes;
          mDevice->DrawGpuProgram(stone);
        }
      }
      if (plants) {
        const scfa::gal::RenderProfileScope profilePlants("GroundPlants"); // render profile: plants and their shadows
        scfa::gal::GpuDrawCall plant = draw;
        plant.bindings.readBuffers[1] = heights.Buffer();
        plant.bindings.readBuffers[3] = sunTerms;
        for (std::uint32_t list = 0U; list < 2U; ++list) {
          plant.program = mPlantShadowDraw[list].get();
          plant.indirectArgsOffset = (6U + list * 2U) * kDrawArgsBytes;
          mDevice->DrawGpuProgram(plant);
        }
        for (std::uint32_t list = 0U; list < 2U; ++list) {
          plant.program = mPlantDraw[list].get();
          plant.bindings.textures[0] = mPlantTextures[list * 2U].get();
          plant.bindings.textures[1] = mPlantTextures[list * 2U + 1U].get();
          plant.indirectArgsOffset = (5U + list * 2U) * kDrawArgsBytes;
          mDevice->DrawGpuProgram(plant);
        }
      }
      draw.indirectArgsOffset = kTuftArgs;
      draw.indexBuffer = ren_GrassBladeIndices > 0 ? mTuftIndices.get() : nullptr;
      mDevice->DrawGpuProgram(draw);
    }

    // The meadow past the tufts: a factor per pixel from the depth, the layers and the frame, then multiplied in.
    if (!carpetHere) {
      return;
    }
    constants.look[1] = carpetStrength;
    constants.grid[0] = groundKept ? 1.0f : 0.0f;
    constants.grid[1] = static_cast<float>(carpetCut.rows);
    const scfa::gal::RenderProfileScope profile("GrassCarpet"); // FAF instrumentation
    mDevice->DispatchGpuProgram(carpet);

    scfa::gal::GpuDrawCall apply{};
    apply.program = carpetTiles ? mCarpetTilesDraw.get() : mCarpetDraw.get();
    apply.bindings.constants = &constants;
    apply.bindings.constantBytes = sizeof(constants);
    apply.bindings.readBuffers[0] = mCarpet.get();
    apply.vertexCountPerInstance = carpetTiles ? carpet.groupsX * carpet.groupsY * 6U : GrassCarpetCut::kBands * 12U;
    apply.instanceCount = 1U;
    mDevice->DrawGpuProgram(apply);
  }
} // namespace moho

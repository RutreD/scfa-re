// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/render/WreckGround.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <string>
#include <string_view>

#include "scfa/core/utils/Logging.h"
#include "scfa/gal/Device.hpp"
#include "scfa/gal/GpuDriven.h"
#include "moho/console/CConCommand.h"
#include "moho/entity/UserEntity.h"
#include "moho/math/MathReflection.h"
#include "moho/math/VMatrix4.h"
#include "moho/mesh/Mesh.h"
#include "moho/render/BoundDepthSupport.h"
#include "moho/render/GroundHeights.h"
#include "moho/render/GroundPatchShader.h"
#include "moho/render/WRenViewport.h"
#include "moho/render/Weather.h"
#include "moho/render/WreckGroundShader.h"
#include "moho/render/camera/GeomCamera3.h"
#include "moho/render/lights/WreckGlowPatch.h"
#include "moho/resource/RScmResource.h"
#include "moho/resource/blueprints/RMeshBlueprint.h"
#include "moho/sim/CWldMap.h"
#include "moho/sim/CWldSession.h"
#include "moho/sim/STIMap.h"

namespace moho
{
  namespace
  {
    int ren_WreckGround = 1;

    TConVar<int> gTConVar_ren_WreckGround(
      "ren_WreckGround",
      "With ren_WreckGlow: scorched ground under wrecks, melted flecks in it while they are hot, and torn pieces of "
      "metal "
      "round them (1 the default, 0 off). Direct3D 12 and Vulkan",
      &ren_WreckGround
    );

    constexpr std::size_t kMostWrecks = 2048U;
    constexpr std::uint32_t kPiecesPerGroup = 4U; // PIECES_PER_GROUP in PieceVS
    constexpr std::uint32_t kMostGroups = 6U;     // at most 24 scraps round one wreck
    constexpr float kPieceLimit = 0.20f;          // half length in world units
    constexpr float kPiecePixels = 0.95f;         // half length in pixels at the end of the fade
    constexpr float kPlatePixels = 3.5f;          // below this the edge is less than one pixel thick
    constexpr std::uint32_t kPlateVertices = 12U;
    constexpr std::uint32_t kPieceVertices = 60U;
    /**
     * A scorch's grid: cells of one unit or more along a side, for wrecks up to a tank's size and for larger ones.
     */
    constexpr std::uint32_t kSmallCells = 8U;
    constexpr std::uint32_t kLargeCells = 24U;
    constexpr float kScorchReach = 2.1f;    // the shader's SCORCH_REACH
    constexpr float kHotTicks = 90.0f;      // ScfaWreckGlow's
    constexpr std::int32_t kMapTicks = 30;  // made before this: placed by the map
    constexpr double kFadeSeconds = 4.0;    // a scorch whose wreck is gone
    constexpr float kSmallestPixels = 3.0f; // of a wreck's radius on screen

    struct WreckInstance
    {
      float at[2];
      float heat;
      float seed;
      /**
       * Scorches use the radius and strength. Pieces use both half spans, heading and half length instead.
       */
      std::array<float, 4> shape;
    };
    static_assert(sizeof(WreckInstance) == 32, "WreckInstance matches Wreck in the shader");

    /**
     * Take the footprint just once. A world-aligned box grows wider as a long hull turns.
     */
    std::array<float, 4> PieceScatter(
      const MeshInstance& mesh,
      const float radius
    )
    {
      float halfX = radius;
      float halfZ = radius;
      float heading = 0.0f;
      if (const auto resource = mesh.mesh ? mesh.mesh->GetResource(0) : nullptr) {
        const auto size = resource->mBounds.Max - resource->mBounds.Min;
        const float x = 0.5f * std::abs(size.x * mesh.scale.x);
        const float z = 0.5f * std::abs(size.z * mesh.scale.z);
        const auto axis = VAxes3{mesh.endTransform.orient_}.vX;
        if (std::isfinite(x + z) && x > 0.0f && z > 0.0f && axis.x * axis.x + axis.z * axis.z > 0.5f) {
          halfX = std::min(x, radius);
          halfZ = std::min(z, radius);
          heading = std::atan2(axis.z, axis.x);
        }
      }
      return {halfX, halfZ, heading, std::sqrt(halfX * halfZ)};
    }

    struct WreckGroundConstants
    {
      VMatrix4 viewProjection;
      float viewRect[4];
      float eye[4];
      float field[4];
      float sun[4];
      float sunLight[4];
      float skyLight[4];
      float ground[4];
    };
    static_assert(sizeof(WreckGroundConstants) == 176, "WreckGroundConstants matches the shader's cbuffer");

    double Seconds()
    {
      return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }
  } // namespace

  WreckGround& WreckGround::Get()
  {
    static WreckGround sGround;
    return sGround;
  }

  bool WreckGround::IsWreck(
    const UserEntity& entity
  )
  {
    const auto* const blueprint = static_cast<const RMeshBlueprint*>(entity.mVariableData.mMeshBlueprint);
    return blueprint != nullptr && blueprint->mLods.begin() != blueprint->mLods.end() &&
      std::string_view(blueprint->mLods.begin()->mShaderName.c_str()).starts_with("Wreckage");
  }

  bool WreckGround::IsActive()
  {
    if (ren_WreckGround <= 0 || lights::ren_WreckGlow <= 0) {
      return false;
    }
    scfa::gal::Device* const device = scfa::gal::Device::GetInstance();
    if (device == nullptr) {
      return false;
    }
    if (device != mDevice) {
      mDevice = device;
      mWrecks.reset();
      mScorch.reset();
      mEmber.reset();
      mPiece.reset();
      constexpr std::uint32_t kNeeded = scfa::gal::kGpuFeatureVertexPulling | scfa::gal::kGpuFeatureCompute;
      if (BackendReadsBoundDepth(*device) && (device->GetGpuDrivenFeatures() & kNeeded) == kNeeded) {
        const std::string source = std::string(kGroundPatchShaderSource) + kWreckGroundShaderSource;
        scfa::gal::GpuProgramDesc draw{};
        draw.source = source.c_str();
        draw.sourceBytes = source.size();
        draw.colorWriteMask = 0x07U; // alpha is the glow amount and the water mask
        draw.depthTest = true;
        draw.depthFunc = scfa::gal::GpuCompare::LessEqual;
        // Prepare all three together with the shaders, before the first casualty.
        draw.prepareForBoundTargets = true;
        draw.name = "WreckScorch";
        draw.vertexEntry = "ScorchVS";
        draw.pixelEntry = "ScorchPS";
        draw.blend = scfa::gal::GpuBlend::Multiply;
        mScorch = device->CreateGpuProgram(draw);
        draw.name = "WreckEmbers";
        draw.pixelEntry = "EmberPS";
        draw.blend = scfa::gal::GpuBlend::Additive;
        mEmber = device->CreateGpuProgram(draw);
        draw.name = "WreckPieces";
        draw.vertexEntry = "PieceVS";
        draw.pixelEntry = "PiecePS";
        draw.blend = scfa::gal::GpuBlend::Opaque;
        draw.depthWrite = true;
        mPiece = device->CreateGpuProgram(draw);
      }
      mSupported = mScorch != nullptr && mEmber != nullptr && mPiece != nullptr;
      scfa::Logf("Wreck ground: %s on this renderer", mSupported ? "drawn" : "not");
    }
    return mSupported;
  }

  void WreckGround::Add(
    const UserEntity& entity,
    const std::int32_t madeAt
  )
  {
    if (madeAt <= kMapTicks || !IsWreck(entity)) {
      return;
    }
    mRecords.push_back(Record{.entity = &entity, .madeAt = madeAt});
  }

  void WreckGround::Remove(
    const UserEntity& entity
  )
  {
    for (Record& record : mRecords) {
      if (record.entity == &entity) {
        const MeshInstance* const mesh = entity.GetMeshInstance();
        record.placed = record.placed && mesh != nullptr && mesh->isHidden == 0; // gone unseen: nothing to fade
        record.entity = nullptr;
        record.goneAt = Seconds();
      }
    }
  }

  void WreckGround::Render(
    const GeomCamera3& camera,
    const STIMap& map,
    scfa::gal::GpuBuffer* const sunOnGround,
    const int x,
    const int y,
    const int width,
    const int height
  )
  {
    const double now = Seconds();
    const CWldSession* const session = WLD_GetActiveSession();
    if (session != mSession) {
      mSession = session; // the scorches still fading are another game's
      std::erase_if(mRecords, [](const Record& record) {
        return record.entity == nullptr;
      });
    }
    std::erase_if(mRecords, [now](const Record& record) {
      return record.entity == nullptr && (!record.placed || now - record.goneAt > kFadeSeconds);
    });
    if (mRecords.empty() || session == nullptr || width < 8 || height < 8) {
      return;
    }
    IWldTerrainRes* const terrain = REN_GetTerrainRes();
    if (map.mHeightField == nullptr) {
      return;
    }
    CHeightField& field = *map.mHeightField;
    GroundHeights& heights = GroundHeights::Get();
    if (terrain == nullptr || !heights.Upload(*mDevice, field)) {
      return;
    }

    const auto& eye = camera.inverseView.r[3];
    const float pixelsPerUnit = camera.projection.r[1].y * static_cast<float>(height) * 0.5f;
    const float tick = static_cast<float>(session->mGameTick) + MeshInstance::sCurrentInterpolant;
    const float snow = Weather::Get().SnowCover();

    struct Seen
    {
      const Record* record;
      float heat;
      float strength;
      float away;
    };
    static std::vector<Seen> sSeen;
    sSeen.clear();
    for (Record& record : mRecords) {
      const MeshInstance* const mesh = record.entity != nullptr ? record.entity->GetMeshInstance() : nullptr;
      if (record.entity != nullptr && (mesh == nullptr || mesh->isHidden != 0)) {
        continue; // the player's army doesn't see the wreck, so nothing may give its place away
      }
      if (mesh != nullptr && !record.placed) {
        const moho::math::AxisAlignedBox3f box = mesh->GetSweptAlignedBox();
        const float across = std::max(box.Max.x - box.Min.x, box.Max.z - box.Min.z) * 0.5f;
        if (!std::isfinite(across) || across <= 0.0f) {
          continue;
        }
        record.at[0] = (box.Max.x + box.Min.x) * 0.5f;
        record.at[2] = (box.Max.z + box.Min.z) * 0.5f;
        record.at[1] = field.GetElevation(record.at[0], record.at[2]); // a hull may reach below the ground
        record.radius = std::clamp(across, 0.4f, 9.0f);
        record.seed = std::fmod(std::fabs(record.at[0] * 0.7548f + record.at[2] * 0.5698f), 1.0f);
        record.scatter = PieceScatter(*mesh, record.radius);
        record.placed = true;
      }
      if (!record.placed || record.at[1] < map.GetWaterElevationAt(record.at[0], record.at[2])) {
        continue;
      }
      const float away = std::hypot(record.at[0] - eye.x, record.at[1] - eye.y, record.at[2] - eye.z);
      if (record.radius * pixelsPerUnit < kSmallestPixels * away) {
        continue;
      }
      moho::math::Sphere3f around{};
      around.Center = {record.at[0], record.at[1], record.at[2]};
      around.Radius = record.radius * kScorchReach + 1.0f;
      if (!camera.solid2.Intersects(around)) {
        continue;
      }
      const float age = std::max(tick - static_cast<float>(record.madeAt), 0.0f);
      Seen seen{};
      seen.record = &record;
      seen.heat = std::clamp(1.0f - age / kHotTicks, 0.0f, 1.0f);
      // in over the first half second, under the blast; out when the wreck is gone; under snow that fell since
      const float gone = record.entity != nullptr ? 0.0f : static_cast<float>((now - record.goneAt) / kFadeSeconds);
      seen.strength = std::min(age / 5.0f, 1.0f) * std::clamp(1.0f - gone, 0.0f, 1.0f) *
        (1.0f - 0.85f * snow * std::clamp((age - 300.0f) / 600.0f, 0.0f, 1.0f));
      seen.away = away;
      sSeen.push_back(seen);
    }
    if (sSeen.empty()) {
      return;
    }
    // the nearest, when there are too many; then the small ones first, each with a grid of its size
    const auto nearer = [](const Seen& a, const Seen& b) {
      return a.away < b.away;
    };
    if (sSeen.size() > kMostWrecks) {
      std::nth_element(sSeen.begin(), sSeen.begin() + static_cast<std::ptrdiff_t>(kMostWrecks), sSeen.end(), nearer);
      sSeen.resize(kMostWrecks);
    }
    const auto isSmall = [](const Seen& seen) {
      return 2.0f * kScorchReach * seen.record->radius + 1.0f <= static_cast<float>(kSmallCells);
    };
    const auto firstLarge = std::partition(sSeen.begin(), sSeen.end(), isSmall);
    // Scorches first, then groups of scraps, all in the same upload.
    static std::vector<WreckInstance> sList;
    sList.clear();
    for (const Seen& seen : sSeen) {
      const Record& r = *seen.record;
      sList.push_back({{r.at[0], r.at[2]}, seen.heat, r.seed, {r.radius, seen.strength}});
    }
    const auto small = static_cast<std::uint32_t>(firstLarge - sSeen.begin());
    const auto large = static_cast<std::uint32_t>(sSeen.end() - firstLarge);
    const bool anyHot = std::any_of(sSeen.begin(), sSeen.end(), [](const Seen& seen) {
      return seen.heat > 0.0f;
    });
    // Pack four scraps of a similar size together. A factory next to a tank needn't make the tank
    // submit a factory's worth of vertices. The small groups drop out first as the camera pulls back.
    static std::vector<WreckInstance> sPlates;
    sPlates.clear();
    for (const Seen& seen : sSeen) {
      const Record& r = *seen.record;
      if (r.entity == nullptr) {
        continue;
      }
      const float span = r.scatter[3];
      // Let small tanks keep a few legible plates without giving them the same size as a factory's.
      float length = std::min({kPieceLimit, 0.024f + 0.105f * std::sqrt(span), 0.30f * span});
      const auto groups = std::min(kMostGroups, static_cast<std::uint32_t>(1.2f + 1.35f * span + r.seed));
      // Allow for the near edge of the scatter. The shader fades each piece at its own centre.
      const float nearEdge = seen.away - r.radius * kScorchReach;
      float seed = r.seed;
      for (std::uint32_t group = 0U; group < groups; ++group) {
        const float projected = length * pixelsPerUnit;
        if (projected <= kPiecePixels * nearEdge) {
          break;
        }
        auto& list = projected <= kPlatePixels * nearEdge ? sPlates : sList;
        list.push_back({{r.at[0], r.at[2]}, seen.heat, seed, {r.scatter[0], r.scatter[1], r.scatter[2], length}});
        length *= 0.71f;
        seed += 0.292893f;
        if (seed >= 1.0f) {
          seed -= 1.0f;
        }
      }
    }
    const auto firstPlate = static_cast<std::uint32_t>(sList.size());
    sList.insert(sList.end(), sPlates.begin(), sPlates.end());

    if (mWrecks == nullptr) {
      scfa::gal::GpuBufferDesc desc{};
      desc.name = "GroundWrecks";
      desc.stride = sizeof(WreckInstance);
      desc.capacity = static_cast<std::uint32_t>(kMostWrecks * (1U + kMostGroups));
      mWrecks = mDevice->CreateGpuBuffer(desc);
      if (mWrecks == nullptr) {
        return;
      }
    }
    mDevice->UpdateGpuBuffer(*mWrecks, 0U, static_cast<std::uint32_t>(sList.size()), sList.data());

    WreckGroundConstants constants{};
    constants.viewProjection = camera.viewProjection;
    constants.viewRect[0] = static_cast<float>(x);
    constants.viewRect[1] = static_cast<float>(y);
    constants.viewRect[2] = static_cast<float>(width);
    constants.viewRect[3] = static_cast<float>(height);
    constants.eye[0] = eye.x;
    constants.eye[1] = eye.y;
    constants.eye[2] = eye.z;
    constants.eye[3] = pixelsPerUnit;
    constants.field[0] = static_cast<float>(heights.Across());
    constants.field[1] = static_cast<float>(heights.Down());
    constants.field[2] = static_cast<float>(heights.Stride());
    moho::math::Vector3f sun = terrain->GetSunDirection();
    sun.Normalize();
    constants.sun[0] = sun.X();
    constants.sun[1] = sun.Y();
    constants.sun[2] = sun.Z();
    constants.sun[3] = sunOnGround != nullptr ? 1.0f : 0.0f;
    // as the terrain and mesh shaders light a surface: the lit share of the fill colour goes with the light
    const moho::math::Vector3f sunColour = terrain->GetSunColor();
    const moho::math::Vector3f sky = terrain->GetSunAmbience();
    const moho::math::Vector3f fill = terrain->GetShadowFillColor();
    const float strength = terrain->GetLightingMultiplier();
    const float suns[3] = {sunColour.X(), sunColour.Y(), sunColour.Z()};
    const float skies[3] = {sky.X(), sky.Y(), sky.Z()};
    const float fills[3] = {fill.X(), fill.Y(), fill.Z()};
    for (int channel = 0; channel < 3; ++channel) {
      constants.sunLight[channel] = std::max((strength - fills[channel]) * suns[channel], 0.0f);
      constants.skyLight[channel] = strength * skies[channel] + fills[channel] * (1.0f - skies[channel]);
    }
    constants.ground[0] = Weather::Get().SnowHeight();
    constants.ground[1] = kPieceLimit;
    constants.ground[2] = kPiecePixels;

    scfa::gal::GpuDrawCall draw{};
    draw.bindings.constants = &constants;
    draw.bindings.constantBytes = sizeof(constants);
    draw.bindings.readBuffers[0] = mWrecks.get();
    draw.bindings.readBuffers[1] = heights.Buffer();
    draw.bindings.readBuffers[3] = sunOnGround != nullptr ? sunOnGround : heights.Buffer();
    const auto ground = [&](scfa::gal::GpuProgram& program) {
      draw.program = &program;
      const auto stretch = [&](const std::uint32_t first, const std::uint32_t count, const std::uint32_t cells) {
        if (count == 0U) {
          return;
        }
        constants.field[3] = static_cast<float>(first);
        constants.sunLight[3] = static_cast<float>(cells);
        draw.vertexCountPerInstance = cells * cells * 6U;
        draw.instanceCount = count;
        mDevice->DrawGpuProgram(draw);
      };
      stretch(0U, small, kSmallCells);
      stretch(small, large, kLargeCells);
    };
    ground(*mScorch);
    if (anyHot) {
      ground(*mEmber);
    }
    const auto pieces = [&](const std::uint32_t first, const std::uint32_t count, const std::uint32_t vertices) {
      if (count == 0U) {
        return;
      }
      constants.field[3] = static_cast<float>(first);
      draw.program = mPiece.get();
      draw.vertexCountPerInstance = vertices;
      draw.instanceCount = count * kPiecesPerGroup;
      mDevice->DrawGpuProgram(draw);
    };
    pieces(small + large, firstPlate - small - large, kPieceVertices);
    pieces(firstPlate, static_cast<std::uint32_t>(sPlates.size()), kPlateVertices);
  }
} // namespace moho

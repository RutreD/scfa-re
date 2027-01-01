// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/render/UnitWet.h"

#include <algorithm>
#include <cmath>
#include <string>

#include "scfa/core/utils/Logging.h"
#include "scfa/gal/Device.hpp"
#include "scfa/gal/GpuDriven.h"
#include "scfa/gal/RenderProfiler.h"
#include "moho/console/CConCommand.h"
#include "moho/math/MathReflection.h"
#include "moho/mesh/Mesh.h"
#include "moho/render/BoundDepthSupport.h"
#include "moho/render/GroundHeights.h"
#include "moho/render/UnitWetShader.h"
#include "moho/render/WRenViewport.h"
#include "moho/render/Weather.h"
#include "moho/render/camera/EyeRelative.h"
#include "moho/render/camera/GeomCamera3.h"
#include "moho/render/environment/Environment.h"
#include "moho/sim/CWldMap.h"
#include "moho/sim/CWldSession.h"
#include "moho/sim/STIMap.h"

namespace moho
{
  int ren_UnitWet = 0;

  namespace
  {
    TConVar<int> gTConVar_ren_UnitWet(
      "ren_UnitWet",
      "Units that come out of the water are wet and glossy for a while, and water runs and falls from them (1); 0 off, "
      "the default. Direct3D 12 and Vulkan",
      &ren_UnitWet
    );
    float ren_UnitWetSeconds = 20.0f;
    TConVar<float> gTConVar_ren_UnitWetSeconds(
      "ren_UnitWetSeconds",
      "ren_UnitWet: how long a unit takes to dry, in seconds of game time, 1 to 300 (20 the default)",
      &ren_UnitWetSeconds
    );
    float ren_UnitWetDark = 0.42f;
    TConVar<float> gTConVar_ren_UnitWetDark(
      "ren_UnitWetDark",
      "ren_UnitWet: how much darker wet paint is, 0 to 0.8 (0.42 the default)",
      &ren_UnitWetDark
    );
    float ren_UnitWetColour = 0.8f;
    TConVar<float> gTConVar_ren_UnitWetColour(
      "ren_UnitWetColour",
      "ren_UnitWet: how much deeper the colour of wet paint is, 0 to 2 (0.8 the default)",
      &ren_UnitWetColour
    );
    float ren_UnitWetGloss = 2.6f;
    TConVar<float> gTConVar_ren_UnitWetGloss(
      "ren_UnitWetGloss",
      "ren_UnitWet: how strongly wet paint mirrors the sky and the sun, 0 to 4; 1 as in rain (2.6 the default)",
      &ren_UnitWetGloss
    );
    float ren_UnitWetDrops = 2.0f;
    TConVar<float> gTConVar_ren_UnitWetDrops(
      "ren_UnitWetDrops",
      "ren_UnitWet: how many drops fall from a unit, 0 (none) to 4 (2 the default)",
      &ren_UnitWetDrops
    );

    constexpr std::size_t kMostUnits = 64U;
    constexpr std::size_t kMostSpots = 384U;
    constexpr float kFalls = 4.9f;           // the units that a drop's speed grows by in a second
    constexpr float kDropWide = 0.027f;      // world units, as DropVS has them on average
    constexpr float kLeastPixels = 3.0f;     // of a unit's radius or a damp patch's on the screen
    constexpr std::uint32_t kKeepGroup = 8U; // pixels along a side of WetKeepCS's groups
    constexpr std::uint32_t kHullVertices = 36U;
    /**
     * A damp patch's grid: cells of one unit or more along a side, under units up to a tank's size and larger ones.
     */
    constexpr std::uint32_t kSmallCells = 4U;
    constexpr std::uint32_t kLargeCells = 10U;

    struct WetUnit
    {
      std::array<float, 3> centre;
      float water;
      std::array<float, 3> right;
      float halfRight;
      std::array<float, 3> up;
      float halfUp;
      std::array<float, 3> ahead;
      float halfAhead;
      std::array<float, 3> origin;
      float reach;
      std::array<float, 3> velocity;
      float level;
      float topAge;
      float lowAge;
      float strength;
      float whole;
      float pour;
      float drops;
      float seed;
      float unused;
    };
    static_assert(sizeof(WetUnit) == 128, "WetUnit matches the shader's");

    struct WetSpot
    {
      float x;
      float z;
      float radius;
      float damp;
      float water;
      float seed;
      std::array<float, 2> unused;
    };
    static_assert(sizeof(WetSpot) == 32, "WetSpot matches the shader's Spot");

    /**
     * A unit to draw in this view.
     */
    struct InView
    {
      WetUnit unit;
      unitwet::Area area;
      float away;
    };

    std::vector<InView> gInView;
    std::vector<WetUnit> gUnits;
    std::vector<WetSpot> gSpots;
    std::vector<unitwet::Area> gAreas;
    std::uint32_t gSmallSpots = 0U;

    [[nodiscard]] std::array<float, 3> Triple(
      const math::Vector3f& v
    ) noexcept
    {
      return {v.x, v.y, v.z};
    }

    [[nodiscard]] float Dot(
      const math::Vector3f& a,
      const math::Vector3f& b
    ) noexcept
    {
      return a.x * b.x + a.y * b.y + a.z * b.z;
    }

    /**
     * The pixels of the view that a unit's box covers, with room for the neighbours its slopes are worked out from: all
     * of them when a corner is behind the eye.
     */
    [[nodiscard]] unitwet::Area AreaOf(
      const WetUnit& unit,
      const scfa::gal::Matrix& toClip,
      const int width,
      const int height
    )
    {
      constexpr float kRoom = 2.0f;
      const auto across = static_cast<float>(width);
      const auto down = static_cast<float>(height);
      float low[2] = {across, down};
      float high[2] = {0.0f, 0.0f};
      for (unsigned int corner = 0U; corner < 8U; ++corner) {
        const float a = (corner & 1U) != 0U ? unit.halfRight : -unit.halfRight;
        const float b = (corner & 2U) != 0U ? unit.halfUp : -unit.halfUp;
        const float c = (corner & 4U) != 0U ? unit.halfAhead : -unit.halfAhead;
        float p[3];
        for (std::size_t axis = 0U; axis < 3U; ++axis) {
          p[axis] = unit.centre[axis] + unit.right[axis] * a + unit.up[axis] * b + unit.ahead[axis] * c;
        }
        const auto& r = toClip.r;
        const float w = p[0] * r[0].w + p[1] * r[1].w + p[2] * r[2].w + r[3].w;
        if (!(w > 0.05f)) {
          return {.left = 0, .top = 0, .right = width, .bottom = height};
        }
        const float clipX = p[0] * r[0].x + p[1] * r[1].x + p[2] * r[2].x + r[3].x;
        const float clipY = p[0] * r[0].y + p[1] * r[1].y + p[2] * r[2].y + r[3].y;
        const float at[2] = {(clipX / w * 0.5f + 0.5f) * across, (0.5f - clipY / w * 0.5f) * down};
        for (int axis = 0; axis < 2; ++axis) {
          low[axis] = std::min(low[axis], at[axis]);
          high[axis] = std::max(high[axis], at[axis]);
        }
      }
      return {
        .left = static_cast<int>(std::clamp(low[0] - kRoom, 0.0f, across)),
        .top = static_cast<int>(std::clamp(low[1] - kRoom, 0.0f, down)),
        .right = static_cast<int>(std::clamp(high[0] + kRoom + 1.0f, 0.0f, across)),
        .bottom = static_cast<int>(std::clamp(high[1] + kRoom + 1.0f, 0.0f, down))
      };
    }

    [[nodiscard]] float DrySeconds() noexcept
    {
      return std::clamp(ren_UnitWetSeconds, 1.0f, 300.0f);
    }

    /**
     * What of this look the rain leaves over: it has its own on hulls and ground.
     */
    [[nodiscard]] float OutOfRain()
    {
      return std::clamp(1.0f - Weather::Get().Wetness(), 0.0f, 1.0f);
    }
  } // namespace

  UnitWet& UnitWet::Get()
  {
    static UnitWet sWet;
    return sWet;
  }

  bool UnitWet::IsActive()
  {
    scfa::gal::Device* const device = scfa::gal::Device::GetInstance();
    if (ren_UnitWet <= 0 || device == nullptr) {
      mRecords.clear();
      return false;
    }
    if (device != mDevice) {
      static_assert(sizeof(Constants) == 288, "Constants matches the shader's cbuffer");
      mDevice = device;
      mUnits.reset();
      mSpots.reset();
      mKept.reset();
      mKeptCapacity = 0U;
      mKeep.reset();
      mHull.reset();
      mDrop.reset();
      mDamp.reset();
      constexpr std::uint32_t kNeeded = scfa::gal::kGpuFeatureVertexPulling | scfa::gal::kGpuFeatureCompute;
      if (BackendReadsBoundDepth(*device) && (device->GetGpuDrivenFeatures() & kNeeded) == kNeeded) {
        const std::string units = std::string(kGroundPatchShaderSource) + kUnitWetShaderSource;
        const std::string ground = std::string(kGroundPatchShaderSource) + kUnitWetGroundShaderSource;
        scfa::gal::GpuProgramDesc keep{};
        keep.name = "UnitWetKeep";
        keep.source = units.c_str();
        keep.sourceBytes = units.size();
        keep.computeEntry = "WetKeepCS";
        mKeep = device->CreateGpuProgram(keep);

        scfa::gal::GpuProgramDesc draw{};
        draw.colorWriteMask = 0x07U; // alpha is the glow amount and the water mask
        draw.depthTest = true;
        draw.prepareForBoundTargets = true; // before the first unit comes out
        draw.source = units.c_str();
        draw.sourceBytes = units.size();
        draw.name = "UnitWetHull";
        draw.vertexEntry = "WetVS";
        draw.pixelEntry = "WetPS";
        draw.blend = scfa::gal::GpuBlend::PremultipliedOver;
        draw.depthFunc = scfa::gal::GpuCompare::GreaterEqual; // the far sides of the box, behind what it holds
        mHull = device->CreateGpuProgram(draw);
        draw.name = "UnitWetDrops";
        draw.vertexEntry = "DropVS";
        draw.pixelEntry = "DropPS";
        draw.blend = scfa::gal::GpuBlend::AlphaBlend;
        draw.depthFunc = scfa::gal::GpuCompare::LessEqual;
        mDrop = device->CreateGpuProgram(draw);
        draw.name = "UnitWetGround";
        draw.source = ground.c_str();
        draw.sourceBytes = ground.size();
        draw.vertexEntry = "DampVS";
        draw.pixelEntry = "DampPS";
        draw.blend = scfa::gal::GpuBlend::Multiply;
        mDamp = device->CreateGpuProgram(draw);
      }
      mSupported = mKeep != nullptr && mHull != nullptr && mDrop != nullptr && mDamp != nullptr;
      scfa::Logf("Wet units: %s on this renderer", mSupported ? "drawn" : "not");
    }
    return mSupported;
  }

  void UnitWet::Remove(
    const MeshInstance& unit
  )
  {
    if (!mRecords.empty()) {
      mRecords.erase(&unit);
    }
  }

  float UnitWet::Seen::Away(
    const math::Vector3f& middle,
    const float radius,
    const float pixels
  ) const
  {
    const auto& eye = camera.inverseView.r[3];
    const float away = std::hypot(middle.x - eye.x, middle.y - eye.y, middle.z - eye.z);
    moho::math::Sphere3f around{};
    around.Center = middle;
    around.Radius = radius;
    return radius * pixelsPerUnit >= pixels * away && camera.solid2.Intersects(around) ? std::max(away, 0.01f) : -1.0f;
  }

  /**
   * Moves the water of every unit in the view on to `now`, and lists those that show some.
   */
  void UnitWet::Follow(
    const MeshRenderer& meshes,
    const STIMap& map,
    const Seen& seen,
    const double now
  )
  {
    const scfa::gal::CpuProfileScope profile("UnitWetFollow");
    gInView.clear();
    ++mView;
    const float drySeconds = DrySeconds();
    const float outOfRain = OutOfRain();
    for (const MeshBatchBucket& bucket : meshes.meshes) {
      // units alone have a pose
      if (bucket.second.empty() || bucket.first.mIsStaticPose == 0U) {
        continue;
      }
      for (MeshInstance* const unit : bucket.second) {
        unit->UpdateInterpolatedFields();
        const math::Box3f& box = unit->box;
        const float water = map.GetWaterElevationAt(box.Center.x, box.Center.z);
        const bool inWater = unit->yMin <= water;
        if (!inWater && mRecords.empty()) {
          continue;
        }
        auto found = mRecords.find(unit);
        if (found == mRecords.end()) {
          if (!inWater) {
            continue;
          }
          found = mRecords.try_emplace(unit).first;
          found->second.seed = std::fmod(static_cast<float>(mMade++ % 4096U) * 0.6180340f, 1.0f);
        }
        Record& record = found->second;
        if (record.view == mView) {
          continue; // the picture holds it twice, as where one detail level gives way to another
        }
        record.view = mView;

        const math::Vector3f& at = unit->interpolatedPosition;
        const math::Vector3f& up = box.Axis[1];
        const math::Vector3f fromOrigin{box.Center.x - at.x, box.Center.y - at.y, box.Center.z - at.z};
        const float middle = Dot(fromOrigin, up);
        const unitwet::Stance stance{
          .depth = water - at.y, .bottom = middle - box.Extent[1], .top = middle + box.Extent[1]
        };
        const auto step = static_cast<float>(now - record.seenAt);
        if (record.seenAt < 0.0) {
          record.at = at;
          record.seenAt = now;
        } else if (step > 0.0f) {
          const math::Vector3f moved{at.x - record.at.x, at.y - record.at.y, at.z - record.at.z};
          if (Dot(moved, moved) > (3.0f + 10.0f * step) * (3.0f + 10.0f * step)) {
            // put somewhere else: it didn't come out of this water
            record.wetness = {};
            record.trail = {};
            record.velocity = {};
          } else {
            const float share = 1.0f - std::exp(-step / 0.3f);
            record.velocity.x += (moved.x / step - record.velocity.x) * share;
            record.velocity.y += (moved.y / step - record.velocity.y) * share;
            record.velocity.z += (moved.z / step - record.velocity.z) * share;
          }
          record.at = at;
          record.seenAt = now;
        }
        unitwet::Wetness& wetness = record.wetness;
        wetness.Advance(stance, now, drySeconds);
        const float tall = stance.Tall();
        const float strength = wetness.Strength(tall);
        const float pour = wetness.Pour(tall);

        // What falls from it wets the ground that it stands on or has just crossed.
        const float falling = pour * unitwet::Drip(wetness.LowAge());
        if (falling > 0.0f && step > 0.0f) {
          const float ground = map.mHeightField->GetElevation(box.Center.x, box.Center.z);
          if (ground > water + 0.02f && unit->yMin < ground + 0.5f) {
            const float speed = std::hypot(record.velocity.x, record.velocity.z);
            const float radius = std::clamp(0.9f * std::max(box.Extent[0], box.Extent[2]) + 0.2f, 0.35f, 4.5f);
            const float apart = std::max(0.7f * radius, 0.4f * speed);
            record.trail.Wet(box.Center.x, box.Center.z, std::max(radius, 0.6f * apart), falling, apart, now);
          }
        }
        if (strength <= 0.0f) {
          if (!inWater && !record.trail.Any(now, drySeconds)) {
            mRecords.erase(found);
          }
          continue;
        }
        const float shown = strength * outOfRain;
        const bool drips = pour > 0.0f && wetness.LowAge() < unitwet::kDripLast;
        if (shown < 0.01f && !drips) {
          continue;
        }
        const float radius = std::hypot(box.Extent[0], box.Extent[1], box.Extent[2]);
        const float away = seen.Away(box.Center, radius, kLeastPixels);
        if (away < 0.0f) {
          continue;
        }
        // a little room round the box, for what moves on the unit
        const auto half = [&](const int axis) {
          return box.Extent[axis] * 1.05f + 0.05f;
        };
        InView& view = gInView.emplace_back();
        view.away = away;
        view.unit = WetUnit{
          .centre = Triple(box.Center),
          .water = water,
          .right = Triple(box.Axis[0]),
          .halfRight = half(0),
          .up = Triple(up),
          .halfUp = half(1),
          .ahead = Triple(box.Axis[2]),
          .halfAhead = half(2),
          .origin = Triple(at),
          .reach = wetness.Line(),
          .velocity = Triple(record.velocity),
          .level = wetness.Level(),
          .topAge = wetness.TopAge(),
          .lowAge = wetness.LowAge(),
          .strength = shown,
          .whole = wetness.Whole(stance),
          .pour = pour,
          .drops = 0.0f,
          .seed = record.seed,
          .unused = 0.0f
        };
        if (drips) {
          view.unit.drops = static_cast<float>(unitwet::DropsOf(
            box.Extent[0], box.Extent[2], kDropWide * seen.pixelsPerUnit / away, std::min(ren_UnitWetDrops, 4.0f)
          ));
        }
      }
    }
    if (gInView.size() > kMostUnits) {
      const auto nearer = [](const InView& a, const InView& b) {
        return a.away < b.away;
      };
      std::nth_element(gInView.begin(), gInView.begin() + kMostUnits, gInView.end(), nearer);
      gInView.resize(kMostUnits);
    }
    SCFA_PROFILE_COUNT("wet.units", static_cast<std::int64_t>(gInView.size()));
  }

  /**
   * Lists the damp ground in the view, small patches first. What the player doesn't see now has none.
   */
  void UnitWet::GatherDamp(
    const STIMap& map,
    const Seen& seen,
    const double now
  )
  {
    gSpots.clear();
    gSmallSpots = 0U;
    const float left = OutOfRain() * std::clamp(1.0f - Weather::Get().SnowCover(), 0.0f, 1.0f);
    const float drySeconds = DrySeconds();
    if (left < 0.01f) {
      return;
    }
    for (const auto& [unit, record] : mRecords) {
      if (unit->isHidden != 0 || !record.trail.Any(now, drySeconds)) {
        continue;
      }
      float seed = record.seed;
      for (const unitwet::DampTrail::Spot& spot : record.trail.Spots()) {
        seed = seed < 0.62f ? seed + 0.38f : seed - 0.62f;
        const float damp = unitwet::DampTrail::Damp(spot, now, drySeconds) * left;
        if (damp < 0.01f || gSpots.size() >= kMostSpots) {
          continue;
        }
        const math::Vector3f middle{spot.x, map.mHeightField->GetElevation(spot.x, spot.z), spot.z};
        if (seen.Away(middle, spot.radius, kLeastPixels) < 0.0f) {
          continue;
        }
        gSpots.push_back({
          .x = spot.x,
          .z = spot.z,
          .radius = spot.radius,
          .damp = damp,
          .water = map.GetWaterElevationAt(spot.x, spot.z),
          .seed = seed,
          .unused = {},
        });
      }
    }
    const auto firstLarge = std::partition(gSpots.begin(), gSpots.end(), [](const WetSpot& spot) {
      return 2.0f * spot.radius + 1.0f <= static_cast<float>(kSmallCells);
    });
    gSmallSpots = static_cast<std::uint32_t>(firstLarge - gSpots.begin());
  }

  void UnitWet::DrawDamp()
  {
    if (mSpots == nullptr) {
      scfa::gal::GpuBufferDesc desc{};
      desc.name = "UnitWetSpots";
      desc.stride = sizeof(WetSpot);
      desc.capacity = static_cast<std::uint32_t>(kMostSpots);
      mSpots = mDevice->CreateGpuBuffer(desc);
      if (mSpots == nullptr) {
        return;
      }
    }
    const auto all = static_cast<std::uint32_t>(gSpots.size());
    mDevice->UpdateGpuBuffer(*mSpots, 0U, all, gSpots.data());
    Constants constants = mConstants;
    scfa::gal::GpuDrawCall draw{};
    draw.program = mDamp.get();
    draw.bindings.constants = &constants;
    draw.bindings.constantBytes = sizeof(constants);
    draw.bindings.readBuffers[0] = mSpots.get();
    draw.bindings.readBuffers[1] = GroundHeights::Get().Buffer();
    const auto stretch = [&](const std::uint32_t first, const std::uint32_t count, const std::uint32_t cells) {
      if (count == 0U) {
        return;
      }
      constants.field[3] = static_cast<float>(first);
      constants.drops[0] = static_cast<float>(cells);
      draw.vertexCountPerInstance = cells * cells * 6U;
      draw.instanceCount = count;
      mDevice->DrawGpuProgram(draw);
    };
    stretch(0U, gSmallSpots, kSmallCells);
    stretch(gSmallSpots, all - gSmallSpots, kLargeCells);
  }

  /**
   * Uploads the units, keeps the pixels they cover and wets them. False when a buffer can't be had.
   */
  bool UnitWet::DrawHulls(
    scfa::gal::RenderTarget& frame,
    const std::uint32_t width,
    const std::uint32_t height
  )
  {
    if (mUnits == nullptr) {
      scfa::gal::GpuBufferDesc desc{};
      desc.name = "UnitWetUnits";
      desc.stride = sizeof(WetUnit);
      desc.capacity = static_cast<std::uint32_t>(kMostUnits);
      mUnits = mDevice->CreateGpuBuffer(desc);
    }
    if (mKept == nullptr || mKeptCapacity < width * height) {
      scfa::gal::GpuBufferDesc desc{};
      desc.name = "UnitWetKept";
      desc.stride = 2U * sizeof(std::uint32_t);
      desc.capacity = width * height;
      desc.shaderWrite = true;
      mKept = mDevice->CreateGpuBuffer(desc);
      mKeptCapacity = mKept != nullptr ? desc.capacity : 0U;
    }
    if (mUnits == nullptr || mKept == nullptr) {
      return false;
    }
    mDevice->UpdateGpuBuffer(*mUnits, 0U, static_cast<std::uint32_t>(gUnits.size()), gUnits.data());

    Constants constants = mConstants;
    scfa::gal::GpuDispatch keep{};
    keep.program = mKeep.get();
    keep.bindings.constants = &constants;
    keep.bindings.constantBytes = sizeof(constants);
    keep.bindings.writeBuffers[0] = mKept.get();
    keep.bindings.targets[1] = &frame; // read only to fill the buffer: the draws below bind it again
    keep.bindings.readBoundDepth = true;
    for (const unitwet::Area& area : gAreas) {
      if (area.Size() == 0) {
        continue;
      }
      constants.area = {
        static_cast<float>(area.left),
        static_cast<float>(area.top),
        static_cast<float>(area.right),
        static_cast<float>(area.bottom)
      };
      keep.groupsX = (static_cast<std::uint32_t>(area.right - area.left) + kKeepGroup - 1U) / kKeepGroup;
      keep.groupsY = (static_cast<std::uint32_t>(area.bottom - area.top) + kKeepGroup - 1U) / kKeepGroup;
      mDevice->DispatchGpuProgram(keep);
    }

    scfa::gal::GpuDrawCall draw{};
    draw.program = mHull.get();
    draw.bindings.constants = &constants;
    draw.bindings.constantBytes = sizeof(constants);
    draw.bindings.readBuffers[0] = mUnits.get();
    draw.bindings.readBuffers[1] = GroundHeights::Get().Buffer();
    draw.bindings.readBuffers[2] = mKept.get();
    draw.vertexCountPerInstance = kHullVertices;
    draw.instanceCount = static_cast<std::uint32_t>(gUnits.size());
    mDevice->DrawGpuProgram(draw);
    return true;
  }

  void UnitWet::RenderHulls(
    const GeomCamera3& camera,
    const MeshRenderer& meshes,
    scfa::gal::RenderTarget* const frame,
    const int x,
    const int y,
    const int width,
    const int height
  )
  {
    mDropUnits = {};
    const CWldSession* const session = WLD_GetActiveSession();
    IWldTerrainRes* const terrain = REN_GetTerrainRes();
    if (session != mSession) {
      mSession = session;
      mRecords.clear();
    }
    if (session == nullptr || terrain == nullptr || frame == nullptr || width < 8 || height < 8) {
      return;
    }
    const STIMap* const map = terrain->mMap;
    if (map == nullptr || map->mHeightField == nullptr || (map->mWaterEnabled == 0U && !map->HasWaterBodies())) {
      return;
    }
    const double now =
      (static_cast<double>(session->mGameTick) + static_cast<double>(MeshInstance::sCurrentInterpolant)) * 0.1;
    if (now < mNow - unitwet::kLeastJump) {
      mRecords.clear(); // a replay went back
    }
    mNow = now;

    const Seen seen{.camera = camera, .pixelsPerUnit = camera.projection.r[1].y * static_cast<float>(height) * 0.5f};
    Follow(meshes, *map, seen, now);
    if (mRecords.empty()) {
      return;
    }
    GatherDamp(*map, seen, now);
    GroundHeights& heights = GroundHeights::Get();
    if ((gInView.empty() && gSpots.empty()) || !heights.Upload(*mDevice, *map->mHeightField)) {
      return;
    }

    Constants& constants = mConstants;
    constants = {};
    constants.viewProjection = camera.viewProjection;
    constants.inverseViewProjection = EyeRelativeInverseViewProjection(camera);
    constants.viewRect = {
      static_cast<float>(x), static_cast<float>(y), static_cast<float>(width), static_cast<float>(height)
    };
    const auto& eye = camera.inverseView.r[3];
    constants.eye = {eye.x, eye.y, eye.z, seen.pixelsPerUnit};
    constants.field = {
      static_cast<float>(heights.Across()),
      static_cast<float>(heights.Down()),
      static_cast<float>(heights.Stride()),
      0.0f
    };
    const Weather::HullLight light = Weather::LightOnHulls();
    const float* const day = Environment::Get().DisplayTint();
    constants.sun = {light.sun[0], light.sun[1], light.sun[2], static_cast<float>(std::fmod(now, 3600.0))};
    constants.sunColor = {
      light.sunColor[0], light.sunColor[1], light.sunColor[2], std::clamp(ren_UnitWetGloss, 0.0f, 4.0f)
    };
    constants.skyTint = {light.sky[0], light.sky[1], light.sky[2], std::clamp(ren_UnitWetDark, 0.0f, 0.8f)};
    constants.dayTint = {day[0], day[1], day[2], std::clamp(ren_UnitWetColour, 0.0f, 2.0f)};
    constants.drying = {DrySeconds(), unitwet::kLongestHold, Weather::Get().SnowHeight(), 0.0f};
    constants.drops = {0.0f, unitwet::kDripFade, unitwet::kDripLast, kFalls};
    if (!gSpots.empty()) {
      DrawDamp();
    }
    if (gInView.empty()) {
      return;
    }

    // Those with drops first, by the draw their number of drops puts them in.
    const auto drawOf = [](const InView& view) {
      return view.unit.drops > 0.0f ? unitwet::DropClass(static_cast<std::uint32_t>(view.unit.drops))
                                    : unitwet::kDropClasses.size();
    };
    std::sort(gInView.begin(), gInView.end(), [&](const InView& a, const InView& b) {
      return drawOf(a) < drawOf(b);
    });
    std::array<std::uint32_t, unitwet::kDropClasses.size()> dropUnits{};
    gUnits.clear();
    gAreas.clear();
    std::int64_t pixels = 0;
    for (InView& view : gInView) {
      if (const std::size_t index = drawOf(view); index < dropUnits.size()) {
        ++dropUnits[index];
      }
      gUnits.push_back(view.unit);
      gAreas.push_back(AreaOf(view.unit, camera.viewProjection, width, height));
    }
    unitwet::JoinAreas(gAreas);
    for (const unitwet::Area& area : gAreas) {
      pixels += area.Size();
    }
    if (pixels > static_cast<std::int64_t>(width) * height) {
      gAreas.assign(1U, {.left = 0, .top = 0, .right = width, .bottom = height});
    }
    if (DrawHulls(*frame, static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height))) {
      mDropUnits = dropUnits;
    }
  }

  void UnitWet::RenderDrops()
  {
    Constants constants = mConstants;
    scfa::gal::GpuDrawCall draw{};
    draw.program = mDrop.get();
    draw.bindings.constants = &constants;
    draw.bindings.constantBytes = sizeof(constants);
    draw.bindings.readBuffers[0] = mUnits.get();
    draw.bindings.readBuffers[1] = GroundHeights::Get().Buffer();
    draw.vertexCountPerInstance = 6U;
    std::uint32_t first = 0U;
    for (std::size_t index = 0U; index < mDropUnits.size(); ++index) {
      const std::uint32_t units = mDropUnits[index];
      if (units == 0U) {
        continue;
      }
      constants.field[3] = static_cast<float>(first);
      constants.drops[0] = static_cast<float>(unitwet::kDropClasses[index]);
      draw.instanceCount = units * unitwet::kDropClasses[index];
      mDevice->DrawGpuProgram(draw);
      first += units;
    }
  }
} // namespace moho

// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/particles/MovementDust.h"
#include "moho/particles/MovementDustProfile.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "lua/LuaTableIterator.h"
#include "moho/particles/ParticleRenderBuckets.h"
#include "moho/particles/SParticleBuffer.h"
#include "moho/render/Weather.h"
#include "moho/terrain/water/WaterMeshFeed.h"
#include "moho/resource/blueprints/RMeshBlueprint.h"
#include "moho/animation/CAniPose.h"
#include "moho/animation/CAniSkel.h"
#include "moho/console/CConCommand.h"
#include "moho/entity/UserEntity.h"
#include "moho/mesh/Mesh.h"
#include "moho/particles/CWorldParticles.h"
#include "moho/particles/SWorldParticle.h"
#include "moho/render/RenderFeatures.h"
#include "moho/render/camera/GeomCamera3.h"
#include "moho/render/d3d/RD3DTextureResource.h"
#include "moho/resource/CParticleTexture.h"
#include "moho/resource/SScmFile.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/sim/CWldSession.h"
#include "moho/sim/COGrid.h"
#include "moho/sim/STIMap.h"
#include "moho/unit/core/UserUnit.h"

namespace moho::movementdust
{
  namespace
  {
    static_assert(kSlots == CWorldParticles::kParticleBufferCapacity);
    using Point = moho::math::Vector3f;
    constexpr const char* kRamp = "/scfa/textures/particles/movement_dust.dds";
    int strength = 0;
    TConVar<int> option(
      "ren_MovementDust",
      "Ground dust density in percent. 0 keeps the ordinary movement effects. Default 0.",
      &strength
    );
    const bool registered = [] {
      using render::Api;
      render::Feature feature;
      feature.key = "movement_dust";
      feature.after = "soft_particles";
      feature.title = "Movement Dust";
      feature.tip = "Ground dust, shoreline spray and hovercraft wakes. Higher settings make dust denser. "
                    "Off keeps the ordinary movement effects.";
      feature.console = "ren_MovementDust";
      feature.states = {
        {"Off", "off", "0"},
        {"50%", "dust50", "50"},
        {"75%", "dust75", "75"},
        {"100%", "dust100", "100"},
        {"125%", "dust125", "125"},
        {"150%", "dust150", "150"},
        {"200%", "dust200", "200"}
      };
      feature.defaultLevel = 0;
      feature.apis[static_cast<int>(Api::D3D10)].reason = "the Direct3D 10 renderer does not start";
      feature.apis[static_cast<int>(Api::D3D11)].supported = true;
      feature.apis[static_cast<int>(Api::D3D12)].supported = true;
      feature.apis[static_cast<int>(Api::Vulkan)].supported = true;
      feature.apply = [](int level) {
        constexpr int values[]{0, 50, 75, 100, 125, 150, 200};
        strength = values[std::clamp(level, 0, 6)];
      };
      render::RegisterFeature(feature);
      return true;
    }();

    struct Mount
    {
      int bone = -1;
      Point offset{};
      float scale = 1;
      Kind kind = Cloud;
    };
    struct Rig
    {
      std::array<Mount, kMaxContacts> mounts{};
      int count = 0;
      bool walking = false;
      unsigned wake = 0;
      std::vector<std::pair<int, int>> stock;
      float width = 1, length = 1, height = 1, middle = .8f, upper = .48f;
      Timing timing{};
    };
    struct Contact
    {
      float fraction = 0, fragments = 0;
      Point position{};
      unsigned char state = 0;

      void Resume(
        const Point& p,
        int& elapsed
      )
      {
        const int ticks = ContactTicks(elapsed);
        if (ticks != elapsed) {
          position = p;
          elapsed = ticks;
        }
      }
    };
    struct Trail
    {
      std::array<Contact, kMaxContacts> contacts{};
      Point centre{};
      Point forward{};
      float previousX = 0, previousZ = 0;
      int settle = 0;
      int stride = 0;
      std::array<Contact, 4> hull{};
      int seen = -1;
      const RUnitBlueprint* owner = nullptr;

      std::uint32_t seed = 1;
    };

    /**
     * This sequence is private to one visible trail. A different camera, a skipped
     * beat or a particle limit can never advance another unit's random stream.
     */
    float Random(
      Trail& trail
    )
    {
      trail.seed = trail.seed * 1664525U + 1013904223U;
      return static_cast<float>(trail.seed >> 8U) * (1.f / 16777216.f) - .5f;
    }

    struct Lane
    {
      SParticleRenderBucket bucket;
      float icons = 0;
      int shape = 0;
      ~Lane()
      {
        DestroyParticleRenderBucket(bucket);
      }
    };

    struct Candidate
    {
      UserUnit* unit;
      const RUnitBlueprint* bp;
      const Rig* rig;
      float distance;
      float icons;
    };
    float zoom = 0, fade = 0;

    struct State
    {
      const CWldSession* owner = nullptr;
      const STIMap* map = nullptr;
      int tick = -1;
      std::unordered_map<const RUnitBlueprint*, Rig> rigs;
      std::unordered_map<std::uint32_t, Trail> moving;
      scfa::fastvector<UserEntity*> visible{};
      /**
       * Each viewport owns its camera. Keep identities only for the current beat.
       */
      std::vector<const GeomCamera3*> views;
      std::array<CountedPtr_CParticleTexture, 24> textures;
      std::vector<Candidate> candidates;
      std::vector<std::unique_ptr<Lane>> lanes;
      int remaining = 0;
      int level = -1;
      bool rendering = false;
      bool raining = false;
      float icons = 0;
      int unpainted = 1;
      std::shared_ptr<RD3DTextureResource> original;
    };
    std::unique_ptr<State> current;

    void Queue(
      State& s,
      const SWorldParticle& puff,
      int shape
    )
    {
      if (s.remaining <= 0)
        return;
      for (auto& lane : s.lanes) {
        if (lane->shape == shape && lane->icons == s.icons) {
          lane->bucket.pendingParticles.push_back(puff);
          --s.remaining;
          return;
        }
      }
      if (s.lanes.size() >= kLanes)
        return;
      auto& lane = s.lanes.emplace_back(std::make_unique<Lane>());
      lane->icons = s.icons;
      lane->shape = shape;
      InitializeParticleRenderBucketFromWorldParticle(lane->bucket, puff, &sWorldParticles);
      lane->bucket.pendingParticles.push_back(puff);
      --s.remaining;
    }

    /**
     * Use the selected model's resource name, irrespective of the mod or faction folder.
     */
    bool LoadRig(
      const RUnitBlueprint& bp,
      const CAniSkel& skel,
      Rig& out
    )
    {
      const auto* tune = Tune(bp.Display.MeshBlueprint.name.c_str());
      if (!tune && bp.Display.MeshBlueprint.name.empty())
        tune = Tune(bp.mBlueprintId.c_str());
      const float scale = bp.Display.UniformScale;
      if (!tune || !(scale > 0) || tune->count > kMaxContacts)
        return false;
      const float ratio = scale / tune->scale;
      for (unsigned i = 0; i < tune->count; ++i) {
        const auto& src = kOutlets[tune->first + i];
        const int index = *src.bone ? skel.FindBoneIndex(src.bone) : -1;
        if (*src.bone && index < 0)
          return false;
        out.mounts[i] = {index, Point(src.x * ratio, src.y * ratio, src.z * ratio), src.radius * ratio, src.kind};
      }
      out.count = static_cast<int>(tune->count);
      out.walking = tune->walking;
      out.width = tune->width * ratio;
      out.length = tune->length * ratio;
      out.height = tune->height * ratio;
      const auto section = WaterSection(tune->mesh);
      out.middle = section.middle;
      out.upper = section.upper;
      out.timing = tune->timing;
      // Keep contact spacing when a mod also changes cruise speed.
      const float speed = bp.Physics.MaxSpeed / std::max(.01f, tune->speed);
      if (out.timing.ticks > 0 && (std::abs(speed - 1.f) > .0001f || std::abs(ratio - 1.f) > .0001f)) {
        const float shift = std::clamp(speed, .25f, 4.f);
        out.timing.ticks = std::clamp(out.timing.ticks * (.75f + .25f * ratio) / shift, 10.f, 94.f);
        out.timing.frequency = std::clamp(out.timing.frequency * shift, .38f, 3.f);
        out.timing.floor *= shift;
      }
      return true;
    }
    bool Has(
      std::string_view name,
      std::string_view token
    )
    {
      return name.find(token) != std::string_view::npos;
    }

    /**
     * Prefer the contact bones of a walking mesh to generic exhausts.
     */
    Rig Infer(
      const RUnitBlueprint& bp,
      const CAniPose& pose
    )
    {
      Rig out;
      out.width = std::max(bp.mSizeX, .2f);
      out.length = std::max(bp.mSizeZ, .2f);
      out.height = std::max(bp.mSizeY, .15f);
      // Collision boxes often stay unchanged when a content pack rescales its mesh.
      // Read the rest mesh once per blueprint. It is already resident with the pose.
      const auto skel = pose.GetSkeleton();
      if (skel && skel->mFile && skel->mFile->mVertexCount > 0) {
        const auto& file = *skel->mFile;
        const auto* vertices = scm_file::GetVertices(file);
        if (vertices) {
          Point lo{vertices->mLocalPositionX, vertices->mLocalPositionY, vertices->mLocalPositionZ}, hi = lo;
          for (unsigned i = 1; i < file.mVertexCount; ++i) {
            const auto& v = vertices[i];
            lo.x = std::min(lo.x, v.mLocalPositionX);
            lo.y = std::min(lo.y, v.mLocalPositionY);
            lo.z = std::min(lo.z, v.mLocalPositionZ);
            hi.x = std::max(hi.x, v.mLocalPositionX);
            hi.y = std::max(hi.y, v.mLocalPositionY);
            hi.z = std::max(hi.z, v.mLocalPositionZ);
          }
          const float scale = bp.Display.UniformScale;
          if (hi.x > lo.x && hi.z > lo.z && hi.y > lo.y) {
            out.width = std::max((hi.x - lo.x) * scale, .1f);
            out.length = std::max((hi.z - lo.z) * scale, .1f);
            out.height = std::max((hi.y - lo.y) * scale, .1f);
          }
        }
      }
      const float span = out.width * .56f + .24f * std::min(out.length, out.width * 1.55f) +
        .20f * std::min(out.height, out.width * 1.7f);
      std::vector<int> rank(pose.mBones.size());
      for (std::size_t i = 1; i < pose.mBones.size(); ++i) {
        const auto* name = pose.mBones[i].GetBoneName();
        if (!name)
          continue;
        std::string lower(name);
        for (char& ch : lower)
          if (ch >= 'A' && ch <= 'Z')
            ch = static_cast<char>(ch - 'A' + 'a');
        rank[i] = ContactRank(lower);
      }
      if (skel)
        DropUpperLinks(rank, [&](std::size_t i) {
          const auto* bone = skel->GetBone(static_cast<std::uint32_t>(i));
          return bone ? bone->mParentBoneIndex : -1;
        });
      const int best = rank.empty() ? 0 : *std::max_element(rank.begin(), rank.end());
      for (std::size_t i = 1; best > 0 && i < rank.size() && out.count < kMaxContacts; ++i)
        if (rank[i] == best)
          out.mounts[out.count++].bone = static_cast<int>(i);
      out.walking = best >= 3;
      if (!out.count) {
        out.count = out.width < .60f ? 1 : 2;
        for (int i = 0; i < out.count; ++i) {
          out.mounts[i].offset = Point(out.count == 1 ? 0.f : (i ? .32f : -.32f) * out.width, 0.f, -.33f * out.length);
        }
      }
      const auto n = static_cast<float>(out.count);
      const float size = std::clamp(span * .53f * std::sqrt(2.f / std::max(2.f, n)), .13f, 1.9f);
      for (int i = 0; i < out.count; ++i)
        out.mounts[i].scale = size;
      const float speed = std::max(.5f, bp.Physics.MaxSpeed);
      out.timing = {
        std::clamp(10.f * (9.85f + 3.35f * std::min(span, 2.8f)) / speed, 10.f, 73.f),
        std::clamp((5.4f - span) / 2.6f, 0.f, 1.f),
        std::clamp(speed * .25f, .62f, 2.72f),
        speed *
          (n <= 1     ? .46f
             : n <= 2 ? .325f
                      : .215f),
        n <= 1     ? 4.85f
          : n <= 2 ? 3.25f
                   : 2.6f
      };
      return out;
    }

    int Biome(
      const CWldProps& props,
      int width,
      int height
    )
    {
      // A grove of a thousand trees gets the same vote as a group of rocks
      // in another part of the map. No live prop or entity query is needed.
      std::array<std::array<unsigned, 6>, 25> cells{};
      const float reach = std::min(28.f, .065f * std::min(width, height));
      for (const auto& prop : props.mEntries) {
        const auto& p = prop.mTransform.pos_;
        if (!(p.x >= 0 && p.x < width && p.z >= 0 && p.z < height))
          continue;
        const int i = static_cast<int>(p.x * 5 / width);
        const int j = static_cast<int>(p.z * 5 / height);
        if (
          i >= 5 || j >= 5 || std::abs(p.x - (i + .5f) * width / 5) > reach ||
          std::abs(p.z - (j + .5f) * height / 5) > reach
        )
          continue;
        std::string_view id(prop.mBlueprintPath.c_str());
        if (!id.starts_with("/env/"))
          continue;
        id.remove_prefix(5);
        id = id.substr(0, id.find('/'));
        const int material = id == "tundra"             ? 0
          : (id == "desert" || id == "tropical")        ? 1
          : (id == "evergreen" || id == "evergreen2")   ? 2
          : (id == "redrocks" || id == "red barrens")   ? 3
          : (id == "geothermal" || id == "crystalline") ? 4
          : id == "lava"                                ? 5
                                                        : -1;
        if (material >= 0)
          ++cells[5 * j + i][material];
      }
      std::array<unsigned, 6> votes{};
      unsigned areas = 0;
      for (const auto& cell : cells) {
        unsigned sum = 0;
        for (auto n : cell)
          sum += n;
        for (unsigned a = 0; a < votes.size(); ++a) {
          if (cell[a] * 2 > sum) {
            ++votes[a];
            ++areas;
          }
        }
      }
      for (unsigned a = 0; a < votes.size(); ++a)
        if (votes[a] >= 3 && votes[a] * 3 >= areas * 2)
          return 401 + static_cast<int>(a);
      return 1;
    }

    int MapDefault(
      const STIMap& map,
      const CWldSession& session
    )
    {
      const auto& grid = map.mTerrainType;
      if (!grid.data || grid.width < 32 || grid.height < 32)
        return 1;
      for (int i = 1; i < 18; i += 2) {
        for (int j = 1; j < 18; j += 2) {
          const int x = i * grid.width / 18, z = j * grid.height / 18;
          const auto code = grid.data[z * grid.width + x];
          if (code > 1 && code < 220)
            return 1;
        }
      }
      std::string name(session.mMapName.c_str());
      for (char& c : name)
        if (c >= 'A' && c <= 'Z')
          c = static_cast<char>(c - 'A' + 'a');
      name.erase(0, name.find_last_of('/') + 1U);
      if (name.ends_with(".scmap"))
        name.resize(name.size() - 6);
      if (session.mWldMap && session.mWldMap->mProps) {
        const auto code = Biome(*session.mWldMap->mProps, grid.width, grid.height);
        if (code > 1)
          return code;
      }
      if (Has(name, "snow") || Has(name, "arctic") || Has(name, "tundra") || Has(name, "glacier") || Has(name, "polar"))
        return 401;
      if (Has(name, "dune") || Has(name, "desert") || Has(name, "sahara"))
        return 402;
      if (Has(name, "volcan") || Has(name, "lava"))
        return 406;
      return 1;
    }

    const Soil& Material(
      const STIMap& world,
      const Point& point
    )
    {
      const auto& grid = world.mTerrainType;
      const int x = static_cast<int>(point.x);
      const int z = static_cast<int>(point.z);
      int code = grid.data && x >= 0 && x < grid.width && z >= 0 && z < grid.height ? grid.data[z * grid.width + x] : 1;
      return ForTerrain(code <= 1 ? current->unpainted : code);
    }

    constexpr const char* paths[] = {
      kRamp,
      "/textures/particles/cloud_smoke_alpha_10.dds",
      "/textures/particles/cloud_smoke_alpha_13.dds",
      "/textures/particles/water_splash_alpha_04.dds",
      "/textures/particles/ramp_water_04.dds",
      "/textures/particles/dirt_chunks_02.dds",
      "/textures/particles/ramp_green_09.dds",
      "/textures/particles/ice_chunks_01.dds",
      "/textures/particles/ramp_black_01.dds",
      "/textures/particles/ramp_white_01.dds",
      "/textures/particles/cloud_white_alpha_01.dds",
      "/textures/particles/ramp_white_05.dds",
      "/textures/particles/ramp_aeon_01.dds",
      "/textures/particles/ramp_grey_03.dds",
      "/textures/particles/ramp_brown_02.dds",
      "/textures/particles/ramp_red_07.dds",
      "/textures/particles/ramp_tan_02.dds",
      "/textures/particles/ramp_sand_01.dds",
      "/textures/particles/ramp_brown_06.dds",
      "/textures/particles/ramp_rust_02.dds",
      "/textures/particles/water_churn_alpha_01.dds",
      "/textures/particles/ramp_water_06.dds",
      "/textures/particles/water_splash_alpha_05.dds",
      "/textures/particles/water_splash_alpha_06.dds"
    };

    void Prepare(
      State& s
    )
    {
      static_assert(std::size(paths) == std::tuple_size_v<decltype(s.textures)>);
      for (std::size_t i = 0; i < s.textures.size(); ++i) {
        if (paths[i] && !s.textures[i].tex)
          s.textures[i].reset(new CParticleTexture(paths[i]));
      }
      auto* ramp = s.textures[0].tex;
      if (!s.original)
        ramp->GetTexture(s.original);
      if (!s.original)
        return;
      if (s.level == strength)
        return;
      s.level = strength;
      s.lanes.clear();
      ramp->mTextureResource = s.original;
      if (strength == 100)
        return;
      const auto bytes = s.original->FileBytes();
      constexpr int size = 128 + 128 * 512 * 4;
      if (!bytes.mBegin || bytes.mEnd - bytes.mBegin != size)
        return;
      std::uint32_t header[32]{};
      std::memcpy(header, bytes.mBegin, sizeof(header));
      if (
        header[0] != 0x20534444U || header[3] != 512 || header[4] != 128 || header[20] != 0x41U || header[22] != 32 ||
        header[26] != 0xff000000U
      )
        return;
      // Keep the particle size, duration and draw count. Change only transmittance.
      unsigned char alpha[256]{};
      const int quarters = std::clamp((std::min(strength, 200) + 12) / 25, 1, 8);
      for (int i = 1; i < 256; ++i) {
        const double root = std::sqrt(std::sqrt(1. - i / 255.));
        double transmission = 1.;
        for (int k = 0; k < quarters; ++k)
          transmission *= root;
        alpha[i] = static_cast<unsigned char>(255. * (1. - transmission) + .5);
      }
      std::vector<unsigned char> data(bytes.mBegin, bytes.mEnd);
      for (std::size_t i = 131; i < data.size(); i += 4)
        data[i] = alpha[data[i]];
      auto fresh = std::make_shared<RD3DTextureResource>(kRamp, data.data(), data.size());
      RD3DTextureResource::TextureHandle ready{};
      fresh->GetTexture(ready);
      if (ready)
        ramp->mTextureResource = std::move(fresh);
    }

    /**
     * The short leading puff from the front of a track has a different
     * size and lifetime from the continuous plume at the rear.
     */
    void Tread(
      State& state,
      Trail& trail,
      Contact& c,
      const Point& p,
      int code,
      float scale,
      int elapsed
    )
    {
      c.Resume(p, elapsed);
      if (c.state != 1) {
        c.state = 1;
        c.fraction = 0;
        c.position = p;
        elapsed = 1;
      }
      const auto previous = c.position;
      c.position = p;
      int colour = 13;
      switch (code) {
      case 2:
      case 3:
      case 4:
      case 9:
      case 80:
      case 81:
        colour = 14;
        break;
      case 5:
        colour = 15;
        break;
      case 7:
      case 8:
        colour = 16;
        break;
      case 40:
      case 41:
        colour = 17;
        break;
      case 82:
      case 83:
      case 84:
        colour = 18;
        break;
      case 156:
      case 157:
        colour = 19;
        break;
      case 164:
        colour = 12;
        break;
      case 200:
      case 201:
      case 202:
        colour = 11;
        break;
      default:
        break;
      }
      const bool pale = colour <= 13 || colour == 15;
      c.fraction += elapsed * (pale ? 2.5f : 1.f);
      const int n = static_cast<int>(c.fraction);
      c.fraction -= n;
      SWorldParticle puff;
      puff.mTypeTag = "TRamp";
      puff.mTexture = state.textures[pale ? 10 : 1];
      puff.mRampTexture = state.textures[colour];
      puff.mDragEnabled = true;
      puff.mResistance = .01f;
      puff.mFramerate = puff.mValue1 = puff.mValue3 = 1.f;
      puff.mBeginSize = .25f * scale;
      puff.mLifetime = 21.429f;
      puff.mDir = Point(0, -.025f * scale, 0);
      for (int j = 0; j < n; ++j) {
        const float t = (j + 1.f) / n;
        const float sx = Random(trail), sz = Random(trail);
        const float reach = 1.5f * scale * Random(trail) / std::sqrt(std::max(1.e-8f, sx * sx + sz * sz));
        puff.mPos = Point(
          previous.x + (p.x - previous.x) * t + sx * reach,
          previous.y + (p.y - previous.y) * t,
          previous.z + (p.z - previous.z) * t + sz * reach
        );
        puff.mInterop = (1.f - t) * elapsed;
        puff.mEndSize = scale * (.7f + (pale && colour != 11 ? .3f : .1f) * Random(trail));
        puff.mAngle = (180.f + 360.f * Random(trail)) * .017453292f;
        puff.mRotationCurve = 10.f * Random(trail) * .017453292f;
        puff.mRampSelection = colour == 12 ? .918f + Random(trail) : .5f;
        Queue(state, puff, colour + 20);
      }
    }

    void Emit(
      State& s,
      Trail& trail,
      Contact& contact,
      const Point& p,
      const Point& drift,
      const Soil& soil,
      const Timing& timing,
      float scale,
      Kind kind,
      bool feet,
      int elapsed
    )
    {
      constexpr unsigned char mode = 1;
      contact.Resume(p, elapsed);
      if (contact.state != mode) {
        contact.position = p;
        contact.fraction = 0;
        contact.state = mode;
        elapsed = 1;
      }
      const Parameters style = Adjust(soil, timing, kind);
      contact.fraction += style.rate * elapsed;
      const auto amount = static_cast<int>(contact.fraction);
      contact.fraction -= amount;
      const Point prev = contact.position;
      contact.position = p;
      if (amount <= 0)
        return;
      SWorldParticle puff;
      puff.mTypeTag = "TRamp";
      puff.mTexture = s.textures[soil.soft ? 2 : 1];
      puff.mRampTexture = s.textures[0];
      puff.mBlendMode = SWorldParticle::BlendMode::Mode0;
      puff.mDragEnabled = true;
      puff.mResistance = soil.resistance;
      puff.mFramerate = puff.mValue1 = puff.mValue3 = 1.f;
      puff.mRampSelection = (static_cast<float>(soil.row) + .5f) / 512.f;
      const float back = feet ? std::min(.44f, .14f + .14f * scale) : 0.f;
      const float noise = .22f * back;
      const float radius = (kind == Core ? .29f : .68f) * scale;
      for (int j = 0; j < amount; ++j) {
        const float t = (static_cast<float>(j) + 1.f) / amount;
        const float sx = Random(trail), sz = Random(trail);
        const float r = Random(trail) * radius / std::sqrt(std::max(1.e-8f, sx * sx + sz * sz));
        puff.mPos = Point(
          prev.x + (p.x - prev.x) * t + sx * r, prev.y + (p.y - prev.y) * t, prev.z + (p.z - prev.z) * t + sz * r
        );
        const float v = scale * (soil.velocity + soil.velocitySpread * Random(trail));
        if (feet) {
          const float sideX = noise * Random(trail);
          const float lift = .052f + .023f * Random(trail);
          const float sideZ = noise * Random(trail);
          puff.mDir = Point(v * (drift.x * back + sideX), v * lift, v * (drift.z * back + sideZ));
        } else {
          puff.mDir = Point(0, v * (.052f + .023f * Random(trail)), 0);
        }
        puff.mLifetime = style.life + Random(trail) * style.spread;
        puff.mInterop = (1.f - t) * elapsed;
        puff.mBeginSize = scale * (soil.begin * (kind == Core ? 1.07f : 1.f) + soil.beginSpread * Random(trail));
        puff.mEndSize = scale * (soil.end * (kind == Core ? .94f : 1.f) + soil.endSpread * Random(trail));
        puff.mAngle = (180.f + 360.f * Random(trail)) * .017453292f;
        puff.mRotationCurve = soil.spin * Random(trail) * .017453292f;
        Queue(s, puff, soil.soft ? 2 : 1);
      }
    }

    /**
     * Only some surfaces throw loose fragments. They have their own cadence,
     * independent of both the speed compensation and the optical density.
     */
    void Scatter(
      State& state,
      Trail& trail,
      Contact& contact,
      const Point& point,
      const Soil& soil,
      const Timing& timing,
      float scale,
      int elapsed
    )
    {
      const int code = soil.code;
      const bool vegetation = code == 82 || code == 83;
      const bool snow = code == 200 || code == 201;
      const bool rock = (code >= 151 && code <= 153) || code == 155 || code == 190 || code == 191;
      if (!(vegetation || snow || rock))
        return;
      contact.Resume(point, elapsed);
      if (contact.state != 1) {
        contact.fragments = 0;
        elapsed = 1;
      }
      contact.fragments += elapsed * (vegetation ? .25f : 1.f);
      const int n = static_cast<int>(contact.fragments);
      contact.fragments -= n;
      if (!n)
        return;
      SWorldParticle p;
      p.mTypeTag = "TRamp";
      p.mTexture = state.textures[vegetation ? 5 : 7];
      p.mRampTexture = state.textures[vegetation ? 6 : snow ? 9 : 8];
      p.mDragEnabled = true;
      p.mResistance = .01f;
      p.mFramerate = p.mValue1 = p.mValue3 = 1.f;
      p.mAccel.y = scale * (vegetation ? -.01f : -.007f);
      float duration = vegetation ? 30.f : 24.49f;
      if (timing.ticks > 0)
        duration += (std::min(duration, .63f * timing.ticks) - duration) * timing.mix;
      for (int i = 0; i < n; ++i) {
        const float v = scale * (vegetation ? 1.f : .4f + .5f * Random(trail));
        const float t = (i + 1.f) / n;
        const Point last = contact.state == 1 ? contact.position : point;
        p.mPos = Point(
          last.x + (point.x - last.x) * t + scale * .25f * Random(trail),
          point.y + (vegetation ? 0.f : .2f) * scale,
          last.z + (point.z - last.z) * t + scale * .25f * Random(trail)
        );
        p.mDir = Point(
          v * .055f * Random(trail),
          v * (vegetation ? .19f + .01f * Random(trail) : .23f + .10f * Random(trail)),
          v * .055f * Random(trail)
        );
        p.mRampSelection = .5f + Random(trail);
        p.mLifetime = duration * (vegetation ? 1.f + Random(trail) / 3.f : 1.f);
        p.mBeginSize = scale * (vegetation ? .431f + .05f * Random(trail) : .5f);
        p.mEndSize = scale * (vegetation ? .635f + .05f * Random(trail) : .9f + .1f * Random(trail));
        p.mInterop = (1.f - t) * elapsed;
        p.mAngle = (180.f + 360.f * Random(trail)) * .017453292f;
        p.mRotationCurve = 10.f * Random(trail) * .017453292f;
        Queue(state, p, vegetation ? 5 : snow ? 6 : 7);
      }
    }

    float Ground(
      const STIMap& map,
      const Point& p
    )
    {
      return map.GetHeightField()->GetElevation(p.x, p.z);
    }

    float Water(
      const STIMap& map,
      const Point& p
    )
    {
      return map.GetWaterElevationAt(p.x, p.z);
    }

    /**
     * The UI copy of the final blueprint describes the same groups used by
     * Unit:CreateTerrainTypeEffects. Nothing reaches into a simulation Lua state.
     */
    void ReadAttachments(
      Rig& rig,
      const RUnitBlueprint& bp,
      const CAniSkel& skeleton,
      CWldSession& session,
      bool fitted
    )
    {
      if (!session.mState)
        return;
      auto block = bp.GetLuaBlueprint(session.mState);
      for (const char* name : {"Display", "MovementEffects", "Land", "Effects"}) {
        if (!block.IsTable())
          return;
        block = block[name];
      }
      if (!block.IsTable())
        return;
      bool special = false;
      for (LuaPlus::LuaTableIterator it(block, 1); it; ++it) {
        const auto& group = it.GetValue();
        if (!group.IsTable())
          continue;
        auto type = group["Type"];
        auto bones = group["Bones"];
        if (!type.IsString() || !bones.IsTable())
          continue;
        const std::string_view name(type.GetString());
        if (name.starts_with("Hover") || name.starts_with("SeraphimGroundFX"))
          special = true;
        if (name.size() != 14 || !name.starts_with("GroundKickup0") || name.back() < '1' || name.back() > '4')
          continue;
        for (LuaPlus::LuaTableIterator bone(bones, 1); bone; ++bone) {
          const auto& value = bone.GetValue();
          const int index = value.IsString() ? skeleton.FindBoneIndex(value.GetString())
            : value.IsNumber()               ? value.GetInteger()
                                             : -1;
          if (index >= 0)
            rig.stock.emplace_back(index, name.back() - '0');
        }
      }
      // A hovercraft can have only its lift field in the land block.
      // Keep the field and raise dust beneath the hull as it travels.
      if (!fitted && !rig.walking && special && rig.stock.empty() && bp.Physics.MotionType != RULEUMT_Hover)
        rig.count = 0;
    }

    // Only fill gaps in the water block. Many hovercraft already have the
    // ship's stern wash but neither arm of its bow wake.
    void ReadWake(
      Rig& rig,
      const RUnitBlueprint& bp,
      const CAniSkel& skeleton,
      CWldSession& session
    )
    {
      if (!session.mState)
        return;
      auto block = bp.GetLuaBlueprint(session.mState);
      for (const char* name : {"Display", "MovementEffects", "Water", "Effects"}) {
        if (!block.IsTable())
          return;
        block = block[name];
      }
      if (!block.IsTable())
        return;
      for (LuaPlus::LuaTableIterator it(block, 1); it; ++it) {
        const auto& group = it.GetValue();
        if (!group.IsTable())
          continue;
        auto type = group["Type"];
        auto bones = group["Bones"];
        if (!type.IsString() || !bones.IsTable())
          continue;
        const std::string_view name(type.GetString());
        const unsigned flag = WakeArm(name);
        if (!flag)
          continue;
        for (LuaPlus::LuaTableIterator bone(bones, 1); bone; ++bone) {
          const auto& value = bone.GetValue();
          if (
            (value.IsString() && skeleton.FindBoneIndex(value.GetString()) >= 0) ||
            (value.IsNumber() && value.GetInteger() >= 0 &&
             skeleton.GetBone(static_cast<std::uint32_t>(value.GetInteger())))
          ) {
            rig.wake |= flag;
            break;
          }
        }
      }
    }

    const Rig* Resolve(
      State& s,
      UserUnit& unit,
      const RUnitBlueprint& bp,
      CWldSession& session
    )
    {
      auto& mesh = *unit.mMeshInstance;
      if (!mesh.curPose)
        return nullptr;
      const auto skel = mesh.curPose->GetSkeleton();
      if (!skel)
        return nullptr;
      auto [it, added] = s.rigs.try_emplace(&bp);
      auto& rig = it->second;
      if (added) {
        const auto motion = bp.Physics.MotionType;
        if (
          (motion == RULEUMT_Biped || motion == RULEUMT_Land || motion == RULEUMT_Hover ||
           motion == RULEUMT_Amphibious || motion == RULEUMT_AmphibiousFloating) &&
          bp.Physics.MaxSpeed > 0 && bp.Display.UniformScale > 0 && bp.IsMobile() && unit.IsInCategory("MOBILE") &&
          !unit.IsInCategory("AIR") && !unit.IsInCategory("STRUCTURE") &&
          (!unit.IsInCategory("NAVAL") || motion == RULEUMT_AmphibiousFloating ||
           (motion == RULEUMT_Hover && unit.IsInCategory("LAND"))) &&
          !unit.IsInCategory("INSIGNIFICANTUNIT") && !unit.IsInCategory("DEBUG")
        ) {
          const bool fitted = LoadRig(bp, *skel, rig);
          if (!fitted) {
            rig = Infer(bp, *mesh.curPose);
          }
          ReadAttachments(rig, bp, *skel, session, fitted);
          if (motion == RULEUMT_Hover)
            ReadWake(rig, bp, *skel, session);
          // A walker whose feet aren't known (a mod's) keeps its own dust: a vehicle's trail doesn't fit it.
          if (
            !fitted && !rig.walking && motion != RULEUMT_Hover && (motion == RULEUMT_Biped || unit.IsInCategory("BOT"))
          )
            rig.count = 0;
        }
      }
      return rig.count == 0 ? nullptr : &rig;
    }

    UserUnit* Visible(
      UserEntity* ent
    )
    {
      if (
        !ent || ent->mVariableData.mIsDead || ent->mVariableData.mIsBeingBuilt ||
        ent->mVariableData.mVisibilityMode == EUserEntityVisibilityMode::Hidden || !ent->mMeshInstance ||
        ent->mMeshInstance->isHidden || ent->mMeshInstance->isLocked || ent->GetAttachmentParent()
      )
        return nullptr;
      // Match UserUnit::UpdateVisibility for mobile units. Known blueprint
      // (0x10) is insufficient: a radar return must never start a trail.
      auto* unit = ent->IsUserUnit();
      if (
        !unit ||
        (ent->mVariableData.mVisibilityMode == EUserEntityVisibilityMode::ReconGrid &&
         !(unit->mIntelStateFlags & 0x08u))
      )
        return nullptr;
      return unit;
    }

    bool Replaced(
      State& s,
      CWldSession& session,
      const SParticleBuffer::GroundAttachment& source
    )
    {
      auto* unit = Visible(session.LookupEntityId(source.entity));
      if (!unit)
        return false;
      const auto* bp = unit->GetBlueprint();
      if (!bp)
        return false;
      const auto* rig = Resolve(s, *unit, *bp, session);
      if (!rig || !std::ranges::any_of(rig->stock, [&](const auto& socket) {
        return socket.first == source.bone && socket.second == source.group;
      }))
        return false;
      const auto& p = unit->mMeshInstance->interpolatedPosition;
      // A marked land kick-up may outlive the layer change for a beat.
      // Leave the stock underwater effects (and everything fully submerged) alone.
      const float water = Water(*s.map, p);
      return !Wet(water, Ground(*s.map, p)) || water - p.y < rig->height;
    }

    /**
     * The renderer only interpolates the skin palette. Exhausts and other
     * helper bones can follow that range, leaving curPose's composite cached
     * at spawn. Recover the contact relative to each displayed stance, then
     * attach it to the root the renderer actually draws (including prediction).
     */
    Point Socket(
      const MeshInstance& mesh,
      int bone,
      const Point& offset
    )
    {
      if (bone < 0)
        return offset;
      const auto relative = [&](const CAniPose& pose) {
        if (static_cast<std::size_t>(bone) >= pose.mBones.size())
          return offset;
        const auto& socket = pose.mBones[bone].GetCompositeTransform();
        Point world, local;
        (void)socket.Apply(offset, &world);
        (void)pose.mLocalTransform.Inverse().Apply(world, &local);
        return local;
      };
      if (!mesh.endPose)
        return mesh.curPose ? relative(*mesh.curPose) : offset;
      const auto end = relative(*mesh.endPose);
      if (!mesh.startPose || mesh.endPose == mesh.startPose)
        return end;
      const auto start = relative(*mesh.startPose);
      const auto t = std::clamp(mesh.currInterpolant * mesh.uniformScale, 0.f, 1.f);
      return Point(start.x + (end.x - start.x) * t, start.y + (end.y - start.y) * t, start.z + (end.z - start.z) * t);
    }

    // A short surface puff uses the stock ship spray textures. Reuse the
    // dry socket's history but never bridge a change of medium or a long gap.
    void Spray(
      State& s,
      Trail& trail,
      Contact& c,
      const Point& p,
      float scale,
      int elapsed
    )
    {
      c.Resume(p, elapsed);
      if (c.state != 2) {
        c = {};
        c.position = p;
        c.state = 2;
        elapsed = 1;
      }
      const auto old = c.position;
      c.position = p;
      c.fraction += .9f * elapsed;
      const int amount = static_cast<int>(c.fraction);
      c.fraction -= amount;
      if (!amount)
        return;
      SWorldParticle puff;
      puff.mTypeTag = "TRampFlat";
      puff.mTexture = s.textures[3];
      puff.mRampTexture = s.textures[4];
      puff.mBlendMode = SWorldParticle::BlendMode::Mode0;
      puff.mFramerate = puff.mValue1 = puff.mValue3 = 1.f;
      puff.mRampSelection = .5f;
      puff.mSortOrder = -101.f;
      for (int j = 0; j < amount && s.remaining > 0; ++j) {
        const float t = (j + 1.f) / amount;
        const float x = Random(trail), z = Random(trail);
        const float r = Random(trail) * .12f * scale / std::sqrt(std::max(1.e-8f, x * x + z * z));
        puff.mPos = Point(old.x + (p.x - old.x) * t + x * r, p.y, old.z + (p.z - old.z) * t + z * r);
        const float v = scale * (.05f + .025f * Random(trail));
        puff.mDir = Point(v * .24f * Random(trail), 0.f, v * .24f * Random(trail));
        puff.mLifetime = 22.f + 7.f * Random(trail);
        puff.mInterop = (1.f - t) * elapsed;
        puff.mBeginSize = scale * (.74f + .23f * Random(trail));
        puff.mEndSize = scale * (1.52f + .46f * Random(trail));
        puff.mAngle = 3.14159f * Random(trail);
        puff.mRotationCurve = .07f * Random(trail);
        Queue(s, puff, 3);
      }
    }

    // The water mesh already supplies the wave itself. Use the ship foam on
    // the waterline, in travel coordinates so a strafing hovercraft cannot
    // leave the wake ahead of its hull. Sample by distance, never at rest.
    void HoverWake(
      State& s,
      Trail& trail,
      const Rig& rig,
      const Point& aft,
      float step,
      int elapsed
    )
    {
      if (step <= .0004f || rig.wake == 7u) {
        trail.hull = {};
        return;
      }
      const float speed = std::sqrt(step) / elapsed;
      const float drive = std::min(1.f, speed / .32f);
      const float beam = std::clamp(rig.width, .38f, 24.f);
      const float bow = std::clamp(rig.length, .40f, 28.f);
      // The two arms follow the hull all the way out to the shoulders.
      // Each strip of foam grows more slowly than the gap between them.
      const float width = std::clamp(.35f + .48f * beam, .56f, std::min(5.2f, 1.95f + .18f * beam));
      const float detail = std::clamp(moho::water::gWakeParticleFade.load(std::memory_order_relaxed), 0.f, 1.f);

      for (int i = 0; i < 3 && s.remaining > 0; ++i) {
        if (rig.wake & (1U << i))
          continue;
        auto& c = trail.hull[i];
        const bool wash = i == 2;
        const float side = i == 0 ? -1.f : i == 1 ? 1.f : 0.f;
        const float along = (wash ? .36f : -.19f) * bow;
        const float across = side * .34f * beam;
        Point pt{trail.centre.x + aft.x * along - aft.z * across, 0.f, trail.centre.z + aft.z * along + aft.x * across};
        const float water = Water(*s.map, pt);
        if (!Wet(water, Ground(*s.map, pt))) {
          c = {};
          continue;
        }
        pt.y = water + .012f;
        int dt = elapsed;
        c.Resume(pt, dt);
        const float jump = std::abs(c.position.x - pt.x) + std::abs(c.position.z - pt.z);
        if (!c.state || jump > 1.5f * width + 2.f * dt * speed) {
          c = {};
          c.state = 2;
          c.position = pt;
          dt = 1;
        }
        const Point prev = c.position;
        c.position = pt;
        const float spacing = std::clamp(width * (wash ? .34f : .46f), .24f, .86f);
        c.fraction += dt * FoamCount(speed, spacing, detail, strength);
        const int count = static_cast<int>(c.fraction);
        c.fraction -= count;
        if (!count)
          continue;
        SWorldParticle p;
        p.mTypeTag = "TRampFlat";
        p.mTexture = s.textures[wash ? 20 : 22 + i];
        p.mRampTexture = s.textures[wash ? 21 : 4];
        p.mBlendMode = SWorldParticle::BlendMode::Mode0;
        p.mFramerate = p.mValue1 = p.mValue3 = 1.f;
        p.mRampSelection = .5f;
        p.mSortOrder = -101.f;
        const float spread = side * (.014f * width + .080f * speed);
        const float size = width * (.55f + .45f * drive) * (wash ? 1.f : .84f);
        // The two ship textures are handed. Orient each as the corresponding
        // bow socket, 30 degrees out from aft, even when the hull strafes.
        const float angle =
          wash ? 0.f : std::atan2(-.8660254f * aft.x + .5f * side * aft.z, .8660254f * aft.z + .5f * side * aft.x);
        for (int j = 0; j < count && s.remaining > 0; ++j) {
          const float t = static_cast<float>(j + 1) / count;
          p.mPos = Point(prev.x + t * (pt.x - prev.x), pt.y, prev.z + t * (pt.z - prev.z));
          p.mDir = Point(-aft.z * spread, 0.f, aft.x * spread);
          p.mInterop = (1.f - t) * dt;
          p.mLifetime = (wash ? 25.f : 31.f) + Random(trail) * 6.f;
          p.mBeginSize = size * ((wash ? .66f : .5f) + .08f * Random(trail));
          p.mEndSize = size * ((wash ? 1.50f : 2.4f) + .20f * Random(trail));
          p.mAngle = wash ? 3.14159f * Random(trail) : angle;
          p.mRotationCurve = wash ? .035f * Random(trail) : 0.f;
          Queue(s, p, wash ? 8 : 9 + i);
        }
      }
    }

    void Move(
      State& s,
      const Candidate& candidate
    )
    {
      auto& unit = *candidate.unit;
      auto& mesh = *unit.mMeshInstance;
      const auto& bp = *candidate.bp;
      const auto& rig = *candidate.rig;
      const auto id = unit.mParams.mEntityId;
      auto [it, added] = s.moving.try_emplace(id);
      auto& trail = it->second;
      if (!added && trail.seen == s.tick && trail.owner == &bp)
        return;
      // These are the interpolated fields used to fill the GPU bone palette,
      // including client prediction. Never connect different visibility intervals.
      const auto centre = mesh.interpolatedPosition;
      const auto forward = mesh.curOrientation.Rotate(Point(0, 0, 1));
      const float dx = trail.centre.x - centre.x, dz = trail.centre.z - centre.z;
      const float step = dx * dx + dz * dz;
      const int elapsed = s.tick - trail.seen;
      const bool fresh = added || trail.owner != &bp;
      const bool turns = std::abs(forward.x - trail.forward.x) + std::abs(forward.z - trail.forward.z) > .0005f;
      // An opponent in plain sight need not expose its unit-state bits. Demand two
      // consistent drawn steps before following it. Ignore single corrections and
      // forget the last delta as soon as visibility or interpolation is broken.
      const bool reset = fresh || StartOver(elapsed, step, bp.Physics.MaxSpeed);
      const bool observed = ContinuesTravel(dx, dz, trail.previousX, trail.previousZ);
      trail.previousX = reset ? 0.f : dx;
      trail.previousZ = reset ? 0.f : dz;
      const bool moving = Travels(
        unit.IsUnitState(UNITSTATE_Moving), unit.mArmy != s.owner->GetFocusArmy(), observed, reset ? 0 : trail.stride
      );
      // Turning on planted feet and the short return to rest are still
      // part of the stride. A discontinuity or a pure position correction is not.
      const bool turningFeet = rig.walking && turns && step < .0001f;
      // Some walkers move the hull only during part of the stride. Keep the
      // contacts working across that hold, but never prime them from a command
      // alone, a jump, or before the first step has actually been drawn.
      trail.stride = StrideTicks(trail.stride, elapsed, rig.walking && moving && !reset, step);
      const bool walking = (moving && (turns || step > .000001f || trail.stride > 0)) || turningFeet;
      const bool resting = rig.walking && !walking && step < .0001f && trail.settle >= elapsed;
      trail.owner = &bp;
      trail.seen = s.tick;
      trail.centre = centre;
      trail.forward = forward;
      if (reset || (!walking && !resting)) {
        trail.contacts = {};
        trail.hull = {};
        trail.settle = 0;
        if (fresh)
          trail.seed = (id + 1U) * 151163U;
        return;
      }
      trail.settle = walking ? (rig.walking ? 5 : 0) : std::max(0, trail.settle - elapsed);
      Point drift{-forward.x, 0, -forward.z};
      const bool hover = bp.Physics.MotionType == RULEUMT_Hover;
      if ((rig.walking || hover) && step > .0004f) {
        const float inverse = 1.f / std::sqrt(step);
        drift = Point(dx * inverse, 0, dz * inverse);
      }
      VTransform now;
      now.orient_ = mesh.curOrientation;
      now.pos_ = centre;
      const auto& map = *s.map;
      const float cover = Weather::Get().SnowCover();
      const float level = Water(map, centre);
      const bool overWater = Wet(level, Ground(map, centre));
      const float depth = overWater ? level - centre.y : 0.f;
      const float ratio = depth / std::max(.1f, rig.height);
      if (ratio >= 1.f) {
        trail.contacts = {};
        trail.hull = {};
        return;
      }

      bool dry = false, wet = false;
      std::array<Point, kMaxContacts> edge;
      static_assert(kMaxContacts <= 32);
      unsigned shoreline = 0;

      s.icons = candidate.icons;
      for (int i = 0; i < rig.count && s.remaining > 0; ++i) {
        const auto& src = rig.mounts[i];
        auto& contact = trail.contacts[i];
        auto offset = src.offset;
        if (src.kind == Front)
          offset.z -= .25f * src.scale;
        Point p;
        const auto local = Socket(mesh, src.bone, offset);
        (void)now.Apply(local, &p);
        const float ground = Ground(map, p), water = Water(map, p);
        if (Wet(water, ground)) {
          wet = true;
          if (!resting && rig.walking && !hover && Material(map, p).row != 230) {
            p.y = water + .012f;
            edge[i] = p;
            shoreline |= 1U << i;
          } else {
            contact = {};
          }
          continue;
        }
        dry = true;
        if (s.raining || (resting && contact.state != 1)) {
          contact = {};
          continue;
        }
        const bool snowy =
          cover > .20f && ground > water + .05f && map.GetHeightField()->GetNormal(p.x, p.z).y > 1.12f - .62f * cover;
        const auto& soil = snowy ? ForTerrain(202) : Material(map, p);
        const float rise = src.kind == Core ? .37f : soil.rise;
        if (src.kind == Front) {
          p.y = std::max(ground + .05f * src.scale, p.y - (soil.code == 164 ? 0.f : 1.25f * src.scale));
          Tread(s, trail, contact, p, soil.code, src.scale, elapsed);
          continue;
        }
        p.y = std::max(ground + (snowy ? Weather::Get().SnowHeight() : 0.f), p.y);
        if (
          resting &&
          !FinishingStep(
            std::abs(contact.position.x - p.x) + std::abs(contact.position.y - p.y - src.scale * rise) +
            std::abs(contact.position.z - p.z)
          )
        ) {
          // A planted foot can still lift later during the return to idle.
          continue;
        }
        if (candidate.distance < 100.f * 100.f)
          Scatter(s, trail, contact, p, soil, rig.timing, src.scale, elapsed);
        p.y += src.scale * rise;
        Emit(s, trail, contact, p, drift, soil, rig.timing, src.scale, src.kind, rig.walking, elapsed);
      }
      // Decide once all contacts have been tested. A dry foot keeps its own
      // dust even when the centre has already crossed the bank.
      const auto mode = WaterMode(
        rig.walking,
        hover,
        bp.Physics.MotionType == RULEUMT_AmphibiousFloating,
        dry,
        !resting && (wet || overWater),
        ratio
      );
      if (mode == WaterContact::Hover) {
        HoverWake(s, trail, rig, drift, step, elapsed);
        return;
      }
      if (mode != WaterContact::Hull)
        trail.hull = {};
      if (mode == WaterContact::None || s.remaining <= 0) {
        if (shoreline)
          for (int i = 0; i < rig.count; ++i)
            if (shoreline & (1U << i))
              trail.contacts[i] = {};
        return;
      }

      const float wakeSize = std::clamp(.35f + .27f * std::sqrt(std::max(.01f, rig.width * rig.length)), .40f, 2.4f);
      for (int i = 0; shoreline && i < rig.count && s.remaining > 0; ++i) {
        if (!(shoreline & (1U << i)))
          continue;
        if (mode == WaterContact::Feet)
          Spray(s, trail, trail.contacts[i], edge[i], wakeSize, elapsed);
        else
          trail.contacts[i] = {};
      }
      if (mode != WaterContact::Hull)
        return;
      const bool upper = ratio >= .74f, middle = ratio >= .46f;
      const float width = rig.width * (upper ? rig.upper : middle ? rig.middle : 1.f);
      const float side = width > .85f ? width * .39f : 0.f;
      const float reach = !upper && rig.length > 3.2f ? rig.length * (middle ? .19f : .31f) : 0.f;
      for (int i = 0; i < 4 && s.remaining > 0; ++i) {
        auto& c = trail.hull[i];
        if ((!side && i % 2) || (!reach && i >= 2)) {
          c.state = 0;
          continue;
        }
        Point p;
        (void)now.Apply(Point(i % 2 ? -side : side, 0, i >= 2 ? -reach : reach), &p);
        p.y = Water(map, p);
        if (!Wet(p.y, Ground(map, p)) || Material(map, p).row == 230) {
          c.state = 0;
          continue;
        }
        p.y += .012f;
        Spray(s, trail, c, p, wakeSize * (upper ? .55f : middle ? .86f : 1.f), elapsed);
      }
    }

  } // namespace

  void View(
    float distance,
    float maxZoom
  )
  {
    zoom = distance;
    fade = .89f * maxZoom;
  }

  void BreakTrail(
    std::uint32_t id
  )
  {
    if (current)
      current->moving.erase(id);
  }

  void Clear()
  {
    current.reset();
  }

  bool FreeDustBuffers()
  {
    if (!current || current->rendering || current->lanes.empty())
      return false;
    current->lanes.clear();
    current->remaining = 0;
    return true;
  }

  /**
   * Decide on the presentation thread, with the same sight and attachment
   * checks whether the worker packed this beat or the frame is drawing it directly.
   */
  static void ForEachReplacement(
    const SParticleBuffer& batch,
    const std::size_t first,
    const std::size_t end,
    auto&& omit
  )
  {
    const auto& sources = batch.mGroundAttachments;
    if (strength <= 0 || !current || sources.empty())
      return;
    auto* session = WLD_GetSession();
    if (!session || session != current->owner || session->GetSTIMap() != current->map)
      return;
    const auto begin = std::lower_bound(sources.begin(), sources.end(), first, [](const auto& item, std::size_t i) {
      return item.index < i;
    });
    for (auto it = begin; it != sources.end() && it->index < end; ++it) {
      if (Replaced(*current, *session, *it))
        omit(it->index);
    }
  }

  std::vector<std::uint32_t> ReplacedIndices(
    const SParticleBuffer& batch
  )
  {
    std::vector<std::uint32_t> result;
    ForEachReplacement(batch, 0, batch.mParticles.size(), [&](std::size_t index) {
      result.push_back(static_cast<std::uint32_t>(index));
    });
    return result;
  }

  void Submit(
    CWorldParticles& world,
    const SParticleBuffer& batch,
    std::size_t first,
    std::size_t end
  )
  {
    auto append = [&](std::size_t stop) {
      while (first < stop)
        world.AddWorldParticle(batch.mParticles[first++], nullptr);
    };
    ForEachReplacement(batch, first, end, [&](std::size_t index) {
      append(index);
      ++first;
    });
    append(end);
  }

  void Draw(
    const GeomCamera3& camera,
    int tick,
    std::size_t freeBuffers,
    std::size_t capacity
  )
  {
    if (strength <= 0) {
      if (current)
        Clear();
      return;
    }
    auto* session = WLD_GetSession();
    if (!session)
      return;
    const auto* world = session->GetSTIMap();
    if (!world || !world->GetHeightField())
      return;
    if (!current || current->owner != session || current->map != world || current->tick > tick) {
      Clear();
      current = std::make_unique<State>();
      current->owner = session;
      current->map = world;
      current->unpainted = MapDefault(*world, *session);
    }
    auto& s = *current;
    // Rain lets no new dust rise; what is in the air settles by itself, so none of it goes in one frame.
    s.raining = Weather::Get().Raining();
    const bool beat = s.tick != tick;
    if (beat) {
      std::erase_if(s.moving, [&](const auto& item) {
        return item.second.seen != s.tick;
      });
      s.views.clear();
      s.tick = tick;
      for (auto& lane : s.lanes)
        PruneExpiredParticleBucketWorkItems(lane->bucket, static_cast<float>(tick));
      std::erase_if(s.lanes, [](const auto& lane) {
        return lane->bucket.activeWorkItems.empty() && lane->bucket.pendingParticles.empty();
      });
      std::size_t used = 0;
      for (const auto& lane : s.lanes)
        used += lane->bucket.activeWorkItems.size();
      s.remaining = Budget(freeBuffers, capacity, used);
    }
    if (s.remaining > 0 && zoom < fade && std::find(s.views.begin(), s.views.end(), &camera) == s.views.end()) {
      s.views.push_back(&camera);
      Prepare(s);
      s.visible.clear();
      s.candidates.clear();
      CGeomSolid3 volume(camera.solid2);
      for (auto& plane : volume.planes_)
        plane.Constant += 24.f;
      session->GetEntitySpatialDbStorage()->CollectInVolume(s.visible, ENTITYTYPE_Unit, &volume);
      for (auto* entity : s.visible) {
        auto* unit = Visible(entity);
        if (!unit)
          continue;
        const auto* mesh = unit->mVariableData.mMeshBlueprint;
        if (!mesh || AtIcons(zoom, mesh->mIconFadeInZoom, fade))
          continue;
        const auto* bp = unit->GetBlueprint();
        if (!bp)
          continue;
        const Rig* rig = Resolve(s, *unit, *bp, *session);
        if (!rig)
          continue;
        auto& model = *unit->mMeshInstance;
        if (model.InterpolatedFieldsStale())
          model.UpdateInterpolatedFields();
        const Point ray = model.interpolatedPosition - camera.tranform.pos_;
        const float distance = ray.x * ray.x + ray.y * ray.y + ray.z * ray.z;
        s.candidates.push_back({unit, bp, rig, distance, mesh->mIconFadeInZoom});
      }
      std::sort(s.candidates.begin(), s.candidates.end(), [](const auto& a, const auto& b) {
        return a.distance < b.distance;
      });
      for (const auto& c : s.candidates) {
        if (s.remaining <= 0)
          break;
        Move(s, c);
      }
    }
    // All ordinary particle buckets have been given their buffers first.
    // A second camera can be at icon zoom while the first shows the tracks.
    s.rendering = true;
    // Keep the normal pass first, including buckets that need their buffers
    // at draw time. Gather the visible dust last so it, too, draws by bucket.
    if (ParticleBatchActive()) {
      bool queued = false;
      for (auto& lane : s.lanes) {
        if (!AtIcons(zoom, lane->icons, fade))
          queued |= PrepareParticleBucketAhead(lane->bucket, static_cast<float>(tick), false);
      }
      if (queued)
        GatherParticleBucketsAhead();
    }
    for (auto& lane : s.lanes) {
      if (!AtIcons(zoom, lane->icons, fade))
        RenderParticleBucket(lane->bucket, static_cast<float>(tick), false);
    }
    s.rendering = false;
  }
} // namespace moho::movementdust

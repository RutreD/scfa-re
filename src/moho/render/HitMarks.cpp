// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/render/HitMarks.h"

#include <algorithm>
#include <bit>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstring>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "scfa/core/utils/Logging.h"
#include "scfa/gal/Device.hpp"
#include "scfa/gal/GpuDriven.h"
#include "moho/console/CConCommand.h"
#include "moho/math/VMatrix4.h"
#include "moho/mesh/Mesh.h"
#include "moho/render/BoundDepthSupport.h"
#include "moho/render/CDecalTypes.h"
#include "moho/render/GroundHeights.h"
#include "moho/render/HitMarkOverlaps.h"
#include "moho/render/HitMarksShader.h"
#include "moho/render/ShadingRate.h"
#include "moho/render/SnowBlocks.h"
#include "moho/render/WRenViewport.h"
#include "moho/render/Weather.h"
#include "moho/render/camera/EyeRelative.h"
#include "moho/render/camera/GeomCamera3.h"
#include "moho/sim/CWldMap.h"
#include "moho/sim/CWldSession.h"
#include "moho/sim/STIMap.h"
#include "platform/GiveWay.h"

namespace moho
{
  int ren_HitMarks = 0;

  namespace
  {
    int ren_HitMarksSeconds = 300;

    TConVar<int> gTConVar_ren_HitMarks(
      "ren_HitMarks",
      "Craters and burnt ground stay where weapons hit (1); 0 off, the default. Direct3D 12 and Vulkan",
      &ren_HitMarks
    );
    int ren_HitMarksGrass = 1;
    int ren_HitMarksReplace = 1;
    TConVar<int> gTConVar_ren_HitMarksReplace(
      "ren_HitMarksReplace",
      "ren_HitMarks: 1 (default) a mark stands in for the game's own scorch at the hit, 0 both are drawn",
      &ren_HitMarksReplace
    );
    float ren_HitMarksDepth = 0.5f;
    TConVar<float> gTConVar_ren_HitMarksDepth(
      "ren_HitMarksDepth",
      "ren_HitMarks: how deep a crater's bowl looks as the view moves over it, 0 (flat) to 1; 0.5 the default",
      &ren_HitMarksDepth
    );
    int ren_HitMarksLean = 1;
    TConVar<int> gTConVar_ren_HitMarksLean(
      "ren_HitMarksLean",
      "ren_HitMarks with less work: 1 (default) the frame and the depth are read in place, not from copies, and a "
      "pixel of a deeper crater is given up first, with the same picture; 0 as before",
      &ren_HitMarksLean
    );
    int ren_HitMarksRate = 1;
    TConVar<int> gTConVar_ren_HitMarksRate(
      "ren_HitMarksRate",
      "ren_HitMarks with ren_WeatherSnowRate at work (Direct3D 12): 1 (default) marks on lying snow are worked out for "
      "one pixel of each block of 2x2, the one whose snow is, and marks under the snow as coarsely as the ground "
      "there; "
      "0 for every pixel",
      &ren_HitMarksRate
    );
    TConVar<int> gTConVar_ren_HitMarksGrass(
      "ren_HitMarksGrass",
      "ren_HitMarks: 1 (default) no grass or plants grow on a mark on the ground until it fades, 0 they stand on it",
      &ren_HitMarksGrass
    );
    TConVar<int> gTConVar_ren_HitMarksSeconds(
      "ren_HitMarksSeconds",
      "ren_HitMarks: how long a mark stays after the last hit there, in seconds of game time (300 the default)",
      &ren_HitMarksSeconds
    );

    constexpr std::size_t kMostMarks = 3000U;
    constexpr float kReach = kHitMarkReach;
    constexpr float kLargestRadius = 8.0f; // of a crater, world units
    constexpr std::int32_t kNever = std::numeric_limits<std::int32_t>::max();
    constexpr float kWidest = 1.5f; // how far hits inside a crater widen it, in the radii of one hit
    constexpr std::uint32_t kGroundBlock =
      8U;                                   // pixels across a block of the ground's colour (the shader's GROUND_BLOCK)
    constexpr float kBoxRoom = 2.0f;        // over and under the ground's own heights: the terrain is drawn coarser
    constexpr float kSmallestPixels = 1.5f; // of a crater's radius on screen
    constexpr float kFadeTicks = 300.0f;
    constexpr std::size_t kMostSeen = 8192U;
    constexpr std::int32_t kSeenTicks = 6000; // how long a scorch with no end of its own may be sent again

    struct MarkInstance
    {
      float at[2];
      float radius;
      float pit;
      float burn;
      float strength;
      float seed;
      float list; // where the marks that reach into this one are listed: an entry after the marks, twelve places
      float low;
      float high;
      float listed;  // how many are listed
      float onBurnt; // how much of a crater lies on burnt ground that is a mark of its own, 0..1
    };
    static_assert(sizeof(MarkInstance) == 48, "MarkInstance matches the shader's Mark");
    constexpr std::size_t kMostListed = sizeof(MarkInstance) / sizeof(float);
    constexpr std::size_t kMostKept = 32U; // found for a mark; the nearest kMostListed of them in view go to the shader

    struct HitMarksConstants
    {
      VMatrix4 viewProjection;
      VMatrix4 inverseViewProjection;
      float viewRect[4];
      float eye[4];
      float field[4];
      float sun[4];
      float late[4];
    };
    static_assert(sizeof(HitMarksConstants) == 208, "HitMarksConstants matches the shader's cbuffer");

    std::vector<MarkInstance> gInView; // Collect's, for Render

    /**
     * A destroyed unit's scorch stays over 200 seconds; a hit's at most 8 seconds and 17 more for each unit across.
     */
    [[nodiscard]] bool IsDeath(
      const SDecalInfo& decal,
      const float across,
      const std::int32_t tick
    )
    {
      if (decal.mStartTick == 0U) {
        // No end: a game on our server leaves it out when this client's clock is past it. Hits lay splats, larger
        // units decals.
        return decal.mIsSplat == 0U;
      }
      const auto ticks = static_cast<float>(static_cast<std::int32_t>(decal.mStartTick) - tick);
      return ticks > 100.0f + 170.0f * across;
    }

    /**
     * Whether a texture's name holds `word` (lower case), whatever the name's case.
     */
    [[nodiscard]] bool Names(
      const std::string_view texture,
      const std::string_view word
    )
    {
      const auto found =
        std::search(texture.begin(), texture.end(), word.begin(), word.end(), [](const char a, const char b) {
        return std::tolower(static_cast<unsigned char>(a)) == b;
      });
      return found != texture.end();
    }

    /**
     * A scorch a mark is made of. A large blast lays the picture and the relief of a wide crater with its scorch:
     * those go with it, the crater being a mark too.
     */
    [[nodiscard]] bool IsScorch(
      const SDecalInfo& decal,
      const float across
    )
    {
      const std::string_view texture(decal.mTexName1.c_str(), decal.mTexName1.size());
      const std::string_view type(decal.mType.c_str(), decal.mType.size());
      if (Names(texture, "scorch")) {
        return decal.mIsSplat != 0U || type == "Albedo";
      }
      return Names(texture, "crater") && HitMarkSizeOf(across, false).burnt > 0.0f &&
        (type == "Albedo" || type == "Normals");
    }
  } // namespace

  HitMarks& HitMarks::Get()
  {
    // Never destroyed: at the program's end that would wait for the thread that lists the craters' neighbours, which on
    // Windows cannot end any more once exit() runs.
    [[clang::no_destroy]] static HitMarks sMarks;
    return sMarks;
  }

  bool HitMarks::IsActive()
  {
    if (ren_HitMarks <= 0) {
      return false;
    }
    scfa::gal::Device* const device = scfa::gal::Device::GetInstance();
    if (device == nullptr) {
      return false;
    }
    const bool isNew = device != mDevice;
    if (isNew) {
      mDevice = device;
      mMarks.reset();
      mDepth.reset();
      mDepthCapacity = 0U;
      mPrograms = {};
      constexpr std::uint32_t kNeeded = scfa::gal::kGpuFeatureVertexPulling | scfa::gal::kGpuFeatureCompute;
      mSupported = BackendReadsBoundDepth(*device) && (device->GetGpuDrivenFeatures() & kNeeded) == kNeeded;
    }
    const bool drawn = mSupported && ChoosePrograms();
    if (isNew) {
      scfa::Logf("Hit marks: %s on this renderer", drawn ? "drawn" : "not");
    }
    return drawn;
  }

  bool HitMarks::ReadsFrame()
  {
    return ren_HitMarksLean > 0;
  }

  bool HitMarks::ChoosePrograms()
  {
    std::size_t index = static_cast<std::size_t>(HitMarkShaders::Plain);
    if (ren_HitMarksLean > 0) {
      index = static_cast<std::size_t>(
        mDevice->SamplesBoundDepth() ? HitMarkShaders::DepthInTheDraw : HitMarkShaders::OwnerFirst
      );
    }
    for (;; --index) {
      const auto shaders = static_cast<HitMarkShaders>(index);
      if (Build(shaders)) {
        mShaders = shaders;
        if (
          ren_HitMarksRate > 0 && shaders == HitMarkShaders::DepthInTheDraw &&
          (mDevice->GetGpuDrivenFeatures() & scfa::gal::kGpuFeatureShadingRates) != 0U
        ) {
          (void)Build(HitMarkShaders::InBlocks); // now, not at the first hit on snow
        }
        return true;
      }
      if (index == 0U) {
        return false;
      }
    }
  }

  bool HitMarks::Build(
    const HitMarkShaders shaders
  )
  {
    Programs& programs = mPrograms[static_cast<std::size_t>(shaders)];
    if (!programs.tried) {
      programs.tried = true;
      const std::string source = HitMarksSource(shaders);
      scfa::gal::GpuProgramDesc draw{};
      draw.source = source.c_str();
      draw.sourceBytes = source.size();
      draw.colorWriteMask = 0x07U; // alpha is the glow amount and the water mask
      draw.name = shaders == HitMarkShaders::InBlocks ? "HitMarksBlocks" : "HitMarks";
      draw.vertexEntry = "MarkVS";
      draw.pixelEntry = "MarkPS";
      draw.blend = scfa::gal::GpuBlend::MultiplyDouble;
      // Like the scraps, the first impact can arrive with a whole wave of wrecks.
      draw.prepareForBoundTargets = true;
      programs.draw = mDevice->CreateGpuProgram(draw);
      if (shaders == HitMarkShaders::InBlocks) {
        programs.fill = mPrograms[static_cast<std::size_t>(HitMarkShaders::DepthInTheDraw)].fill; // the same pass
      } else {
        scfa::gal::GpuProgramDesc fill{};
        fill.source = source.c_str();
        fill.sourceBytes = source.size();
        fill.name = "HitMarksDepth";
        fill.computeEntry = HitMarksFillEntry(shaders);
        programs.fill = mDevice->CreateGpuProgram(fill);
      }
    }
    return programs.draw != nullptr && programs.fill != nullptr;
  }

  void HitMarks::Tidy()
  {
    const CWldSession* const session = WLD_GetActiveSession();
    if (session != mSession) {
      mSession = session;
      mRecords.clear();
      mFree.clear();
      mLive = 0U;
      mLists = {};
      mListsStale = true;
      mSeen.clear();
      mTidiedAt = -1;
    }
    if (session == nullptr || session->mGameTick == mTidiedAt) {
      return;
    }
    const std::int32_t tick = session->mGameTick;
    if (tick < mTidiedAt) {
      mSeen.clear(); // a rewound replay sends what it lays again
    }
    mTidiedAt = tick;
    if (mSeen.size() > kMostSeen) {
      std::erase_if(mSeen, [tick](const auto& seen) {
        return tick >= seen.second;
      });
    }
    for (std::size_t i = 0U; i < mRecords.size(); ++i) {
      if (mRecords[i].live && (tick >= mRecords[i].goneAt || tick + 20 < mRecords[i].madeAt)) {
        Remove(i);
      }
    }
  }

  void HitMarks::Remove(
    const std::size_t index
  )
  {
    mRecords[index].live = false;
    mFree.push_back(static_cast<std::uint32_t>(index));
    --mLive;
    mListsStale = true;
  }

  bool HitMarks::ClearsGrass() const
  {
    return ren_HitMarksGrass != 0;
  }

  bool HitMarks::Add(
    const SDecalInfo& decal
  )
  {
    const float across = std::max(decal.mSize.x, decal.mSize.z);
    if (ren_HitMarks <= 0 || !std::isfinite(across) || across < 0.3f || !IsScorch(decal, across)) {
      return false; // tread marks, building pads and the like
    }
    if (!std::isfinite(decal.mPos.x) || !std::isfinite(decal.mPos.z) || !std::isfinite(decal.mRot.y)) {
      return false; // laid at no place at all
    }
    Tidy();
    const auto* const session = static_cast<const CWldSession*>(mSession);
    if (session == nullptr) {
      return false;
    }
    const std::array<float, 2> middle =
      DecalMiddle(decal.mPos.x, decal.mPos.z, decal.mSize.x, decal.mSize.z, decal.mRot.y);
    // the mark is the scorch where it is drawn: on this renderer, and on ground over the water
    bool standsIn = false;
    if (IWldTerrainRes* const terrain = REN_GetTerrainRes(); ren_HitMarksReplace != 0 && terrain != nullptr) {
      const STIMap* const map = terrain->mMap;
      standsIn = map != nullptr && map->mHeightField != nullptr && IsActive() &&
        map->mHeightField->GetElevation(middle[0], middle[1]) >= map->GetWaterElevationAt(middle[0], middle[1]);
    }
    if (std::string_view(decal.mType.c_str(), decal.mType.size()) == "Normals") {
      return standsIn; // the wide crater's relief: a mark has its own
    }
    const std::int32_t tick = session->mGameTick;
    const bool death = IsDeath(decal, across, tick);
    // a large blast's crater is small, and the ground round it burnt as far as the game's scorch went
    const HitMarkSize size = HitMarkSizeOf(across, death);
    // a scorch is sent again when a replay's viewer looks through another army; its number is soon another's
    const std::uint64_t place = (static_cast<std::uint64_t>(std::bit_cast<std::uint32_t>(decal.mPos.x)) << 32U) |
      std::bit_cast<std::uint32_t>(decal.mPos.z);
    const std::int32_t until = decal.mStartTick != 0U ? static_cast<std::int32_t>(decal.mStartTick) : tick + kSeenTicks;
    if (const auto [seen, isNew] = mSeen.try_emplace(place, until); !isNew) {
      const bool again = tick < seen->second;
      seen->second = until;
      if (again) {
        return standsIn;
      }
    }
    const std::int32_t stays = std::clamp(ren_HitMarksSeconds, 10, 7200) * 10;
    Record made{};
    made.at[0] = middle[0];
    made.at[1] = middle[1];
    // The whole mark, soot and all, keeps inside the square of the game's own scorch, which the game sizes by the
    // weapon's damage radius; a destroyed unit burns the ground more than it digs.
    made.radius = size.crater;
    // a large blast digs, and the burnt ground round it is a mark of its own
    const bool burns = death && size.burnt <= 0.0f;
    made.pit = burns ? 0.2f : 1.0f;
    made.burn = burns ? 0.8f : 0.2f;
    made.madeAt = tick;
    made.freshAt = tick;
    made.goneAt = tick + stays;
    made.snowAt = Weather::Get().SnowCover();
    if (size.burnt > 0.0f && standsIn) {
      // It stays as long as the game's scorch would have: for the whole game where that one has no end.
      Record wide = made;
      wide.radius = size.burnt;
      wide.pit = 0.0f;
      wide.burn = 1.0f;
      wide.goneAt =
        decal.mStartTick != 0U ? std::max(made.goneAt, static_cast<std::int32_t>(decal.mStartTick)) : kNever;
      bool known = false;
      for (Record& record : mRecords) {
        const float dx = record.at[0] - wide.at[0];
        const float dz = record.at[1] - wide.at[1];
        if (record.live && record.pit <= 0.0f && dx * dx + dz * dz < 0.25f * record.radius * record.radius) {
          // the same blast's other decals, or another on the same spot: one burnt ground, the widest and the longest
          if (wide.radius > record.radius) {
            record.radius = wide.radius;
            record.high = record.low - 1.0f;
            mListsStale = true;
          }
          record.goneAt = std::max(record.goneAt, wide.goneAt);
          record.freshAt = tick;
          record.snowAt = made.snowAt;
          known = true;
          break;
        }
      }
      if (!known) {
        Keep(wide);
      }
    }
    for (std::size_t i = 0U; i < mRecords.size(); ++i) {
      Record& record = mRecords[i];
      if (!record.live || record.pit <= 0.0f) {
        continue; // burnt ground with no crater takes no hits in: each digs its own
      }
      const float dx = record.at[0] - made.at[0];
      const float dz = record.at[1] - made.at[1];
      const float apart = dx * dx + dz * dz;
      if (apart < record.radius * record.radius && made.radius < 1.5f * record.radius) {
        // A hit inside a crater burns it more, widens it towards the hit and keeps it, so a shelled spot holds a few
        // large craters, not dozens dug into one another.
        record.burn = std::min(record.burn + 0.12f + 0.5f * made.burn * made.radius / record.radius, 1.0f);
        record.pit = std::max(record.pit, made.pit);
        const float wider = std::min(0.6f * (record.radius + std::sqrt(apart)), kWidest * made.radius);
        if (wider > record.radius) {
          record.radius = std::min(wider, kLargestRadius);
          mListsStale = true;
          record.high = record.low - 1.0f; // the heights under it are taken again
        }
        record.freshAt = tick;
        record.snowAt = made.snowAt;
        record.goneAt = tick + stays;
        return standsIn;
      }
    }
    Keep(made);
    return standsIn;
  }

  void HitMarks::Keep(
    const Record& made
  )
  {
    if (mLive >= kMostMarks) {
      // a crater before any wide burnt ground: those are few, and each stands for a scorch the game would have kept
      std::size_t oldest = mRecords.size();
      for (std::size_t i = 0U; i < mRecords.size(); ++i) {
        const Record& record = mRecords[i];
        if (!record.live) {
          continue;
        }
        if (oldest == mRecords.size()) {
          oldest = i;
          continue;
        }
        const Record& first = mRecords[oldest];
        if ((record.pit <= 0.0f) != (first.pit <= 0.0f) ? first.pit <= 0.0f : record.freshAt < first.freshAt) {
          oldest = i;
        }
      }
      if (oldest < mRecords.size()) {
        Remove(oldest);
      }
    }
    std::size_t place = mRecords.size();
    if (mFree.empty()) {
      mRecords.emplace_back();
    } else {
      place = mFree.back();
      mFree.pop_back();
    }
    Record& kept = mRecords[place];
    kept = made;
    kept.live = true;
    kept.born = ++mBorn;
    ++mLive;
    mListsStale = true;
  }

  bool HitMarks::MayShowOnGround(
    const GeomCamera3& camera,
    const STIMap& map,
    const int height
  ) const
  {
    if (ren_HitMarks <= 0 || mLive == 0U || map.mHeightField == nullptr) {
      return false;
    }
    const bool snowLies = Weather::Get().SnowCover() >= kHitMarkSnowLies;
    const auto& eye = camera.inverseView.r[3];
    const float pixelsPerUnit = camera.projection.r[1].y * static_cast<float>(height) * 0.5f;
    for (const Record& record : mRecords) {
      if (!record.live || (snowLies && HitMarkOnSnow(record.snowAt))) {
        continue;
      }
      // by the way over the ground alone first: it needs no height, and most marks of a battle elsewhere end here
      const float aside = std::hypot(record.at[0] - eye.x, record.at[1] - eye.z);
      if (record.radius * pixelsPerUnit < kSmallestPixels * aside) {
        continue;
      }
      moho::math::Sphere3f around{};
      around.Center = {record.at[0], map.mHeightField->GetElevation(record.at[0], record.at[1]), record.at[1]};
      around.Radius = record.radius * kReach + 1.0f;
      if (camera.solid2.Intersects(around)) {
        return true;
      }
    }
    return false;
  }

  bool HitMarks::Collect(
    const Layer layer,
    const GeomCamera3& camera,
    const STIMap& map,
    const int width,
    const int height
  )
  {
    std::vector<MarkInstance>& sAll = gInView;
    sAll.clear();
    mLayer = layer;
    Tidy();
    const auto* const session = static_cast<const CWldSession*>(mSession);
    const float snow = Weather::Get().SnowCover();
    if (snow < kHitMarkSnowLies) {
      if (layer == Layer::Snow) {
        return false;
      }
      for (Record& record : mRecords) {
        record.snowAt = 0.0f; // the snow it lay on has melted: the next snow falls on it as on the ground
      }
    }
    if (
      mLive == 0U || session == nullptr || width < 8 || height < 8 || REN_GetTerrainRes() == nullptr ||
      map.mHeightField == nullptr
    ) {
      return false;
    }
    CHeightField& field = *map.mHeightField;
    const auto& eye = camera.inverseView.r[3];
    const float pixelsPerUnit = camera.projection.r[1].y * static_cast<float>(height) * 0.5f;
    const float tick = static_cast<float>(session->mGameTick) + MeshInstance::sCurrentInterpolant;
    const bool onSnow = layer == Layer::Snow;

    std::vector<const Record*> burntGround;
    for (const Record& record : mRecords) {
      if (record.live && record.pit <= 0.0f && HitMarkOnSnow(record.snowAt) == onSnow) {
        burntGround.push_back(&record);
      }
    }
    if (mListsComing.valid() && mListsComing.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
      mLists = mListsComing.get();
    }
    if (mListsStale && !mListsComing.valid()) {
      // Find neighbours on another thread only after a change. Craters join other craters. The wider patches of
      // burnt ground share their soot separately so a blast's own crater still shows through it.
      std::vector<HitMarkDisc> discs(mRecords.size());
      std::vector<std::uint32_t> born(mRecords.size());
      for (std::size_t index = 0U; index < mRecords.size(); ++index) {
        const Record& record = mRecords[index];
        const bool takesPart = record.live &&
          field.GetElevation(record.at[0], record.at[1]) >= map.GetWaterElevationAt(record.at[0], record.at[1]);
        discs[index] = {
          record.at[0], record.at[1], record.radius, takesPart ? record.radius * kReach : 0.0f, record.pit <= 0.0f
        };
        born[index] = record.born;
      }
      mListsComing = std::async(std::launch::async, [discs = std::move(discs), born = std::move(born)]() mutable {
        // A dense field takes over 100 ms, and no frame waits for it.
        const auto giveWay = platform::GiveWay(platform::GiveWay::Thread::OfThisAsync);
        Lists lists;
        lists.born = std::move(born);
        HitMarkOverlaps(discs, kMostKept, lists.starts, lists.listed);
        return lists;
      });
      mListsStale = false;
    }
    // a record's place among the marks in view, for the lists: -1 out of view, or when the lists are of another mark
    static std::vector<std::int32_t> sPlaceOf;
    static std::vector<std::uint32_t> sRecordOf; // the record of a mark in view
    sPlaceOf.assign(mRecords.size(), -1);
    sRecordOf.clear();
    for (std::size_t index = 0U; index < mRecords.size(); ++index) {
      Record& record = mRecords[index];
      if (!record.live || HitMarkOnSnow(record.snowAt) != onSnow) {
        continue;
      }
      const float ground = field.GetElevation(record.at[0], record.at[1]);
      if (ground < map.GetWaterElevationAt(record.at[0], record.at[1])) {
        continue;
      }
      const float away = std::hypot(record.at[0] - eye.x, ground - eye.y, record.at[1] - eye.z);
      const float pixels = record.radius * pixelsPerUnit / std::max(away, 0.001f);
      if (pixels < kSmallestPixels) {
        continue;
      }
      moho::math::Sphere3f around{};
      around.Center = {record.at[0], ground, record.at[1]};
      around.Radius = record.radius * kReach + 1.0f;
      if (!camera.solid2.Intersects(around)) {
        continue;
      }
      const float age = std::max(tick - static_cast<float>(record.madeAt), 0.0f);
      const float calm = std::max(tick - static_cast<float>(record.freshAt), 0.0f);
      const float left = std::max(static_cast<float>(record.goneAt) - tick, 0.0f);
      MarkInstance mark{};
      mark.at[0] = record.at[0];
      mark.at[1] = record.at[1];
      mark.radius = record.radius;
      mark.pit = record.pit;
      mark.burn = record.burn;
      // in under the blast, out over the last half minute, under snow that fell since, and thin before it is too small;
      // a mark on the ground keeps its strength under the snow, which is drawn over both alike
      mark.strength = std::min(age / 3.0f, 1.0f) * std::min(left / kFadeTicks, 1.0f) *
        std::clamp(pixels / kSmallestPixels - 1.0f, 0.0f, 1.0f) * HitMarkThroughSnow(snow, record.snowAt, calm);
      if (mark.strength <= 0.0f && onSnow) {
        continue; // buried
      }
      mark.seed = std::fmod(std::fabs(record.at[0] * 0.7548f + record.at[1] * 0.5698f), 1.0f);
      if (record.high < record.low) {
        // once for a mark: the heights of the ground it lies on
        const float reach = record.radius * kReach + 1.0f;
        record.low = ground;
        record.high = ground;
        for (float dz = -reach; dz <= reach; dz += 1.0f) {
          for (float dx = -reach; dx <= reach; dx += 1.0f) {
            const float here = field.GetElevation(
              std::clamp(record.at[0] + dx, 0.0f, static_cast<float>(field.Width() - 1)),
              std::clamp(record.at[1] + dz, 0.0f, static_cast<float>(field.Height() - 1))
            );
            record.low = std::min(record.low, here);
            record.high = std::max(record.high, here);
          }
        }
      }
      if (record.pit > 0.0f) {
        // a crater in burnt ground burns it no blacker: the soot is there already, all of it within a radius
        for (const Record* const wide : burntGround) {
          const float apart = std::hypot(record.at[0] - wide->at[0], record.at[1] - wide->at[1]);
          mark.onBurnt =
            std::max(mark.onBurnt, std::clamp((1.4f * wide->radius - apart) / (0.4f * wide->radius), 0.0f, 1.0f));
        }
      }
      mark.low = record.low - kBoxRoom;
      mark.high = record.high + kBoxRoom + Weather::Get().SnowHeight();
      if (index < mLists.born.size() && mLists.born[index] == record.born) {
        sPlaceOf[index] = static_cast<std::int32_t>(sAll.size());
      }
      sRecordOf.push_back(static_cast<std::uint32_t>(index));
      sAll.push_back(mark);
    }
    mInView = sAll.size();
    // For each mark the nearest marks in view whose ground overlaps its own, in entries after the marks: the shader
    // gives every point of the ground to the mark it lies deepest in, so craters dug into one another join.
    for (std::size_t i = 0U; i < mInView; ++i) {
      const std::uint32_t record = sRecordOf[i];
      if (sPlaceOf[record] < 0) {
        continue; // made since the last search: joined from the next one on
      }
      float entry[kMostListed]{};
      const std::size_t kept = HitMarkNeighboursInView(
        mLists.listed.data() + mLists.starts[record],
        mLists.listed.data() + mLists.starts[record + 1U],
        sPlaceOf,
        kMostListed,
        entry
      );
      if (kept == 0U) {
        continue;
      }
      sAll[i].list = static_cast<float>(sAll.size());
      sAll[i].listed = static_cast<float>(kept);
      MarkInstance listed{};
      std::memcpy(&listed, entry, sizeof(listed));
      sAll.push_back(listed);
    }
    return !sAll.empty();
  }

  void HitMarks::Render(
    const GeomCamera3& camera,
    const STIMap& map,
    scfa::gal::RenderTarget& frame,
    scfa::gal::GpuBuffer* const sunOnGround,
    const int x,
    const int y,
    const int width,
    const int height
  )
  {
    const std::vector<MarkInstance>& sAll = gInView;
    IWldTerrainRes* const terrain = REN_GetTerrainRes();
    GroundHeights& heights = GroundHeights::Get();
    if (
      sAll.empty() || terrain == nullptr || map.mHeightField == nullptr || !heights.Upload(*mDevice, *map.mHeightField)
    ) {
      return;
    }
    const auto& eye = camera.inverseView.r[3];
    const float pixelsPerUnit = camera.projection.r[1].y * static_cast<float>(height) * 0.5f;
    if (mMarks == nullptr) {
      scfa::gal::GpuBufferDesc desc{};
      desc.name = "GroundHitMarks";
      desc.stride = sizeof(MarkInstance);
      desc.capacity = static_cast<std::uint32_t>(2U * kMostMarks); // the marks, then an entry of neighbours for each
      mMarks = mDevice->CreateGpuBuffer(desc);
      if (mMarks == nullptr) {
        return;
      }
    }
    mDevice->UpdateGpuBuffer(*mMarks, 0U, static_cast<std::uint32_t>(sAll.size()), sAll.data());

    HitMarksConstants constants{};
    constants.viewProjection = camera.viewProjection;
    constants.inverseViewProjection = EyeRelativeInverseViewProjection(camera);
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

    constants.late[0] = mLayer == Layer::Snow ? 1.0f : 0.0f;
    constants.late[1] = Weather::Get().SnowHeight();
    constants.late[2] = std::clamp(ren_HitMarksDepth, 0.0f, 1.0f);
    constants.late[3] = 1.0f;

    // The view's depth as a buffer, a value per pixel, unless the draw can read the bound depth target; after those the
    // colour of the ground per block of pixels, as no draw can read the colour target it is bound with.
    const bool depthInDraw = mShaders == HitMarkShaders::DepthInTheDraw;
    // Added in our engine implementation (ren_HitMarksRate): as coarsely as what the marks lie on, or under.
    const ShadingRate& rates = ShadingRate::Get();
    const HitMarkShading shading =
      HitMarkShadingOf(ren_HitMarksRate, mLayer == Layer::Snow, rates.Ready(), rates.SnowBlocksDrawn());
    const bool inBlocks = shading == HitMarkShading::InBlocks && depthInDraw && Build(HitMarkShaders::InBlocks);
    if (inBlocks) {
      constants.field[3] = snowblocks::Packed(rates.SnowPlace());
    }
    const Programs& programs = mPrograms[static_cast<std::size_t>(inBlocks ? HitMarkShaders::InBlocks : mShaders)];
    const auto across = static_cast<std::uint32_t>(width);
    const auto down = static_cast<std::uint32_t>(height);
    const std::uint32_t blocksAcross = (across + kGroundBlock - 1U) / kGroundBlock;
    const std::uint32_t blocksDown = (down + kGroundBlock - 1U) / kGroundBlock;
    const std::uint32_t values = (depthInDraw ? 0U : across * down) + blocksAcross * blocksDown;
    if (mDepth == nullptr || values > mDepthCapacity) {
      scfa::gal::GpuBufferDesc desc{};
      desc.name = "HitMarksDepth";
      desc.stride = sizeof(float);
      desc.capacity = values;
      desc.shaderWrite = true;
      mDepth = mDevice->CreateGpuBuffer(desc);
      mDepthCapacity = mDepth != nullptr ? values : 0U;
      if (mDepth == nullptr) {
        return;
      }
    }
    scfa::gal::GpuDispatch fill{};
    fill.program = programs.fill.get();
    fill.bindings.constants = &constants;
    fill.bindings.constantBytes = sizeof(constants);
    fill.bindings.writeBuffers[0] = mDepth.get();
    fill.bindings.targets[0] = &frame;
    fill.bindings.readBoundDepth = !depthInDraw;
    // groups of 8x8 threads: one a pixel, or one a block
    fill.groupsX = ((depthInDraw ? blocksAcross : across) + 7U) / 8U;
    fill.groupsY = ((depthInDraw ? blocksDown : down) + 7U) / 8U;
    mDevice->DispatchGpuProgram(fill);

    scfa::gal::GpuDrawCall draw{};
    draw.bindings.constants = &constants;
    draw.bindings.constantBytes = sizeof(constants);
    draw.bindings.readBuffers[0] = mDepth.get();
    draw.bindings.readBuffers[1] = heights.Buffer();
    draw.bindings.readBuffers[2] = mMarks.get();
    draw.bindings.readBuffers[3] = sunOnGround != nullptr ? sunOnGround : heights.Buffer();
    draw.bindings.readBoundDepth = depthInDraw;
    draw.program = programs.draw.get();
    draw.vertexCountPerInstance = 36U; // the six sides of a mark's box
    draw.instanceCount = static_cast<std::uint32_t>(mInView);
    std::optional<ShadingRateScope> coarse;
    if (inBlocks || shading == HitMarkShading::AsTheGround) {
      coarse.emplace(inBlocks);
    }
    mDevice->DrawGpuProgram(draw);
  }
} // namespace moho

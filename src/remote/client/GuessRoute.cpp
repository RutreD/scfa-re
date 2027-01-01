// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "remote/client/GuessRoute.h"

#include <algorithm>
#include <chrono>
#include <cctype>
#include <cstring>
#include <string_view>
#include <utility>

#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/sim/STIMap.h"
#include "remote/client/SyncRebuilder.h"

namespace scfa::remote::client
{
  /**
   * PredictRoute.cpp's cap values are the sim's.
   */
  static_assert(std::to_underlying(moho::EOccupancyCaps::OC_LAND) == 0x1u);
  static_assert(std::to_underlying(moho::EOccupancyCaps::OC_SEABED) == 0x2u);
  static_assert(std::to_underlying(moho::EOccupancyCaps::OC_SUB) == 0x4u);
  static_assert(std::to_underlying(moho::EOccupancyCaps::OC_WATER) == 0x8u);

  namespace
  {
    constexpr std::uint8_t kEveryLayer = 0xFFu;
    constexpr std::uint64_t kStructuresOld = 10; // views: how old the structures taken may be for `MayStand`
    // Cells searched for all the units ordered at one view, and for each one after that: enough to get round what is
    // near.
    constexpr std::size_t kMostSearched = 24000;
    constexpr std::size_t kLeastSearched = 64;

    /**
     * The footprint the sim uses for an entity: its alternate one while either flag says so (Entity::GetFootprint).
     */
    [[nodiscard]] const moho::SFootprint& ActiveFootprint(
      const moho::REntityBlueprint& blueprint,
      const moho::SSTIEntityVariableData* const data
    ) noexcept
    {
      const bool alt = data != nullptr && (data->mUsingAltFootprint != 0u || data->mUsingAltFootprintSecondary != 0u);
      return alt ? blueprint.mAltFootprint : blueprint.mFootprint;
    }

    [[nodiscard]] bool IgnoresStructures(
      const moho::SFootprint& footprint
    ) noexcept
    {
      return (static_cast<std::uint8_t>(footprint.mFlags) &
              static_cast<std::uint8_t>(moho::EFootprintFlags::FPFLAG_IgnoreStructures)) != 0u;
    }

    [[nodiscard]] bool HasCategory(
      const moho::REntityBlueprint& blueprint,
      const std::string_view category
    ) noexcept
    {
      return std::ranges::any_of(blueprint.mCategories, [category](const auto& name) {
        return std::ranges::equal(
          std::string_view{name.c_str(), name.size()}, category, [](const char a, const char b) {
          return std::toupper(static_cast<unsigned char>(a)) == std::toupper(static_cast<unsigned char>(b));
        }
        );
      });
    }
  } // namespace

  bool COwnRouteGuesser::TakeStructures(
    const moho::STIMap& map,
    const CSyncRebuilder& rebuilder,
    const std::uint64_t viewStamp,
    const std::uint64_t mostOld
  )
  {
    if (map.mHeightField == nullptr) {
      return false;
    }
    const std::int32_t width = map.mHeightField->width - 1;
    const std::int32_t height = map.mHeightField->height - 1;
    if (width <= 0 || height <= 0) {
      return false;
    }
    if (mTaken && viewStamp - mStamp <= mostOld && mWidth == width && mHeight == height) {
      return true;
    }
    // The structures this client holds, of every army, on the cells the sim marks for them (their occupy rects or
    // footprints), with the layers their footprints take: every immobile unit but ferry beacons and upgrades, which
    // stand on ground another unit holds (as Unit's construction claims ground).
    mTaken = true;
    mStamp = viewStamp;
    mWidth = width;
    mHeight = height;
    mStructureCells.clear();
    mPassCache.clear();
    std::vector<SOccupyRect> rects;
    std::vector<SCellRect> cells;
    rebuilder.ForEachLive([&](const std::uint32_t entity, const moho::SSTIEntityVariableData& data) {
      CSyncRebuilder::SHeldView other;
      if (
        !rebuilder.FindHeld(entity, false, other) || !other.isUnit || other.blueprint == nullptr || data.mIsDead != 0u
      ) {
        return;
      }
      const auto* const blueprint = static_cast<const moho::RUnitBlueprint*>(other.blueprint);
      const moho::ERuleBPUnitMovementType motion = blueprint->Physics.MotionType;
      if (motion >= moho::RULEUMT_Land && motion <= moho::RULEUMT_AmphibiousFloating) {
        return; // it moves: not part of the ground's shape
      }
      if (HasCategory(*blueprint, "FERRYBEACON") || HasCategory(*blueprint, "UPGRADE")) {
        return;
      }
      const moho::SFootprint& structureFootprint = ActiveFootprint(*blueprint, &data);
      const auto& pos = data.mCurTransform.pos_;
      rects.clear();
      for (const moho::RUnitBlueprintOccupyRect& rect : blueprint->Physics.OccupyRects) {
        rects.push_back(SOccupyRect{rect.CenterOffsetX, rect.CenterOffsetZ, rect.HalfSizeX, rect.HalfSizeZ});
      }
      StructureCells(structureFootprint.mSizeX, structureFootprint.mSizeZ, rects, pos.x, pos.z, cells);
      const std::uint8_t layers = TakenLayers(std::to_underlying(structureFootprint.mOccupancyCaps));
      for (const SCellRect& cell : cells) {
        for (std::int32_t z = std::max(cell.z0, 0); z < std::min(cell.z1, mHeight); ++z) {
          for (std::int32_t x = std::max(cell.x0, 0); x < std::min(cell.x1, mWidth); ++x) {
            mStructureCells[CellKey(x, z)] |= layers;
          }
        }
      }
    });
    return true;
  }

  std::uint32_t COwnRouteGuesser::CellKey(
    const std::int32_t x,
    const std::int32_t z
  ) const noexcept
  {
    return static_cast<std::uint32_t>(z) * static_cast<std::uint32_t>(mWidth) + static_cast<std::uint32_t>(x);
  }

  COwnRouteGuesser::Answers& COwnRouteGuesser::AnswersFor(
    const moho::SFootprint& footprint,
    const std::uint8_t layers
  )
  {
    // The footprint's answers, by its sizes, caps and the limits the terrain test reads. Sparse: a search touches a
    // few thousand cells of maps of up to 16 million.
    std::uint64_t signature = static_cast<std::uint64_t>(footprint.mSizeX) |
      (static_cast<std::uint64_t>(footprint.mSizeZ) << 8) |
      (static_cast<std::uint64_t>(std::to_underlying(footprint.mOccupancyCaps)) << 16) |
      (static_cast<std::uint64_t>(static_cast<std::uint8_t>(footprint.mFlags)) << 24) |
      (static_cast<std::uint64_t>(layers) << 32);
    for (const float limit : {footprint.mMaxSlope, footprint.mMinWaterDepth, footprint.mMaxWaterDepth}) {
      std::uint32_t bits = 0;
      std::memcpy(&bits, &limit, sizeof(bits));
      signature = signature * 1099511628211ull ^ bits;
    }
    return mPassCache[signature];
  }

  bool COwnRouteGuesser::Passable(
    const moho::STIMap& map,
    const moho::SFootprint& footprint,
    const std::uint8_t layers,
    Answers& answers,
    const std::int32_t x,
    const std::int32_t z
  )
  {
    if (x < 0 || z < 0 || x + footprint.mSizeX > mWidth || z + footprint.mSizeZ > mHeight) {
      return false;
    }
    const auto [known, added] = answers.try_emplace(CellKey(x, z), false);
    if (!added) {
      return known->second;
    }
    // As the sim's mobile test and occupancy filter (OCCUPY_MobileCheck, OCCUPY_Filter): the ground's caps for the
    // footprint, less the layers a structure takes at the footprint's origin cell.
    const moho::SOCellPos cell{static_cast<std::int16_t>(x), static_cast<std::int16_t>(z)};
    const auto caps = static_cast<std::uint8_t>(
      std::to_underlying(moho::OCCUPY_MobileCheck(footprint, map, cell)) & layers &
      std::to_underlying(footprint.mOccupancyCaps)
    );
    const auto taken = mStructureCells.find(CellKey(x, z));
    known->second =
      CapsLeft(caps, taken != mStructureCells.end() ? taken->second : 0u, IgnoresStructures(footprint)) != 0u;
    return known->second;
  }

  std::optional<ERouteResult> COwnRouteGuesser::Guess(
    const moho::STIMap& map,
    const CSyncRebuilder& rebuilder,
    const std::uint64_t viewStamp,
    const std::uint32_t id,
    const float fromX,
    const float fromZ,
    const float toX,
    const float toZ,
    std::vector<std::array<float, 2>>& corners
  )
  {
    corners.clear();
    const auto started = std::chrono::steady_clock::now();
    CSyncRebuilder::SHeldView held;
    if (!rebuilder.FindHeld(id, false, held) || held.blueprint == nullptr) {
      return std::nullopt;
    }
    const moho::SFootprint& footprint = ActiveFootprint(*held.blueprint, held.data);
    if (!TakeStructures(map, rebuilder, viewStamp, 0u)) {
      return std::nullopt;
    }
    SRouteRequest request;
    request.fromX = fromX;
    request.fromZ = fromZ;
    request.toX = toX;
    request.toZ = toZ;
    request.sizeX = std::max<std::int32_t>(1, footprint.mSizeX);
    request.sizeZ = std::max<std::int32_t>(1, footprint.mSizeZ);
    Answers& answers = AnswersFor(footprint, kEveryLayer);
    const auto passable = [&](const std::int32_t x, const std::int32_t z) {
      return Passable(map, footprint, kEveryLayer, answers, x, z);
    };
    if (viewStamp != mSearchedStamp) {
      mSearchedStamp = viewStamp;
      mSearched = 0;
    }
    std::size_t expanded = 0;
    request.expanded = &expanded;
    request.mostExpanded =
      std::clamp(kMostSearched - std::min(mSearched, kMostSearched), kLeastSearched, kMostExpanded);
    const ERouteResult result = PlanRoute(request, passable, corners);
    mSearched += expanded;
    ++mCounts[static_cast<std::size_t>(result)];
    mUnsure = result != ERouteResult::Straight && result != ERouteResult::Found;
    mMilliseconds += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
    return result;
  }

  bool COwnRouteGuesser::MayStand(
    const moho::STIMap& map,
    const CSyncRebuilder& rebuilder,
    const std::uint64_t viewStamp,
    const std::uint32_t id,
    const float x,
    const float z
  )
  {
    CSyncRebuilder::SHeldView held;
    if (
      !rebuilder.FindHeld(id, false, held) || held.blueprint == nullptr || held.data == nullptr ||
      !TakeStructures(map, rebuilder, viewStamp, kStructuresOld)
    ) {
      return true;
    }
    const moho::SFootprint& footprint = ActiveFootprint(*held.blueprint, held.data);
    const moho::SOCellPos cell = footprint.ToCellPos(moho::math::Vector3f{x, 0.0f, z});
    // (A unit on the surface doesn't count the room under it, as in the sim's own test.)
    const std::uint8_t layers = held.data->mLayerMask == moho::LAYER_Water
      ? static_cast<std::uint8_t>(~std::to_underlying(moho::EOccupancyCaps::OC_SUB))
      : kEveryLayer;
    return Passable(map, footprint, layers, AnswersFor(footprint, layers), cell.x, cell.z);
  }

  bool COwnRouteGuesser::WayUnsure(
    const CSyncRebuilder& rebuilder,
    const std::uint32_t id,
    const float fromX,
    const float fromZ,
    const std::vector<std::array<float, 2>>& way
  ) const
  {
    if (mUnsure) {
      return true;
    }
    CSyncRebuilder::SHeldView held;
    if (mStructureCells.empty() || !rebuilder.FindHeld(id, false, held) || held.blueprint == nullptr) {
      return false;
    }
    const moho::SFootprint& footprint = ActiveFootprint(*held.blueprint, held.data);
    // (As for the route: only a structure that takes a layer the unit goes on is in its way.)
    const auto caps = static_cast<std::uint8_t>(std::to_underlying(footprint.mOccupancyCaps));
    const bool ignoresStructures = IgnoresStructures(footprint);
    return PassesStructures(footprint.mSizeX, footprint.mSizeZ, fromX, fromZ, way, [&](const SCellRect& cells) {
      for (std::int32_t z = std::max(cells.z0, 0); z < std::min(cells.z1, mHeight); ++z) {
        for (std::int32_t x = std::max(cells.x0, 0); x < std::min(cells.x1, mWidth); ++x) {
          const auto taken = mStructureCells.find(
            static_cast<std::uint32_t>(z) * static_cast<std::uint32_t>(mWidth) + static_cast<std::uint32_t>(x)
          );
          if (taken != mStructureCells.end() && CapsLeft(caps, taken->second, ignoresStructures) != caps) {
            return true;
          }
        }
      }
      return false;
    });
  }
} // namespace scfa::remote::client

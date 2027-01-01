// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/path/SNavGoal.h"

#include <cstdlib>
#include <new>
#include <typeinfo>

#include "scfa/core/containers/ReadArchive.h"
#include "scfa/core/containers/WriteArchive.h"
#include "scfa/core/utils/Global.h"
#include "moho/entity/Entity.h"
#include "moho/sim/SOCellPos.h"
#include "scfa/core/reflection/StaticInitPhase.h"

namespace
{
  [[nodiscard]] moho::SNavGoalTypeInfo* AcquireSNavGoalTypeInfo()
  {
    static moho::SNavGoalTypeInfo sInstance;
    return &sInstance;
  }

  moho::SNavGoalSerializer gSNavGoalSerializer;

} // namespace

namespace moho
{
  scfa::RType* SNavGoal::sType = nullptr;

  /**
   * Builds a one-cell goal rectangle from one cell coordinate and clears the
   * secondary rectangle/layer payload.
   */
  SNavGoal::SNavGoal(
    const SOCellPos cellPos
  ) noexcept
  {
    mPos1.x0 = cellPos.x;
    mPos1.z0 = cellPos.z;
    mPos1.x1 = cellPos.x + 1;
    mPos1.z1 = cellPos.z + 1;

    mPos2.x0 = 0;
    mPos2.z0 = 0;
    mPos2.x1 = 0;
    mPos2.z1 = 0;
    mLayer = LAYER_None;
  }

  SOCellPos NearestGoalEdgeCell(
    const SNavGoal& goal,
    const SOCellPos from
  )
  {
    // Here the last row and column of the goal are the ones before its maximum.
    SNavGoal edge = goal;
    edge.maxX = goal.maxX - 1;
    edge.maxZ = goal.maxZ - 1;
    std::int32_t bestX = goal.minX;
    std::int32_t bestZ = goal.minZ;
    float bestDistSq = scfa::pInf;
    (void)AnyGoalEdgeCell(edge, [&](const std::int32_t x, const std::int32_t z) {
      const auto dx = static_cast<std::int16_t>(from.x - static_cast<std::int16_t>(x));
      const auto dz = static_cast<std::int16_t>(from.z - static_cast<std::int16_t>(z));
      const float distSq =
        (static_cast<float>(dx) * static_cast<float>(dx)) + (static_cast<float>(dz) * static_cast<float>(dz));
      if (distSq < bestDistSq) {
        bestDistSq = distSq;
        bestX = x;
        bestZ = z;
      }
      return false; // the nearest cell of the whole edge, the first of equals
    });
    return SOCellPos{static_cast<std::int16_t>(bestX), static_cast<std::int16_t>(bestZ)};
  }

  /**
   * Loads the first rectangle, secondary rectangle, and layer payload in
   * exact binary archive order.
   */
  void SNavGoal::MemberDeserialize(
    scfa::ReadArchive* const archive
  )
  {
    const scfa::RRef ownerRef{};

    archive->Read(scfa::RTypeOf<scfa::Rect2i>(), &mPos1, ownerRef);
    archive->Read(scfa::RTypeOf<scfa::Rect2i>(), &mPos2, ownerRef);
    archive->Read(scfa::RTypeOf<moho::ELayer>(), &mLayer, ownerRef);
  }

  /**
   * Stores the first rectangle, secondary rectangle, and layer payload in
   * exact binary archive order.
   */
  void SNavGoal::MemberSerialize(
    scfa::WriteArchive* const archive
  ) const
  {
    const scfa::RRef ownerRef{};

    archive->Write(scfa::RTypeOf<scfa::Rect2i>(), &mPos1, ownerRef);
    archive->Write(scfa::RTypeOf<scfa::Rect2i>(), &mPos2, ownerRef);
    archive->Write(scfa::RTypeOf<moho::ELayer>(), &mLayer, ownerRef);
  }

  /**
   * Preregisters the `SNavGoal` RTTI descriptor with the reflection map.
   */
  SNavGoalTypeInfo::SNavGoalTypeInfo()
    : scfa::RType()
  {
    scfa::PreRegisterRType(typeid(SNavGoal), this);
  }

  /**
   * Releases the reflected field and base vector storage.
   */
  SNavGoalTypeInfo::~SNavGoalTypeInfo() = default;

  /**
   * Returns the reflected type label for `SNavGoal`.
   */
  const char* SNavGoalTypeInfo::GetName() const
  {
    return "SNavGoal";
  }

  /**
   * Sets the reflected size and finalizes the type.
   */
  void SNavGoalTypeInfo::Init()
  {
    size_ = sizeof(SNavGoal);
    scfa::RType::Init();
    Finish();
  }

  /**
   * Constructs the static `SNavGoalTypeInfo` instance, which preregisters it.
   */
  void register_SNavGoalTypeInfo()
  {
    (void)AcquireSNavGoalTypeInfo();
  }

  /**
   * Forces this translation unit's global `SNavGoalSerializer` instance to link into the reflection bootstrap sequence.
   */
  void register_SNavGoalSerializer()
  {
    (void)gSNavGoalSerializer;
  }
} // namespace moho

namespace
{
  struct SNavGoalBootstrap
  {
    SNavGoalBootstrap()
    {
      moho::register_SNavGoalTypeInfo();
      moho::register_SNavGoalSerializer();
    }
  };

  [[maybe_unused]] SNavGoalBootstrap gSNavGoalBootstrap;
} // namespace

// Phase-1 pre-registration: run these descriptor registrations ahead of
// every consumer that calls scfa::LookupRType. See StaticInitPhase.h.
SCFA_PREREGISTER_INIT(
  register_SNavGoalTypeInfo_cc117b,
  moho::register_SNavGoalTypeInfo
)

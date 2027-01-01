// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <type_traits>

#include "legacy/thread/Mutex.h"
#include "scfa/core/containers/FastVector.h"
#include "IResources.h"
#include "ISimResources.h"
#include "legacy/containers/Vector.h"
#include "ResourceDeposit.h"

namespace scfa
{
  class RType;
}

namespace moho
{
  class CSimResources : public ISimResources
  {
  public:
    /**
     * Saves this object's members. Inlined into
     * `scfa::SerSaveLoadHelper<CSimResources>::Serialize`.
     */
    void MemberSerialize(scfa::WriteArchive* archive);

    /**
     * Loads this object's members. Inlined into
     * `scfa::SerSaveLoadHelper<CSimResources>::Deserialize`.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    static scfa::RType* sType;

    /**
     * Initializes the resource mutex and clears the deposit vector.
     */
    CSimResources();

    /**
     * Allocates one `CSimResources` object and runs in-place construction,
     * returning `nullptr` on allocation failure.
     */
    [[nodiscard]] static CSimResources* Create();

    /**
     * Releases mutex/vector storage and optionally deletes `this` via deleting
     * destructor thunk.
     */
    ~CSimResources() override;

    void AddDeposit(EDepositType type, scfa::Rect2i* pos) override;

    void AddDepositPoint(EDepositType type, moho::math::Vector3f* pos, moho::math::Vector2i* size) override;

    const fa::vector<ResourceDeposit>& GetDeposits() const override;

    fa::vector<ResourceDeposit>& GetDeposits() override;

    bool IsDepositAt(scfa::Rect2i* pos, EDepositType type) override;

    bool IsDepositAtPoint(moho::math::Vector3f* pos, moho::math::Vector2i* size, EDepositType type) override;

    void DepositCollides(
      CGeomSolid3* solid,
      CHeightField* field,
      scfa::fastvector<ResourceDeposit>* outDeposits,
      EDepositType type
    ) override;

    bool DepositIsInArea(EDepositType type, scfa::Rect2i* area) override;

    bool DepositIsInAreaPoint(EDepositType type, moho::math::Vector3f* pos, moho::math::Vector2i* size) override;

    bool FindClosestDeposit(GridPos* from, GridPos* outPos, float radius, EDepositType type) override;

    bool AreaHasDeposit(EDepositType type, scfa::Rect2f* area) override;

    /**
     * Source parity: FAF binary patch helper `SimGetDepositsAroundPoint`. Collects deposits whose centers are within
     * `radius` from (`x`, `z`), optionally filtered by `type` (`kNone` means any type).
     */
    void GetDepositsAroundPoint(
      float x,
      float z,
      float radius,
      EDepositType type,
      scfa::fastvector<ResourceDepositDistance>* outDeposits
    ) const;

  public:
    fa::vector<ResourceDeposit> deposits_;
    fa::mutex lock_;
  };

  /**
   * Added in our engine implementation (sim_DepositIndex): a deposit list was written outside
   * `AddDeposit` (a load), so every thread rebuilds its deposit index.
   */
  void RES_NoteDepositsChanged() noexcept;
  /**
   * Added in our engine implementation (sim_PlaceCheckMemo): moves whenever any deposit list changes (see
   * RES_NoteDepositsChanged).
   */
  [[nodiscard]] std::uint32_t RES_DepositEpoch() noexcept;

  static_assert(std::is_polymorphic<ISimResources>::value, "ISimResources must remain polymorphic");
} // namespace moho

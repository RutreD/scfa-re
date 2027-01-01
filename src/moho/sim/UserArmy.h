// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include <memory>
#include "legacy/containers/String.h"
#include "legacy/containers/Vector.h"
#include "moho/misc/WeakObject.h"
#include "moho/misc/WeakPtr.h"
#include "moho/sim/CIntelGrid.h"
#include "moho/sim/SSTIArmyConstantData.h"
#include "moho/sim/SSTIArmyVariableData.h"
#include "moho/misc/WeakSet.h"
#include "moho/math/Vector3.h"

namespace LuaPlus
{
  class LuaObject;
  class LuaState;
} // namespace LuaPlus

namespace moho
{
  class CWldSession;
  class UserEntity;
  class UserUnit;

  /**
   * `UserArmy` is the client-side army mirror. It starts with the serialized
   * army payload (`SSTIArmyConstantData`, then `SSTIArmyVariableData`) and
   * appends the runtime-only registries the UI needs.
   */
  class UserArmy : public SSTIArmyConstantData
  {
  public:
    enum class EReconGridMask : std::uint8_t
    {
      None = 0x00,
      Explored = 0x01,
      Fog = 0x02,
      Both = 0x03,
    };

    /**
     * Builds one client-side army mirror: constructs the serialized army payload, binds the owning session, empties the
     * avatar/engineer/factory registries and copies the sim-supplied constant data over the payload.
     */
    UserArmy(CWldSession* session, const SSTIArmyConstantData& constantData);

    /**
     * Retires one client-side army mirror: empties the quick-select avatar registry and both idle registries, destroys
     * the two registry head sentinels, releases the avatar buffer.
     */
    ~UserArmy();

    UserArmy(const UserArmy&) = delete;
    UserArmy& operator=(const UserArmy&) = delete;

    /**
     * Returns a retained shared-pointer view of the explored recon grid.
     */
    [[nodiscard]] std::shared_ptr<CIntelGrid> GetExploredReconGrid() const;

    /**
     * Returns a retained shared-pointer view of the fog recon grid.
     */
    [[nodiscard]] std::shared_ptr<CIntelGrid> GetFogReconGrid() const;

    /**
     * Tests ally-bitset membership for `armyIndex`.
     */
    [[nodiscard]] bool IsAlly(std::uint32_t armyIndex) const;

    /**
     * Tests enemy-bitset membership for `armyIndex`.
     */
    [[nodiscard]] bool IsEnemy(std::uint32_t armyIndex) const;

    /**
     * Resolves visibility for a grid cell using own and allied recon grids.
     */
    [[nodiscard]] bool CanSeeCell(std::int32_t x, std::int32_t z, EReconGridMask gridMask) const;

    /**
     * Converts world position to grid cell and delegates to `CanSeeCell`.
     */
    [[nodiscard]] bool CanSeePoint(const moho::math::Vector3f& worldPos, EReconGridMask gridMask) const;

    /**
     * Returns a copy of `mAvatars` (the vector copy constructor).
     * `cfunc_GetArmyAvatarsL` walks the copy.
     */
    [[nodiscard]] fa::vector<WeakPtr<UserUnit>> GetAvatars() const;

    /**
     * Returns a copy of the idle-engineer registry: `WeakSet`'s copy constructor, `begin()` over `mEngineers` feeding
     * the set's range constructor, so the copy holds live units only. `cfunc_GetIdleEngineersL` walks the copy.
     */
    [[nodiscard]] WeakSet<UserUnit> GetIdleEngineers();

    /**
     * The same body as `GetIdleEngineers` over `mFactories`.
     * `cfunc_GetIdleFactoriesL` walks the copy.
     */
    [[nodiscard]] WeakSet<UserUnit> GetIdleFactories();

  public:
    /**
     * The inherited `SSTIArmyConstantData` payload comes first.
     */
    SSTIArmyVariableData mVarDat;

    /**
     * Weak references to an army link into `mWeakRefs`, a member rather than a
     * base, so the army names it for `WeakPtr<UserArmy>`.
     */
    [[nodiscard]] static WeakObject* WeakLinkHeadOf(
      UserArmy* const army
    ) noexcept
    {
      return army != nullptr ? &army->mWeakRefs : nullptr;
    }

    /**
     * The army whose `mWeakRefs` is `head`: the member-to-owner step (`head - 0x1E0` on x86).
     */
    [[nodiscard]] static UserArmy* FromWeakLinkHead(
      WeakObject* const head
    ) noexcept
    {
      return head != nullptr
        ? reinterpret_cast<UserArmy*>(reinterpret_cast<std::byte*>(head) - offsetof(UserArmy, mWeakRefs))
        : nullptr;
    }

    /**
     * Head of the intrusive chain of `WeakPtr<UserArmy>` nodes referencing us.
     * `CUserSoundManager`'s listener-army hook links itself here.
     */
    WeakObject mWeakRefs;

    CWldSession* mSession;

    /**
     * Quick-select avatars: units whose blueprint `QuickSelectPriority` is
     * positive register here from `UserUnit::UserUnit`.
     */
    fa::vector<WeakPtr<UserUnit>> mAvatars;

    /**
     * Idle-engineer registry, populated from `UserUnit::Tick` and read by
     * `GetIdleEngineers`.
     */
    WeakSet<UserUnit> mEngineers;

    /**
     * Idle-factory registry, populated from `UserUnit::Tick` and read by
     * `GetIdleFactories`.
     */
    WeakSet<UserUnit> mFactories;
  };

  /**
   * Resolves one Lua user-army selector (1-based numeric index or army name)
   * to one `UserArmy*` in the active world session.
   */
  [[nodiscard]] UserArmy* USER_ResolveArmyFromLuaState(LuaPlus::LuaState* state, const LuaPlus::LuaObject& armyObject);

  // The constant-data payload is the base subobject; its own field offsets are
  // asserted in SSTIArmyConstantData.h.
} // namespace moho

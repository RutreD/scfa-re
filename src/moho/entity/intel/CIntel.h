// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "moho/core/PartSlab.h"
#include <cstddef>
#include <cstdint>
#include <memory>

#include "moho/math/Vector3.h"

namespace scfa
{
  class RRef;
  class RType;
  class ReadArchive;
  class WriteArchive;
} // namespace scfa

namespace moho
{
  class CAiReconDBImpl;
  class CIntelCounterHandle;
  class CIntelGrid;
  class CIntelPosHandle;
  struct RUnitBlueprintIntel;
  class Sim;

  struct IntelHandleDeleter
  {
    static void operator()(CIntelPosHandle* handle) noexcept;
  };

  using IntelHandle = std::unique_ptr<CIntelPosHandle, IntelHandleDeleter>;
  static_assert(sizeof(IntelHandle) == sizeof(CIntelPosHandle*), "IntelHandle must occupy one pointer");

  struct CIntelToggleState
  {
    std::uint8_t present;
    std::uint8_t enabled;
  };

  /**
   * Runtime intel manager owned by Entity.
   */
  class CIntel
  {
  public:
    SCFA_PART_SLAB_ALLOCATED // Added in our engine implementation, sim_UnitParts
      static constexpr std::size_t kHandleCount = 9u;

    /**
     * `CIntel::WriteArchive` walks the toggle block as a flat run of five
     * `{present, enabled}` pairs, so the lanes are one array, not five
     * unrelated members.
     */
    static constexpr std::size_t kToggleCount = 5u;

    /**
     * Returns cached reflected type metadata for `CIntel`, resolving it
     * through RTTI lookup on first use.
     */
    [[nodiscard]] static scfa::RType* StaticGetClass();
    static scfa::RType* sType;

    /**
     * Initializes all intel handle slots to null and clears all
     * `{present,enabled}` toggle-state pairs.
     */
    CIntel();

    /**
     * Compiler-generated teardown of the nine owning handle slots.
     */
    ~CIntel();

    /**
     * Initializes intel handles and toggle presence flags from
     * `RUnitBlueprintIntel` radii/booleans and owning recon/sim pointers.
     */
    CIntel(const RUnitBlueprintIntel* blueprintIntel, Sim* sim, CAiReconDBImpl* reconDB);

    /**
     * Forces position refresh pass across all active intel handles.
     */
    void ForceUpdate(const moho::math::Vector3f& position, std::int32_t tick);

    /**
     * Updates armed intel handles against new position and updates
     * per-handle tick stamps.
     */
    void Update(const moho::math::Vector3f& position, std::int32_t tick);

    /**
     * Reads all 9 intel-handle pointers and 5 toggle-state pairs from archive,
     * replacing any existing handle instances.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    /**
     * Writes all 9 intel-handle pointers as owned tracked pointers and then
     * serializes 5 toggle-state `{present,enabled}` pairs.
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;

    /**
     * Initializes or replaces one intel lane (vision/radar/sonar/omni/counter
     * fields/toggle lanes) against recon grids.
     */
    void InitIntel(std::int32_t intelType, std::uint32_t radius, CAiReconDBImpl* reconDB, Sim* sim);

    [[nodiscard]] bool HasActiveJamming() const noexcept;

  private:
    /**
     * Clears one `{present,enabled}` toggle pair.
     */
    static void BoolFieldInit(CIntelToggleState* toggleState);

  public:
    /**
     * Indexed by EIntel: slot 0 is unused; Vision through CloakField occupy
     * slots 1 through 8. Owned handles are destroyed in reverse array order, as
     * in Entity's teardown.
     */
    IntelHandle mIntelHandles[kHandleCount];

    /**
     * The five toggle lanes sit in `EIntel` order starting at `INTEL_Jammer`,
     * indexed by the raw `EIntel` value. The blueprint constructor writes the
     * same lanes by name and agrees, and so does `ApplyReconCounters`, which
     * suppresses LOS, radar and sonar from them.
     */
    union
    {
      struct
      {
        CIntelToggleState mJamming;      // INTEL_Jammer = 9
        CIntelToggleState mSpoof;        // INTEL_Spoof = 10
        CIntelToggleState mCloak;        // INTEL_Cloak = 11
        CIntelToggleState mRadarStealth; // INTEL_RadarStealth = 12
        CIntelToggleState mSonarStealth; // INTEL_SonarStealth = 13
      };
      CIntelToggleState mToggleStates[kToggleCount];
    };

#if SCFA_ARCH_64BIT
    /**
     * Added in our engine implementation (sim_IntelSettledSkip): what the last ForceUpdate left. While the position
     * stays bit-equal and the tick is before `mSettledDue` (the first tick an enabled handle's periodic refresh
     * comes due), ForceUpdate would change nothing. Valid only while nothing else touched a handle.
     */
    moho::math::Vector3f mSettledPos{};
    std::int32_t mSettledDue = 0;
    std::uint8_t mSettledValid = 0u;
    void DropSettled() noexcept
    {
      mSettledValid = 0u;
    }
#endif
  };
} // namespace moho

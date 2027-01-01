// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "CIntel.h"

#include <cstring>
#include <limits>
#include <stdexcept>
#include <typeinfo>

#include "CIntelCounterHandle.h"
#include "CIntelPosHandle.h"
#include "moho/console/CConCommand.h"
#include "scfa/core/containers/ArchiveSerialization.h"
#include "scfa/core/containers/ReadArchive.h"
#include "scfa/core/containers/WriteArchive.h"
#include "scfa/core/reflection/Reflection.h"
#include "scfa/core/utils/Logging.h"
#include "moho/ai/CAiReconDBImpl.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/unit/core/EIntelTypeInfo.h"

namespace
{

  [[nodiscard]] scfa::RRef MakePosHandleRef(
    moho::CIntelPosHandle* const handle
  )
  {
    scfa::RRef out{};
    scfa::RType* const baseType = scfa::RTypeOf<moho::CIntelPosHandle>();
    out.mObj = handle;
    out.mType = baseType;
    if (!handle || !baseType) {
      return out;
    }

    try {
      scfa::RType* dynamicType = scfa::LookupRType(typeid(*handle));
      if (!dynamicType) {
        return out;
      }

      std::int32_t baseOffset = 0;
      if (!dynamicType->IsDerivedFrom(baseType, &baseOffset)) {
        out.mType = dynamicType;
        return out;
      }

      out.mObj = scfa::CompleteObject(handle, baseOffset);
      out.mType = dynamicType;
      return out;
    } catch (...) {
      return out;
    }
  }

  /**
   * `CIntel::Update` decides whether a handle has to be re-rastered by calling `Vector3<float>::CompareArrays` on the
   * new and last positions: a 12-byte memcmp, i.e. `moho::math::Vector3f::operator!=`.
   */
  [[nodiscard]] bool PositionChanged(
    const moho::CIntelPosHandle& handle,
    const moho::math::Vector3f& position
  ) noexcept
  {
    return position != handle.mLastPos;
  }
} // namespace

namespace moho
{
  scfa::RType* CIntel::sType = nullptr;

  void IntelHandleDeleter::operator()(
    CIntelPosHandle* const handle
  ) noexcept
  {
    handle->Destroy(1);
  }

  CIntel::~CIntel() = default;

  /**
   * Returns cached reflected type metadata for `CIntel`, resolving it
   * through RTTI lookup on first use.
   */
  scfa::RType* CIntel::StaticGetClass()
  {
    if (!sType) {
      sType = scfa::LookupRType(typeid(CIntel));
    }
    return sType;
  }

  /**
   * Initializes all intel handle slots to null and clears all
   * `{present,enabled}` toggle-state pairs.
   */
  CIntel::CIntel()
    : mIntelHandles{}
  {
    for (CIntelToggleState& toggleState : mToggleStates) {
      BoolFieldInit(&toggleState);
    }
  }

  /**
   * Initializes intel handles and toggle presence flags from
   * `RUnitBlueprintIntel` radii/booleans and owning recon/sim pointers.
   */
  CIntel::CIntel(
    const RUnitBlueprintIntel* const blueprintIntel,
    Sim* const sim,
    CAiReconDBImpl* const reconDB
  )
    : CIntel()
  {
    if (blueprintIntel->VisionRadius != 0u) {
      InitIntel(1, blueprintIntel->VisionRadius, reconDB, sim);
    }
    if (blueprintIntel->WaterVisionRadius != 0u) {
      InitIntel(2, blueprintIntel->WaterVisionRadius, reconDB, sim);
    }
    if (blueprintIntel->RadarRadius != 0u) {
      InitIntel(3, blueprintIntel->RadarRadius, reconDB, sim);
    }
    if (blueprintIntel->SonarRadius != 0u) {
      InitIntel(4, blueprintIntel->SonarRadius, reconDB, sim);
    }
    if (blueprintIntel->OmniRadius != 0u) {
      InitIntel(5, blueprintIntel->OmniRadius, reconDB, sim);
    }
    if (blueprintIntel->RadarStealthFieldRadius != 0u) {
      InitIntel(6, blueprintIntel->RadarStealthFieldRadius, reconDB, sim);
    }
    if (blueprintIntel->SonarStealthFieldRadius != 0u) {
      InitIntel(7, blueprintIntel->SonarStealthFieldRadius, reconDB, sim);
    }
    if (blueprintIntel->CloakFieldRadius != 0u) {
      InitIntel(8, blueprintIntel->CloakFieldRadius, reconDB, sim);
    }

    mJamming.present =
      static_cast<std::uint8_t>((blueprintIntel->JammerBlips != 0u && blueprintIntel->JamRadius.max != 0u) ? 1u : 0u);
    mCloak.present = static_cast<std::uint8_t>(blueprintIntel->Cloak != 0u ? 1u : 0u);
    mSpoof.present = static_cast<std::uint8_t>(blueprintIntel->SpoofRadius.max != 0u ? 1u : 0u);
    mSonarStealth.present = static_cast<std::uint8_t>(blueprintIntel->SonarStealth != 0u ? 1u : 0u);
    mRadarStealth.present = static_cast<std::uint8_t>(blueprintIntel->RadarStealth != 0u ? 1u : 0u);
  }

  /**
   * Clears one `{present,enabled}` toggle pair.
   */
  void CIntel::BoolFieldInit(
    CIntelToggleState* const toggleState
  )
  {
    toggleState->present = 0u;
    toggleState->enabled = 0u;
  }

  /**
   * Forces position refresh pass across all active intel handles.
   */
  bool sim_IntelSettledSkip = true;
  TConVar<bool> gTConVar_sim_IntelSettledSkip(
    "sim_IntelSettledSkip",
    "64-bit: an entity whose position is bit-equal to the last intel update's skips its intel handles until one of its "
    "enabled handles is due for the periodic refresh (same sim).",
    &sim_IntelSettledSkip
  );

  void CIntel::ForceUpdate(
    const moho::math::Vector3f& position,
    const std::int32_t tick
  )
  {
#if SCFA_ARCH_64BIT
    if (
      sim_IntelSettledSkip && mSettledValid != 0u && tick < mSettledDue &&
      std::memcmp(&position, &mSettledPos, sizeof(position)) == 0
    ) {
      // Each enabled handle saw this exact position last time and either moved to it or stayed within its
      // threshold; none is due; a disabled handle already holds it. UpdatePos would change nothing.
      return;
    }
#endif
    for (std::size_t i = 0; i < kHandleCount; ++i) {
      CIntelPosHandle* const handle = mIntelHandles[i].get();
      if (!handle) {
        continue;
      }

      handle->UpdatePos(tick, position);
    }
#if SCFA_ARCH_64BIT
    if (sim_IntelSettledSkip) {
      bool valid = true;
      std::int32_t due = std::numeric_limits<std::int32_t>::max();
      for (std::size_t i = 0; i < kHandleCount; ++i) {
        const CIntelPosHandle* const handle = mIntelHandles[i].get();
        if (handle == nullptr || handle->mEnabled == 0u) {
          continue;
        }
        if (handle->mRadius == 0u) {
          valid = false; // a zero threshold refreshes on every call
          break;
        }
        const std::int32_t handleDue = handle->mLastTickUpdated + 6; // UpdatePos: (tick - last) > 5
        if (handleDue < due) {
          due = handleDue;
        }
      }
      mSettledPos = position;
      mSettledDue = due;
      mSettledValid = valid ? 1u : 0u;
    }
#endif
  }

  /**
   * Updates armed intel handles against new position and updates
   * per-handle tick stamps.
   */
  void CIntel::Update(
    const moho::math::Vector3f& position,
    const std::int32_t tick
  )
  {
#if SCFA_ARCH_64BIT // sim_IntelSettledSkip
    DropSettled();
#endif

    for (std::size_t i = 0; i < kHandleCount; ++i) {
      CIntelPosHandle* const handle = mIntelHandles[i].get();
      if (!handle) {
        continue;
      }

      if (handle->mEnabled != 0u) {
        const std::uint32_t savedRadius = handle->mRadius;
        if (PositionChanged(*handle, position)) {
          handle->SubViz();
          handle->mLastPos = position;
          handle->mRadius = savedRadius;
          handle->AddViz();
        }
      } else {
        handle->mLastPos = position;
      }

      handle->mLastTickUpdated = tick;
    }
  }

  /**
   * Reads all 9 intel-handle pointers and 5 toggle-state pairs from archive,
   * replacing any existing handle instances.
   */
  void CIntel::MemberDeserialize(
    scfa::ReadArchive* const archive
  )
  {
    const scfa::RRef ownerRef{};
#if SCFA_ARCH_64BIT // sim_IntelSettledSkip
    DropSettled();
#endif
    for (std::size_t i = 0; i < kHandleCount; ++i) {
      CIntelPosHandle* loaded = nullptr;
      archive->ReadPointerOwned(&loaded, &ownerRef);
      mIntelHandles[i].reset(loaded);
    }

    for (CIntelToggleState& toggle : mToggleStates) {
      bool present = false;
      bool enabled = false;
      archive->ReadBool(&present);
      archive->ReadBool(&enabled);
      toggle.present = static_cast<std::uint8_t>(present ? 1u : 0u);
      toggle.enabled = static_cast<std::uint8_t>(enabled ? 1u : 0u);
    }
  }

  /**
   * Writes all 9 intel-handle pointers as owned tracked pointers and then
   * serializes 5 toggle-state `{present,enabled}` pairs.
   */
  void CIntel::MemberSerialize(
    scfa::WriteArchive* const archive
  ) const
  {
    for (std::size_t i = 0; i < kHandleCount; ++i) {
      scfa::WriteRawPointer(
        archive, MakePosHandleRef(mIntelHandles[i].get()), scfa::TrackedPointerState::Owned, scfa::RRef{}
      );
    }

    for (const CIntelToggleState& toggle : mToggleStates) {
      archive->WriteBool(toggle.present != 0u);
      archive->WriteBool(toggle.enabled != 0u);
    }
  }

  /**
   * Initializes or replaces one intel lane (vision/radar/sonar/omni/counter
   * fields/toggle lanes) against recon grids.
   */
  void CIntel::InitIntel(
    const std::int32_t intelType,
    const std::uint32_t radius,
    CAiReconDBImpl* const reconDB,
    Sim* const sim
  )
  {
#if SCFA_ARCH_64BIT // sim_IntelSettledSkip
    DropSettled();
#endif
    switch (intelType) {
    case 1: {
      std::shared_ptr<CIntelGrid> grid = reconDB ? reconDB->ReconGetVisionGrid() : std::shared_ptr<CIntelGrid>{};
      mIntelHandles[INTEL_Vision].reset(new CIntelPosHandle(radius, grid));
      grid.reset();
      return;
    }
    case 2: {
      std::shared_ptr<CIntelGrid> grid = reconDB ? reconDB->ReconGetWaterGrid() : std::shared_ptr<CIntelGrid>{};
      mIntelHandles[INTEL_WaterVision].reset(new CIntelPosHandle(radius, grid));
      grid.reset();
      return;
    }
    case 3: {
      std::shared_ptr<CIntelGrid> grid = reconDB ? reconDB->ReconGetRadarGrid() : std::shared_ptr<CIntelGrid>{};
      mIntelHandles[INTEL_Radar].reset(new CIntelPosHandle(radius, grid));
      grid.reset();
      return;
    }
    case 4: {
      std::shared_ptr<CIntelGrid> grid = reconDB ? reconDB->ReconGetSonarGrid() : std::shared_ptr<CIntelGrid>{};
      mIntelHandles[INTEL_Sonar].reset(new CIntelPosHandle(radius, grid));
      grid.reset();
      return;
    }
    case 5: {
      std::shared_ptr<CIntelGrid> grid = reconDB ? reconDB->ReconGetOmniGrid() : std::shared_ptr<CIntelGrid>{};
      mIntelHandles[INTEL_Omni].reset(new CIntelPosHandle(radius, grid));
      grid.reset();
      return;
    }
    case 6:
      mIntelHandles[INTEL_RadarStealthField].reset(
        new CIntelCounterHandle(radius, sim, INTELCOUNTER_RadarStealthField, reconDB)
      );
      return;
    case 7:
      mIntelHandles[INTEL_SonarStealthField].reset(
        new CIntelCounterHandle(radius, sim, INTELCOUNTER_SonarStealthField, reconDB)
      );
      return;
    case 8:
      mIntelHandles[INTEL_CloakField].reset(new CIntelCounterHandle(radius, sim, INTELCOUNTER_CloakField, reconDB));
      return;
    case INTEL_Jammer:
      mJamming.present = 1u;
      return;
    case INTEL_Cloak:
      mCloak.present = 1u;
      return;
    case INTEL_RadarStealth:
      mRadarStealth.present = 1u;
      return;
    case INTEL_SonarStealth:
      mSonarStealth.present = 1u;
      return;
    default:
      scfa::Warnf("Intel kind %i unknown", intelType);
      return;
    }
  }

  bool CIntel::HasActiveJamming() const noexcept
  {
    return mJamming.present != 0u && mJamming.enabled != 0u;
  }
} // namespace moho

namespace moho
{
  struct CIntelSerializer : scfa::SerSaveLoadHelper<CIntel>
  {};
} // namespace moho

namespace
{
  moho::CIntelSerializer gCIntelSerializer;
} // namespace

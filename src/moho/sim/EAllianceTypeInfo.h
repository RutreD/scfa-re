// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include "scfa/core/reflection/Reflection.h"

namespace moho
{
  /**
   * Owns the reflected enum descriptor for `EAlliance`.
   */
  enum EAlliance : std::int32_t
  {
    ALLIANCE_Neutral = 0,
    ALLIANCE_Ally = 1,
    ALLIANCE_Enemy = 2,
    /**
     * Sentinel "no alliance filter" value used by build-placement / target
     * scanners (e.g. CAiBrain::CanBuildStructureAt) to disable the alliance gate.
     */
    ALLIANCE_None = 3,
  };

  /**
   * Owns reflected metadata for the `EAlliance` enum.
   */
  class EAllianceTypeInfo final : public scfa::REnumType
  {
  public:
    /**
     * Scalar deleting-destructor lane for the `EAlliance` enum descriptor.
     */
    ~EAllianceTypeInfo() override;

    /**
     * Returns the reflected type label for `EAlliance`.
     */
    [[nodiscard]] const char* GetName() const override;

    /**
     * Writes the enum width, installs values, and finalizes metadata.
     */
    void Init() override;

  private:
    /**
     * Registers the `ALLIANCE_` enum names and values.
     */
    void AddEnums();
  };

  /**
   * Runs `EAlliance` typeinfo preregistration.
   */
  void register_EAllianceTypeInfo();
} // namespace moho

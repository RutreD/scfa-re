// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

namespace scfa
{
  class ReadArchive;
  class WriteArchive;
  class RType;
} // namespace scfa

namespace moho
{
  struct RUnitBlueprint;

  /**
   * The world layers an entity can occupy. A bitmask: `SFootprint` and the
   * occupancy grid test several at once, while `Entity::mVarDat.mLayerMask`
   * holds exactly one.
   */
  enum ELayer : std::int32_t

  {

    LAYER_None = 0,

    LAYER_Land = 1,

    LAYER_Seabed = 2,

    LAYER_Sub = 4,

    LAYER_Water = 8,

    LAYER_Air = 16,

    LAYER_Orbit = 32,
  };

  enum EEntityAttribute : std::int32_t

  {

    ENTATTR_Vision = 0,

    ENTATTR_WaterVision = 1,

    ENTATTR_Radar = 2,

    ENTATTR_Sonar = 3,

    ENTATTR_Omni = 4,

    ENTATTR_RadarStealthField = 5,

    ENTATTR_SonarStealthField = 6,

    ENTATTR_CloakField = 7,

    ENTATTR_Jammer = 8,

    ENTATTR_Spoof = 9,

    ENTATTR_Cloak = 10,

    ENTATTR_RadarStealth = 11,

    ENTATTR_SonarStealth = 12,
  };

  /**
   * The eight intel lanes an entity publishes to the recon grid. Each word is a
   * radius in the low 31 bits and an enable flag in the sign bit, which is what
   * `GetRange` / `IsEnabled` split apart.
   */
  struct SSTIIntelAttributes
  {
    std::uint32_t vision;
    std::uint32_t waterVision;
    std::uint32_t omni;
    std::uint32_t radarStealth;
    std::uint32_t cloak;
    std::uint32_t radar;
    std::uint32_t sonar;
    std::uint32_t sonarStealth;
  };

  /**
   * Reflected payload wrapper for the engine's entity-intel attribute lanes.
   *
   * The wrapper keeps the behavior typed without reintroducing any raw offset
   * access.
   */

  struct EntityAttributes : SSTIIntelAttributes

  {

    inline static scfa::RType* sType = nullptr;

    /**
     * Returns the masked intel range magnitude for a stored attribute lane,
     * or zero for the field/jammer/spoof lanes that do not carry a range.
     */

    [[nodiscard]] std::uint32_t GetRange(EEntityAttribute attribute) const noexcept;

    /**
     * Stores a new intel radius magnitude in the selected lane while preserving
     * the lane's sign bit. The field/jammer/spoof lanes are ignored.
     */

    void SetIntelRadius(EEntityAttribute attribute, int radius) noexcept;

    /**
     * Writes the sign-bit enable flag for one intel-bearing lane while
     * preserving the stored radius payload.
     */

    void SetEnabled(EEntityAttribute attribute, bool enabled) noexcept;

    /**
     * Loads all eight intel payload lanes from archive storage in field order.
     */

    void MemberDeserialize(scfa::ReadArchive* archive);

    /**
     * Stores all eight intel payload lanes to archive storage in field order.
     */

    void MemberSerialize(scfa::WriteArchive* archive) const;

    /**
     * Seeds intel lanes from unit-blueprint intel radii, setting the enable
     * sign bit for non-zero ranges.
     */

    void Initialize(const RUnitBlueprint* blueprint);
  };

  static_assert(sizeof(EntityAttributes) == sizeof(SSTIIntelAttributes), "EntityAttributes size must match payload");
} // namespace moho

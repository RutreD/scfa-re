// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include <memory>
#include "legacy/containers/String.h"
#include "legacy/containers/Vector.h"
#include "moho/collision/ECollisionShape.h"
#include "moho/misc/InstanceCounter.h"
#include "moho/resource/blueprints/RBlueprint.h"
#include "moho/sim/SFootprint.h"

namespace scfa
{
  class RType;
}

namespace LuaPlus
{
  class LuaObject;
  class LuaState;
} // namespace LuaPlus

namespace moho
{
  class CD3DBatchTexture;
  struct RResId;
  class RRuleGameRules;
  struct RUnitBlueprint;

  /**
   * The base holds `mOwner`, `mBlueprintId`, `mDescription`
   * (the optional label used by unique-name formatting), `mSource` and
   * `mBlueprintOrdinal` (the category bit index).
   */
  struct REntityBlueprint : public RBlueprint
  {
    ECollisionShape mCollisionShape;
    float mSizeX;
    float mSizeY;
    float mSizeZ;
    float mAverageDensity;
    float mInertiaTensorX;
    SFootprint mFootprint;
    /**
     * The reflected "Categories" field, registered with an explicit `vector<string>` type.
     */
    fa::vector<fa::string> mCategories;
    fa::string mScriptModule;
    fa::string mScriptClass;
    float mInertiaTensorY;
    float mInertiaTensorZ;
    float mCollisionOffsetX;
    float mCollisionOffsetY;
    float mCollisionOffsetZ;
    std::int32_t mDesiredShooterCap;
    SFootprint mAltFootprint;
    std::uint8_t mLifeBarRender;
    float mLifeBarOffset;
    float mLifeBarSize;
    float mLifeBarHeight;
    float mSelectionSizeX;
    float mSelectionSizeY;
    float mSelectionSizeZ;
    float mSelectionCenterOffsetX;
    float mSelectionCenterOffsetY;
    float mSelectionCenterOffsetZ;
    float mSelectionYOffset;
    float mSelectionMeshScaleX;
    float mSelectionMeshScaleY;
    float mSelectionMeshScaleZ;
    float mSelectionMeshUseTopAmount;
    float mSelectionThickness;
    float mUseOOBTestZoom;
    fa::string mStrategicIconName;
    /**
     * Strategic-icon draw-order tier. `CWldSession::RenderStrategicIcons` reads
     * it with a single-byte compare against `'A'` (0x41)
     * unit's icon has its own high-priority texture (>= 'A') or falls back
     * to the shared ground/air icon runs. Byte-sized, not the 32-bit word
     * this lane used to be typed as.
     */
    std::uint8_t mStrategicIconSortPriority;
    /**
     * Four cached strategic-icon textures for this blueprint - rest, selected,
     * mouse-over and selected+mouse-over - read by the icon-texture picker
     * inlined into `CWldSession::RenderStrategicIcons`'s callee chain. Retyped
     * from `boost::weak_ptr` to `boost::shared_ptr`: the reader promotes each
     * one with an unconditional increment and no expiry check, which is an
     * ordinary `shared_ptr` copy, not a weak-to-shared promotion.
     */
    std::shared_ptr<CD3DBatchTexture> mStrategicIconRest;
    std::shared_ptr<CD3DBatchTexture> mStrategicIconSelected;
    std::shared_ptr<CD3DBatchTexture> mStrategicIconOver;
    std::shared_ptr<CD3DBatchTexture> mStrategicIconSelectedOver;

    static scfa::RType* sType;

    /**
     * Local source compatibility constructor for scratch/entity-copy lanes
     * that need default-initialized storage.
     */
    REntityBlueprint();

    /**
     * Runs base blueprint construction and seeds entity-blueprint physical,
     * footprint, life-bar, selection, and strategic-icon defaults.
     */
    REntityBlueprint(RRuleGameRules* owner, const RResId& resId);

    /**
     * Releases strategic-icon weak-pointer lanes, destroys derived entity
     * string/vector fields, then tears down base blueprint ownership lanes.
     */
    ~REntityBlueprint() override;

    /**
     * Initializes default footprint extents and inertia tensor values for entity blueprints before derived blueprint
     * init code runs. Overrides `RBlueprint::OnInitBlueprint` (slot 3).
     */
    void OnInitBlueprint() override;

    /**
     * Base entity-blueprint mobility query. Returns false for the base type.
     */
    [[nodiscard]] virtual bool IsMobile() const;

    /**
     * Base entity-blueprint unit cast hook. Returns nullptr for the base type.
     */
    [[nodiscard]] virtual const RUnitBlueprint* IsUnitBlueprint() const;
  };
} // namespace moho

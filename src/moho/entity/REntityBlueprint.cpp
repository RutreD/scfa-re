// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/entity/REntityBlueprint.h"

#include <cmath>

#include "scfa/core/utils/Logging.h"
#include "legacy/math/X87Math.h"
#include "lua/LuaObject.h"
#include "moho/misc/StartupHelpers.h"
#include "moho/render/textures/CD3DBatchTexture.h"
#include "moho/resource/RResId.h"
#include "moho/resource/blueprints/RBlueprint.h"
#include "moho/sim/CWldSessionLoaderImpl.h"

namespace moho
{
  /**
   * Added in our engine implementation (dedicated-server plan WPL.4), declared in
   * CD3DBatchTexture.h.
   */
  BatchTextureFromFileHook sBatchTextureFromFile = nullptr;

  scfa::RType* REntityBlueprint::sType = nullptr;

  REntityBlueprint::REntityBlueprint()
    : REntityBlueprint(nullptr, RResId{})
  {}

  /**
   * Runs base blueprint construction and seeds entity-blueprint physical,
   * footprint, life-bar, selection, and strategic-icon defaults.
   */
  REntityBlueprint::REntityBlueprint(
    RRuleGameRules* const owner,
    const RResId& resId
  )
    : RBlueprint(owner, resId)
    , mCategories()
    , mScriptModule()
    , mScriptClass()
    , mCollisionShape(ECollisionShape::COLSHAPE_Box)
    , mSizeX(1.0f)
    , mSizeY(1.0f)
    , mSizeZ(1.0f)
    , mAverageDensity(0.49000001f)
    , mInertiaTensorX(0.0f)
    , mInertiaTensorY(0.0f)
    , mInertiaTensorZ(0.0f)
    , mCollisionOffsetX(0.0f)
    , mCollisionOffsetY(0.0f)
    , mCollisionOffsetZ(0.0f)
    , mDesiredShooterCap(3)
    , mFootprint{0, 0, static_cast<EOccupancyCaps>(0), EFootprintFlags::FPFLAG_None, 0.0f, 0.0f, 0.0f}
    , mAltFootprint{0, 0, static_cast<EOccupancyCaps>(0), EFootprintFlags::FPFLAG_None, 0.0f, 0.0f, 0.0f}
    , mLifeBarRender(0)
    , mLifeBarOffset(0.0f)
    , mLifeBarSize(1.0f)
    , mLifeBarHeight(0.1f)
    , mSelectionSizeX(1.0f)
    , mSelectionSizeY(1.0f)
    , mSelectionSizeZ(1.0f)
    , mSelectionCenterOffsetX(0.0f)
    , mSelectionCenterOffsetY(0.0f)
    , mSelectionCenterOffsetZ(0.0f)
    , mSelectionYOffset(0.5f)
    , mSelectionMeshScaleX(1.0f)
    , mSelectionMeshScaleY(1.0f)
    , mSelectionMeshScaleZ(1.0f)
    , mSelectionMeshUseTopAmount(0.0f)
    , mSelectionThickness(0.0f)
    , mUseOOBTestZoom(0.0f)
    , mStrategicIconName()
    , mStrategicIconSortPriority(0)
    , mStrategicIconRest()
    , mStrategicIconSelected()
    , mStrategicIconOver()
    , mStrategicIconSelectedOver()
  {}

  /**
   * Releases strategic-icon weak-pointer lanes, destroys derived entity
   * string/vector fields, then tears down base blueprint ownership lanes.
   */
  REntityBlueprint::~REntityBlueprint()
  {
  }

  namespace
  {
    /**
     * The inlined float ceil; the low byte is stored.
     */
    [[nodiscard]] std::uint8_t RoundExtentUpToCellCount(
      const float extent
    ) noexcept
    {
      return static_cast<std::uint8_t>(fa::CeilToIntX87(extent));
    }

    /**
     * Where a non-absolute `StrategicIconName` is resolved from.
     */
    constexpr const char* kStrategicIconDirectory = "/textures/ui/common/game/strategicicons/";

    /**
     * Loads one strategic-icon texture and names the variant in the failure log. `label` is the quoted variant word the
     * caller passes -- `'rest'`, `'selected'`, `'over'`, `'selected over'`.
     */
    [[nodiscard]] std::shared_ptr<moho::CD3DBatchTexture> LoadStrategicIconTexture(
      const fa::string& iconPath,
      const fa::string& variantLabel
    )
    {
      // Added in our engine implementation (plan WPL.4): the texture is the
      // client's (CD3DBatchTexture.h sBatchTextureFromFile); without a client there
      // is none.
      if (moho::sBatchTextureFromFile == nullptr) {
        return {};
      }
      std::shared_ptr<moho::CD3DBatchTexture> icon = moho::sBatchTextureFromFile(iconPath.c_str(), 0u);
      if (!icon) {
        scfa::Logf("Could not load %s icon %s", variantLabel.c_str(), iconPath.c_str());
      }

      return icon;
    }
  } // namespace

  /**
   * Initializes default footprint extents and inertia tensor values for
   * entity blueprints before derived blueprint init code runs.
   */
  void REntityBlueprint::OnInitBlueprint()
  {
    if (mFootprint.mSizeX == 0) {
      mFootprint.mSizeX = RoundExtentUpToCellCount(mSizeX);
    }
    if (mFootprint.mSizeZ == 0) {
      mFootprint.mSizeZ = RoundExtentUpToCellCount(mSizeZ);
    }
    if (mAltFootprint.mSizeX == 0) {
      mAltFootprint.mSizeX = RoundExtentUpToCellCount(mSizeX);
    }
    if (mAltFootprint.mSizeZ == 0) {
      mAltFootprint.mSizeZ = RoundExtentUpToCellCount(mSizeZ);
    }

    if ((mInertiaTensorX * mInertiaTensorY * mInertiaTensorZ) == 0.0f) {
      const float sizeX2 = mSizeX * mSizeX;
      const float sizeY2 = mSizeY * mSizeY;
      const float sizeZ2 = mSizeZ * mSizeZ;
      constexpr float kOneTwelfth = 0.083333336f;

      mInertiaTensorX = (sizeY2 + sizeZ2) * kOneTwelfth;
      mInertiaTensorY = (sizeX2 + sizeZ2) * kOneTwelfth;
      mInertiaTensorZ = (sizeX2 + sizeY2) * kOneTwelfth;
    }

    if (mStrategicIconName.empty() || FILE_IsAbsolute(mStrategicIconName.c_str())) {
      return;
    }

    // Added in our engine implementation (wld_EarlyCommandLineSession): an early load's rules can get
    // here while the app is still creating its graphics device, which the icon textures below need.
    WLD_WaitForDeviceUse();

    const fa::string iconBasePath = fa::string(kStrategicIconDirectory) + mStrategicIconName;

    mStrategicIconRest = LoadStrategicIconTexture(iconBasePath + "_rest.dds", fa::string("'rest'"));
    mStrategicIconSelected = LoadStrategicIconTexture(iconBasePath + "_selected.dds", fa::string("'selected'"));
    mStrategicIconOver = LoadStrategicIconTexture(iconBasePath + "_over.dds", fa::string("'over'"));
    mStrategicIconSelectedOver =
      LoadStrategicIconTexture(iconBasePath + "_selectedover.dds", fa::string("'selected over'"));
  }

  /**
   * Base entity-blueprint mobility query. Returns false for the base type.
   */
  bool REntityBlueprint::IsMobile() const
  {
    return false;
  }

  /**
   * Base entity-blueprint unit cast hook. Returns nullptr for the base type;
   * `RUnitBlueprint` overrides it to return itself.
   */
  const RUnitBlueprint* REntityBlueprint::IsUnitBlueprint() const
  {
    return nullptr;
  }
} // namespace moho

// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: an army's statistics by blueprint (src/moho/sim/CArmyStats.h).

#include <array>
#include <cstddef>

#include <gtest/gtest.h>

#include "NoRules.h"
#include "moho/entity/EntityCategoryReflection.h"
#include "moho/resource/blueprints/RUnitBlueprint.h"
#include "moho/sim/CArmyStats.h"

namespace
{
  /**
   * The sum of three blueprints' damage, whose places in memory are in the order of `ordinals` or against it.
   */
  float SumOf(
    const std::array<int, 3>& ordinals
  )
  {
    // In the order of the numbers the one stays. In the other it is lost beside the first large number.
    constexpr std::array<float, 3> kDamage{1.0e8f, -1.0e8f, 1.0f};
    std::array<moho::RUnitBlueprint, 3> blueprints{
      moho::RUnitBlueprint{nullptr, moho::RResId{}},
      moho::RUnitBlueprint{nullptr, moho::RResId{}},
      moho::RUnitBlueprint{nullptr, moho::RResId{}},
    };
    moho::CArmyStatItem item("damage");
    scfa::tests::NoRules rules;
    moho::EntityCategorySet all;
    all.mUniverse.mRules = &rules;
    for (std::size_t at = 0; at < blueprints.size(); ++at) {
      blueprints[at].mBlueprintOrdinal = ordinals[at];
      item.mBlueprintStats[&blueprints[at]] = kDamage[static_cast<std::size_t>(ordinals[at])];
      (void)all.mBits.Add(static_cast<unsigned int>(ordinals[at]));
    }
    return item.SumCategory(&all);
  }

  TEST(
    ArmyStats,
    ASumDoesNotDependOnAddresses
  )
  {
    EXPECT_EQ(SumOf({0, 1, 2}), 1.0f);
    EXPECT_EQ(SumOf({2, 1, 0}), 1.0f);
    EXPECT_EQ(SumOf({1, 2, 0}), 1.0f);
  }
} // namespace

// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: the walk along a chain of assisting units ends, also when the chain is a circle
// (CFactoryBuildTask asks it each time a factory finishes a unit).

#include <array>
#include <memory>

#include <gtest/gtest.h>

#include "moho/unit/core/Unit.h"
#include "moho/unit/tasks/CFactoryBuildTask.h"
#include "LoneUnit.h"

namespace
{
  using scfa::tests::LoneUnit;

  /**
   * Four units; `assist(a, b)` makes unit a assist unit b. The links go before the units do.
   */
  struct Chain
  {
    std::array<std::unique_ptr<moho::Unit>, 4> units{LoneUnit(), LoneUnit(), LoneUnit(), LoneUnit()};

    Chain()
    {
      moho::EntId id = 0;
      for (const auto& unit : units) {
        unit->id_ = ++id; // a set of units finds them by id
      }
    }

    ~Chain()
    {
      for (const auto& unit : units) {
        unit->GuardedUnitRef.Set(nullptr);
      }
    }

    void Assist(
      const std::size_t from,
      const std::size_t to
    )
    {
      units[from]->GuardedUnitRef.Set(units[to].get());
    }

    [[nodiscard]] moho::Unit* Last(
      const std::size_t from
    ) const
    {
      return moho::LastGuardedUnit(units[from].get());
    }
  };

  TEST(
    UnitRuleFixes,
    AChainEndsAtTheUnitThatAssistsNobody
  )
  {
    Chain chain;
    EXPECT_EQ(chain.Last(0), chain.units[0].get());
    chain.Assist(0, 1);
    chain.Assist(1, 2);
    EXPECT_EQ(chain.Last(0), chain.units[2].get());
  }

  TEST(
    UnitRuleFixes,
    ACircleThroughTheUnitEndsAtTheOneThatAssistsIt
  )
  {
    Chain chain;
    chain.Assist(0, 1);
    chain.Assist(1, 2);
    chain.Assist(2, 0);
    EXPECT_EQ(chain.Last(0), chain.units[2].get());
  }

  /**
   * The walk used to stop only at the unit it began with, so it never ended here.
   */
  TEST(
    UnitRuleFixes,
    ACircleAheadOfTheUnitEndsToo
  )
  {
    Chain chain;
    chain.Assist(0, 1);
    chain.Assist(1, 2);
    chain.Assist(2, 3);
    chain.Assist(3, 1);
    EXPECT_EQ(chain.Last(0), chain.units[3].get());
  }

  /**
   * What keeps a factory from closing a circle (Unit::SetGuardedUnit).
   */
  TEST(
    UnitRuleFixes,
    AChainKnowsTheUnitsInIt
  )
  {
    Chain chain;
    chain.Assist(1, 2);
    chain.Assist(2, 3);
    const auto reaches = [&chain](const std::size_t from, const std::size_t to) {
      return moho::AssistChainReaches(chain.units[from].get(), chain.units[to].get());
    };
    EXPECT_TRUE(reaches(1, 3));
    EXPECT_TRUE(reaches(1, 1));
    EXPECT_FALSE(reaches(1, 0));
    EXPECT_FALSE(reaches(3, 1));
    chain.Assist(3, 1);
    EXPECT_FALSE(reaches(1, 0)); // ends in a circle too
  }
} // namespace

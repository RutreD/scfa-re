// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Who gets which order from a script order's click (RouteScriptOrder), as IssueScriptCommandForDrag sends them.

#include <string_view>
#include <vector>
#include <gtest/gtest.h>

#include "moho/sim/ScriptOrderRoute.h"

namespace
{
  enum class EUnit
  {
    Factory,
    Tank,
    Generator,
    WaitingEngineer, // holds an order for a place that isn't free yet (UserUnit::HoldsOrders)
  };

  enum class EOrder
  {
    RallyPoint,
    AttackMove,
    Script,
  };

  struct Sent
  {
    EOrder mOrder;
    std::vector<EUnit> mUnits;

    bool operator==(const Sent&) const = default;
  };

  std::vector<Sent> Click(
    const std::string_view taskName,
    const std::vector<EUnit>& selection
  )
  {
    std::vector<Sent> sent;
    const auto isRallyFactory = [](const EUnit unit) {
      return unit == EUnit::Factory;
    };
    const auto holdsOrders = [](const EUnit unit) {
      return unit == EUnit::WaitingEngineer;
    };
    const auto issueRallyPoint = [&](const std::vector<EUnit>& units) {
      sent.push_back({EOrder::RallyPoint, units});
    };
    const auto issueAttackMove = [&](const std::vector<EUnit>& units) {
      sent.push_back({EOrder::AttackMove, units});
    };
    const auto issueScript = [&](const std::vector<EUnit>& units) {
      sent.push_back({EOrder::Script, units});
    };
    moho::RouteScriptOrder(
      taskName, selection, isRallyFactory, holdsOrders, issueRallyPoint, issueAttackMove, issueScript
    );
    return sent;
  }

  TEST(
    ScriptOrderRoute,
    AnAttackMoveOfFactoriesAloneIsTheirRallyPointAndNoScriptOrder
  )
  {
    for (const std::vector<EUnit>& factories :
         {std::vector{EUnit::Factory}, std::vector{EUnit::Factory, EUnit::Factory}}) {
      EXPECT_EQ(Click("AttackMove", factories), (std::vector<Sent>{{EOrder::RallyPoint, factories}}));
    }
  }

  TEST(
    ScriptOrderRoute,
    AnyOtherSelectionGetsTheScriptOrderForAllItsUnits
  )
  {
    for (const std::vector<EUnit>& selection :
         {std::vector{EUnit::Factory, EUnit::Tank},
          std::vector{EUnit::Generator, EUnit::Factory},
          std::vector{EUnit::Tank, EUnit::Tank},
          std::vector<EUnit>{}}) {
      EXPECT_EQ(Click("AttackMove", selection), (std::vector<Sent>{{EOrder::Script, selection}}));
    }
  }

  /**
   * The sim's Lua makes the script order an attack-move, but not one that waits on this client.
   */
  TEST(
    ScriptOrderRoute,
    WhereAUnitHoldsAnOrderEveryoneGetsTheRealAttackMove
  )
  {
    for (const std::vector<EUnit>& selection :
         {std::vector{EUnit::WaitingEngineer},
          std::vector{EUnit::Tank, EUnit::WaitingEngineer},
          std::vector{EUnit::WaitingEngineer, EUnit::Factory}}) {
      EXPECT_EQ(Click("AttackMove", selection), (std::vector<Sent>{{EOrder::AttackMove, selection}}));
    }
  }

  TEST(
    ScriptOrderRoute,
    AnotherTaskStaysAScriptOrder
  )
  {
    for (const std::vector<EUnit>& selection :
         {std::vector{EUnit::Factory, EUnit::Factory}, std::vector{EUnit::WaitingEngineer}}) {
      for (const std::string_view taskName : {"Teleport", ""}) {
        EXPECT_EQ(Click(taskName, selection), (std::vector<Sent>{{EOrder::Script, selection}}));
      }
    }
  }
} // namespace

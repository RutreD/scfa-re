// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <memory>
#include <sstream>

#include "moho/sim/Sim.h"
#include "moho/unit/core/Unit.h"
#include "scfa/core/containers/ReadArchive.h"

// Real units without a game, for tests of what moves them.

namespace scfa::tests
{
  /**
   * A unit in no game, constructed as a load does it.
   */
  inline std::unique_ptr<moho::Unit> LoneUnit()
  {
    const auto noSim = std::make_shared<std::istringstream>("0"); // the null pointer's marker
    const std::unique_ptr<scfa::ReadArchive> archive(scfa::CreateTextReadArchive(noSim));
    scfa::SerConstructResult result;
    moho::Unit::MemberConstruct(*archive, 0, scfa::RRef{}, result);
    return std::unique_ptr<moho::Unit>(static_cast<moho::Unit*>(result.mInfo.object));
  }

  /**
   * A real Sim needs a map, rules and scripts to construct; these tests use zeroed storage with the fields set that
   * the steering, the motion and the grid read.
   */
  struct SimStorage
  {
    alignas(moho::Sim) std::byte bytes[sizeof(moho::Sim)]{};
  };
} // namespace scfa::tests

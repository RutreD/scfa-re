// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
//
// Tells people or programs what a run found.
// https://github.com/Draiget/scfa-re/blob/master/docs/development/architecture-guard/GROWTH.md#an-output
#pragma once

#include "application/outcome/Outcome.h"
#include "core/rule/contract/Rule.h"

#include <span>

namespace architecture_guard
{
  class Report
  {
  public:
    virtual ~Report() = default;
    /**
     * @param rules Those that were asked: their texts say what a finding means.
     */
    virtual void Tell(const Outcome& outcome, std::span<const Rule> rules) = 0;
    virtual void Explain(std::span<const Rule> rules) = 0;
  };
} // namespace architecture_guard

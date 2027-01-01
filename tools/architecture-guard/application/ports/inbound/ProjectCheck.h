// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
//
// What a way to start the program may ask of it.
// https://github.com/Draiget/scfa-re/blob/master/docs/development/architecture-guard/GROWTH.md#a-way-to-start
#pragma once

#include "application/outcome/Outcome.h"

#include <string>
#include <vector>

namespace architecture_guard
{
  class ProjectCheck
  {
  public:
    virtual ~ProjectCheck() = default;

    /**
     * Judges every module of the project, reports the outcome and returns it.
     * @param needed Modules that must be there. Who protects a module names it here, for else its declaration could be
     * deleted and with it the check.
     */
    virtual Outcome Check(const std::vector<std::string>& needed) = 0;

    /**
     * Reports every rule, with what it refuses and which words of a declaration it reads.
     */
    virtual void Explain() = 0;
  };
} // namespace architecture_guard

// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ai/IAiSiloBuild.h"

#include "moho/ai/CAiSiloBuildImpl.h"

using namespace moho;

scfa::RType* IAiSiloBuild::sType = nullptr;

/**
 * Initializes one silo-build interface base object; the second constructor
 * lane is an equivalent alias.
 */
IAiSiloBuild::IAiSiloBuild() = default;

/**
 * Allocates one `CAiSiloBuildImpl` bound to `unit` and returns it through the
 * `IAiSiloBuild` interface lane.
 */
IAiSiloBuild* moho::AI_CreateSiloBuilder(
  Unit* const unit
)
{
  auto* const impl = new CAiSiloBuildImpl(unit);
  return static_cast<IAiSiloBuild*>(impl);
}

IAiSiloBuild::~IAiSiloBuild() = default;

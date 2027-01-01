// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ai/IAiBuilder.h"

#include "moho/ai/CAiBuilderImpl.h"

using namespace moho;

scfa::RType* IAiBuilder::sType = nullptr;

/**
 * Initializes the IAiBuilder interface base lane for derived builders.
 */
IAiBuilder::IAiBuilder() = default;

IAiBuilder::~IAiBuilder() = default;

/**
 * Allocates one `CAiBuilderImpl` for `unit` and returns it as the
 * `IAiBuilder` interface pointer.
 */
IAiBuilder* moho::AI_CreateBuilder(
  Unit* const unit
)
{
  auto* const builder = new CAiBuilderImpl(unit);
  return builder;
}

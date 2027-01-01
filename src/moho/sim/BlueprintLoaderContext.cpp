// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/sim/BlueprintLoaderContext.h"

namespace
{
  /**
   * Constant-initialized, so this costs a TLS slot and nothing else - no
   * dynamic initializer runs when a thread first touches it.
   */
  thread_local moho::SBlueprintLoaderContext gBlueprintLoaderContext{};
} // namespace

moho::SBlueprintLoaderContext& moho::BlueprintLoaderContext() noexcept
{
  return gBlueprintLoaderContext;
}

moho::BlueprintLoaderContextScope::BlueprintLoaderContextScope(
  RRuleGameRulesImpl* const rules,
  CBackgroundTaskControl* const initHandler
) noexcept
{
  SBlueprintLoaderContext& context = BlueprintLoaderContext();
  context.mRules = rules;
  context.mInitHandler = initHandler;
}

moho::BlueprintLoaderContextScope::~BlueprintLoaderContextScope()
{
  SBlueprintLoaderContext& context = BlueprintLoaderContext();
  context.mRules = nullptr;
  context.mInitHandler = nullptr;
}

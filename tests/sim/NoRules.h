// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "moho/sim/RRuleGameRules.h"

namespace scfa::tests
{
  /**
   * Rules without a blueprint or a category; a test overrides what it needs.
   */
  class NoRules : public moho::RRuleGameRules
  {
  public:
    void ExportToLuaState(
      LuaPlus::LuaState*
    ) override
    {}
    void UpdateLuaState(
      LuaPlus::LuaState*
    ) override
    {}
    void CancelExport(
      LuaPlus::LuaState*
    ) override
    {}
    int AssignNextOrdinal() override
    {
      return 0;
    }
    moho::RBlueprint* GetBlueprintFromOrdinal(
      int
    ) const override
    {
      return nullptr;
    }
    const moho::SRuleFootprintsBlueprint* GetFootprints() const override
    {
      return nullptr;
    }
    const moho::SNamedFootprint* FindFootprint(
      const moho::SFootprint&,
      const char*
    ) const override
    {
      return nullptr;
    }
    const moho::RRuleGameRulesBlueprintMap& GetUnitBlueprints() override
    {
      return mEmpty;
    }
    const moho::RRuleGameRulesBlueprintMap& GetPropBlueprints() override
    {
      return mEmpty;
    }
    const moho::RRuleGameRulesBlueprintMap& GetProjectileBlueprints() override
    {
      return mEmpty;
    }
    const moho::RRuleGameRulesBlueprintMap& GetMeshBlueprints() override
    {
      return mEmpty;
    }
    moho::REntityBlueprint* GetEntityBlueprint(
      const moho::RResId&
    ) override
    {
      return nullptr;
    }
    moho::RUnitBlueprint* GetUnitBlueprint(
      const moho::RResId&
    ) override
    {
      return nullptr;
    }
    moho::RPropBlueprint* GetPropBlueprint(
      const moho::RResId&
    ) override
    {
      return nullptr;
    }
    moho::RMeshBlueprint* GetMeshBlueprint(
      const moho::RResId&
    ) override
    {
      return nullptr;
    }
    moho::RProjectileBlueprint* GetProjectileBlueprint(
      const moho::RResId&
    ) override
    {
      return nullptr;
    }
    moho::REmitterBlueprint* GetEmitterBlueprint(
      const moho::RResId&
    ) override
    {
      return nullptr;
    }
    moho::RBeamBlueprint* GetBeamBlueprint(
      const moho::RResId&
    ) override
    {
      return nullptr;
    }
    moho::RTrailBlueprint* GetTrailBlueprint(
      const moho::RResId&
    ) override
    {
      return nullptr;
    }
    moho::REffectBlueprint* GetEffectBlueprint(
      const moho::RResId&
    ) override
    {
      return nullptr;
    }
    unsigned int GetUnitCount() const override
    {
      return 0u;
    }
    const moho::EntityCategorySet* GetEntityCategory(
      const char*
    ) const override
    {
      return nullptr;
    }
    moho::EntityCategorySet ParseEntityCategory(
      const char*
    ) const override
    {
      return {};
    }
    void UpdateChecksum(
      void*,
      void*
    ) override
    {}

  private:
    moho::RRuleGameRulesBlueprintMap mEmpty;
  };
} // namespace scfa::tests

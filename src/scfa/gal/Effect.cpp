// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "Effect.hpp"
#include "EffectVariable.hpp"

#include "scfa/gal/Device.hpp"

namespace scfa::gal
{
  /**
   * Installs the abstract effect vtable.
   */
  Effect::Effect() = default;

  /**
   * Reinstalls the abstract effect vtable. Both backend destructors inline it.
   */
  Effect::~Effect() = default;

  Effect::TechniqueState Effect::CheckTechnique(
    const char*
  )
  {
    return TechniqueState::Missing;
  }

  /**
   * Installs the abstract effect-variable vtable.
   */
  EffectVariable::EffectVariable() = default;

  /**
   * Reinstalls the abstract effect-variable vtable. Both backend destructors inline it. Formerly an empty
   * `ApplyEffectVariableBaseVftableLane` in D3D9Interfaces.cpp.
   */
  EffectVariable::~EffectVariable() = default;

  /**
   * Has the active device build the effect: device slot 9, with this
   * call's own return slot forwarded as the callee's.
   */
  std::shared_ptr<Effect> Effect::Create(
    const EffectContext& context
  )
  {
    return Device::GetInstance()->CreateEffect(context);
  }
} // namespace scfa::gal

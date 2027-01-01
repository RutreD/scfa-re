// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "scfa/core/utils/NonCopyable.h"
#include <memory>
#include "legacy/containers/Vector.h"

namespace scfa::gal
{
  class EffectContext;
  class EffectTechnique;
  class EffectVariable;

  /**
   * One compiled effect: its techniques and variables are looked up by name.
   * Backends: EffectD3D9, EffectD3D10.
   */
  class Effect : private scfa::NonCopyable
  {
  public:
    /**
     * Installs the abstract effect vtable.
     */
    Effect();

    /**
     * Has the active device build the effect `context` describes.
     */
    static std::shared_ptr<Effect> Create(const EffectContext& context);

    /**
     * Reinstalls the abstract effect vtable; both backend destructors inline
     * it.
     */
    virtual ~Effect() = 0;

    /**
     * The context the effect was built from.
     */
    virtual EffectContext* GetContext() = 0;

    /**
     * Appends every technique the device can run to `outTechniques`.
     */
    virtual void GetTechniques(fa::vector<std::shared_ptr<EffectTechnique>>& outTechniques) = 0;

    /**
     * The variable (effect parameter) called `name`; throws when there is
     * none.
     */
    virtual std::shared_ptr<EffectVariable> GetVariable(const char* name) = 0;

    /**
     * The technique called `name`; throws when there is none.
     */
    virtual std::shared_ptr<EffectTechnique> GetTechnique(const char* name) = 0;

    /**
     * Re-acquires device resources after a device reset.
     */
    virtual void OnReset() = 0;

    /**
     * Releases device resources before a device reset.
     */
    virtual void OnLost() = 0;

    /**
     * Added in our engine implementation: how far the shaders of a technique are.
     */
    enum class TechniqueState
    {
      Missing,   ///< no such technique, or a shader of it doesn't compile
      Preparing, ///< being compiled
      Ready,
    };

    /**
     * Added in our engine implementation: the state of technique `name`, without waiting; what is not compiled yet
     * is asked for. A backend that can't tell says Missing.
     */
    [[nodiscard]] virtual TechniqueState CheckTechnique(const char* name);
  };
} // namespace scfa::gal

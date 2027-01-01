// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "scfa/gal/backends/d3d10/D3D10Private.h"

namespace scfa::gal
{
  namespace
  {

    /**
     * The container itself, not a view over it.
     */
    using EffectMacroVector = fa::vector<EffectMacro>;

    // Defined later in this TU; used by the vector<void*>::_Insert_n grow lane below.

  } // namespace

} // namespace scfa::gal

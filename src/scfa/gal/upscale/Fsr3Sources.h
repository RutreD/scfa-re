// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (ren_Upscaler): the shaders of AMD's FSR 3.1 upscaler, which are kept as they came
// (dependencies/fsr3) and put into the program as text.

#include <string>
#include <string_view>

namespace scfa::gal
{
  /**
   * The whole text of one of its passes, such as "accumulate", with what it includes; empty for a name it has not. The
   * entry is `CS`, of HLSL 2018 and shader model 6.0.
   */
  [[nodiscard]] std::string Fsr3PassSource(std::string_view pass);
} // namespace scfa::gal

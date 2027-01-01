// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Engine addition (#262): the table of the fast logarithm.
// A changed digit changes the bound the rounding decision relies on: run tools/x87-oracle/X87FastProof.cpp over
// every routine.
#pragma once

#include "legacy/math/x87/fast/Binary64.h"
#include "legacy/math/x87/fast/Constants.h"

#pragma clang fp contract(off)

namespace fa::x87::fast
{
  /**
   * @brief One of the 64 intervals of the logarithm's table.
   *
   * `inverse` is the double nearest 1/c, where c makes |m inverse - 1| equal at the interval's two ends, and `log` is
   * -ln(`inverse`) of that double itself. The interval around 1 holds exactly 1 and 0, which keeps the relative error
   * bounded as x approaches 1.
   */
  struct LogEntry
  {
    double inverse;
    double log;
  };

  /**
   * Where the first interval starts, the bits of 0.7061. The interval of 1 is then 0.9951 to 1.0059.
   */
  constexpr u64 kLogStart = 0x3FE6980000000000;

  alignas(kTableAlignment) inline constexpr LogEntry kLogTable[64] = {
    {0x1.68981938f75abp+0, -0x1.5ecc236eaa74cp-2}, {0x1.64ab47f91c8cfp+0, -0x1.53970e95a7226p-2},
    {0x1.60d41a8dc4308p+0, -0x1.488109f39599ap-2}, {0x1.5d11dfe7d8364p+0, -0x1.3d896b2b8053ap-2},
    {0x1.5963ee6f8df53p+0, -0x1.32af8d4b2f8f8p-2}, {0x1.55c9a3a0b4bd4p+0, -0x1.27f2d090fb9cep-2},
    {0x1.524263ad31659p+0, -0x1.1d529a34a4215p-2}, {0x1.4ecd992535bf5p+0, -0x1.12ce5432fcb92p-2},
    {0x1.4b6ab4a4cbfa8p+0, -0x1.08656d1c42abbp-2}, {0x1.48192c86565f5p+0, -0x1.fc2eafc9e5245p-3},
    {0x1.44d87c99ab54ep+0, -0x1.e7c71771ef59ap-3}, {0x1.41a825df7c964p+0, -0x1.d39307a222870p-3},
    {0x1.3e87ae48bec80p+0, -0x1.bf917e9499c6ap-3}, {0x1.3b76a079cc62dp+0, -0x1.abc181feed121p-3},
    {0x1.38748b91042c0p+0, -0x1.98221ec8c3b3bp-3}, {0x1.358102f0a8472p+0, -0x1.84b268c5e2f1ap-3},
    {0x1.329b9e0bc7561p+0, -0x1.71717a73869abp-3}, {0x1.2fc3f835fd279p+0, -0x1.5e5e74b8d462ap-3},
    {0x1.2cf9b075dc2c9p+0, -0x1.4b787eaa3e103p-3}, {0x1.2a3c6959d4518p+0, -0x1.38bec54fa93f0p-3},
    {0x1.278bc8cf6efddp+0, -0x1.26307b6d36290p-3}, {0x1.24e777fcbad9bp+0, -0x1.13ccd94e81463p-3},
    {0x1.224f231bc4a2ap+0, -0x1.01931c943de04p-3}, {0x1.1fc27957fcc65p+0, -0x1.df051008138d3p-4},
    {0x1.1d412cad6bbbap+0, -0x1.bb34c6b4b889cp-4}, {0x1.1acaf1c99924bp+0, -0x1.97b3f63ce8a34p-4},
    {0x1.185f7fee0bae6p+0, -0x1.748140f0572adp-4}, {0x1.15fe90d449662p+0, -0x1.519b520f2afb9p-4},
    {0x1.13a7e09341e21p+0, -0x1.2f00dd7ca6182p-4}, {0x1.115b2d860d19fp+0, -0x1.0cb09f750ad81p-4},
    {0x1.0f183833eb348p+0, -0x1.d552b88d2a75cp-5}, {0x1.0cdec33972da8p+0, -0x1.91d3c01ac2f1fp-5},
    {0x1.0aae9332dcd1fp+0, -0x1.4ee1fce4360bdp-5}, {0x1.08876ea75cc2dp+0, -0x1.0c7b24d6a2d02p-5},
    {0x1.06691df5780d8p+0, -0x1.9539f805488f4p-6}, {0x1.04536b404c91cp+0, -0x1.128aa851a3835p-6},
    {0x1.0246225dba28fp+0, -0x1.21c8312b44ecbp-7}, {1.0, 0.0},
    {0x1.f91fd9c4d975cp-1, 0x1.bb04c6ce98626p-7},  {0x1.f174a26d6f9fap-1, 0x1.d828c298e67a6p-6},
    {0x1.ea04242cd9088p-1, 0x1.678413123fd12p-5},  {0x1.e2cbc66b29923p-1, 0x1.e11ea2a26c01ap-5},
    {0x1.dbc9172bfde98p-1, 0x1.2c78e5200f91fp-4},  {0x1.d4f9c84b0707cp-1, 0x1.67855611b1771p-4},
    {0x1.ce5bacf47f382p-1, 0x1.a1baed8f672b9p-4},  {0x1.c7ecb753b2477p-1, 0x1.db1fb15500c1dp-4},
    {0x1.c1aaf67266a44p-1, 0x1.09dcb39774b3ep-3},  {0x1.bb9494448550bp-1, 0x1.25c6cc3b7498dp-3},
    {0x1.b5a7d3dbdd51fp-1, 0x1.4150caaa6c342p-3},  {0x1.afe30fc04f05bp-1, 0x1.5c7d3be4068cap-3},
    {0x1.aa44b8690e6b6p-1, 0x1.774e933eedae4p-3},  {0x1.a4cb52d402b04p-1, 0x1.91c72bbc8df90p-3},
    {0x1.9f75773896938p-1, 0x1.abe9494729421p-3},  {0x1.9a41cfd391cc9p-1, 0x1.c5b719dbddbfdp-3},
    {0x1.952f17c9d08e3p-1, 0x1.df32b6a2201c2p-3},  {0x1.903c1a1fe47bep-1, 0x1.f85e24f207124p-3},
    {0x1.8b67b0c4dac29p-1, 0x1.089daba554926p-2},  {0x1.86b0c3ae8e2bap-1, 0x1.14e6171cd9094p-2},
    {0x1.8216480612955p-1, 0x1.21093c9a9ea79p-2},  {0x1.7d973f62e9c5ap-1, 0x1.2d07fbb476542p-2},
    {0x1.7932b713d0802p-1, 0x1.38e32c3b8f1b7p-2},  {0x1.74e7c7740e8f7p-1, 0x1.449b9e978946dp-2},
    {0x1.70b5934c4d6c9p-1, 0x1.50321c1c61bc7p-2},  {0x1.6c9b473e0fa45p-1, 0x1.5ba7675b8e506p-2},
  };
} // namespace fa::x87::fast

// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: the text of a simulation setting's value, which each player's game reads.

#include <string>

#include <gtest/gtest.h>

#include "moho/sim/CSimConVarInstanceBase.h"

namespace
{
  template <class T>
  std::string Read(
    const char* const text
  )
  {
    T value{};
    return moho::detail::ParseSimConValue<T>(text, value) ? std::to_string(value) : "refused";
  }

  TEST(
    SimConVarText,
    ANumberThatDoesNotFitIsRefused
  )
  {
    EXPECT_EQ(Read<int>("2147483647"), "2147483647");
    EXPECT_EQ(Read<int>("-2147483648"), "-2147483648");
    for (const char* const text : {"2147483648", "5000000000", "-2147483649", "99999999999999999999", "", "1x"}) {
      EXPECT_EQ(Read<int>(text), "refused") << text;
    }
    EXPECT_EQ(Read<float>("1.5"), "1.500000");
    EXPECT_EQ(Read<float>("0"), "0.000000");
    EXPECT_EQ(Read<float>("inf"), "inf");
    for (const char* const text : {"1e999", "-1e999", "1e39", "1e-999", "1e-60", "", "1.5x"}) {
      EXPECT_EQ(Read<float>(text), "refused") << text;
    }
  }
} // namespace

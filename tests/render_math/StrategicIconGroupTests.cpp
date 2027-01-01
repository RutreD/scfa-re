// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include <gtest/gtest.h>

#include "moho/render/camera/StrategicIconGroup.h"

TEST(
  StrategicIconGroup,
  IdentifiedIconBelowTheLimitIsDrawnOnTop
)
{
  EXPECT_TRUE(moho::IsHighPriorityStrategicIcon(0u, true));
  EXPECT_TRUE(moho::IsHighPriorityStrategicIcon(64u, true));
  EXPECT_FALSE(moho::IsHighPriorityStrategicIcon(65u, true));
  EXPECT_FALSE(moho::IsHighPriorityStrategicIcon(255u, true));
}

TEST(
  StrategicIconGroup,
  UnidentifiedContactIsNeverDrawnOnTop
)
{
  EXPECT_FALSE(moho::IsHighPriorityStrategicIcon(0u, false));
  EXPECT_FALSE(moho::IsHighPriorityStrategicIcon(64u, false));
  EXPECT_FALSE(moho::IsHighPriorityStrategicIcon(65u, false));
}

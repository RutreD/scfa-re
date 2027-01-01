// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "temporary-folder/TemporaryFolder.h"

#include <gtest/gtest.h>

#include <stdexcept>
#include <string>

using namespace architecture_guard;

TEST(
  ArchitectureGuardTemporaryFolder,
  WritesNoMoreThanItsTestsNeed
)
{
  const TemporaryFolder folder;
  EXPECT_THROW(folder.Write("large", std::string(kMostBytesOfAllTests + 1, 'x')), std::length_error);
  EXPECT_FALSE(std::filesystem::exists(folder.Path() / "large"));
}

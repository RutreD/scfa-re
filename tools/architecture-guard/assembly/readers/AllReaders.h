// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
//
// The languages that the program reads.
#pragma once

#include "application/ports/outbound/LanguageReader.h"

#include <vector>

namespace architecture_guard
{
  /**
   * They live as long as the program.
   */
  std::vector<const LanguageReader*> AllReaders();
} // namespace architecture_guard

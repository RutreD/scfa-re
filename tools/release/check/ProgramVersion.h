// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "Bytes.h"

/**
 * The version that a program of a release reports (scfa::diag::BuildVersion, cmake/ScfaBuildInfo.cmake) is the
 * release's tag itself.
 *
 * With "-dirty" or a commit in it, a program counts as a development build and never updates itself
 * (src/moho/app/LauncherUpdates.cpp): 2026.11.016 went out so, https://github.com/Draiget/scfa-re/issues/525.
 */
namespace scfa::release::version
{
  /**
   * Whether <tag> is one of a release or of a nightly, such as 2026.11.017-nightly.
   */
  [[nodiscard]] bool IsTag(std::string_view tag);

  /**
   * What is wrong with the version that the program <bytes> reports.
   */
  [[nodiscard]] Words Problems(std::string_view bytes, const std::string& tag);

  /**
   * What is wrong with the version resource of a program for Windows: its text, and the numbers 2026.11.17.0.
   */
  [[nodiscard]] Words ResourceProblems(std::string_view bytes, const std::string& tag);
} // namespace scfa::release::version

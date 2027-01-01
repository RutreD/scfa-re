// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "scfa/core/diagnostics/BuildInfo.h"

// Written by the scfa_build_info build step. This file is compiled twice, with the commit for the programs that people
// get and without one for all others (cmake/ScfaBuildInfo.cmake): only the first of them changes with a new commit.
#include "faf/BuildInfoGenerated.h"

namespace scfa::diag
{
  namespace
  {
#if SCFA_BUILD_DIRTY
    constexpr char kCommitShort[] = SCFA_BUILD_COMMIT_SHORT "-dirty";
#else
    constexpr char kCommitShort[] = SCFA_BUILD_COMMIT_SHORT;
#endif
    constexpr char kIdentity[] = SCFA_BUILD_COMMIT_SHORT
#if SCFA_BUILD_DIRTY
      "-dirty"
#endif
      " " SCFA_BUILD_ARCH " " SCFA_BUILD_CONFIG " (" SCFA_BUILD_BRANCH ", " SCFA_BUILD_DESCRIBE ")";
    constexpr char kLabel[] = "scfa-re, Draiget & contributors, build " SCFA_BUILD_SHOWN " " SCFA_BUILD_ARCH;
  } // namespace

  const char* BuildLabel() noexcept
  {
    return kLabel;
  }

  const char* BuildVersion() noexcept
  {
    return SCFA_BUILD_SHOWN;
  }

  const char* BuildCommit() noexcept
  {
    return SCFA_BUILD_COMMIT;
  }

  const char* BuildCommitShort() noexcept
  {
    return kCommitShort;
  }

  const char* BuildDescribe() noexcept
  {
    return SCFA_BUILD_DESCRIBE;
  }

  const char* BuildArch() noexcept
  {
    return SCFA_BUILD_ARCH;
  }

  bool BuildDirty() noexcept
  {
    return SCFA_BUILD_DIRTY != 0;
  }

  bool BuildIsRelease() noexcept
  {
    constexpr int kNumbers[] = {SCFA_BUILD_VERSION_NUMBERS};
    return kNumbers[0] != 0;
  }

  const char* BuildTestedGameVersions() noexcept
  {
    return SCFA_TESTED_GAME_VERSIONS;
  }

  const char* BuildIdentity() noexcept
  {
    return kIdentity;
  }
} // namespace scfa::diag

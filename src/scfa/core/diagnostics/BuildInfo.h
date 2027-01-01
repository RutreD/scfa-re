// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

namespace scfa::diag
{
  /**
   * Added in our engine implementation (issue #215): the git commit this executable
   * was built from, read by the scfa_build_info build step
   * (cmake/ScfaBuildInfo.cmake). Each value is "unknown" when the build had no git
   * checkout.
   */

  /**
   * Full commit hash.
   */
  [[nodiscard]] const char* BuildCommit() noexcept;

  /**
   * First 7 characters of the commit hash, with "-dirty" when tracked files had
   * local edits, e.g. "a48d131-dirty".
   */
  [[nodiscard]] const char* BuildCommitShort() noexcept;

  /**
   * `git describe --tags --dirty` output, e.g. "v1.1.1-186-ga48d131-dirty".
   */
  [[nodiscard]] const char* BuildDescribe() noexcept;

  /**
   * Target architecture: "x64", "x86" or "x64-linux".
   */
  [[nodiscard]] const char* BuildArch() noexcept;

  /**
   * Whether tracked files had local edits.
   */
  [[nodiscard]] bool BuildDirty() noexcept;

  /**
   * Whether this is a clean build of a release or nightly tag (its version resource has the tag's numbers), not a
   * development build.
   */
  [[nodiscard]] bool BuildIsRelease() noexcept;

  /**
   * The line shown to players: "scfa-re, Draiget & contributors, build 2026.11.001 x64" on a release or nightly.
   */
  [[nodiscard]] const char* BuildLabel() noexcept;

  /**
   * The build's name as the label shows it: the release or nightly tag ("2026.11.001", "2026.11.002-nightly") for a
   * clean build of a tagged commit.
   */
  [[nodiscard]] const char* BuildVersion() noexcept;

  /**
   * The FAF game versions this build's replay parity checks play, comma-separated and ascending ("3835,3840"): one per
   * corpus in tools/parity-data/corpus (cmake/ScfaBuildInfo.cmake). Empty for a build from a checkout without tools/.
   */
  [[nodiscard]] const char* BuildTestedGameVersions() noexcept;

  /**
   * One line for logs and reports: "a48d131-dirty x64 Release (master, v1.1.1-186-ga48d131-dirty)".
   */
  [[nodiscard]] const char* BuildIdentity() noexcept;
} // namespace scfa::diag

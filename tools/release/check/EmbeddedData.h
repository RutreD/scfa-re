// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "Bytes.h"

#include <map>
#include <optional>

/**
 * The programs for Windows carry the engine's own data: its Lua hooks and modules, its effect files and the textures of
 * its interface. FAF takes the exe alone, https://github.com/Draiget/scfa-re/issues/700.
 *
 * It is scfa.nx2 in a compressed tar, the resource SCFA_DATA of the program (cmake/ScfaDataArchive.cmake).
 */
namespace scfa::release::data
{
  inline constexpr std::string_view kResource = "SCFA_DATA";

  /**
   * The bytes of the resource <name> of the kind RCDATA, nothing without one. @throws Failure when <program> is none.
   */
  [[nodiscard]] std::optional<std::string_view> Resource(std::string_view program, std::string_view name);

  /**
   * Files by their path from the folder that holds them, with "/".
   */
  using Files = std::map<std::string, std::string>;

  /**
   * What <carried>, the files of a program's scfa.nx2, lacks or has differently than <own>, those of the commit.
   */
  [[nodiscard]] Words Problems(const Files& carried, const Files& own);
} // namespace scfa::release::data

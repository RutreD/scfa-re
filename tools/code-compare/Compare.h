// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Whether two builds have the same machine code, function by function, for scfa_code_compare (Main.cpp).
#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace scfa::codecompare
{
  /**
   * Of each function of an object file, a number that stands for its code.
   */
  using Functions = std::map<std::string, std::uint64_t>;

  /**
   * The functions in what `llvm-objdump --disassemble --reloc --no-show-raw-insn --no-leading-addr` wrote. Addresses
   * don't count, nor what the name of an unnamed namespace says about its file: both change when code moves.
   */
  [[nodiscard]] Functions ReadListing(std::string_view listing);

  /**
   * The functions of a build by name, and of each the object files that hold it with the code it has there: an inline
   * function is in many.
   */
  using Build = std::map<std::string, Functions>;

  void Add(Build& build, const std::string& object, const Functions& functions);

  struct Verdict
  {
    std::size_t same = 0;    // the same code in the same files
    std::size_t moved = 0;   // the same code in other files
    std::size_t renamed = 0; // gone by its name, but its code is in the other build
    std::vector<std::string> changed;
    std::vector<std::string> gone;
    std::vector<std::string> added;

    [[nodiscard]] bool Same() const noexcept
    {
      return changed.empty() && gone.empty() && added.empty();
    }
  };

  [[nodiscard]] Verdict Compare(const Build& before, const Build& after);
} // namespace scfa::codecompare

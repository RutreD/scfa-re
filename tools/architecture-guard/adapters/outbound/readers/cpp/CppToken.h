// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
//
// A piece of C++ as the reader hands it from one step to the next.
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <span>
#include <string_view>

namespace architecture_guard
{
  enum class TokenKind : std::uint8_t
  {
    Name,
    Number,
    Text,   ///< With its quotes.
    Sign,   ///< One sign, or `::`.
    Branch, ///< Where the preprocessor chooses: `if`, `else` or `endif`.
  };

  struct Token
  {
    std::string_view text;
    int line = 0;
    TokenKind kind = TokenKind::Sign;
    bool first = false; ///< On its line.

    bool Is(
      const std::string_view what
    ) const
    {
      return text == what && kind != TokenKind::Text;
    }
  };

  /**
   * What a macro is called by.
   */
  struct MacroHead
  {
    std::string_view name;
    std::span<const Token> parameters; ///< With the signs between them.
  };

  // Each names something that the linker looks for, or puts code there that the compiler does not see.
  inline constexpr std::array<std::string_view, 3> kAssembler{"asm", "__asm", "__asm__"};
  inline constexpr std::array<std::string_view, 2> kImported{"dllimport", "__dllimport__"};
  inline constexpr std::array<std::string_view, 4> kByAttribute{"weakref", "__weakref__", "ifunc", "__ifunc__"};
  inline constexpr std::array<std::string_view, 2> kPragmaInCode{"_Pragma", "__pragma"};
  inline constexpr std::string_view kExtern = "extern";

  /**
   * All of them.
   */
  inline constexpr auto kByHand = [] {
    std::array<std::string_view, kAssembler.size() + kImported.size() + kByAttribute.size() + kPragmaInCode.size() + 1>
      all{kExtern};
    auto end = std::ranges::copy(kAssembler, all.begin() + 1).out;
    end = std::ranges::copy(kImported, end).out;
    end = std::ranges::copy(kByAttribute, end).out;
    std::ranges::copy(kPragmaInCode, end);
    return all;
  }();
} // namespace architecture_guard

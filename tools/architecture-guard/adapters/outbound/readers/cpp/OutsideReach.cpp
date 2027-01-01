// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "adapters/outbound/readers/cpp/OutsideReach.h"

#include "adapters/outbound/readers/cpp/Declarations.h"
#include "core/facts/kinds/definitions/DefinitionFact.h"
#include "core/facts/kinds/types/TypeFact.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <string>
#include <utility>

namespace architecture_guard
{
  namespace
  {
    // What these say stays in the file: how it is laid out, computed and warned about, and which of its calls the
    // compiler may replace by an instruction. Any other pragma is refused until somebody has looked at what it does.
    constexpr std::array<std::pair<std::string_view, std::string_view>, 9> kInside{{
      {"once", ""},
      {"pack", ""},
      {"warning", ""},
      {"fp_contract", ""},
      {"function", ""},
      {"clang", "diagnostic"},
      {"GCC", "diagnostic"},
      {"clang", "fp"},
      {"STDC", "FP_CONTRACT"},
    }};
    // These hand their words to the linker, or put what follows where the start of the program looks for it.
    constexpr std::array<std::string_view, 6>
      kToTheLinker{"comment", "section", "const_seg", "data_seg", "bss_seg", "code_seg"};

    std::string_view FirstWord(
      std::string_view& text
    )
    {
      text.remove_prefix(std::min(text.find_first_not_of(" \t\v\f\r\n"), text.size()));
      const auto end = std::min(text.find_first_of(" \t\v\f\r\n("), text.size());
      const auto word = text.substr(0, end);
      text.remove_prefix(end);
      return word;
    }

    /**
     * The place of the bracket that closes the one at `open`, or the end.
     */
    std::size_t Closing(
      const std::span<const Token> code,
      const std::size_t open
    )
    {
      std::size_t depth = 0;
      for (auto at = open; at < code.size(); ++at) {
        if (code[at].Is("(")) {
          ++depth;
        } else if (code[at].Is(")") && --depth == 0) {
          return at;
        }
      }
      return code.size();
    }

    std::string_view WithoutQuotes(
      const std::string_view text
    )
    {
      return text.size() < 2 ? std::string_view{} : text.substr(1, text.size() - 2);
    }

    /**
     * Whether the assembler at `at` has no instruction: it only tells the compiler not to move or guess a value.
     */
    bool IsEmptyAssembler(
      const std::span<const Token> code,
      std::size_t at
    )
    {
      constexpr std::array<std::string_view, 3> kHow{"volatile", "__volatile__", "__volatile"};
      ++at;
      while (at < code.size() && std::ranges::contains(kHow, code[at].text)) {
        ++at;
      }
      if (at >= code.size() || !code[at].Is("(")) {
        return false;
      }
      std::size_t texts = 0;
      for (++at; at < code.size() && code[at].kind == TokenKind::Text && WithoutQuotes(code[at].text).empty(); ++at) {
        ++texts;
      }
      return texts != 0 && at < code.size() && (code[at].Is(":") || code[at].Is("::") || code[at].Is(")"));
    }
  } // namespace

  OutsideReach::OutsideReach(
    const FileId file,
    NamePool& names,
    FactShelf& facts
  )
    : file_(file)
    , names_(names)
    , facts_(facts)
  {}

  void OutsideReach::Code(
    const std::span<const Token> code
  )
  {
    WordsByHand(code);
    ReadDeclarations(code, nullptr, *this);
  }

  void OutsideReach::Macro(
    const MacroHead& head,
    const std::span<const Token> body
  )
  {
    WordsByHand(body);
    ReadDeclarations(body, &head, *this);
  }

  void OutsideReach::Pragma(
    const std::string_view text,
    const int line
  )
  {
    auto rest = text;
    const auto word = FirstWord(rest);
    if (std::ranges::contains(kToTheLinker, word)) {
      std::string what(word);
      bool inText = false;
      bool named = true;
      for (const char sign : rest) {
        const bool isSpace = std::string_view(" \t\v\f\r\n").contains(sign);
        inText = inText != (sign == '"');
        named = named && !(isSpace && inText); // a declaration ends its words at a space
        if (!isSpace) {
          what += sign;
        }
      }
      if (!(word.ends_with("_seg") && what.ends_with("()"))) { // back to where it was
        Reaches(what, line, named);
      }
      return;
    }
    const auto isInside = [&](const auto& known) {
      auto behind = rest;
      return known.first == word && (known.second.empty() || known.second == FirstWord(behind));
    };
    if (std::ranges::any_of(kInside, isInside)) {
      return;
    }
    if (auto behind = rest; word == "clang" && FirstWord(behind) == "attribute") {
      const bool isByHand = std::ranges::any_of(kByHand, [&](const std::string_view each) {
        return behind.contains(each);
      });
      if (!isByHand) { // else it gives this attribute to what follows
        return;
      }
    }
    Reaches("pragma", line, false);
  }

  void OutsideReach::Reaches(
    const std::string_view what,
    const int line,
    const bool named
  )
  {
    const auto name = names_.Keep(what);
    Reaches({name, name, line, named});
  }

  void OutsideReach::Declares(
    const std::string_view what,
    const std::string_view whole,
    const int line,
    const bool function
  )
  {
    Reaches({names_.Keep(what), names_.Keep(whole), line, true, function});
  }

  void OutsideReach::Reaches(
    const HandLinkFact& link
  )
  {
    auto& table = facts_.Table<HandLinkFact>();
    // Both ways that the preprocessor may go can end in the same place.
    const bool isKnown = std::ranges::any_of(table.Of(file_), [&](const HandLinkFact& known) {
      return known.what == link.what && known.whole == link.whole && known.line == link.line;
    });
    if (!isKnown) {
      table.Add(file_, link);
    }
  }

  void OutsideReach::Defines(
    const std::string_view name,
    const int line,
    const bool byBrackets
  )
  {
    facts_.Table<DefinitionFact>().Add(file_, {names_.Keep(name), line, byBrackets});
  }

  void OutsideReach::Type(
    const std::string_view name,
    const int line,
    const bool defined
  )
  {
    const TypeFact type{names_.Keep(name), line, defined};
    auto& table = facts_.Table<TypeFact>();
    const bool isKnown = std::ranges::any_of(table.Of(file_), [&](const TypeFact& known) {
      return known.name == type.name && known.defined == type.defined;
    });
    if (!isKnown) {
      table.Add(file_, type);
    }
  }

  void OutsideReach::WordsByHand(
    const std::span<const Token> code
  )
  {
    for (std::size_t at = 0; at < code.size(); ++at) {
      const auto& token = code[at];
      if (token.kind != TokenKind::Name) {
        continue;
      }
      const bool isCall = at + 1 < code.size() && code[at + 1].Is("(");
      const auto end = isCall ? Closing(code, at + 1) : at;
      const bool isOfAText = isCall && end == at + 3 && code[at + 2].kind == TokenKind::Text;
      if (std::ranges::contains(kAssembler, token.text)) {
        if (!IsEmptyAssembler(code, at)) {
          Reaches("asm", token.line, true);
        }
      } else if (std::ranges::contains(kByAttribute, token.text)) {
        const auto what = isOfAText ? WithoutQuotes(code[at + 2].text) : token.text;
        Reaches(what, token.line, isOfAText);
      } else if (std::ranges::contains(kPragmaInCode, token.text)) {
        if (isOfAText) {
          std::string text;
          const auto quoted = WithoutQuotes(code[at + 2].text);
          for (std::size_t sign = 0; sign < quoted.size(); ++sign) {
            sign += quoted[sign] == '\\' && sign + 1 < quoted.size() ? 1 : 0;
            text += quoted[sign];
          }
          Pragma(text, token.line);
        } else if (isCall && end > at + 2 && end < code.size()) {
          const auto* const from = code[at + 2].text.data();
          const auto& last = code[end - 1].text;
          Pragma({from, static_cast<std::size_t>(last.data() + last.size() - from)}, token.line);
        } else {
          Reaches(token.text, token.line, false);
        }
      }
    }
  }
} // namespace architecture_guard

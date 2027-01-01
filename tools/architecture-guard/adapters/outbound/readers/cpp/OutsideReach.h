// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
//
// Finds what a file reaches outside without a header: declarations without their body, assembler, and pragmas that
// speak to the linker. What is defined where it stands reaches nothing.
#pragma once

#include "adapters/outbound/readers/cpp/CppToken.h"
#include "core/facts/kinds/hand-links/HandLinkFact.h"
#include "core/facts/table/FactTable.h"
#include "core/model/names/NamePool.h"

#include <span>
#include <string_view>

namespace architecture_guard
{
  /**
   * Takes down facts of one file.
   */
  class OutsideReach
  {
  public:
    OutsideReach(FileId file, NamePool& names, FactShelf& facts);

    void Code(std::span<const Token> code);
    void Macro(const MacroHead& head, std::span<const Token> body);
    /**
     * @param text What stands behind the word `pragma`.
     */
    void Pragma(std::string_view text, int line);

    void Reaches(std::string_view what, int line, bool named);
    void Reaches(const HandLinkFact& link);
    /**
     * @param whole See HandLinkFact.
     */
    void Declares(std::string_view what, std::string_view whole, int line, bool function);
    /**
     * @param byBrackets See DefinitionFact.
     */
    void Defines(std::string_view name, int line, bool byBrackets);
    /**
     * @param defined Else only named.
     */
    void Type(std::string_view name, int line, bool defined);

  private:
    void WordsByHand(std::span<const Token> code);

    FileId file_;
    NamePool& names_;
    FactShelf& facts_;
  };
} // namespace architecture_guard

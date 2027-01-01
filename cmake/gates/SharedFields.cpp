// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "SharedFields.h"

#include <format>
#include <regex>

namespace scfa::gates::shared_fields
{
  namespace
  {
    const std::string kField = R"(\b(mUnitStates|mUsingAltFootprint|mUsingAltFootprintSecondary)\b)";

    std::optional<std::string> Refuses(
      std::string_view line
    )
    {
      const std::string_view code = line.substr(0, line.find("//"));
      if (!(code.contains("mUnitStates") || code.contains("mUsingAltFootprint")) || code.contains("SIM_SharedWrite")) {
        return std::nullopt;
      }
      static const std::regex declaration(
        R"(^\s*(static\s+|inline\s+|constexpr\s+)*[\w:<>]+\s+)" + kField + R"(\s*(=|\{|;))"
      );
      // ==, !=, <= and >= can't match: the operator starts right after the field.
      static const std::regex writes[] = {
        std::regex(kField + R"(\s*(\|=|&=|\^=|\+=|-=|<<=|>>=|=(?!=)))"),
        std::regex(R"((?:\+\+|--)\s*[\w>().\-\[\]]*?)" + kField),
        std::regex(kField + R"(\s*(?:\+\+|--))"),
      };
      const std::string text(code);
      if (std::regex_search(text, declaration, std::regex_constants::match_continuous)) {
        return std::nullopt;
      }
      for (const std::regex& write : writes) {
        std::smatch found;
        if (std::regex_search(text, found, write)) {
          return std::format(
            "writes {} directly; sim workers read it while path searches run ahead: use SIM_SharedWrite(field, value) "
            "(src/moho/sim/SimSharedField.h)",
            found[1].str()
          );
        }
      }
      return std::nullopt;
    }
  } // namespace

  const source::LineRule& Rule()
  {
    static const source::LineRule rule{
      .folders = {"src/moho"},
      .covers =
        [](std::string_view path) {
      return path.starts_with("src/moho/") && path != "src/moho/sim/SimSharedField.h" &&
        source::EndsWithOneOf(path, {".cpp", ".h", ".inl"});
    },
      .refuses = Refuses,
      .planted = "unit->mUnitVarDat.mUnitStates |= bit;",
    };
    return rule;
  }
} // namespace scfa::gates::shared_fields

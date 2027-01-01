// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "Compare.h"

#include <algorithm>
#include <cctype>
#include <set>

namespace scfa::codecompare
{
  namespace
  {
    using Codes = std::set<std::uint64_t>;

    [[nodiscard]] bool IsBlank(
      const char letter
    )
    {
      return letter == ' ' || letter == '\t' || letter == '\r';
    }

    [[nodiscard]] std::size_t HexDigits(
      const std::string_view text
    )
    {
      const std::size_t end = text.find_first_not_of("0123456789abcdefABCDEF");
      return end == std::string_view::npos ? text.size() : end;
    }

    /**
     * `text` with one space for each gap, without the file's number in the name of an unnamed namespace ("?A0x1234@"),
     * and without the address before the name of its place ("0x4f <function+0x1f>").
     */
    [[nodiscard]] std::string WithoutPlaces(
      const std::string_view text
    )
    {
      std::string plain;
      for (std::size_t at = 0; at < text.size();) {
        const std::string_view rest = text.substr(at);
        if (rest.starts_with("?A0x")) {
          plain += "?A";
          at += 4 + HexDigits(rest.substr(4));
          continue;
        }
        if (rest.starts_with("0x") && (at == 0 || !std::isalnum(static_cast<unsigned char>(text[at - 1])))) {
          const std::size_t length = 2 + HexDigits(rest.substr(2));
          if (rest.substr(length).starts_with(" <")) {
            at += length + 1;
            continue;
          }
        }
        if (IsBlank(rest[0])) {
          if (!plain.empty() && plain.back() != ' ') {
            plain += ' ';
          }
        } else {
          plain += rest[0];
        }
        ++at;
      }
      while (plain.ends_with(' ')) {
        plain.pop_back();
      }
      return plain;
    }

    /**
     * The function that a line begins ("name:", "<name>:" or "0000 <name>:"), or nothing.
     */
    [[nodiscard]] std::string_view NameOf(
      std::string_view line
    )
    {
      if (line.empty() || IsBlank(line.front()) || !line.ends_with(':')) {
        return {};
      }
      line.remove_suffix(1);
      if (const std::size_t from = line.find('<'); from != std::string_view::npos) {
        return line.ends_with('>') ? line.substr(from + 1, line.size() - from - 2) : std::string_view();
      }
      return line.find(' ') == std::string_view::npos ? line : std::string_view();
    }

    [[nodiscard]] Codes CodesOf(
      const Functions& objects
    )
    {
      Codes codes;
      for (const auto& [object, code] : objects) {
        codes.insert(code);
      }
      return codes;
    }

    [[nodiscard]] Codes AllCodes(
      const Build& build
    )
    {
      Codes codes;
      for (const auto& [name, objects] : build) {
        codes.merge(CodesOf(objects));
      }
      return codes;
    }

    /**
     * The functions that `build` has and `other` lacks: to `alone` those whose code `other` has under no name.
     */
    std::size_t Lacking(
      const Build& build,
      const Build& other,
      std::vector<std::string>& alone
    )
    {
      const Codes known = AllCodes(other);
      std::size_t renamed = 0;
      for (const auto& [name, objects] : build) {
        if (other.contains(name)) {
          continue;
        }
        if (std::ranges::includes(known, CodesOf(objects))) {
          ++renamed;
        } else {
          alone.push_back(name);
        }
      }
      return renamed;
    }
  } // namespace

  Functions ReadListing(
    std::string_view listing
  )
  {
    constexpr std::uint64_t kStart = 0xCBF29CE484222325U;
    Functions functions;
    std::uint64_t* code = nullptr;
    while (!listing.empty()) {
      const std::size_t end = listing.find('\n');
      std::string_view line = listing.substr(0, end);
      listing.remove_prefix(end == std::string_view::npos ? listing.size() : end + 1);
      if (line.ends_with('\r')) {
        line.remove_suffix(1);
      }
      if (line.starts_with("Disassembly of section ")) {
        code = nullptr;
        continue;
      }
      if (const std::string_view name = NameOf(line); !name.empty()) {
        // A second one of that name in the file goes on where the first ended.
        code = &functions.try_emplace(WithoutPlaces(name), kStart).first->second;
        continue;
      }
      const std::string plain = WithoutPlaces(line);
      if (code == nullptr || plain.empty()) {
        continue;
      }
      for (const char letter : plain + "\n") {
        *code = (*code ^ static_cast<unsigned char>(letter)) * 0x100000001B3U;
      }
    }
    return functions;
  }

  void Add(
    Build& build,
    const std::string& object,
    const Functions& functions
  )
  {
    for (const auto& [name, code] : functions) {
      build[name][object] = code;
    }
  }

  Verdict Compare(
    const Build& before,
    const Build& after
  )
  {
    Verdict verdict;
    for (const auto& [name, objects] : before) {
      const auto now = after.find(name);
      if (now == after.end()) {
        continue;
      }
      if (CodesOf(objects) != CodesOf(now->second)) {
        verdict.changed.push_back(name);
      } else if (
        std::ranges::equal(objects, now->second, {}, &Functions::value_type::first, &Functions::value_type::first)
      ) {
        ++verdict.same;
      } else {
        ++verdict.moved;
      }
    }
    verdict.renamed = Lacking(before, after, verdict.gone);
    (void)Lacking(after, before, verdict.added);
    return verdict;
  }
} // namespace scfa::codecompare

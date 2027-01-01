// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "ProgramVersion.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <regex>
#include <set>

namespace scfa::release::version
{
  namespace
  {
    /**
     * The label compiled into every build: "scfa-re, Draiget & contributors, build 2026.11.016 x64" (BuildInfo.cpp).
     */
    constexpr std::string_view kLabel = "Draiget & contributors, build ";
    constexpr std::size_t kLongestRest = 40; ///< of the label behind the version

    /**
     * A text as the version resource of Windows has it: two bytes for each character.
     */
    std::string Wide(
      std::string_view text
    )
    {
      std::string wide;
      for (const char letter : text) {
        wide += letter;
        wide += '\0';
      }
      return wide;
    }

    bool OfAVersion(
      char letter
    )
    {
      return (letter >= '0' && letter <= '9') || (letter >= 'a' && letter <= 'z') || (letter >= 'A' && letter <= 'Z') ||
        letter == '.' || letter == '-';
    }

    /**
     * The versions in the labels of a program, each once.
     */
    std::set<std::string> Labelled(
      std::string_view bytes
    )
    {
      std::set<std::string> found;
      for (std::size_t at = bytes.find(kLabel); at != std::string_view::npos; at = bytes.find(kLabel, at + 1)) {
        const std::string_view rest = bytes.substr(at + kLabel.size());
        const std::size_t end = rest.find_first_of(std::string_view(" \t\n\v\f\r\0", 7));
        if (end == 0 || end == std::string_view::npos || rest[end] != ' ') {
          continue;
        }
        const std::size_t behind = rest.substr(end + 1, kLongestRest + 1).find('\0');
        if (behind != 0 && behind != std::string_view::npos) {
          found.emplace(rest.substr(0, end));
        }
      }
      return found;
    }

    /**
     * Each text from <base> to "-dirty" without anything else between that a version cannot have.
     */
    Words Dirty(
      std::string_view bytes,
      std::string_view base,
      bool wide
    )
    {
      const std::string first = wide ? Wide(base) : std::string(base);
      const std::size_t step = wide ? 2 : 1;
      Words found;
      std::size_t at = bytes.find(first);
      while (at != std::string_view::npos) {
        std::string text(base);
        std::size_t next = at + first.size();
        while (!text.ends_with("-dirty") && next + step <= bytes.size() && OfAVersion(bytes[next]) &&
               (!wide || bytes[next + 1] == '\0')) {
          text += bytes[next];
          next += step;
        }
        const bool dirty = text.ends_with("-dirty");
        if (dirty) {
          found.push_back(text);
        }
        at = bytes.find(first, dirty ? next : at + 1);
      }
      return found;
    }

    /**
     * The four numbers of the version of a tag: 2026.11.017 is 2026, 11, 17, 0.
     */
    std::array<std::uint16_t, 4> NumbersOf(
      const std::string& tag
    )
    {
      std::array<std::uint16_t, 4> numbers{};
      const char* at = tag.data();
      const char* const end = tag.data() + tag.size();
      for (std::size_t index = 0; index < 3; ++index) {
        const std::from_chars_result read = std::from_chars(at, end, numbers[index]);
        if (read.ec != std::errc()) {
          throw Failure(std::format("the resource of a program cannot hold the numbers of {}", tag));
        }
        at = read.ptr == end ? end : read.ptr + 1;
      }
      return numbers;
    }

    std::string Shown(
      const std::array<std::uint16_t, 4>& numbers
    )
    {
      return std::format("{}.{}.{}.{}", numbers[0], numbers[1], numbers[2], numbers[3]);
    }
  } // namespace

  bool IsTag(
    std::string_view tag
  )
  {
    static const std::regex form(R"(\d{4}\.\d{2}\.\d{3,}(-nightly)?)");
    return std::regex_match(tag.begin(), tag.end(), form);
  }

  Words Problems(
    std::string_view bytes,
    const std::string& tag
  )
  {
    const std::set<std::string> versions = Labelled(bytes);
    if (versions.empty()) {
      return {"no version label found"};
    }
    Words wrong;
    for (const std::string& version : versions) {
      if (version != tag) {
        wrong.push_back(std::format("reports {}, not {}", version, tag));
      }
    }
    // Git's own description of the commit and the version resource say the same.
    const std::string base = tag.substr(0, tag.find_first_not_of("0123456789."));
    for (const bool wide : {false, true}) {
      for (const std::string& text : Dirty(bytes, base, wide)) {
        std::string note = "holds " + text;
        if (std::ranges::find(wrong, note) == wrong.end()) {
          wrong.push_back(std::move(note));
        }
      }
    }
    return wrong;
  }

  Words ResourceProblems(
    std::string_view bytes,
    const std::string& tag
  )
  {
    const std::string key = Wide("ProductVersion");
    const std::size_t at = bytes.rfind(key);
    if (at == std::string_view::npos) {
      return {"has no version resource"};
    }
    Words wrong;
    std::string text;
    const std::string_view rest = bytes.substr(at + key.size(), 200);
    for (std::size_t next = 0; next + 2 <= rest.size(); next += 2) {
      const std::uint16_t letter = NumberAt<std::uint16_t>(rest, next);
      if (letter != 0) {
        text += letter < 0x80 ? static_cast<char>(letter) : '?';
      } else if (!text.empty()) {
        break;
      }
    }
    if (text != tag) {
      wrong.push_back(std::format("has ProductVersion {}, not {}", text, tag));
    }
    // VS_FIXEDFILEINFO: its signature, version 1.0 of the structure, then the version of the file and of the product.
    constexpr std::string_view kFixed("\xBD\x04\xEF\xFE\x00\x00\x01\x00", 8);
    const std::size_t fixed = bytes.substr(0, at).rfind(kFixed);
    if (fixed == std::string_view::npos) {
      wrong.push_back("has no numeric version");
      return wrong;
    }
    const std::array<std::uint16_t, 4> numbers = NumbersOf(tag);
    const auto look = [&](std::string_view name, std::size_t offset) {
      const std::uint32_t high = NumberAt<std::uint32_t>(bytes, fixed + offset);
      const std::uint32_t low = NumberAt<std::uint32_t>(bytes, fixed + offset + 4);
      const std::array<std::uint16_t, 4> found{
        static_cast<std::uint16_t>(high >> 16),
        static_cast<std::uint16_t>(high),
        static_cast<std::uint16_t>(low >> 16),
        static_cast<std::uint16_t>(low)
      };
      if (found != numbers) {
        wrong.push_back(std::format("has the {} version {}, not {}", name, Shown(found), Shown(numbers)));
      }
    };
    look("file", 8);
    look("product", 16);
    return wrong;
  }
} // namespace scfa::release::version

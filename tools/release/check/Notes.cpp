// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "Notes.h"

#include <algorithm>
#include <array>
#include <regex>

namespace scfa::release::notes
{
  namespace
  {
    bool Continues(
      char byte
    )
    {
      return (static_cast<unsigned char>(byte) & 0xC0u) == 0x80u;
    }

    /**
     * The letter whose first byte is at <at>, which goes behind its last one.
     */
    char32_t LetterAt(
      std::string_view text,
      std::size_t& at
    )
    {
      const auto first = static_cast<unsigned char>(text[at++]);
      char32_t letter = first < 0x80u ? first
        : first < 0xE0u               ? first & 0x1Fu
        : first < 0xF0u               ? first & 0x0Fu
                                      : first & 0x07u;
      while (at < text.size() && Continues(text[at])) {
        letter = (letter << 6) | (static_cast<unsigned char>(text[at++]) & 0x3Fu);
      }
      return letter;
    }

    /**
     * Where the letter before <at> begins.
     */
    std::size_t Before(
      std::string_view text,
      std::size_t at
    )
    {
      do {
        --at;
      } while (at > 0 && Continues(text[at]));
      return at;
    }

    bool EndsALine(
      char32_t letter
    )
    {
      return (letter >= 0x0A && letter <= 0x0D) || (letter >= 0x1C && letter <= 0x1E) || letter == 0x85 ||
        letter == 0x2028 || letter == 0x2029;
    }

    bool IsBlank(
      char32_t letter
    )
    {
      return EndsALine(letter) || letter == 0x09 || letter == 0x1F || letter == 0x20 || letter == 0xA0 ||
        letter == 0x1680 || (letter >= 0x2000 && letter <= 0x200A) || letter == 0x202F || letter == 0x205F ||
        letter == 0x3000;
    }

    /**
     * Whether <letter> goes on with a word: letters of each alphabet do, punctuation and signs do not.
     */
    bool IsOfAWord(
      char32_t letter
    )
    {
      if (letter < 0x80) {
        return (letter >= '0' && letter <= '9') || (letter >= 'A' && letter <= 'Z') || letter == '_' ||
          (letter >= 'a' && letter <= 'z');
      }
      const auto within = [letter](char32_t first, char32_t last) {
        return letter >= first && letter <= last;
      };
      return letter >= 0xC0 && letter != 0xD7 && letter != 0xF7 && !within(0x2C2, 0x2DF) && !within(0x300, 0x36F) &&
        !within(0x2000, 0x2BFF) && !within(0x3000, 0x303F) && !within(0xE000, 0xF8FF) && !within(0xFE00, 0xFE6F) &&
        !within(0xFEFF, 0xFF0F) && !within(0xFFE0, 0xFFFF) && !within(0x1F000, 0x1FFFF) && letter < 0xE0000;
    }

    using Scopes = std::span<const std::string_view>;
    constexpr auto kGameplay =
      std::to_array<std::string_view>({"sim", "path", "ai", "unit", "units", "lua", "control"});
    constexpr auto kInterface = std::to_array<std::string_view>({"ui", "input", "touch", "camera", "hotkeys"});
    constexpr auto kLauncher =
      std::to_array<std::string_view>({"launcher", "lobby", "online", "client", "matchmaker", "chat"});
    constexpr auto kReplays = std::to_array<std::string_view>({"replay", "replays", "rejoin"});
    constexpr auto kGraphics = std::to_array<std::string_view>(
      {"render", "renderer", "graphics", "visual", "water", "shadows", "particles", "text", "fonts"}
    );
    constexpr auto kSound = std::to_array<std::string_view>({"audio", "sound"});
    constexpr auto kNetwork = std::to_array<std::string_view>({"net", "ice", "network", "server"});
    constexpr auto kCrashes = std::to_array<std::string_view>({"diagnostics", "crash", "desync"});
    constexpr auto kSystems = std::to_array<std::string_view>({"linux", "macos", "posix", "android", "platform"});
    constexpr std::array<Heading, 10> kHeadings{{
      {kSpeed, {}},
      {"Gameplay", kGameplay},
      {"Interface", kInterface},
      {"Launcher", kLauncher},
      {"Replays", kReplays},
      {"Graphics", kGraphics},
      {"Sound", kSound},
      {"Network", kNetwork},
      {"Crash and desync reports", kCrashes},
      {"Linux, macOS and Android", kSystems},
    }};

    constexpr auto kTypes = std::to_array<std::string_view>({"new", "changed", "faster", "fixed", "removed"});
    constexpr auto kNothing = std::to_array<std::string_view>({"none", "-", "no", "n/a"});
  } // namespace

  std::string WithPlainLines(
    std::string_view text
  )
  {
    std::string plain;
    for (std::size_t at = 0; at < text.size(); ++at) {
      if (text[at] != '\r') {
        plain += text[at];
      } else if (at + 1 == text.size() || text[at + 1] != '\n') {
        plain += '\n';
      }
    }
    return plain;
  }

  Words Lines(
    std::string_view text
  )
  {
    Words lines;
    std::size_t begin = 0;
    for (std::size_t at = 0; at < text.size();) {
      const std::size_t end = at;
      if (EndsALine(LetterAt(text, at))) {
        if (text[end] == '\r' && at < text.size() && text[at] == '\n') {
          ++at;
        }
        lines.emplace_back(text.substr(begin, end - begin));
        begin = at;
      }
    }
    if (begin < text.size()) {
      lines.emplace_back(text.substr(begin));
    }
    return lines;
  }

  std::string Joined(
    const Words& lines
  )
  {
    std::string text;
    for (const std::string& line : lines) {
      text += line + '\n';
    }
    if (!text.empty()) {
      text.pop_back();
    }
    return text;
  }

  std::string Stripped(
    std::string_view text
  )
  {
    for (std::size_t at = 0; !text.empty() && IsBlank(LetterAt(text, at)); at = 0) {
      text.remove_prefix(at);
    }
    while (!text.empty()) {
      const std::size_t last = Before(text, text.size());
      std::size_t at = last;
      if (!IsBlank(LetterAt(text, at))) {
        break;
      }
      text = text.substr(0, last);
    }
    return std::string(text);
  }

  std::size_t Letters(
    std::string_view text
  )
  {
    return text.size() - static_cast<std::size_t>(std::ranges::count_if(text, Continues));
  }

  std::string Lower(
    std::string_view text
  )
  {
    std::string lower(text);
    std::ranges::transform(lower, lower.begin(), [](char letter) {
      return letter >= 'A' && letter <= 'Z' ? static_cast<char>(letter - 'A' + 'a') : letter;
    });
    return lower;
  }

  bool HasWords(
    std::string_view text,
    std::span<const std::string_view> phrases
  )
  {
    const std::string lower = Lower(text);
    return std::ranges::any_of(phrases, [&](std::string_view phrase) {
      for (std::size_t at = lower.find(phrase); at != std::string::npos; at = lower.find(phrase, at + 1)) {
        std::size_t before = at == 0 ? 0 : Before(lower, at);
        std::size_t behind = at + phrase.size();
        if (
          (at == 0 || !IsOfAWord(LetterAt(lower, before))) &&
          (behind == lower.size() || !IsOfAWord(LetterAt(lower, behind)))
        ) {
          return true;
        }
      }
      return false;
    });
  }

  std::vector<Commit> ReadLog(
    std::string_view log
  )
  {
    const std::string text = WithPlainLines(log);
    std::vector<Commit> commits;
    for (std::size_t begin = text.find('\0'); begin != std::string::npos;) {
      const std::size_t end = text.find('\0', ++begin);
      std::string_view rest = std::string_view(text).substr(begin, end - begin);
      const auto part = [&rest] {
        const std::size_t at = std::min(rest.find('\x01'), rest.size());
        const std::string own(rest.substr(0, at));
        rest.remove_prefix(std::min(at + 1, rest.size()));
        return own;
      };
      Commit commit;
      commit.hash = part();
      commit.subject = part();
      commit.message = part();
      for (const std::string& line : Lines(rest)) {
        if (std::string path = Stripped(line); !path.empty()) {
          commit.paths.push_back(std::move(path));
        }
      }
      commits.push_back(std::move(commit));
      begin = end;
    }
    return commits;
  }

  Subject SubjectOf(
    const std::string& line
  )
  {
    static const std::regex form(R"(^([a-z]+)(?:\(([^)]*)\))?!?:)");
    std::smatch match;
    if (!std::regex_search(line, match, form, std::regex_constants::match_continuous)) {
      return {};
    }
    Subject subject{match[1], {}};
    const std::string scopes = match[2].str() + ',';
    for (std::size_t begin = 0, end = 0; (end = scopes.find(',', begin)) != std::string::npos; begin = end + 1) {
      if (std::string scope = Lower(Stripped(scopes.substr(begin, end - begin))); !scope.empty()) {
        subject.scopes.push_back(std::move(scope));
      }
    }
    return subject;
  }

  std::span<const Heading> Headings()
  {
    return kHeadings;
  }

  std::string_view HeadingFor(
    const std::string& subject
  )
  {
    const Subject own = SubjectOf(subject);
    if (own.type == "perf") {
      return kSpeed;
    }
    for (const Heading& heading : kHeadings) {
      if (std::ranges::find_first_of(own.scopes, heading.scopes) != own.scopes.end()) {
        return heading.title;
      }
    }
    return kOther;
  }

  std::string NoteIn(
    std::string_view line,
    std::string_view mark
  )
  {
    const std::string own = Stripped(line);
    return Lower(own).starts_with(Lower(mark)) ? Stripped(std::string_view(own).substr(mark.size())) : "";
  }

  bool Tells(
    std::string_view note
  )
  {
    std::string word = Lower(note);
    word.erase(word.find_last_not_of('.') + 1);
    return !note.empty() && !std::ranges::contains(kNothing, word);
  }

  std::pair<std::string, std::string> TypeAndText(
    const std::string& note
  )
  {
    const std::string lower = Lower(note);
    for (const std::string_view type : kTypes) {
      const std::string mark = std::format("[{}]", type);
      if (lower.starts_with(mark)) {
        return {std::string(type), note.substr(std::min(note.find_first_not_of(" \t", mark.size()), note.size()))};
      }
    }
    return {"", note};
  }
} // namespace scfa::release::notes

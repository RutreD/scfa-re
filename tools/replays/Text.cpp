// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "Text.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <format>
#include <locale>
#include <sstream>

namespace scfa::replays
{
  namespace
  {
    bool IsDigit(
      char c
    )
    {
      return c >= '0' && c <= '9';
    }

    bool Fits(
      char place,
      char c
    )
    {
      switch (place) {
      case 'd':
        return IsDigit(c);
      case 'f':
        return IsDigit(c) || c == '.';
      case 'w':
        return IsDigit(c) || c == '_' || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
      default:
        return IsDigit(c) || (c >= 'a' && c <= 'f');
      }
    }

    /**
     * Whether <line> begins with <pattern>; what stands at its places goes to <found>.
     */
    bool Begins(
      std::string_view line,
      std::string_view pattern,
      std::vector<std::string_view>& found
    )
    {
      while (!pattern.empty()) {
        if (pattern[0] != '%') {
          if (line.empty() || line[0] != pattern[0]) {
            return false;
          }
          line.remove_prefix(1);
          pattern.remove_prefix(1);
          continue;
        }
        const char place = pattern[1];
        pattern.remove_prefix(2);
        const std::size_t before = found.size();
        if (place == 's') {
          for (std::size_t size = line.size() + 1; size-- > 0;) {
            found.push_back(line.substr(0, size));
            if (Begins(line.substr(size), pattern, found)) {
              return true;
            }
            found.resize(before);
          }
          return false;
        }
        std::size_t size = place == 'd' && line.starts_with('-') ? 1 : 0;
        const std::size_t first = size;
        while (size < line.size() && Fits(place, line[size])) {
          ++size;
        }
        if (size == first || (place == 'x' && size != 32)) {
          return false;
        }
        found.push_back(line.substr(0, size));
        line.remove_prefix(size);
      }
      return true;
    }

    void AppendEscaped(
      std::string& out,
      std::uint32_t unit
    )
    {
      out += std::format("\\u{:04x}", unit);
    }

    std::string Quoted(
      const std::string& text
    )
    {
      std::string out = "\"";
      for (std::size_t at = 0; at < text.size();) {
        const auto c = static_cast<unsigned char>(text[at]);
        if (c < 0x80) {
          ++at;
          if (c >= 0x20 && c < 0x7f) {
            if (c == '"' || c == '\\') {
              out += '\\';
            }
            out += static_cast<char>(c);
          } else {
            constexpr std::string_view kNamed = "\b\t\n\f\r";
            const std::size_t named = kNamed.find(static_cast<char>(c));
            if (named == std::string_view::npos) {
              AppendEscaped(out, c);
            } else {
              out += '\\';
              out += "btnfr"[named];
            }
          }
          continue;
        }
        const std::size_t more = c >= 0xf0 ? 3 : c >= 0xe0 ? 2 : c >= 0xc0 ? 1 : 0;
        std::uint32_t letter = more == 3 ? c & 0x07u : more == 2 ? c & 0x0fu : more == 1 ? c & 0x1fu : 0xfffdu;
        ++at;
        for (std::size_t n = 0; n < more && at < text.size(); ++n, ++at) {
          letter = (letter << 6) | (static_cast<unsigned char>(text[at]) & 0x3fu);
        }
        if (letter >= 0x10000) {
          letter -= 0x10000;
          AppendEscaped(out, 0xd800 + (letter >> 10));
          letter = 0xdc00 + (letter & 0x3ff);
        }
        AppendEscaped(out, letter);
      }
      return out + '"';
    }

    void Write(
      std::string& out,
      const JsonNode& node,
      std::optional<std::size_t> step,
      std::size_t depth
    )
    {
      const bool object = node.kind == JsonNode::Kind::Object;
      if (!object && node.kind != JsonNode::Kind::Array) {
        out += node.kind == JsonNode::Kind::String ? Quoted(node.text) : online::ToJson(node);
        return;
      }
      const std::size_t count = object ? node.members.size() : node.items.size();
      out += object ? '{' : '[';
      for (std::size_t n = 0; n < count; ++n) {
        out += n == 0 ? "" : step ? "," : ", ";
        if (step) {
          out += '\n' + std::string((depth + 1) * *step, ' ');
        }
        if (object) {
          out += Quoted(node.members[n].first) + ": ";
        }
        Write(out, object ? node.members[n].second : node.items[n], step, depth + 1);
      }
      if (step && count != 0) {
        out += '\n' + std::string(depth * *step, ' ');
      }
      out += object ? '}' : ']';
    }
  } // namespace

  std::optional<std::vector<std::string_view>> Match(
    std::string_view line,
    std::string_view pattern
  )
  {
    const std::string_view sure = pattern.substr(0, pattern.find('%')); // the text before the first place
    std::vector<std::string_view> found;
    for (std::size_t at = line.find(sure); at != std::string_view::npos; at = line.find(sure, at + 1)) {
      found.clear();
      if (Begins(line.substr(at), pattern, found)) {
        return found;
      }
      if (at == line.size()) {
        break;
      }
    }
    return std::nullopt;
  }

  long long WholeOf(
    std::string_view text
  )
  {
    long long value = 0;
    const auto [end, wrong] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (wrong != std::errc{} || end != text.data() + text.size()) {
      throw Failure(std::format("'{}' is no whole number", text));
    }
    return value;
  }

  double NumberOf(
    std::string_view text
  )
  {
    // Not from_chars: macOS's library has it for whole numbers alone.
    std::istringstream in{std::string(text)};
    in.imbue(std::locale::classic());
    double value = 0;
    if (text.empty() || !(in >> value) || in.peek() != std::istringstream::traits_type::eof()) {
      throw Failure(std::format("'{}' is no number", text));
    }
    return value;
  }

  std::string Lower(
    std::string_view text
  )
  {
    std::string lower(text);
    std::ranges::transform(lower, lower.begin(), [](char c) {
      return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
    });
    return lower;
  }

  std::string_view Strip(
    std::string_view text
  )
  {
    constexpr std::string_view kBlank = " \t\r\n\v\f";
    const std::size_t first = text.find_first_not_of(kBlank);
    return first == std::string_view::npos ? std::string_view{}
                                           : text.substr(first, text.find_last_not_of(kBlank) + 1 - first);
  }

  Words Split(
    std::string_view text,
    char separator
  )
  {
    Words words;
    for (;;) {
      const std::size_t end = text.find(separator);
      words.emplace_back(text.substr(0, end));
      if (end == std::string_view::npos) {
        return words;
      }
      text.remove_prefix(end + 1);
    }
  }

  std::vector<std::string_view> Lines(
    std::string_view text
  )
  {
    std::vector<std::string_view> lines;
    while (!text.empty()) {
      const std::size_t end = std::min(text.find('\n'), text.size());
      std::string_view line = text.substr(0, end);
      if (line.ends_with('\r')) {
        line.remove_suffix(1);
      }
      lines.push_back(line);
      text.remove_prefix(std::min(end + 1, text.size()));
    }
    return lines;
  }

  std::string Join(
    const Words& words,
    std::string_view between
  )
  {
    std::string text;
    for (const std::string& word : words) {
      text += (&word == words.data() ? "" : std::string(between)) + word;
    }
    return text;
  }

  std::string Left(
    const std::string& text,
    std::size_t count
  )
  {
    std::size_t at = 0;
    for (; at < text.size(); ++at) {
      if ((static_cast<unsigned char>(text[at]) & 0xc0u) != 0x80u && count-- == 0) {
        break;
      }
    }
    return text.substr(0, at);
  }

  std::string FromLatin1(
    std::string_view bytes
  )
  {
    std::string text;
    for (const char byte : bytes) {
      const auto c = static_cast<unsigned char>(byte);
      if (c < 0x80) {
        text += byte;
      } else {
        text += static_cast<char>(0xc0 | (c >> 6));
        text += static_cast<char>(0x80 | (c & 0x3f));
      }
    }
    return text;
  }

  std::string Clock(
    double seconds
  )
  {
    const auto whole = static_cast<long long>(std::nearbyint(seconds));
    return whole >= 3600 ? std::format("{}:{:02}:{:02}", whole / 3600, whole / 60 % 60, whole % 60)
                         : std::format("{}:{:02}", whole / 60, whole % 60);
  }

  std::string Megabytes(
    double bytes,
    double unit
  )
  {
    return std::format("{:.1f} MB", bytes / unit);
  }

  void Say(
    const std::string& line
  )
  {
    std::fwrite(line.data(), 1, line.size(), stdout);
    std::fputc('\n', stdout);
    std::fflush(stdout);
  }

  JsonNode Whole(
    long long value
  )
  {
    JsonNode node = online::JsonDigits(std::to_string(value));
    node.number = static_cast<double>(value);
    return node;
  }

  JsonNode Real(
    double value
  )
  {
    char digits[400];
    const double size = std::fabs(value);
    const auto form =
      size == 0 || (size >= 1e-4 && size < 1e16) ? std::chars_format::fixed : std::chars_format::scientific;
    std::string text(digits, std::to_chars(digits, digits + sizeof(digits), value, form).ptr);
    if (form == std::chars_format::fixed && !text.contains('.')) {
      text += ".0";
    }
    JsonNode node = online::JsonDigits(text);
    node.number = value;
    return node;
  }

  JsonNode Rounded(
    double value,
    int digits
  )
  {
    return Real(NumberOf(std::format("{:.{}f}", value, digits)));
  }

  JsonNode Object(
    std::initializer_list<std::pair<std::string, JsonNode>> members
  )
  {
    return online::JsonObject({members.begin(), members.end()});
  }

  JsonNode TextOrNull(
    const std::optional<std::string>& text
  )
  {
    return text ? online::JsonString(*text) : JsonNode{};
  }

  void Set(
    JsonNode& object,
    const std::string& name,
    JsonNode value
  )
  {
    const auto member = std::ranges::find(object.members, name, &std::pair<std::string, JsonNode>::first);
    if (member == object.members.end()) {
      object.kind = JsonNode::Kind::Object;
      object.members.emplace_back(name, std::move(value));
    } else {
      member->second = std::move(value);
    }
  }

  const JsonNode& Need(
    const JsonNode& object,
    const std::string& name
  )
  {
    const JsonNode* const member = object.Get(name);
    if (member == nullptr) {
      throw Failure(std::format("there is no \"{}\" in {}", name, Left(online::ToJson(object), 80)));
    }
    return *member;
  }

  long long WholeIn(
    const JsonNode& object,
    const std::string& name
  )
  {
    return static_cast<long long>(Need(object, name).number);
  }

  bool Says(
    const JsonNode* node
  )
  {
    if (node == nullptr) {
      return false;
    }
    switch (node->kind) {
    case JsonNode::Kind::Null:
      return false;
    case JsonNode::Kind::Bool:
      return node->boolean;
    case JsonNode::Kind::Number:
      return node->number != 0;
    case JsonNode::Kind::String:
      return !node->text.empty();
    case JsonNode::Kind::Array:
      return !node->items.empty();
    case JsonNode::Kind::Object:
      break;
    }
    return !node->members.empty();
  }

  std::string Written(
    const JsonNode& node,
    std::optional<std::size_t> step
  )
  {
    std::string text;
    Write(text, node, step, 0);
    return text;
  }
} // namespace scfa::replays

// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
//
// Reads a C++ text piece by piece, for the tests that look for something in a source file.
#pragma once

#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

namespace cpp_text
{
  enum class Kind
  {
    Name,    ///< a name or a number
    Sign,    ///< one sign
    Text,    ///< "..." or R"(...)", with its prefix
    Letter,  ///< '...'
    Comment, ///< to the end of the line, or a block
    Open     ///< a text, a letter or a block that never ends
  };

  struct Piece
  {
    Kind kind = Kind::Sign;
    std::string_view whole;  ///< as it stands in the source
    std::string_view inside; ///< what a text or a letter holds, its escapes as they are written
    int line = 0;            ///< where it begins
    bool directive = false;  ///< on a line of the preprocessor
  };

  /**
   * Goes once over the text, which has to outlive the pieces.
   */
  class Reader
  {
  public:
    explicit Reader(
      const std::string_view code
    )
      : mCode(code)
    {}

    /**
     * The next piece, without the spaces before it, or nothing at the end.
     */
    std::optional<Piece> Next()
    {
      SkipSpaces();
      if (mAt >= mCode.size()) {
        return std::nullopt;
      }
      Piece piece;
      piece.line = mLine;
      const std::string_view rest = mCode.substr(mAt);
      std::size_t size = 1;
      if (rest.starts_with("//")) {
        piece.kind = Kind::Comment;
        size = LineSize(rest);
      } else if (rest.starts_with("/*")) {
        const std::size_t close = rest.find("*/", 2);
        piece.kind = close == rest.npos ? Kind::Open : Kind::Comment;
        size = close == rest.npos ? rest.size() : close + 2;
      } else {
        const std::size_t word = WordSize(rest);
        const bool quoted = word < rest.size() && IsPrefix(rest.substr(0, word));
        if (quoted && rest[word] == '"' && rest.substr(0, word).ends_with('R')) {
          size = TakeRaw(rest, word + 1, piece);
        } else if (quoted && (rest[word] == '"' || rest[word] == '\'')) {
          size = TakeQuoted(rest, word, piece);
        } else if (word != 0) {
          piece.kind = Kind::Name;
          size = word;
        }
        mDirective |= mFirst && rest.front() == '#';
        mFirst = false;
      }
      piece.directive = mDirective;
      piece.whole = rest.substr(0, size);
      mLine += static_cast<int>(std::ranges::count(piece.whole, '\n'));
      mAt += size;
      return piece;
    }

  private:
    static bool IsWord(
      const char letter
    )
    {
      return std::isalnum(static_cast<unsigned char>(letter)) != 0 || letter == '_';
    }

    static bool IsPrefix(
      const std::string_view word
    )
    {
      static constexpr std::array<std::string_view, 10> prefixes{"", "L", "u", "U", "u8", "R", "LR", "uR", "UR", "u8R"};
      return std::ranges::find(prefixes, word) != prefixes.end();
    }

    /**
     * The size of a line's end behind a `\`, or 0 when the line goes on.
     */
    static std::size_t EndSize(
      const std::string_view text
    )
    {
      return text.starts_with("\r\n") ? 2 : text.starts_with('\n') ? 1 : 0;
    }

    void SkipSpaces()
    {
      while (mAt < mCode.size()) {
        const char sign = mCode[mAt];
        if (sign == '\\' && EndSize(mCode.substr(mAt + 1)) != 0) { // the line goes on in the next one
          mAt += 1 + EndSize(mCode.substr(mAt + 1));
          ++mLine;
        } else if (sign == '\n') {
          ++mAt;
          ++mLine;
          mFirst = true;
          mDirective = false;
        } else if (std::isspace(static_cast<unsigned char>(sign)) != 0) {
          ++mAt;
        } else {
          return;
        }
      }
    }

    /**
     * A line up to its end, with the lines that a `\` joins to it.
     */
    static std::size_t LineSize(
      const std::string_view rest
    )
    {
      std::size_t end = rest.find('\n');
      while (end != rest.npos) {
        const std::string_view before = rest.substr(0, rest[end - 1] == '\r' ? end - 1 : end);
        if (!before.ends_with('\\')) {
          return before.size();
        }
        end = rest.find('\n', end + 1);
      }
      return rest.size();
    }

    /**
     * A name, or a number with the `'` between its digits.
     */
    static std::size_t WordSize(
      const std::string_view rest
    )
    {
      const bool number = std::isdigit(static_cast<unsigned char>(rest.front())) != 0;
      std::size_t size = 0;
      while (
        size < rest.size() &&
        (IsWord(rest[size]) || (number && rest[size] == '\'' && size + 1 < rest.size() && IsWord(rest[size + 1])))) {
        ++size;
      }
      return size;
    }

    static std::size_t TakeRaw(
      const std::string_view rest,
      const std::size_t begin,
      Piece& piece
    )
    {
      piece.kind = Kind::Open;
      const std::size_t open = rest.find('(', begin);
      if (open == rest.npos) {
        return rest.size();
      }
      const std::string close = ")" + std::string(rest.substr(begin, open - begin)) + "\"";
      const std::size_t end = rest.find(close, open);
      if (end == rest.npos) {
        return rest.size();
      }
      piece.kind = Kind::Text;
      piece.inside = rest.substr(open + 1, end - open - 1);
      return end + close.size();
    }

    std::size_t TakeQuoted(
      const std::string_view rest,
      const std::size_t quote,
      Piece& piece
    ) const
    {
      std::size_t end = quote + 1;
      while (end < rest.size() && rest[end] != rest[quote] && rest[end] != '\n') {
        end += rest[end] != '\\' ? 1 : 1 + std::max<std::size_t>(EndSize(rest.substr(end + 1)), 1);
      }
      if (end < rest.size() && rest[end] == rest[quote]) {
        piece.kind = rest[quote] == '"' ? Kind::Text : Kind::Letter;
        piece.inside = rest.substr(quote + 1, end - quote - 1);
        return end + 1;
      }
      if (mDirective && rest[quote] == '\'') { // the words of an #error
        piece.kind = Kind::Sign;
        return quote + 1;
      }
      piece.kind = Kind::Open;
      return std::min(end, rest.size());
    }

    std::string_view mCode;
    std::size_t mAt = 0;
    int mLine = 1;
    bool mFirst = true; ///< nothing but comments stands before on the line
    bool mDirective = false;
  };
} // namespace cpp_text

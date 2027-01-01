// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "online/ModInfo.h"

#include <algorithm>
#include <optional>
#include <utility>

namespace scfa::online
{
  namespace
  {
    /**
     * Reads a script of plain assignments with the tokens the game's own reader has (lua/LuaParser.cpp, luaX_lex).
     */
    class PlainLua
    {
    public:
      explicit PlainLua(
        const std::string_view text
      )
        : mText(text)
      {}

      /**
       * What a value is, as far as it matters here: `text` for a text without an escape.
       */
      struct Value
      {
        bool isFalse = false; ///< nil or false
        std::optional<std::string> text;
      };

      /**
       * The next `name = value`; nothing at the end, or once something else stands there (Failed).
       */
      std::optional<std::pair<std::string, Value>> Next()
      {
        Skip();
        if (mFailed || mAt == mText.size()) {
          return std::nullopt;
        }
        std::string name = Name();
        Skip();
        if (name.empty() || !Take('=')) {
          mFailed = true;
          return std::nullopt;
        }
        Value value = Read(0);
        Skip();
        Take(';'); // one ends an assignment; more, or one before the first, is an error in Lua 5.0
        return mFailed ? std::nullopt : std::optional(std::pair(std::move(name), std::move(value)));
      }

      [[nodiscard]] bool Failed() const
      {
        return mFailed;
      }

    private:
      [[nodiscard]] char At(
        const std::size_t ahead = 0
      ) const
      {
        return mAt + ahead < mText.size() ? mText[mAt + ahead] : '\0';
      }

      bool Take(
        const char c
      )
      {
        if (mAt < mText.size() && mText[mAt] == c) {
          ++mAt;
          return true;
        }
        return false;
      }

      static bool IsDigit(
        const char c
      )
      {
        return c >= '0' && c <= '9';
      }

      static bool IsLetter(
        const char c
      )
      {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
      }

      std::string Name()
      {
        const std::size_t from = mAt;
        while (IsLetter(At()) || (mAt > from && IsDigit(At()))) {
          ++mAt;
        }
        return std::string(mText.substr(from, mAt - from));
      }

      /**
       * Spaces, a byte-order mark, and comments: from # or -- to the line's end, and --[[ ]].
       */
      void Skip()
      {
        while (mAt < mText.size() && !mFailed) {
          if (std::string_view(" \t\n\v\f\r").find(At()) != std::string_view::npos) {
            ++mAt;
          } else if (mText.substr(mAt).starts_with("\xEF\xBB\xBF")) {
            mAt += 3;
          } else if (mText.substr(mAt).starts_with("--[[")) {
            mAt += 4;
            Long();
          } else if (At() == '#' || mText.substr(mAt).starts_with("--")) {
            mAt = std::min(mText.find('\n', mAt), mText.size());
          } else {
            return;
          }
        }
      }

      /**
       * The rest of a [[text]] after its brackets; brackets within it count, as in Lua 5.0.
       */
      std::string Long()
      {
        const std::size_t from = mAt;
        for (int open = 1; mAt < mText.size();) {
          const std::string_view two = mText.substr(mAt, 2);
          mAt += two == "[[" || two == "]]" ? 2 : 1;
          open += two == "[[" ? 1 : two == "]]" ? -1 : 0;
          if (open == 0) {
            return std::string(mText.substr(from, mAt - 2 - from));
          }
        }
        mFailed = true;
        return {};
      }

      Value Quoted()
      {
        const char quote = mText[mAt++];
        const std::size_t from = mAt;
        bool escaped = false;
        for (; mAt < mText.size() && At() != '\n'; ++mAt) {
          if (At() == quote) {
            const std::string_view text = mText.substr(from, mAt++ - from);
            return {.text = escaped ? std::nullopt : std::optional(std::string(text))};
          }
          if (At() == '\\') {
            escaped = true;
            ++mAt;
          }
        }
        mFailed = true;
        return {};
      }

      std::size_t Digits()
      {
        const std::size_t from = mAt;
        while (IsDigit(At())) {
          ++mAt;
        }
        return mAt - from;
      }

      /**
       * Digits, a point, an exponent, and then something that no reader takes for more of the number: the game's has
       * 0x and after it any one character, so that 0x0ui_only is the number 0 and the name ui_only there.
       */
      void Number()
      {
        std::size_t digits = Digits();
        digits += Take('.') ? Digits() : 0;
        mFailed = digits == 0;
        if (At() == 'e' || At() == 'E') {
          mAt += At(1) == '+' || At(1) == '-' ? 2 : 1;
          mFailed = Digits() == 0 || mFailed;
        }
        mFailed =
          mFailed || (mAt < mText.size() && std::string_view(" \t\n\v\f\r,;]}-#").find(At()) == std::string_view::npos);
      }

      void Table(
        const int depth
      )
      {
        for (Skip(); !mFailed && !Take('}'); Skip()) {
          const std::size_t from = mAt;
          if (Take('[')) {
            if (At() == '[') {
              mAt = from; // a [[text]] of the list, no key
            } else {
              Read(depth);
              Skip();
              mFailed = mFailed || !Take(']');
              Skip();
              mFailed = mFailed || !Take('=');
            }
          } else if (!Name().empty()) {
            Skip();
            if (!Take('=')) {
              mAt = from; // a value: true, false or nil
            }
          }
          Read(depth);
          Skip();
          mFailed = mFailed || (!Take(',') && !Take(';') && At() != '}');
        }
      }

      Value Read(
        const int depth
      )
      {
        Skip();
        if (mFailed || depth > 20) {
          mFailed = true;
        } else if (At() == '"' || At() == '\'') {
          return Quoted();
        } else if (mText.substr(mAt).starts_with("[[")) {
          mAt += 2;
          const std::string text = Long();
          return {.text = text.starts_with('\n') ? text.substr(1) : text};
        } else if (Take('{')) {
          Table(depth + 1);
        } else if (IsLetter(At())) {
          const std::string word = Name();
          mFailed = word != "true" && word != "false" && word != "nil";
          Value value;
          value.isFalse = word != "true";
          return value;
        } else {
          if (Take('-')) {
            Skip();
          }
          Number();
        }
        return {};
      }

      std::string_view mText;
      std::size_t mAt = 0;
      bool mFailed = false;
    };
  } // namespace

  std::expected<LanModInfo, std::string> ReadModInfo(
    const std::string_view text
  )
  {
    if (text.size() > kLanMostModInfo) {
      return std::unexpected("its mod_info.lua is larger than " + std::to_string(kLanMostModInfo >> 10) + " KB");
    }
    LanModInfo info;
    PlainLua script(text);
    while (auto line = script.Next()) {
      auto& [name, value] = *line;
      if (name == "uid") {
        info.uid = value.text.value_or("");
      } else if (name == "name") {
        info.name = value.text.value_or("");
      } else if (name == "ui_only") {
        info.uiOnly = !value.isFalse;
      }
    }
    if (script.Failed()) {
      return std::unexpected(std::string("its mod_info.lua holds more than plain values"));
    }
    if (info.uid.empty() || info.name.empty()) {
      return std::unexpected(std::string("its mod_info.lua has no plain uid and name"));
    }
    return info;
  }
} // namespace scfa::online

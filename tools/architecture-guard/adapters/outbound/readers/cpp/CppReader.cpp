// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "adapters/outbound/readers/cpp/CppReader.h"

#include "adapters/outbound/readers/cpp/CppToken.h"
#include "adapters/outbound/readers/cpp/JoinedLines.h"
#include "adapters/outbound/readers/cpp/OutsideReach.h"
#include "core/facts/kinds/definitions/DefinitionFact.h"
#include "core/facts/kinds/hand-links/HandLinkFact.h"
#include "core/facts/kinds/includes/IncludeFact.h"
#include "core/facts/kinds/language-modules/LanguageModuleFact.h"
#include "core/facts/kinds/types/TypeFact.h"
#include "core/facts/kinds/words/WordFact.h"
#include "core/facts/table/FactTable.h"
#include "core/model/names/NamePool.h"
#include "core/model/paths/Paths.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace architecture_guard
{
  namespace
  {
    constexpr auto kNowhere = std::string_view::npos;

    // CMakeLists.txt of this program takes both lists from here, so that it compiles whatever is read.
    constexpr std::array<std::string_view, 7> kHeaders{".h", ".hh", ".hpp", ".hxx", ".inl", ".inc", ".ipp"};
    constexpr std::array<std::string_view, 7> kSources{".c", ".cc", ".cpp", ".cxx", ".cppm", ".m", ".mm"};
    constexpr std::array<std::string_view, 5> kRaw{"R", "LR", "uR", "UR", "u8R"};
    constexpr std::array<std::string_view, 4> kIncluding{"include", "include_next", "import", "embed"};
    constexpr std::array<std::string_view, 3> kIf{"if", "ifdef", "ifndef"};
    constexpr std::array<std::string_view, 4> kElse{"else", "elif", "elifdef", "elifndef"};

    bool IsOfAName(
      const char c
    )
    {
      return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
    }

    std::size_t Behind(
      const std::string_view text,
      const std::size_t at,
      const std::string_view end
    )
    {
      const auto found = text.find(end, at);
      return found == kNowhere ? text.size() : found + end.size();
    }

    /**
     * Behind the text or character that begins with the mark at `at`. It ends at the end of its line at the latest.
     */
    std::size_t EndOfText(
      const std::string_view text,
      std::size_t at
    )
    {
      const char mark = text[at];
      for (++at; at < text.size() && text[at] != mark && text[at] != '\n'; ++at) {
        at += text[at] == '\\' ? 1 : 0;
      }
      return std::min(at + (at < text.size() && text[at] == mark ? 1 : 0), text.size());
    }

    /**
     * Behind the raw text whose first quote stands at `at`: R"mark( ... )mark". Nowhere when it has no such mark. Lines
     * are not joined in it, so an end that only their joining makes is none.
     */
    std::size_t EndOfRawText(
      const JoinedLines& lines,
      const std::size_t at
    )
    {
      constexpr std::size_t kLongestMark = 16;
      const auto text = lines.Text();
      const auto open = text.find_first_of("()\\\" \t\v\f\r\n", at + 1);
      if (open == kNowhere || text[open] != '(' || open - at - 1 > kLongestMark || lines.IsJoinedWithin(at, open + 1)) {
        return kNowhere;
      }
      const auto close = ")" + std::string(text.substr(at + 1, open - at - 1)) + "\"";
      for (auto from = text.find(close, open); from != kNowhere; from = text.find(close, from + 1)) {
        if (!lines.IsJoinedWithin(from, from + close.size())) {
          return from + close.size();
        }
      }
      return text.size();
    }

    std::size_t BehindSpace(
      const std::string_view text,
      std::size_t at
    )
    {
      while (at < text.size()) {
        if (IsSpace(text[at])) {
          ++at;
        } else if (text.substr(at).starts_with("/*")) {
          at = Behind(text, at + 2, "*/");
        } else {
          break;
        }
      }
      return at;
    }

    std::string_view NameAt(
      const std::string_view text,
      const std::size_t at
    )
    {
      auto end = at;
      while (end < text.size() && IsOfAName(text[end])) {
        ++end;
      }
      return text.substr(at, end - at);
    }

    /**
     * One file on its way into facts.
     */
    class CppFile
    {
    public:
      CppFile(
        const std::string_view text,
        const FileId file,
        NamePool& names,
        FactShelf& facts
      )
        : lines_(text)
        , text_(lines_.Text())
        , file_(file)
        , names_(names)
        , facts_(facts)
        , reach_(file, names, facts)
      {}

      void Read()
      {
        for (std::size_t at = text_.starts_with("\xef\xbb\xbf") ? 3 : 0; at < text_.size();) {
          const auto rest = text_.substr(at);
          const char sign = rest.front();
          if (rest.starts_with("//")) {
            at = std::min(text_.find('\n', at), text_.size());
          } else if (rest.starts_with("/*")) {
            at = Behind(text_, at + 2, "*/");
          } else if (sign == '\n') {
            EndDirective();
            first_ = true;
            ++at;
          } else if (IsSpace(sign)) {
            ++at;
          } else if (first_ && (sign == '#' || rest.starts_with("%:"))) {
            at = Directive(at + (sign == '#' ? 1 : 2));
          } else if (sign == '"' || sign == '\'') {
            at = Text(at, EndOfText(text_, at));
          } else if (IsOfAName(sign)) {
            at = NameOrNumber(at);
          } else {
            const std::size_t size = rest.starts_with("::") ? 2 : 1;
            Add(at, size, TokenKind::Sign);
            at += size;
          }
        }
        EndDirective();
        LanguageModules(tokens_);
        reach_.Code(tokens_);
        KeepWords();
      }

    private:
      void Add(
        const std::size_t at,
        const std::size_t size,
        const TokenKind kind
      )
      {
        tokens_.push_back({text_.substr(at, size), lines_.LineAt(at), kind, first_});
        first_ = false;
      }

      /**
       * `at` stands behind the `#`. The rest of a line that includes nothing is read like any code.
       */
      std::size_t Directive(
        std::size_t at
      )
      {
        first_ = false;
        at = BehindSpace(text_, at);
        directive_ = NameAt(text_, at);
        behindDirective_ = tokens_.size();
        isInDirective_ = true;
        return std::ranges::contains(kIncluding, directive_)
          ? Header(at + directive_.size(), directive_ == "include_next")
          : at + directive_.size();
      }

      /**
       * What a directive says is no part of the code around it.
       */
      void EndDirective()
      {
        if (!isInDirective_) {
          return;
        }
        isInDirective_ = false;
        const auto said = std::span<const Token>(tokens_).subspan(behindDirective_);
        if (directive_ == "define" && !said.empty()) {
          Macro(said);
        } else if (directive_ == "pragma" && !said.empty()) {
          const auto* const from = said.front().text.data();
          const auto& last = said.back().text;
          reach_.Pragma({from, static_cast<std::size_t>(last.data() + last.size() - from)}, said.front().line);
        }
        tokens_.erase(tokens_.begin() + static_cast<std::ptrdiff_t>(behindDirective_), tokens_.end());
        const std::string_view way = std::ranges::contains(kIf, directive_) ? "if"
          : std::ranges::contains(kElse, directive_)                        ? "else"
          : directive_ == "endif"                                           ? "endif"
                                                                            : "";
        if (!way.empty()) {
          tokens_.push_back({way, 0, TokenKind::Branch, false});
        }
      }

      void Macro(
        const std::span<const Token> said
      )
      {
        MacroHead head{said.front().text, {}};
        auto body = said.subspan(1);
        if (!body.empty() && body.front().Is("(") && body.front().text.data() == head.name.data() + head.name.size()) {
          const auto close = std::ranges::find_if(body, [](const Token& token) {
            return token.Is(")");
          });
          head.parameters = {body.begin(), close};
          body = body.subspan(std::min(head.parameters.size() + 1, body.size()));
        }
        LanguageModules(body);
        reach_.Macro(head, body);
      }

      /**
       * Takes down the header whose name begins at `at`, and returns the place behind it.
       */
      std::size_t Header(
        std::size_t at,
        const bool isNext ///< `#include_next`: which file it is depends on the folders that the compiler searches.
      )
      {
        at = BehindSpace(text_, at);
        std::string_view path;
        const auto line = lines_.LineAt(at);
        const bool isAngled = at < text_.size() && text_[at] == '<';
        if (isAngled || (at < text_.size() && text_[at] == '"')) {
          const auto end = std::min(text_.find_first_of(isAngled ? ">\n" : "\"\n", at + 1), text_.size());
          if (end < text_.size() && text_[end] != '\n') {
            path = text_.substr(at + 1, end - at - 1);
            at = end + 1;
          }
        }
        facts_.Table<IncludeFact>().Add(file_, {names_.Keep(isNext ? "" : path), line, isAngled});
        return at;
      }

      std::size_t NameOrNumber(
        const std::size_t at
      )
      {
        if (text_[at] >= '0' && text_[at] <= '9') {
          auto end = at;
          while (end < text_.size() && (IsOfAName(text_[end]) || text_[end] == '\'')) { // 1'000'000
            ++end;
          }
          Add(at, end - at, TokenKind::Number);
          return end;
        }
        const auto name = NameAt(text_, at);
        const auto end = at + name.size();
        if (end < text_.size() && text_[end] == '"' && std::ranges::contains(kRaw, name)) {
          if (const auto close = EndOfRawText(lines_, end); close != kNowhere) {
            return Text(end, close);
          }
        }
        Add(at, name.size(), TokenKind::Name);
        Word(name, tokens_.back().line, false);
        return end;
      }

      std::size_t Text(
        std::size_t at,
        const std::size_t end
      )
      {
        Add(at, end - at, TokenKind::Text);
        while (at < end) {
          if (const auto word = NameAt(text_.substr(0, end), at); word.empty()) {
            ++at;
          } else {
            Word(word, lines_.LineAt(at), true);
            at += word.size();
          }
        }
        return end;
      }

      void Word(
        const std::string_view word,
        const int line,
        const bool text
      )
      {
        if (isInDirective_ && directive_ == "pragma") {
          return;
        }
        const auto [known, isNew] = words_.try_emplace(word, WordFact{Name{}, line, text});
        if (!isNew && known->second.text && !text) {
          known->second = {Name{}, line, false}; // it is a name too, which says more
        }
      }

      /**
       * `import x.y;`, `import <x>;`, `import "x";`, `import :z;`, `export module x;` and `module;`, each where a
       * statement begins. `import = 1;` and `import(a);` speak of something that is called so.
       */
      void LanguageModules(
        const std::span<const Token> code
      )
      {
        for (std::size_t at = 0; at < code.size(); ++at) {
          const auto& token = code[at];
          const bool isModule = token.Is("module");
          if (!isModule && !token.Is("import")) {
            continue;
          }
          const auto* const before = at == 0 ? nullptr : &code[at - 1];
          const bool isAfterWord = before != nullptr && (before->Is("export") || before->Is("@"));
          const bool isStart = before == nullptr || before->kind == TokenKind::Branch || before->Is(";") ||
            before->Is("{") || before->Is("}");
          if (!isStart && !isAfterWord && !token.first) {
            continue;
          }
          const Token none{};
          const auto& next = at + 1 < code.size() ? code[at + 1] : none;
          const bool isNamed = next.kind == TokenKind::Name || next.Is(":");
          const bool isHeader = !isModule && (next.Is("<") || next.text.starts_with('"'));
          if (isNamed || isHeader || (isModule && next.Is(";") && (isStart || isAfterWord))) {
            std::string said(isAfterWord ? before->text : "");
            said += said == "export" ? " " : "";
            said += token.text;
            for (auto word = at + 1; word < code.size() && !code[word].Is(";"); ++word) {
              said += word == at + 1 ? " " : "";
              said += code[word].text;
            }
            facts_.Table<LanguageModuleFact>().Add(file_, {names_.Keep(said), token.line});
          }
        }
      }

      void KeepWords()
      {
        std::vector<std::pair<std::string_view, WordFact>> words(words_.begin(), words_.end());
        std::ranges::sort(words, {}, [](const auto& word) {
          return std::pair(word.second.line, word.first);
        });
        auto& table = facts_.Table<WordFact>();
        for (auto& [word, fact] : words) {
          fact.word = names_.Keep(word);
          table.Add(file_, fact);
        }
      }

      JoinedLines lines_;
      std::string_view text_;
      FileId file_;
      NamePool& names_;
      FactShelf& facts_;
      OutsideReach reach_;
      std::vector<Token> tokens_; ///< Without what the directives say.
      std::string_view directive_;
      std::size_t behindDirective_ = 0; ///< Where in `tokens_` its own ones begin.
      bool isInDirective_ = false;
      bool first_ = true; ///< Whether nothing stands before on this line.
      std::unordered_map<std::string_view, WordFact> words_;
    };
  } // namespace

  bool CppReader::Reads(
    const std::string_view path
  ) const
  {
    const auto name = LastNameOf(path);
    const auto dot = name.rfind('.');
    const auto ending = name.substr(std::min(dot, name.size()));
    return std::ranges::contains(kHeaders, ending) || std::ranges::contains(kSources, ending);
  }

  void CppReader::Lay(
    FactShelf& facts
  ) const
  {
    facts.Table<IncludeFact>();
    facts.Table<WordFact>();
    facts.Table<HandLinkFact>();
    facts.Table<DefinitionFact>();
    facts.Table<TypeFact>();
    facts.Table<LanguageModuleFact>();
  }

  void CppReader::Read(
    const std::string_view text,
    const FileId file,
    NamePool& names,
    FactShelf& facts
  ) const
  {
    CppFile(text, file, names, facts).Read();
  }
} // namespace architecture_guard

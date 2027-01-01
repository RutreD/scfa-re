// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "adapters/outbound/readers/cpp/Declarations.h"

#include "adapters/outbound/readers/cpp/OutsideReach.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace architecture_guard
{
  namespace
  {
    using Tokens = std::span<const Token>;

    // What stands for a body that was read: that of a type, and any other in braces.
    constexpr std::string_view kTypeBody = "{type}";
    constexpr std::string_view kBody = "{}";

    constexpr std::array<std::string_view, 4> kTypes{"class", "struct", "union", "enum"};
    constexpr std::array<std::string_view, 5>
      kAttributes{"__attribute__", "__attribute", "__declspec", "alignas", "_Alignas"};
    // Statements that declare nothing which the linker looks for.
    constexpr std::array<std::string_view, 6>
      kNoDeclaration{"using", "typedef", "static_assert", "_Static_assert", "friend", "namespace"};
    // Neither a type nor the name that is declared.
    constexpr std::array<std::string_view, 15> kSpecifiers{
      "extern",
      "static",
      "inline",
      "constexpr",
      "consteval",
      "constinit",
      "const",
      "volatile",
      "thread_local",
      "__thread",
      "register",
      "typename",
      "export",
      "explicit",
      "virtual",
    };
    // Brackets behind one of these hold an expression, not parameters.
    constexpr std::array<std::string_view, 8>
      kWithExpression{"requires", "noexcept", "decltype", "typeof", "__typeof__", "sizeof", "throw", "explicit"};
    // What may stand between the parameters of a function and its body or end.
    constexpr std::array<std::string_view, 8>
      kBehindParameters{"const", "volatile", "noexcept", "override", "final", "try", "requires", "throw"};

    bool IsIn(
      const auto& words,
      const Token& token
    )
    {
      return token.kind == TokenKind::Name && std::ranges::contains(words, token.text);
    }

    bool Opens(
      const Token& token
    )
    {
      return token.Is("(") || token.Is("[");
    }

    bool Closes(
      const Token& token
    )
    {
      return token.Is(")") || token.Is("]");
    }

    /**
     * Behind the group of brackets that opens at `at`.
     */
    std::size_t BehindGroup(
      const Tokens tokens,
      std::size_t at
    )
    {
      for (std::size_t depth = 0; at < tokens.size(); ++at) {
        if (Opens(tokens[at])) {
          ++depth;
        } else if (Closes(tokens[at]) && --depth == 0) {
          return at + 1;
        }
      }
      return tokens.size();
    }

    /**
     * Behind the arguments of a template that open at `at`, or `at` when `<` compares there.
     */
    std::size_t BehindArguments(
      const Tokens tokens,
      const std::size_t at
    )
    {
      std::size_t depth = 0;
      for (auto place = at; place < tokens.size();) {
        if (Opens(tokens[place])) {
          place = BehindGroup(tokens, place);
          continue;
        }
        if (tokens[place].Is(";") || Closes(tokens[place])) {
          break;
        }
        if (tokens[place].Is("<")) {
          ++depth;
        } else if (tokens[place].Is(">") && !tokens[place - 1].Is("-") && --depth == 0) {
          return place + 1;
        }
        ++place;
      }
      return at;
    }

    /**
     * `=` that gives a value, not one of `==`, `<=` or `operator=`.
     */
    bool GivesValue(
      const Tokens tokens,
      const std::size_t at
    )
    {
      constexpr std::array<std::string_view, 12> kBefore{"=", "<", ">", "!", "+", "-", "*", "/", "%", "&", "|", "^"};
      const auto touches = [&](const std::size_t before) { // `T&=` is no name, `char* =` neither
        return tokens[before].text.data() + tokens[before].text.size() == tokens[before + 1].text.data();
      };
      return tokens[at].Is("=") && !(at + 1 < tokens.size() && tokens[at + 1].Is("=") && touches(at)) &&
        !(at > 0 &&
          (tokens[at - 1].Is("operator") || (std::ranges::contains(kBefore, tokens[at - 1].text) && touches(at - 1))));
    }

    /**
     * `SOME_API` in `class SOME_API X`.
     */
    bool IsNameOfAMacro(
      const Token& token
    )
    {
      return token.kind == TokenKind::Name && token.text.size() > 1 &&
        std::ranges::none_of(token.text, [](const char c) {
        return c >= 'a' && c <= 'z';
      });
    }

    /**
     * The tokens without what only decorates them: heads of templates and attributes.
     */
    void Undecorate(
      const Tokens tokens,
      std::vector<Token>& plain
    )
    {
      plain.clear();
      for (std::size_t at = 0; at < tokens.size();) {
        const bool isCall = at + 1 < tokens.size() && tokens[at + 1].Is("(");
        if (tokens[at].Is("template") && at + 1 < tokens.size() && tokens[at + 1].Is("<")) {
          const auto behind = BehindArguments(tokens, at + 1);
          at = behind == at + 1 ? tokens.size() : behind;
        } else if (tokens[at].Is("[") && at + 1 < tokens.size() && tokens[at + 1].Is("[")) {
          at = BehindGroup(tokens, at);
        } else if (isCall && (IsIn(kAttributes, tokens[at]) || IsIn(kAssembler, tokens[at]))) {
          at = BehindGroup(tokens, at + 1);
        } else {
          plain.push_back(tokens[at++]);
        }
      }
    }

    enum class End : std::uint8_t
    {
      Semicolon,
      Body,
      Cut, ///< The code or this way of the preprocessor goes no further.
    };

    class Reader
    {
    public:
      Reader(
        const MacroHead* const macro,
        OutsideReach& reach
      )
        : macro_(macro)
        , reach_(reach)
      {}

      void Read(
        const Tokens code
      )
      {
        for (std::size_t at = 0; at < code.size(); ++at) {
          if (code[at].kind == TokenKind::Branch) {
            Choose(code[at].text);
          } else {
            Take(code, at);
          }
        }
        Judge(now_.statement, End::Cut);
        // A macro that opens what another one closes: nobody sees what will stand between.
        const auto stays = std::ranges::find_if(now_.blocks, [&](const Block& block) {
          return block.kind == Kind::LanguageC || (block.kind == Kind::Namespace && IsOfStd());
        });
        if (macro_ != nullptr && stays != now_.blocks.end()) {
          reach_.Reaches(macro_->name, code.front().line, false);
        }
      }

    private:
      enum class Kind : std::uint8_t
      {
        Namespace,
        NamelessNamespace,
        LanguageC,
        LanguageCpp,
        Function,
        Value, ///< Of a type or a variable, or a body in brackets: the statement goes on behind it.
      };

      struct Block
      {
        Kind kind;
        std::string_view sign; ///< What stands for it in the statement around it.
        std::size_t pathSize;
        int depth;
        std::vector<Token> around; ///< The statement that it belongs to.
      };

      struct State
      {
        std::vector<Block> blocks;
        std::vector<Token> statement;
        std::string path; ///< The namespaces, each with `::` behind it.
        int depth = 0;    ///< Of open brackets in the statement.
      };

      void Choose(
        const std::string_view way
      )
      {
        if (way == "if") {
          before_.push_back(now_);
        } else if (way == "else" && !before_.empty()) {
          if (now_.statement.size() > before_.back().statement.size()) {
            Judge(now_.statement, End::Cut);
          }
          now_ = before_.back();
        } else if (way == "endif" && !before_.empty()) {
          before_.pop_back();
        }
      }

      bool IsInBody() const
      {
        return !now_.blocks.empty() && now_.blocks.back().kind >= Kind::Function;
      }

      bool IsOfStd() const
      {
        return now_.path.starts_with("std::");
      }

      void Take(
        const Tokens code,
        const std::size_t at
      )
      {
        const auto& token = code[at];
        TakeType(code, at);
        if (token.Is("{")) {
          Open();
        } else if (token.Is("}")) {
          Close(code, at);
        } else if (token.Is(";") && now_.depth == 0) {
          Judge(now_.statement, End::Semicolon);
          now_.statement.clear();
        } else if (IsInBody() && now_.statement.empty()) {
          if (token.Is(kExtern) || IsIn(kAttributes, token)) {
            now_.statement.push_back(token);
            now_.depth = 0;
          } else if (IsIn(kImported, token)) {
            reach_.Reaches(token.text, token.line, false);
          }
        } else if (token.Is("end") && !now_.statement.empty() && now_.statement.back().Is("@")) {
          now_.statement.clear(); // of a class of Objective-C, whose lines end without `;`
        } else {
          if (Opens(token)) {
            ++now_.depth;
          } else if (Closes(token)) {
            if (--now_.depth < 0) {
              now_.depth = 0;
              if (IsInBody()) { // the statement stood in brackets
                Judge(now_.statement, End::Cut);
                now_.statement.clear();
                return;
              }
            }
          }
          now_.statement.push_back(token);
        }
      }

      /**
       * Takes down the type that a word like `class` at `at` defines or names.
       */
      void TakeType(
        const Tokens code,
        const std::size_t at
      )
      {
        const bool isHead = code[at].Is("<") && at > 0 && (code[at - 1].Is("template") || code[at - 1].Is("]"));
        if (isHead) { // `template <class T>`, `[]<class T>`: what follows `class` is a parameter
          behindHead_ = std::max(behindHead_, BehindArguments(code, at));
        }
        const bool isOfEnum = at > 0 && code[at - 1].Is("enum"); // `enum class A`
        if (macro_ != nullptr || at < behindHead_ || isOfEnum || !IsIn(kTypes, code[at])) {
          return;
        }
        auto name = at + 1;
        while (name + 1 < code.size()) {
          const bool isCall = code[name + 1].Is("(");
          if (code[name].Is("[")) {
            name = BehindGroup(code, name);
          } else if (isCall && (IsIn(kAttributes, code[name]) || IsNameOfAMacro(code[name]))) {
            name = BehindGroup(code, name + 1);
          } else if (IsIn(kTypes, code[name])) {
            ++name;
          } else if (
            IsNameOfAMacro(code[name]) && code[name + 1].kind == TokenKind::Name && !code[name + 1].Is("final")
          ) {
            NameType(code[name], false, false); // `struct POINT a` has no macro
            ++name;
          } else {
            break;
          }
        }
        auto next = name + 1;
        while (next < code.size() && code[next].kind == TokenKind::Branch) {
          ++next;
        }
        if (next >= code.size() || code[name].kind != TokenKind::Name || code[next].Is("::") || code[next].Is("<")) {
          return; // a qualified name and a specialization speak of a type that is known there already
        }
        auto body = next;
        if (code[next].Is(":") || code[next].Is("final")) {
          while (body < code.size() && !code[body].Is("{") && !code[body].Is(";")) {
            ++body;
          }
        }
        NameType(
          code[name],
          body < code.size() && code[body].Is("{"),
          code[next].Is(";") && !(at > 0 && code[at - 1].Is("friend"))
        );
      }

      /**
       * @param declared Whether `class A;` stands there, which names a type of the place where it stands.
       */
      void NameType(
        const Token& name,
        const bool defined,
        const bool declared
      )
      {
        const bool isInNamespace = !IsInBody() && std::ranges::none_of(now_.blocks, [](const Block& block) {
          return block.kind == Kind::NamelessNamespace;
        });
        if ((defined || declared) && !isInNamespace) {
          inner_.push_back(name.text);
        } else if (defined || declared || !std::ranges::contains(inner_, name.text)) {
          reach_.Type(Spelled(name.text, false), name.line, defined);
        }
      }

      void Open()
      {
        if (IsInBody()) {
          Judge(now_.statement, End::Body);
          now_.statement.clear();
          Push(Kind::Value, kBody);
          return;
        }
        if (now_.depth > 0) {
          Push(Kind::Value, kBody);
          return;
        }
        const auto size = now_.statement.size();
        if (size >= 2 && now_.statement[size - 2].Is(kExtern) && now_.statement.back().kind == TokenKind::Text) {
          const bool isC = now_.statement.back().text == "\"C\"";
          now_.statement.clear();
          Push(isC ? Kind::LanguageC : Kind::LanguageCpp, {});
          return;
        }
        Undecorate(now_.statement, plain_);
        if (
          std::ranges::all_of(
            plain_,
            [](const Token& each) {
          return each.Is("export");
        }
          ) &&
          !plain_.empty()
        ) {
          now_.statement.clear();
          Push(Kind::LanguageCpp, {});
          return;
        }
        if (OpenNamespace()) {
          return;
        }
        std::size_t type = plain_.size();
        bool hasParameters = false;
        bool hasValue = false;
        for (std::size_t at = 0; at < plain_.size();) {
          if (Opens(plain_[at])) {
            hasParameters = hasParameters || (plain_[at].Is("(") && !(at > 0 && IsIn(kWithExpression, plain_[at - 1])));
            at = BehindGroup(plain_, at);
            continue;
          }
          hasValue = hasValue || GivesValue(plain_, at);
          if (type == plain_.size() && IsIn(kTypes, plain_[at])) {
            type = at;
          }
          ++at;
        }
        if (hasValue) {
          Push(Kind::Value, kBody);
        } else if (hasParameters) {
          Judge(now_.statement, End::Body);
          Push(Kind::Function, kBody);
        } else {
          const bool isTypeKnown = std::ranges::any_of(plain_, [](const Token& each) {
            return each.Is(kTypeBody);
          });
          Push(Kind::Value, type < plain_.size() && !isTypeKnown && !HasNameBehindType(type) ? kTypeBody : kBody);
        }
      }

      /**
       * Whether `struct X a` stands there, not `struct X` or `struct X final : Y`.
       */
      bool HasNameBehindType(
        std::size_t at
      ) const
      {
        std::size_t names = 0;
        for (++at; at < plain_.size() && !plain_[at].Is(":"); ++at) {
          if (plain_[at].Is("<")) {
            at = std::max(BehindArguments(plain_, at), at + 1) - 1;
          } else if (
            plain_[at].kind == TokenKind::Name && !plain_[at].Is("final") && !IsIn(kTypes, plain_[at]) &&
            !plain_[at - 1].Is("::")
          ) {
            ++names;
          }
        }
        return names > 1 && !std::ranges::any_of(plain_, IsNameOfAMacro);
      }

      /**
       * Takes a namespace whose name stands in `plain_`.
       */
      bool OpenNamespace()
      {
        auto at = plain_.size();
        while (at > 0 && !plain_[at - 1].Is("namespace")) {
          const auto& token = plain_[at - 1];
          if (token.kind != TokenKind::Name && !token.Is("::")) {
            return false;
          }
          --at;
        }
        if (at == 0) {
          return false;
        }
        const auto size = now_.path.size();
        const bool hasName = at < plain_.size();
        for (; at < plain_.size(); ++at) {
          if (plain_[at].kind == TokenKind::Name && !plain_[at].Is("inline")) {
            now_.path += plain_[at].text;
            now_.path += "::";
          }
        }
        now_.statement.clear();
        Push(hasName ? Kind::Namespace : Kind::NamelessNamespace, {});
        now_.blocks.back().pathSize = size;
        return true;
      }

      void Push(
        const Kind kind,
        const std::string_view sign
      )
      {
        now_.blocks.push_back({kind, sign, now_.path.size(), now_.depth, std::move(now_.statement)});
        now_.statement.clear();
        now_.depth = 0;
      }

      void Close(
        const Tokens code,
        const std::size_t at
      )
      {
        Judge(now_.statement, End::Cut);
        now_.statement.clear();
        now_.depth = 0;
        if (now_.blocks.empty()) {
          return;
        }
        auto block = std::move(now_.blocks.back());
        now_.blocks.pop_back();
        now_.path.resize(block.pathSize);
        if (block.kind < Kind::Function || IsInBody()) {
          return;
        }
        auto next = at + 1;
        while (next < code.size() && code[next].kind == TokenKind::Branch) {
          ++next;
        }
        // Behind `X::X() : a{1}` the constructor goes on.
        const bool goesOn = next < code.size() && (code[next].Is(",") || code[next].Is("{"));
        if (block.kind == Kind::Value || goesOn) {
          now_.statement = std::move(block.around);
          now_.statement.push_back({block.sign, code[at].line, TokenKind::Sign, false});
          now_.depth = block.depth;
        }
      }

      void Judge(
        const Tokens statement,
        const End end
      )
      {
        const auto isExtern = [](const Token& token) {
          return token.Is(kExtern);
        };
        auto from = std::ranges::find_if(statement, isExtern);
        if (from == statement.end()) {
          JudgeOne(statement, end, {});
          return;
        }
        // What stands before may be a macro, or the type of what is declared.
        Tokens before{statement.begin(), from};
        while (from != statement.end()) {
          const auto next = std::find_if(from + 1, statement.end(), isExtern);
          JudgeOne({from, next}, next == statement.end() ? end : End::Cut, before);
          before = {from, next};
          from = next;
        }
      }

      struct Declared
      {
        std::string name;
        std::size_t types = 0; ///< Names before it that may be its type.
        int line = 0;
        bool isFunction = false;
        bool hasArguments = false; ///< `a b(c)`, which may give a variable its value.
        bool isOperator = false;
        bool isWhole = false; ///< The name cannot go on.
        bool hasValue = false;
      };

      void JudgeOne(
        const Tokens statement,
        const End end,
        const Tokens before ///< What may be its type, too.
      )
      {
        if (statement.empty()) {
          return;
        }
        const auto imported = std::ranges::find_if(statement, [](const Token& token) {
          return IsIn(kImported, token);
        });
        Undecorate(before, plain_);
        const bool isTypeBefore = std::ranges::any_of(plain_, [](const Token& token) {
          return token.Is(kTypeBody) ||
            (token.kind == TokenKind::Name && !IsIn(kSpecifiers, token) && !IsIn(kTypes, token));
        });
        Undecorate(statement, plain_);
        const bool isExtern = !plain_.empty() && plain_.front().Is(kExtern);
        const bool isImported = imported != statement.end();
        const bool isInBody = IsInBody();
        if (isInBody && !isExtern && !isImported) {
          return;
        }
        std::size_t at = isExtern ? 1 : 0;
        bool isC = std::ranges::any_of(now_.blocks, [](const Block& block) {
          return block.kind == Kind::LanguageC;
        });
        if (isExtern && at < plain_.size() && plain_[at].kind == TokenKind::Text) {
          isC = plain_[at++].text == "\"C\"";
        }
        if (at < plain_.size() && (plain_[at].Is("template") || IsIn(kNoDeclaration, plain_[at]))) {
          return; // `extern template` speaks of a template that is known already
        }
        const Tokens rest = Tokens(plain_).subspan(at);
        const bool isType = std::ranges::any_of(rest, [](const Token& token) {
          return IsIn(kTypes, token);
        });
        const bool hasTypeBody = std::ranges::any_of(rest, [](const Token& token) {
          return token.Is(kTypeBody);
        });
        const bool isNameless = std::ranges::any_of(now_.blocks, [](const Block& block) {
          return block.kind == Kind::NamelessNamespace;
        });
        const bool isOwn = !isC && (isNameless || std::ranges::any_of(rest, [](const Token& token) {
          return token.Is("static");
        }));
        const auto& start = statement.front();
        bool isAnyFound = false;
        const auto tell = [&](const Declared& declared) {
          const bool isFound = !declared.name.empty() && !declared.isOperator && declared.types != 0;
          const bool isTypeAlone = isType && !declared.name.empty() && declared.types == 0;
          const bool isDefined = declared.hasValue || (declared.isFunction && end == End::Body) ||
            (isFound && !isExtern && !isImported && !declared.isFunction) || (isTypeAlone && hasTypeBody);
          isAnyFound = isAnyFound || isFound;
          if (isDefined && !isImported) {
            if (isFound && !isOwn && !isInBody && macro_ == nullptr) {
              reach_.Defines(Spelled(declared.name, isC), declared.line, false);
            }
            isAnyFound = true;
            return;
          }
          if (
            isFound && declared.hasArguments && !isExtern && !isImported && !isOwn && !isInBody && macro_ == nullptr
          ) {
            reach_.Defines(Spelled(declared.name, isC), declared.line, true);
          }
          const bool reaches = isExtern || isImported || (isC && declared.isFunction) || (IsOfStd() && !isInBody);
          if (!reaches || (isOwn && !isImported)) {
            isAnyFound = true;
          } else if (isFound || (isTypeAlone && !isExtern)) {
            isAnyFound = true;
            if (macro_ != nullptr) {
              reach_.Reaches(macro_->name, start.line, !IsMadeOfParameters(declared.name, rest));
            } else {
              reach_.Declares(
                Spelled(declared.name, isC), Spelled(declared.name, false), start.line, declared.isFunction
              );
            }
          } else if (declared.isOperator) {
            isAnyFound = true;
            reach_.Reaches("operator", start.line, false);
          }
        };
        FindDeclared(rest, isType, isTypeBefore, tell);
        if (!isAnyFound && (isExtern || isImported)) {
          reach_.Reaches(macro_ != nullptr ? macro_->name : isExtern ? kExtern : imported->text, start.line, false);
        }
      }

      /**
       * Whether the macro is told by each use what `name` is.
       */
      bool IsMadeOfParameters(
        const std::string_view name,
        const Tokens tokens
      ) const
      {
        const auto last = name.substr(name.rfind(':') + 1); // npos + 1 is 0
        return std::ranges::contains(macro_->parameters, last, &Token::text) ||
          std::ranges::any_of(tokens, [](const Token& token) {
          return token.Is("#");
        });
      }

      std::string Spelled(
        const std::string_view name,
        const bool isC
      ) const
      {
        if (isC) { // C knows no namespaces
          const auto last = name.rfind(':');
          return std::string(name.substr(last == std::string_view::npos ? 0 : last + 1));
        }
        return name.starts_with("::") ? std::string(name.substr(2)) : now_.path + std::string(name);
      }

      /**
       * Calls `tell` for each name that `tokens` declare, and once without a name when they declare none.
       */
      static void FindDeclared(
        const Tokens tokens,
        const bool isType,
        const bool isTypeBefore,
        const auto& tell
      )
      {
        Declared declared{.types = isTypeBefore ? 1U : 0U};
        bool isBehindType = false; // of an enum, where its type of numbers stands
        for (std::size_t at = 0; at < tokens.size();) {
          const auto& token = tokens[at];
          if (token.Is(",")) {
            tell(declared);
            declared = {.types = 1};
            ++at;
          } else if (GivesValue(tokens, at)) {
            declared.hasValue = true;
            while (at < tokens.size() && !tokens[at].Is(",")) {
              at = Opens(tokens[at]) ? BehindGroup(tokens, at) : at + 1;
            }
          } else if (token.Is(kBody)) {
            declared.hasValue = declared.hasValue || !declared.isFunction;
            ++at;
          } else if (token.Is(kTypeBody)) {
            declared.isWhole = false;
            isBehindType = false;
            ++at;
          } else if (token.Is(":") && declared.isFunction) {
            break; // of a constructor, before the members that it begins with
          } else if (token.Is(":") && isType) {
            isBehindType = true;
            ++at;
          } else if (Opens(token)) {
            const auto behind = BehindGroup(tokens, at);
            if (token.Is("(") && !declared.isWhole) {
              TakeBrackets(tokens, at, behind, declared);
            }
            at = behind;
          } else if (declared.isWhole || isBehindType) {
            ++at;
          } else if (token.Is("<") && at > 0) {
            at = std::max(BehindArguments(tokens, at), at + 1);
          } else if (token.kind == TokenKind::Name) {
            TakeName(tokens, at, declared);
            ++at;
          } else {
            ++at;
          }
        }
        tell(declared);
      }

      static void TakeName(
        const Tokens tokens,
        const std::size_t at,
        Declared& declared
      )
      {
        const auto& token = tokens[at];
        if (IsIn(kSpecifiers, token) || IsIn(kTypes, token) || declared.isOperator) {
          return;
        }
        const bool goesOn = at > 0 && tokens[at - 1].Is("::");
        const bool isGlobal = goesOn && (at < 2 || (tokens[at - 2].kind != TokenKind::Name && !tokens[at - 2].Is(">")));
        if (goesOn && !isGlobal) {
          declared.name += "::";
        } else {
          declared.types += declared.name.empty() ? 0 : 1;
          declared.name = isGlobal ? "::" : "";
        }
        declared.name += token.text;
        declared.line = token.line;
        declared.isOperator = token.Is("operator");
      }

      /**
       * What brackets behind a name or a type say of what is declared.
       */
      static void TakeBrackets(
        const Tokens tokens,
        const std::size_t open,
        const std::size_t behind,
        Declared& declared
      )
      {
        if (open > 0 && IsIn(kWithExpression, tokens[open - 1])) {
          if (
            !tokens[open - 1].Is("decltype") && !tokens[open - 1].Is("typeof") && !tokens[open - 1].Is("__typeof__")
          ) {
            declared.name.clear();
          }
          return;
        }
        const bool isCalledOrIndexed = behind < tokens.size() && Opens(tokens[behind]);
        auto star = open + 1;
        while (
          star < behind && (tokens[star].kind == TokenKind::Name || tokens[star].Is("::")) // how it is called, or whose
        ) {
          ++star;
        }
        if (
          isCalledOrIndexed && star < behind && (tokens[star].Is("*") || tokens[star].Is("&") || tokens[star].Is("^"))
        ) {
          Declared inner;
          for (auto at = star; at < behind && !Opens(tokens[at]); ++at) {
            if (tokens[at].kind == TokenKind::Name) {
              TakeName(tokens, at, inner);
            }
          }
          if (!inner.name.empty()) {
            auto end = star;
            while (end < behind && !Opens(tokens[end]) && !Closes(tokens[end])) {
              ++end;
            }
            declared.types += 1;
            declared.name = inner.name;
            declared.line = inner.line;
            declared.isFunction = end < behind && tokens[end].Is("(");
            declared.isWhole = true;
          }
          return;
        }
        const bool isMacro = declared.types == 0 && !declared.isOperator && behind < tokens.size() &&
          tokens[behind].kind == TokenKind::Name && !IsIn(kBehindParameters, tokens[behind]);
        if (isMacro) {
          declared = {};
          return;
        }
        // No parameter begins with a number or a text, so these brackets give a variable its value.
        for (auto at = open + 1; at < behind; at = Opens(tokens[at]) ? BehindGroup(tokens, at) : at + 1) {
          const bool begins = at == open + 1 || tokens[at - 1].Is(",");
          declared.hasValue = declared.hasValue ||
            (begins && (tokens[at].kind == TokenKind::Number || tokens[at].kind == TokenKind::Text));
        }
        declared.isFunction = !declared.hasValue;
        declared.hasArguments = behind > open + 2;
        declared.isWhole = true;
      }

      const MacroHead* macro_; ///< Or null.
      OutsideReach& reach_;
      State now_;
      std::vector<State> before_; ///< At each `#if` that is open.
      std::vector<Token> plain_;
      std::size_t behindHead_ = 0;          ///< Of the template that was met last.
      std::vector<std::string_view> inner_; ///< Types inside of others, of functions and of nameless namespaces.
    };
  } // namespace

  void ReadDeclarations(
    const std::span<const Token> code,
    const MacroHead* const macro,
    OutsideReach& reach
  )
  {
    if (!code.empty()) {
      Reader(macro, reach).Read(code);
    }
  }
} // namespace architecture_guard

// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
//
// What the architecture tests of the launch commands and of the caches have in common.
#pragma once

#include "../CppText.h"
#include "online/Json.h"
#include "platform/PlatformDefines.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <map>
#include <random>
#include <regex>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

/**
 * A rule reads the texts of the checkout's files and lists what breaks it. No test here writes a file or starts a
 * program that writes one.
 *
 * Each rule has two tests: on the files as they are, and on a copy in memory with a defect planted in it. The second
 * shows that the rule still finds what it is there for.
 *
 * To add one: something that has to stay is a row of a Need table, two steps that have to keep their order are a row of
 * an Order table, and something that nobody may write is a row of a Never table. The defects of the rows are planted by
 * the test beside the table. Anything else is a function like the ones in the .cpp files.
 */
namespace rules
{
  /**
   * A place that breaks a rule, told so that somebody who never saw the rule can go on.
   */
  struct Breach
  {
    std::string file;
    int line = 0;
    std::string what;
    std::string why;
    std::string todo;
  };
  using Breaches = std::vector<Breach>;

  /**
   * The texts by their path from the root of the checkout, without the CR that git adds on Windows.
   */
  using Texts = std::map<std::string, std::string>;
  using Rule = std::function<Breaches(const Texts&)>;

  inline const std::filesystem::path kSource = SCFA_SOURCE_DIR;

  /**
   * A folder for the files of a program that a test starts, outside the checkout. It belongs to this process alone, as
   * the tests of two checkouts may run at the same moment, and goes when the process ends.
   */
  inline std::filesystem::path WorkFolder(
    const std::string& name
  )
  {
    struct Folder
    {
      std::filesystem::path path;

      Folder()
      {
        std::random_device random;
        do {
          path = std::filesystem::path(testing::TempDir()) / ("scfa-launch-tests-" + std::to_string(random()));
        } while (!std::filesystem::create_directory(path));
      }

      ~Folder()
      {
        std::error_code ignored;
        std::filesystem::remove_all(path, ignored);
      }

      Folder(const Folder&) = delete;
      Folder& operator=(const Folder&) = delete;
    };
    static const Folder folder;
    return folder.path / name;
  }

  /**
   * Adds the files of `part`, a file or a folder, whose path from the root matches `which`.
   */
  inline void Read(
    Texts& texts,
    const std::string& part,
    const std::regex& which = std::regex(".*")
  )
  {
    namespace fs = std::filesystem;
    const auto add = [&](const fs::path& file) {
      const std::string name = file.lexically_relative(kSource).generic_string();
      if (std::regex_match(name, which)) {
        std::ifstream in(file, std::ios::binary);
        std::string text{std::istreambuf_iterator<char>(in), {}};
        std::erase(text, '\r');
        texts[name] = std::move(text);
      }
    };
    if (fs::is_regular_file(kSource / part)) {
      add(kSource / part);
      return;
    }
    for (const auto& file : fs::recursive_directory_iterator(kSource / part)) {
      if (file.is_regular_file()) {
        add(file.path());
      }
    }
  }

  /**
   * The files that decide how the engine is built and how its commands work, read once.
   */
  inline const Texts& Checkout()
  {
    static const Texts texts = [] {
      Texts all;
      for (const char* const part :
           {"cmake",
            "launch",
            "scfa",
            "scfa.cmd",
            ".github/workflows",
            ".github/actions",
            "android/app/build.gradle.kts",
            "tools/linux/Dockerfile",
            "CMakeLists.txt",
            "src/CMakeLists.txt",
            "CMakePresets.json",
            "README.md",
            "CONTRIBUTING.md",
            "docs/development/COMMANDS.md",
            "docs/reference/COMMAND-REFERENCE.md",
            "docs/development/TOOLCHAINS.md",
            ".gitattributes",
            ".gitignore",
            ".shellcheckrc",
            "ruff.toml",
            ".github/zizmor.yml",
            ".github/scripts/pr-labels.js",
            ".github/scripts/pr-sim-impact.js",
            "tools/release/Release.cmake",
            "tools/fa-lua/Refresh.cmake",
            "tools/coverage/Report.cmake",
            "tools/release/linux/scfa-launch",
            "tools/release/windows/scfa-launch.cmake"}) {
        Read(
          all,
          part,
          std::regex(
            R"((launch/.*|scfa(\.cmd)?|.*(\.(cmake|sh|txt|json|md|ya?ml|js|kts|py|toml|ps1|psd1)|/Dockerfile|/scfa-launch|\.gitattributes|\.gitignore|\.shellcheckrc)))"
          )
        );
      }
      Read(all, "tests", std::regex(R"(.*CMakeLists\.txt)"));
      for (const char* const part : {"tools", "scripts"}) {
        Read(all, part, std::regex(R"(.*\.(sh|ps1))"));
      }
      for (const auto& file : std::filesystem::directory_iterator(kSource)) {
        if (file.is_regular_file()) { // what somebody can start in the root with a double-click
          Read(all, file.path().filename().string(), std::regex(R"(.*\.(bat|cmd|command|ps1|sh))"));
        }
      }
      return all;
    }();
    return texts;
  }

  /**
   * The lines of a text, with their numbers.
   */
  inline std::vector<std::pair<int, std::string>> Lines(
    const std::string& text
  )
  {
    std::vector<std::pair<int, std::string>> lines;
    std::istringstream stream(text);
    for (std::string line; std::getline(stream, line);) {
      lines.emplace_back(static_cast<int>(lines.size()) + 1, line);
    }
    return lines;
  }

  /**
   * The number of the line at `at`.
   */
  inline int LineAt(
    const std::string& text,
    const std::size_t at
  )
  {
    return static_cast<int>(
             std::count(text.begin(), text.begin() + static_cast<long>(std::min(at, text.size())), '\n')
           ) +
      1;
  }

  // ---- C++ texts: tokens, the bodies they span, and the definitions behind a name ----
  // Used by ThreadRules.cpp (the thread rules, issue #959); kept here with the other readers.

  struct Token
  {
    std::string text;
    int line = 0;
  };

  /**
   * The names and signs of a C++ text without comments, literals and lines of the preprocessor.
   */
  inline std::vector<Token> Tokens(
    const std::string& text
  )
  {
    std::vector<Token> tokens;
    cpp_text::Reader reader(text);
    while (const auto piece = reader.Next()) {
      if (!piece->directive && (piece->kind == cpp_text::Kind::Name || piece->kind == cpp_text::Kind::Sign)) {
        tokens.push_back({std::string(piece->whole), piece->line});
      }
    }
    return tokens;
  }

  using FileTokens = std::map<std::string, std::vector<Token>>;

  struct BodyRange
  {
    std::string file;
    std::size_t begin = 0; ///< the `{`
    std::size_t end = 0;   ///< its `}`
    bool found = false;
  };

  inline bool IsWord(
    const std::string& text
  )
  {
    return !text.empty() && (std::isalpha(static_cast<unsigned char>(text[0])) != 0 || text[0] == '_');
  }

  inline std::size_t MatchPair(
    const std::vector<Token>& tokens,
    const std::size_t open,
    const char* opens,
    const char* closes
  )
  {
    int depth = 0;
    for (std::size_t at = open; at < tokens.size(); ++at) {
      if (tokens[at].text == opens)
        ++depth;
      else if (tokens[at].text == closes && --depth == 0)
        return at;
    }
    return tokens.size();
  }

  /**
   * The tokens `begin`..`end` as the sources write them: tight around `::`, `.`, `->`, `(`, `,`, `;`, `<`, `[`.
   */
  inline std::string SpanText(
    const std::vector<Token>& tokens,
    const std::size_t begin,
    const std::size_t end
  )
  {
    std::string text;
    const auto tightBefore =
      [](const std::string& token, const std::string& prev, const std::string& prev2, const std::string& next) {
      const bool punct = token == ":" || token == "." || token == "(" || token == "," || token == ";" || token == "<" ||
        token == ")" || token == "[" || token == "]" || token == ">";
      const bool afterOpen = prev == ":" || prev == "." || prev == "(" || prev == "<" || prev == "[";
      const bool arrow =
        (token == "-" && next == ">") || (prev == "-" && token == ">") || (prev == ">" && prev2 == "-");
      return (punct || afterOpen || arrow) && !(token == ":" && prev == "=");
    };
    for (std::size_t at = begin; at < end && at < tokens.size(); ++at) {
      const std::string prev = at > begin ? tokens[at - 1].text : "";
      const std::string prev2 = at > begin + 1 ? tokens[at - 2].text : "";
      const std::string next = at + 1 < tokens.size() ? tokens[at + 1].text : "";
      if (at != begin && !tightBefore(tokens[at].text, prev, prev2, next))
        text += ' ';
      text += tokens[at].text;
    }
    return text;
  }

  /**
   * The body of the definition of `name`, in `preferred` first, then in any other file.
   */
  inline BodyRange FindDefinition(
    const FileTokens& all,
    const std::string& name,
    const std::string& preferred
  )
  {
    std::vector<std::string> order{preferred};
    for (const auto& [file, tokens] : all) {
      (void)tokens;
      if (file != preferred)
        order.push_back(file);
    }
    for (const std::string& file : order) {
      const auto& tokens = all.at(file);
      for (std::size_t at = 0; at + 1 < tokens.size(); ++at) {
        if (tokens[at].text != name || tokens[at + 1].text != "(")
          continue;
        const std::string prev = at == 0 ? "" : tokens[at - 1].text;
        const bool arrow = prev == ">" && at >= 2 && tokens[at - 2].text == "-";
        if (
          prev == "." || prev == "=" || prev == "(" || prev == "," || prev == "return" || prev == "!" || prev == "?" ||
          arrow || (prev == ":" && !(at >= 2 && tokens[at - 2].text == ":"))
        )
          continue;
        std::size_t body = MatchPair(tokens, at + 1, "(", ")") + 1;
        while (body < tokens.size() && tokens[body].text != "{" && tokens[body].text != ";" && tokens[body].text != "=")
          ++body;
        if (body < tokens.size() && tokens[body].text == "{")
          return {file, body, MatchPair(tokens, body, "{", "}"), true};
      }
    }
    return {};
  }

  /**
   * The body of the lambda whose `[` stands at `at`.
   */
  inline BodyRange LambdaBody(
    const FileTokens& all,
    const std::string& file,
    const std::size_t at
  )
  {
    const auto& tokens = all.at(file);
    std::size_t cursor = MatchPair(tokens, at, "[", "]") + 1;
    if (cursor < tokens.size() && tokens[cursor].text == "(")
      cursor = MatchPair(tokens, cursor, "(", ")") + 1;
    while (cursor < tokens.size() && tokens[cursor].text != "{" && tokens[cursor].text != ";")
      ++cursor;
    if (cursor >= tokens.size() || tokens[cursor].text != "{")
      return {};
    return {file, cursor, MatchPair(tokens, cursor, "{", "}"), true};
  }

  /**
   * The last name of the qualified name at `at`, and where it stands.
   */
  inline std::pair<std::string, std::size_t> QualifiedName(
    const std::vector<Token>& tokens,
    std::size_t at
  )
  {
    if (at < tokens.size() && tokens[at].text == "&")
      ++at;
    while (at + 2 < tokens.size() && tokens[at + 1].text == ":" && tokens[at + 2].text == ":")
      at += 2;
    return {at < tokens.size() ? tokens[at].text : "", at};
  }

  /**
   * The body of the callable at `arg`: a lambda, a named function, one held in a variable, or one a factory returns.
   */
  inline BodyRange ResolveCallable(
    const FileTokens& all,
    const std::string& file,
    const std::size_t arg
  )
  {
    const auto& tokens = all.at(file);
    if (arg >= tokens.size())
      return {};
    if (tokens[arg].text == "[")
      return LambdaBody(all, file, arg);
    const auto [name, nameAt] = QualifiedName(tokens, arg);
    if (!IsWord(name))
      return {};
    if (nameAt + 1 < tokens.size() && tokens[nameAt + 1].text == "(") {
      const BodyRange made = FindDefinition(all, name, file);
      if (!made.found)
        return {};
      const auto& madeTokens = all.at(made.file);
      for (std::size_t at = made.begin; at + 1 < made.end && at + 1 < madeTokens.size(); ++at) {
        if (madeTokens[at].text == "return" && madeTokens[at + 1].text == "[")
          return LambdaBody(all, made.file, at + 1);
      }
      return {};
    }
    if (const BodyRange named = FindDefinition(all, name, file); named.found)
      return named;
    for (std::size_t at = 0; at + 2 < tokens.size(); ++at) {
      if (tokens[at].text != name || tokens[at + 1].text != "=")
        continue;
      if (tokens[at + 2].text == "[")
        return LambdaBody(all, file, at + 2);
      const auto [alias, aliasAt] = QualifiedName(tokens, at + 2);
      (void)aliasAt;
      if (IsWord(alias)) {
        if (const BodyRange named = FindDefinition(all, alias, file); named.found)
          return named;
      }
    }
    return {};
  }

  /**
   * The names of the vectors and arrays of threads in src, whose `emplace_back` starts a thread.
   */
  inline std::set<std::string> ThreadContainers(
    const FileTokens& all
  )
  {
    std::set<std::string> containers;
    for (const auto& [file, tokens] : all) {
      (void)file;
      for (std::size_t at = 0; at + 6 < tokens.size(); ++at) {
        const bool container = (tokens[at].text == "vector" || tokens[at].text == "array") &&
          tokens[at + 1].text == "<" && tokens[at + 2].text == "std" && tokens[at + 3].text == ":" &&
          tokens[at + 4].text == ":" && (tokens[at + 5].text == "thread" || tokens[at + 5].text == "jthread");
        if (!container)
          continue;
        std::size_t name = at + 6;
        while (name < tokens.size() && tokens[name].text != ">")
          ++name;
        for (++name; name < tokens.size() && tokens[name].text != ";" && tokens[name].text != "="; ++name) {
          if (IsWord(tokens[name].text) && tokens[name].text != "const" && tokens[name].text != "static") {
            containers.insert(tokens[name].text);
            break;
          }
        }
      }
    }
    return containers;
  }

  /**
   * The token ranges of the arguments of the call whose `(` stands at `openParen`.
   */
  inline std::vector<std::pair<std::size_t, std::size_t>> ArgRanges(
    const std::vector<Token>& tokens,
    const std::size_t openParen
  )
  {
    std::vector<std::pair<std::size_t, std::size_t>> ranges;
    int depth = 1;
    std::size_t begin = openParen + 1;
    for (std::size_t at = openParen + 1; at < tokens.size(); ++at) {
      if (tokens[at].text == "(")
        ++depth;
      else if (tokens[at].text == ")") {
        if (--depth == 0) {
          ranges.emplace_back(begin, at);
          break;
        }
      } else if (depth == 1 && tokens[at].text == ",") {
        ranges.emplace_back(begin, at);
        begin = at + 1;
      }
    }
    return ranges;
  }

  /**
   * `text` as tokens: word runs and single signs, as `Tokens` reads them.
   */
  inline std::vector<std::string> NeedleTokens(
    const std::string& text
  )
  {
    std::vector<std::string> needle;
    for (std::size_t at = 0; at < text.size();) {
      const unsigned char letter = static_cast<unsigned char>(text[at]);
      if (std::isspace(letter) != 0) {
        ++at;
        continue;
      }
      if (std::isalnum(letter) != 0 || text[at] == '_') {
        std::size_t end = at + 1;
        while (end < text.size() && (std::isalnum(static_cast<unsigned char>(text[end])) != 0 || text[end] == '_'))
          ++end;
        needle.push_back(text.substr(at, end - at));
        at = end;
      } else
        needle.push_back(text.substr(at++, 1));
    }
    return needle;
  }

  struct StartSite
  {
    int line = 0;
    std::size_t token = 0; ///< the first token of the start
    std::size_t openParen = 0;
    std::string snippet;
    BodyRange body;
  };

  /**
   * Every thread start in one file, in the order it stands there. Token rule only: reachability is
   * not judged, so a start inside `if (false)` is counted like any other and a placement call there
   * counts as asked for. A declaration of a function that returns a thread starts nothing.
   * Not seen: a start in a constructor's initializer list, `std::optional<std::thread>::emplace`, and `emplace_back`
   * through a pointer or on another container than a vector or an array. The engine has none of these today.
   */
  inline std::vector<StartSite> StartsIn(
    const FileTokens& all,
    const std::string& file,
    const std::set<std::string>& containers
  )
  {
    const auto& tokens = all.at(file);
    const auto textAt = [&](const std::size_t at) -> const std::string& {
      static const std::string empty;
      return at < tokens.size() ? tokens[at].text : empty;
    };
    std::set<std::string> aliases; // `using T = std::thread;`, whose starts read `T(fn)` or `T name(fn)`
    for (std::size_t at = 0; at + 6 < tokens.size(); ++at) {
      if (
        tokens[at].text == "using" && IsWord(tokens[at + 1].text) && tokens[at + 2].text == "=" &&
        tokens[at + 3].text == "std" && tokens[at + 4].text == ":" && tokens[at + 5].text == ":" &&
        (tokens[at + 6].text == "thread" || tokens[at + 6].text == "jthread")
      ) {
        aliases.insert(tokens[at + 1].text);
      }
    }
    std::vector<StartSite> starts;
    for (std::size_t at = 0; at < tokens.size(); ++at) {
      const std::string& here = textAt(at);
      bool isStart = false;
      std::size_t openParen = 0;
      std::size_t arg = 0;
      int routine = -1;
      const bool scoped = (here == "std" || here == "fa") && textAt(at + 1) == ":" && textAt(at + 2) == ":" &&
        (textAt(at + 3) == "thread" || textAt(at + 3) == "jthread" || textAt(at + 3) == "async");
      const bool made = here == "std" && textAt(at + 1) == ":" && textAt(at + 2) == ":" &&
        (textAt(at + 3) == "make_unique" || textAt(at + 3) == "make_shared") && textAt(at + 4) == "<" &&
        (textAt(at + 5) == "std" || textAt(at + 5) == "fa") && textAt(at + 6) == ":" && textAt(at + 7) == ":" &&
        (textAt(at + 8) == "thread" || textAt(at + 8) == "jthread") && textAt(at + 9) == ">" &&
        textAt(at + 10) == "("; // `std::make_unique<std::thread>(fn)` starts one too
      if (made) {
        openParen = at + 10;
        arg = at + 11;
        isStart = true;
      } else if (scoped) {
        if (textAt(at + 4) == "(") {
          openParen = at + 4;
          arg = at + 5;
          isStart = true;
          if (textAt(at + 3) == "async") { // the callable is the `[...]` argument, behind the launch policy
            int depth = 1;
            for (std::size_t atArg = arg; atArg < tokens.size(); ++atArg) {
              if (tokens[atArg].text == "(")
                ++depth;
              else if (tokens[atArg].text == ")") {
                if (--depth == 0)
                  break;
              } else if (depth == 1 && tokens[atArg].text == "[") {
                arg = atArg;
                break;
              }
            }
          }
        } else if (textAt(at + 4) == "{") { // `std::thread{fn}`
          openParen = at + 4;
          arg = at + 5;
          isStart = true;
        } else if (
          textAt(at + 3) != "async" && IsWord(textAt(at + 4)) && (textAt(at + 5) == "(" || textAt(at + 5) == "{") &&
          textAt(at + 6) != ")"
        ) { // `std::thread name(fn)` or `std::thread name{fn}` (and `fa::thread` likewise);
          // `std::thread MakeWorker();` is a declaration: empty parens start nothing
          openParen = at + 5;
          arg = at + 6;
          isStart = true;
        }
      } else if (
        (here == "pthread_create" || here == "__real_pthread_create") && textAt(at + 1) == "(" &&
        (at == 0 || tokens[at - 1].text != "int")
      ) {
        openParen = at + 1;
        routine = 2;
        isStart = true;
      } else if ((here == "CreateThread" || here == "_beginthreadex") && textAt(at + 1) == "(") {
        openParen = at + 1;
        routine = 2;
        isStart = true;
      } else if (here == "SDL_CreateThread" && textAt(at + 1) == "(") {
        openParen = at + 1;
        routine = 1;
        isStart = true;
      } else if (aliases.contains(here)) {
        if (textAt(at + 1) == "(" || textAt(at + 1) == "{") {
          openParen = at + 1;
          arg = at + 2;
          isStart = true;
        } else if (
          IsWord(textAt(at + 1)) && (textAt(at + 2) == "(" || textAt(at + 2) == "{") && textAt(at + 3) != ")"
        ) {
          openParen = at + 2;
          arg = at + 3;
          isStart = true;
        }
      } else if (here == "emplace_back" && at > 0 && tokens[at - 1].text == "." && textAt(at + 1) == "(") {
        // The receiver's last word, over a chain: `threads.`, `threads[0].`, `(*threads).`, `a.threads.`.
        std::string receiver;
        std::size_t back = at - 1;
        bool found = false;
        while (back > 0 && !found) {
          --back;
          const std::string& before = tokens[back].text;
          if (before == "]" || before == ")") {
            const std::string& closing = before;
            const char* opening = closing == "]" ? "[" : "(";
            const std::size_t closedAt = back;
            int depth = 0;
            std::size_t openAt = back;
            for (;;) {
              if (tokens[back].text == closing)
                ++depth;
              else if (tokens[back].text == opening && --depth == 0) {
                openAt = back;
                break;
              }
              if (back == 0)
                break;
              --back;
            }
            if (
              closing == ")" && openAt + 1 < closedAt &&
              (tokens[openAt + 1].text == "*" || tokens[openAt + 1].text == "&")
            ) {
              for (std::size_t inside = openAt + 1; inside < closedAt; ++inside) {
                if (IsWord(tokens[inside].text))
                  receiver = tokens[inside].text;
              }
              found = !receiver.empty();
            }
            back = openAt;
          } else if (before == "." || before == ":") {
            continue;
          } else if (IsWord(before)) {
            receiver = before;
            found = true;
          } else {
            break;
          }
        }
        if (containers.contains(receiver)) {
          openParen = at + 1;
          arg = at + 2;
          isStart = true;
        }
      }
      if (!isStart)
        continue;
      StartSite start;
      start.line = tokens[at].line;
      start.token = at;
      start.openParen = openParen;
      std::size_t begin = at; // of the statement, however the formatter breaks its lines
      while (begin > 0 && tokens[begin - 1].text != ";" && tokens[begin - 1].text != "{" &&
             tokens[begin - 1].text != "}")
        --begin;
      start.snippet = SpanText(tokens, begin, openParen + 1);
      if (routine >= 0) {
        const auto ranges = ArgRanges(tokens, openParen);
        if (static_cast<std::size_t>(routine) < ranges.size()) {
          const auto [begin, end] = ranges[static_cast<std::size_t>(routine)];
          if (begin < end && tokens[begin].text == "[")
            start.body = LambdaBody(all, file, begin);
          else {
            std::string name;
            for (std::size_t inArg = begin; inArg < end; ++inArg)
              if (IsWord(tokens[inArg].text))
                name = tokens[inArg].text;
            if (!name.empty())
              start.body = FindDefinition(all, name, file);
          }
        }
      } else
        start.body = ResolveCallable(all, file, arg);
      starts.push_back(std::move(start));
    }
    return starts;
  }

  /**
   * The line where the token sequence of `needle` stands in `body` at its start: in its first 200 tokens, before its
   * first loop, or `anywhere` in it. 0 when it does not.
   */
  inline int AskedInBody(
    const FileTokens& all,
    const BodyRange& body,
    const std::vector<std::string>& needle,
    const bool anywhere = false
  )
  {
    if (!body.found || needle.empty())
      return 0;
    const auto& tokens = all.at(body.file);
    std::size_t loop = body.end;
    for (std::size_t at = body.begin; at < body.end && at < body.begin + 400; ++at) {
      if (tokens[at].text == "for" || tokens[at].text == "while") {
        loop = at;
        break;
      }
    }
    for (std::size_t at = body.begin; at + needle.size() <= body.end && at + needle.size() <= tokens.size(); ++at) {
      if (!anywhere && (at - body.begin > 200 || at >= loop))
        break;
      bool matches = true;
      for (std::size_t part = 0; part < needle.size(); ++part)
        matches &= tokens[at + part].text == needle[part];
      if (matches)
        return tokens[at].line;
    }
    return 0;
  }

  /**
   * The function that `body` calls first, within its first 40 tokens.
   */
  inline BodyRange FirstCalled(
    const FileTokens& all,
    const BodyRange& body
  )
  {
    if (!body.found)
      return {};
    static const std::set<std::string> keywords = {
      "for",
      "while",
      "if",
      "switch",
      "return",
      "catch",
      "sizeof",
      "static_cast",
      "reinterpret_cast",
      "const_cast",
      "new",
      "delete",
      "throw"
    };
    const auto& tokens = all.at(body.file);
    for (std::size_t at = body.begin + 1; at < body.end && at < body.begin + 40 && at + 1 < tokens.size(); ++at) {
      if (IsWord(tokens[at].text) && !keywords.contains(tokens[at].text) && tokens[at + 1].text == "(") {
        return FindDefinition(all, tokens[at].text, body.file);
      }
    }
    return {};
  }

  /**
   * Where a call stands; the line is 0 when it stands nowhere.
   */
  struct CallSite
  {
    std::string file;
    int line = 0;
  };

  /**
   * Where `needle` is asked for at the start of `body`, following one call the body begins with.
   */
  inline CallSite AskedAtStart(
    const FileTokens& all,
    const BodyRange& body,
    const std::string& needleText
  )
  {
    const std::vector<std::string> needle = NeedleTokens(needleText);
    if (const int line = AskedInBody(all, body, needle); line != 0)
      return {body.file, line};
    const BodyRange followed = FirstCalled(all, body);
    return {followed.file, AskedInBody(all, followed, needle)};
  }

  constexpr unsigned kWindows = 1;
  constexpr unsigned kEverySystem = 15; ///< Windows, Linux, macOS, Android

  /**
   * The value of a condition of the preprocessor on one system: false, true, or open when another name decides.
   */
  class Condition
  {
  public:
    enum Value
    {
      False,
      Open,
      True
    };

    /**
     * `system` is one bit of kEverySystem; the macros have the values that src/platform/PlatformDefines.h gives them.
     */
    static Value On(
      const unsigned system,
      const std::string& text
    )
    {
      static const std::map<std::string, unsigned> systems = {
        {"SCFA_PLATFORM_WINDOWS", kWindows},
        {"SCFA_PLATFORM_LINUX", 2 | 8}, // Android's compiler defines __linux__ too
        {"SCFA_PLATFORM_MACOS", 4},
        {"SCFA_PLATFORM_ANDROID", 8},
        {"SCFA_PLATFORM_POSIX", 14}
      };
      Condition condition;
      condition.mWords = NeedleTokens(text.substr(0, text.find("//")));
      for (std::string& word : condition.mWords)
        if (const auto known = systems.find(word); known != systems.end())
          word = (known->second & system) != 0 ? "1" : "0";
      const Value value = condition.Any();
      return condition.mAt == condition.mWords.size() ? value : Open; // words left over: another kind of condition
    }

  private:
    bool Take(
      const char* const word
    )
    {
      const bool here = mAt < mWords.size() && mWords[mAt] == word;
      mAt += here ? 1 : 0;
      return here;
    }

    Value Any()
    {
      Value value = All();
      while (Take("|")) {
        Take("|");
        value = std::max(value, All());
      }
      return value;
    }

    Value All()
    {
      Value value = One();
      while (Take("&")) {
        Take("&");
        value = std::min(value, One());
      }
      return value;
    }

    Value One()
    {
      if (Take("!"))
        return static_cast<Value>(True - One());
      if (Take("(")) {
        const Value value = Any();
        Take(")");
        return value;
      }
      if (Take("1"))
        return True;
      if (Take("0"))
        return False;
      ++mAt; // another name, or what this does not read
      return Open;
    }

    std::vector<std::string> mWords;
    std::size_t mAt = 0;
  };

  /**
   * The systems that compile `line` of `text`, as far as the macros of the systems decide it. Where another name
   * decides, a line counts as compiled, so a call behind such a name is taken for one that is made.
   */
  inline unsigned SystemsOf(
    const std::string& text,
    const int line
  )
  {
    static const std::regex directive(R"(^\s*#\s*(if|ifdef|ifndef|elif|else|endif)\b(.*)$)");
    unsigned compiled = kEverySystem;
    for (const unsigned system : {1U, 2U, 4U, 8U}) {
      struct Part
      {
        bool here;
        bool taken; ///< a part before was compiled for certain
      };
      std::vector<Part> parts;
      for (const auto& [number, content] : Lines(text)) {
        std::smatch found;
        if (number >= line)
          break;
        if (!std::regex_match(content, found, directive))
          continue;
        const std::string word = found[1];
        if (word == "endif") {
          if (!parts.empty())
            parts.pop_back();
          continue;
        }
        const auto value = word == "else" ? Condition::True
          : word.ends_with("def")         ? Condition::Open
                                          : Condition::On(system, found[2]);
        if (word.starts_with("if"))
          parts.push_back({false, false});
        if (parts.empty())
          continue;
        Part& part = parts.back();
        part.here = !part.taken && value != Condition::False;
        part.taken = part.taken || value == Condition::True;
      }
      if (!std::ranges::all_of(parts, &Part::here))
        compiled &= ~system;
    }
    return compiled;
  }

  /**
   * How many arguments the call whose `(` stands at `openParen` has, at its top level.
   */
  inline std::size_t ArgCount(
    const std::vector<Token>& tokens,
    const std::size_t openParen
  )
  {
    const std::size_t close = MatchPair(tokens, openParen, "(", ")");
    int round = 0, brace = 0, bracket = 0;
    std::size_t commas = 0;
    bool any = false;
    for (std::size_t at = openParen + 1; at < close && at < tokens.size(); ++at) {
      any = true;
      if (tokens[at].text == "(")
        ++round;
      else if (tokens[at].text == ")")
        --round;
      else if (tokens[at].text == "{")
        ++brace;
      else if (tokens[at].text == "}")
        --brace;
      else if (tokens[at].text == "[")
        ++bracket;
      else if (tokens[at].text == "]")
        --bracket;
      else if (tokens[at].text == "," && round == 0 && brace == 0 && bracket == 0)
        ++commas;
    }
    return any ? commas + 1 : 0;
  }

  // ---- Commands ----

  struct Word
  {
    std::string text; ///< without the quotes around it
    std::size_t begin = 0;
    std::size_t end = 0;
  };

  /**
   * One command of a CMake file, or a whole shell script as the command `sh`.
   */
  struct Command
  {
    std::string file;
    std::string name;     ///< in lower case, as CMake sees it
    std::string function; ///< the function or macro around it, or ""
    int line = 0;
    std::size_t begin = 0;
    std::size_t end = 0;
    std::vector<Word> words;

    [[nodiscard]] bool Has(
      const std::regex& pattern
    ) const
    {
      return std::ranges::any_of(words, [&](const Word& word) {
        return std::regex_search(word.text, pattern);
      });
    }
    [[nodiscard]] std::string At(
      const std::size_t index
    ) const
    {
      return index < words.size() ? words[index].text : "";
    }
  };
  using Commands = std::vector<Command>;

  /**
   * The commands of a CMake file. Comments, spaces, line breaks and quotes make no difference.
   */
  inline Commands ReadCMake(
    const std::string& file,
    const std::string& text
  )
  {
    Commands commands;
    std::string function;
    std::size_t at = 0;
    const std::size_t size = text.size();
    const auto bracket = [&](const std::size_t open) -> std::size_t { // the end of [==[ ... ]==], or 0
      std::size_t equals = open + 1;
      while (equals < size && text[equals] == '=') {
        ++equals;
      }
      if (equals >= size || text[equals] != '[') {
        return 0;
      }
      const std::string close = "]" + std::string(equals - open - 1, '=') + "]";
      const std::size_t end = text.find(close, equals);
      return end == std::string::npos ? size : end + close.size();
    };
    const auto skip = [&] { // spaces and comments
      while (at < size) {
        if (std::isspace(static_cast<unsigned char>(text[at])) != 0) {
          ++at;
        } else if (text[at] == '#') {
          const std::size_t end = at + 1 < size && text[at + 1] == '[' ? bracket(at + 1) : 0;
          at = end != 0 ? end : std::min(text.find('\n', at), size);
        } else {
          return;
        }
      }
    };
    for (skip(); at < size; skip()) {
      const std::size_t begin = at;
      while (at < size && (std::isalnum(static_cast<unsigned char>(text[at])) != 0 || text[at] == '_')) {
        ++at;
      }
      if (at == begin) {
        ++at; // no CMake; go on behind it
        continue;
      }
      Command command{file, text.substr(begin, at - begin), "", 0, begin, begin, {}};
      std::ranges::transform(command.name, command.name.begin(), [](const unsigned char c) {
        return static_cast<char>(std::tolower(c));
      });
      skip();
      if (at >= size || text[at] != '(') {
        continue;
      }
      ++at;
      int depth = 1;
      for (skip(); at < size; skip()) {
        const std::size_t start = at;
        if (text[at] == '(' || text[at] == ')') {
          depth += text[at] == '(' ? 1 : -1;
          ++at;
          if (depth == 0) {
            break;
          }
          continue;
        }
        if (const std::size_t end = text[at] == '[' ? bracket(at) : 0; end != 0) {
          at = end;
          command.words.push_back({text.substr(start, at - start), start, at});
          continue;
        }
        if (text[at] == '"') {
          for (++at; at < size && text[at] != '"'; ++at) {
            at += text[at] == '\\' ? 1 : 0;
          }
          command.words.push_back({text.substr(start + 1, at - start - 1), start + 1, at});
          ++at;
          continue;
        }
        while (at < size && std::isspace(static_cast<unsigned char>(text[at])) == 0 && text[at] != '(' &&
               text[at] != ')' && text[at] != '#') {
          if (text[at] == '"') { // name="a b"
            at = std::min(text.find('"', at + 1), size - 1);
          }
          at += text[at] == '\\' ? 2 : 1;
        }
        at = std::min(at, size);
        command.words.push_back({text.substr(start, at - start), start, at});
      }
      command.line = LineAt(text, begin);
      command.end = at;
      if (command.name == "function" || command.name == "macro") {
        function = command.At(0);
      } else if (command.name == "endfunction" || command.name == "endmacro") {
        function.clear();
      }
      command.function = function;
      commands.push_back(std::move(command));
    }
    return commands;
  }

  /**
   * A shell script as one command with all its words, without comments and quotes.
   */
  inline Commands ReadShell(
    const std::string& file,
    const std::string& text
  )
  {
    Command all{file, "sh", "", 1, 0, text.size(), {}};
    for (std::size_t at = 0; at < text.size();) {
      if (std::isspace(static_cast<unsigned char>(text[at])) != 0) {
        ++at;
        continue;
      }
      if (text[at] == '#') {
        at = std::min(text.find('\n', at), text.size());
        continue;
      }
      const std::size_t begin = at;
      at = std::min(text.find_first_of(" \t\n", at), text.size());
      std::string word = text.substr(begin, at - begin);
      std::erase_if(word, [](const char c) {
        return c == '"' || c == '\'';
      });
      all.words.push_back({word, begin, at});
    }
    return {all};
  }

  /**
   * What `look` finds in one file, kept for the next rule or planted defect that asks for the same text.
   *
   * A defect is planted in one file, and all others stay the same: only that one is looked at again.
   *
   * @param look `(file, text) -> facts`. What it finds may hang on nothing else, or an old answer would stand for a new
   *   question. The compiler refuses one that captures something; that it reads no other file is for its author to see.
   */
  template <class Look>
  const auto& OfFile(
    const std::string& file,
    const std::string& text,
    const Look look
  )
  {
    static_assert(std::is_empty_v<Look>, "what is found in a file is kept by its path and text alone");
    // One for each `look`, whose type is its own.
    static std::map<std::pair<std::string, std::string>, decltype(look(file, text))> kept;
    const std::pair key(file, text);
    const auto found = kept.find(key);
    return found != kept.end() ? found->second : kept.emplace(key, look(file, text)).first->second;
  }

  /**
   * The commands of the CMake files and of ScfaCompile.sh whose path matches `which`.
   */
  inline Commands CommandsOf(
    const Texts& texts,
    const std::string& which
  )
  {
    const std::regex files(which);
    Commands all;
    for (const auto& [file, text] : texts) {
      if (!std::regex_match(file, files)) {
        continue;
      }
      const Commands& commands = OfFile(file, text, [](const std::string& path, const std::string& content) {
        const bool cmake = path.ends_with(".cmake") || path.ends_with("CMakeLists.txt");
        return cmake ? ReadCMake(path, content) : ReadShell(path, content);
      });
      all.insert(all.end(), commands.begin(), commands.end());
    }
    return all;
  }

  // ---- Presets ----

  inline constexpr const char* kPresets = "CMakePresets.json";
  inline constexpr const char* kModes = "cmake/settings/modes.cmake";

  /**
   * The names of the commands' build and test presets. Another preset is none of these rules' business.
   */
  inline constexpr const char* kOurPresets =
    "(macos|linux|windows)-(arm64|x64|x86)-(play|test|dev|debug|coverage|races|memory|shipped)";

  /**
   * The configure presets of CMakePresets.json.
   */
  struct Presets
  {
    std::string text;
    scfa::online::JsonNode json;
    std::map<std::string, scfa::online::JsonNode> byName;
    std::set<std::string> launch;                       ///< those made from launch-base: the ones of scfa-re
    std::map<std::string, std::string> variables;       ///< of each switch in cmake/settings/modes.cmake
    std::map<std::string, std::set<std::string>> modes; ///< the switches that each mode turns on

    explicit Presets(
      const Texts& texts
    )
      : text(texts.at(kPresets))
    {
      if (auto parsed = scfa::online::ParseJson(text); parsed.has_value()) {
        json = std::move(*parsed);
      }
      if (const auto* const all = json.Get("configurePresets")) {
        for (const auto& preset : all->items) {
          byName[preset.String("name")] = preset;
        }
      }
      for (const auto& [name, preset] : byName) {
        if (std::ranges::contains(MadeOf(name), "launch-base")) {
          launch.insert(name);
        }
      }
      const std::string& settings = texts.at(kModes);
      static const std::regex aSwitch(R"rule(\nscfa_switch\((\w+) (\w+|"") ")rule");
      for (std::sregex_iterator each(settings.begin(), settings.end(), aSwitch), end; each != end; ++each) {
        variables[(*each)[1].str()] = (*each)[2].str();
      }
      static const std::regex aMode(R"rule(\nscfa_mode\((\w+) \w+ "[^"]*"([A-Z_ ]*)\))rule");
      for (std::sregex_iterator each(settings.begin(), settings.end(), aMode), end; each != end; ++each) {
        std::istringstream words((*each)[2].str());
        for (std::string word; words >> word;) {
          modes[(*each)[1].str()].insert(word);
        }
      }
    }

    /**
     * The preset and those that it inherits, in the order in which CMake takes a value.
     */
    [[nodiscard]] std::vector<std::string> MadeOf(
      const std::string& name
    ) const
    {
      std::vector<std::string> all{name};
      const auto preset = byName.find(name);
      const auto* const parents = preset == byName.end() ? nullptr : preset->second.Get("inherits");
      if (parents != nullptr) {
        std::vector<std::string> names{parents->text};
        if (!parents->items.empty()) {
          names.clear();
          for (const auto& parent : parents->items) {
            names.push_back(parent.text);
          }
        }
        for (const std::string& parent : names) {
          const auto more = MadeOf(parent);
          all.insert(all.end(), more.begin(), more.end());
        }
      }
      return all;
    }

    /**
     * The value that `name` gives a variable of CMake, "" when none.
     */
    [[nodiscard]] std::string Value(
      const std::string& name,
      const std::string& variable
    ) const
    {
      for (const std::string& each : MadeOf(name)) {
        const auto preset = byName.find(each);
        const auto* const variables = preset == byName.end() ? nullptr : preset->second.Get("cacheVariables");
        if (variables != nullptr && variables->Get(variable) != nullptr) {
          return variables->String(variable);
        }
      }
      return "";
    }

    /**
     * Whether a build with the preset has a switch of cmake/settings/modes.cmake on: by itself, or by its mode.
     */
    [[nodiscard]] bool On(
      const std::string& name,
      const std::string& what
    ) const
    {
      const auto variable = variables.find(what);
      const std::string own = variable == variables.end() ? "" : Value(name, variable->second);
      const auto mode = modes.find(Value(name, "SCFA_MODE"));
      return own.empty() ? mode != modes.end() && mode->second.contains(what) : own == "ON";
    }

    [[nodiscard]] int LineOf(
      const std::string& name
    ) const
    {
      return LineAt(text, text.find("\"" + name + "\""));
    }
  };

  // ---- Rules that are alike ----

  /**
   * Something that has to be there: a command of `file` that has all these words.
   */
  struct Need
  {
    const char* file;
    const char* function; ///< around it, or "" for anywhere
    const char* command;
    std::vector<std::string> words; ///< a `*` at an end stands for any text
    const char* why;                ///< what breaks without it
  };

  /**
   * The word without its stars.
   */
  inline std::string Core(
    std::string word
  )
  {
    if (word.starts_with('*')) {
      word.erase(0, 1);
    }
    if (word.ends_with('*')) {
      word.pop_back();
    }
    return word;
  }

  inline bool Matches(
    const std::string& word,
    const std::string& pattern
  )
  {
    const std::string core = Core(pattern);
    const bool begin = pattern.starts_with('*');
    const bool end = pattern.size() > 1 && pattern.ends_with('*');
    if (begin && end) {
      return word.contains(core);
    }
    return begin ? word.ends_with(core) : end ? word.starts_with(core) : word == core;
  }

  /**
   * The command that has most of what `need` wants, and the first word that it lacks, "" when it lacks none.
   */
  inline std::pair<Command, std::string> Look(
    const Texts& texts,
    const Need& need
  )
  {
    std::string name = need.file;
    std::pair<Command, std::string> best{{name, "", "", 0, 0, 0, {}}, need.words.empty() ? "" : need.words.front()};
    std::ptrdiff_t most = -1;
    for (const auto& [file, text] : texts) {
      if (file != name) {
        continue;
      }
      for (const Command& command : CommandsOf({{file, text}}, ".*")) {
        if (command.name != need.command || (*need.function != 0 && command.function != need.function)) {
          continue;
        }
        const auto lacks = [&](const std::string& pattern) {
          return std::ranges::none_of(command.words, [&](const Word& word) {
            return Matches(word.text, pattern);
          });
        };
        const auto missing = std::ranges::find_if(need.words, lacks);
        const std::ptrdiff_t has = std::ranges::count_if(need.words, std::not_fn(lacks));
        if (has > most) {
          most = has;
          best = {command, missing == need.words.end() ? "" : *missing};
        }
      }
    }
    if (most < 0) {
      best.second = "the command " + std::string(need.command);
    }
    return best;
  }

  inline Breaches Missing(
    const Texts& texts,
    const std::vector<Need>& needs
  )
  {
    Breaches breaches;
    for (const Need& need : needs) {
      if (const auto [command, missing] = Look(texts, need); !missing.empty()) {
        const std::string place = *need.function != 0 ? std::string(" of ") + need.function : "";
        breaches.push_back(
          {need.file,
           command.line,
           std::string(need.command) + "(...)" + place + " has no " + missing,
           need.why,
           "Put it back. If the file does the same in another way now, change the row in tests/launch that asks for it"}
        );
      }
    }
    return breaches;
  }

  /**
   * Something that must not be there: a command with a word like this, outside of the places that may.
   */
  struct Never
  {
    const char* files;
    const char* command; ///< pattern of its name
    const char* word;    ///< pattern that is searched in all words, joined with one space
    const char* allowed; ///< pattern of "<file> <function>", or ""
    const char* why;
    const char* todo;
    const char* planted; ///< a command that breaks it
  };

  inline std::string Line(
    const Command& command
  )
  {
    std::string line;
    for (const Word& word : command.words) {
      line += (line.empty() ? "" : " ") + word.text;
    }
    return line;
  }

  inline Breaches Found(
    const Texts& texts,
    const std::vector<Never>& nevers
  )
  {
    Breaches breaches;
    for (const Never& never : nevers) {
      const std::regex name(never.command);
      const std::regex word(never.word);
      const std::regex allowed(never.allowed);
      for (const Command& command : CommandsOf(texts, never.files)) {
        if (!std::regex_match(command.name, name) || std::regex_match(command.file + " " + command.function, allowed)) {
          continue;
        }
        const std::string line = Line(command);
        if (std::smatch match; std::regex_search(line, match, word)) {
          breaches.push_back(
            {command.file, command.line, command.name + "(... " + match.str() + " ...)", never.why, never.todo}
          );
        }
      }
    }
    return breaches;
  }

  /**
   * Two commands of one function of which the first has to come before the second.
   */
  struct Order
  {
    const char* file;
    const char* function;
    const char* first; ///< pattern of "<command> <words>"
    const char* then;
    const char* why;
  };

  /**
   * The first command of the function that matches, or null.
   */
  inline const Command* FindCommand(
    const Commands& commands,
    const std::string& function,
    const std::string& pattern
  )
  {
    const std::regex wanted(pattern);
    const auto found = std::ranges::find_if(commands, [&](const Command& command) {
      return command.function == function && std::regex_search(command.name + " " + Line(command), wanted);
    });
    return found == commands.end() ? nullptr : &*found;
  }

  inline Breaches OutOfOrder(
    const Texts& texts,
    const std::vector<Order>& orders
  )
  {
    Breaches breaches;
    for (const Order& order : orders) {
      const auto text = texts.find(order.file);
      const Commands commands = text == texts.end() ? Commands{} : ReadCMake(order.file, text->second);
      const Command* const first = FindCommand(commands, order.function, order.first);
      const Command* const then = FindCommand(commands, order.function, order.then);
      if (first == nullptr || then == nullptr || first->begin > then->begin) {
        const std::string missing = first == nullptr ? order.first : then == nullptr ? order.then : "";
        breaches.push_back(
          {order.file,
           then != nullptr      ? then->line
             : first != nullptr ? first->line
                                : 1,
           std::string(order.function) + ": " +
             (missing.empty() ? std::string(order.first) + " comes after " + order.then : "no command " + missing),
           order.why,
           "Put them in this order: " + std::string(order.first) + ", then " + order.then +
             ". If the file does the same in another way now, change the row in tests/launch that asks for it"}
        );
      }
    }
    return breaches;
  }

  // ---- The two tests of a rule ----

  inline std::string Tell(
    const Breaches& breaches
  )
  {
    std::string text;
    for (const Breach& breach : breaches) {
      text += breach.file + ":" + std::to_string(breach.line) + ": " + breach.what +
        "\n  Why it matters: " + breach.why + ".\n  What to do: " + breach.todo + ".\n";
    }
    return text;
  }

  /**
   * The files as they are keep the rule.
   */
  inline void ExpectKept(
    const Rule& rule
  )
  {
    const Breaches breaches = rule(Checkout());
    EXPECT_TRUE(breaches.empty()) << Tell(breaches);
  }

  /**
   * `texts` with `from` replaced in `file`; fails when it is not there, because then nothing would be planted.
   */
  inline Texts Planted(
    Texts texts,
    const std::string& file,
    const std::string& from,
    const std::string& to
  )
  {
    std::string& text = texts[file];
    const std::size_t at = from.empty() ? text.size() : text.find(from);
    if (at == std::string::npos) {
      ADD_FAILURE() << file << " has no longer the text in which this test plants its defect: " << from;
      return texts;
    }
    text.replace(at, from.size(), to);
    return texts;
  }

  /**
   * The rule finds the defect: a breach in `file` that names `part`.
   */
  inline void ExpectFound(
    const Rule& rule,
    const Texts& planted,
    const std::string& file,
    const std::string& part
  )
  {
    const Breaches breaches = rule(planted);
    EXPECT_TRUE(
      std::ranges::any_of(
        breaches,
        [&](const Breach& breach) {
      return breach.file == file && breach.what.contains(part);
    }
      )
    ) << "nothing about "
      << part << " in " << file << ", only:\n"
      << Tell(breaches);
  }

  /**
   * Takes each word of each row out of the files, one at a time: the row must miss it.
   */
  inline void ExpectEveryWordCounts(
    const std::vector<Need>& needs
  )
  {
    for (const Need& need : needs) {
      for (const std::string& pattern : need.words) {
        SCOPED_TRACE(std::string(need.file) + " " + need.function + " " + pattern);
        Texts texts{{need.file, Checkout().at(need.file)}};
        for (auto found = Look(texts, need); found.second.empty(); found = Look(texts, need)) {
          const auto word = std::ranges::find_if(found.first.words, [&](const Word& one) {
            return Matches(one.text, pattern);
          });
          const std::string core = Core(pattern);
          std::string& text = texts[need.file];
          const std::size_t at = text.find(core, word->begin);
          if (at == std::string::npos) {
            text.erase(word->begin, word->end - word->begin); // a script's word with quotes in it
          } else {
            text.erase(at, core.size());
          }
        }
        EXPECT_FALSE(Missing(texts, {need}).empty());
      }
    }
  }

  /**
   * Moves the first command of each row behind the second, and then leaves it out.
   */
  inline void ExpectEveryOrderCounts(
    const std::vector<Order>& orders
  )
  {
    for (const Order& order : orders) {
      SCOPED_TRACE(std::string(order.file) + " " + order.function + " " + order.first);
      const std::string& text = Checkout().at(order.file);
      const Commands commands = ReadCMake(order.file, text);
      const Command* const first = FindCommand(commands, order.function, order.first);
      const Command* const then = FindCommand(commands, order.function, order.then);
      if (first == nullptr || then == nullptr || first->begin > then->begin) {
        ADD_FAILURE() << "the file does not keep this order";
        continue;
      }
      const std::string moved = text.substr(first->begin, first->end - first->begin);
      std::string later = text;
      later.insert(then->end, "\n" + moved + "\n").erase(first->begin, moved.size());
      EXPECT_FALSE(OutOfOrder({{order.file, later}}, {order}).empty());
      std::string without = text;
      for (Commands left = commands; const Command* const one = FindCommand(left, order.function, order.first);) {
        without.erase(one->begin, one->end - one->begin);
        left = ReadCMake(order.file, without);
      }
      EXPECT_FALSE(OutOfOrder({{order.file, without}}, {order}).empty());
    }
  }

  /**
   * Plants the defect of each row.
   */
  inline void ExpectEachIsFound(
    const std::vector<Never>& nevers,
    const std::string& file
  )
  {
    for (const Never& never : nevers) {
      SCOPED_TRACE(never.planted);
      const Texts one{{file, Checkout().at(file) + "\n" + never.planted + "\n"}};
      EXPECT_FALSE(Found(one, {never}).empty());
    }
  }

  // ---- Scripts that only read and print ----

  /**
   * What `ask` says of each of `items`, in their order. As many run at once as the machine has threads.
   */
  template <class Item, class Ask>
  auto AskedAtOnce(
    const std::vector<Item>& items,
    const Ask& ask
  )
  {
    const std::size_t threads = std::max(1U, std::thread::hardware_concurrency());
    std::vector<decltype(ask(items.front()))> answers;
    std::deque<std::future<decltype(ask(items.front()))>> running;
    for (const Item& item : items) {
      if (running.size() >= threads) {
        answers.push_back(running.front().get());
        running.pop_front();
      }
      running.push_back(std::async(std::launch::async, [&ask, &item] {
        return ask(item);
      }));
    }
    for (; !running.empty(); running.pop_front()) {
      answers.push_back(running.front().get());
    }
    return answers;
  }

  /**
   * What a program prints, its errors included. A failure is said at the end.
   */
  inline std::string Output(
    const std::string& command
  )
  {
#if SCFA_PLATFORM_WINDOWS
    std::FILE* const program = _popen(("\"" + command + " 2>&1\"").c_str(), "r"); // cmd.exe takes off the outer quotes
#else
    std::FILE* const program = popen((command + " 2>&1").c_str(), "r");
#endif
    std::string text;
    if (program != nullptr) {
      char part[4096];
      while (const std::size_t size = std::fread(part, 1, sizeof part, program)) {
        text.append(part, size);
      }
#if SCFA_PLATFORM_WINDOWS
      const int status = _pclose(program);
#else
      const int status = pclose(program);
#endif
      if (status != 0) { // else a test that looks for some words would take the start of a failure for a success
        text += "\n(it ended with a failure)\n";
      }
    } else {
      text = "(it did not start)";
    }
    std::erase(text, '\r');
    return text;
  }

  /**
   * What `cmake <arguments>` prints. A home that does not exist shows that the script needs none.
   */
  inline std::string Prints(
    const std::string& arguments
  )
  {
#if SCFA_PLATFORM_WINDOWS
    return Output("\"" SCFA_TEST_CMAKE "\" " + arguments);
#else
    // Without the settings of whoever runs it, but with git's own: in a container git reads a checkout of another user
    // only when they name it (safe.directory), and `package` asks git for the version.
    return Output(R"(GIT_CONFIG_GLOBAL="$HOME/.gitconfig" HOME=/nonexistent ")" SCFA_TEST_CMAKE "\" " + arguments);
#endif
  }
} // namespace rules

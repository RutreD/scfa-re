// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "SyncWriters.h"

#include "Zip.h"
#include "remote/SyncPolicy.h"

#include <algorithm>
#include <format>
#include <optional>

namespace scfa::replays
{
  namespace
  {
    constexpr std::string_view kMainChunk = "(main chunk)";

    [[nodiscard]] bool IsWord(
      char c
    )
    {
      return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
    }

    [[nodiscard]] bool IsSpace(
      char c
    )
    {
      return c == ' ' || (c >= '\t' && c <= '\r');
    }

    /**
     * The end of a line that is still to be read.
     */
    struct Rest
    {
      std::string_view text;

      void SkipSpace()
      {
        while (!text.empty() && IsSpace(text.front())) {
          text.remove_prefix(1);
        }
      }
      /**
       * The characters up to the first that <belongs> does not take.
       */
      template <class Belongs>
      std::string_view While(
        Belongs&& belongs
      )
      {
        std::size_t count = 0;
        while (count < text.size() && belongs(text[count])) {
          ++count;
        }
        const std::string_view taken = text.substr(0, count);
        text.remove_prefix(count);
        return taken;
      }
      bool Take(
        std::string_view begin
      )
      {
        if (!text.starts_with(begin)) {
          return false;
        }
        text.remove_prefix(begin.size());
        return true;
      }
      bool TakeWord(
        std::string_view word
      )
      {
        if (!text.starts_with(word) || (text.size() > word.size() && IsWord(text[word.size()]))) {
          return false;
        }
        text.remove_prefix(word.size());
        return true;
      }
      /**
       * `[...]` up to the first closing bracket.
       */
      bool TakeIndex()
      {
        const std::size_t end = text.starts_with('[') ? text.find(']') : std::string_view::npos;
        if (end == std::string_view::npos) {
          return false;
        }
        text.remove_prefix(end + 1);
        return true;
      }
      /**
       * A `=` that is no `==`.
       */
      bool TakeAssignment()
      {
        return !text.starts_with("==") && Take("=");
      }
    };

    [[nodiscard]] std::string_view WithoutComment(
      std::string_view line
    )
    {
      return line.substr(0, line.find("--"));
    }

    [[nodiscard]] std::string_view LastPart(
      std::string_view path
    )
    {
      const std::size_t point = path.find_last_of(".:");
      return point == std::string_view::npos ? path : path.substr(point + 1);
    }

    /**
     * The name of the function that the line begins with: `function A.B(`, `local function A(` or `A = function(`.
     */
    [[nodiscard]] std::string_view NamedFunction(
      std::string_view line
    )
    {
      const auto named = [](char c) {
        return IsWord(c) || c == '.' || c == ':';
      };
      Rest rest{line};
      rest.SkipSpace();
      if (const Rest before = rest; rest.TakeWord("local")) {
        const std::size_t spaces = rest.text.size();
        rest.SkipSpace();
        rest = rest.text.size() == spaces ? before : rest;
      }
      Rest after = rest;
      if (after.TakeWord("function")) {
        after.SkipSpace();
        const std::string_view name = after.While(named);
        after.SkipSpace();
        return after.Take("(") ? name : std::string_view{};
      }
      const std::string_view name = rest.While([](char c) {
        return IsWord(c) || c == '.';
      });
      rest.SkipSpace();
      if (name.empty() || !rest.TakeAssignment()) {
        return {};
      }
      rest.SkipSpace();
      if (!rest.TakeWord("function")) {
        return {};
      }
      rest.SkipSpace();
      return rest.Take("(") ? name : std::string_view{};
    }

    /**
     * The line without its comment and with nothing in its texts.
     */
    [[nodiscard]] std::string OnlyCode(
      std::string_view line
    )
    {
      std::string code;
      for (std::size_t at = 0; at < line.size(); ++at) {
        const char c = line[at];
        if (c == '"' || c == '\'') {
          std::size_t end = at + 1;
          while (end < line.size() && line[end] != c) {
            end += line[end] == '\\' ? 2 : 1;
          }
          if (end < line.size()) {
            code += "\"\"";
            at = end;
            continue;
          }
        }
        code += c;
      }
      return std::string(WithoutComment(code));
    }

    /**
     * The function that each line is in. Blocks are followed by their words, `function`, `if`, `do` and `repeat`
     * against `end` and `until`. A function without a name is skipped over to the one around it.
     */
    [[nodiscard]] std::vector<std::string> FunctionsOf(
      const std::vector<std::string>& lines
    )
    {
      std::vector<std::string> functions;
      functions.reserve(lines.size());
      std::vector<std::string_view> blocks; // the name of a function, or nothing
      const auto innermost = [&] {
        const auto named = std::find_if(blocks.rbegin(), blocks.rend(), [](std::string_view name) {
          return !name.empty();
        });
        return std::string(named == blocks.rend() ? kMainChunk : *named);
      };
      for (const std::string& line : lines) {
        std::string_view name = NamedFunction(line);
        const std::string code = OnlyCode(line);
        std::optional<std::string> function; // the line itself is still in the block that it closes
        Rest rest{code};
        while (!rest.text.empty()) {
          const std::string_view word = rest.While(IsWord);
          if (word.empty()) {
            rest.text.remove_prefix(1);
          } else if (word == "function") {
            blocks.push_back(name);
            name = {};
          } else if (word == "if" || word == "do" || word == "repeat") {
            blocks.emplace_back();
          } else if (word == "end" || word == "until") {
            if (!function) {
              function = innermost();
            }
            if (!blocks.empty()) {
              blocks.pop_back();
            }
          }
        }
        functions.push_back(function ? *function : innermost());
      }
      return functions;
    }

    /**
     * Whether what <path> holds runs in the simulation.
     */
    [[nodiscard]] bool OfTheSimulation(
      std::string_view path
    )
    {
      return !path.starts_with("lua/ui/") && !path.starts_with("lua/user/");
    }

    /**
     * Whether the line assigns to an entry of <name>: `name[...] = ` or `name.field = `.
     */
    [[nodiscard]] bool WritesInto(
      std::string_view line,
      std::string_view name
    )
    {
      for (std::size_t at = line.find(name); at != std::string_view::npos; at = line.find(name, at + 1)) {
        if (at != 0 && IsWord(line[at - 1])) {
          continue;
        }
        Rest rest{line.substr(at + name.size())};
        rest.SkipSpace();
        const bool entry = rest.TakeIndex() || (rest.Take(".") && !rest.While(IsWord).empty());
        rest.SkipSpace();
        if (entry && rest.TakeAssignment()) {
          return true;
        }
      }
      return false;
    }
  } // namespace

  std::string TextOf(
    const LuaPlace& place
  )
  {
    return std::format("{}:{}", place.file, place.line);
  }

  LuaSource::LuaSource(
    const Texts& texts
  )
  {
    for (const auto& [path, text] : texts) {
      File& file = files_[path];
      for (const std::string_view line : Lines(text)) {
        file.lines.emplace_back(line);
      }
      file.functions = FunctionsOf(file.lines);
      if (OfTheSimulation(path)) {
        AddCalls(path, file);
      }
    }
  }

  void LuaSource::AddCalls(
    const std::string& path,
    const File& file
  )
  {
    constexpr std::string_view kFork = "ForkThread(";
    for (std::size_t n = 0; n < file.lines.size(); ++n) {
      const std::string_view code = WithoutComment(file.lines[n]);
      const LuaPlace place{path, n + 1};
      std::set<std::string_view> forked;
      const std::size_t fork = code.find(kFork);
      if (fork != std::string_view::npos) {
        std::string_view before = code.substr(0, fork);
        while (!before.empty() && (IsWord(before.back()) || before.back() == '.' || before.back() == ':')) {
          before.remove_suffix(1); // `self:` of `self:ForkThread(`
        }
        before = Strip(before);
        if (before.ends_with('=')) {
          before = Strip(before.substr(0, before.size() - 1));
          std::size_t begin = before.size();
          while (begin > 0 && (IsWord(before[begin - 1]) || before[begin - 1] == '.')) {
            --begin;
          }
          const std::string field(LastPart(before.substr(begin)));
          Rest rest{code.substr(fork + kFork.size())};
          rest.SkipSpace();
          for (std::string_view word = rest.While(IsWord); !field.empty() && !word.empty(); word = rest.While(IsWord)) {
            forked.insert(word);
            callers_[std::string(word)].emplace(field, place);
            if (!rest.Take(".") && !rest.Take(":")) {
              break;
            }
          }
        }
      }
      if (!NamedFunction(code).empty()) {
        continue; // that is where one is made, not where it is called
      }
      Rest rest{code};
      while (!rest.text.empty()) {
        const std::string_view word = rest.While(IsWord);
        if (word.empty()) {
          rest.text.remove_prefix(1);
          continue;
        }
        Rest behind = rest;
        behind.SkipSpace();
        if (behind.Take("(") && !forked.contains(word)) {
          callers_[std::string(word)].emplace(file.functions[n], place);
        }
      }
    }
  }

  std::string LuaSource::FunctionAt(
    const LuaPlace& place
  ) const
  {
    const auto file = files_.find(place.file);
    return file == files_.end() || place.line == 0 || place.line > file->second.functions.size()
      ? std::string(kMainChunk)
      : file->second.functions[place.line - 1];
  }

  std::map<std::string, LuaPlace> LuaSource::CallersOf(
    std::string_view function
  ) const
  {
    const auto found = callers_.find(function);
    return found == callers_.end() ? std::map<std::string, LuaPlace>{} : found->second;
  }

  std::map<std::string, std::set<LuaPlace>> LuaSource::WritersOf(
    const std::set<std::string>& keys
  ) const
  {
    constexpr std::string_view kSync = "Sync";
    constexpr std::size_t kLinesBehind = 15; // that a local name is followed for
    std::map<std::string, std::set<LuaPlace>> writers;
    for (const auto& [path, file] : files_) {
      if (!OfTheSimulation(path)) {
        continue;
      }
      for (std::size_t n = 0; n < file.lines.size(); ++n) {
        const std::string_view code = WithoutComment(file.lines[n]);
        for (std::size_t at = code.find(kSync); at != std::string_view::npos; at = code.find(kSync, at + 1)) {
          Rest rest{code.substr(at + kSync.size())};
          rest.SkipSpace();
          std::string_view key;
          if (rest.Take(".")) {
            rest.SkipSpace();
            key = rest.While(IsWord);
          } else if (rest.Take("[")) {
            rest.SkipSpace();
            if (rest.Take("'") || rest.Take("\"")) {
              key = rest.While(IsWord);
              const bool closed = rest.Take("'") || rest.Take("\"");
              rest.SkipSpace();
              key = closed && rest.Take("]") ? key : std::string_view{};
            }
          }
          const auto wanted = keys.find(std::string(key));
          if (wanted == keys.end()) {
            continue;
          }

          std::string_view before = Strip(code.substr(0, at));
          rest.SkipSpace();
          while (rest.TakeIndex()) {
            rest.SkipSpace();
          }
          bool writes = rest.TakeAssignment();
          if (!writes && before.ends_with('(')) {
            writes = Strip(before.substr(0, before.size() - 1)).ends_with("table.insert");
          }
          if (writes) {
            writers[*wanted].insert({path, n + 1});
            continue;
          }
          Rest alias{before};
          if (!alias.TakeWord("local")) {
            continue;
          }
          alias.SkipSpace();
          const std::string_view name = alias.While(IsWord);
          alias.SkipSpace();
          if (name.empty() || alias.text != "=") {
            continue;
          }
          for (std::size_t later = n + 1; later < std::min(n + 1 + kLinesBehind, file.lines.size()); ++later) {
            if (WritesInto(file.lines[later], name)) {
              writers[*wanted].insert({path, later + 1});
            }
          }
        }
      }
    }
    return writers;
  }

  LuaSource::Texts ReadLua(
    const fs::path& path
  )
  {
    LuaSource::Texts texts;
    if (!fs::is_directory(path)) {
      ZipReader zip(path);
      for (const ZipEntry& entry : zip.Entries()) {
        std::string name = Lower(entry.name);
        if (name.ends_with(".lua")) {
          name.erase(0, name.find_first_not_of('/'));
          texts[name] = zip.Read(entry);
        }
      }
      return texts;
    }
    const fs::path folder = path.has_filename() ? path : path.parent_path();
    const bool isLua = Lower(TextOf(folder.filename())) == "lua"; // then its name is a part of the game's paths
    for (const fs::directory_entry& entry : fs::recursive_directory_iterator(folder)) {
      const std::string name = Lower(TextOf(entry.path().lexically_relative(folder)));
      if (entry.is_regular_file() && name.ends_with(".lua")) {
        texts[(isLua ? "lua/" : "") + name] = Load(entry.path());
      }
    }
    return texts;
  }

  Covered CoveredByTheRouter()
  {
    Covered covered;
    for (auto& [name, how] : remote::CoveredSyncWriters()) {
      covered.emplace(name, std::move(how));
    }
    return covered;
  }

  std::string CoverageOf(
    const LuaSource& lua,
    const Covered& covered,
    const std::string& function,
    int depth
  )
  {
    const std::string_view name = LastPart(function);
    for (const std::string_view known : {std::string_view(function), name}) {
      if (const auto found = covered.find(known); found != covered.end()) {
        return found->second;
      }
    }
    if (depth == 0 || function == kMainChunk) {
      return "";
    }
    for (const auto& [caller, place] : lua.CallersOf(name)) {
      if (const std::string how = CoverageOf(lua, covered, caller, depth - 1); !how.empty()) {
        return std::format("via {} ({}): {}", LastPart(caller), TextOf(place), how);
      }
    }
    return "";
  }
} // namespace scfa::replays

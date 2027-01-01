// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "SourceLines.h"

#include <algorithm>
#include <charconv>
#include <format>
#include <iterator>
#include <utility>

namespace scfa::gates::source
{
  namespace
  {
    /**
     * git in the checkout, whoever owns it, with paths as they are.
     */
    Words Git(
      const std::string& root
    )
    {
      return {"git", "-c", "safe.directory=*", "-c", "core.quotePath=off", "-C", root};
    }

    /**
     * What <command> prints, split at the zero bytes of git's -z.
     */
    Words NamesFrom(
      System& system,
      Words command,
      const Words& folders
    )
    {
      command.insert(command.end(), {"ls-files", "-z"});
      command.push_back("--");
      command.insert(command.end(), folders.begin(), folders.end());
      const std::string text = system.Run(command);
      Words names;
      std::size_t at = 0;
      for (std::size_t end = text.find('\0'); end != std::string::npos; end = text.find('\0', at)) {
        names.push_back(text.substr(at, end - at));
        at = end + 1;
      }
      return names;
    }

    /**
     * The word is given to a shell and to git: letters of a commit's name alone, and no option.
     */
    void MustNameACommit(
      std::string_view word
    )
    {
      const bool named = !word.empty() && !word.starts_with('-') && std::ranges::all_of(word, [](const char letter) {
        return (letter >= 'a' && letter <= 'z') || (letter >= 'A' && letter <= 'Z') ||
          (letter >= '0' && letter <= '9') || std::string_view("./_-~").contains(letter);
      });
      if (!named) {
        throw Failure(std::format("'{}' names no commit", word));
      }
    }

    /**
     * The number at the start of <text>, nothing when there is none.
     */
    std::optional<std::size_t> NumberAt(
      std::string_view text
    )
    {
      std::size_t number = 0;
      const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), number);
      return error == std::errc{} ? std::optional(number) : std::nullopt;
    }

    /**
     * The first line and the count of one side of a "@@ -1,2 +3,4 @@" line, <side> being '-' or '+'.
     */
    std::pair<std::size_t, std::size_t> SideOf(
      std::string_view hunk,
      char side
    )
    {
      const std::size_t at = hunk.find(std::string{' ', side});
      const std::string_view rest = at == std::string_view::npos ? std::string_view{} : hunk.substr(at + 2);
      const std::optional<std::size_t> first = NumberAt(rest);
      if (!first) {
        throw Failure(std::format("git wrote a hunk that nobody can read: {}", hunk));
      }
      const std::size_t end = rest.find_first_not_of("0123456789");
      if (end == std::string_view::npos || rest[end] != ',') {
        return {*first, 1};
      }
      return {*first, NumberAt(rest.substr(end + 1)).value_or(1)};
    }

    void AddFinds(
      Finds& finds,
      const LineRule& rule,
      const std::string& path,
      std::size_t number,
      std::string_view line
    )
    {
      if (std::optional<std::string> reason = rule.refuses(line)) {
        finds.push_back({path, number, *std::move(reason)});
      }
    }
  } // namespace

  std::vector<std::string_view> LinesOf(
    std::string_view text
  )
  {
    std::vector<std::string_view> lines;
    while (!text.empty()) {
      const std::size_t end = text.find('\n');
      std::string_view line = text.substr(0, end);
      if (line.ends_with('\r')) {
        line.remove_suffix(1);
      }
      lines.push_back(line);
      text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
    }
    return lines;
  }

  std::map<std::string, std::vector<std::pair<std::size_t, std::string>>> AddedLines(
    std::string_view diff
  )
  {
    std::map<std::string, std::vector<std::pair<std::size_t, std::string>>> added;
    std::string path;
    std::size_t number = 0;
    // What the hunk still has. An added line may look like the head of a file ("++ b/x"), so the counts decide.
    std::size_t gone = 0;
    std::size_t come = 0;
    for (const std::string_view line : LinesOf(diff)) {
      if (gone != 0 && line.starts_with('-')) {
        --gone;
      } else if (come != 0 && line.starts_with('+')) {
        --come;
        if (!path.empty()) {
          added[path].emplace_back(number, line.substr(1));
        }
        ++number;
      } else if (line.starts_with("+++ ")) {
        std::string_view name = line.substr(4);
        if (name.ends_with('\t')) { // git ends a name with a blank in it so
          name.remove_suffix(1);
        }
        path = name.starts_with("b/") ? name.substr(2) : std::string_view{}; // else /dev/null: the file is gone
      } else if (line.starts_with("@@")) {
        gone = SideOf(line, '-').second;
        std::tie(number, come) = SideOf(line, '+');
      }
    }
    return added;
  }

  Words TrackedFiles(
    System& system,
    const std::string& root,
    const Words& folders
  )
  {
    const Words tracked = NamesFrom(system, Git(root), folders);
    Words command = Git(root);
    command.insert(command.end(), {"ls-files", "-z", "--deleted", "--"});
    command.insert(command.end(), folders.begin(), folders.end());
    const std::string text = system.Run(command);
    Words names;
    std::ranges::copy_if(tracked, std::back_inserter(names), [&text](const std::string& name) {
      const std::string own = name + '\0';
      return !text.starts_with(own) && !text.contains('\0' + own);
    });
    return names;
  }

  bool EndsWithOneOf(
    std::string_view path,
    const Words& endings
  )
  {
    return std::ranges::any_of(endings, [path](const std::string& ending) {
      return path.ends_with(ending);
    });
  }

  Finds Check(
    System& system,
    const LineRule& rule,
    const Question& question
  )
  {
    if (!rule.refuses(rule.planted)) {
      throw Failure(std::format("the rule no longer refuses its own example: {}", rule.planted));
    }

    if (!question.base.empty() || !question.head.empty()) {
      MustNameACommit(question.base);
      MustNameACommit(question.head);
      Words command = Git(question.root);
      command.insert(command.end(), {"merge-base", question.base, question.head});
      std::string left = system.Run(command);
      left.erase(left.find_last_not_of("\r\n") + 1);
      MustNameACommit(left);
      command = Git(question.root);
      command.insert(
        command.end(),
        {"diff",
         "--unified=0",
         "--no-color",
         "--no-ext-diff",
         "--no-renames",
         "--src-prefix=a/",
         "--dst-prefix=b/",
         left,
         question.head,
         "--"}
      );
      command.insert(command.end(), rule.folders.begin(), rule.folders.end());
      Finds finds;
      for (const auto& [path, lines] : AddedLines(system.Run(command))) {
        if (rule.covers(path)) {
          for (const auto& [number, line] : lines) {
            AddFinds(finds, rule, path, number, line);
          }
        }
      }
      return finds;
    }

    Words paths = question.file.empty() ? TrackedFiles(system, question.root, rule.folders) : Words{question.file};
    std::erase_if(paths, [&rule](const std::string& path) {
      return !rule.covers(path);
    });
    if (paths.empty() && question.file.empty()) {
      throw Failure("git tracks no file that the rule covers");
    }
    std::vector<Finds> each(paths.size());
    system.ForEach(paths.size(), [&](const std::size_t at) {
      const std::optional<std::string> text = system.Load(question.root + '/' + paths[at]);
      if (!text) {
        throw Failure(std::format("{} cannot be read", paths[at]));
      }
      std::size_t number = 0;
      for (const std::string_view line : LinesOf(*text)) {
        AddFinds(each[at], rule, paths[at], ++number, line);
      }
    });
    Finds finds;
    for (Finds& some : each) {
      std::ranges::move(some, std::back_inserter(finds));
    }
    return finds;
  }

  std::string Told(
    const Find& find,
    bool onGitHub
  )
  {
    return onGitHub ? std::format("::error file={},line={}::{}", find.path, find.line, find.reason)
                    : std::format("{}:{}: {}", find.path, find.line, find.reason);
  }
} // namespace scfa::gates::source

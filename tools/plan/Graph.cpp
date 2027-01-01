// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later

// Added in our engine implementation (issue #610): reads a build folder's own files into the graph of Graph.h.

#include "plan/Graph.h"

#include "online/Json.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <iterator>
#include <set>
#include <unordered_map>

namespace scfa::plan
{
  namespace
  {
    using online::JsonNode;

    char Lower(
      const char letter
    )
    {
      return static_cast<char>(std::tolower(static_cast<unsigned char>(letter)));
    }

    /**
     * `path` with `/`, without `.` and `..` segments where they can be taken out, and with a small drive letter.
     */
    std::string Tidy(
      std::string_view path
    )
    {
      std::vector<std::string> segments;
      std::string segment;
      const bool rooted = !path.empty() && (path.front() == '/' || path.front() == '\\');
      const auto close = [&] {
        if (segment == "..") {
          if (!segments.empty() && segments.back() != "..") {
            segments.pop_back();
          } else {
            segments.push_back(segment);
          }
        } else if (!segment.empty() && segment != ".") {
          segments.push_back(segment);
        }
        segment.clear();
      };
      for (const char letter : path) {
        if (letter == '/' || letter == '\\') {
          close();
        } else {
          segment += letter;
        }
      }
      close();
      std::string tidy = rooted ? "/" : "";
      for (std::size_t index = 0; index < segments.size(); ++index) {
        tidy += (index == 0 ? "" : "/") + segments[index];
      }
      if (tidy.size() > 1 && tidy[1] == ':') {
        tidy[0] = Lower(tidy[0]);
      }
      return tidy;
    }

    bool IsAbsolute(
      std::string_view path
    )
    {
      return !path.empty() && (path.front() == '/' || path.front() == '\\' || (path.size() > 1 && path[1] == ':'));
    }

    /**
     * The rest of `path` behind `root/`, when it lies in it; large and small letters count as one, as on Windows.
     */
    bool Below(
      std::string_view path,
      std::string_view root,
      std::string& rest
    )
    {
      if (path.size() < root.size() || !std::equal(root.begin(), root.end(), path.begin(), [](char a, char b) {
        return Lower(a) == Lower(b);
      })) {
        return false;
      }
      if (path.size() == root.size()) {
        rest.clear();
        return true;
      }
      if (path[root.size()] != '/') {
        return false;
      }
      rest = path.substr(root.size() + 1);
      return true;
    }

    std::vector<int> Numbers(
      std::string_view text
    )
    {
      std::vector<int> numbers;
      const char* at = text.data();
      const char* const end = at + text.size();
      while (at < end) {
        int number = 0;
        const auto [next, error] = std::from_chars(at, end, number);
        if (error != std::errc{}) {
          break;
        }
        numbers.push_back(number);
        at = next;
        while (at < end && *at == ' ') {
          ++at;
        }
      }
      return numbers;
    }

    std::string Joined(
      const std::vector<int>& numbers
    )
    {
      std::string text;
      for (const int number : numbers) {
        text += (text.empty() ? "" : " ") + std::to_string(number);
      }
      return text;
    }

    std::string Quoted(
      std::string_view text
    )
    {
      return online::ToJson(online::JsonString(std::string(text)));
    }

    /**
     * Reads the words of a build folder into a graph.
     */
    class Reader
    {
    public:
      explicit Reader(
        const RawBuild& raw
      )
        : mSource(Tidy(raw.sourceRoot))
        , mBuild(Tidy(raw.buildRoot))
      {}

      Graph graph;

      int Node(
        std::string_view path
      )
      {
        const std::string name =
          NodePath(IsAbsolute(path) ? std::string(path) : mBuild + "/" + std::string(path), mSource, mBuild);
        if (name.empty()) {
          ++graph.outside;
          return -1;
        }
        const auto [found, added] = mIds.try_emplace(name, static_cast<int>(graph.nodes.size()));
        if (added) {
          graph.nodes.push_back(name);
        }
        return found->second;
      }

      /**
       * `text` with both roots replaced by a word, so that two checkouts give the same digest.
       */
      [[nodiscard]] std::string WithoutRoots(
        std::string_view text
      ) const
      {
        std::string result;
        result.reserve(text.size());
        std::size_t at = 0;
        while (at < text.size()) {
          bool replaced = false;
          for (const auto& [root, word] : {std::pair{&mBuild, "@build"}, std::pair{&mSource, "@source"}}) {
            if (text.size() - at >= root->size() && Lower(text[at]) == Lower(root->front())) {
              bool same = true;
              for (std::size_t index = 0; same && index < root->size(); ++index) {
                const char letter = text[at + index] == '\\' ? '/' : Lower(text[at + index]);
                same = letter == Lower((*root)[index]);
              }
              if (same) {
                result += word;
                at += root->size();
                replaced = true;
                break;
              }
            }
          }
          if (!replaced) {
            result += text[at] == '\\' ? '/' : text[at];
            ++at;
          }
        }
        return result;
      }

      /**
       * The paths of the checkout that `text` names in full, as a compile's definitions do.
       */
      void Runtime(
        std::string_view text,
        Edge& edge
      )
      {
        std::size_t at = 0;
        while (at + mSource.size() <= text.size()) {
          bool same = Lower(text[at]) == Lower(mSource.front());
          for (std::size_t index = 0; same && index < mSource.size(); ++index) {
            const char letter = text[at + index] == '\\' ? '/' : Lower(text[at + index]);
            same = letter == Lower(mSource[index]);
          }
          if (!same) {
            ++at;
            continue;
          }
          std::size_t end = at + mSource.size();
          while (end < text.size() && std::string_view("\"' \t;\\").find(text[end]) == std::string_view::npos) {
            ++end;
          }
          const std::string name = NodePath(text.substr(at, end - at), mSource, mBuild);
          if (!name.empty() && !name.starts_with("@build")) {
            const int node = Node(mSource + "/" + name);
            if (std::ranges::find(edge.runtime, node) == edge.runtime.end()) {
              edge.runtime.push_back(node);
            }
          } else if (name.empty() && end - at == mSource.size()) { // the checkout itself: the program reads all of it
            const int node = NodeNamed(".");
            if (std::ranges::find(edge.runtime, node) == edge.runtime.end()) {
              edge.runtime.push_back(node);
            }
          }
          at = end;
        }
      }

      int NodeNamed(
        const std::string& name
      )
      {
        const auto [found, added] = mIds.try_emplace(name, static_cast<int>(graph.nodes.size()));
        if (added) {
          graph.nodes.push_back(name);
        }
        return found->second;
      }

      [[nodiscard]] const std::string& Source() const
      {
        return mSource;
      }

      [[nodiscard]] const std::string& Build() const
      {
        return mBuild;
      }

    private:
      std::string mSource;
      std::string mBuild;
      std::unordered_map<std::string, int> mIds;
    };

    /**
     * The words of one build statement's line: paths with their `$` escapes resolved, and the marks between them.
     */
    std::vector<std::string> Words(
      std::string_view line,
      const std::map<std::string, std::string, std::less<>>& variables
    )
    {
      std::vector<std::string> words;
      std::string word;
      bool any = false;
      const auto close = [&] {
        if (any) {
          words.push_back(word);
        }
        word.clear();
        any = false;
      };
      for (std::size_t at = 0; at < line.size(); ++at) {
        const char letter = line[at];
        if (letter == '$' && at + 1 < line.size()) {
          const char next = line[at + 1];
          if (next == ' ' || next == ':' || next == '$') {
            word += next;
            any = true;
            ++at;
          } else if (next == '{') {
            const std::size_t end = line.find('}', at);
            if (end != std::string_view::npos) {
              if (const auto found = variables.find(line.substr(at + 2, end - at - 2)); found != variables.end()) {
                word += found->second;
              }
              any = true;
              at = end;
            }
          } else {
            std::size_t end = at + 1;
            while (end < line.size() &&
                   (std::isalnum(static_cast<unsigned char>(line[end])) != 0 || line[end] == '_')) {
              ++end;
            }
            if (const auto found = variables.find(line.substr(at + 1, end - at - 1)); found != variables.end()) {
              word += found->second;
            }
            any = true;
            at = end - 1;
          }
        } else if (letter == ' ') {
          close();
        } else if (letter == ':' && (at + 1 == line.size() || line[at + 1] == ' ')) {
          close();
          words.emplace_back(":");
        } else {
          word += letter;
          any = true;
        }
      }
      close();
      return words;
    }

    bool IsCompile(
      std::string_view rule
    )
    {
      return rule.find("_COMPILER__") != std::string_view::npos;
    }

    void ReadStatements(
      const std::string& text,
      Reader& reader
    )
    {
      std::map<std::string, std::string, std::less<>> variables;
      Edge* edge = nullptr;
      bool rerun = false;
      std::string line;
      std::size_t at = 0;
      while (at <= text.size()) {
        line.clear();
        while (at < text.size()) { // a `$` at the end of a line joins it with the next
          std::size_t end = text.find('\n', at);
          end = end == std::string::npos ? text.size() : end;
          std::string_view part(text.data() + at, end - at);
          if (!part.empty() && part.back() == '\r') {
            part.remove_suffix(1);
          }
          at = end + 1;
          if (!part.empty() && part.back() == '$' && (part.size() < 2 || part[part.size() - 2] != '$')) {
            line += part.substr(0, part.size() - 1);
            while (at < text.size() && text[at] == ' ') {
              ++at;
            }
            continue;
          }
          line += part;
          break;
        }
        if (at >= text.size() && line.empty()) {
          break;
        }
        if (line.starts_with("build ")) {
          const std::vector<std::string> words = Words(std::string_view(line).substr(6), variables);
          reader.graph.edges.emplace_back();
          edge = &reader.graph.edges.back();
          std::size_t index = 0;
          for (; index < words.size() && words[index] != ":"; ++index) {
            if (words[index] != "|") {
              if (const int node = reader.Node(words[index]); node >= 0) {
                edge->outputs.push_back(node);
              }
            }
          }
          if (index + 1 < words.size()) {
            edge->rule = words[index + 1];
          }
          rerun = edge->rule == "RERUN_CMAKE";
          int kind = 0; // named, behind |, behind ||, behind |@
          for (index += 2; index < words.size(); ++index) {
            if (words[index] == "|") {
              kind = 1;
            } else if (words[index] == "||") {
              kind = 2;
            } else if (words[index] == "|@") {
              kind = 3;
            } else if (const int node = reader.Node(words[index]); node >= 0) {
              if (kind == 2) {
                edge->orderOnly.push_back(node);
              } else if (kind < 2) {
                edge->inputs.push_back(node);
                edge->named += kind == 0 ? 1 : 0;
              }
            }
          }
          if (rerun) { // what CMake read: only the checkout's own files can change with a commit
            for (const int node : edge->inputs) {
              if (!reader.graph.nodes[node].starts_with("@build")) {
                reader.graph.cmakeInputs.push_back(node);
              }
            }
          }
          edge->includesKnown = !IsCompile(edge->rule);
          edge->command = Digest(edge->rule);
          continue;
        }
        if (line.starts_with("  ") && edge != nullptr) {
          const std::size_t equals = line.find(" = ");
          if (equals == std::string::npos) {
            continue;
          }
          const std::string_view name = std::string_view(line).substr(2, equals - 2);
          const std::string_view value = std::string_view(line).substr(equals + 3);
          const bool counts = name == "DEFINES" || name == "FLAGS" || name == "INCLUDES" || name == "LINK_FLAGS" ||
            name == "LINK_LIBRARIES" || name == "LINK_PATH" || name == "COMMAND";
          if (counts) {
            edge->command = Digest(reader.WithoutRoots(value), Digest(name, edge->command));
          }
          if (name == "DEFINES" && IsCompile(edge->rule)) {
            reader.Runtime(value, *edge);
          }
          continue;
        }
        edge = nullptr;
        if (const std::size_t equals = line.find(" = "); equals != std::string::npos && !line.starts_with(" ")) {
          std::string value = line.substr(equals + 3);
          for (std::size_t dollar = value.find("$:"); dollar != std::string::npos; dollar = value.find("$:")) {
            value.erase(dollar, 1);
          }
          variables[line.substr(0, equals)] = value;
        }
      }
    }

    void ReadIncludes(
      const std::string& text,
      Reader& reader
    )
    {
      std::unordered_map<int, int> makers;
      for (std::size_t index = 0; index < reader.graph.edges.size(); ++index) {
        for (const int output : reader.graph.edges[index].outputs) {
          makers.emplace(output, static_cast<int>(index));
        }
      }
      Edge* edge = nullptr;
      std::set<int> have;
      std::size_t at = 0;
      while (at < text.size()) {
        std::size_t end = text.find('\n', at);
        end = end == std::string::npos ? text.size() : end;
        std::string_view line(text.data() + at, end - at);
        at = end + 1;
        if (!line.empty() && line.back() == '\r') {
          line.remove_suffix(1);
        }
        if (line.empty()) {
          edge = nullptr;
        } else if (line.front() != ' ') {
          edge = nullptr;
          const std::size_t mark = line.rfind(": #deps ");
          if (mark == std::string_view::npos || !line.ends_with("(VALID)")) { // a stale record says nothing
            continue;
          }
          const int node = reader.Node(line.substr(0, mark));
          if (const auto found = makers.find(node); found != makers.end()) {
            edge = &reader.graph.edges[found->second];
            edge->includesKnown = true;
            have = std::set<int>(edge->inputs.begin(), edge->inputs.end());
          }
        } else if (edge != nullptr) {
          const std::size_t start = line.find_first_not_of(' ');
          if (const int node = reader.Node(line.substr(start)); node >= 0 && have.insert(node).second) {
            edge->inputs.push_back(node);
          }
        }
      }
    }

    /**
     * The arguments of each `add_test(` in ctest's own files: name, then the program and what it gets.
     */
    std::map<std::string, std::vector<std::string>> TestCommands(
      const std::string& text
    )
    {
      std::map<std::string, std::vector<std::string>> commands;
      for (std::size_t at = text.find("add_test("); at != std::string::npos; at = text.find("add_test(", at)) {
        at += 9;
        std::vector<std::string> words;
        while (at < text.size() && text[at] != ')') {
          if (text[at] == ' ' || text[at] == '\n' || text[at] == '\r' || text[at] == '\t') {
            ++at;
          } else if (text[at] == '"') {
            std::string word;
            for (++at; at < text.size() && text[at] != '"'; ++at) {
              if (text[at] == '\\' && at + 1 < text.size()) {
                ++at;
              }
              word += text[at];
            }
            ++at;
            words.push_back(word);
          } else if (text[at] == '[') {
            const std::size_t open = text.find('[', at + 1);
            if (open == std::string::npos) {
              break;
            }
            const std::string close = "]" + text.substr(at + 1, open - at - 1) + "]";
            const std::size_t end = text.find(close, open + 1);
            if (end == std::string::npos) {
              break;
            }
            words.push_back(text.substr(open + 1, end - open - 1));
            at = end + close.size();
          } else {
            std::string word;
            while (at < text.size() && std::string_view(" \n\r\t)").find(text[at]) == std::string_view::npos) {
              word += text[at++];
            }
            words.push_back(word);
          }
        }
        if (!words.empty()) {
          const std::string name = words.front();
          words.erase(words.begin());
          if (words == std::vector<std::string>{"NOT_AVAILABLE"}) {
            words.clear();
          }
          commands[name] = words;
        }
      }
      return commands;
    }

    std::expected<void, std::string> ReadTests(
      const RawBuild& raw,
      Reader& reader
    )
    {
      if (raw.testsJson.empty()) {
        return {};
      }
      const auto json = online::ParseJson(raw.testsJson);
      if (!json) {
        return std::unexpected("ctest's list of tests is no JSON: " + json.error());
      }
      const JsonNode* tests = json->Get("tests");
      if (tests == nullptr || tests->kind != JsonNode::Kind::Array) {
        return std::unexpected("ctest's list has no `tests`");
      }
      const auto commands = TestCommands(raw.testFiles);
      const auto path = [&](const std::string& word) {
        if (!IsAbsolute(word)) {
          return word;
        }
        const std::string name = NodePath(word, reader.Source(), reader.Build());
        return name.empty() ? word : name;
      };
      for (const JsonNode& item : tests->items) {
        Test test;
        test.name = item.String("name");
        if (const JsonNode* command = item.Get("command"); command != nullptr) {
          for (const JsonNode& word : command->items) {
            test.command.push_back(path(word.text));
          }
        } else if (const auto found = commands.find(test.name); found != commands.end()) {
          for (const std::string& word : found->second) {
            test.command.push_back(path(word));
          }
        }
        // The program itself comes first, and behind it the one that ctest starts it through: that one counts too.
        if (test.command.size() > 1 && test.command.front().contains("/scfa_test_end")) {
          std::ranges::rotate(test.command, test.command.begin() + 1);
        }
        if (const JsonNode* properties = item.Get("properties"); properties != nullptr) {
          for (const JsonNode& property : properties->items) {
            const std::string name = property.String("name");
            const JsonNode* value = property.Get("value");
            if (name == "LABELS" && value != nullptr) {
              for (const JsonNode& label : value->items) {
                test.labels.push_back(label.text);
              }
            } else if (name == "DISABLED" && value != nullptr) {
              test.disabled = value->boolean;
            }
          }
        }
        reader.graph.tests.push_back(std::move(test));
      }
      return {};
    }

    void ReadGlobs(
      const std::string& text,
      Reader& reader
    )
    {
      for (std::size_t at = text.find("file(GLOB"); at != std::string::npos; at = text.find("file(GLOB", at + 1)) {
        const std::size_t end = text.find('\n', at);
        const std::string_view line(text.data() + at, (end == std::string::npos ? text.size() : end) - at);
        const std::size_t close = line.rfind('"');
        const std::size_t open = close == std::string_view::npos ? close : line.rfind('"', close - 1);
        if (open == std::string_view::npos) {
          continue;
        }
        const std::string expression = Tidy(line.substr(open + 1, close - open - 1));
        const std::size_t slash = expression.rfind('/');
        if (slash == std::string::npos) {
          continue;
        }
        Glob glob;
        glob.recurse = line.starts_with("file(GLOB_RECURSE");
        glob.folders = line.find("LIST_DIRECTORIES true") != std::string_view::npos;
        glob.pattern = expression.substr(slash + 1);
        std::string folder = expression.substr(0, slash);
        // A pattern in a folder's name stays in the pattern; a set of letters in brackets is read as any letter.
        while (folder.find_first_of("*?[") != std::string::npos) {
          const std::size_t up = folder.rfind('/');
          glob.pattern = folder.substr(up == std::string::npos ? 0 : up + 1) + "/" + glob.pattern;
          folder = up == std::string::npos ? "" : folder.substr(0, up);
        }
        std::string rest;
        if (Below(folder, reader.Build(), rest) || !Below(folder, reader.Source(), rest)) {
          continue; // what a build writes, or what lies outside: no commit changes it
        }
        glob.folder = rest;
        // With RELATIVE the list names its files from that folder on, and else by their whole paths.
        std::string from;
        if (const std::size_t word = line.find(" RELATIVE \""); word != std::string_view::npos && word < open) {
          const std::size_t start = word + 11;
          from = Tidy(line.substr(start, line.find('"', start) - start)) + "/";
        }
        // The files it found then stand in the lines behind it, up to the bracket that closes the list.
        const std::size_t list = text.find("set(OLD_GLOB", at);
        const std::size_t next = text.find("file(GLOB", at + 1);
        if (list != std::string::npos && (next == std::string::npos || list < next)) {
          const std::size_t close_list = text.find("\n  )", list);
          std::size_t quote = text.find('"', list);
          while (quote != std::string::npos && (close_list == std::string::npos || quote < close_list)) {
            const std::size_t other = text.find('"', quote + 1);
            if (other == std::string::npos) {
              break;
            }
            std::string member;
            if (Below(Tidy(from + text.substr(quote + 1, other - quote - 1)), reader.Source(), member)) {
              glob.members.push_back(std::move(member));
            }
            quote = text.find('"', other + 1);
          }
        }
        reader.graph.globs.push_back(std::move(glob));
      }
    }
  } // namespace

  std::uint64_t Digest(
    std::string_view text,
    std::uint64_t seed
  )
  {
    for (const char letter : text) {
      seed ^= static_cast<unsigned char>(letter);
      seed *= 1099511628211ULL;
    }
    return seed;
  }

  bool FitsGlob(
    std::string_view pattern,
    std::string_view name
  )
  {
    std::size_t p = 0;
    std::size_t n = 0;
    std::size_t star = std::string_view::npos;
    std::size_t resume = 0;
    while (n < name.size()) {
      if (p < pattern.size() && (pattern[p] == '?' || pattern[p] == name[n])) {
        ++p;
        ++n;
      } else if (p < pattern.size() && pattern[p] == '*') {
        star = p++;
        resume = n;
      } else if (star != std::string_view::npos) {
        p = star + 1;
        n = ++resume;
      } else {
        return false;
      }
    }
    while (p < pattern.size() && pattern[p] == '*') {
      ++p;
    }
    return p == pattern.size();
  }

  bool Finds(
    const Glob& glob,
    std::string_view path
  )
  {
    if (!glob.folder.empty()) {
      if (!path.starts_with(glob.folder) || path.size() <= glob.folder.size() || path[glob.folder.size()] != '/') {
        return false;
      }
      path.remove_prefix(glob.folder.size() + 1);
    }
    // Each part of the pattern but the last names a folder; a set of letters in brackets fits like a star.
    const auto fits = [](std::string_view part, const std::string_view name) {
      std::string plain(part);
      for (std::size_t open = plain.find('['); open != std::string::npos; open = plain.find('[')) {
        const std::size_t close = plain.find(']', open);
        plain.replace(open, close == std::string::npos ? std::string::npos : close - open + 1, "*");
      }
      return FitsGlob(plain, name);
    };
    std::string_view pattern = glob.pattern;
    for (std::size_t slash = pattern.find('/'); slash != std::string_view::npos; slash = pattern.find('/')) {
      const std::size_t in_path = path.find('/');
      if (in_path == std::string_view::npos || !fits(pattern.substr(0, slash), path.substr(0, in_path))) {
        return false;
      }
      pattern.remove_prefix(slash + 1);
      path.remove_prefix(in_path + 1);
    }
    const std::size_t last = path.rfind('/');
    if (last != std::string_view::npos && !glob.recurse) {
      return false;
    }
    return fits(pattern, last == std::string_view::npos ? path : path.substr(last + 1));
  }

  void CheckAgainstDisk(
    Graph& graph,
    const Disk& disk
  )
  {
    std::vector<std::int64_t> times(graph.nodes.size(), -2);
    const auto at = [&](const int node) {
      if (times[node] == -2) {
        times[node] = disk.writtenAt(graph.nodes[node]);
      }
      return times[node];
    };
    for (Edge& edge : graph.edges) {
      if (edge.rule.find("_COMPILER__") == std::string::npos || !edge.includesKnown || edge.outputs.empty()) {
        continue;
      }
      const std::int64_t made = at(edge.outputs.front());
      for (const int input : edge.inputs) {
        // A file that the build makes and that is gone is made again before the compile; one of the checkout that
        // is gone was deleted, and the compile may now find another by its name.
        const std::int64_t written = at(input);
        if (made < 0 || written > made || (written < 0 && !graph.nodes[input].starts_with("@build/"))) {
          edge.includesKnown = false;
          break;
        }
      }
    }
    const std::int64_t statements = disk.writtenAt("@build/build.ninja");
    for (const int input : graph.cmakeInputs) {
      if (graph.nodes[input].starts_with("@build/")) {
        continue;
      }
      if (const std::int64_t written = at(input); written < 0) {
        graph.since.push_back({'D', graph.nodes[input]});
      } else if (written > statements) {
        graph.since.push_back({'M', graph.nodes[input]});
      }
    }
    for (const Glob& glob : graph.globs) {
      std::vector<std::string> now;
      for (std::string& path :
           disk.below(glob.folder, glob.recurse || glob.pattern.find('/') != std::string::npos, glob.folders)) {
        if (Finds(glob, path)) {
          now.push_back(std::move(path));
        }
      }
      std::vector<std::string> then = glob.members;
      std::ranges::sort(now);
      std::ranges::sort(then);
      std::vector<std::string> only;
      std::ranges::set_difference(now, then, std::back_inserter(only));
      for (const std::string& path : only) {
        graph.since.push_back({'A', path});
      }
      only.clear();
      std::ranges::set_difference(then, now, std::back_inserter(only));
      for (const std::string& path : only) {
        graph.since.push_back({'D', path});
      }
    }
  }

  std::string NodePath(
    std::string_view path,
    std::string_view sourceRoot,
    std::string_view buildRoot
  )
  {
    const std::string tidy = Tidy(path);
    std::string rest;
    if (Below(tidy, Tidy(buildRoot), rest)) {
      return rest.empty() ? "@build" : "@build/" + rest;
    }
    if (Below(tidy, Tidy(sourceRoot), rest)) {
      return rest;
    }
    return "";
  }

  int Graph::Find(
    std::string_view path
  ) const
  {
    const auto found = std::ranges::find(nodes, path);
    return found == nodes.end() ? -1 : static_cast<int>(found - nodes.begin());
  }

  std::expected<Graph, std::string> ReadBuild(
    const RawBuild& raw
  )
  {
    if (raw.sourceRoot.empty() || raw.buildRoot.empty()) {
      return std::unexpected("the checkout's folder and the build folder have to be named");
    }
    Reader reader(raw);
    ReadStatements(raw.statements, reader);
    if (reader.graph.edges.empty()) {
      return std::unexpected("the build folder's file has no build statement");
    }
    if (reader.graph.cmakeInputs.empty()) {
      return std::unexpected("the build folder's file does not say what CMake read (no RERUN_CMAKE statement)");
    }
    ReadIncludes(raw.includes, reader);
    if (auto tests = ReadTests(raw, reader); !tests) {
      return std::unexpected(tests.error());
    }
    ReadGlobs(raw.globs, reader);
    std::size_t at = 0;
    while (at < raw.parts.size()) {
      std::size_t end = raw.parts.find('\n', at);
      end = end == std::string::npos ? raw.parts.size() : end;
      const std::string line = raw.parts.substr(at, end - at);
      at = end + 1;
      if (const std::size_t space = line.find(' '); space != std::string::npos) {
        std::string target = line.substr(space + 1);
        while (!target.empty() && (target.back() == '\r' || target.back() == ' ')) {
          target.pop_back();
        }
        reader.graph.parts.emplace_back(line.substr(0, space), target);
      }
    }
    for (std::size_t from = 0; from < raw.products.size();) {
      std::size_t end = raw.products.find('\n', from);
      end = end == std::string::npos ? raw.products.size() : end;
      const std::string line = raw.products.substr(from, end - from);
      from = end + 1;
      if (const std::size_t space = line.find(' '); space != std::string::npos) {
        std::string target = line.substr(space + 1);
        while (!target.empty() && (target.back() == '\r' || target.back() == ' ')) {
          target.pop_back();
        }
        reader.graph.products.emplace_back(line.substr(0, space), target);
      }
    }
    return std::move(reader.graph);
  }

  std::string WriteGraph(
    const Graph& graph
  )
  {
    std::string text = "{\"kind\":\"scfa-build-graph\",\"schema\":" + std::to_string(kGraphSchema);
    text += ",\"configuration\":" + Quoted(graph.configuration) + ",\"commit\":" + Quoted(graph.commit);
    text += ",\"tree\":" + Quoted(graph.tree) + ",\"outside\":" + std::to_string(graph.outside) + ",\n\"nodes\":[";
    for (std::size_t index = 0; index < graph.nodes.size(); ++index) {
      text += (index == 0 ? "" : ",\n") + Quoted(graph.nodes[index]);
    }
    text += "],\n\"edges\":[";
    for (std::size_t index = 0; index < graph.edges.size(); ++index) {
      const Edge& edge = graph.edges[index];
      text += index == 0 ? "" : ",\n";
      text += "{\"rule\":" + Quoted(edge.rule) + ",\"out\":\"" + Joined(edge.outputs) + "\",\"in\":\"" +
        Joined(edge.inputs) + "\",\"named\":" + std::to_string(edge.named) + ",\"order\":\"" + Joined(edge.orderOnly) +
        "\",\"command\":\"" + std::to_string(edge.command) +
        "\",\"includes\":" + (edge.includesKnown ? "true" : "false") + ",\"runtime\":\"" + Joined(edge.runtime) + "\"}";
    }
    text += "],\n\"cmake_inputs\":\"" + Joined(graph.cmakeInputs) + "\",\n\"globs\":[";
    for (std::size_t index = 0; index < graph.globs.size(); ++index) {
      const Glob& glob = graph.globs[index];
      text += (index == 0 ? "" : ",") + std::string("{\"folder\":") + Quoted(glob.folder) +
        ",\"pattern\":" + Quoted(glob.pattern) + ",\"recurse\":" + (glob.recurse ? "true" : "false") +
        ",\"folders\":" + (glob.folders ? "true" : "false") + "}";
    }
    text += "],\n\"since\":[";
    for (std::size_t index = 0; index < graph.since.size(); ++index) {
      text += (index == 0 ? "" : ",") + std::string("[") + Quoted(std::string(1, graph.since[index].status)) + "," +
        Quoted(graph.since[index].path) + "]";
    }
    text += "],\n\"tests\":[";
    for (std::size_t index = 0; index < graph.tests.size(); ++index) {
      const Test& test = graph.tests[index];
      text += (index == 0 ? "" : ",\n") + std::string("{\"name\":") + Quoted(test.name) + ",\"command\":[";
      for (std::size_t word = 0; word < test.command.size(); ++word) {
        text += (word == 0 ? "" : ",") + Quoted(test.command[word]);
      }
      text += "],\"labels\":[";
      for (std::size_t label = 0; label < test.labels.size(); ++label) {
        text += (label == 0 ? "" : ",") + Quoted(test.labels[label]);
      }
      text += std::string("],\"disabled\":") + (test.disabled ? "true" : "false") + "}";
    }
    text += "],\n\"parts\":[";
    for (std::size_t index = 0; index < graph.parts.size(); ++index) {
      text += (index == 0 ? "" : ",") + std::string("[") + Quoted(graph.parts[index].first) + "," +
        Quoted(graph.parts[index].second) + "]";
    }
    text += "],\n\"products\":[";
    for (std::size_t index = 0; index < graph.products.size(); ++index) {
      text += (index == 0 ? "" : ",") + std::string("[") + Quoted(graph.products[index].first) + "," +
        Quoted(graph.products[index].second) + "]";
    }
    return text + "]}\n";
  }

  std::expected<Graph, std::string> ReadGraph(
    const std::string& text
  )
  {
    const auto json = online::ParseJson(text);
    if (!json) {
      return std::unexpected("the snapshot is no JSON: " + json.error());
    }
    if (json->String("kind") != "scfa-build-graph") {
      return std::unexpected("the file is no snapshot of a build's graph");
    }
    if (static_cast<int>(json->Number("schema", -1)) != kGraphSchema) {
      return std::unexpected(
        "the snapshot has layout " + json->String("schema") + ", and this reader knows " + std::to_string(kGraphSchema)
      );
    }
    Graph graph;
    graph.configuration = json->String("configuration");
    graph.commit = json->String("commit");
    graph.tree = json->String("tree");
    graph.outside = static_cast<int>(json->Number("outside"));
    const JsonNode* nodes = json->Get("nodes");
    const JsonNode* edges = json->Get("edges");
    if (nodes == nullptr || edges == nullptr || nodes->items.empty() || edges->items.empty()) {
      return std::unexpected("the snapshot has no nodes or no build statements");
    }
    for (const JsonNode& node : nodes->items) {
      graph.nodes.push_back(node.text);
    }
    const int count = static_cast<int>(graph.nodes.size());
    const auto inside = [count](const std::vector<int>& ids) {
      return std::ranges::all_of(ids, [count](const int id) {
        return id >= 0 && id < count;
      });
    };
    for (const JsonNode& item : edges->items) {
      Edge edge;
      edge.rule = item.String("rule");
      edge.outputs = Numbers(item.String("out"));
      edge.inputs = Numbers(item.String("in"));
      edge.named = static_cast<int>(item.Number("named"));
      edge.orderOnly = Numbers(item.String("order"));
      edge.runtime = Numbers(item.String("runtime"));
      const std::string command = item.String("command");
      std::from_chars(command.data(), command.data() + command.size(), edge.command);
      edge.includesKnown = item.Bool("includes");
      if (
        !inside(edge.outputs) || !inside(edge.inputs) || !inside(edge.orderOnly) || !inside(edge.runtime) ||
        edge.named < 0 || edge.named > static_cast<int>(edge.inputs.size())
      ) {
        return std::unexpected("a build statement of the snapshot names a node that it does not have");
      }
      graph.edges.push_back(std::move(edge));
    }
    graph.cmakeInputs = Numbers(json->String("cmake_inputs"));
    if (!inside(graph.cmakeInputs) || graph.cmakeInputs.empty()) {
      return std::unexpected("the snapshot does not say what CMake read");
    }
    if (const JsonNode* globs = json->Get("globs"); globs != nullptr) {
      for (const JsonNode& item : globs->items) {
        graph.globs.push_back(
          {item.String("folder"), item.String("pattern"), item.Bool("recurse"), item.Bool("folders"), {}}
        );
      }
    }
    if (const JsonNode* since = json->Get("since"); since != nullptr) {
      for (const JsonNode& item : since->items) {
        if (
          item.items.size() != 2 || item.items[0].text.size() != 1 ||
          std::string_view("AMD").find(item.items[0].text[0]) == std::string_view::npos
        ) {
          return std::unexpected("the snapshot names a change since its build in a way that nobody reads");
        }
        graph.since.push_back({item.items[0].text[0], item.items[1].text});
      }
    }
    if (const JsonNode* tests = json->Get("tests"); tests != nullptr) {
      for (const JsonNode& item : tests->items) {
        Test test;
        test.name = item.String("name");
        test.disabled = item.Bool("disabled");
        if (const JsonNode* command = item.Get("command"); command != nullptr) {
          for (const JsonNode& word : command->items) {
            test.command.push_back(word.text);
          }
        }
        if (const JsonNode* labels = item.Get("labels"); labels != nullptr) {
          for (const JsonNode& label : labels->items) {
            test.labels.push_back(label.text);
          }
        }
        graph.tests.push_back(std::move(test));
      }
    }
    if (const JsonNode* parts = json->Get("parts"); parts != nullptr) {
      for (const JsonNode& item : parts->items) {
        if (item.items.size() == 2) {
          graph.parts.emplace_back(item.items[0].text, item.items[1].text);
        }
      }
    }
    if (const JsonNode* products = json->Get("products"); products != nullptr) {
      for (const JsonNode& item : products->items) {
        if (item.items.size() == 2) {
          graph.products.emplace_back(item.items[0].text, item.items[1].text);
        }
      }
    }
    return graph;
  }

  std::vector<int> Makers(
    const Graph& graph
  )
  {
    std::vector<int> makers(graph.nodes.size(), -1);
    for (std::size_t index = 0; index < graph.edges.size(); ++index) {
      for (const int output : graph.edges[index].outputs) {
        makers[output] = static_cast<int>(index);
      }
    }
    return makers;
  }

  std::map<int, std::vector<std::string>> TargetNames(
    const Graph& graph
  )
  {
    std::map<int, std::vector<std::string>> names;
    const auto isName = [](const std::string& node) {
      return node.starts_with("@build/") && node.find('/', 7) == std::string::npos &&
        node.find('.', 7) == std::string::npos;
    };
    for (const Edge& edge : graph.edges) {
      if (edge.outputs.size() != 1) {
        continue;
      }
      const std::string& name = graph.nodes[edge.outputs.front()];
      if (edge.rule == "phony" && edge.inputs.size() == 1 && isName(name)) {
        names[edge.inputs.front()].push_back(name.substr(7));
      } else if (edge.rule.find("_LINKER__") != std::string::npos && isName(name)) {
        // A program in the build's top folder whose file has the target's name: there is no other name for it.
        names[edge.outputs.front()].push_back(name.substr(7));
      }
    }
    return names;
  }

  std::vector<Difference> CompareLinks(
    const Graph& before,
    const Graph& after,
    const std::string& target,
    const std::string& afterTarget
  )
  {
    struct Input
    {
      std::string identity;
      std::uint64_t command = 0;
    };
    const auto inputs =
      [](const Graph& graph, const std::string& name, std::vector<Input>& list, std::uint64_t& link) -> bool {
      const std::vector<int> makers = Makers(graph);
      for (const auto& [node, aliases] : TargetNames(graph)) {
        if (std::ranges::find(aliases, name) == aliases.end() || makers[node] < 0) {
          continue;
        }
        const Edge& edge = graph.edges[makers[node]];
        link = edge.command;
        for (int index = 0; index < edge.named; ++index) {
          const int input = edge.inputs[index];
          const int maker = makers[input];
          if (maker >= 0 && IsCompile(graph.edges[maker].rule) && graph.edges[maker].named > 0) {
            // An object is the source it was compiled from: its own path names the target's folder.
            list.push_back({"object of " + graph.nodes[graph.edges[maker].inputs.front()], graph.edges[maker].command});
          } else {
            list.push_back({graph.nodes[input], 0});
          }
        }
        return true;
      }
      return false;
    };
    std::vector<Difference> differences;
    std::vector<Input> left;
    std::vector<Input> right;
    std::uint64_t leftLink = 0;
    std::uint64_t rightLink = 0;
    if (!inputs(before, target, left, leftLink)) {
      return {{"no program", "the first graph links no target " + target}};
    }
    if (!inputs(after, afterTarget, right, rightLink)) {
      return {{"no program", "the second graph links no target " + afterTarget}};
    }
    for (const auto* list : {&left, &right}) {
      std::set<std::string> seen;
      for (const Input& input : *list) {
        if (!seen.insert(input.identity).second) {
          differences.push_back(
            {"linked twice", input.identity + (list == &left ? " in the first" : " in the second")}
          );
        }
      }
    }
    if (left.size() != right.size()) {
      differences.push_back(
        {"number of inputs",
         std::to_string(left.size()) + " in the first, " + std::to_string(right.size()) + " in the second"}
      );
    }
    const auto names = [](const std::vector<Input>& list) {
      std::set<std::string> set;
      for (const Input& input : list) {
        set.insert(input.identity);
      }
      return set;
    };
    const std::set<std::string> leftNames = names(left);
    const std::set<std::string> rightNames = names(right);
    for (const std::string& name : leftNames) {
      if (!rightNames.contains(name)) {
        differences.push_back({"only in the first", name});
      }
    }
    for (const std::string& name : rightNames) {
      if (!leftNames.contains(name)) {
        differences.push_back({"only in the second", name});
      }
    }
    for (std::size_t index = 0; index < std::min(left.size(), right.size()); ++index) {
      if (left[index].identity != right[index].identity) {
        differences.push_back(
          {"order",
           "input " + std::to_string(index + 1) + " is " + left[index].identity + " in the first and " +
             right[index].identity + " in the second"}
        );
        break; // every input behind it is shifted too
      }
    }
    std::map<std::string, std::uint64_t> commands;
    for (const Input& input : left) {
      commands[input.identity] = input.command;
    }
    for (const Input& input : right) {
      if (const auto found = commands.find(input.identity); found != commands.end() && found->second != input.command) {
        differences.push_back({"compiled with other settings", input.identity});
      }
    }
    if (leftLink != rightLink) {
      differences.push_back({"linked with other settings", target});
    }
    return differences;
  }

  std::optional<Work> WorkOf(
    const Graph& graph,
    const std::string& target
  )
  {
    const std::vector<int> makers = Makers(graph);
    std::vector<int> open;
    for (const auto& [node, aliases] : TargetNames(graph)) {
      if (std::ranges::find(aliases, target) != aliases.end() && makers[node] >= 0) {
        open.push_back(makers[node]);
        break;
      }
    }
    if (open.empty()) {
      return std::nullopt;
    }
    Work work;
    std::vector<char> seen(graph.edges.size(), 0);
    seen[open.front()] = 1;
    while (!open.empty()) {
      const Edge& edge = graph.edges[open.back()];
      open.pop_back();
      if (edge.rule != "phony") {
        ++work.statements;
        work.compiles += IsCompile(edge.rule) ? 1 : 0;
      }
      for (const auto* list : {&edge.inputs, &edge.orderOnly}) {
        for (const int node : *list) {
          if (const int maker = makers[node]; maker >= 0 && !seen[maker]) {
            seen[maker] = 1;
            open.push_back(maker);
          }
        }
      }
    }
    return work;
  }
} // namespace scfa::plan

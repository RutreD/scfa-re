// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
/**
 * The planner behind `scfa check --plan`. The command hands it files and reads its answer; it starts no program and
 * asks git nothing itself.
 *
 *     scfa_plan snapshot --source <folder> --build <folder> --statements <file> --includes <file> --tests <file>
 *                        --test-files <file> [--globs <file>] [--parts <file>] [--products <file>]
 *                        --configuration <name> --commit <id> --tree <id> [--live] --out <file>
 *     scfa_plan plan --policy <file> --changes <file> [--graph <file> [--drift <file>]]... [--existing <file>]
 *                    --base <id> --head <id> [--head-tree <id>] [--dirty] [--files <file>] --out <file>
 *     scfa_plan check <plan>
 *     scfa_plan describe <plan>
 *     scfa_plan compare --before <graph> --after <graph> --target <name> [--after-target <name>]
 *     scfa_plan work --graph <graph> --target <name>
 *
 * --live is for a build folder that is in use and may be older than the checkout: the snapshot then says no more
 * than the files on the disk allow (CheckAgainstDisk).
 *
 * Exit: 0; 1 when a plan cannot be used or two links differ; 2 for a line or a file that cannot be read.
 */

#include "plan/Graph.h"
#include "plan/Plan.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace
{
  using namespace scfa::plan;

  bool Read(
    const std::string& file,
    std::string& text
  )
  {
    std::ifstream in(file, std::ios::binary);
    if (!in) {
      std::fprintf(stderr, "scfa_plan: cannot read %s\n", file.c_str());
      return false;
    }
    text.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    return true;
  }

  bool Write(
    const std::string& file,
    const std::string& text
  )
  {
    std::ofstream out(file, std::ios::binary);
    out << text;
    out.close();
    if (!out) {
      std::fprintf(stderr, "scfa_plan: cannot write %s\n", file.c_str());
      return false;
    }
    return true;
  }

  int Fail(
    const std::string& why
  )
  {
    std::fprintf(stderr, "scfa_plan: %s\n", why.c_str());
    return 2;
  }

  /**
   * The words behind the command: each `--name value` once, the flags in `flags` without a value.
   */
  struct Line
  {
    std::map<std::string, std::string> values;
    std::vector<std::pair<std::string, std::string>> graphs; // a snapshot and the file with what changed since
    std::vector<std::string> words;
    std::string error;
  };

  Line ReadLine(
    const int count,
    char** arguments
  )
  {
    Line line;
    for (int index = 2; index < count; ++index) {
      const std::string word = arguments[index];
      if (!word.starts_with("--")) {
        line.words.push_back(word);
      } else if (word == "--dirty" || word == "--live") {
        line.values[word] = "1";
      } else if (index + 1 >= count) {
        line.error = word + " needs a value behind it";
      } else if (word == "--graph") {
        line.graphs.emplace_back(arguments[++index], "");
      } else if (word == "--drift" && !line.graphs.empty()) {
        line.graphs.back().second = arguments[++index];
      } else {
        line.values[word] = arguments[++index];
      }
    }
    return line;
  }

  /**
   * A path of UTF-8 text, on every system.
   */
  std::filesystem::path Path(
    const std::string& text
  )
  {
    return {std::u8string(text.begin(), text.end())};
  }

  /**
   * The files of the two folders as they are now.
   */
  Disk TheDisk(
    const std::string& source,
    const std::string& build
  )
  {
    Disk disk;
    disk.writtenAt = [source, build](const std::string& path) -> std::int64_t {
      const std::string file = path.starts_with("@build/") ? build + "/" + path.substr(7) : source + "/" + path;
      std::error_code error;
      const auto written = std::filesystem::last_write_time(Path(file), error);
      return error ? -1 : static_cast<std::int64_t>(written.time_since_epoch().count());
    };
    disk.below = [source](const std::string& folder, const bool recurse, const bool folders) {
      std::vector<std::string> found;
      const std::filesystem::path top = Path(source + "/" + folder);
      const auto take = [&](const std::filesystem::directory_entry& entry) {
        std::error_code error;
        if (folders || !entry.is_directory(error)) {
          const std::u8string rest = entry.path().lexically_relative(top).generic_u8string();
          found.push_back((folder.empty() ? "" : folder + "/") + std::string(rest.begin(), rest.end()));
        }
      };
      std::error_code error;
      if (recurse) {
        for (std::filesystem::recursive_directory_iterator
               each(top, std::filesystem::directory_options::skip_permission_denied, error),
             end;
             !error && each != end;
             each.increment(error)) {
          take(*each);
        }
      } else {
        for (std::filesystem::directory_iterator each(top, error), end; !error && each != end; each.increment(error)) {
          take(*each);
        }
      }
      return found;
    };
    return disk;
  }

  int RunSnapshot(
    const Line& line
  )
  {
    RawBuild raw;
    const auto value = [&](const char* name) {
      const auto found = line.values.find(name);
      return found == line.values.end() ? std::string() : found->second;
    };
    raw.sourceRoot = value("--source");
    raw.buildRoot = value("--build");
    for (const auto& [name, into] :
         {std::pair{"--statements", &raw.statements},
          std::pair{"--includes", &raw.includes},
          std::pair{"--tests", &raw.testsJson},
          std::pair{"--test-files", &raw.testFiles},
          std::pair{"--globs", &raw.globs},
          std::pair{"--parts", &raw.parts},
          std::pair{"--products", &raw.products}}) {
      if (!value(name).empty() && !Read(value(name), *into)) {
        return 2;
      }
    }
    if (value("--configuration").empty() || value("--commit").empty() || value("--out").empty()) {
      return Fail("snapshot needs --configuration, --commit and --out");
    }
    auto graph = ReadBuild(raw);
    if (!graph) {
      return Fail(graph.error());
    }
    graph->configuration = value("--configuration");
    graph->commit = value("--commit");
    graph->tree = value("--tree");
    if (!value("--live").empty()) {
      CheckAgainstDisk(*graph, TheDisk(raw.sourceRoot, raw.buildRoot));
    }
    int compiles = 0;
    int known = 0;
    for (const Edge& edge : graph->edges) {
      if (edge.rule.find("_COMPILER__") != std::string::npos) {
        ++compiles;
        known += edge.includesKnown ? 1 : 0;
      }
    }
    if (!Write(value("--out"), WriteGraph(*graph))) {
      return 2;
    }
    std::printf(
      "%s: %zu files, %zu build statements, %d of %d compiles with their includes, %zu tests, %zu files that CMake "
      "read, %zu of them or of its lists changed since\n",
      graph->configuration.c_str(),
      graph->nodes.size(),
      graph->edges.size(),
      known,
      compiles,
      graph->tests.size(),
      graph->cmakeInputs.size(),
      graph->since.size()
    );
    return 0;
  }

  int RunPlan(
    const Line& line
  )
  {
    const auto value = [&](const char* name) {
      const auto found = line.values.find(name);
      return found == line.values.end() ? std::string() : found->second;
    };
    Request request;
    std::string text;
    if (!Read(value("--policy"), text)) {
      return 2;
    }
    auto policy = ReadPolicy(text);
    if (!policy) {
      return Fail(policy.error());
    }
    request.policy = std::move(*policy);
    if (!Read(value("--changes"), text)) {
      return 2;
    }
    auto changes = ReadChanges(text);
    if (!changes) {
      return Fail(changes.error());
    }
    request.changes = std::move(*changes);
    if (!value("--existing").empty()) {
      if (!Read(value("--existing"), text)) {
        return 2;
      }
      auto existing = ReadExisting(text);
      if (!existing) {
        return Fail(existing.error());
      }
      request.existing = std::move(*existing);
    }
    for (const auto& [file, drift] : line.graphs) {
      if (!Read(file, text)) {
        return 2;
      }
      auto graph = ReadGraph(text);
      if (!graph) { // a snapshot that cannot be read is no snapshot: that configuration builds everything
        std::fprintf(
          stderr,
          "scfa_plan: %s: %s; its configuration is planned without a graph\n",
          file.c_str(),
          graph.error().c_str()
        );
        continue;
      }
      scfa::plan::Snapshot snapshot{std::move(*graph), {}};
      if (!drift.empty()) {
        if (!Read(drift, text)) {
          return 2;
        }
        auto since = ReadChanges(text);
        if (!since) {
          return Fail(since.error());
        }
        snapshot.drift = std::move(*since);
      }
      request.snapshots.push_back(std::move(snapshot));
    }
    request.base = value("--base");
    request.head = value("--head");
    request.headTree = value("--head-tree");
    request.dirty = !value("--dirty").empty();
    if (!value("--files").empty()) { // `git ls-tree -r --name-only` of the head
      if (!Read(value("--files"), text)) {
        return 2;
      }
      request.filesKnown = true;
      for (std::size_t at = 0; at < text.size();) {
        std::size_t end = text.find('\n', at);
        end = end == std::string::npos ? text.size() : end;
        std::string file = text.substr(at, end - at);
        at = end + 1;
        while (!file.empty() && (file.back() == '\r' || file.back() == ' ')) {
          file.pop_back();
        }
        if (!file.empty()) {
          request.files.push_back(std::move(file));
        }
      }
    }
    if (request.base.empty() || request.head.empty() || value("--out").empty()) {
      return Fail("plan needs --base, --head and --out");
    }
    const std::string plan = MakePlan(request);
    if (!Write(value("--out"), plan)) {
      return 2;
    }
    // The planner's own answer is read back as every other reader would read it.
    if (const std::vector<std::string> errors = CheckPlan(plan); !errors.empty()) {
      for (const std::string& error : errors) {
        std::fprintf(stderr, "scfa_plan: %s\n", error.c_str());
      }
      return 1;
    }
    return 0;
  }
} // namespace

int main(
  int count,
  char** arguments
)
{
  if (count < 2) {
    return Fail("a command is missing: snapshot, plan, check, describe, compare or work");
  }
  const std::string command = arguments[1];
  const Line line = ReadLine(count, arguments);
  if (!line.error.empty()) {
    return Fail(line.error);
  }
  if (command == "snapshot") {
    return RunSnapshot(line);
  }
  if (command == "plan") {
    return RunPlan(line);
  }
  if (command == "check" || command == "describe") {
    std::string text;
    if (line.words.size() != 1 || !Read(line.words.front(), text)) {
      return Fail(command + " takes the plan's file");
    }
    if (command == "check") {
      const std::vector<std::string> errors = CheckPlan(text);
      for (const std::string& error : errors) {
        std::fprintf(stderr, "%s\n", error.c_str());
      }
      return errors.empty() ? 0 : 1;
    }
    const auto described = DescribePlan(text);
    std::fputs((described ? *described : described.error() + "\n").c_str(), described ? stdout : stderr);
    return described ? 0 : 1;
  }
  if (command == "compare") {
    const auto value = [&](const char* name) {
      const auto found = line.values.find(name);
      return found == line.values.end() ? std::string() : found->second;
    };
    std::string before;
    std::string after;
    if (!Read(value("--before"), before) || !Read(value("--after"), after) || value("--target").empty()) {
      return Fail("compare needs --before, --after and --target");
    }
    const auto first = ReadGraph(before);
    const auto second = ReadGraph(after);
    if (!first || !second) {
      return Fail(!first ? first.error() : second.error());
    }
    const std::string other = value("--after-target").empty() ? value("--target") : value("--after-target");
    const std::vector<Difference> differences = CompareLinks(*first, *second, value("--target"), other);
    for (const Difference& difference : differences) {
      std::printf("%s: %s\n", difference.what.c_str(), difference.detail.c_str());
    }
    if (differences.empty()) {
      std::printf(
        "%s links the same inputs in the same order, compiled and linked with the same settings\n",
        value("--target").c_str()
      );
    }
    return differences.empty() ? 0 : 1;
  }
  if (command == "work") {
    const auto target = line.values.find("--target");
    std::string text;
    if (line.graphs.size() != 1 || target == line.values.end() || !Read(line.graphs.front().first, text)) {
      return Fail("work needs --graph and --target");
    }
    const auto graph = ReadGraph(text);
    if (!graph) {
      return Fail(graph.error());
    }
    const std::optional<Work> work = WorkOf(*graph, target->second);
    if (!work) {
      std::printf("%s: the graph builds no such target\n", target->second.c_str());
      return 1;
    }
    std::printf(
      "%s: an empty folder runs %d statements for it, %d of them compiles\n",
      target->second.c_str(),
      work->statements,
      work->compiles
    );
    return 0;
  }
  return Fail("there is no command " + command + ", but snapshot, plan, check, describe, compare and work");
}

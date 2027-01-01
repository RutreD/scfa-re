// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later

// Added in our engine implementation (issue #610): the planner of Plan.h.

#include "plan/Plan.h"

#include "online/Json.h"

#include <algorithm>
#include <deque>
#include <map>
#include <regex>
#include <set>
#include <unordered_map>

namespace scfa::plan
{
  namespace
  {
    using online::JsonArray;
    using online::JsonBool;
    using online::JsonNode;
    using online::JsonNumber;
    using online::JsonObject;
    using online::JsonString;

    const std::vector<std::string> kLevels{"none", "smoke", "core", "extended"};

    int Level(
      const std::string& name
    )
    {
      const auto found = std::ranges::find(kLevels, name);
      return found == kLevels.end() ? -1 : static_cast<int>(found - kLevels.begin());
    }

    bool Fits(
      const std::vector<std::string>& patterns,
      const std::string& path
    )
    {
      static std::map<std::string, std::regex> compiled;
      for (const std::string& pattern : patterns) {
        auto found = compiled.find(pattern);
        if (found == compiled.end()) {
          found = compiled.emplace(pattern, std::regex(pattern, std::regex::ECMAScript | std::regex::optimize)).first;
        }
        if (std::regex_search(path, found->second)) {
          return true;
        }
      }
      return false;
    }

    std::string Ending(
      const std::string& path
    )
    {
      const std::size_t slash = path.rfind('/');
      const std::size_t dot = path.rfind('.');
      if (dot == std::string::npos || (slash != std::string::npos && dot < slash)) {
        return "";
      }
      std::string ending = path.substr(dot);
      std::ranges::transform(ending, ending.begin(), [](const unsigned char letter) {
        return static_cast<char>(std::tolower(letter));
      });
      return ending;
    }

    std::string Name(
      const std::string& path
    )
    {
      const std::size_t slash = path.rfind('/');
      return slash == std::string::npos ? path : path.substr(slash + 1);
    }

    bool IsHeader(
      const std::string& path
    )
    {
      static const std::set<std::string> endings{".h", ".hh", ".hpp", ".hxx", ".inl", ".inc", ".ipp", ".def"};
      return endings.contains(Ending(path));
    }

    bool IsCompiled(
      const std::string& path
    )
    {
      static const std::set<std::string> endings{".c", ".cc", ".cpp", ".cxx", ".m", ".mm", ".asm", ".s", ".rc"};
      return endings.contains(Ending(path));
    }

    bool DescribesBuild(
      const std::string& path
    )
    {
      const std::string name = Name(path);
      return name == "CMakeLists.txt" || name == "CMakePresets.json" || name.ends_with(".cmake") ||
        name.ends_with(".cmake.in");
    }

    bool IsCompile(
      const std::string& rule
    )
    {
      return rule.find("_COMPILER__") != std::string::npos;
    }

    std::string Shown(
      const std::string& node
    )
    {
      return node.starts_with("@build/") ? node.substr(7) : node;
    }

    JsonNode Strings(
      const std::vector<std::string>& texts
    )
    {
      std::vector<JsonNode> items;
      for (const std::string& text : texts) {
        items.push_back(JsonString(text));
      }
      return JsonArray(std::move(items));
    }

    /**
     * Follows changed files through one graph, to everything that is made of them or reads them.
     */
    class Walk
    {
    public:
      explicit Walk(
        const Graph& graph
      )
        : mGraph(graph)
        , mUsers(graph.nodes.size())
        , mFrom(graph.nodes.size(), kNot)
      {
        for (std::size_t index = 0; index < graph.nodes.size(); ++index) {
          mIds.emplace(graph.nodes[index], static_cast<int>(index));
        }
        for (std::size_t index = 0; index < graph.edges.size(); ++index) {
          const Edge& edge = graph.edges[index];
          for (const int input : edge.inputs) {
            mUsers[input].push_back(static_cast<int>(index));
          }
          for (const int folder : edge.runtime) {
            mUsers[folder].push_back(static_cast<int>(index));
            mFolders.insert(folder);
          }
        }
      }

      [[nodiscard]] int Find(
        const std::string& path
      ) const
      {
        const auto found = mIds.find(path);
        return found == mIds.end() ? -1 : found->second;
      }

      /**
       * The build statements that read `node`.
       */
      [[nodiscard]] const std::vector<int>& Users(
        const int node
      ) const
      {
        return mUsers[node];
      }

      /**
       * Whether anything in the graph reads `node`.
       */
      [[nodiscard]] bool IsRead(
        const int node
      ) const
      {
        return !mUsers[node].empty();
      }

      /**
       * The folders and files that a program reads when it runs and that hold `path`.
       */
      [[nodiscard]] std::vector<int> ReadAtRunTime(
        const std::string& path
      ) const
      {
        std::vector<int> folders;
        for (const int folder : mFolders) {
          const std::string& name = mGraph.nodes[folder];
          if (name == "." || path == name || (path.starts_with(name) && path[name.size()] == '/')) {
            folders.push_back(folder);
          }
        }
        return folders;
      }

      /**
       * Reaches everything behind `node`, which stands for the changed file `origin`.
       */
      void From(
        const int node,
        const std::string& origin
      )
      {
        if (mFrom[node] != kNot) {
          return;
        }
        mFrom[node] = kStart;
        mOrigins[node] = origin;
        std::deque<int> open{node};
        while (!open.empty()) {
          const int at = open.front();
          open.pop_front();
          for (const int user : mUsers[at]) {
            for (const int output : mGraph.edges[user].outputs) {
              if (mFrom[output] == kNot) {
                mFrom[output] = at;
                open.push_back(output);
              }
            }
          }
        }
      }

      [[nodiscard]] bool Has(
        const int node
      ) const
      {
        return node >= 0 && mFrom[node] != kNot;
      }

      /**
       * From the changed file to `node`, each step a file that is made of the one before or reads it.
       */
      [[nodiscard]] std::vector<std::string> Chain(
        int node
      ) const
      {
        std::vector<std::string> steps;
        while (node >= 0 && mFrom[node] != kNot) {
          steps.push_back(Shown(mGraph.nodes[node]));
          if (mFrom[node] == kStart) {
            const std::string& origin = mOrigins.at(node);
            if (origin != mGraph.nodes[node]) {
              steps.push_back(origin);
            }
            break;
          }
          node = mFrom[node];
        }
        std::ranges::reverse(steps);
        if (steps.size() > 5) { // the ends say what led where
          steps = {steps[0], steps[1], "...", steps[steps.size() - 2], steps.back()};
        }
        return steps;
      }

    private:
      static constexpr int kNot = -2;
      static constexpr int kStart = -1;
      const Graph& mGraph;
      std::unordered_map<std::string, int> mIds;
      std::vector<std::vector<int>> mUsers;
      std::set<int> mFolders;
      std::vector<int> mFrom;
      std::map<int, std::string> mOrigins;
    };

    struct Flag
    {
      std::string kind;
      std::string path;
      std::string detail;
    };

    JsonNode FlagsJson(
      const std::vector<Flag>& flags
    )
    {
      std::vector<JsonNode> items;
      for (const Flag& flag : flags) {
        items.push_back(JsonObject(
          {{"kind", JsonString(flag.kind)}, {"path", JsonString(flag.path)}, {"detail", JsonString(flag.detail)}}
        ));
      }
      return JsonArray(std::move(items));
    }

    struct Chosen
    {
      std::string name;
      std::string target;
      std::vector<std::string> why;
    };

    struct ConfigurationPlan
    {
      std::string name;
      std::string state = "planned"; // planned, everything, or no-graph
      std::vector<std::string> reasons;
      std::string commit;
      std::string tree;
      int compiles = 0;
      int withoutIncludes = 0;
      std::vector<Chosen> products;
      std::vector<Chosen> tests;
      std::set<std::string> targets;
      std::string replay = "none";
      std::vector<std::string> replayWhy;
      std::vector<Flag> flags;
      std::vector<std::string> notes;
      /**
       * The changed files that reach a test here that runs.
       */
      std::set<std::string> executed;
    };

    /**
     * Starts the walk for one changed file. Returns why the graph no longer holds for it, "" when it does.
     * `unknown` marks the compiles whose includes nobody knows. A file that changed after the snapshot and is no
     * part of the change (`afterBase`) starts no walk: the compiles that read it lose their includes instead, since
     * its new text may include what the old one did not.
     */
    std::string Start(
      const Graph& graph,
      Walk& walk,
      const Policy& policy,
      const Change& change,
      const bool afterBase,
      std::vector<char>& unknown,
      ConfigurationPlan* plan
    )
    {
      const std::string& path = change.path;
      const int node = walk.Find(path);
      if (node >= 0 && std::ranges::find(graph.cmakeInputs, node) != graph.cmakeInputs.end()) {
        return path + " is read by CMake when it writes the build";
      }
      if (DescribesBuild(path)) {
        return path + " describes a build";
      }
      if (change.status != 'M') {
        for (const Glob& glob : graph.globs) {
          if (Finds(glob, path)) {
            return path + " is " + (change.status == 'A' ? "new" : "gone") + " in " +
              (glob.folder.empty() ? "the checkout" : glob.folder) + ", whose files CMake lists by a pattern";
          }
        }
      }
      // What a step of the build writes from the file, where no statement says that the step reads it.
      std::vector<int> made;
      for (const Tie& tie : policy.ties) {
        if (tie.makes.empty() || !Fits(tie.paths, path)) {
          continue;
        }
        for (const std::string& name : tie.makes) {
          int output = walk.Find("@build/" + name);
          if (output < 0) {
            output = walk.Find(name); // a checked-in file that is written from this one
          }
          if (output < 0) {
            return path + " is read by a step of the build that names no input (" + tie.why +
              "), and this build has no " + name;
          }
          made.push_back(output);
        }
      }
      // A new file may be found before one of the same name: whatever reads that one may read this one now.
      std::vector<int> same = made;
      if (change.status == 'A' && IsHeader(path)) {
        const std::string name = "/" + Name(path);
        for (std::size_t other = 0; other < graph.nodes.size(); ++other) {
          if (
            graph.nodes[other].ends_with(name) && graph.nodes[other] != path && walk.IsRead(static_cast<int>(other))
          ) {
            same.push_back(static_cast<int>(other));
          }
        }
      }
      if (afterBase) {
        if (node >= 0) {
          same.push_back(node);
        }
        for (const int read : same) {
          for (const int user : walk.Users(read)) {
            if (IsCompile(graph.edges[user].rule)) {
              unknown[user] = 1;
            }
          }
        }
        return "";
      }
      if (node >= 0 && walk.IsRead(node)) {
        walk.From(node, path);
      }
      for (const int folder : walk.ReadAtRunTime(path)) {
        walk.From(folder, path);
      }
      for (const int output : made) {
        walk.From(output, path);
      }
      if (IsHeader(path)) {
        // Without the compiler's list of a file's includes nothing says that it does not include this one.
        for (std::size_t index = 0; index < graph.edges.size(); ++index) {
          if (unknown[index] != 0 && !graph.edges[index].outputs.empty()) {
            walk.From(graph.edges[index].outputs.front(), path);
          }
        }
        for (const int other : same) {
          walk.From(other, path);
        }
      } else if (IsCompiled(path) && (node < 0 || !walk.IsRead(node)) && plan != nullptr) {
        plan->notes.push_back(path + " is compiled by nothing in this configuration");
      }
      return "";
    }

    ConfigurationPlan PlanConfiguration(
      const Snapshot& snapshot,
      const Request& request
    )
    {
      const Graph& graph = snapshot.graph;
      ConfigurationPlan plan;
      plan.name = graph.configuration;
      plan.commit = graph.commit;
      plan.tree = graph.tree;
      std::vector<char> unknown(graph.edges.size(), 0);
      for (std::size_t index = 0; index < graph.edges.size(); ++index) {
        unknown[index] = IsCompile(graph.edges[index].rule) && !graph.edges[index].includesKnown ? 1 : 0;
      }
      Walk walk(graph);
      for (const std::vector<Change>* since : {&graph.since, &snapshot.drift}) {
        for (const Change& change : *since) {
          const std::string why = Start(graph, walk, request.policy, change, true, unknown, nullptr);
          if (!why.empty()) {
            plan.state = "everything";
            plan.reasons.push_back("since the snapshot: " + why);
          }
        }
      }
      for (const Edge& edge : graph.edges) {
        plan.compiles += IsCompile(edge.rule) ? 1 : 0;
      }
      plan.withoutIncludes = static_cast<int>(std::ranges::count(unknown, static_cast<char>(1)));
      for (const Change& change : request.changes) {
        const std::string why = Start(graph, walk, request.policy, change, false, unknown, &plan);
        if (!why.empty()) {
          plan.state = "everything";
          plan.reasons.push_back(why);
        }
      }
      if (plan.state != "planned") {
        plan.notes.clear();
        return plan;
      }

      const std::vector<int> makers = Makers(graph);
      std::map<int, std::string> names;    // what a program is asked for by: the project's own name where it has two
      std::map<std::string, int> programs; // each name of a target to what it links
      for (const auto& [node, aliases] : TargetNames(graph)) {
        for (const std::string& alias : aliases) {
          programs.emplace(alias, node);
          std::string& name = names[node];
          if (
            name.empty() || (alias.starts_with("scfa_") && !name.starts_with("scfa_")) ||
            (alias.starts_with("scfa_") == name.starts_with("scfa_") && alias < name)
          ) {
            name = alias;
          }
        }
      }
      // A program that plays recorded games and that this graph does not have: nothing then says whether the change
      // reaches it, and "no" would be a guess.
      for (const auto& [part, target] : graph.products) {
        if (
          std::ranges::find(request.policy.replayPrograms, part) != request.policy.replayPrograms.end() &&
          !programs.contains(target)
        ) {
          plan.state = "everything";
          plan.reasons.push_back(
            "the graph has no program " + target + ", which plays recorded games as the part " + part
          );
        }
      }
      if (plan.state != "planned") {
        plan.notes.clear();
        return plan;
      }
      for (const auto& [part, target] : graph.products) {
        const auto found = programs.find(target);
        if (found != programs.end() && walk.Has(found->second)) {
          plan.products.push_back({part, target, walk.Chain(found->second)});
          plan.targets.insert(target);
        }
      }

      const auto origin = [](const std::vector<std::string>& chain) {
        return chain.empty() ? std::string() : chain.front();
      };
      for (const Test& test : graph.tests) {
        std::vector<std::string> why;
        for (const std::string& word : test.command) {
          const int node = walk.Find(word);
          if (walk.Has(node)) {
            why = walk.Chain(node);
            break;
          }
          for (const Change& change : request.changes) { // a file or a folder that the test is started with
            if (word == change.path || (change.path.starts_with(word) && change.path[word.size()] == '/')) {
              why = {change.path, "an argument of the test"};
              break;
            }
          }
          if (!why.empty()) {
            break;
          }
        }
        if (why.empty()) {
          for (const Tie& tie : request.policy.ties) {
            if (std::ranges::find(tie.tests, test.name) == tie.tests.end()) {
              continue;
            }
            for (const Change& change : request.changes) {
              if (Fits(tie.paths, change.path)) {
                why = {change.path, tie.why};
                break;
              }
            }
          }
        }
        if (why.empty()) {
          continue;
        }
        if (test.disabled) {
          plan.flags.push_back({"disabled-test", origin(why), "the test " + test.name + " is switched off"});
          continue;
        }
        std::string target;
        if (!test.command.empty()) {
          if (const auto found = names.find(walk.Find(test.command.front())); found != names.end()) {
            target = found->second;
            plan.targets.insert(target);
          }
        }
        plan.tests.push_back({test.name, target, std::move(why)});
      }
      // A changed test has to reach a test that runs. The walk above keeps only the first file that led to a program,
      // so each changed test is followed alone.
      for (const Change& change : request.changes) {
        if (change.status == 'D' || !change.path.starts_with("tests/") || !IsCompiled(change.path)) {
          continue;
        }
        Walk alone(graph);
        (void)Start(graph, alone, request.policy, change, false, unknown, nullptr);
        for (const Test& test : graph.tests) {
          if (!test.disabled && !test.command.empty() && alone.Has(alone.Find(test.command.front()))) {
            plan.executed.insert(change.path);
            break;
          }
        }
      }
      if (!plan.tests.empty() && programs.contains("scfa_test_watch")) {
        plan.targets.insert("scfa_test_watch"); // ctest is started by it
        if (programs.contains("scfa_stackdump")) {
          plan.targets.insert("scfa_stackdump"); // and it reads the stacks for it on Windows
        }
      }

      // The recorded games: what links into a program that plays them decides their checksums.
      for (const auto& [part, target] : graph.products) {
        if (std::ranges::find(request.policy.replayPrograms, part) == request.policy.replayPrograms.end()) {
          continue;
        }
        const auto found = programs.find(target);
        if (found != programs.end() && walk.Has(found->second)) {
          plan.replay = "core";
          std::vector<std::string> chain = walk.Chain(found->second);
          std::string line;
          for (const std::string& step : chain) {
            line += (line.empty() ? "" : " -> ") + step;
          }
          plan.replayWhy.push_back(line);
        }
      }
      if (plan.replay == "core") {
        Walk extended(graph);
        ConfigurationPlan unused;
        for (const Change& change : request.changes) {
          for (const Module& module : request.policy.modules) {
            if (module.replay == "extended" && Fits(module.paths, change.path)) {
              (void)Start(graph, extended, request.policy, change, false, unknown, &unused);
            }
          }
        }
        for (const auto& [part, target] : graph.products) {
          const auto found = programs.find(target);
          if (
            std::ranges::find(request.policy.replayPrograms, part) != request.policy.replayPrograms.end() &&
            found != programs.end() && extended.Has(found->second)
          ) {
            plan.replay = "extended";
            plan.replayWhy.push_back(
              extended.Chain(found->second).front() + " belongs to a part whose changes need the extended set"
            );
            break;
          }
        }
      }
      return plan;
    }

    std::vector<std::string> ModulesOf(
      const Policy& policy,
      const std::string& path
    )
    {
      std::vector<std::string> modules;
      for (const Module& module : policy.modules) {
        if (Fits(module.paths, path)) {
          modules.push_back(module.name);
        }
      }
      return modules;
    }

    JsonNode ChosenJson(
      const std::vector<Chosen>& chosen,
      const char* key
    )
    {
      std::vector<JsonNode> items;
      for (const Chosen& one : chosen) {
        items.push_back(
          JsonObject({{key, JsonString(one.name)}, {"target", JsonString(one.target)}, {"why", Strings(one.why)}})
        );
      }
      return JsonArray(std::move(items));
    }

    /**
     * Checks an object's members against the keys it may have; `needed` must all be there.
     */
    void CheckKeys(
      const JsonNode& node,
      const std::string& where,
      const std::set<std::string>& allowed,
      std::vector<std::string>& errors
    )
    {
      if (node.kind != JsonNode::Kind::Object) {
        errors.push_back(where + " is no object");
        return;
      }
      std::set<std::string> seen;
      for (const auto& [key, value] : node.members) {
        if (!allowed.contains(key)) {
          errors.push_back(where + " has the unknown key " + key);
        }
        if (!seen.insert(key).second) {
          errors.push_back(where + " has the key " + key + " twice");
        }
      }
      for (const std::string& key : allowed) {
        if (!seen.contains(key)) {
          errors.push_back(where + " lacks " + key);
        }
      }
    }

    bool IsStrings(
      const JsonNode* node
    )
    {
      return node != nullptr && node->kind == JsonNode::Kind::Array &&
        std::ranges::all_of(node->items, [](const JsonNode& item) {
        return item.kind == JsonNode::Kind::String;
      });
    }
  } // namespace

  std::expected<Policy, std::string> ReadPolicy(
    const std::string& text
  )
  {
    const auto json = online::ParseJson(text);
    if (!json) {
      return std::unexpected("the policy is no JSON: " + json.error());
    }
    if (json->String("kind") != "scfa-plan-policy") {
      return std::unexpected("the file is no policy of the planner");
    }
    Policy policy;
    policy.version = static_cast<int>(json->Number("version"));
    if (policy.version < 1) {
      return std::unexpected("the policy has no version");
    }
    const auto strings = [&](const JsonNode& node, const std::string& key, std::vector<std::string>& into) {
      if (const JsonNode* list = node.Get(key); list != nullptr) {
        for (const JsonNode& item : list->items) {
          into.push_back(item.text);
        }
      }
    };
    strings(*json, "configurations", policy.configurations);
    strings(*json, "replay_programs", policy.replayPrograms);
    strings(*json, "prose", policy.prose);
    strings(*json, "planner", policy.planner);
    if (const JsonNode* modules = json->Get("modules"); modules != nullptr) {
      for (const JsonNode& item : modules->items) {
        Module module;
        module.name = item.String("name");
        module.replay = item.String("replay");
        strings(item, "paths", module.paths);
        if (module.name.empty() || module.paths.empty()) {
          return std::unexpected("a module of the policy has no name or no paths");
        }
        policy.modules.push_back(std::move(module));
      }
    }
    if (const JsonNode* ties = json->Get("ties"); ties != nullptr) {
      for (const JsonNode& item : ties->items) {
        Tie tie;
        tie.why = item.String("why");
        strings(item, "paths", tie.paths);
        strings(item, "tests", tie.tests);
        strings(item, "makes", tie.makes);
        if (tie.why.empty() || tie.paths.empty() || (tie.tests.empty() && tie.makes.empty())) {
          return std::unexpected(
            "a tie of the policy lacks its paths, its reason, or both its tests and what it makes"
          );
        }
        policy.ties.push_back(std::move(tie));
      }
    }
    if (policy.configurations.empty() || policy.modules.empty() || policy.replayPrograms.empty()) {
      return std::unexpected("the policy names no configurations, no modules or no programs that play recorded games");
    }
    try {
      for (const Module& module : policy.modules) {
        (void)Fits(module.paths, "");
      }
      (void)Fits(policy.prose, "");
      (void)Fits(policy.planner, "");
      for (const Tie& tie : policy.ties) {
        (void)Fits(tie.paths, "");
      }
    } catch (const std::regex_error& error) {
      return std::unexpected(std::string("a pattern of the policy is no regular expression: ") + error.what());
    }
    return policy;
  }

  std::expected<std::vector<Change>, std::string> ReadChanges(
    const std::string& text
  )
  {
    std::vector<Change> changes;
    std::set<std::string> seen;
    std::size_t at = 0;
    while (at < text.size()) {
      std::size_t end = text.find('\n', at);
      end = end == std::string::npos ? text.size() : end;
      std::string line = text.substr(at, end - at);
      at = end + 1;
      while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) {
        line.pop_back();
      }
      if (line.empty()) {
        continue;
      }
      const std::size_t tab = line.find('\t');
      if (tab != 1 || std::string_view("AMD").find(line[0]) == std::string_view::npos || line.size() < 3) {
        return std::unexpected("this is no line of `git diff --name-status --no-renames`: " + line);
      }
      Change change{line[0], line.substr(2)};
      std::ranges::replace(change.path, '\\', '/');
      if (seen.insert(change.path).second) {
        changes.push_back(std::move(change));
      }
    }
    return changes;
  }

  std::expected<Existing, std::string> ReadExisting(
    const std::string& text
  )
  {
    Existing existing;
    if (text.empty()) {
      return existing;
    }
    const auto json = online::ParseJson(text);
    if (!json) {
      return std::unexpected("what today's rules ask is no JSON: " + json.error());
    }
    if (const JsonNode* replay = json->Get("replay"); replay != nullptr) {
      existing.replay = replay->String("level");
      existing.replayWhy = replay->String("why");
      if (Level(existing.replay) < 0) {
        return std::unexpected("today's rules ask for the unknown set of recorded games " + existing.replay);
      }
    }
    if (const JsonNode* checks = json->Get("checks"); checks != nullptr) {
      for (const JsonNode& item : checks->items) {
        existing.checks.push_back({item.String("name"), item.Bool("runs"), item.String("why")});
      }
    }
    return existing;
  }

  std::string MakePlan(
    const Request& request
  )
  {
    std::vector<std::string> reasons;
    bool everything = false;
    std::set<std::string> known; // every path that some graph names
    for (const Snapshot& snapshot : request.snapshots) {
      known.insert(snapshot.graph.nodes.begin(), snapshot.graph.nodes.end());
    }

    std::vector<JsonNode> changes;
    std::set<std::string> modules;
    bool onlyProse = !request.changes.empty();
    std::vector<std::string> own; // the changed files of the planner itself
    for (const Change& change : request.changes) {
      const std::vector<std::string> of = ModulesOf(request.policy, change.path);
      modules.insert(of.begin(), of.end());
      bool named = known.contains(change.path);
      for (const Tie& tie : request.policy.ties) { // what a step of the build reads is no prose
        named = named || (!tie.makes.empty() && Fits(tie.paths, change.path));
      }
      std::string kind = "other";
      if (DescribesBuild(change.path)) {
        kind = "build-description";
      } else if (IsCompiled(change.path)) {
        kind = change.path.starts_with("tests/") ? "test-source" : "source";
      } else if (IsHeader(change.path)) {
        kind = "header";
      } else if (named) {
        kind = "build-input";
      } else if (Fits(request.policy.prose, change.path)) {
        kind = "prose";
      }
      onlyProse = onlyProse && kind == "prose";
      if (Fits(request.policy.planner, change.path)) {
        own.push_back(change.path);
      }
      if (of.empty() && kind != "prose" && !named) {
        everything = true;
        reasons.push_back(
          "nothing says what " + change.path + " can affect: no graph names it and no part of the policy holds it"
        );
      }
      changes.push_back(JsonObject(
        {{"path", JsonString(change.path)},
         {"status", JsonString(std::string(1, change.status))},
         {"kind", JsonString(kind)},
         {"modules", Strings(of)}}
      ));
    }

    if (!own.empty()) {
      everything = true;
      std::string names = own[0];
      for (std::size_t index = 1; index < own.size() && index < 3; ++index) {
        names += ", " + own[index];
      }
      if (own.size() > 3) {
        names += " and " + std::to_string(own.size() - 3) + " more";
      }
      reasons.push_back(
        names + (own.size() == 1 ? " is" : " are") +
        " part of the planner or of what it reads, and a plan may not judge itself"
      );
    }

    // A tie that fits no file was written for a path that has moved since: what it tied is no longer followed.
    if (request.filesKnown) {
      for (const Tie& tie : request.policy.ties) {
        if (std::ranges::none_of(request.files, [&](const std::string& file) {
          return Fits(tie.paths, file);
        })) {
          everything = true;
          reasons.push_back(
            "the policy ties " + tie.paths.front() + " to what reads it (" + tie.why +
            "), and no file of the checkout fits: the policy is out of date"
          );
        }
      }
    }

    std::vector<ConfigurationPlan> plans;
    for (const std::string& name : request.policy.configurations) {
      const auto found = std::ranges::find_if(request.snapshots, [&](const Snapshot& snapshot) {
        return snapshot.graph.configuration == name;
      });
      if (found == request.snapshots.end()) {
        ConfigurationPlan plan;
        plan.name = name;
        plan.state = onlyProse ? "planned" : "no-graph";
        if (onlyProse) {
          plan.notes.emplace_back("without a graph: only text for people changed, which no build reads");
        } else {
          plan.reasons.emplace_back("no snapshot of this configuration's graph was given");
        }
        plans.push_back(std::move(plan));
      } else {
        plans.push_back(PlanConfiguration(*found, request));
      }
    }
    for (const Snapshot& snapshot : request.snapshots) {
      if (
        std::ranges::find(request.policy.configurations, snapshot.graph.configuration) ==
        request.policy.configurations.end()
      ) {
        everything = true;
        reasons.push_back(
          "the policy has no configuration " + snapshot.graph.configuration + ", whose graph was given"
        );
      }
    }
    if (everything) {
      for (ConfigurationPlan& plan : plans) {
        ConfigurationPlan widened;
        widened.name = plan.name;
        widened.state = "everything";
        widened.reasons = {"see the plan's reasons"};
        widened.commit = plan.commit;
        widened.tree = plan.tree;
        plan = std::move(widened);
      }
    }

    // A changed test has to run somewhere. Where every configuration is planned and none runs it, nobody would notice.
    std::vector<Flag> flags;
    const bool allPlanned = std::ranges::all_of(plans, [](const ConfigurationPlan& plan) {
      return plan.state == "planned";
    });
    for (const Change& change : request.changes) {
      if (change.status == 'D' || !change.path.starts_with("tests/") || !IsCompiled(change.path)) {
        continue;
      }
      const bool runs = std::ranges::any_of(plans, [&](const ConfigurationPlan& plan) {
        return plan.executed.contains(change.path);
      });
      if (!runs && allPlanned) {
        flags.push_back({"test-without-a-run", change.path, "no configuration runs a test that is built of it"});
      } else if (!runs) {
        flags.push_back(
          {"test-run-not-shown",
           change.path,
           "no planned configuration runs it, and those that build everything were not looked into"}
        );
      }
    }

    int selected = 0;
    int derived = 0;
    bool derivedKnown = true;
    std::vector<std::string> replayWhy;
    std::vector<JsonNode> configurations;
    for (const ConfigurationPlan& plan : plans) {
      selected += static_cast<int>(plan.targets.size() + plan.tests.size());
      if (plan.state == "planned") {
        derived = std::max(derived, Level(plan.replay));
        for (const std::string& why : plan.replayWhy) {
          replayWhy.push_back(plan.name + ": " + why);
        }
      } else {
        derivedKnown = false;
      }
      configurations.push_back(JsonObject({
        {"name", JsonString(plan.name)},
        {"state", JsonString(plan.state)},
        {"reasons", Strings(plan.reasons)},
        {"graph",
         JsonObject(
           {{"commit", JsonString(plan.commit)},
            {"tree", JsonString(plan.tree)},
            {"compiles", JsonNumber(plan.compiles)},
            {"without_includes", JsonNumber(plan.withoutIncludes)}}
         )},
        {"products", ChosenJson(plan.products, "part")},
        {"tests", ChosenJson(plan.tests, "name")},
        {"targets", Strings({plan.targets.begin(), plan.targets.end()})},
        {"replay",
         JsonObject(
           {{"level", JsonString(plan.state == "planned" ? plan.replay : "unknown")}, {"why", Strings(plan.replayWhy)}}
         )},
        {"flags", FlagsJson(plan.flags)},
        {"notes", Strings(plan.notes)},
      }));
    }

    // What today's rules ask stays, and the graph may only add to it. Where a configuration is not planned, the
    // graph says nothing about the simulation, so the core set is asked for.
    const int existing = Level(request.existing.replay);
    int fromGraph = derivedKnown ? derived : std::max(derived, Level("core"));
    if (!derivedKnown) { // and the extended set where the change lies in a part that asks for it
      for (const Change& change : request.changes) {
        for (const Module& module : request.policy.modules) {
          if (module.replay == "extended" && Fits(module.paths, change.path) && fromGraph < Level("extended")) {
            fromGraph = Level("extended");
            replayWhy.push_back(change.path + " belongs to " + module.name + ", whose changes need the extended set");
          }
        }
      }
    }
    const int required = std::max(existing, fromGraph);
    if (!derivedKnown) {
      replayWhy.emplace_back("a configuration is not planned, so nothing shows that the simulation is out of reach");
    }
    if (existing < 0) {
      replayWhy.emplace_back("today's rules were not read, so they add nothing here");
    }

    std::string nothing;
    const bool anyUnplanned = !allPlanned;
    if (request.changes.empty()) {
      nothing = "nothing changed";
    } else if (selected == 0 && !anyUnplanned) {
      nothing = onlyProse ? "only text for people changed"
                          : "no changed file reaches a program or a test of a planned configuration";
    }

    std::vector<JsonNode> checks;
    for (const Existing::Check& check : request.existing.checks) {
      checks.push_back(
        JsonObject({{"name", JsonString(check.name)}, {"runs", JsonBool(check.runs)}, {"why", JsonString(check.why)}})
      );
    }
    return online::ToJson(JsonObject({
             {"kind", JsonString("scfa-check-plan")},
             {"schema", JsonNumber(kPlanSchema)},
             {"policy", JsonNumber(request.policy.version)},
             {"base", JsonString(request.base)},
             {"head", JsonString(request.head)},
             {"head_tree", JsonString(request.headTree)},
             {"dirty", JsonBool(request.dirty)},
             {"everything", JsonBool(everything)},
             {"reasons", Strings(reasons)},
             {"nothing_because", JsonString(nothing)},
             {"changes", JsonArray(std::move(changes))},
             {"modules", Strings({modules.begin(), modules.end()})},
             {"configurations", JsonArray(std::move(configurations))},
             {"checks", JsonArray(std::move(checks))},
             {"replay",
              JsonObject(
                {{"existing", JsonString(request.existing.replay)},
                 {"existing_why", JsonString(request.existing.replayWhy)},
                 {"derived", JsonString(derivedKnown ? kLevels[derived] : "unknown")},
                 {"required", JsonString(kLevels[std::max(required, 0)])},
                 {"why", Strings(replayWhy)}}
              )},
             {"flags", FlagsJson(flags)},
           })) +
      "\n";
  }

  std::vector<std::string> CheckPlan(
    const std::string& text
  )
  {
    std::vector<std::string> errors;
    const auto json = online::ParseJson(text);
    if (!json) {
      return {"the plan is no JSON: " + json.error()};
    }
    CheckKeys(
      *json,
      "the plan",
      {"kind",
       "schema",
       "policy",
       "base",
       "head",
       "head_tree",
       "dirty",
       "everything",
       "reasons",
       "nothing_because",
       "changes",
       "modules",
       "configurations",
       "checks",
       "replay",
       "flags"},
      errors
    );
    if (!errors.empty()) {
      return errors;
    }
    if (json->String("kind") != "scfa-check-plan") {
      errors.emplace_back("the file is no plan of a check");
    }
    if (static_cast<int>(json->Number("schema", -1)) != kPlanSchema) {
      errors.push_back(
        "the plan has layout " + json->String("schema") + ", and this reader knows " + std::to_string(kPlanSchema)
      );
    }
    if (json->Number("policy", 0) < 1) {
      errors.emplace_back("the plan names no version of the policy");
    }
    if (json->String("head").empty() || json->String("base").empty()) {
      errors.emplace_back("the plan does not say between which commits it was made");
    }
    for (const char* key : {"reasons", "modules"}) {
      if (!IsStrings(json->Get(key))) {
        errors.push_back(std::string("the plan's ") + key + " are no list of texts");
      }
    }
    static const std::set<std::string> kinds{
      "prose", "build-description", "source", "header", "test-source", "build-input", "other"
    };
    const JsonNode& changes = *json->Get("changes");
    for (const JsonNode& change : changes.items) {
      CheckKeys(change, "a change", {"path", "status", "kind", "modules"}, errors);
      if (!kinds.contains(change.String("kind"))) {
        errors.push_back("a change is of the unknown kind " + change.String("kind"));
      }
      if (
        change.String("path").empty() || std::string("AMD").find(change.String("status")) == std::string::npos ||
        change.String("status").size() != 1
      ) {
        errors.emplace_back("a change has no path or no status");
      }
    }
    static const std::set<std::string> states{"planned", "everything", "no-graph"};
    static const std::set<std::string> levels{"none", "smoke", "core", "extended", "unknown"};
    const JsonNode& configurations = *json->Get("configurations");
    if (configurations.kind != JsonNode::Kind::Array || configurations.items.empty()) {
      errors.emplace_back("the plan has no configuration");
    }
    int selected = 0;
    bool allPlanned = true;
    for (const JsonNode& configuration : configurations.items) {
      const std::string where = "the configuration " + configuration.String("name");
      CheckKeys(
        configuration,
        where,
        {"name", "state", "reasons", "graph", "products", "tests", "targets", "replay", "flags", "notes"},
        errors
      );
      if (!errors.empty()) {
        return errors;
      }
      const std::string state = configuration.String("state");
      if (!states.contains(state)) {
        errors.push_back(where + " has the unknown state " + state);
      }
      allPlanned = allPlanned && state == "planned";
      if (state != "planned" && configuration.Get("reasons")->items.empty()) {
        errors.push_back(where + " is not planned and does not say why");
      }
      if (
        state != "planned" &&
        (!configuration.Get("tests")->items.empty() || !configuration.Get("targets")->items.empty())
      ) {
        errors.push_back(where + " is not planned and still chooses tests or targets");
      }
      CheckKeys(
        *configuration.Get("graph"), where + "'s graph", {"commit", "tree", "compiles", "without_includes"}, errors
      );
      CheckKeys(*configuration.Get("replay"), where + "'s recorded games", {"level", "why"}, errors);
      if (!levels.contains(configuration.Get("replay")->String("level"))) {
        errors.push_back(where + " asks for an unknown set of recorded games");
      }
      for (const JsonNode& test : configuration.Get("tests")->items) {
        CheckKeys(test, where + "'s test", {"name", "target", "why"}, errors);
        if (test.String("name").empty() || !IsStrings(test.Get("why")) || test.Get("why")->items.empty()) {
          errors.push_back(where + " chooses a test without a name or without a reason");
        }
      }
      for (const JsonNode& product : configuration.Get("products")->items) {
        CheckKeys(product, where + "'s program", {"part", "target", "why"}, errors);
        if (product.String("target").empty() || !IsStrings(product.Get("why")) || product.Get("why")->items.empty()) {
          errors.push_back(where + " chooses a program without a target or without a reason");
        }
      }
      if (
        !IsStrings(configuration.Get("targets")) || !IsStrings(configuration.Get("reasons")) ||
        !IsStrings(configuration.Get("notes"))
      ) {
        errors.push_back(where + " has a list that is not made of texts");
      }
      selected +=
        static_cast<int>(configuration.Get("targets")->items.size() + configuration.Get("tests")->items.size());
    }
    const JsonNode& replay = *json->Get("replay");
    CheckKeys(replay, "the plan's recorded games", {"existing", "existing_why", "derived", "required", "why"}, errors);
    if (errors.empty()) {
      if (
        !levels.contains(replay.String("derived")) || Level(replay.String("required")) < 0 ||
        (replay.String("existing") != "unknown" && Level(replay.String("existing")) < 0)
      ) {
        errors.emplace_back("the plan asks for an unknown set of recorded games");
      } else if (
        Level(replay.String("required")) < Level(replay.String("existing")) ||
        Level(replay.String("required")) < Level(replay.String("derived"))
      ) {
        errors.emplace_back("the plan asks for fewer recorded games than today's rules or than the graph");
      }
    }
    for (const JsonNode& check : json->Get("checks")->items) {
      CheckKeys(check, "a check", {"name", "runs", "why"}, errors);
    }
    for (const JsonNode& flag : json->Get("flags")->items) {
      CheckKeys(flag, "a flag", {"kind", "path", "detail"}, errors);
    }
    // A plan that asks for nothing has to say why, or an empty run would be green for a change nobody looked at.
    const bool everything = json->Bool("everything");
    if (everything && json->Get("reasons")->items.empty()) {
      errors.emplace_back("the plan asks for everything and does not say why");
    }
    if (everything && allPlanned) {
      errors.emplace_back("the plan asks for everything, and its configurations are planned all the same");
    }
    if (selected == 0 && allPlanned && json->String("nothing_because").empty()) {
      errors.emplace_back("the plan chooses nothing and does not say why");
    }
    if (selected > 0 && !json->String("nothing_because").empty()) {
      errors.emplace_back("the plan chooses something and says that there is nothing to choose");
    }
    return errors;
  }

  std::expected<std::string, std::string> DescribePlan(
    const std::string& text
  )
  {
    if (const std::vector<std::string> errors = CheckPlan(text); !errors.empty()) {
      std::string all = "The plan cannot be used, so everything has to run:";
      for (const std::string& error : errors) {
        all += "\n  " + error;
      }
      return std::unexpected(all);
    }
    const JsonNode json = *online::ParseJson(text);
    const auto joined = [](const JsonNode* list, const std::string& between) {
      std::string all;
      for (const JsonNode& item : list->items) {
        all += (all.empty() ? "" : between) + item.text;
      }
      return all;
    };
    std::string out = "Plan for " + std::to_string(json.Get("changes")->items.size()) + " changed files, " +
      json.String("base").substr(0, 9) + ".." + json.String("head").substr(0, 9) +
      (json.Bool("dirty") ? " and what is not committed" : "") + "\n";
    if (!json.Get("modules")->items.empty()) {
      out += "Parts: " + joined(json.Get("modules"), ", ") + "\n";
    }
    if (json.Bool("everything")) {
      out += "Everything runs, because " + joined(json.Get("reasons"), "; ") + "\n";
    }
    if (!json.String("nothing_because").empty()) {
      out += "Nothing is built or tested: " + json.String("nothing_because") + "\n";
    }
    for (const JsonNode& configuration : json.Get("configurations")->items) {
      const std::string state = configuration.String("state");
      out += "\n" + configuration.String("name") + ": ";
      if (state != "planned") {
        out += "everything, because " + joined(configuration.Get("reasons"), "; ") + "\n";
        continue;
      }
      out += std::to_string(configuration.Get("products")->items.size()) + " programs, " +
        std::to_string(configuration.Get("tests")->items.size()) +
        " tests, recorded games: " + configuration.Get("replay")->String("level") + "\n";
      for (const JsonNode& product : configuration.Get("products")->items) {
        out += "  builds " + product.String("part") + " (" + product.String("target") +
          "): " + joined(product.Get("why"), " -> ") + "\n";
      }
      std::size_t shown = 0;
      for (const JsonNode& test : configuration.Get("tests")->items) {
        if (++shown > 12) {
          out += "  ... and " + std::to_string(configuration.Get("tests")->items.size() - 12) + " more tests\n";
          break;
        }
        out += "  runs " + test.String("name") + ": " + joined(test.Get("why"), " -> ") + "\n";
      }
      for (const JsonNode& flag : configuration.Get("flags")->items) {
        out += "  ! " + flag.String("kind") + ": " + flag.String("path") + ", " + flag.String("detail") + "\n";
      }
      for (const JsonNode& note : configuration.Get("notes")->items) {
        out += "  note: " + note.text + "\n";
      }
      const double compiles = configuration.Get("graph")->Number("compiles");
      const double without = configuration.Get("graph")->Number("without_includes");
      if (without > 0) {
        out += "  note: " + std::to_string(static_cast<int>(without)) + " of " +
          std::to_string(static_cast<int>(compiles)) +
          " compiles have no recorded includes, so a changed header counts for each of them\n";
      }
    }
    const JsonNode& replay = *json.Get("replay");
    out += "\nRecorded games: " + replay.String("required") + " (today's rules: " + replay.String("existing") +
      ", the graph: " + replay.String("derived") + ")\n";
    for (const JsonNode& why : replay.Get("why")->items) {
      out += "  " + why.text + "\n";
    }
    std::string runs;
    std::string skipped;
    for (const JsonNode& check : json.Get("checks")->items) {
      std::string& list = check.Bool("runs") ? runs : skipped;
      list += (list.empty() ? "" : ", ") + check.String("name");
    }
    if (!runs.empty() || !skipped.empty()) {
      out += "Checks that their own paths start: " + (runs.empty() ? std::string("none") : runs) + "\n";
    }
    for (const JsonNode& flag : json.Get("flags")->items) {
      out += "! " + flag.String("kind") + ": " + flag.String("path") + ", " + flag.String("detail") + "\n";
    }
    return out;
  }
} // namespace scfa::plan

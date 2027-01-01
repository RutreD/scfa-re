// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
//
// Guards the workflow that looks whether each workflow of a pull request is connected to `scfa check`, and
// that runs the tests of this folder, both for each pull request. Its look fails when these tests no longer run, and
// these fail when it is gone or switched off. The guards are found by what they run.
//
// Engine addition: https://github.com/Draiget/scfa-re/issues/610

#include "Rules.h"

#include <algorithm>
#include <optional>
#include <ranges>
#include <sstream>
#include <string_view>
#include <utility>

namespace
{
  using namespace rules;

  constexpr const char* kLook = "cmake -P cmake/launch/check-files.cmake";
  constexpr const char* kProof = "cmake -DPROVE=ON -P cmake/launch/check-files.cmake";
  constexpr const char* kRules =
    "ctest --test-dir build/linux-clang-x64-release-plain --output-on-failure --no-tests=error -j 4 -R \"^launch_\"";
  /**
   * The file, from the root of the checkout, in which the condition of the jobs that check has its one place.
   */
  constexpr const char* kConditions = "cmake/launch/workflows.cmake";
  /**
   * What that condition has to come to, written once more on purpose: each run here, and in a fork a start by hand
   * alone. With other words there, a push to a fork could start every check, or a pull request here none.
   */
  constexpr const char* kWhoMayStart =
    "github.repository == 'Draiget/scfa-re' || github.event_name == 'workflow_dispatch'";
  constexpr const char* kOnPurpose =
    "CONTRIBUTING.md, \"How to connect a check\", says how to change this rule on purpose";

  /**
   * A commented-out step counts as gone. A quoted scalar can contain both a `#` and a secret reference. A line with `#`
   * that names a secret stays: inside a block of text (`run: |`) it is no comment, and GitHub puts the secret there.
   * Not by one std::regex, as with FieldOf below: a quoted text of 400 signs is too long for the library of Windows.
   */
  std::string WithoutComments(
    const std::string& yaml
  )
  {
    static const std::regex secret(R"(\$\{\{[^\n]*\bsecrets\b)", std::regex::icase);
    std::string plain;
    for (std::size_t at = 0; at < yaml.size();) {
      const char sign = yaml[at];
      if (sign == '\'' || sign == '"') {
        std::size_t end = at + 1;
        while (end < yaml.size() && yaml[end] != sign && yaml[end] != '\n') {
          const bool escape = sign == '"' && yaml[end] == '\\' && end + 1 < yaml.size() && yaml[end + 1] != '\n';
          end += escape ? 2 : 1;
        }
        const bool closed = end < yaml.size() && yaml[end] == sign; // else an apostrophe, or it goes on below
        end = closed ? end + 1 : at + 1;
        plain.append(yaml, at, end - at);
        at = end;
        continue;
      }
      if (at == 0 || sign == '\n' || sign == ' ') {
        const std::size_t hash = yaml.find_first_not_of(' ', at + (sign == '\n' ? 1 : 0));
        if (hash != std::string::npos && yaml[hash] == '#') {
          const std::string line = yaml.substr(hash, std::min(yaml.find('\n', hash), yaml.size()) - hash);
          if (!std::regex_search(line, secret)) {
            at = hash + line.size();
            continue;
          }
        }
      }
      plain += sign;
      ++at;
    }
    return plain;
  }

  /**
   * The condition of each job that checks a pull request, from its one place, cmake/launch/workflows.cmake. "" when it
   * is gone or no longer says what kWhoMayStart says.
   */
  std::string CheckCondition(
    const Texts& texts
  )
  {
    static const std::regex row(
      R"re(function\(scfa_check_condition out\)\n  set\(\$\{out\} "([^"]+)" PARENT_SCOPE\))re"
    );
    const auto file = texts.find(kConditions);
    std::smatch found;
    if (file == texts.end() || !std::regex_search(file->second, found, row)) {
      return "";
    }
    return found[1] == kWhoMayStart ? found[1].str() : "";
  }

  /**
   * The workflow that runs `command` as a step, "" without one.
   */
  std::string WorkflowThatRuns(
    const Texts& texts,
    const std::string& command
  )
  {
    for (const auto& [file, text] : texts) {
      if (file.starts_with(".github/workflows/") && WithoutComments(text).contains("- run: " + command + "\n")) {
        return file;
      }
    }
    return "";
  }

  /**
   * The three steps run for each pull request, and nothing switches them off. A list of paths would have to name every
   * file that a rule reads: a pull request that changed only a workflow, a guide or the mode of a script started none
   * of these rules (https://github.com/Draiget/scfa-re/issues/825). A run for each push to master comes on top of them.
   */
  Breaches WaysPastTheCheck(
    const Texts& texts
  )
  {
    const std::string why =
      "what breaks a rule, such as a version in a workflow or one that `scfa check` does not know, would go "
      "unseen until somebody else's pull request fails";
    Breaches breaches;
    for (const char* const command : {kLook, kProof, kRules}) {
      const std::string file = WorkflowThatRuns(texts, command);
      if (file.empty()) {
        breaches.push_back(
          {".github/workflows", 1, std::string("no workflow runs `") + command + "`", why, kOnPurpose}
        );
        continue;
      }
      static const std::regex master(R"(\n  push:\n    branches: \[master\](?=\n))");
      const std::string text = std::regex_replace(WithoutComments(texts.at(file)), master, "");
      if (!std::regex_search(text, std::regex(R"(\n  pull_request: *\n+(  )?[a-z])"))) {
        breaches.push_back({file, 1, "not each pull request starts it", why, kOnPurpose});
      }
      static const std::regex off(
        R"(\n *(?:- )?(if: [^\n]*|continue-on-error: [^\n]*|paths-ignore:|branches[a-z-]*:))"
      );
      for (std::sregex_iterator it(text.begin(), text.end(), off), end; it != end; ++it) {
        if ((*it)[1].str() != "if: " + CheckCondition(texts)) {
          breaches.push_back({file, 1, "`" + (*it)[1].str() + "` can switch it off", why, kOnPurpose});
        }
      }
    }
    return breaches;
  }

  /**
   * Workflows that check a pull request and still run in this repository alone.
   * - `change-plan.yml` plans by the graphs that this repository's builds of master keep. A fork has none, so its plan
   *   there would always be everything.
   */
  const std::set<std::string> kHereAloneOnPurpose = {".github/workflows/change-plan.yml"};

  /**
   * A job of a workflow, read from its text without comments: two spaces before its name, four before its fields, as
   * the linters of this repository keep every workflow.
   */
  struct Job
  {
    std::string name;
    std::string condition; ///< its `if`; empty when it has none
    std::string needs;     ///< the jobs that it waits for, as they are written; left out with any of them
    bool trusted = false;  ///< it has a secret or a right to write, so it may run in this repository alone
    std::string steps;     ///< the lines under `steps`
  };

  /**
   * A top-level `||` can bypass the repository check. An `||` inside another term is safe.
   */
  bool HereAlone(
    std::string_view condition
  )
  {
    constexpr std::string_view here = "github.repository == 'Draiget/scfa-re'";
    if (condition.starts_with("${{ ") && condition.ends_with(" }}")) {
      condition.remove_prefix(4);
      condition.remove_suffix(3);
    }
    bool quoted = false;
    int depth = 0;
    bool guarded = false;
    std::size_t start = 0;
    for (std::size_t i = 0; i < condition.size(); ++i) {
      const char ch = condition[i];
      if (ch == '\'') {
        quoted = !quoted;
      } else if (!quoted) {
        if (ch == '(') {
          ++depth;
        } else if (ch == ')') {
          --depth;
        } else if (depth == 0 && condition.substr(i).starts_with("||")) {
          return false;
        } else if (depth == 0 && condition.substr(i).starts_with(" && ")) {
          guarded |= condition.substr(start, i - start) == here;
          i += 3;
          start = i + 1;
        }
      }
    }
    return !quoted && depth == 0 && (guarded || condition.substr(start) == here);
  }

  /**
   * A key of a YAML map with all that belongs to it.
   */
  struct Field
  {
    std::size_t at;    ///< where its line begins
    std::size_t end;   ///< behind its last line
    std::string line;  ///< what stands behind the colon
    std::string below; ///< the lines under it, each with the line break before it
  };

  /**
   * The first `key` that stands `depth` spaces deep. Lines under it that are empty or stand deeper belong to it, and a
   * list may begin right below the key. Line by line and not by std::regex: that one calls itself for each repetition,
   * and with a whole workflow the library of Windows runs out of its stack.
   */
  std::optional<Field> FieldOf(
    const std::string& text,
    const std::string_view key,
    const std::size_t depth
  )
  {
    const auto lineAt = [&](const std::size_t from) {
      return std::string_view(text).substr(from, std::min(text.find('\n', from), text.size()) - from);
    };
    for (std::size_t at = 0; at < text.size();) {
      const std::string_view line = lineAt(at);
      if (line.find_first_not_of(' ') == depth) {
        std::string_view rest = line.substr(depth);
        const char quote = rest.front() == '"' || rest.front() == '\'' ? rest.front() : '\0';
        rest.remove_prefix(quote != '\0' ? 1 : 0);
        bool found = rest.starts_with(key);
        rest.remove_prefix(found ? key.size() : 0);
        if (found && quote != '\0') {
          found = rest.starts_with(quote);
          rest.remove_prefix(found ? 1 : 0);
        }
        const std::size_t colon = found ? rest.find_first_not_of(' ') : std::string_view::npos;
        if (colon != std::string_view::npos && rest[colon] == ':') {
          const std::size_t below = at + line.size();
          std::size_t end = below;
          while (end < text.size()) {
            const std::string_view next = lineAt(end + 1);
            const std::size_t deep = next.find_first_not_of(' ');
            const bool list = deep == depth && next.substr(deep).starts_with("- ");
            if (deep != std::string_view::npos && deep <= depth && !list) {
              break;
            }
            end += 1 + next.size();
          }
          return Field{at, end, std::string(rest.substr(colon + 1)), text.substr(below, end - below)};
        }
      }
      at += line.size() + 1;
    }
    return std::nullopt;
  }

  std::string Trimmed(
    const std::string& text
  )
  {
    const std::size_t first = text.find_first_not_of(" \n");
    return first == std::string::npos ? "" : text.substr(first, text.find_last_not_of(" \n") + 1 - first);
  }

  std::vector<Job> JobsOf(
    const std::string& workflow
  )
  {
    static const std::regex kJob(R"(\n  ["']?([\w-]+)["']?: *([^\n]*))");
    static const std::regex kFolded(R"( *>[-+]? *)");
    static const std::regex kFold(R"(\n +)");
    static const std::regex kWrites(R"(:\s*["']?write\b|\bwrite-all\b)");
    static const std::regex kRightsAlias(R"((^|\s)\*[\w-]+)");
    static const std::regex kSecret(R"(\$\{\{(?:'(?:''|[^'])*'|[^'}]|\}(?!\}))*?\bsecrets\b)", std::regex::icase);
    static const std::regex kJobField(R"(\n    [^ \n])");
    static const std::regex kPrivilegedField(R"(\n    ["']?(secrets|environment|uses)["']? *:)");
    const std::optional<Field> block = FieldOf(workflow, "jobs", 0);
    if (!block || !Trimmed(block->line).empty()) {
      return {};
    }
    const auto mayWrite = [](const std::string& text, const std::size_t depth, const bool otherwise) {
      const std::optional<Field> rights = FieldOf(text, "permissions", depth);
      if (!rights) {
        return otherwise;
      }
      const std::string named = rights->line + rights->below;
      return std::regex_search(named, kWrites) || std::regex_search(named, kRightsAlias);
    };
    // Without a word on rights a job gets the repository's own choice, which may be to write.
    const std::string top = workflow.substr(0, block->at) + "\n" + workflow.substr(block->end);
    const bool allMayWrite = mayWrite(top, 0, true);
    const bool allHaveSecrets = std::regex_search(top, kSecret);
    const std::string& text = block->below;
    std::vector<Job> jobs;
    for (std::sregex_iterator it(text.begin(), text.end(), kJob), end; it != end; ++it) {
      const auto next = std::next(it);
      const auto from = static_cast<std::size_t>(it->position());
      const std::string own =
        text.substr(from, next == end ? std::string::npos : static_cast<std::size_t>(next->position()) - from);
      std::string condition;
      if (const std::optional<Field> field = FieldOf(own, "if", 4)) {
        condition = std::regex_match(field->line, kFolded)
          ? Trimmed(std::regex_replace(Trimmed(field->below), kFold, " "))
          : Trimmed(field->line);
      }
      const std::optional<Field> needs = FieldOf(own, "needs", 4);
      const std::optional<Field> steps = FieldOf(own, "steps", 4);
      // A caller can pass secrets and an environment can supply them. Both are privileged even with a read token.
      jobs.push_back(
        {(*it)[1],
         std::move(condition),
         needs ? needs->line + needs->below : "",
         (*it).length(2) != 0 || !std::regex_search(own, kJobField) || allHaveSecrets ||
           std::regex_search(own, kSecret) || std::regex_search(own, kPrivilegedField) || mayWrite(own, 4, allMayWrite),
         steps ? steps->below : ""}
      );
    }
    return jobs;
  }

  void CompareForkGuide(
    const Texts& checkout,
    std::set<std::string> unavailable,
    Breaches& breaches
  )
  {
    constexpr const char* file = "CONTRIBUTING.md";
    constexpr std::string_view heading = "\n### Workflows you cannot run by hand in a fork\n";
    static const std::regex row(R"(\n- \*\*([^*\n]+)\*\*: [^\n]+)");
    const auto guide = checkout.find(file);
    const std::size_t start = guide == checkout.end() ? std::string::npos : guide->second.find(heading);
    if (start != std::string::npos) {
      const std::size_t afterHeading = start + heading.size();
      const std::size_t end = guide->second.find("\n#", afterHeading);
      const std::string list = guide->second.substr(afterHeading, end - afterHeading);
      for (std::sregex_iterator it(list.begin(), list.end(), row), last; it != last; ++it) {
        if (unavailable.erase((*it)[1]) == 0) {
          breaches.push_back(
            {file,
             0,
             "extra workflow in the fork list: " + (*it)[1].str(),
             "the list must match Actions",
             "Remove its row"}
          );
        }
      }
    }
    for (const auto& name : unavailable) {
      breaches.push_back(
        {file,
         0,
         "missing workflow in the fork list: " + name,
         "the list must match Actions",
         "Add its name and reason"}
      );
    }
  }

  /**
   * The jobs of the workflows of a pull request that start for others than they should. One that only checks has the
   * condition of cmake/launch/workflows.cmake, so that a contributor can start it by hand in a fork, and a trial there
   * needs no other commit than the one that is tried. One with a secret or a right to write runs in this repository
   * alone.
   */
  Breaches JobsWithAnotherCondition(
    const Texts& checkout
  )
  {
    const std::string why =
      "a check that cannot be tried in a fork is tried in a pull request, where all others wait for it";
    const std::string condition = CheckCondition(checkout);
    if (condition.empty()) {
      return {
        {kConditions,
         0,
         "scfa_check_condition no longer says who may start a check",
         "no pull request is checked",
         kOnPurpose}
      };
    }
    static const std::regex kResultOfAnother(R"(needs\.[\w.-]+ [!=]= '[^'|]*')");
    static const std::regex kEventMap(R"(^[ \n]*\n  ["']?[a-z_]+["']? *:)");
    static const std::regex kPullRequest(R"(\n  ["']?pull_request["']? *:)");
    static const std::regex kPrivilegedEvent(R"(\n  ["']?(pull_request_target|workflow_run)["']? *:)");
    static const std::regex kDispatch(R"(\n  ["']?workflow_dispatch["']? *:)");
    static const std::regex kName(R"((?:^|\n)name: ([^\n]+))");
    Breaches breaches;
    std::set<std::string> unavailable;
    int seen = 0;
    for (const auto& [file, text] : checkout) {
      if (!file.starts_with(".github/workflows/") || !(file.ends_with(".yml") || file.ends_with(".yaml"))) {
        continue;
      }
      const std::string plain = WithoutComments(text);
      const std::optional<Field> on = FieldOf(plain, "on", 0);
      const std::string events = on ? on->below : "";
      if (!on || !Trimmed(on->line).empty() || !std::regex_search(events, kEventMap)) {
        breaches.push_back(
          {file,
           0,
           "the workflow needs an event map",
           "the fork rule must read each event",
           "Write each event on its own line, indented two spaces"}
        );
        continue;
      }
      const bool pullRequest = std::regex_search(events, kPullRequest);
      const bool dispatch = std::regex_search(events, kDispatch);
      const std::vector<Job> jobs = JobsOf(plain);
      if (jobs.empty()) {
        breaches.push_back(
          {file, 0, "no jobs found", "the fork rule must read each job", "Write each job in its own block"}
        );
        continue;
      }
      if (!dispatch || std::ranges::all_of(jobs, [](const Job& job) {
        return HereAlone(job.condition);
      })) {
        std::smatch name;
        unavailable.insert(std::regex_search(plain, name, kName) ? name[1].str() : file);
      }
      if (!pullRequest && !dispatch && !std::regex_search(events, kPrivilegedEvent)) {
        continue;
      }
      bool checks = false;
      for (const Job& job : jobs) {
        const std::string named = "the job `" + job.name + "` ";
        if (job.trusted) {
          if (!HereAlone(job.condition)) {
            breaches.push_back(
              {file,
               0,
               named + "can use a secret or a right to write, and can start in a fork",
               "it may write there or need credentials from upstream",
               "Require github.repository == 'Draiget/scfa-re' in its condition"}
            );
          }
          continue;
        }
        if (!pullRequest || kHereAloneOnPurpose.contains(file)) {
          continue;
        }
        checks = true;
        ++seen;
        const auto here = std::ranges::find_if(jobs, [&](const Job& other) {
          return other.trusted && std::regex_search(job.needs, std::regex("\\b" + other.name + "\\b"));
        });
        if (here != jobs.end()) {
          breaches.push_back(
            {file, 0, named + "waits for `" + here->name + "`, which runs in this repository alone", why, "Part them"}
          );
        }
        const std::string both = "(" + condition + ") && ";
        // The result of a job that it needs may be asked beside the condition, or alone: when that job is left out, so
        // is this one. A job that runs always asks for itself.
        const bool right = job.condition == condition || job.condition == "always() && (" + condition + ")" ||
          (!job.needs.empty() && (job.condition.empty() || std::regex_match(job.condition, kResultOfAnother))) ||
          (!job.needs.empty() && job.condition.starts_with(both) &&
           std::regex_match(job.condition.substr(both.size()), kResultOfAnother));
        if (!right) {
          breaches.push_back(
            {file,
             0,
             named + "only checks, and its condition is `" + job.condition + "`",
             why,
             "Take the words of scfa_check_condition"}
          );
        }
      }
      if (checks && !dispatch) {
        breaches.push_back({file, 0, "nobody can start it by hand", why, "Add `workflow_dispatch:` to what starts it"});
      }
    }
    if (seen < 20) {
      breaches.push_back({kConditions, 0, "the jobs that check are no longer found", why, "Read them anew here"});
    }
    CompareForkGuide(checkout, std::move(unavailable), breaches);
    return breaches;
  }

  /**
   * The steps that start a file of this repository in a job that has not fetched it. A job begins in an empty folder.
   */
  Breaches StepsWithoutTheRepository(
    const Texts& checkout
  )
  {
    static const std::regex kFetches(R"(^ *(- )?uses: actions/checkout@|^ *- \*checkout$)");
    static const std::regex kStarts(
      R"re((?:^|[\s;&|(])(?:(?:bash|sh|node|python3?|pwsh|source|-P|-File) +["']?(?:\./)?([\w.-]+(?:/[\w.-]+)+)|(?:run: |run: [|>]-? *)?\./([\w.-]+(?:/[\w.-]+)*)))re"
    );
    Breaches breaches;
    int seen = 0;
    for (const auto& [file, text] : checkout) {
      if (!file.starts_with(".github/workflows/")) {
        continue;
      }
      for (const Job& job : JobsOf(WithoutComments(text))) {
        bool fetched = false;
        for (const auto part : std::views::split(job.steps, '\n')) {
          const std::string line(part.begin(), part.end());
          fetched |= std::regex_search(line, kFetches);
          std::smatch started;
          if (!std::regex_search(line, started, kStarts)) {
            continue;
          }
          const std::string path = started[1].matched ? started[1] : started[2];
          if (!std::filesystem::is_regular_file(kSource / path)) {
            continue;
          }
          ++seen;
          if (!fetched) {
            breaches.push_back(
              {file,
               0,
               "the job `" + job.name + "` starts " + path + " and has not fetched the repository",
               "the file is not there, and the job fails each time",
               "Put a step with actions/checkout before it, as the other jobs have it"}
            );
          }
        }
      }
    }
    if (seen < 20) {
      breaches.push_back(
        {".github/workflows",
         0,
         "the steps that start a file of the repository are no longer found",
         "a job without the repository would go unseen",
         "Read them anew here"}
      );
    }
    return breaches;
  }

  TEST(
    CheckRules,
    AJobFetchesTheRepositoryBeforeItStartsAFileOfIt
  )
  {
    ExpectKept(StepsWithoutTheRepository);
  }

  TEST(
    CheckRules,
    AJobFetchesTheRepositoryBeforeItStartsAFileOfIt_FindsEachOther
  )
  {
    constexpr const char* file = ".github/workflows/planted.yml";
    const auto with = [&](const std::string& steps) {
      Texts planted = Checkout();
      planted[file] =
        "name: Planted\non:\n  workflow_dispatch:\njobs:\n  tell:\n    runs-on: ubuntu-latest\n    steps:\n" + steps;
      return planted;
    };
    const auto found = [&](const std::string& steps) {
      ExpectFound(StepsWithoutTheRepository, with(steps), file, "has not fetched the repository");
    };
    const auto kept = [&](const std::string& steps) {
      const Breaches breaches = StepsWithoutTheRepository(with(steps));
      EXPECT_TRUE(breaches.empty()) << Tell(breaches);
    };
    const std::string fetch = "      - uses: actions/checkout@v7\n";
    for (const std::string command :
         {"bash .github/scripts/raise-tools.sh",
          "node .github/scripts/commit-lint.js \"$TITLE\"",
          "cmake -DPROVE=ON -P cmake/launch/check-files.cmake",
          "./scfa check docs",
          "cd . && ./scfa check docs"}) {
      SCOPED_TRACE(command);
      const std::string step = "      - run: " + command + "\n";
      const std::string block =
        "      - name: Several\n        run: |\n          echo first\n          " + command + "\n";
      found(step);
      found(block);
      found(step + fetch);
      kept(fetch + step);
      kept(fetch + block);
      kept("      - *checkout\n" + step); // the step of another job, by its name
    }
    kept("      - run: gh attestation verify x --signer-workflow .github/workflows/docs.yml\n");
    kept("      - run: bash built/elsewhere.sh\n");
  }

  TEST(
    CheckRules,
    TheCheckOfTheWorkflowsFindsTheEndOfALongQuotedText
  )
  {
    const std::string line = "run: '" + std::string(20'000, 'a') + "' \"# \\\" " + std::string(20'000, 'b') + "\"";
    EXPECT_EQ(WithoutComments(line + " # gone\n# gone too\nname: 'it''s # here'"), line + "\nname: 'it''s # here'");
  }

  TEST(
    CheckRules,
    ACheckStartsByHandInAFork
  )
  {
    ExpectKept(JobsWithAnotherCondition);
  }

  TEST(
    CheckRules,
    ACheckStartsByHandInAFork_FindsEachOther
  )
  {
    const std::string condition = CheckCondition(Checkout());
    ASSERT_FALSE(condition.empty());
    const auto expect = [](const char* file, const std::string& from, const std::string& to, const std::string& part) {
      SCOPED_TRACE(file + (": " + to));
      ExpectFound(JobsWithAnotherCondition, Planted(Checkout(), file, from, to), file, part);
    };
    const char* const small = ".github/workflows/simspeed.yml";
    const char* const parts = ".github/workflows/x87-reference.yml";
    const char* const trusted = ".github/workflows/docs.yml";
    const std::string own = "\n    if: " + condition + "\n";
    const char* const checks = "only checks";
    expect(small, own, "\n    if: github.repository == 'Draiget/scfa-re'\n", checks);
    expect(small, own, "\n", checks);
    expect(small, own, "\n    if: false\n", checks);
    expect(small, own, "\n    if: (" + condition + ") && false\n", checks);
    expect(small, own, "\n    if: " + condition + " || true\n", checks);
    // Without the brackets the second half is asked of a start by hand alone.
    expect(parts, "(" + condition + ") &&", condition + " &&", checks);
    expect(small, "\n  workflow_dispatch:", "\n  repository_dispatch:", "nobody can start it by hand");

    const char* const writes = "a right to write";
    expect(small, own, own + "    permissions: write-all\n", writes);
    expect(small, own, own + "    permissions:\n      contents: write\n", writes);
    expect(small, own, own + "    permissions: {contents: \"write\"}\n", writes);
    expect(
      trusted,
      "\njobs:\n",
      "\njobs:\n  links:\n    needs: [pages]\n    permissions:\n      contents: read\n",
      "runs in this repository alone"
    );
    expect(small, "\non:\n", "\non: [pull_request]\n", "needs an event map");
    const std::string here = "\n    if: github.repository == 'Draiget/scfa-re'";
    expect(trusted, here + "\n", own, writes);
    expect(trusted, here + "\n", here + " || github.ref == 'refs/heads/master'\n", writes);
    expect(trusted, here + "\n", "\n", writes);
    expect(".github/workflows/pr-labels.yml", here + "\n", own, writes);
    expect(".github/workflows/pr-guards.yml", here + "\n", own, writes);

    const char* const who = "no longer says who may start a check";
    expect(kConditions, condition, "github.event_name == 'workflow_dispatch'", who);
    expect(kConditions, condition, "false", who);
    expect(kConditions, "'workflow_dispatch'", "'push'", who);
  }

  TEST(
    CheckRules,
    APrivilegedJobCannotStartInAFork
  )
  {
    constexpr const char* file = ".github/workflows/planted.yml";
    const auto workflow = [](const std::string& event, const std::string& top, const std::string& job) {
      const char* filters = event == "workflow_run" ? "    workflows: [Example]\n    types: [completed]\n" : "";
      return "name: Planted\non:\n  " + event + ":\n" + filters + "  workflow_dispatch:\n" + top +
        "jobs:\n  check:\n    if: " + kWhoMayStart + "\n" + job;
    };
    const std::string read = "permissions: {contents: read}\n";
    const std::string step = "    runs-on: ubuntu-latest\n    steps:\n      - run: echo check\n";
    const auto expect = [&](const std::string& event, const std::string& top, const std::string& job) {
      Texts planted = Checkout();
      planted[file] = workflow(event, top, job);
      SCOPED_TRACE(planted.at(file));
      ExpectFound(JobsWithAnotherCondition, planted, file, "can start in a fork");
    };
    for (const char* expression : {"secrets.X", "secrets['X']", "secrets[\"X\"]", "toJSON(secrets)"}) {
      expect("pull_request", read, step + "        env:\n          X: ${{ " + expression + " }}\n");
    }
    expect("pull_request", read, "    env:\n      X: ${{ secrets.X }}\n" + step);
    expect("pull_request", read, "    env:\n      X: \"prefix # ${{ secrets.X }}\"\n" + step);
    expect("pull_request", read + "env:\n  X: ${{ secrets.X }}\n", step);
    expect(
      "pull_request",
      read,
      step + "  other:\n    if: github.repository == 'Draiget/scfa-re'\n" + step + "env:\n  X: ${{ secrets.X }}\n"
    );
    expect("pull_request", read, "    secrets: inherit\n    uses: ./.github/workflows/called.yml\n");
    expect("pull_request", read, "    uses: owner/repo/.github/workflows/called.yml@ref\n");
    expect("pull_request", read, "    environment: deploy\n" + step);
    expect("pull_request", "permissions: write-all\n", step);
    expect("pull_request", "permissions: {\"contents\":\"write\"}\n", step);
    expect("pull_request", read, "    permissions: write-all\n" + step);
    expect(
      "pull_request",
      read,
      "    permissions:\n      contents: write\n" + step + "        env:\n          TOKEN: ${{ github.token }}\n"
    );
    expect("pull_request_target", read, "    permissions:\n      pull-requests: write\n" + step);
    // Every depth and an empty line are the same to YAML.
    expect("pull_request", read, "    permissions:\n     contents: write\n" + step);
    expect("pull_request", read, "    permissions:\n\n      contents: write\n" + step);
    expect("pull_request", "permissions:\n\n  contents: write\n", step);
    // In a block of text `#` begins no comment for GitHub.
    expect("pull_request", read, "    env:\n      X: |\n        # ${{ secrets.X }}\n" + step);
    expect("workflow_run", read, step + "        env:\n          X: ${{ secrets['X'] }}\n");

    Texts kept = Checkout();
    kept[file] = workflow(
      "pull_request",
      "permissions: write-all\n",
      "    permissions: read-all\n" + step + "        env:\n          TOKEN: ${{ github.token }}\n"
    );
    const Breaches breaches = JobsWithAnotherCondition(kept);
    EXPECT_TRUE(breaches.empty()) << Tell(breaches);
  }

  TEST(
    CheckRules,
    TheForkGuideFindsMissingAndExtraWorkflows
  )
  {
    constexpr const char* guide = "CONTRIBUTING.md";
    const Texts renamed = Planted(Checkout(), guide, "\n- **Format**: ", "\n- **Network model**: ");
    ExpectFound(JobsWithAnotherCondition, renamed, guide, "missing workflow in the fork list: Format");
    ExpectFound(JobsWithAnotherCondition, renamed, guide, "extra workflow in the fork list: Network model");
  }

  TEST(
    CheckRules,
    NothingGoesPastTheCheckOfTheWorkflows
  )
  {
    ExpectKept(WaysPastTheCheck);
  }

  TEST(
    CheckRules,
    NothingGoesPastTheCheckOfTheWorkflows_FindsEachWay
  )
  {
    const std::string file = WorkflowThatRuns(Checkout(), kLook);
    ASSERT_FALSE(file.empty());
    Texts gone = Checkout();
    gone.erase(file);
    ExpectFound(WaysPastTheCheck, gone, ".github/workflows", kLook);
    ExpectFound(WaysPastTheCheck, gone, ".github/workflows", kProof);
    ExpectFound(WaysPastTheCheck, gone, ".github/workflows", kRules);
    for (const char* const command : {kLook, kProof, kRules}) {
      const Texts without = Planted(Checkout(), file, std::string("- run: ") + command + "\n", "- run: true\n");
      ExpectFound(WaysPastTheCheck, without, ".github/workflows", command);
      const Texts ignored = Planted(Checkout(), file, std::string(command) + "\n", std::string(command) + " || true\n");
      ExpectFound(WaysPastTheCheck, ignored, ".github/workflows", command);
    }
    for (const char* const filter : {"paths: [\"src/**\"]", "paths:\n      - \"**\"", "branches: [master]"}) {
      const std::string all = "  pull_request:\n";
      ExpectFound(WaysPastTheCheck, Planted(Checkout(), file, all, all + "    " + filter + "\n"), file, "not each");
    }
    ExpectFound(WaysPastTheCheck, Planted(Checkout(), file, "  pull_request:", "  schedule:"), file, "not each");
    for (const char* const word :
         {"if: false",
          "if: github.actor == 'somebody'",
          "if: github.event_name == 'workflow_dispatch'",
          "continue-on-error: true",
          "paths-ignore:",
          "branches:",
          "branches-ignore:"}) {
      ExpectFound(WaysPastTheCheck, Planted(Checkout(), file, "", std::string("\n    ") + word + "\n"), file, word);
    }
  }

  /**
   * The linters of the workflows know the shell and not the words of a program, so a line that ctest refuses would show
   * only when its job runs, and a memory job on master runs a day later. ctest reads each line here and lists only.
   */
  Breaches TestCommandsThatDoNotStart(
    const Texts& checkout
  )
  {
    constexpr const char* kUnseen = "a job that starts no test finds no fault";
    static const std::regex start(R"(^ *(?:- )?(?:run: *)?(?:\S*/)?ctest +(-.*)$)");
    static const std::regex folder(R"(--test-dir +\S+)");
    Breaches breaches;
    static const std::regex registered(R"re(\badd_test\(\s*NAME +"?([\w.-]+))re");
    static const std::regex selected(R"re(-R +["']?\^([\w.-]+)\$?(["']|\s|$))re");
    std::set<std::string> tests;
    for (const auto& [file, text] : checkout) {
      if (file.ends_with("CMakeLists.txt") || file.ends_with(".cmake")) {
        for (std::sregex_iterator it(text.begin(), text.end(), registered), end; it != end; ++it) {
          tests.insert((*it)[1]);
        }
      }
    }
    int seen = 0;
    for (const auto& [file, text] : checkout) {
      if (!file.starts_with(".github/") || !file.ends_with(".yml")) {
        continue;
      }
      std::istringstream lines(text);
      int number = 0;
      for (std::string line; std::getline(lines, line);) {
        ++number;
        std::smatch found;
        if (!std::regex_search(line, found, start)) {
          continue;
        }
        ++seen;
        std::string words = found[1];
        if (std::smatch one; std::regex_search(words, one, selected) && !tests.contains(one[1])) {
          breaches.push_back(
            {file,
             number,
             "no CMakeLists.txt registers the test " + one[1].str(),
             kUnseen,
             "Register it with add_test."}
          );
        }
        const std::string all = "--no-tests=error";
        if (const auto at = words.find(all); at == std::string::npos) {
          breaches.push_back(
            {file, number, "ctest without --no-tests=error", kUnseen, "Add it: no test is no success."}
          );
        } else {
          words.erase(at, all.size()); // the build of this test need not have those of another system
        }
        words = std::regex_replace(words, folder, "");
        const std::string said = Output("ctest --test-dir \"" SCFA_TEST_BUILD "\" -N " + words);
        if (
          said.contains("ended with a failure") || said.contains("Error") || said.contains("RegularExpression") ||
          !said.contains("Total Tests")
        ) {
          breaches.push_back(
            {file, number, "ctest refuses its words: " + said.substr(0, 300), kUnseen, "Start it as it stands."}
          );
        }
      }
    }
    if (seen < 5) {
      breaches.push_back({".github", 0, "this rule no longer sees the lines of ctest", kUnseen, "Mend this rule."});
    }
    return breaches;
  }

  /**
   * Why the parts of the test <name> in <ctest>, what `ctest --show-only=json-v1` says of them, leave a case out, or
   * "". GoogleTest gives each case to one of GTEST_TOTAL_SHARDS parts, so each part has to be there with the same
   * total.
   */
  std::string PartsLeftOut(
    const std::string& ctest,
    const std::string& name = "launch"
  )
  {
    const auto all = [&](const std::string& pattern) {
      std::multiset<int> numbers;
      const std::regex wanted(pattern);
      for (std::sregex_iterator it(ctest.begin(), ctest.end(), wanted), end; it != end; ++it) {
        numbers.insert(std::stoi((*it)[1]));
      }
      return numbers;
    };
    const std::multiset<int> parts = all("\"name\" : \"" + name + "_(\\d+)\"");
    const std::multiset<int> totals = all(R"re("GTEST_TOTAL_SHARDS=(\d+)")re");
    const std::multiset<int> indexes = all(R"re("GTEST_SHARD_INDEX=(\d+)")re");
    if (parts.empty()) {
      return "ctest has no part of " + name;
    }
    const int count = static_cast<int>(parts.size());
    if (std::cmp_not_equal(totals.count(count), count) || totals.size() != parts.size()) {
      return "not every part divides the cases by " + std::to_string(count);
    }
    std::multiset<int> wanted;
    for (int index = 0; index < count; ++index) {
      wanted.insert(index);
    }
    return indexes == wanted ? "" : "a part is there twice or not at all";
  }

  TEST(
    CheckRules,
    ThePartsOfLaunchHaveEachCase
  )
  {
    const std::string said =
      Output("ctest --test-dir \"" SCFA_TEST_BUILD "\" --show-only=json-v1 -R \"^launch_[0-9]+$\"");
    EXPECT_EQ(PartsLeftOut(said), "") << said;
    // The others in parts (cmake/ScfaTestParts.cmake). Not every build has their programs.
    for (const std::string name : {"math_dump", "online", "lua_gc"}) {
      const std::string of =
        Output("ctest --test-dir \"" SCFA_TEST_BUILD "\" --show-only=json-v1 -R \"^" + name + "_[0-9]+$\"");
      if (of.contains("\"" + name + "_")) {
        EXPECT_EQ(PartsLeftOut(of, name), "") << of;
      }
    }
  }

  TEST(
    CheckRules,
    ThePartsOfLaunchHaveEachCase_FindsEachWithout
  )
  {
    const auto part = [](const int name, const int total, const int index) {
      return "\"name\" : \"launch_" + std::to_string(name) + "\", \"GTEST_TOTAL_SHARDS=" + std::to_string(total) +
        "\", \"GTEST_SHARD_INDEX=" + std::to_string(index) + "\"\n";
    };
    EXPECT_EQ(PartsLeftOut(part(1, 2, 0) + part(2, 2, 1)), "");
    EXPECT_NE(PartsLeftOut(""), "");
    EXPECT_NE(PartsLeftOut(part(1, 2, 0)), "") << "a part that is gone";
    EXPECT_NE(PartsLeftOut(part(1, 2, 0) + part(2, 2, 0)), "") << "one part twice";
    EXPECT_NE(PartsLeftOut(part(1, 2, 0) + part(2, 3, 1)), "") << "another total";
    EXPECT_NE(PartsLeftOut(part(1, 2, 0) + "\"name\" : \"launch_2\"\n"), "") << "a part without its number";
    EXPECT_NE(PartsLeftOut(part(1, 2, 0) + part(2, 2, 1), "online"), "") << "the parts of another test";
  }

  TEST(
    CheckRules,
    EachTestCommandOfAWorkflowStarts
  )
  {
    ExpectKept(TestCommandsThatDoNotStart);
  }

  TEST(
    CheckRules,
    EachTestCommandOfAWorkflowStarts_FindsEach
  )
  {
    const auto expect = [](const char* file, const std::string& from, const std::string& to, const std::string& part) {
      SCOPED_TRACE(to);
      ExpectFound(TestCommandsThatDoNotStart, Planted(Checkout(), file, from, to), file, part);
    };
    constexpr const char* kMemory = ".github/workflows/asan.yml";
    expect(kMemory, "--no-tests=error -j 4 ", "--no-tests=error -j 4", "ctest refuses its words"); // a lost space
    expect(kMemory, "--output-on-failure", "--output-of-failure", "ctest refuses its words");
    expect(kMemory, " --no-tests=error", "", "ctest without --no-tests=error");
    expect(".github/workflows/check-files.yml", "\"^launch_\"", "\"^(launch_\"", "ctest refuses its words");
    const Texts gone = Planted(Checkout(), "tests/launch/CMakeLists.txt", "add_test(NAME compiler_cache ", "message(");
    ExpectFound(
      TestCommandsThatDoNotStart, gone, ".github/workflows/windows-commands.yml", "registers the test compiler_cache"
    );
  }

  TEST(
    CheckRules,
    TheCheckOfTheWorkflowsFindsEachMistake
  )
  {
    // It plants them itself, in the files that are there, and reads and prints only.
    const std::string said =
      Prints("-DPROVE=ON -P \"" + (kSource / "cmake/launch/check-files.cmake").generic_string() + "\"");
    EXPECT_TRUE(std::regex_search(said, std::regex(R"((^|\n)[1-9][0-9]+ mistakes were planted, and each was found\.)")))
      << said;
  }

  /**
   * It deletes folders in a place that may hold other things, and its logs are all that tells why it failed.
   */
  TEST(
    CheckRules,
    TheCheckOfThePresetsDeletesItsOwnFolderAlone
  )
  {
    const auto said = [](const std::string& of) {
      return Prints(
        "-DCASE=" + of + " \"-DSCRATCH=" SCFA_TEST_BUILD "/tests/launch/check-presets\" -P \"" +
        (kSource / "tests/launch/check-presets.cmake").generic_string() + "\""
      );
    };
    const std::string right = said("right");
    EXPECT_TRUE(right.contains("Right: ") && right.contains("a warning, with [a] bracket")) << right;
    EXPECT_TRUE(right.ends_with("left: 2 folders, 0 logs, 0 builds\n")) << right;
    const std::string wrong = said("wrong");
    EXPECT_TRUE(wrong.contains("Not as it should be: ") && wrong.contains("The logs are in")) << wrong;
    EXPECT_TRUE(wrong.ends_with("left: 3 folders, 2 logs, 0 builds\n")) << wrong;
    const std::string worker = said("worker");
    EXPECT_TRUE(worker.contains("ended badly") && worker.contains("The logs are in")) << worker;
    EXPECT_TRUE(worker.ends_with("left: 3 folders, 1 logs, 0 builds\n")) << worker;
    const std::string path = said("path");
    EXPECT_TRUE(path.contains("is no name for a preset")) << path;
    EXPECT_TRUE(path.ends_with("left: 2 folders, 0 logs, 0 builds\n")) << path;
    for (const std::string& one : {right, wrong, worker, path}) {
      EXPECT_FALSE(one.contains("IS GONE")) << one;
    }
  }
} // namespace

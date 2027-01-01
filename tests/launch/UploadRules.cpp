// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// What the checks on GitHub keep: each upload says whom it is for, and a job that builds or tests keeps what it knew
// when it fails (https://github.com/Draiget/scfa-re/issues/989). tests/launch/red-job.cmake tests what such a job
// writes.

#include "Rules.h"

using namespace rules;

namespace
{
  /**
   * The files of `.github/` with steps, in their lines.
   */
  bool HasSteps(
    const std::string& file
  )
  {
    return file.starts_with(".github/") && file.ends_with(".yml");
  }

  /**
   * Each upload without its days and its reader behind them: `retention-days: 1 # a hand-over: <who takes it>`.
   */
  Breaches UploadsWithoutAReader(
    const Texts& texts
  )
  {
    static const std::regex upload(R"(uses: *["']?actions/upload-artifact@)");
    static const std::regex step(R"(^ +- |^ {0,2}[^ #])");
    static const std::regex days(
      R"(^ +retention-days: (\d+) # (a trace|a hand-over|a record|for the checks): .{10,}$)"
    );
    constexpr const char* kWhy = "80 GB of files were kept that nobody came back for";
    Breaches breaches;
    int uploads = 0;
    for (const auto& [file, text] : texts) {
      if (!HasSteps(file)) {
        continue;
      }
      const auto lines = Lines(text);
      for (std::size_t at = 0; at < lines.size(); ++at) {
        if (!std::regex_search(lines[at].second, upload)) {
          continue;
        }
        ++uploads;
        std::smatch found;
        bool said = false;
        for (std::size_t next = at + 1; next < lines.size() && !std::regex_search(lines[next].second, step); ++next) {
          said = said || std::regex_match(lines[next].second, found, days);
          if (said) {
            break;
          }
        }
        if (!said) {
          breaches.push_back(
            {file,
             lines[at].first,
             "an upload does not say what it is for",
             kWhy,
             "Write `retention-days: <days> # <kind>: <who reads it>` with one of the kinds: a trace (of what failed), "
             "a "
             "hand-over (to a later job of the run), a record, for the checks"}
          );
        } else if (found[2] == "a hand-over" && found[1] != "1") {
          breaches.push_back(
            {file, lines[at].first, "a hand-over is kept for more than one day", kWhy, "Write retention-days: 1"}
          );
        }
      }
    }
    if (uploads < 20) {
      breaches.push_back({".github", 0, "this rule no longer sees the uploads", kWhy, "Mend this rule."});
    }
    return breaches;
  }

  /**
   * The jobs of these workflows whose last step is not the one that keeps what a red job knew.
   */
  Breaches JobsThatForget(
    const Texts& texts
  )
  {
    static const std::regex head(R"(^  ([a-z0-9-]+): *(#.*)?$)");
    static const std::regex step(R"(^      - (.*)$)");
    // It reads the names of the changed files, and builds nothing that could be kept.
    static const std::set<std::pair<std::string, std::string>> builds_nothing{
      {".github/workflows/linux-client.yml", "reached"}
    };
    Breaches breaches;
    for (const char* const file :
         {".github/workflows/linux-client.yml",
          ".github/workflows/android-sim.yml",
          ".github/workflows/android-client.yml"}) {
      std::string job;
      int line_of_job = 0;
      std::string last;
      bool jobs = false;
      const auto end = [&] {
        if (
          !job.empty() && !builds_nothing.contains({file, job}) &&
          !(last.starts_with("if: failure()\n") && last.contains("$/.github/actions/red-job\n"))
        ) {
          breaches.push_back(
            {file,
             line_of_job,
             "the job " + job + " keeps nothing when it fails",
             "its log is all there is, and whoever looks for the cause starts again at home",
             "End it with a step `if: failure()` that uses $/.github/actions/red-job"}
          );
        }
        last.clear();
      };
      for (const auto& [number, line] : Lines(texts.at(file))) {
        std::smatch found;
        if (!line.starts_with(' ') && !line.empty()) {
          jobs = line.starts_with("jobs:");
        } else if (jobs && std::regex_match(line, found, head)) {
          end();
          job = found[1];
          line_of_job = number;
        } else if (jobs && std::regex_match(line, found, step)) {
          last = found[1].str() + '\n';
        } else {
          last += line + '\n';
        }
      }
      end();
      if (job.empty()) {
        breaches.push_back({file, 0, "this rule no longer sees its jobs", "a red one could forget", "Mend this rule."});
      }
    }
    return breaches;
  }

  TEST(
    UploadRules,
    EachUploadSaysWhomItIsFor
  )
  {
    ExpectKept(UploadsWithoutAReader);
  }

  TEST(
    UploadRules,
    EachUploadSaysWhomItIsFor_FindsEachMistake
  )
  {
    const std::string file = ".github/workflows/android-sim.yml";
    const std::string days = "retention-days: 1 # a hand-over: test-arm64 of this run starts them";
    const auto expect = [&](const std::string& to, const std::string& what) {
      SCOPED_TRACE(to);
      ExpectFound(UploadsWithoutAReader, Planted(Checkout(), file, days, to), file, what);
    };
    expect("retention-days: 1", "does not say what it is for");
    expect("retention-days: 1 # a hand-over", "does not say what it is for");
    expect("retention-days: 1 # something: that somebody may want", "does not say what it is for");
    expect("if-no-files-found: error", "does not say what it is for");
    expect("retention-days: 7 # a hand-over: test-arm64 of this run starts them", "more than one day");
  }

  TEST(
    UploadRules,
    ARedJobKeepsWhatItKnew
  )
  {
    ExpectKept(JobsThatForget);
  }

  TEST(
    UploadRules,
    ARedJobKeepsWhatItKnew_FindsEachMistake
  )
  {
    const std::string file = ".github/workflows/linux-client.yml";
    const std::string first = "      - if: failure()\n        uses: $/.github/actions/red-job\n";
    const std::string what = "the job build-and-test keeps nothing";
    ExpectFound(
      JobsThatForget, Planted(Checkout(), file, first, "      - uses: $/.github/actions/red-job\n"), file, what
    );
    ExpectFound(
      JobsThatForget, Planted(Checkout(), file, first, "      - if: failure()\n        run: |\n"), file, what
    );
    ExpectFound(
      JobsThatForget,
      Planted(Checkout(), file, "\n  # Whether this change can", "\n      - run: true\n  # Whether this change can"),
      file,
      what
    );
  }
} // namespace

// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Engine addition (#262): the software x87 (legacy/math/x87) against the digests an Intel CPU's x87 unit
// gave (tests/x87_reference/digests.txt), on any CPU. It never runs this CPU's x87 unit, so an AMD one can't pass
// for Intel's.
//
//   scfa_x87_soft_digest --check <digests.txt> [--part <i>/<n>] [set...]   fails on any other digest
//   scfa_x87_soft_digest --list                                           the sets
//   scfa_x87_soft_digest --parts                                          the parts for one check of all sets, as JSON
//
// Without a set it takes all of them. `--part 2/4` takes every fourth block of each set, from the second, for a
// check that several machines share. How many `--parts` names follows from the number of cases (X87Parts.h).
//
// Nothing here writes the software's digests in the file's form: only scfa_x87_oracle, on an Intel CPU, records one.

#include "X87Cases.h"
#include "X87Parts.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <latch>
#include <optional>
#include <print>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

using namespace x87_reference;

namespace
{
  /**
   * The blocks of a set that this run evaluates, and their results in the same order.
   */
  struct Evaluation
  {
    const CaseSet* set = nullptr;
    /**
     * Intel's digests of the whole set.
     */
    const std::vector<std::uint64_t>* stored = nullptr;
    std::vector<std::uint32_t> blocks;
    std::vector<BlockResult> results;
  };

  /**
   * Prints the blocks where the software's digest is not the stored one.
   * @return Whether every digest is the stored one.
   */
  bool Report(
    const Evaluation& evaluation
  )
  {
    const CaseSet& set = *evaluation.set;
    std::size_t different = 0;
    std::uint64_t cases = 0;
    for (std::size_t i = 0; i < evaluation.blocks.size(); ++i) {
      const std::uint32_t block = evaluation.blocks[i];
      const BlockResult& software = evaluation.results[i];
      const std::uint64_t intel = (*evaluation.stored)[block];
      cases += software.cases;
      if (software.digest == intel) {
        continue;
      }
      ++different;
      std::println(
        "  {} block {}, from {}: Intel {:016X}, software {:016X}",
        set.name,
        block,
        DescribeBlock(set, block),
        intel,
        software.digest
      );
    }
    std::println("{:26} {:>10} cases, {} of {} blocks differ", set.name, cases, different, evaluation.blocks.size());
    std::fflush(stdout);
    return different == 0;
  }

  /**
   * @brief Evaluates the blocks of all sets in one pool, so that no core waits for the last block of a set.
   *
   * Each set is reported, in the given order, as soon as it and those before it are complete.
   * @return Whether every digest is the stored one.
   */
  bool Run(
    std::vector<Evaluation>& evaluations
  )
  {
    struct Job
    {
      std::size_t evaluation;
      std::size_t index;
    };
    std::vector<Job> jobs;
    std::deque<std::latch> unfinished; // one per set, counting its blocks
    for (std::size_t e = 0; e < evaluations.size(); ++e) {
      const std::size_t blocks = evaluations[e].blocks.size();
      evaluations[e].results.resize(blocks);
      unfinished.emplace_back(static_cast<std::ptrdiff_t>(blocks));
      for (std::size_t i = 0; i < blocks; ++i) {
        jobs.push_back({e, i});
      }
    }
    // Only this thread prints: a reader that stops reading the output must not stop the evaluation.
    std::thread evaluation([&] {
      ForEachInParallel(static_cast<std::uint32_t>(jobs.size()), [&](const std::uint32_t j) {
        const auto [e, i] = jobs[j];
        evaluations[e].results[i] = EvaluateBlock(kSoftware, *evaluations[e].set, evaluations[e].blocks[i]);
        unfinished[e].count_down();
      });
    });
    bool same = true;
    for (std::size_t e = 0; e < evaluations.size(); ++e) {
      unfinished[e].wait();
      same &= Report(evaluations[e]);
    }
    evaluation.join();
    return same;
  }

  [[nodiscard]] int Usage()
  {
    std::println(
      stderr, "usage: scfa_x87_soft_digest --check <digests.txt> [--part <i>/<n>] [set...] | --list | --parts"
    );
    return 2;
  }
} // namespace

int main(
  const int argc,
  char** const argv
)
{
  const std::vector<std::string_view> args(argv + 1, argv + argc);
  if (args.empty()) {
    return Usage();
  }
  if (args[0] == "--list") {
    for (const CaseSet& set : CaseSets()) {
      std::println("{}", set.name);
    }
    return 0;
  }
  if (args[0] == "--parts") {
    std::string list;
    for (const std::string& part : PartsOf(CaseSets())) {
      list += (list.empty() ? "\"" : ", \"") + part + '"';
    }
    std::println("[{}]", list);
    return 0;
  }

  if (args[0] != "--check" || args.size() < 2) {
    return Usage();
  }
  const std::optional<std::string> text = ReadFile(argv[2]);
  std::string error = "cannot read it";
  const auto stored = text ? ParseDigests(*text, error) : std::nullopt;
  if (!stored) {
    std::println(stderr, "{}: {}", args[1], error);
    return 2;
  }
  std::size_t next = 2;
  Part part;
  if (args.size() > 3 && args[2] == "--part") {
    const std::optional<Part> given = ParsePart(args[3]);
    if (!given) {
      return Usage();
    }
    part = *given;
    next = 4;
  }

  std::vector<const CaseSet*> sets;
  for (; next < args.size(); ++next) {
    const CaseSet* const set = FindCaseSet(args[next]);
    if (set == nullptr) {
      std::println(stderr, "no set {}: --list names them", args[next]);
      return 2;
    }
    sets.push_back(set);
  }
  if (sets.empty()) {
    for (const CaseSet& set : CaseSets()) {
      sets.push_back(&set);
    }
  }

  if (std::ranges::none_of(sets, [&](const CaseSet* const set) {
    return part.index <= set->blocks;
  })) {
    std::println(stderr, "part {} of {} has no block", part.index, part.count);
    return 2;
  }

  bool complete = true;
  std::vector<Evaluation> evaluations;
  for (const CaseSet* const set : sets) {
    const auto found = std::ranges::find(*stored, set, &StoredDigests::set);
    if (found == stored->end()) {
      std::println("{:26} has no stored digests", set->name);
      complete = false;
      continue;
    }
    evaluations.push_back({.set = set, .stored = &found->blocks, .blocks = BlocksOf(*set, part)});
  }
  const auto start = std::chrono::steady_clock::now();
  const bool same = Run(evaluations);
  const std::chrono::duration<double> seconds = std::chrono::steady_clock::now() - start;
  std::println("{} sets in {:.0f} s", evaluations.size(), seconds.count());
  return complete && same ? 0 : 1;
}

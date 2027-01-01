// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Engine addition (#262): proves the software x87's fast paths (legacy/math/x87/fast) against its
// exact model, bit for bit: every one of the 2^32 floats for the one-operand routines, a seeded corpus
// and a search for inputs next to a rounding midpoint for the rest. Run it after any change to the fast
// kernels, their tables or their margins.
//
//   scfa_x87_fast_proof                      all routines; exit code 1 on any difference,
//                                          2 when the options are wrong or a routine checked no case
//     --routine NAME                         one routine
//     --cases N                              corpus size (default 100 million)
//     --scan N                               inputs searched for midpoints (default 1 billion)
//     --threads N                            default: every logical CPU of the host
//     --without-margin                       decide every rounding: must report differences
//     --hard-cases N                         print N operands per routine that need the margin

#include "tests/x87_soft/X87FastRoutines.h"

#include <algorithm>
#include <atomic>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <optional>
#include <print>
#include <string_view>
#include <thread>
#include <vector>

namespace
{
  using namespace x87check;

  constexpr Word kAllFloats = Word{1} << 32;

  struct Options
  {
    std::string_view routine;
    Word cases = 100'000'000;
    Word scan = 1'000'000'000;
    unsigned threads = std::max(1u, std::thread::hardware_concurrency());
    bool withoutMargin = false;
    std::size_t hardCases = 0;
  };

  struct Tally
  {
    Word cases = 0;
    Word undecided = 0;
    std::vector<Word> different; ///< The case numbers, in order; at most kKept a thread.
    Word differences = 0;
  };

  constexpr std::size_t kKept = 4096;

  /**
   * What a routine's runs found.
   */
  struct Outcome
  {
    Word compared = 0;
    Word differences = 0;
  };

  /**
   * The whole text as a decimal count, or nothing.
   */
  [[nodiscard]] std::optional<Word> ParseCount(
    const std::string_view text
  ) noexcept
  {
    Word value = 0;
    const char* const end = text.data() + text.size();
    const auto [parsed, error] = std::from_chars(text.data(), end, value);
    return error == std::errc{} && parsed == end ? std::optional{value} : std::nullopt;
  }

  /**
   * Runs body(index, tally) for every index below `count`; the sum does not depend on the threads.
   */
  template <class Body>
  [[nodiscard]] Tally Run(
    const Word count,
    const unsigned threads,
    Body body
  )
  {
    // Some chunks for each worker, so that slower cores take fewer of them; no worker without a case.
    constexpr Word kChunksPerWorker = 64;
    constexpr Word kLargestChunk = Word{1} << 18;
    const Word chunk = std::clamp<Word>(count / threads / kChunksPerWorker, 1, kLargestChunk);
    const auto workerCount = static_cast<unsigned>(std::min<Word>(threads, (count + chunk - 1) / chunk));
    std::atomic<Word> next{0};
    std::vector<Tally> tallies(workerCount);
    std::vector<std::thread> workers;
    for (unsigned t = 0; t < workerCount; ++t) {
      workers.emplace_back([&, t] {
        Tally tally;
        for (;;) {
          const Word begin = next.fetch_add(chunk, std::memory_order_relaxed);
          if (begin >= count) {
            break;
          }
          const Word end = std::min(count, begin + chunk);
          for (Word i = begin; i < end; ++i) {
            body(i, tally);
          }
        }
        tallies[t] = std::move(tally);
      });
    }
    for (std::thread& worker : workers) {
      worker.join();
    }
    Tally sum;
    for (const Tally& tally : tallies) {
      sum.cases += tally.cases;
      sum.undecided += tally.undecided;
      sum.differences += tally.differences;
      sum.different.insert(sum.different.end(), tally.different.begin(), tally.different.end());
    }
    std::ranges::sort(sum.different);
    return sum;
  }

  /**
   * Operand values at the routines' edges.
   */
  constexpr float kEdges[] = {
    0.0f,
    -0.0f,
    0x1p-149f,
    -0x1p-149f,
    0x1p-126f,
    -0x1p-126f,
    0x1.fffffep127f,
    -0x1.fffffep127f,
    std::numeric_limits<float>::infinity(),
    -std::numeric_limits<float>::infinity(),
    std::numeric_limits<float>::quiet_NaN(),
    1.0f,
    -1.0f,
    0.5f,
    2.0f,
    0x1.921fb6p0f,
    -0x1.921fb6p0f,
    0x1.921fb6p1f,
    0x1p30f,
    0x1.fffffep29f,
    0x1p-30f,
    100.0f,
    -100.0f,
    88.72f,
    -103.9f,
    10.0f,
    0x1.000002p0f,
    0x1.fffffep-1f,
    0x1p63f,
  };

  /**
   * A float: an edge, any bit pattern, small, or in a world's range.
   */
  [[nodiscard]] float AnyFloat(
    const Word random
  ) noexcept
  {
    const double unit = static_cast<double>(random >> 11) * 0x1p-53;
    switch (random & 15) {
    case 0:
      return kEdges[(random >> 8) % std::size(kEdges)];
    case 1:
    case 2:
    case 3:
    case 4:
      return std::bit_cast<float>(static_cast<std::uint32_t>(random >> 32));
    case 5:
    case 6:
      return static_cast<float>(unit * 0x1p-20);
    case 7:
    case 8:
    case 9:
      return static_cast<float>((unit - 0.5) * 2048.0);
    case 10:
      return static_cast<float>(unit * 1.0e6);
    default:
      return static_cast<float>((unit - 0.5) * 12.6);
    }
  }

  /**
   * A double: a float, any bit pattern, near one, or small.
   */
  [[nodiscard]] double AnyDouble(
    const Word random
  ) noexcept
  {
    const Word more = Mix(random);
    const double unit = static_cast<double>(more >> 11) * 0x1p-53;
    switch (random >> 60 & 7) {
    case 0:
      return std::bit_cast<double>(more);
    case 1:
      return 1.0 + (unit - 0.5) * 0x1p-20;
    case 2:
      return static_cast<double>(static_cast<int>(more % 17) - 8);
    case 3:
      return AnyFloat(random);
    case 4:
      return (unit - 0.5) * 0x1p-30;
    case 5:
      return unit * 100.0;
    default:
      return (unit - 0.5) * 8.0;
    }
  }

  /**
   * Case `index`: half of them over the game's ranges, half over everything. A quarter of the angle
   * sums and differences cancel.
   */
  [[nodiscard]] Operands CorpusCase(
    const Routine& routine,
    const Word index
  ) noexcept
  {
    if ((index & 1) != 0) {
      return GameCase(routine, index);
    }
    Operands in{};
    for (std::size_t i = 0; i < routine.operands; ++i) {
      const Word random = Mix((index * kMaxOperands + i + 1) * 0xD1342543DE82EF95ull);
      in[i] = (routine.doubles >> i & 1) != 0 ? ToWord(AnyDouble(random)) : ToWord(AnyFloat(random));
    }
    if ((index & 6) == 0) {
      const std::string_view name = routine.name;
      const float nudge = (index & 8) != 0 ? 1.0e30f : -1.0e30f;
      if (name == "Atan2Plus") {
        const float angle = fa::x87::Atan2f(FromWord<float>(in[0]), FromWord<float>(in[1]));
        in[2] = ToWord(-((index & 16) != 0 ? std::nextafter(angle, nudge) : angle));
      } else if (name == "Atan2Difference") {
        in[2] = ToWord((index & 16) != 0 ? std::nextafter(FromWord<float>(in[0]), nudge) : FromWord<float>(in[0]));
        in[3] = in[1];
      }
    }
    return in;
  }

  /**
   * Every float in turn, widened where the routine takes a double.
   */
  [[nodiscard]] Operands FloatCase(
    const Routine& routine,
    const Word index
  ) noexcept
  {
    const float value = FromWord<float>(index);
    return {(routine.doubles & 1) != 0 ? ToWord(static_cast<double>(value)) : ToWord(value)};
  }

  void Compare(
    const Routine& routine,
    const Routine::Fast fast,
    const Operands& in,
    const Word index,
    Tally& tally
  )
  {
    ++tally.cases;
    Results got{};
    if (!fast(in, got)) {
      ++tally.undecided;
      return;
    }
    Results expected{};
    routine.exact(in, expected);
    if (got != expected) {
      ++tally.differences;
      if (tally.different.size() < kKept) {
        tally.different.push_back(index);
      }
    }
  }

  void Print(
    const Routine& routine,
    const Operands& in
  )
  {
    std::print("    {{{{");
    for (std::size_t i = 0; i < routine.operands; ++i) {
      std::print("{}0x{:X}", i == 0 ? "" : ", ", in[i]);
    }
    std::println("}}}},");
  }

  using MakeCase = Operands (*)(const Routine&, Word) noexcept;

  /**
   * Prints one run and adds it to `outcome`.
   */
  void Report(
    const Routine& routine,
    const char* const what,
    const Tally& tally,
    const MakeCase makeCase,
    const std::size_t hardCases,
    Outcome& outcome
  )
  {
    outcome.compared += tally.cases - tally.undecided;
    outcome.differences += tally.differences;
    std::println(
      "{:20} {:9} cases {:12} undecided {:11} ({:.2e}) different {}",
      routine.name,
      what,
      tally.cases,
      tally.undecided,
      static_cast<double>(tally.undecided) / static_cast<double>(std::max<Word>(1, tally.cases)),
      tally.differences
    );
    // Spread over the whole run, so that they are not neighbours.
    const std::size_t shown = std::min(tally.different.size(), std::max<std::size_t>(hardCases, 1));
    for (std::size_t i = 0; i < shown; ++i) {
      Print(routine, makeCase(routine, tally.different[i * tally.different.size() / shown]));
    }
    std::fflush(stdout);
  }

  [[nodiscard]] Outcome Prove(
    const Routine& routine,
    const Options& options
  )
  {
    const Routine::Fast fast = options.withoutMargin ? routine.withoutMargin : routine.fast;
    Outcome outcome;
    if (routine.operands == 1) {
      Report(
        routine,
        "all",
        Run(
          kAllFloats,
          options.threads,
          [&](const Word i, Tally& tally) {
        Compare(routine, fast, FloatCase(routine, i), i, tally);
      }
        ),
        &FloatCase,
        options.hardCases,
        outcome
      );
      if (routine.doubles == 0) {
        return outcome;
      }
    }
    Report(
      routine,
      "corpus",
      Run(
        options.cases,
        options.threads,
        [&](const Word i, Tally& tally) {
      Compare(routine, fast, CorpusCase(routine, i), i, tally);
    }
      ),
      &CorpusCase,
      options.hardCases,
      outcome
    );
    Report(
      routine,
      "midpoints",
      Run(
        options.scan,
        options.threads,
        [&](const Word i, Tally& tally) {
      const Word index = options.cases + i;
      const Operands in = CorpusCase(routine, index);
      Results ignored;
      if (!routine.decidesFarFromMidpoints(in, ignored)) {
        Compare(routine, fast, in, index, tally);
      }
    }
      ),
      &CorpusCase,
      options.hardCases,
      outcome
    );
    return outcome;
  }
} // namespace

int main(
  const int argc,
  char** const argv
)
{
  Options options;
  for (int i = 1; i < argc; ++i) {
    const std::string_view name = argv[i];
    if (name == "--without-margin") {
      options.withoutMargin = true;
    } else if (i + 1 >= argc) {
      std::println(stderr, "{}: unknown option, or its value is missing", name);
      return 2;
    } else if (const std::string_view value = argv[++i]; name == "--routine") {
      options.routine = value;
    } else {
      const std::optional<Word> count = ParseCount(value);
      if (!count) {
        std::println(stderr, "{} {}: not a count", name, value);
        return 2;
      }
      if (name == "--cases") {
        options.cases = *count;
      } else if (name == "--scan") {
        options.scan = *count;
      } else if (name == "--threads" && *count >= 1 && *count <= std::numeric_limits<unsigned>::max()) {
        options.threads = static_cast<unsigned>(*count);
      } else if (name == "--hard-cases") {
        options.withoutMargin = true;
        options.hardCases = *count;
      } else {
        std::println(stderr, "{} {}: unknown option, or a value it does not take", name, value);
        return 2;
      }
    }
  }
  if constexpr (!fa::x87::detail::kHardwareFma) {
    std::println(stderr, "This target has no fused multiply-add instruction: the fast paths are not built in.");
    return 2;
  }
  Word differences = 0;
  bool found = false;
  for (const Routine& routine : kRoutines) {
    if (options.routine.empty() || options.routine == routine.name) {
      found = true;
      const Outcome outcome = Prove(routine, options);
      if (outcome.compared == 0) {
        std::println(stderr, "{}: no result was compared", routine.name);
        return 2;
      }
      differences += outcome.differences;
    }
  }
  if (!found) {
    std::println(stderr, "{}: no such routine", options.routine);
    return 2;
  }
  std::println("{} differences", differences);
  return differences == 0 ? 0 : 1;
}

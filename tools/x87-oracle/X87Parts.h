// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Engine addition (#262): how several machines share the check of every set against Intel's digests.
#pragma once

#include "X87Cases.h"

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace x87_reference
{
  /**
   * @brief The cases one block of a set gives, or an upper bound of them.
   *
   * `CaseSet::casesPerBlock` counts indices, and a source of pairs forms several cases of one index, or none.
   */
  [[nodiscard]] constexpr std::uint64_t MostCasesOfBlock(
    const CaseSet& set
  ) noexcept
  {
    switch (set.source) {
    case Source::EveryFloat:
    case Source::EveryFloatWithConstant:
    case Source::EveryRegister24:
    case Source::FullWidth:
    case Source::Corpus:
    case Source::ArctangentEdges: // most halfway values have no pair
      break;
    case Source::LogarithmBounds:
    case Source::LogarithmBoundsOfDoubles:
    case Source::LogarithmBoundsNearOne:
      return 2 * set.casesPerBlock; // one y on each side of a boundary
    case Source::LogarithmBoundsOfPowers:
      return 4 * set.casesPerBlock; // for each of two logarithms
    case Source::LogarithmProducts:
      return 16 * set.casesPerBlock;
    case Source::SubnormalTies:
      // An odd m has the pairs of the odd numbers below 2^24 / m. The first block has the most: 2^23 for m = 1, and
      // a tenth of that for its other m.
      return 1ull << 24;
    }
    return set.casesPerBlock;
  }

  /**
   * @brief The cases one machine of the workflow takes at most, counted by `MostCasesOfBlock`.
   *
   * All sets, 101,451,956,224 cases, took about 33,000 CPU-seconds on an Apple M4 under other load. This many are 5,200
   * of them: 22 minutes on a runner's 4 cores at that speed. More on one machine makes the answer of
   * [x87-reference.yml](https://github.com/Draiget/scfa-re/blob/master/.github/workflows/x87-reference.yml) later,
   * fewer takes more machines.
   */
  inline constexpr std::uint64_t kCasesPerMachine = 16'000'000'000;

  /**
   * One machine's share: it takes every `count`-th block of each set, from the `index`-th, counted from 1.
   */
  struct Part
  {
    std::uint32_t index = 1;
    std::uint32_t count = 1;
  };

  /**
   * Reads `<i>/<n>`: decimal digits only, 1 <= i <= n.
   */
  [[nodiscard]] inline std::optional<Part> ParsePart(
    const std::string_view text
  ) noexcept
  {
    Part part;
    const char* const end = text.data() + text.size();
    const auto index = std::from_chars(text.data(), end, part.index);
    if (index.ec != std::errc{} || index.ptr == end || *index.ptr != '/') {
      return std::nullopt;
    }
    const auto count = std::from_chars(index.ptr + 1, end, part.count);
    if (count.ec != std::errc{} || count.ptr != end || part.index < 1 || part.index > part.count) {
      return std::nullopt;
    }
    return part;
  }

  /**
   * The blocks of a set that a part takes, ascending.
   */
  [[nodiscard]] inline std::vector<std::uint32_t> BlocksOf(
    const CaseSet& set,
    const Part part
  )
  {
    std::vector<std::uint32_t> blocks;
    for (std::uint64_t block = part.index - 1; block < set.blocks; block += part.count) {
      blocks.push_back(static_cast<std::uint32_t>(block));
    }
    return blocks;
  }

  /**
   * @brief The fewest parts that give no machine more than `casesPerMachine` of the sets' cases, as `ParsePart` reads
   * them. One block of each set is the least a machine takes, even where that is more.
   */
  [[nodiscard]] inline std::vector<std::string> PartsOf(
    const std::span<const CaseSet> sets,
    const std::uint64_t casesPerMachine = kCasesPerMachine
  )
  {
    // Part 1 has the most: where a set's blocks do not divide evenly, the first parts take one more.
    const auto most = [&](const std::uint32_t count) {
      std::uint64_t cases = 0;
      for (const CaseSet& set : sets) {
        cases += BlocksOf(set, {.index = 1, .count = count}).size() * MostCasesOfBlock(set);
      }
      return cases;
    };
    std::uint32_t blocks = 0;
    for (const CaseSet& set : sets) {
      blocks = std::max(blocks, set.blocks);
    }
    std::uint32_t count = std::min(blocks, 1u);
    while (count < blocks && most(count) > casesPerMachine) {
      ++count;
    }
    std::vector<std::string> parts;
    for (std::uint32_t i = 1; i <= count; ++i) {
      parts.push_back(std::to_string(i) + "/" + std::to_string(count));
    }
    return parts;
  }
} // namespace x87_reference

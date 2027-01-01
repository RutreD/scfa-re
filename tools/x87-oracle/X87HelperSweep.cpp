// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Engine addition (#262): the software x87's helpers against exact integer arithmetic over their whole domain,
// where the unit tests (tests/x87_soft) take one value of each class.
//
//   scfa_x87_helper_sweep                    every sweep; exit code 1 on any difference
//     --sweep NAME                           one sweep: round24, conversions or integers
//     --threads N                            default: every logical CPU of the host

#include "tests/x87_soft/X87Reference.h"

#include "legacy/math/X87Float.h"
#include "legacy/math/X87Math.h"
#include "legacy/math/x87/fast/Decide.h"
#include "legacy/math/x87/intel/Arithmetic.h"
#include "legacy/math/x87/intel/Convert.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <print>
#include <string_view>
#include <thread>
#include <vector>

namespace
{
  using x87ref::Decode;
  using x87ref::Dyadic;
  using x87ref::Encode;
  using x87ref::kBinary32;
  using x87ref::kBinary64;
  using x87ref::RoundTo;
  using x87ref::SameValue;
  using x87ref::u64;
  using x87ref::Wide;
  namespace detail = fa::x87::detail;
  namespace fast = fa::x87::fast;

  constexpr std::size_t kKept = 8;

  /**
   * What a thread found: the lowest cases that differ.
   */
  struct Tally
  {
    u64 differences = 0;
    std::vector<u64> first;
  };

  /**
   * @brief Counts the cases below `count` that `agrees` rejects.
   *
   * Threads take ranges from one counter, in ascending order, so each keeps its lowest cases and the merged
   * ones do not depend on the number of threads or their timing.
   */
  template <class Agrees>
  [[nodiscard]] Tally Sweep(
    const u64 count,
    const unsigned threads,
    const Agrees& agrees
  )
  {
    constexpr u64 kChunk = u64{1} << 20;
    std::atomic<u64> next{0};
    std::vector<Tally> tallies(threads);
    std::vector<std::thread> workers;
    for (unsigned t = 0; t < threads; ++t) {
      workers.emplace_back([&, t] {
        Tally tally;
        for (;;) {
          const u64 begin = next.fetch_add(kChunk, std::memory_order_relaxed);
          if (begin >= count) {
            break;
          }
          const u64 end = std::min(count, begin + kChunk);
          for (u64 i = begin; i < end; ++i) {
            if (!agrees(i)) [[unlikely]] {
              ++tally.differences;
              if (tally.first.size() < kKept) {
                tally.first.push_back(i);
              }
            }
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
      sum.differences += tally.differences;
      sum.first.insert(sum.first.end(), tally.first.begin(), tally.first.end());
    }
    std::ranges::sort(sum.first);
    sum.first.resize(std::min(sum.first.size(), kKept));
    return sum;
  }

  // ---- The rounding to 24 bits ---------------------------------------------------------------------

  constexpr u64 kPatterns = u64{1} << 29;

  /**
   * Upper halves whose last kept bit is even or odd, a power of two, and a carry through every bit; both signs.
   */
  constexpr u64 kHeads[] = {
    0x3FF0000000000000,
    0x3FF0000020000000,
    0x3FFFFFFFE0000000,
    0x4005555540000000,
    0xBFF0000000000000,
    0xBFF0000020000000,
    0xBFFFFFFFE0000000,
    0xC005555540000000,
  };

  /**
   * A double whose dropped 29 bits are the case number's: every rounding and every decision on it.
   */
  [[nodiscard]] bool Round24Agrees(
    const u64 index
  ) noexcept
  {
    constexpr u64 kTie = kPatterns / 2;
    const u64 head = kHeads[index / kPatterns];
    const u64 dropped = index % kPatterns;
    const bool odd = (head & kPatterns) != 0;
    const u64 above = head + kPatterns;
    const u64 expected = dropped > kTie || (dropped == kTie && odd) ? above : head;
    const auto v = std::bit_cast<double>(head | dropped);
    const auto bits = [](const double value) {
      return std::bit_cast<u64>(value);
    };

    bool agrees = bits(fast::Round24Even(v)) == expected && bits(fast::Round24Sum(v, 0.0)) == expected;
    agrees &= std::bit_cast<u64>(std::bit_cast<fa::X87Float>(v) + fa::X87Float(0.0f)) == expected;
    const bool negative = head >> 63 != 0;
    const double outward = negative ? -0x1p-60 : 0x1p-60;
    agrees &= bits(fast::Round24Sum(v, outward)) == (dropped >= kTie ? above : head);
    agrees &= bits(fast::Round24Sum(v, -outward)) == (dropped > kTie ? above : head);
    if (dropped != kTie) {
      agrees &= bits(fast::Round24Decided(v)) == expected;
    }

    const u64 distance = dropped > kTie ? dropped - kTie : kTie - dropped;
    const auto single = static_cast<float>(std::bit_cast<double>(expected));
    for (const u64 margin : {u64{1}, u64{16}, u64{24}, u64{40}, u64{320}, u64{640}}) {
      float narrow = single;
      double wide = std::bit_cast<double>(expected);
      const bool decided = fast::DecideFloat(v, margin, narrow);
      agrees &= decided == fast::Decide24(v, margin, wide) && (decided ? distance >= margin : distance <= margin);
      agrees &= narrow == single && bits(wide) == expected;
    }
    return agrees;
  }

  // ---- Register loads and stores -------------------------------------------------------------------

  [[nodiscard]] std::uint32_t StoredBits(
    const detail::Ext& a
  ) noexcept
  {
    return std::bit_cast<std::uint32_t>(detail::StoreFloat(a));
  }

  /**
   * @brief One float's loads, and the store of every register between it and the next one.
   *
   * A store never decreases as its operand grows. So the midpoint of two adjacent floats and the registers
   * next to it on both sides, all right, prove every register between the two floats right; all floats together
   * prove `StoreFloat` for every finite register.
   */
  [[nodiscard]] bool ConversionsAgree(
    const u64 index
  ) noexcept
  {
    const auto bits = static_cast<std::uint32_t>(index);
    const auto value = std::bit_cast<float>(bits);
    const detail::Ext loaded = detail::Load(value);
    const std::uint32_t magnitude = bits & 0x7FFFFFFF;
    if (magnitude >= 0x7F800000) { // an infinity, or a NaN, stored quiet with its payload and sign
      const std::uint32_t quiet = magnitude > 0x7F800000 ? bits | 0x400000 : bits;
      const u64 widened =
        static_cast<u64>(bits >> 31) << 63 | kBinary64.Infinity() | static_cast<u64>(quiet & 0x7FFFFF) << 29;
      // The store quiets a NaN again, so the register is looked at too.
      const u64 significand = detail::kIntegerBit | static_cast<u64>(quiet & 0x7FFFFF) << 40;
      return loaded.sig == significand && StoredBits(loaded) == quiet && StoredBits(detail::Operand(value)) == quiet &&
        std::bit_cast<u64>(detail::StoreDouble(loaded)) == widened;
    }

    const auto exact = Decode<2>(value);
    const auto wide = std::bit_cast<double>(Encode(exact, kBinary64));
    bool agrees = StoredBits(loaded) == bits && StoredBits(detail::Operand(value)) == bits;
    agrees &= std::bit_cast<std::uint32_t>(static_cast<float>(fa::X87Float(value))) == bits;
    agrees &= std::bit_cast<u64>(detail::StoreDouble(loaded)) == std::bit_cast<u64>(wide);
    agrees &= StoredBits(detail::Load(wide)) == bits;
    agrees &= SameValue({loaded.negative, loaded.exp - 63, Wide<2>(loaded.sig)}, exact);
    const detail::Ext whole = detail::RoundToInteger(loaded);
    agrees &= whole.negative == exact.negative &&
      SameValue({whole.negative, whole.exp - 63, Wide<2>(whole.sig)}, RoundTo(exact, 64, 0));

    // The midpoint above the magnitude m * 2^lsb is (2m + 1) * 2^(lsb - 1).
    const u64 twice = exact.magnitude.word[0] * 2 + 1;
    const int leading = std::countl_zero(twice);
    const u64 middle = twice << leading;
    const int exp = exact.lsb - 1 + 63 - leading;
    const auto store = [&](const int exponent, const u64 significand) {
      return StoredBits(detail::Finite(exact.negative, exponent, significand));
    };
    const bool binade = middle == detail::kIntegerBit; // the register below has a smaller exponent
    agrees &= store(binade ? exp - 1 : exp, middle - 1 | detail::kIntegerBit) == bits;
    agrees &= store(exp, middle) == bits + (bits & 1);
    agrees &= store(exp, middle + 1) == bits + 1;
    return agrees;
  }

  // ---- Conversions to integers ---------------------------------------------------------------------

  [[nodiscard]] bool IntegersAgree(
    const u64 index
  ) noexcept
  {
    using x87ref::IntegerRounding;
    const auto bits = static_cast<std::uint32_t>(index);
    const auto value = std::bit_cast<float>(bits);
    const bool isNaN = (bits & 0x7FFFFFFF) > 0x7F800000;
    const auto expected = [&](const IntegerRounding rounding) {
      return isNaN ? x87ref::kIntegerIndefinite : ToInt32(bits, rounding);
    };
    return fa::FloorToIntX87(value) == (isNaN ? INT_MAX : expected(IntegerRounding::Down)) &&
      fa::CeilToIntX87(value) == expected(IntegerRounding::Up) &&
      fa::RoundToInt(value) == expected(IntegerRounding::NearestEven);
  }

  struct Options
  {
    std::string_view sweep;
    unsigned threads = std::max(1u, std::thread::hardware_concurrency());
  };

  template <class Agrees>
  [[nodiscard]] bool Report(
    const Options& options,
    const std::string_view sweep,
    const std::string_view name,
    const u64 count,
    const Agrees& agrees
  )
  {
    if (!options.sweep.empty() && options.sweep != sweep) {
      return true;
    }
    const Tally tally = Sweep(count, options.threads, agrees);
    std::println("{:<28} {:>13} cases {:>13} different", name, count, tally.differences);
    for (const u64 index : tally.first) {
      std::println("  case {:#x}", index);
    }
    std::fflush(stdout);
    return tally.differences == 0;
  }

  [[noreturn]] void Usage()
  {
    std::println(stderr, "usage: scfa_x87_helper_sweep [--sweep round24|conversions|integers] [--threads N]");
    std::exit(2);
  }
} // namespace

int main(
  const int argc,
  char** const argv
)
{
  Options options;
  for (int i = 1; i < argc; i += 2) {
    const std::string_view name = argv[i];
    if (i + 1 >= argc) {
      Usage();
    }
    const std::string_view value = argv[i + 1];
    if (name == "--sweep" && (value == "round24" || value == "conversions" || value == "integers")) {
      options.sweep = value;
    } else if (name == "--threads" && std::atoi(argv[i + 1]) > 0) {
      options.threads = static_cast<unsigned>(std::atoi(argv[i + 1]));
    } else {
      Usage();
    }
  }

  constexpr u64 kFloats = u64{1} << 32;
  bool agrees = Report(options, "round24", "round24", std::size(kHeads) * kPatterns, Round24Agrees);
  agrees &= Report(options, "conversions", "conversions", kFloats, ConversionsAgree);
  for (const bool sse : {true, false}) {
    fa::gSseIntRounding = sse;
    agrees &= Report(options, "integers", sse ? "integers" : "integers, no SSE switch", kFloats, IntegersAgree);
#if !(SCFA_ARCH_X86 || SCFA_ARCH_X64)
    break; // the switch selects nothing here
#endif
  }
  return agrees ? 0 : 1;
}

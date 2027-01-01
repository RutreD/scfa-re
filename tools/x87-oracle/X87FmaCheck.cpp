// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (sim_FmaMath): the routines of legacy/math/X87Fma.h against the x87 unit, on an
// x86-64 processor with a fused multiply-add.
//
//   scfa_x87_fma_check --stored <digests.txt> [--part <i>/<n>] [set...]   against the digests an Intel x87 unit gave
//   scfa_x87_fma_check --unit [--part <i>/<n>] [set...]                   against this processor's x87 unit, case by
//   case scfa_x87_fma_check --own [--part <i>/<n>]                             what no set holds, against the routines
//   above
//
// Without a set it takes every set of a routine the file replaces (`scfa_x87_soft_digest --list` names them); a part
// is every n-th block, for runs side by side. --unit refuses a processor that is not Intel's, whose x87 unit rounds
// some results in another way, unless --any-processor is the last argument. --own compares SinCosf with Sinf and Cosf
// and the float arcsine and arccosine with the double ones on every float, and SmallRemainder with fmod.

#include "X87Cases.h"
#include "X87FmaTable.h"
#include "X87Parts.h"

#include <atomic>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <optional>
#include <print>
#include <string>
#include <string_view>
#include <vector>

using namespace x87_reference;
namespace fma = fa::x87::fma;

namespace
{
  /**
   * The x87 unit's routines (legacy/math/X87Math64.S) where X87Fma.h has one, the software elsewhere.
   */
  [[nodiscard]] Implementation UnitImplementation() noexcept
  {
    Implementation table = kSoftware;
    table.sinf = msvc8_x87_sinf;
    table.cosf = msvc8_x87_cosf;
    table.tanf = msvc8_x87_tanf;
    table.exp = msvc8_x87_intrinsic_exp;
    table.ln = msvc8_x87_intrinsic_ln;
    table.log10 = msvc8_x87_intrinsic_log10;
    table.asin = msvc8_x87_asin;
    table.acos = msvc8_x87_acos;
    table.atan2f = msvc8_x87_atan2f;
    table.pow = msvc8_x87_pow;
    table.atan2Difference = msvc8_x87_atan2_difference;
    table.atan2Plus = msvc8_x87_atan2_plus;
    table.sinTimesCos = msvc8_x87_sin_times_cos;
    table.sinOfProductTimes = msvc8_x87_sin_of_product_times;
    table.cosTimesCos = msvc8_x87_cos_times_cos;
    table.slerpSphericalBlend = msvc8_x87_slerp_spherical_blend;
    table.lnQuotient = msvc8_x87_intrinsic_ln_quotient;
    table.scaledLnQuotient = msvc8_x87_scaled_ln_quotient;
    return table;
  }

  [[nodiscard]] bool IsIntel() noexcept
  {
    // The instruction itself, as fa::x87::fma::Usable(): the header that wraps it is not the same on every system.
    std::uint32_t eax = 0;
    std::uint32_t ebx = 0;
    std::uint32_t ecx = 0;
    std::uint32_t edx = 0;
    __asm__("cpuid" : "+a"(eax), "=b"(ebx), "+c"(ecx), "=d"(edx));
    const std::uint32_t vendor[3] = {ebx, edx, ecx};
    return std::memcmp(vendor, "GenuineIntel", 12) == 0;
  }

  std::mutex gPrint;

  /**
   * Prints the first cases of a block where the two give other outputs.
   */
  void ListDifferences(
    const Implementation& first,
    const Implementation& second,
    const CaseSet& set,
    const std::uint32_t block
  )
  {
    int listed = 0;
    ForEachCase(set, block, [&](const Inputs& in) {
      Outputs a{};
      Outputs b{};
      set.routine->evaluate(first, in, a);
      set.routine->evaluate(second, in, b);
      if (a != b && listed++ < 3) {
        const std::scoped_lock lock(gPrint);
        std::println(
          "  {} {}: fused {}, the unit {}",
          set.name,
          Describe(*set.routine, in),
          Hex(set.routine->outputs, a),
          Hex(set.routine->outputs, b)
        );
      }
    });
  }

  /**
   * @return Whether every block of the sets gives the expected digest: the stored one, or the unit's.
   */
  bool CheckSets(
    const std::vector<const CaseSet*>& sets,
    const Part part,
    const std::vector<StoredDigests>* const stored
  )
  {
    const Implementation fused = FmaImplementation();
    const Implementation unit = UnitImplementation();
    bool same = true;
    for (const CaseSet* const set : sets) {
      const std::vector<std::uint64_t>* expected = nullptr;
      if (stored != nullptr) {
        const auto found = std::ranges::find(*stored, set, &StoredDigests::set);
        if (found == stored->end()) {
          std::println("{:26} has no stored digests", set->name);
          same = false;
          continue;
        }
        expected = &found->blocks;
      }
      const std::vector<std::uint32_t> blocks = BlocksOf(*set, part);
      std::atomic<std::uint64_t> cases{0};
      std::atomic<std::uint32_t> different{0};
      ForEachInParallel(static_cast<std::uint32_t>(blocks.size()), [&](const std::uint32_t i) {
        const BlockResult result = EvaluateBlock(fused, *set, blocks[i]);
        cases += result.cases;
        const std::uint64_t wanted =
          expected != nullptr ? (*expected)[blocks[i]] : EvaluateBlock(unit, *set, blocks[i]).digest;
        if (result.digest != wanted) {
          ++different;
          if (expected == nullptr) {
            ListDifferences(fused, unit, *set, blocks[i]);
          } else {
            const std::scoped_lock lock(gPrint);
            std::println("  {} block {}, from {}", set->name, blocks[i], DescribeBlock(*set, blocks[i]));
          }
        }
      });
      std::println(
        "{:26} {:>11} cases, {} of {} blocks differ", set->name, cases.load(), different.load(), blocks.size()
      );
      std::fflush(stdout);
      same &= different == 0;
    }
    return same;
  }

  template <class T>
  [[nodiscard]] bool SameBits(
    const T a,
    const T b
  ) noexcept
  {
    return std::memcmp(&a, &b, sizeof(T)) == 0;
  }

  /**
   * A 64-bit mixer: the inputs of the remainders.
   */
  [[nodiscard]] std::uint64_t Mix(
    std::uint64_t value
  ) noexcept
  {
    value = (value ^ (value >> 30)) * 0xBF58476D1CE4E5B9ull;
    value = (value ^ (value >> 27)) * 0x94D049BB133111EBull;
    return value ^ (value >> 31);
  }

  /**
   * @return Whether the routines that no set holds give what they must equal.
   */
  bool CheckOwn(
    const Part part
  )
  {
    constexpr std::uint32_t kBlocks = 256;
    std::atomic<std::uint64_t> different{0};
    std::vector<std::uint32_t> blocks;
    for (std::uint32_t block = part.index - 1; block < kBlocks; block += part.count) {
      blocks.push_back(block);
    }
    const auto report = [&](const char* const what, const std::uint32_t bits) {
      if (different++ < 16) {
        const std::scoped_lock lock(gPrint);
        std::println("  {} of {:08X}", what, bits);
      }
    };
    ForEachInParallel(static_cast<std::uint32_t>(blocks.size()), [&](const std::uint32_t i) {
      const std::uint32_t first = blocks[i] << 24;
      for (std::uint32_t low = 0; low < (1u << 24); ++low) {
        const std::uint32_t bits = first | low;
        const float x = std::bit_cast<float>(bits);
        const fma::SineCosine both = fma::SinCosf(x);
        if (!SameBits(both.sine, fma::Sinf(x)) || !SameBits(both.cosine, fma::Cosf(x))) {
          report("SinCosf", bits);
        }
        // legacy/math/X87Math.cpp asks these two inside the domain only.
        if (x >= -1.0f && x <= 1.0f) {
          if (!SameBits(fma::Acosf(x), static_cast<float>(fma::Acos(static_cast<double>(x))))) {
            report("Acosf", bits);
          }
          if (!SameBits(fma::Asinf(x), static_cast<float>(fma::Asin(static_cast<double>(x))))) {
            report("Asinf", bits);
          }
        }
        // One pair in 64 of each kind: any two doubles, two of nearby exponents, and a float with a float.
        if ((low & 63u) == 0) {
          const std::uint64_t a = Mix(bits);
          const std::uint64_t b = Mix(a);
          const double anyX = std::bit_cast<double>(a);
          const double anyY = std::bit_cast<double>(b);
          const double nearY = std::bit_cast<double>(((a & 0xFFF0000000000000ull) - ((b >> 60) << 52)) | (b >> 12));
          const double pairs[3][2] = {
            {anyX, anyY},
            {anyX, nearY},
            {static_cast<double>(x), static_cast<double>(std::bit_cast<float>(static_cast<std::uint32_t>(b)))}
          };
          for (const auto& pair : pairs) {
            double remainder = 0.0;
            if (fma::SmallRemainder(pair[0], pair[1], remainder) && !SameBits(remainder, std::fmod(pair[0], pair[1]))) {
              report("SmallRemainder of the pairs", bits);
            }
          }
        }
      }
    });
    std::println(
      "{:26} {:>11} floats, {} differ", "own", static_cast<std::uint64_t>(blocks.size()) << 24, different.load()
    );
    return different == 0;
  }

  [[nodiscard]] int Usage()
  {
    std::println(
      stderr,
      "usage: scfa_x87_fma_check --stored <digests.txt> [--part <i>/<n>] [set...] | --unit [--part <i>/<n>] [set...] "
      "[--any-processor] | --own [--part <i>/<n>]"
    );
    return 2;
  }
} // namespace

int main(
  const int argc,
  char** const argv
)
{
  std::vector<std::string_view> args(argv + 1, argv + argc);
  if (args.empty()) {
    return Usage();
  }
  if (!fma::Usable()) {
    std::println(stderr, "this processor has no fused multiply-add: the routines cannot run here");
    return 2;
  }
  const std::string_view mode = args[0];
  std::size_t next = 1;
  std::optional<std::vector<StoredDigests>> stored;
  if (mode == "--stored") {
    if (args.size() < 2) {
      return Usage();
    }
    const std::optional<std::string> text = ReadFile(argv[2]);
    std::string error = "cannot read it";
    stored = text ? ParseDigests(*text, error) : std::nullopt;
    if (!stored) {
      std::println(stderr, "{}: {}", args[1], error);
      return 2;
    }
    next = 2;
  } else if (mode == "--unit") {
    const bool any = args.back() == "--any-processor";
    if (any) {
      args.pop_back();
    }
    if (!IsIntel() && !any) {
      std::println(stderr, "not an Intel processor: its x87 unit rounds some results in another way (--any-processor)");
      return 2;
    }
  } else if (mode != "--own") {
    return Usage();
  }
  Part part;
  if (args.size() > next + 1 && args[next] == "--part") {
    const std::optional<Part> given = ParsePart(args[next + 1]);
    if (!given) {
      return Usage();
    }
    part = *given;
    next += 2;
  }
  if (mode == "--own") {
    return CheckOwn(part) ? 0 : 1;
  }

  std::vector<const CaseSet*> sets;
  for (; next < args.size(); ++next) {
    const CaseSet* const set = FindCaseSet(args[next]);
    if (set == nullptr || !IsFmaRoutine(*set->routine)) {
      std::println(stderr, "no set {} of a routine that X87Fma.h has", args[next]);
      return 2;
    }
    sets.push_back(set);
  }
  if (sets.empty()) {
    for (const CaseSet& set : CaseSets()) {
      if (IsFmaRoutine(*set.routine)) {
        sets.push_back(&set);
      }
    }
  }
  return CheckSets(sets, part, stored ? &*stored : nullptr) ? 0 : 1;
}

// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Engine addition (#262): records what an Intel CPU's x87 unit gives (legacy/math/X87Math64.S), and lists the
// inputs for which the software (legacy/math/X87Soft.h) gives other bits. x86-64 only.
//
//   scfa_x87_oracle record <set> <folder>      writes digests-<set>.txt and mismatches-<set>.txt
//   scfa_x87_oracle fill <hard cases> <folder> writes the hard cases with their outputs, and mismatches-hard-cases.txt
//
// `scfa_x87_soft_digest --list` names the sets. It refuses any CPU but an Intel one: AMD's fpatan gives other last
// bits, and Rosetta and QEMU compute the x87 in software
// (https://github.com/Draiget/scfa-re/blob/master/docs/development/X87_MATH.md#reference-intel). An emulator may take
// an Intel CPU's name, so the bare instructions must also give what an Intel CPU gave for the stored hard cases.
// `--rehearse` as the last argument runs it on any CPU: its files are named rehearsal-..., so that they replace no
// recording, and are marked, so that no check accepts them.

#include "X87Cases.h"
#include "X87Files.h"

#include <cpuid.h>

#include <algorithm>
#include <bit>
#include <cstdio>
#include <cstring>
#include <format>
#include <optional>
#include <print>
#include <string>
#include <string_view>
#include <vector>

using namespace x87_reference;

namespace
{
  // ---- the bare instructions -------------------------------------------------------------------

  /**
   * The ten bytes `fld m80` and `fstp m80` move, all 80 bits of a register.
   */
  struct Memory
  {
    unsigned char bytes[10];
  };

  [[nodiscard]] Memory ToMemory(
    const Extended value
  ) noexcept
  {
    Memory memory;
    std::memcpy(memory.bytes, &value.significand, 8);
    std::memcpy(memory.bytes + 8, &value.signExponent, 2);
    return memory;
  }

  [[nodiscard]] Extended FromMemory(
    const Memory& memory
  ) noexcept
  {
    Extended value;
    std::memcpy(&value.significand, memory.bytes, 8);
    std::memcpy(&value.signExponent, memory.bytes + 8, 2);
    return value;
  }

  /**
   * The precision control does not reach these instructions: they give 64 bits at any setting.
   */
  Extended HardwareFsin(
    const Extended operand
  )
  {
    const Memory x = ToMemory(operand);
    Memory result;
    __asm__("fldt %1\n\tfsin\n\tfstpt %0" : "=m"(result) : "m"(x) : "st");
    return FromMemory(result);
  }

  Extended HardwareFcos(
    const Extended operand
  )
  {
    const Memory x = ToMemory(operand);
    Memory result;
    __asm__("fldt %1\n\tfcos\n\tfstpt %0" : "=m"(result) : "m"(x) : "st");
    return FromMemory(result);
  }

  Extended HardwareFptan(
    const Extended operand
  )
  {
    const Memory x = ToMemory(operand);
    Memory result;
    // It pushes 1.0 above the tangent.
    __asm__("fldt %1\n\tfptan\n\tfstp %%st(0)\n\tfstpt %0" : "=m"(result) : "m"(x) : "st", "st(1)");
    return FromMemory(result);
  }

  Extended HardwareF2xm1(
    const Extended operand
  )
  {
    const Memory x = ToMemory(operand);
    Memory result;
    __asm__("fldt %1\n\tf2xm1\n\tfstpt %0" : "=m"(result) : "m"(x) : "st");
    return FromMemory(result);
  }

  Extended HardwareFyl2x(
    const Extended first,
    const Extended second
  )
  {
    const Memory y = ToMemory(first);
    const Memory x = ToMemory(second);
    Memory result;
    __asm__("fldt %1\n\tfldt %2\n\tfyl2x\n\tfstpt %0" : "=m"(result) : "m"(y), "m"(x) : "st", "st(1)");
    return FromMemory(result);
  }

  Extended HardwareFpatan(
    const Extended first,
    const Extended second
  )
  {
    const Memory y = ToMemory(first);
    const Memory x = ToMemory(second);
    Memory result;
    __asm__("fldt %1\n\tfldt %2\n\tfpatan\n\tfstpt %0" : "=m"(result) : "m"(y), "m"(x) : "st", "st(1)");
    return FromMemory(result);
  }

  constexpr Implementation kHardware = {
    .sinf = msvc8_x87_sinf,
    .cosf = msvc8_x87_cosf,
    .tanf = msvc8_x87_tanf,
    .roundToInt = msvc8_x87_round_to_int,
    .exp = msvc8_x87_intrinsic_exp,
    .ln = msvc8_x87_intrinsic_ln,
    .log10 = msvc8_x87_intrinsic_log10,
    .asin = msvc8_x87_asin,
    .acos = msvc8_x87_acos,
    .atan2f = msvc8_x87_atan2f,
    .pow = msvc8_x87_pow,
    .atan2Difference = msvc8_x87_atan2_difference,
    .atan2Plus = msvc8_x87_atan2_plus,
    .sinTimesCos = msvc8_x87_sin_times_cos,
    .sinOfProductTimes = msvc8_x87_sin_of_product_times,
    .cosTimesCos = msvc8_x87_cos_times_cos,
    .twisterWordInRange = msvc8_x87_twister_word_in_range,
    .slerpSphericalBlend = msvc8_x87_slerp_spherical_blend,
    .lnQuotient = msvc8_x87_intrinsic_ln_quotient,
    .scaledLnQuotient = msvc8_x87_scaled_ln_quotient,
    .bilinearHeight = msvc8_x87_bilinear_height,
    .subtractBilinearHeight = msvc8_x87_subtract_bilinear_height,
    .scaleVectorMaxLength = msvc8_x87_scale_vector_max_length,
    .scaleVectorToLength = msvc8_x87_scale_vector_to_length,
    .scaleVector = msvc8_x87_scale_vector,
    .scaleVectorToLengthOf = msvc8_x87_scale_vector_to_length_of,
    .boxRadiusOnAxis = msvc8_x87_box_radius_on_axis,
    .vectorLengthZyx = msvc8_x87_vector_length_zyx,
    .fsin = HardwareFsin,
    .fcos = HardwareFcos,
    .fptan = HardwareFptan,
    .f2xm1 = HardwareF2xm1,
    .fyl2x = HardwareFyl2x,
    .fpatan = HardwareFpatan,
  };

  // ---- the CPU ---------------------------------------------------------------------------------

  /**
   * tests/x87_reference/hard-cases.txt as a string literal: cmake/ScfaX87.cmake writes the header.
   */
  constexpr std::string_view kHardCases =
#include <x87-hard-cases.inc>
    ;

  /**
   * @brief Compares the bare instructions with the stored results of an Intel CPU.
   *
   * The game's code has no part in it: a change to it may be what a new recording is for.
   *
   * @return The first that differs, or nothing when all are equal.
   */
  [[nodiscard]] std::optional<std::string> FirstOtherResult()
  {
    std::string error;
    const auto cases = ParseHardCases(kHardCases, error);
    if (!cases) {
      return "hard-cases.txt: " + error;
    }
    std::size_t compared = 0;
    for (const HardCase& hard : *cases) {
      const Routine& routine = *hard.routine;
      if (!hard.recorded || !IsInstruction(routine)) {
        continue;
      }
      Outputs out{};
      routine.evaluate(kHardware, hard.in, out);
      if (out != hard.out) {
        return std::format(
          "{} = {}, on an Intel CPU {}",
          Describe(routine, hard.in),
          Hex(routine.outputs, out),
          Hex(routine.outputs, hard.out)
        );
      }
      ++compared;
    }
    return compared != 0 ? std::nullopt
                         : std::optional<std::string>("hard-cases.txt has no results to compare it with");
  }

  struct Cpu
  {
    std::string name;
    std::string objection; ///< Why its x87 results are not the reference, or empty.
  };

  [[nodiscard]] Cpu ReadCpu()
  {
    unsigned highest = 0;
    unsigned vendor[3] = {};
    __get_cpuid(0, &highest, &vendor[0], &vendor[2], &vendor[1]);
    unsigned words[12] = {};
    for (unsigned leaf = 0; leaf < 3; ++leaf) {
      unsigned* const out = words + leaf * 4;
      __get_cpuid(0x80000002u + leaf, out, out + 1, out + 2, out + 3);
    }
    char name[sizeof(words) + 1] = {};
    std::memcpy(name, words, sizeof(words));
    Cpu cpu{.name = name};
    // Rosetta gives Intel's vendor string, with the name "VirtualApple".
    cpu.objection = std::memcmp(vendor, "GenuineIntel", 12) != 0 || cpu.name.find("Intel") == std::string::npos
      ? "not an Intel CPU"
      : FirstOtherResult().value_or("");
    return cpu;
  }

  // ---- the comparison --------------------------------------------------------------------------

  /**
   * What a block of cases gave: the digest of the hardware's outputs, and where the software's differ.
   */
  struct Block
  {
    std::uint64_t listed = 64; ///< The most differences to list; all are counted.
    std::uint64_t digest = 0;
    std::uint64_t cases = 0;
    std::uint64_t different = 0;
    /**
     * Registers only: the largest distance in units of the 64th bit, or 2^63 where sign or exponent differ.
     */
    std::uint64_t farthest = 0;
    std::string list;
  };

  void Compare(
    const Routine& routine,
    const Inputs& in,
    const Outputs& hardware,
    Block& block
  )
  {
    Outputs software{};
    routine.evaluate(kSoftware, in, software);
    const std::size_t lanes = routine.outputs.size();
    if (std::equal(hardware.begin(), hardware.begin() + lanes, software.begin())) {
      return;
    }
    if (routine.outputs.starts_with("qh")) {
      const std::uint64_t distance = hardware[1] != software[1] ? 1ull << 63
        : hardware[0] > software[0]                             ? hardware[0] - software[0]
                                                                : software[0] - hardware[0];
      block.farthest = std::max(block.farthest, distance);
    }
    if (++block.different <= block.listed) {
      block.list += std::format(
        "{} = {} software {}\n", Describe(routine, in), Hex(routine.outputs, hardware), Hex(routine.outputs, software)
      );
    }
  }

  [[nodiscard]] Block RecordBlock(
    const CaseSet& set,
    const std::uint32_t index
  )
  {
    Block block;
    Digest digest;
    Outputs hardware{};
    ForEachCase(set, index, [&](const Inputs& in) {
      set.routine->evaluate(kHardware, in, hardware);
      for (std::size_t lane = 0; lane < set.routine->outputs.size(); ++lane) {
        digest.Add(hardware[lane]);
      }
      Compare(*set.routine, in, hardware, block);
      ++block.cases;
    });
    block.digest = digest.Value();
    return block;
  }

  // ---- the results -----------------------------------------------------------------------------

  /**
   * @return The texts of mismatches-<set>.txt and digests-<set>.txt.
   */
  std::vector<std::string> Record(
    const CaseSet& set,
    const std::string& header
  )
  {
    std::vector<Block> blocks(set.blocks);
    ForEachInParallel(set.blocks, [&](const std::uint32_t i) {
      blocks[i] = RecordBlock(set, i);
    });
    std::vector<std::uint64_t> digests;
    std::uint64_t cases = 0;
    std::uint64_t different = 0;
    std::uint64_t farthest = 0;
    std::string counts;
    std::string list;
    for (std::uint32_t i = 0; i < set.blocks; ++i) {
      const Block& block = blocks[i];
      digests.push_back(block.digest);
      cases += block.cases;
      different += block.different;
      farthest = std::max(farthest, block.farthest);
      if (block.different != 0) {
        counts += std::format("# block {}: {} differ\n", i, block.different);
      }
      list += block.list;
    }
    std::string summary = std::format("{}: {} cases, {} differ", set.name, cases, different);
    if (farthest != 0) {
      summary += std::format(", by up to {} in the 64th bit", farthest);
    }
    std::println("{}", summary);
    return {std::format("{}# {}\n{}{}", header, summary, counts, list), header + FormatDigests(set, digests)};
  }

  /**
   * @return The texts of mismatches-hard-cases.txt and hard-cases.txt, or nothing when `path` cannot be read.
   */
  std::optional<std::vector<std::string>> Fill(
    const std::string& path,
    const std::string& header
  )
  {
    const std::optional<std::string> text = ReadFile(path.c_str());
    std::string error = "cannot read it";
    auto cases = text ? ParseHardCases(*text, error) : std::nullopt;
    if (!cases) {
      std::println(stderr, "{}: {}", path, error);
      return std::nullopt;
    }
    Block block;
    block.listed = cases->size();
    std::size_t changed = 0;
    for (HardCase& hard : *cases) {
      const Outputs before = hard.out;
      hard.out = {};
      hard.routine->evaluate(kHardware, hard.in, hard.out);
      changed += hard.recorded && hard.out != before ? 1 : 0;
      hard.recorded = true;
      Compare(*hard.routine, hard.in, hard.out, block);
    }
    const std::string summary = std::format(
      "hard cases: {}, {} differ, {} not what the file recorded before", cases->size(), block.different, changed
    );
    std::println("{}", summary);
    return std::vector{std::format("{}# {}\n{}", header, summary, block.list), header + FormatHardCases(*cases)};
  }
} // namespace

int main(
  const int argc,
  char** const argv
)
{
  std::vector<std::string> args(argv + 1, argv + argc);
  const bool rehearse = !args.empty() && args.back() == "--rehearse";
  if (rehearse) {
    args.pop_back();
  }
  if (args.size() != 3 || (args[0] != "record" && args[0] != "fill")) {
    std::println(stderr, "usage: scfa_x87_oracle record <set> <folder> | fill <hard cases> <folder> [--rehearse]");
    return 2;
  }

  const Cpu cpu = ReadCpu();
  if (!cpu.objection.empty() && !rehearse) {
    std::println(stderr, "the x87 results of {} are not the reference: {}", cpu.name, cpu.objection);
    return 2;
  }
  const std::string header =
    std::format("# scfa_x87_oracle {} {}, {}\n", args[0], args[0] == "fill" ? "hard-cases.txt" : args[1], cpu.name);
  if (args[0] == "fill") {
    return WriteResults(Disk(), args[2], {"mismatches-hard-cases", "hard-cases"}, rehearse, [&] {
      return Fill(args[1], header);
    });
  }
  const CaseSet* const set = FindCaseSet(args[1]);
  if (set == nullptr) {
    std::println(stderr, "no set {}", args[1]);
    return 2;
  }
  const std::string name(set->name);
  return WriteResults(Disk(), args[2], {"mismatches-" + name, "digests-" + name}, rehearse, [&] {
    return std::optional(Record(*set, header));
  });
}

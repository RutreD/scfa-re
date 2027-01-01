// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: finds, in the disassembly of a 32-bit program, each SSE register whose value
// lives on over an x87 calculation. cmake/ScfaX87Registers.cmake runs it after the link.
#pragma once

#include <array>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace x87
{
  /**
   * Reads what `llvm-objdump -d --no-show-raw-insn --x86-asm-syntax=intel` prints, line by line.
   *
   * GUARDED(sim-parity): no SSE register is read after an x87 calculation unless it was written after it.
   *
   * - Why: Rosetta, which runs the 32-bit game under Wine on a Mac with Apple silicon, computes with a wrong register
   *   there, and that player's game leaves the others'. A processor keeps the registers, so no test on one shows it.
   * - Cure: `SCFA_X87` in src/legacy/math/X87Block.h, which names every SSE register as overwritten.
   * - What counts: the instructions of #Calculates. Only assembly blocks have them, each of ours goes through
   *   `SCFA_X87`, and so the right number is 0. Not all of them were seen to go wrong; the next Rosetta may differ.
   * - What it does not see: a value that is read behind a jump, a label or a call. No fault was seen there: a jump
   *   between the two made the result right.
   * - What it leaves out: `fld`, `fst`, `fild`, `fistp`, `fadd`, `fsub` and `fmul`. The compiler writes these itself,
   *   for the result of a call and for 64-bit integers, where nobody can name the registers. So they were tried: each
   *   straight piece of code in which a register lives over any x87 instruction, 232 in the game of December 2026,
   *   85 of them with a `fistp` to 64 bits, ran with its own bytes and 40 random states under Rosetta. 231 gave to the
   *   last bit what two processors gave. The other one read an address that Windows does not have, and gave what an
   *   emulator gave. So did three more, where only a part of the register is old, tried under Rosetta alone. In a
   *   program with the fault the same trial found it:
   *   https://github.com/SergiusDu/scfa-re/actions/runs/51270360648
   */
  class Reader
  {
  public:
    /**
     * One read of a register that lived over an x87 calculation.
     */
    struct Find
    {
      std::string calculation; ///< the line of the x87 instruction
      std::string read;        ///< the line that reads the register
    };

    void Line(
      const std::string_view line
    )
    {
      const std::size_t colon = line.find(':');
      const std::size_t begin = colon == std::string_view::npos ? colon : line.find_first_not_of(" \t", colon + 1);
      if (begin == std::string_view::npos || line.find_first_not_of(" 0123456789abcdef") != colon) {
        mCalculation.clear(); // the name of a function, or no code
        return;
      }
      const std::string_view code = line.substr(begin, line.find_first_of("#<", begin) - begin);
      const std::string_view name = code.substr(0, code.find_first_of(" \t"));
      const std::string_view operands = code.substr(name.size());
      ++mInstructions;

      if (Calculates(name)) {
        ++mCalculations;
        mCalculation = line;
        mLives.fill(kWhole);
      } else if (name.starts_with('j') || name.starts_with("call") || name.starts_with("ret") || name == "int3") {
        mCalculation.clear();
      } else if (!mCalculation.empty()) {
        Uses(line, name, operands);
      }
    }

    [[nodiscard]] std::size_t Instructions() const
    {
      return mInstructions;
    }
    [[nodiscard]] std::size_t Calculations() const
    {
      return mCalculations;
    }
    [[nodiscard]] const std::vector<Find>& Finds() const
    {
      return mFinds;
    }

    /**
     * Whether `name` is an x87 instruction that only an assembly block has.
     */
    [[nodiscard]] static bool Calculates(
      const std::string_view name
    )
    {
      for (const std::string_view start : {
             "fpatan", "fptan", "fsin", "fcos", "fyl2x", "f2xm1", "fscale", "frndint", "fprem", "fsqrt", "fdiv", "fidiv"
           }) {
        if (name.starts_with(start)) {
          return true;
        }
      }
      return false;
    }

  private:
    static constexpr std::size_t kNone = 8;

    /**
     * The number of the first SSE register in `text`, or #kNone. The `xmmword` of a size is none.
     */
    [[nodiscard]] static std::size_t Register(
      const std::string_view text
    )
    {
      for (std::size_t at = text.find("xmm"); at != std::string_view::npos; at = text.find("xmm", at + 3)) {
        if (at + 3 < text.size() && text[at + 3] >= '0' && text[at + 3] < '8') {
          return static_cast<std::size_t>(text[at + 3] - '0');
        }
      }
      return kNone;
    }

    /**
     * Quarters of a register, one bit for each `float`, the lowest first.
     */
    static constexpr unsigned kLowest = 0b0001;
    static constexpr unsigned kLower = 0b0011;
    static constexpr unsigned kUpper = 0b1100;
    static constexpr unsigned kWhole = 0b1111;

    /**
     * The quarters that an instruction reads and writes.
     */
    struct Quarters
    {
      unsigned readsTarget; ///< of the first operand
      unsigned readsSource; ///< of the second one
      unsigned writes;      ///< of the first operand, when it is a register. What is left out keeps its old value
    };

    /**
     * What the instruction `name` does with its operands. An unknown one reads both as a whole.
     *
     * @param loads whether the second operand is memory or a general register
     */
    [[nodiscard]] static Quarters Of(
      const std::string_view name,
      const bool loads
    )
    {
      const bool packed = name.starts_with('p') && !name.starts_with("pshuf"); // `pabsd` is no `sd`
      const auto size = [](const std::string_view type) {
        return type.ends_with("ss") ? kLowest : type.ends_with("sd") ? kLower : kWhole;
      };
      if (name == "movss" || name == "movsd") { // a load clears the rest, a copy keeps it
        return {0, size(name), loads ? kWhole : size(name)};
      }
      if (name == "movlps" || name == "movlpd") {
        return {0, kLower, kLower};
      }
      if (name == "movhps" || name == "movhpd") {
        return {0, kUpper, kUpper};
      }
      if (name == "movhlps") {
        return {0, kUpper, kLower};
      }
      if (name == "movlhps") {
        return {0, kLower, kUpper};
      }
      if (name == "movd" || name == "movq") {
        return {0, name == "movd" ? kLowest : kLower, kWhole};
      }
      if (name.starts_with("cvt")) {
        const std::size_t to = name.find('2');
        const std::string_view from = name.substr(0, to);
        const std::string_view into = to == std::string_view::npos ? name : name.substr(to);
        const bool widens = into.ends_with("pd") && !from.ends_with("pd");
        return {0, widens ? kLower : size(from), size(into)};
      }
      if (name.contains("comis")) {
        return {size(name), size(name), 0};
      }
      const unsigned part = packed ? kWhole : size(name);
      const bool replaces = name.starts_with("mov") || name.starts_with("sqrt") || name.starts_with("rcp") ||
        name.starts_with("rsqrt") || name.starts_with("pshuf");
      return {replaces ? 0 : part, part, part};
    }

    void Uses(
      const std::string_view line,
      const std::string_view name,
      const std::string_view operands
    )
    {
      const std::size_t comma = operands.find(',');
      const std::size_t target = Register(operands.substr(0, comma));
      const std::size_t source = comma == std::string_view::npos ? kNone : Register(operands.substr(comma));
      const Quarters quarters = Of(name, source == kNone);

      const bool clears = target == source && (name.contains("xor") || name.starts_with("pcmpeq"));
      const bool readsTarget = target != kNone && (mLives[target] & quarters.readsTarget) != 0;
      const bool readsSource = source != kNone && (mLives[source] & quarters.readsSource) != 0;
      if (!clears && (readsTarget || readsSource)) {
        mFinds.push_back({mCalculation, std::string(line)});
        mLives.fill(0); // one find for each calculation
      }
      if (target != kNone) {
        mLives[target] &= ~quarters.writes;
      }
    }

    std::string mCalculation;             ///< the last one of this straight piece of code; empty: none yet
    std::array<unsigned, kNone> mLives{}; ///< the quarters of each register not written since that calculation
    std::size_t mInstructions = 0;
    std::size_t mCalculations = 0;
    std::vector<Find> mFinds;
  };
} // namespace x87

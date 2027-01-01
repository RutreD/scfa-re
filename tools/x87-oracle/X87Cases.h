// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Engine addition (#262): the inputs, digests and reference files of the x87 checks.
#pragma once

#include "legacy/math/X87Routines.h"
#include "legacy/math/X87Soft.h"

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

/**
 * @brief What the recorder on an Intel CPU (X87Oracle.cpp), the check on any CPU (X87SoftDigest.cpp), the
 * hard-case generator (X87HardCases.cpp) and the unit test (tests/x87_soft) share: one table of routines, one
 * set of inputs, one digest and one reader and writer per file, so none of them can disagree with another.
 *
 * @see [Checks](https://github.com/Draiget/scfa-re/blob/master/docs/development/X87_MATH.md#checks)
 */
namespace x87_reference
{
  using Extended = fa::x87::testing::Extended;

  /**
   * Every x87 routine as a function pointer: the software's, or the x87 unit's.
   */
  struct Implementation
  {
    decltype(&msvc8_x87_sinf) sinf;
    decltype(&msvc8_x87_cosf) cosf;
    decltype(&msvc8_x87_tanf) tanf;
    decltype(&msvc8_x87_round_to_int) roundToInt;
    decltype(&msvc8_x87_intrinsic_exp) exp;
    decltype(&msvc8_x87_intrinsic_ln) ln;
    decltype(&msvc8_x87_intrinsic_log10) log10;
    decltype(&msvc8_x87_asin) asin;
    decltype(&msvc8_x87_acos) acos;
    decltype(&msvc8_x87_atan2f) atan2f;
    decltype(&msvc8_x87_pow) pow;
    decltype(&msvc8_x87_atan2_difference) atan2Difference;
    decltype(&msvc8_x87_atan2_plus) atan2Plus;
    decltype(&msvc8_x87_sin_times_cos) sinTimesCos;
    decltype(&msvc8_x87_sin_of_product_times) sinOfProductTimes;
    decltype(&msvc8_x87_cos_times_cos) cosTimesCos;
    decltype(&msvc8_x87_twister_word_in_range) twisterWordInRange;
    decltype(&msvc8_x87_slerp_spherical_blend) slerpSphericalBlend;
    decltype(&msvc8_x87_intrinsic_ln_quotient) lnQuotient;
    decltype(&msvc8_x87_scaled_ln_quotient) scaledLnQuotient;
    decltype(&msvc8_x87_bilinear_height) bilinearHeight;
    decltype(&msvc8_x87_subtract_bilinear_height) subtractBilinearHeight;
    decltype(&msvc8_x87_scale_vector_max_length) scaleVectorMaxLength;
    decltype(&msvc8_x87_scale_vector_to_length) scaleVectorToLength;
    decltype(&msvc8_x87_scale_vector) scaleVector;
    decltype(&msvc8_x87_scale_vector_to_length_of) scaleVectorToLengthOf;
    decltype(&msvc8_x87_box_radius_on_axis) boxRadiusOnAxis;
    decltype(&msvc8_x87_vector_length_zyx) vectorLengthZyx;
    /**
     * @name The bare instructions on whole registers; of two operands, y comes first.
     * @{
     */
    Extended (*fsin)(Extended x);
    Extended (*fcos)(Extended x);
    Extended (*fptan)(Extended x);
    Extended (*f2xm1)(Extended x);
    Extended (*fyl2x)(Extended y, Extended x);
    Extended (*fpatan)(Extended y, Extended x);
    /**
     * @}
     */
  };

  /**
   * legacy/math/x87.
   */
  extern const Implementation kSoftware;

  inline constexpr std::size_t kMaxInputs = 18;
  inline constexpr std::size_t kMaxOutputs = 4;
  using Inputs = std::array<std::uint64_t, kMaxInputs>;
  using Outputs = std::array<std::uint64_t, kMaxOutputs>;

  /**
   * @brief One routine: its name, the kinds of its values, and the call.
   *
   * A kind is one letter, and a value is that type's bits, zero-extended:
   *
   * | Kind | Type |
   * |---|---|
   * | `f` | binary32 |
   * | `d` | binary64 |
   * | `u` | 32-bit integer |
   * | `q` | an 80-bit value's significand |
   * | `h` | an 80-bit value's sign and exponent |
   */
  struct Routine
  {
    std::string_view name;
    std::string_view inputs;
    std::string_view outputs;
    void (*evaluate)(const Implementation& x87, const Inputs& in, Outputs& out);
  };

  [[nodiscard]] std::span<const Routine> Routines() noexcept;
  /**
   * Whether it gives its inputs to one x87 instruction and nothing else, so that no change to the game's code alters
   * the result: whole registers in, a whole register out.
   */
  [[nodiscard]] bool IsInstruction(const Routine& routine) noexcept;

  /**
   * How the inputs of a set are formed from a case's index.
   */
  enum class Source
  {
    /**
     * The index is the bits of a float: all 2^32, widened for a routine that takes a double.
     */
    EveryFloat,
    /**
     * Every bit pattern of a float as one argument of two, the other a constant the game uses there.
     */
    EveryFloatWithConstant,
    /**
     * Every 24-bit significand at every exponent of a range: each block holds one exponent and sign. That is what
     * a register holds after a float is loaded, or after a product or quotient at 24-bit precision, whose exponents
     * go beyond a float's.
     */
    EveryRegister24,
    /**
     * Every pair of floats whose `fpatan` lands within 32 units of the 64th bit of a value halfway between two
     * floats, where one unit can change the float `atan2f` stores. The index is such a halfway value, and most
     * have no pair. Pairs of the same ratio count once. The software's own `fptan` and `fpatan` find them, so a
     * change to either can change the digest by changing the inputs.
     */
    ArctangentEdges,
    /**
     * Every pair of floats, by ratio, whose y/x lies exactly halfway between two denormal floats. The arctangent is
     * less by under one unit of the 64th bit, so the register decides which of the two `atan2f` stores. The index is
     * the halfway value.
     */
    SubnormalTies,
    /**
     * Two operands y for every positive finite float x that is not a power of two. `fyl2x` is y times a 67-bit log2(x),
     * rounded once to 64 bits. One y puts that product a few last places below a rounding boundary, the other as little
     * above one. A register equal at both holds the processor's log2(x) to within a tiny part of the software's last
     * bit, so the results for all other y follow, as long as the processor's log2(x) does not depend on y
     * (LogarithmProducts samples that).
     *
     * LogarithmBoundsOfPowers has the powers of two: few of their products come near a boundary.
     */
    LogarithmBounds,
    /**
     * The same two y for random doubles x, a quarter of them next to 1. A sample.
     */
    LogarithmBoundsOfDoubles,
    /**
     * Every normal power of two 2^E of a register but 1. Its logarithm is the whole number E, but the procedure's sum
     * of table entries is one unit of the 67th bit smaller for E < 0. Two y make y E a tie, which rounds the other
     * way at the least change of E, so they tell which value the processor has. Two more hold the smaller one.
     * Where |E| is a power of two, both values give the same register for every y.
     */
    LogarithmBoundsOfPowers,
    /**
     * The same two y for x from 7/8 to 9/8, where the logarithm is a series without a table: every float, then
     * random 64-bit x spread evenly over the binades of |x - 1|, which are a sample.
     */
    LogarithmBoundsNearOne,
    /**
     * Random floats x, one in 16 a power of two, each with 16 random 64-bit y at any double's exponent. A sample.
     */
    LogarithmProducts,
    /**
     * Operands with every significant bit random: 53 for a double, 64 for a register. Their exponents are those
     * from which the routine still computes something. A sample.
     */
    FullWidth,
    /**
     * A mixed counter picks each input: ranges the game uses, powers of two, denormals, any bits. A sample.
     */
    Corpus,
  };

  /**
   * A fixed sequence of inputs of one routine, cut into blocks that each have a digest.
   */
  struct CaseSet
  {
    std::string_view name;
    const Routine* routine = nullptr;
    Source source = Source::Corpus;
    std::uint32_t blocks = 0;
    std::uint64_t casesPerBlock = 0;
    int lowestExponent = 0;  ///< EveryRegister24, FullWidth, ArctangentEdges: the first blocks' exponent, unbiased.
    bool bothSigns = false;  ///< EveryRegister24: positive and negative blocks alternate.
    int highestExponent = 0; ///< FullWidth: the last exponent, unbiased.
    std::size_t constantLane = 0; ///< EveryFloatWithConstant: which of the two arguments is the constant.
    float constant = 0.0f;        ///< EveryFloatWithConstant: its value.

    /**
     * Whether each index is one case. The sources of pairs form theirs a block at a time.
     */
    [[nodiscard]] bool IsIndexed() const noexcept
    {
      return source == Source::EveryFloat || source == Source::EveryFloatWithConstant ||
        source == Source::EveryRegister24 || source == Source::FullWidth || source == Source::Corpus;
    }
    /**
     * @pre `IsIndexed()`. For every source: ForEachCase.
     */
    void Form(std::uint64_t index, Inputs& in) const noexcept;
    /**
     * Calls `visit` with the inputs of each case of a block, in a fixed order. @pre Not `IsIndexed()`.
     */
    void FormBlock(std::uint32_t block, const std::function<void(const Inputs&)>& visit) const;
  };

  /**
   * Calls `visit` with the inputs of each case of a block, in the order its digest takes them.
   */
  template <typename Visit>
  void ForEachCase(
    const CaseSet& set,
    const std::uint32_t block,
    Visit&& visit
  )
  {
    if (!set.IsIndexed()) {
      set.FormBlock(block, visit);
      return;
    }
    Inputs in{};
    const std::uint64_t begin = block * set.casesPerBlock;
    for (std::uint64_t i = begin; i < begin + set.casesPerBlock; ++i) {
      set.Form(i, in);
      visit(in);
    }
  }

  /**
   * Every set, in the order the tools name and compare them.
   */
  [[nodiscard]] std::span<const CaseSet> CaseSets();
  /**
   * @return The set of that name, which lives as long as the program, or null when there is none.
   */
  [[nodiscard]] const CaseSet* FindCaseSet(std::string_view name);

  /**
   * The digest of one block's outputs. A step is a bijection of the state, so one changed word always changes it.
   */
  class Digest
  {
  public:
    void Add(
      const std::uint64_t word
    ) noexcept
    {
      mState = (mState ^ word) * 0x9E3779B97F4A7C15ull;
      mState ^= mState >> 32;
    }
    [[nodiscard]] std::uint64_t Value() const noexcept
    {
      return mState;
    }

  private:
    std::uint64_t mState = 0xCBF29CE484222325ull;
  };

  struct BlockResult
  {
    std::uint64_t digest = 0;
    std::uint64_t cases = 0;
  };
  [[nodiscard]] BlockResult EvaluateBlock(const Implementation& x87, const CaseSet& set, std::uint32_t block);

  /**
   * @brief Calls `task(i)` for every i below `count` on every logical CPU of the host.
   *
   * Threads take the next index as they finish one, so slow cores take fewer. A task stores its result by its
   * index, which keeps the results independent of the thread count.
   */
  void ForEachInParallel(std::uint32_t count, const std::function<void(std::uint32_t)>& task);

  /**
   * `routine(inputs)`, for a message.
   */
  [[nodiscard]] std::string Describe(const Routine& routine, const Inputs& in);
  /**
   * Where a block's inputs start, for a message.
   */
  [[nodiscard]] std::string DescribeBlock(const CaseSet& set, std::uint32_t block);
  /**
   * Values in hexadecimal, each as wide as its kind, with a space between.
   */
  [[nodiscard]] std::string Hex(std::string_view kinds, std::span<const std::uint64_t> values);

  /**
   * @name Digest file: `set <name> <blocks> <cases per block>`, then the blocks' digests in order.
   * @{
   */
  struct StoredDigests
  {
    const CaseSet* set = nullptr;
    std::vector<std::uint64_t> blocks;
  };
  [[nodiscard]] std::string FormatDigests(const CaseSet& set, std::span<const std::uint64_t> blocks);
  /**
   * @return Nothing and a reason in `error` for a malformed file, or one an emulated x87 unit wrote.
   */
  [[nodiscard]] std::optional<std::vector<StoredDigests>> ParseDigests(std::string_view text, std::string& error);
  /**
   * @}
   */

  /**
   * @name Hard-case file: `routine <name>`, then one line per case: its inputs, `=`, its outputs.
   * @{
   */
  struct HardCase
  {
    const Routine* routine = nullptr;
    Inputs in{};
    Outputs out{};
    /**
     * False until an Intel CPU gave the outputs (`?` in the file).
     */
    bool recorded = false;
  };
  [[nodiscard]] std::string FormatHardCases(std::span<const HardCase> cases);
  /**
   * @return Nothing and a reason in `error` for a malformed file, or one an emulated x87 unit wrote.
   */
  [[nodiscard]] std::optional<std::vector<HardCase>> ParseHardCases(std::string_view text, std::string& error);
  /**
   * @}
   */

  /**
   * The line a file recorded without an Intel x87 unit starts with; both parsers refuse it.
   */
  inline constexpr std::string_view kRehearsalLine = "rehearsal: not recorded on an Intel x87 unit";

  [[nodiscard]] std::optional<std::string> ReadFile(const char* path);
} // namespace x87_reference

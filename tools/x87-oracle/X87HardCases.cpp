// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Engine addition (#262): chooses the inputs of tests/x87_reference/hard-cases.txt: those whose exact result lies
// closest to a rounding boundary, where two implementations that differ at all differ first, and sums that cancel until
// a register's last bit is left. It writes no results; an Intel CPU fills them in (scfa_x87_oracle fill).
//
//   scfa_x87_hard_cases <output> [<hard cases to add>...]
//
// The distance to a boundary comes from this machine's C library in double, so it only ranks the inputs: an error in
// it makes a case less hard, never wrong.

#include "X87Cases.h"
#include "X87Files.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <compare>
#include <cstdint>
#include <cstdio>
#include <iterator>
#include <limits>
#include <map>
#include <numbers>
#include <optional>
#include <print>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace x87_reference;

namespace
{
  // ---- the distance to a rounding boundary -----------------------------------------------------

  /**
   * Half a unit of the 24th bit, in units of a double's last bit.
   */
  constexpr std::uint64_t kHalfUnit = 1ull << 28;

  /**
   * The arithmetic of a routine in double, with each result rounded to 24 bits as the x87 does at that precision.
   * It keeps the smallest distance any of its roundings had from a tie.
   */
  class Rounding
  {
  public:
    [[nodiscard]] std::uint64_t Least() const noexcept
    {
      return mLeast;
    }

    void Note(
      const std::uint64_t distance
    ) noexcept
    {
      mLeast = std::min(mLeast, distance);
    }

    double To24(
      const double v
    ) noexcept
    {
      if (!std::isfinite(v)) {
        mLeast = 0;
        mFinite = false;
        return v;
      }
      const auto bits = std::bit_cast<std::uint64_t>(v);
      const std::uint64_t low = bits & (2 * kHalfUnit - 1);
      if (low != 0) {
        Note(low > kHalfUnit ? low - kHalfUnit : kHalfUnit - low);
      }
      const bool up = low > kHalfUnit || (low == kHalfUnit && (bits & (2 * kHalfUnit)) != 0);
      return std::bit_cast<double>(bits - low + (up ? 2 * kHalfUnit : 0));
    }

    /**
     * The store to a float, with the float's denormals.
     * @return The stored value.
     */
    double Store(
      const double v
    ) noexcept
    {
      // Outside these bounds the float is 0 or infinite, whichever way the roundings before it went.
      (std::fabs(v) >= 0x1p-150 && std::fabs(v) <= 0x1p128 ? mShown : mHidden) = true;
      if (std::fabs(v) < 0x1p-126) {
        const double units = std::fabs(v) * 0x1p149;
        const double fraction = units - std::floor(units);
        if (fraction != 0) {
          Note(static_cast<std::uint64_t>(std::fabs(fraction - 0.5) * 0x1p29));
        }
        return static_cast<float>(v);
      }
      return static_cast<float>(To24(v));
    }

    /**
     * @return Whether a wrong rounding can show in the result: not in one that is 0 or infinite anyway, or no number.
     */
    [[nodiscard]] bool Shows() const noexcept
    {
      return mFinite && (mShown || !mHidden);
    }

  private:
    std::uint64_t mLeast = kHalfUnit;
    bool mFinite = true;
    bool mShown = false;
    bool mHidden = false;
  };

  /**
   * a * b, where a double's last bit is 1 when the product has more bits: it is no tie then, and rounds to 24 bits as
   * the whole product does.
   */
  [[nodiscard]] double Product(
    const double a,
    const double b
  ) noexcept
  {
    const double product = a * b;
    const double rest = std::fma(a, b, -product);
    if (!(std::fabs(rest) > 0)) {
      return product;
    }
    const auto bits = std::bit_cast<std::uint64_t>(product);
    const bool roundedUp = std::signbit(rest) != std::signbit(product);
    return std::bit_cast<double>((roundedUp ? bits - 1 : bits) | 1);
  }

  /**
   * x reduced as fsin, fcos and fptan do it, by the 66-bit pi: the quadrant, and the rest in double.
   */
  struct Angle
  {
    unsigned quadrant = 0;
    double rest = 0;
  };

  [[nodiscard]] Angle Reduce(
    const double x
  ) noexcept
  {
    const double magnitude = std::fabs(x);
    // From 2^63 up the instructions return their operand: there is no angle to rank.
    if (!(magnitude < 0x1p63)) {
      return {0, std::numeric_limits<double>::quiet_NaN()};
    }
    if (magnitude < 0x1p-1) {
      return {0, x};
    }
    const auto [rest, quadrant] = fa::x87::testing::ReduceAngle(fa::x87::testing::Fld(magnitude));
    const auto significand = (static_cast<unsigned __int128>(rest.high) << 3) | rest.low;
    const double size = std::ldexp(static_cast<double>(significand), rest.exponent - 66);
    return x < 0 ? Angle{(4 - quadrant) % 4, rest.negative ? size : -size}
                 : Angle{quadrant, rest.negative ? -size : size};
  }

  [[nodiscard]] double Sin(
    const double x
  ) noexcept
  {
    const Angle angle = Reduce(x);
    const double v = (angle.quadrant & 1) != 0 ? std::cos(angle.rest) : std::sin(angle.rest);
    return angle.quadrant >= 2 ? -v : v;
  }

  [[nodiscard]] double Cos(
    const double x
  ) noexcept
  {
    const Angle angle = Reduce(x);
    const double v = (angle.quadrant & 1) != 0 ? std::sin(angle.rest) : std::cos(angle.rest);
    return angle.quadrant == 1 || angle.quadrant == 2 ? -v : v;
  }

  /**
   * 2^t as exp and pow form it.
   */
  [[nodiscard]] double TwoToThe(
    Rounding& r,
    const double t
  ) noexcept
  {
    const double whole = std::nearbyint(t);
    const double fraction = r.To24(t - whole);
    return std::ldexp(r.To24(1 + std::expm1(fraction * std::numbers::ln2)), static_cast<int>(whole));
  }

  [[nodiscard]] double FloatOf(
    const std::uint64_t bits
  ) noexcept
  {
    return std::bit_cast<float>(static_cast<std::uint32_t>(bits));
  }

  [[nodiscard]] const Routine& RoutineNamed(
    const std::string_view name
  )
  {
    return *std::ranges::find(Routines(), name, &Routine::name);
  }

  /**
   * Goes through a routine's roundings for one case.
   */
  using Measure = void (*)(Rounding& r, const Inputs& in);

  void Bilinear(
    Rounding& r,
    const Inputs& in,
    const std::size_t first,
    const std::optional<double> top
  )
  {
    const auto f = [&](const std::size_t i) {
      return FloatOf(in[first + i]);
    };
    const double low = r.To24(f(0) + r.To24(r.To24(f(1) - f(0)) * f(5)));
    const double high = r.To24(f(2) + r.To24(r.To24(f(3) - f(2)) * f(5)));
    const double height = r.To24(low + r.To24(r.To24(high - low) * f(4)));
    r.Store(top ? r.To24(*top - height) : height);
  }

  void StoreScaled(
    Rounding& r,
    const Inputs& in,
    const double scale
  )
  {
    for (std::size_t lane = 0; lane < 3; ++lane) {
      r.Store(r.To24(FloatOf(in[lane]) * scale));
    }
  }

  void ArcOperands(
    Rounding& r,
    const Inputs& in,
    const bool cosine
  )
  {
    // The stored double drops 11 bits of the register: how far are they from a tie?
    const auto x = std::bit_cast<double>(in[0]);
    if (!(std::fabs(x) < 1) || std::fabs(x) < 0x1p-1000) {
      return;
    }
    static const Routine& kAsin = RoutineNamed("fpatan_asin");
    static const Routine& kAcos = RoutineNamed("fpatan_acos");
    Outputs out{};
    (cosine ? kAcos : kAsin).evaluate(kSoftware, in, out);
    const std::uint64_t low = out[0] & 0x7FF;
    r.Note(low > 0x400 ? low - 0x400 : 0x400 - low);
  }

  struct Ranked
  {
    std::string_view routine;
    Measure measure;
  };

  constexpr Ranked kRanked[] = {
    {"sinf",
     [](Rounding& r, const Inputs& in) {
    r.Store(Sin(FloatOf(in[0])));
  }},
    {"cosf",
     [](Rounding& r, const Inputs& in) {
    r.Store(Cos(FloatOf(in[0])));
  }},
    {"tanf",
     [](Rounding& r, const Inputs& in) {
    r.Store(Sin(FloatOf(in[0])) / Cos(FloatOf(in[0])));
  }},
    {"round_to_int",
     [](Rounding& r, const Inputs& in) {
    const double x = std::fabs(FloatOf(in[0]));
    if (x < 0x1p23) {
      r.Note(static_cast<std::uint64_t>(std::fabs(x - std::floor(x) - 0.5) * 0x1p29));
    }
  }},
    {"exp",
     [](Rounding& r, const Inputs& in) {
    const double x = FloatOf(in[0]);
    if (!(std::fabs(x) >= 0x1p-25 && std::fabs(x) < 128)) {
      return; // 1, 0, infinity or a NaN, however close the product comes to a boundary
    }
    r.Store(TwoToThe(r, r.To24(x * std::numbers::log2e)));
  }},
    {"ln",
     [](Rounding& r, const Inputs& in) {
    r.Store(std::log(FloatOf(in[0])));
  }},
    {"log10",
     [](Rounding& r, const Inputs& in) {
    r.Store(std::log10(FloatOf(in[0])));
  }},
    {"asin",
     [](Rounding& r, const Inputs& in) {
    ArcOperands(r, in, false);
  }},
    {"acos",
     [](Rounding& r, const Inputs& in) {
    ArcOperands(r, in, true);
  }},
    {"atan2f",
     [](Rounding& r, const Inputs& in) {
    r.Store(std::atan2(FloatOf(in[0]), FloatOf(in[1])));
  }},
    {"pow",
     [](Rounding& r, const Inputs& in) {
    const double t = std::bit_cast<double>(in[1]) * std::log2(std::bit_cast<double>(in[0]));
    if (!(std::fabs(t) >= 0x1p-25 && t >= -1075 && t <= 1024)) {
      return; // 1, 0, infinity or a NaN in the double it stores, however close the product comes to a boundary
    }
    (void)TwoToThe(r, t);
  }},
    {"atan2_difference",
     [](Rounding& r, const Inputs& in) {
    const double first = r.Store(std::atan2(FloatOf(in[0]), FloatOf(in[1])));
    r.Store(r.To24(first - std::atan2(FloatOf(in[2]), FloatOf(in[3]))));
  }},
    {"atan2_plus",
     [](Rounding& r, const Inputs& in) {
    r.Store(r.To24(std::atan2(FloatOf(in[0]), FloatOf(in[1])) + FloatOf(in[2])));
  }},
    {"sin_times_cos",
     [](Rounding& r, const Inputs& in) {
    r.Store(r.To24(Sin(FloatOf(in[0])) * Cos(FloatOf(in[1]))));
  }},
    {"sin_of_product_times",
     [](Rounding& r, const Inputs& in) {
    r.Store(r.To24(Sin(r.To24(FloatOf(in[0]) * FloatOf(in[1]))) * FloatOf(in[2])));
  }},
    {"cos_times_cos",
     [](Rounding& r, const Inputs& in) {
    r.Store(r.To24(Cos(FloatOf(in[0])) * Cos(FloatOf(in[1]))));
  }},
    {"twister_word_in_range",
     [](Rounding& r, const Inputs& in) {
    const auto word = static_cast<std::uint32_t>(in[2]);
    const double w = static_cast<std::int32_t>(word) < 0 ? r.To24(word) : word;
    const double range = r.To24(FloatOf(in[1]) - FloatOf(in[0]));
    r.Store(r.To24(FloatOf(in[0]) + r.To24(Product(range, w)) * 0x1p-32)); // 24 by 31 bits
  }},
    {"ln_quotient",
     [](Rounding& r, const Inputs& in) {
    r.Store(r.To24(std::log(FloatOf(in[0])) / std::log(std::bit_cast<double>(in[1]))));
  }},
    {"scaled_ln_quotient",
     [](Rounding& r, const Inputs& in) {
    r.Store(r.To24(std::log(r.To24(FloatOf(in[0]) / FloatOf(in[1]))) * FloatOf(in[2])));
  }},
    {"bilinear_height",
     [](Rounding& r, const Inputs& in) {
    Bilinear(r, in, 0, std::nullopt);
  }},
    {"subtract_bilinear_height",
     [](Rounding& r, const Inputs& in) {
    Bilinear(r, in, 1, FloatOf(in[0]));
  }},
    {"slerp_spherical_blend",
     [](Rounding& r, const Inputs& in) {
    const double angle = FloatOf(in[8]);
    const double inverse = r.To24(1 / Sin(angle));
    const double w1 = r.To24(Sin(r.To24(angle * FloatOf(in[9]))) * inverse);
    const double w2 = r.To24(inverse * Sin(r.To24(angle * FloatOf(in[10]))));
    for (std::size_t lane = 0; lane < 4; ++lane) {
      r.Store(r.To24(r.To24(FloatOf(in[lane]) * w1) + r.To24(FloatOf(in[4 + lane]) * w2)));
    }
  }},
    {"scale_vector_max_length",
     [](Rounding& r, const Inputs& in) {
    StoreScaled(r, in, r.To24(FloatOf(in[3]) / r.To24(std::sqrt(FloatOf(in[4])))));
  }},
    {"scale_vector_to_length",
     [](Rounding& r, const Inputs& in) {
    StoreScaled(r, in, r.To24(FloatOf(in[4]) / r.To24(std::sqrt(FloatOf(in[3])))));
  }},
    {"scale_vector",
     [](Rounding& r, const Inputs& in) {
    StoreScaled(r, in, FloatOf(in[3]));
  }},
    {"scale_vector_to_length_of",
     [](Rounding& r, const Inputs& in) {
    const auto square = [&](const std::size_t i) {
      return r.To24(FloatOf(in[i]) * FloatOf(in[i]));
    };
    const double sum = r.To24(r.To24(square(3) + square(4)) + square(5));
    StoreScaled(r, in, r.To24(std::sqrt(r.To24(sum / FloatOf(in[6])))));
  }},
    {"box_radius_on_axis",
     [](Rounding& r, const Inputs& in) {
    const auto term = [&](const std::size_t row) {
      const auto product = [&](const std::size_t i) {
        return r.To24(FloatOf(in[row + i]) * FloatOf(in[15 + i]));
      };
      return r.To24(r.To24(product(1) + product(2)) + product(0));
    };
    const double third = r.To24(std::fabs(term(9)) * FloatOf(in[14]));
    const double second = r.To24(std::fabs(term(6)) * FloatOf(in[13]));
    const double first = r.To24(std::fabs(term(3)) * FloatOf(in[12]));
    r.Store(r.To24(r.To24(third + second) + first));
  }},
    {"vector_length_zyx", [](Rounding& r, const Inputs& in) {
    const auto square = [&](const std::size_t i) {
      return r.To24(FloatOf(in[i]) * FloatOf(in[i]));
    };
    r.Store(r.To24(std::sqrt(r.To24(r.To24(square(2) + square(1)) + square(0)))));
  }},
  };

  // ---- the choice ------------------------------------------------------------------------------

  /**
   * Cases per routine: closest to a boundary, on it, and with special values.
   */
  constexpr std::size_t kNear = 160;
  constexpr std::size_t kTies = 64;
  constexpr std::size_t kSpecial = 32;
  /**
   * Blocks of a sample to choose from: more candidates than the digests cover.
   */
  constexpr std::uint32_t kSampleBlocks = 256;

  struct Candidate
  {
    std::uint64_t distance = 0;
    std::uint64_t order = 0; ///< Mixed from the inputs: which of equally close ones to take.
    Inputs in{};

    auto operator<=>(const Candidate&) const = default;
  };

  [[nodiscard]] Candidate MakeCandidate(
    const Routine& routine,
    const Inputs& in,
    const std::uint64_t distance
  )
  {
    Candidate candidate{.distance = distance, .in = in};
    for (std::size_t lane = 0; lane < routine.inputs.size(); ++lane) {
      candidate.order = (candidate.order ^ in[lane]) * 0x9E3779B97F4A7C15ull;
    }
    return candidate;
  }

  /**
   * The `Capacity` smallest of the different candidates it was offered: the corpus repeats some inputs often.
   */
  template <std::size_t Capacity>
  class Closest
  {
  public:
    void Offer(
      const Candidate& candidate
    )
    {
      if (mAll.size() == Capacity && candidate >= *mAll.rbegin()) {
        return;
      }
      mAll.insert(candidate);
      if (mAll.size() > Capacity) {
        mAll.erase(std::prev(mAll.end()));
      }
    }

    void Take(
      const Closest& other
    )
    {
      for (const Candidate& candidate : other.mAll) {
        Offer(candidate);
      }
    }

    [[nodiscard]] const std::set<Candidate>& All() const noexcept
    {
      return mAll;
    }

  private:
    std::set<Candidate> mAll;
  };

  constexpr std::uint32_t kSpecialFloats[] = {
    0x00000000, 0x80000000, 0x3F800000, 0xBF800000, 0x3F7FFFFF, 0x3F800001, // 0, 1 and its neighbours
    0x3F000000, 0xBF000000, 0x3FC00000, 0x40200000, 0xC0200000,             // ties of the integer rounding
    0x00000001, 0x80000001, 0x007FFFFF, 0x00800000, 0x7F7FFFFF, 0xFF7FFFFF, // the ends of a float's range
    0x7F800000, 0xFF800000, 0x7FC00000, 0xFFC00000, 0x7F800001, 0xFFBFFFFF, // infinities, quiet and signalling NaNs
    0x4EFFFFFF, 0x4F000000, 0xCF000000, 0xCF000001,                         // the ends of an int32
    0x5EFFFFFF, 0x5F000000, 0xDF000000,                                     // the end of fsin's range, 2^63
    0x3FC90FDB, 0x40490FDB,                                                 // pi/2 and pi
  };
  static_assert(std::size(kSpecialFloats) == kSpecial);

  void ChooseInputs(
    const Ranked& ranked,
    std::vector<HardCase>& chosen
  )
  {
    const Routine& routine = RoutineNamed(ranked.routine);
    CaseSet set = *FindCaseSet(routine.name);
    if (set.source == Source::Corpus) {
      set.blocks = kSampleBlocks;
    }

    struct Block
    {
      Closest<kNear> near;
      Closest<kTies> ties;
    };
    std::vector<Block> blocks(set.blocks);
    ForEachInParallel(set.blocks, [&](const std::uint32_t b) {
      Inputs in{};
      for (std::uint64_t i = b * set.casesPerBlock; i < (b + 1) * set.casesPerBlock; ++i) {
        set.Form(i, in);
        Rounding rounding;
        ranked.measure(rounding, in);
        if (!rounding.Shows()) {
          continue;
        }
        const Candidate candidate = MakeCandidate(routine, in, rounding.Least());
        if (candidate.distance == 0) {
          blocks[b].ties.Offer(candidate);
        } else {
          blocks[b].near.Offer(candidate);
        }
      }
    });
    Block all;
    for (const Block& block : blocks) {
      all.near.Take(block.near);
      all.ties.Take(block.ties);
    }
    const std::set<Candidate>& near = all.near.All();
    const std::set<Candidate>& ties = all.ties.All();
    for (const std::set<Candidate>* const list : {&near, &ties}) {
      for (const Candidate& candidate : *list) {
        chosen.push_back({.routine = &routine, .in = candidate.in});
      }
    }
    for (std::size_t i = 0; i < kSpecial; ++i) {
      HardCase special{.routine = &routine};
      for (std::size_t lane = 0; lane < routine.inputs.size(); ++lane) {
        // Each lane walks the list with its own odd step, so special values meet each other.
        const float value = std::bit_cast<float>(kSpecialFloats[(i * (2 * lane + 1) + lane) % kSpecial]);
        special.in[lane] = routine.inputs[lane] == 'd' ? std::bit_cast<std::uint64_t>(static_cast<double>(value))
                                                       : std::bit_cast<std::uint32_t>(value);
      }
      chosen.push_back(special);
    }
    std::println(
      "{:26} {:>3} near (up to {} of {}), {:>2} ties",
      routine.name,
      near.size(),
      near.empty() ? 0 : near.rbegin()->distance,
      kHalfUnit,
      ties.size()
    );
    std::fflush(stdout);
  }

  /**
   * @brief Adds cases of the two routines that add a float to an arctangent, in which the two cancel.
   *
   * The float is the one closest to the arctangent, so the sum is the end of fpatan's register. With less than 2^24
   * units of its last bit left, the routine stores that end exactly. Its other cases show the last bit only where it
   * decides a rounding, and the double they are ranked with does not have it.
   */
  void ChooseSumsThatCancel(
    std::vector<HardCase>& chosen
  )
  {
    constexpr std::uint64_t kFloatUnit = 1ull << 40; // the last bit of a float, in units of the register's
    using Half = Closest<kNear / 2>;
    CaseSet set = *FindCaseSet("atan2f");
    set.blocks = kSampleBlocks;
    // The first half has the small ratios: their arctangent is nearly the ratio, which often has few bits, so such
    // pairs would take every place.
    std::vector<std::array<Half, 2>> blocks(set.blocks);
    ForEachInParallel(set.blocks, [&](const std::uint32_t b) {
      ForEachCase(set, b, [&](const Inputs& in) {
        const double y = FloatOf(in[0]);
        const double x = FloatOf(in[1]);
        if (y == 0 || !std::isfinite(y) || !std::isfinite(x)) {
          return;
        }
        const Extended arctangent = fa::x87::testing::Fpatan(fa::x87::testing::Fld(y), fa::x87::testing::Fld(x));
        const std::uint64_t end = arctangent.significand % kFloatUnit;
        const int lastBit = (arctangent.signExponent & 0x7FFF) - 16383 - 63;
        // A float holds nothing below 2^-149.
        if (end != 0 && std::min(end, kFloatUnit - end) < 1u << 24 && lastBit >= -149) {
          blocks[b][std::fabs(y) < std::fabs(x) * 0x1p-12 ? 0 : 1].Offer(MakeCandidate(*set.routine, in, 0));
        }
      });
    });
    std::vector<Inputs> pairs;
    for (const std::size_t half : {0, 1}) {
      Half all;
      for (const std::array<Half, 2>& block : blocks) {
        all.Take(block[half]);
      }
      for (const Candidate& candidate : all.All()) {
        pairs.push_back(candidate.in);
      }
    }
    for (const Inputs& in : pairs) {
      chosen.push_back({.routine = &RoutineNamed("atan2_difference"), .in = {in[0], in[1], in[0], in[1]}});
    }
    for (const Inputs& in : pairs) {
      const float closest = fa::x87::Atan2f(static_cast<float>(FloatOf(in[0])), static_cast<float>(FloatOf(in[1])));
      const std::uint32_t taken = std::bit_cast<std::uint32_t>(-closest);
      chosen.push_back({.routine = &RoutineNamed("atan2_plus"), .in = {in[0], in[1], taken}});
    }
    std::println("{:26} {:>3} pairs", "sums that cancel", pairs.size());
  }

  /**
   * @brief Keeps the first of the cases that give one routine the same inputs, with Intel's outputs if any has them.
   *
   * @return False when two of them have different outputs: one was not recorded correctly.
   */
  [[nodiscard]] bool Merge(
    std::vector<HardCase>& cases
  )
  {
    std::map<std::pair<const Routine*, Inputs>, std::size_t> places;
    std::vector<HardCase> merged;
    merged.reserve(cases.size());
    for (const HardCase& hard : cases) {
      const auto [place, added] = places.try_emplace({hard.routine, hard.in}, merged.size());
      if (added) {
        merged.push_back(hard);
        continue;
      }
      HardCase& first = merged[place->second];
      if (!first.recorded) {
        first = hard;
      } else if (hard.recorded && hard.out != first.out) {
        std::println(stderr, "two outputs for one input:\n{}", FormatHardCases(std::array{first, hard}));
        return false;
      }
    }
    cases = std::move(merged);
    return true;
  }
} // namespace

int main(
  const int argc,
  char** const argv
)
{
  if (argc < 2) {
    std::println(stderr, "usage: scfa_x87_hard_cases <output> [<hard cases to add>...]");
    return 2;
  }
  std::vector<HardCase> added;
  for (int i = 2; i < argc; ++i) {
    const std::optional<std::string> text = ReadFile(argv[i]);
    std::string error = "cannot read it";
    const auto cases = text ? ParseHardCases(*text, error) : std::nullopt;
    if (!cases) {
      std::println(stderr, "{}: {}", argv[i], error);
      return 2;
    }
    added.insert(added.end(), cases->begin(), cases->end());
  }
  // Whatever can stop the run comes before the ranking, which takes long.
  if (!Merge(added)) {
    return 2;
  }
  return WriteComputed(Disk(), {argv[1]}, [&]() -> std::optional<std::vector<std::string>> {
    std::vector<HardCase> chosen;
    for (const Ranked& ranked : kRanked) {
      ChooseInputs(ranked, chosen);
    }
    ChooseSumsThatCancel(chosen);
    chosen.insert(chosen.end(), added.begin(), added.end());
    if (!Merge(chosen)) {
      return std::nullopt;
    }
    std::println("{} cases", chosen.size());
    return std::vector{FormatHardCases(chosen)};
  });
}

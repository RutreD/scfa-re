// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Engine addition (#262): the inputs, digests and reference files of the x87 checks (X87Cases.h).

#include "X87Cases.h"

#include "platform/NanSign.h"

#include <algorithm>
#include <atomic>
#include <bit>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <format>
#include <iterator>
#include <numeric>
#include <system_error>
#include <thread>
#include <type_traits>
#include <utility>

namespace x87_reference
{
  constinit const Implementation kSoftware = {
    .sinf = fa::x87::Sinf,
    .cosf = fa::x87::Cosf,
    .tanf = fa::x87::Tanf,
    .roundToInt = fa::x87::RoundToInt,
    .exp = fa::x87::IntrinsicExp,
    .ln = fa::x87::IntrinsicLn,
    .log10 = fa::x87::IntrinsicLog10,
    .asin = fa::x87::Asin,
    .acos = fa::x87::Acos,
    .atan2f = fa::x87::Atan2f,
    .pow = fa::x87::Pow,
    .atan2Difference = fa::x87::Atan2Difference,
    .atan2Plus = fa::x87::Atan2Plus,
    .sinTimesCos = fa::x87::SinTimesCos,
    .sinOfProductTimes = fa::x87::SinOfProductTimes,
    .cosTimesCos = fa::x87::CosTimesCos,
    .twisterWordInRange = fa::x87::TwisterWordInRange,
    .slerpSphericalBlend = fa::x87::SlerpSphericalBlend,
    .lnQuotient = fa::x87::IntrinsicLnQuotient,
    .scaledLnQuotient = fa::x87::ScaledLnQuotient,
    .bilinearHeight = fa::x87::BilinearHeight,
    .subtractBilinearHeight = fa::x87::SubtractBilinearHeight,
    .scaleVectorMaxLength = fa::x87::ScaleVectorMaxLength,
    .scaleVectorToLength = fa::x87::ScaleVectorToLength,
    .scaleVector = fa::x87::ScaleVector,
    .scaleVectorToLengthOf = fa::x87::ScaleVectorToLengthOf,
    .boxRadiusOnAxis = fa::x87::BoxRadiusOnAxis,
    .vectorLengthZyx = fa::x87::VectorLengthZYX,
    .fsin = fa::x87::testing::Fsin,
    .fcos = fa::x87::testing::Fcos,
    .fptan = fa::x87::testing::Fptan,
    .f2xm1 = fa::x87::testing::F2xm1,
    .fyl2x = fa::x87::testing::Fyl2x,
    .fpatan = fa::x87::testing::Fpatan,
  };

  namespace
  {
    // ---- the routines -------------------------------------------------------------------------

    template <class T>
    [[nodiscard]] T Decode(
      const std::uint64_t bits
    ) noexcept
    {
      if constexpr (sizeof(T) == 8) {
        return std::bit_cast<T>(bits);
      } else {
        return std::bit_cast<T>(static_cast<std::uint32_t>(bits));
      }
    }

    template <class T>
    [[nodiscard]] std::uint64_t Encode(
      const T value
    ) noexcept
    {
      if constexpr (sizeof(T) == 8) {
        return std::bit_cast<std::uint64_t>(value);
      } else {
        return std::bit_cast<std::uint32_t>(value);
      }
    }

    /**
     * The recorded bits are a PC's. A routine takes and gives numbers as the engine holds them, with the other sign for
     * a NaN on ARM64 (platform/NanSign.h).
     */
    template <class T>
    [[nodiscard]] T Argument(
      const std::uint64_t bits
    ) noexcept
    {
      if constexpr (std::is_floating_point_v<T>) {
        return platform::NanFromPc(Decode<T>(bits));
      } else {
        return Decode<T>(bits);
      }
    }

    template <class T>
    [[nodiscard]] std::uint64_t Result(
      const T value
    ) noexcept
    {
      if constexpr (std::is_floating_point_v<T>) {
        return Encode(platform::NanToPc(value));
      } else {
        return Encode(value);
      }
    }

    template <class T>
    inline constexpr char kKind = std::is_same_v<T, float> ? 'f'
      : std::is_same_v<T, double>                          ? 'd'
                                                           : 'u';

    /**
     * A routine that takes scalars and returns one: its kinds and its call come from its type.
     */
    template <auto Member, class Function>
    struct Scalar;
    template <auto Member, class R, class... A>
    struct Scalar<Member, R (*Implementation::*)(A...) noexcept>
    {
      static constexpr char kInputs[] = {kKind<A>..., '\0'};
      static constexpr char kOutputs[] = {kKind<R>, '\0'};

      static void Evaluate(
        const Implementation& x87,
        const Inputs& in,
        Outputs& out
      )
      {
        [&]<std::size_t... I>(std::index_sequence<I...>) {
          out[0] = Result((x87.*Member)(Argument<A>(in[I])...));
        }(std::index_sequence_for<A...>{});
      }
    };

    template <auto Member>
    [[nodiscard]] constexpr Routine MakeScalar(
      const std::string_view name
    ) noexcept
    {
      using Call = Scalar<Member, decltype(Member)>;
      return {name, Call::kInputs, Call::kOutputs, Call::Evaluate};
    }

    /**
     * `Count` floats from `in[First]` on.
     */
    template <std::size_t First, std::size_t Count>
    [[nodiscard]] std::array<float, Count> Floats(
      const Inputs& in
    ) noexcept
    {
      std::array<float, Count> lanes;
      for (std::size_t i = 0; i < Count; ++i) {
        lanes[i] = Argument<float>(in[First + i]);
      }
      return lanes;
    }

    template <std::size_t Count>
    void Put(
      const std::array<float, Count>& lanes,
      Outputs& out
    ) noexcept
    {
      for (std::size_t i = 0; i < Count; ++i) {
        out[i] = Result(lanes[i]);
      }
    }

    /**
     * q1[4], rhs[4], angle, oneMinusT, t
     */
    void EvaluateSlerp(
      const Implementation& x87,
      const Inputs& in,
      Outputs& out
    )
    {
      const auto q1 = Floats<0, 4>(in);
      const auto rhs = Floats<4, 4>(in);
      const auto scalars = Floats<8, 3>(in);
      std::array<float, 4> lanes;
      x87.slerpSphericalBlend(lanes.data(), q1.data(), rhs.data(), scalars[0], scalars[1], scalars[2]);
      Put(lanes, out);
    }

    /**
     * vector[3], maxLength, lengthSq
     */
    void EvaluateScaleMaxLength(
      const Implementation& x87,
      const Inputs& in,
      Outputs& out
    )
    {
      auto lanes = Floats<0, 3>(in);
      const auto scalars = Floats<3, 2>(in);
      x87.scaleVectorMaxLength(&lanes[0], &lanes[1], &lanes[2], scalars[0], scalars[1]);
      Put(lanes, out);
    }

    /**
     * vector[3], lengthSq, length
     */
    void EvaluateScaleToLength(
      const Implementation& x87,
      const Inputs& in,
      Outputs& out
    )
    {
      const auto source = Floats<0, 3>(in);
      const auto scalars = Floats<3, 2>(in);
      std::array<float, 3> lanes;
      x87.scaleVectorToLength(lanes.data(), source.data(), scalars[0], scalars[1]);
      Put(lanes, out);
    }

    /**
     * vector[3], scale
     */
    void EvaluateScale(
      const Implementation& x87,
      const Inputs& in,
      Outputs& out
    )
    {
      const auto source = Floats<0, 3>(in);
      std::array<float, 3> lanes;
      x87.scaleVector(lanes.data(), source.data(), Argument<float>(in[3]));
      Put(lanes, out);
    }

    /**
     * vector[3], target[3], the vector's squared length
     */
    void EvaluateScaleToLengthOf(
      const Implementation& x87,
      const Inputs& in,
      Outputs& out
    )
    {
      const auto source = Floats<0, 3>(in);
      const auto target = Floats<3, 3>(in);
      std::array<float, 3> lanes;
      x87.scaleVectorToLengthOf(lanes.data(), source.data(), target.data(), Argument<float>(in[6]));
      Put(lanes, out);
    }

    /**
     * box[15], axis[3]
     */
    void EvaluateBoxRadius(
      const Implementation& x87,
      const Inputs& in,
      Outputs& out
    )
    {
      const auto box = Floats<0, 15>(in);
      const auto axis = Floats<15, 3>(in);
      out[0] = Result(x87.boxRadiusOnAxis(box.data(), axis.data()));
    }

    void EvaluateVectorLength(
      const Implementation& x87,
      const Inputs& in,
      Outputs& out
    )
    {
      const auto lanes = Floats<0, 3>(in);
      out[0] = Result(x87.vectorLengthZyx(lanes.data()));
    }

    // ---- the bare instructions ----------------------------------------------------------------

    using fa::x87::testing::Fld;

    [[nodiscard]] Extended Register(
      const Inputs& in,
      const std::size_t first
    ) noexcept
    {
      return {in[first], static_cast<std::uint16_t>(in[first + 1])};
    }

    void Put(
      const Extended value,
      Outputs& out
    ) noexcept
    {
      out[0] = value.significand;
      out[1] = value.signExponent;
    }

    template <auto Member>
    void EvaluateUnary(
      const Implementation& x87,
      const Inputs& in,
      Outputs& out
    )
    {
      Put((x87.*Member)(Register(in, 0)), out);
    }

    template <auto Member>
    void EvaluateBinary(
      const Implementation& x87,
      const Inputs& in,
      Outputs& out
    )
    {
      Put((x87.*Member)(Register(in, 0), Register(in, 2)), out);
    }

    /**
     * The constants fldln2 and fldlg2 load, rounded to nearest.
     */
    constexpr Extended kLn2{0xB17217F7D1CF79ACull, 0x3FFE};
    constexpr Extended kLg2{0x9A209A84FBCFF799ull, 0x3FFD};

    template <const Extended& Y>
    void EvaluateLogarithm(
      const Implementation& x87,
      const Inputs& in,
      Outputs& out
    )
    {
      Put(x87.fyl2x(Y, Register(in, 0)), out);
    }

    /**
     * fpatan on the operands asin and acos form from x; both implementations take the same ones.
     */
    template <bool Cosine>
    void EvaluateArcOperands(
      const Implementation& x87,
      const Inputs& in,
      Outputs& out
    )
    {
      const auto x = Decode<double>(in[0]);
      const Extended root = fa::x87::testing::AcosAsinRadicand(x);
      Put(Cosine ? x87.fpatan(root, Fld(x)) : x87.fpatan(Fld(x), root), out);
    }

    /**
     * The register atan2f rounds, then the float it stores.
     */
    void EvaluateArctangent(
      const Implementation& x87,
      const Inputs& in,
      Outputs& out
    )
    {
      const auto y = Decode<float>(in[0]);
      const auto x = Decode<float>(in[1]);
      Put(x87.fpatan(Fld(y), Fld(x)), out);
      out[2] = Result(x87.atan2f(Argument<float>(in[0]), Argument<float>(in[1])));
    }

    constexpr Routine kRoutines[] = {
      MakeScalar<&Implementation::sinf>("sinf"),
      MakeScalar<&Implementation::cosf>("cosf"),
      MakeScalar<&Implementation::tanf>("tanf"),
      MakeScalar<&Implementation::roundToInt>("round_to_int"),
      MakeScalar<&Implementation::exp>("exp"),
      MakeScalar<&Implementation::ln>("ln"),
      MakeScalar<&Implementation::log10>("log10"),
      MakeScalar<&Implementation::asin>("asin"),
      MakeScalar<&Implementation::acos>("acos"),
      MakeScalar<&Implementation::atan2f>("atan2f"),
      MakeScalar<&Implementation::pow>("pow"),
      MakeScalar<&Implementation::atan2Difference>("atan2_difference"),
      MakeScalar<&Implementation::atan2Plus>("atan2_plus"),
      MakeScalar<&Implementation::sinTimesCos>("sin_times_cos"),
      MakeScalar<&Implementation::sinOfProductTimes>("sin_of_product_times"),
      MakeScalar<&Implementation::cosTimesCos>("cos_times_cos"),
      MakeScalar<&Implementation::twisterWordInRange>("twister_word_in_range"),
      MakeScalar<&Implementation::lnQuotient>("ln_quotient"),
      MakeScalar<&Implementation::scaledLnQuotient>("scaled_ln_quotient"),
      MakeScalar<&Implementation::bilinearHeight>("bilinear_height"),
      MakeScalar<&Implementation::subtractBilinearHeight>("subtract_bilinear_height"),
      {"slerp_spherical_blend", "fffffffffff", "ffff", EvaluateSlerp},
      {"scale_vector_max_length", "fffff", "fff", EvaluateScaleMaxLength},
      {"scale_vector_to_length", "fffff", "fff", EvaluateScaleToLength},
      {"scale_vector", "ffff", "fff", EvaluateScale},
      {"scale_vector_to_length_of", "fffffff", "fff", EvaluateScaleToLengthOf},
      {"box_radius_on_axis", "ffffffffffffffffff", "f", EvaluateBoxRadius},
      {"vector_length_zyx", "fff", "f", EvaluateVectorLength},
      {"fsin", "qh", "qh", EvaluateUnary<&Implementation::fsin>},
      {"fcos", "qh", "qh", EvaluateUnary<&Implementation::fcos>},
      {"fptan", "qh", "qh", EvaluateUnary<&Implementation::fptan>},
      {"f2xm1", "qh", "qh", EvaluateUnary<&Implementation::f2xm1>},
      {"fyl2x_ln2", "qh", "qh", EvaluateLogarithm<kLn2>},
      {"fyl2x_lg2", "qh", "qh", EvaluateLogarithm<kLg2>},
      {"fpatan_asin", "d", "qh", EvaluateArcOperands<false>},
      {"fpatan_acos", "d", "qh", EvaluateArcOperands<true>},
      {"fyl2x", "qhqh", "qh", EvaluateBinary<&Implementation::fyl2x>},
      {"fpatan", "qhqh", "qh", EvaluateBinary<&Implementation::fpatan>},
      {"atan2f_edges", "ff", "qhf", EvaluateArctangent},
    };
    static_assert(std::ranges::all_of(kRoutines, [](const Routine& routine) {
      return routine.inputs.size() <= kMaxInputs && routine.outputs.size() <= kMaxOutputs;
    }));

    [[nodiscard]] const Routine* FindRoutine(
      const std::string_view name
    ) noexcept
    {
      const auto found = std::ranges::find(kRoutines, name, &Routine::name);
      return found == std::end(kRoutines) ? nullptr : &*found;
    }

    // ---- the inputs ---------------------------------------------------------------------------

    /**
     * splitmix64's finalizer (https://doi.org/10.1145/2714064.2660195).
     */
    [[nodiscard]] std::uint64_t Mix(
      std::uint64_t z
    ) noexcept
    {
      z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
      z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
      return z ^ (z >> 31);
    }

    /**
     * Integer operations and exact float ones only, so every compiler and CPU forms the same input.
     */
    [[nodiscard]] float CorpusFloat(
      const std::uint64_t r
    ) noexcept
    {
      const auto high = static_cast<std::uint32_t>(r >> 32);
      const float unit = static_cast<float>(r >> 40) * 0x1p-24f; // [0, 1)
      const float signedUnit = (r & 8) != 0 ? -unit : unit;
      switch (r & 7) {
      case 0:
        return std::bit_cast<float>(high);
      case 1:
        return signedUnit;
      case 2:
        return signedUnit * 8.0f;
      case 3:
        return signedUnit * 1024.0f;
      case 4:
        return signedUnit * 65536.0f;
      case 5:
        return unit * 0x1p-20f;
      case 6: {
        // Up to 8 units from a power of two between 2^-30 and 2^29.
        const auto power = static_cast<std::uint32_t>(127 - 30 + (r >> 8) % 60) << 23;
        return std::bit_cast<float>(power + static_cast<std::uint32_t>((r >> 40) & 15) - 8u);
      }
      default:
        return std::bit_cast<float>(high & 0x807FFFFFu); // denormal
      }
    }

    [[nodiscard]] std::uint64_t CorpusValue(
      const char kind,
      const std::uint64_t r
    ) noexcept
    {
      switch (kind) {
      case 'f':
        return Encode(CorpusFloat(r));
      case 'd': {
        const std::uint64_t pick = Mix(r);
        const auto widened = static_cast<double>(CorpusFloat(r));
        switch (pick & 3) {
        case 0:
          return Encode(static_cast<double>(static_cast<int>((pick >> 8) & 15) - 8)); // small integer exponents
        case 1:
          return Encode(widened) | (pick >> 35); // the 29 bits a float does not have
        default:
          return Encode(widened);
        }
      }
      case 'q': {
        // As wide as a float's, a double's or a register's significand.
        const std::uint64_t pick = Mix(r) & 3;
        const std::uint64_t mask = pick == 0 ? ~0ull << 40 : pick == 1 ? ~0ull << 11 : ~0ull;
        return (r & mask) | 0x8000000000000000ull;
      }
      case 'h':
        return ((r >> 63) << 15) | (16383 - 40 + (r >> 8) % 64);
      default:
        return r >> 32;
      }
    }
  } // namespace

  std::span<const Routine> Routines() noexcept
  {
    return kRoutines;
  }

  bool IsInstruction(
    const Routine& routine
  ) noexcept
  {
    return routine.inputs.starts_with("qh") && routine.outputs == "qh";
  }

  namespace
  {
    /**
     * How far from a halfway value a result still counts, in units of the 64th bit.
     */
    constexpr std::int64_t kEdgeWindow = 32;
    /**
     * Where |y/x| leaves [2^-9, 2^9], one unit of a result near pi/2 or pi covers several ratios of floats.
     */
    constexpr int kDenseExponent = 9;

    /**
     * One halfway value, its tangent, and the pairs of floats around it.
     */
    class ArctangentEdge
    {
    public:
      ArctangentEdge(
        const std::uint64_t significand,
        const int exponent
      ) noexcept
        : mSignificand(significand)
        , mExponent(exponent)
        , mTangent(fa::x87::testing::Fptan({significand, static_cast<std::uint16_t>(exponent + 16383)}))
        , mTangentExponent((mTangent.signExponent & 0x7FFF) - 16383)
      {}

      void Visit(
        const std::function<void(const Inputs&)>& visit
      ) const
      {
        const bool nearHalfPi = mTangentExponent >= kDenseExponent;
        const bool nearPi = mExponent == 1 && mTangentExponent <= -kDenseExponent;
        if (nearHalfPi || nearPi) {
          VisitEverySignificand(visit);
        } else {
          VisitConvergents(visit);
        }
      }

    private:
      /**
       * A ratio p/q this close to the tangent, with p and q below 2^24, differs from it by less than 1/(2 q^2), so
       * it is a convergent of its continued fraction
       * (https://en.wikipedia.org/wiki/Legendre%27s_theorem_on_continued_fractions), and the last one in range. The
       * tangent's significand is taken in [1, 2) and in [1/2, 1): the exponents of y and x are free, and each range
       * admits other p and q.
       */
      void VisitConvergents(
        const std::function<void(const Inputs&)>& visit
      ) const
      {
        std::uint64_t first[2] = {0, 0};
        for (int half = 0; half < 2; ++half) {
          unsigned __int128 a = mTangent.significand;
          unsigned __int128 b = static_cast<unsigned __int128>(1) << (63 + half);
          std::uint64_t p0 = 0;
          std::uint64_t q0 = 1;
          std::uint64_t p1 = 1;
          std::uint64_t q1 = 0;
          while (b != 0) {
            const auto quotient = static_cast<std::uint64_t>(a / b);
            const unsigned __int128 p = static_cast<unsigned __int128>(quotient) * p1 + p0;
            const unsigned __int128 q = static_cast<unsigned __int128>(quotient) * q1 + q0;
            if (p >= (1u << 24) || q >= (1u << 24)) {
              break;
            }
            const unsigned __int128 rest = a % b;
            a = b;
            b = rest;
            p0 = p1;
            q0 = q1;
            p1 = static_cast<std::uint64_t>(p);
            q1 = static_cast<std::uint64_t>(q);
          }
          if (p1 == 0 || q1 == 0) {
            continue;
          }
          // The second range can find the first one's ratio again, with one factor of 2 moved.
          const std::uint64_t oddP = p1 >> std::countr_zero(p1);
          const std::uint64_t oddQ = q1 >> std::countr_zero(q1);
          if (half == 1 && oddP == first[0] && oddQ == first[1]) {
            continue;
          }
          first[0] = oddP;
          first[1] = oddQ;
          Offer(p1, q1, mTangentExponent + half, visit);
        }
      }

      /**
       * Tries all 2^23 significands of x: for each, only the y nearest to x times the tangent can be close enough.
       */
      void VisitEverySignificand(
        const std::function<void(const Inputs&)>& visit
      ) const
      {
        constexpr std::uint32_t kStride = 1024;
        // x times the tangent, modulo 1, in units of 2^-64: a hit is within `reach` of a whole number.
        const std::uint64_t step = mTangent.significand << 1;
        const double ratio = std::ldexp(static_cast<double>(mTangent.significand), mTangentExponent - 63);
        const double reach = (kEdgeWindow + 4) * std::ldexp(ratio + 1 / ratio, mExponent - 63 + 25 + 64);
        const std::uint64_t half = static_cast<std::uint64_t>(reach) + 1;
        for (std::uint32_t q = 1u << 23; q < (1u << 24); q += kStride) {
          const std::uint64_t start = step * q + half;
          bool any = false;
          for (std::uint32_t i = 0; i < kStride; ++i) {
            any |= start + i * step <= 2 * half;
          }
          for (std::uint32_t i = 0; any && i < kStride; ++i) {
            if (start + i * step > 2 * half) {
              continue;
            }
            const std::uint64_t x = q + i;
            const unsigned __int128 product = static_cast<unsigned __int128>(mTangent.significand) * x;
            const auto y = static_cast<std::uint64_t>((product + (static_cast<unsigned __int128>(1) << 62)) >> 63);
            if (y >= (1u << 24) && (y & 1) != 0) {
              continue; // 25 bits: not a float
            }
            // A multiple of a smaller pair is that pair again, unless the factor is a power of two.
            if (std::has_single_bit(std::gcd(y, x))) {
              Offer(y, x, mTangentExponent, visit);
            }
          }
        }
      }

      /**
       * Visits (p 2^exponent, q) when its result is this halfway value within the window.
       */
      void Offer(
        const std::uint64_t p,
        const std::uint64_t q,
        const int exponent,
        const std::function<void(const Inputs&)>& visit
      ) const
      {
        const float y = std::ldexp(static_cast<float>(p), exponent);
        const float x = std::copysign(static_cast<float>(q), (mTangent.signExponent & 0x8000) != 0 ? -1.0f : 1.0f);
        const Extended result = fa::x87::testing::Fpatan(Fld(y), Fld(x));
        const auto distance = static_cast<std::int64_t>(result.significand - mSignificand);
        if (result.signExponent != mExponent + 16383 || distance < -kEdgeWindow || distance > kEdgeWindow) {
          return;
        }
        Inputs in{};
        in[0] = Encode(y);
        in[1] = Encode(x);
        visit(in);
      }

      std::uint64_t mSignificand;
      int mExponent;
      Extended mTangent;
      int mTangentExponent;
    };

    /**
     * The halfway value of an index: 25 significant bits, the last one set.
     */
    struct Halfway
    {
      std::uint64_t significand;
      int exponent;
    };
    [[nodiscard]] Halfway HalfwayAt(
      const CaseSet& set,
      const std::uint64_t index
    ) noexcept
    {
      return {0x8000008000000000ull | ((index & 0x7FFFFF) << 40), set.lowestExponent + static_cast<int>(index >> 23)};
    }
  } // namespace

  namespace
  {
    /**
     * @brief The pairs of floats whose ratio is m 2^-150 for the odd m of an index.
     *
     * With Y and X the odd parts of y and x, Y = m X. So X runs over the odd numbers below 2^24 / m, and only the
     * common exponent of y and x is free: the ratio does not depend on it, and a hash picks one.
     */
    void FormSubnormalTies(
      const CaseSet& set,
      const std::uint64_t index,
      const std::function<void(const Inputs&)>& visit
    )
    {
      // Small m have the most pairs: neighbors go to different blocks.
      const std::uint64_t place = index % set.casesPerBlock * set.blocks + index / set.casesPerBlock;
      const std::uint64_t m = 2 * place + 1;
      for (std::uint64_t oddX = 1; m * oddX < (1u << 24); oddX += 2) {
        constexpr int kLowest = -149;                                           // of y
        const int highest = 128 - 150 - static_cast<int>(std::bit_width(oddX)); // of y, with x still finite
        const std::uint64_t random = Mix((m << 24) + oddX);
        const int exponent = kLowest + static_cast<int>((random >> 1) % static_cast<unsigned>(highest - kLowest + 1));
        const float y = std::ldexp(static_cast<float>(m * oddX), exponent);
        Inputs in{};
        in[0] = Encode((random & 1) != 0 ? -y : y);
        in[1] = Encode(std::ldexp(static_cast<float>(oddX), exponent + 150));
        visit(in);
      }
    }

    void FormArctangentEdges(
      const CaseSet& set,
      const std::uint64_t index,
      const std::function<void(const Inputs&)>& visit
    )
    {
      constexpr std::uint64_t kPi = 0xC90FDAA22168C235ull;
      const Halfway edge = HalfwayAt(set, index);
      if (edge.exponent == 1 && edge.significand >= kPi) {
        return; // no arctangent is larger
      }
      ArctangentEdge(edge.significand, edge.exponent).Visit(visit);
    }

    /**
     * @brief A 64-bit significand y whose product with a 67-bit one is `r` last places beside a rounding boundary.
     *
     * The product has 130 or 131 bits, so rounding it to 64 drops 66 or 67. With m the odd part of the 67-bit
     * factor, y = (half + r) / m modulo that power of two leaves exactly half + r there. The first r whose y has
     * 64 bits and whose product has the assumed length is taken: about one in 32 has both. Where 1 / m is close to a
     * simple fraction of the modulus, small steps of r keep missing, so later ones are scattered below 2^40. That
     * still holds the factor to 2^-20 of its last bit.
     *
     * @param side 1 for a product above the boundary, -1 for one below.
     * @return 0 when the factor has too few bits for a product to come near a boundary.
     */
    [[nodiscard]] std::uint64_t BoundingSignificand(
      const fa::x87::testing::Internal& factor,
      const int side
    ) noexcept
    {
      using u128 = unsigned __int128;
      constexpr int kLeastBits = 16;
      constexpr int kSmallSteps = 256;
      constexpr int kTries = 4096;
      const u128 whole = (static_cast<u128>(factor.high) << 3) | factor.low;
      const int zeros = factor.low != 0 ? std::countr_zero(factor.low) : 3 + std::countr_zero(factor.high);
      const u128 odd = whole >> zeros;
      u128 inverse = odd; // right to 3 bits; each step doubles that
      for (int bits = 3; bits < 67; bits *= 2) {
        inverse *= 2 - odd * inverse;
      }
      for (int i = 1; i <= kTries; ++i) {
        const std::uint64_t r = i <= kSmallSteps ? i : (Mix(i) >> 24) + 1;
        for (const int dropped : {66, 67}) {
          const int bits = dropped - zeros;
          if (bits < kLeastBits) {
            // So few bits rarely leave half + r for a small r. A tie does as well: it rounds to even, so it moves
            // at once when the factor changes towards the other side.
            if (bits < 1) {
              continue;
            }
            const std::uint64_t mask = (1ull << bits) - 1;
            const std::uint64_t tie = (static_cast<std::uint64_t>(inverse) << (bits - 1)) & mask;
            const std::uint64_t y = 0x8000000000000000ull | (Mix(i) & ~mask) | tie;
            const bool up = ((y * odd) >> bits & 1) != 0;
            const bool longer = (static_cast<u128>(y) * factor.high) >> 127 != 0;
            if (up == (side > 0) && longer == (dropped == 67)) {
              return y;
            }
            continue;
          }
          const u128 one = 1;
          const u128 rest = (one << (bits - 1)) + (side > 0 ? static_cast<u128>(r) : -static_cast<u128>(r));
          u128 y = (rest * inverse) & ((one << bits) - 1);
          if (bits <= 63) {
            y |= one << 63; // the higher bits are free
          }
          if (y >> 63 != 1) {
            continue;
          }
          const bool longer = (y * factor.high) >> 127 != 0;
          if (longer == (dropped == 67)) {
            return static_cast<std::uint64_t>(y);
          }
        }
      }
      return 0;
    }

    /**
     * The two y that hold `factor`, with x beside them; 1 and the largest significand where there are none.
     */
    void FormBounds(
      const fa::x87::testing::Internal& factor,
      const Extended x,
      const std::function<void(const Inputs&)>& visit
    )
    {
      for (const int side : {-1, 1}) {
        std::uint64_t y = BoundingSignificand(factor, side);
        if (y == 0) {
          y = side < 0 ? 0x8000000000000000ull : 0xFFFFFFFFFFFFFFFFull;
        }
        Inputs in{};
        in[0] = y;
        in[1] = 16383;
        in[2] = x.significand;
        in[3] = x.signExponent;
        visit(in);
      }
    }

    /**
     * @pre x is a positive normal number.
     */
    void FormLogarithmBounds(
      const Extended x,
      const std::function<void(const Inputs&)>& visit
    )
    {
      if (x.significand != 0x8000000000000000ull) { // LogarithmBoundsOfPowers has the powers of two
        FormBounds(fa::x87::testing::Log2(x), x, visit);
      }
    }

    /**
     * Both pairs of y for x = 2^exponent: around the whole number, then around one unit less.
     */
    void FormPowerBounds(
      const int exponent,
      const std::function<void(const Inputs&)>& visit
    )
    {
      if (exponent == 0) {
        return;
      }
      const Extended x{0x8000000000000000ull, static_cast<std::uint16_t>(exponent + 16383)};
      const auto magnitude = static_cast<std::uint64_t>(std::abs(exponent));
      const int zeros = std::countl_zero(magnitude);
      FormBounds({magnitude << zeros, 0, 63 - zeros, exponent < 0}, x, visit);
      // One unit of the 67th bit smaller in magnitude; below a power of two the unit is half as large.
      const bool single = std::has_single_bit(magnitude);
      const std::uint64_t high = single ? ~0ull : (magnitude << zeros) - 1;
      FormBounds({high, 7, 63 - zeros - (single ? 1 : 0), exponent < 0}, x, visit);
    }

    /**
     * x = 1 + d or 1 - d: d a random number of a binade from 2^-63, and 2^-64 below 1, up to 1/8.
     */
    [[nodiscard]] Extended RandomNearOne(
      const std::uint64_t index
    ) noexcept
    {
      const std::uint64_t random = Mix(index + 0x9E3779B97F4A7C15ull);
      const bool below = (index & 1) != 0;
      const auto bits = static_cast<int>((index >> 1) % (below ? 61 : 60));
      const std::uint64_t distance = (1ull << bits) | (random & ((1ull << bits) - 1));
      return below ? Extended{0 - distance, 16382} : Extended{0x8000000000000000ull + distance, 16383};
    }

    [[nodiscard]] double RandomPositiveDouble(
      const std::uint64_t index
    ) noexcept
    {
      const std::uint64_t random = Mix(index + 0x9E3779B97F4A7C15ull);
      const std::uint64_t pick = Mix(random);
      const std::uint64_t exponent = pick % 4 == 0 ? 1022 + (pick >> 2) % 2 : 1 + (pick >> 2) % 2046;
      return std::bit_cast<double>((exponent << 52) | (random >> 12));
    }

    void FormLogarithmProducts(
      const std::uint64_t index,
      const std::function<void(const Inputs&)>& visit
    )
    {
      constexpr std::uint32_t kInfinity = 0x7F800000;
      const std::uint64_t pick = Mix(index + 0x9E3779B97F4A7C15ull);
      auto bits = static_cast<std::uint32_t>(pick % (kInfinity - 1)) + 1;
      if (index % 16 == 0) {
        bits = std::max<std::uint32_t>(bits & kInfinity, 0x00800000);
      }
      if (bits == std::bit_cast<std::uint32_t>(1.0f)) {
        return;
      }
      const Extended wide = Fld(std::bit_cast<float>(bits));
      for (std::uint64_t i = 0; i < 16; ++i) {
        const std::uint64_t random = Mix(pick + 2 * i + 1);
        Inputs in{};
        in[0] = Mix(pick + 2 * i + 2) | 0x8000000000000000ull;
        in[1] = ((random & 1) << 15) | (16383 - 1022 + (random >> 1) % 2046);
        in[2] = wide.significand;
        in[3] = wide.signExponent;
        visit(in);
      }
    }
  } // namespace

  void CaseSet::FormBlock(
    const std::uint32_t block,
    const std::function<void(const Inputs&)>& visit
  ) const
  {
    const std::uint64_t begin = block * casesPerBlock;
    for (std::uint64_t i = begin; i < begin + casesPerBlock; ++i) {
      switch (source) {
      case Source::ArctangentEdges:
        FormArctangentEdges(*this, i, visit);
        break;
      case Source::SubnormalTies:
        FormSubnormalTies(*this, i, visit);
        break;
      case Source::LogarithmBounds:
        if (i != 0) {
          FormLogarithmBounds(Fld(std::bit_cast<float>(static_cast<std::uint32_t>(i))), visit);
        }
        break;
      case Source::LogarithmBoundsOfDoubles:
        FormLogarithmBounds(Fld(RandomPositiveDouble(i)), visit);
        break;
      case Source::LogarithmBoundsOfPowers:
        if (i != 0) { // 0 is the exponent of a denormal
          FormPowerBounds(static_cast<int>(i) - 16383, visit);
        }
        break;
      case Source::LogarithmBoundsNearOne: {
        constexpr std::uint64_t kSevenEighths = 0x3F600000;
        constexpr std::uint64_t kFloats = 0x3F900000 - kSevenEighths;
        FormLogarithmBounds(
          i < kFloats ? Fld(std::bit_cast<float>(static_cast<std::uint32_t>(kSevenEighths + i))) : RandomNearOne(i),
          visit
        );
        break;
      }
      case Source::LogarithmProducts:
        FormLogarithmProducts(i, visit);
        break;
      default:
        return; // Form's
      }
    }
  }

  void CaseSet::Form(
    const std::uint64_t index,
    Inputs& in
  ) const noexcept
  {
    if (source == Source::EveryFloat) {
      const auto bits = static_cast<std::uint32_t>(index);
      in[0] = routine->inputs[0] == 'd' ? Encode(static_cast<double>(std::bit_cast<float>(bits))) : bits;
      return;
    }
    if (source == Source::EveryFloatWithConstant) {
      const auto form = [&](const std::size_t lane, const float value) {
        in[lane] =
          routine->inputs[lane] == 'd' ? Encode(static_cast<double>(value)) : std::bit_cast<std::uint32_t>(value);
      };
      form(constantLane, constant);
      form(1 - constantLane, std::bit_cast<float>(static_cast<std::uint32_t>(index)));
      return;
    }
    if (source == Source::EveryRegister24) {
      const auto block = static_cast<std::uint32_t>(index >> 23);
      const int exponent = lowestExponent + static_cast<int>(bothSigns ? block / 2 : block);
      const std::uint64_t negative = bothSigns ? block & 1 : 0;
      const std::uint64_t fraction = index & 0x7FFFFF;
      if (routine->inputs[0] == 'd') {
        in[0] = (negative << 63) | (static_cast<std::uint64_t>(exponent + 1023) << 52) | (fraction << 29);
      } else {
        in[0] = 0x8000000000000000ull | (fraction << 40);
        in[1] = (negative << 15) | static_cast<std::uint64_t>(exponent + 16383);
      }
      return;
    }
    if (source == Source::FullWidth) {
      const std::uint64_t random = Mix(index + 0x9E3779B97F4A7C15ull);
      const std::uint64_t pick = Mix(random);
      const std::uint64_t negative = pick & 1;
      const auto exponent = static_cast<std::uint64_t>(
        lowestExponent +
        static_cast<int>((pick >> 1) % static_cast<std::uint64_t>(highestExponent - lowestExponent + 1))
      );
      if (routine->inputs[0] == 'd') {
        in[0] = (negative << 63) | ((exponent + 1023) << 52) | (random >> 12);
      } else {
        in[0] = random | 0x8000000000000000ull;
        in[1] = (negative << 15) | (exponent + 16383);
      }
      return;
    }
    for (std::size_t lane = 0; lane < routine->inputs.size(); ++lane) {
      in[lane] = CorpusValue(routine->inputs[lane], Mix(index * 32 + lane + 0x9E3779B97F4A7C15ull));
    }
    if (routine->name == "fyl2x") {
      in[3] &= 0x7FFF; // the logarithm of a negative number is invalid
    }
  }

  std::span<const CaseSet> CaseSets()
  {
    static const std::vector<CaseSet> sets = [] {
      std::vector<CaseSet> all;
      // ---- whole routines, as the simulation calls them ----
      for (const Routine& routine : kRoutines) {
        if (routine.outputs == "qh") {
          break; // the bare instructions follow
        }
        if (routine.inputs.size() == 1) {
          all.push_back({routine.name, &routine, Source::EveryFloat, 256, 1ull << 24});
        } else {
          all.push_back({routine.name, &routine, Source::Corpus, 64, 1ull << 20});
        }
      }
      // With one argument fixed, a routine of two has few enough inputs for all of them.
      const auto addConstant =
        [&](const char* name, const char* routine, const std::size_t lane, const float constant) {
        CaseSet set{name, FindRoutine(routine), Source::EveryFloatWithConstant, 256, 1ull << 24};
        set.constantLane = lane;
        set.constant = constant;
        all.push_back(set);
      };
      addConstant("ln_quotient_by_10", "ln_quotient", 1, 10.0f); // the simulation's only base
      addConstant("pow_of_10", "pow", 0, 10.0f);                 // Lua scripts give pow any arguments
      addConstant("pow_squared", "pow", 1, 2.0f);
      addConstant("pow_square_root", "pow", 1, 0.5f);
      addConstant("atan2f_over_1", "atan2f", 1, 1.0f); // the arctangent of every float
      // A double has 2^64 values: beyond the floats, asin and acos have a sample.
      all.push_back({"asin_of_doubles", FindRoutine("asin"), Source::Corpus, 64, 1ull << 20});
      all.push_back({"acos_of_doubles", FindRoutine("acos"), Source::Corpus, 64, 1ull << 20});

      // ---- bare instructions, all 64 bits of the result ----
      const auto addRegisters = [&](const char* name, const int lowest, const int highest, const bool bothSigns) {
        const auto exponents = static_cast<std::uint32_t>(highest - lowest + 1);
        all.push_back(
          {name,
           FindRoutine(name),
           Source::EveryRegister24,
           exponents * (bothSigns ? 2 : 1),
           1ull << 23,
           lowest,
           bothSigns}
        );
      };
      // From the product of the two smallest floats to the end of the instructions' range.
      addRegisters("fsin", -298, 62, true);
      addRegisters("fcos", -298, 62, true);
      addRegisters("fptan", -298, 62, true);
      // The quotients of two floats.
      addRegisters("fyl2x_ln2", -277, 276, false);
      addRegisters("fyl2x_lg2", -277, 276, false);
      // The routines add 1 at 24 bits, so an operand below 2^-26 no longer reaches their result. The instruction
      // changes its procedure at 2^-68.
      addRegisters("f2xm1", -70, -1, true);
      // Every float but 0 below 1 in magnitude. Where floats are denormal, the sets also hold the doubles of 24 bits
      // between them, which asin and acos can be given.
      addRegisters("fpatan_asin", -149, -1, true);
      addRegisters("fpatan_acos", -149, -1, true);
      all.push_back({"fyl2x", FindRoutine("fyl2x"), Source::Corpus, 64, 1ull << 20});
      all.push_back({"fpatan", FindRoutine("fpatan"), Source::Corpus, 64, 1ull << 20});
      all.push_back({"fyl2x_log2", FindRoutine("fyl2x"), Source::LogarithmBounds, 255, 1ull << 23});
      all.push_back({"fyl2x_products", FindRoutine("fyl2x"), Source::LogarithmProducts, 64, 1ull << 16});
      all.push_back({"fyl2x_log2_of_doubles", FindRoutine("fyl2x"), Source::LogarithmBoundsOfDoubles, 64, 1ull << 19});
      // As many blocks as let the recorder list every register: it lists 64 differences of a block.
      all.push_back({"fyl2x_log2_of_powers", FindRoutine("fyl2x"), Source::LogarithmBoundsOfPowers, 2048, 16});
      all.push_back({"fyl2x_log2_near_one", FindRoutine("fyl2x"), Source::LogarithmBoundsNearOne, 64, 1ull << 18});
      // ---- operands wider than 24 bits ----
      // asin and acos of a double give fpatan 53 bits. The simulation gives the others 24 at most: these check the
      // procedures themselves, on bits the sets above leave zero.
      const auto addFullWidth = [&](const char* name, const char* routine, const int lowest, const int highest) {
        all.push_back({name, FindRoutine(routine), Source::FullWidth, 64, 1ull << 20, lowest, true, highest});
      };
      addFullWidth("fsin_full_width", "fsin", -34, 62);
      addFullWidth("fcos_full_width", "fcos", -34, 62);
      addFullWidth("fptan_full_width", "fptan", -34, 62);
      addFullWidth("f2xm1_full_width", "f2xm1", -70, -1);
      addFullWidth("fpatan_asin_of_doubles", "fpatan_asin", -34, -1);
      addFullWidth("fpatan_acos_of_doubles", "fpatan_acos", -70, -1);
      // Below 2^-24 the arctangent differs from y/x by too little to bring a ratio of floats this close, until the
      // results are denormal floats: their halfway values have fewer bits, and a ratio can equal one.
      all.push_back({"atan2f_edges", FindRoutine("atan2f_edges"), Source::ArctangentEdges, 26 * 32, 1ull << 18, -24});
      all.push_back({"atan2f_subnormal_ties", FindRoutine("atan2f_edges"), Source::SubnormalTies, 64, 1ull << 17});
      return all;
    }();
    return sets;
  }

  const CaseSet* FindCaseSet(
    const std::string_view name
  )
  {
    const auto sets = CaseSets();
    const auto found = std::ranges::find(sets, name, &CaseSet::name);
    return found == sets.end() ? nullptr : &*found;
  }

  BlockResult EvaluateBlock(
    const Implementation& x87,
    const CaseSet& set,
    const std::uint32_t block
  )
  {
    Digest digest;
    Outputs out{};
    std::uint64_t cases = 0;
    ForEachCase(set, block, [&](const Inputs& in) {
      set.routine->evaluate(x87, in, out);
      for (std::size_t lane = 0; lane < set.routine->outputs.size(); ++lane) {
        digest.Add(out[lane]);
      }
      ++cases;
    });
    return {digest.Value(), cases};
  }

  void ForEachInParallel(
    const std::uint32_t count,
    const std::function<void(std::uint32_t)>& task
  )
  {
    std::atomic<std::uint32_t> next{0};
    const auto work = [&] {
      for (std::uint32_t i; (i = next.fetch_add(1, std::memory_order_relaxed)) < count;) {
        task(i);
      }
    };
    const unsigned threads = std::min(count, std::max(1u, std::thread::hardware_concurrency()));
    std::vector<std::thread> workers;
    workers.reserve(threads);
    try {
      while (workers.size() + 1 < threads) {
        workers.emplace_back(work);
      }
    } catch (const std::system_error&) {
      // The system starts no more threads: those there are, this one included, take the rest.
    }
    work();
    for (std::thread& worker : workers) {
      worker.join();
    }
  }

  // ---- text ------------------------------------------------------------------------------------

  namespace
  {
    /**
     * The hexadecimal digits of a field: 'h' has 16 bits, 'd' and 'q' 64, the others 32.
     */
    [[nodiscard]] int HexDigits(
      const char kind
    ) noexcept
    {
      return kind == 'h' ? 4 : (kind == 'd' || kind == 'q') ? 16 : 8;
    }
  } // namespace

  std::string Hex(
    const std::string_view kinds,
    const std::span<const std::uint64_t> values
  )
  {
    std::string text;
    for (std::size_t i = 0; i < kinds.size(); ++i) {
      const int digits = HexDigits(kinds[i]);
      std::format_to(std::back_inserter(text), "{}{:0{}X}", i == 0 ? "" : " ", values[i], digits);
    }
    return text;
  }

  std::string Describe(
    const Routine& routine,
    const Inputs& in
  )
  {
    return std::format("{}({})", routine.name, Hex(routine.inputs, in));
  }

  std::string DescribeBlock(
    const CaseSet& set,
    const std::uint32_t block
  )
  {
    if (set.source == Source::ArctangentEdges) {
      const Halfway edge = HalfwayAt(set, block * set.casesPerBlock);
      return std::format("results from {:016X} {:04X}", edge.significand, edge.exponent + 16383);
    }
    if (!set.IsIndexed()) {
      return std::format("{} number {}", set.routine->name, block * set.casesPerBlock);
    }
    Inputs in{};
    set.Form(block * set.casesPerBlock, in);
    return Describe(*set.routine, in);
  }

  namespace
  {
    /**
     * The words of the next line that is neither empty nor a comment.
     */
    class Lines
    {
    public:
      explicit Lines(
        const std::string_view text
      ) noexcept
        : mRest(text)
      {}

      /**
       * @return False at the end of the text.
       */
      [[nodiscard]] bool Next(
        std::vector<std::string_view>& words
      )
      {
        words.clear();
        while (words.empty() && !mRest.empty()) {
          ++mNumber;
          const std::size_t end = std::min(mRest.find('\n'), mRest.size());
          std::string_view line = mRest.substr(0, end);
          mRest.remove_prefix(std::min(end + 1, mRest.size()));
          if (line.starts_with('#')) {
            continue;
          }
          for (std::size_t begin; (begin = line.find_first_not_of(" \r")) != std::string_view::npos;) {
            line.remove_prefix(begin);
            const std::size_t length = std::min(line.find_first_of(" \r"), line.size());
            words.push_back(line.substr(0, length));
            line.remove_prefix(length);
          }
        }
        return !words.empty();
      }

      [[nodiscard]] std::string Fault(
        const std::string_view what
      ) const
      {
        return std::format("line {}: {}", mNumber, what);
      }

    private:
      std::string_view mRest;
      int mNumber = 0;
    };

    [[nodiscard]] bool ParseNumber(
      const std::string_view word,
      const int base,
      std::uint64_t& value
    ) noexcept
    {
      const auto [end, code] = std::from_chars(word.data(), word.data() + word.size(), value, base);
      return code == std::errc{} && end == word.data() + word.size();
    }

    /**
     * A value of a routine's field, which holds no more bits than the field's kind.
     */
    [[nodiscard]] bool ParseField(
      const std::string_view word,
      const char kind,
      std::uint64_t& value
    ) noexcept
    {
      const int bits = 4 * HexDigits(kind);
      return ParseNumber(word, 16, value) && (bits == 64 || value >> bits == 0);
    }

    [[nodiscard]] bool IsRehearsal(
      const std::vector<std::string_view>& words
    ) noexcept
    {
      return words[0] == kRehearsalLine.substr(0, kRehearsalLine.find(' '));
    }
  } // namespace

  std::string FormatDigests(
    const CaseSet& set,
    const std::span<const std::uint64_t> blocks
  )
  {
    std::string text = std::format("set {} {} {}\n", set.name, set.blocks, set.casesPerBlock);
    for (std::size_t i = 0; i < blocks.size(); ++i) {
      const bool ends = i % 8 == 7 || i + 1 == blocks.size();
      std::format_to(std::back_inserter(text), "{:016X}{}", blocks[i], ends ? '\n' : ' ');
    }
    return text;
  }

  std::optional<std::vector<StoredDigests>> ParseDigests(
    const std::string_view text,
    std::string& error
  )
  {
    std::vector<StoredDigests> all;
    Lines lines(text);
    std::vector<std::string_view> words;
    while (lines.Next(words)) {
      if (IsRehearsal(words)) {
        error = lines.Fault(kRehearsalLine);
        return std::nullopt;
      }
      if (words[0] == "set") {
        const CaseSet* const set = words.size() == 4 ? FindCaseSet(words[1]) : nullptr;
        std::uint64_t blocks = 0;
        std::uint64_t cases = 0;
        if (
          set == nullptr || !ParseNumber(words[2], 10, blocks) || !ParseNumber(words[3], 10, cases) ||
          blocks != set->blocks || cases != set->casesPerBlock
        ) {
          error = lines.Fault("not a set of X87Cases.cpp, or one cut into other blocks");
          return std::nullopt;
        }
        if (std::ranges::find(all, set, &StoredDigests::set) != all.end()) {
          error = lines.Fault("a second copy of the set");
          return std::nullopt;
        }
        all.push_back({set, {}});
        continue;
      }
      for (const std::string_view word : words) {
        std::uint64_t digest = 0;
        if (all.empty() || !ParseNumber(word, 16, digest)) {
          error = lines.Fault("not a digest");
          return std::nullopt;
        }
        all.back().blocks.push_back(digest);
      }
    }
    for (const StoredDigests& stored : all) {
      if (stored.blocks.size() != stored.set->blocks) {
        error = std::format("{}: {} digests for {} blocks", stored.set->name, stored.blocks.size(), stored.set->blocks);
        return std::nullopt;
      }
    }
    return all;
  }

  std::string FormatHardCases(
    const std::span<const HardCase> cases
  )
  {
    std::string text;
    const Routine* current = nullptr;
    for (const HardCase& hard : cases) {
      if (hard.routine != current) {
        current = hard.routine;
        std::format_to(std::back_inserter(text), "routine {}\n", current->name);
      }
      const std::string outputs = hard.recorded ? Hex(current->outputs, hard.out) : "?";
      std::format_to(std::back_inserter(text), "{} = {}\n", Hex(current->inputs, hard.in), outputs);
    }
    return text;
  }

  namespace
  {
    /**
     * `fptan` takes operands below 2^63. From there up it leaves the operand in its place and pushes no 1.0, so the
     * recorder would read the wrong registers. Infinities and NaNs are refused with them.
     */
    [[nodiscard]] bool InDomain(
      const Routine& routine,
      const Inputs& in
    ) noexcept
    {
      constexpr std::uint64_t kExponentOf2To63 = 16383 + 63;
      return routine.name != "fptan" || (in[1] & 0x7FFF) < kExponentOf2To63;
    }
  } // namespace

  std::optional<std::vector<HardCase>> ParseHardCases(
    const std::string_view text,
    std::string& error
  )
  {
    std::vector<HardCase> all;
    const Routine* routine = nullptr;
    Lines lines(text);
    std::vector<std::string_view> words;
    while (lines.Next(words)) {
      if (IsRehearsal(words)) {
        error = lines.Fault(kRehearsalLine);
        return std::nullopt;
      }
      if (words[0] == "routine") {
        routine = words.size() == 2 ? FindRoutine(words[1]) : nullptr;
        if (routine == nullptr) {
          error = lines.Fault("not a routine of X87Cases.cpp");
          return std::nullopt;
        }
        continue;
      }
      HardCase hard{.routine = routine};
      const std::size_t inputs = routine != nullptr ? routine->inputs.size() : 0;
      const std::size_t outputs = routine != nullptr ? routine->outputs.size() : 0;
      bool good = routine != nullptr && words.size() > inputs + 1 && words[inputs] == "=";
      hard.recorded = good && words[inputs + 1] != "?";
      good = good && words.size() == inputs + 1 + (hard.recorded ? outputs : 1);
      for (std::size_t i = 0; good && i < inputs; ++i) {
        good = ParseField(words[i], routine->inputs[i], hard.in[i]);
      }
      for (std::size_t i = 0; good && hard.recorded && i < outputs; ++i) {
        good = ParseField(words[inputs + 1 + i], routine->outputs[i], hard.out[i]);
      }
      if (!good) {
        error = lines.Fault("not a case of its routine");
        return std::nullopt;
      }
      if (!InDomain(*routine, hard.in)) {
        error = lines.Fault("fptan takes no operand from 2^63 up");
        return std::nullopt;
      }
      all.push_back(hard);
    }
    return all;
  }

  std::optional<std::string> ReadFile(
    const char* const path
  )
  {
    std::FILE* const file = std::fopen(path, "rb");
    if (file == nullptr) {
      return std::nullopt;
    }
    std::string text;
    char buffer[65536];
    for (std::size_t got; (got = std::fread(buffer, 1, sizeof(buffer), file)) != 0;) {
      text.append(buffer, got);
    }
    const bool failed = std::ferror(file) != 0;
    std::fclose(file);
    if (failed) {
      return std::nullopt;
    }
    return text;
  }
} // namespace x87_reference

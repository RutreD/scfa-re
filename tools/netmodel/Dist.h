// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Delay distributions on a fixed grid: the arithmetic the model's formulas need (mixtures of uniform delays, the
// maximum of independent delays, convolution, head-of-line waiting, quantiles and expected excess).

#include <cstddef>
#include <cstdint>
#include <vector>

namespace scfa::netmodel
{
  /**
   * Milliseconds per bin.
   */
  inline constexpr double kStep = 0.5;
  /**
   * Bins: 15 s. Mass past the grid stands for "not delivered within 15 s".
   */
  inline constexpr std::size_t kBins = 30'000;
  /**
   * Where mass past the grid counts in an expectation: the bench report's MISSING_MS.
   */
  inline constexpr double kMissingMs = 10'000.0;

  struct Dist
  {
    std::vector<double> pmf = std::vector<double>(kBins, 0.0);

    [[nodiscard]] static Dist Uniform(double low, double high);
    [[nodiscard]] static Dist FromCdf(const std::vector<double>& cdf);

    /**
     * The centre of bin `i`.
     */
    [[nodiscard]] static double X(
      const std::size_t i
    )
    {
      return (static_cast<double>(i) + 0.5) * kStep;
    }

    void AddPoint(double x, double weight);
    /**
     * `weight` spread evenly over [low, high].
     */
    void AddUniform(double low, double high, double weight);
    /**
     * Adds `weight` times `other` moved later by `shift` ms.
     */
    void AddShifted(const Dist& other, double shift, double weight);

    [[nodiscard]] double Mass() const;
    /**
     * F at the upper edge of each bin.
     */
    [[nodiscard]] std::vector<double> Cdf() const;
    /**
     * The smallest x with F(x) >= q (the bin's centre); infinity when the grid holds less than q.
     */
    [[nodiscard]] double Quantile(double q) const;
    /**
     * P(X > c).
     */
    [[nodiscard]] double Tail(double c) const;
    /**
     * E[(X - c)+], mass past the grid counted at kMissingMs.
     */
    [[nodiscard]] double Excess(double c) const;

    /**
     * The largest of `m` independent copies: F^m.
     */
    [[nodiscard]] Dist MaxOf(std::uint32_t m) const;
    [[nodiscard]] Dist Shifted(double c) const;
    /**
     * X + Y for independent X and Y (sparse over this one's support).
     */
    [[nodiscard]] Dist Convolved(const Dist& other) const;
    /**
     * Head-of-line waiting behind earlier items sent `period` ms apart, each with this delay independently:
     * A_k = max(D_k, A_(k-1) - period), whose stationary law is F_A(x) = prod_(j>=0) F(x + j period).
     */
    [[nodiscard]] Dist HeadOfLine(double period) const;
  };

  /**
   * A small deterministic generator for the model's own sampling (xorshift64*).
   */
  class Rng
  {
  public:
    explicit Rng(
      const std::uint64_t seed
    )
      : mState((seed * 0x9E37'79B9'7F4A'7C15u) | 1u)
    {}

    /**
     * The next draw, in [0, 1).
     */
    [[nodiscard]] double Unit()
    {
      mState ^= mState >> 12;
      mState ^= mState << 25;
      mState ^= mState >> 27;
      return static_cast<double>((mState * 0x2545'F491'4F6C'DD1Du) >> 11) / 9007199254740992.0; // 2^53
    }

  private:
    std::uint64_t mState;
  };

  /**
   * Samples by inverse CDF; past the grid: kMissingMs.
   */
  [[nodiscard]] double Sample(const std::vector<double>& cdf, Rng& rng);
} // namespace scfa::netmodel

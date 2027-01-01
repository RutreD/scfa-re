// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later

#include "netmodel/Dist.h"

#include "netmodel/Numbers.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace scfa::netmodel
{
  namespace
  {
    /**
     * Bins that `shift` ms are.
     */
    std::ptrdiff_t BinsOf(
      const double shift
    )
    {
      return Whole<std::ptrdiff_t>(std::round(shift / kStep));
    }

    /**
     * Bin `i` moved by `bins`, also when the sum passes the type: a delay that never ends is infinite.
     */
    std::ptrdiff_t Moved(
      const std::size_t i,
      const std::ptrdiff_t bins
    )
    {
      return static_cast<std::ptrdiff_t>(i + static_cast<std::size_t>(bins));
    }
  } // namespace

  Dist Dist::Uniform(
    const double low,
    const double high
  )
  {
    Dist d;
    d.AddUniform(low, high, 1.0);
    return d;
  }

  Dist Dist::FromCdf(
    const std::vector<double>& cdf
  )
  {
    Dist d;
    double before = 0.0;
    for (std::size_t i = 0; i < std::min(cdf.size(), kBins); ++i) {
      d.pmf[i] = std::fmax(cdf[i] - before, 0.0);
      before = std::fmax(before, cdf[i]);
    }
    return d;
  }

  void Dist::AddPoint(
    const double x,
    const double weight
  )
  {
    const auto i = Whole<std::size_t>(std::floor(std::fmax(x, 0.0) / kStep));
    if (i < kBins) {
      pmf[i] += weight;
    }
  }

  void Dist::AddUniform(
    double low,
    double high,
    const double weight
  )
  {
    if (weight <= 0.0) {
      return;
    }
    low = std::fmax(low, 0.0);
    high = std::fmax(high, 0.0);
    if (high - low < kStep) {
      AddPoint(0.5 * (low + high), weight);
      return;
    }
    const auto first = Whole<std::size_t>(std::floor(low / kStep));
    const auto last = std::min(Whole<std::size_t>(std::ceil(high / kStep)), kBins);
    const double span = high - low;
    for (std::size_t i = first; i < last; ++i) {
      const double a = std::fmax(static_cast<double>(i) * kStep, low);
      const double b = std::fmin(static_cast<double>(i + 1) * kStep, high);
      if (b > a) {
        pmf[i] += weight * (b - a) / span;
      }
    }
  }

  void Dist::AddShifted(
    const Dist& other,
    const double shift,
    const double weight
  )
  {
    if (weight <= 0.0) {
      return;
    }
    const std::ptrdiff_t bins = BinsOf(shift);
    for (std::size_t i = 0; i < other.pmf.size(); ++i) {
      const double p = other.pmf[i];
      if (p <= 0.0) {
        continue;
      }
      const auto j = static_cast<std::size_t>(std::max<std::ptrdiff_t>(Moved(i, bins), 0));
      if (j < kBins) {
        pmf[j] += weight * p;
      }
    }
  }

  double Dist::Mass() const
  {
    double sum = 0.0;
    for (const double p : pmf) {
      sum += p;
    }
    return sum;
  }

  std::vector<double> Dist::Cdf() const
  {
    std::vector<double> cdf;
    cdf.reserve(pmf.size());
    double sum = 0.0;
    for (const double p : pmf) {
      sum += p;
      cdf.push_back(std::fmin(sum, 1.0));
    }
    return cdf;
  }

  double Dist::Quantile(
    const double q
  ) const
  {
    double sum = 0.0;
    for (std::size_t i = 0; i < pmf.size(); ++i) {
      sum += pmf[i];
      if (sum >= q - 1e-12) {
        return X(i);
      }
    }
    return kInfinity;
  }

  double Dist::Tail(
    const double c
  ) const
  {
    double below = 0.0;
    for (std::size_t i = 0; i < pmf.size(); ++i) {
      if (X(i) <= c) {
        below += pmf[i];
      }
    }
    return std::fmax(1.0 - below, 0.0);
  }

  double Dist::Excess(
    const double c
  ) const
  {
    double inside = 0.0;
    for (std::size_t i = 0; i < pmf.size(); ++i) {
      inside += pmf[i] * std::fmax(X(i) - c, 0.0);
    }
    return inside + std::fmax(1.0 - Mass(), 0.0) * std::fmax(kMissingMs - c, 0.0);
  }

  Dist Dist::MaxOf(
    const std::uint32_t m
  ) const
  {
    std::vector<double> cdf = Cdf();
    for (double& f : cdf) {
      f = PowWhole(f, m);
    }
    return FromCdf(cdf);
  }

  Dist Dist::Shifted(
    const double c
  ) const
  {
    const std::ptrdiff_t bins = BinsOf(c);
    Dist d;
    for (std::size_t i = 0; i < pmf.size(); ++i) {
      const double p = pmf[i];
      const std::ptrdiff_t j = Moved(i, bins);
      if (p > 0.0 && j >= 0 && static_cast<std::size_t>(j) < kBins) {
        d.pmf[static_cast<std::size_t>(j)] += p;
      } else if (p > 0.0 && j < 0) {
        d.pmf[0] += p;
      }
    }
    return d;
  }

  Dist Dist::Convolved(
    const Dist& other
  ) const
  {
    std::vector<std::pair<std::size_t, double>> support;
    for (std::size_t i = 0; i < other.pmf.size(); ++i) {
      if (other.pmf[i] > 1e-15) {
        support.emplace_back(i, other.pmf[i]);
      }
    }
    Dist d;
    for (std::size_t i = 0; i < pmf.size(); ++i) {
      const double p = pmf[i];
      if (p <= 1e-15) {
        continue;
      }
      for (const auto& [j, q] : support) {
        const std::size_t k = i + j;
        if (k >= kBins) {
          break;
        }
        d.pmf[k] += p * q;
      }
    }
    return d;
  }

  Dist Dist::HeadOfLine(
    const double period
  ) const
  {
    const std::vector<double> f = Cdf();
    const std::size_t bins = std::max<std::size_t>(Whole<std::size_t>(std::round(period / kStep)), 1);
    std::vector<double> cdf(kBins, 0.0);
    for (std::size_t i = 0; i < kBins; ++i) {
      double product = 1.0;
      for (std::size_t j = i; j < kBins; j += bins) {
        product *= f[j];
        if (product < 1e-300) {
          break;
        }
      }
      cdf[i] = product;
    }
    return FromCdf(cdf);
  }

  double Sample(
    const std::vector<double>& cdf,
    Rng& rng
  )
  {
    const double u = rng.Unit();
    const auto at = std::lower_bound(cdf.begin(), cdf.end(), u);
    return at != cdf.end() ? Dist::X(static_cast<std::size_t>(at - cdf.begin())) : kMissingMs;
  }
} // namespace scfa::netmodel

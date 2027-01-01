// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// The arithmetic that the model's figures rest on and C++ leaves open: conversions out of range, integer powers in one
// order of multiplications, a queue with one order of equal times, and numbers as text. So the compiler does not decide
// what a seed gives.

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace scfa::netmodel
{
  inline constexpr double kInfinity = std::numeric_limits<double>::infinity();
  inline constexpr double kNan = std::numeric_limits<double>::quiet_NaN();

  /**
   * `x` without its fraction; the nearest value of `To` when it is out of range, 0 for NaN.
   */
  template <class To>
  [[nodiscard]] To Whole(
    const double x
  )
  {
    if (std::isnan(x)) {
      return 0;
    }
    if (x <= static_cast<double>(std::numeric_limits<To>::min())) {
      return std::numeric_limits<To>::min();
    }
    if (x >= static_cast<double>(std::numeric_limits<To>::max())) {
      return std::numeric_limits<To>::max();
    }
    return static_cast<To>(x);
  }

  /**
   * `x` held in [low, high]; NaN stays NaN. A range that is upside down is an error of the input.
   */
  template <class T>
  [[nodiscard]] T Within(
    const T x,
    const T low,
    const T high
  )
  {
    if (!(low <= high)) {
      throw std::runtime_error("a range is upside down: " + std::to_string(low) + " to " + std::to_string(high));
    }
    return x < low ? low : x > high ? high : x;
  }

  /**
   * x^n by squaring: always the same multiplications, where std::pow differs between math libraries.
   */
  [[nodiscard]] inline double PowWhole(
    double x,
    std::uint32_t n
  )
  {
    double result = 1.0;
    for (;;) {
      if ((n & 1u) != 0) {
        result *= x;
      }
      n >>= 1;
      if (n == 0) {
        return result;
      }
      x *= x;
    }
  }

  /**
   * The remainder of x / m in [0, m).
   */
  [[nodiscard]] inline double Modulo(
    const double x,
    const double m
  )
  {
    const double rest = std::fmod(x, m);
    return rest < 0.0 ? rest + m : rest;
  }

  /**
   * A queue by `at`, the earliest first. Many events share one moment, and the order that these come out in decides
   * which datagram a loss hits, so the heap is spelled out here: std::priority_queue leaves it to the library.
   */
  template <class Event>
  class EventQueue
  {
  public:
    void Push(
      Event event
    )
    {
      mHeap.push_back(std::move(event));
      Rise(mHeap.size() - 1);
    }

    [[nodiscard]] std::optional<Event> Pop()
    {
      if (mHeap.empty()) {
        return std::nullopt;
      }
      Event first = std::move(mHeap.back());
      mHeap.pop_back();
      if (!mHeap.empty()) {
        std::swap(first, mHeap.front());
        SinkThenRise();
      }
      return first;
    }

  private:
    void Rise(
      std::size_t place
    )
    {
      Event moved = std::move(mHeap[place]);
      while (place > 0) {
        const std::size_t parent = (place - 1) / 2;
        if (!(mHeap[parent].at > moved.at)) {
          break;
        }
        mHeap[place] = std::move(mHeap[parent]);
        place = parent;
      }
      mHeap[place] = std::move(moved);
    }

    /**
     * The first event goes down to a leaf along the earlier children, then up to its place.
     */
    void SinkThenRise()
    {
      const std::size_t end = mHeap.size();
      Event moved = std::move(mHeap[0]);
      std::size_t place = 0;
      std::size_t child = 1;
      while (child + 1 < end) {
        if (!(mHeap[child + 1].at > mHeap[child].at)) {
          ++child;
        }
        mHeap[place] = std::move(mHeap[child]);
        place = child;
        child = 2 * place + 1;
      }
      if (child + 1 == end) {
        mHeap[place] = std::move(mHeap[child]);
        place = child;
      }
      mHeap[place] = std::move(moved);
      Rise(place);
    }

    std::vector<Event> mHeap;
  };

  /**
   * `text` as a number: digits with a point and an exponent, inf or nan, nothing before or after it.
   */
  [[nodiscard]] std::optional<double> ParseNumber(std::string_view text);

  /**
   * `text` as a whole number that `To` holds.
   */
  template <class To>
  [[nodiscard]] std::optional<To> ParseWhole(
    std::string_view text
  )
  {
    if (text.starts_with('+')) {
      text.remove_prefix(1);
    }
    if (text.empty()) {
      return std::nullopt;
    }
    std::uint64_t value = 0;
    for (const char c : text) {
      if (c < '0' || c > '9') {
        return std::nullopt;
      }
      const auto digit = static_cast<std::uint64_t>(c - '0');
      if (value > (static_cast<std::uint64_t>(std::numeric_limits<To>::max()) - digit) / 10) {
        return std::nullopt;
      }
      value = value * 10 + digit;
    }
    return static_cast<To>(value);
  }

  /**
   * The value of the environment variable `name`, nullopt when it is not set.
   */
  [[nodiscard]] std::optional<std::string> Environment(const char* name);

  /**
   * `x` with `digits` places after the point.
   */
  [[nodiscard]] std::string Fixed(double x, int digits);

  /**
   * The fewest digits that read back as `x`: 75.0, 0.1, or with an exponent below `pointFrom` and from 1e16 on.
   */
  [[nodiscard]] std::string Shortest(double x, double pointFrom = 1e-4);

  /**
   * The same without ".0" and without an exponent: 75, 0.1.
   */
  [[nodiscard]] std::string Plain(double x);
} // namespace scfa::netmodel

// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later

#include "netmodel/Numbers.h"

#include <charconv>
#include <cstdlib>
#include <format>

namespace scfa::netmodel
{
  namespace
  {
    /**
     * "NaN", "inf" or "-inf", empty for a number that has digits.
     */
    std::string WithoutDigits(
      const double x
    )
    {
      if (std::isnan(x)) {
        return "NaN";
      }
      return std::isinf(x) ? (x < 0.0 ? "-inf" : "inf") : "";
    }

    /**
     * The shortest digits of a finite number that is not 0, as 0.<digits> times 10^point.
     */
    struct Decimal
    {
      std::string digits;
      int point = 0;
    };

    Decimal DecimalOf(
      const double x
    )
    {
      char text[40];
      const auto end = std::to_chars(text, text + sizeof(text), std::fabs(x), std::chars_format::scientific).ptr;
      const std::string_view written(text, end);
      const std::size_t e = written.find('e');
      Decimal out;
      for (const char c : written.substr(0, e)) {
        if (c != '.') {
          out.digits += c;
        }
      }
      out.point = std::atoi(std::string(written.substr(e + 1)).c_str()) + 1;
      return out;
    }

    /**
     * The digits with their point, and `whole` after a number that has no fraction.
     */
    std::string WithPoint(
      const Decimal& decimal,
      const char* const whole
    )
    {
      const auto& [digits, point] = decimal;
      if (point <= 0) {
        return "0." + std::string(static_cast<std::size_t>(-point), '0') + digits;
      }
      const auto before = static_cast<std::size_t>(point);
      if (before >= digits.size()) {
        return digits + std::string(before - digits.size(), '0') + whole;
      }
      return digits.substr(0, before) + "." + digits.substr(before);
    }
  } // namespace

  std::optional<double> ParseNumber(
    const std::string_view text
  )
  {
    std::string_view rest = text;
    if (rest.starts_with('+') || rest.starts_with('-')) {
      rest.remove_prefix(1);
    }
    const bool word = rest == "inf" || rest == "infinity" || rest == "nan" || rest == "NaN";
    // strtod also takes spaces, 0x10 and nan(1), which are no numbers here.
    if (!word && (rest.empty() || rest.find_first_not_of("0123456789.eE+-") != std::string_view::npos)) {
      return std::nullopt;
    }
    const std::string whole(text);
    char* end = nullptr;
    const double value = std::strtod(whole.c_str(), &end);
    if (end != whole.c_str() + whole.size()) {
      return std::nullopt;
    }
    return value;
  }

  std::optional<std::string> Environment(
    const char* const name
  )
  {
    const char* const value = std::getenv(name);
    return value != nullptr ? std::optional<std::string>(value) : std::nullopt;
  }

  std::string Fixed(
    const double x,
    const int digits
  )
  {
    const std::string word = WithoutDigits(x);
    return word.empty() ? std::format("{:.{}f}", x, digits) : word;
  }

  std::string Shortest(
    const double x,
    const double pointFrom
  )
  {
    if (const std::string word = WithoutDigits(x); !word.empty()) {
      return word;
    }
    const std::string sign = std::signbit(x) ? "-" : "";
    if (x == 0.0) {
      return sign + "0.0";
    }
    const Decimal decimal = DecimalOf(x);
    if (std::fabs(x) >= pointFrom && std::fabs(x) < 1e16) {
      return sign + WithPoint(decimal, ".0");
    }
    const std::string fraction = decimal.digits.substr(1);
    return sign + decimal.digits[0] + (fraction.empty() ? "" : "." + fraction) + "e" +
      std::to_string(decimal.point - 1);
  }

  std::string Plain(
    const double x
  )
  {
    if (const std::string word = WithoutDigits(x); !word.empty()) {
      return word;
    }
    const std::string sign = std::signbit(x) ? "-" : "";
    return sign + (x == 0.0 ? "0" : WithPoint(DecimalOf(x), ""));
  }
} // namespace scfa::netmodel

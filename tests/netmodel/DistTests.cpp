// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later

// The arithmetic of the network model (tools/netmodel/Dist.h, Numbers.h, Values.h).

#include "netmodel/Dist.h"
#include "netmodel/Numbers.h"
#include "netmodel/Values.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <string>

namespace
{
  using namespace scfa::netmodel;

  double Mean(
    const Dist& d
  )
  {
    double sum = 0.0;
    for (std::size_t i = 0; i < d.pmf.size(); ++i) {
      sum += d.pmf[i] * Dist::X(i);
    }
    return sum / std::max(d.Mass(), 1e-300);
  }

  TEST(
    NetModelDist,
    UniformQuantiles
  )
  {
    const Dist d = Dist::Uniform(10.0, 30.0);
    EXPECT_NEAR(d.Quantile(0.5), 20.0, kStep);
    EXPECT_NEAR(Mean(d), 20.0, kStep);
    EXPECT_NEAR(d.Excess(20.0), 2.5, 0.05); // E[(U(10,30)-20)+] = 10/2 * 1/2
  }

  TEST(
    NetModelDist,
    MaxOfTwoUniforms
  )
  {
    // max of two U(0,1) has mean 2/3.
    EXPECT_NEAR(Mean(Dist::Uniform(0.0, 100.0).MaxOf(2)), 66.67, 0.5);
  }

  TEST(
    NetModelDist,
    ConvolutionOfUniforms
  )
  {
    const Dist d = Dist::Uniform(0.0, 100.0).Convolved(Dist::Uniform(0.0, 100.0));
    EXPECT_NEAR(Mean(d), 100.0, 1.0);
    EXPECT_NEAR(d.Quantile(0.5), 100.0, 1.0);
  }

  TEST(
    NetModelDist,
    HeadOfLineMatchesTheRecursion
  )
  {
    // A delay of 10 ms, or 350 ms with probability 0.1: compare the formula with A_k = max(D_k, A_(k-1) - 100).
    Dist d;
    d.AddPoint(10.0, 0.9);
    d.AddPoint(350.0, 0.1);
    const double formula = d.HeadOfLine(100.0).Tail(100.0);
    Rng rng(7);
    double a = 0.0;
    int over = 0;
    const int n = 400'000;
    for (int i = 0; i < n; ++i) {
      const double x = rng.Unit() < 0.1 ? 350.0 : 10.0;
      a = std::max(x, a - 100.0);
      if (a > 100.0) {
        ++over;
      }
    }
    EXPECT_NEAR(formula, static_cast<double>(over) / n, 0.005);
  }

  TEST(
    NetModelNumbers,
    EqualTimesLeaveTheQueueInOneOrder
  )
  {
    struct One
    {
      double at = 0.0;
      char name = ' ';
    };
    EventQueue<One> queue;
    for (const char name : std::string("abcdefgh")) {
      queue.Push({1.0, name});
    }
    queue.Push({0.0, 'z'});
    std::string order;
    while (const auto one = queue.Pop()) {
      order += one->name;
    }
    EXPECT_EQ(order, "zcgdfheab");
  }

  TEST(
    NetModelNumbers,
    AWholeNumberStaysInItsType
  )
  {
    EXPECT_EQ(Whole<std::size_t>(-3.7), 0u);
    EXPECT_EQ(Whole<std::size_t>(kNan), 0u);
    EXPECT_EQ(Whole<std::size_t>(kInfinity), std::numeric_limits<std::size_t>::max());
    EXPECT_EQ(Whole<int>(-3.7), -3);
    EXPECT_EQ(ParseWhole<unsigned>("4294967295"), 4294967295u);
    EXPECT_FALSE(ParseWhole<unsigned>("4294967296"));
    EXPECT_FALSE(ParseWhole<unsigned>("-1"));
  }

  TEST(
    NetModelNumbers,
    NumbersAsText
  )
  {
    EXPECT_EQ(Shortest(75.0), "75.0");
    EXPECT_EQ(Shortest(0.1), "0.1");
    EXPECT_EQ(Shortest(-1234.5), "-1234.5");
    EXPECT_EQ(Shortest(100000.0), "100000.0");
    EXPECT_EQ(Shortest(0.0001), "0.0001");
    EXPECT_EQ(Shortest(1.5e-5), "1.5e-5");
    EXPECT_EQ(Shortest(1e16), "1e16");
    EXPECT_EQ(Plain(500.0), "500");
    EXPECT_EQ(Plain(0.25), "0.25");
    EXPECT_EQ(Fixed(2.0 / 3.0, 3), "0.667");
    EXPECT_EQ(Fixed(kNan, 1), "NaN");
    EXPECT_EQ(ParseNumber("+1.5e2"), 150.0);
    for (const char* const text : {"", " 1", "1 ", "0x10", "1,5", "ms", "nan(1)", "e"}) {
      EXPECT_FALSE(ParseNumber(text)) << text;
    }
  }

  TEST(
    NetModelValues,
    AnAnswerHasItsMembersByNameAndPointsInItsFigures
  )
  {
    JsonNode answer = Named({{"q", Figure(kInfinity)}, {"b", Count(3)}, {"a", Figure(3.0)}});
    Put(answer, "k", scfa::online::JsonArray({Figure(0.5), scfa::online::JsonArray({})}));
    Put(answer, "b", Count(4));
    EXPECT_EQ(scfa::online::ToJson(answer), R"({"a":3.0,"b":4,"k":[0.5,[]],"q":null})");
    EXPECT_EQ(Figure(1e17).text, "1e+17");
    EXPECT_EQ(Figure(1.5e-5).text, "0.000015");
    EXPECT_EQ(Figure(1.5e-6).text, "1.5e-6");
    EXPECT_EQ(ToLines(answer), "{\n  \"a\": 3.0,\n  \"b\": 4,\n  \"k\": [\n    0.5,\n    []\n  ],\n  \"q\": null\n}");
  }
} // namespace

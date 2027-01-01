// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "Measure.h"

#include "platform/PlatformDefines.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <iterator>
#include <numeric>

#if SCFA_PLATFORM_LINUX // /proc and its numbers of a process are Linux's alone
#include <sys/resource.h>
#endif

namespace scfa::replays
{
  namespace
  {
    constexpr std::size_t kCollection = 70; ///< the sim collects all of Lua's garbage every so many beats
    // headless logs each collection with SCFA_LUAGC_TIMING=1.
    constexpr const char* kCollected = "[LUAGC-T] n=%d nblocks=%d mark=%f sweep=%f final=%f ";
    /**
     * And what it left for a later step of the sim (lua_GcSweepAfter).
     */
    constexpr const char* kCollectedLater = "[LUAGC-A] n=%d steps=%d sim=%f ";

    double SumOf(
      const std::vector<double>& values
    )
    {
      return std::accumulate(values.begin(), values.end(), 0.0);
    }

    double MeanOf(
      const std::vector<double>& values
    )
    {
      return SumOf(values) / static_cast<double>(std::max<std::size_t>(1, values.size()));
    }

    double At(
      const std::vector<double>& sorted,
      double share
    )
    {
      return sorted.empty()
        ? 0.0
        : sorted[std::min(sorted.size() - 1, static_cast<std::size_t>(share * static_cast<double>(sorted.size())))];
    }

    std::vector<double> NumbersIn(
      const std::string& text
    )
    {
      std::vector<double> numbers;
      for (const std::string_view line : Lines(text)) {
        try {
          numbers.push_back(NumberOf(Strip(line)));
        } catch (const Failure&) {
          // a line that was cut when the program was stopped
        }
      }
      return numbers;
    }

    void AddBeats(
      JsonNode& out,
      const std::vector<double>& beats
    )
    {
      std::vector<double> sorted = beats;
      std::ranges::sort(sorted);
      std::array<std::vector<double>, kCollection> byPlace;
      for (std::size_t n = 0; n < beats.size(); ++n) {
        byPlace[n % kCollection].push_back(beats[n]);
      }
      // The place of the beats that collect: the slowest.
      std::size_t slowest = 0;
      for (std::size_t place = 1; place < kCollection && !byPlace[place].empty(); ++place) {
        slowest = MeanOf(byPlace[place]) > MeanOf(byPlace[slowest]) ? place : slowest;
      }
      std::vector<double> others;
      for (std::size_t n = 0; n < beats.size(); ++n) {
        if (n % kCollection != slowest) {
          others.push_back(beats[n]);
        }
      }
      std::ranges::sort(others);
      const std::size_t quarter = std::max<std::size_t>(1, beats.size() / 4);
      std::vector<JsonNode> quarters;
      for (std::size_t n = 0; n < 4; ++n) {
        const auto begin = beats.begin() + static_cast<std::ptrdiff_t>(std::min(beats.size(), n * quarter));
        const auto end = beats.begin() + static_cast<std::ptrdiff_t>(std::min(beats.size(), (n + 1) * quarter));
        quarters.push_back(Rounded(MeanOf({begin, end}), 3));
      }
      Set(out, "beats", Whole(std::ssize(beats)));
      Set(out, "sim_s", Rounded(SumOf(beats) / 1000.0, 2));
      Set(out, "mean_ms", Rounded(MeanOf(beats), 3));
      Set(out, "p50_ms", Rounded(At(sorted, .5), 3));
      Set(out, "p90_ms", Rounded(At(sorted, .9), 3));
      Set(out, "p95_ms", Rounded(At(sorted, .95), 3));
      Set(out, "p99_ms", Rounded(At(sorted, .99), 3));
      Set(out, "p999_ms", Rounded(At(sorted, .999), 3));
      Set(out, "max_ms", Rounded(sorted.back(), 3));
      Set(out, "other_p50_ms", Rounded(At(others, .5), 3));
      Set(out, "other_p99_ms", Rounded(At(others, .99), 3));
      Set(out, "gc_beat_mean_ms", Rounded(MeanOf(byPlace[slowest]), 3));
      Set(out, "quarter_mean_ms", online::JsonArray(std::move(quarters)));
    }

    /**
     * The words of a line as numbers, from the second on. Those from <real> on are written with a point.
     */
    JsonNode Numbers(
      const Words& words,
      std::size_t count,
      std::size_t real
    )
    {
      std::vector<JsonNode> numbers;
      for (std::size_t n = 1; n < count; ++n) {
        numbers.push_back(n == real ? Real(NumberOf(words[n])) : Whole(WholeOf(words[n])));
      }
      return online::JsonArray(std::move(numbers));
    }

    void Add(
      JsonNode& series,
      const char* name,
      JsonNode value
    )
    {
      for (auto& [own, values] : series.members) {
        if (own == name) {
          values.items.push_back(std::move(value));
        }
      }
    }
  } // namespace

  // ---- The process ----

  bool CanMeasure()
  {
#if SCFA_PLATFORM_LINUX // getrusage counts the page faults in Linux's way
    return true;
#else
    return false;
#endif
  }

  Spent UsageOfEnded()
  {
    Spent spent;
#if SCFA_PLATFORM_LINUX // as above
    rusage usage{};
    if (getrusage(RUSAGE_CHILDREN, &usage) == 0) {
      const auto seconds = [](const timeval& time) {
        return static_cast<double>(time.tv_sec) + static_cast<double>(time.tv_usec) / 1e6;
      };
      spent = {seconds(usage.ru_utime), seconds(usage.ru_stime), usage.ru_minflt, usage.ru_majflt};
    }
#endif
    return spent;
  }

  std::optional<double> PeakMemory(
    long long process
  )
  {
    const std::optional<std::string> status = LoadIfThere(PathOf(std::format("/proc/{}/status", process)));
    const auto peak = status ? Match(*status, "VmHWM:%s kB") : std::nullopt;
    if (!peak) {
      return std::nullopt;
    }
    const std::string_view rest = Strip(peak->front());
    return Rounded(NumberOf(rest.substr(0, rest.find_first_not_of("0123456789"))) / 1024.0, 1).number;
  }

  JsonNode Processor()
  {
    if (const std::optional<std::string> text = LoadIfThere("/proc/cpuinfo")) {
      for (const std::string_view line : Lines(*text)) {
        if (line.starts_with("model name") && line.contains(':')) {
          return online::JsonString(std::string(Strip(line.substr(line.find(':') + 1))));
        }
      }
    }
    return {};
  }

  // ---- The times ----

  JsonNode TimesOf(
    const std::string& beats,
    const std::string& log
  )
  {
    JsonNode out = Object({});
    std::vector<double> times = NumbersIn(beats);
    if (!times.empty()) {
      std::ranges::for_each(times, [](double& time) {
        time /= 1000.0;
      });
      AddBeats(out, times);
    }
    std::vector<double> collections;
    for (const std::string_view line : Lines(log)) {
      if (const auto found = Match(line, kCollected)) {
        collections.push_back(NumberOf((*found)[2]) + NumberOf((*found)[3]) + NumberOf((*found)[4]));
      } else if (const auto later = Match(line, kCollectedLater); later && !collections.empty()) {
        collections.back() += NumberOf((*later)[2]);
      }
    }
    if (!collections.empty()) {
      const double sum = SumOf(collections);
      const double mean = MeanOf(collections);
      std::ranges::sort(collections);
      Set(out, "collections", Whole(std::ssize(collections)));
      Set(out, "gc_s", Rounded(sum / 1000.0, 3));
      Set(out, "gc_mean_ms", Rounded(mean, 3));
      Set(out, "gc_p50_ms", Rounded(At(collections, .5), 3));
      Set(out, "gc_p99_ms", Rounded(At(collections, .99), 3));
      Set(out, "gc_max_ms", Rounded(collections.back(), 3));
    }
    return out;
  }

  JsonNode MassPoints(
    const fs::path& folder
  )
  {
    for (const std::string& name : NamesIn(folder)) {
      if (!Lower(name).ends_with("_save.lua")) {
        continue;
      }
      // Each marker says ['type'] = STRING( 'Mass' ), with blanks where its editor wanted some.
      std::string text = Load(folder / PathOf(name));
      std::erase_if(text, [](char c) {
        return Strip(std::string_view(&c, 1)).empty();
      });
      constexpr std::string_view kMarker = "['type']=STRING('Mass')";
      long long count = 0;
      for (std::size_t at = text.find(kMarker); at != std::string::npos; at = text.find(kMarker, at + 1)) {
        ++count;
      }
      return Whole(count);
    }
    return {};
  }

  void AddSeries(
    JsonNode& series,
    const std::string& beats,
    const std::string& trace,
    const std::string& log
  )
  {
    for (const char* const name : {"beat_us", "load", "collections", "dispatch", "gc"}) {
      Set(series, name, online::JsonArray({}));
    }
    for (const double time : NumbersIn(beats)) {
      Add(series, "beat_us", Real(time));
    }
    for (const std::string_view line : Lines(trace)) {
      Words words = Split(Strip(line), ' ');
      std::erase(words, "");
      constexpr std::size_t kNone = 0;
      if (words.size() == 7 && words[0] == "L") {
        Add(series, "load", Numbers(words, 7, kNone));
      } else if (words.size() == 4 && words[0] == "C") {
        Add(series, "collections", Numbers(words, 4, kNone));
      } else if ((words.size() == 4 || words.size() == 6) && words[0] == "D") {
        Add(series, "dispatch", Numbers(words, words.size(), 3));
      }
    }
    for (const std::string_view line : Lines(log)) {
      if (const auto found = Match(line, kCollected)) {
        const auto number = [&](std::size_t n) {
          return Real(NumberOf((*found)[n]));
        };
        Add(series, "gc", online::JsonArray({Whole(WholeOf((*found)[1])), number(2), number(3), number(4)}));
      }
    }
  }
} // namespace scfa::replays

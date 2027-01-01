// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "headless/SimSpeedCompact.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <numeric>
#include <sstream>
#include <stdexcept>
#include <type_traits>
#include <utility>

namespace
{
  using namespace scfa::headless;

  constexpr char kMagic[8] = {'S', 'C', 'F', 'A', 'S', 'P', 'D', 'C'};
  constexpr std::size_t kHeaderBytes = sizeof(kMagic) + 2 * sizeof(std::uint32_t); // magic, version, checksum
  constexpr std::size_t kMaxFileBytes = std::size_t{16} << 20;
  constexpr std::uint32_t kMaxBeats = 1'000'000u;
  constexpr std::size_t kMedianBeats = 24; // the median a client's speed comes from
  constexpr std::size_t kHeldBeats = static_cast<std::size_t>(kSimSpeedSlowBeats);
  /**
   * Beats before a beat that its held time rests on: the 99 before it, and the 23 before those that the oldest one's
   * median rests on. So a stretch's times rest on up to two stretches before it, and neighbours share beats: their
   * ranges are each true, but they aren't independent.
   */
  constexpr std::size_t kReach = kHeldBeats + kMedianBeats - 2;
  static_assert(kReach == 122);
  constexpr std::size_t kSlowestGroups = 16;
  constexpr std::size_t kSlowestShare = 25; // the groups cover 1 beat in this many
  constexpr std::size_t kCollectionGroups = 24;
  constexpr double kHeapStepKb = 16.0;
  constexpr double kNoBound = std::numeric_limits<double>::infinity();
  /**
   * Ranges are widened by this share before a question counts as answered. It has to be more than all rounding between
   * a range and the exact calculation, each as a share of the time:
   * - a reference game's ratio is a float made from a power of two; another PC's C library may give the next float;
   * - fewer than 40 roundings of doubles: the typical curve 5, times the ratio 6, the PC's curve 6, their ratio 12, the
   *   exact beat 7, the products with the ratio and this margin 3 and less; no term is negative, so none grows;
   * - the engine's speed rule moves its line by 1e-9 dB, and rounds a logarithm.
   * Together 1.2e-7. It costs 0.0000043 dB of a range's width, against 0.003 dB for a step of the file.
   */
  constexpr double kSlack = 1.0e-6;
  constexpr double kRounding = 0x1p-23 + 40.0 * 0x1p-53 + 1.1e-9 * 0.2302585092994046; // the last: dB to a share
  static_assert(kSlack > 8.0 * kRounding);

  // ---- numbers in the file: a time is a 16-bit step on a scale of 1024 steps per doubling, 0 ms, or no bound

  constexpr int kStepsPerDoubling = 1024;
  constexpr int kStepOfOne = 32768;
  constexpr std::uint16_t kEndlessCode = 65535u;
  constexpr double kOneStep = 1.001;           // more than one step up
  constexpr double kMostRatio = 1.25 * 0x1p20; // the reference file's highest ratio is 2^20.25, its lowest 1 over it

  [[nodiscard]] double Decode(
    const std::uint16_t code
  )
  {
    static const std::array<double, kStepsPerDoubling> kSteps = [] {
      std::array<double, kStepsPerDoubling> steps{};
      for (int i = 0; i < kStepsPerDoubling; ++i) {
        steps[static_cast<std::size_t>(i)] = std::exp2(static_cast<double>(i) / kStepsPerDoubling);
      }
      return steps;
    }();
    if (code == 0u) {
      return 0.0;
    }
    if (code == kEndlessCode) {
      return kNoBound;
    }
    const int step = static_cast<int>(code) - kStepOfOne;
    const int doublings = step >> 10;
    return std::ldexp(kSteps[static_cast<std::size_t>(step - doublings * kStepsPerDoubling)], doublings);
  }

  /**
   * The highest step at or below `ms`.
   */
  [[nodiscard]] std::uint16_t EncodeDown(
    const double ms
  )
  {
    if (!(ms > Decode(1u))) {
      return 0u;
    }
    if (ms >= Decode(kEndlessCode - 1u)) {
      return kEndlessCode - 1u;
    }
    const double guess = std::floor(std::log2(ms) * kStepsPerDoubling) + kStepOfOne;
    int code = static_cast<int>(std::clamp(guess, 1.0, kEndlessCode - 1.0));
    while (code > 1 && Decode(static_cast<std::uint16_t>(code)) > ms) {
      --code;
    }
    while (code < kEndlessCode - 1 && Decode(static_cast<std::uint16_t>(code + 1)) <= ms) {
      ++code;
    }
    return static_cast<std::uint16_t>(code);
  }

  /**
   * The lowest step at or above `ms`.
   */
  [[nodiscard]] std::uint16_t EncodeUp(
    const double ms
  )
  {
    if (!(ms > 0.0)) {
      return 0u;
    }
    if (ms > Decode(kEndlessCode - 1u)) {
      return kEndlessCode;
    }
    const std::uint16_t code = EncodeDown(ms);
    return Decode(code) < ms ? static_cast<std::uint16_t>(code + 1u) : code;
  }

  // ---- the typical curve and the ranges of units

  constexpr std::array<std::pair<double, double>, 6> kTypical{
    {{2.0, 0.6}, {500.0, 3.6}, {1500.0, 7.0}, {3000.0, 12.0}, {5000.0, 27.0}, {8000.0, 33.0}}
  };

  /**
   * A usual PC's regular beat at `units`, in ms. Only how tight the ranges are depends on it.
   */
  [[nodiscard]] double Typical(
    const double units
  )
  {
    if (units <= kTypical.front().first) {
      return kTypical.front().second;
    }
    std::size_t i = 1;
    while (i + 1 < kTypical.size() && units > kTypical[i].first) {
      ++i;
    }
    const auto& [x0, y0] = kTypical[i - 1];
    const auto& [x1, y1] = kTypical[i];
    return y0 + (units - x0) * (y1 - y0) / (x1 - x0);
  }

  /**
   * Where the ranges of units begin, and where the last one ends: whole numbers, 1/40 apart from 200 units on.
   */
  [[nodiscard]] const std::array<int, kSimSpeedCompactCells + 1>& CellEdges()
  {
    static const std::array<int, kSimSpeedCompactCells + 1> kEdges = [] {
      std::array<int, kSimSpeedCompactCells + 1> edges{};
      for (std::size_t i = 1; i < edges.size(); ++i) {
        edges[i] = edges[i - 1] + std::max(5, edges[i - 1] / 40);
      }
      return edges;
    }();
    return kEdges;
  }

  [[nodiscard]] std::size_t CellOf(
    const double units
  )
  {
    const auto& edges = CellEdges();
    const auto after = std::upper_bound(edges.begin(), edges.end(), units, [](const double u, const int edge) {
      return u < edge;
    });
    return static_cast<std::size_t>(std::max<std::ptrdiff_t>(after - edges.begin(), 1) - 1);
  }

  // ---- medians

  /**
   * The last 24 values' median, the element at count / 2 when sorted.
   */
  class SortedWindow
  {
  public:
    double Add(
      const double value
    )
    {
      if (mCount == kMedianBeats) {
        const double old = mOrder[mNext];
        std::size_t i = 0;
        while (mSorted[i] < old) {
          ++i;
        }
        for (; i + 1 < mCount; ++i) {
          mSorted[i] = mSorted[i + 1];
        }
        --mCount;
      }
      mOrder[mNext] = value;
      mNext = (mNext + 1) % kMedianBeats;
      std::size_t i = mCount;
      for (; i > 0 && mSorted[i - 1] > value; --i) {
        mSorted[i] = mSorted[i - 1];
      }
      mSorted[i] = value;
      ++mCount;
      return mSorted[mCount / 2];
    }

  private:
    std::array<double, kMedianBeats> mOrder{};
    std::array<double, kMedianBeats> mSorted{};
    std::size_t mCount = 0;
    std::size_t mNext = 0;
  };

  /**
   * Per beat from the 100th on, the lowest of the last 100 values; 0 before.
   */
  [[nodiscard]] std::vector<double> Held(
    const std::vector<double>& values
  )
  {
    std::vector<double> held(values.size(), 0.0);
    std::vector<std::size_t> candidates;
    std::size_t head = 0;
    for (std::size_t t = 0; t < values.size(); ++t) {
      while (candidates.size() > head && values[candidates.back()] >= values[t]) {
        candidates.pop_back();
      }
      candidates.push_back(t);
      if (candidates[head] + kHeldBeats <= t) {
        ++head;
      }
      if (t + 1 >= kHeldBeats) {
        held[t] = values[candidates[head]];
      }
    }
    return held;
  }

  // ---- bytes

  [[nodiscard]] std::uint32_t Crc(
    const char* bytes,
    const std::size_t count,
    const bool skipReturns
  )
  {
    static const std::array<std::uint32_t, 256> kTable = [] {
      std::array<std::uint32_t, 256> table{};
      for (std::uint32_t i = 0; i < 256u; ++i) {
        std::uint32_t c = i;
        for (int k = 0; k < 8; ++k) {
          c = (c & 1u) != 0u ? 0xEDB88320u ^ (c >> 1) : c >> 1;
        }
        table[i] = c;
      }
      return table;
    }();
    std::uint32_t crc = ~0u;
    for (std::size_t i = 0; i < count; ++i) {
      if (!skipReturns || bytes[i] != '\r') {
        crc = kTable[(crc ^ static_cast<unsigned char>(bytes[i])) & 0xFFu] ^ (crc >> 8);
      }
    }
    return ~crc;
  }

  /**
   * Little-endian numbers, whatever the PC's own order.
   */
  class ByteWriter
  {
  public:
    template <class T>
    void Put(
      const T value
    )
    {
      using U = std::conditional_t<sizeof(T) == 8, std::uint64_t, std::uint32_t>;
      U bits = 0;
      if constexpr (std::is_floating_point_v<T>) {
        bits = std::bit_cast<U>(value);
      } else {
        bits = static_cast<U>(value);
      }
      for (std::size_t i = 0; i < sizeof(T); ++i) {
        mBytes.push_back(static_cast<char>((bits >> (8 * i)) & 0xFFu));
      }
    }
    void Text(
      const std::string& text
    )
    {
      Put(static_cast<std::uint8_t>(text.size()));
      mBytes += text;
    }
    std::string mBytes;
  };

  class ByteReader
  {
  public:
    ByteReader(
      const char* begin,
      const std::size_t count
    )
      : mAt(begin)
      , mLeft(count)
    {}

    /**
     * The next number, or 0 and `mOk` false past the end.
     */
    template <class T>
    [[nodiscard]] T Get()
    {
      using U = std::conditional_t<sizeof(T) == 8, std::uint64_t, std::uint32_t>;
      if (mLeft < sizeof(T)) {
        mOk = false;
        mLeft = 0;
        return T{};
      }
      U bits = 0;
      for (std::size_t i = 0; i < sizeof(T); ++i) {
        bits |= static_cast<U>(static_cast<unsigned char>(mAt[i])) << (8 * i);
      }
      mAt += sizeof(T);
      mLeft -= sizeof(T);
      if constexpr (std::is_floating_point_v<T>) {
        return std::bit_cast<T>(bits);
      } else {
        return static_cast<T>(bits);
      }
    }
    [[nodiscard]] std::string Text()
    {
      const std::size_t size = Get<std::uint8_t>();
      if (mLeft < size) {
        mOk = false;
        mLeft = 0;
        return {};
      }
      std::string text(mAt, size);
      mAt += size;
      mLeft -= size;
      return text;
    }
    [[nodiscard]] std::size_t Left() const
    {
      return mLeft;
    }
    bool mOk = true;

  private:
    const char* mAt;
    std::size_t mLeft;
  };

  // ---- making the file

  [[nodiscard]] std::uint16_t HeapCode(
    const double kb
  )
  {
    return static_cast<std::uint16_t>(std::clamp(std::floor(kb / kHeapStepKb + 0.5), 0.0, 65535.0));
  }

  /**
   * The means of `order`'s beats in groups that end at `ends`.
   */
  void PutGroups(
    ByteWriter& out,
    const std::vector<std::uint32_t>& order,
    const std::vector<std::size_t>& ends,
    const std::vector<double>& regular,
    const std::vector<double>& units,
    const std::vector<double>& heap
  )
  {
    out.Put(static_cast<std::uint8_t>(ends.size()));
    std::size_t begin = 0;
    for (const std::size_t end : ends) {
      double ms = 0.0;
      double u = 0.0;
      double kb = 0.0;
      for (std::size_t i = begin; i < end; ++i) {
        ms += regular[order[i]];
        u += units[order[i]];
        kb += heap[order[i]];
      }
      const double count = static_cast<double>(end - begin);
      out.Put(static_cast<std::uint32_t>(end - begin));
      out.Put(EncodeDown(ms / count));
      out.Put(static_cast<std::uint16_t>(std::floor(u / count + 0.5)));
      out.Put(HeapCode(kb / count));
      begin = end;
    }
  }

  /**
   * One game's bytes; false when it doesn't fit the format.
   */
  [[nodiscard]] bool PutGame(
    ByteWriter& out,
    const SSimSpeedReference& game
  )
  {
    const std::size_t beats = game.ratio.size();
    const auto real = [](const float value) {
      return value >= 0.0f && std::isfinite(value);
    };
    if (
      !std::all_of(game.ratio.begin(), game.ratio.end(), real) ||
      !std::all_of(game.units.begin(), game.units.end(), real) ||
      !std::all_of(game.heapKb.begin(), game.heapKb.end(), real)
    ) {
      return false;
    }
    const float maxUnits = *std::max_element(game.units.begin(), game.units.end());
    if (
      beats < kHeldBeats || beats > kMaxBeats || !(maxUnits < static_cast<float>(CellEdges().back())) ||
      game.id.size() > 255 || game.players < 0 || game.players > 255
    ) {
      return false;
    }
    std::vector<double> units(beats);
    std::vector<double> heap(beats);
    std::vector<double> regular(beats);
    std::vector<double> low(beats);  // the medians when a collection takes no time
    std::vector<double> high(beats); // and when it takes for ever
    SortedWindow lowWindow;
    SortedWindow highWindow;
    for (std::size_t t = 0; t < beats; ++t) {
      const std::size_t j = std::min(t / static_cast<std::size_t>(game.loadEvery), game.units.size() - 1);
      units[t] = game.units[j];
      heap[t] = game.heapKb[j];
      regular[t] = static_cast<double>(game.ratio[t]) * Typical(units[t]);
      low[t] = lowWindow.Add(regular[t]);
      high[t] = highWindow.Add(game.collected[t] != 0u ? kNoBound : regular[t]);
    }
    const std::vector<double> heldLow = Held(low);
    const std::vector<double> heldHigh = Held(high);

    out.Text(game.id);
    out.Put(static_cast<std::uint8_t>(game.players));
    out.Put(static_cast<std::uint8_t>(game.ai ? 1 : 0));
    out.Put(game.mapSize);
    out.Put(maxUnits);
    out.Put(SIMSPEED_ReferenceRatio(game));
    out.Put(static_cast<std::uint32_t>(beats));
    for (std::size_t begin = 0; begin < beats; begin += kSimSpeedCompactBeats) {
      const std::size_t end = std::min(beats, begin + kSimSpeedCompactBeats);
      const std::size_t reach = begin > kReach ? begin - kReach : 0;
      const auto at = [](const std::vector<double>& v, const std::size_t i) {
        return v.begin() + static_cast<std::ptrdiff_t>(i);
      };
      out.Put(EncodeDown(*std::min_element(at(low, begin), at(low, end))));
      out.Put(EncodeUp(*std::max_element(at(high, begin), at(high, end))));
      out.Put(EncodeDown(*std::max_element(at(heldLow, begin), at(heldLow, end))));
      out.Put(EncodeUp(*std::max_element(at(heldHigh, begin), at(heldHigh, end))));
      const double count = static_cast<double>(end - begin);
      out.Put(EncodeDown(std::accumulate(at(regular, begin), at(regular, end), 0.0) / count));
      out.Put(HeapCode(std::accumulate(at(heap, begin), at(heap, end), 0.0) / count));
      out.Put(static_cast<std::uint8_t>(CellOf(*std::min_element(at(units, reach), at(units, end)))));
      out.Put(static_cast<std::uint8_t>(CellOf(*std::max_element(at(units, reach), at(units, end)))));
    }

    std::vector<std::uint32_t> plain;
    std::vector<std::uint32_t> collected;
    for (std::size_t t = 0; t < beats; ++t) {
      (game.collected[t] != 0u ? collected : plain).push_back(static_cast<std::uint32_t>(t));
    }
    const auto slower = [&regular](const std::uint32_t a, const std::uint32_t b) {
      return regular[a] != regular[b] ? regular[a] > regular[b] : a < b;
    };
    std::sort(plain.begin(), plain.end(), slower);
    std::sort(collected.begin(), collected.end(), slower);
    std::vector<std::size_t> ends; // of twice the size each, as the slowest beats differ most
    const std::size_t kept = std::min(plain.size(), std::max<std::size_t>(1, beats / kSlowestShare));
    for (std::size_t i = 1; i <= kSlowestGroups; ++i) {
      const double part = static_cast<double>(i) / static_cast<double>(kSlowestGroups);
      const std::size_t end =
        i == kSlowestGroups ? kept : static_cast<std::size_t>(std::pow(static_cast<double>(kept), part) + 1.0e-6);
      if (end > (ends.empty() ? 0 : ends.back())) {
        ends.push_back(end);
      }
    }
    PutGroups(out, plain, ends, regular, units, heap);
    ends.clear();
    for (std::size_t i = 1; i <= kCollectionGroups; ++i) {
      const std::size_t end = collected.size() * i / kCollectionGroups;
      if (end > (ends.empty() ? 0 : ends.back())) {
        ends.push_back(end);
      }
    }
    PutGroups(out, collected, ends, regular, units, heap);
    return true;
  }

  // ---- reading it

  [[nodiscard]] bool GetGroups(
    ByteReader& in,
    const std::size_t atMost,
    const std::uint32_t beats,
    const double maxUnits,
    std::vector<SSimSpeedBeatGroup>& out
  )
  {
    const std::size_t count = in.Get<std::uint8_t>();
    if (count > atMost) {
      return false;
    }
    std::uint64_t sum = 0;
    for (std::size_t i = 0; i < count; ++i) {
      SSimSpeedBeatGroup group;
      group.beats = in.Get<std::uint32_t>();
      const std::uint16_t code = in.Get<std::uint16_t>();
      group.ms = Decode(code);
      group.units = in.Get<std::uint16_t>();
      group.heapKb = in.Get<std::uint16_t>() * kHeapStepKb;
      sum += group.beats;
      if (
        !in.mOk || group.beats == 0u || sum > beats || code == kEndlessCode ||
        group.units > std::floor(maxUnits + 0.5) || (!out.empty() && group.ms > out.back().ms * kOneStep)
      ) {
        return false;
      }
      out.push_back(group);
    }
    return true;
  }

  [[nodiscard]] std::size_t BeatsIn(
    const std::vector<SSimSpeedBeatGroup>& groups
  )
  {
    return std::accumulate(
      groups.begin(), groups.end(), std::size_t{0}, [](const std::size_t sum, const SSimSpeedBeatGroup& group) {
      return sum + group.beats;
    }
    );
  }

  /**
   * Whether the numbers can be one game's: what follows from how PutGame makes them.
   */
  [[nodiscard]] bool Consistent(
    const SSimSpeedCompactGame& game
  )
  {
    const std::size_t collected = BeatsIn(game.collections);
    const std::size_t plain = game.beats - std::min<std::size_t>(collected, game.beats);
    if (
      plain == 0 || BeatsIn(game.slowest) != std::min(plain, std::max<std::size_t>(1, game.beats / kSlowestShare)) ||
      (game.playedRatio != 0.0 && !(game.playedRatio >= 1.0 / kMostRatio && game.playedRatio <= kMostRatio))
    ) {
      return false;
    }
    const std::size_t lastCell = CellOf(game.maxUnits);
    for (std::size_t k = 0; k < game.stretches.size(); ++k) {
      const SSimSpeedStretch& s = game.stretches[k];
      // A held time is the lowest median of 100 beats, one of them in this stretch and the rest in it or the one
      // before.
      const double least = k == 0 ? s.medianLow : std::min(game.stretches[k - 1].medianLow, s.medianLow);
      if (
        s.lastCell > lastCell || s.heldLow < least || (k == 0 && s.heldLow != least) || s.heldLow > s.medianHigh ||
        s.heldHigh > s.medianHigh || (collected == 0 && s.medianHigh == kNoBound)
      ) {
        return false;
      }
    }
    return true;
  }

  [[nodiscard]] bool GetGame(
    ByteReader& in,
    SSimSpeedReference& head,
    SSimSpeedCompactGame& game
  )
  {
    head.id = in.Text();
    head.players = in.Get<std::uint8_t>();
    const std::uint8_t ai = in.Get<std::uint8_t>();
    head.ai = ai != 0u;
    head.mapSize = in.Get<double>();
    game.maxUnits = in.Get<float>();
    game.playedRatio = in.Get<double>();
    game.beats = in.Get<std::uint32_t>();
    const std::size_t stretches =
      (static_cast<std::size_t>(game.beats) + kSimSpeedCompactBeats - 1) / kSimSpeedCompactBeats;
    constexpr std::size_t kStretchBytes = 14;
    if (
      !in.mOk || ai > 1u || !(head.mapSize >= 0.0 && head.mapSize <= 1.0e6) ||
      !(game.maxUnits >= 0.0 && game.maxUnits < CellEdges().back()) ||
      !(game.playedRatio >= 0.0 && game.playedRatio <= 1.0e6) || game.beats < kHeldBeats || game.beats > kMaxBeats ||
      in.Left() / kStretchBytes < stretches
    ) {
      return false;
    }
    game.stretches.reserve(stretches);
    for (std::size_t k = 0; k < stretches; ++k) {
      SSimSpeedStretch s;
      s.medianLow = Decode(in.Get<std::uint16_t>());
      s.medianHigh = Decode(in.Get<std::uint16_t>());
      s.heldLow = Decode(in.Get<std::uint16_t>());
      s.heldHigh = Decode(in.Get<std::uint16_t>());
      s.mean = Decode(in.Get<std::uint16_t>());
      s.heapKb = in.Get<std::uint16_t>() * kHeapStepKb;
      s.firstCell = in.Get<std::uint8_t>();
      s.lastCell = in.Get<std::uint8_t>();
      if (
        s.medianLow > s.medianHigh || s.heldLow > s.heldHigh || s.medianLow == kNoBound || s.heldLow == kNoBound ||
        s.mean == kNoBound || s.firstCell > s.lastCell || s.lastCell >= kSimSpeedCompactCells
      ) {
        return false;
      }
      game.stretches.push_back(s);
    }
    return GetGroups(in, kSlowestGroups, game.beats, game.maxUnits, game.slowest) &&
      GetGroups(in, kCollectionGroups, game.beats, game.maxUnits, game.collections) && Consistent(game);
  }

  // ---- asking it

  /**
   * A PC's curve and, for each range of units, the lowest and highest ratio of it to the typical curve.
   */
  struct SPc
  {
    explicit SPc(
      const SProbeCurve& probe
    )
      : curve(probe)
    {
      std::vector<double> bends = curve.Knots();
      for (const auto& point : kTypical) {
        bends.push_back(point.first);
      }
      std::sort(bends.begin(), bends.end());
      const auto& edges = CellEdges();
      std::size_t next = 0;
      double before = Ratio(edges[0]);
      for (std::size_t c = 0; c < kSimSpeedCompactCells; ++c) {
        // Between two bends the ratio of two straight lines only rises or only falls.
        const double after = Ratio(edges[c + 1]);
        low[c] = std::min(before, after);
        high[c] = std::max(before, after);
        for (; next < bends.size() && bends[next] <= edges[c + 1]; ++next) {
          if (bends[next] >= edges[c]) {
            const double ratio = Ratio(bends[next]);
            low[c] = std::min(low[c], ratio);
            high[c] = std::max(high[c], ratio);
          }
        }
        before = after;
      }
    }

    [[nodiscard]] double Ratio(
      const double units
    ) const
    {
      return curve(units) / Typical(units);
    }

    SimSpeedCurve curve;
    std::array<double, kSimSpeedCompactCells> low{};
    std::array<double, kSimSpeedCompactCells> high{};
  };

  /**
   * Whether `a` takes at least as long as `b` on every beat of any game, as the exact calculation rounds them.
   */
  [[nodiscard]] bool SlowerThroughout(
    const SPc& a,
    const SPc& b
  )
  {
    const auto [gcA, perByteA] = a.curve.CollectionLine();
    const auto [gcB, perByteB] = b.curve.CollectionLine();
    if (gcA < gcB || perByteA < perByteB) {
      return false;
    }
    if (a.curve.SamePieces(b.curve)) {
      return true;
    }
    // Between two bends each is a straight line, so the order at the ends holds between them; the margin is for lines
    // so near each other that rounding could put them the other way round on some beat.
    std::vector<double> units = a.curve.Knots();
    units.insert(units.end(), b.curve.Knots().begin(), b.curve.Knots().end());
    units.push_back(0.0);
    units.push_back(CellEdges().back());
    return std::all_of(units.begin(), units.end(), [&](const double u) {
      return a.curve(u) * (1.0 - kSlack) >= b.curve(u) * (1.0 + kSlack);
    });
  }

  /**
   * The dispatch time at which the speed falls below `speed`.
   */
  [[nodiscard]] double LimitOf(
    const int speed
  )
  {
    static const std::array<double, kSimSpeedMaxSpeed - kSimSpeedMinSpeed + 1> kLimits = [] {
      std::array<double, kSimSpeedMaxSpeed - kSimSpeedMinSpeed + 1> limits{};
      for (std::size_t i = 0; i < limits.size(); ++i) {
        limits[i] = 100.0 * std::pow(10.0, -(static_cast<int>(i) + kSimSpeedMinSpeed) / 10.0);
      }
      return limits;
    }();
    return kLimits[static_cast<std::size_t>(speed - kSimSpeedMinSpeed)];
  }

  /**
   * The game's speed when it asks for `requested` and the slowest median is `ms`, by the limits alone.
   */
  [[nodiscard]] int SpeedByLimit(
    const double ms,
    const int requested
  )
  {
    int high = std::clamp(requested, kSimSpeedMinSpeed, kSimSpeedMaxSpeed);
    if (ms <= LimitOf(high)) {
      return high;
    }
    int low = kSimSpeedMinSpeed; // the speed is at least low and below high
    while (high - low > 1) {
      const int middle = (low + high) / 2;
      (ms <= LimitOf(middle) ? low : high) = middle;
    }
    return low;
  }

  /**
   * The same with the engine's own rule where rounding could matter.
   */
  [[nodiscard]] int ExactSpeed(
    const double ms,
    const int requested
  )
  {
    const int fast = SpeedByLimit(ms * (1.0 + kSlack), requested);
    return fast == SpeedByLimit(ms * (1.0 - kSlack), requested) ? fast
                                                                : SIMSPEED_GameSpeed(requested, SIMSPEED_SpeedOf(ms));
  }

  /**
   * A stretch's speeds, worked out from the original beats.
   */
  struct SExactStretch
  {
    bool done = false;
    std::array<std::uint8_t, kSimSpeedMaxSpeed - kSimSpeedMinSpeed + 1> beatsAt{}; // beats at each speed
    int lowestHeld = std::numeric_limits<int>::max();                              // of windows that end in it
    std::ptrdiff_t slowSince = -1; // the first beat with 100 beats below +0 behind it
  };

  /**
   * One reference game on one PC, or on all PCs of a lobby.
   */
  class Answer
  {
  public:
    Answer(
      const SSimSpeedCompactGame& game,
      const std::vector<const SPc*>& pcs
    )
      : mGame(game)
      , mPcs(pcs)
      , mLow(game.stretches.size())
      , mHigh(game.stretches.size())
    {
      for (std::size_t k = 0; k < game.stretches.size(); ++k) {
        double low = 0.0;
        double high = 0.0;
        for (const SPc* const pc : pcs) {
          const auto [least, most] = RatiosIn(*pc, k);
          // The slowest PC's median is at least each PC's, and at most what the highest ratio of any gives.
          low = std::max(low, least);
          high = std::max(high, most);
        }
        mLow[k] = low * (1.0 - kSlack);
        mHigh[k] = high * (1.0 + kSlack);
      }
    }

    [[nodiscard]] SSimSpeedHeldRange HeldRange() const
    {
      SSimSpeedHeldRange range;
      for (std::size_t k = 0; k < mLow.size(); ++k) {
        range.low = std::max(range.low, mGame.stretches[k].heldLow * mLow[k]);
        range.high = std::max(range.high, Times(mGame.stretches[k].heldHigh, mHigh[k]));
      }
      return range;
    }

    [[nodiscard]] SSimSpeedGameOutcome Work(
      const SSimSpeedGame& ask,
      SimSpeedOriginals& originals,
      const std::size_t index
    )
    {
      mAsk = &ask;
      mOriginals = &originals;
      mIndex = index;
      SSimSpeedGameOutcome out;
      out.minutes = static_cast<double>(mGame.beats) / 600.0;
      out.lowest = LowestHeld();
      if (out.lowest < 0) {
        out.slowMinute = SlowMinute();
        out.below = Below();
      }
      out.speed = MiddleSpeed();
      Estimate(out);
      return out;
    }

    std::size_t mRefined = 0;

  private:
    /**
     * A time that no bound stays without one, also on a PC that takes no time.
     */
    [[nodiscard]] static double Times(
      const double ms,
      const double ratio
    )
    {
      return ms == kNoBound ? kNoBound : ms * ratio;
    }

    [[nodiscard]] int SpeedAt(
      const double ms
    ) const
    {
      return SpeedByLimit(ms, mAsk->requested);
    }

    [[nodiscard]] std::size_t BeatsOf(
      const std::size_t k
    ) const
    {
      return std::min<std::size_t>(mGame.beats - k * kSimSpeedCompactBeats, kSimSpeedCompactBeats);
    }

    /**
     * A PC's lowest and highest ratio to the typical curve at the units of stretch `k` and the beats before it.
     */
    [[nodiscard]] std::pair<double, double> RatiosIn(
      const SPc& pc,
      const std::size_t k
    ) const
    {
      const SSimSpeedStretch& s = mGame.stretches[k];
      const auto low = pc.low.begin();
      const auto high = pc.high.begin();
      return {
        *std::min_element(low + s.firstCell, low + s.lastCell + 1),
        *std::max_element(high + s.firstCell, high + s.lastCell + 1)
      };
    }

    /**
     * The PC whose lowest ratio is highest there.
     */
    [[nodiscard]] const SPc* SlowestIn(
      const std::size_t k
    ) const
    {
      return *std::max_element(mPcs.begin(), mPcs.end(), [&](const SPc* const a, const SPc* const b) {
        return RatiosIn(*a, k).first < RatiosIn(*b, k).first;
      });
    }

    /**
     * Whether `pc` takes no longer than `than` on any beat of the stretch and of those before it that count.
     */
    [[nodiscard]] bool NeverSlower(
      const SPc& pc,
      const SPc& than,
      const std::size_t k,
      const double leastHeap,
      const double mostHeap
    ) const
    {
      const auto [base, perByte] = pc.curve.CollectionLine();
      const auto [thanBase, thanPerByte] = than.curve.CollectionLine();
      if (RatiosIn(pc, k).second * (1.0 + kSlack) > RatiosIn(than, k).first * (1.0 - kSlack)) {
        return false;
      }
      if (base <= thanBase && perByte <= thanPerByte) {
        return true;
      }
      // A line's fixed part can be below 0, so its rounding is a share of its parts, not of their sum.
      const double margin =
        kSlack * (std::abs(base) + std::abs(thanBase) + (std::abs(perByte) + std::abs(thanPerByte)) * mostHeap);
      return base + perByte * leastHeap + margin <= thanBase + thanPerByte * leastHeap &&
        base + perByte * mostHeap + margin <= thanBase + thanPerByte * mostHeap;
    }

    /**
     * Stretch `k` from the original beats, as SIMSPEED_Predict works them out.
     */
    const SExactStretch& Exact(
      const std::size_t k
    )
    {
      if (mExact.empty()) {
        mExact.resize(mGame.stretches.size());
      }
      SExactStretch& out = mExact[k];
      if (out.done) {
        return out;
      }
      out.done = true;
      ++mRefined;
      const SSimSpeedReference& game = mOriginals->Game(mIndex);
      const std::size_t begin = k * kSimSpeedCompactBeats;
      const std::size_t end = begin + BeatsOf(k);
      const std::size_t from = begin > kReach ? begin - kReach : 0;               // where the medians start to fill
      const std::size_t first = begin >= kHeldBeats ? begin - kHeldBeats + 1 : 0; // the first beat of a held window
      std::array<double, kSimSpeedCompactBeats + kHeldBeats> medians{};           // from `first`
      const SPc* const slowest = SlowestIn(k);
      const auto heapOf = [&game](const std::size_t t) {
        const std::size_t j = std::min(t / static_cast<std::size_t>(game.loadEvery), game.units.size() - 1);
        return static_cast<double>(game.heapKb[j]) * 1024.0;
      };
      double leastHeap = heapOf(from);
      double mostHeap = leastHeap;
      for (std::size_t t = from; t < end; ++t) {
        leastHeap = std::min(leastHeap, heapOf(t));
        mostHeap = std::max(mostHeap, heapOf(t));
      }
      for (const SPc* const pc : mPcs) {
        if (pc != slowest && NeverSlower(*pc, *slowest, k, leastHeap, mostHeap)) {
          continue;
        }
        SortedWindow window;
        std::size_t sample = std::numeric_limits<std::size_t>::max();
        double regular = 0.0;
        double collection = 0.0;
        for (std::size_t t = from; t < end; ++t) {
          const std::size_t j = std::min(t / static_cast<std::size_t>(game.loadEvery), game.units.size() - 1);
          if (j != sample) {
            sample = j;
            regular = pc->curve(game.units[j]);
            collection = pc->curve.Collection(static_cast<double>(game.heapKb[j]) * 1024.0);
          }
          double ms = static_cast<double>(game.ratio[t]) * regular;
          if (game.collected[t] != 0u) {
            ms += collection;
          }
          const double median = window.Add(ms);
          if (t >= first) {
            medians[t - first] = std::max(medians[t - first], median);
          }
        }
      }
      const double leastMedian = mGame.stretches[k].medianLow * mLow[k];
      const double mostMedian = Times(mGame.stretches[k].medianHigh, mHigh[k]);
      std::array<int, kSimSpeedCompactBeats + kHeldBeats> speeds{};
      std::size_t slowFor = 0;
      std::vector<std::size_t> candidates; // for the highest speed of the last 100 beats
      candidates.reserve(speeds.size());
      std::size_t head = 0;
      for (std::size_t t = first; t < end; ++t) {
        const std::size_t i = t - first;
        const int speed = ExactSpeed(medians[i], mAsk->requested);
        speeds[i] = speed;
        slowFor = speed < 0 ? slowFor + 1 : 0;
        while (candidates.size() > head && speeds[candidates.back()] <= speed) {
          candidates.pop_back();
        }
        candidates.push_back(i);
        if (candidates[head] + kHeldBeats <= i) {
          ++head;
        }
        if (t < begin) {
          continue;
        }
        if (medians[i] < leastMedian || medians[i] > mostMedian) {
          throw std::runtime_error("the compact file doesn't hold its reference games");
        }
        ++out.beatsAt[static_cast<std::size_t>(speed - kSimSpeedMinSpeed)];
        if (t + 1 >= kHeldBeats) {
          out.lowestHeld = std::min(out.lowestHeld, speeds[candidates[head]]);
          if (slowFor >= kHeldBeats && out.slowSince < 0) {
            out.slowSince = static_cast<std::ptrdiff_t>(t);
          }
        }
      }
      return out;
    }

    /**
     * SIMSPEED_LowestHeld of the game's speeds.
     */
    [[nodiscard]] int LowestHeld()
    {
      const SSimSpeedHeldRange range = HeldRange();
      int lowest = SpeedAt(range.low); // some stretch holds at least this time, so the speed is this one or lower
      if (SpeedAt(range.high) == lowest) {
        return lowest;
      }
      std::vector<std::pair<double, std::size_t>> open;
      for (std::size_t k = 0; k < mHigh.size(); ++k) {
        const double high = Times(mGame.stretches[k].heldHigh, mHigh[k]);
        if (SpeedAt(high) < lowest) {
          open.push_back({high, k});
        }
      }
      std::sort(open.rbegin(), open.rend());
      for (const auto& [high, k] : open) {
        if (SpeedAt(high) >= lowest) {
          break;
        }
        lowest = std::min(lowest, Exact(k).lowestHeld);
      }
      return lowest;
    }

    /**
     * When the speed first stays below +0 for 100 beats; the game has such a time.
     */
    [[nodiscard]] double SlowMinute()
    {
      for (std::size_t k = 0; k < mHigh.size(); ++k) {
        const SSimSpeedStretch& s = mGame.stretches[k];
        if ((k + 1) * kSimSpeedCompactBeats < kHeldBeats || SpeedAt(Times(s.heldHigh, mHigh[k])) >= 0) {
          continue;
        }
        if (const std::ptrdiff_t at = Exact(k).slowSince; at >= 0) {
          return static_cast<double>(at + 1 - kSimSpeedSlowBeats) / 600.0;
        }
      }
      return -1.0;
    }

    /**
     * The share of beats below +0.
     */
    [[nodiscard]] double Below()
    {
      std::size_t below = 0;
      for (std::size_t k = 0; k < mHigh.size(); ++k) {
        const SSimSpeedStretch& s = mGame.stretches[k];
        if (SpeedAt(Times(s.medianHigh, mHigh[k])) >= 0) {
          continue;
        }
        if (SpeedAt(s.medianLow * mLow[k]) < 0) {
          below += BeatsOf(k);
          continue;
        }
        const SExactStretch& exact = Exact(k);
        for (int speed = kSimSpeedMinSpeed; speed < 0; ++speed) {
          below += exact.beatsAt[static_cast<std::size_t>(speed - kSimSpeedMinSpeed)];
        }
      }
      return static_cast<double>(below) / static_cast<double>(mGame.beats);
    }

    /**
     * The lower median of the game's speeds.
     */
    [[nodiscard]] int MiddleSpeed()
    {
      constexpr std::size_t kSpeeds = kSimSpeedMaxSpeed - kSimSpeedMinSpeed + 1;
      // Beats that may be at a speed or below, and beats that are.
      std::array<std::size_t, kSpeeds> may{};
      std::array<std::size_t, kSpeeds> are{};
      struct SOpen
      {
        std::size_t stretch;
        std::size_t least; // the lowest and highest speed its beats can have
        std::size_t most;
      };
      std::vector<SOpen> open;
      for (std::size_t k = 0; k < mHigh.size(); ++k) {
        const SSimSpeedStretch& s = mGame.stretches[k];
        const int least = SpeedAt(Times(s.medianHigh, mHigh[k]));
        const int most = least >= mAsk->requested ? least : SpeedAt(s.medianLow * mLow[k]);
        const std::size_t a = static_cast<std::size_t>(least - kSimSpeedMinSpeed);
        const std::size_t b = static_cast<std::size_t>(most - kSimSpeedMinSpeed);
        may[a] += BeatsOf(k);
        are[b] += BeatsOf(k);
        if (a != b) {
          open.push_back({k, a, b});
        }
      }
      const std::size_t middle = (static_cast<std::size_t>(mGame.beats) - 1) / 2;
      const auto speedOf = [middle](const std::array<std::size_t, kSpeeds>& beats) {
        std::size_t seen = 0;
        for (std::size_t i = 0; i < beats.size(); ++i) {
          seen += beats[i];
          if (seen > middle) {
            return i;
          }
        }
        return beats.size() - 1;
      };
      for (;;) {
        const std::size_t least = speedOf(may);
        const std::size_t most = speedOf(are);
        if (least == most) {
          return static_cast<int>(least) + kSimSpeedMinSpeed;
        }
        const auto next = std::find_if(open.rbegin(), open.rend(), [&](const SOpen& o) {
          return o.least < most && o.most > least;
        });
        if (next == open.rend()) {
          // Can't be: with every stretch between the two known, the two counts agree there.
          return static_cast<int>(least) + kSimSpeedMinSpeed;
        }
        const SOpen o = *next;
        *next = open.back();
        open.pop_back();
        may[o.least] -= BeatsOf(o.stretch);
        are[o.most] -= BeatsOf(o.stretch);
        const SExactStretch& exact = Exact(o.stretch);
        for (std::size_t i = 0; i < kSpeeds; ++i) {
          may[i] += exact.beatsAt[i];
          are[i] += exact.beatsAt[i];
        }
      }
    }

    /**
     * The longest collection of the PCs at a heap of `kb`.
     */
    [[nodiscard]] double Collection(
      const double kb
    ) const
    {
      double most = 0.0;
      for (const SPc* const pc : mPcs) {
        most = std::max(most, pc->curve.Collection(kb * 1024.0));
      }
      return most;
    }

    [[nodiscard]] double Ratio(
      const double units
    ) const
    {
      double most = 0.0;
      for (const SPc* const pc : mPcs) {
        most = std::max(most, pc->Ratio(units));
      }
      return most;
    }

    /**
     * The two figures that are estimates: the p99 beat, and game time per real time.
     */
    void Estimate(
      SSimSpeedGameOutcome& out
    ) const
    {
      std::vector<std::pair<double, double>> slowest; // time, beats
      std::size_t collected = 0;
      for (const SSimSpeedBeatGroup& g : mGame.slowest) {
        slowest.push_back({g.ms * Ratio(g.units), static_cast<double>(g.beats)});
      }
      for (const SSimSpeedBeatGroup& g : mGame.collections) {
        slowest.push_back({g.ms * Ratio(g.units) + Collection(g.heapKb), static_cast<double>(g.beats)});
        collected += g.beats;
      }
      std::sort(slowest.rbegin(), slowest.rend());
      const double wanted = 0.01 * mGame.beats;
      double before = 0.0;
      out.p99 = slowest.back().first;
      for (std::size_t i = 0; i < slowest.size(); ++i) {
        // Each group's time stands at the middle of its beats, and between two groups the time falls evenly.
        const double at = before + 0.5 * slowest[i].second;
        if (at >= wanted) {
          out.p99 = slowest[i].first;
          if (i > 0) {
            const double last = before - 0.5 * slowest[i - 1].second;
            out.p99 += (slowest[i - 1].first - slowest[i].first) * (at - wanted) / (at - last);
          }
          break;
        }
        before += slowest[i].second;
      }

      // The game's clock, a piece of beats at a time: a piece starts at most the network's lag ahead of its display,
      // and one that ends after its display delays all that follows.
      const double pieces = std::max(1.0, static_cast<double>(collected));
      const double beatsApart = collected == 0 ? kNoBound : mGame.beats / pieces;
      double due = 0.0;
      double finished = 0.0;
      double untilCollection = beatsApart;
      for (std::size_t k = 0; k < mHigh.size(); ++k) {
        const SSimSpeedStretch& s = mGame.stretches[k];
        const double ratio = 0.5 * (mLow[k] + mHigh[k]);
        const double low = s.medianLow * mLow[k];
        const double high = Times(s.medianHigh, mHigh[k]);
        const double median = high < 4.0 * low ? std::sqrt(low * high) : s.mean * ratio;
        const double tick = LimitOf(SpeedAt(median));
        double left = static_cast<double>(BeatsOf(k));
        while (left > 0.0) {
          const double beats = std::min(left, untilCollection);
          left -= beats;
          untilCollection -= beats;
          double work = beats * s.mean * ratio;
          if (untilCollection <= 0.0) {
            work += Collection(s.heapKb);
            untilCollection = beatsApart;
          }
          finished = std::max(finished, due - mAsk->lagMs) + work;
          due = std::max(due + beats * tick, finished);
        }
      }
      out.throughput = due > 0.0 ? 100.0 * mGame.beats / due : 1.0;
    }

    const SSimSpeedCompactGame& mGame;
    const std::vector<const SPc*>& mPcs;
    std::vector<double> mLow; // per stretch: the ratio to the typical curve, at least and at most
    std::vector<double> mHigh;
    std::vector<SExactStretch> mExact;
    const SSimSpeedGame* mAsk = nullptr;
    SimSpeedOriginals* mOriginals = nullptr;
    std::size_t mIndex = 0;
  };

  [[nodiscard]] bool SameButEstimates(
    const SSimSpeedPrediction& a,
    const SSimSpeedPrediction& b
  )
  {
    return a.speed == b.speed && a.share == b.share && a.fromMinute == b.fromMinute && a.toMinute == b.toMinute &&
      a.lowest == b.lowest && a.belowShare == b.belowShare && a.slowAt == b.slowAt && a.beyond == b.beyond;
  }

  [[nodiscard]] bool SameButEstimates(
    const SSimSpeedGamePrediction& a,
    const SSimSpeedGamePrediction& b
  )
  {
    return a.games == b.games && SameButEstimates(a.game, b.game) &&
      std::equal(
             a.players.begin(),
             a.players.end(),
             b.players.begin(),
             b.players.end(),
             [](const SSimSpeedPrediction& x, const SSimSpeedPrediction& y) {
      return SameButEstimates(x, y);
    }
      );
  }

  [[nodiscard]] bool Usable(
    const SProbeCurve* const curve
  )
  {
    return curve != nullptr && curve->steps.size() >= 2;
  }
} // namespace

std::uint32_t scfa::headless::SIMSPEED_SourceSum(
  const std::string& text
)
{
  return Crc(text.data(), text.size(), true);
}

std::string scfa::headless::SIMSPEED_MakeCompact(
  const std::string& referenceText
)
{
  std::vector<SSimSpeedReference> games;
  if (!SIMSPEED_ParseReferences(referenceText, games) || games.size() > 65535) {
    return {};
  }
  ByteWriter body;
  body.Put(SIMSPEED_SourceSum(referenceText));
  body.Put(static_cast<std::uint16_t>(games.size()));
  for (const SSimSpeedReference& game : games) {
    if (!PutGame(body, game)) {
      return {};
    }
  }
  ByteWriter file;
  file.mBytes.assign(kMagic, sizeof(kMagic));
  file.Put(kSimSpeedCompactVersion);
  file.Put(Crc(body.mBytes.data(), body.mBytes.size(), false));
  file.mBytes += body.mBytes;
  SSimSpeedCompact read;
  return SIMSPEED_ReadCompact(file.mBytes, read) ? file.mBytes : std::string{};
}

bool scfa::headless::SIMSPEED_ReadCompact(
  const std::string& bytes,
  SSimSpeedCompact& out
)
{
  if (
    bytes.size() < kHeaderBytes || bytes.size() > kMaxFileBytes ||
    std::memcmp(bytes.data(), kMagic, sizeof(kMagic)) != 0
  ) {
    return false;
  }
  ByteReader in(bytes.data() + sizeof(kMagic), bytes.size() - sizeof(kMagic));
  if (
    in.Get<std::uint32_t>() != kSimSpeedCompactVersion ||
    in.Get<std::uint32_t>() != Crc(bytes.data() + kHeaderBytes, bytes.size() - kHeaderBytes, false)
  ) {
    return false;
  }
  SSimSpeedCompact compact;
  compact.source = in.Get<std::uint32_t>();
  const std::size_t games = in.Get<std::uint16_t>();
  for (std::size_t i = 0; i < games; ++i) {
    SSimSpeedReference head;
    SSimSpeedCompactGame game;
    if (!GetGame(in, head, game)) {
      return false;
    }
    compact.heads.push_back(std::move(head));
    compact.games.push_back(std::move(game));
  }
  if (games == 0 || !in.mOk || in.Left() != 0) {
    return false;
  }
  out = std::move(compact);
  return true;
}

scfa::headless::SimSpeedOriginals::SimSpeedOriginals(
  std::string text
)
  : mText(std::move(text))
{
  for (std::size_t at = mText.find("\nreplay "); at != std::string::npos;) {
    const std::size_t next = mText.find("\nreplay ", at + 1);
    mSpans.push_back({at + 1, (next == std::string::npos ? mText.size() : next + 1) - (at + 1)});
    at = next;
  }
  mGames.resize(mSpans.size());
}

const scfa::headless::SSimSpeedReference& scfa::headless::SimSpeedOriginals::Game(
  const std::size_t index
)
{
  if (index >= mGames.size()) {
    throw std::runtime_error("a reference game is missing");
  }
  SSimSpeedReference& game = mGames[index];
  if (game.ratio.empty()) {
    std::vector<SSimSpeedReference> one;
    const auto [begin, count] = mSpans[index];
    if (!SIMSPEED_ParseReferences("scfa-simspeed-reference 1\n" + mText.substr(begin, count), one) || one.size() != 1) {
      throw std::runtime_error("a reference game can't be read");
    }
    game = std::move(one.front());
  }
  return game;
}

bool scfa::headless::SimSpeedOriginals::SameGames(
  const SSimSpeedCompact& compact
) const
{
  if (compact.games.size() != mSpans.size()) {
    return false;
  }
  for (std::size_t i = 0; i < mSpans.size(); ++i) {
    std::istringstream line(mText.substr(mSpans[i].first, mText.find('\n', mSpans[i].first) - mSpans[i].first));
    std::string key;
    std::string id;
    int players = 0;
    int ai = 0;
    std::string mapSize; // read as the reference file's reader does
    int unitCap = 0;
    int loadEvery = 0;
    std::uint32_t beats = 0;
    const SSimSpeedReference& head = compact.heads[i];
    if (
      !(line >> key >> id >> players >> ai >> mapSize >> unitCap >> loadEvery >> beats) || head.id != id ||
      head.players != players || head.ai != (ai == 1) || head.mapSize != std::strtod(mapSize.c_str(), nullptr) ||
      compact.games[i].beats != beats
    ) {
      return false;
    }
  }
  return true;
}

scfa::headless::SSimSpeedHeldRange scfa::headless::SIMSPEED_HeldRange(
  const SSimSpeedCompactGame& game,
  const std::vector<const SProbeCurve*>& curves
)
{
  std::vector<SPc> pcs;
  for (const SProbeCurve* const curve : curves) {
    if (Usable(curve)) {
      pcs.emplace_back(*curve);
    }
  }
  std::vector<const SPc*> all;
  for (const SPc& pc : pcs) {
    all.push_back(&pc);
  }
  return Answer(game, all).HeldRange();
}

scfa::headless::SSimSpeedGamePrediction scfa::headless::SIMSPEED_PredictCompact(
  const SSimSpeedCompact& compact,
  SimSpeedOriginals& originals,
  const std::vector<const SProbeCurve*>& curves,
  const SSimSpeedGame& game,
  const std::size_t referenceCount,
  SSimSpeedCompactWork* const work
)
{
  SSimSpeedGamePrediction out;
  out.players.resize(curves.size());
  const std::vector<SSimSpeedPick> picked = SIMSPEED_Pick(compact.heads, game, referenceCount);
  out.references = std::min(referenceCount, compact.heads.size());
  out.games = picked.size();
  out.estimates = true;
  std::vector<SPc> pcs;
  std::vector<std::size_t> owners; // the curve index of each PC
  for (std::size_t i = 0; i < curves.size(); ++i) {
    if (Usable(curves[i])) {
      pcs.emplace_back(*curves[i]);
      owners.push_back(i);
    }
  }
  if (pcs.empty()) {
    out.game = SIMSPEED_Aggregate({}, false);
    return out;
  }
  SSimSpeedCompactWork done;
  const auto predict = [&](const std::vector<const SPc*>& of) {
    std::vector<SSimSpeedGameOutcome> outcomes;
    bool beyond = false;
    for (const auto& [index, weight] : picked) {
      Answer answer(compact.games[index], of);
      outcomes.push_back(answer.Work(game, originals, index));
      outcomes.back().weight = weight;
      ++done.answers;
      done.refined += answer.mRefined > 0 ? 1u : 0u;
      done.stretches += answer.mRefined;
    }
    return SIMSPEED_Aggregate(outcomes, beyond);
  };
  const auto beyond = [&](const SPc& pc) {
    return std::any_of(picked.begin(), picked.end(), [&](const SSimSpeedPick& pick) {
      return compact.games[pick.index].maxUnits > pc.curve.LastMeasured();
    });
  };
  bool gameBeyond = false;
  for (std::size_t m = 0; m < pcs.size(); ++m) {
    SSimSpeedPrediction& player = out.players[owners[m]];
    player = predict({&pcs[m]});
    player.beyond = beyond(pcs[m]);
    gameBeyond = gameBeyond || player.beyond;
  }
  // A PC that another is slower than on every beat changes nothing for the game.
  std::vector<std::size_t> slowest;
  for (std::size_t m = 0; m < pcs.size(); ++m) {
    if (std::none_of(slowest.begin(), slowest.end(), [&](const std::size_t other) {
      return SlowerThroughout(pcs[other], pcs[m]);
    })) {
      std::erase_if(slowest, [&](const std::size_t other) {
        return SlowerThroughout(pcs[m], pcs[other]);
      });
      slowest.push_back(m);
    }
  }
  if (slowest.size() == 1) {
    out.game = out.players[owners[slowest.front()]];
  } else {
    std::vector<const SPc*> of;
    for (const std::size_t m : slowest) {
      of.push_back(&pcs[m]);
    }
    out.game = predict(of);
  }
  out.game.beyond = gameBeyond;
  if (work != nullptr) {
    *work = done;
  }
  return out;
}

scfa::headless::SimSpeedReferences::SimSpeedReferences(
  std::function<std::string()> readOriginal,
  std::function<std::string()> readCompact
)
  : mReadOriginal(std::move(readOriginal))
  , mReadCompact(std::move(readCompact))
{}

const std::vector<scfa::headless::SSimSpeedReference>& scfa::headless::SimSpeedReferences::Original()
{
  const std::lock_guard<std::mutex> lock(mLock);
  if (!mOriginalRead) {
    mOriginalRead = true;
    if (mText.empty()) {
      mText = mOriginals ? mOriginals->Text() : mReadOriginal();
    }
    if (!SIMSPEED_ParseReferences(mText, mOriginal)) {
      mOriginal.clear();
    }
    mText = std::string();
  }
  return mOriginal;
}

const scfa::headless::SSimSpeedCompact* scfa::headless::SimSpeedReferences::Compact(
  const bool wanted
)
{
  if (!wanted) {
    return nullptr;
  }
  const std::lock_guard<std::mutex> lock(mLock);
  if (!mCompactRead) {
    mCompactRead = true;
    mText = mReadOriginal();
    if (const std::string bytes = mReadCompact(); bytes.empty()) {
      mProblem = "the compact file is missing";
    } else if (!SIMSPEED_ReadCompact(bytes, mCompact)) {
      mProblem = "the compact file is damaged or of another version";
    } else if (SIMSPEED_SourceSum(mText) != mCompact.source) {
      mProblem = "the compact file was made from other reference games";
    } else if (mOriginals.emplace(std::move(mText)); !mOriginals->SameGames(mCompact)) {
      mProblem = "the compact file holds other games than the reference file";
      mText = std::string(); // mOriginals has it, for the reference games themselves
    } else {
      mText = std::string();
    }
  }
  return mProblem.empty() ? &mCompact : nullptr;
}

std::string scfa::headless::SimSpeedReferences::CompactProblem() const
{
  const std::lock_guard<std::mutex> lock(mLock);
  return mProblem;
}

std::size_t scfa::headless::SimSpeedReferences::Count(
  const bool compact
)
{
  const SSimSpeedCompact* const form = Compact(compact);
  return form != nullptr ? form->games.size() : Original().size();
}

scfa::headless::SSimSpeedGamePrediction scfa::headless::SimSpeedReferences::Predict(
  const bool compact,
  const std::vector<const SProbeCurve*>& curves,
  const SSimSpeedGame& game,
  SSimSpeedCompactWork* const work
)
{
  if (const SSimSpeedCompact* const form = Compact(compact); form != nullptr) {
    try {
      return SIMSPEED_PredictCompact(*form, *mOriginals, curves, game, 10, work);
    } catch (const std::runtime_error& e) {
      const std::lock_guard<std::mutex> lock(mLock);
      mProblem = e.what();
    }
  }
  return SIMSPEED_Predict(Original(), curves, game);
}

std::optional<scfa::headless::SSimSpeedGamePrediction> scfa::headless::SimSpeedReferences::Exact(
  const SSimSpeedGamePrediction& quick,
  const std::vector<const SProbeCurve*>& curves,
  const SSimSpeedGame& game,
  const std::function<bool()>& stop
)
{
  const auto giveUp = [this](const std::string& why) {
    const std::lock_guard<std::mutex> lock(mLock);
    mProblem = why;
  };
  if (const SSimSpeedCompact* const form = Compact(true); form != nullptr) {
    SSimSpeedPicked picked;
    picked.games = SIMSPEED_Pick(form->heads, game, 10);
    picked.references = std::min<std::size_t>(10, form->heads.size());
    picked.game = [this](const std::size_t index) -> const SSimSpeedReference& {
      return mOriginals->Game(index);
    };
    try {
      std::optional<SSimSpeedGamePrediction> exact = SIMSPEED_PredictPicked(picked, curves, game, stop);
      if (exact && !SameButEstimates(quick, *exact)) {
        giveUp("the compact file answered otherwise than its reference games");
      }
      return exact;
    } catch (const std::runtime_error& e) {
      giveUp(e.what());
    }
  }
  return SIMSPEED_Predict(Original(), curves, game);
}

std::vector<scfa::headless::SSimSpeedWeighted> scfa::headless::SimSpeedReferences::PlayedRatios(
  const bool compact,
  const SSimSpeedGame& game
)
{
  const SSimSpeedCompact* const form = Compact(compact);
  const std::vector<SSimSpeedReference>& games = form != nullptr ? form->heads : Original();
  std::vector<SSimSpeedWeighted> similar;
  for (const auto& [index, weight] : SIMSPEED_Pick(games, game, 10)) {
    const double ratio = form != nullptr ? form->games[index].playedRatio : SIMSPEED_ReferenceRatio(games[index]);
    if (ratio > 0.0) {
      similar.push_back({ratio, weight});
    }
  }
  return similar;
}

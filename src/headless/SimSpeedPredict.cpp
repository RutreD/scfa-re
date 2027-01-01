// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "headless/SimSpeedPredict.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <deque>
#include <limits>
#include <sstream>
#include <utility>

namespace
{
  constexpr int kWindow = 24; // the dispatch times a client's median is taken over
  constexpr int kMinSpeed = scfa::headless::kSimSpeedMinSpeed;
  constexpr int kMaxSpeed = scfa::headless::kSimSpeedMaxSpeed;
  constexpr int kQueueCap = 10;     // finished beats that may wait for the display
  constexpr char kFirstDigit = '$'; // the ratio's two characters per beat: base 90 from '$'
  constexpr int kDigits = 90;
  constexpr double kRatioScale = 200.0; // steps per doubling of the ratio, offset by half the range
  constexpr int kRatioOffset = kDigits * kDigits / 2;
  constexpr double kTieSlack = 1e-9;    // two references this close in distance are equally similar
  constexpr double kWeightSlack = 1e-9; // rounding in sums of weights

  [[nodiscard]] double TickMs(
    const int speed
  )
  {
    return 100.0 * std::pow(10.0, -speed / 10.0);
  }

  /**
   * The last 24 dispatch times and their median, as NetSpeeds keeps them (the element at count / 2 when sorted).
   */
  class Ring
  {
  public:
    void Add(
      const double value
    )
    {
      mOrder.push_back(value);
      mSorted.insert(std::upper_bound(mSorted.begin(), mSorted.end(), value), value);
      if (static_cast<int>(mOrder.size()) > kWindow) {
        const double old = mOrder.front();
        mOrder.pop_front();
        mSorted.erase(std::lower_bound(mSorted.begin(), mSorted.end(), old));
      }
    }
    [[nodiscard]] double Median() const
    {
      return mSorted[mSorted.size() / 2];
    }

  private:
    std::deque<double> mOrder;
    std::vector<double> mSorted;
  };

  /**
   * Pool-adjacent-violators: the nondecreasing sequence closest to `values` in least squares.
   */
  [[nodiscard]] std::vector<double> Isotonic(
    const std::vector<double>& values
  )
  {
    struct SBlock
    {
      double mean;
      double weight;
      int count;
    };
    std::vector<SBlock> blocks;
    for (const double v : values) {
      blocks.push_back({v, 1.0, 1});
      while (blocks.size() > 1 && blocks[blocks.size() - 2].mean > blocks.back().mean) {
        const SBlock b = blocks.back();
        blocks.pop_back();
        SBlock& a = blocks.back();
        a.mean = (a.mean * a.weight + b.mean * b.weight) / (a.weight + b.weight);
        a.weight += b.weight;
        a.count += b.count;
      }
    }
    std::vector<double> out;
    for (const SBlock& b : blocks) {
      out.insert(out.end(), static_cast<std::size_t>(b.count), b.mean);
    }
    return out;
  }

  [[nodiscard]] std::vector<std::string> Words(
    const std::string& line
  )
  {
    std::vector<std::string> out;
    std::istringstream in(line);
    std::string word;
    while (in >> word) {
      out.push_back(word);
    }
    return out;
  }

  [[nodiscard]] bool Numbers(
    const std::string& text,
    std::vector<float>& out
  )
  {
    out.clear();
    const char* p = text.c_str();
    while (*p != '\0') {
      char* end = nullptr;
      const double v = std::strtod(p, &end);
      if (end == p) {
        return false;
      }
      out.push_back(static_cast<float>(v));
      p = end;
      if (*p == ',') {
        ++p;
      } else if (*p != '\0') {
        return false;
      }
    }
    return true;
  }

  using SWeighted = scfa::headless::SSimSpeedWeighted;

  [[nodiscard]] double Median(
    std::vector<SWeighted> values
  )
  {
    return values.empty() ? 0.0 : scfa::headless::SIMSPEED_WeightedQuantile(std::move(values), 0.5);
  }

  /**
   * The lowest value that at least `weight` of the values' weight lies at or below.
   */
  [[nodiscard]] double LowestCarrying(
    std::vector<SWeighted> values,
    const double weight
  )
  {
    std::sort(values.begin(), values.end(), [](const SWeighted& a, const SWeighted& b) {
      return a.value < b.value;
    });
    double sum = 0.0;
    for (const SWeighted& v : values) {
      sum += v.weight;
      if (sum >= weight - kWeightSlack) {
        return v.value;
      }
    }
    return values.back().value;
  }

  [[nodiscard]] scfa::headless::SSimSpeedGameOutcome Evaluate(
    const std::vector<double>& dispatch,
    const std::vector<int>& speeds,
    const scfa::headless::SSimSpeedGame& game
  )
  {
    scfa::headless::SSimSpeedGameOutcome out;
    // The capped speeds are integers in [kMinSpeed, kMaxSpeed]: their median by counting, not sorting every beat.
    std::array<std::size_t, kMaxSpeed - kMinSpeed + 1> counts{};
    std::vector<int> capped;
    capped.reserve(speeds.size());
    int run = 0;
    std::size_t belowBeats = 0;
    for (std::size_t t = 0; t < speeds.size(); ++t) {
      const int s = scfa::headless::SIMSPEED_GameSpeed(game.requested, speeds[t]);
      capped.push_back(s);
      ++counts[static_cast<std::size_t>(s - kMinSpeed)];
      belowBeats += s < 0 ? 1u : 0u;
      run = s < 0 ? run + 1 : 0;
      if (run == scfa::headless::kSimSpeedSlowBeats && out.slowMinute < 0.0) {
        out.slowMinute = static_cast<double>(t + 1 - run) / 600.0;
      }
    }
    out.speed = game.requested;
    if (!speeds.empty()) {
      const std::size_t middle = (speeds.size() - 1) / 2; // the lower median, as the sorted list's element
      std::size_t seen = 0;
      for (std::size_t i = 0; i < counts.size(); ++i) {
        seen += counts[i];
        if (seen > middle) {
          out.speed = static_cast<int>(i) + kMinSpeed;
          break;
        }
      }
      out.below = static_cast<double>(belowBeats) / static_cast<double>(speeds.size());
      out.minutes = static_cast<double>(speeds.size()) / 600.0;
    }
    out.lowest = scfa::headless::SIMSPEED_LowestHeld(capped, scfa::headless::kSimSpeedSlowBeats, game.requested);
    out.throughput = scfa::headless::SIMSPEED_Throughput(dispatch, speeds, game.requested, game.lagMs);
    out.p99 = scfa::headless::SIMSPEED_Quantile(dispatch, 0.99);
    return out;
  }
} // namespace

int scfa::headless::SIMSPEED_SpeedOf(
  const double dispatchMs
)
{
  if (dispatchMs <= 0.0) {
    return kSimSpeedMaxSpeed;
  }
  return static_cast<int>(std::floor(10.0 * std::log10(100.0 / dispatchMs) + 1e-9));
}

int scfa::headless::SIMSPEED_GameSpeed(
  const int requested,
  const int client
)
{
  return std::clamp(std::min(requested, client), kSimSpeedMinSpeed, kSimSpeedMaxSpeed);
}

scfa::headless::SSimSpeedPrediction scfa::headless::SIMSPEED_Aggregate(
  const std::vector<SSimSpeedGameOutcome>& outcomes,
  const bool beyond
)
{
  SSimSpeedPrediction p;
  p.beyond = beyond;
  if (outcomes.empty()) {
    return p;
  }
  std::vector<SWeighted> speeds;
  std::vector<SWeighted> lowests;
  std::vector<SWeighted> throughputs;
  std::vector<SWeighted> p99s;
  std::vector<SWeighted> minutes;
  std::vector<SWeighted> belows;
  std::vector<SWeighted> starts;
  double weight = 0.0;
  double slowed = 0.0;
  for (const SSimSpeedGameOutcome& o : outcomes) {
    weight += o.weight;
    speeds.push_back({static_cast<double>(o.speed), o.weight});
    lowests.push_back({static_cast<double>(o.lowest), o.weight});
    throughputs.push_back({o.throughput, o.weight});
    p99s.push_back({o.p99, o.weight});
    if (o.slowMinute >= 0.0) {
      slowed += o.weight;
      minutes.push_back({o.slowMinute, o.weight});
      belows.push_back({o.below, o.weight});
      starts.push_back({o.minutes > 0.0 ? o.slowMinute / o.minutes : 0.0, o.weight});
    }
  }
  p.speed = static_cast<int>(LowestCarrying(std::move(speeds), 0.5 * weight)); // the lower median
  // Half a game of the pick's weight: with whole weights the lowest of any game, and as `share` rounds to 0 games in
  // the lobby's "n in 10", this stays at or above +0.
  p.lowest = static_cast<int>(LowestCarrying(std::move(lowests), 0.5));
  p.throughput = Median(std::move(throughputs));
  p.p99Ms = Median(std::move(p99s));
  p.share = slowed / weight;
  if (!minutes.empty()) {
    p.fromMinute = SIMSPEED_WeightedQuantile(minutes, 0.1);
    p.toMinute = SIMSPEED_WeightedQuantile(minutes, 0.9);
    p.belowShare = Median(std::move(belows));
    p.slowAt = Median(std::move(starts));
  }
  return p;
}

bool scfa::headless::SIMSPEED_ParseReferences(
  const std::string& text,
  std::vector<SSimSpeedReference>& out
)
{
  std::istringstream in(text);
  std::string line;
  if (!std::getline(in, line) || Words(line) != std::vector<std::string>{"scfa-simspeed-reference", "1"}) {
    return false;
  }
  std::vector<SSimSpeedReference> references;
  SSimSpeedReference* current = nullptr;
  int beats = 0;
  while (std::getline(in, line)) {
    if (!line.empty() && line.back() == '\r') {
      line.pop_back();
    }
    if (line.empty() || line[0] == '#') {
      continue;
    }
    const std::size_t space = line.find(' ');
    const std::string key = line.substr(0, space);
    const std::string rest = space == std::string::npos ? std::string{} : line.substr(space + 1);
    if (key == "replay") {
      const std::vector<std::string> w = Words(rest);
      if (w.size() != 7) {
        return false;
      }
      SSimSpeedReference r;
      r.id = w[0];
      r.players = std::atoi(w[1].c_str());
      r.ai = w[2] == "1";
      r.mapSize = std::strtod(w[3].c_str(), nullptr);
      r.unitCap = std::atoi(w[4].c_str());
      r.loadEvery = std::max(1, std::atoi(w[5].c_str()));
      beats = std::atoi(w[6].c_str());
      if (beats <= 0) {
        return false;
      }
      references.push_back(std::move(r));
      current = &references.back();
    } else if (current == nullptr) {
      return false;
    } else if (key == "u") {
      if (!Numbers(rest, current->units)) {
        return false;
      }
    } else if (key == "h") {
      if (!Numbers(rest, current->heapKb)) {
        return false;
      }
    } else if (key == "c") {
      std::vector<float> deltas;
      if (!Numbers(rest, deltas)) {
        return false;
      }
      current->collected.assign(static_cast<std::size_t>(beats), 0u);
      long long beat = -1;
      for (const float d : deltas) {
        beat += static_cast<long long>(d);
        if (d < 1.0f || beat >= beats) {
          return false;
        }
        current->collected[static_cast<std::size_t>(beat)] = 1u;
      }
    } else if (key == "r") {
      if (rest.size() != static_cast<std::size_t>(beats) * 2u) {
        return false;
      }
      current->ratio.resize(static_cast<std::size_t>(beats));
      for (int i = 0; i < beats; ++i) {
        const int hi = rest[2 * i] - kFirstDigit;
        const int lo = rest[2 * i + 1] - kFirstDigit;
        if (hi < 0 || hi >= kDigits || lo < 0 || lo >= kDigits) {
          return false;
        }
        current->ratio[static_cast<std::size_t>(i)] =
          static_cast<float>(std::exp2((hi * kDigits + lo - kRatioOffset) / kRatioScale));
      }
    } else {
      return false;
    }
  }
  for (SSimSpeedReference& r : references) {
    if (r.ratio.empty() || r.units.empty() || r.heapKb.size() != r.units.size()) {
      return false;
    }
    if (r.collected.empty()) {
      r.collected.assign(r.ratio.size(), 0u);
    }
  }
  if (references.empty()) {
    return false;
  }
  out = std::move(references);
  return true;
}

scfa::headless::SimSpeedCurve::SimSpeedCurve(
  const SProbeCurve& curve
)
  : mGcBase(curve.gcBaseMs)
  , mGcPerByte(curve.gcMsPerByte)
{
  if (curve.steps.empty()) {
    return;
  }
  const double baseUnits = curve.steps.front().units;
  mBaseMs = curve.steps.front().meanMs;
  std::vector<std::pair<double, double>> points;
  for (std::size_t i = 1; i < curve.steps.size(); ++i) {
    // A load step at or below the baseline's units, or at the units of another, adds no point to interpolate through.
    if (curve.steps[i].units > baseUnits) {
      points.emplace_back(curve.steps[i].units, curve.steps[i].meanMs);
    }
  }
  std::sort(points.begin(), points.end());
  mXs.push_back(baseUnits);
  std::vector<double> extra;
  for (const auto& [units, ms] : points) {
    if (units > mXs.back()) {
      mXs.push_back(units);
      extra.push_back(std::max(0.0, ms - mBaseMs));
    }
  }
  mYs.push_back(0.0);
  for (const double y : Isotonic(extra)) {
    mYs.push_back(y);
  }
}

double scfa::headless::SimSpeedCurve::operator()(
  const double units
) const
{
  if (mXs.empty() || units <= mXs.front()) {
    return mBaseMs;
  }
  const std::size_t n = mXs.size();
  if (units >= mXs.back()) {
    if (n < 2) {
      return mBaseMs + mYs.back();
    }
    const double slope = (mYs[n - 1] - mYs[n - 2]) / (mXs[n - 1] - mXs[n - 2]);
    return mBaseMs + mYs.back() + slope * (units - mXs.back());
  }
  const std::size_t i = static_cast<std::size_t>(std::upper_bound(mXs.begin(), mXs.end(), units) - mXs.begin()) - 1u;
  const double t = (units - mXs[i]) / (mXs[i + 1] - mXs[i]);
  return mBaseMs + mYs[i] + t * (mYs[i + 1] - mYs[i]);
}

double scfa::headless::SimSpeedCurve::Collection(
  const double heapBytes
) const
{
  return std::max(0.0, mGcBase + mGcPerByte * heapBytes);
}

std::vector<int> scfa::headless::SIMSPEED_AdvertisedSpeeds(
  const std::vector<double>& dispatchMs
)
{
  std::vector<int> out;
  out.reserve(dispatchMs.size());
  Ring ring;
  for (const double d : dispatchMs) {
    ring.Add(d);
    out.push_back(SIMSPEED_SpeedOf(ring.Median()));
  }
  return out;
}

int scfa::headless::SIMSPEED_LowestHeld(
  const std::vector<int>& speeds,
  const int window,
  const int empty
)
{
  if (speeds.empty()) {
    return empty;
  }
  // The smallest maximum over any window, with a queue of the window's candidates for its maximum. A series shorter
  // than the window is one window.
  const std::size_t length = std::min(speeds.size(), static_cast<std::size_t>(std::max(window, 1)));
  std::deque<std::size_t> candidates;
  int lowest = std::numeric_limits<int>::max();
  for (std::size_t t = 0; t < speeds.size(); ++t) {
    while (!candidates.empty() && speeds[candidates.back()] <= speeds[t]) {
      candidates.pop_back();
    }
    candidates.push_back(t);
    if (candidates.front() + length <= t) {
      candidates.pop_front();
    }
    if (t + 1 >= length) {
      lowest = std::min(lowest, speeds[candidates.front()]);
    }
  }
  return lowest;
}

double scfa::headless::SIMSPEED_Throughput(
  const std::vector<double>& dispatchMs,
  const std::vector<int>& speeds,
  const int requested,
  const double lagMs
)
{
  const std::size_t beats = dispatchMs.size();
  if (beats == 0) {
    return std::pow(10.0, requested / 10.0);
  }
  constexpr double kNever = std::numeric_limits<double>::infinity();
  std::vector<double> take(beats + 1, 0.0);
  std::vector<double> finish(beats + 1, 0.0);
  std::vector<double> issue(beats + 1, 0.0);
  double beat = TickMs(requested);
  double due = beat;
  std::size_t last = 0;
  std::size_t measured = 0;
  // Beats 1 .. n-1 finished by t: finish is nondecreasing.
  auto finishedBy = [&finish](const double t, const std::size_t n) {
    return static_cast<std::size_t>(std::upper_bound(finish.begin() + 1, finish.begin() + n, t) - finish.begin());
  };
  for (std::size_t n = 1; n <= beats; ++n) {
    while (measured < n - 1 && finish[measured + 1] <= issue[n - 1]) {
      ++measured;
    }
    if (measured > 0) {
      beat = TickMs(SIMSPEED_GameSpeed(requested, speeds[measured - 1]));
    }
    const std::size_t ahead = static_cast<std::size_t>(std::min(static_cast<int>(2000.0 / beat), 99));
    double t = issue[n - 1];
    for (;;) {
      while (last + 1 < n && take[last + 1] <= t) {
        ++last;
      }
      const double nextTake = last + 1 < n ? take[last + 1] : kNever;
      const std::size_t k = finishedBy(t, n);
      const std::size_t done = k - 1;
      if (n - last > ahead || done - last >= static_cast<std::size_t>(kQueueCap)) {
        t = nextTake;
        continue;
      }
      const double when = take[last] + static_cast<double>(n - last) * beat - lagMs;
      if (when <= t) {
        break;
      }
      const double nextFinish = k < n ? finish[k] : kNever;
      const double step = std::min({when, nextTake, nextFinish});
      t = step;
      if (step == when) {
        break;
      }
    }
    issue[n] = t;
    finish[n] = std::max(finish[n - 1], t) + dispatchMs[n - 1];
    take[n] = std::max(due, finish[n]);
    const double credit = take[n] > due ? std::min(1.0, (take[n] - due) / beat) : 0.0;
    due = take[n] + beat * (1.0 - credit);
  }
  return 100.0 * static_cast<double>(beats) / take[beats];
}

double scfa::headless::SIMSPEED_Quantile(
  std::vector<double> values,
  const double q
)
{
  if (values.empty()) {
    return std::numeric_limits<double>::quiet_NaN();
  }
  const double pos = q * static_cast<double>(values.size() - 1);
  const std::size_t lo = static_cast<std::size_t>(std::floor(pos));
  // The two order statistics around pos, without sorting all of them.
  std::nth_element(values.begin(), values.begin() + static_cast<std::ptrdiff_t>(lo), values.end());
  const double low = values[lo];
  const double high = lo + 1 < values.size()
    ? *std::min_element(values.begin() + static_cast<std::ptrdiff_t>(lo) + 1, values.end())
    : low;
  return low + (high - low) * (pos - static_cast<double>(lo));
}

double scfa::headless::SIMSPEED_WeightedQuantile(
  std::vector<SSimSpeedWeighted> values,
  const double q
)
{
  if (values.empty()) {
    return std::numeric_limits<double>::quiet_NaN();
  }
  std::sort(values.begin(), values.end(), [](const SSimSpeedWeighted& a, const SSimSpeedWeighted& b) {
    return a.value != b.value ? a.value < b.value : a.weight < b.weight;
  });
  // Each value sits at the middle of its weight; the positions run from the first value's middle to the last one's.
  const double first = 0.5 * values.front().weight;
  double sum = 0.0;
  for (const SSimSpeedWeighted& v : values) {
    sum += v.weight;
  }
  const double target = first + q * (sum - first - 0.5 * values.back().weight);
  double before = first;
  double upTo = values.front().weight;
  for (std::size_t i = 1; i < values.size(); ++i) {
    const double at = upTo + 0.5 * values[i].weight;
    if (at >= target) {
      const double span = at - before;
      const double part = span > 0.0 ? std::clamp((target - before) / span, 0.0, 1.0) : 1.0;
      return values[i - 1].value + (values[i].value - values[i - 1].value) * part;
    }
    before = at;
    upTo += values[i].weight;
  }
  return values.back().value;
}

std::vector<double> scfa::headless::SIMSPEED_PredictBeats(
  const SSimSpeedReference& reference,
  const SimSpeedCurve& curve
)
{
  std::vector<double> out;
  out.reserve(reference.ratio.size());
  const std::size_t samples = reference.units.size();
  for (std::size_t t = 0; t < reference.ratio.size(); ++t) {
    const std::size_t j = std::min(t / static_cast<std::size_t>(reference.loadEvery), samples - 1);
    double ms = reference.ratio[t] * curve(reference.units[j]);
    if (reference.collected[t] != 0u) {
      ms += curve.Collection(static_cast<double>(reference.heapKb[j]) * 1024.0);
    }
    out.push_back(ms);
  }
  return out;
}

std::vector<scfa::headless::SSimSpeedPick> scfa::headless::SIMSPEED_Pick(
  const std::vector<SSimSpeedReference>& references,
  const SSimSpeedGame& game,
  const std::size_t count
)
{
  std::vector<std::pair<double, std::size_t>> ranked;
  for (std::size_t i = 0; i < references.size(); ++i) {
    const SSimSpeedReference& r = references[i];
    const double size = game.mapSize > 0.0 && r.mapSize > 0.0 ? std::fabs(std::log2(game.mapSize / r.mapSize)) : 1.0;
    const double distance = size + 0.25 * std::abs(game.players - r.players) + (game.ai != r.ai ? 1.0 : 0.0);
    ranked.emplace_back(distance, i);
  }
  std::stable_sort(ranked.begin(), ranked.end(), [](const auto& a, const auto& b) {
    return a.first < b.first;
  });
  std::vector<SSimSpeedPick> out;
  if (ranked.empty() || count == 0) {
    return out;
  }
  // The references as far as the last one that fits share the places left for them, so the order of the file they came
  // from decides nothing.
  const double edge = ranked[std::min(count, ranked.size()) - 1].first;
  std::size_t nearer = 0;
  std::size_t atEdge = 0;
  for (const auto& [distance, index] : ranked) {
    nearer += distance < edge - kTieSlack ? 1u : 0u;
    atEdge += std::fabs(distance - edge) <= kTieSlack ? 1u : 0u;
  }
  const double shared = std::min(1.0, static_cast<double>(count - nearer) / static_cast<double>(atEdge));
  for (std::size_t i = 0; i < nearer + atEdge; ++i) {
    out.push_back({ranked[i].second, i < nearer ? 1.0 : shared});
  }
  return out;
}

scfa::headless::SSimSpeedGamePrediction scfa::headless::SIMSPEED_Predict(
  const std::vector<SSimSpeedReference>& references,
  const std::vector<const SProbeCurve*>& curves,
  const SSimSpeedGame& game,
  const std::size_t referenceCount
)
{
  SSimSpeedPicked picked;
  picked.games = SIMSPEED_Pick(references, game, referenceCount);
  picked.references = std::min(referenceCount, references.size());
  picked.game = [&references](const std::size_t index) -> const SSimSpeedReference& {
    return references[index];
  };
  return *SIMSPEED_PredictPicked(picked, curves, game, nullptr);
}

std::optional<scfa::headless::SSimSpeedGamePrediction> scfa::headless::SIMSPEED_PredictPicked(
  const SSimSpeedPicked& picked,
  const std::vector<const SProbeCurve*>& curves,
  const SSimSpeedGame& game,
  const std::function<bool()>& stop
)
{
  SSimSpeedGamePrediction out;
  out.players.resize(curves.size());
  out.references = picked.references;
  out.games = picked.games.size();
  std::vector<SimSpeedCurve> fitted;
  std::vector<std::size_t> owners; // the curve index of each fitted curve
  for (std::size_t i = 0; i < curves.size(); ++i) {
    if (curves[i] != nullptr && curves[i]->steps.size() >= 2) {
      fitted.emplace_back(*curves[i]);
      owners.push_back(i);
    }
  }
  std::vector<std::vector<SSimSpeedGameOutcome>> perPlayer(fitted.size());
  std::vector<bool> beyond(fitted.size(), false);
  std::vector<SSimSpeedGameOutcome> perGame;
  bool gameBeyond = false;
  for (const auto& [r, weight] : picked.games) {
    const SSimSpeedReference& reference = picked.game(r);
    const float maxUnits = *std::max_element(reference.units.begin(), reference.units.end());
    std::vector<double> slowest(reference.ratio.size(), 0.0);
    std::vector<int> lowest(reference.ratio.size(), kMaxSpeed);
    for (std::size_t m = 0; m < fitted.size(); ++m) {
      if (stop && stop()) {
        return std::nullopt;
      }
      const std::vector<double> beats = SIMSPEED_PredictBeats(reference, fitted[m]);
      const std::vector<int> speeds = SIMSPEED_AdvertisedSpeeds(beats);
      perPlayer[m].push_back(Evaluate(beats, speeds, game));
      perPlayer[m].back().weight = weight;
      if (maxUnits > fitted[m].LastMeasured()) {
        beyond[m] = true;
        gameBeyond = true;
      }
      for (std::size_t t = 0; t < speeds.size(); ++t) {
        slowest[t] = std::max(slowest[t], beats[t]);
        lowest[t] = std::min(lowest[t], speeds[t]);
      }
    }
    if (!fitted.empty()) {
      // Every beat waits for the player slowest at it, but the game is paced by the lowest speed any player advertises
      // from their own beats: the median of the slowest beats would be a player nobody is.
      perGame.push_back(Evaluate(slowest, lowest, game));
      perGame.back().weight = weight;
    }
  }
  for (std::size_t m = 0; m < fitted.size(); ++m) {
    out.players[owners[m]] = SIMSPEED_Aggregate(perPlayer[m], beyond[m]);
  }
  out.game = SIMSPEED_Aggregate(perGame, gameBeyond);
  return out;
}

scfa::headless::SSimSpeedOutcome scfa::headless::SIMSPEED_Outcome(
  const std::vector<double>& dispatchMs,
  const SSimSpeedGame& game
)
{
  const SSimSpeedGameOutcome o = Evaluate(dispatchMs, SIMSPEED_AdvertisedSpeeds(dispatchMs), game);
  SSimSpeedOutcome out;
  out.speed = o.speed;
  out.p99Ms = o.p99;
  out.slowMinute = o.slowMinute;
  out.lowest = o.lowest;
  out.belowShare = o.below;
  return out;
}

double scfa::headless::SIMSPEED_PlayedRatio(
  const std::vector<SSimSpeedPlayedBeat>& beats,
  const SimSpeedCurve& curve
)
{
  std::vector<double> ratios;
  for (const SSimSpeedPlayedBeat& beat : beats) {
    if (!beat.collected && beat.units >= kSimSpeedPlayedMinUnits) {
      const double expected = curve(beat.units);
      if (expected > 0.0) {
        ratios.push_back(beat.dispatchMs / expected);
      }
    }
  }
  return ratios.size() >= kSimSpeedPlayedMinBeats ? SIMSPEED_Quantile(std::move(ratios), 0.5) : 0.0;
}

double scfa::headless::SIMSPEED_ReferenceRatio(
  const SSimSpeedReference& reference
)
{
  std::vector<double> ratios;
  const std::size_t samples = reference.units.size();
  for (std::size_t t = 0; t < reference.ratio.size(); ++t) {
    const std::size_t j = std::min(t / static_cast<std::size_t>(reference.loadEvery), samples - 1);
    if (reference.collected[t] == 0u && reference.units[j] >= kSimSpeedPlayedMinUnits) {
      ratios.push_back(reference.ratio[t]);
    }
  }
  return ratios.empty() ? 0.0 : SIMSPEED_Quantile(std::move(ratios), 0.5);
}

scfa::headless::SSimSpeedCorrection scfa::headless::SIMSPEED_AddPlayedGame(
  SSimSpeedCorrection correction,
  const double sample
)
{
  if (!(sample > 0.0) || !std::isfinite(sample)) {
    return correction;
  }
  const double weight = std::max(0.25, 1.0 / static_cast<double>(correction.count + 1));
  const double logFactor = (1.0 - weight) * std::log(correction.factor) + weight * std::log(sample);
  correction.factor = std::clamp(std::exp(logFactor), 0.5, 2.0);
  ++correction.count;
  return correction;
}

bool scfa::headless::SIMSPEED_CorrectionDrifted(
  const SSimSpeedCorrection& correction
)
{
  return correction.count >= 3 && (correction.factor <= 0.5 || correction.factor >= 2.0);
}

std::uint32_t scfa::headless::SIMSPEED_PermilleAtHeaviestStep(
  const SProbeCurve& curve
)
{
  if (curve.steps.empty()) {
    return 0u;
  }
  const SimSpeedCurve beat(curve);
  constexpr double kLastStepUnits = 8000.0; // SimProbe.cpp's; a curve cut short would look faster at its own last step
  const double ms = beat(std::max(beat.LastMeasured(), kLastStepUnits));
  constexpr double kBeatMs = 100.0;
  return ms > 0.0 ? static_cast<std::uint32_t>(std::clamp(1000.0 * kBeatMs / ms, 1.0, 100000.0)) : 0u;
}

scfa::headless::SProbeCurve scfa::headless::SIMSPEED_Corrected(
  SProbeCurve curve,
  const SSimSpeedCorrection& correction
)
{
  for (SProbeCurveStep& step : curve.steps) {
    step.meanMs *= correction.factor;
    step.medianMs *= correction.factor;
    step.p99Ms *= correction.factor;
  }
  return curve;
}

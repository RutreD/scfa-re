// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/render/lightning/LightningModel.h"

#include <algorithm>
#include <cmath>

namespace moho::lightning
{
  namespace
  {
    /**
     * The land is cut into squares, and each holds at most one strike ready per slot of game time.
     */
    constexpr float kCell = 128.0f;
    constexpr double kSlot = 8.0;
    constexpr float kChance = 0.8f;      // that a square has a strike in a slot
    constexpr float kBoltShare = 0.7f;   // of the strikes that reach the ground; the others light the clouds
    constexpr float kPerSecond = 0.22f;  // strikes a second that a view shows, about
    constexpr double kLongestStep = 2.0; // a jump in game time past this starts nothing
    constexpr float kFarthestZoom = 800.0f;
    constexpr float kSameFrame = 0.012f; // two screens drawn within this many seconds belong to one frame

    [[nodiscard]] std::uint32_t Mix(
      std::uint32_t v
    ) noexcept
    {
      v ^= v >> 16U;
      v *= 0x7feb352dU;
      v ^= v >> 15U;
      v *= 0x846ca68bU;
      v ^= v >> 16U;
      return v;
    }

    /**
     * Numbers from 0 to 1, one after the other from a seed, the same on every system.
     */
    class Numbers
    {
    public:
      explicit Numbers(
        const std::uint32_t seed
      ) noexcept
        : mState(seed)
      {}

      [[nodiscard]] float Next() noexcept
      {
        mState += 0x9e3779b9U;
        return static_cast<float>(Mix(mState) >> 8U) / 16777216.0f;
      }

      [[nodiscard]] float Between(
        const float low,
        const float high
      ) noexcept
      {
        return low + (high - low) * Next();
      }

    private:
      std::uint32_t mState;
    };

    [[nodiscard]] float Smooth(
      const float low,
      const float high,
      const float x
    ) noexcept
    {
      const float t = std::clamp((x - low) / (high - low), 0.0f, 1.0f);
      return t * t * (3.0f - 2.0f * t);
    }

    constexpr float kLeader = 0.09f; // seconds the first faint path takes to the ground

    struct Vector
    {
      float x = 0.0f;
      float y = 0.0f;
      float z = 0.0f;
    };

    [[nodiscard]] Vector operator+(
      const Vector& a,
      const Vector& b
    ) noexcept
    {
      return {a.x + b.x, a.y + b.y, a.z + b.z};
    }

    [[nodiscard]] Vector operator-(
      const Vector& a,
      const Vector& b
    ) noexcept
    {
      return {a.x - b.x, a.y - b.y, a.z - b.z};
    }

    [[nodiscard]] Vector operator*(
      const Vector& a,
      const float s
    ) noexcept
    {
      return {a.x * s, a.y * s, a.z * s};
    }

    [[nodiscard]] float Length(
      const Vector& a
    ) noexcept
    {
      return std::sqrt(a.x * a.x + a.y * a.y + a.z * a.z);
    }

    /**
     * A crooked way from `from` to `to`: each half's middle is pushed aside by the same share of its length.
     */
    void Crooked(
      Numbers& numbers,
      const Vector& from,
      const Vector& to,
      const int halvings,
      const float share,
      std::vector<Vector>& path
    )
    {
      path.assign({from, to});
      for (int k = 0; k < halvings; ++k) {
        std::vector<Vector> finer;
        finer.reserve(path.size() * 2U);
        for (std::size_t i = 0U; i + 1U < path.size(); ++i) {
          const float aside = Length(path[i + 1U] - path[i]) * share;
          const Vector push{
            numbers.Between(-aside, aside), numbers.Between(-aside, aside) * 0.35f, numbers.Between(-aside, aside)
          };
          finer.push_back(path[i]);
          finer.push_back((path[i] + path[i + 1U]) * 0.5f + push);
        }
        finer.push_back(path.back());
        path.swap(finer);
      }
    }

    /**
     * Adds `path` as one run that thins from `wide` to `thin` and dims from `bright` to `dim`.
     */
    void AddRun(
      const std::vector<Vector>& path,
      const float wide,
      const float thin,
      const float bright,
      const float dim,
      const float reachFrom,
      const float reachTo,
      const float kind,
      std::vector<Point>& out
    )
    {
      if (out.size() + path.size() > kMaxPoints) {
        return;
      }
      for (std::size_t i = 0U; i < path.size(); ++i) {
        const float along = static_cast<float>(i) / static_cast<float>(path.size() - 1U);
        Point point{};
        point.position[0] = path[i].x;
        point.position[1] = path[i].y;
        point.position[2] = path[i].z;
        point.halfWidth = wide + (thin - wide) * along;
        point.bright = bright + (dim - bright) * along;
        point.reach = reachFrom + (reachTo - reachFrom) * along;
        point.kind = kind;
        point.last = i + 1U == path.size() ? 1.0f : 0.0f;
        out.push_back(point);
      }
    }

    void AddRound(
      const Vector& at,
      const float radius,
      const float bright,
      const float reach,
      std::vector<Point>& out
    )
    {
      if (out.size() < kMaxPoints) {
        out.push_back({{at.x, at.y, at.z}, radius, bright, reach, 2.0f, 1.0f});
      }
    }
  } // namespace

  Glow GlowAt(
    const Strike& strike
  ) noexcept
  {
    Glow glow;
    const float age = strike.age;
    if (age < 0.0f || age >= kStrikeSeconds) {
      return glow;
    }
    Numbers numbers(strike.seed ^ 0x5bd1e995U);
    if (!strike.toGround) {
      // Inside the clouds: a slow swell, seen as light alone.
      const float strength = numbers.Between(0.35f, 0.7f);
      glow.sky = strength * Smooth(0.0f, 0.12f, age) * Smooth(kStrikeSeconds, 0.2f, age);
      return glow;
    }
    if (age < kLeader) {
      glow.reach = age / kLeader;
      glow.bolt = 0.22f;
      glow.ground = 0.05f * glow.reach;
      return glow;
    }
    // The strike, then one to three weaker ones down the same channel, each fading fast; an afterglow under them.
    const float since = age - kLeader;
    float bolt = std::exp(-since / 0.07f);
    float at = 0.0f;
    const int more = 1 + static_cast<int>(numbers.Next() * 2.99f);
    for (int k = 0; k < more; ++k) {
      at += numbers.Between(0.06f, 0.14f);
      const float strength = numbers.Between(0.4f, 0.8f);
      if (since >= at) {
        bolt = std::max(bolt, strength * std::exp(-(since - at) / 0.06f));
      }
    }
    const float afterglow = 0.3f * std::exp(-since / 0.22f);
    const float out = Smooth(kStrikeSeconds, 0.75f * kStrikeSeconds, age);
    glow.bolt = std::max(bolt, afterglow) * out;
    // The land's light fills much of the screen, so the weaker strikes only hold its fading up a little: no flicker.
    const float fading = std::exp(-since / 0.16f);
    glow.ground = std::min(std::max(0.8f * bolt, fading), 1.2f * fading) * out;
    glow.sky = Smooth(0.0f, 0.03f, since) * std::exp(-since / 0.2f) * out;
    return glow;
  }

  void Storm::Reset() noexcept
  {
    *this = Storm{};
  }

  void Storm::Advance(
    const float wall,
    const double gameSeconds
  ) noexcept
  {
    for (std::size_t k = 0U; k < kMaxStrikes; ++k) {
      if (mAlight[k]) {
        mStrikes[k].age += wall;
        mAlight[k] = mStrikes[k].age < kStrikeSeconds;
      }
    }
    mSinceLast = std::min(mSinceLast + wall, 60.0f);
    mStood += wall;
    if (gameSeconds == mTo && mStood < kSameFrame) {
      return; // another screen of the same frame looks for its own strikes of the same moment
    }
    mStood = 0.0f;
    const double last = mTo;
    mTo = gameSeconds;
    // The first frame, a jump on a replay's timeline or a stretch nobody drew: what was due there stays unseen.
    mFrom = last >= 0.0 && gameSeconds >= last && gameSeconds - last <= kLongestStep ? last : gameSeconds;
  }

  void Storm::Begin(
    const Strike& strike
  ) noexcept
  {
    if (mSinceLast < kShortestGap) {
      return;
    }
    for (std::size_t k = 0U; k < kMaxStrikes; ++k) {
      if (!mAlight[k]) {
        mStrikes[k] = strike;
        mAlight[k] = true;
        mSinceLast = 0.0f;
        return;
      }
    }
  }

  void Storm::Watch(
    const std::uint32_t seed,
    const View& view
  ) noexcept
  {
    if (!(mTo > mFrom) || !(view.zoom < kFarthestZoom) || view.mapWidth < 1.0f || view.mapDepth < 1.0f) {
      return;
    }
    // A square's strike is drawn when its rank is under the view's: all of them up close, some of them from far out.
    const float shown = 2.2f * view.zoom * view.zoom / (kCell * kCell);
    const float rank =
      std::clamp(kPerSecond * static_cast<float>(kSlot) / (kChance * std::max(shown, 1.0e-3f)), 0.05f, 1.0f);
    const float around = view.zoom * 0.75f + 60.0f; // a little past the screen's edge, whose land still lights up
    const auto cell = [](const float at, const float size) {
      return static_cast<int>(std::floor(std::clamp(at, 0.0f, size - 1.0f) / kCell));
    };
    const int left = cell(view.x - around, view.mapWidth);
    const int right = cell(view.x + around, view.mapWidth);
    const int top = cell(view.z - around, view.mapDepth);
    const int bottom = cell(view.z + around, view.mapDepth);
    const auto firstSlot = static_cast<std::int64_t>(std::floor(mFrom / kSlot));
    const auto lastSlot = static_cast<std::int64_t>(std::floor(mTo / kSlot));
    for (std::int64_t slot = firstSlot; slot <= lastSlot; ++slot) {
      for (int row = top; row <= bottom; ++row) {
        for (int column = left; column <= right; ++column) {
          const std::uint32_t id = Mix(
            seed ^
            Mix(
              static_cast<std::uint32_t>(column) * 73856093U ^ static_cast<std::uint32_t>(row) * 19349663U ^
              static_cast<std::uint32_t>(slot) * 83492791U
            )
          );
          Numbers numbers(id);
          if (numbers.Next() >= kChance || numbers.Next() >= rank) {
            continue;
          }
          Strike strike;
          strike.seed = id;
          strike.due = (static_cast<double>(slot) + static_cast<double>(numbers.Next())) * kSlot;
          strike.x = (static_cast<float>(column) + numbers.Next()) * kCell;
          strike.z = (static_cast<float>(row) + numbers.Next()) * kCell;
          strike.toGround = numbers.Next() < kBoltShare;
          if (strike.due <= mFrom || strike.due > mTo || strike.x >= view.mapWidth || strike.z >= view.mapDepth) {
            continue;
          }
          if (std::fabs(strike.x - view.x) > around || std::fabs(strike.z - view.z) > around) {
            continue;
          }
          bool begun = false; // by another view of this frame, or a frame ago
          for (std::size_t k = 0U; k < kMaxStrikes; ++k) {
            begun = begun || mStrikes[k].seed == strike.seed;
          }
          if (!begun) {
            Begin(strike);
          }
        }
      }
    }
  }

  float Storm::SkyLight(
    const View& view
  ) const noexcept
  {
    float light = 0.0f;
    for (std::size_t k = 0U; k < kMaxStrikes; ++k) {
      if (mAlight[k]) {
        const float dx = mStrikes[k].x - view.x;
        const float dz = mStrikes[k].z - view.z;
        const float away = (dx * dx + dz * dz) / (220.0f * 220.0f);
        light = std::max(light, GlowAt(mStrikes[k]).sky / (1.0f + away));
      }
    }
    return light;
  }

  void BuildBolt(
    const std::uint32_t seed,
    const float x,
    const float groundY,
    const float z,
    std::vector<Point>& out
  )
  {
    out.clear();
    Numbers numbers(seed ^ 0xa511e9b3U);
    const float height = numbers.Between(105.0f, 145.0f);
    const Vector foot{x, groundY, z};
    const Vector cloud = foot + Vector{numbers.Between(-38.0f, 38.0f), height, numbers.Between(-38.0f, 38.0f)};

    std::vector<Vector> channel;
    Crooked(numbers, cloud, foot, 6, 0.19f, channel);
    AddRun(channel, 0.3f, 0.24f, 1.0f, 1.0f, 0.0f, 1.0f, 0.0f, out);

    // The glow follows the channel's broad line only: a wide ribbon round every kink would fold over itself.
    std::vector<Vector> broad;
    for (std::size_t i = 0U; i < channel.size(); i += 8U) {
      broad.push_back(channel[i]);
    }
    AddRun(broad, 9.0f, 7.0f, 0.5f, 0.6f, 0.0f, 1.0f, 1.0f, out);

    // Branches leave the channel downwards and end in the air, each a crooked way of its own; some branch again.
    const int branches = 4 + static_cast<int>(numbers.Next() * 3.99f);
    std::vector<Vector> branch;
    std::vector<Vector> twig;
    for (int k = 0; k < branches; ++k) {
      const auto from =
        static_cast<std::size_t>(numbers.Between(0.08f, 0.72f) * static_cast<float>(channel.size() - 1U));
      const float start = static_cast<float>(from) / static_cast<float>(channel.size() - 1U);
      const Vector root = channel[from];
      const float left = root.y - groundY;
      const float drop = left * numbers.Between(0.3f, 0.62f);
      const float turn = numbers.Between(0.0f, 6.2831853f);
      const float out1 = drop * numbers.Between(0.45f, 1.0f);
      const Vector tip = root + Vector{std::cos(turn) * out1, -drop, std::sin(turn) * out1};
      Crooked(numbers, root, tip, 5, 0.2f, branch);
      const float bright = numbers.Between(0.35f, 0.6f);
      const float end = start + (1.0f - start) * 0.7f;
      AddRun(branch, 0.17f, 0.06f, bright, 0.08f, start, end, 0.0f, out);
      if (numbers.Next() < 0.55f) {
        const std::size_t knee = 10U + static_cast<std::size_t>(numbers.Next() * 11.99f);
        const float down = (branch[knee].y - groundY) * numbers.Between(0.2f, 0.4f);
        const float aside = turn + numbers.Between(-1.4f, 1.4f);
        const Vector twigTip = branch[knee] + Vector{std::cos(aside) * down, -down, std::sin(aside) * down};
        Crooked(numbers, branch[knee], twigTip, 4, 0.2f, twig);
        AddRun(twig, 0.11f, 0.04f, bright * 0.6f, 0.04f, 0.5f * (start + end), end, 0.0f, out);
      }
    }

    AddRound(foot + Vector{0.0f, 1.2f, 0.0f}, 7.0f, 0.8f, 1.0f, out); // where it hits
    AddRound(cloud, 42.0f, 0.3f, 0.0f, out);                          // the cloud it comes from
  }
} // namespace moho::lightning

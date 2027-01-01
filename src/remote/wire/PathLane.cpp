// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "remote/wire/PathLane.h"

#include <algorithm>
#include <cmath>

#include "remote/net/Datagram.h"

namespace scfa::remote::wire
{
  namespace
  {
    /**
     * Quarter units of a 81 km map are under 2^14; anything far past that is a bad lane.
     */
    constexpr std::int64_t kMostQuarter = std::int64_t{1} << 20;

    [[nodiscard]] std::uint64_t Zigzag(
      const std::int64_t value
    ) noexcept
    {
      return (static_cast<std::uint64_t>(value) << 1) ^ static_cast<std::uint64_t>(value >> 63);
    }

    [[nodiscard]] std::int64_t Unzigzag(
      const std::uint64_t value
    ) noexcept
    {
      return static_cast<std::int64_t>(value >> 1) ^ -static_cast<std::int64_t>(value & 1u);
    }

    [[nodiscard]] std::int32_t Quarter(
      const float value
    ) noexcept
    {
      const float scaled = std::round(value * 4.0f);
      return static_cast<std::int32_t>(
        std::clamp(scaled, -static_cast<float>(kMostQuarter), static_cast<float>(kMostQuarter))
      );
    }
  } // namespace

  SPathPoint QuantizePathPoint(
    const float x,
    const float z
  ) noexcept
  {
    return {Quarter(x), Quarter(z)};
  }

  float PathPointWorld(
    const std::int32_t quarter
  ) noexcept
  {
    return static_cast<float>(quarter) * 0.25f;
  }

  void WritePathLane(
    const SPathLane& lane,
    std::vector<std::uint8_t>& out
  )
  {
    if (!lane.whole && lane.paths.empty()) {
      return;
    }
    net::ByteWriter writer(out);
    writer.Varint(lane.whole ? 1u : 0u);
    writer.Varint(lane.paths.size());
    for (const SUnitPath& path : lane.paths) {
      writer.Varint(path.id);
      const std::size_t count = std::min(path.points.size(), kMostPathPoints);
      writer.Varint(count);
      SPathPoint last{0, 0};
      for (std::size_t point = 0; point < count; ++point) {
        const SPathPoint& at = path.points[point];
        writer.Varint(Zigzag(static_cast<std::int64_t>(at[0]) - last[0]));
        writer.Varint(Zigzag(static_cast<std::int64_t>(at[1]) - last[1]));
        last = at;
      }
    }
  }

  bool ReadPathLane(
    const std::span<const std::uint8_t> bytes,
    SPathLane& out
  )
  {
    out.whole = false;
    out.paths.clear();
    if (bytes.empty()) {
      return true;
    }
    net::ByteReader reader(bytes.data(), bytes.size());
    const std::uint64_t flags = reader.Varint();
    const std::uint64_t units = reader.Varint();
    if (!reader.Ok() || flags > 1u || units > kMostPathUnits) {
      return false;
    }
    out.whole = flags == 1u;
    out.paths.reserve(static_cast<std::size_t>(units));
    for (std::uint64_t unit = 0; unit < units; ++unit) {
      SUnitPath path;
      const std::uint64_t id = reader.Varint();
      const std::uint64_t count = reader.Varint();
      if (!reader.Ok() || id > 0xFFFFFFFFu || count > kMostPathPoints) {
        return false;
      }
      path.id = static_cast<std::uint32_t>(id);
      std::int64_t x = 0;
      std::int64_t z = 0;
      for (std::uint64_t point = 0; point < count; ++point) {
        x += Unzigzag(reader.Varint());
        z += Unzigzag(reader.Varint());
        if (!reader.Ok() || std::abs(x) > kMostQuarter || std::abs(z) > kMostQuarter) {
          return false;
        }
        path.points.push_back({static_cast<std::int32_t>(x), static_cast<std::int32_t>(z)});
      }
      out.paths.push_back(std::move(path));
    }
    return reader.AtEnd();
  }

  void CPathLaneSender::Beat(
    const std::span<const SUnitPath> paths,
    const bool whole,
    SPathLane& out
  )
  {
    out.whole = whole;
    out.paths.clear();
    if (whole) {
      mHeld.clear();
    }
    mSeen.clear();
    for (const SUnitPath& path : paths) {
      if (path.points.empty()) {
        continue;
      }
      mSeen.push_back(path.id);
      const auto held = mHeld.find(path.id);
      if (held != mHeld.end() && held->second == path.points) {
        continue;
      }
      out.paths.push_back(path);
      mHeld[path.id] = path.points;
    }
    std::sort(mSeen.begin(), mSeen.end());
    for (auto held = mHeld.begin(); held != mHeld.end();) {
      if (std::binary_search(mSeen.begin(), mSeen.end(), held->first)) {
        ++held;
        continue;
      }
      out.paths.push_back({held->first, {}});
      held = mHeld.erase(held);
    }
    std::sort(out.paths.begin(), out.paths.end(), [](const SUnitPath& lhs, const SUnitPath& rhs) {
      return lhs.id < rhs.id;
    });
  }

  void PathCorners(
    const std::span<const SPathPoint> route,
    std::vector<SPathPoint>& out
  )
  {
    out.clear();
    if (route.empty()) {
      return;
    }
    out.push_back(route[0]);
    for (std::size_t at = 1; at + 1 < route.size() && out.size() < kMostPathPoints; ++at) {
      const std::int64_t ax = route[at][0] - route[at - 1][0];
      const std::int64_t az = route[at][1] - route[at - 1][1];
      const std::int64_t bx = route[at + 1][0] - route[at][0];
      const std::int64_t bz = route[at + 1][1] - route[at][1];
      if (ax * bz - az * bx != 0 || ax * bx + az * bz <= 0) {
        out.push_back(route[at]);
      }
    }
    if (route.size() > 1u && out.size() < kMostPathPoints) {
      out.push_back(route.back());
    }
  }
} // namespace scfa::remote::wire

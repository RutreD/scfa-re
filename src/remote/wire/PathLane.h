// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <unordered_map>
#include <vector>

// Added in our engine implementation, server mode (#795): the twelfth lane of a `View` message, the planned paths of
// the player's own land units. Each is the corners of the route the unit's navigator follows now, from the point it
// steers at, so the client's prediction goes round buildings the way the server's unit will instead of straight at the
// order's target. Sent as changes: a unit whose path changed gets its new one, a unit that lost its path an empty one.
//
// Lane bytes: varint flags (bit 0: whole, the client forgets every path it holds first), varint unit count, then per
// unit its id (the sim id, which a unit keeps in every view), a varint point count (0: no path), and the points in
// quarter world units as zigzag varints, the first absolute and the rest as steps from the one before.

namespace scfa::remote::wire
{
  /**
   * A path point in quarter world units (x, z).
   */
  using SPathPoint = std::array<std::int32_t, 2>;

  inline constexpr std::size_t kMostPathPoints = 16;    // a path is cut after this many corners
  inline constexpr std::size_t kMostPathUnits = 100000; // a lane naming more is refused

  [[nodiscard]] SPathPoint QuantizePathPoint(float x, float z) noexcept;
  [[nodiscard]] float PathPointWorld(std::int32_t quarter) noexcept;

  struct SUnitPath
  {
    std::uint32_t id = 0;
    std::vector<SPathPoint> points; // empty: the unit has no path

    [[nodiscard]] bool operator==(const SUnitPath& other) const noexcept = default;
  };

  struct SPathLane
  {
    bool whole = false;
    std::vector<SUnitPath> paths;

    [[nodiscard]] bool operator==(const SPathLane& other) const noexcept = default;
  };

  /**
   * Appends the lane's bytes; a lane with nothing in it writes nothing.
   */
  void WritePathLane(const SPathLane& lane, std::vector<std::uint8_t>& out);
  /**
   * Reads a whole lane; an empty span is an empty lane. False on bytes left over or out of range.
   */
  [[nodiscard]] bool ReadPathLane(std::span<const std::uint8_t> bytes, SPathLane& out);

  /**
   * The server's side for one client: what that client holds, and the changes to send it.
   */
  class CPathLaneSender
  {
  public:
    /**
     * `paths`: every unit of the view's army with a path now. `whole`: the client holds none (a fresh view).
     */
    void Beat(std::span<const SUnitPath> paths, bool whole, SPathLane& out);

    [[nodiscard]] std::size_t Held() const noexcept
    {
      return mHeld.size();
    }

  private:
    std::unordered_map<std::uint32_t, std::vector<SPathPoint>> mHeld;
    std::vector<std::uint32_t> mSeen;
  };

  /**
   * The corners of a route given as points in order: the first point, every point where the direction changes, and the
   * last, at most `kMostPathPoints`.
   */
  void PathCorners(std::span<const SPathPoint> route, std::vector<SPathPoint>& out);
} // namespace scfa::remote::wire

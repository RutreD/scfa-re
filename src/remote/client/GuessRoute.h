// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <unordered_map>
#include <vector>

#include "remote/client/PredictRoute.h"

namespace moho
{
  class STIMap;
  struct SFootprint;
} // namespace moho

// Added in our engine implementation, server mode (issue #795): the route a server-mode client guesses for one of its
// own units when the player orders it (PredictRoute.h), over what this client knows: the map's blocking terrain, slopes
// and water (the sim's mobile test), and the structures it holds, each taking the layers its footprint takes at the
// cells the sim gives it. A structure stops a unit as the sim's occupancy filter does: at the unit's origin cell, by
// layer. The game client's driver and the server probe (tools/server-probe, `--predict`) both guess with it.

namespace scfa::remote::client
{
  class CSyncRebuilder;

  class COwnRouteGuesser
  {
  public:
    /**
     * The route for own unit `id` from (fromX, fromZ) to (toX, toZ) over `map` and the structures `rebuilder` holds as
     * of view `viewStamp` (a new stamp takes them again). None: the unit isn't held, so no guess was made.
     */
    std::optional<ERouteResult> Guess(
      const moho::STIMap& map,
      const CSyncRebuilder& rebuilder,
      std::uint64_t viewStamp,
      std::uint32_t id,
      float fromX,
      float fromZ,
      float toX,
      float toZ,
      std::vector<std::array<float, 2>>& corners
    );

    /**
     * Whether the server may well take own unit `id` another way than `way`, from (fromX, fromZ), which the last
     * `Guess` gave for it: that didn't reach the order's point, or the way passes close to a structure
     * (`PassesStructures`).
     */
    [[nodiscard]] bool WayUnsure(
      const CSyncRebuilder& rebuilder,
      std::uint32_t id,
      float fromX,
      float fromZ,
      const std::vector<std::array<float, 2>>& way
    ) const;

    /**
     * Whether own unit `id` may stand at (x, z), on the same ground and structures as for a route; those may be some
     * views old. A unit that isn't held may stand anywhere.
     */
    [[nodiscard]] bool MayStand(
      const moho::STIMap& map,
      const CSyncRebuilder& rebuilder,
      std::uint64_t viewStamp,
      std::uint32_t id,
      float x,
      float z
    );

    /**
     * Guesses by result (`ERouteResult`), and the time they took, all told.
     */
    [[nodiscard]] const std::array<std::uint64_t, 5>& Counts() const noexcept
    {
      return mCounts;
    }
    [[nodiscard]] double Milliseconds() const noexcept
    {
      return mMilliseconds;
    }

  private:
    using Answers = std::unordered_map<std::uint32_t, bool>;

    /**
     * Takes the structures held, unless those taken are at most `mostOld` views old. False: there is no map.
     */
    bool TakeStructures(
      const moho::STIMap& map,
      const CSyncRebuilder& rebuilder,
      std::uint64_t viewStamp,
      std::uint64_t mostOld
    );
    [[nodiscard]] std::uint32_t CellKey(std::int32_t x, std::int32_t z) const noexcept;
    /**
     * The answers for a footprint that counts only these `layers` of the ground (EOccupancyCaps).
     */
    [[nodiscard]] Answers& AnswersFor(const moho::SFootprint& footprint, std::uint8_t layers);
    [[nodiscard]] bool Passable(
      const moho::STIMap& map,
      const moho::SFootprint& footprint,
      std::uint8_t layers,
      Answers& answers,
      std::int32_t x,
      std::int32_t z
    );

    /**
     * The cells the structures held stand on (z * width + x) and the layers they take there: 1 terrain, 2 water.
     */
    std::unordered_map<std::uint32_t, std::uint8_t> mStructureCells;
    std::int32_t mWidth = 0;
    std::int32_t mHeight = 0;
    std::uint64_t mStamp = 0;
    bool mTaken = false;
    bool mUnsure = false;             // the last guess doesn't reach the order's point
    std::uint64_t mSearchedStamp = 0; // the cells searched for units ordered at this view (`kMostSearched`)
    std::size_t mSearched = 0;
    /**
     * Each footprint's answers per cell asked (true: free), as of the same view: a group's units ask the same cells.
     */
    std::unordered_map<std::uint64_t, Answers> mPassCache;
    std::array<std::uint64_t, 5> mCounts{};
    double mMilliseconds = 0.0;
  };
} // namespace scfa::remote::client

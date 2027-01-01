// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: what holds for every system (see Processors.h).

#include "platform/Processors.h"

#include <algorithm>
#include <cstdint>
#include <functional>
#include <utility>

namespace platform::processors
{
  namespace
  {
    using Members = std::vector<std::size_t>;

    /**
     * Equal cores differ by a few percent in their best clock, and the next kind is a quarter slower or more.
     */
    constexpr double kAlike = 0.85;
    /**
     * A stacked cache makes 96 MB of 32. Halves of 16 and 8 MB are on chips whose halves nobody tells apart.
     */
    constexpr double kLargeCache = 2.5;

    /**
     * Processors of about one speed, the fastest group first.
     */
    [[nodiscard]] std::vector<Members> BySpeed(
      const std::vector<Traits>& traits
    )
    {
      Members order(traits.size());
      for (std::size_t index = 0; index < order.size(); ++index) {
        order[index] = index;
      }
      std::ranges::stable_sort(order, std::greater{}, [&](const std::size_t index) {
        return traits[index].speed;
      });
      std::vector<Members> groups;
      double fastest = 0.0;
      for (const std::size_t index : order) {
        if (groups.empty() || traits[index].speed < fastest * kAlike) {
          groups.emplace_back();
          fastest = traits[index].speed;
        }
        groups.back().push_back(index);
      }
      // Nobody has names for more than three: what lies between the fastest and the slowest is one kind.
      while (groups.size() > 3) {
        groups[1].insert(groups[1].end(), groups[2].begin(), groups[2].end());
        groups.erase(groups.begin() + 2);
      }
      return groups;
    }
  } // namespace

  std::vector<Kind> SortIntoKinds(
    const std::vector<Traits>& traits
  )
  {
    std::vector<Kind> kinds;
    if (traits.empty()) {
      return kinds;
    }
    if (std::ranges::none_of(traits, [](const Traits& one) {
      return one.name.empty();
    })) {
      Members order(traits.size());
      for (std::size_t index = 0; index < order.size(); ++index) {
        order[index] = index;
      }
      std::ranges::stable_sort(order, std::greater{}, [&](const std::size_t index) {
        return traits[index].speed;
      });
      for (const std::size_t index : order) {
        auto kind = std::ranges::find(kinds, traits[index].name, &Kind::name);
        if (kind == kinds.end()) {
          kind = kinds.insert(kinds.end(), Kind{.name = traits[index].name, .members = {}});
        }
        kind->members.push_back(index);
      }
    } else {
      static constexpr const char* kNames[3][3] = {
        {"Cores"}, {"Performance", "Efficiency"}, {"Prime", "Performance", "Efficiency"}
      };
      const std::vector<Members> groups = BySpeed(traits);
      for (std::size_t group = 0; group < groups.size(); ++group) {
        Kind kind{.name = kNames[groups.size() - 1][group], .members = {}};
        std::uint64_t largest = 0;
        std::uint64_t smallest = UINT64_MAX;
        for (const std::size_t index : groups[group]) {
          largest = std::max(largest, traits[index].cache);
          smallest = std::min(smallest, traits[index].cache);
        }
        const bool stacked =
          smallest != 0 && static_cast<double>(largest) >= kLargeCache * static_cast<double>(smallest);
        const bool lowPower = groups.size() > 1 && group + 1 == groups.size() && smallest == 0 && largest != 0;
        Kind other{.name = stacked ? kind.name : "Low power", .members = {}};
        if (stacked) {
          kind.name = "Large cache";
        }
        for (const std::size_t index : groups[group]) {
          const bool first = stacked ? traits[index].cache == largest : !lowPower || traits[index].cache != 0;
          (first ? kind : other).members.push_back(index);
        }
        kinds.push_back(std::move(kind));
        if (!other.members.empty()) {
          kinds.push_back(std::move(other));
        }
      }
    }
    for (Kind& kind : kinds) {
      std::ranges::sort(kind.members);
    }
    return kinds;
  }
} // namespace platform::processors

// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "remote/client/ViewMerge.h"

#include <utility>

#include "scfa/core/profiling/Profiler.h"

// Added in our engine implementation, server mode: see ViewMerge.h.

namespace scfa::remote::client
{
  void CViewFrameMerger::Merge(
    const wire::SViewFrame& own,
    const wire::SViewFrame* const team,
    const std::int32_t army,
    wire::SViewFrame& merged,
    std::uint64_t& blipsLeftOut
  )
  {
    merged.frameId = own.frameId;
    merged.beat = own.beat;
    merged.simRate = own.simRate;
    merged.serverMs = own.serverMs;
    std::size_t count = 0;
    const auto put = [&merged, &count](const wire::SEntityRecord& record) {
      if (count < merged.entities.size()) {
        merged.entities[count] = record;
      } else {
        merged.entities.push_back(record);
      }
      ++count;
    };
    auto mine = own.entities.begin();
    if (team != nullptr) {
      // Both in ascending id order: one walk. The own frame wins an id both hold.
      for (const wire::SEntityRecord& record : team->entities) {
        while (mine != own.entities.end() && mine->id < record.id) {
          put(*mine++);
        }
        if (mine != own.entities.end() && mine->id == record.id) {
          put(*mine++);
          continue;
        }
        if (IsBlipOfArmy(record.id, army)) {
          ++blipsLeftOut;
          continue;
        }
        put(record);
      }
    }
    while (mine != own.entities.end()) {
      put(*mine++);
    }
    merged.entities.resize(count);
  }

  bool CViewFrameMerger::Decode(
    const std::span<const std::uint8_t> own,
    const std::span<const std::uint8_t> team,
    const wire::SFrameCodec& codec,
    wire::SViewFrame& merged
  )
  {
    const wire::SViewFrame* ownFrame = nullptr;
    {
      SCFA_PROFILE_ZONE_NAMED("Merge::DecodeOwn");
      ownFrame = mOwn.Decode(own, codec);
    }
    if (ownFrame == nullptr) {
      return false;
    }
    if (team.empty()) {
      if (mHasTeam) {
        mTeam = CClientFrameWindow{}; // cut from the team: what it held of the team's view goes
        mHasTeam = false;
      }
      SCFA_PROFILE_ZONE_NAMED("Merge::MergeOwnOnly");
      Merge(*ownFrame, nullptr, mArmy, merged, mBlipsLeftOut);
      return true;
    }
    const wire::SViewFrame* teamFrame = nullptr;
    {
      SCFA_PROFILE_ZONE_NAMED("Merge::DecodeTeam");
      teamFrame = mTeam.Decode(team, codec);
    }
    if (teamFrame == nullptr) {
      return false;
    }
    mHasTeam = true;
    {
      SCFA_PROFILE_ZONE_NAMED("Merge::MergeOwnAndTeam");
      Merge(*ownFrame, teamFrame, mArmy, merged, mBlipsLeftOut);
    }
    return true;
  }

  std::size_t CViewFrameMerger::HeldRecords() const noexcept
  {
    const wire::SViewFrame* const own = mOwn.NewestFrame();
    const wire::SViewFrame* const team = mHasTeam ? mTeam.NewestFrame() : nullptr;
    return (own != nullptr ? own->entities.size() : 0u) + (team != nullptr ? team->entities.size() : 0u);
  }

  SFrameHashes CViewFrameMerger::HeldHashes() const noexcept
  {
    SFrameHashes hashes;
    if (const wire::SViewFrame* const own = mOwn.NewestFrame(); own != nullptr) {
      hashes.own = HashOfFrame(*own);
    }
    if (const wire::SViewFrame* const team = mHasTeam ? mTeam.NewestFrame() : nullptr; team != nullptr) {
      hashes.team = HashOfFrame(*team);
    }
    return hashes;
  }
} // namespace scfa::remote::client

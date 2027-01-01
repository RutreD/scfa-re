// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: see UiKeptBlocks.h.

#include "moho/ui/UiKeptBlocks.h"

#include <algorithm>
#include <utility>

namespace moho
{
  std::uint32_t gUiKeptFrame = kUiKeptFirstFrame;

  namespace
  {
    /**
     * Frames the key must hold before blocks are made: an animated clip or list would make them for one frame.
     */
    constexpr std::uint32_t kKeySettledFrames = 2u;

    std::uint32_t sEpoch = 1u;
    std::vector<std::uint8_t> sStale{0u}; // by block id; 0 is no block
    std::vector<std::uint32_t> sFreeIds;

    [[nodiscard]] std::uint32_t TakeId()
    {
      if (!sFreeIds.empty()) {
        const std::uint32_t id = sFreeIds.back();
        sFreeIds.pop_back();
        sStale[id] = 0u;
        return id;
      }
      sStale.push_back(0u);
      return static_cast<std::uint32_t>(sStale.size() - 1u);
    }
  } // namespace

  void UI_KeptBlockStale(
    const std::uint32_t id
  ) noexcept
  {
    if (id < sStale.size()) {
      sStale[id] = 1u;
    }
  }

  void UI_KeptBlocksStale() noexcept
  {
    ++sEpoch;
  }

  std::uint32_t UI_KeptEpoch() noexcept
  {
    return sEpoch;
  }

  UiKeptPlan::~UiKeptPlan()
  {
    Clear();
  }

  void UiKeptPlan::Release(
    Block& block
  )
  {
    if (block.id != 0u) {
      sFreeIds.push_back(block.id);
    }
    block = Block{};
  }

  void UiKeptPlan::Clear()
  {
    std::ranges::for_each(mBlocks, Release);
    std::ranges::for_each(mNew, Release);
    mBlocks.clear();
    mNew.clear();
    Release(mOpen);
    mCursor = 0u;
    mRecordUntil = 0u;
    mBuilt = false;
    mLoose = false;
    mChecked = nullptr;
  }

  void UiKeptPlan::Begin(
    const UiKeptKey& key,
    const std::uint32_t frame,
    const bool verify
  )
  {
    mFrame = frame;
    mVerify = verify;
    mCompared = 0u;
    if (!(key == mKey)) {
      Clear();
      mKey = key;
      mKeySince = frame;
    } else if (mBuilt && mLoose && frame - mBuiltFrame >= kRebuildFrames) {
      Clear();
    }
    mCursor = 0u;
    mRecordUntil = 0u;
    if (!mBuilt && frame - mKeySince >= kKeySettledFrames) {
      mBuilt = true;
      mBuiltFrame = frame;
      mRecordUntil = static_cast<std::size_t>(-1);
    }
  }

  std::size_t UiKeptPlan::Next(
    const std::size_t index,
    UiKeptClient& client
  )
  {
    if (mChecked != nullptr) {
      if (index < mCheckedEnd) {
        return index; // ui_KeptBlocksVerify: inside the block being compared
      }
      EndCheck(client);
    }
    while (mCursor < mBlocks.size() && mBlocks[mCursor].begin < index) {
      Release(mBlocks[mCursor++]);
    }
    if (mCursor >= mBlocks.size() || mBlocks[mCursor].begin != index) {
      return index;
    }
    Block& block = mBlocks[mCursor++];
    // the epoch may have moved since Begin: drawing a control can start a texture atlas over
    if (sStale[block.id] == 0u && sEpoch == mKey.epoch && client.Usable(*block.content)) {
      Close();
      if (mVerify) {
        mNew.push_back(std::move(block));
        block.id = 0u;
        mChecked = mNew.back().content.get();
        mCheckedAt = 0u;
        mCheckedEnd = mNew.back().end;
        mCheckedId = mNew.back().id;
        return index;
      }
      client.Draw(*block.content);
      const std::size_t end = block.end;
      mNew.push_back(std::move(block));
      block.id = 0u;
      return end;
    }
    mRecordUntil = std::max(mRecordUntil, block.end);
    Release(block);
    return index;
  }

  void UiKeptPlan::Close()
  {
    if (mOpen.id == 0u) {
      return;
    }
    if (mOpen.controls >= kLeastControls) {
      mNew.push_back(std::move(mOpen));
      mOpen = Block{};
    } else {
      mLoose = true;
      Release(mOpen);
    }
  }

  void UiKeptPlan::Visited(
    const std::size_t index,
    std::uint32_t& block,
    const std::uint32_t changed,
    const bool keepable,
    UiKeptClient& client
  )
  {
    if (mChecked != nullptr) {
      if (!keepable || !client.Matches(*mChecked, mCheckedAt)) {
        Mismatched();
      } else {
        ++mCompared;
      }
      return;
    }
    const bool settled = mFrame - changed >= kSettledFrames;
    if (index >= mRecordUntil || !settled || !keepable) {
      mLoose = mLoose || settled;
      Close();
      return;
    }
    if (mOpen.id != 0u && !client.Append(*mOpen.content)) {
      Close();
    }
    if (mOpen.id == 0u) {
      mOpen.content = client.Make();
      if (mOpen.content == nullptr || !client.Append(*mOpen.content)) {
        mOpen = Block{};
        return;
      }
      mOpen.id = TakeId();
      mOpen.begin = index;
      mOpen.controls = 0u;
    }
    mOpen.end = index + 1u;
    ++mOpen.controls;
    block = mOpen.id;
  }

  void UiKeptPlan::Mismatched()
  {
    ++mMismatches;
    UI_KeptBlockStale(mCheckedId);
    mChecked = nullptr;
  }

  void UiKeptPlan::EndCheck(
    UiKeptClient& client
  )
  {
    if (mChecked != nullptr && !client.Complete(*mChecked, mCheckedAt)) {
      Mismatched();
    }
    mChecked = nullptr;
  }

  void UiKeptPlan::End(
    UiKeptClient& client
  )
  {
    EndCheck(client);
    Close();
    for (; mCursor < mBlocks.size(); ++mCursor) {
      Release(mBlocks[mCursor]);
    }
    mBlocks.clear();
    std::swap(mBlocks, mNew);
  }
} // namespace moho

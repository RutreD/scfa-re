// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "remote/FrameWindow.h"

#include <algorithm>
#include <utility>

#include "remote/wire/BitStream.h"

// Added in our engine implementation, server mode: see FrameWindow.h.

namespace scfa::remote
{
  const wire::SViewFrame* CServerFrameWindow::Baseline() const noexcept
  {
    if (mAcked == wire::kNoBaseline || mFrames.empty() || mFrames.front().frameId != mAcked) {
      return nullptr;
    }
    return &mFrames.front();
  }

  void CServerFrameWindow::Sent(
    const wire::SViewFrame& frame
  )
  {
    if (mSentAny && Baseline() == nullptr) {
      ++mFullFrames;
    }
    mSentAny = true;
    mFrames.push_back(frame);
    // The cap: past it the oldest frame goes, and with it, once it is the acknowledged one, the
    // baseline (the next frame then goes in full).
    while (mFrames.size() > kMaxFrames) {
      mFrames.pop_front();
    }
  }

  void CServerFrameWindow::Ack(
    const std::uint32_t frameId
  )
  {
    if (mAcked != wire::kNoBaseline && frameId <= mAcked) {
      return; // late or repeated: frame ids only grow
    }
    const auto found = std::find_if(mFrames.begin(), mFrames.end(), [frameId](const wire::SViewFrame& frame) {
      return frame.frameId == frameId;
    });
    if (found == mFrames.end()) {
      return; // no longer kept
    }
    mAcked = frameId;
    mFrames.erase(mFrames.begin(), found); // older frames are no baseline any more
  }

  void CClientFrameWindow::DropOldest()
  {
    mSpare = std::move(mFrames.front().entities);
    mFrames.pop_front();
  }

  const wire::SViewFrame* CClientFrameWindow::Decode(
    const std::span<const std::uint8_t> bytes,
    const wire::SFrameCodec& codec
  )
  {
    const std::uint32_t baselineId = wire::PeekFrameBaseline(bytes);
    const wire::SViewFrame* baseline = nullptr;
    if (baselineId != wire::kNoBaseline) {
      const auto found = std::find_if(mFrames.begin(), mFrames.end(), [baselineId](const wire::SViewFrame& frame) {
        return frame.frameId == baselineId;
      });
      if (found == mFrames.end()) {
        return nullptr;
      }
      baseline = &*found;
    }
    // A big map's frame is megabytes (every tree and wreck is a record), so it's written over a dropped one's records:
    // a fresh buffer of that size each beat costs more than the decoding.
    wire::BitReader reader(bytes);
    wire::SViewFrame decoded{};
    decoded.entities = std::exchange(mSpare, {});
    if (!wire::DecodeFrame(reader, baseline, codec, decoded)) {
      mSpare = std::move(decoded.entities);
      return nullptr;
    }
    if (baseline == nullptr && !mFrames.empty() && decoded.frameId <= mFrames.back().frameId) {
      // A whole frame whose id restarts replaces all the client held (plan WP13.6: a player moved to the observer view
      // gets that view's frames, which start at 1). One whose id goes on leaves the older frames: the server sends
      // whole frames until an acknowledgement comes back, then encodes against the frame acknowledged, which arrived
      // before the whole frames that followed it.
      mFrames.clear();
    }
    // The server took an acknowledgement of the baseline, and takes no older one after it: what came before is done.
    while (baselineId != wire::kNoBaseline && mFrames.front().frameId < baselineId) {
      DropOldest();
    }
    while (mFrames.size() >= kMaxFrames) {
      DropOldest();
    }
    // Kept in id order: a frame that arrives late still goes before newer ones.
    const auto at = std::upper_bound(
      mFrames.begin(), mFrames.end(), decoded.frameId, [](const std::uint32_t id, const wire::SViewFrame& frame) {
      return id < frame.frameId;
    }
    );
    return &*mFrames.insert(at, std::move(decoded));
  }
} // namespace scfa::remote

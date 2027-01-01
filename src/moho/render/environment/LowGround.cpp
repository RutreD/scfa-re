// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/render/environment/LowGround.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>

namespace moho
{
  namespace
  {
    constexpr std::int32_t kBlock = 64;
    constexpr float kSamplesPerUnit = 128.0f;

    /**
     * The block a map position lies in; positions off the map read the block at its edge.
     */
    [[nodiscard]] std::int32_t BlockAt(
      const float position,
      const std::int32_t blocks
    )
    {
      const float last = static_cast<float>(blocks - 1);
      return static_cast<std::int32_t>(std::clamp(std::floor(position / static_cast<float>(kBlock)), 0.0f, last));
    }
  } // namespace

  void LowGround::Build(
    const std::uint16_t* const samples,
    const std::int32_t width,
    const std::int32_t height
  )
  {
    mLowest.clear();
    mAcross = 0;
    mDown = 0;
    if (samples == nullptr || width < 1 || height < 1) {
      return;
    }
    mAcross = (width + kBlock - 1) / kBlock;
    mDown = (height + kBlock - 1) / kBlock;
    mLowest.assign(
      static_cast<std::size_t>(mAcross) * static_cast<std::size_t>(mDown), std::numeric_limits<std::uint16_t>::max()
    );
    for (std::int32_t z = 0; z < height; ++z) {
      const std::uint16_t* const row = samples + static_cast<std::size_t>(z) * static_cast<std::size_t>(width);
      std::uint16_t* const blocks =
        mLowest.data() + static_cast<std::size_t>(z / kBlock) * static_cast<std::size_t>(mAcross);
      for (std::int32_t block = 0; block < mAcross; ++block) {
        const std::uint16_t* const first = row + static_cast<std::size_t>(block) * kBlock;
        const std::uint16_t* const last = row + std::min((block + 1) * kBlock, width);
        std::uint16_t lowest = blocks[block];
        for (const std::uint16_t* sample = first; sample != last; ++sample) {
          lowest = std::min(lowest, *sample);
        }
        blocks[block] = lowest;
      }
    }
  }

  bool LowGround::MayShowBelow(
    const float level,
    const std::array<float, 3>& eye,
    const std::array<std::array<float, 3>, 4>& corners
  ) const
  {
    if (mLowest.empty() || !(eye[1] > level)) {
      return true;
    }
    float low[2] = {std::numeric_limits<float>::max(), std::numeric_limits<float>::max()};
    float high[2] = {std::numeric_limits<float>::lowest(), std::numeric_limits<float>::lowest()};
    for (const std::array<float, 3>& corner : corners) {
      if (!(corner[1] < 0.0f)) {
        return true;
      }
      const float along = (level - eye[1]) / corner[1];
      const float x = eye[0] + corner[0] * along;
      const float z = eye[2] + corner[2] * along;
      if (!std::isfinite(x) || !std::isfinite(z)) {
        return true;
      }
      low[0] = std::min(low[0], x);
      low[1] = std::min(low[1], z);
      high[0] = std::max(high[0], x);
      high[1] = std::max(high[1], z);
    }
    // One unit more on every side: a block's last cell slopes towards the next block's first sample.
    const std::int32_t firstX = BlockAt(low[0] - 1.0f, mAcross);
    const std::int32_t lastX = BlockAt(high[0] + 1.0f, mAcross);
    const std::int32_t firstZ = BlockAt(low[1] - 1.0f, mDown);
    const std::int32_t lastZ = BlockAt(high[1] + 1.0f, mDown);
    for (std::int32_t z = firstZ; z <= lastZ; ++z) {
      for (std::int32_t x = firstX; x <= lastX; ++x) {
        const std::size_t block =
          static_cast<std::size_t>(z) * static_cast<std::size_t>(mAcross) + static_cast<std::size_t>(x);
        if (static_cast<float>(mLowest[block]) < level * kSamplesPerUnit) {
          return true;
        }
      }
    }
    return false;
  }
} // namespace moho

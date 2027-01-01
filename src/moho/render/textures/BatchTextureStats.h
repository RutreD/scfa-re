// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (issue #467).
//
// What the interface's images cost: with SCFA_GPU_PROFILE=<frames> set, every profile block gets one `uitex` line
// with the image files loaded (count and load time, since the start and since the last block, interface images under
// /textures/ui apart), the images held in memory, the bytes held twice by byte-identical images under different
// names, and the image atlases they are drawn from. Without the variable each call is one test of the profiler's
// cached flag.

#include <cstdint>
#include <string_view>

namespace moho
{
  struct SBatchTextureData;

  namespace batch_texture_stats
  {
    /**
     * True when the stats are kept (SCFA_GPU_PROFILE is set).
     */
    [[nodiscard]] bool Enabled() noexcept;

    /**
     * An image file was read and decoded for `owner` (a new file texture), taking `ticks` of the profiler's clock.
     */
    void OnLoaded(const void* owner, std::string_view path, const SBatchTextureData& data, std::int64_t ticks);

    /**
     * The file texture `owner` was deleted.
     */
    void OnDeleted(const void* owner) noexcept;

    /**
     * An image atlas of `bytes` bytes was made, or deleted (`bytes` negative).
     */
    void OnAtlas(std::int64_t bytes) noexcept;

    /**
     * A picture the UI drew on the CPU in `ticks` (`late`: when its texels were first read), or one it left undrawn
     * for the GPU (`ticks` < 0). Added in our engine implementation.
     */
    void OnPicture(std::int64_t ticks, bool late) noexcept;
  } // namespace batch_texture_stats
} // namespace moho

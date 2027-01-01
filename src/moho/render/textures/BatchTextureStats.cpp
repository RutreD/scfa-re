// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/render/textures/BatchTextureStats.h"

#include <cctype>
#include <cstddef>
#include <map>
#include <mutex>
#include <unordered_map>
#include <utility>

#include "scfa/core/utils/Logging.h"
#include "scfa/gal/RenderProfiler.h"
#include "moho/render/textures/SBatchTextureData.h"

namespace moho::batch_texture_stats
{
  namespace
  {
    struct Totals
    {
      std::uint64_t loads = 0;
      std::uint64_t bytes = 0;
      std::int64_t ticks = 0;
    };

    struct Live
    {
      std::uint64_t hash = 0;
      std::uint64_t bytes = 0;
      bool interfaceImage = false;
    };

    struct State
    {
      std::mutex lock;
      Totals all;          // since the start
      Totals ui;           // since the start, /textures/ui only
      Totals allSinceLast; // since the last report
      Totals uiSinceLast;
      std::unordered_map<const void*, Live> live;
      std::int64_t atlases = 0;
      std::int64_t atlasBytes = 0;
      std::uint64_t pictures = 0; // drawn on the CPU (moho/ui/UiArt.h), since the start
      std::uint64_t latePictures = 0;
      std::uint64_t deferredPictures = 0;
      std::int64_t pictureTicks = 0;
      bool hooked = false;
    };

    State& Get()
    {
      // Never destroyed: the texture caches (CD3DFileBatchTexture.cpp's sTextureMap and sFileTextures) and the
      // batcher release their images during static destruction at exit, after a function-local State would be gone,
      // and each release reports here.
      static State* const state = new State();
      return *state;
    }

    [[nodiscard]] bool IsInterfaceImage(
      const std::string_view path
    ) noexcept
    {
      constexpr std::string_view kPrefix = "/textures/ui/";
      std::size_t start = 0;
      while (start < path.size() && (path[start] == '/' || path[start] == '\\')) {
        ++start;
      }
      if (start == 0U || path.size() - start + 1U < kPrefix.size()) {
        return false;
      }
      for (std::size_t i = 1; i < kPrefix.size(); ++i) {
        char c = path[start + i - 1U];
        c = c == '\\' ? '/' : static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (c != kPrefix[i]) {
          return false;
        }
      }
      return true;
    }

    /**
     * FNV-1a over the size and the DXT5 blocks: equal for byte-identical images.
     */
    [[nodiscard]] std::uint64_t HashImage(
      const SBatchTextureData& data
    ) noexcept
    {
      std::uint64_t hash = 14695981039346656037ULL;
      const auto mix = [&hash](const std::uint8_t byte) {
        hash ^= byte;
        hash *= 1099511628211ULL;
      };
      for (int shift = 0; shift < 32; shift += 8) {
        mix(static_cast<std::uint8_t>(data.mWidth >> shift));
        mix(static_cast<std::uint8_t>(data.mHeight >> shift));
      }
      for (const std::uint8_t byte : data.mDxt5Blocks) {
        mix(byte);
      }
      return hash;
    }

    [[nodiscard]] double Megabytes(
      const std::uint64_t bytes
    ) noexcept
    {
      return static_cast<double>(bytes) / (1024.0 * 1024.0);
    }

    void Report(
      double /*frames*/
    )
    {
      State& state = Get();
      std::lock_guard<std::mutex> scoped(state.lock);

      std::uint64_t liveCount = 0;
      std::uint64_t liveBytes = 0;
      std::uint64_t uiCount = 0;
      std::uint64_t uiBytes = 0;
      // (hash, bytes) -> images, interface images among them
      std::map<std::pair<std::uint64_t, std::uint64_t>, std::pair<std::uint64_t, std::uint64_t>> groups;
      for (const auto& [owner, image] : state.live) {
        (void)owner;
        ++liveCount;
        liveBytes += image.bytes;
        if (image.interfaceImage) {
          ++uiCount;
          uiBytes += image.bytes;
        }
        auto& group = groups[{image.hash, image.bytes}];
        ++group.first;
        group.second += image.interfaceImage ? 1U : 0U;
      }
      std::uint64_t copies = 0;
      std::uint64_t copyBytes = 0;
      std::uint64_t uiCopies = 0;
      std::uint64_t uiCopyBytes = 0;
      for (const auto& [key, group] : groups) {
        if (group.first > 1U) {
          copies += group.first - 1U;
          copyBytes += (group.first - 1U) * key.second;
        }
        if (group.second > 1U) {
          uiCopies += group.second - 1U;
          uiCopyBytes += (group.second - 1U) * key.second;
        }
      }

      const auto ms = [](const std::int64_t ticks) {
        return scfa::gal::RenderProfiler::TicksToMilliseconds(ticks);
      };
      scfa::Logf(
        "uitex loads %llu in %.1f ms (ui %llu in %.1f ms), since last %llu in %.1f ms (ui %llu in %.1f ms); "
        "held %llu images %.2f MB (ui %llu %.2f MB); identical copies %llu %.2f MB (ui %llu %.2f MB); "
        "atlases %lld %.2f MB; pictures drawn %llu in %.1f ms (%llu when first read), left to the GPU %llu",
        static_cast<unsigned long long>(state.all.loads),
        ms(state.all.ticks),
        static_cast<unsigned long long>(state.ui.loads),
        ms(state.ui.ticks),
        static_cast<unsigned long long>(state.allSinceLast.loads),
        ms(state.allSinceLast.ticks),
        static_cast<unsigned long long>(state.uiSinceLast.loads),
        ms(state.uiSinceLast.ticks),
        static_cast<unsigned long long>(liveCount),
        Megabytes(liveBytes),
        static_cast<unsigned long long>(uiCount),
        Megabytes(uiBytes),
        static_cast<unsigned long long>(copies),
        Megabytes(copyBytes),
        static_cast<unsigned long long>(uiCopies),
        Megabytes(uiCopyBytes),
        static_cast<long long>(state.atlases),
        Megabytes(static_cast<std::uint64_t>(state.atlasBytes > 0 ? state.atlasBytes : 0)),
        static_cast<unsigned long long>(state.pictures),
        ms(state.pictureTicks),
        static_cast<unsigned long long>(state.latePictures),
        static_cast<unsigned long long>(state.deferredPictures)
      );
      state.allSinceLast = {};
      state.uiSinceLast = {};
    }

    /**
     * The profiler's report hooks are added and run on the main thread, where the image atlases are made; loads may
     * come from the loader thread and only add to the totals.
     */
    void HookReport(
      State& state
    )
    {
      if (!state.hooked) {
        state.hooked = true;
        scfa::gal::RenderProfiler::Get().AddReportHook(&Report);
      }
    }
  } // namespace

  bool Enabled() noexcept
  {
    return scfa::gal::RenderProfiler::Enabled();
  }

  void OnLoaded(
    const void* const owner,
    const std::string_view path,
    const SBatchTextureData& data,
    const std::int64_t ticks
  )
  {
    if (!Enabled()) {
      return;
    }
    const bool interfaceImage = IsInterfaceImage(path);
    const std::uint64_t bytes = data.mDxt5Blocks.size();
    const std::uint64_t hash = HashImage(data);

    State& state = Get();
    std::lock_guard<std::mutex> scoped(state.lock);
    for (Totals* totals : {&state.all, &state.allSinceLast}) {
      ++totals->loads;
      totals->bytes += bytes;
      totals->ticks += ticks;
    }
    if (interfaceImage) {
      for (Totals* totals : {&state.ui, &state.uiSinceLast}) {
        ++totals->loads;
        totals->bytes += bytes;
        totals->ticks += ticks;
      }
    }
    state.live[owner] = Live{hash, bytes, interfaceImage};
  }

  void OnDeleted(
    const void* const owner
  ) noexcept
  {
    if (!Enabled()) {
      return;
    }
    State& state = Get();
    std::lock_guard<std::mutex> scoped(state.lock);
    state.live.erase(owner);
  }

  void OnAtlas(
    const std::int64_t bytes
  ) noexcept
  {
    if (!Enabled()) {
      return;
    }
    State& state = Get();
    std::lock_guard<std::mutex> scoped(state.lock);
    HookReport(state);
    state.atlases += bytes >= 0 ? 1 : -1;
    state.atlasBytes += bytes;
  }

  void OnPicture(
    const std::int64_t ticks,
    const bool late
  ) noexcept
  {
    if (!Enabled()) {
      return;
    }
    State& state = Get();
    std::lock_guard<std::mutex> scoped(state.lock);
    if (ticks < 0) {
      ++state.deferredPictures;
      return;
    }
    ++state.pictures;
    state.latePictures += late ? 1u : 0u;
    state.pictureTicks += ticks;
  }
} // namespace moho::batch_texture_stats

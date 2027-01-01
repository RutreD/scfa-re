// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

#include <d3d12.h>
#include <wrl/client.h>

namespace scfa::gal::d3d12
{
  /**
   * Added in our engine implementation (see scfa/gal/PipelineDiskCache.h): an
   * ID3D12PipelineLibrary backed by one file in the shader cache directory. `Load` returns
   * a pipeline stored by an earlier session (the library checks that the description
   * matches), `Store` adds one created in this session. New pipelines are written out once
   * `kQuietSeconds` pass without another (`OnFrame`, once a frame), every `kSaveEvery`
   * stores, and on `Close`, so a session that ends without a clean shutdown keeps what it
   * compiled. A save runs on a thread of its own, which `Close` waits for; one that failed is made
   * again. A file from another driver or adapter is dropped and the library starts empty.
   */
  class PipelineCache
  {
  public:
    void Open(ID3D12Device* device, const std::string& directory);
    void Close() noexcept;

    [[nodiscard]] bool IsOpen() const noexcept
    {
      return mLibrary != nullptr;
    }

    /**
     * A stored pipeline for `key` whose description is `desc`, or null.
     */
    [[nodiscard]] Microsoft::WRL::ComPtr<ID3D12PipelineState>
    Load(std::uint64_t key, const D3D12_GRAPHICS_PIPELINE_STATE_DESC& desc);

    void Store(std::uint64_t key, ID3D12PipelineState* pipeline);

    /**
     * Once a frame: writes the unsaved pipelines once none was added for `kQuietSeconds`.
     */
    void OnFrame();

  private:
    static constexpr std::uint32_t kSaveEvery = 64;
    static constexpr std::uint64_t kQuietSeconds = 5;

    /**
     * Serializes the library and writes the file; a failure waits in the file for `TakeFailedSave`.
     */
    void Save() noexcept;

    /**
     * Under `lock` of mMutex, which it ends: starts the thread of one save.
     */
    void SaveBehind(std::unique_lock<std::mutex>& lock) noexcept;

    /**
     * Under mMutex: the pipelines of a save that failed count as unsaved again.
     */
    void TakeFailedSave();

    Microsoft::WRL::ComPtr<ID3D12PipelineLibrary> mLibrary;
    std::vector<std::uint8_t> mBlob; // the loaded library's backing store; must outlive mLibrary
    std::string mPath;
    std::uint32_t mLoaded = 0;
    std::uint32_t mStored = 0;
    std::uint32_t mUnsaved = 0;
    std::uint64_t mLastStoreTick = 0; // GetTickCount64 of the last Store
    bool mFailureLogged = false;
    std::mutex mMutex; // the counters below; Load and Store also run on the pipeline workers (ren_AsyncPipelines)
    std::atomic<bool> mSaving{false}; // one save at a time, serialized outside mMutex
  };
} // namespace scfa::gal::d3d12

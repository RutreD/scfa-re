// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (see PipelineCacheD3D12.h).

#include "scfa/gal/backends/d3d12/PipelineCacheD3D12.h"

#include <Windows.h>

#include <cwchar>
#include <iterator>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>

#include "scfa/core/memory/MemoryRefusal.h"
#include "scfa/core/utils/Logging.h"
#include "scfa/gal/PipelineDiskCache.h"
#include "scfa/gal/backends/common/SnapshotFile.h"

namespace scfa::gal::d3d12
{
  namespace
  {
    constexpr const char* kFileName = "pipelines-d3d12.bin";

    /**
     * Written on detached threads, and the last time on the thread that closes the cache.
     */
    backend::SnapshotFile gFile;

    [[nodiscard]] bool StartupFlagDisables()
    {
      const wchar_t* const commandLine = ::GetCommandLineW();
      return commandLine != nullptr && std::wcsstr(commandLine, L"/nopipelinecache") != nullptr;
    }

    /**
     * @return The file, empty where there is none to use; nothing when it was refused memory (issue #1415).
     */
    [[nodiscard]] std::optional<std::vector<std::uint8_t>> ReadFileBytes(
      const std::string& path
    )
    {
      std::vector<std::uint8_t> bytes;
      // FILE_SHARE_DELETE: another game process can replace the file (its MoveFileEx) while this one reads it.
      HANDLE const file = ::CreateFileA(
        path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0U, nullptr
      );
      if (file == INVALID_HANDLE_VALUE) {
        return bytes;
      }
      LARGE_INTEGER size{};
      if (::GetFileSizeEx(file, &size) && size.QuadPart > 0 && size.QuadPart < (512LL << 20)) {
        if (!scfa::ResizeRefusable(scfa::RefusableRequest::CacheFile, bytes, static_cast<std::size_t>(size.QuadPart))) {
          ::CloseHandle(file);
          return std::nullopt;
        }
        DWORD read = 0U;
        if (!::ReadFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &read, nullptr) || read != bytes.size()) {
          bytes.clear();
        }
      }
      ::CloseHandle(file);
      return bytes;
    }

    /**
     * Temporary files a process left when it ended mid-write (`<file>.<number>.tmp`). Only ones untouched for ten
     * minutes: another game process may be writing its own right now.
     */
    void RemoveStaleTemporaries(
      const std::string& path
    )
    {
      const std::string folder = path.substr(0U, path.find_last_of("\\/") + 1U);
      WIN32_FIND_DATAA found{};
      HANDLE const search = ::FindFirstFileA((path + ".*.tmp").c_str(), &found);
      if (search == INVALID_HANDLE_VALUE) {
        return;
      }
      FILETIME now{};
      ::GetSystemTimeAsFileTime(&now);
      const auto ticks = [](const FILETIME& time) {
        return (static_cast<std::uint64_t>(time.dwHighDateTime) << 32U) | time.dwLowDateTime;
      };
      constexpr std::uint64_t kTenMinutes = 10ULL * 60ULL * 10000000ULL; // in 100 ns units
      do {
        if (ticks(now) - ticks(found.ftLastWriteTime) > kTenMinutes) {
          (void)::DeleteFileA((folder + found.cFileName).c_str());
        }
      } while (::FindNextFileA(search, &found));
      ::FindClose(search);
    }

    void PipelineName(
      const std::uint64_t key,
      wchar_t (&name)[20]
    )
    {
      std::swprintf(name, std::size(name), L"%016llx", static_cast<unsigned long long>(key));
    }
  } // namespace

  void PipelineCache::Open(
    ID3D12Device* const device,
    const std::string& directory
  )
  {
    Close();
    if (!gPipelineDiskCache || StartupFlagDisables()) {
      gPipelineDiskCache = false;
      scfa::Logf("D3D12: pipeline cache off");
      return;
    }
    if (device == nullptr || directory.empty()) {
      return;
    }
    Microsoft::WRL::ComPtr<ID3D12Device1> device1;
    if (FAILED(device->QueryInterface(IID_PPV_ARGS(&device1)))) {
      scfa::Logf("D3D12: pipeline cache unavailable (no ID3D12Device1)");
      return;
    }

    mPath = directory + kFileName;
    RemoveStaleTemporaries(mPath);
    if (std::optional<std::vector<std::uint8_t>> bytes = ReadFileBytes(mPath); bytes.has_value()) {
      mBlob = std::move(*bytes);
    } else {
      scfa::Warnf("D3D12: no memory to read pipeline cache %s; this session leaves it as it is", mPath.c_str());
      mPath.clear(); // Save writes nothing
    }
    HRESULT result = E_FAIL;
    if (!mBlob.empty()) {
      result = device1->CreatePipelineLibrary(mBlob.data(), mBlob.size(), IID_PPV_ARGS(&mLibrary));
      if (FAILED(result)) {
        // Another driver or adapter (D3D12_ERROR_DRIVER_VERSION_MISMATCH, ..._ADAPTER_NOT_FOUND)
        // or a damaged file: start over.
        scfa::Logf(
          "D3D12: pipeline cache %s not usable (HRESULT 0x%08lX); starting empty",
          mPath.c_str(),
          static_cast<unsigned long>(result)
        );
        mBlob.clear();
        if (result == E_OUTOFMEMORY) {
          mPath.clear(); // the file is good: Save writes nothing over it (issue #1415)
        }
      }
    }
    if (mLibrary == nullptr) {
      result = device1->CreatePipelineLibrary(nullptr, 0U, IID_PPV_ARGS(&mLibrary));
      if (FAILED(result)) {
        scfa::Logf("D3D12: pipeline cache unavailable (HRESULT 0x%08lX)", static_cast<unsigned long>(result));
        mLibrary.Reset();
        return;
      }
    }
    if (!mPath.empty()) {
      scfa::Logf("D3D12: pipeline cache %s (%zu KB)", mPath.c_str(), mBlob.size() / 1024U);
    }
  }

  void PipelineCache::Close() noexcept
  {
    // A save on another thread reads the library. At process exit that thread may be gone already, so the wait ends.
    for (int waited = 0; mSaving && waited < 5000; ++waited) {
      ::Sleep(1);
    }
    const std::lock_guard<std::mutex> lock(mMutex);
    if (mLibrary != nullptr) {
      try {
        const scfa::MayBeRefused without(scfa::RefusableRequest::CacheFile);
        TakeFailedSave();
        if (mUnsaved != 0U) {
          mUnsaved = 0U;
          Save(); // the process may exit right after; write before returning
          TakeFailedSave();
        }
        scfa::Logf("D3D12: pipeline cache: %u loaded, %u new", mLoaded, mStored);
      } catch (...) {}
    }
    mLibrary.Reset();
    mBlob.clear();
    mLoaded = 0U;
    mStored = 0U;
    mUnsaved = 0U;
  }

  Microsoft::WRL::ComPtr<ID3D12PipelineState> PipelineCache::Load(
    const std::uint64_t key,
    const D3D12_GRAPHICS_PIPELINE_STATE_DESC& desc
  )
  {
    Microsoft::WRL::ComPtr<ID3D12PipelineState> pipeline;
    // The library synchronizes itself (except two threads loading the same pipeline, which the device's pending
    // list rules out): the driver's load runs unlocked, so a slow one on a worker never holds the render thread.
    if (mLibrary == nullptr || !gPipelineDiskCache) {
      return pipeline;
    }
    wchar_t name[20]{};
    PipelineName(key, name);
    // E_INVALIDARG: not stored, or stored with a different description.
    if (SUCCEEDED(mLibrary->LoadGraphicsPipeline(name, &desc, IID_PPV_ARGS(&pipeline)))) {
      const std::lock_guard<std::mutex> lock(mMutex);
      ++mLoaded;
    } else {
      pipeline.Reset();
    }
    return pipeline;
  }

  void PipelineCache::Store(
    const std::uint64_t key,
    ID3D12PipelineState* const pipeline
  )
  {
    if (mLibrary == nullptr || !gPipelineDiskCache || pipeline == nullptr) {
      return;
    }
    wchar_t name[20]{};
    PipelineName(key, name);
    // Fails for a name already taken (a key hash collision); that pipeline is just not kept.
    if (SUCCEEDED(mLibrary->StorePipeline(name, pipeline))) {
      std::unique_lock<std::mutex> lock(mMutex);
      ++mStored;
      mLastStoreTick = ::GetTickCount64();
      if (++mUnsaved >= kSaveEvery && !mSaving) {
        SaveBehind(lock);
      }
    }
  }

  void PipelineCache::OnFrame()
  {
    // A worker saving holds the lock: this frame doesn't wait for it.
    std::unique_lock<std::mutex> lock(mMutex, std::try_to_lock);
    if (!lock.owns_lock()) {
      return;
    }
    TakeFailedSave();
    if (
      mUnsaved == 0U || mLibrary == nullptr || mSaving || ::GetTickCount64() - mLastStoreTick < kQuietSeconds * 1000U
    ) {
      return;
    }
    SaveBehind(lock);
  }

  void PipelineCache::SaveBehind(
    std::unique_lock<std::mutex>& lock
  ) noexcept
  {
    mSaving = true;
    mUnsaved = 0U;
    lock.unlock(); // a Load or Store never waits for a save
    // The library's serialization took 17 ms of a frame: it runs on a thread of its own, and Close waits for it.
    try {
      const scfa::MayBeRefused without(scfa::RefusableRequest::CacheFile);
      std::thread([this] {
        Save();
        mSaving = false;
      }).detach();
    } catch (...) {
      gFile.NoteFailure();
      mSaving = false;
    }
  }

  void PipelineCache::TakeFailedSave()
  {
    if (!gFile.TakeFailure()) {
      return;
    }
    ++mUnsaved;
    mLastStoreTick = ::GetTickCount64(); // the next try waits its quiet seconds too
    if (!mFailureLogged) {
      mFailureLogged = true;
      scfa::Warnf("D3D12: pipeline cache %s can't be written; it is tried again", mPath.c_str());
    }
  }

  void PipelineCache::Save() noexcept
  {
    try {
      const scfa::MayBeRefused without(scfa::RefusableRequest::CacheFile);
      // The library is free-threaded: a worker can store a pipeline between the size and the copy, and Serialize
      // then refuses the smaller buffer. Measure again.
      for (int attempt = 0; attempt < 3; ++attempt) {
        const SIZE_T size = mLibrary->GetSerializedSize();
        if (size == 0U || mPath.empty()) {
          return;
        }
        std::vector<std::uint8_t> bytes(size);
        if (FAILED(mLibrary->Serialize(bytes.data(), size))) {
          continue;
        }
        (void)gFile.Write(mPath, bytes, gFile.NextSnapshot());
        return;
      }
    } catch (...) {
      // Out of memory: a failed save as any other.
    }
    gFile.NoteFailure();
  }
} // namespace scfa::gal::d3d12

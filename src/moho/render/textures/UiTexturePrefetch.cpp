// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/render/textures/UiTexturePrefetch.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <string>
#include <system_error>
#include <thread>
#include <typeinfo>
#include <unordered_set>
#include <utility>
#include <vector>

#include "moho/console/CConCommand.h"
#include "moho/core/CpuBudget.h"
#include "moho/render/textures/SBatchTextureData.h"
#include "moho/resource/ResourceManager.h"
#include "moho/serialization/PrefetchHandleBase.h"
#include "scfa/core/memory/MemoryRefusal.h"
#include "scfa/core/reflection/Reflection.h"
#include "scfa/core/utils/LocalCache.h"
#include "scfa/core/utils/Logging.h"
#include "scfa/gal/Device.hpp"
#include "scfa/gal/GpuDriven.h"

namespace moho
{
  bool ui_TexturePrefetch = true;

  TConVar<bool> gTConVar_ui_TexturePrefetch(
    "ui_TexturePrefetch",
    "Interface: 1 (default) reads and decodes the images the interface loaded in the last games and menu visits ahead "
    "of time: the battle interface's while the next game loads, the menus' as they start (Direct3D 11 and 12 and "
    "Vulkan, with 4 or more CPUs); 0 leaves them to the main thread as the interface asks for them.",
    &ui_TexturePrefetch
  );

  namespace
  {
    using ImageList = ui_texture_prefetch::ImageList;

    /**
     * One list: its file, what it was given to prefetch and what its interface loaded.
     */
    struct Scene
    {
      const char* file;
      const char* name;
      std::vector<PrefetchHandleBase> handles{}; // what the prefetch worker was given
      std::unordered_set<std::string> queued{};  // their paths
      std::vector<std::string> recorded{};       // what was loaded, in the order it was first asked for
      std::unordered_set<std::string> recordedSet{};
      std::size_t prefetchedHits = 0U; // recorded images that had been queued
      bool recording = false;
    };

    struct PrefetchState
    {
      std::mutex lock;
      Scene game{"ui-textures.txt", "battle interface, first seconds"};
      Scene late{"ui-textures-late.txt", "battle interface, later"};
      Scene menu{"ui-textures-menu.txt", "menus"};
      std::atomic<bool> timing{false}; // the battle interface's first seconds are being recorded
      std::chrono::steady_clock::time_point since;
    };

    /**
     * Never freed: the prefetch handles must not outlive the resource manager at exit.
     */
    PrefetchState& State()
    {
      static PrefetchState* const state = new PrefetchState();
      return *state;
    }

    [[nodiscard]] std::string ListPath(
      const Scene& scene
    )
    {
      const std::string& directory = scfa::LocalCacheDirectory();
      return directory.empty() ? std::string() : directory + scene.file;
    }

    [[nodiscard]] std::string Lowered(
      const std::string_view path
    )
    {
      std::string lowered(path);
      std::transform(lowered.begin(), lowered.end(), lowered.begin(), [](const char c) {
        return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
      });
      return lowered;
    }

    [[nodiscard]] ImageList ReadList(
      const std::string& path
    )
    {
      std::ifstream file(path, std::ios::binary);
      const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
      return ui_texture_prefetch::ParseList(text);
    }

    /**
     * Written whole and then renamed, so a reader never sees half a list.
     */
    void WriteListNow(
      const std::string& path,
      const std::vector<std::string>& recorded
    )
    {
      const std::string text = ui_texture_prefetch::NextList(ReadList(path), recorded, ui_texture_prefetch::kListLimit);
      const std::string temporary = path + ".tmp";
      {
        std::ofstream file(temporary, std::ios::binary | std::ios::trunc);
        file << text;
        file.close(); // a full disk may refuse just the last bytes, which leave the buffer only here
        if (!file) {
          std::error_code ignored;
          std::filesystem::remove(temporary, ignored);
          return;
        }
      }
      std::error_code error;
      std::filesystem::rename(temporary, path, error);
    }

    /**
     * Added in our engine implementation (issue #1415): the list only spares time, so without memory it stays as it is.
     */
    void WriteList(
      const std::string& path,
      const std::vector<std::string>& recorded
    )
    {
      static_cast<void>(scfa::AskForRefusable(scfa::RefusableRequest::CacheFile, [&] {
        WriteListNow(path, recorded);
      }));
    }

    [[nodiscard]] const scfa::RType* ImageType()
    {
      if (SBatchTextureData::sType == nullptr) {
        SBatchTextureData::sType = scfa::LookupRType(typeid(SBatchTextureData));
      }
      return SBatchTextureData::sType;
    }

    /**
     * Whether this machine and renderer prefetch at all.
     */
    [[nodiscard]] bool Allowed()
    {
      scfa::gal::Device* const device = scfa::gal::Device::GetInstance();
      return ui_TexturePrefetch && device != nullptr &&
        (device->GetGpuDrivenFeatures() & scfa::gal::kGpuFeatureThreadedImageDecode) != 0U &&
        UsableProcessCpus() >= ui_texture_prefetch::kMinCpus;
    }

    /**
     * Hands `scene`'s list to the prefetch worker, in its order (main thread).
     */
    void Queue(
      Scene& scene
    )
    {
      const std::string path = ListPath(scene);
      if (path.empty()) {
        return;
      }
      ImageList list;
      std::vector<PrefetchHandleBase> handles;
      std::unordered_set<std::string> queued;
      // Without memory for the list the interface asks for its images one by one (issue #1415).
      const auto read = scfa::AskForRefusable(scfa::RefusableRequest::CacheFile, [&] {
        list = ReadList(path);
        handles.reserve(list.size());
        for (const auto& [image, games] : list) {
          queued.insert(image);
        }
      });
      if (!read.has_value() || list.empty()) {
        return;
      }
      ResourceManager* const manager = RES_GetResourceManager();
      const scfa::RType* const type = ImageType();
      for (const auto& [image, games] : list) {
        handles.push_back(manager->PrefetchResourceSoon(image.c_str(), type));
      }
      {
        const std::lock_guard<std::mutex> guard(State().lock);
        scene.handles = std::move(handles);
        scene.queued = std::move(queued);
      }
      scfa::Logf("ui_TexturePrefetch: %zu images queued for the %s", list.size(), scene.name);
    }

    /**
     * Ends `scene`'s recording: hands its list to a writer thread (or writes it now, `now`) and lets go of what was
     * prefetched for it.
     */
    void Finish(
      Scene& scene,
      const bool now = false
    )
    {
      PrefetchState& state = State();
      std::vector<PrefetchHandleBase> released;
      std::vector<std::string> recorded;
      std::size_t queued = 0U;
      std::size_t hits = 0U;
      bool wasRecording = false;
      {
        const std::lock_guard<std::mutex> guard(state.lock);
        wasRecording = scene.recording;
        scene.recording = false;
        recorded.swap(scene.recorded);
        scene.recordedSet.clear();
        released.swap(scene.handles);
        queued = scene.queued.size();
        scene.queued.clear();
        hits = std::exchange(scene.prefetchedHits, 0U);
      }
      if (wasRecording && !recorded.empty()) {
        scfa::Logf(
          "ui_TexturePrefetch: the %s loaded %zu images, %zu of them prefetched (%zu queued)",
          scene.name,
          recorded.size(),
          hits,
          queued
        );
        if (std::string path = ListPath(scene); !path.empty()) {
          if (now) {
            WriteList(path, recorded);
          } else {
            std::thread([path = std::move(path), recorded = std::move(recorded)] {
              WriteList(path, recorded);
            }).detach();
          }
        }
      }
      released.clear(); // images nobody asked for are freed here
    }

    /**
     * The battle interface's first seconds are over: their list is written, and what it loads from now on goes to
     * the later list (whose prefetched images stay until the interface goes).
     */
    void EndFirstSeconds()
    {
      PrefetchState& state = State();
      bool wasTiming = state.timing.exchange(false, std::memory_order_relaxed);
      if (!wasTiming) {
        return;
      }
      Finish(state.game);
      const std::lock_guard<std::mutex> guard(state.lock);
      state.late.recording = true;
    }

    /**
     * Under the lock: `image` (lowered) goes to `scene` if it records.
     */
    void Record(
      Scene& scene,
      std::string&& image
    )
    {
      if (scene.recordedSet.insert(image).second) {
        scene.prefetchedHits += scene.queued.contains(image) ? 1U : 0U;
        scene.recorded.push_back(std::move(image));
      }
    }
  } // namespace

  namespace ui_texture_prefetch
  {
    void OnLoadingStarted()
    {
      PrefetchState& state = State();
      state.timing.store(false, std::memory_order_relaxed);
      Finish(state.game); // a game that never built or destroyed its interface
      Finish(state.late);
      if (!Allowed()) {
        return;
      }
      Queue(state.game);
      Queue(state.late);
    }

    void OnInterfaceCreating()
    {
      PrefetchState& state = State();
      std::vector<PrefetchHandleBase> handles;
      {
        const std::lock_guard<std::mutex> guard(state.lock);
        state.game.recording = true;
        state.game.recorded.clear();
        state.game.recordedSet.clear();
        state.game.prefetchedHits = 0U;
        state.since = std::chrono::steady_clock::now();
        handles = state.game.handles;
      }
      state.timing.store(true, std::memory_order_relaxed);
      if (!handles.empty()) { // outside the lock above: IsPrefetched takes the resource manager's
        ResourceManager* const manager = RES_GetResourceManager();
        const auto ready = std::count_if(handles.begin(), handles.end(), [manager](const PrefetchHandleBase& handle) {
          return manager->IsPrefetched(handle);
        });
        scfa::Logf(
          "ui_TexturePrefetch: %zu of %zu queued images ready as the interface is built",
          static_cast<std::size_t>(ready),
          handles.size()
        );
      }
    }

    void OnImageLoaded(
      const std::string_view path
    )
    {
      if (path.empty() || path.front() != '/') {
        return;
      }
      PrefetchState& state = State();
      bool expired = false;
      {
        const std::lock_guard<std::mutex> guard(state.lock);
        if (state.game.recording) {
          expired = std::chrono::steady_clock::now() - state.since > std::chrono::seconds(kRecordSeconds);
          if (!expired) {
            Record(state.game, Lowered(path));
          }
        } else if (state.late.recording) {
          Record(state.late, Lowered(path));
        }
        if (state.menu.recording) {
          Record(state.menu, Lowered(path));
        }
      }
      if (expired) {
        EndFirstSeconds();
        const std::lock_guard<std::mutex> guard(state.lock);
        Record(state.late, Lowered(path));
      }
    }

    void OnFrame()
    {
      PrefetchState& state = State();
      if (!state.timing.load(std::memory_order_relaxed)) {
        return;
      }
      bool expired = false;
      {
        const std::lock_guard<std::mutex> guard(state.lock);
        expired = std::chrono::steady_clock::now() - state.since > std::chrono::seconds(kRecordSeconds);
      }
      if (expired) {
        EndFirstSeconds();
      }
    }

    void OnInterfaceDestroyed()
    {
      PrefetchState& state = State();
      state.timing.store(false, std::memory_order_relaxed);
      Finish(state.game);
      Finish(state.late);
    }

    void OnFrontEndStarting()
    {
      PrefetchState& state = State();
      Finish(state.menu); // the last visit's, if it never ended
      if (Allowed()) {
        Queue(state.menu);
      }
      const std::lock_guard<std::mutex> guard(state.lock);
      state.menu.recording = true;
    }

    void OnFrontEndEnded()
    {
      Finish(State().menu);
    }

    void OnExit()
    {
      PrefetchState& state = State();
      state.timing.store(false, std::memory_order_relaxed);
      Finish(state.menu, true);
      Finish(state.game, true);
      Finish(state.late, true);
    }
  } // namespace ui_texture_prefetch
} // namespace moho

// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: see UiVecLuaPictures.h.
#include "moho/ui/UiVecLuaPictures.h"

#include <algorithm>
#include <cstdio>
#include <mutex>
#include <unordered_map>
#include <utility>
#include <vector>

namespace moho
{
  namespace
  {
    struct Entry
    {
      std::string name;
      UiVecCompiled picture;
      std::uint32_t serial = 0u;
      std::uint64_t lastUse = 0u;
    };

    struct Pictures
    {
      std::mutex lock;
      std::vector<Entry> entries;
      std::uint32_t nextSerial = 1u;
      std::uint32_t generation = 0u;
      std::uint64_t clock = 0u;
      /**
       * the render thread's pack and where each serial sits in it
       */
      std::shared_ptr<const UiVecPack> pack;
      std::uint32_t packGeneration = ~0u;
      std::unordered_map<std::uint32_t, int> index;
    };

    Pictures& State()
    {
      static Pictures pictures;
      return pictures;
    }

    /**
     * whether `picture` packs: its points within half its view box outside it
     */
    bool Packs(
      const std::string& name,
      const UiVecCompiled& picture
    )
    {
      const std::pair<std::string_view, const UiVecCompiled*> one{name, &picture};
      return UiVecBuildPack(std::span(&one, 1)).has_value();
    }
  } // namespace

  std::uint32_t UI_AddLuaVecPicture(
    const std::string& name,
    UiVecCompiled picture
  )
  {
    Pictures& s = State();
    {
      std::lock_guard guard(s.lock);
      for (const Entry& entry : s.entries) {
        if (entry.name == name) {
          return entry.serial;
        }
      }
    }
    if (!Packs(name, picture)) {
      return 0u;
    }
    std::lock_guard guard(s.lock);
    if (s.entries.size() >= kUiVecLuaLimit) {
      const auto oldest = std::min_element(s.entries.begin(), s.entries.end(), [](const Entry& a, const Entry& b) {
        return a.lastUse < b.lastUse;
      });
      s.entries.erase(oldest);
    }
    Entry entry;
    entry.name = name;
    entry.picture = std::move(picture);
    entry.serial = s.nextSerial++;
    entry.lastUse = ++s.clock;
    s.entries.push_back(std::move(entry));
    ++s.generation;
    return s.entries.back().serial;
  }

  std::uint32_t UI_FindLuaVecPicture(
    const std::string_view name
  )
  {
    Pictures& s = State();
    std::lock_guard guard(s.lock);
    for (const Entry& entry : s.entries) {
      if (entry.name == name) {
        return entry.serial;
      }
    }
    return 0u;
  }

  std::uint32_t UI_LuaVecGeneration()
  {
    Pictures& s = State();
    std::lock_guard guard(s.lock);
    return s.generation;
  }

  std::shared_ptr<const UiVecPack> UI_LuaVecPack()
  {
    Pictures& s = State();
    std::lock_guard guard(s.lock);
    if (s.packGeneration == s.generation) {
      return s.pack;
    }
    s.packGeneration = s.generation;
    s.index.clear();
    s.pack.reset();
    if (s.entries.empty()) {
      return nullptr;
    }
    // named by serial, zero-padded: the pack keeps them in the order they came, so a new picture goes at the end and
    // the others keep their indices
    std::vector<std::string> names;
    names.reserve(s.entries.size());
    for (const Entry& entry : s.entries) {
      char name[16];
      std::snprintf(name, sizeof(name), "%010u", entry.serial);
      names.emplace_back(name);
    }
    std::vector<std::pair<std::string_view, const UiVecCompiled*>> pictures;
    pictures.reserve(s.entries.size());
    for (std::size_t i = 0; i < s.entries.size(); ++i) {
      pictures.emplace_back(names[i], &s.entries[i].picture);
    }
    auto bytes = UiVecBuildPack(pictures);
    auto pack = std::make_shared<UiVecPack>();
    std::string why;
    if (!bytes || !pack->Load(std::move(*bytes), why)) {
      return nullptr;
    }
    for (std::size_t i = 0; i < s.entries.size(); ++i) {
      if (const UiVecPicture* const picture = pack->Find(names[i]); picture != nullptr) {
        s.index[s.entries[i].serial] = static_cast<int>(picture - pack->Pictures().data());
      }
    }
    s.pack = std::move(pack);
    return s.pack;
  }

  int UI_LuaVecIndex(
    const std::uint32_t serial
  )
  {
    Pictures& s = State();
    std::lock_guard guard(s.lock);
    const auto found = s.index.find(serial);
    if (found == s.index.end()) {
      return -1;
    }
    for (Entry& entry : s.entries) {
      if (entry.serial == serial) {
        entry.lastUse = ++s.clock;
        break;
      }
    }
    return found->second;
  }

  void UI_ClearLuaVecPictures()
  {
    Pictures& s = State();
    std::lock_guard guard(s.lock);
    s.entries.clear();
    ++s.generation;
  }
} // namespace moho

// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: see UiDrawings.h.
#include "moho/ui/UiDrawings.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <format>
#include <memory>
#include <set>

#include "moho/misc/FileWaitHandleSet.h"
#include "moho/ui/UiVecPack.h"
#include "scfa/core/containers/String.h"
#include "scfa/core/utils/Logging.h"

namespace moho
{
  namespace
  {
    struct Light
    {
      std::string_view faction;
      std::array<std::uint32_t, 5> colors; // in the order of kColors
    };
    /**
     * The design's lights: vector.lua has the same ones, and `rim` is the edge of a pressed metal button.
     */
    constexpr std::array<std::string_view, 5> kColors = {"core", "glow", "dim", "arrow", "rim"};
    constexpr std::array<Light, 4> kLights = {{
      {"uef", {0xf2fdff, 0x8ed3de, 0x6a98a2, 0xc9f6ff, 0x7fb9c4}},
      {"cybran", {0xffb9ac, 0xff2a1c, 0xa8382e, 0xffb238, 0xd0564a}},
      {"aeon", {0xf0ffd0, 0x86e62a, 0x6f9c46, 0xc4ff4a, 0x8fc05e}},
      {"seraphim", {0xfff8da, 0xeebf3a, 0xa88f4a, 0xffcb45, 0xcfae55}},
    }};

    struct State
    {
      std::string_view name;
      double bright = 1.0;
      double grey = 0.0;
    };
    /**
     * A control under the pointer, pressed, and one that cannot be used now.
     */
    constexpr std::array<State, 3> kStates = {{{"-over", 1.45, 0.0}, {"-down", 1.2, 0.0}, {"-off", 1.0, 0.85}}};

    [[nodiscard]] const Light& LightOf(
      const std::string_view faction
    )
    {
      const auto found = std::ranges::find(kLights, faction, &Light::faction);
      return found == kLights.end() ? kLights.front() : *found;
    }

    [[nodiscard]] std::string Shaded(
      const std::uint32_t color,
      const State& state
    )
    {
      std::array<double, 3> part{};
      for (std::size_t i = 0; i < part.size(); ++i) {
        part[i] = static_cast<double>(color >> (16u - 8u * i) & 0xffu) * state.bright;
      }
      const double light = 0.2126 * part[0] + 0.7152 * part[1] + 0.0722 * part[2];
      std::string text = "#";
      for (const double value : part) {
        text += std::format(
          "{:02x}", static_cast<int>(std::clamp(std::floor(value + (light - value) * state.grey + 0.5), 0.0, 255.0))
        );
      }
      return text;
    }

    /**
     * What the pack is made of; the interface's thread alone uses it.
     */
    struct Drawings
    {
      std::vector<std::pair<std::string, std::string>> icons;
      std::set<std::string, std::less<>> factions;
      std::vector<std::pair<std::string, std::string>> files; // each drawing's name below its folder, and its text
      std::vector<std::pair<std::string, UiVecCompiled>> pictures;
      std::set<std::string, std::less<>> failed; // drawings that cannot be compiled
    };

    Drawings& All()
    {
      static Drawings drawings;
      return drawings;
    }

    /**
     * Compiles `document` as picture `name`, or says in the log why it cannot be drawn as one.
     */
    void Add(
      std::string name,
      const std::string_view document
    )
    {
      auto compiled = UiVecCompileSvg(document, name);
      if (!compiled) {
        scfa::Warnf("UI vector pictures: %s", compiled.error().c_str());
        All().failed.insert(std::move(name));
        return;
      }
      All().pictures.emplace_back(std::move(name), std::move(*compiled));
    }

    /**
     * The drawings of /scfa/svg that fill their control, read once for all factions.
     */
    void ReadFiles(
      std::vector<std::pair<std::string, std::string>>& out
    )
    {
      FILE_EnsureWaitHandleSet();
      FWaitHandleSet* const files = FILE_GetWaitHandleSet();
      if (files == nullptr || files->mHandle == nullptr) {
        return;
      }
      constexpr std::string_view kFolder = "/scfa/svg";
      fa::vector<fa::string> names{};
      files->mHandle->EnumerateFiles(kFolder.data(), "*.svg", true, &names);
      for (const fa::string& name : names) {
        const std::string_view path(name.c_str());
        const std::size_t folder = path.find(kFolder);
        fa::string mounted{};
        (void)files->mHandle->FindFile(&mounted, name.c_str(), nullptr);
        const scfa::MemBuffer<char> bytes = DISK_ReadFile(mounted.c_str());
        if (folder == std::string_view::npos || bytes.mBegin == nullptr) {
          continue;
        }
        std::string text(bytes.mBegin, static_cast<std::size_t>(bytes.mEnd - bytes.mBegin));
        if (UiDrawingStretches(text)) {
          out.emplace_back(path.substr(folder + kFolder.size()), std::move(text));
        }
      }
    }

    /**
     * The pack is sorted by name: a faction's "svg/" pictures come after every "icon_" and move none of them.
     */
    void MakePack()
    {
      const Drawings& all = All();
      auto bytes = UiVecBuildPack(all.pictures);
      auto pack = std::make_shared<UiVecPack>();
      std::string why = bytes ? "" : bytes.error();
      if (!bytes || !pack->Load(std::move(*bytes), why)) {
        scfa::Warnf("UI vector pictures: not drawn as vectors: %s", why.c_str());
        return;
      }
      scfa::Logf("UI vector pictures: %zu pictures, %zu segments", pack->Pictures().size(), pack->Segments().size());
      UI_SetVecPack(std::move(pack));
    }
  } // namespace

  std::expected<std::string, std::string> UiDrawingInColors(
    const std::string_view text,
    const std::string_view faction
  )
  {
    const Light& light = LightOf(faction);
    std::string out;
    out.reserve(text.size() + text.size() / 16u);
    for (std::size_t from = 0;;) {
      const std::size_t at = text.find('$', from);
      out += text.substr(from, at - from);
      if (at == std::string_view::npos) {
        return out;
      }
      const std::size_t end = std::min(text.find('"', at), text.size());
      const std::string_view name = text.substr(at + 1u, end - at - 1u);
      State state;
      for (const State& one : kStates) {
        state = name.ends_with(one.name) ? one : state;
      }
      const auto color = std::ranges::find(kColors, name.substr(0, name.size() - state.name.size()));
      if (color == kColors.end()) {
        return std::unexpected("no colour of the factions is named " + std::string(name));
      }
      out += Shaded(light.colors[static_cast<std::size_t>(color - kColors.begin())], state);
      from = end;
    }
  }

  bool UiDrawingStretches(
    const std::string_view text
  )
  {
    return text.substr(0, text.find('>')).contains("preserveAspectRatio=\"none\"");
  }

  std::string UiIconDocument(
    const std::string_view body
  )
  {
    return std::format(
      R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="currentColor" )"
      R"(stroke-width="2" stroke-linecap="round" stroke-linejoin="round">{}</svg>)",
      body
    );
  }

  bool UI_EnsureVecPack()
  {
    if (!UI_GetVecPack()) {
      MakePack();
    }
    return UI_GetVecPack() != nullptr;
  }

  void UI_SetPackIcons(
    const std::span<const std::pair<std::string, std::string>> icons
  )
  {
    Drawings& all = All();
    if (std::ranges::equal(icons, all.icons)) {
      return;
    }
    all.icons.assign(icons.begin(), icons.end());
    std::erase_if(all.pictures, [](const auto& picture) {
      return picture.first.starts_with("icon_");
    });
    for (const auto& [name, body] : all.icons) {
      Add("icon_" + name, UiIconDocument(body));
    }
    MakePack();
  }

  bool UI_DrawingFailed(
    const std::string_view name
  )
  {
    return All().failed.contains(name);
  }

  void UI_AddFactionDrawings(
    const std::string_view faction
  )
  {
    Drawings& all = All();
    if (all.factions.contains(faction)) {
      return;
    }
    all.factions.emplace(faction);
    const auto start = std::chrono::steady_clock::now();
    if (all.files.empty()) {
      ReadFiles(all.files);
    }
    const auto read = std::chrono::steady_clock::now();
    for (const auto& [name, text] : all.files) {
      const std::string picture = std::format("svg/{}{}", faction, name);
      const auto drawing = UiDrawingInColors(text, faction);
      if (!drawing) {
        scfa::Warnf("UI vector pictures: %s: %s", picture.c_str(), drawing.error().c_str());
        all.failed.insert(picture);
        continue;
      }
      Add(picture, *drawing);
    }
    MakePack();
    const auto milliseconds = [](const auto time) {
      return static_cast<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(time).count());
    };
    scfa::Logf(
      "UI vector pictures: the drawings of %s took %lld ms, %lld of them to read the files",
      all.factions.find(faction)->c_str(),
      milliseconds(std::chrono::steady_clock::now() - start),
      milliseconds(read - start)
    );
  }
} // namespace moho

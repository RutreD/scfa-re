// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The updated look's drawings of the game's controls (moho/ui/UiDrawings.h, data/scfa/svg) and the launcher's icons.
#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

#include "moho/ui/UiDrawings.h"
#include "moho/ui/UiVecPack.h"
#include "moho/ui/UiVecSvg.h"

namespace
{
  constexpr std::array<const char*, 4> kFactions = {"uef", "cybran", "aeon", "seraphim"};

  std::vector<std::filesystem::path> DrawingFiles()
  {
    std::vector<std::filesystem::path> files;
    for (const auto& entry : std::filesystem::recursive_directory_iterator(SCFA_DRAWINGS_DIR)) {
      if (entry.path().extension() == ".svg") {
        files.push_back(entry.path());
      }
    }
    return files;
  }

  std::string TextOf(
    const std::filesystem::path& file
  )
  {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
  }
} // namespace

// The colours that the drawings had when each faction still had files of its own.
TEST(
  UiDrawings,
  NamesStandForTheFactionsColours
)
{
  struct Color
  {
    const char* name;
    std::array<const char*, 4> values;
  };
  for (const Color& color : {
         Color{"core", {"#f2fdff", "#ffb9ac", "#f0ffd0", "#fff8da"}},
         Color{"core-off", {"#f9fbfb", "#cfc5c3", "#f7f9f2", "#f8f7f3"}},
         Color{"glow", {"#8ed3de", "#ff2a1c", "#86e62a", "#eebf3a"}},
         Color{"glow-down", {"#aafdff", "#ff3222", "#a1ff32", "#ffe546"}},
         Color{"glow-off", {"#bdc7c9", "#70504e", "#bbc9ad", "#c6bfab"}},
         Color{"glow-over", {"#ceffff", "#ff3d29", "#c2ff3d", "#ffff54"}},
         Color{"dim", {"#6a98a2", "#a8382e", "#6f9c46", "#a88f4a"}},
         Color{"dim-off", {"#899092", "#5c4c4a", "#888f82", "#938f85"}},
         Color{"arrow", {"#c9f6ff", "#ffb238", "#c4ff4a", "#ffcb45"}},
         Color{"arrow-down", {"#f1ffff", "#ffd643", "#ebff59", "#fff453"}},
         Color{"arrow-off", {"#e8eef0", "#c4b8a6", "#e0e9ce", "#d4ccb8"}},
         Color{"arrow-over", {"#ffffff", "#ffff51", "#ffff6b", "#ffff64"}},
         Color{"rim", {"#7fb9c4", "#d0564a", "#8fc05e", "#cfae55"}},
         Color{"rim-off", {"#a6afb1", "#7e6b6a", "#aab1a2", "#b3afa1"}},
       }) {
    for (std::size_t i = 0; i < kFactions.size(); ++i) {
      const auto text =
        moho::UiDrawingInColors("<g fill=\"$" + std::string(color.name) + "\" stroke=\"#123456\"/>", kFactions[i]);
      ASSERT_TRUE(text.has_value()) << text.error();
      EXPECT_EQ(*text, "<g fill=\"" + std::string(color.values[i]) + "\" stroke=\"#123456\"/>") << color.name;
    }
  }
}

TEST(
  UiDrawings,
  ANameThatIsNoColourIsAnError
)
{
  for (const char* const text :
       {"<g fill=\"$gold\"/>", "<g fill=\"$\"/>", "<g fill=\"$-over\"/>", "$glow-over2", "$"}) {
    EXPECT_FALSE(moho::UiDrawingInColors(text, "uef").has_value()) << text;
  }
  EXPECT_EQ(moho::UiDrawingInColors("", "uef").value(), "");
  EXPECT_EQ(moho::UiDrawingInColors("<g/>", "uef").value(), "<g/>");
  // a skin of a mod gets the light that the rest of the look gives it
  EXPECT_EQ(moho::UiDrawingInColors("$glow", "nomads").value(), moho::UiDrawingInColors("$glow", "uef").value());
}

/**
 * Every drawing in the repository can be drawn by the GPU, in the colours of every faction.
 */
TEST(
  UiDrawings,
  EveryDrawingCompilesForEveryFaction
)
{
  const auto files = DrawingFiles();
  ASSERT_GE(files.size(), 232u);
  std::vector<std::pair<std::string, moho::UiVecCompiled>> pictures;
  for (const auto& file : files) {
    const std::string text = TextOf(file);
    for (const char* const faction : kFactions) {
      const auto drawing = moho::UiDrawingInColors(text, faction);
      ASSERT_TRUE(drawing.has_value()) << file.string() << ": " << drawing.error();
      auto compiled = moho::UiVecCompileSvg(*drawing, file.string());
      ASSERT_TRUE(compiled.has_value()) << compiled.error();
      EXPECT_FALSE(compiled->layers.empty()) << file.string();
      if (moho::UiDrawingStretches(text)) {
        const std::string rest = std::filesystem::relative(file, SCFA_DRAWINGS_DIR).generic_string();
        pictures.emplace_back("svg/" + std::string(faction) + "/" + rest, std::move(*compiled));
      }
    }
  }
  EXPECT_FALSE(pictures.empty());
  auto bytes = moho::UiVecBuildPack(pictures);
  ASSERT_TRUE(bytes.has_value()) << bytes.error();
  moho::UiVecPack pack;
  std::string why;
  EXPECT_TRUE(pack.Load(std::move(*bytes), why)) << why;
  EXPECT_EQ(pack.Pictures().size(), pictures.size());
}

TEST(
  UiDrawings,
  OnlyADrawingThatStretchesIsForThePack
)
{
  EXPECT_TRUE(moho::UiDrawingStretches("<svg viewBox=\"0 0 1 1\" preserveAspectRatio=\"none\"><g/></svg>"));
  EXPECT_FALSE(moho::UiDrawingStretches("<svg viewBox=\"0 0 1 1\"><g/></svg>"));
  EXPECT_FALSE(moho::UiDrawingStretches("<svg><svg preserveAspectRatio=\"none\"/></svg>"));
  EXPECT_FALSE(moho::UiDrawingStretches(""));
}

/**
 * There is always a pack, also before any picture: the pictures that Lua makes are drawn only beside one.
 */
TEST(
  UiDrawings,
  IconsGoIntoThePackByName
)
{
  moho::UI_SetVecPack(nullptr);
  ASSERT_TRUE(moho::UI_EnsureVecPack());
  EXPECT_EQ(moho::UI_GetVecPack()->Find("icon_play"), nullptr);
  const std::vector<std::pair<std::string, std::string>> icons = {
    {"broken", "<path d=\"M"},
    {"play", "<path d=\"M6 3L20 12L6 21Z\"/>"},
    {"square", "<rect width=\"18\" height=\"18\" x=\"3\" y=\"3\" rx=\"2\"/>"},
  };
  moho::UI_SetPackIcons(icons);
  const auto pack = moho::UI_GetVecPack();
  ASSERT_NE(pack, nullptr);
  EXPECT_NE(pack->Find("icon_play"), nullptr);
  EXPECT_NE(pack->Find("icon_square"), nullptr);
  EXPECT_EQ(pack->Find("icon_broken"), nullptr);
  EXPECT_TRUE(moho::UI_DrawingFailed("icon_broken")) << "a control would wait for a drawing that never comes";
  EXPECT_FALSE(moho::UI_DrawingFailed("icon_play"));
  moho::UI_SetPackIcons(icons);
  EXPECT_EQ(moho::UI_GetVecPack(), pack) << "the same icons made the pack again";
  moho::UI_SetPackIcons({});
  EXPECT_EQ(moho::UI_GetVecPack()->Find("icon_play"), nullptr);
  moho::UI_SetVecPack(nullptr);
}

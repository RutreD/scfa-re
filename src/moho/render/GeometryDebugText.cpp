// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/render/GeometryDebug.h"

#include <cstdio>

/**
 * Pure text: the switch, the counts and the drawing are in GeometryDebug.cpp, so a test builds this file alone.
 */
namespace moho::geomdebug
{
  namespace
  {
    /**
     * 950 as "950", 62641 as "62,641", 4306346 as "4.31M".
     */
    [[nodiscard]] std::string Amount(
      const std::uint64_t value
    )
    {
      char text[32];
      if (value >= 1000000u) {
        (void)std::snprintf(text, sizeof(text), "%.2fM", static_cast<double>(value) / 1000000.0);
      } else if (value >= 1000u) {
        (void)std::snprintf(
          text, sizeof(text), "%u,%03u", static_cast<unsigned>(value / 1000u), static_cast<unsigned>(value % 1000u)
        );
      } else {
        (void)std::snprintf(text, sizeof(text), "%u", static_cast<unsigned>(value));
      }
      return text;
    }

    [[nodiscard]] std::string Decimal(
      const float value
    )
    {
      char text[32];
      (void)std::snprintf(text, sizeof(text), "%.2g", static_cast<double>(value));
      return text;
    }
  } // namespace

  std::uint32_t LevelColor(
    const std::size_t level
  ) noexcept
  {
    // white, green, yellow, orange, red
    static constexpr std::array<std::uint32_t, kLevelColors> kColors{
      0xFFFFFFFFu, 0xFF20E020u, 0xFFF0E020u, 0xFFFF9020u, 0xFFFF2020u
    };
    return kColors[level < kLevelColors ? level : kLevelColors - 1];
  }

  std::size_t GroundCellLevel(
    const std::uint32_t size
  ) noexcept
  {
    std::size_t level = 0;
    for (std::uint32_t width = 2; width <= size && level + 1 < kLevelColors; width *= 2) {
      ++level;
    }
    return level;
  }

  std::vector<Line> BuildLines(
    const FrameStats& stats,
    const Settings& settings
  )
  {
    static constexpr std::array<const char*, kLevelColors> kCellNames{
      "1 height sample wide, the finest",
      "2 wide",
      "4 wide",
      "8 wide",
      "16 and wider",
    };
    static constexpr std::array<const char*, kLevelColors> kLevelNames{
      "all of the model's own triangles",
      "generated level 1, about half of them",
      "level 2, about a fifth",
      "level 3",
      "level 4 and coarser",
    };

    std::vector<Line> lines;
    lines.push_back({"GEOMETRY DEBUG    Ctrl+Shift+F10, or ren_GeometryDebug 0 in the console, turns it off"});
    lines.push_back({"    strategic icons are hidden while it is on, so the models show"});

    lines.push_back({"MODELS    a model's team colour shows the triangle list it is drawn with:"});
    for (std::size_t level = 0; level < kLevelColors; ++level) {
      lines.push_back(
        {std::string(kLevelNames[level]) + ": " + Amount(stats.levelRecords[level]) + " models", LevelColor(level)}
      );
    }
    lines.push_back({"    a model counts once for every pass and shadow tile that draws it"});
    if (settings.autoLod || settings.wreckLod) {
      const std::uint64_t saved =
        stats.trianglesFull > stats.trianglesDrawn ? stats.trianglesFull - stats.trianglesDrawn : 0;
      const unsigned percent = stats.trianglesFull != 0
        ? static_cast<unsigned>((saved * 100u + stats.trianglesFull / 2u) / stats.trianglesFull)
        : 0u;
      lines.push_back(
        {std::string(settings.autoLod ? "    ren_MeshAutoLod 1: a model" : "    ren_WreckLod 1: a wreck") +
         " far enough takes the coarsest level within " + Decimal(settings.autoLodPixels) +
         " px (ren_MeshAutoLodPixels) of its surface"}
      );
      lines.push_back(
        {"    " + Amount(stats.trianglesDrawn) + " triangles drawn of " + Amount(stats.trianglesFull) + ", " +
         std::to_string(percent) + "% saved"}
      );
    }
    if (!settings.autoLod) {
      lines.push_back(
        {std::string("    ren_MeshAutoLod 0: every ") + (settings.wreckLod ? "other " : "") +
         "model draws all its triangles" + (settings.wreckLod ? "" : ", " + Amount(stats.trianglesDrawn)) +
         "; set it to 1 to see the levels"}
      );
    }

    const std::uint32_t perDraw =
      stats.meshDraws != 0 ? (stats.meshRecords + stats.meshDraws / 2u) / stats.meshDraws : 0u;
    lines.push_back(
      {"DRAW CALLS    " + Amount(stats.meshDraws) + " for " + Amount(stats.meshRecords) + " models, " +
       Amount(perDraw) + " to a draw"}
    );

    if (settings.boneTextureInUse) {
      lines.push_back(
        {"BONES    ren_MeshBoneTexture 1: " + Amount(stats.bonesWritten) + " bones of " + Amount(stats.boneModels) +
         " models computed once and written into a texture the shaders read, reused " + Amount(stats.boneReuses) +
         " times by later passes; a draw carries as many models as fit it"}
      );
    } else if (settings.boneTextureWanted) {
      lines.push_back({"BONES    ren_MeshBoneTexture 1, but the mesh shaders could not take it (the log's \"Mesh "
                       "bones:\" line says why): "
                       "sent with every draw, 80 bones to a draw"});
    } else {
      lines.push_back({"BONES    ren_MeshBoneTexture 0: every draw computes and sends its models' bones, 80 bones to a "
                       "draw; 1 writes "
                       "them once into a texture"});
    }

    lines.push_back(
      {"GROUND    " + Amount(stats.groundTriangles) + " triangles from " + Amount(stats.groundVertices) +
       " vertices (room for 65,000), drawn " + Amount(stats.groundDraws) + " times"}
    );
    lines.push_back(
      {"    finer where the camera is close, coarser far away: detail x" + Decimal(settings.groundNearDetail) +
       " near (ren_TerrainNearDetail), x" + Decimal(settings.groundFarDetail) + " far (ren_TerrainFarDetail)" +
       (stats.groundMadeCoarser ? "; made coarser than asked, to fit its vertices" : "")}
    );
    lines.push_back({"    the ground is tinted by the width of its mesh cells, with their edges drawn:"});
    for (std::size_t level = 0; level < kLevelColors; ++level) {
      lines.push_back(
        {std::string(kCellNames[level]) + ": " + Amount(stats.groundCells[level]) + " cells", LevelColor(level)}
      );
    }
    lines.push_back(
      {std::string("    ren_ShowWireframe 1 draws the triangles' edges") + (settings.wireframe ? " (on)" : " (off)")}
    );
    return lines;
  }
} // namespace moho::geomdebug

// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/render/GeometryDebug.h"

#include <algorithm>
#include <cmath>

#include "moho/console/CConCommand.h"
#include "moho/mesh/Mesh.h"
#include "moho/mesh/MeshBatch.h"
#include "moho/mesh/MeshBoneEffectPatch.h"
#include "moho/render/camera/GeomCamera3.h"
#include "moho/render/d3d/CD3DDevice.h"
#include "moho/render/d3d/CD3DFont.h"
#include "moho/render/d3d/CD3DPrimBatcher.h"
#include "moho/render/textures/CD3DBatchTexture.h"
#include "scfa/core/utils/Global.h"
#include "scfa/core/utils/Logging.h"
#include "scfa/core/utils/SharedPtrUtils.h"

namespace moho
{
  extern float ren_TerrainNearDetail;
  extern float ren_TerrainFarDetail;
  extern bool ren_ShowWireframe;
  extern bool ui_RenderIcons;
} // namespace moho

namespace moho::geomdebug
{
  bool ren_GeometryDebug = false;

  static TConVar<bool> gTConVar_ren_GeometryDebug(
    "ren_GeometryDebug",
    "The geometry debug view (also Ctrl+Shift+F10): models' team colours show the triangle list each is drawn with "
    "(white all of its own, then green, yellow, orange, red for ren_MeshAutoLod's coarser levels), the ground is "
    "tinted by the width of its mesh cells in the same colours, strategic icons are hidden, and a panel explains "
    "the colours and counts the frame's models by level, triangles, draws, bones and the ground's cells. Default 0.",
    &ren_GeometryDebug
  );

  FrameStats gFrame{};

  namespace
  {
    /**
     * The ground's mesh is made again only when the view moves, so its numbers outlive the frame's counts.
     */
    std::uint32_t sGroundVertices = 0;
    bool sGroundMadeCoarser = false;

    /**
     * The cells of the ground's mesh one camera's terrain last made.
     */
    struct GroundView
    {
      const GeomCamera3* camera = nullptr;
      std::vector<GroundCell> cells;
      std::array<std::uint32_t, kLevelColors> byLevel{};
    };
    /**
     * A session has a main view, perhaps a second one, and the minimap's.
     */
    constexpr std::size_t kGroundViews = 4;
    std::vector<GroundView> sGroundViews;
    std::size_t sGroundFilling = 0;
    std::array<std::uint32_t, kLevelColors> sGroundCellsShown{};

    bool sIconsHidden = false;
    bool sIconsBefore = true;

    /**
     * Light, so the models on the ground keep the colours of their own key.
     */
    constexpr std::uint32_t kGroundFill = 0x20000000u;
    constexpr std::uint32_t kGroundEdge = 0xB0000000u;
    constexpr std::uint32_t kBackdrop = 0xD0000000u;
    constexpr std::uint32_t kText = 0xFFFFFFFFu;
    constexpr std::uint32_t kHeading = 0xFFB0D0FFu;
    constexpr std::uint32_t kNote = 0xFFB8B8B8u;
  } // namespace

  void NoteGroundMesh(
    const std::uint32_t vertices,
    const bool madeCoarser
  ) noexcept
  {
    sGroundVertices = vertices;
    sGroundMadeCoarser = madeCoarser;
  }

  void BeginGroundCells(
    const GeomCamera3* const camera
  )
  {
    if (!ren_GeometryDebug) {
      sGroundViews.clear();
      return;
    }
    for (sGroundFilling = 0; sGroundFilling < sGroundViews.size(); ++sGroundFilling) {
      if (sGroundViews[sGroundFilling].camera == camera) {
        break;
      }
    }
    if (sGroundFilling == sGroundViews.size()) {
      if (sGroundViews.size() >= kGroundViews) {
        sGroundViews.erase(sGroundViews.begin());
        --sGroundFilling;
      }
      sGroundViews.emplace_back();
      sGroundViews.back().camera = camera;
    }
    sGroundViews[sGroundFilling].cells.clear();
    sGroundViews[sGroundFilling].byLevel = {};
  }

  void AddGroundCell(
    const GroundCell& cell
  )
  {
    if (sGroundFilling < sGroundViews.size()) {
      sGroundViews[sGroundFilling].cells.push_back(cell);
      ++sGroundViews[sGroundFilling].byLevel[GroundCellLevel(cell.size)];
    }
  }

  void DrawGround(
    CD3DPrimBatcher* const batcher,
    const GeomCamera3* const meshCamera,
    const GeomCamera3& camera
  )
  {
    if (!ren_GeometryDebug || batcher == nullptr) {
      return;
    }
    const GroundView* view = nullptr;
    for (const GroundView& candidate : sGroundViews) {
      if (candidate.camera == meshCamera) {
        view = &candidate;
      }
    }
    CD3DDevice* const device = D3D_GetDevice();
    if (view == nullptr || view->cells.empty() || device == nullptr) {
      return;
    }
    sGroundCellsShown = view->byLevel;

    device->SelectFxFile("primbatcher");
    device->SelectTechnique("TAlphaBlendLinearSampleNoDepth");
    batcher->SetProjectionMatrix(camera.projection);
    batcher->SetViewMatrix(camera.view);
    batcher->SetTexture(CD3DBatchTexture::FromSolidColor(0xFFFFFFFFu));

    const auto corner = [](const GroundCell& cell, const std::size_t index, const std::uint32_t color) {
      const float x = static_cast<float>(cell.x) + ((index == 1 || index == 2) ? static_cast<float>(cell.size) : 0.0f);
      const float z = static_cast<float>(cell.z) + (index >= 2 ? static_cast<float>(cell.size) : 0.0f);
      return CD3DPrimBatcher::Vertex{x, cell.heights[index], z, color, 0.0f, 0.0f};
    };
    for (const GroundCell& cell : view->cells) {
      const std::uint32_t color = (LevelColor(GroundCellLevel(cell.size)) & 0x00FFFFFFu) | kGroundFill;
      batcher->DrawQuad(corner(cell, 0, color), corner(cell, 1, color), corner(cell, 2, color), corner(cell, 3, color));
    }
    batcher->Flush();
    // Two edges of each cell: its neighbours draw the other two.
    for (const GroundCell& cell : view->cells) {
      const std::uint32_t color = (LevelColor(GroundCellLevel(cell.size)) & 0x00FFFFFFu) | kGroundEdge;
      batcher->DrawLine(corner(cell, 0, color), corner(cell, 1, color));
      batcher->DrawLine(corner(cell, 0, color), corner(cell, 3, color));
    }
    batcher->Flush();
  }

  void SyncIcons() noexcept
  {
    if (ren_GeometryDebug == sIconsHidden) {
      return;
    }
    if (ren_GeometryDebug) {
      sIconsBefore = ui_RenderIcons;
      ui_RenderIcons = false;
    } else {
      ui_RenderIcons = sIconsBefore;
    }
    sIconsHidden = ren_GeometryDebug;
  }

  void Toggle()
  {
    ren_GeometryDebug = !ren_GeometryDebug;
    gFrame = FrameStats{};
    scfa::Logf("Geometry debug view %s", ren_GeometryDebug ? "on" : "off");
  }

  void Draw(
    CD3DPrimBatcher* const batcher,
    const float left,
    const float top,
    const float scale
  )
  {
    if (!ren_GeometryDebug || batcher == nullptr) {
      return;
    }

    FrameStats stats = gFrame;
    gFrame = FrameStats{};
    stats.groundVertices = sGroundVertices;
    stats.groundMadeCoarser = sGroundMadeCoarser;
    stats.groundCells = sGroundCellsShown;

    Settings settings;
    settings.autoLod = ren_MeshAutoLod;
    settings.autoLodPixels = ren_MeshAutoLodPixels;
    settings.wreckLod = ren_WreckLod;
    settings.boneTextureWanted = meshbones::Wanted();
    settings.boneTextureInUse = HardwareMeshBatch::UsesBoneTexture();
    settings.groundNearDetail = ren_TerrainNearDetail;
    settings.groundFarDetail = ren_TerrainFarDetail;
    settings.wireframe = ren_ShowWireframe;
    const std::vector<Line> lines = BuildLines(stats, settings);

    const int points = std::max(8, static_cast<int>(std::lround(10.0f * scale)));
    moho::CountedPtr<CD3DFont> fontHandle = CD3DFont::Create(points, "Arial");
    CD3DFont* const font = fontHandle.tex;
    if (font == nullptr) {
      return;
    }

    const float rowStep = font->mHeight + font->mExternalLeading + 2.0f * scale;
    const float pad = 6.0f * scale;
    const float swatch = font->mHeight * 0.8f;
    const float swatchSpace = swatch + pad;
    float widest = 0.0f;
    for (const Line& line : lines) {
      const float indent = line.swatch != 0 ? swatchSpace + pad : 0.0f;
      widest = std::max(widest, indent + font->GetAdvance(line.text.c_str(), -1));
    }
    const float right = left + widest + 2.0f * pad;
    const float bottom = top + rowStep * static_cast<float>(lines.size()) + 2.0f * pad;

    const auto quad = [&](const float x0, const float y0, const float x1, const float y1, const std::uint32_t color) {
      batcher->DrawQuad(
        {x0, y0, 0.0f, color, 0.0f, 0.0f},
        {x1, y0, 0.0f, color, 0.0f, 0.0f},
        {x1, y1, 0.0f, color, 0.0f, 0.0f},
        {x0, y1, 0.0f, color, 0.0f, 0.0f}
      );
    };
    batcher->SetTexture(CD3DBatchTexture::FromSolidColor(0xFFFFFFFFu));
    quad(left, top, right, bottom, kBackdrop);
    for (std::size_t row = 0; row < lines.size(); ++row) {
      if (lines[row].swatch != 0) {
        const float y = top + pad + rowStep * static_cast<float>(row) + (rowStep - swatch) * 0.5f;
        quad(left + 2.0f * pad, y, left + 2.0f * pad + swatch, y + swatch, lines[row].swatch);
      }
    }

    const Vector3f xAxis{1.0f, 0.0f, 0.0f};
    const Vector3f yAxis{0.0f, -1.0f, 0.0f};
    for (std::size_t row = 0; row < lines.size(); ++row) {
      const std::string& text = lines[row].text;
      const bool heading = !text.empty() && text[0] != ' ' && lines[row].swatch == 0;
      const float x = left + pad + (lines[row].swatch != 0 ? swatchSpace + pad : 0.0f);
      (void)font->Render(
        text.c_str(),
        batcher,
        {x, top + pad + rowStep * static_cast<float>(row) + font->mAscent, 0.0f},
        xAxis,
        yAxis,
        heading ? kHeading : (lines[row].swatch != 0 ? kText : kNote),
        0.0f,
        scfa::NaN
      );
    }
  }
} // namespace moho::geomdebug

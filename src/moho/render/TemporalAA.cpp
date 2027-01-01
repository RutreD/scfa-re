// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/render/TemporalAA.h"
#include "moho/render/camera/EyeRelative.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "scfa/gal/Device.hpp"
#include "scfa/gal/DeviceContext.hpp"
#include "scfa/gal/OutputContext.hpp"
#include "scfa/gal/RenderTargetContext.hpp"
#include "scfa/gal/backends/common/RenderScale.h"
#include "scfa/gal/effects/TextureFiltering.h"
#include "scfa/gal/upscale/TemporalUpscalerShader.h"
#include "moho/console/CConCommand.h"
#include "moho/math/VMatrix4.h"
#include "moho/render/Backdrop.h"
#include "moho/render/BoundDepthSupport.h"
#include "moho/render/DynamicResolution.h"
#include "moho/render/RenderScale.h"
#include "moho/render/ShadingRate.h"

namespace moho
{
  class IWldTerrainRes;
  /**
   * Defined in moho/app/WxRuntimeTypes.cpp and WRenViewport.cpp.
   */
  [[nodiscard]] IWldTerrainRes* REN_GetTerrainRes();
  [[nodiscard]] int REN_GetGameTick();

  /**
   * Added in our engine implementation (ren_Taa): see TemporalAA.h.
   */
  int ren_Taa = 0;
  float ren_TaaHistory = 0.9f;
  float ren_RenderScale = 1.0f;
  int ren_TaaReject = 1;
  /**
   * Added in our engine implementation: the size of the history. See TemporalUpscalerShader.h.
   */
  int ren_TaaPack = 1;
  int ren_TaaTiles = 1;
  int ren_TaaSharp = 1;
  int ren_TaaMotion = 1;
  /**
   * Added in our engine implementation: the resolve writes the frame itself. See TemporalUpscalerShader.h.
   */
  int ren_TaaTextures = 1;
  /**
   * Added in our engine implementation: who makes the picture. See scfa/gal/upscale/Upscaler.h.
   */
  int ren_Upscaler = 0;

  namespace
  {
    TConVar<int> gTConVar_ren_Upscaler(
      "ren_Upscaler",
      "ren_Taa: which program makes the picture from a world drawn smaller than the view and from the last frames. 0 "
      "(the default) our own; 1 AMD's FSR 3.1, on graphics cards that can (the log says so), for a 3D resolution up to "
      "100 %. FSR takes more graphics memory and time, and ren_ShadingRate has no effect with it.",
      &ren_Upscaler
    );

    TConVar<int> gTConVar_ren_TaaPack(
      "ren_TaaPack",
      "ren_Taa: 1 (the default) the last frames are kept at 16 bits a channel, half the graphics memory and half of "
      "what the resolve reads and writes a pixel; 0 four floats a pixel, as before.",
      &ren_TaaPack
    );

    TConVar<int> gTConVar_ren_TaaTiles(
      "ren_TaaTiles",
      "ren_Taa: 1 (the default) the resolve reads the pixels round a group of 8x8 once for the group; 0 every pixel "
      "reads its own neighbours. The same picture; not while the world is drawn smaller than the view.",
      &ren_TaaTiles
    );

    TConVar<int> gTConVar_ren_TaaTextures(
      "ren_TaaTextures",
      "ren_Taa: 1 (the default) the resolve writes the picture that sharpening and grading read itself; 0 a draw over "
      "the view copies it there, as before. The same picture. Only on graphics cards that can (the log says so).",
      &ren_TaaTextures
    );

    TConVar<int> gTConVar_ren_TaaMotion(
      "ren_TaaMotion",
      "ren_Taa: 1 (the default) a unit that moves reads the last frames where it was, so it stays as sharp as the "
      "ground; 0 everything reads them where the ground was, as before.",
      &ren_TaaMotion
    );

    TConVar<int> gTConVar_ren_TaaSharp(
      "ren_TaaSharp",
      "ren_Taa: 1 (the default) the last frames are read with a sharp filter, and a world drawn smaller than the view "
      "reads its textures finer, takes more sub-pixel offsets in turn and is enlarged by the samples round each pixel; "
      "0 as before: bilinear, 8 offsets, the nearest sample. 1 costs a few reads a pixel more.",
      &ren_TaaSharp
    );

    TConVar<int> gTConVar_ren_Taa(
      "ren_Taa",
      "Direct3D 12 and Vulkan: temporal anti-aliasing - each frame the world is drawn a fraction of a pixel apart and "
      "blended with the last frames, so edges, thin lines and far detail stop crawling. Replaces FXAA while on. 1 on, "
      "0 "
      "off (default).",
      &ren_Taa
    );
    TConVar<float> gTConVar_ren_TaaHistory(
      "ren_TaaHistory",
      "ren_Taa: how much of the last frames a pixel keeps, 0 to 0.97 (0.9 the default); more is smoother and softer.",
      &ren_TaaHistory
    );

    TConVar<int> gTConVar_ren_TaaReject(
      "ren_TaaReject",
      "ren_Taa: where the point a pixel shows was at another distance from the camera in the last frame (a unit moved "
      "away from it or onto it), the last frames are not blended in there, so moving units leave no trail. 1 on (the "
      "default), 0 off.",
      &ren_TaaReject
    );

    TConVar<float> gTConVar_ren_RenderScale(
      "ren_RenderScale",
      "The world is drawn at this share of the view's width and height (0.33 to 2; 1 is full size; -1, Default, is "
      "75% but at least 1920x1080 or the full size, where a new profile on most computers starts; 0, Adaptive, goes "
      "by the frame time, see ren_RenderScaleFps and ren_RenderScaleHighest). With ren_Taa its "
      "pass rebuilds the full view from it and the last frames (temporal upscaling), otherwise it is scaled up. Lower "
      "is faster on a slow graphics card and softer. Above 1 the world is drawn larger and shrunk to the view: smooth "
      "edges and finer detail, for the square of the share in work, and at most a quarter of the graphics memory. The "
      "interface and strategic icons stay full size.",
      &ren_RenderScale
    );

    /**
     * The radical inverse of `index` in `base`: the Halton sequence, 0 to 1.
     */
    [[nodiscard]] float Halton(
      std::uint32_t index,
      const std::uint32_t base
    )
    {
      float fraction = 1.0f;
      float result = 0.0f;
      while (index > 0U) {
        fraction /= static_cast<float>(base);
        result += fraction * static_cast<float>(index % base);
        index /= base;
      }
      return result;
    }

    /**
     * ren_TaaHistory as the resolve takes it.
     */
    [[nodiscard]] float HistoryShare()
    {
      return std::clamp(ren_TaaHistory, 0.0f, 0.97f);
    }
  } // namespace

  void TemporalAA::EndWorldTextures() noexcept
  {
    scfa::gal::effects::gTextureDetail = 0;
  }

  TemporalAA& TemporalAA::Get()
  {
    static TemporalAA sTemporalAA;
    return sTemporalAA;
  }

  bool TemporalAA::IsActive()
  {
    if (ren_Taa <= 0) {
      ForgetFrames();
      mPending = false;
      return false;
    }
    scfa::gal::Device* const device = scfa::gal::Device::GetInstance();
    const scfa::gal::OutputContext* const head = device != nullptr ? device->GetHeadOutputContext(0U) : nullptr;
    if (head == nullptr || head->surface == nullptr) {
      return false;
    }
    const scfa::gal::TemporalUpscaler::Form form{ren_TaaPack != 0, ren_TaaSharp != 0, ren_TaaTextures};
    const scfa::gal::RenderTargetContext* const window = head->surface->GetContext();
    const scfa::view::Extent size{static_cast<int>(window->width_), static_cast<int>(window->height_)};
    if (mUpscaler.Prepare(*device, form, size, BackendReadsBoundDepth(*device))) {
      mUnitMotion.Reset();
    }
    mUpscaler.Set({HistoryShare(), ren_TaaReject > 0, ren_TaaTiles != 0});
    if (ren_Upscaler == 1) {
      mFsr3.Prepare(*device, size);
    }
    return mUpscaler.Usable();
  }

  bool TemporalAA::TakesNoLargerWorld() const noexcept
  {
    return ren_Taa > 0 && ren_Upscaler == 1 && mFsr3.Usable();
  }

  bool TemporalAA::ChooseUpscaler(
    const bool fsr3,
    const scfa::view::Extent drawn,
    const scfa::view::Extent view
  )
  {
    const bool chosen = fsr3 && mFsr3.MakeRoom(drawn, view);
    if (chosen != mWithFsr3) {
      mWithFsr3 = chosen;
      if (chosen) {
        mUpscaler.Free();
      } else {
        mFsr3.Free();
      }
    }
    return chosen || mUpscaler.MakeRoom(view.width, view.height);
  }

  GeomCamera3* TemporalAA::Jitter(
    const GeomCamera3& camera,
    const bool allowScale,
    const bool larger,
    const int windowWidth,
    const int windowHeight
  )
  {
    // The history is another picture after a map change, a replay going back, another camera, or a camera jump
    // (the eye moved more than a tenth of its height in one frame: a minimap click, a jump to a unit).
    const void* const map = REN_GetTerrainRes();
    const int tick = REN_GetGameTick();
    const float eye[3] = {camera.inverseView.r[3].x, camera.inverseView.r[3].y, camera.inverseView.r[3].z};
    const float dx = eye[0] - mHistoryEye[0];
    const float dy = eye[1] - mHistoryEye[1];
    const float dz = eye[2] - mHistoryEye[2];
    const float jump = 0.1f * std::max(std::abs(eye[1]), 10.0f);
    if (
      &camera != mHistoryCamera || map != mHistoryMap || tick < mHistoryTick ||
      dx * dx + dy * dy + dz * dz > jump * jump
    ) {
      ForgetFrames();
    }
    mHistoryCamera = &camera;
    mHistoryMap = map;
    mHistoryTick = tick;
    std::copy(eye, eye + 3, mHistoryEye);

    mJittered = camera;
    const float fullWidth = std::max(camera.viewport.r[3].z, 1.0f);
    const float fullHeight = std::max(camera.viewport.r[3].w, 1.0f);
    // Without the post passes or the history buffers the resolve can't run: an offset nothing takes back would
    // shake the picture by a fraction of a pixel every frame, so the world is drawn as it is.
    const scfa::view::Extent full{static_cast<int>(fullWidth), static_cast<int>(fullHeight)};
    const auto asItIs = [this] {
      mPending = false;
      ForgetFrames();
      ShadingRate::Get().Drop();
      return &mJittered;
    };
    const bool fsr3 = ren_Upscaler == 1 && mFsr3.Usable() && !larger && camera.viewport.r[3].x == 0.0f &&
      camera.viewport.r[3].y == 0.0f;
    if (!allowScale || (larger && !mUpscaler.TakesDepthApart()) || (!fsr3 && !ChooseUpscaler(false, full, full))) {
      return asItIs();
    }
    // ren_RenderScale: the world is drawn into the top-left share of the view; the resolve rebuilds the rest (only
    // with the history for the full view, so a resolve that couldn't run never leaves the world in a corner).
    // or ren_BackdropScale; with Adaptive, the share that holds its frame rate, up to this one. A world
    // larger than the view (`larger`) comes here at the view's size; one there were no targets for is drawn at it.
    mScale = larger ? 1.0f
                    : REN_DynamicRenderScale(
                        std::min(REN_RenderShareCeiling(fullWidth, fullHeight, windowWidth, windowHeight), 1.0f),
                        windowWidth,
                        windowHeight
                      );
    // Default promises a size (REN_DefaultPictureText), so it is rounded up as there; the other shares round down.
    const auto side = [this](const float full) {
      return REN_RenderScaleSetting() < 0.0f
        ? static_cast<float>(scfa::gal::RenderScaleExtent(static_cast<std::uint32_t>(full), mScale))
        : std::max(std::floor(full * mScale), 1.0f);
    };
    const float width = side(fullWidth);
    const float height = side(fullHeight);
    if (fsr3 && !ChooseUpscaler(true, {static_cast<int>(width), static_cast<int>(height)}, full)) {
      return asItIs();
    }
    // Offsets of the Halton (2, 3) sequence, within the pixel; in clip space x grows right and y up.
    mFrameDrawn = mFrame;
    const std::uint32_t places = mWithFsr3 ? scfa::gal::Fsr3JitterPlaces(mScale)
      : ren_TaaSharp != 0                  ? scfa::gal::JitterPlaces(mScale)
                                           : 8U;
    const std::uint32_t step = (mFrame++ % places) + 1U;
    mJitterPixels[0] = Halton(step, 2U) - 0.5f;
    mJitterPixels[1] = Halton(step, 3U) - 0.5f;
    const float jitterX = mJitterPixels[0] * 2.0f / width;
    const float jitterY = -mJitterPixels[1] * 2.0f / height;
    // Row vectors: clip.x += jitter * clip.w, for perspective (w from z, row 2) and orthographic (w = 1, row 3).
    scfa::gal::Matrix projection = camera.projection;
    projection.r[2].x += jitterX * projection.r[2].w;
    projection.r[3].x += jitterX * projection.r[3].w;
    projection.r[2].y += jitterY * projection.r[2].w;
    projection.r[3].y += jitterY * projection.r[3].w;
    mJittered.SetProjection(projection);
    // SetProjection rebuilds the viewport rows without the LOD scale; the rest of the camera stays the view's.
    mJittered.viewport = camera.viewport;
    mJittered.lodScale = camera.lodScale;
    if (width < fullWidth || height < fullHeight) {
      // A smaller viewport, as a split view has: the passes size themselves from it (WRenViewport's local screen,
      // the terrain's water mapping). The per-pixel rows (r[0..2]) stay the full view's, so markers sized in pixels
      // (selection brackets, footprints) come out their size on screen once the picture is scaled up.
      mJittered.viewport.r[3].z = width;
      mJittered.viewport.r[3].w = height;
    }
    mLowWidth = static_cast<int>(width);
    mLowHeight = static_cast<int>(height);
    mFullRect[0] = static_cast<int>(camera.viewport.r[3].x);
    mFullRect[1] = static_cast<int>(camera.viewport.r[3].y);
    mFullRect[2] = static_cast<int>(fullWidth);
    mFullRect[3] = static_cast<int>(fullHeight);
    mViewProjection = camera.viewProjection;
    mInverseViewProjection = EyeRelativeInverseViewProjection(camera);
    mEye[0] = camera.inverseView.r[3].x;
    mEye[1] = camera.inverseView.r[3].y;
    mEye[2] = camera.inverseView.r[3].z;
    mPending = true;
    mUnitMotion.Drop();
    if (larger) {
      ShadingRate::Get().Drop(); // its tiles are the view's; and a larger world is asked for its detail
    } else {
      UpdateShadingRate();
    }
    if (ren_TaaSharp != 0) {
      scfa::gal::effects::gTextureDetail = scfa::gal::effects::TextureDetailOf(mScale);
    }
    return &mJittered;
  }

  void TemporalAA::NoteUnits(
    const MeshRenderer& meshes
  )
  {
    if (mPending && HasHistory() && ren_TaaMotion != 0) {
      mUnitMotion.Collect(meshes, mViewProjection, mEye, mFullRect[2], mFullRect[3]);
    }
  }

  void TemporalAA::UpdateShadingRate()
  {
    // FSR keeps none, and after a change to it our own has none either.
    scfa::gal::GpuBuffer* const distance = mUpscaler.HistoryDistance(mFullRect[2], mFullRect[3]);
    scfa::gal::Device* const device = scfa::gal::Device::GetInstance();
    if (distance == nullptr || device == nullptr) {
      ShadingRate::Get().Drop();
      return;
    }
    ShadingRateFrame frame{};
    frame.historyDistance = distance;
    frame.inverseViewProjection = &mInverseViewProjection;
    for (int row = 0; row < 4; ++row) {
      frame.viewW[row] = mViewProjection.r[row].w;
    }
    std::copy(mEye, mEye + 3, frame.eye);
    frame.viewWidth = mFullRect[2];
    frame.viewHeight = mFullRect[3];
    frame.drawnX = mFullRect[0];
    frame.drawnY = mFullRect[1];
    frame.drawnWidth = mLowWidth;
    frame.drawnHeight = mLowHeight;
    frame.number = mFrameDrawn;
    frame.historyShare = HistoryShare();
    ShadingRate::Get().Update(*device, frame);
  }

  bool TemporalAA::Resolve(
    scfa::gal::RenderTarget& copy,
    const ScaledWorldDepth& worldDepth,
    const scfa::view::Area& view,
    const bool composite
  )
  {
    EndWorldTextures();
    if (!mPending) {
      return false;
    }
    mPending = false;

    scfa::gal::UpscaleInput input{.colour = copy};
    input.drawn = {view.x, view.y, std::min(mLowWidth, view.width), std::min(mLowHeight, view.height)};
    input.view = view;
    input.depth = worldDepth.target;
    input.depthDrawn = worldDepth.view;
    const UnitMotion::Buffers units = mUnitMotion.Upload();
    input.movers = {units.units, units.tiles, units.columns, UnitMotionGrid::kSquare};
    std::copy(mJitterPixels, mJitterPixels + 2, input.jitter);
    input.viewProjection = mViewProjection;
    input.inverseViewProjection = mInverseViewProjection;
    std::copy(mEye, mEye + 3, input.eye);
    if (const ShadingRate& rates = ShadingRate::Get(); rates.SnowBlocksDrawn()) {
      input.shadedBlocks = snowblocks::Packed(rates.SnowPlace());
    }
    input.draws = composite;
    if (!Current().Upscale(input)) {
      return false;
    }
    mUnitMotion.EndFrame();
    return true;
  }
} // namespace moho

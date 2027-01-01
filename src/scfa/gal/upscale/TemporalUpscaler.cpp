// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "scfa/gal/upscale/TemporalUpscaler.h"

#include <algorithm>
#include <string>

#include "scfa/core/utils/Logging.h"
#include "scfa/gal/Device.hpp"
#include "scfa/gal/GpuDriven.h"
#include "scfa/gal/RenderProfiler.h"
#include "scfa/gal/RenderTarget.hpp"
#include "scfa/gal/RenderTargetContext.hpp"
#include "scfa/gal/upscale/MoversShader.h"
#include "scfa/gal/upscale/TemporalUpscalerShader.h"

namespace scfa::gal
{
  namespace
  {
    struct TaaConstants
    {
      Matrix inverseViewProjection;
      Matrix prevViewProjection;
      float viewRect[4];
      float params[4];
      float lowRect[4];
      float jitter[4];
      float viewW[4];
      float eye[4];
      float depthRect[4];
      float unitGrid[4];
    };
    static_assert(sizeof(TaaConstants) == 256, "TaaConstants matches the shader's cbuffer");
  } // namespace

  bool TemporalUpscaler::Prepare(
    Device& device,
    const Form& form,
    const view::Extent window,
    const bool readsBoundDepth
  )
  {
    const bool another = window != mWindow;
    mWindow = window;
    if (&device == mDevice && form == mForm && !(mRefused && another)) {
      return false;
    }
    mRefused = false;
    mDevice = &device;
    mForm = form;
    mTextures = 0;
    mUsable = false;
    mCompute.reset();
    mTilesCompute.reset();
    mApartCompute.reset();
    mApartTried = false;
    mComposite.reset();
    Free();
    constexpr std::uint32_t kNeeded = kGpuFeatureVertexPulling | kGpuFeatureCompute;
    const std::uint32_t features = device.GetGpuDrivenFeatures();
    if (readsBoundDepth && (features & kNeeded) == kNeeded) {
      mTextures = TaaTexturesFor(form.textures, (features & kGpuFeatureTextureWrites) != 0U);
      mCompute = MakeCompute("", nullptr);
      if (mCompute == nullptr && mTextures > 0) {
        mTextures = 0;
        mCompute = MakeCompute("", nullptr);
      }
      mTilesCompute = MakeCompute("Tiles", "TAA_TILES");

      const std::string source = std::string(form.packed ? "#define TAA_PACKED 1\n" : "") +
        (form.sharp ? "#define TAA_SHARP 1\n" : "") + kMoversShaderSource + kTemporalAAShaderSource;
      GpuProgramDesc composite{};
      composite.name = form.packed ? "TemporalAACompositePacked" : "TemporalAAComposite";
      composite.source = source.c_str();
      composite.sourceBytes = source.size();
      composite.vertexEntry = "TaaCompositeVS";
      composite.pixelEntry = "TaaCompositePS";
      composite.blend = GpuBlend::Opaque;
      composite.colorWriteMask = 0x0FU; // alpha is the glow amount
      composite.depthTest = false;
      composite.depthWrite = false;
      composite.cullBackFaces = false;
      mComposite = device.CreateGpuProgram(composite);
    }
    mUsable = mCompute != nullptr && mComposite != nullptr;
    if (mUsable) {
      scfa::Logf("TAA: on this renderer (ren_Taa), ren_TaaTextures %d", mTextures);
    }
    return true;
  }

  bool TemporalUpscaler::MakeRoom(
    const int width,
    const int height
  )
  {
    if (!mUsable || width < 8 || height < 8) {
      return false;
    }
    const std::uint32_t needed = static_cast<std::uint32_t>(width) * static_cast<std::uint32_t>(height);
    const auto allMade = [this] {
      return mHistory[0] != nullptr && mHistory[1] != nullptr && mHistoryDistance[0] != nullptr &&
        mHistoryDistance[1] != nullptr;
    };
    if (allMade() && needed <= mHistoryCapacity) {
      return true;
    }
    for (int index = 0; index < 2; ++index) {
      GpuBufferDesc desc{};
      desc.name = "TemporalAAHistory";
      desc.stride = mForm.packed ? 2U * sizeof(std::uint32_t) : 4U * sizeof(float);
      desc.capacity = needed;
      desc.shaderWrite = true;
      mHistory[index] = mDevice->CreateGpuBuffer(desc);
      desc.name = "TemporalAAHistoryDistance";
      desc.stride = sizeof(float);
      mHistoryDistance[index] = mDevice->CreateGpuBuffer(desc);
    }
    mHistoryCapacity = allMade() ? needed : 0U;
    mHistoryValid = false;
    if (mHistoryCapacity == 0U) {
      Refuse(width, height);
    }
    return mHistoryCapacity != 0U;
  }

  void TemporalUpscaler::Refuse(
    const int width,
    const int height
  )
  {
    mRefused = true;
    mUsable = false;
    Free();
    scfa::Warnf("TAA: no memory for its frames of %dx%d, off until the window has another size", width, height);
  }

  void TemporalUpscaler::Free() noexcept
  {
    for (int index = 0; index < 2; ++index) {
      mHistory[index].reset();
      mHistoryDistance[index].reset();
    }
    mHistoryCapacity = 0U;
    mHistoryValid = false;
    mPicture.reset();
    mPictureWritten = false;
  }

  bool TemporalUpscaler::MakePicture(
    RenderTarget& colour,
    const bool whole
  )
  {
    const RenderTargetContext* const size = colour.GetContext();
    const int width = whole ? static_cast<int>(size->width_) : 8;
    const int height = whole ? static_cast<int>(size->height_) : 8;
    if (mPicture != nullptr && (!whole || (mPictureSize[0] == width && mPictureSize[1] == height))) {
      return true;
    }
    mPicture = mDevice->CreateWritableTarget(
      static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height), GpuTargetFormat::Rgba8
    );
    mPictureSize[0] = width;
    mPictureSize[1] = height;
    if (mPicture == nullptr) {
      Refuse(width, height);
    }
    return mPicture != nullptr;
  }

  std::shared_ptr<GpuProgram> TemporalUpscaler::MakeCompute(
    const char* const part,
    const char* const define
  ) const
  {
    std::string source;
    const auto add = [&source](const char* const name) {
      source.append("#define ").append(name).append(" 1\n");
    };
    if (define != nullptr) {
      add(define);
    }
    if (mForm.packed) {
      add("TAA_PACKED");
    }
    if (mForm.sharp) {
      add("TAA_SHARP");
    }
    if (mTextures > 0) {
      add("TAA_FRAME_OUT");
    }
    source += kMoversShaderSource;
    source += kTemporalAAShaderSource;
    const std::string name =
      std::string("TemporalAA") + part + (mForm.packed ? "Packed" : "") + (mTextures > 0 ? "FrameOut" : "");
    GpuProgramDesc compute{};
    compute.name = name.c_str();
    compute.source = source.c_str();
    compute.sourceBytes = source.size();
    compute.computeEntry = "TaaCS";
    compute.writesTargets = mTextures > 0;
    return mDevice->CreateGpuProgram(compute);
  }

  bool TemporalUpscaler::TakesDepthApart()
  {
    if (!mApartTried && mDevice != nullptr) {
      mApartTried = true;
      mApartCompute = MakeCompute("DepthApart", "TAA_DEPTH_APART");
    }
    return mApartCompute != nullptr;
  }

  bool TemporalUpscaler::Upscale(
    const UpscaleInput& input
  )
  {
    mPictureWritten = false;
    const view::Area& view = input.view;
    if (!mUsable || view.width < 8 || view.height < 8) {
      mHistoryValid = false;
      return false;
    }
    const bool writesPicture = mTextures > 0 && !input.draws;
    if (!MakeRoom(view.width, view.height) || (mTextures > 0 && !MakePicture(input.colour, writesPicture))) {
      return false;
    }
    if (view.width != mHistoryWidth || view.height != mHistoryHeight) {
      mHistoryWidth = view.width;
      mHistoryHeight = view.height;
      mHistoryValid = false;
    }

    const auto rows = [](float (&row)[4], const view::Area& rect) {
      row[0] = static_cast<float>(rect.x);
      row[1] = static_cast<float>(rect.y);
      row[2] = static_cast<float>(rect.width);
      row[3] = static_cast<float>(rect.height);
    };
    TaaConstants constants{};
    // The camera without the offset: a still point lands on the same pixel centre as last frame, so the history isn't
    // resampled (and blurred) every frame by the offset.
    constants.inverseViewProjection = input.inverseViewProjection;
    constants.prevViewProjection = mLastViewProjection;
    std::copy(input.eye, input.eye + 3, constants.eye);
    constants.eye[3] = writesPicture ? 1.0f : 0.0f;
    rows(constants.viewRect, view);
    constants.params[0] = mSettings.historyShare;
    constants.params[1] = mHistoryValid ? 1.0f : 0.0f;
    const bool enlarged = input.drawn.width < view.width || input.drawn.height < view.height;
    constants.params[2] = enlarged ? 1.0f : 0.0f;
    constants.params[3] = enlarged ? 0.0f : input.shadedBlocks;
    rows(constants.lowRect, input.drawn);
    constants.jitter[0] = input.jitter[0];
    constants.jitter[1] = input.jitter[1];
    constants.jitter[2] = mSettings.rejects ? 1.0f : 0.0f;
    // Row vectors: clip w = x * m[0].w + y * m[1].w + z * m[2].w + m[3].w.
    for (int row = 0; row < 4; ++row) {
      constants.viewW[row] = input.viewProjection.r[row].w;
    }

    const bool apart = input.depth != nullptr;
    if (apart) {
      rows(constants.depthRect, input.depthDrawn);
      if (!TakesDepthApart()) {
        mHistoryValid = false;
        return false;
      }
    }

    UpscaleMovers movers = input.movers;
    if (movers.units == nullptr || movers.tiles == nullptr) {
      // Any buffer does for what is then not read.
      movers = {mHistoryDistance[mCurrent].get(), mHistoryDistance[mCurrent].get(), 0, movers.square};
    }
    constants.unitGrid[0] = static_cast<float>(movers.square);
    constants.unitGrid[1] = static_cast<float>(movers.columns);
    constants.unitGrid[2] = movers.columns > 0 ? 1.0f : 0.0f;

    const int read = mCurrent;
    const int write = 1 - mCurrent;
    GpuDispatch dispatch{};
    dispatch.program = apart
      ? mApartCompute.get()
      : (mSettings.tiles && !enlarged && mTilesCompute != nullptr ? mTilesCompute : mCompute).get();
    dispatch.bindings.constants = &constants;
    dispatch.bindings.constantBytes = sizeof(constants);
    dispatch.bindings.readBuffers[0] = mHistory[read].get();
    dispatch.bindings.readBuffers[1] = mHistoryDistance[read].get();
    dispatch.bindings.readBuffers[2] = movers.units;
    dispatch.bindings.readBuffers[3] = movers.tiles;
    dispatch.bindings.writeBuffers[0] = mHistory[write].get();
    dispatch.bindings.writeBuffers[1] = mHistoryDistance[write].get();
    dispatch.bindings.writeTargets[0] = mPicture.get();
    dispatch.bindings.targets[0] = &input.colour;
    dispatch.bindings.readBoundDepth = !apart;
    dispatch.bindings.depthTarget = input.depth;
    dispatch.groupsX = (static_cast<std::uint32_t>(view.width) + 7U) / 8U;
    dispatch.groupsY = (static_cast<std::uint32_t>(view.height) + 7U) / 8U;
    {
      const RenderProfileScope profile("TaaBlend");
      mDevice->DispatchGpuProgram(dispatch);
    }

    mCurrent = write;
    mHistoryValid = true;
    mPictureWritten = writesPicture;
    mLastViewProjection = input.viewProjection;
    if (input.draws) {
      Draw(view);
    }
    return true;
  }

  void TemporalUpscaler::Draw(
    const view::Area& view
  )
  {
    const RenderProfileScope profile("TaaCopy");
    TaaConstants constants{};
    constants.viewRect[0] = static_cast<float>(view.x);
    constants.viewRect[1] = static_cast<float>(view.y);
    constants.viewRect[2] = static_cast<float>(view.width);
    constants.viewRect[3] = static_cast<float>(view.height);
    GpuDrawCall draw{};
    draw.program = mComposite.get();
    draw.bindings.constants = &constants;
    draw.bindings.constantBytes = sizeof(constants);
    draw.bindings.readBuffers[0] = mHistory[mCurrent].get();
    draw.vertexCountPerInstance = 3U;
    draw.instanceCount = 1U;
    mDevice->DrawGpuProgram(draw);
  }
} // namespace scfa::gal

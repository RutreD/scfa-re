// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (ren_Taa): our own temporal upscaler, which also smooths the edges of a world
// drawn at full size. Its shader and how it works: TemporalUpscalerShader.h.

#include <cstdint>
#include <memory>

#include "scfa/gal/upscale/Upscaler.h"

namespace scfa::gal
{
  class GpuProgram;

  class TemporalUpscaler final : public Upscaler
  {
  public:
    /**
     * @brief How it is built: another one takes other programs and buffers, so the last frames are gone.
     */
    struct Form
    {
      bool packed = true; // ren_TaaPack
      bool sharp = true;  // ren_TaaSharp
      int textures = 1;   // ren_TaaTextures, as asked

      friend bool operator==(const Form&, const Form&) noexcept = default;
    };

    /**
     * @brief What may change in any frame.
     */
    struct Settings
    {
      float historyShare = 0.9f; // ren_TaaHistory
      bool rejects = true;       // ren_TaaReject
      bool tiles = true;         // ren_TaaTiles
    };

    /**
     * @brief Makes the programs for a device and a form, if they are others than the last time; true when they were.
     * @param window Its size: after a refusal for want of memory, another one is a reason to try again.
     * @param readsBoundDepth The device gives dispatches the bound depth to read.
     */
    bool Prepare(Device& device, const Form& form, view::Extent window, bool readsBoundDepth);

    /**
     * @brief The device can do it, and had the memory so far.
     */
    [[nodiscard]] bool Usable() const noexcept
    {
      return mUsable;
    }

    /**
     * @brief Makes room for the last frames of a view of that size. Asked before the world is drawn for it.
     */
    [[nodiscard]] bool MakeRoom(int width, int height);

    /**
     * @brief Frees the last frames while another upscaler works; the programs stay.
     */
    void Free() noexcept;

    /**
     * @brief Whether the depth may be of another size than the view: that of a world drawn larger than it.
     */
    [[nodiscard]] bool TakesDepthApart();

    void Set(
      const Settings& settings
    ) noexcept
    {
      mSettings = settings;
    }

    [[nodiscard]] bool Upscale(const UpscaleInput& input) override;
    [[nodiscard]] RenderTarget* Picture() const noexcept override
    {
      return mPictureWritten ? mPicture.get() : nullptr;
    }
    void Draw(const view::Area& view) override;
    void Forget() noexcept override
    {
      mHistoryValid = false;
    }

    /**
     * @brief The last frame can be read.
     */
    [[nodiscard]] bool HasHistory() const noexcept
    {
      return mHistoryValid;
    }

    /**
     * @brief Each pixel's distance along the view in the last frame (ren_ShadingRate reads it); none where that was of
     * another size.
     */
    [[nodiscard]] GpuBuffer* HistoryDistance(
      const int width,
      const int height
    ) const noexcept
    {
      return mHistoryValid && mHistoryWidth == width && mHistoryHeight == height ? mHistoryDistance[mCurrent].get()
                                                                                 : nullptr;
    }

  private:
    /**
     * @brief The resolve, with the lines that its form asks for and one more in front of the source.
     */
    [[nodiscard]] std::shared_ptr<GpuProgram> MakeCompute(const char* part, const char* define) const;

    /**
     * @brief The texture that the resolve writes: the whole window's, or a token one where it is bound but not written.
     */
    [[nodiscard]] bool MakePicture(RenderTarget& colour, bool whole);

    /**
     * @brief No memory: says so once, and leaves this frame and those after it to another upscaler.
     */
    void Refuse(int width, int height);

    Device* mDevice = nullptr;
    Form mForm;
    view::Extent mWindow{};
    bool mRefused = false;
    Settings mSettings;
    bool mUsable = false;
    int mTextures = 0; // what the renderer and the programs made of Form::textures
    std::shared_ptr<GpuProgram> mCompute;
    std::shared_ptr<GpuProgram> mTilesCompute; // the same for a world drawn at full size
    std::shared_ptr<GpuProgram> mApartCompute; // for a depth of another size, made when first needed
    bool mApartTried = false;
    std::shared_ptr<GpuProgram> mComposite;
    std::shared_ptr<RenderTarget> mPicture;
    int mPictureSize[2]{};
    bool mPictureWritten = false;
    std::shared_ptr<GpuBuffer> mHistory[2];
    std::shared_ptr<GpuBuffer> mHistoryDistance[2];
    std::uint32_t mHistoryCapacity = 0U;
    int mHistoryWidth = 0;
    int mHistoryHeight = 0;
    int mCurrent = 0; // the history that the last frame wrote
    bool mHistoryValid = false;
    Matrix mLastViewProjection{};
  };
} // namespace scfa::gal

// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (ren_Upscaler, issue #1113): AMD's FSR 3.1 upscaler from its own shaders
// (dependencies/fsr3), on every device with kGpuFeatureManyTextures. This is what the SDK's C++ does for them: the
// textures it keeps, its constants and the order of its seven passes, plus two things of ours. Where each pixel was a
// frame ago is a picture that is made here from the depth, the cameras and the units that moved. And FSR gives a colour
// alone, so a last pass blends the glow amount, which the bloom reads from alpha, and writes both into the picture.

#include <array>
#include <chrono>
#include <cstdint>
#include <memory>

#include "scfa/gal/upscale/Upscaler.h"

namespace scfa::gal
{
  class GpuProgram;
  enum class GpuTargetFormat : std::uint8_t;

  /**
   * @brief How many offsets a world drawn at `share` of the view's size takes in turn: eight for each pixel of the
   * view.
   */
  [[nodiscard]] std::uint32_t Fsr3JitterPlaces(float share) noexcept;

  class Fsr3Upscaler final : public Upscaler
  {
  public:
    Fsr3Upscaler();
    ~Fsr3Upscaler() override;

    /**
     * @brief Begins to compile the programs for a device that they are not made for yet. That takes seconds the first
     * time, on other threads (Device::RunInBackground).
     */
    void Prepare(Device& device, view::Extent window);

    /**
     * @brief The programs are compiled, and there was memory so far.
     */
    [[nodiscard]] bool Usable() const noexcept;

    /**
     * @brief Makes room for a world of `drawn` pixels and a view of `view` in a window of that size. Asked before the
     * world is drawn for it. False for sizes it can't take.
     */
    [[nodiscard]] bool MakeRoom(view::Extent drawn, view::Extent view);

    /**
     * @brief Frees the textures while another upscaler works; the programs stay.
     */
    void Free() noexcept;

    /**
     * @brief Takes the bound depth only, and a view whose corner is the window's.
     */
    [[nodiscard]] bool Upscale(const UpscaleInput& input) override;
    [[nodiscard]] RenderTarget* Picture() const noexcept override;
    void Draw(const view::Area& view) override;
    void Forget() noexcept override
    {
      mHistoryValid = false;
    }
    [[nodiscard]] bool HasHistory() const noexcept
    {
      return mHistoryValid;
    }

  private:
    struct Programs;
    struct Constants;
    enum TextureName : std::uint8_t;
    static constexpr int kTextures = 25;

    void MakeTexture(TextureName name, view::Extent size, GpuTargetFormat format, std::uint32_t levels = 1U);
    /**
     * The picture as large as the frame that it replaces, whose readers go by the size of the texture. False without
     * memory.
     */
    [[nodiscard]] bool MakePicture(view::Extent view);
    [[nodiscard]] RenderTarget* At(
      const TextureName name
    ) const noexcept
    {
      return mTextures[name].get();
    }
    /**
     * @brief Writes one value into every pixel of a mip level.
     */
    void Clear(TextureName name, const float (&value)[4], std::uint32_t level = 0U);
    void WriteMotion(const UpscaleInput& input);
    [[nodiscard]] bool FillConstants(const UpscaleInput& input);
    void RunPasses(const UpscaleInput& input);
    void Finish(const UpscaleInput& input);

    Device* mDevice = nullptr;
    view::Extent mWindow{};
    std::shared_ptr<Programs> mPrograms;
    bool mRefused = false; // no memory, until the window has another size
    std::array<std::shared_ptr<RenderTarget>, kTextures> mTextures;
    std::array<view::Extent, kTextures> mSizes{};
    view::Extent mRoom{}; // the largest world that the textures hold
    view::Extent mView{};
    std::unique_ptr<Constants> mConstants;
    bool mCleared = false; // the textures that a first frame reads hold something
    bool mHistoryValid = false;
    bool mPictureWritten = false;
    int mTurn = 0; // which of each pair this frame writes
    Matrix mLastViewProjection{};
    std::chrono::steady_clock::time_point mLastFrame{};
  };
} // namespace scfa::gal

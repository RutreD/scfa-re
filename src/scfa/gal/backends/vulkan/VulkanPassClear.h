// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation: a clear as the start of a rendering pass, and what a pass loads and stores. A
// phone's GPU draws a pass in tiles: it loads the attachments' old contents from memory first and stores them after, so
// contents that a clear replaces are loaded for nothing, and so is a depth buffer that no draw of the pass uses.

#include <cstdint>
#include <optional>

#include <vulkan/vulkan.h>

namespace scfa::gal::vulkan
{
  /**
   * What a pass begins with in place of its attachments' old contents.
   */
  struct PassClear
  {
    VkImageAspectFlags aspects = 0U; ///< colour, depth, stencil: the ones cleared; the others keep their contents
    VkClearColorValue color{};
    VkClearDepthStencilValue depthStencil{};
  };

  /**
   * How a pass that begins with `clear` (null: with everything as it was) gets one of its aspects.
   */
  [[nodiscard]] inline VkAttachmentLoadOp LoadOpFor(
    const PassClear* const clear,
    const VkImageAspectFlagBits aspect
  ) noexcept
  {
    return (clear != nullptr && (clear->aspects & aspect) != 0U) ? VK_ATTACHMENT_LOAD_OP_CLEAR
                                                                 : VK_ATTACHMENT_LOAD_OP_LOAD;
  }

  /**
   * What a pass does with an attachment's memory; `cleared` is what a VK_ATTACHMENT_LOAD_OP_CLEAR gives it.
   */
  struct PassOps
  {
    VkAttachmentLoadOp load = VK_ATTACHMENT_LOAD_OP_LOAD;
    VkAttachmentStoreOp store = VK_ATTACHMENT_STORE_OP_STORE;
    VkClearValue cleared{};
  };

  /**
   * What an attachment's image holds, as far as a clear says it. A clear of all of it is only noted: the next pass that
   * draws in the image begins with it, and while nothing was drawn over it a pass needn't store it either.
   */
  class ImageContents
  {
  public:
    /**
     * All of the image is `value` now, which its memory doesn't hold yet.
     */
    void Clear(
      const VkClearValue& value
    ) noexcept
    {
      mCleared = value;
      mStored = false;
    }

    /**
     * A pass over all of the image begins, whose first draw writes this attachment or leaves it as it is.
     */
    [[nodiscard]] PassOps BeginPass(
      const bool written
    ) noexcept
    {
      if (!mCleared) {
        return {};
      }
      const VkClearValue value = *mCleared;
      if (written) {
        Overwritten();
        return {VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_STORE, value};
      }
      mStored = false;
      return {VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_DONT_CARE, value};
    }

    /**
     * Something else than the clear is in the image, and in its memory.
     */
    void Overwritten() noexcept
    {
      mCleared.reset();
      mStored = true;
    }

    /**
     * The memory holds the clear now.
     */
    void Stored() noexcept
    {
      mStored = true;
    }

    /**
     * Whether the memory lacks what the image holds, `Cleared()`: a use other than a pass needs it there first.
     */
    [[nodiscard]] bool OnlyNoted() const noexcept
    {
      return !mStored;
    }

    /**
     * What all of the image is since a clear, if nothing was drawn or copied over it.
     */
    [[nodiscard]] const std::optional<VkClearValue>& Cleared() const noexcept
    {
      return mCleared;
    }

  private:
    std::optional<VkClearValue> mCleared;
    bool mStored = true;
  };

  /**
   * Whether `area` is all of a pass of this size, which alone a load operation can clear.
   */
  [[nodiscard]] inline bool CoversPass(
    const VkRect2D& area,
    const std::uint32_t width,
    const std::uint32_t height
  ) noexcept
  {
    return area.offset.x == 0 && area.offset.y == 0 && area.extent.width == width && area.extent.height == height;
  }
} // namespace scfa::gal::vulkan

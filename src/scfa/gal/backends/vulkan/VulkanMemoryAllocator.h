// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation: device-memory sub-allocation, independent
// of texture formats.
#include <cstdint>
#include <map>
#include <memory>
#include <vector>

#ifndef VK_NO_PROTOTYPES
#define VK_NO_PROTOTYPES
#endif
#include <vulkan/vulkan.h>

namespace scfa::gal::vulkan
{
  /**
   * One sub-allocation of device memory.
   */
  struct Allocation
  {
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkDeviceSize offset = 0;
    VkDeviceSize size = 0;
    /**
     * Null unless the caller asked for host-visible memory. Where the CPU and the GPU share their memory (phones,
     * integrated GPUs) device-local memory is host-visible too, but the GPU may still read what is written there.
     */
    std::uint8_t* mapped = nullptr;
    std::int32_t block = -1;
    bool linear = false; // buffers and images live in separate blocks (bufferImageGranularity)
  };

  /**
   * Device memory in large blocks per memory type, first fit, with coalescing frees.
   */
  class MemoryAllocator
  {
  public:
    void Initialize(VkPhysicalDevice physicalDevice, VkDevice device);
    void Release() noexcept;

    /**
     * Throws a gal Error when no memory type fits or the device is out of memory.
     */
    [[nodiscard]] Allocation
    Allocate(const VkMemoryRequirements& requirements, VkMemoryPropertyFlags required, bool linear);
    /**
     * `emptied`: takes a block that isn't kept, for the caller to free; null: it is freed here.
     */
    void Free(const Allocation& allocation, std::vector<VkDeviceMemory>* emptied = nullptr) noexcept;
    /**
     * Bytes in device memory blocks (memory diagnostics).
     */
    [[nodiscard]] std::uint64_t BlockBytes() const noexcept;

  private:
    friend struct MemoryAllocatorTestAccess;

    struct Block
    {
      VkDeviceMemory memory = VK_NULL_HANDLE;
      VkDeviceSize size = 0;
      std::uint32_t type = 0;
      bool linear = false;
      std::uint8_t* mapped = nullptr;
      std::map<VkDeviceSize, VkDeviceSize> free; // offset -> size
    };

    [[nodiscard]] std::uint32_t FindType(std::uint32_t typeBits, VkMemoryPropertyFlags required) const;

    VkDevice mDevice = VK_NULL_HANDLE;
    VkPhysicalDeviceMemoryProperties mProperties{};
    std::vector<std::unique_ptr<Block>> mBlocks;
  };

} // namespace scfa::gal::vulkan

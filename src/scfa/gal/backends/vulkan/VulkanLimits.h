// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: what DeviceVulkan checks against the device's limits before it makes its
// pipeline layouts and GPU programs. Vulkan promises only its minimum limits (VkPhysicalDeviceLimits), which
// desktop GPUs exceed many times over and a phone's GPU need not: per shader stage 16 sampled images, 16
// samplers, 4 storage buffers and 12 uniform buffers, 128 threads in a compute work group, 64 fragment input
// components. Header-only and free of Vulkan calls, so that tests/vulkan/LimitsTests.cpp checks it
// with limits of its own.
#pragma once

#include <algorithm>
#include <cstdint>
#include <initializer_list>
#include <string>

#include <vulkan/vulkan_core.h>

namespace scfa::gal::vulkan
{
  /**
   * A descriptor set layout's bindings, as its VkDescriptorSetLayoutCreateInfo names them.
   */
  struct SetBindings
  {
    const VkDescriptorSetLayoutBinding* bindings = nullptr;
    std::uint32_t count = 0U;
  };

  /**
   * The descriptors that one stage sees or that a layout holds, of the five kinds DeviceVulkan's layouts have
   * (sampled images, samplers, storage and uniform buffers, storage images), each as its limits count it. Texel
   * buffers and input attachments, which those layouts don't have, are not counted, nor the ray-traced scene's
   * acceleration structure, whose limits are VkPhysicalDeviceAccelerationStructurePropertiesKHR's.
   */
  struct DescriptorCounts
  {
    std::uint32_t sampledImages = 0U;
    std::uint32_t samplers = 0U;
    std::uint32_t storageBuffers = 0U;
    std::uint32_t uniformBuffers = 0U;
    std::uint32_t storageImages = 0U;
  };

  /**
   * The descriptors of `sets` that a stage of `stages` sees, counted as the limits count them.
   */
  inline DescriptorCounts CountDescriptors(
    const std::initializer_list<SetBindings> sets,
    const VkShaderStageFlags stages
  ) noexcept
  {
    DescriptorCounts counts;
    for (const SetBindings& set : sets) {
      for (std::uint32_t index = 0U; index < set.count; ++index) {
        const VkDescriptorSetLayoutBinding& binding = set.bindings[index];
        if ((binding.stageFlags & stages) == 0U) {
          continue;
        }
        switch (binding.descriptorType) {
        case VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER:
          counts.sampledImages += binding.descriptorCount;
          counts.samplers += binding.descriptorCount;
          break;
        case VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE:
          counts.sampledImages += binding.descriptorCount;
          break;
        case VK_DESCRIPTOR_TYPE_SAMPLER:
          counts.samplers += binding.descriptorCount;
          break;
        case VK_DESCRIPTOR_TYPE_STORAGE_BUFFER:
        case VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC:
          counts.storageBuffers += binding.descriptorCount;
          break;
        case VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER:
        case VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC:
          counts.uniformBuffers += binding.descriptorCount;
          break;
        case VK_DESCRIPTOR_TYPE_STORAGE_IMAGE:
          counts.storageImages += binding.descriptorCount;
          break;
        default:
          break;
        }
      }
    }
    return counts;
  }

  /**
   * What a pipeline layout of `sets` holds beyond the device's `limits`.
   */
  inline std::string LayoutBeyondLimits(
    const VkPhysicalDeviceLimits& limits,
    const std::initializer_list<SetBindings> sets
  )
  {
    const auto beyond = [](const char* const what, const std::uint32_t count, const std::uint32_t limit) {
      return std::to_string(count) + " " + what + ", where the device allows " + std::to_string(limit);
    };
    for (const VkShaderStageFlagBits stage :
         {VK_SHADER_STAGE_VERTEX_BIT,
          VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT,
          VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT,
          VK_SHADER_STAGE_GEOMETRY_BIT,
          VK_SHADER_STAGE_FRAGMENT_BIT,
          VK_SHADER_STAGE_COMPUTE_BIT}) {
      const DescriptorCounts seen = CountDescriptors(sets, stage);
      if (seen.sampledImages > limits.maxPerStageDescriptorSampledImages) {
        return beyond("sampled images in a stage", seen.sampledImages, limits.maxPerStageDescriptorSampledImages);
      }
      if (seen.samplers > limits.maxPerStageDescriptorSamplers) {
        return beyond("samplers in a stage", seen.samplers, limits.maxPerStageDescriptorSamplers);
      }
      if (seen.storageBuffers > limits.maxPerStageDescriptorStorageBuffers) {
        return beyond("storage buffers in a stage", seen.storageBuffers, limits.maxPerStageDescriptorStorageBuffers);
      }
      if (seen.uniformBuffers > limits.maxPerStageDescriptorUniformBuffers) {
        return beyond("uniform buffers in a stage", seen.uniformBuffers, limits.maxPerStageDescriptorUniformBuffers);
      }
      if (seen.storageImages > limits.maxPerStageDescriptorStorageImages) {
        return beyond("storage images in a stage", seen.storageImages, limits.maxPerStageDescriptorStorageImages);
      }
      const std::uint32_t resources =
        seen.sampledImages + seen.storageBuffers + seen.uniformBuffers + seen.storageImages;
      if (resources > limits.maxPerStageResources) {
        return beyond("resources in a stage", resources, limits.maxPerStageResources);
      }
    }
    const DescriptorCounts held = CountDescriptors(sets, VK_SHADER_STAGE_ALL);
    if (held.sampledImages > limits.maxDescriptorSetSampledImages) {
      return beyond("sampled images in the layout", held.sampledImages, limits.maxDescriptorSetSampledImages);
    }
    if (held.samplers > limits.maxDescriptorSetSamplers) {
      return beyond("samplers in the layout", held.samplers, limits.maxDescriptorSetSamplers);
    }
    if (held.storageBuffers > limits.maxDescriptorSetStorageBuffers) {
      return beyond("storage buffers in the layout", held.storageBuffers, limits.maxDescriptorSetStorageBuffers);
    }
    if (held.uniformBuffers > limits.maxDescriptorSetUniformBuffers) {
      return beyond("uniform buffers in the layout", held.uniformBuffers, limits.maxDescriptorSetUniformBuffers);
    }
    if (held.storageImages > limits.maxDescriptorSetStorageImages) {
      return beyond("storage images in the layout", held.storageImages, limits.maxDescriptorSetStorageImages);
    }
    return {};
  }

  /**
   * The descriptors a device's update-after-bind pools must be able to hold in all: some 15 pools of AllocateSet's.
   */
  inline constexpr std::uint32_t kLeastAfterBindDescriptors = 1U << 20U;

  /**
   * What the effects' layout holds beyond the device's limits when set 0 (`textures`) comes from an update-after-bind
   * pool: Vulkan then counts only the other sets against `limits`, and all of them against the greater of each pair.
   */
  inline std::string LayoutBeyondAfterBindLimits(
    const VkPhysicalDeviceLimits& limits,
    const VkPhysicalDeviceVulkan12Properties& afterBind,
    const SetBindings& textures,
    const SetBindings& constants,
    const SetBindings& scene
  )
  {
    if (afterBind.maxUpdateAfterBindDescriptorsInAllPools < kLeastAfterBindDescriptors) {
      return "more update-after-bind descriptors than the device's " +
        std::to_string(afterBind.maxUpdateAfterBindDescriptorsInAllPools);
    }
    std::string beyond = LayoutBeyondLimits(limits, {constants, scene});
    if (!beyond.empty()) {
      return beyond;
    }
    const auto raise = [](std::uint32_t& limit, const std::uint32_t other) {
      limit = std::max(limit, other);
    };
    // maxPerStageResources stays: a pipeline's layout keeps to it with every kind of pool.
    VkPhysicalDeviceLimits raised = limits;
    raise(raised.maxPerStageDescriptorSamplers, afterBind.maxPerStageDescriptorUpdateAfterBindSamplers);
    raise(raised.maxPerStageDescriptorSampledImages, afterBind.maxPerStageDescriptorUpdateAfterBindSampledImages);
    raise(raised.maxPerStageDescriptorStorageBuffers, afterBind.maxPerStageDescriptorUpdateAfterBindStorageBuffers);
    raise(raised.maxPerStageDescriptorUniformBuffers, afterBind.maxPerStageDescriptorUpdateAfterBindUniformBuffers);
    raise(raised.maxDescriptorSetSamplers, afterBind.maxDescriptorSetUpdateAfterBindSamplers);
    raise(raised.maxDescriptorSetSampledImages, afterBind.maxDescriptorSetUpdateAfterBindSampledImages);
    raise(raised.maxDescriptorSetStorageBuffers, afterBind.maxDescriptorSetUpdateAfterBindStorageBuffers);
    raise(raised.maxDescriptorSetUniformBuffers, afterBind.maxDescriptorSetUpdateAfterBindUniformBuffers);
    return LayoutBeyondLimits(raised, {textures, constants, scene});
  }

  /**
   * Whether a compute work group of `size` threads, as the module declares it, fits the device's `limits`.
   */
  inline bool WorkGroupFits(
    const VkPhysicalDeviceLimits& limits,
    const std::uint32_t (&size)[3]
  ) noexcept
  {
    const std::uint64_t threads = std::uint64_t{size[0]} * size[1] * size[2];
    return size[0] <= limits.maxComputeWorkGroupSize[0] && size[1] <= limits.maxComputeWorkGroupSize[1] &&
      size[2] <= limits.maxComputeWorkGroupSize[2] && threads <= limits.maxComputeWorkGroupInvocations;
  }

  /**
   * The device's last fragment input location: four components each, of maxFragmentInputComponents as the device
   * reports it.
   */
  inline std::uint32_t LastFragmentInputLocation(
    const VkPhysicalDeviceLimits& limits
  ) noexcept
  {
    return std::max(limits.maxFragmentInputComponents / 4U, 1U) - 1U;
  }

  /**
   * The depth bias clamp a pipeline takes: the rasterizer state's on a device made with the depthBiasClamp
   * feature, else 0, the only clamp Vulkan allows without it.
   */
  inline float PipelineDepthBiasClamp(
    const bool depthBiasClampFeature,
    const float clamp
  ) noexcept
  {
    return depthBiasClampFeature ? clamp : 0.0f;
  }
} // namespace scfa::gal::vulkan

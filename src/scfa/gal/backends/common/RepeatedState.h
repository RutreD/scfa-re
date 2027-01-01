// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation.
//
// What a command list is known to hold while a device records into it, so that a state call which repeats it can be
// left out (`d3d_StateFilter`). The devices set every piece of state for every draw, and most of those calls repeat
// the draw before.
//
// Each question below answers "does this call repeat what the list holds?" and remembers the new value when it
// doesn't. A value is known only after a call set it in this recording, so nothing is ever left out on a guess:
// `Forget` runs whenever the list starts anew or a call leaves its state uncertain, and a call in a form this
// doesn't follow (several viewports, a null buffer, a slot past the table) makes that one piece unknown again.
//
// Header-only and free of any graphics API's types, so it is tested without a device.

#include <cstdint>
#include <cstring>
#include <initializer_list>

namespace scfa::gal
{
  class RepeatedState
  {
  public:
    static constexpr unsigned kRootSlots = 16U;
    static constexpr unsigned kVertexSlots = 32U;

    enum class RootKind : std::uint8_t
    {
      Unknown,
      ConstantBuffer,
      Table,
      ShaderResource,
    };
    struct VertexBinding
    {
      std::uint64_t location = 0U;
      std::uint32_t bytes = 0U;
      std::uint32_t stride = 0U;
    };
    struct IndexBinding
    {
      std::uint64_t location = 0U;
      std::uint32_t bytes = 0U;
      std::uint32_t format = 0U;
    };
    struct Viewport
    {
      float x = 0.0f;
      float y = 0.0f;
      float width = 0.0f;
      float height = 0.0f;
      float minDepth = 0.0f;
      float maxDepth = 0.0f;
    };
    struct Scissor
    {
      std::int32_t left = 0;
      std::int32_t top = 0;
      std::int32_t right = 0;
      std::int32_t bottom = 0;
    };

    /**
     * Nothing is known about the list any more: it was reset or closed, or a call changed state behind this.
     */
    void Forget() noexcept
    {
      *this = RepeatedState{};
    }

    /**
     * New descriptor heaps: tables and addresses set against the old ones no longer stand. The signatures do.
     */
    void ForgetRootArguments() noexcept
    {
      for (Root* const root : {&mGraphics, &mCompute}) {
        for (RootArgument& argument : root->arguments) {
          argument = RootArgument{};
        }
      }
    }

    /**
     * A root signature. Another one drops every argument set under the old one, as the list itself does.
     */
    [[nodiscard]] bool RootSignature(
      const bool compute,
      const void* const signature
    ) noexcept
    {
      Root& root = compute ? mCompute : mGraphics;
      if (root.signatureKnown && root.signature == signature) {
        return true;
      }
      root = Root{};
      root.signature = signature;
      root.signatureKnown = true;
      return false;
    }

    /**
     * One root argument: a constant buffer or shader resource address, or a descriptor table's handle.
     */
    [[nodiscard]] bool SetRootArgument(
      const bool compute,
      const unsigned index,
      const RootKind kind,
      const std::uint64_t value
    ) noexcept
    {
      if (index >= kRootSlots || kind == RootKind::Unknown) {
        return false;
      }
      RootArgument& argument = (compute ? mCompute : mGraphics).arguments[index];
      if (argument.kind == kind && argument.value == value) {
        return true;
      }
      argument.kind = kind;
      argument.value = value;
      return false;
    }

    /**
     * The pipeline state; graphics and compute share the one the list holds.
     */
    [[nodiscard]] bool Pipeline(
      const void* const pipeline
    ) noexcept
    {
      if (mPipelineKnown && mPipeline == pipeline) {
        return true;
      }
      mPipeline = pipeline;
      mPipelineKnown = true;
      return false;
    }

    [[nodiscard]] bool Topology(
      const std::uint32_t topology
    ) noexcept
    {
      if (mTopologyKnown && mTopology == topology) {
        return true;
      }
      mTopology = topology;
      mTopologyKnown = true;
      return false;
    }

    /**
     * Four floats, compared bit by bit; null (the API's default factor) is passed on and leaves it unknown.
     */
    [[nodiscard]] bool BlendFactor(
      const float* const factor
    ) noexcept
    {
      if (factor == nullptr) {
        mBlendFactorKnown = false;
        return false;
      }
      if (mBlendFactorKnown && std::memcmp(mBlendFactor, factor, sizeof(mBlendFactor)) == 0) {
        return true;
      }
      std::memcpy(mBlendFactor, factor, sizeof(mBlendFactor));
      mBlendFactorKnown = true;
      return false;
    }

    [[nodiscard]] bool StencilReference(
      const std::uint32_t reference
    ) noexcept
    {
      if (mStencilReferenceKnown && mStencilReference == reference) {
        return true;
      }
      mStencilReference = reference;
      mStencilReferenceKnown = true;
      return false;
    }

    /**
     * Null (no index buffer) is passed on and leaves it unknown.
     */
    [[nodiscard]] bool IndexBuffer(
      const IndexBinding* const binding
    ) noexcept
    {
      if (binding == nullptr) {
        mIndexBufferKnown = false;
        return false;
      }
      if (
        mIndexBufferKnown && mIndexBuffer.location == binding->location && mIndexBuffer.bytes == binding->bytes &&
        mIndexBuffer.format == binding->format
      ) {
        return true;
      }
      mIndexBuffer = *binding;
      mIndexBufferKnown = true;
      return false;
    }

    /**
     * Vertex buffer slots `first` .. `first + count`. The call repeats only when every one of its slots does; a
     * call this can't follow (null buffers, no slots, a slot past the table) leaves every slot unknown.
     */
    [[nodiscard]] bool VertexBuffers(
      const unsigned first,
      const unsigned count,
      const VertexBinding* const bindings
    ) noexcept
    {
      if (bindings == nullptr || count == 0U || first >= kVertexSlots || count > kVertexSlots - first) {
        mVertexBuffersKnown = 0U;
        return false;
      }
      bool repeats = true;
      for (unsigned slot = 0U; slot < count; ++slot) {
        VertexBinding& held = mVertexBuffers[first + slot];
        const std::uint32_t bit = 1U << (first + slot);
        const bool same = (mVertexBuffersKnown & bit) != 0U && held.location == bindings[slot].location &&
          held.bytes == bindings[slot].bytes && held.stride == bindings[slot].stride;
        if (!same) {
          repeats = false;
          held = bindings[slot];
          mVertexBuffersKnown |= bit;
        }
      }
      return repeats;
    }

    /**
     * One viewport, compared bit by bit; any other count is passed on and leaves it unknown.
     */
    [[nodiscard]] bool Viewports(
      const unsigned count,
      const Viewport* const viewports
    ) noexcept
    {
      if (count != 1U || viewports == nullptr) {
        mViewportKnown = false;
        return false;
      }
      if (mViewportKnown && std::memcmp(&mViewport, viewports, sizeof(Viewport)) == 0) {
        return true;
      }
      mViewport = viewports[0];
      mViewportKnown = true;
      return false;
    }

    /**
     * One scissor rectangle; any other count is passed on and leaves it unknown.
     */
    [[nodiscard]] bool Scissors(
      const unsigned count,
      const Scissor* const rects
    ) noexcept
    {
      if (count != 1U || rects == nullptr) {
        mScissorKnown = false;
        return false;
      }
      if (
        mScissorKnown && mScissor.left == rects->left && mScissor.top == rects->top && mScissor.right == rects->right &&
        mScissor.bottom == rects->bottom
      ) {
        return true;
      }
      mScissor = rects[0];
      mScissorKnown = true;
      return false;
    }

  private:
    struct RootArgument
    {
      RootKind kind = RootKind::Unknown;
      std::uint64_t value = 0U;
    };
    struct Root
    {
      const void* signature = nullptr;
      bool signatureKnown = false;
      RootArgument arguments[kRootSlots]{};
    };

    Root mGraphics;
    Root mCompute;
    const void* mPipeline = nullptr;
    bool mPipelineKnown = false;
    std::uint32_t mTopology = 0U;
    bool mTopologyKnown = false;
    float mBlendFactor[4]{};
    bool mBlendFactorKnown = false;
    std::uint32_t mStencilReference = 0U;
    bool mStencilReferenceKnown = false;
    IndexBinding mIndexBuffer{};
    bool mIndexBufferKnown = false;
    VertexBinding mVertexBuffers[kVertexSlots]{};
    std::uint32_t mVertexBuffersKnown = 0U; // one bit a slot
    Viewport mViewport{};
    bool mViewportKnown = false;
    Scissor mScissor{};
    bool mScissorKnown = false;
  };
} // namespace scfa::gal

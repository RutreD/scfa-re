// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation.
//
// What the Direct3D 12 device records its commands through, in place of the command list itself: it takes the list's
// own calls, under the list's own names.
//
//   - Direct: each call goes to the list at once, on the calling thread.
//   - Draw thread (`gD3D12DrawThread`): each call is written as a small record into a stream, and a second thread
//     replays the stream into the list while the frame thread goes on preparing the next draws. The driver's share
//     of every draw, copy and barrier then leaves the frame thread.
//
// The order of the calls is the same either way, and so is what the GPU receives. Pointers in a record are the
// device's own objects; they stay alive as they do for the list itself, until the submission they were recorded in
// has completed (the device retires everything by submission serial, and a serial is signalled only after its records
// have been replayed). Arrays and structures passed by pointer are copied into the record.
//
// The mode changes only through SetThreaded, at a moment when nothing is recorded and not yet replayed.

#include <array>
#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#include "D3D12Core.h"
#include "scfa/gal/backends/common/RepeatedState.h"
#include "scfa/gal/GpuDriven.h"
#include "scfa/gal/PlacedResources.h"

namespace scfa::gal::d3d12
{
  /**
   * How many CPUs this process may use now: `/singleproc` and the like take some away.
   */
  [[nodiscard]] unsigned int UsableCpus() noexcept;

  /**
   * What `d3d_DrawThread` means for a game that may use `cpus` CPUs: 1 needs four, 2 always uses the thread.
   */
  [[nodiscard]] constexpr bool DrawThreadWanted(
    const int setting,
    const unsigned int cpus
  ) noexcept
  {
    return setting >= 2 || (setting == 1 && cpus >= 4U);
  }

  class CommandRecorder
  {
  public:
    CommandRecorder() = default;
    CommandRecorder(const CommandRecorder&) = delete;
    CommandRecorder& operator=(const CommandRecorder&) = delete;
    ~CommandRecorder();

    /**
     * Takes the list (closed or recording), the queue it is executed on and the fence its submissions signal.
     */
    void Initialize(ID3D12GraphicsCommandList* list, ID3D12CommandQueue* queue, ID3D12Fence* fence);
    /**
     * The list's newer interfaces, when the device has them: WriteBufferImmediate and the ray builds need them.
     */
    void SetList2(ID3D12GraphicsCommandList2* list2) noexcept;
    void SetList4(ID3D12GraphicsCommandList4* list4) noexcept;
    void SetList5(ID3D12GraphicsCommandList5* list5) noexcept;
    /**
     * Replays what is left, stops the draw thread and lets go of the list.
     */
    void Shutdown() noexcept;

    /**
     * Switches between the two modes; replays everything recorded first.
     */
    void SetThreaded(bool threaded);
    [[nodiscard]] bool Threaded() const noexcept
    {
      return mThreaded;
    }

    /**
     * Leaves out the state calls that repeat what the list already holds (`gD3D12StateFilter`). Set between frames;
     * what the list holds is forgotten on every change, and whenever a call makes it uncertain.
     */
    void SetFiltering(bool filtering) noexcept;

    /**
     * Hands the records written so far to the draw thread.
     */
    void Publish();
    /**
     * Returns once the draw thread has replayed every record (at once in direct mode).
     */
    void Drain();
    /**
     * The first failure the draw thread met since the last call (S_OK when none).
     */
    [[nodiscard]] HRESULT TakeError() noexcept;

    /**
     * SCFA_D3D12_LIST_TIME: what the calls cost, for the device's log.
     */
    struct Timing
    {
      std::uint64_t calls = 0U;
      double callMilliseconds = 0.0;  // inside the list's calls: frame thread (direct) or draw thread
      double drainMilliseconds = 0.0; // the frame thread waiting in Drain
      std::uint64_t filtered = 0U;    // state calls left out as repeats
    };
    [[nodiscard]] bool Timed() const noexcept
    {
      return mTimed;
    }
    [[nodiscard]] Timing TakeTiming();
    /**
     * How many kinds of call the stream knows (SCFA_D3D12_LIST_TIME counts each while the draw thread replays).
     */
    static constexpr std::size_t kOpCount = 40U;
    /**
     * Takes the replayed calls of each kind since the last take; `OpName` names an index.
     */
    void TakeOpCalls(std::array<std::uint32_t, kOpCount>& calls);
    [[nodiscard]] static const char* OpName(std::size_t index) noexcept;

    // ---- submission ---------------------------------------------------------
    HRESULT Close();
    HRESULT Reset(ID3D12CommandAllocator* allocator, ID3D12PipelineState* state);
    /**
     * Executes the closed list on the queue.
     */
    void Execute();
    /**
     * Runs `function` behind everything executed so far, on the thread the queue's calls are made from. `executed` is
     * false when the last list could not be closed and so was left out.
     */
    using QueueCall = void (*)(void* context, bool executed) noexcept;
    void Call(QueueCall function, void* context);
    /**
     * Signals the fence with `serial` after everything executed so far: at once after a Drain, else in the stream.
     */
    HRESULT Signal(std::uint64_t serial);

    // ---- the list's calls ---------------------------------------------------
    void SetDescriptorHeaps(UINT count, ID3D12DescriptorHeap* const* heaps);
    void SetGraphicsRootSignature(ID3D12RootSignature* signature);
    void SetComputeRootSignature(ID3D12RootSignature* signature);
    void SetMarker(UINT metadata, const void* data, UINT size);
    void WriteBufferImmediate(
      UINT count,
      const D3D12_WRITEBUFFERIMMEDIATE_PARAMETER* parameters,
      const D3D12_WRITEBUFFERIMMEDIATE_MODE* modes
    );
    void ResourceBarrier(UINT count, const D3D12_RESOURCE_BARRIER* barriers);
    void CopyBufferRegion(
      ID3D12Resource* destination,
      UINT64 destinationOffset,
      ID3D12Resource* source,
      UINT64 sourceOffset,
      UINT64 bytes
    );
    void CopyResource(ID3D12Resource* destination, ID3D12Resource* source);
    void CopyTextureRegion(
      const D3D12_TEXTURE_COPY_LOCATION* destination,
      UINT x,
      UINT y,
      UINT z,
      const D3D12_TEXTURE_COPY_LOCATION* source,
      const D3D12_BOX* box
    );
    void OMSetRenderTargets(
      UINT count,
      const D3D12_CPU_DESCRIPTOR_HANDLE* renderTargets,
      BOOL singleHandle,
      const D3D12_CPU_DESCRIPTOR_HANDLE* depthStencil
    );
    void RSSetViewports(UINT count, const D3D12_VIEWPORT* viewports);
    void RSSetScissorRects(UINT count, const D3D12_RECT* rects);
    /**
     * What says how coarsely the draws shade, with the tiles' rates in `image` where `how` takes them. Needs SetList5.
     */
    void RSSetShadingRateImage(ID3D12Resource* image, CoarseShading how);
    void SetPipelineState(ID3D12PipelineState* state);
    void SetGraphicsRootConstantBufferView(UINT index, D3D12_GPU_VIRTUAL_ADDRESS address);
    void SetGraphicsRootDescriptorTable(UINT index, D3D12_GPU_DESCRIPTOR_HANDLE table);
    void SetGraphicsRootShaderResourceView(UINT index, D3D12_GPU_VIRTUAL_ADDRESS address);
    void SetComputeRootConstantBufferView(UINT index, D3D12_GPU_VIRTUAL_ADDRESS address);
    void SetComputeRootDescriptorTable(UINT index, D3D12_GPU_DESCRIPTOR_HANDLE table);
    void SetComputeRootShaderResourceView(UINT index, D3D12_GPU_VIRTUAL_ADDRESS address);
    void IASetPrimitiveTopology(D3D12_PRIMITIVE_TOPOLOGY topology);
    void IASetVertexBuffers(UINT first, UINT count, const D3D12_VERTEX_BUFFER_VIEW* views);
    void IASetIndexBuffer(const D3D12_INDEX_BUFFER_VIEW* view);
    void OMSetBlendFactor(const FLOAT factor[4]);
    void OMSetStencilRef(UINT reference);
    void DrawIndexedInstanced(UINT indexCount, UINT instanceCount, UINT firstIndex, INT baseVertex, UINT firstInstance);
    void DrawInstanced(UINT vertexCount, UINT instanceCount, UINT firstVertex, UINT firstInstance);
    void ExecuteIndirect(
      ID3D12CommandSignature* signature,
      UINT maxCommands,
      ID3D12Resource* arguments,
      UINT64 argumentsOffset,
      ID3D12Resource* counts,
      UINT64 countsOffset
    );
    void Dispatch(UINT groupsX, UINT groupsY, UINT groupsZ);
    void EndQuery(ID3D12QueryHeap* heap, D3D12_QUERY_TYPE type, UINT index);
    void ResolveQueryData(
      ID3D12QueryHeap* heap,
      D3D12_QUERY_TYPE type,
      UINT first,
      UINT count,
      ID3D12Resource* destination,
      UINT64 destinationOffset
    );
    void ClearRenderTargetView(
      D3D12_CPU_DESCRIPTOR_HANDLE view,
      const FLOAT color[4],
      UINT rectCount,
      const D3D12_RECT* rects
    );
    void ClearDepthStencilView(
      D3D12_CPU_DESCRIPTOR_HANDLE view,
      D3D12_CLEAR_FLAGS flags,
      FLOAT depth,
      UINT8 stencil,
      UINT rectCount,
      const D3D12_RECT* rects
    );
    void BuildRaytracingAccelerationStructure(
      const D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC* description,
      UINT postbuildCount,
      const D3D12_RAYTRACING_ACCELERATION_STRUCTURE_POSTBUILD_INFO_DESC* postbuild
    );

  private:
    struct Block
    {
      std::unique_ptr<std::uint8_t[]> data;
      std::size_t capacity = 0U;
      std::size_t used = 0U;
    };

    /**
     * Room for one record of `payloadBytes` in the block being written; returns its payload.
     */
    [[nodiscard]] std::uint8_t* Append(std::uint32_t op, std::size_t payloadBytes);
    /**
     * After a record is complete: publishes the block once it holds enough.
     */
    void Written();
    /**
     * Whether every record is written, handed over and replayed.
     */
    [[nodiscard]] bool Replayed();
    void StartThread();
    void StopThread() noexcept;
    void ThreadMain();
    void Replay(const Block& block);
    void NoteFailure(HRESULT result) noexcept;

    ID3D12GraphicsCommandList* mList = nullptr;
    ID3D12GraphicsCommandList2* mList2 = nullptr;
    ID3D12GraphicsCommandList4* mList4 = nullptr;
    ID3D12GraphicsCommandList5* mList5 = nullptr;
    ID3D12CommandQueue* mQueue = nullptr;
    ID3D12Fence* mFence = nullptr;

    bool mThreaded = false;
    bool mTimed = false;
    bool mFiltering = false;
    /**
     * What the list is known to hold since its last Reset, as the calls were made (not as they were replayed).
     */
    RepeatedState mBound;         // the frame thread's
    std::uint64_t mFiltered = 0U; // the frame thread's
    Block mWriting;               // the frame thread's alone until published

    std::thread mThread;
    std::mutex mMutex; // guards everything below
    std::condition_variable mWork;
    std::condition_variable mIdle;
    std::vector<Block> mQueued; // published, oldest first
    std::size_t mQueuedHead = 0U;
    std::vector<Block> mFree;
    bool mReplaying = false;
    bool mStop = false;
    bool mListClosed = true; // the draw thread's alone: whether the last Close it replayed worked

    std::atomic<HRESULT> mError{S_OK};
    std::atomic<std::uint64_t> mCalls{0U};
    std::atomic<std::int64_t> mCallTicks{0};
    std::int64_t mDrainTicks = 0;
    std::array<std::atomic<std::uint32_t>, kOpCount> mOpCalls{};
  };
} // namespace scfa::gal::d3d12

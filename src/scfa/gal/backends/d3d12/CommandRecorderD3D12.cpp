// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later

// Added in our engine implementation: see CommandRecorderD3D12.h.

#include "CommandRecorderD3D12.h"

#include <algorithm>
#include <bit>
#include <cstdlib>
#include <cstring>
#include <new>

#include "platform/EnvNames.h"

namespace scfa::gal
{
  int gD3D12DrawThread = 1;
  int gD3D12ShowAhead = 0;
  int gD3D12StateFilter = 1;
  int gD3D12DepthShared = 2;
} // namespace scfa::gal

namespace scfa::gal::d3d12
{
  namespace
  {
    /**
     * A block is handed to the draw thread once it holds this much, so the replay runs alongside the recording
     * instead of after it: about forty draws.
     */
    constexpr std::size_t kPublishBytes = 8U * 1024U;
    constexpr std::size_t kBlockBytes = 64U * 1024U;
    constexpr std::size_t kFreeBlocks = 16U;

    enum class Op : std::uint32_t
    {
      Close,
      Reset,
      Execute,
      Signal,
      SetDescriptorHeaps,
      SetGraphicsRootSignature,
      SetComputeRootSignature,
      SetMarker,
      WriteBufferImmediate,
      ResourceBarrier,
      CopyBufferRegion,
      CopyResource,
      CopyTextureRegion,
      OMSetRenderTargets,
      RSSetViewports,
      RSSetScissorRects,
      SetPipelineState,
      SetGraphicsRootConstantBufferView,
      SetGraphicsRootDescriptorTable,
      SetGraphicsRootShaderResourceView,
      SetComputeRootConstantBufferView,
      SetComputeRootDescriptorTable,
      SetComputeRootShaderResourceView,
      IASetPrimitiveTopology,
      IASetVertexBuffers,
      IASetIndexBuffer,
      OMSetBlendFactor,
      OMSetStencilRef,
      DrawIndexedInstanced,
      DrawInstanced,
      ExecuteIndirect,
      Dispatch,
      EndQuery,
      ResolveQueryData,
      ClearRenderTargetView,
      ClearDepthStencilView,
      BuildRaytracingAccelerationStructure,
      RSSetShadingRateImage,
      Call,
    };

    struct RecordHeader
    {
      std::uint32_t op;
      std::uint32_t payloadBytes; // rounded up to 8
    };

    /**
     * The image says how coarse a tile shades, with `Pairs` 2x2 at most. Without one every pixel is shaded, but for
     * what the vertex shader says with `Drawn`.
     */
    void ApplyShadingRateImage(
      ID3D12GraphicsCommandList5* const list,
      ID3D12Resource* const image,
      const CoarseShading how
    )
    {
      if (list == nullptr) {
        return;
      }
      const bool pairs = how == CoarseShading::Pairs;
      const D3D12_SHADING_RATE_COMBINER combiners[2] = {
        how == CoarseShading::Drawn ? D3D12_SHADING_RATE_COMBINER_OVERRIDE : D3D12_SHADING_RATE_COMBINER_PASSTHROUGH,
        image == nullptr ? D3D12_SHADING_RATE_COMBINER_PASSTHROUGH
          : pairs        ? D3D12_SHADING_RATE_COMBINER_MIN
                         : D3D12_SHADING_RATE_COMBINER_OVERRIDE,
      };
      list->RSSetShadingRate(image != nullptr && pairs ? D3D12_SHADING_RATE_2X2 : D3D12_SHADING_RATE_1X1, combiners);
      list->RSSetShadingRateImage(image);
    }

    /**
     * The records. A record with a count is followed by that many elements.
     */
    struct ResetRecord
    {
      ID3D12CommandAllocator* allocator;
      ID3D12PipelineState* state;
    };
    struct SignalRecord
    {
      std::uint64_t serial;
    };
    struct CallRecord
    {
      CommandRecorder::QueueCall function;
      void* context;
    };
    struct HeapsRecord
    {
      UINT count;
      ID3D12DescriptorHeap* heaps[4];
    };
    struct PointerRecord
    {
      void* object;
    };
    struct RateImageRecord
    {
      void* image;
      CoarseShading how;
    };
    struct MarkerRecord
    {
      UINT metadata;
      UINT size;
    };
    struct CountRecord
    {
      UINT count;
    };
    struct CopyBufferRecord
    {
      ID3D12Resource* destination;
      UINT64 destinationOffset;
      ID3D12Resource* source;
      UINT64 sourceOffset;
      UINT64 bytes;
    };
    struct CopyResourceRecord
    {
      ID3D12Resource* destination;
      ID3D12Resource* source;
    };
    struct CopyTextureRecord
    {
      D3D12_TEXTURE_COPY_LOCATION destination;
      D3D12_TEXTURE_COPY_LOCATION source;
      D3D12_BOX box;
      UINT x;
      UINT y;
      UINT z;
      bool hasBox;
    };
    struct TargetsRecord
    {
      UINT count;
      BOOL singleHandle;
      bool hasDepth;
      D3D12_CPU_DESCRIPTOR_HANDLE depth;
      D3D12_CPU_DESCRIPTOR_HANDLE targets[D3D12_SIMULTANEOUS_RENDER_TARGET_COUNT];
    };
    struct RootAddressRecord
    {
      UINT index;
      D3D12_GPU_VIRTUAL_ADDRESS address;
    };
    struct RootTableRecord
    {
      UINT index;
      D3D12_GPU_DESCRIPTOR_HANDLE table;
    };
    struct TopologyRecord
    {
      D3D12_PRIMITIVE_TOPOLOGY topology;
    };
    struct VertexBuffersRecord
    {
      UINT first;
      UINT count;
      bool hasViews;
    };
    struct BlendFactorRecord
    {
      FLOAT factor[4];
    };
    struct ValueRecord
    {
      UINT value;
    };
    struct DrawIndexedRecord
    {
      UINT indexCount;
      UINT instanceCount;
      UINT firstIndex;
      INT baseVertex;
      UINT firstInstance;
    };
    struct DrawRecord
    {
      UINT vertexCount;
      UINT instanceCount;
      UINT firstVertex;
      UINT firstInstance;
    };
    struct IndirectRecord
    {
      ID3D12CommandSignature* signature;
      UINT maxCommands;
      ID3D12Resource* arguments;
      UINT64 argumentsOffset;
      ID3D12Resource* counts;
      UINT64 countsOffset;
    };
    struct DispatchRecord
    {
      UINT x;
      UINT y;
      UINT z;
    };
    struct QueryRecord
    {
      ID3D12QueryHeap* heap;
      D3D12_QUERY_TYPE type;
      UINT index;
    };
    struct ResolveRecord
    {
      ID3D12QueryHeap* heap;
      D3D12_QUERY_TYPE type;
      UINT first;
      UINT count;
      ID3D12Resource* destination;
      UINT64 destinationOffset;
    };
    struct ClearTargetRecord
    {
      D3D12_CPU_DESCRIPTOR_HANDLE view;
      FLOAT color[4];
      UINT rectCount;
    };
    struct ClearDepthRecord
    {
      D3D12_CPU_DESCRIPTOR_HANDLE view;
      D3D12_CLEAR_FLAGS flags;
      FLOAT depth;
      UINT8 stencil;
      UINT rectCount;
    };
    struct RayBuildRecord
    {
      D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC description;
      UINT geometryCount; // geometry descriptions that follow (a bottom-level build)
    };

    [[nodiscard]] constexpr std::size_t RoundUp8(
      const std::size_t bytes
    ) noexcept
    {
      return (bytes + 7U) & ~static_cast<std::size_t>(7U);
    }

    [[nodiscard]] std::int64_t Ticks() noexcept
    {
      LARGE_INTEGER now{};
      ::QueryPerformanceCounter(&now);
      return now.QuadPart;
    }

    [[nodiscard]] double TicksToMilliseconds(
      const std::int64_t ticks
    ) noexcept
    {
      static const double perTick = [] {
        LARGE_INTEGER frequency{};
        ::QueryPerformanceFrequency(&frequency);
        return 1000.0 / static_cast<double>(frequency.QuadPart);
      }();
      return static_cast<double>(ticks) * perTick;
    }

    /**
     * SCFA_D3D12_LIST_TIME: times one direct call.
     */
    class TimedCall
    {
    public:
      TimedCall(
        const bool timed,
        std::atomic<std::uint64_t>& calls,
        std::atomic<std::int64_t>& ticks
      ) noexcept
        : mCalls(timed ? &calls : nullptr)
        , mTicks(ticks)
        , mStart(timed ? Ticks() : 0)
      {}
      TimedCall(const TimedCall&) = delete;
      TimedCall& operator=(const TimedCall&) = delete;
      ~TimedCall()
      {
        if (mCalls != nullptr) {
          mTicks.fetch_add(Ticks() - mStart, std::memory_order_relaxed);
          mCalls->fetch_add(1U, std::memory_order_relaxed);
        }
      }

    private:
      std::atomic<std::uint64_t>* mCalls;
      std::atomic<std::int64_t>& mTicks;
      std::int64_t mStart;
    };

    template <class Record>
    [[nodiscard]] const Record& As(
      const std::uint8_t* const payload
    ) noexcept
    {
      return *reinterpret_cast<const Record*>(payload);
    }
  } // namespace

  unsigned int UsableCpus() noexcept
  {
    DWORD_PTR ours = 0U;
    DWORD_PTR all = 0U;
    if (::GetProcessAffinityMask(::GetCurrentProcess(), &ours, &all) != FALSE && ours != 0U) {
      return static_cast<unsigned int>(std::popcount(ours));
    }
    return std::thread::hardware_concurrency(); // no mask names the CPUs of several processor groups
  }

  CommandRecorder::~CommandRecorder()
  {
    Shutdown();
  }

  void CommandRecorder::Initialize(
    ID3D12GraphicsCommandList* const list,
    ID3D12CommandQueue* const queue,
    ID3D12Fence* const fence
  )
  {
    mList = list;
    mQueue = queue;
    mFence = fence;
    const char* const timed = std::getenv(SCFA_ENV("D3D12_LIST_TIME"));
    mTimed = timed != nullptr && timed[0] != '0';
  }

  void CommandRecorder::SetList2(
    ID3D12GraphicsCommandList2* const list2
  ) noexcept
  {
    mList2 = list2;
  }

  void CommandRecorder::SetList4(
    ID3D12GraphicsCommandList4* const list4
  ) noexcept
  {
    mList4 = list4;
  }

  void CommandRecorder::SetList5(
    ID3D12GraphicsCommandList5* const list5
  ) noexcept
  {
    mList5 = list5;
  }

  void CommandRecorder::Shutdown() noexcept
  {
    try {
      Drain();
    } catch (...) {}
    StopThread();
    mThreaded = false;
    mList = nullptr;
    mList2 = nullptr;
    mList4 = nullptr;
    mList5 = nullptr;
    mQueue = nullptr;
    mFence = nullptr;
  }

  void CommandRecorder::SetThreaded(
    const bool threaded
  )
  {
    if (threaded == mThreaded || mList == nullptr) {
      return;
    }
    Drain();
    if (threaded) {
      StartThread();
    }
    mThreaded = threaded;
  }

  void CommandRecorder::SetFiltering(
    const bool filtering
  ) noexcept
  {
    if (filtering != mFiltering) {
      mFiltering = filtering;
      mBound.Forget();
    }
  }

  void CommandRecorder::StartThread()
  {
    if (mThread.joinable()) {
      return;
    }
    {
      const std::lock_guard<std::mutex> lock(mMutex);
      mStop = false;
    }
    mThread = std::thread([this] {
      ThreadMain();
    });
    static_cast<void>(::SetThreadDescription(mThread.native_handle(), L"D3D12 draw thread"));
  }

  void CommandRecorder::StopThread() noexcept
  {
    if (!mThread.joinable()) {
      return;
    }
    {
      const std::lock_guard<std::mutex> lock(mMutex);
      mStop = true;
    }
    mWork.notify_all();
    mThread.join();
  }

  void CommandRecorder::ThreadMain()
  {
    for (;;) {
      Block block;
      {
        std::unique_lock<std::mutex> lock(mMutex);
        mWork.wait(lock, [this] {
          return mStop || mQueuedHead < mQueued.size();
        });
        if (mQueuedHead >= mQueued.size()) {
          return; // asked to stop, and nothing is left
        }
        block = std::move(mQueued[mQueuedHead++]);
        if (mQueuedHead == mQueued.size()) {
          mQueued.clear();
          mQueuedHead = 0U;
        }
        mReplaying = true;
      }
      Replay(block);
      {
        const std::lock_guard<std::mutex> lock(mMutex);
        if (block.capacity == kBlockBytes && mFree.size() < kFreeBlocks) {
          block.used = 0U;
          mFree.push_back(std::move(block));
        }
        mReplaying = false;
        if (mQueuedHead >= mQueued.size()) {
          mIdle.notify_all();
        }
      }
    }
  }

  void CommandRecorder::Publish()
  {
    if (!mThreaded || mWriting.used == 0U) {
      return;
    }
    {
      const std::lock_guard<std::mutex> lock(mMutex);
      mQueued.push_back(std::move(mWriting));
      mWriting = Block{};
      if (!mFree.empty()) {
        mWriting = std::move(mFree.back());
        mFree.pop_back();
      }
    }
    mWork.notify_one();
  }

  void CommandRecorder::Drain()
  {
    if (!mThreaded) {
      return;
    }
    Publish();
    const std::int64_t start = mTimed ? Ticks() : 0;
    {
      std::unique_lock<std::mutex> lock(mMutex);
      mIdle.wait(lock, [this] {
        return mQueuedHead >= mQueued.size() && !mReplaying;
      });
    }
    if (mTimed) {
      mDrainTicks += Ticks() - start;
    }
  }

  bool CommandRecorder::Replayed()
  {
    if (mWriting.used != 0U) {
      return false;
    }
    const std::lock_guard<std::mutex> lock(mMutex);
    return mQueuedHead >= mQueued.size() && !mReplaying;
  }

  HRESULT CommandRecorder::TakeError() noexcept
  {
    return mError.exchange(S_OK);
  }

  CommandRecorder::Timing CommandRecorder::TakeTiming()
  {
    Timing timing;
    timing.calls = mCalls.exchange(0U);
    timing.callMilliseconds = TicksToMilliseconds(mCallTicks.exchange(0));
    timing.drainMilliseconds = TicksToMilliseconds(mDrainTicks);
    mDrainTicks = 0;
    timing.filtered = mFiltered;
    mFiltered = 0U;
    return timing;
  }

  void CommandRecorder::TakeOpCalls(
    std::array<std::uint32_t, kOpCount>& calls
  )
  {
    for (std::size_t index = 0U; index < kOpCount; ++index) {
      calls[index] = mOpCalls[index].exchange(0U, std::memory_order_relaxed);
    }
  }

  const char* CommandRecorder::OpName(
    const std::size_t index
  ) noexcept
  {
    // In the order of Op.
    static constexpr const char* kNames[] = {
      "Close",
      "Reset",
      "Execute",
      "Signal",
      "SetDescriptorHeaps",
      "SetGraphicsRootSignature",
      "SetComputeRootSignature",
      "SetMarker",
      "WriteBufferImmediate",
      "ResourceBarrier",
      "CopyBufferRegion",
      "CopyResource",
      "CopyTextureRegion",
      "OMSetRenderTargets",
      "RSSetViewports",
      "RSSetScissorRects",
      "SetPipelineState",
      "SetGraphicsRootConstantBufferView",
      "SetGraphicsRootDescriptorTable",
      "SetGraphicsRootShaderResourceView",
      "SetComputeRootConstantBufferView",
      "SetComputeRootDescriptorTable",
      "SetComputeRootShaderResourceView",
      "IASetPrimitiveTopology",
      "IASetVertexBuffers",
      "IASetIndexBuffer",
      "OMSetBlendFactor",
      "OMSetStencilRef",
      "DrawIndexedInstanced",
      "DrawInstanced",
      "ExecuteIndirect",
      "Dispatch",
      "EndQuery",
      "ResolveQueryData",
      "ClearRenderTargetView",
      "ClearDepthStencilView",
      "BuildRaytracingAccelerationStructure",
      "RSSetShadingRateImage",
      "Call",
    };
    return index < std::size(kNames) ? kNames[index] : "?";
  }

  void CommandRecorder::NoteFailure(
    const HRESULT result
  ) noexcept
  {
    if (FAILED(result)) {
      HRESULT none = S_OK;
      static_cast<void>(mError.compare_exchange_strong(none, result));
    }
  }

  std::uint8_t* CommandRecorder::Append(
    const std::uint32_t op,
    const std::size_t payloadBytes
  )
  {
    const std::size_t rounded = RoundUp8(payloadBytes);
    const std::size_t needed = sizeof(RecordHeader) + rounded;
    if (mWriting.used + needed > mWriting.capacity) {
      Publish();
      if (needed > mWriting.capacity) {
        // No block came back from the draw thread, or the record is larger than one.
        const std::size_t capacity = std::max(kBlockBytes, needed);
        mWriting.data = std::make_unique_for_overwrite<std::uint8_t[]>(capacity);
        mWriting.capacity = capacity;
        mWriting.used = 0U;
      }
    }
    std::uint8_t* const at = mWriting.data.get() + mWriting.used;
    const RecordHeader header{op, static_cast<std::uint32_t>(rounded)};
    std::memcpy(at, &header, sizeof(header));
    mWriting.used += needed;
    return at + sizeof(RecordHeader);
  }

  void CommandRecorder::Written()
  {
    if (mWriting.used >= kPublishBytes) {
      Publish();
    }
  }

  namespace
  {
    /**
     * Writes `record` as the payload at `payload`, and `count` elements of `elements` behind it.
     */
    template <class Record, class Element>
    void Store(
      std::uint8_t* const payload,
      const Record& record,
      const Element* const elements,
      const std::size_t count
    ) noexcept
    {
      std::memcpy(payload, &record, sizeof(Record));
      if (count != 0U && elements != nullptr) {
        std::memcpy(payload + RoundUp8(sizeof(Record)), elements, count * sizeof(Element));
      }
    }

    template <class Record>
    void Store(
      std::uint8_t* const payload,
      const Record& record
    ) noexcept
    {
      std::memcpy(payload, &record, sizeof(Record));
    }

    template <class Record, class Element>
    [[nodiscard]] const Element* Trailing(
      const std::uint8_t* const payload
    ) noexcept
    {
      return reinterpret_cast<const Element*>(payload + RoundUp8(sizeof(Record)));
    }

    template <class Record, class Element>
    [[nodiscard]] constexpr std::size_t SizeWith(
      const std::size_t count
    ) noexcept
    {
      return RoundUp8(sizeof(Record)) + count * sizeof(Element);
    }
  } // namespace

  // ---------------------------------------------------------------------------
  // Submission

  HRESULT CommandRecorder::Close()
  {
    mBound.Forget();
    if (!mThreaded) {
      const TimedCall timed(mTimed, mCalls, mCallTicks);
      return mList->Close();
    }
    static_cast<void>(Append(static_cast<std::uint32_t>(Op::Close), 0U));
    Written();
    return TakeError();
  }

  HRESULT CommandRecorder::Reset(
    ID3D12CommandAllocator* const allocator,
    ID3D12PipelineState* const state
  )
  {
    mBound.Forget(); // a reset list holds nothing of the last one
    if (!mThreaded) {
      const TimedCall timed(mTimed, mCalls, mCallTicks);
      return mList->Reset(allocator, state);
    }
    Store(Append(static_cast<std::uint32_t>(Op::Reset), sizeof(ResetRecord)), ResetRecord{allocator, state});
    Written();
    return S_OK;
  }

  void CommandRecorder::Execute()
  {
    if (!mThreaded) {
      const TimedCall timed(mTimed, mCalls, mCallTicks);
      ID3D12CommandList* const lists[1] = {mList};
      mQueue->ExecuteCommandLists(1U, lists);
      return;
    }
    static_cast<void>(Append(static_cast<std::uint32_t>(Op::Execute), 0U));
    Written();
  }

  void CommandRecorder::Call(
    const QueueCall function,
    void* const context
  )
  {
    if (!mThreaded) {
      function(context, true);
      return;
    }
    Store(Append(static_cast<std::uint32_t>(Op::Call), sizeof(CallRecord)), CallRecord{function, context});
    Written();
  }

  HRESULT CommandRecorder::Signal(
    const std::uint64_t serial
  )
  {
    if (!mThreaded) {
      return mQueue->Signal(mFence, serial);
    }
    if (Replayed()) {
      // After Drain nothing goes before the signal, and a thread that gets no CPU now would hold the next frames up.
      return mQueue->Signal(mFence, serial);
    }
    Store(Append(static_cast<std::uint32_t>(Op::Signal), sizeof(SignalRecord)), SignalRecord{serial});
    Publish();
    return TakeError();
  }

  // ---------------------------------------------------------------------------
  // The list's calls

  void CommandRecorder::SetDescriptorHeaps(
    const UINT count,
    ID3D12DescriptorHeap* const* const heaps
  )
  {
    // New heaps: the tables set against the old ones no longer stand.
    mBound.ForgetRootArguments();
    if (!mThreaded || count > std::size(HeapsRecord{}.heaps)) {
      Drain();
      const TimedCall timed(mTimed, mCalls, mCallTicks);
      mList->SetDescriptorHeaps(count, heaps);
      return;
    }
    HeapsRecord record{};
    record.count = count;
    std::copy_n(heaps, count, record.heaps);
    Store(Append(static_cast<std::uint32_t>(Op::SetDescriptorHeaps), sizeof(record)), record);
    Written();
  }

  void CommandRecorder::SetGraphicsRootSignature(
    ID3D12RootSignature* const signature
  )
  {
    if (mFiltering && mBound.RootSignature(false, signature)) {
      ++mFiltered;
      return; // the same signature again keeps its arguments
    }
    if (!mThreaded) {
      const TimedCall timed(mTimed, mCalls, mCallTicks);
      mList->SetGraphicsRootSignature(signature);
      return;
    }
    Store(
      Append(static_cast<std::uint32_t>(Op::SetGraphicsRootSignature), sizeof(PointerRecord)), PointerRecord{signature}
    );
    Written();
  }

  void CommandRecorder::SetComputeRootSignature(
    ID3D12RootSignature* const signature
  )
  {
    if (mFiltering && mBound.RootSignature(true, signature)) {
      ++mFiltered;
      return; // the same signature again keeps its arguments
    }
    if (!mThreaded) {
      const TimedCall timed(mTimed, mCalls, mCallTicks);
      mList->SetComputeRootSignature(signature);
      return;
    }
    Store(
      Append(static_cast<std::uint32_t>(Op::SetComputeRootSignature), sizeof(PointerRecord)), PointerRecord{signature}
    );
    Written();
  }

  void CommandRecorder::SetMarker(
    const UINT metadata,
    const void* const data,
    const UINT size
  )
  {
    if (!mThreaded) {
      const TimedCall timed(mTimed, mCalls, mCallTicks);
      mList->SetMarker(metadata, data, size);
      return;
    }
    const MarkerRecord record{metadata, size};
    Store(
      Append(static_cast<std::uint32_t>(Op::SetMarker), SizeWith<MarkerRecord, std::uint8_t>(size)),
      record,
      static_cast<const std::uint8_t*>(data),
      size
    );
    Written();
  }

  void CommandRecorder::WriteBufferImmediate(
    const UINT count,
    const D3D12_WRITEBUFFERIMMEDIATE_PARAMETER* const parameters,
    const D3D12_WRITEBUFFERIMMEDIATE_MODE* const modes
  )
  {
    if (!mThreaded || count != 1U || modes == nullptr) {
      Drain();
      const TimedCall timed(mTimed, mCalls, mCallTicks);
      mList2->WriteBufferImmediate(count, parameters, modes);
      return;
    }
    struct Immediate
    {
      D3D12_WRITEBUFFERIMMEDIATE_PARAMETER parameter;
      D3D12_WRITEBUFFERIMMEDIATE_MODE mode;
    };
    const Immediate immediate{parameters[0], modes[0]};
    Store(
      Append(static_cast<std::uint32_t>(Op::WriteBufferImmediate), SizeWith<CountRecord, Immediate>(1U)),
      CountRecord{1U},
      &immediate,
      1U
    );
    Written();
  }

  void CommandRecorder::ResourceBarrier(
    const UINT count,
    const D3D12_RESOURCE_BARRIER* const barriers
  )
  {
    if (!mThreaded) {
      const TimedCall timed(mTimed, mCalls, mCallTicks);
      mList->ResourceBarrier(count, barriers);
      return;
    }
    Store(
      Append(static_cast<std::uint32_t>(Op::ResourceBarrier), SizeWith<CountRecord, D3D12_RESOURCE_BARRIER>(count)),
      CountRecord{count},
      barriers,
      count
    );
    Written();
  }

  void CommandRecorder::CopyBufferRegion(
    ID3D12Resource* const destination,
    const UINT64 destinationOffset,
    ID3D12Resource* const source,
    const UINT64 sourceOffset,
    const UINT64 bytes
  )
  {
    if (!mThreaded) {
      const TimedCall timed(mTimed, mCalls, mCallTicks);
      mList->CopyBufferRegion(destination, destinationOffset, source, sourceOffset, bytes);
      return;
    }
    Store(
      Append(static_cast<std::uint32_t>(Op::CopyBufferRegion), sizeof(CopyBufferRecord)),
      CopyBufferRecord{destination, destinationOffset, source, sourceOffset, bytes}
    );
    Written();
  }

  void CommandRecorder::CopyResource(
    ID3D12Resource* const destination,
    ID3D12Resource* const source
  )
  {
    if (!mThreaded) {
      const TimedCall timed(mTimed, mCalls, mCallTicks);
      mList->CopyResource(destination, source);
      return;
    }
    Store(
      Append(static_cast<std::uint32_t>(Op::CopyResource), sizeof(CopyResourceRecord)),
      CopyResourceRecord{destination, source}
    );
    Written();
  }

  void CommandRecorder::CopyTextureRegion(
    const D3D12_TEXTURE_COPY_LOCATION* const destination,
    const UINT x,
    const UINT y,
    const UINT z,
    const D3D12_TEXTURE_COPY_LOCATION* const source,
    const D3D12_BOX* const box
  )
  {
    if (!mThreaded) {
      const TimedCall timed(mTimed, mCalls, mCallTicks);
      mList->CopyTextureRegion(destination, x, y, z, source, box);
      return;
    }
    CopyTextureRecord record{};
    record.destination = *destination;
    record.source = *source;
    record.x = x;
    record.y = y;
    record.z = z;
    record.hasBox = box != nullptr;
    if (box != nullptr) {
      record.box = *box;
    }
    Store(Append(static_cast<std::uint32_t>(Op::CopyTextureRegion), sizeof(record)), record);
    Written();
  }

  void CommandRecorder::OMSetRenderTargets(
    const UINT count,
    const D3D12_CPU_DESCRIPTOR_HANDLE* const renderTargets,
    const BOOL singleHandle,
    const D3D12_CPU_DESCRIPTOR_HANDLE* const depthStencil
  )
  {
    // A single handle to a range names descriptors the record can't carry: the device never passes one.
    if (!mThreaded || count > D3D12_SIMULTANEOUS_RENDER_TARGET_COUNT || (singleHandle != FALSE && count > 1U)) {
      Drain();
      const TimedCall timed(mTimed, mCalls, mCallTicks);
      mList->OMSetRenderTargets(count, renderTargets, singleHandle, depthStencil);
      return;
    }
    TargetsRecord record{};
    record.count = count;
    record.singleHandle = singleHandle;
    record.hasDepth = depthStencil != nullptr;
    if (depthStencil != nullptr) {
      record.depth = *depthStencil;
    }
    if (count != 0U && renderTargets != nullptr) {
      std::copy_n(renderTargets, count, record.targets);
    }
    Store(Append(static_cast<std::uint32_t>(Op::OMSetRenderTargets), sizeof(record)), record);
    Written();
  }

  void CommandRecorder::RSSetViewports(
    const UINT count,
    const D3D12_VIEWPORT* const viewports
  )
  {
    if (mFiltering) {
      RepeatedState::Viewport one{};
      if (count == 1U && viewports != nullptr) {
        one = {
          viewports->TopLeftX,
          viewports->TopLeftY,
          viewports->Width,
          viewports->Height,
          viewports->MinDepth,
          viewports->MaxDepth
        };
      }
      if (mBound.Viewports(viewports != nullptr ? count : 0U, &one)) {
        ++mFiltered;
        return;
      }
    }
    if (!mThreaded) {
      const TimedCall timed(mTimed, mCalls, mCallTicks);
      mList->RSSetViewports(count, viewports);
      return;
    }
    Store(
      Append(static_cast<std::uint32_t>(Op::RSSetViewports), SizeWith<CountRecord, D3D12_VIEWPORT>(count)),
      CountRecord{count},
      viewports,
      count
    );
    Written();
  }

  void CommandRecorder::RSSetScissorRects(
    const UINT count,
    const D3D12_RECT* const rects
  )
  {
    if (mFiltering) {
      RepeatedState::Scissor one{};
      if (count == 1U && rects != nullptr) {
        one = {rects->left, rects->top, rects->right, rects->bottom};
      }
      if (mBound.Scissors(rects != nullptr ? count : 0U, &one)) {
        ++mFiltered;
        return;
      }
    }
    if (!mThreaded) {
      const TimedCall timed(mTimed, mCalls, mCallTicks);
      mList->RSSetScissorRects(count, rects);
      return;
    }
    Store(
      Append(static_cast<std::uint32_t>(Op::RSSetScissorRects), SizeWith<CountRecord, D3D12_RECT>(count)),
      CountRecord{count},
      rects,
      count
    );
    Written();
  }

  void CommandRecorder::SetPipelineState(
    ID3D12PipelineState* const state
  )
  {
    if (mFiltering && mBound.Pipeline(state)) {
      ++mFiltered;
      return;
    }
    if (!mThreaded) {
      const TimedCall timed(mTimed, mCalls, mCallTicks);
      mList->SetPipelineState(state);
      return;
    }
    Store(Append(static_cast<std::uint32_t>(Op::SetPipelineState), sizeof(PointerRecord)), PointerRecord{state});
    Written();
  }

  void CommandRecorder::SetGraphicsRootConstantBufferView(
    const UINT index,
    const D3D12_GPU_VIRTUAL_ADDRESS address
  )
  {
    if (mFiltering && mBound.SetRootArgument(false, index, RepeatedState::RootKind::ConstantBuffer, address)) {
      ++mFiltered;
      return;
    }
    if (!mThreaded) {
      const TimedCall timed(mTimed, mCalls, mCallTicks);
      mList->SetGraphicsRootConstantBufferView(index, address);
      return;
    }
    Store(
      Append(static_cast<std::uint32_t>(Op::SetGraphicsRootConstantBufferView), sizeof(RootAddressRecord)),
      RootAddressRecord{index, address}
    );
    Written();
  }

  void CommandRecorder::SetGraphicsRootDescriptorTable(
    const UINT index,
    const D3D12_GPU_DESCRIPTOR_HANDLE table
  )
  {
    if (mFiltering && mBound.SetRootArgument(false, index, RepeatedState::RootKind::Table, table.ptr)) {
      ++mFiltered;
      return;
    }
    if (!mThreaded) {
      const TimedCall timed(mTimed, mCalls, mCallTicks);
      mList->SetGraphicsRootDescriptorTable(index, table);
      return;
    }
    Store(
      Append(static_cast<std::uint32_t>(Op::SetGraphicsRootDescriptorTable), sizeof(RootTableRecord)),
      RootTableRecord{index, table}
    );
    Written();
  }

  void CommandRecorder::SetGraphicsRootShaderResourceView(
    const UINT index,
    const D3D12_GPU_VIRTUAL_ADDRESS address
  )
  {
    if (mFiltering && mBound.SetRootArgument(false, index, RepeatedState::RootKind::ShaderResource, address)) {
      ++mFiltered;
      return;
    }
    if (!mThreaded) {
      const TimedCall timed(mTimed, mCalls, mCallTicks);
      mList->SetGraphicsRootShaderResourceView(index, address);
      return;
    }
    Store(
      Append(static_cast<std::uint32_t>(Op::SetGraphicsRootShaderResourceView), sizeof(RootAddressRecord)),
      RootAddressRecord{index, address}
    );
    Written();
  }

  void CommandRecorder::SetComputeRootConstantBufferView(
    const UINT index,
    const D3D12_GPU_VIRTUAL_ADDRESS address
  )
  {
    if (mFiltering && mBound.SetRootArgument(true, index, RepeatedState::RootKind::ConstantBuffer, address)) {
      ++mFiltered;
      return;
    }
    if (!mThreaded) {
      const TimedCall timed(mTimed, mCalls, mCallTicks);
      mList->SetComputeRootConstantBufferView(index, address);
      return;
    }
    Store(
      Append(static_cast<std::uint32_t>(Op::SetComputeRootConstantBufferView), sizeof(RootAddressRecord)),
      RootAddressRecord{index, address}
    );
    Written();
  }

  void CommandRecorder::SetComputeRootDescriptorTable(
    const UINT index,
    const D3D12_GPU_DESCRIPTOR_HANDLE table
  )
  {
    if (mFiltering && mBound.SetRootArgument(true, index, RepeatedState::RootKind::Table, table.ptr)) {
      ++mFiltered;
      return;
    }
    if (!mThreaded) {
      const TimedCall timed(mTimed, mCalls, mCallTicks);
      mList->SetComputeRootDescriptorTable(index, table);
      return;
    }
    Store(
      Append(static_cast<std::uint32_t>(Op::SetComputeRootDescriptorTable), sizeof(RootTableRecord)),
      RootTableRecord{index, table}
    );
    Written();
  }

  void CommandRecorder::SetComputeRootShaderResourceView(
    const UINT index,
    const D3D12_GPU_VIRTUAL_ADDRESS address
  )
  {
    if (mFiltering && mBound.SetRootArgument(true, index, RepeatedState::RootKind::ShaderResource, address)) {
      ++mFiltered;
      return;
    }
    if (!mThreaded) {
      const TimedCall timed(mTimed, mCalls, mCallTicks);
      mList->SetComputeRootShaderResourceView(index, address);
      return;
    }
    Store(
      Append(static_cast<std::uint32_t>(Op::SetComputeRootShaderResourceView), sizeof(RootAddressRecord)),
      RootAddressRecord{index, address}
    );
    Written();
  }

  void CommandRecorder::IASetPrimitiveTopology(
    const D3D12_PRIMITIVE_TOPOLOGY topology
  )
  {
    if (mFiltering && mBound.Topology(static_cast<std::uint32_t>(topology))) {
      ++mFiltered;
      return;
    }
    if (!mThreaded) {
      const TimedCall timed(mTimed, mCalls, mCallTicks);
      mList->IASetPrimitiveTopology(topology);
      return;
    }
    Store(
      Append(static_cast<std::uint32_t>(Op::IASetPrimitiveTopology), sizeof(TopologyRecord)), TopologyRecord{topology}
    );
    Written();
  }

  void CommandRecorder::IASetVertexBuffers(
    const UINT first,
    const UINT count,
    const D3D12_VERTEX_BUFFER_VIEW* const views
  )
  {
    if (mFiltering) {
      RepeatedState::VertexBinding bindings[RepeatedState::kVertexSlots]{};
      const bool followed = views != nullptr && count <= RepeatedState::kVertexSlots;
      for (UINT slot = 0U; followed && slot < count; ++slot) {
        bindings[slot] = {views[slot].BufferLocation, views[slot].SizeInBytes, views[slot].StrideInBytes};
      }
      if (mBound.VertexBuffers(first, count, followed ? bindings : nullptr)) {
        ++mFiltered;
        return;
      }
    }
    if (!mThreaded) {
      const TimedCall timed(mTimed, mCalls, mCallTicks);
      mList->IASetVertexBuffers(first, count, views);
      return;
    }
    const VertexBuffersRecord record{first, count, views != nullptr};
    Store(
      Append(
        static_cast<std::uint32_t>(Op::IASetVertexBuffers),
        SizeWith<VertexBuffersRecord, D3D12_VERTEX_BUFFER_VIEW>(views != nullptr ? count : 0U)
      ),
      record,
      views,
      views != nullptr ? count : 0U
    );
    Written();
  }

  void CommandRecorder::IASetIndexBuffer(
    const D3D12_INDEX_BUFFER_VIEW* const view
  )
  {
    if (mFiltering) {
      RepeatedState::IndexBinding binding{};
      if (view != nullptr) {
        binding = {view->BufferLocation, view->SizeInBytes, static_cast<std::uint32_t>(view->Format)};
      }
      if (mBound.IndexBuffer(view != nullptr ? &binding : nullptr)) {
        ++mFiltered;
        return;
      }
    }
    if (!mThreaded) {
      const TimedCall timed(mTimed, mCalls, mCallTicks);
      mList->IASetIndexBuffer(view);
      return;
    }
    const std::size_t count = view != nullptr ? 1U : 0U;
    Store(
      Append(static_cast<std::uint32_t>(Op::IASetIndexBuffer), SizeWith<CountRecord, D3D12_INDEX_BUFFER_VIEW>(count)),
      CountRecord{static_cast<UINT>(count)},
      view,
      count
    );
    Written();
  }

  void CommandRecorder::OMSetBlendFactor(
    const FLOAT factor[4]
  )
  {
    if (mFiltering && mBound.BlendFactor(factor)) {
      ++mFiltered;
      return;
    }
    if (!mThreaded || factor == nullptr) {
      Drain();
      const TimedCall timed(mTimed, mCalls, mCallTicks);
      mList->OMSetBlendFactor(factor);
      return;
    }
    Store(
      Append(static_cast<std::uint32_t>(Op::OMSetBlendFactor), sizeof(BlendFactorRecord)),
      BlendFactorRecord{{factor[0], factor[1], factor[2], factor[3]}}
    );
    Written();
  }

  void CommandRecorder::RSSetShadingRateImage(
    ID3D12Resource* const image,
    const CoarseShading how
  )
  {
    if (!mThreaded) {
      const TimedCall timed(mTimed, mCalls, mCallTicks);
      ApplyShadingRateImage(mList5, image, how);
      return;
    }
    Store(
      Append(static_cast<std::uint32_t>(Op::RSSetShadingRateImage), sizeof(RateImageRecord)),
      RateImageRecord{image, how}
    );
    Written();
  }

  void CommandRecorder::OMSetStencilRef(
    const UINT reference
  )
  {
    if (mFiltering && mBound.StencilReference(reference)) {
      ++mFiltered;
      return;
    }
    if (!mThreaded) {
      const TimedCall timed(mTimed, mCalls, mCallTicks);
      mList->OMSetStencilRef(reference);
      return;
    }
    Store(Append(static_cast<std::uint32_t>(Op::OMSetStencilRef), sizeof(ValueRecord)), ValueRecord{reference});
    Written();
  }

  void CommandRecorder::DrawIndexedInstanced(
    const UINT indexCount,
    const UINT instanceCount,
    const UINT firstIndex,
    const INT baseVertex,
    const UINT firstInstance
  )
  {
    if (!mThreaded) {
      const TimedCall timed(mTimed, mCalls, mCallTicks);
      mList->DrawIndexedInstanced(indexCount, instanceCount, firstIndex, baseVertex, firstInstance);
      return;
    }
    Store(
      Append(static_cast<std::uint32_t>(Op::DrawIndexedInstanced), sizeof(DrawIndexedRecord)),
      DrawIndexedRecord{indexCount, instanceCount, firstIndex, baseVertex, firstInstance}
    );
    Written();
  }

  void CommandRecorder::DrawInstanced(
    const UINT vertexCount,
    const UINT instanceCount,
    const UINT firstVertex,
    const UINT firstInstance
  )
  {
    if (!mThreaded) {
      const TimedCall timed(mTimed, mCalls, mCallTicks);
      mList->DrawInstanced(vertexCount, instanceCount, firstVertex, firstInstance);
      return;
    }
    Store(
      Append(static_cast<std::uint32_t>(Op::DrawInstanced), sizeof(DrawRecord)),
      DrawRecord{vertexCount, instanceCount, firstVertex, firstInstance}
    );
    Written();
  }

  void CommandRecorder::ExecuteIndirect(
    ID3D12CommandSignature* const signature,
    const UINT maxCommands,
    ID3D12Resource* const arguments,
    const UINT64 argumentsOffset,
    ID3D12Resource* const counts,
    const UINT64 countsOffset
  )
  {
    mBound.Forget(); // what the list holds after this call is not tracked
    if (!mThreaded) {
      const TimedCall timed(mTimed, mCalls, mCallTicks);
      mList->ExecuteIndirect(signature, maxCommands, arguments, argumentsOffset, counts, countsOffset);
      return;
    }
    Store(
      Append(static_cast<std::uint32_t>(Op::ExecuteIndirect), sizeof(IndirectRecord)),
      IndirectRecord{signature, maxCommands, arguments, argumentsOffset, counts, countsOffset}
    );
    Written();
  }

  void CommandRecorder::Dispatch(
    const UINT groupsX,
    const UINT groupsY,
    const UINT groupsZ
  )
  {
    if (!mThreaded) {
      const TimedCall timed(mTimed, mCalls, mCallTicks);
      mList->Dispatch(groupsX, groupsY, groupsZ);
      return;
    }
    Store(
      Append(static_cast<std::uint32_t>(Op::Dispatch), sizeof(DispatchRecord)),
      DispatchRecord{groupsX, groupsY, groupsZ}
    );
    Written();
  }

  void CommandRecorder::EndQuery(
    ID3D12QueryHeap* const heap,
    const D3D12_QUERY_TYPE type,
    const UINT index
  )
  {
    if (!mThreaded) {
      const TimedCall timed(mTimed, mCalls, mCallTicks);
      mList->EndQuery(heap, type, index);
      return;
    }
    Store(Append(static_cast<std::uint32_t>(Op::EndQuery), sizeof(QueryRecord)), QueryRecord{heap, type, index});
    Written();
  }

  void CommandRecorder::ResolveQueryData(
    ID3D12QueryHeap* const heap,
    const D3D12_QUERY_TYPE type,
    const UINT first,
    const UINT count,
    ID3D12Resource* const destination,
    const UINT64 destinationOffset
  )
  {
    if (!mThreaded) {
      const TimedCall timed(mTimed, mCalls, mCallTicks);
      mList->ResolveQueryData(heap, type, first, count, destination, destinationOffset);
      return;
    }
    Store(
      Append(static_cast<std::uint32_t>(Op::ResolveQueryData), sizeof(ResolveRecord)),
      ResolveRecord{heap, type, first, count, destination, destinationOffset}
    );
    Written();
  }

  void CommandRecorder::ClearRenderTargetView(
    const D3D12_CPU_DESCRIPTOR_HANDLE view,
    const FLOAT color[4],
    const UINT rectCount,
    const D3D12_RECT* const rects
  )
  {
    if (!mThreaded) {
      const TimedCall timed(mTimed, mCalls, mCallTicks);
      mList->ClearRenderTargetView(view, color, rectCount, rects);
      return;
    }
    const UINT count = rects != nullptr ? rectCount : 0U;
    const ClearTargetRecord record{view, {color[0], color[1], color[2], color[3]}, count};
    Store(
      Append(static_cast<std::uint32_t>(Op::ClearRenderTargetView), SizeWith<ClearTargetRecord, D3D12_RECT>(count)),
      record,
      rects,
      count
    );
    Written();
  }

  void CommandRecorder::ClearDepthStencilView(
    const D3D12_CPU_DESCRIPTOR_HANDLE view,
    const D3D12_CLEAR_FLAGS flags,
    const FLOAT depth,
    const UINT8 stencil,
    const UINT rectCount,
    const D3D12_RECT* const rects
  )
  {
    if (!mThreaded) {
      const TimedCall timed(mTimed, mCalls, mCallTicks);
      mList->ClearDepthStencilView(view, flags, depth, stencil, rectCount, rects);
      return;
    }
    const UINT count = rects != nullptr ? rectCount : 0U;
    const ClearDepthRecord record{view, flags, depth, stencil, count};
    Store(
      Append(static_cast<std::uint32_t>(Op::ClearDepthStencilView), SizeWith<ClearDepthRecord, D3D12_RECT>(count)),
      record,
      rects,
      count
    );
    Written();
  }

  void CommandRecorder::BuildRaytracingAccelerationStructure(
    const D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC* const description,
    const UINT postbuildCount,
    const D3D12_RAYTRACING_ACCELERATION_STRUCTURE_POSTBUILD_INFO_DESC* const postbuild
  )
  {
    mBound.Forget(); // what the list holds after this call is not tracked
    const bool bottom = description->Inputs.Type == D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL;
    // A build the record can't carry (post-build information, geometry given as an array of pointers) waits for the
    // draw thread and goes to the list from here.
    if (
      !mThreaded || postbuildCount != 0U || (bottom && description->Inputs.DescsLayout != D3D12_ELEMENTS_LAYOUT_ARRAY)
    ) {
      Drain();
      const TimedCall timed(mTimed, mCalls, mCallTicks);
      mList4->BuildRaytracingAccelerationStructure(description, postbuildCount, postbuild);
      return;
    }
    const UINT geometryCount = bottom ? description->Inputs.NumDescs : 0U;
    const RayBuildRecord record{*description, geometryCount};
    Store(
      Append(
        static_cast<std::uint32_t>(Op::BuildRaytracingAccelerationStructure),
        SizeWith<RayBuildRecord, D3D12_RAYTRACING_GEOMETRY_DESC>(geometryCount)
      ),
      record,
      bottom ? description->Inputs.pGeometryDescs : nullptr,
      geometryCount
    );
    Written();
  }

  // ---------------------------------------------------------------------------
  // Replay (the draw thread)

  void CommandRecorder::Replay(
    const Block& block
  )
  {
    const std::int64_t start = mTimed ? Ticks() : 0;
    std::uint64_t calls = 0U;
    const std::uint8_t* at = block.data.get();
    const std::uint8_t* const end = at + block.used;
    while (at < end) {
      RecordHeader header{};
      std::memcpy(&header, at, sizeof(header));
      const std::uint8_t* const payload = at + sizeof(RecordHeader);
      at = payload + header.payloadBytes;
      ++calls;
      if (mTimed && header.op < kOpCount) {
        mOpCalls[header.op].fetch_add(1U, std::memory_order_relaxed);
      }
      switch (static_cast<Op>(header.op)) {
      case Op::Close: {
        const HRESULT closed = mList->Close();
        mListClosed = SUCCEEDED(closed);
        NoteFailure(closed);
        break;
      }
      case Op::Reset: {
        const auto& record = As<ResetRecord>(payload);
        NoteFailure(mList->Reset(record.allocator, record.state));
        break;
      }
      case Op::Execute: {
        if (!mListClosed) {
          break; // the frame thread stops at the failure; the queue must not get a list that is still open
        }
        ID3D12CommandList* const lists[1] = {mList};
        mQueue->ExecuteCommandLists(1U, lists);
        break;
      }
      case Op::Signal:
        NoteFailure(mQueue->Signal(mFence, As<SignalRecord>(payload).serial));
        break;
      case Op::Call: {
        const auto& record = As<CallRecord>(payload);
        record.function(record.context, mListClosed);
        break;
      }
      case Op::SetDescriptorHeaps: {
        const auto& record = As<HeapsRecord>(payload);
        mList->SetDescriptorHeaps(record.count, record.heaps);
        break;
      }
      case Op::SetGraphicsRootSignature:
        mList->SetGraphicsRootSignature(static_cast<ID3D12RootSignature*>(As<PointerRecord>(payload).object));
        break;
      case Op::SetComputeRootSignature:
        mList->SetComputeRootSignature(static_cast<ID3D12RootSignature*>(As<PointerRecord>(payload).object));
        break;
      case Op::SetMarker: {
        const auto& record = As<MarkerRecord>(payload);
        mList->SetMarker(record.metadata, Trailing<MarkerRecord, std::uint8_t>(payload), record.size);
        break;
      }
      case Op::WriteBufferImmediate: {
        struct Immediate
        {
          D3D12_WRITEBUFFERIMMEDIATE_PARAMETER parameter;
          D3D12_WRITEBUFFERIMMEDIATE_MODE mode;
        };
        const Immediate* const immediate = Trailing<CountRecord, Immediate>(payload);
        mList2->WriteBufferImmediate(1U, &immediate->parameter, &immediate->mode);
        break;
      }
      case Op::ResourceBarrier:
        mList->ResourceBarrier(As<CountRecord>(payload).count, Trailing<CountRecord, D3D12_RESOURCE_BARRIER>(payload));
        break;
      case Op::CopyBufferRegion: {
        const auto& record = As<CopyBufferRecord>(payload);
        mList->CopyBufferRegion(
          record.destination, record.destinationOffset, record.source, record.sourceOffset, record.bytes
        );
        break;
      }
      case Op::CopyResource: {
        const auto& record = As<CopyResourceRecord>(payload);
        mList->CopyResource(record.destination, record.source);
        break;
      }
      case Op::CopyTextureRegion: {
        const auto& record = As<CopyTextureRecord>(payload);
        mList->CopyTextureRegion(
          &record.destination, record.x, record.y, record.z, &record.source, record.hasBox ? &record.box : nullptr
        );
        break;
      }
      case Op::OMSetRenderTargets: {
        const auto& record = As<TargetsRecord>(payload);
        mList->OMSetRenderTargets(
          record.count,
          record.count != 0U ? record.targets : nullptr,
          record.singleHandle,
          record.hasDepth ? &record.depth : nullptr
        );
        break;
      }
      case Op::RSSetViewports:
        mList->RSSetViewports(As<CountRecord>(payload).count, Trailing<CountRecord, D3D12_VIEWPORT>(payload));
        break;
      case Op::RSSetScissorRects:
        mList->RSSetScissorRects(As<CountRecord>(payload).count, Trailing<CountRecord, D3D12_RECT>(payload));
        break;
      case Op::SetPipelineState:
        mList->SetPipelineState(static_cast<ID3D12PipelineState*>(As<PointerRecord>(payload).object));
        break;
      case Op::SetGraphicsRootConstantBufferView: {
        const auto& record = As<RootAddressRecord>(payload);
        mList->SetGraphicsRootConstantBufferView(record.index, record.address);
        break;
      }
      case Op::SetGraphicsRootDescriptorTable: {
        const auto& record = As<RootTableRecord>(payload);
        mList->SetGraphicsRootDescriptorTable(record.index, record.table);
        break;
      }
      case Op::SetGraphicsRootShaderResourceView: {
        const auto& record = As<RootAddressRecord>(payload);
        mList->SetGraphicsRootShaderResourceView(record.index, record.address);
        break;
      }
      case Op::SetComputeRootConstantBufferView: {
        const auto& record = As<RootAddressRecord>(payload);
        mList->SetComputeRootConstantBufferView(record.index, record.address);
        break;
      }
      case Op::SetComputeRootDescriptorTable: {
        const auto& record = As<RootTableRecord>(payload);
        mList->SetComputeRootDescriptorTable(record.index, record.table);
        break;
      }
      case Op::SetComputeRootShaderResourceView: {
        const auto& record = As<RootAddressRecord>(payload);
        mList->SetComputeRootShaderResourceView(record.index, record.address);
        break;
      }
      case Op::IASetPrimitiveTopology:
        mList->IASetPrimitiveTopology(As<TopologyRecord>(payload).topology);
        break;
      case Op::IASetVertexBuffers: {
        const auto& record = As<VertexBuffersRecord>(payload);
        mList->IASetVertexBuffers(
          record.first,
          record.count,
          record.hasViews ? Trailing<VertexBuffersRecord, D3D12_VERTEX_BUFFER_VIEW>(payload) : nullptr
        );
        break;
      }
      case Op::IASetIndexBuffer:
        mList->IASetIndexBuffer(
          As<CountRecord>(payload).count != 0U ? Trailing<CountRecord, D3D12_INDEX_BUFFER_VIEW>(payload) : nullptr
        );
        break;
      case Op::OMSetBlendFactor:
        mList->OMSetBlendFactor(As<BlendFactorRecord>(payload).factor);
        break;
      case Op::RSSetShadingRateImage: {
        const auto& record = As<RateImageRecord>(payload);
        ApplyShadingRateImage(mList5, static_cast<ID3D12Resource*>(record.image), record.how);
        break;
      }
      case Op::OMSetStencilRef:
        mList->OMSetStencilRef(As<ValueRecord>(payload).value);
        break;
      case Op::DrawIndexedInstanced: {
        const auto& record = As<DrawIndexedRecord>(payload);
        mList->DrawIndexedInstanced(
          record.indexCount, record.instanceCount, record.firstIndex, record.baseVertex, record.firstInstance
        );
        break;
      }
      case Op::DrawInstanced: {
        const auto& record = As<DrawRecord>(payload);
        mList->DrawInstanced(record.vertexCount, record.instanceCount, record.firstVertex, record.firstInstance);
        break;
      }
      case Op::ExecuteIndirect: {
        const auto& record = As<IndirectRecord>(payload);
        mList->ExecuteIndirect(
          record.signature,
          record.maxCommands,
          record.arguments,
          record.argumentsOffset,
          record.counts,
          record.countsOffset
        );
        break;
      }
      case Op::Dispatch: {
        const auto& record = As<DispatchRecord>(payload);
        mList->Dispatch(record.x, record.y, record.z);
        break;
      }
      case Op::EndQuery: {
        const auto& record = As<QueryRecord>(payload);
        mList->EndQuery(record.heap, record.type, record.index);
        break;
      }
      case Op::ResolveQueryData: {
        const auto& record = As<ResolveRecord>(payload);
        mList->ResolveQueryData(
          record.heap, record.type, record.first, record.count, record.destination, record.destinationOffset
        );
        break;
      }
      case Op::ClearRenderTargetView: {
        const auto& record = As<ClearTargetRecord>(payload);
        mList->ClearRenderTargetView(
          record.view,
          record.color,
          record.rectCount,
          record.rectCount != 0U ? Trailing<ClearTargetRecord, D3D12_RECT>(payload) : nullptr
        );
        break;
      }
      case Op::ClearDepthStencilView: {
        const auto& record = As<ClearDepthRecord>(payload);
        mList->ClearDepthStencilView(
          record.view,
          record.flags,
          record.depth,
          record.stencil,
          record.rectCount,
          record.rectCount != 0U ? Trailing<ClearDepthRecord, D3D12_RECT>(payload) : nullptr
        );
        break;
      }
      case Op::BuildRaytracingAccelerationStructure: {
        D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC description = As<RayBuildRecord>(payload).description;
        if (As<RayBuildRecord>(payload).geometryCount != 0U) {
          description.Inputs.pGeometryDescs = Trailing<RayBuildRecord, D3D12_RAYTRACING_GEOMETRY_DESC>(payload);
        }
        mList4->BuildRaytracingAccelerationStructure(&description, 0U, nullptr);
        break;
      }
      }
    }
    if (mTimed) {
      mCallTicks.fetch_add(Ticks() - start, std::memory_order_relaxed);
      mCalls.fetch_add(calls, std::memory_order_relaxed);
    }
  }
} // namespace scfa::gal::d3d12

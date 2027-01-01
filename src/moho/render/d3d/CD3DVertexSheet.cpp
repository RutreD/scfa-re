// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "CD3DVertexSheet.h"

#if defined(_MSC_VER)
#include <intrin.h>
#endif

#include "scfa/core/utils/Global.h"
#include "scfa/gal/Device.hpp"
#include "scfa/gal/DeviceContext.hpp"
#include "moho/render/d3d/CD3DVertexFormat.h"
#include "moho/render/d3d/CD3DVertexStream.h"

namespace moho
{
  namespace
  {
    constexpr const char* kOwnedStreamAssertMessage = "Entered the supposedly unreachable.";
    constexpr int kOwnedStreamAssertLine = 966;
    constexpr const char* kOwnedStreamAssertFile = __FILE__;
  } // namespace

  /**
   * Initializes list links and typed stream ownership storage, then wires one stream per vertex-format element from
   * supplied streams or newly allocated `CD3DVertexStream` lanes.
   */
  CD3DVertexSheet::CD3DVertexSheet(
    CD3DVertexFormat* const vertexFormat,
    CD3DDevice* const device,
    const int streamFrequencyToken,
    const std::uint32_t streamUsageToken,
    CD3DVertexStream** const streams
  )
    : mLink()
    , mDevice(device)
    , mVertexFormat(vertexFormat)
    , mStreamFrequencyToken(streamFrequencyToken)
    , mStreamUsageToken(streamUsageToken)
    , mStreams()
    , mOwnedStreamMask{}
  {
    if (mDevice == nullptr) {
      return;
    }

    const std::uint32_t streamCount = mVertexFormat->GetElementCount();
    mStreams.resize(streamCount, nullptr);
    mOwnedStreamMask.Resize(streamCount, false);

    // Added in our engine implementation: a throw from here ends the sheet without its destructor.
    try {
      for (std::uint32_t streamIndex = 0; streamIndex < streamCount; ++streamIndex) {
        if (streams != nullptr && streams[streamIndex] != nullptr) {
          mStreams[streamIndex] = streams[streamIndex];
          SetStreamOwned(streamIndex, false);
          continue;
        }

        auto* const stream = new CD3DVertexStream(
          mDevice,
          static_cast<std::uint32_t>(mStreamFrequencyToken),
          mVertexFormat->GetElement(streamIndex),
          mStreamUsageToken != 0u
        );
        mStreams[streamIndex] = stream;
        SetStreamOwned(streamIndex, true);
      }

      CreateOwnedStreamBuffers();
    } catch (...) {
      ReleaseStreams();
      throw;
    }
  }

  /**
   * Closes retained stream buffers, destroys owned stream objects, releases
   * stream/mask storage, and unlinks this sheet from its intrusive list.
   */
  CD3DVertexSheet::~CD3DVertexSheet()
  {
    ReleaseStreams();
  }

  void CD3DVertexSheet::ReleaseStreams()
  {
    Close();

    const std::uint32_t streamCount = static_cast<std::uint32_t>(mStreams.size());
    for (std::uint32_t streamIndex = 0; streamIndex < streamCount; ++streamIndex) {
      if (!IsStreamOwned(streamIndex)) {
        continue;
      }

      if (CD3DVertexStream* const stream = mStreams[streamIndex]; stream != nullptr) {
        delete stream;
      }
    }

    mOwnedStreamMask.Reset();
    mStreams = fa::vector<CD3DVertexStream*>{};
  }

  /**
   * Deletes this wrapper through the virtual destructor path.
   */
  void CD3DVertexSheet::Destroy()
  {
    delete this;
  }

  /**
   * Returns the owning D3D device wrapper lane.
   */
  CD3DDevice* CD3DVertexSheet::GetDevice()
  {
    return mDevice;
  }

  /**
   * Returns retained stream usage token.
   */
  std::uint32_t CD3DVertexSheet::Func3() const
  {
    return mStreamUsageToken;
  }

  /**
   * Returns retained vertex-format wrapper lane.
   */
  ID3DVertexFormat* CD3DVertexSheet::GetFormat()
  {
    return mVertexFormat;
  }

  /**
   * Returns retained stream-frequency token.
   */
  int CD3DVertexSheet::Func5() const
  {
    return mStreamFrequencyToken;
  }

  /**
   * int Closes current owned stream buffers, applies one frequency token to every owned stream context, then recreates
   * owned stream buffers.
   */
  bool CD3DVertexSheet::Func6(
    const int streamFrequencyToken
  )
  {
    if (streamFrequencyToken == mStreamFrequencyToken) {
      return true;
    }

    Close();
    mStreamFrequencyToken = streamFrequencyToken;

    const std::uint32_t streamCount = static_cast<std::uint32_t>(mStreams.size());
    for (std::uint32_t streamIndex = 0; streamIndex < streamCount; ++streamIndex) {
      if (!IsStreamOwned(streamIndex)) {
        scfa::HandleAssertFailure(kOwnedStreamAssertMessage, kOwnedStreamAssertLine, kOwnedStreamAssertFile);
#if defined(_MSC_VER)
        __debugbreak();
#endif
        return false;
      }

      mStreams[streamIndex]->mContext.vertexCount_ = static_cast<std::uint32_t>(streamFrequencyToken);
    }

    return CreateOwnedStreamBuffers();
  }

  /**
   * Returns retained stream pointer count.
   */
  int CD3DVertexSheet::GetStreamCount() const
  {
    return static_cast<int>(mStreams.size());
  }

  bool CD3DVertexSheet::HasVertexStreamAvailable()
  {
    constexpr std::uint32_t kStaticUsage = 1u;

    const std::uint32_t streamCount = static_cast<std::uint32_t>(mStreams.size());
    for (std::uint32_t streamIndex = 0; streamIndex < streamCount; ++streamIndex) {
      if (mStreams[streamIndex]->mBuffer.get()->GetContext()->usage_ != kStaticUsage) {
        return false;
      }
    }

    return true;
  }

  /**
   * Returns one retained stream by index when in range.
   */
  ID3DVertexStream* CD3DVertexSheet::GetVertStream(
    const std::uint32_t streamIndex
  )
  {
    if (streamIndex >= static_cast<std::uint32_t>(mStreams.size())) {
      return nullptr;
    }

    return mStreams[streamIndex];
  }

  /**
   * Binds retained vertex declaration and all retained stream buffers on the
   * active D3D9 gal device.
   */
  void CD3DVertexSheet::Func9()
  {
    auto* const device = scfa::gal::Device::GetInstance();
    mVertexFormat->SetVertexDeclaration();

    const std::uint32_t streamCount = static_cast<std::uint32_t>(mStreams.size());
    for (std::uint32_t streamSlot = 0; streamSlot < streamCount; ++streamSlot) {
      CD3DVertexStream::BufferHandle streamBuffer{};
      mStreams[streamSlot]->GetBuffer(streamBuffer);
      device->SetVertexBuffer(streamSlot, streamBuffer, 1, 0);
    }
  }

  /**
   * Calls `CreateBuffer` for each owned stream and reports aggregate success.
   */
  bool CD3DVertexSheet::CreateOwnedStreamBuffers()
  {
    bool allCreated = true;

    const std::uint32_t streamCount = static_cast<std::uint32_t>(mStreams.size());
    for (std::uint32_t streamIndex = 0; streamIndex < streamCount; ++streamIndex) {
      if (!IsStreamOwned(streamIndex)) {
        continue;
      }

      if (!mStreams[streamIndex]->CreateBuffer()) {
        allCreated = false;
      }
    }

    return allCreated;
  }

  /**
   * Releases retained shared-buffer handles for each owned stream.
   */
  void CD3DVertexSheet::Close()
  {
    const std::uint32_t streamCount = static_cast<std::uint32_t>(mStreams.size());
    for (std::uint32_t streamIndex = 0; streamIndex < streamCount; ++streamIndex) {
      if (!IsStreamOwned(streamIndex)) {
        continue;
      }

      mStreams[streamIndex]->mBuffer.reset();
    }
  }

  bool CD3DVertexSheet::IsStreamOwned(
    const std::uint32_t streamIndex
  ) const
  {
    return mOwnedStreamMask.TestBit(streamIndex);
  }

  void CD3DVertexSheet::SetStreamOwned(
    const std::uint32_t streamIndex,
    const bool owned
  )
  {
    mOwnedStreamMask.SetBit(streamIndex, owned);
  }
} // namespace moho

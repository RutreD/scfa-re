// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include "legacy/containers/Vector.h"
#include "moho/containers/BitStorage32.h"
#include "moho/containers/TDatList.h"
#include "moho/render/ID3DVertexSheet.h"

namespace moho
{
  class CD3DDevice;
  class CD3DVertexFormat;
  class CD3DVertexStream;

  class CD3DVertexSheet : public ID3DVertexSheet
  {
  public:
    /**
     * Initializes list links and typed stream ownership storage, then wires one stream per vertex-format element from
     * supplied streams or newly allocated `CD3DVertexStream` lanes.
     */
    CD3DVertexSheet(
      CD3DVertexFormat* vertexFormat,
      CD3DDevice* device,
      int streamFrequencyToken,
      std::uint32_t streamUsageToken,
      CD3DVertexStream** streams
    );

    /**
     * Closes retained stream buffers, destroys owned stream objects, releases
     * stream/mask storage, and unlinks this sheet from its intrusive list.
     */
    ~CD3DVertexSheet() override;

    /**
     * Deletes this wrapper through the virtual destructor path.
     */
    void Destroy() override;

    /**
     * Returns the owning D3D device wrapper lane.
     */
    CD3DDevice* GetDevice() override;

    /**
     * Returns retained stream usage token.
     */
    std::uint32_t Func3() const override;

    /**
     * Returns retained vertex-format wrapper lane.
     */
    ID3DVertexFormat* GetFormat() override;

    /**
     * Returns retained stream-frequency token.
     */
    int Func5() const override;

    /**
     * int Closes current owned stream buffers, applies one frequency token to every owned stream context, then
     * recreates owned stream buffers.
     */
    bool Func6(int streamFrequencyToken) override;

    /**
     * Returns retained stream pointer count.
     */
    int GetStreamCount() const override;

    /**
     * Returns true when every retained stream buffer is in static-usage mode.
     */
    bool HasVertexStreamAvailable();

    /**
     * Returns one retained stream by index when in range.
     */
    ID3DVertexStream* GetVertStream(std::uint32_t streamIndex) override;

    /**
     * Binds retained vertex declaration and all retained stream buffers on the
     * active D3D9 gal device.
     */
    void Func9() override;

    /**
     * Calls `CreateBuffer` for each owned stream and reports aggregate success. `CD3DDeviceResources::InitResources`
     * runs it for every sheet after a device reset.
     */
    bool CreateOwnedStreamBuffers();

  private:
    /**
     * Releases retained shared-buffer handles for each owned stream.
     */
    void Close();

    /**
     * Destroys owned stream objects and releases stream/mask storage.
     */
    void ReleaseStreams();

    [[nodiscard]] bool IsStreamOwned(std::uint32_t streamIndex) const;
    void SetStreamOwned(std::uint32_t streamIndex, bool owned);

  public:
    TDatListItem<CD3DVertexSheet, void> mLink;
    CD3DDevice* mDevice;
    CD3DVertexFormat* mVertexFormat;
    int mStreamFrequencyToken;
    std::uint32_t mStreamUsageToken;
    fa::vector<CD3DVertexStream*> mStreams;
    SBitStorage32 mOwnedStreamMask;
  };
} // namespace moho

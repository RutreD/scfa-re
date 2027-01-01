// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation.
//
// One window's swap chain, shared between the modern gal backends. The device
// argument is what DXGI wants for the API: the ID3D11Device for Direct3D 11,
// the direct command queue for Direct3D 12. The swap-chain model, the present
// flags and the resize rules are the same for both.

#include <cstdint>
#include <functional>

#include <dxgi1_6.h>
#include <wrl/client.h>

#include "DxgiSwapChainPolicy.h"
#include "scfa/gal/DisplayPace.h"

namespace scfa::gal
{
  class Head;
  class RenderTarget;
} // namespace scfa::gal

namespace scfa::gal::dxgi
{
  class Factory;

  /**
   * How the swap chain presents, best first.
   */
  enum class SwapModel : std::uint8_t
  {
    FlipDiscard,    // DXGI 1.4, Windows 10
    FlipSequential, // DXGI 1.2, Windows 8
    BltDiscard,     // the legacy model the D3D10 backend used
  };

  [[nodiscard]] const char* SwapModelName(SwapModel model) noexcept;

  struct SwapChainDesc
  {
    HWND window = nullptr;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    DXGI_FORMAT format = DXGI_FORMAT_R8G8B8A8_UNORM;
    bool fullscreen = false;
    std::uint32_t refreshHz = 0; // full-screen only; 0 lets DXGI pick
    DXGI_USAGE usage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    std::uint32_t bufferCount = 2;
    bool allowFlipModel = true;  // false forces BltDiscard
    bool followsDisplay = false; // SwapChain::WaitForDisplay is going to be called
  };

  /**
   * The swap chain one head asks for. `Head::mWindowed` is a full-screen flag (the D3D10 backend writes DXGI's Windowed
   * as its negation); a size of 0 stands for the window's client area. A fitted head (Head::mFitted) leaves the display
   * to the desktop, and its chain has the size of that area too.
   */
  [[nodiscard]] SwapChainDesc DescribeHeadChain(const Head& head, std::uint32_t bufferCount, bool allowFlipModel);

  /**
   * Added in our engine implementation (issue #879): whether a head draws into an image of its own, which FitPass draws
   * into the chain's (`chainWidth` x `chainHeight`) at the end of the frame: a fitted one of another size.
   */
  [[nodiscard]] bool HasOwnImage(const Head& head, std::uint32_t chainWidth, std::uint32_t chainHeight) noexcept;

  /**
   * Added in our engine implementation (issue #879): whether the image a head draws into stays with a chain of `chain`:
   * `drawn` is what it has now (null after a Reset that failed), `own` whether that is one of its own. Its size can
   * change while the chain keeps its.
   */
  [[nodiscard]] bool HasTheImageItAsksFor(const Head& head, const SwapChainDesc& chain, RenderTarget* drawn, bool own);

  /**
   * True while the window is minimised (no client area to resize to).
   */
  [[nodiscard]] bool IsWindowMinimized(HWND window) noexcept;

  /**
   * The result of one Present: the HRESULT and how the frame loop should read it.
   */
  struct PresentResult
  {
    HRESULT result = S_OK;
    PresentStatus status = PresentStatus::Presented;
  };

  class SwapChain
  {
  public:
    SwapChain() = default;
    SwapChain(const SwapChain&) = delete;
    SwapChain& operator=(const SwapChain&) = delete;
    ~SwapChain();

    /**
     * Creates the swap chain, trying FLIP_DISCARD, then FLIP_SEQUENTIAL, then the legacy DISCARD model, and returns the
     * last HRESULT.
     */
    HRESULT Create(const Factory& factory, IUnknown* device, const SwapChainDesc& desc);

    /**
     * Presents; `vsync` waits for one vertical blank. An occluded window (success code), a mode change in progress and
     * a tearing flag the chain refuses are handled here.
     */
    PresentResult Present(bool vsync);

    /**
     * @brief Added in our engine implementation (issue #1413): returns once at most `allowed` presented images wait
     * for the display. For a chain made to follow the display.
     *
     * A tenth of a second at most, and not at all while the window is hidden or while the display stays silent.
     *
     * @return Whether the display was followed.
     */
    bool WaitForDisplay(int allowed);

    /**
     * @brief Whether WaitForDisplay would have to wait, as far as is known without waiting.
     */
    [[nodiscard]] bool WaitsForDisplay(int allowed);

    /**
     * Whether the chain was asked to follow the display.
     */
    [[nodiscard]] bool AskedToFollowDisplay() const noexcept
    {
      return mDesc.followsDisplay;
    }

    /**
     * Whether the display says when it takes an image; a driver can refuse a chain that asks for this.
     */
    [[nodiscard]] bool HasDisplaySignal() const noexcept
    {
      return mDisplaySignal != nullptr;
    }

    /**
     * Brings the chain to `wanted` the way `PlanReset` says: nothing when only the vsync changed, ResizeBuffers for a
     * windowed size change, a new chain for a window-mode change.
     */
    HRESULT Reconfigure(
      const Factory& factory,
      IUnknown* device,
      const SwapChainDesc& wanted,
      bool force,
      bool minimized,
      const std::function<void()>& flushGpu,
      ResetAction* outAction = nullptr
    );

    /**
     * Where the chain stands (the requested window mode, not what DXGI granted).
     */
    [[nodiscard]] ChainState State() const noexcept
    {
      return ChainState{mDesc.width, mDesc.height, mDesc.fullscreen, mDesc.fullscreen ? mDesc.refreshHz : 0U};
    }
    /**
     * "full screen", "windowed", or "windowed (full screen refused)" for a log line.
     */
    [[nodiscard]] const char* ModeName() const noexcept
    {
      return mExclusive ? "full screen" : (mDesc.fullscreen ? "windowed (full screen refused)" : "windowed");
    }
    [[nodiscard]] bool TearingDisabled() const noexcept
    {
      return mTearingDisabled;
    }

    /**
     * Resizes the buffers to `width` x `height`. Every reference to a back
     * buffer (views included) must be released first.
     */
    HRESULT Resize(std::uint32_t width, std::uint32_t height);

    void Release() noexcept;

    [[nodiscard]] IDXGISwapChain* Get() const noexcept
    {
      return mSwapChain.Get();
    }
    [[nodiscard]] SwapModel Model() const noexcept
    {
      return mModel;
    }
    [[nodiscard]] bool IsFlipModel() const noexcept
    {
      return mModel != SwapModel::BltDiscard;
    }
    [[nodiscard]] bool AllowsTearing() const noexcept
    {
      return mAllowTearing;
    }

    template <class Buffer>
    HRESULT GetBuffer(
      Buffer** outBuffer
    ) const
    {
      return mSwapChain->GetBuffer(0U, IID_PPV_ARGS(outBuffer));
    }

    /**
     * Buffer `index` (Direct3D 12 addresses each flip-model buffer itself).
     */
    template <class Buffer>
    HRESULT GetBuffer(
      const std::uint32_t index,
      Buffer** outBuffer
    ) const
    {
      return mSwapChain->GetBuffer(index, IID_PPV_ARGS(outBuffer));
    }

    /**
     * The buffer the next frame draws into (IDXGISwapChain3); 0 before DXGI 1.4.
     */
    [[nodiscard]] std::uint32_t CurrentBufferIndex() const;

    /**
     * The images the chain was asked for; the old model, where flip is refused, has two whatever was asked.
     */
    [[nodiscard]] std::uint32_t AskedImages() const noexcept
    {
      return mAskedImages;
    }

    /**
     * How many buffers the chain has.
     */
    [[nodiscard]] std::uint32_t BufferCount() const;

  private:
    /**
     * Waits for the display's next signal, not at all for a chain without one.
     */
    [[nodiscard]] bool Signalled(std::chrono::milliseconds longest) const noexcept;

    Microsoft::WRL::ComPtr<IDXGISwapChain> mSwapChain;
    HANDLE mDisplaySignal = nullptr; ///< signalled for each image the display has taken; null without
    DisplaySignals mSignals;
    SwapChainDesc mDesc{};
    SwapModel mModel = SwapModel::BltDiscard;
    bool mAllowTearing = false;
    bool mTearingDisabled = false; // the driver refused a tearing present: not tried again
    bool mExclusive = false;       // DXGI granted exclusive full screen
    std::uint32_t mAskedImages = 0;
    UINT mFlags = 0U;
    PresentStatus mLastPresent = PresentStatus::Presented;
    std::uint32_t mSkippedPresents = 0U;
  };
} // namespace scfa::gal::dxgi

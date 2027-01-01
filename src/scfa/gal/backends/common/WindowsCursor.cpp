// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: see WindowsCursor.h.

#include "WindowsCursor.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

#include "BackendErrors.h"
#include "scfa/gal/CursorContext.hpp"
#include "scfa/gal/D3D9Utils.h"
#include "scfa/gal/Device.hpp"
#include "scfa/gal/DeviceContext.hpp"
#include "scfa/gal/Texture.hpp"
#if SCFA_PLATFORM_POSIX
#include "platform/posix/Win32WindowPosix.h" // the window system's cursor (issue #256)
#endif

namespace scfa::gal
{
  bool gCursorIconCache = true;
  int gCursorSize = 0;

  namespace
  {
    constexpr long long kUsualDpi = 96; // a display at 100 %

    // FAF's cursors are a few dozen; more than this means textures come and go, and the oldest icons are dropped.
    constexpr std::size_t kMaxCachedIcons = 128U;

#if SCFA_PLATFORM_WINDOWS
    /**
     * The scale of the display the game's window is on, as dots per inch.
     */
    unsigned int WindowDpi()
    {
      Device* const device = Device::GetInstance();
      DeviceContext* const context = device != nullptr ? device->GetDeviceContext() : nullptr;
      if (context != nullptr && context->GetHeadCount() > 0) {
        if (const UINT dpi = ::GetDpiForWindow(static_cast<HWND>(context->GetHead(0U).mWindow)); dpi != 0U) {
          return dpi;
        }
      }
      return ::GetDpiForSystem();
    }
#endif
  } // namespace

  int CursorSizeOnDisplay(
    const int systemSize,
    const unsigned int dpi
  ) noexcept
  {
    if (systemSize <= kCursorImageSize) {
      return kCursorImageSize;
    }
    const long long scaled = static_cast<long long>(systemSize) * std::max<long long>(dpi, kUsualDpi) / kUsualDpi;
    return static_cast<int>(std::min<long long>(scaled, kMaxCursorSize));
  }

  int ReadSystemCursorSize() noexcept
  {
#if SCFA_PLATFORM_WINDOWS
    // What Settings > Accessibility > Mouse pointer > Size writes. Windows enlarges its own pointers by it, but not an
    // icon a program made.
    DWORD size = 0;
    DWORD bytes = sizeof(size);
    if (
      ::RegGetValueW(
        HKEY_CURRENT_USER, L"Control Panel\\Cursors", L"CursorBaseSize", RRF_RT_REG_DWORD, nullptr, &size, &bytes
      ) == ERROR_SUCCESS
    ) {
      return static_cast<int>(std::clamp<DWORD>(size, kCursorImageSize, kMaxCursorSize));
    }
#endif
    return kCursorImageSize;
  }

  int WantedCursorSize(
    const float enlargement
  ) noexcept
  {
    const int inPicture = std::clamp(
      static_cast<int>(std::lround(static_cast<float>(kCursorImageSize) * enlargement)),
      kCursorImageSize,
      kMaxCursorSize
    );
#if SCFA_PLATFORM_WINDOWS
    if (gCursorSize > 0) {
      return std::clamp(gCursorSize, kCursorImageSize, kMaxCursorSize);
    }
    constexpr ULONGLONG kReadAgainMs = 1000U;
    static int systemSize = 0;
    static ULONGLONG readAt = 0U;
    const ULONGLONG now = ::GetTickCount64();
    if (systemSize == 0 || now - readAt >= kReadAgainMs) {
      systemSize = ReadSystemCursorSize();
      readAt = now;
    }
    return systemSize > kCursorImageSize ? std::max(CursorSizeOnDisplay(systemSize, WindowDpi()), inPicture)
                                         : inPicture;
#else
    return inPicture;
#endif
  }

  void ScaleCursorPixels(
    const std::uint32_t* const source,
    const int size,
    std::uint32_t* const destination
  ) noexcept
  {
    if (size == kCursorImageSize) {
      std::copy_n(source, static_cast<std::size_t>(size) * static_cast<std::size_t>(size), destination);
      return;
    }

    // Where a destination pixel's centre lies in the source: the two source pixels around it and the second's share.
    struct Sample
    {
      int first;
      int second;
      float share;
    };
    const auto sampleAt = [size](const int pixel) {
      constexpr float kLast = static_cast<float>(kCursorImageSize - 1);
      const float centre = (static_cast<float>(pixel) + 0.5F) * static_cast<float>(kCursorImageSize);
      const float place = std::clamp(centre / static_cast<float>(size) - 0.5F, 0.0F, kLast);
      const int first = static_cast<int>(place);
      return Sample{first, std::min(first + 1, kCursorImageSize - 1), place - static_cast<float>(first)};
    };

    std::array<Sample, kMaxCursorSize> samples{};
    for (int pixel = 0; pixel < size; ++pixel) {
      samples[static_cast<std::size_t>(pixel)] = sampleAt(pixel);
    }

    for (int y = 0; y < size; ++y) {
      const Sample row = samples[static_cast<std::size_t>(y)];
      for (int x = 0; x < size; ++x) {
        const Sample column = samples[static_cast<std::size_t>(x)];
        // Colours count by their alpha, so the see-through pixels' colour doesn't bleed into the edge.
        float alpha = 0.0F;
        std::array<float, 3> colour{};
        const auto add = [&](const int sourceX, const int sourceY, const float share) {
          const std::uint32_t pixel = source[sourceY * kCursorImageSize + sourceX];
          const float weight = share * static_cast<float>(pixel >> 24U);
          alpha += weight;
          for (std::size_t channel = 0; channel < colour.size(); ++channel) {
            colour[channel] += weight * static_cast<float>((pixel >> (8U * channel)) & 0xFFU);
          }
        };
        add(column.first, row.first, (1.0F - column.share) * (1.0F - row.share));
        add(column.second, row.first, column.share * (1.0F - row.share));
        add(column.first, row.second, (1.0F - column.share) * row.share);
        add(column.second, row.second, column.share * row.share);

        std::uint32_t result = 0U;
        if (alpha > 0.0F) {
          result = std::min(static_cast<std::uint32_t>(alpha + 0.5F), 255U) << 24U;
          for (std::size_t channel = 0; channel < colour.size(); ++channel) {
            const auto value = static_cast<std::uint32_t>(colour[channel] / alpha + 0.5F);
            result |= std::min(value, 255U) << (8U * channel);
          }
        }
        destination[y * size + x] = result;
      }
    }
  }

  HICON BuildCursorIcon(
    const int hotspotX,
    const int hotspotY,
    Texture& texture,
    const bool rgbaSource,
    const int size
  )
  {
#if !SCFA_PLATFORM_WINDOWS
    // The window system makes the cursor (platform/posix/Win32WindowPosix.h, issue #256).
    if (platform::posix::gCreateCursorHook == nullptr) {
      return nullptr;
    }
#endif

    // Rows bottom-up, in a DIB's B,G,R,A order.
    constexpr std::uint32_t kSide = kCursorImageSize;
    std::array<std::uint32_t, kSide * kSide> cursorPixels{};
    const RECT wholeSurface{};
    const TextureLockRect lock = texture.Lock(0, wholeSurface, static_cast<int>(MohoD3DLockFlags::ReadOnly));
    const auto* const sourceBytes = static_cast<const std::uint8_t*>(lock.bits);
    for (std::uint32_t y = 0U; y < kSide; ++y) {
      const auto* const sourceRow =
        reinterpret_cast<const std::uint32_t*>(sourceBytes + static_cast<std::size_t>(lock.pitch) * (kSide - 1U - y));
      for (std::uint32_t x = 0U; x < kSide; ++x) {
        const std::uint32_t pixel = sourceRow[x];
        cursorPixels[y * kSide + x] = rgbaSource
          ? ((pixel & 0xFF00FF00U) | ((pixel & 0x000000FFU) << 16U) | ((pixel & 0x00FF0000U) >> 16U))
          : pixel;
      }
    }
    static_cast<void>(texture.Unlock(lock));
    const int sizedHotspotX = hotspotX * size / kCursorImageSize;
    const int sizedHotspotY = hotspotY * size / kCursorImageSize;

#if !SCFA_PLATFORM_WINDOWS
    std::vector<std::uint32_t> sized(static_cast<std::size_t>(size) * static_cast<std::size_t>(size));
    ScaleCursorPixels(cursorPixels.data(), size, sized.data());
    return static_cast<HICON>(platform::posix::gCreateCursorHook(sized.data(), size, sizedHotspotX, sizedHotspotY));
#else
    BITMAPV5HEADER bitmapInfo{};
    bitmapInfo.bV5Size = sizeof(BITMAPV5HEADER);
    bitmapInfo.bV5Width = size;
    bitmapInfo.bV5Height = size;
    bitmapInfo.bV5Planes = 1;
    bitmapInfo.bV5BitCount = 32;
    bitmapInfo.bV5Compression = BI_BITFIELDS;
    bitmapInfo.bV5RedMask = 0x00FF0000U;
    bitmapInfo.bV5GreenMask = 0x0000FF00U;
    bitmapInfo.bV5BlueMask = 0x000000FFU;
    bitmapInfo.bV5AlphaMask = 0xFF000000U;

    HDC const dc = ::GetDC(nullptr);
    void* dibPixels = nullptr;
    HBITMAP const colorBitmap =
      ::CreateDIBSection(dc, reinterpret_cast<const BITMAPINFO*>(&bitmapInfo), DIB_RGB_COLORS, &dibPixels, nullptr, 0U);
    ::ReleaseDC(nullptr, dc);
    if (colorBitmap == nullptr || dibPixels == nullptr) {
      return nullptr;
    }
    ScaleCursorPixels(cursorPixels.data(), size, static_cast<std::uint32_t*>(dibPixels));

    HBITMAP const maskBitmap = ::CreateBitmap(size, size, 1U, 1U, nullptr);
    ICONINFO iconInfo{};
    iconInfo.fIcon = FALSE;
    iconInfo.xHotspot = static_cast<DWORD>(sizedHotspotX);
    iconInfo.yHotspot = static_cast<DWORD>(sizedHotspotY);
    iconInfo.hbmMask = maskBitmap;
    iconInfo.hbmColor = colorBitmap;
    HICON const icon = ::CreateIconIndirect(&iconInfo);
    ::DeleteObject(colorBitmap);
    ::DeleteObject(maskBitmap);
    return icon;
#endif
  }

  WindowsCursor::~WindowsCursor()
  {
    Destroy();
  }

  void WindowsCursor::Destroy() noexcept
  {
    if (mCursorIcon != nullptr) {
      ::SetCursor(mPreviousCursor);
      if (mCursorIconOwned) {
        ::DestroyIcon(mCursorIcon);
      }
    }
    DropCachedIcons();
    mPreviousCursor = nullptr;
    mCursorIcon = nullptr;
    mCursorIconOwned = false;
  }

  void WindowsCursor::DropCachedIcons() noexcept
  {
    for (const CachedIcon& cached : mIcons) {
      if (cached.icon != nullptr) {
        ::DestroyIcon(cached.icon);
      }
    }
    mIcons.clear();
  }

  HICON WindowsCursor::CachedIconFor(
    const CursorContext& context
  )
  {
    const Texture* const key = context.texture_.get();
    const int size = WantedCursorSize(context.enlargement_);
    for (const CachedIcon& cached : mIcons) {
      if (
        cached.key == key && cached.hotspotX == context.hotspotX_ && cached.hotspotY == context.hotspotY_ &&
        cached.size == size && cached.texture.lock().get() == key
      ) {
        return cached.icon;
      }
    }

    // Icons of textures that are gone first, then the oldest, but never the one on screen: that one passes to
    // SetCursor's ownership and is freed when the cursor changes again.
    const auto release = [this](const CachedIcon& cached) {
      if (cached.icon == mCursorIcon) {
        mCursorIconOwned = true;
      } else if (cached.icon != nullptr) {
        ::DestroyIcon(cached.icon);
      }
    };
    std::erase_if(mIcons, [&release](const CachedIcon& cached) {
      if (!cached.texture.expired()) {
        return false;
      }
      release(cached);
      return true;
    });
    if (mIcons.size() >= kMaxCachedIcons) {
      release(mIcons.front());
      mIcons.erase(mIcons.begin());
    }

    HICON const icon = BuildCursorIcon(
      context.hotspotX_, context.hotspotY_, *context.texture_, mIsRgba != nullptr && mIsRgba(*context.texture_), size
    );
    if (icon != nullptr) {
      mIcons.push_back(CachedIcon{key, context.texture_, context.hotspotX_, context.hotspotY_, size, icon});
    }
    return icon;
  }

  HCURSOR WindowsCursor::SetCursor(
    const CursorContext& context
  )
  {
    HICON icon = nullptr;
    bool owned = false;
    if (context.texture_ != nullptr) {
      if (gCursorIconCache) {
        icon = CachedIconFor(context);
      } else {
        icon = BuildCursorIcon(
          context.hotspotX_,
          context.hotspotY_,
          *context.texture_,
          mIsRgba != nullptr && mIsRgba(*context.texture_),
          WantedCursorSize(context.enlargement_)
        );
        owned = true;
      }
    }
    HICON const previousIcon = mCursorIcon;
    const bool previousOwned = mCursorIconOwned;
    mCursorIcon = icon;
    mCursorIconOwned = owned && icon != nullptr;
    HCURSOR const previous = ::SetCursor(mCursorIcon);
    if (previousIcon == nullptr) {
      mPreviousCursor = previous;
    } else if (previousOwned && previousIcon != icon) {
      ::DestroyIcon(previousIcon);
    }
    return previous;
  }

  HCURSOR WindowsCursor::InitCursor()
  {
    if (mCursorIcon == nullptr) {
      backend::ThrowError("WindowsCursor.cpp", __LINE__, "cursor used before initialisation");
    }
    return ::SetCursor(mCursorIcon);
  }

  int WindowsCursor::ShowCursor(
    const bool show
  )
  {
    if (mCursorIcon == nullptr) {
      backend::ThrowError("WindowsCursor.cpp", __LINE__, "cursor used before initialisation");
    }
    return ShowWindowsCursor(show);
  }

  int ShowWindowsCursor(
    const bool show,
    const ShowCursorFunction showCursor
  )
  {
    constexpr int kMaxCalls = 16;
    const BOOL step = show ? TRUE : FALSE;
    int count = showCursor(step);
    // Already on that side before this call: take the step back, so the count doesn't grow at every request.
    if (show ? count > 0 : count < -1) {
      return showCursor(show ? FALSE : TRUE);
    }
    for (int calls = 1; calls < kMaxCalls && (show ? count < 0 : count >= 0); ++calls) {
      count = showCursor(step);
    }
    return count;
  }
} // namespace scfa::gal

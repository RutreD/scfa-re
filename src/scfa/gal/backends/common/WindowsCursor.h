// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation: the Windows cursor the D3D10 backend uses
// in place of a hardware cursor (CursorD3D10), shared by the Direct3D 11, 12 and
// Vulkan backends. The engine takes it for every API but Direct3D 9
// (moho::d3d_WindowsCursor).

#include <Windows.h>

#include <cstdint>
#include <memory>
#include <vector>

namespace scfa::gal
{
  class CursorContext;
  class Texture;

  /**
   * Added in our engine implementation: `ren_CursorIconCache` (moho/render/GpuPathSettings.cpp). On, each cursor
   * texture's icon is built once and kept: building one reads the texture back from the GPU, which waits for the GPU
   * to finish every frame in flight, so a cursor that changes as it moves over units (any builder selected: build,
   * reclaim, repair, assist, capture) stalled the frame each time. Off, the icon is built at every change, as the
   * D3D10 backend does.
   */
  extern bool gCursorIconCache;

  /**
   * The width and height of the game's cursor pictures.
   */
  inline constexpr int kCursorImageSize = 32;

  /**
   * The largest pointer, which is the largest the Windows settings offer.
   */
  inline constexpr int kMaxCursorSize = 256;

  /**
   * Added in our engine implementation: `ui_CursorSize` (moho/render/GpuPathSettings.cpp), the mouse pointer's width
   * and height in the display's pixels; 0 follows the pointer size of the Windows settings.
   */
  extern int gCursorSize;

  /**
   * Added in our engine implementation: the pointer size of the Windows settings, 32 (the usual one) to 256.
   */
  [[nodiscard]] int ReadSystemCursorSize() noexcept;

  /**
   * Added in our engine implementation: the pixels of a pointer of that size on a display with `dpi` dots per inch (96
   * at 100 %). An enlarged one grows with the display's scale, as Windows' own does; the usual one stays at 32 pixels,
   * the original game's size.
   */
  [[nodiscard]] int CursorSizeOnDisplay(int systemSize, unsigned int dpi) noexcept;

  /**
   * Added in our engine implementation: gCursorSize, or the larger of two sizes on the display: the one that the
   * Windows settings ask for, read again once a second, and that of the game's 32 pixels where the display shows its
   * picture enlarged (CursorContext::enlargement_). The two are not multiplied: the first is what the player wants to
   * see on this display, whatever the game draws there.
   */
  [[nodiscard]] int WantedCursorSize(float enlargement) noexcept;

  /**
   * Added in our engine implementation: enlarges a 32x32 B,G,R,A picture to `size`x`size`, blending between pixels.
   */
  void ScaleCursorPixels(const std::uint32_t* source, int size, std::uint32_t* destination) noexcept;

  /**
   * Added in our engine implementation: the signature of `::ShowCursor`, so tests can stand in for it.
   */
  using ShowCursorFunction = int(WINAPI*)(BOOL show);

  /**
   * Added in our engine implementation: shows or hides the cursor in at most 16 calls, as a hook (Steam's overlay) may
   * never let its count cross zero; a cursor already so leaves the count as it was. Returns the last count.
   */
  int ShowWindowsCursor(bool show, ShowCursorFunction showCursor = &::ShowCursor);

  /**
   * Added in our engine implementation: a colour cursor of `size`x`size` pixels from the cursor texture's 32x32.
   */
  [[nodiscard]] HICON BuildCursorIcon(int hotspotX, int hotspotY, Texture& texture, bool rgbaSource, int size);

  class WindowsCursor
  {
  public:
    /**
     * True when the texture's locked bytes are R,G,B,A (else B,G,R,A, D3D9's order).
     */
    using RgbaQuery = bool (*)(Texture& texture);

    explicit WindowsCursor(
      RgbaQuery isRgba
    ) noexcept
      : mIsRgba(isRgba)
    {}
    WindowsCursor(const WindowsCursor&) = delete;
    WindowsCursor& operator=(const WindowsCursor&) = delete;
    ~WindowsCursor();

    void Destroy() noexcept;
    HCURSOR SetCursor(const CursorContext& context);
    HCURSOR InitCursor();
    int ShowCursor(bool show);

  private:
    /**
     * One built icon of gCursorIconCache; `texture` expired = the texture is gone and `key` may name another.
     */
    struct CachedIcon
    {
      const Texture* key = nullptr;
      std::weak_ptr<Texture> texture;
      int hotspotX = 0;
      int hotspotY = 0;
      int size = 0;
      HICON icon = nullptr;
    };

    [[nodiscard]] HICON CachedIconFor(const CursorContext& context);
    void DropCachedIcons() noexcept;

    RgbaQuery mIsRgba = nullptr;
    HCURSOR mPreviousCursor = nullptr;
    HICON mCursorIcon = nullptr;
    bool mCursorIconOwned = false; // mCursorIcon isn't one of mIcons: SetCursor and Destroy free it
    std::vector<CachedIcon> mIcons;
  };
} // namespace scfa::gal

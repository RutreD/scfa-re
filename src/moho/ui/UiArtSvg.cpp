// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: the interface's vector panels (Remastered UI look). A panel is a few SVG
// documents drawn by lunasvg at the panel's exact pixel size, each blurred (its glow) and faded on its own, then
// laid over each other.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

#include <lunasvg.h>

#include "moho/ui/UiArt.h"

namespace moho::uiart
{
  namespace
  {
    /**
     * One pass of a box blur `radius` pixels each way over premultiplied RGBA floats, along rows or columns.
     */
    void BoxPass(
      std::vector<float>& pixels,
      std::vector<float>& scratch,
      const int width,
      const int height,
      const int radius,
      const bool rows
    )
    {
      const int lines = rows ? height : width;
      const int length = rows ? width : height;
      const int step = rows ? 4 : width * 4;
      const float scale = 1.0f / static_cast<float>(2 * radius + 1);
      scratch.assign(static_cast<std::size_t>(length) * 4, 0.0f);
      for (int line = 0; line < lines; ++line) {
        float* const base = pixels.data() + (rows ? static_cast<std::size_t>(line) * width * 4 : line * 4);
        float sum[4] = {0, 0, 0, 0};
        // the window starts reaching past the start, where the picture is clear
        for (int k = 0; k <= std::min(radius, length - 1); ++k) {
          for (int c = 0; c < 4; ++c) {
            sum[c] += base[k * step + c];
          }
        }
        for (int i = 0; i < length; ++i) {
          for (int c = 0; c < 4; ++c) {
            scratch[i * 4 + c] = sum[c] * scale;
          }
          const int add = i + radius + 1;
          const int drop = i - radius;
          for (int c = 0; c < 4; ++c) {
            if (add < length) {
              sum[c] += base[add * step + c];
            }
            if (drop >= 0) {
              sum[c] -= base[drop * step + c];
            }
          }
        }
        for (int i = 0; i < length; ++i) {
          for (int c = 0; c < 4; ++c) {
            base[i * step + c] = scratch[i * 4 + c];
          }
        }
      }
    }

    /**
     * A Gaussian blur of about `sigma` pixels, as three box blurs each way.
     */
    void Blur(
      std::vector<float>& pixels,
      const int width,
      const int height,
      const float sigma
    )
    {
      const double ideal = std::sqrt(12.0 * sigma * sigma / 3.0 + 1.0);
      const int radius = std::max(1, static_cast<int>(std::floor((ideal - 1.0) / 2.0 + 0.5)));
      std::vector<float> scratch;
      for (int pass = 0; pass < 3; ++pass) {
        BoxPass(pixels, scratch, width, height, radius, true);
        BoxPass(pixels, scratch, width, height, radius, false);
      }
    }
  } // namespace

  int TexelsOnScreen(
    const int size,
    const float pixels
  ) noexcept
  {
    return size <= 2 ? size : static_cast<int>(std::lround(static_cast<float>(size - 2) * pixels)) + 2;
  }

  std::expected<Image, std::string> DrawSvgLayers(
    const int widthInUnits,
    const int heightInUnits,
    const std::span<const SvgLayer> layers,
    const float pixels
  )
  {
    const int width = TexelsOnScreen(widthInUnits, pixels);
    const int height = TexelsOnScreen(heightInUnits, pixels);
    if (width <= 0 || height <= 0 || width > 4096 || height > 4096) {
      return std::unexpected("a panel is 1 to 4096 pixels each way");
    }
    const std::size_t count = static_cast<std::size_t>(width) * height;
    std::vector<float> canvas(count * 4, 0.0f); // premultiplied
    std::vector<float> layer(count * 4, 0.0f);
    for (const SvgLayer& item : layers) {
      const auto document = lunasvg::Document::loadFromData(item.document);
      if (!document) {
        return std::unexpected("a layer isn't SVG lunasvg can read");
      }
      // a picture one pixel thin has no room for an inset
      const int within = item.inset > 1 ? static_cast<int>(std::lround((item.inset - 1) * pixels)) + 1 : item.inset;
      const int inset = std::clamp(within, 0, std::max(0, std::min(width, height) / 2 - 1));
      const int innerWidth = width - 2 * inset;
      const int innerHeight = height - 2 * inset;
      lunasvg::Bitmap bitmap = document->renderToBitmap(innerWidth, innerHeight, 0x00000000);
      if (bitmap.isNull() || bitmap.width() != innerWidth || bitmap.height() != innerHeight) {
        return std::unexpected("a layer didn't draw");
      }
      std::fill(layer.begin(), layer.end(), 0.0f);
      // ARGB32 premultiplied, one native 32-bit word a pixel
      for (int y = 0; y < innerHeight; ++y) {
        const std::uint8_t* const row = bitmap.data() + static_cast<std::size_t>(y) * bitmap.stride();
        float* const out = layer.data() + (static_cast<std::size_t>(y + inset) * width + inset) * 4;
        for (int x = 0; x < innerWidth; ++x) {
          std::uint32_t argb = 0;
          std::memcpy(&argb, row + x * 4, sizeof(argb));
          out[x * 4 + 0] = static_cast<float>((argb >> 16) & 0xff) / 255.0f;
          out[x * 4 + 1] = static_cast<float>((argb >> 8) & 0xff) / 255.0f;
          out[x * 4 + 2] = static_cast<float>(argb & 0xff) / 255.0f;
          out[x * 4 + 3] = static_cast<float>(argb >> 24) / 255.0f;
        }
      }
      if (item.blur > 0.0f) {
        Blur(layer, width, height, item.blur * pixels);
      }
      const float opacity = std::clamp(item.opacity, 0.0f, 1.0f);
      for (std::size_t i = 0; i < count; ++i) {
        const float a = layer[i * 4 + 3] * opacity;
        const float keep = 1.0f - a;
        for (int c = 0; c < 3; ++c) {
          canvas[i * 4 + c] = layer[i * 4 + c] * opacity + canvas[i * 4 + c] * keep;
        }
        canvas[i * 4 + 3] = a + canvas[i * 4 + 3] * keep;
      }
    }
    Image image;
    image.width = width;
    image.height = height;
    image.rgba.resize(count * 4);
    for (std::size_t i = 0; i < count; ++i) {
      const float a = std::clamp(canvas[i * 4 + 3], 0.0f, 1.0f);
      for (int c = 0; c < 3; ++c) {
        const float straight = a > 0.0f ? canvas[i * 4 + c] / a : 0.0f;
        image.rgba[i * 4 + c] = static_cast<std::uint8_t>(std::lround(std::clamp(straight, 0.0f, 1.0f) * 255.0f));
      }
      image.rgba[i * 4 + 3] = static_cast<std::uint8_t>(std::lround(a * 255.0f));
    }
    return image;
  }
} // namespace moho::uiart

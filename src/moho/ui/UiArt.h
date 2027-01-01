// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (in-game launcher, WP5): pictures the UI draws for itself at runtime, so no
// image files have to be shipped: icons from SVG drawings (the launcher's set is Lucide's, as the FAF Rust client
// uses), rounded boxes and their corners, and any image file the engine fetched (map previews). Each is kept in
// memory as PNG bytes under a path starting with kMemoryPrefix; a Bitmap takes that path like any texture file
// (CD3DBatchTexture::FromFile looks here before the file system).

#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace moho::uiart
{
  /**
   * Paths under this prefix are images kept in memory (RegisterImage), not files.
   */
  inline constexpr std::string_view kMemoryPrefix = "/scfa-mem/";

  struct Rgba
  {
    std::uint8_t r = 255;
    std::uint8_t g = 255;
    std::uint8_t b = 255;
    std::uint8_t a = 255;
  };

  /**
   * "AARRGGBB" or "RRGGBB" in hex, as the UI writes colours. False when the text is neither.
   */
  [[nodiscard]] bool ParseColor(std::string_view text, Rgba& out);

  /**
   * Straight (not premultiplied) RGBA, 4 bytes a pixel, rows from the top.
   */
  struct Image
  {
    int width = 0;
    int height = 0;
    std::vector<std::uint8_t> rgba;
    /**
     * The size the UI lays the picture out at inside its 1-pixel border, when it is drawn finer than that; 0 when
     * the picture's own size is its layout size. Added in our engine implementation.
     */
    int logicalWidth = 0;
    int logicalHeight = 0;
  };

  /**
   * An icon from SVG elements drawn on a square grid of `viewBox` units (Lucide's is 24), stroked `strokeWidth` grid
   * units wide with round ends and joins, `size` pixels square, in one colour.
   */
  [[nodiscard]] std::expected<Image, std::string>
  DrawIcon(std::string_view elements, int size, Rgba color, float strokeWidth = 2.0f, float viewBox = 24.0f);

  /**
   * A box `width` x `height` with corners of `radius`, filled, with a border `borderWidth` wide inside its edge.
   */
  [[nodiscard]] Image DrawRoundedRect(int width, int height, float radius, Rgba fill, Rgba border, float borderWidth);

  /**
   * One corner of a rounded box, `radius` x `radius` pixels: 0 top left, 1 top right, 2 bottom right, 3 bottom left.
   * Four of them and straight edges make a box of any size.
   */
  [[nodiscard]] Image DrawCorner(int corner, int radius, Rgba fill, Rgba border, float borderWidth);

  /**
   * One SVG document of a panel, blurred `blur` pixels (a Gaussian's sigma, 0 for none) and faded to `opacity`.
   */
  struct SvgLayer
  {
    std::string document;
    float blur = 0.0f;
    float opacity = 1.0f;
    /**
     * pixels left clear at each edge: the document is scaled to the rest (a UI picture's 1-pixel border)
     */
    int inset = 0;
  };

  /**
   * `layers` drawn at `width` x `height` pixels (each document scaled to that size), the first at the bottom.
   */
  [[nodiscard]] std::expected<Image, std::string>
  DrawSvgLayers(int width, int height, std::span<const SvgLayer> layers, float pixels = 1.0f);

  /**
   * `size` texels, of them one on each side the texture's border, with what is inside drawn `pixels` times as large.
   */
  [[nodiscard]] int TexelsOnScreen(int size, float pixels) noexcept;

  /**
   * PNG bytes (8-bit RGBA, deflated) of `image`.
   */
  [[nodiscard]] std::vector<std::uint8_t> EncodePng(const Image& image);

  /**
   * `image` as a PNG `data:` URL, for an SVG `<image>`; empty when it can't be encoded. Added in our engine
   * implementation.
   */
  [[nodiscard]] std::string PngDataUrl(const Image& image);

  /**
   * Keeps `bytes` (an image file's) under `path`, which starts with kMemoryPrefix, for the texture loader.
   */
  void RegisterImage(const std::string& path, std::vector<std::uint8_t> bytes);

  /**
   * The bytes kept under `path` (case-insensitive), or null.
   */
  [[nodiscard]] std::shared_ptr<const std::vector<std::uint8_t>> FindImage(std::string_view path);

  /**
   * Keeps `image`'s pixels under `path` too, so the texture loader takes them as they are instead of compressed.
   */
  void RegisterPixels(const std::string& path, Image image);

  /**
   * The pixels kept under `path` (case-insensitive), or null.
   */
  [[nodiscard]] std::shared_ptr<const Image> FindPixels(std::string_view path);

  /**
   * Added in our engine implementation: a picture of known size whose pixels are drawn only once something reads
   * them, for the pictures the GPU usually draws from their vector form.
   */
  struct DeferredPicture
  {
    int width = 0;
    int height = 0;
    int logicalWidth = 0;
    int logicalHeight = 0;
    std::size_t bytes = 0; // what `draw` holds, counted against the picture budget
    std::function<std::expected<Image, std::string>()> draw;
  };

  /**
   * Keeps `picture` under `path` for the texture loader, which draws it when its texels are first read.
   */
  void RegisterDeferred(const std::string& path, std::shared_ptr<const DeferredPicture> picture);

  /**
   * The picture kept under `path` by RegisterDeferred (case-insensitive), or null.
   */
  [[nodiscard]] std::shared_ptr<const DeferredPicture> FindDeferred(std::string_view path);

  /**
   * The memory the kept pictures may take before the least recently used are dropped (96 MB on x86, 384 on x64).
   */
  void SetPictureBudget(std::size_t bytes);

  /**
   * True for a path under kMemoryPrefix.
   */
  [[nodiscard]] bool IsMemoryPath(std::string_view path);

  /**
   * Added in our engine implementation: the picture kept under `path` is also `name` in the vector pack, so a bitmap
   * showing it can draw that on the GPU instead (CMauiBitmap::DoRender).
   */
  void RegisterVecSource(const std::string& path, std::string name);

  /**
   * The vector pack name registered for `path` (case-insensitive), or empty.
   */
  [[nodiscard]] std::string FindVecSource(std::string_view path);
} // namespace moho::uiart

// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Reads the pictures that the game writes with SCFA_GAL_DUMP_DIR during a scripted scene, for scfa_frames (Main.cpp).
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace scfa::frames
{
  /**
   * Red, green and blue.
   */
  using Pixel = std::array<std::uint8_t, 3>;

  /**
   * Part of a picture, in pixels from its top left corner; `right` and `bottom` are the first ones outside.
   */
  struct Area
  {
    int left;
    int top;
    int right;
    int bottom;
  };

  class Picture
  {
  public:
    Picture(int width, int height);

    [[nodiscard]] int Width() const noexcept
    {
      return width;
    }
    [[nodiscard]] int Height() const noexcept
    {
      return height;
    }
    [[nodiscard]] Pixel& At(int x, int y);
    [[nodiscard]] const Pixel& At(int x, int y) const;

    /**
     * That part of it; what lies outside the picture is black.
     */
    [[nodiscard]] Picture Part(const Area& area) const;

    /**
     * It with `times` as many pixels a side: each is the mean of the ones it covers.
     */
    [[nodiscard]] Picture Scaled(double times) const;

    bool operator==(const Picture&) const = default;

  private:
    int width;
    int height;
    std::vector<Pixel> pixels;
  };

  /**
   * An uncompressed picture of 24 or 32 bits a pixel, as the game writes them, or nothing.
   */
  [[nodiscard]] std::optional<Picture> ReadBmp(const std::filesystem::path& path);

  /**
   * `picture` as the bytes of a PNG file.
   */
  [[nodiscard]] std::vector<std::uint8_t> PngOf(const Picture& picture);

  /**
   * The number of the step that a picture shows, from the square that tests/featab/featab_camera.lua draws in its
   * corner. Nothing while the view changes, and for a file that is no such picture.
   */
  [[nodiscard]] std::optional<int> StepOf(const std::filesystem::path& bmp);

  /**
   * The names of the steps in the text of a tests/featab/steps_*.lua, in order.
   */
  [[nodiscard]] std::vector<std::string> StepNames(std::string_view lua);

  /**
   * The last picture of each step in `folder`, by the number of the step less one. An empty path: the step has none.
   */
  [[nodiscard]] std::vector<std::filesystem::path>
  LastOfEachStep(const std::filesystem::path& folder, std::size_t steps);

  struct Difference
  {
    double mean;    // of all colours of all pixels, in levels of 255
    double visible; // percent of the pixels that differ by more than 8 levels
    int largest;    // of one colour of one pixel
  };

  /**
   * How far two pictures of one size are apart.
   */
  [[nodiscard]] Difference Compare(const Picture& a, const Picture& b);

  using Light = std::array<double, 3>;

  /**
   * The light that a scene got near a point: how much brighter each colour is than without it, so the colour of the
   * ground doesn't count.
   */
  struct AddedLight
  {
    int x; // where it is strongest
    int y;
    Light strongest;
    Light mean;
  };

  /**
   * The light within `radius` pixels of (x, y), in `lit` against the mean of `quiet`: the same view without it, more
   * than once when clouds move over it. Nothing when that lies outside the picture.
   */
  [[nodiscard]] std::optional<AddedLight>
  LightAround(const Picture& lit, std::span<const Picture> quiet, int x, int y, int radius);
} // namespace scfa::frames

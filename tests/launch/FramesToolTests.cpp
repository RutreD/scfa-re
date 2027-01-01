// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// tools/frames: the pictures of a scripted scene are found, cut, compared and measured.
#include <chrono>
#include <fstream>
#include <string>

#include <gtest/gtest.h>

#include "../../tools/frames/Frames.h"

namespace
{
  using namespace scfa::frames;
  namespace fs = std::filesystem;

  constexpr Pixel kGrey{100, 100, 100};

  [[nodiscard]] Picture Filled(
    const int width,
    const int height,
    const Pixel& pixel
  )
  {
    Picture picture(width, height);
    for (int y = 0; y < height; ++y) {
      for (int x = 0; x < width; ++x) {
        picture.At(x, y) = pixel;
      }
    }
    return picture;
  }

  /**
   * `picture` as the game writes it; `bytes` a pixel, and from the bottom line up as BMP files mostly are.
   */
  void WriteBmp(
    const fs::path& path,
    const Picture& picture,
    const int bytes,
    const bool topDown
  )
  {
    std::string text = "BM";
    const auto number = [&text](const std::uint32_t value, const int count) {
      for (int index = 0; index < count; ++index) {
        text += static_cast<char>(value >> (8 * index));
      }
    };
    number(0, 8);
    number(54, 4);
    number(40, 4);
    number(static_cast<std::uint32_t>(picture.Width()), 4);
    number(static_cast<std::uint32_t>(topDown ? -picture.Height() : picture.Height()), 4);
    number(1, 2);
    number(static_cast<std::uint32_t>(bytes * 8), 2);
    number(0, 24);
    for (int line = 0; line < picture.Height(); ++line) {
      const int y = topDown ? line : picture.Height() - 1 - line;
      for (int x = 0; x < picture.Width(); ++x) {
        const Pixel& pixel = picture.At(x, y);
        for (const std::size_t colour : {2U, 1U, 0U}) {
          text += static_cast<char>(pixel[colour]);
        }
        text.append(static_cast<std::size_t>(bytes - 3), '\xFF');
      }
      text.append(static_cast<std::size_t>((4 - picture.Width() * bytes % 4) % 4), '\0');
    }
    std::ofstream(path, std::ios::binary) << text;
  }

  class FramesTool : public testing::Test
  {
  protected:
    void SetUp() override
    {
      folder = fs::temp_directory_path() /
        ("scfa_frames_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
      fs::create_directories(folder);
    }
    void TearDown() override
    {
      std::error_code error;
      fs::remove_all(folder, error);
    }

    fs::path folder;
  };

  TEST_F(
    FramesTool,
    ReadsAPictureAsItWasWritten
  )
  {
    Picture picture = Filled(5, 3, kGrey);
    picture.At(4, 0) = {1, 2, 3};
    picture.At(0, 2) = {250, 251, 252};
    for (const int bytes : {3, 4}) {
      for (const bool topDown : {false, true}) {
        WriteBmp(folder / "a.bmp", picture, bytes, topDown);
        const std::optional<Picture> read = ReadBmp(folder / "a.bmp");
        ASSERT_TRUE(read) << bytes << " bytes, from the top " << topDown;
        EXPECT_EQ(*read, picture) << bytes << " bytes, from the top " << topDown;
      }
    }
    fs::resize_file(folder / "a.bmp", 60);
    EXPECT_FALSE(ReadBmp(folder / "a.bmp")) << "a file that ends early";
    std::ofstream(folder / "b.bmp") << "no picture";
    EXPECT_FALSE(ReadBmp(folder / "b.bmp"));
    EXPECT_FALSE(ReadBmp(folder / "none.bmp"));
  }

  TEST_F(
    FramesTool,
    FindsTheLastPictureOfEachStep
  )
  {
    const std::vector<std::string> names =
      StepNames("AB_STEPS = {\n  { 'off', 2 },\n  { 'on', 3 },\n  { 'more', 3 },\n}");
    ASSERT_EQ(names, (std::vector<std::string>{"off", "on", "more"}));
    const auto write = [&](const char* const name, const Pixel& corner) {
      WriteBmp(folder / name, Filled(8, 8, corner), 3, false);
    };
    write("frame_01.bmp", {0, 255, 0});
    write("frame_02.bmp", {3, 252, 2}); // colours of a 16-bit surface
    write("frame_03.bmp", {0, 0, 0});   // the view changes
    write("frame_04.bmp", {33, 255, 0});
    write("frame_05.bmp", {33, 255, 33}); // step 10, which this list doesn't have
    const std::vector<fs::path> last = LastOfEachStep(folder, names.size());
    ASSERT_EQ(last.size(), 3U);
    EXPECT_EQ(last[0].filename(), "frame_02.bmp");
    EXPECT_EQ(last[1].filename(), "frame_04.bmp");
    EXPECT_TRUE(last[2].empty());
    EXPECT_EQ(StepOf(folder / "frame_05.bmp"), 10);
  }

  TEST(
    FramesToolPictures,
    AreCutScaledAndCompared
  )
  {
    Picture a = Filled(4, 4, kGrey);
    Picture b = a;
    b.At(1, 1) = {100, 100, 148};
    b.At(2, 1) = {105, 100, 100};
    const Difference difference = Compare(a, b);
    EXPECT_EQ(difference.largest, 48);
    EXPECT_DOUBLE_EQ(difference.visible, 100.0 / 16.0);
    EXPECT_DOUBLE_EQ(difference.mean, 53.0 / 48.0);

    const Picture part = b.Part({1, 1, 3, 2});
    EXPECT_EQ(part.Width(), 2);
    EXPECT_EQ(part.Height(), 1);
    EXPECT_EQ(part.At(0, 0), (Pixel{100, 100, 148}));
    EXPECT_EQ(b.Part({3, 3, 5, 5}).At(1, 1), (Pixel{0, 0, 0})) << "outside the picture";

    const Picture half = b.Scaled(0.5);
    EXPECT_EQ(half.Width(), 2);
    EXPECT_EQ(half.At(0, 0), (Pixel{100, 100, 112}));
    const Picture twice = b.Scaled(2.0);
    EXPECT_EQ(twice.Width(), 8);
    EXPECT_EQ(twice.At(3, 2), (Pixel{100, 100, 148}));
  }

  TEST(
    FramesToolPictures,
    MeasureTheLightThatWasAdded
  )
  {
    Picture lit = Filled(20, 20, kGrey);
    lit.At(12, 10) = {150, 125, 100};
    const std::vector<Picture> quiet{Filled(20, 20, {90, 90, 90}), Filled(20, 20, {110, 110, 110})};
    const std::optional<AddedLight> light = LightAround(lit, quiet, 10, 10, 2);
    ASSERT_TRUE(light);
    EXPECT_EQ(light->x, 12);
    EXPECT_EQ(light->y, 10);
    EXPECT_DOUBLE_EQ(light->strongest[0], 0.5);
    EXPECT_DOUBLE_EQ(light->strongest[1], 0.25);
    EXPECT_DOUBLE_EQ(light->strongest[2], 0.0);
    EXPECT_NEAR(light->mean[0], 0.5 / 13.0, 1e-12); // 13 pixels lie within 2 of a point
    EXPECT_FALSE(LightAround(lit, quiet, 40, 40, 2));
  }

  /**
   * The bytes of a 1x1 picture, whose sums (CRC-32 of each part, Adler-32 of the pixels) other programs worked out.
   */
  TEST(
    FramesToolPictures,
    AreWrittenAsPng
  )
  {
    const std::vector<std::uint8_t> png = PngOf(Filled(1, 1, {255, 0, 0}));
    const std::vector<std::uint8_t> expected{0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0x00, 0x00, 0x00, 0x0D,
                                             0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01,
                                             0x08, 0x02, 0x00, 0x00, 0x00, 0x90, 0x77, 0x53, 0xDE, 0x00, 0x00, 0x00,
                                             0x0F, 0x49, 0x44, 0x41, 0x54, 0x78, 0x01, 0x01, 0x04, 0x00, 0xFB, 0xFF,
                                             0x00, 0xFF, 0x00, 0x00, 0x03, 0x01, 0x01, 0x00, 0x8D, 0x1D, 0xE5, 0x82,
                                             0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4E, 0x44, 0xAE, 0x42, 0x60, 0x82};
    EXPECT_EQ(png, expected);
  }
} // namespace

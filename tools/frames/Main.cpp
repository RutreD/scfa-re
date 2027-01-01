// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// scfa_frames: compares the pictures that a scripted scene left in SCFA_GAL_DUMP_DIR (tests/featab/README.md).
#include "Frames.h"

#include <algorithm>
#include <charconv>
#include <cstdio>
#include <format>
#include <fstream>
#include <iterator>
#include <print>

namespace
{
  using namespace scfa::frames;
  namespace fs = std::filesystem;

  constexpr const char* kUsage =
    "scfa_frames strip <folder> <steps.lua> <out.png> <left,top,right,bottom|full> <scale> <step>...\n"
    "    the last picture of each step, cut out and side by side, and how far each is from the first\n"
    "scfa_frames light <with.bmp> <without.bmp>[,<without.bmp>...] <name>:<x>:<y>[:<radius>]...\n"
    "    the light that was added around points of a picture, in shares of what was there\n";

  [[nodiscard]] std::vector<std::string> Split(
    const std::string_view text,
    const char at
  )
  {
    std::vector<std::string> parts(1);
    for (const char letter : text) {
      if (letter == at) {
        parts.emplace_back();
      } else {
        parts.back() += letter;
      }
    }
    return parts;
  }

  template <class T>
  [[nodiscard]] std::optional<T> NumberOf(
    const std::string_view text
  )
  {
    T value{};
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    return error == std::errc{} && end == text.data() + text.size() ? std::optional(value) : std::nullopt;
  }

  [[nodiscard]] int Fail(
    const std::string& what
  )
  {
    std::println(stderr, "scfa_frames: {}", what);
    return 2;
  }

  [[nodiscard]] std::optional<Area> AreaOf(
    const std::string_view text
  )
  {
    const std::vector<std::string> parts = Split(text, ',');
    std::array<int, 4> sides{};
    if (parts.size() != sides.size()) {
      return std::nullopt;
    }
    for (std::size_t side = 0; side < sides.size(); ++side) {
      const std::optional<int> value = NumberOf<int>(parts[side]);
      if (!value || *value < 0) {
        return std::nullopt;
      }
      sides[side] = *value;
    }
    return sides[2] > sides[0] && sides[3] > sides[1] ? std::optional(Area{sides[0], sides[1], sides[2], sides[3]})
                                                      : std::nullopt;
  }

  int Strip(
    const std::vector<std::string>& words
  )
  {
    if (words.size() < 6) {
      return Fail(kUsage);
    }
    std::ifstream file(words[1], std::ios::binary);
    const std::string lua(std::istreambuf_iterator<char>(file), {});
    const std::vector<std::string> names = StepNames(lua);
    if (names.empty()) {
      return Fail(words[1] + " names no steps");
    }
    const std::optional<Area> area = AreaOf(words[3]);
    if (!area && words[3] != "full") {
      return Fail(words[3] + " is no area: left,top,right,bottom or full");
    }
    const std::optional<double> scale = NumberOf<double>(words[4]);
    if (!scale || *scale <= 0.0 || *scale > 16.0) {
      return Fail(words[4] + " is no scale from 0 to 16");
    }
    const std::vector<fs::path> last = LastOfEachStep(words[0], names.size());
    std::vector<Picture> pictures;
    for (std::size_t index = 5; index < words.size(); ++index) {
      const auto at = std::ranges::find(names, words[index]);
      const fs::path path = at == names.end() ? fs::path() : last[static_cast<std::size_t>(at - names.begin())];
      const std::optional<Picture> whole = path.empty() ? std::nullopt : ReadBmp(path);
      if (!whole) {
        return Fail("no picture of the step " + words[index] + " in " + words[0]);
      }
      pictures.push_back(area ? whole->Part(*area) : *whole);
      if (pictures.back().Width() != pictures[0].Width() || pictures.back().Height() != pictures[0].Height()) {
        return Fail("the step " + words[index] + " has another size than " + words[5]);
      }
    }

    std::vector<Picture> shown;
    for (const Picture& picture : pictures) {
      shown.push_back(picture.Scaled(*scale));
    }
    constexpr int kGap = 4;
    const int width = shown[0].Width();
    Picture sheet(static_cast<int>(shown.size()) * (width + kGap) - kGap, shown[0].Height());
    for (int y = 0; y < sheet.Height(); ++y) {
      for (int x = width; x < sheet.Width(); ++x) {
        sheet.At(x, y) = {255, 255, 255};
      }
    }
    for (std::size_t index = 0; index < shown.size(); ++index) {
      for (int y = 0; y < sheet.Height(); ++y) {
        for (int x = 0; x < width; ++x) {
          sheet.At(static_cast<int>(index) * (width + kGap) + x, y) = shown[index].At(x, y);
        }
      }
    }
    const std::vector<std::uint8_t> png = PngOf(sheet);
    std::ofstream out(words[2], std::ios::binary);
    if (!out.write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size())).flush()) {
      return Fail("can't write " + words[2]);
    }
    std::print("{}, from the left:", words[2]);
    for (std::size_t index = 5; index < words.size(); ++index) {
      std::print(" {}", words[index]);
    }
    std::println("");
    for (std::size_t index = 1; index < pictures.size(); ++index) {
      const Difference difference = Compare(pictures[0], pictures[index]);
      std::println(
        "{} against {}: {:.3f} of 255 levels apart on average, {:.2f} % of the pixels by more than 8, {} at most",
        words[5 + index],
        words[5],
        difference.mean,
        difference.visible,
        difference.largest
      );
    }
    return 0;
  }

  int ShowLight(
    const std::vector<std::string>& words
  )
  {
    if (words.size() < 3) {
      return Fail(kUsage);
    }
    const std::optional<Picture> lit = ReadBmp(words[0]);
    if (!lit) {
      return Fail("can't read " + words[0]);
    }
    std::vector<Picture> quiet;
    for (const std::string& path : Split(words[1], ',')) {
      const std::optional<Picture> picture = ReadBmp(path);
      if (!picture || picture->Width() != lit->Width() || picture->Height() != lit->Height()) {
        return Fail(path + " can't be read or has another size than " + words[0]);
      }
      quiet.push_back(*picture);
    }
    for (std::size_t index = 2; index < words.size(); ++index) {
      const std::vector<std::string> parts = Split(words[index], ':');
      const std::optional<int> x = parts.size() > 2 ? NumberOf<int>(parts[1]) : std::nullopt;
      const std::optional<int> y = parts.size() > 2 ? NumberOf<int>(parts[2]) : std::nullopt;
      const std::optional<int> radius = parts.size() > 3 ? NumberOf<int>(parts[3]) : std::optional(70);
      if (!x || !y || !radius || *radius < 0 || *radius > 8192 || parts.size() > 4) {
        return Fail(words[index] + " is no point: name:x:y or name:x:y:radius");
      }
      const std::optional<AddedLight> light = LightAround(*lit, quiet, *x, *y, *radius);
      if (!light) {
        return Fail(parts[0] + " lies outside the picture");
      }
      const auto text = [](const Light& value) {
        const double most = std::max({value[0], value[1], value[2]});
        const double by = most > 0.0 ? most : 1.0;
        return std::format(
          "{:.3f} {:.3f} {:.3f} (colour {:.2f} {:.2f} {:.2f})",
          value[0],
          value[1],
          value[2],
          value[0] / by,
          value[1] / by,
          value[2] / by
        );
      };
      std::println(
        "{}: strongest at {},{}: {}; on average {}",
        parts[0],
        light->x,
        light->y,
        text(light->strongest),
        text(light->mean)
      );
    }
    return 0;
  }
} // namespace

int main(
  const int argc,
  char** const argv
)
{
  const std::vector<std::string> words(argv + std::min(argc, 2), argv + argc);
  const std::string_view command = argc > 1 ? argv[1] : "";
  if (command == "strip") {
    return Strip(words);
  }
  if (command == "light") {
    return ShowLight(words);
  }
  std::print("{}", kUsage);
  return command == "--help" ? 0 : 2;
}

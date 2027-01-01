// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "Frames.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <regex>

namespace scfa::frames
{
  namespace fs = std::filesystem;

  namespace
  {
    constexpr std::size_t kHeadBytes = 54;
    constexpr int kLargestSide = 32768;

    [[nodiscard]] std::uint32_t Little(
      const std::span<const std::uint8_t> bytes,
      const std::size_t at,
      const std::size_t count
    )
    {
      std::uint32_t value = 0;
      for (std::size_t index = count; index-- > 0;) {
        value = value << 8U | bytes[at + index];
      }
      return value;
    }

    /**
     * An open BMP file: where each pixel lies in it.
     */
    class BmpFile
    {
    public:
      explicit BmpFile(
        const fs::path& path
      )
        : file(path, std::ios::binary)
      {
        std::array<std::uint8_t, kHeadBytes> head{};
        if (!file.read(reinterpret_cast<char*>(head.data()), head.size()) || head[0] != 'B' || head[1] != 'M') {
          return;
        }
        first = Little(head, 10, 4);
        width = static_cast<std::int32_t>(Little(head, 18, 4));
        const auto lines = static_cast<std::int32_t>(Little(head, 22, 4)); // below 0: from the top down
        topDown = lines < 0;
        pixelBytes = Little(head, 28, 2) / 8;
        const std::uint32_t compression = Little(head, 30, 4);
        const bool plain = compression == 0 || (compression == 3 && pixelBytes == 4);
        if (
          !plain || (pixelBytes != 3 && pixelBytes != 4) || width <= 0 || width > kLargestSide || lines == 0 ||
          lines < -kLargestSide || lines > kLargestSide
        ) {
          return;
        }
        height = topDown ? -lines : lines;
        lineBytes = (static_cast<std::size_t>(width) * pixelBytes + 3) / 4 * 4;
        good = true;
      }

      /**
       * `count` pixels of a line, from `x` on.
       */
      [[nodiscard]] bool Read(
        const int x,
        const int y,
        const std::span<Pixel> into
      )
      {
        if (!good || x < 0 || y < 0 || y >= height || static_cast<std::size_t>(x) + into.size() > SizeOf(width)) {
          return false;
        }
        buffer.resize(into.size() * pixelBytes);
        const std::size_t line = SizeOf(topDown ? y : height - 1 - y);
        file.seekg(static_cast<std::streamoff>(first + line * lineBytes + SizeOf(x) * pixelBytes));
        if (!file.read(reinterpret_cast<char*>(buffer.data()), static_cast<std::streamsize>(buffer.size()))) {
          return false;
        }
        for (std::size_t index = 0; index < into.size(); ++index) {
          const std::uint8_t* const from = &buffer[index * pixelBytes]; // blue comes first
          into[index] = {from[2], from[1], from[0]};
        }
        return true;
      }

      bool good = false;
      int width = 0;
      int height = 0;

    private:
      [[nodiscard]] static std::size_t SizeOf(
        const int value
      )
      {
        return static_cast<std::size_t>(value);
      }

      std::ifstream file;
      std::vector<std::uint8_t> buffer;
      std::size_t first = 0;
      std::size_t lineBytes = 0;
      std::size_t pixelBytes = 0;
      bool topDown = false;
    };

    void Big(
      std::vector<std::uint8_t>& out,
      const std::uint32_t value
    )
    {
      for (const unsigned shift : {24U, 16U, 8U, 0U}) {
        out.push_back(static_cast<std::uint8_t>(value >> shift));
      }
    }

    void Chunk(
      std::vector<std::uint8_t>& out,
      const std::string_view kind,
      const std::span<const std::uint8_t> bytes
    )
    {
      Big(out, static_cast<std::uint32_t>(bytes.size()));
      const std::size_t from = out.size();
      out.insert(out.end(), kind.begin(), kind.end());
      out.insert(out.end(), bytes.begin(), bytes.end());
      std::uint32_t crc = 0xFFFFFFFFU;
      for (std::size_t index = from; index < out.size(); ++index) {
        crc ^= out[index];
        for (int bit = 0; bit < 8; ++bit) {
          crc = (crc & 1U) != 0U ? crc >> 1U ^ 0xEDB88320U : crc >> 1U;
        }
      }
      Big(out, ~crc);
    }
  } // namespace

  Picture::Picture(
    const int width,
    const int height
  )
    : width(width)
    , height(height)
    , pixels(static_cast<std::size_t>(width) * static_cast<std::size_t>(height))
  {}

  Pixel& Picture::At(
    const int x,
    const int y
  )
  {
    return pixels.at(static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x));
  }

  const Pixel& Picture::At(
    const int x,
    const int y
  ) const
  {
    return pixels.at(static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x));
  }

  Picture Picture::Part(
    const Area& area
  ) const
  {
    Picture part(area.right - area.left, area.bottom - area.top);
    for (int y = std::max(0, -area.top); y < part.height && area.top + y < height; ++y) {
      for (int x = std::max(0, -area.left); x < part.width && area.left + x < width; ++x) {
        part.At(x, y) = At(area.left + x, area.top + y);
      }
    }
    return part;
  }

  Picture Picture::Scaled(
    const double times
  ) const
  {
    Picture scaled(
      std::max(1, static_cast<int>(std::lround(width * times))),
      std::max(1, static_cast<int>(std::lround(height * times)))
    );
    const auto covered = [](const int index, const int of, const int from) {
      const int first = static_cast<int>(static_cast<std::int64_t>(index) * from / of);
      const int last = static_cast<int>(static_cast<std::int64_t>(index + 1) * from / of);
      return std::pair(first, std::max(first + 1, last));
    };
    for (int y = 0; y < scaled.height; ++y) {
      const auto [top, bottom] = covered(y, scaled.height, height);
      for (int x = 0; x < scaled.width; ++x) {
        const auto [left, right] = covered(x, scaled.width, width);
        std::array<int, 3> sum{};
        for (int line = top; line < bottom; ++line) {
          for (int column = left; column < right; ++column) {
            for (std::size_t colour = 0; colour < 3; ++colour) {
              sum[colour] += At(column, line)[colour];
            }
          }
        }
        const int count = (bottom - top) * (right - left);
        for (std::size_t colour = 0; colour < 3; ++colour) {
          scaled.At(x, y)[colour] = static_cast<std::uint8_t>((sum[colour] + count / 2) / count);
        }
      }
    }
    return scaled;
  }

  std::optional<Picture> ReadBmp(
    const fs::path& path
  )
  {
    BmpFile file(path);
    if (!file.good) {
      return std::nullopt;
    }
    Picture picture(file.width, file.height);
    for (int y = 0; y < file.height; ++y) {
      if (!file.Read(0, y, std::span(&picture.At(0, y), static_cast<std::size_t>(file.width)))) {
        return std::nullopt;
      }
    }
    return picture;
  }

  std::vector<std::uint8_t> PngOf(
    const Picture& picture
  )
  {
    std::vector<std::uint8_t> lines;
    for (int y = 0; y < picture.Height(); ++y) {
      lines.push_back(0); // the line as it is, without a filter
      for (int x = 0; x < picture.Width(); ++x) {
        const Pixel& pixel = picture.At(x, y);
        lines.insert(lines.end(), pixel.begin(), pixel.end());
      }
    }
    // Stored, not compressed: whoever looks at the picture does not mind, and no library is needed.
    constexpr std::size_t kBlock = 65535;
    std::vector<std::uint8_t> packed{0x78, 0x01};
    for (std::size_t at = 0; at < lines.size(); at += kBlock) {
      const std::size_t size = std::min(kBlock, lines.size() - at);
      packed.push_back(at + size == lines.size() ? 1 : 0);
      for (const std::size_t word : {size, ~size}) {
        packed.push_back(static_cast<std::uint8_t>(word));
        packed.push_back(static_cast<std::uint8_t>(word >> 8U));
      }
      const auto from = lines.begin() + static_cast<std::ptrdiff_t>(at);
      packed.insert(packed.end(), from, from + static_cast<std::ptrdiff_t>(size));
    }
    std::uint32_t low = 1;
    std::uint32_t high = 0;
    for (const std::uint8_t byte : lines) {
      low = (low + byte) % 65521U;
      high = (high + low) % 65521U;
    }
    Big(packed, high << 16U | low);

    std::vector<std::uint8_t> png{0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    std::vector<std::uint8_t> head;
    Big(head, static_cast<std::uint32_t>(picture.Width()));
    Big(head, static_cast<std::uint32_t>(picture.Height()));
    head.insert(head.end(), {8, 2, 0, 0, 0}); // 8 bits of red, green and blue
    Chunk(png, "IHDR", head);
    Chunk(png, "IDAT", packed);
    Chunk(png, "IEND", {});
    return png;
  }

  std::optional<int> StepOf(
    const fs::path& bmp
  )
  {
    BmpFile file(bmp);
    std::array<Pixel, 1> mark{};
    if (!file.Read(3, 3, mark) || mark[0][1] <= 200) {
      return std::nullopt;
    }
    const auto digit = [](const std::uint8_t level) {
      return static_cast<int>(std::lround(level / 33.0));
    };
    return 1 + digit(mark[0][0]) + 8 * digit(mark[0][2]);
  }

  std::vector<std::string> StepNames(
    const std::string_view lua
  )
  {
    static const std::regex kStep(R"(\{ '(\w+)',)");
    std::vector<std::string> names;
    for (std::cregex_iterator at(lua.data(), lua.data() + lua.size(), kStep), end; at != end; ++at) {
      names.push_back((*at)[1]);
    }
    return names;
  }

  std::vector<fs::path> LastOfEachStep(
    const fs::path& folder,
    const std::size_t steps
  )
  {
    std::vector<fs::path> pictures;
    std::error_code error;
    for (const fs::directory_entry& entry : fs::directory_iterator(folder, error)) {
      if (entry.path().extension() == ".bmp") {
        pictures.push_back(entry.path());
      }
    }
    std::sort(pictures.begin(), pictures.end()); // their names count up
    std::vector<fs::path> last(steps);
    for (const fs::path& path : pictures) {
      const std::optional<int> step = StepOf(path);
      if (step && static_cast<std::size_t>(*step) <= steps) {
        last[static_cast<std::size_t>(*step) - 1] = path;
      }
    }
    return last;
  }

  Difference Compare(
    const Picture& a,
    const Picture& b
  )
  {
    double sum = 0.0;
    std::size_t visible = 0;
    int largest = 0;
    for (int y = 0; y < a.Height(); ++y) {
      for (int x = 0; x < a.Width(); ++x) {
        int most = 0;
        for (std::size_t colour = 0; colour < 3; ++colour) {
          const int apart = std::abs(a.At(x, y)[colour] - b.At(x, y)[colour]);
          sum += apart;
          most = std::max(most, apart);
        }
        largest = std::max(largest, most);
        visible += most > 8 ? 1U : 0U;
      }
    }
    const double pixels = static_cast<double>(a.Width()) * a.Height();
    return {sum / (3.0 * pixels), 100.0 * static_cast<double>(visible) / pixels, largest};
  }

  std::optional<AddedLight> LightAround(
    const Picture& lit,
    const std::span<const Picture> quiet,
    const int x,
    const int y,
    const int radius
  )
  {
    std::optional<AddedLight> found;
    Light sum{};
    double most = -1.0;
    std::size_t count = 0;
    for (int line = std::max(0, y - radius); line <= std::min(lit.Height() - 1, y + radius); ++line) {
      for (int column = std::max(0, x - radius); column <= std::min(lit.Width() - 1, x + radius); ++column) {
        if ((column - x) * (column - x) + (line - y) * (line - y) > radius * radius) {
          continue;
        }
        Light here{};
        for (std::size_t colour = 0; colour < 3; ++colour) {
          double without = 0.0;
          for (const Picture& picture : quiet) {
            without += picture.At(column, line)[colour];
          }
          without /= static_cast<double>(quiet.size());
          here[colour] = std::max(0.0, lit.At(column, line)[colour] / std::max(without, 8.0) - 1.0);
          sum[colour] += here[colour];
        }
        ++count;
        if (const double all = here[0] + here[1] + here[2]; all > most) {
          most = all;
          found = AddedLight{column, line, here, {}};
        }
      }
    }
    if (found) {
      for (std::size_t colour = 0; colour < 3; ++colour) {
        found->mean[colour] = sum[colour] / static_cast<double>(count);
      }
    }
    return found;
  }
} // namespace scfa::frames

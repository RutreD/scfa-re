// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/render/mappicture/MapPictureFile.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <type_traits>

#include "moho/terrain/StratumMaskRange.h"
#include "scfa/gal/backends/common/BlockCompression.h"

namespace moho::mappicture
{
  namespace
  {
    /**
     * Reads on through a file's bytes; past the end everything reads as nothing and Good() turns false for good.
     */
    class Bytes
    {
    public:
      explicit Bytes(
        const std::span<const char> bytes
      )
        : mBytes(bytes)
      {}

      [[nodiscard]] bool Good() const noexcept
      {
        return mGood;
      }

      std::span<const char> Take(
        const std::uint64_t count
      )
      {
        if (!mGood || count > mBytes.size() - mAt) {
          mGood = false;
          return {};
        }
        const std::span<const char> taken = mBytes.subspan(mAt, static_cast<std::size_t>(count));
        mAt += static_cast<std::size_t>(count);
        return taken;
      }

      template <typename T>
      T Value()
      {
        static_assert(std::is_trivially_copyable_v<T>);
        T value{};
        if (const std::span<const char> taken = Take(sizeof(T)); !taken.empty()) {
          std::memcpy(&value, taken.data(), sizeof(T));
        }
        return value;
      }

      template <std::size_t N>
      void Floats(
        float (&out)[N]
      )
      {
        for (float& value : out) {
          value = Value<float>();
        }
      }

      /**
       * Up to its closing 0.
       */
      std::string String()
      {
        const std::span<const char> rest = mBytes.subspan(mAt);
        const auto end = std::find(rest.begin(), rest.end(), '\0');
        if (!mGood || end == rest.end()) {
          mGood = false;
          return {};
        }
        std::string text(rest.begin(), end);
        mAt += text.size() + 1;
        return text;
      }

      /**
       * Its size, then so many bytes.
       */
      std::span<const char> Sized()
      {
        return Take(Value<std::uint32_t>());
      }

      /**
       * How many records follow; none when that many can't fit in the rest, `least` bytes each.
       */
      std::uint32_t Count(
        const std::size_t least
      )
      {
        const std::int32_t count = Value<std::int32_t>();
        if (count > 0 && static_cast<std::uint64_t>(count) * least > mBytes.size() - mAt) {
          mGood = false;
        }
        return mGood && count > 0 ? static_cast<std::uint32_t>(count) : 0u;
      }

    private:
      std::span<const char> mBytes;
      std::size_t mAt = 0;
      bool mGood = true;
    };

    constexpr std::uint32_t kMapMagic = 0x1A70614Du; // "Map\x1A"
    constexpr std::uint32_t kPreviewMagic = 0xBEEFFEEDu;
    constexpr std::uint32_t kLeastVersion = 0x33u;

    [[nodiscard]] constexpr std::uint32_t FourCc(
      const char a,
      const char b,
      const char c,
      const char d
    )
    {
      return static_cast<std::uint32_t>(static_cast<unsigned char>(a)) |
        static_cast<std::uint32_t>(static_cast<unsigned char>(b)) << 8 |
        static_cast<std::uint32_t>(static_cast<unsigned char>(c)) << 16 |
        static_cast<std::uint32_t>(static_cast<unsigned char>(d)) << 24;
    }

    [[nodiscard]] std::span<const char> StoredPicture(
      Bytes& in
    )
    {
      if (in.Value<std::uint32_t>() != kPreviewMagic || in.Value<std::uint32_t>() < 2u) {
        return {};
      }
      in.Take(2 * sizeof(float));               // the map's size
      while (in.Value<std::uint16_t>() != 0) {} // its name
      const std::uint32_t tags = in.Count(2 * sizeof(std::uint32_t));
      in.Take(std::uint64_t{tags} * 2 * sizeof(std::uint32_t));
      return in.Sized();
    }

    void SkipWaterLook(
      Bytes& in
    )
    {
      in.Take(20 * sizeof(float));
      in.String();
      in.String();
      in.Take(4 * sizeof(float));
      for (int wave = 0; wave < 4; ++wave) {
        in.Take(2 * sizeof(float));
        in.String();
      }
    }

    void SkipWaves(
      Bytes& in,
      const std::uint32_t version
    )
    {
      const std::uint64_t floats = version > 51u ? 17u : 13u;
      for (std::uint32_t left = in.Count(2 + floats * sizeof(float)); left != 0 && in.Good(); --left) {
        in.String();
        in.String();
        in.Take(floats * sizeof(float));
      }
    }

    void ReadLayers(
      Bytes& in,
      const std::uint32_t version,
      std::array<std::string, 1 + kMaskedLayers>& layers
    )
    {
      if (version < 54u) {
        in.String();
        in.Take(sizeof(std::uint32_t));
        for (std::size_t layer = 0; layer < 5; ++layer) {
          layers[layer] = in.String();
          in.String(); // its normals
          in.Take(2 * sizeof(float));
        }
        in.String(); // the uppermost, drawn over all of the ground alike
        in.String();
        in.Take(2 * sizeof(float));
        return;
      }
      for (std::size_t texture = 0; texture < 19; ++texture) {
        std::string path = in.String();
        in.Take(sizeof(float));
        if (texture < layers.size()) {
          layers[texture] = std::move(path);
        }
      }
    }

    void SkipDecals(
      Bytes& in
    )
    {
      in.Take(2 * sizeof(std::uint32_t));
      for (std::uint32_t left = in.Count(15 * sizeof(float)); left != 0 && in.Good(); --left) {
        in.Take(2 * sizeof(std::int32_t));
        for (std::uint32_t names = in.Count(sizeof(std::int32_t)); names != 0 && in.Good(); --names) {
          in.Sized();
        }
        in.Take(12 * sizeof(float));
      }
      for (std::uint32_t left = in.Count(9); left != 0 && in.Good(); --left) {
        in.Take(sizeof(std::int32_t));
        in.String();
        in.Take(std::uint64_t{in.Count(sizeof(std::int32_t))} * sizeof(std::int32_t));
      }
    }

    /**
     * Where a colour's byte lies in a pixel by its bit mask; false when it isn't a whole byte.
     */
    [[nodiscard]] bool ByteOf(
      const std::uint32_t mask,
      int& shift
    )
    {
      shift = mask == 0u ? 0 : std::countr_zero(mask);
      return mask == 0u || (shift % 8 == 0 && mask >> shift == 0xFFu);
    }
  } // namespace

  bool ReadDds(
    const std::span<const char> file,
    const int leastSide,
    Picture& out
  )
  {
    Bytes in(file);
    if (in.Value<std::uint32_t>() != FourCc('D', 'D', 'S', ' ') || in.Value<std::uint32_t>() != 124u) {
      return false;
    }
    in.Take(sizeof(std::uint32_t));
    const std::uint32_t height = in.Value<std::uint32_t>();
    const std::uint32_t width = in.Value<std::uint32_t>();
    in.Take(2 * sizeof(std::uint32_t));
    const std::uint32_t levels = std::max(in.Value<std::uint32_t>(), 1u);
    in.Take(11 * sizeof(std::uint32_t) + sizeof(std::uint32_t)); // reserved, and the pixel format's own size
    in.Take(sizeof(std::uint32_t));
    const std::uint32_t code = in.Value<std::uint32_t>();
    const std::uint32_t bits = in.Value<std::uint32_t>();
    std::uint32_t channels[4]{};
    for (std::uint32_t& channel : channels) {
      channel = in.Value<std::uint32_t>();
    }
    in.Take(5 * sizeof(std::uint32_t));
    if (!in.Good() || width == 0u || height == 0u || width > 16384u || height > 16384u || levels > 15u) {
      return false;
    }
    DXGI_FORMAT blocks = DXGI_FORMAT_UNKNOWN;
    if (code == FourCc('D', 'X', 'T', '1')) {
      blocks = DXGI_FORMAT_BC1_UNORM;
    } else if (code == FourCc('D', 'X', 'T', '3')) {
      blocks = DXGI_FORMAT_BC2_UNORM;
    } else if (code == FourCc('D', 'X', 'T', '5')) {
      blocks = DXGI_FORMAT_BC3_UNORM;
    }
    int shifts[4]{};
    if (blocks == DXGI_FORMAT_UNKNOWN) {
      if (code != 0u || bits != 32u) {
        return false;
      }
      for (int channel = 0; channel < 4; ++channel) {
        if (!ByteOf(channels[channel], shifts[channel])) {
          return false;
        }
      }
    }
    const std::uint32_t blockBytes = blocks == DXGI_FORMAT_BC1_UNORM ? 8u : 16u;
    std::uint32_t w = width;
    std::uint32_t h = height;
    for (std::uint32_t level = 0;; ++level) {
      const std::uint64_t pitch = blocks != DXGI_FORMAT_UNKNOWN ? std::uint64_t{(w + 3u) / 4u} * blockBytes
                                                                : std::uint64_t{w} * sizeof(std::uint32_t);
      const std::uint64_t rows = blocks != DXGI_FORMAT_UNKNOWN ? (h + 3u) / 4u : h;
      const std::span<const char> data = in.Take(pitch * rows);
      if (!in.Good()) {
        return false;
      }
      const std::uint32_t nextLeast = std::min(std::max(w / 2u, 1u), std::max(h / 2u, 1u));
      if (level + 1u < levels && nextLeast >= static_cast<std::uint32_t>(std::max(leastSide, 1))) {
        w = std::max(w / 2u, 1u);
        h = std::max(h / 2u, 1u);
        continue;
      }
      out.width = static_cast<int>(w);
      out.height = static_cast<int>(h);
      const std::size_t count = static_cast<std::size_t>(w) * h;
      out.pixels.resize(count);
      if (blocks != DXGI_FORMAT_UNKNOWN) {
        std::vector<std::uint8_t> rgba(count * 4);
        scfa::gal::imaging::DecodeBc123(blocks, data.data(), static_cast<std::size_t>(pitch), w, h, rgba.data());
        for (std::size_t i = 0; i < count; ++i) {
          const std::uint8_t* const texel = &rgba[i * 4];
          out.pixels[i] = static_cast<std::uint32_t>(texel[3]) << 24 | static_cast<std::uint32_t>(texel[0]) << 16 |
            static_cast<std::uint32_t>(texel[1]) << 8 | texel[2];
        }
        return true;
      }
      std::memcpy(out.pixels.data(), data.data(), count * sizeof(std::uint32_t));
      for (std::uint32_t& pixel : out.pixels) {
        const auto byte = [&](const int channel) {
          return channels[channel] == 0u ? 0u : pixel >> shifts[channel] & 0xFFu;
        };
        const std::uint32_t alpha = channels[3] == 0u ? 0xFFu : byte(3);
        pixel = alpha << 24 | byte(0) << 16 | byte(1) << 8 | byte(2);
      }
      return true;
    }
  }

  bool AverageColour(
    const std::span<const char> dds,
    std::array<float, 3>& rgb
  )
  {
    Picture small;
    if (!ReadDds(dds, 8, small)) {
      return false;
    }
    std::uint64_t sum[3]{};
    for (const std::uint32_t pixel : small.pixels) {
      sum[0] += pixel >> 16 & 0xFFu;
      sum[1] += pixel >> 8 & 0xFFu;
      sum[2] += pixel & 0xFFu;
    }
    for (std::size_t i = 0; i < 3; ++i) {
      rgb[i] = static_cast<float>(static_cast<double>(sum[i]) / static_cast<double>(small.pixels.size()));
    }
    return true;
  }

  bool ReadMapPictureFile(
    const std::span<const char> file,
    MapPictureFile& out
  )
  {
    Bytes in(file);
    if (in.Value<std::uint32_t>() != kMapMagic) {
      return false;
    }
    in.Take(sizeof(std::uint32_t));
    if (!ReadDds(StoredPicture(in), 1 << 14, out.stored)) {
      return false;
    }

    const std::uint32_t version = in.Value<std::uint32_t>();
    const std::uint32_t width = in.Value<std::uint32_t>();
    const std::uint32_t depth = in.Value<std::uint32_t>();
    const float heightScale = in.Value<float>();
    if (!in.Good() || version < kLeastVersion || width == 0u || depth == 0u || width > 0xFFFFu || depth > 0xFFFFu) {
      return false;
    }
    // Held against the file by Take, before memory is taken for them.
    const std::uint64_t heights = (std::uint64_t{width} + 1u) * (std::uint64_t{depth} + 1u);
    const std::span<const char> words = in.Take(heights * sizeof(std::uint16_t));
    if (!in.Good()) {
      return false;
    }
    out.width = static_cast<int>(width);
    out.depth = static_cast<int>(depth);
    out.heights.resize(static_cast<std::size_t>(heights));
    std::memcpy(out.heights.data(), words.data(), words.size());
    if (constexpr float kUsual = 1.0f / 128.0f; heightScale != kUsual && std::isfinite(heightScale)) {
      for (std::uint16_t& word : out.heights) {
        word = static_cast<std::uint16_t>(std::clamp(static_cast<float>(word) * heightScale * 128.0f, 0.0f, 65535.0f));
      }
    }

    if (version >= 0x36u) {
      in.Take(1);
    }
    out.shader = in.String();
    in.String(); // the background
    in.String(); // the sky
    if (version < 0x37u) {
      in.String();
    } else {
      for (std::uint32_t left = in.Count(2); left != 0 && in.Good(); --left) {
        in.String();
        in.String();
      }
    }
    out.multiplier = in.Value<float>();
    in.Floats(out.sunDirection);
    in.Floats(out.ambient);
    in.Floats(out.sunColour);
    in.Take(13 * sizeof(float)); // the shadows' and highlights' colours, the bloom, the fog
    out.water = in.Value<std::uint8_t>() != 0;
    out.waterLevel = in.Value<float>();
    in.Take(2 * sizeof(float));
    SkipWaterLook(in);
    SkipWaves(in, version);
    if (version >= 0x38u) {
      in.Take(6 * sizeof(std::uint32_t));
    }
    if (version >= 0x39u) {
      in.Take(sizeof(float));
    }
    ReadLayers(in, version, out.layers);
    SkipDecals(in);
    in.Take(2 * sizeof(std::uint32_t));
    for (std::uint32_t left = in.Count(sizeof(std::int32_t)); left != 0 && in.Good(); --left) {
      in.Sized();
    }
    const std::uint32_t masks = version >= 0x36u ? 2u : std::min(in.Count(sizeof(std::int32_t)), 1u);
    for (std::uint32_t mask = 0; mask < masks; ++mask) {
      if (!ReadDds(in.Sized(), 1 << 14, out.masks[mask])) {
        return false;
      }
    }
    return in.Good();
  }

  GroundColour::GroundColour(
    const MapPictureFile& file,
    const Colours& colours
  )
    : mFile(file)
  {
    std::copy(colours[0].begin(), colours[0].end(), mBase);
    const std::uint8_t halved = TERRAIN_RemappedStrata(file.shader);
    constexpr int kShifts[4] = {16, 8, 0, 24}; // red, green, blue, alpha
    for (std::size_t layer = 0; layer < kMaskedLayers; ++layer) {
      const Picture& mask = file.masks[layer / 4];
      const bool drawn = layer < 4 ||
        (TERRAIN_BlendsSecondMask(file.shader) && (layer < 7 || TERRAIN_EighthStratumIsLayer(file.shader)));
      if (!drawn || file.layers[1 + layer].empty() || mask.pixels.empty()) {
        continue;
      }
      Layer& made = mLayers.emplace_back();
      made.mask = &mask;
      made.shift = kShifts[layer % 4];
      made.halved = (halved >> layer & 1u) != 0u;
      std::copy(colours[1 + layer].begin(), colours[1 + layer].end(), made.colour);
    }
  }

  void GroundColour::At(
    const float x,
    const float z,
    float (&rgb)[3]
  ) const
  {
    std::copy(mBase, mBase + 3, rgb);
    // Both masks are read once for their four layers, between texels.
    const Picture* read = nullptr;
    std::uint32_t texels[4]{};
    float shares[4]{};
    for (const Layer& layer : mLayers) {
      if (layer.mask != read) {
        read = layer.mask;
        const auto place = [](const float at, const int extent, const int count, int& first, int& second) {
          const float t = std::clamp(
            at / static_cast<float>(extent) * static_cast<float>(count) - 0.5f, 0.0f, static_cast<float>(count - 1)
          );
          first = static_cast<int>(t);
          second = std::min(first + 1, count - 1);
          return t - static_cast<float>(first);
        };
        int x0 = 0;
        int x1 = 0;
        int z0 = 0;
        int z1 = 0;
        const float tx = place(x, mFile.width, read->width, x0, x1);
        const float tz = place(z, mFile.depth, read->height, z0, z1);
        const std::uint32_t* const row0 = read->pixels.data() + static_cast<std::size_t>(z0) * read->width;
        const std::uint32_t* const row1 = read->pixels.data() + static_cast<std::size_t>(z1) * read->width;
        texels[0] = row0[x0];
        texels[1] = row0[x1];
        texels[2] = row1[x0];
        texels[3] = row1[x1];
        shares[0] = (1.0f - tx) * (1.0f - tz);
        shares[1] = tx * (1.0f - tz);
        shares[2] = (1.0f - tx) * tz;
        shares[3] = tx * tz;
      }
      float share = 0.0f;
      for (int i = 0; i < 4; ++i) {
        share += static_cast<float>(texels[i] >> layer.shift & 0xFFu) * shares[i];
      }
      share /= 255.0f;
      if (layer.halved) {
        share = std::clamp(share * 2.0f - 1.0f, 0.0f, 1.0f);
      }
      for (int i = 0; i < 3; ++i) {
        rgb[i] += (layer.colour[i] - rgb[i]) * share;
      }
    }
  }
} // namespace moho::mappicture

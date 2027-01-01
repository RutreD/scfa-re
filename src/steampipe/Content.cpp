// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (issue #1355): see Content.h.

#include "steampipe/Content.h"

#include <algorithm>
#include <cstdlib>
#include <optional>

#include <lzma.h>
#include <zstd.h>

#include "mbedtls/aes.h"
#include "mbedtls/base64.h"
#include "mbedtls/sha1.h"
#include "online/Zip.h"
#include "steampipe/Wire.h"

namespace scfa::steam
{
  namespace
  {
    /**
     * The parts of a manifest, each behind its mark and its length.
     */
    constexpr std::uint32_t kFilesMark = 0x71F617D0U;
    constexpr std::uint32_t kAboutMark = 0x1F4812BEU;
    constexpr std::uint32_t kEndMark = 0x32C415ABU;
    /**
     * The largest manifest unpacked; Forged Alliance's are about 200 KB.
     */
    constexpr std::uint64_t kMostManifest = 256ULL << 20;
    constexpr std::size_t kAesBlock = 16;

    std::uint32_t U32(
      const std::string_view bytes,
      const std::size_t at
    )
    {
      std::uint32_t value = 0;
      for (std::size_t i = 4; i-- > 0;) {
        value = value << 8 | static_cast<unsigned char>(bytes[at + i]);
      }
      return value;
    }

    const unsigned char* Raw(
      const std::string_view bytes
    )
    {
      return reinterpret_cast<const unsigned char*>(bytes.data());
    }

    /**
     * A manifest's file name: base64 of the encrypted name, which ends in a NUL.
     */
    std::optional<std::string> OpenName(
      const std::string_view sealed,
      const DepotKey& key
    )
    {
      // Steam breaks long names into lines; Mbed TLS takes no line that ends in blanks, so all of them go.
      std::string text(sealed);
      std::erase_if(text, [](const char c) {
        return c == '\n' || c == '\r' || c == ' ' || c == '\0';
      });
      std::string bytes(text.size(), '\0');
      std::size_t size = 0;
      if (
        mbedtls_base64_decode(
          reinterpret_cast<unsigned char*>(bytes.data()), bytes.size(), &size, Raw(text), text.size()
        ) != 0
      ) {
        return std::nullopt;
      }
      bytes.resize(size);
      auto name = Decrypt(bytes, key);
      if (!name) {
        return std::nullopt;
      }
      return std::string(name->c_str());
    }

    std::optional<ManifestChunk> ReadChunk(
      const std::string_view message
    )
    {
      ManifestChunk chunk;
      bool named = false;
      std::uint64_t size = 0;
      std::uint64_t packed = 0;
      ProtoReader reader(message);
      ProtoField field;
      while (reader.Next(field)) {
        switch (field.field) {
        case 1:
          named = field.bytes.size() == chunk.sha.size();
          if (named) {
            std::ranges::copy(field.bytes, chunk.sha.begin());
          }
          break;
        case 3:
          chunk.offset = field.number;
          break;
        case 4:
          size = field.number;
          break;
        case 5:
          packed = field.number;
          break;
        default:
          break;
        }
      }
      if (reader.Broken() || !named || size == 0 || size > kMostChunk || packed > kMostChunk) {
        return std::nullopt;
      }
      chunk.size = static_cast<std::uint32_t>(size);
      chunk.packed = static_cast<std::uint32_t>(packed);
      return chunk;
    }

    std::optional<ManifestFile> ReadFile(
      const std::string_view message
    )
    {
      constexpr std::uint64_t kFolder = 0x40;
      constexpr std::uint64_t kLink = 0x200;
      ManifestFile file;
      ProtoReader reader(message);
      ProtoField field;
      while (reader.Next(field)) {
        switch (field.field) {
        case 1:
          file.path = field.bytes;
          break;
        case 2:
          file.size = field.number;
          break;
        case 3:
          file.plain = (field.number & (kFolder | kLink)) == 0;
          break;
        case 6: {
          auto chunk = ReadChunk(field.bytes);
          if (!chunk) {
            return std::nullopt;
          }
          file.chunks.push_back(*chunk);
          break;
        }
        default:
          break;
        }
      }
      if (reader.Broken()) {
        return std::nullopt;
      }
      return file;
    }

    /**
     * Whether the chunks fill the file from its start to its end, each byte once.
     */
    bool ChunksFill(
      ManifestFile& file
    )
    {
      std::ranges::sort(file.chunks, {}, &ManifestChunk::offset);
      std::uint64_t at = 0;
      for (const ManifestChunk& chunk : file.chunks) {
        if (chunk.offset != at || chunk.size > file.size - at) {
          return false;
        }
        at += chunk.size;
      }
      return at == file.size;
    }

    /**
     * LZMA as Steam's "VZa" chunks hold it: a header of 7 bytes, the 5 of LZMA's properties, the data, 10 at the end.
     */
    std::optional<std::string> OpenVzip(
      const std::string_view bytes,
      const std::uint32_t size
    )
    {
      constexpr std::size_t kHead = 7;
      constexpr std::size_t kProperties = 5;
      constexpr std::size_t kTail = 10;
      if (
        bytes.size() < kHead + kProperties + kTail || !bytes.ends_with("zv") || U32(bytes, bytes.size() - 6) != size
      ) {
        return std::nullopt;
      }
      lzma_filter filters[2] = {{LZMA_FILTER_LZMA1, nullptr}, {LZMA_VLI_UNKNOWN, nullptr}};
      if (lzma_properties_decode(&filters[0], nullptr, Raw(bytes) + kHead, kProperties) != LZMA_OK) {
        return std::nullopt;
      }
      // The window never needs more than the chunk; a damaged header could ask for 4 GB.
      auto* const options = static_cast<lzma_options_lzma*>(filters[0].options);
      options->dict_size = std::min(options->dict_size, std::max<std::uint32_t>(size, LZMA_DICT_SIZE_MIN));
      lzma_stream stream = LZMA_STREAM_INIT;
      std::string out(size, '\0');
      bool good = lzma_raw_decoder(&stream, filters) == LZMA_OK;
      if (good) {
        stream.next_in = Raw(bytes) + kHead + kProperties;
        stream.avail_in = bytes.size() - kHead - kProperties - kTail;
        stream.next_out = reinterpret_cast<std::uint8_t*>(out.data());
        stream.avail_out = out.size();
        const lzma_ret result = lzma_code(&stream, LZMA_RUN);
        good = (result == LZMA_OK || result == LZMA_STREAM_END) && stream.avail_out == 0;
      }
      lzma_end(&stream);
      std::free(options);
      return good ? std::optional(std::move(out)) : std::nullopt;
    }

    /**
     * Zstandard as Steam's "VSZa" chunks hold it: a header of 8 bytes, the data, 15 at the end.
     */
    std::optional<std::string> OpenVzstd(
      const std::string_view bytes,
      const std::uint32_t size
    )
    {
      constexpr std::size_t kHead = 8;
      constexpr std::size_t kTail = 15;
      if (bytes.size() < kHead + kTail || !bytes.ends_with("zsv")) {
        return std::nullopt;
      }
      std::string out(size, '\0');
      const std::size_t got =
        ZSTD_decompress(out.data(), out.size(), bytes.data() + kHead, bytes.size() - kHead - kTail);
      return ZSTD_isError(got) == 0 && got == size ? std::optional(std::move(out)) : std::nullopt;
    }
  } // namespace

  Sha1 Sha1Of(
    const std::string_view bytes
  )
  {
    Sha1 sha{};
    (void)mbedtls_sha1(Raw(bytes), bytes.size(), sha.data());
    return sha;
  }

  std::string Hex(
    const std::string_view bytes
  )
  {
    constexpr char kDigits[] = "0123456789abcdef";
    std::string out;
    out.reserve(bytes.size() * 2);
    for (const char c : bytes) {
      out.push_back(kDigits[static_cast<unsigned char>(c) >> 4]);
      out.push_back(kDigits[static_cast<unsigned char>(c) & 15U]);
    }
    return out;
  }

  std::string Hex(
    const Sha1& sha
  )
  {
    return Hex(std::string_view(reinterpret_cast<const char*>(sha.data()), sha.size()));
  }

  std::expected<std::string, std::string> Decrypt(
    const std::string_view sealed,
    const DepotKey& key
  )
  {
    if (sealed.size() < kAesBlock * 2 || sealed.size() % kAesBlock != 0) {
      return std::unexpected("encrypted data of a wrong length");
    }
    std::string plain(sealed.size() - kAesBlock, '\0');
    unsigned char start[kAesBlock];
    mbedtls_aes_context aes;
    mbedtls_aes_init(&aes);
    const bool opened = mbedtls_aes_setkey_dec(&aes, key.data(), static_cast<unsigned>(key.size() * 8)) == 0 &&
      mbedtls_aes_crypt_ecb(&aes, MBEDTLS_AES_DECRYPT, Raw(sealed), start) == 0 &&
      mbedtls_aes_crypt_cbc(
        &aes,
        MBEDTLS_AES_DECRYPT,
        plain.size(),
        start,
        Raw(sealed) + kAesBlock,
        reinterpret_cast<unsigned char*>(plain.data())
      ) == 0;
    mbedtls_aes_free(&aes);
    // PKCS#7: the last byte says how many bytes at the end only fill the last block.
    const auto padding = static_cast<unsigned char>(plain.back());
    if (!opened || padding == 0 || padding > kAesBlock) {
      return std::unexpected("encrypted data that the key does not open");
    }
    plain.resize(plain.size() - padding);
    return plain;
  }

  /**
   * Whether Windows takes `part` for a device ("nul", "Aux.lua"), whatever folder it is in.
   */
  static bool IsDeviceName(
    const std::string_view part
  )
  {
    std::string name(part.substr(0, part.find('.')));
    name.erase(name.find_last_not_of(' ') + 1);
    std::ranges::transform(name, name.begin(), [](const char c) {
      return c >= 'A' && c <= 'Z' ? static_cast<char>(c + ('a' - 'A')) : c;
    });
    if (name.size() == 4 && (name.starts_with("com") || name.starts_with("lpt"))) {
      return name[3] >= '1' && name[3] <= '9';
    }
    return name == "nul" || name == "con" || name == "aux" || name == "prn" || name == "conin$" || name == "conout$";
  }

  bool IsSafePath(
    const std::string_view path
  )
  {
    if (path.empty() || path.size() > 1024) {
      return false;
    }
    std::size_t from = 0;
    while (from <= path.size()) {
      const std::size_t to = std::min(path.find('/', from), path.size());
      const std::string_view part = path.substr(from, to - from);
      // Windows drops dots and blanks at a name's end, so ".. " would leave the folder too.
      if (part.empty() || part.back() == '.' || part.back() == ' ' || IsDeviceName(part)) {
        return false;
      }
      for (const char c : part) {
        if (static_cast<unsigned char>(c) < 0x20 || std::string_view("\\:*?\"<>|").contains(c)) {
          return false;
        }
      }
      from = to + 1;
    }
    return true;
  }

  std::expected<Manifest, std::string> ReadManifest(
    const std::string& bytes,
    const DepotKey& key
  )
  {
    std::string unpacked;
    std::string_view rest = bytes;
    if (rest.starts_with("PK")) {
      auto entries = scfa::online::ReadZip(bytes, kMostManifest);
      if (!entries || entries->size() != 1) {
        return std::unexpected("the manifest's archive is damaged");
      }
      unpacked = std::move(entries->front().data);
      rest = unpacked;
    }
    std::string_view files;
    std::string_view about;
    bool ended = false;
    while (!ended && rest.size() >= 4) {
      const std::uint32_t mark = U32(rest, 0);
      if (mark == kEndMark) {
        ended = true;
        break;
      }
      if (rest.size() < 8 || U32(rest, 4) > rest.size() - 8) {
        break;
      }
      const std::string_view part = rest.substr(8, U32(rest, 4));
      if (mark == kFilesMark) {
        files = part;
      } else if (mark == kAboutMark) {
        about = part;
      }
      rest.remove_prefix(8 + part.size());
    }
    if (!ended || files.empty() || about.empty()) {
      return std::unexpected("the manifest is damaged");
    }

    Manifest manifest;
    bool sealedNames = false;
    ProtoField field;
    ProtoReader aboutReader(about);
    while (aboutReader.Next(field)) {
      switch (field.field) {
      case 1:
        manifest.depot = static_cast<std::uint32_t>(field.number);
        break;
      case 2:
        manifest.id = field.number;
        break;
      case 4:
        sealedNames = field.number != 0;
        break;
      default:
        break;
      }
    }
    ProtoReader filesReader(files);
    while (filesReader.Next(field)) {
      if (field.field != 1) {
        continue;
      }
      auto file = ReadFile(field.bytes);
      if (!file) {
        return std::unexpected("the manifest is damaged");
      }
      if (sealedNames) {
        auto name = OpenName(file->path, key);
        if (!name) {
          return std::unexpected("the depot's key does not open the manifest");
        }
        file->path = std::move(*name);
      }
      std::ranges::replace(file->path, '\\', '/');
      if (!IsSafePath(file->path)) {
        return std::unexpected("the manifest names a file outside the game's folder");
      }
      if (file->plain && !ChunksFill(*file)) {
        return std::unexpected("the manifest's parts do not fill " + file->path);
      }
      manifest.files.push_back(std::move(*file));
    }
    if (aboutReader.Broken() || filesReader.Broken()) {
      return std::unexpected("the manifest is damaged");
    }
    return manifest;
  }

  std::expected<std::string, std::string> OpenChunk(
    const std::string_view sent,
    const DepotKey& key,
    const ManifestChunk& chunk
  )
  {
    auto packed = Decrypt(sent, key);
    if (!packed) {
      return packed;
    }
    // As it is first: the game's own archives are zips, so a part of one can start as a packed part does.
    if (packed->size() == chunk.size && Sha1Of(*packed) == chunk.sha) {
      return packed;
    }
    std::optional<std::string> plain;
    if (packed->starts_with("VZa")) {
      plain = OpenVzip(*packed, chunk.size);
    } else if (packed->starts_with("VSZa")) {
      plain = OpenVzstd(*packed, chunk.size);
    } else if (packed->starts_with("PK\x03\x04")) {
      auto entries = scfa::online::ReadZip(*packed, chunk.size);
      if (entries && entries->size() == 1) {
        plain = std::move(entries->front().data);
      }
    }
    if (!plain || plain->size() != chunk.size || Sha1Of(*plain) != chunk.sha) {
      return std::unexpected("a part of a file came damaged");
    }
    return std::move(*plain);
  }
} // namespace scfa::steam

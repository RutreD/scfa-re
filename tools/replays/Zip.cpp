// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "Zip.h"

#include "zlib.h"

#include <algorithm>
#include <concepts>
#include <cstring>
#include <format>
#include <limits>

namespace scfa::replays
{
  namespace
  {
    constexpr std::uint32_t kLocal = 0x04034b50;
    constexpr std::uint32_t kCentral = 0x02014b50;
    constexpr std::uint32_t kEnd = 0x06054b50;
    constexpr std::size_t kLocalSize = 30;
    constexpr std::size_t kCentralSize = 46;
    constexpr std::size_t kEndSize = 22;
    constexpr std::uint16_t kStored = 0;
    constexpr std::uint16_t kDeflated = 8;
    constexpr std::uint16_t kNeeds = 20;     ///< the version that a reader has to know: folders and deflate
    constexpr std::uint16_t kUtf8 = 0x800;   ///< of the flags, the one about the name
    constexpr std::uint16_t kSecret = 0x001; ///< and the one of an entry with a password

    /**
     * The number at <at>, low byte first, as each system of ours has it.
     */
    template <std::unsigned_integral Number>
    Number NumberAt(
      std::string_view bytes,
      std::size_t at
    )
    {
      Number value = 0;
      if (at > bytes.size() || bytes.size() - at < sizeof(value)) {
        throw Failure("the zip file ends in its list");
      }
      std::memcpy(&value, bytes.data() + at, sizeof(value));
      return value;
    }

    template <std::unsigned_integral... Numbers>
    std::string Bytes(
      Numbers... numbers
    )
    {
      std::string bytes;
      const auto add = [&](auto number) {
        char raw[sizeof(number)];
        std::memcpy(raw, &number, sizeof(number));
        bytes.append(raw, sizeof(number));
      };
      (add(numbers), ...);
      return bytes;
    }

    std::uint32_t ChecksumOf(
      std::string_view bytes
    )
    {
      return static_cast<std::uint32_t>(
        crc32(0, reinterpret_cast<const ::Bytef*>(bytes.data()), static_cast<uInt>(bytes.size()))
      );
    }

    std::string Inflated(
      std::string& packed,
      std::size_t size
    )
    {
      std::string bytes(size, '\0');
      char none = 0;
      z_stream stream{};
      stream.next_in = reinterpret_cast<::Bytef*>(packed.data());
      stream.avail_in = static_cast<uInt>(packed.size());
      stream.next_out = reinterpret_cast<::Bytef*>(size == 0 ? &none : bytes.data());
      stream.avail_out = static_cast<uInt>(size);
      if (inflateInit2(&stream, -15) != Z_OK) {
        throw Failure("no memory to unpack");
      }
      const int status = inflate(&stream, Z_FINISH);
      (void)inflateEnd(&stream);
      if (status != Z_STREAM_END || stream.total_out != size) {
        throw Failure("an entry of the zip file is damaged");
      }
      return bytes;
    }

    std::string Deflated(
      std::string_view bytes
    )
    {
      z_stream stream{};
      if (deflateInit2(&stream, 9, Z_DEFLATED, -15, 8, Z_DEFAULT_STRATEGY) != Z_OK) {
        throw Failure("no memory to pack");
      }
      std::string packed(deflateBound(&stream, static_cast<uLong>(bytes.size())) + 16, '\0');
      stream.next_in = reinterpret_cast<::Bytef*>(const_cast<char*>(bytes.data())); // zlib changes nothing there
      stream.avail_in = static_cast<uInt>(bytes.size());
      stream.next_out = reinterpret_cast<::Bytef*>(packed.data());
      stream.avail_out = static_cast<uInt>(packed.size());
      const int status = deflate(&stream, Z_FINISH);
      packed.resize(stream.total_out);
      (void)deflateEnd(&stream);
      if (status != Z_STREAM_END) {
        throw Failure("an entry can't be packed");
      }
      return packed;
    }
  } // namespace

  // ---- Reading ----

  ZipReader::ZipReader(
    const fs::path& path
  )
    : name_(TextOf(path))
    , file_(path, std::ios::binary | std::ios::ate)
  {
    if (!file_) {
      throw Failure(name_ + " can't be read");
    }
    const auto size = static_cast<std::uint64_t>(file_.tellg());
    const std::uint64_t tail = std::min<std::uint64_t>(size, kEndSize + std::numeric_limits<std::uint16_t>::max());
    const std::string end = Bytes(size - tail, static_cast<std::size_t>(tail));
    const std::size_t at = end.rfind(std::string_view("PK\x05\x06", 4));
    if (at == std::string::npos) {
      throw Failure(name_ + " is no zip file");
    }
    const auto count = NumberAt<std::uint16_t>(end, at + 10);
    const auto listSize = NumberAt<std::uint32_t>(end, at + 12);
    const auto listAt = NumberAt<std::uint32_t>(end, at + 16);
    if (count == 0xffff || listAt == 0xffffffff) {
      throw Failure(name_ + " is a zip file of the large kind, which this program doesn't read");
    }
    const std::string list = Bytes(listAt, listSize);
    for (std::size_t own = 0, n = 0; n < count; ++n) {
      if (NumberAt<std::uint32_t>(list, own) != kCentral) {
        throw Failure(name_ + " has a damaged list");
      }
      const std::size_t name = NumberAt<std::uint16_t>(list, own + 28);
      const std::size_t more =
        std::size_t{NumberAt<std::uint16_t>(list, own + 30)} + NumberAt<std::uint16_t>(list, own + 32);
      entries_.push_back(
        {.name = list.substr(std::min(own + kCentralSize, list.size()), name),
         .system = NumberAt<std::uint16_t>(list, own + 4),
         .flags = NumberAt<std::uint16_t>(list, own + 8),
         .method = NumberAt<std::uint16_t>(list, own + 10),
         .time = NumberAt<std::uint16_t>(list, own + 12),
         .date = NumberAt<std::uint16_t>(list, own + 14),
         .checksum = NumberAt<std::uint32_t>(list, own + 16),
         .packed = NumberAt<std::uint32_t>(list, own + 20),
         .size = NumberAt<std::uint32_t>(list, own + 24),
         .attributes = NumberAt<std::uint32_t>(list, own + 38),
         .at = NumberAt<std::uint32_t>(list, own + 42)}
      );
      own += kCentralSize + name + more;
    }
  }

  std::string ZipReader::Bytes(
    std::uint64_t at,
    std::size_t size
  )
  {
    std::string bytes(size, '\0');
    file_.clear();
    file_.seekg(static_cast<std::streamoff>(at));
    file_.read(bytes.data(), static_cast<std::streamsize>(size));
    if (static_cast<std::size_t>(file_.gcount()) != size) {
      throw Failure(name_ + " ends too early");
    }
    return bytes;
  }

  std::string ZipReader::Read(
    const ZipEntry& entry
  )
  {
    const std::string head = Bytes(entry.at, kLocalSize);
    if (NumberAt<std::uint32_t>(head, 0) != kLocal || (entry.flags & kSecret) != 0) {
      throw Failure(std::format("{} in {} can't be read", entry.name, name_));
    }
    std::string bytes = Bytes(
      entry.at + kLocalSize + NumberAt<std::uint16_t>(head, 26) + NumberAt<std::uint16_t>(head, 28), entry.packed
    );
    if (entry.method == kDeflated) {
      bytes = Inflated(bytes, entry.size);
    } else if (entry.method != kStored) {
      throw Failure(std::format("{} in {} is packed in the way {}, which isn't read", entry.name, name_, entry.method));
    }
    if (bytes.size() != entry.size || ChecksumOf(bytes) != entry.checksum) {
      throw Failure(std::format("{} in {} is damaged", entry.name, name_));
    }
    return bytes;
  }

  // ---- Writing ----

  ZipWriter::ZipWriter(
    const fs::path& path
  )
    : name_(TextOf(path))
  {
    fs::create_directories(path.parent_path());
    file_.open(path, std::ios::binary | std::ios::trunc);
  }

  void ZipWriter::Add(
    const ZipEntry& like,
    std::string_view bytes,
    bool deflated
  )
  {
    const std::string packed = deflated ? Deflated(bytes) : std::string(bytes);
    if (written_ + packed.size() > 0xf0000000u || entries_.size() >= 0xfff0) {
      throw Failure(name_ + " would be a zip file of the large kind");
    }
    ZipEntry entry = like;
    entry.flags &= kUtf8;
    entry.method = deflated ? kDeflated : kStored;
    entry.checksum = ChecksumOf(bytes);
    entry.packed = static_cast<std::uint32_t>(packed.size());
    entry.size = static_cast<std::uint32_t>(bytes.size());
    entry.at = static_cast<std::uint32_t>(written_);
    const std::string head = replays::Bytes(
                               kLocal,
                               kNeeds,
                               entry.flags,
                               entry.method,
                               entry.time,
                               entry.date,
                               entry.checksum,
                               entry.packed,
                               entry.size,
                               static_cast<std::uint16_t>(entry.name.size()),
                               std::uint16_t{0}
                             ) +
      entry.name;
    file_ << head << packed;
    written_ += head.size() + packed.size();
    entries_.push_back(std::move(entry));
  }

  void ZipWriter::Finish()
  {
    std::string list;
    for (const ZipEntry& entry : entries_) {
      constexpr std::uint16_t kNone = 0;
      list += replays::Bytes(
                kCentral,
                static_cast<std::uint16_t>((entry.system & 0xff00u) | kNeeds),
                kNeeds,
                entry.flags,
                entry.method,
                entry.time,
                entry.date,
                entry.checksum,
                entry.packed,
                entry.size,
                static_cast<std::uint16_t>(entry.name.size()),
                kNone,
                kNone,
                kNone,
                kNone,
                entry.attributes,
                entry.at
              ) +
        entry.name;
    }
    const auto count = static_cast<std::uint16_t>(entries_.size());
    file_ << list
          << replays::Bytes(
               kEnd,
               std::uint32_t{0},
               count,
               count,
               static_cast<std::uint32_t>(list.size()),
               static_cast<std::uint32_t>(written_),
               std::uint16_t{0}
             );
    file_.close();
    if (!file_) {
      throw Failure(name_ + " can't be written");
    }
  }

  void Unzip(
    const fs::path& path,
    const fs::path& folder
  )
  {
    ZipReader zip(path);
    fs::create_directories(folder);
    for (const ZipEntry& entry : zip.Entries()) {
      std::string name = entry.name;
      std::ranges::replace(name, '\\', '/');
      if (name.starts_with('/') || name.contains(':') || std::ranges::contains(Split(name, '/'), "..")) {
        throw Failure(std::format("{} has the name {}", TextOf(path), name));
      }
      if (name.ends_with('/')) {
        fs::create_directories(folder / PathOf(name));
      } else {
        Save(folder / PathOf(name), zip.Read(entry));
      }
    }
  }
} // namespace scfa::replays

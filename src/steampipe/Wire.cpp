// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (issue #1355): see Wire.h.

#include "steampipe/Wire.h"

#include <algorithm>

#include <zlib.h>

namespace scfa::steam
{
  namespace
  {
    /**
     * Marks a message whose header and body are protocol buffers.
     */
    constexpr std::uint32_t kProtoMark = 0x80000000U;
    constexpr std::uint32_t kMultiKind = 1;
    /**
     * The largest bundle unpacked; an app's information, the largest answer asked for, is far below.
     */
    constexpr std::size_t kMostBundle = 64U << 20;
    /**
     * A header's "no job".
     */
    constexpr std::uint64_t kNoJob = ~0ULL;

    void PutU32(
      std::string& out,
      const std::uint32_t value
    )
    {
      for (int shift = 0; shift < 32; shift += 8) {
        out.push_back(static_cast<char>(value >> shift & 0xFFU));
      }
    }

    std::uint32_t GetU32(
      const std::string_view bytes
    )
    {
      std::uint32_t value = 0;
      for (int i = 3; i >= 0; --i) {
        value = value << 8 | static_cast<unsigned char>(bytes[static_cast<std::size_t>(i)]);
      }
      return value;
    }

    /**
     * `bundled`: inside a bundle already, where another one has no place.
     */
    bool Decode(
      std::string_view message,
      std::vector<Packet>& out,
      const bool bundled
    )
    {
      if (message.size() < 8) {
        return false;
      }
      const std::uint32_t kind = GetU32(message);
      if ((kind & kProtoMark) == 0) {
        return true;
      }
      const std::size_t headerSize = GetU32(message.substr(4));
      message.remove_prefix(8);
      if (headerSize > message.size()) {
        return false;
      }
      Packet packet;
      packet.kind = kind & ~kProtoMark;
      ProtoReader header(message.substr(0, headerSize));
      ProtoField field;
      while (header.Next(field)) {
        switch (field.field) {
        case 1:
          packet.steamId = field.number;
          break;
        case 2:
          packet.session = static_cast<std::int32_t>(field.number);
          break;
        case 10:
          packet.job = field.number == kNoJob ? 0 : field.number;
          break;
        case 11:
          packet.answers = field.number == kNoJob ? 0 : field.number;
          break;
        case 12:
          packet.method = field.bytes;
          break;
        case 13:
          packet.result = static_cast<std::int32_t>(field.number);
          break;
        default:
          break;
        }
      }
      if (header.Broken()) {
        return false;
      }
      message.remove_prefix(headerSize);
      if (packet.kind != kMultiKind) {
        packet.body = message;
        out.push_back(std::move(packet));
        return true;
      }
      if (bundled) {
        return false;
      }
      std::uint64_t unpackedSize = 0;
      std::string_view bundle;
      ProtoReader body(message);
      while (body.Next(field)) {
        if (field.field == 1) {
          unpackedSize = field.number;
        } else if (field.field == 2) {
          bundle = field.bytes;
        }
      }
      if (body.Broken()) {
        return false;
      }
      std::string unpacked;
      if (unpackedSize != 0) {
        auto whole = Gunzip(bundle, kMostBundle);
        if (!whole) {
          return false;
        }
        unpacked = std::move(*whole);
        bundle = unpacked;
      }
      while (!bundle.empty()) {
        if (bundle.size() < 4) {
          return false;
        }
        const std::size_t size = GetU32(bundle);
        bundle.remove_prefix(4);
        if (size > bundle.size() || !Decode(bundle.substr(0, size), out, true)) {
          return false;
        }
        bundle.remove_prefix(size);
      }
      return true;
    }

    /**
     * KeyValues text: quoted words, and blocks in braces.
     */
    class KeyValuesText
    {
    public:
      explicit KeyValuesText(
        const std::string_view text
      )
        : mRest(text)
      {}

      /**
       * The entries up to the closing brace, or up to the text's end at the top (`depth` 0).
       */
      [[nodiscard]] bool Block(
        KeyValues& into,
        const int depth
      )
      {
        constexpr int kDeepest = 32;
        if (depth > kDeepest) {
          return false;
        }
        for (;;) {
          SkipBlanks();
          if (mRest.empty()) {
            return depth == 0;
          }
          if (mRest.front() == '}') {
            mRest.remove_prefix(1);
            return depth != 0;
          }
          KeyValues entry;
          if (!Word(entry.key)) {
            return false;
          }
          SkipBlanks();
          if (!mRest.empty() && mRest.front() == '{') {
            mRest.remove_prefix(1);
            if (!Block(entry, depth + 1)) {
              return false;
            }
          } else if (!Word(entry.value)) {
            return false;
          }
          into.blocks.push_back(std::move(entry));
        }
      }

    private:
      void SkipBlanks()
      {
        // The text of an app's information ends in a NUL.
        const std::size_t at = mRest.find_first_not_of(std::string_view(" \t\r\n\0", 5));
        mRest.remove_prefix(at == std::string_view::npos ? mRest.size() : at);
      }

      [[nodiscard]] bool Word(
        std::string& word
      )
      {
        if (mRest.empty() || mRest.front() != '"') {
          return false;
        }
        for (std::size_t i = 1; i < mRest.size(); ++i) {
          char c = mRest[i];
          if (c == '"') {
            mRest.remove_prefix(i + 1);
            return true;
          }
          if (c == '\\' && i + 1 < mRest.size()) {
            c = mRest[++i];
            c = c == 'n' ? '\n' : c == 't' ? '\t' : c;
          }
          word.push_back(c);
        }
        return false;
      }

      std::string_view mRest;
    };
  } // namespace

  void ProtoWriter::Varint(
    std::uint64_t value
  )
  {
    while (value >= 0x80U) {
      mText.push_back(static_cast<char>((value & 0x7FU) | 0x80U));
      value >>= 7;
    }
    mText.push_back(static_cast<char>(value));
  }

  ProtoWriter& ProtoWriter::Number(
    const std::uint32_t field,
    const std::uint64_t value
  )
  {
    Varint(static_cast<std::uint64_t>(field) << 3);
    Varint(value);
    return *this;
  }

  ProtoWriter& ProtoWriter::Fixed32(
    const std::uint32_t field,
    const std::uint32_t value
  )
  {
    Varint(static_cast<std::uint64_t>(field) << 3 | 5U);
    PutU32(mText, value);
    return *this;
  }

  ProtoWriter& ProtoWriter::Fixed64(
    const std::uint32_t field,
    const std::uint64_t value
  )
  {
    Varint(static_cast<std::uint64_t>(field) << 3 | 1U);
    PutU32(mText, static_cast<std::uint32_t>(value));
    PutU32(mText, static_cast<std::uint32_t>(value >> 32));
    return *this;
  }

  ProtoWriter& ProtoWriter::Bytes(
    const std::uint32_t field,
    const std::string_view value
  )
  {
    Varint(static_cast<std::uint64_t>(field) << 3 | 2U);
    Varint(value.size());
    mText += value;
    return *this;
  }

  bool ProtoReader::Varint(
    std::uint64_t& value
  )
  {
    value = 0;
    for (int shift = 0; shift < 64 && !mRest.empty(); shift += 7) {
      const auto byte = static_cast<unsigned char>(mRest.front());
      mRest.remove_prefix(1);
      value |= static_cast<std::uint64_t>(byte & 0x7FU) << shift;
      if ((byte & 0x80U) == 0) {
        return true;
      }
    }
    return false;
  }

  bool ProtoReader::Fixed(
    const std::size_t size,
    std::uint64_t& value
  )
  {
    if (mRest.size() < size) {
      return false;
    }
    value = GetU32(mRest);
    if (size == 8) {
      value |= static_cast<std::uint64_t>(GetU32(mRest.substr(4))) << 32;
    }
    mRest.remove_prefix(size);
    return true;
  }

  bool ProtoReader::Next(
    ProtoField& field
  )
  {
    if (mRest.empty() || mBroken) {
      return false;
    }
    field = {};
    std::uint64_t key = 0;
    bool good = Varint(key);
    field.field = static_cast<std::uint32_t>(key >> 3);
    if (good) {
      switch (key & 7U) {
      case 0:
        good = Varint(field.number);
        break;
      case 1:
        good = Fixed(8, field.number);
        break;
      case 5:
        good = Fixed(4, field.number);
        break;
      case 2: {
        std::uint64_t size = 0;
        good = Varint(size) && size <= mRest.size();
        if (good) {
          field.bytes = mRest.substr(0, static_cast<std::size_t>(size));
          mRest.remove_prefix(static_cast<std::size_t>(size));
        }
        break;
      }
      default:
        good = false;
        break;
      }
    }
    mBroken = !good;
    return good;
  }

  std::string EncodePacket(
    const Packet& packet
  )
  {
    ProtoWriter header;
    header.Fixed64(1, packet.steamId).Number(2, static_cast<std::uint32_t>(packet.session));
    if (packet.job != 0) {
      header.Fixed64(10, packet.job);
    }
    if (packet.answers != 0) {
      header.Fixed64(11, packet.answers);
    }
    if (!packet.method.empty()) {
      header.Bytes(12, packet.method);
    }
    if (packet.result != 1) {
      header.Number(13, static_cast<std::uint32_t>(packet.result));
    }
    std::string out;
    PutU32(out, packet.kind | kProtoMark);
    PutU32(out, static_cast<std::uint32_t>(header.Text().size()));
    out += header.Text();
    out += packet.body;
    return out;
  }

  bool DecodePackets(
    const std::string_view message,
    std::vector<Packet>& out
  )
  {
    return Decode(message, out, false);
  }

  const KeyValues* KeyValues::Find(
    const std::string_view name
  ) const
  {
    const auto found = std::ranges::find(blocks, name, &KeyValues::key);
    return found != blocks.end() ? &*found : nullptr;
  }

  std::string KeyValues::Value(
    const std::string_view name
  ) const
  {
    const KeyValues* const entry = Find(name);
    return entry != nullptr ? entry->value : std::string();
  }

  std::optional<KeyValues> ParseKeyValues(
    const std::string_view text
  )
  {
    KeyValues root;
    if (!KeyValuesText(text).Block(root, 0)) {
      return std::nullopt;
    }
    return root;
  }

  std::optional<std::string> Gunzip(
    const std::string_view gzip,
    const std::size_t most
  )
  {
    z_stream stream{};
    constexpr int kGzipWindow = 15 + 16;
    if (inflateInit2(&stream, kGzipWindow) != Z_OK) {
      return std::nullopt;
    }
    stream.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(gzip.data()));
    stream.avail_in = static_cast<uInt>(gzip.size());
    std::string out;
    int result = Z_OK;
    while (result == Z_OK && out.size() <= most) {
      const std::size_t at = out.size();
      out.resize(at + (64U << 10));
      stream.next_out = reinterpret_cast<Bytef*>(out.data() + at);
      stream.avail_out = static_cast<uInt>(out.size() - at);
      result = inflate(&stream, Z_NO_FLUSH);
      out.resize(out.size() - stream.avail_out);
    }
    inflateEnd(&stream);
    if (result != Z_STREAM_END || out.size() > most) {
      return std::nullopt;
    }
    return out;
  }
} // namespace scfa::steam

// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// scfa::BinaryWriter and scfa::BinaryReader over in-memory streams: every primitive and string form they offer,
// written and read back, with the bytes checked against the raw little-endian layout they document, and the
// short-read behaviour (PrematureEOF) of each read form.

#include <bit>
#include <array>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>
#include <string_view>
#include <gtest/gtest.h>

#include "scfa/core/streams/BinaryReader.h"
#include "scfa/core/streams/BinaryWriter.h"
#include "scfa/core/streams/MemBufferStream.h"
#include "platform/NanSign.h"

namespace
{
  using namespace std::string_view_literals;

  struct Packed
  {
    std::int32_t a;
    std::uint16_t b;
    std::uint8_t c;
    std::uint8_t d;
  };
  static_assert(sizeof(Packed) == 8u);
} // namespace

template <>
inline constexpr bool platform::kNoFloats<Packed> = true;

namespace
{

  std::string ContentOf(
    const scfa::MemBufferStream& stream
  )
  {
    return std::string(stream.GetConstBuffer().begin(), stream.GetLength());
  }

  /**
   * A read-only stream over `bytes`: every byte is in the read window, so reads take the inline path.
   */
  scfa::MemBufferStream WindowedReader(
    const std::string& bytes
  )
  {
    return scfa::MemBufferStream(scfa::CopyMemBuffer(bytes.data(), bytes.size()));
  }

  /**
   * A writable stream holding `bytes`, whose read window starts empty: reads go through VirtRead.
   */
  void FillWritable(
    scfa::MemBufferStream& stream,
    const std::string& bytes
  )
  {
    stream.Write(bytes.data(), bytes.size());
  }

  void WriteEveryPrimitive(
    const scfa::BinaryWriter& writer
  )
  {
    writer.Write(std::int8_t{-2});
    writer.Write(std::uint8_t{0xFE});
    writer.Write(std::int16_t{-3});
    writer.Write(std::uint16_t{0xCAFE});
    writer.Write(std::int32_t{-4});
    writer.Write(std::uint32_t{0xDEADBEEFu});
    writer.Write(std::int64_t{-5});
    writer.Write(std::uint64_t{0x0102030405060708ULL});
    writer.Write(0.5f);
    writer.Write(-2.0);
    writer.Write(true);
    const Packed packed{0x11223344, 0x5566, 0x77, 0x88};
    writer.Write(static_cast<const void*>(&packed), sizeof(packed));
    const std::uint16_t values[3] = {1u, 2u, 0xFFFFu};
    writer.Write(values, sizeof(values));
  }

  const unsigned char kEveryPrimitive[] = {
    0xFE,                                           // int8 -2
    0xFE,                                           // uint8 0xFE
    0xFD, 0xFF,                                     // int16 -3
    0xFE, 0xCA,                                     // uint16 0xCAFE
    0xFC, 0xFF, 0xFF, 0xFF,                         // int32 -4
    0xEF, 0xBE, 0xAD, 0xDE,                         // uint32 0xDEADBEEF
    0xFB, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, // int64 -5
    0x08, 0x07, 0x06, 0x05, 0x04, 0x03, 0x02, 0x01, // uint64
    0x00, 0x00, 0x00, 0x3F,                         // float 0.5
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xC0, // double -2.0
    0x01,                                           // bool
    0x44, 0x33, 0x22, 0x11, 0x66, 0x55, 0x77, 0x88, // Packed
    0x01, 0x00, 0x02, 0x00, 0xFF, 0xFF,             // array<uint16_t, 3>
  };

  void ExpectEveryPrimitive(
    const scfa::BinaryReader& reader
  )
  {
    EXPECT_EQ(reader.ReadExact<std::int8_t>(), -2);
    EXPECT_EQ(reader.ReadChar(), 0xFEu);
    EXPECT_EQ(reader.ReadExact<std::int16_t>(), -3);
    EXPECT_EQ(reader.ReadExact<std::uint16_t>(), 0xCAFEu);
    EXPECT_EQ(reader.ReadInt32(), -4);
    int asInt = 0;
    EXPECT_EQ(reader.ReadInt(&asInt), &asInt);
    EXPECT_EQ(static_cast<std::uint32_t>(asInt), 0xDEADBEEFu);
    std::int64_t i64 = 0;
    reader.ReadExact(i64);
    EXPECT_EQ(i64, -5);
    EXPECT_EQ(reader.ReadExact<std::uint64_t>(), 0x0102030405060708ULL);
    EXPECT_EQ(reader.ReadExact<float>(), 0.5f);
    EXPECT_EQ(reader.ReadExact<double>(), -2.0);
    EXPECT_TRUE(reader.ReadExact<bool>());
    Packed packed{};
    reader.ReadWithoutFloats(packed);
    EXPECT_EQ(packed.a, 0x11223344);
    EXPECT_EQ(packed.b, 0x5566u);
    EXPECT_EQ(packed.c, 0x77u);
    EXPECT_EQ(packed.d, 0x88u);
    std::array<std::uint16_t, 3> values{};
    reader.ReadExact(values);
    EXPECT_EQ(values, (std::array<std::uint16_t, 3>{1u, 2u, 0xFFFFu}));
  }

  TEST(
    ScfaBinaryIo,
    WriterLaysOutEveryPrimitiveLittleEndian
  )
  {
    scfa::MemBufferStream stream(4u); // small, so most writes go through VirtWrite
    WriteEveryPrimitive(scfa::BinaryWriter(&stream));
    const std::string bytes = ContentOf(stream);
    ASSERT_EQ(bytes.size(), sizeof(kEveryPrimitive));
    EXPECT_EQ(std::memcmp(bytes.data(), kEveryPrimitive, sizeof(kEveryPrimitive)), 0);
  }

  TEST(
    ScfaBinaryIo,
    ReaderReadsEveryPrimitiveFromTheWindow
  )
  {
    scfa::MemBufferStream stream =
      WindowedReader(std::string(reinterpret_cast<const char*>(kEveryPrimitive), sizeof(kEveryPrimitive)));
    const scfa::BinaryReader reader(&stream);
    ExpectEveryPrimitive(reader);
    EXPECT_THROW((void)reader.ReadChar(), scfa::BinaryReader::PrematureEOF);
  }

  TEST(
    ScfaBinaryIo,
    ReaderReadsEveryPrimitiveFromAGrowingStream
  )
  {
    scfa::MemBufferStream stream(4u);
    WriteEveryPrimitive(scfa::BinaryWriter(&stream));
    const scfa::BinaryReader reader(&stream);
    ExpectEveryPrimitive(reader);
    EXPECT_THROW((void)reader.ReadInt32(), scfa::BinaryReader::PrematureEOF);
  }

  TEST(
    ScfaBinaryIo,
    ArraysAndRawSpans
  )
  {
    scfa::MemBufferStream stream(64u);
    const scfa::BinaryWriter writer(&stream);
    const std::uint32_t words[4] = {1u, 2u, 3u, 0x80000000u};
    writer.Write(words, sizeof(words));
    writer.Write("tail", 4u);
    writer.Write("", 0u);

    const scfa::BinaryReader reader(&stream);
    std::uint32_t back[4] = {};
    reader.ReadExactArray(back, 4u);
    EXPECT_EQ(std::memcmp(back, words, sizeof(words)), 0);
    char tail[4] = {};
    reader.Read(tail, sizeof(tail));
    EXPECT_EQ(std::string_view(tail, 4u), "tail"sv);
    reader.Read(tail, 0u); // a zero-length read at the end is not an EOF
  }

  TEST(
    ScfaBinaryIo,
    TerminatedStringsRoundTrip
  )
  {
    scfa::MemBufferStream stream(8u);
    const scfa::BinaryWriter writer(&stream);
    writer.WriteString(fa::string("first"));
    writer.WriteString(fa::string());
    const fa::string pointed("pointed");
    writer.WriteString(&pointed);
    writer.WriteString(static_cast<const fa::string*>(nullptr)); // a null string is an empty one
    EXPECT_EQ(ContentOf(stream), std::string("first\0\0pointed\0\0", 16u));

    const scfa::BinaryReader reader(&stream);
    fa::string out("previous contents");
    reader.ReadString(&out);
    EXPECT_EQ(out.view(), "first"sv);
    reader.ReadString(&out);
    EXPECT_EQ(out.view(), ""sv);
    reader.ReadString(&out);
    EXPECT_EQ(out.view(), "pointed"sv);
    reader.ReadString(&out);
    EXPECT_EQ(out.view(), ""sv);
  }

  TEST(
    ScfaBinaryIo,
    TerminatedStringEndsAtEndOfInputWithoutThrowing
  )
  {
    scfa::MemBufferStream stream = WindowedReader("no terminator");
    const scfa::BinaryReader reader(&stream);
    fa::string out;
    reader.ReadString(&out);
    EXPECT_EQ(out.view(), "no terminator"sv);
    reader.ReadString(&out);
    EXPECT_EQ(out.view(), ""sv);
  }

  TEST(
    ScfaBinaryIo,
    LengthPrefixedStrings
  )
  {
    const auto prefixed = [](const std::int32_t length, const std::string_view body) {
      std::string bytes(reinterpret_cast<const char*>(&length), 4u);
      bytes.append(body);
      return bytes;
    };

    {
      scfa::MemBufferStream stream = WindowedReader(prefixed(5, "hello") + prefixed(0, ""));
      const scfa::BinaryReader reader(&stream);
      fa::string out;
      reader.ReadLengthPrefixedString(&out);
      EXPECT_EQ(out.view(), "hello"sv);
      reader.ReadLengthPrefixedString(&out);
      EXPECT_EQ(out.view(), ""sv);
      reader.ReadLengthPrefixedString(nullptr); // nothing to read into: nothing is read
      EXPECT_TRUE(stream.VirtAtEnd());
    }
    {
      scfa::MemBufferStream stream = WindowedReader(prefixed(-1, "x"));
      fa::string out;
      EXPECT_THROW(scfa::BinaryReader(&stream).ReadLengthPrefixedString(&out), std::runtime_error);
    }
    {
      scfa::MemBufferStream stream = WindowedReader(prefixed(10, "abc"));
      fa::string out;
      EXPECT_THROW(scfa::BinaryReader(&stream).ReadLengthPrefixedString(&out), scfa::BinaryReader::PrematureEOF);
    }
  }

  TEST(
    ScfaBinaryIo,
    ShortReadsThrowPrematureEOF
  )
  {
    for (std::size_t available = 0; available < 8u; ++available) {
      scfa::MemBufferStream windowed = WindowedReader(std::string(available, 'z'));
      EXPECT_THROW((void)scfa::BinaryReader(&windowed).ReadExact<std::uint64_t>(), scfa::BinaryReader::PrematureEOF)
        << available << " bytes";

      scfa::MemBufferStream written(16u);
      FillWritable(written, std::string(available, 'z'));
      EXPECT_THROW((void)scfa::BinaryReader(&written).ReadExact<std::uint64_t>(), scfa::BinaryReader::PrematureEOF)
        << available << " bytes";
    }

    scfa::MemBufferStream three = WindowedReader("abc");
    const scfa::BinaryReader reader(&three);
    EXPECT_THROW((void)reader.ReadInt32(), scfa::BinaryReader::PrematureEOF);
    EXPECT_THROW((void)reader.ReadInt(nullptr), scfa::BinaryReader::PrematureEOF);
  }

  TEST(
    ScfaBinaryIo,
    PrematureEOFCarriesItsMessage
  )
  {
    const scfa::BinaryReader::PrematureEOF error;
    EXPECT_STREQ(error.what(), "Early EOF hit");
    const std::runtime_error& base = error;
    EXPECT_STREQ(base.what(), "Early EOF hit");
  }

  TEST(
    ScfaBinaryIo,
    ReaderAndWriterKeepTheirStream
  )
  {
    scfa::MemBufferStream stream(4u);
    const scfa::BinaryWriter writer(&stream, 7u);
    scfa::BinaryReader reader(&stream);
    EXPECT_EQ(writer.stream(), &stream);
    EXPECT_EQ(reader.stream(), &stream);
    EXPECT_EQ(static_cast<const scfa::BinaryReader&>(reader).stream(), &stream);
  }
  /**
   * Files and orders hold floats as a PC does (src/platform/NanSign.h).
   */
  TEST(
    BinaryIo,
    AFloatLeavesAndComesAsAPcHoldsIt
  )
  {
    using Pair = std::array<float, 2>;
    const float none = platform::kPositiveNaN;
    const float invalid = platform::NanFromPc(std::bit_cast<float>(0xFFC00000u));
    scfa::MemBufferStream stream(64u);
    const scfa::BinaryWriter writer(&stream);
    writer.Write(none);
    writer.Write(invalid);
    writer.WriteFloats(Pair{none, 1.5f});
    writer.Write(invalid);

    const scfa::BinaryReader reader(&stream);
    std::uint32_t bytes[4] = {};
    reader.ReadExactArray(bytes, 4u);
    EXPECT_EQ(bytes[0], 0x7FC00000u);
    EXPECT_EQ(bytes[1], 0xFFC00000u);
    EXPECT_EQ(bytes[2], 0x7FC00000u);
    EXPECT_EQ(bytes[3], 0x3FC00000u);
    EXPECT_EQ(std::bit_cast<std::uint32_t>(reader.ReadExact<float>()), std::bit_cast<std::uint32_t>(invalid));
  }

  TEST(
    BinaryIo,
    EachWayInTurnsWhatAPcWrote
  )
  {
    const std::uint32_t onPc[6] = {0xFFC00000u, 0x7FC00000u, 0xFFC00000u, 0x3F800000u, 0x7FC00000u, 0xFFC00001u};
    scfa::MemBufferStream stream(64u);
    scfa::BinaryWriter(&stream).Write(onPc, sizeof(onPc));
    const auto inEngine = [&onPc](const std::size_t index) {
      return std::bit_cast<std::uint32_t>(platform::NanFromPc(std::bit_cast<float>(onPc[index])));
    };

    const scfa::BinaryReader reader(&stream);
    const auto structure = reader.ReadFloats<std::array<float, 2>>();
    EXPECT_EQ(std::bit_cast<std::uint32_t>(structure[0]), inEngine(0));
    EXPECT_EQ(std::bit_cast<std::uint32_t>(structure[1]), inEngine(1));
    float several[2] = {};
    reader.ReadExactArray(several, 2u);
    EXPECT_EQ(std::bit_cast<std::uint32_t>(several[0]), inEngine(2));
    EXPECT_EQ(std::bit_cast<std::uint32_t>(several[1]), inEngine(3));
    std::array<float, 2> array{};
    reader.ReadExact(array);
    EXPECT_EQ(std::bit_cast<std::uint32_t>(array[0]), inEngine(4));
    EXPECT_EQ(std::bit_cast<std::uint32_t>(array[1]), inEngine(5));
  }

  struct Mixed
  {
    float value;
    std::uint32_t flags;
  };

  template <class Type>
  concept ComesByItsBytes = requires(const scfa::BinaryReader& reader, Type* out) { reader.Read(out, sizeof(Type)); };
  template <class Type>
  concept LeavesByItsBytes =
    requires(const scfa::BinaryWriter& writer, const Type* in) { writer.Write(in, sizeof(Type)); };

  /**
   * A float that passes a gate on one way and not on the other changes its sign with each save.
   */
  static_assert(!ComesByItsBytes<float> && !ComesByItsBytes<double> && !ComesByItsBytes<Mixed>);
  static_assert(!LeavesByItsBytes<float> && !LeavesByItsBytes<double> && !LeavesByItsBytes<Mixed>);
  static_assert(ComesByItsBytes<std::uint32_t> && ComesByItsBytes<char> && LeavesByItsBytes<std::uint8_t>);
  /**
   * Its flags would lose their bits as floats, its value the right sign without: it has to go field by field.
   */
  static_assert(!platform::kNoFloats<Mixed> && !platform::kNoFloats<float> && !platform::kNoFloats<double>);
  static_assert(!platform::kFloatsAlone<Mixed> && !platform::kFloatsAlone<std::array<std::uint32_t, 2>>);

} // namespace

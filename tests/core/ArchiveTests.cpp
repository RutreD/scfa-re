// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// WriteArchive / ReadArchive (binary and text), the object and pointer framing in ArchiveSerialization.cpp,
// and the ArchiveToken enum type. The expected bytes are built here from the format the bodies document: each
// scalar at its width, little-endian; a string as a 32-bit length and its bytes without a terminator; a token
// as one of `} N 0 * {`; an object as `{`, its type handle (-1, name, version the first time, the handle's
// index after), its payload and `}`; a pointer as `0`, `* index` or `N handle payload }`.

#include <bit>
#include <utility>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <limits>
#include <memory>
#include <sstream>
#include <string>
#include <string_view>
#include <typeinfo>
#include <vector>
#include <gtest/gtest.h>
#include <gtest/gtest-spi.h>

#include "CoreTestSupport.h"
#include "scfa/core/containers/ArchiveSerialization.h"
#include "scfa/core/containers/ArchiveTokenTypeInfo.h"
#include "scfa/core/containers/ReadArchive.h"
#include "scfa/core/containers/WriteArchive.h"
#include "scfa/core/reflection/Reflection.h"
#include "scfa/core/reflection/SerializationError.h"
#include "platform/NanSign.h"

namespace scfa_core_tests
{
  /**
   * A reflected value type with a member payload: an int, a float and a string.
   */
  struct ArchivePoint
  {
    int x = 0;
    float y = 0.0f;
    fa::string name;
  };

  /**
   * A reflected type built by its construct hook from a key, like CSndParams: no member payload.
   */
  struct ArchiveKeyed
  {
    int key = 0;
  };
} // namespace scfa_core_tests

namespace
{
  using namespace std::string_view_literals;
  using scfa_core_tests::ArchiveKeyed;
  using scfa_core_tests::ArchivePoint;

  constexpr const char* kPointTypeName = "scfa_core_tests::ArchivePoint";
  constexpr const char* kKeyedTypeName = "scfa_core_tests::ArchiveKeyed";
  constexpr int kPointVersion = 3;
  constexpr int kKeyedVersion = 1;

  int gLoadedVersion = -1;
  int gPointsDeleted = 0;
  ArchiveKeyed gKeyedInstances[3] = {{0}, {1}, {2}};

  class ArchivePointTypeInfo final : public scfa::RType
  {
  public:
    ArchivePointTypeInfo()
    {
      scfa::PreRegisterRType(typeid(ArchivePoint), this);
    }

    [[nodiscard]] const char* GetName() const override
    {
      return kPointTypeName;
    }

    void Init() override
    {
      size_ = static_cast<int>(sizeof(ArchivePoint));
      version_ = kPointVersion;
      serSaveFunc_ = &Save;
      serLoadFunc_ = &Load;
      newRefFunc_ = &New;
      deleteFunc_ = &Delete;
      scfa::RType::Init();
      Finish();
    }

  private:
    static void Save(
      scfa::WriteArchive* const archive,
      void* const object,
      int,
      scfa::RRef*
    )
    {
      auto& point = *static_cast<ArchivePoint*>(object);
      archive->WriteInt(point.x);
      archive->WriteFloat(point.y);
      archive->WriteString(&point.name);
    }

    static void Load(
      scfa::ReadArchive* const archive,
      void* const object,
      const int version,
      scfa::RRef*
    )
    {
      gLoadedVersion = version;
      auto& point = *static_cast<ArchivePoint*>(object);
      archive->ReadInt(&point.x);
      archive->ReadFloat(&point.y);
      archive->ReadString(&point.name);
    }

    static scfa::RRef New()
    {
      return scfa::RRef{new ArchivePoint, scfa::LookupRType(typeid(ArchivePoint))};
    }

    static void Delete(
      void* const object
    )
    {
      ++gPointsDeleted;
      delete static_cast<ArchivePoint*>(object);
    }
  };

  class ArchiveKeyedTypeInfo final : public scfa::RType
  {
  public:
    ArchiveKeyedTypeInfo()
    {
      scfa::PreRegisterRType(typeid(ArchiveKeyed), this);
    }

    [[nodiscard]] const char* GetName() const override
    {
      return kKeyedTypeName;
    }

    void Init() override
    {
      size_ = static_cast<int>(sizeof(ArchiveKeyed));
      version_ = kKeyedVersion;
      serSaveConstructArgsFunc_ = &SaveConstructArgs;
      serConstructFunc_ = &Construct;
      scfa::RType::Init();
      Finish();
    }

  private:
    static void SaveConstructArgs(
      scfa::WriteArchive* const archive,
      void* const object,
      int,
      scfa::RRef*,
      scfa::SerSaveConstructArgsResult* const result
    )
    {
      archive->WriteInt(static_cast<ArchiveKeyed*>(object)->key);
      result->SetOwned(1u); // the members are not written: the key rebuilds the object
    }

    static void Construct(
      scfa::ReadArchive* const archive,
      int,
      scfa::RRef*,
      scfa::SerConstructResult* const result
    )
    {
      int key = -1;
      archive->ReadInt(&key);
      ArchiveKeyed* const instance = (key >= 0 && key < 3) ? &gKeyedInstances[key] : nullptr;
      result->SetOwned(scfa::RRef{instance, scfa::LookupRType(typeid(ArchiveKeyed))}, 1u);
    }
  };

  ArchivePointTypeInfo gArchivePointTypeInfo;
  ArchiveKeyedTypeInfo gArchiveKeyedTypeInfo;

  /**
   * Expected archive bytes, built by hand from the documented format.
   */
  class Bytes
  {
  public:
    Bytes& I32(
      const std::int32_t value
    )
    {
      return Raw(&value, 4u);
    }
    Bytes& U64(
      const std::uint64_t value
    )
    {
      return Raw(&value, 8u);
    }
    Bytes& I16(
      const std::int16_t value
    )
    {
      return Raw(&value, 2u);
    }
    Bytes& U8(
      const std::uint8_t value
    )
    {
      return Raw(&value, 1u);
    }
    Bytes& F32(
      const float value
    )
    {
      return Raw(&value, 4u);
    }
    Bytes& Str(
      const std::string_view text
    )
    {
      I32(static_cast<std::int32_t>(text.size()));
      mBytes.append(text);
      return *this;
    }
    Bytes& Token(
      const char token
    )
    {
      mBytes.push_back(token);
      return *this;
    }
    Bytes& Raw(
      const void* const data,
      const std::size_t size
    )
    {
      mBytes.append(static_cast<const char*>(data), size);
      return *this;
    }
    Bytes& Point(
      const int x,
      const float y,
      const std::string_view name
    )
    {
      return I32(x).F32(y).Str(name);
    }

    [[nodiscard]] const std::string& str() const noexcept
    {
      return mBytes;
    }

  private:
    std::string mBytes;
  };

  void CloseFile(
    std::FILE* const file
  )
  {
    if (file != nullptr) {
      std::fclose(file);
    }
  }

  std::shared_ptr<std::FILE> OpenFile(
    const std::string& path,
    const char* const mode
  )
  {
    std::FILE* file = nullptr;
    EXPECT_EQ(fopen_s(&file, path.c_str(), mode), 0) << path;
    return std::shared_ptr<std::FILE>(file, &CloseFile);
  }

  class StringSink final : public scfa::WriteArchiveSink
  {
  public:
    [[nodiscard]] bool Write(
      const void* const bytes,
      const std::size_t byteCount
    ) override
    {
      mBytes.append(static_cast<const char*>(bytes), byteCount);
      return true;
    }
    std::string mBytes;
  };

  /**
   * A type that is only a name, for the number an archive gives it.
   */
  class NamedTypeInfo final : public scfa::RType
  {
  public:
    explicit NamedTypeInfo(
      std::string name
    )
      : mName(std::move(name))
    {}

    [[nodiscard]] const char* GetName() const override
    {
      return mName.c_str();
    }

    void Init() override {}

  private:
    std::string mName;
  };

  enum class WriterKind
  {
    Binary,
    FastFile,
    FastSink,
  };

  class ArchiveFixture : public ::testing::Test
  {
  protected:
    void SetUp() override
    {
      gLoadedVersion = -1;
      gPointsDeleted = 0;
    }

    /**
     * Runs `body` on a fresh write archive, closes it and returns the bytes it produced.
     */
    std::string Write(
      const std::function<void(scfa::WriteArchive&)>& body,
      const WriterKind kind = WriterKind::Binary
    )
    {
      const std::string path = mFolder.File(("written" + std::to_string(mCount++) + ".bin").c_str());
      StringSink sink;
      {
        std::shared_ptr<std::FILE> file = OpenFile(path, "wb");
        std::unique_ptr<scfa::WriteArchive> archive(
          kind == WriterKind::Binary       ? scfa::CreateBinaryWriteArchive(file)
            : kind == WriterKind::FastFile ? scfa::CreateFastBinaryWriteArchive(file)
                                           : scfa::CreateFastBinaryWriteArchive(sink)
        );
        body(*archive);
        archive->Close();
      }
      return kind == WriterKind::FastSink ? sink.mBytes : scfa_core_tests::ReadWholeFile(path);
    }

    /**
     * Runs `body` on a read archive over `bytes`.
     */
    void Read(
      const std::string& bytes,
      const std::function<void(scfa::ReadArchive&)>& body
    )
    {
      const std::string path = mFolder.File(("read" + std::to_string(mCount++) + ".bin").c_str());
      scfa_core_tests::WriteWholeFile(path, bytes);
      std::shared_ptr<std::FILE> file = OpenFile(path, "rb");
      std::unique_ptr<scfa::ReadArchive> archive(scfa::CreateBinaryReadArchive(file));
      body(*archive);
    }

    static scfa::RType* PointType()
    {
      return scfa::RTypeOf<ArchivePoint>();
    }

    scfa_core_tests::TempDir mFolder;
    int mCount = 0;
  };

  void WritePrimitives(
    scfa::WriteArchive& archive
  )
  {
    archive.WriteInt(0x01020304);
    archive.WriteUInt(0xFFFFFFFEu);
    archive.WriteLong(-5L);
    archive.WriteULong(7UL);
    archive.WriteInt64(-2LL);
    archive.WriteUInt64(0x1122334455667788ULL);
    archive.WriteShort(-300);
    archive.WriteUShort(0xBEEF);
    archive.WriteByte(-1);
    archive.WriteUByte(0xAB);
    archive.WriteBool(true);
    archive.WriteBool(false);
    archive.WriteFloat(1.5f);
    fa::string text("hey");
    archive.WriteString(&text);
    fa::string empty;
    archive.WriteString(&empty);
    char raw[] = {'r', '\0', 'w'};
    archive.WriteBytes(raw, sizeof(raw));
    for (int token = 0; token <= 4; ++token) {
      archive.WriteMarker(token);
    }
  }

  std::string ExpectedPrimitives()
  {
    Bytes bytes;
    bytes.I32(0x01020304).I32(-2).I32(-5).I32(7);
    bytes.U64(static_cast<std::uint64_t>(-2LL)).U64(0x1122334455667788ULL);
    bytes.I16(-300).I16(static_cast<std::int16_t>(0xBEEF));
    bytes.U8(0xFF).U8(0xAB).U8(1).U8(0);
    bytes.F32(1.5f);
    bytes.Str("hey").Str("");
    bytes.Raw("r\0w", 3u);
    bytes.Token('}').Token('N').Token('0').Token('*').Token('{');
    return bytes.str();
  }

  // ---------------------------------------------------------------------------------------------
  // Binary archive
  // ---------------------------------------------------------------------------------------------

  class ScfaBinaryArchive : public ArchiveFixture
  {};

  TEST_F(
    ScfaBinaryArchive,
    PrimitivesHaveTheirDocumentedBytes
  )
  {
    EXPECT_EQ(Write(&WritePrimitives), ExpectedPrimitives());
  }

  TEST_F(
    ScfaBinaryArchive,
    FastArchiveWritesTheSameBytes
  )
  {
    EXPECT_EQ(Write(&WritePrimitives, WriterKind::FastFile), ExpectedPrimitives());
    EXPECT_EQ(Write(&WritePrimitives, WriterKind::FastSink), ExpectedPrimitives());
  }

  /**
   * A list's length is the file's word: more items than it has bytes left are refused before memory is taken for them.
   */
  TEST_F(
    ScfaBinaryArchive,
    AListLongerThanTheFileIsRefused
  )
  {
    Bytes lying;
    lying.I32(1'000'000).Str("hey");
    Read(lying.str(), [](scfa::ReadArchive& archive) {
      unsigned int count = 0;
      EXPECT_THROW(archive.ReadCount(&count), scfa::SerializationError);
      EXPECT_EQ(archive.BytesLeft(), 7u); // "hey" with its length
      EXPECT_THROW(archive.CheckCount(-1), scfa::SerializationError);
      EXPECT_NO_THROW(archive.CheckCount(7));
    });
    Bytes longText;
    longText.I32(0x7FFFFFFF);
    Read(longText.str(), [](scfa::ReadArchive& archive) {
      fa::string text;
      EXPECT_THROW(archive.ReadString(&text), scfa::SerializationError);
    });
    Bytes honest;
    honest.I32(5000);
    Read(honest.str() + std::string(5000, 'x'), [](scfa::ReadArchive& archive) {
      unsigned int count = 0;
      EXPECT_NO_THROW(archive.ReadCount(&count));
      EXPECT_EQ(count, 5000u);
      EXPECT_EQ(archive.BytesLeft(), 5000u);
    });
  }

  TEST_F(
    ScfaBinaryArchive,
    PrimitivesReadBack
  )
  {
    Read(ExpectedPrimitives(), [](scfa::ReadArchive& archive) {
      int i = 0;
      unsigned int u = 0;
      long l = 0;
      unsigned long ul = 0;
      __int64 i64 = 0;
      std::uint64_t u64 = 0;
      short s = 0;
      unsigned short us = 0;
      __int8 b = 0;
      unsigned __int8 ub = 0;
      bool yes = false;
      bool no = true;
      float f = 0.0f;
      fa::string text("will be replaced");
      fa::string empty("not empty");
      char raw[3] = {};
      archive.ReadInt(&i);
      archive.ReadUInt(&u);
      archive.ReadLong(&l);
      archive.ReadULong(&ul);
      archive.ReadInt64(&i64);
      archive.ReadUInt64(&u64);
      archive.ReadShort(&s);
      archive.ReadUShort(&us);
      archive.ReadByte(&b);
      archive.ReadUByte(&ub);
      archive.ReadBool(&yes);
      archive.ReadBool(&no);
      archive.ReadFloat(&f);
      archive.ReadString(&text);
      archive.ReadString(&empty);
      archive.ReadBytes(raw, sizeof(raw));
      EXPECT_EQ(i, 0x01020304);
      EXPECT_EQ(u, 0xFFFFFFFEu);
      EXPECT_EQ(l, -5L);
      EXPECT_EQ(ul, 7UL);
      EXPECT_EQ(i64, -2LL);
      EXPECT_EQ(u64, 0x1122334455667788ULL);
      EXPECT_EQ(s, -300);
      EXPECT_EQ(us, 0xBEEF);
      EXPECT_EQ(b, -1);
      EXPECT_EQ(ub, 0xAB);
      EXPECT_TRUE(yes);
      EXPECT_FALSE(no);
      EXPECT_EQ(f, 1.5f);
      EXPECT_EQ(text.view(), "hey"sv);
      EXPECT_EQ(empty.view(), ""sv);
      EXPECT_EQ(std::string_view(raw, 3u), std::string_view("r\0w", 3u));
      for (int token = 0; token <= 4; ++token) {
        EXPECT_EQ(archive.NextMarker(), token);
      }
    });
  }

  TEST_F(
    ScfaBinaryArchive,
    ReadingPastTheEndThrows
  )
  {
    Read(Bytes().I32(1).U8(2).str(), [](scfa::ReadArchive& archive) {
      int value = 0;
      archive.ReadInt(&value);
      EXPECT_EQ(value, 1);
      EXPECT_THROW(archive.ReadInt(&value), scfa::SerializationError); // one byte left
    });
    Read(Bytes().Str("abcdef").str().substr(0, 7u), [](scfa::ReadArchive& archive) {
      fa::string text;
      EXPECT_THROW(archive.ReadString(&text), scfa::SerializationError); // length 6, three bytes there
    });
    Read(std::string(), [](scfa::ReadArchive& archive) {
      EXPECT_THROW((void)archive.NextMarker(), scfa::SerializationError);
    });
  }

  TEST_F(
    ScfaBinaryArchive,
    UnknownMarkerByteThrows
  )
  {
    Read("X", [](scfa::ReadArchive& archive) {
      try {
        (void)archive.NextMarker();
        FAIL() << "no throw";
      } catch (const scfa::SerializationError& error) {
        EXPECT_NE(std::string(error.what()).find("wrong marker token 0x58"), std::string::npos) << error.what();
      }
    });
  }

  TEST_F(
    ScfaBinaryArchive,
    ReflectedObjectsAreFramedWithTheirTypeHandle
  )
  {
    ArchivePoint first{5, 2.5f, fa::string("alpha")};
    ArchivePoint second{-1, -0.25f, fa::string()};
    const std::string bytes = Write([&](scfa::WriteArchive& archive) {
      archive.Write(PointType(), &first, scfa::RRef{});
      archive.Write(PointType(), &second, scfa::RRef{});
    });

    const std::string expected = Bytes()
                                   .Token('{')
                                   .I32(-1)
                                   .Str(kPointTypeName)
                                   .I32(kPointVersion)
                                   .Point(5, 2.5f, "alpha")
                                   .Token('}')
                                   .Token('{')
                                   .I32(0)
                                   .Point(-1, -0.25f, "")
                                   .Token('}')
                                   .str();
    EXPECT_EQ(
      scfa_core_tests::ToHex(bytes.data(), bytes.size()), scfa_core_tests::ToHex(expected.data(), expected.size())
    );

    Read(bytes, [&](scfa::ReadArchive& archive) {
      ArchivePoint a;
      ArchivePoint b{9, 9.0f, fa::string("old")};
      archive.Read(PointType(), &a, scfa::RRef{});
      EXPECT_EQ(gLoadedVersion, kPointVersion);
      archive.Read(PointType(), &b, scfa::RRef{});
      EXPECT_EQ(a.x, 5);
      EXPECT_EQ(a.y, 2.5f);
      EXPECT_EQ(a.name.view(), "alpha"sv);
      EXPECT_EQ(b.x, -1);
      EXPECT_EQ(b.y, -0.25f);
      EXPECT_EQ(b.name.view(), ""sv);
    });
  }

  TEST_F(
    ScfaBinaryArchive,
    TheVersionComesFromTheArchive
  )
  {
    const std::string bytes =
      Bytes().Token('{').I32(-1).Str(kPointTypeName).I32(1).Point(1, 1.0f, "v1").Token('}').str();
    Read(bytes, [](scfa::ReadArchive& archive) {
      ArchivePoint point;
      archive.Read(scfa::RTypeOf<ArchivePoint>(), &point, scfa::RRef{});
      EXPECT_EQ(gLoadedVersion, 1);
      EXPECT_EQ(point.name.view(), "v1"sv);
    });
  }

  TEST_F(
    ScfaBinaryArchive,
    EndSectionForgetsTypeHandles
  )
  {
    ArchivePoint point{1, 2.0f, fa::string("p")};
    const std::string bytes = Write([&](scfa::WriteArchive& archive) {
      archive.Write(PointType(), &point, scfa::RRef{});
      archive.EndSection(false);
      archive.Write(PointType(), &point, scfa::RRef{});
    });
    const std::string once =
      Bytes().Token('{').I32(-1).Str(kPointTypeName).I32(kPointVersion).Point(1, 2.0f, "p").Token('}').str();
    EXPECT_EQ(bytes, once + once);
  }

  /**
   * The archive keeps the numbers of the types it met last in fewer places than there are types here: each keeps its
   * own number, whichever came before it.
   */
  TEST_F(
    ScfaBinaryArchive,
    EveryTypeKeepsItsNumber
  )
  {
    std::vector<std::unique_ptr<NamedTypeInfo>> types;
    Bytes expected;
    for (int number = 0; number < 300; ++number) {
      types.push_back(std::make_unique<NamedTypeInfo>("type" + std::to_string(number)));
      expected.I32(-1).Str(types.back()->GetName()).I32(0);
      expected.I32(number).I32(number / 2);
    }
    const auto body = [&](scfa::WriteArchive& archive) {
      for (std::size_t number = 0; number < types.size(); ++number) {
        archive.WriteRefCounts(types[number].get());
        archive.WriteRefCounts(types[number].get());
        archive.WriteRefCounts(types[number / 2].get());
      }
    };
    EXPECT_EQ(Write(body), expected.str());
    EXPECT_EQ(Write(body, WriterKind::FastSink), expected.str());
  }

  TEST_F(
    ScfaBinaryArchive,
    MalformedObjectsThrow
  )
  {
    ArchivePoint point;
    // A type name nobody registered.
    Read(Bytes().Token('{').I32(-1).Str("scfa_core_tests::NoSuchType").I32(1).str(), [&](scfa::ReadArchive& archive) {
      try {
        archive.Read(PointType(), &point, scfa::RRef{});
        FAIL() << "no throw";
      } catch (const scfa::SerializationError& error) {
        EXPECT_NE(std::string(error.what()).find("Unknown type: \"scfa_core_tests::NoSuchType\""), std::string::npos)
          << error.what();
      }
    });
    // A handle index before any type was named.
    Read(Bytes().Token('{').I32(0).str(), [&](scfa::ReadArchive& archive) {
      EXPECT_THROW(archive.Read(PointType(), &point, scfa::RRef{}), scfa::SerializationError);
    });
    // Something else where the object should start: the message names the token through ArchiveTokenTypeInfo.
    Read(Bytes().Token('}').str(), [&](scfa::ReadArchive& archive) {
      try {
        archive.Read(PointType(), &point, scfa::RRef{});
        FAIL() << "no throw";
      } catch (const scfa::SerializationError& error) {
        EXPECT_NE(std::string(error.what()).find("but found a OBJECT_TERMINATOR instead"), std::string::npos)
          << error.what();
      }
    });
    // A payload that does not end with `}`.
    Read(
      Bytes().Token('{').I32(-1).Str(kPointTypeName).I32(kPointVersion).Point(1, 1.0f, "x").Token('{').str(),
      [&](scfa::ReadArchive& archive) {
      EXPECT_THROW(archive.Read(PointType(), &point, scfa::RRef{}), scfa::SerializationError);
    }
    );
  }

  TEST_F(
    ScfaBinaryArchive,
    EveryTruncationOfAnObjectThrows
  )
  {
    ArchivePoint source{77, 0.5f, fa::string("truncate me")};
    const std::string bytes = Write([&](scfa::WriteArchive& archive) {
      archive.Write(PointType(), &source, scfa::RRef{});
    });
    ASSERT_GT(bytes.size(), 20u);
    for (std::size_t length = 0; length < bytes.size(); ++length) {
      Read(bytes.substr(0, length), [&](scfa::ReadArchive& archive) {
        ArchivePoint point;
        EXPECT_THROW(archive.Read(PointType(), &point, scfa::RRef{}), scfa::SerializationError) << "cut at " << length;
      });
    }
  }

  TEST_F(
    ScfaBinaryArchive,
    TypesWithoutASerializerAreRefused
  )
  {
    int value = 3;
    EXPECT_THROW(
      (void)Write([&](scfa::WriteArchive& archive) {
      archive.Write(scfa::RTypeOf<int>(), &value, scfa::RRef{});
    }),
      scfa::SerializationError
    );
    Read(Bytes().Token('{').str(), [&](scfa::ReadArchive& archive) {
      EXPECT_THROW(archive.Read(scfa::RTypeOf<int>(), &value, scfa::RRef{}), scfa::SerializationError);
    });
  }

  // ---------------------------------------------------------------------------------------------
  // Tracked pointers
  // ---------------------------------------------------------------------------------------------

  class ScfaArchivePointers : public ArchiveFixture
  {};

  TEST_F(
    ScfaArchivePointers,
    NewExistingAndNullPointers
  )
  {
    auto* const point = new ArchivePoint{7, 1.25f, fa::string("ptr")};
    const std::string bytes = Write([&](scfa::WriteArchive& archive) {
      archive.WritePointer(point, scfa::TrackedPointerState::Owned, scfa::RRef{});
      archive.WritePointer(point, scfa::TrackedPointerState::Unowned, scfa::RRef{});
      archive.WritePointer<ArchivePoint>(nullptr, scfa::TrackedPointerState::Unowned, scfa::RRef{});
    });
    delete point;

    const std::string expected = Bytes()
                                   .Token('N')
                                   .I32(-1)
                                   .Str(kPointTypeName)
                                   .I32(kPointVersion)
                                   .Point(7, 1.25f, "ptr")
                                   .Token('}')
                                   .Token('*')
                                   .I32(0)
                                   .Token('0')
                                   .str();
    EXPECT_EQ(
      scfa_core_tests::ToHex(bytes.data(), bytes.size()), scfa_core_tests::ToHex(expected.data(), expected.size())
    );

    ArchivePoint* owned = nullptr;
    Read(bytes, [&](scfa::ReadArchive& archive) {
      const scfa::RRef owner{};
      ArchivePoint* again = nullptr;
      auto* none = reinterpret_cast<ArchivePoint*>(&again); // anything non-null: a null pointer must overwrite it
      archive.ReadPointerOwned(&owned, &owner);
      archive.ReadPointer(&again, &owner);
      archive.ReadPointer(&none, &owner);
      ASSERT_NE(owned, nullptr);
      EXPECT_EQ(again, owned);
      EXPECT_EQ(none, nullptr);
      EXPECT_EQ(owned->x, 7);
      EXPECT_EQ(owned->y, 1.25f);
      EXPECT_EQ(owned->name.view(), "ptr"sv);
      archive.EndSection(false);
    });
    EXPECT_EQ(gPointsDeleted, 0); // owned by the reader: EndSection leaves it
    delete owned;
  }

  TEST_F(
    ScfaArchivePointers,
    EndSectionDeletesWhatNobodyOwned
  )
  {
    ArchivePoint point{1, 0.0f, fa::string("orphan")};
    const std::string bytes = Write([&](scfa::WriteArchive& archive) {
      archive.WritePointer(&point, scfa::TrackedPointerState::Owned, scfa::RRef{});
    });
    Read(bytes, [&](scfa::ReadArchive& archive) {
      const scfa::RRef owner{};
      ArchivePoint* borrowed = nullptr;
      archive.ReadPointer(&borrowed, &owner);
      ASSERT_NE(borrowed, nullptr);
      EXPECT_EQ(borrowed->name.view(), "orphan"sv);
      archive.EndSection(false);
    });
    EXPECT_EQ(gPointsDeleted, 1);
  }

  TEST_F(
    ScfaArchivePointers,
    OwnershipIsCheckedOnWrite
  )
  {
    ArchivePoint point;
    // Two owners.
    EXPECT_THROW(
      (void)Write([&](scfa::WriteArchive& archive) {
      archive.WritePointer(&point, scfa::TrackedPointerState::Owned, scfa::RRef{});
      archive.WritePointer(&point, scfa::TrackedPointerState::Owned, scfa::RRef{});
    }),
      scfa::SerializationError
    );
    // No owner by the end of the section.
    try {
      (void)Write([&](scfa::WriteArchive& archive) {
        archive.WritePointer(&point, scfa::TrackedPointerState::Unowned, scfa::RRef{});
      });
      FAIL() << "no throw";
    } catch (const scfa::SerializationError& error) {
      EXPECT_NE(
        std::string(error.what()).find("nobody claimed ownership of scfa_core_tests::ArchivePoint"), std::string::npos
      ) << error.what();
    }
    // Shared after owned.
    EXPECT_THROW(
      (void)Write([&](scfa::WriteArchive& archive) {
      archive.WritePointer(&point, scfa::TrackedPointerState::Owned, scfa::RRef{});
      archive.WritePointer(&point, scfa::TrackedPointerState::Shared, scfa::RRef{});
    }),
      scfa::SerializationError
    );
  }

  TEST_F(
    ScfaArchivePointers,
    PreCreatedPointersAreWrittenAsExisting
  )
  {
    ArchivePoint point;
    const std::string bytes = Write([&](scfa::WriteArchive& archive) {
      archive.PreCreatedPtr(scfa::MakeRRef(&point));
      archive.WritePointer(&point, scfa::TrackedPointerState::Unowned, scfa::RRef{});
    });
    EXPECT_EQ(bytes, Bytes().Token('*').I32(0).str());

    Read(bytes, [&](scfa::ReadArchive& archive) {
      const scfa::RRef owner{};
      archive.TrackPointer(scfa::MakeRRef(&point));
      ArchivePoint* read = nullptr;
      archive.ReadPointer(&read, &owner);
      EXPECT_EQ(read, &point);
      archive.EndSection(false);
    });
    EXPECT_EQ(gPointsDeleted, 0);

    EXPECT_THROW(
      (void)Write([&](scfa::WriteArchive& archive) {
      archive.PreCreatedPtr(scfa::RRef{nullptr, PointType()});
    }),
      scfa::SerializationError
    );
    EXPECT_THROW(
      (void)Write([&](scfa::WriteArchive& archive) {
      archive.PreCreatedPtr(scfa::MakeRRef(&point));
      archive.PreCreatedPtr(scfa::MakeRRef(&point));
    }),
      scfa::SerializationError
    );
  }

  TEST_F(
    ScfaArchivePointers,
    ConstructHooksRebuildFromTheirArguments
  )
  {
    ArchiveKeyed local{2};
    const std::string bytes = Write([&](scfa::WriteArchive& archive) {
      archive.WritePointer(&local, scfa::TrackedPointerState::Unowned, scfa::RRef{});
      archive.WritePointer(&local, scfa::TrackedPointerState::Unowned, scfa::RRef{});
    });
    // No member payload: only the hook's key between the handle and `}`.
    EXPECT_EQ(
      bytes, Bytes().Token('N').I32(-1).Str(kKeyedTypeName).I32(kKeyedVersion).I32(2).Token('}').Token('*').I32(0).str()
    );

    Read(bytes, [&](scfa::ReadArchive& archive) {
      const scfa::RRef owner{};
      ArchiveKeyed* first = nullptr;
      ArchiveKeyed* second = nullptr;
      archive.ReadPointer(&first, &owner);
      archive.ReadPointer(&second, &owner);
      EXPECT_EQ(first, &gKeyedInstances[2]); // the cached instance, not a new object
      EXPECT_EQ(second, first);
      archive.EndSection(false); // Owned by the hook: not deleted
    });
  }

  TEST_F(
    ScfaArchivePointers,
    BadPointerTokensThrow
  )
  {
    Read(Bytes().Token('*').I32(0).str(), [](scfa::ReadArchive& archive) {
      const scfa::RRef owner{};
      ArchivePoint* point = nullptr;
      EXPECT_THROW(archive.ReadPointer(&point, &owner), scfa::SerializationError); // no pointer 0 yet
    });
    Read(Bytes().Token('{').str(), [](scfa::ReadArchive& archive) {
      const scfa::RRef owner{};
      ArchivePoint* point = nullptr;
      EXPECT_THROW(archive.ReadPointer(&point, &owner), scfa::SerializationError);
    });
    // A keyed object where an ArchivePoint is expected.
    ArchiveKeyed local{0};
    const std::string keyed = Write([&](scfa::WriteArchive& archive) {
      archive.WritePointer(&local, scfa::TrackedPointerState::Unowned, scfa::RRef{});
    });
    Read(keyed, [](scfa::ReadArchive& archive) {
      const scfa::RRef owner{};
      ArchivePoint* point = nullptr;
      EXPECT_THROW(archive.ReadPointer(&point, &owner), scfa::SerializationError);
    });
  }

  // ---------------------------------------------------------------------------------------------
  // Text archive
  // ---------------------------------------------------------------------------------------------

  std::string WriteText(
    const std::function<void(scfa::WriteArchive&)>& body
  )
  {
    auto* const text = new std::ostringstream;
    const std::shared_ptr<std::ostream> stream(text);
    {
      std::unique_ptr<scfa::WriteArchive> archive(scfa::CreateTextWriteArchive(stream));
      body(*archive);
      archive->Close();
    }
    return text->str();
  }

  void ReadText(
    const std::string& text,
    const std::function<void(scfa::ReadArchive&)>& body
  )
  {
    const std::shared_ptr<std::istream> stream(new std::istringstream(text));
    std::unique_ptr<scfa::ReadArchive> archive(scfa::CreateTextReadArchive(stream));
    body(*archive);
  }

  TEST(
    ScfaTextArchive,
    ScalarsAreSpaceSeparatedTokens
  )
  {
    const std::string text = WriteText([](scfa::WriteArchive& archive) {
      archive.WriteInt(-7);
      archive.WriteBool(true);
      archive.WriteMarker(std::to_underlying(scfa::ArchiveToken::ObjectStart));
      archive.WriteUByte(200);
      archive.WriteByte(-5);
      archive.WriteFloat(1.5f);
      archive.WriteUInt64((std::numeric_limits<std::uint64_t>::max)());
      archive.WriteShort(-300);
      archive.WriteMarker(std::to_underlying(scfa::ArchiveToken::ObjectTerminator));
    });
    EXPECT_EQ(text, "-7 1 { 200 -5 1.5 18446744073709551615 -300 } ");

    ReadText(text, [](scfa::ReadArchive& archive) {
      int i = 0;
      bool b = false;
      unsigned __int8 ub = 0;
      __int8 sb = 0;
      float f = 0.0f;
      std::uint64_t u64 = 0;
      short s = 0;
      archive.ReadInt(&i);
      archive.ReadBool(&b);
      EXPECT_EQ(archive.NextMarker(), std::to_underlying(scfa::ArchiveToken::ObjectStart));
      archive.ReadUByte(&ub);
      archive.ReadByte(&sb);
      archive.ReadFloat(&f);
      archive.ReadUInt64(&u64);
      archive.ReadShort(&s);
      EXPECT_EQ(archive.NextMarker(), std::to_underlying(scfa::ArchiveToken::ObjectTerminator));
      EXPECT_EQ(i, -7);
      EXPECT_TRUE(b);
      EXPECT_EQ(ub, 200);
      EXPECT_EQ(sb, -5);
      EXPECT_EQ(f, 1.5f);
      EXPECT_EQ(u64, (std::numeric_limits<std::uint64_t>::max)());
      EXPECT_EQ(s, -300);
    });
  }

  TEST(
    ScfaTextArchive,
    NumbersThatEachLibraryReadsInItsOwnWay
  )
  {
    ReadText("5000000000 7", [](scfa::ReadArchive& archive) {
      long value = 0;
      archive.ReadLong(&value);
      EXPECT_EQ(value, (std::numeric_limits<std::int32_t>::max)()); // a long has 32 bits here (issue #1087)
    });
    ReadText("5000000000", [](scfa::ReadArchive& archive) {
      unsigned long value = 0;
      archive.ReadULong(&value);
      EXPECT_EQ(value, (std::numeric_limits<std::uint32_t>::max)());
    });
    ReadText("1.#INF inf -inf nothing 2.5", [](scfa::ReadArchive& archive) {
      const float infinity = std::numeric_limits<float>::infinity();
      for (const float right : {infinity, infinity, -infinity, 0.0f, 2.5f, 2.5f}) { // the last: the archive has ended
        static float value = 0.0f;
        archive.ReadFloat(&value);
        EXPECT_EQ(value, right);
      }
    });
    EXPECT_EQ(
      WriteText([](scfa::WriteArchive& archive) {
      archive.WriteFloat(-std::numeric_limits<float>::infinity());
      archive.WriteFloat(1234567.0f);
      archive.WriteFloat(-0.0f);
    }),
      "-inf 1.23457e+06 -0 "
    );
  }

  TEST(
    ScfaTextArchive,
    StringsAreQuotedAndEscaped
  )
  {
    fa::string tricky(std::string_view("a\"b\\c\n\t\x01\x7f\xe9z", 11u));
    const std::string text = WriteText([&](scfa::WriteArchive& archive) {
      archive.WriteString(&tricky);
    });
    EXPECT_EQ(text, "\"a\\\"b\\\\c\\n\\t\\001\\177\\351z\"\n");

    ReadText(text + "\"\"\n", [&](scfa::ReadArchive& archive) {
      fa::string back;
      archive.ReadString(&back);
      EXPECT_EQ(back.view(), tricky.view());
      archive.ReadString(&back);
      EXPECT_EQ(back.view(), ""sv);
    });
  }

  TEST(
    ScfaTextArchive,
    MalformedStringsThrow
  )
  {
    for (const char* const bad : {"no quote", "\"never closed", "\"bad escape \\q\"", ""}) {
      ReadText(bad, [&](scfa::ReadArchive& archive) {
        fa::string out;
        EXPECT_THROW(archive.ReadString(&out), scfa::SerializationError) << bad;
      });
    }
  }

  TEST(
    ScfaTextArchive,
    BytesAreHexPairsInGroupsOfFour
  )
  {
    const std::string text = WriteText([](scfa::WriteArchive& archive) {
      char five[] = {0x00, 0x01, 0x02, 0x03, static_cast<char>(0xAB)};
      archive.WriteBytes(five, sizeof(five));
      char none[1] = {};
      archive.WriteBytes(none, 0u);
    });
    EXPECT_EQ(text, "00 01 02 03  ab \n");

    std::string row(32u, '\0');
    for (std::size_t index = 0; index < row.size(); ++index) {
      row[index] = static_cast<char>(index);
    }
    const std::string full = WriteText([&](scfa::WriteArchive& archive) {
      archive.WriteBytes(row.data(), row.size());
    });
    // 32 to a line, which ends at the 32nd byte without a trailing separator.
    EXPECT_EQ(
      full, "00 01 02 03  04 05 06 07  08 09 0a 0b  0c 0d 0e 0f  10 11 12 13  14 15 16 17  18 19 1a 1b  1c 1d 1e 1f\n"
    );

    ReadText(full, [&](scfa::ReadArchive& archive) {
      std::string back(32u, 'x');
      archive.ReadBytes(back.data(), back.size());
      EXPECT_EQ(back, row);
    });
  }

  TEST(
    ScfaTextArchive,
    ReflectedObjectRoundTrip
  )
  {
    ArchivePoint point{12, 0.75f, fa::string("text point")};
    const std::string text = WriteText([&](scfa::WriteArchive& archive) {
      archive.Write(scfa::RTypeOf<ArchivePoint>(), &point, scfa::RRef{});
    });
    EXPECT_EQ(text, std::string("{ -1 \"") + kPointTypeName + "\"\n3 12 0.75 \"text point\"\n} ");

    ReadText(text, [](scfa::ReadArchive& archive) {
      ArchivePoint back;
      archive.Read(scfa::RTypeOf<ArchivePoint>(), &back, scfa::RRef{});
      EXPECT_EQ(back.x, 12);
      EXPECT_EQ(back.y, 0.75f);
      EXPECT_EQ(back.name.view(), "text point"sv);
    });
  }

  TEST(
    ScfaTextArchive,
    UnknownMarkerThrows
  )
  {
    ReadText("?", [](scfa::ReadArchive& archive) {
      EXPECT_THROW((void)archive.NextMarker(), scfa::SerializationError);
    });
  }

  // ---------------------------------------------------------------------------------------------
  // ArchiveToken reflection and the construct/save result helpers
  // ---------------------------------------------------------------------------------------------

  TEST(
    ScfaArchiveToken,
    EnumTypeNamesEveryToken
  )
  {
    const scfa::RType* const type = scfa::RTypeOf<scfa::ArchiveToken>();
    ASSERT_NE(type, nullptr);
    EXPECT_STREQ(type->GetName(), "ArchiveToken");
    EXPECT_EQ(type->size_, static_cast<int>(sizeof(scfa::ArchiveToken)));
    EXPECT_EQ(scfa::REF_FindTypeNamed("ArchiveToken"), type);

    const scfa::REnumType* const enumType = type->IsEnumType();
    ASSERT_NE(enumType, nullptr);
    const auto& options = enumType->GetEnumOptions();
    ASSERT_EQ(options.size(), 5u);
    const char* const names[] = {
      "OBJECT_TERMINATOR", "NEW_OBJECT_TOKEN", "NULL_POINTER_TOKEN", "EXISTING_POINTER_TOKEN", "OBJECT_START"
    };
    for (std::size_t index = 0; index < 5u; ++index) {
      EXPECT_EQ(options[index].mValue, static_cast<int>(index));
      EXPECT_STREQ(options[index].mName, names[index]);
    }
  }

  TEST(
    ScfaArchiveToken,
    LexicalFormBothWays
  )
  {
    scfa::ArchiveToken token = scfa::ArchiveToken::ExistingPointerToken;
    const scfa::RRef ref = scfa::RRef_ArchiveToken(&token);
    ASSERT_NE(ref.mType, nullptr);
    EXPECT_EQ(ref.GetLexical().view(), "EXISTING_POINTER_TOKEN"sv);

    EXPECT_TRUE(ref.SetLexical("null_pointer_token")); // names match without case
    EXPECT_EQ(token, scfa::ArchiveToken::NullPointerToken);
    EXPECT_TRUE(ref.SetLexical("4"));
    EXPECT_EQ(token, scfa::ArchiveToken::ObjectStart);
    EXPECT_FALSE(ref.SetLexical("NOT_A_TOKEN"));
    EXPECT_EQ(token, scfa::ArchiveToken::ObjectStart);

    token = static_cast<scfa::ArchiveToken>(9);
    EXPECT_EQ(ref.GetLexical().view(), "9"sv); // no name: the number
  }

  TEST(
    ScfaSerResults,
    ConstructResultStates
  )
  {
    int object = 0;
    const scfa::RRef ref{&object, scfa::RTypeOf<int>()};

    scfa::SerConstructResult owned{};
    owned.SetOwned(ref, 0u);
    EXPECT_EQ(owned.mInfo.state, scfa::TrackedPointerState::Owned);
    EXPECT_EQ(owned.mInfo.object, &object);
    EXPECT_EQ(owned.mInfo.type, ref.mType);
    EXPECT_TRUE(owned.mLoadMembers);

    scfa::SerConstructResult unowned{};
    unowned.SetUnowned(ref, 1u);
    EXPECT_EQ(unowned.mInfo.state, scfa::TrackedPointerState::Unowned);
    EXPECT_FALSE(unowned.mLoadMembers);

    scfa::SerConstructResult shared{};
    const std::shared_ptr<void> holder(new int(5));
    shared.SetShared(holder, ref.mType, 1u);
    EXPECT_EQ(shared.mInfo.state, scfa::TrackedPointerState::Shared);
    EXPECT_EQ(shared.mInfo.object, holder.get());
    EXPECT_EQ(shared.mInfo.sharedPtr.get(), holder.get());
    EXPECT_FALSE(shared.mLoadMembers);

    EXPECT_NONFATAL_FAILURE(owned.SetOwned(ref, 0u), "mInfo.mState == RESERVED");
  }

  TEST(
    ScfaSerResults,
    SaveConstructArgsResultStates
  )
  {
    scfa::SerSaveConstructArgsResult owned{};
    owned.SetOwned(0u);
    EXPECT_EQ(owned.mOwnership, scfa::TrackedPointerState::Owned);
    EXPECT_TRUE(owned.mWriteMembers);

    scfa::SerSaveConstructArgsResult unowned{};
    unowned.SetUnowned(1u);
    EXPECT_EQ(unowned.mOwnership, scfa::TrackedPointerState::Unowned);
    EXPECT_FALSE(unowned.mWriteMembers);

    scfa::SerSaveConstructArgsResult shared{};
    shared.SetShared(0u);
    EXPECT_EQ(shared.mOwnership, scfa::TrackedPointerState::Shared);

    EXPECT_NONFATAL_FAILURE(shared.SetShared(0u), "mOwnership == RESERVED");
  }

  TEST(
    ScfaSerResults,
    RRefCompareOrdersByTypeThenObject
  )
  {
    int a = 0;
    int b = 0;
    scfa::RType* const intType = scfa::RTypeOf<int>();
    scfa::RType* const floatType = scfa::RTypeOf<float>();
    const scfa::RRefCompare less{};
    int* const low = (&a < &b) ? &a : &b;
    int* const high = (&a < &b) ? &b : &a;
    EXPECT_TRUE(less(scfa::RRef{low, intType}, scfa::RRef{high, intType}));
    EXPECT_FALSE(less(scfa::RRef{high, intType}, scfa::RRef{low, intType}));
    EXPECT_FALSE(less(scfa::RRef{low, intType}, scfa::RRef{low, intType}));
    // Different types: the type decides, whatever the objects.
    const bool intFirst = intType < floatType;
    EXPECT_EQ(less(scfa::RRef{high, intType}, scfa::RRef{low, floatType}), intFirst);
    EXPECT_EQ(less(scfa::RRef{low, floatType}, scfa::RRef{high, intType}), !intFirst);
  }
  /**
   * At the end of the text nothing is read, and the old value stays as it is, a NaN with its sign too.
   */
  TEST(
    ScfaTextArchive,
    AFloatThatIsNotThereLeavesTheOldOne
  )
  {
    ReadText("", [](scfa::ReadArchive& archive) {
      float value = platform::kPositiveNaN;
      archive.ReadFloat(&value);
      EXPECT_EQ(std::bit_cast<std::uint32_t>(value), std::bit_cast<std::uint32_t>(platform::kPositiveNaN));
    });
  }

} // namespace

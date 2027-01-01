// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The reflected types of src/moho/serialization through WriteArchive/ReadArchive, as a save game and a replay
// keyframe write them: the saved-game header and its army rows, SBlackListInfo and its vector, SBuildReserveInfo, an
// empty CPrefetchSet, and the file header layout. Each archive is checked against bytes built by hand from the
// format ReflectionTestSupport.h describes, read back, and cut or corrupted to check that a bad archive throws.
//
// No resource, entity or unit is built: weak pointers are empty, the launch info is null, the prefetch set is empty.

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <exception>
#include <string>
#include <string_view>
#include <gtest/gtest.h>
#include <gtest/gtest-spi.h>

#include "ReflectionTestSupport.h"
#include "scfa/core/containers/ReadArchive.h"
#include "scfa/core/containers/WriteArchive.h"
#include "scfa/core/reflection/Reflection.h"
#include "scfa/core/reflection/SerializationError.h"
#include "legacy/containers/String.h"
#include "legacy/containers/Vector.h"
#include "moho/entity/Entity.h"
#include "moho/misc/LaunchInfoBase.h"
#include "moho/serialization/CPrefetchSet.h"
#include "moho/serialization/PrefetchHandleBaseVectorReflection.h"
#include "moho/serialization/SBlackListInfo.h"
#include "moho/serialization/SBlackListInfoVectorReflection.h"
#include "moho/serialization/SBuildReserveInfo.h"
#include "moho/serialization/SSavedGameArmyInfo.h"
#include "moho/serialization/SSavedGameArmyInfoVectorReflection.h"
#include "moho/serialization/SSavedGameHeader.h"
#include "moho/serialization/SaveGameFileHeader.h"
#include "moho/unit/CUnitCommand.h"
#include "moho/unit/core/Unit.h"

namespace
{
  using scfa_reflection_tests::ArchiveFixture;
  using scfa_reflection_tests::Bytes;
  using scfa_reflection_tests::ToHex;
  using scfa_reflection_tests::WriterKind;
  using namespace std::string_view_literals;

  constexpr const char* kHeaderName = "SSavedGameHeader";
  constexpr const char* kArmyVectorName = "vector<SSavedGameArmyInfo>";
  constexpr const char* kArmyName = "SSavedGameArmyInfo";

  moho::SSavedGameHeader MakeHeader()
  {
    moho::SSavedGameHeader header;
    header.mMapName = fa::string("/maps/SCMP_009/SCMP_009_scenario.lua");
    header.mFocusArmy = 2;
    moho::SSavedGameArmyInfo alice;
    alice.mPlayerName = fa::string("Alice");
    moho::SSavedGameArmyInfo bob;
    bob.mPlayerName = fa::string("a player name longer than sixteen bytes");
    header.mArmyInfo.push_back(alice);
    header.mArmyInfo.push_back(bob);
    header.mScenarioInfoText = fa::string("ScenarioInfo = { name = 'Seton' }");
    return header;
  }

  /**
   * The bytes of MakeHeader().
   */
  std::string ExpectedHeaderBytes(
    const std::int32_t headerVersion = 3
  )
  {
    return Bytes()
      .NewObject(kHeaderName, headerVersion)
      .I32(0x14)
      .Str("/maps/SCMP_009/SCMP_009_scenario.lua")
      .I32(2)
      .NewObject(kArmyVectorName, 1)
      .U32(2)
      .NewObject(kArmyName, 0)
      .Str("Alice")
      .End()
      .KnownObject(2)
      .Str("a player name longer than sixteen bytes")
      .End()
      .End()
      .Str("ScenarioInfo = { name = 'Seton' }")
      .Token('0') // the launch info: a null shared pointer
      .End()
      .str();
  }

  void ExpectSameHeader(
    const moho::SSavedGameHeader& actual,
    const moho::SSavedGameHeader& expected
  )
  {
    EXPECT_EQ(actual.mVersion, expected.mVersion);
    EXPECT_EQ(actual.mMapName.view(), expected.mMapName.view());
    EXPECT_EQ(actual.mFocusArmy, expected.mFocusArmy);
    ASSERT_EQ(actual.mArmyInfo.size(), expected.mArmyInfo.size());
    for (std::size_t index = 0; index < expected.mArmyInfo.size(); ++index) {
      EXPECT_EQ(actual.mArmyInfo[index].mPlayerName.view(), expected.mArmyInfo[index].mPlayerName.view()) << index;
    }
    EXPECT_EQ(actual.mScenarioInfoText.view(), expected.mScenarioInfoText.view());
    EXPECT_EQ(actual.mLaunchInfo.get(), nullptr);
  }

  class SavedGameSerialization : public ArchiveFixture
  {
  protected:
    static scfa::RType* HeaderType()
    {
      return scfa::RTypeOf<moho::SSavedGameHeader>();
    }
  };

  TEST_F(
    SavedGameSerialization,
    TypesAreRegisteredAsTheBinaryNamesThem
  )
  {
    scfa::RType* const header = HeaderType();
    ASSERT_NE(header, nullptr);
    EXPECT_STREQ(header->GetName(), kHeaderName);
    EXPECT_EQ(header->version_, 3);
    EXPECT_EQ(header->size_, static_cast<int>(sizeof(moho::SSavedGameHeader)));
    EXPECT_EQ(moho::SSavedGameHeader::StaticGetClass(), header);

    scfa::RType* const army = moho::SSavedGameArmyInfo::StaticGetClass();
    EXPECT_STREQ(army->GetName(), kArmyName);
    EXPECT_EQ(army->version_, 0);
    EXPECT_EQ(army->size_, static_cast<int>(sizeof(moho::SSavedGameArmyInfo)));

    scfa::RType* const vector = scfa::ResolveSavedGameArmyInfoVectorType();
    EXPECT_STREQ(vector->GetName(), kArmyVectorName);
    EXPECT_EQ(vector->version_, 1);
    EXPECT_EQ(vector, scfa::RTypeOf<fa::vector<moho::SSavedGameArmyInfo>>());
    EXPECT_NE(vector->IsIndexed(), nullptr);
    EXPECT_EQ(vector->IsPointer(), nullptr);
  }

  TEST_F(
    SavedGameSerialization,
    AHeaderStartsAtVersion0x14
  )
  {
    const moho::SSavedGameHeader header;
    EXPECT_EQ(header.mVersion, 0x14);
    EXPECT_EQ(header.mFocusArmy, 0);
    EXPECT_TRUE(header.mMapName.view().empty());
    EXPECT_TRUE(header.mArmyInfo.empty());
    EXPECT_TRUE(header.mScenarioInfoText.view().empty());
    EXPECT_EQ(header.mLaunchInfo.get(), nullptr);

    const moho::SSavedGameHeader source = MakeHeader();
    const moho::SSavedGameHeader copy(source);
    ExpectSameHeader(copy, source);
    moho::SSavedGameHeader assigned;
    assigned = source;
    ExpectSameHeader(assigned, source);
  }

  TEST_F(
    SavedGameSerialization,
    HeaderHasItsDocumentedBytes
  )
  {
    const moho::SSavedGameHeader header = MakeHeader();
    const std::string bytes = Write([&](scfa::WriteArchive& archive) {
      archive.Write(HeaderType(), &header, scfa::RRef{});
    });
    EXPECT_EQ(ToHex(bytes), ToHex(ExpectedHeaderBytes()));

    // A replay keyframe writes the same bytes through the fast archive.
    const std::string fast = Write([&](scfa::WriteArchive& archive) {
      archive.Write(HeaderType(), &header, scfa::RRef{});
    }, WriterKind::FastSink);
    EXPECT_EQ(ToHex(fast), ToHex(bytes));
  }

  TEST_F(
    SavedGameSerialization,
    HeaderReadsBackOverAnotherOne
  )
  {
    const moho::SSavedGameHeader source = MakeHeader();
    moho::SSavedGameHeader back;
    back.mVersion = 1;
    back.mMapName = fa::string("stale");
    back.mArmyInfo.resize(5);
    Read(ExpectedHeaderBytes(), [&](scfa::ReadArchive& archive) {
      archive.Read(HeaderType(), &back, scfa::RRef{});
    });
    ExpectSameHeader(back, source);
  }

  TEST_F(
    SavedGameSerialization,
    HeaderRoundTripsThroughTheTextArchive
  )
  {
    const moho::SSavedGameHeader source = MakeHeader();
    const std::string text = WriteText([&](scfa::WriteArchive& archive) {
      archive.Write(HeaderType(), &source, scfa::RRef{});
    });
    EXPECT_NE(text.find("\"SSavedGameHeader\""), std::string::npos) << text;
    EXPECT_NE(text.find("\"Alice\""), std::string::npos) << text;

    moho::SSavedGameHeader back;
    ReadText(text, [&](scfa::ReadArchive& archive) {
      archive.Read(HeaderType(), &back, scfa::RRef{});
    });
    ExpectSameHeader(back, source);
  }

  TEST_F(
    SavedGameSerialization,
    AnOlderHeaderVersionIsRefused
  )
  {
    moho::SSavedGameHeader back;
    Read(ExpectedHeaderBytes(2), [&](scfa::ReadArchive& archive) {
      try {
        archive.Read(HeaderType(), &back, scfa::RRef{});
        ADD_FAILURE() << "no throw";
      } catch (const std::exception& error) {
        EXPECT_STREQ(error.what(), "WrongVersion");
      }
    });
  }

  TEST_F(
    SavedGameSerialization,
    ArmyVectorIsIndexedThroughReflection
  )
  {
    scfa::RType* const type = scfa::ResolveSavedGameArmyInfoVectorType();
    const scfa::RIndexed* const indexed = type->IsIndexed();
    ASSERT_NE(indexed, nullptr);

    fa::vector<moho::SSavedGameArmyInfo> armies;
    const scfa::RRef ref{&armies, type};
    EXPECT_EQ(ref.GetCount(), 0u);
    indexed->SetCount(&armies, 3);
    ASSERT_EQ(armies.size(), 3u);
    EXPECT_EQ(ref.GetCount(), 3u);
    armies[2].mPlayerName = fa::string("third");

    const scfa::RRef third = ref[2];
    EXPECT_EQ(third.mObj, &armies[2]);
    EXPECT_STREQ(third.GetName(), kArmyName);

    const std::string lexical(ref.GetLexical().view());
    EXPECT_EQ(lexical.substr(0, std::strlen(kArmyVectorName) + 4), std::string(kArmyVectorName) + " at ");
    EXPECT_EQ(lexical.substr(lexical.size() - 8), ", size=3");

    // Out of range: the element type with no object.
    scfa::RRef outside{};
    EXPECT_NONFATAL_FAILURE(outside = indexed->SubscriptIndex(&armies, 3), "storage->size()");
    EXPECT_EQ(outside.mObj, nullptr);
    EXPECT_STREQ(outside.GetName(), kArmyName);

    scfa::RRef packed{};
    EXPECT_EQ(scfa::RRef_SSavedGameArmyInfo(&packed, &armies[0]), &packed);
    EXPECT_EQ(packed.mObj, &armies[0]);
    EXPECT_EQ(scfa::RRef_SSavedGameArmyInfo(nullptr, &armies[0]), nullptr);

    indexed->SetCount(&armies, 1);
    EXPECT_EQ(armies.size(), 1u);
  }

  // ---------------------------------------------------------------------------------------------
  // Blacklist rows, build reservations, prefetch sets
  // ---------------------------------------------------------------------------------------------

  TEST_F(
    SavedGameSerialization,
    BlackListRowsWriteTheirWeakEntityThenTheValue
  )
  {
    // The vector (version 1): the count, then each row.
    scfa::RType* const type = scfa::RTypeOf<fa::vector<moho::SBlackListInfo>>();
    ASSERT_NE(type, nullptr);
    EXPECT_STREQ(type->GetName(), "vector<SBlackListInfo>");
    EXPECT_STREQ(moho::SBlackListInfo::StaticGetClass()->GetName(), "SBlackListInfo");

    fa::vector<moho::SBlackListInfo> rows;
    type->IsIndexed()->SetCount(&rows, 2);
    ASSERT_EQ(rows.size(), 2u);
    rows[0].mValue = 17;
    rows[1].mValue = -4;

    const std::string bytes = Write([&](scfa::WriteArchive& archive) {
      archive.Write(type, &rows, scfa::RRef{});
    });
    const std::string expected = Bytes()
                                   .NewObject("vector<SBlackListInfo>", 1)
                                   .U32(2)
                                   .NewObject("SBlackListInfo", 0)
                                   .NewObject("WeakPtr<Entity>", 1)
                                   .Token('0')
                                   .End()
                                   .I32(17)
                                   .End()
                                   .KnownObject(1)
                                   .KnownObject(2)
                                   .Token('0')
                                   .End()
                                   .I32(-4)
                                   .End()
                                   .End()
                                   .str();
    EXPECT_EQ(ToHex(bytes), ToHex(expected));

    fa::vector<moho::SBlackListInfo> back;
    Read(bytes, [&](scfa::ReadArchive& archive) {
      archive.Read(type, &back, scfa::RRef{});
    });
    ASSERT_EQ(back.size(), 2u);
    EXPECT_EQ(back[0].mValue, 17);
    EXPECT_EQ(back[1].mValue, -4);
    EXPECT_EQ(back[0].mEntity.GetObjectPtr(), nullptr);

    const scfa::RRef second = scfa::RRef{&rows, type}[1];
    EXPECT_EQ(second.mObj, &rows[1]);
    EXPECT_STREQ(second.GetName(), "SBlackListInfo");
  }

  TEST_F(
    SavedGameSerialization,
    BuildReservationsWriteTwoWeakPointers
  )
  {
    // SBuildReserveInfo: WeakPtr<Unit> then WeakPtr<CUnitCommand>, each version 1 (UnitWeakPtrReflection.cpp,
    // CUnitCommandWeakPtrReflection.cpp), each an unowned tracked pointer.
    scfa::RType* const type = scfa::RTypeOf<moho::SBuildReserveInfo>();
    ASSERT_NE(type, nullptr);
    EXPECT_STREQ(type->GetName(), "SBuildReserveInfo");
    EXPECT_EQ(type->size_, static_cast<int>(sizeof(moho::SBuildReserveInfo)));

    const moho::SBuildReserveInfo info{};
    const std::string bytes = Write([&](scfa::WriteArchive& archive) {
      archive.Write(type, &info, scfa::RRef{});
      archive.Write(type, &info, scfa::RRef{});
    });
    const std::string expected = Bytes()
                                   .NewObject("SBuildReserveInfo", 0)
                                   .NewObject("WeakPtr<Unit>", 1)
                                   .Token('0')
                                   .End()
                                   .NewObject("WeakPtr<CUnitCommand>", 1)
                                   .Token('0')
                                   .End()
                                   .End()
                                   .KnownObject(0)
                                   .KnownObject(1)
                                   .Token('0')
                                   .End()
                                   .KnownObject(2)
                                   .Token('0')
                                   .End()
                                   .End()
                                   .str();
    EXPECT_EQ(ToHex(bytes), ToHex(expected));

    moho::SBuildReserveInfo back{};
    Read(bytes, [&](scfa::ReadArchive& archive) {
      archive.Read(type, &back, scfa::RRef{});
      archive.Read(type, &back, scfa::RRef{});
    });
    EXPECT_EQ(back.mUnit.GetObjectPtr(), nullptr);
    EXPECT_EQ(back.mCom.GetObjectPtr(), nullptr);
  }

  TEST_F(
    SavedGameSerialization,
    AnEmptyPrefetchSetIsAnEmptyHandleVector
  )
  {
    // CPrefetchSet::MemberSerialize writes the set as its handle vector (vector<PrefetchHandleBase>, version 1).
    scfa::RType* const type = scfa::RTypeOf<moho::CPrefetchSet>();
    ASSERT_NE(type, nullptr);
    EXPECT_STREQ(type->GetName(), "CPrefetchSet");
    scfa::RType* const vector = scfa::ResolvePrefetchHandleBaseVectorType();
    EXPECT_STREQ(vector->GetName(), "vector<PrefetchHandleBase>");
    EXPECT_EQ(vector->version_, 1);

    moho::CPrefetchSet set;
    const std::string bytes = Write([&](scfa::WriteArchive& archive) {
      archive.Write(type, &set, scfa::RRef{});
    });
    const std::string expected =
      Bytes().NewObject("CPrefetchSet", 0).NewObject("vector<PrefetchHandleBase>", 1).U32(0).End().End().str();
    EXPECT_EQ(ToHex(bytes), ToHex(expected));

    // Indexed access over default (empty) handles.
    vector->IsIndexed()->SetCount(&set.mHandles, 2);
    EXPECT_EQ(scfa::RRef(&set.mHandles, vector).GetCount(), 2u);
    const scfa::RRef first = scfa::RRef(&set.mHandles, vector)[0];
    EXPECT_EQ(first.mObj, &set.mHandles[0]);
    EXPECT_STREQ(first.GetName(), "PrefetchHandleBase");
  }

  TEST_F(
    SavedGameSerialization,
    ReadingAPrefetchSetReplacesItsHandles
  )
  {
    // A set holding two empty handles, read from an archive of an empty set, ends with none.
    moho::CPrefetchSet empty;
    const std::string bytes = Write([&](scfa::WriteArchive& archive) {
      archive.Write(scfa::RTypeOf<moho::CPrefetchSet>(), &empty, scfa::RRef{});
    });

    moho::CPrefetchSet set;
    scfa::ResolvePrefetchHandleBaseVectorType()->IsIndexed()->SetCount(&set.mHandles, 2);
    ASSERT_EQ(set.mHandles.size(), 2u);
    Read(bytes, [&](scfa::ReadArchive& archive) {
      archive.Read(scfa::RTypeOf<moho::CPrefetchSet>(), &set, scfa::RRef{});
    });
    EXPECT_EQ(set.mHandles.size(), 0u);
  }

  TEST(
    SavedGameFileHeader,
    LayoutAndDefaultsMatchTheBinary
  )
  {
    // The 0x2028-byte file header: "RGMH" magic, version 1, its own size, then the preview and game id words and
    // two 1024-unit UTF-16 strings.
    const moho::SSaveGameFileHeader header{};
    unsigned char raw[4];
    std::memcpy(raw, &header.mMagic, 4u);
    EXPECT_EQ(std::string(reinterpret_cast<const char*>(raw), 4u), "RGMH");
    EXPECT_EQ(header.mVersion, 1u);
    EXPECT_EQ(header.mByteSize, 0x2028u);
    EXPECT_EQ(sizeof(moho::SSaveGameFileHeader), 0x2028u);
    EXPECT_EQ(offsetof(moho::SSaveGameFileHeader, mPreviewOffsetLow), 0x0Cu);
    EXPECT_EQ(offsetof(moho::SSaveGameFileHeader, mGameIdPart1), 0x18u);
    EXPECT_EQ(offsetof(moho::SSaveGameFileHeader, mGameIdPart2), 0x24u);
    EXPECT_EQ(offsetof(moho::SSaveGameFileHeader, mAppNameUtf16), 0x28u);
    EXPECT_EQ(offsetof(moho::SSaveGameFileHeader, mSessionNameUtf16), 0x828u);
    EXPECT_EQ(offsetof(moho::SSaveGameFileHeader, mReservedTail), 0x1028u);
    EXPECT_EQ(header.mAppNameUtf16[0], u'\0');
    EXPECT_EQ(header.mPreviewByteSize, 0u);
  }

  // ---------------------------------------------------------------------------------------------
  // Broken archives
  // ---------------------------------------------------------------------------------------------

  class SerializationRobustness : public SavedGameSerialization
  {};

  TEST_F(
    SerializationRobustness,
    EveryTruncationOfAHeaderThrows
  )
  {
    const std::string bytes = ExpectedHeaderBytes();
    for (std::size_t length = 0; length < bytes.size(); ++length) {
      Read(bytes.substr(0, length), [&](scfa::ReadArchive& archive) {
        moho::SSavedGameHeader back;
        EXPECT_THROW(archive.Read(HeaderType(), &back, scfa::RRef{}), scfa::SerializationError) << "cut at " << length;
      });
    }
  }

  TEST_F(
    SerializationRobustness,
    AnArmyCountPastTheDataThrows
  )
  {
    // The count says three rows, two follow.
    std::string bytes = ExpectedHeaderBytes();
    const std::string count2 = Bytes().U32(2).str();
    const std::size_t at = bytes.find(count2, bytes.find(kArmyVectorName));
    ASSERT_NE(at, std::string::npos);
    bytes.replace(at, 4u, Bytes().U32(3).str());
    Read(bytes, [&](scfa::ReadArchive& archive) {
      moho::SSavedGameHeader back;
      EXPECT_THROW(archive.Read(HeaderType(), &back, scfa::RRef{}), scfa::SerializationError);
    });
  }

  TEST_F(
    SerializationRobustness,
    AHugeArmyCountThrowsInsteadOfCrashing
  )
  {
    for (const std::uint32_t count : {0x7FFFFFFFu, 0xFFFFFFFFu}) {
      std::string bytes = ExpectedHeaderBytes();
      const std::size_t at = bytes.find(Bytes().U32(2).str(), bytes.find(kArmyVectorName));
      ASSERT_NE(at, std::string::npos);
      bytes.replace(at, 4u, Bytes().U32(count).str());
      Read(bytes, [&](scfa::ReadArchive& archive) {
        moho::SSavedGameHeader back;
        EXPECT_THROW(archive.Read(HeaderType(), &back, scfa::RRef{}), std::exception) << count;
      });
    }
  }

  TEST_F(
    SerializationRobustness,
    AnotherTypeWhereTheHeaderIsExpectedThrows
  )
  {
    Read(Bytes().NewObject(kArmyName, 0).Str("x").End().str(), [&](scfa::ReadArchive& archive) {
      moho::SSavedGameHeader back;
      try {
        archive.Read(HeaderType(), &back, scfa::RRef{});
        ADD_FAILURE() << "no throw";
      } catch (const scfa::SerializationError& error) {
        EXPECT_NE(
          std::string(error.what())
            .find("found an object of type \"SSavedGameArmyInfo\", where one of \"SSavedGameHeader\" was expected"),
          std::string::npos
        ) << error.what();
      }
    });
  }

  TEST_F(
    SerializationRobustness,
    AStringLengthPastTheDataThrows
  )
  {
    // The map name's length rewritten to 0x7FFFFFF0.
    std::string bytes = ExpectedHeaderBytes();
    const std::string nameLength =
      Bytes().I32(static_cast<std::int32_t>(std::strlen("/maps/SCMP_009/SCMP_009_scenario.lua"))).str();
    const std::size_t at = bytes.find(nameLength, 1u + 4u + 4u + std::strlen(kHeaderName));
    ASSERT_NE(at, std::string::npos);
    bytes.replace(at, 4u, Bytes().I32(0x7FFFFFF0).str());
    Read(bytes, [&](scfa::ReadArchive& archive) {
      moho::SSavedGameHeader back;
      EXPECT_THROW(archive.Read(HeaderType(), &back, scfa::RRef{}), std::exception);
    });
  }

  TEST_F(
    SerializationRobustness,
    AMissingTerminatorThrows
  )
  {
    std::string bytes = ExpectedHeaderBytes();
    bytes.back() = '{';
    Read(bytes, [&](scfa::ReadArchive& archive) {
      moho::SSavedGameHeader back;
      try {
        archive.Read(HeaderType(), &back, scfa::RRef{});
        ADD_FAILURE() << "no throw";
      } catch (const scfa::SerializationError& error) {
        EXPECT_NE(std::string(error.what()).find("ended improperly"), std::string::npos) << error.what();
      }
    });
  }
  /**
   * A single-player save carries the session's launch info: the header's copies share it (the
   * destructor releases), and the archive writes it as a shared pointer and reads one owner back.
   */
  TEST_F(
    SavedGameSerialization,
    HeaderCopiesShareTheLaunchInfo
  )
  {
    moho::SSavedGameHeader source = MakeHeader();
    source.mLaunchInfo = std::shared_ptr<moho::LaunchInfoBase>(new moho::LaunchInfoNew());
    EXPECT_EQ(source.mLaunchInfo.use_count(), 1);
    {
      const moho::SSavedGameHeader copy(source);
      moho::SSavedGameHeader assigned;
      assigned = source;
      EXPECT_EQ(copy.mLaunchInfo.get(), source.mLaunchInfo.get());
      EXPECT_EQ(assigned.mLaunchInfo.get(), source.mLaunchInfo.get());
      EXPECT_EQ(source.mLaunchInfo.use_count(), 3);
    }
    EXPECT_EQ(source.mLaunchInfo.use_count(), 1);
  }

  TEST_F(
    SavedGameSerialization,
    HeaderWithALaunchInfoRoundTrips
  )
  {
    moho::SSavedGameHeader source = MakeHeader();
    auto* const info = new moho::LaunchInfoNew();
    info->mLanguage = fa::string("fr");
    info->mCheatsEnabled = true;
    source.mLaunchInfo = std::shared_ptr<moho::LaunchInfoBase>(info);

    const std::string bytes = Write([&](scfa::WriteArchive& archive) {
      archive.Write(HeaderType(), &source, scfa::RRef{});
    });
    moho::SSavedGameHeader back;
    Read(bytes, [&](scfa::ReadArchive& archive) {
      archive.Read(HeaderType(), &back, scfa::RRef{});
    });

    ASSERT_NE(back.mLaunchInfo.get(), nullptr);
    EXPECT_NE(back.mLaunchInfo.get(), source.mLaunchInfo.get());
    ASSERT_NE(back.mLaunchInfo->GetNew(), nullptr);
    EXPECT_EQ(back.mLaunchInfo->mLanguage.view(), std::string_view("fr"));
    EXPECT_TRUE(back.mLaunchInfo->mCheatsEnabled);
    EXPECT_EQ(back.mLaunchInfo.use_count(), 1); // the archive kept no reference once it was done
  }
} // namespace

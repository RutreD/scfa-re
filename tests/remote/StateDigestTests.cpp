// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The state digest's Lua `Sync` part (headless/StateDigest.h, DigestSyncValue): two processes that publish the same
// table write the same digest, though Lua's `tostring` of a table, function or unit differs between them (issue #637),
// and a different table still writes a different digest.

#include <cstdint>
#include <cstring>
#include <string_view>
#include <vector>

#include <gtest/gtest.h>

#include "headless/StateDigest.h"

namespace
{
  using scfa::headless::DigestSyncValue;

  /**
   * `LuaObject::ToByteStream`'s encoding, by hand.
   */
  class CValue
  {
  public:
    CValue& Begin()
    {
      mBytes.push_back(4u);
      return *this;
    }
    CValue& End()
    {
      mBytes.push_back(5u);
      return *this;
    }
    CValue& String(
      const std::string_view text
    )
    {
      mBytes.push_back(1u);
      mBytes.insert(mBytes.end(), text.begin(), text.end());
      mBytes.push_back(0u);
      return *this;
    }
    CValue& Number(
      const float value
    )
    {
      mBytes.push_back(0u);
      std::uint8_t raw[sizeof(float)];
      std::memcpy(raw, &value, sizeof(float));
      mBytes.insert(mBytes.end(), raw, raw + sizeof(float));
      return *this;
    }
    CValue& Bool(
      const bool value
    )
    {
      mBytes.push_back(3u);
      mBytes.push_back(value ? 1u : 0u);
      return *this;
    }
    CValue& Nil()
    {
      mBytes.push_back(2u);
      return *this;
    }
    CValue& Raw(
      const std::uint8_t byte
    )
    {
      mBytes.push_back(byte);
      return *this;
    }
    [[nodiscard]] std::uint64_t Digest() const
    {
      return DigestSyncValue(mBytes);
    }

  private:
    std::vector<std::uint8_t> mBytes;
  };

  /**
   * `Sync.ChatMessages` of a resource transfer, as FAF's sim writes one, with `address` in its arguments.
   */
  [[nodiscard]] std::uint64_t TransferChat(
    const std::string_view address
  )
  {
    CValue sync;
    sync.Begin().String("ChatMessages").Begin().Number(1.0f).Begin();
    sync.String("Text").String("ReceiveResources");
    sync.String("Args").Begin().Number(1.0f).String(address).Number(2.0f).Number(150.0f).End();
    sync.End().End().End();
    return sync.Digest();
  }
} // namespace

// The rows of issue #637: the same beat of one replay, played twice, differs only in a table's address.
TEST(
  StateDigest,
  AddressesOfOneTableInTwoProcessesDigestAlike
)
{
  EXPECT_EQ(TransferChat("table: 0000000080B565B8"), TransferChat("table: 0000000080B665B8"));
  EXPECT_EQ(TransferChat("table: 00000000810DF3C0"), TransferChat("table: 00000000810EF3C0"));
  // An x86 build (8 digits) and a Linux build (glibc's `0x`) print the same table differently again.
  EXPECT_EQ(TransferChat("table: 0000000080B565B8"), TransferChat("table: 21399C08"));
  EXPECT_EQ(TransferChat("table: 0000000080B565B8"), TransferChat("table: 0x55d4c3a2b1f0"));
}

TEST(
  StateDigest,
  EveryAddressFormOfTostringIsFolded
)
{
  const auto same = [](const std::string_view a, const std::string_view b) {
    EXPECT_EQ(CValue{}.String(a).Digest(), CValue{}.String(b).Digest()) << a << " / " << b;
  };
  same("function: 0000000080B565B8", "function: 0000000012345678");
  same("cfunction: 0x7f00aa", "cfunction: 0x7f00bb");
  same("thread: 21399C08", "thread: 2139AC08");
  same("pointer: 21399C08", "pointer: 0x1");
  same("userdata: Unit at 21399C08 = 7", "userdata: Unit at 0x55d4c3a2b1f0 = 7");
  // Inside a longer line, as a script that formats one into its text writes it.
  same("gave table: 21399C08 to 2", "gave table: 0000000080B665B8 to 2");
}

TEST(
  StateDigest,
  TextThatIsNotAnAddressStillCounts
)
{
  const auto differ = [](const std::string_view a, const std::string_view b) {
    EXPECT_NE(CValue{}.String(a).Digest(), CValue{}.String(b).Digest()) << a << " / " << b;
  };
  differ("table: add", "table: bad");             // words, not 8 hex digits
  differ("table: 1234", "table: 5678");           // too short for a printed address
  differ("table: 21399C08x", "table: 21399C09x"); // the word goes on past the digits
  differ("userdata: Unit at 21399C08 = 7", "userdata: Unit at 21399C08 = 8");
  differ("userdata: Unit at 21399C08", "userdata: Shield at 21399C08");
  differ("tables: 21399C08", "tables: 21399C09");
  differ("ReceiveResources", "ReceiveUnits");
  differ("table: 21399C08", "function: 21399C08");
}

/**
 * Lua writes a table's entries in hash order, and a key holding an address is ordered by its digits.
 */
TEST(
  StateDigest,
  EntriesCountInAnyOrder
)
{
  CValue first;
  first.Begin().String("table: 21399C08").Number(1.0f).String("Name").String("x").End();
  CValue second;
  second.Begin().String("Name").String("x").String("table: 0000000080B665B8").Number(1.0f).End();
  EXPECT_EQ(first.Digest(), second.Digest());

  // A value moved to another key is a different table.
  CValue moved;
  moved.Begin().String("Name").Number(1.0f).String("table: 21399C08").String("x").End();
  EXPECT_NE(first.Digest(), moved.Digest());
}

TEST(
  StateDigest,
  DifferentTablesDigestDifferently
)
{
  const std::uint64_t empty = CValue{}.Begin().End().Digest();
  EXPECT_NE(empty, CValue{}.Begin().String("a").Nil().End().Digest());
  EXPECT_NE(
    CValue{}.Begin().String("a").Bool(true).End().Digest(), CValue{}.Begin().String("a").Bool(false).End().Digest()
  );
  EXPECT_NE(
    CValue{}.Begin().Number(1.0f).Number(2.0f).End().Digest(), CValue{}.Begin().Number(1.0f).Number(3.0f).End().Digest()
  );
  // Nesting counts: {a = {b = 1}} is not {a = {}, b = 1}.
  EXPECT_NE(
    CValue{}.Begin().String("a").Begin().String("b").Number(1.0f).End().End().Digest(),
    CValue{}.Begin().String("a").Begin().End().String("b").Number(1.0f).End().Digest()
  );
  // Two equal entries are not one.
  EXPECT_NE(
    CValue{}.Begin().String("table: 21399C08").Number(1.0f).End().Digest(),
    CValue{}.Begin().String("table: 21399C08").Number(1.0f).String("table: 21399C09").Number(1.0f).End().Digest()
  );
}

/**
 * Bytes that are not one value are digested as they are, so they still tell two streams apart.
 */
TEST(
  StateDigest,
  MalformedAndTrailingBytesStillCount
)
{
  EXPECT_NE(CValue{}.Begin().String("a").Digest(), CValue{}.Begin().String("b").Digest());     // no table end
  EXPECT_NE(CValue{}.Raw(9u).Raw(1u).Digest(), CValue{}.Raw(9u).Raw(2u).Digest());             // unknown tag
  EXPECT_NE(CValue{}.Begin().End().Raw(1u).Digest(), CValue{}.Begin().End().Raw(2u).Digest()); // after the value
  EXPECT_NE(CValue{}.Begin().End().Digest(), CValue{}.Begin().End().Raw(0u).Digest());
  EXPECT_EQ(DigestSyncValue({}), DigestSyncValue({}));
}

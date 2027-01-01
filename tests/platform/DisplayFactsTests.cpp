// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// What a display says of itself: its EDID (src/platform/Edid.h), and how Linux names its connection
// (src/platform/linux/DrmConnectors.h).

#include "platform/Edid.h"
#include "platform/linux/DrmConnectors.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <numeric>
#include <optional>
#include <string>
#include <string_view>

#include <gtest/gtest.h>

#include "scfa/view/DisplayRecord.h"

namespace
{
  using platform::window::ReadEdid;
  using scfa::view::Connection;
  using scfa::view::DisplayRecord;
  using scfa::view::Extent;
  using Block = std::array<std::uint8_t, 128>;

  void Seal(
    Block& block
  )
  {
    block[127] = 0;
    block[127] = static_cast<std::uint8_t>(256 - std::accumulate(block.begin(), block.end(), 0) % 256);
  }

  /**
   * An EDID with a name, the size in whole centimetres and the one in millimetres.
   */
  [[nodiscard]] Block MakeEdid(
    const std::string_view name,
    const Extent centimetres,
    const Extent millimetres
  )
  {
    Block block{0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00};
    block[21] = static_cast<std::uint8_t>(centimetres.width);
    block[22] = static_cast<std::uint8_t>(centimetres.height);
    block[54] = 0x04; // the pixel clock marks a timing
    block[66] = static_cast<std::uint8_t>(millimetres.width & 0xFF);
    block[67] = static_cast<std::uint8_t>(millimetres.height & 0xFF);
    block[68] = static_cast<std::uint8_t>((millimetres.width >> 8) << 4 | millimetres.height >> 8);
    if (!name.empty()) {
      block[75] = 0xFC;
      std::fill_n(block.begin() + 77, 13, std::uint8_t{' '});
      *std::ranges::copy(name, block.begin() + 77).out = '\n';
    }
    Seal(block);
    return block;
  }

  TEST(
    DisplayFacts,
    AnEdidGivesTheNameAndTheSize
  )
  {
    const auto edid = ReadEdid(MakeEdid("LG HDR 4K", {60, 34}, {600, 340}));
    ASSERT_TRUE(edid);
    EXPECT_EQ(edid->name, "LG HDR 4K");
    EXPECT_EQ(edid->millimetres, (Extent{600, 340}));
  }

  TEST(
    DisplayFacts,
    ASizeIsTakenAsItStands
  )
  {
    EXPECT_EQ(ReadEdid(MakeEdid("", {62, 34}, {0, 0}))->millimetres, (Extent{620, 340}));  // centimetres alone
    EXPECT_EQ(ReadEdid(MakeEdid("", {16, 9}, {160, 90}))->millimetres, (Extent{160, 90})); // a shape
    EXPECT_EQ(ReadEdid(MakeEdid("", {0, 0}, {0, 0}))->millimetres, (Extent{}));            // a projector
    EXPECT_EQ(ReadEdid(MakeEdid("", {79, 0}, {0, 0}))->millimetres, (Extent{}));           // a shape of 16:9
  }

  TEST(
    DisplayFacts,
    ABrokenEdidSaysNothing
  )
  {
    Block block = MakeEdid("LG HDR 4K", {60, 34}, {600, 340});
    EXPECT_FALSE(ReadEdid(std::span(block).first(127)));
    block[66] ^= 1;
    EXPECT_FALSE(ReadEdid(block));
    block = {};
    EXPECT_FALSE(ReadEdid(block));
    EXPECT_FALSE(ReadEdid({}));
  }

  TEST(
    DisplayFacts,
    LinuxNamesAConnectorForItsKind
  )
  {
    using platform::window::ConnectionOf;
    EXPECT_EQ(ConnectionOf("card1-eDP-1"), Connection::BuiltIn);
    EXPECT_EQ(ConnectionOf("card0-LVDS-1"), Connection::BuiltIn);
    EXPECT_EQ(ConnectionOf("card0-DSI-1"), Connection::BuiltIn);
    EXPECT_EQ(ConnectionOf("card0-DP-3"), Connection::DisplayPort);
    EXPECT_EQ(ConnectionOf("card0-HDMI-A-1"), Connection::Unknown);
    EXPECT_EQ(ConnectionOf("card0-DVI-D-1"), Connection::Unknown);
    EXPECT_EQ(ConnectionOf("card0"), Connection::Unknown);
  }

  /**
   * A folder as /sys/class/drm, on its own.
   */
  class Connectors : public ::testing::Test
  {
  protected:
    void SetUp() override
    {
      mFolder = std::filesystem::path(::testing::TempDir()) /
        ("scfa_connectors_" + std::string(::testing::UnitTest::GetInstance()->current_test_info()->name()));
      std::filesystem::remove_all(mFolder);
      std::filesystem::create_directories(mFolder);
    }

    void TearDown() override
    {
      std::filesystem::remove_all(mFolder);
    }

    void Add(
      const char* const connector,
      const std::optional<Block>& edid,
      const char* const status = "connected"
    ) const
    {
      std::filesystem::create_directories(mFolder / connector);
      std::ofstream(mFolder / connector / "status") << status << '\n';
      std::ofstream file(mFolder / connector / "edid", std::ios::binary);
      if (edid) {
        file.write(reinterpret_cast<const char*>(edid->data()), static_cast<std::streamsize>(edid->size()));
      }
    }

    [[nodiscard]] DisplayRecord Of(
      const char* const name
    ) const
    {
      DisplayRecord display;
      display.name = name;
      platform::window::AddFromConnectors(mFolder, display);
      return display;
    }

    std::filesystem::path mFolder;
  };

  TEST_F(
    Connectors,
    TheDisplayIsFoundByItsName
  )
  {
    Add("card0-HDMI-A-1", MakeEdid("SAMSUNG", {121, 68}, {1210, 680}));
    Add("card0-DP-1", MakeEdid("LG HDR 4K", {60, 34}, {600, 340}));
    Add("card0-DP-2", std::nullopt, "disconnected");
    const DisplayRecord monitor = Of("LG HDR 4K 27\""); // as X11 has it, with the inches
    EXPECT_EQ(monitor.connection, Connection::DisplayPort);
    EXPECT_EQ(monitor.millimetres, (Extent{600, 340}));
    EXPECT_EQ(Of("LG Electronics LG HDR 4K").connection, Connection::DisplayPort); // as Wayland may have it
    const DisplayRecord television = Of("SAMSUNG");
    EXPECT_EQ(television.connection, Connection::Unknown);
    EXPECT_EQ(television.millimetres, (Extent{1210, 680}));
    EXPECT_FALSE(Of("Another").millimetres); // none of them, so nothing is claimed
  }

  TEST_F(
    Connectors,
    TheOnlyDisplayNeedsNoName
  )
  {
    Add("card1-eDP-1", MakeEdid("", {34, 19}, {344, 194}));
    Add("card1-HDMI-A-1", std::nullopt, "disconnected");
    const DisplayRecord display = Of("Built-in display");
    EXPECT_EQ(display.connection, Connection::BuiltIn);
    EXPECT_EQ(display.millimetres, (Extent{344, 194}));
  }

  TEST_F(
    Connectors,
    ALaptopsPanelWithoutANameIsTheOneThatNoOtherNameFits
  )
  {
    Add("card1-eDP-1", MakeEdid("", {34, 19}, {344, 194}));
    Add("card1-HDMI-A-1", MakeEdid("SAMSUNG", {121, 68}, {1210, 680}));
    const DisplayRecord panel = Of("Built-in display");
    EXPECT_EQ(panel.connection, Connection::BuiltIn);
    EXPECT_EQ(panel.millimetres, (Extent{344, 194}));
    EXPECT_EQ(Of("SAMSUNG 54\"").millimetres, (Extent{1210, 680}));
  }

  TEST_F(
    Connectors,
    TwoOfOneNameOnTwoConnectionsTellNeither
  )
  {
    Add("card0-HDMI-A-1", MakeEdid("U2720Q", {60, 34}, {597, 336}));
    Add("card0-DP-1", MakeEdid("U2720Q", {60, 34}, {597, 336}));
    const DisplayRecord display = Of("U2720Q");
    EXPECT_EQ(display.connection, Connection::Unknown);
    EXPECT_EQ(display.millimetres, (Extent{597, 336}));
  }

  TEST_F(
    Connectors,
    WithoutAnEdidTheSizeStaysNotKnown
  )
  {
    Add("card0-HDMI-A-1", std::nullopt); // a virtual machine, or an adapter that hides the display
    EXPECT_FALSE(Of("Virtual").millimetres);
    EXPECT_FALSE(Of("").millimetres);
    std::filesystem::remove_all(mFolder);
    EXPECT_FALSE(Of("Virtual").millimetres);
  }
} // namespace

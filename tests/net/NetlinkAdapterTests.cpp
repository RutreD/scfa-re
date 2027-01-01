// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Who runs a game's peer links, as the Connectivity window, the network panel and the tray name it
// (src/moho/net/NetlinkPeers.h): a launcher's ICE adapter only where there is a launcher link.

#include "moho/net/LauncherLink.h"
#include "moho/net/NetlinkPeers.h"

#include <memory>
#include <gtest/gtest.h>

namespace
{
  TEST(
    NetlinkAdapter,
    OnlyALauncherHasAnAdapter
  )
  {
    // A LAN game, or one played alone: no links of its own and no launcher.
    moho::LAUNCHLINK_SetPtr(nullptr);
    EXPECT_TRUE(moho::NETLINK_GetSnapshot().mode.empty());
    EXPECT_FALSE(moho::NETLINK_GetSnapshot().adapterLinks);

    // A launcher's link. Nobody calls it, so any address does.
    int place = 0;
    moho::LAUNCHLINK_SetPtr({std::shared_ptr<void>(), reinterpret_cast<moho::CLauncherLink*>(&place)});
    EXPECT_TRUE(moho::NETLINK_GetSnapshot().adapterLinks);

    moho::LAUNCHLINK_SetPtr(nullptr);
    EXPECT_FALSE(moho::NETLINK_GetSnapshot().adapterLinks);
  }
} // namespace

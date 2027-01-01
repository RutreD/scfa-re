// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>
#include <vector>

namespace scfa::online
{
  /**
   * An IPv4 address of this computer, with the network that it is on.
   */
  struct OwnNetwork
  {
    /**
     * 192.0.2.1 is 0xC0000201.
     */
    std::uint32_t address{0};
    /**
     * How many of its leading bits all addresses of the network share; 0 when the system doesn't say.
     */
    int prefix{0};
    /**
     * The network has a gateway. Only Windows says so.
     */
    bool gateway{false};
    /**
     * True for VPN, tunnel, or virtual adapters (Hyper-V, WSL, Docker, VMware, VirtualBox, etc.).
     */
    bool virtualAdapter{false};
  };

  /**
   * One for each address of the network cards that are up, in the system's order, without the loopback. Asks the system
   * each time, which takes Windows some milliseconds.
   */
  [[nodiscard]] std::vector<OwnNetwork> OwnNetworks();
} // namespace scfa::online

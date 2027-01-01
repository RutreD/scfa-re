// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "remote/net/GameLinks.h"
#include "remote/net/Stun.h"
#include "remote/net/UdpSocket.h"

// Added in our engine implementation (issue #802): what the game of a player who hosts "On my PC" and the server
// program it started tell each other, as two small text files in the hosted game's folder. The game writes which STUN
// servers to ask and which players are on their way (it alone talks to the master server); the server writes the
// outside addresses of its own socket. A file ends with a line "end", so one read while it is written counts as not
// there yet.

namespace scfa::remote::net
{
  inline constexpr const char* kMeetingAskFile = "meeting-ask.txt";
  inline constexpr const char* kMeetingOutsideFile = "meeting-outside.txt";

  /**
   * What the hosting game asks of its server.
   */
  struct SMeetingAsk
  {
    std::vector<SEndpoint> stunServers;
    std::vector<SEndpoint> players;

    [[nodiscard]] bool operator==(const SMeetingAsk&) const = default;
  };
  [[nodiscard]] std::string WriteMeetingAsk(const SMeetingAsk& ask);
  /**
   * None when the text isn't a whole one.
   */
  [[nodiscard]] std::optional<SMeetingAsk> ReadMeetingAsk(std::string_view text);

  /**
   * The server's socket as each STUN server that answered saw it.
   */
  [[nodiscard]] std::string WriteMeetingOutside(const std::vector<CStunProbe::SAnswer>& answers);
  [[nodiscard]] std::optional<std::vector<CStunProbe::SAnswer>> ReadMeetingOutside(std::string_view text);

  /**
   * The server's side of the folder, on the thread that pumps its links.
   */
  class CMeetingFolder
  {
  public:
    static constexpr std::uint64_t kEveryUs = 250'000u;

    explicit CMeetingFolder(std::filesystem::path folder);
    /**
     * At most every `kEveryUs`: what the hosting game asks goes to `links`, what they found goes to its file.
     */
    void Tick(std::uint64_t nowUs, CServerLinks& links);

  private:
    std::filesystem::path mFolder;
    std::uint64_t mNextUs = 0;
    std::string mAsk;     // as last read
    std::string mOutside; // as last written
  };
} // namespace scfa::remote::net

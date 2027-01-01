// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation: the link of a game over the last seconds, for the performance panel's tab
// Network. Arithmetic alone: PerformancePanel.cpp asks the engine, and only while the panel is open.

#include <cstdint>
#include <deque>
#include <span>
#include <string>
#include <vector>

namespace moho
{
  struct SNetlinkPeerInfo;
}

namespace moho::perfpanel
{
  struct Player;

  /**
   * What the link to the player `uid` counts, for their row. Never by name: the lobby shortens and changes names, and
   * another player's link may carry this one's. Without a connected link the row keeps "not known".
   */
  void ReadPlayerLink(Player& player, std::span<const SNetlinkPeerInfo> links, std::int64_t uid);

  /**
   * What the next step of the simulation waits for.
   */
  enum class Wait : std::uint8_t
  {
    Nothing,
    Readiness, ///< a player has not begun yet
    Data,      ///< a player's orders for it have not come
    Answer,    ///< a player has not said that ours have come
  };

  /**
   * Everything that is counted of the link at one moment. Counts go up from the game's start.
   */
  struct NetSample
  {
    double at = 0.0;        ///< seconds of a clock that only goes forward
    float pingMs = 0.0f;    ///< the longest one of all links; 0: none
    std::uint64_t sent = 0; ///< packets
    std::uint64_t received = 0;
    std::uint64_t resends = 0; ///< sent again because no answer came
    std::uint64_t copies = 0;  ///< sent twice on purpose while a link resends
    bool counted = true;       ///< false: the links are not ours (FAF's adapter), and nobody told the four above

    // ---- players linked to each other ----
    int step = 0;        ///< the last step of the simulation that has begun
    int ready = 0;       ///< steps in hand: the orders of all players are here
    int coming = 0;      ///< steps that some players' orders are missing for
    int queued = 0;      ///< steps of our own orders that have gone out
    bool paused = false; ///< a pause, on a server too, is no wait
    Wait wait = Wait::Nothing;
    std::string waitsFor{};

    // ---- a game on a server ----
    bool server = false;
    double depth = 0.0;        ///< steps between what the display shows and the newest that has come
    int target = 0;            ///< steps that it wants to stay behind
    std::uint64_t starved = 0; ///< how often it had nothing to show
    std::uint64_t bytes = 0;
  };

  /**
   * What the samples of the last seconds add up to.
   */
  struct NetReading
  {
    /**
     * One tenth of a second.
     */
    struct Column
    {
      float pingMs = 0.0f; ///< 0: not known
      float steps = -1.0f; ///< in hand, or in the display's buffer; below 0: nothing was counted there
      bool waited = false;
    };
    std::vector<Column> columns{}; ///< oldest first

    double jitterMs = 0.0; ///< how much the ping changes from one sample to the next, on the mean
    double receivedPerSecond = 0.0;
    double sentPerSecond = 0.0;
    double resendsPerSecond = 0.0;
    double copiesPerSecond = 0.0;
    double bytesPerSecond = 0.0;

    unsigned waits = 0; ///< since the panel was opened
    double waitedSeconds = 0.0;
    double waitsSince = 0.0; ///< seconds that the wait of now has lasted; 0: nothing is waited for
    std::string waitsFor{};
    NetSample last;
  };

  class NetHistory
  {
  public:
    static constexpr double kBeat = 0.1; ///< a wait is seldom longer than a few of these
    static constexpr std::size_t kColumns = 100;

    /**
     * A sample is due once in each tenth of a second, whenever its first frame comes.
     */
    [[nodiscard]] static bool IsDue(double last, double now);
    void Add(NetSample sample);
    [[nodiscard]] NetReading Read() const;
    void Clear();

  private:
    struct Entry
    {
      NetSample sample;
      bool waited = false;
    };
    std::deque<Entry> mEntries; ///< of the last kColumns tenths of a second
    unsigned mWaits = 0;
    double mWaitedSeconds = 0.0;
    double mWaitSince = 0.0;
    bool mWaiting = false;
    std::string mWaitsFor{};
  };
} // namespace moho::perfpanel

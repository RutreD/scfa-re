// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation: the arithmetic and the rows of the performance panel (PerformancePanel.h), apart
// from the engine so that a test can feed them. What each word of the panel means:
// https://github.com/Draiget/scfa-re/blob/master/docs/playing/PERFORMANCE_PANEL.md

#include <cstdint>
#include <deque>
#include <optional>
#include <string>
#include <vector>

#include "moho/render/FrameRateRules.h"
#include "moho/render/PerformanceNetwork.h"
#include "moho/render/PerformanceWords.h"
#include "platform/Processors.h"

namespace moho::perfpanel
{
  /**
   * One frame that the game presented. Times in milliseconds of the frame thread; below 0 is "not measured".
   */
  struct Frame
  {
    double at = 0.0;            ///< when it was presented, in seconds of a clock that only goes forward
    float ms = 0.0f;            ///< since the frame before it was presented
    float limitWaitMs = 0.0f;   ///< of it, waiting for the frame rate limit
    float cardWaitMs = 0.0f;    ///< of it, waiting for the graphics card to finish an earlier frame; below 0: not told
    float displayWaitMs = 0.0f; ///< of it, waiting for the display to give back an image (vertical sync)
  };

  /**
   * What the game had used of the computer at one moment.
   */
  struct Usage
  {
    double at = 0.0;                            ///< seconds, the clock of Frame::at
    double cpuSeconds = 0.0;                    ///< processor time of all its threads since its start
    std::uint64_t memory = 0;                   ///< bytes of main memory
    std::uint64_t memoryTotal = 0;              ///< bytes that the computer has
    std::optional<std::uint64_t> videoMemory{}; ///< bytes of graphics memory; empty: the driver does not tell
    std::uint64_t videoMemoryTotal = 0;         ///< bytes that the driver lets the game use; 0: not told
    double gameTick = -1.0;      ///< the tick on screen with its part shown so far; below 0: no game runs
    double speedTarget = 1.0;    ///< the speed that the players asked for, 1 is normal
    bool paused = false;         ///< its steps stand: a pause, or its end
    bool over = false;           ///< its end
    double gpuMs = 0.0;          ///< time that the card worked on whole frames since the panel opened
    std::uint64_t gpuFrames = 0; ///< the frames in it
    std::uint64_t displayed = 0; ///< frames that reached the screen since the panel opened
    bool displayedKnown = false;
    std::vector<platform::processors::Time> processors{}; ///< of all programs; empty: the system does not tell
  };

  /**
   * The pages of the panel, in the order of their tabs.
   */
  enum class Page : std::uint8_t
  {
    Overview,
    Graphics,
    Cpu,
    Simulation,
    Network,
  };
  inline constexpr std::size_t kPages = 5;
  [[nodiscard]] const char* NameOf(Page page) noexcept; // in English

  /**
   * One player of the game and the speed that this player's computer can hold.
   */
  struct Player
  {
    std::string name{};
    double speed = 1.0;
    bool here = false;         ///< it is the one at this computer
    double pingMs = -1.0;      ///< there and back; below 0: not known
    double lossPercent = -1.0; ///< of the packets from there; below 0: not known
    bool relayed = false;      ///< the packets go by way of a relay server
    bool steam = false;        ///< the link runs over Steam, relayed there or not
    int behind = 0;            ///< steps that this player's computer trails ours
    std::uint64_t resends = 0; ///< packets sent to it again, since the game's start
  };

  /**
   * The link to the server that a game runs on.
   */
  struct ServerLink
  {
    double pingMs = -1.0;
    double lossPercent = -1.0;
    unsigned reconnects = 0;

    /**
     * What it sends is shown a few steps late, so that a late packet is no gap (net_ClientInterp).
     */
    std::uint64_t lateViews = 0;
    double late95Ms = 0.0;    ///< 95 of 100 come at most this late
    std::uint64_t madeUp = 0; ///< steps shown by guess
    std::uint64_t missing = 0;
    double waitedSeconds = 0.0;
    std::uint64_t catchUps = 0;

    /**
     * Our own units move before the server's answer comes (net_ClientPredict).
     */
    bool predicts = false;
    std::uint64_t corrections = 0;
    double correctionMean = 0.0; ///< in units of the map

    struct Lane
    {
      std::string name{};
      double bytesPerSecond = 0.0;
    };
    std::vector<Lane> lanes{};
  };

  /**
   * One step of the simulation on this computer.
   */
  struct Tick
  {
    float age = 0.0f; ///< seconds since it ended
    float ms = 0.0f;
  };

  /**
   * What does not come from counting: read once for each change of the panel.
   */
  struct Scene
  {
    int width = 0; ///< of the picture, in pixels
    int height = 0;
    double worldShare = 1.0; ///< the 3D view's width and height as a share of the picture's
    std::uint32_t drawCalls = 0;
    std::uint64_t triangles = 0;
    std::string renderer{};
    bool vsync = false;
    std::vector<Tick> ticks{}; ///< of the last History::kLowSeconds, oldest first
    std::vector<Player> players{};
    NetReading net;
    std::vector<platform::processors::Kind> kinds{};
    std::optional<ServerLink> server{}; ///< empty: no server runs this game
  };

  struct Reading;

  /**
   * Who fills the processors, when somebody does: what the player can change is another thing each time.
   */
  enum class Filled : std::uint8_t
  {
    Nothing,
    OtherPrograms, ///< the fast processors are full, and most of it is not the game
    GameEverywhere,
    GameOneThread, ///< room is left, but the work of one thread cannot be shared out
  };
  [[nodiscard]] Filled WhoFills(const Reading& reading) noexcept;

  /**
   * Cause and effect in three short answers. An answer that no number supports stays empty and is not shown.
   */
  struct Cause
  {
    std::string by{};     ///< what holds it back
    std::string reason{}; ///< the number that shows it
    std::string next{};   ///< what would hold it back once that is gone
    bool good = true;     ///< it runs as the player has set it
  };

  /**
   * What keeps the frame rate from being higher.
   */
  [[nodiscard]] Cause PictureCause(const Reading& reading, const Words& say = {});

  /**
   * What keeps the game from being faster: the slowest computer of all players sets the speed for everybody.
   */
  [[nodiscard]] Cause SpeedCause(const Reading& reading, const Words& say = {});

  /**
   * How a number stands to what it should be.
   */
  enum class State : std::uint8_t
  {
    Plain,   ///< nothing to compare it with
    Good,    ///< at its target
    Low,     ///< below 95 % of it
    VeryLow, ///< below 80 % of it
  };
  [[nodiscard]] State StateOf(double reached, double target) noexcept;

  /**
   * The last History::kLowSeconds as columns side by side, the oldest first. Each has the colour of its own state.
   */
  struct Graph
  {
    struct Column
    {
      float value = 0.0f; ///< 0: nothing was counted there
      State state = State::Plain;
    };
    std::vector<Column> columns{};
    double target = 0.0; ///< a line across stands here; 0: none
    double top = 1.0;    ///< the value that is as high as the graph
  };

  /**
   * A graph of times, where long is bad: in each column the longest one.
   * @param target what they may take; 0: nobody has said, so each is held against the usual one of these times.
   * @param late the share of the target from which a time is yellow, @param tooLate from which it is red.
   */
  [[nodiscard]] Graph TimesGraph(const std::vector<float>& longest, double target, double late, double tooLate);

  using framerate::Limit;
  using framerate::LimitOf;
  using framerate::OnePercentLow;

  /**
   * The numbers of the panel. An empty one is not known and is left out.
   */
  struct Reading
  {
    std::optional<double> fps{};
    std::optional<double> fpsLow{};
    std::optional<double> displayedFps{};
    std::optional<double> speed{};
    double speedTarget = 1.0;
    bool inGame = false;
    bool paused = false;
    bool over = false;
    std::optional<double> cpuShare{}; ///< 0 to 1 of all cores
    std::optional<double> cpuCores{};
    unsigned cores = 0;
    std::optional<double> othersShare{}; ///< 0 to 1 of all cores: what all other programs and the system take
    std::optional<double> allShare{};    ///< 0 to 1 of all cores: all programs together, this one too
    std::vector<double> processors{};    ///< 0 to 1 for each processor, all programs together
    std::optional<double> gpuShare{};    ///< 0 to 1 of the time
    std::optional<double> gpuMs{};       ///< for one frame
    std::uint64_t memory = 0;
    std::uint64_t memoryTotal = 0;
    std::optional<std::uint64_t> videoMemory{};
    std::uint64_t videoMemoryTotal = 0;
    Limit limit = Limit::Unknown;
    double frameLimit = 0.0; ///< frames per second; 0: none

    // The parts of a frame, in milliseconds: the mean of the last second. Together they are the whole frame.
    std::optional<double> frameMs{};
    double workMs = 0.0;
    double limitWaitMs = 0.0;
    double displayWaitMs = 0.0;
    double cardWaitMs = 0.0;
    /**
     * Whether the renderer told its waits. Direct3D 9 and 11 do not: then the work is not known, and it is no limit.
     */
    bool waitsTold = true;
    double longestMs = 0.0;           ///< of the last kLowSeconds
    std::vector<float> longest{};     ///< the longest frame of each of kColumns equal spans, oldest first; 0: none
    std::vector<float> longestWork{}; ///< the same of the time in which the main thread worked
    double longestWorkMs = 0.0;
    std::vector<float> speeds{}; ///< the speed as a share of the speed set, one for each beat, oldest first; 0: none
    Scene scene;
  };
  inline constexpr std::size_t kColumns = 100;

  /**
   * @brief The frames and the usage of the last seconds, and what they add up to.
   *
   * @invariant A rate is what was counted divided by the time in which it was counted. No value is smoothed twice, and
   * no mean of rates is taken: that would weigh a short frame as much as a long one and show too many frames.
   */
  class History
  {
  public:
    /**
     * The time that a number on the panel stands for, in seconds.
     */
    static constexpr double kSeconds = 1.0;
    /**
     * How often the panel changes, in seconds: slow enough to be read.
     */
    static constexpr double kBeat = 0.5;
    /**
     * The time that the 1 % low looks at, in seconds: at 30 frames per second three frames are the slowest 1 %.
     */
    static constexpr double kLowSeconds = 10.0;

    void Add(const Frame& frame);
    void Add(Usage usage);
    /**
     * The simulation's steps as they are known at `now`, the clock of Usage::at; those that came before are passed
     * over. To be called after Add(usage) of the same moment, which says whether the game is paused.
     */
    void Add(const std::vector<Tick>& recent, double now);
    void Clear();

    /**
     * @param frameLimit the limit in force, in frames per second; 0: none. @param cores the computer's threads.
     */
    [[nodiscard]] Reading Read(double now, double frameLimit, unsigned cores, Scene scene = {}) const;

  private:
    std::deque<Frame> mFrames;
    std::deque<Usage> mUsage; ///< of kSeconds, and the newest entry before them

    // What only a running game makes. It is kept on a clock that stands while the game is paused: so in a pause the
    // last speed, the last steps and their graphs stay as they are, and after it they go on without a gap.
    struct Pace
    {
      double speed = 0.0;
      double target = 1.0;
    };
    struct Step
    {
      double at = 0.0; ///< on the clock that stands in a pause
      float ms = 0.0f;
    };
    [[nodiscard]] double Played(double at) const noexcept;
    void ForgetGame();

    std::deque<Pace> mPaces; ///< one for each beat of the last kLowSeconds of play
    std::deque<Step> mSteps; ///< of the last kLowSeconds of play
    std::optional<double> mPausedAt{};
    std::optional<double> mLetGo{}; ///< when the pause was taken back
    double mStood = 0.0;            ///< seconds of all pauses that are over
    double mLastStep = -1.0;        ///< Usage::at's clock: up to where steps are counted
  };

  /**
   * One row: a label, a bar, a number with its unit, and the whole that it is a part of.
   */
  struct Row
  {
    std::string label{};
    std::string number{};
    std::string unit{};
    std::string whole{};           ///< "/ 120", or "3.2 / 10 cores"; empty when there is none
    std::string words{};           ///< takes the place of all behind the label
    std::optional<double> share{}; ///< 0 to 1: the length of the bar
    State state = State::Plain;
    bool group = false;           ///< the first row of a group: a line stands above it
    bool longName = false;        ///< the label may take the bar's room, too: a player's name
    std::optional<Graph> graph{}; ///< stands behind the label, its number under the label
    std::vector<double> cells{};  ///< one small bar for each processor, 0 to 1
    bool frozen = false;          ///< the last value before a pause, drawn paler
  };

  /**
   * The rows of a page, in the language of `say`: English for a script (PerformanceJson.h).
   */
  [[nodiscard]] std::vector<Row> BuildRows(const Reading& reading, Page page = Page::Overview, const Words& say = {});

  /**
   * The small window: the same numbers without bars and wholes, two of them side by side in each row. The left half is
   * how the game runs, the right half what it uses.
   */
  struct Pair
  {
    Row left;
    Row right;
  };
  [[nodiscard]] std::vector<Pair> BuildCompact(const Reading& reading, const Words& say = {});

  /**
   * `value` in groups of three digits, with a space between them: 24 576.
   */
  [[nodiscard]] std::string Grouped(std::uint64_t value);

  /**
   * What of the panel has room on a small screen. The labels and numbers always stay.
   */
  struct Shape
  {
    bool bars = true;
    bool wholes = true;
  };
  /**
   * The panel may take a quarter of the screen's width: first the bars go, then the wholes.
   */
  [[nodiscard]] Shape ChooseShape(float screen, float base, float bars, float wholes) noexcept;
} // namespace moho::perfpanel

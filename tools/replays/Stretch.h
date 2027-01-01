// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Engine addition: https://github.com/Draiget/scfa-re/issues/908

#include "Course.h"
#include "Prepare.h"

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace scfa::replays
{
  /**
   * The beats <first> to <last> of one game, both included, and the players' checksums that decide about them. Without
   * <last> it goes to the end of the game.
   */
  class Span
  {
  public:
    Span(long long first, std::optional<long long> last, Checksums recorded);

    /**
     * Whether the game came as far as the stretch goes.
     */
    [[nodiscard]] bool Reached(const Course& course, std::optional<long long> beats) const;

    /**
     * Compares the checksums of the sim, by beat, with those of the players. Returns the first beat that differs from
     * all of them. `compared` are the beats before it that had both. The engine compares them as well, but drops one
     * that comes more than 128 beats late, and says so only in its log.
     */
    std::optional<long long> Compare(const std::map<long long, std::string>& sims);

    long long first;
    Checksums recorded;
    std::vector<long long> asked; ///< the beats with a checksum that count
    bool whole;                   ///< it needs the rest of the recording
    long long needed;             ///< the beat to reach
    std::vector<long long> compared;
  };

  /**
   * One game of which a stretch is played.
   */
  struct StretchedGame
  {
    long long id = 0;
    std::optional<long long> beats;
    fs::path run;
    fs::path scfa;

    std::optional<Span> span;
    long long start = 0; ///< the beat of the saved point that it is played from
    std::optional<long long> resumed;
    /**
     * A point that headless says it saved: its beat, its size and its size packed.
     */
    struct Point
    {
      long long beat = 0;
      long long size = 0;
      long long packed = 0;
    };
    std::optional<Point> point;
    std::string failed; ///< why headless saved none
    fs::path points;
    std::int64_t reserved = 0;
  };

  /**
   * A run that looks at one stretch of its games: where it ends, the points it starts from, what it may write.
   *
   * A saved point is a keyframe of headless (src/headless/ReplayKeyframes.h): the sim between two beats. It is for the
   * program that saved it and for the same files only, so the digest that names it holds all of them. `test replays`
   * keeps the points in the shared cache under that name (cmake/launch/stretch.cmake).
   *
   * What a stretch finds is found, but one that matches proves nothing about the game before or after it, and a point
   * could have lost something that the game had. Only a whole game from its start is a proof, and only that is a pass.
   */
  class Stretch
  {
  public:
    struct Settings
    {
      long long first = 0;
      std::optional<long long> last;
      fs::path points;          ///< <id>/ has the points to start from, <id>/new/ gets those of this run
      std::int64_t fetched = 0; ///< bytes that were written to bring them
      std::int64_t largest = 0; ///< the largest point that is known, packed
      std::int64_t share = 0;   ///< percent of the free disk that points may take (cmake/settings/points.cmake)
    };
    using FreeDisk = std::function<std::int64_t(const fs::path& folder)>;

    Stretch(Settings settings, FreeDisk freeDisk);

    /**
     * Cuts the recording, unpacks the point that the game starts from, and returns headless's options.
     */
    [[nodiscard]] Words Begin(StretchedGame& game, const std::string& stream, Words& notes);
    /**
     * Takes in a line of headless about points.
     */
    static void Read(StretchedGame& game, std::string_view line);
    /**
     * Of a game that ended by itself, headless seeing no difference. Never pass: that is a whole game's.
     */
    [[nodiscard]] static std::string Verdict(StretchedGame& game, Course& course);
    /**
     * Keeps the point of a game that has ended, unless the game differed before it.
     */
    void End(StretchedGame& game, Course& course);

    /**
     * Sets what the result of a stretch says beside that of a whole game.
     */
    void AddTo(JsonNode& entry, const StretchedGame& game) const;
    /**
     * One line for the reader about a result.
     */
    [[nodiscard]] std::string Told(const JsonNode& entry) const;
    /**
     * One line when all games have ended: what the points took, or why there is none.
     */
    [[nodiscard]] std::string Report() const;

    [[nodiscard]] const Settings& Asked() const
    {
      return settings_;
    }
    /**
     * What was set aside so far and not given back.
     */
    [[nodiscard]] std::int64_t Used() const
    {
      return room_ - left_;
    }

  private:
    struct Saved
    {
      long long beat = 0;
      std::int64_t size = 0;
      fs::path path;
    };

    [[nodiscard]] std::optional<Saved> SavedBefore(long long id) const;
    [[nodiscard]] fs::path FolderOf(long long id) const;
    [[nodiscard]] std::int64_t Offered(const fs::path& folder) const;
    [[nodiscard]] bool Take(std::int64_t size, std::int64_t offered);
    [[nodiscard]] std::string WhyNot(std::int64_t size) const;
    void NotSaved(const StretchedGame& game, const std::string& why, Words& notes);
    [[nodiscard]] std::string Unkept(const StretchedGame& game, const Course& course, const Words& files) const;

    Settings settings_;
    FreeDisk free_;
    std::int64_t room_ = 0;
    std::int64_t left_ = 0;
    std::int64_t waiting_ = 0; ///< games that have not begun
    std::size_t kept_ = 0;
    Words unsaved_; ///< of each game without its point: which, and why
  };

  /**
   * Free bytes for this user on the disk of <folder>.
   */
  [[nodiscard]] std::int64_t FreeDiskAt(const fs::path& folder);

  /**
   * Has the system stop headless, and this program, from filling the disk with one file. Not on Windows.
   */
  void LimitFiles(const fs::path& folder);

  /**
   * What decides the content of a game's points: everything that the game is played with.
   */
  class PointNames
  {
  public:
    PointNames(const fs::path& headless, const fs::path& pack, const JsonNode& settings);

    [[nodiscard]] std::string Of(const Prepared& prepared) const;

  private:
    std::string common_;
  };
} // namespace scfa::replays

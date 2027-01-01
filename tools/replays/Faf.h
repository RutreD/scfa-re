// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Engine addition: https://github.com/Draiget/scfa-re/issues/908

#include "Files.h"
#include "Recording.h"
#include "Zip.h"

#include <optional>
#include <string>

namespace scfa::replays
{
  /**
   * The recording is damaged. It may be whole at FAF, so that says nothing about the game.
   */
  class Unreadable : public Failure
  {
  public:
    using Failure::Failure;
  };

  /**
   * FAF doesn't have the file, or doesn't give it to us: asking again brings nothing.
   */
  class NotServed : public Failure
  {
  public:
    NotServed(
      int status,
      const std::string& why
    )
      : Failure(why)
      , status(status)
    {}
    int status;
  };

  /**
   * What we take from FAF: one file at a time and with a pause behind each, so that its servers see a slow trickle.
   */
  class Faf
  {
  public:
    explicit Faf(double pauseSeconds);
    virtual ~Faf() = default;

    void BringReplay(long long id, const fs::path& to);
    /**
     * The first line of a recording: what FAF's server wrote of the game. It comes with 4 kB instead of the whole.
     */
    [[nodiscard]] JsonNode HeadOf(long long id);
    void BringMap(const std::string& folder, const fs::path& to);
    void BringMod(const std::string& name, const fs::path& to);
    /**
     * A file of the game's updater, such as lua.3841.nx2.
     */
    void BringGameFile(const std::string& name, const fs::path& to);

  protected:
    /**
     * Asks for <url> once, with <more> words for curl. Returns the status of the answer, or 0 when the connection
     * broke, and why in <why>.
     */
    virtual int Ask(const std::string& url, const Words& more, const fs::path& to, std::string& why);

  private:
    void Bring(const std::string& url, const fs::path& to);
    void Pause(double times = 1) const;

    double pause_;
  };

  /**
   * <text> as a part of an address; the letters of <safe> stay too.
   */
  [[nodiscard]] std::string Quoted(std::string_view text, std::string_view safe = "/");

  /**
   * Asks for <url> once, with the program curl, and puts what comes into <to>. Returns the status of the answer, or 0
   * when the connection broke, and why in <why>.
   */
  int AskCurl(const std::string& url, const Words& more, const fs::path& to, std::string& why);

  /**
   * The whole path of a program on PATH; Failure when there is none.
   */
  [[nodiscard]] std::string ProgramNamed(std::string_view name);

  /**
   * What FAF's server wrote of a game into its recording.
   */
  struct Heading
  {
    std::optional<long long> version; ///< of the game, such as 3841
    std::string mod;                  ///< faf, or another featured mod
    std::optional<long long> players; ///< people, without the armies of an AI
    std::optional<double> minutes;    ///< by the clock: with the lobby, the loading and the pauses
    bool cutOff = false;              ///< the server didn't get all of it
  };

  [[nodiscard]] Heading HeadingOf(const JsonNode& header);

  /**
   * What a recording needs to be played.
   */
  struct Recorded
  {
    Heading heading;
    Head head;
    std::optional<long long> m28; ///< the version of the mod M28AI, the only one that a replay may have
    std::optional<long long> beats;
    std::optional<std::string> refused; ///< why it can never be played
    std::string stream;                 ///< the .scfareplay
  };

  /**
   * Looks at a .fafreplay. Throws Unreadable for a damaged one.
   */
  [[nodiscard]] Recorded LookAt(const std::string& file, long long gameVersion);

  /**
   * The recording at <path>. It is fetched when it is missing or damaged. One that is damaged after that is removed,
   * and Unreadable thrown.
   */
  [[nodiscard]] Recorded GetReplay(Faf& faf, long long id, const fs::path& path, long long gameVersion);

  /**
   * Whether the engine takes this folder for a map: one with a <name>_scenario.lua.
   */
  [[nodiscard]] bool HasScenario(const fs::path& folder);
  /**
   * Unpacks a map into <maps>/<folder>. The name in the zip file may have other capitals, and need not be at its top.
   */
  fs::path UnpackMap(const fs::path& zip, const fs::path& maps, const std::string& folder);

  /**
   * m28ai.v0099
   */
  [[nodiscard]] std::string M28Name(long long version);
  /**
   * The folder with the mod_info.lua somewhere in <folder>.
   */
  [[nodiscard]] std::optional<fs::path> ModIn(const fs::path& folder);
} // namespace scfa::replays

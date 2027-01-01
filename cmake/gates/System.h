// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <format>
#include <functional>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace scfa::gates
{
  using Words = std::vector<std::string>;

  /**
   * Why a check could not be made. It stops the build as a refusal does: what nobody looked at has not passed.
   */
  class Failure : public std::runtime_error
  {
  public:
    using std::runtime_error::runtime_error;
  };

  /**
   * What the checks need of the system: Gates.cpp has the real one, the tests one in memory.
   */
  class System
  {
  public:
    System() = default;
    System(const System&) = delete;
    System& operator=(const System&) = delete;
    virtual ~System() = default;

    /**
     * The bytes of a file, nothing when it cannot be read.
     */
    virtual std::optional<std::string> Load(const std::string& path) = 0;
    /**
     * Writes a file whole or not at all, also when another build writes the same one.
     */
    virtual void Replace(const std::string& path, const std::string& bytes) = 0;
    /**
     * Deletes a file; there may be none.
     */
    virtual void Remove(const std::string& path) = 0;
    /**
     * What changes when a program of the toolchain is replaced: its path, where its links end, its size and time.
     */
    virtual std::string StateOf(const std::string& path) = 0;
    /**
     * What a program prints. Its errors go to the user. @throws Failure when it does not end with 0.
     */
    virtual std::string Run(const Words& command) = 0;
    /**
     * A path beside <path> that no other process uses.
     */
    virtual std::string Beside(const std::string& path) = 0;
    /**
     * A file that every program finds empty.
     */
    virtual std::string Empty()
    {
      return "/dev/null";
    }
    /**
     * Calls <work> once for each number below <count>, on all processors, and throws the first thing that one threw.
     */
    virtual void ForEach(std::size_t count, const std::function<void(std::size_t)>& work) = 0;
  };

  /**
   * The lines of a list that CMake wrote, without the empty ones. Its last line is "end": a list that is cut would name
   * fewer files, and the others would pass unseen.
   */
  inline Words ListIn(System& system, const std::string& path)
  {
    const std::optional<std::string> text = system.Load(path);
    if (!text) {
      throw Failure(std::format("{} cannot be read", path));
    }
    Words lines;
    std::string line;
    for (const char letter : *text + '\n') {
      if (letter == '\n') {
        if (!line.empty()) {
          lines.push_back(std::exchange(line, {}));
        }
      } else if (letter != '\r') {
        line += letter;
      }
    }
    if (lines.empty() || lines.back() != "end") {
      throw Failure(std::format("{} is cut: its last line is not \"end\". Configure again", path));
    }
    lines.pop_back();
    if (lines.empty()) {
      throw Failure(std::format("{} names no file", path));
    }
    return lines;
  }
} // namespace scfa::gates

// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation: map pictures are made sharp (MapPictureSharpen.h) by threads of their own, so
// choosing a map and drawing the interface never wait for one.

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace moho::mappicture
{
  /**
   * One sharp picture asked for. Letting go of the last hold on it drops the work.
   */
  struct Order
  {
    enum class State
    {
      Waiting,
      Ready,   // `pixels` holds the picture, `side` squared, 0xAARRGGBB
      Refused, // the map's file is broken, or its picture shows something else: it stays as it is
      Failed   // the file or the memory was not to be had: another time it may be
    };

    std::string map; // the map file's path in the game's folders
    int side = 0;
    std::vector<std::uint32_t> pixels;
    std::atomic<State> state = State::Waiting;
  };

  /**
   * Reads a whole file of the game by its path into `out`; false when it isn't there. Any thread's to call.
   */
  using FileReader = std::function<bool(const std::string& path, std::vector<char>& out)>;

  /**
   * The threads that make them. They end when nothing is asked for.
   */
  class Workshop
  {
  public:
    /**
     * `threads`: how many paint one picture; 0 for half of the processors, at most 8.
     */
    explicit Workshop(FileReader read, unsigned threads = 0);
    ~Workshop();
    Workshop(const Workshop&) = delete;
    Workshop& operator=(const Workshop&) = delete;

    /**
     * Asks for a map's picture. The newest is made first: it is the one looked at.
     */
    [[nodiscard]] std::shared_ptr<Order> Ask(std::string_view map, int side);

    /**
     * Gives up the picture being made and every waiting one, and returns when no thread is left.
     */
    void Stop();

  private:
    struct Shared;
    std::unique_ptr<Shared> mShared;
  };
} // namespace moho::mappicture

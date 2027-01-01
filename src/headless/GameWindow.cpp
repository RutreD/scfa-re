// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "headless/GameWindow.h"

#include <algorithm>
#include <charconv>
#include <format>
#include <fstream>
#include <iterator>
#include <utility>

#include "platform/ProgramWatch.h"
#include "update/Utf8Path.h"

// Added in our engine implementation: see GameWindow.h.

namespace scfa::headless
{
  CGameWindow::CGameWindow(
    const unsigned long id,
    std::string startFile
  )
    : mStartFile(std::move(startFile))
  {
    if (auto window = platform::process::WatchedProgram::Of(id); window) {
      mWindow = std::move(*window);
    } else {
      mWhyNot = window.error();
    }
  }

  CGameWindow::~CGameWindow() = default;

  std::vector<std::string> CGameWindow::Words(
    const std::string& startText
  )
  {
    std::vector<std::string> words;
    for (std::size_t begin = 0; begin < startText.size();) {
      const std::size_t end = std::min(startText.find('\n', begin), startText.size());
      words.push_back(startText.substr(begin, end - begin));
      begin = end + 1;
    }
    return words;
  }

  std::int32_t CGameWindow::SeatOf(
    const std::string& startFile
  )
  {
    std::ifstream file(moho::PathFromUtf8(startFile), std::ios::binary);
    const std::vector<std::string> words = Words(std::string(std::istreambuf_iterator<char>(file), {}));
    const auto name = std::ranges::find(words, "/serveruid");
    std::int32_t uid = 0;
    if (name != words.end() && std::next(name) != words.end()) {
      const std::string& text = *std::next(name);
      (void)std::from_chars(text.data(), text.data() + text.size(), uid);
    }
    return uid;
  }

  CGameWindow::SNews CGameWindow::Look(
    const std::string& cantGoOn
  )
  {
    if (!mWindow) {
      // Without an eye on the window nothing tells that its player has gone, and the program would play on alone.
      return mWhyNot.empty() ? SNews{} : SNews{ENews::Gone, std::exchange(mWhyNot, {})};
    }
    const Clock::time_point now = Clock::now();
    if (now - mLookedAt < std::chrono::milliseconds(250)) {
      return {};
    }
    mLookedAt = now;
    platform::process::WatchedProgram::SayEndsWithWatched(!cantGoOn.empty()); // its crash dialog asks (CrashReport.h)
    if (mWindow->Running()) {
      return {};
    }
    const std::uint32_t code = mWindow->ExitCode();
    mWindow.reset();
    if (!WindowCrashed(code)) {
      return {
        ENews::Gone,
        code == 0 ? std::string("the game's window was closed")
                  : std::format("the game's window was ended ({:#x})", code)
      };
    }
    if (!cantGoOn.empty()) {
      return {ENews::Gone, std::format("the game's window ended with {:#x}, and {}", code, cantGoOn)};
    }
    const double lived = std::chrono::duration<double>(now - mSince).count();
    if (!mRestarts.Again(lived)) {
      return {
        ENews::Gone, std::format("the game's window ended with {:#x} after {:.0f} s, as the ones before", code, lived)
      };
    }
    std::ifstream file(moho::PathFromUtf8(mStartFile), std::ios::binary);
    std::vector<std::string> words =
      Words(std::string(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()));
    if (words.empty()) {
      return {ENews::Gone, std::format("the game's window ended with {:#x}, and {} says no other", code, mStartFile)};
    }
    const std::string program = words.front();
    words.erase(words.begin());
    // The new window leaves its crash dialog out while a crash of it gets another one (SIMULATE_NoteKeptWindow).
    words.push_back("/keptby");
    words.push_back(std::to_string(platform::process::WatchedProgram::OwnId()));
    words.push_back(std::format("{:.0f}", mRestarts.NextMustLive()));
    auto next = platform::process::WatchedProgram::Start(program, words);
    if (!next) {
      return {ENews::Gone, std::format("the game's window ended with {:#x}; {}", code, next.error())};
    }
    mWindow = std::move(*next);
    mSince = now;
    ++mStarted;
    return {
      ENews::Restarted,
      std::format("the game's window ended with {:#x} after {:.0f} s; started new window {}", code, lived, mStarted)
    };
  }
} // namespace scfa::headless

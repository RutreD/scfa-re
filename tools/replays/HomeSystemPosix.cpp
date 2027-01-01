// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "HomeSystem.h"

#include "platform/Process.h"

#include <chrono>
#include <csignal>
#include <format>
#include <poll.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>

namespace scfa::replays
{
  GameProfile::GameProfile(
    fs::path folder
  )
    : folder_(fs::absolute(folder).lexically_normal())
  {
    fs::remove_all(folder_);
    for (const char* const below : {"data", "config", "cache", "documents", "tmp"}) {
      fs::create_directories(folder_ / below);
    }
  }

  GameProfile::~GameProfile()
  {
    std::error_code ignored;
    fs::remove_all(folder_, ignored);
  }

  void GameProfile::Start(
    const fs::path& program,
    Words args,
    const std::function<void(const fs::path&, const Words&)>& start
  ) const
  {
    // env sets them and becomes the game; this program's other thread may be reading its own.
    Words words;
    const auto set = [&](std::string_view name, const fs::path& value) {
      words.push_back(std::format("{}={}", name, TextOf(value)));
    };
    set("HOME", folder_);
    set("XDG_DATA_HOME", folder_ / "data");
    set("XDG_CONFIG_HOME", folder_ / "config");
    set("XDG_CACHE_HOME", folder_ / "cache");
    set("XDG_DOCUMENTS_DIR", folder_ / "documents");
    set("TMPDIR", folder_ / "tmp");
    words.push_back(TextOf(program));
    words.append_range(std::move(args));
    start("/usr/bin/env", words);
  }

  fs::path GameProfile::Replay() const
  {
    return folder_ / "replay";
  }

  std::unique_ptr<Program> StartWithWindow(
    const fs::path&,
    const Words&,
    const std::string&
  )
  {
    throw Failure("the mode gui is there on Windows alone");
  }

  bool SetSuspended(
    long long id,
    bool suspended
  )
  {
    return ::kill(static_cast<pid_t>(id), suspended ? SIGSTOP : SIGCONT) == 0;
  }

  void EndLeftOver(
    long long id,
    const std::string& title
  )
  {
    const auto answer =
      platform::process::Run("/bin/ps", {"-o", "command=", "-p", std::to_string(id)}, std::chrono::seconds(10));
    if (id > 1 && answer && answer->out.contains(title)) {
      (void)::kill(static_cast<pid_t>(id), SIGKILL); // it may be suspended, and would not hear another
    }
  }

  void LeaveConsole()
  {
    (void)::setsid();
  }

  struct Keys::Before
  {
    termios mode{};
    bool changed = false;
  };

  Keys::Keys()
    : before_(std::make_unique<Before>())
  {
    if (::tcgetattr(STDIN_FILENO, &before_->mode) == 0) {
      termios mode = before_->mode;
      mode.c_lflag &= ~static_cast<tcflag_t>(ICANON | ECHO | ISIG);
      before_->changed = ::tcsetattr(STDIN_FILENO, TCSANOW, &mode) == 0;
    }
  }

  Keys::~Keys()
  {
    if (before_->changed) {
      (void)::tcsetattr(STDIN_FILENO, TCSANOW, &before_->mode);
    }
  }

  std::optional<char> Keys::Next()
  {
    pollfd in{STDIN_FILENO, POLLIN, 0};
    char key = 0;
    return ::poll(&in, 1, 0) > 0 && ::read(STDIN_FILENO, &key, 1) == 1 ? std::optional(key) : std::nullopt;
  }

  std::pair<std::size_t, std::size_t> ScreenSize()
  {
    winsize size{};
    return ::ioctl(STDOUT_FILENO, TIOCGWINSZ, &size) == 0 && size.ws_col != 0
      ? std::pair<std::size_t, std::size_t>(size.ws_col, size.ws_row)
      : std::pair<std::size_t, std::size_t>(120, 40);
  }
} // namespace scfa::replays

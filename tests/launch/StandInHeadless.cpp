// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
//
// Stands in for headless in ReplayToolTests.cpp and its neighbours. It plays nothing and says that the recording was
// played to its end. With `limits` alone it says what the system lets it write, and whether the signal of that limit is
// ignored. Among its words mean:
//
// - `differs`: it differs at beat 500 and goes on for a minute, with memory that takes a while to give back.
// - `dies`: it ends at once and says nothing.
// - `folder`: it says first where the system lets it keep its files.
// - `blind`: its check of what a server shows an army has found something.
// - `leaks`: the simulation of the game for army 1, or of one without --focus, is another one at beat 7.
// - `forgets`: the packet of army 1 lacks a delete at beat 8.
//
// The last two are in the files of --digests and --view-packets, into which it writes ten beats.
#include "moho/sim/SimChecksumMessage.h"
#include "platform/PlatformDefines.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#if SCFA_PLATFORM_POSIX
#include <csignal>
#include <cstdlib>
#include <sys/resource.h>
#else
#include <Windows.h>

#include <ShlObj.h>
#endif

namespace
{
  /**
   * The word <behind> places after the option <name>, or "".
   */
  std::string After(
    int count,
    char** words,
    std::string_view name,
    int behind = 1
  )
  {
    for (int n = 1; n + behind < count; ++n) {
      if (words[n] == name) {
        return words[n + behind];
      }
    }
    return "";
  }

  void WriteBeats(
    int count,
    char** words
  )
  {
    const std::string digests = After(count, words, "--digests");
    if (digests.empty()) {
      return;
    }
    const auto asked = [&](std::string_view word) {
      return std::any_of(words + 1, words + count, [&](const char* one) {
        return one == word;
      });
    };
    const bool nobody = After(count, words, "--focus") == "-1";
    const int last = nobody ? 10 : 11; // it is not the same each time
    std::ofstream sums(digests);
    for (int beat = 1; beat <= last; ++beat) {
      const std::string focus = After(count, words, "--focus");
      const bool other = asked("leaks") && (focus.empty() || focus == "1") && beat == 7;
      sums << beat << ' ' << (other ? "b" : "a") << '\n';
    }
    if (const std::string packets = After(count, words, "--view-packets", 2); !packets.empty()) {
      std::ofstream lines(packets);
      std::ofstream records(After(count, words, "--view-packets-entries"));
      for (int beat = 1; beat <= last; ++beat) {
        const bool lacks = asked("forgets") && nobody && After(count, words, "--view-packets") == "1" && beat == 8;
        lines << beat << " 1 0 0 0 " << (lacks ? 0 : 1) << " 0 a a a a " << (lacks ? "a" : "d") << " a a\n";
        records << beat << " c 5 a\n" << (lacks ? "" : std::to_string(beat) + " d 0010000b a\n");
      }
    }
  }
} // namespace

int main(
  int count,
  char** words
)
{
  if (count == 2 && std::string_view(words[1]) == "limits") {
#if SCFA_PLATFORM_POSIX
    rlimit limit{};
    getrlimit(RLIMIT_FSIZE, &limit);
    struct sigaction now{};
    sigaction(SIGXFSZ, nullptr, &now);
    std::printf(
      "%llu %s", static_cast<unsigned long long>(limit.rlim_cur), now.sa_handler == SIG_IGN ? "ignored" : "deadly"
    );
#else
    std::printf("no limit of the system");
#endif
    return 0;
  }
  for (int n = 1; n < count; ++n) {
    if (std::string_view(words[n]) == "dies") {
      return 3;
    }
    if (std::string_view(words[n]) == "folder") {
#if SCFA_PLATFORM_POSIX
      const char* const folder = std::getenv("XDG_DATA_HOME");
      std::printf("folder %s\n", folder ? folder : "of the player");
#else
      wchar_t folder[MAX_PATH]{};
      (void)::SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, SHGFP_TYPE_CURRENT, folder);
      std::printf("folder %ls\n", folder);
#endif
    }
    if (std::string_view(words[n]) == "blind") {
      std::printf(
        "[r1] oracle check: focus 0, 9 beats, 3 entity-beats differ; spatial oracle: 9 army-beats, 0 differ\n"
      );
    }
    if (std::string_view(words[n]) == "waits") {
      std::this_thread::sleep_for(std::chrono::minutes(1));
      return 0;
    }
    if (std::string_view(words[n]) == "differs") {
      const std::vector<char> memory(256u << 20, 1);
      std::printf("[r1] ");
      std::printf(
        moho::kChecksumMismatchFormat, 500, std::string(32, 'a').c_str(), std::string(32, 'b').c_str(), "Somebody"
      );
      std::printf("\n");
      std::fflush(stdout);
      std::this_thread::sleep_for(std::chrono::minutes(1));
      return memory.back();
    }
  }
  WriteBeats(count, words);
  std::printf(
    "[r1] loaded in 0.1s: 2 armies\n[r1] GAME-ENDED beat 1000\n[r1] beats=1000 last-beat=1000 game-over=True\n"
  );
  std::printf("[r1] VERDICT ended=True crash=False\n");
  return 0;
}

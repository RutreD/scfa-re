// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// scfa_sampler: where the time of a program goes, on 64-bit Windows. It stops the program's busiest threads for an
// instant, many times a second, and notes the calls that each is in. The program needs no change, only its symbols
// (.pdb) beside it. Time is the clock's, so what a thread waits for counts too. `scfa perf` runs it.
#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <print>

#include <windows.h>

#include "Watch.h"
#include "platform/CommandLineQuote.h"

namespace
{
  using namespace scfa::sampler;
  namespace fs = std::filesystem;

  constexpr const char* kUsage =
    "scfa_sampler run <report.txt> <program> [<its options>...]\n"
    "    starts the program and watches it until it ends; the exit code is the program's\n"
    "scfa_sampler attach <report.txt> <process id> <seconds>\n"
    "    watches one that runs\n"
    "    Both write the report, and beside it the calls of every thread as <report>.folded,\n"
    "    which programs that draw flame graphs read as well, https://www.speedscope.app for one\n"
    "scfa_sampler threads <x.folded>\n"
    "    the threads in such a file\n"
    "scfa_sampler top <x.folded> <thread> [<rows>]\n"
    "    the functions a thread spends its time in\n"
    "scfa_sampler under <x.folded> <thread> <function> [<rows>]\n"
    "    how the time of a function is divided over what it calls\n"
    "scfa_sampler callers <x.folded> <thread> <function> [<rows>]\n"
    "    who calls it\n";

  constexpr std::size_t kRows = 40;

  struct CloseIt
  {
    void operator()(
      const HANDLE handle
    ) const noexcept
    {
      ::CloseHandle(handle);
    }
  };

  using Handle = std::unique_ptr<void, CloseIt>;

  /**
   * An argument in the console's letters: names of functions and threads are plain ones.
   */
  [[nodiscard]] std::string Plain(
    const std::wstring_view text
  )
  {
    std::string plain;
    for (const wchar_t letter : text) {
      plain += letter < 128 ? static_cast<char>(letter) : '?';
    }
    return plain;
  }

  [[nodiscard]] bool Number(
    const std::wstring_view text,
    unsigned long& number
  )
  {
    const std::string plain = Plain(text);
    const char* const end = plain.data() + plain.size();
    const auto read = std::from_chars(plain.data(), end, number);
    return read.ec == std::errc{} && read.ptr == end && number > 0;
  }

  [[nodiscard]] std::string ReportOf(
    const Watched& watched
  )
  {
    std::string text = std::format("{:.0f} s\n", watched.seconds);
    if (!watched.hasSymbols) {
      text += "The program's symbols (.pdb) were not found: its functions have no names here, and its main and sim "
              "threads are "
              "not known. Put the .pdb of the same build beside the program.\n";
    }
    text += "\n== frames\n";
    if (!watched.countsFrames) {
      text += watched.hasSymbols ? "(this program does not count its frames)\n" : "(not known)\n";
    } else {
      text += "minute  frames    fps  ms a frame  main thread's ms a frame\n";
      for (std::size_t index = 0; index < watched.minutes.size(); ++index) {
        const Watched::Minute& minute = watched.minutes[index];
        const double frames = std::max(1.0, static_cast<double>(minute.frames));
        text += std::format(
          "{:6}  {:6}  {:5.1f}  {:10.2f}  {:24.2f}\n",
          index + 1,
          minute.frames,
          static_cast<double>(minute.frames) / std::max(minute.seconds, 0.001),
          1000.0 * minute.seconds / frames,
          minute.mainMs / frames
        );
      }
    }

    text += "\n== threads\nprocessors  samples  name\n";
    std::map<std::string, double> cpu;
    for (const Watched::Thread& thread : watched.threads) {
      cpu[thread.name] += thread.cpuSeconds;
    }
    std::vector<std::pair<double, std::string>> rows;
    for (const auto& [name, seconds] : cpu) {
      rows.emplace_back(seconds, name);
    }
    std::ranges::sort(rows, std::greater{});
    for (const auto& [seconds, name] : rows) {
      const auto calls = watched.profile.threads.find(name);
      if (calls != watched.profile.threads.end()) {
        text += std::format(
          "{:10.2f}  {:7}  {}\n", seconds / std::max(watched.seconds, 0.001), calls->second.Samples(), name
        );
      }
    }
    if (watched.rounds > 0) {
      const auto share = [&](const unsigned long long part) {
        return 100.0 * static_cast<double>(part) / static_cast<double>(watched.rounds);
      };
      text += std::format(
        "Since both are known: main and sim both at work {:.1f} % of the time, only main {:.1f} %, only sim {:.1f} %, "
        "both wait {:.1f} %\n",
        share(watched.both),
        share(watched.onlyMain),
        share(watched.onlySim),
        share(watched.rounds - watched.both - watched.onlyMain - watched.onlySim)
      );
    }
    for (const std::string_view role : {"main", "sim"}) {
      if (const auto calls = watched.profile.threads.find(role); calls != watched.profile.threads.end()) {
        text += std::format("\n== {}: ", role) + TopText(watched.profile.names, calls->second, kRows);
      }
    }
    return text;
  }

  [[nodiscard]] bool Write(
    const fs::path& file,
    const std::string& text
  )
  {
    std::error_code error;
    fs::create_directories(fs::absolute(file).parent_path(), error);
    std::ofstream out(file, std::ios::binary);
    out << text;
    out.close();
    if (!out) {
      std::println(stderr, "{} could not be written", file.string());
    }
    return static_cast<bool>(out);
  }

  /**
   * Watches the program and writes what was seen; whether there is a report.
   */
  [[nodiscard]] bool WatchInto(
    const fs::path& report,
    const HANDLE process,
    const DWORD id,
    const std::chrono::steady_clock::duration most
  )
  {
    const std::expected<Watched, std::string> watched = Watch(process, id, most);
    if (!watched) {
      std::println(stderr, "scfa_sampler: {}", watched.error());
      return false;
    }
    if (watched->profile.threads.empty()) {
      return Write(report, "No samples: the program ended before a thread of it was busy.\n");
    }
    fs::path folded = report;
    folded.replace_extension(".folded");
    if (!Write(folded, watched->profile.Folded()) || !Write(report, ReportOf(*watched))) {
      return false;
    }
    std::println("The samples: {}", report.string());
    std::println("The calls of every thread: {}", folded.string());
    return true;
  }

  int Run(
    const fs::path& report,
    const std::vector<std::wstring_view>& command
  )
  {
    std::wstring line;
    for (const std::wstring_view word : command) {
      line += line.empty() ? L"" : L" ";
      platform::AppendQuotedArgument(word, [&](const wchar_t letter) {
        line += letter;
      });
    }
    fs::path program = fs::absolute(command[0]);
    if (std::error_code error; !fs::exists(program, error)) {
      program += L".exe";
    }
    STARTUPINFOW start{};
    start.cb = sizeof(start);
    PROCESS_INFORMATION made{};
    if (
      ::CreateProcessW(program.c_str(), line.data(), nullptr, nullptr, TRUE, 0, nullptr, nullptr, &start, &made) ==
      FALSE
    ) {
      std::println(stderr, "scfa_sampler: {} did not start ({})", Plain(command[0]), ::GetLastError());
      return 1;
    }
    const Handle process(made.hProcess);
    ::CloseHandle(made.hThread);
    // Ctrl+C ends the program; this one stays for its report.
    ::SetConsoleCtrlHandler([](const DWORD event) -> BOOL {
      return event == CTRL_C_EVENT ? TRUE : FALSE;
    }, TRUE);
    (void)WatchInto(report, process.get(), made.dwProcessId, std::chrono::hours(24 * 365));
    DWORD status = 1;
    (void)::WaitForSingleObject(process.get(), INFINITE); // it goes on when it could not be watched
    (void)::GetExitCodeProcess(process.get(), &status);
    return static_cast<int>(status);
  }

  int Attach(
    const fs::path& report,
    const DWORD id,
    const unsigned long seconds
  )
  {
    const Handle process(::OpenProcess(SYNCHRONIZE | PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, id));
    if (!process) {
      std::println(stderr, "scfa_sampler: process {} cannot be opened ({})", id, ::GetLastError());
      return 1;
    }
    return WatchInto(report, process.get(), id, std::chrono::seconds(seconds)) ? 0 : 1;
  }

  int Show(
    const std::wstring_view what,
    const std::vector<std::wstring_view>& words
  )
  {
    std::ifstream in(fs::path(words[0]), std::ios::binary);
    if (!in) {
      std::println(stderr, "{} cannot be read", fs::path(words[0]).string());
      return 1;
    }
    const std::string text{std::istreambuf_iterator(in), {}};
    Profile profile;
    if (const std::size_t wrong = profile.Read(text); wrong != 0) {
      std::println(stderr, "{}: line {} is no chain of calls with a count", fs::path(words[0]).string(), wrong);
      return 1;
    }
    if (what == L"threads") {
      for (const auto& [name, calls] : profile.threads) {
        std::println("{:8} samples  {}", calls.Samples(), name);
      }
      return 0;
    }
    const auto calls = profile.threads.find(Plain(words[1]));
    if (calls == profile.threads.end()) {
      std::println(stderr, "There is no thread {}: `scfa_sampler threads` lists them", Plain(words[1]));
      return 1;
    }
    const std::size_t named = what == L"top" ? 2 : 3;
    unsigned long rows = kRows;
    if (words.size() > named && !Number(words[named], rows)) {
      std::print(stderr, "{}", kUsage);
      return 2;
    }
    std::print(
      "{}",
      what == L"top" ? TopText(profile.names, calls->second, rows)
                     : SplitText(profile.names, calls->second, Plain(words[2]), what == L"callers", rows)
    );
    return 0;
  }
} // namespace

int wmain(
  const int argc,
  wchar_t** const argv
)
{
  const std::vector<std::wstring_view> words(argv + std::min(argc, 1), argv + argc);
  const std::wstring_view what = words.empty() ? L"" : words[0];
  const std::vector<std::wstring_view> rest(
    words.begin() + std::min<std::ptrdiff_t>(std::ssize(words), 1), words.end()
  );
  if (what == L"run" && rest.size() >= 2) {
    return Run(rest[0], {rest.begin() + 1, rest.end()});
  }
  unsigned long id = 0;
  unsigned long seconds = 0;
  if (what == L"attach" && rest.size() == 3 && Number(rest[1], id) && Number(rest[2], seconds)) {
    return Attach(rest[0], id, seconds);
  }
  if (
    (what == L"threads" && rest.size() == 1) || (what == L"top" && (rest.size() == 2 || rest.size() == 3)) ||
    ((what == L"under" || what == L"callers") && (rest.size() == 3 || rest.size() == 4))
  ) {
    return Show(what, rest);
  }
  std::print("{}", kUsage);
  return what == L"--help" ? 0 : 2;
}

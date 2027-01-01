// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
/**
 * A flag of `scfa` means the same at each place, and a dry run starts nothing.
 *
 * cmake/launch/line.cmake is the one reader of a line, cmake/settings/flags.cmake its table. The first rule gives it
 * each flag at each place, so the steps of a command can follow only from its words and from the order of its flags;
 * the second rule compares the steps for that order; the third looks at every program that a dry run starts.
 *
 * Each command here is told to show another computer's steps (-DSCFA_HOST), on which nothing runs, whatever the reader
 * makes of the line.
 *
 * docs/rules/a-command-says-what-it-does-and-guesses-nothing.md
 */

#include "Rules.h"

#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <future>
#include <iterator>
#include <regex>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#if SCFA_PLATFORM_WINDOWS
#define SCFA_TEST_HOST "windows-x64"
#elif SCFA_PLATFORM_MACOS // the commands have a file for it, cmake/launch/systems/macos.cmake
#define SCFA_TEST_HOST "macos-arm64"
#else
#define SCFA_TEST_HOST "linux-x64"
#endif

namespace
{
  std::string Read(
    const std::string& plant
  )
  {
    return rules::Prints(
      "-DPLANT=" + plant + " -P \"" + (rules::kSource / "tests/launch/line.cmake").generic_string() + "\""
    );
  }

  std::string Scfa(
    const std::string& host,
    const std::string& words
  )
  {
    return "-DSCFA_HOST=" + host + " -P \"" + (rules::kSource / "cmake/launch/scfa.cmake").generic_string() + "\" -- " +
      words;
  }

  /**
   * A line of `cmake --trace-expand --trace-format=json-v1` as "<command> <arguments>" when it starts a program or
   * changes a file, else "".
   */
  std::string Deed(
    const std::string& line
  )
  {
    static const std::regex changes(
      "^file "
      "(LOCK|WRITE|APPEND|TOUCH|CONFIGURE|MAKE_DIRECTORY|REMOVE|RENAME|COPY|INSTALL|CREATE_LINK|CHMOD|DOWNLOAD|UPLOAD|"
      "ARCHIVE_)"
    );
    constexpr std::string_view kArguments = R"({"args":[)";
    constexpr std::string_view kCommand = R"("cmd":")";
    const std::size_t at = line.rfind(kCommand);
    if (!line.starts_with(kArguments) || at == std::string::npos) {
      return "";
    }
    const std::size_t from = at + kCommand.size();
    const std::string command = line.substr(from, line.find('"', from) - from);
    if (command != "execute_process" && command != "file" && command != "configure_file") {
      return "";
    }
    // An argument that is a list, and a list of arguments, read the same.
    std::string text = line.substr(kArguments.size(), at - kArguments.size());
    text = std::regex_replace(text, std::regex(R"(","|;)"), " ");
    std::erase(text, '"');
    text = command + " " + text;
    return command == "file" && !std::regex_search(text, changes) ? "" : text;
  }

  /**
   * Whether a program only answers a question: what is not named here may do more.
   */
  bool Asks(
    const std::string& deed
  )
  {
    if (std::regex_search(deed, std::regex(" (OUTPUT|ERROR)_FILE "))) {
      return false;
    }
    // scfa_lock_holder of cmake/ScfaLock.cmake: who holds a lock file that is there. One that takes a lock says `busy`.
    if (
      std::regex_search(deed, std::regex(R"(^file LOCK \S+ (GUARD PROCESS RESULT_VARIABLE held TIMEOUT 0|RELEASE)\])"))
    ) {
      return true;
    }
    // The file on which _scfa_no_locks tried it.
    if (std::regex_search(deed, std::regex(R"(^file REMOVE_RECURSE \S*/scfa-lock-[0-9a-f]{12}\])"))) {
      return true;
    }
    static const std::regex questions(
      R"(^execute_process COMMAND (\S*cmake(\.exe)? -E env (\w+=\S* )+)?()"
      R"(\S*cmake(\.exe)? -E (echo|cat|sleep) )"
      R"(|(\S*/)?(nproc|id|ps|df|du|stat|lsof|uname|getconf|sysctl|vm_stat|sw_vers|tasklist|xcode-select)(\.exe)? )"
      R"(|sh \S*linux-programs\.sh )" // reads /proc
      R"(|powershell (?!.*(SetValue|Start-|Stop-|Remove-|Set-)).*(Get-CimInstance Win32_Process|::IsProcessorFeaturePresent))"
      // scfa_program_in of cmake/launch/systems/windows.cmake gives a folder its own name, which fails while someone
      // works in it
      R"(|cmd /d /v:on /c ren !SCFA_FROM! !SCFA_TO! )"
      R"(|xcrun .*--(find|show-))"
      R"(|(/\S*/)?find(\.exe)? (?!.*( -delete| rm )))"
      // _scfa_no_locks of cmake/ScfaLock.cmake: whether Windows has locks in a folder, tried on a file of a random name
      R"(|\S*cmake(\.exe)? -P \S*/cmake/ScfaLock\.cmake -- \S*/scfa-lock-[0-9a-f]{12} RESULT_VARIABLE )"
      R"(|git (-[cC] \S+ )*(--exec-path|rev-parse|remote --verbose|merge-base|ls-files|diff|describe|show|status|log|check-attr|ls-tree|cat-file|rev-list) )"
      R"(|\S+ --version )"
      R"(|.*scfa-launch(\.cmake)?( --)? --show ))"
    );
    // On Windows a program lies in a folder whose name has a space.
    static const std::regex folders(R"([A-Z]:/Program Files( \(x86\))?/)");
    return std::regex_search(std::regex_replace(deed, folders, "/"), questions);
  }

  /**
   * What a dry run of <words> starts or writes that is no question.
   */
  std::set<std::string> Starts(
    const std::string& words
  )
  {
    const std::string command =
      "\"" SCFA_TEST_CMAKE "\" --trace-expand --trace-format=json-v1 " + Scfa(SCFA_TEST_HOST, words) + " 2>&1";
#if SCFA_PLATFORM_WINDOWS
    std::FILE* const program = _popen(("\"" + command + "\"").c_str(), "r");
#else
    std::FILE* const program = popen(command.c_str(), "r");
#endif
    std::set<std::string> deeds;
    if (program == nullptr) {
      return {"it did not start"};
    }
    // Up to 140 MB for one command: read as it comes and never kept.
    std::string line;
    std::size_t lines = 0;
    std::vector<char> part(1 << 16);
    while (const std::size_t size = std::fread(part.data(), 1, part.size(), program)) {
      std::string_view rest(part.data(), size);
      while (!rest.empty()) {
        const std::size_t end = rest.find('\n');
        line.append(rest.substr(0, end));
        if (end == std::string_view::npos) {
          break;
        }
        rest.remove_prefix(end + 1);
        ++lines;
        if (const std::string deed = Deed(line); !deed.empty() && !Asks(deed)) {
          deeds.insert(deed);
        }
        line.clear();
      }
    }
#if SCFA_PLATFORM_WINDOWS
    _pclose(program);
#else
    pclose(program);
#endif
    if (lines < 1000) { // else a CMake without the trace would pass for a command that starts nothing
      deeds.insert("the trace has only " + std::to_string(lines) + " lines");
    }
    return deeds;
  }
} // namespace

TEST(
  LineRules,
  AFlagMeansTheSameAtEachPlace
)
{
  const std::string said = Read("");
  EXPECT_TRUE(std::regex_match(said, std::regex(R"(\n?[0-9]{3,} lines, 0 wrong\n)")))
    << said << "\nThe reader is cmake/launch/line.cmake.";
}

TEST(
  LineRules,
  AFlagMeansTheSameAtEachPlace_FindsEachWay
)
{
  EXPECT_TRUE(Read("last").contains("`scfa package --dry-run` is read as package|||OFF|"));
  EXPECT_TRUE(Read("groups").contains("--target=v"));
  EXPECT_TRUE(Read("unknown").contains("is not refused with `has no --moon`"));
  EXPECT_TRUE(Read("near").contains("is not refused with `Is it --dry-run?`"));
}

/**
 * `with <pull requests>` is read in one place for every command. One that cannot take it has to say what to type, else
 * the reader hands the words on and the command makes something else of them.
 */
namespace
{
  std::set<std::string> CommandsWithoutAnAnswer(
    const std::string& table
  )
  {
    std::string takes;
    std::smatch found;
    if (std::regex_search(table, found, std::regex(R"(\nset\(SCFA_TAKE_WITH ([a-z ]+)\))"))) {
      takes = " " + found[1].str() + " ";
    }
    std::set<std::string> without;
    for (const auto& entry : std::filesystem::directory_iterator(rules::kSource / "cmake/launch/commands")) {
      const std::string command = entry.path().stem().string();
      if (
        entry.path().extension() == ".cmake" &&
        takes.contains(" " + command + " ") == table.contains("\nset(SCFA_WITHOUT_" + command + " ")
      ) {
        without.insert(command);
      }
    }
    return without;
  }
} // namespace

namespace
{
  /**
   * Behind `with 947` a hint is typed with it again, so one that names a command without it would be refused.
   */
  std::set<std::string> HintsThatWouldBeRefused(
    const rules::Texts& texts
  )
  {
    std::set<std::string> hints;
    const std::regex hint(R"(\$\{SCFA_COMMAND\} ([a-z]+))");
    const std::string& table = texts.at("cmake/settings/flags.cmake");
    for (const auto& [file, text] : texts) {
      const std::string command = std::filesystem::path(file).stem().string();
      const bool itself = file.starts_with("cmake/launch/commands/") && table.contains("SCFA_WITHOUT_" + command + " ");
      // The linter names `format` for the files of a pull request. That it refuses says who formats them.
      if (!file.starts_with("cmake/") || itself || file == "cmake/launch/lint.cmake") {
        continue;
      }
      for (std::sregex_iterator at(text.begin(), text.end(), hint), end; at != end; ++at) {
        if (table.contains("\nset(SCFA_WITHOUT_" + (*at)[1].str() + " ")) {
          hints.insert(file + ": " + at->str());
        }
      }
    }
    return hints;
  }
} // namespace

TEST(
  LineRules,
  AHintNamesNoCommandThatRefusesPullRequests
)
{
  EXPECT_EQ(HintsThatWouldBeRefused(rules::Checkout()), std::set<std::string>{})
    << "Write ${SCFA_COMMAND_ALONE} there: it has no `with <pull requests>`.";
}

TEST(
  LineRules,
  AHintNamesNoCommandThatRefusesPullRequests_FindsOne
)
{
  rules::Texts texts = rules::Checkout();
  texts.at("cmake/launch/steps.cmake") += "\nmessage(\"Next: ${SCFA_COMMAND} path\")\n";
  EXPECT_EQ(HintsThatWouldBeRefused(texts), std::set<std::string>{"cmake/launch/steps.cmake: ${SCFA_COMMAND} path"});
}

TEST(
  LineRules,
  EachCommandTakesPullRequestsOrSaysWhyNot
)
{
  EXPECT_EQ(CommandsWithoutAnAnswer(rules::Checkout().at("cmake/settings/flags.cmake")), std::set<std::string>{})
    << "Each of these stands in SCFA_TAKE_WITH of cmake/settings/flags.cmake or has a sentence there, not both.";
}

TEST(
  LineRules,
  EachCommandTakesPullRequestsOrSaysWhyNot_FindsAForgottenOneAndOneWithBoth
)
{
  const std::string table = rules::Checkout().at("cmake/settings/flags.cmake");
  EXPECT_EQ(
    CommandsWithoutAnAnswer(std::regex_replace(table, std::regex(" perf test"), " test")), std::set<std::string>{"perf"}
  );
  EXPECT_EQ(CommandsWithoutAnAnswer(table + "\nset(SCFA_WITHOUT_play \"\")\n"), std::set<std::string>{"play"});
}

/**
 * The reader keeps the flags in the order in which they stand, so a command could make something of that.
 */
TEST(
  LineRules,
  TheOrderOfFlagsChangesNoStep
)
{
  struct Case
  {
    const char* words;
    std::vector<std::string> flags;
    const char* step;
  };
  const std::vector<Case> cases{
    {"build dev game", {"--target linux-x64", "-DONE=1", "-DTWO=2"}, "cmake --build"},
    {"test dev server", {"--target linux-x64", "-R lua", "-j 3", "-LE slow"}, "ctest"},
    {"test release replays 28013263", {"--target linux-x64", "--from 1325", "--to 1345"}, "28013263"},
    {"test release replays 28013263", {"--target linux-x64", "--views packets"}, "--compare packets"},
    {"play release game", {"--target linux-x64", "--processor any"}, "scfa_client"},
    {"play dev server", {"--map scmp_009", "--ais 3", "--target linux-x64"}, "/ownserver scmp_009 3"},
    {"package game", {"--target linux-x64", "--version 1.2.3", "--processor x86-64"}, "cmake --build"},
  };
  for (const Case& one : cases) {
    const auto steps = [&](const std::vector<std::string>& flags) {
      std::string words = one.words;
      for (const std::string& flag : flags) {
        words += " " + flag;
      }
      // The options that cmake and ctest get stand in the order in which somebody wrote them, which means nothing
      // there. The name of the game's log has the time.
      const std::string said =
        std::regex_replace(rules::Prints(Scfa("linux-x64", words)), std::regex(R"(\d{4}-\d\d-\d\d_[\d-]+)"), "<time>");
      std::istringstream lines(said);
      std::string sorted;
      for (std::string line; std::getline(lines, line);) {
        std::istringstream in(line);
        std::vector<std::string> parts{std::istream_iterator<std::string>(in), {}};
        std::ranges::sort(parts);
        for (const std::string& part : parts) {
          sorted += part + " ";
        }
        sorted += "\n";
      }
      EXPECT_TRUE(said.contains(one.step) && !said.contains("Write: ")) << words << ": " << said;
      return sorted;
    };
    std::vector<std::string> flags = one.flags;
    std::ranges::sort(flags);
    const std::string first = steps(flags);
    std::vector<std::string> back(flags.rbegin(), flags.rend());
    EXPECT_EQ(steps(back), first) << one.words;
    std::ranges::rotate(flags, flags.begin() + 1);
    EXPECT_EQ(steps(flags), first) << one.words;
  }
}

TEST(
  LineRules,
  ADryRunOnlyAsks
)
{
  // `update` is left out: to say what is newer it asks GitHub and FAF's server, which no test does.
  const std::vector<std::string> lines{
    "build dev all",
    "test dev all",
    "test release changed",
    "test memory",
    "test races",
    "test coverage",
    "test shipped",
    "play release",
    "debug debug",
    "perf",
    "package",
    "check",
    "clean",
    "clean unused",
    "format",
    "format --check",
    "profile",
    "path"
  };
  const auto deeds = rules::AskedAtOnce(lines, [](const std::string& words) {
    return Starts("--dry-run " + words);
  });
  for (std::size_t at = 0; at < lines.size(); ++at) {
    for (const std::string& deed : deeds[at]) {
      ADD_FAILURE() << "`scfa --dry-run " << lines[at] << "` does more than ask: " << deed.substr(0, 300);
    }
  }
}

TEST(
  LineRules,
  ADryRunOnlyAsks_FindsEachWay
)
{
  const auto run = [](const std::string& arguments) {
    return Deed(
      "{\"args\":[\"COMMAND\"," + arguments + R"(,"RESULT_VARIABLE","s"],"cmd":"execute_process","file":"x"})"
    );
  };
  for (const char* const deed :
       {R"("/usr/bin/cmake","--build","--preset","x")",
        R"("ctest","--preset","x")",
        R"("git","-c;a=b","fetch;--quiet")",
        R"("git","checkout","x")",
        R"("find","tmp","-delete")",
        R"("C:/Program Files/Git//usr/bin/find.exe","tmp","-delete")",
        R"("C:/x/cmake.exe","-P","C:/x/cmake/ScfaLock.cmake","--","C:/x/locks/dev")",
        R"("cmake","-E","rm","-rf","x")",
        R"("cmake","-E","env","LC_ALL=C","ninja","all")",
        R"("powershell","-Command","Get-CimInstance Win32_Process | Stop-Process")",
        R"("sh;tools/release/linux/scfa-launch","--program","x")"}) {
    EXPECT_TRUE(!run(deed).empty() && !Asks(run(deed))) << run(deed);
  }
  EXPECT_TRUE(Asks(run(R"("git","-c","core.quotePath=off","ls-files;--cached")")));
  EXPECT_TRUE(Asks(run(R"("git","rev-parse","HEAD")")));
  EXPECT_TRUE(Asks(run(R"("git","--exec-path")"))); // on Windows, before each command
  EXPECT_FALSE(Asks(run(R"("git","rev-parse","HEAD","OUTPUT_FILE","x")")));
  EXPECT_TRUE(Asks(run(R"("C:/Program Files/CMake/bin/cmake.exe","-E","echo","x")")));
  EXPECT_FALSE(Asks(run(R"("C:/Program Files/CMake/bin/cmake.exe","--build","x")")));
  EXPECT_TRUE(Asks(run(R"("C:/Program Files/Git//usr/bin/stat.exe","-c","%h","x")")));
  EXPECT_TRUE(Asks(run(R"("C:/Program Files/Git//usr/bin/find.exe","C:/x/downloads","-links","1")")));
  EXPECT_TRUE(
    Asks(run(R"("C:/x/cmake.exe","-P","C:/x/cmake/ScfaLock.cmake","--","C:/x/locks/scfa-lock-0123456789ab")"))
  );
  for (const auto& [name, asks] :
       {std::pair{"scfa-lock-0123456789ab", true}, {"dev", false}, {"scfa-lock-1/dev", false}}) {
    const std::string removed =
      Deed(R"({"args":["REMOVE_RECURSE","C:/x/locks/)" + std::string(name) + R"("],"cmd":"file","file":"x"})");
    EXPECT_TRUE(!removed.empty() && Asks(removed) == asks) << removed;
  }
  // `clean` asks which programs run out of a build folder, on each system in its way.
  EXPECT_TRUE(Asks(run(R"("cmake","-E","env","LC_ALL=en_US.UTF-8","/usr/sbin/lsof","-w")")));
  EXPECT_TRUE(Asks(run(R"("sh","cmake/launch/systems/linux-programs.sh","build/x")")));
  EXPECT_TRUE(
    Asks(run(R"("powershell","-NoProfile","-Command","foreach ($p in Get-CimInstance Win32_Process) { $p.Name }")"))
  );
  for (const std::string end : {"", R"(,"RESULT_VARIABLE","busy","TIMEOUT","0")"}) {
    const std::string lock = Deed(R"({"args":["LOCK","x","GUARD","PROCESS")" + end + R"(],"cmd":"file","file":"x"})");
    EXPECT_TRUE(!lock.empty() && !Asks(lock)) << lock;
  }
  EXPECT_TRUE(Asks(run(R"("sh;tools/release/linux/scfa-launch","--show")")));
  EXPECT_FALSE(Deed(R"({"args":["WRITE","x","y"],"cmd":"file","file":"x"})").empty());
  EXPECT_TRUE(Deed(R"({"args":["STRINGS","x","y"],"cmd":"file","file":"x"})").empty());
}

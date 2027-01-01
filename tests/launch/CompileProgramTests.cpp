// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later

// The program that compiles through ccache on Windows (cmake/ScfaCompile.h), with files, a compiler and a ccache in
// memory: nothing is started and nothing is written. In the simulation an object of other code than its name says is a
// desync with every other player.

#include "Rules.h"
#include "cmake/ScfaCompile.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace
{
  using namespace scfa::compile;

  /**
   * Files, and programs that run in memory: a compiler, whose object is what it read and how it was called, and a
   * ccache, which starts the program under test in the place of the preprocessor and of the compiler.
   */
  class Computer : public System
  {
  public:
    explicit Computer(
      bool windows
    )
      : mWindows(windows)
    {}

    /**
     * Saves a file as an editor does: its times change, also when its text is an old one.
     */
    void Write(
      const std::string& path,
      const std::string& text
    )
    {
      File& file = mFiles[Native(path)];
      file.text = text;
      file.state = {
        {1, {std::hash<std::string>{}(path), 1}}, {static_cast<std::int64_t>(text.size()), ++mClock, 0, 0, 0}
      };
    }

    void Delete(
      const std::string& path
    )
    {
      mFiles.erase(Native(path));
    }

    std::function<void()> whenItCompiles; // before the compiler opens the files
    std::function<void()> whenItCompiled; // after that
    int readStatus = 0;
    int compileStatus = 0;
    std::map<std::string, std::string> cache; // what ccache keeps: the objects by name
    std::string object;                       // of the last compile
    std::string printed;
    int compiles = 0;
    int headers = 0;                  // of these the ones that made a precompiled header
    int readings = 0;                 // how often it printed a text
    std::function<void()> whenItRead; // once
    int skipped = 0;                  // the words that ccache was told to skip

    /**
     * As when its folder is swapped for another one: what stands under the name moves no state of the file.
     */
    void Swap(
      const std::string& path,
      const std::string& text,
      const std::string& folder
    )
    {
      mFiles[Native(path)].text = text;
      changes[Whole(folder)] = ++mClock;
    }

    /**
     * As when a file comes, goes or is written: its folder shows it.
     */
    void Touch(
      const std::string& path
    )
    {
      if (const std::size_t end = path.find_last_of("/\\"); end != std::string::npos) {
        changes[Whole(path.substr(0, end))] = ++mClock;
      }
    }

    /**
     * <path> as clang writes it into a list.
     */
    [[nodiscard]] std::string Native(
      std::string path
    ) const
    {
      if (mWindows) {
        std::ranges::replace(path, '/', '\\');
      }
      return path;
    }

    /**
     * <path>, also one from the build folder on, from the root on: one folder has many names.
     */
    [[nodiscard]] std::string Whole(
      std::string path
    ) const
    {
      std::ranges::replace(path, '\\', '/');
      const bool fromRoot = path.starts_with('/') || path.substr(1).starts_with(":");
      path = std::filesystem::path(fromRoot ? path : checkout + "/build/x/" + path).lexically_normal().generic_string();
      path.erase(path.find_last_not_of("/.") + 1);
      std::ranges::transform(path, path.begin(), [&](char letter) {
        return mWindows && letter >= 'A' && letter <= 'Z' ? static_cast<char>(letter - 'A' + 'a') : letter;
      });
      return path;
    }

    /**
     * As on a volume that has no numbers for its files.
     */
    void HideState(
      const std::string& path
    )
    {
      mFiles[Native(path)].state = {};
    }

    /**
     * As when its folder is moved: the file keeps its state.
     */
    void Move(
      const std::string& from,
      const std::string& to
    )
    {
      mFiles[Native(to)] = mFiles[Native(from)];
      mFiles.erase(Native(from));
    }

    [[nodiscard]] bool IsWindows() const override
    {
      return mWindows;
    }

    FileState StateOf(
      const std::string& path
    ) override
    {
      ++looks[path];
      const auto file = mFiles.find(Native(path));
      return file == mFiles.end() ? FileState{} : file->second.state;
    }

    FileState FolderStateOf(
      const std::string& path
    ) override
    {
      ++looks[path];
      const std::string whole = Whole(path);
      return noLook.contains(whole) || (path == noLookOnce && !std::exchange(noLookOnce, "").empty())
        ? FileState{}
        : FileState{{1, {std::hash<std::string>{}(whole), 2}}, {0, 0, 0, changes[whole], 0}};
    }

    std::string Variable(
      const std::string& name
    ) override
    {
      return variables[name];
    }

    void SetVariable(
      const std::string& name,
      const std::string& value
    ) override
    {
      variables[name] = value;
    }

    std::string Load(
      const std::string& path
    ) override
    {
      const auto file = mFiles.find(Native(path));
      return file == mFiles.end() ? mNotes[path] : file->second.text;
    }

    Words ConfigurationsIn(
      const std::string& folder
    ) override
    {
      Words files;
      for (const auto& [path, file] : mFiles) {
        if (path.starts_with(Native(folder + "/")) && path.ends_with(".cfg")) {
          files.push_back(path);
        }
      }
      return files;
    }

    bool Lock(
      const std::string& path
    ) override
    {
      EXPECT_EQ(compiles, compilesWhenLocked) << "it compiled before it was alone";
      locked.push_back(path);
      Touch(path);
      return !lockFails;
    }

    bool Save(
      const std::string& path,
      const std::string& bytes
    ) override
    {
      mNotes[path] = bytes;
      saved.insert(path);
      Touch(path);
      return true;
    }

    bool Print(
      bool,
      const std::string& text
    ) override
    {
      printed += text;
      return true;
    }

    std::string DigestOf(
      const std::function<void(const Take&)>& feed
    ) override
    {
      std::string all;
      feed([&](std::string_view bytes) {
        all += bytes;
      });
      return digestFails ? "" : std::format("{:016x}{:016x}", std::hash<std::string>{}(all), all.size());
    }

    int Run(
      const Words& command,
      bool messages,
      const Take& take
    ) override
    {
      if (std::ranges::contains(command, "-E")) {
        ++readings;
        std::string text;
        mOpened.clear();
        mAsked.clear();
        EXPECT_FALSE(Has(command, "/Yu") || Has(command, "/Yc") || Has(command, "/Fp"))
          << "the text could come without that of the header";
        if (Has(command, "/FI")) {
          Include(Behind(command, "/FI"), text);
        }
        Include(command.back(), text);
        if (!alsoLists.empty()) {
          mOpened.push_back(alsoLists);
        }
        WriteList(command);
        // In two pieces, so that a line is cut.
        take(std::string_view(text).substr(0, text.size() / 2));
        take(std::string_view(text).substr(text.size() / 2));
        if (const std::function<void()> once = std::exchange(whenItRead, nullptr)) {
          once();
        }
        return readStatus;
      }
      EXPECT_TRUE(messages);
      const auto happens = [](std::function<void()>& what) {
        if (const std::function<void()> once = std::exchange(what, nullptr)) {
          once();
        }
      };
      happens(whenItCompiles);
      const int status = Run(command);
      happens(whenItCompiled);
      std::string shown;
      if (std::ranges::contains(command, "/showIncludes")) {
        for (const std::string& file : mOpened) {
          shown += "Note: including file:  " + file + "\r\n";
        }
      }
      take(shown + (mWindows ? "a warning\r\n" : "a warning\n"));
      return status;
    }

    int Run(
      const Words& command
    ) override
    {
      if (command[0] == "ccache") {
        return Ccache(command);
      }
      ++compiles;
      mOpened.clear();
      mAsked.clear();
      std::string text;
      if (Has(command, "/Yu")) { // the text of the header is that of the day when it was made
        const Made& made = mMade[Behind(command, "/Fp")];
        text = made.text;
        mOpened = made.opened;
      } else if (Has(command, "/FI")) {
        Include(Behind(command, "/FI"), text);
      }
      Include(command.back(), text);
      Touch(Behind(command, "/Fo"));
      if (Has(command, "/Yc")) {
        ++headers;
        mMade[Behind(command, "/Fp")] = {.text = text, .opened = mOpened};
        Write(Behind(command, "/Fp"), text);
        Touch(Behind(command, "/Fp"));
      }
      for (const std::string& file : {alsoOpens, alsoLists}) {
        if (!file.empty()) {
          mOpened.push_back(file);
        }
      }
      object = text;
      const std::string_view kMap = "/clang:-ffile-prefix-map=";
      const std::string map = Behind(command, kMap);
      for (const std::string& word : command) {
        if (!word.contains("clang:-M") && !word.starts_with(kMap)) { // these only ask for a list, or say how to name
                                                                     // files
          object += word + "\n";
        }
      }
      for (const std::string& name : mMade[Behind(command, "/Fp")].opened) { // the debug information
        std::string whole = Native(name);
        if (Has(command, "/Yu") && whole.starts_with("..")) {
          whole = Native(checkout) + R"(\build\x\)" + whole;
          if (!map.empty() && whole.starts_with(map.substr(0, map.size() - 1))) {
            whole.erase(0, map.size() - 1);
          }
        }
        object += "names " + whole + "\n";
      }
      WriteList(command);
      return compileStatus;
    }

    std::string OwnPath() override
    {
      return mWindows ? R"(C:\tree\build\x\scfa-compile.exe)" : "/tree/build/x/scfa-compile";
    }

    std::string checkout = "C:/tree";
    std::map<std::string, std::int64_t> changes; // of the folders by their whole names, and when
    std::set<std::string> noLook;                // the folders that nobody may look at, by their whole names
    std::string noLookOnce;                      // the name under which a look fails once
    std::string notInTheList;                    // a file that the text has and clang does not list
    std::map<std::string, int> looks;            // at the files and folders
    std::string cutsListOnce;                    // what the next list ends with
    std::set<std::string> saved;
    std::map<std::string, std::string> variables;
    bool commandsInFiles = false;  // as ccache does with a long one
    bool textOfAnyLineEnd = false; // the text does not show the line ends of a header, as with clang
    std::string compilerOnly;      // an option that ccache keeps from the preprocessor
    std::string alsoOpens;         // a file that the compiler opens and the text does not have
    std::string alsoLists;         // one that clang lists also for the text, which does not show it
    bool writesNoList = false;
    bool digestFails = false;
    bool lockFails = false;
    Words locked; // what it had for itself
    int compilesWhenLocked = 0;

  private:
    struct File
    {
      std::string text;
      FileState state;
    };

    /**
     * A precompiled header: what clang finds in it, without the files that it only asked for.
     */
    struct Made
    {
      std::string text;
      Words opened;
    };

    [[nodiscard]] static std::string Behind(
      const Words& command,
      std::string_view option
    )
    {
      const auto word = std::ranges::find_if(command, [&](const std::string& one) {
        return one.starts_with(option);
      });
      return word == command.end() ? "" : word->substr(option.size());
    }

    [[nodiscard]] static bool Has(
      const Words& command,
      std::string_view option
    )
    {
      return !Behind(command, option).empty();
    }

    /**
     * What clang writes for -MF: the files that it opened, and those that __has_include found. Those of a precompiled
     * header it names from the drive on, with the build folder in front, and without the ones that it only asked for.
     */
    void WriteList(
      const Words& command
    )
    {
      const std::string_view option = mWindows ? "clang:-MF" : "-MF";
      const auto word = std::ranges::find_if(command, [&](const std::string& one) {
        return mWindows ? one.substr(1).starts_with(option) : one == option;
      });
      if (word == command.end() || writesNoList) {
        return;
      }
      const std::string file = mWindows ? word->substr(1 + option.size()) : word[1];
      std::string list = "object.o:";
      Words none;
      const std::set<std::string> ofHeader(
        mMade[Behind(command, "/Fp")].opened.begin(), mMade[Behind(command, "/Fp")].opened.end()
      );
      for (const Words* const names : {&mOpened, Has(command, "/Yc") ? &none : &mAsked}) {
        for (const std::string& name : *names) { // the next line before a name that is too long for this one
          if (name == notInTheList) {
            continue;
          }
          const bool whole = ofHeader.contains(name) && name.starts_with("..");
          const std::string build = whole ? Native(checkout) + R"(\build\x\)" : "";
          list += mWindows ? " \\\r\n  " + build + Native(name) : " " + name;
        }
      }
      list += mWindows ? "\r\n" : "\n";
      if (const std::string end = std::exchange(cutsListOnce, ""); end.contains(':')) {
        list = end;
      } else if (!end.empty()) {
        list = list.substr(0, list.find("a.cpp")) + end;
      }
      mNotes[file] = list;
    }

    /**
     * Adds the text of <path> and of what it includes: `include b.h` stands for a header, the first one that is there
     * of `first/b.h` and `b.h`, and `asks c.h include d.h` for a __has_include
     * that takes the second when the first is there.
     */
    void Include(
      const std::string& path,
      std::string& text
    )
    {
      mOpened.push_back(path);
      std::string named = path;
      for (std::size_t at = 0; (at = named.find('\\', at)) != std::string::npos; at += 2) {
        named.insert(at, "\\");
      }
      text += "# 1 \"" + named + "\"\n";
      std::istringstream lines(mFiles[Native(path)].text);
      for (std::string line; std::getline(lines, line);) {
        if (textOfAnyLineEnd) {
          std::erase(line, '\r');
        }
        if (line.starts_with("asks ") && mFiles.contains(line.substr(5, 3))) {
          mAsked.push_back((mFiles.contains(Native("first/" + line.substr(5, 3))) ? "first/" : "") + line.substr(5, 3));
          line = line.size() > 8 ? line.substr(9) : "it is there";
        }
        text += line + "\n";
        if (line.starts_with("include ")) {
          const std::string header = line.substr(8);
          Include(mFiles.contains(Native("first/" + header)) ? "first/" + header : header, text);
        }
      }
    }

    /**
     * Starts the program as ccache does.
     */
    int Start(
      const Words& command
    )
    {
      if (!commandsInFiles) {
        return Main(*this, command);
      }
      std::string line;
      for (const std::string& word : command) {
        line += '"' + word + "\" ";
      }
      Save("cmd_args.1", line);
      return Main(*this, {"@cmd_args.1"});
    }

    int Ccache(
      const Words& command
    )
    {
      std::map<std::string, std::string> settings;
      std::size_t at = 1;
      for (; command[at].contains('='); ++at) {
        settings[command[at].substr(0, command[at].find('='))] = command[at].substr(command[at].find('=') + 1);
      }
      EXPECT_EQ(settings["prefix_command"], mWindows ? "scfa-compile.exe --compile" : "scfa-compile --compile");
      EXPECT_EQ(settings["prefix_command_cpp"], mWindows ? "scfa-compile.exe --read" : "scfa-compile --read");
      Words given;
      for (; at < command.size(); ++at) {
        if (command[at] == "--ccache-skip") {
          ++skipped;
          given.push_back(command[++at]);
        } else {
          EXPECT_FALSE(command[at].starts_with("/clang:")) << "ccache refuses " << command[at];
          given.push_back(command[at]);
        }
      }
      // What only the compiler gets, ccache does not give to the preprocessor.
      Words reading{"--read"};
      for (const std::string& word : given) {
        if (!word.starts_with("/Fo") && word != "/showIncludes" && word != "-c" && word != compilerOnly) {
          reading.push_back(word);
        }
      }
      reading.insert(reading.end() - 1, "-E");
      printed.clear();
      if (Start(reading) != 0) {
        return 1;
      }
      const std::string name = printed;
      if (const auto kept = cache.find(name); kept != cache.end()) {
        object = kept->second;
        return 0;
      }
      Words compiling{"--compile"};
      compiling.insert(compiling.end(), given.begin(), given.end());
      if (const int status = Start(compiling); status != 0) {
        return status;
      }
      cache[name] = object;
      return 0;
    }

    bool mWindows;
    std::int64_t mClock = 0;
    std::map<std::string, File> mFiles;
    std::map<std::string, std::string> mNotes;
    std::map<std::string, Made> mMade;
    Words mOpened;
    Words mAsked;
  };

  const char* const kSourceFile = R"(..\..\src\a.cpp)";

  /**
   * How CMake asks clang-cl for the files that a source reads: up to 4.2, and since 4.3.
   */
  const Words kShownList{"/showIncludes"};
  const Words kWrittenList{"-clang:-MD", "-clang:-MTa.obj", "-clang:-MFlist.d"};

  /**
   * The build of <checkout> compiles its src/a.cpp to <object>.
   */
  int Build(
    Computer& computer,
    const Words& options = {},
    const std::string& checkout = "C:/tree",
    const Words& list = kShownList,
    const std::string& object = "a.obj"
  )
  {
    computer.checkout = checkout;
    computer.Save("list.d", ""); // Ninja takes it away when it has read it
    computer.compilesWhenLocked = computer.compiles;
    Words words{checkout, "../..", "ccache", "C:/llvm/bin|C:/cfg", "direct_mode=false", "clang-cl"};
    words.insert(words.end(), list.begin(), list.end());
    words.push_back("-I" + checkout + "/src");
    words.insert(words.end(), options.begin(), options.end());
    words.insert(words.end(), {"/Fo" + object, "-c", checkout + "/src/a.cpp"});
    return Main(computer, words);
  }

  struct Windows final : Computer
  {
    Windows()
      : Computer(true)
    {
      Write(kSourceFile, "int a;\ninclude b.h\n");
      Write("b.h", "int b;\n");
    }
  };

  /**
   * CMake puts the header, its source and its object into one folder, which so changes while the header is made.
   */
  const char* const kHeader = R"(..\..\build\x\one.dir\pch.pch)";

  /**
   * The options with which CMake has clang-cl make a precompiled header, or use it.
   */
  Words HeaderOptions(
    const std::string& checkout,
    bool makes
  )
  {
    const std::string at = checkout + "/build/x/one.dir/pch";
    return {(makes ? "/Yc" : "/Yu") + at + ".hxx", "/Fp" + at + ".pch", "/FI" + at + ".hxx"};
  }

  /**
   * The build of <checkout> makes its precompiled header.
   */
  int MakeHeaderOf(
    Computer& computer,
    const std::string& checkout = "C:/tree",
    const Words& more = {}
  )
  {
    computer.checkout = checkout;
    computer.compilesWhenLocked = computer.compiles;
    Words words{checkout, "../..", "ccache", "C:/llvm/bin|C:/cfg", "direct_mode=false", "clang-cl"};
    words.insert(words.end(), {"-clang:-MD", "-clang:-MTpch.obj", "-clang:-MFpch.d"});
    Words options = HeaderOptions(checkout, true);
    options.insert(options.end(), more.begin(), more.end());
    words.insert(words.end(), options.begin(), options.end());
    words.insert(words.end(), {R"(/Foone.dir\pch.obj)", "-c", "--", checkout + "/build/x/one.dir/pch.cxx"});
    return Main(computer, words);
  }

  /**
   * Compiles src/a.cpp with it.
   */
  int BuildWithHeader(
    Computer& computer,
    const std::string& checkout = "C:/tree",
    const std::string& object = "a.obj"
  )
  {
    return Build(computer, HeaderOptions(checkout, false), checkout, kWrittenList, object);
  }

  struct WindowsWithHeader final : Computer
  {
    WindowsWithHeader()
      : Computer(true)
    {
      Write(kSourceFile, "int a;\n");
      Write(R"(..\..\build\x\one.dir\pch.cxx)", "\n");
      Write(R"(..\..\build\x\one.dir\pch.hxx)", "include p.h\nasks q.h\n");
      Write("p.h", "int p;\n");
      Write("q.h", "int q;\n");
    }
  };

  /**
   * Every case that ScfaCompile.sh is asked has the same answer here: two programs keep one rule.
   */
  TEST(
    CompileProgram,
    KeepsWhatTheScriptKeeps
  )
  {
    std::ifstream file(rules::kSource / "tests/launch/compile-cases.txt");
    int cases = 0;
    for (std::string line; std::getline(file, line); ++cases) {
      Words part;
      std::istringstream parts(line);
      for (std::string one; std::getline(parts, one, '|');) {
        part.push_back(one);
      }
      ASSERT_EQ(part.size(), 6u) << line;
      for (std::string* const text : {&part[1], &part[2]}) {
        *text = std::regex_replace(*text, std::regex(R"(\\n)"), "\n"); // as compile.sh reads it
      }
      for (const Words& list : {kShownList, kWrittenList, Words{"-MD", "-MF", "list.d"}}) {
        const bool windows = list[0] != "-MD";
        Computer computer(windows);
        computer.Write("a.cpp", part[1] + "\n");
        computer.variables["SCFA_COMPILE_TEXT"] = "note";
        computer.variables["SCFA_COMPILE_CHECKOUT"] = "../..";
        Words options = list;
        const Words rest = windows ? Words{"/Foa.obj", "-c", "a.cpp"} : Words{"-o", "a.o", "-c", "a.cpp"};
        options.insert(options.end(), rest.begin(), rest.end());
        computer.readStatus = std::stoi(part[3]);
        computer.compileStatus = std::stoi(part[4]);
        Note note;
        note.given = {"clang", "a.cpp"};
        ASSERT_TRUE(Save(computer, note));
        const bool read = Main(computer, {"--read", "clang", "-E", "a.cpp"}) == 0;
        if (part[1] != part[2]) {
          computer.Write("a.cpp", part[2] + "\n");
        }
        Words compile{"--compile", "clang"};
        compile.insert(compile.end(), options.begin(), options.end());
        const bool kept = read && Main(computer, compile) == 0;
        EXPECT_EQ(kept ? "kept" : "not kept", part[5]) << part[0] << ", " << list[0];
      }
    }
    EXPECT_GE(cases, 9);
  }

  TEST(
    CompileProgram,
    TakesAnObjectFromTheCache
  )
  {
    Windows computer;
    ASSERT_EQ(Build(computer), 0);
    const std::string first = computer.object;
    ASSERT_EQ(Build(computer), 0);
    EXPECT_EQ(computer.compiles, 1);
    EXPECT_EQ(computer.object, first);
  }

  /**
   * The object holds a digest of each file as it is on the drive, and clang gives the text the line ends of the source.
   * https://github.com/Draiget/scfa-re/issues/1025
   */
  TEST(
    CompileProgram,
    TheEndsOfTheLinesCount
  )
  {
    EXPECT_EQ(LineEnds("a\nb\n"), "n");
    EXPECT_EQ(LineEnds("a\r\nb\r\n"), "r");
    EXPECT_EQ(LineEnds("a\r\nb\n"), "a\r\nb\n");
    EXPECT_EQ(LineEnds("a\nb"), "en");
    EXPECT_EQ(
      LineEnds(
        "\xEF\xBB\xBF"
        "a\n"
      ),
      "bn"
    );
    Windows computer;
    computer.textOfAnyLineEnd = true;
    ASSERT_EQ(Build(computer), 0);
    computer.Write("b.h", "int b;\r\n");
    ASSERT_EQ(Build(computer), 0);
    EXPECT_EQ(computer.compiles, 2);
    computer.Write("b.h", "int b;\n");
    ASSERT_EQ(Build(computer), 0);
    EXPECT_EQ(computer.compiles, 2);
  }

  /**
   * clang takes options from its configuration files that no command shows, and nobody configures when one changes.
   * https://github.com/Draiget/scfa-re/issues/1030
   */
  TEST(
    CompileProgram,
    TheConfigurationFilesCount
  )
  {
    Windows computer;
    const auto compiles = [&](const Words& options = {}) {
      EXPECT_EQ(Build(computer, options), 0);
      return computer.compiles;
    };
    EXPECT_EQ(compiles(), 1);
    computer.Write("C:/cfg/clang-cl.cfg", "-fwrapv");
    EXPECT_EQ(compiles(), 2) << "one that comes";
    EXPECT_EQ(compiles(), 2);
    computer.Write("C:/cfg/clang-cl.cfg", "-g");
    EXPECT_EQ(compiles(), 3) << "one that changes";
    computer.whenItCompiles = [&] {
      computer.Write("C:/cfg/clang-cl.cfg", "-O0");
    };
    computer.Write("C:/cfg/clang-cl.cfg", "-O1");
    EXPECT_EQ(compiles(), 5) << "one that changes during the compile: the compiler runs again without the cache";
    computer.Write("C:/cfg/clang-cl.cfg", "@more.cfg");
    EXPECT_EQ(compiles(), 6);
    EXPECT_EQ(compiles(), 7) << "one that leads to a file that nobody counts";
    computer.Delete("C:/cfg/clang-cl.cfg");
    EXPECT_EQ(compiles(), 7) << "the first object again";
    EXPECT_EQ(compiles({"--config-user-dir=C:/mine"}), 8);
    computer.Write("C:/mine/clang-cl.cfg", "-g");
    EXPECT_EQ(compiles({"--config-user-dir=C:/mine"}), 9) << "in a folder that the command names";
    EXPECT_EQ(compiles({"--config=C:/other.cfg"}), 10);
    EXPECT_EQ(compiles({"--config=C:/other.cfg"}), 11) << "a file that the command names";
  }

  /**
   * An editor starts a build beside that of a command: both write to the same object, and ccache takes it from the
   * folder. https://github.com/Draiget/scfa-re/issues/1026
   */
  TEST(
    CompileProgram,
    OneAtATimeWritesAnObject
  )
  {
    Windows computer;
    ASSERT_EQ(Build(computer), 0);
    EXPECT_EQ(computer.locked, Words{"a.obj.lock"});
    computer.lockFails = true;
    ASSERT_EQ(Build(computer), 0);
    ASSERT_EQ(Build(computer), 0);
    EXPECT_EQ(computer.compiles, 3) << "it uses the cache though another build may write to the object";
  }

  /**
   * A form of the list that the program does not know sends every source past the cache, and nothing says so.
   * https://github.com/Draiget/scfa-re/issues/1080
   */
  TEST(
    CompileProgram,
    KnowsTheListOfEachCMake
  )
  {
    for (const Words& list : {kShownList, kWrittenList}) {
      Windows computer;
      ASSERT_EQ(Build(computer, {}, "C:/tree", list), 0);
      ASSERT_EQ(Build(computer, {}, "C:/tree", list), 0);
      EXPECT_EQ(computer.cache.size(), 1u) << list[0];
      EXPECT_EQ(computer.compiles, 1) << list[0];
      if (list == kWrittenList) { // Ninja reads it after a hit too
        EXPECT_EQ(computer.Load("list.d"), "object.o: \\\r\n  " + std::string(kSourceFile) + " \\\r\n  b.h\r\n");
      }
      // The compiler reads another file than the digest has: the list tells it.
      computer.Write("b.h", "int c;\n");
      computer.whenItCompiles = [&] {
        computer.Write("first/b.h", "int d;\n");
      };
      ASSERT_EQ(Build(computer, {}, "C:/tree", list), 0);
      EXPECT_EQ(computer.cache.size(), 1u) << list[0];
    }
  }

  /**
   * Which list the compiler writes has to be certain, and it has to be of this very compile.
   */
  TEST(
    CompileProgram,
    KeepsNothingWithoutOneCertainList
  )
  {
    for (const Words& list : std::vector<Words>{
           {"-clang:-MFold.d", "-clang:-MD", "-clang:-MFlist.d"},
           {"-clang:-MFlist.d"},
           {"-clang:-MD"},
           {"-clang:-MD", "-clang:-MF", "list.d"},
           {"-clang:-MMD", "-clang:-MFlist.d"},
           {"-clang:-MD", "-clang:-MMD", "-clang:-MFlist.d"},
           {"/showIncludes", "-clang:-MFlist.d"},
           {"-clang:-MD", "-clang:-MF-"}, // the standard output, and no file of this name is to be emptied
           {"-O2"},
         }) {
      Windows computer;
      ASSERT_EQ(Build(computer, {}, "C:/tree", list), 0);
      EXPECT_TRUE(computer.cache.empty()) << list[0] << " and " << list.size() - 1 << " more";
      EXPECT_FALSE(computer.saved.contains("-"));
    }
    for (const Words& list : {kShownList, kWrittenList}) {
      Windows computer;
      ASSERT_EQ(Build(computer, {}, "C:/tree", list), 0);
      computer.cache.clear();
      computer.writesNoList = true; // the one of the last compile is still there
      ASSERT_EQ(Build(computer, {}, "C:/tree", list), 0);
      EXPECT_TRUE(computer.cache.empty()) << list[0];
    }
  }

  /**
   * https://github.com/Draiget/scfa-re/issues/1005: with a precompiled header a source compiles in half the time.
   */
  TEST(
    CompileProgram,
    KeepsASourceWithAPrecompiledHeader
  )
  {
    WindowsWithHeader computer;
    ASSERT_EQ(MakeHeaderOf(computer), 0);
    EXPECT_EQ(computer.headers, 1);
    EXPECT_TRUE(computer.cache.empty()) << "the header itself is too large to keep";
    ASSERT_EQ(BuildWithHeader(computer), 0);
    EXPECT_EQ(computer.cache.size(), 1u);
    const std::string first = computer.object;
    ASSERT_EQ(BuildWithHeader(computer), 0);
    EXPECT_EQ(computer.compiles, 2) << "the header and the source";
    // Another build folder makes its own header, and finds the object.
    ASSERT_EQ(MakeHeaderOf(computer, "D:/other"), 0);
    ASSERT_EQ(BuildWithHeader(computer, "D:/other"), 0);
    EXPECT_EQ(computer.compiles, 3);
    EXPECT_EQ(computer.object, first);
    // Neither object names a folder of its checkout: a debugger would open the files of the other one.
    EXPECT_FALSE(first.contains(R"(C:\tree)")) << first;
    computer.cache.clear();
    ASSERT_EQ(BuildWithHeader(computer, "D:/other"), 0);
    EXPECT_EQ(computer.compiles, 4);
    EXPECT_EQ(computer.object, first);
    computer.cache.clear();
    ASSERT_EQ(MakeHeaderOf(computer), 0);
    ASSERT_EQ(BuildWithHeader(computer), 0);
    // One with other options has another object, which only its command shows.
    ASSERT_EQ(MakeHeaderOf(computer, "C:/tree", {"/O1"}), 0);
    ASSERT_EQ(BuildWithHeader(computer), 0);
    EXPECT_EQ(computer.cache.size(), 2u);
    // A header of another text gives another object.
    computer.Write("p.h", "int r;\n");
    ASSERT_EQ(MakeHeaderOf(computer), 0);
    ASSERT_EQ(BuildWithHeader(computer), 0);
    EXPECT_EQ(computer.cache.size(), 3u);
    EXPECT_TRUE(computer.object.contains("int r;"));
  }

  /**
   * The object has the text of the header as it was made, and its name that of the files as they are now.
   */
  TEST(
    CompileProgram,
    KeepsNothingWithAHeaderOfOtherFiles
  )
  {
    using Change = std::function<void(Computer&)>;
    const std::string note = std::string(kHeader) + ".text";
    const std::vector<std::pair<const char*, Change>> changes{
      {"a file of it changed",
       [](Computer& computer) {
      computer.Write("p.h", "int r;\n");
    }},
      {"one changed and kept its times",
       [](Computer& computer) {
      computer.Swap("p.h", "int r;\n", "C:/elsewhere");
    }},
      {"another file hides one of it",
       [](Computer& computer) {
      computer.Write("first/p.h", "int p;\n");
    }},
      {"one that it asked for is gone",
       [](Computer& computer) {
      computer.Delete("q.h");
    }},
      {"it was made again by somebody else",
       [](Computer& computer) {
      computer.Write(kHeader, "int p;\n");
    }},
      {"it is gone",
       [](Computer& computer) {
      computer.Delete(kHeader);
    }},
      {"nobody noted what it was made of",
       [&](Computer& computer) {
      computer.Save(note, "");
    }},
      {"the note is not whole", [&](Computer& computer) {
      computer.Save(note, computer.Load(note).substr(0, computer.Load(note).size() - 9));
    }},
    };
    for (const auto& [what, change] : changes) {
      WindowsWithHeader computer;
      ASSERT_EQ(MakeHeaderOf(computer), 0);
      change(computer);
      ASSERT_EQ(BuildWithHeader(computer), 0) << what;
      EXPECT_TRUE(computer.cache.empty()) << what;
      EXPECT_EQ(computer.compiles - computer.headers, 1) << what << ": it was compiled more than once";
    }
    // A new file that it asks for: it was not there when it was made.
    {
      WindowsWithHeader computer;
      computer.Delete("q.h");
      ASSERT_EQ(MakeHeaderOf(computer), 0);
      computer.Write("q.h", "int q;\n");
      ASSERT_EQ(BuildWithHeader(computer), 0);
      EXPECT_TRUE(computer.cache.empty());
    }
    // Made again with other options after the reading, which has named the object.
    {
      WindowsWithHeader computer;
      ASSERT_EQ(MakeHeaderOf(computer), 0);
      computer.whenItRead = [&] {
        const auto variables = computer.variables; // each compile has its own
        MakeHeaderOf(computer, "C:/tree", {"/O1"});
        computer.variables = variables;
      };
      ASSERT_EQ(BuildWithHeader(computer), 0);
      EXPECT_EQ(computer.headers, 2);
      EXPECT_TRUE(computer.cache.empty());
    }
    // Without a note nobody reads the text for nothing.
    WindowsWithHeader computer;
    ASSERT_EQ(MakeHeaderOf(computer), 0);
    computer.Save(note, "");
    computer.readings = 0;
    ASSERT_EQ(BuildWithHeader(computer), 0);
    EXPECT_EQ(computer.readings, 0);
  }

  /**
   * The header's source stands above the objects, where Ninja makes a folder for the next ones while others compile.
   * Nobody can put another folder in the place of one that holds an open file, so the time of these says nothing.
   */
  TEST(
    CompileProgram,
    KeepsASourceWhileOthersOfItsFolderAreMade
  )
  {
    for (const auto& [object, isBelow] : {std::pair{R"(one.dir\deep\a.obj)", true}, {R"(two.dir\a.obj)", false}}) {
      WindowsWithHeader computer;
      ASSERT_EQ(MakeHeaderOf(computer), 0);
      computer.whenItCompiles = [&] {
        computer.Touch(R"(..\..\build\x\one.dir\next)");
      };
      ASSERT_EQ(BuildWithHeader(computer, "C:/tree", object), 0);
      EXPECT_EQ(computer.cache.size(), isBelow ? 1u : 0u) << object;
    }
    // Those of the sources have nothing that holds them.
    WindowsWithHeader computer;
    ASSERT_EQ(MakeHeaderOf(computer), 0);
    computer.whenItCompiles = [&] {
      computer.Touch(R"(..\..\src\next)");
    };
    ASSERT_EQ(BuildWithHeader(computer, "C:/tree", R"(one.dir\deep\a.obj)"), 0);
    EXPECT_TRUE(computer.cache.empty());
  }

  /**
   * Between the look at the header and the end of the compile.
   */
  TEST(
    CompileProgram,
    KeepsNothingWhenTheHeaderChangedForAMoment
  )
  {
    using Change = std::function<void(Computer&)>;
    const std::vector<std::pair<const char*, Change>> changes{
      {"the header",
       [](Computer& computer) {
      computer.Write(kHeader, computer.Load(kHeader));
    }},
      {"a file of it",
       [](Computer& computer) {
      computer.Write("p.h", computer.Load("p.h"));
    }},
      {"a file of it, with its times", [](Computer& computer) {
      computer.Swap("p.h", "int r;\n", "C:/elsewhere");
    }},
    };
    for (const auto& [what, change] : changes) {
      for (const bool before : {true, false}) {
        WindowsWithHeader computer;
        ASSERT_EQ(MakeHeaderOf(computer), 0);
        (before ? computer.whenItCompiles : computer.whenItCompiled) = [&] {
          change(computer);
        };
        ASSERT_EQ(BuildWithHeader(computer), 0);
        EXPECT_TRUE(computer.cache.empty()) << what << (before ? ", before" : ", after");
      }
    }
  }

  /**
   * What changes while the header is made leaves it without a note, and its sources go past the cache.
   */
  TEST(
    CompileProgram,
    NotesNoHeaderWhoseFilesChanged
  )
  {
    using Change = std::function<void(Computer&)>;
    const std::vector<std::pair<const char*, Change>> changes{
      {"saved",
       [](Computer& computer) {
      computer.Write("p.h", "int r;\n");
    }},
      {"saved with the old text",
       [](Computer& computer) {
      computer.Write("p.h", computer.Load("p.h"));
    }},
      {"changed with its times",
       [](Computer& computer) {
      computer.Swap("p.h", "int r;\n", "C:/elsewhere");
    }},
      {"one that it asks for is gone",
       [](Computer& computer) {
      computer.Delete("q.h");
    }},
      {"a file with options comes", [](Computer& computer) {
      computer.Write("C:/cfg/clang-cl.cfg", "-g\n");
    }},
    };
    for (const auto& [what, change] : changes) {
      for (const bool before : {true, false}) {
        WindowsWithHeader computer;
        (before ? computer.whenItCompiles : computer.whenItCompiled) = [&] {
          change(computer);
        };
        ASSERT_EQ(MakeHeaderOf(computer), 0);
        EXPECT_FALSE(LoadHeader(computer, kHeader)) << what << (before ? ", before" : ", after");
        EXPECT_TRUE(computer.printed.contains("compiled without the cache")) << what;
      }
    }
    for (const auto& [what, text] : std::vector<std::pair<const char*, const char*>>{
           {"the time of the compile", "int p = sizeof(__TIME__);\n"},
           {"a file for the assembler", "asm(\".incbin x\");\n"},
         }) {
      WindowsWithHeader computer;
      computer.Write("p.h", text);
      ASSERT_EQ(MakeHeaderOf(computer), 0);
      EXPECT_FALSE(LoadHeader(computer, kHeader)) << what;
      ASSERT_EQ(BuildWithHeader(computer), 0);
      EXPECT_TRUE(computer.cache.empty()) << what;
    }
    {
      WindowsWithHeader computer;
      computer.alsoOpens = "x.h"; // as a file that the text does not name
      ASSERT_EQ(MakeHeaderOf(computer), 0);
      EXPECT_FALSE(LoadHeader(computer, kHeader));
    }
    { // the compiler did not open one that the text has
      WindowsWithHeader computer;
      computer.whenItCompiles = [&] {
        computer.notInTheList = "p.h";
      };
      computer.whenItCompiled = [&] {
        computer.notInTheList = "";
      };
      ASSERT_EQ(MakeHeaderOf(computer), 0);
      EXPECT_FALSE(LoadHeader(computer, kHeader));
    }
    // The compiler says itself what is wrong, and an old note does not stay.
    WindowsWithHeader computer;
    ASSERT_EQ(MakeHeaderOf(computer), 0);
    ASSERT_TRUE(LoadHeader(computer, kHeader));
    computer.compileStatus = 1;
    EXPECT_NE(MakeHeaderOf(computer), 0);
    EXPECT_FALSE(LoadHeader(computer, kHeader));
  }

  /**
   * "embed" in a comment behind a directive is no #embed: two sources of the game were never kept for it.
   */
  TEST(
    CompileProgram,
    OnlyTheWordEmbedNamesAFile
  )
  {
    EXPECT_TRUE(HidesSomething("#embed \"a.bin\""));
    EXPECT_TRUE(HidesSomething("  # /**/ embed <a.bin>"));
    EXPECT_TRUE(HidesSomething("#if __has_embed(\"a.bin\")"));
    EXPECT_FALSE(HidesSomething("#define FONT 1 // the embedded font"));
    EXPECT_FALSE(HidesSomething("#include \"ui/EmbeddedImage.h\" // not_embed"));
    EXPECT_FALSE(HidesSomething("#include \"embedded.h\""));
  }

  /**
   * __has_include names a file that the text does not have. clang writes it into its list when it is there.
   */
  TEST(
    CompileProgram,
    KeepsASourceThatAsksForAFile
  )
  {
    for (const Words& list : {kShownList, kWrittenList}) {
      Windows computer;
      computer.Write(kSourceFile, "asks c.h\n");
      computer.Write("c.h", "int c;\n");
      ASSERT_EQ(Build(computer, {}, "C:/tree", list), 0);
      ASSERT_EQ(Build(computer, {}, "C:/tree", list), 0);
      EXPECT_EQ(computer.cache.size(), 1u) << list[0];
      EXPECT_EQ(computer.compiles, 1) << list[0];
    }
  }

  /**
   * The text is the same before and after, and the compiler had another answer. A moved folder takes its files with it
   * and leaves their times as they are.
   */
  TEST(
    CompileProgram,
    KeepsNothingWhenAnAnswerChangedForAMoment
  )
  {
    struct Case
    {
      const char* name;
      const char* source;
      bool isThere;
      std::function<void(Computer&)> before; // the compiler opens its files
      std::function<void(Computer&)> after;
    };
    const auto save = [](Computer& computer) {
      computer.Write("d.h", "int d;\n");
    };
    const auto remove = [](Computer& computer) {
      computer.Delete("d.h");
    };
    const auto moveAway = [](Computer& computer) {
      computer.Move("d.h", "away/d.h");
    };
    const auto moveBack = [](Computer& computer) {
      computer.Move("away/d.h", "d.h");
    };
    for (const Case& one :
         {Case{"deleted and saved again, and another file taken for it", "asks d.h include b.h\n", true, remove, save},
          {"deleted and saved again", "asks d.h\n", true, remove, save},
          {"its folder moved away and back", "asks d.h\n", true, moveAway, moveBack},
          {"there for a moment", "asks d.h\n", false, save, remove},
          {"there for a moment, and another file with it", "asks d.h include b.h\n", false, save, remove},
          {"another one is found first from the last reading on",
           "asks d.h\n",
           true,
           [](Computer&) {},
           [](Computer& computer) {
      computer.Write("first/d.h", "int first;\n");
    }},
          {"there from the compile on", "asks d.h\n", false, save, [](Computer&) {}}}) {
      for (const Words& list : {kShownList, kWrittenList}) {
        Windows computer;
        computer.Write(kSourceFile, one.source);
        if (one.isThere) {
          save(computer);
        }
        computer.whenItCompiles = [&] {
          one.before(computer);
        };
        computer.whenItCompiled = [&] {
          one.after(computer);
        };
        ASSERT_EQ(Build(computer, {}, "C:/tree", list), 0);
        EXPECT_TRUE(computer.cache.empty()) << one.name << ", " << list[0];
      }
    }
  }

  /**
   * A folder of the checkout stands in the place of another one while the compiler runs. The file under the name is
   * then another one, and the first one is back as it was; the folder that was moved is not.
   */
  TEST(
    CompileProgram,
    KeepsNothingWhenAFolderWasSwapped
  )
  {
    struct Case
    {
      const char* header; // as the source names it
      const char* folder; // of it, or above it
    };
    for (const Case& one :
         {Case{R"(..\..\src\inc\b.h)", R"(..\..\src\inc)"},
          {R"(..\..\src\inc\b.h)", R"(..\..\src)"},
          {R"(..\..\src\other\..\inc\b.h)", R"(..\..\src\inc)"},
          {R"(C:\tree\inc\b.h)", R"(..\..\inc)"},
          {"c:/TREE/../tree/inc/b.h", R"(..\..\inc)"},
          {R"(..\..\build\x\generated\faf\b.h)", "generated"},
          {R"(generated\faf\b.h)", R"(generated\faf)"},
          {R"(C:\tree\build\x\generated\faf\b.h)", R"(generated\faf)"}}) {
      for (const Words& list : {kShownList, kWrittenList}) {
        Windows computer;
        computer.Write(kSourceFile, "include " + std::string(one.header) + "\n");
        computer.Write(one.header, "int b;\n");
        computer.whenItCompiles = [&] {
          computer.Swap(one.header, "int other;\n", one.folder);
        };
        computer.whenItCompiled = [&] {
          computer.Swap(one.header, "int b;\n", one.folder);
        };
        ASSERT_EQ(Build(computer, {}, "C:/tree", list), 0);
        EXPECT_TRUE(computer.cache.empty()) << one.header << ", " << list[0];
        ASSERT_EQ(Build(computer, {}, "C:/tree", list), 0);
        EXPECT_EQ(computer.cache.size(), 1u) << one.header << ", " << list[0];
      }
    }
  }

  /**
   * What the system changes in its own folders, and the build beside its headers, takes no object out of the cache.
   */
  TEST(
    CompileProgram,
    KeepsASourceWhenAFolderOfNoHeaderOfItsChanged
  )
  {
    for (const char* const folder : {R"(C:\sdk)", R"(C:\sdk\include)", ".", R"(..\..)", R"(..\..\tests)", "objects"}) {
      Windows computer;
      computer.Write(kSourceFile, "include C:\\sdk\\include\\s.h\ninclude ..\\..\\build\\x\\generated\\g.h\n");
      computer.Write(R"(..\..\build\x\generated\g.h)", "int g;\n");
      computer.Write(R"(C:\sdk\include\s.h)", "int s;\n");
      computer.whenItCompiles = [&] {
        computer.Swap("unused.h", "", folder);
      };
      ASSERT_EQ(Build(computer), 0);
      EXPECT_EQ(computer.cache.size(), 1u) << folder;
    }
  }

  /**
   * Two looks that fail are equal, and so are two folders that nobody could look at.
   */
  TEST(
    CompileProgram,
    KeepsNothingWhenAFolderCannotBeLookedAt
  )
  {
    for (const Words& folders :
         {Words{"."},
          {R"(..\..)"},
          {R"(..\..\src\inc)"},
          {R"(..\..\src)"},
          {".", R"(..\..\src\inc)"},
          {".", R"(..\..)", R"(..\..\src)", R"(..\..\src\inc)"}}) {
      Windows computer;
      computer.Write(kSourceFile, "include ..\\..\\src\\inc\\b.h\n");
      computer.Write(R"(..\..\src\inc\b.h)", "int b;\n");
      for (const std::string& folder : folders) {
        computer.noLook.insert(computer.Whole(folder));
      }
      ASSERT_EQ(Build(computer), 0);
      EXPECT_TRUE(computer.cache.empty()) << folders.back();
      computer.noLook.clear();
      ASSERT_EQ(Build(computer), 0);
      EXPECT_EQ(computer.cache.size(), 1u) << folders.back();
    }
  }

  TEST(
    CompileProgram,
    KeepsNothingWhenTheLookAtTheCheckoutFailedOnce
  )
  {
    const std::string header = R"(C:\tree\inc\b.h)";
    Windows computer;
    computer.Write(kSourceFile, "include " + header + "\n");
    computer.Write(header, "int b;\n");
    computer.noLookOnce = "../..";
    ASSERT_EQ(Build(computer), 0);
    EXPECT_TRUE(computer.noLookOnce.empty());
    EXPECT_TRUE(computer.cache.empty());
  }

  /**
   * The text says which files it has, also when a list lacks one of them.
   */
  TEST(
    CompileProgram,
    KeepsNothingWhenAFileOfTheTextAloneWasChanged
  )
  {
    Windows computer;
    computer.notInTheList = "b.h";
    computer.whenItCompiles = [&] {
      computer.Write("b.h", "int other;\n");
    };
    computer.whenItCompiled = [&] {
      computer.Write("b.h", "int b;\n");
    };
    ASSERT_EQ(Build(computer), 0);
    EXPECT_TRUE(computer.cache.empty());
    ASSERT_EQ(Build(computer), 0);
    EXPECT_EQ(computer.cache.size(), 1u);
  }

  /**
   * The build gives a source that it made itself with other strokes than clang lists it.
   */
  TEST(
    CompileProgram,
    KeepsASourceOfTheBuildFolder
  )
  {
    Computer computer(true);
    computer.Write("generated/y.cpp", "int y;\n");
    for (int build = 0; build < 2; ++build) {
      Words words{"C:/tree", "../..", "ccache", "", "direct_mode=false", "clang-cl"};
      words.insert(words.end(), kWrittenList.begin(), kWrittenList.end());
      words.insert(words.end(), {"/Foa.obj", "-c", "generated/y.cpp"});
      computer.compilesWhenLocked = computer.compiles;
      ASSERT_EQ(Main(computer, words), 0);
      EXPECT_EQ(computer.cache.size(), 1u);
      EXPECT_EQ(computer.compiles, 1);
    }
  }

  /**
   * Ninja would build with a list that names some of the files only, and miss a change of the others.
   */
  TEST(
    CompileProgram,
    TakesNothingWithAListThatWasCut
  )
  {
    for (const char* const end : {"a.obj:", "a.cpp", "a.cpp \\\r\n", "a.cpp \\\r\n  b", "a.obj: other.cpp\r\n"}) {
      Windows computer;
      ASSERT_EQ(Build(computer, {}, "C:/tree", kWrittenList), 0);
      ASSERT_EQ(computer.cache.size(), 1u);
      const std::string whole = computer.Load("list.d");
      const int compiles = computer.compiles;
      computer.cutsListOnce = end;
      ASSERT_EQ(Build(computer, {}, "C:/tree", kWrittenList), 0);
      EXPECT_EQ(computer.compiles, compiles + 1) << end;
      EXPECT_EQ(computer.Load("list.d"), whole) << end;
      ASSERT_EQ(Build(computer, {}, "C:/tree", kWrittenList), 0);
      EXPECT_EQ(computer.compiles, compiles + 1) << end; // from the cache again
    }
  }

  /**
   * A source has a thousand headers, and each look opens one.
   */
  TEST(
    CompileProgram,
    LooksAtEachFileOnceBeforeAndOnceAfterTheCompile
  )
  {
    Windows computer;
    computer.Write(R"(..\..\src\inc\b.h)", "int b;\n");
    computer.Write(R"(..\..\src\inc\c.h)", "int c;\n");
    // clang's text names a file as the options and the source do, and its list with strokes of one kind.
    computer.Write(kSourceFile, "include ..\\..\\src/inc/b.h\ninclude ..\\..\\src\\inc\\c.h\n");
    ASSERT_EQ(Build(computer), 0);
    ASSERT_EQ(computer.cache.size(), 1u);
    EXPECT_FALSE(computer.looks.contains("..\\..\\src/inc/b.h"));
    for (const char* const path :
         {R"(..\..\src\inc\b.h)", R"(..\..\src\inc\c.h)", R"(..\..\src\inc)", R"(..\..\src)"}) {
      EXPECT_EQ(computer.looks[path], 2) << path;
    }
  }

  /**
   * Without a state nobody can tell that a file was another one for a moment.
   */
  TEST(
    CompileProgram,
    KeepsNothingOfAFileWithoutAState
  )
  {
    for (const Words& list : {kShownList, kWrittenList}) {
      Windows computer;
      computer.HideState("b.h");
      ASSERT_EQ(Build(computer, {}, "C:/tree", list), 0);
      EXPECT_TRUE(computer.cache.empty()) << list[0];
    }
  }

  /**
   * An input that no text shows, as a module or a precompiled header is.
   */
  TEST(
    CompileProgram,
    KeepsNothingOfAFileThatOnlyTheCompilerOpens
  )
  {
    for (const Words& list : {kShownList, kWrittenList}) {
      Windows computer;
      computer.Write("module.pcm", "int m;\n");
      computer.alsoOpens = "module.pcm";
      ASSERT_EQ(Build(computer, {}, "C:/tree", list), 0);
      EXPECT_TRUE(computer.cache.empty()) << list[0];
      // What a sanitizer leaves alone is in such a file. ccache counts it by its option, before the compile.
      computer.alsoOpens = "";
      computer.alsoLists = "ignored.txt";
      computer.Write("ignored.txt", "src:a.cpp\n");
      computer.whenItCompiles = [&] {
        computer.Write("ignored.txt", "\n");
      };
      ASSERT_EQ(Build(computer, {}, "C:/tree", list), 0);
      EXPECT_TRUE(computer.cache.empty()) << list[0];
      ASSERT_EQ(Build(computer, {}, "C:/tree", list), 0);
      EXPECT_EQ(computer.cache.size(), 1u) << list[0];
    }
  }

  /**
   * ccache does not look at an option behind --ccache-skip and leaves out definitions, so the digest has to have them.
   */
  TEST(
    CompileProgram,
    EveryWordAndEveryByteCounts
  )
  {
    Windows computer;
    const Words before{"/clang:-ffp-contract=off", "-DA=1", "/O2"};
    ASSERT_EQ(Build(computer, before), 0);
    EXPECT_EQ(computer.skipped, 1);
    int compiles = 1;
    for (const Words& other :
         {Words{"/clang:-ffp-contract=fast", "-DA=1", "/O2"},
          Words{"/clang:-ffp-contract=off", "-DA=2", "/O2"},
          Words{"/clang:-ffp-contract=off", "-DA=1", "/O1"},
          Words{"-DA=1", "/O2"}}) {
      ASSERT_EQ(Build(computer, other), 0);
      EXPECT_EQ(computer.compiles, ++compiles)
        << "the object of other options was taken for " << other[0] << " " << other[1];
    }
    for (const char* const text : {"int b; // said otherwise\n", "\nint b;\n"}) {
      computer.Write("b.h", text);
      ASSERT_EQ(Build(computer, before), 0);
      EXPECT_EQ(computer.compiles, ++compiles)
        << "the debug information has the checksum and the lines of the old header";
    }
    computer.Write("first/b.h", "int c;\n"); // it now hides the other one
    ASSERT_EQ(Build(computer, before), 0);
    EXPECT_EQ(computer.compiles, ++compiles);
  }

  /**
   * ccache gives such an option to the compiler alone, so the reading of the files does not have it.
   */
  TEST(
    CompileProgram,
    AnOptionThatOnlyTheCompilerGetsCounts
  )
  {
    Windows computer;
    ASSERT_EQ(Build(computer), 0);
    computer.compilerOnly = "/Zc:planted";
    ASSERT_EQ(Build(computer, {"/Zc:planted"}), 0);
    EXPECT_EQ(computer.compiles, 2);
  }

  /**
   * Both cases have the old text again at the second reading, as after `git stash` and `git stash pop`.
   */
  TEST(
    CompileProgram,
    KeepsNothingWhenAFileChangedForAMoment
  )
  {
    Windows saved;
    saved.whenItCompiles = [&] {
      saved.Write("b.h", "int other;\n");
    };
    saved.whenItCompiled = [&] {
      saved.Write("b.h", "int b;\n");
    };
    ASSERT_EQ(Build(saved), 0);
    EXPECT_TRUE(saved.cache.empty());

    Windows hidden;
    hidden.whenItCompiles = [&] {
      hidden.Write("first/b.h", "int other;\n");
    };
    hidden.whenItCompiled = [&] {
      hidden.Delete("first/b.h");
    };
    ASSERT_EQ(Build(hidden), 0);
    EXPECT_TRUE(hidden.cache.empty());

    for (const Computer* const computer : {&saved, &hidden}) {
      EXPECT_TRUE(computer->object.contains("int b;"))
        << "the compiler has to run once more, on the files as they are now";
    }
  }

  TEST(
    CompileProgram,
    AnotherCheckoutFindsTheObject
  )
  {
    Windows computer;
    ASSERT_EQ(Build(computer), 0);
    ASSERT_EQ(Build(computer, {}, "D:/another one/tree"), 0);
    EXPECT_EQ(computer.compiles, 1);
    EXPECT_FALSE(computer.object.contains("tree")) << computer.object;
  }

  /**
   * The profile finds a function by the path that clang-cl got for its source, so a compile past the cache needs the
   * same one.
   */
  TEST(
    CompileProgram,
    CompilesWithoutTheCacheInTheSameWay
  )
  {
    Windows cached;
    ASSERT_EQ(Build(cached), 0);
    for (const char* const variable :
         {"CCACHE_DISABLE", "CL", "_CL_", "CCC_OVERRIDE_OPTIONS", "CLANG_NO_DEFAULT_CONFIG"}) {
      Windows without;
      without.variables[variable] = "1";
      ASSERT_EQ(Build(without), 0);
      EXPECT_TRUE(without.cache.empty()) << variable;
      EXPECT_EQ(without.object, cached.object) << variable;
    }
    Windows broken;
    broken.digestFails = true;
    ASSERT_EQ(Build(broken), 0);
    EXPECT_TRUE(broken.cache.empty());
    EXPECT_EQ(broken.object, cached.object);
  }

  TEST(
    CompileProgram,
    KeepsNothingThatDependsOnAFileThatNobodyReads
  )
  {
    Windows computer;
    computer.Write("names.txt", "x");
    for (const char* const option :
         {"/clang:-fsanitize-ignorelist=names.txt",
          "/clang:names.txt",
          "-fprofile-use=mine.profdata",
          "-fprofile-use=C:/elsewhere/pgo/profile-12.profdata",
          "@more.rsp",
          "-fprofile-remapping-file=C:/tree/build/x/pgo/names-1.txt",
          "/clang:-mtune=native",
          "-fcoverage-mapping"}) {
      ASSERT_EQ(Build(computer, {option}), 0);
      EXPECT_TRUE(computer.cache.empty()) << option;
    }
    ASSERT_EQ(Build(computer, {"-fprofile-use=C:/tree/build/x/pgo/profile-12.profdata"}), 0);
    EXPECT_EQ(computer.cache.size(), 1u) << "the profile of the build has a name that says what is in it";
    for (const char* const line :
         {"#embed \"a\"", "const char* built = __DATE__;", "  #  embed <a>", "#/**/embed <a>"}) {
      computer.Write(kSourceFile, std::string(line) + "\n");
      ASSERT_EQ(Build(computer), 0);
      EXPECT_EQ(computer.cache.size(), 1u) << line;
    }
  }

  TEST(
    CompileProgram,
    AMistakeIsTheCompilersToTell
  )
  {
    Windows computer;
    computer.compileStatus = 3;
    EXPECT_EQ(Build(computer), 3);
    EXPECT_TRUE(computer.cache.empty());
  }

  /**
   * ccache starts the program so for a long command, and the engine's are long.
   */
  TEST(
    CompileProgram,
    TakesALongCommandFromAFile
  )
  {
    const Words hard{"a b", R"(C:\a b\)", R"(-DX="1 2")", R"(\\x\y)", "", R"(a\"b)"};
    std::string line;
    for (const std::string& word : hard) { // as ccache writes them
      line += '"';
      std::size_t slashes = 0;
      for (const char letter : word) {
        line += letter == '"' ? std::string(slashes + 1, '\\') : "";
        slashes = letter == '\\' ? slashes + 1 : 0;
        line += letter;
      }
      line += std::string(slashes, '\\') + "\" ";
    }
    EXPECT_EQ(WordsOf(line), hard) << line;
    EXPECT_EQ(WordsOf("--compile  clang-cl \r\n -c"), (Words{"--compile", "clang-cl", "-c"}));

    Windows computer;
    computer.commandsInFiles = true;
    ASSERT_EQ(Build(computer), 0);
    ASSERT_EQ(Build(computer), 0);
    EXPECT_EQ(computer.compiles, 1);
  }
} // namespace

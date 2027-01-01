// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
/**
 * A static object that owns a thread is never destroyed: it has `[[clang::no_destroy]]`.
 *
 * At its end a program destroys its static objects, and the destructor of such a one waits for its thread. On Windows
 * exit() holds a lock of the C library meanwhile, and a thread that comes to a function's static object for the first
 * time needs the same lock. Then both wait for ever: the game or a test has done its work, and its process stays. It
 * happens by chance, when the thread has only just begun. The system ends the threads and takes the memory anyway.
 *
 * An object whose destructor has work to do is stopped before the end instead, by a function that the program calls and
 * that the comment above the object names:
 *
 *     // Stopped before the end by `ONLINE_Shutdown`.
 *
 * Or it is joined at the end, and its threads come to no such object, because the thread that starts them hands over
 * all that they need. The comment gives the call that makes it and the call that takes it, and both have to stand in
 * the code of the file:
 *
 *     // On Windows its threads build no static object: `PlacementFor(role)`, `Place(placement);`.
 *
 * That is not enough for a thread that still has a job when the program ends: the job may come to such a static object.
 *
 * The function that stops an object is not one that is given to atexit: exit() calls it under the same lock. A fault
 * that is known and not cured yet has the link of its issue there.
 *
 * The rule reads the text of src. It follows members by the name of their class, in the same file, in a header that the
 * file includes, or where only one class has the name. A pointer or a reference owns nothing. It does not
 * follow base classes, nor `Type name(...)` outside of a function, which looks like the declaration of one.
 */

#include "Rules.h"

#include <algorithm>
#include <map>
#include <set>
#include <string_view>

using namespace rules;

namespace
{
  /**
   * `Type name` as it stands in a class, in a namespace or, with `static`, in a function.
   */
  struct Declaration
  {
    std::vector<std::string> types; ///< the names in its type
    std::string name;
    int line = 0;
    bool kept = false; ///< has no_destroy
  };

  struct Class
  {
    std::string file;
    std::vector<Declaration> members;
  };

  struct Code
  {
    std::multimap<std::string, Class> classes; ///< by name, a nested one that is defined outside as `Outer::Inner`
    std::map<std::string, std::vector<Declaration>> statics; ///< by file
    std::map<std::string, std::set<std::string>> includes;   ///< by file, the names of the headers without folders
  };

  /**
   * Reads a declaration, the tokens before its `=`, `{`, `(` or `;`. `types` stays empty when it owns nothing.
   */
  Declaration ReadDeclaration(
    const std::vector<Token>& tokens
  )
  {
    Declaration read;
    static const std::set<std::string> words = {
      "static", "inline", "const", "constinit", "constexpr", "mutable", "public", "private", "protected"
    };
    static const std::set<std::string> others = {
      "using",
      "typedef",
      "friend",
      "return",
      "extern",
      "weak_ptr",
      "enum",
      "class",
      "struct",
      "operator",
      "thread_local"
    };
    int attribute = 0;
    int colons = 0;
    for (const Token& token : tokens) {
      colons = token.text == ":" ? std::max(colons, 0) + 1 : -std::max(colons, 0); // negative at the token after them
      if (token.text == "[") {
        ++attribute;
      } else if (token.text == "]") {
        --attribute;
      } else if (attribute > 0) {
        read.kept |= token.text == "no_destroy";
      } else if (token.text == "*" || token.text == "&" || others.contains(token.text)) {
        return {};
      } else if (
        (std::isalpha(static_cast<unsigned char>(token.text[0])) != 0 || token.text[0] == '_') &&
        !words.contains(token.text)
      ) {
        std::string name = token.text;
        if (colons == -2 && !read.types.empty()) { // only the last name of a::b::C is the type
          if (
            read.types.back() == "std" &&
            (name == "thread" || name == "jthread" || name == "future" || name == "shared_future")
          ) {
            // Not fa::thread, which detaches its thread and waits for none. The future of std::async waits as well.
            name = "std::thread";
          }
          read.types.pop_back();
        }
        read.types.push_back(name);
        read.line = token.line;
      }
    }
    if (read.types.size() < 2) {
      return {};
    }
    read.name = read.types.back();
    read.types.pop_back();
    return read;
  }

  void ReadCode(
    Code& code,
    const std::string& file,
    const std::string& text
  )
  {
    for (const auto& [line, words] : Lines(text)) {
      if (words.starts_with("#include")) {
        const std::size_t end = words.find_last_of("\">");
        const std::size_t begin = words.find_last_of("/\"<", end == 0 ? 0 : end - 1);
        code.includes[file].insert(words.substr(begin + 1, end - begin - 1));
      }
    }
    enum class Kind
    {
      Namespace,
      Class,
      Other,
      Value ///< the braces of `Type name{...}`: the statement goes on after them
    };
    struct Scope
    {
      Kind kind = Kind::Namespace;
      Class* members = nullptr;
      std::string name;      ///< of the class
      bool isStatic = false; ///< the object behind the class, `static struct {...} object;`
    };
    std::vector<Scope> scopes{{}};
    std::vector<Token> statement;
    int round = 0;       // open parentheses
    bool called = false; // the statement has had one
    bool set = false;    // it has had its `=`
    bool done = false;   // its declaration is read
    const auto read = [&] {
      const Scope& scope = scopes.back();
      const bool isStatic = std::ranges::any_of(statement, [](const Token& token) {
        return token.text == "static";
      });
      if (done || statement.empty() || (scope.kind != Kind::Class && scope.kind != Kind::Namespace && !isStatic)) {
        return;
      }
      done = true;
      // `Type name(...)` is a function, but with `static` in a function's body it is an object.
      if (called && scope.kind != Kind::Other) {
        return;
      }
      if (Declaration declaration = ReadDeclaration(statement); !declaration.types.empty()) {
        if (scope.kind == Kind::Class && !isStatic) {
          scope.members->members.push_back(declaration);
        } else {
          code.statics[file].push_back(declaration);
        }
      }
    };
    const auto next = [&] {
      statement.clear();
      called = set = done = false;
    };
    for (const Token& token : Tokens(text)) {
      if (token.text == "(") {
        called |= !set;
        read();
        ++round;
      } else if (token.text == ")") {
        round = std::max(0, round - 1);
      } else if (token.text == "{") {
        Scope inner{Kind::Other, nullptr, ""};
        const auto has = [&](const std::string_view word) {
          return std::ranges::find(statement, word, &Token::text);
        };
        const auto kind = std::ranges::find_if(statement, [](const Token& one) {
          return one.text == "class" || one.text == "struct";
        });
        if (
          round == 0 && !called && !set && (has("namespace") != statement.end() || has("extern") != statement.end())
        ) {
          inner.kind = Kind::Namespace;
        } else if (round == 0 && !called && !set && kind != statement.end() && has("enum") == statement.end()) {
          std::string name;
          std::string outer;
          for (auto word = kind + 1; word != statement.end(); ++word) {
            const bool isOf = word->text == ":" && word + 1 != statement.end() && (word + 1)->text == ":";
            if (isOf) {
              outer = std::exchange(name, "") + "::";
              ++word;
            } else if (word->text == ":" || word->text == "final") {
              break;
            } else if (std::isalpha(static_cast<unsigned char>(word->text[0])) != 0) {
              name = word->text;
            }
          }
          if (name.empty()) {
            name = "class in line " + std::to_string(token.line);
          }
          inner = {Kind::Class, &code.classes.emplace(outer + name, Class{file, {}})->second, name};
          inner.isStatic = has("static") != statement.end();
        } else if (round > 0 || set || (!called && !statement.empty() && scopes.back().kind != Kind::Other)) {
          read();
          inner.kind = Kind::Value;
        } else if (!called && std::ranges::find(statement, "static", &Token::text) != statement.end()) {
          read();
          inner.kind = Kind::Value;
        }
        scopes.push_back(inner);
        if (inner.kind != Kind::Value) {
          next();
          round = 0;
        }
      } else if (token.text == "}") {
        const Kind kind = scopes.back().kind;
        const std::string name = scopes.back().name;
        const bool isStatic = scopes.back().isStatic;
        if (scopes.size() > 1) {
          scopes.pop_back();
        }
        if (kind != Kind::Value) {
          next();
        }
        if (kind == Kind::Class) {
          if (isStatic) {
            statement.push_back({"static", token.line});
          }
          statement.push_back({name, token.line}); // `struct Name {...} object;`
        }
      } else if (token.text == ";" && round == 0 && scopes.back().kind != Kind::Value) {
        read();
        next();
      } else if (round == 0 && scopes.back().kind != Kind::Value) {
        if (token.text == "=") {
          read();
          set = true;
        } else if (!set && !called) {
          statement.push_back(token);
          const bool label = statement.size() == 2 && token.text == ":" &&
            (statement[0].text == "public" || statement[0].text == "private" || statement[0].text == "protected");
          if (label) {
            next();
          }
        }
      }
    }
  }

  /**
   * The class that `type` means in `file`, inside the class `outer`, or null.
   */
  const Class* Find(
    const Code& code,
    const std::string& type,
    const std::string& file,
    const std::string& outer
  )
  {
    if (const auto inner = code.classes.find(outer + "::" + type); !outer.empty() && inner != code.classes.end()) {
      return &inner->second;
    }
    const auto [begin, end] = code.classes.equal_range(type);
    const Class* included = nullptr;
    int count = 0;
    for (auto one = begin; one != end; ++one) {
      if (one->second.file == file) {
        return &one->second;
      }
      const auto headers = code.includes.find(file);
      const std::string name = one->second.file.substr(one->second.file.find_last_of('/') + 1);
      if (headers != code.includes.end() && headers->second.contains(name)) {
        included = &one->second;
      }
      ++count;
    }
    return included != nullptr ? included : (count == 1 ? &begin->second : nullptr);
  }

  /**
   * The names and signs of the code with one space between them, whatever its layout is.
   */
  std::string OneLine(
    const std::string& text
  )
  {
    std::string line = " ";
    for (const Token& token : Tokens(text)) {
      line += token.text + ' ';
    }
    return line;
  }

  /**
   * Whether the comment above `line` says why the object may be destroyed. What it says wrongly goes to `wrong`.
   */
  bool Explained(
    const Texts& texts,
    const std::string& file,
    const int line,
    std::string& wrong
  )
  {
    const auto lines = Lines(texts.at(file));
    std::string comment;
    bool block = false; // between the end and the begin of a /* comment, going up
    for (int above = line - 1; above > 0; --above) {
      const std::string& whole = lines[static_cast<std::size_t>(above) - 1].second;
      const std::size_t begin = whole.find_first_not_of(' ');
      if (begin == std::string::npos) {
        break;
      }
      const std::string text = whole.substr(begin, whole.find_last_not_of(" \r") + 1 - begin);
      block = block || (text.ends_with("*/") && (text.starts_with("/*") || text.starts_with('*')));
      if (!block && !text.starts_with("//")) {
        break;
      }
      const std::size_t words = text.find_first_not_of("/* ");
      comment = (words == std::string::npos ? "" : ' ' + text.substr(words)) + comment;
      block = block && !text.starts_with("/*");
    }
    static const std::regex issue(R"(https://github\.com/Draiget/scfa-re/issues/\d+)");
    static const std::regex stop(R"(Stopped before the end by `(\w+)`)");
    if (std::regex_search(comment, issue)) {
      return true;
    }
    std::smatch named;
    static const std::regex given(R"(On Windows its threads build no static object: `([^`]+)`, `([^`]+)`)");
    if (std::regex_search(comment, named, given)) {
      const std::string code = OneLine(texts.at(file));
      for (const std::size_t part : {1U, 2U}) {
        const std::string snippet = OneLine(named[part]);
        if (snippet == " " || !code.contains(snippet)) { // Tokens passes over the text of strings
          wrong =
            ". The file has no `" + named[part].str() + "` any more, by which its threads are given what they need";
          return false;
        }
      }
      return true;
    }
    if (!std::regex_search(comment, named, stop)) {
      return false;
    }
    const std::string call = named[1].str() + '(';
    bool called = false;
    for (const auto& [other, text] : texts) {
      if (text.contains("atexit(" + named[1].str()) || text.contains("atexit(&" + named[1].str())) {
        wrong = ". " + named[1].str() + " is given to atexit in " + other + ", which is the same fault";
        return false;
      }
      for (std::size_t at = text.find(call); at != std::string::npos && !called; at = text.find(call, at + 1)) {
        // A call has no type before it, and stands on one line.
        const std::size_t before = at == 0 ? at : text.find_last_not_of(' ', at - 1);
        const bool typed = at > 0 && before != std::string::npos && before + 1 < at &&
          (std::isalnum(static_cast<unsigned char>(text[before])) != 0 || text[before] == '_');
        const std::size_t end = text.find(';', at);
        const std::size_t line = text.find('\n', at);
        called =
          !typed && end != std::string::npos && text[end - 1] == ')' && (line == std::string::npos || end < line);
      }
    }
    wrong = called ? "" : ". Nobody calls " + named[1].str() + "()";
    return called;
  }

  /**
   * Every static object in src that owns a thread and is destroyed.
   */
  Breaches ThreadsJoinedAtTheEnd(
    const Texts& texts
  )
  {
    Code code;
    for (const auto& [file, text] : texts) {
      if (file.starts_with("src/")) {
        ReadCode(code, file, text);
      }
    }
    std::set<const Class*> owners;
    const auto owns = [&](const Declaration& declaration, const std::string& file, const std::string& outer) {
      return std::ranges::any_of(declaration.types, [&](const std::string& type) {
        return type == "std::thread" || (type != "thread" && owners.contains(Find(code, type, file, outer)));
      });
    };
    for (std::size_t before = 1; before != owners.size();) {
      before = owners.size();
      for (const auto& [name, one] : code.classes) {
        if (!owners.contains(&one) && std::ranges::any_of(one.members, [&](const Declaration& member) {
          return owns(member, one.file, name);
        })) {
          owners.insert(&one);
        }
      }
      if (owners.empty()) {
        break;
      }
    }
    Breaches breaches;
    for (const auto& [file, statics] : code.statics) {
      for (const Declaration& object : statics) {
        std::string wrong;
        if (!object.kept && owns(object, file, "") && !Explained(texts, file, object.line, wrong)) {
          breaches.push_back(
            {file,
             object.line,
             object.name + " owns a thread and is destroyed at the end of the program" + wrong,
             "on Windows the program can stand for ever then, after all its work: exit() holds the lock that the "
             "thread needs",
             "Write [[clang::no_destroy]] before it. If its destructor has work to do, stop it before the end and say "
             "above it "
             "`Stopped before the end by ...` with the name of the function"}
          );
        }
      }
    }
    return breaches;
  }

  /**
   * Every place in src that starts a thread, and what it does (issue #959).
   *
   * A start is `std::thread`, `std::jthread`, `std::async`, `pthread_create`, `CreateThread`,
   * `_beginthreadex`, `SDL_CreateThread`, `fa::thread`, or `emplace_back` on a thread pool.
   * One row on one line: {file, words of the start, work, what places it or why it asks for nothing}.
   * The words are the start's statement up to its `(`, as the sources write them but on one line, so a line break of
   * the formatter changes nothing; the rows of a file stand in the order of its starts. A folder row (a folder for a
   * file, "" for the words, and a count) stands for the starts of that folder's files that have no row of their own,
   * all of one reason: their number is checked, so a new start there still fails. The first folder row of a folder
   * carries those starts' own words (`file snippet`, joined by ` | ` in file order), checked as a whole, so a start
   * taken out and another put in its place is seen too, not only a changed count. To start a thread: add its row here,
   * place it at the start of its function or write why it asks for nothing. Helpers from Rules.h: `Tokens`, `SpanText`,
   * `FindDefinition`, `LambdaBody`, `ResolveCallable`, `ThreadContainers`, `ArgRanges`, `NeedleTokens`,
   * `StartSite`/`StartsIn`, `AskedInBody`/`AskedAtStart`, `ArgCount` (the C++ readers), `Lines`, `Texts`/`Read`,
   * `Breach`/`Breaches`/`Tell`, `Planted`/`ExpectFound`.
   */
  enum class Work
  {
    Frame,
    Sim,
    Network,
    Sound,
    Loader,
    NotPlacedYet
  };

  struct ThreadStartRow
  {
    const char* file;    ///< a file, or a folder ending in '/' for a folder row
    const char* snippet; ///< the words of the start; "" in a folder row
    Work work;
    const char* asks; ///< the placement calls, source form, `;` between them; or why it asks for nothing
    int count = 1;    ///< folder rows: how many starts of the folder have no row of their own
  };

  const ThreadStartRow kThreadStarts[] = {
    {"src/editor/",
     "src/editor/doc/EdDocument.cpp mThread = std::thread( | src/editor/doc/EdDocument.cpp mThread = std::thread( | "
     "src/editor/doc/EdFafApi.cpp mThreads.emplace_back( | src/editor/doc/EdFafApi.cpp mThreads.emplace_back( | "
     "src/editor/doc/EdVault.cpp mThread = std::thread( | src/editor/graph/EdTextureGraph.cpp pool.emplace_back( | "
     "src/editor/terrain/EdFieldCore.cpp workers_.emplace_back(",
     Work::Loader,
     "no placement call at its start",
     5},
    {"src/editor/", "", Work::Network, "callable handed in by the caller; its function owns placement", 1},
    {"src/editor/", "", Work::Network, "no placement call at its start", 1},
    {"src/online/",
     "src/online/ControlService.cpp mThread = std::thread( | src/online/DiscordPresence.cpp worker_ = std::thread( | "
     "src/online/FafAuth.cpp mThreads.emplace_back( | src/online/FafChat.cpp mThread = std::thread( | "
     "src/online/FafServerSession.cpp mThread = std::thread( | src/online/HostReach.cpp std::thread( | "
     "src/online/HostedGame.cpp game->mThread = std::thread( | src/online/LauncherHandoff.cpp mReader = std::thread( "
     "| src/online/MasterRooms.cpp mThread = std::thread( | "
     "src/online/PhoneShare.cpp connection.thread = std::thread( | src/online/PhoneShare.cpp impl->acceptThread = "
     "std::thread( | src/online/PhoneShare.cpp impl->announceThread = std::thread( | src/online/ReplayRelay.cpp "
     "mThread = std::thread( | src/online/ReplayRelay.cpp keeper = std::thread( | src/online/ReplayRelay.cpp mThread "
     "= std::thread( | src/online/SeatMeeting.cpp meeting->mThread = std::thread(",
     Work::Network,
     "no placement call at its start",
     14},
    {"src/online/", "", Work::Network, "callable handed in by the caller; its function owns placement", 1},
    {"src/online/", "", Work::Loader, "no placement call at its start", 1},
    {"src/moho/app/",
     "src/moho/app/LauncherLibrary.cpp job->thread = std::thread( | src/moho/app/LauncherUpdates.cpp task.thread = "
     "std::thread( | src/moho/app/NetworkTray.cpp mThread = std::thread( | src/moho/app/OnlineLauncher.cpp "
     "gClosingViewer = std::async( | src/moho/app/OnlineLauncher.cpp s.matchWrite = std::async( | "
     "src/moho/app/OnlineLauncher.cpp s.iceThread = std::thread( | "
     "src/moho/app/OnlineLauncher.cpp std::thread( | src/moho/app/OnlineLauncher.cpp std::thread( | "
     "src/moho/app/OnlineLauncher.cpp job->worker = std::thread( | src/moho/app/SteamStatus.cpp s.retry = "
     "std::async( "
     "| src/moho/app/WinMain.cpp HANDLE thread = ::CreateThread(",
     Work::Loader,
     "callable handed in by the caller; its function owns placement",
     2},
    {"src/moho/app/", "", Work::Loader, "no placement call at its start", 3},
    {"src/moho/app/", "", Work::Network, "no placement call at its start", 4},
    {"src/moho/app/", "", Work::Frame, "no placement call at its start", 2},
    {"src/headless/LiveLockstep.cpp", "live->ticker = std::thread(", Work::Network, "PlaceNetworkThread()"},
    {"src/headless/LiveLockstep.cpp", "live->tunnelReader = std::thread(", Work::Network, "PlaceNetworkThread()"},
    {"src/headless/SimulateInGame.cpp", "mThread = std::thread(", Work::Network, "PlaceNetworkThread()"},
    {"src/lua/LuaGcUpdate.inl",
     "mThread = std::thread(",
     Work::Sim,
     "PlaceCurrentThread(placement); PlacementFor(EThreadRole::Sim"},
    {"src/moho/app/LanShare.cpp", "offer->packer = std::thread(", Work::Loader, "nobody waits for it"},
    {"src/moho/app/SimulateStart.cpp", "mThread = std::thread(", Work::Network, "PlaceNetworkThread()"},
    {"src/moho/app/LauncherPhoneShare.cpp",
     "gApk.worker = std::thread(",
     Work::Loader,
     "no placement call at its start"},
    {"src/headless/SimProbe.cpp",
     "gProbe.thread = std::thread(",
     Work::Loader,
     "SetThreadPriority(::GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL) on Windows"},
    {"src/headless/SimSpeedWorker.cpp", "mThread = std::thread(", Work::Sim, "no placement call at its start"},
    {"src/moho/app/UserWorkerPool.cpp",
     "threads.emplace_back(",
     Work::Frame,
     "PlaceCurrentThread(placement); PlacementFor(EThreadRole::UserWorker"},
    {"src/moho/audio/AudioEngine.cpp", "readers.emplace_back(", Work::Sound, "no placement call at its start"},
    {"src/moho/audio/AudioEngine.cpp",
     "sKeepAliveThread = std::thread(",
     Work::Sound,
     "initializes COM only; no placement call"},
    {"src/moho/audio/AudioEngine.cpp", "std::thread creator(", Work::Sound, "initializes COM only; no placement call"},
    {"src/moho/audio/CUserSoundManager.cpp",
     "early.builder = std::thread(",
     Work::Sound,
     "sets only its name; no placement call"},
    {"src/moho/lua/ScriptChunkCache.cpp", "mWriter = std::thread(", Work::Loader, "a frame may wait for it"},
    {"src/moho/lua/ScriptChunkCache.cpp", "mHelpers.emplace_back(", Work::Loader, "the loading of a map waits for it"},
    {"src/moho/mesh/MeshAutoLod.cpp",
     "running = std::async(",
     Work::Loader,
     "GiveWay(platform::GiveWay::Thread::OfThisAsync)"},
    {"src/moho/misc/ListReadAhead.cpp", "readers.emplace_back(", Work::Loader, "its caller waits for it"},
    {"src/moho/misc/ListReadAhead.cpp", "std::thread(", Work::Loader, "nobody waits for it"},
    {"src/moho/movie/sfd/IndependentSfdBackend.cpp",
     "s.worker = std::thread(",
     Work::Sound,
     "no placement call at its start"},
    {"src/moho/net/CNetUDPConnector.cpp", "fa::thread(", Work::Network, "SetThreadPriority(::GetCurrentThread(), 2)"},
    {"src/moho/net/CReplayClient.cpp", "auto * const worker = new fa::thread(", Work::Network, "PlaceNetworkThread()"},
    {"src/moho/net/LauncherLink.cpp", "mSocketThread = std::thread(", Work::Network, "PlaceNetworkThread()"},
    {"src/moho/net/NetlinkPeers.cpp", "mTicker = std::thread(", Work::Network, "PlaceNetworkThread()"},
    {"src/moho/particles/ParticleTrimCache.cpp",
     "mThread = std::thread(",
     Work::Loader,
     "gives way while it computes, but not while it reads: a frame may wait for the lock of the files"},
    {"src/moho/render/EnvPrefilter.cpp",
     "workers[static_cast<std::size_t>(face)] = std::thread(",
     Work::Loader,
     "its caller waits for it"},
    {"src/moho/render/HitMarks.cpp",
     "mListsComing = std::async(",
     Work::Loader,
     "GiveWay(platform::GiveWay::Thread::OfThisAsync)"},
    {"src/moho/render/PerformancePanel.cpp", "sWriting = std::async(", Work::Loader, "GiveWay()"},
    {"src/moho/render/VisionRenderer.cpp",
     "mReducing = std::async(",
     Work::Frame,
     "SetThreadWork(platform::posix::ThreadWork::Frame) outside Windows"},
    {"src/moho/render/font/MsdfFontCook.cpp", "pool.emplace_back(", Work::Loader, "its caller waits for it"},
    {"src/moho/render/font/MsdfFontRegistry.cpp",
     "registry.mThread = std::thread(",
     Work::Loader,
     "SetThreadPriority(::GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL)"},
    {"src/moho/render/mappicture/MapPictureWork.cpp", "helpers.emplace_back(", Work::Loader, "nobody waits for it"},
    {"src/moho/render/mappicture/MapPictureWork.cpp",
     "mShared->worker = std::thread(",
     Work::Loader,
     "nobody waits for it"},
    {"src/moho/render/lights/LightFeeds.cpp",
     "gWarmup.threads.emplace_back(",
     Work::Loader,
     "keeps its creator's class: it looks up files, under a lock that a frame may wait for"},
    {"src/moho/render/lights/LightTextureCache.cpp",
     "gWorker.thread = std::thread(",
     Work::Loader,
     "a decode takes under a millisecond: below the frame, it made no frame shorter"},
    {"src/moho/render/textures/UiTexturePrefetch.cpp", "std::thread(", Work::Loader, "writes a short list once"},
    {"src/moho/resource/ResourceManager.cpp",
     "std::thread(",
     Work::Loader,
     "SetThreadPriority(::GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL)"},
    {"src/moho/resource/ResourceManager.cpp",
     "mPrefetchThread.reset(new fa::thread(",
     Work::Loader,
     "SetThreadPriority(::GetCurrentThread(), THREAD_PRIORITY_IDLE)"},
    {"src/moho/sim/BeatAhead.cpp", "thread = std::thread(", Work::Loader, "a frame may wait for it"},
    {"src/moho/sim/CWldSessionLoaderImpl.cpp",
     "mThread = std::thread(",
     Work::Loader,
     "the loading of a map waits for it"},
    {"src/moho/sim/DesyncRecorder.cpp",
     "mImpl->mThread = std::thread(",
     Work::Loader,
     "the simulation takes the lock of its queue, and the end of the game waits for it"},
    {"src/moho/sim/DesyncTelemetry.cpp", "std::thread(", Work::Loader, "mostly waits for the network"},
    {"src/moho/sim/RRuleGameRules.cpp",
     "state.prepareThread = std::thread(",
     Work::Loader,
     "the loading of a map waits for it"},
    {"src/moho/sim/ReplayTimeline.cpp",
     "sCompressThread = new std::thread(",
     Work::Loader,
     "SetThreadPriority(::GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL)"},
    {"src/moho/sim/SimDriver.cpp",
     "mCreateSimThread = new fa::thread(",
     Work::Sim,
     "PlaceCurrentThread(EThreadRole::Sim)"},
    {"src/moho/sim/SimDriver.cpp",
     "mSimThread = new fa::thread(",
     Work::Frame,
     "PlaceCurrentThread(EThreadRole::Issue); SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST) on "
     "Windows"},
    {"src/moho/sim/SimSyncData.inl", "prepared.builder = std::thread(", Work::Loader, "its caller waits for it"},
    {"src/moho/sim/SimWorkerPool.cpp",
     "threads.emplace_back(",
     Work::Sim,
     "PlaceCurrentThread(placement); PlacementFor(EThreadRole::Sim"},
    {"src/moho/sim/WldSessionInfo.cpp", "worker = new fa::thread(", Work::Loader, "the loading of a map waits for it"},
    {"src/moho/terrain/CWldTerrainRes.cpp", "helpers.threads.emplace_back(", Work::Loader, "its caller waits for it"},
    {"src/netlink/DelayedSender.h", "mThread = std::thread(", Work::Network, "PlaceThisThreadOnce(item.placer)"},
    {"src/platform/posix/ClientMainPosix.cpp", "std::thread(", Work::Loader, "nobody waits for it"},
    {"src/platform/posix/ClientMainPosix.cpp", "std::thread(", Work::Frame, "RunClient places the main thread inside"},
    {"src/platform/posix/FpEnvPosix.cpp",
     "const int result = __real_pthread_create(",
     Work::NotPlacedYet,
     "wrapper forwards the routine; its own row owns its placement"},
    {"src/platform/posix/FpEnvPosix.cpp",
     "return::pthread_create(",
     Work::NotPlacedYet,
     "wrapper forwards the routine; its own row owns its placement"},
    {"src/platform/posix/FpEnvPosix.cpp",
     "return::pthread_create(",
     Work::NotPlacedYet,
     "wrapper forwards the routine; its own row owns its placement"},
    {"src/platform/posix/FpEnvPosix.cpp",
     "const int result = ::pthread_create(",
     Work::NotPlacedYet,
     "wrapper forwards the routine; its own row owns its placement"},
    {"src/platform/posix/NetPosix.cpp", "std::thread(", Work::Network, "signals readiness only, no packets"},
    {"src/platform/posix/ProcessPosix.cpp", "std::thread(", Work::Loader, "nobody waits for it"},
    {"src/platform/posix/SystemPosix.cpp",
     "return::pthread_create(",
     Work::Loader,
     "watcher blocks in kevent; no placement call"},
    {"src/platform/windows/HttpWindows.cpp", "std::thread(", Work::Network, "says goodbye on a connection that ends"},
    {"src/platform/windows/HttpWindows.cpp", "std::thread(", Work::Network, "says goodbye on a connection that ends"},
    {"src/platform/windows/ProcessWindows.cpp", "std::thread outReader(", Work::Loader, "its caller waits for it"},
    {"src/platform/windows/ProcessWindows.cpp", "std::thread errReader(", Work::Loader, "its caller waits for it"},
    {"src/remote/ViewJobs.cpp", "mThreads.emplace_back(", Work::Sim, "its caller waits for it"},
    {"src/remote/client/ServerConnect.cpp", "stallCover = std::thread(", Work::Network, "PlaceNetworkThread()"},
    {"src/remote/client/ServerConnect.cpp", "std::thread(", Work::Network, "resolves name only, no packets"},
    {"src/remote/client/ServerViewClient.cpp", "decoder->thread = std::thread(", Work::Network, "PlaceNetworkThread()"},
    {"src/remote/net/GameLinks.cpp", "mPumpThread = std::thread(", Work::Network, "placeThisThread()"},
    {"src/online/SteamNetwork.cpp", "shared_->receiver = std::thread(", Work::Network, "placeThisThread()"},
    {"src/scfa/core/diagnostics/FrameSampler.cpp",
     "HANDLE const thread = ::CreateThread(",
     Work::Frame,
     "SetThreadPriority(::GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL)"},
    {"src/scfa/core/diagnostics/FreezeWatch.cpp",
     "mThread = std::thread(",
     Work::Loader,
     "looks once a second; nobody waits for it"},
    {"src/scfa/core/diagnostics/ProbeWatch.cpp",
     "HANDLE thread = ::CreateThread(",
     Work::Loader,
     "its caller waits for it"},
    {"src/scfa/core/utils/BackgroundLogFile.cpp", "mWriter = std::thread(", Work::Loader, "who logs may wait for it"},
    {"src/scfa/gal/backends/common/BackgroundWorker.h",
     "mThread = std::thread(",
     Work::Loader,
     "keeps its creator's class"},
    {"src/platform/speed/SpeedKeeper.cpp",
     "std::thread(",
     Work::Loader,
     "waits for a system's service; nobody waits for it"},
    {"src/scfa/gal/backends/common/ImageCodec.cpp",
     "std::thread(",
     Work::Loader,
     "SetThreadPriority(::GetCurrentThread(), THREAD_MODE_BACKGROUND_BEGIN)"},
    {"src/scfa/gal/backends/common/ImageCodec.cpp", "std::thread(", Work::Loader, "nobody waits for it"},
    {"src/scfa/gal/backends/d3d12/CommandRecorderD3D12.cpp",
     "mThread = std::thread(",
     Work::Frame,
     "no placement call at its start"},
    {"src/scfa/gal/backends/d3d12/DeviceD3D12.cpp",
     "early.builder = std::thread(",
     Work::Loader,
     "startup waits for it"},
    {"src/scfa/gal/backends/d3d12/DeviceD3D12.cpp", "return std::async(", Work::Loader, "a frame may wait for it"},
    {"src/scfa/gal/backends/d3d12/PipelineCacheD3D12.cpp",
     "std::thread(",
     Work::Loader,
     "a frame that stores a pipeline may wait for it, and Close does at the end"},
    {"src/scfa/gal/PipelineDefer.h",
     "auto result = std::async(",
     Work::Loader,
     "the frame or the loading screen that waits lifts it (PipelineBuild::Hurry)"},
    {"src/scfa/gal/PipelineDefer.h",
     "auto result = std::async(",
     Work::Frame,
     "SetThreadWork(platform::posix::ThreadWork::Frame) outside Windows"},
    {"src/scfa/gal/effects/ShaderWorkers.cpp",
     "mThreads.emplace_back(",
     Work::Loader,
     "SetThreadPriority(::GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL)"},
    {"src/server/LiveReplaySender.cpp", "mThread = std::thread(", Work::Network, "PlaceNetworkThread()"},
    {"src/server/ObserverListener.cpp", "mThread = std::thread(", Work::Network, "PlaceNetworkThread()"},
    {"src/server/ServerNet.cpp", "mThread = std::thread(", Work::Network, "PlaceNetworkThread()"},
    {"src/steampipe/Game.cpp", "workers.emplace_back(", Work::Network, "only in setup, where no game runs"},
    {"src/steampipe/Session.cpp", "mReader = std::thread(", Work::Network, "only in setup, where no game runs"},
  };

  /**
   * The functions that place the calling thread; the last two are the names of a placer that was handed in.
   */
  const std::set<std::string> kPlacements = {
    "PlaceCurrentThread",
    "SetThreadWork",
    "PlaceNetworkThread",
    "SetThreadPriority",
    "GiveWay",
    "PlaceThisThreadOnce",
    "placeThisThread"
  };

  /**
   * Whether `call`, a placement call of a row, places a thread for `work`.
   */
  bool Fits(
    const std::string& call,
    const Work work
  )
  {
    if (call == "PlaceCurrentThread(placement)")
      return work == Work::Frame || work == Work::Sim; // the row's PlacementFor names the role
    static const std::vector<std::pair<std::regex, Work>> calls = {
      {std::regex(R"((PlaceCurrentThread|PlacementFor)\(EThreadRole::Sim)"), Work::Sim},
      {std::regex(R"((PlaceCurrentThread|PlacementFor)\(EThreadRole::(Main|Issue|UserWorker))"), Work::Frame},
      {std::regex(R"(PlaceNetworkThread|PlaceThisThreadOnce|placeThisThread|SetThreadPriority\(.*, 2\))"),
       Work::Network},
      {std::regex(R"(SetThreadPriority\(.*THREAD_PRIORITY_(TIME_CRITICAL|HIGHEST))"), Work::Frame},
      {std::regex(R"(SetThreadWork\(platform::posix::ThreadWork::Frame)"), Work::Frame},
      {std::regex(R"(SetThreadPriority\(.*(PRIORITY_BELOW_NORMAL|PRIORITY_IDLE|MODE_BACKGROUND_BEGIN))"), Work::Loader},
      {std::regex(R"(GiveWay\()"), Work::Loader}
    };
    return std::ranges::any_of(calls, [&](const auto& known) {
      return known.second == work && std::regex_search(call, known.first);
    });
  }

  /**
   * The placement functions that `body` calls; when it calls none, those of the function that it calls first.
   */
  std::set<std::string> PlacementsIn(
    const FileTokens& all,
    const BodyRange& body
  )
  {
    std::set<std::string> found;
    for (const BodyRange& part : {body, FirstCalled(all, body)}) {
      if (!part.found || !found.empty())
        continue;
      const auto& tokens = all.at(part.file);
      for (std::size_t at = part.begin; at + 1 < part.end && at + 1 < tokens.size(); ++at) {
        // A GiveWay may also be declared, or be in a std::optional, so any use but its own names counts.
        const bool lives = tokens[at].text == "GiveWay" && !tokens[at + 1].text.starts_with(':');
        if (kPlacements.contains(tokens[at].text) && (lives || tokens[at + 1].text == "("))
          found.insert(tokens[at].text);
      }
    }
    return found;
  }

  /**
   * The line where `body` lets others lift its thread before the thread has taken its own place; 0 when nowhere.
   */
  int LiftedBeforePlaced(
    const FileTokens& all,
    const BodyRange& body
  )
  {
    if (!body.found)
      return 0;
    const auto& tokens = all.at(body.file);
    int published = 0;
    for (std::size_t at = body.begin; at + 4 < body.end && at + 4 < tokens.size(); ++at) {
      if (tokens[at].text == "LoaderId" && tokens[at + 3].text == "Current" && published == 0)
        published = tokens[at].line;
      else if (published != 0 && kPlacements.contains(tokens[at].text) && tokens[at + 1].text == "(")
        return published;
    }
    return 0;
  }

  /**
   * Every thread start in src has its row in kThreadStarts, and what the row says of its place is what stands there:
   * - a part of the last field that begins with a placement function is a call, which the thread's function makes at
   * its start and which fits the row's work; ` on Windows` or ` outside Windows` behind it says who compiles the call;
   * - without a call the field is the reason, and the thread's function calls no placement function.
   * A thread that others lift (platform::LoaderLift) takes its place before it says who it is.
   * Folder rows are checked by count and by words over the folder's files that have no row of their own.
   */
  Breaches ThreadStartsPlaced(
    const Texts& texts
  )
  {
    FileTokens all;
    for (const auto& [file, text] : texts)
      if (file.starts_with("src/"))
        all[file] = Tokens(text);
    const std::set<std::string> containers = ThreadContainers(all);
    std::map<std::string, std::vector<StartSite>> startsByFile;
    for (const auto& [file, tokens] : all) {
      (void)tokens;
      startsByFile[file] = StartsIn(all, file, containers);
    }
    std::map<std::string, std::vector<const ThreadStartRow*>> rowsByFile;
    std::map<std::string, int> folderExpected;
    std::map<std::string, std::string> folderWords; // a folder's starts' words, from its first folder row
    std::set<std::string> files;
    for (const ThreadStartRow& row : kThreadStarts) {
      if (std::string(row.file).ends_with('/')) {
        folderExpected[row.file] += row.count;
        folderWords[row.file] += row.snippet;
      } else {
        rowsByFile[row.file].push_back(&row);
        files.insert(row.file);
      }
    }
    for (const auto& [file, starts] : startsByFile)
      if (!starts.empty())
        files.insert(file);
    Breaches breaches;
    const auto add =
      [&](const std::string& file, const int line, const std::string& what, const char* why, const std::string& todo) {
      breaches.push_back({file, line, what, why, todo});
    };
    const std::vector<const ThreadStartRow*> noRows;
    for (const std::string& file : files) {
      const auto& starts = startsByFile[file];
      const std::vector<const ThreadStartRow*>& rows = rowsByFile.contains(file) ? rowsByFile.at(file) : noRows;
      const std::size_t count = std::max(starts.size(), rows.size());
      for (std::size_t ordinal = 0; ordinal < count; ++ordinal) {
        if (ordinal >= starts.size()) {
          add(
            file,
            0,
            "row " + std::to_string(ordinal + 1) + " of kThreadStarts names no start any more: `" +
              rows[ordinal]->snippet + "`",
            "a row without its place cannot be told from a start that was never listed",
            "Remove the row, or put the start back"
          );
          continue;
        }
        const StartSite& start = starts[ordinal];
        if (ordinal >= rows.size()) {
          const bool inFolder =
            !rowsByFile.contains(file) && std::ranges::any_of(folderExpected, [&](const auto& folder) {
            return file.starts_with(folder.first);
          });
          if (!inFolder) {
            add(
              file,
              start.line,
              "the thread started here has no row in kThreadStarts (`" + start.snippet + "`)",
              "a thread nobody listed asks for no place, and its work is decided where it starts",
              "Add a row to kThreadStarts in tests/launch/ThreadRules.cpp with this file and snippet, its work, "
              "the placement its thread's function asks for at its start, or why it asks for nothing"
            );
          }
          for (const std::string& function : PlacementsIn(all, start.body)) {
            if (inFolder) {
              add(
                file,
                start.line,
                "`" + start.snippet + "` is counted by a folder row, but its thread's function calls `" + function +
                  "`",
                "a folder row stands for threads that ask for no place, and nothing holds this one to its call",
                "Give the start a row of its own in kThreadStarts, with that call"
              );
            }
          }
          continue;
        }
        const ThreadStartRow* row = rows[ordinal];
        if (row->snippet != start.snippet) {
          add(
            file,
            start.line,
            "row " + std::to_string(ordinal + 1) + " of kThreadStarts names `" + row->snippet +
              "` but the start here is `" + start.snippet + "`",
            "the only table of thread starts and the sources must name the same starts in the same order",
            "Put the rows of this file back in the order of their starts, with each start's snippet"
          );
          continue;
        }
        if (row->asks[0] == '\0') {
          add(
            file,
            start.line,
            "row for `" + std::string(row->snippet) + "` says neither what places it nor why it asks for nothing",
            "a thread whose row is silent may have been left unplaced by chance",
            "Write what places this thread, or why it asks for no place"
          );
          continue;
        }
        std::set<std::string> named;
        std::istringstream asks(row->asks);
        for (std::string part; std::getline(asks, part, ';');) {
          part.erase(0, part.find_first_not_of(' '));
          const std::string function = part.substr(0, part.find('('));
          const bool fromOutside = function == "PlacementFor"; // what the starting function hands to the thread
          if (!fromOutside && !kPlacements.contains(function))
            continue; // a reason
          named.insert(function);
          unsigned expected = SystemsOf(texts.at(file), start.line);
          const unsigned starts = expected;
          std::string who = " on every system";
          for (const auto& [words, systems] : std::initializer_list<std::pair<std::string, unsigned>>{
                 {" on Windows", kWindows}, {" outside Windows", ~kWindows}
               }) {
            if (part.ends_with(words)) {
              part.erase(part.size() - words.size());
              expected &= systems;
              who = words;
              break;
            }
          }
          if (!Fits(part, row->work)) {
            add(
              file,
              start.line,
              "row for `" + std::string(row->snippet) + "` asks for `" + part + "`, which is not the place of its work",
              "the table then says one thing and the thread does another",
              "Correct the row's work, or the call in the thread's function and in the row"
            );
          }
          CallSite call;
          if (fromOutside) {
            const std::size_t begin = start.token > 400 ? start.token - 400 : 0;
            call = {file, SpanText(all.at(file), begin, start.openParen + 1).contains(part) ? start.line : 0};
          } else if (function == "PlaceThisThreadOnce") { // at the thread's first piece of work, so inside its loop
            for (const BodyRange& body : {start.body, FirstCalled(all, start.body)})
              if (const int line = AskedInBody(all, body, NeedleTokens(part), true); line != 0)
                call = {body.file, line};
          } else
            call = AskedAtStart(all, start.body, part);
          if (call.line == 0) {
            add(
              file,
              start.line,
              "row for `" + std::string(row->snippet) + "` asks for `" + part +
                "` at the start of its thread's function, but no such call stands there",
              "a place written in the table that the thread does not ask for leaves the thread at its creator's class",
              "Call `" + part + ";` at the start of the thread's function, before its work, or change the row"
            );
            continue;
          }
          const unsigned calls = starts & SystemsOf(texts.at(call.file), call.line);
          if (calls != expected || (expected != starts && calls == starts)) {
            add(
              file,
              start.line,
              "row for `" + std::string(row->snippet) + "` asks for `" + part + "`" + who +
                ", but the systems that compile the call are others",
              "the thread keeps its creator's class where the call is left out, and the table hides it",
              "Make the call on every system that starts the thread, or write ` on Windows` or ` outside Windows` "
              "behind it in the row where only those make it"
            );
          }
        }
        for (const BodyRange& body : {start.body, FirstCalled(all, start.body)}) {
          if (const int line = LiftedBeforePlaced(all, body); line != 0) {
            add(
              body.file,
              line,
              "the thread of `" + std::string(row->snippet) + "` publishes its LoaderId before it takes its place",
              "a lift in between sees an ordinary thread and does nothing, and the thread then lowers itself while "
              "somebody waits for it",
              "Call the placement function first, then LoaderId::Current()"
            );
          }
        }
        for (const std::string& function : PlacementsIn(all, start.body)) {
          if (!named.contains(function)) {
            add(
              file,
              start.line,
              "row for `" + std::string(row->snippet) + "` does not name `" + function +
                "`, which its thread's function calls",
              "a reason in place of a call is not checked, so the call could go unseen",
              "Write the call into the row"
            );
          }
        }
      }
    }
    for (const auto& [folder, expected] : folderExpected) {
      int actual = 0;
      std::string actualWords;
      for (const auto& [file, starts] : startsByFile) {
        if (file.starts_with(folder) && !rowsByFile.contains(file)) {
          actual += static_cast<int>(starts.size());
          for (const StartSite& start : starts) {
            actualWords += (actualWords.empty() ? "" : " | ") + file + ' ' + start.snippet;
          }
        }
      }
      if (actualWords != folderWords[folder]) {
        add(
          folder,
          0,
          "the folder rows count " + std::to_string(expected) + " starts without a row of their own in " + folder +
            ", naming different starts: the starts there are `" + actualWords + "`, the rows name `" +
            folderWords[folder] + "`",
          "a start taken out and another put in its place keeps the count while the new start asks for no place",
          "Give the new start a row of its own in kThreadStarts, and put the folder rows' words back to the starts "
          "there are"
        );
      }
      if (actual != expected) {
        add(
          folder,
          0,
          "the folder rows count " + std::to_string(expected) + " starts without a row of their own in " + folder +
            ", there are " + std::to_string(actual),
          "a start in this folder that nobody listed asks for no place, and its work is decided where it starts",
          "Add a row for the new start, or give it a row of its own in kThreadStarts"
        );
      }
    }
    return breaches;
  }

  /**
   * Whether `body` begins with PlaceThisThreadOnce: within its first three statements and its first 80 tokens.
   */
  bool PlacedAtFirstCallback(
    const FileTokens& all,
    const BodyRange& body
  )
  {
    if (!body.found)
      return false;
    const auto& tokens = all.at(body.file);
    int depth = 0;
    int statements = 0;
    for (std::size_t at = body.begin + 1; at < body.end && at < tokens.size(); ++at) {
      if (at - body.begin > 80)
        return false;
      if (tokens[at].text == "{")
        ++depth;
      else if (tokens[at].text == "}")
        --depth;
      else if (tokens[at].text == ";" && depth == 0)
        ++statements;
      else if (
        tokens[at].text == "PlaceThisThreadOnce" && at + 1 < tokens.size() && tokens[at + 1].text == "(" &&
        statements <= 3
      )
        return true;
    }
    return false;
  }
  /**
   * Every callback src/netlink hands to libjuice or libdatachannel places its thread first.
   * A libjuice callback is a `cb_...` field of the juice config; a libdatachannel one is an `on...(...)`
   * registration with one argument, the callable, on a peer connection or a data channel. Each one's
   * function must call `PlaceThisThreadOnce` at its start, so the library's own threads take the frame's
   * class at their first packet. (Our own `raw->onData(...)` calls take two arguments and are not registrations.)
   */
  Breaches NetlinkCallbacksPlaced(
    const Texts& texts
  )
  {
    FileTokens all;
    for (const auto& [file, text] : texts)
      if (file.starts_with("src/netlink/"))
        all[file] = Tokens(text);
    Breaches breaches;
    const auto breach = [&](const std::string& file, const int line, const std::string& name) {
      breaches.push_back(
        {file,
         line,
         "callback " + name + " is handed to libjuice or libdatachannel without placing its thread first",
         "the library's thread then runs the packet work at its creator's class, below the simulation",
         "Call PlaceThisThreadOnce(...) first in " + name}
      );
    };
    for (const auto& [file, tokens] : all) {
      for (std::size_t at = 0; at < tokens.size(); ++at) {
        const std::string& text = tokens[at].text;
        const bool juice = text.starts_with("cb_") && at + 1 < tokens.size() && tokens[at + 1].text == "=";
        const bool datachannel = text.size() > 2 && text.starts_with("on") &&
          std::isupper(static_cast<unsigned char>(text[2])) != 0 && at >= 2 && tokens[at - 2].text == "-" &&
          tokens[at - 1].text == ">" && at + 1 < tokens.size() && tokens[at + 1].text == "(" &&
          ArgCount(tokens, at + 1) == 1;
        if (!juice && !datachannel)
          continue;
        BodyRange body;
        std::string name = text;
        if (juice) {
          std::size_t cursor = at + 2;
          while (cursor < tokens.size() && tokens[cursor].text != ";") {
            if (IsWord(tokens[cursor].text))
              name = tokens[cursor].text;
            ++cursor;
          }
          body = FindDefinition(all, name, file);
        } else if (at + 2 < tokens.size() && tokens[at + 2].text == "[")
          body = LambdaBody(all, file, at + 2);
        else {
          const auto [called, calledAt] = QualifiedName(tokens, at + 2);
          (void)calledAt;
          if (IsWord(called)) {
            name = called;
            body = FindDefinition(all, called, file);
          }
        }
        if (!PlacedAtFirstCallback(all, body))
          breach(file, tokens[at].line, name);
      }
    }
    return breaches;
  }

  /**
   * The frame and the simulation take one class on every system, and loaders a lower one.
   * The table is `kThreadWorkUrgency` in SystemPosix.h, by ThreadWork (read here with `Lines` from
   * Rules.h): `static_assert` there holds it at compile time, and ThreadWorkTests reads the real
   * classes back from fresh threads. This rule reads the same table in the sources.
   */
  Breaches ThreadWorkClasses(
    const Texts& texts
  )
  {
    const std::string file = "src/platform/posix/SystemPosix.h";
    const auto found = texts.find(file);
    if (found == texts.end())
      return {{file, 0, "the table of thread work classes is not there", "no class can be checked", "Restore it"}};
    std::vector<std::string> works;
    std::vector<int> urgencies;
    int urgencyLine = 0;
    bool inEnum = false;
    for (const auto& [number, line] : Lines(found->second)) {
      if (inEnum) {
        if (line.contains('}'))
          inEnum = false;
        else {
          std::istringstream words(line);
          for (std::string word; words >> word;) {
            std::erase_if(word, [](const char c) {
              return std::isalnum(static_cast<unsigned char>(c)) == 0 && c != '_';
            });
            if (!word.empty() && word != "class" && word != "enum")
              works.push_back(word);
            break;
          }
        }
      } else if (line.contains("enum class ThreadWork"))
        inEnum = true;
      if (line.contains("kThreadWorkUrgency[]")) {
        urgencyLine = number;
        const std::size_t open = line.find('{');
        const std::size_t close = line.find('}', open);
        std::istringstream values(line.substr(open + 1, close - open - 1));
        for (std::string value; std::getline(values, value, ',');)
          urgencies.push_back(std::stoi(value));
      }
    }
    const auto indexOf = [&](const char* work) {
      for (std::size_t at = 0; at < works.size(); ++at)
        if (works[at] == work)
          return at;
      return works.size();
    };
    const std::size_t frame = indexOf("Frame");
    const std::size_t sim = indexOf("Sim");
    const std::size_t loader = indexOf("Loader");
    if (urgencies.size() != works.size() || frame >= works.size() || sim >= works.size() || loader >= works.size()) {
      return {
        {file,
         urgencyLine,
         "kThreadWorkUrgency does not name one urgency for each of Frame, Sim and Loader",
         "the frame, the simulation and the loaders cannot be held to one class each",
         "Write one urgency per ThreadWork, in the enum's order"}
      };
    }
    if (urgencies[frame] != urgencies[sim] || urgencies[loader] >= urgencies[sim]) {
      return {
        {file,
         urgencyLine,
         "the simulation's class (" + std::to_string(urgencies[sim]) + ") is not the frame's (" +
           std::to_string(urgencies[frame]) + "), or a loader's (" + std::to_string(urgencies[loader]) +
           ") is not below it",
         "on macOS the frame would outrank the simulation, or loaders would hold both up",
         "Give Frame and Sim the same urgency in kThreadWorkUrgency, and Loader a lower one"}
      };
    }
    return {};
  }
  /**
   * The game asks how another program has ended and never waits for it: a slow disk would hold up the frame.
   */
  Breaches GameWaitsForNoProgram(
    const Texts& texts
  )
  {
    Breaches breaches;
    for (const auto& [file, text] : texts) {
      if (!file.starts_with("src/moho/"))
        continue;
      for (const Token& token : Tokens(text)) {
        if (token.text == "waitpid" || token.text == "waitid") {
          breaches.push_back(
            {file,
             token.line,
             "the game calls " + token.text,
             "it can wait for another program without an end, and the frame with it",
             "Ask platform::posix::EndOf at each beat or frame"}
          );
        }
      }
    }
    return breaches;
  }

  const Texts& Engine()
  {
    static const Texts texts = [] {
      Texts all;
      Read(all, "src", std::regex(R"(.*\.(cpp|h|inl))"));
      return all;
    }();
    return texts;
  }

  TEST(
    ThreadRules,
    NoStaticObjectWaitsForItsThreadAtTheEnd
  )
  {
    const Breaches breaches = ThreadsJoinedAtTheEnd(Engine());
    EXPECT_TRUE(breaches.empty()) << Tell(breaches);
  }

  TEST(
    ThreadRules,
    NoStaticObjectWaitsForItsThreadAtTheEnd_FindsEachMistake
  )
  {
    Texts planted = Engine(); // the real sources are read, not only the texts below
    planted["src/moho/sim/SimWorkerPool.cpp"] += "\nstatic std::thread sPlanted;\n";
    ExpectFound(ThreadsJoinedAtTheEnd, planted, "src/moho/sim/SimWorkerPool.cpp", "sPlanted owns a thread");

    const auto finds = [](const std::string& text, const int line, const std::string& name) {
      const Texts texts = {
        {"src/a/One.cpp", text},
        {"src/a/Pool.h", R"(
class Pool
{
public:
  ~Pool();
  int Count() const { return 1'000; }

private:
  struct Impl;
  std::unique_ptr<Impl> mImpl;
};
)"},
        {"src/a/Pool.cpp", "#include \"Pool.h\"\nstruct Pool::Impl\n{\n  std::vector<std::thread> threads;\n};\n"}
      };
      ExpectFound(ThreadsJoinedAtTheEnd, texts, "src/a/One.cpp", name + " owns a thread");
      const Breaches breaches = ThreadsJoinedAtTheEnd(texts);
      ASSERT_EQ(breaches.size(), 1U) << text << Tell(breaches);
      EXPECT_EQ(breaches[0].line, line) << text;
    };
    finds("std::thread gOne;\n", 1, "gOne");
    finds("namespace a\n{\n  std::jthread gOne;\n}\n", 3, "gOne");
    finds("#include \"a/Pool.h\"\nPool& Get()\n{\n  static Pool sPool;\n  return sPool;\n}\n", 4, "sPool");
    finds("Pool& Get()\n{\n  static Pool sPool(true);\n  return sPool;\n}\n", 3, "sPool");
    finds("Pool& Get()\n{\n  static Pool sPool{true};\n  return sPool;\n}\n", 3, "sPool");
    finds("std::unique_ptr<a::Pool> gPool = nullptr;\n", 1, "gPool");
    finds("struct Task\n{\n  int number = 0;\n  std::thread thread{};\n};\nTask gTask;\n", 6, "gTask");
    finds("struct Task\n{\n  std::thread thread;\n} gTask;\n", 4, "gTask");
    finds("struct\n{\n  std::vector<std::thread> threads;\n} gTasks;\n", 4, "gTasks");
    finds("std::future<void> gClosing;\n", 1, "gClosing");
    finds("static std::shared_future<void> sClosing;\n", 1, "sClosing");
    finds("void Go()\n{\n  static struct\n  {\n    std::jthread thread;\n  } sTask;\n}\n", 6, "sTask");
    finds("struct Task { std::optional<Pool> pool; };\nstatic std::map<int, Task> sTasks;\n", 2, "sTasks");
    finds("// Stopped before the end by `Stop`.\nstd::thread gOne;\nvoid Stop();\n", 2, "gOne");
    finds("// Stopped before the end by `Stop`.\nstd::thread gOne;\nint x = (Stop(), std::atexit(Stop));\n", 2, "gOne");
    finds("// Stopped before the end.\nstd::thread gOne;\n", 2, "gOne");
    finds("/**\n * Stopped before the end by `Stop`.\n */\nstd::thread gOne;\nvoid Stop();\n", 4, "gOne");
    finds(
      "/**\n * Stopped before the end by `Stop`.\n */\nint x;\nstd::thread gOne;\nvoid End()\n{\n  Stop();\n}\n",
      5,
      "gOne"
    );
    const std::string given = "// On Windows its threads build no static object: `PlacementFor(role)`, "
                              "`Place(placement);`.\nstd::thread gOne;\n";
    finds(given + "void Start() { auto placement = PlacementFor(role); }\n// Place(placement);\n", 2, "gOne");
    finds(given + "void Main() { Place(placement); }\n", 2, "gOne");
    finds("// On Windows its threads build no static object.\nstd::thread gOne;\n", 2, "gOne");
    finds("// On Windows its threads build no static object: `\"a\"`, `\"b\"`.\nstd::thread gOne;\n", 2, "gOne");

    const auto passes = [](const std::string& text) {
      const Breaches breaches = ThreadsJoinedAtTheEnd({{"src/a/One.cpp", text}});
      EXPECT_TRUE(breaches.empty()) << text << Tell(breaches);
    };
    passes("[[clang::no_destroy]] std::thread gOne;\n");
    passes("void Run()\n{\n  [[clang::no_destroy]] static std::thread sOne;\n  std::thread two;\n}\n");
    passes("// Stopped before the end by `Stop`.\nstd::thread gOne;\nvoid End()\n{\n  Stop();\n}\n");
    passes("/**\n * Stopped before the end by `Stop`.\n */\nstd::thread gOne;\nvoid End()\n{\n  Stop();\n}\n");
    passes("/** Stopped before the end by `Stop`. */\nstd::thread gOne;\nvoid End()\n{\n  Stop();\n}\n");
    passes("// It has work to do: https://github.com/Draiget/scfa-re/issues/1\nstd::thread gOne;\n");
    passes("struct Loader\n{\n  std::unique_ptr<fa::thread> thread;\n};\nLoader gLoader;\n");
    passes(given + "void Main() { Place(placement); }\nauto placement = PlacementFor( role );\n");
    passes("std::thread* gOne = nullptr;\nstd::thread Make(int number);\nvoid Take(std::thread one);\n");
    passes("// std::thread gOne;\nconst char* const gText = \"std::thread gOne;\";\n");
    passes("std::atomic<std::thread::id> gMain;\n");
    passes(
      "struct Task\n{\n  struct State\n  {\n    int step;\n  };\n  std::thread thread;\n};\nTask::State gState;\n"
    );
    passes("struct Task\n{\n  std::thread thread;\n};\nvoid Run()\n{\n  Task task;\n}\n");
  }

  TEST(
    ThreadRules,
    EachThreadStartHasItsRowAndPlace
  )
  {
    const Breaches breaches = ThreadStartsPlaced(Engine());
    EXPECT_TRUE(breaches.empty()) << Tell(breaches);
  }

  TEST(
    ThreadRules,
    EachThreadStartHasItsRowAndPlace_FindsEachMistake
  )
  {
    Texts planted = Engine(); // the real sources are read, not only the texts below
    planted["src/moho/sim/SimWorkerPool.cpp"] += "\nvoid PlantedStart() { std::thread planted([] {}); }\n";
    ExpectFound(ThreadStartsPlaced, planted, "src/moho/sim/SimWorkerPool.cpp", "no row in kThreadStarts");

    ExpectFound(
      ThreadStartsPlaced,
      Planted(Engine(), "src/moho/sim/SimWorkerPool.cpp", "PlaceCurrentThread(placement);", ""),
      "src/moho/sim/SimWorkerPool.cpp",
      "asks for `PlaceCurrentThread(placement)`"
    );
    ExpectFound(
      ThreadStartsPlaced,
      Planted(
        Engine(), "src/scfa/core/utils/BackgroundLogFile.cpp", "mWriter = std::thread([this] {", "mWriter = [this] {"
      ),
      "src/scfa/core/utils/BackgroundLogFile.cpp",
      "names no start any more"
    );

    planted = Engine();
    planted["src/online/FafChat.cpp"] += "\nvoid PlantedStart() { std::thread planted([] {}); }\n";
    ExpectFound(ThreadStartsPlaced, planted, "src/online/", "starts without a row of their own in src/online/");

    // Each other way of writing a start is found too, and red with no row of its own.
    const auto plantedStart = [](const std::string& text) {
      Texts copy = Engine();
      copy["src/moho/sim/SimWorkerPool.cpp"] += text;
      ExpectFound(ThreadStartsPlaced, copy, "src/moho/sim/SimWorkerPool.cpp", "no row in kThreadStarts");
    };
    plantedStart("\nvoid PlantedBrace() { std::thread planted{[] {}}; }\n");
    plantedStart("\nusing PlantedThread = std::thread;\nvoid PlantedAlias() { PlantedThread planted([] {}); }\n");
    plantedStart("\nvoid PlantedPool() { std::vector<std::jthread> plantedPool; plantedPool.emplace_back([] {}); }\n");
    plantedStart(
      "\nvoid PlantedIndex() { std::vector<std::thread> plantedThreads; plantedThreads[0].emplace_back([] {}); }\n"
    );
    plantedStart(
      "\nvoid PlantedDeref() { std::vector<std::thread> plantedThreads; (*plantedThreads).emplace_back([] {}); }\n"
    );
    plantedStart("\nvoid PlantedUnique() { auto planted = std::make_unique<std::thread>([] {}); }\n");
    plantedStart("\nvoid PlantedJoining() { auto planted = std::make_unique<std::jthread>([] {}); }\n");
    plantedStart("\nvoid PlantedShared() { auto planted = std::make_shared<std::thread>([] {}); }\n");

    // A start in a file that neither a row nor a folder row covers.
    planted = Engine();
    planted["src/moho/sim/Planted.cpp"] = "void PlantedStart() { std::thread planted([] {}); }\n";
    ExpectFound(ThreadStartsPlaced, planted, "src/moho/sim/Planted.cpp", "no row in kThreadStarts");

    // A thread of a folder row that asks for a place.
    ExpectFound(
      ThreadStartsPlaced,
      Planted(
        Engine(),
        "src/online/FafChat.cpp",
        "nick = std::move(nick)]() mutable {",
        "nick = std::move(nick)]() mutable { PlaceNetworkThread();"
      ),
      "src/online/FafChat.cpp",
      "is counted by a folder row"
    );

    // The place taken out of a loop, a work that is not the call's, and a call that a reason hides.
    ExpectFound(
      ThreadStartsPlaced,
      Planted(Engine(), "src/netlink/DelayedSender.h", "PlaceThisThreadOnce(item.placer);", ""),
      "src/netlink/DelayedSender.h",
      "asks for `PlaceThisThreadOnce(item.placer)`"
    );
    EXPECT_FALSE(Fits("PlaceNetworkThread()", Work::Loader));
    EXPECT_FALSE(Fits("SetThreadPriority(::GetCurrentThread(), THREAD_PRIORITY_IDLE)", Work::Network));
    EXPECT_FALSE(Fits("PlaceCurrentThread(EThreadRole::Sim)", Work::Frame));
    EXPECT_FALSE(Fits("PlaceCurrentThread(placement)", Work::Loader));
    ExpectFound(
      ThreadStartsPlaced,
      Planted(
        Engine(),
        "src/scfa/core/utils/BackgroundLogFile.cpp",
        "mWriter = std::thread([this] {",
        "mWriter = std::thread([this] { PlaceNetworkThread();"
      ),
      "src/scfa/core/utils/BackgroundLogFile.cpp",
      "does not name `PlaceNetworkThread`"
    );

    // A call that only Windows compiles, unsaid in the row; and one that the row wrongly keeps to Windows.
    ExpectFound(
      ThreadStartsPlaced,
      Planted(
        Engine(),
        "src/server/ServerNet.cpp",
        "    moho::PlaceNetworkThread();",
        "#if SCFA_PLATFORM_WINDOWS\n    moho::PlaceNetworkThread();\n#endif"
      ),
      "src/server/ServerNet.cpp",
      "on every system, but the systems that compile the call are others"
    );
    ExpectFound(
      ThreadStartsPlaced,
      Planted(
        Engine(),
        "src/server/ServerNet.cpp",
        "    moho::PlaceNetworkThread();",
        "#if SCFA_PLATFORM_POSIX\n    moho::PlaceNetworkThread();\n#endif"
      ),
      "src/server/ServerNet.cpp",
      "on every system, but the systems that compile the call are others"
    );
    ExpectFound(
      ThreadStartsPlaced,
      Planted(
        Engine(),
        "src/headless/SimProbe.cpp",
        "#if SCFA_PLATFORM_WINDOWS\n    (void)::SetThreadPriority",
        "#if 1\n    (void)::SetThreadPriority"
      ),
      "src/headless/SimProbe.cpp",
      "on Windows, but the systems that compile the call are others"
    );
    for (const char* const systems : {"#if SCFA_PLATFORM_MACOS", "#if 1"}) {
      ExpectFound(
        ThreadStartsPlaced,
        Planted(
          Engine(),
          "src/scfa/gal/PipelineDefer.h",
          "#if SCFA_PLATFORM_POSIX // Windows keeps",
          std::string(systems) + " // Windows keeps"
        ),
        "src/scfa/gal/PipelineDefer.h",
        "outside Windows, but the systems that compile the call are others"
      );
    }

    ExpectFound(
      ThreadStartsPlaced,
      Planted(
        Engine(),
        "src/netlink/DelayedSender.h",
        "        PlaceThisThreadOnce(item.placer);",
        "#if !SCFA_PLATFORM_ANDROID\n        PlaceThisThreadOnce(item.placer);\n#endif"
      ),
      "src/netlink/DelayedSender.h",
      "on every system, but the systems that compile the call are others"
    );

    // A thread that others lift and that lowers itself only afterwards.
    ExpectFound(
      ThreadStartsPlaced,
      Planted(
        Engine(),
        "src/moho/sim/ReplayTimeline.cpp",
        "      ::SetThreadPriority(::GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);",
        "      const auto planted = platform::LoaderId::Current();\n"
        "      ::SetThreadPriority(::GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);"
      ),
      "src/moho/sim/ReplayTimeline.cpp",
      "publishes its LoaderId before it takes its place"
    );

    const std::string conditions = "1\n#if SCFA_PLATFORM_WINDOWS\n3\n#elif SCFA_PLATFORM_MACOS // a note\n5\n#else\n7\n"
                                   "#endif\n9\n#if !SCFA_PLATFORM_WINDOWS && MORE\n11\n#else\n13\n#endif\n"
                                   "#if SCFA_PLATFORM_WINDOWS\n#elif A || B\n17\n#endif\n#ifdef OTHER\n20\n#if "
                                   "SCFA_PLATFORM_POSIX\n22\n#endif\n#else\n25\n#endif\n#if SCFA_PLATFORM_WINDOWS || "
                                   "(SCFA_PLATFORM_MACOS)\n28\n#endif\n"
                                   "#if SCFA_PLATFORM_LINUX\n31\n#endif\n#if !SCFA_PLATFORM_ANDROID\n34\n#endif\n";
    const std::map<int, unsigned> systems = {
      {1, 15},
      {3, 1},
      {5, 4},
      {7, 10},
      {9, 15},
      {11, 14},
      {13, 15},
      {17, 14},
      {20, 15},
      {22, 14},
      {25, 15},
      {28, 5},
      {31, 10},
      {34, 7}
    };
    for (const auto& [line, expected] : systems)
      EXPECT_EQ(SystemsOf(conditions, line), expected) << line;

    // A line break in a start's statement changes nothing.
    {
      const Breaches breaches = ThreadStartsPlaced(
        Planted(Engine(), "src/server/ServerNet.cpp", "mThread = std::thread(", "mThread =\n      std::thread(\n")
      );
      EXPECT_TRUE(breaches.empty()) << Tell(breaches);
    }

    // A declaration of a function returning a thread starts nothing, so it needs no row.
    {
      Texts copy = Engine();
      copy["src/moho/sim/SimWorkerPool.cpp"] += "\nstd::thread PlantedMakeWorker();\n";
      const Breaches breaches = ThreadStartsPlaced(copy);
      EXPECT_TRUE(breaches.empty()) << Tell(breaches);
    }

    // A folder start taken out and another put in another file of the folder: the count stands, the words do not.
    planted = Planted(Engine(), "src/online/FafChat.cpp", "mThread = std::thread(", "mThread = std::threadX(");
    planted["src/online/HostReach.cpp"] += "\nvoid PlantedSwap() { std::thread planted([] {}); }\n";
    ExpectFound(ThreadStartsPlaced, planted, "src/online/", "naming different starts");
  }

  TEST(
    ThreadRules,
    EveryNetlinkCallbackPlacesItsThreadFirst
  )
  {
    const Breaches breaches = NetlinkCallbacksPlaced(Engine());
    EXPECT_TRUE(breaches.empty()) << Tell(breaches);
  }

  TEST(
    ThreadRules,
    EveryNetlinkCallbackPlacesItsThreadFirst_FindsEachMistake
  )
  {
    ExpectFound(
      NetlinkCallbacksPlaced,
      Planted(
        Engine(),
        "src/netlink/WebRtc.cpp",
        "PlaceThisThreadOnce(raw->placeThisThread); // libdatachannel's thread, placed at its first callback",
        ""
      ),
      "src/netlink/WebRtc.cpp",
      "without placing its thread first"
    );

    Texts planted = Engine();
    planted["src/netlink/WebRtc.cpp"] += "\npc->onClosed([raw] { raw->Log(\"planted\"); });\n";
    ExpectFound(NetlinkCallbacksPlaced, planted, "src/netlink/WebRtc.cpp", "without placing its thread first");

    planted = Engine();
    planted["src/netlink/Link.cpp"] +=
      "\nvoid PlantedJuiceCallback(void*) {}\nstruct PlantedConfig { void* cb_planted; };\n"
      "void PlantedAssign() { PlantedConfig config{}; config.cb_planted = &PlantedJuiceCallback; }\n";
    ExpectFound(NetlinkCallbacksPlaced, planted, "src/netlink/Link.cpp", "without placing its thread first");
  }

  TEST(
    ThreadRules,
    TheSimulationTakesTheFramesClassAndLoadersALowerOne
  )
  {
    const Breaches breaches = ThreadWorkClasses(Engine());
    EXPECT_TRUE(breaches.empty()) << Tell(breaches);
  }

  TEST(
    ThreadRules,
    TheSimulationTakesTheFramesClassAndLoadersALowerOne_FindsEachMistake
  )
  {
    ExpectFound(
      ThreadWorkClasses,
      Planted(
        Engine(),
        "src/platform/posix/SystemPosix.h",
        "kThreadWorkUrgency[] = {1, 1, 0}",
        "kThreadWorkUrgency[] = {1, 0, 0}"
      ),
      "src/platform/posix/SystemPosix.h",
      "is not the frame's"
    );
    ExpectFound(
      ThreadWorkClasses,
      Planted(
        Engine(),
        "src/platform/posix/SystemPosix.h",
        "kThreadWorkUrgency[] = {1, 1, 0}",
        "kThreadWorkUrgency[] = {1, 1, 1}"
      ),
      "src/platform/posix/SystemPosix.h",
      "is not below it"
    );
  }

  TEST(
    ThreadRules,
    TheGameWaitsForNoOtherProgram
  )
  {
    const Breaches breaches = GameWaitsForNoProgram(Engine());
    EXPECT_TRUE(breaches.empty()) << Tell(breaches);
  }

  TEST(
    ThreadRules,
    TheGameWaitsForNoOtherProgram_FindsEachMistake
  )
  {
    ExpectFound(
      GameWaitsForNoProgram,
      Planted(
        Engine(),
        "src/moho/sim/ReplayTimeline.cpp",
        "        sPrepareStopped = true;",
        "        (void)::waitpid(sPreparePid, nullptr, 0);"
      ),
      "src/moho/sim/ReplayTimeline.cpp",
      "the game calls waitpid"
    );
  }
} // namespace

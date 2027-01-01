// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
/**
 * Lists the calls and constructions whose result could depend on the order in which their arguments are worked out.
 *
 * clang does that from right to left for Windows and from left to right elsewhere. When two arguments of a call each
 * call a function with side effects, the systems can compute different values, and their players a different game: a
 * random number drawn in each argument is the classic case. No warning of clang tells of it. A construction with braces
 * is not listed: C++ fixes the order there.
 *
 * The compiler's own library reads the sources, so LLVM's folder has to be named. To build and start it:
 *
 *   cmake -S tools/argorder -B build/argorder -G Ninja -DSCFA_LLVM_ROOT=<LLVM> && cmake --build build/argorder
 *   build/argorder/scfa_argorder_scan <build folder of the game> [<part of a path>...]
 *
 * for example `build/windows-x64-release /src/moho/sim/ /src/moho/ai/`, or every source without such a part. It takes
 * the options of each source out of compile_commands.json, reads some sources at a time and prints a line for each
 * call:
 *
 *   <file>:<line>:<column> <function> | arg<n>: <functions called in that argument> | ...
 */

// Engine addition: dedicated-server plan WPL.24
#include <clang-c/CXCompilationDatabase.h>
#include <clang-c/Index.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <filesystem>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace
{
  std::string Take(
    const CXString text
  )
  {
    const char* const raw = clang_getCString(text);
    std::string out = raw != nullptr ? raw : "";
    clang_disposeString(text);
    return out;
  }

  /**
   * `Class::name` of a function declaration.
   */
  std::string QualifiedName(
    const CXCursor declaration
  )
  {
    std::string name = Take(clang_getCursorSpelling(declaration));
    const CXCursor parent = clang_getCursorSemanticParent(declaration);
    if (!clang_Cursor_isNull(parent) && clang_getCursorKind(parent) != CXCursor_TranslationUnit) {
      const std::string owner = Take(clang_getCursorSpelling(parent));
      if (!owner.empty()) {
        name = owner + "::" + name;
      }
    }
    return name;
  }

  /**
   * Functions without side effects that are not const members (accessors on non-const
   * objects pick the non-const overload; math is pure).
   */
  bool IsPureName(
    const std::string& plain
  )
  {
    static const std::set<std::string> kPure = {
      "begin",      "end",        "cbegin",    "cend",          "rbegin",     "rend",      "size",      "empty",
      "data",       "c_str",      "length",    "capacity",      "front",      "back",      "at",        "operator[]",
      "operator*",  "operator->", "get",       "move",          "forward",    "addressof", "sqrt",      "sqrtf",
      "fabs",       "fabsf",      "abs",       "min",           "max",        "clamp",     "floor",     "ceil",
      "floorf",     "ceilf",      "sin",       "cos",           "sinf",       "cosf",      "atan2",     "atan2f",
      "operator+",  "operator-",  "operator/", "operator==",    "operator!=", "operator<", "operator>", "operator<=",
      "operator>=", "operator!",  "operator&", "operator|",     "strlen",     "strcmp",    "wcslen",    "view",
      "to_std",     "Get",        "IsNil",     "operator bool",
    };
    return kPure.contains(plain);
  }

  struct ArgumentScan
  {
    std::vector<std::string> sideEffectCallees;
  };

  CXChildVisitResult VisitArgument(
    const CXCursor cursor,
    CXCursor,
    const CXClientData data
  )
  {
    auto& scan = *static_cast<ArgumentScan*>(data);
    if (clang_getCursorKind(cursor) == CXCursor_CallExpr) {
      const CXCursor callee = clang_getCursorReferenced(cursor);
      if (!clang_Cursor_isNull(callee)) {
        const CXCursorKind kind = clang_getCursorKind(callee);
        const std::string plain = Take(clang_getCursorSpelling(callee));
        const bool constMember =
          (kind == CXCursor_CXXMethod || kind == CXCursor_ConversionFunction) && clang_CXXMethod_isConst(callee) != 0;
        // A construction counts only when the constructor can have effects beyond the new
        // object: copies and moves of values do not.
        const bool construction = kind == CXCursor_Constructor;
        if (!constMember && !construction && !IsPureName(plain)) {
          scan.sideEffectCallees.push_back(QualifiedName(callee));
        }
      }
    }
    return CXChildVisit_Recurse;
  }

  /**
   * Whether <call> constructs with braces: C++ has their values worked out from left to right everywhere.
   */
  bool HasBraces(
    const CXCursor call
  )
  {
    if (clang_getCursorKind(clang_getCursorReferenced(call)) != CXCursor_Constructor) {
      return false;
    }
    CXFile file = nullptr;
    unsigned offset = 0;
    clang_getFileLocation(clang_getRangeEnd(clang_getCursorExtent(call)), &file, nullptr, nullptr, &offset);
    std::size_t size = 0;
    const char* const text = file ? clang_getFileContents(clang_Cursor_getTranslationUnit(call), file, &size) : nullptr;
    return text != nullptr && offset > 0 && offset <= size && text[offset - 1] == '}';
  }

  /**
   * <data> is the set of lines.
   */
  CXChildVisitResult VisitAll(
    const CXCursor cursor,
    CXCursor,
    const CXClientData data
  )
  {
    if (clang_Location_isInSystemHeader(clang_getCursorLocation(cursor)) != 0) {
      return CXChildVisit_Continue;
    }
    if (clang_getCursorKind(cursor) == CXCursor_CallExpr) {
      const int count = clang_Cursor_getNumArguments(cursor);
      if (count >= 2 && !HasBraces(cursor)) {
        std::vector<ArgumentScan> scans(static_cast<std::size_t>(count));
        int withEffects = 0;
        for (int index = 0; index < count; ++index) {
          const CXCursor argument = clang_Cursor_getArgument(cursor, static_cast<unsigned>(index));
          ArgumentScan& scan = scans[static_cast<std::size_t>(index)];
          // The argument expression itself, then everything below it.
          (void)VisitArgument(argument, cursor, &scan);
          (void)clang_visitChildren(argument, &VisitArgument, &scan);
          if (!scan.sideEffectCallees.empty()) {
            ++withEffects;
          }
        }
        if (withEffects >= 2) {
          CXFile file = nullptr;
          unsigned line = 0;
          unsigned column = 0;
          clang_getSpellingLocation(clang_getCursorLocation(cursor), &file, &line, &column, nullptr);
          std::string path = file != nullptr ? Take(clang_getFileName(file)) : "?";
          std::ranges::replace(path, '\\', '/');
          std::string text = path + ":" + std::to_string(line) + ":" + std::to_string(column);
          const CXCursor callee = clang_getCursorReferenced(cursor);
          text += " " + (clang_Cursor_isNull(callee) ? std::string("?") : QualifiedName(callee));
          for (int index = 0; index < count; ++index) {
            const ArgumentScan& scan = scans[static_cast<std::size_t>(index)];
            if (scan.sideEffectCallees.empty()) {
              continue;
            }
            text += " | arg" + std::to_string(index) + ":";
            for (const std::string& name : scan.sideEffectCallees) {
              text += " " + name;
            }
          }
          static_cast<std::set<std::string>*>(data)->insert(text);
        }
      }
    }
    return CXChildVisit_Recurse;
  }

  /**
   * A source, and the command that compiles it.
   */
  struct Source
  {
    std::string file;
    std::vector<std::string> words;
  };

  /**
   * The sources of the build in <folder> whose path has one of <parts> in it.
   */
  std::vector<Source> SourcesOf(
    const char* folder,
    const std::vector<std::string_view>& parts
  )
  {
    std::vector<Source> sources;
    CXCompilationDatabase_Error error{};
    const CXCompilationDatabase database = clang_CompilationDatabase_fromDirectory(folder, &error);
    if (error != CXCompilationDatabase_NoError) {
      return sources;
    }
    const CXCompileCommands commands = clang_CompilationDatabase_getAllCompileCommands(database);
    for (unsigned n = 0; n < clang_CompileCommands_getSize(commands); ++n) {
      const CXCompileCommand command = clang_CompileCommands_getCommand(commands, n);
      Source source{Take(clang_CompileCommand_getFilename(command)), {}};
      std::ranges::replace(source.file, '\\', '/');
      const bool wanted = parts.empty() || std::ranges::any_of(parts, [&](const std::string_view part) {
        return source.file.contains(part);
      });
      const bool known = std::ranges::any_of(sources, [&](const Source& other) {
        return other.file == source.file; // the tests compile some of the game's sources again
      });
      if (!wanted || known) {
        continue;
      }
      for (unsigned word = 0; word < clang_CompileCommand_getNumArgs(command); ++word) {
        const std::string each = Take(clang_CompileCommand_getArg(command, word));
        if (each == "-include-pch") { // -Xclang -include-pch -Xclang <file>
          source.words.pop_back();
          word += 2;
          continue;
        }
        // Behind a -- the library's own options would be files, and a precompiled header can be an old one.
        if (each != "--" && !each.starts_with("/Yu") && !each.starts_with("/Fp")) {
          // The library passes over what clang-cl hands on to clang, so it is told the language itself.
          source.words.push_back(each.contains("clang:-std=") ? "/std:c++latest" : each);
        }
      }
      source.words.push_back("-Wno-error"); // the library adds options that clang-cl does not know
      sources.push_back(std::move(source));
    }
    clang_CompileCommands_dispose(commands);
    clang_CompilationDatabase_dispose(database);
    return sources;
  }

  /**
   * Adds the calls of <source> to <calls>. False when it could not be read without an error.
   */
  bool Scan(
    const Source& source,
    std::set<std::string>& calls
  )
  {
    std::vector<const char*> words;
    for (const std::string& word : source.words) {
      words.push_back(word.c_str());
    }
    const CXIndex index = clang_createIndex(0, 0);
    CXTranslationUnit unit = nullptr;
    const CXErrorCode code = clang_parseTranslationUnit2FullArgv(
      index, nullptr, words.data(), static_cast<int>(words.size()), nullptr, 0, CXTranslationUnit_None, &unit
    );
    bool read = code == CXError_Success && unit != nullptr;
    if (!read) {
      std::fprintf(stderr, "%s: clang gave up with code %d\n", source.file.c_str(), static_cast<int>(code));
    } else {
      for (unsigned n = 0; n < clang_getNumDiagnostics(unit); ++n) {
        const CXDiagnostic diagnostic = clang_getDiagnostic(unit, n);
        if (clang_getDiagnosticSeverity(diagnostic) >= CXDiagnostic_Error) {
          read = false;
          std::fprintf(stderr, "%s: %s\n", source.file.c_str(), Take(clang_getDiagnosticSpelling(diagnostic)).c_str());
        }
        clang_disposeDiagnostic(diagnostic);
      }
      (void)clang_visitChildren(clang_getTranslationUnitCursor(unit), &VisitAll, &calls);
      clang_disposeTranslationUnit(unit);
    }
    clang_disposeIndex(index);
    return read;
  }
} // namespace

int main(
  int argc,
  char** argv
)
{
  if (argc < 2) {
    std::fprintf(stderr, "usage: %s <build folder with compile_commands.json> [<part of a path>...]\n", argv[0]);
    return 2;
  }
  const std::vector<Source> sources = SourcesOf(argv[1], {argv + 2, argv + argc});
  if (sources.empty()) {
    std::fprintf(stderr, "%s: compile_commands.json has no source with such a path\n", argv[1]);
    return 2;
  }
  std::filesystem::current_path(argv[1]); // the paths in the commands start there
  std::atomic<std::size_t> next{0};
  std::atomic<std::size_t> failed{0};
  std::mutex lock;
  std::set<std::string> calls; // a call in a header is in many sources
  {
    const std::size_t count = std::max(1u, std::thread::hardware_concurrency());
    std::vector<std::jthread> threads(std::min(sources.size(), count));
    for (std::jthread& thread : threads) {
      thread = std::jthread([&] {
        std::set<std::string> own;
        for (std::size_t n = next++; n < sources.size(); n = next++) {
          failed += Scan(sources[n], own) ? 0 : 1;
        }
        const std::scoped_lock held(lock);
        calls.merge(own);
      });
    }
  }
  for (const std::string& call : calls) {
    std::printf("%s\n", call.c_str());
  }
  std::fprintf(
    stderr, "%zu sources, %zu of them with an error, %zu calls\n", sources.size(), failed.load(), calls.size()
  );
  return failed == 0 ? 0 : 1;
}

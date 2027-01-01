// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (issue #610): the graph of one configured build folder, as the planner of
// `scfa check --plan` reads it. It is made of what the build itself wrote: each build statement with its inputs in
// their order, the includes that the compiler found, and the tests that ctest knows. Nothing here reads a disk or
// starts a program, so each rule has a test with a graph in memory (tests/plan).

#include <cstdint>
#include <expected>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace scfa::plan
{
  /**
   * The version of the snapshot's layout. A reader refuses every other one.
   */
  inline constexpr int kGraphSchema = 1;

  /**
   * One build statement. `inputs` holds the named ones first, then those behind `|`, then what the compiler found.
   */
  struct Edge
  {
    std::string rule;
    std::vector<int> outputs;
    std::vector<int> inputs;
    /**
     * How many of `inputs` the statement names in its own line: for a link, the objects and libraries in order.
     */
    int named = 0;
    /**
     * What must be built first and is no input: it never carries a change.
     */
    std::vector<int> orderOnly;
    /**
     * A digest of the statement's variables (flags, definitions, include folders) with both roots taken out.
     */
    std::uint64_t command = 0;
    /**
     * For a compile: whether the dependency log had its includes. Without them a changed header may reach it.
     */
    bool includesKnown = true;
    /**
     * Folders and files of the checkout that its definitions name: read when the program runs.
     */
    std::vector<int> runtime;
  };

  struct Test
  {
    std::string name;
    /**
     * As ctest starts it: the program, then its arguments, each a node's path where it lies in a root.
     */
    std::vector<std::string> command;
    std::vector<std::string> labels;
    bool disabled = false;
  };

  /**
   * A pattern whose matches CMake looked up while it configured: a file more or less there changes the graph.
   */
  struct Glob
  {
    std::string folder;   // of the checkout, without a slash at its end: the part of the pattern without * and ?
    std::string pattern;  // the rest, with * and ?: folders that each fit one of its parts, then the file's name
    bool recurse = false; // the name is looked for in every folder below
    bool folders = false; // folders that fit count too
    /**
     * What it found when CMake last looked, from the checkout's root. A snapshot does not keep it.
     */
    std::vector<std::string> members;
  };

  /**
   * A changed file, as a line of `git diff --name-status --no-renames` names it.
   */
  struct Change
  {
    char status = 'M'; // A added, M changed, D deleted; a moved file is one D and one A
    std::string path;
  };

  struct Graph
  {
    std::string configuration;
    std::string commit;
    std::string tree;
    /**
     * Paths with `/`: from the checkout's root as they are, from the build folder behind "@build/".
     */
    std::vector<std::string> nodes;
    std::vector<Edge> edges;
    /**
     * The files CMake read to write the build: a change to one of them may change every statement.
     */
    std::vector<int> cmakeInputs;
    std::vector<Glob> globs;
    std::vector<Test> tests;
    /**
     * "<part> <target>" of tests-by-part.txt: which test programs belong to a part of the project.
     */
    std::vector<std::pair<std::string, std::string>> parts;
    /**
     * "<part> <target>" of cmake/settings/parts.cmake: the program that `scfa build <how> <part>` builds here.
     */
    std::vector<std::pair<std::string, std::string>> products;
    /**
     * Inputs that lie in neither root (a compiler's or a system's files): counted, not kept.
     */
    int outside = 0;
    /**
     * What the checkout has that the build folder did not see yet, when the snapshot is of a folder in use.
     */
    std::vector<Change> since;

    [[nodiscard]] int Find(std::string_view path) const;
  };

  /**
   * What `scfa check --plan` reads of a build folder to make a snapshot.
   */
  struct RawBuild
  {
    std::string sourceRoot; // absolute
    std::string buildRoot;  // absolute
    std::string statements; // the build folder's build.ninja
    std::string includes;   // the output of the build tool's `-t deps`
    std::string testsJson;  // of `ctest --show-only=json-v1`
    std::string testFiles;  // every CTestTestfile.cmake of the build folder, one after the other
    std::string globs;      // CMakeFiles/VerifyGlobs.cmake, "" when the build has none
    std::string parts;      // tests-by-part.txt
    std::string products;   // a line "<part> <target>" for each program that a part is built as
  };

  /**
   * The graph of a build folder. The error names what could not be read.
   */
  [[nodiscard]] std::expected<Graph, std::string> ReadBuild(const RawBuild& raw);

  /**
   * The snapshot's text, and a graph from it.
   */
  [[nodiscard]] std::string WriteGraph(const Graph& graph);
  [[nodiscard]] std::expected<Graph, std::string> ReadGraph(const std::string& text);

  /**
   * A path as the graph names it: "" when it lies in neither root.
   */
  [[nodiscard]] std::string NodePath(std::string_view path, std::string_view sourceRoot, std::string_view buildRoot);

  /**
   * FNV-1a over `text`, continued from `seed`.
   */
  [[nodiscard]] std::uint64_t Digest(std::string_view text, std::uint64_t seed = 14695981039346656037ULL);

  /**
   * Whether `name` fits `pattern`, in which * stands for any letters and ? for one.
   */
  [[nodiscard]] bool FitsGlob(std::string_view pattern, std::string_view name);

  /**
   * Whether CMake would find the file `path` of the checkout by `glob`.
   */
  [[nodiscard]] bool Finds(const Glob& glob, std::string_view path);

  /**
   * What a build folder in use says beyond its files. Each path is a node's.
   */
  struct Disk
  {
    /**
     * When the file was last written, in any unit that grows; -1 when it is not there.
     */
    std::function<std::int64_t(const std::string& path)> writtenAt;
    /**
     * The files below a folder of the checkout, and the folders too when `folders` is set.
     */
    std::function<std::vector<std::string>(const std::string& folder, bool recurse, bool folders)> below;
  };

  /**
   * Makes the graph of a build folder in use say no more than the folder knows. A compile whose object is older than
   * one of its inputs loses its includes: the compiler has not read that input's new text. A file that CMake read and
   * that is newer than the build statements, and a file that a pattern of CMake's finds now and did not find then, go
   * into `since`: the statements may be others by now.
   */
  void CheckAgainstDisk(Graph& graph, const Disk& disk);

  /**
   * Sets, for each node, the statement that makes it (-1 for a file of the checkout).
   */
  [[nodiscard]] std::vector<int> Makers(const Graph& graph);

  /**
   * The names by which a build can be asked for the program or library `node`: a target may have several.
   */
  [[nodiscard]] std::map<int, std::vector<std::string>> TargetNames(const Graph& graph);

  /**
   * One difference between the same program in two graphs, in words.
   */
  struct Difference
  {
    std::string what;
    std::string detail;
  };

  /**
   * Compares what links into `target` in two graphs of the same sources: the named inputs in their order, each
   * object's source and each compile's command. Empty when they agree. An object counts as the source it was compiled
   * from, since its own path names the folder of the target that compiled it.
   */
  [[nodiscard]] std::vector<Difference>
  CompareLinks(const Graph& before, const Graph& after, const std::string& target, const std::string& afterTarget);

  /**
   * What a build of one target runs in a folder that has built nothing yet.
   */
  struct Work
  {
    int statements = 0; // every statement it waits for, its own among them; a name for others is none
    int compiles = 0;   // those of them that compile a source
  };

  /**
   * Counts what `target` waits for: its inputs and what must only be built first, and theirs. Two build folders of
   * one commit that link the same may differ in this alone. Nothing when the graph has no such target.
   */
  [[nodiscard]] std::optional<Work> WorkOf(const Graph& graph, const std::string& target);
} // namespace scfa::plan

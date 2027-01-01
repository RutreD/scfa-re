// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// scfa_code_compare <before> <after>: whether the object files of two build folders hold the same machine code. A
// change that only rearranges code leaves it alone, and then no replay has to prove that the simulation is the same.
// The two builds must be without ThinLTO (the `test` and `dev` ones are): with it an object file holds no machine code
// yet. The exit code is 0 when each function has the same code, wherever it moved, 1 when not, and 2 when something
// could not be read.
#include "Compare.h"

#include <algorithm>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <mutex>
#include <print>
#include <thread>

#include "platform/Process.h"

namespace
{
  using namespace scfa::codecompare;
  namespace fs = std::filesystem;

  constexpr const char* kUsage =
    "scfa_code_compare <before> <after> [--filter <text>] [--objdump <llvm-objdump>] [--jobs <n>] [--show <n>]\n"
    "    whether the object files of two build folders hold the same machine code\n"
    "    --filter   only the files whose path holds this text\n"
    "    --objdump  LLVM's llvm-objdump, when it is not in PATH\n"
    "    --jobs     how many files are read at once: 4\n"
    "    --show     how many names of each kind are shown: 60\n";

  struct Options
  {
    std::vector<fs::path> folders;
    std::string filter;
    std::string objdump = "llvm-objdump";
    unsigned jobs = 4;
    unsigned show = 60;
  };

  [[nodiscard]] bool Read(
    const std::vector<std::string>& words,
    Options& options
  )
  {
    const auto number = [](const std::string& text, unsigned& into) {
      const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), into);
      return error == std::errc{} && end == text.data() + text.size();
    };
    for (std::size_t index = 0; index < words.size(); ++index) {
      const std::string& word = words[index];
      if (!word.starts_with("--")) {
        options.folders.emplace_back(word);
        continue;
      }
      if (++index == words.size()) {
        return false;
      }
      const std::string& value = words[index];
      if (word == "--filter") {
        options.filter = value;
      } else if (word == "--objdump") {
        options.objdump = value;
      } else if (word == "--jobs") {
        if (!number(value, options.jobs) || options.jobs == 0 || options.jobs > 256) {
          return false;
        }
      } else if (word != "--show" || !number(value, options.show)) {
        return false;
      }
    }
    return options.folders.size() == 2;
  }

  /**
   * The object files under `folder`, by their path from it.
   */
  [[nodiscard]] std::vector<std::string> ObjectsOf(
    const fs::path& folder,
    const std::string& filter
  )
  {
    std::vector<std::string> objects;
    std::error_code error;
    for (const fs::directory_entry& entry : fs::recursive_directory_iterator(folder, error)) {
      const fs::path& path = entry.path();
      if (path.extension() != ".obj" && path.extension() != ".o") {
        continue;
      }
      std::string name = path.lexically_relative(folder).generic_string();
      if (name.find(filter) != std::string::npos) {
        objects.push_back(std::move(name));
      }
    }
    return objects;
  }

  /**
   * The functions of every object file of `folder`; what could not be read goes to `failures`.
   */
  [[nodiscard]] Build ReadBuild(
    const fs::path& folder,
    const std::vector<std::string>& objects,
    const Options& options,
    std::vector<std::string>& failures
  )
  {
    Build build;
    std::mutex lock;
    std::atomic<std::size_t> next = 0;
    const auto work = [&] {
      for (std::size_t index = next++; index < objects.size(); index = next++) {
        const auto run = platform::process::Run(
          options.objdump,
          {"--disassemble", "--reloc", "--no-show-raw-insn", "--no-leading-addr", (folder / objects[index]).string()},
          std::chrono::minutes(5)
        );
        const Functions functions = run && run->exitCode == 0 ? ReadListing(run->out) : Functions();
        const std::scoped_lock guard(lock);
        if (!run || run->exitCode != 0) {
          failures.push_back(objects[index] + ": " + (run ? run->err.substr(0, 200) : run.error()));
        }
        Add(build, objects[index], functions);
      }
    };
    std::vector<std::jthread> threads;
    for (unsigned index = 0; index < options.jobs; ++index) {
      threads.emplace_back(work);
    }
    threads.clear(); // waits for them
    return build;
  }

  void Show(
    const char* const what,
    const std::vector<std::string>& names,
    const std::size_t most
  )
  {
    std::println("{}: {}", what, names.size());
    for (std::size_t index = 0; index < std::min(most, names.size()); ++index) {
      std::println("   {}", names[index].substr(0, 150));
    }
  }
} // namespace

int main(
  const int argc,
  char** const argv
)
{
  Options options;
  const std::vector<std::string> words(argv + std::min(argc, 1), argv + argc);
  if (!Read(words, options)) {
    std::print("{}", kUsage);
    return words.size() == 1 && words[0] == "--help" ? 0 : 2;
  }
  std::vector<Build> builds;
  std::vector<std::string> failures;
  for (const fs::path& folder : options.folders) {
    const std::vector<std::string> objects = ObjectsOf(folder, options.filter);
    if (objects.empty()) {
      failures.push_back(folder.string() + " has no object files" + (options.filter.empty() ? "" : " like that"));
    }
    builds.push_back(ReadBuild(folder, objects, options, failures));
    std::println("{}: {} object files, {} functions", folder.string(), objects.size(), builds.back().size());
    if (builds.back().empty() && !objects.empty() && failures.empty()) {
      failures.push_back(folder.string() + " holds no machine code: a build with ThinLTO has it in the program only");
    }
  }
  Show("could not be read", failures, options.show);
  const Verdict verdict = Compare(builds[0], builds[1]);
  std::println("the same code in the same place: {}", verdict.same);
  std::println("moved with the same code: {}", verdict.moved);
  std::println("renamed with the same code: {}", verdict.renamed);
  Show("other code", verdict.changed, options.show);
  Show("gone", verdict.gone, options.show);
  Show("new", verdict.added, options.show);
  if (!failures.empty()) {
    std::println("RESULT UNKNOWN");
    return 2;
  }
  std::println("RESULT {}", verdict.Same() ? "SAME" : "DIFFERENT");
  return verdict.Same() ? 0 : 1;
}

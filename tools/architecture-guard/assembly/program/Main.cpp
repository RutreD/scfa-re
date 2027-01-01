// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
//
// https://github.com/Draiget/scfa-re/blob/master/docs/development/architecture-guard/README.md
#include "adapters/inbound/command-line/CommandLine.h"
#include "adapters/outbound/report/TextReport.h"
#include "adapters/outbound/store/FlatBuffersStore.h"
#include "adapters/outbound/store/StoredBytesOnDisk.h"
#include "adapters/outbound/tree/DiskTree.h"
#include "adapters/outbound/tree/FileState.h"
#include "application/outcome/Outcome.h"
#include "application/run/check-project/CheckProject.h"
#include "assembly/readers/AllReaders.h"
#include "assembly/rules/AllRules.h"

#include <exception>
#include <iostream>
#include <optional>
#include <string_view>
#include <vector>

int main(
  const int count,
  char** const words
)
{
  using namespace architecture_guard;
  try {
    const std::vector<std::string_view> said(words + (count > 0 ? 1 : 0), words + count);
    const auto command = CommandOf(said);
    if (!command) {
      std::cerr << kUsage;
      return StatusOf(Result::NotJudged);
    }
    DiskTree tree(command->project, command->explain ? std::vector<std::string>{} : NamesFrom(std::cin));
    StoredBytesOnDisk kept(command->store);
    std::optional<FlatBuffersStore> store;
    // Without a state of the program nobody could tell facts of an older one from its own.
    if (const auto program = StateOfFile(words[0]); !command->store.empty() && !program.empty()) {
      store.emplace(kept, program);
    }
    TextReport report(std::cout);
    CheckProject check({AllRules(), AllReaders(), &tree, store ? &*store : nullptr, &report});
    return Follow(*command, check);
  } catch (const std::exception& why) {
    std::cerr << "architecture-guard: not judged: " << why.what() << '\n';
    return StatusOf(Result::NotJudged);
  }
}

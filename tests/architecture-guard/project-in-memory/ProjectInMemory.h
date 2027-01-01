// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
//
// A project without a disk: files, kept facts and the report in memory, and a run of the check over them.
#pragma once

#include "application/ports/outbound/FactStore.h"
#include "application/ports/outbound/Report.h"
#include "application/ports/outbound/SourceTree.h"
#include "application/run/check-project/CheckProject.h"
#include "assembly/readers/AllReaders.h"
#include "assembly/rules/AllRules.h"
#include "core/model/declaration-text/DeclarationText.h"
#include "core/model/paths/Paths.h"

#include <algorithm>
#include <functional>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace architecture_guard
{
  class TreeInMemory final : public SourceTree
  {
  public:
    /**
     * Writes a file. Its state changes with every writing, as on a disk.
     */
    void Write(
      const std::string& path,
      std::string text
    )
    {
      files_[path] = {std::move(text), std::to_string(++writings_), FileKind::Plain, true};
    }

    void Link(
      const std::string& path
    )
    {
      files_[path] = {{}, {}, FileKind::Link, true};
    }

    void Lock(
      const std::string& path
    )
    {
      files_.at(path).readable = false;
    }

    void Remove(
      const std::string& path
    )
    {
      files_.erase(path);
    }

    /**
     * The tree still names the file, as git does until the removal is staged.
     */
    void RemoveWithoutTelling(
      const std::string& path
    )
    {
      files_.at(path).kind = FileKind::Gone;
    }

    std::string& TextOf(
      const std::string& path
    )
    {
      return files_.at(path).text;
    }

    std::vector<std::string> Names() override
    {
      std::vector<std::string> names;
      for (const auto& [path, file] : files_) {
        names.push_back(path);
      }
      return names;
    }

    FileSight Look(
      const std::string& path
    ) override
    {
      const auto& file = files_.at(path);
      return {file.kind, file.state};
    }

    std::optional<std::string> Text(
      const std::string& path
    ) override
    {
      read.push_back(path);
      const auto file = files_.at(path);
      if (whenRead) {
        whenRead(path);
      }
      return file.readable ? std::optional(file.text) : std::nullopt;
    }

    /**
     * The names of the modules that the tree declares, for a run that asks for all of them.
     */
    std::vector<std::string> Modules() const
    {
      std::vector<std::string> modules;
      for (const auto& [path, file] : files_) {
        std::istringstream words(file.text);
        std::string word;
        std::string name;
        if (LastNameOf(path) == kDeclarationFile && words >> word >> name && word == "module") {
          modules.push_back(name);
        }
      }
      return modules;
    }

    std::vector<std::string> read;                    ///< The files whose text somebody took, in this order.
    std::function<void(const std::string&)> whenRead; ///< What somebody else does meanwhile.

  private:
    struct File
    {
      std::string text;
      std::string state;
      FileKind kind;
      bool readable;
    };

    std::map<std::string, File> files_;
    int writings_ = 0;
  };

  /**
   * The names of a store, kept for the pool of one check when a fact asks for them.
   */
  class NamesOfAStore final : public CountedNames
  {
  public:
    NamesOfAStore(
      const std::vector<std::string>& texts,
      NamePool& pool
    )
      : texts_(texts)
      , pool_(pool)
    {}

    Name Named(
      const FactCell number
    ) override
    {
      return pool_.Keep(texts_[number]);
    }

  private:
    const std::vector<std::string>& texts_;
    NamePool& pool_;
  };

  class StoreInMemory final : public FactStore
  {
  public:
    std::unique_ptr<FactSession> Open(
      NamePool& names,
      FactShelf& facts
    ) override
    {
      return std::make_unique<Session>(*this, names, facts);
    }

    void Keep(
      const std::span<const KeptFile> files,
      const NamePool& names,
      const FactShelf& facts
    ) override
    {
      kept_.clear();
      texts_.clear();
      for (std::uint32_t name = 0; name < names.Size(); ++name) {
        texts_.emplace_back(names.Spelled(Name{name}));
      }
      for (const auto& file : files) {
        auto& kept = kept_[file.path];
        kept.state = file.state;
        for (std::size_t kind = 0; kind < facts.Kinds(); ++kind) {
          facts.At(kind).Write(file.id, kept.cells.emplace_back());
        }
      }
      ++writings;
    }

    bool Holds(
      const std::string& path
    ) const
    {
      return kept_.contains(path);
    }

    int writings = 0;

  private:
    struct Kept
    {
      std::string state;
      std::vector<std::vector<FactCell>> cells; ///< Of each kind on the shelf.
    };

    class Session final : public FactSession
    {
    public:
      Session(
        const StoreInMemory& store,
        NamePool& names,
        FactShelf& facts
      )
        : store_(store)
        , named_(store.texts_, names)
        , facts_(facts)
      {}

      bool Recall(
        const KeptFile& file
      ) override
      {
        const auto kept = store_.kept_.find(file.path);
        if (kept == store_.kept_.end() || kept->second.state != file.state) {
          return false;
        }
        for (std::size_t kind = 0; kind < facts_.Kinds(); ++kind) {
          facts_.At(kind).Take(file.id, kept->second.cells[kind], named_);
        }
        return true;
      }

    private:
      const StoreInMemory& store_;
      NamesOfAStore named_;
      FactShelf& facts_;
    };

    std::vector<std::string> texts_; ///< What a name in the cells counts.
    std::map<std::string, Kept> kept_;
  };

  /**
   * Takes down how often it was called, and nothing else.
   */
  class CountingReport final : public Report
  {
  public:
    void Tell(
      const Outcome&,
      std::span<const Rule>
    ) override
    {
      ++told;
    }

    void Explain(
      std::span<const Rule>
    ) override
    {
      ++explained;
    }

    int told = 0;
    int explained = 0;
  };

  /**
   * A run with the program's own rules and readers, unless others are given.
   */
  struct RunInMemory
  {
    TreeInMemory tree;
    StoreInMemory store;
    CountingReport report;
    std::vector<Rule> rules = AllRules();
    std::vector<const LanguageReader*> readers = AllReaders();

    /**
     * Asks for every module that is there.
     */
    Outcome Check()
    {
      return Check(tree.Modules());
    }

    Outcome Check(
      const std::vector<std::string>& needed
    )
    {
      tree.read.clear();
      return CheckProject({rules, readers, &tree, &store, &report}).Check(needed);
    }

    /**
     * The same without anything kept from an earlier run.
     */
    Outcome CheckAnew()
    {
      return CheckAnew(tree.Modules());
    }

    Outcome CheckAnew(
      const std::vector<std::string>& needed
    )
    {
      tree.read.clear();
      return CheckProject({rules, readers, &tree, nullptr, &report}).Check(needed);
    }
  };

  /**
   * The findings as `file:line refusal subject > object`, for a comparison that shows what differs.
   */
  inline std::vector<std::string> LinesOf(
    const Outcome& outcome
  )
  {
    std::vector<std::string> lines;
    for (const auto& finding : outcome.findings) {
      lines.push_back(
        finding.file + ":" + std::to_string(finding.line) + " " + finding.refusal + " " + finding.subject + " > " +
        finding.object
      );
    }
    return lines;
  }
} // namespace architecture_guard

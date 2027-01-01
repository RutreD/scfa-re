// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "application/run/gather/Gather.h"

#include "core/facts/kinds/declaration-lines/DeclarationLineFact.h"
#include "core/model/declaration-text/DeclarationText.h"
#include "core/model/paths/Paths.h"

#include <algorithm>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>

namespace architecture_guard
{
  namespace
  {
    /**
     * Reads each file at most once, however many modules it belongs to. Made when each reader has laid its tables.
     */
    class FileFacts
    {
    public:
      FileFacts(
        SourceTree& tree,
        const std::span<const LanguageReader* const> readers,
        FactStore* const store,
        Gathered& gathered,
        Outcome& outcome
      )
        : tree_(tree)
        , readers_(readers)
        , store_(store)
        , recalled_(store == nullptr ? nullptr : store->Open(gathered.names, gathered.facts))
        , gathered_(gathered)
        , outcome_(outcome)
      {}

      /**
       * The file with its facts on the shelf. Without a number when it is gone.
       */
      std::pair<FileKind, ModuleFile> Of(
        const std::string& path
      )
      {
        if (const auto known = known_.find(path); known != known_.end()) {
          return known->second;
        }
        const auto sight = tree_.Look(path);
        const bool isRead = std::ranges::any_of(readers_, [&](const LanguageReader* each) {
          return each->Reads(path);
        });
        const FileId id{static_cast<std::uint32_t>(files_.size())};
        const ModuleFile file{path, id, sight.kind == FileKind::Link, isRead};
        ++outcome_.counts.looked;
        files_.push_back({path, sight.state, file.id});
        if (sight.kind == FileKind::Plain && file.read) {
          Fill(files_.back(), sight);
        }
        return known_.emplace(path, std::pair{sight.kind, file}).first->second;
      }

      void Keep()
      {
        if (store_ != nullptr && outcome_.counts.read != 0) {
          std::erase_if(files_, [](const KeptFile& file) {
            return file.state.empty();
          });
          store_->Keep(files_, gathered_.names, gathered_.facts);
        }
      }

    private:
      void Fill(
        KeptFile& file,
        const FileSight& sight
      )
      {
        if (recalled_ != nullptr && !file.state.empty() && recalled_->Recall(file)) {
          return;
        }
        ++outcome_.counts.read;
        const auto text = tree_.Text(file.path);
        if (!text || text->contains('\0')) { // no text of ours: UTF-16, or no text at all
          outcome_.hindrances.push_back({Obstacle::UnreadFile, file.path});
          file.state.clear();
          return;
        }
        for (const auto* reader : readers_) { // each finds facts of its own kinds
          if (reader->Reads(file.path)) {
            reader->Read(*text, file.id, gathered_.names, gathered_.facts);
          }
        }
        if (tree_.Look(file.path) != sight) {
          file.state.clear(); // somebody wrote it meanwhile: the text may be of either state
        }
      }

      SourceTree& tree_;
      std::span<const LanguageReader* const> readers_;
      FactStore* store_;
      std::unique_ptr<FactSession> recalled_; ///< Null without a store.
      Gathered& gathered_;
      Outcome& outcome_;
      std::vector<KeptFile> files_; ///< Its places are the numbers of the files.
      std::unordered_map<std::string, std::pair<FileKind, ModuleFile>> known_;
    };

    Declaration DeclarationOf(
      const std::string& path,
      const FileId file,
      const Gathered& gathered
    )
    {
      std::vector<DeclarationLine> lines;
      for (const auto& line : gathered.facts.Of<DeclarationLineFact>(file)) {
        lines.push_back({gathered.names.Spelled(line.text), line.line});
      }
      return DeclarationFrom(path, lines);
    }
  } // namespace

  Gathered Gather(
    SourceTree& tree,
    const std::span<const LanguageReader* const> readers,
    FactStore* const store,
    Outcome& outcome
  )
  {
    Gathered gathered;
    for (const auto* reader : readers) {
      reader->Lay(gathered.facts);
    }
    const auto names = tree.Names();
    outcome.counts.listed = names.size();
    FileFacts facts(tree, readers, store, gathered, outcome);
    for (const auto& name : names) {
      if (LastNameOf(name) != kDeclarationFile) {
        if (IsSameButForCase(LastNameOf(name), kDeclarationFile) && tree.Look(name).kind != FileKind::Gone) {
          outcome.hindrances.push_back({Obstacle::MisspelledDeclaration, name});
        }
        continue;
      }
      const auto [kind, file] = facts.Of(name);
      if (kind != FileKind::Gone) {
        gathered.modules.push_back({DeclarationOf(name, file.id, gathered), {}});
      }
    }
    for (auto& module : gathered.modules) {
      for (const auto& name : names) {
        if (name == module.declaration.file || !LiesBelow(name, module.declaration.root)) {
          continue;
        }
        if (auto [kind, file] = facts.Of(name); kind != FileKind::Gone) {
          module.files.push_back(std::move(file));
        }
      }
    }
    facts.Keep();
    return gathered;
  }
} // namespace architecture_guard

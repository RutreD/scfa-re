// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "core/evidence/ModuleEvidence.h"

#include "core/facts/kinds/definitions/DefinitionFact.h"
#include "core/facts/kinds/hand-links/HandLinkFact.h"
#include "core/facts/kinds/includes/IncludeFact.h"
#include "core/facts/kinds/types/TypeFact.h"
#include "core/model/paths/Paths.h"

#include <algorithm>
#include <string>
#include <string_view>
#include <utility>

namespace architecture_guard
{
  namespace
  {
    std::size_t FileAt(
      const std::vector<ModuleFile>& files,
      const std::string_view path
    )
    {
      const auto file = std::ranges::lower_bound(files, path, {}, &ModuleFile::path);
      return file != files.end() && file->path == path ? static_cast<std::size_t>(file - files.begin()) : kNone;
    }

    /**
     * Whether the last steps of `path` are `end`. Some systems find a file whatever the size of its letters.
     */
    bool EndsSo(
      const std::string_view path,
      const std::string_view end
    )
    {
      return path.size() >= end.size() && (path.size() == end.size() || path[path.size() - end.size() - 1] == '/') &&
        IsSameButForCase(path.substr(path.size() - end.size()), end);
    }

    /**
     * The steps of `path` that every search path keeps: none of `.` and `..`, and `/` for `\`.
     */
    std::string LastSteps(
      const std::string_view path
    )
    {
      std::string last(path);
      std::ranges::replace(last, '\\', '/');
      if (last.starts_with('/')) {
        return last; // no search path stands before it
      }
      const auto written = std::exchange(last, {});
      for (std::size_t at = 0; at < written.size();) {
        const auto end = std::min(written.find('/', at), written.size());
        const auto step = std::string_view(written).substr(at, end - at);
        at = end + 1;
        if (step == "..") {
          last.resize(FolderOf(last).size());
        } else if (!step.empty() && step != ".") {
          last += last.empty() ? "" : "/";
          last += step;
        }
      }
      return last;
    }

    /**
     * The files of a module by their last names in small letters, so that an include asks only those of its own name.
     */
    class FilesByName
    {
    public:
      explicit FilesByName(
        const std::vector<ModuleFile>& files
      )
        : files_(files)
      {
        named_.reserve(files.size());
        for (std::size_t file = 0; file < files.size(); ++file) {
          named_.emplace_back(InSmallLetters(LastNameOf(files[file].path)), file);
        }
        std::ranges::sort(named_);
      }

      /**
       * Calls `take` with each file whose path ends in `end`, in the order of their paths.
       */
      void EachThatEndsSo(
        const std::string_view end,
        const auto& take
      ) const
      {
        for (const auto& [name, file] :
             std::ranges::equal_range(named_, InSmallLetters(LastNameOf(end)), {}, &Named::first)) {
          if (EndsSo(files_[file].path, end)) {
            take(file);
          }
        }
      }

    private:
      using Named = std::pair<std::string, std::size_t>;

      const std::vector<ModuleFile>& files_;
      std::vector<Named> named_;
    };

    /**
     * What an include leads to. Fills `fits` with the files of the module that it can mean, the likeliest first.
     */
    Reach Led(
      const ModuleEvidence& module,
      const FilesByName& byName,
      const ModuleFile& from,
      const std::string_view path,
      const bool angled,
      std::vector<std::size_t>& fits
    )
    {
      fits.clear();
      if (path.empty()) {
        return Reach::Unreadable;
      }
      const auto take = [&](const std::size_t file) {
        if (!std::ranges::contains(fits, file)) {
          fits.push_back(file);
        }
      };
      const auto look = [&](const std::string_view folder) {
        const auto joined = JoinedPath(folder, path);
        if (const auto file = joined ? FileAt(module.files, *joined) : kNone; file != kNone) {
          take(file);
        }
      };
      // From the folder of the file, but for `<>`, from the module's root, and from each folder above that.
      if (!angled) {
        look(FolderOf(from.path));
        if (!fits.empty()) {
          return Reach::OwnFile; // every compiler looks beside the file first
        }
      }
      for (std::string_view folder = module.declaration.root;; folder = FolderOf(folder)) {
        look(folder);
        if (folder.empty()) {
          break;
        }
      }
      const bool isWhole = !fits.empty();
      byName.EachThatEndsSo(LastSteps(path), take); // the order of the search paths decides between them
      if (!isWhole) {
        return fits.empty() ? Reach::Outside : Reach::Shortened;
      }
      return fits.size() == 1 ? Reach::OwnFile : Reach::Unclear;
    }

    struct Defined
    {
      Name name;
      std::size_t part;
      bool type;
      bool byBrackets;
    };

    /**
     * What the module's files define of all that they declare by hand, by its name.
     */
    std::vector<Defined> DefinedOfTheDeclared(
      const ModuleEvidence& module
    )
    {
      std::vector<Name> asked;
      for (const auto& file : module.files) {
        for (const auto& link : module.facts.Of<HandLinkFact>(file.id)) {
          asked.push_back(link.what);
          asked.push_back(link.whole);
        }
        for (const auto& type : module.facts.Of<TypeFact>(file.id)) {
          if (!type.defined) {
            asked.push_back(type.name);
          }
        }
      }
      std::ranges::sort(asked);
      std::vector<Defined> all;
      for (const auto& file : module.files) {
        if (asked.empty() || file.part == kNone) {
          continue;
        }
        for (const auto& definition : module.facts.Of<DefinitionFact>(file.id)) {
          if (std::ranges::binary_search(asked, definition.name)) {
            all.push_back({definition.name, file.part, false, definition.byBrackets});
          }
        }
        for (const auto& type : module.facts.Of<TypeFact>(file.id)) {
          if (type.defined && std::ranges::binary_search(asked, type.name)) {
            all.push_back({type.name, file.part, true, false});
          }
        }
      }
      std::ranges::stable_sort(all, {}, &Defined::name);
      return all;
    }

    /**
     * The part that defines what goes by either of `names`: `from` itself, else one that it may use, else any other
     * one, else kNone.
     */
    std::size_t OwnerOf(
      const ModuleEvidence& module,
      const std::vector<Defined>& defined,
      const std::pair<Name, Name> names,
      const bool type,
      const bool byBrackets,
      const std::size_t from
    )
    {
      const auto rank = [&](const std::size_t part) {
        const auto isUsed = [&] {
          return Permits(module.declaration, from, "use", module.declaration.parts[part].folder);
        };
        return part == kNone ? 0 : part == from ? 3 : isUsed() ? 2 : 1;
      };
      std::size_t owner = kNone;
      for (const auto name : {names.first, names.second}) {
        for (const auto& each : std::ranges::equal_range(defined, name, {}, &Defined::name)) {
          const bool fits = each.type == type && (byBrackets || !each.byBrackets);
          if (fits && rank(each.part) > rank(owner)) {
            owner = each.part;
          }
        }
      }
      return owner;
    }
  } // namespace

  ModuleEvidence EvidenceOf(
    const Declaration& declaration,
    const std::span<const Word> words,
    const NamePool& names,
    const FactShelf& facts,
    std::vector<ModuleFile> files
  )
  {
    ModuleEvidence module{declaration, words, names, facts, std::move(files), {}, {}, {}};
    std::ranges::sort(module.files, {}, &ModuleFile::path);
    for (auto& file : module.files) {
      file.part = PartIn(declaration, FolderOf(InModule(declaration, file.path)));
    }
    const FilesByName byName(module.files);
    std::vector<std::size_t> fits;
    for (std::size_t from = 0; from < module.files.size(); ++from) {
      const auto& file = module.files[from];
      if (file.part == kNone) {
        continue; // it has no permissions to judge its includes by, and is refused for its place
      }
      for (const auto& include : facts.Of<IncludeFact>(file.id)) {
        const auto reach = Led(module, byName, file, names.Spelled(include.path), include.angled, fits);
        if (reach == Reach::OwnFile || reach == Reach::Unclear) {
          for (const auto each : fits) {
            module.fits.push_back({module.inclusions.size(), each});
          }
        }
        module.inclusions.push_back({from, fits.empty() ? kNone : fits.front(), include.path, include.line, reach});
      }
    }
    const auto defined = DefinedOfTheDeclared(module);
    for (std::size_t from = 0; from < module.files.size(); ++from) {
      const auto& file = module.files[from];
      if (file.part == kNone) {
        continue;
      }
      for (const auto& link : facts.Of<HandLinkFact>(file.id)) {
        const auto owner = OwnerOf(module, defined, {link.what, link.whole}, false, !link.function, file.part);
        if (owner != file.part) {
          module.outsideLinks.push_back({from, link.what, link.line, link.named, owner});
        }
      }
      for (const auto& type : facts.Of<TypeFact>(file.id)) {
        const auto owner =
          type.defined ? kNone : OwnerOf(module, defined, {type.name, type.name}, true, false, file.part);
        if (owner != kNone && owner != file.part) { // a type from outside brings no code by its name alone
          module.outsideLinks.push_back({from, type.name, type.line, true, owner});
        }
      }
    }
    return module;
  }
} // namespace architecture_guard

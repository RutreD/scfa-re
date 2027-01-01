// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "update/FaArchive.h"

#include <algorithm>
#include <fstream>
#include <map>
#include <system_error>
#include <utility>
#include <vector>

#include "update/Utf8Path.h"

namespace
{
  namespace fs = std::filesystem;
  using scfa::update::ArchiveEntries;
  using scfa::update::FaUnpack;
  using scfa::update::FaUnpackHooks;

  [[nodiscard]] char LowerAscii(
    const char c
  ) noexcept
  {
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
  }

  /**
   * Whether two names are the same in any case, as Windows, where Forged Alliance's files come from, sees them.
   */
  [[nodiscard]] bool SameName(
    const std::string_view a,
    const std::string_view b
  ) noexcept
  {
    return std::ranges::equal(a, b, [](const char x, const char y) {
      return LowerAscii(x) == LowerAscii(y);
    });
  }

  /**
   * Whether `place` is a .scd file right in gamedata, where Forged Alliance's game data lies.
   */
  [[nodiscard]] bool IsGameData(
    const scfa::update::FaPlace& place
  ) noexcept
  {
    constexpr std::string_view kScd = ".scd";
    const std::string_view name = place.rest;
    return place.folder == "gamedata" && name.find('/') == std::string_view::npos && name.size() > kScd.size() &&
      SameName(name.substr(name.size() - kScd.size()), kScd);
  }

  /**
   * The folder below the unpack folder that a root's files go to: a plain name, the same for the root on every run.
   */
  [[nodiscard]] std::string RootFolder(
    const std::string_view root
  )
  {
    std::uint64_t hash = 14695981039346656037ull; // FNV-1a, 64 bits
    for (const char c : root) {
      hash = (hash ^ static_cast<unsigned char>(c)) * 1099511628211ull;
    }
    static constexpr char kDigits[] = "0123456789abcdef";
    std::string name = "root-";
    for (int shift = 60; shift >= 0; shift -= 4) {
      name += kDigits[(hash >> shift) & 0xF];
    }
    return name;
  }

  /**
   * What the archive held of one root.
   */
  struct Root
  {
    std::size_t order = 0;    ///< the roots before it: of two with as much game data, the first wins
    std::size_t gameData = 0; ///< .scd files right in its gamedata
    std::string encrypted;    ///< the first of its files that needs a password
  };

  [[nodiscard]] FaUnpack Ended(
    const FaUnpack::End end,
    std::string reason = {},
    const std::uint64_t bytes = 0
  )
  {
    FaUnpack result;
    result.end = end;
    result.reason = std::move(reason);
    result.bytes = bytes;
    return result;
  }

  /**
   * The current entry's data into `file`, `size` bytes if the archive says. A file cut short is removed.
   */
  [[nodiscard]] std::optional<FaUnpack> WriteEntry(
    ArchiveEntries& entries,
    const fs::path& file,
    const std::optional<std::uint64_t> size,
    const std::span<char> buffer,
    const FaUnpackHooks& hooks
  )
  {
    std::error_code error;
    fs::create_directories(file.parent_path(), error);
    if (error) {
      return Ended(
        FaUnpack::End::kFailed, "can't make " + moho::PathToUtf8(file.parent_path()) + ": " + error.message()
      );
    }
    std::optional<FaUnpack> end;
    std::optional<std::uint64_t> refused; // a write failed: the bytes the whole file needs
    std::uint64_t written = 0;
    {
      std::ofstream out(file, std::ios::binary | std::ios::trunc);
      if (!out) {
        refused = size.value_or(0);
      }
      while (!end && !refused) {
        const std::expected<std::size_t, std::string> read = entries.Read(buffer);
        if (!read) {
          end = Ended(FaUnpack::End::kFailed, read.error());
        } else if (*read == 0) {
          out.close(); // the last bytes leave the stream's buffer here, where a full device may refuse them
          if (!out) {
            refused = std::max(size.value_or(0), written);
          }
          break;
        } else if (!out.write(buffer.data(), static_cast<std::streamsize>(*read))) {
          refused = std::max(size.value_or(0), written + *read);
        } else {
          written += *read;
          if (!hooks.goOn()) {
            end = Ended(FaUnpack::End::kStopped);
          }
        }
      }
    }
    if (!end && !refused) {
      return std::nullopt;
    }
    fs::remove(file, error);
    if (refused) {
      // Asked with the file gone: the room it took is free again, and a next run writes all of it.
      const std::uint64_t room = hooks.room();
      return room < *refused ? Ended(FaUnpack::End::kNoRoom, {}, *refused - room)
                             : Ended(FaUnpack::End::kFailed, "unwritable: " + moho::PathToUtf8(file));
    }
    return end;
  }
} // namespace

std::optional<scfa::update::FaPlace> scfa::update::FaPlaceOf(
  const std::string_view path
)
{
  if (path.empty() || path.front() == '/' || path.front() == '\\') {
    return std::nullopt;
  }
  FaPlace place;
  for (std::size_t start = 0; start <= path.size();) {
    const std::size_t stop = std::min(path.find_first_of("/\\", start), path.size());
    const std::string_view part = path.substr(start, stop - start);
    start = stop + 1;
    if (part.empty() || part == ".") {
      continue;
    }
    // A drive ("C:") or, on Windows, a file's stream ("a:b") would lead the path out of the folder it is written to.
    if (part == ".." || part.find(':') != std::string_view::npos) {
      return std::nullopt;
    }
    if (place.folder.empty()) {
      const auto folder = std::ranges::find_if(kFaFolders, [part](const std::string_view name) {
        return SameName(part, name);
      });
      if (folder != kFaFolders.end()) {
        place.folder = *folder;
        continue;
      }
    }
    std::string& into = place.folder.empty() ? place.root : place.rest;
    if (!into.empty()) {
      into += '/';
    }
    into += part;
  }
  if (place.folder.empty() || place.rest.empty()) {
    return std::nullopt;
  }
  return place;
}

scfa::update::FaUnpack scfa::update::UnpackFa(
  ArchiveEntries& entries,
  const std::filesystem::path& part,
  const FaUnpackHooks& hooks
)
{
  std::map<std::string, Root, std::less<>> roots;
  std::vector<char> buffer(std::size_t{1} << 20);
  for (;;) {
    if (!hooks.goOn()) {
      return Ended(FaUnpack::End::kStopped);
    }
    std::expected<std::optional<ArchiveEntries::Entry>, ArchiveEntries::Failure> next = entries.Next();
    if (!next) {
      ArchiveEntries::Failure& failure = next.error();
      return Ended(failure.encrypted ? FaUnpack::End::kEncrypted : FaUnpack::End::kFailed, std::move(failure.reason));
    }
    if (!next->has_value()) {
      break;
    }
    const ArchiveEntries::Entry& entry = **next;
    std::optional<FaPlace> place = entry.file ? FaPlaceOf(entry.path) : std::nullopt;
    if (!place) {
      continue;
    }
    const auto [at, added] = roots.try_emplace(place->root);
    Root& root = at->second;
    if (added) {
      root.order = roots.size() - 1;
    }
    if (IsGameData(*place)) {
      ++root.gameData;
    }
    if (entry.encrypted) {
      if (root.encrypted.empty()) {
        root.encrypted = entry.path;
      }
      continue;
    }

    const fs::path file = part / RootFolder(place->root) / place->folder / moho::PathFromUtf8(place->rest);
    std::uint64_t there = 0; // the bytes of a file there from an earlier run
    if (std::error_code error; fs::is_regular_file(file, error)) {
      there = fs::file_size(file, error);
      if (error) {
        there = 0;
      } else if (entry.size == there) {
        continue; // in already
      }
    }
    if (entry.size) {
      const std::uint64_t needed = *entry.size - std::min(there, *entry.size); // the file there is written over
      if (const std::uint64_t room = hooks.room(); room < needed) {
        return Ended(FaUnpack::End::kNoRoom, {}, needed - room);
      }
    }
    if (std::optional<FaUnpack> end = WriteEntry(entries, file, entry.size, buffer, hooks)) {
      return std::move(*end);
    }
  }

  const std::pair<const std::string, Root>* best = nullptr;
  for (const auto& candidate : roots) {
    const Root& root = candidate.second;
    if (
      root.gameData > 0 &&
      (best == nullptr || root.gameData > best->second.gameData ||
       (root.gameData == best->second.gameData && root.order < best->second.order))
    ) {
      best = &candidate;
    }
  }
  if (best == nullptr) {
    return Ended(FaUnpack::End::kNotFa);
  }
  if (!best->second.encrypted.empty()) {
    return Ended(FaUnpack::End::kEncrypted, best->second.encrypted);
  }
  FaUnpack done = Ended(FaUnpack::End::kDone);
  done.folder = part / RootFolder(best->first);
  return done;
}

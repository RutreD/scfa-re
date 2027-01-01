// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/app/FetchedFiles.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <optional>
#include <string_view>
#include <system_error>
#include <utility>

#include "platform/PlatformDefines.h"
#include "update/Utf8Path.h"
#if SCFA_PLATFORM_ANDROID // setxattr, for the mark Android's storage manager reads
#include <sys/xattr.h>
#endif

namespace
{
  /**
   * In a folder of the cache: how many files Install left there (Whole).
   */
  constexpr const char* kWholeFile = ".whole";

  /**
   * The files in `folder` and below, without that one.
   */
  std::size_t CountFiles(
    const std::filesystem::path& folder
  )
  {
    std::size_t files = 0;
    std::error_code error;
    for (std::filesystem::recursive_directory_iterator it(folder, error), end; !error && it != end;
         it.increment(error)) {
      std::error_code ignored;
      files += it->is_regular_file(ignored) && it->path().filename() != kWholeFile ? 1 : 0;
    }
    return files;
  }

  /**
   * Whether FAF's init file mounts the file at `path` of a map or mod somewhere else than in its folder.
   */
  bool MountedElsewhere(
    std::string path
  )
  {
    std::ranges::transform(path, path.begin(), [](const unsigned char c) {
      return c == '\\' ? '/' : static_cast<char>(std::tolower(c));
    });
    for (const std::string_view top : {"sounds/", "movies/", "custom-strategic-icons/", "custom-strategic-icons.scd"}) {
      if (path.starts_with(top)) {
        return true;
      }
    }
    return false;
  }

  /**
   * `<Documents>/<another name>/<Company>/<Product>`: the folders beside `product`'s that are the game's too.
   */
  std::vector<std::filesystem::path> OtherNames(
    const std::filesystem::path& product
  )
  {
    namespace fs = std::filesystem;
    const fs::path below = product.parent_path().filename() / product.filename();
    std::vector<fs::path> found;
    std::error_code error;
    for (fs::directory_iterator it(product.parent_path().parent_path().parent_path(), error), end; !error && it != end;
         it.increment(error)) {
      const fs::path other = it->path() / below;
      // A link the player made between two of the names is one folder, not another.
      if (std::error_code none; fs::is_directory(other, none) && !fs::equivalent(other, product, none)) {
        found.push_back(other);
      }
    }
    return found;
  }

  /**
   * The files in `folder` and below.
   */
  std::vector<std::filesystem::path> FilesBelow(
    const std::filesystem::path& folder
  )
  {
    std::vector<std::filesystem::path> files;
    std::error_code error;
    for (std::filesystem::recursive_directory_iterator it(folder, error), end; !error && it != end;
         it.increment(error)) {
      if (std::error_code ignored; it->is_regular_file(ignored)) {
        files.push_back(it->path());
      }
    }
    return files;
  }

  /**
   * Takes `folder` away if nothing but empty folders is in it.
   */
  void RemoveEmpty(
    const std::filesystem::path& folder
  )
  {
    std::vector<std::filesystem::path> inside;
    std::error_code error;
    for (std::filesystem::directory_iterator it(folder, error), end; !error && it != end; it.increment(error)) {
      if (std::error_code ignored; it->is_directory(ignored) && !it->is_symlink(ignored)) {
        inside.push_back(it->path());
      }
    }
    std::ranges::for_each(inside, RemoveEmpty);
    std::filesystem::remove(folder, error); // refuses one that isn't empty
  }

  /**
   * Whether `a` and `b` are one file's copies: as long, and written at the same time.
   */
  bool SameFile(
    const std::filesystem::path& a,
    const std::filesystem::path& b
  )
  {
    std::error_code sizeA, sizeB, timeA, timeB;
    return std::filesystem::file_size(a, sizeA) == std::filesystem::file_size(b, sizeB) &&
      std::filesystem::last_write_time(a, timeA) == std::filesystem::last_write_time(b, timeB) && !sizeA && !sizeB &&
      !timeA && !timeB;
  }

  bool HasFolder(
    const std::filesystem::path& folder,
    const std::string& name
  )
  {
    std::error_code error;
    return std::filesystem::is_directory(folder / moho::PathFromUtf8(name), error);
  }

  /**
   * A copy of `file` with its time, for a name in `folder`.
   */
  std::expected<platform::NewFile, std::error_code> CopyInto(
    const std::filesystem::path& file,
    const std::filesystem::path& folder
  )
  {
    auto copy = platform::NewFile::In(folder);
    if (copy) {
      std::error_code failed;
      std::filesystem::copy_file(file, copy->Part(), std::filesystem::copy_options::overwrite_existing, failed);
      if (failed) {
        return std::unexpected(failed);
      }
      const auto written = std::filesystem::last_write_time(file, failed);
      std::filesystem::last_write_time(copy->Part(), written, failed); // the lists show a replay's time
    }
    return copy;
  }

  /**
   * NotNeeded: it is there already, or both names are taken.
   */
  enum class Brought : std::uint8_t
  {
    Yes,
    NotNeeded,
    Failed,
  };

  /**
   * Gives `file`, or with `keep` a copy of it, the first of the two names that is free, also when another program takes
   * one meanwhile.
   */
  Brought Bring(
    const std::filesystem::path& file,
    const std::array<std::filesystem::path, 2>& names,
    const bool keep
  )
  {
    std::optional<platform::NewFile> copy;
    for (const std::filesystem::path& name : names) {
      if (std::error_code error; !std::filesystem::exists(name, error)) {
        if (keep && !copy) {
          auto made = CopyInto(file, name.parent_path());
          if (!made) {
            return Brought::Failed;
          }
          copy.emplace(std::move(*made));
        }
        const auto named = keep ? copy->Publish(name) : platform::RenameToFree(file, name);
        if (!named || *named) {
          return named ? Brought::Yes : Brought::Failed;
        }
      }
      if (keep && &name == &names.front() && SameFile(file, name)) {
        return Brought::NotNeeded; // copied by a start that ended before the note
      }
    }
    return Brought::NotNeeded;
  }
} // namespace

const std::filesystem::path& moho::fetched::Place(
  const Folders& folders,
  const std::vector<std::string>& files,
  const bool forGame
)
{
  return !forGame || std::ranges::any_of(files, MountedElsewhere) ? folders.own : folders.cache;
}

std::filesystem::path moho::fetched::Find(
  const Folders& folders,
  const std::string& name
)
{
  const bool cached = !HasFolder(folders.own, name) && HasFolder(folders.cache, name);
  return (cached ? folders.cache : folders.own) / PathFromUtf8(name);
}

std::vector<std::filesystem::path> moho::fetched::BringBack(
  const std::filesystem::path& vault
)
{
  namespace fs = std::filesystem;
  std::vector<fs::path> found;
  for (const fs::path& other : OtherNames(vault)) {
    for (const char* const kind : {"maps", "mods"}) {
      std::error_code none; // most have neither
      for (fs::directory_iterator own(other / kind, none), last; !none && own != last; own.increment(none)) {
        if (std::error_code ignored; own->is_directory(ignored)) {
          found.push_back(own->path());
        }
      }
    }
  }
  std::vector<fs::path> moved;
  for (const fs::path& folder : found) {
    const fs::path target = vault / folder.parent_path().filename() / folder.filename();
    std::error_code failed;
    if (fs::exists(target, failed) || failed) {
      continue;
    }
    fs::create_directories(target.parent_path(), failed);
    fs::rename(folder, target, failed);
    if (!failed) {
      moved.push_back(target);
    }
  }
  return moved;
}

std::size_t moho::fetched::BringSaves(
  const std::filesystem::path& documents,
  const bool keep
)
{
  namespace fs = std::filesystem;
  std::size_t brought = 0;
  for (const fs::path& other : OtherNames(documents)) {
    const fs::path games = other.parent_path().parent_path();
    RemoveEmpty(other);
    const fs::path note = other / "scfa-re.txt";
    std::error_code error;
    if (keep && fs::exists(note, error)) {
      continue;
    }
    bool whole = true;
    for (const fs::path& file : FilesBelow(other)) {
      const fs::path name = file.lexically_relative(other);
      const fs::path kind = *name.begin();
      if (keep ? kind != "replays" && kind != "savegames" : kind == "maps" || kind == "mods") {
        continue; // the maps and mods are BringBack's
      }
      const fs::path wanted = documents / name;
      const fs::path second = wanted.parent_path() /
        PathFromUtf8(PathToUtf8(file.stem()) + " (" + PathToUtf8(games.filename()) + ")" +
                     PathToUtf8(file.extension()));
      fs::create_directories(wanted.parent_path(), error);
      switch (Bring(file, {wanted, second}, keep)) {
      case Brought::Yes:
        ++brought;
        break;
      case Brought::Failed:
        whole = false;
        break;
      case Brought::NotNeeded:
        break;
      }
    }
    if (!keep) {
      RemoveEmpty(other);
    } else if (whole && fs::is_directory(other, error)) {
      std::ofstream(note, std::ios::binary)
        << "scfa-re copied the replays and saved games here to this folder, which it uses in every language now:\r\n"
        << PathToUtf8(documents) << "\r\n\r\nThe original game still uses the folder this note is in.\r\n";
    }
    if (!fs::exists(other, error)) {
      fs::remove(games / documents.parent_path().filename(), error); // these two only when they are empty
      fs::remove(games, error);
    }
  }
  return brought;
}

bool moho::fetched::Cached(
  const Folders& folders,
  const std::filesystem::path& folder
)
{
  return folders.cache != folders.own && folder.parent_path() == folders.cache;
}

std::expected<std::filesystem::path, std::string> moho::fetched::Install(
  const std::vector<scfa::online::ZipEntry>& entries,
  const std::string& root,
  const Folders& folders,
  const bool forGame
)
{
  std::vector<std::string> files; // each entry's path in the folder, empty for a folder
  for (const scfa::online::ZipEntry& entry : entries) {
    std::string name = entry.name.substr(root.size() + 1);
    std::ranges::replace(name, '\\', '/');
    files.push_back(name.ends_with("/") ? std::string() : std::move(name));
  }
  const std::filesystem::path& into = Place(folders, files, forGame);
  std::error_code error;
  std::filesystem::create_directories(into, error);
  const std::filesystem::path part = into / PathFromUtf8(root + ".part");
  std::filesystem::remove_all(part, error);
  for (std::size_t i = 0; i < files.size(); ++i) {
    if (files[i].empty()) {
      continue;
    }
    const std::filesystem::path file = part / PathFromUtf8(files[i]);
    std::filesystem::create_directories(file.parent_path(), error);
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out.write(entries[i].data.data(), static_cast<std::streamsize>(entries[i].data.size()));
    out.close(); // a full disk may refuse just the last bytes, which leave the buffer only here
    if (!out) {
      const std::string why = StreamFailure(); // before the cleanup below can change it
      std::filesystem::remove_all(part, error);
      return std::unexpected(Unwritable(file, why));
    }
  }
  const std::filesystem::path target = into / PathFromUtf8(root);
  std::filesystem::remove_all(target, error); // an older version
  std::filesystem::rename(part, target, error);
  if (error) {
    const std::string why = error.message(); // before the cleanup below can change it
    std::filesystem::remove_all(part, error);
    return std::unexpected(Unwritable(target, why));
  }
  if (Cached(folders, target)) {
    // Counted on the disk: an archive may name a file twice.
    std::ofstream(target / kWholeFile, std::ios::binary | std::ios::trunc) << CountFiles(target);
    KeepWhole(target);
  } else if (folders.cache != folders.own) {
    std::filesystem::remove_all(folders.cache / PathFromUtf8(root), error); // the player's is the one now
  }
  return target;
}

bool moho::fetched::Whole(
  const std::filesystem::path& folder
)
{
  std::size_t files = 0;
  return std::ifstream(folder / kWholeFile, std::ios::binary) >> files && files == CountFiles(folder);
}

void moho::fetched::KeepWhole(
  [[maybe_unused]] const std::filesystem::path& folder
)
{
#if SCFA_PLATFORM_ANDROID // what StorageManager.setCacheBehaviorGroup sets
  (void)::setxattr(folder.c_str(), "user.cache_group", "1", 1, 0);
#endif
}

std::string moho::fetched::StreamFailure()
{
  const int code = errno;
  return code != 0 ? std::generic_category().message(code) : std::string();
}

std::string moho::fetched::Unwritable(
  const std::filesystem::path& path,
  const std::string& why
)
{
  return "unwritable: " + PathToUtf8(path) + (why.empty() ? std::string() : " (" + why + ")");
}

std::expected<platform::NewFile, std::string> moho::fetched::WriteNew(
  const std::filesystem::path& folder,
  const std::string_view bytes
)
{
  std::error_code error;
  std::filesystem::create_directories(folder, error);
  auto file = platform::NewFile::In(folder);
  if (!file) {
    return std::unexpected(Unwritable(folder, file.error().message()));
  }
  errno = 0;
  std::ofstream out(file->Part(), std::ios::binary | std::ios::trunc);
  out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
  out.close(); // the last bytes leave the buffer only here, and a full disk may refuse just them
  if (!out) {
    return std::unexpected(Unwritable(file->Part(), StreamFailure()));
  }
  return std::move(*file);
}

std::expected<void, std::string> moho::fetched::WriteWhole(
  const std::filesystem::path& path,
  const std::string_view bytes
)
{
  auto file = WriteNew(path.parent_path(), bytes);
  if (!file) {
    return std::unexpected(file.error());
  }
  if (const std::error_code error = file->Replace(path)) {
    return std::unexpected(Unwritable(path, error.message()));
  }
  return {};
}

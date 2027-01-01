// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <expected>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include "online/Zip.h"
#include "platform/NewFile.h"

/**
 * Added in our engine implementation: where the maps and mods go that the launcher downloads. On Android what the game
 * fetched for itself, to play a replay or a match, goes into the app's cache: nobody chose to keep it, and it can be
 * fetched again. Elsewhere there is no cache folder and all of it is the player's, as with FAF's client.
 *
 * A cached map is mounted beside the player's, as their own are. A cached mod is not: only the replay it was fetched
 * for has it, while it plays (FafLibrary_UseFetchedMods), so the player never finds one among their mods.
 */
namespace moho::fetched
{
  /**
   * The two folders for maps, or for mods; the same one where there is no cache folder.
   */
  struct Folders
  {
    std::filesystem::path own; ///< the player's (FAF's vault folder)
    std::filesystem::path cache;
  };

  /**
   * Which of the two a map or mod goes into; `files` are its files' paths in its folder. The player's folder takes what
   * the player chose (`forGame` false) and whatever brings sounds, movies or strategic icons of its own: FAF's init
   * file mounts those when the game starts, and only from there.
   */
  [[nodiscard]] const std::filesystem::path&
  Place(const Folders& folders, const std::vector<std::string>& files, bool forGame);

  /**
   * The folder of the map `name`, in the cache if it is only there; else in the player's, there or not.
   */
  [[nodiscard]] std::filesystem::path Find(const Folders& folders, const std::string& name);

  /**
   * The player's maps and mods that an earlier version put into a folder named in the game's language ("Eigene
   * Spiele"), where nothing looks for them at the next start: each into `vault` (USER_GetAppDocDir), which is
   * `<Documents>/My Games/<Company>/<Product>`, unless one of its name is there. Those it moved, where they are now.
   */
  [[nodiscard]] std::vector<std::filesystem::path> BringBack(const std::filesystem::path& vault);

  /**
   * What else the player has in such folders, into `documents` (USER_GetAppDocDir): all of it, and the folders go once
   * they are empty. With `keep`, where the original game may still use them: a copy of the replays and saved games,
   * once (a note in the folder says so). Another file of the same name stays: the one brought has its folder's name
   * added. How many files it brought.
   */
  [[nodiscard]] std::size_t BringSaves(const std::filesystem::path& documents, bool keep);

  /**
   * Whether `folder`, a map's or mod's, is one in the cache.
   */
  [[nodiscard]] bool Cached(const Folders& folders, const std::filesystem::path& folder);

  /**
   * The files of a map's or mod's archive, checked by the caller, into the folder `root` they are all in, where they go
   * (Place), replacing what an older version left there. What the player gets takes a copy in the cache away. That
   * folder, or why not.
   */
  [[nodiscard]] std::expected<std::filesystem::path, std::string> Install(
    const std::vector<scfa::online::ZipEntry>& entries,
    const std::string& root,
    const Folders& folders,
    bool forGame
  );

  /**
   * Whether every file that Install put into the cached `folder` is still there: the system may have begun to clear it,
   * or the app ended while it did. One that isn't whole counts as not there and is fetched again.
   */
  [[nodiscard]] bool Whole(const std::filesystem::path& folder);

  /**
   * Has Android take a cached folder away whole or not at all when the storage runs low, not file by file. Does nothing
   * on other systems.
   */
  void KeepWhole(const std::filesystem::path& folder);

  /**
   * Why the stream just failed, read at once: the C runtime's errno for its open or write.
   */
  [[nodiscard]] std::string StreamFailure();

  /**
   * "unwritable: <path> (<why>)", so a blocked folder (access denied) reads differently from a full disk.
   */
  [[nodiscard]] std::string Unwritable(const std::filesystem::path& path, const std::string& why);

  /**
   * Writes `bytes` beside `path` and renames it there, so a half-written file is never seen under its name. Makes the
   * folder when it isn't there; after a failure nothing of the new file is left, and `path` is as it was.
   */
  [[nodiscard]] std::expected<void, std::string> WriteWhole(const std::filesystem::path& path, std::string_view bytes);

  /**
   * Writes `bytes` to a new file in `folder`, for its Publish or Replace to name. Makes the folder when it isn't there;
   * after a failure nothing of the file is left.
   */
  [[nodiscard]] std::expected<platform::NewFile, std::string>
  WriteNew(const std::filesystem::path& folder, std::string_view bytes);
} // namespace moho::fetched

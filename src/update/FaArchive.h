// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation: Forged Alliance's files from an archive the player chose, for the Android app's
// first start (android/app's GameFiles.unpack; FaArchiveAndroid.cpp reads zip, rar, 7z and tar with libarchive). Forged
// Alliance's folder may lie at any depth in it, beside anything else: the game's folders come from the folder whose
// gamedata holds .scd files, as Forged Alliance's does. FAF's data folder, whose gamedata holds FAF's .nx2 files, is
// never that folder: FAF's files come from FAF (FafFiles.java). The rules and the unpacking are apart from the
// archive's format, so tests/setup/FaArchiveTests.cpp covers them with archives of their own.

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace scfa::update
{
  /**
   * Forged Alliance's folders the game reads (FAF's init_faf.lua mounts them from fa_path.lua), not Windows' bin.
   */
  inline constexpr std::array<std::string_view, 5> kFaFolders = {"gamedata", "fonts", "sounds", "movies", "maps"};

  /**
   * Where a file of an archive lies: below `root`, in Forged Alliance's `folder`, at `rest`.
   */
  struct FaPlace
  {
    std::string root;   ///< the folders above the game's folder, '/'-separated; empty at the archive's top
    std::string folder; ///< one of kFaFolders
    std::string rest;   ///< the path below `folder`, '/'-separated

    bool operator==(const FaPlace&) const = default;
  };

  /**
   * Where the archive's file `path` lies when it is in one of Forged Alliance's folders: below the path's first folder
   * named as one, in any case.
   */
  [[nodiscard]] std::optional<FaPlace> FaPlaceOf(std::string_view path);

  /**
   * An archive's entries one after the other, as a reader of its format gives them.
   */
  class ArchiveEntries
  {
  public:
    struct Entry
    {
      std::string path;                  ///< as the archive names it, UTF-8
      std::optional<std::uint64_t> size; ///< nothing when the archive tells it only after the data
      bool file = true;                  ///< a file with data: not a folder, a link or a device
      bool encrypted = false;            ///< its data needs a password
    };

    /**
     * Why the archive can't be read.
     */
    struct Failure
    {
      std::string reason;
      bool encrypted = false; ///< its names need a password, so none of it can be read
    };

    virtual ~ArchiveEntries() = default;
    /**
     * The next entry; nothing past the last; why the archive can't be read.
     */
    [[nodiscard]] virtual std::expected<std::optional<Entry>, Failure> Next() = 0;
    /**
     * The current entry's next bytes, into `buffer`: how many, 0 at its end.
     */
    [[nodiscard]] virtual std::expected<std::size_t, std::string> Read(std::span<char> buffer) = 0;
  };

  /**
   * How unpacking ended.
   */
  struct FaUnpack
  {
    enum class End
    {
      kDone,      ///< `folder` holds Forged Alliance's folders
      kNotFa,     ///< no folder of the archive holds Forged Alliance's game data
      kEncrypted, ///< `reason` names a file of the game's that needs a password, or says the names need one
      kNoRoom,    ///< the device is full: `bytes` more are needed for the file at hand
      kFailed,    ///< `reason` says why: an archive the reader can't read, a file that can't be written
      kStopped,   ///< the caller asked to stop; what came stays for the next run
    };

    End end = End::kFailed;
    std::filesystem::path folder;
    std::uint64_t bytes = 0;
    std::string reason;
  };

  /**
   * What unpacking asks of its caller.
   */
  struct FaUnpackHooks
  {
    /**
     * Asked after each entry and each piece of data: shows the progress, says whether to go on.
     */
    std::function<bool()> goOn;
    /**
     * The bytes it may still write: the device's free room less what the device keeps.
     */
    std::function<std::uint64_t()> room;
  };

  /**
   * Writes the files of Forged Alliance's folders in `entries` below `part`, each root's (FaPlace::root) into a folder
   * of its own there, the same on every run.
   */
  [[nodiscard]] FaUnpack
  UnpackFa(ArchiveEntries& entries, const std::filesystem::path& part, const FaUnpackHooks& hooks);
} // namespace scfa::update

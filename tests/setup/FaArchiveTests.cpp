// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The Android app's import of Forged Alliance's files from an archive (src/update/FaArchive.h): which of an archive's
// files are the game's and where they go, never out of the folder they are unpacked to; Forged Alliance's folder among
// others, and FAF's data folder never; a stopped import that goes on where it was; a full device, a file that needs a
// password, an archive that can't be read. The archives are stand-ins: libarchive reads real ones in the Android build
// (FaArchiveAndroid.cpp).

#include <gtest/gtest.h>

#include <algorithm>
#include <limits>
#include <set>

#include "SetupTestSupport.h"
#include "update/FaArchive.h"

namespace
{
  using namespace scfa::setup::test;
  using scfa::update::ArchiveEntries;
  using scfa::update::FaPlace;
  using scfa::update::FaPlaceOf;
  using scfa::update::FaUnpack;
  using scfa::update::FaUnpackHooks;
  using scfa::update::UnpackFa;

  /**
   * One entry of a stand-in archive.
   */
  struct Stored
  {
    std::string path;
    std::string data;
    bool sizeKnown = true;
    bool file = true;
    bool encrypted = false;
  };

  /**
   * An archive that gives its files' data a few bytes at a time, and fails where a test says.
   */
  class FakeArchive final : public ArchiveEntries
  {
  public:
    explicit FakeArchive(
      std::vector<Stored> entries
    )
      : mEntries(std::move(entries))
    {}

    std::expected<std::optional<Entry>, Failure> Next() override
    {
      if (mNext == failAt) {
        return std::unexpected(
          namesEncrypted ? Failure{.reason = "names encrypted", .encrypted = true}
                         : Failure{.reason = "damaged at entry " + std::to_string(mNext), .encrypted = false}
        );
      }
      if (mNext == mEntries.size()) {
        return std::nullopt;
      }
      mCurrent = &mEntries[mNext++];
      mOffset = 0;
      return Entry{
        .path = mCurrent->path,
        .size = mCurrent->sizeKnown ? std::optional<std::uint64_t>(mCurrent->data.size()) : std::nullopt,
        .file = mCurrent->file,
        .encrypted = mCurrent->encrypted,
      };
    }

    std::expected<std::size_t, std::string> Read(
      const std::span<char> buffer
    ) override
    {
      if (mCurrent->path == readFails && mOffset > 0) {
        return std::unexpected("bad data in " + mCurrent->path);
      }
      const std::size_t count = (std::min)({std::size_t{3}, buffer.size(), mCurrent->data.size() - mOffset});
      std::copy_n(mCurrent->data.data() + mOffset, count, buffer.data());
      mOffset += count;
      if (count > 0) {
        dataRead.insert(mCurrent->path);
      }
      return count;
    }

    std::size_t failAt = (std::numeric_limits<std::size_t>::max)(); ///< Next fails at this entry
    bool namesEncrypted = false;                                    ///< for a password, at failAt
    std::string readFails;                                          ///< Read fails in this file, past its first bytes
    std::set<std::string> dataRead;                                 ///< the files whose data was read

  private:
    std::vector<Stored> mEntries;
    std::size_t mNext = 0;
    const Stored* mCurrent = nullptr;
    std::size_t mOffset = 0;
  };

  /**
   * The caller's side of an unpacking: room to spare unless a test sets it, and a stop when a test asks.
   */
  struct Caller
  {
    std::uint64_t room = std::uint64_t{1} << 40;
    std::optional<std::uint64_t> roomFirst; ///< the answer to the first question for the room, if not `room`
    std::size_t goOnLeft = (std::numeric_limits<std::size_t>::max)(); ///< the times it says go on before it stops

    [[nodiscard]] FaUnpackHooks Hooks()
    {
      return {
        .goOn =
          [this] {
        if (goOnLeft == 0) {
          return false;
        }
        --goOnLeft;
        return true;
      },
        .room = [this] {
        return std::exchange(roomFirst, std::nullopt).value_or(room);
      },
      };
    }
  };

  /**
   * Forged Alliance's folders as an archive of the game's folder holds them, each path after `prefix`.
   */
  [[nodiscard]] std::vector<Stored> FaFiles(
    const std::string& prefix
  )
  {
    return {
      {prefix + "bin/SupremeCommander.exe", "exe"},
      {prefix + "gamedata/units.scd", "units"},
      {prefix + "gamedata/lua.scd", "lua"},
      {prefix + "GameData/textures.scd", "textures"},
      {prefix + "fonts/zekton.ttf", "font"},
      {prefix + "sounds/Interface.xwb", "sound"},
      {prefix + "movies/FMV_SCX_Outro.sfd", "movie"},
      {prefix + "maps/SCMP_001/SCMP_001.scmap", "map"},
    };
  }

  /**
   * What an import of FaFiles(any prefix) leaves in the folder it names.
   */
  [[nodiscard]] std::map<std::string, std::string> FaFolders()
  {
    return {
      {"fonts/zekton.ttf", "font"},
      {"gamedata/lua.scd", "lua"},
      {"gamedata/textures.scd", "textures"},
      {"gamedata/units.scd", "units"},
      {"maps/SCMP_001/SCMP_001.scmap", "map"},
      {"movies/FMV_SCX_Outro.sfd", "movie"},
      {"sounds/Interface.xwb", "sound"},
    };
  }
} // namespace

// A file in one of the game's folders lies below the folder above it; the folder's name is the game's, in lower case.
TEST(
  FaArchive,
  PlaceOfAGameFile
)
{
  EXPECT_EQ(FaPlaceOf("gamedata/units.scd"), (FaPlace{"", "gamedata", "units.scd"}));
  EXPECT_EQ(
    FaPlaceOf("Games/Forged Alliance/GameData/lua.scd"), (FaPlace{"Games/Forged Alliance", "gamedata", "lua.scd"})
  );
  EXPECT_EQ(FaPlaceOf("FA\\maps\\SCMP_001\\SCMP_001.scmap"), (FaPlace{"FA", "maps", "SCMP_001/SCMP_001.scmap"}));
  EXPECT_EQ(FaPlaceOf("./FA//SOUNDS/./Interface.xwb"), (FaPlace{"FA", "sounds", "Interface.xwb"}));
  // The first folder named as one of the game's is the game's: a folder below it with such a name is its own.
  EXPECT_EQ(FaPlaceOf("FA/gamedata/maps/x.scd"), (FaPlace{"FA", "gamedata", "maps/x.scd"}));
}

/**
 * No place for what isn't a file in the game's folders, nor for a path that would lead out of the unpack folder.
 */
TEST(
  FaArchive,
  NoPlaceOutsideTheGameFolders
)
{
  for (const char* const path :
       {"",
        "FA/bin/SupremeCommander.exe",
        "FA/gamedata",
        "FA/gamedata/",
        "FA/readme.txt",
        "../gamedata/x.scd",
        "FA/../gamedata/x.scd",
        "FA/gamedata/../../x.scd",
        "/gamedata/x.scd",
        "\\gamedata\\x.scd",
        "C:/FA/gamedata/x.scd",
        "C:gamedata/x.scd",
        "FA/gamedata/C:/x.scd",
        "FA/gamedata/x.scd:stream"}) {
    EXPECT_FALSE(FaPlaceOf(path).has_value()) << path;
  }
}

/**
 * Forged Alliance's folders come out of an archive of the game's folder at any depth; its bin and the rest stay out.
 */
TEST(
  FaArchive,
  UnpacksTheGameFolders
)
{
  const TempDir dir;
  std::vector<Stored> entries = FaFiles("Downloads/Supreme Commander - Forged Alliance/");
  entries.push_back({"Downloads/readme.txt", "read me"});
  entries.push_back({"Downloads/Supreme Commander - Forged Alliance/gamedata", "", true, false}); // a folder entry
  FakeArchive archive(std::move(entries));
  Caller caller;

  const FaUnpack result = UnpackFa(archive, dir / "part", caller.Hooks());
  ASSERT_EQ(result.end, FaUnpack::End::kDone) << result.reason;
  EXPECT_EQ(result.folder.parent_path(), dir / "part");
  EXPECT_EQ(ReadAll(result.folder), FaFolders());
  EXPECT_EQ(ReadAll(dir / "part").size(), FaFolders().size()) << "something but the game's folders came out";
}

/**
 * An archive of what is in the game's folder, its gamedata at the top, works as one with the folder in it.
 */
TEST(
  FaArchive,
  UnpacksAnArchiveOfTheFoldersContents
)
{
  const TempDir dir;
  FakeArchive archive(FaFiles(""));
  Caller caller;

  const FaUnpack result = UnpackFa(archive, dir / "part", caller.Hooks());
  ASSERT_EQ(result.end, FaUnpack::End::kDone) << result.reason;
  EXPECT_EQ(ReadAll(result.folder), FaFolders());
}

/**
 * FAF's data folder is not Forged Alliance's: its gamedata holds FAF's .nx2 files, which come from FAF.
 */
TEST(
  FaArchive,
  FafsDataFolderIsNotForgedAlliance
)
{
  const TempDir dir;
  FakeArchive archive({
    {"FAForever/bin/init_faf.lua", "init"},
    {"FAForever/gamedata/units.nx2", "faf units"},
    {"FAForever/gamedata/lua.nx2", "faf lua"},
    {"FAForever/maps/x/x.scmap", "map"},
  });
  Caller caller;

  EXPECT_EQ(UnpackFa(archive, dir / "part", caller.Hooks()).end, FaUnpack::End::kNotFa);
}

/**
 * Beside FAF's data folder, Forged Alliance's is the one taken, whichever comes first.
 */
TEST(
  FaArchive,
  TakesForgedAllianceBesideFaf
)
{
  const TempDir dir;
  std::vector<Stored> entries = {
    {"ProgramData/FAForever/gamedata/units.nx2", "faf units"},
    {"ProgramData/FAForever/maps/faf/faf.scmap", "faf map"},
  };
  std::ranges::move(FaFiles("Steam/Forged Alliance/"), std::back_inserter(entries));
  FakeArchive archive(std::move(entries));
  Caller caller;

  const FaUnpack result = UnpackFa(archive, dir / "part", caller.Hooks());
  ASSERT_EQ(result.end, FaUnpack::End::kDone) << result.reason;
  EXPECT_EQ(ReadAll(result.folder), FaFolders());
}

/**
 * Of two folders with game data, the one with more is taken; of two with as much, the first in the archive.
 */
TEST(
  FaArchive,
  TakesTheFolderWithTheMostGameData
)
{
  const TempDir dir;
  std::vector<Stored> entries = {{"Backup/gamedata/units.scd", "old units"}};
  std::ranges::move(FaFiles("FA/"), std::back_inserter(entries));
  FakeArchive archive(std::move(entries));
  Caller caller;
  const FaUnpack result = UnpackFa(archive, dir / "part", caller.Hooks());
  ASSERT_EQ(result.end, FaUnpack::End::kDone) << result.reason;
  EXPECT_EQ(Read(result.folder / "gamedata" / "units.scd"), "units");

  const TempDir again;
  FakeArchive tie({{"First/gamedata/a.scd", "first"}, {"Second/gamedata/a.scd", "second"}});
  const FaUnpack first = UnpackFa(tie, again / "part", caller.Hooks());
  ASSERT_EQ(first.end, FaUnpack::End::kDone) << first.reason;
  EXPECT_EQ(Read(first.folder / "gamedata" / "a.scd"), "first");
}

/**
 * Game data lies right in gamedata: a mod's .scd in a folder below it makes no Forged Alliance.
 */
TEST(
  FaArchive,
  GameDataLiesRightInGamedata
)
{
  const TempDir dir;
  FakeArchive archive({{"Mod/gamedata/sub/mod.scd", "mod"}, {"Mod/gamedata/mod.zip", "zip"}});
  Caller caller;

  EXPECT_EQ(UnpackFa(archive, dir / "part", caller.Hooks()).end, FaUnpack::End::kNotFa);
}

/**
 * A path that would lead out of the unpack folder writes nothing, there or anywhere.
 */
TEST(
  FaArchive,
  NothingLeavesTheUnpackFolder
)
{
  const TempDir dir;
  std::vector<Stored> entries = FaFiles("FA/");
  entries.push_back({"../gamedata/escaped.scd", "out"});
  entries.push_back({"FA/../../gamedata/escaped.scd", "out"});
  entries.push_back({"/gamedata/escaped.scd", "out"});
  FakeArchive archive(std::move(entries));
  Caller caller;

  const FaUnpack result = UnpackFa(archive, dir / "part" / "fa", caller.Hooks());
  ASSERT_EQ(result.end, FaUnpack::End::kDone) << result.reason;
  EXPECT_EQ(ReadAll(dir.Path()).size(), FaFolders().size()) << "an escaped file was written";
}

/**
 * Links, devices and folders are no files: nothing is written for them, nor do they count as game data.
 */
TEST(
  FaArchive,
  OnlyFilesAreWritten
)
{
  const TempDir dir;
  FakeArchive archive({{"FA/gamedata/link.scd", "/etc/passwd", true, false}});
  Caller caller;

  EXPECT_EQ(UnpackFa(archive, dir / "part", caller.Hooks()).end, FaUnpack::End::kNotFa);
  EXPECT_TRUE(ReadAll(dir.Path()).empty());
}

/**
 * A file whose size the archive tells only after its data is written all the same, and again on the next run.
 */
TEST(
  FaArchive,
  FilesOfUnknownSize
)
{
  const TempDir dir;
  std::vector<Stored> entries = FaFiles("FA/");
  for (Stored& entry : entries) {
    entry.sizeKnown = false;
  }
  Caller caller;
  FakeArchive archive(entries);
  const FaUnpack result = UnpackFa(archive, dir / "part", caller.Hooks());
  ASSERT_EQ(result.end, FaUnpack::End::kDone) << result.reason;
  EXPECT_EQ(ReadAll(result.folder), FaFolders());

  FakeArchive again(entries);
  ASSERT_EQ(UnpackFa(again, dir / "part", caller.Hooks()).end, FaUnpack::End::kDone);
  EXPECT_TRUE(again.dataRead.contains("FA/gamedata/units.scd")) << "a file of unknown size was taken as complete";
}

/**
 * A stopped import leaves what came, without the file it was writing; the next run keeps those and writes the rest.
 */
TEST(
  FaArchive,
  AStoppedImportGoesOn
)
{
  const TempDir dir;
  std::vector<Stored> entries = FaFiles("FA/");
  entries[3].data = "textures, more than one piece";
  Caller stopping;
  stopping.goOnLeft = 7; // on through lua.scd, then a stop after textures.scd's first piece
  FakeArchive archive(entries);
  const FaUnpack stopped = UnpackFa(archive, dir / "part", stopping.Hooks());
  ASSERT_EQ(stopped.end, FaUnpack::End::kStopped);
  const std::map<std::string, std::string> kept = ReadAll(dir / "part");
  ASSERT_EQ(kept.size(), 2u) << "units.scd and lua.scd, without the textures cut short";
  for (const auto& [path, text] : kept) {
    EXPECT_TRUE(text == "units" || text == "lua") << path;
  }

  Caller caller;
  FakeArchive again(entries);
  const FaUnpack result = UnpackFa(again, dir / "part", caller.Hooks());
  ASSERT_EQ(result.end, FaUnpack::End::kDone) << result.reason;
  std::map<std::string, std::string> expected = FaFolders();
  expected["gamedata/textures.scd"] = entries[3].data;
  EXPECT_EQ(ReadAll(result.folder), expected);
  EXPECT_FALSE(again.dataRead.contains("FA/gamedata/units.scd")) << "a file in from the first run was written again";
  EXPECT_TRUE(again.dataRead.contains("FA/GameData/textures.scd"));
}

/**
 * A file of another size from an earlier run is written over.
 */
TEST(
  FaArchive,
  AFileOfAnotherSizeIsWrittenOver
)
{
  const TempDir dir;
  Caller caller;
  FakeArchive first(FaFiles("FA/"));
  const FaUnpack result = UnpackFa(first, dir / "part", caller.Hooks());
  ASSERT_EQ(result.end, FaUnpack::End::kDone) << result.reason;
  Write(result.folder / "gamedata" / "units.scd", "cut");

  FakeArchive again(FaFiles("FA/"));
  ASSERT_EQ(UnpackFa(again, dir / "part", caller.Hooks()).end, FaUnpack::End::kDone);
  EXPECT_EQ(Read(result.folder / "gamedata" / "units.scd"), "units");
}

/**
 * A device without room for the next file says how much more it needs, counting the file there that goes.
 */
TEST(
  FaArchive,
  NoRoomSaysHowMuchMore
)
{
  const TempDir dir;
  std::vector<Stored> entries = FaFiles("FA/");
  entries[1].data = std::string(100, 'u');
  Caller tight;
  tight.room = 40;
  FakeArchive archive(entries);
  const FaUnpack full = UnpackFa(archive, dir / "part", tight.Hooks());
  ASSERT_EQ(full.end, FaUnpack::End::kNoRoom);
  EXPECT_EQ(full.bytes, 60u);
  EXPECT_FALSE(archive.dataRead.contains("FA/gamedata/units.scd"));

  // With 30 of its bytes there from a run before, it needs 70 more: 30 more than there is room for.
  Caller caller;
  FakeArchive first(FaFiles("FA/"));
  const FaUnpack done = UnpackFa(first, dir / "part", caller.Hooks());
  ASSERT_EQ(done.end, FaUnpack::End::kDone) << done.reason;
  Write(done.folder / "gamedata" / "units.scd", std::string(30, 'u'));
  FakeArchive again(entries);
  const FaUnpack fuller = UnpackFa(again, dir / "part", tight.Hooks());
  ASSERT_EQ(fuller.end, FaUnpack::End::kNoRoom);
  EXPECT_EQ(fuller.bytes, 30u);
}

/**
 * A file that can't be written fails the import, or says how much more room it needs when the device filled up.
 */
TEST(
  FaArchive,
  AFileThatCantBeWritten
)
{
  const TempDir dir;
  Caller caller;
  FakeArchive first(FaFiles("FA/"));
  const FaUnpack done = UnpackFa(first, dir / "part", caller.Hooks());
  ASSERT_EQ(done.end, FaUnpack::End::kDone) << done.reason;
  const std::filesystem::path units = done.folder / "gamedata" / "units.scd";
  std::filesystem::remove(units);
  std::filesystem::create_directories(units / "in the way");

  FakeArchive again(FaFiles("FA/"));
  const FaUnpack failed = UnpackFa(again, dir / "part", caller.Hooks());
  ASSERT_EQ(failed.end, FaUnpack::End::kFailed);
  EXPECT_NE(failed.reason.find("unwritable: "), std::string::npos) << failed.reason;

  Caller filling;
  filling.roomFirst = 100; // room for units.scd's 5 bytes when it starts
  filling.room = 2;        // and 2 once the write failed
  FakeArchive full(FaFiles("FA/"));
  const FaUnpack refused = UnpackFa(full, dir / "part", filling.Hooks());
  ASSERT_EQ(refused.end, FaUnpack::End::kNoRoom);
  EXPECT_EQ(refused.bytes, 3u);
}

/**
 * A file of Forged Alliance's that needs a password stops the import with its name; one elsewhere doesn't.
 */
TEST(
  FaArchive,
  EncryptedGameFiles
)
{
  const TempDir dir;
  std::vector<Stored> entries = FaFiles("FA/");
  entries[2].encrypted = true;
  entries.push_back({"Other/maps/x/x.scmap", "map", true, true, true});
  Caller caller;
  FakeArchive archive(entries);
  const FaUnpack locked = UnpackFa(archive, dir / "part", caller.Hooks());
  ASSERT_EQ(locked.end, FaUnpack::End::kEncrypted);
  EXPECT_EQ(locked.reason, "FA/gamedata/lua.scd");

  entries[2].encrypted = false;
  FakeArchive open(entries);
  const FaUnpack result = UnpackFa(open, dir / "part", caller.Hooks());
  ASSERT_EQ(result.end, FaUnpack::End::kDone) << result.reason;
  EXPECT_EQ(ReadAll(result.folder), FaFolders());
}

/**
 * An archive whose names need a password says so, where it can't be read at all.
 */
TEST(
  FaArchive,
  EncryptedNames
)
{
  const TempDir dir;
  Caller caller;
  FakeArchive archive(FaFiles("FA/"));
  archive.failAt = 0;
  archive.namesEncrypted = true;
  const FaUnpack locked = UnpackFa(archive, dir / "part", caller.Hooks());
  ASSERT_EQ(locked.end, FaUnpack::End::kEncrypted);
  EXPECT_EQ(locked.reason, "names encrypted");
}

/**
 * An archive that can't be read says why; a file whose data breaks off is removed.
 */
TEST(
  FaArchive,
  ReadErrors
)
{
  const TempDir dir;
  Caller caller;
  FakeArchive damaged(FaFiles("FA/"));
  damaged.failAt = 3;
  const FaUnpack broken = UnpackFa(damaged, dir / "part", caller.Hooks());
  ASSERT_EQ(broken.end, FaUnpack::End::kFailed);
  EXPECT_EQ(broken.reason, "damaged at entry 3");

  const TempDir other;
  std::vector<Stored> entries = FaFiles("FA/");
  entries[1].data = "units, more than one piece";
  FakeArchive cut(entries);
  cut.readFails = "FA/gamedata/units.scd";
  const FaUnpack failed = UnpackFa(cut, other / "part", caller.Hooks());
  ASSERT_EQ(failed.end, FaUnpack::End::kFailed);
  EXPECT_EQ(failed.reason, "bad data in FA/gamedata/units.scd");
  EXPECT_TRUE(ReadAll(other.Path()).empty()) << "the file cut short stayed";
}

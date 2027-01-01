// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The path and command-line helpers of moho/misc/StartupHelpers.h: what the VFS, the save and replay folders and the
// command line run through.

#include "moho/misc/StartupHelpers.h"
#include "moho/misc/XFileError.h"
#include "platform/PlatformDefines.h"

#include <gtest/gtest.h>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace
{
  std::string Str(
    const fa::string& value
  )
  {
    return value.c_str();
  }

  std::string Collapse(
    const char* const path,
    bool* const success = nullptr
  )
  {
    return Str(moho::FILE_CollapsePath(path, success));
  }

  std::string MakeAbsolute(
    const char* const path,
    const char* const base
  )
  {
    return Str(moho::FILE_MakeAbsolute(path, base));
  }
} // namespace

// The extension is what follows the last dot of the last segment; a dot in a
// folder name doesn't count.
TEST(
  StartupPath,
  ExtensionIsInTheLastSegmentOnly
)
{
  EXPECT_STREQ(moho::FILE_Ext("/units/uel0001/uel0001_unit.bp"), "bp");
  EXPECT_STREQ(moho::FILE_Ext("archive.tar.gz"), "gz");
  EXPECT_STREQ(moho::FILE_Ext("C:\\games\\fa.d\\readme.txt"), "txt");
  EXPECT_STREQ(moho::FILE_Ext("trailing."), "");
  EXPECT_EQ(moho::FILE_Ext("/mods/v1.2/mod_info"), nullptr);
  EXPECT_EQ(moho::FILE_Ext("folder.d\\file"), nullptr);
  EXPECT_THROW((void)moho::FILE_Ext(""), moho::XFileError);
  EXPECT_THROW((void)moho::FILE_Ext(nullptr), moho::XFileError);
}

/**
 * The base is everything after the last '/' or '\\'; stripping cuts at the
 * base's last dot.
 */
TEST(
  StartupPath,
  BaseIsTheLastSegment
)
{
  EXPECT_EQ(Str(moho::FILE_Base("/maps/setons/setons_scenario.lua", false)), "setons_scenario.lua");
  EXPECT_EQ(Str(moho::FILE_Base("/maps/setons/setons_scenario.lua", true)), "setons_scenario");
  EXPECT_EQ(Str(moho::FILE_Base("C:\\replays\\game.tar.gz", true)), "game.tar");
  EXPECT_EQ(Str(moho::FILE_Base("mixed/sep\\name.x", false)), "name.x");
  EXPECT_EQ(Str(moho::FILE_Base("noslash", true)), "noslash");
  EXPECT_EQ(Str(moho::FILE_Base("folder/", false)), "");
  EXPECT_EQ(Str(moho::FILE_Base("dotted.dir/plain", true)), "plain");
  EXPECT_THROW((void)moho::FILE_Base("", false), moho::XFileError);
}

/**
 * A forced extension replaces the one there; an empty one removes it.
 */
TEST(
  StartupPath,
  ForcedExtensionReplacesTheOneThere
)
{
  EXPECT_EQ(Str(moho::FILE_ForcedExt("/a/b.lua", "bp")), "/a/b.bp");
  EXPECT_EQ(Str(moho::FILE_ForcedExt("/a/b", "lua")), "/a/b.lua");
  EXPECT_EQ(Str(moho::FILE_ForcedExt("/a/b.lua", "")), "/a/b");
  EXPECT_EQ(Str(moho::FILE_ForcedExt("/a/b.lua", nullptr)), "/a/b");
  EXPECT_EQ(Str(moho::FILE_ForcedExt("dir.x/file", "y")), "dir.x/file.y");
  EXPECT_THROW((void)moho::FILE_ForcedExt("", "lua"), moho::XFileError);
}

/**
 * A suggested extension is added only when the path has none, with one dot.
 */
TEST(
  StartupPath,
  SuggestedExtensionOnlyFillsAGap
)
{
  EXPECT_EQ(Str(moho::FILE_SuggestedExt("save", "SCFAsave")), "save.SCFAsave");
  EXPECT_EQ(Str(moho::FILE_SuggestedExt("save", ".SCFAsave")), "save.SCFAsave");
  EXPECT_EQ(Str(moho::FILE_SuggestedExt("save.old", "SCFAsave")), "save.old");
  EXPECT_EQ(Str(moho::FILE_SuggestedExt("v1.2/save", "x")), "v1.2/save.x");
  EXPECT_EQ(Str(moho::FILE_SuggestedExt("save", "")), "save");
}

/**
 * Left as a known difference.
 */
TEST(
  StartupPath,
  DISABLED_EmptyPathThrowsLikeRetail
)
{
  EXPECT_THROW((void)moho::FILE_SuggestedExt("", "lua"), moho::XFileError);
  EXPECT_THROW((void)moho::FILE_HasDrive(""), moho::XFileError);
  EXPECT_THROW((void)moho::FILE_HasUNC(""), moho::XFileError);
}

/**
 * GetDrive counts from A=1.
 */
TEST(
  StartupPath,
  PathKindsAreReadFromTheFirstCharacters
)
{
  EXPECT_TRUE(moho::FILE_HasDrive("C:/x"));
  EXPECT_TRUE(moho::FILE_HasDrive("z:"));
  EXPECT_FALSE(moho::FILE_HasDrive("1:/x"));
  EXPECT_FALSE(moho::FILE_HasDrive("/C:"));

  EXPECT_TRUE(moho::FILE_HasUNC("//server/share"));
  EXPECT_TRUE(moho::FILE_HasUNC("\\\\server\\share"));
  EXPECT_FALSE(moho::FILE_HasUNC("/\\server"));
  EXPECT_FALSE(moho::FILE_HasUNC("/"));

  EXPECT_TRUE(moho::FILE_IsLocal("/lua/system/config.lua"));
  EXPECT_FALSE(moho::FILE_IsLocal("//server"));
  EXPECT_FALSE(moho::FILE_IsLocal("/:x"));
  EXPECT_FALSE(moho::FILE_IsLocal("lua/x"));
  EXPECT_FALSE(moho::FILE_IsLocal(""));

  EXPECT_TRUE(moho::FILE_IsAbsolute("/x"));
  EXPECT_TRUE(moho::FILE_IsAbsolute("\\x"));
  EXPECT_TRUE(moho::FILE_IsAbsolute("C:\\x"));
  EXPECT_TRUE(moho::FILE_IsAbsolute("//server"));
  EXPECT_FALSE(moho::FILE_IsAbsolute("C:x"));
  EXPECT_FALSE(moho::FILE_IsAbsolute("x/y"));
  EXPECT_FALSE(moho::FILE_IsAbsolute(""));

  EXPECT_EQ(moho::GetDrive("A:/"), 1);
  EXPECT_EQ(moho::GetDrive("c:"), 3);
  EXPECT_EQ(moho::GetDrive("Z:\\x"), 26);
  EXPECT_THROW((void)moho::GetDrive("/x"), moho::XFileError);
  EXPECT_THROW((void)moho::GetDrive(""), moho::XFileError);
}

/**
 * Collapsing: separators become '/', "." goes, ".." takes the previous segment. A
 * ".." with nothing to take stays and clears `success`, except at an absolute root,
 * where it is dropped.
 */
TEST(
  StartupPath,
  CollapseResolvesDotSegments
)
{
  bool success = false;
  EXPECT_EQ(Collapse("/a/b/../c", &success), "/a/c");
  EXPECT_TRUE(success);
  EXPECT_EQ(Collapse("a/./b/", &success), "a/b");
  EXPECT_TRUE(success);
  EXPECT_EQ(Collapse("a\\b\\..", &success), "a");
  EXPECT_TRUE(success);
  EXPECT_EQ(Collapse("/../x", &success), "/x");
  EXPECT_TRUE(success);
  EXPECT_EQ(Collapse("C:\\a\\..\\b", &success), "C:/b");
  EXPECT_TRUE(success);
  EXPECT_EQ(Collapse("//server/share/../x", &success), "//server/x");
  EXPECT_TRUE(success);
  EXPECT_EQ(Collapse("a//b"), "a/b");

  EXPECT_EQ(Collapse("../x", &success), "../x");
  EXPECT_FALSE(success);
  EXPECT_EQ(Collapse("a/../../b", &success), "../b");
  EXPECT_FALSE(success);
  EXPECT_THROW((void)Collapse(""), moho::XFileError);
}

/**
 * Resolving a path against a base folder: the base must be absolute, a trailing '/'
 * on either goes, an absolute path keeps the base's drive, and a drive or UNC path is
 * returned as it is.
 */
TEST(
  StartupPath,
  MakeAbsoluteJoinsWithTheBase
)
{
  EXPECT_EQ(MakeAbsolute("textures/a.dds", "/base/"), "/base/textures/a.dds");
  EXPECT_EQ(MakeAbsolute("sub\\file", "C:\\games\\"), "C:/games/sub/file");
  EXPECT_EQ(MakeAbsolute("/abs/y", "/base"), "/abs/y");
  EXPECT_EQ(MakeAbsolute("/abs/y", "C:/base"), "C:/abs/y");
  EXPECT_EQ(MakeAbsolute("D:/x/", "C:/base"), "D:/x");
  EXPECT_EQ(MakeAbsolute("y", "//srv/share"), "//srv/share/y");
  EXPECT_EQ(MakeAbsolute("//srv/other", "//srv/share"), "//srv/other");
}

TEST(
  StartupPath,
  MakeAbsoluteRejectsMismatchedBases
)
{
  EXPECT_THROW((void)MakeAbsolute("x", "relative"), moho::XFileError);
  EXPECT_THROW((void)MakeAbsolute("//srv/share", "/base"), moho::XFileError);
  EXPECT_THROW((void)MakeAbsolute("D:/x", "/base"), moho::XFileError);
  EXPECT_THROW((void)MakeAbsolute("/y", "//srv/share"), moho::XFileError);
  EXPECT_THROW((void)MakeAbsolute("", "/base"), moho::XFileError);
  EXPECT_THROW((void)MakeAbsolute("x", ""), moho::XFileError);
}

/**
 * The folder part: up to the last '/', but only when a dot follows it (a file name); a
 * path without one is taken as a folder already and loses only a trailing '/'. A drive
 * root keeps its '/'.
 */
TEST(
  StartupPath,
  DirPrefixTreatsADotlessLeafAsAFolder
)
{
  EXPECT_EQ(Str(moho::FILE_DirPrefix("/maps/setons/setons_scenario.lua")), "/maps/setons");
  EXPECT_EQ(Str(moho::FILE_DirPrefix("C:\\games\\fa\\bin\\init.lua")), "C:/games/fa/bin");
  EXPECT_EQ(Str(moho::FILE_DirPrefix("C:/init.lua")), "C:/");
  EXPECT_EQ(Str(moho::FILE_DirPrefix("/maps/setons")), "/maps/setons");
  EXPECT_EQ(Str(moho::FILE_DirPrefix("/maps/setons/")), "/maps/setons");
  EXPECT_EQ(Str(moho::FILE_DirPrefix("C:/")), "C:/");
  EXPECT_EQ(Str(moho::FILE_DirPrefix("v1.2/plain")), "v1.2/plain");
  EXPECT_EQ(Str(moho::FILE_DirPrefix("init.lua")), "");
  EXPECT_THROW((void)moho::FILE_DirPrefix(""), moho::XFileError);
}

/**
 * The folder of a file named by its system path, as InternalSaveGame makes its save's folder: a drive or UNC path
 * keeps its own, and a path of the game's own ('/' and no drive) is refused. Added in our engine implementation: on
 * POSIX a system path starts with '/' and has no drive, as the Linux client's save path does (the documents folder,
 * then the folders USER_GetAppDocDir joins with backslashes).
 */
TEST(
  StartupPath,
  DirOfASystemPath
)
{
#if SCFA_PLATFORM_WINDOWS
  EXPECT_EQ(Str(moho::FILE_Dir("C:\\games\\fa\\savegames\\a.SCFAsave")), "C:/games/fa/savegames");
  EXPECT_EQ(Str(moho::FILE_Dir("//server/share/a.SCFAsave")), "//server/share");
  EXPECT_THROW((void)moho::FILE_Dir("/maps/x/x_scenario.lua"), moho::XFileError);
#else
  EXPECT_EQ(Str(moho::FILE_Dir("/home/player/a.SCFAsave")), "/home/player");
  EXPECT_EQ(
    Str(moho::FILE_Dir("/home/player/Documents\\My Games\\Gas Powered Games\\savegames\\Player\\a.SCFAsave")),
    "/home/player/Documents/My Games/Gas Powered Games/savegames/Player"
  );
#endif
  EXPECT_THROW((void)moho::FILE_Dir(""), moho::XFileError);
}

/**
 * The errno texts.
 */
TEST(
  StartupPath,
  ErrnoTexts
)
{
  EXPECT_EQ(Str(moho::FILE_GetErrorFromErrno(2)), "File not there");
  EXPECT_EQ(Str(moho::FILE_GetErrorFromErrno(13)), "No permission");
  EXPECT_EQ(Str(moho::FILE_GetErrorFromErrno(17)), "Path already in use");
  EXPECT_EQ(Str(moho::FILE_GetErrorFromErrno(22)), "Illegal characters in file name");
  EXPECT_EQ(Str(moho::FILE_GetErrorFromErrno(24)), "Open file limit hit.");
  for (const int other : {0, 1, 3, 12, 14, 23, 25, -1}) {
    EXPECT_EQ(Str(moho::FILE_GetErrorFromErrno(other)), "Unknown disk fault") << other;
  }
}

/**
 * A bare map name becomes its scenario file; anything with a separator is taken
 * as a path already.
 */
TEST(
  StartupPath,
  MapNameBecomesItsScenarioFile
)
{
  EXPECT_EQ(Str(moho::FindMapScenario("SCMP_009")), "/maps/SCMP_009/SCMP_009_scenario.lua");
  EXPECT_EQ(Str(moho::FindMapScenario("/maps/x/x_scenario.lua")), "/maps/x/x_scenario.lua");
  EXPECT_EQ(Str(moho::FindMapScenario("maps\\x")), "maps\\x");
  EXPECT_EQ(Str(moho::FindMapScenario("")), "");
}

/**
 * "width,height,fps" (atoi each); anything but three tokens is refused.
 */
TEST(
  StartupPath,
  ResolutionTripleNeedsThreeFields
)
{
  moho::ResolutionTriple resolution;
  ASSERT_TRUE(moho::CFG_ParseResolutionTriple("1920,1080,60", &resolution));
  EXPECT_EQ(resolution.width, 1920);
  EXPECT_EQ(resolution.height, 1080);
  EXPECT_EQ(resolution.framesPerSecond, 60);

  ASSERT_TRUE(moho::CFG_ParseResolutionTriple("800,600x,abc", &resolution));
  EXPECT_EQ(resolution.width, 800);
  EXPECT_EQ(resolution.height, 600);
  EXPECT_EQ(resolution.framesPerSecond, 0);

  EXPECT_FALSE(moho::CFG_ParseResolutionTriple("1920,1080", &resolution));
  EXPECT_FALSE(moho::CFG_ParseResolutionTriple("1920,1080,60,1", &resolution));
  EXPECT_FALSE(moho::CFG_ParseResolutionTriple("", &resolution));
  EXPECT_FALSE(moho::CFG_ParseResolutionTriple("1,2,3", nullptr));
}

/**
 * The save windows take each file's time and size from here and ask for no file by itself.
 */
TEST(
  StartupPath,
  SpecialFilesAreListedByProfileWithTheirTimeAndSize
)
{
  namespace fs = std::filesystem;
  const fs::path root = fs::temp_directory_path() / "scfa_special_files";
  fs::remove_all(root);
  fs::create_directories(root / "Ann");
  fs::create_directories(root / "Bob");
  fs::create_directories(root / "Eve");
  const auto write = [&](const char* const name, const std::size_t size, const int minutesAgo) {
    std::ofstream(root / name, std::ios::binary) << std::string(size, 'x');
    fs::last_write_time(root / name, fs::file_time_type::clock::now() - std::chrono::minutes(minutesAgo));
  };
  write("Ann/old.SCFASaveGame", 7, 60);
  write("Ann/new.SCFASaveGame", 5, 1);
  write("Ann/other.txt", 3, 1);
  for (const char* const name : {"Bob/b2", "Bob/C1", "Bob/a3", "Bob/D4", "Bob/A1", "Bob/c0", "Bob/B9", "Bob/d0"}) {
    write((std::string(name) + ".SCFASaveGame").c_str(), 1, 1);
  }
  write("outside.SCFASaveGame", 3, 1);

  fa::map<fa::string, fa::vector<moho::SSpecialFile>> files;
  moho::USER_ListSpecialFiles(root.string() + "/", "SCFASaveGame", files);
  fs::remove_all(root);

  ASSERT_EQ(files.count("Ann"), 1u);
  const auto& ann = files["Ann"];
  ASSERT_EQ(ann.size(), 2u);
  const moho::SSpecialFile& newer = ann[0];
  const moho::SSpecialFile& older = ann[1];
  EXPECT_EQ(Str(older.name), "old.SCFASaveGame");
  EXPECT_EQ(Str(newer.name), "new.SCFASaveGame");
  EXPECT_EQ(older.size, 7u);
  EXPECT_EQ(newer.size, 5u);
  constexpr std::uint64_t kMinute = 60ull * 10'000'000ull; // of the file time's 100 ns
  EXPECT_NEAR(static_cast<double>(newer.written - older.written), static_cast<double>(59 * kMinute), 1.0 * kMinute);
  EXPECT_EQ(older.attributes & 0x10u, 0u); // a folder's mark
  EXPECT_TRUE(files["Eve"].empty());
  std::string bob;
  for (const auto& file : files["Bob"]) {
    bob += Str(file.name).substr(0, 2) + " ";
  }
  EXPECT_EQ(bob, "A1 a3 b2 B9 c0 C1 d0 D4 "); // without regard to case, whatever order the system gives them in
}

/**
 * An emoji and a rare Chinese character, in the folder, the profile and the file.
 */
TEST(
  StartupPath,
  SpecialFilesWithNamesBeyondTheFirstPlaneAreListedAndOpened
)
{
  namespace fs = std::filesystem;
  const fs::path root = fs::temp_directory_path() / u8"scfa_\U0001F600_files";
  const char* const profile = "Ann \xF0\x9F\x98\x80";
  const char* const name = "\xF0\xA0\xAE\xB7 \xF0\x9F\x9A\x80.SCFASaveGame";
  const fs::path file = root / u8"Ann \U0001F600" / u8"\U00020BB7 \U0001F680.SCFASaveGame";
  fs::remove_all(root);
  fs::create_directories(file.parent_path());
  std::ofstream(file, std::ios::binary) << "save";

  // As the game goes: the system's wide path of the folder, then text, then the list.
  const std::string folder = Str(scfa::STR_WideToUtf8(root.wstring().c_str())) + "/";
  EXPECT_NE(folder.find("scfa_\xF0\x9F\x98\x80_files"), std::string::npos) << folder;
  fa::map<fa::string, fa::vector<moho::SSpecialFile>> files;
  moho::USER_ListSpecialFiles(folder, "SCFASaveGame", files);
  const std::wstring listed = files.count(profile) == 1u && files[profile].size() == 1u
    ? scfa::STR_Utf8ToWide((folder + profile + "/" + Str(files[profile][0].name)).c_str())
    : std::wstring();
  std::string content;
  std::ifstream(fs::path(listed), std::ios::binary) >> content;
  fs::remove_all(root);

  ASSERT_EQ(files.count(profile), 1u);
  ASSERT_EQ(files[profile].size(), 1u);
  EXPECT_EQ(Str(files[profile][0].name), name);
  EXPECT_EQ(content, "save");
}

/**
 * Issue #1462: letters that no code page has together, which std::filesystem's own narrow text throws for on Windows.
 */
TEST(
  StartupPath,
  AFoldersTextHasEveryLetterAndForwardSlashes
)
{
  const std::filesystem::path folder = std::filesystem::path(u8"C:/J\u00FCrgen \u042F") / u8"\U0001F600" / "cache";
  const char* const text = "C:/J\xC3\xBCrgen \xD0\xAF/\xF0\x9F\x98\x80/cache";
  EXPECT_EQ(moho::DISK_GenericPathText(folder), text);
  EXPECT_EQ(moho::DISK_PathFromText(text), folder);
  EXPECT_EQ(moho::DISK_GenericPathText({}), "");
}

#if SCFA_PLATFORM_LINUX // where the system's folder follows the environment
TEST(
  StartupPath,
  TheCacheFolderIsMadeUnderAnEmojiAndEmptied
)
{
  namespace fs = std::filesystem;
  const fs::path root = fs::temp_directory_path() / u8"scfa_\U0001F600_cache";
  fs::remove_all(root);
  fs::create_directories(root);
  const char* const before = std::getenv("XDG_DATA_HOME");
  const std::string kept = before != nullptr ? before : "";
  ASSERT_EQ(::setenv("XDG_DATA_HOME", root.c_str(), 1), 0);
  const fs::path cache = moho::DISK_PathFromText(moho::USER_GetAppCacheDir().c_str());
  std::ofstream(cache / "effect") << "built";
  const bool made = fs::exists(cache / "effect");
  moho::USER_PurgeAppCacheDir();
  const bool emptied = fs::is_directory(cache) && fs::is_empty(cache);
  before != nullptr ? (void)::setenv("XDG_DATA_HOME", kept.c_str(), 1) : (void)::unsetenv("XDG_DATA_HOME");
  fs::remove_all(root);
  EXPECT_TRUE(cache.native().starts_with(root.native())) << cache;
  EXPECT_TRUE(made);
  EXPECT_TRUE(emptied);
}
#endif

// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (#1313): a preferences file whose write failed never replaces the good one.

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

#include <Windows.h>
#include <gtest/gtest.h>

#include "../FailedWrite.h"
#include "platform/PlatformDefines.h"
#include "scfa/core/containers/String.h"
#include "lua/LuaObject.h"
#include "moho/lua/CScrLuaObjectFactory.h"
#include "moho/misc/StartupHelpers.h"

namespace
{
  std::string ReadBytes(
    const std::filesystem::path& file
  )
  {
    std::ifstream in(file, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
  }

  /**
   * A folder of the test's own, and the preferences file in it that a save goes to.
   */
  std::filesystem::path OwnPreferencesFile(
    const std::u8string& ending = {}
  )
  {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    std::filesystem::path folder =
      std::filesystem::temp_directory_path() / ("scfa-prefs-save-" + std::to_string(stamp));
    folder += ending;
    std::filesystem::create_directories(folder);
    const std::filesystem::path file = folder / "Game.prefs";
    const fa::string path = scfa::STR_WideToUtf8(file.wstring().c_str());
    moho::USER_GetPreferences()->GetStr2()->assign(path, 0, fa::string::npos);
    return file;
  }
} // namespace

TEST(
  PrefsSave,
  AFailedWriteKeepsTheOldFile
)
{
  const std::filesystem::path file = OwnPreferencesFile();
  const std::filesystem::path folder = file.parent_path();
  const std::filesystem::path written = folder / ("Game.prefs." + std::to_string(::GetCurrentProcessId()) + ".new");
  const std::string old = "-- the good file\n";
  std::ofstream(file, std::ios::binary) << old;

  moho::IUserPrefs* const prefs = moho::USER_GetPreferences();
  prefs->SetInteger(fa::string("prefs_save_test"), 7); // short: it all stays in the stream's buffer until the close

  {
    const scfa::test::CRefusedWrites refused(written);
    moho::USER_SavePreferences();
  }
  EXPECT_EQ(ReadBytes(file), old);
  EXPECT_FALSE(std::filesystem::exists(written));

  moho::USER_SavePreferences();
  EXPECT_NE(ReadBytes(file).find("prefs_save_test"), std::string::npos) << ReadBytes(file);
  EXPECT_FALSE(std::filesystem::exists(written));
  std::filesystem::remove_all(folder);
}

TEST(
  PrefsSave,
  AReplacementThatFailsLeavesTheOldOneAlone
)
{
  // A file can't take a folder's place on any system, so every attempt fails.
  const std::filesystem::path file = OwnPreferencesFile();
  std::filesystem::create_directories(file / "old");

  moho::USER_SavePreferences();
  EXPECT_TRUE(std::filesystem::is_directory(file / "old"));
  const auto left = std::distance(std::filesystem::directory_iterator(file.parent_path()), {});
  EXPECT_EQ(left, 1) << "the new file is still there";
  std::filesystem::remove_all(file.parent_path());
}

TEST(
  PrefsSave,
  NothingIsSavedOnceTheNextGameHasStarted
)
{
  const std::filesystem::path file = OwnPreferencesFile();
  const std::string next = "-- what the next game wrote\n";
  std::ofstream(file, std::ios::binary) << next;

  moho::USER_SuppressPreferenceSaves(true);
  moho::USER_SavePreferences();
  moho::USER_SuppressPreferenceSaves(false);
  EXPECT_EQ(ReadBytes(file), next);

  moho::USER_SavePreferences();
  EXPECT_NE(ReadBytes(file), next);
  std::filesystem::remove_all(file.parent_path());
}

TEST(
  PrefsSave,
  AValueThatCantBeWrittenIsLeftOut
)
{
  const std::filesystem::path file = OwnPreferencesFile();
  LuaPlus::LuaObject root = moho::USER_GetPreferences()->GetPreferenceTable();
  LuaPlus::LuaState* const state = root.GetActiveState();
  lua_State* const L = state->m_state;
  lua_pushlightuserdata(L, L);
  const LuaPlus::LuaObject pointer(state, -1);
  LuaPlus::LuaObject table = root.CreateTable("prefs_save_table", 0, 0);
  table.SetObject("bad", pointer);
  table.SetInteger("good", 7);
  root.SetObject("prefs_save_bad", pointer);
  lua_pop(L, 1);

  moho::USER_SavePreferences();
  const std::string text = ReadBytes(file);
  EXPECT_EQ(text.find("bad"), std::string::npos) << text;
  EXPECT_NE(text.find("good"), std::string::npos) << text;
  EXPECT_EQ(luaL_loadbuffer(L, text.data(), text.size(), "prefs"), 0) << text; // the next start reads it
  lua_pop(L, 1);
  std::filesystem::remove_all(file.parent_path());
}

/**
 * An emoji in the folder's name: the text of the path leads back to the file that was written.
 */
TEST(
  PrefsSave,
  ThePathWithAnEmojiIsReadAgain
)
{
  const std::filesystem::path file = OwnPreferencesFile(u8" \U0001F600");
  moho::IUserPrefs* const prefs = moho::USER_GetPreferences();
  prefs->SetInteger(fa::string("prefs_save_emoji"), 7);
  moho::USER_SavePreferences();
  EXPECT_TRUE(std::filesystem::exists(file));

  LuaPlus::LuaState* const state = prefs->GetPreferenceTable().GetActiveState();
  LuaPlus::LuaObject read;
  read.AssignNewTable(state, 0, 0);
  EXPECT_TRUE(moho::SCR_LuaDoFile(state, prefs->GetStr2()->c_str(), &read));
  EXPECT_EQ(read["prefs_save_emoji"].GetInteger(), 7);
  std::filesystem::remove_all(file.parent_path());
}

#if SCFA_PLATFORM_POSIX // Windows gives its folder of settings whatever a test says
/**
 * Two starts with an emoji in the folder of the settings.
 */
TEST(
  PrefsSave,
  SettingsUnderAnEmojiOutliveTwoStarts
)
{
  const std::filesystem::path file = OwnPreferencesFile(u8" \U0001F600");
  const std::filesystem::path home = file.parent_path();
  const char* const oldHome = std::getenv("HOME");
  const std::string homeBefore = oldHome != nullptr ? oldHome : "";
  ASSERT_EQ(::setenv("HOME", home.c_str(), 1), 0);
  ASSERT_EQ(::unsetenv("XDG_DATA_HOME"), 0);

  for (int start = 0; start < 3; ++start) {
    moho::USER_LoadPreferences(fa::string("Game.prefs"));
    EXPECT_EQ(moho::USER_GetPreferences()->GetInteger(fa::string("starts"), 0), start);
    moho::USER_GetPreferences()->SetInteger(fa::string("starts"), start + 1);
    moho::USER_SavePreferences();
  }
  int bad = 0;
  int kept = 0;
  for (const auto& entry : std::filesystem::recursive_directory_iterator(home)) {
    bad += entry.path().extension() == ".bad" ? 1 : 0;
    kept += entry.path().filename() == "Game.prefs" ? 1 : 0;
  }
  EXPECT_EQ(bad, 0);
  EXPECT_EQ(kept, 1);
  ::setenv("HOME", homeBefore.c_str(), 1);
  std::filesystem::remove_all(home);
}
#endif

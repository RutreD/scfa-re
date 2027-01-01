// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// A profile as a file (Options > Profile, Export and Import): preferences as JSON and back
// (src/moho/app/ProfileFile.h), and what the launcher puts in and takes out (profilefile.lua). And where the UI mods it
// gives a phone are on the disk (src/moho/app/ModFolder.h).

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <system_error>

#include <gtest/gtest.h>

#include "LuaTestSupport.h"
#include "moho/app/ModFolder.h"
#include "moho/app/ProfileFile.h"
#include "moho/misc/FileWaitHandleSet.h"
#include "moho/sim/CVFSImpl.h"

namespace
{
  class LuaProfileText : public scfa_lua_tests::LuaFixture
  {
  protected:
    /**
     * The JSON text of the table `source` returns.
     */
    std::string TextOf(
      const std::string& source
    )
    {
      Run("subject = " + source);
      lua_getglobal(L(), "subject");
      const auto text = moho::profile_file::TableText(L(), lua_gettop(L()));
      lua_pop(L(), 1);
      return text ? *text : "error: " + text.error();
    }

    /**
     * Reads `text` into the global `read`; the error, or nothing.
     */
    std::string ReadText(
      const std::string& text
    )
    {
      const int top = lua_gettop(L());
      const auto pushed = moho::profile_file::PushTable(L(), text);
      if (!pushed) {
        EXPECT_EQ(lua_gettop(L()), top);
        return pushed.error();
      }
      EXPECT_EQ(lua_gettop(L()), top + 1);
      lua_setglobal(L(), "read");
      return {};
    }
  };

  TEST_F(
    LuaProfileText,
    PreferencesComeBackAsTheyWere
  )
  {
    const std::string text = TextOf(R"({
      name = 'Zoë "Z" \\ \n', on = true, off = false, scale = 0.75, count = 12, none = {},
      list = {'a', 'b', {deep = 1}}, sparse = {[1] = 'one', [3] = 'three'}, keys = {['1'] = 'text', ['#1'] = 'hash'},
      mixed = {'first', named = 2},
    })");
    ASSERT_EQ(ReadText(text), "");
    EXPECT_EQ(Str("return read.name"), "Zo\xC3\xAB \"Z\" \\ \n");
    EXPECT_TRUE(Bool("return read.on and read.off == false"));
    EXPECT_EQ(Num("return read.scale"), 0.75);
    EXPECT_EQ(Num("return read.count"), 12);
    EXPECT_TRUE(Bool("return type(read.none) == 'table' and next(read.none) == nil"));
    EXPECT_EQ(Str("return read.list[1] .. read.list[2] .. read.list[3].deep"), "ab1");
    // A key binding's '1' is a text, a list's 1 is a number.
    EXPECT_EQ(Str("return read.sparse[1] .. read.sparse[3]"), "onethree");
    EXPECT_TRUE(Bool("return read.keys['1'] == 'text' and read.keys[1] == nil and read.keys['#1'] == 'hash'"));
    EXPECT_TRUE(Bool("return read.mixed[1] == 'first' and read.mixed.named == 2"));
  }

  TEST_F(
    LuaProfileText,
    TheTextIsTheSameEachTimeAndHasOnlyData
  )
  {
    EXPECT_EQ(
      TextOf("{b = 1, a = {true, 'x'}, f = function() end, nan = 0/0, [2] = 'two'}"),
      R"({"a":[true,"x"],"b":1,"#2":"two"})"
    );
    EXPECT_EQ(TextOf("{}"), "{}");
  }

  TEST_F(
    LuaProfileText,
    WhatIsNoProfileIsAnError
  )
  {
    EXPECT_NE(ReadText(""), "");
    EXPECT_NE(ReadText("{\"a\":"), "");
    EXPECT_NE(ReadText("[1,2]"), "");
    EXPECT_NE(ReadText("return {}"), "");
    std::string deep = "{\"a\":";
    for (int i = 0; i < 100; ++i) {
      deep += "[";
    }
    for (int i = 0; i < 100; ++i) {
      deep += "]";
    }
    EXPECT_NE(ReadText(deep + "}"), "");
    // A table that holds itself ends in an error too.
    Run("loop = {} loop.loop = loop");
    EXPECT_EQ(TextOf("loop").substr(0, 6), "error:");
  }

  class LuaLauncherProfileFile : public scfa_lua_tests::LuaFixture
  {
  protected:
    void SetUp() override
    {
      const std::string path = std::string(SCFA_LAUNCHER_LUA_DIR) + "/profilefile.lua";
      std::ifstream in(path, std::ios::binary);
      ASSERT_TRUE(in.good()) << path;
      const std::string source{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
      LoadLauncherLang();
      Run(R"(
        function LOG() end
        WARN = LOG
        dialogs, uiutil, mods, logic, restart = {}, {}, {}, {}, {}
        function import(path)
          if path == '/scfa/modules/lua/ui/launcher/lang.lua' then return launcherLang end
          if path == '/lua/ui/uiutil.lua' then return uiutil end
          if path == '/lua/mods.lua' then return mods end
          if path == '/lua/options/optionsLogic.lua' then return logic end
          if path == '/scfa/modules/lua/ui/restart.lua' then return restart end
        end
        phone = {platform = 'android', screen = '2316x1080'}
        items = {resolution = {default = '1024', device = true}, zoom = {default = 5}, names = {default = 'on'}}
      )");
      Run(source);
    }

    /**
     * The engine, FAF's Lua and the player's preferences, for an export or import from its button to its end.
     */
    void StandIns()
    {
      Run(R"(
        function ForkThread(run, ...) run(unpack(arg)) end
        function WaitSeconds() end
        function SavePreferences() saved = (saved or 0) + 1 end
        function ExitApplication() end
        function GetFrame() return {Width = function() return 2316 end, Height = function() return 1080 end} end
        function ScfaProfile_Platform() return 'android' end
        prefs = {
          ['profile.current'] = 1,
          ['profile.profiles'] = {{Name = 'Ann', NetName = 'net', options = {zoom = 5, resolution = 'mine', battle = false}}},
        }
        function GetPreference(key) return prefs[key] end
        function SetPreference(key, value) prefs[key] = value end
        function logic.GetOptionsData()
          return {video = {items = {{key = 'resolution', default = '1024'}}}, ui = {items = {{key = 'zoom', default = 5}, {key = 'battle', default = false}}}}
        end
        function GetRenderFeatures() return {device = {class = 'low', options = {battle = {low = 'false'}}}} end
        function restart.Button(proceed) return 'Restart', proceed end
        function uiutil.QuickDialog(_, text, _, first, _, second)
          table.insert(dialogs, {text = text, first = first, second = second})
        end
        disk = {hud = {name = 'HUD', version = 3, ui_only = true}, units = {name = 'Units'}}
        active = {hud = true, units = true}
        function mods.AllMods()
          cache = cache or table.copy(disk)
          return cache
        end
        function mods.ClearCache() cache = nil end
        function mods.GetSelectedMods() return active end
        function mods.SetSelectedMods(selected)
          for uid in selected do assert(cache[uid], uid .. ' is not in the cache') end
          active = selected
        end
        launcher = {}
        function launcher:FetchMod(uid)
          if uid == 'gone' then return false, 'not there' end
          disk[uid] = {name = uid, ui_only = true}
          return true
        end
        function Say(text, bad) said, saidBad = text, bad end
        function table.copy(t) local c = {} for k, v in t do c[k] = v end return c end
      )");
    }
  };

  TEST_F(
    LuaLauncherProfileFile,
    TheFileHasTheOptionsAndTheUiModsThatAreOn
  )
  {
    Run(R"(
      list = ActiveUiMods({
        b = {name = 'Beta', version = 2, ui_only = true}, a = {name = 'Alpha', version = 1, ui_only = true},
        off = {name = 'Off', ui_only = true}, sim = {name = 'Sim'},
      }, {a = true, b = true, sim = true})
      file = Contents({Name = 'Ann', NetName = 'net', SteamId = 5, scfa_profile_login = 'Ann',
        last_dc_ipaddress = '203.0.113.7', last_dc_port = '16010', UserKeyActions = {x = {action = 'UI_Lua'}},
        options = {zoom = 9}, UserKeyMap = {['1'] = 'group1'}}, list, phone)
    )");
    EXPECT_EQ(Num("return table.getn(list)"), 2);
    EXPECT_EQ(Str("return list[1].uid .. list[1].name .. list[1].version .. list[2].uid"), "aAlpha1b");
    EXPECT_TRUE(Bool("return file.profile.NetName == nil and file.profile.SteamId == nil"));
    EXPECT_TRUE(Bool("return file.profile.UserKeyActions == nil and file.profile.scfa_profile_login == nil"));
    EXPECT_TRUE(Bool("return file.profile.last_dc_ipaddress == nil and file.profile.last_dc_port == nil"));
    EXPECT_EQ(
      Str("return file.profile.Name .. file.profile.options.zoom .. file.profile.UserKeyMap['1']"), "Ann9group1"
    );
    EXPECT_EQ(Str("return Read(file).name"), "Ann");
  }

  TEST_F(
    LuaLauncherProfileFile,
    OtherFilesAreRefused
  )
  {
    EXPECT_TRUE(Bool("return Read(nil) == nil and Read({}) == nil and Read({format = 'scfa-re profile'}) == nil"));
    EXPECT_EQ(
      Str("local _, why = Read({format = 'scfa-re profile', version = 2, profile = {}}) return why"),
      "A newer version of the game made this profile file."
    );
    // A uid goes into the vault's search.
    Run(R"(file = Read({format = 'scfa-re profile', version = 1, profile = {Name = 7},
      uiMods = {{uid = 'a-1_b.2'}, {uid = 'x";name=="y'}, {uid = 5}, 'z', {name = 'no uid'}}}))");
    EXPECT_EQ(Num("return table.getn(file.uiMods)"), 1);
    EXPECT_EQ(Str("return file.uiMods[1].uid .. ' ' .. file.name"), "a-1_b.2 Profile");
    // The name is the folder of the profile's saved games and replays: one FAF's profile dialog refuses is none.
    Run(R"(
      function NameOf(name)
        return Read({format = 'scfa-re profile', version = 1, profile = {Name = name}}).name
      end)");
    EXPECT_EQ(Str("return NameOf('..\\\\..\\\\Startup')"), "Profile");
    EXPECT_EQ(Str("return NameOf('a/b') .. NameOf('nul') .. NameOf('Com3')"), "ProfileProfileProfile");
    EXPECT_EQ(Str("return NameOf(' Ann') .. NameOf('x:y') .. NameOf(string.rep('a', 31))"), "ProfileProfileProfile");
    EXPECT_EQ(Str("return NameOf('Ann Bo-2_\\208\\144')"), "Ann Bo-2_\xD0\x90");
  }

  TEST_F(
    LuaLauncherProfileFile,
    AnImportLeavesTheDevicesOwnOptions
  )
  {
    Run(R"(
      file = {name = 'Ann', device = phone, profile = {Name = 'Ann', NetName = 'theirs', skin = 'uef',
        scfa_device_class = 'high',
        options = {resolution = 'theirs', ui_scale = 1.75, zoom = 9, names = 'off', mod_option = true}}}
      current = {Name = 'Bo', NetName = 'mine', scfa_device_class = 'low',
        options = {resolution = 'mine', ui_scale = 1, zoom = 1, touch_scheme = 'griff'}}
      same = Imported(file, 'Ann 2', current, items, phone)
      other = Imported(file, 'Ann 2', current, items, {platform = 'windows', screen = '2316x1080'})
    )");
    EXPECT_EQ(Str("return same.Name .. same.NetName .. same.skin"), "Ann 2mineuef");
    EXPECT_EQ(Str("return same.options.resolution .. same.options.ui_scale"), "theirs1.75");
    EXPECT_EQ(Str("return other.options.resolution .. other.options.ui_scale"), "mine1");
    EXPECT_EQ(Num("return other.options.zoom"), 9);
    EXPECT_TRUE(Bool("return other.options.names == 'off' and other.options.mod_option"));
    // The class goes with the options that were filled for it; what the file's device doesn't know stays.
    EXPECT_EQ(Str("return same.scfa_device_class .. other.scfa_device_class"), "highlow");
    EXPECT_EQ(Str("return other.options.touch_scheme"), "griff");
  }

  /**
   * FAF puts some of a profile's own values into console commands too, beside its options (its overlay filters and
   * range rings: ConExecute(key .. ' ' .. tostring(value))), and the console runs what follows a ';' as a command of
   * its own. A table goes into none whole: FAF's escaped notify messages stay.
   */
  TEST_F(
    LuaLauncherProfileFile,
    AnImportLeavesOutWhatCouldEndACommandOutsideTheOptionsToo
  )
  {
    Run(R"(
      file = {name = 'Ann', device = phone, profile = {Name = 'Ann', range_RenderDirectFire = 'true; quit',
        Notify_Messages_ESC = {'\\\\u54\\\\u65'}, ['x;y'] = true, skin = 'uef', UserKeyMap = {['1'] = 'group1'},
        options = {zoom = 3, ['zoom;quit'] = 1}}}
      imported = Imported(file, 'Ann', {options = {}}, items, phone)
    )");
    EXPECT_TRUE(Bool("return imported.range_RenderDirectFire == nil and imported['x;y'] == nil"));
    EXPECT_EQ(Str("return imported.Notify_Messages_ESC[1]"), "\\\\u54\\\\u65");
    EXPECT_TRUE(Bool("return imported.options.zoom == 3 and imported.options['zoom;quit'] == nil"));
    EXPECT_EQ(Str("return imported.skin .. imported.UserKeyMap['1']"), "uefgroup1");
  }

  TEST_F(
    LuaLauncherProfileFile,
    TheImportIsTheProfileASignInFinds
  )
  {
    // Signed in, the launcher uses the profile named after the login: that has to be the new one.
    Run(R"(
      file = {name = 'Phone', device = phone, profile = {options = {}}}
      profiles = {{Name = 'Bo 2'}, {Name = 'Bo', scfa_profile_login = 'Bo'}}
      name, renamed = Add(profiles, 2, file, items, phone))");
    EXPECT_EQ(Str("return name .. ', ' .. renamed .. ', ' .. profiles[1].Name"), "Bo, Bo 3, Bo 2");
    EXPECT_EQ(Str("return profiles[2].Name .. ', ' .. profiles[3].Name"), "Bo 3, Bo");
    EXPECT_EQ(Str("return profiles[3].scfa_profile_login"), "Bo");
    // Without a sign-in it keeps the file's.
    Run("profiles = {{Name = 'Player'}} name, renamed = Add(profiles, 1, file, items, phone)");
    EXPECT_TRUE(Bool("return name == 'Phone' and renamed == nil and profiles[1].Name == 'Player'"));
  }

  TEST_F(
    LuaLauncherProfileFile,
    AnOptionThatCouldRunACommandIsLeftOut
  )
  {
    Run(R"(
      file = {name = 'A', device = {}, profile = {options = {names = 'on; UI_Lua LOG(1)', zoom = '9', free = 'a"b',
        nested = {x = 'a\nb'}, fine = 'Arial Bold', list = {'one', 'two'}}}}
      options = Imported(file, 'A', {}, items, phone).options
    )");
    EXPECT_TRUE(Bool("return options.names == nil and options.zoom == nil and options.free == nil"));
    EXPECT_TRUE(Bool("return options.nested == nil and options.fine == 'Arial Bold' and options.list[2] == 'two'"));
  }

  TEST_F(
    LuaLauncherProfileFile,
    AnExportSavesTheProfileInUse
  )
  {
    StandIns();
    Run(R"(
      function ScfaProfile_Export(name, contents) fileName, file = name, contents return true end
      function ScfaProfile_Answer() return {chosen = true} end
      Export(Say))");
    EXPECT_EQ(Str("return fileName .. ' ' .. file.profile.Name"), "scfa-re-profile.json Ann");
    EXPECT_EQ(Str("return file.device.platform .. file.device.screen"), "android2316x1080");
    EXPECT_EQ(Str("return file.uiMods[1].uid .. table.getn(file.uiMods)"), "hud1");
    EXPECT_EQ(Str("return said"), "Saved, with 1 UI mod in the list.");
    Run("said = nil function ScfaProfile_Answer() return {chosen = false} end Export(Say)");
    EXPECT_TRUE(Bool("return said == nil")) << "the player cancelled";
    Run("function ScfaProfile_Answer() return {chosen = false, why = 'disk full'} end Export(Say)");
    EXPECT_TRUE(Bool("return said == \"Can't export it: disk full\" and saidBad"));
  }

  TEST_F(
    LuaLauncherProfileFile,
    AnImportMakesAProfileAndGetsTheModsThatAreMissing
  )
  {
    StandIns();
    Run(R"(
      file = {format = 'scfa-re profile', version = 1, profile = {Name = 'Ann', options = {zoom = 9, battle = true}},
        uiMods = {{uid = 'hud', name = 'HUD'}, {uid = 'new', name = 'New'}, {uid = 'gone', name = 'Gone'}}}
      function ScfaProfile_Import() return true end
      function ScfaProfile_Answer() return {chosen = true, data = file} end
      finished = 0
      Import(launcher, Say, function() finished = finished + 1 end))");
    EXPECT_EQ(Num("return table.getn(prefs['profile.profiles'])"), 1) << "nothing before the player says so";
    EXPECT_TRUE(Bool("return string.find(dialogs[1].text, 'HUD, New, Gone', 1, true) ~= nil"));
    Run("dialogs[1].first()");
    EXPECT_EQ(Num("return prefs['profile.current']"), 2);
    EXPECT_EQ(Str("return prefs['profile.profiles'][1].Name .. prefs['profile.profiles'][1].options.zoom"), "Ann 25");
    EXPECT_EQ(Str("return prefs['profile.profiles'][2].Name .. prefs['profile.profiles'][2].options.zoom"), "Ann9");
    EXPECT_EQ(Str("return prefs['profile.profiles'][2].options.resolution"), "mine");
    EXPECT_TRUE(Bool("return prefs['profile.profiles'][2].options.battle == false"))
      << "an option of the device's class";
    EXPECT_TRUE(Bool("return active.hud and active.new and active.units and active.gone == nil"));
    EXPECT_EQ(
      Str("return said"),
      "Imported as the profile Ann. The one before is now Ann 2. 2 UI mods are on. Not on: Gone (not there)."
    );
    EXPECT_TRUE(Bool("return saidBad and finished == 1 and table.getn(dialogs) == 2"));

    // The mods alone: no profile, and a dialog only for what is missing.
    Run("file.uiMods[3] = nil dialogs = {} Import(launcher, Say, function() end) dialogs[1].second()");
    EXPECT_EQ(Num("return table.getn(prefs['profile.profiles'])"), 2);
    EXPECT_EQ(Str("return said"), "2 UI mods are on.");
    EXPECT_EQ(Num("return table.getn(dialogs)"), 1);

    // A file can't turn on a mod that changes the game itself, whether it is here or the vault has it.
    Run(R"(
      active = {}
      function launcher:FetchMod(uid)
        if uid == 'gone' then return false, 'not there' end
        disk[uid] = {name = uid}
        return true
      end
      file.uiMods = {{uid = 'units', name = 'Units'}, {uid = 'gone', name = 'Gone'}, {uid = 'sim', name = 'Sim'},
        {uid = 'hud', name = 'HUD'}}
      Import(launcher, Say, function() end) dialogs[2].second())");
    EXPECT_TRUE(Bool("return active.hud and active.units == nil and active.sim == nil"));
    EXPECT_EQ(Str("return said"), "1 UI mod is on. Not on: Units, Sim (it is no UI mod), Gone (not there).");
  }

  TEST_F(
    LuaLauncherProfileFile,
    AComputersUiModsAreOnAtThePhonesNextStart
  )
  {
    StandIns();
    Run("disk.hud.location = '/mods/hud' list, folders = ForShare()");
    EXPECT_TRUE(Bool("return table.getn(folders) == 1 and folders[1] == '/mods/hud'")) << "as the game mounts it";
    EXPECT_TRUE(
      Bool("return table.getn(list.uiMods) == 1 and list.uiMods[1].uid == 'hud' and next(list.profile) == nil")
    );

    // On the phone the engine has moved the folders and gives the list, once.
    Run(R"(
      active = {units = true}
      list.uiMods[2] = {uid = 'packed', name = 'Packed'}
      function FafLibrary_TakeSharedMods() local given = list list = nil return given end
      launcher.notify = {Add = function(self, kind, title, text) notice = text end}
      TurnOnShared(launcher, TakeShared()))");
    EXPECT_TRUE(Bool("return active.hud and active.units and active.packed == nil and notice == nil"));
    EXPECT_EQ(Str("return dialogs[1].text"), "1 UI mod is on. Not on: Packed (it is not installed).");

    Run("TurnOnShared(launcher, TakeShared())");
    EXPECT_TRUE(Bool("return table.getn(dialogs) == 1 and notice == nil")) << "nothing waits any more";

    Run(R"(
      list = {format = 'scfa-re profile', version = 1, profile = {}, uiMods = {{uid = 'hud'}}}
      TurnOnShared(launcher, TakeShared()))");
    EXPECT_EQ(Str("return notice"), "1 UI mod is on.");
    EXPECT_EQ(Num("return table.getn(dialogs)"), 1);
  }

  void Put(
    std::string& out,
    const std::uint32_t value,
    const int bytes
  )
  {
    for (int i = 0; i < bytes; ++i) {
      out.push_back(static_cast<char>(value >> (8 * i)));
    }
  }

  /**
   * An archive that lists the empty file `name`, which is all a lookup reads of one.
   */
  void WriteArchive(
    const std::filesystem::path& path,
    const std::string& name
  )
  {
    std::string directory;
    Put(directory, 0x02014B50u, 4);
    Put(directory, 20, 2);      // made by
    Put(directory, 20, 2);      // needed
    directory.append(20, '\0'); // stored, no size
    Put(directory, static_cast<std::uint32_t>(name.size()), 2);
    directory.append(16, '\0'); // no more fields; its data would be at 0
    directory += name;
    std::string end;
    Put(end, 0x06054B50u, 4);
    Put(end, 0, 4);
    Put(end, 1, 2);
    Put(end, 1, 2);
    Put(end, static_cast<std::uint32_t>(directory.size()), 4);
    Put(end, 0, 4); // the directory starts the file
    Put(end, 0, 2);
    std::ofstream(path, std::ios::binary) << directory << end;
  }

  TEST(
    ModFolderOnDisk,
    IsTheFolderThatTheMountedModCameFrom
  )
  {
    // As FAF mounts the vault's mods: each folder at /mods/<its name>.
    const std::filesystem::path root = std::filesystem::temp_directory_path() / "scfa-mod-folder-test";
    std::error_code error;
    std::filesystem::remove_all(root, error);
    const std::filesystem::path folder = root / "Vault" / "mods" / "HUD Plus";
    std::filesystem::create_directories(folder);
    std::ofstream(folder / "mod_info.lua", std::ios::binary) << "name = 'HUD Plus'";
    WriteArchive(root / "packed.scd", "packed/mod_info.lua");
    fa::vector<moho::SVFSMountPoint> mounts;
    mounts.push_back(moho::SVFSMountPoint(folder.string().c_str(), "/mods/HUD Plus"));
    mounts.push_back(moho::SVFSMountPoint((root / "packed.scd").string().c_str(), "/mods"));
    auto vfs = std::make_unique<moho::CVFSImpl>(mounts, root);
    moho::CVirtualFileSystem* const before = moho::DISK_ExchangeVFS(vfs.get());

    // mods.lua's locations are the folders of what this finds.
    fa::vector<fa::string> infos;
    vfs->EnumerateFiles("/mods", "*mod_info.lua", true, &infos);
    ASSERT_EQ(infos.size(), 2u);
    EXPECT_EQ(infos[0].view(), "/mods/hud plus/mod_info.lua");
    EXPECT_EQ(infos[1].view(), "/mods/packed/mod_info.lua");

    const auto found = moho::ModFolderOnDisk("/mods/hud plus");
    const auto packed = moho::ModFolderOnDisk("/mods/packed");
    const auto gone = moho::ModFolderOnDisk("/mods/gone");
    (void)moho::DISK_ExchangeVFS(before);
    vfs.reset();

    ASSERT_TRUE(found.has_value()) << found.error();
    EXPECT_TRUE(std::filesystem::equivalent(*found, folder, error)) << found->string();
    EXPECT_EQ(found->filename(), "HUD Plus") << "the disk's spelling";
    EXPECT_EQ(packed.error_or(""), "it is in an archive");
    EXPECT_EQ(gone.error_or(""), "it isn't there any more");
    std::filesystem::remove_all(root, error);
  }
} // namespace

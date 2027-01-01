// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// scfa-re-setup's entries in a Linux desktop's menu and on the desktop itself (tools/setup/PlatformPosix.cpp): where
// they go, what they say, what an update and an uninstall do to them, and links and copies of the player's own.

#include <gtest/gtest.h>

#include "SetupTestSupport.h"
#include "platform/Process.h"
#include "platform/posix/Freedesktop.h"

namespace
{
  using namespace scfa::setup;
  using namespace scfa::setup::test;
} // namespace

// Setup names the picture, and another script packs it: only a release would show that they don't agree.
TEST(
  SetupDesktopEntry,
  ThePackageHasThePicture
)
{
  const std::string script = Read(std::filesystem::path(SCFA_SOURCE_DIR) / "tools/release/linux/package.sh");
  EXPECT_TRUE(script.contains(std::string("\"$stage/") + platform::posix::kDesktopIcon + "\"\n"));
}

#if SCFA_PLATFORM_LINUX // _LINUX: menu entries, and the desktop's
namespace
{
  /**
   * A home folder with a desktop of its own name, as a German system has it, and a `gio` that only takes notes.
   */
  class SetupDesktopEntries : public SetupTest
  {
  protected:
    void SetUp() override
    {
      SetupTest::SetUp();
      CurrentHooks().makeShortcuts = nullptr; // the real ones
      for (const char* const name : {"HOME", "PATH", "XDG_CONFIG_HOME", "XDG_DESKTOP_DIR"}) {
        const char* const value = std::getenv(name);
        mSaved.emplace_back(name, value != nullptr ? std::optional<std::string>(value) : std::nullopt);
        ::unsetenv(name);
      }
      SetEnv("HOME", mHome.Path().string());
      SetEnv("PATH", (mHome / "programs").string());
      Write(mHome / ".config/user-dirs.dirs", "XDG_DESKTOP_DIR=\"$HOME/Schreibtisch\"\n");
      std::filesystem::create_directories(mHome / "Schreibtisch");
      Gio(0);
    }

    void TearDown() override
    {
      for (const auto& [name, value] : mSaved) {
        if (value) {
          SetEnv(name.c_str(), *value);
        } else {
          ::unsetenv(name.c_str());
        }
      }
      SetupTest::TearDown();
    }

    /**
     * The `gio` on PATH: writes its arguments down and ends with this code.
     */
    void Gio(
      const int code
    )
    {
      const std::filesystem::path gio = mHome / "programs/gio";
      Write(
        gio,
        "#!/bin/sh\nprintf '%s\\n' \"$*\" >> '" + (mHome / "gio.txt").string() + "'\nexit " + std::to_string(code) +
          "\n"
      );
      std::filesystem::permissions(gio, std::filesystem::perms::owner_all);
    }

    /**
     * One run of setup with a package of this version: as the player starts it, or as the game's updater does.
     */
    void Run(
      const System& s,
      const std::string& version,
      const bool update
    )
    {
      const std::string name = "scfa-engine-" + version + "-linux-x64.tar.gz";
      MakeTarGz(
        mPackages / name,
        {{"ForgedAlliance", version, true}, {"scfa-launch", version, true}, {"scfa-re.png", "a picture"}}
      );
      const auto package = LocalPackage(s, mPackages / name);
      ASSERT_TRUE(package.has_value()) << package.error();
      Options o;
      o.yes = true;
      o.noShortcut = update;
      const auto installed = Install(s, o, *package);
      ASSERT_TRUE(installed.has_value()) << installed.error();
    }

    [[nodiscard]] System Linux() const
    {
      return FakeSystem("-linux-x64.tar.gz", "ForgedAlliance");
    }

    TempDir mHome;
    TempDir mPackages;
    const std::filesystem::path mMenu = mData / "applications/scfa-re.desktop";
    const std::filesystem::path mDesktop = mHome / "Schreibtisch/scfa-re.desktop";

  private:
    std::vector<std::pair<std::string, std::optional<std::string>>> mSaved;
  };

  bool Executable(
    const std::filesystem::path& file
  )
  {
    using std::filesystem::perms;
    return (std::filesystem::status(file).permissions() & perms::owner_exec) != perms::none;
  }

  /**
   * The lines of an entry that start with `key`=.
   */
  std::vector<std::string> Values(
    const std::filesystem::path& entry,
    const std::string& key
  )
  {
    std::vector<std::string> out;
    std::ifstream in(entry);
    for (std::string line; std::getline(in, line);) {
      if (line.starts_with(key + "=")) {
        out.push_back(line.substr(key.size() + 1));
      }
    }
    return out;
  }
  using Lines = std::vector<std::string>;
} // namespace

TEST_F(
  SetupDesktopEntries,
  TheMenuAndTheDesktopGetTheGameWithItsPicture
)
{
  const System s = Linux();
  Run(s, "v1", false);
  for (const std::filesystem::path& entry : {mMenu, mDesktop}) {
    EXPECT_TRUE(std::filesystem::is_regular_file(entry)) << entry;
    EXPECT_TRUE(Executable(entry)) << entry;
    EXPECT_EQ(Values(entry, "Icon"), Lines{(s.installDir / "scfa-re.png").string()}) << entry;
    EXPECT_EQ(Values(entry, "Exec"), Lines{"\"" + (s.installDir / "scfa-launch").string() + "\""}) << entry;
    // By this name a desktop finds the entry of a running window: the id of the game's windows, and the entry's own.
    EXPECT_EQ(Values(entry, "StartupWMClass"), Lines{platform::posix::kDesktopAppId}) << entry;
    EXPECT_EQ(entry.stem(), platform::posix::kDesktopAppId);
    if (constexpr char kValidator[] = "/usr/bin/desktop-file-validate"; Exists(kValidator)) {
      const auto checked = platform::process::Run(kValidator, {entry.string()}, std::chrono::seconds(30));
      ASSERT_TRUE(checked.has_value()) << checked.error();
      EXPECT_EQ(checked->exitCode, 0) << checked->out << checked->err;
    }
  }
  const auto record = ReadRecord(s.installDir);
  ASSERT_TRUE(record.has_value());
  EXPECT_EQ(record->shortcuts, (Lines{mMenu.string(), mDesktop.string()}));
  EXPECT_EQ(Read(mHome / "gio.txt"), "set " + mDesktop.string() + " metadata::trusted true\n");

  Options yes;
  yes.yes = true;
  ASSERT_TRUE(Uninstall(s, yes).has_value());
  EXPECT_FALSE(Exists(mMenu));
  EXPECT_FALSE(Exists(mDesktop));
}

TEST_F(
  SetupDesktopEntries,
  NothingDependsOnGio
)
{
  Gio(1);
  Run(Linux(), "v1", false);
  EXPECT_TRUE(Exists(mDesktop));
  std::filesystem::remove(mHome / "programs/gio");
  Run(Linux(), "v2", false);
  EXPECT_TRUE(Exists(mDesktop));
}

/**
 * xdg-user-dirs says "$HOME/" for a folder that the player switched off.
 */
TEST_F(
  SetupDesktopEntries,
  WithoutADesktopOnlyTheMenuGetsOne
)
{
  const System s = Linux();
  const auto entries = [&] {
    return CreateShortcuts(s, [](const std::filesystem::path&) {
      return true;
    });
  };
  Write(mHome / ".config/user-dirs.dirs", "XDG_DESKTOP_DIR=\"$HOME/\"\n");
  EXPECT_EQ(entries(), Lines{mMenu.string()});
  EXPECT_FALSE(Exists(mHome / "scfa-re.desktop"));

  Write(mHome / ".config/user-dirs.dirs", "XDG_DESKTOP_DIR=\"$HOME/Bureau\"\n");
  EXPECT_EQ(entries(), Lines{mMenu.string()});
  EXPECT_FALSE(Exists(mHome / "Bureau"));

  // No file names it: the folder that systems without xdg-user-dirs have.
  std::filesystem::remove(mHome / ".config/user-dirs.dirs");
  EXPECT_EQ(entries(), Lines{mMenu.string()});
  std::filesystem::create_directories(mHome / "Desktop");
  EXPECT_EQ(entries(), (Lines{mMenu.string(), (mHome / "Desktop/scfa-re.desktop").string()}));
}

TEST_F(
  SetupDesktopEntries,
  PathsAreWrittenAsTheFormatWantsThem
)
{
  System s = Linux();
  s.installDir = mInstall / "a \\ b";
  Write(s.installDir / "scfa-re.png", "a picture");
  ASSERT_TRUE(CreateShortcuts(s, [](const std::filesystem::path&) {
    return true;
  }).has_value());
  EXPECT_EQ(Values(mMenu, "Icon"), Lines{(mInstall / "a \\\\ b/scfa-re.png").string()});
  EXPECT_EQ(Values(mMenu, "Path"), Lines{(mInstall / "a \\\\ b").string()});

  // The package of an older release.
  std::filesystem::remove(s.installDir / "scfa-re.png");
  ASSERT_TRUE(CreateShortcuts(s, [](const std::filesystem::path&) {
    return true;
  }).has_value());
  EXPECT_EQ(Values(mMenu, "Icon"), Lines{});
}

TEST_F(
  SetupDesktopEntries,
  AnUpdateLeavesARemovedEntryRemoved
)
{
  const System s = Linux();
  Run(s, "v1", false);
  std::filesystem::remove(mDesktop);
  Write(mMenu, "of the old version");
  Run(s, "v2", true);
  EXPECT_FALSE(Exists(mDesktop));
  EXPECT_EQ(Values(mMenu, "Icon").size(), 1u);
  Run(s, "v3", true); // also once the record no longer names it
  EXPECT_FALSE(Exists(mDesktop));
  Run(s, "v4", false); // the player runs setup again
  EXPECT_TRUE(Exists(mDesktop));
}

/**
 * The installs from before setup made an entry on the desktop, whose record names only the menu's.
 */
TEST_F(
  SetupDesktopEntries,
  AnUpdateOfAnOlderInstallPutsNothingOnTheDesktop
)
{
  const System s = Linux();
  std::filesystem::rename(mDesktop.parent_path(), mHome / "away");
  Run(s, "v1", false);
  std::filesystem::rename(mHome / "away", mDesktop.parent_path());
  Write(mMenu, "[Desktop Entry]\n");
  Run(s, "v2", true);
  EXPECT_FALSE(Exists(mDesktop));
  EXPECT_EQ(Values(mMenu, "Icon").size(), 1u); // the menu's gets its picture

  // A copy that the player made and may have changed stays as it is.
  Write(mDesktop, "the player's");
  Run(s, "v3", true);
  EXPECT_EQ(Read(mDesktop), "the player's");
  const auto record = ReadRecord(s.installDir);
  ASSERT_TRUE(record.has_value());
  EXPECT_EQ(record->shortcuts, Lines{mMenu.string()});
}

/**
 * A player who linked the menu's entry to the desktop has one entry before and after, and an uninstall leaves no link
 * to nothing behind.
 */
TEST_F(
  SetupDesktopEntries,
  ALinkToTheMenusEntryBecomesAnEntry
)
{
  const System s = Linux();
  for (const bool update : {true, false}) {
    std::filesystem::rename(mDesktop.parent_path(), mHome / "away");
    Run(s, "v1", false);
    std::filesystem::rename(mHome / "away", mDesktop.parent_path());
    std::filesystem::create_symlink(mMenu, mDesktop);
    Run(s, "v2", update);
    EXPECT_FALSE(std::filesystem::is_symlink(mDesktop));
    EXPECT_EQ(Read(mDesktop), Read(mMenu));
    EXPECT_EQ(Values(mMenu, "Icon").size(), 1u);
    const auto files = std::filesystem::directory_iterator(mDesktop.parent_path());
    EXPECT_EQ(std::distance(begin(files), end(files)), 1);
    Options yes;
    yes.yes = true;
    ASSERT_TRUE(Uninstall(s, yes).has_value());
    EXPECT_FALSE(Exists(mMenu));
    EXPECT_FALSE(std::filesystem::exists(std::filesystem::symlink_status(mDesktop)));
  }
}

/**
 * ~/Desktop as a link to the desktop's real folder: the entry that the record names by the link is the new one too.
 */
TEST_F(
  SetupDesktopEntries,
  AnEntryUnderAnotherNameOfItsFolderStays
)
{
  const System s = Linux();
  std::filesystem::create_directory_symlink(mDesktop.parent_path(), mHome / "Desktop");
  Write(mHome / ".config/user-dirs.dirs", "XDG_DESKTOP_DIR=\"$HOME/Desktop\"\n");
  Run(s, "v1", false);
  Write(mHome / ".config/user-dirs.dirs", "XDG_DESKTOP_DIR=\"$HOME/Schreibtisch\"\n");
  Run(s, "v2", true);
  EXPECT_TRUE(Exists(mDesktop));
  const auto record = ReadRecord(s.installDir);
  ASSERT_TRUE(record.has_value());
  EXPECT_EQ(record->shortcuts, (Lines{mMenu.string(), mDesktop.string()}));
}
#endif

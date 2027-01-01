// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// What macOS needs to turn Game Mode on for the client: the built client is an app bundle that declares itself a
// game, and full screen covers the display. The rule and its measurements:
// https://github.com/Draiget/scfa-re/blob/master/docs/playing/DISPLAY.md#game-mode-on-macos

#include <gtest/gtest.h>

#include <CoreFoundation/CoreFoundation.h>
#include <SDL3/SDL.h>

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <system_error>
#include <type_traits>

#include "platform/ProgramFolder.h"
#include "platform/Window.h"

namespace
{
  constexpr const char* kNoGameMode = "macOS will not turn Game Mode on for the player: ";

  /**
   * Releases an object of Core Foundation.
   */
  struct Release
  {
    void operator()(
      const CFTypeRef object
    ) const
    {
      CFRelease(object);
    }
  };
  /**
   * Owns a reference from a Create or Copy function. One from a Get function belongs to its container.
   */
  template <typename Ref>
  using Owned = std::unique_ptr<std::remove_pointer_t<Ref>, Release>;

  const std::filesystem::path kBundle = SCFA_TEST_CLIENT_BUNDLE;
  const std::filesystem::path kBuild = SCFA_TEST_BUILD_FOLDER;

  /**
   * The built client as macOS reads it.
   */
  class MacGameModeBundle : public ::testing::Test
  {
  protected:
    void SetUp() override
    {
      const std::string path = kBundle.string();
      const Owned<CFURLRef> url(CFURLCreateFromFileSystemRepresentation(
        nullptr, reinterpret_cast<const UInt8*>(path.c_str()), static_cast<CFIndex>(path.size()), true
      ));
      ASSERT_NE(url, nullptr);
      mBundle.reset(CFBundleCreate(nullptr, url.get()));
      ASSERT_NE(mBundle, nullptr) << kNoGameMode << path << " is no app bundle";
    }

    /**
     * The Info.plist's value for `key`; null when it has none. The bundle keeps it.
     */
    [[nodiscard]] CFTypeRef Value(
      const CFStringRef key
    ) const
    {
      return CFBundleGetValueForInfoDictionaryKey(mBundle.get(), key);
    }

    /**
     * The Info.plist's text for `key`; empty when it has none.
     */
    [[nodiscard]] std::string Text(
      const CFStringRef key
    ) const
    {
      const CFTypeRef value = Value(key);
      char text[256]{};
      if (
        value == nullptr || CFGetTypeID(value) != CFStringGetTypeID() ||
        !CFStringGetCString(static_cast<CFStringRef>(value), text, sizeof(text), kCFStringEncodingUTF8)
      ) {
        return {};
      }
      return text;
    }

    Owned<CFBundleRef> mBundle;
  };
} // namespace

TEST_F(
  MacGameModeBundle,
  DeclaresGameModeSupport
)
{
  const CFTypeRef value = Value(CFSTR("LSSupportsGameMode"));
  EXPECT_TRUE(value != nullptr && CFEqual(value, kCFBooleanTrue))
    << kNoGameMode << "the client's Info.plist does not set LSSupportsGameMode to true";
}

TEST_F(
  MacGameModeBundle,
  IsInAGamesCategory
)
{
  const std::string category = Text(CFSTR("LSApplicationCategoryType"));
  EXPECT_EQ(category, "public.app-category.strategy-games")
    << kNoGameMode << "LSApplicationCategoryType, by which a macOS without LSSupportsGameMode can know a game, is '"
    << category << "' in the client's Info.plist";
}

TEST_F(
  MacGameModeBundle,
  IsAnAppAroundTheClient
)
{
  EXPECT_EQ(Text(CFSTR("CFBundlePackageType")), "APPL") << kNoGameMode << "the client's bundle is no app";
  const std::filesystem::path program = kBundle / "Contents/MacOS" / Text(CFSTR("CFBundleExecutable"));
  EXPECT_TRUE(std::filesystem::is_regular_file(program))
    << kNoGameMode << "the client's bundle names no program of its own (" << program << ")";
  // Where the build puts the client, so that a bundle left by an earlier build does not hide a bare executable.
  EXPECT_EQ(std::filesystem::path(SCFA_TEST_CLIENT_PROGRAM), program)
    << kNoGameMode << "the build makes the client outside the app bundle";
}

/**
 * The path in the README and in players' scripts.
 */
TEST_F(
  MacGameModeBundle,
  TheBuildFoldersClientIsTheBundles
)
{
  std::error_code error;
  EXPECT_TRUE(std::filesystem::equivalent(kBuild / "scfa_client", kBundle / "Contents/MacOS/scfa_client", error))
    << kNoGameMode << kBuild / "scfa_client" << " is not the program in the app bundle";
}

/**
 * The engine looks for its own files beside its program.
 */
TEST_F(
  MacGameModeBundle,
  ReachesTheEnginesFiles
)
{
  for (const char* const name : {"scfa", "scfa-lua.nx2", "libMoltenVK.dylib", "libdxcompiler.dylib"}) {
    std::error_code error;
    EXPECT_TRUE(std::filesystem::equivalent(kBuild / name, kBundle / "Contents/MacOS" / name, error))
      << "The game will not start or will lack features: its app bundle does not lead to " << kBuild / name;
  }
  // The client's build makes none of these for sure: a server, the program that simulates carried players, a sign-in
  // tool of the player, and a texture archive.
  for (const char* const name : {"server", "headless_live", "faf-uid", "scfa-ui.nx2"}) {
    std::error_code error;
    const std::filesystem::path link = std::filesystem::read_symlink(kBundle / "Contents/MacOS" / name, error);
    EXPECT_EQ(link, std::filesystem::path("../../..") / name)
      << "The game or its launcher will not find " << name << " when it is there";
  }
}

/**
 * What the game writes beside its program is beside the bundle, not in it.
 * The menu bar says it, and the Dock shows it: https://github.com/Draiget/scfa-re/issues/878
 */
TEST_F(
  MacGameModeBundle,
  HasTheGamesNameAndIcon
)
{
  EXPECT_EQ(Text(CFSTR("CFBundleDisplayName")), "Forged Alliance");
  // Apple takes numbers only:
  // https://developer.apple.com/documentation/bundleresources/information-property-list/cfbundleshortversionstring
  EXPECT_EQ(Text(CFSTR("CFBundleShortVersionString")), "0.0.0");
  const std::filesystem::path icon = kBundle / "Contents/Resources" / (Text(CFSTR("CFBundleIconFile")) + ".icns");
  std::error_code error;
  const std::uintmax_t bytes = std::filesystem::file_size(icon, error);
  EXPECT_TRUE(!error && bytes > 10'000U) << "the Dock shows a program without an icon: " << icon;
}

/**
 * The crash reports and the replays' keyframes go to the build folder, where `scfa` and the player look for them.
 */
TEST_F(
  MacGameModeBundle,
  WritesBesideTheBundle
)
{
  EXPECT_EQ(platform::ProgramFolder((kBundle / "Contents/MacOS/scfa_client").string()), kBuild.string() + "/");
}

/**
 * Game Mode is on only while the game covers the display. SDL's dummy driver keeps the window off the screen; what the
 * engine asks of SDL is the same.
 */
TEST(
  MacGameModeWindow,
  BorderlessFullScreenCoversTheDisplay
)
{
  ASSERT_TRUE(SDL_SetHintWithPriority(SDL_HINT_VIDEO_DRIVER, "dummy", SDL_HINT_OVERRIDE));
  ASSERT_TRUE(platform::window::Init()) << SDL_GetError();
  // A plain window: the engine's own asks for Vulkan, which this driver has not.
  const std::unique_ptr<SDL_Window, decltype(&SDL_DestroyWindow)> owned(
    SDL_CreateWindow("Game Mode test", 64, 48, 0), &SDL_DestroyWindow
  );
  SDL_Window* const window = owned.get();
  ASSERT_NE(window, nullptr) << SDL_GetError();

  (void)platform::window::SetDesktopFullscreen(window);
  EXPECT_NE(SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN, 0u)
    << kNoGameMode << "the borderless window is not in the window system's full screen";
  SDL_Rect display{};
  ASSERT_TRUE(SDL_GetDisplayBounds(SDL_GetDisplayForWindow(window), &display)) << SDL_GetError();
  int width = 0;
  int height = 0;
  ASSERT_TRUE(SDL_GetWindowSize(window, &width, &height)) << SDL_GetError();
  EXPECT_EQ(width, display.w) << kNoGameMode << "the window does not cover the display";
  EXPECT_EQ(height, display.h) << kNoGameMode << "the window does not cover the display";
}

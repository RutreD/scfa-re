// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// One function may give the display another mode (platform::window::SetFullscreenMode), and not on macOS, where the
// resolution and refresh rate of the whole display changed with the game: https://github.com/Draiget/scfa-re/issues/876
// Read from the sources, as a mode switch can't be tried without a player's display.

#include <cctype>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

#include <gtest/gtest.h>

#include "platform/Window.h"

namespace
{
  struct Source
  {
    std::string path; ///< from src/, with '/'
    std::string text; ///< without white space, so that a line break inside a call doesn't matter
  };

  const std::vector<Source>& Sources()
  {
    static const std::vector<Source> sources = [] {
      std::vector<Source> read;
      const std::filesystem::path root = SCFA_TEST_SRC_DIR;
      for (const auto& entry : std::filesystem::recursive_directory_iterator(root)) {
        const std::string extension = entry.path().extension().string();
        if (
          extension != ".cpp" && extension != ".h" && extension != ".hpp" && extension != ".inl" && extension != ".mm"
        ) {
          continue;
        }
        std::ifstream file(entry.path(), std::ios::binary);
        std::string text{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
        std::erase_if(text, [](const unsigned char c) {
          return std::isspace(c) != 0;
        });
        read.push_back({entry.path().lexically_relative(root).generic_string(), std::move(text)});
      }
      return read;
    }();
    return sources;
  }

  [[nodiscard]] const std::string& TextOf(
    const std::string_view path
  )
  {
    for (const Source& source : Sources()) {
      if (source.path == path) {
        return source.text;
      }
    }
    static const std::string missing;
    return missing;
  }

  /**
   * Where `text` (Source::text) gives SDL a display mode; `nullptr` there is full screen at the display's own.
   */
  std::vector<std::size_t> CallsWithAMode(
    const std::string& text
  )
  {
    constexpr std::string_view kCall = "SDL_SetWindowFullscreenMode(";
    std::vector<std::size_t> calls;
    for (std::size_t at = text.find(kCall); at != std::string::npos; at = text.find(kCall, at + 1)) {
      if (!text.substr(at, text.find(')', at) - at).ends_with(",nullptr")) {
        calls.push_back(at);
      }
    }
    return calls;
  }

  TEST(
    DisplayModeRule,
    TheWindowSystemIsAskedForAModeInOnePlaceOnly
  )
  {
    std::vector<std::string> places;
    for (const Source& source : Sources()) {
      places.insert(places.end(), CallsWithAMode(source.text).size(), source.path);
    }
    EXPECT_EQ(places, std::vector<std::string>{"platform/sdl/WindowSdl.cpp"});
  }

  /**
   * The start and the options (SC_PrimaryAdapter) go full screen through one function, which decides whether the
   * display switches at all (APP_FitsResolution). FullscreenWindowTests runs that function.
   */
  TEST(
    DisplayModeRule,
    TheGameAsksForAModeInOnePlaceOnly
  )
  {
    constexpr std::string_view kCall = "window::SetFullscreenMode(";
    std::vector<std::string> calls;
    for (const Source& source : Sources()) {
      for (std::size_t at = source.text.find(kCall); at != std::string::npos; at = source.text.find(kCall, at + 1)) {
        std::string call = source.text.substr(at, source.text.find(';', at) - at);
        if (!call.ends_with(",0,0,0)")) { // leaves a mode
          calls.push_back(source.path + ": " + std::move(call));
        }
      }
    }
    EXPECT_EQ(
      calls,
      (std::vector<std::string>{"moho/app/ResolutionCommands.cpp: window::SetFullscreenMode(sMainWindow->"
                                "GetPlatformWindow(),resolution.width,resolution.height,refreshHz)"})
    );
    for (const std::string_view path : {"moho/app/CScApp.cpp", "moho/app/ResolutionCommands.cpp"}) {
      EXPECT_NE(TextOf(path).find("ownMode="), std::string::npos) << path;
      EXPECT_NE(TextOf(path).find("APP_TakeResolution("), std::string::npos) << path;
    }
  }

  TEST(
    DisplayModeRule,
    ThatPlaceLeavesFirstWhereTheModeIsNotTheGames
  )
  {
    for (const Source& source : Sources()) {
      if (source.path != "platform/sdl/WindowSdl.cpp") {
        continue;
      }
      const std::size_t function = source.text.find("boolSetFullscreenMode(");
      ASSERT_NE(function, std::string::npos);
      const std::size_t body = source.text.find('{', function);
      EXPECT_EQ(
        source.text.find(
          "{if(!ChangesDisplayMode()||window==nullptr||sdl::IsChild(AsWindow(window))){returnfalse;}", function
        ),
        body
      );
      // The calls that name a mode are in this function, behind that way out.
      std::size_t end = body;
      for (int depth = 0; end < source.text.size(); ++end) {
        depth += source.text[end] == '{' ? 1 : source.text[end] == '}' ? -1 : 0;
        if (depth == 0) {
          break;
        }
      }
      for (const std::size_t call : CallsWithAMode(source.text)) {
        EXPECT_TRUE(call > body && call < end) << "at character " << call << " of the file without white space";
      }
      return;
    }
    FAIL() << "platform/sdl/WindowSdl.cpp was not read";
  }

  TEST(
    DisplayModeRule,
    NothingAsksTheSystemBesideTheWindowSystem
  )
  {
    for (const Source& source : Sources()) {
      for (const std::string_view call :
           {"CGDisplaySetDisplayMode(",
            "CGConfigureDisplayWithDisplayMode(",
            "CGDisplayCapture",
            "CGCaptureAllDisplays",
            "ChangeDisplaySettings",
            "XRRSet"}) {
        EXPECT_EQ(source.text.find(call), std::string::npos) << source.path << " has " << call;
      }
    }
  }

  /**
   * A size or a rate that changes while the game runs has to reach the lists, and the list the mode in use.
   */
  TEST(
    DisplayModeRule,
    TheWindowSystemTellsOfEveryChangeAndTheModeInUse
  )
  {
    for (const Source& source : Sources()) {
      if (source.path != "platform/sdl/WindowSdl.cpp") {
        continue;
      }
      const std::size_t taken = source.text.find("++gDisplaysVersion;");
      ASSERT_NE(taken, std::string::npos);
      const std::string cases = source.text.substr(taken > 500 ? taken - 500 : 0, taken > 500 ? 500 : taken);
      for (const std::string_view event : {"ADDED", "REMOVED", "DESKTOP_MODE_CHANGED"}) {
        EXPECT_NE(cases.find("caseSDL_EVENT_DISPLAY_" + std::string(event) + ":"), std::string::npos) << event;
      }
      EXPECT_NE(source.text.find("returnWithModeInUse("), std::string::npos);
      return;
    }
    FAIL() << "platform/sdl/WindowSdl.cpp was not read";
  }

  /**
   * The whitespace-free text of `path` between `from` and the next `to` after it; empty where either is missing.
   */
  [[nodiscard]] std::string RegionOf(
    const std::string_view path,
    const std::string_view from,
    const std::string_view to
  )
  {
    const std::string& text = TextOf(path);
    const std::size_t begin = text.find(from);
    if (begin == std::string::npos) {
      return {};
    }
    const std::size_t end = text.find(to, begin + from.size());
    return text.substr(begin, end == std::string::npos ? std::string::npos : end - begin);
  }

  /**
   * The old default key reads as borderless on one head (`EffectivePrimaryAdapter`, DefaultSize.h) at three
   * places, all on the one head count this start made: startup decides it (`HeadsMadeAtStartup` in SetUpHeads),
   * the console and the options list read the live count (`OneHeadMade`). Deleting a wiring leaves its region
   * without the call. Read from the sources, as the paths need a display and a device.
   */
  TEST(
    DisplayModeRule,
    StartupReadsTheOldDefaultThroughTheHeadsItMakes
  )
  {
    const std::string heads = RegionOf("moho/app/CScApp.cpp", "voidSetUpHeads(", "boolCScApp::CreateDevice()");
    ASSERT_FALSE(heads.empty()) << "SetUpHeads was not found in moho/app/CScApp.cpp";
    EXPECT_NE(heads.find("OneHeadAtStartup("), std::string::npos);
    EXPECT_NE(heads.find("EffectivePrimaryAdapter("), std::string::npos);
    EXPECT_NE(heads.find("effectivePrimaryAdapter.assign_owned(moho::kBorderlessModeKey);"), std::string::npos);
  }

  TEST(
    DisplayModeRule,
    TheConsoleReadsTheOldDefaultThroughTheLiveHeadCount
  )
  {
    const std::string command =
      RegionOf("moho/app/ResolutionCommands.cpp", "voidSC_PrimaryAdapter(", "voidSC_SecondaryAdapter(");
    ASSERT_FALSE(command.empty()) << "SC_PrimaryAdapter was not found in moho/app/ResolutionCommands.cpp";
    EXPECT_NE(command.find("singleHead=OneHeadMade(deviceContext.GetHeadCount());"), std::string::npos);
    EXPECT_NE(command.find("EffectivePrimaryAdapter("), std::string::npos);
    EXPECT_NE(command.find("valueToken=&borderlessToken;"), std::string::npos);
  }

  TEST(
    DisplayModeRule,
    TheOptionsListLabelsTheOldDefaultThroughTheLiveHeadCount
  )
  {
    const std::string settings = RegionOf(
      "moho/app/StartupClientHelpers.cpp",
      "voidmoho::SetupPrimaryAdapterSettings()",
      "voidmoho::SetupDisplayAndCardSettings()"
    );
    ASSERT_FALSE(settings.empty()) << "SetupPrimaryAdapterSettings was not found in moho/app/StartupClientHelpers.cpp";
    EXPECT_NE(settings.find("OneHeadMadeNow()"), std::string::npos);
    EXPECT_NE(settings.find("LegacyPictureDefaultLabel("), std::string::npos);
    EXPECT_NE(settings.find("label.assign_owned(oldDefaultLabel);"), std::string::npos);
  }

  /**
   * The size's own row and the held old key are split in `CollectAdapterModes`, on the same one-head count.
   */
  TEST(
    DisplayModeRule,
    TheListGivesTheOldDefaultsSizeItsOwnRow
  )
  {
    const std::string modes = RegionOf("moho/app/StartupClientHelpers.cpp", "CollectAdapterModes(", "ScfaSofDecError(");
    ASSERT_FALSE(modes.empty()) << "CollectAdapterModes was not found in moho/app/StartupClientHelpers.cpp";
    EXPECT_NE(modes.find("WithSizeRowRate("), std::string::npos);
    EXPECT_NE(modes.find("mayBeSwitchedTo=platform::window::ChangesDisplayMode();"), std::string::npos);
    EXPECT_NE(modes.find("PictureSizes(choices,chosen,mayBeSwitchedTo);"), std::string::npos);
    EXPECT_NE(modes.find("OneHeadMadeNow()&&!(legacyHeld&&mayBeSwitchedTo)"), std::string::npos);
    EXPECT_NE(modes.find("OneHeadMadeNow()"), std::string::npos);
    EXPECT_NE(modes.find("kLegacyPictureDefaultKey"), std::string::npos);
  }

  /**
   * With Display on Automatic the list is the window's display's: moving the main window to another display
   * makes it anew, though no display event fires.
   */
  TEST(
    DisplayModeRule,
    MovingTheWindowOnAutomaticMakesTheListsAnew
  )
  {
    const std::string follow =
      RegionOf("moho/app/ResolutionCommands.cpp", "voidAPP_FollowDisplays()", "voidAPP_WaitForFullscreenStart(");
    ASSERT_FALSE(follow.empty()) << "APP_FollowDisplays was not found in moho/app/ResolutionCommands.cpp";
    EXPECT_NE(follow.find("sDue.Take(displays,followed,state)"), std::string::npos);
    // The look at the window's display costs a list of all displays, so it stands behind the counters of the events,
    // and the main loop calls it.
    const std::size_t seen = follow.find("!sDisplayChosenAnew&&displays==sDisplaysSeen&&windows==sWindowsSeen");
    ASSERT_NE(seen, std::string::npos);
    EXPECT_LT(seen, follow.find("DisplayOfWindow("));
    const std::string chosen = RegionOf("moho/app/ResolutionCommands.cpp", "voidSC_Display(", "boolAPP_BindDevice(");
    EXPECT_NE(chosen.find("sDisplayChosenAnew=true;"), std::string::npos);
    const std::string events =
      RegionOf("platform/sdl/WindowSdl.cpp", "caseSDL_EVENT_WINDOW_DISPLAY_CHANGED:", "caseSDL_EVENT_DISPLAY_ADDED:");
    EXPECT_NE(events.find("++gWindowDisplaysVersion;"), std::string::npos);
    EXPECT_FALSE(RegionOf("moho/app/WinApp.cpp", "moho::APP_FollowDisplays();", "}").empty())
      << "the main loop no longer follows the displays";
    EXPECT_NE(follow.find("DisplayOfWindow("), std::string::npos);
    EXPECT_NE(follow.find("APP_ChosenDisplay()==0"), std::string::npos);
    EXPECT_NE(follow.find("SetupPrimaryAdapterSettings();"), std::string::npos);
  }

  /**
   * Alt+Tab minimizes full screen, also in a lobby. The main loop then waits for a message without an end, unless its
   * rule for a minimized game asks to be woken, and the lobby's Lua stands still meanwhile. The loop needs the whole
   * game, so the rule is read here.
   */
  TEST(
    MinimizedGame,
    TheFrontEndGoesOn
  )
  {
    const std::string rule =
      RegionOf("moho/app/CScApp.cpp", "if(minimizedNow){", "}elseif(moho::CD3DDevice*constdevice=");
    ASSERT_FALSE(rule.empty()) << "the rule was not found in moho/app/CScApp.cpp";
    const std::size_t rest = rule.rfind("}else{");
    ASSERT_NE(rest, std::string::npos);
    EXPECT_EQ(rule.find("}elseif(", rest), std::string::npos) << "a front end that no branch wakes";
    EXPECT_NE(rule.find("moho::WIN_SetWakeupTimer(10.0f);", rest), std::string::npos);
  }

  TEST(
    DisplayModeRule,
    OnMacosTheModeStays
  )
  {
#if SCFA_PLATFORM_MACOS // the one system whose displays keep their mode
    EXPECT_FALSE(platform::window::ChangesDisplayMode());
#else
    EXPECT_TRUE(platform::window::ChangesDisplayMode());
#endif
  }
} // namespace

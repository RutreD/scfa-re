// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The refresh rate of a display is asked of the system in one place. Systems name a rate in many places, and most of
// them are not the one that the display runs at:
// https://github.com/Draiget/scfa-re/blob/master/docs/graphics/REFRESH_RATE.md
#include "Rules.h"

#include <algorithm>
#include <set>
#include <span>

using namespace rules;

namespace
{
  constexpr const char* kOwner = "src/platform/sdl/WindowSdl.cpp";

  /**
   * Who may read a rate from the system: the modes of a display and its description, the screen itself, and a log that
   * writes down what Windows says beside the times that it measures.
   */
  const std::set<std::string> kReaders{
    kOwner,
    "src/platform/macos/RefreshRate.cpp",
    "src/platform/windows/DisplayWindows.cpp", // asks QueryDisplayConfig for the connection, not for the rate
    "src/scfa/gal/backends/d3d12/FramePacingLogD3D12.cpp"
  };

  /**
   * What the systems and SDL call a rate, or the clock of a display.
   */
  const std::set<std::string> kNames{
    "refresh_rate",
    "refresh_rate_numerator",
    "dmDisplayFrequency",
    "vRefreshRate",
    "dotClock",
    "QueryDisplayConfig",
    "getRefreshRate",
    "getSupportedRefreshRates",
    "getAlternativeRefreshRates",
    "CGDisplayModeGetRefreshRate",
    "CVDisplayLinkCreateWithCGDisplay",
    "CADisplayLink",
    "CAMetalDisplayLink",
    "minimumRefreshInterval",
    "maximumRefreshInterval",
    "maximumFramesPerSecond"
  };

  /**
   * DXGI's name. Its modes belong to the full screen that switches the display, which the graphics backends ask for.
   */
  constexpr const char* kDxgi = "RefreshRate";
  constexpr const char* kBackends = "src/scfa/gal/backends/";

  Breaches RatesReadElsewhere(
    const Texts& texts
  )
  {
    Breaches breaches;
    const auto add = [&](const std::string& file, const int line) {
      breaches.push_back(
        {file,
         line,
         "a refresh rate is read from the system a second time",
         "the system can name another rate than the one that the display runs at",
         "Take DisplayInfo::refreshHz of platform::window::ListDisplays (docs/graphics/REFRESH_RATE.md)"}
      );
    };
    for (const auto& [file, text] : texts) {
      // Plain words first: only a few files have one, and to take all of src apart costs a minute.
      if (
        kReaders.contains(file) || (!text.contains(kDxgi) && std::ranges::none_of(kNames, [&](const std::string& name) {
        return text.contains(name);
      }))
      ) {
        continue;
      }
      for (const Token& token : Tokens(text)) {
        if (kNames.contains(token.text) || (token.text == kDxgi && !file.starts_with(kBackends))) {
          add(file, token.line);
        }
      }
      for (const auto& [number, line] : Lines(text)) { // Objective-C is called by the name in a literal
        if (std::ranges::any_of(kNames, [&](const std::string& name) {
          return line.contains('"' + name + '"');
        })) {
          add(file, number);
        }
      }
    }

    const auto owner = texts.find(kOwner);
    const std::vector<Token> code = owner == texts.end() ? std::vector<Token>{} : Tokens(owner->second);
    const std::vector<std::string> set{"info", ".", "refreshHz", "="};
    int right = 0;
    int wrong = 0;
    for (std::size_t at = 0; at + set.size() < code.size(); ++at) {
      if (std::ranges::equal(set, std::span(code).subspan(at, set.size()), {}, {}, &Token::text)) {
        ++(code[at + set.size()].text == "ShownRate" ? right : wrong);
      }
    }
    if (right != 1 || wrong != 0) {
      breaches.push_back(
        {kOwner,
         1,
         "the rate of a display does not come from ShownRate alone",
         "the rate of the mode would count again, where the display runs at another",
         "Fill DisplayInfo::refreshHz once, by ShownRate (src/platform/RefreshRate.h)"}
      );
    }
    return breaches;
  }

  const Texts& Sources()
  {
    static const Texts texts = [] {
      Texts all;
      Read(all, "src", std::regex(R"(.*\.(cpp|h|inl|hpp|mm))"));
      Read(all, "android", std::regex(R"(.*\.(java|kt))"));
      return all;
    }();
    return texts;
  }

  TEST(
    DisplayRules,
    TheRateOfADisplayHasOneReader
  )
  {
    const Breaches breaches = RatesReadElsewhere(Sources());
    EXPECT_TRUE(breaches.empty()) << Tell(breaches);
  }

  TEST(
    DisplayRules,
    TheRateOfADisplayHasOneReader_FindsEachMistake
  )
  {
    const std::string owner = Sources().at(kOwner);
    const std::string other = "src/moho/render/FrameLimiter.cpp";
    const auto with = [&](const std::string& line) {
      return Texts{{kOwner, owner}, {other, line}};
    };
    for (const char* const line :
         {"const float hz = SDL_GetCurrentDisplayMode(display)->refresh_rate;",
          "Logf(\"https://example.org\"); const DWORD hz = mode.dmDisplayFrequency;",
          "const UINT hz = mode.RefreshRate.Numerator;",
          "const double hz = CGDisplayModeGetRefreshRate(mode);",
          "const double hz = info->dotClock / (info->hTotal * info->vTotal);",
          "float hz = display.getMode().getRefreshRate();",
          "auto* const link = objc_getClass(\"CADisplayLink\");",
          "const double shortest = Send<double>(screen, \"minimumRefreshInterval\");"}) {
      ExpectFound(RatesReadElsewhere, with(line), other, "a second time");
    }
    for (const char* const line :
         {"// SDL's refresh_rate is that of the mode",
          "/* refresh_rate */",
          "Logf(\"minimumRefreshInterval is not there\");",
          "display.getMode().getPhysicalWidth();"}) {
      EXPECT_TRUE(RatesReadElsewhere(with(line)).empty()) << line;
    }

    const std::string right = "info.refreshHz = ShownRate(";
    const std::size_t at = owner.find(right);
    ASSERT_NE(at, std::string::npos);
    std::string without = owner;
    without.replace(at, right.size(), "info.refreshHz = std::max(");
    ExpectFound(RatesReadElsewhere, {{kOwner, without}}, kOwner, "from ShownRate alone");
    std::string after = owner;
    after.insert(owner.find(';', at) + 1, "\ninfo.refreshHz = modeHz;");
    ExpectFound(RatesReadElsewhere, {{kOwner, after}}, kOwner, "from ShownRate alone");
  }
} // namespace

// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The names in the options: every row our Lua (data/scfa/lua/options/options.lua) and the renderer (Feature) add, and
// every choice of theirs, has a name in each language (data/scfa/modules/lua/ui/launcher/optionhelp.lua); no two rows
// of a tab are called the same or start with the same abbreviation; the help names a choice by the word the list shows.
// The rows are the real ones: options.lua runs here, and the renderer's are read from its source.

#include <array>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <regex>
#include <set>
#include <string>
#include <string_view>
#include <vector>
#include <gtest/gtest.h>

#include "LuaTestSupport.h"

namespace
{
  namespace fs = std::filesystem;

  constexpr std::array kLanguages{"ru", "de", "fr", "pl", "es", "it", "cz", "cn", "tw", "ko", "kk"};

  std::string ReadFile(
    const fs::path& path
  )
  {
    std::ifstream in(path, std::ios::binary);
    std::string text{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    std::erase(text, '\r');
    return text;
  }

  struct Row
  {
    std::string key;
    std::string title;
    std::vector<std::string> choices;
  };

  /**
   * The text in `source` between the next `start` from `at` on and the `end` after it, or nothing.
   */
  std::string Between(
    const std::string& source,
    const std::string_view start,
    const std::string_view end,
    const std::size_t at = 0
  )
  {
    const std::size_t from = source.find(start, at);
    if (from == std::string::npos) {
      return {};
    }
    const std::size_t to = source.find(end, from + start.size());
    return to == std::string::npos ? std::string{} : source.substr(from + start.size(), to - from - start.size());
  }

  /**
   * The renderer's rows, read from where each registers itself.
   */
  std::vector<Row> RendererRows()
  {
    static const std::regex joint(R"x("\s*\n\s*")x");
    static const std::regex choice(R"x(\{\s*"([^"]+)"\s*,)x");
    static const std::regex waterSwitch(R"x(RegisterWaterSwitch\(\s*"([^"]+)",\s*"([^"]+)")x");
    const fs::path source = fs::path(SCFA_HOOK_LUA_DIR).parent_path().parent_path().parent_path() / "src" / "moho";
    std::vector<Row> rows;
    for (const auto& entry : fs::recursive_directory_iterator(source)) {
      if (entry.path().extension() != ".cpp") {
        continue;
      }
      std::string text = ReadFile(entry.path());
      if (text.find("RegisterFeature(") == std::string::npos) {
        continue;
      }
      text = std::regex_replace(text, joint, "");
      const std::string start = ".key = \"";
      for (std::size_t at = text.find(start); at != std::string::npos; at = text.find(start, at + 1)) {
        const std::size_t name = text.find_last_of(" \n", at) + 1;
        const std::string feature = text.substr(name, at - name);
        const std::string part = text.substr(at, text.find("RegisterFeature(", at) - at);
        Row row{Between(part, start, "\""), Between(part, feature + ".title = \"", "\""), {}};
        const std::string states = Between(part, feature + ".states = {", "};");
        for (auto it = std::sregex_iterator(states.begin(), states.end(), choice); it != std::sregex_iterator(); ++it) {
          row.choices.push_back((*it)[1].str());
        }
        if (!row.title.empty() && !row.choices.empty()) {
          rows.push_back(row);
        }
      }
      for (auto it = std::sregex_iterator(text.begin(), text.end(), waterSwitch); it != std::sregex_iterator(); ++it) {
        rows.push_back({(*it)[1].str(), (*it)[2].str(), {"<LOC _On>", "<LOC _Off>"}});
      }
    }
    return rows;
  }

  /**
   * Whether `choice` is a name that is the same in every language, or a number with its unit ("4x", "60 fps").
   */
  bool IsName(
    const std::string& choice
  )
  {
    static const std::set<std::string> names{
      "FXAA", "SMAA", "Direct3D 9", "Direct3D 11", "Direct3D 12", "Vulkan", "Griff", "Griff Enhanced"
    };
    static const std::regex number(R"x(\d+(%| %|x| fps| s)?)x");
    return names.contains(choice) || std::regex_match(choice, number);
  }

  /**
   * The capitals `title` starts with when they are an abbreviation of 3 letters or more ("HDR"), Latin or Cyrillic.
   */
  std::string Abbreviation(
    const std::string& title
  )
  {
    std::size_t at = 0;
    int letters = 0;
    while (at < title.size()) {
      const unsigned char first = static_cast<unsigned char>(title[at]);
      const unsigned char second = at + 1 < title.size() ? static_cast<unsigned char>(title[at + 1]) : 0;
      if (first >= 'A' && first <= 'Z') {
        at += 1;
      } else if (first == 0xD0 && second >= 0x90 && second <= 0xAF) {
        at += 2;
      } else {
        const bool word = (first >= 'a' && first <= 'z') || (first == 0xD0 && second >= 0xB0) || first == 0xD1;
        letters -= word ? 1 : 0; // the capital of an ordinary word
        break;
      }
      ++letters;
    }
    return letters >= 3 ? title.substr(0, at) : std::string{};
  }

  class LuaOptionNames : public scfa_lua_tests::LuaFixture
  {
  protected:
    void SetUp() override
    {
      LoadModule("help", std::string(SCFA_LAUNCHER_LUA_DIR) + "/optionhelp.lua");
      // An engine with every command and feature, and of FAF's rows those that options.lua puts ours beside.
      Run(R"(
        function WARN(text) warned = text end
        LOG, SPEW = WARN, WARN
        function LOC(text) local close = string.find(text, '>', 1, true)
          return close and string.sub(text, close + 1) or text end
        function GetPreference() end
        function ConExecute() end
        function ConTextMatches(command) return { command } end
        function GetDisplayScale() return 1 end
        function Touch_Screen() return true end
        function Touch_SetScheme() end
        function FafOnline_DesktopNotice() end
        function ScfaRenderers() return { 'd3d9', 'd3d11', 'd3d12', 'vulkan' } end
        function ScfaUpdate_System() return { app = false } end
        moho = { control_methods = { SetPlacement = function() end } }
        local function Nothing() end
        local function Yes() return true end
        function import()
          return setmetatable({ Steps = { 1, 1.25, 2.5, 3 }, Supported = Yes, Choosable = Yes },
            { __index = function() return Nothing end })
        end
        local function Fafs(keys)
          local items = {}
          for _, key in keys do
            table.insert(items, { key = key, title = key, type = 'toggle', custom = { states = {} }, fafs = true })
          end
          return { items = items }
        end
        options = {
          gameplay = Fafs({ 'assist_to_upgrade' }),
          ui = Fafs({ 'ui_scale', 'mainmenu_bgmovie', 'skin_change_on_start', 'gui_render_enemy_lifebars' }),
          video = Fafs({ 'primary_adapter', 'fidelity', 'vsync', 'bloom_render', 'antialiasing' }),
          sound = Fafs({ 'music_volume' }),
        })");
      Run(ReadFile(fs::path(SCFA_HOOK_LUA_DIR) / "options" / "options.lua"));
      EXPECT_EQ(Str("return tostring(warned)"), "nil");
      for (const char* const tab : {"gameplay", "ui", "video", "sound"}) {
        const std::string items = std::string("options.") + tab + ".items";
        const int count = static_cast<int>(Num("return table.getn(" + items + ")"));
        for (int index = 1; index <= count; ++index) {
          Run("item = " + items + "[" + std::to_string(index) + "]");
          if (Bool("return item.fafs or item.type == 'header'")) {
            continue;
          }
          Row row{Str("return item.key"), Str("return item.title"), {}};
          Run("states = item.custom and (item.custom.states or { item.custom.text and item.custom }) or {}");
          const int choices = static_cast<int>(Num("return table.getn(states)"));
          for (int choice = 1; choice <= choices; ++choice) {
            row.choices.push_back(Str("return states[" + std::to_string(choice) + "].text"));
          }
          tabs[tab].push_back(row);
        }
      }
      const std::vector<Row> renderers = RendererRows();
      EXPECT_GT(renderers.size(), 35u);
      tabs["video"].insert(tabs["video"].end(), renderers.begin(), renderers.end());
      EXPECT_GT(tabs["video"].size(), 45u);
      EXPECT_GT(tabs["ui"].size(), 35u);
      EXPECT_GT(tabs["gameplay"].size(), 12u);
    }

    void Speak(
      const std::string& language
    )
    {
      Run("__language = '" + language + "'");
    }

    /**
     * What `call` of the help module answers for `text`, empty for nothing.
     */
    std::string Say(
      const std::string& call,
      const std::string& text
    )
    {
      state.GetGlobals().SetString("asked", text.c_str());
      return Str("return help." + call + "(asked) or ''");
    }

    /**
     * The row's title as the list shows it: the row's own where the language has none, as in English.
     */
    std::string Title(
      const Row& row
    )
    {
      const std::string title = Say("Title", row.key);
      return title.empty() ? row.title.substr(row.title.find('>') + 1) : title;
    }

    /**
     * A choice as the list shows it. On, Off, Low, ... with a tag are the game's own strings, whose words the table
     * has for choices without one.
     */
    std::string Choice(
      const std::string& text
    )
    {
      static const std::regex own(R"x(<LOC _(\w+)>\w*)x");
      const std::string word = std::regex_replace(text, own, "$1");
      const std::string named = Say("Value", word);
      return named.empty() ? word : named;
    }

    std::map<std::string, std::vector<Row>> tabs;
  };

  TEST_F(
    LuaOptionNames,
    EveryRowAndEveryChoiceIsNamedInEveryLanguage
  )
  {
    // The choices of a block that isn't listed here, and what the engine and FAF's options.lua give beside ours.
    std::set<std::string> choices{
      "Borderless window (old default)",
      "Extreme",
      "Enabled",
      "Enabled when observing",
      "Only when observing",
      "Only when building",
      "When you issue commands",
      "Allies only",
      "Do nothing",
      "Only translate",
      "Translate, zoom only out",
      "Translate and zoom",
      "Tech 1 extractors",
      "Tech 1 and tech 2 extractors",
      "Only tech 1 radars",
      "Tech 1 and tech 2 radars",
      "Only extractors and radars",
      "Engineers",
      "Engineers and add to the selection",
      "Up to 4 Mass Fabricators",
      "Up to 8 Mass Fabricators",
      "Unless holding control",
      "Only when holding control",
      "Never",
      "150% (may cause distortions)",
    };
    const std::string options = ReadFile(fs::path(SCFA_HOOK_LUA_DIR) / "options" / "options.lua");
    const std::regex text(R"x(\btext = ['"]([^'"]+)['"])x");
    for (auto it = std::sregex_iterator(options.begin(), options.end(), text); it != std::sregex_iterator(); ++it) {
      choices.insert((*it)[1].str());
    }
    for (const auto& [tab, rows] : tabs) {
      for (const Row& row : rows) {
        choices.insert(row.choices.begin(), row.choices.end());
      }
    }
    for (const char* const language : kLanguages) {
      Speak(language);
      for (const auto& [tab, rows] : tabs) {
        for (const Row& row : rows) {
          EXPECT_NE(Say("Title", row.key), "") << language << " " << tab << " " << row.key << ": " << row.title;
        }
      }
      for (const std::string& choice : choices) {
        EXPECT_TRUE(IsName(choice) || Choice(choice) != choice || !Say("Value", choice).empty())
          << language << ": " << choice;
      }
    }
  }

  /**
   * What the engine adds to a choice's text stays: the size a default comes to, and which display is the main one.
   */
  TEST_F(
    LuaOptionNames,
    AChoiceKeepsWhatTheEngineAddsToIt
  )
  {
    Speak("de");
    EXPECT_EQ(Say("Value", "Default (1920x1080)"), "Standard (1920x1080)");
    EXPECT_EQ(Say("Value", "Display's rate (59.94)"), "Monitorfrequenz (59.94)");
    EXPECT_EQ(Say("Value", "1: DELL U2720Q (3840x2160), primary"), "1: DELL U2720Q (3840x2160), Hauptbildschirm");
    EXPECT_EQ(Say("Value", "<LOC some_key>Always"), "Immer");
    for (const char* const own : {"2: DELL U2720Q (3840x2160)", "1920x1080(60)", "60 fps", "", "<LOC _On>"}) {
      EXPECT_EQ(Say("Value", own), "") << own;
    }
    Speak("us");
    EXPECT_EQ(Say("Value", "Default (1920x1080)"), "");
    EXPECT_EQ(Say("Value", "Always"), "");
  }

  TEST_F(
    LuaOptionNames,
    NoTwoRowsOfATabAndNoTwoChoicesOfARowAreCalledTheSame
  )
  {
    for (std::string language : {"us", "ru", "de", "fr", "pl", "es", "it", "cz", "cn", "tw", "ko", "kk"}) {
      Speak(language);
      for (const auto& [tab, rows] : tabs) {
        std::map<std::string, std::string> titles;
        for (const Row& row : rows) {
          const auto [other, fresh] = titles.emplace(Title(row), row.key);
          EXPECT_TRUE(fresh || other->second == row.key)
            << language << " " << tab << ": " << row.key << " and " << other->second << " are both " << Title(row);
          std::set<std::string> names;
          for (const std::string& choice : row.choices) {
            EXPECT_TRUE(names.insert(Choice(choice)).second) << language << " " << row.key << ": " << Choice(choice);
          }
        }
      }
    }
  }

  /**
   * "HDR lighting" and "HDR bloom" were two rows that a player took for one.
   */
  TEST_F(
    LuaOptionNames,
    NoTwoVideoRowsStartWithTheSameAbbreviation
  )
  {
    // Abbreviations that two rows may start with, each with the reason why nobody takes the two for one.
    const std::map<std::string, std::string> allowed{};

    EXPECT_EQ(Abbreviation("HDR lighting"), "HDR");
    EXPECT_EQ(Abbreviation("HDR-освещение"), "HDR");
    EXPECT_EQ(Abbreviation("ЭЛТ экран"), "ЭЛТ");
    EXPECT_EQ(Abbreviation("3D resolution"), "");
    EXPECT_EQ(Abbreviation("Graphics API"), "");
    for (std::string language : {"us", "ru", "de", "fr", "pl", "es", "it", "cz", "cn", "tw", "ko", "kk"}) {
      Speak(language);
      std::map<std::string, std::string> found;
      for (const Row& row : tabs["video"]) {
        const std::string start = Abbreviation(Title(row));
        if (start.empty() || allowed.contains(start)) {
          continue;
        }
        const auto [other, fresh] = found.emplace(start, row.key);
        EXPECT_TRUE(fresh) << language << ": " << row.key << " and " << other->second << " both start with " << start;
      }
    }
  }

  /**
   * A player looks in the list for the word the help has in quotes.
   */
  TEST_F(
    LuaOptionNames,
    TheRussianHelpNamesAChoiceByTheWordInTheList
  )
  {
    // Rows whose help names a choice of another row.
    const std::map<std::string, std::string> names{
      {"cloud_shadows", "sky_sim"},
      {"hill_shadows", "shadow_filtering"},
      {"render_scale_fast", "render_scale"},
      {"render_scale_fps", "render_scale"},
      {"render_scale_highest", "render_scale"},
    };
    // What stands in quotes and is no choice.
    const std::set<std::string> others{
      "Отображать свечение", // FAF's Bloom row, as the game calls it
      "Быстрый зум",         // a key's action
      "Перезапустить",       // a button
      "Присоединиться",      // a button
      "Применить",           // a button
      "ОК",                  // a button
      "Записи",              // a page of the launcher
      "+",                   // a button of the touch controls
      "По умолчанию",
      "Снайпер",
      "сначала ACU", // the target priority panel's own
    };
    Speak("ru");
    std::map<std::string, std::set<std::string>> choices;
    std::set<std::string> titles;
    for (const auto& [tab, rows] : tabs) {
      for (const Row& row : rows) {
        titles.insert(Title(row));
        for (const std::string& choice : row.choices) {
          const std::string name = Choice(choice);
          choices[row.key].insert(name);
          choices[row.key].insert(name.substr(0, name.find(" ("))); // "Низко" for "Низко (крупные взрывы)"
        }
      }
    }
    choices["experimental_graphics"].insert(Choice("High")); // FAF's Fidelity, which its help asks for
    const int count = static_cast<int>(Num("keys = help.Keys() return table.getn(keys)"));
    int quoted = 0;
    for (int index = 1; index <= count; ++index) {
      const std::string key = Str("return keys[" + std::to_string(index) + "]");
      const std::string text = Say("Translated", key);
      const auto other = names.find(key);
      for (std::size_t at = text.find("«"); at != std::string::npos; at = text.find("«", at + 1)) {
        const std::string word = Between(text, "«", "»", at);
        const bool known = choices[key].contains(word) || titles.contains(word) || others.contains(word) ||
          (other != names.end() && choices[other->second].contains(word));
        EXPECT_TRUE(known) << key << ": " << word << " is not in the list";
        ++quoted;
      }
    }
    EXPECT_GT(quoted, 60);
  }
} // namespace

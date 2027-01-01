// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Options > Video's layout (data/scfa/lua/options/optionslogic.lua, ScfaGroupAdvanced): the Graphics preset first,
// then the screen rows under Screen and performance, then every other row under a named group (Detail, Lighting, Glow
// and colour, Effects, Shadows, Water, Sky/grass/weather, Edges and sharpness, More), FAF's Fidelity presets row left
// out. The headers come from the launcher's optionhelp.lua in the player's language. The engine appends the hook to
// FAF's optionslogic.lua; the tests run it after stand-ins for what it takes from FAF's file.

#include <fstream>
#include <iterator>
#include <string>
#include <gtest/gtest.h>

#include "LuaTestSupport.h"

namespace
{
  /**
   * The file's text with `\n` at each line's end: a checkout on Windows has `\r\n`, and the tests search over lines.
   */
  std::string ReadFile(
    const std::string& path
  )
  {
    std::ifstream in(path, std::ios::binary);
    EXPECT_TRUE(in.good()) << path;
    std::string text{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    std::erase(text, '\r');
    return text;
  }

  /**
   * `text` as a Lua string literal (Lua 5.0 has no long brackets with levels).
   */
  std::string Quoted(
    const std::string& text
  )
  {
    std::string out = "\"";
    for (const char c : text) {
      switch (c) {
      case '\\':
        out += "\\\\";
        break;
      case '"':
        out += "\\\"";
        break;
      case '\n':
        out += "\\n";
        break;
      case '\r':
        out += "\\r";
        break;
      default:
        out += c;
      }
    }
    return out + "\"";
  }

  class LuaOptionsAdvanced : public scfa_lua_tests::LuaFixture
  {
  protected:
    void SetUp() override
    {
      const std::string help = ReadFile(std::string(SCFA_LAUNCHER_LUA_DIR) + "/optionhelp.lua");
      const std::string hook = ReadFile(std::string(SCFA_HOOK_LUA_DIR) + "/options/optionslogic.lua");
      // optionhelp.lua as the game imports it: a module of its own, reading __language from the globals.
      Run(
        "local chunk = assert(loadstring(" + Quoted(help) +
        "))\n"
        R"(
        help = setmetatable({}, { __index = _G })
        setfenv(chunk, help)
        chunk()
        helpBroken = false
        function import(path)
          if path == '/scfa/modules/lua/ui/launcher/optionhelp.lua' then
            if helpBroken then error('no such module') end
            return help
          end
          if path == '/lua/ui/help/tooltips.lua' then
            return tooltipModule
          end
          if path == '/scfa/modules/lua/ui/language.lua' then
            return { InMatch = function() return inMatch end, NeedsRestart = function() return inMatch end }
          end
          return {}
        end
        -- FAF's tooltip table, with one entry FAF wrote itself.
        tooltipModule = { Tooltips = { options_vsync = { title = 'Vsync', description = "FAF's own text" } } }
        -- What the hook takes from FAF's optionslogic.lua.
        optionItemMap = {}
        function GetOptionsData() return fafOptions or {} end
        function SetValue() end
        function SetCustomData() end
        -- FAF's Defaults, down to what it saves.
        function ResetToDefaults()
          if resetBroken then error('reset failed') end
          saved = {}
          for _, tab in GetOptionsData() do
            for _, item in tab.items do saved[item.key] = item.default end
          end
        end
        function Item(key, extra)
          local item = extra or {}
          item.key = key
          item.title = key
          item.type = item.type or 'toggle'
          return item
        end
        -- The tab's keys in order, '#' for a header.
        function Keys(video)
          local out = ''
          for _, item in video.items do
            out = out .. (item.type == 'header' and '#' or item.key) .. ' '
          end
          return out
        end
        function Header(video)
          for _, item in video.items do
            if item.type == 'header' then return item end
          end
        end)"
      );
      Run(hook);
      // A Video tab as GetOptionsData leaves it before the grouping: FAF's entries, the registry's features placed
      // after their neighbours, and options.lua blocks marked advanced.
      Run(R"(
        function Tab()
          return { items = {
            Item('primary_adapter'),
            Item('fidelity'),
            Item('ambient_occlusion', { renderFeature = true }),
            Item('vsync'),
            Item('graphics_api'),
            Item('fps_limit', { renderFeature = true }),
            Item('hdr', { advanced = true }),
            Item('scfa_visual_preset', { renderFeature = true }),
            Item('bloom_render'),
            Item('interface_text'),
          } }
        end)");
    }
  };

  TEST_F(
    LuaOptionsAdvanced,
    ThePresetComesFirstThenTheScreenRowsThenTheNamedGroups
  )
  {
    Run("video = Tab() ScfaGroupAdvanced(video)");
    EXPECT_EQ(
      Str("return Keys(video)"),
      "scfa_visual_preset # primary_adapter vsync fps_limit graphics_api interface_text "
      "# fidelity # hdr ambient_occlusion # bloom_render "
    );
    // FAF's headers carry an empty key and default; the screens look items up by key.
    EXPECT_EQ(Str("return Header(video).key"), "");
    EXPECT_EQ(Str("return Header(video).default"), "");
    EXPECT_EQ(Str("return Header(video).title"), "Screen and performance");
  }

  /**
   * Every options sync for a new graphics API groups the tab again.
   */
  TEST_F(
    LuaOptionsAdvanced,
    GroupingAgainKeepsOneHeaderPerGroup
  )
  {
    Run("video = Tab() ScfaGroupAdvanced(video) ScfaGroupAdvanced(video)");
    EXPECT_EQ(
      Str("return Keys(video)"),
      "scfa_visual_preset # primary_adapter vsync fps_limit graphics_api interface_text "
      "# fidelity # hdr ambient_occlusion # bloom_render "
    );
  }

  TEST_F(
    LuaOptionsAdvanced,
    OnlyGroupsWithRowsGetAHeader
  )
  {
    Run(
      "video = { items = { Item('vsync'), Item('fps_limit', { renderFeature = true }) } }"
      " ScfaGroupAdvanced(video)"
    );
    EXPECT_EQ(Str("return Keys(video)"), "vsync fps_limit ");
  }

  /**
   * FAF's Fidelity presets row goes (the Graphics preset sets its rows) and leaves the options map.
   */
  TEST_F(
    LuaOptionsAdvanced,
    FafsFidelityPresetsRowIsLeftOut
  )
  {
    Run(
      "video = { items = { Item('vsync'), Item('fidelity_presets'), Item('fidelity') } }"
      " optionItemMap.fidelity_presets = video.items[2]"
      " ScfaGroupAdvanced(video)"
    );
    EXPECT_EQ(Str("return Keys(video)"), "vsync # fidelity ");
    EXPECT_TRUE(Bool("return optionItemMap.fidelity_presets == nil"));
  }

  /**
   * 3D resolution stays with the screen rows, after the frame rate limit; a row no group names goes under More,
   * after every group; inside a group the rows follow the group's own order.
   */
  TEST_F(
    LuaOptionsAdvanced,
    RenderScaleStaysOnTopAndUnknownRowsGoUnderMore
  )
  {
    Run(
      "video = { items = {"
      " Item('render_scale', { renderFeature = true }), Item('vsync'), Item('new_effect', { renderFeature = true }),"
      " Item('water_sim', { renderFeature = true }), Item('fps_limit', { renderFeature = true }),"
      " Item('water_quality', { renderFeature = true }), Item('shadow_quality') } }"
      " ScfaGroupAdvanced(video)"
    );
    EXPECT_EQ(
      Str("return Keys(video)"), "vsync fps_limit render_scale # shadow_quality # water_quality water_sim # new_effect "
    );
  }

  /**
   * The frame rate the render resolution holds is a screen row too, right under the render resolution, wherever the
   * registry listed it.
   */
  TEST_F(
    LuaOptionsAdvanced,
    TheHeldFrameRateFollowsTheRenderResolution
  )
  {
    Run(
      "video = { items = {"
      " Item('render_scale_highest', { renderFeature = true }),"
      " Item('render_scale_fps', { renderFeature = true }), Item('scfa_visual_preset', { renderFeature = true }),"
      " Item('render_scale', { renderFeature = true }), Item('vsync'), Item('taa', { renderFeature = true }),"
      " Item('fps_limit', { renderFeature = true }) } }"
      " ScfaGroupAdvanced(video)"
    );
    EXPECT_EQ(
      Str("return Keys(video)"),
      "scfa_visual_preset # vsync fps_limit render_scale render_scale_fps render_scale_highest # taa "
    );
  }

  /**
   * The rows the engine adds and the group headers are named in the player's language each time the options are
   * listed; English, a language change back, and a row the game translates itself keep the row's own title.
   */
  TEST_F(
    LuaOptionsAdvanced,
    TheRowsAndHeadersAreNamedInThePlayersLanguage
  )
  {
    Run(
      "data = { video = { items = { Item('scfa_visual_preset', { renderFeature = true }),"
      " Item('vsync'), Item('render_scale', { renderFeature = true }), Item('hdr', { advanced = true }),"
      " Item('graphics_api'), Item('new_effect', { renderFeature = true }) } } }"
      " for _, item in data.video.items do item.title = 'Own ' .. item.key end"
      " data.video.items[5].title = '<LOC OPTIONS_GRAPHICS_API_TITLE>Graphics API'"
      " ScfaGroupAdvanced(data.video)"
      " function TitleOf(key) for _, item in data.video.items do if item.key == key then return item.title end end end"
      " function HeaderOf(name) for _, item in data.video.items do"
      "   if item.scfaGroup == name then return item.title end end end"
    );
    Run("__language = 'us' ScfaTranslateRows(data)");
    EXPECT_EQ(Str("return TitleOf('render_scale')"), "Own render_scale");
    EXPECT_EQ(Str("return HeaderOf('lighting')"), "Lighting");

    Run("__language = 'de' ScfaTranslateRows(data)");
    EXPECT_EQ(Str("return TitleOf('render_scale')"), Str("return help.Title('render_scale')"));
    EXPECT_NE(Str("return TitleOf('render_scale')"), "Own render_scale");
    EXPECT_EQ(Str("return TitleOf('hdr')"), "HDR-Beleuchtung");
    EXPECT_EQ(Str("return HeaderOf('lighting')"), "Beleuchtung");
    // rows without a title here, and one the game translates by its own tag, are left as they are
    EXPECT_EQ(Str("return TitleOf('vsync')"), "Own vsync");
    EXPECT_EQ(Str("return TitleOf('new_effect')"), "Own new_effect");
    EXPECT_EQ(Str("return TitleOf('graphics_api')"), "<LOC OPTIONS_GRAPHICS_API_TITLE>Graphics API");

    // The game's strings decide for a row with a tag: where they have no text for it in this language (LOC gives the
    // English after the tag), the row is named from here; where they have one, the game names it.
    Run(
      "fixtureLOC = LOC"
      " function LOC(text) local close = string.find(text, '>', 1, true)"
      "   return close and string.sub(text, close + 1) or text end"
      " ScfaTranslateRows(data)"
    );
    EXPECT_EQ(Str("return TitleOf('graphics_api')"), Str("return help.Title('graphics_api')"));
    Run("function LOC(text) return 'named by the game' end ScfaTranslateRows(data)");
    EXPECT_EQ(Str("return TitleOf('graphics_api')"), "<LOC OPTIONS_GRAPHICS_API_TITLE>Graphics API");
    Run("LOC = fixtureLOC");

    // another language at the next listing, then English again: nothing of the language before stays
    Run("__language = 'ru' ScfaTranslateRows(data)");
    EXPECT_EQ(Num("return string.byte(TitleOf('render_scale'), 1)"), 208.0); // Cyrillic, UTF-8 lead byte 0xD0
    EXPECT_EQ(Num("return string.byte(HeaderOf('lighting'), 1)"), 208.0);
    Run("__language = 'us' ScfaTranslateRows(data)");
    EXPECT_EQ(Str("return TitleOf('render_scale')"), "Own render_scale");
    EXPECT_EQ(Str("return TitleOf('hdr')"), "Own hdr");
    EXPECT_EQ(Str("return HeaderOf('lighting')"), "Lighting");

    // a language the profile names but nobody translated into (a prefs file can hold anything): the own titles
    Run("__language = 'xx' ScfaTranslateRows(data)");
    EXPECT_EQ(Str("return TitleOf('hdr')"), "Own hdr");
    EXPECT_EQ(Str("return HeaderOf('lighting')"), "Lighting");
    Run("__language = 42 ScfaTranslateRows(data)");
    EXPECT_EQ(Str("return TitleOf('hdr')"), "Own hdr");

    // without the help module the rows keep their own titles and the headers are English
    Run("__language = 'de' helpBroken = true ScfaTranslateRows(data)");
    EXPECT_EQ(Str("return TitleOf('hdr')"), "Own hdr");
    EXPECT_EQ(Str("return HeaderOf('lighting')"), "Lighting");
  }

  /**
   * A row's choices and a button's text are named in the player's language too, for the launcher's options and FAF's
   * own window; each keeps its English text, which a change of the language starts from.
   */
  TEST_F(
    LuaOptionsAdvanced,
    TheChoicesAreNamedInThePlayersLanguage
  )
  {
    Run(R"(
      hdr = Item('hdr', { custom = { states = {
        { text = 'Soft', key = 2 }, { text = '<LOC faf_film>Film', key = 1 }, { text = '<LOC _Off>', key = 0 } } } })
      names = Item('fxaa_on', { custom = { states = { { text = 'FXAA', key = 1 }, { text = 'Of a mod', key = 2 } } } })
      arrange = Item('scfa_hud_arrange', { type = 'button', custom = { text = 'Arrange' } })
      slider = Item('vsync', { type = 'slider', custom = { min = 0, max = 1 } })
      data = { video = { items = { hdr, names, arrange, slider, Item('plain') } } }
      function Choices(item)
        local out = ''
        for _, state in item.custom.states do out = out .. state.text .. '|' end
        return out
      end
      -- The game has a text for its own Off alone.
      function LOC(text)
        if text == '<LOC _Off>' then return 'Aus' end
        local close = string.find(text, '>', 1, true)
        return close and string.sub(text, close + 1) or text
      end
    )");
    Run("__language = 'us' ScfaTranslateRows(data)");
    EXPECT_EQ(Str("return Choices(hdr)"), "Soft|<LOC faf_film>Film|<LOC _Off>|");
    for (int listing = 0; listing < 2; ++listing) { // listed again: still from the English text
      Run("__language = 'es' ScfaTranslateRows(data)");
      EXPECT_EQ(Str("return Choices(hdr)"), "Suave|Cine|<LOC _Off>|");
      EXPECT_EQ(Str("return Choices(names)"), "FXAA|Of a mod|");
      EXPECT_EQ(Str("return arrange.custom.text"), "Colocar");
    }
    EXPECT_EQ(Str("return hdr.custom.states[1].scfaOwnText"), "Soft");
    Run("__language = 'ru' ScfaTranslateRows(data)");
    EXPECT_EQ(Str("return Choices(hdr)"), "Мягко|Кино|<LOC _Off>|");

    // a choice the game translates itself is the game's
    Run("gameLOC = LOC function LOC(text) return text == '<LOC faf_film>Film' and 'Плёнка' or gameLOC(text) end");
    Run("ScfaTranslateRows(data)");
    EXPECT_EQ(Str("return Choices(hdr)"), "Мягко|<LOC faf_film>Film|<LOC _Off>|");
    Run("LOC = gameLOC");

    // English, a language without a text, and no help module: the own texts again
    for (const char* const back : {"__language = 'us'", "__language = 'xx'", "helpBroken = true"}) {
      Run("helpBroken = false __language = 'ru' ScfaTranslateRows(data)");
      EXPECT_EQ(Str("return hdr.custom.states[1].text"), "Мягко") << back;
      Run(std::string(back) + " ScfaTranslateRows(data)");
      EXPECT_EQ(Str("return Choices(hdr)"), "Soft|<LOC faf_film>Film|<LOC _Off>|") << back;
      EXPECT_EQ(Str("return arrange.custom.text"), "Arrange") << back;
    }
  }

  /**
   * A player who can't read the game's language finds the way back: the row says "Language" in every one of them.
   */
  TEST_F(
    LuaOptionsAdvanced,
    TheLanguageRowSaysLanguageInEveryLanguage
  )
  {
    Run(R"(
      row = Item('selectedlanguage')
      row.title = '<LOC OPTIONS_0125>Language'
      data = { gameplay = { items = { row } } }
      shown = 'Sprache'
      function LOC(text) return shown end
      ScfaTranslateRows(data)
    )");
    EXPECT_EQ(Str("return row.title"), "Language / Sprache");
    Run("shown = 'Język' ScfaTranslateRows(data) ScfaTranslateRows(data)"); // listed again, in another language
    EXPECT_EQ(Str("return row.title"), "Language / Język");
    Run("shown = 'Language' ScfaTranslateRows(data)");
    EXPECT_EQ(Str("return row.title"), "<LOC OPTIONS_0125>Language");
  }

  /**
   * FAF's options screen shows a row's help only from its tooltip table: a row without an entry there gets one that
   * reads the help in the player's language when it is shown, else the row's own tip. FAF's entries stay.
   */
  TEST_F(
    LuaOptionsAdvanced,
    ARowWithoutAFafTooltipShowsItsHelp
  )
  {
    Run(
      "data = { video = { items = { Item('vsync', { tip = 'engine tip' }), Item('hdr', { tip = 'English tip' }),"
      " Item('render_scale_fps'), Item('plain_row') } },"
      " gameplay = { items = { Item('factory_preorders', { tip = 'Factory tip' }),"
      " Item('custom_tip_row', { tip = 'Custom tip' }) } } }"
      " __language = 'us' ScfaTranslateRows(data) tips = tooltipModule.Tooltips"
    );
    EXPECT_EQ(Str("return tips.options_vsync.description"), "FAF's own text");
    EXPECT_TRUE(Bool("return tips.options_plain_row == nil")); // nothing to say: FAF's screen shows what it did
    EXPECT_EQ(Str("return tips.options_hdr.title"), "hdr");
    EXPECT_EQ(Str("return tips.options_hdr.description"), "English tip");
    EXPECT_EQ(Str("return tips.options_factory_preorders.description"), "Factory tip");
    EXPECT_EQ(Str("return tips.options_custom_tip_row.description"), "Custom tip");
    // a row with help in the help module only
    EXPECT_EQ(Str("return tips.options_render_scale_fps.description"), Str("return help.Help('render_scale_fps')"));
    EXPECT_NE(Str("return tips.options_render_scale_fps.description"), "");

    // the same entries after a language change: the text of the new language, and the row's translated title
    Run("__language = 'fr' ScfaTranslateRows(data)");
    EXPECT_EQ(Str("return tips.options_hdr.description"), Str("return help.Translated('hdr')"));
    EXPECT_NE(Str("return tips.options_hdr.description"), "English tip");
    EXPECT_EQ(Str("return tips.options_hdr.title"), Str("return help.Title('hdr')"));
    EXPECT_EQ(
      Str("return tips.options_factory_preorders.description"), Str("return help.Translated('factory_preorders')")
    );
    EXPECT_EQ(Str("return tips.options_custom_tip_row.description"), "Custom tip"); // no French text: its tip
    EXPECT_EQ(Str("return tips.options_vsync.description"), "FAF's own text");
  }

  /**
   * The tooltip entries the hook of FAF's tooltip table adds (the display, the splat limit, the windowed menu, the
   * replay rows) show the title and help of the player's language when the tooltip is read; an entry whose title
   * the game translates keeps its tag, and an entry FAF wrote itself stays FAF's.
   */
  TEST_F(
    LuaOptionsAdvanced,
    TheTooltipsTheHookAddsFollowTheLanguage
  )
  {
    const std::string tooltipHook = ReadFile(std::string(SCFA_HOOK_LUA_DIR) + "/ui/help/tooltips.lua");
    Run("Tooltips = {} __language = 'us'");
    Run(tooltipHook);
    EXPECT_EQ(Str("return Tooltips.options_display_monitor.title"), "Display");
    EXPECT_TRUE(
      Bool("return string.find(Tooltips.options_display_monitor.description, 'full screen', 1, true) ~= nil")
    );
    EXPECT_EQ(Str("return Tooltips.options_windowed_menu.title"), "Windowed Menu & Lobby");
    EXPECT_EQ(
      Str("return Tooltips.options_replay_keyframe_budget.title"),
      "<LOC OPTIONS_REPLAY_KEYFRAME_BUDGET_TITLE>Replay keyframe cache (MB)"
    );
    Run("english = Tooltips.options_splat_budget_tier.description __language = 'de'");
    EXPECT_EQ(Str("return Tooltips.options_display_monitor.title"), "Bildschirm");
    EXPECT_EQ(
      Str("return Tooltips.options_display_monitor.description"), Str("return help.Translated('display_monitor')")
    );
    EXPECT_EQ(Str("return Tooltips.options_windowed_menu.title"), Str("return help.Title('windowed_menu')"));
    EXPECT_EQ(Str("return Tooltips.options_windowed_menu.description"), Str("return help.Translated('windowed_menu')"));
    EXPECT_TRUE(
      Bool("local text = Tooltips.options_splat_budget_tier.description return text ~= '' and text ~= english")
    );
    EXPECT_EQ(
      Str("return Tooltips.options_replay_keyframe_budget.title"), Str("return help.Title('replay_keyframe_budget')")
    );
    EXPECT_EQ(Str("return Tooltips.options_secondary_adapter.title"), "<LOC OPTIONS_0147>Secondary Adapter");
    // without the help module: the entry's own text
    Run("helpBroken = true");
    EXPECT_EQ(Str("return Tooltips.options_display_monitor.title"), "Display");
    EXPECT_EQ(Str("return Tooltips.options_splat_budget_tier.description"), Str("return english"));
    // FAF's Lua carries the entry already: left as FAF wrote it
    Run("helpBroken = false Tooltips = { options_display_monitor = { title = 'FAF', description = 'FAF text' } }");
    Run(tooltipHook);
    EXPECT_EQ(Str("return Tooltips.options_display_monitor.description"), "FAF text");
    EXPECT_EQ(Str("return Tooltips.options_display_monitor.title"), "FAF");
  }

  /**
   * Units Behind Terrain is an Effects row, after the craters, wherever the registry lists it.
   */
  TEST_F(
    LuaOptionsAdvanced,
    UnitsBehindTerrainSitsUnderEffects
  )
  {
    Run(
      "video = { items = {"
      " Item('hidden_units', { renderFeature = true }), Item('vsync'), Item('fps_limit', { renderFeature = true }),"
      " Item('hit_marks', { renderFeature = true }), Item('soft_particles', { renderFeature = true }) } }"
      " ScfaGroupAdvanced(video)"
    );
    EXPECT_EQ(Str("return Keys(video)"), "vsync fps_limit # soft_particles hit_marks hidden_units ");
    EXPECT_EQ(Str("return Header(video).title"), "Effects");
  }

  TEST_F(
    LuaOptionsAdvanced,
    TheHeadersAreInThePlayersLanguage
  )
  {
    Run("__language = 'us' video = Tab() ScfaGroupAdvanced(video)");
    EXPECT_EQ(Str("return Header(video).title"), "Screen and performance");
    Run("__language = 'ru' video = Tab() ScfaGroupAdvanced(video)");
    EXPECT_NE(Str("return Header(video).title"), "Screen and performance");
    EXPECT_EQ(Num("return string.byte(Header(video).title, 1)"), 208.0); // Cyrillic, UTF-8 lead byte 0xD0
    // A language without a text, and no optionhelp.lua at all: English.
    Run("__language = 'xx' video = Tab() ScfaGroupAdvanced(video)");
    EXPECT_EQ(Str("return Header(video).title"), "Screen and performance");
    Run("__language = 'ru' helpBroken = true video = Tab() ScfaGroupAdvanced(video)");
    EXPECT_EQ(Str("return Header(video).title"), "Screen and performance");
  }

  /**
   * The Graphics preset's help and every group header have a text in each shipped language.
   */
  TEST_F(
    LuaOptionsAdvanced,
    ThePresetHelpAndTheHeadersHaveEveryShippedLanguage
  )
  {
    Run("__language = 'us' english = help.Help('scfa_visual_preset')");
    EXPECT_NE(Str("return english"), "");
    for (const char* language : {"ru", "de", "fr", "pl", "es", "it", "cz", "cn", "tw", "ko", "kk"}) {
      Run(std::string("__language = '") + language + "'");
      EXPECT_TRUE(Bool("local text = help.Help('scfa_visual_preset') return text ~= '' and text ~= english"))
        << language;
      for (const char* group :
           {"screen", "detail", "lighting", "glow", "effects", "shadows", "water", "world", "image", "more"}) {
        EXPECT_TRUE(Bool(std::string("return help.Header('") + group + "') ~= nil")) << language << " " << group;
      }
    }
  }

  /**
   * Every row the hook groups on the Video tab, and the screen rows the engine adds, has help in each shipped
   * language; the engine's own rows have a title in each too. FAF's rows are named and explained by the game.
   */
  TEST_F(
    LuaOptionsAdvanced,
    TheEnginesVideoRowsHaveHelpAndATitleInEveryShippedLanguage
  )
  {
    const char* const rows[] = {
      "scfa_visual_preset",
      "display_monitor",
      "fps_limit",
      "render_scale",
      "render_scale_fps",
      "render_scale_highest",
      "render_scale_fast",
      "texture_anisotropy",
      "ground_relief",
      "far_trees",
      "splat_budget_tier",
      "modern_lighting",
      "hdr",
      "hdr_auto_exposure",
      "hdr_exposure_level",
      "hdr_contrast",
      "ambient_occlusion",
      "ray_bounce_optin",
      "atmosphere",
      "bloom_wide_level",
      "grade_on",
      "dynlights_quality",
      "particle_quality",
      "soft_particles",
      "movement_dust",
      "splat_stack",
      "wreck_glow",
      "hit_marks",
      "shield_ripples",
      "unit_wet",
      "hidden_units",
      "shadow_filtering",
      "shadow_cascades",
      "cloud_shadows",
      "water_quality",
      "water_reflections",
      "water_detail",
      "water_caustics",
      "sky_sim",
      "sun_disc",
      "grass_tufts",
      "weather",
      "day_night",
      "lobby_look",
      "fxaa_on",
      "taa",
      "sharpen_level",
      "hill_shadows",
      "water_sim",
      "water_sim_foam",
      "water_sim_wakes",
      "water_particle_wakes",
      "windowed_menu",
      "scfa_menu_music", // on the Sound tab
    };
    for (const char* language : {"ru", "de", "fr", "pl", "es", "it", "cz", "cn", "tw", "ko", "kk"}) {
      Run(std::string("__language = '") + language + "'");
      for (const char* row : rows) {
        EXPECT_TRUE(Bool(std::string("local text = help.Translated('") + row + "') return text ~= nil and text ~= ''"))
          << language << " help " << row;
        EXPECT_TRUE(Bool(std::string("local text = help.Title('") + row + "') return text ~= nil and text ~= ''"))
          << language << " title " << row;
      }
    }
    // English names a row by its own title
    Run("__language = 'us'");
    EXPECT_TRUE(Bool("return help.Title('hdr') == nil"));
    // every title listed is complete: none in a few languages only
    EXPECT_TRUE(Bool(
      "for _, key in help.TitleKeys() do"
      "  for _, language in { 'ru', 'de', 'fr', 'pl', 'es', 'it', 'cz', 'cn', 'tw', 'ko', 'kk' } do"
      "    __language = language"
      "    if not help.Title(key) then return false end"
      "  end "
      "end "
      "return true"
    ));
  }

  /**
   * Issue #1113: no title of ours says "scale" in any language, as the English ones don't (moho/render/OptionNames.h),
   * and the rows named after a size or a resolution use one word for it. Several languages have that word for the
   * map's zoom, too, which one row is about.
   */
  TEST_F(
    LuaOptionsAdvanced,
    NoTitleSaysScaleInAnyLanguage
  )
  {
    struct Words
    {
      const char* language;
      const char* scale[2]; // how "scale" begins there; a second one is empty when there is none
      const char* size;
      const char* resolution;
    };
    const Words all[] = {
      {"ru", {"асштаб", ""}, "азмер", "Разрешение"},
      {"de", {"kalier", "Maßstab"}, "röße", "uflösung"},
      {"fr", {"chelle", ""}, "Taille", "Résolution"},
      {"pl", {"kala ", "kalowan"}, "Rozmiar", "Rozdzielczość"},
      {"es", {"scala", ""}, "Tamaño", "Resolución"},
      {"it", {"cala ", "calatura"}, "Dimensione", "Risoluzione"},
      {"cz", {"ěřítk", "kálov"}, "Velikost", "Rozlišení"},
      {"cn", {"缩放", ""}, "大小", "分辨率"},
      {"tw", {"縮放", ""}, "大小", "解析度"},
      {"ko", {"배율", "스케일"}, "크기", "해상도"},
      {"kk", {"асштаб", ""}, "өлшем", "ажыратымдылығы"},
    };
    for (const Words& words : all) {
      Run(std::string("__language = '") + words.language + "'");
      const int count = static_cast<int>(Num("keys = help.TitleKeys() return table.getn(keys)"));
      ASSERT_GT(count, 50);
      for (int key = 1; key <= count; ++key) {
        if (Bool("return keys[" + std::to_string(key) + "] == 'reclaim_prop_zoom'")) {
          continue;
        }
        const std::string title = Str("return help.Title(keys[" + std::to_string(key) + "])") + " ";
        for (const std::string scale : words.scale) {
          EXPECT_TRUE(scale.empty() || title.find(scale) == std::string::npos) << words.language << ": " << title;
        }
      }
      for (const char* const row :
           {"ui_scale", "ui_scale_auto", "menu_scale", "menu_text_scale", "scfa_menu_ice_scale"}) {
        const std::string title = Str(std::string("return help.Title('") + row + "')");
        EXPECT_NE(title.find(words.size), std::string::npos) << words.language << ": " << title;
      }
      const std::string title = Str("return help.Title('render_scale')");
      EXPECT_NE(title.find(words.resolution), std::string::npos) << words.language << ": " << title;
    }
  }

  /**
   * Issue #798: the engine's tooltip replaces FAF's help of "Scale strategic icons", which FAF translates only into
   * Traditional Chinese; every language the game ships keeps a text of its own (TZM reads the English, as before).
   */
  TEST_F(
    LuaOptionsAdvanced,
    TheIconScaleHelpHasEveryShippedLanguage
  )
  {
    Run("__language = 'us' english = help.Help('strat_icon_scale')");
    EXPECT_NE(Str("return english"), "");
    for (const char* language : {"ru", "de", "fr", "pl", "es", "it", "cz", "cn", "tw", "ko"}) {
      Run(std::string("__language = '") + language + "'");
      EXPECT_TRUE(Bool("local text = help.Help('strat_icon_scale') return text ~= '' and text ~= english")) << language;
    }
  }

  /**
   * Menu Settings' "ICE debug panel size": the same English as its option and a text in every shipped language, as its
   * neighbour "Auto-open ICE debug panel" has.
   */
  TEST_F(
    LuaOptionsAdvanced,
    TheIcePanelScaleHelpHasEveryShippedLanguage
  )
  {
    Run("__language = 'us' english = help.Help('scfa_menu_ice_scale')");
    EXPECT_EQ(
      Str("return english"),
      "Resize the network panel, including text and buttons. The panel shrinks if needed to fit the window."
    );
    for (const char* language : {"ru", "de", "fr", "pl", "es", "it", "cz", "cn", "tw", "ko", "kk"}) {
      Run(std::string("__language = '") + language + "'");
      EXPECT_TRUE(Bool("local text = help.Help('scfa_menu_ice_scale') return text ~= '' and text ~= english"))
        << language;
    }
  }

  /**
   * Options > Gameplay > Queue Over Reclaim: the same English as its option and a text in every shipped language, as
   * its neighbour Transport Pre-orders has.
   */
  TEST_F(
    LuaOptionsAdvanced,
    TheQueueOverReclaimHelpHasEveryShippedLanguage
  )
  {
    Run("__language = 'us' english = help.Help('queue_over_reclaim')");
    EXPECT_EQ(
      Str("return english"),
      "Allow placing a building over a structure that one of your queued reclaim orders targets, to replace a "
      "misplaced factory, a power generator or an extractor. Only in games where every player runs this engine."
    );
    for (const char* language : {"ru", "de", "fr", "pl", "es", "it", "cz", "cn", "tw", "ko", "kk"}) {
      Run(std::string("__language = '") + language + "'");
      EXPECT_TRUE(Bool("local text = help.Help('queue_over_reclaim') return text ~= '' and text ~= english"))
        << language;
    }
  }

  /**
   * Options > Gameplay > Queue Over Dying Structures: the same.
   */
  TEST_F(
    LuaOptionsAdvanced,
    TheQueueOverDyingHelpHasEveryShippedLanguage
  )
  {
    Run("__language = 'us' english = help.Help('queue_over_dying')");
    EXPECT_EQ(
      Str("return english"),
      "Allow placing a building over a destroyed structure while it is still collapsing. The engineer goes there and "
      "builds as soon as the structure is gone. Only in games where every player runs this engine."
    );
    for (const char* language : {"ru", "de", "fr", "pl", "es", "it", "cz", "cn", "tw", "ko", "kk"}) {
      Run(std::string("__language = '") + language + "'");
      EXPECT_TRUE(Bool("local text = help.Help('queue_over_dying') return text ~= '' and text ~= english")) << language;
    }
  }

  /**
   * Options > Gameplay > Faster Unit Response: help and a title in every shipped language.
   */
  TEST_F(
    LuaOptionsAdvanced,
    TheFasterUnitResponseRowHasHelpAndATitleInEveryShippedLanguage
  )
  {
    Run("__language = 'us' english = help.Help('client_predict')");
    EXPECT_EQ(
      Str("return english"),
      "In games on a game server, your units usually start acting on an order on your screen before the server has "
      "answered (client prediction). Off: your units are shown exactly where the server has them, and act on an order "
      "about 0.6 to 1 second after the click, depending on your ping. The game itself is the same either way."
    );
    for (const char* language : {"ru", "de", "fr", "pl", "es", "it", "cz", "cn", "tw", "ko", "kk"}) {
      Run(std::string("__language = '") + language + "'");
      EXPECT_TRUE(Bool("local text = help.Help('client_predict') return text ~= '' and text ~= english")) << language;
      EXPECT_TRUE(Bool("return (help.Title('client_predict') or '') ~= ''")) << language;
    }
  }

  /**
   * Options > Gameplay > Snap Blocked Buildings: the same.
   */
  TEST_F(
    LuaOptionsAdvanced,
    TheSnapBlockedBuildingsHelpHasEveryShippedLanguage
  )
  {
    Run("__language = 'us' english = help.Help('snap_blocked_buildings')");
    EXPECT_EQ(
      Str("return english"),
      "A building that can't be placed because another one is in the way moves beside it, to the nearest place without "
      "a gap. Places that give an adjacency bonus come first, and the cursor decides the side. A place that is free is "
      "never changed."
    );
    for (const char* language : {"ru", "de", "fr", "pl", "es", "it", "cz", "cn", "tw", "ko", "kk"}) {
      Run(std::string("__language = '") + language + "'");
      EXPECT_TRUE(Bool("local text = help.Help('snap_blocked_buildings') return text ~= '' and text ~= english"))
        << language;
    }
  }

  /**
   * Options > Interface > Show Lifebars Only When Damaged: the same English as its option and a text in every shipped
   * language.
   */
  TEST_F(
    LuaOptionsAdvanced,
    TheLifebarsOnlyWhenDamagedHelpHasEveryShippedLanguage
  )
  {
    Run("__language = 'us' english = help.Help('gui_lifebar_only_damaged')");
    EXPECT_EQ(
      Str("return english"),
      "Units at full health show no bars under them. Damage, a damaged or recharging shield, work in progress and low "
      "fuel still show, and so do the names of units."
    );
    for (const char* language : {"ru", "de", "fr", "pl", "es", "it", "cz", "cn", "tw", "ko", "kk"}) {
      Run(std::string("__language = '") + language + "'");
      EXPECT_TRUE(Bool("local text = help.Help('gui_lifebar_only_damaged') return text ~= '' and text ~= english"))
        << language;
    }
  }

  /**
   * data/scfa/lua/options/options.lua wraps the game's own setter of the display option, which the options call at the
   * start: an error there leaves every option after it unset.
   */
  TEST_F(
    LuaOptionsAdvanced,
    TheDisplayOptionStillCallsTheGamesSetter
  )
  {
    const std::string hook = ReadFile(std::string(SCFA_HOOK_LUA_DIR) + "/options/options.lua");
    const std::size_t from = hook.find("-- Windowed Menu & Lobby");
    ASSERT_NE(from, std::string::npos);
    const std::size_t to = hook.find("\nend", from);
    ASSERT_NE(to, std::string::npos);
    Run(R"(
      applied = nil
      options = { video = { items = {
        { key = 'primary_adapter', set = function(key, value, startup) applied = value end },
        { key = 'vsync' },
        { key = 'lock_fullscreen_cursor_to_window' },
      } } }
      function HasOptionKey(items, key) return false end
    )");
    Run(hook.substr(from, to + 4 - from));
    Run("options.video.items[1].set('primary_adapter', 5, true)");
    EXPECT_EQ(Num("return applied"), 5.0);
    Run(
      "import = function(path) return { OnPrimaryAdapterChanged = function(value) changed = value end } end "
      "options.video.items[1].set('primary_adapter', 3, false)"
    );
    EXPECT_EQ(Num("return applied"), 3.0);
    EXPECT_EQ(Num("return changed"), 3.0);
  }

  /**
   * While the command line sets the mode, Primary Adapter's default is 'overridden', which a new profile stores. FAF's
   * SetCurrent asks the option what to save in its place: never a resolution the player didn't choose.
   */
  TEST_F(
    LuaOptionsAdvanced,
    TheCommandLinesModeIsSavedAsBorderless
  )
  {
    const std::string hook = ReadFile(std::string(SCFA_HOOK_LUA_DIR) + "/options/options.lua");
    const std::size_t from = hook.find(
      "        for _, item in video.items do\n            if item.key == 'primary_adapter' then\n                "
      "item.default"
    );
    ASSERT_NE(from, std::string::npos);
    const std::size_t to = hook.find("\n        end\n", from);
    ASSERT_NE(to, std::string::npos);
    Run(R"(
      item = { key = 'primary_adapter', default = '1024,768,60', custom = { states = {} } }
      item.ignore = function(value) if value == 'overridden' then return '1024,768,60' end end
      video = { items = { item } }
    )");
    Run(hook.substr(from, to + 12 - from));
    EXPECT_EQ(Str("return item.default"), "borderless");
    EXPECT_EQ(Str("return item.ignore('overridden')"), "borderless");
    EXPECT_TRUE(Bool("return item.ignore('1920,1080,60') == nil and item.ignore('windowed') == nil"));
  }

  /**
   * Interface text (data/scfa/modules/lua/ui/interfacetext.lua): MSDF fonts or Original; the remastered UI look draws
   * every interface text with MSDF fonts whatever the player chose, and the options screens show the row locked while
   * the look's value being edited is On. A profile that saved the old third choice (1, Small text original) gets MSDF
   * fonts.
   */
  class LuaInterfaceText : public scfa_lua_tests::LuaFixture
  {
  protected:
    void SetUp() override
    {
      const std::string module = ReadFile(std::string(SCFA_LAUNCHER_LUA_DIR) + "/../interfacetext.lua");
      Run(R"(
        commands = {}
        function ConExecute(command) table.insert(commands, command) end
        function ConTextMatches(command) return { command } end
        remasterOn = false
        profile = { interface_text = 0 }
        written = 0
        function import(path)
          if path == '/lua/user/prefs.lua' then
            return {
              GetOption = function(key) return profile[key] end,
              GetFromCurrentProfile = function(field)
                if field ~= 'options' then return nil end
                local copy = {}
                for k, v in profile do copy[k] = v end
                return copy
              end,
              SetToCurrentProfile = function(field, value)
                if field == 'options' then profile = value written = written + 1 end
              end,
            }
          end
          if path == '/scfa/modules/lua/ui/remaster/remaster.lua' then
            return { Enabled = function() return remasterOn end }
          end
          if path == '/scfa/modules/lua/ui/interfacetext.lua' then
            return text
          end
          return {}
        end
        function Last() return commands[table.getn(commands) - 1] .. ' / ' .. commands[table.getn(commands)] end
      )");
      Run(
        "local chunk = assert(loadstring(" + Quoted(module) +
        "))\n"
        "text = setmetatable({}, { __index = _G }) setfenv(chunk, text) chunk()"
      );
    }
  };

  TEST_F(
    LuaInterfaceText,
    TheRemasteredLookUsesMsdfFontsAndGivesThePlayersChoiceBack
  )
  {
    Run("text.Apply()"); // nothing chosen in this state yet: the profile's choice, Original
    EXPECT_EQ(Str("return Last()"), "ren_MsdfTextMinSize 1 / ren_MsdfText 0");
    Run("remasterOn = true text.Apply()");
    EXPECT_EQ(Str("return Last()"), "ren_MsdfTextMinSize 1 / ren_MsdfText 1");
    Run("text.Apply(0)"); // chosen while the look is on: kept for later, MSDF fonts now
    EXPECT_EQ(Str("return Last()"), "ren_MsdfTextMinSize 1 / ren_MsdfText 1");
    Run("remasterOn = false text.Apply()");
    EXPECT_EQ(Str("return Last()"), "ren_MsdfTextMinSize 1 / ren_MsdfText 0");
    Run("text.Apply(2)");
    EXPECT_EQ(Str("return Last()"), "ren_MsdfTextMinSize 1 / ren_MsdfText 1");
    EXPECT_EQ(Num("return written"), 0.0);
  }

  TEST_F(
    LuaInterfaceText,
    TheOldSmallTextOriginalChoiceBecomesMsdfFontsInTheProfile
  )
  {
    Run("profile = { interface_text = 1, other = 'kept' } text.Apply()");
    EXPECT_EQ(Str("return Last()"), "ren_MsdfTextMinSize 1 / ren_MsdfText 1");
    EXPECT_EQ(Num("return profile.interface_text"), 2.0);
    EXPECT_EQ(Str("return profile.other"), "kept");
    EXPECT_EQ(Num("return written"), 1.0);
    Run("text.Apply()"); // once only
    EXPECT_EQ(Num("return written"), 1.0);
  }

  /**
   * FAF's options.lua carries the entry with three choices; data/scfa/lua/options/options.lua takes it over with two,
   * keeping FAF's title, and the choice goes through interfacetext.lua instead of FAF's setter.
   */
  TEST_F(
    LuaInterfaceText,
    TheOptionTakesOverFafsEntryWithTwoChoices
  )
  {
    const std::string hook = ReadFile(std::string(SCFA_HOOK_LUA_DIR) + "/options/options.lua");
    const std::size_t from = hook.find("-- Interface text (ren_MsdfText)");
    ASSERT_NE(from, std::string::npos);
    const std::size_t to = hook.find("\nend", from);
    ASSERT_NE(to, std::string::npos);
    Run(R"(
      fafSet = false
      options = { video = { items = {
        { key = 'vsync' },
        { key = 'interface_text', title = 'FAF title', type = 'toggle', default = 2,
          set = function() fafSet = true end,
          custom = { states = { { key = 2 }, { key = 1 }, { key = 0 } } } },
      } } }
    )");
    Run(hook.substr(from, to + 4 - from));
    EXPECT_EQ(Num("return table.getn(options.video.items)"), 2.0);
    EXPECT_EQ(Str("return options.video.items[2].title"), "FAF title");
    EXPECT_EQ(Num("return table.getn(options.video.items[2].custom.states)"), 2.0);
    EXPECT_EQ(Num("return options.video.items[2].custom.states[1].key"), 0.0);
    EXPECT_EQ(Num("return options.video.items[2].custom.states[2].key"), 2.0);
    Run("options.video.items[2].set('interface_text', 0, true)");
    EXPECT_FALSE(Bool("return fafSet"));
    EXPECT_EQ(Str("return Last()"), "ren_MsdfTextMinSize 1 / ren_MsdfText 0");
    EXPECT_TRUE(Bool("return options.video.items[2].locked == text.Locked"));
  }

  /**
   * The row goes from Video, where FAF's entry and the block above put it, to Interface after Remastered UI look.
   */
  TEST_F(
    LuaInterfaceText,
    TheRowMovesToInterfaceAfterTheLook
  )
  {
    const std::string hook = ReadFile(std::string(SCFA_HOOK_LUA_DIR) + "/options/options.lua");
    const std::size_t from = hook.find("-- Interface text goes to Interface");
    ASSERT_NE(from, std::string::npos);
    const std::size_t to = hook.find("\nend", from);
    ASSERT_NE(to, std::string::npos);
    Run(R"(
      options = {
        video = { items = { { key = 'vsync' }, { key = 'interface_text' }, { key = 'fidelity' } } },
        ui = { items = { { key = 'skin_change_on_start' }, { key = 'scfa_ui_remaster' }, { key = 'ui_scale' } } },
      }
    )");
    Run(hook.substr(from, to + 4 - from));
    EXPECT_EQ(Num("return table.getn(options.video.items)"), 2.0);
    EXPECT_EQ(Str("return options.video.items[2].key"), "fidelity");
    EXPECT_EQ(Num("return table.getn(options.ui.items)"), 4.0);
    EXPECT_EQ(Str("return options.ui.items[3].key"), "interface_text");
    EXPECT_EQ(Str("return options.ui.items[4].key"), "ui_scale");
  }

  /**
   * FAF's entry may sit in Interface already: it still ends up once, after Remastered UI look.
   */
  TEST_F(
    LuaInterfaceText,
    TheRowInInterfaceMovesAfterTheLook
  )
  {
    const std::string hook = ReadFile(std::string(SCFA_HOOK_LUA_DIR) + "/options/options.lua");
    const std::size_t from = hook.find("-- Interface text goes to Interface");
    ASSERT_NE(from, std::string::npos);
    const std::size_t to = hook.find("\nend", from);
    ASSERT_NE(to, std::string::npos);
    Run(R"(
      options = {
        video = { items = { { key = 'vsync' } } },
        ui = { items = { { key = 'scfa_ui_remaster' }, { key = 'ui_scale' }, { key = 'interface_text' } } },
      }
    )");
    Run(hook.substr(from, to + 4 - from));
    EXPECT_EQ(Num("return table.getn(options.ui.items)"), 3.0);
    EXPECT_EQ(Str("return options.ui.items[2].key"), "interface_text");
    EXPECT_EQ(Str("return options.ui.items[3].key"), "ui_scale");
  }

  TEST_F(
    LuaInterfaceText,
    AnUnknownSavedValueCountsAsMsdfFonts
  )
  {
    Run("profile = { interface_text = 'junk' } text.Apply()");
    EXPECT_EQ(Str("return Last()"), "ren_MsdfTextMinSize 1 / ren_MsdfText 1");
    EXPECT_EQ(Num("return written"), 0.0);
  }

  TEST_F(
    LuaInterfaceText,
    AnEngineWithoutTheCommandsIsLeftAlone
  )
  {
    Run("ConTextMatches = nil text.Apply(0)");
    EXPECT_EQ(Num("return table.getn(commands)"), 0.0);
  }

  TEST_F(
    LuaInterfaceText,
    TheRowIsLockedOnlyWhileTheLookIsOn
  )
  {
    EXPECT_TRUE(
      Bool("local why, value = text.Locked({ scfa_ui_remaster = true }) return type(why) == 'string' and value == 2")
    );
    // In replays: the choice still applies to games, so it stays open
    EXPECT_TRUE(Bool("return text.Locked({ scfa_ui_remaster = 'replay' }) == nil"));
    EXPECT_TRUE(Bool("return text.Locked({ scfa_ui_remaster = false }) == nil"));
    EXPECT_TRUE(Bool("return text.Locked(nil) == nil"));
  }

  /**
   * The options screens' check (optionspage.lua, Locked): an option's `locked` decides with the values being edited, an
   * error in it leaves the row open, and an option without one is never locked.
   */
  TEST_F(
    LuaOptionsAdvanced,
    AnOptionsLockedCheckSeesTheValuesBeingEdited
  )
  {
    LoadLauncherLang();
    Run(R"(
      function noop() end
      function import(path)
        if path == '/scfa/modules/lua/ui/launcher/lang.lua' then return launcherLang end
        return setmetatable({}, { __index = function() return noop end })
      end
    )");
    Run(ReadFile(std::string(SCFA_LAUNCHER_LUA_DIR) + "/optionspage.lua"));
    Run(R"(
      item = { key = 'interface_text', locked = function(pending)
        if pending.scfa_ui_remaster == true then return 'why', 2 end
      end }
      broken = { key = 'x', locked = function(pending) error('broken') end }
    )");
    EXPECT_TRUE(
      Bool("local why, value = Locked(item, { scfa_ui_remaster = true }) return why == 'why' and value == 2")
    );
    EXPECT_TRUE(Bool("return Locked(item, { scfa_ui_remaster = false }) == nil"));
    EXPECT_TRUE(Bool("return Locked(broken, {}) == nil"));
    EXPECT_TRUE(Bool("return Locked({ key = 'plain' }, {}) == nil"));
    EXPECT_TRUE(Bool("return Locked(nil, {}) == nil"));
  }

  /**
   * Issue #798: FAF's "Scale strategic icons" sets only ui_StrategicIconScale; the hook makes it scale missiles in
   * flight (ui_ProjectileIconScale) too, at the start and on Apply, after FAF's own setter.
   */
  class LuaOptionsIconScale : public scfa_lua_tests::LuaFixture
  {
  protected:
    void RunHookBlock()
    {
      const std::string hook = ReadFile(std::string(SCFA_HOOK_LUA_DIR) + "/options/options.lua");
      const std::size_t from = hook.find("-- FAF's \"Scale strategic icons\"");
      ASSERT_NE(from, std::string::npos);
      const std::size_t to = hook.find("\nend", from);
      ASSERT_NE(to, std::string::npos);
      Run(hook.substr(from, to + 4 - from));
    }

    void SetUp() override
    {
      Run(R"(
        commands = {}
        function ConExecute(command) table.insert(commands, command) end
        options = { ui = { items = {
          { key = 'strat_icon_scale', set = function(key, value, startup)
              ConExecute('ui_StrategicIconScale ' .. value)
            end },
        } } }
      )");
    }
  };

  TEST_F(
    LuaOptionsIconScale,
    TheStrategicIconScaleAlsoScalesMissilesInFlight
  )
  {
    RunHookBlock();
    Run("options.ui.items[1].set('strat_icon_scale', 2, true)");
    EXPECT_EQ(Num("return table.getn(commands)"), 2.0);
    EXPECT_EQ(Str("return commands[1]"), "ui_StrategicIconScale 2");
    EXPECT_EQ(Str("return commands[2]"), "ui_ProjectileIconScale 2");
    Run("commands = {} options.ui.items[1].set('strat_icon_scale', 1.5, false)");
    EXPECT_EQ(Str("return commands[2]"), "ui_ProjectileIconScale 1.5");
  }

  TEST_F(
    LuaOptionsIconScale,
    TheHookWrapsTheSetterOnceAndSkipsABrokenValue
  )
  {
    RunHookBlock();
    RunHookBlock(); // the hook file read twice must not set the scale twice
    Run("options.ui.items[1].set('strat_icon_scale', 2, true)");
    EXPECT_EQ(Num("return table.getn(commands)"), 2.0);
    Run("commands = {} options.ui.items[1].set('strat_icon_scale', 'big', true)");
    EXPECT_EQ(Num("return table.getn(commands)"), 1.0); // FAF's own setter only
  }

  TEST_F(
    LuaOptionsIconScale,
    AGameWithoutTheOptionIsLeftAlone
  )
  {
    Run("options = { ui = { items = { { key = 'something_else' } } } }");
    RunHookBlock();
    Run("options = {}");
    RunHookBlock();
    EXPECT_EQ(Num("return table.getn(commands)"), 0.0);
  }

  TEST_F(
    LuaOptionsAdvanced,
    DefaultsInAMatchLeaveTheOptionsThatNeedARestart
  )
  {
    Run(R"(
      items = { Item('graphics_api', { restart = true, default = 'auto' }), Item('vsync', { default = 1 }) }
      function GetOptionsData() return { video = { items = items } } end
      function GetCurrent() return { graphics_api = 'vulkan', vsync = 0 } end
    )");
    Run("inMatch = true ResetToDefaults()");
    EXPECT_TRUE(Bool("return saved.graphics_api == 'vulkan' and saved.vsync == 1"));
    EXPECT_EQ(Str("return items[1].default"), "auto");
    Run("resetBroken = true");
    EXPECT_FALSE(Bool("return (pcall(ResetToDefaults))"));
    EXPECT_EQ(Str("return items[1].default"), "auto");
    Run("inMatch, resetBroken = false, false ResetToDefaults()");
    EXPECT_TRUE(Bool("return saved.graphics_api == 'auto' and saved.vsync == 1"));
  }

  /**
   * The language's default is its value now, set each time the options are listed: a saved language that is not
   * installed reads as 'us', and Defaults in a match must not save that.
   */
  TEST_F(
    LuaOptionsAdvanced,
    DefaultsInAMatchLeaveALanguageThatIsNotInstalled
  )
  {
    Run(R"(
      __language = 'us'
      fafOptions = { ui = { items = { Item('selectedlanguage', { default = 'us' }) } } }
      function GetCurrent() return { selectedlanguage = 'xx' } end
    )");
    Run("inMatch = true ResetToDefaults()");
    EXPECT_EQ(Str("return saved.selectedlanguage"), "xx");
    Run("inMatch = false ResetToDefaults()");
    EXPECT_EQ(Str("return saved.selectedlanguage"), "us");
  }
} // namespace

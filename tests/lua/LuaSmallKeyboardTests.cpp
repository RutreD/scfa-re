// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Engine addition: https://github.com/Draiget/scfa-re/issues/1187
//
// Every default action has a key that a small keyboard has (data/scfa/modules/lua/ui/game/smallkeyboard.lua, the hook
// of FAF's keymapper.lua, docs/playing/KEYBOARD.md). tests/lua/faf-keymap has FAF's files lua/keymap/<name>, unchanged,
// and the tests run FAF's own functions with our hook behind them, as the game does.

#include <algorithm>
#include <fstream>
#include <gtest/gtest.h>
#include <iterator>
#include <sstream>
#include <string>
#include <vector>

#include "LuaTestSupport.h"

namespace
{
  constexpr const char* kPresets[] = {"defaultKeyMap.lua", "hotbuildKeyMap.lua", "alternativeKeyMap.lua"};

  constexpr const char* kPage = SCFA_TEST_LUA_DIR "/../../docs/playing/KEYBOARD.md";

  constexpr const char* kHowTo = R"(
Whatever has a default key works on a small keyboard, too: laptops and small keyboards have no number pad, function row,
arrows or Home block. Do not take an action's key away and do not loosen this test.
The place of each such key: data/scfa/modules/lua/ui/game/smallkeyboard.lua
The rule:                   docs/rules/every-default-key-is-on-a-small-keyboard.md
The design, how to change:  docs/playing/KEYBOARD.md)";

  [[nodiscard]] std::string LuaFile(
    const std::string& name
  )
  {
    std::ifstream in(name, std::ios::binary);
    EXPECT_TRUE(in.good()) << name;
    std::string text{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    std::erase(text, '\r'); // a checkout on Windows may have its line ends
    return text;
  }

  class LuaSmallKeyboard : public scfa_lua_tests::LuaFixture
  {
  protected:
    void SetUp() override
    {
      Run(R"(
        logged, profile, modules = {}, {}, {}
        function LOG(text) table.insert(logged, text) end
        WARN = LOG
        function LOC(text) return text end
        function STR_xtoi(text) return tonumber(text, 16) end
        function table.getsize(t) local n = 0 for _ in t or {} do n = n + 1 end return n end
        function table.empty(t) return table.getsize(t) == 0 end
        function table.find(t, value) for k, v in t or {} do if v == value then return k end end end
        function Told(actions)
          local all = {}
          for action, key in actions do table.insert(all, action .. '=' .. key) end
          table.sort(all)
          return table.concat(all, ' ')
        end
        function Copy(t) local all = {} for k, v in t do all[k] = v end return all end
        function import(name)
          if not modules[name] then error('no module ' .. name) end
          return modules[name]
        end
        function Module(...)
          local env = setmetatable({}, { __index = _G })
          for _, source in ipairs(arg) do
            local chunk, problem = loadstring(source)
            if not chunk then error(problem) end
            setfenv(chunk, env)
            chunk()
          end
          return env
        end
        modules['/lua/user/prefs.lua'] = {
          GetFromCurrentProfile = function(key) return profile[key] end,
          SetToCurrentProfile = function(key, value) profile[key] = value end,
        }
        modules['/lua/keymap/keydescriptions.lua'] = { keyDescriptions = {} })");
      Give("source", LuaFile(SCFA_GAME_UI_LUA_DIR "/smallkeyboard.lua"));
      Run("small = Module(source); modules['/scfa/modules/lua/ui/game/smallkeyboard.lua'] = small");
      for (const char* const preset : kPresets) {
        Give("source", LuaFile(SCFA_TEST_LUA_DIR "/faf-keymap/" + std::string(preset)));
        Give("preset", preset);
        Run("modules[preset] = Module(source)");
      }
      // FAF's actions, as far as the maps name them: what only the two hotbuild maps have counts as a hotbuild key.
      Run(R"(
        modules['/lua/keymap/defaultkeymap.lua'] = modules['defaultKeyMap.lua']
        local plain, actions, debug = {}, {}, {}
        for _, action in modules['defaultKeyMap.lua'].defaultKeyMap do plain[action] = true end
        for name, map in modules do
          for _, action in map.defaultKeyMap or {} do
            actions[action] = { action = action, category = plain[action] and 'orders' or 'hotbuilding' }
          end
          for _, action in map.debugKeyMap or {} do debug[action] = { action = action, category = 'debug' } end
        end
        modules['/lua/keymap/keyactions.lua'] = { keyActions = actions }
        modules['/lua/keymap/debugkeyactions.lua'] = { debugKeyActions = debug })");
      Give("faf_mapper", LuaFile(SCFA_TEST_LUA_DIR "/faf-keymap/keymapper.lua"));
      Give("hook", LuaFile(SCFA_HOOK_LUA_DIR "/keymap/keymapper.lua"));
      Run("mapper = Module(faf_mapper, hook)");
    }

    /**
     * A player with FAF's preset and no keys of their own.
     */
    void Choose(
      const std::string& preset
    )
    {
      Give("preset", preset);
      Run("logged, profile = {}, { UserKeyMapName = preset }; faf = modules[preset].defaultKeyMap");
    }

    /**
     * The names of all keys, as the set `names`, and the eight ways to hold the modifiers.
     */
    void Names()
    {
      Give("source", LuaFile(SCFA_TEST_LUA_DIR "/faf-keymap/keyNames.lua"));
      Run(R"(names = {}; for _, name in Module(source).keyNames do names[name] = true end
             function Modifiers() return { '', 'Ctrl-', 'Shift-', 'Alt-', 'Ctrl-Shift-', 'Ctrl-Alt-', 'Shift-Alt-',
               'Ctrl-Shift-Alt-' } end)");
    }

    /**
     * What the page's table "The second keys" and the three presets have otherwise; empty when they say the same.
     */
    [[nodiscard]] std::string ThePageHasOtherwise(
      const std::string& page
    )
    {
      Give("rows", KeysOfThePage(page));
      Run(R"(
        local names = { ['-'] = 'Minus', ['='] = 'Equals', ['['] = 'LeftBracket', [']'] = 'RightBracket',
          ["'"] = 'Quote', [';'] = 'Semicolon', ['/'] = 'Slash', ['\\'] = 'Backslash', ['`'] = 'Tilde',
          ['Num-'] = 'NumMinus', ['Num+'] = 'NumPlus', ['Num*'] = 'NumStar', ['Num/'] = 'NumSlash',
          Up = 'UpArrow', Down = 'DownArrow', Left = 'LeftArrow', Right = 'RightArrow' }
        local function Key(text) -- "Ctrl+Alt+[" as "Ctrl-Alt-LeftBracket"
          local with = ''
          for _, modifier in ipairs({ 'Ctrl', 'Shift', 'Alt' }) do
            if string.sub(text, 1, string.len(modifier) + 1) == modifier .. '+' then
              with, text = with .. modifier .. '-', string.sub(text, string.len(modifier) + 2)
            end
          end
          return small.Normal(with .. (names[text] or text))
        end
        shown, used, wrong = {}, {}, {}
        for key, place in string.gfind(rows, '(%S+) (%S+)\n') do
          shown[Key(key)] = Key(place)
          if small.PlaceOf(Key(key)) ~= Key(place) then
            table.insert(wrong, 'the page has ' .. key .. ' on ' .. place .. ', the game on ' ..
              tostring(small.PlaceOf(Key(key))))
          end
        end)");
      for (const char* const preset : kPresets) {
        Choose(preset);
        Run(R"(for _, key in mapper.GetSecondKeys() do
                 local action = mapper.GetCurrentKeyMap()[key]
                 key = small.Normal(key)
                 if not shown[key] and not used[key] then
                   table.insert(wrong, 'the page lacks ' .. key .. ' (' .. action .. ')')
                 end
                 used[key] = true
               end)");
      }
      return Text(R"(
        for key in shown do if not used[key] then table.insert(wrong, 'nothing needs a place for ' .. key) end end
        table.sort(wrong)
        return table.concat(wrong, ', '))");
    }

    /**
     * The keys of the page's table, "F5 Alt+5" on a line of its own for each.
     */
    [[nodiscard]] static std::string KeysOfThePage(
      const std::string& page
    )
    {
      const std::size_t begin = page.find("\n## The second keys\n");
      if (begin == std::string::npos) {
        return {};
      }
      std::istringstream lines(page.substr(begin, page.find("\n## ", begin + 1) - begin));
      std::string keys;
      for (std::string line; std::getline(lines, line);) {
        std::vector<std::vector<std::string>> cells;
        std::istringstream row(line);
        for (std::string cell; std::getline(row, cell, '|');) {
          std::vector<std::string>& chords = cells.emplace_back();
          std::istringstream list(cell);
          for (std::string chord; std::getline(list, chord, ',');) {
            const bool isCode = chord.find('`') != std::string::npos;
            std::erase_if(chord, [](const char c) {
              return c == '`' || c == ' ';
            });
            chords.push_back(chord.empty() && isCode ? "`" : chord);
          }
        }
        if (cells.size() < 4 || cells[2].front().starts_with("FAF") || cells[2].front().starts_with("---")) {
          continue;
        }
        EXPECT_EQ(cells[2].size(), cells[3].size()) << "as many keys as places: " << line;
        for (std::size_t i = 0; i < std::min(cells[2].size(), cells[3].size()); ++i) {
          keys += cells[2][i] + " " + cells[3][i] + "\n";
        }
      }
      return keys;
    }

    void Give(
      const char* const name,
      const std::string& text
    )
    {
      lua_pushlstring(L(), text.data(), text.size());
      lua_setglobal(L(), name);
    }

    [[nodiscard]] std::string Text(
      const std::string& source
    )
    {
      const LuaPlus::LuaObject got = Run(source);
      return got.IsString() ? got.GetString() : "";
    }
  };

  // The law, first for all keys, whatever is put on them. The keys are few, so each case is gone through: that is the
  // proof. A small keyboard's keys are on every larger one, so one place is enough for all of them.

  TEST_F(
    LuaSmallKeyboard,
    EachKeyNameIsInExactlyOneTable
  )
  {
    Names();
    EXPECT_EQ(
      Text(R"(
      local wrong = {}
      for name in names do
        local n = (small.Present[name] and 1 or 0) + (small.Places[name] and 1 or 0) + (small.Never[name] and 1 or 0)
        if n ~= 1 then table.insert(wrong, name .. ' in ' .. n) end
      end
      for _, one in { small.Present, small.Places, small.Never } do
        for name in one do if not names[name] then table.insert(wrong, name .. ' is no name of a key') end end
      end
      table.sort(wrong)
      return table.concat(wrong, ', '))"),
      ""
    ) << "\nEach key of keyNames.lua is either on every keyboard (Present), or has a place there (Places), or takes no "
         "default (Never)."
      << kHowTo;
  }

  TEST_F(
    LuaSmallKeyboard,
    EachPlaceIsOnEveryKeyboard
  )
  {
    Names();
    EXPECT_EQ(
      Text(R"(
      local wrong, count, from = {}, 0, {}
      for _, with in ipairs(Modifiers()) do
        for name in small.Places do
          local place = small.PlaceOf(with .. name)
          count = count + 1
          if not place or not small.IsPresent(place) then
            table.insert(wrong, with .. name .. ' goes to ' .. tostring(place) .. ', which a small keyboard lacks')
          end
        end
        for name in small.Present do
          if small.PlaceOf(with .. name) ~= small.Normal(with .. name) then
            table.insert(wrong, with .. name .. ' is on every keyboard and has to stay')
          end
        end
      end
      for name in small.Places do -- alone, without modifiers, no two keys meet
        local place = small.PlaceOf(name)
        if from[place] then table.insert(wrong, name .. ' and ' .. from[place] .. ' share ' .. place) end
        from[place] = name
      end
      if count ~= 8 * table.getsize(small.Places) then table.insert(wrong, 'only ' .. count .. ' cases') end
      table.sort(wrong)
      return table.concat(wrong, ', '))"),
      ""
    ) << kHowTo;
  }

  /**
   * With modifiers two keys can meet, such as Alt-F12 and Alt-NumPlus: a small keyboard has fewer free keys than there
   * are cases. FAF's maps have no such two (below). Should one ever get them, the second is told and not lost in
   * silence.
   */
  TEST_F(
    LuaSmallKeyboard,
    TwoThatMeetAreTold
  )
  {
    Names();
    EXPECT_EQ(
      Text(R"(
      local at, silent, met = {}, {}, 0
      for _, with in ipairs(Modifiers()) do
        for name in small.Places do
          local place = small.PlaceOf(with .. name)
          for _, other in ipairs(at[place] or {}) do
            met = met + 1
            local second, without = small.SecondKeys({ [with .. name] = 'one', [other] = 'two' })
            if not second[place] or table.getsize(second) ~= 1 or table.getsize(without) ~= 1 then
              table.insert(silent, with .. name .. ' and ' .. other)
            end
          end
          at[place] = at[place] or {}
          table.insert(at[place], with .. name)
        end
      end
      if met == 0 then table.insert(silent, 'none met, so nothing was shown') end
      return table.concat(silent, ', '))"),
      ""
    ) << kHowTo;
  }

  TEST_F(
    LuaSmallKeyboard,
    AnyNewDefaultGetsItsPlace
  )
  {
    Names();
    EXPECT_EQ(
      Text(R"(
      local wrong = {}
      for _, with in ipairs(Modifiers()) do
        for name in small.Places do
          local second, without = small.SecondKeys({ [with .. name] = 'anything' })
          local place = next(second)
          if not place or not small.IsPresent(place) or second[place] ~= with .. name or next(without) then
            table.insert(wrong, with .. name)
          end
        end
      end
      return table.concat(wrong, ' '))"),
      ""
    ) << kHowTo;
  }

  // Then for what FAF ships, by FAF's own functions.

  TEST_F(
    LuaSmallKeyboard,
    EveryActionOfEachPresetHasAKeyThatEveryKeyboardHas
  )
  {
    for (const char* const preset : kPresets) {
      Choose(preset);
      EXPECT_EQ(
        Text(R"(
        local keys, reachable, wrong = mapper.GetKeyMappings(), {}, {}
        for key, info in keys do if small.IsPresent(key) then reachable[info.action] = true end end
        for key, action in faf do if not reachable[action] then wrong[action] = key end end
        return Told(wrong))"),
        ""
      ) << preset
        << kHowTo;
      EXPECT_EQ(Text("local _, without = mapper.GetSecondKeys(); return Told(without)"), "") << preset << kHowTo;
      EXPECT_TRUE(Bool("local second = mapper.GetSecondKeys(); return next(second) ~= nil"))
        << preset << ": nothing to do? Then the hook can go.";
    }
  }

  TEST_F(
    LuaSmallKeyboard,
    NoPlaceIsInUse
  )
  {
    // The key that the replay bar takes for itself, from its own file.
    const std::string bar = LuaFile(SCFA_GAME_UI_LUA_DIR "/replay_timeline.lua");
    const std::string set = "K.ToggleKey = '";
    const std::size_t at = bar.find(set);
    ASSERT_NE(at, std::string::npos);
    Give("bar", bar.substr(at + set.size(), bar.find('\'', at + set.size()) - at - set.size()));
    for (const char* const preset : kPresets) {
      Choose(preset);
      EXPECT_EQ(
        Text(R"(
        local taken = { [small.Normal(bar)] = 'the replay bar', ['Alt-F4'] = 'the system', ['Alt-Tab'] = 'the system',
          ['Alt-Space'] = 'the system', ['Alt-Enter'] = 'full screen' }
        for key, action in mapper.GetCurrentKeyMap() do taken[small.Normal(key)] = action end
        for key, info in mapper.GenerateHotbuildModifiers() do taken[small.Normal(key)] = info.action end
        local wrong = {}
        for place, key in mapper.GetSecondKeys() do
          if taken[place] then table.insert(wrong, place .. ' for ' .. key .. ' has ' .. taken[place]) end
        end
        return table.concat(wrong, ', '))"),
        ""
      ) << preset
        << "\nTwo actions on one key: give the key another place." << kHowTo;
    }
  }

  TEST_F(
    LuaSmallKeyboard,
    WhatFafHasStaysAsItIs
  )
  {
    for (const char* const preset : kPresets) {
      Choose(preset);
      Run("keys = mapper.GetKeyMappings()");
      EXPECT_EQ(
        Text(R"(
        local wrong = {}
        for key, action in mapper.GetCurrentKeyMap() do
          if not keys[key] or keys[key].action ~= action then wrong[action] = key end
        end
        return Told(wrong))"),
        ""
      ) << preset;
      EXPECT_EQ(
        Text("return keys.NumPlus.action .. ' ' .. keys.Equals.action"), "increase_game_speed increase_game_speed"
      );
      EXPECT_EQ(
        Text("return keys.NumMinus.action .. ' ' .. keys.Minus.action"), "decrease_game_speed decrease_game_speed"
      );
      EXPECT_EQ(
        Text("return keys.NumStar.action .. ' ' .. keys.Backspace.action"), "reset_game_speed reset_game_speed"
      );
      EXPECT_EQ(Text("return keys.NumSlash.action .. ' ' .. keys.Slash.action"), "show_fps show_fps");
      EXPECT_EQ(Text("return keys['Shift-Alt-9'].action"), "quick_load");
      EXPECT_EQ(Text("return keys['Ctrl-Alt-1'].action"), "toggle_notify_customiser");
    }
  }

  // And for a player who has set keys: FAF then keeps a whole map of theirs in the profile.

  TEST_F(
    LuaSmallKeyboard,
    APlayersOwnKeysHaveSecondKeysTooAndNothingIsStored
  )
  {
    for (const char* const preset : kPresets) {
      Choose(preset);
      Run("mapper.SetUserKeyMapping('Ctrl-Shift-Alt-K', nil, 'attack'); mapper.SaveUserKeyMap()");
      EXPECT_TRUE(Bool("return profile.UserKeyMap['Ctrl-Shift-Alt-K'] == 'attack'")) << preset;
      EXPECT_EQ(Text("return mapper.GetKeyMappings().Slash.action"), "show_fps") << preset;
      EXPECT_EQ(
        Text(R"(
        local wrong = {}
        for key, action in profile.UserKeyMap do
          if not faf[key] and key ~= 'Ctrl-Shift-Alt-K' and not modules[preset].debugKeyMap[key] then wrong[action] = key end
        end
        return Told(wrong))"),
        ""
      ) << preset
        << ": a second key was stored" << kHowTo;
    }
    // What the player puts on a place is theirs, and FAF's key goes on.
    Choose("defaultKeyMap.lua");
    Run("mapper.SetUserKeyMapping('Slash', nil, 'attack'); keys = mapper.GetKeyMappings()");
    EXPECT_EQ(Text("return keys.Slash.action .. ' ' .. keys.NumSlash.action"), "attack show_fps");
    EXPECT_EQ(Text("return mapper.GetKeyLookup().show_fps"), "NumSlash");
    // A hotbuild key of theirs takes Shift and Alt for itself, so a place there gives way: here that of the pause.
    Choose("hotbuildKeyMap.lua");
    EXPECT_TRUE(Bool("return mapper.GetKeyMappings()['Alt-P'] ~= nil"));
    Run(R"(
      for action, info in mapper.GetKeyActions() do if info.category == 'hotbuilding' then hotbuild = action end end
      mapper.SetUserKeyMapping('P', nil, hotbuild))");
    EXPECT_TRUE(Bool("return mapper.GenerateHotbuildModifiers()['Alt-P'].action == hotbuild"));
    EXPECT_TRUE(Bool("return mapper.GetKeyMappings()['Alt-P'] == nil"));
  }

  TEST_F(
    LuaSmallKeyboard,
    ASecondKeyGoesWithTheKeyThatItStandsFor
  )
  {
    for (const char* const preset : kPresets) {
      // Whoever gives the second key to clear or change means the one that it stands for.
      Choose(preset);
      EXPECT_EQ(Text("return table.concat(mapper.GetKeysByAction().show_fps, ' ')"), "NumSlash Slash") << preset;
      Run("mapper.ClearUserKeyMapping('Slash'); keys = mapper.GetKeyMappings()");
      EXPECT_TRUE(Bool("return keys.Slash == nil and keys.NumSlash == nil")) << preset;
      EXPECT_FALSE(Bool("return mapper.GetCurrentKeyBinding('show_fps_not_there') ~= false")) << preset;

      Choose(preset);
      Run("mapper.SetUserKeyMapping('Ctrl-Shift-Alt-K', 'Slash', 'show_fps'); keys = mapper.GetKeyMappings()");
      EXPECT_TRUE(Bool("return keys.Slash == nil and keys.NumSlash == nil")) << preset;
      EXPECT_EQ(Text("return keys['Ctrl-Shift-Alt-K'].action"), "show_fps") << preset;
      EXPECT_EQ(Text("return mapper.GetKeyLookup().show_fps"), "Ctrl-Shift-Alt-K") << preset;
    }
  }

  /**
   * What only some profiles and mods have.
   */
  TEST_F(
    LuaSmallKeyboard,
    ItHoldsForUnusualKeysToo
  )
  {
    // Two stored keys for one action: what the player clears or changes is free after it.
    const auto both = [&] {
      Choose("defaultKeyMap.lua");
      Run("mapper.SaveUserKeyMap(); profile.UserKeyMap.Slash = 'show_fps'");
    };
    both();
    Run("mapper.ClearUserKeyMapping('Slash')");
    EXPECT_TRUE(Bool("return mapper.GetKeyMappings().Slash == nil and mapper.GetKeyMappings().NumSlash == nil"));
    both();
    Run("mapper.SetUserKeyMapping('PageUp', 'Slash', 'show_fps')"); // it comes behind NumSlash, whose place is Slash
    EXPECT_TRUE(Bool("return mapper.GetKeyMappings().Slash == nil"));
    EXPECT_EQ(Text("return table.concat(mapper.GetKeysByAction().show_fps, ' ')"), "PageUp Ctrl-LeftBracket");
    // But a key that was another action's goes back to being a second key, and nothing else is lost.
    both();
    Run("profile.UserKeyMap.Slash = 'attack'; mapper.ClearUserKeyMapping('Slash')");
    EXPECT_EQ(
      Text("return mapper.GetKeyMappings().Slash.action .. mapper.GetKeyMappings().NumSlash.action"), "show_fpsshow_fps"
    );
    // The engine reads modifiers in any order and case.
    Choose("defaultKeyMap.lua");
    Run("mapper.SaveUserKeyMap(); profile.UserKeyMap['alt-5'] = 'attack'; profile.UserKeyMap['Alt-Shift-9'] = 'move'");
    EXPECT_TRUE(
      Bool("local keys = mapper.GetKeyMappings(); return keys['Alt-5'] == nil and keys['Shift-Alt-9'] == nil")
    );
    Run("mapper.ClearUserKeyMapping('Shift-Alt-9')");
    EXPECT_TRUE(Bool("return profile.UserKeyMap['Alt-Shift-9'] == nil"));
    // A mod that puts its key into the game's input alone keeps it.
    Choose("defaultKeyMap.lua");
    Give(
      "mod",
      "local base = GetKeyMappings; function GetKeyMappings() local all = base(); all['alt-5'] = { action = 'mod' }; "
      "return all end"
    );
    Run("local modded = Module(faf_mapper, mod, hook); keys = modded.GetKeyMappings()");
    EXPECT_TRUE(Bool("return keys['Alt-5'] == nil and keys['alt-5'].action == 'mod' and keys.F5 ~= nil"));
    // Nothing to clear, an action without a category, and an error on the way: the next change works as before.
    Run(
      "mapper.ClearUserKeyMapping(nil); profile.UserKeyActions = { own = { action = 'own' }, odd = { action = 'odd', "
      "category = true } }; profile.UserKeyMap = { F6 = 'own', F7 = 'odd' }"
    );
    EXPECT_EQ(
      Text("return mapper.GetKeyMappings()['Alt-6'].action .. mapper.GetKeyMappings()['Alt-7'].action"), "ownodd"
    );
    EXPECT_FALSE(Bool("return pcall(mapper.SetUserKeyMapping, 'F8', nil, {})"));
    Run("mapper.ClearUserKeyMapping('Alt-6')");
    EXPECT_TRUE(Bool("return profile.UserKeyMap.F6 == nil"));
  }

  TEST_F(
    LuaSmallKeyboard,
    TheKeyThatIsSetIsShownFirstAndOneThatEveryKeyboardHasIsAmongThem
  )
  {
    for (const char* const preset : kPresets) {
      Choose(preset);
      EXPECT_EQ(
        Text(R"(
        local all, lookup, wrong = mapper.GetKeysByAction(), mapper.GetKeyLookup(), {}
        for key, action in faf do
          local keys, isThere, isReachable = all[action] or {}, false, false
          for _, one in ipairs(keys) do
            isThere = isThere or one == key
            isReachable = isReachable or small.IsPresent(one)
          end
          if not isThere or not isReachable or faf[lookup[action]] ~= action or keys[1] ~= lookup[action] or
            mapper.GetCurrentKeyBinding(action) ~= lookup[action] then
            wrong[action] = table.concat(keys, ' ')
          end
        end
        return Told(wrong))"),
        ""
      ) << preset
        << kHowTo;
    }
  }

  /**
   * F1 was set, and the settings showed Alt+1.
   */
  TEST_F(
    LuaSmallKeyboard,
    TheKeyThatThePlayerSetsIsTheOneThatIsShown
  )
  {
    Names();
    for (const char* const preset : kPresets) {
      Choose(preset);
      EXPECT_EQ(
        Text(R"(
        local wrong = {}
        -- every way to hold the modifiers once: they mean the same in each preset
        for _, with in ipairs(preset == 'defaultKeyMap.lua' and Modifiers() or { '' }) do
          for name in small.Places do
            local key = with .. name
            profile = { UserKeyMapName = preset }
            mapper.SetUserKeyMapping(key, 'NumSlash', 'show_fps')
            local shown = mapper.GetCurrentKeyBinding('show_fps')
            if shown ~= key or mapper.GetKeyMappings()[key].action ~= 'show_fps' then
              table.insert(wrong, key .. ' as ' .. tostring(shown))
            end
          end
        end
        table.sort(wrong)
        return table.concat(wrong, ', '))"),
        ""
      ) << preset;
    }
    // An action with two keys has both in the list, so the one just set is never missing.
    Choose("alternativeKeyMap.lua");
    Run("mapper.SetUserKeyMapping('F1', mapper.GetCurrentKeyBinding('patrol'), 'patrol')");
    EXPECT_TRUE(Bool("return table.getn(mapper.GetKeysByAction().patrol) == 2"));
    EXPECT_TRUE(Bool("return table.find(mapper.GetKeysByAction().patrol, 'F1') ~= nil"));
  }

  /**
   * What each mistake looks like that somebody can make in the tables or in a map.
   */
  TEST_F(
    LuaSmallKeyboard,
    EachMistakeIsTold
  )
  {
    // FAF, or somebody else, puts an action on a key without a place: the test above fails, and the game's log says it.
    Choose("defaultKeyMap.lua");
    Run("modules['defaultKeyMap.lua'].defaultKeyMap.F13 = 'attack_new'; mapper.GetKeyMappings()");
    EXPECT_TRUE(Bool(
      "for _, line in logged do if string.find(line, '\"attack_new\" is only on F13', 1, true) then return true "
      "end end return false"
    ));
    // The place is taken, here by a key for developers: the older action keeps it.
    Run("second, without = small.SecondKeys({ F5 = 'ping' }, { ['Alt-5'] = true })");
    EXPECT_TRUE(Bool("return next(second) == nil and without.ping == 'F5'"));
    // F1 and Alt-F1 meet in one place, as F1's own has Alt. Only one of them can have it, and that is told.
    Run("second, without = small.SecondKeys({ F1 = 'one', ['Alt-F1'] = 'two' })");
    EXPECT_TRUE(Bool("return second['Alt-1'] == 'F1' and without.two == 'Alt-F1'"));
    // One key that every keyboard has is enough.
    Run("second, without = small.SecondKeys({ F5 = 'ping', G = 'ping' })");
    EXPECT_TRUE(Bool("return next(second) == nil and next(without) == nil"));
    // Of several keys the first whose place is free counts.
    Run("second, without = small.SecondKeys({ F2 = 'a', Home = 'a', ['Alt-2'] = 'b' })");
    EXPECT_TRUE(Bool("return second['Alt-RightBracket'] == 'Home' and next(without) == nil"));
  }

  TEST_F(
    LuaSmallKeyboard,
    ThePageHasTheKeysOfTheGame
  )
  {
    EXPECT_EQ(ThePageHasOtherwise(LuaFile(kPage)), "")
      << "\nPlayers look their keys up on docs/playing/KEYBOARD.md." << kHowTo;
  }

  TEST_F(
    LuaSmallKeyboard,
    ThePageHasTheKeysOfTheGame_FindsEachMistake
  )
  {
    const std::string page = LuaFile(kPage);
    const auto with = [&](const std::string& right, const std::string& wrong) {
      std::string text = page;
      const std::size_t at = text.find(right);
      EXPECT_NE(at, std::string::npos) << right;
      return ThePageHasOtherwise(at == std::string::npos ? "" : text.replace(at, right.size(), wrong));
    };
    EXPECT_EQ(with("| F1 | Alt+1 |", "| F1 | Alt+2 |"), "the page has F1 on Alt+2, the game on Alt-1");
    EXPECT_EQ(with("\n| Menu | F10 | Alt+0 |", ""), "the page lacks F10 (toggle_main_menu)");
    EXPECT_EQ(
      with("| Menu | F10 | Alt+0 |", "| Menu | F10, Insert | Alt+0, Alt+`\\` |"), "nothing needs a place for Insert"
    );
    EXPECT_NE(with("\n## The second keys\n", "\n## Something else\n"), "");
    // And the other way round: the game changes, the page does not.
    Run("small.Places.F2 = 'Alt-J'");
    EXPECT_EQ(ThePageHasOtherwise(page), "the page has F2 on Alt+2, the game on Alt-J");
  }
} // namespace

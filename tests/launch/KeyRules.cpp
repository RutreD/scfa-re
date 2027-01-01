// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Engine addition: https://github.com/Draiget/scfa-re/issues/1187
//
// Whatever the engine itself puts on a key works on a small keyboard, too: the commands of the map editor and the keys
// that our Lua adds to a game. FAF's key maps have a test of their own, tests/lua/LuaSmallKeyboardTests.cpp.
// https://github.com/Draiget/scfa-re/blob/master/docs/playing/KEYBOARD.md
#include "Rules.h"

#include <algorithm>
#include <map>
#include <set>

using namespace rules;

namespace
{
  constexpr const char* kEditor = "src/editor/EdApp.cpp";
  constexpr const char* kPage = "docs/playing/KEYBOARD.md";
  constexpr const char* kKeymap = "src/editor/ui/EdKeymap.cpp";
  constexpr const char* kFaf = "tests/lua/faf-keymap/";

  /**
   * Whether a keyboard of 60 % has the last key of `chord` ("Ctrl+Shift+S", "Ctrl-T").
   */
  bool IsPresent(
    const std::string& chord
  )
  {
    static const std::regex present(
      R"((?:(?:Ctrl|Shift|Alt)[+-])*(?:[A-Z0-9]|[-=\[\]\\;',./]|Backspace|Tab|Enter|Space|Esc|Escape|)"
      R"(Minus|Equals|LeftBracket|RightBracket|Backslash|Semicolon|Quote|Comma|Period|Slash))"
    );
    return std::regex_match(chord, present);
  }

  /**
   * `chord` with its modifiers in one order and joined by one sign: "Shift-Ctrl-A" and "Ctrl+Shift+A" are the same.
   */
  std::string Canonical(
    const std::string& chord
  )
  {
    static const std::regex modifier("(Ctrl|Shift|Alt)[+-]");
    std::set<std::string> with;
    for (std::sregex_iterator one(chord.begin(), chord.end(), modifier), end; one != end; ++one) {
      with.insert((*one)[1]);
    }
    std::string text;
    for (const std::string& name : with) {
      text += name + "+";
    }
    return text + std::regex_replace(chord, modifier, "");
  }

  std::vector<std::string> Chords(
    const std::string& keys
  )
  {
    std::vector<std::string> chords;
    for (std::size_t begin = 0; begin < keys.size();) {
      const std::size_t end = std::min(keys.find(", ", begin), keys.size());
      chords.push_back(keys.substr(begin, end - begin));
      begin = end + 2;
    }
    return chords;
  }

  int LineOf(
    const std::string& text,
    const std::ptrdiff_t at
  )
  {
    return 1 + static_cast<int>(std::count(text.begin(), text.begin() + at, '\n'));
  }

  Breaches KeysThatASmallKeyboardLacks(
    const Texts& texts
  )
  {
    // add("play.toggle", "Play", "Play", "F5, Alt+Shift+G", ...)
    static const std::regex command(R"re(\badd\(\s*"([\w.]+)",\s*"[^"]*",\s*"[^"]*",\s*"([^"]*)")re");
    // IN_AddKeyMapTable({[K.ToggleKey] = {...}}), whose key stands in the same file: K.ToggleKey = 'Ctrl-T'
    static const std::regex own(R"re(IN_AddKeyMapTable\(\{\s*\[(?:'([^']+)'|([\w.]+))\])re");
    Breaches breaches;
    const auto missing =
      [&](const std::string& file, const int line, const std::string& name, const std::string& keys) {
      breaches.push_back(
        {file,
         line,
         name + " has its default key only where a small keyboard has none: " + keys,
         "a laptop or a small keyboard has no function row, arrows, Home block or number pad, so nobody there can use "
         "it",
         "Add a second key that every keyboard has; docs/rules/every-default-key-is-on-a-small-keyboard.md"}
      );
    };
    const std::sregex_iterator end;
    for (const auto& [file, text] : texts) {
      if (file != kEditor) {
        if (!text.contains("IN_AddKeyMapTable")) {
          continue; // the search below is slow, and only few files have one
        }
        for (std::sregex_iterator one(text.begin(), text.end(), own); one != end; ++one) {
          std::string key = (*one)[1];
          if (const std::string name = (*one)[2]; !name.empty()) {
            const std::string set = "\n" + name + " = '";
            const std::size_t at = text.find(set);
            key = at == std::string::npos
              ? "no text `" + name + " = '...'`"
              : text.substr(at + set.size(), text.find('\'', at + set.size()) - at - set.size());
          }
          if (!IsPresent(key)) {
            missing(file, LineOf(text, one->position(0)), "a key of the engine's own", key);
          }
        }
        continue;
      }
      std::map<std::string, std::string> taken;
      for (std::sregex_iterator one(text.begin(), text.end(), command); one != end; ++one) {
        const std::string name = (*one)[1];
        const int line = LineOf(text, one->position(0));
        const std::vector<std::string> chords = Chords((*one)[2]);
        if (!chords.empty() && std::ranges::none_of(chords, IsPresent)) {
          missing(file, line, name, (*one)[2]);
        }
        for (const std::string& chord : chords) {
          const auto [other, isNew] = taken.emplace(Canonical(chord), name);
          // Q and E turn what is held, or else the view.
          if (!isNew && !(name.starts_with("view.turn") && other->second.starts_with("object.turn"))) {
            breaches.push_back(
              {file,
               line,
               name + " and " + other->second + " share the default key " + chord,
               "only the first of them runs",
               "Choose a free key for one of them"}
            );
          }
        }
      }
    }
    return breaches;
  }

  /**
   * The page's table of the editor and the editor's commands name the same keys, in both directions.
   */
  Breaches KeysThatThePageHasOtherwise(
    const Texts& texts
  )
  {
    using Pair = std::pair<std::string, std::string>; // the key that a small keyboard lacks, and the one that it has
    std::map<Pair, std::string> code;
    static const std::regex command(R"re(\badd\(\s*"([\w.]+)",\s*"[^"]*",\s*"[^"]*",\s*"([^"]*)")re");
    const std::string& editor = texts.at(kEditor);
    for (std::sregex_iterator one(editor.begin(), editor.end(), command), end; one != end; ++one) {
      const std::vector<std::string> chords = Chords((*one)[2]);
      const auto here = std::ranges::find_if(chords, IsPresent);
      for (const std::string& chord : chords) {
        if (here != chords.end() && !IsPresent(chord)) {
          code.emplace(Pair{chord, *here}, (*one)[1]);
        }
      }
    }

    std::map<Pair, int> page;
    const std::string& text = texts.at(kPage);
    const std::size_t begin = std::min(text.find("\n## The editor\n"), text.size());
    const std::string part = text.substr(begin, text.find("\n## ", begin + 1) - begin);
    static const std::regex row(R"re(\n\| [^|\n]+ \| ([^|\n]+) \| ([^|\n]+) \|(?=\n))re");
    for (std::sregex_iterator one(part.begin(), part.end(), row), end; one != end; ++one) {
      const auto keys = [&](const int cell) {
        std::string plain = (*one)[cell];
        std::erase(plain, '`');
        return Chords(plain);
      };
      const std::vector<std::string> first = keys(1);
      const std::vector<std::string> second = keys(2);
      for (std::size_t i = 0; i < std::min(first.size(), second.size()); ++i) {
        if (first[i] != "First key") {
          page.emplace(
            Pair{first[i], second[i]}, LineOf(text, static_cast<std::ptrdiff_t>(begin) + one->position(0) + 1)
          );
        }
      }
    }

    Breaches breaches;
    const auto say = [&](const int line, const std::string& what) {
      breaches.push_back(
        {kPage,
         line,
         what,
         "players look their keys up on this page",
         "Change the page and src/editor/EdApp.cpp together "
         "(docs/rules/every-default-key-is-on-a-small-keyboard.md)"}
      );
    };
    for (const auto& [keys, name] : code) {
      if (!page.contains(keys)) {
        say(1, "the page does not say that " + name + " is on " + keys.first + " and " + keys.second);
      }
    }
    for (const auto& [keys, line] : page) {
      if (!code.contains(keys)) {
        say(line, "no command of the editor is on " + keys.first + " and " + keys.second);
      }
    }
    return breaches;
  }

  /**
   * What runs over a play (RunsOverGame) takes no chord that the game has: FAF's key maps, and Enter for the chat.
   */
  Breaches EditorKeysThatTheGameHas(
    const Texts& texts
  )
  {
    std::set<std::string> game;
    static const std::regex bound(R"re(\['([^'\n]+)'\] *= *')re");
    for (const auto& [file, text] : texts) {
      if (file.starts_with(kFaf) && file.ends_with("KeyMap.lua")) {
        for (std::sregex_iterator one(text.begin(), text.end(), bound), end; one != end; ++one) {
          game.insert(Canonical((*one)[1]));
        }
      }
    }
    Breaches breaches;
    const auto say = [&](const int line, const std::string& what, const std::string& cure) {
      breaches.push_back({kEditor, line, what, "while a play has the keyboard, the game would lose that key", cure});
    };
    const std::string& keymap = texts.at(kKeymap);
    const std::size_t begin = std::min(keymap.find("bool RunsOverGame("), keymap.size());
    const std::string over = keymap.substr(begin, keymap.find("\n  }", begin) - begin);
    static const std::regex id(R"re(commandId == "([\w.]+)")re");
    static const std::regex command(R"re(\badd\(\s*"([\w.]+)",\s*"[^"]*",\s*"[^"]*",\s*"([^"]*)")re");
    const std::string& editor = texts.at(kEditor);
    int count = 0;
    for (std::sregex_iterator which(over.begin(), over.end(), id), end; which != end; ++which) {
      for (std::sregex_iterator one(editor.begin(), editor.end(), command); one != end; ++one) {
        if ((*one)[1] != (*which)[1]) {
          continue;
        }
        ++count;
        for (const std::string& chord : Chords((*one)[2])) {
          const bool is_function = std::regex_match(chord, std::regex("F[0-9]+")); // the editor's own, as F5 always was
          if (!is_function && (game.contains(Canonical(chord)) || chord.ends_with("Enter"))) {
            say(
              LineOf(editor, one->position(0)),
              (*one)[1].str() + " takes " + chord + " from the game",
              "Choose a free one"
            );
          }
        }
      }
    }
    if (count == 0 || game.empty()) {
      say(1, "no command that runs over a play is found, or no key of the game", "Correct the rule");
    }
    return breaches;
  }

  const Texts& Sources()
  {
    static const Texts texts = [] {
      Texts all;
      Read(all, kEditor);
      Read(all, kPage);
      Read(all, kKeymap);
      Read(all, "tests/lua/faf-keymap", std::regex(R"(.*\.lua)"));
      Read(all, "data/scfa", std::regex(R"(.*\.lua)"));
      return all;
    }();
    return texts;
  }

  TEST(
    KeyRules,
    EveryDefaultKeyIsOnASmallKeyboard
  )
  {
    const Breaches breaches = KeysThatASmallKeyboardLacks(Sources());
    EXPECT_TRUE(breaches.empty()) << Tell(breaches);
  }

  TEST(
    KeyRules,
    EveryDefaultKeyIsOnASmallKeyboard_FindsEachMistake
  )
  {
    const std::string lua = "data/scfa/modules/lua/ui/game/replay_timeline.lua";
    const std::string lacks = "only where a small keyboard has none";
    // The rule sees the commands at all: the editor has dozens of them.
    const std::string& editor = Sources().at(kEditor);
    EXPECT_TRUE(editor.contains("\"F5, Alt+Shift+G\""));
    for (const auto& [right, wrong] : std::map<std::string, std::string>{
           {"\"F5, Alt+Shift+G\"", "\"F5\""},
           {"\"Delete, Ctrl+Backspace\"", "\"Delete, Insert\""},
           {"\"Home, Shift+F\"", "\"Home, NumPlus\""}
         }) {
      std::string text = editor;
      const std::size_t at = text.find(right);
      ASSERT_NE(at, std::string::npos) << right;
      text.replace(at, right.size(), wrong);
      ExpectFound(KeysThatASmallKeyboardLacks, {{kEditor, text}}, kEditor, lacks);
    }
    ExpectFound(
      KeysThatASmallKeyboardLacks,
      {{kEditor, R"(add("a", "A", "X", "Ctrl+Shift+Q", f); add("b", "B", "X", "Shift+Ctrl+Q", f);)"}},
      kEditor,
      "share the default key"
    );
    std::string bar = Sources().at(lua);
    const std::string key = "K.ToggleKey = 'Ctrl-T'";
    ASSERT_NE(bar.find(key), std::string::npos);
    bar.replace(bar.find(key), key.size(), "K.ToggleKey = 'Ctrl-F2'");
    ExpectFound(KeysThatASmallKeyboardLacks, {{lua, bar}}, lua, lacks);
    ExpectFound(KeysThatASmallKeyboardLacks, {{lua, "IN_AddKeyMapTable({['NumStar'] = {}})"}}, lua, lacks);
    ExpectFound(KeysThatASmallKeyboardLacks, {{lua, "IN_AddKeyMapTable({[NewKey] = {}})"}}, lua, lacks);
  }

  TEST(
    KeyRules,
    TheEditorTakesNoKeyFromTheGame
  )
  {
    const Breaches breaches = EditorKeysThatTheGameHas(Sources());
    EXPECT_TRUE(breaches.empty()) << Tell(breaches);
  }

  TEST(
    KeyRules,
    TheEditorTakesNoKeyFromTheGame_FindsEachMistake
  )
  {
    const auto finds =
      [](const char* const file, const std::string& right, const std::string& wrong, const char* what) {
      Texts texts = Sources();
      std::string& text = texts[file];
      const std::size_t at = text.find(right);
      ASSERT_NE(at, std::string::npos) << right;
      text.replace(at, right.size(), wrong);
      ExpectFound(EditorKeysThatTheGameHas, texts, kEditor, what);
    };
    finds(kEditor, "\"F5, Alt+Shift+G\"", "\"F5, Ctrl+Enter\"", "play.toggle takes Ctrl+Enter from the game");
    finds(kEditor, "\"F6, Alt+Shift+V\"", "\"F6, Alt+Shift+W\"", "play.editorview takes Alt+Shift+W from the game");
    finds(kKeymap, "bool RunsOverGame(", "bool RunsOver(", "no command that runs over a play is found");
  }

  TEST(
    KeyRules,
    ThePageHasTheEditorsKeys
  )
  {
    const Breaches breaches = KeysThatThePageHasOtherwise(Sources());
    EXPECT_TRUE(breaches.empty()) << Tell(breaches);
  }

  TEST(
    KeyRules,
    ThePageHasTheEditorsKeys_FindsEachMistake
  )
  {
    const auto finds =
      [](const char* const file, const std::string& right, const std::string& wrong, const char* what) {
      Texts texts = Sources();
      std::string& text = texts[file];
      const std::size_t at = text.find(right);
      ASSERT_NE(at, std::string::npos) << right;
      text.replace(at, right.size(), wrong);
      ExpectFound(KeysThatThePageHasOtherwise, texts, kPage, what);
    };
    finds(kEditor, "\"F5, Alt+Shift+G\"", "\"F5, Ctrl+P\"", "does not say that play.toggle is on F5 and Ctrl+P");
    finds(kEditor, "\"F5, Alt+Shift+G\"", "\"Alt+Shift+G\"", "no command of the editor is on F5 and Alt+Shift+G");
    finds(kPage, "| F5 | Alt+Shift+G |", "| F5 | Ctrl+E |", "no command of the editor is on F5 and Ctrl+E");
    finds(kPage, "\n| Help | F1 | Shift+`/` |", "", "does not say that help.open is on F1 and Shift+/");
    finds(kPage, "\n## The editor\n", "\n## Something else\n", "does not say that");
  }
} // namespace

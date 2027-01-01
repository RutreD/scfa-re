// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The launcher's own text in the player's language (data/scfa/modules/lua/ui/launcher/lang.lua, issue #791): a text
// shows in the game's language or else in English, counts take the language's plural forms, capitals cover Cyrillic
// and accented letters, and every text our Lua gives a lookup, every default of a <LOC scfa_...> string and every
// sentence the engine hands to the interface has its translations with the same format specifiers. The options' own
// names and choices are in LuaOptionNamesTests.cpp.

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <regex>
#include <set>
#include <string>
#include <vector>
#include <gtest/gtest.h>

#include "LuaTestSupport.h"

namespace
{
  namespace fs = std::filesystem;

  std::string ReadFile(
    const fs::path& path
  )
  {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
  }

  /**
   * One text given to a lookup, with where it stands.
   */
  struct Use
  {
    std::string text;
    std::string where;
    bool clicks = false; // given to Theme.Clicks: its tap spelling is looked up on a touch screen
    bool plural = false; // given as N's `other` key
  };

  /**
   * Reads the Lua source of one file for the calls T(...), ScfaT(...), Mark(...), Clicks(...), LangTip(title, text) and
   * N(count, one, other), and for "<LOC scfa_...>text" strings, whose text is looked up when the game has none: their
   * literal texts (pieces joined by `..`), skipping comments. A first argument that starts as a literal and goes on
   * as something else is reported, as its text can't be in any table.
   */
  class Scanner
  {
  public:
    Scanner(
      const std::string& source,
      std::string file
    )
      : mSource(source)
      , mFile(std::move(file))
    {}

    void Run(
      std::vector<Use>& uses,
      std::vector<std::string>& problems
    )
    {
      while (mAt < mSource.size()) {
        const char c = mSource[mAt];
        if (StartsWith("--")) {
          SkipComment();
        } else if (c == '\'' || c == '"' || StartsWith("[[")) {
          LocString(uses);
        } else if (IsName(c) && (mAt == 0 || !IsName(mSource[mAt - 1]))) {
          const std::size_t start = mAt;
          while (mAt < mSource.size() && IsName(mSource[mAt])) {
            ++mAt;
          }
          const std::string name = mSource.substr(start, mAt - start);
          if (
            name == "T" || name == "ScfaT" || name == "Mark" || name == "Clicks" || name == "N" || name == "LangTip"
          ) {
            Call(name, uses, problems);
          }
        } else {
          ++mAt;
        }
      }
    }

  private:
    static bool IsName(
      const char c
    )
    {
      return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
    }

    bool StartsWith(
      const char* text
    ) const
    {
      return mSource.compare(mAt, std::char_traits<char>::length(text), text) == 0;
    }

    int Line() const
    {
      int line = 1;
      for (std::size_t i = 0; i < mAt && i < mSource.size(); ++i) {
        line += mSource[i] == '\n' ? 1 : 0;
      }
      return line;
    }

    void SkipSpace()
    {
      while (mAt < mSource.size()) {
        if (mSource[mAt] == ' ' || mSource[mAt] == '\t' || mSource[mAt] == '\r' || mSource[mAt] == '\n') {
          ++mAt;
        } else if (StartsWith("--")) {
          SkipComment();
        } else {
          return;
        }
      }
    }

    void SkipComment()
    {
      mAt += 2;
      if (StartsWith("[[")) {
        const std::size_t end = mSource.find("]]", mAt);
        mAt = end == std::string::npos ? mSource.size() : end + 2;
        return;
      }
      while (mAt < mSource.size() && mSource[mAt] != '\n') {
        ++mAt;
      }
    }

    /**
     * The string literal at mAt, its escapes read; mAt past it.
     */
    std::string ReadString()
    {
      std::string text;
      if (StartsWith("[[")) {
        const std::size_t end = mSource.find("]]", mAt + 2);
        text = mSource.substr(mAt + 2, end - mAt - 2);
        mAt = end + 2;
        return text;
      }
      const char quote = mSource[mAt++];
      while (mAt < mSource.size() && mSource[mAt] != quote) {
        char c = mSource[mAt++];
        if (c == '\\' && mAt < mSource.size()) {
          const char e = mSource[mAt++];
          c = e == 'n' ? '\n' : e == 't' ? '\t' : e;
        }
        text += c;
      }
      ++mAt;
      return text;
    }

    bool AtString() const
    {
      return mAt < mSource.size() && (mSource[mAt] == '\'' || mSource[mAt] == '"' || StartsWith("[["));
    }

    /**
     * The string at mAt, with the pieces joined to it: a use when it is a <LOC scfa_...> string with a text.
     */
    void LocString(
      std::vector<Use>& uses
    )
    {
      const std::string where = mFile + ":" + std::to_string(Line());
      std::string text = ReadString();
      if (!text.starts_with("<LOC scfa_")) {
        return;
      }
      for (;;) {
        const std::size_t end = mAt;
        SkipSpace();
        if (StartsWith("..")) {
          mAt += 2;
          SkipSpace();
          if (AtString()) {
            text += ReadString();
            continue;
          }
        }
        mAt = end;
        break;
      }
      const std::size_t close = text.find('>');
      if (close != std::string::npos && close + 1 < text.size()) {
        uses.push_back({text.substr(close + 1), where});
      }
    }

    /**
     * Literal pieces joined by `..`, ending at `,` or `)`; nothing when the argument isn't a literal.
     */
    std::optional<std::string> Literal(
      std::vector<std::string>& problems,
      const std::string& call
    )
    {
      SkipSpace();
      if (!AtString()) {
        return std::nullopt;
      }
      std::string text = ReadString();
      for (;;) {
        SkipSpace();
        if (StartsWith("..")) {
          mAt += 2;
          SkipSpace();
          if (!AtString()) {
            problems.push_back(
              mFile + ":" + std::to_string(Line()) + ": " + call + "('" + text +
              "' .. ...) joins a text with a value: give the value as an argument"
            );
            return std::nullopt;
          }
          text += ReadString();
          continue;
        }
        if (mAt < mSource.size() && (mSource[mAt] == ',' || mSource[mAt] == ')')) {
          return text;
        }
        problems.push_back(
          mFile + ":" + std::to_string(Line()) + ": " + call + "('" + text + "' ...) goes on past its text"
        );
        return std::nullopt;
      }
    }

    /**
     * Skips one argument (to its `,` or the call's `)`), strings and nested brackets included.
     */
    void SkipArgument()
    {
      int depth = 0;
      while (mAt < mSource.size()) {
        const char c = mSource[mAt];
        if (StartsWith("--")) {
          SkipComment();
        } else if (c == '\'' || c == '"' || StartsWith("[[")) {
          (void)ReadString();
        } else if (c == '(' || c == '{' || c == '[') {
          ++depth;
          ++mAt;
        } else if (c == ')' || c == '}' || c == ']') {
          if (depth == 0) {
            return;
          }
          --depth;
          ++mAt;
        } else if (c == ',' && depth == 0) {
          return;
        } else {
          ++mAt;
        }
      }
    }

    void Call(
      const std::string& name,
      std::vector<Use>& uses,
      std::vector<std::string>& problems
    )
    {
      SkipSpace();
      if (mAt >= mSource.size() || mSource[mAt] != '(') {
        return;
      }
      ++mAt;
      const std::string where = mFile + ":" + std::to_string(Line());
      if (name == "N") {
        SkipArgument();
        if (mAt >= mSource.size() || mSource[mAt] != ',') {
          return;
        }
        ++mAt;
        const auto one = Literal(problems, name);
        if (!one || mSource[mAt] != ',') {
          return;
        }
        ++mAt;
        const auto other = Literal(problems, name);
        if (other) {
          uses.push_back({"\x01" + *one, where, false, false});
          uses.push_back({*other, where, false, true});
        }
        return;
      }
      const auto text = Literal(problems, name);
      if (text) {
        uses.push_back({*text, where, name == "Clicks"});
      }
      if (text && name == "LangTip" && mAt < mSource.size() && mSource[mAt] == ',') {
        ++mAt;
        if (const auto body = Literal(problems, name)) {
          uses.push_back({*body, where});
        }
      }
    }

    const std::string& mSource;
    std::string mFile;
    std::size_t mAt = 0;
  };

  /**
   * The % specifiers of a format, in order ("%d", "%s", "%.1f"); "%%" is none.
   */
  std::vector<std::string> Specifiers(
    const std::string& text
  )
  {
    std::vector<std::string> found;
    for (std::size_t i = 0; i < text.size(); ++i) {
      if (text[i] != '%') {
        continue;
      }
      if (i + 1 < text.size() && text[i + 1] == '%') {
        ++i;
        continue;
      }
      std::size_t end = i + 1;
      while (end < text.size() && std::string("-+#0123456789.").find(text[end]) != std::string::npos) {
        ++end;
      }
      // Without a letter it is a percent sign: "up to 100% more".
      if (end < text.size() && std::isalpha(static_cast<unsigned char>(text[end])) != 0) {
        found.push_back(text.substr(i, end - i + 1));
      }
      i = end;
    }
    return found;
  }

  /**
   * `text` with Theme.Clicks's touch spelling: click becomes tap.
   */
  std::string Taps(
    std::string text
  )
  {
    for (const auto& [from, to] : {std::pair<std::string, std::string>{"click", "tap"}, {"Click", "Tap"}}) {
      for (std::size_t at = text.find(from); at != std::string::npos; at = text.find(from, at + to.size())) {
        text.replace(at, from.size(), to);
      }
    }
    return text;
  }

  /**
   * The engine's source folder.
   */
  fs::path SourceDir()
  {
    return fs::path(SCFA_HOOK_LUA_DIR).parent_path().parent_path().parent_path() / "src";
  }

  /**
   * The string literals of a C++ source, those that follow each other joined.
   */
  std::vector<std::string> Literals(
    const std::string& source
  )
  {
    static const std::regex joint(R"x("\s*\n\s*")x");
    // A run of plain characters is one step: Windows' library recurses for each, and long texts end its stack.
    static const std::regex literal(R"x("([^"\\\n]*(?:\\.[^"\\\n]*)*)")x");
    const std::string joined = std::regex_replace(source, joint, "");
    std::vector<std::string> found;
    for (auto it = std::sregex_iterator(joined.begin(), joined.end(), literal); it != std::sregex_iterator(); ++it) {
      found.push_back((*it)[1].str());
    }
    return found;
  }

  struct LangSpec
  {
    const char* code;
    int pluralForms; // 0 for single-string languages (cn, tw, ko)
  };

  constexpr LangSpec kLanguages[] = {
    {"ru", 3},
    {"de", 2},
    {"fr", 2},
    {"es", 2},
    {"it", 2},
    {"pl", 3},
    {"cz", 3},
    {"cn", 0},
    {"tw", 0},
    {"ko", 0},
  };

  class LuaLauncherLang : public scfa_lua_tests::LuaFixture
  {
  protected:
    void SetUp() override
    {
      const fs::path dir(SCFA_LAUNCHER_LUA_DIR);
      const std::string lang = ReadFile(dir / "lang.lua");
      ASSERT_FALSE(lang.empty());
      Run("langModules = {} imports = {}");
      for (const LangSpec& spec : kLanguages) {
        const std::string source = ReadFile(dir / "lang" / (std::string(spec.code) + ".lua"));
        ASSERT_FALSE(source.empty()) << spec.code;
        state.GetGlobals().SetString("langSource", source.c_str());
        state.GetGlobals().SetString("langCode", spec.code);
        Run(
          "do local m = {} setmetatable(m, { __index = _G }) "
          "local chunk = assert(loadstring(langSource, langCode .. '.lua')) "
          "setfenv(chunk, m) chunk() "
          "langModules['/scfa/modules/lua/ui/launcher/lang/' .. langCode .. '.lua'] = m end"
        );
      }
      Run(
        "function import(path) table.insert(imports, path) "
        "  local m = langModules[path] "
        "  if m then return m end "
        "  error('unexpected import ' .. path) end"
      );
      Run(lang);
    }
  };

  TEST_F(
    LuaLauncherLang,
    TextsShowInTheGameLanguageElseEnglish
  )
  {
    Run("__language = nil");
    EXPECT_EQ(Str("return Language()"), "us");
    EXPECT_EQ(Str("return T('Start sharing')"), "Start sharing");
    Run("__language = 'RU'");
    EXPECT_EQ(Str("return Language()"), "ru");
    EXPECT_EQ(Str("return T('Start sharing')"), "Начать раздачу");
    EXPECT_EQ(Str("return T('A text no table has')"), "A text no table has");
    EXPECT_EQ(Str("return T('Use %s', 'Hotbuild')"), "Выбрать «Hotbuild»");
    // A language with no table: English, and its table isn't looked for again.
    Run("__language = 'xx'");
    EXPECT_EQ(Str("return T('Use %s', 'Hotbuild')"), "Use Hotbuild");
    EXPECT_EQ(Num("return table.getn(imports)"), 1.0);
    EXPECT_EQ(Str("return Mark('Hotbuild')"), "Hotbuild");
    // Additional translated languages resolve properly.
    Run("__language = 'de'");
    EXPECT_NE(Str("return T('Options')"), "Options");
    Run("__language = 'cn'");
    EXPECT_NE(Str("return T('Options')"), "Options");
    Run("__language = 'ko'");
    EXPECT_NE(Str("return T('Options')"), "Options");
  }

  TEST_F(
    LuaLauncherLang,
    CountsTakeTheLanguagesPluralForms
  )
  {
    Run("__language = 'us'");
    EXPECT_EQ(Str("return N(1, '%d file, %s', '%d files, %s', '2 MB')"), "1 file, 2 MB");
    EXPECT_EQ(Str("return N(3, '%d file, %s', '%d files, %s', '2 MB')"), "3 files, 2 MB");
    Run("__language = 'ru'");
    const std::pair<int, const char*> forms[] = {
      {1, "1 файл"},
      {2, "2 файла"},
      {4, "4 файла"},
      {5, "5 файлов"},
      {11, "11 файлов"},
      {12, "12 файлов"},
      {14, "14 файлов"},
      {21, "21 файл"},
      {22, "22 файла"},
      {25, "25 файлов"},
      {0, "0 файлов"},
      {111, "111 файлов"},
      {101, "101 файл"},
    };
    for (const auto& [count, text] : forms) {
      EXPECT_EQ(
        Str("return N(" + std::to_string(count) + ", '%d file, %s', '%d files, %s', 'x')"), std::string(text) + ", x"
      ) << count;
    }
  }

  TEST_F(
    LuaLauncherLang,
    CapitalsCoverCyrillicAndAccentedLetters
  )
  {
    EXPECT_EQ(Str("return Upper('start sharing')"), "START SHARING");
    EXPECT_EQ(Str("return Upper('начать раздачу: ёж, щи, ячейка')"), "НАЧАТЬ РАЗДАЧУ: ЁЖ, ЩИ, ЯЧЕЙКА");
    EXPECT_EQ(Str("return Upper('абвгдежзийклмнопрстуфхцчшщъыьэюя')"), "АБВГДЕЖЗИЙКЛМНОПРСТУФХЦЧШЩЪЫЬЭЮЯ");
    EXPECT_EQ(Str("return Upper('ПРЕСЕТ уже')"), "ПРЕСЕТ УЖЕ");
    EXPECT_EQ(Str("return Upper('été, über, ÷ ÿ')"), "ÉTÉ, ÜBER, ÷ ÿ");
    EXPECT_EQ(Str("return Upper('ą ć ę ł ń ó ś ź ż')"), "Ą Ć Ę Ł Ń Ó Ś Ź Ż");
    EXPECT_EQ(Str("return Upper('č ď ě ň ř š ť ů ž')"), "Č Ď Ě Ň Ř Š Ť Ů Ž");
    EXPECT_EQ(Num("return table.getn(Characters('Привет, é!'))"), 10.0);
    EXPECT_EQ(Str("return table.concat(Characters('Шаг'), ' ')"), "Ш а г");
  }

  TEST_F(
    LuaLauncherLang,
    EveryLauncherTextHasItsTranslations
  )
  {
    // The launcher's folder and its siblings under data/scfa/modules/lua/ui, and what is added to FAF's files.
    const fs::path ui = fs::path(SCFA_LAUNCHER_LUA_DIR).parent_path();
    std::vector<Use> uses;
    std::vector<std::string> problems;
    std::size_t files = 0;
    for (const fs::path& root : {ui, fs::path(SCFA_HOOK_LUA_DIR)}) {
      for (const auto& entry : fs::recursive_directory_iterator(root)) {
        if (
          !entry.is_regular_file() || entry.path().extension() != ".lua" ||
          entry.path().parent_path().filename() == "lang"
        ) {
          continue;
        }
        ++files;
        const std::string source = ReadFile(entry.path());
        Scanner(source, fs::relative(entry.path(), root).generic_string()).Run(uses, problems);
      }
    }
    EXPECT_GT(files, 30u);
    EXPECT_GT(uses.size(), 100u);
    for (const auto& problem : problems) {
      ADD_FAILURE() << problem;
    }

    for (const LangSpec& spec : kLanguages) {
      const std::string modExpr =
        std::string("langModules['/scfa/modules/lua/ui/launcher/lang/") + spec.code + ".lua']";
      Run("keys = {} for key in " + modExpr + ".Strings do table.insert(keys, key) end");
      std::map<std::string, std::vector<std::string>> table;
      const int count = static_cast<int>(Num("return table.getn(keys)"));
      for (int i = 1; i <= count; ++i) {
        const std::string index = std::to_string(i);
        const std::string key = Str("return keys[" + index + "]");
        std::vector<std::string>& forms = table[key];
        if (Bool("return type(" + modExpr + ".Strings[keys[" + index + "]]) == 'table'")) {
          EXPECT_EQ(
            Num("return table.getn(" + modExpr + ".Strings[keys[" + index + "]])"),
            static_cast<double>(spec.pluralForms)
          ) << spec.code
            << ": " << key;
          const int formCount =
            static_cast<int>(Num("return table.getn(" + modExpr + ".Strings[keys[" + index + "]])"));
          for (int form = 1; form <= formCount; ++form) {
            forms.push_back(
              Str("return " + modExpr + ".Strings[keys[" + index + "]][" + std::to_string(form) + "] or ''")
            );
          }
        } else {
          forms.push_back(Str("return " + modExpr + ".Strings[keys[" + index + "]]"));
        }
      }

      std::set<std::string> checked;
      for (const auto& use : uses) {
        if (use.text.starts_with("\x01")) {
          continue; // N's singular, which the plural's forms cover
        }
        std::vector<std::string> spellings{use.text};
        if (use.clicks && Taps(use.text) != use.text) {
          spellings.push_back(Taps(use.text));
        }
        for (const auto& text : spellings) {
          const auto found = table.find(text);
          if (found == table.end()) {
            if (checked.insert(text).second) {
              ADD_FAILURE() << spec.code << " " << use.where << ": no translation for \"" << text << "\"";
            }
            continue;
          }
          if (use.plural && spec.pluralForms > 0) {
            EXPECT_EQ(found->second.size(), static_cast<std::size_t>(spec.pluralForms))
              << spec.code << " " << use.where << ": N() key \"" << text << "\" must be a table of " << spec.pluralForms
              << " forms";
          }
          if (!checked.insert(text).second) {
            continue;
          }
          for (const auto& form : found->second) {
            EXPECT_EQ(Specifiers(form), Specifiers(text))
              << spec.code << " " << use.where << ": \"" << text << "\" -> \"" << form << "\"";
          }
        }
      }
    }
  }

  /**
   * What the launcher's functions answer with in OnlineLauncher.cpp, "x" for every part that isn't written there.
   */
  std::vector<std::string> LauncherReasons(
    const std::string& source
  )
  {
    static const std::regex joint(R"x("\s*\n\s*")x");
    static const std::regex wrapped(R"x(std::string\(\s*("[^"\\\n]*(?:\\.[^"\\\n]*)*")\s*\))x"); // as in Literals
    static const std::regex start(
      R"x((\bunexpected\(|\b(?:AbortMatch|MapNotHad|Fail)\(\s*s,|\bfail\(|\b(?:why|partyNote|matchMessage) =|\breturn|\?|:)\s*(?="))x"
    );
    const std::string text = std::regex_replace(std::regex_replace(source, joint, ""), wrapped, "$1");
    std::vector<std::string> found;
    for (auto it = std::sregex_iterator(text.begin(), text.end(), start); it != std::sregex_iterator(); ++it) {
      std::string said;
      int depth = 0;
      bool part = false; // inside something that isn't written there
      for (std::size_t at = static_cast<std::size_t>(it->position() + it->length()); at < text.size(); ++at) {
        const char c = text[at];
        if (c == '"') {
          const std::size_t from = at + 1;
          for (at = from; at < text.size() && text[at] != '"'; ++at) {
            at += text[at] == '\\' ? 1 : 0;
          }
          said += depth == 0 ? text.substr(from, at - from) : "";
          part = depth != 0 && part;
        } else if (depth == 0 && (c == ')' || c == ';' || c == ',' || c == '?' || (c == ':' && text[at + 1] == ' '))) {
          break;
        } else if (c != '+' && std::isspace(static_cast<unsigned char>(c)) == 0) {
          depth += c == '(' ? 1 : c == ')' ? -1 : 0;
          said += part ? "" : "x";
          part = true;
        }
      }
      // After these three also stands what only the log gets; a whole sentence is for the player.
      const std::string by = (*it)[1].str();
      const bool sentence = !said.empty() && said[0] >= 'A' && said[0] <= 'Z' && said.ends_with(".");
      if (said.find(' ') != std::string::npos && (sentence || (by != "return" && by != "?" && by != ":"))) {
        found.push_back(said);
      }
    }
    return found;
  }

  TEST_F(
    LuaLauncherLang,
    TheEnginesOwnSentencesShowInTheGameLanguage
  )
  {
    const std::string module = ReadFile(fs::path(SCFA_LAUNCHER_LUA_DIR) / "enginetext.lua");
    Run("langModules['/scfa/modules/lua/ui/launcher/lang.lua'] = { T = T, Mark = Mark } __language = 'de'");
    Run(module);
    EXPECT_EQ(Str("return Say('Game saved.')"), "Spiel gespeichert.");
    EXPECT_EQ(Str("return Say('100%s asks to save the game.')"), "100%s möchte das Spiel speichern.");
    EXPECT_EQ(Str("return Say('No save: Too many players.')"), "Nicht gespeichert: Zu viele Spieler.");
    EXPECT_EQ(Str("return Say('disk full')"), "disk full");
    EXPECT_EQ(Str("return Say('')"), "");
    EXPECT_TRUE(Bool("return Say(nil) == nil"));
    EXPECT_EQ(
      Str("return Say('Every PC simulates this game: every PC is fast enough.')"),
      "Jeder PC simuliert dieses Spiel: jeder PC ist schnell genug."
    );
    EXPECT_EQ(
      Str("return Say('Simulating: Ann, 100%s. Carried: Bob by Ann, Cid by 100%s.')"),
      "Es simulieren: Ann, 100%s. Getragen: Bob (von Ann), Cid (von 100%s)."
    );
    EXPECT_EQ(
      Str("return Say(\"Simulating: Ann. Carried: Bob by Ann. The PCs reach each other over the lobby's links.\")"),
      "Es simulieren: Ann. Getragen: Bob (von Ann). Die PCs erreichen einander über die Verbindungen der Lobby."
    );
    EXPECT_EQ(
      Str("return Say('This game has no link to Ann, which simulates for it.')"),
      "Dieses Spiel hat keine Verbindung zu Ann (simuliert für dieses Spiel)."
    );
    EXPECT_EQ(
      Str(
        "return Say(\"Instant assist is on, and these players' games don't have it (turn it off to play with them): "
        "Ann\")"
      ),
      "Sofort-Unterstützung ist aktiv, und diese Spieler haben es nicht in ihrer Version (deaktivieren Sie es, um mit "
      "ihnen zu spielen): Ann"
    );

    EXPECT_EQ(
      Str("return Say('Downloading the map the_100%_map: 45 % (1.2 MB of 3.4 MB); waiting: 10 s')"),
      "Karte the_100%_map wird heruntergeladen: 45 % (1.2 MB von 3.4 MB); Wartezeit: 10 s"
    );
    EXPECT_EQ(
      Str("return Say(\"The map /maps/a.v0001/a_scenario.lua isn't on this computer, or can't be read.\")"),
      "Die Karte /maps/a.v0001/a_scenario.lua ist nicht auf diesem Computer oder kann nicht gelesen werden."
    );
    EXPECT_EQ(Str("return Say(\"can't use C:/a: b: denied\")"), "C:/a: b kann nicht verwendet werden: denied");
    EXPECT_EQ(
      Str("return Say(\"FAF's API answered HTTP 500: a server's words\")"),
      "Die FAF-API hat mit HTTP 500: a server's words geantwortet"
    );
    EXPECT_EQ(Str("return Say('This game is full.')"), "Dieses Spiel ist voll.");
    EXPECT_EQ(
      Str("return Say('no host of region eu takes games now')"), "kein Server der Region eu nimmt zurzeit Spiele an"
    );
    EXPECT_EQ(
      Str("return Say(\"the master server answered 502 with text that isn't JSON\")"),
      "der Hauptserver hat mit 502 geantwortet, aber nicht mit JSON"
    );
    EXPECT_EQ(Str("return Say('the master server answered 502')"), "der Hauptserver hat mit 502 geantwortet");
    EXPECT_EQ(
      Str(
        "return Say(\"the map didn't download: the server answered HTTP 503 (gave up after 5 tries; what came is "
        "kept)\")"
      ),
      "die Karte wurde nicht heruntergeladen: der Server hat mit HTTP 503 geantwortet (nach 5 Versuchen aufgegeben; "
      "das "
      "Geladene bleibt erhalten)"
    );
    EXPECT_EQ(
      Str("return Say(\"units.nx2: can't write the download beside its file\")"),
      "units.nx2: der Download kann nicht gespeichert werden"
    );
    // Another player's game may send any text as a reason: one that repeats itself isn't followed to its end.
    EXPECT_TRUE(Bool("local text = string.rep('No save: ', 20000) .. 'x' return Say(text) == text"));
    EXPECT_EQ(Str("return Say('downloading a.nx2 (2 of 9)')"), "a.nx2 wird heruntergeladen (2 von 9)");

    // Every sentence of the engine's files that ends as one is known, and every known one is still in them.
    std::string sources;
    for (const char* file :
         {"moho/net/SessionSave.cpp",
          "server/ServerSaveVote.h",
          "moho/net/CarryChoice.cpp",
          "moho/net/CarryPlan.cpp",
          "moho/net/MatchLobbyCarry.cpp",
          "moho/net/MatchLobby.cpp",
          "moho/net/LaunchInfoBuilder.cpp",
          "moho/app/SimulateStart.cpp",
          "moho/app/ServerRoomUi.cpp",
          "moho/app/OnlineLauncher.cpp",
          "online/SimulatingProgram.cpp",
          "online/FafAuth.cpp",
          "online/ServerReturn.cpp",
          "online/ReturnPlan.cpp",
          "moho/app/PeerReturn.cpp",
          "moho/net/CRejoinFeed.cpp",
          "moho/misc/ReplaySource.cpp",
          "server/ServerMain.cpp"}) {
      const std::string source = ReadFile(SourceDir() / file);
      ASSERT_FALSE(source.empty()) << file;
      for (const std::string& text : Literals(source)) {
        sources += text + "\n";
        // Only a wrong call from a script gets the first two; the rest say what they are in the log or the console.
        const std::set<std::string> scripts{"That isn't a save id.", "No file given."};
        const bool sentence = text.size() > 8 && text[0] >= 'A' && text[0] <= 'Z' && text.ends_with(".") &&
          text.find(' ') != std::string::npos && !text.starts_with("ScfaSave_") &&
          !text.starts_with("Multiplayer save:");
        const std::set<std::string> players{
          "moho/net/SessionSave.cpp",
          "server/ServerSaveVote.h",
          "moho/net/CarryPlan.cpp",
          "moho/net/MatchLobbyCarry.cpp",
          "moho/net/LaunchInfoBuilder.cpp",
          "online/ServerReturn.cpp",
          "moho/misc/ReplaySource.cpp",
          "online/ReturnPlan.cpp"
        };
        const bool logs = !players.contains(file); // most of the others' sentences are for the log
        const bool shown = sentence && !scripts.contains(text) && !text.starts_with("CLobby.") &&
          !text.starts_with("LOBBY:") && !text.starts_with("LaunchGame:") &&
          (!logs || text.find("low-field pathing") != std::string::npos);
        const bool reason = std::string(file) == "moho/net/CarryChoice.cpp" && text.find(' ') != std::string::npos &&
          text != "the fastest PCs simulate and carry the others"; // that game isn't simulated by every PC
        if (shown || reason) {
          state.GetGlobals().SetString("said", text.c_str());
          EXPECT_TRUE(Bool("return Say(said) ~= said")) << file << ": " << text;
        }
      }
      // What a refusal is set to there, whole or up to what follows it.
      static const std::regex refusal(R"x(\b(refused|reason|error|matchMessage) = "([^"]+)"( \+)?)x");
      static const std::regex given(R"x((SetMessage|unexpected)\("([^"]+)"( \+)?)x");
      const std::string name = file;
      for (const std::regex& kind : {refusal, given}) {
        for (auto it = std::sregex_iterator(source.begin(), source.end(), kind); it != std::sregex_iterator(); ++it) {
          const std::string by = (*it)[1].str();
          const std::string said = (*it)[2].str();
          // A word alone is a key of FAF's own texts (HostLeft). The server's other errors are for who starts it, and
          // of the launcher's only the whole sentences are for the player as they are. Beside a sign-in code the
          // launcher writes its own words instead of "Approve ...".
          if (
            said.find(' ') == std::string::npos || (name == "server/ServerMain.cpp" && by != "refused") ||
            (name == "moho/app/OnlineLauncher.cpp" && by != "matchMessage" && !said.ends_with(".")) ||
            (name == "moho/app/ServerRoomUi.cpp" && by == "error") ||
            (name == "moho/misc/ReplaySource.cpp" && !said.ends_with(".")) || // why, for the log
            (name == "online/FafAuth.cpp" && (by != "SetMessage" || said == "Approve "))
          ) {
            continue;
          }
          const std::string text = said + ((*it)[3].matched ? "x: x" : "");
          state.GetGlobals().SetString("said", text.c_str());
          EXPECT_TRUE(Bool("return Say(said) ~= said")) << file << ": " << text;
        }
      }
    }
    // Why the launcher's own functions refuse. Only a script's wrong call or a build without its parts gets the rest.
    int refusals = 0;
    for (std::string text : LauncherReasons(ReadFile(SourceDir() / "moho/app/OnlineLauncher.cpp"))) {
      static const std::set<std::string> scripts{
        "needs a player's FAF id",
        "not a featured mod: x",
        "not a game files folder's init file: x",
        "FAF has no matchmaker queue x",
        "the request needs a map",
        "no map",
        "no such queue",
        "no such server",
        "no request of yours is on its way",
        "the server's join line for this seat doesn't read"
      };
      if (scripts.contains(text) || text.starts_with("FafOnline_") || text.starts_with("this build has no FAF key")) {
        continue;
      }
      ++refusals;
      text = std::regex_replace(text, std::regex("was not x"), "was not made");
      text = std::regex_replace(text, std::regex("was x as"), "was made as");
      state.GetGlobals().SetString("said", text.c_str());
      EXPECT_TRUE(Bool("return Say(said) ~= said")) << "OnlineLauncher.cpp: " << text;
    }
    EXPECT_GT(refusals, 60);
    // The rest of the launcher's functions also answer with what only a broken file or a wrong call gets, so there
    // only the listed ones are looked for.
    for (const char* file :
         {"moho/app/LauncherLibrary.cpp",
          "moho/app/LauncherUpdates.cpp",
          "moho/app/LauncherPhoneShare.cpp",
          "moho/app/LauncherProfile.cpp",
          "online/ControlService.cpp",
          "online/FafChat.cpp",
          "online/FafServerSession.cpp",
          "online/FafServerSession.h",
          "online/FafVault.cpp",
          "online/HostedGame.cpp",
          "online/LanFiles.cpp",
          "online/MasterRooms.cpp",
          "../tools/cmd/control-service/masterlink.go",
          "../tools/cmd/control-service/roomlobby.go",
          "server/LobbyHandoff.cpp",
          "server/LobbyHandoff.h",
          "server/ServerMain.cpp",
          "update/ResumableDownload.cpp",
          "online/PhoneShare.cpp"}) {
      for (const std::string& text : Literals(ReadFile(SourceDir() / file))) {
        sources += std::regex_replace(text, std::regex(R"x(\\")x"), "\"") + "\n";
      }
    }
    // Made of three pieces there, with the word for either kind of map between them.
    sources += "was not made:\nwas not downloaded:\nwas made as\nwas downloaded as\n";
    // The lobby ends the server's sentence.
    if (sources.contains("The game starts without you: you had no slot in it\n")) {
      sources += "The game starts without you: you had no slot in it.\n";
    }
    // Why the room server, which isn't part of this project, closes a room with a lobby.
    sources += "its lobby is over\nthe lobby's server is gone\n";
    // The reason follows only when there is one.
    sources += "FAF's chat refused the sign-in:\nFAF signed this session out:\ndoesn't run here (it is Java\n";
    // Without regard to case: the option list writes "Instant Assist", the engine "Instant assist".
    const auto Lower = [](std::string text) {
      std::ranges::transform(text, text.begin(), [](const unsigned char c) {
        return static_cast<char>(std::tolower(c));
      });
      return text;
    };
    sources = Lower(sources);
    std::vector<Use> uses;
    std::vector<std::string> problems;
    Scanner(module, "enginetext.lua").Run(uses, problems);
    EXPECT_GT(uses.size(), 60u);
    EXPECT_TRUE(problems.empty());
    for (const Use& use : uses) {
      std::string rest = use.text;
      for (std::size_t at = rest.find("%s"); !rest.empty(); at = rest.find("%s")) {
        // The engine may join a sentence of pieces that begin or end without the space.
        std::string part = rest.substr(0, at);
        part.erase(0, part.find_first_not_of(' ') == std::string::npos ? part.size() : part.find_first_not_of(' '));
        part.erase(part.find_last_not_of(' ') + 1);
        part = std::regex_replace(part, std::regex("%%"), "%");
        EXPECT_NE(sources.find(Lower(part)), std::string::npos)
          << use.where << ": the engine no longer says \"" << part << "\"";
        rest = at == std::string::npos ? "" : rest.substr(at + 2);
      }
    }
  }

  TEST_F(
    LuaLauncherLang,
    TheSaveVoteTellsWhyInTheGameLanguage
  )
  {
    Run("langModules['/scfa/modules/lua/ui/launcher/lang.lua'] = { T = T, Mark = Mark } __language = 'de'");
    const std::string says = ReadFile(fs::path(SCFA_LAUNCHER_LUA_DIR) / "enginetext.lua");
    state.GetGlobals().SetString("enginetext", says.c_str());
    Run(R"(
      local says = setmetatable({}, { __index = _G })
      local chunk = assert(loadstring(enginetext))
      setfenv(chunk, says)
      chunk()
      langModules['/scfa/modules/lua/ui/launcher/enginetext.lua'] = says
      function import(path) return langModules[path] or { Colors = {} } end
      function SessionIsMultiplayer() return true end
      function SessionIsReplay() return false end
      function SessionGetScenarioInfo() return {} end
      function ScfaSave_Available() return false, "Every player's game has to support multiplayer saves." end
    )");
    Run(ReadFile(fs::path(SCFA_GAME_UI_LUA_DIR) / "savevote.lua"));
    EXPECT_EQ(
      Str("local ok, why = Available() return tostring(ok) .. ' ' .. why"),
      "false Das Spiel jedes Spielers muss Mehrspieler-Spielstände unterstützen."
    );
    Run("function ScfaSave_Available() return true end");
    EXPECT_TRUE(Bool("local ok, why = Available() return ok and why == nil"));
  }

  TEST_F(
    LuaLauncherLang,
    ATextIsMeasuredInLettersAndStepsDownToItsRoom
  )
  {
    EXPECT_EQ(Num("return WidthChars('Diplomacy')"), 9.0);
    EXPECT_EQ(Num("return WidthChars('Дипломатия')"), 13.0);
    EXPECT_EQ(Num("return WidthChars('外交')"), 4.0);
    EXPECT_EQ(Num("return WidthChars(nil)"), 0.0);
    Run("langModules['/scfa/modules/lua/ui/launcher/lang.lua'] = { WidthChars = WidthChars }");
    Run(R"(
      function import(path)
        return langModules[path] or { Parts = {}, GetPixelScaleFactor = function() return 1.25 end }
      end
      function Label(words) -- as wide as its letters times its size
        return { scfaFont = 'face', scfaSize = 10, size = 10, set = 0,
          GetText = function() return words end,
          GetStringAdvance = function(self, text) return string.len(text) * self.size end,
          SetFont = function(self, font, size) assert(font == 'face') self.size = size self.set = self.set + 1 end }
      end
    )");
    Run(ReadFile(fs::path(SCFA_LAUNCHER_LUA_DIR).parent_path() / "remaster" / "glass.lua"));
    EXPECT_EQ(Num("return WidthChars('外交')"), 4.0);
    // What fits is left alone; the rest steps down as far as it must, and no further than 70 %.
    EXPECT_TRUE(Bool("local t = Fit(Label('Copy'), 40) return t.size == 10 and t.set == 0"));
    EXPECT_NEAR(Num("return Fit(Label('Copied'), 50).size"), 8.0, 1e-4);
    EXPECT_NEAR(Num("return Fit(Label('Copied to it'), 50).size"), 7.0, 1e-4);
    // Shorter words get their size back.
    EXPECT_NEAR(
      Num("local t = Fit(Label('Copied'), 50) t.GetText = function() return 'Copy' end return Fit(t, 50).size"),
      10.0,
      1e-4
    );
  }

  TEST_F(
    LuaLauncherLang,
    AnActionKeptForLaterIsNamedByItsMethodNotItsText
  )
  {
    // An action kept for after the menu battle (battle.lua Leave) or after the game files check (updates.lua
    // BeforeMatch) is looked up later as a launcher method (self[kept.method], launcher[after.method]), so a
    // translated name finds nothing and the action is dropped in that language.
    const fs::path launcherDir(SCFA_LAUNCHER_LUA_DIR);
    const std::string launcher = ReadFile(launcherDir / "launcher.lua");
    std::set<std::string> methods;
    const std::regex method(R"(function Launcher:(\w+)\()");
    for (auto it = std::sregex_iterator(launcher.begin(), launcher.end(), method); it != std::sregex_iterator(); ++it) {
      methods.insert((*it)[1].str());
    }
    ASSERT_TRUE(methods.contains("ResumeAfterBattle"));
    const std::regex kept(R"((?:Battle\.Leave\(|battle\.lua'\)\.Leave\(|BeforeMatch\(\{ *method *= *)([^,)}]*))");
    int calls = 0;
    for (const auto& entry : fs::recursive_directory_iterator(launcherDir.parent_path())) {
      if (entry.path().extension() != ".lua") {
        continue;
      }
      const std::string source = ReadFile(entry.path());
      for (auto it = std::sregex_iterator(source.begin(), source.end(), kept); it != std::sregex_iterator(); ++it) {
        ++calls;
        const std::string name = (*it)[1].str();
        const std::string where = entry.path().filename().string() + ": " + (*it)[0].str();
        EXPECT_TRUE(name.size() > 2 && name.front() == '\'' && name.back() == '\'') << where;
        if (name.size() > 2) {
          EXPECT_TRUE(methods.contains(name.substr(1, name.size() - 2))) << where;
        }
      }
    }
    EXPECT_GE(calls, 13);
  }
} // namespace

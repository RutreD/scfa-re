// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The codes of the keys that type a sign (src/platform/sdl/TypingKeys.h, issue #1200), on keyboards of several
// languages.
#include "platform/sdl/TypingKeys.h"

#include <map>
#include <string>

#include <gtest/gtest.h>

namespace
{
  using platform::window::sdl::CodeOfTypingKey;
  using platform::window::sdl::FindTypingKey;
  using platform::window::sdl::kTypingKeys;

  /**
   * The signs in the order of kTypingKeys: the digits' row, three rows of letters, and the other places.
   */
  struct Layout
  {
    const char* name;
    std::u32string signs; ///< a blank: the keyboard has no such key
  };

  /**
   * The letters' rows of a keyboard whose letters are where a US one has them.
   */
  const std::u32string kDigits = U"1234567890";
  const std::u32string kQwerty = kDigits + U"qwertyuiopasdfghjklzxcvbnm";
  const std::u32string kQwertz = kDigits + U"qwertzuiopasdfghjklyxcvbnm";

  const Layout kLayouts[] = {
    {"US", kQwerty + U"`-=[]\\;',./   "},
    {"British", kQwerty + U"`-=[]#;',./\\  "},
    {"German", kQwertz + U"^\u00DF\u00B4\u00FC+#\u00F6\u00E4,.-<  "},
    // SDL gives the digits of a French keyboard, which types them with Shift.
    {"French", kDigits + U"azertyuiopqsdfghjklwxcvbn,\u00B2)=^$*m\u00F9;:!<  "},
    {"Norwegian", kQwerty + U"|+\\\u00E5\u00A8'\u00F8\u00E6,.-<  "},
    {"Swedish", kQwerty + U"\u00A7+\u00B4\u00E5\u00A8'\u00F6\u00E4,.-<  "},
    {"Danish", kQwerty + U"\u00BD+\u00B4\u00E5\u00A8'\u00E6\u00F8,.-<  "},
    {"Spanish", kQwerty + U"\u00BA'\u00A1`+\u00E7\u00F1\u00B4,.-<  "},
    {"Italian", kQwerty + U"\\'\u00EC\u00E8+\u00F9\u00F2\u00E0,.-<  "},
    {"Czech",
     U"+\u011B\u0161\u010D\u0159\u017E\u00FD\u00E1\u00ED\u00E9qwertzuiopasdfghjklyxcvbnm;=\u00B4\u00FA)"
     U"\u00A8\u016F\u00A7,.-\\  "},
    {"Hungarian", U"123456789\u00F6qwertzuiopasdfghjklyxcvbnm0\u00FC\u00F3\u0151\u00FA\u0171\u00E9\u00E1,.-\u00ED  "},
    {"Brazilian", kQwerty + U"'-=\u00B4[]\u00E7~,.;\\/ "},
    {"Japanese", kQwerty + U"\u534A-^@[];:,./ \\\u00A5"},
    {"Dvorak", kDigits + U"',.pyfgcrlaoeuidhtn;qjkxbm`[]/=\\s-wvz   "},
    {"bepo", U"\"\u00AB\u00BB()@+-/*b\u00E9po\u00E8^vdljauie,ctsr\u00E0yx.k'q$=%zw\u00E7nmghf\u00EA  "},
  };

  std::map<char32_t, int> CodesOf(
    const Layout& layout
  )
  {
    EXPECT_EQ(layout.signs.size(), std::size(kTypingKeys)) << layout.name;
    const auto signAt = [&](const SDL_Scancode scancode) {
      const char32_t sign = layout.signs[static_cast<std::size_t>(FindTypingKey(scancode) - kTypingKeys)];
      return sign == U' ' ? SDLK_UNKNOWN : static_cast<SDL_Keycode>(sign);
    };
    std::map<char32_t, int> codes;
    for (const auto& key : kTypingKeys) {
      if (const SDL_Keycode sign = signAt(key.scancode); sign != SDLK_UNKNOWN) {
        codes[static_cast<char32_t>(sign)] = CodeOfTypingKey(key, signAt);
      }
    }
    return codes;
  }

  /**
   * The codes that FAF's keyNames.lua has a name for, which the key settings need.
   */
  bool HasName(
    const int code
  )
  {
    return platform::window::sdl::IsLetterOrDigit(code) || (code >= 0xBA && code <= 0xC0) ||
      (code >= 0xDB && code <= 0xDF) || code == 0xE2;
  }
} // namespace

TEST(
  TypingKeys,
  EachKeyOfAKeyboardHasACodeOfItsOwn
)
{
  for (const Layout& layout : kLayouts) {
    std::map<int, char32_t> taken;
    for (const auto& [sign, code] : CodesOf(layout)) {
      EXPECT_TRUE(HasName(code)) << layout.name << ": sign " << static_cast<unsigned>(sign) << " has code " << code;
      const auto [other, isNew] = taken.emplace(code, sign);
      EXPECT_TRUE(isNew) << layout.name << ": signs " << static_cast<unsigned>(sign) << " and "
                         << static_cast<unsigned>(other->second) << " share code " << code;
    }
  }
}

TEST(
  TypingKeys,
  ASignWithACodeKeepsItWhereverTheLayoutHasIt
)
{
  for (const Layout& layout : kLayouts) {
    const std::map<char32_t, int> codes = CodesOf(layout);
    for (const char32_t sign : std::u32string(U"abcdefghijklmnopqrstuvwxyz0123456789,.-/;'[]\\=")) {
      if (const auto at = codes.find(sign); at != codes.end()) {
        EXPECT_EQ(at->second, platform::window::sdl::CodeOfSign(static_cast<SDL_Keycode>(sign)))
          << layout.name << ": sign " << static_cast<unsigned>(sign);
      }
    }
  }
}

TEST(
  TypingKeys,
  TheGermanKeysAreInTheirPlaces
)
{
  std::map<char32_t, int> codes = CodesOf(kLayouts[2]);
  EXPECT_EQ(codes[U'\u00FC'], 0xDB); // where a US keyboard has [
  EXPECT_EQ(codes[U'\u00F6'], 0xBA);
  EXPECT_EQ(codes[U'\u00E4'], 0xDE);
  EXPECT_EQ(codes[U'#'], 0xDC);
  EXPECT_EQ(codes[U'\u00DF'], 0xBF) << "Minus moved to the slash's place, so its own is taken and that one is free";
  EXPECT_EQ(FindTypingKey(SDL_SCANCODE_NONUSHASH), FindTypingKey(SDL_SCANCODE_BACKSLASH));
  EXPECT_EQ(FindTypingKey(SDL_SCANCODE_F1), nullptr);
}

TEST(
  TypingKeys,
  TheDigitsOfACzechKeyboardAreItsUpperRow
)
{
  std::map<char32_t, int> codes = CodesOf(kLayouts[9]);
  EXPECT_EQ(codes[U'+'], '1');
  EXPECT_EQ(codes[U'\u011B'], '2');
  EXPECT_EQ(codes[U'\u00E9'], '0');
  EXPECT_EQ(codes[U'='], 0xBB);
}

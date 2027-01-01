// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Which key events type a letter into a text box (MAUI_TypesCharacter, moho/ui/UiRuntimeTypes.h).

#include <gtest/gtest.h>

#include "moho/ui/UiRuntimeTypes.h"
#include "platform/shell/defs.h"

namespace
{
  [[nodiscard]] bool Types(
    const int code,
    const bool typed,
    const int modifiers = 0
  )
  {
    moho::SMauiEventData event{};
    event.mEventType = moho::MET_Char;
    event.mKeyCode = code;
    event.mTypedText = typed;
    event.mModifiers = static_cast<moho::EMauiEventModifier>(modifiers);
    return moho::MAUI_TypesCharacter(event);
  }

  constexpr int kAltGr = moho::MEM_Ctrl | moho::MEM_Alt;

  TEST(
    TypedLetters,
    LettersThatShareANumberWithAKeyAreTyped
  )
  {
    constexpr int kPolishN = 0x144; // the number of the Insert key
    ASSERT_EQ(kPolishN, SHELL_KEY_INSERT);
    EXPECT_TRUE(Types(kPolishN, true));
    EXPECT_FALSE(Types(SHELL_KEY_INSERT, false));
    EXPECT_TRUE(Types(0x416, true));  // Cyrillic
    EXPECT_TRUE(Types(0x4E2D, true)); // Chinese
    EXPECT_TRUE(Types(0x1F600, true)); // an emoji
    EXPECT_TRUE(Types('a', true));
  }

  TEST(
    TypedLetters,
    AltGrTypesAndCtrlDoesNot
  )
  {
    EXPECT_TRUE(Types(0x105, true, kAltGr)); // Polish a with a tail
    EXPECT_TRUE(Types('@', true, kAltGr));
    EXPECT_FALSE(Types('v', true, moho::MEM_Ctrl));
    EXPECT_FALSE(Types(22, false, moho::MEM_Ctrl)); // Ctrl+V
  }

  TEST(
    TypedLetters,
    ControlCodesAreKeys
  )
  {
    EXPECT_FALSE(Types(SHELL_KEY_BACK, true));
    EXPECT_FALSE(Types(SHELL_KEY_RETURN, true));
    EXPECT_FALSE(Types(0x7F, true));
    EXPECT_FALSE(Types(0x110000, true)); // no character
  }
} // namespace

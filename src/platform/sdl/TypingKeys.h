// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (issue #1200): the virtual-key code of each key that types a sign, on a keyboard
// of any language. A letter, a digit and the punctuation of a US keyboard have the code of the sign, wherever the
// layout has it. A sign without a code of its own (u umlaut, sharp s) takes the code of the key's place on a US
// keyboard.
#pragma once

#include <cstddef>
#include <cstdint>
#include <iterator>

#include <SDL3/SDL_keycode.h>
#include <SDL3/SDL_scancode.h>

namespace platform::window::sdl
{
  struct TypingKey
  {
    SDL_Scancode scancode;
    std::uint8_t hardware; ///< the scan code Windows knows the key by
    std::uint8_t place;    ///< the virtual-key code of the key in its place on a US keyboard
  };

  inline constexpr TypingKey kTypingKeys[] = {
    {SDL_SCANCODE_1, 0x02, '1'},
    {SDL_SCANCODE_2, 0x03, '2'},
    {SDL_SCANCODE_3, 0x04, '3'},
    {SDL_SCANCODE_4, 0x05, '4'},
    {SDL_SCANCODE_5, 0x06, '5'},
    {SDL_SCANCODE_6, 0x07, '6'},
    {SDL_SCANCODE_7, 0x08, '7'},
    {SDL_SCANCODE_8, 0x09, '8'},
    {SDL_SCANCODE_9, 0x0A, '9'},
    {SDL_SCANCODE_0, 0x0B, '0'},
    {SDL_SCANCODE_Q, 0x10, 'Q'},
    {SDL_SCANCODE_W, 0x11, 'W'},
    {SDL_SCANCODE_E, 0x12, 'E'},
    {SDL_SCANCODE_R, 0x13, 'R'},
    {SDL_SCANCODE_T, 0x14, 'T'},
    {SDL_SCANCODE_Y, 0x15, 'Y'},
    {SDL_SCANCODE_U, 0x16, 'U'},
    {SDL_SCANCODE_I, 0x17, 'I'},
    {SDL_SCANCODE_O, 0x18, 'O'},
    {SDL_SCANCODE_P, 0x19, 'P'},
    {SDL_SCANCODE_A, 0x1E, 'A'},
    {SDL_SCANCODE_S, 0x1F, 'S'},
    {SDL_SCANCODE_D, 0x20, 'D'},
    {SDL_SCANCODE_F, 0x21, 'F'},
    {SDL_SCANCODE_G, 0x22, 'G'},
    {SDL_SCANCODE_H, 0x23, 'H'},
    {SDL_SCANCODE_J, 0x24, 'J'},
    {SDL_SCANCODE_K, 0x25, 'K'},
    {SDL_SCANCODE_L, 0x26, 'L'},
    {SDL_SCANCODE_Z, 0x2C, 'Z'},
    {SDL_SCANCODE_X, 0x2D, 'X'},
    {SDL_SCANCODE_C, 0x2E, 'C'},
    {SDL_SCANCODE_V, 0x2F, 'V'},
    {SDL_SCANCODE_B, 0x30, 'B'},
    {SDL_SCANCODE_N, 0x31, 'N'},
    {SDL_SCANCODE_M, 0x32, 'M'},
    {SDL_SCANCODE_GRAVE, 0x29, 0xC0},
    {SDL_SCANCODE_MINUS, 0x0C, 0xBD},
    {SDL_SCANCODE_EQUALS, 0x0D, 0xBB},
    {SDL_SCANCODE_LEFTBRACKET, 0x1A, 0xDB},
    {SDL_SCANCODE_RIGHTBRACKET, 0x1B, 0xDD},
    {SDL_SCANCODE_BACKSLASH, 0x2B, 0xDC},
    {SDL_SCANCODE_SEMICOLON, 0x27, 0xBA},
    {SDL_SCANCODE_APOSTROPHE, 0x28, 0xDE},
    {SDL_SCANCODE_COMMA, 0x33, 0xBC},
    {SDL_SCANCODE_PERIOD, 0x34, 0xBE},
    {SDL_SCANCODE_SLASH, 0x35, 0xBF},
    // No place on a US keyboard: beside the left Shift, the Brazilian and Japanese one beside the right Shift, and the
    // yen. FAF has names for these codes (keyNames.lua), and no keyboard has the first and the last.
    {SDL_SCANCODE_NONUSBACKSLASH, 0x56, 0xE2},
    {SDL_SCANCODE_INTERNATIONAL1, 0x73, 0xDF},
    {SDL_SCANCODE_INTERNATIONAL3, 0x7D, 0xE2},
  };

  /**
   * @brief The key at a scan code; null for one that types no sign.
   */
  [[nodiscard]] constexpr const TypingKey* FindTypingKey(
    SDL_Scancode scancode
  ) noexcept
  {
    if (scancode == SDL_SCANCODE_NONUSHASH) { // the same key as the backslash's, by another name
      scancode = SDL_SCANCODE_BACKSLASH;
    }
    for (const TypingKey& key : kTypingKeys) {
      if (key.scancode == scancode) {
        return &key;
      }
    }
    return nullptr;
  }

  [[nodiscard]] constexpr bool IsLetterOrDigit(
    const int code
  ) noexcept
  {
    return (code >= '0' && code <= '9') || (code >= 'A' && code <= 'Z');
  }

  /**
   * @brief The code of a sign that has one of its own; 0 for another.
   */
  [[nodiscard]] constexpr int CodeOfSign(
    const SDL_Keycode sign
  ) noexcept
  {
    if (sign >= SDLK_A && sign <= SDLK_Z) {
      return 'A' + static_cast<int>(sign - SDLK_A);
    }
    if (sign >= SDLK_0 && sign <= SDLK_9) {
      return '0' + static_cast<int>(sign - SDLK_0);
    }
    switch (sign) {
    case SDLK_SEMICOLON:
      return 0xBA;
    case SDLK_EQUALS:
    case SDLK_PLUS:
      return 0xBB;
    case SDLK_COMMA:
      return 0xBC;
    case SDLK_MINUS:
      return 0xBD;
    case SDLK_PERIOD:
      return 0xBE;
    case SDLK_SLASH:
      return 0xBF;
    case SDLK_GRAVE:
      return 0xC0;
    case SDLK_LEFTBRACKET:
      return 0xDB;
    case SDLK_BACKSLASH:
      return 0xDC;
    case SDLK_RIGHTBRACKET:
      return 0xDD;
    case SDLK_APOSTROPHE:
      return 0xDE;
    default:
      return 0;
    }
  }

  /**
   * @brief The code of a typing key on the layout that `signAt` tells: no two keys of a keyboard share one.
   * @param signAt From an SDL_Scancode to the SDL_Keycode the layout has there.
   */
  template <class SignAt>
  [[nodiscard]] int CodeOfTypingKey(
    const TypingKey& key,
    const SignAt& signAt
  )
  {
    bool equalsIsThere = false;
    for (const TypingKey& other : kTypingKeys) {
      equalsIsThere = equalsIsThere || signAt(other.scancode) == SDLK_EQUALS;
    }
    // Plus has the code of Equals where the layout has no Equals; a Czech keyboard has both.
    const auto ownCode = [&](const TypingKey& of) {
      const SDL_Keycode sign = signAt(of.scancode);
      return sign == SDLK_PLUS && equalsIsThere ? 0 : CodeOfSign(sign);
    };
    if (const int code = ownCode(key); code != 0) {
      return code;
    }
    // The code of its place, unless a sign elsewhere has it: then the code of that key's place, which it left free.
    int code = key.place;
    for (std::size_t step = 0; step < std::size(kTypingKeys); ++step) {
      const TypingKey* holder = nullptr;
      for (const TypingKey& other : kTypingKeys) {
        if (ownCode(other) == code) {
          holder = &other;
          break;
        }
      }
      if (holder == nullptr) {
        break;
      }
      code = holder->place;
    }
    return code;
  }
} // namespace platform::window::sdl

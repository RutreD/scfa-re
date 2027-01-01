// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "platform/PlatformDefines.h"

// Added in our engine implementation: numbers as texts, written and read as on Windows, on every platform.
//
// A script formats numbers with sprintf (tostring's "%.14g", string.format's e/E/f/g/G) and reads them with strtod.
// tools/mathsweep/NumberTextSweep.cpp compared Windows' C library with Linux' on every float, and the test
// NumberText.EveryFormGivesTheTextOfWindows compares every form that a script can ask for: finite numbers are alike.
//   - Writing: the x87 indefinite (0xFFF8000000000000) is "-nan(ind)" ("-NAN(IND)" for the upper-case conversions) on
//     Windows and "-nan" on Linux, and macOS writes each NaN without its sign. "%#.0f" and "%#.0e" put the point of the
//     number into the word on Windows: "n.an", "-.inf". "%05s" and "%05c" fill up with zeros there, on Linux with
//     spaces. "%#.0o" of 0 is empty on Android and "0" elsewhere.
//   - Reading: Windows reads "nan" (any case, optional sign) as 0x7FFFFFFFFFFFFFFF with the sign, "nan(ind)" as the
//     indefinite whatever the sign, "nan(snan)" as 0x7FF0000000000001 with the sign, and "nan(other n-chars)" as plain
//     "nan"; Linux gives its default quiet NaN.
//
// A whole number is read into a long, which has 32 bits on Windows and 64 elsewhere: atoi("5000000000") is 2147483647
// there and 705032704 on Linux, and strtoul("-1", nullptr, 16) is 4294967295 or 18446744073709551615. Of "0x" without a
// digit behind it Windows reads nothing, and others read the 0.
//
// All of these follow the locale of the process. It stays the C locale, in which every program starts: os.setlocale,
// which the game's start-up file has and no other script, takes no other (src/lua/LuaObjectIoLib.inl), and HoldCLocale
// keeps out what a library sets.

#include "platform/NanSign.h"

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <string>

#if SCFA_PLATFORM_LINUX // where SDL's X11 part changes the locale
#include <clocale>
#include <locale.h>
#endif

namespace platform
{
  /**
   * Keeps the C locale on this thread, whatever another thread sets for the program: on Linux SDL sets the player's own
   * for a moment on the main thread, whenever an input method starts. For a thread that computes or loads for the
   * simulation, and never for the main thread, whose input method needs the player's.
   */
  inline void HoldCLocale()
  {
#if SCFA_PLATFORM_LINUX // see above; no other system has a library that sets it
    static const locale_t c = ::newlocale(LC_ALL_MASK, "C", static_cast<locale_t>(nullptr));
    if (c != static_cast<locale_t>(nullptr)) {
      ::uselocale(c);
    }
#endif
  }

  /**
   * The form of one conversion of printf, "%" flags width [.precision] conversion, and what stands behind it.
   */
  struct SForm
  {
    bool leftAlign = false; // '-'
    bool zeros = false;     // '0'
    bool alternate = false; // '#'
    const char* sign = "";  // in front of a positive number: '+', ' ' or nothing
    int width = 0;
    int precision = -1; // none
    char conversion = '\0';
    const char* rest = "";
  };

  [[nodiscard]] inline SForm ReadForm(
    const char* const form
  )
  {
    SForm parts;
    const char* cursor = form + 1;
    for (; *cursor == '-' || *cursor == '+' || *cursor == ' ' || *cursor == '#' || *cursor == '0'; ++cursor) {
      parts.leftAlign = parts.leftAlign || *cursor == '-';
      parts.zeros = parts.zeros || *cursor == '0';
      parts.alternate = parts.alternate || *cursor == '#';
      if (*cursor == '+' || (*cursor == ' ' && *parts.sign == '\0')) {
        parts.sign = *cursor == '+' ? "+" : " ";
      }
    }
    const auto readDigits = [&cursor] {
      int number = 0;
      for (; *cursor >= '0' && *cursor <= '9'; ++cursor) {
        number = number * 10 + (*cursor - '0');
      }
      return number;
    };
    parts.width = readDigits();
    if (*cursor == '.') {
      ++cursor;
      parts.precision = readDigits();
    }
    parts.conversion = *cursor;
    parts.rest = *cursor != '\0' ? cursor + 1 : cursor;
    return parts;
  }

  /**
   * snprintf(out, capacity, form, value) for one floating conversion, with Windows' text of a NaN and an infinity.
   *
   * GUARDED(sim-parity): a NaN reads and prints as on Windows.
   * - **Place:** https://github.com/Draiget/scfa-re/blob/master/docs/platforms/data/text-and-numbers.md#nan-in-a-text
   * - **Differs:** Windows writes -nan(ind) where Linux writes -nan and macOS nan, writes n.an for the form %#.0f, and
   *   reads more spellings.
   * - **Right:** Windows' text and value.
   * - **Use:** platform::WriteNumber and ReadNumber for a script's numbers, NumberText and ReadFloat for the engine's
   * own
   * - **Never:** snprintf with %g for a number of a script; atof, strtod, strtof or sscanf.
   * - **Test:** LuaNanSign.TextAndBytesOfANumberAreThoseOfAPc, NumberText.ANaNIsReadAsOnWindows,
   *   NumberText.ANumberIsWrittenAsOnWindows, NumberText.EveryFormGivesTheTextOfWindows
   */
  inline int WriteNumber(
    char* const out,
    const std::size_t capacity,
    const char* const form,
    const double value
  )
  {
#if !SCFA_PLATFORM_WINDOWS
    std::uint64_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    const std::uint64_t size = bits & 0x7FFFFFFFFFFFFFFFull;
    if (size >= 0x7FF0000000000000ull) {
      const SForm parts = ReadForm(form);
      const bool upper = parts.conversion == 'E' || parts.conversion == 'F' || parts.conversion == 'G';
      const bool negative = (bits >> 63) != 0;
      std::string word = upper ? "NAN" : "nan";
      if (size == 0x7FF0000000000000ull) {
        word = upper ? "INF" : "inf";
      } else if (bits == 0xFFF8000000000000ull) {
        word = upper ? "NAN(IND)" : "nan(ind)";
      }
      // Windows puts the point that '#' asks for behind the first character, which the sign is, too.
      const bool general = parts.conversion == 'g' || parts.conversion == 'G';
      const bool withPoint = parts.alternate && parts.precision == 0 && !general;
      if (withPoint) {
        word.insert(negative ? 0u : 1u, 1u, '.');
      }
      const std::string sign = negative ? "-" : parts.sign;
      const std::size_t length = sign.size() + word.size();
      const auto width = static_cast<std::size_t>(parts.width);
      const std::string spaces(width > length ? width - length : 0u, ' ');
      std::string whole = sign + word;
      if (parts.leftAlign) {
        whole += spaces;
      } else if (parts.zeros && withPoint && negative) {
        whole = sign + std::string(spaces.size(), '0') + word; // it drops the '0' flag only where it sees a letter
      } else {
        whole = spaces + whole;
      }
      return std::snprintf(out, capacity, "%s%s", whole.c_str(), parts.rest);
    }
#endif
    return std::snprintf(out, capacity, form, value);
  }

  /**
   * snprintf(out, capacity, form, text) for one %s.
   *
   * GUARDED(sim-parity): a text that a script fills up with zeros has them on every system.
   * - **Place:**
   * https://github.com/Draiget/scfa-re/blob/master/docs/platforms/data/text-and-numbers.md#zeros-before-a-text
   * - **Differs:** a script's %05s of ab is 000ab on Windows, and three spaces and ab on Linux.
   * - **Right:** Windows' zeros.
   * - **Use:** platform::WriteText and WriteCharacter for a form that a script gives
   * - **Never:** snprintf with such a form.
   * - **Test:** NumberText.EveryFormGivesTheTextOfWindows, LuaNanSign.ATextIsFilledUpWithZeros
   */
  inline int WriteText(
    char* const out,
    const std::size_t capacity,
    const char* const form,
    const char* const text
  )
  {
#if !SCFA_PLATFORM_WINDOWS
    if (const SForm parts = ReadForm(form); parts.zeros && !parts.leftAlign) {
      std::size_t length = 0;
      while ((parts.precision < 0 || length < static_cast<std::size_t>(parts.precision)) && text[length] != '\0') {
        ++length;
      }
      const auto width = static_cast<std::size_t>(parts.width);
      const std::string whole = std::string(width > length ? width - length : 0u, '0') + std::string(text, length);
      return std::snprintf(out, capacity, "%s%s", whole.c_str(), parts.rest);
    }
#endif
    return std::snprintf(out, capacity, form, text);
  }

  /**
   * snprintf(out, capacity, form, character) for one %c.
   */
  inline int WriteCharacter(
    char* const out,
    const std::size_t capacity,
    const char* const form,
    const int character
  )
  {
#if !SCFA_PLATFORM_WINDOWS
    if (const SForm parts = ReadForm(form); parts.zeros && !parts.leftAlign) {
      const std::string zeros(parts.width > 1 ? static_cast<std::size_t>(parts.width - 1) : 0u, '0');
      return std::snprintf(out, capacity, "%s%c%s", zeros.c_str(), character, parts.rest);
    }
#endif
    return std::snprintf(out, capacity, form, character);
  }

  /**
   * snprintf(out, capacity, form, number) for one %o, %u, %x or %X.
   *
   * GUARDED(sim-parity): the octal form of 0 that a script asks for is the same on every system.
   * - **Place:**
   * https://github.com/Draiget/scfa-re/blob/master/docs/platforms/data/text-and-numbers.md#octal-zero-in-a-text
   * - **Differs:** a script's %#.0o of 0 is 0 on Windows, Linux and macOS, and an empty text on Android.
   * - **Right:** Windows' 0.
   * - **Use:** platform::WriteUnsigned for a form that a script gives
   * - **Never:** snprintf with such a form.
   * - **Test:** NumberText.EveryFormGivesTheTextOfWindows
   */
  inline int WriteUnsigned(
    char* const out,
    const std::size_t capacity,
    const char* const form,
    const unsigned int number
  )
  {
#if !SCFA_PLATFORM_WINDOWS
    if (
      const SForm parts = ReadForm(form);
      number == 0u && parts.conversion == 'o' && parts.alternate && parts.precision == 0
    ) {
      return std::snprintf(out, capacity, "%*s%s", parts.leftAlign ? -parts.width : parts.width, "0", parts.rest);
    }
#endif
    return std::snprintf(out, capacity, form, number);
  }

  /**
   * The text of one of the engine's own numbers: `form` holds one floating conversion and nothing else.
   */
  [[nodiscard]] inline std::string NumberText(
    const char* const form,
    const float value
  )
  {
    char text[64]; // "%f" of the largest float has 46 characters
    const int length = WriteNumber(text, sizeof(text), form, static_cast<double>(NanToPc(value)));
    return std::string(text, static_cast<std::size_t>(std::clamp(length, 0, static_cast<int>(sizeof(text)) - 1)));
  }

  /**
   * strtod(text, end), with Windows' NaN spellings and values: a number as a script holds it.
   */
  inline double ReadNumber(
    const char* const text,
    char** const end = nullptr
  )
  {
#if !SCFA_PLATFORM_WINDOWS
    const char* cursor = text;
    while (*cursor == ' ' || (*cursor >= '\t' && *cursor <= '\r')) {
      ++cursor;
    }
    bool negative = false;
    if (*cursor == '+' || *cursor == '-') {
      negative = *cursor == '-';
      ++cursor;
    }
    const auto lower = [](const char c) {
      return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + 32) : c;
    };
    if (lower(cursor[0]) == 'n' && lower(cursor[1]) == 'a' && lower(cursor[2]) == 'n') {
      cursor += 3;
      std::uint64_t bits = 0x7FFFFFFFFFFFFFFFull;
      if (*cursor == '(') {
        const char* close = cursor + 1;
        while ((*close >= '0' && *close <= '9') || (*close >= 'a' && *close <= 'z') ||
               (*close >= 'A' && *close <= 'Z') || *close == '_') {
          ++close;
        }
        if (*close == ')') {
          const std::size_t length = static_cast<std::size_t>(close - cursor - 1);
          const char* const inner = cursor + 1;
          const auto is = [&](const char* word) {
            for (std::size_t at = 0; at < length; ++at) {
              if (word[at] == '\0' || lower(inner[at]) != word[at]) {
                return false;
              }
            }
            return word[length] == '\0';
          };
          if (is("ind")) {
            bits = 0xFFF8000000000000ull;
            negative = false;
          } else if (is("snan")) {
            bits = 0x7FF0000000000001ull;
          }
          cursor = close + 1;
        }
      }
      if (negative) {
        bits |= 0x8000000000000000ull;
      }
      if (end != nullptr) {
        *end = const_cast<char*>(cursor);
      }
      double value = 0.0;
      std::memcpy(&value, &bits, sizeof(value));
      return value;
    }
#endif
    return std::strtod(text, end);
  }

  /**
   * atof(text) as the engine holds it.
   */
  [[nodiscard]] inline float ReadFloat(
    const char* const text
  )
  {
    return NanFromPc(static_cast<float>(ReadNumber(text)));
  }

  /**
   * Whether `text` starts with a prefix that Windows takes otherwise than other C libraries. It reads as 0, up to
   * `end`.
   *
   * GUARDED(sim-parity): a whole number in a text has 32 bits, and one outside them becomes the nearest.
   * - **Place:**
   *   https://github.com/Draiget/scfa-re/blob/master/docs/platforms/data/text-and-numbers.md#whole-number-in-a-text
   * - **Differs:** atoi, strtol and strtoul read into a long, which has 64 bits on Linux, macOS and Android.
   * - **Right:** Windows' 32 bits: 5000000000 is 2147483647, and "-1" without a sign is 4294967295.
   * - **Use:** platform::ReadInt, platform::ReadUnsigned
   * - **Never:** atoi, atol, strtol, strtoul, std::stoi or std::stoul; strtoll, atoll and std::from_chars have one size
   *   everywhere.
   * - **Test:** NumberText.AWholeNumberHas32Bits
   */
  [[nodiscard]] inline bool ReadsPrefixAsWindows(
    const char* const text,
    char** const end,
    const int base
  )
  {
    const char* cursor = text;
    while (*cursor == ' ' || (*cursor >= '\t' && *cursor <= '\r')) {
      ++cursor;
    }
    cursor += *cursor == '+' || *cursor == '-' ? 1 : 0;
    if (cursor[0] != '0') {
      return false;
    }
    const char* read = nullptr;
    if ((base == 0 || base == 2) && (cursor[1] == 'b' || cursor[1] == 'B')) {
      read = cursor + 1; // the 0 alone, where newer libraries read on to the base 2
    } else if ((base == 0 || base == 16) && (cursor[1] == 'x' || cursor[1] == 'X')) {
      const char digit = cursor[2];
      const bool hex =
        (digit >= '0' && digit <= '9') || (digit >= 'a' && digit <= 'f') || (digit >= 'A' && digit <= 'F');
      read = hex ? nullptr : text; // nothing, where others read the 0
    }
    if (read != nullptr && end != nullptr) {
      *end = const_cast<char*>(read);
    }
    return read != nullptr;
  }

  /**
   * strtol(text, end, base) with a long of 32 bits. errno is ERANGE for a number outside them, or stays.
   */
  inline std::int32_t ReadInt(
    const char* const text,
    char** const end = nullptr,
    const int base = 10
  )
  {
    if (ReadsPrefixAsWindows(text, end, base)) {
      return 0;
    }
    const int before = errno; // macOS sets it for a text without a digit, too
    const long long value = std::strtoll(text, end, base);
    const long long read =
      std::clamp<long long>(value, std::numeric_limits<std::int32_t>::min(), std::numeric_limits<std::int32_t>::max());
    errno = read != value ? ERANGE : before;
    return static_cast<std::int32_t>(read);
  }

  /**
   * strtoul(text, end, base) with a long of 32 bits. errno is ERANGE for a number outside them, or stays.
   */
  inline std::uint32_t ReadUnsigned(
    const char* const text,
    char** const end = nullptr,
    const int base = 10
  )
  {
    if (ReadsPrefixAsWindows(text, end, base)) {
      return 0u;
    }
    const char* sign = text;
    while (*sign == ' ' || (*sign >= '\t' && *sign <= '\r')) {
      ++sign;
    }
    const int before = errno;
    errno = 0;
    const unsigned long long value = std::strtoull(text, end, base);
    const unsigned long long size = *sign == '-' ? 0ull - value : value;
    if (errno == ERANGE || size > std::numeric_limits<std::uint32_t>::max()) {
      errno = ERANGE;
      return std::numeric_limits<std::uint32_t>::max();
    }
    errno = before;
    return static_cast<std::uint32_t>(value);
  }
} // namespace platform

// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "platform/sdl/scripted-input/Arguments.h"

#include <cmath>
#include <locale>
#include <sstream>
#include <string>

namespace platform::window::test::steps
{
  Arguments ParseWords(
    const std::string_view line,
    ArgumentStorage& buffer
  )
  {
    std::size_t count = 0;
    auto start = line.find_first_not_of(kStepWhitespace);
    while (start != std::string_view::npos && count < buffer.size()) {
      const auto end = line.find_first_of(kStepWhitespace, start);
      buffer[count++] = line.substr(start, end - start);
      start = line.find_first_not_of(kStepWhitespace, end);
    }
    return {buffer.data(), count};
  }

  int VirtualKeyOfWord(
    std::string_view word
  )
  {
    if (word.size() == 1) {
      const char letter = word.front();
      if (letter >= 'a' && letter <= 'z') {
        return letter - 'a' + 'A';
      }
      if ((letter >= 'A' && letter <= 'Z') || (letter >= '0' && letter <= '9')) {
        return letter;
      }
    }
    const bool hex = word.starts_with("0x") || word.starts_with("0X");
    if (hex) {
      word.remove_prefix(2);
    }
    unsigned code = 0;
    const auto end = word.data() + word.size();
    const auto parsed = std::from_chars(word.data(), end, code, hex ? 16 : 10);
    if (parsed.ec != std::errc{} || parsed.ptr != end || code == 0 || code > 0xff) {
      return 0;
    }
    return static_cast<int>(code);
  }

  /**
   * The script uses a decimal point on every host. The oldest supported libc++ has only integer from_chars.
   */
  [[nodiscard]] bool ReadNumber(
    const std::string_view word,
    float& value
  )
  {
    // Some streams also consume hexadecimal floats. Let the classic locale check
    // sign, point and exponent placement, but restrict the alphabet to decimal.
    if (word.find_first_not_of("0123456789+-.eE") != std::string_view::npos) {
      return false;
    }
    std::istringstream input{std::string{word}};
    input.imbue(std::locale::classic());
    input >> std::noskipws >> value;
    return input.eof() && !input.fail() && std::isfinite(value);
  }

  /**
   * Check arity before focusing a window, changing the clipboard or queuing any part of a gesture.
   */
  [[nodiscard]] bool HasStepArguments(
    const Arguments words
  )
  {
    if (words.empty()) {
      return false;
    }
    const auto count = words.size();
    const auto& verb = words.front();
    if (verb == "release" || verb == "getclip" || verb == "clipsave") {
      return count == 1;
    }
    if (verb == "wait") {
      return count == 2;
    }
    if (verb == "close") {
      return count <= 2;
    }
    if (verb == "frames") {
      return count == 3;
    }
    if (verb == "move") {
      return count == 4;
    }
    if (verb == "wheel") {
      return count == 5;
    }
    if (verb == "down" || verb == "up" || verb == "click") {
      return count >= 4 && count <= (verb == "click" ? 6U : 5U);
    }
    if (verb == "drag") {
      return count == 6 || count == 7;
    }
    if (verb == "hold") {
      return count >= 2 && count <= 4;
    }
    if (verb == "text") {
      return count >= 2 && (!words[1].starts_with('@') || count >= 3);
    }
    return verb != "log" || count > 1;
  }
} // namespace platform::window::test::steps

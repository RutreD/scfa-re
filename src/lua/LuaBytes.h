// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation: what `LuaObject::ToByteStream` writes, for code that reads such bytes without a
// Lua state: the state digest, the router of `Sync`, and the programs of tools/ that look at what headless wrote.

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace scfa::lua_bytes
{
  constexpr std::uint8_t kTagNumber = 0; ///< a float behind it
  constexpr std::uint8_t kTagString = 1; ///< its text and a zero
  constexpr std::uint8_t kTagNil = 2;
  constexpr std::uint8_t kTagBool = 3;       ///< one byte
  constexpr std::uint8_t kTagTableBegin = 4; ///< keys and values in turn, up to kTagTableEnd
  constexpr std::uint8_t kTagTableEnd = 5;

  /**
   * As deep as `LuaObject::ToByteStream` writes tables (kScrMaxEncodeDepth), and one more.
   */
  constexpr unsigned kMaxTableDepth = 1025;

  [[nodiscard]] constexpr bool IsHexDigit(
    const char c
  ) noexcept
  {
    return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'F') || (c >= 'a' && c <= 'f');
  }

  [[nodiscard]] constexpr bool IsAlphaNumeric(
    const char c
  ) noexcept
  {
    return IsHexDigit(c) || (c >= 'G' && c <= 'Z') || (c >= 'g' && c <= 'z') || c == '_';
  }

  /**
   * The length of an address `%p` printed at `at` (`0x` and hex digits from glibc, 8 or 16 hex digits from the
   * Windows CRT), ending where a word ends; 0 when there is none.
   */
  [[nodiscard]] constexpr std::size_t AddressLength(
    const std::string_view text,
    const std::size_t at
  ) noexcept
  {
    std::size_t end = at;
    const bool prefixed = text.size() - at > 2 && text[at] == '0' && (text[at + 1] == 'x' || text[at + 1] == 'X');
    if (prefixed) {
      end += 2;
    }
    const std::size_t digitsFrom = end;
    while (end < text.size() && IsHexDigit(text[end])) {
      ++end;
    }
    const std::size_t digits = end - digitsFrom;
    if (digits == 0 || (!prefixed && digits < 8) || (end < text.size() && IsAlphaNumeric(text[end]))) {
      return 0;
    }
    return end - at;
  }

  /**
   * `text` with every address Lua's `tostring` printed (LuaObjectAuxLib.inl: `table: %p`, `function: %p`,
   * `cfunction: %p`, `thread: %p`, `pointer: %p`, `userdata: <type> at %p = ...`) made `*`: they differ from one run
   * of the same game to the next.
   */
  [[nodiscard]] inline std::string WithoutAddresses(
    const std::string_view text
  )
  {
    constexpr std::string_view kBefore[] = {"table: ", "function: ", "thread: ", "pointer: "};
    constexpr std::string_view kUserdata = "userdata: ";
    constexpr std::string_view kUserdataAt = " at ";
    const bool userdata = text.substr(0, kUserdata.size()) == kUserdata;

    std::string out;
    out.reserve(text.size());
    std::size_t i = 0;
    while (i < text.size()) {
      std::size_t before = 0;
      for (const std::string_view prefix : kBefore) {
        if (text.substr(i, prefix.size()) == prefix) {
          before = prefix.size();
          break;
        }
      }
      if (before == 0 && userdata && text.substr(i, kUserdataAt.size()) == kUserdataAt) {
        before = kUserdataAt.size();
      }
      if (before != 0) {
        const std::size_t address = AddressLength(text, i + before);
        if (address != 0) {
          out.append(text.substr(i, before));
          out.push_back('*');
          i += before + address;
          continue;
        }
      }
      out.push_back(text[i]);
      ++i;
    }
    return out;
  }
} // namespace scfa::lua_bytes

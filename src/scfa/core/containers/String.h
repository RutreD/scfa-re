// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "legacy/containers/String.h"
#include "legacy/containers/Vector.h"
#include "platform/PlatformDefines.h"

#include <string>

namespace scfa
{
  /**
   * Same text either way; the `res_LowerInPlace` console variable (registered in
   * moho/misc/FileWaitHandleSet.cpp).
   */
  extern bool str_LowerInPlace;

  using StrArg = const char*;
  using WStrArg = const wchar_t*;

  extern fa::string sWhitespaceChars;

  /**
   * Returns the byte offset that corresponds to `pos` UTF-8 codepoints into
   * `str`, clamping at the NUL terminator.
   */
  int STR_Utf8ByteOffset(StrArg str, int pos);
  /**
   * Counts UTF-8 codepoints in `str` by walking codepoint boundaries via
   * `STR_NextUtf8Char` until the terminating NUL.
   */
  int STR_Utf8Len(char const*);
  /**
   * Advances to the next UTF-8 codepoint boundary (or keeps `str` at the
   * NUL terminator when already at string end).
   */
  const char* STR_NextUtf8Char(const char* str);
  /**
   * Walks backward from `str` to the previous UTF-8 codepoint boundary,
   * stopping at `start` when provided.
   */
  const char* STR_PreviousUtf8Char(const char* str, const char* start);
  /**
   * Returns one UTF-8 codepoint-range substring; throws `std::out_of_range`
   * when `pos` starts past the end of the source string.
   */
  fa::string STR_Utf8SubString(StrArg str, int pos, int len);
  /**
   * Writes the one to four bytes of a code point at `dest` and returns the byte after them, or `dest` when `limit`
   * leaves no room. A value above U+10FFFF is written as U+FFFD.
   */
  char* STR_EncodeUtf8Char(char* dest, char32_t chr, const char* limit);
  /**
   * Reads one code point from `str` into `dest`, never one above U+10FFFF, and returns the byte after it.
   */
  const char* STR_DecodeUtf8Char(const char* str, char32_t& dest);
  /**
   * Added in our engine implementation: a code point in the units of a wide string, two when they have 16 bits and it
   * is beyond U+FFFF.
   */
  template <class Unit>
  struct CodePointUnits
  {
    Unit data[2]{};
    int count = 1;

    explicit constexpr CodePointUnits(
      const char32_t codePoint
    )
      : data{static_cast<Unit>(codePoint)}
    {
      if constexpr (sizeof(Unit) == sizeof(char16_t)) {
        if (codePoint > 0xFFFF) {
          data[0] = static_cast<Unit>(0xD800 + ((codePoint - 0x10000) >> 10));
          data[1] = static_cast<Unit>(0xDC00 + (codePoint & 0x3FF));
          count = 2;
        }
      }
    }
  };
  /**
   * Added in our engine implementation: STR_WideToUtf8 and STR_Utf8ToWide for units of 16 or of 32 bits, so that every
   * system can test both. Of a surrogate pair they make one code point, and a half alone stays what it is.
   */
  template <class Unit>
  fa::string STR_UnitsToUtf8(const Unit* str);
  template <class Unit>
  std::basic_string<Unit> STR_Utf8ToUnits(StrArg str);
  /**
   * The UTF-8 text of a wide string.
   */
  fa::string STR_WideToUtf8(const wchar_t* str);
  /**
   * The wide string of a UTF-8 text.
   */
  std::wstring STR_Utf8ToWide(StrArg str);
  /**
   * GUARDED(sim-parity): the text of a path is UTF-8 on every system.
   * - **Place:** https://github.com/Draiget/scfa-re/blob/master/docs/platforms/system/files-and-paths.md#text-of-a-path
   * - **Differs:** Windows takes a path in 16-bit letters, or as text in its code page, which lacks most letters.
   * Linux, macOS and Android take the bytes.
   * - **Right:** a file of any name is found.
   * - **Use:** moho::DISK_PathText and moho::DISK_PathFromText. scfa::STR_PathTextToWide for a function of Windows.
   * - **Never:** path.string(), or a function of Windows whose name ends in A.
   * - **Test:** ScfaString.PathTextReadsUtf8ElseTheCodePage, LuaBaseLibOsio.Utf8PathsOutsideTheCodePage
   */
#if SCFA_PLATFORM_WINDOWS
  /**
   * Added in our engine implementation (issue #833): a path's text for the wide Windows calls. Paths are UTF-8; text
   * that isn't valid UTF-8 is read in the code page, as it was written before.
   */
  std::wstring STR_PathTextToWide(StrArg str);
#endif

  /**
   * Skips delimiter characters, copies the next token into `dest`, and advances
   * the scan pointer past one trailing delimiter. Clears `dest` at end of input.
   */
  bool STR_GetToken(const char*& find, const char* str, fa::string& dest);
  /**
   * Repeatedly tokenizes one source string via `STR_GetToken` and appends each
   * produced token to `dest`.
   */
  void STR_GetTokens(StrArg find, const char* str, fa::vector<fa::string>& dest);
  int STR_GetWordStartIndex(fa::string& str, int pos);
  /**
   * Scans forward from `pos` and returns the first non-whitespace codepoint
   * after the next whitespace separator; returns UTF-8 length when none exists.
   */
  int STR_GetNextWordStartIndex(fa::string& str, int pos);
  /**
   * Returns whether `str` ends with `end` when `str` is strictly longer than
   * `end`.
   */
  bool STR_EndsWith(StrArg str, StrArg end);
  /**
   * Returns whether `str` begins with `start`.
   */
  bool STR_StartsWith(StrArg str, StrArg start);
  /**
   * Returns whether `str` ends with `end` using ASCII case-insensitive
   * comparison.
   */
  bool STR_EndsWithNoCase(StrArg str, StrArg end);
  /**
   * Returns whether `str` begins with `start` using ASCII case-insensitive
   * comparison.
   */
  bool STR_StartsWithNoCase(StrArg str, StrArg start);
  bool STR_EqualsNoCaseN(StrArg lhs, StrArg rhs, std::size_t count);
  int STR_CompareNoCase(StrArg lhs, StrArg rhs);
  /**
   * Added in our engine implementation (dedicated-server plan WPL.15): the order NTFS keeps a directory's names in.
   */
  [[nodiscard]] bool STR_FileNameOrderLess(StrArg lhs, StrArg rhs) noexcept;
  bool STR_ContainsNoCase(StrArg str, StrArg needle);
  bool STR_EqualsNoCase(StrArg lhs, StrArg rhs);
  /**
   * Returns whether `str` matches Lua/C identifier rules:
   * first char `[A-Za-z_]`, remaining chars `[A-Za-z0-9_]*`.
   */
  bool STR_IsIdent(StrArg str);
  /**
   * Replaces every occurrence of `what` in `str` with `with` while `unk` is
   * non-zero, returning the number of replacements performed.
   */
  int STR_Replace(fa::string& str, StrArg what, StrArg with, unsigned int unk);
  int STR_ParseUInt32(StrArg str);
  int STR_Xtoi(StrArg str);
  bool STR_IsAsciiWhitespace(char ch);
  /**
   * Evaluates wildcard matching in case-sensitive mode.
   */
  bool STR_MatchWildcard(StrArg, StrArg);
  bool STR_MatchWildcard(StrArg, StrArg, bool caseSensitive);
  /**
   * Evaluates wildcard-prefix validity in default case-sensitive mode.
   */
  bool STR_WildcardValidPrefix(StrArg prefix, StrArg pattern);
  bool STR_WildcardValidPrefix(StrArg, StrArg, bool caseSensitive);

  fa::string STR_GetWhitespaceCharacters();
  /**
   * Returns `str` without its trailing `chr` delimiter (or without the last
   * character when `chr==0`).
   */
  fa::string STR_Chop(StrArg str, char chr);
  fa::string STR_ToLower(StrArg str);
  /**
   * Returns one uppercase ASCII copy of `str`.
   */
  fa::string STR_ToUpper(StrArg str);
  void STR_NormalizeFilenameLowerSlash(fa::string& inOut);
  void STR_NormalizeFilenameLowerSlash(std::string& inOut);

  /**
   * Initializes destination string storage and canonicalizes one filename/path
   * (lowercase + separator normalization).
   */
  fa::string* STR_InitFilename(fa::string* out, StrArg in);
  fa::string* STR_SetFilename(fa::string* out, StrArg in);

  /**
   * Copies one filename string through the filename canonicalization lane.
   */
  fa::string* STR_CopyFilename(fa::string* out, const fa::string* filename);

  /**
   * Lowercases one path and normalizes `/` separators to `\\`.
   */
  void STR_CanonizeFilename(fa::string* out, StrArg in);
  /**
   * Trims leading/trailing ASCII whitespace (`' '`, `'\t'`, `'\r'`, `'\n'`)
   * from one input C-string and returns the trimmed copy.
   */
  fa::string STR_TrimWhitespace(StrArg str);

  /**
   * Starts one varargs lane at `fmt` and forwards formatting through `STR_Va`.
   */
  fa::string STR_Printf(const char* fmt, ...);

  /**
   * Formats one vararg message into stack buffer first, then grows a dynamic
   * buffer until `_vsnprintf` succeeds.
   */
  fa::string STR_Va(const char*& fmt, va_list va);
} // namespace scfa

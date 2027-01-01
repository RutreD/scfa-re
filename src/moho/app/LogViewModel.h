// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation: the Moho Log window's text positions, selection, soft wrap, caret moves,
// error-block grouping and filter matching, kept free of ImGui so tests can call them.

#include <algorithm>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace moho
{
  struct LogTextPos
  {
    std::size_t line = 0;
    std::size_t byte = 0;

    [[nodiscard]] friend bool operator==(const LogTextPos&, const LogTextPos&) noexcept = default;
    [[nodiscard]] friend auto operator<=>(const LogTextPos&, const LogTextPos&) noexcept = default;
  };

  struct LogTextRange
  {
    LogTextPos start{};
    LogTextPos end{};
  };

  struct WrappedLogRow
  {
    std::size_t logicalLine = 0;
    std::size_t byteStart = 0;
    std::size_t byteEnd = 0;
    bool isLastSegment = true;
  };

  enum class LogSelectionDragMode : std::uint8_t
  {
    Character = 0,
    Word = 1,
    Line = 2,
  };

  [[nodiscard]] constexpr std::size_t Utf8CharLength(
    const unsigned char leadByte
  ) noexcept
  {
    if (leadByte < 0x80u) {
      return 1uz;
    }
    if ((leadByte & 0xE0u) == 0xC0u) {
      return 2uz;
    }
    if ((leadByte & 0xF0u) == 0xE0u) {
      return 3uz;
    }
    if ((leadByte & 0xF8u) == 0xF0u) {
      return 4uz;
    }
    return 1uz;
  }

  [[nodiscard]] inline std::size_t ClampToUtf8Boundary(
    const std::string_view text,
    std::size_t offset
  ) noexcept
  {
    if (offset >= text.size()) {
      return text.size();
    }
    while (offset > 0uz && (static_cast<unsigned char>(text[offset]) & 0xC0u) == 0x80u) {
      --offset;
    }
    return offset;
  }

  template <typename MeasurePrefixFn>
  [[nodiscard]] inline std::size_t FindUtf8ByteOffsetAtX(
    const std::string_view line,
    const float targetX,
    MeasurePrefixFn&& measurePrefix
  )
  {
    if (line.empty() || targetX <= 0.0f) {
      return 0uz;
    }

    const float fullWidth = measurePrefix(line.size());
    if (targetX >= fullWidth) {
      return line.size();
    }

    std::vector<std::size_t> boundaries;
    boundaries.reserve(line.size() + 1uz);
    boundaries.push_back(0uz);
    for (std::size_t pos = 0uz; pos < line.size();) {
      const std::size_t step = Utf8CharLength(static_cast<unsigned char>(line[pos]));
      pos = (std::min)(pos + step, line.size());
      boundaries.push_back(pos);
    }

    std::size_t lo = 0uz;
    std::size_t hi = boundaries.size() - 1uz;
    while (hi - lo > 1uz) {
      const std::size_t mid = lo + (hi - lo) / 2uz;
      if (measurePrefix(boundaries[mid]) <= targetX) {
        lo = mid;
      } else {
        hi = mid;
      }
    }

    const float leftX = measurePrefix(boundaries[lo]);
    const float rightX = measurePrefix(boundaries[hi]);
    return (targetX - leftX <= rightX - targetX) ? boundaries[lo] : boundaries[hi];
  }

  namespace detail
  {
    enum class LogWordCharClass : std::uint8_t
    {
      Whitespace = 0,
      Word = 1,
      Punctuation = 2,
    };

    [[nodiscard]] constexpr LogWordCharClass ClassifyUtf8LeadByte(
      const unsigned char byte
    ) noexcept
    {
      if (byte == ' ' || byte == '\t' || byte == '\r' || byte == '\n') {
        return LogWordCharClass::Whitespace;
      }
      if (
        (byte >= '0' && byte <= '9') || (byte >= 'A' && byte <= 'Z') || (byte >= 'a' && byte <= 'z') || byte == '_' ||
        byte >= 0x80u
      ) {
        return LogWordCharClass::Word;
      }
      return LogWordCharClass::Punctuation;
    }
  } // namespace detail

  [[nodiscard]] inline std::pair<std::size_t, std::size_t> FindWordBoundsUtf8(
    const std::string_view line,
    const std::size_t byteOffset
  ) noexcept
  {
    if (line.empty()) {
      return {0uz, 0uz};
    }

    std::size_t pos = ClampToUtf8Boundary(line, byteOffset);
    if (pos == line.size()) {
      pos = ClampToUtf8Boundary(line, pos - 1uz);
    }

    const detail::LogWordCharClass targetClass = detail::ClassifyUtf8LeadByte(static_cast<unsigned char>(line[pos]));

    std::size_t start = pos;
    while (start > 0uz) {
      const std::size_t prev = ClampToUtf8Boundary(line, start - 1uz);
      if (detail::ClassifyUtf8LeadByte(static_cast<unsigned char>(line[prev])) != targetClass) {
        break;
      }
      start = prev;
    }

    std::size_t end = pos;
    while (end < line.size()) {
      const unsigned char lead = static_cast<unsigned char>(line[end]);
      if (detail::ClassifyUtf8LeadByte(lead) != targetClass) {
        break;
      }
      const std::size_t step = Utf8CharLength(lead);
      end = (std::min)(end + step, line.size());
    }

    return {start, end};
  }

  class LogTextSelection
  {
  public:
    void Clear() noexcept
    {
      mHasCaret = false;
      mAnchor = {};
      mCursor = {};
    }

    [[nodiscard]] bool HasCaret() const noexcept
    {
      return mHasCaret;
    }

    [[nodiscard]] bool HasSelection() const noexcept
    {
      return mHasCaret && mAnchor != mCursor;
    }

    [[nodiscard]] LogTextPos Anchor() const noexcept
    {
      return mAnchor;
    }

    [[nodiscard]] LogTextPos Cursor() const noexcept
    {
      return mCursor;
    }

    [[nodiscard]] LogTextRange OrderedRange() const noexcept
    {
      if (mAnchor <= mCursor) {
        return {mAnchor, mCursor};
      }
      return {mCursor, mAnchor};
    }

    void SetCaret(
      const LogTextPos pos
    ) noexcept
    {
      mHasCaret = true;
      mAnchor = pos;
      mCursor = pos;
    }

    void SetRange(
      const LogTextPos anchor,
      const LogTextPos cursor
    ) noexcept
    {
      mHasCaret = true;
      mAnchor = anchor;
      mCursor = cursor;
    }

    void ExtendTo(
      const LogTextPos cursor
    ) noexcept
    {
      if (!mHasCaret) {
        SetCaret(cursor);
        return;
      }
      mCursor = cursor;
    }

    void SelectAll(
      const std::size_t lineCount,
      const std::size_t lastLineByteLength
    ) noexcept
    {
      if (lineCount == 0uz) {
        Clear();
        return;
      }
      SetRange(LogTextPos{0uz, 0uz}, LogTextPos{lineCount - 1uz, lastLineByteLength});
    }

    void AdjustForFrontTrim(
      const std::size_t droppedCount
    ) noexcept
    {
      if (!mHasCaret || droppedCount == 0uz) {
        return;
      }
      if (mAnchor.line < droppedCount && mCursor.line < droppedCount) {
        Clear();
        return;
      }

      const auto shiftPos = [droppedCount](LogTextPos& pos) noexcept {
        if (pos.line < droppedCount) {
          pos = LogTextPos{0uz, 0uz};
        } else {
          pos.line -= droppedCount;
        }
      };
      shiftPos(mAnchor);
      shiftPos(mCursor);
    }

    template <typename GetLineUtf8Fn>
    [[nodiscard]] std::string ExtractText(
      const std::size_t lineCount,
      GetLineUtf8Fn&& getLine
    ) const
    {
      if (!HasSelection() || lineCount == 0uz) {
        return {};
      }

      LogTextRange range = OrderedRange();
      if (range.start.line >= lineCount) {
        return {};
      }
      if (range.end.line >= lineCount) {
        range.end.line = lineCount - 1uz;
        range.end.byte = std::string_view(getLine(range.end.line)).size();
      }

      if (range.start.line == range.end.line) {
        const std::string_view line = getLine(range.start.line);
        const std::size_t startByte = ClampToUtf8Boundary(line, range.start.byte);
        const std::size_t endByte = ClampToUtf8Boundary(line, range.end.byte);
        if (startByte >= endByte) {
          return {};
        }
        return std::string(line.substr(startByte, endByte - startByte));
      }

      std::string out;
      const std::string_view firstLine = getLine(range.start.line);
      const std::size_t firstStart = ClampToUtf8Boundary(firstLine, range.start.byte);
      out.append(firstLine.substr(firstStart));

      for (std::size_t lineIndex = range.start.line + 1uz; lineIndex < range.end.line; ++lineIndex) {
        out.push_back('\n');
        out.append(std::string_view(getLine(lineIndex)));
      }

      out.push_back('\n');
      const std::string_view lastLine = getLine(range.end.line);
      const std::size_t lastEnd = ClampToUtf8Boundary(lastLine, range.end.byte);
      out.append(lastLine.substr(0uz, lastEnd));

      return out;
    }

  private:
    bool mHasCaret = false;
    LogTextPos mAnchor{};
    LogTextPos mCursor{};
  };

  template <typename FindFitEndFn>
  inline void WrapLogLineUtf8(
    const std::size_t logicalLine,
    const std::string_view line,
    FindFitEndFn&& findFitEnd,
    std::vector<WrappedLogRow>& outRows
  )
  {
    if (line.empty()) {
      outRows.push_back(WrappedLogRow{logicalLine, 0uz, 0uz, true});
      return;
    }

    const auto hasNonWhitespace = [](const std::string_view slice) noexcept {
      return std::ranges::any_of(slice, [](const char ch) noexcept {
        return ch != ' ' && ch != '\t' && ch != '\r' && ch != '\n';
      });
    };

    std::size_t segStart = 0uz;
    while (segStart < line.size()) {
      const std::string_view rem = line.substr(segStart);
      std::size_t fitLen = findFitEnd(rem);
      if (fitLen >= rem.size()) {
        outRows.push_back(WrappedLogRow{logicalLine, segStart, line.size(), true});
        break;
      }

      if (fitLen == 0uz) {
        fitLen = (std::min)(Utf8CharLength(static_cast<unsigned char>(rem[0])), rem.size());
      } else {
        fitLen = ClampToUtf8Boundary(rem, fitLen);
        if (fitLen == 0uz) {
          fitLen = (std::min)(Utf8CharLength(static_cast<unsigned char>(rem[0])), rem.size());
        }
      }

      std::size_t breakLen = 0uz;
      for (std::size_t i = fitLen; i > 0uz; --i) {
        const char ch = rem[i - 1uz];
        if ((ch == ' ' || ch == '\t') && hasNonWhitespace(rem.substr(0uz, i))) {
          breakLen = i;
          break;
        }
      }
      if (breakLen == 0uz) {
        for (std::size_t i = fitLen; i > 0uz; --i) {
          const char ch = rem[i - 1uz];
          if (
            (ch == '/' || ch == '\\' || ch == ',' || ch == ';' || ch == '-') && hasNonWhitespace(rem.substr(0uz, i))
          ) {
            breakLen = i;
            break;
          }
        }
      }
      if (breakLen == 0uz) {
        breakLen = fitLen;
      }

      const std::size_t segEnd = segStart + breakLen;
      outRows.push_back(WrappedLogRow{logicalLine, segStart, segEnd, segEnd == line.size()});
      segStart = segEnd;
    }
  }

  [[nodiscard]] inline std::size_t FindVisualRowForPos(
    const std::vector<WrappedLogRow>& rows,
    const LogTextPos pos,
    const bool preferEndOfWrappedRow = false
  ) noexcept
  {
    if (rows.empty()) {
      return 0uz;
    }
    auto it = std::ranges::lower_bound(rows, pos.line, {}, &WrappedLogRow::logicalLine);
    if (it == rows.end()) {
      return rows.size() - 1uz;
    }
    if (it->logicalLine != pos.line) {
      return static_cast<std::size_t>(it - rows.begin());
    }
    while (it != rows.end() && it->logicalLine == pos.line) {
      const bool withinSegment = preferEndOfWrappedRow ? (pos.byte <= it->byteEnd) : (pos.byte < it->byteEnd);
      if (withinSegment || it->isLastSegment) {
        return static_cast<std::size_t>(it - rows.begin());
      }
      ++it;
    }
    return rows.size() - 1uz;
  }

  template <typename GetLineUtf8Fn>
  [[nodiscard]] inline LogTextPos MoveLeftCharUtf8(
    LogTextPos pos,
    const std::size_t lineCount,
    GetLineUtf8Fn&& getLine
  )
  {
    if (lineCount == 0uz) {
      return {};
    }
    if (pos.line >= lineCount) {
      pos.line = lineCount - 1uz;
      pos.byte = std::string_view(getLine(pos.line)).size();
    }
    const std::string_view line = getLine(pos.line);
    const std::size_t byte = ClampToUtf8Boundary(line, pos.byte);
    if (byte > 0uz) {
      return LogTextPos{pos.line, ClampToUtf8Boundary(line, byte - 1uz)};
    }
    if (pos.line == 0uz) {
      return LogTextPos{0uz, 0uz};
    }
    const std::size_t prevLine = pos.line - 1uz;
    return LogTextPos{prevLine, std::string_view(getLine(prevLine)).size()};
  }

  template <typename GetLineUtf8Fn>
  [[nodiscard]] inline LogTextPos MoveRightCharUtf8(
    LogTextPos pos,
    const std::size_t lineCount,
    GetLineUtf8Fn&& getLine
  )
  {
    if (lineCount == 0uz) {
      return {};
    }
    if (pos.line >= lineCount) {
      const std::size_t lastLine = lineCount - 1uz;
      return LogTextPos{lastLine, std::string_view(getLine(lastLine)).size()};
    }
    const std::string_view line = getLine(pos.line);
    const std::size_t byte = ClampToUtf8Boundary(line, pos.byte);
    if (byte < line.size()) {
      const std::size_t step = Utf8CharLength(static_cast<unsigned char>(line[byte]));
      return LogTextPos{pos.line, (std::min)(byte + step, line.size())};
    }
    if (pos.line + 1uz < lineCount) {
      return LogTextPos{pos.line + 1uz, 0uz};
    }
    return LogTextPos{pos.line, line.size()};
  }

  template <typename GetLineUtf8Fn>
  [[nodiscard]] inline LogTextPos MoveLeftWordUtf8(
    LogTextPos pos,
    const std::size_t lineCount,
    GetLineUtf8Fn&& getLine
  )
  {
    if (lineCount == 0uz) {
      return {};
    }
    if (pos.line >= lineCount) {
      pos.line = lineCount - 1uz;
      pos.byte = std::string_view(getLine(pos.line)).size();
    }
    const std::string_view line = getLine(pos.line);
    std::size_t byte = ClampToUtf8Boundary(line, pos.byte);
    if (byte == 0uz) {
      if (pos.line == 0uz) {
        return LogTextPos{0uz, 0uz};
      }
      const std::size_t prevLine = pos.line - 1uz;
      return LogTextPos{prevLine, std::string_view(getLine(prevLine)).size()};
    }

    while (byte > 0uz) {
      const std::size_t prev = ClampToUtf8Boundary(line, byte - 1uz);
      if (
        detail::ClassifyUtf8LeadByte(static_cast<unsigned char>(line[prev])) != detail::LogWordCharClass::Whitespace
      ) {
        break;
      }
      byte = prev;
    }

    if (byte > 0uz) {
      const std::size_t prev = ClampToUtf8Boundary(line, byte - 1uz);
      const detail::LogWordCharClass targetClass = detail::ClassifyUtf8LeadByte(static_cast<unsigned char>(line[prev]));
      byte = prev;
      while (byte > 0uz) {
        const std::size_t nextPrev = ClampToUtf8Boundary(line, byte - 1uz);
        if (detail::ClassifyUtf8LeadByte(static_cast<unsigned char>(line[nextPrev])) != targetClass) {
          break;
        }
        byte = nextPrev;
      }
    }

    return LogTextPos{pos.line, byte};
  }

  template <typename GetLineUtf8Fn>
  [[nodiscard]] inline LogTextPos MoveRightWordUtf8(
    LogTextPos pos,
    const std::size_t lineCount,
    GetLineUtf8Fn&& getLine
  )
  {
    if (lineCount == 0uz) {
      return {};
    }
    if (pos.line >= lineCount) {
      const std::size_t lastLine = lineCount - 1uz;
      return LogTextPos{lastLine, std::string_view(getLine(lastLine)).size()};
    }
    const std::string_view line = getLine(pos.line);
    std::size_t byte = ClampToUtf8Boundary(line, pos.byte);
    if (byte >= line.size()) {
      if (pos.line + 1uz < lineCount) {
        return LogTextPos{pos.line + 1uz, 0uz};
      }
      return LogTextPos{pos.line, line.size()};
    }

    const detail::LogWordCharClass firstClass = detail::ClassifyUtf8LeadByte(static_cast<unsigned char>(line[byte]));
    if (firstClass != detail::LogWordCharClass::Whitespace) {
      while (byte < line.size()) {
        const unsigned char lead = static_cast<unsigned char>(line[byte]);
        if (detail::ClassifyUtf8LeadByte(lead) != firstClass) {
          break;
        }
        byte = (std::min)(byte + Utf8CharLength(lead), line.size());
      }
    }

    while (byte < line.size()) {
      const unsigned char lead = static_cast<unsigned char>(line[byte]);
      if (detail::ClassifyUtf8LeadByte(lead) != detail::LogWordCharClass::Whitespace) {
        break;
      }
      byte = (std::min)(byte + Utf8CharLength(lead), line.size());
    }

    return LogTextPos{pos.line, byte};
  }

  [[nodiscard]] inline std::size_t CountUtf8Codepoints(
    const std::string_view text
  ) noexcept
  {
    std::size_t count = 0uz;
    for (std::size_t pos = 0uz; pos < text.size();) {
      pos = (std::min)(pos + Utf8CharLength(static_cast<unsigned char>(text[pos])), text.size());
      ++count;
    }
    return count;
  }

  struct LogSelectionStats
  {
    std::size_t lineCount = 0;
    std::size_t charCount = 0;
  };

  template <typename GetLineUtf8Fn>
  [[nodiscard]] inline LogSelectionStats ComputeSelectionStats(
    const LogTextSelection& sel,
    const std::size_t lineCount,
    GetLineUtf8Fn&& getLine
  )
  {
    if (!sel.HasSelection() || lineCount == 0uz) {
      return {};
    }

    LogTextRange range = sel.OrderedRange();
    if (range.start.line >= lineCount) {
      return {};
    }
    if (range.end.line >= lineCount) {
      range.end.line = lineCount - 1uz;
      range.end.byte = std::string_view(getLine(range.end.line)).size();
    }

    if (range.start.line == range.end.line) {
      const std::string_view line = getLine(range.start.line);
      const std::size_t startByte = ClampToUtf8Boundary(line, range.start.byte);
      const std::size_t endByte = ClampToUtf8Boundary(line, range.end.byte);
      if (startByte >= endByte) {
        return {};
      }
      return LogSelectionStats{1uz, CountUtf8Codepoints(line.substr(startByte, endByte - startByte))};
    }

    const std::string_view firstLine = getLine(range.start.line);
    const std::size_t firstStart = ClampToUtf8Boundary(firstLine, range.start.byte);
    std::size_t chars = CountUtf8Codepoints(firstLine.substr(firstStart));

    for (std::size_t lineIndex = range.start.line + 1uz; lineIndex < range.end.line; ++lineIndex) {
      chars += 1uz + CountUtf8Codepoints(std::string_view(getLine(lineIndex)));
    }

    const std::string_view lastLine = getLine(range.end.line);
    const std::size_t lastEnd = ClampToUtf8Boundary(lastLine, range.end.byte);
    chars += 1uz + CountUtf8Codepoints(lastLine.substr(0uz, lastEnd));

    return LogSelectionStats{range.end.line - range.start.line + 1uz, chars};
  }

  [[nodiscard]] inline std::string_view StripOptionalLogTimestamp(
    const std::string_view line
  ) noexcept
  {
    const auto isDigit = [](const char ch) noexcept {
      return ch >= '0' && ch <= '9';
    };
    if (
      line.size() >= 11uz && line[0] == '[' && isDigit(line[1]) && isDigit(line[2]) && line[3] == ':' &&
      isDigit(line[4]) && isDigit(line[5]) && line[6] == ':' && isDigit(line[7]) && isDigit(line[8]) &&
      line[9] == ']' && line[10] == ' '
    ) {
      return line.substr(11uz);
    }
    return line;
  }

  [[nodiscard]] inline std::string_view StripSeverityPrefix(
    std::string_view line
  ) noexcept
  {
    line = StripOptionalLogTimestamp(line);
    for (const std::string_view prefix : {"DEBUG: ", "INFO: ", "WARNING: ", "ERROR: "}) {
      if (line.starts_with(prefix)) {
        return line.substr(prefix.size());
      }
    }
    return line;
  }

  [[nodiscard]] inline bool IsTracebackHeaderLine(
    const std::string_view line
  ) noexcept
  {
    return StripSeverityPrefix(line).starts_with("stack traceback:");
  }

  [[nodiscard]] inline bool IsIndentedStackFrameLine(
    const std::string_view line
  ) noexcept
  {
    const std::string_view body = StripSeverityPrefix(line);
    return !body.empty() && (body[0] == '\t' || body.starts_with("  "));
  }

  template <typename GetLineCategoryFn, typename GetLineContinuationFn, typename GetLineUtf8Fn>
  [[nodiscard]] inline bool IsLineContinuationOfPrevious(
    const std::size_t index,
    GetLineCategoryFn&& getCategory,
    GetLineContinuationFn&& getIsContinuation,
    GetLineUtf8Fn&& getLine
  )
  {
    if (index == 0uz) {
      return false;
    }
    const std::uint32_t category = getCategory(index);
    if (getCategory(index - 1uz) != category) {
      return false;
    }
    if (getIsContinuation(index)) {
      return true;
    }
    const std::string_view current = getLine(index);
    if (IsTracebackHeaderLine(current)) {
      return true;
    }
    if (!IsIndentedStackFrameLine(current)) {
      return false;
    }

    for (std::size_t prev = index; prev > 0uz;) {
      --prev;
      if (getCategory(prev) != category) {
        return false;
      }
      const std::string_view prevText = getLine(prev);
      if (IsTracebackHeaderLine(prevText)) {
        return true;
      }
      if (!getIsContinuation(prev) && !IsIndentedStackFrameLine(prevText)) {
        return false;
      }
    }
    return false;
  }

  template <typename GetLineCategoryFn, typename GetLineContinuationFn, typename GetLineUtf8Fn>
  [[nodiscard]] inline std::pair<std::size_t, std::size_t> FindLogBlockRange(
    const std::size_t lineCount,
    std::size_t clickedLine,
    GetLineCategoryFn&& getCategory,
    GetLineContinuationFn&& getIsContinuation,
    GetLineUtf8Fn&& getLine
  )
  {
    if (lineCount == 0uz) {
      return {0uz, 0uz};
    }
    if (clickedLine >= lineCount) {
      clickedLine = lineCount - 1uz;
    }

    std::size_t start = clickedLine;
    while (start > 0uz && IsLineContinuationOfPrevious(start, getCategory, getIsContinuation, getLine)) {
      --start;
    }

    std::size_t end = clickedLine;
    while (end + 1uz < lineCount && IsLineContinuationOfPrevious(end + 1uz, getCategory, getIsContinuation, getLine)) {
      ++end;
    }

    return {start, end};
  }

  template <typename GetLineCategoryFn, typename GetLineContinuationFn, typename GetLineUtf8Fn>
  [[nodiscard]] inline bool IsSeverityBlockStart(
    const std::size_t index,
    const std::uint32_t targetCategory,
    GetLineCategoryFn&& getCategory,
    GetLineContinuationFn&& getIsContinuation,
    GetLineUtf8Fn&& getLine
  )
  {
    return getCategory(index) == targetCategory &&
      !IsLineContinuationOfPrevious(index, getCategory, getIsContinuation, getLine);
  }

  template <typename GetLineCategoryFn, typename GetLineContinuationFn, typename GetLineUtf8Fn>
  [[nodiscard]] inline std::optional<std::size_t> FindNextSeverityBlock(
    const std::size_t lineCount,
    std::size_t fromLine,
    const bool hasOrigin,
    const std::uint32_t targetCategory,
    const bool forward,
    GetLineCategoryFn&& getCategory,
    GetLineContinuationFn&& getIsContinuation,
    GetLineUtf8Fn&& getLine
  )
  {
    if (lineCount == 0uz) {
      return std::nullopt;
    }

    if (!hasOrigin) {
      for (std::size_t idx = lineCount; idx > 0uz;) {
        --idx;
        if (IsSeverityBlockStart(idx, targetCategory, getCategory, getIsContinuation, getLine)) {
          return idx;
        }
      }
      return std::nullopt;
    }

    if (fromLine >= lineCount) {
      fromLine = lineCount - 1uz;
    }

    if (forward) {
      for (std::size_t idx = fromLine + 1uz; idx < lineCount; ++idx) {
        if (IsSeverityBlockStart(idx, targetCategory, getCategory, getIsContinuation, getLine)) {
          return idx;
        }
      }
      for (std::size_t idx = 0uz; idx <= fromLine; ++idx) {
        if (IsSeverityBlockStart(idx, targetCategory, getCategory, getIsContinuation, getLine)) {
          return idx;
        }
      }
    } else {
      for (std::size_t idx = fromLine; idx > 0uz;) {
        --idx;
        if (IsSeverityBlockStart(idx, targetCategory, getCategory, getIsContinuation, getLine)) {
          return idx;
        }
      }
      for (std::size_t idx = lineCount; idx > fromLine;) {
        --idx;
        if (IsSeverityBlockStart(idx, targetCategory, getCategory, getIsContinuation, getLine)) {
          return idx;
        }
      }
    }

    return std::nullopt;
  }

  [[nodiscard]] inline std::string CollapseLogWhitespace(
    const std::string_view text
  )
  {
    std::string out;
    out.reserve(text.size());
    bool inWhitespace = true;
    for (const char ch : text) {
      const bool isWs = (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n');
      if (isWs) {
        if (!inWhitespace) {
          out.push_back(' ');
          inWhitespace = true;
        }
      } else {
        out.push_back(ch);
        inWhitespace = false;
      }
    }
    if (!out.empty() && out.back() == ' ') {
      out.pop_back();
    }
    return out;
  }

  /**
   * Appends `pending` to `history` and empties it; once the two pass `cap` together, first drops as many of the oldest
   * lines as it appends. Returns how many it appended: they are the last lines, and at the cap the size stays the same.
   */
  template <typename Lines>
  std::size_t MergeIntoCappedLog(
    Lines& history,
    Lines& pending,
    const std::size_t cap
  )
  {
    const std::size_t pendingCount = pending.size();
    if (history.size() + pendingCount > cap) {
      const std::size_t dropCount = (std::min)(history.size(), pendingCount);
      history.erase(history.begin(), history.begin() + static_cast<std::ptrdiff_t>(dropCount));
    }
    history.insert(history.end(), pending.begin(), pending.end());
    pending.clear();
    return pendingCount;
  }

  /**
   * The first of the last `unshown` lines of a history of `lineCount`; all of it when more weren't shown.
   */
  [[nodiscard]] constexpr std::size_t FirstUnshownLogLine(
    const std::size_t lineCount,
    const std::size_t unshown
  ) noexcept
  {
    return lineCount - (std::min)(unshown, lineCount);
  }

  [[nodiscard]] inline bool MatchesLogFilterNormalized(
    const std::string_view normalizedLowerFilter,
    const std::string_view lowerRawText,
    const std::string_view lowerDisplayText
  )
  {
    if (normalizedLowerFilter.empty()) {
      return true;
    }
    if (lowerRawText.contains(normalizedLowerFilter) || lowerDisplayText.contains(normalizedLowerFilter)) {
      return true;
    }
    return CollapseLogWhitespace(lowerDisplayText).contains(normalizedLowerFilter);
  }
} // namespace moho

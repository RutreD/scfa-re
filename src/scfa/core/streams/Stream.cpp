// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "Stream.h"
#include <algorithm>
#include <cstddef>
#include <cstdarg>
#include <cstring>

#include "scfa/core/utils/Global.h"
using namespace scfa;

namespace
{
  constexpr int kCarriageReturnByte = 13;
  constexpr int kLineFeedByte = 10;
  constexpr int kEndOfFileByte = -1;

  /**
   * The read-buffer fast path `TextReader`'s two read members both open with: take the next byte from the window when
   * one is there, otherwise go through the virtual `VirtRead` slot for a single byte.
   */
  [[nodiscard]] int ReadRawByte(
    Stream& stream
  )
  {
    if (stream.mReadHead != stream.mReadEnd) {
      const unsigned char value = static_cast<unsigned char>(*stream.mReadHead);
      ++stream.mReadHead;
      return static_cast<int>(value);
    }

    unsigned char value = 0;
    if (stream.VirtRead(reinterpret_cast<char*>(&value), 1U) == 1U) {
      return static_cast<int>(value);
    }

    return kEndOfFileByte;
  }

} // namespace

/**
 * Binds the reader to one stream and records the CR normalization mode.
 */
TextReader::TextReader(
  Stream* const stream,
  const bool normalizeCrAsLf
)
  : mStream(stream)
  , mNormalizeCrAsLf(normalizeCrAsLf)
{}

/**
 * Reads one byte and, when normalizing, reports a CR as an LF: the LF of a
 * CR/LF pair is consumed, anything else is ungot so the next read sees it.
 */
int TextReader::ReadByte()
{
  const int value = ReadRawByte(*mStream);
  if (!mNormalizeCrAsLf || value != kCarriageReturnByte) {
    return value;
  }

  const int trailing = ReadRawByte(*mStream);
  if (trailing != kLineFeedByte && trailing != kEndOfFileByte) {
    mStream->UnGetByte(trailing);
  }

  return kLineFeedByte;
}

/**
 * Reads one line, terminator included. See the header for the CR/LF decode
 * table; end of input ends the line without appending anything.
 */
fa::string TextReader::ReadLine()
{
  fa::string line;

  for (;;) {
    const int value = ReadRawByte(*mStream);
    if (value == kEndOfFileByte) {
      return line;
    }
    if (value == kCarriageReturnByte) {
      break;
    }

    line.append(1u, static_cast<char>(value));
    if (value == kLineFeedByte) {
      return line;
    }
  }

  // A CR: one more byte decides whether this was a CR/LF pair.
  const int trailing = ReadRawByte(*mStream);
  if (trailing == kLineFeedByte) {
    if (!mNormalizeCrAsLf) {
      line.append(1u, static_cast<char>(kCarriageReturnByte));
    }
    line.append(1u, static_cast<char>(kLineFeedByte));
    return line;
  }

  if (trailing != kEndOfFileByte) {
    mStream->UnGetByte(trailing);
  }

  line.append(1u, static_cast<char>(mNormalizeCrAsLf ? kLineFeedByte : kCarriageReturnByte));
  return line;
}

/**
 * Initializes stream read/write window pointers to null.
 */
Stream::Stream()
  : mReadStart(nullptr)
  , mReadHead(nullptr)
  , mReadEnd(nullptr)
  , mWriteStart(nullptr)
  , mWriteHead(nullptr)
  , mWriteEnd(nullptr)
{}

Stream::~Stream() = default;

/**
 * Constructs the standard "Unsupported stream operation." logic_error payload.
 */
Stream::UnsupportedOperation::UnsupportedOperation()
  : std::logic_error{std::string{"Stream operation not allowed."}}
{}

/**
 * Copy-constructs one unsupported-operation exception payload.
 */
Stream::UnsupportedOperation::UnsupportedOperation(
  const UnsupportedOperation& other
)
  : std::logic_error{other}
{}

/**
 * Tears down `UnsupportedOperation` logic-error payload storage and supports
 * scalar-delete dispatch.
 */
Stream::UnsupportedOperation::~UnsupportedOperation() = default;

/**
 * Default seek-position query lane throws UnsupportedOperation.
 */
std::uint64_t Stream::VirtTell(
  Mode
)
{
  throw UnsupportedOperation{};
}

/**
 * Default seek lane throws UnsupportedOperation.
 */
std::uint64_t Stream::VirtSeek(
  Mode,
  SeekOrigin,
  std::int64_t
)
{
  throw UnsupportedOperation{};
}

/**
 * Default read lane throws UnsupportedOperation.
 */
size_t Stream::VirtRead(
  char*,
  size_t
)
{
  throw UnsupportedOperation{};
}

/**
 * Default non-blocking read forwards to VirtRead.
 */
size_t Stream::VirtReadNonBlocking(
  char* buf,
  size_t len
)
{
  return VirtRead(buf, len);
}

/**
 * Default unget lane throws UnsupportedOperation.
 */
void Stream::VirtUnGetByte(
  int /*unknown*/
)
{
  throw UnsupportedOperation{};
}

/**
 * Default end-of-stream query returns false.
 */
bool Stream::VirtAtEnd()
{
  return false;
}

/**
 * Default write lane throws UnsupportedOperation.
 */
void Stream::VirtWrite(
  const char* /*data*/,
  size_t /*size*/
)
{
  throw UnsupportedOperation{};
}

/**
 * Default flush lane is a no-op.
 */
void Stream::VirtFlush() {}

/**
 * Default close lane is a no-op.
 */
void Stream::VirtClose(
  Mode
)
{}

/**
 * Non-virtual receive-lane seek wrapper that forwards to `VirtSeek` with
 * `ModeReceive`.
 */
std::uint64_t Stream::Seek(
  const SeekOrigin origin,
  const std::int64_t pos
)
{
  return VirtSeek(ModeReceive, origin, pos);
}

/**
 * Writes string bytes including trailing NUL via inline buffer or virtual write fallback.
 */
void Stream::Write(
  const fa::string& str
)
{
  Write(str.c_str(), str.size() + 1);
}

/**
 * Writes one byte span via inline buffer fast path or virtual write fallback.
 */
void Stream::Write(
  const void* const buf,
  const size_t size
)
{
  const auto* const bytes = static_cast<const char*>(buf);
  if (size > LeftToWrite()) {
    VirtWrite(bytes, size);
    return;
  }

  // Raw byte-stream IO through the read/write head.
  std::copy_n(bytes, size, mWriteHead);
  mWriteHead += size;
}

/**
 * Writes one NUL-terminated C-string including terminator.
 */
void Stream::Write(
  const char* buf
)
{
  const auto len = strlen(buf) + 1;
  Write(buf, len);
}

/**
 * Writes one 32-bit integer through inline-buffer fast path or virtual write fallback.
 */
void Stream::WriteInt32(
  const std::int32_t value
)
{
  Write(&value, sizeof(value));
}

/**
 * Calls `VirtClose(mode)` and converts any exception into a `false` return.
 */
bool Stream::CloseNoThrow(
  const Mode access
)
{
  try {
    VirtClose(access);
    return true;
  } catch (...) {
    return false;
  }
}

bool Stream::Close(
  const Mode access
)
{
  VirtClose(access);
  return true;
}

/**
 * Reads one byte span from inline read window or virtual read fallback.
 */
size_t Stream::Read(
  void* const buf,
  size_t size
)
{
  auto* const bytes = static_cast<char*>(buf);
  if (size > BytesRead()) {
    size = VirtRead(bytes, size);
  } else if (size) {
    // Raw byte-stream IO through the read/write head.
    std::copy_n(mReadHead, size, bytes);
    mReadHead += size;
  }
  return size;
}

/**
 * Rewinds one byte with value validation or delegates to virtual unget at read window boundary.
 */
void Stream::UnGetByte(
  const int value
)
{
  char* const readHead = mReadHead;
  if (readHead == mReadStart) {
    VirtUnGetByte(value);
    return;
  }

  const int previousValue = static_cast<unsigned char>(*(readHead - 1));
  if (value != previousValue) {
    throw std::invalid_argument("Wrong arguments for Stream::UnGetByte()");
  }

  mReadHead = readHead - 1;
}

/**
 * Reads one byte (buffer-fast-path or virtual fallback), rewinds it with
 * `UnGetByte`, and returns that byte value; returns `255` on EOF.
 */
int Stream::CheckByte()
{
  unsigned char value = 0;
  if (mReadHead == mReadEnd) {
    if (VirtRead(reinterpret_cast<char*>(&value), 1U) == 0U) {
      return 255;
    }
  } else {
    value = static_cast<unsigned char>(*mReadHead);
    ++mReadHead;
  }

  UnGetByte(static_cast<int>(value));
  return static_cast<int>(value);
}

void scfa::UnGetByteChecked(
  Stream& stream,
  const int value
)
{
  stream.UnGetByte(value);
}

size_t Stream::ReadNonBlocking(
  char* buf,
  size_t size
)
{
  if (size > BytesRead()) {
    size = VirtReadNonBlocking(buf, size);
  } else if (size) {
    // Raw byte-stream IO through the read/write head.
    std::copy_n(mReadHead, size, buf);
    mReadHead += size;
  }
  return size;
}

/**
 * Returns one byte from the stream read lane (inline buffer fast path or
 * virtual read fallback); returns `-1` when no byte is available.
 */
int Stream::GetByte()
{
  char* const readHead = mReadHead;
  if (readHead == mReadEnd) {
    unsigned char value = 0u;
    if (VirtRead(reinterpret_cast<char*>(&value), 1u) < 1u) {
      return -1;
    }
    return static_cast<int>(value);
  }

  const unsigned char value = static_cast<unsigned char>(*readHead);
  mReadHead = readHead + 1;
  return static_cast<int>(value);
}

/**
 * Initializes writer state around a target stream and configured line-ending mode.
 */
TextWriter::TextWriter(
  Stream* const stream,
  const int mode
)
  : mStream(stream)
  , mMode(mode)
  , mSawCarriageReturn(false)
{}

/**
 * Writes one byte to the stream write lane using inline-buffer fast path and
 * virtual write fallback when the inline window is full.
 */
char* TextWriter::WriteByte(
  const char value
)
{
  if (mStream->mWriteHead == mStream->mWriteEnd) {
    mStream->VirtWrite(&value, 1);
    return mStream->mWriteHead;
  }

  char* const writeLane = mStream->mWriteHead;
  *writeLane = value;
  ++mStream->mWriteHead;
  return writeLane;
}

/**
 * Emits one logical newline according to configured line-ending mode.
 */
void TextWriter::WriteNewline()
{
  switch (mMode) {
  case 0:
  case 1:
    WriteByte('\n');
    return;
  case 2:
    WriteByte('\r');
    WriteByte('\n');
    return;
  case 3:
    WriteByte('\r');
    return;
  default:
    HandleAssertFailure("invariant broken: Reached the supposably unreachable.", 40, __FILE__);
    return;
  }
}

/**
 * Writes one character with optional CR/LF normalization depending on writer mode.
 */
void TextWriter::WriteChar(
  const char value
)
{
  if (mMode == 0) {
    WriteByte(value);
    return;
  }

  if (value == '\n') {
    if (mSawCarriageReturn) {
      mSawCarriageReturn = false;
      return;
    }
    WriteNewline();
    return;
  }

  if (value == '\r') {
    mSawCarriageReturn = true;
    WriteNewline();
    return;
  }

  mSawCarriageReturn = false;
  WriteByte(value);
}

/**
 * Writes `length` bytes from `value` by forwarding each byte through
 * `WriteChar` normalization semantics.
 */
void TextWriter::WriteChars(
  const char* const value,
  const int length
)
{
  for (int index = 0; index < length; ++index) {
    WriteChar(value[index]);
  }
}

/**
 * Writes one NUL-terminated C-string through WriteChar normalization.
 */
void TextWriter::WriteCString(
  const char* value
)
{
  if (!value) {
    return;
  }

  for (char ch = *value; ch != '\0'; ch = *++value) {
    WriteChar(ch);
  }
}

/**
 * Writes one fa::string payload through WriteChar normalization.
 */
void TextWriter::WriteString(
  const fa::string& value
)
{
  const char* const raw = value.data();
  const std::size_t length = value.size();
  for (std::size_t i = 0; i < length; ++i) {
    WriteChar(raw[i]);
  }
}

/**
 * Formats one vararg message with STR_Va and writes it through this TextWriter.
 */
void TextWriter::Printf(
  const char* const format,
  ...
)
{
  va_list va;
  va_start(va, format);
  const char* formatRef = format;
  const fa::string rendered = STR_Va(formatRef, va);
  va_end(va);
  WriteString(rendered);
}

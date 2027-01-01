// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <cstdint>
#include <stdexcept>
#include <utility>

#include "scfa/core/containers/FastVector.h"
#include "scfa/core/containers/String.h"
#include "moho/net/INetConnection.h"

namespace scfa
{
  class Stream
  {
  public:
    class UnsupportedOperation : public std::logic_error
    {
    public:
      /**
       * Constructs the standard "unsupported stream operation" logic_error payload.
       */
      UnsupportedOperation();

      /**
       * Copy-constructs the unsupported-operation logic_error payload.
       */
      UnsupportedOperation(const UnsupportedOperation& other);

      /**
       * Tears down `UnsupportedOperation` logic-error payload storage and
       * supports scalar-delete dispatch.
       */
      ~UnsupportedOperation() override;
    };

    enum Mode
    {
      ModeNone = 0,
      ModeReceive = 1,
      ModeSend = 2,
      ModeBoth = 3,
    };

    enum SeekOrigin
    {
      OriginBegin = 0,
      OriginCurr = 1,
      OriginEnd = 2,
    };

  public:
    char* mReadStart;
    char* mReadHead;
    char* mReadEnd;
    char* mWriteStart;
    char* mWriteHead;
    char* mWriteEnd;

    virtual ~Stream();

    /**
     * Initializes stream read/write window pointers to null.
     */
    Stream();

    /**
     * Default seek-position query lane throws UnsupportedOperation.
     */
    virtual std::uint64_t VirtTell(Mode mode);

    /**
     * Default seek lane throws UnsupportedOperation.
     */
    virtual std::uint64_t VirtSeek(Mode mode, SeekOrigin orig, std::int64_t pos);

    /**
     * Default read lane throws UnsupportedOperation.
     */
    virtual size_t VirtRead(char* buff, size_t len);

    /**
     * Default non-blocking read forwards to VirtRead.
     */
    virtual size_t VirtReadNonBlocking(char* buf, size_t len);

    /**
     * Default unget lane throws UnsupportedOperation.
     */
    virtual void VirtUnGetByte(int unknown);

    /**
     * Default end-of-stream query returns false.
     */
    virtual bool VirtAtEnd();

    /**
     * Default write lane throws UnsupportedOperation.
     */
    virtual void VirtWrite(const char* data, size_t size);

    /**
     * Default flush lane is a no-op.
     */
    virtual void VirtFlush();

    /**
     * Default close lane is a no-op.
     */
    virtual void VirtClose(Mode mode);

    /**
     * Non-virtual receive-lane seek wrapper that forwards to `VirtSeek`
     * with `ModeReceive`.
     */
    std::uint64_t Seek(SeekOrigin origin, std::int64_t pos);

    /**
     * NOTE: Inlined
     * @return
     */
    [[nodiscard]]
    bool CanRead() const
    {
      return mReadEnd != mReadHead;
    }

    /**
     * NOTE: Inlined
     * Bytes pending in the small inline input buffer.
     */
    [[nodiscard]]
    size_t BytesRead() const
    {
      return mReadEnd - mReadHead;
    }

    /**
     * NOTE: Inlined
     * @return
     */
    [[nodiscard]]
    bool CanWrite() const
    {
      return this->mWriteEnd != this->mWriteHead;
    }

    /**
     * NOTE: Inlined
     * @return
     */
    [[nodiscard]]
    size_t LeftToWrite() const
    {
      return mWriteEnd - mWriteHead;
    }

    /**
     * NOTE: Inlined
     * @return
     */
    [[nodiscard]]
    size_t BytesWritten() const
    {
      return mWriteHead - mWriteStart;
    }

    /**
     * Writes string bytes including trailing NUL through inline-buffer fast path or virtual write fallback.
     */
    void Write(const fa::string& str);

    /**
     * Writes one byte span through inline-buffer fast path or virtual write fallback.
     */
    void Write(const void* buf, size_t size);

    /**
     * Writes one NUL-terminated C-string including terminator.
     */
    void Write(const char* buf);

    /**
     * Writes one 32-bit integer through inline-buffer fast path or virtual
     * write fallback.
     */
    void WriteInt32(std::int32_t value);

    /**
     * Note: Custom function.
     *
     * Write any trivially-copyable non-pointer, non-enum value as raw bytes.
     * Endianness: bytes are emitted as-is (little-endian on x86).
     */
    template <class T>
      requires(std::is_trivially_copyable_v<T> && !std::is_pointer_v<T> && !std::is_enum_v<T>)
    void Write(
      const T& value
    )
    {
      Write(&value, sizeof(T));
    }

    /**
     * Note: Custom function.
     *
     * Write enum by its underlying integral type.
     */
    template <class E>
      requires std::is_enum_v<E>
    void Write(
      const E value
    )
    {
      const auto tmp = std::to_underlying(value);
      Write(&tmp, sizeof(tmp));
    }

    /**
     * Note: Custom function.
     *
     * Write fixed-size C array (e.g., byte blobs).
     */
    template <class T, std::size_t N>
      requires std::is_trivially_copyable_v<T>
    void Write(
      const T (&arr)[N]
    )
    {
      Write(arr, sizeof(arr));
    }

    /**
     * Calls `VirtClose(mode)` and returns `false` instead of throwing on any exception.
     */
    bool CloseNoThrow(Mode access);

    /**
     * NOTE: helper wrapper (no stable standalone symbol mapping).
     *
     * Calls `VirtClose(mode)` and returns true when no exception is thrown.
     */
    bool Close(Mode access);

    /**
     * Reads one byte span from inline read window or virtual read fallback.
     */
    size_t Read(void* buf, size_t size);

    /**
     * Rewinds one previously-read byte with validation, or delegates to virtual unget when at read window start.
     */
    void UnGetByte(int value);

    /**
     * Peeks one byte from stream read lane and restores stream cursor via
     * `UnGetByte`; returns `255` when no byte can be read.
     */
    int CheckByte();

    /**
     * NOTE: Inlined (e.g.)
     */
    size_t ReadNonBlocking(char* buf, size_t size);

    /**
     * NOTE: Inlined
     * @param vec
     */
    void Write(
      const core::FastVector<char>& vec
    )
    {
      Write(vec.start_, vec.Size());
    }

    /**
     * Returns one byte from the read window or virtual read fallback; returns
     * `-1` when no byte can be read.
     */
    int GetByte();
  };

  /**
   * Note: helper wrapper (no stable standalone symbol mapping).
   *
   * Performs checked single-byte unget via `Stream::UnGetByte`.
   */
  void UnGetByteChecked(Stream& stream, int value);

  /**
   * Line-oriented reader over a `Stream` - the read-side counterpart of
   * `TextWriter` below.
   *
   * `mNormalizeCrAsLf` decides what a bare CR and a CR/LF pair decode to:
   * set, both collapse to a single LF; clear, the CR is kept as written.
   *
   * Unlike `TextWriter`, which has three call sites.
   */
  class TextReader
  {
  public:
    /**
     * Binds the reader to one stream and records the CR normalization mode
     * (`ret 8`).
     */
    TextReader(Stream* stream, bool normalizeCrAsLf);

    /**
     * Reads one byte, and when normalizing, turns a CR into an LF -
     * swallowing the LF of a CR/LF pair and ungetting anything else.
     */
    [[nodiscard]] int ReadByte();

    /**
     * Accumulates bytes up to and including the line terminator and returns them. The terminator is kept in the result:
     * an LF is appended as-is, a CR/LF pair as LF alone when normalizing and as CR LF otherwise.
     */
    [[nodiscard]] fa::string ReadLine();

  private:
    Stream* mStream{};
    bool mNormalizeCrAsLf{};
  };

  class TextWriter
  {
  public:
    /**
     * Initializes writer state around a target stream and line-ending mode.
     */
    TextWriter(Stream* stream, int mode);

    /**
     * Emits one logical newline according to configured line-ending mode.
     */
    void WriteNewline();

    /**
     * Writes one character with optional CR/LF normalization.
     */
    void WriteChar(char value);

    /**
     * Writes `length` bytes from `value` by forwarding each byte through
     * `WriteChar` normalization semantics.
     */
    void WriteChars(const char* value, int length);

    /**
     * Writes one NUL-terminated C-string through WriteChar normalization.
     */
    void WriteCString(const char* value);

    /**
     * Writes one fa::string payload through WriteChar normalization.
     */
    void WriteString(const fa::string& value);

    /**
     * Formats one vararg message with STR_Va and writes it through this TextWriter.
     */
    void Printf(const char* format, ...);

  private:
    /**
     * Writes one byte through inline write-buffer fast path; when the buffer is
     * full it falls back to virtual slot `VirtWrite(&value, 1)`.
     */
    char* WriteByte(char value);

    Stream* mStream{};
    int mMode{};
    bool mSawCarriageReturn{};
  };
} // namespace scfa

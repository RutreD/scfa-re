// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <stdexcept>
#include <cstddef>
#include <cstdint>
#include <type_traits>

#include <memory>
#include "Stream.h"

namespace scfa
{
  class RType;

  /**
   * Lightweight shared view over a contiguous memory range [mBegin, mEnd).
   * Ownership is kept via boost::shared_ptr<T> (typically allocated as an array).
   * The view itself is non-owning; copying shares ownership of the same buffer.
   */
  template <class T>
  class MemBuffer
  {
    using type = T;

  public:
    std::shared_ptr<type> mData{};
    type* mBegin{nullptr};
    type* mEnd{nullptr};

    /**
     * Per-instantiation reflected-type cache (`scfa::MemBuffer<T>::sType`).
     * Populated lazily via `scfa::LookupRType(typeid(MemBuffer<T>))` the first
     * time a resource/prefetch factory resolves this buffer type. Not part of
     * the object layout (static), so the size asserts below are unaffected.
     */
    inline static scfa::RType* sType = nullptr;

    /**
     * Initializes one mem-buffer view as empty (null owner + null bounds).
     */
    MemBuffer() noexcept = default;

    /**
     * Performs one shallow copy of the mem-buffer payload lanes.
     */
    MemBuffer(const MemBuffer& cpy) noexcept = default;

    /**
     * Releases one shared ownership lane for the buffer/control block.
     */
    ~MemBuffer() noexcept = default;

    /**
     * Converting copy ctor (e.g. MemBuffer<char> -> MemBuffer<const char>).
     */
    template <class U>
      requires std::is_convertible_v<U*, type*>
    MemBuffer(
      const MemBuffer<U>& cpy
    ) noexcept
      : mData(cpy.mData)
      , mBegin(cpy.mBegin)
      , mEnd(cpy.mEnd)
    {}

    /**
     * Copies one shared owner lane and binds explicit begin/end pointers.
     */
    MemBuffer(
      std::shared_ptr<type> ptr,
      type* begin,
      type* end
    ) noexcept
      : mData{ptr}
      , mBegin{begin}
      , mEnd{end}
    {}

    /**
     * Copies one shared owner lane and sets view bounds to
     * `[ptr.get(), ptr.get() + len)`.
     */
    MemBuffer(
      std::shared_ptr<type> ptr,
      std::size_t len
    ) noexcept
      : mData{ptr}
      , mBegin{ptr.get()}
      , mEnd{ptr.get() + len}
    {}

    /**
     * Returns `mBegin + start` and throws `std::range_error` when
     * `[start, start + len)` crosses `mEnd`.
     */
    type* GetPtr(
      std::size_t start,
      std::size_t len
    ) const
    {
      type* const result = &mBegin[start];
      if (&result[len] > mEnd) {
        throw std::range_error("Out of range access in MemBuffer<>::GetPtr()");
      }
      return result;
    }

    /**
     * Creates one range-checked shared sub-view `[start, start + len)`.
     */
    MemBuffer SubBuffer(
      std::size_t start,
      std::size_t len
    ) const
    {
      type* b = GetPtr(start, len);
      type* e = GetPtr(start + len, 0);
      return MemBuffer{this->mData, b, e};
    }

    /**
     * Releases one retained shared owner and clears begin/end bounds.
     */
    void Reset() noexcept
    {
      this->mData.reset();
      this->mBegin = nullptr;
      this->mEnd = nullptr;
    }

    /**
     * Returns the element-count distance between end and begin lanes.
     */
    std::size_t Size() const noexcept
    {
      return static_cast<std::size_t>(mEnd - mBegin);
    }

    /**
     * boost::shared_ptr<T> Returns one shared owner that aliases this view's begin pointer while retaining the original
     * control block.
     */
    [[nodiscard]] std::shared_ptr<type> GetSharedPtr() const
    {
      if (!mData) {
        return {};
      }
      return std::shared_ptr<type>(mData, mBegin);
    }

    /**
     * Performs one shallow lane copy (shared owner + begin/end bounds).
     */
    MemBuffer& operator=(
      const MemBuffer& rhs
    ) noexcept
    {
      if (this == &rhs) {
        return *this;
      }

      mData = rhs.mData;
      mBegin = rhs.mBegin;
      mEnd = rhs.mEnd;
      return *this;
    }

    /**
     * Converting assignment (e.g. MemBuffer<char> -> MemBuffer<const char>).
     */
    template <class U>
      requires std::is_convertible_v<U*, type*>
    MemBuffer& operator=(
      const MemBuffer<U>& rhs
    ) noexcept
    {
      mData = rhs.mData;
      mBegin = rhs.mBegin;
      mEnd = rhs.mEnd;
      return *this;
    }

    /**
     * Implicit conversion to raw pointer (begin).
     */
    operator type*() noexcept
    {
      return mBegin;
    }
    operator const type*() const noexcept
    {
      return mBegin;
    }

    /**
     * Returns the begin-lane pointer for direct raw access.
     */
    type* data() noexcept
    {
      return mBegin;
    }
    const type* data() const noexcept
    {
      return mBegin;
    }

    /**
     * STL-like iterators.
     */
    type* begin() noexcept
    {
      return mBegin;
    }
    const type* begin() const noexcept
    {
      return mBegin;
    }
    type* end() noexcept
    {
      return mEnd;
    }
    const type* end() const noexcept
    {
      return mEnd;
    }

    /**
     * Unchecked element access.
     */
    type& operator[](
      std::size_t ind
    ) noexcept
    {
      return mBegin[ind];
    }
    const type& operator[](
      std::size_t ind
    ) const noexcept
    {
      return mBegin[ind];
    }
  };

  class MemBufferStream : public Stream
  {
  public:
    /**
     * Tears down output/input shared-buffer views, then runs Stream base destructor.
     */
    ~MemBufferStream() override;

    /**
     * Initializes a writable in-memory stream with a newly allocated backing buffer.
     */
    explicit MemBufferStream(unsigned int size);

    /**
     * Initializes a writable in-memory stream from caller-owned mutable storage and an initial logical length.
     */
    MemBufferStream(const MemBuffer<char>& input, unsigned int initialLength);

    /**
     * Initializes a read-only in-memory stream from caller-owned const storage and an initial logical length.
     */
    MemBufferStream(const MemBuffer<const char>& output, unsigned int initialLength = static_cast<unsigned int>(-1));

    /**
     * Returns current read/write offset based on mode (`ModeReceive` or `ModeSend`).
     */
    std::uint64_t VirtTell(Mode mode) override;

    /**
     * Seeks read/write cursors by mode and origin, growing writable storage and zero-filling gaps when needed.
     */
    std::uint64_t VirtSeek(Mode mode, SeekOrigin origin, std::int64_t pos) override;

    /**
     * Reads up to `len` bytes from current read cursor and advances the read cursor.
     */
    size_t VirtRead(char* buf, size_t len) override;

    /**
     * Throws when asked to unget beyond the start of the in-memory stream.
     */
    void VirtUnGetByte(int value) override;

    /**
     * Returns true when read cursor reaches the logical end.
     */
    bool VirtAtEnd() override;

    /**
     * Writes bytes to current write cursor, growing writable storage on demand.
     */
    void VirtWrite(const char* data, size_t size) override;

    /**
     * Promotes logical read-end to include pending writes.
     */
    void VirtFlush() override;

    /**
     * Returns the current logical length of the stream from the active
     * write window when present, otherwise from the read window.
     */
    unsigned int GetLength() const;

    /**
     * Returns one mutable buffer view for writable streams and throws on
     * immutable stream instances.
     */
    MemBuffer<char> GetBuffer() const;

    /**
     * Returns one immutable shared view over the stream output window.
     */
    MemBuffer<const char> GetConstBuffer() const;

  private:
    /**
     * Grows writable storage to satisfy `size`, preserving read/write cursor offsets.
     */
    void Resize(std::uint64_t size);

    void SyncReadEndWithWriteHead();

  public:
    MemBuffer<char> mInput{};
    MemBuffer<const char> mOutput{};
  };

  MemBuffer<char> AllocMemBuffer(std::size_t size);

  /**
   * Creates one owned immutable byte view by copying `size` bytes from `source`.
   */
  MemBuffer<const char> CopyMemBuffer(const void* source, std::size_t size);

  /**
   * Copies one immutable mem-buffer view into a new owned immutable byte view.
   */
  MemBuffer<char> CopyMemBuffer(const MemBuffer<const char>& source);

  /**
   * Loads one file into an owned immutable byte view; returns empty view on failure.
   */
  MemBuffer<const char> LoadFileToMemBuffer(const char* path);
} // namespace scfa

// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cassert>
#include <cstdint>
#include <cstring>
#include <ios>
#include <new>
#include <ostream>
#include <string_view>

namespace fa
{
#pragma pack(push, 4)
  struct string
  {
    union Bx
    {
      char* ptr;    // heap pointer when not in SSO
      char buf[16]; // SSO buffer (15 chars + NUL)
    } bx;

    uint32_t mySize; // length (not including NUL)
    uint32_t myRes;  // capacity (not including NUL); 15 in SSO

    static constexpr std::size_t maxCapGuard = (1u << 30);

    /**
     * Default ctor - empty SSO string.
     */
    string() noexcept
      : bx()
    {
      bx.buf[0] = '\0';
      mySize = 0;
      myRes = 15;
    }

    /**
     * Copy semantics, as MSVC8's basic_string has them: each string owns its own buffer. These have to exist now that
     * the converting constructors and the grow path allocate.
     */
    string(
      const string& other
    )
    {
      if (other.myRes == 15U && other.mySize <= 15U) {
        bx = other.bx;
        mySize = other.mySize;
        myRes = 15U;
      } else {
        CopySlow(other);
      }
    }

    string& operator=(
      const string& other
    )
    {
      if (myRes == 15U && other.myRes == 15U && other.mySize <= 15U) {
        bx = other.bx;
        mySize = other.mySize;
        return *this;
      }
      return AssignSlow(other);
    }

    /**
     * Releases the heap buffer, as MSVC8's `~basic_string` does with `_Tidy(true)`, and leaves a valid empty inline
     * string: `scoped_string`'s destructor has done the same just before, and a second run frees nothing.
     *
     * A string must not become trivially destructible: `fa::vector` skips the teardown of such elements, so every
     * `fa::vector<fa::string>` would leak its elements' buffers.
     */
    ~string() noexcept
    {
      if (myRes >= 0x10U && bx.ptr != nullptr) {
        ::operator delete(bx.ptr);
      }
      mySize = 0U;
      myRes = 15U;
      bx.buf[0] = '\0';
    }

    /**
     * Move semantics: transfer the buffer and leave the source an empty inline string, so ownership stays single and
     * nothing is copied.
     */
    string(
      string&& other
    ) noexcept
      : bx(other.bx)
      , mySize(other.mySize)
      , myRes(other.myRes)
    {
      other.bx.buf[0] = '\0';
      other.mySize = 0U;
      other.myRes = 15U;
    }

    string& operator=(
      string&& other
    ) noexcept
    {
      if (this == &other) {
        return *this;
      }

      // Release whatever this string owned before taking the source's buffer;
      // without this the displaced block would leak exactly as the copy
      // assignment used to.
      if (myRes >= 0x10U && bx.ptr != nullptr) {
        ::operator delete(bx.ptr);
      }

      bx = other.bx;
      mySize = other.mySize;
      myRes = other.myRes;
      other.bx.buf[0] = '\0';
      other.mySize = 0U;
      other.myRes = 15U;
      return *this;
    }

    /**
     * From C-string: copies, as MSVC8's own converting ctor does. Input of 15 characters or fewer lands in the inline
     * buffer, longer input gets its own heap block.
     */
    string(
      const char* s
    )
    {
      InitFrom(s, s != nullptr ? std::strlen(s) : 0U);
    }

    /**
     * From string_view: same copying policy as above.
     */
    explicit string(
      std::string_view sv
    )
    {
      InitFrom(sv.data(), sv.size());
    }

    /**
     * From pointer + length: same copying policy as above, always NUL
     * terminated.
     */
    explicit string(
      const char* p,
      std::size_t n
    )
    {
      InitFrom(p, p != nullptr ? n : 0U);
    }

    /**
     * From [first, last) pointer range.
     */
    explicit string(
      const char* first,
      const char* last
    )
      : string(first, (first && last && last >= first) ? static_cast<std::size_t>(last - first) : 0u)
    {}

    /**
     * Read-only pointer to character data (unsafe if the struct is invalid).
     * Use data_view() / try_view() helpers instead where possible.
     */
    [[nodiscard]]
    const char* raw_data_unsafe() const noexcept
    {
      // Every reader comes through here. What it reads is a string, or storage that is all zero (it reads as empty).
      assert((basic_sanity() || is_zeroed_()) && "fa::string read before it was built");
      // In MSVC8, SSO is indicated by myRes <= 15.
      return (myRes <= 15) ? bx.buf : bx.ptr;
    }

    /**
     * Mutable pointer to character data (unsafe if the struct is invalid).
     */
    [[nodiscard]]
    char* raw_data_mut_unsafe() noexcept
    {
      return (myRes <= 15) ? bx.buf : bx.ptr;
    }

    /**
     * SSO predicate.
     */
    [[nodiscard]]
    bool is_sso() const noexcept
    {
      return myRes <= 15;
    }

    /**
     * Conservative sanity checks to avoid wild reads: the length fits the capacity, the capacity is not absurd, an
     * inline string has MSVC8's fixed 15 and a heap string has a buffer.
     */
    [[nodiscard]]
    bool basic_sanity() const noexcept
    {
      if (mySize > myRes || myRes > maxCapGuard) {
        return false;
      }
      return is_sso() ? myRes == 15U : bx.ptr != nullptr;
    }

    /**
     * ReSharper disable once IdentifierTypo
     */
    static constexpr std::size_t npos = static_cast<std::size_t>(-1);

    /**
     * size() - number of characters, excluding NULL
     */
    [[nodiscard]]
    std::size_t size() const noexcept
    {
      return mySize;
    }

    /**
     * capacity() - maximum storable chars without reallocation
     */
    [[nodiscard]]
    std::size_t capacity() const noexcept
    {
      return myRes;
    }

    /**
     * empty() - true if size() == 0
     */
    [[nodiscard]]
    bool empty() const noexcept
    {
      return mySize == 0;
    }

    /**
     * data() / c_str() - pointer to char buffer (always NULL-terminated)
     */
    [[nodiscard]]
    const char* data() const noexcept
    {
      return raw_data_unsafe();
    }

    [[nodiscard]]
    const char* c_str() const noexcept
    {
      return raw_data_unsafe();
    }

    /**
     * view() - lightweight std::string_view over the buffer
     */
    [[nodiscard]]
    std::string_view view() const noexcept
    {
      return {raw_data_unsafe(), mySize};
    }

    /**
     * Case-insensitive ASCII equality against a string view.
     */
    [[nodiscard]]
    bool equals_no_case(std::string_view rhs) const noexcept;

    /**
     * Case-insensitive ASCII equality against a C-string (nullptr => empty).
     */
    [[nodiscard]]
    bool equals_no_case(
      const char* rhs
    ) const noexcept
    {
      return equals_no_case(std::string_view(rhs ? rhs : ""));
    }

    /**
     * clear() - in-place: sets size to 0 and writes terminal NULL
     */
    void clear() noexcept
    {
      if (!basic_sanity()) {
        return;
      }
      raw_data_mut_unsafe()[0] = '\0';
      mySize = 0;
    }

    /**
     * VC8 xstring-style storage reset helper (`_Tidy` equivalent).
     * If `built` is true and the string is in heap mode, releases the heap buffer.
     */
    void tidy(
      const bool built = true,
      const uint32_t newSize = 0U
    ) noexcept
    {
      if (built && myRes >= 0x10U) {
        TidyHeap(newSize);
        return;
      }
      mySize = newSize;
      myRes = 15U;
      bx.buf[newSize] = '\0';
    }

    /**
     * Owning assignment helper for paths that require VC8-like "copy into owned
     * storage" semantics.
     */
    void assign_owned(std::string_view value);
    void assign_owned(const char* value);

    /**
     * Strong-guarantee owning assignment for MSVC8 paths whose original `basic_string::assign` allocates before
     * releasing the old buffer and propagates allocation/length failures.
     */
    void assign_owned_strong(std::string_view value);
    void assign_owned_strong(const char* value);

    /**
     * resize(newSize, ch) - grows the buffer when needed.
     */
    bool resize(std::size_t newSize, char ch = '\0');

    /**
     * append(ptr,len) - grows the buffer when needed. The source may lie
     * inside this string.
     */
    bool append(
      const char* s,
      const std::size_t n
    )
    {
      if (s != nullptr && basic_sanity() && n <= static_cast<std::size_t>(myRes) - mySize) {
        char* const p = raw_data_mut_unsafe();
        std::memmove(p + mySize, s, n);
        mySize += static_cast<uint32_t>(n);
        p[mySize] = '\0';
        return true;
      }
      return AppendSlow(s, n);
    }

    /**
     * append(string_view)
     */
    bool append(
      const std::string_view sv
    )
    {
      return append(sv.data(), sv.size());
    }

    /**
     * append(count, ch) - grows the buffer when needed.
     */
    bool append(
      const std::size_t count,
      const char ch
    )
    {
      if (basic_sanity() && count <= static_cast<std::size_t>(myRes) - mySize) {
        char* const p = raw_data_mut_unsafe();
        std::memset(p + mySize, static_cast<unsigned char>(ch), count);
        mySize += static_cast<uint32_t>(count);
        p[mySize] = '\0';
        return true;
      }
      return AppendSlow(count, ch);
    }

    /**
     * push_back
     */
    bool push_back(
      const char ch
    )
    {
      return append(1uz, ch);
    }

    /**
     * reserve(newCap) - grows the buffer to hold at least `newCap`
     * characters. Never shrinks, matching MSVC8.
     */
    void reserve(std::size_t newCap);

    /**
     * find(char, pos) - naive scan; returns npos if not found
     */
    [[nodiscard]]
    std::size_t find(char ch, std::size_t pos = 0) const noexcept;

    /**
     * find(substr, pos) - naive search; returns npos if not found
     */
    [[nodiscard]]
    std::size_t find(std::string_view needle, std::size_t pos = 0) const noexcept;

    /**
     * find(const char* s, size_t pos, size_t n) - MSVC-compatible overload. Interprets `s[0 .. n-1]` as the needle.
     */
    [[nodiscard]]
    std::size_t find(const char* s, std::size_t pos, std::size_t n) const noexcept;

    /**
     * `std::string`'s C++20/23 membership tests, so engine code reads the same for both strings.
     */
    [[nodiscard]] bool starts_with(
      const std::string_view prefix
    ) const noexcept
    {
      return view().starts_with(prefix);
    }
    [[nodiscard]] bool starts_with(
      const char ch
    ) const noexcept
    {
      return view().starts_with(ch);
    }
    [[nodiscard]] bool ends_with(
      const std::string_view suffix
    ) const noexcept
    {
      return view().ends_with(suffix);
    }
    [[nodiscard]] bool ends_with(
      const char ch
    ) const noexcept
    {
      return view().ends_with(ch);
    }
    /**
     * Exactly `find(...) != npos`, the spelling it replaces (a string failing `basic_sanity` holds nothing).
     */
    [[nodiscard]] bool contains(
      const std::string_view needle
    ) const noexcept
    {
      return find(needle) != npos; // NOLINT(readability-container-contains): this is contains
    }
    [[nodiscard]] bool contains(
      const char ch
    ) const noexcept
    {
      return find(ch) != npos; // NOLINT(readability-container-contains): this is contains
    }

    /**
     * replace(pos, count, repl) - in-place only. Replaces range [pos, pos+count) with repl; returns false if size would
     * exceed capacity.
     */
    bool replace(std::size_t pos, std::size_t count, std::string_view repl);

    /**
     * operator[] - unchecked access (like MSVC of that era in Release)
     */
    char& operator[](
      const std::size_t i
    ) noexcept
    {
      return raw_data_mut_unsafe()[i];
    }
    const char& operator[](
      const std::size_t i
    ) const noexcept
    {
      return raw_data_unsafe()[i];
    }
    /**
     * Assign from C-string; in-place when it fits the current capacity,
     * otherwise through `assign_owned`, which takes a block of its own.
     */
    string& operator=(const char* s);

    /**
     * Implicit view conversion so that std::string can assign/append from us safely.
     */
    explicit operator std::string_view() const noexcept
    {
      return view();
    }

    /**
     * to_std() - copies content into std::string (owned, safe to grow)
     */
    [[nodiscard]]
    std::string to_std() const
    {
      return {data(), size()};
    }

    /**
     * Assign from a substring of another fa::string. Semantics modeled after MSVC8 std::string::assign(str, pos,
     * count), including its out-of-range behavior.
     */
    string& assign(const string& other, std::size_t pos, std::size_t count = npos);
    string& assign(
      std::size_t count,
      char ch
    )
    {
      (void)ensure_capacity(count); // before the old text goes: a refusal leaves it
      clear();
      (void)append(count, ch);
      return *this;
    }
    string& assign(
      const char* s
    )
    {
      return (*this = s);
    }

    /**
     * Resets this string to empty SSO state and assigns full contents from
     * another string.
     */
    string& reset_and_assign(const string& other);

    string& assign(const char* data, std::size_t size);

    string& erase(
      const std::size_t pos = 0,
      const std::size_t count = npos
    ) noexcept
    {
      if (!basic_sanity() || pos >= mySize) {
        return *this;
      }

      const std::size_t available = static_cast<std::size_t>(mySize) - pos;
      const std::size_t removeCount = (count == npos || count > available) ? available : count;
      if (removeCount == 0) {
        return *this;
      }

      char* const dst = raw_data_mut_unsafe();
      const std::size_t tailCount = available - removeCount;
      if (tailCount != 0) {
        std::memmove(dst + pos, dst + pos + removeCount, tailCount);
      }
      mySize = static_cast<uint32_t>(static_cast<std::size_t>(mySize) - removeCount);
      dst[mySize] = '\0';
      return *this;
    }

    /**
     * Return substring [from .. from+maxLen) as a new fa::string. Always a copy, which is what MSVC8's own
     * `basic_string::substr` is: `return basic_string(*this, off, count)`.
     */
    [[nodiscard]]
    string substr(
      const std::size_t from,
      const std::size_t maxLen = npos
    ) const noexcept
    {
      // Invalid source -> empty
      if (!basic_sanity()) {
        return string{};
      }

      // Clamp 'from' to size; if out of range -> empty
      if (from >= mySize) {
        return string{};
      }

      const std::size_t tail = static_cast<std::size_t>(mySize) - from;
      const std::size_t len = (maxLen == npos || maxLen > tail) ? tail : maxLen;

      // Fast empty
      if (len == 0) {
        return string{};
      }

      const char* src = raw_data_unsafe() + from;

      // The (ptr, len) constructor copies: inline below 16 characters,
      // its own heap block above.
      return string(src, len);
    }

    /**
     * Compare with another fa::string.
     */
    friend bool operator==(
      const string& a,
      const string& b
    ) noexcept
    {
      return eq_buf_(a.raw_data_unsafe(), a.mySize, b.raw_data_unsafe(), b.mySize);
    }

    /**
     * Compare with std::string_view (RHS).
     */
    friend bool operator==(
      const string& a,
      const std::string_view b
    ) noexcept
    {
      return eq_buf_(a.raw_data_unsafe(), a.mySize, b.data(), b.size());
    }

    /**
     * Compare with std::string_view (LHS).
     */
    friend bool operator==(
      const std::string_view a,
      const string& b
    ) noexcept
    {
      return b == a;
    }

    /**
     * Compare with C-string (RHS). Treats nullptr as empty.
     */
    friend bool operator==(
      const string& a,
      const char* b
    ) noexcept
    {
      if (!b)
        return a.empty();
      return eq_buf_(a.raw_data_unsafe(), a.mySize, b, std::char_traits<char>::length(b));
    }

    /**
     * Compare with C-string (LHS).
     */
    friend bool operator==(
      const char* a,
      const string& b
    ) noexcept
    {
      return b == a;
    }

    [[nodiscard]] int compare(
      std::string_view rhs
    ) const noexcept
    {
      const std::string_view lhs = view();
      const std::size_t shared = lhs.size() < rhs.size() ? lhs.size() : rhs.size();
      const int cmp = shared == 0 ? 0 : std::memcmp(lhs.data(), rhs.data(), shared);
      if (cmp != 0) {
        return cmp;
      }
      if (lhs.size() < rhs.size()) {
        return -1;
      }
      if (lhs.size() > rhs.size()) {
        return 1;
      }
      return 0;
    }

    [[nodiscard]] int compare(
      const char* rhs
    ) const noexcept
    {
      return compare(std::string_view(rhs ? rhs : ""));
    }

    [[nodiscard]] int compare(
      const std::size_t pos,
      const std::size_t count,
      const std::string_view rhs
    ) const noexcept
    {
      const std::string_view lhs = view();
      const std::size_t clampedPos = pos > lhs.size() ? lhs.size() : pos;
      const std::size_t lhsTail = lhs.size() - clampedPos;
      const std::size_t lhsCount = (count == npos || count > lhsTail) ? lhsTail : count;
      const std::string_view lhsSlice(lhs.data() + clampedPos, lhsCount);

      const std::size_t shared = lhsSlice.size() < rhs.size() ? lhsSlice.size() : rhs.size();
      const int cmp = shared == 0 ? 0 : std::memcmp(lhsSlice.data(), rhs.data(), shared);
      if (cmp != 0) {
        return cmp;
      }
      if (lhsSlice.size() < rhs.size()) {
        return -1;
      }
      if (lhsSlice.size() > rhs.size()) {
        return 1;
      }
      return 0;
    }

    [[nodiscard]] int compare(
      const std::size_t pos,
      const std::size_t count,
      const char* rhs,
      const std::size_t rhsCount
    ) const noexcept
    {
      if (rhs == nullptr) {
        return compare(pos, count, std::string_view());
      }
      return compare(pos, count, std::string_view(rhs, rhsCount));
    }

    [[nodiscard]] bool operator<(
      const string& rhs
    ) const noexcept
    {
      return compare(rhs.view()) < 0;
    }

    /**
     * string + string
     */
    [[nodiscard]] string operator+(const string& rhs) const;

    /**
     * string + std::string_view
     */
    [[nodiscard]] string operator+(std::string_view rhs) const;

    /**
     * string + C-string
     */
    [[nodiscard]] string operator+(const char* rhs) const;

    /**
     * operator+= appends in place.
     */
    string& operator+=(
      const string& rhs
    )
    {
      const std::string_view view = rhs.view();
      (void)append(view.data(), view.size());
      return *this;
    }

    string& operator+=(
      const char* rhs
    )
    {
      if (rhs != nullptr) {
        (void)append(rhs, std::strlen(rhs));
      }
      return *this;
    }

    string& operator+=(
      const char ch
    )
    {
      (void)push_back(ch);
      return *this;
    }

  private:
    /**
     * Constructor body: inline up to 15 characters, its own heap block above.
     */
    void InitFrom(
      const char* const p,
      const std::size_t n
    )
    {
      if (n <= 15U) {
        if (n != 0U) {
          std::memcpy(bx.buf, p, n);
        }
        bx.buf[n] = '\0';
        mySize = static_cast<uint32_t>(n);
        myRes = 15U;
        return;
      }
      InitHeap(p, n);
    }

    /**
     * Grows the capacity to at least `need` characters as MSVC8's string does: the request is rounded up with `| 15`,
     * and a growth by less than half becomes a growth by half.
     */
    bool ensure_capacity(std::size_t need);

    void InitHeap(const char* p, std::size_t n);
    void TidyHeap(uint32_t newSize) noexcept;
    void CopySlow(const string& other);
    string& AssignSlow(const string& other);
    bool AppendSlow(const char* s, std::size_t n);
    bool AppendSlow(std::size_t count, char ch);

    static unsigned char ascii_tolower_(
      unsigned char ch
    ) noexcept
    {
      return (ch >= static_cast<unsigned char>('A') && ch <= static_cast<unsigned char>('Z'))
        ? static_cast<unsigned char>(ch - static_cast<unsigned char>('A') + static_cast<unsigned char>('a'))
        : ch;
    }

    /**
     * Storage cleared as raw memory and never built: no size, no capacity, no first character.
     */
    [[nodiscard]] bool is_zeroed_() const noexcept
    {
      return mySize == 0U && myRes == 0U && bx.buf[0] == '\0';
    }

    static bool eq_buf_(
      const char* a,
      const std::size_t an,
      const char* b,
      const std::size_t bn
    ) noexcept
    {
      if (an != bn)
        return false;
      if (an == 0)
        return true;
      return std::memcmp(a, b, an) == 0;
    }
  };
#pragma pack(pop)

#pragma pack(push, 4)
  /**
   * Same-size form of `fa::string` whose assignment takes the new buffer
   * before it releases the old one and reports failures.
   */
  class scoped_string final : public string
  {
  public:
    scoped_string() noexcept = default;
    explicit scoped_string(const char* value);
    explicit scoped_string(std::string_view value);
    scoped_string(const string& other);
    scoped_string(const scoped_string& other);
    scoped_string(scoped_string&& other) noexcept;
    scoped_string& operator=(const string& other);
    scoped_string& operator=(const scoped_string& other);
    scoped_string& operator=(scoped_string&& other) noexcept;
    ~scoped_string();
  };
#pragma pack(pop)

} // namespace fa

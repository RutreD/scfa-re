// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "String.h"

#include <algorithm>
#include <cstring>
#include <functional>
#include <limits>
#include <new>
#include <stdexcept>
#include <utility>

/**
 * All three converting constructors copy, which is what MSVC8's `std::basic_string` does: short input goes in the
 * inline buffer, anything longer gets a heap block of its own.
 */
void fa::string::InitHeap(
  const char* const p,
  const std::size_t n
)
{
  const std::size_t size = std::min<std::size_t>(n, std::numeric_limits<uint32_t>::max());
  auto* const block = static_cast<char*>(::operator new(size + 1U));
  std::memcpy(block, p, size);
  block[size] = '\0';
  bx.ptr = block;
  mySize = static_cast<uint32_t>(size);
  myRes = static_cast<uint32_t>(size);
}

void fa::string::CopySlow(
  const string& other
)
{
  if (other.basic_sanity() && other.mySize > 15U) {
    InitHeap(other.bx.ptr, other.mySize);
    return;
  }
  // A short text in a block, or storage that is no string (it reads as empty).
  const std::size_t size = other.basic_sanity() ? other.mySize : 0U;
  if (size != 0U) {
    std::memcpy(bx.buf, other.bx.ptr, size);
  }
  bx.buf[size] = '\0';
  mySize = static_cast<uint32_t>(size);
  myRes = 15U;
}

fa::string& fa::string::AssignSlow(
  const string& other
)
{
  if (this == &other) {
    return *this;
  }

  // Read the source before tidy() touches this object - self-overlapping
  // buffers would otherwise be freed mid-copy.
  if (!other.basic_sanity() || other.mySize == 0U) {
    assign_owned(std::string_view{});
    return *this;
  }

  // What fits goes into the storage this string has, as MSVC8's assign does; a longer text gets a block of its size.
  return assign(other.raw_data_unsafe(), other.mySize);
}

/**
 * Resets string storage to SSO lane and optionally preserves `newSize` bytes from the old heap buffer before freeing
 * it.
 */
void fa::string::TidyHeap(
  const uint32_t newSize
) noexcept
{
  char* const oldHeap = bx.ptr;
  if (oldHeap != nullptr) {
    if (newSize != 0U) {
      (void)memcpy_s(&bx, 0x10U, oldHeap, newSize);
    }
    ::operator delete(oldHeap);
  }

  mySize = newSize;
  myRes = 15U;
  // Binary lane writes trailing NUL directly in inline storage.
  bx.buf[newSize] = '\0';
}

namespace
{
  [[noreturn]] void ThrowStringTooLong()
  {
    throw std::length_error("string overlong");
  }

  [[noreturn]] void ThrowInvalidStringPosition()
  {
    throw std::out_of_range("string offset not valid");
  }

  /**
   * `a` followed by `b`; the room for both is taken at once.
   */
  [[nodiscard]] fa::string Concat(
    const std::string_view a,
    const std::string_view b
  )
  {
    fa::string out;
    out.reserve(a.size() + b.size());
    (void)out.append(a.data(), a.size());
    (void)out.append(b.data(), b.size());
    return out;
  }

  /**
   * Whether `p` points into `[first, last]`.
   */
  [[nodiscard]] bool PointsInto(
    const char* const p,
    const char* const first,
    const char* const last
  ) noexcept
  {
    return !std::less<const char*>{}(p, first) && !std::less<const char*>{}(last, p);
  }
} // namespace

void fa::string::assign_owned(
  const std::string_view value
)
{
  // A piece of this string: it moves to the front of the block it stands in. Releasing the block first, as below,
  // would leave nothing to copy from.
  if (basic_sanity() && value.size() <= mySize) {
    char* const current = raw_data_mut_unsafe();
    if (PointsInto(value.data(), current, current + (mySize - value.size()))) {
      std::memmove(current, value.data(), value.size());
      mySize = static_cast<uint32_t>(value.size());
      current[mySize] = '\0';
      return;
    }
  }

  const std::size_t boundedSize =
    std::min<std::size_t>(value.size(), static_cast<std::size_t>(std::numeric_limits<uint32_t>::max()));

  if (boundedSize <= 15U) {
    tidy(true, 0U);
    if (boundedSize != 0U) {
      std::copy_n(value.data(), boundedSize, bx.buf);
    }
    myRes = 15U;
    mySize = static_cast<uint32_t>(boundedSize);
    bx.buf[boundedSize] = '\0';
    return;
  }

  auto* const ownedBuffer = static_cast<char*>(::operator new(boundedSize + 1U));
  std::copy_n(value.data(), boundedSize, ownedBuffer);
  ownedBuffer[boundedSize] = '\0';
  tidy(true, 0U); // behind the request: a text whose growth is refused keeps what it has

  bx.ptr = ownedBuffer;
  mySize = static_cast<uint32_t>(boundedSize);
  myRes = static_cast<uint32_t>(boundedSize);
}

void fa::string::assign_owned(
  const char* const value
)
{
  assign_owned(std::string_view(value ? value : ""));
}

void fa::string::assign_owned_strong(
  const std::string_view value
)
{
  if (value.size() > maxCapGuard) {
    ThrowStringTooLong();
  }

  if (value.size() <= 15U) {
    char inlineCopy[16]{};
    if (!value.empty()) {
      std::copy_n(value.data(), value.size(), inlineCopy);
    }

    tidy(true, 0U);
    if (!value.empty()) {
      std::copy_n(inlineCopy, value.size(), bx.buf);
    }
    mySize = static_cast<uint32_t>(value.size());
    myRes = 15U;
    bx.buf[mySize] = '\0';
    return;
  }

  auto* const replacement = static_cast<char*>(::operator new(value.size() + 1U));
  std::copy_n(value.data(), value.size(), replacement);
  replacement[value.size()] = '\0';

  tidy(true, 0U);
  bx.ptr = replacement;
  mySize = static_cast<uint32_t>(value.size());
  myRes = static_cast<uint32_t>(value.size());
}

void fa::string::assign_owned_strong(
  const char* const value
)
{
  assign_owned_strong(std::string_view(value ? value : ""));
}

fa::scoped_string::scoped_string(
  const char* const value
)
  : string()
{
  assign_owned_strong(value);
}

fa::scoped_string::scoped_string(
  const std::string_view value
)
  : string()
{
  assign_owned_strong(value);
}

fa::scoped_string::scoped_string(
  const string& other
)
  : string()
{
  assign_owned_strong(other.basic_sanity() ? other.view() : std::string_view{});
}

fa::scoped_string::scoped_string(
  const scoped_string& other
)
  : scoped_string(static_cast<const string&>(other))
{}

fa::scoped_string::scoped_string(
  scoped_string&& other
) noexcept
  : string(std::move(static_cast<string&>(other)))
{}

fa::scoped_string& fa::scoped_string::operator=(
  const string& other
)
{
  if (this != &other) {
    assign_owned_strong(other.basic_sanity() ? other.view() : std::string_view{});
  }
  return *this;
}

fa::scoped_string& fa::scoped_string::operator=(
  const scoped_string& other
)
{
  return operator=(static_cast<const string&>(other));
}

fa::scoped_string& fa::scoped_string::operator=(
  scoped_string&& other
) noexcept
{
  string::operator=(std::move(static_cast<string&>(other)));
  return *this;
}

fa::scoped_string::~scoped_string()
{
  tidy(true, 0U);
}

bool fa::string::equals_no_case(
  const std::string_view rhs
) const noexcept
{
  const bool sane = basic_sanity();
  const char* lhs = sane ? raw_data_unsafe() : "";
  const std::size_t lhsSize = sane ? mySize : 0u;

  if (lhsSize != rhs.size()) {
    return false;
  }

  for (std::size_t i = 0; i < lhsSize; ++i) {
    const auto lc = static_cast<unsigned char>(lhs[i]);
    const auto rc = static_cast<unsigned char>(rhs[i]);
    if (ascii_tolower_(lc) != ascii_tolower_(rc)) {
      return false;
    }
  }

  return true;
}

/**
 * MSVC8's `basic_string::_Copy`. The requested size is rounded up with `| 15` so the first heap block is a whole
 * allocation quantum, and a request that would grow the buffer by less than half is bumped to 1.5x instead.
 */
bool fa::string::ensure_capacity(
  const std::size_t need
)
{
  if (!basic_sanity()) {
    return false;
  }
  if (need <= myRes) {
    return true;
  }
  if (need > maxCapGuard) {
    return false;
  }

  std::size_t newCapacity = need | 15U;
  if (newCapacity > maxCapGuard) {
    newCapacity = need;
  } else if (newCapacity / 3U < myRes / 2U && myRes <= maxCapGuard - myRes / 2U) {
    newCapacity = static_cast<std::size_t>(myRes) + myRes / 2U;
  }

  auto* const grown = static_cast<char*>(::operator new(newCapacity + 1U));

  const char* const old = raw_data_unsafe();
  if (mySize != 0U) {
    std::copy_n(old, mySize, grown);
  }
  grown[mySize] = '\0';

  if (myRes >= 16U && bx.ptr != nullptr) {
    ::operator delete(bx.ptr);
  }

  bx.ptr = grown;
  myRes = static_cast<uint32_t>(newCapacity);
  return true;
}

bool fa::string::resize(
  const std::size_t newSize,
  const char ch
)
{
  if (!ensure_capacity(newSize)) {
    return false;
  }
  char* p = raw_data_mut_unsafe();
  if (newSize > mySize) {
    std::memset(p + mySize, static_cast<unsigned char>(ch), newSize - mySize);
  }
  mySize = newSize;
  p[mySize] = '\0';
  return true;
}

bool fa::string::AppendSlow(
  const char* s,
  const std::size_t n
)
{
  if (!basic_sanity() || s == nullptr) {
    return false;
  }
  if (n > (std::numeric_limits<uint32_t>::max)() - mySize) {
    return false;
  }
  if (n == 0) {
    return true;
  }

  // The grow below releases the old buffer, which `s` may point into.
  const char* const current = raw_data_unsafe();
  if (!std::less<const char*>{}(s, current) && !std::less<const char*>{}(current + mySize, s)) {
    const string source(s, n);
    return AppendSlow(source.raw_data_unsafe(), n);
  }

  if (!ensure_capacity(mySize + n)) {
    return false;
  }
  char* p = raw_data_mut_unsafe();
  std::copy_n(s, n, p + mySize);
  mySize += n;
  p[mySize] = '\0';
  return true;
}

bool fa::string::AppendSlow(
  const std::size_t count,
  const char ch
)
{
  if (!basic_sanity()) {
    return false;
  }
  if (count == 0) {
    return true;
  }
  if (count > std::numeric_limits<uint32_t>::max() - mySize) {
    return false;
  }
  if (!ensure_capacity(mySize + count)) {
    return false;
  }

  char* p = raw_data_mut_unsafe();
  std::memset(p + mySize, static_cast<unsigned char>(ch), count);
  mySize += static_cast<uint32_t>(count);
  p[mySize] = '\0';
  return true;
}

void fa::string::reserve(
  const std::size_t newCap
)
{
  // MSVC8's reserve never shrinks below the current size, and a request that
  // already fits is a no-op; ensure_capacity covers both.
  (void)ensure_capacity(newCap);
}

std::size_t fa::string::find(
  const char ch,
  const std::size_t pos
) const noexcept
{
  if (!basic_sanity() || pos > mySize) {
    return npos;
  }
  const char* const p = raw_data_unsafe();
  const void* const hit = (pos < mySize) ? std::memchr(p + pos, static_cast<unsigned char>(ch), mySize - pos) : nullptr;
  return hit != nullptr ? static_cast<std::size_t>(static_cast<const char*>(hit) - p) : npos;
}

std::size_t fa::string::find(
  const std::string_view needle,
  const std::size_t pos
) const noexcept
{
  if (!basic_sanity()) {
    return npos;
  }
  if (needle.empty()) {
    return (pos <= mySize) ? pos : npos;
  }
  if (needle.size() > mySize || pos > mySize - needle.size()) {
    return npos;
  }
  const char* hay = raw_data_unsafe();
  const char* nd = needle.data();
  const std::size_t n = needle.size();
  for (std::size_t i = pos; i + n <= mySize; ++i) {
    if (hay[i] == nd[0] && std::memcmp(hay + i, nd, n) == 0) {
      return i;
    }
  }
  return npos;
}

std::size_t fa::string::find(
  const char* s,
  const std::size_t pos,
  const std::size_t n
) const noexcept
{
  if (!basic_sanity()) {
    return npos;
  }
  if (n == 0) {
    return (pos <= mySize) ? pos : npos;
  }
  if (!s) {
    return npos;
  }
  if (n > mySize || pos > mySize - n) {
    return npos;
  }
  const char* hay = raw_data_unsafe();
  for (std::size_t i = pos; i + n <= mySize; ++i) {
    if (hay[i] == s[0] && std::memcmp(hay + i, s, n) == 0)
      return i;
  }
  return npos;
}

bool fa::string::replace(
  const std::size_t pos,
  std::size_t count,
  const std::string_view repl
)
{
  if (!basic_sanity()) {
    return false;
  }
  if (pos > mySize) {
    return false;
  }
  if (count > mySize - pos) {
    count = mySize - pos;
  }
  const std::size_t tail = mySize - (pos + count);
  const std::size_t newSize = mySize - count + repl.size();
  if (newSize > myRes) {
    // no growth
    return false;
  }
  char* p = raw_data_mut_unsafe();
  if (!repl.empty() && PointsInto(repl.data(), p, p + mySize)) {
    // A piece of this string: the tail's move below would shift it before it is read.
    const string copy(repl.data(), repl.size());
    return replace(pos, count, copy.view());
  }
  if (repl.size() != count) {
    // Move tail to its new position (use memmove for overlap)
    std::memmove(p + pos + repl.size(), p + pos + count, tail);
  }
  if (!repl.empty()) {
    std::copy_n(repl.data(), repl.size(), p + pos);
  }
  mySize = static_cast<uint32_t>(newSize);
  p[mySize] = '\0';
  return true;
}

fa::string& fa::string::operator=(
  const char* s
)
{
  // Accept nullptr as "clear"
  if (!s) {
    clear();
    return *this;
  }

  const std::size_t n = std::strlen(s);

  // If fits current capacity (including SSO), copy in-place and NUL-terminate.
  if (n <= myRes) {
    if (!basic_sanity()) {
      clear();
      return *this;
    }

    char* p = raw_data_mut_unsafe();
    if (n)
      std::memmove(p, s, n); // the source may be a piece of this string
    mySize = static_cast<uint32_t>(n);
    p[mySize] = '\0';
    return *this;
  }

  // Otherwise grow and copy, as MSVC8's assign does. This used to adopt the
  // caller's pointer and set myRes to its length, which marks the string
  // heap-backed to the rest of the class - so a later tidy() ran
  // ::operator delete over whatever was assigned. Every one of these was a
  // string literal: the console aliases' exit-time teardown freed read-only
  // data at process exit and took the engine allocator down with it.
  assign_owned(std::string_view(s, n));
  return *this;
}

/**
 * Reinitializes this string to empty SSO storage, then copies full source text. The reset is `tidy(true, 0)`, not a
 * bare header rewrite: overwriting `myRes` with 15 while a heap block was attached abandoned that block.
 */
fa::string& fa::string::reset_and_assign(
  const string& other
)
{
  if (this == &other) {
    return *this;
  }

  string fresh;
  (void)fresh.assign(other, 0U, npos);
  return *this = std::move(fresh);
}

fa::string& fa::string::assign(
  const string& other,
  std::size_t pos,
  const std::size_t count
)
{
  // Basic sanity checks: if source is bogus, clear destination.
  if (!other.basic_sanity()) {
    clear();
    return *this;
  }

  if (pos > other.mySize) {
    ThrowInvalidStringPosition();
  }

  const std::size_t remainder = static_cast<std::size_t>(other.mySize) - pos;
  std::size_t len = (count == npos || count > remainder) ? remainder : count;

  // Self-assign path (this == &other): turn into in-place substring.
  if (this == &other) {
    if (len == 0) {
      // Empty result
      raw_data_mut_unsafe()[0] = '\0';
      mySize = 0;
      return *this;
    }
    // Move [pos..pos+len) to the beginning; safe with memmove for overlap.
    char* d = raw_data_mut_unsafe();
    std::memmove(d, d + pos, len);
    d[len] = '\0';
    mySize = len;
    return *this;
  }

  // Non-self: fast empty case.
  if (len == 0) {
    raw_data_mut_unsafe()[0] = '\0';
    mySize = 0;
    return *this;
  }

  // Grow first, exactly as MSVC8's assign() does. Truncating to whatever
  // capacity happened to be there silently caps the result at 15 bytes for
  // any string still in its small buffer - which is how the preferences path
  // came out as "C:\Users\Draige".
  if (!ensure_capacity(len)) {
    assign_owned(other.view().substr(pos, len)); // storage that was never a string, or a text no string can hold
    return *this;
  }

  // Destination pointer, read after any reallocation.
  char* dst = raw_data_mut_unsafe();

  // Source pointer (to substring start). Taken after the grow too: `other`
  // is a different object here (the self-assign case returned above), so it
  // cannot have moved, but reading it late keeps the two in step.
  const char* src = other.raw_data_unsafe() + pos;

  std::memmove(dst, src, len);
  dst[len] = '\0';
  mySize = static_cast<uint32_t>(len);
  return *this;
}

fa::string& fa::string::assign(
  const char* data,
  const std::size_t size
)
{
  if (!data || size == 0) {
    clear();
    return *this;
  }

  if (basic_sanity()) {
    // What fits goes into the storage the string has, inline or its block, as MSVC8's assign does. The source may be
    // a piece of this string. Writing the inline buffer of a string that holds a block would lose the block.
    if (size <= myRes) {
      char* const p = raw_data_mut_unsafe();
      std::memmove(p, data, size);
      p[size] = '\0';
      mySize = static_cast<uint32_t>(size);
      return *this;
    }
  } else if (size <= 15) {
    // Storage that was never a string: nothing of it can be released.
    std::copy_n(data, size, bx.buf);
    bx.buf[size] = '\0';
    mySize = static_cast<uint32_t>(size);
    myRes = 15;
    return *this;
  }

  // Longer than the capacity, so no piece of this string: a block of its own.
  assign_owned(std::string_view(data, size));
  return *this;
}

fa::string fa::string::operator+(
  const string& rhs
) const
{
  return Concat(view(), rhs.view());
}

fa::string fa::string::operator+(
  const std::string_view rhs
) const
{
  return Concat(view(), rhs);
}

fa::string fa::string::operator+(
  const char* rhs
) const
{
  return Concat(view(), std::string_view(rhs ? rhs : ""));
}

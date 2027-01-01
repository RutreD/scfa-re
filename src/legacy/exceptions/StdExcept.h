// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <exception>

#include "legacy/containers/String.h" // fa::string

namespace fa
{
  /**
   * The modern `std::exception` is the same object as MSVC8's (vptr, then the
   * message pointer and the free flag, with the destructor and `what()` as its
   * two virtuals), and its `what()` falls back to the same "Unknown
   * exception". So this derives from it and adds nothing.
   *
   * A separate root let those errors past every `catch (const std::exception&)`
   * into `catch (...)`, where the message is lost.
   *
   * Only the default constructor is declared here. The CRT's other two - the
   * one that copies the message and sets the free flag, and the borrowing
   * `(const char*&, int)` overload - have no caller in the tree:
   * `runtime_error` keeps its text in its own string and leaves the base's
   * pointer null, which is the only form anything here constructs.
   */
  class exception : public std::exception
  {
  public:
    exception() noexcept = default;

    exception(const exception& other) noexcept = default;
    exception& operator=(const exception& other) noexcept = default;
    ~exception() override;
  };

  /**
   * The message-carrying layer of MSVC8's `<stdexcept>`, which unlike the
   * modern one keeps the text in an embedded `string` rather than a
   * refcounted handle. That is why this has to exist at all: anything
   * deriving from the modern `std::runtime_error` carries a different member.
   *
   * MSVC8 declares `logic_error` and `runtime_error` as two classes with
   * *identical* contents, differing only in their vtables. So this is one
   * template, and one instantiation per tag regenerates exactly those two
   * classes, each with its own vtable.
   */
  template <class TTag>
  class message_exception : public exception
  {
  public:
    /**
     * Runs the `exception` base constructor, then copies the message into the
     * embedded string.
     */
    explicit message_exception(
      const string& message
    ) noexcept
      : exception()
      , mStr(message)
    {}

    ~message_exception() override = default;

    /**
     * Answers from the embedded string rather than the base's borrowed
     * pointer, which is the whole point of this layer.
     */
    [[nodiscard]] const char* what() const noexcept override
    {
      return mStr.c_str();
    }

  private:
    string mStr; // the message, by value
  };

  /**
   * Tags that give each instantiation its own type and vtable, matching the
   * two classes MSVC8 declares separately.
   */
  struct logic_error_tag
  {};

  struct runtime_error_tag
  {};

  using logic_error = message_exception<logic_error_tag>;
  using runtime_error = message_exception<runtime_error_tag>;

  /**
   * mStr is the only member, so the sizes pin it between them. An offsetof
   * would say it more directly but cannot reach a private member.
   */
  static_assert(
    sizeof(runtime_error) == sizeof(exception) + sizeof(string),
    "fa::runtime_error must be its base plus exactly one string"
  );

  // The six leaves MSVC8 derives from these two - length_error, out_of_range,
  // invalid_argument and domain_error from logic_error, range_error and
  // overflow_error from runtime_error - add no members, only identity. They
  // are not declared here because nothing has been migrated onto them yet;
  // src still throws the modern std:: ones at ~140 sites, and moving
  // those is its own pass.
} // namespace fa

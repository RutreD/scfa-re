// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// What scfa_sampler (Main.cpp) counts: how often each thread was seen in each chain of calls, and what that says about
// its functions.
#pragma once

#include <cstdint>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace scfa::sampler
{
  /**
   * A number for each function name.
   */
  class Names
  {
  public:
    Names() = default;
    Names(const Names&) = delete;
    Names& operator=(const Names&) = delete;
    Names(Names&&) = default;
    Names& operator=(Names&&) = default;
    ~Names() = default;

    [[nodiscard]] std::uint32_t NumberOf(std::string_view name);

    [[nodiscard]] const std::string& operator[](
      const std::uint32_t number
    ) const
    {
      return *mNames[number];
    }

  private:
    std::unordered_map<std::string, std::uint32_t> mNumbers;
    std::vector<const std::string*> mNames; // the keys of mNumbers, which stay where they are
  };

  /**
   * The samples of one thread as a tree of calls, so that a chain costs memory once however often it is seen.
   */
  class Calls
  {
  public:
    struct Share
    {
      std::uint64_t self = 0;  // seen in the function itself
      std::uint64_t whole = 0; // and in what it calls
    };

    using Shares = std::map<std::uint32_t, Share>;

    static constexpr std::uint32_t kNoFunction = ~0U;

    /**
     * Counts a chain of functions, the outermost first.
     */
    void Add(std::span<const std::uint32_t> chain, std::uint64_t count = 1);
    void Add(const Calls& other);

    [[nodiscard]] std::uint64_t Samples() const noexcept
    {
      return mSamples;
    }

    [[nodiscard]] Shares Functions() const;

    /**
     * How the samples of `function` are divided: over the functions it calls, itself with what it does alone, or over
     * those that call it, kNoFunction where nobody does. Of a function that calls itself the outermost call counts.
     */
    [[nodiscard]] std::map<std::uint32_t, std::uint64_t> Under(std::uint32_t function) const;
    [[nodiscard]] std::map<std::uint32_t, std::uint64_t> Callers(std::uint32_t function) const;

    /**
     * A line for each chain: `head`, the functions and the count, as programs that draw flame graphs read it.
     */
    [[nodiscard]] std::string Folded(const Names& names, std::string_view head) const;

  private:
    // Above this many different calls (about 200 MB), a sample counts for the innermost call that is known.
    static constexpr std::size_t kMostCalls = std::size_t{1} << 22U;

    struct Call
    {
      std::uint32_t function;
      std::uint32_t caller; // its place in mCalls, or kNoFunction; a caller stands before what it calls
      std::uint64_t self;
    };

    [[nodiscard]] std::vector<std::uint64_t> Wholes() const;
    [[nodiscard]] bool IsOutermost(std::size_t call) const;

    std::vector<Call> mCalls;
    std::unordered_map<std::uint64_t, std::uint32_t> mPlaces; // by caller and function
    std::uint64_t mSamples = 0;
  };

  /**
   * What a run of the sampler leaves: the calls of each thread by its name.
   */
  struct Profile
  {
    Names names;
    std::map<std::string, Calls, std::less<>> threads;

    [[nodiscard]] std::string Folded() const;

    /**
     * Adds the lines of such a file and says which one is none, counted from 1, or 0.
     */
    std::size_t Read(std::string_view folded);
  };

  /**
   * Whether a thread waits in this function of Windows.
   */
  [[nodiscard]] bool IsWait(std::string_view function);

  /**
   * "main" or "sim" for the thread that runs the game's window or its simulation, or nothing.
   */
  [[nodiscard]] std::string_view RoleOf(const Names& names, const Calls& calls);

  /**
   * The `most` functions of a thread that it spends its time in, first by their own and then with what they call.
   */
  [[nodiscard]] std::string TopText(const Names& names, const Calls& calls, std::size_t most);

  /**
   * How the time of `function` is divided (see Calls::Under and Callers).
   */
  [[nodiscard]] std::string
  SplitText(Names& names, const Calls& calls, std::string_view function, bool callers, std::size_t most);
} // namespace scfa::sampler

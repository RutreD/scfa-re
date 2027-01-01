// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (issue #1415): what it means that the system gives no memory. A request gives its
// object, or it is refused, and a null pointer never stands for memory. The game ends at the refused request itself,
// with the number of bytes: a program that is refused a few hundred bytes gets the same answer at its next request, and
// no handler on the way can take the refusal for something else. What RefusableRequest names goes on without, and
// outside the simulation a large request is an error like any other (RefusalRule::kLarge). No system header.

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <new>
#include <type_traits>
#include <utility>

namespace scfa
{
  /**
   * What the game can do without. A new entry is a decision: everything else ends the game.
   */
  enum class RefusableRequest : std::uint8_t
  {
    PeerConnection,  ///< another computer's request to connect: it asks again
    ArchiveContent,  ///< a file unpacked from an archive: the archive is refused with a reason
    ThreadStart,     ///< a thread's start record: the start fails as the system's own can
    WorkAhead,       ///< a part of the beat done early: the beat does it itself, with the same result
    ScriptCollector, ///< a list that shortens the search for dead script objects: the whole search runs
    SavedGame,       ///< a save: the player is told that there is none
    Picture,         ///< a picture's file: another reader of pictures tries, or it is told as unreadable
    EffectBatch,     ///< particles and ground marks of one frame: the next frame asks again
    Shader,          ///< a shader's preparation: what it draws is left out (issue #1045)
    CacheFile,       ///< a file that spares a later session its work: it is written another time
    LogLine,         ///< a line of the log that nothing depends on
    ReleaseList,     ///< a list of graphics memory to give back: it is given back at once, or later
    Count,
  };

  /**
   * The heap has no block of this many bytes. Its text lies in the object, so that making it asks for no memory.
   */
  class MemoryRefused final : public std::bad_alloc
  {
  public:
    /**
     * @param bytes 0 when it is not known how much was asked for.
     */
    explicit MemoryRefused(std::size_t bytes) noexcept;

    /**
     * @brief The refusal, from the function that had no memory to give: ends the game, or throws where the thread's
     * RefusalRule allows it.
     *
     * @param bytes 0 for a library with a heap of its own.
     */
    [[noreturn]] static void Throw(std::size_t bytes);
    /**
     * @brief The same for a number of elements whose size no pointer can count.
     */
    [[noreturn]] static void ThrowForMany(std::size_t count, std::size_t bytesOfEach);

    [[nodiscard]] const char* what() const noexcept override
    {
      return mText.data();
    }
    [[nodiscard]] std::size_t Bytes() const noexcept
    {
      return mBytes;
    }

  private:
    std::size_t mBytes;
    std::array<char, 96> mText;
  };

  /**
   * @brief Ends the game: the report begins with the missing memory and the number of bytes. When the game ends on
   * another thread already, this one waits; the thread that ends it gets the refusal thrown.
   *
   * @param refusal MemoryRefused, or the bare std::bad_alloc of a library that has a heap of its own; its report says
   * that the number of bytes is not known.
   */
  [[noreturn]] void EndGameForRefusedMemory(const std::bad_alloc& refusal);

  /**
   * @brief For the handlers of std::terminate: the text of the refusal that ends the program, or null when it is none.
   *
   * An exception that meets a function which promises none can end the program before anyone may ask for it. The answer
   * is then this thread's last refusal, and says so.
   */
  [[nodiscard]] const char* RefusalThatEnds() noexcept;

  /**
   * What a refusal does on a thread. A pool gives its workers the rule of the thread that waits for them, as it does
   * with the rounding.
   */
  class RefusalRule
  {
  public:
    using End = void (*)(const std::bad_alloc&);

    /**
     * A size that no small object has. The size of a damaged file or a too large picture is refused although there is
     * memory: outside the simulation that stays an error of the file.
     */
    static constexpr std::size_t kLarge = std::size_t{1} << 20;
    static constexpr std::size_t kEverySize = static_cast<std::size_t>(-1);

    /**
     * Every refusal throws.
     */
    constexpr RefusalRule() noexcept = default;
    /**
     * Every refusal throws and is counted: the thread does `request`.
     */
    explicit constexpr RefusalRule(
      const RefusableRequest request
    ) noexcept
      : mRequest(request)
    {}
    /**
     * @param end Called for a request of less than `below` bytes, kEverySize: for each; a larger one throws.
     */
    constexpr RefusalRule(
      const End end,
      const std::size_t below
    ) noexcept
      : mEnd(end)
      , mBelow(below)
    {}

    [[nodiscard]] static RefusalRule Here() noexcept;
    /**
     * @brief For a handler that would take a refusal for an error of its own kind, as the border of the scripts would:
     * ends the game where this thread's rule says so, else returns.
     */
    static void Meet(const std::bad_alloc& refusal);
    /**
     * @brief For every thread that has no rule of its own.
     */
    static void SetForTheProgram(RefusalRule rule) noexcept;

    [[nodiscard]] constexpr bool MayGoOn() const noexcept
    {
      return mRequest != RefusableRequest::Count;
    }

  private:
    friend class MemoryRefused;

    [[nodiscard]] constexpr bool EndsAt(
      const std::size_t bytes
    ) const noexcept
    {
      return mEnd != nullptr && (bytes < mBelow || mBelow == kEverySize);
    }

    End mEnd = nullptr;
    std::size_t mBelow = 0;
    RefusableRequest mRequest = RefusableRequest::Count;
  };

  /**
   * While one lives, its thread has this rule.
   */
  class WithRefusalRule
  {
  public:
    explicit WithRefusalRule(RefusalRule rule) noexcept;
    WithRefusalRule(const WithRefusalRule&) = delete;
    WithRefusalRule& operator=(const WithRefusalRule&) = delete;
    ~WithRefusalRule();

  private:
    RefusalRule mBefore;
    bool mHadOne;
  };

  /**
   * @brief For the main function of the game: a refused object ends it, on every thread. Takes the memory now that the
   * report and the stack will need then.
   */
  void RefusalsEndTheProgram() noexcept;
  /**
   * @brief For every way on which the program ends with a report, before the report: gives that memory back, and the
   * program ends on this thread. A thread that is refused memory from then on waits, or it would close the report's
   * window. Not for the report of an assertion, after which the game goes on.
   *
   * @return False when it ends on another thread already.
   */
  bool BeginTheEnd() noexcept;

  /**
   * While one lives, its thread runs the simulation: every player's machine must compute the same, so a refusal of any
   * size ends the game. Not inside something that the game can do without.
   */
  class RefusalEndsGame : public WithRefusalRule
  {
  public:
    RefusalEndsGame() noexcept
      : WithRefusalRule(
          RefusalRule::Here().MayGoOn() ? RefusalRule::Here()
                                        : RefusalRule(&EndGameForRefusedMemory, RefusalRule::kEverySize)
        )
    {}
  };

  /**
   * While one lives, its thread does what the game can do without: a refusal throws, and the handler around it goes on.
   */
  class MayBeRefused : public WithRefusalRule
  {
  public:
    explicit MayBeRefused(
      const RefusableRequest request
    ) noexcept
      : WithRefusalRule(RefusalRule(request))
    {}
  };

  /**
   * How often the engine's heap refused a request since the start.
   */
  [[nodiscard]] std::uint32_t RefusedCount(RefusableRequest request) noexcept;

  /**
   * @brief Asks for something the game can do without.
   *
   * @param work Called once; what it returns is given on.
   * @return Its answer, or the refusal, with what `work` had made taken back.
   */
  template <class Work>
  [[nodiscard]] std::expected<std::invoke_result_t<Work>, MemoryRefused> AskForRefusable(
    const RefusableRequest request,
    Work&& work
  )
  {
    const MayBeRefused asking(request);
    try {
      if constexpr (std::is_void_v<std::invoke_result_t<Work>>) {
        std::forward<Work>(work)();
        return {};
      } else {
        return std::forward<Work>(work)();
      }
    } catch (const MemoryRefused& refusal) {
      return std::unexpected(refusal);
    } catch (const std::bad_alloc&) {
      return std::unexpected(MemoryRefused(0));
    }
  }

  /**
   * @brief Room for what a file holds that the game can do without.
   *
   * @return Whether the memory was given; `room` is as it was otherwise.
   */
  template <class Array>
  [[nodiscard]] bool ResizeRefusable(
    const RefusableRequest request,
    Array& room,
    const std::size_t count
  )
  {
    return AskForRefusable(request, [&] {
      room.resize(count);
    }).has_value();
  }
} // namespace scfa

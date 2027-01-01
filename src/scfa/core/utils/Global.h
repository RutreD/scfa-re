// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#define SCFA_ERROR(msg) scfa::HandleAssertFailure(msg, __LINE__, __FILE__);
#define SCFA_ASSERT_UNREACHABLE(...) SCFA_ERROR("Entered the supposedly unreachable.");
#include "scfa/core/utils/Unreachable.h" // SCFA_UNREACHABLE
#include "platform/NanSign.h"
#define SCFA_ASSERT(x)                                                                                                 \
  do {                                                                                                                 \
    if (!(x)) {                                                                                                        \
      SCFA_ERROR("invariant broken: " #x);                                                                             \
    }                                                                                                                  \
  } while (false)

// `delete p` or `p->~T()` on a class that has virtual functions and no virtual
// destructor. In a template the `T` can also be a class with a virtual destructor,
// which then still dispatches: don't qualify the call there. Outside templates,
// `p->T::~T()` says the same thing without this.
#define SCFA_NONVIRTUAL_DESTROY(...)                                                                                   \
  _Pragma("clang diagnostic push") _Pragma("clang diagnostic ignored \"-Wdelete-non-abstract-non-virtual-dtor\"")      \
    __VA_ARGS__;                                                                                                       \
  _Pragma("clang diagnostic pop")

#include <cstddef>
#include <cstdint>
#include <limits>

namespace scfa
{
  using die_handler_t = void (*)(const char*);
  using mem_hook_t = void (*)(int, int, ...);

  /**
   * Byte counters of the engine heap.
   */
  struct HeapStats
  {
    std::size_t reserved;
    std::size_t committed;
    std::size_t total;
    std::size_t inSmallBlocks;
    std::size_t inUse;
  };

  void HandleAssertFailure(const char* msg, int lineNum, const char* file);

  /**
   * Added in our engine implementation: true once per failed assertion, for the first crash report its die handler
   * writes on this thread; false for every other report.
   */
  [[nodiscard]] bool TakeAssertFailureReport();

  /**
   * Installs one process-global fatal-error callback and returns the previous
   * callback pointer.
   */
  die_handler_t SetDieHandler(die_handler_t handler);

  /**
   * Dispatches one message to the current process-global die handler when set.
   */
  void InvokeDieHandler(const char*);

  /**
   * Formats the message, hands it to the die handler and never returns.
   */
  [[noreturn]] void Die(const char* args, ...);

  /**
   * Installs or clears the process-wide memory hook callback pointer.
   */
  void SetMemHook(mem_hook_t hook);

  /**
   * Copies allocator heap counters into `outStats` under allocator lock.
   */
  void GetHeapInfo(HeapStats* outStats);

  extern bool mem_SmallBlockIndexTable;

  /**
   * x64 port: logs the image base (and whether it is below 4 GB), then what `SCFA_HIGHMEM=1` reserved below 4 GB before
   * the CRT started, or why it was skipped. A 32-bit program has nothing to say here.
   */
  void LogHighMemoryReservation();

  /**
   * Parses one signed integer from `[start,end)` using legacy base autodetect
   * rules (`0x` hex, leading `0` octal, otherwise decimal).
   */
  bool ParseNum(const char* start, const char* end, int* dest) noexcept;

  /**
   * Emits the MSVC debugger thread-name exception payload for `id`/`name`
   * when AQtime instrumentation mode allows it.
   */
  void SetThreadName(unsigned int id, const char* name);
} // namespace scfa

namespace scfa
{
  /**
   * Header-scope float limits. These are `static const` in a scfa core header,
   * so every translation unit that includes it owns a private copy. With MSVC8
   * `numeric_limits<float>::infinity()` / `quiet_NaN()` read the CRT's `_FInf`
   * / `_FNan` rather than folding to a constant, so each copy gets its own
   * dynamic initializer: 327 copies of each constant in the exe. The DLL build
   * shows the split: gpgcore.dll has 9 (the exe's 9 copies in `.data` at
   * 0x00F8xxxx). Consumers read their TU's copy (e.g.
   * `RecomputeEmitterCurveYBounds`).
   */
  static const float pInf = std::numeric_limits<float>::infinity();

  /**
   * `-pInf`; MSVC8 emits the negation as `-0.0f - pInf`.
   */
  static const float nInf = -pInf;

  static const float NaN = platform::kPositiveNaN;
} // namespace scfa

static scfa::die_handler_t dieHandler;

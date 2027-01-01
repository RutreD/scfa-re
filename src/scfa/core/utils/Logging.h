// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <utility>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <mutex>
#include <ostream>
#include <span>
#include <streambuf>

#include "scfa/core/containers/DList.h"
#include "Sync.h"
#include "Tss.h"
#include "legacy/containers/String.h"
#include "legacy/containers/Vector.h"

namespace scfa
{
  /**
   * Severity levels mapped to original call sites.
   */
  enum class LogSeverity : int
  {
    Debug = 0,
    Info = 1,
    Warn = 2,
  };

  inline constexpr int kDebug = std::to_underlying(LogSeverity::Debug);
  inline constexpr int kInfo = std::to_underlying(LogSeverity::Info);
  inline constexpr int kWarn = std::to_underlying(LogSeverity::Warn);

  class LogTarget;

  /**
   * Intrusive list node for targets (layout mirrors reverse engineered one).
   */
  struct LogTargetNode
  {
    LogTargetNode* prev{this};
    LogTargetNode* next{this};
    LogTarget* obj{nullptr};
    std::uint8_t flushOnce{0};
    std::uint8_t busy{0};
    std::uint8_t pendingRemove{0};
  };

  class LogTarget
  {
  public:
    /**
     * Removes this target from global logging dispatch when attached,
     * covering both complete-destructor and deleting-thunk lanes.
     */
    virtual ~LogTarget();

    virtual void OnMessage(
      LogSeverity level,
      const fa::string& message,
      const fa::vector<fa::string>& context,
      int previousDepth
    ) = 0;

    /**
     * Adapter used by dispatch code to pass thread-context spans.
     */
    virtual void OnLog(int level, const fa::string& message, std::span<const fa::string> context, int previousDepth);

  protected:
    /**
     * Initializes base log-target state and optionally registers with global logging.
     */
    explicit LogTarget(bool autoRegister);

  private:
    /**
     * Validates detached state, initializes global logging singleton,
     * and registers this target in the global target ring.
     */
    void Attach();

    /**
     * Removes this target from the global target ring when currently attached.
     */
    void Detach();

    LogTargetNode* mNode{};

    friend struct LogContext;
  };

  class StreamLogTarget final : public LogTarget
  {
  public:
    /**
     * Initializes stream-backed log target and controls ownership/auto-registration by flags.
     */
    StreamLogTarget(std::ostream& stream, unsigned int flags);

    /**
     * Tears down owned stream (when flagged) and then lets the base
     * `LogTarget` destructor unregister this sink from global dispatch.
     */
    ~StreamLogTarget() override;

    /**
     * Formats contextual log output to the target stream with indentation and newline folding.
     */
    void OnMessage(
      LogSeverity level,
      const fa::string& message,
      const fa::vector<fa::string>& context,
      int previousDepth
    ) override;

  private:
    std::ostream* mStream{};
    std::uint8_t mOwnStream{};
  };

  class PipeBuf : public std::streambuf
  {
  public:
    /**
     * Initializes a lock-protected ring of 4KB stream chunks and primes get/put windows.
     */
    PipeBuf();

    /**
     * Releases all queued stream chunks and destroys synchronization state.
     */
    ~PipeBuf() override;

  protected:
    /**
     * Appends one byte to the write tail, allocating a new 4KB chunk when put space is exhausted.
     */
    int_type overflow(int_type ch) override;

    /**
     * Appends a byte span to the write tail, chaining new chunks as needed.
     */
    std::streamsize xsputn(const char* src, std::streamsize count) override;

    /**
     * Computes readable bytes currently committed across head/middle/tail chunk windows.
     */
    std::streamsize showmanyc() override;

    /**
     * Ensures a readable byte exists by advancing/freeing exhausted head chunks.
     */
    int_type underflow() override;

    /**
     * Copies readable bytes out of queued chunks while compacting consumed head buffers.
     */
    std::streamsize xsgetn(char* dst, std::streamsize count) override;

    /**
     * Publishes the current write cursor as the committed read boundary.
     */
    int sync() override;

  private:
    struct StreamBuffer : DListItem<StreamBuffer>
    {
      char bytes[0x1000]{};
    };

    StreamBuffer* HeadBuffer();
    StreamBuffer* TailBuffer();
    bool IsSingleBuffer();

    std::mutex mMutex{};
    DList<StreamBuffer, void> mChunks{};
    char* mReadLimit{};
    char* mWriteCommit{};
  };

  class DebugOutputStreambuf : public std::streambuf
  {
  public:
    /**
     * Flushes pending debug line content to OutputDebugStringA and tears down streambuf state.
     */
    ~DebugOutputStreambuf() override;

  protected:
    /**
     * Publishes pending debug output and appends one character into the internal line buffer.
     */
    int_type overflow(int_type ch) override;

    /**
     * NUL-terminates and flushes the buffered line through OutputDebugStringA, then resets put state.
     */
    int sync() override;

  private:
    char mBuffer[0x101]{};
  };

  struct ThreadState;
  class ScopedLogContext;

  /**
   * One pushed thread-local context label.
   *
   * `owner` back-links to the ScopedLogContext instance that pushed this
   * entry (its removal helper nulls out the owner's mEntry through this
   * pointer); `state` back-links to the owning ThreadState so removal can
   * find its containing vector without the scope guard having to cache a
   * second pointer alongside mEntry.
   *
   * see scfa::ScopedLogContext::ScopedLogContext for the citing constructor.
   */
  struct ThreadCtxEntry
  {
    ScopedLogContext* owner{};
    fa::string text;
    ThreadState* state{};

    /**
     * Nulls the owning ScopedLogContext's back-pointer (so a still-alive scope guard whose entry is force-destroyed by
     * ThreadState teardown won't later double-free it).
     */
    void DetachFromOwnerAndState() noexcept;
  };

  /**
   * Thread-local state, stored in TSS.
   *
   * The context-label array is `fa::vector<ThreadCtxEntry*>` -- previously
   * modeled as a hand-rolled `begin`/`end`/`cap` triple with a separate
   * `EnsureThreadContextCapacity` growth helper that doubled capacity, which
   * diverges from MSVC8's real ~1.5x vector growth (the exact "duplicated
   * growth math silently diverged from the container's" failure mode named in
   * this repo's `CLAUDE.md`).
   */
  struct ThreadState
  {
    fa::vector<ThreadCtxEntry*> mEntries;
    std::uint32_t depthCache{};

    /**
     * Returns true when the context-label array currently holds no
     * entries.
     */
    [[nodiscard]] bool Empty() const noexcept
    {
      return mEntries.empty();
    }

    /**
     * Repeatedly detaches and destroys the last pushed context entry via ThreadCtxEntry::DetachFromOwnerAndState (which
     * itself erases the entry from `mEntries` via `RemoveThreadContext`), then clears the depth lane.
     */
    ~ThreadState()
    {
      while (!Empty()) {
        ThreadCtxEntry* const entry = mEntries.back();
        entry->DetachFromOwnerAndState();
        delete entry;
      }
      depthCache = 0;
    }
  };

  /**
   * Deleter for `core::TssPtr<ThreadState>`, matching the original
   * `boost::thread_specific_ptr<ContextStack>` cleanup callback that
   * boost invoked when a thread carrying a ThreadState exited.
   *
   * When the per-thread value is non-null, runs ThreadState's destructor and
   * frees the allocation — exactly `delete`.
   */
  struct ThreadStateTssDeleter
  {
    void operator()(ThreadState* state) const noexcept;
  };

  /**
   * Global logging context singleton (size 0x1C).
   */
  struct LogContext
  {
    core::TssPtr<ThreadState, ThreadStateTssDeleter> tss;
    core::SharedLock rw;
    LogTargetNode head;
    ThreadState* lastTls{};

    /**
     * Initializes TSS/lock state, self-links the target-list sentinel, and
     * clears last-thread cache pointer.
     */
    LogContext();

    /**
     * Detaches and destroys all registered target nodes, clears current-thread
     * TSS state, and leaves the intrusive target ring in sentinel form.
     */
    ~LogContext();

    /**
     * Asserts detached target state, allocates one intrusive target node,
     * and appends it into the global log-target ring.
     */
    void AddTarget(LogTarget* target);

    /**
     * Detaches one target node from the global log-target ring, or marks
     * pending removal when dispatch is currently inside that target.
     */
    void RemoveTarget(LogTarget* target);

    /**
     * Captures one thread-local context snapshot and dispatches the message to each registered log target, honoring
     * one-shot flush and pending detach flags.
     */
    void Dispatch(LogSeverity level, const fa::string& msg);
  };

  /**
   * RAII scope that pushes one thread-local logging context label for nested logs.
   *
   * Binary layout is a single pointer (mEntry only) — the owning ThreadState
   * is reached through mEntry->state, not cached on the scope guard itself.
   */
  class ScopedLogContext
  {
  public:
    /**
     * Lazily ensures the global log singleton and this thread's ThreadState exist, allocates one ThreadCtxEntry
     * carrying the label text plus owner/state back-pointers, and pushes it onto the thread's context stack.
     */
    explicit ScopedLogContext(const fa::string& text);
    explicit ScopedLogContext(const char* text);

    /**
     * Removes one scoped thread-context entry from the active thread context
     * list under global logging lock and releases entry storage.
     */
    ~ScopedLogContext();

    ScopedLogContext(const ScopedLogContext&) = delete;
    ScopedLogContext& operator=(const ScopedLogContext&) = delete;

  private:
    friend struct ThreadCtxEntry;

    ThreadCtxEntry* mEntry{};
  };

  /**
   * Globals (mirror original dword_*).
   */
  inline LogContext* g_LogCtx = nullptr;
  inline std::once_flag g_LogOnce;

  /**
   * Allocates the global log-context singleton and registers one process-exit
   * handler that destroys it.
   */
  void InitLogContextSingleton();

  /**
   * One-time initializer for logging singleton.
   */
  inline void InitLogSingleton()
  {
    InitLogContextSingleton();
  }

  /**
   * Dispatches one preformatted log line at a requested severity.
   */
  void LogMessage(LogSeverity level, const fa::string& message);

  // ReSharper disable once IdentifierTypo
  /**
   * Printf-style logging helper (info severity). Builds a formatted string and dispatches it to registered targets.
   */
  void Logf(const char* fmt, ...);

  // ReSharper disable once IdentifierTypo
  /**
   * Printf-style logging helper (warning severity). Builds a formatted string and dispatches it to registered targets.
   */
  void Warnf(const char* fmt, ...);

  // ReSharper disable once IdentifierTypo
  /**
   * Printf-style logging helper (debug severity). Builds a formatted string and dispatches it to registered targets.
   */
  void Debugf(const char* fmt, ...);

  /**
   * Enables bounded in-memory log history with a maximum retained message count.
   */
  void EnableLogHistory(int maxEntries);

  /**
   * Replays retained log-history entries into a caller-supplied target.
   */
  bool ReplayLogHistory(LogTarget* target);

  /**
   * Returns the currently retained in-memory log history as a newline-delimited
   * UTF-8 text blob.
   */
  fa::string GetRecentLogLines();

  /**
   * Converts microsecond timestamp to local `HH:MM:SS.mmm` text.
   */
  fa::string FileTimeToString(LONGLONG time);

  /**
   * Global state backing nested log-scope indentation. `g_LogScopeDepth`
   * tracks the current scope depth; `g_LogScopeDepthScale` is the per-level
   * width multiplier; `g_LogScopePadding` is refreshed to a spaces-only
   * string of `depth * scale` characters whenever the depth changes.
   */
  extern int g_LogScopeDepth;
  extern int g_LogScopeDepthScale;
  extern fa::string g_LogScopePadding;

  /**
   * Increments the global log-scope depth counter, rebuilds `g_LogScopePadding` to `depth * scale` space characters,
   * and returns a pointer to the refreshed global padding string.
   */
  fa::string* IncreaseLogScopeDepth();

  /**
   * Mirror of `IncreaseLogScopeDepth`: decrements the global depth counter, refreshes the shared padding string, and
   * returns the global padding pointer.
   */
  fa::string* DecreaseLogScopeDepth();

  /**
   * Binary identity: `class scfa::StrArg`.
   *
   * RAII-style helper used by subsystem init paths to emit an indented
   * log line on scope exit. The constructor copies a format string into
   * an embedded `fa::string` and bumps the global log-scope depth;
   * `Emit` formats the stored body with the current scope width and
   * dispatches it through `scfa::LogMessage` at the stored severity,
   * then resets the embedded body string.
   *
   * Intermediate slabs are kept as opaque byte arrays so the proven offsets
   * stay binary-accurate. No size assertion is added because the
   * complete-object size upper bound is not yet confirmed.
   */
  class LogScopeEntry
  {
  public:
    /**
     * Initializes the embedded body string to empty SSO state, assigns the full contents of `fmt` into the body, zeroes
     * the severity lane, and bumps the global log-scope depth through `IncreaseLogScopeDepth`.
     */
    explicit LogScopeEntry(const fa::string& fmt);

    /**
     * Decrements the global log-scope depth, formats the stored body string with `scfa::STR_Printf` using an integer
     * width argument derived from `field_0x38`.
     */
    void Emit();

    LogScopeEntry(const LogScopeEntry&) = delete;
    LogScopeEntry& operator=(const LogScopeEntry&) = delete;

    fa::string body{};
    /**
     * Unproven 28-byte slab kept opaque so the
     * known offsets of later fields stay binary-accurate.
     */
    std::array<std::byte, 0x1C> aux_0x1C{};
    /**
     * Loaded by Emit() as the subtrahend when computing the STR_Printf
     * width argument.
     */
    std::uint32_t field_0x38{};
    /**
     * Unproven 20-byte slab kept opaque.
     */
    std::array<std::byte, 0x14> pad_0x3C{};
    /**
     * Log severity consumed by Emit(). The constructor
     * zeroes this lane; callers set it before invoking Emit().
     */
    LogSeverity severity{LogSeverity::Debug};
  };
} // namespace scfa

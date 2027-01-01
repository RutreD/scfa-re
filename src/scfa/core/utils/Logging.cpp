// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "Logging.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

#include <algorithm>
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <exception>
#include <ios>
#include <mutex>
#include <new>
#include <sstream>
#include <string>
#include <utility>

#include <memory>
#include "scfa/core/containers/String.h"
#include "scfa/core/memory/MemoryRefusal.h"
#include "scfa/core/utils/Global.h"

using namespace scfa;

namespace
{
  constexpr std::size_t kPipeChunkSize = 0x1000;
  constexpr std::size_t kDebugOutputPayloadSize = 0x100;

  class HistoryLogTarget final : public scfa::LogTarget
  {
  public:
    enum class EntryKind : std::int32_t
    {
      Message = 0,
      Context = 1,
    };

    struct Entry
    {
      EntryKind kind = EntryKind::Message;
      scfa::LogSeverity severity = scfa::LogSeverity::Info;
      fa::string text{};
      std::int32_t contextDepth = 0;
    };

    /**
     * Constructs one history log target, auto-registers it, and seeds the
     * retained-message cap.
     */
    explicit HistoryLogTarget(
      const std::int32_t maxMessages
    )
      : scfa::LogTarget(true)
      , mMaxMessages(maxMessages)
    {}

    /**
     * A standalone `func_HistoryLogTargetDeletingDtor` free function previously modelled it as if it needed its own
     * source-level caller; nothing ever called it (removed).
     */
    ~HistoryLogTarget() override = default;

    /**
     * Updates the retained-message cap and trims retained entries to fit.
     */
    void Enable(
      const std::int32_t maxMessages
    )
    {
      std::lock_guard<std::recursive_mutex> lock(mLock);
      mMaxMessages = maxMessages;
      TrimLocked();
    }

    /**
     * Appends replay-context entries plus one message entry into retained
     * history, then enforces the retained-message cap.
     */
    void OnMessage(
      const scfa::LogSeverity level,
      const fa::string& message,
      const fa::vector<fa::string>& context,
      const int previousDepth
    ) override
    {
      std::lock_guard<std::recursive_mutex> lock(mLock);

      int startDepth = previousDepth;
      if (startDepth < 0) {
        startDepth = 0;
      }

      const int contextCount = static_cast<int>(context.size());
      if (startDepth < contextCount) {
        for (int depth = startDepth; depth < contextCount; ++depth) {
          Entry replayEntry{};
          replayEntry.kind = EntryKind::Context;
          replayEntry.severity = level;
          replayEntry.text = context[static_cast<std::size_t>(depth)];
          replayEntry.contextDepth = depth;
          mEntries.push_back(replayEntry);
        }
      }

      Entry messageEntry{};
      messageEntry.kind = EntryKind::Message;
      messageEntry.severity = level;
      messageEntry.text = message;
      messageEntry.contextDepth = contextCount;
      mEntries.push_back(messageEntry);
      ++mMessageCount;

      TrimLocked();
    }

    /**
     * Replays retained history entries into a target, preserving context-depth
     * transitions, then trims retained entries after replay unlock.
     */
    void ReplayTo(
      scfa::LogTarget& target
    )
    {
      fa::list<Entry> snapshot{};
      {
        std::lock_guard<std::recursive_mutex> lock(mLock);
        if (mEntries.empty()) {
          return;
        }

        ++mReplayDepth;
        snapshot = mEntries;
      }

      fa::vector<fa::string> context{};
      int previousDepth = 0;
      for (const Entry& entry : snapshot) {
        const int retainedDepth = entry.contextDepth;
        if (retainedDepth < 0) {
          continue;
        }
        const int currentDepth = static_cast<int>(context.size());
        if (retainedDepth < currentDepth) {
          previousDepth = retainedDepth;
          context.erase(context.begin() + static_cast<std::size_t>(retainedDepth), context.end());
        }

        if (retainedDepth != static_cast<int>(context.size())) {
          continue;
        }

        if (entry.kind == EntryKind::Context) {
          context.push_back(entry.text);
          continue;
        }

        target.OnMessage(entry.severity, entry.text, context, previousDepth);
        previousDepth = retainedDepth;
      }

      {
        std::lock_guard<std::recursive_mutex> lock(mLock);
        if (mReplayDepth > 0) {
          --mReplayDepth;
        }
        TrimLocked();
      }
    }

  private:
    /**
     * Removes oldest retained message entries (and stale context lanes) until retained message count is within the
     * configured cap.
     */
    void TrimLocked()
    {
      if (mReplayDepth != 0) {
        return;
      }

      if (mMaxMessages < 0 || mMessageCount <= mMaxMessages) {
        return;
      }

      while (mMessageCount > mMaxMessages && !mEntries.empty()) {
        bool removedMessage = false;
        int currentDepth = 0;

        for (auto it = mEntries.begin(); it != mEntries.end();) {
          const int entryDepth = it->contextDepth;
          if (entryDepth < 0) {
            it = mEntries.erase(it);
            continue;
          }
          if (entryDepth < currentDepth) {
            if (it == mEntries.begin()) {
              currentDepth = entryDepth;
            } else {
              auto previous = it;
              --previous;
              mEntries.erase(previous);
              --currentDepth;
            }
            continue;
          }

          currentDepth = entryDepth;

          if (it->kind == EntryKind::Context) {
            ++currentDepth;
            ++it;
            continue;
          }

          mEntries.erase(it);
          --mMessageCount;
          removedMessage = true;
          break;
        }

        if (!removedMessage) {
          break;
        }
      }
    }

    std::recursive_mutex mLock{};
    /**
     * A list, which is an O(1) unlink here. As a vector, each eviction shifted
     * every retained entry - on every log line, since `EnableLogHistory(100)`
     * runs at startup.
     */
    fa::list<Entry> mEntries{};
    std::int32_t mMaxMessages = 0;
    std::int32_t mMessageCount = 0;
    std::int32_t mReplayDepth = 0;
  };

  /**
   * The initializer only registers the destructor with `atexit` (the null
   * pointer is already in .bss); the destructor deletes a history target still
   * alive at exit without clearing the slot, which is `~scoped_ptr`.
   */
  std::unique_ptr<HistoryLogTarget> gLogHistoryTarget;

  /**
   * Clears the global log-context singleton pointer and destroys the previous
   * instance when one was installed.
   */
  void DestroyLogContextSingleton()
  {
    LogContext* const previous = scfa::g_LogCtx;
    scfa::g_LogCtx = nullptr;
    delete previous;
  }

  scfa::ThreadState* EnsureThreadState()
  {
    std::call_once(scfa::g_LogOnce, &scfa::InitLogSingleton);
    if (!scfa::g_LogCtx) {
      return nullptr;
    }

    scfa::ThreadState* tls = scfa::g_LogCtx->tss.get();
    if (!tls) {
      tls = new scfa::ThreadState{};
      scfa::g_LogCtx->tss.reset(tls);
    }
    return tls;
  }

  /**
   * `tls->mEntries.push_back(entry)` below is the real, programmer-written source line these two addresses compile to.
   */
  void PushThreadContext(
    scfa::ThreadState* const tls,
    scfa::ThreadCtxEntry* const entry
  )
  {
    if (!tls || !entry) {
      return;
    }

    tls->mEntries.push_back(entry);
  }

  void RemoveThreadContext(
    scfa::ThreadState* const tls,
    scfa::ThreadCtxEntry* const entry
  )
  {
    if (!tls || !entry || tls->mEntries.empty()) {
      return;
    }

    const auto found = std::find(tls->mEntries.begin(), tls->mEntries.end(), entry);
    if (found == tls->mEntries.end()) {
      return;
    }

    const std::uint32_t removedIndex = static_cast<std::uint32_t>(found - tls->mEntries.begin());
    tls->mEntries.erase(found);

    if (removedIndex < tls->depthCache) {
      tls->depthCache = removedIndex;
    }
  }

  const char* SeverityText(
    const scfa::LogSeverity level
  )
  {
    static const char* const kSeverity[] = {"debug", "info", "warning"};
    const int index = std::to_underlying(level);
    if (index < 0 || index >= static_cast<int>(std::size(kSeverity))) {
      return "info";
    }
    return kSeverity[index];
  }

  /**
   * Emits repeated single-space padding into one stream and returns that stream.
   */
  std::ostream& WriteSpacePadding(
    std::ostream& stream,
    const int count
  )
  {
    for (int i = 0; i < count; ++i) {
      stream.put(' ');
    }
    return stream;
  }

  void WriteIndent(
    std::ostream& stream,
    const int count
  )
  {
    WriteSpacePadding(stream, count);
  }

  /**
   * Added in our engine implementation (issue #1415): runs `work`, which writes a line of the log. Nothing depends on
   * a line, so without memory it is left out and the game goes on.
   */
  template <class Work>
  void OrNoLine(
    Work&& work
  )
  {
    try {
      const scfa::MayBeRefused without(scfa::RefusableRequest::LogLine);
      work();
    } catch (const std::bad_alloc&) {
      // The next line may have its memory.
    }
  }

  void WriteLine(
    const scfa::LogSeverity level,
    const char* fmt,
    va_list va
  )
  {
    OrNoLine([&] {
      const fa::string message = STR_Va(fmt, va);
      std::call_once(scfa::g_LogOnce, &scfa::InitLogSingleton);
      if (scfa::g_LogCtx != nullptr) {
        scfa::g_LogCtx->Dispatch(level, message);
      }
    });
  }

  /**
   * Formats one vararg log message, ensures the log singleton is initialized,
   * then forwards the message to `LogContext::Dispatch` with the supplied level.
   */
  void LogContextPushFormatted(
    const int level,
    const char* const fmt,
    ...
  )
  {
    va_list va;
    va_start(va, fmt);
    WriteLine(static_cast<scfa::LogSeverity>(level), fmt, va);
    va_end(va);
  }
} // namespace

/**
 * Allocates the global log-context singleton and registers one process-exit
 * cleanup callback that deletes it.
 */
void scfa::InitLogContextSingleton()
{
  if (g_LogCtx != nullptr) {
    return;
  }

  g_LogCtx = new LogContext();
  std::atexit(&DestroyLogContextSingleton);
}

/**
 * Nulls the owning ScopedLogContext's back-pointer (if the scope guard is still alive) so it won't later double-free
 * this entry.
 */
void scfa::ThreadCtxEntry::DetachFromOwnerAndState() noexcept
{
  if (owner != nullptr) {
    owner->mEntry = nullptr;
  }
  RemoveThreadContext(state, this);
}

/**
 * Runs ThreadState's destructor and frees the allocation when the per-thread
 * value is non-null.
 */
void scfa::ThreadStateTssDeleter::operator()(
  ThreadState* const state
) const noexcept
{
  delete state;
}

/**
 * Initializes TSS/lock lanes, self-links the target sentinel ring, and
 * clears the cached last-thread pointer used by dispatch.
 */
LogContext::LogContext()
  : tss()
  , rw()
  , head()
  , lastTls(nullptr)
{
  head.next = &head;
  head.prev = &head;
}

/**
 * Initializes base log-target state and optionally registers with global logging.
 */
LogTarget::LogTarget(
  const bool autoRegister
)
  : mNode(nullptr)
{
  if (autoRegister) {
    Attach();
  }
}

/**
 * Removes this target from global logging dispatch when attached,
 * covering both complete-destructor and deleting-thunk lanes.
 */
LogTarget::~LogTarget()
{
  Detach();
}

/**
 * Detaches and destroys all registered target nodes, clears current-thread TSS
 * state, and restores the intrusive ring sentinel links.
 */
LogContext::~LogContext()
{
  std::unique_lock<core::SharedLock> lock(rw);
  while (head.next != &head) {
    LogTargetNode* const node = head.next;
    node->prev->next = node->next;
    node->next->prev = node->prev;
    node->next = node;
    node->prev = node;

    if (node->obj != nullptr) {
      node->obj->mNode = nullptr;
    }

    delete node;
  }
  head.next = &head;
  head.prev = &head;
  lock.unlock();

  if (tss.get() != nullptr) {
    tss.reset(nullptr);
  }
  lastTls = nullptr;
}

/**
 * Asserts detached target state, allocates one intrusive target node,
 * and appends it into the global log-target ring.
 */
void LogContext::AddTarget(
  LogTarget* const target
)
{
  if (target == nullptr) {
    return;
  }

  if (target->mNode != nullptr) {
    HandleAssertFailure("invariant broken: !target->mImpl", 286, __FILE__);
    return;
  }

  const std::lock_guard<core::SharedLock> lock(rw);
  auto* const node = new LogTargetNode{};
  node->obj = target;
  node->flushOnce = 1;
  node->busy = 0;
  node->pendingRemove = 0;
  node->prev = head.prev;
  node->next = &head;
  head.prev->next = node;
  head.prev = node;
  target->mNode = node;
}

/**
 * Detaches one target node from the global log-target ring, or marks
 * pending removal when dispatch is currently inside that target.
 */
void LogContext::RemoveTarget(
  LogTarget* const target
)
{
  if (target == nullptr) {
    return;
  }

  const std::lock_guard<core::SharedLock> lock(rw);
  LogTargetNode* const node = target->mNode;
  if (node == nullptr) {
    return;
  }

  if (node->busy) {
    node->pendingRemove = 1;
    target->mNode = nullptr;
    return;
  }

  node->prev->next = node->next;
  node->next->prev = node->prev;
  node->prev = node;
  node->next = node;
  delete node;
  target->mNode = nullptr;
}

/**
 * Validates detached state, initializes global logging singleton,
 * and registers this target in the global target ring.
 */
void LogTarget::Attach()
{
  if (mNode != nullptr) {
    HandleAssertFailure("invariant broken: !mImpl", 413, __FILE__);
    return;
  }

  std::call_once(g_LogOnce, &InitLogSingleton);
  if (g_LogCtx != nullptr) {
    g_LogCtx->AddTarget(this);
  }
}

/**
 * Removes this target from the global target ring when currently attached.
 */
void LogTarget::Detach()
{
  if (mNode == nullptr) {
    return;
  }

  std::call_once(g_LogOnce, &InitLogSingleton);
  if (!g_LogCtx) {
    HandleAssertFailure("invariant broken: state", 425, __FILE__);
    return;
  }

  g_LogCtx->RemoveTarget(this);
}

void LogTarget::OnLog(
  const int level,
  const fa::string& message,
  std::span<const fa::string> context,
  int previousDepth
)
{
  fa::vector<fa::string> contextCopy;
  contextCopy.reserve(context.size());
  for (const fa::string& entry : context) {
    contextCopy.push_back(entry);
  }

  if (previousDepth < 0) {
    previousDepth = 0;
  }
  if (previousDepth > static_cast<int>(contextCopy.size())) {
    previousDepth = static_cast<int>(contextCopy.size());
  }

  OnMessage(static_cast<LogSeverity>(level), message, contextCopy, previousDepth);
}

/**
 * Initializes stream-backed log target and controls ownership/auto-registration by flags.
 */
StreamLogTarget::StreamLogTarget(
  std::ostream& stream,
  const unsigned int flags
)
  : LogTarget((flags & 0x1U) != 0)
  , mStream(&stream)
  , mOwnStream(static_cast<std::uint8_t>((flags >> 1U) & 0x1U))
{}

/**
 * Tears down owned stream (when flagged) and then lets the base
 * `LogTarget` destructor unregister this sink from global dispatch.
 */
StreamLogTarget::~StreamLogTarget()
{
  if (mOwnStream != 0 && mStream) {
    delete mStream;
    mStream = nullptr;
  }
}

/**
 * Formats contextual log output to the target stream with indentation and newline folding.
 */
void StreamLogTarget::OnMessage(
  const LogSeverity level,
  const fa::string& message,
  const fa::vector<fa::string>& context,
  int previousDepth
)
{
  if (!mStream) {
    return;
  }

  std::ostream& out = *mStream;
  // Fixed in our engine implementation (issue #1415): a line that failed, as for want of memory, is left out, not all
  // that come after it.
  out.clear(out.rdstate() & ~std::ios::badbit);
  if (previousDepth < 0) {
    previousDepth = 0;
  }

  const int contextCount = static_cast<int>(context.size());
  if (previousDepth > contextCount) {
    previousDepth = contextCount;
  }

  int indent = previousDepth * 4;
  for (int i = previousDepth; i < contextCount; ++i) {
    WriteIndent(out, indent);
    out << context[static_cast<std::size_t>(i)].c_str() << ":\n";
    indent += 4;
  }

  const char* const severity = SeverityText(level);
  WriteIndent(out, indent);
  out << severity << ": ";
  const int continuationIndent = indent + static_cast<int>(std::strlen(severity)) + 2;

  const char* cursor = message.c_str();
  const char* lineBreak = std::strchr(cursor, '\n');
  if (!lineBreak) {
    out << cursor;
    out.put('\n');
  } else {
    out.write(cursor, static_cast<std::streamsize>(lineBreak - cursor + 1));
    cursor = lineBreak + 1;

    while (*cursor != '\0') {
      WriteIndent(out, continuationIndent);
      lineBreak = std::strchr(cursor, '\n');
      if (!lineBreak) {
        out << cursor;
        out.put('\n');
        break;
      }
      out.write(cursor, static_cast<std::streamsize>(lineBreak - cursor + 1));
      cursor = lineBreak + 1;
    }
  }

  if ((out.rdstate() & (std::ios::badbit | std::ios::failbit)) == 0) {
    std::streambuf* const streamBuffer = out.rdbuf();
    if (!streamBuffer || streamBuffer->pubsync() == -1) {
      out.setstate(std::ios::badbit);
    }
  }
}

/**
 * Initializes a lock-protected ring of 4KB stream chunks and primes get/put windows.
 */
PipeBuf::PipeBuf()
  : std::streambuf()
  , mMutex()
  , mChunks()
  , mReadLimit(nullptr)
  , mWriteCommit(nullptr)
{
  auto* const first = new StreamBuffer{};
  mChunks.push_back(first);
  mReadLimit = first->bytes;
  mWriteCommit = first->bytes;
  setg(first->bytes, first->bytes, first->bytes);
  setp(first->bytes, first->bytes + kPipeChunkSize);
}

/**
 * Releases all queued stream chunks and destroys synchronization state.
 */
PipeBuf::~PipeBuf()
{
  setg(nullptr, nullptr, nullptr);
  setp(nullptr, nullptr);

  while (!mChunks.empty()) {
    StreamBuffer* const chunk = mChunks.pop_front();
    delete chunk;
  }
  mReadLimit = nullptr;
  mWriteCommit = nullptr;
}

PipeBuf::StreamBuffer* PipeBuf::HeadBuffer()
{
  return mChunks.front();
}

PipeBuf::StreamBuffer* PipeBuf::TailBuffer()
{
  return mChunks.back();
}

bool PipeBuf::IsSingleBuffer()
{
  StreamBuffer* const head = HeadBuffer();
  return head && head == TailBuffer();
}

/**
 * Appends one byte to the write tail, allocating a new 4KB chunk when put space is exhausted.
 */
PipeBuf::int_type PipeBuf::overflow(
  const int_type ch
)
{
  if (traits_type::eq_int_type(ch, traits_type::eof())) {
    return traits_type::eof();
  }

  char* const putNext = pptr();
  char* const putEnd = epptr();
  if (putNext != putEnd) {
    *putNext = traits_type::to_char_type(ch);
    pbump(1);
    return ch;
  }

  auto* const fresh = new StreamBuffer{};
  {
    std::lock_guard<std::mutex> lock(mMutex);
    if (IsSingleBuffer()) {
      mReadLimit = putEnd;
    }
    mChunks.push_back(fresh);
    mWriteCommit = fresh->bytes;
  }

  fresh->bytes[0] = traits_type::to_char_type(ch);
  setp(fresh->bytes + 1, fresh->bytes + kPipeChunkSize);
  return ch;
}

/**
 * Appends a byte span to the write tail, chaining new chunks as needed.
 */
std::streamsize PipeBuf::xsputn(
  const char* const src,
  const std::streamsize count
)
{
  if (!src || count <= 0) {
    return 0;
  }

  const char* cursor = src;
  std::streamsize remaining = count;
  while (remaining > 0) {
    const std::streamsize writable = static_cast<std::streamsize>(epptr() - pptr());
    if (writable > 0) {
      const std::streamsize chunk = (remaining < writable) ? remaining : writable;
      // Raw streambuf blob copy into the put area.
      std::copy_n(cursor, static_cast<std::size_t>(chunk), pptr());
      pbump(static_cast<int>(chunk));
      cursor += chunk;
      remaining -= chunk;
      if (remaining <= 0) {
        break;
      }
    }

    auto* const fresh = new StreamBuffer{};
    {
      std::lock_guard<std::mutex> lock(mMutex);
      if (IsSingleBuffer()) {
        mReadLimit = epptr();
      }
      mChunks.push_back(fresh);
      mWriteCommit = fresh->bytes;
    }

    setp(fresh->bytes, fresh->bytes + kPipeChunkSize);
  }

  return count;
}

/**
 * Computes readable bytes currently committed across head/middle/tail chunk windows.
 */
std::streamsize PipeBuf::showmanyc()
{
  std::lock_guard<std::mutex> lock(mMutex);

  StreamBuffer* const head = HeadBuffer();
  StreamBuffer* const tail = TailBuffer();
  if (!head || !tail || !gptr()) {
    return 0;
  }

  std::streamsize available = static_cast<std::streamsize>(mReadLimit - gptr());
  if (head != tail) {
    for (DListItem<StreamBuffer>* node = head->mNext; node != tail; node = node->mNext) {
      available += static_cast<std::streamsize>(kPipeChunkSize);
    }
    available += static_cast<std::streamsize>(mWriteCommit - tail->bytes);
  }

  return available;
}

/**
 * Ensures a readable byte exists by advancing/freeing exhausted head chunks.
 */
PipeBuf::int_type PipeBuf::underflow()
{
  char* readNext = gptr();
  char* readEnd = egptr();
  if (readNext < readEnd) {
    return traits_type::to_int_type(*readNext);
  }

  while (true) {
    std::lock_guard<std::mutex> lock(mMutex);

    StreamBuffer* head = HeadBuffer();
    StreamBuffer* tail = TailBuffer();
    if (!head || !tail) {
      return traits_type::eof();
    }

    if (readEnd < mReadLimit) {
      setg(head->bytes, readNext, mReadLimit);
      return traits_type::to_int_type(*readNext);
    }

    if (head == tail) {
      return traits_type::eof();
    }

    StreamBuffer* const consumed = mChunks.pop_front();
    delete consumed;

    head = HeadBuffer();
    tail = TailBuffer();
    if (!head || !tail) {
      return traits_type::eof();
    }

    mReadLimit = (head == tail) ? mWriteCommit : (head->bytes + kPipeChunkSize);
    setg(head->bytes, head->bytes, mReadLimit);

    readNext = gptr();
    readEnd = egptr();
    if (readNext < readEnd) {
      return traits_type::to_int_type(*readNext);
    }
  }
}

/**
 * Copies readable bytes out of queued chunks while compacting consumed head buffers.
 */
std::streamsize PipeBuf::xsgetn(
  char* const dst,
  const std::streamsize count
)
{
  if (!dst || count <= 0) {
    return 0;
  }

  std::streamsize copied = 0;
  while (copied < count) {
    char* const readNext = gptr();
    char* const readEnd = egptr();
    const std::streamsize available = static_cast<std::streamsize>(readEnd - readNext);
    if (available > 0) {
      const std::streamsize chunk = ((count - copied) < available) ? (count - copied) : available;
      // Raw streambuf blob copy from the get area.
      std::copy_n(readNext, static_cast<std::size_t>(chunk), dst + copied);
      gbump(static_cast<int>(chunk));
      copied += chunk;
      if (copied >= count) {
        break;
      }
      continue;
    }

    std::lock_guard<std::mutex> lock(mMutex);
    StreamBuffer* head = HeadBuffer();
    StreamBuffer* tail = TailBuffer();
    if (!head || !tail) {
      break;
    }

    if (readEnd < mReadLimit) {
      setg(head->bytes, readNext, mReadLimit);
      continue;
    }

    if (head == tail) {
      break;
    }

    StreamBuffer* const consumed = mChunks.pop_front();
    delete consumed;

    head = HeadBuffer();
    tail = TailBuffer();
    if (!head || !tail) {
      break;
    }

    mReadLimit = (head == tail) ? mWriteCommit : (head->bytes + kPipeChunkSize);
    setg(head->bytes, head->bytes, mReadLimit);
  }

  return copied;
}

/**
 * Publishes the current write cursor as the committed read boundary.
 */
int PipeBuf::sync()
{
  std::lock_guard<std::mutex> lock(mMutex);
  mWriteCommit = pptr();
  if (IsSingleBuffer()) {
    mReadLimit = mWriteCommit;
  }
  return 0;
}

/**
 * Flushes pending debug line content to OutputDebugStringA and tears down streambuf state.
 */
DebugOutputStreambuf::~DebugOutputStreambuf()
{
  (void)sync();
}

/**
 * Publishes pending debug output and appends one character into the internal line buffer.
 */
DebugOutputStreambuf::int_type DebugOutputStreambuf::overflow(
  const int_type ch
)
{
  (void)sync();
  if (!traits_type::eq_int_type(ch, traits_type::eof())) {
    if (pptr() != nullptr && epptr() > pptr()) {
      *pptr() = traits_type::to_char_type(ch);
      pbump(1);
      return ch;
    }

    (void)std::streambuf::overflow(static_cast<unsigned char>(traits_type::to_char_type(ch)));
  }

  return ch;
}

/**
 * NUL-terminates and flushes the buffered line through OutputDebugStringA, then resets put state.
 */
int DebugOutputStreambuf::sync()
{
  char* const writeCursor = pptr();
  if (writeCursor != nullptr && writeCursor != mBuffer) {
    *writeCursor = '\0';
    OutputDebugStringA(mBuffer);
  }

  setp(mBuffer, mBuffer + kDebugOutputPayloadSize);
  return 0;
}

/**
 * Clones current thread logging context labels, computes the previously emitted depth for this thread lane, then calls
 * every attached target while processing deferred removals safely after callback return.
 */
void LogContext::Dispatch(
  const LogSeverity level,
  const fa::string& msg
)
{
  // Given back on every way out: an allocation below can fail.
  std::unique_lock<core::SharedLock> lock(rw);
  // The first target can join or the last one leave on another thread. Check the same ring we dispatch to.
  const bool needsDebugOutput = level >= LogSeverity::Warn && head.next == &head;

  ThreadState* const tls = tss.get();
  fa::vector<fa::string> snapshot;
  fa::vector<fa::string> deferredOnMessageErrors;
  int prevDepth = 0;

  if (tls) {
    const std::size_t count = tls->mEntries.size();

    snapshot.reserve(count);
    for (const ThreadCtxEntry* const entry : tls->mEntries) {
      snapshot.push_back(entry->text);
    }

    prevDepth = static_cast<int>(tls->depthCache);
    tls->depthCache = static_cast<std::uint32_t>(count);

    if (tls != lastTls) {
      prevDepth = 0;
      lastTls = tls;
    }
  }

  for (LogTargetNode* node = head.next; node != &head;) {
    LogTargetNode* const current = node;
    node = node->next;

    if (current->busy) {
      continue;
    }

    // Takes the mark off again, and a target that is to go out of the ring, however its turn ends.
    struct TargetAtWork
    {
      LogTargetNode* node;
      ~TargetAtWork()
      {
        node->busy = 0;
        if (node->pendingRemove) {
          node->prev->next = node->next;
          node->next->prev = node->prev;
          delete node;
        }
      }
    };

    current->busy = 1;
    const TargetAtWork atWork{current};
    const int sendPrev = current->flushOnce ? 0 : prevDepth;
    current->flushOnce = 0;

    if (current->obj) {
      try {
        current->obj->OnMessage(level, msg, snapshot, sendPrev);
      } catch (const std::bad_alloc&) {
        // Added in our engine implementation: no fault of the target, which only misses this line.
      } catch (const std::exception& ex) {
        // Its node goes, so the target must not take it out a second time. One that has taken itself out may be gone.
        if (!current->pendingRemove) {
          current->obj->mNode = nullptr;
        }
        current->pendingRemove = 1;
        deferredOnMessageErrors.push_back(fa::string(ex.what() ? ex.what() : "<unknown>"));
      } catch (...) {
        if (!current->pendingRemove) {
          current->obj->mNode = nullptr;
        }
        current->pendingRemove = 1;
        deferredOnMessageErrors.push_back(fa::string("<unknown>"));
      }
    }
  }

  lock.unlock();

  if (needsDebugOutput) {
    ::OutputDebugStringA(msg.c_str());
    ::OutputDebugStringA("\n");
  }
  for (const fa::string& errorText : deferredOnMessageErrors) {
    LogContextPushFormatted(3, "LogTarget::OnMessage() puked: %s.\nDeleted target.", errorText.c_str());
  }
}

ScopedLogContext::ScopedLogContext(
  const fa::string& text
)
{
  scfa::ThreadState* const tls = EnsureThreadState();
  if (!tls) {
    return;
  }

  mEntry = new ThreadCtxEntry{};
  mEntry->owner = this;
  mEntry->text = text;
  mEntry->state = tls;
  PushThreadContext(tls, mEntry);
}

ScopedLogContext::ScopedLogContext(
  const char* const text
)
  : ScopedLogContext(fa::string(text ? text : ""))
{}

/**
 * Removes one scoped thread-context entry from active thread state under the
 * global logging lock and releases entry storage.
 */
ScopedLogContext::~ScopedLogContext()
{
  if (!mEntry) {
    return;
  }

  std::call_once(g_LogOnce, &InitLogSingleton);
  if (!g_LogCtx) {
    HandleAssertFailure("invariant broken: state", 323, __FILE__);
    delete mEntry;
    mEntry = nullptr;
    return;
  }

  const std::lock_guard<core::SharedLock> lock(g_LogCtx->rw);
  // Capture before DetachFromOwnerAndState() runs: it nulls owner->mEntry (==
  // this->mEntry, since owner == this here).
  ThreadCtxEntry* const entry = mEntry;
  entry->DetachFromOwnerAndState();
  delete entry;

  mEntry = nullptr;
}

// ---------------------------------------------------------------------------
// Global log-scope depth lanes.
//
// The two integer counters and the shared padding string back the nested
// logging indentation used by `scfa::LogScopeEntry` and by a handful of engine
// init paths (e.g. `moho::CWldTerrainRes::Load`) that call the
// Increase/Decrease helpers directly.
int scfa::g_LogScopeDepth = 0;
int scfa::g_LogScopeDepthScale = 0;
fa::string scfa::g_LogScopePadding{};

namespace
{

  /**
   * Rebuilds `scfa::g_LogScopePadding` to `width` space characters, using the
   * owning-copy lane so the embedded SSO limit of `fa::string` is not a cap.
   */
  void RefreshLogScopePadding(
    const unsigned int width
  )
  {
    if (width == 0u) {
      scfa::g_LogScopePadding.assign_owned(std::string_view{});
      return;
    }

    const std::string spaces(width, ' ');
    scfa::g_LogScopePadding.assign_owned(std::string_view(spaces.data(), spaces.size()));
  }

} // namespace

/**
 * Bumps the global log-scope depth counter, multiplies it by the per-level scale, rebuilds the global padding string to
 * that many space characters, and returns a pointer to the refreshed global padding string.
 */
fa::string* scfa::IncreaseLogScopeDepth()
{
  const unsigned int width =
    static_cast<unsigned int>(++g_LogScopeDepth) * static_cast<unsigned int>(g_LogScopeDepthScale);

  RefreshLogScopePadding(width);
  return &g_LogScopePadding;
}

/**
 * Mirror of `IncreaseLogScopeDepth`: decrements the depth counter, refreshes the shared padding string, and returns the
 * global padding pointer.
 */
fa::string* scfa::DecreaseLogScopeDepth()
{
  const unsigned int width =
    static_cast<unsigned int>(--g_LogScopeDepth) * static_cast<unsigned int>(g_LogScopeDepthScale);

  RefreshLogScopePadding(width);
  return &g_LogScopePadding;
}

/**
 * Initializes the embedded body string to empty SSO state, assigns the full contents of `fmt` into the body via the
 * owning-copy lane, zeroes the severity field, and bumps the global log-scope depth through `IncreaseLogScopeDepth`.
 */
scfa::LogScopeEntry::LogScopeEntry(
  const fa::string& fmt
)
{
  body.assign_owned(fmt.view());
  severity = LogSeverity::Debug;
  (void)IncreaseLogScopeDepth();
}

/**
 * Decrements the global log-scope depth, formats the stored body string with `scfa::STR_Printf` using an integer width
 * argument derived from `field_0x38`, dispatches the result through `scfa::LogMessage` at the stored severity.
 */
void scfa::LogScopeEntry::Emit()
{
  (void)DecreaseLogScopeDepth();

  const unsigned int widthArg = 0u - field_0x38;
  const fa::string formatted = STR_Printf(body.c_str(), widthArg);
  LogMessage(severity, formatted);

  body.clear();
}

/**
 * Dispatches one preformatted message with explicit severity to registered targets.
 */
void scfa::LogMessage(
  const LogSeverity level,
  const fa::string& message
)
{
  OrNoLine([&] {
    std::call_once(g_LogOnce, &InitLogSingleton);
    if (g_LogCtx) {
      g_LogCtx->Dispatch(level, message);
    }
  });
}

/**
 * Formats and dispatches an info-level log message.
 */
void scfa::Logf(
  const char* fmt,
  ...
)
{
  va_list va;
  va_start(va, fmt);
  WriteLine(LogSeverity::Info, fmt, va);
  va_end(va);
}

/**
 * Formats and dispatches a warning-level log message.
 */
void scfa::Warnf(
  const char* fmt,
  ...
)
{
  va_list va;
  va_start(va, fmt);
  WriteLine(LogSeverity::Warn, fmt, va);
  va_end(va);
}

/**
 * Formats and dispatches a debug-level log message.
 */
void scfa::Debugf(
  const char* fmt,
  ...
)
{
  va_list va;
  va_start(va, fmt);
  WriteLine(LogSeverity::Debug, fmt, va);
  va_end(va);
}

/**
 * Configures bounded in-memory logging history size.
 */
void scfa::EnableLogHistory(
  const int maxEntries
)
{
  if (gLogHistoryTarget) {
    gLogHistoryTarget->Enable(maxEntries);
    return;
  }

  gLogHistoryTarget.reset(new HistoryLogTarget(maxEntries));
}

/**
 * Replays retained log-history entries into one caller-supplied log target.
 */
bool scfa::ReplayLogHistory(
  LogTarget* const target
)
{
  if (target == nullptr || !gLogHistoryTarget) {
    return false;
  }

  gLogHistoryTarget->ReplayTo(*target);
  return true;
}

/**
 * Builds one newline-delimited UTF-8 text snapshot by replaying retained
 * history entries through a stream log target.
 */
fa::string scfa::GetRecentLogLines()
{
  std::ostringstream stream{};
  StreamLogTarget sink(stream, 0u);
  (void)ReplayLogHistory(&sink);

  fa::string result;
  result.assign_owned(stream.str());
  return result;
}

/**
 * Converts microsecond timestamp to local `HH:MM:SS.mmm` text.
 */
fa::string scfa::FileTimeToString(
  const LONGLONG time
)
{
  ULARGE_INTEGER ticks{};
  ticks.QuadPart = static_cast<ULONGLONG>(time) * 10ULL; // microseconds -> 100 ns
  FILETIME ft100ns{};
  ft100ns.dwLowDateTime = ticks.LowPart;
  ft100ns.dwHighDateTime = ticks.HighPart;

  FILETIME localFt{};
  SYSTEMTIME st{};
  if (!::FileTimeToLocalFileTime(&ft100ns, &localFt) || !::FileTimeToSystemTime(&localFt, &st)) {
    return {};
  }

  return STR_Printf(
    "%02u:%02u:%02u.%03u",
    static_cast<unsigned>(st.wHour),
    static_cast<unsigned>(st.wMinute),
    static_cast<unsigned>(st.wSecond),
    static_cast<unsigned>(st.wMilliseconds)
  );
}

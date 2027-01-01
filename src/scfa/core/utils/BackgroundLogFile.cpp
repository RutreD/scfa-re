// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "scfa/core/utils/BackgroundLogFile.h"

#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <mutex>
#include <streambuf>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>

#include "scfa/core/utils/LogTextQueue.h"

namespace scfa
{
  bool log_Background = true;

  namespace
  {
    /**
     * Past this much text waiting, the logging thread writes it itself (the writer thread fell behind).
     */
    constexpr std::size_t kMaxPendingBytes = 16U << 20U;

    /**
     * A stream buffer over a C file whose text the writer thread writes.
     */
    class BackgroundFileBuf final : public std::streambuf
    {
    public:
      explicit BackgroundFileBuf(
        std::FILE* const file
      )
        : mFile(file)
      {
        (void)std::setvbuf(mFile, mFileBuffer, _IOFBF, sizeof(mFileBuffer)); // else the first write allocates one
        try {
          mWriter = std::thread([this] {
            WriterLoop();
          });
        } catch (const std::system_error&) {
          mStop = true; // each flush writes on the thread that logged
        }
      }

      ~BackgroundFileBuf() override
      {
        StopWriter();
        std::fclose(mFile);
      }

      /**
       * From here on each flush writes on the thread that logged.
       */
      void StopWriter()
      {
        {
          const std::lock_guard<std::mutex> guard(mWakeLock);
          mStop = true;
        }
        mWake.notify_all();
        if (mWriter.joinable()) {
          mWriter.join();
        }
        WritePendingNow();
      }

      BackgroundFileBuf(const BackgroundFileBuf&) = delete;
      BackgroundFileBuf& operator=(const BackgroundFileBuf&) = delete;

      /**
       * The crash path's write: skipped when the text or the file is held elsewhere. Neither takes nor frees memory.
       */
      void TryWritePendingNow() noexcept
      {
        mText.TryWriteOut([this](const std::string& text) {
          WriteText(text);
        });
      }

    protected:
      int_type overflow(
        const int_type ch
      ) override
      {
        if (traits_type::eq_int_type(ch, traits_type::eof())) {
          return traits_type::not_eof(ch);
        }
        const char c = traits_type::to_char_type(ch);
        Append(&c, 1);
        return ch;
      }

      std::streamsize xsputn(
        const char* const text,
        const std::streamsize count
      ) override
      {
        if (count > 0) {
          Append(text, static_cast<std::size_t>(count));
        }
        return count;
      }

      int sync() override
      {
        if (!log_Background || !AskWriter()) {
          WritePendingNow();
        }
        return 0;
      }

    private:
      /**
       * False once the writer has ended.
       */
      bool AskWriter()
      {
        {
          const std::lock_guard<std::mutex> guard(mWakeLock);
          if (mStop) {
            return false;
          }
          mFlushWanted = true;
        }
        mWake.notify_one();
        return true;
      }

      void Append(
        const char* const text,
        const std::size_t count
      )
      {
        if (mText.Append({text, count}) > kMaxPendingBytes) {
          WritePendingNow();
        }
      }

      void WritePendingNow()
      {
        mText.WriteOut([this](const std::string& text) {
          WriteText(text);
        });
      }

      /**
       * Called by mText alone, one thread at a time.
       */
      void WriteText(
        const std::string& text
      ) noexcept
      {
        (void)std::fwrite(text.data(), 1U, text.size(), mFile);
        (void)std::fflush(mFile);
      }

      void WriterLoop()
      {
        std::unique_lock<std::mutex> wake(mWakeLock);
        while (!mStop) {
          mWake.wait_for(wake, std::chrono::milliseconds(100), [this] {
            return mStop || mFlushWanted;
          });
          mFlushWanted = false;
          wake.unlock();
          WritePendingNow();
          wake.lock();
        }
      }

      char mFileBuffer[8192]; // mFile's, which the destructor closes first
      std::FILE* mFile = nullptr;
      LogTextQueue mText;   // the writes to mFile go through it, so they keep the order of the messages
      std::mutex mWakeLock; // mFlushWanted, mStop
      std::condition_variable mWake;
      bool mFlushWanted = false;
      bool mStop = false;
      std::thread mWriter;
    };

    /**
     * The one `/log` file's stream; never freed before the end of the process.
     */
    class BackgroundLogStream final : public std::ostream
    {
    public:
      explicit BackgroundLogStream(
        std::FILE* const file
      )
        : std::ostream(nullptr)
        , mBuffer(file)
      {
        rdbuf(&mBuffer);
      }

      ~BackgroundLogStream() override;

      BackgroundFileBuf mBuffer;
    };

    BackgroundLogStream* sStream = nullptr;

    BackgroundLogStream::~BackgroundLogStream()
    {
      if (sStream == this) {
        sStream = nullptr;
      }
    }
  } // namespace

  std::ostream* OpenBackgroundLogFile(
    const char* const path
  )
  {
    std::FILE* const file = std::fopen(path, "w"); // text mode, as std::ofstream(path, out | trunc)
    if (file == nullptr) {
      return nullptr;
    }
    auto* const stream = new BackgroundLogStream(file);
    sStream = stream;
    return stream;
  }

  void StopBackgroundLog()
  {
    if (sStream != nullptr) {
      sStream->mBuffer.StopWriter();
    }
  }

  void FlushBackgroundLog() noexcept
  {
    if (sStream != nullptr) {
      sStream->mBuffer.TryWritePendingNow();
    }
  }
} // namespace scfa

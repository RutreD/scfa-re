// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (issue #561): platform::local on named pipes (src/platform/LocalSocket.h). Reads
// wait by looking at the pipe (PeekNamedPipe) every few milliseconds rather than with overlapped I/O: the traffic is a
// few small messages a minute, and a handle without overlapped I/O keeps writes plain.

#include "platform/LocalSocket.h"

#include <algorithm>
#include <thread>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

namespace platform::local
{
  namespace
  {
    std::wstring Widen(
      const std::string& text
    )
    {
      if (text.empty()) {
        return {};
      }
      const int count = ::MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
      std::wstring out(static_cast<std::size_t>(count), L'\0');
      (void)::MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), count);
      return out;
    }

    std::string ErrorText(
      const char* const what,
      const DWORD code
    )
    {
      return std::string(what) + " failed (Windows error " + std::to_string(code) + ")";
    }

    class PipeStream final : public Stream
    {
    public:
      /**
       * `overlapped`: the handle was opened with FILE_FLAG_OVERLAPPED, so a write can give up (kWriteLimit).
       */
      PipeStream(
        const HANDLE pipe,
        const bool overlapped
      )
        : pipe_(pipe)
        , overlapped_(overlapped)
        , event_(overlapped ? ::CreateEventW(nullptr, TRUE, FALSE, nullptr) : nullptr)
      {}

      ~PipeStream() override
      {
        ::CloseHandle(pipe_);
        if (event_ != nullptr) {
          ::CloseHandle(event_);
        }
      }

      PipeStream(const PipeStream&) = delete;
      PipeStream& operator=(const PipeStream&) = delete;

      std::expected<void, std::string> Write(
        const void* const data,
        const std::size_t size
      ) override
      {
        const auto* bytes = static_cast<const char*>(data);
        std::size_t left = size;
        while (left > 0) {
          DWORD written = 0;
          const DWORD chunk = static_cast<DWORD>(std::min<std::size_t>(left, 64 * 1024));
          if (const DWORD error = Transfer(bytes, nullptr, chunk, written); error != ERROR_SUCCESS) {
            return std::unexpected(
              error == ERROR_TIMEOUT ? std::string("the other side stopped reading") : ErrorText("WriteFile", error)
            );
          }
          bytes += written;
          left -= written;
        }
        return {};
      }

      std::expected<std::size_t, std::string> Read(
        void* const into,
        const std::size_t max,
        const std::chrono::milliseconds wait
      ) override
      {
        const auto until = std::chrono::steady_clock::now() + wait;
        for (;;) {
          DWORD available = 0;
          if (!::PeekNamedPipe(pipe_, nullptr, 0, nullptr, &available, nullptr)) {
            return std::unexpected(ErrorText("PeekNamedPipe", ::GetLastError()));
          }
          if (available > 0) {
            DWORD got = 0;
            const DWORD want = static_cast<DWORD>(std::min<std::size_t>({max, available, 64 * 1024}));
            if (const DWORD error = Transfer(nullptr, into, want, got); error != ERROR_SUCCESS) {
              return std::unexpected(ErrorText("ReadFile", error));
            }
            return static_cast<std::size_t>(got);
          }
          if (std::chrono::steady_clock::now() >= until) {
            return std::size_t{0};
          }
          std::this_thread::sleep_for(std::chrono::milliseconds(4));
        }
      }

    private:
      /**
       * One WriteFile (`out`) or ReadFile (`in`); ERROR_SUCCESS or the error.
       */
      DWORD Transfer(
        const void* const out,
        void* const in,
        const DWORD size,
        DWORD& done
      )
      {
        done = 0;
        if (!overlapped_) {
          const BOOL ok = out != nullptr ? ::WriteFile(pipe_, out, size, &done, nullptr)
                                         : ::ReadFile(pipe_, in, size, &done, nullptr);
          return ok ? ERROR_SUCCESS : ::GetLastError();
        }
        if (event_ == nullptr) {
          return ERROR_INVALID_HANDLE;
        }
        OVERLAPPED io{};
        io.hEvent = event_;
        (void)::ResetEvent(event_);
        const BOOL ok =
          out != nullptr ? ::WriteFile(pipe_, out, size, nullptr, &io) : ::ReadFile(pipe_, in, size, nullptr, &io);
        if (!ok) {
          const DWORD error = ::GetLastError();
          if (error != ERROR_IO_PENDING) {
            return error;
          }
          if (::WaitForSingleObject(event_, kWriteLimit) != WAIT_OBJECT_0) {
            (void)::CancelIoEx(pipe_, &io);
            // Waits for the cancel; a transfer that finished meanwhile counts.
            return ::GetOverlappedResult(pipe_, &io, &done, TRUE) ? ERROR_SUCCESS : ERROR_TIMEOUT;
          }
        }
        return ::GetOverlappedResult(pipe_, &io, &done, FALSE) ? ERROR_SUCCESS : ::GetLastError();
      }

      static constexpr DWORD kWriteLimit = 2000;

      HANDLE pipe_;
      bool overlapped_;
      HANDLE event_;
    };

    class PipeListener final : public Listener
    {
    public:
      explicit PipeListener(
        std::wstring name
      )
        : name_(std::move(name))
      {}

      ~PipeListener() override
      {
        if (pending_ != INVALID_HANDLE_VALUE) {
          ::CloseHandle(pending_);
        }
      }

      PipeListener(const PipeListener&) = delete;
      PipeListener& operator=(const PipeListener&) = delete;

      /**
       * A new instance of the pipe for the next client, in no-wait mode so that Accept can poll it.
       */
      std::expected<void, std::string> Open()
      {
        pending_ = ::CreateNamedPipeW(
          name_.c_str(),
          PIPE_ACCESS_DUPLEX,
          PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_NOWAIT,
          PIPE_UNLIMITED_INSTANCES,
          64 * 1024,
          64 * 1024,
          0,
          nullptr
        );
        if (pending_ == INVALID_HANDLE_VALUE) {
          return std::unexpected(ErrorText("CreateNamedPipeW", ::GetLastError()));
        }
        return {};
      }

      std::expected<std::unique_ptr<Stream>, std::string> Accept(
        const std::chrono::milliseconds wait
      ) override
      {
        const auto until = std::chrono::steady_clock::now() + wait;
        for (;;) {
          // In no-wait mode ConnectNamedPipe answers at once: ERROR_PIPE_CONNECTED once a client is there,
          // ERROR_NO_DATA when one came and already closed, ERROR_PIPE_LISTENING while none has.
          const BOOL connected = ::ConnectNamedPipe(pending_, nullptr);
          const DWORD error = connected ? ERROR_PIPE_CONNECTED : ::GetLastError();
          if (error == ERROR_PIPE_CONNECTED || error == ERROR_NO_DATA) {
            DWORD mode = PIPE_READMODE_BYTE | PIPE_WAIT;
            (void)::SetNamedPipeHandleState(pending_, &mode, nullptr, nullptr);
            const HANDLE client = pending_;
            pending_ = INVALID_HANDLE_VALUE;
            if (auto reopened = Open(); !reopened) {
              ::CloseHandle(client);
              return std::unexpected(reopened.error());
            }
            return std::unique_ptr<Stream>(std::make_unique<PipeStream>(client, false));
          }
          if (error != ERROR_PIPE_LISTENING) {
            return std::unexpected(ErrorText("ConnectNamedPipe", error));
          }
          if (std::chrono::steady_clock::now() >= until) {
            return std::unique_ptr<Stream>();
          }
          std::this_thread::sleep_for(std::chrono::milliseconds(4));
        }
      }

    private:
      std::wstring name_;
      HANDLE pending_ = INVALID_HANDLE_VALUE;
    };
  } // namespace

  std::expected<std::unique_ptr<Stream>, std::string> Connect(
    const std::string& address
  )
  {
    const std::wstring name = Widen(address);
    // A pipe whose every instance is taken answers "busy": wait a moment for one, once.
    for (int attempt = 0; attempt < 2; ++attempt) {
      // Overlapped, so a write to a Discord that stopped reading gives up instead of hanging (PipeStream::Transfer).
      const HANDLE pipe = ::CreateFileW(
        name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr
      );
      if (pipe != INVALID_HANDLE_VALUE) {
        return std::unique_ptr<Stream>(std::make_unique<PipeStream>(pipe, true));
      }
      const DWORD error = ::GetLastError();
      if (error != ERROR_PIPE_BUSY || attempt > 0 || !::WaitNamedPipeW(name.c_str(), 1000)) {
        return std::unexpected(ErrorText("CreateFileW", error));
      }
    }
    return std::unexpected(std::string("the pipe stayed busy"));
  }

  std::expected<std::unique_ptr<Listener>, std::string> Listen(
    const std::string& address
  )
  {
    auto listener = std::make_unique<PipeListener>(Widen(address));
    if (auto opened = listener->Open(); !opened) {
      return std::unexpected(opened.error());
    }
    return std::unique_ptr<Listener>(std::move(listener));
  }
} // namespace platform::local

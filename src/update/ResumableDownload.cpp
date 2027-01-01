// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: a download that goes on after the network drops
// (ResumableDownload.h).

#include "update/ResumableDownload.h"

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <system_error>
#include <thread>
#include <utility>

namespace moho
{
  namespace
  {
    std::filesystem::path IdentityFile(
      const std::filesystem::path& part
    )
    {
      std::filesystem::path file = part;
      file += ".id";
      return file;
    }

    std::string ReadText(
      const std::filesystem::path& path
    )
    {
      std::ifstream in(path, std::ios::binary);
      return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }

    /**
     * A number of a header's text, or -1 when there is none.
     */
    long long Number(
      const std::string& text
    )
    {
      if (text.empty() || text.find_first_not_of("0123456789") != std::string::npos) {
        return -1;
      }
      return std::strtoll(text.c_str(), nullptr, 10);
    }

    /**
     * `bytes <first>-<last>/<size or *>` (RFC 9110 14.4): its first byte and the whole size (-1 when unsaid).
     */
    bool ParseContentRange(
      const std::string& text,
      long long& first,
      long long& size
    )
    {
      if (!text.starts_with("bytes ")) {
        return false;
      }
      const std::size_t dash = text.find('-', 6);
      const std::size_t slash = text.find('/', 6);
      if (dash == std::string::npos || slash == std::string::npos || dash > slash) {
        return false;
      }
      first = Number(text.substr(6, dash - 6));
      const std::string whole = text.substr(slash + 1);
      size = whole == "*" ? -1 : Number(whole);
      return first >= 0 && (size >= 0 || whole == "*");
    }

    std::uint64_t SizeOf(
      const std::filesystem::path& path
    )
    {
      std::error_code error;
      const std::uint64_t size =
        std::filesystem::is_regular_file(path, error) ? std::filesystem::file_size(path, error) : 0;
      return error ? 0 : size;
    }

    /**
     * Statuses worth another try: a timeout, too many requests, and the server's own failures.
     */
    bool Passing(
      const long status
    )
    {
      return status == 408 || status == 429 || status >= 500;
    }
  } // namespace

  void DOWNLOAD_DropPart(
    const std::filesystem::path& part
  )
  {
    std::error_code error;
    std::filesystem::remove(part, error);
    std::filesystem::remove(IdentityFile(part), error);
  }

  std::expected<void, std::string> DOWNLOAD_ToPart(
    platform::http::Call call,
    const std::filesystem::path& part,
    const std::string& identity,
    const DownloadWatch& watch,
    const DownloadPolicy& policy
  )
  {
    std::error_code error;
    std::filesystem::create_directories(part.parent_path(), error);
    // A part of something else (another version of the file) is no start for this one.
    if (!identity.empty() && ReadText(IdentityFile(part)) != identity) {
      std::filesystem::remove(part, error);
      std::ofstream id(IdentityFile(part), std::ios::binary | std::ios::trunc);
      id << identity;
    }
    call.method = "GET";
    call.body.clear();
    call.idleTimeoutMs = policy.idleTimeoutMs;
    const std::string headers = call.headers;
    const auto stopped = [&] {
      return watch.stop != nullptr && watch.stop->load();
    };
    int quiet = 0;
    bool waited = false;
    for (;;) {
      if (stopped()) {
        return std::unexpected(std::string("stopped"));
      }
      const std::uint64_t have = SizeOf(part);
      call.headers = headers + (have > 0 ? "Range: bytes=" + std::to_string(have) + "-\r\n" : std::string());
      if (watch.received != nullptr) {
        *watch.received = have;
      }
      std::string why; // why this try failed, when it is worth another
      std::uint64_t got = 0;
      bool startOver = false;
      platform::http::Stream stream;
      const auto status = stream.Open(call);
      if (!status) {
        why = status.error();
      } else if (*status == 416) {
        // The part is past the file's end (it changed on the server): it starts over.
        why = "the server has less than the part holds (HTTP 416)";
        startOver = true;
      } else if (Passing(*status)) {
        why = "the server answered HTTP " + std::to_string(*status);
      } else if (*status != 200 && *status != 206) {
        if (watch.refusal != nullptr) {
          *watch.refusal = *status;
        }
        return std::unexpected("the server answered HTTP " + std::to_string(*status));
      } else {
        const long long length = Number(stream.Header("Content-Length"));
        bool append = false;
        if (*status == 206) {
          long long first = -1;
          long long size = -1;
          if (
            !ParseContentRange(stream.Header("Content-Range"), first, size) || first != static_cast<long long>(have)
          ) {
            why = "the server sent another part than asked for";
            startOver = true;
          } else {
            append = true;
            if (watch.total != nullptr) {
              *watch.total = size >= 0 ? static_cast<std::uint64_t>(size)
                                       : (length >= 0 ? have + static_cast<std::uint64_t>(length) : 0);
            }
          }
        } else if (watch.total != nullptr) {
          *watch.total = length >= 0 ? static_cast<std::uint64_t>(length) : 0;
        }
        if (why.empty()) {
          if (!append && watch.received != nullptr) {
            *watch.received = 0; // the whole file again: the server didn't take the range
          }
          std::ofstream out(part, std::ios::binary | (append ? std::ios::app : std::ios::trunc));
          if (!out) {
            return std::unexpected("can't write the download beside its file");
          }
          for (;;) {
            const auto piece = stream.Read();
            if (!piece) {
              why = piece.error();
              break;
            }
            if (piece->empty()) {
              break;
            }
            if (stopped()) {
              return std::unexpected(std::string("stopped"));
            }
            out.write(piece->data(), static_cast<std::streamsize>(piece->size()));
            if (!out) {
              return std::unexpected("can't write the download beside its file (is the disk full?)");
            }
            got += piece->size();
            if (policy.most != 0 && (append ? have : 0) + got > policy.most) {
              return std::unexpected("the server sent more than " + std::to_string(policy.most) + " bytes");
            }
            if (watch.received != nullptr) {
              *watch.received += piece->size();
            }
            if (waited && watch.waiting) {
              waited = false;
              watch.waiting(std::string(), std::chrono::steady_clock::now());
            }
          }
          out.close(); // a full disk may refuse just the last bytes, which leave the buffer only here
          if (!out) {
            return std::unexpected("can't write the download beside its file (is the disk full?)");
          }
          if (why.empty() && length >= 0 && got < static_cast<std::uint64_t>(length)) {
            why = "the answer broke off at " + std::to_string(got) + " of " + std::to_string(length) + " bytes";
          }
          if (why.empty()) {
            return {};
          }
        }
      }
      stream.Close();
      if (startOver) {
        std::filesystem::remove(part, error);
      }
      quiet = got > 0 ? 0 : quiet + 1;
      if (quiet >= policy.quietTries) {
        return std::unexpected(why + " (gave up after " + std::to_string(quiet) + " tries; what came is kept)");
      }
      // Right after bytes came: again soon. Each try in a row without any: twice as long, up to the longest.
      const int doublings = std::min(std::max(quiet - 1, 0), 10);
      const std::chrono::milliseconds wait = std::min(policy.firstWait * (1 << doublings), policy.longestWait);
      const auto next = std::chrono::steady_clock::now() + wait;
      if (watch.waiting) {
        waited = true;
        watch.waiting(why, next);
      }
      while (std::chrono::steady_clock::now() < next) {
        if (stopped()) {
          return std::unexpected(std::string("stopped"));
        }
        std::this_thread::sleep_for(
          std::chrono::milliseconds(
            std::min<long long>(
              100,
              std::chrono::duration_cast<std::chrono::milliseconds>(next - std::chrono::steady_clock::now()).count() + 1
            )
          )
        );
      }
    }
  }
} // namespace moho

// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (in-game launcher plan, WP4): a match's live replay, passed on to FAF's
// replay service, as FAForeverRustClient's infra/replay_relay.rs and the Python client's fa/replayserver.py do.
// The game streams its replay to /savereplay gpgnet://127.0.0.1:<port>/<uid>/<name>.SCFAreplay, opening with
// "P/<uid>/<name>\0"; FAF's vault entry for the game is built from the streams clients post this way. GET <user
// service>/replay/access gives a one-time WebSocket address; every byte goes there as binary frames, the opening
// kept. After a drop the whole stream is sent again from its start on a new connection: the replay service keeps
// the longest one it got.

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <expected>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>

#include "online/link/LinkSocket.h"
#include "platform/Http.h"

namespace scfa::online
{
  struct ReplayRelaySettings
  {
    std::string userServiceUrl = "https://user.faforever.com";
    /**
     * A WebSocket address used as it is, instead of asking the user service (tests, a local stack).
     */
    std::string webSocketUrl;
    /**
     * Where to reach an address the user service gave, when not at that address itself (another set of FAF's names).
     */
    std::function<std::string(const std::string& url)> reachAt;
    std::string userAgent = "scfa-re-client";
    /**
     * The most a stream may hold (as the Rust client's MAX_REPLAY_BYTES).
     */
    std::size_t maxBytes = 512u * 1024u * 1024u;
    /**
     * How long a live viewer waits for the game to open its local stream (tests use less).
     */
    std::chrono::milliseconds liveOpenWait{30000};
  };

  class ReplayRelay
  {
  public:
    using TokenSource = std::function<std::expected<std::string, std::string>()>;
    /**
     * Takes a game's recording, which is valid only during the call. `whole` is false when the relay stopped reading
     * before the game had closed the recording.
     */
    using KeepRecording = std::function<void(std::string_view recording, bool whole)>;

    explicit ReplayRelay(ReplayRelaySettings settings = {});
    ~ReplayRelay();
    ReplayRelay(const ReplayRelay&) = delete;
    ReplayRelay& operator=(const ReplayRelay&) = delete;

    void SetLog(std::function<void(const char*)> log);
    /**
     * @brief Where the whole recording goes once the game's stream has ended, whether or not FAF gets it.
     *
     * Called once, on a thread of its own beside the upload of the last bytes, with what the game would write to a
     * replay file (without the stream's opening). Not called for a game that sent no recording. Set before Start.
     */
    void SetKeep(KeepRecording keep);
    /**
     * Opens the listener on 127.0.0.1; its port, for the game's /savereplay.
     */
    [[nodiscard]] std::expected<std::uint16_t, std::string> Listen();
    /**
     * Takes the game's stream on a thread of its own and passes it on.
     */
    void Start(TokenSource tokens);
    /**
     * Waits until the stream ended, its last bytes were sent and SetKeep's function is done (or `limit` passed); true
     * when they were sent.
     */
    bool Finish(std::chrono::milliseconds limit);
    /**
     * The match is over: a relay that no game has connected to until now ends, as none will come any more.
     */
    void GameEnded() noexcept
    {
      mGameEnded = true;
    }
    /**
     * Whether it is done, with or without the last bytes sent; Stop then waits for nothing. It comes to that by itself:
     * an upload may take as long as it moves.
     */
    [[nodiscard]] bool Ended();
    /**
     * Ends the upload and waits for the relay; what the game had sent by then is kept.
     */
    void Stop();

    [[nodiscard]] std::uint64_t BytesFromGame() const noexcept
    {
      return mFromGame.load();
    }
    [[nodiscard]] std::uint64_t BytesSent() const noexcept
    {
      return mSent.load();
    }

  private:
    void Run();
    /**
     * Sends what the server hasn't had on this connection, connecting (and sending from the start) first if needed.
     */
    bool Forward();
    /**
     * A connection that failed: logged when the reason differs from the last one; the next try waits 2 s, doubling up
     * to 30 s (the game writes many times a second, and each write would try again).
     */
    void Failed(const std::string& why);
    void Log(const std::string& line) const;

    ReplayRelaySettings mSettings;
    TokenSource mTokens;
    std::function<void(const char*)> mLog;
    KeepRecording mKeep;
    link::SocketHandle mListener = link::kInvalidSocket;
    link::SocketHandle mGame = link::kInvalidSocket;
    platform::http::WebSocket mSocket;
    std::thread mThread;
    std::atomic<bool> mStop{false};
    std::atomic<bool> mGameEnded{false};
    std::atomic<std::uint64_t> mFromGame{0};
    std::atomic<std::uint64_t> mSent{0};
    std::string mStream;       ///< the reader thread's own: every byte the game sent
    std::size_t mSentHere = 0; ///< how much of mStream went out on the current connection
    bool mConnected = false;
    std::chrono::steady_clock::time_point mNextTry{}; ///< no new connection before this, after a failure
    std::chrono::seconds mBackoff{0};
    std::string mLastFailure;
    std::mutex mDoneLock;
    std::condition_variable mDoneSignal;
    bool mDone = false; ///< the stream ended and the relay stopped trying
    bool mAllSent = false;
  };

  /**
   * Watch one running FAF game. Only the engine's matching replay request on loopback gets the stream.
   */
  class LiveReplayViewer
  {
  public:
    explicit LiveReplayViewer(ReplayRelaySettings settings = {});
    ~LiveReplayViewer();
    LiveReplayViewer(const LiveReplayViewer&) = delete;
    LiveReplayViewer& operator=(const LiveReplayViewer&) = delete;

    void Start(ReplayRelay::TokenSource tokens, std::string uid, std::string viewer);
    /**
     * Empty while waiting for the first replay bytes, then a local gpgnet URI or a failure.
     */
    [[nodiscard]] std::expected<std::string, std::string> Poll();
    void Stop();

  private:
    void Run(const ReplayRelay::TokenSource& tokens, const std::string& path);
    ReplayRelaySettings mSettings;
    platform::http::WebSocket mSocket;
    std::thread mThread;
    std::atomic<bool> mStop{false};
    std::mutex mLock;
    std::expected<std::string, std::string> mResult;
  };
} // namespace scfa::online

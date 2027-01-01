// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation: Share to phone, the computer's side (docs/playing/PHONE_SHARE.md). While the
// launcher's Options > Share to phone is on, the computer gives Forged Alliance's files, FAF's game files and the UI
// mods that are on to the Android app on the same network, so the phone needs neither a cable nor a download of FAF's
// files:
//
// - an HTTP server with LocalSend's download API (protocol v2): POST /api/localsend/v2/prepare-download?pin= answers
//   the files and a session once the PIN is right, GET /api/localsend/v2/download?sessionId=&fileId= sends one, from a
//   Range's first byte on when asked, and leaves the connection open for the next one;
// - every second an announcement in LocalSend's form to LocalSend's multicast group, on a port of our own, so the app
//   lists the computer and LocalSend's own apps don't;
// - a page at / for a phone whose camera read the launcher's QR code (http://<address>:<port>/?pin=): a link into the
//   app with the address and the PIN.
//
// Five wrong PINs from one address shut that address out, fifty from all of them stop it, and so do 15 minutes in which
// no phone asks for anything or downloads a file. A connection counts for that, and is safe from having to make room
// for another one, only once it has shown the PIN or a session: anybody on the network can open one.

#include <chrono>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "online/OwnNetworks.h"

namespace scfa::online
{
  /**
   * The HTTP server's port and the announcements': LocalSend's 53317 plus one.
   */
  inline constexpr std::uint16_t kPhoneSharePort = 53318;
  /**
   * LocalSend's group: some Android phones take multicast only in 224.0.0.0/24.
   */
  inline constexpr const char* kPhoneShareGroup = "224.0.0.167";
  /**
   * Wrong PINs from one address after which it is refused, also with the right one.
   */
  inline constexpr int kPhoneShareWrongPins = 5;
  /**
   * Wrong PINs from everywhere that stop the share: far too few to find one of a million by trying.
   */
  inline constexpr int kPhoneShareWrongPinsInAll = 50;

  /**
   * A file the computer gives: its name for the app and where it is.
   */
  struct PhoneShareFile
  {
    /**
     * "fa/<game folder>/...", "faf/bin/init_faf.lua", "faf/gamedata/<package>.nx2", "mods/<mod's folder>/..." or
     * "mods/list.json", with forward slashes.
     */
    std::string name;
    std::filesystem::path path;
    std::uint64_t size = 0;
    /**
     * What it holds, for one that is no file on this computer.
     */
    std::optional<std::string> text{};
  };

  /**
   * What the app takes: Forged Alliance's folders below `game` (gamedata, fonts, sounds, movies, maps, in any case,
   * named in lower case as the app lays them out, GameFiles.java), and from FAF's data folder `faf` its init file and
   * the packages the app's download fetches (FafFiles.PACKAGES), by name. An empty `game` or `faf` gives none of its
   * files; a folder that can't be read is an error, not a shorter list.
   */
  [[nodiscard]] std::expected<std::vector<PhoneShareFile>, std::string>
  PhoneShareFiles(const std::filesystem::path& game, const std::filesystem::path& faf);

  /**
   * The mods' files, and the mods that are left out: "<folder's name>: <why>".
   */
  struct PhoneShareModFiles
  {
    std::vector<PhoneShareFile> files;
    std::vector<std::string> leftOut;
  };

  /**
   * The mods in `folders`, each as "mods/<its folder's name>/...", and "mods/list.json", which holds `list`. What
   * starts with a dot is no part of a mod (.git). A mod goes whole or not at all: one that can't be read is left out,
   * and one whose path is no folder, as it is in an archive.
   */
  [[nodiscard]] PhoneShareModFiles PhoneShareMods(const std::vector<std::filesystem::path>& folders, std::string list);

  /**
   * Orders IPv4 addresses for Share to phone: drops empty, loopback and link-local entries, ranks physical LAN/Wi-Fi
   * adapters ahead of virtual/VPN ones, then the default route's address `primary`, then networks with a gateway,
   * removing duplicates.
   */
  [[nodiscard]] std::vector<std::string>
  OrderPhoneShareAddresses(std::span<const OwnNetwork> networks, std::string_view primary);

  /**
   * This computer's IPv4 addresses on a network, physical LAN adapters first; no loopback or link-local one.
   */
  [[nodiscard]] std::vector<std::string> PhoneShareAddresses();

  struct PhoneShareSettings
  {
    std::vector<PhoneShareFile> files;
    /**
     * Optional Android APK served at GET /apk?pin=<PIN> and linked from the fallback page.
     */
    std::filesystem::path apkPath;
    /**
     * The computer's name in the app's list and on the page.
     */
    std::string alias;
    /**
     * Six digits; empty draws one.
     */
    std::string pin;
    /**
     * Fixed, so that a player can open it in a firewall that asks for numbers. One that is taken gives way to any free
     * one, which State, the QR code and the announcements name. 0 takes any free port (the tests).
     */
    std::uint16_t port = kPhoneSharePort;
    /**
     * Where the server listens: on every network, or on 127.0.0.1 alone (the tests, which so need no firewall rule).
     */
    std::string address = "0.0.0.0";
    bool announce = true;
    std::chrono::seconds idle{15 * 60};
    /**
     * Whether an address may connect at all; empty: every one (LAN games' files go to the local network alone).
     */
    std::function<bool(const std::string& address)> admits;
    /**
     * The page at / for a phone's browser.
     */
    bool page = true;
    /**
     * How long a connection may take to send a request's whole head.
     */
    std::chrono::milliseconds requestTime{10000};
    /**
     * Called on a connection's thread as it ends, for the tests, which hold it there: false once its last answer is
     * out, true once the peer can also see the connection closed. Several threads may be in it at once, and stopping
     * the share waits for them all: whoever holds them lets them go first.
     */
    std::function<void(bool closed)> ending;
  };

  struct PhoneShareState
  {
    bool running = false;
    /**
     * Why it stopped by itself (wrong PINs, no request for a while); empty while it runs and after Stop.
     */
    std::string stopped;
    std::uint16_t port = 0;
    std::string pin;
    /**
     * The address of the phone that last asked with the PIN or a session; empty before any.
     */
    std::string phone;
    /**
     * The bytes of files sent since the start, repeats included, and how many of the files went out to their last
     * byte, each counted once however often a phone asked for it.
     */
    std::uint64_t sent = 0;
    int filesSent = 0;
    /**
     * All files' bytes.
     */
    std::uint64_t total = 0;
    int files = 0;
    /**
     * Optional APK served at /apk?pin=<PIN>: bytes sent so far and whether a full copy finished.
     */
    bool hasApk = false;
    std::uint64_t apkSize = 0;
    std::uint64_t apkSent = 0;
    bool apkDownloaded = false;
    /**
     * Whether the last announcement went out on some network: without one the app lists no computer.
     */
    bool announcing = false;
    /**
     * Downloads currently streaming bytes.
     */
    int activeDownloads = 0;
    /**
     * Seconds since bytes were last sent (or a phone prepared a download); 0 when none yet.
     */
    int idleSeconds = 0;
    /**
     * True once a phone reported transfer completion (/done), no other session is open and no phone is waited for.
     */
    bool finished = false;
    /**
     * True once the phone reported transfer cancellation (/cancel).
     */
    bool cancelled = false;
    /**
     * True once the phone reported how many bytes it actually plans to download (/plan).
     */
    bool hasPlan = false;
    std::uint64_t plannedTotal = 0;
    /**
     * Bytes sent in the sessions that plannedTotal counts: `sent` holds those of earlier tries too.
     */
    std::uint64_t plannedSent = 0;
    int plannedFiles = 0;
  };

  class PhoneShare
  {
  public:
    PhoneShare();
    ~PhoneShare();
    PhoneShare(const PhoneShare&) = delete;
    PhoneShare& operator=(const PhoneShare&) = delete;

    /**
     * Stops a share that runs, then starts this one; why not when the port is taken or the network won't open.
     */
    [[nodiscard]] std::expected<void, std::string> Start(PhoneShareSettings settings);
    /**
     * Stops it and waits for its threads; a transfer under way ends.
     */
    void Stop();
    [[nodiscard]] PhoneShareState State() const;

  private:
    struct Impl;
    std::unique_ptr<Impl> mImpl;
  };

  /**
   * An HTTP request's head as the share reads it.
   */
  struct PhoneShareRequest
  {
    std::string method;
    std::string path;
    /**
     * The query's parameters, percent-decoded.
     */
    std::map<std::string, std::string> query;
    /**
     * The Host header without its port; empty without one.
     */
    std::string host;
    /**
     * The User-Agent header; empty without one.
     */
    std::string userAgent;
    /**
     * "Range: bytes=N-": N. Another range form is no range.
     */
    std::optional<std::uint64_t> rangeFrom;
    /**
     * Whether the connection may stay open for another request: HTTP/1.1 without "Connection: close".
     */
    bool keepAlive = false;
  };

  /**
   * The request line and headers up to the empty line; nothing when they aren't HTTP.
   */
  [[nodiscard]] std::optional<PhoneShareRequest> ParsePhoneShareRequest(std::string_view head);
} // namespace scfa::online

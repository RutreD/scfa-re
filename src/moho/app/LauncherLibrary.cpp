// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (in-game launcher plan, WP5/WP6): the launcher's Replays and Mods pages, engine
// side. Replays on this computer (the game's own replay folder, FAF's client's, and the launcher's downloads) and what
// their heads say, FAF's replays readied to play, and searches and downloads in FAF's replay and mod vaults on threads
// of their own, which the pages ask after each frame (FafLibrary_Job). Nothing here runs until the launcher's Lua calls
// it.

#include <algorithm>
#include "platform/EnvNames.h"
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <expected>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <vector>

#include "scfa/core/diagnostics/BuildInfo.h"
#include "scfa/core/diagnostics/CrashReport.h"
#include "scfa/core/utils/Logging.h"
#include "scfa/gal/Device.hpp"
#include "lua/LuaObject.h"
#include "moho/app/BugReport.h"
#include "moho/app/FetchedFiles.h"
#include "moho/app/LanModInfo.h"
#include "moho/app/LauncherPaths.h"
#include "moho/app/MapGenerator.h"
#include "moho/app/OnlineLauncher.h"
#include "moho/app/ProfileFile.h"
#include "moho/app/SharedMods.h"
#include "update/FafGameFiles.h"
#include "update/ResumableDownload.h"
#include "update/UpdateRules.h"
#include "moho/lua/CScrLuaBinder.h"
#include "moho/lua/CScrLuaInitForm.h"
#include "moho/misc/FileWaitHandleSet.h"
#include "moho/misc/StartupHelpers.h"
#include "moho/sim/CWldSession.h"
#include "moho/sim/DesyncTelemetry.h"
#include "online/FafReplay.h"
#include "online/FafVault.h"
#include "online/LanFiles.h"
#include "online/Zip.h"
#include "platform/Http.h"
#include "platform/LocalTime.h"
#include "platform/PlatformDefines.h"
#include "platform/Process.h"
#if SCFA_PLATFORM_WINDOWS
#include <Windows.h>
#include <shellapi.h>
#elif !SCFA_PLATFORM_ANDROID // Android shares its logs instead (ScfaLogs_Share)
#include "platform/posix/Win32WindowPosix.h"
#endif

namespace
{
  using namespace scfa::online;
  using moho::fetched::StreamFailure;
  using moho::fetched::Unwritable;
  using moho::fetched::WriteWhole;
  using scfa::online::MapFolderOf;

  void LogLine(
    const std::string& line
  )
  {
    scfa::Logf("LIBRARY: %s", line.c_str());
  }

  std::string Lower(
    std::string text
  )
  {
    for (char& c : text) {
      if (c >= 'A' && c <= 'Z') {
        c = static_cast<char>(c - 'A' + 'a');
      }
    }
    return text;
  }

  /**
   * Where FAF's replays download from: the replay host, which sends the request on to the file (no sign-in).
   */
  std::string ReplayBase()
  {
    const char* const test = std::getenv(SCFA_ENV("ONLINE_REPLAY")); // a test hook, unset for players
    return test != nullptr && test[0] != '\0' ? test : moho::ONLINE_ReplayBase();
  }

  std::string UserAgent()
  {
    return std::string("scfa-re-client/") + scfa::diag::BuildVersion();
  }

  std::filesystem::path DownloadsFolder()
  {
    return moho::ONLINE_CacheFolder() / "replays";
  }

  /**
   * A file's last change in seconds since 1970.
   */
  double FileSeconds(
    const std::filesystem::file_time_type written
  )
  {
    // Sample the offset only once so an unchanged file has the same timestamp on the next scan.
    static const auto fileNow = std::filesystem::file_time_type::clock::now();
    static const auto systemNow = std::chrono::system_clock::now();
    const auto system = written - fileNow + systemNow;
    return std::chrono::duration<double>(system.time_since_epoch()).count();
  }

  std::string ReadFile(
    const std::filesystem::path& path,
    const std::size_t limit
  )
  {
    std::ifstream in(path, std::ios::binary);
    std::string bytes;
    bytes.resize(limit);
    in.read(bytes.data(), static_cast<std::streamsize>(limit));
    bytes.resize(static_cast<std::size_t>(in.gcount()));
    return bytes;
  }

  // ---------------------------------------------------------------------------------------------------------------
  // Lua tables.

  void SetField(
    lua_State* const L,
    const char* const key,
    const std::string& value
  )
  {
    lua_pushstring(L, key);
    lua_pushstring(L, value.c_str());
    lua_rawset(L, -3);
  }

  void SetField(
    lua_State* const L,
    const char* const key,
    const double value
  )
  {
    lua_pushstring(L, key);
    lua_pushnumber(L, static_cast<lua_Number>(value));
    lua_rawset(L, -3);
  }

  void SetBool(
    lua_State* const L,
    const char* const key,
    const bool value
  )
  {
    lua_pushstring(L, key);
    lua_pushboolean(L, value ? 1 : 0);
    lua_rawset(L, -3);
  }

  std::string TableString(
    lua_State* const L,
    const int table,
    const char* const key
  )
  {
    lua_pushstring(L, key);
    lua_gettable(L, table);
    std::string value = lua_isstring(L, -1) ? lua_tostring(L, -1) : "";
    lua_pop(L, 1);
    return value;
  }

  double TableNumber(
    lua_State* const L,
    const int table,
    const char* const key,
    const double fallback
  )
  {
    lua_pushstring(L, key);
    lua_gettable(L, table);
    const double value = lua_isnumber(L, -1) ? lua_tonumber(L, -1) : fallback;
    lua_pop(L, 1);
    return value;
  }

  bool TableBool(
    lua_State* const L,
    const int table,
    const char* const key
  )
  {
    lua_pushstring(L, key);
    lua_gettable(L, table);
    const bool value = lua_toboolean(L, -1) != 0;
    lua_pop(L, 1);
    return value;
  }

  void PushStrings(
    lua_State* const L,
    const char* const key,
    const std::vector<std::string>& values
  )
  {
    lua_pushstring(L, key);
    lua_newtable(L);
    int index = 1;
    for (const std::string& value : values) {
      lua_pushstring(L, value.c_str());
      lua_rawseti(L, -2, index++);
    }
    lua_rawset(L, -3);
  }

  // ---------------------------------------------------------------------------------------------------------------
  // Background jobs: one search or download each, on a thread of its own.

  struct Job
  {
    int id = 0;
    std::string kind; ///< "replays", "replay", "mods", "mod", "map", "api", "thumbnail"
    std::thread thread;
    std::atomic<bool> done{false};
    std::atomic<bool> stop{false}; ///< nobody wants it any more (FafLibrary_StopJob), or the game is closing
    std::atomic<std::uint64_t> received{0};
    std::atomic<std::uint64_t> total{0};
    std::mutex lock;
    bool failed = false;
    std::string message;
    std::string path;     ///< a download's file (a mod's folder)
    bool mounted = false; ///< a map or mod is where the game finds it (MountFinishedJob)
    std::string name;     ///< a download's name for the player (the map's or mod's, the replay's game)
    std::string waitWhy;  ///< a download waiting for the network: why, and when it goes again
    std::string step;     ///< a generated map's job: "java", "generator" (their downloads) or "making"
    std::chrono::steady_clock::time_point waitUntil;
    VaultPage page;
    std::vector<VaultReplay> replays;
    std::vector<VaultMod> mods;
    JsonNode answer; ///< a plain API read's answer

    void Fail(
      std::string why
    )
    {
      std::lock_guard<std::mutex> guard(lock);
      failed = true;
      message = std::move(why);
    }
  };

  std::mutex gJobsLock;
  /**
   * Stopped before the end by `LIBRARY_Shutdown`.
   */
  std::map<int, std::shared_ptr<Job>> gJobs;
  int gNextJob = 1;
  std::set<std::string> gPartsInUse; ///< the part files jobs download into now (under gJobsLock)
  std::mutex gInstallLock;           ///< a map or mod being unpacked: two jobs for one never unpack at once
  std::once_flag gPartsPruned;       ///< parts left more than a week ago go, once a session

  int StartJob(
    const std::string& kind,
    std::function<void(Job&)> work,
    std::string name = {}
  )
  {
    auto job = std::make_shared<Job>();
    job->kind = kind;
    job->name = std::move(name);
    {
      std::lock_guard<std::mutex> guard(gJobsLock);
      job->id = gNextJob++;
      gJobs[job->id] = job;
    }
    Job* const raw = job.get();
    job->thread = std::thread([raw, work = std::move(work)] {
      try {
        work(*raw);
      } catch (const std::exception& exception) {
        raw->Fail(std::string("failed: ") + exception.what());
      }
      raw->done = true;
    });
    return job->id;
  }

  /**
   * A link's file name, for a download the launcher gave no name.
   */
  std::string LinkFileName(
    const std::string& url
  )
  {
    std::string path = url.substr(0, url.find_first_of("?#"));
    const std::size_t slash = path.find_last_of('/');
    return slash == std::string::npos ? path : path.substr(slash + 1);
  }

  /**
   * A waiting download's why and seconds until it goes again, into the table on top of the stack.
   */
  void PushWaiting(
    lua_State* const L,
    Job& job
  )
  {
    std::lock_guard<std::mutex> guard(job.lock);
    SetField(L, "name", job.name);
    if (job.waitWhy.empty()) {
      return;
    }
    const auto left = std::chrono::duration_cast<std::chrono::seconds>(
      job.waitUntil - std::chrono::steady_clock::now() + std::chrono::milliseconds(999)
    );
    SetField(L, "waiting", job.waitWhy);
    SetField(L, "retryIn", static_cast<double>(std::max<long long>(0, left.count())));
  }

  /**
   * A job's download of `call` into `body`. It goes through a part file in the launcher's data folder that survives the
   * network (ResumableDownload.h): a dropped connection or a failed name lookup goes on from where it stopped.
   */
  std::expected<void, std::string> JobDownload(
    Job& job,
    const platform::http::Call& call,
    std::string& body,
    const moho::DownloadPolicy& policy = {},
    const bool keepPart = true
  )
  {
    std::string file;
    for (const char c : LinkFileName(call.url)) {
      file += (std::isalnum(static_cast<unsigned char>(c)) || c == '.' || c == '-' || c == '_') ? c : '_';
    }
    char hash[17]{};
    std::snprintf(hash, sizeof(hash), "%016llx", static_cast<unsigned long long>(std::hash<std::string>{}(call.url)));
    // The part of a link another job downloads now (the map a replay needs, fetched from the maps page as well) is
    // that job's: this one takes a part of its own, so two never write one file.
    const std::filesystem::path partial = moho::ONLINE_CacheFolder() / "partial";
    std::call_once(gPartsPruned, [&partial] {
      // A download given up long ago that nobody asked for again: its part isn't kept for ever.
      std::error_code error;
      const auto weekAgo = std::filesystem::file_time_type::clock::now() - std::chrono::hours(24 * 7);
      for (const auto& entry : std::filesystem::directory_iterator(partial, error)) {
        std::error_code ignored;
        if (entry.is_regular_file(ignored) && entry.last_write_time(ignored) < weekAgo) {
          std::filesystem::remove(entry.path(), ignored);
        }
      }
    });
    std::string name = file.substr(0, 64) + "-" + hash;
    bool own = false; // a part of this job's own name, which no later job goes on from
    {
      std::lock_guard<std::mutex> guard(gJobsLock);
      if (!gPartsInUse.insert(name).second) {
        name += "-" + std::to_string(job.id);
        gPartsInUse.insert(name);
        own = true;
      }
    }
    struct Release
    {
      std::string name;
      ~Release()
      {
        std::lock_guard<std::mutex> guard(gJobsLock);
        gPartsInUse.erase(name);
      }
    } release{name};
    const std::filesystem::path part = partial / moho::PathFromUtf8(name + ".part");
    moho::DownloadWatch watch;
    watch.received = &job.received;
    watch.total = &job.total;
    watch.stop = &job.stop;
    watch.waiting = [&job](const std::string& why, const std::chrono::steady_clock::time_point next) {
      {
        std::lock_guard<std::mutex> guard(job.lock);
        job.waitWhy = why;
        job.waitUntil = next;
      }
      LogLine(
        job.kind + " " + job.name + ": " +
        (why.empty() ? "downloading again"
                     : why + "; going on with what came (" + std::to_string(job.received.load()) + " bytes)")
      );
    };
    if (const auto got = moho::DOWNLOAD_ToPart(call, part, call.url, watch, policy); !got) {
      if (own || !keepPart || got.error().starts_with("the server answered HTTP")) {
        moho::DOWNLOAD_DropPart(part); // a refusal (no such file), or a part no later job would go on from
      }
      return got;
    }
    std::ifstream in(part, std::ios::binary);
    body.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    in.close();
    moho::DOWNLOAD_DropPart(part);
    return {};
  }

  /**
   * An API GET with the player's token: the answer's body, or why there is none.
   */
  std::expected<std::string, std::string> ApiGet(
    const std::string& url
  )
  {
    const auto token = moho::ONLINE_AccessToken();
    if (!token) {
      return std::unexpected("sign in to FAF first (" + token.error() + ")");
    }
    platform::http::Call call;
    call.url = url;
    call.userAgent = UserAgent();
    call.headers = "Accept: application/vnd.api+json\r\nAuthorization: Bearer " + *token + "\r\n";
    long status = 0;
    std::string body;
    if (const auto sent = platform::http::Request(call, status, body); !sent) {
      return std::unexpected("FAF's API didn't answer: " + sent.error());
    }
    if (status == 401 || status == 403) {
      return std::unexpected("FAF's API refused this sign-in (HTTP " + std::to_string(status) + ")");
    }
    if (status != 200) {
      return std::unexpected("FAF's API answered HTTP " + std::to_string(status));
    }
    return body;
  }

  /**
   * number FafLibrary_UtcNow(): seconds since 1970 (UTC), for calendars that count from it.
   */
  int UtcNowBody(
    lua_State* const L
  )
  {
    lua_pushnumber(L, static_cast<lua_Number>(std::time(nullptr)));
    return 1;
  }

  /**
   * text FafLibrary_UtcDate(daysAgo): the UTC date that many days back as FAF's API compares times.
   */
  int UtcDateBody(
    lua_State* const L
  )
  {
    const int back = lua_type(L, 1) == LUA_TNUMBER ? static_cast<int>(lua_tonumber(L, 1)) : 0;
    const auto today = std::chrono::floor<std::chrono::days>(std::chrono::system_clock::now());
    const std::chrono::year_month_day day{today - std::chrono::days(back)};
    char text[32];
    std::snprintf(
      text,
      sizeof(text),
      "%04d-%02u-%02uT00:00:00Z",
      static_cast<int>(day.year()),
      static_cast<unsigned>(day.month()),
      static_cast<unsigned>(day.day())
    );
    lua_pushstring(L, text);
    return 1;
  }

  /**
   * text FafLibrary_LocalTime(when): a moment in this computer's time zone, "2026-11-27 14:05". `when` is seconds
   * since 1970 or an ISO 8601 UTC time as FAF's API writes it ("2026-11-27T10:05:00Z"); empty when it is neither.
   */
  int LocalTimeBody(
    lua_State* const L
  )
  {
    std::time_t when = 0;
    if (lua_type(L, 1) == LUA_TNUMBER) {
      when = static_cast<std::time_t>(lua_tonumber(L, 1));
    } else if (lua_isstring(L, 1)) {
      int year = 0;
      int month = 0;
      int day = 0;
      int hour = 0;
      int minute = 0;
      int second = 0;
      if (std::sscanf(lua_tostring(L, 1), "%d-%d-%dT%d:%d:%d", &year, &month, &day, &hour, &minute, &second) < 3) {
        lua_pushstring(L, "");
        return 1;
      }
      const std::chrono::sys_days date = std::chrono::year(year) / std::chrono::month(static_cast<unsigned>(month)) /
        std::chrono::day(static_cast<unsigned>(day));
      when = static_cast<std::time_t>(date.time_since_epoch().count()) * 86400 + hour * 3600 + minute * 60 + second;
    }
    if (when <= 0) {
      lua_pushstring(L, "");
      return 1;
    }
    char text[32] = {};
    if (const std::optional<std::tm> local = platform::LocalTime(when)) {
      std::strftime(text, sizeof(text), "%Y-%m-%d %H:%M", &*local);
    }
    lua_pushstring(L, text);
    return 1;
  }

  // ---------------------------------------------------------------------------------------------------------------
  // Replays on this computer.

  /**
   * Emit each row while the directory entry still holds the size and timestamp returned by
   * enumeration. Reopening every path for both fields is expensive on large Windows libraries.
   */
  void ListFolder(
    lua_State* const L,
    const std::filesystem::path& folder,
    const std::string& source,
    const int depth,
    int& index
  )
  {
    std::error_code error;
    if (folder.empty() || !std::filesystem::is_directory(folder, error)) {
      return;
    }
    for (std::filesystem::directory_iterator it(folder, error), end; !error && it != end; it.increment(error)) {
      const std::filesystem::path& path = it->path();
      if (it->is_directory(error)) {
        if (depth > 0 && path.filename() != "play") {
          ListFolder(L, path, source, depth - 1, index);
        }
        continue;
      }
      const std::string extension = Lower(moho::PathToUtf8(path.extension()));
      if (extension == ".fafreplay" || extension == ".scfareplay") {
        lua_newtable(L);
        SetField(L, "path", moho::PathToUtf8(path));
        SetField(L, "file", moho::PathToUtf8(path.filename()));
        SetField(L, "source", source);
        SetField(L, "size", static_cast<double>(it->file_size(error)));
        const auto written = it->last_write_time(error);
        SetField(L, "time", error ? 0.0 : FileSeconds(written));
        lua_rawseti(L, -2, index++);
      }
    }
  }

  /**
   * table FafLibrary_LocalReplays(): the replays on this computer, each {path, file, source, size, time}: the game's
   * own replay folder and its profiles' (source "game"), FAF's client's (FafDataFolders, "faf").
   */
  int LocalReplaysBody(
    lua_State* const L
  )
  {
    lua_newtable(L);
    int index = 1;
    ListFolder(L, moho::NativeFolder(moho::USER_GetReplayDir().c_str()), "game", 1, index);
    for (const std::filesystem::path& folder : moho::FafDataFolders(moho::ONLINE_InitFiles())) {
      ListFolder(L, folder / "replays", "faf", 0, index);
    }
    ListFolder(L, DownloadsFolder(), "downloads", 0, index);
    return 1;
  }

  /**
   * table|nil, why = FafLibrary_ReplayInfo(path): what a replay's head says: kind ("faf" or "game"), title, map (its
   * folder), featuredMod, uid, launchedAt and gameEnd (seconds since 1970), complete, version, mods (names).
   */
  int ReplayInfoBody(
    lua_State* const L
  )
  {
    const std::filesystem::path path = moho::PathFromUtf8(lua_isstring(L, 1) ? lua_tostring(L, 1) : "");
    if (Lower(moho::PathToUtf8(path.extension())) == ".fafreplay") {
      auto header = ReadFafReplayHeader(ReadFile(path, 16 * 1024));
      if (!header) {
        header = ReadFafReplayHeader(ReadFile(path, 1024 * 1024)); // a head with many mods or players
      }
      if (!header) {
        lua_pushnil(L);
        lua_pushstring(L, header.error().c_str());
        return 2;
      }
      lua_newtable(L);
      SetField(L, "kind", "faf");
      SetField(L, "title", header->String("title"));
      SetField(L, "map", Lower(header->String("mapname")));
      SetField(L, "featuredMod", header->String("featured_mod"));
      SetField(L, "uid", header->String("uid"));
      SetField(L, "host", header->String("host"));
      SetField(L, "launchedAt", header->Number("launched_at"));
      SetField(L, "gameEnd", header->Number("game_end"));
      SetBool(L, "complete", header->Bool("complete"));
      std::vector<std::string> mods;
      if (
        const JsonNode* const simMods = header->Get("sim_mods");
        simMods != nullptr && simMods->kind == JsonNode::Kind::Object
      ) {
        for (const auto& [uid, name] : simMods->members) {
          mods.push_back(name.kind == JsonNode::Kind::String ? name.text : uid);
        }
      }
      PushStrings(L, "mods", mods);
      lua_pushstring(L, "players");
      lua_newtable(L);
      int index = 1;
      if (
        const JsonNode* const teams = header->Get("teams"); teams != nullptr && teams->kind == JsonNode::Kind::Object
      ) {
        for (const auto& [team, logins] : teams->members) {
          if (logins.kind != JsonNode::Kind::Array) {
            continue;
          }
          for (const JsonNode& login : logins.items) {
            lua_newtable(L);
            SetField(L, "name", login.text);
            SetField(L, "team", std::atof(team.c_str()));
            lua_rawseti(L, -2, index++);
          }
        }
      }
      lua_rawset(L, -3);
      return 1;
    }
    const auto summary = ReadGameReplaySummary(ReadFile(path, 4 * 1024 * 1024));
    if (!summary) {
      lua_pushnil(L);
      lua_pushstring(L, summary.error().c_str());
      return 2;
    }
    lua_newtable(L);
    SetField(L, "kind", "game");
    SetField(L, "title", moho::PathToUtf8(path.stem()));
    SetField(L, "map", MapFolderOf(summary->map));
    SetField(L, "version", summary->version);
    std::error_code timeError;
    const auto written = std::filesystem::last_write_time(path, timeError);
    SetField(L, "launchedAt", timeError ? 0.0 : FileSeconds(written));
    PushStrings(L, "mods", summary->mods);
    lua_pushstring(L, "players");
    lua_newtable(L);
    int index = 1;
    for (const std::string& name : summary->players) {
      lua_newtable(L);
      SetField(L, "name", name);
      SetField(L, "team", 0.0);
      lua_rawseti(L, -2, index++);
    }
    lua_rawset(L, -3);
    return 1;
  }

  /**
   * ok, path|why = FafLibrary_PrepareReplay(path): a file LaunchReplaySession can play. The game's own replays as
   * they are; a FAF replay decoded into the launcher's play folder first.
   */
  int PrepareReplayBody(
    lua_State* const L
  )
  {
    const auto play = moho::LIBRARY_PlayableReplay(lua_isstring(L, 1) ? lua_tostring(L, 1) : "");
    lua_pushboolean(L, play ? 1 : 0);
    lua_pushstring(L, play ? play->c_str() : play.error().c_str());
    return 2;
  }

  /**
   * seconds|nil, why = FafLibrary_ReplayLength(path): how long the game in a replay ran in game time (its beats, 10 a
   * second), read from the whole file (a FAF replay decoded first). For the selected replay, not for a list.
   */
  int ReplayLengthBody(
    lua_State* const L
  )
  {
    const std::filesystem::path path = moho::PathFromUtf8(lua_isstring(L, 1) ? lua_tostring(L, 1) : "");
    std::error_code error;
    const auto size = std::filesystem::file_size(path, error);
    if (error || size > 512u * 1024u * 1024u) {
      lua_pushnil(L);
      lua_pushstring(L, "can't read the replay");
      return 2;
    }
    std::string stream = ReadFile(path, static_cast<std::size_t>(size));
    if (Lower(moho::PathToUtf8(path.extension())) == ".fafreplay") {
      auto file = DecodeFafReplay(stream);
      if (!file) {
        lua_pushnil(L);
        lua_pushstring(L, file.error().c_str());
        return 2;
      }
      stream = std::move(file->stream);
    }
    const auto summary = ReadGameReplaySummary(stream, true);
    if (!summary || summary->beats < 0) {
      lua_pushnil(L);
      lua_pushstring(L, summary ? "its commands can't be read" : summary.error().c_str());
      return 2;
    }
    lua_pushnumber(L, static_cast<lua_Number>(static_cast<double>(summary->beats) / 10.0));
    return 1;
  }

  // ---------------------------------------------------------------------------------------------------------------
  // The vaults.

  /**
   * A number the table has under `key`, or none (absent, or not a number).
   */
  std::optional<int> TableInt(
    lua_State* const L,
    const int table,
    const char* const key
  )
  {
    lua_pushstring(L, key);
    lua_gettable(L, table);
    std::optional<int> value;
    if (lua_isnumber(L, -1)) {
      value = static_cast<int>(lua_tonumber(L, -1));
    }
    lua_pop(L, 1);
    return value;
  }

  /**
   * How many players a name typed in part may stand for; more, and the search asks for more of the name.
   */
  constexpr int kMaxNameMatches = 100;

  /**
   * id = FafLibrary_SearchReplays{player=, exact=, map=, mapAuthor=, title=, host=, id=, mod=, leaderboard=, faction=,
   * victory=, rated=, rankedMap=, minRating=, maxRating=, minMinutes=, maxMinutes=, minReview=, mapMinPlayers=.
   */
  int SearchReplaysBody(
    lua_State* const L
  )
  {
    ReplayQuery query;
    bool exact = true;
    if (lua_istable(L, 1)) {
      query.player = TableString(L, 1, "player");
      lua_pushstring(L, "exact");
      lua_gettable(L, 1);
      exact = lua_isnil(L, -1) || lua_toboolean(L, -1) != 0;
      lua_pop(L, 1);
      query.map = TableString(L, 1, "map");
      query.mapAuthor = TableString(L, 1, "mapAuthor");
      query.title = TableString(L, 1, "title");
      query.host = TableString(L, 1, "host");
      query.featuredMod = TableString(L, 1, "mod");
      query.leaderboard = TableString(L, 1, "leaderboard");
      query.faction = TableString(L, 1, "faction");
      query.victoryCondition = TableString(L, 1, "victory");
      query.id = TableString(L, 1, "id");
      query.ratedOnly = TableBool(L, 1, "rated");
      query.rankedMapOnly = TableBool(L, 1, "rankedMap");
      query.minRating = TableInt(L, 1, "minRating");
      query.maxRating = TableInt(L, 1, "maxRating");
      query.minMinutes = TableInt(L, 1, "minMinutes");
      query.maxMinutes = TableInt(L, 1, "maxMinutes");
      query.mapMinPlayers = TableInt(L, 1, "mapMinPlayers");
      query.mapMaxPlayers = TableInt(L, 1, "mapMaxPlayers");
      if (const double review = TableNumber(L, 1, "minReview", 0); review > 0) {
        query.minReviewScore = review;
      }
      query.after = TableString(L, 1, "after");
      query.before = TableString(L, 1, "before");
      if (const double days = TableNumber(L, 1, "days", 0); days > 0 && query.after.empty()) {
        query.after = IsoTime(static_cast<double>(std::time(nullptr)) - days * 86400.0);
      }
      if (const std::string sort = TableString(L, 1, "sort"); !sort.empty()) {
        query.sort = sort;
      }
      query.page = static_cast<int>(TableNumber(L, 1, "page", 1));
      query.pageSize = static_cast<int>(TableNumber(L, 1, "pageSize", 30));
    }
    const std::string apiBase = moho::ONLINE_ApiBase();
    const std::string part = exact ? std::string() : RsqlSafe(query.player);
    lua_pushnumber(L, static_cast<lua_Number>(StartJob("replays", [apiBase, part, query](Job& job) mutable {
      // A slow answer: what makes a search slow, said where the player sees it.
      const auto failed = [&job](const std::string& why) {
        job.Fail(
          why.find("timed out") != std::string::npos
            ? "FAF's API took too long to answer. Try a shorter period, or fewer filters that match part of a name."
            : why
        );
      };
      std::string note;
      if (!part.empty()) {
        // Part of a name: the players it fits first (one table, quick), then their games by id.
        const auto players = ApiGet(PlayerSearchUrl(apiBase, part, kMaxNameMatches));
        if (!players) {
          failed(players.error());
          return;
        }
        VaultPage found;
        const auto rows = ReadPlayerPage(*players, &found);
        if (!rows) {
          failed(rows.error());
          return;
        }
        if (rows->empty()) {
          std::lock_guard<std::mutex> guard(job.lock);
          job.message = "No player's name has \"" + part + "\" in it.";
          return;
        }
        if (found.totalRecords > kMaxNameMatches) {
          job.Fail(
            std::to_string(found.totalRecords) + " players' names have \"" + part +
            "\" in them: type more of the name, or tick Exact name."
          );
          return;
        }
        std::string logins;
        for (const VaultPlayer& player : *rows) {
          query.playerIds.push_back(player.id);
          if (query.playerIds.size() <= 5) {
            logins += (logins.empty() ? "" : ", ") + player.login;
          }
        }
        note = rows->size() == 1
          ? "Games of " + logins
          : "Games of " + std::to_string(rows->size()) + " players: " + logins + (rows->size() > 5 ? ", ..." : "");
      }
      const auto body = ApiGet(ReplaySearchUrl(apiBase, query));
      if (!body) {
        failed(body.error());
        return;
      }
      VaultPage page;
      auto rows = ReadReplayPage(*body, &page);
      if (!rows) {
        failed(rows.error());
        return;
      }
      std::lock_guard<std::mutex> guard(job.lock);
      job.page = page;
      job.replays = std::move(*rows);
      job.message = note;
    })));
    return 1;
  }

  /**
   * id = FafLibrary_DownloadReplay(gameId): the game's replay into the launcher's replay folder.
   */
  int DownloadReplayBody(
    lua_State* const L
  )
  {
    std::string id = lua_isstring(L, 1) ? lua_tostring(L, 1) : "";
    if (id.empty() || id.find_first_not_of("0123456789") != std::string::npos) {
      lua_pushnil(L);
      return 1;
    }
    // The replay host leads to the file's usual address, so through the relay in Russia the file itself is asked for.
    const bool relayed = moho::ONLINE_ThroughRelay() && std::getenv(SCFA_ENV("ONLINE_REPLAY")) == nullptr;
    const std::string url =
      relayed ? ReplayFileUrl(moho::ONLINE_ContentBase(), id) : ReplayDownloadUrl(ReplayBase(), id);
    const std::filesystem::path target = DownloadsFolder() / (id + ".fafreplay");
    const std::string name = lua_isstring(L, 2) ? lua_tostring(L, 2) : "the replay of game " + id;
    lua_pushnumber(L, static_cast<lua_Number>(StartJob("replay", [url, target](Job& job) {
      platform::http::Call call;
      call.url = url;
      call.userAgent = UserAgent();
      std::string body;
      if (const auto got = JobDownload(job, call, body); !got) {
        job.Fail(
          got.error() == "the server answered HTTP 404" ? std::string("FAF has no replay of this game")
                                                        : "the replay didn't download: " + got.error()
        );
        return;
      }
      if (const auto header = ReadFafReplayHeader(body); !header) {
        job.Fail("what downloaded isn't a FAF replay");
        return;
      }
      if (const auto written = WriteWhole(target, body); !written) {
        job.Fail(written.error());
        return;
      }
      LogLine("downloaded " + moho::PathToUtf8(target) + " (" + std::to_string(body.size()) + " bytes)");
      std::lock_guard<std::mutex> guard(job.lock);
      job.path = moho::PathToUtf8(target);
    }, name)));
    return 1;
  }

  // ---------------------------------------------------------------------------------------------------------------
  // Mods.

  /**
   * The vault folder that the player's FAF client chose: `custom_vault_path` in FAF's fa_path.lua beside the bin folder
   * the game runs from, as its init file reads it. Empty without one.
   */
  std::filesystem::path ClientVaultFolder()
  {
    if (const std::filesystem::path test = moho::PathFromEnv(SCFA_ENV("ONLINE_VAULT")); !test.empty()) {
      return test; // a test hook, unset for players
    }
    if (const std::filesystem::path init = moho::ONLINE_InitFile(); !init.empty()) {
      std::error_code error;
      const std::filesystem::path paths =
        std::filesystem::absolute(init, error).parent_path().parent_path() / "fa_path.lua";
      const std::string text = ReadFile(paths, 64 * 1024);
      const std::size_t key = text.find("custom_vault_path");
      const std::size_t open = key == std::string::npos ? std::string::npos : text.find('"', key);
      const std::size_t close = open == std::string::npos ? std::string::npos : text.find('"', open + 1);
      if (close != std::string::npos && close > open + 1) {
        return moho::PathFromUtf8(text.substr(open + 1, close - open - 1));
      }
    }
    return {};
  }

  /**
   * The vault folder of FAF's game files (maps, mods): the client's, else the one that the init file mounts itself.
   */
  std::filesystem::path VaultFolder()
  {
    const std::filesystem::path client = ClientVaultFolder();
    return client.empty() ? moho::NativeFolder(moho::USER_GetAppDocDir().c_str()) : client;
  }

  std::filesystem::path ModsFolder()
  {
    return VaultFolder() / "mods";
  }

  /**
   * The player's mods, and those the game fetched for a replay (FetchedFiles.h).
   */
  moho::fetched::Folders ModFolders()
  {
    const std::filesystem::path cache = moho::ONLINE_CacheFolder();
    const std::filesystem::path own = ModsFolder();
    return {own, cache == moho::ONLINE_DataFolder() ? own : cache / "mods"};
  }

  /**
   * Where mods may download from: the FAF server's content server (the FAF clients' rule), or a test stack's.
   */
  bool AllowedModUrl(
    const std::string& url
  )
  {
    if (url.rfind(moho::ONLINE_ContentBase() + "/", 0) == 0) {
      return true;
    }
    const char* const test = std::getenv(SCFA_ENV("ONLINE_CONTENT")); // a test hook, unset for players
    return test != nullptr && test[0] != '\0' && url.rfind(test, 0) == 0;
  }

  /**
   * FAF's website for its news: the chosen server's, or SCFA_ONLINE_NEWS (a test hook, unset for players).
   */
  std::string NewsBase()
  {
    const char* const test = std::getenv(SCFA_ENV("ONLINE_NEWS"));
    return test != nullptr && test[0] != '\0' ? std::string(test) : moho::ONLINE_WebsiteBase();
  }

  /**
   * A picture the launcher may download and keep: from FAF's content server, or a news post's from FAF's website.
   */
  bool AllowedPictureUrl(
    const std::string& url
  )
  {
    return AllowedModUrl(url) || url.rfind(NewsBase() + "/wp-content/uploads/", 0) == 0;
  }

  /**
   * id = FafLibrary_News{page=, categories=}: one page of FAF's news posts (the website's WordPress API, with their
   * authors, categories and pictures), as the job's data; with categories (the site's category ids, "23,245").
   */
  int NewsBody(
    lua_State* const L
  )
  {
    int page = 1;
    std::string categories;
    bool categoryList = false;
    if (lua_istable(L, 1)) {
      lua_pushstring(L, "page");
      lua_gettable(L, 1);
      if (lua_isnumber(L, -1)) {
        page = std::max(1, std::min(100, static_cast<int>(lua_tonumber(L, -1))));
      }
      lua_pop(L, 1);
      lua_pushstring(L, "categories");
      lua_gettable(L, 1);
      if (lua_isstring(L, -1)) {
        // Only ids and commas reach the address.
        for (const char c : std::string(lua_tostring(L, -1))) {
          if ((std::isdigit(static_cast<unsigned char>(c)) != 0 || c == ',') && categories.size() < 120) {
            categories += c;
          }
        }
      }
      lua_pop(L, 1);
      lua_pushstring(L, "list");
      lua_gettable(L, 1);
      categoryList = lua_isstring(L, -1) && std::string(lua_tostring(L, -1)) == "categories";
      lua_pop(L, 1);
    }
    std::string url = NewsBase() + "/wp-json/wp/v2/posts?_embed=1&per_page=12&page=" + std::to_string(page);
    if (categoryList) {
      url = NewsBase() + "/wp-json/wp/v2/categories?per_page=100&_fields=id,name,slug,count";
    } else if (!categories.empty()) {
      url += "&categories=" + categories;
    }
    lua_pushnumber(L, static_cast<lua_Number>(StartJob("api", [url](Job& job) {
      platform::http::Call call;
      call.url = url;
      call.userAgent = UserAgent();
      call.headers = "Accept: application/json\r\n";
      long status = 0;
      std::string body;
      if (const auto sent = platform::http::Request(call, status, body); !sent) {
        job.Fail("FAF's website didn't answer: " + sent.error());
        return;
      }
      if (status == 400) { // WordPress answers a page past the last with 400
        body = "[]";
      } else if (status != 200) {
        job.Fail("FAF's website answered HTTP " + std::to_string(status));
        return;
      }
      auto parsed = ParseJson(body);
      if (!parsed) {
        job.Fail("FAF's website answered with something that isn't JSON");
        return;
      }
      std::lock_guard<std::mutex> guard(job.lock);
      job.answer = std::move(*parsed);
    })));
    return 1;
  }

  // ---------------------------------------------------------------------------------------------------------------
  // Reviews: the player's own review of a map, mod or game written to FAF's API (JSON:API, as the FAF client writes
  // them: POST to the version's reviews, PATCH and DELETE on the review). Only these: the requests are built here from
  // a score and a text, never from a path or a body the Lua gives.

  struct ReviewKind
  {
    const char* kind;    ///< what the Lua names: "map", "mod", "game"
    const char* subject; ///< the reviewed resource: mapVersion, modVersion, game
    const char* review;  ///< the review resource
  };

  constexpr ReviewKind kReviewKinds[] = {
    {"map", "mapVersion", "mapVersionReview"},
    {"mod", "modVersion", "modVersionReview"},
    {"game", "game", "gameReview"},
  };

  const ReviewKind* FindReviewKind(
    const std::string& kind
  )
  {
    for (const ReviewKind& known : kReviewKinds) {
      if (kind == known.kind) {
        return &known;
      }
    }
    return nullptr;
  }

  bool AllDigits(
    const std::string& text
  )
  {
    return !text.empty() && text.size() < 20 && text.find_first_not_of("0123456789") == std::string::npos;
  }

  /**
   * An authorised write to FAF's API: the answer's body ("" for 204), or why it failed (FAF's own words when given).
   */
  std::expected<std::string, std::string> ApiSend(
    const std::string& method,
    const std::string& url,
    const std::string& body
  )
  {
    const auto token = moho::ONLINE_AccessToken();
    if (!token) {
      return std::unexpected("sign in to FAF first (" + token.error() + ")");
    }
    platform::http::Call call;
    call.method = method;
    call.url = url;
    call.body = body;
    call.userAgent = UserAgent();
    call.headers = "Accept: application/vnd.api+json\r\nAuthorization: Bearer " + *token + "\r\n";
    if (!body.empty()) {
      call.headers += "Content-Type: application/vnd.api+json\r\n";
    }
    long status = 0;
    std::string answer;
    if (const auto sent = platform::http::Request(call, status, answer); !sent) {
      return std::unexpected("FAF's API didn't answer: " + sent.error());
    }
    if (status >= 200 && status < 300) {
      return answer;
    }
    std::string why = "FAF's API answered HTTP " + std::to_string(status);
    if (const auto parsed = ParseJson(answer); parsed) {
      if (
        const JsonNode* const errors = parsed->Get("errors");
        errors != nullptr && errors->kind == JsonNode::Kind::Array && !errors->items.empty()
      ) {
        const std::string detail = errors->items[0].String("detail");
        const std::string title = errors->items[0].String("title");
        if (!detail.empty() || !title.empty()) {
          why += ": " + (detail.empty() ? title : detail);
        }
      }
    }
    return std::unexpected(why);
  }

  /**
   * The job of a review write: its answer as the job's data (an empty object for 204).
   */
  int ReviewJob(
    lua_State* const L,
    std::string method,
    std::string url,
    std::string body
  )
  {
    lua_pushnumber(L, static_cast<lua_Number>(StartJob("api", [method, url, body](Job& job) {
      const auto answer = ApiSend(method, url, body);
      if (!answer) {
        job.Fail(answer.error());
        return;
      }
      auto parsed =
        answer->empty() ? std::expected<JsonNode, std::string>(scfa::online::JsonObject({})) : ParseJson(*answer);
      if (!parsed) {
        parsed = scfa::online::JsonObject({});
      }
      LogLine(method + " " + url.substr(url.find("/data/")) + ": done");
      std::lock_guard<std::mutex> guard(job.lock);
      job.answer = std::move(*parsed);
    })));
    return 1;
  }

  /**
   * id, why = FafLibrary_SaveReview{kind=, subject=, review=, player=, score=, text=}: the player's review of a map,
   * mod or game ("map", "mod", "game"): a new one on version or game `subject` by `player` (their FAF id).
   */
  int SaveReviewBody(
    lua_State* const L
  )
  {
    if (!lua_istable(L, 1)) {
      lua_pushnil(L);
      lua_pushstring(L, "FafLibrary_SaveReview takes a table");
      return 2;
    }
    const ReviewKind* const kind = FindReviewKind(TableString(L, 1, "kind"));
    const std::string subject = TableString(L, 1, "subject");
    const std::string review = TableString(L, 1, "review");
    const std::string player = TableString(L, 1, "player");
    const std::string text = TableString(L, 1, "text");
    lua_pushstring(L, "score");
    lua_gettable(L, 1);
    const int score = lua_isnumber(L, -1) ? static_cast<int>(lua_tonumber(L, -1)) : 0;
    lua_pop(L, 1);
    const char* why = nullptr;
    if (kind == nullptr) {
      why = "not a kind of review (map, mod, game)";
    } else if (score < 1 || score > 5) {
      why = "a review's score is 1 to 5";
    } else if (text.size() > 2000) {
      why = "the review's text is too long";
    } else if (review.empty() ? (!AllDigits(subject) || !AllDigits(player)) : !AllDigits(review)) {
      why = "the review names no version and player, or no review";
    }
    if (why != nullptr) {
      lua_pushnil(L);
      lua_pushstring(L, why);
      return 2;
    }
    using scfa::online::JsonDigits;
    using scfa::online::JsonNumber;
    using scfa::online::JsonObject;
    using scfa::online::JsonString;
    const auto attributes = JsonObject({{"score", JsonNumber(score)}, {"text", JsonString(text)}});
    if (review.empty()) {
      const std::string body = scfa::online::ToJson(JsonObject(
        {{"data",
          JsonObject({
            {"type", JsonString(kind->review)},
            {"attributes", attributes},
            {"relationships",
             JsonObject(
               {{"player",
                 JsonObject({{"data", JsonObject({{"type", JsonString("player")}, {"id", JsonString(player)}})}})}}
             )},
          })}}
      ));
      return ReviewJob(L, "POST", moho::ONLINE_ApiBase() + "/data/" + kind->subject + "/" + subject + "/reviews", body);
    }
    const std::string body = scfa::online::ToJson(JsonObject(
      {{"data",
        JsonObject({{"type", JsonString(kind->review)}, {"id", JsonString(review)}, {"attributes", attributes}})}}
    ));
    return ReviewJob(L, "PATCH", moho::ONLINE_ApiBase() + "/data/" + kind->review + "/" + review, body);
  }

  /**
   * id, why = FafLibrary_DeleteReview{kind=, review=}: the player's review taken off FAF.
   */
  int DeleteReviewBody(
    lua_State* const L
  )
  {
    const ReviewKind* const kind = lua_istable(L, 1) ? FindReviewKind(TableString(L, 1, "kind")) : nullptr;
    const std::string review = lua_istable(L, 1) ? TableString(L, 1, "review") : "";
    if (kind == nullptr || !AllDigits(review)) {
      lua_pushnil(L);
      lua_pushstring(L, "FafLibrary_DeleteReview takes the kind and the review's id");
      return 2;
    }
    return ReviewJob(L, "DELETE", moho::ONLINE_ApiBase() + "/data/" + kind->review + "/" + review, "");
  }

  // ---------------------------------------------------------------------------------------------------------------
  // Reports: the player's report of another player to FAF's moderators (JSON:API moderationReport, as the FAF clients
  // write it: the reporter, the reported player, the description, and a game with the time in it when it was one).
  // Built here from those values only.

  /**
   * id, why = FafLibrary_Report{reporter=, player=, text=, game=, time=}: a report on FAF player `player` by `reporter`
   * (both FAF ids); text 10 to 4000 bytes; game (a replay id) optional.
   */
  int ReportBody(
    lua_State* const L
  )
  {
    if (!lua_istable(L, 1)) {
      lua_pushnil(L);
      lua_pushstring(L, "FafLibrary_Report takes a table");
      return 2;
    }
    const std::string reporter = TableString(L, 1, "reporter");
    const std::string player = TableString(L, 1, "player");
    const std::string text = TableString(L, 1, "text");
    const std::string game = TableString(L, 1, "game");
    const std::string time = TableString(L, 1, "time");
    const char* why = nullptr;
    if (!AllDigits(reporter) || !AllDigits(player)) {
      why = "the report names no reporter or player";
    } else if (reporter == player) {
      why = "a player can't report themselves";
    } else if (text.size() < 10) {
      why = "describe what happened in 10 characters at least";
    } else if (text.size() > 4000) {
      why = "the description is longer than 4000 characters";
    } else if (!game.empty() && !AllDigits(game)) {
      why = "a replay id is a whole number";
    } else if (!game.empty() && time.empty()) {
      why = "give the time in the game it happened at";
    } else if (time.size() > 40) {
      why = "the time in the game is too long";
    }
    if (why != nullptr) {
      lua_pushnil(L);
      lua_pushstring(L, why);
      return 2;
    }
    using scfa::online::JsonArray;
    using scfa::online::JsonNode;
    using scfa::online::JsonObject;
    using scfa::online::JsonString;
    const auto Ref = [](const char* type, const std::string& id) {
      return JsonObject({{"type", JsonString(type)}, {"id", JsonString(id)}});
    };
    std::vector<std::pair<std::string, JsonNode>> relationships = {
      {"reporter", JsonObject({{"data", Ref("player", reporter)}})},
      {"reportedUsers", JsonObject({{"data", JsonArray({Ref("player", player)})}})},
    };
    if (!game.empty()) {
      relationships.push_back({"game", JsonObject({{"data", Ref("game", game)}})});
    }
    std::vector<std::pair<std::string, JsonNode>> attributes = {{"reportDescription", JsonString(text)}};
    if (!time.empty()) {
      // The attribute's own spelling, with a lower-case c.
      attributes.push_back({"gameIncidentTimecode", JsonString(time)});
    }
    const std::string body = scfa::online::ToJson(JsonObject(
      {{"data",
        JsonObject({
          {"type", JsonString("moderationReport")},
          {"attributes", JsonObject(std::move(attributes))},
          {"relationships", JsonObject(std::move(relationships))},
        })}}
    ));
    return ReviewJob(L, "POST", moho::ONLINE_ApiBase() + "/data/moderationReport", body);
  }

  // ---------------------------------------------------------------------------------------------------------------
  // Bug reports (moho/app/BugReport.h): the player's words, the logs and the last crashes to this engine's developers.

  std::filesystem::path BugReportFolder()
  {
    return moho::ONLINE_CacheFolder() / "bugreports";
  }

  /**
   * Where this program writes its crash reports.
   */
  std::filesystem::path CrashFolder()
  {
    return std::filesystem::path(scfa::diag::CrashLatestReportPath()).parent_path();
  }

  /**
   * /notelemetry: nothing leaves this computer, so a report is only saved.
   */
  bool BugReportsGo()
  {
    return !moho::CFG_GetArgOption("/notelemetry", 0, nullptr) && !moho::telemetry_DumpEndpoint.empty();
  }

  /**
   * The build, command line and system, as a crash report writes them.
   */
  std::string EnvironmentText(
    const std::filesystem::path& folder
  )
  {
    const std::filesystem::path file = folder / "environment.tmp";
    std::error_code error;
#if SCFA_PLATFORM_WINDOWS
    std::FILE* const sink = ::_wfopen(file.c_str(), L"wb");
#else
    std::FILE* const sink = std::fopen(file.c_str(), "wb");
#endif
    if (sink == nullptr) {
      return {};
    }
    scfa::diag::WriteEnvironmentReport(sink);
    (void)std::fclose(sink);
    std::string text = ReadFile(file, 1u << 20);
    std::filesystem::remove(file, error);
    return text;
  }

  /**
   * The graphics API, card and driver in use.
   */
  std::string RendererText()
  {
    scfa::gal::DeviceRuntimeInfo info;
    if (!scfa::gal::Device::IsReady() || !scfa::gal::Device::GetInstance()->GetRuntimeInfo(info)) {
      return "unknown";
    }
    return std::string(info.api.c_str()) + " on " + info.adapter.c_str() + ", driver " + info.driverVersion.c_str() +
      ", " + info.swapChain.c_str();
  }

  /**
   * The newest reports kept in the folder; older ones go.
   */
  void PruneBugReports(
    const std::filesystem::path& folder
  )
  {
    constexpr std::size_t kKeep = 5;
    std::vector<std::filesystem::path> reports;
    std::error_code error;
    for (std::filesystem::directory_iterator it(folder, error), end; !error && it != end; it.increment(error)) {
      const std::string name = moho::PathToUtf8(it->path().filename());
      if (name.starts_with("bug_") && name.ends_with(".zip")) {
        reports.push_back(it->path());
      }
    }
    std::sort(reports.begin(), reports.end()); // the time is the name's start
    for (std::size_t i = 0; i + kKeep < reports.size(); ++i) {
      std::error_code ignored;
      std::filesystem::remove(reports[i], ignored);
    }
  }

  /**
   * FafLibrary_BugReportInfo(): what a bug report would attach. The first call also starts keeping this run's log for
   * one. {files = {{name=, size=}, ...}, sends = false when reports are only saved, crash = the newest unsent crash's
   * time or "", offer = whether to ask about that crash}.
   */
  int BugReportInfoBody(
    lua_State* const L
  )
  {
    moho::BUGREPORT_KeepLog();
    const auto files = moho::BUGREPORT_Find(CrashFolder(), moho::BUGREPORT_LogFile());
    const moho::SBugReportCrash crash = moho::BUGREPORT_UnsentCrash(CrashFolder());
    lua_newtable(L);
    lua_pushstring(L, "files");
    lua_newtable(L);
    int index = 1;
    for (const moho::SBugReportFile& file : files) {
      lua_newtable(L);
      SetField(L, "name", file.name);
      SetField(L, "size", static_cast<double>(file.bytes));
      lua_rawseti(L, -2, index++);
    }
    lua_rawset(L, -3);
    SetBool(L, "sends", BugReportsGo());
    SetField(L, "crash", crash.stamp);
    // With /nobugreport too: our own setup's shortcut has it, and only the player's press of Send sends anything.
    SetBool(L, "offer", BugReportsGo() && !crash.stamp.empty());
    return 1;
  }

  /**
   * id, why = FafLibrary_SendBugReport{what=, contact=, player=, attach=}: packs the report and sends it. The job's
   * path is the packed file, also when it failed; its data is {number=, sent=}, sent false when it was only saved.
   */
  int SendBugReportBody(
    lua_State* const L
  )
  {
    if (!lua_istable(L, 1)) {
      lua_pushnil(L);
      lua_pushstring(L, "FafLibrary_SendBugReport takes a table");
      return 2;
    }
    moho::SBugReportWords words;
    words.what = TableString(L, 1, "what");
    words.contact = TableString(L, 1, "contact");
    words.player = TableString(L, 1, "player");
    words.renderer = RendererText();
    if (words.what.size() > 16000 || words.contact.size() > 1000 || words.player.size() > 200) {
      lua_pushnil(L);
      lua_pushstring(L, "the text is too long");
      return 2;
    }
    const bool attach = TableBool(L, 1, "attach");
    const bool goes = BugReportsGo();
    // Read here: the console may change them while the job runs.
    const std::string endpoint = moho::BUGREPORT_Address(moho::telemetry_DumpEndpoint.c_str());
    const std::string token = moho::telemetry_Token.c_str();
    lua_pushnumber(L, static_cast<lua_Number>(StartJob("api", [words, attach, goes, endpoint, token](Job& job) {
      const std::filesystem::path folder = BugReportFolder();
      std::error_code error;
      std::filesystem::create_directories(folder, error);
      std::vector<moho::SBugReportFile> files;
      if (attach) {
        files = moho::BUGREPORT_Find(CrashFolder(), moho::BUGREPORT_LogFile());
      }
      const auto zip = moho::BUGREPORT_Pack(
        words, EnvironmentText(folder), attach ? moho::BUGREPORT_KeptLog() : std::string("(not attached)\n"), files
      );
      if (!zip) {
        job.Fail(zip.error());
        return;
      }
      char stamp[32] = {};
      const std::time_t now = std::time(nullptr);
      std::tm utc{};
#if SCFA_PLATFORM_WINDOWS
      (void)::gmtime_s(&utc, &now);
#else
      (void)::gmtime_r(&now, &utc);
#endif
      (void)std::strftime(stamp, sizeof(stamp), "%Y%m%d_%H%M%S", &utc);
      const unsigned id = std::random_device{}();
      const std::string name = moho::BUGREPORT_FileName(stamp, id);
      const std::filesystem::path file = folder / name;
      if (!WriteWhole(file, *zip)) {
        job.Fail("can't write " + moho::PathToUtf8(file));
        return;
      }
      PruneBugReports(folder);
      {
        std::lock_guard<std::mutex> guard(job.lock);
        job.path = moho::PathToUtf8(file);
      }
      if (goes) {
        platform::http::Call call;
        call.method = "POST";
        call.url = endpoint;
        call.body = *zip;
        call.userAgent = UserAgent();
        call.stop = &job.stop; // closing the game doesn't wait for a slow upload
        call.headers = "Content-Type: application/zip\r\nX-FAF-Dump: " + name + "\r\n";
        if (!token.empty()) {
          call.headers += "Authorization: Bearer " + token + "\r\n";
        }
        long status = 0;
        std::string answer;
        if (const auto sent = platform::http::Request(call, status, answer); !sent) {
          LogLine("bug report " + name + ": " + sent.error());
          job.Fail("no answer"); // the dialog says it in the player's language
          return;
        }
        LogLine("bug report " + name + " (" + std::to_string(zip->size()) + " bytes): HTTP " + std::to_string(status));
        if (status < 200 || status >= 300) {
          job.Fail("HTTP " + std::to_string(status));
          return;
        }
        moho::BUGREPORT_MarkSent(files, name);
        std::filesystem::remove(file, error);
      }
      char number[9];
      std::snprintf(number, sizeof(number), "%08X", id);
      std::lock_guard<std::mutex> guard(job.lock);
      job.answer = scfa::online::JsonObject(
        {{"number", scfa::online::JsonString(number)}, {"sent", scfa::online::JsonBool(goes)}}
      );
    })));
    return 1;
  }

  /**
   * ok = FafLibrary_ShowBugReports(): the folder of the reports that weren't sent, in the system's file manager.
   */
  int ShowBugReportsBody(
    lua_State* const L
  )
  {
    const std::filesystem::path folder = BugReportFolder();
    std::error_code error;
    bool opened = false;
    if (std::filesystem::is_directory(folder, error)) {
#if SCFA_PLATFORM_WINDOWS
      // Above 32 is the shell's success.
      opened =
        reinterpret_cast<INT_PTR>(::ShellExecuteW(nullptr, L"open", folder.c_str(), nullptr, nullptr, SW_SHOWNORMAL)) >
        32;
#elif !SCFA_PLATFORM_ANDROID // a phone shares its logs instead (ScfaLogs_Share)
      // The path as a link's: a Mac's data folder has a space in its name.
      std::string link = "file://";
      for (const char c : moho::PathToUtf8(std::filesystem::absolute(folder, error))) {
        const auto byte = static_cast<unsigned char>(c);
        if (std::isalnum(byte) != 0 || std::string_view("/-_.~").find(c) != std::string_view::npos) {
          link += c;
        } else {
          char hex[4];
          std::snprintf(hex, sizeof(hex), "%%%02X", static_cast<unsigned>(byte));
          link += hex;
        }
      }
      platform::posix::OpenUrl(link.c_str());
      opened = true;
#endif
    }
    lua_pushboolean(L, opened ? 1 : 0);
    return 1;
  }

  /**
   * A JSON document anyone may read (no sign-in) as a job's data: `what` names the source in a failure.
   */
  int PublicJsonJob(
    lua_State* const L,
    std::string url,
    std::string what
  )
  {
    lua_pushnumber(L, static_cast<lua_Number>(StartJob("api", [url, what](Job& job) {
      platform::http::Call call;
      call.url = url;
      call.userAgent = UserAgent();
      call.headers = "Accept: application/json\r\n";
      long status = 0;
      std::string body;
      if (const auto sent = platform::http::Request(call, status, body); !sent) {
        job.Fail(what + " didn't answer: " + sent.error());
        return;
      }
      if (status != 200) {
        job.Fail(what + " answered HTTP " + std::to_string(status));
        return;
      }
      if (body.size() > 4u * 1024u * 1024u) {
        job.Fail(what + " sent more than 4 MB");
        return;
      }
      auto parsed = ParseJson(body);
      if (!parsed) {
        job.Fail(what + " answered with something that isn't JSON");
        return;
      }
      std::lock_guard<std::mutex> guard(job.lock);
      job.answer = std::move(*parsed);
    })));
    return 1;
  }

  /**
   * An address from the environment (tests point it at a stand-in), else the given one.
   */
  std::string UrlOr(
    const char* const variable,
    const char* const fallback
  )
  {
    const char* const value = std::getenv(variable);
    return value != nullptr && value[0] != '\0' ? std::string(value) : std::string(fallback);
  }

  /**
   * id = FafLibrary_Releases(): this engine's releases on GitHub, newest first (GitHub's release list: tag_name,
   * name, body, html_url, prerelease, published_at), as the job's data.
   */
  int ReleasesBody(
    lua_State* const L
  )
  {
    return PublicJsonJob(L, moho::kReleasesUrl, "GitHub's release list");
  }

  /**
   * id = FafLibrary_Events(): FAF's community events catalogue (the FAF Rust client's published calendar.json: events =
   * {{id, title, summary, category, origin, host, startsAt, endsAt, allDay, recurrence, recursUntil, links}},.
   */
  int EventsBody(
    lua_State* const L
  )
  {
    std::string url = UrlOr(
      SCFA_ENV("EVENTS_CATALOGUE_URL"),
      "https://raw.githubusercontent.com/FAForeverRustClient/events/main/calendar.json"
    );
    // The CDN keeps a copy for minutes; a changing query asks for the current one, as that client does.
    url += (url.find('?') == std::string::npos ? "?t=" : "&t=") + std::to_string(std::time(nullptr));
    return PublicJsonJob(L, url, "FAF's events catalogue");
  }

  /**
   * A mod_info.lua's `uid = "..."`, or empty.
   */
  std::string ModInfoUid(
    const std::string& text
  )
  {
    for (std::size_t at = text.find("uid"); at != std::string::npos; at = text.find("uid", at + 3)) {
      if (at > 0 && (std::isalnum(static_cast<unsigned char>(text[at - 1])) != 0 || text[at - 1] == '_')) {
        continue; // part of another name
      }
      std::size_t next = text.find_first_not_of(" \t", at + 3);
      if (next == std::string::npos || text[next] != '=') {
        continue;
      }
      next = text.find_first_not_of(" \t", next + 1);
      if (next == std::string::npos || (text[next] != '"' && text[next] != '\'')) {
        continue;
      }
      const std::size_t end = text.find(text[next], next + 1);
      if (end != std::string::npos) {
        return text.substr(next + 1, end - next - 1);
      }
    }
    return {};
  }

  /**
   * A folder name a mod may have: no path parts, no dots alone.
   */
  bool SafeFolderName(
    const std::string& name
  )
  {
    return !name.empty() && name != "." && name != ".." && name.find_first_of("/\\:") == std::string::npos;
  }

  /**
   * The mod archive's files (or why it had none) into its one top folder (fetched::Install): that folder, or why not:
   * not exactly one top folder, a path that would leave it, no mod_info.lua.
   */
  std::expected<std::filesystem::path, std::string> InstallModFiles(
    const std::expected<std::vector<ZipEntry>, std::string>& entries,
    const std::string& uid,
    const moho::fetched::Folders& folders,
    const bool forGame
  )
  {
    if (!entries) {
      return std::unexpected(entries.error());
    }
    std::string root;
    for (const ZipEntry& entry : *entries) {
      std::string name = entry.name;
      for (char& c : name) {
        c = c == '\\' ? '/' : c;
      }
      const std::string top = name.substr(0, name.find('/'));
      if (top.empty() || top == name) {
        return std::unexpected("the archive's files aren't in one folder (" + entry.name + ")");
      }
      if (root.empty()) {
        root = top;
      } else if (Lower(top) != Lower(root)) {
        return std::unexpected("the archive holds more than one folder (" + root + ", " + top + ")");
      }
      if (name.find("/../") != std::string::npos || name.ends_with("/..") || name.find(':') != std::string::npos) {
        return std::unexpected("the archive's entry " + entry.name + " would leave the mod's folder");
      }
    }
    if (!SafeFolderName(root)) {
      return std::unexpected(std::string("the archive's folder has no usable name"));
    }
    const ZipEntry* info = nullptr;
    for (const ZipEntry& entry : *entries) {
      if (Lower(entry.name) == Lower(root + "/mod_info.lua")) {
        info = &entry;
      }
    }
    if (info == nullptr) {
      return std::unexpected("the archive has no " + root + "/mod_info.lua");
    }
    if (const std::string found = ModInfoUid(info->data); !uid.empty() && found != uid) {
      return std::unexpected("the archive is another version of the mod (uid " + found + ", wanted " + uid + ")");
    }
    return moho::fetched::Install(*entries, root, folders, forGame);
  }

  /**
   * id = FafLibrary_InstallMod{url=, uid=, forGame=}: the mod into the vault's mods folder, usable at once (mounted);
   * on Android one that only a replay needs (forGame) into the app's cache, for FafLibrary_UseFetchedMods.
   */
  int InstallModBody(
    lua_State* const L
  )
  {
    const std::string url = moho::ONLINE_ContentUrl(lua_istable(L, 1) ? TableString(L, 1, "url") : "");
    const std::string uid = lua_istable(L, 1) ? TableString(L, 1, "uid") : "";
    if (!AllowedModUrl(url)) {
      lua_pushnil(L);
      lua_pushstring(L, "mods download only from FAF's content server");
      return 2;
    }
    const moho::fetched::Folders folders = ModFolders();
    const bool forGame = TableBool(L, 1, "forGame");
    const std::string name = TableString(L, 1, "name");
    lua_pushnumber(L, static_cast<lua_Number>(StartJob("mod", [url, uid, folders, forGame](Job& job) {
      platform::http::Call call;
      call.url = url;
      call.userAgent = UserAgent();
      std::string body;
      if (const auto got = JobDownload(job, call, body); !got) {
        job.Fail("the mod didn't download: " + got.error());
        return;
      }
      std::unique_lock<std::mutex> installing(gInstallLock); // one unpacks at a time (they share <root>.part)
      const auto installed = InstallModFiles(ReadZip(body), uid, folders, forGame);
      installing.unlock();
      if (!installed) {
        job.Fail(installed.error());
        return;
      }
      LogLine("installed the mod " + moho::PathToUtf8(*installed));
      std::lock_guard<std::mutex> guard(job.lock);
      job.path = moho::PathToUtf8(*installed);
      job.message = moho::PathToUtf8(installed->filename());
    }, name.empty() ? LinkFileName(url) : name)));
    return 1;
  }

  /**
   * The engine's hook on that file (scfa/lua/userInit.lua) keeps the same cache with DiskForgetFileInfo() to empty it;
   * called after every mount change made here.
   */
  void ForgetFileInfo(
    lua_State* const L
  )
  {
    lua_pushstring(L, "DiskForgetFileInfo");
    lua_rawget(L, LUA_GLOBALSINDEX);
    if (!lua_isfunction(L, -1)) {
      lua_pop(L, 1);
      return;
    }
    lua_call(L, 0, 0); // it only empties a table (this Lua has no lua_pcall: errors throw)
  }

  /**
   * The mod with that uid that an earlier replay left in the app's cache, or nothing.
   */
  std::filesystem::path FetchedMod(
    const std::string& uid
  )
  {
    const moho::fetched::Folders folders = ModFolders();
    std::error_code error;
    if (!uid.empty() && folders.cache != folders.own) {
      for (const auto& entry : std::filesystem::directory_iterator(folders.cache, error)) {
        const std::filesystem::path& folder = entry.path();
        if (
          folder.extension() != ".part" && ModInfoUid(ReadFile(folder / "mod_info.lua", 64 * 1024)) == uid &&
          moho::fetched::Whole(folder)
        ) {
          return folder;
        }
      }
    }
    return {};
  }

  /**
   * has = FafLibrary_HasFetchedMod(uid): whether FafLibrary_UseFetchedMods finds that mod, so it needn't download.
   */
  int HasFetchedModBody(
    lua_State* const L
  )
  {
    lua_pushboolean(L, lua_isstring(L, 1) && !FetchedMod(lua_tostring(L, 1)).empty());
    return 1;
  }

  /**
   * The mods from the app's cache that the replay under way plays with. A replay names its mods by their folder, so
   * each is in its own at /mods. Another version the player has there stays in sight under another name meanwhile: FAF
   * turns a chosen mod off that it doesn't find (mods.lua, GetSelectedMods), which every game asks as it starts.
   */
  class ReplayMods final : public moho::ISessionListener
  {
  public:
    /**
     * From before the replay loads until it is over (Detach). On the main thread, which owns the mounts.
     */
    void Use(
      const std::vector<std::filesystem::path>& mods
    )
    {
      Release();
      for (const std::filesystem::path& mod : mods) {
        const std::string mount = "/mods/" + moho::PathToUtf8(mod.filename());
        (void)moho::DISK_MoveMountNow(mount.c_str(), (mount + kInstalled).c_str());
        const bool mounted = moho::DISK_MountDirectoryNow(mod, mount.c_str());
        LogLine((mounted ? "the replay plays with the mod " : "the game can't read the mod ") + moho::PathToUtf8(mod));
        mMounts.push_back(mount);
      }
    }

    void AttachToSessionListenerLane(
      moho::CWldSession*
    ) override
    {}

    /**
     * The replay is over or didn't load, ahead of the front end's Lua. The game before it goes this way as it loads.
     */
    void DetachFromSessionListenerLane(
      moho::CWldSession*
    ) override
    {
      if (moho::WLD_GetFrameAction() == moho::EWldFrameAction::Exit) {
        Release();
      }
    }

  private:
    void Release()
    {
      for (const std::string& mount : mMounts) {
        (void)moho::DISK_UnmountNow(mount.c_str());
        (void)moho::DISK_MoveMountNow((mount + kInstalled).c_str(), mount.c_str());
      }
      mMounts.clear();
    }

    static constexpr const char* kInstalled = ".installed";
    std::vector<std::string> mMounts;
  };

  /**
   * FafLibrary_UseFetchedMods(uids): the ones of these mods that are in the app's cache into the game's file system,
   * for the replay that was just launched (LaunchReplaySession) and is still to load; they go when it is over.
   */
  int UseFetchedModsBody(
    lua_State* const L
  )
  {
    std::vector<std::filesystem::path> mods;
    for (int i = 1; lua_istable(L, 1); ++i) {
      lua_rawgeti(L, 1, i);
      const std::string uid = lua_isstring(L, -1) ? lua_tostring(L, -1) : "";
      lua_pop(L, 1);
      if (uid.empty()) {
        break;
      }
      if (std::filesystem::path mod = FetchedMod(uid); !mod.empty()) {
        mods.push_back(std::move(mod));
      }
    }
    static ReplayMods* const replayMods = [] {
      auto* const listener = new ReplayMods; // for as long as the game runs, as the list of listeners has it
      (void)moho::WLD_AddOnTeardownCallback(listener);
      return listener;
    }();
    replayMods->Use(mods);
    ForgetFileInfo(L);
    return 0;
  }

  /**
   * ok, why = FafLibrary_RemoveMod(folder): the mod's folder (its name under the vault's mods folder) out of the file
   * system and off the disk.
   */
  int RemoveModBody(
    lua_State* const L
  )
  {
    const std::string folder = lua_isstring(L, 1) ? lua_tostring(L, 1) : "";
    if (!SafeFolderName(folder)) {
      lua_pushboolean(L, 0);
      lua_pushstring(L, "not a mod's folder");
      return 2;
    }
    const std::filesystem::path path = ModsFolder() / moho::PathFromUtf8(folder);
    std::error_code error;
    if (!std::filesystem::is_directory(path, error)) {
      lua_pushboolean(L, 0);
      lua_pushstring(L, ("no mod folder " + moho::PathToUtf8(path)).c_str());
      return 2;
    }
    (void)moho::DISK_UnmountNow(("/mods/" + folder).c_str());
    ForgetFileInfo(L);
    std::filesystem::remove_all(path, error);
    if (error) {
      lua_pushboolean(L, 0);
      lua_pushstring(L, ("cannot remove " + moho::PathToUtf8(path) + ": " + error.message()).c_str());
      return 2;
    }
    LogLine("removed the mod " + moho::PathToUtf8(path));
    lua_pushboolean(L, 1);
    lua_pushnil(L);
    return 2;
  }

#if SCFA_PLATFORM_ANDROID // the app takes them from a computer's share (docs/playing/PHONE_SHARE.md)
  /**
   * list|nil FafLibrary_TakeSharedMods(): the mods the app took from a computer (moho/app/SharedMods.h) into the mods
   * folder, usable at once; their list as a profile file's table, or nil when none waited.
   */
  int TakeSharedModsBody(
    lua_State* const L
  )
  {
    // HOME is the app's folder (ClientMainPosix.cpp), GameFiles.home there.
    const moho::shared_mods::Taken taken =
      moho::shared_mods::Take(moho::PathFromEnv("HOME") / "shared-mods", ModsFolder());
    for (const std::filesystem::path& folder : taken.back) {
      LogLine("a mod of the player's that an earlier start left aside is back: " + moho::PathToUtf8(folder.filename()));
    }
    for (const std::string& problem : taken.problems) {
      LogLine("a mod from the computer couldn't be moved to the mods folder: " + problem);
    }
    for (const std::vector<std::filesystem::path>& folders : {taken.back, taken.folders}) {
      for (const std::filesystem::path& folder : folders) {
        const std::string mount = "/mods/" + moho::PathToUtf8(folder.filename());
        (void)moho::DISK_UnmountNow(mount.c_str()); // an older version's
        (void)moho::DISK_MountDirectoryNow(folder, mount.c_str());
      }
    }
    if (!taken.back.empty() || !taken.folders.empty()) {
      ForgetFileInfo(L);
    }
    if (taken.list.empty()) {
      lua_pushnil(L);
    } else if (const auto pushed = moho::profile_file::PushTable(L, taken.list); !pushed) {
      LogLine("the list of the mods from the computer: " + pushed.error());
      lua_pushnil(L);
    }
    return 1;
  }
#endif // SCFA_PLATFORM_ANDROID

  // ---------------------------------------------------------------------------------------------------------------
  // Maps from FAF's vault: the same archive rules as mods (one folder, nothing leaving it), a map's folder holding its
  // <name>_scenario.lua; installed into the vault's maps folder and mounted at /maps/<folder>.

  std::filesystem::path MapsFolder()
  {
    return VaultFolder() / "maps";
  }

  /**
   * The player's maps, and those the game made or fetched for a replay or a match (FetchedFiles.h).
   */
  moho::fetched::Folders MapFolders()
  {
    const std::filesystem::path cache = moho::ONLINE_CacheFolder();
    const std::filesystem::path own = MapsFolder();
    return {own, cache == moho::ONLINE_DataFolder() ? own : cache / "maps"};
  }

  /**
   * The map archive's files, or why it had none, installed (fetched::Install; an older copy replaced): its folder, or
   * why not.
   */
  std::expected<std::filesystem::path, std::string> InstallMapFiles(
    const std::expected<std::vector<ZipEntry>, std::string>& entries,
    const moho::fetched::Folders& folders,
    const bool forGame
  )
  {
    if (!entries) {
      return std::unexpected(entries.error());
    }
    std::string root;
    bool scenario = false;
    for (const ZipEntry& entry : *entries) {
      std::string name = entry.name;
      for (char& c : name) {
        c = c == '\\' ? '/' : c;
      }
      const std::string top = name.substr(0, name.find('/'));
      if (top.empty() || top == name) {
        return std::unexpected("the archive's files aren't in one folder (" + entry.name + ")");
      }
      if (root.empty()) {
        root = top;
      } else if (Lower(top) != Lower(root)) {
        return std::unexpected("the archive holds more than one folder (" + root + ", " + top + ")");
      }
      if (name.find("/../") != std::string::npos || name.ends_with("/..") || name.find(':') != std::string::npos) {
        return std::unexpected("the archive's entry " + entry.name + " would leave the map's folder");
      }
      scenario = scenario || (Lower(name).ends_with("_scenario.lua") && name.rfind('/') == root.size());
    }
    if (!SafeFolderName(root)) {
      return std::unexpected(std::string("the archive's folder has no usable name"));
    }
    if (!scenario) {
      return std::unexpected("the archive has no " + root + "/<name>_scenario.lua");
    }
    // A map's folder name holds its version. One the player has and the game still asked for is broken, and mended
    // there.
    std::error_code error;
    const bool theirs = std::filesystem::is_directory(folders.own / moho::PathFromUtf8(root), error);
    return moho::fetched::Install(*entries, root, folders, forGame && !theirs);
  }

  /**
   * A "map" job: the map archive at `url` (FAF's content server) unpacked into the vault's maps folder, or into the
   * app's cache when only a replay or a match needs it (`forGame`).
   */
  int StartMapInstall(
    const std::string& url,
    const std::string& name,
    const bool forGame
  )
  {
    return StartJob("map", [url, forGame, folders = MapFolders()](Job& job) {
      platform::http::Call call;
      call.url = url;
      call.userAgent = UserAgent();
      std::string body;
      if (const auto got = JobDownload(job, call, body); !got) {
        job.Fail("the map didn't download: " + got.error());
        return;
      }
      std::unique_lock<std::mutex> installing(gInstallLock); // one unpacks at a time (they share <root>.part)
      const auto installed = InstallMapFiles(ReadZip(body), folders, forGame);
      installing.unlock();
      if (!installed) {
        job.Fail(installed.error());
        return;
      }
      LogLine("installed the map " + moho::PathToUtf8(*installed));
      std::lock_guard<std::mutex> guard(job.lock);
      job.path = moho::PathToUtf8(*installed);
      job.message = moho::PathToUtf8(installed->filename());
    }, name.empty() ? LinkFileName(url) : name);
  }

  /**
   * A map's file on the chosen server's content server (MapContentUrl); empty for a generated map or no name.
   */
  std::string ContentMapUrl(
    const std::string& folder,
    const char* const subfolder,
    const char* const extension
  )
  {
    const char* const test = std::getenv(SCFA_ENV("ONLINE_CONTENT")); // a test hook, unset for players
    return MapContentUrl(
      (test != nullptr && test[0] != '\0') ? std::string(test) : moho::ONLINE_ContentBase(),
      folder,
      subfolder,
      extension
    );
  }

  /**
   * id = FafLibrary_InstallMap{url=, name=, forGame=}: a map from FAF's content server into the vault's maps folder,
   * usable at once; one that only a replay or a match needs (forGame) into the app's cache on Android. Without a url,
   * the map in the folder `name`, from where a match's map comes (LIBRARY_FetchMap): no sign-in is needed for it.
   */
  int InstallMapBody(
    lua_State* const L
  )
  {
    const std::string name = lua_istable(L, 1) ? TableString(L, 1, "name") : "";
    std::string url = lua_istable(L, 1) ? TableString(L, 1, "url") : "";
    if (url.empty()) {
      url = ContentMapUrl(name, "", ".zip");
    }
    url = moho::ONLINE_ContentUrl(url);
    if (!AllowedModUrl(url)) {
      lua_pushnil(L);
      lua_pushstring(L, "maps download only from FAF's content server");
      return 2;
    }
    lua_pushnumber(L, static_cast<lua_Number>(StartMapInstall(url, name, TableBool(L, 1, "forGame"))));
    return 1;
  }

  /**
   * The folder in `into` with that name in any case, or nothing.
   */
  std::filesystem::path FolderNamed(
    const std::filesystem::path& into,
    const std::string& name
  )
  {
    std::error_code error;
    std::filesystem::directory_iterator entry(into, error);
    for (; !error && entry != std::filesystem::directory_iterator(); entry.increment(error)) {
      if (Lower(moho::PathToUtf8(entry->path().filename())) == Lower(name)) {
        return entry->path();
      }
    }
    return {};
  }

  /**
   * What the host of a LAN game gave, installed: its folder, or why not. It never takes the place of anything: a folder
   * of that name that is here already is the player's own, and may be another version.
   */
  std::expected<std::filesystem::path, std::string> InstallFromHost(
    const scfa::online::LanWanted& wanted,
    const std::string& zip,
    const moho::fetched::Folders& folders,
    const std::atomic<bool>& stop
  )
  {
    auto content = scfa::online::OpenLanArchive(zip, wanted, &stop);
    if (!content) {
      return std::unexpected(content.error());
    }
    const bool map = wanted.kind == scfa::online::LanKind::Map;
    if (!map) {
      if (const auto info = moho::ReadLanModInfo(content->modInfo); !info) {
        return std::unexpected(info.error());
      }
    }
    const std::string& root = content->root;
    for (const std::filesystem::path& into : {folders.own, folders.cache}) {
      // The system has the last word: it can take two names for one folder that differ in more than their case.
      std::filesystem::path here = FolderNamed(into, root);
      std::error_code error;
      if (here.empty() && std::filesystem::exists(into / moho::PathFromUtf8(root), error)) {
        here = into / moho::PathFromUtf8(root);
      }
      if (!here.empty()) {
        return std::unexpected(
          "another version is on this computer already, in " + moho::PathToUtf8(here) +
          ": rename or remove that folder to get the host's"
        );
      }
    }
    // A map the player didn't choose goes where a match's does; a mod they agreed to is one of theirs.
    const std::expected<std::vector<ZipEntry>, std::string> entries(std::move(content->entries));
    if (map) {
      return InstallMapFiles(entries, folders, true);
    }
    auto installed = InstallModFiles(entries, {}, folders, false);
    // The system can take two of the archive's names for one file (MOD_IN~1.LUA), and the later one is there then: what
    // the game will read has to be what was looked at.
    if (installed) {
      std::ifstream in(*installed / "mod_info.lua", std::ios::binary);
      const std::string read(std::istreambuf_iterator<char>(in), {});
      in.close();
      if (read != content->modInfo) {
        std::error_code error;
        std::filesystem::remove_all(*installed, error);
        return std::unexpected(std::string("its files take each other's place"));
      }
    }
    return installed;
  }

  /**
   * A "map" or "mod" job: `fetch` from the host's computer, usable at once like one from FAF.
   */
  int StartLanFetch(
    const moho::LanFetch& fetch
  )
  {
    const bool map = fetch.wanted.kind == scfa::online::LanKind::Map;
    const std::string kind = map ? "map" : "mod";
    return StartJob(kind, [fetch, kind, folders = map ? MapFolders() : ModFolders()](Job& job) {
      const auto file = scfa::online::AskForLanFile(fetch.address, fetch.port, fetch.key, fetch.file, &job.stop);
      if (!file) {
        job.Fail(file.error());
        return;
      }
      if (file->size > fetch.wanted.most + scfa::online::kLanArchiveMore) {
        job.Fail("the host gives more than it said");
        return;
      }
      platform::http::Call call;
      call.url = file->url;
      call.userAgent = UserAgent();
      call.followRedirects = false;
      call.direct = true;
      // The host stands beside this computer: one that doesn't answer for some seconds has left.
      moho::DownloadPolicy policy;
      policy.idleTimeoutMs = 10000;
      policy.quietTries = 3;
      policy.firstWait = std::chrono::milliseconds(500);
      policy.most = file->size;
      std::string body;
      // Each share has links of its own, so no later job would go on from what is left.
      if (const auto got = JobDownload(job, call, body, policy, false); !got) {
        job.Fail(got.error());
        return;
      }
      std::unique_lock<std::mutex> installing(gInstallLock); // one unpacks at a time (they share <root>.part)
      const auto installed = InstallFromHost(fetch.wanted, body, folders, job.stop);
      installing.unlock();
      if (!installed) {
        job.Fail(installed.error());
        return;
      }
      LogLine("installed the " + kind + " " + moho::PathToUtf8(*installed) + " from the host's computer");
      std::lock_guard<std::mutex> guard(job.lock);
      job.path = moho::PathToUtf8(*installed);
      job.message = moho::PathToUtf8(installed->filename());
    }, fetch.wanted.title);
  }

  // Added in our engine implementation (issue #650): a generated map (FAF's map generator, Neroxis) isn't in FAF's map
  // vault. FAF's client makes it again from its name: the generator of the map's version, kept in FAF's map_generator
  // folder (downloaded there once from its GitHub release), run with a Java runtime in the maps folder. This does the
  // same.

#if !SCFA_PLATFORM_ANDROID // Android keeps its verified generators in the app's private cache
  /**
   * The generator of `version`: one FAF's client or an earlier run left (`present`), else where a download goes.
   */
  std::filesystem::path GeneratorFile(
    const std::string& version,
    bool& present
  )
  {
    const std::string name = moho::mapgen::GeneratorFileName(version);
    const std::vector<std::filesystem::path> roots = moho::FafDataFolders(moho::ONLINE_InitFiles());
    std::error_code error;
    for (const std::filesystem::path& root : roots) {
      const std::filesystem::path file = root / "map_generator" / name;
      if (std::filesystem::is_regular_file(file, error)) {
        present = true;
        return file;
      }
    }
    present = false;
    return (roots.empty() ? moho::ONLINE_DataFolder() : roots.front()) / "map_generator" / name;
  }

  /**
   * The Java this game downloads for the generator when the system has none: the launcher's data folder, java/.
   */
  std::filesystem::path OwnJavaFolder()
  {
    return moho::ONLINE_DataFolder() / "java";
  }

  /**
   * The version of the Java program `java` (`java -version`), 0 when it doesn't start or say, or `stop` is set.
   */
  int ProbeJava(
    const std::filesystem::path& java,
    const std::atomic<bool>& stop
  )
  {
    std::error_code error;
    std::filesystem::create_directories(moho::ONLINE_DataFolder(), error);
    const std::filesystem::path log = moho::ONLINE_DataFolder() / "java_version.log";
    auto child = platform::process::Child::Spawn(
      moho::PathToUtf8(java), {"-version"}, moho::PathToUtf8(moho::ONLINE_DataFolder()), moho::PathToUtf8(log)
    );
    if (!child) {
      return 0;
    }
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    while ((*child)->Running()) {
      if (stop || std::chrono::steady_clock::now() > deadline) {
        (*child)->Stop(std::chrono::seconds(2));
        return 0;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    std::ifstream in(log, std::ios::binary);
    const std::string output{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    return moho::mapgen::JavaVersionOf(output);
  }

  /**
   * The Java version the generator archive `jar` is built for (its main class's), 0 when it can't be read.
   */
  int GeneratorNeedsJava(
    const std::filesystem::path& jar
  )
  {
    std::ifstream in(jar, std::ios::binary);
    const std::string bytes{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    const auto entries = ReadZip(bytes);
    if (!entries) {
      return 0;
    }
    int any = 0;
    for (const ZipEntry& entry : *entries) {
      if (entry.name == "com/faforever/neroxis/generator/MapGenerator.class") {
        return moho::mapgen::ClassFileJava(entry.data);
      }
      if (any == 0 && entry.name.ends_with(".class")) {
        any = moho::mapgen::ClassFileJava(entry.data);
      }
    }
    return any;
  }

  /**
   * A Java program to run the generator with, of version `required` or newer (0: any): FAF's client's own runtime,
   * ours, JAVA_HOME's or one on PATH, each asked for its version.
   */
  std::expected<std::filesystem::path, std::string> FindJava(
    const int required,
    const std::atomic<bool>& stop
  )
  {
    moho::mapgen::JavaPlaces places;
#if SCFA_PLATFORM_WINDOWS
    places.windows = true;
    // FAF's client installs for all users under Program Files, or for one under their local Programs folder.
    for (const char* const variable : {"ProgramW6432", "ProgramFiles"}) {
      if (const std::filesystem::path base = moho::PathFromEnv(variable); !base.empty()) {
        places.fafClientFolders.push_back(base / "FAF Client");
      }
    }
    if (const std::filesystem::path local = moho::PathFromEnv("LOCALAPPDATA"); !local.empty()) {
      places.fafClientFolders.push_back(local / "Programs" / "FAF Client");
    }
#endif
    places.ownJava = OwnJavaFolder();
    places.javaHome = moho::PathToUtf8(moho::PathFromEnv("JAVA_HOME"));
    places.path = moho::PathToUtf8(moho::PathFromEnv("PATH"));
    std::error_code error;
    for (const std::filesystem::path& candidate : moho::mapgen::JavaCandidates(places)) {
      if (!std::filesystem::is_regular_file(candidate, error)) {
        continue;
      }
      const int found = ProbeJava(candidate, stop);
      if (required == 0 || found >= required) {
        return candidate;
      }
      LogLine(
        "not using " + moho::PathToUtf8(candidate) + " for FAF's map generator: it is Java " +
        (found == 0 ? std::string("of an unknown version") : std::to_string(found)) + ", the generator needs " +
        std::to_string(required) + " or newer"
      );
    }
    return std::unexpected(
      std::string(
        "no Java runtime to run FAF's map generator with: install FAF's client (it brings its own) or Java, or set "
        "JAVA_HOME"
      )
    );
  }

  /**
   * Added in our engine implementation: the Java FAF's client ships (Temurin 25), downloaded from Adoptium into
   * OwnJavaFolder() when the system has none, its SHA-256 checked; the java program in it, or why not.
   */
  std::expected<std::filesystem::path, std::string> DownloadJava(
    Job& job,
    const int required
  )
  {
#if SCFA_PLATFORM_WINDOWS
    {
      std::lock_guard<std::mutex> guard(job.lock);
      job.step = "java";
    }
    // Temurin 25 has no 32-bit Windows build: the x86 game asks for the x64 one, which a 64-bit Windows runs.
    const char* const arch = SCFA_ARCH_ARM64 ? "aarch64" : "x64";
    platform::http::Call ask;
    ask.url = moho::mapgen::JavaAssetsUrl("windows", arch);
    ask.userAgent = UserAgent();
    std::string answer;
    if (const auto got = JobDownload(job, ask, answer); !got) {
      return std::unexpected("Adoptium can't be asked for Java: " + got.error());
    }
    const auto parsed = ParseJson(answer);
    if (!parsed) {
      return std::unexpected("Adoptium's answer about Java isn't readable: " + parsed.error());
    }
    const auto package = moho::mapgen::ReadJavaPackage(*parsed);
    if (!package) {
      return std::unexpected(package.error());
    }
    LogLine("no Java on this computer that runs FAF's map generator; downloading " + package->release);
    platform::http::Call call;
    call.url = package->link;
    call.userAgent = UserAgent();
    std::string body;
    if (const auto got = JobDownload(job, call, body); !got) {
      return std::unexpected("Java " + package->release + " didn't download: " + got.error());
    }
    std::error_code error;
    const std::filesystem::path folder = OwnJavaFolder();
    const std::filesystem::path data = folder.parent_path();
    std::filesystem::create_directories(data, error);
    const std::filesystem::path archive = data / "java.zip.part";
    {
      std::ofstream out(archive, std::ios::binary | std::ios::trunc);
      out.write(body.data(), static_cast<std::streamsize>(body.size()));
      out.close(); // a full disk may refuse just the last bytes, which leave the buffer only here
      if (!out) {
        const std::string why = StreamFailure();
        return std::unexpected(Unwritable(archive, why));
      }
    }
    const std::string sha = scfa::update::FileSha256(archive);
    std::filesystem::remove(archive, error);
    if (sha != package->sha256) {
      return std::unexpected("Java " + package->release + " came down damaged (its SHA-256 doesn't match Adoptium's)");
    }
    const auto entries = ReadZip(body);
    if (!entries) {
      return std::unexpected("Java's archive isn't readable: " + entries.error());
    }
    // The archive holds one folder (jdk-25...-jre) with bin/ in it: that folder's content becomes java/.
    std::string root;
    for (const ZipEntry& entry : *entries) {
      std::string name = entry.name;
      std::replace(name.begin(), name.end(), '\\', '/');
      const std::string top = name.substr(0, name.find('/'));
      if (
        top.empty() || top == name || (!root.empty() && top != root) || name.find("/../") != std::string::npos ||
        name.ends_with("/..") || name.find(':') != std::string::npos
      ) {
        return std::unexpected("Java's archive isn't one folder (" + entry.name + ")");
      }
      root = top;
    }
    const std::filesystem::path part = data / "java.part";
    std::filesystem::remove_all(part, error);
    for (const ZipEntry& entry : *entries) {
      std::string name = entry.name;
      std::replace(name.begin(), name.end(), '\\', '/');
      if (name.ends_with("/") || name.size() <= root.size() + 1) {
        continue;
      }
      const std::filesystem::path file = part / moho::PathFromUtf8(name.substr(root.size() + 1));
      std::filesystem::create_directories(file.parent_path(), error);
      std::ofstream out(file, std::ios::binary | std::ios::trunc);
      out.write(entry.data.data(), static_cast<std::streamsize>(entry.data.size()));
      out.close(); // a full disk may refuse just the last bytes, which leave the buffer only here
      if (!out) {
        const std::string why = StreamFailure(); // before the cleanup below can change it
        std::filesystem::remove_all(part, error);
        return std::unexpected(Unwritable(file, why));
      }
    }
    const std::filesystem::path program = part / "bin" / "java.exe";
    if (!std::filesystem::is_regular_file(program, error)) {
      std::filesystem::remove_all(part, error);
      return std::unexpected("Java's archive has no bin/java.exe");
    }
    std::filesystem::remove_all(folder, error);
    std::filesystem::rename(part, folder, error);
    if (error) {
      const std::string why = error.message(); // before the cleanup below can change it
      std::filesystem::remove_all(part, error);
      return std::unexpected(Unwritable(folder, why));
    }
    LogLine("Java " + package->release + " is in " + moho::PathToUtf8(folder));
    const std::filesystem::path java = folder / "bin" / "java.exe";
    if (const int version = ProbeJava(java, job.stop); version == 0 || version < required) {
      return std::unexpected(
        "the Java downloaded into " + moho::PathToUtf8(folder) + " doesn't run here" +
        (version == 0 ? std::string() : " (it is Java " + std::to_string(version) + ")")
      );
    }
    return java;
#else
    (void)job;
    (void)required;
    return std::unexpected(
      std::string(
        "no Java runtime to run FAF's map generator with: install Java (your system's package, version 15 or newer) "
        "or set JAVA_HOME"
      )
    );
#endif
  }

#endif

  /**
   * A "map" job making the generated map in the maps folder.
   */
  std::expected<int, std::string> StartMapGeneration(
    const std::string& requested
  )
  {
    const std::string name = Lower(requested);
    const std::optional<moho::mapgen::GeneratedMapName> map = moho::mapgen::ParseGeneratedMapName(name);
    if (!map) {
      return std::unexpected("not a generated map's name: " + name);
    }
    if (!moho::mapgen::SupportedGenerator(*map)) {
      return std::unexpected(
        "the map was made by FAF's map generator " + map->version + ", and this game runs only its 1.x versions"
      );
    }
    const std::filesystem::path maps = MapFolders().cache;
    const std::string version = map->version;
    return StartJob("map", [name, version, maps](Job& job) {
      // A "map" job: once done, FafLibrary_Job mounts its folder at /maps/<folder> as for a vault download.
      // One generation at a time: a second Watch, or a launcher started again meanwhile, waits here for the first and
      // then finds the map made (each job keeps its own answer for its own caller).
      static std::timed_mutex sGenerating;
      std::unique_lock<std::timed_mutex> one(sGenerating, std::defer_lock);
      while (!job.stop && !one.try_lock_for(std::chrono::milliseconds(100))) {}
      if (job.stop) {
        job.Fail("stopped");
        return;
      }
      const std::filesystem::path folder = maps / moho::PathFromUtf8(name);
      std::error_code error;
      if (moho::mapgen::HasGeneratedMap(maps, name)) {
        std::lock_guard<std::mutex> guard(job.lock);
        job.path = moho::PathToUtf8(folder);
        job.message = name;
        return;
      }
      std::filesystem::create_directories(maps, error);
      if (!std::filesystem::is_directory(maps, error)) {
        job.Fail("can't make the maps folder " + moho::PathToUtf8(maps) + (error ? ": " + error.message() : ""));
        return;
      }
#if SCFA_PLATFORM_ANDROID // never run a JAR from the shared FAF directory
      const auto digest = moho::mapgen::AndroidGeneratorSha256(version);
      if (digest.empty() || !platform::process::gGenerateMapHook) {
        job.Fail("this app has no verified map generator for " + version);
        return;
      }
      const auto generator = moho::ONLINE_CacheFolder() / "map_generator" / moho::mapgen::GeneratorFileName(version);
      const bool present = scfa::update::FileSha256(generator) == digest;
#else
      bool present = false;
      const std::filesystem::path generator = GeneratorFile(version, present);
#endif
      if (!present) {
        {
          std::lock_guard<std::mutex> guard(job.lock);
          job.step = "generator";
        }
        platform::http::Call call;
        call.url = moho::mapgen::GeneratorUrl(version);
        call.userAgent = UserAgent();
        std::string body;
        if (const auto got = JobDownload(job, call, body); !got) {
          job.Fail("FAF's map generator " + version + " didn't download: " + got.error());
          return;
        }
        if (body.size() < 4 || body.compare(0, 2, "PK") != 0) {
          job.Fail("FAF's map generator " + version + " came down as something other than a Java archive");
          return;
        }
        std::filesystem::create_directories(generator.parent_path(), error);
        std::filesystem::path part = generator;
        part += ".part";
        {
          std::ofstream out(part, std::ios::binary | std::ios::trunc);
          out.write(body.data(), static_cast<std::streamsize>(body.size()));
          out.close(); // a full disk may refuse just the last bytes, which leave the buffer only here
          if (!out) {
            const std::string why = StreamFailure(); // before the cleanup below can change it
            std::filesystem::remove(part, error);
            job.Fail(Unwritable(part, why));
            return;
          }
        }
#if SCFA_PLATFORM_ANDROID // check the release before caching it
        if (scfa::update::FileSha256(part) != digest) {
          std::filesystem::remove(part, error);
          job.Fail("FAF's map generator " + version + " failed its SHA-256 check");
          return;
        }
#endif
        std::filesystem::rename(part, generator, error);
        if (error) {
          const std::string why = error.message(); // before the cleanup below can change it
          std::filesystem::remove(part, error);
          job.Fail(Unwritable(generator, why));
          return;
        }
        LogLine("downloaded FAF's map generator " + version + " to " + moho::PathToUtf8(generator));
      }
#if !SCFA_PLATFORM_ANDROID // the app carries its own headless OpenJDK
      const int required = GeneratorNeedsJava(generator);
      auto java = FindJava(required, job.stop);
      if (!java) {
        java = DownloadJava(job, required);
      }
      if (!java) {
        job.Fail(java.error());
        return;
      }
#endif
      if (job.stop) {
        job.Fail("stopped");
        return;
      }
      {
        std::lock_guard<std::mutex> guard(job.lock);
        job.step = "making";
      }
      std::filesystem::create_directories(moho::ONLINE_CacheFolder(), error);
      const std::string log = moho::PathToUtf8(moho::ONLINE_CacheFolder() / "map_generator.log");
#if SCFA_PLATFORM_ANDROID // the app's private Java runtime, started by GameActivity
      LogLine("generating the map " + name + " with the app's Java runtime");
      const auto installed = moho::mapgen::InstallGeneratedMap(
        maps, name, [&](const std::filesystem::path& work) -> std::expected<void, std::string> {
        const auto result =
          platform::process::gGenerateMapHook(moho::PathToUtf8(generator), name, moho::PathToUtf8(work), log, job.stop);
        if (!result) {
          return std::unexpected(result.error());
        }
        if (*result != 0) {
          return std::unexpected("FAF's map generator exited with code " + std::to_string(*result));
        }
        return {};
      }
      );
      if (!installed) {
        job.Fail(installed.error() + " (see " + log + ")");
        return;
      }
      moho::fetched::KeepWhole(folder);
#else
      LogLine(
        "generating the map " + name + " with " + moho::PathToUtf8(*java) + " -jar " + moho::PathToUtf8(generator) +
        " in " + moho::PathToUtf8(maps)
      );
      // FAF's client runs 1.x versions just so: the map's name, the maps folder as the working folder.
      auto child = platform::process::Child::Spawn(
        moho::PathToUtf8(*java), {"-jar", moho::PathToUtf8(generator), "--map-name", name}, moho::PathToUtf8(maps), log
      );
      if (!child) {
        job.Fail("FAF's map generator didn't start: " + child.error());
        return;
      }
      // FAF's client gives it three minutes too.
      const auto deadline = std::chrono::steady_clock::now() + std::chrono::minutes(3);
      while ((*child)->Running()) {
        if (job.stop || std::chrono::steady_clock::now() > deadline) {
          (*child)->Stop(std::chrono::seconds(2));
          std::filesystem::remove_all(folder, error); // a file it was still writing would pass for a whole one
          job.Fail(
            job.stop ? std::string("stopped")
                     : "FAF's map generator took longer than 3 minutes (its output: " + log + ")"
          );
          return;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
      }
      // 1.21.2 also exits with 0 after an exception.
      if (!moho::mapgen::HasGeneratedMap(maps, name)) {
        job.Fail(
          "FAF's map generator made no map " + name + " (exit code " + std::to_string((*child)->ExitCode()) +
          "; its output: " + log + ")"
        );
        return;
      }
#endif
      LogLine("generated the map " + name + " into " + moho::PathToUtf8(maps));
      std::lock_guard<std::mutex> guard(job.lock);
      job.path = moho::PathToUtf8(folder);
      job.message = name;
    }, name);
  }

  int HasMapBody(
    lua_State* const L
  )
  {
    lua_pushboolean(L, lua_isstring(L, 1) && moho::LIBRARY_HasMap(lua_tostring(L, 1)));
    return 1;
  }

  /**
   * id = FafLibrary_GenerateMap{name=}: a map job for the named generator version, or nil and why.
   */
  int GenerateMapBody(
    lua_State* const L
  )
  {
    const auto started = StartMapGeneration(lua_istable(L, 1) ? TableString(L, 1, "name") : "");
    if (!started) {
      lua_pushnil(L);
      lua_pushstring(L, started.error().c_str());
      return 2;
    }
    lua_pushnumber(L, static_cast<lua_Number>(*started));
    return 1;
  }

  /**
   * ok, why = FafLibrary_RemoveMap(folder): a vault map out of the file system and off the disk.
   */
  int RemoveMapBody(
    lua_State* const L
  )
  {
    const std::string folder = lua_isstring(L, 1) ? lua_tostring(L, 1) : "";
    if (!SafeFolderName(folder)) {
      lua_pushboolean(L, 0);
      lua_pushstring(L, "not a map's folder");
      return 2;
    }
    const moho::fetched::Folders folders = MapFolders();
    const std::filesystem::path path = moho::fetched::Find(folders, folder);
    std::error_code error;
    if (!std::filesystem::is_directory(path, error)) {
      lua_pushboolean(L, 0);
      lua_pushstring(L, ("no map folder " + moho::PathToUtf8(path)).c_str());
      return 2;
    }
    (void)moho::DISK_UnmountNow(("/maps/" + folder).c_str());
    ForgetFileInfo(L);
    std::filesystem::remove_all(path, error);
    if (error) {
      lua_pushboolean(L, 0);
      lua_pushstring(L, ("cannot remove " + moho::PathToUtf8(path) + ": " + error.message()).c_str());
      return 2;
    }
    // Beside one the player copied in by hand the cache may have the map too, and the next start would mount that one.
    std::filesystem::remove_all(folders.cache / moho::PathFromUtf8(folder), error);
    LogLine("removed the map " + moho::PathToUtf8(path));
    lua_pushboolean(L, 1);
    lua_pushnil(L);
    return 2;
  }

  // ---------------------------------------------------------------------------------------------------------------
  // Uploads: a map or mod folder of the vault zipped (the folder itself as the archive's top, as FAF's client zips
  // them) and sent to FAF's vault: a map in one multipart request (/maps/upload with its ranked flag), a mod in three
  // (the API's signed upload address from /mods/upload/start, the archive put there, /mods/upload/complete), as the FAF
  // client sends them.

  /**
   * The files under `folder` as zip entries named "<folder's name>/...", folders ending in "/"; or why not. `forLan`:
   * only what another player's computer takes (online/LanFiles.h), without what starts with a dot (.git).
   */
  std::expected<std::vector<scfa::online::ZipEntry>, std::string> FolderEntries(
    const std::filesystem::path& folder,
    const bool forLan = false,
    const std::atomic<bool>* const stop = nullptr
  )
  {
    constexpr std::uintmax_t kLimit = 512ull * 1024 * 1024;
    std::vector<scfa::online::ZipEntry> entries;
    const std::string top = reinterpret_cast<const char*>(folder.filename().generic_u8string().c_str());
    entries.push_back({top + "/", ""});
    std::uintmax_t total = 0;
    std::error_code error;
    for (auto it = std::filesystem::recursive_directory_iterator(folder, error);
         !error && it != std::filesystem::recursive_directory_iterator();
         it.increment(error)) {
      if (stop != nullptr && stop->load()) {
        return std::unexpected(std::string("stopped"));
      }
      if (it->is_symlink(error)) {
        continue; // nothing outside the folder goes along
      }
      if (forLan && moho::PathToUtf8(it->path().filename()).starts_with(".")) {
        it.disable_recursion_pending();
        continue;
      }
      if (forLan && !it->is_directory(error) && !scfa::online::LanFileKind(moho::PathToUtf8(it->path().filename()))) {
        continue;
      }
      const std::u8string relative = std::filesystem::relative(it->path(), folder, error).generic_u8string();
      const std::string name = top + "/" + reinterpret_cast<const char*>(relative.c_str());
      if (it->is_directory(error)) {
        entries.push_back({name + "/", ""});
        continue;
      }
      total += it->file_size(error);
      if (total > kLimit) {
        return std::unexpected(std::string("the folder is over 512 MB"));
      }
      std::ifstream in(it->path(), std::ios::binary);
      std::string data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
      if (!in && !in.eof()) {
        return std::unexpected("can't read " + moho::PathToUtf8(it->path()));
      }
      entries.push_back({name, std::move(data)});
    }
    if (error) {
      return std::unexpected("can't read " + moho::PathToUtf8(folder) + ": " + error.message());
    }
    return entries;
  }

  /**
   * A request to FAF's API with the player's token (`contentType` and `body` when it sends one); the answer or why
   * not.
   */
  std::expected<std::string, std::string> ApiCall(
    const std::string& method,
    const std::string& url,
    const std::string& contentType,
    const std::string& body,
    const bool signedIn = true
  )
  {
    platform::http::Call call;
    call.method = method;
    call.url = url;
    call.body = body;
    call.userAgent = UserAgent();
    call.headers = "Accept: application/json\r\n";
    if (signedIn) {
      const auto token = moho::ONLINE_AccessToken();
      if (!token) {
        return std::unexpected("sign in to FAF first (" + token.error() + ")");
      }
      call.headers += "Authorization: Bearer " + *token + "\r\n";
    }
    if (!contentType.empty()) {
      call.headers += "Content-Type: " + contentType + "\r\n";
    }
    long status = 0;
    std::string answer;
    if (const auto sent = platform::http::Request(call, status, answer); !sent) {
      return std::unexpected("no answer: " + sent.error());
    }
    if (status >= 200 && status < 300) {
      return answer;
    }
    std::string why = "HTTP " + std::to_string(status);
    if (const auto parsed = ParseJson(answer); parsed) {
      if (
        const JsonNode* const errors = parsed->Get("errors");
        errors != nullptr && errors->kind == JsonNode::Kind::Array && !errors->items.empty()
      ) {
        const std::string detail = errors->items[0].String("detail");
        const std::string title = errors->items[0].String("title");
        if (!detail.empty() || !title.empty()) {
          why += ": " + (detail.empty() ? title : detail);
        }
      }
    }
    return std::unexpected(why);
  }

  /**
   * id, why = FafLibrary_Upload{kind = "map" or "mod", folder = <its name in the vault's maps or mods folder>,
   * ranked = <a map's ranked flag>}: the folder zipped and sent to FAF's vault under the signed-in player.
   */
  int UploadBody(
    lua_State* const L
  )
  {
    const std::string kind = lua_istable(L, 1) ? TableString(L, 1, "kind") : "";
    const std::string folder = lua_istable(L, 1) ? TableString(L, 1, "folder") : "";
    bool ranked = false;
    if (lua_istable(L, 1)) {
      lua_pushstring(L, "ranked");
      lua_gettable(L, 1);
      ranked = lua_toboolean(L, -1) != 0;
      lua_pop(L, 1);
    }
    std::error_code error;
    const std::filesystem::path path =
      kind == "map" ? moho::fetched::Find(MapFolders(), folder) : ModsFolder() / moho::PathFromUtf8(folder);
    if ((kind != "map" && kind != "mod") || !SafeFolderName(folder) || !std::filesystem::is_directory(path, error)) {
      lua_pushnil(L);
      lua_pushstring(L, ("no " + kind + " folder " + folder + " in the vault").c_str());
      return 2;
    }
    const std::string api = moho::ONLINE_ApiBase();
    lua_pushnumber(L, static_cast<lua_Number>(StartJob("api", [kind, folder, path, ranked, api](Job& job) {
      const auto entries = FolderEntries(path);
      if (!entries) {
        job.Fail(entries.error());
        return;
      }
      const auto zip = scfa::online::WriteZip(*entries);
      if (!zip) {
        job.Fail(zip.error());
        return;
      }
      job.total = static_cast<std::uint64_t>(zip->size());
      if (kind == "map") {
        const std::string boundary =
          "scfa" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
        std::string body = "--" + boundary + "\r\nContent-Disposition: form-data; name=\"file\"; filename=\"" + folder +
          ".zip\"\r\nContent-Type: application/zip\r\n\r\n";
        body += *zip;
        body += "\r\n--" + boundary +
          "\r\nContent-Disposition: form-data; name=\"metadata\"\r\n"
          "Content-Type: application/json\r\n\r\n";
        body += ranked ? "{\"isRanked\":true}" : "{\"isRanked\":false}";
        body += "\r\n--" + boundary + "--\r\n";
        const auto sent = ApiCall("POST", api + "/maps/upload", "multipart/form-data; boundary=" + boundary, body);
        if (!sent) {
          job.Fail("FAF's vault refused the map: " + sent.error());
          return;
        }
      } else {
        const auto start = ApiCall("GET", api + "/mods/upload/start", "", "");
        const auto address =
          start ? ParseJson(*start) : std::expected<JsonNode, std::string>(std::unexpected(start.error()));
        const std::string url = address ? address->String("uploadUrl") : "";
        const std::string requestId = address ? address->String("requestId") : "";
        if (url.rfind("https://", 0) != 0 && url.rfind("http://", 0) != 0) {
          job.Fail(
            "FAF's vault gave no upload address: " + (start ? std::string("its answer has none") : start.error())
          );
          return;
        }
        if (const auto put = ApiCall("PUT", url, "application/zip", *zip, false); !put) {
          job.Fail("the mod's archive didn't upload: " + put.error());
          return;
        }
        using scfa::online::JsonObject;
        using scfa::online::JsonString;
        const std::string complete = scfa::online::ToJson(JsonObject({{"requestId", JsonString(requestId)}}));
        if (const auto done = ApiCall("POST", api + "/mods/upload/complete", "application/json", complete); !done) {
          job.Fail("FAF's vault didn't take the mod: " + done.error());
          return;
        }
      }
      job.received = job.total.load();
      LogLine("uploaded the " + kind + " " + folder + " (" + std::to_string(zip->size()) + " bytes)");
      std::lock_guard<std::mutex> guard(job.lock);
      job.message = folder;
      job.answer = scfa::online::JsonObject({});
    })));
    return 1;
  }

  /**
   * text FafLibrary_ModsFolder(): the vault's mods folder on disk.
   */
  int ModsFolderBody(
    lua_State* const L
  )
  {
    lua_pushstring(L, moho::PathToUtf8(ModsFolder()).c_str());
    return 1;
  }

  // ---------------------------------------------------------------------------------------------------------------
  // Pictures from FAF's content server (map thumbnails): kept on disk in the launcher's own data folder (where the
  // sign-in is kept, so always writable; the vault folder is found through FAF's files and may not be) and read through
  // the game's files. The file system indexes a folder when it mounts it, so new pictures are mounted again in one go
  // (FafLibrary_MountThumbnails) once a page's downloads are in.

  constexpr const char* kThumbnailMount = "/scfa_thumbnails";
  constexpr std::size_t kThumbnailMaxBytes = 4 * 1024 * 1024;
  bool gThumbnailsMounted = false;      ///< the folder is in the game's file system (main thread)
  std::set<std::string> gThumbnailsNew; ///< files written since it was mounted (main thread)

  std::filesystem::path ThumbnailFolder()
  {
    return moho::ONLINE_CacheFolder() / "thumbnails";
  }

  /**
   * A picture's file name: a hash of its address, with the address's own extension (.png when it has none).
   */
  std::string ThumbnailName(
    const std::string& url
  )
  {
    std::uint64_t hash = 1469598103934665603ULL;
    for (const unsigned char c : url) {
      hash = (hash ^ c) * 1099511628211ULL;
    }
    std::string extension = ".png";
    if (const auto dot = url.find_last_of('.'); dot != std::string::npos && url.find('/', dot) == std::string::npos) {
      const std::string own = Lower(url.substr(dot));
      if (own == ".jpg" || own == ".jpeg" || own == ".dds") {
        extension = own;
      }
    }
    char text[24];
    (void)std::snprintf(text, sizeof(text), "%016llx", static_cast<unsigned long long>(hash));
    return text + extension;
  }

  /**
   * Mounts the pictures' folder (again, when pictures came since): true when the game can read every one.
   */
  bool MountThumbnails()
  {
    if (gThumbnailsMounted && gThumbnailsNew.empty()) {
      return true;
    }
    std::error_code error;
    std::filesystem::create_directories(ThumbnailFolder(), error);
    if (gThumbnailsMounted) {
      (void)moho::DISK_UnmountNow(kThumbnailMount);
    }
    const bool first = !gThumbnailsMounted;
    gThumbnailsMounted = moho::DISK_MountDirectoryNow(ThumbnailFolder(), kThumbnailMount);
    if (gThumbnailsMounted) {
      gThumbnailsNew.clear();
    }
    if (first || !gThumbnailsMounted) {
      LogLine(
        (gThumbnailsMounted ? "pictures are kept in " : "the pictures' folder could not be mounted: ") +
        moho::PathToUtf8(ThumbnailFolder())
      );
    }
    return gThumbnailsMounted;
  }

  /**
   * path, id = FafLibrary_Thumbnail(url): a picture from FAF's content server. path (a path of the game's files) when
   * it can be shown now; else id, the download bringing it (FafLibrary_Job).
   */
  int PushThumbnail(
    lua_State* const L,
    const std::string& url
  )
  {
    if (url.empty() || !AllowedPictureUrl(url)) {
      lua_pushnil(L);
      lua_pushnil(L);
      return 2;
    }
    const std::string name = ThumbnailName(url);
    const std::filesystem::path file = ThumbnailFolder() / name;
    std::error_code error;
    const auto size = std::filesystem::file_size(file, error);
    if (!error && size > 0) {
      if (!gThumbnailsMounted && gThumbnailsNew.empty()) {
        (void)MountThumbnails(); // the first picture this run: the folder as it is on disk
      }
      if (gThumbnailsMounted && !gThumbnailsNew.contains(name)) {
        lua_pushstring(L, (std::string(kThumbnailMount) + "/" + name).c_str());
        lua_pushnil(L);
        return 2;
      }
      lua_pushnil(L);
      lua_pushnumber(L, 0);
      return 2;
    }
    lua_pushnil(L);
    lua_pushnumber(L, static_cast<lua_Number>(StartJob("thumbnail", [url, file, name](Job& job) {
      platform::http::Call call;
      call.url = url;
      call.userAgent = UserAgent();
      long status = 0;
      std::string body;
      if (const auto sent = platform::http::Request(call, status, body, &job.received, &job.total); !sent) {
        job.Fail("the picture didn't download: " + sent.error());
        return;
      }
      if (status != 200 || body.empty() || body.size() > kThumbnailMaxBytes) {
        job.Fail("the content server answered HTTP " + std::to_string(status));
        return;
      }
      if (const auto written = WriteWhole(file, body); !written) {
        job.Fail(written.error());
        return;
      }
      std::lock_guard<std::mutex> guard(job.lock);
      job.path = name;
    })));
    return 2;
  }

  int ThumbnailBody(
    lua_State* const L
  )
  {
    return PushThumbnail(L, moho::ONLINE_ServiceUrl(lua_isstring(L, 1) ? lua_tostring(L, 1) : ""));
  }

  /**
   * The content server's small preview of a map by its folder name, the address FAF's own client shows for a game's
   * map (<content>/maps/previews/small/<folder, lower case>.png). Empty for a generated map, which has none there.
   */
  std::string MapPreviewUrl(
    const std::string& folder
  )
  {
    return ContentMapUrl(folder, "previews/small/", ".png");
  }

  /**
   * path, id = FafLibrary_MapPreview(folder): FafLibrary_Thumbnail of the map's preview on the content server.
   */
  int MapPreviewBody(
    lua_State* const L
  )
  {
    return PushThumbnail(L, MapPreviewUrl(lua_isstring(L, 1) ? lua_tostring(L, 1) : ""));
  }

  /**
   * bool FafLibrary_MountThumbnails(): the pictures downloaded since the last call readable by the game.
   */
  int MountThumbnailsBody(
    lua_State* const L
  )
  {
    const bool mounted = MountThumbnails();
    ForgetFileInfo(L);
    lua_pushboolean(L, mounted ? 1 : 0);
    return 1;
  }

  /**
   * id = FafLibrary_Api(path[, query]): GET <FAF's API><path>?<query> with the player's sign-in, the answer read as
   * JSON.
   */
  int ApiBody(
    lua_State* const L
  )
  {
    const std::string path = lua_isstring(L, 1) ? lua_tostring(L, 1) : "";
    if (
      // FAF's data, the signed-in player, and FAF's tournaments (the API's Challonge proxy, as the FAF client reads
      // them).
      (path.rfind("/data/", 0) != 0 && path != "/me" && path != "/challonge/v1/tournaments.json") ||
      path.find("..") != std::string::npos || path.find_first_of(" \r\n?#%&") != std::string::npos
    ) {
      lua_pushnil(L);
      lua_pushstring(L, "not a path of FAF's data");
      return 2;
    }
    std::vector<std::pair<std::string, std::string>> parameters;
    if (lua_istable(L, 2)) {
      lua_pushnil(L);
      while (lua_next(L, 2) != 0) {
        if (lua_type(L, -2) == LUA_TSTRING && lua_isstring(L, -1)) {
          parameters.emplace_back(lua_tostring(L, -2), lua_tostring(L, -1));
        }
        lua_pop(L, 1);
      }
      std::sort(parameters.begin(), parameters.end());
    }
    const std::string url = scfa::online::ApiUrl(moho::ONLINE_ApiBase(), path, parameters);
    lua_pushnumber(L, static_cast<lua_Number>(StartJob("api", [url](Job& job) {
      const auto body = ApiGet(url);
      if (!body) {
        job.Fail(body.error());
        return;
      }
      auto parsed = ParseJson(*body);
      if (!parsed) {
        job.Fail("FAF's API answered with something that isn't JSON");
        return;
      }
      std::lock_guard<std::mutex> guard(job.lock);
      job.answer = std::move(*parsed);
    })));
    return 1;
  }

  /**
   * A JSON value as a Lua value on the stack: objects as tables, arrays from 1, null as nil.
   */
  void PushJson(
    lua_State* const L,
    const JsonNode& node,
    const int depth
  )
  {
    if (depth > 40) {
      lua_pushnil(L);
      return;
    }
    switch (node.kind) {
    case JsonNode::Kind::Bool:
      lua_pushboolean(L, node.boolean ? 1 : 0);
      return;
    case JsonNode::Kind::Number:
      lua_pushnumber(L, static_cast<lua_Number>(node.number));
      return;
    case JsonNode::Kind::String:
      lua_pushstring(L, node.text.c_str());
      return;
    case JsonNode::Kind::Array: {
      lua_newtable(L);
      int index = 1;
      for (const JsonNode& item : node.items) {
        PushJson(L, item, depth + 1);
        lua_rawseti(L, -2, index++);
      }
      return;
    }
    case JsonNode::Kind::Object:
      lua_newtable(L);
      for (const auto& [key, value] : node.members) {
        if (value.kind == JsonNode::Kind::Null) {
          continue;
        }
        lua_pushstring(L, key.c_str());
        PushJson(L, value, depth + 1);
        lua_rawset(L, -3);
      }
      return;
    default:
      lua_pushnil(L);
      return;
    }
  }

  /**
   * id = FafLibrary_SearchMods{name=, author=, type=, recommended=, sort=, page=, pageSize=}.
   */
  int SearchModsBody(
    lua_State* const L
  )
  {
    ModQuery query;
    if (lua_istable(L, 1)) {
      query.name = TableString(L, 1, "name");
      query.author = TableString(L, 1, "author");
      query.type = TableString(L, 1, "type");
      query.recommendedOnly = TableBool(L, 1, "recommended");
      if (const std::string sort = TableString(L, 1, "sort"); !sort.empty()) {
        query.sort = sort;
      }
      query.page = static_cast<int>(TableNumber(L, 1, "page", 1));
      query.pageSize = static_cast<int>(TableNumber(L, 1, "pageSize", 36));
    }
    const std::string url = ModSearchUrl(moho::ONLINE_ApiBase(), query);
    lua_pushnumber(L, static_cast<lua_Number>(StartJob("mods", [url](Job& job) {
      const auto body = ApiGet(url);
      if (!body) {
        job.Fail(body.error());
        return;
      }
      VaultPage page;
      auto rows = ReadModPage(*body, &page);
      if (!rows) {
        job.Fail(rows.error());
        return;
      }
      std::lock_guard<std::mutex> guard(job.lock);
      job.page = page;
      job.mods = std::move(*rows);
    })));
    return 1;
  }

  void PushReplayRows(
    lua_State* const L,
    const std::vector<VaultReplay>& rows
  )
  {
    lua_pushstring(L, "items");
    lua_newtable(L);
    int index = 1;
    for (const VaultReplay& row : rows) {
      lua_newtable(L);
      SetField(L, "id", row.id);
      SetField(L, "title", row.title);
      SetField(L, "map", Lower(row.mapFolder));
      SetField(L, "mapName", row.mapName);
      SetField(L, "featuredMod", row.featuredMod);
      SetField(L, "startTime", row.startTime);
      SetField(L, "endTime", row.endTime);
      SetField(L, "wallSeconds", row.wallSeconds);
      SetField(L, "seconds", row.seconds);
      SetBool(L, "available", row.replayAvailable);
      SetField(L, "validity", row.validity);
      SetField(L, "reviewScore", row.reviewScore);
      SetField(L, "reviews", static_cast<double>(row.reviews));
      lua_pushstring(L, "players");
      lua_newtable(L);
      int playerIndex = 1;
      for (const VaultReplayPlayer& player : row.players) {
        lua_newtable(L);
        SetField(L, "name", player.login);
        SetField(L, "team", static_cast<double>(player.team));
        SetField(L, "faction", player.faction);
        SetField(L, "rating", static_cast<double>(player.rating));
        SetBool(L, "rated", player.rated);
        SetField(L, "ratingAfter", static_cast<double>(player.ratingAfter));
        SetBool(L, "changed", player.changed);
        SetField(L, "result", player.result);
        SetField(L, "score", player.score);
        lua_rawseti(L, -2, playerIndex++);
      }
      lua_rawset(L, -3);
      lua_rawseti(L, -2, index++);
    }
    lua_rawset(L, -3);
  }

  void PushModRows(
    lua_State* const L,
    const std::vector<VaultMod>& rows
  )
  {
    lua_pushstring(L, "items");
    lua_newtable(L);
    int index = 1;
    for (const VaultMod& row : rows) {
      lua_newtable(L);
      SetField(L, "id", row.id);
      SetField(L, "name", row.name);
      SetField(L, "author", row.author);
      SetField(L, "uploader", row.uploader);
      SetBool(L, "recommended", row.recommended);
      SetField(L, "uid", row.uid);
      SetField(L, "version", row.version);
      SetField(L, "description", row.description);
      SetField(L, "type", row.type);
      SetBool(L, "ranked", row.ranked);
      SetField(L, "downloadUrl", row.downloadUrl);
      SetField(L, "thumbnailUrl", row.thumbnailUrl);
      SetField(L, "updateTime", row.updateTime);
      SetField(L, "reviewScore", row.reviewScore);
      SetField(L, "reviews", static_cast<double>(row.reviews));
      lua_rawseti(L, -2, index++);
    }
    lua_rawset(L, -3);
  }

  /**
   * A finished map or mod job's folder into the game's file system (/maps/<folder>, /mods/<folder>), once; on the main
   * thread, which owns the mounts. `L` (may be null) has its Lua file-info cache emptied after the change. A mod in the
   * cache waits for its replay (ReplayMods).
   */
  void MountFinishedJob(
    Job& job,
    lua_State* const L
  )
  {
    if ((job.kind != "map" && job.kind != "mod") || job.failed || job.mounted) {
      return;
    }
    job.mounted = true;
    if (job.kind == "mod" && moho::fetched::Cached(ModFolders(), moho::PathFromUtf8(job.path))) {
      return;
    }
    const std::string root = job.kind == "map" ? "/maps/" : "/mods/";
    const std::string folder = job.message;
    (void)moho::DISK_UnmountNow((root + folder).c_str()); // an older version's
    if (!moho::DISK_MountDirectoryNow(moho::PathFromUtf8(job.path), (root + folder).c_str())) {
      job.Fail("installed, but the game couldn't read it yet: it is there after a restart");
    }
    if (L != nullptr) {
      ForgetFileInfo(L);
    }
  }

  /**
   * table|nil FafLibrary_Job(id): {kind, state ("working", "done", "failed"), message, received, total, path, items,
   * totalPages, totalRecords}. A finished job is answered once, then forgotten; nil for one that isn't known.
   */
  int JobBody(
    lua_State* const L
  )
  {
    const int id = lua_isnumber(L, 1) ? static_cast<int>(lua_tonumber(L, 1)) : 0;
    std::shared_ptr<Job> job;
    {
      std::lock_guard<std::mutex> guard(gJobsLock);
      const auto found = gJobs.find(id);
      if (found == gJobs.end()) {
        lua_pushnil(L);
        return 1;
      }
      job = found->second;
    }
    const bool done = job->done.load();
    lua_newtable(L);
    SetField(L, "kind", job->kind);
    SetField(L, "received", static_cast<double>(job->received.load()));
    SetField(L, "total", static_cast<double>(job->total.load()));
    if (!done) {
      SetField(L, "state", "working");
      PushWaiting(L, *job);
      {
        std::lock_guard<std::mutex> guard(job->lock);
        SetField(L, "step", job->step);
      }
      return 1;
    }
    if (job->thread.joinable()) {
      job->thread.join();
    }
    if (job->kind == "thumbnail" && !job->failed && !job->mounted) {
      job->mounted = true;
      std::lock_guard<std::mutex> guard(job->lock);
      gThumbnailsNew.insert(job->path); // readable after the next FafLibrary_MountThumbnails
    }
    MountFinishedJob(*job, L);
    {
      std::lock_guard<std::mutex> guard(job->lock);
      SetField(L, "state", job->failed ? "failed" : "done");
      SetField(L, "message", job->message);
      SetField(L, "path", job->path);
      SetField(L, "totalPages", static_cast<double>(job->page.totalPages));
      SetField(L, "totalRecords", static_cast<double>(job->page.totalRecords));
      if (job->kind == "replays") {
        PushReplayRows(L, job->replays);
      } else if (job->kind == "mods") {
        PushModRows(L, job->mods);
      } else if (job->kind == "api" && !job->failed) {
        lua_pushstring(L, "data");
        PushJson(L, job->answer, 0);
        lua_rawset(L, -3);
      }
    }
    std::lock_guard<std::mutex> guard(gJobsLock);
    gJobs.erase(id);
    return 1;
  }

  /**
   * FafLibrary_StopJob(id): a download or a generated map's making nobody wants any more ends soon, "failed" with
   * "stopped" (FafLibrary_Job, which is still to be asked). What came of a download is kept: the next one of the same
   * file goes on from it.
   */
  int StopJobBody(
    lua_State* const L
  )
  {
    std::lock_guard<std::mutex> guard(gJobsLock);
    if (const auto found = gJobs.find(static_cast<int>(lua_tonumber(L, 1))); found != gJobs.end()) {
      found->second->stop = true;
    }
    return 0;
  }

  /**
   * A map's, mod's or replay's download, until it is unpacked; the searches are none.
   */
  [[nodiscard]] bool IsDownloadUnderWay(
    const Job& job
  )
  {
    return (job.kind == "map" || job.kind == "mod" || job.kind == "replay") && !job.done.load();
  }

  /**
   * table FafLibrary_Downloads(): the map, mod and replay downloads under way, oldest first.
   */
  int DownloadsBody(
    lua_State* const L
  )
  {
    std::vector<std::shared_ptr<Job>> list;
    {
      std::lock_guard<std::mutex> guard(gJobsLock);
      for (const auto& [id, job] : gJobs) {
        if (IsDownloadUnderWay(*job)) {
          list.push_back(job);
        }
      }
    }
    lua_newtable(L);
    int index = 1;
    for (const auto& job : list) {
      lua_newtable(L);
      SetField(L, "id", static_cast<double>(job->id));
      SetField(L, "kind", job->kind);
      SetField(L, "received", static_cast<double>(job->received.load()));
      SetField(L, "total", static_cast<double>(job->total.load()));
      PushWaiting(L, *job);
      lua_rawseti(L, -2, index++);
    }
    return 1;
  }

  template <int (*Body)(lua_State*)>
  int Binding(
    lua_State* const luaContext
  )
  {
    LuaPlus::LuaState* const state = moho::SCR_ResolveBindingState(luaContext);
    return state != nullptr && state->m_state != nullptr ? Body(state->m_state) : 0;
  }

  void RegisterLibraryBindings()
  {
    static moho::CScrLuaBinder localTime(
      moho::SCR_UserLuaInitSet(),
      "FafLibrary_LocalTime",
      &Binding<&LocalTimeBody>,
      nullptr,
      "<global>",
      "string FafLibrary_LocalTime(when) - seconds since 1970 or an ISO time, as this computer's local time."
    );
    static moho::CScrLuaBinder utcDate(
      moho::SCR_UserLuaInitSet(),
      "FafLibrary_UtcDate",
      &Binding<&UtcDateBody>,
      nullptr,
      "<global>",
      "string FafLibrary_UtcDate(daysAgo) - the UTC date that many days back, as 2026-10-28T00:00:00Z."
    );
    static moho::CScrLuaBinder utcNow(
      moho::SCR_UserLuaInitSet(),
      "FafLibrary_UtcNow",
      &Binding<&UtcNowBody>,
      nullptr,
      "<global>",
      "number FafLibrary_UtcNow() - seconds since 1970, UTC."
    );
    static moho::CScrLuaBinder news(
      moho::SCR_UserLuaInitSet(),
      "FafLibrary_News",
      &Binding<&NewsBody>,
      nullptr,
      "<global>",
      "number FafLibrary_News{page=, categories=, list=} - FAF's news posts or categories; FafLibrary_Job(id).data."
    );
    static moho::CScrLuaBinder saveReview(
      moho::SCR_UserLuaInitSet(),
      "FafLibrary_SaveReview",
      &Binding<&SaveReviewBody>,
      nullptr,
      "<global>",
      "number, string FafLibrary_SaveReview{kind=, subject=, review=, player=, score=, text=} - "
      "writes the player's review of a map, mod or game to FAF."
    );
    static moho::CScrLuaBinder deleteReview(
      moho::SCR_UserLuaInitSet(),
      "FafLibrary_DeleteReview",
      &Binding<&DeleteReviewBody>,
      nullptr,
      "<global>",
      "number, string FafLibrary_DeleteReview{kind=, review=} - takes the player's review off FAF."
    );
    static moho::CScrLuaBinder report(
      moho::SCR_UserLuaInitSet(),
      "FafLibrary_Report",
      &Binding<&ReportBody>,
      nullptr,
      "<global>",
      "number, string FafLibrary_Report{reporter=, player=, text=, game=, time=} - "
      "sends the player's report of another player to FAF's moderators."
    );
    static moho::CScrLuaBinder bugReportInfo(
      moho::SCR_UserLuaInitSet(),
      "FafLibrary_BugReportInfo",
      &Binding<&BugReportInfoBody>,
      nullptr,
      "<global>",
      "table FafLibrary_BugReportInfo() - what a bug report attaches: {files, sends, crash, offer}."
    );
    static moho::CScrLuaBinder sendBugReport(
      moho::SCR_UserLuaInitSet(),
      "FafLibrary_SendBugReport",
      &Binding<&SendBugReportBody>,
      nullptr,
      "<global>",
      "number, string FafLibrary_SendBugReport{what=, contact=, player=, attach=} - "
      "sends a bug report with the logs and the last crashes to this engine's developers."
    );
    static moho::CScrLuaBinder showBugReports(
      moho::SCR_UserLuaInitSet(),
      "FafLibrary_ShowBugReports",
      &Binding<&ShowBugReportsBody>,
      nullptr,
      "<global>",
      "bool FafLibrary_ShowBugReports() - opens the folder of the bug reports that weren't sent."
    );
    static moho::CScrLuaBinder releases(
      moho::SCR_UserLuaInitSet(),
      "FafLibrary_Releases",
      &Binding<&ReleasesBody>,
      nullptr,
      "<global>",
      "number FafLibrary_Releases() - this engine's releases on GitHub, newest first, as the job's data."
    );
    static moho::CScrLuaBinder events(
      moho::SCR_UserLuaInitSet(),
      "FafLibrary_Events",
      &Binding<&EventsBody>,
      nullptr,
      "<global>",
      "number FafLibrary_Events() - FAF's community events catalogue, as the job's data."
    );
    static moho::CScrLuaBinder upload(
      moho::SCR_UserLuaInitSet(),
      "FafLibrary_Upload",
      &Binding<&UploadBody>,
      nullptr,
      "<global>",
      "number, string FafLibrary_Upload{kind=, folder=, ranked=} - uploads a vault map or mod folder to FAF."
    );
    static moho::CScrLuaBinder localReplays(
      moho::SCR_UserLuaInitSet(),
      "FafLibrary_LocalReplays",
      &Binding<&LocalReplaysBody>,
      nullptr,
      "<global>",
      "table FafLibrary_LocalReplays() - the replays on this computer: {path, file, source, size, time}."
    );
    static moho::CScrLuaBinder replayInfo(
      moho::SCR_UserLuaInitSet(),
      "FafLibrary_ReplayInfo",
      &Binding<&ReplayInfoBody>,
      nullptr,
      "<global>",
      "table, string FafLibrary_ReplayInfo(path) - what a replay's head says (title, map, players, mods...)."
    );
    static moho::CScrLuaBinder prepareReplay(
      moho::SCR_UserLuaInitSet(),
      "FafLibrary_PrepareReplay",
      &Binding<&PrepareReplayBody>,
      nullptr,
      "<global>",
      "bool, string FafLibrary_PrepareReplay(path) - a file LaunchReplaySession plays (a FAF replay decoded)."
    );
    static moho::CScrLuaBinder replayLength(
      moho::SCR_UserLuaInitSet(),
      "FafLibrary_ReplayLength",
      &Binding<&ReplayLengthBody>,
      nullptr,
      "<global>",
      "number, string FafLibrary_ReplayLength(path) - the game's length in a replay, in game seconds."
    );
    static moho::CScrLuaBinder searchReplays(
      moho::SCR_UserLuaInitSet(),
      "FafLibrary_SearchReplays",
      &Binding<&SearchReplaysBody>,
      nullptr,
      "<global>",
      "number FafLibrary_SearchReplays(query) - searches FAF's replay vault; FafLibrary_Job(id) has the answer."
    );
    static moho::CScrLuaBinder downloadReplay(
      moho::SCR_UserLuaInitSet(),
      "FafLibrary_DownloadReplay",
      &Binding<&DownloadReplayBody>,
      nullptr,
      "<global>",
      "number FafLibrary_DownloadReplay(gameId, name) - downloads that game's replay; FafLibrary_Job(id) follows it."
    );
    static moho::CScrLuaBinder searchMods(
      moho::SCR_UserLuaInitSet(),
      "FafLibrary_SearchMods",
      &Binding<&SearchModsBody>,
      nullptr,
      "<global>",
      "number FafLibrary_SearchMods(query) - searches FAF's mod vault; FafLibrary_Job(id) has the answer."
    );
    static moho::CScrLuaBinder installMod(
      moho::SCR_UserLuaInitSet(),
      "FafLibrary_InstallMod",
      &Binding<&InstallModBody>,
      nullptr,
      "<global>",
      "number FafLibrary_InstallMod{url=, uid=, name=, forGame=} - downloads a mod from FAF's vault and makes it "
      "usable at once."
    );
    static moho::CScrLuaBinder hasFetchedMod(
      moho::SCR_UserLuaInitSet(),
      "FafLibrary_HasFetchedMod",
      &Binding<&HasFetchedModBody>,
      nullptr,
      "<global>",
      "bool FafLibrary_HasFetchedMod(uid) - whether an earlier replay left that mod in the app's cache."
    );
    static moho::CScrLuaBinder useFetchedMods(
      moho::SCR_UserLuaInitSet(),
      "FafLibrary_UseFetchedMods",
      &Binding<&UseFetchedModsBody>,
      nullptr,
      "<global>",
      "FafLibrary_UseFetchedMods(uids) - the mods in the app's cache that the replay just launched needs, until it "
      "ends."
    );
    static moho::CScrLuaBinder removeMod(
      moho::SCR_UserLuaInitSet(),
      "FafLibrary_RemoveMod",
      &Binding<&RemoveModBody>,
      nullptr,
      "<global>",
      "bool, string FafLibrary_RemoveMod(folder) - takes a mod out of the game and off the disk."
    );
    static moho::CScrLuaBinder installMap(
      moho::SCR_UserLuaInitSet(),
      "FafLibrary_InstallMap",
      &Binding<&InstallMapBody>,
      nullptr,
      "<global>",
      "number FafLibrary_InstallMap{url=, name=, forGame=} - downloads a map from FAF's vault into the maps folder, "
      "mounted at once; without a url, the map in the folder `name`."
    );
    static moho::CScrLuaBinder hasMap(
      moho::SCR_UserLuaInitSet(),
      "ScfaLibrary_HasMap",
      &Binding<&HasMapBody>,
      nullptr,
      "<global>",
      "bool ScfaLibrary_HasMap(folder) - whether the game can see the map's files."
    );
    static moho::CScrLuaBinder generateMap(
      moho::SCR_UserLuaInitSet(),
      "FafLibrary_GenerateMap",
      &Binding<&GenerateMapBody>,
      nullptr,
      "<global>",
      "number|nil, string FafLibrary_GenerateMap{name=} - makes a generated map (FAF's map generator) in the maps "
      "folder; FafLibrary_Job(id) follows it."
    );
    static moho::CScrLuaBinder removeMap(
      moho::SCR_UserLuaInitSet(),
      "FafLibrary_RemoveMap",
      &Binding<&RemoveMapBody>,
      nullptr,
      "<global>",
      "bool, string FafLibrary_RemoveMap(folder) - takes a vault map out of the game and off the disk."
    );
    static moho::CScrLuaBinder rawFileInfo(
      moho::SCR_UserLuaInitSet(),
      "ScfaDisk_FileInfo",
      &moho::cfunc_DiskGetFileInfo,
      nullptr,
      "<global>",
      "FileInfo|false ScfaDisk_FileInfo(path) - the engine's DiskGetFileInfo, never cached."
    );
#if SCFA_PLATFORM_ANDROID // the app takes them from a computer's share (docs/playing/PHONE_SHARE.md)
    static moho::CScrLuaBinder takeSharedMods(
      moho::SCR_UserLuaInitSet(),
      "FafLibrary_TakeSharedMods",
      &Binding<&TakeSharedModsBody>,
      nullptr,
      "<global>",
      "table FafLibrary_TakeSharedMods() - the UI mods the app took from a computer into the mods folder; their list, "
      "nil without any."
    );
#endif
    static moho::CScrLuaBinder modsFolder(
      moho::SCR_UserLuaInitSet(),
      "FafLibrary_ModsFolder",
      &Binding<&ModsFolderBody>,
      nullptr,
      "<global>",
      "string FafLibrary_ModsFolder() - the vault's mods folder on disk."
    );
    static moho::CScrLuaBinder api(
      moho::SCR_UserLuaInitSet(),
      "FafLibrary_Api",
      &Binding<&ApiBody>,
      nullptr,
      "<global>",
      "number FafLibrary_Api(path, query) - reads FAF's API (/data/... or /me); FafLibrary_Job(id).data has it."
    );
    static moho::CScrLuaBinder thumbnail(
      moho::SCR_UserLuaInitSet(),
      "FafLibrary_Thumbnail",
      &Binding<&ThumbnailBody>,
      nullptr,
      "<global>",
      "string, number FafLibrary_Thumbnail(url) - a picture of FAF's content server: its game path, or a download."
    );
    static moho::CScrLuaBinder mapPreview(
      moho::SCR_UserLuaInitSet(),
      "FafLibrary_MapPreview",
      &Binding<&MapPreviewBody>,
      nullptr,
      "<global>",
      "string, number FafLibrary_MapPreview(folder) - a map's small preview from the content server, as Thumbnail."
    );
    static moho::CScrLuaBinder mountThumbnails(
      moho::SCR_UserLuaInitSet(),
      "FafLibrary_MountThumbnails",
      &Binding<&MountThumbnailsBody>,
      nullptr,
      "<global>",
      "bool FafLibrary_MountThumbnails() - makes the pictures downloaded since the last call readable."
    );
    static moho::CScrLuaBinder job(
      moho::SCR_UserLuaInitSet(),
      "FafLibrary_Job",
      &Binding<&JobBody>,
      nullptr,
      "<global>",
      "table FafLibrary_Job(id) - a search's or download's state, and its answer once done (then forgotten)."
    );
    static moho::CScrLuaBinder stopJob(
      moho::SCR_UserLuaInitSet(),
      "FafLibrary_StopJob",
      &Binding<&StopJobBody>,
      nullptr,
      "<global>",
      "FafLibrary_StopJob(id: number) - ends a download or a generated map's making that nobody wants any more."
    );
    static moho::CScrLuaBinder downloads(
      moho::SCR_UserLuaInitSet(),
      "FafLibrary_Downloads",
      &Binding<&DownloadsBody>,
      nullptr,
      "<global>",
      "table FafLibrary_Downloads() - the map, mod and replay downloads under way: {kind, name, received, total, "
      "waiting, retryIn}."
    );
  }

  struct LibraryLuaFuncDefBootstrap
  {
    LibraryLuaFuncDefBootstrap()
    {
      RegisterLibraryBindings();
    }
  };

  LibraryLuaFuncDefBootstrap gLibraryLuaFuncDefBootstrap;
} // namespace

void moho::LIBRARY_Shutdown()
{
  std::map<int, std::shared_ptr<Job>> jobs;
  {
    std::lock_guard<std::mutex> guard(gJobsLock);
    jobs.swap(gJobs);
  }
  // A search ends with its answer, a download at its next piece or its wait for the network: its part stays for the
  // next start. All of them stop at once, then each is waited for. Those started afterwards (a switch to another server
  // shuts the library down too) go on as usual.
  for (auto& [id, job] : jobs) {
    job->stop = true;
  }
  for (auto& [id, job] : jobs) {
    if (job->thread.joinable()) {
      job->thread.join();
    }
  }
}

bool moho::LIBRARY_Downloading()
{
  std::lock_guard<std::mutex> guard(gJobsLock);
  return std::ranges::any_of(gJobs, [](const auto& entry) {
    return IsDownloadUnderWay(*entry.second);
  });
}

std::expected<std::string, std::string> moho::LIBRARY_PlayableReplay(
  const std::string& file
)
{
  const std::filesystem::path path = moho::PathFromUtf8(file);
  if (Lower(moho::PathToUtf8(path.extension())) != ".fafreplay") {
    return moho::PathToUtf8(path);
  }
  std::error_code error;
  const auto size = std::filesystem::file_size(path, error);
  if (error || size > 512u * 1024u * 1024u) {
    return std::unexpected("can't read " + moho::PathToUtf8(path.filename()));
  }
  const auto decoded = scfa::online::DecodeFafReplay(ReadFile(path, static_cast<std::size_t>(size)));
  if (!decoded) {
    return std::unexpected(decoded.error());
  }
  const std::filesystem::path play =
    DownloadsFolder() / "play" / moho::PathFromUtf8(moho::PathToUtf8(path.stem()) + ".SCFAReplay");
  if (const auto written = WriteWhole(play, decoded->stream); !written) {
    return std::unexpected(written.error());
  }
  LogLine("ready to play " + moho::PathToUtf8(path.filename()) + " as " + moho::PathToUtf8(play));
  return moho::PathToUtf8(play);
}

void moho::LIBRARY_BringBackVault()
{
  if (!ClientVaultFolder().empty()) {
    return;
  }
  const std::filesystem::path vault = VaultFolder();
  std::vector<std::pair<std::filesystem::path, std::string>> folders;
  for (const std::filesystem::path& folder : fetched::BringBack(vault)) {
    const std::string kind = moho::PathToUtf8(folder.parent_path().filename());
    folders.emplace_back(folder, "/" + kind + "/" + moho::PathToUtf8(folder.filename()));
  }
  if (!folders.empty()) {
    (void)DISK_MountDirectoriesNow(folders);
    LogLine(
      "moved " + std::to_string(folders.size()) + " map(s) and mod(s) of an earlier version to " +
      moho::PathToUtf8(vault)
    );
  }
}

void moho::LIBRARY_BringBackSaves()
{
  const std::filesystem::path documents = moho::NativeFolder(moho::USER_GetAppDocDir().c_str());
  if (documents.empty()) {
    return;
  }
  // The original game reads its own folder still, and it runs on Windows only.
  const std::size_t files = fetched::BringSaves(documents, SCFA_PLATFORM_WINDOWS != 0);
  if (files != 0) {
    LogLine("brought " + std::to_string(files) + " replay(s) and saved game(s) to " + moho::PathToUtf8(documents));
  }
}

void moho::LIBRARY_MountFetchedMaps()
{
  const fetched::Folders maps = MapFolders();
  if (maps.cache == maps.own) {
    return; // FAF's init file mounts them with the vault's
  }
  std::vector<std::pair<std::filesystem::path, std::string>> folders;
  std::error_code error;
  for (const auto& entry : std::filesystem::directory_iterator(maps.cache, error)) {
    const std::string name = moho::PathToUtf8(entry.path().filename());
    // Not a download's or a generation's work folder, nor a map the system took a file of: the launcher fetches or
    // makes that one again.
    const bool whole = mapgen::ParseGeneratedMapName(name)
      ? mapgen::HasGeneratedMap(maps.cache, name)
      : entry.path().extension() != ".part" && fetched::Whole(entry.path());
    if (whole && fetched::Find(maps, name) == entry.path()) {
      folders.emplace_back(entry.path(), "/maps/" + name);
    }
  }
  if (!folders.empty() && DISK_MountDirectoriesNow(folders)) {
    LogLine("mounted " + std::to_string(folders.size()) + " map(s) from " + moho::PathToUtf8(maps.cache));
  }
}

std::filesystem::path moho::LIBRARY_MapsFolder()
{
  return MapsFolder();
}

bool moho::LIBRARY_HasMap(
  const std::string& folder
)
{
  // FAF's client asks by folder name (MapService.isInstalled); here the game's file system says whether that folder
  // holds a map: a vault map, an official one, or one made by the map generator, wherever it is mounted from.
  if (!SafeFolderName(folder)) {
    return false;
  }
  moho::FWaitHandleSet* const files = moho::FILE_GetWaitHandleSet();
  if (files == nullptr || files->mHandle == nullptr) {
    return false;
  }
  if (mapgen::ParseGeneratedMapName(folder)) {
    const std::string base = "/maps/" + Lower(folder) + "/" + Lower(folder);
    for (const char* suffix : mapgen::kMapFiles) {
      SDiskFileInfo info{};
      if (!FILE_GetFileInfo((base + suffix).c_str(), &info, false) || info.mFileSize == 0) {
        return false;
      }
    }
    return true;
  }
  fa::vector<fa::string> scenarios;
  // As DiskFindFiles asks it (FileWaitHandleSet.cpp), and on the main thread as it is.
  files->mHandle->EnumerateFiles(("/maps/" + Lower(folder)).c_str(), "*_scenario.lua", true, &scenarios);
  return !scenarios.empty();
}

std::expected<int, std::string> moho::LIBRARY_FetchMap(
  const std::string& folder
)
{
  if (!SafeFolderName(folder)) {
    return std::unexpected("the map's name " + folder + " can't be a folder");
  }
  // As FAF's client (MapService.downloadAndInstallMap): a generated map is made again from its name, any other comes
  // from the content server by its folder name.
  if (Lower(folder).rfind("neroxis_map_generator_", 0) == 0) {
    LogLine("the match's map " + folder + " isn't here; making it with FAF's map generator");
    return StartMapGeneration(folder);
  }
  const std::string url = ContentMapUrl(folder, "", ".zip");
  if (url.empty()) {
    return std::unexpected("the map " + folder + " has no address on FAF's content server");
  }
  LogLine("the match's map " + folder + " isn't here; downloading " + url);
  return StartMapInstall(url, folder, true);
}

std::expected<int, std::string> moho::LIBRARY_FetchFromHost(
  const LanFetch& fetch
)
{
  if (!scfa::online::OnLocalNetwork(fetch.address)) {
    return std::unexpected("the host isn't on this network");
  }
  const scfa::online::LanWanted& wanted = fetch.wanted;
  if (wanted.kind == scfa::online::LanKind::Map ? !SafeFolderName(wanted.name) : wanted.name.empty()) {
    return std::unexpected("no name to ask the host for");
  }
  if (wanted.most == 0) {
    return std::unexpected("the host didn't say how large it is, or it is too large");
  }
  LogLine("getting " + fetch.file + " (" + wanted.title + ") from the host's computer");
  return StartLanFetch(fetch);
}

std::expected<moho::LanArchive, std::string> moho::LIBRARY_PackForLan(
  const std::filesystem::path& folder,
  const scfa::online::LanKind kind,
  const std::filesystem::path& archive,
  const std::atomic<bool>& stop
)
{
  const auto entries = FolderEntries(folder, true, &stop);
  if (!entries) {
    return std::unexpected(entries.error());
  }
  // As the other side will look at it, so that a refusal is known before anybody is asked.
  const auto root = scfa::online::CheckLanFiles(*entries, kind, moho::PathToUtf8(folder.filename()));
  if (!root) {
    return std::unexpected(root.error());
  }
  LanArchive packed;
  for (const ZipEntry& entry : *entries) {
    packed.unpacked += entry.data.size();
    if (kind == scfa::online::LanKind::Mod && Lower(entry.name) == Lower(*root) + "/mod_info.lua") {
      const auto info = ReadLanModInfo(entry.data);
      if (!info) {
        return std::unexpected(info.error());
      }
      packed.name = info->name;
    }
  }
  const auto zip = scfa::online::WriteZip(*entries, &stop);
  if (!zip) {
    return std::unexpected(zip.error());
  }
  if (const auto written = WriteWhole(archive, *zip); !written) {
    return std::unexpected(written.error());
  }
  packed.packed = zip->size();
  return packed;
}

moho::LibraryJobState moho::LIBRARY_PollJob(
  const int id
)
{
  LibraryJobState state;
  std::shared_ptr<Job> job;
  {
    std::lock_guard<std::mutex> guard(gJobsLock);
    const auto found = gJobs.find(id);
    if (found == gJobs.end()) {
      state.failed = true;
      state.message = "the download is no longer known (the game's downloads were stopped)";
      return state;
    }
    job = found->second;
  }
  state.received = job->received.load();
  state.total = job->total.load();
  if (!job->done.load()) {
    std::lock_guard<std::mutex> guard(job->lock);
    state.waiting = job->waitWhy;
    state.step = job->step;
    return state;
  }
  if (job->thread.joinable()) {
    job->thread.join();
  }
  LuaPlus::LuaState* const lua = moho::USER_GetLuaState();
  MountFinishedJob(*job, lua != nullptr ? lua->m_state : nullptr);
  {
    std::lock_guard<std::mutex> guard(job->lock);
    state.done = true;
    state.failed = job->failed;
    state.message = job->message;
  }
  std::lock_guard<std::mutex> guard(gJobsLock);
  gJobs.erase(id);
  return state;
}

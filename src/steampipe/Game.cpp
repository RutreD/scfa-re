// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (issue #1355): see Game.h.

#include "steampipe/Game.h"

#include <algorithm>
#include <chrono>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <system_error>
#include <thread>
#include <tuple>

#include "platform/Http.h"
#include "platform/PlatformDefines.h"
#include "update/Utf8Path.h"

#if SCFA_PLATFORM_POSIX
#include <sys/stat.h>
#endif

namespace scfa::steam
{
  namespace
  {
    constexpr int kIdleTimeoutMs = 20000;
    constexpr std::size_t kMostManifestSent = 64U << 20;

    std::string LowerAscii(
      std::string text
    )
    {
      std::ranges::transform(text, text.begin(), [](const char c) {
        return c >= 'A' && c <= 'Z' ? static_cast<char>(c + ('a' - 'A')) : c;
      });
      return text;
    }

    bool Stopped(
      const std::atomic<bool>* const stop
    )
    {
      return stop != nullptr && stop->load();
    }

    /**
     * The room a file takes on the disk. Windows gives a file all of it with its size, the others only what was
     * written.
     */
    std::uint64_t RoomTaken(
      const std::filesystem::path& path
    )
    {
#if SCFA_PLATFORM_POSIX
      struct stat about{};
      return ::stat(path.c_str(), &about) == 0 ? static_cast<std::uint64_t>(about.st_blocks) * 512U : 0U;
#else
      std::error_code missing;
      const std::uintmax_t size = std::filesystem::file_size(path, missing);
      return missing ? 0U : size;
#endif
    }

    Failure StoppedFailure()
    {
      return {Problem::kStopped, "stopped"};
    }

    /**
     * One answer of a content server; its HTTP status in `status`, 0 without one.
     */
    std::expected<std::string, std::string> Get(
      platform::http::Stream& stream,
      const std::string& url,
      const std::size_t most,
      long& status
    )
    {
      platform::http::Call call;
      call.url = url;
      call.idleTimeoutMs = kIdleTimeoutMs;
      call.followRedirects = false;
      call.keepConnection = true;
      status = 0;
      const auto opened = stream.Open(call);
      if (!opened) {
        return std::unexpected(opened.error());
      }
      status = *opened;
      if (status != 200) {
        return std::unexpected("HTTP status " + std::to_string(status));
      }
      std::string body;
      for (;;) {
        auto more = stream.Read();
        if (!more) {
          return std::unexpected(more.error());
        }
        if (more->empty()) {
          return body;
        }
        body += *more;
        if (body.size() > most) {
          return std::unexpected(std::string("more came than was asked for"));
        }
      }
    }

    std::expected<Manifest, Failure> GetManifest(
      const std::vector<std::string>& servers,
      const Depot& depot,
      const std::uint64_t code,
      const DepotKey& key,
      const std::atomic<bool>* const stop
    )
    {
      const std::string path = "/depot/" + std::to_string(depot.id) + "/manifest/" + std::to_string(depot.manifest) +
        "/5/" + std::to_string(code);
      std::string why;
      constexpr std::size_t kTries = 6;
      for (std::size_t i = 0; i < kTries; ++i) {
        if (Stopped(stop)) {
          return std::unexpected(StoppedFailure());
        }
        platform::http::Stream stream;
        long status = 0;
        const auto sent = Get(stream, servers[i % servers.size()] + path, kMostManifestSent, status);
        if (!sent) {
          why = sent.error();
          continue;
        }
        auto manifest = ReadManifest(*sent, key);
        if (!manifest) {
          why = manifest.error();
          continue;
        }
        if (manifest->depot != depot.id || manifest->id != depot.manifest) {
          why = "another depot's file list came";
          continue;
        }
        return std::move(*manifest);
      }
      return std::unexpected(
        Failure{Problem::kNetwork, "the file list of depot " + std::to_string(depot.id) + ": " + why}
      );
    }

    /**
     * A file being written, open from its first new part to its last unless too many are.
     */
    class Target
    {
    public:
      /**
       * How many stay open between two parts: a program may have only 512 on Windows, and often 1024 on Linux.
       */
      static constexpr int kMostOpen = 100;

      void Prepare(
        std::filesystem::path path,
        const std::size_t parts
      )
      {
        mPath = std::move(path);
        mLeft = parts;
      }

      [[nodiscard]] bool Write(
        const std::uint64_t offset,
        const std::string& bytes,
        std::atomic<int>& open ///< how many targets are
      )
      {
        std::lock_guard<std::mutex> lock(mLock);
        if (!mFile.is_open()) {
          mFile.clear();
          mFile.open(mPath, std::ios::binary | std::ios::in | std::ios::out);
          ++open;
        }
        mFile.seekp(static_cast<std::streamoff>(offset));
        mFile.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        bool good = mFile.good();
        if (--mLeft == 0 || open.load() > kMostOpen) {
          mFile.close(); // a full disk may refuse just the last bytes, which leave the buffer only here
          good = good && !mFile.fail();
          --open;
        }
        return good;
      }

    private:
      std::mutex mLock;
      std::filesystem::path mPath;
      std::fstream mFile;
      std::size_t mLeft = 0;
    };

    struct Place
    {
      std::size_t file = 0;
      std::uint64_t offset = 0;
    };

    /**
     * A part to download, and every place in the game's files that holds its bytes.
     */
    struct Part
    {
      std::size_t depot = 0;
      ManifestChunk chunk;
      std::vector<Place> places;
    };

    class Download
    {
    public:
      Download(
        const Plan& plan,
        const std::filesystem::path& folder,
        const Watch& watch
      )
        : mPlan(plan)
        , mFolder(folder)
        , mWatch(watch)
        , mTargets(plan.files.size())
        , mMissing(plan.files.size())
        , mFaults(plan.servers.size())
        , mStreams(std::max(1U, watch.connections))
      {}

      [[nodiscard]] std::expected<void, Failure> Run()
      {
        if (mPlan.servers.empty()) {
          return std::unexpected(Failure{Problem::kNetwork, "no content servers"});
        }
        if (auto made = MakeFolders(); !made) {
          return made;
        }
        mChecking = true;
        if (
          auto checked = OnWorkers(
            mPlan.files.size(),
            [this](const std::size_t i, unsigned) {
          CheckFile(i);
        }
          );
          !checked
        ) {
          return checked;
        }
        mChecking = false;
        if (auto room = CheckRoom(); !room) {
          return room;
        }
        Report();
        if (Ending()) {
          return std::unexpected(StoppedFailure());
        }
        for (std::size_t i = 0; i < mPlan.files.size() && !Ending(); ++i) {
          MakeFile(i);
        }
        CollectParts();
        return OnWorkers(mParts.size(), [this](const std::size_t i, const unsigned worker) {
          GetPart(mParts[i], worker);
        });
      }

    private:
      [[nodiscard]] std::filesystem::path PathOf(
        const std::size_t file
      ) const
      {
        return mFolder / moho::PathFromUtf8(mPlan.files[file].file.path);
      }

      /**
       * The game's folders, and what the files in them take of the disk.
       */
      [[nodiscard]] std::expected<void, Failure> MakeFolders()
      {
        std::error_code error;
        std::filesystem::create_directories(mFolder, error);
        for (std::size_t i = 0; i < mPlan.files.size() && !error; ++i) {
          const std::filesystem::path path = PathOf(i);
          std::filesystem::create_directories(path.parent_path(), error);
          mTaken += std::min(RoomTaken(path), mPlan.files[i].file.size);
        }
        if (error) {
          return std::unexpected(Failure{Problem::kDisk, moho::PathToUtf8(mFolder) + ": " + error.message()});
        }
        return {};
      }

      /**
       * Whether the disk has room for what isn't there yet.
       */
      [[nodiscard]] std::expected<void, Failure> CheckRoom() const
      {
        std::error_code error;
        const std::filesystem::space_info space = std::filesystem::space(mFolder, error);
        // Room set aside for a part that is missing counts as there, and so does a right part that a disk which packs
        // its files keeps in less room.
        const std::uint64_t needed = mPlan.size - std::max(mTaken, mDone.load());
        if (!error && needed > 0 && space.available < needed + mWatch.keepFree) {
          const std::uint64_t short_ = needed + mWatch.keepFree - space.available;
          return std::unexpected(
            Failure{
              Problem::kNoRoom,
              moho::PathToUtf8(mFolder) + ": " + std::to_string((short_ >> 20) + 1) + " MB more are needed on the disk"
            }
          );
        }
        return {};
      }

      /**
       * Finds the parts of a file that are missing or wrong.
       */
      void CheckFile(
        const std::size_t index
      )
      {
        const ManifestFile& file = mPlan.files[index].file;
        const std::filesystem::path path = PathOf(index);
        std::error_code error;
        const std::uintmax_t size = std::filesystem::file_size(path, error);
        const std::uint64_t had = error ? 0 : size;
        std::vector<ManifestChunk>& missing = mMissing[index];
        {
          std::ifstream in(path, std::ios::binary);
          std::string bytes;
          for (const ManifestChunk& chunk : file.chunks) {
            if (Ending()) {
              return;
            }
            bool right = false;
            if (chunk.offset + chunk.size <= had) {
              bytes.resize(chunk.size);
              in.clear();
              in.seekg(static_cast<std::streamoff>(chunk.offset));
              in.read(bytes.data(), static_cast<std::streamsize>(bytes.size()));
              right = in.gcount() == static_cast<std::streamsize>(bytes.size()) && Sha1Of(bytes) == chunk.sha;
            }
            if (right) {
              mDone += chunk.size;
            } else {
              missing.push_back(chunk);
            }
          }
        }
        mTargets[index].Prepare(path, missing.size());
      }

      /**
       * Gives a file its size, a new one too.
       */
      void MakeFile(
        const std::size_t index
      )
      {
        const std::uint64_t size = mPlan.files[index].file.size;
        const std::filesystem::path path = PathOf(index);
        std::error_code error;
        if (std::filesystem::file_size(path, error) == size && !error) {
          return;
        }
        if (error) {
          std::ofstream(path, std::ios::binary | std::ios::app).close();
        }
        std::filesystem::resize_file(path, size, error);
        if (error) {
          FailDisk(path);
        }
      }

      /**
       * Parts with the same bytes come once, whichever files they are in.
       */
      void CollectParts()
      {
        std::map<std::tuple<std::size_t, Sha1, std::uint32_t>, std::size_t> known;
        for (std::size_t file = 0; file < mMissing.size(); ++file) {
          for (const ManifestChunk& chunk : mMissing[file]) {
            const std::size_t depot = mPlan.files[file].depot;
            const auto [at, isNew] = known.try_emplace({depot, chunk.sha, chunk.size}, mParts.size());
            if (isNew) {
              mParts.push_back({depot, chunk, {}});
            }
            mParts[at->second].places.push_back({file, chunk.offset});
          }
        }
      }

      void GetPart(
        const Part& part,
        const unsigned worker
      )
      {
        const PlannedDepot& depot = mPlan.depots[part.depot];
        const std::string path = "/depot/" + std::to_string(depot.id) + "/chunk/" + Hex(part.chunk.sha);
        std::string why;
        auto wait = mWatch.firstWait;
        for (int tried = 0; tried < mWatch.tries; ++tried) {
          if (tried > 0) {
            Sleep(wait);
            wait = std::min(wait * 2, mWatch.firstWait * 30);
          }
          if (Ending()) {
            return;
          }
          const std::size_t server = PickServer(worker);
          long status = 0;
          const auto sent = Get(mStreams[worker], mPlan.servers[server] + path, kMostChunk, status);
          if (!sent) {
            ++mFaults[server];
            why = mPlan.servers[server] + ": " + sent.error();
            continue;
          }
          const auto plain = OpenChunk(*sent, depot.key, part.chunk);
          if (!plain) {
            ++mFaults[server];
            why = mPlan.servers[server] + ": " + plain.error();
            continue;
          }
          for (const Place& place : part.places) {
            if (!mTargets[place.file].Write(place.offset, *plain, mOpen)) {
              FailDisk(PathOf(place.file));
              return;
            }
            mDone += part.chunk.size;
          }
          return;
        }
        Fail({Problem::kNetwork, why});
      }

      /**
       * The server with the fewest failures; among equals each worker has its own, so all are used.
       */
      [[nodiscard]] std::size_t PickServer(
        const unsigned worker
      ) const
      {
        const std::size_t first = worker % mFaults.size();
        std::size_t best = first;
        for (std::size_t i = 1; i < mFaults.size(); ++i) {
          const std::size_t at = (first + i) % mFaults.size();
          if (mFaults[at].load() < mFaults[best].load()) {
            best = at;
          }
        }
        return best;
      }

      /**
       * Runs `job` for each number below `count` on the workers; the first failure, or a stop, ends them all.
       */
      template <typename Job>
      [[nodiscard]] std::expected<void, Failure> OnWorkers(
        const std::size_t count,
        const Job& job
      )
      {
        std::atomic<std::size_t> next = 0;
        std::atomic<unsigned> running = 0;
        std::vector<std::thread> workers;
        const auto crew = static_cast<unsigned>(std::min<std::size_t>(mStreams.size(), count));
        running = crew;
        for (unsigned worker = 0; worker < crew; ++worker) {
          workers.emplace_back([&, worker] {
            for (std::size_t i = next++; i < count && !Ending(); i = next++) {
              job(i, worker);
            }
            --running;
          });
        }
        while (running.load() != 0) {
          Report();
          if (Ending()) {
            for (platform::http::Stream& stream : mStreams) {
              stream.Close(); // ends a wait for bytes
            }
          }
          std::this_thread::sleep_for(std::chrono::milliseconds(running.load() != 0 ? 100 : 0));
        }
        for (std::thread& worker : workers) {
          worker.join();
        }
        Report();
        std::lock_guard<std::mutex> lock(mLock);
        if (mFailure) {
          return std::unexpected(*mFailure);
        }
        if (Stopped(mWatch.stop)) {
          return std::unexpected(StoppedFailure());
        }
        return {};
      }

      [[nodiscard]] bool Ending() const
      {
        return mFailed.load() || Stopped(mWatch.stop);
      }

      void Report() const
      {
        if (mWatch.progress) {
          mWatch.progress({mDone.load(), mPlan.size, mChecking});
        }
      }

      void Sleep(
        const std::chrono::milliseconds time
      ) const
      {
        const auto until = std::chrono::steady_clock::now() + time;
        while (!Ending() && std::chrono::steady_clock::now() < until) {
          std::this_thread::sleep_for(std::min(time, std::chrono::milliseconds(100)));
        }
      }

      void Fail(
        Failure failure
      )
      {
        std::lock_guard<std::mutex> lock(mLock);
        if (!mFailure) {
          mFailure = std::move(failure);
        }
        mFailed = true;
      }

      void FailDisk(
        const std::filesystem::path& path
      )
      {
        std::error_code error;
        const std::filesystem::space_info space = std::filesystem::space(mFolder, error);
        const bool full = !error && space.available < kMostChunk;
        Fail({full ? Problem::kNoRoom : Problem::kDisk, "unwritable: " + moho::PathToUtf8(path)});
      }

      const Plan& mPlan;
      const std::filesystem::path& mFolder;
      const Watch& mWatch;
      std::vector<Target> mTargets;
      std::atomic<int> mOpen = 0; ///< of the targets
      std::vector<std::vector<ManifestChunk>> mMissing;
      std::vector<Part> mParts;
      std::vector<std::atomic<int>> mFaults; ///< each server's failures
      std::atomic<std::uint64_t> mDone = 0;
      std::uint64_t mTaken = 0; ///< of the disk, by the files as they were at the start
      bool mChecking = false;

      std::mutex mLock;
      std::optional<Failure> mFailure;
      std::atomic<bool> mFailed = false;
      std::vector<platform::http::Stream> mStreams; ///< each worker's own, whose connection it keeps
    };
  } // namespace

  void AddDepot(
    Plan& plan,
    const PlannedDepot& depot,
    Manifest manifest,
    const Choice& choice
  )
  {
    // Lowercase path -> its file, and lowercase folder -> how it is spelled.
    std::map<std::string, std::size_t> known;
    std::map<std::string, std::string> folders;
    const auto keepFolders = [&folders](const std::string& path) {
      for (std::size_t at = path.find('/'); at != std::string::npos; at = path.find('/', at + 1)) {
        folders.try_emplace(LowerAscii(path.substr(0, at)), path.substr(0, at));
      }
    };
    for (std::size_t i = 0; i < plan.files.size(); ++i) {
      known.emplace(LowerAscii(plan.files[i].file.path), i);
      keepFolders(plan.files[i].file.path);
    }
    const std::size_t index = plan.depots.size();
    plan.depots.push_back(depot);
    for (ManifestFile& file : manifest.files) {
      const std::size_t slash = file.path.find('/');
      const std::string top = LowerAscii(file.path.substr(0, slash));
      if (
        !file.plain ||
        (!choice.folders.empty() &&
         (slash == std::string::npos || std::ranges::find(choice.folders, top) == choice.folders.end()))
      ) {
        continue;
      }
      if (slash != std::string::npos) {
        // The top folders are what the game and FAF's init file ask for, in lowercase.
        file.path.replace(0, slash, top);
        // From the deepest folder up: the first one known gives the spelling of all above it.
        for (std::size_t at = file.path.rfind('/'); at != std::string::npos; at = file.path.rfind('/', at - 1)) {
          if (const auto same = folders.find(LowerAscii(file.path.substr(0, at))); same != folders.end()) {
            file.path.replace(0, at, same->second);
            break;
          }
        }
      }
      keepFolders(file.path);
      const auto [at, isNew] = known.try_emplace(LowerAscii(file.path), plan.files.size());
      if (isNew) {
        plan.size += file.size;
        plan.files.push_back({std::move(file), index});
      } else {
        PlannedFile& old = plan.files[at->second];
        plan.size += file.size - old.file.size;
        file.path = old.file.path;
        old = {std::move(file), index};
      }
    }
  }

  std::expected<Plan, Failure> PlanGame(
    Session& session,
    const std::uint32_t app,
    const Choice& choice,
    const std::atomic<bool>* const stop
  )
  {
    auto depots = session.Depots(app);
    if (!depots) {
      return std::unexpected(depots.error());
    }
    // The game's own depots first, then English, then the player's language over both.
    std::erase_if(*depots, [&choice](const Depot& depot) {
      return !depot.language.empty() && depot.language != "english" && depot.language != choice.language;
    });
    std::ranges::stable_sort(*depots, {}, [](const Depot& depot) {
      return depot.language.empty() ? 0 : depot.language == "english" ? 1 : 2;
    });
    if (depots->empty()) {
      return std::unexpected(Failure{Problem::kMalformed, "Steam lists no files for the game"});
    }
    Plan plan;
    auto servers = session.ContentServers(app);
    if (!servers) {
      return std::unexpected(servers.error());
    }
    plan.servers = std::move(*servers);
    for (const Depot& depot : *depots) {
      if (Stopped(stop)) {
        return std::unexpected(StoppedFailure());
      }
      const auto key = session.KeyOf(app, depot.id);
      if (!key) {
        return std::unexpected(key.error());
      }
      const auto code = session.ManifestCode(app, depot.id, depot.manifest);
      if (!code) {
        return std::unexpected(code.error());
      }
      auto manifest = GetManifest(plan.servers, depot, *code, *key, stop);
      if (!manifest) {
        return std::unexpected(manifest.error());
      }
      AddDepot(plan, {depot.id, *key}, std::move(*manifest), choice);
    }
    if (plan.files.empty()) {
      return std::unexpected(Failure{Problem::kMalformed, "Steam's file lists hold none of the game's folders"});
    }
    return plan;
  }

  std::expected<void, Failure> DownloadGame(
    const Plan& plan,
    const std::filesystem::path& folder,
    const Watch& watch
  )
  {
    return Download(plan, folder, watch).Run();
  }
} // namespace scfa::steam

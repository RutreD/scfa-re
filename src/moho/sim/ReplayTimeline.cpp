// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/sim/ReplayTimeline.h"

#include <algorithm>
#include <atomic>
#if !SCFA_PLATFORM_WINDOWS
#include <cerrno>
#include <csignal>
#include <cstring>
#include <string>
#include <vector>

#include <sys/resource.h>
#include <unistd.h>

#include "platform/posix/SystemPosix.h"
#endif
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include <Windows.h>
#include <zstd.h>
#include <zstd_errors.h>

#include <memory>
#include <ranges>
#include "platform/LoaderLift.h"
#include "platform/OpenFile.h"
#include "scfa/core/containers/ReadArchive.h"
#include "scfa/core/containers/WriteArchive.h"
#include "scfa/core/utils/SharedPtrUtils.h"
#include "scfa/core/utils/Global.h"
#include "scfa/core/utils/Logging.h"
#include "moho/console/CConCommand.h"
#include "moho/misc/CSaveGameRequestImpl.h"
#include "moho/misc/ISaveRequest.h"
#include "moho/misc/LaunchInfoBase.h"
#include "moho/misc/SessionStartup.h"
#include "moho/misc/StartupHelpers.h"
#include "moho/sim/CWldSession.h"
#include "moho/sim/ISTIDriver.h"
#include "moho/sim/ReplayKeyframePacing.h"
#include "moho/sim/Sim.h"
#include "moho/sim/SimArchiveMode.h"
#include "moho/sim/SimDriver.h"
#include "moho/sim/SimKeyframe.h"
#include "moho/sim/SimWorkerPool.h"
#include "moho/sim/STIMap.h"
#include "moho/sim/RRuleGameRules.h"
#include "moho/sim/WldSessionInfo.h"
#include "platform/ProgramFolder.h"
#if SCFA_PLATFORM_POSIX
#include "platform/posix/SystemPosix.h"
#endif
#include "platform/NumberText.h"
#if SCFA_PLATFORM_WINDOWS // system/threads-and-programs#another-program
#include "platform/windows/OwnedProcess.h"
#endif

namespace moho
{
  namespace
  {
    int replay_KeyframeEvery = 300;
    TConVar<int> gTConVar_replay_KeyframeEvery(
      "replay_KeyframeEvery",
      "Ticks of a replay between the keyframes the viewer keeps to move back to (300: 30 seconds of game time), more "
      "when saves get slow, and on Android when the replay plays faster than normal. 0: none, "
      "and moving back starts from the replay's beginning.",
      &replay_KeyframeEvery
    );

    int replay_KeyframeMaxMB = 2048;
    TConVar<int> gTConVar_replay_KeyframeMaxMB(
      "replay_KeyframeMaxMB",
      "Disk space a replay's keyframes may take, compressed, in replay_keyframes (docs/playing/REPLAY_VIEWER.md). Past "
      "it, "
      "every "
      "second "
      "one of the older half goes, oldest first.",
      &replay_KeyframeMaxMB
    );

    bool replay_PrepareKeyframes = true;
    TConVar<bool> gTConVar_replay_PrepareKeyframes(
      "replay_PrepareKeyframes",
      "A hidden copy of this exe, below normal priority, writes a replay's keyframes ahead of the viewer. Read when a "
      "replay opens; turning it off also stops one that is running.",
      &replay_PrepareKeyframes
    );

    bool replay_KeyframeQuietDisk = true;
    TConVar<bool> gTConVar_replay_KeyframeQuietDisk(
      "replay_KeyframeQuietDisk",
      "The hidden process stays below normal priority and compresses keyframes as it saves them; the viewer's are "
      "marked temporary, so they stay in the "
      "system's file cache until compressed; their file work runs on a background thread; and the viewer's sim doesn't "
      "stop to save while the hidden process runs. Read for the hidden process when a replay opens.",
      &replay_KeyframeQuietDisk
    );

    /**
     * Moves shorter than this say too little about the speed.
     */
    constexpr std::int32_t kMinTicksToMeasure = 50;
    /**
     * A longer way than this from a keyframe plays forward in view: holding it would take too much memory.
     */
    constexpr std::size_t kMaxHeldBeats = 3000;
    /**
     * Beats that can't come for this long mean the replay has ended before its target.
     */
    constexpr double kFastForwardStallSeconds = 10.0;
    /**
     * The first keyframe comes this early: loading it is quicker than starting the replay over, and thinning keeps it.
     */
    constexpr std::int32_t kFirstKeyframeTick = 20;
    /**
     * Keyframes this close are the same place as far as a move is concerned.
     */
    constexpr std::int32_t kKeyframeSameSpotTicks = 60;
    /**
     * However small the budget, these stay.
     */
    constexpr std::size_t kMinKeyframes = 4;

    using Clock = std::chrono::steady_clock;

    std::string sReplayPath;
    std::int32_t sTotalBeats = 0;

    struct SKeyframeFile
    {
      std::filesystem::path path;
      std::uint64_t bytes = 0;
    };
    std::map<std::int32_t, SKeyframeFile> sKeyframes;
    std::uint64_t sKeyframeBytes = 0;
    std::int32_t sLastKeyframeTick = 0;
    bool sKeyframePending = false;
    SReplayKeyframePacing sLastSave;

    std::int32_t sTargetTick = -1;
    std::int32_t sStartTick = 0;
    std::int32_t sHeldTick = -1; // of the new sim's last beat being held

    // What a move costs on this machine: first guesses, then what the last moves took.
    double sLoadSeconds = 5.0;
    double sTicksPerSecond = 100.0;
    Clock::time_point sRestartAsked{};
    Clock::time_point sRunStart{};
    std::int32_t sRunStartTick = 0;

    void NoteRunEnd(
      const std::int32_t tick
    )
    {
      const double seconds = std::chrono::duration<double>(Clock::now() - sRunStart).count();
      if (tick - sRunStartTick >= kMinTicksToMeasure && seconds > 0.0) {
        sTicksPerSecond = static_cast<double>(tick - sRunStartTick) / seconds;
      }
    }
    bool sFastForwarding = false;
    Clock::time_point sLastProgress{};
    std::int32_t sLastProgressTick = 0;

    bool sRestartWanted = false;
    bool sRestarting = false;
    std::shared_ptr<std::FILE> sRestoreFile;
    SSimKeyframeHeader sRestoreHeader{};
    /**
     * Keyframes hold the flattened rects only, so each new sim starts from the map as it loaded.
     */
    std::unique_ptr<STIMap> sStartMap;

    std::int32_t sDeferredTarget = -1;

    Clock::time_point sSeekAsked{};
    bool sSeekTimed = false;
    std::int32_t sSeekFrom = 0;

    void StartSeekClock(
      const std::int32_t from
    )
    {
      sSeekAsked = Clock::now();
      sSeekTimed = true;
      sSeekFrom = from;
    }

    void LogSeekArrival(
      const std::int32_t tick
    )
    {
      if (sSeekTimed) {
        sSeekTimed = false;
        scfa::Logf(
          "Replay timeline: from tick %d to %d in %.1f s",
          sSeekFrom,
          tick,
          std::chrono::duration<double>(Clock::now() - sSeekAsked).count()
        );
      }
    }

    /**
     * `replay_keyframes` next to the exe or its app bundle (platform::ProgramFolder), or in the temporary folder when
     * that can't be written.
     */
    [[nodiscard]] const std::filesystem::path& KeyframeRoot()
    {
      static const std::filesystem::path root = [] {
        std::error_code ignored;
#if SCFA_PLATFORM_WINDOWS // system/threads-and-programs#another-program
        wchar_t exePath[MAX_PATH] = {};
        (void)::GetModuleFileNameW(nullptr, exePath, MAX_PATH);
        const std::filesystem::path folder = std::filesystem::path(exePath).parent_path();
#else
        const std::filesystem::path folder =
          std::string(platform::ProgramFolder(platform::posix::ExecutablePath())); // none inside an installed Mac app
#endif
        if (!folder.empty()) {
          const std::filesystem::path beside = folder / "replay_keyframes";
          std::filesystem::create_directories(beside, ignored);
          const std::filesystem::path probe = beside / "probe.tmp";
          if (std::FILE* const file = platform::OpenFile(probe, "wb"); file != nullptr) {
            std::fclose(file);
            std::filesystem::remove(probe, ignored);
            return beside;
          }
        }
        return std::filesystem::temp_directory_path(ignored) / "scfa_replay_keyframes";
      }();
      return root;
    }

    /**
     * Each running game has its own folder, by process id.
     */
    [[nodiscard]] std::filesystem::path KeyframeDirectory()
    {
      std::error_code ignored;
      std::filesystem::path directory =
        KeyframeRoot() / std::to_string(static_cast<unsigned long>(::GetCurrentProcessId()));
      std::filesystem::create_directories(directory, ignored);
      return directory;
    }

    /**
     * What earlier games left: this one's last replay, and any game that didn't get to clean up.
     */
    void RemoveLeftoverKeyframes()
    {
      const unsigned long self = ::GetCurrentProcessId();
      std::error_code ignored;
      std::vector<std::filesystem::path> leftovers;
      for (const auto& entry : std::filesystem::directory_iterator(KeyframeRoot(), ignored)) {
        const unsigned long owner = platform::ReadUnsigned(DISK_PathText(entry.path().filename()).c_str());
        bool running = false;
        if (owner != 0u && owner != self) {
#if !SCFA_PLATFORM_WINDOWS // system/threads-and-programs#another-program
          // The Linux client (issue #255): signal 0 only checks the process exists.
          running = ::kill(static_cast<pid_t>(owner), 0) == 0 || errno == EPERM;
#else
          if (HANDLE process = ::OpenProcess(SYNCHRONIZE, FALSE, owner); process != nullptr) {
            running = ::WaitForSingleObject(process, 0) == WAIT_TIMEOUT;
            ::CloseHandle(process);
          }
#endif
        }
        if (!running) {
          leftovers.push_back(entry.path());
        }
      }
      for (const std::filesystem::path& leftover : leftovers) {
        std::filesystem::remove_all(leftover, ignored);
      }
    }

    void RemoveFile(
      const std::filesystem::path& path
    )
    {
      std::error_code ignored;
      std::filesystem::remove(path, ignored);
    }

    /**
     * Copies `input` through zstd into `output`. False on any failure, or when `stop` is set.
     */
    [[nodiscard]] bool CompressStream(
      std::FILE* const input,
      std::FILE* const output,
      const std::atomic<bool>& stop
    )
    {
      std::unique_ptr<ZSTD_CCtx, size_t (*)(ZSTD_CCtx*)> context(ZSTD_createCCtx(), &ZSTD_freeCCtx);
      if (!context) {
        return false;
      }
      (void)ZSTD_CCtx_setParameter(context.get(), ZSTD_c_compressionLevel, kSimKeyframeZstdLevel);
      std::vector<char> inBuffer(ZSTD_CStreamInSize());
      std::vector<char> outBuffer(ZSTD_CStreamOutSize());
      bool ended = false;
      while (!ended) {
        if (stop.load()) {
          return false;
        }
        const std::size_t readBytes = std::fread(inBuffer.data(), 1u, inBuffer.size(), input);
        const ZSTD_EndDirective mode = readBytes < inBuffer.size() ? ZSTD_e_end : ZSTD_e_continue;
        ZSTD_inBuffer in{inBuffer.data(), readBytes, 0u};
        bool finished = false;
        while (!finished) {
          ZSTD_outBuffer out{outBuffer.data(), outBuffer.size(), 0u};
          const std::size_t remaining = ZSTD_compressStream2(context.get(), &out, &in, mode);
          if (ZSTD_isError(remaining) || std::fwrite(outBuffer.data(), 1u, out.pos, output) != out.pos) {
            return false;
          }
          finished = mode == ZSTD_e_end ? remaining == 0u : in.pos == in.size;
        }
        ended = mode == ZSTD_e_end;
      }
      return std::ferror(input) == 0;
    }

    [[nodiscard]] bool DecompressStream(
      std::FILE* const input,
      std::FILE* const output
    )
    {
      std::unique_ptr<ZSTD_DCtx, size_t (*)(ZSTD_DCtx*)> context(ZSTD_createDCtx(), &ZSTD_freeDCtx);
      const char* const noMemory = "Replay timeline: not enough memory to unpack a keyframe"; // the file is good
      if (!context) {
        scfa::Warnf("%s", noMemory);
        return false;
      }
      std::vector<char> inBuffer(ZSTD_DStreamInSize());
      std::vector<char> outBuffer(ZSTD_DStreamOutSize());
      std::size_t readBytes = 0u;
      while ((readBytes = std::fread(inBuffer.data(), 1u, inBuffer.size(), input)) != 0u) {
        ZSTD_inBuffer in{inBuffer.data(), readBytes, 0u};
        while (in.pos < in.size) {
          ZSTD_outBuffer out{outBuffer.data(), outBuffer.size(), 0u};
          const std::size_t result = ZSTD_decompressStream(context.get(), &out, &in);
          if (ZSTD_getErrorCode(result) == ZSTD_error_memory_allocation) {
            scfa::Warnf("%s", noMemory);
          }
          if (ZSTD_isError(result) || std::fwrite(outBuffer.data(), 1u, out.pos, output) != out.pos) {
            return false;
          }
        }
      }
      return std::ferror(input) == 0;
    }

    /**
     * One background thread compresses finished keyframes, so nothing waits for it. Until its result
     * is taken, on the main thread, a keyframe stays the plain file it was saved as.
     */
    struct SCompressedKeyframe
    {
      std::int32_t tick = 0;
      std::filesystem::path plainPath;
      std::filesystem::path path;
      std::uint64_t bytes = 0;
      bool ok = false;
    };
    std::mutex sCompressLock;
    std::condition_variable sCompressWake;
    std::deque<std::pair<std::int32_t, std::filesystem::path>> sCompressQueue;
    std::vector<SCompressedKeyframe> sCompressDone;
    std::atomic<bool> sCompressStop{false};
    std::thread* sCompressThread = nullptr;
    platform::LoaderId sCompressLoader; // that thread, once it runs; under sCompressLock

    /**
     * A keyframe the hidden process finished, moved up by the background thread. An empty path: one here already.
     */
    struct SPreparedKeyframe
    {
      std::int32_t tick = 0;
      std::filesystem::path path;
      std::uint64_t bytes = 0;
      bool compressed = false;
    };
    std::deque<std::filesystem::path> sRemoveQueue;
    std::vector<SPreparedKeyframe> sPreparedFound;
    bool sPrepareScanning = false;
    std::filesystem::path sPrepareScanFrom;
    std::filesystem::path sPrepareScanTo;

    /**
     * The hidden process's moments file (headless/ReplayMoments.h): how far the background thread has read it, the
     * start of a line not yet complete, the lines read but not yet taken (under `sCompressLock`), and those taken.
     */
    std::uint64_t sMomentsRead = 0;
    std::string sMomentsPartial;
    std::vector<std::string> sMomentsFound;
    std::vector<std::string> sMomentLines;

    /**
     * On the background thread: the moments file's lines written since the last look.
     */
    void ScanPreparedMoments(
      const std::filesystem::path& from
    )
    {
      // The hidden process still writes it.
      std::FILE* const file = platform::OpenSharedFile(from / "moments.txt", "rb");
      if (file == nullptr) {
        return;
      }
      std::vector<std::string> lines;
      if (std::fseek(file, static_cast<long>(sMomentsRead), SEEK_SET) == 0) {
        char buffer[16384];
        for (std::size_t got = std::fread(buffer, 1u, sizeof(buffer), file); got != 0u;
             got = std::fread(buffer, 1u, sizeof(buffer), file)) {
          sMomentsRead += got;
          for (std::size_t i = 0; i < got; ++i) {
            if (buffer[i] == '\n') {
              if (!sMomentsPartial.empty() && sMomentsPartial.front() != '#') {
                lines.push_back(std::move(sMomentsPartial));
              }
              sMomentsPartial.clear();
            } else if (buffer[i] != '\r') {
              sMomentsPartial.push_back(buffer[i]);
            }
          }
        }
      }
      std::fclose(file);
      if (!lines.empty()) {
        const std::lock_guard<std::mutex> lock(sCompressLock);
        sMomentsFound.insert(
          sMomentsFound.end(), std::make_move_iterator(lines.begin()), std::make_move_iterator(lines.end())
        );
      }
    }

    void CompressOneKeyframe(
      const std::int32_t tick,
      const std::filesystem::path& plainPath
    )
    {
      SCompressedKeyframe done;
      done.tick = tick;
      done.plainPath = plainPath;
      done.path = plainPath;
      done.path += ".zst";
      std::filesystem::path partPath = done.path;
      partPath += ".part";
      if (std::FILE* const input = platform::OpenFile(plainPath, "rb"); input != nullptr) {
        if (std::FILE* const output = platform::OpenFile(partPath, "wb"); output != nullptr) {
          done.ok = CompressStream(input, output, sCompressStop);
          done.ok = std::fclose(output) == 0 && done.ok;
        }
        std::fclose(input);
      }
      std::error_code failed;
      if (done.ok) {
        done.bytes = std::filesystem::file_size(partPath, failed);
        std::filesystem::rename(partPath, done.path, failed);
        done.ok = !failed;
      }
      if (done.ok) {
        RemoveFile(plainPath);
      } else {
        RemoveFile(partPath);
      }
      const std::lock_guard<std::mutex> lock(sCompressLock);
      sCompressDone.push_back(std::move(done));
    }

    /**
     * On the background thread, once a second: what the hidden process has finished moves up to the keyframes.
     */
    void ScanPreparedKeyframes(
      const std::filesystem::path& from,
      const std::filesystem::path& to
    )
    {
      std::error_code ignored;
      std::vector<std::filesystem::path> finished;
      for (const auto& entry : std::filesystem::directory_iterator(from, ignored)) {
        if (entry.path().extension() == ".bin") {
          finished.push_back(entry.path());
        } else if (entry.path().extension() == ".zst") {
          // Compressed by the hidden process: keyframe_<tick>.bin.zst, its tick in its name.
          SPreparedKeyframe found;
          found.tick = platform::ReadInt(DISK_PathText(entry.path().filename()).c_str() + std::strlen("keyframe_"));
          const std::filesystem::path target = to / entry.path().filename();
          found.bytes = static_cast<std::uint64_t>(std::filesystem::file_size(entry.path(), ignored));
          std::error_code renameFailed;
          std::filesystem::rename(entry.path(), target, renameFailed);
          if (renameFailed) {
            continue; // tried again next time
          }
          found.path = target;
          found.compressed = true;
          const std::lock_guard<std::mutex> lock(sCompressLock);
          sPreparedFound.push_back(std::move(found));
        }
      }
      for (const std::filesystem::path& file : finished) {
        SSimKeyframeHeader header{};
        bool readable = false;
        if (std::FILE* const input = platform::OpenFile(file, "rb"); input != nullptr) {
          readable = SIM_ReadKeyframeHeader(input, header);
          std::fclose(input);
        }
        if (!readable) {
          std::filesystem::remove(file, ignored);
          continue;
        }
        SPreparedKeyframe found;
        found.tick = static_cast<std::int32_t>(header.tick);
        const std::filesystem::path target = to / ("keyframe_" + std::to_string(found.tick) + ".bin");
        if (std::filesystem::exists(target, ignored)) {
          std::filesystem::remove(file, ignored);
        } else {
          const std::uintmax_t size = std::filesystem::file_size(file, ignored);
          std::error_code renameFailed;
          std::filesystem::rename(file, target, renameFailed);
          if (renameFailed) {
            continue; // tried again next time
          }
          found.path = target;
          found.bytes = static_cast<std::uint64_t>(size);
        }
        const std::lock_guard<std::mutex> lock(sCompressLock);
        sPreparedFound.push_back(std::move(found));
      }
    }

    void CompressThreadMain()
    {
      scfa::SetThreadName(0xFFFFFFFFu, "Replay compress");
      // Lowered before it is published: a lift that came first would see an ordinary thread, do nothing, and leave the
      // viewer's end waiting for a thread that lowers itself afterwards.
      ::SetThreadPriority(::GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
      {
        const std::lock_guard<std::mutex> lock(sCompressLock);
        if (sCompressStop.load()) {
          return; // the end came first and lifts nobody
        }
        sCompressLoader = platform::LoaderId::Current();
      }
      Clock::time_point nextScan = Clock::now();
      std::unique_lock<std::mutex> lock(sCompressLock);
      while (!sCompressStop.load()) {
        if (!sRemoveQueue.empty()) {
          const std::filesystem::path path = std::move(sRemoveQueue.front());
          sRemoveQueue.pop_front();
          lock.unlock();
          RemoveFile(path);
          lock.lock();
          continue;
        }
        if (sPrepareScanning && Clock::now() >= nextScan) {
          nextScan = Clock::now() + std::chrono::seconds(1);
          const std::filesystem::path from = sPrepareScanFrom;
          const std::filesystem::path to = sPrepareScanTo;
          lock.unlock();
          ScanPreparedKeyframes(from, to);
          ScanPreparedMoments(from);
          lock.lock();
          continue;
        }
        if (!sCompressQueue.empty()) {
          const auto [tick, plainPath] = sCompressQueue.front();
          sCompressQueue.pop_front();
          lock.unlock();
          CompressOneKeyframe(tick, plainPath);
          lock.lock();
          continue;
        }
        if (sPrepareScanning) {
          sCompressWake.wait_until(lock, nextScan);
        } else {
          sCompressWake.wait(lock);
        }
      }
    }

    /**
     * With `sCompressLock` held. Without the thread its work waits in the queues, and the next file asks again.
     */
    void StartFileThread()
    {
      if (sCompressThread == nullptr) {
        sCompressStop.store(false);
        try {
          CSimWorkerPool::StartNeededThread(ENeededThread::ReplayFiles, [] {
            CheckWorkerStartLimit(0u);
            sCompressThread = new std::thread(&CompressThreadMain);
          });
        } catch (const std::system_error& error) {
          scfa::Warnf("Replay timeline: no thread for the keyframes' files now (%s)", error.what());
        }
      }
    }

    void QueueKeyframeCompression(
      const std::int32_t tick,
      const std::filesystem::path& plainPath
    )
    {
      const std::lock_guard<std::mutex> lock(sCompressLock);
      sCompressQueue.emplace_back(tick, plainPath);
      StartFileThread();
      sCompressWake.notify_one();
    }

    /**
     * A delete can wait for the disk, and the main thread must not.
     */
    void RemoveFileLater(
      const std::filesystem::path& path
    )
    {
      const std::lock_guard<std::mutex> lock(sCompressLock);
      sRemoveQueue.push_back(path);
      StartFileThread();
      sCompressWake.notify_one();
    }

    void StopKeyframeCompression()
    {
      platform::LoaderId loader;
      {
        const std::lock_guard<std::mutex> lock(sCompressLock);
        loader = std::exchange(sCompressLoader, {});
        sCompressStop.store(true);
        sCompressQueue.clear();
        sRemoveQueue.clear();
        sPreparedFound.clear();
        sCompressWake.notify_one();
      }
      if (sCompressThread != nullptr) {
        const platform::LoaderLift lift(loader);
        sCompressThread->join();
        delete sCompressThread;
        sCompressThread = nullptr;
      }
      sCompressDone.clear();
      sMomentsFound.clear();
      sMomentsRead = 0;
      sMomentsPartial.clear();
    }

    /**
     * The hidden process that writes keyframes ahead of the viewer. The job ends it with the game, however the
     * game ends. It plays the same recorded beats from the same start, so what it saves is what the viewer's sim
     * would have saved at that beat. It has to be this exe: a save holds factory numbers and code addresses that
     * only hold for the exe that wrote it, and from another one, decals made after the load lose their methods.
     * It has to keep client data: without it, entities have no position history and emitters no curves, and the
     * viewer's sim crashes on the first trail in view after the load.
     */
#if !SCFA_PLATFORM_WINDOWS // system/threads-and-programs#another-program
    // The Linux client (issue #255): the hidden process's id; PR_SET_PDEATHSIG ends it with the game.
    pid_t sPreparePid = 0;
#else
    platform::process::OwnedProcess sPrepareProcess;
#endif
    /**
     * Killed, and its end not yet heard of: a slow disk can hold up even that, so nobody waits for it. Later beats ask
     * for its end, and the next one starts after it. When the game ends first, the system takes it over.
     */
    bool sPrepareStopped = false;
    std::int32_t sPreparedTick = -1;
    bool sPrepareStartDue = false;

    [[nodiscard]] std::filesystem::path PrepareDirectory()
    {
      return KeyframeDirectory() / "prepared";
    }

    /**
     * Whether the hidden process runs and may go on; never waits for it. One that has ended is forgotten: its id is
     * free for a process started later, which must get no signal. Windows' handle holds the id until it is closed.
     */
    bool PreparationRuns()
    {
#if !SCFA_PLATFORM_WINDOWS // system/threads-and-programs#another-program
      if (sPreparePid <= 0) {
        return false;
      }
      const std::optional<platform::posix::End> end = platform::posix::EndOf(sPreparePid);
      if (!end) {
        return !sPrepareStopped;
      }
      sPreparePid = 0;
      const bool stopped = std::exchange(sPrepareStopped, false);
      if (!end->what.empty() && (!stopped || !end->began)) {
        scfa::Warnf("Replay timeline: no more keyframes are prepared ahead: %s", end->what.c_str());
      }
      return false;
#else
      if (sPrepareProcess.Process() == nullptr) {
        return false;
      }
      if (::WaitForSingleObject(sPrepareProcess.Process(), 0u) == WAIT_TIMEOUT) {
        return !sPrepareStopped;
      }
      sPrepareProcess = {};
      sPrepareStopped = false;
      return false;
#endif
    }

    void StopKeyframePreparation()
    {
      sPrepareStartDue = false;
      sPreparedTick = -1;
      {
        const std::lock_guard<std::mutex> lock(sCompressLock);
        sPrepareScanning = false;
      }
      if (PreparationRuns()) {
#if !SCFA_PLATFORM_WINDOWS // system/threads-and-programs#another-program
        (void)::kill(sPreparePid, SIGKILL);
#else
        sPrepareProcess.End(0u);
#endif
        sPrepareStopped = true;
      }
    }

    void StartKeyframePreparation()
    {
      if (PreparationRuns() || sPrepareStopped) {
        return; // the one of the last replay is not gone: still due at the next beat
      }
      sPrepareStartDue = false;
      if (!replay_PrepareKeyframes || replay_KeyframeEvery <= 0) {
        return;
      }
      // An app starts no program of its own there, and the client is a library in the app's process.
#if SCFA_PLATFORM_ANDROID // system/threads-and-programs#another-program
      scfa::Logf("Replay timeline: no keyframes prepared ahead: Android starts no hidden process");
      return;
#endif
      wchar_t exePath[MAX_PATH] = {};
      // The init file whose files are mounted now: the featured mod can have changed since the start.
      const std::filesystem::path init =
        CFG_GetArgPath("/init").empty() ? std::filesystem::path() : DISK_GetDataPathScriptFile();
      if (::GetModuleFileNameW(nullptr, exePath, MAX_PATH) == 0 || init.empty()) {
        scfa::Logf("Replay timeline: no keyframes prepared ahead: no /init to give the hidden process");
        return;
      }
      {
        const std::lock_guard<std::mutex> lock(sCompressLock);
        StartFileThread();
        if (sCompressThread == nullptr) {
          scfa::Logf("Replay timeline: no keyframes prepared ahead: no thread to take them in");
          return;
        }
      }
      const std::filesystem::path self(exePath);
      std::error_code ignored;
      const std::filesystem::path directory = PrepareDirectory();
      std::filesystem::remove_all(directory, ignored); // what a killed one still wrote after the last replay's end
      std::filesystem::create_directories(directory, ignored);

      char every[32];
      std::snprintf(every, sizeof(every), "%d", replay_KeyframeEvery);
      char first[16];
      std::snprintf(first, sizeof(first), "%d", kFirstKeyframeTick);
      // The hidden process takes two sim workers of its own (HeadlessMain.cpp); none where the player's game has none.
      const bool noWorkers = !CSimWorkerPool::ParallelEnabled();
#if SCFA_PLATFORM_WINDOWS // system/threads-and-programs#another-program
      // Wide, each part read as its own text: the replay's path may be the code page's while the others are UTF-8.
      const auto ascii = [](const char* const text) {
        return std::wstring(text, text + std::strlen(text));
      };
      std::wstring command = L"\"" + self.wstring() +
        L"\" /replaykeyframes --keep-client-data --label prepare --replay \"" +
        scfa::STR_PathTextToWide(sReplayPath.c_str()) + L"\" /init \"" + init.wstring() +
        L"\" /nobugreport /nosound /log \"" + (directory / "prepare.log").wstring() + L"\" --keyframe-every " +
        ascii(every) + L" --keyframe-first " + ascii(first) + L" --keyframe-dir \"" + directory.wstring() +
        L"\" --keyframe-prepare --any-mod-version --play-missing-fixes" +
        (replay_KeyframeQuietDisk ? L" --keyframe-quiet" : L"") + (noWorkers ? L" /simworkers 0" : L"");
#endif

#if !SCFA_PLATFORM_WINDOWS // system/threads-and-programs#another-program
      // The same arguments as the Windows command line, without a shell in between, so the death signal
      // reaches this exe itself. Lower priority, as BELOW_NORMAL_PRIORITY_CLASS.
      const std::string initText = DISK_PathText(init);
      const std::string logPath = (directory / "prepare.log").string();
      const std::string directoryText = directory.string();
      const std::string selfText = platform::posix::ExecutablePath();
      // The hidden process finds a relative /init beside its first argument (DISK_GetLaunchDir), and a relative replay
      // in the current folder, as this one did. The client in a Mac app bundle is started beside the bundle.
      std::string started(platform::ProgramFolder(selfText));
      started = started.empty() ? selfText : started + self.filename().string();
      std::vector<std::string> arguments = {
        started,
        "/replaykeyframes",
        "--keep-client-data",
        "--label",
        "prepare",
        "--replay",
        sReplayPath,
        "/init",
        initText,
        "/nobugreport",
        "/nosound",
        "/log",
        logPath,
        "--keyframe-every",
        every,
        "--keyframe-first",
        first,
        "--keyframe-dir",
        directoryText,
        "--keyframe-prepare",
        // The viewer shows the replay with the mods and the sim fixes it has, so its hidden process plays the same
        // ones.
        "--any-mod-version",
        "--play-missing-fixes"
      };
      if (replay_KeyframeQuietDisk) {
        arguments.emplace_back("--keyframe-quiet");
      }
      if (noWorkers) {
        arguments.emplace_back("/simworkers");
        arguments.emplace_back("0");
      }
      // The preparer ends when the game does (platform::posix::ExitWithParent, which the Windows
      // build's job object does there).
      arguments.emplace_back("--keyframe-parent");
      arguments.emplace_back(std::to_string(::getpid()));
      // No folder: it works in this program's current one, where a relative replay is.
      const std::expected<pid_t, std::string> child = platform::posix::StartBehind(selfText, arguments, "");
      if (!child) {
        scfa::Warnf("Replay timeline: no keyframes prepared ahead: %s", child.error().c_str());
        return;
      }
      sPreparePid = *child;
#else
      platform::process::SOwnedStart how;
      how.line = std::move(command);
      how.folder = self.parent_path().wstring();
      how.priority = BELOW_NORMAL_PRIORITY_CLASS;
      auto started = platform::process::OwnedProcess::Start(std::move(how));
      if (!started) {
        scfa::Warnf(
          "Replay timeline: no keyframes prepared ahead: can't start %s (%s)",
          DISK_PathText(self).c_str(),
          started.error().c_str()
        );
        return;
      }
      sPrepareProcess = std::move(*started);
#endif
      {
        const std::lock_guard<std::mutex> lock(sCompressLock);
        sPrepareScanFrom = directory;
        sPrepareScanTo = KeyframeDirectory();
        sPrepareScanning = true;
        sCompressWake.notify_one();
      }
      scfa::Logf("Replay timeline: preparing keyframes ahead with a hidden %s", DISK_PathText(self).c_str());
    }

    /**
     * Takes in what the background thread has moved up from the hidden process: compressed like our own.
     */
    [[nodiscard]] bool HaveKeyframeNear(
      const std::int32_t tick
    )
    {
      const auto next = sKeyframes.lower_bound(tick - kKeyframeSameSpotTicks);
      return next != sKeyframes.end() && next->first <= tick + kKeyframeSameSpotTicks;
    }

    void TakePreparedKeyframes()
    {
      std::vector<SPreparedKeyframe> found;
      std::vector<std::string> moments;
      {
        const std::lock_guard<std::mutex> lock(sCompressLock);
        found.swap(sPreparedFound);
        moments.swap(sMomentsFound);
      }
      sMomentLines.insert(
        sMomentLines.end(), std::make_move_iterator(moments.begin()), std::make_move_iterator(moments.end())
      );
      for (const SPreparedKeyframe& prepared : found) {
        const std::int32_t tick = prepared.tick;
        sPreparedTick = std::max(sPreparedTick, tick);
        if (prepared.path.empty()) {
          continue;
        }
        // The same file as one here, which the move up has replaced.
        if (const auto same = sKeyframes.find(tick); same != sKeyframes.end() && same->second.path == prepared.path) {
          continue;
        }
        // One the viewer saved as it passed here is as good, and a second only takes disk.
        if (HaveKeyframeNear(tick)) {
          RemoveFileLater(prepared.path);
          continue;
        }
        const std::filesystem::path& path = prepared.path;
        sKeyframeBytes += prepared.bytes;
        sKeyframes[tick] = SKeyframeFile{path, prepared.bytes};
        if (prepared.compressed) {
          continue;
        }
        QueueKeyframeCompression(tick, path);
      }
    }

    void ForgetKeyframes()
    {
      StopKeyframePreparation();
      StopKeyframeCompression();
      sKeyframes.clear();
      sMomentLines.clear();
      sKeyframeBytes = 0;
      sLastKeyframeTick = 0;
      sLastSave = {};
    }

    /**
     * Past the budget: every second one of the older half goes, oldest first, so the newest stay close together.
     */
    void TrimKeyframes()
    {
      const std::uint64_t cap = static_cast<std::uint64_t>(std::max(replay_KeyframeMaxMB, 1)) * 1024u * 1024u;
      if (sKeyframeBytes <= cap) {
        return;
      }
      while (sKeyframeBytes > cap && sKeyframes.size() > kMinKeyframes) {
        std::size_t olderHalf = sKeyframes.size() / 2u;
        bool keep = true;
        for (auto entry = sKeyframes.begin(); olderHalf != 0u && sKeyframeBytes > cap; --olderHalf) {
          if (keep) {
            ++entry;
          } else {
            sKeyframeBytes -= std::min(entry->second.bytes, sKeyframeBytes);
            RemoveFileLater(entry->second.path);
            entry = sKeyframes.erase(entry);
          }
          keep = !keep;
        }
      }
      scfa::Logf(
        "Replay timeline: keyframes thinned to the %d MB budget: %d kept, %.0f MB",
        replay_KeyframeMaxMB,
        static_cast<int>(sKeyframes.size()),
        static_cast<double>(sKeyframeBytes) / (1024.0 * 1024.0)
      );
    }

    /**
     * On the main thread: the keyframes the background thread has finished take their small files.
     */
    void TakeCompressedKeyframes()
    {
      std::vector<SCompressedKeyframe> done;
      {
        const std::lock_guard<std::mutex> lock(sCompressLock);
        done.swap(sCompressDone);
      }
      for (const SCompressedKeyframe& keyframe : done) {
        const auto entry = sKeyframes.find(keyframe.tick);
        if (!keyframe.ok) {
          continue; // it stays plain, or the budget has already removed it
        }
        if (entry == sKeyframes.end() || entry->second.path != keyframe.plainPath) {
          RemoveFileLater(keyframe.path);
          continue;
        }
        sKeyframeBytes = sKeyframeBytes - std::min(entry->second.bytes, sKeyframeBytes) + keyframe.bytes;
        scfa::Logf(
          "Replay timeline: keyframe of tick %d compressed from %.1f to %.1f MB, %.0f MB kept",
          keyframe.tick,
          static_cast<double>(entry->second.bytes) / (1024.0 * 1024.0),
          static_cast<double>(keyframe.bytes) / (1024.0 * 1024.0),
          static_cast<double>(sKeyframeBytes) / (1024.0 * 1024.0)
        );
        entry->second.path = keyframe.path;
        entry->second.bytes = keyframe.bytes;
      }
      // Each frame, as the budget can also have just been lowered: nothing new need arrive for it to count.
      TrimKeyframes();
    }

    /**
     * A keyframe ready to read from its start: the plain file, or its compressed one unpacked into a file that goes
     * when closed.
     */
    [[nodiscard]] std::FILE* OpenKeyframeFile(
      const std::filesystem::path& path
    )
    {
      if (path.extension() != ".zst") {
        return platform::OpenFile(path, "rb");
      }
      const auto start = Clock::now();
      static int sRestoreFileNumber = 0;
      const std::filesystem::path plainPath =
        KeyframeDirectory() / ("restoring_" + std::to_string(++sRestoreFileNumber) + ".bin");
      std::FILE* const input = platform::OpenFile(path, "rb");
      if (input == nullptr) {
        return nullptr;
      }
      std::FILE* const file = platform::OpenScratchFile(plainPath, replay_KeyframeQuietDisk);
      const bool ok = file != nullptr && DecompressStream(input, file) && std::fflush(file) == 0;
      std::fclose(input);
      if (!ok) {
        if (file != nullptr) {
          std::fclose(file);
        }
        return nullptr;
      }
      std::rewind(file);
      scfa::Logf(
        "Replay timeline: keyframe unpacked in %.2f s", std::chrono::duration<double>(Clock::now() - start).count()
      );
      return file;
    }

    /**
     * As `CKeyframeRequest` in headless: the sim's thread saves into it between beats.
     */
    class CTimelineKeyframeRequest final : public ISaveRequest
    {
    public:
      CTimelineKeyframeRequest(
        const Sim& sim,
        std::filesystem::path path
      )
        : mSim(sim)
        , mPath(std::move(path))
      {}

      scfa::WriteArchive* GetArchive() override
      {
        gSimExactSaveCount.fetch_add(1u);
        gSimExactArchive.store(true);
        std::FILE* const file = platform::OpenFile(mPath, "wb", replay_KeyframeQuietDisk);
        if (file == nullptr) {
          throw std::runtime_error("cannot write " + DISK_PathText(mPath));
        }
        mFile = std::shared_ptr<std::FILE>(file, SFileStarCloser{});
        SSimKeyframeHeader header{};
        SIM_CaptureKeyframeHeader(mSim, header);
        mTick = static_cast<std::int32_t>(header.tick);
        if (!SIM_WriteKeyframeHeader(file, header)) {
          throw std::runtime_error("cannot write " + DISK_PathText(mPath));
        }
        mArchive = scfa::CreateFastBinaryWriteArchive(mFile);
        return mArchive;
      }

      void Save(
        const SSaveGameDispatchData& data
      ) override
      {
        delete mArchive;
        mArchive = nullptr;
        mFile.reset();
        sKeyframePending = false;
        sLastSave = {mAsked, std::chrono::duration<double>(Clock::now() - mAsked).count()};
        if (data.useSuggestedName) {
          std::error_code ignored;
          const std::uintmax_t size = std::filesystem::file_size(mPath, ignored);
          sKeyframeBytes += ignored ? 0u : size;
          sKeyframes[mTick] = SKeyframeFile{mPath, ignored ? 0u : static_cast<std::uint64_t>(size)};
          scfa::Logf("Replay timeline: keyframe of tick %d saved in %.2f s", mTick, sLastSave.seconds);
          QueueKeyframeCompression(mTick, mPath);
        } else {
          scfa::Warnf("Replay timeline: a keyframe failed at tick %d: %s", mTick, data.saveName.c_str());
          RemoveFile(mPath);
        }
        delete this;
      }

    private:
      ~CTimelineKeyframeRequest()
      {
        delete mArchive;
      }

      const Sim& mSim;
      std::filesystem::path mPath;
      Clock::time_point mAsked = Clock::now();
      std::int32_t mTick = 0;
      std::shared_ptr<std::FILE> mFile;
      scfa::WriteArchive* mArchive = nullptr;
    };

    void StartFastForward(
      const CWldSession& session,
      const std::int32_t tick
    )
    {
      sTargetTick = tick;
      sStartTick = session.mGameTick;
      sFastForwarding = true;
      sRunStart = Clock::now();
      sRunStartTick = session.mGameTick;
      sLastProgress = Clock::now();
      sLastProgressTick = session.mGameTick;
      gReplayFastForward.store(true);
    }

    void EndSeek()
    {
      sFastForwarding = false;
      sTargetTick = -1;
      gReplayFastForward.store(false);
    }

    /**
     * Asks for a new sim at the newest keyframe at or before `tick`, or at the replay's start.
     */
    void RequestRestart(
      const std::int32_t tick
    )
    {
      sRestoreFile.reset();
      sRestoreHeader = SSimKeyframeHeader{};
      auto keyframe = sKeyframes.upper_bound(tick);
      while (keyframe != sKeyframes.begin()) {
        --keyframe;
        if (std::FILE* const file = OpenKeyframeFile(keyframe->second.path); file != nullptr) {
          std::shared_ptr<std::FILE> opened(file, SFileStarCloser{});
          SSimKeyframeHeader header{};
          if (SIM_ReadKeyframeHeader(file, header)) {
            sRestoreFile = opened;
            sRestoreHeader = header;
            break;
          }
        }
        scfa::Warnf("Replay timeline: can't read the keyframe of tick %d", keyframe->first);
      }
      sTargetTick = tick;
      sStartTick = 0;
      sHeldTick = -1;
      sRestartAsked = Clock::now();
      sFastForwarding = false;
      // The screen holds what it shows until the target: nothing old or in between is drawn.
      gReplayFastForward.store(true);
      sRestartWanted = true;
      sRestarting = true;
    }

    /**
     * What a move from `current` does: true to load a keyframe, false to play the ticks in between. Back always loads.
     * Forward loads when the ticks a keyframe saves would take longer to play than it takes to load.
     */
    bool SeekLoadsKeyframe(
      const std::int32_t current,
      const std::int32_t tick
    )
    {
      if (tick < current) {
        return true;
      }
      const auto next = sKeyframes.upper_bound(tick);
      if (next == sKeyframes.begin()) {
        return false;
      }
      const std::int32_t saved = std::prev(next)->first - current;
      return static_cast<double>(saved) > sLoadSeconds * sTicksPerSecond;
    }
  } // namespace

  fa::auto_ptr<SWldSessionInfo> REPLAY_SetupViewerSession(
    const char* const path,
    fa::string* const failureReason,
    std::unique_ptr<scfa::Stream> opened
  )
  {
    std::int32_t beats = 0;
    fa::auto_ptr<SWldSessionInfo> sessionInfo = opened
      ? VCR_SetupReplaySessionFromStream(std::move(opened), path, failureReason, nullptr, 0, &beats)
      : VCR_SetupReplaySession(path, failureReason, nullptr, 0, &beats);
    if (sessionInfo.get() == nullptr) {
      return sessionInfo;
    }

    sessionInfo->mReplayView = SReplayView{.path = path, .beats = beats};
    return sessionInfo;
  }

  std::int32_t REPLAY_TotalTicks()
  {
    return sTotalBeats;
  }

  const std::vector<std::string>& REPLAY_MomentLines()
  {
    return sMomentLines;
  }

  bool REPLAY_MomentsComing()
  {
    return PreparationRuns();
  }

  std::vector<std::int32_t> REPLAY_KeyframeTicks()
  {
    auto ticks = sKeyframes | std::views::keys | std::ranges::to<std::vector<std::int32_t>>();
    return ticks;
  }

  void REPLAY_SeekTo(
    CWldSession& session,
    std::int32_t tick
  )
  {
    if (!session.IsReplay || sReplayPath.empty()) {
      return;
    }
    tick = std::max(tick, 0);
    if (sTotalBeats > 0) {
      tick = std::min(tick, sTotalBeats);
    }

    // Further along the way a new sim is already going: only its target changes.
    if (sRestarting && sHeldTick >= 0 && tick >= sHeldTick) {
      sTargetTick = tick;
      sDeferredTarget = -1;
      return;
    }

    // The sim can't be replaced in the middle of a save, or while it is being replaced.
    if (sKeyframePending || sRestartWanted || sRestarting) {
      sDeferredTarget = tick;
      return;
    }

    const std::int32_t current = session.mGameTick;
    if (tick == current) {
      return;
    }
    StartSeekClock(current);
    if (SeekLoadsKeyframe(current, tick)) {
      RequestRestart(tick);
      return;
    }
    StartFastForward(session, tick);
  }

  EReplaySeekKind REPLAY_SeekKind(
    const CWldSession& session,
    const std::int32_t tick
  )
  {
    // While the sim is being replaced, the tick a new move would start from isn't known yet.
    if (!session.IsReplay || sReplayPath.empty() || sRestartWanted || sRestarting || tick == session.mGameTick) {
      return EReplaySeekKind::None;
    }
    return SeekLoadsKeyframe(session.mGameTick, tick) ? EReplaySeekKind::LoadKeyframe : EReplaySeekKind::PlayForward;
  }

  void REPLAY_CancelSeek()
  {
    sDeferredTarget = -1;
    if (!sRestartWanted && !sRestarting) {
      EndSeek();
    } else if (sHeldTick >= 0) {
      sTargetTick = sHeldTick; // stops where the new sim has got to
    }
  }

  bool REPLAY_IsSeeking()
  {
    return sFastForwarding || sRestartWanted || sRestarting || sDeferredTarget >= 0;
  }

  SReplaySeekProgress REPLAY_SeekProgress(
    const CWldSession& session
  )
  {
    SReplaySeekProgress progress{};
    progress.targetTick = sDeferredTarget >= 0 ? sDeferredTarget : sTargetTick;
    progress.currentTick = sHeldTick >= 0 ? sHeldTick : session.mGameTick;
    progress.restarting = sRestartWanted || (sRestarting && sHeldTick < 0);
    const std::int32_t span = sTargetTick - sStartTick;
    if ((sFastForwarding || sHeldTick >= 0) && span > 0) {
      progress.progress =
        std::clamp(static_cast<float>(progress.currentTick - sStartTick) / static_cast<float>(span), 0.0f, 1.0f);
    }
    return progress;
  }

  void REPLAY_MainFrame(
    ISTIDriver& driver,
    CWldSession& session
  )
  {
    if (!session.IsReplay || sReplayPath.empty()) {
      return;
    }

    // Once the game is showing, as the hidden process competes with the game's own load.
    if (sPrepareStartDue) {
      StartKeyframePreparation();
    }
    // Turned off while it runs: the CPU it uses comes back at once, and what it has written stays.
    if (PreparationRuns() && !replay_PrepareKeyframes) { // asked at each beat: one that did not start is heard of here
      TakePreparedKeyframes();
      StopKeyframePreparation();
    }
    TakePreparedKeyframes();
    TakeCompressedKeyframes();

    if (sDeferredTarget >= 0 && !sKeyframePending) {
      const std::int32_t tick = sDeferredTarget;
      sDeferredTarget = -1;
      REPLAY_SeekTo(session, tick);
      return;
    }

    if (replay_KeyframeEvery <= 0 || sKeyframePending || sRestarting) {
      return;
    }
    const std::int32_t tick = session.mGameTick;
    const std::int32_t spacing = sLastSave.MinimumTicks(replay_KeyframeEvery);
    if (tick < (sLastKeyframeTick == 0 ? kFirstKeyframeTick : sLastKeyframeTick + spacing)) {
      return;
    }
    // No hidden process there (StartKeyframePreparation): the viewer saves every keyframe itself.
#if SCFA_PLATFORM_ANDROID // system/threads-and-programs#another-program
    // At +10 the same ticks pass in a tenth of the time, and saving would stop the game far more than 5% of it. A move
    // back still finds a keyframe within kMaxHeldBeats.
    if (sLastSave.TooSoon(Clock::now(), tick - sLastKeyframeTick, kMaxHeldBeats)) {
      return;
    }
#endif
    sLastKeyframeTick = tick;
    // The hidden process is past here: this sim needn't stop to save.
    if (sPreparedTick >= tick) {
      return;
    }
    // Or will be: a save stops the sim, which shows.
    if (replay_KeyframeQuietDisk && PreparationRuns()) {
      return;
    }
    if (HaveKeyframeNear(tick)) {
      return;
    }

    const auto* const simDriver = dynamic_cast<CSimDriver*>(&driver);
    const Sim* const sim = simDriver != nullptr ? simDriver->GetSimForReplayCheck() : nullptr;
    if (sim == nullptr) {
      return;
    }
    sKeyframePending = true;
    const std::filesystem::path path = KeyframeDirectory() / ("keyframe_" + std::to_string(tick) + ".bin");
    driver.RequestSaveGame(new CTimelineKeyframeRequest(*sim, path));
  }

  std::int32_t REPLAY_FastForwardTarget()
  {
    return sFastForwarding ? sTargetTick : -1;
  }

  void REPLAY_AfterFastForwardFrame(
    const CWldSession& session,
    const std::int32_t beatsApplied
  )
  {
    if (!sFastForwarding) {
      return;
    }
    const Clock::time_point now = Clock::now();
    if (beatsApplied > 0 || session.mGameTick != sLastProgressTick) {
      sLastProgress = now;
      sLastProgressTick = session.mGameTick;
    }
    const bool stalled = std::chrono::duration<double>(now - sLastProgress).count() > kFastForwardStallSeconds;
    if (session.mGameTick >= sTargetTick || session.IsGameOver != 0 || stalled) {
      NoteRunEnd(session.mGameTick);
      LogSeekArrival(session.mGameTick);
      EndSeek();
    }
  }

  void REPLAY_StartNext(
    const SReplayView* const next
  )
  {
    ForgetKeyframes();
    RemoveLeftoverKeyframes();
    EndSeek();
    sReplayPath = next != nullptr ? next->path : std::string();
    sTotalBeats = next != nullptr ? next->beats : 0;
    sPrepareStartDue = next != nullptr;
    sRestartWanted = false;
    sRestarting = false;
    sHeldTick = -1;
    sDeferredTarget = -1;
    sRestoreFile.reset();
    sStartMap.reset();
    if (gRuleKeepScriptBlueprints != (next != nullptr)) { // the thread that loads the next rules may read it already
      gRuleKeepScriptBlueprints = next != nullptr;
    }
    gSimBeatOrigin.store(0); // a later session in this process starts from its own
    if (next != nullptr) {
      scfa::Logf("Replay timeline: keyframes go in %s", DISK_PathText(KeyframeRoot()).c_str());
    }
  }

  void REPLAY_NoteHeldTick(
    const std::int32_t tick
  )
  {
    if (sHeldTick < 0) {
      sStartTick = tick;
      sRunStart = Clock::now();
      sRunStartTick = tick;
      sLoadSeconds = std::chrono::duration<double>(sRunStart - sRestartAsked).count();
    }
    sHeldTick = tick;
    sLastProgress = Clock::now();
  }

  bool REPLAY_HoldIsDone(
    const std::size_t beatsHeld
  )
  {
    const bool stalled = std::chrono::duration<double>(Clock::now() - sLastProgress).count() > kFastForwardStallSeconds;
    return sHeldTick >= sTargetTick || beatsHeld >= kMaxHeldBeats || stalled;
  }

  void REPLAY_SimRestarted(
    const CWldSession& session
  )
  {
    NoteRunEnd(session.mGameTick);
    scfa::Logf(
      "Replay timeline: a keyframe loads in %.1f s, and ticks play at %.0f a second", sLoadSeconds, sTicksPerSecond
    );
    sRestarting = false;
    sHeldTick = -1;
    const std::int32_t tick = sTargetTick;
    sTargetTick = -1;
    if (tick > session.mGameTick) {
      StartFastForward(session, tick);
    } else {
      LogSeekArrival(session.mGameTick);
      gReplayFastForward.store(false);
    }
  }

  STIMap* REPLAY_CloneStartMap()
  {
    return new STIMap(sStartMap.get());
  }

  bool REPLAY_RestartWanted()
  {
    return sRestartWanted;
  }

  fa::auto_ptr<SWldSessionInfo> REPLAY_CreateRestartSession()
  {
    sRestartWanted = false;
    const int skipBeats = sRestoreFile.get() != nullptr ? static_cast<int>(sRestoreHeader.beat) - 1 : 0;
    fa::string failure;
    fa::auto_ptr<SWldSessionInfo> sessionInfo =
      VCR_SetupReplaySession(sReplayPath.c_str(), &failure, nullptr, skipBeats);
    if (sessionInfo.get() == nullptr) {
      scfa::Warnf("Replay timeline: can't restart the replay: %s", failure.c_str());
      sRestoreFile.reset();
      sRestarting = false;
      sTargetTick = -1;
      gReplayFastForward.store(false);
    }
    return sessionInfo;
  }

  void REPLAY_PrepareSession(
    SWldSessionInfo& sessionInfo
  )
  {
    // Not the viewer: a rejoining player's restore has just set the beat origin.
    if (sReplayPath.empty()) {
      return;
    }
    if (!sStartMap) {
      sStartMap.reset(new STIMap(sessionInfo.mLaunchInfo->mMap));
    }
    if (sRestoreFile.get() == nullptr) {
      gSimBeatOrigin.store(0); // an earlier session in this process may have been restored
      return;
    }

    LaunchInfoBase* const launchInfo = sessionInfo.mLaunchInfo.get();
    std::shared_ptr<LaunchInfoLoad> loadInfo(new LaunchInfoLoad());
    loadInfo->mGameRules = launchInfo->mGameRules;
    loadInfo->mMap = launchInfo->mMap;
    launchInfo->mMap = nullptr;
    loadInfo->mGameMods = launchInfo->mGameMods;
    loadInfo->mScenarioInfo = launchInfo->mScenarioInfo;
    loadInfo->mArmyLaunchInfo = launchInfo->mArmyLaunchInfo;
    loadInfo->mCommandSources = launchInfo->mCommandSources;
    loadInfo->mLanguage = launchInfo->mLanguage;
    loadInfo->mCheatsEnabled = launchInfo->mCheatsEnabled;
    loadInfo->mReadArchive = scfa::CreateBinaryReadArchive(sRestoreFile);
    sRestoreFile.reset();
    SIM_BeginKeyframeRestore(sRestoreHeader);
    sessionInfo.mLaunchInfo = std::static_pointer_cast<LaunchInfoBase>(loadInfo);
    scfa::Logf("Replay timeline: restoring the keyframe of beat %u", sRestoreHeader.beat);
  }
} // namespace moho

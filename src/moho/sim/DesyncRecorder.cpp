// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/sim/DesyncRecorder.h"

#include <algorithm>
#include <atomic>
#include <bit>
#include <climits>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <deque>
#include <filesystem>
#include <functional>
#include <map>
#include <mutex>
#include <set>
#include <thread>
#include <utility>
#include <vector>

#include "faf/EngineSwitchesGenerated.h"
#include "scfa/core/algorithms/MD5.h"
#include "scfa/core/diagnostics/BuildInfo.h"
#include "scfa/core/diagnostics/CrashReport.h"
#include "scfa/core/utils/Logging.h"
#include "moho/command/ICommandSink.h"
#include "moho/console/CConCommand.h"
#include "moho/misc/StartupHelpers.h"
#include "moho/misc/Stats.h"
#include "moho/sim/CArmyImpl.h"
#include "moho/sim/CSimArmyEconomyInfo.h"
#include "moho/sim/CrashUpload.h"
#include "moho/sim/DesyncDump.h"
#include "moho/sim/DesyncTelemetry.h"
#include "moho/sim/FafGameVersion.h"
#include "moho/sim/Sim.h"
#include "moho/sim/SimWorkerPool.h"
#include "platform/NumberText.h"
#include "platform/OpenFile.h"

namespace moho
{
  int sim_DesyncRecorder = 0;

  TConVar<int> gTConVar_sim_DesyncRecorder(
    "sim_DesyncRecorder",
    "Keep recent beats of sync-log text in memory and write a zip next to the game log when a "
    "checksum mismatches (next game). 0: never; 1: always; -1: live multiplayer games only. "
    "Costs sim time while on; same checksums either way.",
    &sim_DesyncRecorder
  );

  int sim_DesyncDump = -1;

  TConVar<int> gTConVar_sim_DesyncDump(
    "sim_DesyncDump",
    "Without sim_DesyncRecorder, keep the state each beat hashes for the recent beats in memory "
    "(copied, nothing formatted) and write a zip next to the game log on a desync (next game). "
    "-1: live multiplayer games only; 0: never; 1: always.",
    &sim_DesyncDump
  );

  int sim_DesyncRecorderMB = 32;

  TConVar<int> gTConVar_sim_DesyncRecorderMB(
    "sim_DesyncRecorderMB",
    "Memory cap in MB for the desync recorder's compressed beats; the oldest beats go first.",
    &sim_DesyncRecorderMB
  );

  int sim_DesyncTestNudgeBeat = -1;

  TConVar<int> gTConVar_sim_DesyncTestNudgeBeat(
    "sim_DesyncTestNudgeBeat",
    "Test only: at this beat this client alone raises its lowest-id unit's health by one float "
    "step, which desyncs the game. -1 does nothing.",
    &sim_DesyncTestNudgeBeat
  );

  int sim_DesyncDumpBeat = -1;

  TConVar<int> gTConVar_sim_DesyncDumpBeat(
    "sim_DesyncDumpBeat",
    "Write the desync recorder's dump at this beat, mismatch or not (next game), to rebuild the "
    "missing side of a desync from a replay. -1 waits for a mismatch.",
    &sim_DesyncDumpBeat
  );

  const Sim* CDesyncRecorder::sSim = nullptr;
  CDesyncRecorder* CDesyncRecorder::sInstance = nullptr;

  namespace
  {
    /**
     * The dump is taken on the mismatched beat + kDumpBeatsAfterMismatch, the same beat on every
     * client, so their state snapshots line up; and at least kBeatsAfterDesync beats after the
     * mismatch was seen, so the dump shows the difference spreading.
     */
    constexpr int kDumpBeatsAfterMismatch = 30;
    constexpr int kBeatsAfterDesync = 10;

    /**
     * The ring reaches back to the last agreed beat: one checksum period (50) before the
     * mismatched beat, up to 128 beats of report delay (`VerifyChecksum`'s window) and the 10
     * beats after it. Fewer would drop the oldest beats, the ones where the difference begins.
     */
    constexpr std::size_t kMaxBeats = 192u;

    /**
     * `VerifyChecksum` accepts a report up to 128 beats old; older checks are let go.
     */
    constexpr int kChecksumWindowBeats = 128;

    /**
     * A source silent for this many checksum periods no longer holds back "everyone agreed"
     * (a player who left, an observer that sends nothing).
     */
    constexpr int kQuietPeriods = 3;

    /**
     * Text waiting for the recorder thread beyond this is dropped, not queued without limit.
     */
    constexpr std::size_t kMaxPendingBytes = 64u * 1024u * 1024u;

    /**
     * Room a dump keeps under kDesyncDumpMaxBytes for beats.csv (under 18 KB for 193 beats), notes.txt
     * (kMaxNotesBytes) and the zip's end record.
     */
    constexpr std::size_t kDumpMarginBytes = 64u * 1024u;
    constexpr std::size_t kMaxNotesBytes = 32u * 1024u;

    struct SChecksumReport
    {
      int mSource = 0;
      scfa::MD5Digest mReported{};
    };

    struct SChecksumBeat
    {
      scfa::MD5Digest mOurs{};
      std::vector<SChecksumReport> mReports;
      bool mMismatch = false;
    };

    /**
     * The user side's facts and the published dump path; any thread.
     */
    std::mutex sSharedMutex;
    std::string sMapName;
    std::string sGameMods;
    bool sIsReplay = false;
    bool sIsMultiplayer = false;
    std::string sDumpPath;
    std::set<int> sOrdersAltered; // command sources whose orders reached us altered
    std::string sSwitchDefaults;  // ConsoleSwitches() before /con ran

    [[nodiscard]] bool LiveMultiplayer()
    {
      std::lock_guard<std::mutex> lock(sSharedMutex);
      return sIsMultiplayer && !sIsReplay;
    }

    /**
     * Whether `sim_DesyncRecorder` records this game's beats: -1 records live multiplayer games
     * only, so replays and single-player games pay nothing for it.
     */
    [[nodiscard]] bool RecorderApplies()
    {
      return sim_DesyncRecorder >= 0 ? sim_DesyncRecorder > 0 : LiveMultiplayer();
    }

    /**
     * Whether the hashed state of recent beats is kept for a dump (`sim_DesyncDump`): -1 in live
     * multiplayer games only.
     */
    [[nodiscard]] bool StateRingApplies()
    {
      return sim_DesyncDump >= 0 ? sim_DesyncDump > 0 : LiveMultiplayer();
    }

    [[nodiscard]] std::string Printf(
      const char* const format,
      ...
    )
    {
      va_list args;
      va_start(args, format);
      char buffer[1024];
      const int written = std::vsnprintf(buffer, sizeof(buffer), format, args);
      va_end(args);
      return written > 0
        ? std::string(buffer, std::min<std::size_t>(static_cast<std::size_t>(written), sizeof(buffer) - 1u))
        : std::string();
    }

    /**
     * Text a `FILE*` writer produces, through a temporary file the CRT deletes on close.
     */
    [[nodiscard]] std::string CaptureFileText(
      void (*writer)(std::FILE*)
    )
    {
      std::string text;
      std::FILE* const file = std::tmpfile();
      if (file == nullptr) {
        return text;
      }
      writer(file);
      const long size = std::ftell(file);
      if (size > 0) {
        text.resize(static_cast<std::size_t>(size));
        std::rewind(file);
        text.resize(std::fread(text.data(), 1u, text.size(), file));
      }
      (void)std::fclose(file);
      return text;
    }

    /**
     * The FAF game id from `/savereplay gpgnet://host:port/<game id>/<player>.SCFAreplay`, or empty.
     */
    [[nodiscard]] std::string FafGameIdFromCommandLine()
    {
      fa::vector<fa::string> args;
      if (!CFG_GetArgOption("/savereplay", 1u, &args) || args.empty()) {
        return {};
      }
      const std::string uri = args[0].c_str();
      constexpr const char kScheme[] = "gpgnet://";
      if (uri.compare(0, sizeof(kScheme) - 1u, kScheme) != 0) {
        return {};
      }
      const std::size_t hostEnd = uri.find('/', sizeof(kScheme) - 1u);
      if (hostEnd == std::string::npos) {
        return {};
      }
      const std::size_t idEnd = uri.find('/', hostEnd + 1u);
      std::string id = uri.substr(hostEnd + 1u, idEnd == std::string::npos ? std::string::npos : idEnd - hostEnd - 1u);
      const bool numeric = !id.empty() && std::all_of(id.begin(), id.end(), [](const char c) {
        return c >= '0' && c <= '9';
      });
      return numeric ? id : std::string();
    }

    /**
     * Whether a dump and a telemetry record report this console variable: every `sim_` and `lua_` one, and every
     * engine switch docs/reference/SWITCHES.md lists, whatever its area (render, UI, net, memory...).
     */
    [[nodiscard]] bool ReportedSwitch(
      const std::string& name
    )
    {
      static const std::set<std::string> sEngineSwitches = [] {
        std::set<std::string> names;
        const std::string all = SCFA_ENGINE_SWITCHES;
        for (std::size_t begin = 0; begin < all.size();) {
          const std::size_t end = all.find('\n', begin);
          names.insert(all.substr(begin, end - begin));
          begin = end + 1u;
        }
        return names;
      }();
      if (name.starts_with("telemetry_")) {
        return false;
      }
      return name.starts_with("sim_") || name.starts_with("lua_") || sEngineSwitches.contains(name);
    }

    /**
     * `name=value` for every `ReportedSwitch`; text values only with `withText` (a text switch may
     * hold a path, and telemetry records carry none).
     */
    [[nodiscard]] std::string ConsoleSwitches(
      const bool withText = true
    )
    {
      fa::string names;
      CON_GetCommandList(names, false);
      std::string out;
      const std::string all = names.c_str();
      std::size_t begin = 0;
      while (begin < all.size()) {
        std::size_t end = all.find('\n', begin);
        if (end == std::string::npos) {
          end = all.size();
        }
        const std::string name = all.substr(begin, end - begin);
        begin = end + 1u;
        if (!ReportedSwitch(name)) {
          continue;
        }
        CConCommand* const command = CON_FindCommand(name.c_str());
        std::string value;
        if (const auto* const asBool = dynamic_cast<TConVar<bool>*>(command)) {
          value = *asBool->mValue ? "1" : "0";
        } else if (const auto* const asInt = dynamic_cast<TConVar<int>*>(command)) {
          value = std::to_string(*asInt->mValue);
        } else if (const auto* const asUint = dynamic_cast<TConVar<std::uint32_t>*>(command)) {
          value = std::to_string(*asUint->mValue);
        } else if (const auto* const asByte = dynamic_cast<TConVar<std::uint8_t>*>(command)) {
          value = std::to_string(static_cast<unsigned>(*asByte->mValue));
        } else if (const auto* const asFloat = dynamic_cast<TConVar<float>*>(command)) {
          value = Printf("%.6g", static_cast<double>(*asFloat->mValue));
        } else if (const auto* const asString = dynamic_cast<TConVar<fa::string>*>(command)) {
          if (!withText) {
            continue;
          }
          value = asString->mValue->c_str();
        } else {
          continue; // a sim-side variable (DoSimCommand alias) or a command
        }
        out += name + "=" + value + "\n";
      }
      return out;
    }

    [[nodiscard]] unsigned int SimWorkerCount()
    {
      return CSimWorkerPool::ParallelEnabled() ? CSimWorkerPool::Get().WorkerCount() : 0u;
    }

    /**
     * One beat of `StateTap` bytes in the memory ring (`sim_DesyncDump`).
     */
    struct SStateBeat
    {
      int mBeat = 0;
      SFpuControlState mFpu{};
      unsigned int mWorkers = 0;
      std::string mBytes;
    };

    [[nodiscard]] std::string FloatPair(
      const SEconPair& pair
    )
    {
      return Printf(
        "%.1f,%.1f [0x%08x 0x%08x]",
        pair.ENERGY,
        pair.MASS,
        std::bit_cast<std::uint32_t>(pair.ENERGY),
        std::bit_cast<std::uint32_t>(pair.MASS)
      );
    }

    /**
     * Recorder thread: one beat's `StateTap` records as sync-log-style text (the lines tools/cmd/desync-diff
     * compares), each float with its bits. `armies` maps an army index to its `"player" [army]` line.
     */
    [[nodiscard]] std::string DescribeState(
      const SStateBeat& beat,
      const std::map<int, std::string>& armies
    )
    {
      const std::string& bytes = beat.mBytes;
      std::size_t at = 0;
      const auto take = [&bytes, &at](void* const out, const std::size_t size) {
        if (bytes.size() - at < size) {
          return false;
        }
        std::memcpy(out, bytes.data() + at, size);
        at += size;
        return true;
      };
      std::string text = Printf("********** beat %d **********\n", beat.mBeat);
      text += "(the state this beat hashed, kept by sim_DesyncDump; no call trace)\n";
      bool inArmies = false;
      bool inEntities = false;
      while (at < bytes.size()) {
        const char tag = bytes[at++];
        if (tag == 'A') {
          std::int32_t index = 0;
          SEconTotals economy{};
          if (!take(&index, sizeof(index)) || !take(&economy, sizeof(economy))) {
            break;
          }
          if (!inArmies) {
            text += "Armies\n";
            inArmies = true;
          }
          const auto name = armies.find(index);
          text += name != armies.end() ? name->second : Printf("  \"army %d\" []\n", index);
          text += "    mStored=" + FloatPair(economy.mStored) + "\n";
          text += "    mIncome=" + FloatPair(economy.mIncome) + "\n";
          text += "    mReclaimed=" + FloatPair(economy.mReclaimed) + "\n";
          text += "    mLastUseRequested=" + FloatPair(economy.mLastUseRequested) + "\n";
          text += "    mLastUseActual=" + FloatPair(economy.mLastUseActual) + "\n";
          text += Printf(
            "    mMaxStorage=%llu,%llu\n",
            static_cast<unsigned long long>(economy.mMaxStorage.ENERGY),
            static_cast<unsigned long long>(economy.mMaxStorage.MASS)
          );
        } else if (tag == 'E') {
          std::uint32_t id = 0;
          float health = 0.0f;
          std::uint16_t bpLength = 0;
          if (!take(&id, sizeof(id)) || !take(&health, sizeof(health)) || !take(&bpLength, sizeof(bpLength))) {
            break;
          }
          std::string blueprint = "<NULL>";
          if (bpLength != 0xFFFFu) {
            blueprint.assign(bpLength, '\0');
            if (!take(blueprint.data(), bpLength)) {
              break;
            }
          }
          float transform[7] = {};
          float velocity[3] = {};
          if (!take(transform, sizeof(transform)) || !take(velocity, sizeof(velocity))) {
            break;
          }
          if (!inEntities) {
            text += "Dirty Entities\n";
            inEntities = true;
          }
          const float* const rot = transform; // VTransform: orient_ (w,x,y,z), then pos_
          const float* const pos = transform + 4;
          const auto bits = [](const float value) {
            return std::bit_cast<std::uint32_t>(value);
          };
          text += Printf("  0x%08x\n", id);
          text += Printf("    health: %.1f 0x%08x\n", health, bits(health));
          text += "    bp:" + blueprint + "\n";
          text += Printf(
            "    pos: <%7.2f,%7.2f,%7.2f> [0x%08x 0x%08x 0x%08x]\n",
            pos[0],
            pos[1],
            pos[2],
            bits(pos[0]),
            bits(pos[1]),
            bits(pos[2])
          );
          text += Printf(
            "    rot: <%7.4f,%7.4f,%7.4f,%7.4f> [0x%08x 0x%08x 0x%08x 0x%08x]\n",
            rot[0],
            rot[1],
            rot[2],
            rot[3],
            bits(rot[0]),
            bits(rot[1]),
            bits(rot[2]),
            bits(rot[3])
          );
          text += Printf(
            "   vel: <%7.2f,%7.2f,%7.2f> [0x%08x 0x%08x 0x%08x]\n",
            velocity[0],
            velocity[1],
            velocity[2],
            bits(velocity[0]),
            bits(velocity[1]),
            bits(velocity[2])
          );
        } else if (tag == 'G') {
          std::string twister(0x9C0u, '\0');
          std::uint8_t hasPair = 0;
          std::uint32_t pair = 0;
          if (!take(twister.data(), twister.size()) || !take(&hasPair, 1u) || !take(&pair, sizeof(pair))) {
            break;
          }
          scfa::MD5Context hash{};
          hash.Reset();
          hash.Update(twister.data(), twister.size());
          text += "Random\n";
          text += Printf("    mt19937=%s\n", hash.Digest().ToString().c_str());
          text += hasPair != 0u ? Printf("    marsaglia=0x%08x\n", pair) : std::string("    marsaglia=none\n");
        } else {
          break;
        }
      }
      if (at < bytes.size()) {
        text += Printf(
          "(state record cut at byte %u of %u)\n", static_cast<unsigned>(at), static_cast<unsigned>(bytes.size())
        );
      }
      return text;
    }
  } // namespace

  SDesyncDumpTrim DESYNC_DumpBeatsToDrop(
    const std::span<const std::size_t> beatBytes,
    const std::size_t spreadFrom,
    const std::size_t fixedBytes,
    const std::size_t limitBytes
  ) noexcept
  {
    std::size_t total = fixedBytes;
    for (const std::size_t bytes : beatBytes) {
      total += bytes;
    }
    SDesyncDumpTrim trim;
    std::size_t end = beatBytes.size();
    const std::size_t spread = std::min(spreadFrom, end);
    while (total > limitBytes && end > spread) {
      --end;
      total -= beatBytes[end];
      ++trim.mNewest;
    }
    while (total > limitBytes && trim.mOldest < end) {
      total -= beatBytes[trim.mOldest];
      ++trim.mOldest;
    }
    return trim;
  }

  struct CDesyncRecorder::Impl
  {
    /**
     * Sim thread.
     */
    std::string mText;
    SFpuControlState mBeatFpu{};
    unsigned int mBeatWorkers = 0;
    std::atomic<unsigned int> mBeatCommands{0}; // the decoder's thread may differ from the sim's
    bool mRecording = true;
    bool mKeepText = true;   // false: checksums only, for telemetry (and mStateRing)
    bool mStateRing = false; // sim_DesyncDump without the text: hashed state into mStates
    std::string mState;      // this beat's StateTap bytes
    std::deque<SStateBeat> mStates;
    std::size_t mStateBytes = 0;
    std::map<int, SChecksumBeat> mChecks;
    std::size_t mCommandSourceCount = 0;
    std::map<int, int> mLastReportBeat; // per source
    int mCheckSpacing = 50;             // beats between checksums, as reports show it
    SFpuControlState mStartFpu{};
    int mLastAgreedBeat = INT_MIN;
    std::vector<SDesyncDumpRecord> mDesyncs;
    bool mDesyncSeen = false;
    bool mDumpTaken = false;
    int mDumpAtBeat = 0;
    int mForcedDumpBeat = -1; // sim_DesyncDumpBeat when the game started
    int mLocalArmy = -1;
    std::string mDumpPath;
    std::string mDumpGameId;       // the folder a dump receiver files it under
    std::size_t mPendingBytes = 0; // also read by the recorder thread under mQueueMutex

    // Recorder thread.
    std::deque<SDesyncDumpBeat> mRing;
    std::size_t mRingBytes = 0;
    SDesyncDumpBeat mBeatZero;
    bool mHaveBeatZero = false;
    std::vector<std::string> mNotes;
    bool mNotesFull = false;
    unsigned int mDroppedBeats = 0;
    bool mDumpWritten = false;
    std::unique_ptr<CDesyncDumpZip> mZip;

    /**
     * Queue.
     */
    std::mutex mQueueMutex;
    std::condition_variable mQueueSignal;
    std::deque<std::function<void()>> mQueue;
    bool mStopping = false;
    std::thread mThread;

    void Post(
      std::function<void()> job
    )
    {
      {
        std::lock_guard<std::mutex> lock(mQueueMutex);
        mQueue.push_back(std::move(job));
      }
      mQueueSignal.notify_one();
    }

    void Run()
    {
      for (;;) {
        std::function<void()> job;
        {
          std::unique_lock<std::mutex> lock(mQueueMutex);
          mQueueSignal.wait(lock, [this] {
            return mStopping || !mQueue.empty();
          });
          if (mQueue.empty()) {
            return;
          }
          job = std::move(mQueue.front());
          mQueue.pop_front();
        }
        try {
          job();
        } catch (const std::exception& exception) {
          scfa::Warnf("Desync recorder: %s", exception.what());
        }
      }
    }

    /**
     * Recorder thread: compresses one beat into the ring and trims it.
     */
    void StoreBeat(
      SDesyncDumpBeat record,
      const std::string& text,
      const int trimBefore,
      const std::size_t capBytes
    )
    {
      if (!DESYNC_PackBeat(text, record)) {
        ++mDroppedBeats;
        return;
      }
      if (record.mBeat == 0) {
        mBeatZero = std::move(record);
        mHaveBeatZero = true;
        return;
      }

      mRingBytes += record.mDeflated.size();
      mRing.push_back(std::move(record));
      while (!mRing.empty() &&
             (mRing.size() > kMaxBeats || mRingBytes > capBytes || mRing.front().mBeat < trimBefore)) {
        mRingBytes -= mRing.front().mDeflated.size();
        mRing.pop_front();
      }
    }

    /**
     * Recorder thread: the kept hashed state becomes the dump's beat logs (`sim_DesyncDump`).
     */
    void StoreStates(
      const std::deque<SStateBeat>& states,
      const std::map<int, std::string>& armies
    )
    {
      for (const SStateBeat& beat : states) {
        SDesyncDumpBeat record;
        record.mBeat = beat.mBeat;
        record.mFpu = beat.mFpu;
        record.mWorkers = beat.mWorkers;
        StoreBeat(std::move(record), DescribeState(beat, armies), INT_MIN, SIZE_MAX);
      }
      mNotes.push_back(
        "beat logs hold the state each beat hashed (sim_DesyncDump), not the sync log: no call trace; "
        "/desyncrecorder records the full sync log"
      );
    }

    [[nodiscard]] std::string NotesText() const
    {
      std::string text;
      for (const std::string& line : mNotes) {
        text += line;
        text += '\n';
      }
      return text;
    }

    /**
     * Recorder thread: leaves ring beats out until the dump fits FAF's upload limit with `textBytes`, its other files;
     * those after `mismatchBeat` go first, then the oldest (DESYNC_DumpBeatsToDrop).
     */
    void DropBeatsOverLimit(
      const int mismatchBeat,
      const std::size_t textBytes
    )
    {
      std::size_t fixedBytes = kDumpMarginBytes + textBytes;
      if (mHaveBeatZero) {
        fixedBytes += DESYNC_DumpBeatBytes(mBeatZero);
      }
      std::vector<std::size_t> beatBytes;
      beatBytes.reserve(mRing.size());
      for (const SDesyncDumpBeat& record : mRing) {
        beatBytes.push_back(DESYNC_DumpBeatBytes(record));
      }
      std::size_t spreadFrom = mRing.size();
      if (mismatchBeat >= 0) {
        const auto afterMismatch = [mismatchBeat](const SDesyncDumpBeat& record) {
          return record.mBeat > mismatchBeat;
        };
        spreadFrom = static_cast<std::size_t>(std::find_if(mRing.begin(), mRing.end(), afterMismatch) - mRing.begin());
      }
      const SDesyncDumpTrim trim = DESYNC_DumpBeatsToDrop(beatBytes, spreadFrom, fixedBytes, kDesyncDumpMaxBytes);
      if (trim.mNewest == 0u && trim.mOldest == 0u) {
        return;
      }
      std::string left;
      if (trim.mNewest != 0u) {
        left = Printf(
          "%u beats after the mismatch (%d to %d)",
          static_cast<unsigned>(trim.mNewest),
          mRing[mRing.size() - trim.mNewest].mBeat,
          mRing.back().mBeat
        );
        for (std::size_t i = 0; i < trim.mNewest; ++i) {
          mRingBytes -= mRing.back().mDeflated.size();
          mRing.pop_back();
        }
      }
      if (trim.mOldest != 0u) {
        left += Printf(
          "%s%u oldest beats (%d to %d)",
          left.empty() ? "" : " and ",
          static_cast<unsigned>(trim.mOldest),
          mRing.front().mBeat,
          mRing[trim.mOldest - 1u].mBeat
        );
        for (std::size_t i = 0; i < trim.mOldest; ++i) {
          mRingBytes -= mRing.front().mDeflated.size();
          mRing.pop_front();
        }
      }
      mNotes.push_back(Printf(
        "%s were left out to keep the dump within %u MB, FAF's limit for a desync report",
        left.c_str(),
        static_cast<unsigned>(kDesyncDumpMaxBytes / (1024u * 1024u))
      ));
      scfa::Warnf("Desync recorder: %s", mNotes.back().c_str());
    }

    /**
     * Recorder thread: writes the zip. `notes.txt` goes last so a later note can rewrite it alone.
     * `upload`: the same files also go into `<dump>.tar.gz`, queued for telemetry_DumpEndpoint.
     */
    void WriteDump(
      const std::string& path,
      SDesyncDumpTexts texts,
      const int mismatchBeat,
      const bool upload
    )
    {
      std::FILE* const file = platform::OpenFile(DISK_PathFromText(path.c_str()), "wb");
      if (file == nullptr) {
        scfa::Warnf("Desync recorder: can't create %s", path.c_str());
        return;
      }
      texts.mEnvironment = CaptureFileText(&scfa::diag::WriteEnvironmentReport);
      texts.mModules = CaptureFileText(&scfa::diag::WriteModuleList);
      TELEMETRY_Scrub(texts.mHeader); // the replay path
      TELEMETRY_Scrub(texts.mLog);
      TELEMETRY_Scrub(texts.mEnvironment); // the command line, with /telemetrytoken
      mZip = std::make_unique<CDesyncDumpZip>(texts);
      DropBeatsOverLimit(mismatchBeat, mZip->TextBytes());
      if (mDroppedBeats != 0u) {
        mNotes.push_back(
          Printf("%u beats were not recorded (compression failed or the recorder fell behind)", mDroppedBeats)
        );
      }
      std::vector<const SDesyncDumpBeat*> beats;
      beats.reserve(mRing.size() + 1u);
      if (mHaveBeatZero) {
        beats.push_back(&mBeatZero);
      }
      for (const SDesyncDumpBeat& record : mRing) {
        beats.push_back(&record);
      }
      const std::uint32_t size = mZip->Write(file, beats, NotesText());
      (void)std::fclose(file);
      mDumpWritten = true;
      scfa::Logf("Desync recorder: wrote %s (%u bytes)", path.c_str(), size);
      if (size > kDesyncDumpMaxBytes) {
        scfa::Warnf(
          "Desync recorder: %s is larger than %u MB, FAF's limit for a desync report, so FAF won't take it",
          path.c_str(),
          static_cast<unsigned>(kDesyncDumpMaxBytes / (1024u * 1024u))
        );
      }
      if (upload) {
        WriteUpload(path, texts, beats);
      }
      mRing.clear();
      mRingBytes = 0;
    }

    /**
     * Recorder thread: the zip's files again as `<dump>.tar.gz` (beats inflated back to text),
     * handed to the telemetry sender. Notes added after this stay in the zip only.
     */
    void WriteUpload(
      const std::string& zipPath,
      const SDesyncDumpTexts& texts,
      const std::span<const SDesyncDumpBeat* const> beats
    )
    {
      const std::filesystem::path upload = DISK_PathFromText(zipPath.c_str()).replace_extension(".tar.gz");
      const std::string path = DISK_PathText(upload);
      std::FILE* const file = platform::OpenFile(upload, "wb");
      if (file == nullptr) {
        scfa::Warnf("Desync recorder: can't create %s", path.c_str());
        return;
      }
      const bool written = DESYNC_WriteDumpUpload(file, texts, beats, NotesText());
      const bool closed = std::fclose(file) == 0;
      std::error_code error;
      if (!written || !closed) {
        std::filesystem::remove(upload, error);
        scfa::Warnf("Desync recorder: can't write %s", path.c_str());
        return;
      }
      scfa::Logf(
        "Desync recorder: wrote %s (%u bytes) for upload",
        path.c_str(),
        static_cast<unsigned>(std::filesystem::file_size(upload, error))
      );
      TELEMETRY_SendFile(path);
    }

    /**
     * Recorder thread: one more note; once the zip exists, its notes entry is rewritten. Past kMaxNotesBytes one
     * last line says the rest went, so a game that stays desynced can't grow the zip past kDesyncDumpMaxBytes.
     */
    void AddNote(
      const std::string& line,
      const std::string& path
    )
    {
      if (mNotesFull) {
        return;
      }
      std::size_t notesBytes = line.size() + 1u;
      for (const std::string& note : mNotes) {
        notesBytes += note.size() + 1u;
      }
      if (notesBytes > kMaxNotesBytes) {
        mNotesFull = true;
        mNotes.push_back("later notes were left out to keep the dump within FAF's limit for a desync report");
      } else {
        mNotes.push_back(line);
      }
      if (!mDumpWritten || !mZip) {
        return;
      }
      const std::filesystem::path zip = DISK_PathFromText(path.c_str());
      std::FILE* const file = platform::OpenFile(zip, "r+b");
      if (file == nullptr) {
        return;
      }
      const std::uint32_t size = mZip->RewriteNotes(file, NotesText());
      (void)std::fclose(file);
      std::error_code error;
      std::filesystem::resize_file(zip, size, error);
    }
  };

  CDesyncRecorder::CDesyncRecorder(
    Sim& sim
  )
    : mImpl(std::make_unique<Impl>())
  {
    // With only telemetry on, the recorder keeps checksums, not text: the sync-log call sites
    // stay off (IsRecording) and no dump is written.
    mImpl->mKeepText = RecorderApplies();
    mImpl->mStateRing = !mImpl->mKeepText && StateRingApplies();
    mImpl->mRecording = mImpl->mKeepText;
    if (mImpl->mKeepText) {
      mImpl->mText.reserve(1024u * 1024u);
    }
    mImpl->mBeatFpu = SFpuControlState::Capture();
    mImpl->mBeatWorkers = SimWorkerCount();
    mImpl->mStartFpu = mImpl->mBeatFpu;
    mImpl->mCommandSourceCount = sim.mCommandSources.size();
    CSimWorkerPool::StartNeededThread(ENeededThread::Recorder, [this] {
      mImpl->mThread = std::thread([impl = mImpl.get()] {
        impl->Run();
      });
    });
  }

  CDesyncRecorder::~CDesyncRecorder()
  {
    {
      std::lock_guard<std::mutex> lock(mImpl->mQueueMutex);
      mImpl->mStopping = true;
    }
    mImpl->mQueueSignal.notify_one();
    if (mImpl->mThread.joinable()) {
      mImpl->mThread.join();
    }
  }

  void CDesyncRecorder::Attach(
    Sim& sim
  )
  {
    static bool sSeeded = false;
    if (!sSeeded) {
      sSeeded = true;
      if (CFG_GetArgOption("/desyncrecorder", 0u, nullptr)) {
        sim_DesyncRecorder = 1;
      } else if (CFG_GetArgOption("/nodesyncrecorder", 0u, nullptr)) {
        sim_DesyncRecorder = 0;
      }
      if (CFG_GetArgOption("/desyncdump", 0u, nullptr)) {
        sim_DesyncDump = 1;
      } else if (CFG_GetArgOption("/nodesyncdump", 0u, nullptr)) {
        sim_DesyncDump = 0;
      }
      fa::vector<fa::string> args;
      if (CFG_GetArgOption("/desynctestbeat", 1u, &args) && !args.empty()) {
        sim_DesyncTestNudgeBeat = platform::ReadInt(args[0].c_str());
      }
      args.clear();
      if (CFG_GetArgOption("/desyncdumpbeat", 1u, &args) && !args.empty()) {
        sim_DesyncDumpBeat = platform::ReadInt(args[0].c_str());
      }
    }

    {
      std::lock_guard<std::mutex> lock(sSharedMutex);
      sDumpPath.clear();
      sOrdersAltered.clear();
    }
    const bool recording = RecorderApplies();
    const bool stateRing = !recording && StateRingApplies();
    if (!(recording || stateRing || TELEMETRY_IsOn()) || sInstance != nullptr) {
      return;
    }
    sInstance = new CDesyncRecorder(sim);
    sInstance->mImpl->mForcedDumpBeat = recording || stateRing ? sim_DesyncDumpBeat : -1;
    sSim = &sim;
    const char* const why = sim_DesyncRecorder < 0 ? "live multiplayer game" : "sim_DesyncRecorder 1";
    const std::string folder = DISK_PathText(TELEMETRY_ReportFolder());
    if (stateRing) {
      scfa::Logf(
        "Desync recorder: hashed state of recent beats in memory (sim_DesyncDump, %s), cap %d MB; a desync writes its "
        "dump to %s",
        sim_DesyncDump < 0 ? "live multiplayer game" : "1",
        sim_DesyncRecorderMB,
        folder.c_str()
      );
    } else if (!recording) {
      scfa::Logf("Desync recorder: checksums only, for telemetry");
    } else if (sim_DesyncDumpBeat >= 0) {
      scfa::Logf(
        "Desync recorder: on (%s), cap %d MB, dump at beat %d to %s",
        why,
        sim_DesyncRecorderMB,
        sim_DesyncDumpBeat,
        folder.c_str()
      );
    } else {
      scfa::Logf(
        "Desync recorder: on (%s), cap %d MB; a desync writes its dump to %s", why, sim_DesyncRecorderMB, folder.c_str()
      );
    }
  }

  void CDesyncRecorder::Detach(
    const Sim& sim
  )
  {
    CDesyncRecorder* const recorder = For(&sim);
    if (recorder == nullptr) {
      return;
    }
    const Impl& impl = *recorder->mImpl;
    if ((impl.mDesyncSeen || impl.mForcedDumpBeat >= 0) && !impl.mDumpTaken) {
      recorder->TakeDump(sim);
    }
    recorder->SendGameEnd(sim); // queued behind the dump, so a faf.desync goes first
    {
      std::lock_guard<std::mutex> lock(sSharedMutex);
      sInstance = nullptr;
      sSim = nullptr;
    }
    const bool telemetry = recorder->TelemetryApplies();
    delete recorder; // waits for the dump; the telemetry records are queued by then
    if (telemetry) {
      TELEMETRY_WaitIdle(4000); // what isn't sent by then stays in the outbox file for the next start
    }
  }

  void CDesyncRecorder::SetSessionInfo(
    const char* const mapName,
    const char* const gameMods,
    const bool isReplay,
    const bool isMultiplayer
  )
  {
    std::lock_guard<std::mutex> lock(sSharedMutex);
    sMapName = mapName != nullptr ? mapName : "";
    sGameMods = gameMods != nullptr ? gameMods : "";
    sIsReplay = isReplay;
    sIsMultiplayer = isMultiplayer;
    CRASH_NoteSession(FafGameIdFromCommandLine(), sMapName); // the crash report's Game section
  }

  void CDesyncRecorder::NoteOrdersAltered(
    const int source
  )
  {
    std::lock_guard<std::mutex> lock(sSharedMutex);
    sOrdersAltered.insert(source);
  }

  void CDesyncRecorder::NoteSwitchDefaults()
  {
    std::string defaults = ConsoleSwitches(false);
    std::lock_guard<std::mutex> lock(sSharedMutex);
    sSwitchDefaults = std::move(defaults);
  }

  std::string CDesyncRecorder::DumpPath()
  {
    std::lock_guard<std::mutex> lock(sSharedMutex);
    return sDumpPath;
  }

  void CDesyncRecorder::AddNote(
    const std::string& line
  )
  {
    std::lock_guard<std::mutex> lock(sSharedMutex);
    if (sInstance != nullptr) {
      Impl* const impl = sInstance->mImpl.get();
      impl->Post([impl, line, path = sDumpPath] {
        impl->AddNote(line, path);
      });
    }
  }

  std::string* CDesyncRecorder::StateTap() noexcept
  {
    return mImpl->mStateRing && !mImpl->mDumpTaken ? &mImpl->mState : nullptr;
  }

  bool CDesyncRecorder::IsRecording() const noexcept
  {
    return mImpl->mRecording;
  }

  void CDesyncRecorder::Append(
    const char* const format,
    va_list args
  )
  {
    // A line from a worker would land in a different place on each machine (issue #216 risk).
    MOHO_ASSERT_NOT_SIM_WORKER("Sim::Logf");
    if (!mImpl->mRecording) {
      return;
    }
    char buffer[1024];
    va_list copy;
    va_copy(copy, args);
    const int written = std::vsnprintf(buffer, sizeof(buffer), format, copy);
    va_end(copy);
    if (written <= 0) {
      return;
    }
    std::string& text = mImpl->mText;
    if (static_cast<std::size_t>(written) < sizeof(buffer)) {
      text.append(buffer, static_cast<std::size_t>(written));
      return;
    }
    const std::size_t start = text.size();
    text.resize(start + static_cast<std::size_t>(written) + 1u);
    va_copy(copy, args);
    (void)std::vsnprintf(text.data() + start, static_cast<std::size_t>(written) + 1u, format, copy);
    va_end(copy);
    text.resize(start + static_cast<std::size_t>(written));
  }

  void CDesyncRecorder::Append(
    const char* const text,
    const std::size_t length
  )
  {
    if (mImpl->mRecording) {
      mImpl->mText.append(text, length);
    }
  }

  void CDesyncRecorder::NoteCommandFor(
    const ICommandSink* const sink
  ) noexcept
  {
    if (sInstance != nullptr && sink == static_cast<const ICommandSink*>(sSim)) {
      sInstance->mImpl->mBeatCommands.fetch_add(1u, std::memory_order_relaxed);
    }
  }

  void CDesyncRecorder::EndBeat(
    Sim& sim,
    const int beat
  )
  {
    Impl& impl = *mImpl;
    if (impl.mRecording) {
      SDesyncDumpBeat record;
      record.mBeat = beat;
      record.mFpu = impl.mBeatFpu;
      record.mWorkers = impl.mBeatWorkers;
      record.mCommands = impl.mBeatCommands.exchange(0u, std::memory_order_relaxed);

      auto text = std::make_shared<std::string>(std::move(impl.mText));
      impl.mText.clear();
      impl.mText.reserve(text->size() + text->size() / 8u);

      bool queued = false;
      {
        std::lock_guard<std::mutex> lock(impl.mQueueMutex);
        if (impl.mPendingBytes + text->size() <= kMaxPendingBytes) {
          impl.mPendingBytes += text->size();
          queued = true;
        }
      }
      if (queued) {
        // A forced dump keeps the newest beats whatever the checksums say: the dump it is compared
        // with starts at its own last agreed beat.
        const int trimBefore = impl.mDesyncSeen || impl.mForcedDumpBeat >= 0 ? INT_MIN : impl.mLastAgreedBeat;
        const std::size_t capBytes = static_cast<std::size_t>(std::max(1, sim_DesyncRecorderMB)) * 1024u * 1024u;
        impl.Post([&impl, record = std::move(record), text, trimBefore, capBytes]() mutable {
          impl.StoreBeat(std::move(record), *text, trimBefore, capBytes);
          std::lock_guard<std::mutex> lock(impl.mQueueMutex);
          impl.mPendingBytes -= text->size();
        });
      } else {
        impl.Post([&impl] {
          ++impl.mDroppedBeats;
        });
      }
    }
    if (impl.mStateRing && !impl.mDumpTaken) {
      // Memory only: the beat's bytes join the ring; a trimmed beat's buffer is reused for the next.
      impl.mStateBytes += impl.mState.size();
      impl.mStates.push_back(SStateBeat{beat, impl.mBeatFpu, impl.mBeatWorkers, std::move(impl.mState)});
      const int trimBefore = impl.mDesyncSeen || impl.mForcedDumpBeat >= 0 ? INT_MIN : impl.mLastAgreedBeat;
      const std::size_t capBytes = static_cast<std::size_t>(std::max(1, sim_DesyncRecorderMB)) * 1024u * 1024u;
      std::string reuse;
      while (
        !impl.mStates.empty() &&
        (impl.mStates.size() > kMaxBeats || impl.mStateBytes > capBytes || impl.mStates.front().mBeat < trimBefore)) {
        impl.mStateBytes -= impl.mStates.front().mBytes.size();
        reuse = std::move(impl.mStates.front().mBytes);
        impl.mStates.pop_front();
      }
      reuse.clear();
      impl.mState = std::move(reuse);
    }
    if (!impl.mDumpTaken) {
      impl.mBeatFpu = SFpuControlState::Capture();
      impl.mBeatWorkers = SimWorkerCount();
    }

    // The dump's beat is the sim's current beat, `beat` + 1.
    const bool due =
      impl.mDesyncSeen ? beat >= impl.mDumpAtBeat : impl.mForcedDumpBeat >= 0 && beat + 1 >= impl.mForcedDumpBeat;
    if (due && !impl.mDumpTaken) {
      TakeDump(sim);
    }
  }

  void CDesyncRecorder::NoteChecksum(
    Sim& sim,
    const int beat,
    const int source,
    const scfa::MD5Digest& reported,
    const scfa::MD5Digest& ours
  )
  {
    Impl& impl = *mImpl;
    if (const auto previous = impl.mChecks.lower_bound(beat); previous != impl.mChecks.begin()) {
      const int spacing = beat - std::prev(previous)->first;
      if (spacing > 0 && previous == impl.mChecks.end()) {
        impl.mCheckSpacing = spacing;
      }
    }
    SChecksumBeat& entry = impl.mChecks[beat];
    entry.mOurs = ours;
    entry.mReports.push_back(SChecksumReport{source, reported});
    int& lastReport = impl.mLastReportBeat[source];
    lastReport = std::max(lastReport, beat);

    const int oldest = static_cast<int>(sim.mCurBeat) - kChecksumWindowBeats - kBeatsAfterDesync;
    impl.mChecks.erase(impl.mChecks.begin(), impl.mChecks.lower_bound(oldest));

    const bool match = std::memcmp(&reported, &ours, sizeof(scfa::MD5Digest)) == 0;
    if (match) {
      // A beat is agreed once every live source matched it. A source counts until it has been
      // silent for kQuietPeriods checksum periods; one that never reported counts as having
      // reported at beat 0, so at the start of a game nobody's late hash is taken as agreement.
      const int quietBefore = beat - kQuietPeriods * impl.mCheckSpacing;
      std::size_t live = 0;
      for (std::size_t index = 0; index < impl.mCommandSourceCount; ++index) {
        const auto it = impl.mLastReportBeat.find(static_cast<int>(index));
        live += (it != impl.mLastReportBeat.end() ? it->second : 0) >= quietBefore ? 1u : 0u;
      }
      for (const auto& [reporter, last] : impl.mLastReportBeat) {
        live += reporter >= static_cast<int>(impl.mCommandSourceCount) && last >= quietBefore ? 1u : 0u;
      }
      if (!entry.mMismatch && entry.mReports.size() >= live) {
        impl.mLastAgreedBeat = std::max(impl.mLastAgreedBeat, beat);
      }
      return;
    }

    entry.mMismatch = true;
    SDesyncDumpRecord desync;
    desync.mBeat = beat;
    desync.mSource = source;
    desync.mDetectedAtBeat = static_cast<int>(sim.mCurBeat);
    desync.mOurs = ours.ToString().c_str();
    desync.mReported = reported.ToString().c_str();
    const std::string sourceName = sim.GetCurrentCommandSourceName();

    if (impl.mDesyncSeen || impl.mDumpTaken) { // a forced dump can come before any mismatch
      if (impl.mDumpTaken) {
        AddNote(Printf(
          "later desync: beat %d, %s (source %d) sent %s, ours %s, seen at beat %d",
          beat,
          sourceName.c_str(),
          source,
          desync.mReported.c_str(),
          desync.mOurs.c_str(),
          desync.mDetectedAtBeat
        ));
      }
      impl.mDesyncs.push_back(std::move(desync));
      return;
    }

    impl.mDesyncSeen = true;
    impl.mDumpAtBeat = impl.mForcedDumpBeat >= 0
      ? impl.mForcedDumpBeat - 1
      : std::max(beat + kDumpBeatsAfterMismatch, static_cast<int>(sim.mCurBeat) + kBeatsAfterDesync);
    impl.mDesyncs.push_back(std::move(desync));
    if (!impl.mKeepText && !impl.mStateRing) {
      impl.mLocalArmy = sim.mSyncFilter.focusArmy;
      scfa::Warnf(
        "Desync recorder: beat %d mismatched with %s; telemetry record at beat %d",
        beat,
        sourceName.c_str(),
        impl.mDumpAtBeat + 1
      );
      return;
    }
    ChooseDumpPath(sim, Printf("beat%d", beat));
    scfa::Warnf(
      "Desync recorder: beat %d mismatched with %s; %s to beat %d, then writing %s",
      beat,
      sourceName.c_str(),
      impl.mKeepText ? "recording" : "keeping the hashed state",
      impl.mDumpAtBeat,
      impl.mDumpPath.c_str()
    );
  }

  void CDesyncRecorder::ChooseDumpPath(
    const Sim& sim,
    const std::string& tag
  )
  {
    Impl& impl = *mImpl;
    impl.mLocalArmy = sim.mSyncFilter.focusArmy;
    std::string gameId = FafGameIdFromCommandLine();
    if (gameId.empty()) {
      gameId = LOG_GenerateFilenamePrefix().c_str();
    }
    const std::string fileName = Printf("desync_%s_%s_army%d.zip", gameId.c_str(), tag.c_str(), impl.mLocalArmy);
    impl.mDumpPath = DISK_PathText(TELEMETRY_ReportFolder() / fileName);
    impl.mDumpGameId = gameId;
    std::lock_guard<std::mutex> lock(sSharedMutex);
    sDumpPath = impl.mDumpPath;
  }

  void CDesyncRecorder::TakeDump(
    const Sim& sim
  )
  {
    Impl& impl = *mImpl;
    impl.mDumpTaken = true;
    impl.mRecording = false;
    if (!impl.mKeepText && !impl.mStateRing) {
      SendDesyncTelemetry(sim);
      return;
    }
    if (impl.mDumpPath.empty()) { // forced dump without a mismatch
      ChooseDumpPath(sim, Printf("at%d", static_cast<int>(sim.mCurBeat)));
      scfa::Logf("Desync recorder: dump at beat %d (sim_DesyncDumpBeat)", static_cast<int>(sim.mCurBeat));
    }

    std::string mapName;
    std::string gameMods;
    bool isReplay = false;
    {
      std::lock_guard<std::mutex> lock(sSharedMutex);
      mapName = sMapName;
      gameMods = sGameMods;
      isReplay = sIsReplay;
    }

    const int firstBeat = impl.mDesyncs.empty() ? -1 : impl.mDesyncs.front().mBeat;

    SDesyncDumpFacts facts;
    facts.mBuildLabel = scfa::diag::BuildLabel();
    facts.mBuildIdentity = scfa::diag::BuildIdentity();
    facts.mBuildCommit = scfa::diag::BuildCommit();
    facts.mBuildArch = scfa::diag::BuildArch();
    facts.mBuildDirty = scfa::diag::BuildDirty();
    facts.mFafGameVersion = SCFA_GetSessionGameVersion();
    facts.mSimFixes = static_cast<unsigned>(gScfaSessionSimFixes);
    facts.mMap = mapName;
    // The game mods are the launch info's serialized Lua table, not text: the header names its MD5.
    scfa::MD5Context modsHash{};
    modsHash.Reset();
    modsHash.Update(gameMods.data(), gameMods.size());
    facts.mGameModsMd5 = modsHash.Digest().ToString().c_str();
    facts.mReplay = isReplay;
    facts.mFafGameId = FafGameIdFromCommandLine();
    for (const auto& source : sim.mCommandSources) {
      facts.mCommandSources.emplace_back(source.mName.c_str());
    }
    for (const CArmyImpl* const army : sim.mArmiesList) {
      if (army != nullptr) {
        facts.mArmies.push_back(
          {army->mConstDat.mArmyIndex,
           army->mConstDat.mPlayerName.raw_data_unsafe(),
           army->mConstDat.mArmyName.raw_data_unsafe()}
        );
      }
    }
    facts.mLocalArmy = impl.mLocalArmy;
    facts.mLastAgreedBeat = impl.mLastAgreedBeat == INT_MIN ? -1 : impl.mLastAgreedBeat;
    facts.mDumpBeat = static_cast<int>(sim.mCurBeat);
    facts.mForcedDumpBeat = impl.mForcedDumpBeat;
    facts.mRecords = impl.mDesyncs;
    facts.mChecksumPeriod = SIM_GetChecksumPeriod(sim);
    facts.mSimWorkers = SimWorkerCount();
    facts.mFpu = SFpuControlState::Capture();
    facts.mFpuAtStart = impl.mStartFpu;
    facts.mSwitches = ConsoleSwitches();
    fa::vector<fa::string> replayArgs;
    if (CFG_GetArgOption("/savereplay", 1u, &replayArgs) && !replayArgs.empty()) {
      facts.mReplayPath = replayArgs[0].c_str();
    }

    std::vector<SDesyncDumpHash> hashes;
    for (const auto& [beat, entry] : impl.mChecks) {
      for (const SChecksumReport& report : entry.mReports) {
        const bool known = report.mSource >= 0 && static_cast<std::size_t>(report.mSource) < sim.mCommandSources.size();
        hashes.push_back(
          {beat,
           report.mSource,
           known ? sim.mCommandSources[static_cast<std::size_t>(report.mSource)].mName.c_str() : "?",
           report.mReported.ToString().c_str(),
           entry.mOurs.ToString().c_str()}
        );
      }
    }

    SDesyncDumpTexts texts;
    texts.mHeader = DESYNC_DumpHeader(facts);
    texts.mHashes = DESYNC_DumpHashes(hashes);
    SIM_DescribeStateForDesync(sim, texts.mState);
    texts.mLog = scfa::GetRecentLogLines().c_str();

    if (impl.mStateRing) {
      // The kept bytes become beat logs on the recorder's thread, ahead of the dump in its queue.
      std::map<int, std::string> armies;
      for (const CArmyImpl* const army : sim.mArmiesList) {
        if (army != nullptr) {
          armies[army->mConstDat.mArmyIndex] = Printf(
            "  \"%s\" [%s]\n",
            army->mConstDat.mPlayerName.raw_data_unsafe(),
            army->mConstDat.mArmyName.raw_data_unsafe()
          );
        }
      }
      impl.Post([&impl, states = std::move(impl.mStates), armies = std::move(armies)] {
        impl.StoreStates(states, armies);
      });
      impl.mStates.clear();
      impl.mStateBytes = 0;
    }
    const bool upload = TelemetryApplies() && TELEMETRY_DumpUploadOn();
    impl.Post([&impl,
               path = impl.mDumpPath,
               texts = std::move(texts),
               mismatchBeat = impl.mForcedDumpBeat >= 0 ? -1 : firstBeat, // a forced dump keeps its newest beats
               upload]() mutable {
      impl.WriteDump(path, std::move(texts), mismatchBeat, upload);
    });
    SendDesyncTelemetry(sim);
  }

  std::string CDesyncRecorder::OnlineGameId()
  {
    return FafGameIdFromCommandLine();
  }

  bool CDesyncRecorder::TelemetryApplies() const
  {
    std::lock_guard<std::mutex> lock(sSharedMutex);
    return TELEMETRY_IsOn() && sIsMultiplayer && !sIsReplay;
  }

  void CDesyncRecorder::AddGameAttributes(
    const Sim& sim,
    CTelemetryAttributes& out
  ) const
  {
    const Impl& impl = *mImpl;
    std::string mapName;
    std::string gameMods;
    std::string defaults;
    {
      std::lock_guard<std::mutex> lock(sSharedMutex);
      mapName = sMapName;
      gameMods = sGameMods;
      defaults = sSwitchDefaults;
    }
    out.Add("faf.game.id", FafGameIdFromCommandLine());
    out.Add("faf.game.version", static_cast<std::int64_t>(SCFA_GetSessionGameVersion()));
    out.Add("faf.sim_fixes", static_cast<std::int64_t>(gScfaSessionSimFixes));
    // The map's folder name, without the rest of its path.
    const std::size_t slash = mapName.find("/maps/");
    std::string mapFolder = slash == std::string::npos ? mapName : mapName.substr(slash + 6u);
    mapFolder = mapFolder.substr(0, mapFolder.find('/'));
    out.Add("faf.map", mapFolder);
    // As the dump header's game_mods_md5: the launch info's serialized mods table, hashed.
    scfa::MD5Context modsHash{};
    modsHash.Reset();
    modsHash.Update(gameMods.data(), gameMods.size());
    out.Add("faf.game.mods_md5", std::string(modsHash.Digest().ToString().c_str()));
    out.Add("faf.checksum_period", static_cast<std::int64_t>(SIM_GetChecksumPeriod(sim)));
    out.Add("faf.players", static_cast<std::int64_t>(sim.mCommandSources.size()));
    out.Add("faf.army.local", static_cast<std::int64_t>(sim.mSyncFilter.focusArmy));
    out.Add("faf.sim.workers", static_cast<std::int64_t>(impl.mBeatWorkers));

    // Switch values: every reported number or on/off switch with its value, sim_* and lua_Parallel*
    // hashed, and every one that differs from its value before /con ran ("unknown" when that
    // wasn't noted).
    const std::string now = ConsoleSwitches(false);
    std::string values;
    std::string hashed;
    std::string changed;
    std::map<std::string, std::string> before;
    for (std::size_t begin = 0; begin < defaults.size();) {
      const std::size_t end = std::min(defaults.find('\n', begin), defaults.size());
      const std::string line = defaults.substr(begin, end - begin);
      if (const std::size_t eq = line.find('='); eq != std::string::npos) {
        before[line.substr(0, eq)] = line.substr(eq + 1u);
      }
      begin = end + 1u;
    }
    for (std::size_t begin = 0; begin < now.size();) {
      const std::size_t end = std::min(now.find('\n', begin), now.size());
      const std::string line = now.substr(begin, end - begin);
      begin = end + 1u;
      const std::size_t eq = line.find('=');
      if (eq == std::string::npos) {
        continue;
      }
      const std::string name = line.substr(0, eq);
      values += (values.empty() ? "" : ";") + line;
      if (name.starts_with("sim_") || name.starts_with("lua_Parallel")) {
        hashed += line + "\n";
      }
      // sim_Workers starts at -1 and the engine sets it from /simworkers when the sim starts:
      // faf.sim.workers carries the count in use.
      const auto it = before.find(name);
      if (it != before.end() && it->second != line.substr(eq + 1u) && name != "sim_Workers") {
        changed += (changed.empty() ? "" : ";") + line;
      }
    }
    scfa::MD5Context context{};
    context.Reset();
    context.Update(hashed.data(), hashed.size());
    out.Add("faf.switches.hash", std::string(context.Digest().ToString().c_str()));
    out.Add("faf.switches.changed", defaults.empty() ? std::string("unknown") : changed);
    out.Add("faf.switches", values);
  }

  void CDesyncRecorder::SendDesyncTelemetry(
    const Sim& sim
  )
  {
    Impl& impl = *mImpl;
    if (impl.mDesyncs.empty() || !TelemetryApplies()) {
      return;
    }
    const SDesyncDumpRecord& first = impl.mDesyncs.front();
    const auto check = impl.mChecks.find(first.mBeat);
    if (check == impl.mChecks.end()) {
      return;
    }
    std::set<int> altered;
    {
      std::lock_guard<std::mutex> lock(sSharedMutex);
      altered = sOrdersAltered;
    }

    // One record per player whose hash differed from ours at the first mismatched beat.
    const SChecksumBeat& entry = check->second;
    std::size_t disagreeing = 0;
    for (const SChecksumReport& report : entry.mReports) {
      disagreeing += std::memcmp(&report.mReported, &entry.mOurs, sizeof(scfa::MD5Digest)) != 0 ? 1u : 0u;
    }
    CTelemetryAttributes common;
    AddGameAttributes(sim, common);
    common.Add("faf.desync.beat", static_cast<std::int64_t>(first.mBeat));
    common.Add(
      "faf.desync.last_agreed_beat",
      static_cast<std::int64_t>(impl.mLastAgreedBeat == INT_MIN ? -1 : impl.mLastAgreedBeat)
    );
    common.Add("faf.desync.delay_beats", static_cast<std::int64_t>(first.mDetectedAtBeat - first.mBeat));
    common.AddDouble("faf.game.time_s", first.mBeat * 0.1); // one beat is one 100 ms sim tick
    common.Add("faf.hash.local", std::string(entry.mOurs.ToString().c_str()));
    common.Add("faf.desync.players_disagreeing", static_cast<std::int64_t>(disagreeing));
    common.Add("faf.desync.players_reported", static_cast<std::int64_t>(entry.mReports.size()));
    common.Add("faf.fpu.x87_control", Printf("0x%04x", impl.mBeatFpu.mX87ControlWord));
    common.Add("faf.fpu.mxcsr", Printf("0x%08x", impl.mBeatFpu.mMxcsr));
    common.Add("faf.fpu.fpcr", Printf("0x%08llx", static_cast<unsigned long long>(impl.mBeatFpu.mFpcr)));

    std::vector<CTelemetryAttributes> records;
    for (const SChecksumReport& report : entry.mReports) {
      if (std::memcmp(&report.mReported, &entry.mOurs, sizeof(scfa::MD5Digest)) == 0) {
        continue;
      }
      CTelemetryAttributes record = common;
      int army = -1;
      if (report.mSource >= 0 && static_cast<std::size_t>(report.mSource) < sim.mCommandSources.size()) {
        const std::string name = sim.mCommandSources[static_cast<std::size_t>(report.mSource)].mName.c_str();
        for (const CArmyImpl* const candidate : sim.mArmiesList) {
          if (candidate != nullptr && name == candidate->mConstDat.mPlayerName.raw_data_unsafe()) {
            army = candidate->mConstDat.mArmyIndex;
            break;
          }
        }
      }
      record.Add("faf.army.remote", static_cast<std::int64_t>(army));
      record.Add("faf.source.remote", static_cast<std::int64_t>(report.mSource));
      record.Add("faf.hash.remote", std::string(report.mReported.ToString().c_str()));
      record.AddBool("faf.orders_altered", altered.contains(report.mSource));
      records.push_back(std::move(record));
    }

    // Sent from the recorder's thread after the dump is written, so its size is known.
    const bool upload = (impl.mKeepText || impl.mStateRing) && TELEMETRY_DumpUploadOn();
    std::string endpoint = telemetry_DumpEndpoint.c_str();
    while (!endpoint.empty() && endpoint.back() == '/') {
      endpoint.pop_back();
    }
    impl.Post(
      [records = std::move(records), path = impl.mDumpPath, gameId = impl.mDumpGameId, upload, endpoint]() mutable {
      std::error_code error;
      const std::uintmax_t size =
        path.empty() ? 0u : std::filesystem::file_size(DISK_PathFromText(path.c_str()), error);
      for (CTelemetryAttributes& record : records) {
        if (!path.empty() && !error) {
          record.Add("faf.dump.file", DISK_PathText(DISK_PathFromText(path.c_str()).filename()));
          record.Add("faf.dump.bytes", static_cast<std::int64_t>(size));
          if (upload) { // the name the dump endpoint gets in X-FAF-Dump, and where the receiver serves it
            const std::string name =
              DISK_PathText(DISK_PathFromText(path.c_str()).replace_extension(".tar.gz").filename());
            record.Add("faf.dump.upload", name);
            record.Add("faf.dump.url", endpoint + "/" + gameId + "/" + name);
          }
        }
        TELEMETRY_Send("faf.desync", 13, "WARN", record);
      }
    }
    );
  }

  void CDesyncRecorder::SendGameEnd(
    const Sim& sim
  )
  {
    const Impl& impl = *mImpl;
    if (!TelemetryApplies()) {
      return;
    }
    CTelemetryAttributes record;
    AddGameAttributes(sim, record);
    record.Add("faf.game.beats", static_cast<std::int64_t>(sim.mCurBeat));
    record.AddBool("faf.desync", !impl.mDesyncs.empty());
    record.Add("faf.desync.beat", static_cast<std::int64_t>(impl.mDesyncs.empty() ? -1 : impl.mDesyncs.front().mBeat));
    record.Add(
      "faf.desync.later_records", static_cast<std::int64_t>(impl.mDesyncs.empty() ? 0 : impl.mDesyncs.size() - 1u)
    );
    mImpl->Post([record = std::move(record)] {
      TELEMETRY_Send("faf.game.end", 9, "INFO", record);
    });
  }
} // namespace moho

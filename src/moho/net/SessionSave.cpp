// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (multiplayer saves, issue #575). See
// SessionSave.h and docs/playing/MULTIPLAYER_SAVES.md.

#include "SessionSave.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <limits>
#include <mutex>
#include <random>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include <zstd.h>
#include <zstd_errors.h>

#include "CClientBase.h"
#include "CClientManagerImpl.h"
#include "CMessage.h"
#include "CMessageStream.h"
#include "CNetClient.h"
#include "CRejoinFeed.h"
#include "EClientMsg.h"
#include "NetConVars.h"
#include "PeerFeatures.h"
#include "scfa/core/containers/ReadArchive.h"
#include "scfa/core/containers/WriteArchive.h"
#include "scfa/core/diagnostics/BuildInfo.h"
#include "scfa/core/memory/MemoryRefusal.h"
#include "scfa/core/utils/Global.h"
#include "scfa/core/utils/Logging.h"
#include "lua/LuaObject.h"
#include "moho/lua/CScrLuaBinder.h"
#include "moho/lua/CScrLuaInitForm.h"
#include "moho/lua/SCR_String.h"
#include "moho/misc/CSaveGameRequestImpl.h"
#include "moho/misc/ISaveRequest.h"
#include "moho/misc/LaunchInfoBase.h"
#include "moho/misc/SessionStartup.h"
#include "moho/misc/StartupHelpers.h"
#include "moho/serialization/SSavedGameHeader.h"
#include "moho/sim/CVFSImpl.h"
#include "moho/sim/CWldSession.h"
#include "moho/sim/EmbeddedSim.h"
#include "moho/sim/ISTIDriver.h"
#include "moho/sim/Sim.h"
#include "moho/sim/SimArchiveMode.h"
#include "moho/sim/SimDriver.h"
#include "moho/sim/SimKeyframe.h"
#include "moho/sim/UserArmy.h"
#include "moho/sim/WldSessionInfo.h"
#include "platform/LocalTime.h"
#include "platform/NumberText.h"
#include "platform/OpenFile.h"

namespace moho
{
  namespace
  {
    using Clock = std::chrono::steady_clock;

    /**
     * A client the game hasn't heard from for this long has lost its link, as FAF's Connectivity dialog counts it.
     */
    constexpr float kLostQuietMs = 5000.0f;
    /**
     * A voter waits this much past the vote's time for the asking player's word before giving up by itself.
     */
    constexpr int kVoterGraceSeconds = 10;

    constexpr char kFileMagic[8] = {'S', 'C', 'F', 'A', 'M', 'P', 'S', '1'};
    constexpr std::uint32_t kFileVersion = 1;
    constexpr int kZstdLevel = 3;

    enum class EPhase
    {
      Idle,
      Voting,
      Saving,
      Saved,
      Failed,
    };

    const char* PhaseName(
      const EPhase phase
    )
    {
      switch (phase) {
      case EPhase::Voting:
        return "voting";
      case EPhase::Saving:
        return "saving";
      case EPhase::Saved:
        return "saved";
      case EPhase::Failed:
        return "failed";
      case EPhase::Idle:
        break;
      }
      return "idle";
    }

    const char* EndText(
      const ESaveVoteEnd reason
    )
    {
      switch (reason) {
      case ESaveVoteEnd::Refused:
        return "A player said no.";
      case ESaveVoteEnd::TimedOut:
        return "Not every player answered in time.";
      case ESaveVoteEnd::VoterLeft:
        return "A player left during the vote.";
      case ESaveVoteEnd::AskerLeft:
        return "The player who asked left.";
      case ESaveVoteEnd::Failed:
        break;
      }
      return "The save couldn't be started.";
    }

    /**
     * Everything about the vote, under `sLock`. Lock order: the driver's lock, the client manager's, then this.
     */
    struct SVote
    {
      const CClientManagerImpl* manager{nullptr};
      EPhase phase{EPhase::Idle};
      std::uint32_t id{0};
      int initiator{-1};
      std::vector<int> voters;
      std::vector<std::int8_t> answers; // by client index: -1 none, 0 no, 1 yes
      Clock::time_point deadline{};
      bool commitSent{false};
      bool commitKnown{false};
      bool handedToDriver{false};
      std::int32_t dispatchBeat{0};
      std::array<std::uint8_t, 16> saveId{};
      std::int64_t unixTime{0};
      std::string text;
      std::string path;
      Clock::time_point lastLocalAsk{};
      bool askedBefore{false};
      /**
       * The asking player's own decisions, taken on the main thread.
       */
      bool wantEnd{false};
      ESaveVoteEnd endReason{ESaveVoteEnd::Failed};
      /**
       * Issue #580, "Save and rehost": the players who dropped out. Every player ejects them once all agree, and saves
       * at the beat where their game leaves them (the eject's agreed cut), before the sim hands their army away.
       */
      bool rehost{false};
      std::vector<int> dropped;
      /**
       * This player's yes to a rehost, kept back until this game has lost the dropped players too.
       */
      bool yesWaits{false};
    };

    /**
     * Set by the driver's check when the cut save was taken (issue #580): a cut that passes without it means the save
     * missed it.
     */
    std::atomic<bool> sCutTaken{false};

    std::mutex sLock;
    SVote sVote;

    /**
     * An answer that came before the question: the two travel over different links. The newest one per client.
     */
    struct SEarlyAnswer
    {
      std::uint32_t vote{0};
      std::int8_t answer{-1};
    };
    std::vector<SEarlyAnswer> sEarlyAnswers;

    [[nodiscard]] std::filesystem::path PathFromUtf8(
      const std::string& utf8
    )
    {
      return std::filesystem::path(std::u8string(utf8.begin(), utf8.end()));
    }

    [[nodiscard]] std::string Utf8FromPath(
      const std::filesystem::path& path
    )
    {
      const std::u8string text = path.u8string();
      return std::string(text.begin(), text.end());
    }

    [[nodiscard]] std::string DefaultFolder()
    {
      return gSessionSaveFolder != nullptr ? gSessionSaveFolder() : std::string("savegames");
    }

    [[nodiscard]] std::string BuildId()
    {
      return std::string(scfa::diag::BuildCommitShort()) + "/" + std::to_string(sizeof(void*) * 8u);
    }

    [[nodiscard]] std::shared_ptr<std::FILE> OpenScratchFile()
    {
      static std::atomic<int> sCount{0};
      std::error_code ignored;
      const std::filesystem::path path = std::filesystem::temp_directory_path(ignored) /
        ("scfa_mpsave_" + std::to_string(Clock::now().time_since_epoch().count()) + "_" +
         std::to_string(sCount.fetch_add(1)) + ".bin");
      std::FILE* const file = platform::OpenScratchFile(path);
      if (file == nullptr) {
        throw std::runtime_error("cannot write " + Utf8FromPath(path));
      }
      return std::shared_ptr<std::FILE>(file, SFileStarCloser{});
    }

    [[nodiscard]] std::vector<char> ReadWholeFile(
      std::FILE* const file
    )
    {
      std::fflush(file);
      std::fseek(file, 0, SEEK_END);
      const long size = std::ftell(file);
      std::fseek(file, 0, SEEK_SET);
      std::vector<char> bytes(size > 0 ? static_cast<std::size_t>(size) : 0u);
      if (!bytes.empty() && std::fread(bytes.data(), bytes.size(), 1u, file) != 1u) {
        bytes.clear();
      }
      return bytes;
    }

    /**
     * `raw` packed with zstd, or empty on failure.
     */
    [[nodiscard]] std::vector<char> Pack(
      const std::vector<char>& raw
    )
    {
      std::vector<char> packed(ZSTD_compressBound(raw.size()));
      const std::size_t size = ZSTD_compress(packed.data(), packed.size(), raw.data(), raw.size(), kZstdLevel);
      if (ZSTD_isError(size) != 0u) {
        return {};
      }
      packed.resize(size);
      return packed;
    }

    class CByteWriter
    {
    public:
      void U8(
        const std::uint8_t v
      )
      {
        mBytes.push_back(static_cast<char>(v));
      }
      void U32(
        const std::uint32_t v
      )
      {
        Raw(&v, sizeof(v));
      }
      void I32(
        const std::int32_t v
      )
      {
        Raw(&v, sizeof(v));
      }
      void I64(
        const std::int64_t v
      )
      {
        Raw(&v, sizeof(v));
      }
      void U64(
        const std::uint64_t v
      )
      {
        Raw(&v, sizeof(v));
      }
      void Str(
        const std::string& s
      )
      {
        U32(static_cast<std::uint32_t>(s.size()));
        Raw(s.data(), s.size());
      }
      void Raw(
        const void* const p,
        const std::size_t n
      )
      {
        const char* const c = static_cast<const char*>(p);
        mBytes.insert(mBytes.end(), c, c + n);
      }
      [[nodiscard]] const std::vector<char>& Bytes() const
      {
        return mBytes;
      }

    private:
      std::vector<char> mBytes;
    };

    class CByteReader
    {
    public:
      CByteReader(
        const char* const p,
        const std::size_t n
      )
        : mP(p)
        , mN(n)
      {}
      bool Raw(
        void* const out,
        const std::size_t n
      )
      {
        if (mN - mAt < n) {
          mOk = false;
          return false;
        }
        std::memcpy(out, mP + mAt, n);
        mAt += n;
        return true;
      }
      template <class T>
      T Get()
      {
        T v{};
        (void)Raw(&v, sizeof(v));
        return v;
      }
      std::string Str()
      {
        const auto n = Get<std::uint32_t>();
        if (!mOk || n > mN - mAt) {
          mOk = false;
          return {};
        }
        std::string s(mP + mAt, n);
        mAt += n;
        return s;
      }
      [[nodiscard]] bool Ok() const
      {
        return mOk;
      }

    private:
      const char* mP;
      std::size_t mN;
      std::size_t mAt{0};
      bool mOk{true};
    };

    void WriteInfo(
      CByteWriter& w,
      const SMultiplayerSaveInfo& info
    )
    {
      w.Raw(info.saveId.data(), info.saveId.size());
      w.U32(info.dispatchBeat);
      w.U32(info.simBeat);
      w.U32(info.gameTick);
      w.Raw(info.checksum.data(), info.checksum.size());
      w.U32(info.checksumBeat);
      w.Str(info.build);
      w.I64(info.unixTime);
      w.Str(info.map);
      w.Str(info.sessionName);
      w.Str(info.localPlayer);
      w.U32(static_cast<std::uint32_t>(info.players.size()));
      for (const SMultiplayerSavePlayer& player : info.players) {
        w.Str(player.name);
        w.I32(player.ownerId);
        w.I32(player.army);
        w.I32(player.sourceIndex);
        w.U8(player.connected ? 1u : 0u);
      }
    }

    [[nodiscard]] bool ReadInfoBytes(
      CByteReader& r,
      SMultiplayerSaveInfo& info
    )
    {
      (void)r.Raw(info.saveId.data(), info.saveId.size());
      info.dispatchBeat = r.Get<std::uint32_t>();
      info.simBeat = r.Get<std::uint32_t>();
      info.gameTick = r.Get<std::uint32_t>();
      (void)r.Raw(info.checksum.data(), info.checksum.size());
      info.checksumBeat = r.Get<std::uint32_t>();
      info.build = r.Str();
      info.unixTime = r.Get<std::int64_t>();
      info.map = r.Str();
      info.sessionName = r.Str();
      info.localPlayer = r.Str();
      const auto count = r.Get<std::uint32_t>();
      if (!r.Ok() || count > 256u) {
        return false;
      }
      info.players.resize(count);
      for (SMultiplayerSavePlayer& player : info.players) {
        player.name = r.Str();
        player.ownerId = r.Get<std::int32_t>();
        player.army = r.Get<std::int32_t>();
        player.sourceIndex = r.Get<std::int32_t>();
        player.connected = r.Get<std::uint8_t>() != 0u;
        // Both are indices into this game's lists, or -1 for none; no game has more than 255 of either.
        if (player.army < -1 || player.army >= 255 || player.sourceIndex < -1 || player.sourceIndex >= 255) {
          return false;
        }
      }
      return r.Ok();
    }

    [[nodiscard]] std::string HexId(
      const std::array<std::uint8_t, 16>& id
    )
    {
      static constexpr char kHex[] = "0123456789abcdef";
      std::string out;
      for (const std::uint8_t b : id) {
        out.push_back(kHex[b >> 4]);
        out.push_back(kHex[b & 15u]);
      }
      return out;
    }

    /**
     * A file name from the map's and the time, safe on every system.
     */
    [[nodiscard]] std::string FileStem(
      const SMultiplayerSaveInfo& info
    )
    {
      auto safe = [](std::string text) {
        for (char& c : text) {
          const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
          if (!ok) {
            c = '_';
          }
        }
        return text;
      };
      std::string map = info.map;
      const std::size_t slash = map.find_last_of("/\\");
      if (slash != std::string::npos) {
        map = map.substr(slash + 1);
      }
      const std::size_t dot = map.find('.');
      if (dot != std::string::npos) {
        map = map.substr(0, dot);
      }
      map = safe(map);
      // The time can come from another player. One the calendar can't hold leaves `tm` fields that strftime ends the
      // process over.
      constexpr std::int64_t kYear3000 = 32503680000;
      const std::time_t when =
        info.unixTime >= 0 && info.unixTime < kYear3000 ? static_cast<std::time_t>(info.unixTime) : std::time_t{0};
      std::tm first{};
      first.tm_year = 70;
      first.tm_mday = 1;
      const std::tm local = platform::LocalTime(when).value_or(first);
      char stamp[32]{};
      std::strftime(stamp, sizeof(stamp), "%Y-%m-%d_%H-%M", &local);
      return std::string("MP_") + stamp + "_" + map + "_" + HexId(info.saveId).substr(0, 8) + "_" +
        safe(info.localPlayer);
    }

    [[nodiscard]] bool ClientLost(
      CClientBase& client,
      const CClientManagerImpl& manager
    )
    {
      if (client.mEjected || client.mEjectPending) {
        return true;
      }
      return &client != manager.mLocalClient && client.GetStatusMetricB() > kLostQuietMs;
    }

    [[nodiscard]] bool ArmyHasSource(
      const SSessionSaveArmy& army,
      const std::uint32_t source
    )
    {
      return std::find(army.sources.begin(), army.sources.end(), source) != army.sources.end();
    }

    /**
     * Players with an army still in the game and a live link, by client index. Main thread, under the manager's lock.
     */
    [[nodiscard]] std::vector<int> ActiveVoters(
      CClientManagerImpl& manager,
      const SSessionSaveWorld& world
    )
    {
      std::vector<int> voters;
      const std::size_t sources = world.launch != nullptr ? world.launch->mCommandSources.mSrcs.size() : 0u;
      for (CClientBase* const client : manager.mClients) {
        if (client == nullptr || ClientLost(*client, manager)) {
          continue;
        }
        bool active = false;
        for (std::size_t source = 0; source < sources && !active; ++source) {
          const auto s = static_cast<std::uint32_t>(source);
          if (!client->mValidCommandSources.Contains(s)) {
            continue;
          }
          if (world.armies.empty()) {
            active = true;
          }
          for (const SSessionSaveArmy& army : world.armies) {
            if (!army.outOfGame && ArmyHasSource(army, s)) {
              active = true;
            }
          }
        }
        if (active) {
          voters.push_back(client->GetIndex());
        }
      }
      return voters;
    }

    /**
     * What ActiveVoters saw, for a log line when the local player isn't among the voters. Under the manager's lock.
     */
    void LogVoterView(
      CClientManagerImpl& manager,
      const SSessionSaveWorld& world,
      const int local
    )
    {
      const std::size_t sources = world.launch != nullptr ? world.launch->mCommandSources.mSrcs.size() : 0u;
      std::string text = "SAVE: voters as seen: local client " + std::to_string(local) + ", " +
        std::to_string(sources) + " command sources; clients";
      for (CClientBase* const client : manager.mClients) {
        if (client == nullptr) {
          continue;
        }
        text += " [" + std::to_string(client->GetIndex()) + (ClientLost(*client, manager) ? " lost" : "") + ":";
        for (std::size_t source = 0; source < 64u; ++source) {
          if (client->mValidCommandSources.Contains(static_cast<std::uint32_t>(source))) {
            text += " " + std::to_string(source);
          }
        }
        text += "]";
      }
      text += "; armies";
      for (const SSessionSaveArmy& army : world.armies) {
        text += army.outOfGame ? " [out:" : " [";
        for (const std::uint32_t source : army.sources) {
          text += " " + std::to_string(source);
        }
        text += "]";
      }
      scfa::Logf("%s", text.c_str());
    }

    /**
     * Players who dropped out of the game but haven't been ejected yet, with an army still in it (issue #580). Under
     * the manager's lock.
     */
    [[nodiscard]] std::vector<int> DroppedPlayers(
      CClientManagerImpl& manager,
      const SSessionSaveWorld& world
    )
    {
      std::vector<int> dropped;
      const std::size_t sources = world.launch != nullptr ? world.launch->mCommandSources.mSrcs.size() : 0u;
      for (CClientBase* const client : manager.mClients) {
        if (client == nullptr || client->mEjected || client == manager.mLocalClient || !ClientLost(*client, manager)) {
          continue;
        }
        bool hasArmy = false;
        for (std::size_t source = 0; source < sources && !hasArmy; ++source) {
          const auto s = static_cast<std::uint32_t>(source);
          if (!client->mValidCommandSources.Contains(s)) {
            continue;
          }
          hasArmy = world.armies.empty();
          for (const SSessionSaveArmy& army : world.armies) {
            hasArmy = hasArmy || (!army.outOfGame && ArmyHasSource(army, s));
          }
        }
        if (hasArmy) {
          dropped.push_back(client->GetIndex());
        }
      }
      return dropped;
    }

    /**
     * The save's players: one per command source of the launch.
     */
    [[nodiscard]] std::vector<SMultiplayerSavePlayer> SavePlayers(
      CClientManagerImpl& manager,
      const SSessionSaveWorld& world
    )
    {
      std::vector<SMultiplayerSavePlayer> players;
      if (world.launch == nullptr) {
        return players;
      }
      for (std::size_t source = 0; source < world.launch->mCommandSources.mSrcs.size(); ++source) {
        const SSTICommandSource& src = world.launch->mCommandSources.mSrcs[source];
        SMultiplayerSavePlayer player;
        player.name = src.mName.c_str();
        player.sourceIndex = static_cast<std::int32_t>(source);
        player.connected = false;
        for (CClientBase* const client : manager.mClients) {
          if (client != nullptr && static_cast<std::uint32_t>(client->GetIndex()) == src.mIndex) {
            player.ownerId = client->GetOwnerId();
            player.connected = !ClientLost(*client, manager);
          }
        }
        for (std::size_t army = 0; army < world.armies.size(); ++army) {
          if (ArmyHasSource(world.armies[army], static_cast<std::uint32_t>(source))) {
            player.army = static_cast<std::int32_t>(army);
            break;
          }
        }
        players.push_back(std::move(player));
      }
      return players;
    }

    template <class Fill>
    void SendToPeers(
      CClientManagerImpl& manager,
      const EPeerMessageKind kind,
      Fill&& fill
    )
    {
      for (CClientBase* const client : manager.mClients) {
        auto* const peer = dynamic_cast<CNetClient*>(client);
        if (peer == nullptr || peer->mEjected) {
          continue;
        }
        CMessage message(EClientMsg::CLIMSG_PeerFeatures);
        CMessageStream stream(message);
        stream.Write(std::to_underlying(kind));
        fill(stream);
        peer->Process(message);
      }
    }

    [[nodiscard]] int LocalIndex(
      const CClientManagerImpl& manager
    )
    {
      return manager.mLocalClient != nullptr ? manager.mLocalClient->GetIndex() : -1;
    }

    void ResetLocked(
      const CClientManagerImpl* const manager
    )
    {
      const Clock::time_point lastAsk = sVote.lastLocalAsk;
      const bool askedBefore = sVote.askedBefore && sVote.manager == manager;
      if (sVote.manager != manager) {
        sEarlyAnswers.clear();
      }
      sVote = SVote{};
      sVote.manager = manager;
      sVote.lastLocalAsk = lastAsk;
      sVote.askedBefore = askedBefore;
    }

    /**
     * Ends the vote here with `reason`. Under `sLock`.
     */
    void FailLocked(
      const std::string& text
    )
    {
      sVote.phase = EPhase::Failed;
      sVote.text = text;
      sVote.commitKnown = false;
      sVote.handedToDriver = false;
      scfa::Logf("SAVE: multiplayer save vote %u ended: %s", sVote.id, text.c_str());
    }

    [[nodiscard]] bool AllAgreedLocked()
    {
      for (const int voter : sVote.voters) {
        if (voter < 0 || static_cast<std::size_t>(voter) >= sVote.answers.size() || sVote.answers[voter] != 1) {
          return false;
        }
      }
      return true;
    }

    [[nodiscard]] bool AnyRefusedLocked()
    {
      for (const int voter : sVote.voters) {
        if (voter >= 0 && static_cast<std::size_t>(voter) < sVote.answers.size() && sVote.answers[voter] == 0) {
          return true;
        }
      }
      return false;
    }

    /**
     * Writes the sim into a scratch file between beats, on the sim's thread, as rejoin's keyframe request does, and
     * then the save file on the main thread (`CSimDriver::Dispatch`).
     */
    class CMultiplayerSaveRequest final : public ISaveRequest
    {
    public:
      CMultiplayerSaveRequest(
        const Sim& sim,
        SMultiplayerSaveInfo info,
        std::vector<char> header,
        std::string folder,
        SaveDoneFn done
      )
        : mSim(sim)
        , mInfo(std::move(info))
        , mHeader(std::move(header))
        , mFolder(std::move(folder))
        , mDone(std::move(done))
      {}

      scfa::WriteArchive* GetArchive() override
      {
        mStart = Clock::now();
        gSimExactSaveCount.fetch_add(1u);
        gSimExactArchive.store(true);
        mFile = OpenScratchFile();
        SSimKeyframeHeader header{};
        SIM_CaptureKeyframeHeader(mSim, header);
        mInfo.simBeat = header.beat;
        mInfo.gameTick = header.tick;
        // A multiplayer game checks every sim_ChecksumPeriod beats and stores zeros in between (Sim::Sync), so the
        // save keeps the newest beat that has one: the same on every player's copy.
        for (std::uint32_t back = 1u; back <= 127u && back <= header.beat; ++back) {
          const std::uint32_t beat = header.beat - back;
          const scfa::MD5Digest& hash = header.hashes[beat % 128u];
          static constexpr std::array<std::uint8_t, sizeof(scfa::MD5Digest)> kZero{};
          if (std::memcmp(&hash, kZero.data(), kZero.size()) != 0) {
            std::memcpy(mInfo.checksum.data(), &hash, mInfo.checksum.size());
            mInfo.checksumBeat = beat;
            break;
          }
        }
        if (!SIM_WriteKeyframeHeader(mFile.get(), header)) {
          throw std::runtime_error("cannot write the save's header");
        }
        // Issue #608: the replay so far, cut where this save is. The decoder writes each beat's commands to the
        // recording as it dispatches them, on this thread, and the save is taken between two beats, so the copy
        // holds exactly the beats before the saved one: the sim counts from 1, so a save at beat S follows S - 1
        // dispatched beats (a restore sets gSimBeatOrigin to S - 1). A restored game writes it first and its replay
        // plays from the start of the game.
        int beats = 0;
        mReplay.clear();
        if (REJOIN_CopyRecording(mReplay, beats)) {
          if (beats < 0 || static_cast<std::uint32_t>(beats) + 1u != header.beat) {
            scfa::Logf(
              "SAVE: the replay so far holds %d beats but the save is at beat %u; the save keeps no replay",
              beats,
              header.beat
            );
            mReplay.clear();
          } else {
            mReplayBeats = static_cast<std::uint32_t>(beats);
          }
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

        std::string failure;
        std::string path;
        if (!data.useSuggestedName || mFile.get() == nullptr) {
          failure = std::string("The save failed: ") + data.saveName.c_str();
        } else {
          try {
            path = WriteFile();
          } catch (const std::exception& error) {
            failure = std::string("The save failed: ") + error.what();
          }
        }
        mFile.reset();

        if (!failure.empty()) {
          scfa::Warnf("SAVE: %s", failure.c_str());
        }
        if (mDone) {
          try {
            mDone(failure.empty(), failure.empty() ? path : failure);
          } catch (const std::exception& error) {
            scfa::Warnf("SAVE: the save's completion failed: %s", error.what());
          }
        }
        delete this;
      }

    private:
      ~CMultiplayerSaveRequest()
      {
        delete mArchive;
      }

      [[nodiscard]] std::string WriteFile()
      {
        const std::vector<char> raw = ReadWholeFile(mFile.get());
        if (raw.empty()) {
          throw std::runtime_error("the game wrote nothing");
        }
        const std::vector<char> packedGame = Pack(raw);
        const std::vector<char> packedHeader = Pack(mHeader);
        if (packedGame.empty() || packedHeader.empty()) {
          throw std::runtime_error("packing failed");
        }

        CByteWriter info;
        WriteInfo(info, mInfo);

        const std::string folder = mFolder.empty() ? DefaultFolder() : mFolder;
        std::error_code made;
        std::filesystem::create_directories(PathFromUtf8(folder), made);
        const std::filesystem::path target =
          PathFromUtf8(folder) / PathFromUtf8(FileStem(mInfo) + kMultiplayerSaveExtension);
        std::filesystem::path temp = target;
        temp += ".NEW";

        std::FILE* const raw_file = platform::OpenFile(temp, "wb");
        if (raw_file == nullptr) {
          throw std::runtime_error("cannot write " + Utf8FromPath(temp));
        }
        std::shared_ptr<std::FILE> file(raw_file, SFileStarCloser{});

        CByteWriter out;
        out.Raw(kFileMagic, sizeof(kFileMagic));
        out.U32(kFileVersion);
        out.U32(static_cast<std::uint32_t>(info.Bytes().size()));
        out.Raw(info.Bytes().data(), info.Bytes().size());
        out.U64(mHeader.size());
        out.U64(packedHeader.size());
        out.Raw(packedHeader.data(), packedHeader.size());
        out.U64(raw.size());
        out.U64(packedGame.size());
        const std::vector<char>& head = out.Bytes();
        if (
          std::fwrite(head.data(), head.size(), 1u, file.get()) != 1u ||
          std::fwrite(packedGame.data(), packedGame.size(), 1u, file.get()) != 1u
        ) {
          throw std::runtime_error("cannot write " + Utf8FromPath(temp));
        }
        // Issue #608: the replay so far, after the game. A save without it ends here, and its restored game isn't
        // recorded.
        if (!mReplay.empty()) {
          const std::vector<char> packedReplay = Pack(mReplay);
          if (packedReplay.empty()) {
            throw std::runtime_error("packing the replay failed");
          }
          CByteWriter replayHead;
          replayHead.U64(mReplay.size());
          replayHead.U64(packedReplay.size());
          replayHead.U32(mReplayBeats);
          if (
            std::fwrite(replayHead.Bytes().data(), replayHead.Bytes().size(), 1u, file.get()) != 1u ||
            std::fwrite(packedReplay.data(), packedReplay.size(), 1u, file.get()) != 1u
          ) {
            throw std::runtime_error("cannot write " + Utf8FromPath(temp));
          }
          scfa::Logf(
            "SAVE: the save keeps the replay so far: %u beats, %zu bytes, %zu packed",
            mReplayBeats,
            mReplay.size(),
            packedReplay.size()
          );
        }
        if (std::fflush(file.get()) != 0) {
          throw std::runtime_error("cannot write " + Utf8FromPath(temp));
        }
        file.reset();

        std::error_code renamed;
        std::filesystem::rename(temp, target, renamed);
        if (renamed) {
          throw std::runtime_error("failed rename " + Utf8FromPath(temp) + ": " + renamed.message());
        }
        DISK_InvalidateFileLookups();

        scfa::Logf(
          "SAVE: multiplayer save %s at beat %u, checksum %s of beat %u: %zu bytes, %zu packed, %.1f s, to %s",
          HexId(mInfo.saveId).c_str(),
          mInfo.simBeat,
          HexId(mInfo.checksum).c_str(),
          mInfo.checksumBeat,
          raw.size(),
          packedGame.size(),
          std::chrono::duration<double>(Clock::now() - mStart).count(),
          Utf8FromPath(target).c_str()
        );
        return Utf8FromPath(target);
      }

      const Sim& mSim;
      SMultiplayerSaveInfo mInfo;
      std::vector<char> mHeader;
      std::string mFolder;
      SaveDoneFn mDone;
      Clock::time_point mStart{};
      std::shared_ptr<std::FILE> mFile;
      scfa::WriteArchive* mArchive = nullptr;
      std::vector<char> mReplay; // the replay so far (issue #608); empty when this game keeps none
      std::uint32_t mReplayBeats = 0;
    };

    /**
     * A save header (launch info, scenario, army names) as archive bytes. Main thread.
     */
    [[nodiscard]] std::vector<char> HeaderBytes(
      const SSavedGameHeader& header
    )
    {
      const std::shared_ptr<std::FILE> file = OpenScratchFile();
      {
        std::unique_ptr<scfa::WriteArchive> archive(scfa::CreateBinaryWriteArchive(file));
        const scfa::RRef owner{nullptr, nullptr};
        archive->Write(SSavedGameHeader::StaticGetClass(), &header, owner);
        archive->EndSection(false);
      }
      return ReadWholeFile(file.get());
    }

    [[nodiscard]] bool SaveAvailable(
      CClientManagerImpl& manager,
      std::string* const why
    )
    {
      if (net_SessionSave == 0 || net_PeerFeatures == 0 || manager.mPeerFeatures == nullptr) {
        if (why != nullptr) {
          *why = "Multiplayer saves are off in this game.";
        }
        return false;
      }
      if (!manager.mPeerFeatures->EveryoneSupports(manager, EPeerFeature::SessionSave)) {
        if (why != nullptr) {
          *why = "Every player's game has to support multiplayer saves.";
        }
        return false;
      }
      return true;
    }

    /**
     * The running game as the vote sees it; false when there is none.
     */
    [[nodiscard]] bool CurrentWorld(
      SSessionSaveWorld& world
    )
    {
      const auto fill = SIM_OnEmbeddedRunner() ? gSessionSaveEmbeddedWorld : gSessionSaveWorld;
      return fill != nullptr && fill(world) && world.driver != nullptr && world.manager != nullptr;
    }

    /**
     * Asks every active player to agree to a save. Main thread.
     */
    bool RequestVote(
      std::string& why,
      const bool rehost = false
    )
    {
      SSessionSaveWorld world;
      if (!CurrentWorld(world) || world.manager->mClients.size() <= 1u) {
        why = "No multiplayer game is running.";
        return false;
      }
      CClientManagerImpl& manager = *world.manager;
      std::scoped_lock managerLock(manager.mLock);
      if (!SaveAvailable(manager, &why)) {
        return false;
      }
      std::scoped_lock lock(sLock);
      if (sVote.manager != &manager) {
        ResetLocked(&manager);
      }
      const auto now = Clock::now();
      const int local = LocalIndex(manager);
      const std::vector<int> voters = ActiveVoters(manager, world);
      if (sVote.phase == EPhase::Voting || sVote.phase == EPhase::Saving) {
        why = "A save vote is already running.";
        return false;
      }
      if (sVote.askedBefore && now - sVote.lastLocalAsk < std::chrono::seconds(kSaveVoteCooldownSeconds)) {
        why = "Wait a little before asking again.";
        return false;
      }
      if (local < 0 || std::find(voters.begin(), voters.end(), local) == voters.end()) {
        why = "Only a player still in the game can ask for a save.";
        LogVoterView(manager, world, local);
        return false;
      }
      if (voters.size() > 255u) {
        why = "Too many players.";
        return false;
      }
      std::vector<int> dropped;
      if (rehost) {
        dropped = DroppedPlayers(manager, world);
        if (dropped.empty()) {
          why = "Nobody has dropped out of the game.";
          return false;
        }
      }
      ResetLocked(&manager);
      sVote.rehost = rehost;
      sVote.dropped = dropped;
      std::random_device random;
      sVote.id = static_cast<std::uint32_t>(random()) | 1u;
      sVote.phase = EPhase::Voting;
      sVote.initiator = local;
      sVote.voters = voters;
      sVote.answers.assign(manager.mClients.size(), -1);
      sVote.answers[static_cast<std::size_t>(local)] = 1;
      sVote.deadline = now + std::chrono::seconds(kSaveVoteSeconds);
      sVote.lastLocalAsk = now;
      sVote.askedBefore = true;
      sVote.text = "Waiting for every player to agree...";
      const std::uint32_t vote = sVote.id;
      SendToPeers(manager, EPeerMessageKind::SaveVoteAsk, [&](CMessageStream& stream) {
        stream.Write(vote);
        stream.Write(static_cast<std::uint8_t>(local));
        stream.Write(static_cast<std::uint8_t>(voters.size()));
        for (const int voter : voters) {
          stream.Write(static_cast<std::uint8_t>(voter));
        }
        stream.Write(static_cast<std::uint8_t>(rehost ? 1u : 0u));
        stream.Write(static_cast<std::uint8_t>(dropped.size()));
        for (const int index : dropped) {
          stream.Write(static_cast<std::uint8_t>(index));
        }
      });
      if (rehost) {
        sVote.text = "Waiting for every player to agree to save and rehost...";
      }
      scfa::Logf(
        "SAVE: asked to save the game%s (vote %u, %zu voters, %zu dropped)",
        rehost ? " and rehost" : "",
        vote,
        voters.size(),
        dropped.size()
      );
      return true;
    }

    /**
     * Whether every player the vote names as dropped is one this game has lost too.
     */
    [[nodiscard]] bool LostDroppedLocked(
      CClientManagerImpl& manager,
      const SSessionSaveWorld& world
    )
    {
      const std::vector<int> lost = DroppedPlayers(manager, world);
      return std::ranges::all_of(sVote.dropped, [&lost](const int index) {
        return std::ranges::find(lost, index) != lost.end();
      });
    }

    void SendAnswerLocked(
      CClientManagerImpl& manager,
      const bool yes
    )
    {
      const std::uint32_t vote = sVote.id;
      SendToPeers(manager, EPeerMessageKind::SaveVoteAnswer, [&](CMessageStream& stream) {
        stream.Write(vote);
        stream.Write(static_cast<std::uint8_t>(yes ? 1u : 0u));
      });
      scfa::Logf("SAVE: answered %s to vote %u", yes ? "yes" : "no", vote);
    }

    /**
     * The asking player says everyone agreed: goes on to save, fails the vote or leaves it for the next frame. Under
     * the manager's lock and `sLock`.
     */
    void CheckCommitLocked(
      const CSimDriver& driver,
      CClientManagerImpl& manager,
      const SSessionSaveWorld& world
    )
    {
      SSaveCommitView view;
      view.local = LocalIndex(manager);
      view.initiator = sVote.initiator;
      view.voters = sVote.voters;
      view.answers = sVote.answers;
      view.active = ActiveVoters(manager, world);
      view.rehost = sVote.rehost;
      view.dropped = sVote.dropped;
      view.lost = DroppedPlayers(manager, world);
      ESaveCommitCheck check = SESSIONSAVE_CheckCommit(view);
      // A beat the game never reaches would keep every later vote waiting.
      const std::int64_t ahead = static_cast<std::int64_t>(sVote.dispatchBeat) - driver.DiagDispatchBeat();
      if (!sVote.rehost && (sVote.dispatchBeat < 0 || ahead > kSaveCommitMaxAheadBeats)) {
        check = ESaveCommitCheck::Refuse;
      }
      if (check == ESaveCommitCheck::Refuse) {
        FailLocked("The player who asked went on without everyone's yes, so this game didn't.");
      } else if (check == ESaveCommitCheck::Go) {
        sVote.phase = EPhase::Saving;
        sVote.text = "Saving the game...";
        scfa::Logf("SAVE: everyone agreed; saving after beat %d", sVote.dispatchBeat);
      }
    }

    /**
     * This player's answer to the running vote. Main thread.
     */
    void AnswerVote(
      const bool yes
    )
    {
      SSessionSaveWorld world;
      if (!CurrentWorld(world)) {
        return;
      }
      CClientManagerImpl& manager = *world.manager;
      std::scoped_lock managerLock(manager.mLock);
      std::scoped_lock lock(sLock);
      const int local = LocalIndex(manager);
      if (
        sVote.manager != &manager || sVote.phase != EPhase::Voting || local < 0 ||
        static_cast<std::size_t>(local) >= sVote.answers.size() || sVote.answers[local] != -1 ||
        std::find(sVote.voters.begin(), sVote.voters.end(), local) == sVote.voters.end()
      ) {
        return;
      }
      sVote.answers[static_cast<std::size_t>(local)] = yes ? 1 : 0;
      if (yes && sVote.rehost && !LostDroppedLocked(manager, world)) {
        sVote.yesWaits = true;
        scfa::Logf("SAVE: yes to vote %u waits until this game has lost the dropped players too", sVote.id);
        return;
      }
      SendAnswerLocked(manager, yes);
      if (sVote.initiator == local && !yes) {
        sVote.wantEnd = true;
        sVote.endReason = ESaveVoteEnd::Refused;
      }
    }

    /**
     * Test switches (net_SessionSaveTestAsk, net_SessionSaveTestAnswer): scenarios can't click. Main thread.
     */
    void RunTestSwitches(
      CSimDriver& driver
    )
    {
      static bool sAsked = false;
      static const CSimDriver* sAskedIn = nullptr;
      if (sAskedIn != &driver) {
        sAskedIn = &driver;
        sAsked = false;
      }
      if (net_SessionSaveTestAsk > 0 && !sAsked && driver.DiagDispatchBeat() >= net_SessionSaveTestAsk) {
        sAsked = true;
        std::string why;
        if (!RequestVote(why)) {
          scfa::Warnf("SAVE: test ask refused: %s", why.c_str());
        }
      }
      // Save and rehost (#580): asks once, as soon as another player has dropped out.
      static bool sAskedRehost = false;
      if (sAskedIn == &driver && net_SessionSaveTestRehost == 1 && !sAskedRehost) {
        SSessionSaveWorld world;
        bool dropped = false;
        if (CurrentWorld(world)) {
          std::scoped_lock managerLock(world.manager->mLock);
          dropped = !DroppedPlayers(*world.manager, world).empty();
        }
        if (dropped) {
          sAskedRehost = true;
          std::string why;
          if (!RequestVote(why, true)) {
            scfa::Warnf("SAVE: test save-and-rehost ask refused: %s", why.c_str());
          }
        }
      }
      if (net_SessionSaveTestAnswer == 0 || net_SessionSaveTestAnswer == 1) {
        bool pending = false;
        {
          std::scoped_lock lock(sLock);
          pending = sVote.phase == EPhase::Voting && sVote.answers.size() > 0u;
        }
        if (pending) {
          AnswerVote(net_SessionSaveTestAnswer == 1);
        }
      }
    }
  } // namespace

  ESaveCommitCheck SESSIONSAVE_CheckCommit(
    const SSaveCommitView& view
  )
  {
    const auto has = [](const std::vector<int>& list, const int index) {
      return std::find(list.begin(), list.end(), index) != list.end();
    };
    const auto answer = [&](const int index) {
      return index >= 0 && static_cast<std::size_t>(index) < view.answers.size() ? view.answers[index]
                                                                                 : std::int8_t{-1};
    };
    if (view.voters.empty() || !has(view.voters, view.initiator)) {
      return ESaveCommitCheck::Refuse;
    }
    // This player's own word is never late.
    if ((has(view.voters, view.local) || has(view.active, view.local)) && answer(view.local) != 1) {
      return ESaveCommitCheck::Refuse;
    }
    if (view.rehost && (view.dropped.empty() || has(view.dropped, view.local) || has(view.dropped, view.initiator))) {
      return ESaveCommitCheck::Refuse;
    }
    bool wait = false;
    for (const int voter : view.voters) {
      if (answer(voter) == 0) {
        return ESaveCommitCheck::Refuse;
      }
      wait = wait || answer(voter) != 1;
    }
    for (const int index : view.active) {
      wait = wait || !has(view.voters, index);
    }
    if (view.rehost) {
      for (const int index : view.dropped) {
        wait = wait || !has(view.lost, index);
      }
    }
    return wait ? ESaveCommitCheck::Wait : ESaveCommitCheck::Go;
  }

  bool SESSIONSAVE_ReadInfo(
    const std::string& path,
    SMultiplayerSaveInfo& out
  )
  {
    std::FILE* const raw = platform::OpenFile(PathFromUtf8(path), "rb");
    if (raw == nullptr) {
      return false;
    }
    std::shared_ptr<std::FILE> file(raw, SFileStarCloser{});
    char magic[8]{};
    std::uint32_t version = 0;
    std::uint32_t infoBytes = 0;
    if (
      std::fread(magic, sizeof(magic), 1u, raw) != 1u || std::memcmp(magic, kFileMagic, sizeof(magic)) != 0 ||
      std::fread(&version, sizeof(version), 1u, raw) != 1u || version != kFileVersion ||
      std::fread(&infoBytes, sizeof(infoBytes), 1u, raw) != 1u || infoBytes > (1u << 20)
    ) {
      return false;
    }
    std::vector<char> bytes(infoBytes);
    if (infoBytes != 0u && std::fread(bytes.data(), bytes.size(), 1u, raw) != 1u) {
      return false;
    }
    CByteReader reader(bytes.data(), bytes.size());
    return ReadInfoBytes(reader, out);
  }

  void SESSIONSAVE_HandlePeerMessage(
    CClientManagerImpl& manager,
    CNetClient& peer,
    const char* const payload,
    const std::size_t size
  )
  {
    if (size < 5u) {
      return;
    }
    const auto kind = static_cast<EPeerMessageKind>(payload[0]);
    std::uint32_t vote = 0;
    std::memcpy(&vote, payload + 1, sizeof(vote));
    const int from = peer.GetIndex();
    const int local = LocalIndex(manager);

    std::scoped_lock lock(sLock);
    if (sVote.manager != &manager) {
      ResetLocked(&manager);
    }

    switch (kind) {
    case EPeerMessageKind::SaveVoteAsk: {
      if (size < 7u) {
        return;
      }
      const auto initiator = static_cast<int>(static_cast<std::uint8_t>(payload[5]));
      const auto count = static_cast<std::size_t>(static_cast<std::uint8_t>(payload[6]));
      if (initiator != from || size < 7u + count) {
        return;
      }
      // Two players asking at once: the lower client index wins, on every machine alike.
      const bool running = sVote.phase == EPhase::Voting || sVote.phase == EPhase::Saving;
      // The running vote asked again would forget the answers it has.
      if (running && (sVote.id == vote || sVote.initiator <= initiator || sVote.phase == EPhase::Saving)) {
        return;
      }
      ResetLocked(&manager);
      sVote.phase = EPhase::Voting;
      sVote.id = vote;
      sVote.initiator = initiator;
      sVote.answers.assign(manager.mClients.size(), -1);
      for (std::size_t i = 0; i < count; ++i) {
        sVote.voters.push_back(static_cast<std::uint8_t>(payload[7 + i]));
      }
      for (std::size_t i = 0; i < sEarlyAnswers.size() && i < sVote.answers.size(); ++i) {
        if (sEarlyAnswers[i].vote == vote && static_cast<int>(i) != local) {
          sVote.answers[i] = sEarlyAnswers[i].answer;
        }
      }
      if (static_cast<std::size_t>(initiator) < sVote.answers.size()) {
        sVote.answers[initiator] = 1;
      }
      // After the voters: flags (1: save and rehost, issue #580) and the players who dropped out.
      std::size_t at = 7u + count;
      if (size >= at + 2u) {
        sVote.rehost = (static_cast<std::uint8_t>(payload[at]) & 1u) != 0u;
        const auto droppedCount = static_cast<std::size_t>(static_cast<std::uint8_t>(payload[at + 1u]));
        at += 2u;
        for (std::size_t i = 0; i < droppedCount && at < size; ++i, ++at) {
          sVote.dropped.push_back(static_cast<std::uint8_t>(payload[at]));
        }
      }
      sVote.deadline = Clock::now() + std::chrono::seconds(kSaveVoteSeconds);
      sVote.text = peer.GetNickname().c_str() +
        std::string(sVote.rehost ? " asks to save the game and rehost it without the players who dropped out."
                                 : " asks to save the game.");
      scfa::Logf("SAVE: client %d:%s asks to save the game (vote %u)", from, peer.GetNickname().c_str(), vote);
      return;
    }
    case EPeerMessageKind::SaveVoteAnswer: {
      if (size < 6u || from < 0) {
        return;
      }
      if (sVote.id != vote) {
        if (static_cast<std::size_t>(from) < manager.mClients.size()) {
          sEarlyAnswers.resize(manager.mClients.size());
          sEarlyAnswers[from] = {vote, static_cast<std::int8_t>(payload[5] != 0 ? 1 : 0)};
        }
        return;
      }
      if (sVote.phase != EPhase::Voting) {
        return;
      }
      if (static_cast<std::size_t>(from) < sVote.answers.size()) {
        sVote.answers[from] = payload[5] != 0 ? 1 : 0;
      }
      scfa::Logf("SAVE: client %d:%s answered %s", from, peer.GetNickname().c_str(), payload[5] != 0 ? "yes" : "no");
      if (sVote.initiator == local && AnyRefusedLocked()) {
        sVote.wantEnd = true;
        sVote.endReason = ESaveVoteEnd::Refused;
      }
      return;
    }
    case EPeerMessageKind::SaveCommit: {
      if (
        size < 5u + 4u + 16u + 8u || sVote.id != vote || from != sVote.initiator || sVote.phase != EPhase::Voting ||
        sVote.commitKnown
      ) {
        return;
      }
      std::memcpy(&sVote.dispatchBeat, payload + 5, sizeof(sVote.dispatchBeat));
      std::memcpy(sVote.saveId.data(), payload + 9, sVote.saveId.size());
      std::memcpy(&sVote.unixTime, payload + 25, sizeof(sVote.unixTime));
      // Nothing is done on this word alone: the main frame checks it against the answers and links this game has.
      sVote.commitKnown = true;
      scfa::Logf("SAVE: client %d:%s says everyone agreed", from, peer.GetNickname().c_str());
      return;
    }
    case EPeerMessageKind::SaveVoteEnd: {
      if (size < 6u || sVote.id != vote || from != sVote.initiator || sVote.phase != EPhase::Voting) {
        return;
      }
      FailLocked(EndText(static_cast<ESaveVoteEnd>(payload[5])));
      return;
    }
    default:
      return;
    }
  }

  void SESSIONSAVE_MainFrame(
    ISTIDriver& driverBase
  )
  {
    SSessionSaveWorld world;
    if (!CurrentWorld(world) || world.driver != dynamic_cast<CSimDriver*>(&driverBase)) {
      return;
    }
    CSimDriver* const driver = world.driver;
    CClientManagerImpl* const manager = world.manager;
    RunTestSwitches(*driver);

    bool commitNow = false;
    {
      std::scoped_lock managerLock(manager->mLock);
      std::scoped_lock lock(sLock);
      if (sVote.manager != manager || sVote.phase != EPhase::Voting) {
        // Nothing to decide; a commit already known still needs its save below.
      } else {
        const int local = LocalIndex(*manager);
        const bool asker = sVote.initiator == local;
        const auto now = Clock::now();
        auto voterGone = [&](const int index) {
          for (CClientBase* const client : manager->mClients) {
            if (client != nullptr && client->GetIndex() == index) {
              return ClientLost(*client, *manager);
            }
          }
          return true;
        };

        if (asker) {
          if (!sVote.wantEnd) {
            for (const int voter : sVote.voters) {
              if (voter != local && voterGone(voter) && sVote.answers[voter] != 1) {
                sVote.wantEnd = true;
                sVote.endReason = ESaveVoteEnd::VoterLeft;
              }
            }
          }
          if (!sVote.wantEnd && now > sVote.deadline) {
            sVote.wantEnd = true;
            sVote.endReason = ESaveVoteEnd::TimedOut;
          }
          if (sVote.wantEnd) {
            const std::uint32_t vote = sVote.id;
            const auto reason = static_cast<std::uint8_t>(sVote.endReason);
            SendToPeers(*manager, EPeerMessageKind::SaveVoteEnd, [&](CMessageStream& stream) {
              stream.Write(vote);
              stream.Write(reason);
            });
            FailLocked(EndText(sVote.endReason));
          } else if (AllAgreedLocked() && !sVote.commitSent && LostDroppedLocked(*manager, world)) {
            commitNow = true;
          }
        } else {
          if (sVote.yesWaits && LostDroppedLocked(*manager, world)) {
            sVote.yesWaits = false;
            SendAnswerLocked(*manager, true);
          }
          if (sVote.commitKnown) {
            CheckCommitLocked(*driver, *manager, world);
          }
          if (sVote.phase != EPhase::Voting) {
            // The check settled it.
          } else if (voterGone(sVote.initiator)) {
            FailLocked(EndText(ESaveVoteEnd::AskerLeft));
          } else if (now > sVote.deadline + std::chrono::seconds(kVoterGraceSeconds)) {
            FailLocked(EndText(ESaveVoteEnd::TimedOut));
          }
        }
      }
    }

    if (commitNow) {
      // Under the driver's lock, as the issue thread sends beats: every beat this client has issued leaves before the
      // commit, so no peer can have run the save's beat when the commit reaches it.
      driver->WithIssueBeat([&](const std::int32_t nextIssueBeat, const std::int32_t dispatchBeat) {
        std::scoped_lock managerLock(manager->mLock);
        std::scoped_lock lock(sLock);
        if (sVote.phase != EPhase::Voting || sVote.commitSent) {
          return;
        }
        // Save and rehost: no beat now; every player saves where its game leaves the dropped players (-1).
        sVote.dispatchBeat = sVote.rehost ? -1 : std::max(nextIssueBeat, dispatchBeat) + kSaveCommitLeadBeats;
        std::random_device random;
        for (std::uint8_t& b : sVote.saveId) {
          b = static_cast<std::uint8_t>(random());
        }
        sVote.unixTime = static_cast<std::int64_t>(std::time(nullptr));
        const std::uint32_t vote = sVote.id;
        const std::int32_t beat = sVote.dispatchBeat;
        const auto saveId = sVote.saveId;
        const std::int64_t when = sVote.unixTime;
        SendToPeers(*manager, EPeerMessageKind::SaveCommit, [&](CMessageStream& stream) {
          stream.Write(vote);
          stream.Write(beat);
          stream.Write(saveId.data(), saveId.size());
          stream.Write(when);
        });
        sVote.commitSent = true;
        sVote.commitKnown = true;
        sVote.phase = EPhase::Saving;
        sVote.text = "Saving the game...";
        scfa::Logf("SAVE: everyone agreed; saving after beat %d (issued up to %d)", beat, nextIssueBeat - 1);
      });
    }

    // Hand the agreed save to the driver, once.
    // Save and rehost: a cut that passed without the save taken means it missed it.
    {
      std::scoped_lock managerLock(manager->mLock);
      std::scoped_lock lock(sLock);
      if (
        sVote.manager == manager && sVote.phase == EPhase::Saving && sVote.rehost && sVote.handedToDriver &&
        !sCutTaken.load()
      ) {
        bool allGone = !sVote.dropped.empty();
        for (const int index : sVote.dropped) {
          for (CClientBase* const client : manager->mClients) {
            if (client != nullptr && client->GetIndex() == index && !client->mEjected) {
              allGone = false;
            }
          }
        }
        if (allGone) {
          FailLocked("The game left the dropped players before the save could be taken.");
          return;
        }
      }
    }

    SMultiplayerSaveInfo info;
    std::uint32_t vote = 0;
    bool rehost = false;
    std::vector<int> dropped;
    {
      std::scoped_lock managerLock(manager->mLock);
      std::scoped_lock lock(sLock);
      if (sVote.manager != manager || sVote.phase != EPhase::Saving || !sVote.commitKnown || sVote.handedToDriver) {
        return;
      }
      sVote.handedToDriver = true;
      vote = sVote.id;
      rehost = sVote.rehost;
      dropped = sVote.dropped;
      info.saveId = sVote.saveId;
      info.dispatchBeat = static_cast<std::uint32_t>(std::max(sVote.dispatchBeat, 0));
      info.unixTime = sVote.unixTime;
      info.players = SavePlayers(*manager, world);
    }
    info.map = world.map;
    info.sessionName = info.map;
    if (manager->mLocalClient != nullptr) {
      info.localPlayer = manager->mLocalClient->GetNickname().c_str();
    }

    const auto beat = static_cast<std::int32_t>(info.dispatchBeat);
    std::string why;
    SSavedGameHeader launch{};
    if (!world.header || !world.header(launch)) {
      std::scoped_lock lock(sLock);
      FailLocked("This game can't write its launch settings.");
      return;
    }
    // Save and rehost: before the beat whose orders end the dropped players. That beat is where this client's stream
    // writes their CMDST_CommandSourceTerminated (CClientBase::UpdateState): the first dispatch after their data runs
    // out at the eject's agreed cut, the same beat on every remaining player's machine.
    std::function<bool(std::int32_t)> when;
    if (rehost) {
      sCutTaken.store(false);
      when = [manager, dropped](const std::int32_t dispatchBeat) {
        std::scoped_lock managerLock(manager->mLock);
        for (const int index : dropped) {
          for (CClientBase* const client : manager->mClients) {
            if (client == nullptr || client->GetIndex() != index || !client->mEjectPending || client->mEjected) {
              continue;
            }
            int cut = 0;
            client->GetMostExpiredEjectRequest(cut);
            const auto written = static_cast<std::int32_t>(client->mDispatchedBeat);
            if (written < dispatchBeat && written >= cut) {
              scfa::Logf(
                "SAVE: saving before beat %d, where %s leaves the game (cut %d)",
                dispatchBeat,
                client->GetNickname().c_str(),
                cut
              );
              sCutTaken.store(true);
              return true;
            }
          }
        }
        return false;
      };
    }
    const bool queued = SESSIONSAVE_RequestSaveWhen(
      *driver, launch, std::move(info), beat, std::move(when), {}, [vote](const bool ok, const std::string& pathOrWhy) {
      std::scoped_lock lock(sLock);
      if (sVote.id == vote && sVote.phase == EPhase::Saving) {
        if (ok) {
          sVote.phase = EPhase::Saved;
          sVote.path = pathOrWhy;
          sVote.text = sVote.rehost ? "Game saved. To go on, the host opens a new lobby and picks it with Load save; "
                                      "the seats of the players who dropped out are open to anyone."
                                    : "Game saved.";
        } else {
          FailLocked(pathOrWhy);
        }
      }
    }, &why
    );
    if (!queued) {
      std::scoped_lock lock(sLock);
      FailLocked(why);
      return;
    }
    // Every remaining player ejects the dropped ones now; their games agree on the cut as an ordinary eject does.
    if (rehost) {
      for (const int index : dropped) {
        CClientBase* target = nullptr;
        {
          std::scoped_lock managerLock(manager->mLock);
          for (CClientBase* const client : manager->mClients) {
            if (client != nullptr && client->GetIndex() == index && !client->mEjected) {
              target = client;
            }
          }
        }
        if (target != nullptr) {
          scfa::Logf("SAVE: ejecting %s to save and rehost", target->GetNickname().c_str());
          target->Eject();
        }
      }
    }
  }

  bool SESSIONSAVE_RequestSave(
    CSimDriver& driver,
    const SSavedGameHeader& launch,
    SMultiplayerSaveInfo info,
    const std::int32_t dispatchBeat,
    std::string folder,
    SaveDoneFn done,
    std::string* const why
  )
  {
    return SESSIONSAVE_RequestSaveWhen(
      driver, launch, std::move(info), dispatchBeat, {}, std::move(folder), std::move(done), why
    );
  }

  bool SESSIONSAVE_RequestSaveWhen(
    CSimDriver& driver,
    const SSavedGameHeader& launch,
    SMultiplayerSaveInfo info,
    const std::int32_t dispatchBeat,
    std::function<bool(std::int32_t)> when,
    std::string folder,
    SaveDoneFn done,
    std::string* const why
  )
  {
    const Sim* const sim = driver.GetSimForReplayCheck();
    if (sim == nullptr) {
      if (why != nullptr) {
        *why = "This game can't save its sim.";
      }
      return false;
    }
    std::vector<char> header;
    try {
      header = HeaderBytes(launch);
    } catch (const std::exception& error) {
      if (why != nullptr) {
        *why = std::string("The save failed: ") + error.what();
      }
      return false;
    }
    if (info.build.empty()) {
      info.build = BuildId();
    }
    info.dispatchBeat = static_cast<std::uint32_t>(std::max(dispatchBeat, 0));
    auto* const request =
      new CMultiplayerSaveRequest(*sim, std::move(info), std::move(header), std::move(folder), std::move(done));
    if (when) {
      driver.RequestSaveGameWhen(request, std::move(when));
    } else {
      driver.RequestSaveGameAtBeat(request, dispatchBeat);
    }
    return true;
  }

  std::shared_ptr<LaunchInfoBase> SESSIONSAVE_LaunchToKeep(
    const std::shared_ptr<LaunchInfoBase>& launch
  )
  {
    if (launch != nullptr) {
      if (LaunchInfoLoad* const load = launch->GetLoad(); load != nullptr && load->mSharedLaunchInfo != nullptr) {
        return load->mSharedLaunchInfo;
      }
    }
    return launch;
  }

  void SESSIONSAVE_Reset()
  {
    std::scoped_lock lock(sLock);
    sVote = SVote{};
  }

  // ---- Restoring a save (issue #576) ----

  namespace
  {
    /**
     * A save file read back: its own header, the launch header's bytes and, when asked for, the game.
     */
    struct SLoadedSave
    {
      SMultiplayerSaveInfo info;
      std::vector<char> header;
      std::shared_ptr<std::FILE> game; // positioned after the keyframe header, at the sim archive
      SSimKeyframeHeader keyframe{};
      std::vector<char> replay; // the replay so far (issue #608), when asked for and the save has one
      std::uint32_t replayBeats = 0;
    };

    [[nodiscard]] std::vector<char> Unpack(
      const std::vector<char>& packed,
      const std::uint64_t rawSize
    )
    {
      // Checked before the memory is taken: the size is the file's word. The packed frame says it too, and a real
      // save packs nowhere near this well.
      constexpr std::uint64_t kMostPerPackedByte = 1000u;
      if (
        rawSize == 0u || rawSize > (std::uint64_t{4} << 30) ||
        rawSize > (std::uint64_t{1} << 20) + packed.size() * kMostPerPackedByte ||
        ZSTD_getFrameContentSize(packed.data(), packed.size()) != rawSize
      ) {
        return {};
      }
      std::vector<char> raw(static_cast<std::size_t>(rawSize));
      const std::size_t size = ZSTD_decompress(raw.data(), raw.size(), packed.data(), packed.size());
      if (ZSTD_getErrorCode(size) == ZSTD_error_memory_allocation) {
        scfa::MemoryRefused::Throw(0); // Added in our engine implementation (issue #1415): no fault of the file
      }
      if (ZSTD_isError(size) != 0u || size != raw.size()) {
        return {};
      }
      return raw;
    }

    [[nodiscard]] bool LoadSave(
      const std::string& path,
      const bool withGame,
      SLoadedSave& out,
      std::string& why,
      const bool withReplay = false
    )
    {
      std::FILE* const raw = platform::OpenFile(PathFromUtf8(path), "rb");
      if (raw == nullptr) {
        why = "The save can't be opened.";
        return false;
      }
      std::shared_ptr<std::FILE> file(raw, SFileStarCloser{});
      std::error_code sizeError;
      const std::uint64_t fileBytes = std::filesystem::file_size(PathFromUtf8(path), sizeError);
      std::uint64_t left = sizeError ? 0u : fileBytes;
      auto read = [&](void* const to, const std::size_t n) {
        if (n > left || (n != 0u && std::fread(to, n, 1u, raw) != 1u)) {
          return false;
        }
        left -= n;
        return true;
      };
      char magic[8]{};
      std::uint32_t version = 0;
      std::uint32_t infoBytes = 0;
      if (
        !read(magic, sizeof(magic)) || std::memcmp(magic, kFileMagic, sizeof(magic)) != 0 ||
        !read(&version, sizeof(version)) || version != kFileVersion || !read(&infoBytes, sizeof(infoBytes)) ||
        infoBytes > (1u << 20)
      ) {
        why = "This isn't a multiplayer save.";
        return false;
      }
      std::vector<char> infoRaw(infoBytes);
      if (!read(infoRaw.data(), infoRaw.size())) {
        why = "The save is cut short.";
        return false;
      }
      CByteReader reader(infoRaw.data(), infoRaw.size());
      if (!ReadInfoBytes(reader, out.info)) {
        why = "The save's header is damaged.";
        return false;
      }
      std::uint64_t headerRaw = 0;
      std::uint64_t headerPacked = 0;
      if (
        !read(&headerRaw, sizeof(headerRaw)) || !read(&headerPacked, sizeof(headerPacked)) ||
        headerPacked > (1u << 28) || headerPacked > left
      ) {
        why = "The save is cut short.";
        return false;
      }
      std::vector<char> packed(static_cast<std::size_t>(headerPacked));
      if (!read(packed.data(), packed.size())) {
        why = "The save is cut short.";
        return false;
      }
      out.header = Unpack(packed, headerRaw);
      if (out.header.empty()) {
        why = "The save's launch settings are damaged.";
        return false;
      }
      if (!withGame && !withReplay) {
        return true;
      }
      std::uint64_t gameRaw = 0;
      std::uint64_t gamePacked = 0;
      if (
        !read(&gameRaw, sizeof(gameRaw)) || !read(&gamePacked, sizeof(gamePacked)) ||
        gamePacked > (std::uint64_t{2} << 30) || gamePacked > left
      ) {
        why = "The save is cut short.";
        return false;
      }
      packed.assign(static_cast<std::size_t>(gamePacked), 0);
      if (!read(packed.data(), packed.size())) {
        why = "The save is cut short.";
        return false;
      }
      if (withGame) {
        std::vector<char> game = Unpack(packed, gameRaw);
        packed.clear();
        packed.shrink_to_fit();
        if (game.empty()) {
          why = "The saved game is damaged.";
          return false;
        }
        out.game = OpenScratchFile();
        if (
          std::fwrite(game.data(), game.size(), 1u, out.game.get()) != 1u || std::fflush(out.game.get()) != 0 ||
          std::fseek(out.game.get(), 0, SEEK_SET) != 0 || !SIM_ReadKeyframeHeader(out.game.get(), out.keyframe)
        ) {
          why = "The saved game can't be unpacked.";
          return false;
        }
      }
      if (!withReplay) {
        return true;
      }
      // Issue #608: the replay so far, after the game; a save written before it has none and ends here.
      std::uint64_t replayRaw = 0;
      std::uint64_t replayPacked = 0;
      std::uint32_t replayBeats = 0;
      if (!read(&replayRaw, sizeof(replayRaw))) {
        return true;
      }
      if (
        !read(&replayPacked, sizeof(replayPacked)) || !read(&replayBeats, sizeof(replayBeats)) ||
        replayPacked > (std::uint64_t{1} << 30) || replayRaw > (std::uint64_t{1} << 31) || replayPacked > left
      ) {
        why = "The save's replay is cut short.";
        return false;
      }
      packed.assign(static_cast<std::size_t>(replayPacked), 0);
      if (!read(packed.data(), packed.size())) {
        why = "The save's replay is cut short.";
        return false;
      }
      out.replay = Unpack(packed, replayRaw);
      if (out.replay.empty()) {
        why = "The save's replay is damaged.";
        return false;
      }
      out.replayBeats = replayBeats;
      return true;
    }

    /**
     * The launch settings a save was started with: its `SSavedGameHeader`.
     */
    [[nodiscard]] bool ReadLaunchHeader(
      const std::vector<char>& bytes,
      SSavedGameHeader& header
    )
    {
      const std::shared_ptr<std::FILE> file = OpenScratchFile();
      if (
        std::fwrite(bytes.data(), bytes.size(), 1u, file.get()) != 1u || std::fflush(file.get()) != 0 ||
        std::fseek(file.get(), 0, SEEK_SET) != 0
      ) {
        return false;
      }
      std::unique_ptr<scfa::ReadArchive> archive(scfa::CreateBinaryReadArchive(file));
      const scfa::RRef owner{nullptr, nullptr};
      try {
        archive->Read(SSavedGameHeader::StaticGetClass(), &header, owner);
      } catch (const std::exception& error) {
        scfa::Warnf("SAVE: the save's launch settings can't be read: %s", error.what());
        archive->EndSection(true);
        return false;
      }
      archive->EndSection(false);
      return true;
    }

    /**
     * The save this client loads when its next game launches, and who sits in seats whose saved player is gone
     * (issue #580). Main thread.
     */
    struct SArmedRestore
    {
      bool armed{false};
      std::string path;
      std::array<std::uint8_t, 16> saveId{};
      std::vector<std::pair<std::string, std::string>> replacements; // saved player name, name now in that seat
      // Issue #577: a server restoring its host's save takes each saved seat as the host's lobby filled it; the lobby
      // checked who may sit where (restore.lua's Check).
      bool anySeats{false};
    };
    SArmedRestore sArmed;

    [[nodiscard]] std::vector<std::string> SaveFiles(
      const std::string& in = {}
    )
    {
      std::vector<std::string> files;
      std::error_code error;
      const std::filesystem::path folder = PathFromUtf8(in.empty() ? DefaultFolder() : in);
      for (std::filesystem::directory_iterator it(folder, error), end; !error && it != end; it.increment(error)) {
        if (it->is_regular_file(error) && it->path().extension() == kMultiplayerSaveExtension) {
          files.push_back(Utf8FromPath(it->path()));
        }
      }
      std::sort(files.begin(), files.end());
      return files;
    }
  } // namespace

  bool SESSIONSAVE_OpenGame(
    const std::string& path,
    std::shared_ptr<std::FILE>& game,
    SSimKeyframeHeader& keyframe,
    std::string& why
  )
  {
    SLoadedSave save;
    if (!LoadSave(path, true, save, why)) {
      return false;
    }
    game = save.game;
    keyframe = save.keyframe;
    return true;
  }

  namespace
  {
    void PrepareRestoreOrThrow(SWldSessionInfo& sessionInfo);
    /**
     * `/restoresave` is taken by the first multiplayer game of the process only.
     */
    bool sRestoreArgTaken = false;
  } // namespace

  bool SESSIONSAVE_WillRestore(
    const SWldSessionInfo& sessionInfo
  )
  {
    return sArmed.armed ||
      (!sRestoreArgTaken && sessionInfo.mIsMultiplayer && CFG_GetArgOption("/restoresave", 1u, nullptr));
  }

  void SESSIONSAVE_PrepareRestore(
    SWldSessionInfo& sessionInfo
  )
  {
    // The lobby checks all of this before the launch; this is the last guard. Starting a new game instead would leave
    // this player out of sync with everyone who restored, so the game stops with the reason.
    try {
      PrepareRestoreOrThrow(sessionInfo);
    } catch (const std::exception& error) {
      scfa::Logf("SAVE: %s", error.what());
      scfa::Die("%s", error.what());
    }
  }

  bool SESSIONSAVE_TryPrepareRestore(
    SWldSessionInfo& sessionInfo,
    std::string& why
  )
  {
    try {
      PrepareRestoreOrThrow(sessionInfo);
      return true;
    } catch (const std::exception& error) {
      scfa::Logf("SAVE: %s", error.what());
      why = error.what();
      return false;
    }
  }

  std::vector<std::uint32_t> SESSIONSAVE_SavedSourceNumbers(
    const std::vector<SMultiplayerSavePlayer>& players,
    const std::vector<std::string>& lobbySources,
    const std::vector<std::pair<std::string, std::string>>& replacements,
    std::vector<std::uint32_t>& emptySaved
  )
  {
    // A launch has at most 255 command sources (0xFF means none); the numbers come from the save file, so a damaged
    // or edited one can't make the launch's source list any longer, or put two players on one number.
    constexpr std::uint32_t kNone = 0xFFu;
    std::size_t savedCount = 0;
    std::vector<bool> taken(kNone, false);
    for (const SMultiplayerSavePlayer& player : players) {
      if (player.sourceIndex < 0 || player.sourceIndex >= static_cast<std::int32_t>(kNone)) {
        throw std::runtime_error("Multiplayer save: " + player.name + " has no command source in the save.");
      }
      if (taken[static_cast<std::size_t>(player.sourceIndex)]) {
        throw std::runtime_error("Multiplayer save: two players have the same command source in the save.");
      }
      taken[static_cast<std::size_t>(player.sourceIndex)] = true;
      savedCount = std::max(savedCount, static_cast<std::size_t>(player.sourceIndex) + 1u);
    }
    std::vector<std::uint32_t> toSaved(lobbySources.size(), kNone);
    emptySaved.clear();
    for (const SMultiplayerSavePlayer& player : players) {
      std::string expected = player.name;
      for (const auto& [saved, now] : replacements) {
        if (saved == player.name) {
          expected = now;
        }
      }
      bool found = false;
      for (std::size_t source = 0; source < lobbySources.size() && !found; ++source) {
        if (toSaved[source] == kNone && expected == lobbySources[source]) {
          toSaved[source] = static_cast<std::uint32_t>(player.sourceIndex);
          found = true;
        }
      }
      if (!found) {
        if (player.connected) {
          throw std::runtime_error("Multiplayer save: nobody sits in " + player.name + "'s seat.");
        }
        emptySaved.push_back(static_cast<std::uint32_t>(player.sourceIndex));
      }
    }
    // Players and observers the save doesn't have come after the saved ones; the saved sim gives them no army.
    std::uint32_t next = static_cast<std::uint32_t>(savedCount);
    for (std::uint32_t& to : toSaved) {
      if (to == kNone) {
        to = next++;
      }
    }
    if (next > kNone) {
      throw std::runtime_error("Multiplayer save: too many players and observers.");
    }
    return toSaved;
  }

  namespace
  {
    /**
     * Puts the launch's command sources back in the saved game's numbering (issue #580). Each saved player is found in
     * the new lobby by name (or by the name now in their open seat).
     */
    void RenumberSourcesAsSaved(
      SWldSessionInfo& sessionInfo,
      LaunchInfoBase& launchInfo,
      const std::vector<SMultiplayerSavePlayer>& players,
      const std::vector<std::pair<std::string, std::string>>& replacements
    )
    {
      fa::vector<SSTICommandSource>& sources = launchInfo.mCommandSources.mSrcs;
      std::vector<std::string> names;
      for (const SSTICommandSource& source : sources) {
        names.emplace_back(source.mName.c_str());
      }
      std::vector<std::uint32_t> emptySaved;
      const std::vector<std::uint32_t> toSaved =
        SESSIONSAVE_SavedSourceNumbers(players, names, replacements, emptySaved);
      std::vector<const SMultiplayerSavePlayer*> empty;
      for (const std::uint32_t saved : emptySaved) {
        for (const SMultiplayerSavePlayer& player : players) {
          if (static_cast<std::uint32_t>(player.sourceIndex) == saved) {
            empty.push_back(&player);
          }
        }
      }
      constexpr std::uint32_t kNone = 0xFFu;
      std::uint32_t next = 0;
      for (const std::uint32_t to : toSaved) {
        next = std::max(next, to + 1u);
      }
      for (const std::uint32_t saved : emptySaved) {
        next = std::max(next, saved + 1u);
      }
      bool same = empty.empty();
      for (std::size_t source = 0; source < toSaved.size() && same; ++source) {
        same = toSaved[source] == source;
      }
      if (same) {
        return;
      }

      const std::int32_t timeouts = sources.empty() ? 0 : sources.front().mTimeouts;
      fa::vector<SSTICommandSource> renumbered;
      for (std::uint32_t index = 0; index < next; ++index) {
        renumbered.push_back(SSTICommandSource(kNone, "", timeouts));
      }
      for (std::size_t source = 0; source < sources.size(); ++source) {
        renumbered[toSaved[source]] = sources[source];
      }
      for (const SMultiplayerSavePlayer* const player : empty) {
        renumbered[static_cast<std::size_t>(player->sourceIndex)].mName = player->name.c_str();
      }
      sources = renumbered;

      auto remap = [&toSaved](const BVIntSet& from) {
        BVIntSet to{};
        for (unsigned int value = from.GetNext(std::numeric_limits<unsigned int>::max()); value < from.Max();
             value = from.GetNext(value)) {
          (void)to.Add(value < toSaved.size() ? toSaved[value] : value);
        }
        return to;
      };
      for (ArmyLaunchInfo& army : launchInfo.mArmyLaunchInfo) {
        army.mUnitSources = remap(army.mUnitSources);
      }
      for (const SMultiplayerSavePlayer* const player : empty) {
        if (player->army >= 0 && static_cast<std::size_t>(player->army) < launchInfo.mArmyLaunchInfo.size()) {
          (void)launchInfo.mArmyLaunchInfo[static_cast<std::size_t>(player->army)].mUnitSources.Add(
            static_cast<unsigned int>(player->sourceIndex)
          );
        }
      }
      if (auto* const manager = dynamic_cast<CClientManagerImpl*>(sessionInfo.mClientManager); manager != nullptr) {
        for (CClientBase* const client : manager->mClients) {
          if (client == nullptr) {
            continue;
          }
          client->mValidCommandSources = remap(client->mValidCommandSources);
          if (client->mCommandSourceId < toSaved.size()) {
            client->mCommandSourceId = toSaved[client->mCommandSourceId];
          }
        }
      }
      if (sessionInfo.mSourceId < toSaved.size()) {
        sessionInfo.mSourceId = toSaved[sessionInfo.mSourceId];
        // The focus army is the local player's saved army, wherever their slot is now.
        for (const SMultiplayerSavePlayer& player : players) {
          if (
            static_cast<std::uint32_t>(player.sourceIndex) == sessionInfo.mSourceId && player.army >= 0 &&
            static_cast<std::size_t>(player.army) < launchInfo.mArmyLaunchInfo.size()
          ) {
            launchInfo.mCommandSources.mOriginalSource = player.army;
          }
        }
      }

      std::string text = "SAVE: command sources in the saved numbering:";
      for (std::size_t index = 0; index < sources.size(); ++index) {
        text += " " + std::to_string(index) + "=" + std::string(sources[index].mName.c_str()) +
          (sources[index].mIndex == kNone ? " (nobody, idle)" : "");
      }
      scfa::Logf("%s", text.c_str());
    }

    /**
     * The save the last restore started from, until this game's recording takes its replay (issue #608): headless
     * opens the recording after the restore, the game client before it (`SESSIONSAVE_BeginRecording`).
     */
    std::string sRestoredPath;

    /**
     * `/restoresave latest|<id>`: a game launched by a lobby that has no restore screen (FAF's automatic lobby, tests)
     * starts from a save in the save folder, once per process. Every player has to pass it.
     */
    void ArmFromArgument(
      const SWldSessionInfo& sessionInfo
    )
    {
      if (!sArmed.armed && !sRestoreArgTaken && sessionInfo.mIsMultiplayer) {
        sRestoreArgTaken = true;
        fa::vector<fa::string> args;
        if (CFG_GetArgOption("/restoresave", 1u, &args) && !args.empty()) {
          const std::string wanted = args[0].c_str();
          std::string chosen;
          SMultiplayerSaveInfo chosenInfo;
          for (const std::string& path : SaveFiles()) {
            SMultiplayerSaveInfo info;
            if (!SESSIONSAVE_ReadInfo(path, info)) {
              continue;
            }
            const bool match = wanted == "latest" ? (chosen.empty() || info.unixTime >= chosenInfo.unixTime)
                                                  : HexId(info.saveId) == wanted;
            if (match) {
              chosen = path;
              chosenInfo = info;
            }
          }
          if (chosen.empty()) {
            throw std::runtime_error("Multiplayer save: /restoresave " + wanted + " found no save.");
          }
          sArmed.armed = true;
          sArmed.path = chosen;
          sArmed.saveId = chosenInfo.saveId;
        }
      }
    }

    void PrepareRestoreOrThrow(
      SWldSessionInfo& sessionInfo
    )
    {
      sRestoredPath.clear();
      ArmFromArgument(sessionInfo);
      if (!sArmed.armed) {
        return;
      }
      const SArmedRestore armed = sArmed;
      sArmed = SArmedRestore{};

      LaunchInfoBase* const launchInfo = sessionInfo.mLaunchInfo.get();
      if (launchInfo == nullptr) {
        return;
      }
      SLoadedSave save;
      std::string why;
      if (!LoadSave(armed.path, true, save, why)) {
        throw std::runtime_error("Multiplayer save: " + why);
      }
      sRestoredPath = armed.path;
      if (save.info.saveId != armed.saveId) {
        throw std::runtime_error("Multiplayer save: the file changed since it was chosen.");
      }
      if (save.info.build != BuildId()) {
        throw std::runtime_error(
          "Multiplayer save: it was written by build " + save.info.build + ", this is " + BuildId()
        );
      }

      // Each player has to send orders as the command source the saved sim gave them: the launch numbers sources by
      // army slot (LaunchInfoBuilder), so the lobby puts everyone back in their saved slot. A game server's match
      // seats them (anySeats); a lobby is checked by name below, so that a dropped player's seat left empty (issue
      // #580) can keep its saved number.
      fa::vector<SSTICommandSource>& sources = launchInfo->mCommandSources.mSrcs;
      if (armed.anySeats) {
        for (const SMultiplayerSavePlayer& player : save.info.players) {
          if (player.sourceIndex < 0 || static_cast<std::size_t>(player.sourceIndex) >= sources.size()) {
            throw std::runtime_error("Multiplayer save: nobody sits in " + player.name + "'s seat.");
          }
        }
      } else {
        RenumberSourcesAsSaved(sessionInfo, *launchInfo, save.info.players, armed.replacements);
      }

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
      loadInfo->mReadArchive = scfa::CreateBinaryReadArchive(save.game);
      // Kept so a save of this game keeps the lobby's launch (SESSIONSAVE_LaunchToKeep), not this load.
      loadInfo->mSharedLaunchInfo = sessionInfo.mLaunchInfo;

      // Every player's new session counts beats from 0, and the restored sim goes on from the saved beat.
      SIM_BeginKeyframeRestore(save.keyframe);
      sessionInfo.mLaunchInfo = std::static_pointer_cast<LaunchInfoBase>(loadInfo);
      scfa::Logf(
        "SAVE: restoring multiplayer save %s at beat %u, checksum %s of beat %u",
        HexId(save.info.saveId).c_str(),
        save.keyframe.beat,
        HexId(save.info.checksum).c_str(),
        save.info.checksumBeat
      );
    }
  } // namespace

  namespace
  {
    /**
     * A save file passed over the lobby link to a player who hasn't got it (issue #576). The player asks for a window
     * of chunks from an offset (SaveWant); the host sends them (SaveChunk) and the player asks for the next window
     * once the last chunk of this one is in, so a link never holds more than one window. Lobby messages run on the
     * main thread, as does Lua.
     */
    constexpr std::size_t kChunkBytes = 60000u; // a lobby message stays below 64 KiB
    constexpr std::size_t kWindowChunks = 8u;
    constexpr std::uint64_t kMaxTransferBytes = 512ull << 20;
    constexpr std::size_t kIdBytes = 16u;
    /**
     * A player who asks for more while this much is still unsent isn't taking what they asked for: a player who waits
     * for each window, as ours do, has none of it unsent.
     */
    constexpr std::size_t kMaxUnsentBytes = 2u * kChunkBytes * kWindowChunks;
    /**
     * Nothing came for this long: the ask is repeated.
     */
    constexpr int kAskAgainSeconds = 15;

    struct SServedSave
    {
      std::array<std::uint8_t, 16> id{};
      std::vector<char> bytes;
    };
    SServedSave sServed;

    enum class EFetch : std::uint8_t
    {
      Idle,
      Fetching,
      Done,
      Failed,
    };

    struct SFetch
    {
      EFetch phase{EFetch::Idle};
      std::array<std::uint8_t, 16> id{};
      std::int32_t host{-1};
      std::vector<char> bytes;
      std::uint64_t total{0};
      std::uint64_t windowEnd{0};
      Clock::time_point heard{};
      std::string path;
      std::string text;
    };
    SFetch sFetch;

    [[nodiscard]] bool ParseHexId(
      const char* const text,
      std::array<std::uint8_t, 16>& out
    )
    {
      if (text == nullptr || std::strlen(text) != 32u) {
        return false;
      }
      auto digit = [](const char c) -> int {
        if (c >= '0' && c <= '9') {
          return c - '0';
        }
        if (c >= 'a' && c <= 'f') {
          return c - 'a' + 10;
        }
        if (c >= 'A' && c <= 'F') {
          return c - 'A' + 10;
        }
        return -1;
      };
      for (std::size_t i = 0; i < 16u; ++i) {
        const int high = digit(text[i * 2u]);
        const int low = digit(text[i * 2u + 1u]);
        if (high < 0 || low < 0) {
          return false;
        }
        out[i] = static_cast<std::uint8_t>(high * 16 + low);
      }
      return true;
    }

    void SendLobby(
      const std::int32_t uid,
      const CByteWriter& message
    )
    {
      if (gSessionSaveLobbySend != nullptr) {
        (void)gSessionSaveLobbySend(uid, message.Bytes().data(), message.Bytes().size());
      }
    }

    void AskWindow(
      const std::uint64_t offset
    )
    {
      sFetch.windowEnd = offset + kChunkBytes * kWindowChunks;
      sFetch.heard = Clock::now();
      CByteWriter want;
      want.U8(kLobbySaveWant);
      want.Raw(sFetch.id.data(), kIdBytes);
      want.U64(offset);
      SendLobby(sFetch.host, want);
    }

    void FailFetch(
      std::string text
    )
    {
      scfa::Warnf("SAVE: fetching multiplayer save %s failed: %s", HexId(sFetch.id).c_str(), text.c_str());
      sFetch.phase = EFetch::Failed;
      sFetch.text = std::move(text);
      sFetch.bytes = {};
    }

    /**
     * The whole file is in: check it unpacks and is the save asked for, then put it in the save folder.
     */
    void FinishFetch()
    {
      SMultiplayerSaveInfo info;
      {
        CByteReader reader(sFetch.bytes.data(), sFetch.bytes.size());
        char magic[8]{};
        reader.Raw(magic, sizeof(magic));
        const std::uint32_t version = reader.Get<std::uint32_t>();
        const std::uint32_t infoBytes = reader.Get<std::uint32_t>();
        if (
          !reader.Ok() || std::memcmp(magic, kFileMagic, sizeof(magic)) != 0 || version != kFileVersion ||
          infoBytes > sFetch.bytes.size()
        ) {
          FailFetch("the host sent something that isn't a multiplayer save");
          return;
        }
        CByteReader infoReader(sFetch.bytes.data() + 16, infoBytes);
        if (!ReadInfoBytes(infoReader, info) || info.saveId != sFetch.id) {
          FailFetch("the host sent another save");
          return;
        }
      }
      const std::filesystem::path folder = PathFromUtf8(DefaultFolder());
      std::error_code made;
      std::filesystem::create_directories(folder, made);
      const std::filesystem::path target = folder / PathFromUtf8(FileStem(info) + kMultiplayerSaveExtension);
      std::filesystem::path temp = target;
      temp += ".NEW";
      std::FILE* const raw = platform::OpenFile(temp, "wb");
      if (raw == nullptr) {
        FailFetch("it can't be written to the save folder");
        return;
      }
      {
        std::shared_ptr<std::FILE> file(raw, SFileStarCloser{});
        if (std::fwrite(sFetch.bytes.data(), sFetch.bytes.size(), 1u, raw) != 1u || std::fflush(raw) != 0) {
          FailFetch("it can't be written to the save folder");
          return;
        }
      }
      SLoadedSave check;
      std::string why;
      if (!LoadSave(Utf8FromPath(temp), true, check, why)) {
        std::error_code ignored;
        std::filesystem::remove(temp, ignored);
        FailFetch("the copy is damaged (" + why + ")");
        return;
      }
      check = SLoadedSave{};
      std::error_code renamed;
      std::filesystem::rename(temp, target, renamed);
      if (renamed) {
        FailFetch("it can't be put in the save folder: " + renamed.message());
        return;
      }
      DISK_InvalidateFileLookups();
      sFetch.phase = EFetch::Done;
      sFetch.path = Utf8FromPath(target);
      sFetch.bytes = {};
      scfa::Logf(
        "SAVE: received multiplayer save %s from the host, %llu bytes, to %s",
        HexId(sFetch.id).c_str(),
        static_cast<unsigned long long>(sFetch.total),
        sFetch.path.c_str()
      );
    }
  } // namespace

  void SESSIONSAVE_LobbyReceive(
    const std::int32_t peerUid,
    const char* const payload,
    const std::size_t size
  )
  {
    if (size < 1u + kIdBytes) {
      return;
    }
    CByteReader reader(payload, size);
    const std::uint8_t kind = reader.Get<std::uint8_t>();
    std::array<std::uint8_t, 16> id{};
    reader.Raw(id.data(), kIdBytes);

    if (kind == kLobbySaveWant) {
      const std::uint64_t offset = reader.Get<std::uint64_t>();
      if (!reader.Ok()) {
        return;
      }
      if (gSessionSaveLobbyUnsent != nullptr && gSessionSaveLobbyUnsent(peerUid) > kMaxUnsentBytes) {
        return;
      }
      if (!sArmed.armed || sArmed.saveId != id) {
        // Only the save this lobby restores; the others in the folder are nobody else's business.
        CByteWriter none;
        none.U8(kLobbySaveNone);
        none.Raw(id.data(), kIdBytes);
        SendLobby(peerUid, none);
        return;
      }
      if (sServed.id != id || sServed.bytes.empty()) {
        sServed = SServedSave{};
        const std::string& path = sArmed.path;
        std::FILE* const raw = path.empty() ? nullptr : platform::OpenFile(PathFromUtf8(path), "rb");
        std::error_code sizeError;
        const std::uint64_t fileBytes = std::filesystem::file_size(PathFromUtf8(path), sizeError);
        if (raw != nullptr) {
          std::shared_ptr<std::FILE> file(raw, SFileStarCloser{});
          if (!sizeError && fileBytes <= kMaxTransferBytes) {
            sServed.bytes = ReadWholeFile(raw);
          }
          sServed.id = id;
        }
        if (sServed.bytes.empty() || sServed.bytes.size() > kMaxTransferBytes) {
          sServed = SServedSave{};
          CByteWriter none;
          none.U8(kLobbySaveNone);
          none.Raw(id.data(), kIdBytes);
          SendLobby(peerUid, none);
          return;
        }
        scfa::Logf("SAVE: sending multiplayer save %s to lobby player %d", HexId(id).c_str(), peerUid);
      }
      const std::uint64_t total = sServed.bytes.size();
      for (std::uint64_t at = std::min(offset, total), sent = 0; sent < kWindowChunks && at < total; ++sent) {
        const std::size_t n = static_cast<std::size_t>(std::min<std::uint64_t>(kChunkBytes, total - at));
        CByteWriter chunk;
        chunk.U8(kLobbySaveChunk);
        chunk.Raw(id.data(), kIdBytes);
        chunk.U64(at);
        chunk.U64(total);
        chunk.Raw(sServed.bytes.data() + at, n);
        SendLobby(peerUid, chunk);
        at += n;
      }
      return;
    }

    if (sFetch.phase != EFetch::Fetching || peerUid != sFetch.host || id != sFetch.id) {
      return;
    }
    if (kind == kLobbySaveNone) {
      FailFetch("the host hasn't got it either");
      return;
    }
    if (kind != kLobbySaveChunk) {
      return;
    }
    const std::uint64_t offset = reader.Get<std::uint64_t>();
    const std::uint64_t total = reader.Get<std::uint64_t>();
    const std::size_t header = 1u + kIdBytes + 16u;
    if (!reader.Ok() || size < header) {
      return;
    }
    const std::size_t n = size - header;
    if (total == 0u || total > kMaxTransferBytes || (sFetch.total != 0u && total != sFetch.total)) {
      FailFetch("the host sent a file of another size");
      return;
    }
    if (offset < sFetch.bytes.size()) {
      return; // an ask that was repeated got its answer twice
    }
    if (offset != sFetch.bytes.size() || n > total - offset) {
      FailFetch("a piece of the file came out of order");
      return;
    }
    sFetch.total = total;
    sFetch.heard = Clock::now();
    sFetch.bytes.insert(sFetch.bytes.end(), payload + header, payload + size);
    const std::uint64_t got = sFetch.bytes.size();
    if (got == total) {
      FinishFetch();
    } else if (got >= sFetch.windowEnd) {
      AskWindow(got);
    }
  }

  bool SESSIONSAVE_StartFetch(
    const std::int32_t hostUid,
    const std::string& idHex,
    std::string& why
  )
  {
    std::array<std::uint8_t, 16> id{};
    if (!ParseHexId(idHex.c_str(), id)) {
      why = "That isn't a save id.";
      return false;
    }
    if (sFetch.phase == EFetch::Fetching && sFetch.id == id && sFetch.host == hostUid) {
      return true;
    }
    if (gSessionSaveLobbySend == nullptr) {
      why = "There is no lobby to fetch it through.";
      return false;
    }
    sFetch = SFetch{};
    sFetch.phase = EFetch::Fetching;
    sFetch.id = id;
    sFetch.host = hostUid;
    scfa::Logf("SAVE: fetching multiplayer save %s from lobby player %d", idHex.c_str(), hostUid);
    AskWindow(0u);
    return true;
  }

  SSaveFetchState SESSIONSAVE_FetchState()
  {
    if (sFetch.phase == EFetch::Fetching && Clock::now() - sFetch.heard > std::chrono::seconds(kAskAgainSeconds)) {
      AskWindow(sFetch.bytes.size());
    }
    SSaveFetchState out;
    static constexpr const char* kPhases[] = {"idle", "fetching", "done", "failed"};
    out.phase = kPhases[static_cast<int>(sFetch.phase)];
    out.id = sFetch.phase == EFetch::Idle ? std::string() : HexId(sFetch.id);
    out.received = sFetch.bytes.size();
    out.total = sFetch.total;
    out.path = sFetch.path;
    out.text = sFetch.text;
    return out;
  }

  SSavedGameHeader SESSIONSAVE_LaunchHeader(
    const std::shared_ptr<LaunchInfoBase>& launch,
    const std::string& map
  )
  {
    SSavedGameHeader header{};
    header.mVersion = 20;
    header.mMapName = map.c_str();
    header.mFocusArmy = -1;
    header.mScenarioInfoText = launch != nullptr ? launch->mScenarioInfo : fa::string{};
    header.mLaunchInfo = launch;
    return header;
  }

  std::unique_ptr<scfa::Stream> SESSIONSAVE_BeginRecording(
    std::unique_ptr<scfa::Stream> sink,
    const SWldSessionInfo& sessionInfo,
    const bool canBeSaved
  )
  {
    if (sink == nullptr) {
      return nullptr;
    }
    // The save this game starts from: the game client opens its recording before the restore (the armed save), headless
    // after it (the save the restore took).
    std::string restorePath;
    if (SESSIONSAVE_WillRestore(sessionInfo)) {
      try {
        ArmFromArgument(sessionInfo);
      } catch (const std::exception& error) {
        scfa::Logf("SAVE: %s", error.what());
        return nullptr;
      }
      restorePath = sArmed.path;
    } else {
      LaunchInfoBase* const launch = sessionInfo.mLaunchInfo.get();
      if (launch != nullptr && launch->GetLoad() != nullptr) {
        restorePath = sRestoredPath;
      }
      sRestoredPath.clear();
    }

    if (!restorePath.empty()) {
      // The replay goes on from the saved game's: its header and every command up to the saved beat, then what this
      // game dispatches. A viewer plays it from the start of the game to the end, as one game.
      SLoadedSave save;
      std::string why;
      if (!LoadSave(restorePath, false, save, why, true) || save.replay.empty()) {
        scfa::Logf(
          "SAVE: this game starts from a multiplayer save with no replay, so it isn't recorded%s%s",
          why.empty() ? "" : ": ",
          why.c_str()
        );
        return nullptr;
      }
      std::unique_ptr<scfa::Stream> stream = REJOIN_WrapRecording(std::move(sink));
      stream->Write(save.replay.data(), save.replay.size());
      REJOIN_SealRecordingAt(stream.get(), static_cast<int>(save.replayBeats));
      scfa::Logf(
        "SAVE: this game's replay starts with the saved game's: %u beats, %zu bytes",
        save.replayBeats,
        save.replay.size()
      );
      return stream;
    }

    // Issue #725: a player that took its seat mid-game from a save goes on from the recording sent with it, as above.
    std::vector<char> received;
    int receivedBeats = 0;
    if (REJOIN_TakeReceivedRecording(received, receivedBeats)) {
      std::unique_ptr<scfa::Stream> stream = REJOIN_WrapRecording(std::move(sink));
      stream->Write(received.data(), received.size());
      REJOIN_SealRecordingAt(stream.get(), receivedBeats);
      scfa::Logf(
        "TAKEOVER: this game's replay starts with the recording that came with the save: %d beats, %zu bytes",
        receivedBeats,
        received.size()
      );
      return stream;
    }

    // A game that can be saved keeps a copy of its recording, which its saves take (issue #608); so does one that
    // takes players back after a restart (issue #275).
    const bool keep = net_RejoinAccept != 0 || canBeSaved;
    std::unique_ptr<scfa::Stream> stream = keep ? REJOIN_WrapRecording(std::move(sink)) : std::move(sink);
    VCR_WriteReplayHeader(*stream, sessionInfo);
    if (keep) {
      REJOIN_SealRecordingHeader(stream.get());
    }
    return stream;
  }

  bool SESSIONSAVE_Arm(
    const std::string& path,
    std::vector<std::pair<std::string, std::string>> replacements,
    std::string& why
  )
  {
    SMultiplayerSaveInfo info;
    if (!SESSIONSAVE_ReadInfo(path, info)) {
      why = "This isn't a multiplayer save.";
      return false;
    }
    if (info.build != BuildId()) {
      why = "The save was written by another build (" + info.build + ").";
      return false;
    }
    SArmedRestore armed;
    armed.armed = true;
    armed.path = path;
    armed.saveId = info.saveId;
    armed.replacements = std::move(replacements);
    sArmed = std::move(armed);
    scfa::Logf("SAVE: the next game starts from multiplayer save %s (%s)", HexId(info.saveId).c_str(), path.c_str());
    return true;
  }

  std::string SESSIONSAVE_FindSave(
    const std::string& folder,
    const std::string& idHex
  )
  {
    for (const std::string& path : SaveFiles(folder)) {
      SMultiplayerSaveInfo info;
      if (SESSIONSAVE_ReadInfo(path, info) && HexId(info.saveId) == idHex) {
        return path;
      }
    }
    return {};
  }

  bool SESSIONSAVE_ArmAsSeated(
    const std::string& path,
    std::string& why
  )
  {
    if (!SESSIONSAVE_Arm(path, {}, why)) {
      return false;
    }
    sArmed.anySeats = true;
    return true;
  }

  void SESSIONSAVE_LobbyClosed()
  {
    sServed = SServedSave{};
    if (sFetch.phase == EFetch::Fetching) {
      FailFetch("the lobby closed");
    }
  }

  // ---- A game on a server (issue #577) ----

  namespace
  {
    /**
     * A server that doesn't answer an ask in this long doesn't run save votes (an older server).
     */
    constexpr double kRemoteAskSeconds = 10.0;

    std::mutex sRemoteLock;
    SRemoteSaveVote sRemoteVote;
    Clock::time_point sRemoteVoteAt{};
    Clock::time_point sRemoteAskedAt{};
    bool sRemoteAsked{false};
  } // namespace

  void SESSIONSAVE_SetRemoteVote(
    SRemoteSaveVote vote
  )
  {
    std::scoped_lock lock(sRemoteLock);
    sRemoteVote = std::move(vote);
    sRemoteVoteAt = Clock::now();
    sRemoteAsked = false;
  }

  void SESSIONSAVE_ClearRemoteVote()
  {
    std::scoped_lock lock(sRemoteLock);
    sRemoteVote = SRemoteSaveVote{};
    sRemoteAsked = false;
  }
} // namespace moho

namespace
{
  using namespace moho;

  void SetString(
    lua_State* const L,
    const char* const key,
    const std::string& value
  )
  {
    lua_pushstring(L, key);
    lua_pushstring(L, value.c_str());
    lua_settable(L, -3);
  }

  void SetNumber(
    lua_State* const L,
    const char* const key,
    const double value
  )
  {
    lua_pushstring(L, key);
    lua_pushnumber(L, static_cast<lua_Number>(value));
    lua_settable(L, -3);
  }

  void SetBool(
    lua_State* const L,
    const char* const key,
    const bool value
  )
  {
    lua_pushstring(L, key);
    lua_pushboolean(L, value ? 1 : 0);
    lua_settable(L, -3);
  }

  /**
   * bool, reason = ScfaSave_Available()
   */
  int AvailableBody(
    lua_State* const L
  )
  {
    SSessionSaveWorld world;
    std::string why = "No multiplayer game is running.";
    bool ok = false;
    if (gSessionSaveRemoteAsk != nullptr) {
      ok = true; // a game on a server: the server decides who votes (issue #577)
    } else if (CurrentWorld(world) && world.manager->mClients.size() > 1u) {
      std::scoped_lock managerLock(world.manager->mLock);
      ok = SaveAvailable(*world.manager, &why);
    }
    lua_pushboolean(L, ok ? 1 : 0);
    lua_pushstring(L, ok ? "" : why.c_str());
    return 2;
  }

  /**
   * bool, reason = ScfaSave_Request([rehost]): asks every active player to agree to a save; with rehost true, to save
   * at the beat where the game leaves the players who dropped out, for a new lobby without them (issue #580).
   */
  int RequestBody(
    lua_State* const L
  )
  {
    std::string why;
    bool ok = false;
    if (gSessionSaveRemoteAsk != nullptr) {
      // Issue #577: the server runs the vote; "Save and rehost" is a lockstep game's (its dropped players' seats).
      if (lua_toboolean(L, 1) != 0) {
        why = "A game on a server keeps the seats of players who dropped out; save it with a normal vote.";
      } else if (!gSessionSaveRemoteAsk()) {
        why = "The server can't be reached.";
      } else {
        std::scoped_lock lock(sRemoteLock);
        sRemoteAsked = true;
        sRemoteAskedAt = Clock::now();
        ok = true;
      }
    } else {
      ok = RequestVote(why, lua_toboolean(L, 1) != 0);
    }
    lua_pushboolean(L, ok ? 1 : 0);
    lua_pushstring(L, why.c_str());
    return 2;
  }

  /**
   * ScfaSave_Answer(yes): this player's answer to the running vote.
   */
  int AnswerBody(
    lua_State* const L
  )
  {
    if (gSessionSaveRemoteAnswer != nullptr) {
      (void)gSessionSaveRemoteAnswer(lua_toboolean(L, 1) != 0); // issue #577: the server counts it
      return 0;
    }
    AnswerVote(lua_toboolean(L, 1) != 0);
    return 0;
  }

  /**
   * ScfaSave_State() for a game on a server (issue #577): the vote the server last reported.
   */
  int RemoteStateBody(
    lua_State* const L
  )
  {
    lua_newtable(L);
    lua_pushstring(L, "dropped");
    lua_newtable(L);
    lua_settable(L, -3);
    std::scoped_lock lock(sRemoteLock);
    SRemoteSaveVote vote = sRemoteVote;
    const double sinceAsk = std::chrono::duration<double>(Clock::now() - sRemoteAskedAt).count();
    if (sRemoteAsked && sinceAsk > kRemoteAskSeconds) {
      vote = SRemoteSaveVote{};
      vote.phase = "failed";
      vote.text = "No save: the server didn't answer. It may not save games.";
    }
    double left = vote.secondsLeft;
    if (vote.phase == "voting") {
      left = std::max(0.0, left - std::chrono::duration<double>(Clock::now() - sRemoteVoteAt).count());
    }
    SetBool(L, "rehost", false);
    SetString(L, "phase", vote.phase);
    SetString(L, "text", vote.text);
    SetString(L, "path", vote.path);
    SetString(L, "asker", vote.asker);
    SetBool(L, "askerIsLocal", vote.askerIsLocal);
    SetNumber(L, "secondsLeft", left);
    bool canAnswer = false;
    lua_pushstring(L, "voters");
    lua_newtable(L);
    int row = 1;
    for (const SRemoteSaveVoter& voter : vote.voters) {
      lua_pushnumber(L, static_cast<lua_Number>(row++));
      lua_newtable(L);
      SetString(L, "name", voter.name);
      SetString(L, "answer", voter.answer);
      SetBool(L, "isLocal", voter.isLocal);
      lua_settable(L, -3);
      canAnswer = canAnswer || (voter.isLocal && voter.answer == "waiting");
    }
    lua_settable(L, -3);
    SetBool(L, "canAnswer", vote.phase == "voting" && canAnswer);
    return 1;
  }

  /**
   * table = ScfaSave_State(): phase, text, path, asker, secondsLeft, canAnswer, rehost, voters = { {name, answer,
   * isLocal} }, dropped = { name } (players who dropped out, for "Save and rehost").
   */
  int StateBody(
    lua_State* const L
  )
  {
    if (gSessionSaveRemoteAsk != nullptr) {
      return RemoteStateBody(L);
    }
    lua_newtable(L);
    SSessionSaveWorld world;
    if (!CurrentWorld(world)) {
      SetString(L, "phase", "idle");
      return 1;
    }
    CClientManagerImpl& manager = *world.manager;
    std::scoped_lock managerLock(manager.mLock);
    // Players who dropped out with an army still in the game: "Save and rehost" is offered for them (issue #580).
    lua_pushstring(L, "dropped");
    lua_newtable(L);
    {
      int row = 1;
      for (const int index : DroppedPlayers(manager, world)) {
        for (CClientBase* const client : manager.mClients) {
          if (client != nullptr && client->GetIndex() == index) {
            lua_pushnumber(L, static_cast<lua_Number>(row++));
            lua_pushstring(L, client->GetNickname().c_str());
            lua_settable(L, -3);
          }
        }
      }
    }
    lua_settable(L, -3);
    std::scoped_lock lock(sLock);
    if (sVote.manager != &manager) {
      SetString(L, "phase", "idle");
      return 1;
    }
    const int local = LocalIndex(manager);
    SetBool(L, "rehost", sVote.rehost);
    SetString(L, "phase", PhaseName(sVote.phase));
    SetString(L, "text", sVote.text);
    SetString(L, "path", sVote.path);
    auto nameOf = [&](const int index) -> std::string {
      for (CClientBase* const client : manager.mClients) {
        if (client != nullptr && client->GetIndex() == index) {
          return client->GetNickname().c_str();
        }
      }
      return {};
    };
    SetString(L, "asker", sVote.initiator >= 0 ? nameOf(sVote.initiator) : std::string());
    SetBool(L, "askerIsLocal", sVote.initiator == local);
    const double left = std::chrono::duration<double>(sVote.deadline - Clock::now()).count();
    SetNumber(L, "secondsLeft", sVote.phase == EPhase::Voting ? std::max(0.0, left) : 0.0);
    const bool localVoter = std::find(sVote.voters.begin(), sVote.voters.end(), local) != sVote.voters.end();
    SetBool(
      L,
      "canAnswer",
      sVote.phase == EPhase::Voting && localVoter && local >= 0 &&
        static_cast<std::size_t>(local) < sVote.answers.size() && sVote.answers[local] == -1
    );
    lua_pushstring(L, "voters");
    lua_newtable(L);
    int row = 1;
    for (const int voter : sVote.voters) {
      lua_pushnumber(L, static_cast<lua_Number>(row++));
      lua_newtable(L);
      SetString(L, "name", nameOf(voter));
      const std::int8_t answer =
        voter >= 0 && static_cast<std::size_t>(voter) < sVote.answers.size() ? sVote.answers[voter] : -1;
      SetString(L, "answer", answer == 1 ? "yes" : (answer == 0 ? "no" : "waiting"));
      SetBool(L, "isLocal", voter == local);
      lua_settable(L, -3);
    }
    lua_settable(L, -3);
    return 1;
  }

  void PushInfo(
    lua_State* const L,
    const SMultiplayerSaveInfo& info,
    const std::string& path
  )
  {
    lua_newtable(L);
    SetString(L, "path", path);
    SetString(L, "id", HexId(info.saveId));
    SetString(L, "map", info.map);
    SetString(L, "localPlayer", info.localPlayer);
    SetString(L, "build", info.build);
    SetBool(L, "sameBuild", info.build == BuildId());
    SetNumber(L, "time", static_cast<double>(info.unixTime));
    SetNumber(L, "beat", static_cast<double>(info.simBeat));
    SetNumber(L, "gameSeconds", static_cast<double>(info.gameTick) / 10.0);
    lua_pushstring(L, "players");
    lua_newtable(L);
    int row = 1;
    for (const SMultiplayerSavePlayer& player : info.players) {
      lua_pushnumber(L, static_cast<lua_Number>(row++));
      lua_newtable(L);
      SetString(L, "name", player.name);
      SetNumber(L, "ownerId", player.ownerId);
      SetNumber(L, "army", player.army + 1); // Lua counts armies from 1
      SetNumber(L, "source", player.sourceIndex);
      SetBool(L, "connected", player.connected);
      lua_settable(L, -3);
    }
    lua_settable(L, -3);
  }

  /**
   * table ScfaSave_List(): the multiplayer saves in the save folder, newest last.
   */
  int ListBody(
    lua_State* const L
  )
  {
    lua_newtable(L);
    int row = 1;
    for (const std::string& path : SaveFiles()) {
      SMultiplayerSaveInfo info;
      if (!SESSIONSAVE_ReadInfo(path, info)) {
        continue;
      }
      lua_pushnumber(L, static_cast<lua_Number>(row++));
      PushInfo(L, info, path);
      lua_settable(L, -3);
    }
    return 1;
  }

  /**
   * string|nil ScfaSave_Find(id): a save in the save folder with that id (any player's copy).
   */
  int FindBody(
    lua_State* const L
  )
  {
    const char* const id = lua_tostring(L, 1);
    if (id == nullptr) {
      return 0;
    }
    for (const std::string& path : SaveFiles()) {
      SMultiplayerSaveInfo info;
      if (SESSIONSAVE_ReadInfo(path, info) && HexId(info.saveId) == id) {
        lua_pushstring(L, path.c_str());
        return 1;
      }
    }
    return 0;
  }

  /**
   * table|nil, why = ScfaSave_Launch(path): the save's own header plus what the game was launched with: scenario
   * (the ScenarioInfo table, options included) and armies[i] (each army's player options as the lobby gave them).
   */
  int LaunchBody(
    lua_State* const L
  )
  {
    const char* const path = lua_tostring(L, 1);
    LuaPlus::LuaState* const state = SCR_ResolveBindingState(L);
    SLoadedSave save;
    std::string why = "No file given.";
    SSavedGameHeader header{};
    if (
      path == nullptr || state == nullptr || !LoadSave(path, false, save, why) || !ReadLaunchHeader(save.header, header)
    ) {
      lua_pushnil(L);
      lua_pushstring(L, why.empty() ? "The save's launch settings can't be read." : why.c_str());
      return 2;
    }
    PushInfo(L, save.info, path);
    LuaPlus::LuaObject scenario;
    (void)SCR_FromString(&scenario, header.mScenarioInfoText, state);
    lua_pushstring(L, "scenario");
    scenario.PushStack(L);
    lua_settable(L, -3);
    lua_pushstring(L, "armies");
    lua_newtable(L);
    if (header.mLaunchInfo != nullptr) {
      if (const LaunchInfoNew* const launch = header.mLaunchInfo->GetNew(); launch != nullptr) {
        for (std::size_t army = 0; army < launch->mStrVec.size(); ++army) {
          LuaPlus::LuaObject options;
          (void)SCR_FromString(&options, launch->mStrVec[army], state);
          lua_pushnumber(L, static_cast<lua_Number>(army + 1));
          options.PushStack(L);
          lua_settable(L, -3);
        }
      }
    }
    lua_settable(L, -3);
    SetString(L, "gameMods", header.mLaunchInfo != nullptr ? header.mLaunchInfo->mGameMods.c_str() : "");
    return 1;
  }

  /**
   * bool, why = ScfaSave_Arm(path [, { [savedName] = nameNowInSeat }]): this client's next game starts from the save.
   */
  int ArmBody(
    lua_State* const L
  )
  {
    const char* const path = lua_tostring(L, 1);
    std::vector<std::pair<std::string, std::string>> replacements;
    if (lua_istable(L, 2)) {
      lua_pushnil(L);
      while (lua_next(L, 2) != 0) {
        const char* const saved = lua_tostring(L, -2);
        const char* const now = lua_tostring(L, -1);
        if (saved != nullptr && now != nullptr) {
          replacements.emplace_back(saved, now);
        }
        lua_pop(L, 1);
      }
    }
    std::string why = "This isn't a multiplayer save.";
    const bool ok = path != nullptr && SESSIONSAVE_Arm(path, std::move(replacements), why);
    lua_pushboolean(L, ok ? 1 : 0);
    lua_pushstring(L, ok ? "" : why.c_str());
    return 2;
  }

  /**
   * bool, why = ScfaSave_Fetch(hostId, id): asks the lobby player hostId for their copy of save `id`.
   */
  int FetchBody(
    lua_State* const L
  )
  {
    const char* const host = lua_tostring(L, 1);
    const char* const id = lua_tostring(L, 2);
    std::string why = "ScfaSave_Fetch(hostId, id) takes two strings.";
    const bool ok = host != nullptr && id != nullptr && SESSIONSAVE_StartFetch(platform::ReadInt(host), id, why);
    lua_pushboolean(L, ok ? 1 : 0);
    lua_pushstring(L, ok ? "" : why.c_str());
    return 2;
  }

  /**
   * table ScfaSave_FetchState(): phase (idle, fetching, done, failed), id, received, total, path, text.
   */
  int FetchStateBody(
    lua_State* const L
  )
  {
    const SSaveFetchState fetch = SESSIONSAVE_FetchState();
    lua_newtable(L);
    SetString(L, "phase", fetch.phase);
    SetString(L, "id", fetch.id);
    SetNumber(L, "received", static_cast<double>(fetch.received));
    SetNumber(L, "total", static_cast<double>(fetch.total));
    SetString(L, "path", fetch.path);
    SetString(L, "text", fetch.text);
    return 1;
  }

  /**
   * ScfaSave_Disarm(): the next game starts fresh.
   */
  int DisarmBody(
    lua_State* const L
  )
  {
    (void)L;
    if (sArmed.armed) {
      scfa::Logf("SAVE: the next game starts fresh");
    }
    sArmed = SArmedRestore{};
    sServed = SServedSave{};
    return 0;
  }

  /**
   * string|nil ScfaSave_Armed(): the save id the next game starts from.
   */
  int ArmedBody(
    lua_State* const L
  )
  {
    if (!sArmed.armed) {
      return 0;
    }
    lua_pushstring(L, HexId(sArmed.saveId).c_str());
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

  void RegisterSessionSaveBindings()
  {
    static moho::CScrLuaBinder available(
      moho::SCR_UserLuaInitSet(),
      "ScfaSave_Available",
      &Binding<&AvailableBody>,
      nullptr,
      "<global>",
      "bool, reason ScfaSave_Available() - whether this multiplayer game can be saved by a vote."
    );
    static moho::CScrLuaBinder request(
      moho::SCR_UserLuaInitSet(),
      "ScfaSave_Request",
      &Binding<&RequestBody>,
      nullptr,
      "<global>",
      "bool, reason ScfaSave_Request([rehost]) - asks every active player to agree to save the game (and rehost it)."
    );
    static moho::CScrLuaBinder answer(
      moho::SCR_UserLuaInitSet(),
      "ScfaSave_Answer",
      &Binding<&AnswerBody>,
      nullptr,
      "<global>",
      "ScfaSave_Answer(yes) - this player's answer to the running save vote."
    );
    static moho::CScrLuaBinder state(
      moho::SCR_UserLuaInitSet(),
      "ScfaSave_State",
      &Binding<&StateBody>,
      nullptr,
      "<global>",
      "table ScfaSave_State() - the save vote: phase, text, path, asker, askerIsLocal, secondsLeft, canAnswer, voters."
    );
    static moho::CScrLuaBinder list(
      moho::SCR_UserLuaInitSet(),
      "ScfaSave_List",
      &Binding<&ListBody>,
      nullptr,
      "<global>",
      "table ScfaSave_List() - the multiplayer saves in the save folder: path, id, map, time, beat, players, sameBuild."
    );
    static moho::CScrLuaBinder find(
      moho::SCR_UserLuaInitSet(),
      "ScfaSave_Find",
      &Binding<&FindBody>,
      nullptr,
      "<global>",
      "string ScfaSave_Find(id) - the path of a multiplayer save with that id, or nil."
    );
    static moho::CScrLuaBinder launch(
      moho::SCR_UserLuaInitSet(),
      "ScfaSave_Launch",
      &Binding<&LaunchBody>,
      nullptr,
      "<global>",
      "table, why ScfaSave_Launch(path) - a save's header with the scenario and each army's player options."
    );
    static moho::CScrLuaBinder arm(
      moho::SCR_UserLuaInitSet(),
      "ScfaSave_Arm",
      &Binding<&ArmBody>,
      nullptr,
      "<global>",
      "bool, why ScfaSave_Arm(path [, replacements]) - the next game starts from this multiplayer save."
    );
    static moho::CScrLuaBinder fetch(
      moho::SCR_UserLuaInitSet(),
      "ScfaSave_Fetch",
      &Binding<&FetchBody>,
      nullptr,
      "<global>",
      "bool, why ScfaSave_Fetch(hostId, id) - gets a lobby player's copy of a multiplayer save."
    );
    static moho::CScrLuaBinder fetchState(
      moho::SCR_UserLuaInitSet(),
      "ScfaSave_FetchState",
      &Binding<&FetchStateBody>,
      nullptr,
      "<global>",
      "table ScfaSave_FetchState() - the save being fetched: phase, id, received, total, path, text."
    );
    static moho::CScrLuaBinder disarm(
      moho::SCR_UserLuaInitSet(),
      "ScfaSave_Disarm",
      &Binding<&DisarmBody>,
      nullptr,
      "<global>",
      "ScfaSave_Disarm() - the next game starts fresh."
    );
    static moho::CScrLuaBinder armed(
      moho::SCR_UserLuaInitSet(),
      "ScfaSave_Armed",
      &Binding<&ArmedBody>,
      nullptr,
      "<global>",
      "string ScfaSave_Armed() - the id of the save the next game starts from, or nil."
    );
  }

  struct SessionSaveLuaBootstrap
  {
    SessionSaveLuaBootstrap()
    {
      RegisterSessionSaveBindings();
    }
  };

  SessionSaveLuaBootstrap gSessionSaveLuaBootstrap;
} // namespace

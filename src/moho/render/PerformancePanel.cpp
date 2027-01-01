// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (see PerformancePanel.h).

#include "moho/render/PerformancePanel.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <exception>
#include <expected>
#include <filesystem>
#include <future>
#include <initializer_list>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "lua/LuaObject.h"
#include "moho/app/FetchedFiles.h"
#include "moho/console/CConCommand.h"
#include "moho/console/CConFunc.h"
#include "moho/core/PaceLog.h"
#include "moho/core/Thread.h"
#include "moho/misc/StartupHelpers.h"
#include "moho/render/DynamicResolution.h"
#include "moho/render/FrameLimiter.h"
#include "moho/render/PerformanceJson.h"
#include "moho/render/PerformancePlace.h"
#include "moho/render/PerformanceReading.h"
#include "moho/render/d3d/CD3DDevice.h"
#include "moho/render/d3d/CD3DFont.h"
#include "moho/render/d3d/CD3DPrimBatcher.h"
#include "moho/render/textures/CD3DBatchTexture.h"
#include "moho/sim/CWldSession.h"
#include "moho/net/CClientManagerImpl.h"
#include "moho/net/NetlinkPeers.h"
#include "moho/sim/ISTIDriver.h"
#include "moho/sim/ISessionListener.h"
#include "moho/sim/SimDriver.h"
#include "moho/ui/UiPlacement.h"
#include "moho/ui/UiShape.h"
#include "remote/client/ServerConnect.h"
#include "remote/client/ServerLaneMeter.h"
#include "platform/GiveWay.h"
#include "platform/Platform.h"
#include "platform/ProcessUsage.h"
#include "platform/Processors.h"
#include "scfa/core/utils/Global.h"
#include "scfa/core/utils/Logging.h"
#include "scfa/core/utils/SharedPtrUtils.h"
#include "scfa/gal/Device.hpp"
#include "scfa/gal/DrawStatistics.h"
#include "scfa/gal/FrameCounters.h"
#include "scfa/gal/backends/common/DynamicResolution.h"
#include "update/Utf8Path.h"

namespace moho::perfpanel
{
  bool ren_PerformancePanel = false;

  static TConVar<bool> gTConVar_ren_PerformancePanel(
    "ren_PerformancePanel",
    "The performance panel (also the key for the frames per second): FPS and its 1% low, the simulation's speed, the "
    "processor's load and the game's part of it, the game's use of GPU and memory, and what limits the frame rate. "
    "Default 0.",
    &ren_PerformancePanel
  );

  int ren_PerformancePanelTab = 0;

  static TConVar<int> gTConVar_ren_PerformancePanelTab(
    "ren_PerformancePanelTab",
    "The performance panel's tab: 0 Overview (default), 1 Graphics, 2 CPU, 3 Simulation, 4 Network.",
    &ren_PerformancePanelTab
  );

  bool ren_PerformancePanelLarge = false;

  static TConVar<bool> gTConVar_ren_PerformancePanelLarge(
    "ren_PerformancePanelLarge",
    "The performance panel as the large window with tabs, bars and the graph of the frame times. Default 0: the small "
    "one, with the same numbers.",
    &ren_PerformancePanelLarge
  );

  namespace
  {
    using Clock = std::chrono::steady_clock;

    /**
     * How the panel looks: the interface tells it with `ren_PerformancePanelStyle`, so that it wears its colours.
     */
    struct Style
    {
      std::uint32_t glow = 0xFF8ED3DEu;
      std::uint32_t label = 0xFF8FB4BCu;
      std::uint32_t text = 0xFFF2FDFFu;
      std::uint32_t tint = 0xFF0A161Bu;
      std::string face = "Arial";
    };
    Style sStyle;

    /**
     * The colours of the score panel's meter for a frame rate that is good, fair and bad.
     */
    constexpr std::uint32_t kGood = 0xFF8FE06Au;
    constexpr std::uint32_t kLow = 0xFFFFC04Au;
    constexpr std::uint32_t kVeryLow = 0xFFFF5A4Au;

    [[nodiscard]] constexpr std::uint32_t Faded(
      const std::uint32_t color,
      const std::uint32_t alpha
    ) noexcept
    {
      return (color & 0x00FFFFFFu) | (alpha << 24U);
    }

    /**
     * A pale shade of the faction's colour, for bars that say how much and not how well. Cybran's red and Seraphim's
     * yellow would else look like a warning.
     */
    [[nodiscard]] std::uint32_t Pale(
      const std::uint32_t color
    ) noexcept
    {
      std::uint32_t pale = 0xFF000000u;
      for (const unsigned shift : {0u, 8u, 16u}) {
        const std::uint32_t part = (color >> shift) & 0xFFu;
        pale |= (part + (0xE0u - std::min(part, 0xE0u)) * 3u / 4u) << shift;
      }
      return pale;
    }

    [[nodiscard]] std::uint32_t ColorOf(
      const State state,
      const std::uint32_t plain
    ) noexcept
    {
      switch (state) {
      case State::Good:
        return kGood;
      case State::Low:
        return kLow;
      case State::VeryLow:
        return kVeryLow;
      case State::Plain:
        break;
      }
      return plain;
    }

    /**
     * A value that stands because the game is paused: the same colour, half as strong.
     */
    [[nodiscard]] constexpr std::uint32_t Frozen(
      const std::uint32_t color,
      const bool frozen
    ) noexcept
    {
      return frozen ? Faded(color, 0x80u) : color;
    }

    /**
     * ren_PerformancePanelStyle <glow> <label> <text> <tint> <font...>, the colours as rrggbb.
     */
    void SetStyle(
      const fa::vector<fa::string>& args
    )
    {
      constexpr std::size_t kFont = 5;
      if (args.size() <= kFont) {
        return;
      }
      const auto color = [&](const std::size_t index) {
        return 0xFF000000u | static_cast<std::uint32_t>(std::strtoul(args[index].c_str(), nullptr, 16) & 0xFFFFFFu);
      };
      sStyle.glow = color(1);
      sStyle.label = color(2);
      sStyle.text = color(3);
      sStyle.tint = color(4);
      sStyle.face = args[kFont].c_str();
      for (std::size_t index = kFont + 1; index < args.size(); ++index) {
        sStyle.face += ' ';
        sStyle.face += args[index].c_str();
      }
    }

    CConFunc gCConFunc_ren_PerformancePanelStyle(
      "ren_PerformancePanelStyle",
      "The performance panel's look, set by the interface: glow, label, text and tint as rrggbb, font.",
      &SetStyle
    );

    Words sSay; ///< the interface's language
    History sHistory;
    std::vector<Row> sRows;
    std::vector<Pair> sPairs;
    std::vector<platform::processors::Kind> sKinds;
    std::optional<Reading> sReading;
    NetHistory sNet;
    double sLastNet = 0.0;
    double sStarted = 0.0;
    double sLastFrame = 0.0;
    double sLastUsage = 0.0;
    std::uint32_t sLastPresented = 0;
    std::uint64_t sMemoryTotal = 0;
    unsigned sCores = 0;
    const CWldSession* sMeasuredSession = nullptr;

    struct DumpRequest
    {
      std::filesystem::path path;
      const CWldSession* session;
    };
    std::optional<DumpRequest> sDump;
    /**
     * Finish waits for it. Its destructor would do so too late: exit() on Windows holds a lock that the thread needs.
     */
    [[clang::no_destroy]] std::future<void> sWriting;

    void ReportDump(
      const char* const message,
      const std::string& detail
    )
    {
      CON_Printf("ren_PerformanceDump: %s%s", message, detail.c_str());
      scfa::Logf("ren_PerformanceDump: %s%s", message, detail.c_str());
    }

    void DumpCommand(
      const fa::vector<fa::string>& args
    )
    {
      if (args.size() != 2U || args[1].empty()) {
        ReportDump("syntax: ren_PerformanceDump <file>", {});
        return;
      }
      RequestDump(args[1].c_str());
    }

    CConFunc gCConFunc_ren_PerformanceDump(
      "ren_PerformanceDump",
      "Write one performance reading to JSON: ren_PerformanceDump <file>.",
      &DumpCommand
    );

    [[nodiscard]] const CWldSession* PlayingSession()
    {
      const CWldSession* const session = WLD_GetActiveSession();
      return session != nullptr && WLD_GetFrameAction() == EWldFrameAction::Playing ? session : nullptr;
    }

    /**
     * Below the frame, which does not wait for it. It may wait for the lock of the log: the caller writes there.
     */
    [[nodiscard]] std::expected<void, std::string> WriteDump(
      const std::filesystem::path& path,
      const Reading& reading
    )
    {
      const auto giveWay = platform::GiveWay();
      try {
        return fetched::WriteWhole(path, ToJson(reading));
      } catch (const std::exception& error) {
        return std::unexpected(std::string(error.what()));
      }
    }

    [[nodiscard]] bool WriterAvailable()
    {
      return !sWriting.valid() || sWriting.wait_for(std::chrono::seconds::zero()) == std::future_status::ready;
    }

    /**
     * What a press can hit: a tab, or a key. The window's thread asks, so both sides lock.
     */
    struct Hit
    {
      float left = 0.0f;
      float top = 0.0f;
      float right = 0.0f;
      float bottom = 0.0f;
      int tab = kCross;
      static constexpr int kCross = -1;
      static constexpr int kNext = -2; ///< on a small screen one name stands for all tabs, and goes on to the next
      static constexpr int kSize = -3; ///< the arrow: large or small
      static constexpr int kGrip = -4; ///< the dots: the panel moves with the mouse

      [[nodiscard]] bool Has(
        const float x,
        const float y
      ) const noexcept
      {
        return x >= left && x < right && y >= top && y < bottom;
      }
    };
    std::mutex sHitsMutex;
    std::vector<Hit> sHits;
    std::optional<Hit> sPressed;

    /**
     * Where the mouse is, and what it holds down: for the look of what it can press. Behind sHitsMutex.
     */
    struct Pointer
    {
      float x = -1.0f;
      float y = -1.0f;
      std::optional<int> pressed;

      [[nodiscard]] bool Over(
        const Hit& hit
      ) const noexcept
      {
        return hit.Has(x, y);
      }

      [[nodiscard]] bool Presses(
        const Hit& hit
      ) const noexcept
      {
        return pressed == hit.tab && Over(hit);
      }
    };
    Pointer sPointer;

    /**
     * The panel as it was last drawn. Behind sHitsMutex, as are the drag and the place.
     */
    struct Drawn
    {
      Corner corner;
      Size panel;
      Size screen;
    };
    Drawn sDrawn;
    std::optional<Drag> sDrag;
    std::optional<Place> sPlace; ///< where the player has put it; nothing: the panel finds its place itself
    bool sPlaceRead = false;     ///< sPlace is what the preferences say, or newer

    constexpr const char* kPlacePreference = "Windows.PerformancePanel";
    constexpr const char* kPlaceRightPreference = "Windows.PerformancePanel.right";
    constexpr const char* kPlaceTopPreference = "Windows.PerformancePanel.top";

    /**
     * The place that the preferences hold, once.
     */
    void ReadPlace()
    {
      if (sPlaceRead) {
        return;
      }
      sPlaceRead = true;
      if (IUserPrefs* const prefs = USER_GetPreferences(); prefs != nullptr) {
        sPlace =
          PlaceFrom(prefs->GetNumber(kPlaceRightPreference, -1.0f), prefs->GetNumber(kPlaceTopPreference, -1.0f));
      }
    }

    /**
     * Writes the place at once, as the interface does with its options: a game that crashes keeps it too.
     */
    void SavePlace(
      const std::optional<Place> place
    )
    {
      IUserPrefs* const prefs = USER_GetPreferences();
      if (prefs == nullptr) {
        return;
      }
      if (place) {
        prefs->SetNumber(kPlaceRightPreference, place->right);
        prefs->SetNumber(kPlaceTopPreference, place->top);
      } else {
        const std::lock_guard<std::recursive_mutex> lock(USER_PreferencesLock()); // the nil is of its Lua state
        LuaPlus::LuaObject nothing;
        nothing.AssignNil(static_cast<LuaPlus::LuaState*>(prefs->GetState()));
        prefs->SetObject(kPlacePreference, &nothing);
      }
      USER_SavePreferences();
    }

    /**
     * The mouse holds nothing of the panel any more; a place that it has dragged the panel to is kept.
     */
    void LetGo()
    {
      std::optional<Place> moved;
      {
        const std::lock_guard lock(sHitsMutex);
        if (sDrag && sDrag->Moved()) {
          moved = sPlace;
        }
        sDrag.reset();
        sPressed.reset();
      }
      if (moved) {
        SavePlace(moved);
      }
    }

    /**
     * Back to the place that the panel finds itself, also after a restart.
     */
    void ResetPlace()
    {
      {
        const std::lock_guard lock(sHitsMutex);
        sDrag.reset();
        sPlace.reset();
        sPlaceRead = true;
      }
      SavePlace(std::nullopt);
    }

    CConFunc gCConFunc_ren_PerformancePanelReset(
      "ren_PerformancePanelReset",
      "Puts the performance panel back to its own place, after it was moved by the dots beside its arrow. So does a "
      "double click on the dots.",
      [](const fa::vector<fa::string>&) {
        ResetPlace();
      }
    );

    Page sShownPage = Page::Overview;

    [[nodiscard]] Page OpenPage() noexcept
    {
      return static_cast<Page>(std::clamp(ren_PerformancePanelTab, 0, static_cast<int>(kPages) - 1));
    }

    Clock::time_point sHeldSince{};
    float sLimitWaitMs = 0.0f;

    [[nodiscard]] double Now() noexcept
    {
      return std::chrono::duration<double>(Clock::now().time_since_epoch()).count();
    }

    [[nodiscard]] Usage ReadNow(
      const double now
    )
    {
      Usage usage;
      usage.at = now;
      const platform::process::Usage process = platform::process::ReadUsage();
      usage.cpuSeconds = process.cpuSeconds;
      usage.memory = process.memory;
      usage.memoryTotal = sMemoryTotal;
      usage.processors = platform::processors::ReadTimes();

      scfa::gal::DeviceRuntimeInfo info{};
      if (
        scfa::gal::Device* const device = scfa::gal::Device::GetInstance();
        device != nullptr && device->GetRuntimeInfo(info) && info.localUsage != 0
      ) {
        usage.videoMemory = info.localUsage;
        usage.videoMemoryTotal = info.localBudget;
      }
      usage.gpuMs = scfa::gal::gFrameCounters.gpuMs;
      usage.gpuFrames = scfa::gal::gFrameCounters.gpuFrames;
      usage.displayed = scfa::gal::gFrameCounters.displayed;
      usage.displayedKnown = scfa::gal::gFrameCounters.displayedKnown;

      if (const CWldSession* const session = WLD_GetActiveSession(); session != nullptr) {
        // With the part of the next tick that the picture has moved on already: whole ticks alone would make a tenth of
        // the speed jump to and fro. Before the first tick the map is still loading, and no speed is late.
        if (session->mGameTick > 0) {
          usage.gameTick = static_cast<double>(session->mGameTick) +
            static_cast<double>(std::clamp(session->mTimeSinceLastTick, 0.0f, 1.0f));
        }
        usage.paused = session->IsStanding();
        usage.over = session->IsGameOver != 0;
        if (ISTIDriver* const driver = WLD_GetDriver(); driver != nullptr) {
          if (CClientManagerImpl* const clients = driver->GetClientManager(); clients != nullptr) {
            // A step of the speed is a tenth of a power of ten, as SimDriver.cpp paces the ticks by it.
            usage.speedTarget = std::pow(10.0, static_cast<double>(clients->GetSimRateRequested()) * 0.1);
          }
        }
      }
      return usage;
    }

    [[nodiscard]] CSimDriver* DriverOfTheGame()
    {
      return WLD_GetActiveSession() != nullptr ? dynamic_cast<CSimDriver*>(WLD_GetDriver()) : nullptr;
    }

    /**
     * Somebody at a computer. A replay has a client of its own beside this one, which holds nobody back.
     */
    [[nodiscard]] bool IsPlayer(
      const CWldSession* const session,
      const CSimDriver::SNetGraphPeer& peer,
      const CSimDriver::SNetGraphSample& sample
    ) noexcept
    {
      const bool replays = session != nullptr && session->IsReplay && peer.mClient != sample.mLocalClient;
      return !peer.mEjecting && !replays;
    }

    [[nodiscard]] std::optional<ServerLink> ReadServerLink()
    {
#if SCFA_SERVER_MODE // the server session is built only in server mode
      const scfa::remote::client::SServerLaneSnapshot lanes = scfa::remote::client::CServerLaneMeter::Get().Snapshot();
      if (lanes.active) {
        ServerLink server;
        if (const std::optional<scfa::remote::SServerLinkView> link = scfa::remote::ServerSessionLinkView()) {
          if (link->roundTrip) {
            server.pingMs = link->roundTrip->ms;
          }
          server.lossPercent = link->lossPercent;
          server.reconnects = static_cast<unsigned>(link->reconnects);
        }
        server.lateViews = lanes.interp.lateViews;
        server.late95Ms = lanes.interp.lateness95Ms;
        server.madeUp = lanes.interp.synthesized;
        server.missing = lanes.interp.underruns;
        server.waitedSeconds = lanes.interp.stallSeconds;
        server.catchUps = lanes.interp.catchUps;
        server.predicts = lanes.predict.on;
        server.corrections = lanes.predict.corrections;
        if (lanes.predict.corrections != 0) {
          server.correctionMean = lanes.predict.correctionSum / static_cast<double>(lanes.predict.corrections);
        }
        for (std::size_t lane = 0; lane < lanes.perSecond.size(); ++lane) {
          server.lanes.push_back(
            {scfa::remote::client::ServerLaneName(static_cast<scfa::remote::client::EServerLane>(lane)),
             lanes.perSecond[lane]}
          );
        }
        return server;
      }
#endif
      return std::nullopt;
    }

    [[nodiscard]] NetSample SampleNet(
      const double now
    )
    {
      NetSample net;
      net.at = now;
#if SCFA_SERVER_MODE // see above
      const scfa::remote::client::SServerLaneSnapshot lanes = scfa::remote::client::CServerLaneMeter::Get().Snapshot();
      if (lanes.active) {
        net.server = true;
        const CWldSession* const played = WLD_GetActiveSession();
        net.paused = played != nullptr && played->IsStanding();
        net.depth = lanes.interp.depth;
        net.target = lanes.interp.target;
        net.starved = lanes.interp.underruns + lanes.interp.stalls;
        for (const std::uint64_t bytes : lanes.total) {
          net.bytes += bytes;
        }
        if (const auto link = scfa::remote::ServerSessionLinkView(); link && link->roundTrip) {
          net.pingMs = static_cast<float>(link->roundTrip->ms);
        }
        return net;
      }
#endif
      CSimDriver* const driver = DriverOfTheGame();
      if (driver == nullptr) {
        return net;
      }
      CSimDriver::SNetGraphSample sample;
      driver->TakeNetGraphSample(sample);
      net.step = sample.mBeat;
      net.ready = sample.mReady;
      net.coming = sample.mPending;
      net.queued = sample.mQueued;
      const CWldSession* const session = WLD_GetActiveSession();
      net.paused = session != nullptr && session->IsStanding();
      net.wait = static_cast<Wait>(std::clamp(sample.mWaitKind, 0, static_cast<int>(Wait::Answer)));
      for (const CSimDriver::SNetGraphPeer& peer : sample.mPeers) {
        if (peer.mClient == sample.mLocalClient || !IsPlayer(session, peer, sample)) {
          continue;
        }
        net.pingMs = std::max(net.pingMs, peer.mPingMs);
        if (net.waitsFor.empty() && std::ranges::contains(sample.mWaitFor, peer.mClient)) {
          net.waitsFor = peer.mName;
        }
      }
      const auto links = NETLINK_GetSnapshot();
      net.counted = !links.peers.empty();
      for (const SNetlinkPeerInfo& link : links.peers) {
        net.sent += link.sent;
        net.received += link.received;
        net.resends += link.resends;
        net.copies += link.copies;
      }
      return net;
    }

    [[nodiscard]] Scene ReadScene()
    {
      Scene scene;
      if (CD3DDevice* const device = D3D_GetDevice(); device != nullptr) {
        scene.width = device->GetHeadWidth(0);
        scene.height = device->GetHeadHeight(0);
      }
      scene.worldShare = static_cast<double>(REN_RenderShareInUse());
      // Sync runs just before the device publishes these counters for the completed frame.
      const scfa::gal::DrawStatistics& drawn = scfa::gal::PendingDrawStatistics();
      scene.drawCalls = drawn.drawCalls;
      scene.triangles = drawn.primitives;
      scfa::gal::DeviceRuntimeInfo info{};
      if (
        scfa::gal::Device* const device = scfa::gal::Device::GetInstance();
        device != nullptr && device->GetRuntimeInfo(info)
      ) {
        scene.renderer = info.api.c_str();
        scene.vsync = info.vsync;
      }
      scene.kinds = sKinds;
      scene.server = ReadServerLink();
      scene.net = sNet.Read();
      CSimDriver* const driver = DriverOfTheGame();
      if (driver == nullptr) {
        return scene;
      }
      // The numbers of the net graph (Shift+F11), so that both windows say the same.
      CSimDriver::SNetGraphSample sample;
      driver->TakeNetGraphSample(sample);
      const SNetlinkSnapshot links = NETLINK_GetSnapshot();
      const CWldSession* const session = WLD_GetActiveSession();
      for (const CSimDriver::SNetGraphPeer& peer : sample.mPeers) {
        if (!IsPlayer(session, peer, sample)) {
          continue;
        }
        Player player{
          .name = peer.mName,
          .speed = std::pow(10.0, static_cast<double>(peer.mMaxSpeed) * 0.1),
          .here = peer.mClient == sample.mLocalClient
        };
        if (!player.here) {
          if (peer.mPingMs > 0.0f) { // 0: nothing of theirs was timed yet
            player.pingMs = static_cast<double>(peer.mPingMs);
          }
          ReadPlayerLink(player, links.peers, peer.mUid);
          player.behind = std::max(0, peer.mBehind);
        }
        scene.players.push_back(std::move(player));
      }
      return scene;
    }

    /**
     * Text whose digits all take the same room, so that a number does not move when a digit changes. The interface's
     * own font has digits of different widths.
     */
    class Writer
    {
    public:
      Writer(
        CD3DFont& font,
        CD3DPrimBatcher& batcher
      )
        : mFont(font)
        , mBatcher(batcher)
      {
        for (const char* const digit : {"0", "1", "2", "3", "4", "5", "6", "7", "8", "9"}) {
          const float width = mFont.GetAdvance(digit, -1);
          mDigit = std::max(mDigit, width);
          mNarrowest = std::min(mNarrowest, width);
        }
      }

      [[nodiscard]] float Width(
        const std::string& text
      ) const
      {
        if (mNarrowest == mDigit) {
          return mFont.GetAdvance(text.c_str(), -1);
        }
        float width = 0.0f;
        Each(text, [&](const std::string& part, const bool digit) {
          width += digit ? mDigit : mFont.GetAdvance(part.c_str(), -1);
        });
        return width;
      }

      /**
       * `text`, or as much of it as `room` holds, with three dots behind it.
       */
      [[nodiscard]] std::string Cut(
        std::string text,
        const float room
      ) const
      {
        if (Width(text) <= room) {
          return text;
        }
        while (!text.empty() && Width(text + "...") > room) {
          // A letter of several bytes goes as a whole.
          do {
            text.pop_back();
          } while (!text.empty() && (static_cast<unsigned char>(text.back()) & 0xC0u) == 0x80u);
        }
        return text + "...";
      }

      void Write(
        const std::string& text,
        float x,
        const float baseline,
        const std::uint32_t color
      ) const
      {
        const auto render = [&](const std::string& what, const float at) {
          const Vector3f xAxis{1.0f, 0.0f, 0.0f};
          const Vector3f yAxis{0.0f, -1.0f, 0.0f};
          (void)mFont.Render(what.c_str(), &mBatcher, {at, baseline, 0.0f}, xAxis, yAxis, color, 0.0f, scfa::NaN);
        };
        if (mNarrowest == mDigit) {
          render(text, std::round(x));
          return;
        }
        Each(text, [&](const std::string& part, const bool digit) {
          const float width = mFont.GetAdvance(part.c_str(), -1);
          render(part, digit ? x + (mDigit - width) * 0.5f : x);
          x += digit ? mDigit : width;
        });
      }

    private:
      /**
       * Calls `what` for each digit, and for each run of other characters.
       */
      template <typename What>
      static void Each(
        const std::string& text,
        const What& what
      )
      {
        const auto isDigit = [](const char c) {
          return c >= '0' && c <= '9';
        };
        for (std::size_t at = 0; at < text.size();) {
          std::size_t end = at + 1;
          if (!isDigit(text[at])) {
            while (end < text.size() && !isDigit(text[end])) {
              ++end;
            }
          }
          what(text.substr(at, end - at), isDigit(text[at]));
          at = end;
        }
      }

      CD3DFont& mFont;
      CD3DPrimBatcher& mBatcher;
      float mDigit = 0.0f;
      float mNarrowest = 1.0e9f;
    };

    /**
     * What both windows are drawn with: the interface's scale, font and colours, and the parts that they share.
     */
    class Canvas
    {
    public:
      Canvas(
        CD3DPrimBatcher& batcher,
        const Size screen,
        const std::optional<Place> place
      )
        : mBatcher(batcher)
        , mScreen(screen)
        , mPlace(place)
        , mScale(
            std::clamp(UiShapeGlobalScale() * UI_PixelsPerUnit(), 0.5f, 8.0f)
          ) // the interface's own, so a change of it is followed at once
        , mFont(CD3DFont::Create(std::max(8, static_cast<int>(std::lround(10.0f * mScale))), sStyle.face.c_str()))
      {
        if (HasFont()) {
          mWriter.emplace(*mFont.tex, batcher);
          pad = Pixels(10.0f);
          gap = Pixels(5.0f);
          wide = Pixels(14.0f);
          hair = Pixels(1.0f);
          thick = Pixels(2.0f);
          rowStep = std::round(mFont.tex->mHeight + mFont.tex->mExternalLeading + 4.0f * mScale);
          top = Pixels(8.0f);
        }
      }

      [[nodiscard]] bool HasFont() const noexcept
      {
        return mFont.tex != nullptr;
      }

      [[nodiscard]] const Writer& Text() const noexcept
      {
        return *mWriter;
      }

      /**
       * Units of the interface in whole pixels, at least one.
       */
      [[nodiscard]] float Pixels(
        const float units
      ) const noexcept
      {
        return std::max(1.0f, std::round(units * mScale));
      }

      [[nodiscard]] float ScreenWidth() const noexcept
      {
        return mScreen.width;
      }

      /**
       * Finds the place for a window of this size and returns its left edge: where the player has put it, else left of
       * the score, never past the screen's edge. On a narrow screen it would lie on the game's own buttons in the
       * middle of the upper edge, so it goes under them there.
       */
      [[nodiscard]] float Stand(
        const Size panel
      ) noexcept
      {
        float left = std::round(std::max(Pixels(8.0f), mScreen.width - 430.0f * mScale - panel.width));
        const bool onButtons = left < mScreen.width * 0.5f + 85.0f * mScale;
        top = Pixels(onButtons ? 72.0f : 8.0f);
        if (mPlace) {
          const Corner corner = CornerAt(*mPlace, panel, mScreen);
          left = std::round(corner.right - panel.width);
          top = std::round(corner.top);
        }
        drawn = {{left + panel.width, top}, panel, mScreen};
        return left;
      }

      /**
       * From the upper edge of a row to the line that its letters stand on.
       */
      [[nodiscard]] float Baseline() const noexcept
      {
        return std::round((rowStep - mFont.tex->mHeight) * 0.5f + mFont.tex->mAscent);
      }

      void Fill(
        const float x0,
        const float y0,
        const float x1,
        const float y1,
        const std::uint32_t color
      ) const
      {
        Quad(x0, y0, x1, y0, x1, y1, x0, y1, color);
      }

      /**
       * A stroke from one point to another; its ends are level.
       */
      void Stroke(
        const float x0,
        const float y0,
        const float x1,
        const float y1,
        const std::uint32_t color
      ) const
      {
        const float half = std::max(1.0f, mScale);
        Quad(x0 - half, y0, x0 + half, y0, x1 + half, y1, x1 - half, y1, color);
      }

      /**
       * The plate with its edge, and the brackets of the interface's frames in the corners.
       */
      void Plate(
        const float left,
        const float right,
        const float bottom
      ) const
      {
        mBatcher.SetTexture(CD3DBatchTexture::FromSolidColor(0xFFFFFFFFu));
        Fill(left, top, right, bottom, Faded(sStyle.tint, 0xD0u));
        const std::uint32_t edge = Faded(sStyle.glow, 0x60u);
        Fill(left, top, right, top + hair, edge);
        Fill(left, bottom - hair, right, bottom, edge);
        Fill(left, top, left + hair, bottom, edge);
        Fill(right - hair, top, right, bottom, edge);
        const float arm = Pixels(12.0f);
        for (const bool atRight : {false, true}) {
          for (const bool atBottom : {false, true}) {
            const float x0 = atRight ? right - arm : left;
            const float y0 = atBottom ? bottom - thick : top;
            Fill(x0, y0, x0 + arm, y0 + thick, sStyle.glow);
            const float x1 = atRight ? right - thick : left;
            const float y1 = atBottom ? bottom - arm : top;
            Fill(x1, y1, x1 + thick, y1 + arm, sStyle.glow);
          }
        }
      }

      /**
       * The room that the three buttons take at the right end of a row.
       */
      [[nodiscard]] float ButtonsWidth() const noexcept
      {
        return 3.0f * ButtonSide() + 2.0f * Pixels(4.0f);
      }

      /**
       * The dots, by which the mouse moves the panel, the arrow, down to open the large window and up to fold it, and
       * the cross. Each is a key of its own: a plate with an edge, bright under the mouse, filled while it is pressed.
       * The cross turns red, as it takes the panel away.
       */
      void Buttons(
        const float right,
        const bool large,
        const Pointer& pointer,
        std::vector<Hit>& hits
      ) const
      {
        const float side = ButtonSide();
        const float y0 = top + pad + rowStep - side - Pixels(1.0f);
        const float inset = std::round(side * 0.3f);
        const float signSide = side - 2.0f * inset;

        const float cross = right - pad - side;
        const std::uint32_t crossSign =
          Key({cross, y0, cross + side, y0 + side, Hit::kCross}, kVeryLow, false, pointer, hits);
        const float x0 = cross + inset;
        const float y1 = y0 + inset;
        Stroke(x0, y1, x0 + signSide, y1 + signSide, crossSign);
        Stroke(x0 + signSide, y1, x0, y1 + signSide, crossSign);

        const float arrow = cross - Pixels(4.0f) - side;
        const std::uint32_t arrowSign =
          Key({arrow, y0, arrow + side, y0 + side, Hit::kSize}, sStyle.glow, large, pointer, hits);
        const float a0 = arrow + inset;
        const float high = signSide * 0.5f;
        const float upper = y0 + (side - high) * 0.5f;
        const float from = large ? upper + high : upper;
        const float to = large ? upper : upper + high;
        Stroke(a0, from, a0 + signSide * 0.5f, to, arrowSign);
        Stroke(a0 + signSide, from, a0 + signSide * 0.5f, to, arrowSign);

        const float grip = arrow - Pixels(4.0f) - side;
        const std::uint32_t gripSign =
          Key({grip, y0, grip + side, y0 + side, Hit::kGrip}, sStyle.glow, false, pointer, hits);
        const float dot = Pixels(2.0f);
        const float step = 2.0f * dot;
        const float d0 = grip + std::round((side - step - dot) * 0.5f);
        const float e0 = y0 + std::round((side - 2.0f * step - dot) * 0.5f);
        for (const float column : {0.0f, 1.0f}) {
          for (const float row : {0.0f, 1.0f, 2.0f}) {
            const float dx = d0 + column * step;
            const float dy = e0 + row * step;
            Fill(dx, dy, dx + dot, dy + dot, gripSign);
          }
        }
      }

      /**
       * One key: its plate and edge by its state. The colour that its sign is to have.
       */
      [[nodiscard]] std::uint32_t Key(
        const Hit& hit,
        const std::uint32_t color,
        const bool on,
        const Pointer& pointer,
        std::vector<Hit>& hits
      ) const
      {
        const bool over = pointer.Over(hit);
        const bool pressed = pointer.Presses(hit);
        const std::uint32_t plain = over ? color : sStyle.glow;
        Fill(
          hit.left,
          hit.top,
          hit.right,
          hit.bottom,
          Faded(
            plain,
            pressed  ? 0xFFu
              : over ? 0x80u
              : on   ? 0x48u
                     : 0x28u
          )
        );
        const std::uint32_t edge = Faded(plain, over ? 0xFFu : 0x90u);
        Fill(hit.left, hit.top, hit.right, hit.top + hair, edge);
        Fill(hit.left, hit.bottom - hair, hit.right, hit.bottom, edge);
        Fill(hit.left, hit.top, hit.left + hair, hit.bottom, edge);
        Fill(hit.right - hair, hit.top, hit.right, hit.bottom, edge);
        hits.push_back(hit);
        return pressed ? Faded(sStyle.tint, 0xFFu) : sStyle.text;
      }

      float pad = 0.0f;
      float gap = 0.0f;
      float wide = 0.0f; ///< between two columns
      float hair = 0.0f;
      float thick = 0.0f;
      float rowStep = 0.0f;
      float top = 0.0f;
      Drawn drawn; ///< where Stand has put it

    private:
      [[nodiscard]] float ButtonSide() const noexcept
      {
        return std::max(Pixels(18.0f), rowStep);
      }

      void Quad(
        const float ax,
        const float ay,
        const float bx,
        const float by,
        const float cx,
        const float cy,
        const float dx,
        const float dy,
        const std::uint32_t color
      ) const
      {
        mBatcher.DrawQuad(
          {ax, ay, 0.0f, color, 0.0f, 0.0f},
          {bx, by, 0.0f, color, 0.0f, 0.0f},
          {cx, cy, 0.0f, color, 0.0f, 0.0f},
          {dx, dy, 0.0f, color, 0.0f, 0.0f}
        );
      }

      CD3DPrimBatcher& mBatcher;
      Size mScreen;
      std::optional<Place> mPlace;
      float mScale = 1.0f;
      moho::CountedPtr<CD3DFont> mFont;
      std::optional<Writer> mWriter;
    };

    /**
     * The interface's language, as the profile has it: "us", "de"; empty before it is known.
     */
    [[nodiscard]] std::string InterfaceLanguage()
    {
      LuaPlus::LuaState* const state = USER_GetLuaState();
      if (state == nullptr) {
        return {};
      }
      const LuaPlus::LuaObject language = state->GetGlobal("__language");
      return language.IsString() ? language.GetString() : "";
    }

    /**
     * The widest of these texts: a column of this width does not move when a number in it changes.
     */
    [[nodiscard]] float Widest(
      const Canvas& canvas,
      const std::initializer_list<std::string> texts
    )
    {
      float most = 0.0f;
      for (const std::string& text : texts) {
        most = std::max(most, canvas.Text().Width(text));
      }
      return std::ceil(most);
    }

    /**
     * The small window: two halves side by side, a label, a number and its unit in each.
     */
    void DrawSmall(
      Canvas& canvas,
      const Pointer& pointer,
      std::vector<Hit>& hits
    )
    {
      const Writer& writer = canvas.Text();
      const float labels[2] = {
        Widest(canvas, {sSay("1% low"), sSay("Limited by"), sSay("Sim speed"), sSay("Paused at"), sSay("Ended at")}),
        Widest(canvas, {"VRAM", "GPU"})
      };
      const float numbers[2] = {
        Widest(canvas, {sSay("FPS limit"), sSay("V-Sync"), "0 000"}), Widest(canvas, {"00 000"})
      };
      const float units[2] = {Widest(canvas, {"%"}), Widest(canvas, {"MB", "%"})};
      const float half[2] = {
        labels[0] + canvas.gap + numbers[0] + canvas.gap + units[0],
        labels[1] + canvas.gap + numbers[1] + canvas.gap + units[1],
      };
      const float width =
        canvas.pad + half[0] + canvas.wide + half[1] + canvas.wide + canvas.ButtonsWidth() + canvas.pad;
      const float height = 2.0f * canvas.pad + canvas.rowStep * static_cast<float>(sPairs.size());
      const float left = canvas.Stand({width, height});
      const float right = left + width;
      const float bottom = canvas.top + height;
      canvas.Plate(left, right, bottom);
      canvas.Buttons(right, false, pointer, hits);

      float baseline = canvas.top + canvas.pad + canvas.Baseline();
      for (const Pair& pair : sPairs) {
        float x = left + canvas.pad;
        for (const bool second : {false, true}) {
          const Row& row = second ? pair.right : pair.left;
          writer.Write(row.label, x, baseline, sStyle.label);
          const float numberEnd = x + labels[second] + canvas.gap + numbers[second];
          const std::uint32_t color = Frozen(ColorOf(row.state, sStyle.text), row.frozen);
          writer.Write(row.number, numberEnd - writer.Width(row.number), baseline, color);
          writer.Write(row.unit, numberEnd + canvas.gap, baseline, Frozen(sStyle.label, row.frozen));
          x += half[second] + canvas.wide;
        }
        baseline += canvas.rowStep;
      }
    }

    /**
     * The columns of a graph, each in the colour of its state, and the line of its target across them.
     */
    void DrawGraph(
      const Canvas& canvas,
      const Graph& graph,
      const float from,
      const float until,
      const float foot,
      const float high,
      const bool frozen
    )
    {
      const auto heightOf = [&](const double value) {
        return std::max(canvas.hair, std::round(high * static_cast<float>(std::min(1.0, value / graph.top))));
      };
      const auto columns = static_cast<float>(graph.columns.size());
      canvas.Fill(from, foot, until, foot + canvas.hair, Faded(sStyle.glow, 0x38u));
      for (std::size_t index = 0; index < graph.columns.size(); ++index) {
        const Graph::Column& column = graph.columns[index];
        if (column.value <= 0.0f) {
          continue;
        }
        const float x0 = std::round(from + (until - from) * static_cast<float>(index) / columns);
        const float x1 = std::round(from + (until - from) * static_cast<float>(index + 1) / columns);
        const std::uint32_t color = ColorOf(column.state, Pale(sStyle.glow));
        // What is well stays in the background; what is not stands out.
        canvas.Fill(
          x0,
          foot - heightOf(column.value),
          std::max(x0 + canvas.hair, x1),
          foot,
          frozen                          ? Frozen(color, true)
            : column.state == State::Good ? Faded(color, 0xA0u)
                                          : color
        );
      }
      if (graph.target > 0.0) {
        const float at = foot - heightOf(graph.target);
        canvas.Fill(from, at, until, at + canvas.hair, Faded(sStyle.text, 0x90u));
      }
    }

    /**
     * The large window: tabs, and the rows of the open one with bars, wholes and the graph.
     */
    void DrawLarge(
      Canvas& canvas,
      const Pointer& pointer,
      std::vector<Hit>& hits
    )
    {
      const Writer& writer = canvas.Text();
      const float between = canvas.Pixels(9.0f); // from one group to the next, with a line in the middle

      // ---- columns ----
      // Of all pages: the columns stay where they are when another one opens.
      float labels = 0.0f;
      for (const Word& label : Labels()) {
        labels = std::max(labels, Widest(canvas, {sSay(label.english)}));
      }
      const float numbers = Widest(canvas, {"000 000"});
      const float units = Widest(canvas, {"MB", "ms", "%"});
      const float wholes = Widest(
        canvas,
        {"/ 000 000",
         sSay.Filled("{1} / {2} cores", {"00.0", "00"}),
         sSay.Filled("game {1} cores", {"00.0"}),
         "00.0 / 00.0 ms"}
      );
      const float bar = canvas.Pixels(54.0f);
      const float base = canvas.pad + labels + canvas.wide + numbers + canvas.gap + units + canvas.pad;
      const Shape shape = ChooseShape(canvas.ScreenWidth(), base, bar + canvas.wide, canvas.wide + wholes);
      float all = 0.0f; // the tabs, each with the room behind it
      for (std::size_t index = 0; index < kPages; ++index) {
        all += writer.Width(sSay(NameOf(static_cast<Page>(index)))) + canvas.wide;
      }
      const float columns =
        base + (shape.bars ? bar + canvas.wide : 0.0f) + (shape.wholes ? canvas.wide + wholes : 0.0f);
      const float tabbed = std::ceil(2.0f * canvas.pad + all + canvas.ButtonsWidth());
      // On a small screen the window stays as narrow as its columns, and one name stands for all tabs.
      const float width = tabbed <= canvas.ScreenWidth() * 0.5f ? std::max(columns, tabbed) : columns;

      // ---- rows ----
      const float graphHeight = std::round(canvas.rowStep * 2.5f);
      const auto heightOf = [&](const Row& row) {
        return row.graph ? graphHeight : canvas.rowStep;
      };
      const float tabs = canvas.rowStep + canvas.Pixels(6.0f); // the tabs with the line under them
      float content = 0.0f;
      for (const Row& row : sRows) {
        content += heightOf(row) + (row.group ? between : 0.0f);
      }
      const float height = 2.0f * canvas.pad + tabs + content;

      const float left = canvas.Stand({width, height});
      const float right = left + width;
      const float inner = left + canvas.pad;
      const float outer = right - canvas.pad;
      const float barLeft = inner + labels + canvas.wide;
      const float numberEnd = barLeft + (shape.bars ? bar + canvas.wide : 0.0f) + numbers;
      const float valueLeft = shape.bars ? barLeft : numberEnd - numbers;
      canvas.Plate(left, right, canvas.top + height);

      // ---- tabs ----
      const float line = canvas.top + canvas.pad + canvas.rowStep + canvas.Pixels(1.0f);
      canvas.Fill(inner, line, outer, line + canvas.hair, Faded(sStyle.glow, 0x38u));
      const bool fits = inner + all <= outer - canvas.ButtonsWidth();
      struct Title
      {
        std::string text;
        float x = 0.0f;
        bool open = false;
      };
      std::vector<Title> titles;
      float x = inner;
      for (std::size_t index = 0; index < kPages; ++index) {
        const Page page = static_cast<Page>(index);
        const bool open = page == sShownPage;
        if (!fits && !open) {
          continue;
        }
        const std::string name = fits ? sSay(NameOf(page)) : sSay(NameOf(page)) + " \u00bb";
        const float end = x + writer.Width(name);
        if (open) {
          canvas.Fill(x, line - canvas.thick + canvas.hair, end, line + canvas.hair, sStyle.glow);
        }
        const Hit hit{
          x - canvas.wide * 0.5f,
          canvas.top,
          end + canvas.wide * 0.5f,
          line + canvas.hair,
          fits ? static_cast<int>(index) : Hit::kNext
        };
        const bool over = pointer.Over(hit);
        if (over && !open) {
          canvas.Fill(x, line - canvas.thick + canvas.hair, end, line + canvas.hair, Faded(sStyle.glow, 0x80u));
        }
        hits.push_back(hit);
        titles.push_back({name, x, open || over});
        x = end + canvas.wide;
      }
      canvas.Buttons(right, true, pointer, hits);

      // ---- lines, bars, the graph and the key ----
      const float barHeight = canvas.Pixels(4.0f);
      float y = canvas.top + canvas.pad + tabs;
      for (const Row& row : sRows) {
        if (row.group) {
          const float middle = y + std::floor((between - canvas.hair) * 0.5f);
          canvas.Fill(inner, middle, outer, middle + canvas.hair, Faded(sStyle.glow, 0x38u));
          y += between;
        }
        if (row.share && shape.bars) {
          const float middle = y + std::floor((canvas.rowStep - barHeight) * 0.5f);
          const float filled = std::round(bar * static_cast<float>(std::clamp(*row.share, 0.0, 1.0)));
          canvas.Fill(barLeft, middle, barLeft + bar, middle + barHeight, Faded(sStyle.glow, 0x30u));
          const std::uint32_t color = Frozen(ColorOf(row.state, Pale(sStyle.glow)), row.frozen);
          canvas.Fill(barLeft, middle, barLeft + filled, middle + barHeight, color);
        }
        if (!row.cells.empty()) {
          // One cell for each processor, filled from below. A full one stands out: a thread on it can go no faster.
          const float apart = canvas.Pixels(2.0f);
          const float step =
            std::min(canvas.Pixels(14.0f), std::floor((outer - valueLeft) / static_cast<float>(row.cells.size())));
          const float high = canvas.rowStep - canvas.Pixels(4.0f);
          const float foot = y + canvas.rowStep - canvas.Pixels(2.0f);
          for (std::size_t index = 0; index < row.cells.size(); ++index) {
            const float x0 = valueLeft + step * static_cast<float>(index);
            const float x1 = x0 + std::max(canvas.hair, step - apart);
            const float filled = std::round(high * static_cast<float>(std::clamp(row.cells[index], 0.0, 1.0)));
            canvas.Fill(x0, foot - high, x1, foot, Faded(sStyle.glow, 0x30u));
            canvas.Fill(x0, foot - filled, x1, foot, row.cells[index] >= 0.9 ? kLow : Pale(sStyle.glow));
          }
        }
        if (row.graph) {
          DrawGraph(
            canvas,
            *row.graph,
            valueLeft,
            outer,
            y + graphHeight - canvas.Pixels(3.0f),
            graphHeight - canvas.Pixels(6.0f),
            row.frozen
          );
        }
        y += heightOf(row);
      }

      // ---- words and numbers ----
      float baseline = canvas.top + canvas.pad + canvas.Baseline();
      for (const Title& title : titles) {
        writer.Write(title.text, title.x, baseline, title.open ? sStyle.text : sStyle.label);
      }
      baseline += tabs;
      for (const Row& row : sRows) {
        if (row.group) {
          baseline += between;
        }
        const float room = numberEnd - numbers - canvas.gap - inner;
        writer.Write(row.longName ? writer.Cut(row.label, room) : row.label, inner, baseline, sStyle.label);
        const std::uint32_t value = Frozen(ColorOf(row.state, sStyle.text), row.frozen);
        if (row.graph) {
          if (!row.number.empty()) {
            writer.Write(
              row.number + " " + row.unit, inner, baseline + canvas.rowStep, Frozen(sStyle.text, row.frozen)
            );
          }
        } else if (!row.words.empty()) {
          writer.Write(writer.Cut(row.words, outer - valueLeft), valueLeft, baseline, value);
        } else {
          writer.Write(row.number, numberEnd - writer.Width(row.number), baseline, value);
          writer.Write(row.unit, numberEnd + canvas.gap, baseline, sStyle.label);
          if (shape.wholes) {
            writer.Write(row.whole, outer - writer.Width(row.whole), baseline, sStyle.label);
          }
        }
        baseline += heightOf(row);
      }
    }

    void ResetMeasurement(
      const bool on,
      const CWldSession* const session
    )
    {
      const bool starting = on && !scfa::gal::gFrameCounters.on;
      scfa::gal::gFrameCounters = {};
      scfa::gal::gFrameCounters.on = on;
      sMeasuredSession = session;
      sHistory.Clear();
      sNet.Clear();
      sLastNet = 0.0;
      sRows.clear();
      sPairs.clear();
      sReading.reset();
      sHeldSince = {};
      sLimitWaitMs = 0.0f;
      sStarted = 0.0;
      sLastFrame = 0.0;
      sLastUsage = 0.0;
      PACE_KeepRecentTicks(on);
      LetGo();
      {
        const std::lock_guard lock(sHitsMutex);
        sHits.clear();
      }
      if (starting) {
        sMemoryTotal = platform::process::MemoryOfTheComputer();
        sCores = std::max(1u, std::thread::hardware_concurrency());
        sKinds = platform::processors::SortIntoKinds(
          platform::processors::ReadTraits(platform::processors::ReadTimes().size())
        );
      }
    }

    void CancelDump()
    {
      const std::filesystem::path path = std::move(sDump->path);
      sDump.reset();
      ReportDump("game ended before the reading. No file written to ", PathToUtf8(path));
    }

    class DumpSessionListener final : public ISessionListener
    {
    public:
      void AttachToSessionListenerLane(
        CWldSession*
      ) override
      {}

      void DetachFromSessionListenerLane(
        CWldSession* session
      ) override
      {
        if (sDump && sDump->session == session) {
          CancelDump();
        }
        if (scfa::gal::gFrameCounters.on && sMeasuredSession == session) {
          ResetMeasurement(ren_PerformancePanel, nullptr);
        }
      }
    };
  } // namespace

  void Finish() noexcept
  {
    if (sWriting.valid()) {
      sWriting.wait();
    }
  }

  void RequestDump(
    std::string path
  )
  {
    if (::GetCurrentThreadId() != THREAD_GetMainThreadId()) {
      THREAD_InvokeAsync([path = std::move(path)]() mutable {
        RequestDump(std::move(path));
      }, 0u);
      return;
    }
    const CWldSession* const session = PlayingSession();
    if (session == nullptr) {
      ReportDump("no game is in progress. No file written to ", path);
      return;
    }

    std::error_code error;
    std::filesystem::path absolute = std::filesystem::absolute(PathFromUtf8(path), error);
    if (error) {
      ReportDump("cannot resolve ", path + " (" + error.message() + ")");
      return;
    }
    static DumpSessionListener listener;
    static const auto* const registered = WLD_AddOnTeardownCallback(&listener);
    (void)registered;
    const bool replaced = sDump.has_value();
    sDump = DumpRequest{std::move(absolute), session};
    if (!scfa::gal::gFrameCounters.on || sMeasuredSession != session) {
      ResetMeasurement(true, session);
    }
    ReportDump(replaced ? "replaced pending request. Will write " : "will write ", PathToUtf8(sDump->path));
  }

  bool opened::Mouse(
    const unsigned message,
    const float x,
    const float y
  )
  {
    std::optional<Hit> clicked;
    bool reset = false;
    bool dropped = false;
    {
      const std::lock_guard lock(sHitsMutex);
      sPointer.x = x;
      sPointer.y = y;
      const auto at = std::ranges::find_if(sHits, [&](const Hit& hit) {
        return hit.Has(x, y);
      });
      switch (message) {
      case WM_LBUTTONDOWN:
      case WM_LBUTTONDBLCLK:
        if (at == sHits.end()) {
          return false;
        }
        sPressed = *at;
        if (at->tab != Hit::kGrip) {
          return true;
        }
        if (message == WM_LBUTTONDBLCLK) {
          reset = true;
        } else {
          sDrag.emplace(x, y, sDrawn.corner);
        }
        break;
      case WM_MOUSEMOVE:
        if (sDrag) {
          if (const std::optional<Place> place = sDrag->To(x, y, sDrawn.panel, sDrawn.screen)) {
            sPlace = place;
          }
        }
        return false; // the game goes on following the mouse
      case WM_LBUTTONUP:
        if (!sPressed) {
          return false; // a press that the game took
        }
        if (sPressed->tab == Hit::kGrip) {
          dropped = true;
          break;
        }
        if (at != sHits.end() && at->tab == sPressed->tab) {
          clicked = *at;
        }
        sPressed.reset();
        break;
      default:
        return false;
      }
    }
    if (reset) {
      ResetPlace();
    }
    if (dropped) {
      LetGo();
    }
    if (clicked) {
      if (clicked->tab == Hit::kCross) {
        ren_PerformancePanel = false;
      } else if (clicked->tab == Hit::kSize) {
        ren_PerformancePanelLarge = !ren_PerformancePanelLarge;
      } else {
        ren_PerformancePanelTab =
          clicked->tab == Hit::kNext ? (static_cast<int>(OpenPage()) + 1) % static_cast<int>(kPages) : clicked->tab;
      }
    }
    return true;
  }

  void ToggleNetwork() noexcept
  {
    const bool shown = ren_PerformancePanel && ren_PerformancePanelLarge && OpenPage() == Page::Network;
    ren_PerformancePanel = !shown;
    ren_PerformancePanelLarge = true;
    ren_PerformancePanelTab = static_cast<int>(Page::Network);
  }

  void measured::HeldByLimit() noexcept
  {
    if (sHeldSince == Clock::time_point{}) {
      sHeldSince = Clock::now();
    }
  }

  void measured::FrameStart() noexcept
  {
    if (sHeldSince != Clock::time_point{}) {
      sLimitWaitMs += std::chrono::duration<float, std::milli>(Clock::now() - sHeldSince).count();
      sHeldSince = {};
    }
  }

  void measured::Sample()
  {
    const CWldSession* const session = PlayingSession();
    if (sDump && sDump->session != session) {
      CancelDump();
    }
    const bool shown = ren_PerformancePanel;
    if (!shown) {
      LetGo(); // a closed panel does not see the button come up
    }
    if (!shown && !sDump) {
      ResetMeasurement(false, nullptr);
      return;
    }
    if (!scfa::gal::gFrameCounters.on || sMeasuredSession != session) {
      ResetMeasurement(true, session);
    }

    const double now = Now();
    const scfa::gal::FramePacing& pacing = scfa::gal::gFramePacing;
    if (sLastFrame > 0.0) {
      Frame frame;
      frame.at = now;
      frame.ms = static_cast<float>((now - sLastFrame) * 1000.0);
      frame.limitWaitMs = sLimitWaitMs;
      frame.displayWaitMs = scfa::gal::gFrameCounters.displayWaitMs;
      frame.cardWaitMs = pacing.frame != sLastPresented ? pacing.gpuWaitMs : -1.0f;
      sHistory.Add(frame);
    } else {
      sStarted = now;
    }
    sLastFrame = now;
    sLastPresented = pacing.frame;
    sLimitWaitMs = 0.0f;
    scfa::gal::gFrameCounters.displayWaitMs = 0.0f;

    // A dump includes the Network tab regardless of the tab drawn during collection.
    if (session == nullptr) {
      sNet.Clear(); // the next game begins with nothing of this one
    } else if (NetHistory::IsDue(sLastNet, now)) {
      sLastNet = now;
      sNet.Add(SampleNet(now));
    }

    const bool ready = sDump && now - sStarted >= History::kLowSeconds && WriterAvailable();
    if (ready || (shown && !sReading) || now - sLastUsage >= History::kBeat) {
      sLastUsage = now;
      sHistory.Add(ReadNow(now));
      std::vector<Tick> steps;
      const Clock::time_point moment{std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(now))};
      for (const SPaceTick& tick : PACE_RecentTicks(static_cast<float>(History::kLowSeconds), moment)) {
        steps.push_back({tick.mAge, tick.mMilliseconds});
      }
      sHistory.Add(steps, now);
      if (shown || ready) {
        sReading = sHistory.Read(now, static_cast<double>(FrameLimitFps()), sCores, ReadScene());
        sRows.clear();
      }
    }
    if (ready) {
      const std::filesystem::path path = std::move(sDump->path);
      sDump.reset();
      Reading reading = shown ? *sReading : std::move(*sReading);
      if (!shown) {
        ResetMeasurement(false, nullptr);
      }
      try {
        sWriting = std::async(std::launch::async, [path, reading = std::move(reading)] {
          const auto written = WriteDump(path, reading);
          const std::string name = PathToUtf8(path);
          if (written) {
            ReportDump("wrote ", name);
          } else {
            ReportDump("cannot write ", name + " (" + written.error() + ")");
          }
        });
      } catch (const std::exception& error) {
        ReportDump("could not start writing ", PathToUtf8(path) + " (" + error.what() + ")");
      }
    }
  }

  void opened::Draw(
    CD3DPrimBatcher* const batcher,
    const float screenWidth,
    const float screenHeight
  )
  {
    if (batcher == nullptr || !sReading) {
      return;
    }
    if (sRows.empty()) {
      sSay = Words(InterfaceLanguage());
      sPairs = BuildCompact(*sReading, sSay);
    }
    if (const Page page = OpenPage(); sRows.empty() || page != sShownPage) {
      sShownPage = page; // a chosen tab is there at once, not with the next change of the numbers
      sRows = BuildRows(*sReading, page, sSay);
    }

    std::vector<Hit> hits;
    Pointer pointer;
    std::optional<Place> place;
    {
      const std::lock_guard lock(sHitsMutex);
      ReadPlace();
      place = sPlace;
      pointer = sPointer;
      if (sPressed) {
        pointer.pressed = sPressed->tab;
      }
    }
    Canvas canvas(*batcher, {screenWidth, screenHeight}, place);
    if (!canvas.HasFont()) {
      return;
    }
    if (ren_PerformancePanelLarge) {
      DrawLarge(canvas, pointer, hits);
    } else {
      DrawSmall(canvas, pointer, hits);
    }
    const std::lock_guard lock(sHitsMutex);
    sHits = std::move(hits);
    sDrawn = canvas.drawn;
  }
} // namespace moho::perfpanel

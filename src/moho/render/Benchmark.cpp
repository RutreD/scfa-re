// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/render/Benchmark.h"

#include <cstdint>
#include <optional>
#include <string_view>
#include <utility>

#include "lua/LuaObject.h"
#include "moho/app/CScApp.h"
#include "moho/console/CConCommand.h"
#include "moho/lua/CScrLuaBinder.h"
#include "moho/lua/CScrLuaInitForm.h"
#include "moho/render/DynamicResolution.h"
#include "moho/render/FrameTimes.h"
#include "scfa/core/utils/Logging.h"
#include "scfa/gal/Device.hpp"
#include "scfa/gal/DeviceContext.hpp"
#include "scfa/gal/backends/common/DynamicResolution.h"

namespace moho
{
  namespace
  {
    /**
     * All of it is the main thread's.
     */
    bool sRuns = false;
    bool sVSyncBefore = false; ///< what the player's vertical sync goes back to
    std::optional<benchmark::FrameTimes> sTimes;
    std::uint32_t sLastPresented = 0U;
    bool sHidden = false; ///< the window was, in a counted frame

    /**
     * A frame this long, in seconds, was no frame: the system held the whole game, as Android does out of sight.
     */
    constexpr float kHeldSeconds = 3.0f;

    void SetVSync(
      const bool on
    )
    {
      CON_Execute(on ? "SC_VerticalSync 1" : "SC_VerticalSync 0");
    }

    void Stop()
    {
      if (!std::exchange(sRuns, false)) {
        return;
      }
      sTimes.reset();
      if (sVSyncBefore) {
        SetVSync(true);
      }
      scfa::Logf("Benchmark: ended; the frame rate limit and vertical sync are the player's again");
    }

    [[nodiscard]] const char* NameOf(
      const framerate::Limit limit
    ) noexcept
    {
      switch (limit) {
      case framerate::Limit::Gpu:
        return "card";
      case framerate::Limit::Cpu:
        return "processor";
      case framerate::Limit::Display:
        return "display";
      case framerate::Limit::FrameLimit:
      case framerate::Limit::Unknown:
        break;
      }
      return "unknown";
    }

    void SetNumber(
      lua_State* const L,
      const char* const key,
      const double value
    )
    {
      lua_pushstring(L, key);
      lua_pushnumber(L, static_cast<lua_Number>(value));
      lua_rawset(L, -3);
    }

    void SetString(
      lua_State* const L,
      const char* const key,
      const char* const value
    )
    {
      lua_pushstring(L, key);
      lua_pushstring(L, value);
      lua_rawset(L, -3);
    }

    /**
     * bool = ScfaBenchmark_Start(): false without a renderer.
     */
    int StartBody(
      lua_State* const L
    )
    {
      const scfa::gal::DeviceContext* const context =
        scfa::gal::Device::IsReady() ? scfa::gal::Device::GetInstance()->GetDeviceContext() : nullptr;
      if (context != nullptr && !sRuns) {
        sVSyncBefore = context->mVSync;
        sRuns = true;
        if (sVSyncBefore) {
          SetVSync(false);
        }
        scfa::Logf("Benchmark: started, without a frame rate limit and vertical sync");
      }
      lua_pushboolean(L, context != nullptr ? 1 : 0);
      return 1;
    }

    /**
     * result = ScfaBenchmark_Measure(on): begins to count frames, or ends that and gives what they came to.
     */
    int MeasureBody(
      lua_State* const L
    )
    {
      const bool on = lua_toboolean(L, 1) != 0;
      const std::optional<benchmark::FrameTimes> counted = std::exchange(sTimes, std::nullopt);
      if (on) {
        if (sRuns) {
          sTimes.emplace();
          sHidden = false;
        }
        return 0;
      }
      if (!counted) {
        return 0;
      }
      const benchmark::Result result = counted->Summary();
      lua_newtable(L);
      SetNumber(L, "frames", static_cast<double>(result.frames));
      SetNumber(L, "seconds", result.seconds);
      SetNumber(L, "fps", result.fps);
      SetNumber(L, "lowFps", result.lowFps);
      SetNumber(L, "longestMs", result.longestMs);
      SetNumber(L, "cardWait", result.cardWait);
      SetNumber(L, "worldShare", result.worldShare);
      lua_pushstring(L, "hidden");
      lua_pushboolean(L, sHidden ? 1 : 0);
      lua_rawset(L, -3);
      scfa::gal::DeviceRuntimeInfo info{};
      if (
        scfa::gal::Device* const device = scfa::gal::Device::GetInstance();
        device != nullptr && device->GetRuntimeInfo(info)
      ) {
        SetString(L, "renderer", info.api.c_str());
        SetString(L, "card", info.adapter.c_str());
      }
      // Without vertical sync the display holds the frames only where the driver has no other way to show them, and on
      // Android, whose system does as it likes. Elsewhere a frame rate near the display's is one by chance.
      const bool displayHolds =
#if SCFA_PLATFORM_ANDROID
        true;
#else
        std::string_view(info.swapChain.c_str()).contains("FIFO");
#endif
      SetString(L, "limit", NameOf(benchmark::LimitOf(result, displayHolds ? APP_DisplayRate() : 0.0)));
      return 1;
    }

    int StopBody(
      lua_State*
    )
    {
      Stop();
      return 0;
    }

    template <int (*Body)(lua_State*)>
    int Binding(
      lua_State* const luaContext
    )
    {
      LuaPlus::LuaState* const state = SCR_ResolveBindingState(luaContext);
      return state != nullptr && state->m_state != nullptr ? Body(state->m_state) : 0;
    }

    const bool gBindingsRegistered = [] {
      static CScrLuaBinder start(
        SCR_UserLuaInitSet(),
        "ScfaBenchmark_Start",
        &Binding<&StartBody>,
        nullptr,
        "<global>",
        "bool ScfaBenchmark_Start() - a benchmark begins: until ScfaBenchmark_Stop or the game's end there is no frame "
        "rate limit and no vertical sync, and the render resolution doesn't follow the frame rate. False without a "
        "renderer."
      );
      static CScrLuaBinder measure(
        SCR_UserLuaInitSet(),
        "ScfaBenchmark_Measure",
        &Binding<&MeasureBody>,
        nullptr,
        "<global>",
        "table ScfaBenchmark_Measure(on) - true begins to count frames; false ends that and returns { frames, seconds, "
        "fps, lowFps (what 99 % of the frames reach), longestMs, cardWait (the share of the time spent waiting for the "
        "graphics card, below 0 when not measured), worldShare, limit = 'card', 'processor', 'display' or 'unknown', "
        "hidden (the window was minimized or the game held meanwhile, so the numbers say nothing), "
        "renderer, card }, or nothing when no frames were being counted."
      );
      static CScrLuaBinder stop(
        SCR_UserLuaInitSet(),
        "ScfaBenchmark_Stop",
        &Binding<&StopBody>,
        nullptr,
        "<global>",
        "ScfaBenchmark_Stop() - the benchmark ends: the player's frame rate limit and vertical sync are back."
      );
      return true;
    }();
  } // namespace

  bool REN_BenchmarkRuns() noexcept
  {
    return sRuns;
  }

  void REN_BenchmarkFrame(
    const bool inSession,
    const bool minimized,
    const float seconds
  )
  {
    if (!sRuns) [[likely]] {
      return;
    }
    if (!inSession) {
      Stop();
      return;
    }
    if (sTimes) {
      sHidden = sHidden || minimized || seconds > kHeldSeconds;
      // The wait is the last presented frame's; one that presented nothing has none.
      const scfa::gal::FramePacing& pacing = scfa::gal::gFramePacing;
      const float wait = std::exchange(sLastPresented, pacing.frame) != pacing.frame ? pacing.gpuWaitMs : -1.0f;
      sTimes->Add(seconds * 1000.0f, wait, REN_RenderShareInUse());
    }
  }
} // namespace moho

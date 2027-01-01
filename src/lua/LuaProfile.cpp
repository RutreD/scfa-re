// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "lua/LuaProfile.h"

#include <chrono>
#include <cstddef>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <utility>
#include <vector>

#include "lua/LuaRuntimeTypes.h"

namespace lua::profile
{
  namespace
  {
    // GUARDED(sim-parity):
    // https://github.com/Draiget/scfa-re/blob/master/docs/platforms/system/time.md#clock-in-a-script
    using Clock = std::chrono::steady_clock;

    constexpr unsigned char kCallAndReturn = 0x03;
    constexpr int kWaitingState = 4; // CallInfo::state of an engine function's frame after lua_yield

    struct SEntry
    {
      SFunction times;
      const void* what = nullptr; // the code: another one means that the object's memory was used again
    };

    struct SFrame
    {
      const GCObject* object = nullptr;
      std::ptrdiff_t depth = 0;
      bool engine = false;
      Clock::time_point began;
      double inEngine = 0.0;
      double inScripts = 0.0;
      double yielded = 0.0;
    };

    struct SThread
    {
      std::vector<SFrame> frames;
      Clock::time_point last;
      bool resumed = false; // the script function on top goes on after a yield: the interpreter tells its call again
    };

    struct SProfile
    {
      std::unordered_map<const GCObject*, SEntry> functions;
      std::unordered_map<const lua_State*, SThread> threads;
      int hookMask = 0;
    };

    std::mutex sLock; // sProfiles, not what is in it: one thread at a time runs a state
    std::unordered_map<const global_State*, std::unique_ptr<SProfile>> sProfiles;

    [[nodiscard]] SProfile* Of(
      const global_State* const state
    ) noexcept
    {
      const std::lock_guard lock(sLock);
      const auto found = sProfiles.find(state);
      return found != sProfiles.end() ? found->second.get() : nullptr;
    }

    [[nodiscard]] const void* CodeOf(
      const GCObject* const object
    ) noexcept
    {
      return object->gch.tt == LUA_CFUNCTION ? reinterpret_cast<const void*>(object->cl.c.f)
                                             : static_cast<const void*>(reinterpret_cast<const Proto*>(object)->code);
    }

    /**
     * The innermost frame ends at `now`.
     */
    void End(
      SProfile& profile,
      std::vector<SFrame>& frames,
      const Clock::time_point now,
      const bool waited
    )
    {
      SFrame frame = frames.back();
      frames.pop_back();
      const double clocked = std::chrono::duration<double>(now - frame.began).count();
      if (waited) {
        frame.yielded = clocked;
      }
      SFunction& times = profile.functions[frame.object].times;
      times.clocked += clocked;
      times.yielded += frame.yielded;
      times.inEngine += frame.inEngine;
      times.inScripts += frame.inScripts;
      times.here += clocked - frame.yielded - frame.inEngine - frame.inScripts;
      if (!frames.empty()) {
        SFrame& caller = frames.back();
        caller.yielded += frame.yielded;
        (frame.engine ? caller.inEngine : caller.inScripts) += clocked - frame.yielded;
      }
    }
  } // namespace

  bool IsOn(
    const global_State* const state
  ) noexcept
  {
    return (state->hookmask & kProfiledBit) != 0;
  }

  void Start(
    global_State* const state
  )
  {
    auto profile = std::make_unique<SProfile>();
    profile->hookMask = state->hookmask & 0x0F;
    {
      const std::lock_guard lock(sLock);
      sProfiles[state] = std::move(profile);
    }
    state->hookmask |= kProfiledBit | kCallAndReturn;
  }

  void Stop(
    global_State* const state
  ) noexcept
  {
    state->hookmask = static_cast<lu_byte>((state->hookmask & 0xC0) | HookMask(state));
    const std::lock_guard lock(sLock);
    sProfiles.erase(state);
  }

  int HookMask(
    const global_State* const state
  ) noexcept
  {
    const SProfile* const profile = Of(state);
    return profile != nullptr ? profile->hookMask : 0;
  }

  void SetHookMask(
    global_State* const state,
    const int mask
  ) noexcept
  {
    if (SProfile* const profile = Of(state); profile != nullptr) {
      profile->hookMask = mask;
    }
    state->hookmask = static_cast<lu_byte>((state->hookmask & 0xC0) | mask | kProfiledBit | kCallAndReturn);
  }

  void NoteCall(
    lua_State* const state
  )
  {
    SProfile* const profile = Of(state->l_G);
    if (profile == nullptr) {
      return;
    }
    const auto now = Clock::now();
    const CallInfo* const ci = state->ci;
    auto* const called = static_cast<const GCObject*>(ci->base[-1].value.p);
    const bool engine = called->gch.tt == LUA_CFUNCTION;
    const GCObject* const object =
      engine ? called : reinterpret_cast<const GCObject*>(static_cast<const Proto*>(called->cl.l.p));
    const std::ptrdiff_t depth = ci - state->base_ci;

    // Frames that are gone without a return: an error left them, a tail call took the last one's place, or the memory
    // of a dead thread is this one's now.
    SThread& thread = profile->threads[state];
    const bool tail = !thread.frames.empty() && thread.frames.back().depth == depth;
    const bool again = std::exchange(thread.resumed, false) && !engine;
    while (!thread.frames.empty() && thread.frames.back().depth >= depth) {
      End(*profile, thread.frames, tail ? now : thread.last, false);
    }
    thread.last = now;

    SEntry& entry = profile->functions[object];
    if (const void* const code = CodeOf(object); entry.what != code) {
      entry = {};
      entry.what = code;
    }
    entry.times.calls += again ? 0.0 : 1.0;
    thread.frames.push_back({object, depth, engine, now, 0.0, 0.0, 0.0});
  }

  void NoteReturn(
    lua_State* const state
  )
  {
    SProfile* const profile = Of(state->l_G);
    if (profile == nullptr) {
      return;
    }
    const auto now = Clock::now();
    const std::ptrdiff_t depth = state->ci - state->base_ci;
    SThread& thread = profile->threads[state];
    while (!thread.frames.empty() && thread.frames.back().depth > depth) {
      End(*profile, thread.frames, thread.last, false);
    }
    thread.last = now;
    thread.resumed = state->ci->state == kWaitingState;
    if (!thread.frames.empty() && thread.frames.back().depth == depth) { // else called before the profile began
      End(*profile, thread.frames, now, thread.resumed);
    }
  }

  const SFunction* Find(
    const global_State* const state,
    const GCObject* const object
  ) noexcept
  {
    const SProfile* const profile = Of(state);
    if (profile == nullptr) {
      return nullptr;
    }
    const auto found = profile->functions.find(object);
    return found != profile->functions.end() && found->second.what == CodeOf(object) ? &found->second.times : nullptr;
  }
} // namespace lua::profile

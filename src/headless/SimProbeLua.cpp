// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (issue #779): the UI Lua's handle on the sim-speed probe (headless/SimProbe.h)
// and the prediction made from it (headless/SimSpeedPredict.h). The lobby starts the probe, shows its progress, and
// reads this PC's curve, the curves other players send, and what they predict for the game being set up.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <exception>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <optional>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include "headless/SimProbe.h"
#include "headless/SimSpeedCompact.h"
#include "headless/SimSpeedPredict.h"
#include "headless/SimSpeedReport.h"
#include "headless/SimSpeedWorker.h"
#include "lua/LuaObject.h"
#include "moho/console/CConCommand.h"
#include "moho/lua/CScrLuaBinder.h"
#include "moho/lua/CScrLuaInitForm.h"
#include "moho/misc/CVirtualFileSystem.h"
#include "moho/misc/FileWaitHandleSet.h"
#include "moho/misc/StartupHelpers.h"
#include "moho/net/NetConVars.h"
#include "moho/sim/DesyncRecorder.h"
#include "moho/sim/DesyncTelemetry.h"
#include "moho/sim/SimBeatTimes.h"
#include "moho/sim/SimDriver.h"
#include "moho/sim/SimSpeedTrace.h"
#include "moho/sim/SimWorkerPool.h"
#include "scfa/core/utils/Logging.h"

namespace
{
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
   * This PC's stored curve text, or "".
   */
  [[nodiscard]] std::string StoredCurve()
  {
    moho::IUserPrefs* const prefs = moho::USER_GetPreferences();
    if (prefs == nullptr) {
      return {};
    }
    const std::lock_guard<std::recursive_mutex> lock(moho::USER_PreferencesLock()); // #247
    return std::string(prefs->GetString("SimProbeCurve", fa::string()).c_str());
  }

  /**
   * The threads the stored curve was measured with.
   */
  [[nodiscard]] scfa::headless::SProbeWorkers StoredWorkers()
  {
    moho::IUserPrefs* const prefs = moho::USER_GetPreferences();
    if (prefs == nullptr) {
      return {};
    }
    const std::lock_guard<std::recursive_mutex> lock(moho::USER_PreferencesLock()); // #247
    return {
      prefs->GetInteger("SimProbeWorkers", -1),
      prefs->GetInteger("SimProbeGcWorkers", -1),
      prefs->GetInteger("SimProbeWorkersAsked", -1),
      prefs->GetInteger("SimProbeGcWorkersAsked", -1)
    };
  }

  /**
   * The played games' correction (SimProbePlayed: "count|factor"); none before a game, or after the probe ran.
   */
  [[nodiscard]] scfa::headless::SSimSpeedCorrection StoredCorrection()
  {
    scfa::headless::SSimSpeedCorrection correction;
    moho::IUserPrefs* const prefs = moho::USER_GetPreferences();
    if (prefs == nullptr) {
      return correction;
    }
    std::string text;
    {
      const std::lock_guard<std::recursive_mutex> lock(moho::USER_PreferencesLock()); // #247
      text = prefs->GetString("SimProbePlayed", fa::string()).c_str();
    }
    int count = 0;
    double factor = 0.0;
    if (std::sscanf(text.c_str(), "%d|%lf", &count, &factor) == 2 && count > 0 && factor >= 0.5 && factor <= 2.0) {
      correction.count = count;
      correction.factor = factor;
    }
    return correction;
  }

  /**
   * Pushes a curve as { build, cpu, cpus, time, seconds, gcBase, gcPerByte, steps = { { units, mean, median, p99 } }
   * }.
   */
  void PushCurve(
    lua_State* const L,
    const scfa::headless::SProbeCurve& curve
  )
  {
    lua_newtable(L);
    SetString(L, "build", curve.build);
    SetString(L, "cpu", curve.cpu);
    SetNumber(L, "cpus", curve.logicalCpus);
    SetNumber(L, "time", static_cast<double>(curve.unixTime));
    SetNumber(L, "seconds", curve.seconds);
    SetNumber(L, "gcBase", curve.gcBaseMs);
    SetNumber(L, "gcPerByte", curve.gcMsPerByte);
    lua_pushstring(L, "steps");
    lua_newtable(L);
    int index = 1;
    for (const scfa::headless::SProbeCurveStep& step : curve.steps) {
      lua_pushnumber(L, static_cast<lua_Number>(index++));
      lua_newtable(L);
      SetNumber(L, "units", step.units);
      SetNumber(L, "mean", step.meanMs);
      SetNumber(L, "median", step.medianMs);
      SetNumber(L, "p99", step.p99Ms);
      lua_settable(L, -3);
    }
    lua_settable(L, -3);
  }

  /**
   * Puts a CPUBenchmark that an older build stored on FAF's scale, without waiting for the next measuring.
   */
  void CorrectStoredScore(
    const scfa::headless::SProbeCurve& curve
  )
  {
    moho::IUserPrefs* const prefs = moho::USER_GetPreferences();
    if (prefs == nullptr) {
      return;
    }
    const std::lock_guard<std::recursive_mutex> lock(moho::USER_PreferencesLock()); // #247
    const int stored = prefs->GetInteger("CPUBenchmark", 0);
    if (const int score = scfa::headless::PROBE_CorrectedCpuScore(curve, stored); score != stored) {
      prefs->SetInteger("CPUBenchmark", score);
      scfa::Logf("simprobe: CPUBenchmark %d, an older build's number, is %d on FAF's scale", stored, score);
    }
  }

  /**
   * table = ScfaSimProbe_State(): { running, step (from 0, -1 while loading), steps, elapsed (s), finished (runs ended
   * in this process), outcome ("done", "stopped", "failed" or ""), curve (this PC's curve text, refined by its played
   * games, or nil), cpuScore (the probe's own curve on the scale of FAF's CPU score, or nil: played games don't move
   * that score), stale (no usable curve, or one from another build, CPU, CPU count or number of worker threads, or
   * older than 30 days) }.
   */
  int StateBody(
    lua_State* const L
  )
  {
    const scfa::headless::SProbeState state = scfa::headless::PROBE_State();
    const std::string text = StoredCurve();
    scfa::headless::SProbeCurve curve;
    const bool parsed = !text.empty() && scfa::headless::PROBE_ParseCurve(text, curve);
    const scfa::headless::SSimSpeedCorrection correction = StoredCorrection();
    lua_newtable(L);
    SetBool(L, "running", state.running);
    SetNumber(L, "step", state.step);
    SetNumber(L, "steps", state.steps);
    SetNumber(L, "elapsed", state.elapsed);
    SetNumber(L, "finished", state.finished);
    SetString(L, "outcome", state.outcome);
    SetNumber(L, "playedGames", correction.count);
    SetNumber(L, "correction", correction.factor);
    if (parsed) {
      // The curve the lobby sends: the probe's, refined by played games.
      SetString(L, "curve", scfa::headless::PROBE_FormatCurve(scfa::headless::SIMSPEED_Corrected(curve, correction)));
      SetNumber(L, "cpuScore", scfa::headless::PROBE_FafCpuScore(curve));
      CorrectStoredScore(curve);
    }
    SetBool(
      L,
      "stale",
      !parsed || scfa::headless::PROBE_CurveStale(curve, static_cast<std::int64_t>(std::time(nullptr))) ||
        scfa::headless::PROBE_WorkersChanged(StoredWorkers(), scfa::headless::PROBE_GameWorkers()) ||
        scfa::headless::SIMSPEED_CorrectionDrifted(correction)
    );
    return 1;
  }

  /**
   * bool = ScfaSimProbe_Start(): starts the probe; false when one runs or a game's session or map load is under way.
   */
  int StartBody(
    lua_State* const L
  )
  {
    lua_pushboolean(L, scfa::headless::PROBE_Start(std::string{}) ? 1 : 0);
    return 1;
  }

  /**
   * table|nil = ScfaSimProbe_Parse(text): a curve's text (this PC's or another player's) as a table, or nil.
   */
  int ParseBody(
    lua_State* const L
  )
  {
    scfa::headless::SProbeCurve curve;
    if (!lua_isstring(L, 1) || !scfa::headless::PROBE_ParseCurve(lua_tostring(L, 1), curve)) {
      lua_pushnil(L);
      return 1;
    }
    PushCurve(L, curve);
    return 1;
  }

  /**
   * A file the engine ships, or "" when it is missing or can't be read.
   */
  [[nodiscard]] std::string ShippedFile(
    const char* const path
  )
  {
    moho::FWaitHandleSet* const files = moho::FILE_GetWaitHandleSet();
    if (files == nullptr || files->mHandle == nullptr) {
      return {};
    }
    fa::string resolved;
    (void)files->mHandle->FindFile(&resolved, path, nullptr);
    if (resolved.empty()) {
      scfa::Warnf("simspeed: %s is missing", path);
      return {};
    }
    try {
      const scfa::MemBuffer<char> bytes = moho::DISK_ReadFile(resolved.c_str());
      return bytes.mBegin != nullptr ? std::string(bytes.mBegin, bytes.mEnd) : std::string{};
    } catch (const std::exception& e) {
      scfa::Warnf("simspeed: %s: %s", path, e.what());
      return {};
    }
  }

  /**
   * The reference games (data/scfa/simspeed), read on first use.
   */
  [[nodiscard]] scfa::headless::SimSpeedReferences& References()
  {
    static scfa::headless::SimSpeedReferences references([] {
      return ShippedFile("/scfa/simspeed/reference.txt");
    }, [] {
      return ShippedFile("/scfa/simspeed/reference.bin");
    });
    return references;
  }

  /**
   * Whether there are reference games to predict from; says once in the log what was read.
   */
  [[nodiscard]] bool HaveReferences(
    const bool compact
  )
  {
    scfa::headless::SimSpeedReferences& references = References();
    const std::size_t count = references.Count(compact);
    static std::array<bool, 2> sSaid{}; // UI thread only
    if (!std::exchange(sSaid[compact ? 1 : 0], true)) {
      if (const std::string problem = references.CompactProblem(); compact && !problem.empty()) {
        scfa::Warnf("simspeed: %s, so the reference games themselves are used", problem.c_str());
      }
      if (count == 0) {
        scfa::Warnf("simspeed: no reference games can be read, the lobby predicts no sim speed");
      } else {
        scfa::Logf("simspeed: %zu reference games", count);
      }
    }
    return count != 0;
  }

  bool ui_SimSpeedCompact = true;

  moho::TConVar<bool> gTConVar_ui_SimSpeedCompact(
    "ui_SimSpeedCompact",
    "The lobby's sim-speed prediction reads a compact form of its reference games, and the games themselves only where "
    "that leaves a question open. 0 reads the games themselves for everything.",
    &ui_SimSpeedCompact
  );

  /**
   * A number field of the table at `table`, clamped to [low, high]; `fallback` when it is missing or not finite.
   */
  [[nodiscard]] double Field(
    lua_State* const L,
    const int table,
    const char* const key,
    const double fallback,
    const double low,
    const double high
  )
  {
    lua_pushstring(L, key);
    lua_gettable(L, table);
    double value = lua_isnumber(L, -1) ? static_cast<double>(lua_tonumber(L, -1)) : fallback;
    lua_pop(L, 1);
    if (!std::isfinite(value)) {
      value = fallback;
    }
    return std::clamp(value, low, high);
  }

  [[nodiscard]] bool Flag(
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

  void PushPrediction(
    lua_State* const L,
    const scfa::headless::SSimSpeedPrediction& p,
    const bool known
  )
  {
    lua_newtable(L);
    SetBool(L, "known", known);
    SetNumber(L, "speed", p.speed);
    SetNumber(L, "throughput", p.throughput);
    SetNumber(L, "p99", p.p99Ms);
    SetNumber(L, "share", p.share);
    SetNumber(L, "from", p.fromMinute);
    SetNumber(L, "to", p.toMinute);
    SetNumber(L, "lowest", p.lowest);
    SetNumber(L, "below", p.belowShare);
    SetNumber(L, "slowAt", p.slowAt);
    SetBool(L, "beyond", p.beyond);
  }

  /**
   * Runs one step of a prediction, and says in the log when the compact form was given up in it.
   */
  template <typename TStep>
  auto WithReferences(
    const TStep& step
  )
  {
    scfa::headless::SimSpeedReferences& references = References();
    const std::string before = references.CompactProblem();
    auto out = step(references);
    if (const std::string now = references.CompactProblem(); now != before) {
      scfa::Warnf("simspeed: %s, so the reference games themselves are used", now.c_str());
    }
    return out;
  }

  [[nodiscard]] double MillisecondsSince(
    const std::uint64_t begin
  )
  {
    return static_cast<double>(moho::SIM_LoadTraceNow() - begin) / 1.0e6;
  }

  [[nodiscard]] scfa::headless::SSimSpeedMakers Makers()
  {
    using namespace scfa::headless;
    SSimSpeedMakers makers;
    makers.predict = [](const SSimSpeedQuestion& question, const SSimSpeedMakers::Curves& curves) {
      return WithReferences([&](SimSpeedReferences& references) {
        const std::uint64_t begin = moho::SIM_LoadTraceNow();
        SSimSpeedGamePrediction made = references.Predict(question.compact, curves, question.game);
        scfa::Logf(
          "simspeed: predicted %zu players from %zu similar games in %.1f ms%s",
          curves.size(),
          made.games,
          MillisecondsSince(begin),
          made.estimates ? " (compact)" : ""
        );
        return made;
      });
    };
    makers.finish = [](
                      const SSimSpeedQuestion& question,
                      const SSimSpeedMakers::Curves& curves,
                      const SSimSpeedGamePrediction& quick,
                      const std::function<bool()>& stop
                    ) {
      return WithReferences([&](SimSpeedReferences& references) {
        const std::uint64_t begin = moho::SIM_LoadTraceNow();
        std::optional<SSimSpeedGamePrediction> made = references.Exact(quick, curves, question.game, stop);
        if (made) {
          scfa::Logf(
            "simspeed: worked out its p99 beats and game time per real time in %.1f ms", MillisecondsSince(begin)
          );
        }
        return made;
      });
    };
    makers.warn = [](const std::string& what) {
      scfa::Warnf("simspeed: %s", what.c_str());
    };
    makers.beforeStart = [] {
      moho::CheckWorkerStartLimit(0u);
    };
    return makers;
  }

  scfa::headless::SimSpeedWorker& PredictWorker()
  {
    // Stopped before the end by `gStopSpeedPredictions`.
    static scfa::headless::SimSpeedWorker worker(Makers());
    return worker;
  }

  void PushEntry(
    lua_State* const L,
    const scfa::headless::SSimSpeedAnswer& entry
  )
  {
    const scfa::headless::SSimSpeedGamePrediction& prediction = entry.prediction;
    int missing = 0;
    lua_newtable(L);
    SetNumber(L, "references", static_cast<double>(prediction.references));
    SetNumber(L, "games", static_cast<double>(prediction.games));
    SetBool(L, "estimates", prediction.estimates);
    SetBool(L, "finishing", entry.finishing);
    lua_pushstring(L, "players");
    lua_newtable(L);
    for (std::size_t i = 0; i < prediction.players.size(); ++i) {
      const bool known = i < entry.known.size() && entry.known[i];
      lua_pushnumber(L, static_cast<lua_Number>(i + 1));
      PushPrediction(L, prediction.players[i], known);
      lua_settable(L, -3);
      missing += known ? 0 : 1;
    }
    lua_settable(L, -3);
    lua_pushstring(L, "game");
    PushPrediction(L, prediction.game, missing < static_cast<int>(prediction.players.size()));
    SetNumber(L, "missing", missing); // players the whole game's prediction leaves out: no curve from them
    lua_settable(L, -3);
  }

  /**
   * table|nil = ScfaSimSpeed_Predict{ count, curves = { [i] = curve text or false }, players, ai, mapSize, requested,
   * lag }: per player { known, speed, throughput, p99, share, from, to, lowest, below, slowAt, beyond }, the same for
   * the whole game (with `missing`, the players without a curve), what the shares are out of (`references`) and how
   * many reference games that rests on (`games`, more when equally similar ones share the last places); `estimates`
   * is true while `throughput` and `p99` are estimates, `finishing` while a later ask will get the exact ones;
   * { pending = true } while it is being made (ScfaSimSpeed_Busy), and nil without reference games. `refused` is true
   * when the system gave no thread for what is still to come: ask again a little later. Answers are kept, as the lobby
   * asks on every refresh.
   */
  int PredictBody(
    lua_State* const L
  )
  {
    const bool compact = ui_SimSpeedCompact;
    if (!lua_istable(L, 1) || !HaveReferences(compact)) {
      lua_pushnil(L);
      return 1;
    }
    scfa::headless::SSimSpeedQuestion question;
    question.compact = compact;
    scfa::headless::SSimSpeedGame& game = question.game;
    game.players = static_cast<int>(Field(L, 1, "players", 2.0, 1.0, 64.0));
    game.ai = Flag(L, 1, "ai");
    game.mapSize = Field(L, 1, "mapSize", 512.0, 1.0, 1.0e5);
    game.requested = static_cast<int>(Field(L, 1, "requested", 0.0, -10.0, 10.0));
    game.lagMs = Field(L, 1, "lag", 500.0, 0.0, 1.0e5);
    const int count = static_cast<int>(Field(L, 1, "count", 0.0, 0.0, 64.0));
    question.curves.resize(static_cast<std::size_t>(count));
    lua_pushstring(L, "curves");
    lua_gettable(L, 1);
    if (lua_istable(L, -1)) {
      for (int i = 0; i < count; ++i) {
        lua_rawgeti(L, -1, i + 1);
        if (lua_isstring(L, -1)) {
          question.curves[static_cast<std::size_t>(i)] = lua_tostring(L, -1);
        }
        lua_pop(L, 1);
      }
    }
    lua_pop(L, 1);

    std::optional<scfa::headless::SSimSpeedAnswer> answer;
    std::string refused; // the system gave no thread to make it on (#1358): the lobby asks again shortly
    try {
      answer = PredictWorker().Ask(question);
      refused = answer ? answer->refused : "";
    } catch (const std::system_error& e) {
      refused = e.what();
    }
    static bool sRefused = false; // UI thread only: said once until a thread starts again
    if (const bool said = std::exchange(sRefused, !refused.empty()); sRefused && !said) {
      scfa::Warnf(
        "simspeed: no %s for now, asking again: %s", answer ? "exact figures" : "prediction", refused.c_str()
      );
    }
    if (answer) {
      PushEntry(L, *answer);
    } else {
      lua_newtable(L);
      SetBool(L, "pending", true);
    }
    SetBool(L, "refused", !refused.empty());
    return 1;
  }

  /**
   * bool, bool = ScfaSimSpeed_Busy(): an answer is still to come, and anything is being worked out, the exact figures
   * of an answer that says `finishing` included. Ask ScfaSimSpeed_Predict again when it is false.
   */
  int BusyBody(
    lua_State* const L
  )
  {
    lua_pushboolean(L, PredictWorker().Answering() ? 1 : 0);
    lua_pushboolean(L, PredictWorker().Working() ? 1 : 0);
    return 2;
  }

  /**
   * The game being played, as its UI noted it (ScfaSimSpeed_NoteGame); main thread only.
   */
  struct SNotedGame
  {
    bool known = false;
    scfa::headless::SSimSpeedGame game;
    std::string mapFile;
    int simMods = 0;
  };

  SNotedGame gNotedGame;

  /**
   * ScfaSimSpeed_NoteGame{ players, ai, mapSize, map, simMods }: the game now starting, for what its end does.
   */
  int NoteGameBody(
    lua_State* const L
  )
  {
    if (!lua_istable(L, 1)) {
      return 0;
    }
    gNotedGame.known = true;
    gNotedGame.game.players = static_cast<int>(Field(L, 1, "players", 2.0, 1.0, 64.0));
    gNotedGame.game.ai = Flag(L, 1, "ai");
    gNotedGame.game.mapSize = Field(L, 1, "mapSize", 512.0, 1.0, 1.0e5);
    gNotedGame.simMods = static_cast<int>(Field(L, 1, "simMods", 0.0, 0.0, 1000.0));
    lua_pushstring(L, "map");
    lua_gettable(L, 1);
    gNotedGame.mapFile = lua_isstring(L, -1) ? lua_tostring(L, -1) : "";
    lua_pop(L, 1);
    moho::TELEMETRY_RemoveSimSpeedFile();
    moho::SIMSPEEDTRACE_PlayedGameBegin();
    return 0;
  }

  /**
   * A played game's report (headless/SimSpeedReport.h): sent when the player agreed (`telemetry_SimSpeed`), and written
   * to `/simspeedreport <file>` for a client that uploads it itself. `correction` is the one before this game.
   */
  void ReportPlayedGame(
    const SNotedGame& noted,
    const std::string& curve,
    const scfa::headless::SSimSpeedCorrection& correction,
    const std::vector<moho::SSimLoadRecord>& records
  )
  {
    const std::filesystem::path path = moho::CFG_GetArgPath("/simspeedreport");
    const bool toFile = !path.empty();
    const bool send = moho::TELEMETRY_SimSpeedOn();
    if (!toFile && !send) {
      return;
    }
    scfa::headless::SSimSpeedReportGame game;
    game.id = moho::CDesyncRecorder::OnlineGameId();
    game.map = scfa::headless::SIMSPEED_MapFolder(noted.mapFile);
    game.simMods = noted.simMods;
    game.logicalCpus = static_cast<int>(std::thread::hardware_concurrency());
    game.build = scfa::headless::PROBE_Build();
    game.game = noted.game;
    const std::string report = scfa::headless::SIMSPEED_ReportJson(game, curve, correction, records);
    if (report.empty()) {
      scfa::Logf("simspeed: the game was too short for a report");
      return;
    }
    if (toFile) {
      std::ofstream file(path, std::ios::binary | std::ios::trunc);
      file << report << '\n';
      file.close();
      const std::string text = moho::DISK_PathText(path);
      if (file) {
        scfa::Logf("simspeed: wrote this game's report to %s (%zu bytes)", text.c_str(), report.size());
      } else {
        scfa::Warnf("simspeed: cannot write %s", text.c_str());
      }
    }
    if (send) {
      moho::CTelemetryAttributes record;
      record.Add("faf.game.id", game.id);
      record.Add("faf.simspeed.report", report);
      moho::TELEMETRY_SendConsented("faf.simspeed", 9, "INFO", record);
      scfa::Logf("simspeed: sending this game's report (%zu bytes)", report.size());
      moho::TELEMETRY_WaitIdle(1500); // the process may end next; what isn't sent by then goes out at the next start
    }
  }

  /**
   * A played game's end (moho::gSimSpeedPlayedGame): its regular beats against this PC's curve, over the same for
   * reference games like it, is one sample of how this PC's games run against its probe; it goes into SimProbePlayed.
   */
  void OnPlayedGame(
    const std::vector<moho::SSimLoadRecord>& records
  )
  {
    const SNotedGame noted = std::exchange(gNotedGame, SNotedGame{});
    if (!noted.known) {
      return; // a replay, the launcher's background battle, or a game whose UI said nothing
    }
    scfa::headless::SProbeCurve curve;
    const std::string text = StoredCurve();
    if (text.empty() || !scfa::headless::PROBE_ParseCurve(text, curve)) {
      if (moho::TELEMETRY_SimSpeedOn() || !moho::CFG_GetArgPath("/simspeedreport").empty()) {
        scfa::Logf("simspeed: no report for this game, as this PC's speed isn't measured yet");
      }
      return;
    }
    ReportPlayedGame(noted, text, StoredCorrection(), records);
    std::vector<scfa::headless::SSimSpeedPlayedBeat> beats;
    double units = 0.0;
    for (const moho::SSimLoadRecord& r : records) {
      if (r.kind == moho::SSimLoadRecord::EKind::Load) {
        units = r.units;
      } else if (r.kind == moho::SSimLoadRecord::EKind::Dispatch) {
        beats.push_back({static_cast<double>(r.dispatchNanoseconds) / 1.0e6, units, r.collections > 0u});
      }
    }
    const scfa::headless::SimSpeedCurve fitted(curve);
    const double played = scfa::headless::SIMSPEED_PlayedRatio(beats, fitted);
    if (!(played > 0.0)) {
      scfa::Logf("simspeed: the game was too short or too small to refine this PC's curve (%zu beats)", beats.size());
      return;
    }
    std::vector<scfa::headless::SSimSpeedWeighted> similar = References().PlayedRatios(ui_SimSpeedCompact, noted.game);
    if (similar.empty()) {
      return;
    }
    const double reference = scfa::headless::SIMSPEED_WeightedQuantile(std::move(similar), 0.5);
    const scfa::headless::SSimSpeedCorrection correction =
      scfa::headless::SIMSPEED_AddPlayedGame(StoredCorrection(), played / reference);
    if (moho::IUserPrefs* const prefs = moho::USER_GetPreferences(); prefs != nullptr) {
      char value[64];
      std::snprintf(value, sizeof(value), "%d|%.4f", correction.count, correction.factor);
      const std::lock_guard<std::recursive_mutex> lock(moho::USER_PreferencesLock()); // #247
      prefs->SetString("SimProbePlayed", fa::string(value));
    }
    scfa::Logf(
      "simspeed: played game %.3f of the probe, similar games %.3f: this PC's correction %.3f after %d games",
      played,
      reference,
      correction.factor,
      correction.count
    );
  }

  template <int (*Body)(lua_State*)>
  int Binding(
    lua_State* const luaContext
  )
  {
    LuaPlus::LuaState* const state = moho::SCR_ResolveBindingState(luaContext);
    return state != nullptr && state->m_state != nullptr ? Body(state->m_state) : 0;
  }

  void RegisterSimProbeBindings()
  {
    static moho::CScrLuaBinder state(
      moho::SCR_UserLuaInitSet(),
      "ScfaSimProbe_State",
      &Binding<&StateBody>,
      nullptr,
      "<global>",
      "table ScfaSimProbe_State() - the sim-speed probe: running, step, steps, elapsed, finished, outcome, curve, "
      "cpuScore, stale."
    );
    static moho::CScrLuaBinder start(
      moho::SCR_UserLuaInitSet(),
      "ScfaSimProbe_Start",
      &Binding<&StartBody>,
      nullptr,
      "<global>",
      "bool ScfaSimProbe_Start() - measures this PC's sim speed in the background."
    );
    static moho::CScrLuaBinder parse(
      moho::SCR_UserLuaInitSet(),
      "ScfaSimProbe_Parse",
      &Binding<&ParseBody>,
      nullptr,
      "<global>",
      "table ScfaSimProbe_Parse(text) - a probe curve's text as a table (build, cpu, cpus, time, seconds, gcBase, "
      "gcPerByte, steps), or nil."
    );
    static moho::CScrLuaBinder noteGame(
      moho::SCR_UserLuaInitSet(),
      "ScfaSimSpeed_NoteGame",
      &Binding<&NoteGameBody>,
      nullptr,
      "<global>",
      "ScfaSimSpeed_NoteGame(game) - the game now starting (players, ai, mapSize, map, simMods), so its end refines "
      "this PC's curve."
    );
    moho::gSimSpeedPlayedGame = &OnPlayedGame;
    static moho::CScrLuaBinder busy(
      moho::SCR_UserLuaInitSet(),
      "ScfaSimSpeed_Busy",
      &Binding<&BusyBody>,
      nullptr,
      "<global>",
      "bool, bool ScfaSimSpeed_Busy() - a sim-speed prediction is being made; and one is being made or finished. Ask "
      "ScfaSimSpeed_Predict again when it is done."
    );
    static moho::CScrLuaBinder predict(
      moho::SCR_UserLuaInitSet(),
      "ScfaSimSpeed_Predict",
      &Binding<&PredictBody>,
      nullptr,
      "<global>",
      "table ScfaSimSpeed_Predict(game) - the sim speed the players' probe curves predict for a game (count, curves, "
      "players, ai, mapSize, requested, lag), from similar reference games; nil without them."
    );
  }

  /**
   * Added in our engine implementation (issue #722): this PC's speed for a lobby with carried players, from its
   * stored probe curve as the lobby's prediction uses it (the played games' correction applied); 0 without a curve.
   */
  [[nodiscard]] std::uint32_t MeasuredSpeedPermille()
  {
    scfa::headless::SProbeCurve curve;
    if (!scfa::headless::PROBE_ParseCurve(StoredCurve(), curve)) {
      return 0u;
    }
    return scfa::headless::SIMSPEED_PermilleAtHeaviestStep(
      scfa::headless::SIMSPEED_Corrected(curve, StoredCorrection())
    );
  }

  struct SimProbeLuaFuncDefBootstrap
  {
    SimProbeLuaFuncDefBootstrap()
    {
      RegisterSimProbeBindings();
      moho::net_CarryMeasuredSpeed = &MeasuredSpeedPermille;
      moho::gStopSpeedPredictions = [] {
        PredictWorker().Stop();
      };
    }
  };

  SimProbeLuaFuncDefBootstrap gSimProbeLuaFuncDefBootstrap;
} // namespace

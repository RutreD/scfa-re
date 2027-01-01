// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <array>
#include <cstdint>
#include <deque>
#include <functional>
#include <optional>
#include <span>
#include <unordered_map>
#include <utility>
#include <vector>

#include "remote/client/BeatSynthesis.h"
#include "remote/client/PredictSteering.h"

// Added in our engine implementation, server mode (docs/servers/CLIENT_SERVER.md "Own units on the client"): the
// player's own units are shown ahead of the rest of the picture, where the server will have them when an order given
// now takes effect, so a click moves them at once instead of a round trip and the view buffer later.
//
// The display shows beat `D` (the view buffer holds the newest beats, InterpBuffer.h). An order sent now goes in at a
// beat the server answers with (`CommandAnswer`); the driver measures how far past the newest view that lands, and
// the display depth plus that is the lead `K`. Each own unit is shown at beat `D + K`:
// - up to the newest real view `N`, from the server's data (exact);
// - past it, carried on from the unit's state at `N`: towards the target of an order sent and not yet in the data,
//   with the unit's blueprint speed, acceleration, brake and turn rate, else by its last beat's motion, stopping at
//   the target of its last order; along the route the server's navigator has for it, when the server sent one
//   (issue #795, wire/PathLane.h).
// What the client learns later (a view, an answer, a new order) changes where a unit should stand; the difference
// between what it showed and what it now works out for that tick becomes an offset that fades over `smoothSeconds`,
// so a correction never jumps. One over `snapDistance` is applied at once (a teleport, a transport drop).
//
// A ground or naval unit has a lead of its own, up to `K` (`SteeredLead`): all of it on a move the client can work out;
// from the click until the views show it acting on the order where the server alone knows its way (a group's places in
// a formation); none while the views had it elsewhere than foretold (`Foretold`: others in its way).
//
// Winged aircraft, structures and units attached to something are never led: they are shown on the display's beat
// with everything else. A unit at rest shows the same at `D` and `D + K`, so leading it costs nothing.
//
// An aircraft that isn't winged (a gunship) is led while it is under way on a move or a Stop of this client's: the sim
// flies it by a rule of its own, which the prediction steps from the newest view (`RawHover`). From rest (the sim
// holds it back: a take-off) and without such an order it is shown on the display's beat, and its lead grows and
// shrinks a part of a beat a tick, so it never jumps.
//
// A Stop is predicted too: the unit brakes a step a beat from the tick after the order goes in.
//
// While the server's beats come without game time (a pause, the game over) every led unit holds the place it is drawn
// at. Inside, beats are counted in game time: a beat the sim didn't tick takes none (`Tick`), so the server's data has
// no standstill in it, and an order that goes in during a pause starts with the first beat that ticks again.
//
// Pure logic on plain transforms, for the unit tests; the driver feeds it the packets and commands.

namespace scfa::remote::client
{
  struct SPredictConfig
  {
    bool enabled = true;           // `net_ClientPredict`
    std::int32_t maxLeadBeats = 8; // `net_ClientPredictMaxLead`: the lead is never longer
    float smoothSeconds = 0.15f;   // `net_ClientPredictSmoothMs` / 1000: how long a correction takes to fade (1/e)
    float snapDistance = 12.0f;    // a correction longer than this (world units) is applied at once
    float beatSeconds = 0.1f;      // a beat of game time
    // Issue #795: the server's route is steered along only while the data shows the unit following it (heading within
    // 45 degrees of its next corner, turning towards it, or getting going); a unit the server moves elsewhere (a
    // formation's catch-up, a crowd) is carried on by its motion instead.
    bool routeWhileFollowed = true;
    /**
     * Issue #795: while the prediction moves the unit, a drawn step points no further off the drawn facing than 10
     * degrees or the prediction's own slide; the rest is drawn once the unit has turned (a new view turned the path
     * faster than the unit turns), unless the step goes back past its side; at most a second of its full-speed travel
     * is held back.
     */
    bool stepKeepsFacing = true;
    /**
     * `net_ClientPredictAir`: aircraft that hover are led while under way; false leaves them on the display's beat.
     */
    bool leadAircraft = true;
    /**
     * `net_ClientPredictCrowdDamp`: zero alternating speed/turn bumps and ground-unit sideways shoves in `Raw()`.
     */
    bool dampCrowdOscillation = true;
    /**
     * Experimental Variant A: per-unit / per-order lead horizon (full lead only for fresh/unsettled orders, relaxing
     * back to `mNewest + basePastNewest` during steady motion or rest).
     */
    bool perUnitLead = false;
    std::int32_t basePastNewest = 0;
    /**
     * Experimental Variant E: narrow `kStepFloorShare` to aligned cruising (angle < 15 deg, no sharp braking) and decay
     * backward overshoot corrections faster.
     */
    bool strictStepFloor = false;
    /**
     * Experimental Variant C: O(1) spatial-hash horizon clamp (`safePastN` 0..1) for approaching/close neighbors,
     * without adding separation forces. Requires `perUnitLead`.
     */
    bool adaptiveCrowdHorizon = false;
    /**
     * `net_ClientPredictMode` 4: units are steered by the simulation's own rule (PredictSteering.h: backing up to a
     * target behind them, sliding through a turn); false turns every unit's nose to its target and drives it there.
     */
    bool steerAsServer = true;
    /**
     * A steered unit left to the views is drawn where the newest of them has it, not at the beat everything else is
     * drawn at: nothing about it is a guess either way, and it shows an order as many beats sooner as views wait.
     */
    bool viewsAtNewest = true;

    [[nodiscard]] bool operator==(const SPredictConfig& other) const noexcept = default;
  };

  struct SPredictStats
  {
    std::uint64_t commands = 0;           // commands sent
    std::uint64_t moveCommands = 0;       // of them, moves the client predicted
    std::uint64_t stopCommands = 0;       // of them, stops the client predicted
    std::uint64_t approachCommands = 0;   // of them, orders towards a target the client predicted the start of
    std::uint64_t otherCommands = 0;      // of them, other orders that took their units off what was predicted
    std::uint64_t heldUnticked = 0;       // unit transforms held because their beat had no game time (a pause)
    std::uint64_t answered = 0;           // answers taken
    std::uint64_t refused = 0;            // of them, refused or dropped
    std::uint64_t answerOrderLost = 0;    // answers that came with no command waiting (counts must stay 0)
    std::uint64_t corrections = 0;        // corrections added to a unit's offset
    std::uint64_t handedOver = 0;         // steered units given back to the views, the prediction having been wrong
    std::uint64_t snaps = 0;              // corrections applied at once
    std::uint64_t slidesHeld = 0;         // drawn steps held to the facing (issue #795: no sideways slide)
    double correctionSum = 0.0;           // their lengths, all told
    double correctionMost = 0.0;          // the longest
    std::uint64_t displayed = 0;          // unit transforms given to the display
    std::uint64_t ledDisplayed = 0;       // of them, shown ahead of the display beat
    std::uint64_t predictedDisplayed = 0; // of them, past the newest view (worked out, not the server's)
    std::uint64_t reactionsMeasured = 0;  // orders whose start the server's data showed (ReactionBeats)
    std::uint64_t paths = 0;              // routes taken from the server (OnServerPath)
    std::uint64_t pathsUnknown = 0;       // of them, for a unit not known yet (kept until it comes)
    std::uint64_t routesGuessed = 0;      // moves the client guessed a route round something for (RoutePlanner)
    std::uint64_t hoverDisplayed = 0;     // hover aircraft transforms given to the display
    std::uint64_t hoverLedDisplayed = 0;  // of them, shown ahead of the display beat
  };

  class COwnUnitPredictor
  {
  public:
    using HeightAt = std::function<float(float x, float z)>;
    /**
     * The playable area's lowest x and z, then its highest.
     */
    using PlayableArea = std::function<std::array<float, 4>()>;

    void SetConfig(const SPredictConfig& config) noexcept;
    [[nodiscard]] const SPredictConfig& Config() const noexcept
    {
      return mConfig;
    }
    /**
     * Issue #795: the route to guess for unit `id` from (fromX, fromZ) to an order's point (toX, toZ), round what the
     * client knows stands in the way (PredictRoute.h); empty `corners`: straight there. Without it, straight.
     */
    using RoutePlanner = std::function<void(
      std::uint32_t id,
      float fromX,
      float fromZ,
      float toX,
      float toZ,
      std::vector<std::array<float, 2>>& corners
    )>;
    void SetRoutePlanner(
      RoutePlanner planner
    )
    {
      mPlanner = std::move(planner);
    }
    /**
     * Whether the server may well take unit `id` another way than `way`, from (fromX, fromZ), asked right after the
     * `RoutePlanner` for the same unit. Without it, no way is unsure.
     */
    using WayUnsure =
      std::function<bool(std::uint32_t id, float fromX, float fromZ, const std::vector<std::array<float, 2>>& way)>;
    void SetWayUnsure(
      WayUnsure wayUnsure
    )
    {
      mWayUnsure = std::move(wayUnsure);
    }
    /**
     * Whether unit `id` may stand at (x, z), for what the client knows of the ground. Without it, anywhere.
     */
    using GroundTest = std::function<bool(std::uint32_t id, float x, float z)>;
    void SetGroundTest(
      GroundTest stands
    )
    {
      mStands = std::move(stands);
    }
    /**
     * Where units may go: the simulation stops them at this border.
     */
    void SetPlayableArea(
      PlayableArea area
    )
    {
      mPlayable = std::move(area);
    }
    /**
     * The water's level at a place, for units that float (`SPredictMotion::floats`); without it there is no water.
     */
    void SetWater(
      HeightAt water
    )
    {
      mWater = std::move(water);
    }
    /**
     * The terrain ground-following units stand on; without it their height is carried from the data.
     */
    void SetHeights(
      HeightAt heights
    )
    {
      mHeights = std::move(heights);
    }

    /**
     * A real view's beat for one own unit: its transform at `beat` and how it moves. Units a view doesn't update keep
     * their last transform. Feed beats in order; `EndServerBeat` closes each one.
     */
    void
    OnServerTransform(std::int32_t beat, std::uint32_t id, const SSynthTransform& at, const SPredictMotion& motion);
    /**
     * Every own unit of real beat `beat` given: it is the newest the client holds. `ticked` false: the sim didn't
     * tick in it (a pause, the game over): it takes no game time, and led units hold their place through it.
     */
    void EndServerBeat(std::int32_t beat, bool ticked = true);
    /**
     * The unit is gone (dead, given away, no longer this player's).
     */
    void Forget(std::uint32_t id);
    /**
     * Issue #795: the route the server's navigator has for own unit `id` at real beat `beat`, as corners (world x, z),
     * the first the point it steers at; empty: none. Units carried on past the newest view follow it.
     */
    void OnServerPath(std::int32_t beat, std::uint32_t id, std::span<const std::array<float, 2>> corners);
    /**
     * Every unit's route is gone (the server sends them all again).
     */
    void ForgetPaths();

    /**
     * A command frame sent to the server, in the order sent (every command, so answers pair up), with the units it is
     * the next thing to do for (all of them when it replaces their orders; of an order added to the queue, those with
     * nothing queued). `move`: to the ground point (x, y, z). `stop`: a Stop. `approach`: an order that brings each
     * unit near the point (an attack, a build, a reclaim). `other`: any other order that replaces the units' orders.
     */
    struct SSentCommand
    {
      /**
       * A target a unit goes for before the order's point, and how near to it the unit surely has to come.
       */
      struct SFirstTarget
      {
        float x = 0.0f;
        float y = 0.0f;
        float z = 0.0f;
        float reach = 0.0f;
      };
      bool move = false;
      bool stop = false;
      bool approach = false;
      bool other = false;
      /**
       * A move whose units don't rest at the point (a patrol's first leg): once the data shows a unit on its way the
       * data's motion leads, as for a group's units.
       */
      bool guess = false;
      /**
       * A move its units leave to fight what they meet (an attack-move): an aircraft circles its target, so one on
       * such a move is left to the data, and any other may stay where it is.
       */
      bool engages = false;
      /**
       * A formation move: its units keep their places in the formation on the way, at the formation's pace. An
       * aircraft then flies at a place that moves, so one on such a move is left to the data.
       */
      bool inFormation = false;
      /**
       * Added to the units' queues (shift): the next thing to do only for a unit that holds no order of this client's
       * (the views show a unit's queue about a second late, so a quick second click still finds it empty).
       */
      bool queued = false;
      std::int32_t order = 0; // the order's id, as the views and its later edits name it; 0: none
      std::vector<std::uint32_t> ids;
      /**
       * Units that have orders already and get this one added behind them: they won't rest where those end.
       */
      std::vector<std::uint32_t> behind;
      /**
       * An approach: per unit of `ids`, how near to the point it surely has to come (its weapon's range, its build
       * distance), world units; negative: the client doesn't predict it for that unit.
       */
      std::vector<float> reach;
      /**
       * An attack-move or a patrol: per unit of `ids`, what it goes for first instead of the point (an engineer
       * reclaims what lies on the way before it goes on); empty: nothing for any of them.
       */
      std::vector<std::optional<SFirstTarget>> first;
      float x = 0.0f;
      float y = 0.0f;
      float z = 0.0f;
      std::int32_t expectedBeat = 0; // the beat it is likely to go in, as the driver estimates it
    };
    void OnCommandSent(SSentCommand command);
    /**
     * Whether unit `id` is shown acting on order `order`: the last one it was sent off by, or once it acted on that,
     * the first of its queue in the views (`firstInViews`). An edit of any other order leaves it as it is.
     */
    [[nodiscard]] bool ActsOn(std::uint32_t id, std::int32_t order, bool firstInViews) const;
    /**
     * The server's answer for the oldest command not yet answered: the beat it went in, or none (refused, dropped).
     */
    void OnCommandAnswered(std::optional<std::int32_t> beat);
    /**
     * Issue #721: `count` answered commands went to another host: their answers come again, before all others.
     */
    void OnCommandsSentAgain(std::size_t count);

    /**
     * The session shows the beat `displayBeat` at a new display tick (`advanced`), with own units `leadBeats` ahead.
     * Then `Display` for each own unit. A tick with no display time (a catch-up beat) holds every unit where it was.
     */
    void BeginDisplay(std::int32_t displayBeat, std::int32_t leadBeats, bool advanced);
    /**
     * What to show for `id` at this tick: the session draws it from `last` to `cur`. False: not one of ours.
     */
    [[nodiscard]] bool Display(std::uint32_t id, SSynthTransform& last, SSynthTransform& cur);
    /**
     * True if the last Display call broke the unit's drawn trail (including a return to the server pose).
     */
    [[nodiscard]] bool LastDisplayWasCorrection() const
    {
      return mDisplayCorrection;
    }
    /**
     * Every unit `Display` has a transform for.
     */
    void ForEachUnit(const std::function<void(std::uint32_t)>& visit) const;
    /**
     * The lead from the last answers' leads: their lower median, answers a stalled link held back (over 2 seconds)
     * left out. With fewer than three the first guess counts as one more.
     */
    [[nodiscard]] static std::int32_t LeadFromAnswers(std::span<const std::int32_t> leads);
    /**
     * Whether the predictor knows `id` (it gets display transforms).
     */
    [[nodiscard]] bool Knows(
      std::uint32_t id
    ) const
    {
      return mUnits.contains(id);
    }

    /**
     * The ground point of `id`'s newest order goal; false: none. For `net_ClientPredictTrace`.
     */
    [[nodiscard]] bool NewestGoal(
      const std::uint32_t id,
      float& x,
      float& z
    ) const
    {
      const auto found = mUnits.find(id);
      if (found == mUnits.end() || found->second.goals.empty() || found->second.goals.back().kind != EGoal::Move) {
        return false;
      }
      x = found->second.goals.back().x;
      z = found->second.goals.back().z;
      return true;
    }

    /**
     * Where `id` stands at `beat` with what the client knows now (no offset); false: unknown. For the tests.
     */
    [[nodiscard]] bool RawAt(std::uint32_t id, std::int32_t beat, SSynthTransform& out) const;
    /**
     * Where the screen will draw `id` at `beat`: its prediction there with the correction it is shown with now. False:
     * not a unit that is led (not ours, or one `Display` leaves to the data).
     */
    [[nodiscard]] bool LeadAt(std::uint32_t id, std::int32_t beat, SSynthTransform& out) const;
    /**
     * The lead `id` was last shown with, in beats: the units' own, or a hover aircraft's share of it. For the probe.
     */
    [[nodiscard]] float ShownLeadOf(std::uint32_t id) const;
    /**
     * Whether `id` is currently clamped by `adaptiveCrowdHorizon` (Variant C). For diagnostics/tests.
     */
    [[nodiscard]] bool IsCrowdClamped(
      std::uint32_t id
    ) const
    {
      const auto found = mUnits.find(id);
      return found != mUnits.end() && found->second.crowdHoldTicks > 0;
    }
    /**
     * The lead the last display tick showed own units with, in beats past the beat displayed.
     */
    [[nodiscard]] std::int32_t ShownLead() const noexcept
    {
      return mLedReal - mLowestReal;
    }

    [[nodiscard]] const SPredictStats& Stats() const noexcept
    {
      return mStats;
    }
    [[nodiscard]] std::int32_t NewestBeat() const noexcept
    {
      return mNewestReal;
    }
    /**
     * How many beats after a move order goes in the server's data shows the unit acting on it (the sim starts a move a
     * few beats later: a path search, the steering's turn), the median of the last orders measured.
     */
    [[nodiscard]] std::int32_t ReactionBeats() const noexcept
    {
      return mReactionBeats;
    }
    /**
     * The beat own units are shown at this tick (the display's beat and the lead).
     */
    [[nodiscard]] std::int32_t LedBeat() const noexcept
    {
      return mLedReal;
    }
    /**
     * Beat `real` in game time: how many beats up to it the sim ticked. Two beats with the same game time have a
     * pause between them; beats the client has no view of yet count as ticking.
     */
    [[nodiscard]] std::int32_t GameBeat(
      const std::int32_t real
    ) const noexcept
    {
      return Tick(real);
    }

  private:
    enum class EGoal : std::uint8_t
    {
      Move,  // to a ground point
      Stop,  // brakes where it is
      Other, // an order the client doesn't predict: the unit goes by the data's motion
    };
    struct SSample
    {
      std::int32_t beat = 0;
      SSynthTransform at;
    };
    /**
     * An order a unit follows in the prediction: where to, and from which beat.
     */
    struct SGoal
    {
      EGoal kind = EGoal::Move;
      std::uint64_t command = 0; // its sequence number (`mSent`)
      float x = 0.0f;
      float y = 0.0f;
      float z = 0.0f;
      std::int32_t real = 0; // the real beat it goes in: the answer's, else the driver's estimate
      std::int32_t beat = 0; // the same in game time (`OrderTick`)
      bool answered = false;
      bool reactionSeen = false; // its start in the data was measured (ReactionBeats)
      /**
       * A Stop: the unit's shortest step in the data since the data showed it braking, and whether the data has moved
       * the unit on since (something else took the unit over).
       */
      float slowest = 3.0e38f;
      bool movedOn = false;
      /**
       * Variant A (`perUnitLead`): game beat at which the client issued this Stop, so braking starts immediately from
       * `mNewest == stopStart + 1` without ramping `unitLead` forward.
       */
      std::int32_t stopStart = -1;
      /**
       * One unit of a group moved together: the point is a guess at its place in the formation the sim lays out
       * around the target, so once the data shows the unit acting on the order, the data's motion leads, not the point.
       */
      bool guessed = false;
      /**
       * It is such a place in a group, with no way round something known on the way there.
       */
      bool slot = false;
      /**
       * The start of an order whose unit may not have to move at all (towards a target it may reach already, an
       * attack-move or a patrol it may leave at once for what is near): the data is waited for only as long as an
       * order takes to show.
       */
      bool approach = false;
      /**
       * A hover aircraft's Stop: `x`, `z` are the place it flies at, taken from the data when the Stop went in.
       */
      bool anchored = false;
      /**
       * A hover aircraft's move: whether the data had it flying when the order went in (1), at rest (-1), or doesn't
       * say yet (0). Flying, it acts on the order a beat sooner.
       */
      std::int8_t underWay = 0;
      /**
       * Issue #795: the route the client guessed for it round what stands in the way (corners, world x, z); empty:
       * straight there.
       */
      std::vector<std::array<float, 2>> route;
      std::array<float, 2> routeFrom{}; // where the unit stood when it was guessed
      std::int32_t order = 0;           // `SSentCommand::order`
      bool wayUnsure = false;           // the server may take another way: led only until the views show it acting
      std::int32_t actedFrom = -1;      // the first beat the data shows the unit acting on it; -1: not seen
      bool goesOn = false;              // an order was added behind it: the unit passes its point without stopping
      bool sideOpen = false;            // straight behind the unit: which way round it turns, the views have to show
    };
    struct SUnit
    {
      std::uint32_t id = 0;
      SPredictMotion motion;
      std::deque<SSample> history; // the server's transforms, ascending beats
      std::vector<SGoal> goals;    // newest last
      // Issue #795: the server's route for it (corners, world x, z) and the real beat it last changed; empty: none.
      std::vector<std::array<float, 2>> path;
      std::int32_t pathBeat = -1;
      std::array<std::array<float, 2>, 1> pathEnd{}; // where the route it had last ended, and the beat that was sent
      std::int32_t pathEndBeat = -1;
      /**
       * How the server steers it now on the order it acts on, followed beat by beat in its data (FollowSteering):
       * whether it backs up, and which way a hovercraft still turning is steered.
       */
      SSteering steering;
      std::uint64_t steeringOf = 0;    // the order's sequence number; 0: not known
      std::int32_t steeringBeat = -1;  // the beat it stands for
      std::int32_t steeringMisses = 0; // beats in a row the data went another way
      bool heldBack = false;           // it went slower there than it is steered (a slope, a crowd)
      /**
       * The display: what it last showed, the raw transform that came from and the beat it stood for.
       */
      bool shown = false;
      SSynthTransform shownAt;
      SSynthTransform rawAt;
      std::int32_t rawBeat = 0;
      /**
       * The step on the ground the last tick drew.
       */
      float stepX = 0.0f;
      float stepZ = 0.0f;
      /**
       * The correction still to fade: position, and orientation as a quaternion (w, x, y, z).
       */
      float ex = 0.0f;
      float ey = 0.0f;
      float ez = 0.0f;
      SSynthTransform eq; // only its orientation is used
      // What the prediction said of beats the views hadn't shown yet, ascending; how many beats in a row it was wrong
      // and right; and whether the unit is shown by the views until it is right again (Foretold).
      std::deque<SSample> foretold;
      std::int32_t wrongBeats = 0;
      std::int32_t rightBeats = 0;
      bool handedOver = false;
      std::uint64_t ledOf = 0;     // the newest order its lead was set for (SteeredLead)
      bool bridged = false;        // it was drawn acting on that order at once
      bool bridging = false;       // and is led ahead of the views for it now
      std::int32_t bridgedAt = -1; // the newest view's beat when that began
      float bridgeAhead = 0.0f;    // how far its lead put it ahead of the place it was drawn at, while bridged
      bool followsViews = false;   // led only until the views show it acting on that order
      float rawPart = 0.0f;        // the part of a beat `rawAt` lies past `rawBeat`
      // A hover aircraft or a steered unit: the lead it was last shown with, in beats (a part of a beat a tick towards
      // the lead or 0).
      float lead = 0.0f;
      /**
       * Beats without game time between the display's beat and the one shown ahead, when it was last drawn.
       */
      std::int32_t leadGap = 0;
      /**
       * Variant A (`perUnitLead`): per-unit fractional lead in beats, matching pause gap bookkeeping.
       */
      float unitLead = 0.0f;
      std::int32_t unitGap = 0;
      float rawFrac = 0.0f;
      /**
       * Variant C (`adaptiveCrowdHorizon`): hysteresis countdown and allowed beats past `mNewest`.
       */
      std::int32_t crowdHoldTicks = 0;
      std::int32_t crowdCapPast = 1;
    };
    struct SPending
    {
      std::uint64_t sequence = 0;
      bool tracked = false; // its units hold a goal for it
      std::vector<std::uint32_t> ids;
    };

    /**
     * What a unit at `at` is shown doing on an order that brings it within `reach` of (x, z): the start of its way
     * there (`goal` becomes a move to where it comes into reach), or nothing when it is that near already, isn't
     * predicted (a negative `reach`) or hovers.
     */
    void AimApproach(
      std::uint32_t id,
      const SUnit& unit,
      const SSynthTransform& at,
      float x,
      float y,
      float z,
      float reach,
      SGoal& goal
    );
    /**
     * Whether `unit` rests at `at` with its footprint in the same map cell as at the point (x, z): the sim's navigator
     * is at its goal with the order, and the unit doesn't move.
     */
    [[nodiscard]] bool StandsAt(const SUnit& unit, const SSynthTransform& at, float x, float z) const;
    /**
     * The server's transform of `unit` at `beat` (its latest at or before); false: none that old.
     */
    [[nodiscard]] static bool AuthAt(const SUnit& unit, std::int32_t beat, SSynthTransform& out);
    /**
     * The server's newest transform of `unit` before `beat`, and how many beats before it lies; 0: none.
     */
    [[nodiscard]] static std::int32_t AuthBefore(const SUnit& unit, std::int32_t beat, SSynthTransform& out);
    /**
     * An aircraft's velocity over its last step up to `beat` (world units a second); false: the data doesn't say.
     */
    [[nodiscard]] bool HoverStepAt(const SUnit& unit, std::int32_t beat, float& vx, float& vz) const;
    [[nodiscard]] bool Raw(const SUnit& unit, std::int32_t beat, SSynthTransform& out) const;
    /**
     * `Raw` for an aircraft that isn't winged: past the newest view, the sim's hover rule towards its order's point.
     */
    [[nodiscard]] bool RawHover(const SUnit& unit, std::int32_t beat, SSynthTransform& out) const;
    /**
     * The place a hover aircraft in a group flies at, read from its last steps on the order: `goal` only guesses it.
     * False: it hasn't flown on the order for long enough, or its views are missing.
     */
    [[nodiscard]] bool HoverSlot(const SUnit& unit, const SGoal& goal, std::int32_t acts, float& x, float& z) const;
    /**
     * The velocity a hover aircraft wanted, in the middle of some steps: it points to its place.
     */
    struct SHoverWant
    {
      float atX = 0.0f; ///< where the aircraft was then
      float atZ = 0.0f;
      float x = 0.0f;
      float z = 0.0f;
      bool full = false; ///< about its top speed, or more: its place may be further away than that
    };
    /**
     * From the last steps up to the view of beat `last`. False: a view of them is missing.
     */
    [[nodiscard]] bool HoverWantAt(const SUnit& unit, std::int32_t last, SHoverWant& out) const;
    /**
     * `Raw` between two beats (`beat` plus `part` of the next), interpolating position and orientation.
     */
    [[nodiscard]] bool RawBetween(const SUnit& unit, std::int32_t beat, float part, SSynthTransform& out) const;
    /**
     * Whether a hover aircraft is shown ahead now: flying level on a move or a Stop of this client's.
     */
    [[nodiscard]] bool HoverLed(const SUnit& unit) const;
    /**
     * `Display` for a hover aircraft.
     */
    [[nodiscard]] bool DisplayHover(SUnit& unit, SSynthTransform& last, SSynthTransform& cur);
    /**
     * `Raw` between two beats, places and facing.
     */
    [[nodiscard]] bool RawSteered(const SUnit& unit, std::int32_t beat, float part, SSynthTransform& out) const;
    /**
     * The lead to show a steered unit with: all of it from the tick of a new order on, `bridges` while the views don't
     * show the unit acting on one it is led for only that long.
     */
    [[nodiscard]] float SteeredLead(SUnit& unit, float full, std::int32_t gap, bool& bridges) const;
    /**
     * Holds the step drawn to `shown` near the last one drawn: changed by no more than the prediction's own step there
     * (from `beforeX`, `beforeZ` to `stepX`, `stepZ`) and a little, and not turned back where that isn't; no longer
     * than the unit goes, and along the body `shown` has (`stepYaw`: the prediction's at that step, `raw`: its place).
     */
    void KeepTravel(
      const SUnit& unit,
      float beforeX,
      float beforeZ,
      float stepX,
      float stepZ,
      float stepYaw,
      const SSynthTransform& raw,
      SSynthTransform& shown
    ) const;
    /**
     * `Display` for a unit steered as the server steers it.
     */
    [[nodiscard]] bool DisplaySteered(SUnit& unit, SSynthTransform& last, SSynthTransform& cur);
    /**
     * The lead to show `unit` with this tick, on its way to `wanted` (its drawn pace changes by a part of a beat).
     */
    [[nodiscard]] float LeadTowards(const SUnit& unit, float wanted, std::int32_t gap) const;
    /**
     * Holds the newest view against what was predicted of it: hands the unit over to the views, or takes it back.
     */
    void Foretold(SUnit& unit);
    /**
     * Whether `unit` has a lead of its own (`SUnit::lead`), not the display's.
     */
    [[nodiscard]] bool LeadsAlone(
      const SUnit& unit
    ) const noexcept
    {
      return unit.motion.hover || SteersAsServer(unit);
    }
    /**
     * Issue #795: a moving unit's drawn facing turned to its drawn step (no sideways slide while a correction fades).
     */
    void
    FaceDrawnStep(SUnit& unit, std::int32_t beat, float fracLead, const SSynthTransform& raw, SSynthTransform& shown);
    /**
     * Whether the server's data shows `unit` acting on an order that went in at `beat`: its motion at the newest view
     * differs from its motion just before that beat (it turned, braked or got going).
     */
    [[nodiscard]] bool ReactedSince(const SUnit& unit, std::int32_t beat) const;
    /**
     * Whether `unit` went straight on at an even pace over the three beats before `beat`.
     */
    [[nodiscard]] bool SteadyBefore(const SUnit& unit, std::int32_t beat) const;
    /**
     * Whether the newest view still has the goal straight behind the unit (`SGoal::sideOpen`).
     */
    [[nodiscard]] bool SideStillOpen(const SUnit& unit, const SGoal& goal) const;
    /**
     * The newest view that still shows `unit` without `goal`: for a move it is steered on, the last before it is
     * expected to act on it, and until then its order before that leads it. For any other, the beat it goes in.
     */
    [[nodiscard]] std::int32_t LeadsFrom(const SUnit& unit, const SGoal& goal) const;
    /**
     * The first beat after `beat` whose step in the server's data differs from the unit's step just before it (a
     * smaller change than ReactedSince asks: a unit braking gently differs a little first); `mNewest` when none.
     */
    [[nodiscard]] std::int32_t FirstChangedStep(const SUnit& unit, std::int32_t beat) const;
    /**
     * The unit's step a beat as of `beat` in the server's data: the mean of its last steps while they agree. Places
     * come rounded to the wire's 1/64 unit, so one step is known to a 64th only, and a brake predicted from it rested
     * the unit up to a sixth of a unit off, differently each view.
     */
    [[nodiscard]] float SteadyStep(const SUnit& unit, std::int32_t beat) const;
    /**
     * Whether `unit` is steered by the simulation's rule (`SPredictConfig::steerAsServer`).
     */
    [[nodiscard]] bool SteersAsServer(
      const SUnit& unit
    ) const noexcept
    {
      return mConfig.steerAsServer && unit.motion.steered && !unit.motion.hover;
    }
    /**
     * Whether the unit may stand at (x, z): inside the border, on ground it can be on.
     */
    [[nodiscard]] bool MayStand(const SUnit& unit, float x, float z) const;
    /**
     * Brings `unit.steering` to the newest beat: the steering of `goal`, the order the data shows it acting on.
     */
    void FollowSteering(SUnit& unit, const SGoal& goal) const;
    /**
     * Whether the server's unit has a newer order's point by `beat`, a beat after that order went in: its last one's
     * route's end doesn't stop it any more, and it goes on as it was steered until it acts on the new one.
     */
    [[nodiscard]] static bool Replaced(const SUnit& unit, const SGoal& goal, std::int32_t beat);
    /**
     * What the server steers `unit` at on `goal` at `beat` from (x, z): the next corner of its route, or the order's
     * point.
     */
    [[nodiscard]] SSteerTarget
    SteersAt(const SUnit& unit, const SGoal& goal, std::int32_t beat, float x, float z) const;
    /**
     * The share of its speed the water at (x, z) leaves `motion` (`WadingShare`); 1 without the terrain.
     */
    [[nodiscard]] float WadingAt(const SPredictMotion& motion, float x, float z) const;
    /**
     * Whether the server's navigator is done with the route `along`, steered at its corner `at`, from (x, z).
     */
    [[nodiscard]] static bool
    RouteReached(const SGoal& goal, std::span<const std::array<float, 2>> along, std::size_t at, float x, float z);
    /**
     * The server's route for `goal` as `unit` is steered by it now; empty: none, or none it goes by yet.
     */
    [[nodiscard]] std::span<const std::array<float, 2>> RouteFor(const SUnit& unit, const SGoal& goal) const;
    /**
     * The first beat whose place shows the unit acting on `stop`, a Stop goal.
     */
    [[nodiscard]] std::int32_t StopShownFrom(const SGoal& stop) const noexcept;
    /**
     * The goal a unit follows at `beat` in the prediction, null when none.
     */
    [[nodiscard]] const SGoal* GoalAt(const SUnit& unit, std::int32_t beat) const;
    void Trim(SUnit& unit) const;
    /**
     * How many real beats up to `real` had no game time.
     */
    [[nodiscard]] std::int32_t Stood(std::int32_t real) const noexcept;
    /**
     * Real beat `real` in game time: the beats before it that ticked (later ones than the newest count as ticking).
     */
    [[nodiscard]] std::int32_t Tick(
      const std::int32_t real
    ) const noexcept
    {
      return real - Stood(real);
    }
    /**
     * Whether the game stands as far as the client knows: the newest real beat had no game time.
     */
    [[nodiscard]] bool Standing() const noexcept
    {
      return !mStood.empty() && mStood.back()[1] == mNewestReal;
    }
    /**
     * The game time an order that goes in at `real` acts from: in a beat without game time, the next that ticks.
     */
    [[nodiscard]] std::int32_t OrderTick(std::int32_t real) const noexcept;

    struct SCrowdEntry
    {
      float x = 0.0f;
      float z = 0.0f;
      float vx = 0.0f;
      float vz = 0.0f;
      SUnit* unit = nullptr;
      std::int32_t cx = 0;
      std::int32_t cz = 0;
      std::int32_t next = -1;
    };
    struct SCrowdBucket
    {
      std::int64_t key = 0;
      std::int32_t head = -1;
      bool occupied = false;
    };

    SPredictConfig mConfig;
    HeightAt mHeights;
    HeightAt mWater;
    PlayableArea mPlayable;
    RoutePlanner mPlanner;
    WayUnsure mWayUnsure;
    GroundTest mStands;
    std::unordered_map<std::uint32_t, SUnit> mUnits;
    /**
     * Reusable scratch buffers for `adaptiveCrowdHorizon` spatial hash (no per-tick heap allocations).
     */
    std::vector<SCrowdEntry> mCrowdEntries;
    std::vector<SCrowdBucket> mCrowdBuckets;
    /**
     * Issue #795: routes for units not known yet (the beat and the corners), taken with their first transform.
     */
    std::unordered_map<std::uint32_t, std::pair<std::int32_t, std::vector<std::array<float, 2>>>> mWaitingPaths;
    std::deque<SPending> mPending;       // sent and not answered, oldest first
    std::deque<std::int32_t> mReactions; // the last orders' starts in the data, beats after they went in
    std::int32_t mReactionBeats = 2;     // their median; 2 before any was measured
    std::uint64_t mSent = 0;
    /**
     * Runs of real beats without game time (first, last), oldest first; the oldest are folded into a count, which
     * every beat the predictor is still asked about lies after. From here down beats are in game time.
     */
    std::vector<std::array<std::int32_t, 2>> mStood;
    std::int32_t mStoodBefore = 0;
    std::int32_t mNewestReal = -1; // the newest real beat
    std::int32_t mNewest = -1;     // the same in game time
    bool mDisplayCorrection = false;
    std::int32_t mLedReal = 0;     // this tick's display beat, lead included, as a real beat
    std::int32_t mLowestReal = 0;  // and without the lead
    std::int32_t mDisplayBeat = 0; // `mLedReal` in game time
    std::int32_t mLowestDisplay = 0;
    std::int32_t mLedStood = 0; // `Stood(mLedReal)` at the last tick
    bool mAdvanced = true;
    bool mHeld = false; // this tick the game stands where own units are shown: the screen holds
    SPredictStats mStats;
  };
} // namespace scfa::remote::client

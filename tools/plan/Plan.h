// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation (issue #610): what a change can affect, which targets a build must be asked for
// to check it, and which evidence a merge needs. One planner answers the three for `scfa check --plan` on a computer
// and in a workflow. It follows a change through the inputs that a build statement really reads; what only has to
// be built first carries no change. Where the graph of a configuration is missing or may no longer hold, it asks for
// everything there and says why.

#include "plan/Graph.h"

#include <expected>
#include <string>
#include <vector>

namespace scfa::plan
{
  inline constexpr int kPlanSchema = 1;

  /**
   * A part of the engine by its folders, for the reasons a plan gives and for the recorded games it asks for.
   */
  struct Module
  {
    std::string name;
    std::vector<std::string> paths; // regular expressions on the path from the checkout's root
    /**
     * "extended" when a change here that reaches a program that plays recorded games needs the extended set.
     */
    std::string replay;
  };

  /**
   * A tie that no build statement shows: a file that a test reads by a path its code makes (`tests`), or one that a
   * step of the build reads without naming it (`makes`: what the step writes, from the build folder on, or a
   * checked-in file that is written from it, from the checkout's root on).
   */
  struct Tie
  {
    std::vector<std::string> paths;
    std::vector<std::string> tests;
    std::vector<std::string> makes;
    std::string why;
  };

  struct Policy
  {
    int version = 0;
    /**
     * Every configuration that a full check covers. One without a graph is planned as "everything".
     */
    std::vector<std::string> configurations;
    /**
     * The parts whose programs run the simulation: what links into them decides a recorded game.
     */
    std::vector<std::string> replayPrograms;
    std::vector<Module> modules;
    /**
     * Files that are text for people and reach no build: only when the graph does not name them either.
     */
    std::vector<std::string> prose;
    /**
     * The planner and what it reads: a change to one of them is judged by everything, never by the change's own plan.
     */
    std::vector<std::string> planner;
    std::vector<Tie> ties;
  };

  [[nodiscard]] std::expected<Policy, std::string> ReadPolicy(const std::string& text);

  /**
   * The lines of `git diff --name-status --no-renames`.
   */
  [[nodiscard]] std::expected<std::vector<Change>, std::string> ReadChanges(const std::string& text);

  /**
   * A graph with what changed between its commit and the change's base, by which it may be out of date. Such a file
   * is not part of the change: it only decides how far the graph still holds.
   */
  struct Snapshot
  {
    Graph graph;
    std::vector<Change> drift;
  };

  /**
   * What today's rules ask of the change, read from their own sources by the command: kept while the plan is shadow.
   */
  struct Existing
  {
    std::string replay = "unknown"; // none, smoke, core or extended
    std::string replayWhy;
    struct Check
    {
      std::string name;
      bool runs = false;
      std::string why;
    };
    std::vector<Check> checks;
  };

  [[nodiscard]] std::expected<Existing, std::string> ReadExisting(const std::string& text);

  struct Request
  {
    Policy policy;
    std::vector<Change> changes;
    std::vector<Snapshot> snapshots;
    Existing existing;
    std::string base;
    std::string head;
    std::string headTree;
    bool dirty = false;
    /**
     * Every file of the change's head, when `filesKnown`: a tie whose paths fit none of them is out of date.
     */
    std::vector<std::string> files;
    bool filesKnown = false;
  };

  /**
   * The plan as JSON. It is made for every request: what cannot be decided is in it as "everything", with the reason.
   */
  [[nodiscard]] std::string MakePlan(const Request& request);

  /**
   * What is wrong with a plan's text: a key or a word that the layout does not have, a part that is missing, or a plan
   * that asks for nothing though something changed. Empty when it may be used; whoever reads a plan runs everything
   * when this is not empty.
   */
  [[nodiscard]] std::vector<std::string> CheckPlan(const std::string& text);

  /**
   * The plan for a person: a few lines for each configuration, each decision with the files that led to it.
   */
  [[nodiscard]] std::expected<std::string, std::string> DescribePlan(const std::string& text);
} // namespace scfa::plan

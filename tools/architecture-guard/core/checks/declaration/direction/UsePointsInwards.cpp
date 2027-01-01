// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "core/checks/declaration/direction/UsePointsInwards.h"

#include "core/evidence/ModuleEvidence.h"
#include "core/model/declaration/Declaration.h"
#include "core/rule/contract/Rule.h"
#include "core/rule/sample/SampleModule.h"

#include <array>

namespace architecture_guard
{
  namespace
  {
    constexpr std::array kRefusals{
      Refusal{
        "unknown-part",
        "`{subject}` names the part `{object}`, which the declaration does not have",
        "The permission would hold for nothing.",
        "Correct the name, or declare the part."
      },
      Refusal{
        "outwards",
        "`{subject}` may not be permitted to use `{object}`, which stands further outside",
        "The inner part could no longer be changed, tested or used without the outer one, and a circle becomes "
        "possible.",
        "Turn the dependency round: the inner part owns the contract, and the outer one fulfils it."
      },
      Refusal{
        "apart",
        "`{subject}` may not be permitted to use `{object}`: the parts of their layer stand apart",
        "One of them could no longer be added, changed or taken away alone.",
        "Move what both need into a part further inside."
      }
    };
    constexpr std::array kWords{
      Word{
        "use",
        Owner::Part,
        {},
        "Another part whose public headers this part may include. It stands above this part."
      },
      Word{"use", Owner::Layer, {}, "The same for each part of the layer."},
      Word{"parts", Owner::Layer, "apart", "`parts apart`: no part of this layer may use another one of it."}
    };

    void Judge(
      const ModuleEvidence& module,
      Verdict& verdict
    )
    {
      const auto& declaration = module.declaration;
      for (const auto& entry : declaration.entries) {
        if (entry.owner == Owner::Module || entry.word != "use" || entry.value.empty()) {
          continue;
        }
        verdict.Judged();
        // What a layer is permitted holds for its first part too, so all that stands further inside stands above that.
        const bool ofLayer = entry.owner == Owner::Layer;
        const auto layer = ofLayer ? entry.at : declaration.parts[entry.at].layer;
        const auto& user = ofLayer ? declaration.layers[entry.at].folder : declaration.parts[entry.at].folder;
        const auto refuse = [&](const std::string_view refusal) {
          verdict.Refuse(refusal, declaration.file, entry.line, user, entry.value);
        };
        const auto used = PartIn(declaration, entry.value);
        if (used == kNone) {
          refuse("unknown-part");
        } else if (
          ofLayer ? declaration.parts[used].layer == kNone || declaration.parts[used].layer >= layer : used >= entry.at
        ) {
          refuse("outwards");
        } else if (
          layer != kNone && declaration.parts[used].layer == layer && SaysOfLayer(declaration, layer, "parts", "apart")
        ) {
          refuse("apart");
        }
      }
    }

    std::vector<Sample> Samples()
    {
      constexpr std::string_view kTwo = "module m\nlayer x\npart x/a\npart x/b\nuse x/a";
      return {
        {SampleModule(kTwo)},
        {SampleModule("module m\nlayer x\nparts apart\npart x/a\nlayer y\nparts apart\npart y/b\nuse x/a")},
        {SampleModule("module m\nlayer x\nparts apart\npart x/a"), {}, false},
        {SampleModule("module m\nlayer x\npart x/a\nlayer y\nuse x/a\npart y/b")},
        {SampleModule("module m\nlayer x\nuse x/b\npart x/a\npart x/b"),
         {SampleModule::Refused(3, "outwards", "x", "x/b")}},
        {SampleModule("module m\nlayer x\npart x/a\nuse x/c"),
         {SampleModule::Refused(4, "unknown-part", "x/a", "x/c")}},
        {SampleModule("module m\nlayer x\npart x/a\nuse x/b\npart x/b"),
         {SampleModule::Refused(4, "outwards", "x/a", "x/b")}},
        {SampleModule("module m\nlayer x\npart x/a\nuse x/a"), {SampleModule::Refused(4, "outwards", "x/a", "x/a")}},
        {SampleModule("module m\nlayer x\nparts apart\npart x/a\npart x/b\nuse x/a"),
         {SampleModule::Refused(6, "apart", "x/b", "x/a")}},
      };
    }
  } // namespace

  Rule UsePointsInwards()
  {
    return {
      "use-points-inwards",
      "A part is permitted to use only what stands further inside.",
      kRefusals,
      kWords,
      Judge,
      Samples
    };
  }
} // namespace architecture_guard

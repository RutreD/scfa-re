// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "assembly/rules/AllRules.h"

#include "core/checks/declaration/direction/UsePointsInwards.h"
#include "core/checks/declaration/need/PermissionIsUsed.h"
#include "core/checks/declaration/whole/DeclarationIsWhole.h"
#include "core/checks/names/foreign-words/LayerAvoidsForeignWords.h"
#include "core/checks/structure/collection/CollectionHoldsEachPart.h"
#include "core/checks/structure/includes/IncludeFollowsItsDirection.h"
#include "core/checks/structure/language-modules/LanguageModuleIsNotTakenIn.h"
#include "core/checks/structure/outside-code/OutsideCodeComesByItsHeader.h"
#include "core/checks/structure/outside-headers/OutsideHeaderIsDeclared.h"
#include "core/checks/structure/place/FileLiesInAPart.h"

namespace architecture_guard
{
  std::vector<Rule> AllRules()
  {
    return {
      DeclarationIsWhole(),
      UsePointsInwards(),
      PermissionIsUsed(),
      FileLiesInAPart(),
      IncludeFollowsItsDirection(),
      OutsideHeaderIsDeclared(),
      OutsideCodeComesByItsHeader(),
      LanguageModuleIsNotTakenIn(),
      CollectionHoldsEachPart(),
      LayerAvoidsForeignWords(),
    };
  }
} // namespace architecture_guard

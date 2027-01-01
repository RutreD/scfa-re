// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "legacy/containers/Map.h"
#include "moho/sim/CSimConCommand.h"

#include <algorithm>
#include <map>
#include <string>

#include "scfa/core/containers/String.h"

namespace
{
  /**
   * Command names compare case-insensitively: every descent in `sSimConList`
   * ends in `scfa::STR_CompareNoCase` on the two `c_str()`s.
   */
  struct SimConCommandNameLess
  {
    [[nodiscard]]
    static bool operator()(
      const fa::string& lhs,
      const fa::string& rhs
    ) noexcept
    {
      return scfa::STR_CompareNoCase(lhs.c_str(), rhs.c_str()) < 0;
    }
  };

  /**
   * `moho::sSimConList`: every sim console command, keyed by its name.
   */
  using SimConCommandRegistry = fa::map<fa::string, moho::CSimConCommand*, SimConCommandNameLess>;

  [[nodiscard]] SimConCommandRegistry& GetSimConCommandRegistry()
  {
    static SimConCommandRegistry sRegistry;
    return sRegistry;
  }

  /**
   * Returns the case-insensitive lower-bound node for one command name in the
   * sim-command registry tree.
   */
  [[nodiscard]] SimConCommandRegistry::iterator FindSimConLowerBound(
    SimConCommandRegistry& registry,
    const fa::string& commandName
  )
  {
    return registry.lower_bound(commandName);
  }

  /**
   * Returns the lower-bound iterator only when the candidate compares as an
   * exact case-insensitive match for `commandName`; otherwise returns `end()`.
   */
  [[nodiscard]] SimConCommandRegistry::iterator FindSimConExactOrEnd(
    SimConCommandRegistry& registry,
    const fa::string& commandName
  )
  {
    const auto candidate = FindSimConLowerBound(registry, commandName);
    if (candidate == registry.end()) {
      return registry.end();
    }

    return scfa::STR_CompareNoCase(commandName.c_str(), candidate->first.c_str()) < 0 ? registry.end() : candidate;
  }

  /**
   * Forces lazy construction of the global case-insensitive sim-command
   * registry map before first use.
   */
  void InitSimConList()
  {
    (void)GetSimConCommandRegistry();
  }

} // namespace

namespace moho
{
  /**
   * construct-and-insert (called only on the not-found path). No separate source line to write for these -- they are
   * `operator[]`'s own standard-library internals.
   */
  CSimConCommand::CSimConCommand(
    const bool allowWithoutCheats,
    const char* const name
  )
    : mName(name)
    , mAllowWithoutCheats(allowWithoutCheats ? 1u : 0u)
  {
    InitSimConList();

    if (mName == nullptr || *mName == '\0') {
      return;
    }

    GetSimConCommandRegistry()[fa::string(mName)] = this;
  }

  CSimConCommand::~CSimConCommand()
  {
    if (mName == nullptr || *mName == '\0') {
      return;
    }

    // Added in our engine implementation: a later command of this name has taken the entry over and keeps it.
    SimConCommandRegistry& registry = GetSimConCommandRegistry();
    const auto entry = FindSimConExactOrEnd(registry, fa::string(mName));
    if (entry != registry.end() && entry->second == this) {
      registry.erase(entry);
    }
  }

  CSimConCommand* CSimConCommand::Identity()
  {
    return this;
  }

  CSimConCommand* FindRegisteredSimConCommand(
    const std::string& commandName
  )
  {
    InitSimConList();

    if (commandName.empty()) {
      return nullptr;
    }

    auto& registry = GetSimConCommandRegistry();
    const auto it = FindSimConExactOrEnd(registry, fa::string(commandName.c_str()));
    if (it == registry.end()) {
      return nullptr;
    }

    return it->second;
  }
} // namespace moho

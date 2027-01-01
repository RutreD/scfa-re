// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/sim/CSimConVarBase.h"

#include <cstdint>
#include <new>

#include "moho/sim/Sim.h"

using namespace moho;

namespace
{
  std::uint32_t gSimConVarIndexCounter = 0u;

} // namespace

/**
 * Returns the process-global sim-convar index counter lane.
 */
std::uint32_t moho::GetSimConVarIndexCounter() noexcept
{
  return gSimConVarIndexCounter;
}

/**
 * Initializes one convar definition lane, assigns a unique global convar index.
 */
CSimConVarBase::CSimConVarBase(
  const bool allowWithoutCheats,
  const char* const name
)
  : CSimConCommand(allowWithoutCheats, name)
  , mIndex(AllocateSimConVarIndex())
{}

/**
 * Resolves this convar's per-Sim instance and forwards command args to the
 * instance handler virtual.
 */
int CSimConVarBase::Run(
  Sim* const sim,
  ParsedCommandArgs* const commandArgs,
  moho::math::Vector3f*,
  CArmyImpl*,
  EntitySetTemplate<Unit>*
)
{
  CSimConVarInstanceBase* const simVar = sim->GetSimVar(this);
  const int result = simVar->HandleConsoleCommand(commandArgs);
#if SCFA_ARCH_64BIT                // sim_FallenTreeSleep
  sim->mTaskStageA.WakeSleepers(); // an entity's motor may read the setting
#endif
  return result;
}

/**
 * Identity helper virtual; returns `this`.
 */
CSimConVarBase* CSimConVarBase::Identity()
{
  return this;
}

/**
 * Allocates one bool sim-convar instance, copies convar name/default value,
 * and returns it as `CSimConVarInstanceBase`.
 */
template <>
CSimConVarInstanceBase* moho::TSimConVar<bool>::CreateInstance()
{
  auto* const instance = new TSimConVarInstance<bool>();
  if (!instance) {
    return nullptr;
  }

  instance->mName = mName;
  instance->mValue = mDefaultValue;
  return instance;
}

/**
 * Initializes one bool convar definition, assigning convar index and default
 * bool payload lane.
 */
template <>
moho::TSimConVar<bool>::TSimConVar(
  const bool allowWithoutCheats,
  const char* const name,
  const bool& defaultValue
)
  : CSimConVarBase(allowWithoutCheats, name)
  , mDefaultValue(defaultValue)
{}

/**
 * Allocates one float sim-convar instance, copies convar name/default value,
 * and returns it as `CSimConVarInstanceBase`.
 */
template <>
CSimConVarInstanceBase* moho::TSimConVar<float>::CreateInstance()
{
  auto* const instance = new TSimConVarInstance<float>();
  if (!instance) {
    return nullptr;
  }

  instance->mName = mName;
  instance->mValue = mDefaultValue;
  return instance;
}

/**
 * Allocates one string sim-convar instance and constructs it in place from this convar's name and a copy of its default
 * value.
 */
template <>
CSimConVarInstanceBase* moho::TSimConVar<fa::string>::CreateInstance()
{
  auto* const raw = ::operator new(sizeof(TSimConVarInstance<fa::string>));
  return ConstructTSimConVarInstanceString(static_cast<TSimConVarInstance<fa::string>*>(raw), mName, mDefaultValue);
}

std::uint32_t CSimConVarBase::AllocateSimConVarIndex() noexcept
{
  return gSimConVarIndexCounter++;
}

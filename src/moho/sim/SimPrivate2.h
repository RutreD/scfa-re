// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Private to moho/sim: helpers the pieces of the former Sim.cpp share.

#include "moho/sim/SimPrivate.h"

namespace
{

  std::uint32_t FloatBits(
    const float value
  )
  {
    return std::bit_cast<std::uint32_t>(value);
  }

  void ReadEntityVelocity(
    Entity* entity,
    moho::math::Vector3f* outVelocity
  )
  {
    if (!entity || !outVelocity) {
      return;
    }

    *outVelocity = entity->GetVelocity();
  }

  void* GetSimVarStorage(
    CSimConVarInstanceBase* instance
  )
  {
    if (!instance) {
      return nullptr;
    }

    return instance->GetValueStorage();
  }

  bool ReadSimConVarBool(
    Sim* sim,
    CSimConVarBase* conVar,
    const bool defaultValue
  )
  {
    auto* instance = sim ? sim->GetSimVar(conVar) : nullptr;
    void* valuePtr = GetSimVarStorage(instance);
    if (!valuePtr) {
      return defaultValue;
    }
    return *static_cast<const uint8_t*>(valuePtr) != 0;
  }

  int ReadSimConVarInt(
    Sim* sim,
    CSimConVarBase* conVar,
    const int defaultValue
  )
  {
    auto* instance = sim ? sim->GetSimVar(conVar) : nullptr;
    void* valuePtr = GetSimVarStorage(instance);
    if (!valuePtr) {
      return defaultValue;
    }
    return *static_cast<const int*>(valuePtr);
  }

  /**
   * `CUnitIterAllArmies`: the unit-family range of `EntityDB::mAllUnits`, every
   * army.
   */
  template <typename Fn>
  void ForEachAllArmyUnit(
    Sim* const sim,
    Fn&& fn
  )
  {
    if (
      const CEntityFlatList* const flat =
        sim != nullptr && sim->mEntityDB != nullptr ? sim->mEntityDB->FlatUnits() : nullptr;
      flat != nullptr
    ) {
      flat->Walk([&fn](Entity* const entity) {
        if (entity != nullptr) {
          fn(static_cast<Unit*>(entity));
        }
        return true;
      });
      return;
    }
    for (CUnitIterAllArmies iter(sim); iter.mItr != iter.mEnd; iter.Next()) {
      if (Unit* const unit = iter.mCur; unit != nullptr) {
        fn(unit);
      }
    }
  }

  void RunQueuedDestroy(
    void* queuedObject
  )
  {
    if (!queuedObject) {
      return;
    }

    Entity* entity = static_cast<Entity*>(queuedObject);
    entity->OnDestroy();
  }
} // namespace

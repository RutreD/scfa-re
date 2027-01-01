// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "headless/SessionLoad.h"

#include <Windows.h>

#include <algorithm>

#include "scfa/core/streams/BinaryReader.h"
#include "lua/LuaObject.h"
#include "moho/misc/LaunchInfoBase.h"
#include "moho/net/CClientManagerImpl.h"
#include "moho/sim/CWldMap.h"
#include "moho/sim/CWldSessionLoaderImpl.h"
#include "moho/sim/RRuleGameRules.h"
#include "moho/sim/STIMap.h"
#include "moho/sim/Sim.h"
#include "moho/sim/SimDriver.h"
#include "moho/sim/WldSessionInfo.h"

// Added in our engine implementation, server mode: see SessionLoad.h.

namespace scfa::headless
{
  std::expected<void, std::string> LoadSessionScenario(
    moho::SWldSessionInfo& sessionInfo,
    moho::SWldGameData& gameData,
    moho::CWldSessionLoaderImpl* const ownLoader,
    const std::atomic<bool>* const stop
  )
  {
    moho::CWldSessionLoaderImpl* const loader = ownLoader != nullptr ? ownLoader : moho::GetWldSessionLoader();
    moho::LaunchInfoBase* const launchInfo = sessionInfo.mLaunchInfo.get();
    if (loader == nullptr || launchInfo == nullptr) {
      return std::unexpected("no session loader or launch info");
    }

    (void)loader->GetScenarioInfo(sessionInfo.mMapName.raw_data_unsafe(), &launchInfo->mGameMods, true);
    while (true) {
      // `WLD_DoLoading` beats the client manager every frame while the map loads.
      if (sessionInfo.mClientManager != nullptr) {
        sessionInfo.mClientManager->DoBeat();
      }
      loader->Update();
      if (loader->IsLoaded()) {
        break;
      }
      if (stop != nullptr && stop->load(std::memory_order_relaxed)) {
        return std::unexpected("stopped while the map loaded");
      }
      if (moho::WLD_MapReaderRefusedSeconds() > moho::kMostMapReaderRefusedSeconds) {
        return std::unexpected("the system gives no thread that loads the map");
      }
      ::Sleep(5);
    }

    (void)loader->LoadGameData(&gameData);
    if (gameData.mGameRules == nullptr || gameData.mWldMap == nullptr || gameData.mState == nullptr) {
      return std::unexpected("map " + std::string(sessionInfo.mMapName.c_str()) + " could not load");
    }
    return {};
  }

  moho::STIMap* CompleteSessionLaunchInfo(
    moho::SWldSessionInfo& sessionInfo,
    moho::RRuleGameRules& rules,
    moho::CWldMap& map,
    LuaPlus::LuaState& sessionState
  )
  {
    moho::LaunchInfoBase* const launchInfo = sessionInfo.mLaunchInfo.get();
    moho::STIMap* const launchMap = new moho::STIMap(map.mTerrainRes->mMap);
    launchInfo->mGameRules = &rules;
    if (launchInfo->mMap != nullptr && launchInfo->mMap != launchMap) {
      delete launchInfo->mMap;
    }
    launchInfo->mMap = launchMap;
    // A loader that skips SessionInit.lua may leave the session without its language (issue #779).
    if (const LuaPlus::LuaObject language = sessionState.GetGlobal("__language"); language.IsString()) {
      launchInfo->mLanguage.assign_owned(language.ToString());
    }
    if (moho::LaunchInfoNew* const newLaunchInfo = launchInfo->GetNew(); newLaunchInfo != nullptr) {
      newLaunchInfo->mProps = map.mProps;
    }
    return launchMap;
  }

  namespace
  {
    [[nodiscard]] std::string ReadSyncBytes(
      moho::SSyncData& packet
    )
    {
      std::string bytes;
      char buffer[4096];
      for (;;) {
        const std::size_t read = packet.mStream->Read(buffer, sizeof(buffer));
        if (read == 0u) {
          break;
        }
        bytes.append(buffer, read);
      }
      (void)packet.mStream->VirtSeek(scfa::Stream::ModeReceive, scfa::Stream::OriginBegin, 0);
      return bytes;
    }
  } // namespace

  bool SyncBytesContain(
    moho::SSyncData& packet,
    const std::string_view text
  )
  {
    return ReadSyncBytes(packet).contains(text);
  }

  bool ReadSyncNaming(
    moho::SSyncData& packet,
    LuaPlus::LuaState* const state,
    const std::initializer_list<std::string_view> names,
    LuaPlus::LuaObject& sync
  )
  {
    if (packet.mStream == nullptr || state == nullptr) {
      return false;
    }
    const std::string bytes = ReadSyncBytes(packet);
    const bool named = std::any_of(names.begin(), names.end(), [&](const std::string_view name) {
      return bytes.contains(name);
    });
    if (!named) {
      return false;
    }
    scfa::BinaryReader syncReader(packet.mStream);
    sync.SCR_FromByteStream(sync, state, &syncReader);
    return !sync.IsNil();
  }

} // namespace scfa::headless

// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later

#include "moho/app/PeerReturn.h"

#include <chrono>
#include <system_error>
#include <utility>

#include "moho/app/LauncherPaths.h"
#include "moho/app/OnlineLauncher.h"
#include "moho/misc/StartupHelpers.h"
#include "online/ReturnPlan.h"
#include "platform/EnvNames.h"
#include "update/Utf8Path.h"

std::filesystem::path moho::PEERRETURN_MatchFile()
{
  // Set by the test rig, whose games all run as one user of one computer.
  if (std::filesystem::path test = PathFromEnv(SCFA_ENV("ONLINE_RUNNING_MATCH")); !test.empty()) {
    return test;
  }
  const char* const name = "running_match.json";
  if (IUserPrefs* const preferences = USER_GetPreferences(); preferences != nullptr) {
    const std::filesystem::path file = DISK_PathFromText(preferences->GetStr2()->c_str());
    if (file.has_parent_path()) {
      return file.parent_path() / name;
    }
  }
  return ONLINE_DataFolder() / name;
}

moho::SReturnState moho::PEERRETURN_State(
  const scfa::online::RunningMatch& match
)
{
  using scfa::online::ReturnStage;
  scfa::online::ReturnFacts facts = ONLINE_ReturnFacts(match);
  std::error_code ignored;
  facts.keyThere = std::filesystem::exists(PathFromUtf8(match.keyFile), ignored);
  facts.now =
    std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
  scfa::online::ReturnAnswer answer = scfa::online::DecideReturn(match, facts);

  SReturnState state;
  switch (answer.stage) {
  case ReturnStage::None:
    state.stage = SReturnState::EStage::None;
    break;
  case ReturnStage::Waiting:
    state.stage = SReturnState::EStage::Waiting;
    break;
  case ReturnStage::Returning:
    state.stage = SReturnState::EStage::Returning;
    break;
  case ReturnStage::Ended:
    state.stage = SReturnState::EStage::Ended;
    break;
  case ReturnStage::Refused:
    state.stage = SReturnState::EStage::Refused;
    break;
  }
  state.why = std::move(answer.why);
  if (state.stage == SReturnState::EStage::Waiting || state.stage == SReturnState::EStage::Returning) {
    state.secondsLeft = scfa::online::SeatSecondsLeft(match, facts.now);
  }
  return state;
}

std::expected<void, std::string> moho::PEERRETURN_Begin(
  const scfa::online::RunningMatch& match
)
{
  const SReturnState now = PEERRETURN_State(match);
  switch (now.stage) {
  case SReturnState::EStage::None:
    return std::unexpected(std::string("This isn't a match of the signed-in player."));
  case SReturnState::EStage::Returning:
    return std::unexpected(std::string("The game is already on its way back to this match."));
  case SReturnState::EStage::Ended:
  case SReturnState::EStage::Refused:
    return std::unexpected(now.why);
  case SReturnState::EStage::Waiting:
    break;
  }
  return ONLINE_BeginReturn(match);
}

void moho::PEERRETURN_GiveUp(
  const scfa::online::RunningMatch& match
)
{
  ONLINE_ForgetReturn(match);
}

bool moho::PEERRETURN_SetupFailed(
  const std::string& why
)
{
  return ONLINE_ReturnFailed(why);
}

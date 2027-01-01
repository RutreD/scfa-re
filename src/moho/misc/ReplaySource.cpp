// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/misc/ReplaySource.h"

#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>

#include "moho/app/LauncherPaths.h"
#include "moho/misc/StartupHelpers.h"
#include "moho/misc/StringUtils.h"
#include "platform/NewFile.h"
#include "scfa/core/containers/String.h"
#include "scfa/core/streams/Stream.h"
#include "scfa/core/utils/Logging.h"

namespace
{
  std::shared_ptr<moho::SMatchRecording> sMatchRecording;

  /**
   * The file is opened once, and the bytes that are checked are the ones in the copy.
   */
  [[nodiscard]] std::expected<void, std::string> CopyMatch(
    const moho::SMatchRecording& match,
    const std::string& folder,
    const std::filesystem::path& target
  )
  {
    try {
      moho::MakeFolder(folder);
    } catch (const std::runtime_error& error) {
      return std::unexpected(error.what());
    }
    const std::filesystem::path file = moho::NativeFolder(match.file);
    std::ifstream from(file, std::ios::binary);
    if (!from) {
      return std::unexpected("it can't be opened");
    }
    std::expected<platform::NewFile, std::error_code> copy = platform::NewFile::In(moho::NativeFolder(folder));
    if (!copy) {
      return std::unexpected(copy.error().message());
    }
    std::ofstream to(copy->Part(), std::ios::binary);
    const bool whole = match.seal.has_value() && moho::REPLAY_CopySealed(from, to, *match.seal);
    to.close();
    if (!whole || to.fail()) {
      return std::unexpected("it isn't this match's any more, or can't be read or written");
    }
    std::error_code apart; // also set when there is no file under that name
    if (std::filesystem::equivalent(file, target, apart) && !apart) {
      return {}; // the match was recorded under that very name
    }
    std::error_code none; // the list of replays goes by when they were played
    const auto played = std::filesystem::last_write_time(file, none);
    if (!none) {
      std::filesystem::last_write_time(copy->Part(), played, none);
    }
    if (const std::error_code refused = copy->Replace(target)) {
      return std::unexpected(refused.message());
    }
    return {};
  }
} // namespace

moho::SMatchRecording::SMatchRecording(
  std::string path,
  const bool byProgram
)
  : file(std::move(path))
  , program(byProgram)
{}

void moho::SMatchRecording::End(
  const std::optional<SReplaySeal>& written
)
{
  seal = written;
  state = written.has_value() ? ERecordingState::Whole : ERecordingState::Failed;
}

std::shared_ptr<moho::SMatchRecording> moho::REPLAY_Recording(
  const std::string& target,
  const bool program
)
{
  if (target.empty()) {
    return nullptr;
  }
  fa::string scheme;
  fa::string authority;
  fa::string path;
  fa::string query;
  fa::string fragment;
  // As the recording is opened (ReplaySessionSetup.cpp): what isn't an address is a file, and so is "C:\...".
  const bool address =
    URI_Split(target.c_str(), &scheme, &authority, &path, &query, &fragment) && !scheme.empty() && scheme.size() != 2u;
  if (address) {
    return std::make_shared<SMatchRecording>(std::string(), program);
  }
  const std::filesystem::path file = NativeFolder(target);
  return std::make_shared<SMatchRecording>(
    file.is_absolute() ? target : PathToUtf8(std::filesystem::absolute(file).lexically_normal()), program
  );
}

moho::CProgramRecording::CProgramRecording(
  const std::string& target,
  std::filesystem::path sealFile
)
  : mRecording(REPLAY_Recording(target, true))
  , mSealFile(std::move(sealFile))
{
  std::error_code none;
  std::filesystem::remove(mSealFile, none); // an earlier match's
}

moho::CProgramRecording::~CProgramRecording()
{
  if (mRecording == nullptr || mRecording->file.empty()) {
    return;
  }
  const std::optional<SReplaySeal> written = REPLAY_ReadSeal(mSealFile);
  if (!written.has_value()) {
    scfa::Logf("The simulating program recorded no match to \"%s\"", mRecording->file.c_str());
  }
  mRecording->End(written);
}

std::unique_ptr<scfa::Stream> moho::REPLAY_WatchRecording(
  std::unique_ptr<scfa::Stream> sink,
  std::shared_ptr<SMatchRecording> recording
)
{
  if (recording == nullptr) {
    return sink;
  }
  std::string where = recording->file.empty() ? "sent to the launcher" : recording->file;
  return REPLAY_SealRecording(
    std::move(sink), std::move(where), [recording = std::move(recording)](const std::optional<SReplaySeal>& seal) {
    recording->End(seal);
  }
  );
}

void moho::REPLAY_SetMatchRecording(
  std::shared_ptr<SMatchRecording> recording
)
{
  sMatchRecording = std::move(recording);
}

void moho::CMatchStart::SetRecording(
  std::shared_ptr<SMatchRecording> recording
)
{
  mRecording = std::move(recording);
}

void moho::CMatchStart::Take()
{
  if (mRecording.has_value()) {
    REPLAY_SetMatchRecording(std::move(*mRecording));
    mRecording.reset();
  }
}

std::expected<void, std::string> moho::REPLAY_SaveMatchRecording(
  const std::string& folder,
  const std::string& name,
  const bool watching
)
{
  if (watching) {
    scfa::Logf("Save Replay: a replay plays, no match");
    return std::unexpected("The replay can be saved once you have left the game.");
  }
  if (sMatchRecording == nullptr) {
    scfa::Logf("Save Replay: the last match wasn't recorded here");
    return std::unexpected("This game has no replay on this computer.");
  }
  if (sMatchRecording->file.empty()) {
    scfa::Logf("Save Replay: the last match's recording went to a launcher's stream");
    return std::unexpected("This game's replay went to its launcher, so it can't be saved here.");
  }
  switch (sMatchRecording->state) {
  case ERecordingState::Written:
    scfa::Logf("Save Replay: \"%s\" is still being written", sMatchRecording->file.c_str());
    return std::unexpected(
      sMatchRecording->program ? "The replay can be saved once you have left the game."
                               : "The replay can be saved once the game has ended."
    );
  case ERecordingState::Failed:
    scfa::Logf("Save Replay: the match isn't whole in \"%s\"", sMatchRecording->file.c_str());
    return std::unexpected("The replay couldn't be copied.");
  case ERecordingState::Whole:
    break;
  }
  const auto saved = CopyMatch(*sMatchRecording, folder, NativeFolder(folder + name));
  if (!saved) {
    scfa::Logf("Save Replay: \"%s\" isn't copied: %s", sMatchRecording->file.c_str(), saved.error().c_str());
    return std::unexpected("The replay couldn't be copied.");
  }
  return {};
}

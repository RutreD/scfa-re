// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/sim/UserLuaPrivate.h"
#include "moho/misc/ReplaySource.h"
#include "platform/NumberText.h"

namespace
{
  [[nodiscard]] fa::string BuildSpecialFilePathDirectory(
    const moho::ESpecialFileType type
  )
  {
    switch (type) {
    case moho::ESpecialFileType::SaveGame:
    case moho::ESpecialFileType::CampaignSave:
      return USER_GetSaveGameDir();
    case moho::ESpecialFileType::Replay:
      return USER_GetReplayDir();
    case moho::ESpecialFileType::Screenshot:
      return USER_GetScreenshotDir();
    }
    return fa::string{};
  }
  [[nodiscard]] fa::string BuildSpecialFilePathExtension(
    const moho::ESpecialFileType type
  )
  {
    switch (type) {
    case moho::ESpecialFileType::SaveGame:
      return USER_GetSaveGameExt();
    case moho::ESpecialFileType::Replay:
      return USER_GetReplayExt();
    case moho::ESpecialFileType::Screenshot:
      return fa::string("bmp");
    case moho::ESpecialFileType::CampaignSave:
      return USER_GetCampaignSaveExt();
    }
    return fa::string{};
  }
  constexpr const char* kCopyCurrentReplayHelpText =
    "CopyCurrentReplay(string profile, string newFilename) - copy the current replay to another file";
  constexpr const char* kGetSpecialFileInfoHelpText = "table GetSpecialFileInfo(string profileName, string basename, "
                                                      "string type) - get information on a profile based "
                                                      "file, nil if unable to find";
  constexpr const char* kGetSpecialFilePathHelpText =
    "string GetSpecialFilePath(string profilename, string filename, string type) - Given the base name of a special "
    "file, retuns the complete path";
  constexpr const char* kGetSpecialFilesHelpText =
    "table GetSpecialFiles(string type)- returns a table of strings which are the names of files in special locations "
    "(currently SaveFile, Replay)";
  constexpr const char* kGetSpecialFolderHelpText = "string GetSpecialFolder(string type)";
  constexpr const char* kRemoveProfileDirectoriesHelpText =
    "RemoveProfileDirectories(string profile) - Removes the profile directory and all special files";
  constexpr const char* kRemoveSpecialFileHelpText =
    "RemoveSpecialFile(string profilename, string basename, string type) - remove a profile based file from the disc";
  [[noreturn]] void ThrowInvalidSpecialFileType(
    const char* const lexical
  )
  {
    throw std::runtime_error(
      scfa::STR_Printf("Unsupported special file type %s", lexical != nullptr ? lexical : "").to_std()
    );
  }
  [[nodiscard]] bool TryParseSpecialFileType(
    const char* const lexical,
    moho::ESpecialFileType& outType
  ) noexcept
  {
    if (lexical == nullptr) {
      return false;
    }

    const std::string_view text(lexical);
    if (text == "SaveGame" || text == "SFT_SaveGame") {
      outType = moho::ESpecialFileType::SaveGame;
      return true;
    }
    if (text == "Replay" || text == "SFT_Replay") {
      outType = moho::ESpecialFileType::Replay;
      return true;
    }
    if (text == "Screenshot" || text == "SFT_Screenshot") {
      outType = moho::ESpecialFileType::Screenshot;
      return true;
    }
    if (text == "CampaignSave" || text == "SFT_CampaignSave") {
      outType = moho::ESpecialFileType::CampaignSave;
      return true;
    }

    char* end = nullptr;
    const int numericValue = platform::ReadInt(lexical, &end);
    if (end != lexical && end != nullptr && *end == '\0' && numericValue >= 0 && numericValue <= 3) {
      outType = static_cast<moho::ESpecialFileType>(numericValue);
      return true;
    }

    return false;
  }

  /**
   * What GetSpecialFileInfo tells about a file: IsFolder, ReadOnly, SizeBytes, TimeStamp and WriteTime.
   */
  [[nodiscard]] LuaPlus::LuaObject FileRecord(
    LuaPlus::LuaState* const state,
    const std::uint32_t attributes,
    const std::uint32_t size,
    const std::uint64_t written
  )
  {
    LuaPlus::LuaObject record(state);
    record.AssignNewTable(state, 0, 0u);
    record.SetBoolean("IsFolder", (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0u);
    record.SetBoolean("ReadOnly", (attributes & FILE_ATTRIBUTE_READONLY) != 0u);
    record.SetInteger("SizeBytes", static_cast<std::int32_t>(size));
    const fa::string stampText = scfa::STR_Printf("%016llx", static_cast<unsigned long long>(written));
    record.SetString("TimeStamp", stampText.c_str());

    const FILETIME writeFileTime{static_cast<DWORD>(written), static_cast<DWORD>(written >> 32)};
    FILETIME localWriteFileTime{};
    SYSTEMTIME localWriteTime{};
    (void)::FileTimeToLocalFileTime(&writeFileTime, &localWriteFileTime);
    (void)::FileTimeToSystemTime(&localWriteFileTime, &localWriteTime);

    LuaPlus::LuaObject writeTimeTable(state);
    writeTimeTable.AssignNewTable(state, 0, 0u);
    writeTimeTable.SetInteger("year", static_cast<std::int32_t>(localWriteTime.wYear));
    writeTimeTable.SetInteger("month", static_cast<std::int32_t>(localWriteTime.wMonth));
    writeTimeTable.SetInteger("mday", static_cast<std::int32_t>(localWriteTime.wDay));
    writeTimeTable.SetInteger("wday", static_cast<std::int32_t>(localWriteTime.wDayOfWeek));
    writeTimeTable.SetInteger("hour", static_cast<std::int32_t>(localWriteTime.wHour));
    writeTimeTable.SetInteger("minute", static_cast<std::int32_t>(localWriteTime.wMinute));
    writeTimeTable.SetInteger("second", static_cast<std::int32_t>(localWriteTime.wSecond));
    record.SetObject("WriteTime", writeTimeTable);
    return record;
  }
} // namespace

/**
 * Unwraps Lua callback context and dispatches to `cfunc_GetSpecialFilesL`.
 */
int moho::cfunc_GetSpecialFiles(
  lua_State* const luaContext
)
{
  return cfunc_GetSpecialFilesL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the global Lua binder definition for `GetSpecialFiles`.
 */
moho::CScrLuaInitForm* moho::func_GetSpecialFiles_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "GetSpecialFiles",
    &moho::cfunc_GetSpecialFiles,
    nullptr,
    "<global>",
    kGetSpecialFilesHelpText
  );
  return &binder;
}

/**
 * Resolves one special-file type and returns a Lua table containing grouped
 * profile file basenames plus directory/extension metadata.
 * Added in our engine implementation: `info` holds each file's record (GetSpecialFileInfo) at its name's place.
 */
int moho::cfunc_GetSpecialFilesL(
  LuaPlus::LuaState* const state
)
{
  if (!state || !state->m_state) {
    return 0;
  }

  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 1, kGetSpecialFilesHelpText);

  const LuaPlus::LuaStackObject typeArg(state, 1);
  const char* const specialFileTypeLexical = lua_tostring(rawState, 1);
  if (specialFileTypeLexical == nullptr) {
    typeArg.TypeError("string");
  }

  moho::ESpecialFileType specialFileType = moho::ESpecialFileType::SaveGame;
  if (!TryParseSpecialFileType(specialFileTypeLexical, specialFileType)) {
    ThrowInvalidSpecialFileType(specialFileTypeLexical);
  }

  std::string directory{};
  std::string extension{};
  fa::map<fa::string, fa::vector<SSpecialFile>> filesByProfile{};
  USER_GetSpecialFiles(specialFileType, directory, extension, filesByProfile);

  LuaPlus::LuaObject filesTable(state);
  filesTable.AssignNewTable(state, 0, 0);
  LuaPlus::LuaObject infoTable(state);
  infoTable.AssignNewTable(state, 0, 0);

  for (const auto& [profileName, profileFiles] : filesByProfile) {
    LuaPlus::LuaObject profileTable(state);
    profileTable.AssignNewTable(state, 0, 0);
    LuaPlus::LuaObject profileInfo(state);
    profileInfo.AssignNewTable(state, 0, 0);

    std::int32_t fileIndex = 1;
    for (const SSpecialFile& file : profileFiles) {
      const fa::string baseFileName = FILE_Base(file.name.c_str(), true);
      profileTable.SetString(fileIndex, baseFileName.c_str());
      profileInfo.SetObject(fileIndex, FileRecord(state, file.attributes, file.size, file.written));
      ++fileIndex;
    }

    filesTable.SetObject(profileName.c_str(), profileTable);
    infoTable.SetObject(profileName.c_str(), profileInfo);
  }

  LuaPlus::LuaObject result(state);
  result.AssignNewTable(state, 0, 0);
  result.SetObject("files", filesTable);
  result.SetObject("info", infoTable);
  result.SetString("directory", directory.c_str());
  result.SetString("extension", extension.c_str());
  result.PushStack(state);
  return 1;
}

/**
 * Unwraps Lua callback context and dispatches to `cfunc_GetSpecialFilePathL`.
 */
int moho::cfunc_GetSpecialFilePath(
  lua_State* const luaContext
)
{
  return cfunc_GetSpecialFilePathL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the global Lua binder definition for `GetSpecialFilePath`.
 */
moho::CScrLuaInitForm* moho::func_GetSpecialFilePath_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "GetSpecialFilePath",
    &moho::cfunc_GetSpecialFilePath,
    nullptr,
    "<global>",
    kGetSpecialFilePathHelpText
  );
  return &binder;
}

/**
 * Resolves `(profile, filename, specialType)` and pushes one absolute
 * user-special-file path (`directory\\profile\\filename.extension`).
 */
int moho::cfunc_GetSpecialFilePathL(
  LuaPlus::LuaState* const state
)
{
  if (!state || !state->m_state) {
    return 0;
  }

  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 3, kGetSpecialFilePathHelpText);

  const LuaPlus::LuaStackObject profileArg(state, 1);
  const char* const profileName = lua_tostring(rawState, 1);
  if (profileName == nullptr) {
    profileArg.TypeError("string");
  }

  const LuaPlus::LuaStackObject fileNameArg(state, 2);
  const char* const fileName = lua_tostring(rawState, 2);
  if (fileName == nullptr) {
    fileNameArg.TypeError("string");
  }

  const LuaPlus::LuaStackObject typeArg(state, 3);
  const char* const specialFileTypeLexical = lua_tostring(rawState, 3);
  if (specialFileTypeLexical == nullptr) {
    typeArg.TypeError("string");
  }

  moho::ESpecialFileType specialFileType = moho::ESpecialFileType::SaveGame;
  if (!TryParseSpecialFileType(specialFileTypeLexical, specialFileType)) {
    ThrowInvalidSpecialFileType(specialFileTypeLexical);
  }

  const fa::string directory = BuildSpecialFilePathDirectory(specialFileType);
  const fa::string extension = BuildSpecialFilePathExtension(specialFileType);
  const fa::string fullPath = directory + "\\" + profileName + "\\" + fileName + "." + extension;

  lua_pushstring(rawState, fullPath.c_str());
  (void)lua_gettop(rawState);
  return 1;
}

/**
 * Unwraps Lua callback context and dispatches to `cfunc_GetSpecialFolderL`.
 */
int moho::cfunc_GetSpecialFolder(
  lua_State* const luaContext
)
{
  return cfunc_GetSpecialFolderL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the global Lua binder definition for `GetSpecialFolder`.
 */
moho::CScrLuaInitForm* moho::func_GetSpecialFolder_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "GetSpecialFolder",
    &moho::cfunc_GetSpecialFolder,
    nullptr,
    "<global>",
    kGetSpecialFolderHelpText
  );
  return &binder;
}

/**
 * Resolves one special-file type and pushes the matching root folder path.
 */
int moho::cfunc_GetSpecialFolderL(
  LuaPlus::LuaState* const state
)
{
  if (!state || !state->m_state) {
    return 0;
  }

  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 1, kGetSpecialFolderHelpText);

  const LuaPlus::LuaStackObject typeArg(state, 1);
  const char* const specialFileTypeLexical = lua_tostring(rawState, 1);
  if (specialFileTypeLexical == nullptr) {
    typeArg.TypeError("string");
  }

  moho::ESpecialFileType specialFileType = moho::ESpecialFileType::SaveGame;
  if (!TryParseSpecialFileType(specialFileTypeLexical, specialFileType)) {
    ThrowInvalidSpecialFileType(specialFileTypeLexical);
  }

  const fa::string directory = BuildSpecialFilePathDirectory(specialFileType);
  lua_pushstring(rawState, directory.c_str());
  (void)lua_gettop(rawState);
  return 1;
}

/**
 * Unwraps Lua callback context and dispatches to `cfunc_RemoveSpecialFileL`.
 */
int moho::cfunc_RemoveSpecialFile(
  lua_State* const luaContext
)
{
  return cfunc_RemoveSpecialFileL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the global Lua binder definition for `RemoveSpecialFile`.
 */
moho::CScrLuaInitForm* moho::func_RemoveSpecialFile_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "RemoveSpecialFile",
    &moho::cfunc_RemoveSpecialFile,
    nullptr,
    "<global>",
    kRemoveSpecialFileHelpText
  );
  return &binder;
}

/**
 * Builds one profile-scoped special-file path and recycles it from disk.
 */
int moho::cfunc_RemoveSpecialFileL(
  LuaPlus::LuaState* const state
)
{
  if (!state || !state->m_state) {
    return 0;
  }

  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 3, kRemoveSpecialFileHelpText);

  const LuaPlus::LuaStackObject typeArg(state, 3);
  const char* const specialFileTypeLexical = lua_tostring(rawState, 3);
  if (specialFileTypeLexical == nullptr) {
    typeArg.TypeError("string");
  }

  moho::ESpecialFileType specialFileType = moho::ESpecialFileType::SaveGame;
  if (!TryParseSpecialFileType(specialFileTypeLexical, specialFileType)) {
    ThrowInvalidSpecialFileType(specialFileTypeLexical);
  }

  fa::string directory;
  fa::string extension;
  switch (specialFileType) {
  case moho::ESpecialFileType::SaveGame:
    directory = USER_GetSaveGameDir();
    extension = USER_GetSaveGameExt();
    break;
  case moho::ESpecialFileType::Replay:
    directory = USER_GetReplayDir();
    extension = USER_GetReplayExt();
    break;
  case moho::ESpecialFileType::CampaignSave:
    directory = USER_GetSaveGameDir();
    extension = USER_GetCampaignSaveExt();
    break;
  case moho::ESpecialFileType::Screenshot:
  default:
    ThrowInvalidSpecialFileType(specialFileTypeLexical);
  }

  const LuaPlus::LuaStackObject profileArg(state, 1);
  const char* const profileName = lua_tostring(rawState, 1);
  if (profileName == nullptr) {
    profileArg.TypeError("string");
  }

  const LuaPlus::LuaStackObject baseNameArg(state, 2);
  const char* const baseName = lua_tostring(rawState, 2);
  if (baseName == nullptr) {
    baseNameArg.TypeError("string");
  }

  const fa::string fullPath = directory + profileName + "\\" + baseName + "." + extension;
  DISK_Recycle(fullPath.c_str());
  return 0;
}

/**
 * Unwraps Lua callback context and dispatches to `cfunc_GetSpecialFileInfoL`.
 */
int moho::cfunc_GetSpecialFileInfo(
  lua_State* const luaContext
)
{
  return cfunc_GetSpecialFileInfoL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the global Lua binder definition for `GetSpecialFileInfo`.
 */
moho::CScrLuaInitForm* moho::func_GetSpecialFileInfo_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "GetSpecialFileInfo",
    &moho::cfunc_GetSpecialFileInfo,
    nullptr,
    "<global>",
    kGetSpecialFileInfoHelpText
  );
  return &binder;
}

/**
 * Returns metadata table for one profile-scoped special file, or `nil` when
 * the file does not exist.
 */
int moho::cfunc_GetSpecialFileInfoL(
  LuaPlus::LuaState* const state
)
{
  if (!state || !state->m_state) {
    return 0;
  }

  lua_State* const rawState = state->m_state;
  moho::SCR_ExpectExactArgs(state, 3, kGetSpecialFileInfoHelpText);

  const LuaPlus::LuaStackObject typeArg(state, 3);
  const char* const specialFileTypeLexical = lua_tostring(rawState, 3);
  if (specialFileTypeLexical == nullptr) {
    typeArg.TypeError("string");
  }

  moho::ESpecialFileType specialFileType = moho::ESpecialFileType::SaveGame;
  if (!TryParseSpecialFileType(specialFileTypeLexical, specialFileType)) {
    ThrowInvalidSpecialFileType(specialFileTypeLexical);
  }

  fa::string directory;
  fa::string extension;
  switch (specialFileType) {
  case moho::ESpecialFileType::SaveGame:
    directory = USER_GetSaveGameDir();
    extension = USER_GetSaveGameExt();
    break;
  case moho::ESpecialFileType::Replay:
    directory = USER_GetReplayDir();
    extension = USER_GetReplayExt();
    break;
  case moho::ESpecialFileType::CampaignSave:
    directory = USER_GetSaveGameDir();
    extension = USER_GetCampaignSaveExt();
    break;
  case moho::ESpecialFileType::Screenshot:
  default:
    ThrowInvalidSpecialFileType(specialFileTypeLexical);
  }

  const LuaPlus::LuaStackObject profileArg(state, 1);
  const char* const profileName = lua_tostring(rawState, 1);
  if (profileName == nullptr) {
    profileArg.TypeError("string");
  }

  const LuaPlus::LuaStackObject baseNameArg(state, 2);
  const char* const baseName = lua_tostring(rawState, 2);
  if (baseName == nullptr) {
    baseNameArg.TypeError("string");
  }

  const fa::string fullPath = directory + profileName + "\\" + baseName + "." + extension;
  const std::wstring widePath = scfa::STR_Utf8ToWide(fullPath.c_str());

  WIN32_FILE_ATTRIBUTE_DATA attributeData{};
  if (::GetFileAttributesExW(widePath.c_str(), GetFileExInfoStandard, &attributeData) == FALSE) {
    lua_pushnil(rawState);
    (void)lua_gettop(rawState);
    return 1;
  }

  const std::uint64_t written =
    (std::uint64_t{attributeData.ftLastWriteTime.dwHighDateTime} << 32) | attributeData.ftLastWriteTime.dwLowDateTime;
  FileRecord(state, attributeData.dwFileAttributes, attributeData.nFileSizeLow, written).PushStack(state);
  return 1;
}

/**
 * Unwraps Lua callback context and dispatches to
 * `cfunc_RemoveProfileDirectoriesL`.
 */
int moho::cfunc_RemoveProfileDirectories(
  lua_State* const luaContext
)
{
  return cfunc_RemoveProfileDirectoriesL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the global Lua binder definition for `RemoveProfileDirectories`.
 */
moho::CScrLuaInitForm* moho::func_RemoveProfileDirectories_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "RemoveProfileDirectories",
    &moho::cfunc_RemoveProfileDirectories,
    nullptr,
    "<global>",
    kRemoveProfileDirectoriesHelpText
  );
  return &binder;
}

/**
 * Recycles replay/save profile-scoped directories and companion lanes for one
 * profile string.
 */
int moho::cfunc_RemoveProfileDirectoriesL(
  LuaPlus::LuaState* const state
)
{
  if (!state || !state->m_state) {
    return 0;
  }

  moho::SCR_ExpectExactArgs(state, 1, kRemoveProfileDirectoriesHelpText);

  const LuaPlus::LuaStackObject profileArg(state, 1);
  const char* const profileName = lua_tostring(state->m_state, 1);
  if (profileName == nullptr) {
    profileArg.TypeError("string");
  }

  // Binary lane calls replay/save directory helpers twice each before recycling.
  const fa::string replayProfilePathA = USER_GetReplayDir() + profileName;
  const fa::string saveProfilePathA = USER_GetSaveGameDir() + profileName;
  const fa::string replayProfilePathB = USER_GetReplayDir() + profileName;
  const fa::string saveProfilePathB = USER_GetSaveGameDir() + profileName;

  DISK_Recycle(replayProfilePathA.c_str());
  DISK_Recycle(saveProfilePathA.c_str());
  DISK_Recycle(replayProfilePathB.c_str());
  DISK_Recycle(saveProfilePathB.c_str());
  return 0;
}

/**
 * Unwraps Lua callback context and dispatches to `cfunc_CopyCurrentReplayL`.
 */
int moho::cfunc_CopyCurrentReplay(
  lua_State* const luaContext
)
{
  return cfunc_CopyCurrentReplayL(moho::SCR_ResolveBindingState(luaContext));
}

/**
 * Publishes the global Lua binder definition for `CopyCurrentReplay`.
 */
moho::CScrLuaInitForm* moho::func_CopyCurrentReplay_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "CopyCurrentReplay",
    &moho::cfunc_CopyCurrentReplay,
    nullptr,
    "<global>",
    kCopyCurrentReplayHelpText
  );
  return &binder;
}

/**
 * Copies the replay of the match that played last to a new name in that profile. Added in our engine implementation
 * (issue #1473): from where it was written, and returns true, or false and a sentence that says why not.
 */
int moho::cfunc_CopyCurrentReplayL(
  LuaPlus::LuaState* const state
)
{
  if (!state || !state->m_state) {
    return 0;
  }

  moho::SCR_ExpectExactArgs(state, 2, kCopyCurrentReplayHelpText);

  const LuaPlus::LuaStackObject profileArg(state, 1);
  const char* const profileName = lua_tostring(state->m_state, 1);
  if (profileName == nullptr) {
    profileArg.TypeError("string");
  }

  const LuaPlus::LuaStackObject filenameArg(state, 2);
  const char* const newFilename = lua_tostring(state->m_state, 2);
  if (newFilename == nullptr) {
    filenameArg.TypeError("string");
  }

  const fa::string replayDirectory = USER_GetReplayDir();
  const fa::string replayExtension = USER_GetReplayExt();
  const fa::string profileDirectory = replayDirectory + profileName + "\\";
  const fa::string fileName = fa::string(newFilename) + "." + replayExtension;
  const CWldSession* const session = WLD_GetActiveSession();
  const bool watching = session != nullptr && session->IsReplay;
  const auto saved = REPLAY_SaveMatchRecording(profileDirectory.c_str(), fileName.c_str(), watching);
  lua_pushboolean(state->m_state, saved ? 1 : 0);
  if (saved) {
    return 1;
  }
  lua_pushlstring(state->m_state, saved.error().data(), saved.error().size());
  return 2;
}

// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Part of LuaObject.cpp, included there: the io library (liolib).

/**
 * Added in our engine implementation (issue #255): a path a script hands io.open, io.lines,
 * io.input, io.output, os.remove, os.rename, loadfile, dofile or require (luaL_loadfile), as the C
 * library takes it. On POSIX that is platform::posix::NativePath's form, '/' for '\' and each
 * folder as spelled on disk, as Windows would find it: scripts join the engine's folders
 * (SHGetFolderPath ends with '\') with their own names. Windows reads the path as UTF-8, as the engine gives scripts
 * their paths (issue #833), and text that isn't UTF-8 in the code page.
 */
class LuaIoPath
{
public:
  explicit LuaIoPath(
    const char* const path
  )
#if SCFA_PLATFORM_POSIX // system/files-and-paths#text-of-a-path
    : mPath(platform::posix::NativePath(path))
#else
    : mPath(scfa::STR_PathTextToWide(path))
#endif
  {}

#if SCFA_PLATFORM_POSIX // system/files-and-paths#text-of-a-path
  [[nodiscard]] const char* c_str() const noexcept
  {
    return mPath.c_str();
  }
#else
  [[nodiscard]] const wchar_t* w_str() const noexcept
  {
    return mPath.c_str();
  }
#endif

  /**
   * The C library's fopen of this path.
   */
  [[nodiscard]] std::FILE* Open(
    const char* const mode
  ) const
  {
#if SCFA_PLATFORM_POSIX // system/files-and-paths#text-of-a-path
    return std::fopen(mPath.c_str(), mode);
#else
    const std::wstring wideMode(mode, mode + std::strlen(mode));
    return ::_wfopen(mPath.c_str(), wideMode.c_str());
#endif
  }

private:
#if SCFA_PLATFORM_POSIX // system/files-and-paths#text-of-a-path
  std::string mPath;
#else
  std::wstring mPath;
#endif
};

/**
 * Flushes one reflected wrapped FILE handle, raising Lua closed-file error for null stream lane and returning standard
 * io-library `(true)` or `(nil, strerror(errno), errno-number)` result tuples.
 */
int LuaFileFlush(
  lua_State* const state
)
{
  scfa::RRef reference{};
  GetRRefFromUserdata(&reference, state, 1);
  WrapFile* const wrapFile = TryUpcastWrapFile(&reference);

  if (wrapFile->stream == nullptr) {
    luaL_error(state, "attempt to use a closed file");
  }

  if (std::fflush(wrapFile->stream) == 0) {
    lua_pushboolean(state, 1);
    return 1;
  }

  lua_pushnil(state);
  const int errorCode = *_errno();
  lua_pushfstring(state, "%s", std::strerror(errorCode));
  lua_pushnumber(state, static_cast<lua_Number>(errorCode));
  return 3;
}

/**
 * Expands one wildcard expression through CRT find-first/find-next and returns one Lua table of 1-based filename
 * entries.
 */
int LuaIoDir(
  lua_State* const state
)
{
  const char* const wildcard = lua_tostring(state, 1);
  lua_newtable(state);

  std::vector<std::string> names{};
#if SCFA_PLATFORM_WINDOWS // system/files-and-paths#text-of-a-path
  // The names as UTF-8, as io.open reads them (issue #833).
  _wfinddata64_t findData{};
  const intptr_t findHandle = ::_wfindfirst64(scfa::STR_PathTextToWide(wildcard).c_str(), &findData);
  if (findHandle != -1) {
    do {
      names.emplace_back(scfa::STR_WideToUtf8(findData.name).c_str());
    } while (::_wfindnext64(findHandle, &findData) == 0);
    (void)::_findclose(findHandle);
  }
#else
  __finddata64_t findData{};
  const intptr_t findHandle = ::_findfirst64(wildcard, &findData);
  if (findHandle != -1) {
    do {
      names.emplace_back(findData.name);
    } while (::_findnext64(findHandle, &findData) == 0);
    (void)::_findclose(findHandle);
  }
#endif
  // Added in our engine implementation (dedicated-server plan WPR.22): res_EnumOrderFuzz
  // shuffles them first.
  moho::DISK_FuzzEnumerationOrder(names.begin(), names.end(), [](const std::string& name) {
    return name.c_str();
  });
  std::sort(names.begin(), names.end(), [](const std::string& lhs, const std::string& rhs) {
    return scfa::STR_FileNameOrderLess(lhs.c_str(), rhs.c_str());
  });

  int index = 1;
  for (const std::string& name : names) {
    lua_pushnumber(state, static_cast<lua_Number>(index));
    lua_pushstring(state, name.c_str());
    lua_settable(state, -3);
    ++index;
  }

  return 1;
}

bool ReadLine(std::FILE* const stream, lua_State* const state);
scfa::RRef* BuildWrapFileRef(scfa::RRef* const out, WrapFile* const wrapFile);

/**
 * Reads one floating-point value from `FILE*` and pushes it as Lua number;
 * returns zero on scan failure.
 */
int ReadNumberFromFile(
  std::FILE* const stream,
  lua_State* const state
)
{
  double value = 0.0;
  if (std::fscanf(stream, "%lf", &value) != 1) {
    return 0;
  }

  lua_pushnumber(state, platform::NanFromPc(static_cast<lua_Number>(value)));
  return 1;
}

/**
 * Reads up to `count` bytes from `FILE*` into one Lua buffer string and
 * returns success when full count was read or at least one byte was pushed.
 */
bool ReadCharsFromFile(
  std::size_t count,
  std::FILE* const stream,
  lua_State* const state
)
{
  luaL_Buffer buffer{};
  luaL_buffinit(state, &buffer);

  std::size_t chunkSize = kLuaIoReadChunkSize;
  std::size_t readCount = 0u;
  do {
    char* const writeBuffer = luaL_prepbuffer(&buffer);
    if (chunkSize > count) {
      chunkSize = count;
    }

    readCount = std::fread(writeBuffer, 1u, chunkSize, stream);
    buffer.p += readCount;
    count -= readCount;
  } while (count != 0u && readCount == chunkSize);

  luaL_pushresult(&buffer);
  return count == 0u || lua_strlen(state, -1) > 0u;
}

/**
 * Implements Lua IO read options (`number`, `*l`, `*n`, `*a`) over one
 * wrapped `FILE*`, preserving nil-on-failure stack/result semantics.
 */
int LuaReadFromFile(
  std::FILE* const stream,
  lua_State* const state,
  const int firstArgumentIndex
)
{
  int argumentIndex = firstArgumentIndex;
  int readSucceeded = 1;
  int remainingOptions = lua_gettop(state) - 1;

  if (remainingOptions == 0) {
    readSucceeded = ReadLine(stream, state) ? 1 : 0;
    argumentIndex = firstArgumentIndex + 1;
  } else {
    luaL_checkstack(state, remainingOptions + 20, "too many arguments");
    while (remainingOptions > 0) {
      --remainingOptions;
      if (readSucceeded == 0) {
        break;
      }

      if (lua_type(state, argumentIndex) == LUA_TNUMBER) {
        const int requestedCount = static_cast<int>(lua_tonumber(state, argumentIndex));
        if (requestedCount != 0) {
          readSucceeded =
            ReadCharsFromFile(static_cast<std::size_t>(static_cast<unsigned int>(requestedCount)), stream, state) ? 1
                                                                                                                  : 0;
        } else {
          const int nextChar = std::getc(stream);
          std::ungetc(nextChar, stream);
          lua_pushlstring(state, nullptr, 0u);
          readSucceeded = nextChar != EOF ? 1 : 0;
        }
      } else if (lua_type(state, argumentIndex) == LUA_TSTRING) {
        const char* const option = lua_tostring(state, argumentIndex);
        if (option == nullptr || option[0] != '*') {
          luaL_argerror(state, argumentIndex, "invalid option");
        }

        switch (option[1]) {
        case 'a':
          (void)ReadCharsFromFile(static_cast<std::size_t>(std::numeric_limits<unsigned int>::max()), stream, state);
          readSucceeded = 1;
          break;
        case 'l':
          readSucceeded = ReadLine(stream, state) ? 1 : 0;
          break;
        case 'n':
          readSucceeded = ReadNumberFromFile(stream, state);
          break;
        case 'w':
          luaL_error(state, "obsolete option `*w' to 'read'");
          break;
        default:
          luaL_argerror(state, argumentIndex, "invalid format");
          break;
        }
      }

      ++argumentIndex;
    }
  }

  if (readSucceeded == 0) {
    lua_settop(state, -2);
    lua_pushnil(state);
  }

  return argumentIndex - firstArgumentIndex;
}

/**
 * Reads one text line from a wrapped `FILE*`, strips the trailing newline
 * when present, pushes the line as Lua string, and returns non-empty status.
 */
bool ReadLine(
  std::FILE* const stream,
  lua_State* const state
)
{
  std::string line{};
  char chunk[512]{};

  while (std::fgets(chunk, static_cast<int>(sizeof(chunk)), stream) != nullptr) {
    const size_t chunkLength = std::strlen(chunk);
    if (chunkLength == 0) {
      continue;
    }

    if (chunk[chunkLength - 1] == '\n') {
      line.append(chunk, chunkLength - 1);
      lua_pushlstring(state, line.c_str(), line.size());
      return true;
    }

    line.append(chunk, chunkLength);
  }

  lua_pushlstring(state, line.c_str(), line.size());
  return !line.empty();
}

/**
 * Reads one line from the wrapped file upvalue, optionally auto-closes on EOF depending on the boolean close-flag
 * upvalue, and returns Lua iterator success status (`1` for value pushed, `0` for EOF).
 */
int LuaIoReadline(
  lua_State* const state
)
{
  scfa::RRef reference{};
  GetRRefFromUserdata(&reference, state, kLuaIoReadlineFileUpvalueIndex);
  WrapFile* const wrapFile = TryUpcastWrapFile(&reference);

  if (wrapFile->stream == nullptr) {
    luaL_error(state, "attempt to use a closed file");
  }

  std::FILE* const stream = wrapFile->stream;
  if (stream == nullptr) {
    luaL_error(state, "file is already closed");
  }

  if (ReadLine(stream, state)) {
    return 1;
  }

  if (lua_toboolean(state, kLuaIoReadlineCloseOnEofUpvalueIndex) != 0) {
    lua_settop(state, 0);
    lua_pushvalue(state, kLuaIoReadlineFileUpvalueIndex);
    (void)AuxClose(state);
  }

  return 0;
}

/**
 * Creates one line-iterator closure for a wrapped file handle with
 * upvalues `{FILE* metatable, file userdata, closeOnEof=false}`.
 */
int LuaAuxLines(
  lua_State* const state
)
{
  scfa::RRef reference{};
  GetRRefFromUserdata(&reference, state, 1);
  WrapFile* const wrapFile = TryUpcastWrapFile(&reference);
  if (wrapFile->stream == nullptr) {
    luaL_error(state, "attempt to use a closed file");
  }

  lua_pushlstring(state, "FILE*", 5u);
  lua_rawget(state, LUA_REGISTRYINDEX);
  lua_pushvalue(state, 1);
  lua_pushboolean(state, 0);
  lua_pushcclosure(state, LuaIoReadline, 3);
  return 1;
}

/**
 * Allocates one WrapFile userdata lane, binds `FILE*` metatable, and sets
 * the close-enabled byte according to caller intent.
 */
WrapFile* NewFileUserdata(
  lua_State* const state,
  const bool closeEnabled
)
{
  scfa::RRef reference{};
  lua_newuserdata_ref(&reference, state, CachedType<WrapFile>(gWrapFileType));
  WrapFile* const wrapFile = TryUpcastWrapFile(&reference);

  luaL_getmetatable(state, "FILE*");
  lua_setmetatable(state, -2);
  wrapFile->closeEnabled = closeEnabled ? 1u : 0u;
  return wrapFile;
}

/**
 * Destroys one heap-allocated WrapFile storage lane, conditionally closing
 * the stream when close-enabled, then frees the payload block.
 */
void DestroyWrapFileStorage(
  void* const storage
)
{
  auto* const wrapFile = static_cast<WrapFile*>(storage);
  if (wrapFile == nullptr) {
    return;
  }

  if (wrapFile->stream != nullptr && wrapFile->closeEnabled != 0u) {
    std::fclose(wrapFile->stream);
  }

  wrapFile->stream = nullptr;
  ::operator delete(wrapFile);
}

/**
 * Performs WrapFile close-on-destruct semantics in-place and clears the
 * stream lane.
 */
void FinalizeWrapFileStorage(
  void* const storage
)
{
  auto* const wrapFile = static_cast<WrapFile*>(storage);
  if (wrapFile->stream != nullptr && wrapFile->closeEnabled != 0u) {
    (void)std::fclose(wrapFile->stream);
  }

  wrapFile->stream = nullptr;
}

/**
 * Allocates one heap WrapFile storage payload and returns it as reflected
 * `scfa::RRef` with close-enabled default state.
 */
scfa::RRef NewWrapFileStorageRef()
{
  auto* const wrapFile = static_cast<WrapFile*>(::operator new(sizeof(WrapFile)));
  wrapFile->stream = nullptr;
  wrapFile->closeEnabled = 1u;

  // Returned by value, as `RType::new_ref_func_t` declares it: each ABI then passes the
  // result as its callers expect (MSVC through a hidden pointer, System V x64 in
  // registers); a `RRef*(RRef*)` body cast to that type only matches the first.
  scfa::RRef out{};
  (void)BuildWrapFileRef(&out, wrapFile);
  return out;
}

/**
 * Initializes caller-owned WrapFile storage and returns the reflected
 * `scfa::RRef` view of that payload.
 */
scfa::RRef ConstructWrapFileStorageRef(
  void* const storage
)
{
  auto* const wrapFile = static_cast<WrapFile*>(storage);
  if (wrapFile != nullptr) {
    wrapFile->stream = nullptr;
    wrapFile->closeEnabled = 1u;
  }

  // By value, as `RType::ctor_ref_func_t` declares it (see NewWrapFileStorageRef).
  scfa::RRef out{};
  (void)BuildWrapFileRef(&out, wrapFile);
  return out;
}

/**
 * Constructs the WrapFile runtime type descriptor and preregisters it with
 * reflection registry using `typeid(WrapFile)`.
 */
WrapFileTypeInfo::WrapFileTypeInfo()
{
  scfa::PreRegisterRType(typeid(WrapFile), this);
}

const char* WrapFileTypeInfo::GetName() const
{
  return "WrapFile";
}

/**
 * Initializes WrapFile reflection size/callback lanes and finalizes the
 * descriptor.
 */
void WrapFileTypeInfo::Init()
{
  size_ = sizeof(WrapFile);
  scfa::RType::Init();
  newRefFunc_ = &NewWrapFileStorageRef;
  ctorRefFunc_ = &ConstructWrapFileStorageRef;
  deleteFunc_ = &DestroyWrapFileStorage;
  dtrFunc_ = &FinalizeWrapFileStorage;
  Finish();
}

/**
 * Constructs the TObject runtime type descriptor and preregisters it with
 * reflection registry using `typeid(LuaPlus::TObject)`.
 */
TObjectTypeInfo::TObjectTypeInfo()
{
  scfa::PreRegisterRType(typeid(LuaPlus::TObject), this);
}

const char* TObjectTypeInfo::GetName() const
{
  return "TObject";
}

/**
 * Initializes TObject reflection size lane and finalizes the descriptor.
 */
void TObjectTypeInfo::Init()
{
  size_ = sizeof(LuaPlus::TObject);
  scfa::RType::Init();
  Finish();
}

[[nodiscard]] WrapFileTypeInfo& AcquireWrapFileTypeInfo()
{
  static WrapFileTypeInfo sInstance;
  return sInstance;
}

[[nodiscard]] TObjectTypeInfo& AcquireTObjectTypeInfo()
{
  static TObjectTypeInfo sInstance;
  return sInstance;
}

/**
 * Constructs the two descriptors so their constructors can pre-register
 * `typeid(WrapFile)` and `typeid(TObject)`. Both register from their ctor, so
 * without an instance neither typeid ever reaches the reflection map.
 */
struct LuaObjectTypeInfoBootstrap
{
  LuaObjectTypeInfoBootstrap()
  {
    (void)AcquireWrapFileTypeInfo();
    (void)AcquireTObjectTypeInfo();
  }
};

LuaObjectTypeInfoBootstrap gLuaObjectTypeInfoBootstrap;

/**
 * Pack entry: builds one temporary `scfa::RRef` by routing through `scfa::RRef_WrapFile` and copies the `(mObj, mType)`
 * pair into caller-provided storage.
 */
scfa::RRef* BuildWrapFileRef(
  scfa::RRef* const out,
  WrapFile* const wrapFile
)
{
  out->mObj = wrapFile;
  out->mType = CachedType<WrapFile>(gWrapFileType);
  return out;
}

/**
 * Resolves one wrapped file userdata and returns `FILE*`, raising Lua's
 * closed-file error when stream lane is null.
 */
std::FILE* ToFile(
  lua_State* const state,
  const int index
)
{
  scfa::RRef reference{};
  GetRRefFromUserdata(&reference, state, index);
  WrapFile* const wrapFile = TryUpcastWrapFile(&reference);
  if (wrapFile->stream == nullptr) {
    luaL_error(state, "attempt to use a closed file");
  }

  return wrapFile->stream;
}

/**
 * Looks up global io handle by key (`_input`/`_output`) and returns wrapped
 * `FILE*`, raising Lua closed-file error when stream lane is null.
 */
std::FILE* GetIoFileFromGlobal(
  lua_State* const state,
  const char* const globalKey
)
{
  lua_pushstring(state, globalKey);
  lua_rawget(state, LUA_GLOBALSINDEX);

  scfa::RRef reference{};
  GetRRefFromUserdata(&reference, state, -1);
  WrapFile* const wrapFile = TryUpcastWrapFile(&reference);
  if (wrapFile->stream == nullptr) {
    luaL_error(state, "attempt to use a closed file");
  }

  return wrapFile->stream;
}

/**
 * Creates one temporary `FILE*` wrapped userdata and returns either the
 * handle or standard Lua io `(nil, strerror(errno), errno)` error tuple.
 */
int LuaIoTmpFile(
  lua_State* const state
)
{
  WrapFile* const wrapFile = NewFileUserdata(state, true);
  wrapFile->stream = std::tmpfile();
  if (wrapFile->stream != nullptr) {
    return 1;
  }

  lua_pushnil(state);
  const int errorCode = *_errno();
  lua_pushfstring(state, "%s", std::strerror(errorCode));
  lua_pushnumber(state, static_cast<lua_Number>(errorCode));
  return 3;
}

/**
 * Converts the first two numeric arguments to a time span and pushes the
 * `difftime` result as one Lua number.
 */
int io_difftime(
  lua_State* const state
)
{
  const std::time_t right = static_cast<std::time_t>(luaL_optnumber(state, 2, 0.0f));
  const std::time_t left = static_cast<std::time_t>(luaL_checknumber(state, 1));
  lua_pushnumber(state, static_cast<lua_Number>(std::difftime(left, right)));
  return 1;
}

constexpr const char* const kLuaLocaleCategoryNames[] =
  {"all", "collate", "ctype", "monetary", "numeric", "time", nullptr};

/**
 * Added in our engine implementation: the locale stays "C", so only that one, "POSIX" and "" (this computer's own) are
 * taken, and any other gives nil, as one that is not installed. Only the game's start-up file has this function.
 *
 * GUARDED(sim-parity): the locale of the program is the C locale.
 * - **Place:** https://github.com/Draiget/scfa-re/blob/master/docs/platforms/data/text-and-numbers.md#locale
 * - **Differs:** each system has its own locales and names for them. The one that is set decides the decimal point of
 *   every number and the order of letters, in the simulation too.
 * - **Right:** the C locale, in which every program starts.
 * - **Use:** platform::SetUpSimulationThread for a new thread that loads or computes for the simulation.
 * - **Never:** setlocale; strcoll, which follows it.
 * - **Test:** LuaBaseLibOsio.TheLocaleStaysThatOfC, NumberText.AThreadOfTheSimulationHasTheCLocale
 */
int io_setloc(
  lua_State* const state
)
{
  const char* const locale = lua_tostring(state, 1);
  const char* const categoryName = luaL_optlstring(state, 2, "all", nullptr);
  const int categoryIndex = luaL_findstring(categoryName, kLuaLocaleCategoryNames);

  if (locale == nullptr) {
    if (lua_type(state, 1) > LUA_TNONE) {
      luaL_argerror(state, 1, "string expected");
    }
  }
  if (categoryIndex == -1) {
    luaL_argerror(state, 2, "invalid option");
  }

  const bool taken =
    locale == nullptr || *locale == '\0' || std::strcmp(locale, "C") == 0 || std::strcmp(locale, "POSIX") == 0;
  lua_pushstring(state, taken ? "C" : nullptr);
  return 1;
}

/**
 * Formats one wrapped file userdata lane as `file (%p)` when open, or
 * `file (closed)` when the underlying stream lane is null.
 */
int LuaIoToString(
  lua_State* const state
)
{
  scfa::RRef reference{};
  GetRRefFromUserdata(&reference, state, 1);
  WrapFile* const wrapFile = TryUpcastWrapFile(&reference);

  char description[128]{};
  if (wrapFile->stream != nullptr) {
    std::snprintf(description, sizeof(description), "%p", static_cast<void*>(wrapFile));
  } else {
    std::strcpy(description, "closed");
  }

  lua_pushfstring(state, "file (%s)", description);
  return 1;
}

int PushIoOpenFailure(
  lua_State* const state,
  const char* const path
)
{
  lua_pushnil(state);
  const int errorCode = *_errno();
  const char* const errorText = std::strerror(errorCode);
  if (path != nullptr) {
    lua_pushfstring(state, "%s: %s", path, errorText);
  } else {
    lua_pushfstring(state, "%s", errorText);
  }
  lua_pushnumber(state, static_cast<lua_Number>(*_errno()));
  return 3;
}

/**
 * Pushes io-library success boolean for successful operations, or the standard `(nil, strerror(errno), errno)` tuple
 * (with optional path prefix) for failures.
 */
int pushresult(
  const char* const path,
  lua_State* const state,
  const bool success
)
{
  if (success) {
    lua_pushboolean(state, 1);
    return 1;
  }

  return PushIoOpenFailure(state, path);
}

/**
 * Opens one file path with optional mode and returns either wrapped file
 * userdata or the standard Lua io error tuple.
 */
int LuaIoOpen(
  lua_State* const state
)
{
  const char* const filePath = luaL_checklstring(state, 1, nullptr);
  const char* const mode = luaL_optlstring(state, 2, "r", nullptr);

  WrapFile* const wrapFile = NewFileUserdata(state, true);
  wrapFile->stream = LuaIoPath(filePath).Open(mode);
  if (wrapFile->stream != nullptr) {
    return 1;
  }

  return PushIoOpenFailure(state, filePath);
}

/**
 * Opens one process pipe with optional mode and returns either wrapped file
 * userdata or the standard Lua io error tuple.
 */
int LuaIoPopen(
  lua_State* const state
)
{
  const char* const command = luaL_checklstring(state, 1, nullptr);
  const char* const mode = luaL_optlstring(state, 2, "r", nullptr);

  WrapFile* const wrapFile = NewFileUserdata(state, true);
  wrapFile->stream = ::_popen(command, mode);
  if (wrapFile->stream != nullptr) {
    return 1;
  }

  return PushIoOpenFailure(state, command);
}

/**
 * Executes one shell command from arg-1 and returns process exit code as a
 * single Lua numeric result.
 */
int io_execute(
  lua_State* const state
)
{
  const char* const command = luaL_checklstring(state, 1, nullptr);
  const int resultCode = std::system(command);
  lua_pushnumber(state, static_cast<lua_Number>(resultCode));
  return 1;
}

/**
 * Removes one filesystem path from Lua arg-1 and returns standard
 * io-library success/error tuple via `pushresult`.
 */
#if SCFA_PLATFORM_POSIX // system/files-and-paths#text-of-a-path
/**
 * Added in our engine implementation (issue #255): os.remove and os.rename as the MSVC CRT runs them. Its remove()
 * deletes files only (DeleteFile), where POSIX remove() also deletes an empty folder.
 */
int LuaIoRemoveFile(
  const char* const path
)
{
  const LuaIoPath resolved(path);
  struct stat info{};
  if (::stat(resolved.c_str(), &info) == 0 && S_ISDIR(info.st_mode)) {
    errno = EACCES;
    return -1;
  }
  return ::unlink(resolved.c_str());
}

int LuaIoRenameFile(
  const char* const from,
  const char* const to
)
{
  const std::string resolvedFrom = LuaIoPath(from).c_str();
  const std::string resolvedTo = LuaIoPath(to).c_str();
  struct stat source{};
  struct stat target{};
  if (::stat(resolvedTo.c_str(), &target) != 0) {
    return std::rename(resolvedFrom.c_str(), resolvedTo.c_str());
  }
  if (::stat(resolvedFrom.c_str(), &source) != 0 || source.st_dev != target.st_dev || source.st_ino != target.st_ino) {
    errno = EACCES;
    return -1;
  }
  // The same file under another case: the folder as found, the name as the script spells it.
  const std::string given = to;
  const std::size_t leafAt = given.find_last_of("/\\");
  const std::size_t folderEnd = resolvedTo.find_last_of('/');
  const std::string renamed = (folderEnd == std::string::npos ? std::string() : resolvedTo.substr(0, folderEnd + 1)) +
    (leafAt == std::string::npos ? given : given.substr(leafAt + 1));
  return std::rename(resolvedFrom.c_str(), renamed.c_str());
}
#else
int LuaIoRemoveFile(
  const char* const path
)
{
  return ::_wremove(LuaIoPath(path).w_str());
}

int LuaIoRenameFile(
  const char* const from,
  const char* const to
)
{
  return ::_wrename(LuaIoPath(from).w_str(), LuaIoPath(to).w_str());
}
#endif

int io_remove(
  lua_State* const state
)
{
  const char* const path = luaL_checklstring(state, 1, nullptr);
  const int removeResult = LuaIoRemoveFile(path);
  moho::DISK_InvalidateFileLookups(); // Added in our engine implementation (res_CacheFileLookups)
  return pushresult(path, state, removeResult == 0);
}

/**
 * Renames one filesystem path pair from Lua args 1/2 and returns standard
 * io-library success/error tuple via `pushresult`.
 */
int io_rename(
  lua_State* const state
)
{
  const char* const sourcePath = luaL_checklstring(state, 1, nullptr);
  const char* const destinationPath = luaL_checklstring(state, 2, nullptr);
  const int renameResult = LuaIoRenameFile(sourcePath, destinationPath);
  moho::DISK_InvalidateFileLookups(); // Added in our engine implementation (res_CacheFileLookups)
  return pushresult(sourcePath, state, renameResult == 0);
}

/**
 * Produces one temporary filename string through `tmpnam`; raises Lua error
 * when the CRT cannot provide a unique path.
 */
int io_tmpname(
  lua_State* const state
)
{
#if SCFA_PLATFORM_WINDOWS // system/files-and-paths#text-of-a-path
  char tempName[L_tmpnam]{};
  if (std::tmpnam(tempName) != tempName) {
    return luaL_error(state, "unable to generate a unique filename in `tmpname'");
  }
#else
  // POSIX names a temporary file with mkstemp, which also creates it so no other process can take
  // the name first (Lua 5.1's POSIX build does the same); tmpnam is deprecated there.
  char tempName[] = "/tmp/lua_XXXXXX";
  const int descriptor = ::mkstemp(tempName);
  if (descriptor == -1) {
    return luaL_error(state, "unable to generate a unique filename in `tmpname'");
  }
  (void)::close(descriptor);
#endif

  lua_pushstring(state, tempName);
  return 1;
}

/**
 * Reads one environment-variable name from arg-1, pushes its value as Lua
 * string (or nil when not found), and returns one result.
 */
int io_getenv(
  lua_State* const state
)
{
  const char* const variableName = luaL_checklstring(state, 1, nullptr);
#if SCFA_PLATFORM_WINDOWS // system/files-and-paths#text-of-a-path
  // UTF-8, as the engine's other paths (issue #833).
  const wchar_t* const wideValue = ::_wgetenv(scfa::STR_Utf8ToWide(variableName).c_str());
  if (wideValue == nullptr) {
    lua_pushnil(state);
  } else {
    lua_pushstring(state, scfa::STR_WideToUtf8(wideValue).c_str());
  }
#else
  const char* const variableValue = std::getenv(variableName);
  lua_pushstring(state, variableValue);
#endif
  return 1;
}

/**
 * Samples CRT `clock()` ticks and returns elapsed seconds as one Lua number.
 */
int io_clock(
  lua_State* const state
)
{
  const int tickCount = std::clock();
  lua_pushnumber(state, static_cast<lua_Number>(static_cast<float>(tickCount) * 0.001f));
  return 1;
}

/**
 * Reads one optional numeric exit code from arg-1 (default zero), converts
 * it to process exit status, and terminates the host process.
 */
[[noreturn]] int io_exit(
  lua_State* const state
)
{
  const int exitCode = static_cast<int>(luaL_optnumber(state, 1, 0.0f));
  std::exit(exitCode);
}

/**
 * Writes Lua string/number arguments to one `FILE*` lane and returns
 * standard io-library success or `(nil, strerror(errno), errno)` tuple.
 */
int LuaWriteToFile(
  int firstArgumentIndex,
  lua_State* const state,
  std::FILE* const stream
)
{
  int remainingArguments = lua_gettop(state) - 1;
  int writeSucceeded = 1;
  if (remainingArguments == 0) {
    lua_pushboolean(state, 1);
    return 1;
  }

  do {
    --remainingArguments;
    if (lua_type(state, firstArgumentIndex) == LUA_TNUMBER) {
      if (writeSucceeded != 0) {
        const double value = platform::NanToPc(static_cast<double>(lua_tonumber(state, firstArgumentIndex)));
        // The NaN text of Windows (platform/NumberText.h).
        char rendered[64];
        (void)platform::WriteNumber(rendered, sizeof(rendered), "%.14g", value);
        writeSucceeded = std::fputs(rendered, stream) >= 0 ? 1 : 0;
      }
    } else if (lua_type(state, firstArgumentIndex) == LUA_TSTRING) {
      std::size_t elementCount = 0u;
      const char* const text = luaL_checklstring(state, firstArgumentIndex, &elementCount);
      if (writeSucceeded == 0 || std::fwrite(text, 1u, elementCount, stream) != elementCount) {
        writeSucceeded = 0;
      } else {
        writeSucceeded = 1;
      }
    }

    ++firstArgumentIndex;
  } while (remainingArguments != 0);

  if (writeSucceeded != 0) {
    lua_pushboolean(state, 1);
    return 1;
  }

  lua_pushnil(state);
  const int errorCode = *_errno();
  lua_pushfstring(state, "%s", std::strerror(errorCode));
  lua_pushnumber(state, static_cast<lua_Number>(*_errno()));
  return 3;
}

/**
 * Updates global io default handle (`_input`/`_output`) from path-or-file
 * arg-1 and returns the resolved current default handle.
 */
int LuaIoFile(
  lua_State* const state,
  const char* const globalKey,
  const char* const mode
)
{
  if (lua_type(state, 1) > LUA_TNONE) {
    const char* const argument = lua_tostring(state, 1);
    lua_pushstring(state, globalKey);

    if (argument != nullptr) {
      WrapFile* const wrapFile = NewFileUserdata(state, true);
      wrapFile->stream = LuaIoPath(argument).Open(mode);
      if (wrapFile->stream == nullptr) {
        const int errorCode = *_errno();
        lua_pushfstring(state, "%s: %s", argument, std::strerror(errorCode));
        luaL_argerror(state, 1, lua_tostring(state, -1));
      }
    } else {
      (void)ToFile(state, 1);
      lua_pushvalue(state, 1);
    }

    lua_rawset(state, LUA_ENVIRONINDEX);
  }

  lua_pushstring(state, globalKey);
  lua_rawget(state, LUA_ENVIRONINDEX);
  return 1;
}

/**
 * Gets/sets Lua io default `_input` handle lane via `g_iofile`.
 */
int LuaIoInput(
  lua_State* const state
)
{
  return LuaIoFile(state, "_input", "r");
}

/**
 * Gets/sets Lua io default `_output` handle lane via `g_iofile`.
 */
int LuaIoOutput(
  lua_State* const state
)
{
  return LuaIoFile(state, "_output", "w");
}

/**
 * Reads from global `_input` file handle using Lua io option semantics.
 */
int LuaIoRead(
  lua_State* const state
)
{
  std::FILE* const stream = GetIoFileFromGlobal(state, "_input");
  return LuaReadFromFile(stream, state, 1);
}

/**
 * Reads from userdata-bound file handle using Lua io option semantics.
 */
int LuaFileRead(
  lua_State* const state
)
{
  return LuaReadFromFile(ToFile(state, 1), state, 2);
}

/**
 * `setfield`, likewise inlined at every use. Writes one integer field into the date table being built on the stack top.
 * Numbers go out as this fork's float lua_Number.
 */
void SetDateTableField(
  lua_State* const state,
  const char* const key,
  const int value
)
{
  lua_pushstring(state, key);
  lua_pushnumber(state, static_cast<lua_Number>(value));
  lua_rawset(state, -3);
}

/**
 * Lua `os.date([format [, time]])`. Formats a time - the current one unless given - through strftime, defaulting to
 * "%c". A leading `!` asks for UTC and is stripped before the format is used.
 */
int LuaOsDate(
  lua_State* const state
)
{
  const char* format = luaL_optlstring(state, 1, "%c", nullptr);

  __time64_t when = static_cast<__time64_t>(luaL_optnumber(state, 2, static_cast<lua_Number>(-1)));
  if (when == static_cast<__time64_t>(-1)) {
    when = _time64(nullptr);
  }

  std::tm* brokenDown = nullptr;
  if (*format == '!') {
    brokenDown = _gmtime64(&when);
    ++format;
  } else {
    brokenDown = _localtime64(&when);
  }

  if (brokenDown == nullptr) {
    lua_pushnil(state);
    return 1;
  }

  if (std::strcmp(format, "*t") == 0) {
    lua_newtable(state);
    SetDateTableField(state, "sec", brokenDown->tm_sec);
    SetDateTableField(state, "min", brokenDown->tm_min);
    SetDateTableField(state, "hour", brokenDown->tm_hour);
    SetDateTableField(state, "day", brokenDown->tm_mday);
    SetDateTableField(state, "month", brokenDown->tm_mon + 1);
    SetDateTableField(state, "year", brokenDown->tm_year + 1900);
    SetDateTableField(state, "wday", brokenDown->tm_wday + 1);
    SetDateTableField(state, "yday", brokenDown->tm_yday + 1);
    lua_pushstring(state, "isdst");
    lua_pushboolean(state, brokenDown->tm_isdst);
    lua_rawset(state, -3);
    return 1;
  }

  char formatted[256];
  if (std::strftime(formatted, sizeof(formatted), format, brokenDown) == 0) {
    luaL_error(state, "`date' format too long");
  }

  lua_pushstring(state, formatted);
  return 1;
}

/**
 * Reads one integer field off the date table on the stack top. A negative default marks the field as required, which is
 * how day, month and year are spelled: absent, they raise rather than defaulting.
 */
int GetDateTableField(
  lua_State* const state,
  const char* const key,
  const int defaultValue
)
{
  lua_pushstring(state, key);
  lua_gettable(state, -2);

  int value = defaultValue;
  if (lua_isnumber(state, -1)) {
    value = static_cast<int>(lua_tonumber(state, -1));
  } else if (defaultValue < 0) {
    luaL_error(state, "field `%s' missing in date table", key);
  }

  lua_settop(state, -2);
  return value;
}

/**
 * Lua `os.time([table])`. With no table it answers the current time. With one it reads the broken-down fields back out
 * and runs them through mktime: seconds and minutes default to zero, the hour to noon, and day.
 */
int LuaOsTime(
  lua_State* const state
)
{
  __time64_t when = 0;

  if (lua_type(state, 1) <= LUA_TNIL) {
    when = _time64(nullptr);
  } else {
    luaL_checktype(state, 1, LUA_TTABLE);
    lua_settop(state, 1);

    std::tm brokenDown{};
    brokenDown.tm_sec = GetDateTableField(state, "sec", 0);
    brokenDown.tm_min = GetDateTableField(state, "min", 0);
    brokenDown.tm_hour = GetDateTableField(state, "hour", 12);
    brokenDown.tm_mday = GetDateTableField(state, "day", -1);
    brokenDown.tm_mon = GetDateTableField(state, "month", -1) - 1;
    brokenDown.tm_year = GetDateTableField(state, "year", -1) - 1900;

    lua_pushstring(state, "isdst");
    lua_gettable(state, -2);
    brokenDown.tm_isdst = lua_toboolean(state, -1);
    lua_settop(state, -2);

    when = _mktime64(&brokenDown);
    if (when == static_cast<__time64_t>(-1)) {
      lua_pushnil(state);
      return 1;
    }
  }

  lua_pushnumber(state, static_cast<lua_Number>(static_cast<double>(when)));
  return 1;
}

/**
 * Lua `io.lines([filename])`. Given a filename it opens that file for reading and hands back an iterator closed over
 * three upvalues - the "FILE*" metatable out of the registry, the new file userdata.
 */
int LuaIoLines(
  lua_State* const state
)
{
  if (lua_type(state, 1) <= LUA_TNIL) {
    lua_pushstring(state, "_input");
    lua_rawget(state, LUA_GLOBALSINDEX);
    return LuaAuxLines(state);
  }

  const char* const fileName = luaL_checklstring(state, 1, nullptr);
  WrapFile* const wrapFile = NewFileUserdata(state, true);
  wrapFile->stream = LuaIoPath(fileName).Open("r");
  if (wrapFile->stream == nullptr) {
    luaL_argerror(state, 1, std::strerror(errno));
  }

  const int fileIndex = lua_gettop(state);
  lua_pushlstring(state, "FILE*", 5u);
  lua_rawget(state, LUA_REGISTRYINDEX);
  lua_pushvalue(state, fileIndex);
  lua_pushboolean(state, 1);
  lua_pushcclosure(state, LuaIoReadline, 3);
  return 1;
}

/**
 * Lua `io.flush()`. Flushes the file currently bound to the global `_output`, raising the closed-file error when that
 * handle has no stream, and answers with the io library's usual pair of shapes: `true` when the flush succeeded.
 */
int LuaIoFlush(
  lua_State* const state
)
{
  std::FILE* const stream = GetIoFileFromGlobal(state, "_output");
  return pushresult(nullptr, state, std::fflush(stream) == 0);
}

/**
 * Writes Lua args to global `_output` file handle with io tuple semantics.
 */
int LuaIoWrite(
  lua_State* const state
)
{
  std::FILE* const stream = GetIoFileFromGlobal(state, "_output");
  return LuaWriteToFile(1, state, stream);
}

/**
 * Writes Lua args to userdata-bound file handle with io tuple semantics.
 */
int LuaFileWrite(
  lua_State* const state
)
{
  return LuaWriteToFile(2, state, ToFile(state, 1));
}

constexpr int kLuaFileSeekModes[] = {SEEK_SET, SEEK_CUR, SEEK_END};

constexpr const char* const kLuaFileSeekModeNames[] = {"set", "cur", "end", nullptr};

/**
 * Lua `file:seek([whence [, offset]])`. Resolves the wrapped file userdata (raising the closed-file error when its
 * stream lane is null).
 */
int LuaFileSeek(
  lua_State* const state
)
{
  std::FILE* const stream = ToFile(state, 1);
  const char* const whenceName = luaL_optlstring(state, 2, "cur", nullptr);
  const int whenceIndex = luaL_findstring(whenceName, kLuaFileSeekModeNames);
  const long offset = static_cast<long>(luaL_optnumber(state, 3, 0.0f));

  if (whenceIndex == -1) {
    luaL_argerror(state, 2, "invalid mode");
  }

  if (std::fseek(stream, offset, kLuaFileSeekModes[whenceIndex]) != 0) {
    lua_pushnil(state);
    const int errorCode = *_errno();
    lua_pushfstring(state, "%s", std::strerror(errorCode));
    lua_pushnumber(state, static_cast<lua_Number>(*_errno()));
    return 3;
  }

  lua_pushnumber(state, static_cast<lua_Number>(static_cast<int>(std::ftell(stream))));
  return 1;
}

/**
 * The `liolib` file-method registration table: the methods installed onto the
 * wrapped-`FILE` userdata metatable.
 *
 * This table is the source-level invocation for all seven file methods:
 * `luaL_openlib` installs them by address from here.
 */
const luaL_reg kLuaFileMethods[] = {
  {"flush", &LuaFileFlush},
  {"read", &LuaFileRead},
  {"lines", &LuaAuxLines},
  {"seek", &LuaFileSeek},
  {"write", &LuaFileWrite},
  {"close", &LuaIoClose},
  {"__tostring", &LuaIoToString},
  {nullptr, nullptr}
};

/**
 * The `iolib` registration table, head.
 *
 * `dir` is this engine's own addition - stock Lua 5.0 has no such entry - and
 * sits last, after the ten it kept.
 */
const luaL_reg kLuaIoLibrary[] = {
  {"input", &LuaIoInput},
  {"output", &LuaIoOutput},
  {"lines", &LuaIoLines},
  {"close", &LuaIoClose},
  {"flush", &LuaIoFlush},
  {"open", &LuaIoOpen},
  {"popen", &LuaIoPopen},
  {"read", &LuaIoRead},
  {"tmpfile", &LuaIoTmpFile},
  {"write", &LuaIoWrite},
  {"dir", &LuaIoDir},
  {nullptr, nullptr}
};

/**
 * The `syslib` registration table, head.
 *
 * Registered under the name "os".
 */
const luaL_reg kLuaOsLibrary[] = {
  {"clock", &io_clock},
  {"date", &LuaOsDate},
  {"difftime", &io_difftime},
  {"execute", &io_execute},
  {"exit", &io_exit},
  {"getenv", &io_getenv},
  {"remove", &io_remove},
  {"rename", &io_rename},
  {"setlocale", &io_setloc},
  {"time", &LuaOsTime},
  {"tmpname", &io_tmpname},
  {nullptr, nullptr}
};

/**
 * Opens both libraries this Lua exposes over files - "os" from syslib and "io" from iolib - and builds the shared
 * "FILE*" metatable between them.
 */
int LuaOpenIo(
  lua_State* const state
)
{
  luaL_openlib(state, "os", kLuaOsLibrary, 0);

  luaL_newmetatable(state, "FILE*");
  lua_pushlstring(state, "__index", 7u);
  lua_pushvalue(state, -2);
  lua_rawset(state, -3);
  luaL_openlib(state, nullptr, kLuaFileMethods, 0);

  lua_pushvalue(state, -1);
  luaL_openlib(state, "io", kLuaIoLibrary, 1);

  lua_pushstring(state, "stdin");
  NewFileUserdata(state, false)->stream = stdin;
  lua_pushstring(state, "_input");
  lua_pushvalue(state, -2);
  lua_settable(state, -6);
  lua_settable(state, -3);

  lua_pushstring(state, "stdout");
  NewFileUserdata(state, false)->stream = stdout;
  lua_pushstring(state, "_output");
  lua_pushvalue(state, -2);
  lua_settable(state, -6);
  lua_settable(state, -3);

  lua_pushstring(state, "stderr");
  NewFileUserdata(state, false)->stream = stderr;
  lua_settable(state, -3);

  return 1;
}

int ReadZioByte(
  ZIO* const stream
)
{
  const std::size_t available = stream->remainingBytes;
  stream->remainingBytes = available - 1u;
  if (available == 0u) {
    return luaZ_fill(stream);
  }

  const unsigned char value = static_cast<unsigned char>(*stream->cursor);
  ++stream->cursor;
  return static_cast<int>(value);
}

/**
 * Loads one raw byte block from Lua chunk stream; when byte-swap mode is
 * enabled it reads byte-by-byte in reverse order, otherwise bulk-reads.
 */
void LuaLoadBlock(
  const size_t size,
  void* const destination,
  LoadState* const loadState
)
{
  if (loadState->swapBytes != 0) {
    auto* writeCursor = static_cast<std::uint8_t*>(destination) + size;
    for (size_t index = 0; index < size; ++index) {
      --writeCursor;
      const int byteValue = ReadZioByte(loadState->stream);
      if (byteValue == -1) {
        luaG_runerror(loadState->state, "unexpected end of file in %s", loadState->chunkName);
      }
      *writeCursor = static_cast<std::uint8_t>(byteValue);
    }
    return;
  }

  if (luaZ_read(loadState->stream, destination, size) != 0) {
    luaG_runerror(loadState->state, "unexpected end of file in %s", loadState->chunkName);
  }
}

/**
 * Loads one element array from chunk stream; byte-swap mode reverses each
 * element lane byte order, otherwise it bulk-reads contiguous bytes.
 */
void LuaLoadElementArray(
  char* const destination,
  LoadState* const loadState,
  int elementCount,
  const int elementSize
)
{
  if (loadState->swapBytes != 0) {
    if (elementCount != 0) {
      int bytesRemainingInLane = elementSize;
      char* writeCursor = destination + static_cast<std::ptrdiff_t>(elementSize) - 1;
      char* laneTail = writeCursor;
      do {
        --elementCount;
        if (bytesRemainingInLane != 0) {
          do {
            --bytesRemainingInLane;
            const int byteValue = ReadZioByte(loadState->stream);
            if (byteValue == -1) {
              luaG_runerror(loadState->state, "unexpected end of file in %s", loadState->chunkName);
            }
            *writeCursor-- = static_cast<char>(byteValue);
          } while (bytesRemainingInLane != 0);
          bytesRemainingInLane = elementSize;
        }

        writeCursor = laneTail + bytesRemainingInLane;
        laneTail += bytesRemainingInLane;
      } while (elementCount != 0);
    }
    return;
  }

  const int byteCount = elementSize * elementCount;
  if (luaZ_read(loadState->stream, destination, static_cast<size_t>(byteCount)) != 0) {
    luaG_runerror(loadState->state, "unexpected end of file in %s", loadState->chunkName);
  }
}

// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <string_view>

#include "legacy/containers/String.h"
#include "legacy/containers/Vector.h"
#include "scfa/core/streams/MemBufferStream.h"

struct lua_State;

namespace moho
{
  /**
   * Added in our engine implementation (`res_ScriptChunkCache`): while one of these is alive, the
   * thread loads each script it runs (`doscript`, `import`, every blueprint) from compiled chunks
   * kept in the shader cache directory (`script-chunks.bin`), by the exact source text and chunk
   * name, and compiles and keeps what it does not find there. The outermost batch reads the file
   * when it starts and, if it compiled anything, writes back what the batch used when it ends.
   */
  class ScriptChunkCacheBatch
  {
  public:
    ScriptChunkCacheBatch();
    ~ScriptChunkCacheBatch();

    ScriptChunkCacheBatch(const ScriptChunkCacheBatch&) = delete;
    ScriptChunkCacheBatch& operator=(const ScriptChunkCacheBatch&) = delete;
  };

  /**
   * Whether this thread is in a ScriptChunkCacheBatch and the cache is on.
   */
  [[nodiscard]] bool SCR_ScriptChunkCacheActive();

  /**
   * lua_load of `source` (the text exactly as the loader would stream it) under `chunkName`: the function the parser
   * would build is left on the stack, taken from the cache when it holds this source and name.
   */
  [[nodiscard]] int SCR_LoadScriptChunk(lua_State* state, std::string_view source, const char* chunkName);

  /**
   * Added in our engine implementation (`res_PrecompileScripts`): hands the scripts (`.bp`, `.lua`) a `DiskFindFiles`
   * found to helpers that compile them into the batch's chunks ahead of their doscript.
   */
  void SCR_PrecompileScripts(const fa::vector<fa::string>& mountedPaths);

  /**
   * Added in our engine implementation (`res_PrecompileScripts`): the text of the script at `diskPath`, ended with a
   * newline, when a helper has read it for this thread's batch and it wasn't taken before; else an empty buffer, and
   * the caller reads the file.
   */
  [[nodiscard]] scfa::MemBuffer<const char> SCR_TakePrecompiledText(std::string_view diskPath);

  /**
   * Added in our engine implementation (res_UiScriptChunkCache): opens a batch on this thread (the main thread, which
   * runs the user interface's scripts) that stays open, on a cache file of its own.
   */
  void SCR_BeginUiScriptChunkCache();

  /**
   * Writes what the main thread's batch compiled, once it has compiled nothing for a few seconds, or at once with
   * `now`.
   */
  void SCR_FlushUiScriptChunkCache(bool now);
} // namespace moho

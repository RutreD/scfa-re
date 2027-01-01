// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>

#include "lua/LuaRuntimeTypes.h"

/**
 * The buffered input stream the lexer and the bytecode loader both read
 * through - upstream's `ZIO`, from `lzio.h`.
 *
 * The reader callback hands back a whole block at a time; `remainingBytes` and
 * `cursor` walk it, and `luaZ_fill` calls the reader again when it runs out.
 * `luaZ_init` takes (z, reader, data, name), stores the reader, its data and
 * the chunk name, and zeroes `remainingBytes` and `cursor`.
 *
 * `remainingBytes` is unsigned, an unsigned compare of the requested count
 * against it. Upstream types it `size_t` for the same reason.
 *
 * Field names here stay descriptive rather than upstream's one-letter
 * `n`/`p`/`b`; the structures are the same, only the spelling differs.
 */
struct ZIO
{
  std::size_t remainingBytes; // ZIO::n      bytes left in this block
  const char* cursor;         // ZIO::p      read position within it
  lua_Chunkreader reader;     // ZIO::reader block source
  void* readerData;           // ZIO::data   reader's own context
  const char* chunkName;      // ZIO::name   for error messages
};

/**
 * End-of-stream sentinel the reader lane returns (upstream's `EOZ`).
 */
constexpr int kLuaEndOfStream = -1;

/**
 * `swapBytes` is set when the chunk's endianness does not match the host,
 * and every multi-byte read flips accordingly.
 */
struct LoadState
{
  lua_State* state;       // LoadState::L
  ZIO* stream;            // LoadState::Z
  Mbuffer* scratchBuffer; // LoadState::b
  int swapBytes;          // LoadState::swap
  const char* chunkName;  // LoadState::name
};

namespace LuaPlus
{
  /**
   * Binary-chunk loader entry points, in LuaObject.cpp alongside the file-private sub-loaders they drive. External
   * linkage so `luaU_undump` in LuaParser.cpp can invoke them by name.
   */
  void LuaLoadChunkHeader(LoadState* loadState);
  Proto* LuaLoadProtoObject(LoadState* loadState, TString* fallbackSource);

  /**
   * Native byte order, as the chunk header records it: 1 for little-endian, 0 for big. Upstream writes a local
   * `int x = 1` and reads its first byte; this is a 32-bit x86 build. in LuaObject.cpp with the rest of the loader.
   */
  int luaU_endianness();

  /**
   * Writes one compiled chunk to `writer` - the dump half of the format `LuaLoadChunkHeader` / `LuaLoadProtoObject`
   * read. in LuaDump.cpp, which owns the file-private sub-dumpers it drives.
   */
  void luaU_dump(lua_State* state, const Proto* mainPrototype, lua_Chunkwriter writer, void* writerData);
} // namespace LuaPlus

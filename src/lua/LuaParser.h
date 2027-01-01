// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include "lua/LuaRuntimeTypes.h"
#include "lua/LuaUndump.h"

/**
 * Lua 5.0 parser and code-generator state, as this fork ships it.
 *
 * These are the structures `lparser.h` and `llex.h` declare upstream. They
 * are plain C aggregates at global scope, shared by the lexer (`luaX_*`), the
 * parser (`luaY_*`) and the code generator (`luaK_*`), whose bodies are split
 * across `LuaParser.cpp` and `LuaObject.cpp` in this tree - so the definition
 * has to be visible to both, and there has to be exactly one of it.
 *
 * A whole `expdesc` is copied as five consecutive dwords, with `k`/`info` first.
 *
 * The remaining `FuncState` fields (`prev`, `bl`, `pc`, `lasttarget`, `jpc`,
 * `np`, `nlocvars`, `nactvar`, `actvar`) keep their upstream order; the total
 * closes exactly on the observed 0x5D8, which leaves them no room to move:
 * 0x38 + 32*0x14 = 0x2B8, and 0x2B8 + 200*4 = 0x5D8.
 */

namespace moho
{
  /**
   * Added in our engine implementation (LuaObject.cpp): whether `f_parser`
   * loads compiled chunks.
   */
  extern bool lua_AllowPrecompiledChunks;
  /**
   * Added in our engine implementation (ScriptChunkCache.cpp): set while this thread loads a chunk
   * the engine compiled itself from source and kept in its script cache; such a chunk is neither
   * refused nor logged.
   */
  extern thread_local bool lua_LoadingCachedChunk;
} // namespace moho

/**
 * Locals per function (upstream `MAXVARS`). Sets `FuncState::actvar`.
 */
constexpr std::int32_t MAXVARS = 0xC8;

/**
 * Upvalues per closure (upstream `MAXUPVALUES`). Sets `FuncState::upvalues`.
 * `indexupvalue` passes this same limit to `luaX_checklimit`.
 */
constexpr std::int32_t MAXUPVALUES = 0x20;

/**
 * Empty jump list / "no jump" sentinel (upstream `NO_JUMP`).
 */
constexpr std::int32_t NO_JUMP = -1;

struct FuncState;
struct LexState;

/**
 * How an `expdesc` currently holds its value, and what `info`/`aux` mean.
 *
 * Stock Lua 5.0 numbering, unchanged by the fork - confirmed against the code
 * generator: `discharge2reg` switches on `k-1` over a 0..10 jump table and
 * stamps `VNONRELOC` as the literal 0xB.
 */
enum expkind : std::int32_t
{
  VVOID = 0x00,      ///< no value
  VNIL = 0x01,       ///< the nil constant
  VTRUE = 0x02,      ///< the true constant
  VFALSE = 0x03,     ///< the false constant
  VK = 0x04,         ///< info = index of the constant in `f->k`
  VLOCAL = 0x05,     ///< info = local register
  VUPVAL = 0x06,     ///< info = index into `FuncState::upvalues`
  VGLOBAL = 0x07,    ///< info = table register; aux = index of the name in `f->k`
  VINDEXED = 0x08,   ///< info = table register; aux = index register (or constant)
  VJMP = 0x09,       ///< info = pc of the jump instruction
  VRELOCABLE = 0x0A, ///< info = pc of an instruction whose target register is unset
  VNONRELOC = 0x0B,  ///< info = the register already holding the value
  VCALL = 0x0C       ///< info = the register holding the call's first result
};

/**
 * One expression under construction, plus its two pending patch lists.
 *
 * `t` and `f` chain the jumps that leave the expression when it tests true or
 * false; both are `NO_JUMP` until a short-circuit operator links them.
 */
struct expdesc
{
  expkind k;
  std::int32_t info;
  std::int32_t aux;
  std::int32_t t; // patch list of `exit when true'
  std::int32_t f; // patch list of `exit when false'
};

/**
 * One lexical block (loop or `do` body) on the parser's block chain.
 *
 * The fork adds `continuelist` beside stock's `breaklist`, which is why this
 * is 0x18 rather than upstream's 0x14.
 */
struct BlockCnt
{
  BlockCnt* previous;        // enclosing block
  std::int32_t breaklist;    // jumps out of this loop
  std::int32_t continuelist; // jumps back to this loop's step
  std::int32_t nactvar;      // actives outside the block
  std::int32_t upval;        // some local here is used as an upvalue
  std::int32_t isbreakable;  // block is a loop
};

/**
 * Semantic payload of a token: a number literal, or an interned string.
 */
union SemInfo
{
  float r;
  TString* ts;
};

/**
 * One lookahead-able token: its kind, plus whichever payload that kind carries.
 */
struct Token
{
  std::int32_t token;
  SemInfo seminfo;
};

/**
 * Lexer state: the character stream, the current and lookahead tokens, and
 * the back-pointer to the function currently being compiled.
 */
struct LexState
{
  std::int32_t current;    // current character
  std::int32_t linenumber; // input line counter
  std::int32_t lastline;   // line of the last token consumed
  Token t;                 // current token
  Token lookahead;         // lookahead token
  FuncState* fs;           // function currently being compiled
  lua_State* L;
  ZIO* z;                 // input stream
  Mbuffer* buff;          // token-text accumulator
  TString* source;        // chunk name, for error messages
  std::int32_t nestlevel; // nested non-terminal depth
};

/**
 * Everything needed to generate code for one function body.
 *
 * `h` is the reverse index into `f->k`: it maps a constant back to the slot
 * already holding it, so `addk` can reuse it instead of appending a duplicate.
 * `freereg` is the first register not currently holding a live value, and
 * `nk`/`np`/`nlocvars` are the live counts for the `Proto` arrays that
 * `luaM_growaux` grows in place.
 */
struct FuncState
{
  Proto* f;                      // current function header
  Table* h;                      // constant -> index of it in `f->k'
  FuncState* prev;               // enclosing function
  LexState* ls;                  // lexical state
  lua_State* L;                  // copy of the Lua state
  BlockCnt* bl;                  // chain of current blocks
  std::int32_t pc;               // next position to code
  std::int32_t lasttarget;       // `pc' of last `jump target'
  std::int32_t jpc;              // list of pending jumps to `pc'
  std::int32_t freereg;          // first free register
  std::int32_t nk;               // number of elements in `f->k'
  std::int32_t np;               // number of elements in `f->p'
  std::int32_t nlocvars;         // number of elements in `f->locvars'
  std::int32_t nactvar;          // number of active local variables
  expdesc upvalues[MAXUPVALUES]; // upvalues
  std::int32_t actvar[MAXVARS];  // declared-variable stack
};

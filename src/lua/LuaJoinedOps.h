// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "LuaRuntimeTypes.h"

/**
 * Added in our engine implementation (lua_JoinedOps): the opcodes that Lua leaves free stand for an instruction
 * together with the ones after it, or for a table read whose kind of key is known.
 *
 * Only the opcode of the first instruction changes, when a function is loaded: its operands, every other instruction
 * and so each position in the code stay. A jump to a later instruction of a joined one finds that instruction itself.
 * What is saved, dumped, shown or checked goes through `Plain` first, and so do the interpreters without these opcodes.
 *
 * To run common pairs of operations as one is an idea of LOUD and Paul Mertens; this is our own code for it.
 */
namespace lua::joined_ops
{
// X(name, the first instruction's handler, its opcode)
#define SCFA_LUA_JOINED_OPS(X)                                                                                         \
  X(ReadName, GetTable, 6)          /* t.name */                                                                       \
  X(ReadNumber, GetTable, 6)        /* t[1] */                                                                         \
  X(ReadRegister, GetTable, 6)      /* t[x] */                                                                         \
  X(UpvalName, GetUpval, 4)         /* an outer variable's t.name */                                                   \
  X(UpvalNameRegister, GetUpval, 4) /* t.name[x] */                                                                    \
  X(UpvalRegister, GetUpval, 4)                                                                                        \
  X(GlobalName, GetGlobal, 5)                                                                                          \
  X(GlobalMoveCall, GetGlobal, 5)                                                                                      \
  X(NameName, GetTable, 6)                                                                                             \
  X(NameNumber, GetTable, 6)                                                                                           \
  X(NameRegister, GetTable, 6)                                                                                         \
  X(NameTest, GetTable, 6)                                                                                             \
  X(NumberNumber, GetTable, 6)                                                                                         \
  X(NumberCall, GetTable, 6)                                                                                           \
  X(RegisterRegister, GetTable, 6)                                                                                     \
  X(RegisterTest, GetTable, 6)                                                                                         \
  X(MoveMove, Move, 0)                                                                                                 \
  X(MoveMoveCall, Move, 0)                                                                                             \
  X(MoveCall, Move, 0)                                                                                                 \
  X(ConstantCall, LoadK, 1)                                                                                            \
  X(BoolEqual, LoadBool, 2) /* x == true */                                                                            \
  X(BoolReturn, LoadBool, 2)                                                                                           \
  X(AddRegister, Add, 12)                                                                                              \
  X(AddLess, Add, 12)

  inline constexpr int kFirst = 39; // the first opcode that Lua leaves free

  enum Op : int
  {
    kBeforeFirst = kFirst - 1,
#define SCFA_LUA_JOINED_ENUM(name, handler, opcode) k##name,
    SCFA_LUA_JOINED_OPS(
      SCFA_LUA_JOINED_ENUM
    )
#undef SCFA_LUA_JOINED_ENUM
    kNone, // an opcode of no meaning, which does nothing
  };
  static_assert(kNone == 63);

  // clang-format off
  inline constexpr unsigned char kPlainOpcode[64] = {
    0,  1,  2,  3,  4,  5,  6,  7,  8,  9,  10, 11, 12, 13, 14, 15, 16, 17, 18, 19,
    20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32, 33, 34, 35, 36, 37, 38,
#define SCFA_LUA_JOINED_PLAIN(name, handler, opcode) opcode,
    SCFA_LUA_JOINED_OPS(SCFA_LUA_JOINED_PLAIN)
#undef SCFA_LUA_JOINED_PLAIN
    kNone,
  };
  // clang-format on

  /**
   * lua_LoopAhead: the two names that the body of `for k, v in t` reads first from `v`, in the operands that Lua's
   * compiler leaves 0: B of the loop's OP_TFORLOOP has the first name's constant + 1 and A of the OP_JMP behind it the
   * second one's, 0 for none.
   */
  inline constexpr unsigned kLoopOpcode = 33; // OP_TFORLOOP
  inline constexpr unsigned kJumpOpcode = 24; // OP_JMP
  inline constexpr int kLoopNameShift = 15;
  inline constexpr int kJumpNameShift = 24;
  inline constexpr Instruction kLoopNameBits = 0x1FFu << kLoopNameShift;
  inline constexpr Instruction kJumpNameBits = 0xFFu << kJumpNameShift;

  /**
   * The instruction as Lua's compiler wrote it.
   */
  [[nodiscard]] constexpr Instruction Plain(
    const Instruction instruction
  ) noexcept
  {
    const unsigned opcode = kPlainOpcode[instruction & 0x3Fu];
    const Instruction added = opcode == kLoopOpcode ? kLoopNameBits : opcode == kJumpOpcode ? kJumpNameBits : 0u;
    return (instruction & ~(0x3Fu | added)) | opcode;
  }

  /**
   * Joins what can be joined in a loaded function, or in it and all inside it; with the switch off, nothing.
   * Also makes the name records (LuaNameRecords.h), which the interpreter with these opcodes reads in any case.
   */
  void Join(Proto* proto);
  void JoinAll(Proto* proto);
} // namespace lua::joined_ops

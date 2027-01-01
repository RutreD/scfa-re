// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
///////////////////////////////////////////////////////////////////////////////
// This source file is part of the LuaPlus source distribution and is Copyright
// 2001-2004 by Joshua C. Jensen (jjensen@workspacewhiz.com).
//
// The latest version may be obtained from http://wwhiz.com/LuaPlus/.
//
// The code presented in this file may be used in any environment it is
// acceptable to use Lua.
///////////////////////////////////////////////////////////////////////////////
// Changed in our engine implementation: the library is always part of the program, so nothing is exported or imported.
#ifndef LUA_API
#define LUA_API extern
#endif
#ifndef LUAPLUS_CLASS
#define LUAPLUS_CLASS LUA_API
#endif

#define LUALIB_API LUA_API



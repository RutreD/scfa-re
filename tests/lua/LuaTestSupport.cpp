// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "LuaTestSupport.h"

#include <fstream>
#include <iterator>

namespace scfa_lua_tests
{
  namespace
  {
    std::string TopMessage(
      lua_State* const L
    )
    {
      const char* const text = lua_tostring(L, -1);
      return text != nullptr ? std::string(text, lua_strlen(L, -1)) : std::string("(non-string error value)");
    }
  } // namespace

  int LuaFixture::Load(
    const std::string& source,
    std::string* const message
  )
  {
    lua_State* const lua = L();
    const int top = lua_gettop(lua);
    const int status = luaL_loadbuffer(lua, source.data(), source.size(), "=test");
    if (status != 0 && message != nullptr) {
      *message = TopMessage(lua);
    }
    lua_settop(lua, top);
    return status;
  }

  LuaPlus::LuaObject LuaFixture::Run(
    const std::string& source
  )
  {
    lua_State* const lua = L();
    const int top = lua_gettop(lua);
    if (luaL_loadbuffer(lua, source.data(), source.size(), "=test") != 0) {
      ADD_FAILURE() << "load error: " << TopMessage(lua) << "\nin: " << source;
      lua_settop(lua, top);
      return LuaPlus::LuaObject(&state);
    }
    if (LuaCallProtected(lua, 0, 1) != 0) {
      ADD_FAILURE() << "run error: " << TopMessage(lua) << "\nin: " << source;
      lua_settop(lua, top);
      return LuaPlus::LuaObject(&state);
    }
    LuaPlus::LuaObject result(&state, -1);
    lua_settop(lua, top);
    return result;
  }

  std::string LuaFixture::Str(
    const std::string& source
  )
  {
    const LuaPlus::LuaObject result = Run(source);
    if (!result.IsString()) {
      ADD_FAILURE() << "expected a string, got " << result.TypeName() << "\nin: " << source;
      return {};
    }
    const auto* const text = static_cast<const TString*>(result.m_object.value.p);
    return std::string(text->str, text->len);
  }

  double LuaFixture::Num(
    const std::string& source
  )
  {
    const LuaPlus::LuaObject result = Run(source);
    if (!result.IsNumber()) {
      ADD_FAILURE() << "expected a number, got " << result.TypeName() << "\nin: " << source;
      return 0.0;
    }
    return result.GetNumber();
  }

  bool LuaFixture::Bool(
    const std::string& source
  )
  {
    const LuaPlus::LuaObject result = Run(source);
    if (!result.IsBoolean()) {
      ADD_FAILURE() << "expected a boolean, got " << result.TypeName() << "\nin: " << source;
      return false;
    }
    return result.GetBoolean();
  }

  std::string LuaFixture::ErrorOf(
    const std::string& source
  )
  {
    lua_State* const lua = L();
    const int top = lua_gettop(lua);
    std::string message;
    if (luaL_loadbuffer(lua, source.data(), source.size(), "=test") != 0) {
      message = TopMessage(lua);
    } else if (LuaCallProtected(lua, 0, 0) != 0) {
      message = TopMessage(lua);
    } else {
      ADD_FAILURE() << "expected an error from: " << source;
    }
    lua_settop(lua, top);
    return message;
  }

  void LuaFixture::LoadModule(
    const std::string& module,
    const std::string& path
  )
  {
    std::ifstream in(path, std::ios::binary);
    ASSERT_TRUE(in.good()) << path;
    const std::string source{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    state.GetGlobals().SetString("moduleSource", source.c_str());
    Run(
      module + " = setmetatable({}, { __index = _G }) local chunk = assert(loadstring(moduleSource, '" + module +
      "')) moduleSource = nil setfenv(chunk, " + module + ") chunk()"
    );
  }

  void LuaFixture::LoadLauncherLang()
  {
    LoadModule("launcherLang", std::string(SCFA_LAUNCHER_LUA_DIR) + "/lang.lua");
    // The engine's sentences come from the real list, whatever modules the test makes up for the rest.
    std::ifstream in(std::string(SCFA_LAUNCHER_LUA_DIR) + "/enginetext.lua", std::ios::binary);
    ASSERT_TRUE(in.good()) << SCFA_LAUNCHER_LUA_DIR << "/enginetext.lua";
    const std::string source{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    state.GetGlobals().SetString("launcherEngineTextSource", source.c_str());
    Run(
      "launcherEngineText = setmetatable({ import = function() return launcherLang end }, { __index = _G }) "
      "local chunk = assert(loadstring(launcherEngineTextSource, 'enginetext.lua')) "
      "setfenv(chunk, launcherEngineText) chunk() "
      "launcherLang.import = function(path) "
      "return path == '/scfa/modules/lua/ui/launcher/enginetext.lua' and launcherEngineText or import(path) end"
    );
  }

  void LuaFixture::LoadLauncherServers()
  {
    std::ifstream in(std::string(SCFA_LAUNCHER_LUA_DIR) + "/servers.lua", std::ios::binary);
    ASSERT_TRUE(in.good()) << SCFA_LAUNCHER_LUA_DIR << "/servers.lua";
    const std::string source{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    state.GetGlobals().SetString("launcherServersSource", source.c_str());
    Run(
      "launcherServers = setmetatable({ import = function() return launcherLang end }, { __index = _G }) "
      "local chunk = assert(loadstring(launcherServersSource, 'servers.lua')) "
      "setfenv(chunk, launcherServers) chunk()"
    );
  }
} // namespace scfa_lua_tests

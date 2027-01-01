// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// SelectUnits (src/moho/sim/UserLuaUnits.cpp) answers a table of the argument's living units, as in the original. A
// UserUnit can't be built without a game, so the lists here have none that lives.

#include <cstddef>
#include <memory>
#include <new>

#include <gtest/gtest.h>

#include "LuaTestSupport.h"
#include "moho/sim/CWldSession.h"
#include "moho/sim/Sim.h"
#include "moho/sim/WldSessionState.h"
#include "moho/ui/UiRuntimeTypes.h"

namespace
{
  /**
   * Zeroed storage in the place of the game's session, with only what setting the selection touches in it.
   */
  class SelectionSession
  {
  public:
    SelectionSession()
    {
      new (&Get().mSelectionBroadcaster) moho::Broadcaster<moho::SSelectionEvent>();
      new (&Get().mSelection) moho::WeakSet<moho::UserEntity>();
      moho::gActiveWldSession = &Get();
    }

    ~SelectionSession()
    {
      moho::gActiveWldSession = nullptr;
      std::destroy_at(&Get().mSelection);
      std::destroy_at(&Get().mSelectionBroadcaster);
    }

    SelectionSession(const SelectionSession&) = delete;
    SelectionSession& operator=(const SelectionSession&) = delete;

  private:
    [[nodiscard]] moho::CWldSession& Get()
    {
      return *reinterpret_cast<moho::CWldSession*>(mStorage);
    }

    alignas(moho::CWldSession) std::byte mStorage[sizeof(moho::CWldSession)]{};
  };

  class ScrSelectUnits : public scfa_lua_tests::LuaFixture
  {
  protected:
    void SetUp() override
    {
      lua_pushcclosure(L(), &moho::cfunc_SelectUnits, 0);
      lua_setglobal(L(), "SelectUnits");
    }
  };

  TEST_F(
    ScrSelectUnits,
    AnswersATableWithoutTheUnitsThatAreGone
  )
  {
    Run("import = function(path) return { Create = function(value) return { value } end } end");
    LuaPlus::LuaObject gone = Run("gone = {} return gone");
    {
      const moho::CMauiMovie object(
        &gone, nullptr
      ); // any game object: its Lua table outlives it, as a dead unit's does
    }
    const SelectionSession session;
    EXPECT_EQ(Str("return type(SelectUnits({ gone }))"), "table");
    EXPECT_EQ(Num("return table.getn(SelectUnits({ gone, gone }))"), 0.0);
    EXPECT_EQ(Num("return table.getn(SelectUnits({}))"), 0.0);
    EXPECT_EQ(Num("return table.getn(SelectUnits(nil))"), 0.0); // clears the selection
  }
} // namespace

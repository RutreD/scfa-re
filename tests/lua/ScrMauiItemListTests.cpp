// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// ItemList:GetItem (src/moho/ui/CMauiItemList.cpp) with an index the list doesn't have, such as the -1 of
// GetSelection while nothing is selected: a script error, where the text was read from the memory beside the list. And
// the row under the mouse.

#include <memory>
#include <string>

#include <gtest/gtest.h>

#include "../gal/RecordingDevice.h"
#include "LuaTestSupport.h"
#include "moho/app/PictureFirst.h"
#include "moho/render/d3d/CD3DFont.h"
#include "moho/render/d3d/CD3DPrimBatcher.h"
#include "moho/render/d3d/CD3DTextureBatcher.h"
#include "moho/ui/UiRuntimeTypes.h"

namespace
{
  class ScrMauiItemList : public scfa_lua_tests::LuaFixture
  {
  protected:
    void SetUp() override
    {
      // What the control's constructor takes from /lua/lazyvar.lua.
      Run("import = function(path) return { Create = function(value) return { value } end } end");
      Run("list = {}");
      lua_pushcclosure(L(), &moho::cfunc_CMauiItemListGetItem, 0);
      lua_setglobal(L(), "GetItem");
    }
  };

  TEST_F(
    ScrMauiItemList,
    GetItemAnswersOnlyForTheListsOwnRows
  )
  {
    LuaPlus::LuaObject table = Run("return list");
    moho::CMauiItemList list(&table, nullptr);
    for (const char* index : {"-1", "0", "7"}) {
      const std::string error = ErrorOf(std::string("GetItem(list, ") + index + ")");
      EXPECT_TRUE(scfa_lua_tests::Contains(error, "GetItem: slot")) << index << " of an empty list: " << error;
    }
    list.AddItem(fa::string("first"));
    list.AddItem(fa::string("second"));
    EXPECT_EQ(Str("return GetItem(list, 0)"), "first");
    EXPECT_EQ(Str("return GetItem(list, 1)"), "second");
    for (const char* index : {"-1", "2"}) {
      const std::string error = ErrorOf(std::string("GetItem(list, ") + index + ")");
      EXPECT_TRUE(scfa_lua_tests::Contains(error, "GetItem: slot")) << index << " of two: " << error;
    }
  }

  /**
   * The row under the mouse (issue #1413): it is in the next picture, and the script hears of it behind that picture.
   */
  class ScrMauiItemListMouse : public ScrMauiItemList
  {
  protected:
    void SetUp() override
    {
      ScrMauiItemList::SetUp();
      Run(
        "list = { told = {}, OnMouseoverItem = function(self, row) table.insert(self.told, tostring(row)) end, "
        "OnClick = function(self, row) table.insert(self.told, 'click ' .. row) end }"
      );
      LuaPlus::LuaObject table = Run("return list");
      mList = std::make_unique<moho::CMauiItemList>(&table, nullptr);
      mList->mShowMouseoverItem = true;
      mRowHeight = mList->mFont->mHeight + mList->mFont->mExternalLeading;
      Fill(1000);
    }

    void TearDown() override
    {
      mList.reset();
      ScrMauiItemList::TearDown();
    }

    void Fill(
      const int rows
    )
    {
      Place(rows);
      mList->mItems.clear();
      for (int row = 0; row < rows; ++row) {
        mList->AddItem(fa::string("saved game"));
      }
    }

    /**
     * Makes the list high enough for `rows` rows.
     */
    void Place(
      const int rows
    )
    {
      Run("list.Top[1] = 50 list.Height[1] = " + std::to_string(mRowHeight * static_cast<float>(rows)));
    }

    void Event(
      const moho::EMauiEventType type,
      const int row
    )
    {
      moho::SMauiEventData event{};
      event.mEventType = type;
      event.mMousePos.y = kTop + (static_cast<float>(row) + 0.25f) * mRowHeight;
      EXPECT_TRUE(mList->HandleEvent(event));
    }

    /**
     * The row that has the marked background in a picture that the list draws now, by its place in the picture.
     */
    int DrawnRow()
    {
      fa::vector<fa::string> items = mList->mItems;
      for (fa::string& item : mList->mItems) {
        item.clear(); // no letters, which would need a font's picture
      }
      moho::CD3DTextureBatcher atlas; // made without a device: no sheet
      scfa::gal::Device::Install(new scfa::gal::recording::RecordingDevice());
      float top = 0.0f;
      std::size_t corners = 0;
      {
        moho::CD3DPrimBatcher batcher(&atlas);
        mList->DoRender(&batcher, 0);
        corners = batcher.mVertices.size();
        if (corners == 8) { // the list's background, then the row's
          top = batcher.mVertices[4].mY;
        }
      }
      scfa::gal::Device::DestroyInstance();
      mList->mItems = items;
      return corners == 8 ? static_cast<int>((top - kTop) / mRowHeight + 0.5f) : -1;
    }

    std::string Told()
    {
      return Str("return table.concat(list.told, ' ')");
    }

    static constexpr float kTop = 50.0f;
    std::unique_ptr<moho::CMauiItemList> mList;
    float mRowHeight = 0.0f;
  };

  TEST_F(
    ScrMauiItemListMouse,
    ThePictureAfterTheMouseShowsItsRow
  )
  {
    // A script that takes its time, as one that reads a file does: the picture is there before it begins.
    Run(
      "list.OnMouseoverItem = function(self, row) self.stood = tostring(self.drawn); for i = 1, 100000 do end "
      "table.insert(self.told, tostring(row)) end"
    );
    const auto frame = [this](const bool due) {
      return moho::PictureFirst([&] {
        if (due) {
          Run("list.drawn = " + std::to_string(DrawnRow()));
        }
        return due;
      }, [due] {
        return due;
      }, &moho::CMauiItemList::TellRowsUnderMouse);
    };
    for (const int rows : {10, 1000}) {
      Fill(rows);
      Run("list.told = {}");
      for (const int row : {3, rows - 1}) {
        Event(moho::MET_MouseMotion, row);
        EXPECT_FALSE(frame(false)) << "a limit holds the frame back";
        EXPECT_FALSE(scfa_lua_tests::Contains(Told(), std::to_string(row))) << "told before the picture";
        EXPECT_TRUE(frame(true));
        EXPECT_EQ(Str("return list.stood"), std::to_string(row)) << "the script ran before the picture was drawn";
      }
      EXPECT_EQ(Told(), "3 " + std::to_string(rows - 1));
    }
  }

  TEST_F(
    ScrMauiItemListMouse,
    LuaHearsOnlyTheLastRowOfAPicture
  )
  {
    for (int row = 0; row < 100; ++row) {
      Event(moho::MET_MouseMotion, row);
    }
    moho::CMauiItemList::TellRowsUnderMouse();
    moho::CMauiItemList::TellRowsUnderMouse();
    EXPECT_EQ(Told(), "99");
    Event(moho::MET_MouseMotion, 5);
    Event(moho::MET_MouseMotion, 99);
    moho::CMauiItemList::TellRowsUnderMouse();
    EXPECT_EQ(Told(), "99") << "the mouse came back to the row the script knows";
    Event(moho::MET_MouseMotion, 5);
    Event(moho::MET_MouseExit, 5);
    EXPECT_EQ(Told(), "99 -1") << "before the control that the mouse went to hears of it";
    moho::CMauiItemList::TellRowsUnderMouse();
    EXPECT_EQ(Told(), "99 -1");
  }

  TEST_F(
    ScrMauiItemListMouse,
    RowsThatWentSinceThePictureAreNotTold
  )
  {
    Event(moho::MET_MouseMotion, 999);
    mList->DeleteItem(999);
    moho::CMauiItemList::TellRowsUnderMouse();
    EXPECT_EQ(Told(), "");
    Event(moho::MET_MouseMotion, 5);
    moho::CMauiItemList::TellRowsUnderMouse();
    mList->mItems.clear(); // as DeleteAllItems does
    mList->mCurSelection = -1;
    moho::CMauiItemList::TellRowsUnderMouse();
    mList->FollowMouse(); // as its next picture does
    moho::CMauiItemList::TellRowsUnderMouse();
    EXPECT_EQ(Told(), "5 -1");
  }

  TEST_F(
    ScrMauiItemListMouse,
    AClickIsOnTheRowThatHasTheBackground
  )
  {
    Event(moho::MET_MouseMotion, 7);
    Event(moho::MET_ButtonPress, 7);
    EXPECT_EQ(Told(), "7 click 7") << "the script hears of the row before its click";
    moho::CMauiItemList::TellRowsUnderMouse();
    EXPECT_EQ(Told(), "7 click 7");

    // The wheel moves the rows under a mouse that stands still.
    Run("list.told = {}");
    Place(10);
    mList->ScrollLines(static_cast<moho::EMauiScrollAxis>(0), 4.0f);
    Event(moho::MET_ButtonPress, 7); // before any picture of them
    EXPECT_EQ(mList->mHoverItem, 11);
    EXPECT_EQ(Told(), "11 click 11");
  }

  TEST_F(
    ScrMauiItemListMouse,
    AKeyMovesNoMouse
  )
  {
    Event(moho::MET_MouseMotion, 7);
    moho::CMauiItemList::TellRowsUnderMouse();
    moho::SMauiEventData key{};
    key.mEventType = moho::MET_Char;
    key.mKeyCode = 'A';
    key.mMousePos = {-1.0f, -1.0f};
    EXPECT_TRUE(mList->HandleEvent(key));
    moho::CMauiItemList::TellRowsUnderMouse();
    EXPECT_EQ(DrawnRow(), 7);
    EXPECT_EQ(Told(), "7");
  }

  TEST_F(
    ScrMauiItemListMouse,
    AListThatOpensUnderTheMouseMarksItsRow
  )
  {
    moho::SMauiEventData entered{};
    entered.mEventType = moho::MET_MouseEnter;
    entered.mMousePos.y = kTop + 4.25f * mRowHeight;
    EXPECT_FALSE(mList->HandleEvent(entered)) << "what lies behind hears of it as before";
    EXPECT_EQ(mList->mHoverItem, 4);
    moho::CMauiItemList::TellRowsUnderMouse();
    EXPECT_EQ(Told(), "4");

    Event(moho::MET_MouseExit, 4);
    Run("list.told = {}");
    Event(moho::MET_ButtonPress, 6); // the mouse moved while another window had it
    EXPECT_EQ(mList->mHoverItem, 6);
    EXPECT_EQ(Told(), "6 click 6");
  }

  TEST_F(
    ScrMauiItemListMouse,
    AScriptMayDestroyTheListItHearsOf
  )
  {
    static std::unique_ptr<moho::CMauiItemList>* sList = nullptr;
    sList = &mList;
    lua_pushcclosure(L(), [](lua_State*) {
      sList->reset();
      return 0;
    }, 0);
    lua_setglobal(L(), "DestroyList");
    Event(moho::MET_MouseMotion, 1);
    Run("list.OnMouseoverItem = function(self, row) table.insert(self.told, tostring(row)) DestroyList() end");
    // The click comes to the row, and the list goes while its script hears of that row.
    Event(moho::MET_ButtonPress, 1);
    EXPECT_EQ(mList, nullptr);
    moho::CMauiItemList::TellRowsUnderMouse();
    EXPECT_EQ(Told(), "1");
  }

  TEST_F(
    ScrMauiItemListMouse,
    AListThatIsGoneIsNotTold
  )
  {
    Event(moho::MET_MouseMotion, 1);
    mList.reset();
    moho::CMauiItemList::TellRowsUnderMouse();
    EXPECT_EQ(Told(), "");
  }
} // namespace

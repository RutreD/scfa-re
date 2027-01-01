// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ui/UiPrivate.h"

namespace
{

  [[nodiscard]] std::int32_t GetItemListEntryCount(
    const moho::CMauiItemList& itemList
  ) noexcept
  {
    return itemList.mItems.data() != nullptr ? static_cast<std::int32_t>(itemList.mItems.size()) : 0;
  }

  /**
   * Writes one row index into the item-list current-selection lane when the requested row is in `[0, count)`, otherwise
   * clears the selection to `-1`. Returns the current item count.
   */
  std::uint32_t SetItemListSelectionByRow(
    moho::CMauiItemList& itemList,
    const std::uint32_t requestedRow
  ) noexcept
  {
    const auto count = static_cast<std::uint32_t>(GetItemListEntryCount(itemList));
    if (count != 0u && requestedRow < count) {
      itemList.mCurSelection = static_cast<std::int32_t>(requestedRow);
    } else {
      itemList.mCurSelection = -1;
    }
    return count;
  }

  /**
   * The lists whose script is still to hear of the row under the mouse; null where one was destroyed since.
   */
  std::vector<moho::CMauiItemList*> sListsToTell;

  constexpr moho::EMauiScrollAxis kVerticalScrollAxis = static_cast<moho::EMauiScrollAxis>(0);
  constexpr const char* kInternalCreateItemListHelpText =
    "InternalCreateItemList(luaobj,parent) -- for internal use by CreateItemList()";
  constexpr const char* kCMauiItemListSetNewFontHelpText =
    "ItemList:SetNewFont(family, pointsize) -- set the font to use in this ItemList control";
  constexpr const char* kCMauiItemListAddItemHelpText =
    "itemlist = ItemList:AddItem('newitem')\n"
    "Add an new item to an itemlist. The new item must be a string.\n"
    "Returns the itemlist itself so you can chain calls.";
  constexpr const char* kCMauiItemListModifyItemHelpText = "itemlist = ItemList:ModifyItem(index, string)";
  constexpr const char* kCMauiItemListDeleteItemHelpText = "itemlist = ItemList:DeleteItem(index)";
  constexpr const char* kCMauiItemListDeleteAllItemsHelpText = "itemlist = ItemList:DeleteAllItems()";
  constexpr const char* kCMauiItemListGetSelectionHelpText = "index = ItemList:GetSelection()";
  constexpr const char* kCMauiItemListSetNewColorsHelpText =
    "CMauiItemList:SetNewColors(foreground, background, selectedForeground, selectedBackground, highlightForeground, "
    "highlightBackground)";
  constexpr const char* kCMauiItemListSetSelectionHelpText = "CMauiItemList:SetSelection(index)";
  constexpr const char* kCMauiItemListGetItemHelpText = "CMauiItemList:GetItem(index)";
  constexpr const char* kCMauiItemListGetItemCountHelpText = "int ItemList:GetItemCount()";
  constexpr const char* kCMauiItemListEmptyHelpText = "bool ItemList:Empty()";
  constexpr const char* kCMauiItemListScrollToTopHelpText = "ItemList:ScrollToTop()";
  constexpr const char* kCMauiItemListShowItemHelpText = "ItemList:ShowItem(index)";
  constexpr const char* kCMauiItemListGetRowHeightHelpText = "float ItemList:GetRowHeight()";
  constexpr const char* kCMauiItemListShowMouseoverItemHelpText =
    "ShowMouseoverItem(bool) - enable or disable the showing of the mouseover item";
  constexpr const char* kCMauiItemListShowSelectionHelpText =
    "ShowSelection(bool) - enable or disable the highlighting of the selected item";
  constexpr const char* kCMauiItemListNeedsScrollBarHelpText =
    "bool NeedsScrollBar() - returns true if a scrollbar is needed, else false";
  constexpr const char* kCMauiItemListGetStringAdvanceHelpText =
    "number ItemList:GetAdvance(string) - get the advance of a string using the same font as the control";

  /**
   * Removes one item-list entry, compacts the tail left by one slot, and keeps
   * the selection lane consistent with the post-delete vector size.
   */
  void RemoveItemListEntryAtIndex(
    moho::CMauiItemList* const itemList,
    const std::int32_t index
  )
  {
    if (itemList == nullptr || index < 0) {
      return;
    }
    const std::size_t count = itemList->mItems.size();
    if (static_cast<std::size_t>(index) >= count) {
      return;
    }

    for (std::size_t i = static_cast<std::size_t>(index) + 1u; i < count; ++i) {
      itemList->mItems[i - 1u] = itemList->mItems[i];
    }
    itemList->mItems.pop_back();

    const std::int32_t currentSelection = itemList->mCurSelection;
    if (index >= currentSelection) {
      if (currentSelection == GetItemListEntryCount(*itemList)) {
        itemList->mCurSelection = -1;
      }
    } else {
      itemList->mCurSelection = currentSelection - 1;
    }
  }
} // namespace

scfa::RType* moho::CMauiItemList::sType = nullptr;

/**
 * Constructs one item-list control from Lua object + parent lanes and
 * initializes palette, selection, and default font runtime state.
 */
moho::CMauiItemList::CMauiItemList(
  LuaPlus::LuaObject* const luaObject,
  CMauiControl* const parent
)
  : CMauiControl(luaObject, parent, "itemlist")
{
  mFont = nullptr;
  mForegroundColor = 0xFF808080u;
  mBackgroundColor = 0xFF000000u;
  mSelectedForegroundColor = 0xFF000000u;
  mSelectedBackgroundColor = 0xFF808080u;
  mHighlightForegroundColor = 0xFFA0A0A0u;
  mHighlightBackgroundColor = 0xFF202020u;
  mItems.release_storage_without_free();
  mCurSelection = -1;
  mShowSelection = true;
  mShowMouseoverItem = false;

  moho::CountedPtr<CD3DFont> createdFont = CD3DFont::Create(16, "New Times Roman");
  AssignIntrusiveFont(mFont, createdFont.tex);
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_InternalCreateItemListL`.
 */
int moho::cfunc_InternalCreateItemList(
  lua_State* const luaContext
)
{
  return cfunc_InternalCreateItemListL(ResolveBindingState(luaContext));
}

/**
 * Publishes the global `InternalCreateItemList(...)` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_InternalCreateItemList_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "InternalCreateItemList",
    &moho::cfunc_InternalCreateItemList,
    nullptr,
    "<global>",
    kInternalCreateItemListHelpText
  );
  return &binder;
}

/**
 * Reads `(luaobj,parent)`, constructs one `CMauiItemList`, dispatches
 * `OnInit`, and pushes the created control object.
 */
int moho::cfunc_InternalCreateItemListL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 2, kInternalCreateItemListHelpText);

  LuaPlus::LuaObject parentObject(LuaPlus::LuaStackObject(state, 2));
  CMauiControl* const parentControl = SCR_FromLua_CMauiControl(parentObject, state);

  LuaPlus::LuaObject luaObject(LuaPlus::LuaStackObject(state, 1));
  auto* const itemList = AllocateZeroedUiObject<CMauiItemList>(0x158u);
  new (itemList) CMauiItemList(&luaObject, parentControl);
  itemList->DoInit();
  itemList->mLuaObj.PushStack(state);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CMauiItemListSetNewFontL`.
 */
int moho::cfunc_CMauiItemListSetNewFont(
  lua_State* const luaContext
)
{
  return cfunc_CMauiItemListSetNewFontL(ResolveBindingState(luaContext));
}

/**
 * Publishes the `CMauiItemList:SetNewFont(...)` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CMauiItemListSetNewFont_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "SetNewFont",
    &moho::cfunc_CMauiItemListSetNewFont,
    &moho::CScrLuaMetatableFactory<moho::CMauiItemList>::Instance(),
    "CMauiItemList",
    kCMauiItemListSetNewFontHelpText
  );
  return &binder;
}

/**
 * Reads one `CMauiItemList` plus `(family, pointsize)`, creates one font, and
 * applies it to item-list runtime state.
 */
int moho::cfunc_CMauiItemListSetNewFontL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 3, kCMauiItemListSetNewFontHelpText);

  LuaPlus::LuaObject itemListObject(LuaPlus::LuaStackObject(state, 1));
  CMauiItemList* const itemList = SCR_FromLua_CMauiItemList(itemListObject, state);

  LuaPlus::LuaStackObject familyArg(state, 2);
  const char* const familyName = lua_tostring(state->m_state, 2);
  if (familyName == nullptr) {
    LuaPlus::LuaStackObject::TypeError(&familyArg, "string");
  }

  LuaPlus::LuaStackObject pointSizeArg(state, 3);
  if (lua_type(state->m_state, 3) != LUA_TNUMBER) {
    LuaPlus::LuaStackObject::TypeError(&pointSizeArg, "integer");
  }
  const int pointSize = static_cast<int>(lua_tonumber(state->m_state, 3));

  moho::CountedPtr<CD3DFont> createdFont = CD3DFont::Create(pointSize, familyName);
  if (createdFont.tex != nullptr) {
    itemList->SetFont(createdFont.tex);
    lua_settop(state->m_state, 1);
  } else {
    lua_pushnil(state->m_state);
    (void)lua_gettop(state->m_state);
  }

  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CMauiItemListSetNewColorsL`.
 */
int moho::cfunc_CMauiItemListSetNewColors(
  lua_State* const luaContext
)
{
  return cfunc_CMauiItemListSetNewColorsL(ResolveBindingState(luaContext));
}

/**
 * Publishes the `CMauiItemList:SetNewColors(...)` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CMauiItemListSetNewColors_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "SetNewColors",
    &moho::cfunc_CMauiItemListSetNewColors,
    &moho::CScrLuaMetatableFactory<moho::CMauiItemList>::Instance(),
    "CMauiItemList",
    kCMauiItemListSetNewColorsHelpText
  );
  return &binder;
}

/**
 * Reads one `CMauiItemList` plus optional color lanes and updates the
 * item-list color palette runtime fields.
 */
int moho::cfunc_CMauiItemListSetNewColorsL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 7, kCMauiItemListSetNewColorsHelpText);

  auto itemListObject = LuaPlus::LuaObject(LuaPlus::LuaStackObject(state, 1));
  CMauiItemList* const itemList = SCR_FromLua_CMauiItemList(itemListObject, state);

  if (lua_type(state->m_state, 2) != LUA_TNIL) {
    auto colorObject = LuaPlus::LuaObject(LuaPlus::LuaStackObject(state, 2));
    itemList->mForegroundColor = SCR_DecodeColor(state, colorObject);
  }
  if (lua_type(state->m_state, 3) != LUA_TNIL) {
    auto colorObject = LuaPlus::LuaObject(LuaPlus::LuaStackObject(state, 3));
    itemList->mBackgroundColor = SCR_DecodeColor(state, colorObject);
  }
  if (lua_type(state->m_state, 4) != LUA_TNIL) {
    auto colorObject = LuaPlus::LuaObject(LuaPlus::LuaStackObject(state, 4));
    itemList->mSelectedForegroundColor = SCR_DecodeColor(state, colorObject);
  }
  if (lua_type(state->m_state, 5) != LUA_TNIL) {
    auto colorObject = LuaPlus::LuaObject(LuaPlus::LuaStackObject(state, 5));
    itemList->mSelectedBackgroundColor = SCR_DecodeColor(state, colorObject);
  }
  if (lua_type(state->m_state, 6) != LUA_TNIL) {
    auto colorObject = LuaPlus::LuaObject(LuaPlus::LuaStackObject(state, 6));
    itemList->mHighlightForegroundColor = SCR_DecodeColor(state, colorObject);
  }
  if (lua_type(state->m_state, 7) != LUA_TNIL) {
    auto colorObject = LuaPlus::LuaObject(LuaPlus::LuaStackObject(state, 7));
    itemList->mHighlightBackgroundColor = SCR_DecodeColor(state, colorObject);
  }

  lua_settop(state->m_state, 1);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CMauiItemListSetSelectionL`.
 */
int moho::cfunc_CMauiItemListSetSelection(
  lua_State* const luaContext
)
{
  return cfunc_CMauiItemListSetSelectionL(ResolveBindingState(luaContext));
}

/**
 * Publishes the `CMauiItemList:SetSelection(...)` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CMauiItemListSetSelection_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "SetSelection",
    &moho::cfunc_CMauiItemListSetSelection,
    &moho::CScrLuaMetatableFactory<moho::CMauiItemList>::Instance(),
    "CMauiItemList",
    kCMauiItemListSetSelectionHelpText
  );
  return &binder;
}

/**
 * Reads one `CMauiItemList` plus integer index and updates the current
 * selection lane when the index is in range.
 */
int moho::cfunc_CMauiItemListSetSelectionL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 2, kCMauiItemListSetSelectionHelpText);

  LuaPlus::LuaObject itemListObject(LuaPlus::LuaStackObject(state, 1));
  CMauiItemList* const itemList = SCR_FromLua_CMauiItemList(itemListObject, state);

  LuaPlus::LuaStackObject indexArg(state, 2);
  if (lua_type(state->m_state, 2) != LUA_TNUMBER) {
    LuaPlus::LuaStackObject::TypeError(&indexArg, "integer");
  }
  const int index = static_cast<std::int32_t>(lua_tonumber(state->m_state, 2));

  if (index >= 0) {
    (void)SetItemListSelectionByRow(*itemList, static_cast<std::uint32_t>(index));
  }

  lua_settop(state->m_state, 1);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CMauiItemListGetItemL`.
 */
int moho::cfunc_CMauiItemListGetItem(
  lua_State* const luaContext
)
{
  return cfunc_CMauiItemListGetItemL(ResolveBindingState(luaContext));
}

/**
 * Publishes the `CMauiItemList:GetItem(...)` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CMauiItemListGetItem_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "GetItem",
    &moho::cfunc_CMauiItemListGetItem,
    &moho::CScrLuaMetatableFactory<moho::CMauiItemList>::Instance(),
    "CMauiItemList",
    kCMauiItemListGetItemHelpText
  );
  return &binder;
}

/**
 * Reads one `CMauiItemList` plus integer index and returns the selected item
 * string lane to Lua. Changed in our engine implementation: an index outside the list, such as GetSelection's -1 with
 * nothing selected, is a script error as in ModifyItem, where the original read whatever lay beside the list.
 */
int moho::cfunc_CMauiItemListGetItemL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 2, kCMauiItemListGetItemHelpText);

  LuaPlus::LuaObject itemListObject(LuaPlus::LuaStackObject(state, 1));
  CMauiItemList* const itemList = SCR_FromLua_CMauiItemList(itemListObject, state);

  LuaPlus::LuaStackObject indexArg(state, 2);
  if (lua_type(state->m_state, 2) != LUA_TNUMBER) {
    LuaPlus::LuaStackObject::TypeError(&indexArg, "integer");
  }
  const int index = static_cast<std::int32_t>(lua_tonumber(state->m_state, 2));

  const int itemCount = GetItemListEntryCount(*itemList);
  if (index < 0 || index >= itemCount) {
    LuaPlus::LuaState::Error(state, "GetItem: slot %d is out of bounds; it must be below %d", index, itemCount);
  }
  lua_pushstring(state->m_state, itemList->mItems[static_cast<std::size_t>(index)].c_str());
  (void)lua_gettop(state->m_state);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CMauiItemListGetItemCountL`.
 */
int moho::cfunc_CMauiItemListGetItemCount(
  lua_State* const luaContext
)
{
  return cfunc_CMauiItemListGetItemCountL(ResolveBindingState(luaContext));
}

/**
 * Publishes the `CMauiItemList:GetItemCount()` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CMauiItemListGetItemCount_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "GetItemCount",
    &moho::cfunc_CMauiItemListGetItemCount,
    &moho::CScrLuaMetatableFactory<moho::CMauiItemList>::Instance(),
    "CMauiItemList",
    kCMauiItemListGetItemCountHelpText
  );
  return &binder;
}

/**
 * Reads one `CMauiItemList` and returns its current item count.
 */
int moho::cfunc_CMauiItemListGetItemCountL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 1, kCMauiItemListGetItemCountHelpText);

  LuaPlus::LuaObject itemListObject(LuaPlus::LuaStackObject(state, 1));
  const CMauiItemList* const itemList = SCR_FromLua_CMauiItemList(itemListObject, state);
  const int itemCount = GetItemListEntryCount(*itemList);

  lua_pushnumber(state->m_state, static_cast<float>(static_cast<std::uint32_t>(itemCount)));
  (void)lua_gettop(state->m_state);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to `cfunc_CMauiItemListEmptyL`.
 */
int moho::cfunc_CMauiItemListEmpty(
  lua_State* const luaContext
)
{
  return cfunc_CMauiItemListEmptyL(ResolveBindingState(luaContext));
}

/**
 * Publishes the `CMauiItemList:Empty()` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CMauiItemListEmpty_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "Empty",
    &moho::cfunc_CMauiItemListEmpty,
    &moho::CScrLuaMetatableFactory<moho::CMauiItemList>::Instance(),
    "CMauiItemList",
    kCMauiItemListEmptyHelpText
  );
  return &binder;
}

/**
 * Reads one `CMauiItemList` and returns whether the item storage is empty.
 */
int moho::cfunc_CMauiItemListEmptyL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 1, kCMauiItemListEmptyHelpText);

  LuaPlus::LuaObject itemListObject(LuaPlus::LuaStackObject(state, 1));
  const CMauiItemList* const itemList = SCR_FromLua_CMauiItemList(itemListObject, state);
  const int itemCount = GetItemListEntryCount(*itemList);

  lua_pushboolean(state->m_state, itemCount == 0);
  (void)lua_gettop(state->m_state);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CMauiItemListScrollToTopL`.
 */
int moho::cfunc_CMauiItemListScrollToTop(
  lua_State* const luaContext
)
{
  return cfunc_CMauiItemListScrollToTopL(ResolveBindingState(luaContext));
}

/**
 * Publishes the `CMauiItemList:ScrollToTop()` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CMauiItemListScrollToTop_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "ScrollToTop",
    &moho::cfunc_CMauiItemListScrollToTop,
    &moho::CScrLuaMetatableFactory<moho::CMauiItemList>::Instance(),
    "CMauiItemList",
    kCMauiItemListScrollToTopHelpText
  );
  return &binder;
}

/**
 * Reads one `CMauiItemList` and scrolls to top.
 */
int moho::cfunc_CMauiItemListScrollToTopL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 1, kCMauiItemListScrollToTopHelpText);

  LuaPlus::LuaObject itemListObject(LuaPlus::LuaStackObject(state, 1));
  CMauiItemList* const itemList = SCR_FromLua_CMauiItemList(itemListObject, state);
  itemList->ScrollSetTop(kVerticalScrollAxis, 0.0f);
  return 0;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CMauiItemListShowItemL`.
 */
int moho::cfunc_CMauiItemListShowItem(
  lua_State* const luaContext
)
{
  return cfunc_CMauiItemListShowItemL(ResolveBindingState(luaContext));
}

/**
 * Publishes the `CMauiItemList:ShowItem(index)` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CMauiItemListShowItem_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "ShowItem",
    &moho::cfunc_CMauiItemListShowItem,
    &moho::CScrLuaMetatableFactory<moho::CMauiItemList>::Instance(),
    "CMauiItemList",
    kCMauiItemListShowItemHelpText
  );
  return &binder;
}

/**
 * Reads one `CMauiItemList` plus integer index and scrolls when that row is
 * outside the current visible range.
 */
int moho::cfunc_CMauiItemListShowItemL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 2, kCMauiItemListShowItemHelpText);

  LuaPlus::LuaObject itemListObject(LuaPlus::LuaStackObject(state, 1));
  CMauiItemList* const itemList = SCR_FromLua_CMauiItemList(itemListObject, state);

  LuaPlus::LuaStackObject indexArg(state, 2);
  if (lua_type(state->m_state, 2) != LUA_TNUMBER) {
    LuaPlus::LuaStackObject::TypeError(&indexArg, "integer");
  }
  const int index = static_cast<std::int32_t>(lua_tonumber(state->m_state, 2));
  if (index >= 0) {
    itemList->ShowItem(index);
  }

  return 0;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CMauiItemListGetRowHeightL`.
 */
int moho::cfunc_CMauiItemListGetRowHeight(
  lua_State* const luaContext
)
{
  return cfunc_CMauiItemListGetRowHeightL(ResolveBindingState(luaContext));
}

/**
 * Publishes the `CMauiItemList:GetRowHeight()` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CMauiItemListGetRowHeight_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "GetRowHeight",
    &moho::cfunc_CMauiItemListGetRowHeight,
    &moho::CScrLuaMetatableFactory<moho::CMauiItemList>::Instance(),
    "CMauiItemList",
    kCMauiItemListGetRowHeightHelpText
  );
  return &binder;
}

/**
 * Reads one `CMauiItemList` and returns line height from font metrics.
 */
int moho::cfunc_CMauiItemListGetRowHeightL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 1, kCMauiItemListGetRowHeightHelpText);

  LuaPlus::LuaObject itemListObject(LuaPlus::LuaStackObject(state, 1));
  const CMauiItemList* const itemList = SCR_FromLua_CMauiItemList(itemListObject, state);
  const CD3DFont* const font = itemList->mFont;

  lua_pushnumber(state->m_state, font->mExternalLeading + font->mHeight);
  (void)lua_gettop(state->m_state);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CMauiItemListShowMouseoverItemL`.
 */
int moho::cfunc_CMauiItemListShowMouseoverItem(
  lua_State* const luaContext
)
{
  return cfunc_CMauiItemListShowMouseoverItemL(ResolveBindingState(luaContext));
}

/**
 * Publishes the `CMauiItemList:ShowMouseoverItem(bool)` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CMauiItemListShowMouseoverItem_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "ShowMouseoverItem",
    &moho::cfunc_CMauiItemListShowMouseoverItem,
    &moho::CScrLuaMetatableFactory<moho::CMauiItemList>::Instance(),
    "CMauiItemList",
    kCMauiItemListShowMouseoverItemHelpText
  );
  return &binder;
}

/**
 * Reads one `CMauiItemList` plus boolean and toggles hover-item highlight.
 */
int moho::cfunc_CMauiItemListShowMouseoverItemL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 2, kCMauiItemListShowMouseoverItemHelpText);

  LuaPlus::LuaObject itemListObject(LuaPlus::LuaStackObject(state, 1));
  CMauiItemList* const itemList = SCR_FromLua_CMauiItemList(itemListObject, state);

  LuaPlus::LuaStackObject flagArg(state, 2);
  itemList->mShowMouseoverItem = LuaPlus::LuaStackObject::GetBoolean(&flagArg);
  return 0;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CMauiItemListShowSelectionL`.
 */
int moho::cfunc_CMauiItemListShowSelection(
  lua_State* const luaContext
)
{
  return cfunc_CMauiItemListShowSelectionL(ResolveBindingState(luaContext));
}

/**
 * Publishes the `CMauiItemList:ShowSelection(bool)` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CMauiItemListShowSelection_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "ShowSelection",
    &moho::cfunc_CMauiItemListShowSelection,
    &moho::CScrLuaMetatableFactory<moho::CMauiItemList>::Instance(),
    "CMauiItemList",
    kCMauiItemListShowSelectionHelpText
  );
  return &binder;
}

/**
 * Reads one `CMauiItemList` plus boolean and toggles selection highlight.
 */
int moho::cfunc_CMauiItemListShowSelectionL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 2, kCMauiItemListShowSelectionHelpText);

  LuaPlus::LuaObject itemListObject(LuaPlus::LuaStackObject(state, 1));
  CMauiItemList* const itemList = SCR_FromLua_CMauiItemList(itemListObject, state);

  LuaPlus::LuaStackObject flagArg(state, 2);
  itemList->mShowSelection = LuaPlus::LuaStackObject::GetBoolean(&flagArg);
  return 0;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CMauiItemListNeedsScrollBarL`.
 */
int moho::cfunc_CMauiItemListNeedsScrollBar(
  lua_State* const luaContext
)
{
  return cfunc_CMauiItemListNeedsScrollBarL(ResolveBindingState(luaContext));
}

/**
 * Publishes the `CMauiItemList:NeedsScrollBar()` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CMauiItemListNeedsScrollBar_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "NeedsScrollBar",
    &moho::cfunc_CMauiItemListNeedsScrollBar,
    &moho::CScrLuaMetatableFactory<moho::CMauiItemList>::Instance(),
    "CMauiItemList",
    kCMauiItemListNeedsScrollBarHelpText
  );
  return &binder;
}

/**
 * Reads one `CMauiItemList` and returns whether visible rows are fewer than
 * total item count.
 */
int moho::cfunc_CMauiItemListNeedsScrollBarL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 1, kCMauiItemListNeedsScrollBarHelpText);

  LuaPlus::LuaObject itemListObject(LuaPlus::LuaStackObject(state, 1));
  CMauiItemList* const itemList = SCR_FromLua_CMauiItemList(itemListObject, state);

  lua_pushboolean(state->m_state, itemList->NeedsScrollBar());
  (void)lua_gettop(state->m_state);
  return 1;
}

/**
 * Releases list-item string storage and one intrusive font reference, then
 * continues base `CMauiControl` teardown.
 */
moho::CMauiItemList::~CMauiItemList()
{
  std::replace(sListsToTell.begin(), sListsToTell.end(), this, static_cast<CMauiItemList*>(nullptr));
  mItems = fa::vector<fa::string>{};
  ReleaseIntrusiveFont(mFont);
}

/**
 * Rebinds item-list font lane, falling back to default face/size when nil is
 * requested.
 */
void moho::CMauiItemList::SetFont(
  CD3DFont* const font
)
{
  if (font != nullptr) {
    AssignIntrusiveFont(mFont, font);
    return;
  }

  moho::CountedPtr<CD3DFont> defaultFont = CD3DFont::Create(16, "New Times Roman");
  AssignIntrusiveFont(mFont, defaultFont.tex);
}

/**
 * Draws the item-list background quad, optional hover/selection highlight row quads, then renders each visible item's
 * text with the resolved foreground color. All work is skipped when no font is bound.
 */
void moho::CMauiItemList::DoRender(
  CD3DPrimBatcher* const primBatcher,
  const std::int32_t /*drawMask*/
)
{
  const CD3DFont* const font = mFont;
  if (font == nullptr) {
    return;
  }

  const std::int32_t visibleLineCount = LinesVisible();

  const float left = Layout(kLayoutLeft);
  const float top = Layout(kLayoutTop);
  const float right = Layout(kLayoutRight);
  const float bottom = Layout(kLayoutBottom);

  const std::uint32_t vertexColor = mVertexAlpha;

  // Background quad spanning the full control rectangle.
  {
    const std::shared_ptr<CD3DBatchTexture> backgroundTexture = CD3DBatchTexture::FromSolidColor(mBackgroundColor);
    primBatcher->SetTexture(backgroundTexture);

    const CD3DPrimBatcher::Vertex topLeft = MakeBorderVertex(left, top, vertexColor, 0.0f, 0.0f);
    const CD3DPrimBatcher::Vertex topRight = MakeBorderVertex(right, top, vertexColor, 1.0f, 0.0f);
    const CD3DPrimBatcher::Vertex bottomRight = MakeBorderVertex(right, bottom, vertexColor, 1.0f, 1.0f);
    const CD3DPrimBatcher::Vertex bottomLeft = MakeBorderVertex(left, bottom, vertexColor, 0.0f, 1.0f);
    primBatcher->DrawQuad(topLeft, topRight, bottomRight, bottomLeft);
  }

  FollowMouse();
  const auto drawRowBackground = [&](const std::int32_t row, const std::uint32_t color) {
    if (row < mRows.first || row >= mRows.first + visibleLineCount) {
      return;
    }
    const float rowTop = top + RowTop(mRows, row);
    const float rowBottom = rowTop + mRows.height;
    primBatcher->SetTexture(CD3DBatchTexture::FromSolidColor(color));
    const CD3DPrimBatcher::Vertex topLeft = MakeBorderVertex(left, rowTop, vertexColor, 0.0f, 0.0f);
    const CD3DPrimBatcher::Vertex topRight = MakeBorderVertex(right, rowTop, vertexColor, 1.0f, 0.0f);
    const CD3DPrimBatcher::Vertex bottomRight = MakeBorderVertex(right, rowBottom, vertexColor, 1.0f, 1.0f);
    const CD3DPrimBatcher::Vertex bottomLeft = MakeBorderVertex(left, rowBottom, vertexColor, 0.0f, 1.0f);
    primBatcher->DrawQuad(topLeft, topRight, bottomRight, bottomLeft);
  };
  if (mShowMouseoverItem) {
    drawRowBackground(mHoverItem, mHighlightBackgroundColor);
  }
  if (mShowSelection) {
    drawRowBackground(mCurSelection, mSelectedBackgroundColor);
  }

  // Per-row item text.
  if (visibleLineCount <= 0) {
    return;
  }

  // Added in our engine implementation: the text fades with the list, as the rows behind it do.
  const auto fadeWithList = [&](const std::uint32_t color) {
    const std::uint32_t alpha = ((color >> 24u) * (vertexColor >> 24u) + 127u) / 255u;
    return (color & 0x00FFFFFFu) | (alpha << 24u);
  };

  for (std::int32_t visibleRow = 0; visibleRow < visibleLineCount; ++visibleRow) {
    const fa::string* const itemStorage = mItems.data();
    const std::int32_t itemIndex = visibleRow + mRows.first;
    if (itemStorage == nullptr || static_cast<std::uint32_t>(itemIndex) >= mItems.size()) {
      break;
    }

    std::uint32_t textColor = mForegroundColor;
    if (itemIndex == mHoverItem && mShowMouseoverItem) {
      textColor = mHighlightForegroundColor;
    } else if (itemIndex == mCurSelection && mShowSelection) {
      textColor = mSelectedForegroundColor;
    }

    const float maxAdvance = Layout(kLayoutWidth);
    const float baselineY = top + RowTop(mRows, itemIndex) + font->mAscent;

    const fa::string& itemText = itemStorage[itemIndex];
    const moho::math::Vector3f origin{left, baselineY, 0.0f};
    const moho::math::Vector3f xAxis{1.0f, 0.0f, 0.0f};
    const moho::math::Vector3f yAxis{0.0f, -1.0f, 0.0f};
    (void)mFont->Render(itemText.c_str(), primBatcher, origin, xAxis, yAxis, fadeWithList(textColor), 1.0f, maxAdvance);
  }
}

/**
 * Replaces one existing item string lane by index and throws when index is
 * out of range.
 */
void moho::CMauiItemList::ModifyItem(
  const std::uint32_t index,
  fa::string text
)
{
  fa::string* const itemBase = mItems.data();
  const std::uint32_t itemCount = itemBase != nullptr ? static_cast<std::uint32_t>(mItems.size()) : 0u;

  if (itemBase == nullptr || index >= itemCount) {
    throw std::runtime_error(
      scfa::STR_Printf("ModifyItem: slot %u is out of bounds; it must be below %u", index, itemCount).c_str()
    );
  }

  itemBase[index] = text;
}

/**
 * Removes one item lane by index and adjusts current selection to preserve
 * post-delete selection semantics.
 */
void moho::CMauiItemList::DeleteItem(
  const std::int32_t index
)
{
  if (index < 0) {
    return;
  }

  fa::string* const itemBase = mItems.data();
  if (itemBase == nullptr || static_cast<std::size_t>(index) >= mItems.size()) {
    return;
  }

  RemoveItemListEntryAtIndex(this, index);
}

/**
 * Appends one item string lane to the item-list storage vector.
 */
void moho::CMauiItemList::AddItem(
  fa::string text
)
{
  mItems.push_back(text);
}

std::int32_t moho::CMauiItemList::GetItem(
  const float yCoordinate
)
{
  (void)LinesVisible();
  return RowAt(mRows, yCoordinate - Layout(kLayoutTop));
}

std::int32_t moho::CMauiItemList::RowUnderMouse()
{
  return mMouseOver && mShowMouseoverItem ? GetItem(mMouseY) : kNoRow;
}

void moho::CMauiItemList::NoteMouse(
  const SMauiEventData& eventData
) noexcept
{
  mMouseOver = true;
  mMouseY = eventData.mMousePos.y;
}

void moho::CMauiItemList::FollowMouse()
{
  mHoverItem = RowUnderMouse();
  if (mHoverItem != mToldItem && !mWaitsToTell) {
    mWaitsToTell = true;
    sListsToTell.push_back(this);
  }
}

void moho::CMauiItemList::TellRow()
{
  mWaitsToTell = false;
  mHoverItem = RowUnderMouse(); // rows can have come or gone since the picture
  if (mHoverItem != mToldItem) {
    mToldItem = mHoverItem;
    CallbackInt("OnMouseoverItem", mToldItem);
  }
}

void moho::CMauiItemList::TellRowsUnderMouse()
{
  // A script that is told may queue more, for the next picture.
  const std::size_t count = sListsToTell.size();
  for (std::size_t index = 0; index < count; ++index) {
    CMauiItemList* const list = std::exchange(sListsToTell[index], nullptr);
    if (list != nullptr && list->mWaitsToTell) {
      list->TellRow();
    }
  }
  sListsToTell.erase(sListsToTell.begin(), sListsToTell.begin() + static_cast<std::ptrdiff_t>(count));
}

/**
 * Logs item-list palette lanes and current-selection text state.
 */
void moho::CMauiItemList::Dump()
{
  CMauiControl::Dump();

  scfa::Logf("CMauiItemList");
  scfa::Logf(
    "Colors: FG = %#08X BG = %#08X HLFG = %#08X HLBG = %#08X MOFG = %#08X MOBG = %#08X",
    mForegroundColor,
    mBackgroundColor,
    mSelectedForegroundColor,
    mSelectedBackgroundColor,
    mHighlightForegroundColor,
    mHighlightBackgroundColor
  );

  const std::int32_t curSelection = mCurSelection;
  if (curSelection == -1) {
    scfa::Logf("Selected index = %d Text = %s", curSelection, "");
    return;
  }

  const fa::string* const itemStorage = mItems.data();
  const fa::string& selectedItem = itemStorage[curSelection];
  scfa::Logf("Selected index = %d Text = %s", curSelection, selectedItem.c_str());
}

/**
 * Computes current item-list scroll extents and visible-range window.
 */
moho::SMauiScrollValues moho::CMauiItemList::GetScrollValues(
  const EMauiScrollAxis /*axis*/
)
{
  const int visibleLineCount = LinesVisible();

  SMauiScrollValues scrollValues{};
  scrollValues.mMinRange = 0.0f;
  scrollValues.mMaxRange = static_cast<float>(GetItemListEntryCount(*this));
  scrollValues.mMinVisible = static_cast<float>(mRows.first);
  scrollValues.mMaxVisible = static_cast<float>(mRows.first + visibleLineCount);
  return scrollValues;
}

/**
 * Applies line-scroll delta and clamps top-scroll lane to valid item-list
 * bounds.
 */
void moho::CMauiItemList::ScrollLines(
  const EMauiScrollAxis /*axis*/,
  const float amount
)
{
  const int visibleLineCount = LinesVisible();
  int clampedTop = GetItemListEntryCount(*this) - visibleLineCount;

  const int lineDelta = static_cast<int>(std::nearbyintf(amount));
  const int candidateTop = mRows.first + lineDelta;
  if (candidateTop < clampedTop) {
    clampedTop = candidateTop;
  }

  if (clampedTop < 0) {
    clampedTop = 0;
  }

  mRows.first = clampedTop;
}

/**
 * Sets top-scroll lane from one absolute row index and clamps it to valid
 * item-list bounds.
 */
void moho::CMauiItemList::ScrollSetTop(
  const EMauiScrollAxis /*axis*/,
  const float amount
)
{
  const int visibleLineCount = LinesVisible();
  int clampedTop = GetItemListEntryCount(*this) - visibleLineCount;

  const int requestedTop = static_cast<int>(std::nearbyintf(amount));
  if (requestedTop < clampedTop) {
    clampedTop = requestedTop;
  }

  if (clampedTop < 0) {
    clampedTop = 0;
  }

  mRows.first = clampedTop;
}

/**
 * Applies page-scroll delta (`amount * visible-row-count`) and clamps
 * top-scroll lane to `[0, itemCount - visibleLineCount]`.
 */
void moho::CMauiItemList::ScrollPages(
  const EMauiScrollAxis /*axis*/,
  const float amount
)
{
  const int visibleLineCount = LinesVisible();
  int clampedTop = GetItemListEntryCount(*this) - visibleLineCount;

  const auto visibleLineCountUnsigned = static_cast<std::uint32_t>(visibleLineCount);
  const float scaledDelta = static_cast<float>(visibleLineCountUnsigned) * amount;
  const int pageDelta = static_cast<int>(std::nearbyintf(scaledDelta));
  const int candidateTop = mRows.first + pageDelta;
  if (candidateTop < clampedTop) {
    clampedTop = candidateTop;
  }

  if (clampedTop < 0) {
    clampedTop = 0;
  }

  mRows.first = clampedTop;
}

/**
 * Computes one visible-row count from current control/font metrics and
 * clamps scroll-position lane against available item count.
 */
std::int32_t moho::CMauiItemList::LinesVisible()
{
  // A font can get other measures after it was made, so they are taken anew.
  mRows.height = mFont != nullptr ? mFont->mHeight : 0.0f;
  mRows.spacing = mFont != nullptr ? mFont->mHeight + mFont->mExternalLeading : 0.0f;
  mRows.shown = 0;
  if (!(mRows.spacing > 0.0f)) {
    return 0;
  }
  const float gap = mRows.spacing - mRows.height;
  const int visibleLineCount = static_cast<std::int32_t>(std::floor((gap + Layout(kLayoutHeight)) / mRows.spacing));

  const int itemCount = GetItemListEntryCount(*this);
  if (visibleLineCount > itemCount) {
    mRows.first = 0;
    mRows.shown = itemCount;
    return itemCount;
  }

  mRows.shown = visibleLineCount;
  if (visibleLineCount + mRows.first > itemCount) {
    if (itemCount == 0) {
      mRows.first = -visibleLineCount;
      return visibleLineCount;
    }
    mRows.first = itemCount - visibleLineCount;
  }

  return visibleLineCount;
}

/**
 * Scrolls to the bottommost list row by setting top-scroll to current
 * item count.
 */
void moho::CMauiItemList::ScrollToBottom()
{
  const int itemCount = GetItemListEntryCount(*this);
  ScrollSetTop(kVerticalScrollAxis, static_cast<float>(itemCount));
}

/**
 * Scrolls the item list so index is visible inside the current viewport.
 */
void moho::CMauiItemList::ShowItem(
  const std::int32_t index
)
{
  const std::int32_t visibleLineCount = LinesVisible();
  const std::int32_t scrollPosition = mRows.first;
  if (index < scrollPosition || index >= (scrollPosition + visibleLineCount)) {
    ScrollSetTop(kVerticalScrollAxis, static_cast<float>(index));
  }
}

/**
 * Dispatches the incoming MAUI event into list-control behavior. Defers first to the base `CMauiControl::HandleEvent`
 * Lua hook (which can fully consume the event); otherwise switches on the event type:.
 */
bool moho::CMauiItemList::HandleEvent(
  const SMauiEventData& eventData
)
{
  if (CMauiControl::HandleEvent(eventData)) {
    return true;
  }

  CScriptObject* const scriptObject = this;

  const auto runClickRowCallback = [&]() {
    // Added in our engine implementation (issue #1413): the script hears of the row under the mouse before its click. A
    // typed key comes here too, without a place of the mouse.
    if (eventData.mEventType != MET_Char) {
      WeakPtr<CMauiControl> self;
      self.ResetFromObject(this);
      NoteMouse(eventData); // a list that opened under a mouse that stands still has had no motion
      TellRow();
      if (self.GetObjectPtr() == nullptr) {
        return;
      }
    }
    const std::int32_t clickedRow = GetItem(eventData.mMousePos.y);
    if (clickedRow < 0) {
      return;
    }

    const char* const callbackName = eventData.mEventType == MET_ButtonPress ? "OnClick" : "OnDoubleClick";
    LuaPlus::LuaState* const activeState = mLuaObj.GetActiveState();
    LuaPlus::LuaObject eventObject{};
    const LuaPlus::LuaObject* const createdEvent =
      CreateLuaEventObject(const_cast<SMauiEventData*>(&eventData), &eventObject, activeState);
    scriptObject->RunScriptIntObject(callbackName, clickedRow, *createdEvent);
  };

  switch (eventData.mEventType) {
  case MET_MouseEnter: {
    NoteMouse(eventData);
    FollowMouse();
    return false;
  }

  case MET_MouseMotion: {
    if (!mShowMouseoverItem) {
      return false;
    }

    NoteMouse(eventData);
    FollowMouse();
    return true;
  }

  case MET_MouseExit: {
    // At once, before the control the mouse went to hears of it: scripts share one tooltip between them.
    mMouseOver = false;
    TellRow();
    return true;
  }

  case MET_ButtonPress:
  case MET_ButtonDClick: {
    runClickRowCallback();
    return true;
  }

  case MET_WheelRotation: {
    const float lineDelta = eventData.mWheelRotation <= 0 ? 1.0f : -1.0f;
    ScrollLines(kVerticalScrollAxis, lineDelta);
    return true;
  }

  case MET_Char: {
    // A typed letter can share its number with a key (EMauiKeyCode), and a letter moves nothing here.
    switch (MAUI_TypesCharacter(eventData) ? 0 : eventData.mKeyCode) {
    case MKEY_PRIOR:
    case MKEY_PAGEUP: {
      const std::int32_t cursorOffsetInPage = mCurSelection - mRows.first;
      const std::int32_t scrollBeforePage = mRows.first;
      ScrollPages(kVerticalScrollAxis, -1.0f);

      std::int32_t newRow = 0;
      if (scrollBeforePage != mRows.first) {
        newRow = mRows.first + cursorOffsetInPage;
      }
      (void)SetItemListSelectionByRow(*this, static_cast<std::uint32_t>(newRow));
      scriptObject->CallbackInt("OnKeySelect", mCurSelection);
      return true;
    }

    case MKEY_NEXT:
    case MKEY_PAGEDOWN: {
      const std::int32_t cursorOffsetInPage = mCurSelection - mRows.first;
      const std::int32_t scrollBeforePage = mRows.first;
      ScrollPages(kVerticalScrollAxis, 1.0f);

      const std::int32_t lastRow = GetItemListEntryCount(*this) - 1;
      std::int32_t newRow = lastRow;
      if (scrollBeforePage != mRows.first) {
        const std::int32_t candidate = mRows.first + cursorOffsetInPage;
        newRow = candidate >= lastRow ? lastRow : candidate;
      }
      (void)SetItemListSelectionByRow(*this, static_cast<std::uint32_t>(newRow));
      scriptObject->CallbackInt("OnKeySelect", mCurSelection);
      return true;
    }

    case MKEY_END: {
      ScrollToBottom();
      const std::int32_t lastRow = GetItemListEntryCount(*this) - 1;
      (void)SetItemListSelectionByRow(*this, static_cast<std::uint32_t>(lastRow));
      scriptObject->CallbackInt("OnKeySelect", mCurSelection);
      return true;
    }

    case MKEY_HOME: {
      ScrollSetTop(kVerticalScrollAxis, 0.0f);
      (void)SetItemListSelectionByRow(*this, 0u);
      scriptObject->CallbackInt("OnKeySelect", mCurSelection);
      return true;
    }

    case MKEY_UP: {
      const std::int32_t candidate = mCurSelection - 1;
      const std::int32_t newRow = candidate <= 0 ? 0 : candidate;
      (void)SetItemListSelectionByRow(*this, static_cast<std::uint32_t>(newRow));
      ShowItem(mCurSelection);
      scriptObject->CallbackInt("OnKeySelect", mCurSelection);
      return true;
    }

    case MKEY_DOWN: {
      const std::int32_t lastRow = GetItemListEntryCount(*this) - 1;
      const std::int32_t candidate = mCurSelection + 1;
      const std::int32_t newRow = candidate >= lastRow ? lastRow : candidate;
      (void)SetItemListSelectionByRow(*this, static_cast<std::uint32_t>(newRow));
      ShowItem(mCurSelection);
      scriptObject->CallbackInt("OnKeySelect", mCurSelection);
      return true;
    }

    default: {
      // Mirrors the original `default: goto LABEL_25;` fall-through:
      // unhandled character codes route through the row-click helper, and
      // because the event type is MET_Char (not MET_ButtonPress) the helper
      // emits the `OnDoubleClick` callback name when a row is hit.
      runClickRowCallback();
      return true;
    }
    }
  }

  default:
    return false;
  }
}

/**
 * Returns whether visible-row capacity is smaller than item count.
 */
bool moho::CMauiItemList::NeedsScrollBar()
{
  const int visibleLineCount = LinesVisible();
  return visibleLineCount < GetItemListEntryCount(*this);
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CMauiItemListAddItemL`.
 */
int moho::cfunc_CMauiItemListAddItem(
  lua_State* const luaContext
)
{
  return cfunc_CMauiItemListAddItemL(ResolveBindingState(luaContext));
}

/**
 * Publishes the `CMauiItemList:AddItem(...)` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CMauiItemListAddItem_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "AddItem",
    &moho::cfunc_CMauiItemListAddItem,
    &moho::CScrLuaMetatableFactory<moho::CMauiItemList>::Instance(),
    "CMauiItemList",
    kCMauiItemListAddItemHelpText
  );
  return &binder;
}

/**
 * Reads one `CMauiItemList` plus string arg and appends one item.
 */
int moho::cfunc_CMauiItemListAddItemL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 2, kCMauiItemListAddItemHelpText);

  LuaPlus::LuaObject itemListObject(LuaPlus::LuaStackObject(state, 1));
  CMauiItemList* const itemList = SCR_FromLua_CMauiItemList(itemListObject, state);

  LuaPlus::LuaStackObject textArg(state, 2);
  const char* itemText = lua_tostring(state->m_state, 2);
  if (itemText == nullptr) {
    LuaPlus::LuaStackObject::TypeError(&textArg, "string");
    itemText = "";
  }

  itemList->AddItem(fa::string(itemText));
  lua_settop(state->m_state, 1);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CMauiItemListModifyItemL`.
 */
int moho::cfunc_CMauiItemListModifyItem(
  lua_State* const luaContext
)
{
  return cfunc_CMauiItemListModifyItemL(ResolveBindingState(luaContext));
}

/**
 * Publishes the `CMauiItemList:ModifyItem(...)` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CMauiItemListModifyItem_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "ModifyItem",
    &moho::cfunc_CMauiItemListModifyItem,
    &moho::CScrLuaMetatableFactory<moho::CMauiItemList>::Instance(),
    "CMauiItemList",
    kCMauiItemListModifyItemHelpText
  );
  return &binder;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CMauiItemListDeleteItemL`.
 */
int moho::cfunc_CMauiItemListDeleteItem(
  lua_State* const luaContext
)
{
  return cfunc_CMauiItemListDeleteItemL(ResolveBindingState(luaContext));
}

/**
 * Publishes the `CMauiItemList:DeleteItem(...)` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CMauiItemListDeleteItem_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "DeleteItem",
    &moho::cfunc_CMauiItemListDeleteItem,
    &moho::CScrLuaMetatableFactory<moho::CMauiItemList>::Instance(),
    "CMauiItemList",
    kCMauiItemListDeleteItemHelpText
  );
  return &binder;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CMauiItemListDeleteAllItemsL`.
 */
int moho::cfunc_CMauiItemListDeleteAllItems(
  lua_State* const luaContext
)
{
  return cfunc_CMauiItemListDeleteAllItemsL(ResolveBindingState(luaContext));
}

/**
 * Publishes the `CMauiItemList:DeleteAllItems()` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CMauiItemListDeleteAllItems_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "DeleteAllItems",
    &moho::cfunc_CMauiItemListDeleteAllItems,
    &moho::CScrLuaMetatableFactory<moho::CMauiItemList>::Instance(),
    "CMauiItemList",
    kCMauiItemListDeleteAllItemsHelpText
  );
  return &binder;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CMauiItemListGetSelectionL`.
 */
int moho::cfunc_CMauiItemListGetSelection(
  lua_State* const luaContext
)
{
  return cfunc_CMauiItemListGetSelectionL(ResolveBindingState(luaContext));
}

/**
 * Publishes the `CMauiItemList:GetSelection()` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CMauiItemListGetSelection_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "GetSelection",
    &moho::cfunc_CMauiItemListGetSelection,
    &moho::CScrLuaMetatableFactory<moho::CMauiItemList>::Instance(),
    "CMauiItemList",
    kCMauiItemListGetSelectionHelpText
  );
  return &binder;
}

/**
 * Reads one `CMauiItemList` plus `(index,text)` and updates one list item
 * when the provided index is non-negative.
 */
int moho::cfunc_CMauiItemListModifyItemL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 3, kCMauiItemListModifyItemHelpText);

  LuaPlus::LuaObject itemListObject(LuaPlus::LuaStackObject(state, 1));
  CMauiItemList* const itemList = SCR_FromLua_CMauiItemList(itemListObject, state);

  LuaPlus::LuaStackObject indexArg(state, 2);
  if (lua_type(state->m_state, 2) != LUA_TNUMBER) {
    LuaPlus::LuaStackObject::TypeError(&indexArg, "integer");
  }
  const int index = static_cast<int>(lua_tonumber(state->m_state, 2));
  if (index >= 0) {
    LuaPlus::LuaStackObject textArg(state, 3);
    const char* itemText = lua_tostring(state->m_state, 3);
    if (itemText == nullptr) {
      LuaPlus::LuaStackObject::TypeError(&textArg, "string");
      itemText = "";
    }

    itemList->ModifyItem(static_cast<std::uint32_t>(index), fa::string(itemText));
  }

  lua_settop(state->m_state, 1);
  return 1;
}

/**
 * Reads one `CMauiItemList` plus one index and deletes that item when index
 * is non-negative.
 */
int moho::cfunc_CMauiItemListDeleteItemL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 2, kCMauiItemListDeleteItemHelpText);

  LuaPlus::LuaObject itemListObject(LuaPlus::LuaStackObject(state, 1));
  CMauiItemList* const itemList = SCR_FromLua_CMauiItemList(itemListObject, state);

  LuaPlus::LuaStackObject indexArg(state, 2);
  if (lua_type(state->m_state, 2) != LUA_TNUMBER) {
    LuaPlus::LuaStackObject::TypeError(&indexArg, "integer");
  }
  const int index = static_cast<int>(lua_tonumber(state->m_state, 2));
  if (index >= 0) {
    itemList->DeleteItem(index);
  }

  lua_settop(state->m_state, 1);
  return 1;
}

/**
 * Clears all item lanes and resets current selection to no-selection.
 */
int moho::cfunc_CMauiItemListDeleteAllItemsL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 1, kCMauiItemListDeleteAllItemsHelpText);

  LuaPlus::LuaObject itemListObject(LuaPlus::LuaStackObject(state, 1));
  CMauiItemList* const itemList = SCR_FromLua_CMauiItemList(itemListObject, state);

  itemList->mItems.clear();
  itemList->mCurSelection = -1;

  lua_settop(state->m_state, 1);
  return 1;
}

/**
 * Reads one `CMauiItemList` and pushes current selected-index lane.
 */
int moho::cfunc_CMauiItemListGetSelectionL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 1, kCMauiItemListGetSelectionHelpText);

  LuaPlus::LuaObject itemListObject(LuaPlus::LuaStackObject(state, 1));
  CMauiItemList* const itemList = SCR_FromLua_CMauiItemList(itemListObject, state);

  lua_pushnumber(state->m_state, static_cast<float>(itemList->mCurSelection));
  (void)lua_gettop(state->m_state);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CMauiItemListGetStringAdvanceL`.
 */
int moho::cfunc_CMauiItemListGetStringAdvance(
  lua_State* const luaContext
)
{
  return cfunc_CMauiItemListGetStringAdvanceL(ResolveBindingState(luaContext));
}

/**
 * Publishes the `CMauiItemList:GetStringAdvance(...)` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CMauiItemListGetStringAdvance_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "GetStringAdvance",
    &moho::cfunc_CMauiItemListGetStringAdvance,
    &moho::CScrLuaMetatableFactory<moho::CMauiItemList>::Instance(),
    "CMauiItemList",
    kCMauiItemListGetStringAdvanceHelpText
  );
  return &binder;
}

/**
 * Reads one `CMauiItemList` plus string arg and returns measured text
 * advance from the item-list font lane.
 */
int moho::cfunc_CMauiItemListGetStringAdvanceL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 2, kCMauiItemListGetStringAdvanceHelpText);

  LuaPlus::LuaObject itemListObject(LuaPlus::LuaStackObject(state, 1));
  CMauiItemList* const itemList = SCR_FromLua_CMauiItemList(itemListObject, state);

  LuaPlus::LuaStackObject textArg(state, 2);
  const char* const text = lua_tostring(state->m_state, 2);
  if (text == nullptr) {
    LuaPlus::LuaStackObject::TypeError(&textArg, "string");
  }

  CD3DFont* const font = itemList->mFont;
  const float advance = font != nullptr ? font->GetAdvance(text, 0) : 0.0f;
  lua_pushnumber(state->m_state, advance);
  (void)lua_gettop(state->m_state);
  return 1;
}

/**
 * Returns the cached reflection descriptor for `CMauiItemList`, resolved via
 * RTTI on first use.
 */
scfa::RType* moho::CMauiItemList::GetClass() const
{
  if (!sType) {
    sType = scfa::LookupRType(typeid(CMauiItemList));
  }
  return sType;
}

/**
 * Packs `{this, GetClass()}` as a reflection reference handle.
 */
scfa::RRef moho::CMauiItemList::GetDerivedObjectRef()
{
  return scfa::MakeSelfRef(this);
}

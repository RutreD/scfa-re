// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ui/UiPrivate.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <exception>
#include <mutex>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

#include "moho/misc/FileWaitHandleSet.h"
#include "moho/render/mappicture/MapPictureSharpen.h"
#include "moho/render/mappicture/MapPictureWork.h"
#include "moho/ui/UiMapPreviewCache.h"
#include "moho/ui/UiPlacement.h"

namespace
{
  constexpr const char* kCUIMapPreviewSetTextureHelpText = "CUIMapPreview:SetTexture(texture_name)";
  constexpr const char* kCUIMapPreviewSetTextureFromMapHelpText = "CUIMapPreview:SetTextureFromMap(map_name)";
  constexpr const char* kCUIMapPreviewClearTextureHelpText = "CUIMapPreview::ClearTexture()";

  std::mutex sPreviewCacheMutex;
  moho::UiMapPreviewCache<moho::ID3DTextureSheet> sPreviewCache{};

  /**
   * The key of the map file as it is now; empty, which the cache doesn't keep, when it isn't there.
   */
  [[nodiscard]] std::string PreviewKey(
    const char* const mapPath
  )
  {
    moho::SDiskFileInfo info;
    if (!moho::FILE_GetFileInfo(mapPath, &info, false)) {
      return {};
    }
    const std::uint64_t written =
      (static_cast<std::uint64_t>(info.mLastWriteTime.dwHighDateTime) << 32U) | info.mLastWriteTime.dwLowDateTime;
    return moho::UiMapPreviewKey(mapPath, info.mFileSize, written);
  }

  /**
   * Added in our engine implementation: the sharp pictures of maps shown larger than their stored ones.
   */
  bool ui_SharpMapPictures = true;

  moho::TConVar<bool> gTConVar_ui_SharpMapPictures(
    "ui_SharpMapPictures",
    "Interface: 1 (default) draws a map's picture that is shown larger than the 256 pixels stored in the map file with "
    "the map's own cliffs and shores, as sharp as its place on the display; 0 stretches the stored picture.",
    &ui_SharpMapPictures
  );

  /**
   * Every live map preview, and the maps whose stored picture stays (it shows something else than the ground). Both and
   * the workshop belong to the main thread.
   */
  [[clang::no_destroy]] std::vector<moho::CUIMapPreview*> sPreviews;
  [[clang::no_destroy]] std::unordered_set<std::string> sKeptAsStored;

  /**
   * A whole file of the game by its path, from any thread.
   */
  [[nodiscard]] bool ReadGameFile(
    const std::string& path,
    std::vector<char>& out
  )
  {
    moho::FWaitHandleSet* const files = moho::FILE_GetWaitHandleSet();
    if (files == nullptr || files->mHandle == nullptr) {
      return false;
    }
    fa::string found;
    (void)files->mHandle->FindFile(&found, path.c_str(), nullptr);
    if (found.empty()) {
      return false;
    }
    const scfa::MemBuffer<char> bytes = moho::DISK_ReadFile(found.c_str());
    if (bytes.mBegin == nullptr || bytes.mEnd == bytes.mBegin) {
      return false;
    }
    out.assign(bytes.mBegin, bytes.mEnd);
    return true;
  }

  /**
   * Stopped before the end by UI_ClearMapPreviewCache, which D3D_Exit calls.
   */
  [[clang::no_destroy]] moho::mappicture::Workshop sWorkshop(ReadGameFile);

  /**
   * A texture with these pixels, `side` squared; null when the device gives none.
   */
  [[nodiscard]] std::shared_ptr<moho::ID3DTextureSheet> MakeSheet(
    const std::vector<std::uint32_t>& pixels,
    const int side
  )
  {
    moho::CD3DDevice* const device = moho::D3D_GetDevice();
    moho::ID3DDeviceResources* const resources = device != nullptr ? device->GetResources() : nullptr;
    if (resources == nullptr || pixels.size() != static_cast<std::size_t>(side) * static_cast<std::size_t>(side)) {
      return {};
    }
    moho::ID3DDeviceResources::DynamicTextureSheetHandle sheet;
    (void)resources->CreateDynamicTextureSheet2(sheet, side, side, 2);
    std::uint32_t pitch = 0;
    void* bits = nullptr;
    if (!sheet || !sheet->Lock(&pitch, &bits) || bits == nullptr) {
      return {};
    }
    const std::size_t row = static_cast<std::size_t>(side) * sizeof(std::uint32_t);
    for (int y = 0; y < side; ++y) {
      std::memcpy(
        static_cast<char*>(bits) + static_cast<std::size_t>(y) * pitch,
        pixels.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(side),
        row
      );
    }
    (void)sheet->Unlock();
    return sheet;
  }
} // namespace

scfa::RType* moho::CUIMapPreview::sType = nullptr;

/**
 * Constructs one map-preview control from Lua object + parent lanes and
 * initializes preview texture ownership lanes.
 */
moho::CUIMapPreview::CUIMapPreview(
  LuaPlus::LuaObject* const luaObject,
  CMauiControl* const parent
)
  : CMauiControl(luaObject, parent, "mappreview")
{
  mTexture = {};
  sPreviews.push_back(this);
}

/**
 * Releases the preview texture lane before the inherited control teardown
 * continues through `CMauiControl`.
 */
moho::CUIMapPreview::~CUIMapPreview()
{
  std::erase(sPreviews, this);
  mTexture = {};
}

/**
 * Mirrors the deleting-destructor thunk lane for map-preview controls and
 * optionally frees the storage block.
 */
moho::CUIMapPreview* moho::CUIMapPreview::DeleteWithFlag(
  CUIMapPreview* const object,
  const std::uint8_t deleteFlags
) noexcept
{
  object->~CUIMapPreview();
  if ((deleteFlags & 1u) != 0u) {
    operator delete(object);
  }

  return object;
}

/**
 * Clears existing preview texture ownership and loads one map-preview texture
 * from D3D device resources by file path.
 */
bool moho::CUIMapPreview::SetTexture(
  const char* const texturePath
)
{
  ClearTexture();

  if (texturePath == nullptr || texturePath[0] == '\0') {
    return false;
  }

  ID3DDeviceResources::TextureResourceHandle loadedTexture{};
  if (CD3DDevice* const device = D3D_GetDevice(); device != nullptr) {
    if (ID3DDeviceResources* const resources = device->GetResources(); resources != nullptr) {
      resources->GetTexture(loadedTexture, texturePath, 0, true);
    }
  }

  mTexture = std::static_pointer_cast<ID3DTextureSheet>(loadedTexture);
  return mTexture.get() != nullptr;
}

/**
 * Clears existing preview texture ownership, loads one map in preview-only mode through `WLD_LoadMapPreview`, and binds
 * the resulting preview texture sheet when the load produced a preview chunk.
 */
bool moho::CUIMapPreview::SetTextureFromMap(
  const char* const mapPath
)
{
  ClearTexture();

  if (mapPath == nullptr || mapPath[0] == '\0') {
    return false;
  }

  const void* ownerToken = nullptr;
  if (CD3DDevice* const device = D3D_GetDevice(); device != nullptr) {
    ownerToken = device->GetResources();
  }

  const std::string key = ownerToken != nullptr ? PreviewKey(mapPath) : std::string();
  mMapPath = mapPath;
  mMapKey = key;
  if (ownerToken != nullptr) {
    std::lock_guard<std::mutex> lock(sPreviewCacheMutex);
    if (std::shared_ptr<ID3DTextureSheet> cached = sPreviewCache.Find(ownerToken, key)) {
      mTexture = std::move(cached);
      return true;
    }
  }

  fa::auto_ptr<CWldMap> loadedMap = WLD_LoadMapPreview(mapPath);
  if (loadedMap.get() != nullptr && loadedMap->mMapPreviewChunk != nullptr) {
    mTexture = loadedMap->mMapPreviewChunk->mPreviewTexture;
  }

  if (mTexture && ownerToken != nullptr) {
    std::lock_guard<std::mutex> lock(sPreviewCacheMutex);
    moho::math::Vector3f size{};
    (void)mTexture->GetDimensions(&size);
    sPreviewCache.Put(ownerToken, key, mTexture, static_cast<std::size_t>(size.x * size.y) * sizeof(std::uint32_t));
  }

  return mTexture.get() != nullptr;
}

void moho::UI_ClearMapPreviewCache() noexcept
{
  // The sharp pictures lose what they show with the device: the stored ones stand in until they are made again.
  sWorkshop.Stop();
  for (CUIMapPreview* const preview : sPreviews) {
    preview->DropSharpPicture();
  }
  std::lock_guard<std::mutex> lock(sPreviewCacheMutex);
  sPreviewCache.Clear();
}

void moho::UI_TakeMapPictures()
{
  static bool sharpBefore = ui_SharpMapPictures;
  const bool switched = std::exchange(sharpBefore, ui_SharpMapPictures) != ui_SharpMapPictures;
  for (CUIMapPreview* const preview : sPreviews) {
    if (switched) {
      preview->LookChanged();
    }
    preview->TakeSharpPicture();
  }
}

void moho::CUIMapPreview::DropSharpPicture()
{
  mOrder.reset();
  mSharp = {};
  mSharpSide = 0;
  LookChanged();
}

void moho::CUIMapPreview::ChooseSharpPicture(
  const int stored,
  const float covered
)
{
  const int side = ui_SharpMapPictures && !mMapKey.empty() ? mappicture::SideFor(stored, covered) : 0;
  if (side == mSharpSide) {
    return;
  }
  mSharpSide = side;
  mOrder.reset();
  if (side == 0 || sKeptAsStored.contains(mMapKey)) {
    mSharp = {};
    return;
  }
  CD3DDevice* const device = D3D_GetDevice();
  {
    std::lock_guard<std::mutex> lock(sPreviewCacheMutex);
    if (auto made = sPreviewCache.Find(device->GetResources(), mMapKey + '|' + std::to_string(side))) {
      mSharp = std::move(made);
      return;
    }
  }
  if (WLD_IsLoading()) {
    mAskOnceLoaded = true; // the disk and the processors are the game's now
    mSharpSide = 0;
    return;
  }
  // Until it is there, the picture of the size before stays, or the stored one.
  try {
    mOrder = sWorkshop.Ask(mMapPath, side);
  } catch (const std::exception& error) {
    scfa::Warnf("No thread to make the picture of %s sharp: %s", mMapPath.c_str(), error.what());
  }
}

void moho::CUIMapPreview::TakeSharpPicture()
{
  if (mAskOnceLoaded && !WLD_IsLoading()) {
    mAskOnceLoaded = false;
    LookChanged();
  }
  if (mOrder && WLD_IsLoading()) { // a game starts while the picture is being made
    mOrder.reset();
    mAskOnceLoaded = true;
    mSharpSide = 0;
    return;
  }
  using State = mappicture::Order::State;
  const State state = mOrder ? mOrder->state.load(std::memory_order_acquire) : State::Waiting;
  if (state == State::Waiting) {
    return;
  }
  if (const CD3DDevice* const device = D3D_GetDevice(); device == nullptr || !device->TakesTextures()) {
    return; // the picture waits until the device is back
  }
  const std::shared_ptr<mappicture::Order> order = std::move(mOrder);
  mSharp = state == State::Ready ? MakeSheet(order->pixels, order->side) : nullptr;
  if (mSharp) {
    std::lock_guard<std::mutex> lock(sPreviewCacheMutex);
    sPreviewCache.Put(
      D3D_GetDevice()->GetResources(),
      mMapKey + '|' + std::to_string(order->side),
      mSharp,
      order->pixels.size() * sizeof(std::uint32_t)
    );
  } else if (state == State::Refused) {
    sKeptAsStored.insert(mMapKey);
  }
  LookChanged();
}

/**
 * Releases any currently bound map-preview texture ownership.
 */
void moho::CUIMapPreview::ClearTexture()
{
  mTexture = {};
  mMapPath.clear();
  mMapKey.clear();
  DropSharpPicture();
}

/**
 * Renders the bound preview texture as an aspect-fit (letterbox/pillarbox) white-tinted textured quad centered inside
 * the control bounds, at the control's alpha. No-op when no texture is bound.
 */
void moho::CUIMapPreview::DoRender(
  CD3DPrimBatcher* const primBatcher,
  const std::int32_t drawMask
)
{
  (void)drawMask;

  if (!mTexture) {
    return;
  }

  float left = Layout(kLayoutLeft);
  float top = Layout(kLayoutTop);
  float right = Layout(kLayoutRight);
  float bottom = Layout(kLayoutBottom);

  moho::math::Vector3f dimensions{};
  (void)mTexture->GetDimensions(&dimensions);

  const float scaleX = (right - left) / dimensions.x;
  const float scaleY = (bottom - top) / dimensions.y;
  if (scaleY <= scaleX) {
    const float pad = ((right - left) - (dimensions.x * scaleY)) * 0.5f;
    left = left + pad;
    right = right - pad;
  } else {
    const float pad = ((bottom - top) - (dimensions.y * scaleX)) * 0.5f;
    top = top + pad;
    bottom = bottom - pad;
  }

  ChooseSharpPicture(
    static_cast<int>(dimensions.x), (std::max)(right - left, bottom - top) * UI_PlacementOf(this).mScale
  );
  primBatcher->SetTexture(mSharp ? mSharp : mTexture);

  // The alpha byte comes from SetAlpha like every other control's; the colour stays white.
  const std::uint32_t vertexColor = 0x00FFFFFFu | (mVertexAlpha & 0xFF000000u);
  const CD3DPrimBatcher::Vertex topLeft = MakeBorderVertex(left, top, vertexColor, 0.0f, 0.0f);
  const CD3DPrimBatcher::Vertex topRight = MakeBorderVertex(right, top, vertexColor, 1.0f, 0.0f);
  const CD3DPrimBatcher::Vertex bottomRight = MakeBorderVertex(right, bottom, vertexColor, 1.0f, 1.0f);
  const CD3DPrimBatcher::Vertex bottomLeft = MakeBorderVertex(left, bottom, vertexColor, 0.0f, 1.0f);
  primBatcher->DrawQuad(topLeft, topRight, bottomRight, bottomLeft);
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CUIMapPreviewSetTextureL`.
 */
int moho::cfunc_CUIMapPreviewSetTexture(
  lua_State* const luaContext
)
{
  return cfunc_CUIMapPreviewSetTextureL(ResolveBindingState(luaContext));
}

/**
 * Publishes the `CUIMapPreview:SetTexture(...)` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CUIMapPreviewSetTexture_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "SetTexture",
    &moho::cfunc_CUIMapPreviewSetTexture,
    &moho::CScrLuaMetatableFactory<moho::CUIMapPreview>::Instance(),
    "CUIMapPreview",
    kCUIMapPreviewSetTextureHelpText
  );
  return &binder;
}

/**
 * Reads one `CUIMapPreview` plus texture-path string and returns one success
 * boolean from `CUIMapPreview::SetTexture`.
 */
int moho::cfunc_CUIMapPreviewSetTextureL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 2, kCUIMapPreviewSetTextureHelpText);

  LuaPlus::LuaObject mapPreviewObject(LuaPlus::LuaStackObject(state, 1));
  CUIMapPreview* const mapPreview = SCR_FromLua_CUIMapPreview(mapPreviewObject, state);

  LuaPlus::LuaStackObject textureArg(state, 2);
  const char* texturePath = lua_tostring(state->m_state, 2);
  if (texturePath == nullptr) {
    LuaPlus::LuaStackObject::TypeError(&textureArg, "string");
    texturePath = "";
  }

  const bool success = mapPreview->SetTexture(texturePath);
  lua_pushboolean(state->m_state, success);
  (void)lua_gettop(state->m_state);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CUIMapPreviewSetTextureFromMapL`.
 */
int moho::cfunc_CUIMapPreviewSetTextureFromMap(
  lua_State* const luaContext
)
{
  return cfunc_CUIMapPreviewSetTextureFromMapL(ResolveBindingState(luaContext));
}

/**
 * Publishes the `CUIMapPreview:SetTextureFromMap(...)` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CUIMapPreviewSetTextureFromMap_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "SetTextureFromMap",
    &moho::cfunc_CUIMapPreviewSetTextureFromMap,
    &moho::CScrLuaMetatableFactory<moho::CUIMapPreview>::Instance(),
    "CUIMapPreview",
    kCUIMapPreviewSetTextureFromMapHelpText
  );
  return &binder;
}

/**
 * Reads one `CUIMapPreview` plus map-path string and returns one success
 * boolean from `CUIMapPreview::SetTextureFromMap`.
 */
int moho::cfunc_CUIMapPreviewSetTextureFromMapL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 2, kCUIMapPreviewSetTextureFromMapHelpText);

  LuaPlus::LuaObject mapPreviewObject(LuaPlus::LuaStackObject(state, 1));
  CUIMapPreview* const mapPreview = SCR_FromLua_CUIMapPreview(mapPreviewObject, state);

  LuaPlus::LuaStackObject mapArg(state, 2);
  const char* mapPath = lua_tostring(state->m_state, 2);
  if (mapPath == nullptr) {
    LuaPlus::LuaStackObject::TypeError(&mapArg, "string");
    mapPath = "";
  }

  const bool success = mapPreview->SetTextureFromMap(mapPath);
  lua_pushboolean(state->m_state, success);
  (void)lua_gettop(state->m_state);
  return 1;
}

/**
 * Unwraps raw Lua callback context and forwards to
 * `cfunc_CUIMapPreviewClearTextureL`.
 */
int moho::cfunc_CUIMapPreviewClearTexture(
  lua_State* const luaContext
)
{
  return cfunc_CUIMapPreviewClearTextureL(ResolveBindingState(luaContext));
}

/**
 * Publishes the `CUIMapPreview:ClearTexture()` Lua binder.
 */
moho::CScrLuaInitForm* moho::func_CUIMapPreviewClearTexture_LuaFuncDef()
{
  static CScrLuaBinder binder(
    moho::SCR_UserLuaInitSet(),
    "ClearTexture",
    &moho::cfunc_CUIMapPreviewClearTexture,
    &moho::CScrLuaMetatableFactory<moho::CUIMapPreview>::Instance(),
    "CUIMapPreview",
    kCUIMapPreviewClearTextureHelpText
  );
  return &binder;
}

/**
 * Reads one `CUIMapPreview` and clears its currently bound preview texture.
 */
int moho::cfunc_CUIMapPreviewClearTextureL(
  LuaPlus::LuaState* const state
)
{
  moho::SCR_ExpectExactArgs(state, 1, kCUIMapPreviewClearTextureHelpText);

  LuaPlus::LuaObject mapPreviewObject(LuaPlus::LuaStackObject(state, 1));
  CUIMapPreview* const mapPreview = SCR_FromLua_CUIMapPreview(mapPreviewObject, state);
  mapPreview->ClearTexture();
  return 0;
}

/**
 * Returns the cached reflection descriptor for `CUIMapPreview`, resolved via
 * RTTI on first use.
 */
scfa::RType* moho::CUIMapPreview::GetClass() const
{
  if (!sType) {
    sType = scfa::LookupRType(typeid(CUIMapPreview));
  }
  return sType;
}

/**
 * Packs `{this, GetClass()}` as a reflection reference handle.
 */
scfa::RRef moho::CUIMapPreview::GetDerivedObjectRef()
{
  return scfa::MakeSelfRef(this);
}

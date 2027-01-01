// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The Windows cursor of the Direct3D 11, 12 and Vulkan backends (backends/common/WindowsCursor.h): with
// ren_CursorIconCache on, a cursor texture is locked (on D3D12 a read-back that waits for the GPU) once per texture
// and hotspot, not at every cursor change; off, at every change as before. ShowWindowsCursor ends in a bounded
// number of calls whatever a hooked ShowCursor answers, and repeated requests don't pile up the display count (#757).
// The pointer takes the size of the Windows settings, its hotspot with it (#1106).

#include <gtest/gtest.h>

#include <windows.h>

#include <algorithm>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "scfa/gal/CursorContext.hpp"
#include "scfa/gal/Texture.hpp"
#include "scfa/gal/backends/common/WindowsCursor.h"

namespace
{
  /**
   * A 32x32 cursor texture in memory that counts its locks.
   */
  class FakeCursorTexture final : public scfa::gal::Texture
  {
  public:
    explicit FakeCursorTexture(
      const std::uint32_t colour
    )
      : mPixels(32U * 32U, colour)
    {}
    ~FakeCursorTexture() override = default;

    scfa::gal::TextureContext* GetContext() override
    {
      return nullptr;
    }

    scfa::gal::TextureLockRect Lock(
      const int level,
      const RECT&,
      const int flags
    ) override
    {
      ++locks;
      scfa::gal::TextureLockRect lock;
      lock.flags = flags;
      lock.level = level;
      lock.pitch = 32 * 4;
      lock.bits = mPixels.data();
      return lock;
    }

    int Unlock(
      scfa::gal::TextureLockRect
    ) override
    {
      return 0;
    }

    int Unlock(
      int
    ) override
    {
      return 0;
    }

    void SaveToBuffer(
      scfa::MemBuffer<char>*
    ) override
    {}

    int locks = 0;

  private:
    std::vector<std::uint32_t> mPixels;
  };

  bool IsRgba(
    scfa::gal::Texture&
  )
  {
    return false;
  }

  /**
   * Sets gCursorSize for one test and puts the old value back.
   */
  class CursorSizeSwitch
  {
  public:
    explicit CursorSizeSwitch(
      const int size
    )
      : mOld(scfa::gal::gCursorSize)
    {
      scfa::gal::gCursorSize = size;
    }
    ~CursorSizeSwitch()
    {
      scfa::gal::gCursorSize = mOld;
    }

  private:
    int mOld;
  };

  /**
   * This process reads and writes HKEY_CURRENT_USER in an empty key of the test's own, so no setting is touched.
   */
  class OwnCurrentUser
  {
  public:
    OwnCurrentUser()
      : mPath(L"Software\\scfa_gal_tests_" + std::to_wstring(::GetCurrentProcessId()))
    {
      ok = ::RegCreateKeyExW(
             HKEY_CURRENT_USER, mPath.c_str(), 0, nullptr, REG_OPTION_VOLATILE, KEY_ALL_ACCESS, nullptr, &mKey, nullptr
           ) == ERROR_SUCCESS &&
        ::RegOverridePredefKey(HKEY_CURRENT_USER, mKey) == ERROR_SUCCESS;
    }
    ~OwnCurrentUser()
    {
      (void)::RegOverridePredefKey(HKEY_CURRENT_USER, nullptr);
      if (mKey != nullptr) {
        (void)::RegDeleteTreeW(mKey, nullptr);
        (void)::RegCloseKey(mKey);
        (void)::RegDeleteKeyW(HKEY_CURRENT_USER, mPath.c_str());
      }
    }
    OwnCurrentUser(const OwnCurrentUser&) = delete;
    OwnCurrentUser& operator=(const OwnCurrentUser&) = delete;

    void SetPointerSize(
      const DWORD size
    )
    {
      HKEY key = nullptr;
      ASSERT_EQ(
        ::RegCreateKeyExW(
          mKey, L"Control Panel\\Cursors", 0, nullptr, REG_OPTION_VOLATILE, KEY_ALL_ACCESS, nullptr, &key, nullptr
        ),
        ERROR_SUCCESS
      );
      EXPECT_EQ(
        ::RegSetValueExW(key, L"CursorBaseSize", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&size), sizeof(size)),
        ERROR_SUCCESS
      );
      (void)::RegCloseKey(key);
    }

    bool ok = false;

  private:
    std::wstring mPath;
    HKEY mKey = nullptr;
  };

  /**
   * Width, height and hotspot of the cursor the window system shows for this thread.
   */
  struct ShownCursor
  {
    LONG width = 0;
    LONG height = 0;
    DWORD hotspotX = 0;
    DWORD hotspotY = 0;
  };

  ShownCursor CurrentCursor()
  {
    ShownCursor shown;
    ICONINFO info{};
    if (::GetIconInfo(::GetCursor(), &info) == FALSE) {
      return shown;
    }
    BITMAP bitmap{};
    if (::GetObjectW(info.hbmColor, sizeof(bitmap), &bitmap) != 0) {
      shown = ShownCursor{bitmap.bmWidth, bitmap.bmHeight, info.xHotspot, info.yHotspot};
    }
    ::DeleteObject(info.hbmColor);
    ::DeleteObject(info.hbmMask);
    return shown;
  }

  /**
   * Sets gCursorIconCache for one test and puts the old value back.
   */
  class CursorCacheSwitch
  {
  public:
    explicit CursorCacheSwitch(
      const bool on
    )
      : mOld(scfa::gal::gCursorIconCache)
    {
      scfa::gal::gCursorIconCache = on;
    }
    ~CursorCacheSwitch()
    {
      scfa::gal::gCursorIconCache = mOld;
    }

  private:
    bool mOld;
  };

  void Show(
    scfa::gal::WindowsCursor& cursor,
    const std::shared_ptr<scfa::gal::Texture>& texture,
    const int hotspotX = 0,
    const int hotspotY = 0,
    const float enlargement = 1.0f
  )
  {
    scfa::gal::CursorContext context;
    context.enlargement_ = enlargement;
    context.hotspotX_ = hotspotX;
    context.hotspotY_ = hotspotY;
    context.texture_ = texture;
    (void)cursor.SetCursor(context);
  }

  /**
   * A stand-in for ::ShowCursor: Windows' uncapped display count, or a hook that always answers `fixedAnswer`.
   */
  struct FakeShowCursor
  {
    int count = 0;
    int calls = 0;
    int visibilityChanges = 0; // the count crossing between shown (>= 0) and hidden (< 0)
    bool hooked = false;
    int fixedAnswer = 0;
  };
  FakeShowCursor gFake;

  int WINAPI FakeShowCursorCall(
    const BOOL show
  )
  {
    ++gFake.calls;
    const bool wasShown = gFake.count >= 0;
    gFake.count += show ? 1 : -1;
    if ((gFake.count >= 0) != wasShown) {
      ++gFake.visibilityChanges;
    }
    return gFake.hooked ? gFake.fixedAnswer : gFake.count;
  }

  int ShowWithFake(
    const bool show
  )
  {
    return scfa::gal::ShowWindowsCursor(show, &FakeShowCursorCall);
  }
} // namespace

TEST(
  GalWindowsCursor,
  HookThatNeverCrossesZeroStopsAfterSixteenCalls
)
{
  // Steam's overlay hooks ShowCursor; before, a count that never crossed zero kept the main thread in the loop.
  gFake = {};
  gFake.hooked = true;
  gFake.fixedAnswer = 5;
  EXPECT_EQ(ShowWithFake(false), 5);
  EXPECT_EQ(gFake.calls, 16);

  gFake = {};
  gFake.hooked = true;
  gFake.fixedAnswer = -3;
  EXPECT_EQ(ShowWithFake(true), -3);
  EXPECT_EQ(gFake.calls, 16);
}

TEST(
  GalWindowsCursor,
  RepeatedShowsKeepTheCountAtZero
)
{
  // A shown cursor is shown again at every cursor change and mouse move; before, each added one to the count.
  gFake = {};
  for (int i = 0; i < 1000; ++i) {
    EXPECT_EQ(ShowWithFake(true), 0);
  }
  EXPECT_EQ(gFake.visibilityChanges, 0);
  EXPECT_LE(gFake.calls, 2000);

  gFake.calls = 0;
  EXPECT_EQ(ShowWithFake(false), -1);
  EXPECT_EQ(gFake.calls, 1);
}

TEST(
  GalWindowsCursor,
  RepeatedHidesKeepTheCountAtMinusOne
)
{
  gFake = {};
  for (int i = 0; i < 1000; ++i) {
    EXPECT_EQ(ShowWithFake(false), -1);
  }
  EXPECT_EQ(gFake.visibilityChanges, 1);

  gFake.calls = 0;
  EXPECT_EQ(ShowWithFake(true), 0);
  EXPECT_EQ(gFake.calls, 1);
}

TEST(
  GalWindowsCursor,
  AShowHeldByOtherCodeIsLeftAlone
)
{
  // An overlay shows the cursor while its window is open and hides it again when it closes.
  gFake = {};
  (void)FakeShowCursorCall(TRUE);
  EXPECT_EQ(ShowWithFake(true), 1);
  EXPECT_EQ(ShowWithFake(true), 1);
  (void)FakeShowCursorCall(FALSE);
  EXPECT_EQ(gFake.count, 0);
  EXPECT_EQ(gFake.visibilityChanges, 0);
}

TEST(
  GalWindowsCursor,
  AHideHeldByOtherCodeIsLeftAlone
)
{
  gFake = {};
  EXPECT_EQ(ShowWithFake(false), -1);
  (void)FakeShowCursorCall(FALSE);
  EXPECT_EQ(ShowWithFake(false), -2);
  (void)FakeShowCursorCall(TRUE);
  EXPECT_EQ(gFake.count, -1);
  EXPECT_EQ(gFake.visibilityChanges, 1);
}

TEST(
  GalWindowsCursor,
  RealShowCursorEndsShownOrHidden
)
{
  // The test thread's own display count, which starts at 0 (a mouse is installed) or -1.
  for (int i = 0; i < 50; ++i) {
    EXPECT_EQ(scfa::gal::ShowWindowsCursor(true), 0);
  }
  EXPECT_EQ(scfa::gal::ShowWindowsCursor(false), -1);
  EXPECT_EQ(scfa::gal::ShowWindowsCursor(true), 0);
}

TEST(
  GalWindowsCursor,
  CacheOnReadsEachTextureOnce
)
{
  const CursorCacheSwitch on(true);
  scfa::gal::WindowsCursor cursor(&IsRgba);
  auto build = std::make_shared<FakeCursorTexture>(0xFF00FF00U);
  auto reclaim = std::make_shared<FakeCursorTexture>(0xFFFF0000U);

  // The cursor going back and forth between two images, as it does over units with an engineer selected.
  for (int i = 0; i < 5; ++i) {
    Show(cursor, build);
    Show(cursor, reclaim);
  }
  EXPECT_EQ(build->locks, 1);
  EXPECT_EQ(reclaim->locks, 1);
  cursor.Destroy();
}

TEST(
  GalWindowsCursor,
  CacheOffReadsAtEveryChange
)
{
  const CursorCacheSwitch off(false);
  scfa::gal::WindowsCursor cursor(&IsRgba);
  auto build = std::make_shared<FakeCursorTexture>(0xFF00FF00U);
  auto reclaim = std::make_shared<FakeCursorTexture>(0xFFFF0000U);

  for (int i = 0; i < 5; ++i) {
    Show(cursor, build);
    Show(cursor, reclaim);
  }
  EXPECT_EQ(build->locks, 5);
  EXPECT_EQ(reclaim->locks, 5);
  cursor.Destroy();
}

TEST(
  GalWindowsCursor,
  HotspotIsPartOfTheKey
)
{
  const CursorCacheSwitch on(true);
  scfa::gal::WindowsCursor cursor(&IsRgba);
  auto image = std::make_shared<FakeCursorTexture>(0xFF0000FFU);

  Show(cursor, image, 0, 0);
  Show(cursor, image, 16, 16);
  Show(cursor, image, 0, 0);
  Show(cursor, image, 16, 16);
  EXPECT_EQ(image->locks, 2);
  cursor.Destroy();
}

TEST(
  GalWindowsCursor,
  TextureThatIsGoneIsNotReused
)
{
  const CursorCacheSwitch on(true);
  scfa::gal::WindowsCursor cursor(&IsRgba);
  auto first = std::make_shared<FakeCursorTexture>(0xFF00FF00U);
  auto other = std::make_shared<FakeCursorTexture>(0xFFFF0000U);
  Show(cursor, first);
  Show(cursor, other);
  first.reset(); // gone: its cached icon must not answer for a texture made later

  for (int i = 0; i < 4; ++i) {
    auto next = std::make_shared<FakeCursorTexture>(0xFF0000FFU);
    Show(cursor, next);
    Show(cursor, next);
    EXPECT_EQ(next->locks, 1) << "round " << i;
    Show(cursor, other);
  }
  EXPECT_EQ(other->locks, 1);
  cursor.Destroy();
}

TEST(
  GalWindowsCursor,
  DestroyDropsTheCache
)
{
  const CursorCacheSwitch on(true);
  scfa::gal::WindowsCursor cursor(&IsRgba);
  auto image = std::make_shared<FakeCursorTexture>(0xFF00FF00U);

  Show(cursor, image);
  cursor.Destroy(); // the device goes away
  Show(cursor, image);
  EXPECT_EQ(image->locks, 2);
  cursor.Destroy();
}

TEST(
  GalWindowsCursor,
  SwitchTurnedOnAndOffKeepsShowing
)
{
  scfa::gal::WindowsCursor cursor(&IsRgba);
  auto build = std::make_shared<FakeCursorTexture>(0xFF00FF00U);
  auto reclaim = std::make_shared<FakeCursorTexture>(0xFFFF0000U);
  {
    const CursorCacheSwitch on(true);
    Show(cursor, build);
  }
  {
    const CursorCacheSwitch off(false);
    Show(cursor, reclaim);
    Show(cursor, build);
  }
  {
    const CursorCacheSwitch on(true);
    Show(cursor, build); // cached from the first call
    Show(cursor, reclaim);
  }
  EXPECT_EQ(build->locks, 2);
  EXPECT_EQ(reclaim->locks, 2);
  cursor.Destroy();
}

TEST(
  GalWindowsCursor,
  PointerSizeOfTheWindowsSettingsIsRead
)
{
  OwnCurrentUser user;
  ASSERT_TRUE(user.ok);
  EXPECT_EQ(scfa::gal::ReadSystemCursorSize(), 32); // never set
  user.SetPointerSize(32);
  EXPECT_EQ(scfa::gal::ReadSystemCursorSize(), 32);
  user.SetPointerSize(80);
  EXPECT_EQ(scfa::gal::ReadSystemCursorSize(), 80);
  user.SetPointerSize(256);
  EXPECT_EQ(scfa::gal::ReadSystemCursorSize(), 256);
  user.SetPointerSize(0);
  EXPECT_EQ(scfa::gal::ReadSystemCursorSize(), 32);
  user.SetPointerSize(0xFFFFFFFFU);
  EXPECT_EQ(scfa::gal::ReadSystemCursorSize(), 256);
}

TEST(
  GalWindowsCursor,
  ARaisedPointerSizeGrowsWithTheDisplaysScale
)
{
  EXPECT_EQ(scfa::gal::CursorSizeOnDisplay(32, 96U), 32);
  EXPECT_EQ(scfa::gal::CursorSizeOnDisplay(32, 192U), 32); // the usual size stays the original game's
  EXPECT_EQ(scfa::gal::CursorSizeOnDisplay(48, 96U), 48);
  EXPECT_EQ(scfa::gal::CursorSizeOnDisplay(48, 144U), 72);
  EXPECT_EQ(scfa::gal::CursorSizeOnDisplay(64, 192U), 128);
  EXPECT_EQ(scfa::gal::CursorSizeOnDisplay(256, 192U), 256);
  EXPECT_EQ(scfa::gal::CursorSizeOnDisplay(48, 0U), 48);
  EXPECT_EQ(scfa::gal::CursorSizeOnDisplay(256, 0xFFFFFFFFU), 256);
}

TEST(
  GalWindowsCursor,
  AnEnlargedPictureAndARaisedPointerSizeAreNotMultiplied
)
{
  // Full screen at a resolution of the picture's own (issue #879): the window system draws the pointer over the
  // picture.
  OwnCurrentUser user;
  ASSERT_TRUE(user.ok);
  const CursorSizeSwitch followWindows(0);
  const CursorCacheSwitch on(true);
  scfa::gal::WindowsCursor cursor(&IsRgba);
  auto image = std::make_shared<FakeCursorTexture>(0xFF0000FFU);
  constexpr DWORD kPastTheNextRead = 1100U;
  const auto shown = [&](const float enlargement) {
    Show(cursor, image, 16, 8, enlargement);
    return CurrentCursor();
  };

  ::Sleep(kPastTheNextRead);
  EXPECT_EQ(shown(1.0f).width, 32);
  EXPECT_EQ(shown(1.5f).width, 48) << "the game's own pointer is a part of the picture";
  EXPECT_EQ(shown(1.5f).height, 48);
  EXPECT_EQ(shown(1.5f).hotspotX, 24U);
  EXPECT_EQ(shown(1.5f).hotspotY, 12U);
  EXPECT_EQ(shown(0.5f).width, 32) << "never smaller than the game's";
  EXPECT_EQ(shown(20.0f).width, 256);
  EXPECT_EQ(image->locks, 3) << "one icon for each size";

  user.SetPointerSize(80);
  ::Sleep(kPastTheNextRead);
  const int asked = scfa::gal::CursorSizeOnDisplay(80, ::GetDpiForSystem());
  EXPECT_EQ(shown(1.0f).width, asked);
  EXPECT_EQ(shown(1.5f).width, asked) << "a size on the display, whatever the game draws there";
  EXPECT_EQ(shown(7.0f).width, std::max(asked, 224)) << "the larger of the two";
  cursor.Destroy();

  const CursorSizeSwitch own(40);
  EXPECT_EQ(shown(1.5f).width, 40) << "ui_CursorSize counts the display's pixels";
  cursor.Destroy();
}

TEST(
  GalWindowsCursor,
  PointerFollowsASizeChangedWhileTheGameRuns
)
{
  OwnCurrentUser user;
  ASSERT_TRUE(user.ok);
  const CursorSizeSwitch followWindows(0);
  const CursorCacheSwitch on(true);
  scfa::gal::WindowsCursor cursor(&IsRgba);
  auto image = std::make_shared<FakeCursorTexture>(0xFF0000FFU);
  constexpr DWORD kPastTheNextRead = 1100U;

  for (const int size : {80, 48, 32}) {
    user.SetPointerSize(static_cast<DWORD>(size));
    ::Sleep(kPastTheNextRead);
    Show(cursor, image);
    EXPECT_EQ(CurrentCursor().width, scfa::gal::CursorSizeOnDisplay(size, ::GetDpiForSystem())) << size;
  }
  cursor.Destroy();
}

TEST(
  GalWindowsCursor,
  PointerHasTheWantedSizeAndItsHotspotMovesWithIt
)
{
  const CursorCacheSwitch on(true);
  scfa::gal::WindowsCursor cursor(&IsRgba);
  auto image = std::make_shared<FakeCursorTexture>(0xFF0000FFU);

  const auto expect = [&](const int wanted, const LONG size, const DWORD x, const DWORD y) {
    const CursorSizeSwitch wantedSize(wanted);
    Show(cursor, image, 16, 4);
    const ShownCursor shown = CurrentCursor();
    EXPECT_EQ(shown.width, size) << wanted;
    EXPECT_EQ(shown.height, size) << wanted;
    EXPECT_EQ(shown.hotspotX, x) << wanted;
    EXPECT_EQ(shown.hotspotY, y) << wanted;
  };
  expect(32, 32, 16, 4);
  expect(48, 48, 24, 6);
  expect(256, 256, 128, 32);
  expect(1000, 256, 128, 32);
  expect(5, 32, 16, 4);
  EXPECT_EQ(image->locks, 3); // one picture for each size, kept
  cursor.Destroy();
}

TEST(
  GalWindowsCursor,
  LargestPointerIsFilledToItsCorners
)
{
  const std::vector<std::uint32_t> source(32U * 32U, 0x80FF00FFU);
  std::vector<std::uint32_t> scaled(256U * 256U);
  scfa::gal::ScaleCursorPixels(source.data(), 256, scaled.data());
  EXPECT_EQ(scaled[0], 0x80FF00FFU);
  EXPECT_EQ(scaled[256U * 256U - 1U], 0x80FF00FFU);
}

TEST(
  GalWindowsCursor,
  LargerPointerKeepsItsColoursAtTheEdge
)
{
  // The left half solid blue, the right half see-through with a white colour that must not show.
  std::vector<std::uint32_t> source(32U * 32U, 0x00FFFFFFU);
  for (std::size_t y = 0; y < 32U; ++y) {
    for (std::size_t x = 0; x < 16U; ++x) {
      source[y * 32U + x] = 0xFF0000FFU;
    }
  }
  std::vector<std::uint32_t> same(source.size());
  scfa::gal::ScaleCursorPixels(source.data(), 32, same.data());
  EXPECT_EQ(same, source);

  std::vector<std::uint32_t> scaled(64U * 64U);
  scfa::gal::ScaleCursorPixels(source.data(), 64, scaled.data());
  for (std::size_t y = 0; y < 64U; ++y) {
    EXPECT_EQ(scaled[y * 64U], 0xFF0000FFU);
    EXPECT_EQ(scaled[y * 64U + 30U], 0xFF0000FFU);
    EXPECT_EQ(scaled[y * 64U + 31U], 0xBF0000FFU); // the edge: less alpha, the same blue
    EXPECT_EQ(scaled[y * 64U + 32U], 0x400000FFU);
    EXPECT_EQ(scaled[y * 64U + 33U], 0U);
    EXPECT_EQ(scaled[y * 64U + 63U], 0U);
  }
}

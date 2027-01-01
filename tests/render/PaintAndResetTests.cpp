// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later

// What the game's own paint does with a device that wants a reset (Direct3D 9 after a change of the display, a swap
// chain that has to be made again), and with a reset that fails: `CD3DDevice::Paint` on a graphics device in main
// memory (tests/gal/RecordingDevice.h), into a view that only writes down what it is asked. SDL's dummy driver: no
// window is shown.

#include <gtest/gtest.h>

#include <memory>
#include <string>
#include <vector>

#include <SDL3/SDL.h>

#include "../gal/RecordingDevice.h"

#include "moho/render/WRenViewport.h"
#include "moho/render/d3d/CD3DDevice.h"
#include "platform/Window.h"
#include "scfa/gal/DisplayPace.h"
#include "scfa/gal/Error.hpp"

namespace
{
  using Calls = std::vector<std::string>;
  using Readiness = moho::CD3DDevice::Readiness;

  class ListeningView final : public moho::WRenViewport
  {
  public:
    explicit ListeningView(
      Calls& calls
    )
      : WRenViewport(nullptr, "paint test", ShellSize(64, 64), false)
      , mCalls(calls)
    {}

    void D3DWindowOnDeviceInit(
      bool
    ) override
    {
      mCalls.push_back(makeFails ? "make fails" : "make");
      if (makeFails) {
        throw scfa::gal::Error("DeviceD3D12.cpp", 1, "no memory for a target");
      }
    }

    void D3DWindowOnDeviceRender() override
    {
      mCalls.push_back("draw");
    }

    void D3DWindowOnDeviceExit(
      bool
    ) override
    {
      mCalls.push_back("let go");
    }

    bool makeFails = false;

  private:
    Calls& mCalls;
  };

  class PaintAndReset : public testing::Test
  {
  protected:
    void SetUp() override
    {
      ASSERT_TRUE(SDL_SetHintWithPriority(SDL_HINT_VIDEO_DRIVER, "dummy", SDL_HINT_OVERRIDE));
      ASSERT_TRUE(platform::window::Init()) << SDL_GetError();
      view = std::make_unique<ListeningView>(calls);

      device = new scfa::gal::recording::RecordingDevice();
      scfa::gal::Device::Install(device);
      device->onPresent = [this] {
        calls.push_back("show");
      };
      device->onReset = [this](scfa::gal::DeviceContext&) {
        calls.push_back(resetFails ? "reset fails" : "reset");
        if (resetFails) {
          throw scfa::gal::Error("DeviceD3D9.cpp", 866, "the device can't be reset");
        }
        device->cooperativeLevel = 0;
      };

      renderer.mViewport = view.get();
      renderer.mReadiness = Readiness::Ready;
      scfa::gal::gShownScene.world = true; // a match, which shows a picture when the next frame starts
      (void)Paint();                       // one waits, whatever the test before this one left
    }

    void TearDown() override
    {
      scfa::gal::gShownScene = {};
      renderer.mViewport = nullptr;
      renderer.mReadiness = Readiness::None;
      scfa::gal::Device::DestroyInstance();
      view.reset();
      platform::window::Shutdown();
    }

    /**
     * What one paint of the window calls, in order.
     */
    Calls Paint()
    {
      calls.clear();
      renderer.Paint();
      return calls;
    }

    moho::CD3DDevice& renderer = *moho::D3D_GetDevice();
    scfa::gal::recording::RecordingDevice* device = nullptr; // Device's instance owns it
    std::unique_ptr<ListeningView> view;
    Calls calls;
    bool resetFails = false;
  };
} // namespace

TEST_F(
  PaintAndReset,
  AReadyDeviceShowsAndDraws
)
{
  EXPECT_EQ(Paint(), (Calls{"show", "draw"}));
  EXPECT_EQ(Paint(), (Calls{"show", "draw"}));
}

TEST_F(
  PaintAndReset,
  ALostDeviceIsLeftAlone
)
{
  device->cooperativeLevel = 2;
  EXPECT_TRUE(renderer.TakesTextures());
  EXPECT_EQ(Paint(), Calls{});
  EXPECT_EQ(renderer.mReadiness, Readiness::Ready);
  EXPECT_FALSE(renderer.TakesTextures());

  device->cooperativeLevel = 0;
  EXPECT_EQ(Paint(), (Calls{"show", "draw"}));
  EXPECT_TRUE(renderer.TakesTextures());
}

TEST_F(
  PaintAndReset,
  AResetTakesThePictureThatWaited
)
{
  device->cooperativeLevel = 1;
  EXPECT_EQ(Paint(), (Calls{"let go", "reset", "make", "draw"}));
  EXPECT_EQ(Paint(), (Calls{"show", "draw"}));
}

TEST_F(
  PaintAndReset,
  AFailedResetEndsTheFrameAndTheNextOneTriesAgain
)
{
  device->cooperativeLevel = 1;
  resetFails = true;
  EXPECT_EQ(Paint(), (Calls{"let go", "reset fails"}));
  EXPECT_EQ(Paint(), (Calls{"let go", "reset fails"})) << "one try a frame";

  device->cooperativeLevel = 2;
  EXPECT_EQ(Paint(), Calls{}) << "lost once more: nothing to try yet";

  device->cooperativeLevel = 1;
  resetFails = false;
  EXPECT_EQ(Paint(), (Calls{"let go", "reset", "make", "draw"}));
  EXPECT_EQ(Paint(), (Calls{"show", "draw"}));
}

/**
 * The device is back, and what belongs to the window can't be made: it asks for no reset any more.
 */
TEST_F(
  PaintAndReset,
  ADeviceWhoseViewCouldNotBeMadeIsResetOnceMore
)
{
  device->cooperativeLevel = 1;
  view->makeFails = true;
  EXPECT_EQ(Paint(), (Calls{"let go", "reset", "make fails"}));
  EXPECT_EQ(Paint(), (Calls{"let go", "reset", "make fails"}));
  EXPECT_TRUE(renderer.RebindFailed());
  EXPECT_FALSE(renderer.TakesTextures());

  view->makeFails = false;
  EXPECT_EQ(Paint(), (Calls{"let go", "reset", "make", "draw"}));
  EXPECT_EQ(Paint(), (Calls{"show", "draw"}));
}

/**
 * A change of the resolution or of the anti-aliasing binds the device outside a frame. A device that doesn't ask for a
 * reset afterwards had none left to draw with, and the picture stood still for good.
 */
TEST_F(
  PaintAndReset,
  AFailedResetOutsideAFrameIsMadeGoodByTheNextOne
)
{
  resetFails = true;
  EXPECT_FALSE(renderer.InitContext(device->GetDeviceContext()));
  EXPECT_EQ(renderer.mReadiness, Readiness::Failed);
  EXPECT_TRUE(renderer.RebindFailed()) << "the window's size waits for a device (APP_DeviceUnbound)";

  EXPECT_EQ(Paint(), (Calls{"let go", "reset fails"}));
  resetFails = false;
  EXPECT_EQ(Paint(), (Calls{"let go", "reset", "make", "draw"}));
  EXPECT_EQ(renderer.mReadiness, Readiness::Ready);
  EXPECT_FALSE(renderer.RebindFailed());
}

/**
 * The main loop asks for the last picture before it takes the messages (D3D_BeginFrame), and Paint must not show it
 * a second time.
 */
TEST_F(
  PaintAndReset,
  APictureShownBeforeTheMessagesIsNotShownAgain
)
{
  (void)Paint();
  calls.clear();
  EXPECT_TRUE(renderer.BeginPicture(true));
  EXPECT_EQ(calls, Calls{"show"});
  EXPECT_EQ(Paint(), Calls{"draw"});
}

TEST_F(
  PaintAndReset,
  AMenusPictureIsShownAsSoonAsItIsDrawn
)
{
  device->GetDeviceContext()->mVSync = true;
  (void)Paint();
  scfa::gal::gShownScene.world = false;
  EXPECT_EQ(Paint(), (Calls{"show", "draw", "show"})) << "the match's last picture, then the menu's own";
  EXPECT_EQ(Paint(), (Calls{"draw", "show"}));

  device->cooperativeLevel = 1;
  resetFails = true;
  EXPECT_EQ(Paint(), (Calls{"let go", "reset fails"}));
  calls.clear();
  EXPECT_FALSE(renderer.BeginPicture(false)) << "nothing to wait for";
  EXPECT_EQ(calls, Calls{});
  resetFails = false;
  EXPECT_EQ(Paint(), (Calls{"let go", "reset", "make", "draw", "show"}));

  scfa::gal::gShownScene.world = true;
  EXPECT_EQ(Paint(), Calls{"draw"});
  EXPECT_EQ(Paint(), (Calls{"show", "draw"}));
}

TEST_F(
  PaintAndReset,
  APictureDrawnAfterAResetIsShown
)
{
  device->GetDeviceContext()->mVSync = true;
  scfa::gal::gShownScene.world = false;
  (void)Paint();
  // As a new size of the window or a switch of vertical sync does it (APP_BindDevice).
  const auto bind = [this] {
    renderer.Clear();
    EXPECT_TRUE(renderer.InitContext(device->GetDeviceContext()));
  };
  bind();
  EXPECT_EQ(Paint(), (Calls{"draw", "show"})) << "a menu's, at once";
  bind();
  bind();
  EXPECT_EQ(Paint(), (Calls{"draw", "show"}));

  scfa::gal::gShownScene.world = true;
  bind();
  EXPECT_EQ(Paint(), Calls{"draw"}) << "a match's, when the next frame starts";
  EXPECT_EQ(Paint(), (Calls{"show", "draw"}));
  bind();
  EXPECT_EQ(Paint(), Calls{"draw"}) << "the one that waited is gone";
}

/**
 * Direct3D 12 without vertical sync: the draw thread has shown the picture already, and the device is still to take the
 * outcome. That holds after a reset too.
 */
TEST_F(
  PaintAndReset,
  APictureShownAheadIsNotLostToAReset
)
{
  (void)Paint();
  device->showsAhead = true;
  EXPECT_EQ(Paint(), (Calls{"show", "draw"}));
  renderer.Clear();
  EXPECT_TRUE(renderer.InitContext(device->GetDeviceContext()));
  EXPECT_EQ(Paint(), (Calls{"show", "draw"})) << "takes the outcome";
  EXPECT_EQ(Paint(), (Calls{"show", "draw"}));
}

/**
 * `ren_FramesAhead` 3, and a game without vertical sync: every picture is shown when the next one is drawn.
 */
TEST_F(
  PaintAndReset,
  AMenusPictureWaitsForTheNextFrameTheOriginalWay
)
{
  scfa::gal::gShownScene.world = false;
  (void)Paint();
  EXPECT_EQ(Paint(), (Calls{"show", "draw"})) << "no vertical sync";

  device->GetDeviceContext()->mVSync = true;
  scfa::gal::gFramesAhead = 3;
  calls.clear();
  renderer.BeginFrame(true);
  EXPECT_EQ(calls, Calls{}) << "shown behind the messages";
  EXPECT_EQ(Paint(), (Calls{"show", "draw"}));
  scfa::gal::gFramesAhead = 0;
}

TEST_F(
  PaintAndReset,
  AFrameThatCouldNotBeginIsNotTriedASecondTime
)
{
  device->cooperativeLevel = 1;
  resetFails = true;
  calls.clear();
  renderer.BeginFrame(true);
  EXPECT_EQ(calls, (Calls{"let go", "reset fails"}));
  EXPECT_EQ(Paint(), Calls{}) << "the frame has had its try";

  calls.clear();
  renderer.BeginFrame(true);
  EXPECT_EQ(calls, Calls{}) << "a device without a picture is Paint's to make good";
  EXPECT_EQ(Paint(), (Calls{"let go", "reset fails"}));

  resetFails = false;
  renderer.BeginFrame(true);
  EXPECT_EQ(Paint(), (Calls{"let go", "reset", "make", "draw"}));
}

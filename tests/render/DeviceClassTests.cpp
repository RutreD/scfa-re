// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The class of a device and what its new profiles start on (src/moho/render/DeviceClass.cpp, issue #666). No device and
// no Lua.

#include <algorithm>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>
#include <gtest/gtest.h>

#include "moho/render/DeviceClass.h"

using moho::render::ClassifyDevice;
using moho::render::ClassifyGpu;
using moho::render::ClassOfOlderProfile;
using moho::render::DeviceClass;
using moho::render::DeviceClassFromKey;
using moho::render::DeviceClassKey;
using moho::render::DeviceFacts;
using moho::render::DeviceVerdict;
using moho::render::GpuFacts;
using moho::render::InVisualPresets;
using moho::render::SetsUpRayTracing;
using moho::render::StartingOptionCount;
using moho::render::FormerStartingStateKeys;
using moho::render::StartingOptionKey;
using moho::render::StartingPreset;
using moho::render::StartingStateKey;
using moho::render::VisualPreset;

namespace
{
  constexpr std::uint64_t kMiB = 1024ULL * 1024ULL;
  constexpr bool kPhone = true;
  constexpr bool kComputer = false;

  struct Device
  {
    DeviceFacts facts;
    GpuFacts gpu;
  };

  Device Computer(
    const bool integrated,
    const std::uint64_t videoMiB,
    const int processors,
    const std::uint64_t memoryMiB
  )
  {
    Device device;
    device.gpu.known = true;
    device.gpu.integrated = integrated;
    device.gpu.dedicatedVideoMemory = videoMiB * kMiB;
    device.facts.processors = processors;
    device.facts.memory = memoryMiB * kMiB;
    return device;
  }

  Device Phone()
  {
    Device phone = Computer(true, 0, 8, 11 * 1024);
    phone.gpu.battery = true;
    phone.gpu.tracesRays = true;
    phone.facts.handheld = true;
    return phone;
  }

  DeviceVerdict Classify(
    const Device& device,
    const int forced = -1
  )
  {
    return ClassifyDevice(device.facts, device.gpu, ClassifyGpu(device.gpu, -1), forced);
  }

  TEST(
    DeviceClass,
    APhoneIsLowWhateverItHas
  )
  {
    EXPECT_EQ(Classify(Phone()).deviceClass, DeviceClass::Low);
    EXPECT_EQ(Classify(Phone()).reason, "phone or tablet");
    Device unknown; // before its graphics driver answers
    unknown.facts.handheld = true;
    EXPECT_EQ(Classify(unknown).deviceClass, DeviceClass::Low);
  }

  TEST(
    DeviceClass,
    OnlyTheLowClassGoesWithoutRayTracing
  )
  {
    // Asked before the graphics card is known: a phone is Low by then, a computer isn't.
    Device phone;
    phone.facts.handheld = true;
    EXPECT_FALSE(SetsUpRayTracing(Classify(phone).deviceClass));
    EXPECT_TRUE(SetsUpRayTracing(Classify(phone, static_cast<int>(DeviceClass::Medium)).deviceClass)); // /deviceclass
    EXPECT_TRUE(SetsUpRayTracing(Classify(Device{}).deviceClass));
    EXPECT_TRUE(SetsUpRayTracing(DeviceClass::High));
  }

  TEST(
    DeviceClass,
    IntegratedGraphicsAreLowBesideFewProcessorsOrLittleMemory
  )
  {
    EXPECT_EQ(Classify(Computer(true, 128, 4, 16384)).deviceClass, DeviceClass::Low);
    EXPECT_EQ(Classify(Computer(true, 128, 4, 16384)).reason, "integrated, 4 processors");
    EXPECT_EQ(Classify(Computer(true, 128, 8, 4096)).deviceClass, DeviceClass::Low);
    EXPECT_EQ(Classify(Computer(true, 128, 8, 4096)).reason, "integrated, 4096 MiB of memory");

    EXPECT_EQ(Classify(Computer(true, 128, 5, 16384)).deviceClass, DeviceClass::Medium);
    EXPECT_EQ(Classify(Computer(true, 2048, 8, 5980)).deviceClass, DeviceClass::Medium); // 8 GiB, 2 for the graphics
    EXPECT_EQ(Classify(Computer(true, 128, 8, 16384)).reason, "integrated");
    EXPECT_EQ(Classify(Computer(true, 128, 0, 0)).deviceClass, DeviceClass::Medium); // the system couldn't say
  }

  /**
   * Mesa's llvmpipe on a notebook whose card has no Vulkan driver, and WARP in a virtual machine: neither is a card,
   * whatever memory it says it has, how many processors there are or whether the computer runs on a battery.
   */
  TEST(
    DeviceClass,
    AComputerWhoseProcessorDrawsIsTheLowest
  )
  {
    Device notebook = Computer(false, 3917, 2, 3917);
    notebook.gpu.software = true;
    notebook.gpu.battery = true;
    EXPECT_EQ(Classify(notebook).deviceClass, DeviceClass::Lowest);
    EXPECT_EQ(Classify(notebook).reason, "the processor draws, no graphics card has a driver");
    Device virtualMachine = Computer(true, 0, 16, 65536);
    virtualMachine.gpu.software = true;
    EXPECT_EQ(Classify(virtualMachine).deviceClass, DeviceClass::Lowest);
    EXPECT_EQ(Classify(virtualMachine, static_cast<int>(DeviceClass::Medium)).deviceClass, DeviceClass::Medium);
    // ren_LowPowerGpu 0 says that the card isn't weak.
    EXPECT_EQ(
      ClassifyDevice(notebook.facts, notebook.gpu, ClassifyGpu(notebook.gpu, 0), -1).deviceClass, DeviceClass::High
    );
    // Its profile from before the classes holds what the player had: nothing changes.
    EXPECT_EQ(ClassOfOlderProfile(notebook.facts, notebook.gpu, ClassifyGpu(notebook.gpu, -1)), DeviceClass::Lowest);

    // The emulator of a phone has a software renderer too, and is there to show the phone.
    Device emulator = Phone();
    emulator.gpu.tracesRays = false;
    emulator.gpu.software = true;
    EXPECT_EQ(Classify(emulator).reason, "phone or tablet, no ray tracing hardware");
  }

  TEST(
    DeviceClass,
    TheProcessorDrawsAQuarterOfTheWindowOnTheOriginalPreset
  )
  {
    EXPECT_STREQ(StartingStateKey("render_scale", DeviceClass::Lowest, kComputer), "50");
    EXPECT_STREQ(StartingStateKey("fps_limit", DeviceClass::Lowest, kComputer), "fps30");
    EXPECT_EQ(StartingPreset(DeviceClass::Lowest, kComputer), VisualPreset::Original);
    // The rest as a phone's, and every other class is the same on both.
    for (std::size_t i = 0; i < StartingOptionCount(); ++i) {
      const std::string_view option = StartingOptionKey(i);
      if (option != "render_scale" && option != "fps_limit") {
        EXPECT_STREQ(
          StartingStateKey(option, DeviceClass::Lowest, kComputer),
          StartingStateKey(option, DeviceClass::Lowest, kPhone)
        ) << option;
      }
      for (const DeviceClass deviceClass : {DeviceClass::Low, DeviceClass::Medium, DeviceClass::High}) {
        EXPECT_STREQ(StartingStateKey(option, deviceClass, kComputer), StartingStateKey(option, deviceClass, kPhone))
          << option;
      }
    }
  }

  TEST(
    DeviceClass,
    OtherwiseTheGraphicsCardDecidesAsBefore
  )
  {
    EXPECT_EQ(Classify(Computer(false, 8192, 16, 32768)).deviceClass, DeviceClass::High);
    EXPECT_EQ(Classify(Computer(false, 8192, 16, 32768)).reason, "");
    EXPECT_EQ(Classify(Computer(false, 2048, 16, 32768)).deviceClass, DeviceClass::Medium);
    EXPECT_EQ(Classify(Computer(false, 2048, 16, 32768)).reason, "2048 MiB of video memory");
    EXPECT_EQ(Classify(Computer(false, 2048, 2, 2048)).deviceClass, DeviceClass::Medium); // a card of its own
    Device laptop = Computer(false, 8192, 16, 32768);
    laptop.gpu.battery = true;
    EXPECT_EQ(Classify(laptop).deviceClass, DeviceClass::Medium);
    EXPECT_EQ(Classify(laptop).reason, "battery");
    EXPECT_EQ(Classify(Device{}).deviceClass, DeviceClass::High); // no device answered yet
  }

  TEST(
    DeviceClass,
    TheSwitchForcesAnyClass
  )
  {
    EXPECT_EQ(Classify(Computer(false, 8192, 16, 32768), 0).deviceClass, DeviceClass::Lowest);
    EXPECT_EQ(Classify(Phone(), 2).deviceClass, DeviceClass::Medium);
    EXPECT_EQ(Classify(Phone(), 3).deviceClass, DeviceClass::High);
    EXPECT_EQ(Classify(Phone(), 3).reason, "ren_DeviceClass");
    EXPECT_EQ(Classify(Phone(), 4).deviceClass, DeviceClass::Low); // no such class: the device decides
  }

  TEST(
    DeviceClass,
    AnOlderProfileMovesOnAPhoneOnly
  )
  {
    const auto older = [](const Device& device) {
      return ClassOfOlderProfile(device.facts, device.gpu, ClassifyGpu(device.gpu, -1));
    };
    EXPECT_EQ(older(Phone()), DeviceClass::Medium);
    for (const Device& computer :
         {Computer(true, 128, 4, 4096), Computer(true, 128, 8, 16384), Computer(false, 8192, 16, 32768)}) {
      EXPECT_EQ(older(computer), Classify(computer).deviceClass);
    }
  }

  TEST(
    DeviceClass,
    AKeyIsWhatTheProfileAndTheSwitchHold
  )
  {
    for (const DeviceClass deviceClass :
         {DeviceClass::Lowest, DeviceClass::Low, DeviceClass::Medium, DeviceClass::High}) {
      DeviceClass read = DeviceClass::Medium;
      EXPECT_TRUE(DeviceClassFromKey(DeviceClassKey(deviceClass), read));
      EXPECT_EQ(read, deviceClass);
    }
    DeviceClass untouched = DeviceClass::Medium;
    EXPECT_FALSE(DeviceClassFromKey("", untouched));
    EXPECT_FALSE(DeviceClassFromKey("ultra", untouched));
    EXPECT_EQ(untouched, DeviceClass::Medium);
  }

  TEST(
    DeviceClass,
    EveryGraphicsChipStartsOnBalanced
  )
  {
    EXPECT_EQ(StartingPreset(DeviceClass::Lowest, kPhone), VisualPreset::Balanced);
    for (const bool handheld : {kPhone, kComputer}) {
      EXPECT_EQ(StartingPreset(DeviceClass::Low, handheld), VisualPreset::Balanced);
      EXPECT_EQ(StartingPreset(DeviceClass::Medium, handheld), VisualPreset::Balanced);
      EXPECT_EQ(StartingPreset(DeviceClass::High, handheld), VisualPreset::Balanced);
    }
  }

  TEST(
    DeviceClass,
    APhoneWithoutRayTracingHardwareIsTheLowest
  )
  {
    Device weak = Phone();
    weak.gpu.tracesRays = false;
    EXPECT_EQ(Classify(weak).deviceClass, DeviceClass::Lowest);
    EXPECT_EQ(Classify(weak).reason, "phone or tablet, no ray tracing hardware");
    EXPECT_FALSE(SetsUpRayTracing(DeviceClass::Lowest));
    EXPECT_EQ(Classify(Computer(true, 128, 4, 4096)).deviceClass, DeviceClass::Low); // a computer's chip never is

    // It draws as little as the Low class, on the game's own Low settings; the Low class keeps FAF's defaults.
    for (const char* const option : {"render_scale", "fps_limit", "scfa_menu_battle", "mainmenu_bgmovie"}) {
      EXPECT_STREQ(
        StartingStateKey(option, DeviceClass::Lowest, kPhone), StartingStateKey(option, DeviceClass::Low, kPhone)
      ) << option;
    }
    for (const char* const option :
         {"fidelity_presets", "fidelity", "shadow_quality", "texture_level", "level_of_detail", "render_skydome"}) {
      EXPECT_STRNE(
        StartingStateKey(option, DeviceClass::Lowest, kPhone), StartingStateKey(option, DeviceClass::Low, kPhone)
      ) << option;
    }
    for (const char* const option : {"fidelity_presets", "shadow_quality", "level_of_detail", "render_skydome"}) {
      EXPECT_STREQ(
        StartingStateKey(option, DeviceClass::Low, kPhone), StartingStateKey(option, DeviceClass::Medium, kPhone)
      ) << option;
    }
    // A computer draws the ground and water with the High shaders and whole textures, a phone with FAF's Medium ones.
    EXPECT_STREQ(StartingStateKey("fidelity", DeviceClass::Low, kPhone), "1");
    EXPECT_STREQ(StartingStateKey("fidelity", DeviceClass::Medium, kComputer), "2");
    EXPECT_STREQ(StartingStateKey("texture_level", DeviceClass::Low, kPhone), "1");
    EXPECT_STREQ(StartingStateKey("texture_level", DeviceClass::Medium, kComputer), "0");
    EXPECT_STREQ(StartingStateKey("texture_level", DeviceClass::Lowest, kPhone), "2"); // the mip levels left out
  }

  TEST(
    DeviceClass,
    ALowDeviceDrawsLessAndOthersStartAsBefore
  )
  {
    EXPECT_STREQ(StartingStateKey("render_scale", DeviceClass::Low, kPhone), "0");
    EXPECT_STREQ(StartingStateKey("render_scale", DeviceClass::Medium, kComputer), "-1"); // Default: at least Full HD
    EXPECT_STREQ(StartingStateKey("render_scale", DeviceClass::High, kComputer), "-1");
    EXPECT_STREQ(StartingStateKey("render_scale_highest", DeviceClass::Low, kPhone), "0"); // about 1.5 million pixels
    EXPECT_STREQ(StartingStateKey("render_scale_highest", DeviceClass::High, kComputer), "100");
    EXPECT_STREQ(StartingStateKey("fps_limit", DeviceClass::Low, kPhone), "fps60");
    EXPECT_STREQ(StartingStateKey("scfa_menu_battle", DeviceClass::Low, kPhone), "false");
    EXPECT_STREQ(StartingStateKey("mainmenu_bgmovie", DeviceClass::Low, kPhone), "false");
    ASSERT_EQ(StartingOptionCount(), 11U);
    for (std::size_t i = 0; i < StartingOptionCount(); ++i) {
      const std::string_view option = StartingOptionKey(i);
      EXPECT_STREQ(
        StartingStateKey(option, DeviceClass::Medium, kComputer), StartingStateKey(option, DeviceClass::High, kComputer)
      ) << option;
      EXPECT_FALSE(InVisualPresets(option)) << option; // the preset decides those
    }
    EXPECT_EQ(StartingStateKey("frametime", DeviceClass::Low, kPhone), nullptr);
    EXPECT_EQ(StartingOptionKey(StartingOptionCount()), "");
  }

  /**
   * What the releases started a new profile on. A profile holds it to this day, and it is no choice of the player's:
   * each value is still the class's start, or FormerStartingStateKeys knows it. A release that changes a start adds its
   * rows.
   */
  TEST(
    DeviceClass,
    EveryStartOfAReleaseIsStillKnown
  )
  {
    struct Released
    {
      const char* option;
      const char* keys[3]; // Low, Medium, High: Lowest came later
    };
    constexpr Released k2026_12_004[] = {
      {"render_scale", {"0", "100", "100"}},
      {"fps_limit", {"fps60", "off", "off"}},
      {"scfa_menu_battle", {"false", "true", "true"}},
      {"mainmenu_bgmovie", {"false", "true", "true"}},
      {"fidelity", {"1", "1", "1"}}, // these two also in 2026.12.005
      {"texture_level", {"1", "1", "1"}},
    };
    constexpr DeviceClass kClasses[] = {DeviceClass::Low, DeviceClass::Medium, DeviceClass::High};
    for (const Released& released : k2026_12_004) {
      for (std::size_t index = 0; index < std::size(kClasses); ++index) {
        std::vector<std::string_view> known = FormerStartingStateKeys(released.option, kClasses[index]);
        known.emplace_back(StartingStateKey(released.option, kClasses[index], kComputer));
        EXPECT_NE(std::ranges::find(known, std::string_view(released.keys[index])), known.end())
          << released.option << " started on " << released.keys[index] << " in class " << index;
      }
    }
  }
} // namespace

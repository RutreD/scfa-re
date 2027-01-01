// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The sound's mute reasons (moho::SND_MuteFor): the game's own mute while minimized and the map editor's while its
// window isn't in front. The engines' "Global" volume is saved and silenced once when the first reason starts and given
// back once when the last ends, so one reason's zero is never saved as the volume to give back.

#include <chrono>

#include <gtest/gtest.h>

#include "moho/audio/AudioEngine.h"

namespace
{
  TEST(
    SoundMute,
    TwoReasonsSaveAndGiveBackTheVolumeOnce
  )
  {
    ASSERT_EQ(moho::SND_MuteReasons(), 0u);
    const std::uint32_t start = moho::SND_MuteTransitions();

    moho::SND_MuteFor(moho::kSndMuteUnfocused, true); // the editor's window left the front: silenced
    EXPECT_EQ(moho::SND_MuteTransitions(), start + 1);
    moho::SND_Mute(true); // then minimized: already silent, the saved volume untouched
    EXPECT_EQ(moho::SND_MuteTransitions(), start + 1);
    EXPECT_EQ(moho::SND_MuteReasons(), moho::kSndMuteUnfocused | moho::kSndMuteMinimized);

    moho::SND_Mute(false); // restored but still not in front: stays silent
    EXPECT_EQ(moho::SND_MuteTransitions(), start + 1);
    EXPECT_EQ(moho::SND_MuteReasons(), moho::kSndMuteUnfocused);

    moho::SND_MuteFor(moho::kSndMuteUnfocused, false); // in front again: the volume given back
    EXPECT_EQ(moho::SND_MuteTransitions(), start + 2);
    EXPECT_EQ(moho::SND_MuteReasons(), 0u);
  }

  TEST(
    SoundMute,
    TheSameReasonTwiceIsOneChange
  )
  {
    const std::uint32_t start = moho::SND_MuteTransitions();
    moho::SND_MuteFor(moho::kSndMuteUnfocused, true);
    moho::SND_MuteFor(moho::kSndMuteUnfocused, true);
    EXPECT_EQ(moho::SND_MuteTransitions(), start + 1);
    moho::SND_MuteFor(moho::kSndMuteUnfocused, false);
    moho::SND_MuteFor(moho::kSndMuteUnfocused, false);
    EXPECT_EQ(moho::SND_MuteTransitions(), start + 2);
    EXPECT_EQ(moho::SND_MuteReasons(), 0u);
  }

  /**
   * A match found while minimized (moho::SND_LiftMute): the sound comes on for the alert and goes silent again once
   * the time is over, the minimized reason held throughout.
   */
  TEST(
    SoundMute,
    ALiftPlaysThroughTheMuteAndEnds
  )
  {
    using namespace std::chrono_literals;
    const auto t0 = std::chrono::steady_clock::now();
    moho::SND_Mute(true);
    ASSERT_TRUE(moho::SND_MuteApplied());
    const std::uint32_t start = moho::SND_MuteTransitions();

    moho::SND_LiftMute(4.0f, t0);
    EXPECT_FALSE(moho::SND_MuteApplied());
    EXPECT_EQ(moho::SND_MuteTransitions(), start + 1);
    EXPECT_EQ(moho::SND_MuteReasons(), moho::kSndMuteMinimized);

    moho::SND_LiftMute(1.0f, t0 + 1s); // a shorter second lift doesn't end the first one early
    moho::SND_UpdateMute(t0 + 3s);
    EXPECT_FALSE(moho::SND_MuteApplied());

    moho::SND_UpdateMute(t0 + 5s); // over, still minimized: silent again
    EXPECT_TRUE(moho::SND_MuteApplied());
    EXPECT_EQ(moho::SND_MuteTransitions(), start + 2);

    moho::SND_Mute(false);
    EXPECT_FALSE(moho::SND_MuteApplied());
    EXPECT_EQ(moho::SND_MuteTransitions(), start + 3);
  }

  /**
   * A lift with nothing muting changes nothing; a minimize during it waits for its end.
   */
  TEST(
    SoundMute,
    AMinimizeDuringALiftWaitsForItsEnd
  )
  {
    using namespace std::chrono_literals;
    const auto t0 = std::chrono::steady_clock::now(); // the first test's lift ended at its last SND_UpdateMute
    ASSERT_EQ(moho::SND_MuteReasons(), 0u);
    const std::uint32_t start = moho::SND_MuteTransitions();
    moho::SND_LiftMute(4.0f, t0);
    EXPECT_EQ(moho::SND_MuteTransitions(), start);

    moho::SND_MuteFor(moho::kSndMuteMinimized, true);
    moho::SND_UpdateMute(t0 + 2s);
    EXPECT_FALSE(moho::SND_MuteApplied());
    moho::SND_UpdateMute(t0 + 4s);
    EXPECT_TRUE(moho::SND_MuteApplied());
    moho::SND_Mute(false);
    EXPECT_EQ(moho::SND_MuteTransitions(), start + 2);
  }
} // namespace

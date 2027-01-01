// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: an effect makes its textures and names at their first use, once, and what a
// script then reads or sets is what an effect that made them at once would give (sim_EffectInputsOnDemand).

#include <gtest/gtest.h>

#include "moho/effects/rendering/CEffectImpl.h"
#include "moho/resource/CParticleTexture.h"

namespace
{
  class TestEffect : public moho::CEffectImpl
  {
  public:
    TestEffect()
    {
      LeaveInputs();
    }

    int mMade = 0;

  protected:
    void MakeInputs() override
    {
      moho::CEffectImpl::MakeInputs();
      ++mMade;
      mParticleTextures.resize(2, nullptr);
      mStrings.resize(2, fa::string{});
      OnInit(0, "/textures/first.dds");
      OnInit(1, "");
    }
  };

  TEST(
    EffectInputs,
    AreMadeOnceAtTheFirstUse
  )
  {
    TestEffect effect;
    EXPECT_EQ(effect.mMade, 0);
    EXPECT_EQ(effect.mParticleTextures.size(), 0u);
    EXPECT_STREQ(effect.GetStringParam(0)->c_str(), "/textures/first.dds");
    EXPECT_EQ(effect.mMade, 1);
    EXPECT_NE(effect.mParticleTextures[0], nullptr);
    EXPECT_EQ(effect.mParticleTextures[1], nullptr);
    effect.NeedInputs();
    EXPECT_STREQ(effect.GetStringParam(1)->c_str(), "");
    EXPECT_EQ(effect.mMade, 1);
  }

  TEST(
    EffectInputs,
    ATextureSetFirstIsNotOverwritten
  )
  {
    TestEffect effect;
    effect.OnInit(0, "/textures/other.dds");
    EXPECT_EQ(effect.mMade, 1);
    effect.NeedInputs();
    EXPECT_STREQ(effect.GetStringParam(0)->c_str(), "/textures/other.dds");
  }

  TEST(
    EffectInputs,
    AreMadeAtOnceWithTheSwitchOff
  )
  {
    moho::sim_EffectInputsOnDemand = false;
    TestEffect effect;
    moho::sim_EffectInputsOnDemand = true;
    EXPECT_EQ(effect.mMade, 1);
    EXPECT_EQ(effect.mParticleTextures.size(), 2u);
  }
} // namespace

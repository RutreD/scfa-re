// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <string>

/**
 * Added in our engine implementation (`ren_ParticleRampOnce`): a particle's colour is the product of two textures, its
 * picture and its ramp (the colour over its life). Every pixel of a particle reads the ramp at the same place, so the
 * vertex shader reads it, once for each corner, and hands the colour on. It also leaves out the particles whose ramp
 * has come to alpha 0, in the blends where nothing of them shows then: many effects end long before their particles.
 */
namespace moho::particleramp
{
  /**
   * Changes particle.fx so, comments taken out; behind the parts that go by the file's own words (ParticleTrim.h) and
   * before the merged techniques (ParticleMerge.h), which are written from its shaders. False with the text untouched
   * when it isn't written as FAF's is.
   */
  bool AddParticleRamp(std::string& source);
} // namespace moho::particleramp

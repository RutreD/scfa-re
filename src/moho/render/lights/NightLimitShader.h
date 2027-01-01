// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation: how far a light in the dark goes, as HLSL text for every shader that puts lights
// on the ground (GroundOverShader.h, DynamicLightsShader.h, LightLayerShader.h; one of them may include another).
#define SCFA_NIGHT_LIMIT_HLSL                                                                                          \
  R"hlsl(
#ifndef SCFA_NIGHT_LIMIT
#define SCFA_NIGHT_LIMIT
// Ground whose brightest colour is `noon` by day and `now` in the dark: x is how bright a light may make it, y how
// softly it does so, 0 by day. Dark ground goes up to its look at noon, bright ground (sand, snow) a little over half
// way: the whole way made day of the night round a fight and hid the shots over it.
float2 NightLimit(float noon, float now)
{
    float bright = noon * noon / (0.45 * 0.45);
    float part = 0.56 + 0.44 / (1.0 + bright * bright * bright);
    float most = noon * part;
    return float2(most, saturate(2.5 * (1.0 - part)) * saturate(2.5 - 2.5 * now / max(noon, 0.0001)));
}

// A light's own colour, up to a third softer on bright ground: on white it is all that is seen.
float3 NightColour(float3 added, float soft)
{
    return lerp(added, dot(added, float3(0.2126, 0.7152, 0.0722)), soft / 3.0);
}

// How much of `room` a light of brightness `shown` fills. On bright ground it nears the limit slowly, so a strong light
// still falls off from its middle.
float NightFill(float shown, float room, float soft)
{
    float full = shown / max(room, 0.001);
    return room * lerp(1.0 - exp(-full), full / (1.0 + full), soft);
}
#endif
)hlsl"

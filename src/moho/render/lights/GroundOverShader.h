// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "moho/render/lights/NightLimitShader.h"

namespace moho::lights
{
  /**
   * Added in our engine implementation: how a light sits on the lit ground (LightEffectPatch adds it).
   */
  inline constexpr const char* kGroundOverSource = SCFA_NIGHT_LIMIT_HLSL R"HLSL(
float4 dynGround = float4(2.0, 0.7, 1.0, 0.8);   // x: a light's brightness on the ground's colour; y: the share of the room up to white it may fill; z: white (above 1 when the HDR pass maps the frame); w: how much brighter than its lit colour a light may make the ground
float4 dynGroundBright = float4(0, 0, 0, 0);   // x: how fast that share falls on ground that is bright already (0: not), times the square of its brightness; yzw: noon's light on open ground by how far the night has come (0 by day)
float4 dynGroundNoon = float4(0, 0, 0, 0);   // xyz: what the lit ground takes to give its own colour by its look at noon; w: how far that counts (0 by day)

// The lit ground with the lights over it: the light shines on the ground's own colour whatever the map's sun, and fills
// the room between the lit colour and white smoothly, never more than dynGround.y of it, so bright ground does not turn
// white under a flash and the effect's own particle stays visible over it. The room is also held to dynGround.w of the
// lit colour (a floor in deep shadow): a light reads against the scene's own brightness, whatever the exposure. That
// share falls on bright ground, which a light adds little to: sand in the sun stays sand under a fight. By night the
// ground is dark because its light is gone, so there a light may take it up to the look it has in daylight, and adds as
// much light as it adds to that look: added to the dark colour itself, it would be a small part of it. A faint light
// does less of that, so the ground between the lights of a fight stays night. `byDay` is that look, 0 by day.
// Bright ground goes a little over half way to it only (NightLimit).
float3 DynLightsOver(float3 lit, float3 albedo, float3 light, float3 byDay)
{
    float3 added = albedo * light * dynGround.x;
    float litTop = max(lit.x, max(lit.y, lit.z));
    float share = dynGround.w / (1.0 + dynGroundBright.x * litTop * litTop);
    float dayTop = max(byDay.x, max(byDay.y, byDay.z));
    float soft = 0.0;
    if (dayTop > 0.0)
    {
        float2 limit = NightLimit(dayTop, litTop);
        dayTop = limit.x;
        soft = limit.y;
        added = NightColour(added, soft);
    }
    float top = max(added.x, max(added.y, added.z));
    float room = min(dynGround.y * max(dynGround.z - litTop, 0.0), max(share * max(litTop, 0.2), dayTop - litTop));
    float shown = top;
    if (dayTop > litTop)
    {
        float lightAdded = pow(dayTop + top, 2.2) - pow(dayTop, 2.2);
        float asAtNoon = pow(pow(max(litTop, 0.0001), 2.2) + max(lightAdded, 0.0), 1.0 / 2.2) - litTop;
        shown = lerp(top, asAtNoon, top / (top + 0.1));
    }
    float fill = NightFill(shown, room, soft);
    return lit + added * (fill / max(top, 0.0001));
}

// The ground's own colour out of its lit one, for a composite that keeps it to itself. `sun` is the light the map's
// colours add up to, which modern lighting adds up another way: by night, when that sum is small, the division would
// make the ground several times too bright, so there the colour comes from the look the lit ground has at noon.
float3 DynLightsOwnColour(float3 lit, float3 sun)
{
    return lerp(lit / sun, lit * dynGroundNoon.xyz, dynGroundNoon.w);
}

)HLSL";
} // namespace moho::lights

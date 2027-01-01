// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

// Added in our engine implementation.
//
// HLSL: the random numbers of a noise's lattice, for every shader that draws from one. They count in whole floats under
// 2^22, exact however a driver rounds or fuses them. A hash that is not exact gives other numbers whenever the driver
// compiles the shader anew, and what is drawn from it jumps. No integers, so Direct3D 9 builds it too. The pattern
// repeats after 887 cells; cells up to 200,000 away work. A macro, to stand between the raw strings of a shader.
//
// The water has its own copy (ScfaNoiseCorners, WaterShaderCommon.h), which the headless lab reads out of the file.
#define SCFA_EXACT_NOISE_HLSL                                                                                          \
  R"hlsl(
#ifndef SCFA_EXACT_NOISE
#define SCFA_EXACT_NOISE
// x modulo 887, for a whole x under 2^22
float4 ExactWhole(float4 x)
{
    return x - 887.0 * floor((x + 0.5) * (1.0 / 887.0));
}

// A random number, 0 .. 1, for each corner of the cell at a whole `cell`: (0, 0), (1, 0), (0, 1), (1, 1). The 13 keeps
// neighbours along y apart: without it their numbers change slowly in places and show as streaks.
float4 ExactCorners(float2 cell)
{
    float4 c = ExactWhole(cell.xyxy * float4(1.0, 13.0, 1.0, 13.0));
    c.zw += float2(1.0, 13.0);
    float2 x = ExactWhole((c * c).xzxz).xy;
    x = ExactWhole((x * c.xz).xyxy).xy;
    float4 h = x.xyxy + c.yyww;
    return (ExactWhole(h * h + x.xyxy) + 0.5) * (1.0 / 887.0);
}

// The same for the eight corners of a cube: x and y as above, at z in `low` and z + 1 in `high`
void ExactCorners3(float3 cell, out float4 low, out float4 high)
{
    float4 c = ExactWhole(float4(cell, cell.x + 1.0) * float4(1.0, 13.0, 13.0, 1.0));
    float2 x = ExactWhole((c * c).xwxw).xy;
    x = ExactWhole((x * c.xw).xyxy).xy;
    float4 h = x.xyxy + c.y + float4(0.0, 0.0, 13.0, 13.0);
    h = ExactWhole(h * h + x.xyxy) + c.z;
    low = (ExactWhole(h * h + x.xyxy) + 0.5) * (1.0 / 887.0);
    h += 13.0;
    high = (ExactWhole(h * h + x.xyxy) + 0.5) * (1.0 / 887.0);
}
#endif
)hlsl"

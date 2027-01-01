// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// A particle effect of the tests' own, with the shaders and technique names the patches of particle.fx look for: small,
// but every input of a particle moves its picture. The tests of the merged draws (ParticleMerge.h) build on it.
#pragma once

#include <string>

namespace particle_merge
{
  inline constexpr const char* kShaders = R"FX(
float4x4 WorldToProjection;
float4x4 ViewMatrix;
float4x4 InverseViewMatrix;
float4x4 Projection;
float time;
int DragEnabled = 0;
texture ParticleTexture0;
texture ParticleTexture1;
texture BackgroundTexture;
sampler2D BackgroundSampler = sampler_state { Texture = (BackgroundTexture); };
sampler2D ParticleSampler0 = sampler_state { Texture = (ParticleTexture0); AddressU = CLAMP; AddressV = CLAMP; };
sampler2D ParticleSampler1 = sampler_state { Texture = (ParticleTexture1); AddressU = CLAMP; AddressV = CLAMP; };

struct WORLD_OUTPUT {
   float4 mPos  : POSITION; // on the screen
   float2 mTex0 : TEXCOORD0;
   float2 mTex1 : TEXCOORD1;
   float2 mTex2 : TEXCOORD2;
};

float3 Moved(float3 velocity, float3 acceleration, float3 drag, float t, bool dragged)
{
	if (dragged)
		return (drag.z * acceleration - drag.y * velocity) * (exp(-drag.x * t) - 1) + drag.y * acceleration * t;
	return velocity * t + 0.5 * acceleration * t * t;
}

WORLD_OUTPUT WorldVS(float2 Corner : POSITION0, float4 Pos: POSITION1, float2 Size: TEXCOORD0,
	float4 Velocity: TEXCOORD1, float3 Acceleration: TEXCOORD2, float4 inTime : TEXCOORD3,
	float3 inTexOffset : TEXCOORD4, float3 dragCoeff : TEXCOORD5, uniform bool inAnimTexture, uniform bool inFlat)
{
	WORLD_OUTPUT Out = (WORLD_OUTPUT)0;
	float t = time - inTime.x;
	float lifetime = inTime.y;
	float framerate = inTime.z;
	float framesize = inTime.w;
	if( t < lifetime )
	{
		float3 pos = Pos.xyz + Moved(Velocity.xyz, Acceleration, dragCoeff, t, 1 == DragEnabled);
		float rotcos, rotsin;
		sincos(Pos.w + Velocity.w * t, rotsin, rotcos);
		float2 rotatedquad;
		rotatedquad.x = Corner.x * rotcos - Corner.y * rotsin;
		rotatedquad.y = Corner.x * rotsin + Corner.y * rotcos;
		// Billboard the quads.
		if( inFlat )
			pos += float3(rotatedquad.x, 0, rotatedquad.y) * (Size.x + (Size.y * t));
		else
			pos += (rotatedquad.x * InverseViewMatrix[0].xyz + rotatedquad.y * InverseViewMatrix[1].xyz) * (Size.x + (Size.y * t));
		Out.mPos = mul(float4(pos, 1), WorldToProjection);
		Out.mTex0 = (Corner.xy + 1) * 0.5;
		if( inAnimTexture )
		{
			float frame = floor(framerate * t);
			Out.mTex0.x *= framesize;
			Out.mTex0.x += framesize * frame;
			Out.mTex0.y *= inTexOffset.z;
			Out.mTex0.y += inTexOffset.x;
		}
		Out.mTex1 = float2(t / lifetime, inTexOffset.y);
	}
	return Out;
}

WORLD_OUTPUT WorldVSAlign(float2 Corner : POSITION0, float4 Pos: POSITION1, float2 Size: TEXCOORD0,
	float4 Velocity: TEXCOORD1, float3 Acceleration: TEXCOORD2, float4 inTime : TEXCOORD3,
	float3 inTexOffset : TEXCOORD4, float3 dragCoeff : TEXCOORD5, uniform bool inAnimTexture, uniform bool nomovement)
{
	WORLD_OUTPUT Out = (WORLD_OUTPUT)0;
	{
		float t = time - inTime.x;
		float framerate = inTime.z;
		float framesize = inTime.w;
		float3 pos = Pos.xyz;
		if( !nomovement )
			pos += Moved(Velocity.xyz, Acceleration, dragCoeff, t, 1 == DragEnabled);
		pos = mul( float4(pos, 1), ViewMatrix );
		float3 viewspacedirection = normalize(mul(Velocity.xyz, (float3x3)ViewMatrix));
		float3 xoffset = cross(float3(0, 0, 1), viewspacedirection);
		xoffset = normalize(xoffset) * Corner.x * (Size.x + (Size.y * t));
		pos += xoffset + viewspacedirection * Corner.y * (Size.x + (Size.y * t));
		Out.mPos = mul(float4(pos, 1), Projection);
		Out.mTex0 = (Corner.xy + 1) * 0.5;
		if( inAnimTexture )
		{
			float frame = floor(framerate * t);
			Out.mTex0.x *= framesize;
			Out.mTex0.x += framesize * frame;
			Out.mTex0.y *= inTexOffset.z;
			Out.mTex0.y += inTexOffset.x;
		}
		Out.mTex1 = float2(t / inTime.y, inTexOffset.y);
	}
	return Out;
}

struct PS_OUTPUT {
   float4 color : COLOR0;
};

PS_OUTPUT WorldPS(WORLD_OUTPUT inData)
{
	PS_OUTPUT o = (PS_OUTPUT)0;
	o.color = tex2D(ParticleSampler0,inData.mTex0) * tex2D(ParticleSampler1,inData.mTex1);
	return o;
}

PS_OUTPUT WorldRefractPS( WORLD_OUTPUT inData)
{
	PS_OUTPUT o = (PS_OUTPUT)0;
	float4 texel = tex2D( ParticleSampler0, inData.mTex0 );
	o.color = float4(tex2D(BackgroundSampler, inData.mTex2 + texel.xy).rgb, texel.a);
	return o;
}

float4 LightPS(WORLD_OUTPUT inData) : COLOR
{
	return tex2D(ParticleSampler0, inData.mTex0) * tex2D(ParticleSampler1,inData.mTex1);
}
)FX";

  [[nodiscard]] inline std::string Technique(
    const std::string& name,
    const char* const blend,
    const char* const vertexShader,
    const char* const pixelShader = "WorldPS()"
  )
  {
    return "technique " + name + "\n{\n\tpass P0\n\t{\n\t\tAlphaState( " + blend +
      " )\n\t\tDepthState( Depth_Enable_Less_Write_None )\n\t\tRasterizerState( Rasterizer_Cull_None )\n\n"
      "\t\tVertexShader = compile vs_1_1 " +
      vertexShader + ";\n\t\tPixelShader = compile ps_2_0 " + pixelShader + ";\n\t}\n}\n";
  }

  /**
   * The effect: five tags in the five blends, and three techniques that can't be merged.
   */
  [[nodiscard]] inline std::string Source()
  {
    constexpr const char* kTags[][2] = {
      {"TRamp", "WorldVS(false,false)"},
      {"TRampAnimate", "WorldVS( true, false )"},
      {"TRampFlat", "WorldVS(false,true)"},
      {"TRampAlign", "WorldVSAlign(false,false)"},
      {"TRampAnimateAlignToBone", "WorldVSAlign(true, true)"},
    };
    constexpr const char* kBlends[][2] = {
      {"_ALPHABLEND", "AlphaBlend_SrcAlpha_InvSrcAlpha_Write_RGB"},
      {"_MODULATEINVERSE", "AlphaBlend_Zero_InvSrcColor"},
      {"_MODULATE2XINVERSE", "AlphaBlend_InvDestColor_InvSrcColor"},
      {"_ADD", "AlphaBlend_SrcAlpha_One"},
      {"_PREMODALPHA", "AlphaBlend_One_InvSrcAlpha_Write_RGB"},
    };
    std::string source = kShaders;
    for (const auto& tag : kTags) {
      for (const auto& blend : kBlends) {
        source += Technique(std::string(tag[0]) + blend[0], blend[1], tag[1]);
      }
    }
    source += Technique("TRamp_REFRACT", "AlphaBlend_SrcAlpha_InvSrcAlpha_Write_RGB", kTags[0][1], "WorldRefractPS()");
    source += Technique("TLight_ADD", "AlphaBlend_SrcAlpha_One", kTags[0][1], "LightPS()");
    std::string twice = Technique("TTwice_ADD", "AlphaBlend_SrcAlpha_One", kTags[0][1]);
    const std::size_t pass = twice.find("\tpass");
    twice.insert(pass, twice.substr(pass, twice.rfind('}') - pass));
    source += twice;
    return source;
  }
} // namespace particle_merge

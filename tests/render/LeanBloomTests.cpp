// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// The bloom with fewer reads (ren_BloomLean, src/moho/render/LeanBloomShader.h and WideBloomShader.h with WIDE_JOINED):
// frame.fx's own passes and the engine's run on a software Direct3D 11 device (WARP) into targets of 8 bits a channel,
// over the same made-up window, and the windows that come out are compared. The effect's text is written below; with
// SCFA_STOCK_FX_DIR the game's own file runs as well.

#define NOMINMAX
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "../StockEffects.h"
#include "moho/render/EffectCoverPatch.h"
#include "moho/render/GlassBlur.h"
#include "moho/render/LeanBloomShader.h"
#include "moho/render/QuadShare.h"
#include "moho/render/WideBloomShader.h"

using Microsoft::WRL::ComPtr;

namespace
{
  /**
   * frame.fx's bloom: what KnowsFrame looks for, and what the passes below run.
   */
  constexpr char kFrameText[] = R"fx(
texture FrameTexture1;
float BlurKernel[] = { -3, -2, -1,  0,  1,  2, 3, };
float BlurWeight[] = { 0.102734, 0.120985, 0.176033, 0.199471, 0.176033, 0.120985, 0.102734, };
float BlurScale;
float GlowCopyScale;
float GlowCopyAdd;
float framewidth;
float frameheight;
float4 viewport;
sampler2D FrameSamplerLinear1 = sampler_state
{
    Texture = (FrameTexture1);
    MipFilter = NONE; MinFilter = LINEAR; MagFilter = LINEAR; AddressU = CLAMP; AddressV = CLAMP;
};
struct VS_IN { float4 Pos : POSITION; float2 Tex1 : TEXCOORD0; };
struct VS_OUT { float4 Pos : POSITION; float2 Tex1 : TEXCOORD0; float2 Tex2 : TEXCOORD1; };
float2 FixedFuncTexCoord( float2 rval)
{
    return ( rval * viewport.zw + viewport.xy ) / float2(framewidth, frameheight);
}
VS_OUT FixedFuncBloomVS( VS_IN In )
{
    VS_OUT Out = (VS_OUT)0;
    float2 position = ( In.Pos.xy + float2(0.5,0.5) ) / float2(framewidth,frameheight);
    Out.Pos = float4(2 * position.x - 1, 1 - 2 * position.y, In.Pos.z, In.Pos.w);
    Out.Tex1 = In.Tex1;
    Out.Tex2 = In.Tex1;
    return Out;
}
VS_OUT FixedFuncVS( VS_IN In )
{
    VS_OUT Out = FixedFuncBloomVS(In);
    Out.Tex1 = FixedFuncTexCoord(In.Tex1);
    Out.Tex2 = Out.Tex1;
    return Out;
}
float4 AddPS( float4 Pos : POSITION, float2 Tex1 : TEXCOORD0, float2 Tex2 : TEXCOORD1 ) : COLOR
{
    return tex2D(FrameSamplerLinear1, Tex1);
}
float MinimumGlow = 0.02;
float4 CopyGlowingPS( float4 Pos : POSITION, float2 Tex1 : TEXCOORD0, float2 Tex2 : TEXCOORD1 ) : COLOR
{
    float4 c =  tex2D(FrameSamplerLinear1, Tex1 );
    c.a =  saturate( (c.a-MinimumGlow) * GlowCopyScale  + GlowCopyAdd);
    c = c * c.a;
    return c;
}
float4 BlurHorizontalPS( float4 Pos : POSITION, float2 Tex1 : TEXCOORD0, float2 Tex2 : TEXCOORD1 ) : COLOR
{
    float4 Color = float4(0,0,0,0);
    for ( int i = 0; i < 7; i++)
        Color += BlurWeight[i] * tex2D(FrameSamplerLinear1,Tex1+float2(BlurKernel[i]/framewidth,0));
    Color *= BlurScale;
    return Color;
}
float4 BlurVerticalPS( float4 Pos : POSITION, float2 Tex1 : TEXCOORD0, float2 Tex2 : TEXCOORD1 ) : COLOR
{
    float4 Color = float4(0,0,0,0);
    for ( int i = 0; i < 7; i++)
        Color += BlurWeight[i] * tex2D(FrameSamplerLinear1,Tex1+float2(0,BlurKernel[i]/frameheight));
    Color *= BlurScale;
    return Color;
}
technique TFrameAdd
{
    pass P0
    {
        AlphaState( AlphaBlend_One_One )
    }
}
)fx";

  /**
   * Stands in for the backends: a viewport lies half a pixel right and down, and the effect translator takes that back
   * off in frame.fx's vertex shaders. ReadsPS gives the places the blurs read from. Exactly is 1: the software device
   * cuts a filtered read that goes straight into 8 bits, where a graphics card rounds.
   */
  constexpr char kFrameEntries[] = R"fx(
float4 scfa_ViewportSize;
float Exactly;
struct Drawn { float4 Pos : SV_Position; float2 Tex1 : TEXCOORD0; float2 Tex2 : TEXCOORD1; };
Drawn Moved( VS_OUT v )
{
    Drawn d;
    d.Pos = v.Pos;
    d.Pos.xy += float2(-2.0, 2.0) * frac(scfa_ViewportSize.xy) * scfa_ViewportSize.zw * v.Pos.w;
    d.Tex1 = v.Tex1;
    d.Tex2 = v.Tex2;
    return d;
}
Drawn FrameVS( VS_IN In ) { return Moved(FixedFuncVS(In)); }
Drawn BloomVS( VS_IN In ) { return Moved(FixedFuncBloomVS(In)); }
float4 AddTo( Drawn d ) : SV_Target { return AddPS(d.Pos, d.Tex1, d.Tex2) * Exactly; }
float4 CopyGlowing( Drawn d ) : SV_Target { return CopyGlowingPS(d.Pos, d.Tex1, d.Tex2); }
float4 BlurAcross( Drawn d ) : SV_Target { return BlurHorizontalPS(d.Pos, d.Tex1, d.Tex2); }
float4 BlurDown( Drawn d ) : SV_Target { return BlurVerticalPS(d.Pos, d.Tex1, d.Tex2); }
float4 ReadsPS( Drawn d ) : SV_Target { return float4(d.Tex1 * float2(framewidth, frameheight), 0, 0); }
)fx";

  /**
   * The copy of the window at half its size, as the graphics layer's stretched copy draws it. Drawn into floats and
   * rounded here: the software device cuts a filtered read that goes straight into 8 bits, where a graphics card
   * rounds.
   */
  constexpr char kHalvePS[] = R"hlsl(
Texture2D<float4> Picture : register(t4);
SamplerState Linear : register(s0);
cbuffer Constants : register(b0) { float4 Target; };
float4 HalvePS(float4 position : SV_Position) : SV_Target
{
    return Picture.SampleLevel(Linear, position.xy * Target.xy, 0);
}
)hlsl";

  /**
   * A picture of 4 channels: numbers of 8 bits for a window or a glow, floats where places are measured.
   */
  template <class T>
  struct Picture
  {
    int width = 0;
    int height = 0;
    std::vector<T> channels;
  };
  using Bytes = Picture<std::uint8_t>;
  using Floats = Picture<float>;

  enum class Blend
  {
    None,
    Add,    // src * srcAlpha + dst in colour (GpuBlend::Additive)
    Sum,    // src + dst in colour and alpha
    Screen, // src * (1 - dst) + dst in colour
  };

  class Gpu
  {
  public:
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;

    Gpu()
    {
      D3D_FEATURE_LEVEL level{};
      EXPECT_TRUE(SUCCEEDED(D3D11CreateDevice(
        nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0U, nullptr, 0U, D3D11_SDK_VERSION, &device, &level, &context
      )));
    }

    [[nodiscard]] static ComPtr<ID3DBlob> Compile(
      const std::string& source,
      const char* const entry,
      const char* const profile,
      const bool effect
    )
    {
      static std::map<std::string, ComPtr<ID3DBlob>> sCompiled;
      ComPtr<ID3DBlob>& code = sCompiled[std::string(profile) + entry + source];
      if (code == nullptr) {
        ComPtr<ID3DBlob> errors;
        const HRESULT result = D3DCompile(
          source.data(),
          source.size(),
          entry,
          nullptr,
          nullptr,
          entry,
          profile,
          effect ? D3DCOMPILE_ENABLE_BACKWARDS_COMPATIBILITY : 0U,
          0U,
          &code,
          &errors
        );
        EXPECT_TRUE(SUCCEEDED(result)) << entry << ": "
                                       << (errors ? static_cast<const char*>(errors->GetBufferPointer()) : "?");
      }
      return code;
    }

    [[nodiscard]] ComPtr<ID3D11ShaderResourceView> Upload(
      const Bytes& picture
    )
    {
      D3D11_TEXTURE2D_DESC desc = Desc(picture.width, picture.height, DXGI_FORMAT_R8G8B8A8_UNORM);
      desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
      D3D11_SUBRESOURCE_DATA data{};
      data.pSysMem = picture.channels.data();
      data.SysMemPitch = static_cast<UINT>(picture.width) * 4U;
      ComPtr<ID3D11Texture2D> texture;
      ComPtr<ID3D11ShaderResourceView> read;
      device->CreateTexture2D(&desc, &data, &texture);
      device->CreateShaderResourceView(texture.Get(), nullptr, &read);
      return read;
    }

    /**
     * What one draw binds.
     */
    struct Pass
    {
      std::string vertexSource, vertexEntry, pixelSource, pixelEntry;
      std::vector<float> constants;                  // the engine's passes
      std::map<std::string, std::vector<float>> set; // an effect's: its variables by name
      const Bytes* first = nullptr;                  // t4 of the engine's passes, FrameTexture1 of an effect's
      const Bytes* second = nullptr;                 // t5
      Blend blend = Blend::None;
      bool effect = false;
    };

    /**
     * The target of `width` by `height` after `pass`; it starts as `before` where there is one.
     */
    template <class T>
    [[nodiscard]] Picture<T> Draw(
      const Pass& pass,
      const int width,
      const int height,
      const Bytes* const before = nullptr
    )
    {
      const char* const model = pass.effect ? "4_0" : "5_0";
      const ComPtr<ID3DBlob> vertex =
        Compile(pass.vertexSource, pass.vertexEntry.c_str(), (std::string("vs_") + model).c_str(), pass.effect);
      const ComPtr<ID3DBlob> pixel =
        Compile(pass.pixelSource, pass.pixelEntry.c_str(), (std::string("ps_") + model).c_str(), pass.effect);
      Picture<T> after{width, height, {}};
      if (vertex == nullptr || pixel == nullptr) {
        return after;
      }
      ComPtr<ID3D11VertexShader> vertexShader;
      ComPtr<ID3D11PixelShader> pixelShader;
      device->CreateVertexShader(vertex->GetBufferPointer(), vertex->GetBufferSize(), nullptr, &vertexShader);
      device->CreatePixelShader(pixel->GetBufferPointer(), pixel->GetBufferSize(), nullptr, &pixelShader);

      D3D11_TEXTURE2D_DESC desc =
        Desc(width, height, sizeof(T) == 1U ? DXGI_FORMAT_R8G8B8A8_UNORM : DXGI_FORMAT_R32G32B32A32_FLOAT);
      desc.BindFlags = D3D11_BIND_RENDER_TARGET;
      ComPtr<ID3D11Texture2D> target;
      ComPtr<ID3D11RenderTargetView> write;
      D3D11_SUBRESOURCE_DATA data{};
      data.pSysMem = before != nullptr ? before->channels.data() : nullptr;
      data.SysMemPitch = static_cast<UINT>(width) * 4U;
      device->CreateTexture2D(&desc, before != nullptr ? &data : nullptr, &target);
      device->CreateRenderTargetView(target.Get(), nullptr, &write);

      D3D11_BLEND_DESC blendDesc{};
      D3D11_RENDER_TARGET_BLEND_DESC& blend = blendDesc.RenderTarget[0];
      blend.BlendEnable = pass.blend != Blend::None;
      blend.SrcBlend = pass.blend == Blend::Add ? D3D11_BLEND_SRC_ALPHA
        : pass.blend == Blend::Screen           ? D3D11_BLEND_INV_DEST_COLOR
                                                : D3D11_BLEND_ONE;
      blend.DestBlend = pass.blend == Blend::None ? D3D11_BLEND_ZERO : D3D11_BLEND_ONE;
      blend.BlendOp = blend.BlendOpAlpha = D3D11_BLEND_OP_ADD;
      blend.SrcBlendAlpha = D3D11_BLEND_ONE;
      blend.DestBlendAlpha = blend.DestBlend;
      blend.RenderTargetWriteMask = pass.blend == Blend::None || pass.blend == Blend::Sum ? 0x0FU : 0x07U;
      ComPtr<ID3D11BlendState> blendState;
      device->CreateBlendState(&blendDesc, &blendState);
      D3D11_SAMPLER_DESC samplerDesc{};
      samplerDesc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
      samplerDesc.AddressU = samplerDesc.AddressV = samplerDesc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
      samplerDesc.MaxLOD = D3D11_FLOAT32_MAX;
      ComPtr<ID3D11SamplerState> sampler;
      device->CreateSamplerState(&samplerDesc, &sampler);

      context->ClearState();
      context->OMSetRenderTargets(1, write.GetAddressOf(), nullptr);
      context->OMSetBlendState(blendState.Get(), nullptr, 0xFFFFFFFFU);
      // Every viewport lies half a pixel right and down of its place (the backends' pixel centres).
      const D3D11_VIEWPORT viewport{0.5f, 0.5f, static_cast<float>(width), static_cast<float>(height), 0.0f, 1.0f};
      context->RSSetViewports(1, &viewport);
      context->VSSetShader(vertexShader.Get(), nullptr, 0U);
      context->PSSetShader(pixelShader.Get(), nullptr, 0U);
      context->PSSetSamplers(0, 1, sampler.GetAddressOf());
      const ComPtr<ID3D11ShaderResourceView> first = pass.first != nullptr ? Upload(*pass.first) : nullptr;
      const ComPtr<ID3D11ShaderResourceView> second = pass.second != nullptr ? Upload(*pass.second) : nullptr;
      if (pass.effect) {
        const ComPtr<ID3D11Buffer> vertexConstants = EffectConstants(vertex.Get(), pass.set);
        const ComPtr<ID3D11Buffer> pixelConstants = EffectConstants(pixel.Get(), pass.set);
        context->VSSetConstantBuffers(0, 1, vertexConstants.GetAddressOf());
        context->PSSetConstantBuffers(0, 1, pixelConstants.GetAddressOf());
        context->PSSetShaderResources(0, 1, first.GetAddressOf());
        DrawQuad(vertex.Get(), static_cast<float>(width), static_cast<float>(height));
      } else {
        const ComPtr<ID3D11Buffer> constants = Constants(pass.constants);
        context->PSSetConstantBuffers(0, 1, constants.GetAddressOf());
        context->PSSetShaderResources(4, 1, first.GetAddressOf());
        context->PSSetShaderResources(5, 1, second.GetAddressOf());
        // One triangle over the target, and the row and column at the edges the moved viewport leaves out: the
        // backends cut the picture with the scissor, so they are drawn.
        const D3D11_VIEWPORT whole{0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height), 0.0f, 1.0f};
        context->RSSetViewports(1, &whole);
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        context->Draw(3U, 0U);
      }

      desc.BindFlags = 0U;
      desc.Usage = D3D11_USAGE_STAGING;
      desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
      ComPtr<ID3D11Texture2D> staging;
      device->CreateTexture2D(&desc, nullptr, &staging);
      context->CopyResource(staging.Get(), target.Get());
      D3D11_MAPPED_SUBRESOURCE mapped{};
      if (SUCCEEDED(context->Map(staging.Get(), 0U, D3D11_MAP_READ, 0U, &mapped))) {
        for (int y = 0; y < height; ++y) {
          const auto* const row = reinterpret_cast<const T*>(
            static_cast<const std::uint8_t*>(mapped.pData) + static_cast<std::size_t>(y) * mapped.RowPitch
          );
          after.channels.insert(after.channels.end(), row, row + static_cast<std::ptrdiff_t>(width) * 4);
        }
        context->Unmap(staging.Get(), 0U);
      }
      context->ClearState();
      return after;
    }

  private:
    [[nodiscard]] static D3D11_TEXTURE2D_DESC Desc(
      const int width,
      const int height,
      const DXGI_FORMAT format
    )
    {
      D3D11_TEXTURE2D_DESC desc{};
      desc.Width = static_cast<UINT>(width);
      desc.Height = static_cast<UINT>(height);
      desc.MipLevels = 1;
      desc.ArraySize = 1;
      desc.Format = format;
      desc.SampleDesc.Count = 1;
      return desc;
    }

    [[nodiscard]] ComPtr<ID3D11Buffer> Constants(
      std::vector<float> values,
      const UINT bind = D3D11_BIND_CONSTANT_BUFFER
    )
    {
      values.resize((std::max<std::size_t>(values.size(), 4U) + 3U) / 4U * 4U, 0.0f);
      D3D11_BUFFER_DESC desc{};
      desc.ByteWidth = static_cast<UINT>(values.size() * sizeof(float));
      desc.BindFlags = bind;
      D3D11_SUBRESOURCE_DATA data{};
      data.pSysMem = values.data();
      ComPtr<ID3D11Buffer> buffer;
      device->CreateBuffer(&desc, &data, &buffer);
      return buffer;
    }

    /**
     * An effect shader's variables: what `set` names, and the values the text gives the others.
     */
    [[nodiscard]] ComPtr<ID3D11Buffer> EffectConstants(
      ID3DBlob* const code,
      const std::map<std::string, std::vector<float>>& set
    )
    {
      ComPtr<ID3D11ShaderReflection> reflection;
      D3DReflect(code->GetBufferPointer(), code->GetBufferSize(), IID_PPV_ARGS(&reflection));
      D3D11_SHADER_DESC shader{};
      reflection->GetDesc(&shader);
      std::vector<float> values(4U, 0.0f);
      if (shader.ConstantBuffers > 0U) {
        ID3D11ShaderReflectionConstantBuffer* const globals = reflection->GetConstantBufferByIndex(0U);
        D3D11_SHADER_BUFFER_DESC desc{};
        globals->GetDesc(&desc);
        values.assign(desc.Size / sizeof(float), 0.0f);
        for (UINT i = 0U; i < desc.Variables; ++i) {
          D3D11_SHADER_VARIABLE_DESC variable{};
          globals->GetVariableByIndex(i)->GetDesc(&variable);
          float* const at = values.data() + variable.StartOffset / sizeof(float);
          if (const auto found = set.find(variable.Name); found != set.end()) {
            std::ranges::copy(found->second, at);
          } else if (variable.DefaultValue != nullptr) {
            std::copy_n(static_cast<const float*>(variable.DefaultValue), variable.Size / sizeof(float), at);
          }
        }
      }
      return Constants(values);
    }

    /**
     * The quad a frame of `width` by `height` is drawn with (CRenFrame::InitTransformedVerts).
     */
    void DrawQuad(
      ID3DBlob* const vertexCode,
      const float width,
      const float height
    )
    {
      const float x = width - 0.5f;
      const float y = height - 0.5f;
      const ComPtr<ID3D11Buffer> vertices = Constants(
        {
          -0.5f, -0.5f, 1.0f, 1.0f, 0.0f, 0.0f, //
          x,     -0.5f, 1.0f, 1.0f, 1.0f, 0.0f, //
          -0.5f, y,     1.0f, 1.0f, 0.0f, 1.0f, //
          x,     y,     1.0f, 1.0f, 1.0f, 1.0f, //
        },
        D3D11_BIND_VERTEX_BUFFER
      );
      const D3D11_INPUT_ELEMENT_DESC elements[2] = {
        {"POSITION", 0U, DXGI_FORMAT_R32G32B32A32_FLOAT, 0U, 0U, D3D11_INPUT_PER_VERTEX_DATA, 0U},
        {"TEXCOORD", 0U, DXGI_FORMAT_R32G32_FLOAT, 0U, 16U, D3D11_INPUT_PER_VERTEX_DATA, 0U},
      };
      ComPtr<ID3D11InputLayout> layout;
      device->CreateInputLayout(elements, 2U, vertexCode->GetBufferPointer(), vertexCode->GetBufferSize(), &layout);
      const UINT stride = 24U;
      const UINT offset = 0U;
      D3D11_RASTERIZER_DESC raster{};
      raster.FillMode = D3D11_FILL_SOLID;
      raster.CullMode = D3D11_CULL_NONE;
      ComPtr<ID3D11RasterizerState> rasterState;
      device->CreateRasterizerState(&raster, &rasterState);
      context->RSSetState(rasterState.Get());
      context->IASetInputLayout(layout.Get());
      context->IASetVertexBuffers(0U, 1U, vertices.GetAddressOf(), &stride, &offset);
      context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
      context->Draw(4U, 0U);
    }
  };

  [[nodiscard]] Gpu& TheGpu()
  {
    static Gpu sGpu;
    return sGpu;
  }

  [[nodiscard]] std::uint32_t Noise(
    const std::uint32_t seed
  )
  {
    std::uint32_t h = seed * 0x9E3779B1U;
    h = (h ^ (h >> 15U)) * 0x85EBCA77U;
    h = (h ^ (h >> 13U)) * 0xC2B2AE3DU;
    return h ^ (h >> 16U);
  }

  /**
   * A window: smooth ground with grain, hard edges, and shapes that glow a little, half and fully. `wild`: noise.
   */
  [[nodiscard]] Bytes MakeWindow(
    const int width,
    const int height,
    const bool wild
  )
  {
    Bytes window{width, height, {}};
    for (int y = 0; y < height; ++y) {
      for (int x = 0; x < width; ++x) {
        const std::uint32_t noise = Noise(static_cast<std::uint32_t>(y * width + x) + 7U);
        if (wild) {
          for (int c = 0; c < 4; ++c) {
            const std::uint32_t value = (noise >> (8 * c)) & 0xFFU;
            window.channels.push_back(static_cast<std::uint8_t>(c == 3 ? value / 4U : value)); // more, and all is white
          }
          continue;
        }
        const float wave = 90.0f + 60.0f * std::sin(static_cast<float>(x) * 0.11f + static_cast<float>(y) * 0.07f);
        const int block = (x / 13 + 3 * (y / 9)) % 11;
        const bool lit = block == 0 || block == 5;
        const auto channel = [&](const float base, const int shift) {
          const float grain = static_cast<float>((noise >> shift) & 0x0FU);
          window.channels.push_back(static_cast<std::uint8_t>(std::clamp(base + grain, 0.0f, 255.0f)));
        };
        channel(lit ? 240.0f : wave, 0);
        channel(lit ? 170.0f : wave * 0.8f, 4);
        channel(block == 5 ? 230.0f : wave * 0.4f, 8);
        window.channels.push_back(
          static_cast<std::uint8_t>(block == 0 ? 255 : (block == 5 ? 120 : (noise >> 24) & 7U))
        );
      }
    }
    return window;
  }

  /**
   * A picture of 0 to 1 in 8 bits a channel; `tie` is added first and decides where the middle of two steps goes.
   */
  [[nodiscard]] Bytes Rounded(
    const Floats& picture,
    const float tie
  )
  {
    Bytes bytes{picture.width, picture.height, {}};
    for (const float v : picture.channels) {
      bytes.channels.push_back(static_cast<std::uint8_t>(std::floor(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f + tie)));
    }
    return bytes;
  }

  /**
   * The largest difference of two pictures, and how many channels differ.
   */
  struct Apart
  {
    int most = 1000;
    double share = 1.0;
  };
  [[nodiscard]] Apart Compare(
    const Bytes& a,
    const Bytes& b
  )
  {
    Apart apart;
    if (a.channels.size() != b.channels.size() || a.channels.empty()) {
      return apart;
    }
    apart.most = 0;
    std::size_t count = 0;
    for (std::size_t i = 0; i < a.channels.size(); ++i) {
      const int d = std::abs(static_cast<int>(a.channels[i]) - static_cast<int>(b.channels[i]));
      apart.most = std::max(apart.most, d);
      count += d != 0 ? 1U : 0U;
    }
    apart.share = static_cast<double>(count) / static_cast<double>(a.channels.size());
    return apart;
  }

  /**
   * The switches and the map's values a bloom is made with.
   */
  struct Look
  {
    float amount = 0.0f;
    float room = 0.0f; // above 0: over a frame the HDR pass mapped
    float wide = 0.0f; // ren_BloomWide
  };

  /**
   * What the bloom leaves: its own blurred glow, and the window with everything added.
   */
  struct Result
  {
    Bytes glow;
    Bytes window;
  };

  [[nodiscard]] std::vector<float> Sizes(
    const int sourceWidth,
    const int sourceHeight,
    const int width,
    const int height
  )
  {
    const auto of = [](const int v) {
      return static_cast<float>(v);
    };
    return {
      1.0f / of(sourceWidth),
      1.0f / of(sourceHeight),
      of(sourceWidth),
      of(sourceHeight),
      1.0f / of(width),
      1.0f / of(height),
      of(width),
      of(height)
    };
  }

  /**
   * ren_BloomWide's levels from `glow`, summed in the first, and the pass that adds them to `window`.
   */
  [[nodiscard]] Bytes AddWide(
    const Bytes& glow,
    const Bytes& window,
    const Look& look,
    const bool joined
  )
  {
    const auto pass = [&](
                        const char* const entry,
                        const Bytes& source,
                        const int width,
                        const int height,
                        const float weight,
                        const float threshold,
                        const Blend blend,
                        const Bytes* const before,
                        const bool last
                      ) {
      Gpu::Pass draw;
      draw.vertexSource = draw.pixelSource =
        std::string(last && joined ? "#define WIDE_JOINED 1\n" : "") + moho::kWideBloomShaderSource;
      draw.vertexEntry = "WideVS";
      draw.pixelEntry = entry;
      draw.constants = Sizes(source.width, source.height, width, height);
      draw.constants.insert(draw.constants.end(), {weight, threshold, look.room, 0.0f});
      draw.first = &source;
      draw.second = last && joined ? &glow : nullptr;
      draw.blend = blend;
      return TheGpu().Draw<std::uint8_t>(draw, width, height, before);
    };
    std::vector<Bytes> levels;
    for (int level = 0; level < 4; ++level) {
      const Bytes& source = level == 0 ? glow : levels.back();
      const int width = std::max(source.width / 2, 1);
      const int height = std::max(source.height / 2, 1);
      levels.push_back(
        pass("DownPS", source, width, height, 1.0f, level == 0 ? 0.2f : 0.0f, Blend::None, nullptr, false)
      );
    }
    for (std::size_t level = 3; level > 0; --level) {
      Bytes& larger = levels[level - 1];
      larger = pass("UpPS", levels[level], larger.width, larger.height, 1.0f, 0.0f, Blend::Add, &larger, false);
    }
    const bool room = look.room > 0.0f;
    const Blend blend = room ? Blend::Screen : (joined ? Blend::Sum : Blend::Add);
    const float weight = look.wide / 4.0f;
    return pass(room ? "RoomPS" : "UpPS", levels[0], window.width, window.height, weight, 0.0f, blend, &window, true);
  }

  /**
   * frame.fx's text up to its techniques, the bloom into the room left up to white with it.
   */
  [[nodiscard]] std::string FrameCode(
    const std::string& effect
  )
  {
    std::string patched = effect;
    EXPECT_TRUE(moho::effectcover::PatchBloomRoom(patched).patched);
    const std::size_t room = patched.find("float GlowRoom");
    return patched.substr(0, patched.find("technique ")) +
      patched.substr(room, patched.find("technique ", room) - room) + kFrameEntries +
      "float4 AddRoom( Drawn d ) : SV_Target { return ScfaAddRoomPS(d.Pos, d.Tex1, d.Tex2); }\n";
  }

  /**
   * The bloom as frame.fx's own passes draw it.
   */
  [[nodiscard]] Result DrawFrame(
    const std::string& code,
    const Bytes& window,
    const Look& look,
    const float tie = 0.0f
  )
  {
    const int width = window.width / 2;
    const int height = window.height / 2;
    const auto pass = [&](
                        const char* const vertex,
                        const char* const pixel,
                        const Bytes& source,
                        const int across,
                        const int down,
                        const Blend blend,
                        const Bytes* const before
                      ) {
      Gpu::Pass draw;
      draw.effect = true;
      draw.vertexSource = draw.pixelSource = code;
      draw.vertexEntry = vertex;
      draw.pixelEntry = pixel;
      const auto w = static_cast<float>(across);
      const auto h = static_cast<float>(down);
      draw.set = {
        {"BlurScale", {1.5f}},
        {"GlowCopyScale", {2.0f}},
        {"GlowCopyAdd", {look.amount}},
        {"GlowRoom", {look.room}},
        {"Exactly", {1.0f}},
        {"framewidth", {w}},
        {"frameheight", {h}},
        {"viewport", {0.0f, 0.0f, w, h}},
        {"scfa_ViewportSize", {0.5f, 0.5f, 1.0f / w, 1.0f / h}}
      };
      draw.first = &source;
      draw.blend = blend;
      return TheGpu().Draw<std::uint8_t>(draw, across, down, before);
    };
    Gpu::Pass halve;
    halve.vertexSource = std::string(moho::kQuadShareShaderHelpers) + moho::leanbloom::kShaderSource;
    halve.vertexEntry = "LeanVS";
    halve.pixelSource = kHalvePS;
    halve.pixelEntry = "HalvePS";
    halve.constants = {1.0f / static_cast<float>(width), 1.0f / static_cast<float>(height), 0.0f, 0.0f};
    halve.first = &window;
    const Bytes half = Rounded(TheGpu().Draw<float>(halve, width, height), tie);

    Result result;
    result.glow = pass("FrameVS", "CopyGlowing", half, width, height, Blend::None, nullptr);
    for (int round = 0; round < 2; ++round) {
      const Bytes across = pass("BloomVS", "BlurAcross", result.glow, width, height, Blend::None, nullptr);
      result.glow = pass("BloomVS", "BlurDown", across, width, height, Blend::None, nullptr);
    }
    const bool room = look.room > 0.0f;
    result.window = pass(
      "FrameVS",
      room ? "AddRoom" : "AddTo",
      result.glow,
      window.width,
      window.height,
      room ? Blend::Screen : Blend::Sum,
      &window
    );
    if (look.wide > 0.0f) {
      result.window = AddWide(result.glow, result.window, look, false);
    }
    return result;
  }

  /**
   * ren_BloomLean's extract and blurs.
   */
  [[nodiscard]] Bytes DrawLean(
    const Bytes& window,
    const Look& look
  )
  {
    const int width = window.width / 2;
    const int height = window.height / 2;
    const float across = 1.0f / static_cast<float>(width);
    const float down = 1.0f / static_cast<float>(height);
    const auto pass = [&](const char* const entry, const Bytes& source, const float downwards) {
      Gpu::Pass draw;
      draw.vertexSource = draw.pixelSource =
        std::string(moho::kQuadShareShaderHelpers) + moho::leanbloom::kShaderSource;
      draw.vertexEntry = "LeanVS";
      draw.pixelEntry = entry;
      draw.constants = {across, down, downwards, 0.0f, 2.0f, look.amount, 1.5f, 0.0f};
      for (const double weight : moho::glass::kFrameBlurWeights) {
        draw.constants.push_back(static_cast<float>(weight));
      }
      draw.first = &source;
      return TheGpu().Draw<std::uint8_t>(draw, width, height);
    };
    Bytes glow = pass("LeanExtractPS", window, 0.0f);
    for (int round = 0; round < 2; ++round) {
      glow = pass("LeanBlurPS", pass("LeanBlurPS", glow, 0.0f), 1.0f);
    }
    return glow;
  }

  /**
   * The window with `glow` added by frame.fx's own last pass.
   */
  [[nodiscard]] Bytes AddGlow(
    const std::string& code,
    const Bytes& glow,
    const Bytes& window,
    const Look& look
  )
  {
    const auto w = static_cast<float>(window.width);
    const auto h = static_cast<float>(window.height);
    const bool room = look.room > 0.0f;
    Gpu::Pass draw;
    draw.effect = true;
    draw.vertexSource = draw.pixelSource = code;
    draw.vertexEntry = "FrameVS";
    draw.pixelEntry = room ? "AddRoom" : "AddTo";
    draw.set = {
      {"GlowRoom", {look.room}},
      {"Exactly", {1.0f}},
      {"framewidth", {w}},
      {"frameheight", {h}},
      {"viewport", {0.0f, 0.0f, w, h}},
      {"scfa_ViewportSize", {0.5f, 0.5f, 1.0f / w, 1.0f / h}}
    };
    draw.first = &glow;
    draw.blend = room ? Blend::Screen : Blend::Sum;
    return TheGpu().Draw<std::uint8_t>(draw, window.width, window.height, &window);
  }

  /**
   * Even sides, odd ones, and a narrow window whose last level is a pixel high.
   */
  constexpr int kWindows[][2] = {{256, 144}, {213, 121}, {97, 35}};

  constexpr Look kLooks[] = {
    {0.0f, 0.0f, 0.0f},
    {0.1f, 0.0f, 0.0f},
    {0.0f, 0.6f, 0.0f},
    {0.0f, 0.0f, 1.0f},
    {0.1f, 0.0f, 2.0f},
    {0.0f, 0.6f, 1.0f},
    {0.1f, 0.3f, 2.0f},
  };

  /**
   * Both ways over every window and look, compared; `code` is the effect's.
   */
  void CompareAll(
    const std::string& code
  )
  {
    int most[2][3]{}; // [made-up window, noise][glow, ren_BloomLean 1, 2]
    double share[2][3]{};
    for (const auto& size : kWindows) {
      for (const bool wild : {false, true}) {
        const Bytes window = MakeWindow(size[0], size[1], wild);
        for (const Look& look : kLooks) {
          const Result was = DrawFrame(code, window, look);
          const Bytes glow = DrawLean(window, look);
          Bytes one = AddGlow(code, glow, window, look);
          Bytes two = one;
          if (look.wide > 0.0f) {
            one = AddWide(glow, one, look, false);
            two = AddWide(glow, window, look, true);
          }
          const Apart apart[3] = {Compare(was.glow, glow), Compare(was.window, one), Compare(was.window, two)};
          for (int i = 0; i < 3; ++i) {
            most[wild][i] = std::max(most[wild][i], apart[i].most);
            share[wild][i] = std::max(share[wild][i], apart[i].share);
          }
          EXPECT_GT(Compare(window, was.window).most, 30); // there is a bloom to compare
          EXPECT_LE(apart[1].most, 1) << size[0] << "x" << size[1] << " noise " << wild << " room " << look.room;
          EXPECT_LE(apart[2].most, 1) << size[0] << "x" << size[1] << " noise " << wild << " wide " << look.wide;
        }
      }
    }
    for (const int wild : {0, 1}) {
      std::printf(
        "%s: steps of 255 apart: the glow %d (%.1f %%), the window at 1 %d (%.1f %%), at 2 %d (%.1f %%)\n",
        wild != 0 ? "noise" : "a made-up window",
        most[wild][0],
        100.0 * share[wild][0],
        most[wild][1],
        100.0 * share[wild][1],
        most[wild][2],
        100.0 * share[wild][2]
      );
    }
  }
} // namespace

// frame.fx's blurs read on the middles of texels, so a filtered read between two of them gives both exactly.
TEST(
  LeanBloom,
  FrameReadsLieOnTexelMiddles
)
{
  for (const auto& size : kWindows) {
    const int width = size[0] / 2;
    const int height = size[1] / 2;
    const auto w = static_cast<float>(width);
    const auto h = static_cast<float>(height);
    for (const char* const vertex : {"FrameVS", "BloomVS"}) {
      Gpu::Pass draw;
      draw.effect = true;
      draw.vertexSource = draw.pixelSource = FrameCode(kFrameText);
      draw.vertexEntry = vertex;
      draw.pixelEntry = "ReadsPS";
      draw.set = {
        {"framewidth", {w}},
        {"frameheight", {h}},
        {"viewport", {0.0f, 0.0f, w, h}},
        {"scfa_ViewportSize", {0.5f, 0.5f, 1.0f / w, 1.0f / h}}
      };
      const Floats reads = TheGpu().Draw<float>(draw, width, height);
      ASSERT_EQ(reads.channels.size(), static_cast<std::size_t>(width * height * 4));
      float off = 0.0f;
      for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
          const float* const at = reads.channels.data() + static_cast<std::ptrdiff_t>((y * width + x) * 4);
          off = std::max(
            {off, std::abs(at[0] - (static_cast<float>(x) + 0.5f)), std::abs(at[1] - (static_cast<float>(y) + 0.5f))}
          );
        }
      }
      EXPECT_LT(off, 1.0f / 256.0f) << vertex << " " << width << "x" << height;
    }
  }
}

/**
 * The window ends within one step of 255 of what frame.fx's passes and the separate wide glow leave.
 */
TEST(
  LeanBloom,
  SamePicture
)
{
  ASSERT_TRUE(moho::leanbloom::KnowsFrame(kFrameText));
  CompareAll(FrameCode(kFrameText));
}

/**
 * The same against the game's own file.
 */
TEST(
  LeanBloom,
  SamePictureAsTheGamesFile
)
{
  const std::string stock = stock_effects::Read("frame.fx");
  if (stock.empty()) {
    GTEST_SKIP() << stock_effects::kNoFolder;
  }
  ASSERT_TRUE(moho::leanbloom::KnowsFrame(stock));
  CompareAll(FrameCode(stock));
}

/**
 * The mean of four texels often lies halfway between two steps. The shader takes those up, as Direct3D's rule for a
 * picture of 8 bits; a card whose copy takes them down has a glow a little darker with the switch off.
 */
TEST(
  LeanBloom,
  HalfStepsOfTheCopyMoveTheWindowLittle
)
{
  const std::string code = FrameCode(kFrameText);
  int most = 0;
  double share = 0.0;
  for (const bool wild : {false, true}) {
    const Bytes window = MakeWindow(256, 144, wild);
    for (const Look& look : kLooks) {
      const Apart apart = Compare(DrawFrame(code, window, look, -0.002f).window, DrawFrame(code, window, look).window);
      most = std::max(most, apart.most);
      share = std::max(share, apart.share);
    }
  }
  std::printf("half steps down: %d steps of 255 apart at most, %.1f %% of the channels\n", most, 100.0 * share);
  EXPECT_LE(most, 5);
}

/**
 * A mod's own bloom keeps its passes.
 */
TEST(
  LeanBloom,
  AnotherFrameEffectKeepsItsPasses
)
{
  const std::string known = kFrameText;
  const auto changed = [&known](const std::string& from, const std::string& to) {
    std::string text = known;
    const std::size_t at = text.find(from);
    EXPECT_NE(at, std::string::npos) << from;
    return text.replace(at, from.size(), to);
  };
  EXPECT_FALSE(moho::leanbloom::KnowsFrame(changed("0.199471", "0.25")));
  EXPECT_FALSE(moho::leanbloom::KnowsFrame(changed("{ -3,", "{ -4,")));
  EXPECT_FALSE(moho::leanbloom::KnowsFrame(changed("MinimumGlow = 0.02", "MinimumGlow = 0.1")));
  EXPECT_FALSE(moho::leanbloom::KnowsFrame(changed("c = c * c.a;", "c = c * c.a * 2;")));
  EXPECT_FALSE(moho::leanbloom::KnowsFrame(changed("AlphaBlend_One_One", "AlphaBlend_SrcAlpha_One")));
  EXPECT_FALSE(moho::leanbloom::KnowsFrame(changed("Color *= BlurScale;", "Color *= BlurScale * 2;")));
  EXPECT_FALSE(moho::leanbloom::KnowsFrame(""));
}

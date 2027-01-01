// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Draws particles with particle.fx's shaders on a software Direct3D 11 device (WARP), for the tests that compare two
// ways to draw them.
//
// Direct3D 11 has no texture list a shader picks from by a number that varies in a draw, so here the two functions that
// read it (ParticleMerge.h) are a switch over a few textures; everything else is the text the game compiles.
#pragma once

#include <d3d11.h>
#include <d3dcompiler.h>
#include <d3d11shader.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <map>
#include <random>
#include <regex>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include "scfa/gal/effects/EffectText.h"

namespace particle_gpu
{
  using Microsoft::WRL::ComPtr;

  constexpr int kSize = 160;       // of the picture, in pixels
  constexpr int kTextureSize = 16; // one mip level each
  constexpr int kTextureCount = 8;
  constexpr int kInstanceFloats = 23; // of a particle, as the engine sends it

  /**
   * How far two pictures may be apart when only one of them reads the ramps in the vertex shader. Direct3D gives the
   * place between two texels in steps of 1/256, and the two may round to neighbouring steps: a whole particle's colour
   * is then off by up to that much. WARP 1.0.12 does so (0.00105), the one of Windows 11 21H2 doesn't.
   */
  constexpr float kRampStep = 1.0F / 256.0F;

  struct Colour
  {
    float r, g, b, a;
  };

  inline void ReplaceAll(
    std::string& text,
    const std::string& from,
    const std::string& to
  )
  {
    for (std::size_t at = 0U; (at = text.find(from, at)) != std::string::npos; at += to.size()) {
      text.replace(at, from.size(), to);
    }
  }

  /**
   * The pass of a technique, as far as the test follows it.
   */
  struct Pass
  {
    std::string blend;
    std::string vertexShader; // `Name(arguments)`
    std::string pixelShader;
  };

  [[nodiscard]] inline Pass PassOf(
    const std::string& source,
    const std::string& technique
  )
  {
    Pass pass;
    std::smatch found;
    if (!std::regex_search(source, found, std::regex("technique\\s+" + technique + "\\s*\\{"))) {
      ADD_FAILURE() << "no technique " << technique;
      return pass;
    }
    const std::string text = source.substr(static_cast<std::size_t>(found.position()), 1000U);
    const auto first = [&](const char* const pattern) -> std::string {
      std::smatch match;
      return std::regex_search(text, match, std::regex(pattern)) ? match[1].str() : std::string();
    };
    pass.blend = first("AlphaState\\s*\\(\\s*(\\w+)");
    pass.vertexShader = first("VertexShader\\s*=\\s*compile\\s+\\w+\\s+([^;]*\\));");
    pass.pixelShader = first("PixelShader\\s*=\\s*compile\\s+\\w+\\s+([^;]*\\));");
    return pass;
  }

  /**
   * The effect's functions without its techniques, as Direct3D 11's compiler takes them.
   */
  [[nodiscard]] inline std::string Functions(
    const std::string& source
  )
  {
    std::string text;
    std::size_t from = 0U;
    for (const auto& item : scfa::gal::effects::text::SplitItems(source)) {
      if (item.braced && item.head.starts_with("technique")) {
        text += source.substr(from, item.begin - from) + "\n";
        from = item.end;
      }
    }
    text += source.substr(from);
    text = std::regex_replace(text, std::regex(":\\s*POSITION\\s*;"), ": SV_Position;");
    text = std::regex_replace(text, std::regex(":\\s*COLOR0\\s*;"), ": SV_Target0;");
    ReplaceAll(text, "texture ScfaTextureList[48];", "Texture2D ScfaTextureList[8];\nSamplerState ScfaListSampler;");
    for (int lane = 0; lane < 2; ++lane) {
      std::string choice = "float2 dx = ddx(uv); float2 dy = ddy(uv);\n\t[forcecase] switch (index)\n\t{\n";
      for (int texture = 0; texture < kTextureCount; ++texture) {
        const std::string number = std::to_string(texture);
        choice +=
          "\tcase " + number + ": return ScfaTextureList[" + number + "].SampleGrad(ScfaListSampler, uv, dx, dy);\n";
      }
      const std::string read =
        "return ScfaTextureList[NonUniformResourceIndex(index)].Sample(scfa_smp_ParticleSampler" +
        std::to_string(lane) + ", uv);";
      EXPECT_EQ(text.find(read) != std::string::npos, text.contains("Texture2D ScfaTextureList[8]"));
      ReplaceAll(text, read, choice + "\t}\n\treturn 0;");
    }
    std::string ramp = "[forcecase] switch (scfaMergeRamp)\n\t{\n";
    for (int texture = 0; texture < kTextureCount; ++texture) {
      const std::string number = std::to_string(texture);
      ramp += "\tcase " + number + ": return ScfaTextureList[" + number + "].SampleLevel(ScfaListSampler, uv, 0);\n";
    }
    ReplaceAll(
      text,
      "return ScfaTextureList[NonUniformResourceIndex(scfaMergeRamp)].SampleLevel(scfa_smp_ParticleSampler1, uv, 0);",
      ramp + "\t}\n\treturn 0;"
    );
    return text;
  }

  /**
   * One mip level, 8 bits a channel.
   */
  struct Level
  {
    int width = 0;
    int height = 0;
    std::vector<std::uint8_t> rgba;
  };

  enum class Mesh
  {
    Square,
    Polygon,  // of eight corners, which the vertex shader places (ParticleTrim.h)
    Vertices, // four plain vertices each, which put their particle together from what they read (AddParticleVertices)
  };

  /**
   * What a draw has to do with the marks, one for each sample of the picture.
   */
  enum class Marks
  {
    None,
    Set,     // marks what it covers, and changes no colour
    Outside, // draws where there is no mark
  };

  class Gpu
  {
  public:
    explicit Gpu(
      const UINT samples = 1U
    )
      : mSamples(samples)
    {
      D3D_FEATURE_LEVEL level{};
      mGood = SUCCEEDED(D3D11CreateDevice(
        nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0U, nullptr, 0U, D3D11_SDK_VERSION, &mDevice, &level, &mContext
      ));
      if (!mGood) {
        return;
      }
      std::mt19937 random(7U);
      for (auto& view : mTextures) {
        std::vector<std::uint8_t> texels(kTextureSize * kTextureSize * 4U);
        for (std::uint8_t& texel : texels) {
          texel = static_cast<std::uint8_t>(random());
        }
        view = MakeTexture(DXGI_FORMAT_R8G8B8A8_UNORM, {{kTextureSize, kTextureSize, texels}});
      }
      const std::vector<float> depth(kTextureSize * kTextureSize, 0.963F); // 21 from the camera, amid the particles
      std::vector<std::uint8_t> depthBytes(depth.size() * sizeof(float));
      std::memcpy(depthBytes.data(), depth.data(), depthBytes.size());
      mDepth = MakeTexture(DXGI_FORMAT_R32_FLOAT, {{kTextureSize, kTextureSize, depthBytes}});
      SetSampler(D3D11_FILTER_MIN_MAG_MIP_LINEAR, D3D11_TEXTURE_ADDRESS_CLAMP);
      D3D11_QUERY_DESC query{D3D11_QUERY_PIPELINE_STATISTICS, 0U};
      mDevice->CreateQuery(&query, &mStatistics);

      D3D11_TEXTURE2D_DESC desc{};
      desc.Width = desc.Height = kSize;
      desc.MipLevels = desc.ArraySize = 1U;
      desc.SampleDesc.Count = mSamples;
      desc.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
      desc.BindFlags = D3D11_BIND_RENDER_TARGET;
      mDevice->CreateTexture2D(&desc, nullptr, &mTarget);
      mDevice->CreateRenderTargetView(mTarget.Get(), nullptr, &mTargetView);
      D3D11_TEXTURE2D_DESC marks = desc;
      marks.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
      marks.BindFlags = D3D11_BIND_DEPTH_STENCIL;
      ComPtr<ID3D11Texture2D> stencil;
      mDevice->CreateTexture2D(&marks, nullptr, &stencil);
      mDevice->CreateDepthStencilView(stencil.Get(), nullptr, &mMarks);
      desc.SampleDesc.Count = 1U;
      mDevice->CreateTexture2D(&desc, nullptr, &mResolved);
      desc.BindFlags = 0U;
      desc.Usage = D3D11_USAGE_STAGING;
      desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
      mDevice->CreateTexture2D(&desc, nullptr, &mStaging);
    }

    [[nodiscard]] bool Good() const
    {
      return mGood;
    }

    std::map<std::string, std::vector<float>> constants; // by the variable's name
    std::uint64_t shaded = 0U;                           // calls of the pixel shader since the last Clear

    void SetTexture(
      const int index,
      const std::vector<Level>& levels
    )
    {
      mTextures[static_cast<std::size_t>(index)] = MakeTexture(DXGI_FORMAT_R8G8B8A8_UNORM, levels);
    }

    void SetSampler(
      const D3D11_FILTER filter,
      const D3D11_TEXTURE_ADDRESS_MODE across
    )
    {
      D3D11_SAMPLER_DESC sampler{};
      sampler.Filter = filter;
      sampler.AddressU = across;
      sampler.AddressV = sampler.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
      sampler.MaxAnisotropy = 16U;
      sampler.MaxLOD = D3D11_FLOAT32_MAX;
      mSampler.Reset();
      mDevice->CreateSamplerState(&sampler, &mSampler);
    }

    void Clear()
    {
      constexpr float kGround[4] = {0.3F, 0.4F, 0.25F, 0.5F};
      mContext->ClearRenderTargetView(mTargetView.Get(), kGround);
      shaded = 0U;
    }

    void ClearMarks()
    {
      mContext->ClearDepthStencilView(mMarks.Get(), D3D11_CLEAR_STENCIL, 1.0F, 0U);
    }

    /**
     * One instanced draw; `textures` are the bucket's two, or the list.
     */
    void Draw(
      const std::string& source,
      const Pass& pass,
      const std::vector<float>& instances,
      const std::vector<int>& textures,
      const Mesh mesh = Mesh::Square,
      const Marks marks = Marks::None
    )
    {
      const bool plain = mesh == Mesh::Vertices;
      const std::string vertexSource = WithEntry(source, pass.vertexShader, plain);
      const ComPtr<ID3DBlob> vertex = Compile(vertexSource, EntryOf(pass.vertexShader), "vs_5_0");
      const ComPtr<ID3DBlob> pixel = Compile(source, EntryOf(pass.pixelShader), "ps_5_0");
      if (vertex == nullptr || pixel == nullptr || instances.empty()) {
        return;
      }
      mContext->ClearState();
      // Kept, as the device translates them at their first draw.
      ComPtr<ID3D11VertexShader>& vertexShader = mVertexShaders[vertex.Get()];
      if (vertexShader == nullptr) {
        mDevice->CreateVertexShader(vertex->GetBufferPointer(), vertex->GetBufferSize(), nullptr, &vertexShader);
      }
      ComPtr<ID3D11PixelShader>& pixelShader = mPixelShaders[pixel.Get()];
      if (pixelShader == nullptr) {
        mDevice->CreatePixelShader(pixel->GetBufferPointer(), pixel->GetBufferSize(), nullptr, &pixelShader);
      }
      mContext->VSSetShader(vertexShader.Get(), nullptr, 0U);
      mContext->PSSetShader(pixelShader.Get(), nullptr, 0U);
      Bind(*vertex.Get(), true, textures);
      Bind(*pixel.Get(), false, textures);

      constexpr D3D11_INPUT_ELEMENT_DESC kLayout[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"POSITION", 1, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 0, D3D11_INPUT_PER_INSTANCE_DATA, 1},
        {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 1, 16, D3D11_INPUT_PER_INSTANCE_DATA, 1},
        {"TEXCOORD", 1, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 24, D3D11_INPUT_PER_INSTANCE_DATA, 1},
        {"TEXCOORD", 2, DXGI_FORMAT_R32G32B32_FLOAT, 1, 40, D3D11_INPUT_PER_INSTANCE_DATA, 1},
        {"TEXCOORD", 3, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 52, D3D11_INPUT_PER_INSTANCE_DATA, 1},
        {"TEXCOORD", 4, DXGI_FORMAT_R32G32B32_FLOAT, 1, 68, D3D11_INPUT_PER_INSTANCE_DATA, 1},
        {"TEXCOORD", 5, DXGI_FORMAT_R32G32B32_FLOAT, 1, 80, D3D11_INPUT_PER_INSTANCE_DATA, 1},
      };
      std::vector<D3D11_INPUT_ELEMENT_DESC> elements(std::begin(kLayout), std::end(kLayout));
      if (plain) {
        elements.clear();
        for (UINT input = 0U; input <= 10U; ++input) {
          const DXGI_FORMAT format = input < 10U ? DXGI_FORMAT_R32G32B32A32_FLOAT : DXGI_FORMAT_R32G32_FLOAT;
          elements.push_back({"TEXCOORD", input, format, 0U, input * 16U, D3D11_INPUT_PER_VERTEX_DATA, 0U});
        }
      }
      ComPtr<ID3D11InputLayout> layout;
      ASSERT_TRUE(SUCCEEDED(mDevice->CreateInputLayout(
        elements.data(),
        static_cast<UINT>(elements.size()),
        vertex->GetBufferPointer(),
        vertex->GetBufferSize(),
        &layout
      )));
      // The engine's two meshes: a square's corners, or eight numbers from 2 on; a fan of triangles from the first.
      const bool polygon = mesh == Mesh::Polygon;
      std::vector<float> places{-1, -1, 1, -1, 1, 1, -1, 1};
      if (polygon) {
        places = {2, 0, 3, 0, 4, 0, 5, 0, 6, 0, 7, 0, 8, 0, 9, 0};
      }
      std::vector<std::uint16_t> fan;
      for (std::uint16_t corner = 2U; corner < places.size() / 2U; ++corner) {
        fan.insert(fan.end(), {std::uint16_t{0U}, static_cast<std::uint16_t>(corner - 1U), corner});
      }
      const std::size_t count = instances.size() / kInstanceFloats;
      if (plain) {
        // A record is six floats a vertex, and its last vertex reads from its start: the first three begin before it.
        constexpr std::size_t kRecord = 24U;
        constexpr std::size_t kBefore = 18U;
        places.assign(kBefore + count * kRecord + kBefore, 0.0F);
        fan.clear();
        for (std::size_t record = 0U; record < count; ++record) {
          std::copy_n(
            instances.begin() + static_cast<std::ptrdiff_t>(record * kInstanceFloats),
            kInstanceFloats,
            places.begin() + static_cast<std::ptrdiff_t>(kBefore + record * kRecord)
          );
          for (const int corner : {0, 1, 2, 0, 2, 3}) {
            fan.push_back(static_cast<std::uint16_t>(record * 4U + static_cast<std::size_t>(corner)));
          }
        }
      }
      const ComPtr<ID3D11Buffer> corners =
        MakeBuffer(places.data(), places.size() * sizeof(float), D3D11_BIND_VERTEX_BUFFER);
      const ComPtr<ID3D11Buffer> indices =
        MakeBuffer(fan.data(), fan.size() * sizeof(std::uint16_t), D3D11_BIND_INDEX_BUFFER);
      const ComPtr<ID3D11Buffer> data =
        MakeBuffer(instances.data(), instances.size() * sizeof(float), D3D11_BIND_VERTEX_BUFFER);
      ID3D11Buffer* const buffers[] = {corners.Get(), data.Get()};
      const UINT kStrides[] = {(plain ? 6U : 2U) * UINT{sizeof(float)}, kInstanceFloats * sizeof(float)};
      constexpr UINT kOffsets[] = {0U, 0U};
      mContext->IASetInputLayout(layout.Get());
      mContext->IASetVertexBuffers(0U, 2U, buffers, kStrides, kOffsets);
      mContext->IASetIndexBuffer(indices.Get(), DXGI_FORMAT_R16_UINT, 0U);
      mContext->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

      const ComPtr<ID3D11BlendState> blend = MakeBlend(pass.blend, marks != Marks::Set);
      mContext->OMSetBlendState(blend.Get(), nullptr, 0xFFFFFFFFU);
      D3D11_RASTERIZER_DESC raster{};
      raster.FillMode = D3D11_FILL_SOLID;
      raster.CullMode = D3D11_CULL_NONE;
      raster.DepthClipEnable = TRUE;
      raster.MultisampleEnable = mSamples > 1U ? TRUE : FALSE;
      ComPtr<ID3D11RasterizerState> rasterizer;
      mDevice->CreateRasterizerState(&raster, &rasterizer);
      mContext->RSSetState(rasterizer.Get());
      const D3D11_VIEWPORT viewport{0.0F, 0.0F, kSize, kSize, 0.0F, 1.0F};
      mContext->RSSetViewports(1U, &viewport);
      D3D11_DEPTH_STENCIL_DESC depthStencil{};
      depthStencil.DepthFunc = D3D11_COMPARISON_ALWAYS;
      depthStencil.StencilEnable = marks != Marks::None ? TRUE : FALSE;
      depthStencil.StencilReadMask = depthStencil.StencilWriteMask = 1U;
      depthStencil.FrontFace = {
        D3D11_STENCIL_OP_KEEP,
        D3D11_STENCIL_OP_KEEP,
        marks == Marks::Set ? D3D11_STENCIL_OP_REPLACE : D3D11_STENCIL_OP_KEEP,
        marks == Marks::Set ? D3D11_COMPARISON_ALWAYS : D3D11_COMPARISON_NOT_EQUAL
      };
      depthStencil.BackFace = depthStencil.FrontFace;
      ComPtr<ID3D11DepthStencilState> depthStencilState;
      mDevice->CreateDepthStencilState(&depthStencil, &depthStencilState);
      mContext->OMSetDepthStencilState(depthStencilState.Get(), 1U);
      mContext->OMSetRenderTargets(1U, mTargetView.GetAddressOf(), marks != Marks::None ? mMarks.Get() : nullptr);
      mContext->Begin(mStatistics.Get());
      mContext->DrawIndexedInstanced(static_cast<UINT>(fan.size()), plain ? 1U : static_cast<UINT>(count), 0U, 0, 0U);
      mContext->End(mStatistics.Get());
      D3D11_QUERY_DATA_PIPELINE_STATISTICS statistics{};
      while (mContext->GetData(mStatistics.Get(), &statistics, sizeof(statistics), 0U) == S_FALSE) {}
      shaded += statistics.PSInvocations;
      mContext->ClearState();
    }

    [[nodiscard]] std::vector<Colour> Picture()
    {
      if (mSamples > 1U) {
        mContext->ResolveSubresource(mResolved.Get(), 0U, mTarget.Get(), 0U, DXGI_FORMAT_R32G32B32A32_FLOAT);
      }
      mContext->CopyResource(mStaging.Get(), mSamples > 1U ? mResolved.Get() : mTarget.Get());
      D3D11_MAPPED_SUBRESOURCE mapped{};
      std::vector<Colour> picture;
      if (SUCCEEDED(mContext->Map(mStaging.Get(), 0U, D3D11_MAP_READ, 0U, &mapped))) {
        for (int y = 0; y < kSize; ++y) {
          const auto* const row = reinterpret_cast<const Colour*>(
            static_cast<const std::uint8_t*>(mapped.pData) + static_cast<std::size_t>(y) * mapped.RowPitch
          );
          picture.insert(picture.end(), row, row + kSize);
        }
        mContext->Unmap(mStaging.Get(), 0U);
      }
      return picture;
    }

  private:
    [[nodiscard]] static std::string EntryOf(
      const std::string& call
    )
    {
      const std::string name = call.substr(0U, call.find('('));
      std::string entry = name;
      for (const char c : call.substr(name.size())) {
        entry += c == 't' ? "_1" : (c == 'f' ? "_0" : ""); // of true and false
      }
      return entry;
    }

    /**
     * Adds the entry point of a vertex shader called with arguments, as an effect file's `compile` makes it.
     */
    [[nodiscard]] static std::string WithEntry(
      const std::string& source,
      const std::string& call,
      const bool plain
    )
    {
      const std::string entry = EntryOf(call);
      const std::size_t open = call.find('(');
      const std::string arguments = call.substr(open + 1U, call.rfind(')') - open - 1U);
      if (arguments.empty()) {
        return source;
      }
      if (plain) {
        std::string inputs;
        std::string names;
        for (int input = 0; input <= 10; ++input) {
          const std::string number = std::to_string(input);
          inputs += (input < 10 ? "float4 i" : "float2 i") + number + " : TEXCOORD" + number + ", ";
          names += "i" + number + ", ";
        }
        return source + "\nWORLD_OUTPUT " + entry + "(" + inputs + "uint v : SV_VertexID)\n{\n\treturn " +
          call.substr(0U, open) + "(" + names + "v, " + arguments + ");\n}\n";
      }
      return source + "\nWORLD_OUTPUT " + entry +
        "(float2 a : POSITION0, float4 b : POSITION1, float2 c : TEXCOORD0, float4 d : TEXCOORD1, "
        "float3 e : TEXCOORD2, float4 f : TEXCOORD3, float3 g : TEXCOORD4, float3 h : TEXCOORD5)\n{\n\treturn " +
        call.substr(0U, open) + "(a, b, c, d, e, f, g, h, " + arguments + ");\n}\n";
    }

    [[nodiscard]] ComPtr<ID3DBlob> Compile(
      const std::string& source,
      const std::string& entry,
      const char* const profile
    )
    {
      ComPtr<ID3DBlob>& code = mCompiled[entry + "|" + source];
      if (code == nullptr) {
        ComPtr<ID3DBlob> errors;
        if (
          FAILED(D3DCompile(
            source.data(),
            source.size(),
            "particle",
            nullptr,
            nullptr,
            entry.c_str(),
            profile,
            D3DCOMPILE_ENABLE_BACKWARDS_COMPATIBILITY,
            0U,
            &code,
            &errors
          ))
        ) {
          ADD_FAILURE() << entry << ": " << (errors ? static_cast<const char*>(errors->GetBufferPointer()) : "?");
        }
      }
      return code;
    }

    [[nodiscard]] ComPtr<ID3D11Buffer> MakeBuffer(
      const void* const data,
      const std::size_t bytes,
      const UINT bind
    )
    {
      D3D11_BUFFER_DESC desc{};
      desc.ByteWidth = static_cast<UINT>(bytes);
      desc.BindFlags = bind;
      const D3D11_SUBRESOURCE_DATA initial{data, 0U, 0U};
      ComPtr<ID3D11Buffer> buffer;
      mDevice->CreateBuffer(&desc, &initial, &buffer);
      return buffer;
    }

    [[nodiscard]] ComPtr<ID3D11ShaderResourceView> MakeTexture(
      const DXGI_FORMAT format, // of four bytes
      const std::vector<Level>& levels
    )
    {
      D3D11_TEXTURE2D_DESC desc{};
      desc.Width = static_cast<UINT>(levels.front().width);
      desc.Height = static_cast<UINT>(levels.front().height);
      desc.MipLevels = static_cast<UINT>(levels.size());
      desc.ArraySize = desc.SampleDesc.Count = 1U;
      desc.Format = format;
      desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
      std::vector<D3D11_SUBRESOURCE_DATA> initial;
      for (const Level& level : levels) {
        initial.push_back({level.rgba.data(), 4U * static_cast<UINT>(level.width), 0U});
      }
      ComPtr<ID3D11Texture2D> texture;
      ComPtr<ID3D11ShaderResourceView> view;
      mDevice->CreateTexture2D(&desc, initial.data(), &texture);
      mDevice->CreateShaderResourceView(texture.Get(), nullptr, &view);
      return view;
    }

    [[nodiscard]] ComPtr<ID3D11BlendState> MakeBlend(
      const std::string& name,
      const bool writes
    )
    {
      struct Known
      {
        const char* name;
        D3D11_BLEND source;
        D3D11_BLEND destination;
        UINT8 mask;
      };
      constexpr Known kKnown[] = {
        {"AlphaBlend_SrcAlpha_InvSrcAlpha_Write_RGB", D3D11_BLEND_SRC_ALPHA, D3D11_BLEND_INV_SRC_ALPHA, 7U},
        {"AlphaBlend_SrcAlpha_InvSrcAlpha_Write_RGBA", D3D11_BLEND_SRC_ALPHA, D3D11_BLEND_INV_SRC_ALPHA, 15U},
        {"AlphaBlend_Zero_InvSrcColor_Write_RGBA", D3D11_BLEND_ZERO, D3D11_BLEND_INV_SRC_COLOR, 15U},
        {"AlphaBlend_InvDestColor_InvSrcColor_Write_RGBA", D3D11_BLEND_INV_DEST_COLOR, D3D11_BLEND_INV_SRC_COLOR, 15U},
        {"AlphaBlend_SrcAlpha_One_Write_RGBA", D3D11_BLEND_SRC_ALPHA, D3D11_BLEND_ONE, 15U},
        {"AlphaBlend_One_InvSrcAlpha_Write_RGBA", D3D11_BLEND_ONE, D3D11_BLEND_INV_SRC_ALPHA, 15U},
        {"AlphaBlend_Zero_InvSrcColor", D3D11_BLEND_ZERO, D3D11_BLEND_INV_SRC_COLOR, 15U},
        {"AlphaBlend_InvDestColor_InvSrcColor", D3D11_BLEND_INV_DEST_COLOR, D3D11_BLEND_INV_SRC_COLOR, 15U},
        {"AlphaBlend_SrcAlpha_One", D3D11_BLEND_SRC_ALPHA, D3D11_BLEND_ONE, 15U},
        {"AlphaBlend_SrcAlpha_One_Write_RGB", D3D11_BLEND_SRC_ALPHA, D3D11_BLEND_ONE, 7U},
        {"AlphaBlend_One_InvSrcAlpha_Write_RGB", D3D11_BLEND_ONE, D3D11_BLEND_INV_SRC_ALPHA, 7U},
      };
      const Known* const known = std::find_if(std::begin(kKnown), std::end(kKnown), [&](const Known& one) {
        return name == one.name;
      });
      ComPtr<ID3D11BlendState> state;
      if (known == std::end(kKnown)) {
        ADD_FAILURE() << "blend " << name << " not known";
        return state;
      }
      D3D11_BLEND_DESC desc{};
      D3D11_RENDER_TARGET_BLEND_DESC& target = desc.RenderTarget[0];
      target.BlendEnable = TRUE;
      target.SrcBlend = known->source;
      target.DestBlend = known->destination;
      target.BlendOp = target.BlendOpAlpha = D3D11_BLEND_OP_ADD;
      target.SrcBlendAlpha = D3D11_BLEND_ONE;
      target.DestBlendAlpha = D3D11_BLEND_ONE;
      target.RenderTargetWriteMask = writes ? known->mask : UINT8{0U};
      mDevice->CreateBlendState(&desc, &state);
      return state;
    }

    /**
     * Puts the constants, textures and samplers where the compiled shader wants them.
     */
    void Bind(
      ID3DBlob& code,
      const bool vertex,
      const std::vector<int>& textures
    )
    {
      ComPtr<ID3D11ShaderReflection> reflection;
      ASSERT_TRUE(SUCCEEDED(D3DReflect(code.GetBufferPointer(), code.GetBufferSize(), IID_PPV_ARGS(&reflection))));
      D3D11_SHADER_DESC shader{};
      reflection->GetDesc(&shader);
      for (UINT index = 0U; index < shader.BoundResources; ++index) {
        D3D11_SHADER_INPUT_BIND_DESC bound{};
        reflection->GetResourceBindingDesc(index, &bound);
        const std::string name = bound.Name;
        if (bound.Type == D3D_SIT_CBUFFER) {
          BindConstants(*reflection->GetConstantBufferByName(bound.Name), bound.BindPoint, vertex);
        } else if (bound.Type == D3D_SIT_SAMPLER) {
          if (vertex) {
            mContext->VSSetSamplers(bound.BindPoint, 1U, mSampler.GetAddressOf());
          } else {
            mContext->PSSetSamplers(bound.BindPoint, 1U, mSampler.GetAddressOf());
          }
        } else if (bound.Type == D3D_SIT_TEXTURE) {
          for (UINT place = 0U; place < bound.BindCount; ++place) {
            ID3D11ShaderResourceView* view = mDepth.Get();
            if (name.starts_with("ScfaTextureList")) {
              const std::size_t bracket = name.find('[');
              const std::size_t at =
                place + (bracket != std::string::npos ? std::stoul(name.substr(bracket + 1U)) : 0U);
              view = at < textures.size() ? mTextures[static_cast<std::size_t>(textures[at])].Get() : nullptr;
            } else if (name.starts_with("Particle")) {
              view = mTextures[static_cast<std::size_t>(textures[name.contains('1') ? 1U : 0U])].Get();
            } else if (name.starts_with("Background")) {
              view = mTextures[static_cast<std::size_t>(kTextureCount - 1)].Get();
            } else {
              ASSERT_TRUE(name.contains("Depth")) << name;
            }
            if (vertex) {
              mContext->VSSetShaderResources(bound.BindPoint + place, 1U, &view);
            } else {
              mContext->PSSetShaderResources(bound.BindPoint + place, 1U, &view);
            }
          }
        }
      }
    }

    void BindConstants(
      ID3D11ShaderReflectionConstantBuffer& buffer,
      const UINT slot,
      const bool vertex
    )
    {
      D3D11_SHADER_BUFFER_DESC desc{};
      buffer.GetDesc(&desc);
      std::vector<std::uint8_t> bytes(desc.Size);
      for (UINT index = 0U; index < desc.Variables; ++index) {
        D3D11_SHADER_VARIABLE_DESC variable{};
        buffer.GetVariableByIndex(index)->GetDesc(&variable);
        if (variable.DefaultValue != nullptr) {
          std::memcpy(bytes.data() + variable.StartOffset, variable.DefaultValue, variable.Size);
        }
        const auto value = constants.find(variable.Name);
        if (value != constants.end()) {
          std::memcpy(
            bytes.data() + variable.StartOffset,
            value->second.data(),
            std::min<std::size_t>(variable.Size, value->second.size() * sizeof(float))
          );
        }
      }
      const ComPtr<ID3D11Buffer> made = MakeBuffer(bytes.data(), bytes.size(), D3D11_BIND_CONSTANT_BUFFER);
      if (vertex) {
        mContext->VSSetConstantBuffers(slot, 1U, made.GetAddressOf());
      } else {
        mContext->PSSetConstantBuffers(slot, 1U, made.GetAddressOf());
      }
    }

    UINT mSamples = 1U;
    bool mGood = false;
    ComPtr<ID3D11Device> mDevice;
    ComPtr<ID3D11DeviceContext> mContext;
    ComPtr<ID3D11Texture2D> mTarget;
    ComPtr<ID3D11Texture2D> mResolved;
    ComPtr<ID3D11Texture2D> mStaging;
    ComPtr<ID3D11Query> mStatistics;
    ComPtr<ID3D11RenderTargetView> mTargetView;
    ComPtr<ID3D11DepthStencilView> mMarks;
    ComPtr<ID3D11SamplerState> mSampler;
    std::array<ComPtr<ID3D11ShaderResourceView>, kTextureCount> mTextures;
    ComPtr<ID3D11ShaderResourceView> mDepth;
    std::map<std::string, ComPtr<ID3DBlob>> mCompiled;
    std::map<ID3DBlob*, ComPtr<ID3D11VertexShader>> mVertexShaders;
    std::map<ID3DBlob*, ComPtr<ID3D11PixelShader>> mPixelShaders;
  };

  /**
   * The matrices, in the columns the compiler lays them out in: a camera that looks along -z from above.
   */
  inline void SetCamera(
    Gpu& gpu
  )
  {
    using Matrix = std::array<std::array<float, 4>, 4>; // rows, for row vectors
    const auto times = [](const Matrix& a, const Matrix& b) {
      Matrix c{};
      for (int row = 0; row < 4; ++row) {
        for (int column = 0; column < 4; ++column) {
          for (int k = 0; k < 4; ++k) {
            c[row][column] += a[row][k] * b[k][column];
          }
        }
      }
      return c;
    };
    const auto columns = [](const Matrix& m) {
      std::vector<float> out;
      for (int column = 0; column < 4; ++column) {
        for (int row = 0; row < 4; ++row) {
          out.push_back(m[row][column]);
        }
      }
      return out;
    };
    const float c = std::cos(0.7F);
    const float s = std::sin(0.7F);
    const Matrix view{{{1, 0, 0, 0}, {0, c, s, 0}, {0, -s, c, 0}, {0, 0, -20, 1}}};
    const Matrix inverse{{{1, 0, 0, 0}, {0, c, -s, 0}, {0, s, c, 0}, {0, 20 * s, 20 * c, 1}}};
    const float nearest = 1.0F;
    const float farthest = 100.0F;
    const float depth = farthest / (nearest - farthest);
    const Matrix projection{{{2, 0, 0, 0}, {0, 2, 0, 0}, {0, 0, depth, -1}, {0, 0, nearest * depth, 0}}};
    gpu.constants["ViewMatrix"] = columns(view);
    gpu.constants["InverseViewMatrix"] = columns(inverse);
    gpu.constants["Projection"] = columns(projection);
    gpu.constants["WorldToProjection"] = columns(times(view, projection));
    gpu.constants["time"] = {10.0F};
    gpu.constants["SoftParams"] = {3.0F, 1.0F, 1.0F / 256.0F, 0.0F};
    gpu.constants["LRScene"] = {kSize, kSize, 1.0F / kSize, 1.0F / kSize};
    gpu.constants["FlashParams"] = {0.3F, 2.5F, 6.0F, 0.0F};
    gpu.constants["HdrCover"] = {0.6F, 0.0F, 0.0F, 0.0F};
  }

  [[nodiscard]] inline std::vector<float> Particles(
    std::mt19937& random,
    const int count
  )
  {
    std::uniform_real_distribution<float> unit(-1.0F, 1.0F);
    std::vector<float> values;
    for (int index = 0; index < count; ++index) {
      const float lifetime = 4.0F + 3.0F * std::fabs(unit(random));
      const float resistance = 0.3F + 0.2F * unit(random);
      values.insert(
        values.end(),
        {
          6.0F * unit(random), // position and angle
          4.0F * unit(random),
          6.0F * unit(random),
          3.0F * unit(random),
          1.2F + 0.8F * unit(random), // size, and what it gains
          0.1F * unit(random),
          0.8F * unit(random), // velocity and turning
          0.8F * unit(random),
          0.8F * unit(random),
          0.3F * unit(random),
          0.1F * unit(random), // acceleration
          0.1F * unit(random),
          0.1F * unit(random),
          8.0F + 2.0F * unit(random), // birth, some have ended by now
          lifetime,
          0.9F, // frames, and the width of one
          0.25F,
          0.5F * std::fabs(unit(random)), // texture row, ramp row, height of a row
          std::fabs(unit(random)),
          0.5F,
          resistance,
          1.0F / resistance,
          1.0F / (resistance * resistance),
        }
      );
    }
    return values;
  }
} // namespace particle_gpu

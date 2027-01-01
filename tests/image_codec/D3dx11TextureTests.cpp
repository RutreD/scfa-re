// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: the texture loads through d3dx11_43.dll (D3dx11Texture.h). A loader that faults
// takes the DLL's place, so that every kind of load falls back to DirectXTex, on x86 as well.

#include <gtest/gtest.h>

#include <cstdint>
#include <cstring>
#include <vector>

#include <wrl/client.h>

#include "scfa/gal/backends/common/D3dx11Texture.h"
#include "scfa/gal/backends/common/ImageCodec.h"

namespace
{
  using Microsoft::WRL::ComPtr;
  using scfa::gal::imaging::CreateTextureFromMemory;
  using scfa::gal::imaging::Image;
  using scfa::gal::imaging::ImageCodec;
  using Bytes = std::vector<std::uint8_t>;

  HRESULT WINAPI FaultingLoader(
    ID3D11Device*,
    LPCVOID,
    SIZE_T,
    D3DX11_IMAGE_LOAD_INFO*,
    ID3DX11ThreadPump*,
    ID3D11Resource**,
    HRESULT*
  )
  {
    volatile std::uintptr_t wild = ~std::uintptr_t{15U};
    return *reinterpret_cast<const volatile HRESULT*>(wild);
  }

  HRESULT WINAPI RefusingLoader(
    ID3D11Device*,
    LPCVOID,
    SIZE_T,
    D3DX11_IMAGE_LOAD_INFO*,
    ID3DX11ThreadPump*,
    ID3D11Resource**,
    HRESULT*
  )
  {
    return D3D11_ERROR_FILE_NOT_FOUND;
  }

  [[nodiscard]] Bytes DdsFile(
    const DXGI_FORMAT format,
    const std::uint32_t side,
    const bool cube = false
  )
  {
    Image image;
    image.Allocate(format, side, side, 1U, cube ? 6U : 1U);
    image.cube = cube;
    std::uint32_t state = 0x12345678U;
    for (std::uint8_t& byte : image.bytes) {
      state = state * 1664525U + 1013904223U;
      byte = static_cast<std::uint8_t>(state >> 24U);
    }
    Bytes file;
    EXPECT_HRESULT_SUCCEEDED(ImageCodec::WriteDds(image, file));
    return file;
  }

  /**
   * An 8x8x4 volume of B8G8R8A8 with one level, which WriteDds doesn't write.
   */
  [[nodiscard]] Bytes VolumeFile()
  {
    std::uint32_t header[32] = {};
    std::memcpy(header, "DDS ", 4U);
    header[1] = 124U;
    header[2] = 0x801007U; // caps, height, width, pixel format, depth
    header[3] = 8U;
    header[4] = 8U;
    header[6] = 4U;
    header[19] = 32U;
    header[20] = 0x41U; // RGB with alpha
    header[22] = 32U;
    header[23] = 0x00FF0000U;
    header[24] = 0x0000FF00U;
    header[25] = 0x000000FFU;
    header[26] = 0xFF000000U;
    header[27] = 0x401008U; // complex, texture, mip map
    header[28] = 0x200000U; // volume
    Bytes file(sizeof(header) + 8U * 8U * 4U * 4U);
    std::memcpy(file.data(), header, sizeof(header));
    for (std::size_t at = sizeof(header); at < file.size(); ++at) {
      file[at] = static_cast<std::uint8_t>(at * 7U);
    }
    return file;
  }

  class D3dx11Texture : public ::testing::Test
  {
  protected:
    void SetUp() override
    {
      ASSERT_HRESULT_SUCCEEDED(
        ::D3D11CreateDevice(
          nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0U, nullptr, 0U, D3D11_SDK_VERSION, &device, nullptr, &context
        )
      );
      module = ::LoadLibraryA("d3dx11_43.dll");
      if (module != nullptr) {
        d3dx = reinterpret_cast<decltype(d3dx)>(::GetProcAddress(module, "D3DX11CreateTextureFromMemory"));
      }
    }

    void TearDown() override
    {
      if (module != nullptr) {
        ::FreeLibrary(module);
      }
    }

    /**
     * The first level's bytes of a 2D texture's first slice.
     */
    [[nodiscard]] Bytes FirstLevel(
      ID3D11Texture2D* const texture,
      const std::uint32_t rowBytes,
      const std::uint32_t rows
    )
    {
      D3D11_TEXTURE2D_DESC desc{};
      texture->GetDesc(&desc);
      desc.Usage = D3D11_USAGE_STAGING;
      desc.BindFlags = 0U;
      desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
      desc.MiscFlags = 0U;
      ComPtr<ID3D11Texture2D> staging;
      D3D11_MAPPED_SUBRESOURCE mapped{};
      Bytes bytes;
      EXPECT_HRESULT_SUCCEEDED(device->CreateTexture2D(&desc, nullptr, &staging));
      context->CopyResource(staging.Get(), texture);
      EXPECT_HRESULT_SUCCEEDED(context->Map(staging.Get(), 0U, D3D11_MAP_READ, 0U, &mapped));
      for (std::uint32_t row = 0U; row < rows; ++row) {
        const auto* const from = static_cast<const std::uint8_t*>(mapped.pData) + std::size_t{row} * mapped.RowPitch;
        bytes.insert(bytes.end(), from, from + rowBytes);
      }
      context->Unmap(staging.Get(), 0U);
      return bytes;
    }

    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    HMODULE module = nullptr;
    decltype(&::D3DX11CreateTextureFromMemory) d3dx = nullptr;
  };
} // namespace

// Each load the engine asks D3DX11 for gives a texture of the same kind when the DLL faults on it.
TEST_F(
  D3dx11Texture,
  AFaultGivesTheTextureThatWasAskedFor
)
{
  if (d3dx == nullptr) {
    GTEST_SKIP() << "no d3dx11_43.dll to compare with";
  }
  D3DX11_IMAGE_LOAD_INFO codec; // ImageCodec::DecodeWithD3dx
  codec.Usage = D3D11_USAGE_STAGING;
  codec.BindFlags = 0U;
  codec.CpuAccessFlags = D3D11_CPU_ACCESS_READ;
  codec.MiscFlags = 0U;
  D3DX11_IMAGE_LOAD_INFO update; // DeviceD3D11::UpdateSurface
  update.Width = 32U;
  update.Height = 32U;
  update.MipLevels = 3U;
  update.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
  update.Usage = D3D11_USAGE_DEFAULT;
  update.BindFlags = D3D11_BIND_SHADER_RESOURCE;
  update.CpuAccessFlags = 0U;
  update.MiscFlags = 0U;
  D3DX11_IMAGE_LOAD_INFO blocks; // DeviceD3D11::GetTexture2D
  blocks.MipLevels = 1U;
  blocks.Format = DXGI_FORMAT_BC3_UNORM;
  blocks.Usage = D3D11_USAGE_STAGING;
  blocks.BindFlags = 0U;
  blocks.CpuAccessFlags = D3D11_CPU_ACCESS_READ;
  blocks.Filter = D3DX11_FILTER_NONE;

  const struct
  {
    const char* what;
    Bytes file;
    D3DX11_IMAGE_LOAD_INFO* loadInfo;
  } kLoads[] = {
    {"a texture without levels", DdsFile(DXGI_FORMAT_BC1_UNORM, 64U), nullptr},
    {"a cube without levels", DdsFile(DXGI_FORMAT_BC1_UNORM, 64U, true), nullptr},
    {"a volume", VolumeFile(), nullptr},
    {"a cube for the codec", DdsFile(DXGI_FORMAT_BC1_UNORM, 64U, true), &codec},
    {"another size, format and level count", DdsFile(DXGI_FORMAT_R8G8B8A8_UNORM, 64U), &update},
    {"one level of blocks round 18x18", DdsFile(DXGI_FORMAT_R8G8B8A8_UNORM, 18U), &blocks},
    {"one level of blocks of a cube", DdsFile(DXGI_FORMAT_BC1_UNORM, 64U, true), &blocks},
  };
  for (const auto& load : kLoads) {
    SCOPED_TRACE(load.what);
    ComPtr<ID3D11Resource> expected;
    ComPtr<ID3D11Resource> made;
    ASSERT_HRESULT_SUCCEEDED(
      d3dx(device.Get(), load.file.data(), load.file.size(), load.loadInfo, nullptr, &expected, nullptr)
    );
    ASSERT_HRESULT_SUCCEEDED(
      CreateTextureFromMemory(&FaultingLoader, device.Get(), load.file.data(), load.file.size(), load.loadInfo, &made)
    );
    ComPtr<ID3D11Texture3D> expectedVolume;
    if (SUCCEEDED(expected.As(&expectedVolume))) {
      ComPtr<ID3D11Texture3D> madeVolume;
      ASSERT_HRESULT_SUCCEEDED(made.As(&madeVolume));
      D3D11_TEXTURE3D_DESC want{};
      D3D11_TEXTURE3D_DESC have{};
      expectedVolume->GetDesc(&want);
      madeVolume->GetDesc(&have);
      EXPECT_EQ(std::memcmp(&want, &have, sizeof(want)), 0);
      continue;
    }
    ComPtr<ID3D11Texture2D> expectedTexture;
    ComPtr<ID3D11Texture2D> madeTexture;
    ASSERT_HRESULT_SUCCEEDED(expected.As(&expectedTexture));
    ASSERT_HRESULT_SUCCEEDED(made.As(&madeTexture));
    D3D11_TEXTURE2D_DESC want{};
    D3D11_TEXTURE2D_DESC have{};
    expectedTexture->GetDesc(&want);
    madeTexture->GetDesc(&have);
    EXPECT_EQ(std::memcmp(&want, &have, sizeof(want)), 0)
      << "format " << want.Format << ", then " << have.Format << "; " << want.Width << "x" << want.Height << ", then "
      << have.Width << "x" << have.Height << "; levels " << want.MipLevels << ", then " << have.MipLevels << "; misc "
      << want.MiscFlags << ", then " << have.MiscFlags;
  }
}

/**
 * The picture is Existing_ImageCodec.PictureD3dxFaultsOn's.
 */
TEST_F(
  D3dx11Texture,
  APictureTheDllFaultsOnBecomesATexture
)
{
  if (d3dx == nullptr) {
    GTEST_SKIP() << "no d3dx11_43.dll";
  }
  Image source;
  source.Allocate(DXGI_FORMAT_BC1_UNORM, 8U, 8U, 1U, 1U);
  source.bytes = {0xb5, 0xa7, 0xfe, 0x87, 0xa5, 0x60, 0x8e, 0x04, 0x9e, 0x9f, 0xe9, 0x8f, 0x00, 0x93, 0xd2, 0x36,
                  0xab, 0x9f, 0x1e, 0x87, 0x11, 0xa6, 0xc5, 0xe7, 0xeb, 0xef, 0x9d, 0x87, 0x6b, 0xa2, 0x87, 0x35};
  Bytes file;
  ASSERT_HRESULT_SUCCEEDED(ImageCodec::WriteDds(source, file));
  D3DX11_IMAGE_INFO sourceInfo{};
  D3DX11_IMAGE_LOAD_INFO loadInfo;
  loadInfo.pSrcInfo = &sourceInfo;
  ComPtr<ID3D11Resource> made;
  ASSERT_HRESULT_SUCCEEDED(CreateTextureFromMemory(d3dx, device.Get(), file.data(), file.size(), &loadInfo, &made));
  EXPECT_EQ(sourceInfo.Width, 8U);
  EXPECT_EQ(sourceInfo.Height, 8U);
  ComPtr<ID3D11Texture2D> texture;
  ASSERT_HRESULT_SUCCEEDED(made.As(&texture));
  D3D11_TEXTURE2D_DESC desc{};
  texture->GetDesc(&desc);
  EXPECT_EQ(desc.MipLevels, 4U);
  EXPECT_EQ(FirstLevel(texture.Get(), 16U, 2U), source.bytes);
}

TEST_F(
  D3dx11Texture,
  ARefusalStaysARefusal
)
{
  const Bytes file = DdsFile(DXGI_FORMAT_BC1_UNORM, 8U);
  ComPtr<ID3D11Resource> made;
  EXPECT_EQ(
    CreateTextureFromMemory(&RefusingLoader, device.Get(), file.data(), file.size(), nullptr, &made),
    D3D11_ERROR_FILE_NOT_FOUND
  );
  EXPECT_EQ(made.Get(), nullptr);
  const Bytes noPicture(64U, 0x5AU);
  EXPECT_HRESULT_FAILED(
    CreateTextureFromMemory(&FaultingLoader, device.Get(), noPicture.data(), noPicture.size(), nullptr, &made)
  );
  EXPECT_EQ(made.Get(), nullptr);
}

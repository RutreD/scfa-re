// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later

// What the graphics layer calls outside the files that scfa_gal_tests links. The engine's own files for it lead to its
// memory pool, its reflection and from there to the whole game.

#include <Windows.h>

#include <d3d11.h>

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <memory>

#include "scfa/core/streams/MemBufferStream.h"
#include "scfa/core/utils/Global.h"

scfa::MemBuffer<char> scfa::AllocMemBuffer(
  const std::size_t size
)
{
  char* const bytes = static_cast<char*>(std::calloc(size, 1U));
  return {std::shared_ptr<char>(bytes, &std::free), bytes, bytes == nullptr ? nullptr : bytes + size};
}

void scfa::HandleAssertFailure(
  const char* const msg,
  const int lineNum,
  const char* const file
)
{
  Die("%s(%d): %s", file, lineNum, msg);
}

void scfa::Die(
  const char* const args,
  ...
)
{
  std::va_list values;
  va_start(values, args);
  std::vfprintf(stderr, args, values);
  va_end(values);
  std::fputc('\n', stderr);
  std::abort();
}

void scfa::SetThreadName(
  unsigned int,
  const char*
)
{}

/**
 * Effects 11 makes its objects on a device, and these tests have none.
 */
extern "C" HRESULT WINAPI D3DX11CreateEffectFromMemory(
  LPCVOID,
  SIZE_T,
  UINT,
  ID3D11Device*,
  struct ID3DX11Effect**,
  LPCSTR
)
{
  scfa::Die("D3DX11CreateEffectFromMemory needs a device");
}

// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/render/lighting/MapGroundColour.h"

#include "moho/render/lighting/SkyIrradiance.h"

#include "moho/render/lights/LightTexture.h"
#include "moho/sim/CWldMap.h"
#include "moho/sim/CWldSession.h"

#include <memory>
#include <mutex>
#include <vector>

namespace moho::lighting
{
  namespace
  {
    struct Remembered
    {
      const void* sheet = nullptr;
      bool known = false;
      float rgb[3] = {0.0f, 0.0f, 0.0f};
    };

    /**
     * The last few previews' colours (a lobby loads one per map it lists; the game's map is among the newest).
     */
    constexpr std::size_t kRemembered = 32;
    std::mutex gLock;
    std::vector<Remembered> gColours;
  } // namespace

  void NoteMapPreviewColour(
    const void* const sheet,
    const std::uint8_t* const dds,
    const std::size_t size
  )
  {
    if (sheet == nullptr || dds == nullptr || size == 0) {
      return;
    }
    lights::Rgba8Image image;
    Remembered entry;
    entry.sheet = sheet;
    // a failed read is remembered too: a new sheet at a freed one's address must not take the old map's colour
    entry.known = lights::DecodeDds(dds, size, 64, image) && MapGroundColourFromImage(image, entry.rgb);
    const std::lock_guard<std::mutex> lock(gLock);
    for (Remembered& known : gColours) {
      if (known.sheet == sheet) {
        known = entry;
        return;
      }
    }
    if (gColours.size() >= kRemembered) {
      gColours.erase(gColours.begin());
    }
    gColours.push_back(entry);
  }

  bool ActiveMapGroundColour(
    float (&out)[3]
  )
  {
    CWldSession* const session = WLD_GetActiveSession();
    if (session == nullptr || session->mWldMap == nullptr || session->mWldMap->mMapPreviewChunk == nullptr) {
      return false;
    }
    const std::shared_ptr<ID3DTextureSheet> sheet = session->mWldMap->mMapPreviewChunk->GetTextureSheet();
    if (!sheet) {
      return false;
    }
    const std::lock_guard<std::mutex> lock(gLock);
    for (const Remembered& known : gColours) {
      if (known.sheet == sheet.get()) {
        if (!known.known) {
          return false;
        }
        out[0] = known.rgb[0];
        out[1] = known.rgb[1];
        out[2] = known.rgb[2];
        return true;
      }
    }
    return false;
  }
} // namespace moho::lighting

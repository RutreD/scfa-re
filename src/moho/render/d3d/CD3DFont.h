// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <limits>

#include "platform/Platform.h"

#include "scfa/core/containers/String.h"
#include "scfa/core/utils/SharedPtrUtils.h"
#include "legacy/containers/Vector.h"
#include "moho/math/Vector3f.h"
#include "moho/misc/CountedObject.h"
#include "moho/render/d3d/CD3DFontTypes.h"
#include "moho/math/Vector2.h"

namespace moho
{
  class CD3DPrimBatcher;
  struct MsdfRetainedText; // moho/render/font/MsdfTextGpuRenderer.h

  class CD3DFont : public CountedObject
  {
  public:
    struct SKerningPair
    {
      wchar_t mLeft;
      wchar_t mRight;
      float mAmount;
    };

    using SCharInfo = CD3DFontCharInfo;

    using SCharInfoPage = fa::vector<SCharInfo>;
    using SCharInfoPages = fa::vector<SCharInfoPage>;
    using KerningPairVector = fa::vector<SKerningPair>;

    /**
     * Looks up or creates one cached D3D font object for point-size + face-name.
     */
    [[nodiscard]] static CountedPtr<CD3DFont> Create(std::int32_t pointSize, scfa::StrArg faceName);

    /**
     * HFONT Initializes D3D font metrics, glyph-page cache lanes, and kerning pairs from one Win32 font handle.
     */
    explicit CD3DFont(HFONT font);

    /**
     * Releases Win32 font/DC/bitmap resources and tears down glyph + kerning
     * container ownership lanes.
     */
    ~CD3DFont() override;

    /**
     * int Executes the scalar-deleting-dtor thunk path used by intrusive release callsites.
     */
    CD3DFont* Release(std::int32_t destroyNow);

    /**
     * Returns the metrics and texture of one code point, building them on first use. The reference holds until the next
     * call.
     */
    const SCharInfo& GetCharInfo(char32_t chText);

    /**
     * Added in our engine implementation (ren_GlyphAdvanceOnly): GetCharInfo(chText).mAdvance without
     * building the glyph for it.
     */
    [[nodiscard]] float GetCharAdvance(char32_t chText);

    /**
     * float, float Draws one UTF-8 string along caller-provided axis vectors and returns the final pen position.
     */
    [[nodiscard]] Vector3f Render(
      scfa::StrArg text,
      CD3DPrimBatcher* primBatcher,
      const Vector3f& origin,
      const Vector3f& xAxis,
      const Vector3f& yAxis,
      std::uint32_t color,
      float glyphScale,
      float maxAdvance
    );

    /**
     * Added in our engine implementation: Render, keeping the glyph quads in `retained` and queueing them again while
     * the same string is drawn the same way (ui_RetainedDraw); the final pen position as Render's.
     */
    [[nodiscard]] Vector3f RenderRetained(
      MsdfRetainedText& retained,
      scfa::StrArg text,
      CD3DPrimBatcher* primBatcher,
      const Vector3f& origin,
      const Vector3f& xAxis,
      const Vector3f& yAxis,
      std::uint32_t color,
      float maxAdvance
    );

    /**
     * unsigned int, float, float Projects one 2D text draw into 3D render space and dispatches to `Render(...)` with
     * screen-space axes.
     */
    void Render2D(
      scfa::StrArg text,
      CD3DPrimBatcher* primBatcher,
      const moho::math::Vector2f& origin,
      std::uint32_t color,
      float glyphScale,
      float maxAdvance
    );

    /**
     * Returns cumulative glyph advance for one UTF-8 string.
     */
    [[nodiscard]] float GetAdvance(scfa::StrArg text, std::int32_t flags);

    /**
     * Returns the UTF-8 character index closest to the caller-provided advance.
     */
    [[nodiscard]] std::int32_t GetNearestCharacterIndex(scfa::StrArg text, float targetAdvance);

    /**
     * Added in our engine implementation (issue #1113): where the interface draws the character `index` of `text`, from
     * the text's start: its advance, but for letters of GDI in an enlarged interface (LetterPlaces.h).
     */
    [[nodiscard]] float PlaceInInterface(scfa::StrArg text, std::int32_t index);

    /**
     * Added in our engine implementation (issue #1113): `GetNearestCharacterIndex` by the places of `PlaceInInterface`.
     */
    [[nodiscard]] std::int32_t CharacterInInterface(scfa::StrArg text, float place);

    /**
     * Added in our engine implementation (issue #304): a family from `LoadFont`, whose metrics change when
     * its atlas arrives.
     */
    [[nodiscard]] bool IsModFont() const;
    void PollModFont();
    /**
     * Added in our engine implementation (ui_KeptBlocks): no atlas is awaited, so its text draws the same from now on.
     */
    [[nodiscard]] bool GlyphsSettled() const;
    /**
     * Added in our engine implementation (ui_KeptBlocks): the settings text is drawn by, in one number.
     */
    [[nodiscard]] static std::uint32_t DrawSwitches();

  public:
    HFONT mFont;
    bool mIsTruetype;
    float mHeight;
    float mAscent;
    float mDescent;
    float mInternalLeading;
    float mExternalLeading;
    float mAveCharWidth;
    float mOverhang;
    SCharInfoPages mCharInfo;
    KerningPairVector mKerningPairs;
    HDC mDeviceContext;
    HBITMAP mBitmap;
  };

  /**
   * Added in our engine implementation (ren_GlyphCache): writes the glyphs rasterized since the cache was last written,
   * once none was added for a few seconds, or at once with `now`. Cheap when there is nothing new.
   */
  void REN_SaveGlyphCache(bool now);
} // namespace moho

// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "CD3DFont.h"
#include "scfa/gal/RenderProfiler.h"

#include <array>
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <limits>
#include <atomic>
#include <map>
#include <mutex>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

#include "scfa/core/memory/MemoryRefusal.h"
#include "scfa/core/utils/Logging.h"
#include "scfa/core/utils/Global.h"
#include "scfa/core/utils/LocalCache.h"
#include "scfa/gal/effects/EffectRuntime.h"
#include "scfa/gal/Effect.hpp"
#include "scfa/gal/EffectTechnique.hpp"
#include "scfa/gal/EffectVariable.hpp"
#include "moho/console/CConCommand.h"
#include "moho/misc/ID3DDeviceResources.h"
#include "moho/render/d3d/CD3DDevice.h"
#include "moho/render/d3d/CD3DEffectTechnique.h"
#include "moho/render/d3d/CD3DPrimBatcher.h"
#include "moho/render/d3d/ShaderVar.h"
#include "moho/render/font/InterfaceLineBox.h"
#include "moho/render/font/LetterPlaces.h"
#include "moho/render/font/MsdfFontRegistry.h"
#include "moho/render/font/MsdfGlyphGeometry.h"
#include "moho/render/font/MsdfTextGpuRenderer.h"
#include "moho/render/textures/CD3DDynamicTextureSheet.h"
#include "moho/render/textures/DXTCodec.h"
#include "moho/ui/UiPlacement.h"

namespace moho
{
  namespace
  {
    /**
     * Added in our engine implementation: `ren_GlyphBitmapRead`. A new character's glyph is
     * read from the scratch bitmap with one GetBitmapBits call instead of one GetPixel per
     * pixel; the pixels are the same (checked on the session's first glyph, see GetCharInfo).
     */
    bool ren_GlyphBitmapRead = true;

    TConVar<bool> gTConVar_ren_GlyphBitmapRead(
      "ren_GlyphBitmapRead",
      "Read a new character's glyph from the font's scratch bitmap in one call (1, the default) instead of one "
      "GetPixel per pixel (0), which cost tens of ms when a frame met many new characters.",
      &ren_GlyphBitmapRead
    );

    /**
     * Added in our engine implementation: `ren_GlyphCache`. A character's glyph (its DXT5 blocks and
     * metrics), once rasterized through GDI, is kept in glyph-cache.bin in the local cache
     * directory, so later launches take it from there instead of rasterizing it again. An entry is
     * keyed by the font (the face GDI selected, its text metrics and its 'head' table: revision,
     * checksum, dates), the character, and what else decides GDI's output (the Windows build and its
     * font smoothing settings) and this executable. The session's first glyph from the cache is
     * rasterized too and compared; any difference drops the cache for good. (Not one per font: a
     * font's first glyph makes GDI realize the font, most of a lobby's glyph time when each of ~30
     * fonts did it.)
     */
    bool ren_GlyphCache = true;

    TConVar<bool> gTConVar_ren_GlyphCache(
      "ren_GlyphCache",
      "Take a character's glyph from the glyph cache kept with the shaders when an earlier launch rasterized it "
      "(1, the default), or rasterize every glyph through GDI (0). The same glyphs either way.",
      &ren_GlyphCache
    );

    using scfa::gal::effects::Fnv1a64;

    template <class T>
    void AddValue(
      Fnv1a64& hash,
      const T& value
    ) noexcept
    {
      hash.Add(&value, sizeof(value));
    }

    /**
     * What besides the font decides GDI's output, and this executable: hashed once.
     */
    [[nodiscard]] std::uint64_t GlyphEnvironment()
    {
      static const std::uint64_t sEnvironment = [] {
        Fnv1a64 hash;
        AddValue(hash, scfa::ExecutableIdentity());
        using RtlGetVersionFn = LONG(WINAPI*)(OSVERSIONINFOW*);
        OSVERSIONINFOW version{};
        version.dwOSVersionInfoSize = sizeof(version);
        if (const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll"); ntdll != nullptr) {
          if (const auto rtlGetVersion = reinterpret_cast<RtlGetVersionFn>(GetProcAddress(ntdll, "RtlGetVersion"))) {
            (void)rtlGetVersion(&version);
          }
        }
        AddValue(hash, version.dwMajorVersion);
        AddValue(hash, version.dwMinorVersion);
        AddValue(hash, version.dwBuildNumber);
        for (const UINT action :
             {SPI_GETFONTSMOOTHING,
              SPI_GETFONTSMOOTHINGTYPE,
              SPI_GETFONTSMOOTHINGCONTRAST,
              SPI_GETFONTSMOOTHINGORIENTATION}) {
          UINT value = 0;
          (void)SystemParametersInfoW(action, 0, &value, 0);
          AddValue(hash, value);
        }
        return hash.Value();
      }();
      return sEnvironment;
    }

    /**
     * One cached glyph: what GetCharInfo builds its SCharInfo from.
     */
    struct SCachedGlyph
    {
      std::uint16_t mBlockWidth = 0;
      std::uint16_t mBlockHeight = 0;
      float mV2 = 0.0f;
      float mV3 = 0.0f;
      float mV4 = 0.0f;
      float mV5 = 0.0f;
      float mAdvance = 0.0f;
      std::vector<std::uint64_t> mBlocks;

      /**
       * Added in our engine implementation (ren_GlyphAdvanceOnly): only the advance was measured (0 by 0, no blocks);
       * GetCharInfo rasterizes such a character as if it weren't cached, and its glyph then takes the entry's place.
       */
      [[nodiscard]] bool IsAdvanceOnly() const noexcept
      {
        return mBlocks.empty();
      }

      [[nodiscard]] bool operator==(
        const SCachedGlyph& other
      ) const
      {
        return mBlockWidth == other.mBlockWidth && mBlockHeight == other.mBlockHeight && mV2 == other.mV2 &&
          mV3 == other.mV3 && mV4 == other.mV4 && mV5 == other.mV5 && mAdvance == other.mAdvance &&
          mBlocks == other.mBlocks;
      }
    };

    /**
     * glyph-cache.bin: "FAFGLYP1", the environment hash, then entries {u64 key, u16 width, u16
     * height, 5 floats, u32 block count, the blocks}. Read on first use, written whole (to a temporary
     * file, then moved over the old one) a few seconds after the last glyph was added, and at exit.
     */
    class GlyphCacheStore
    {
    public:
      [[nodiscard]] const SCachedGlyph* Find(
        const std::uint64_t key
      )
      {
        const std::lock_guard<std::mutex> lock(mLock);
        LoadLocked();
        const auto found = mGlyphs.find(key);
        return found != mGlyphs.end() ? &found->second : nullptr;
      }

      /**
       * Added in our engine implementation (ren_GlyphAdvanceOnly): copies an entry's advance and whether it is
       * advance-only under the lock.
       */
      [[nodiscard]] bool FindAdvance(
        const std::uint64_t key,
        float& outAdvance,
        bool& outAdvanceOnly
      )
      {
        const std::lock_guard<std::mutex> lock(mLock);
        LoadLocked();
        const auto found = mGlyphs.find(key);
        if (found == mGlyphs.end()) {
          return false;
        }
        outAdvance = found->second.mAdvance;
        outAdvanceOnly = found->second.IsAdvanceOnly();
        return true;
      }

      void Add(
        const std::uint64_t key,
        SCachedGlyph glyph
      )
      {
        const std::lock_guard<std::mutex> lock(mLock);
        LoadLocked();
        mGlyphs.insert_or_assign(key, std::move(glyph));
        mDirty = true;
        mLastAdd = GetTickCount64();
      }

      void Drop()
      {
        const std::lock_guard<std::mutex> lock(mLock);
        mGlyphs.clear();
        mDirty = false;
        if (const std::string path = PathLocked(); !path.empty()) {
          (void)DeleteFileA(path.c_str());
        }
      }

      void SaveIfIdle(
        const bool now
      )
      {
        const std::lock_guard<std::mutex> lock(mLock);
        if (!mDirty || (!now && GetTickCount64() - mLastAdd < 3000u)) {
          return;
        }
        mDirty = false;
        // Without memory for it the file stays as it is, until the next new glyph (issue #1415).
        static_cast<void>(scfa::AskForRefusable(scfa::RefusableRequest::CacheFile, [this] {
          SaveLocked();
        }));
      }

    private:
      void SaveLocked()
      {
        const std::string path = PathLocked();
        if (path.empty()) {
          return;
        }
        // Another process (the other game of a local test, say) may have written glyphs this one
        // never met since this one read the file: they are kept.
        ReadFileLocked(path, mGlyphs);
        const std::string temporary =
          path + "." + std::to_string(GetCurrentProcessId()) + ".tmp"; // each process its own
        std::FILE* const out = std::fopen(temporary.c_str(), "wb");
        if (out == nullptr) {
          return;
        }
        bool written = std::fwrite("FAFGLYP1", 1, 8, out) == 8;
        const std::uint64_t environment = GlyphEnvironment();
        written = written && std::fwrite(&environment, sizeof(environment), 1, out) == 1;
        for (const auto& [key, glyph] : mGlyphs) {
          const std::uint32_t count = static_cast<std::uint32_t>(glyph.mBlocks.size());
          const float metrics[] = {glyph.mV2, glyph.mV3, glyph.mV4, glyph.mV5, glyph.mAdvance};
          written = written && std::fwrite(&key, sizeof(key), 1, out) == 1 &&
            std::fwrite(&glyph.mBlockWidth, sizeof(glyph.mBlockWidth), 1, out) == 1 &&
            std::fwrite(&glyph.mBlockHeight, sizeof(glyph.mBlockHeight), 1, out) == 1 &&
            std::fwrite(metrics, sizeof(metrics), 1, out) == 1 && std::fwrite(&count, sizeof(count), 1, out) == 1 &&
            (count == 0 || std::fwrite(glyph.mBlocks.data(), sizeof(std::uint64_t), count, out) == count);
        }
        written = std::fclose(out) == 0 && written;
        if (!written || !MoveFileExA(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) {
          (void)DeleteFileA(temporary.c_str());
        }
      }

      [[nodiscard]] std::string PathLocked() const
      {
        const std::string& directory = scfa::LocalCacheDirectory();
        return directory.empty() ? std::string{} : directory + "glyph-cache.bin";
      }

      void LoadLocked()
      {
        if (mLoaded) {
          return;
        }
        mLoaded = true;
        // Without memory for the file its glyphs are drawn anew (issue #1415).
        static_cast<void>(scfa::AskForRefusable(scfa::RefusableRequest::CacheFile, [this] {
          if (const std::string path = PathLocked(); !path.empty()) {
            ReadFileLocked(path, mGlyphs);
          }
        }));
      }

      /**
       * A glyph as GetCharInfo makes them: 4 to 128 pixels each way in steps of 4, two blocks per 4x4; or an
       * advance-only entry, 0 by 0 with no blocks.
       */
      [[nodiscard]] static bool IsGlyphShape(
        const std::uint16_t width,
        const std::uint16_t height,
        const std::uint32_t count
      )
      {
        if (width == 0u && height == 0u && count == 0u) {
          return true;
        }
        const auto fits = [](const std::uint16_t size) {
          return size >= 4u && size <= 128u && size % 4u == 0u;
        };
        return fits(width) && fits(height) && count == (width / 4u) * (height / 4u) * 2u;
      }

      /**
       * Adds the file's glyphs that `glyphs` does not hold yet, and those it holds only the advance of (engine
       * addition, ren_GlyphAdvanceOnly: another process may have built the glyph since).
       */
      static void ReadFileLocked(
        const std::string& path,
        std::unordered_map<std::uint64_t, SCachedGlyph>& glyphs
      )
      {
        const std::unique_ptr<std::FILE, decltype([](std::FILE* const file) {
          (void)std::fclose(file);
        })>
          file(std::fopen(path.c_str(), "rb"));
        std::FILE* const in = file.get();
        if (in == nullptr) {
          return;
        }
        char magic[8] = {};
        std::uint64_t environment = 0;
        if (
          std::fread(magic, 1, 8, in) == 8 && std::memcmp(magic, "FAFGLYP1", 8) == 0 &&
          std::fread(&environment, sizeof(environment), 1, in) == 1 && environment == GlyphEnvironment()
        ) {
          for (;;) {
            std::uint64_t key = 0;
            SCachedGlyph glyph;
            float metrics[5] = {};
            std::uint32_t count = 0;
            if (
              std::fread(&key, sizeof(key), 1, in) != 1 ||
              std::fread(&glyph.mBlockWidth, sizeof(glyph.mBlockWidth), 1, in) != 1 ||
              std::fread(&glyph.mBlockHeight, sizeof(glyph.mBlockHeight), 1, in) != 1 ||
              std::fread(metrics, sizeof(metrics), 1, in) != 1 || std::fread(&count, sizeof(count), 1, in) != 1 ||
              !IsGlyphShape(glyph.mBlockWidth, glyph.mBlockHeight, count)
            ) {
              break;
            }
            glyph.mBlocks.resize(count);
            if (count != 0 && std::fread(glyph.mBlocks.data(), sizeof(std::uint64_t), count, in) != count) {
              break;
            }
            glyph.mV2 = metrics[0];
            glyph.mV3 = metrics[1];
            glyph.mV4 = metrics[2];
            glyph.mV5 = metrics[3];
            glyph.mAdvance = metrics[4];
            const auto [held, added] = glyphs.try_emplace(key, std::move(glyph));
            if (!added && held->second.IsAdvanceOnly() && !glyph.IsAdvanceOnly()) {
              held->second = std::move(glyph);
            }
          }
        }
      }

      std::mutex mLock;
      bool mLoaded = false;
      bool mDirty = false;
      std::uint64_t mLastAdd = 0;
      std::unordered_map<std::uint64_t, SCachedGlyph> mGlyphs;
    };

    /**
     * Never destroyed: fonts outlive static destruction order.
     */
    GlyphCacheStore& GlyphCache()
    {
      static auto* const store = new GlyphCacheStore();
      return *store;
    }

    std::atomic<bool> gGlyphCacheVerified{false}; // the session's first cached glyph matched its rasterization
    // Added in our engine implementation (ren_GlyphAdvanceOnly): the session's first cached advance-only entry matched
    // GDI's measurement.
    std::atomic<bool> gGlyphAdvanceVerified{false};

    /**
     * Each live font's identity for the glyph cache (0: not cached).
     */
    std::mutex gFontIdentityLock;
    std::unordered_map<const void*, std::uint64_t>& FontIdentities()
    {
      static auto* const identities = new std::unordered_map<const void*, std::uint64_t>();
      return *identities;
    }

    /**
     * Windows' own ascent and descent of the interface's faces, whose line metrics are set like Arial's: the glyph
     * cells are cut from these.
     */
    struct GdiCell
    {
      float mAscent = 0.0f;
      float mDescent = 0.0f;
    };
    std::mutex gGdiCellLock;
    std::unordered_map<const void*, GdiCell>& GdiCells()
    {
      static auto* const cells = new std::unordered_map<const void*, GdiCell>();
      return *cells;
    }

    /**
     * Ascent and descent of a font's glyph cell: Windows' own for the interface's faces, the font's otherwise.
     */
    [[nodiscard]] GdiCell GlyphCell(
      const CD3DFont& font
    )
    {
      const std::lock_guard<std::mutex> lock(gGdiCellLock);
      const auto found = GdiCells().find(&font);
      return found != GdiCells().end() ? found->second : GdiCell{font.mAscent, font.mDescent};
    }

    /**
     * The capitals' height in pixels of the font selected into `dc` at `em` pixels (OS/2 sCapHeight, version 2 on,
     * over 'head' unitsPerEm); 0 when the font doesn't say.
     */
    [[nodiscard]] float ReadCapHeight(
      const HDC dc,
      const float em
    )
    {
      constexpr DWORD kOs2Table = 0x322F534Fu;  // 'OS/2'
      constexpr DWORD kHeadTable = 0x64616568u; // 'head'
      std::uint8_t os2[90] = {};
      std::uint8_t head[20] = {};
      if (
        GetFontData(dc, kOs2Table, 0, os2, sizeof(os2)) != sizeof(os2) ||
        GetFontData(dc, kHeadTable, 0, head, sizeof(head)) != sizeof(head)
      ) {
        return 0.0f;
      }
      const int version = (os2[0] << 8) | os2[1];
      const auto capUnits = static_cast<std::int16_t>((os2[88] << 8) | os2[89]);
      const int unitsPerEm = (head[18] << 8) | head[19];
      if (version < 2 || capUnits <= 0 || unitsPerEm <= 0) {
        return 0.0f;
      }
      return em * static_cast<float>(capUnits) / static_cast<float>(unitsPerEm);
    }

    /**
     * The interface's own faces (scfa-ui.nx2) take Arial's line box at their size (InterfaceLineBox): FAF's layouts
     * place text for Arial, and the system gives these faces far more room above their capitals.
     */
    void TakeArialLineBox(
      CD3DFont& font,
      const HDC dc,
      const TEXTMETRICW& metrics
    )
    {
      wchar_t wideFace[LF_FACESIZE] = {};
      if (GetTextFaceW(dc, LF_FACESIZE, wideFace) <= 0) {
        return;
      }
      std::string face;
      for (const wchar_t* c = wideFace; *c != L'\0'; ++c) {
        face.push_back(*c < 128 ? static_cast<char>(*c) : '?');
      }
      if (!MSDF_IsInterfaceFace(face.c_str())) {
        return;
      }
      const float em = static_cast<float>(metrics.tmHeight - metrics.tmInternalLeading);
      const float capHeight = ReadCapHeight(dc, em);
      // Arial made as CD3DFont::Create makes a face at this size
      const HFONT arial = CreateFontA(-static_cast<int>(em), 0, 0, 0, 0, 0, 0, 0, 1u, 0, 0, 4u, 0, "Arial");
      if (capHeight <= 0.0f || arial == nullptr) {
        if (arial != nullptr) {
          DeleteObject(arial);
        }
        return;
      }
      const HGDIOBJ own = SelectObject(dc, arial);
      TEXTMETRICW arialMetrics{};
      const bool measured = GetTextMetricsW(dc, &arialMetrics) != FALSE;
      // FAF's own Arial (/fonts/arial.ttf, OS/2 version 1) doesn't say; its capitals are 1467 of 2048 units, as in
      // every Arial
      float arialCap = ReadCapHeight(dc, em);
      if (arialCap <= 0.0f) {
        arialCap = em * 1467.0f / 2048.0f;
      }
      SelectObject(dc, own);
      DeleteObject(arial);
      if (!measured) {
        return;
      }
      {
        const std::lock_guard<std::mutex> lock(gGdiCellLock);
        GdiCells()[&font] = GdiCell{font.mAscent, font.mDescent};
      }
      const SLineBox box = InterfaceLineBox(
        SLineBox{static_cast<float>(arialMetrics.tmAscent), static_cast<float>(arialMetrics.tmDescent)},
        arialCap,
        capHeight
      );
      font.mAscent = box.mAscent;
      font.mDescent = box.mDescent;
      font.mHeight = font.mAscent + font.mDescent;
      font.mInternalLeading = (std::max)(0.0f, font.mHeight - em);
    }

    /**
     * The identity of the font selected into `dc`: its face, text metrics and 'head' table.
     */
    [[nodiscard]] std::uint64_t ComputeFontIdentity(
      HDC const dc
    )
    {
      constexpr DWORD kHeadTable = 0x64616568u; // 'head'
      const DWORD headSize = GetFontData(dc, kHeadTable, 0, nullptr, 0);
      if (headSize == GDI_ERROR || headSize == 0 || headSize > 4096u) {
        return 0;
      }
      std::vector<unsigned char> head(headSize);
      if (GetFontData(dc, kHeadTable, 0, head.data(), headSize) != headSize) {
        return 0;
      }
      wchar_t face[LF_FACESIZE] = {};
      const int faceLength = GetTextFaceW(dc, LF_FACESIZE, face);
      TEXTMETRICW metrics{};
      if (faceLength <= 0 || !GetTextMetricsW(dc, &metrics)) {
        return 0;
      }
      Fnv1a64 hash;
      hash.Add(face, static_cast<std::size_t>(faceLength) * sizeof(wchar_t));
      AddValue(hash, metrics);
      hash.Add(head.data(), head.size());
      return hash.Value() | 1u; // never 0
    }

    [[nodiscard]] std::uint64_t GlyphKey(
      const std::uint64_t font,
      const char32_t character
    )
    {
      Fnv1a64 hash;
      AddValue(hash, font);
      AddValue(hash, static_cast<std::uint32_t>(character));
      return hash.Value();
    }

    /**
     * Added in our engine implementation: `ren_MsdfText` (issue #307). Screen-space text at
     * `ren_MsdfTextMinSize` pixels or more draws from an MSDF atlas (a texture of distances to each
     * glyph's outline) when one is ready. Advances still come from the GDI font, so Lua's layout and
     * word wrapping don't move.
     */
    bool ren_MsdfText = true;
    int ren_MsdfTextMinSize = 1;

    TConVar<bool> gTConVar_ren_MsdfText(
      "ren_MsdfText",
      "Draw screen-space text from MSDF atlases where one is ready (1, the default), or always through GDI glyphs (0). "
      "A mod's font has no GDI version and keeps its atlas either way.",
      &ren_MsdfText
    );
    TConVar<int> gTConVar_ren_MsdfTextMinSize(
      "ren_MsdfTextMinSize",
      "The smallest text in pixels ren_MsdfText draws from an atlas; smaller text stays on GDI glyphs. Not for a mod's "
      "font.",
      &ren_MsdfTextMinSize
    );

    /**
     * Added in our engine implementation: `ren_TextPixelSnap`. A GDI glyph is a bitmap drawn one texel per pixel, but
     * layout puts text at fractional positions (UI scale, centring), where the linear sampler spreads every texel over
     * two pixels and the text blurs. Unscaled screen text drawn through GDI glyphs starts on the nearest whole pixel.
     */
    bool ren_TextPixelSnap = true;
    TConVar<bool> gTConVar_ren_TextPixelSnap(
      "ren_TextPixelSnap",
      "Start unscaled screen text drawn through GDI glyphs on a whole pixel, so it stays sharp (1, the default), or at "
      "the layout's fractional position, which blurs it (0).",
      &ren_TextPixelSnap
    );

    /**
     * Added in our engine implementation: `ren_MsdfAdvances`. Text MSDF draws is spaced by its outline's own advances
     * (GDI's measured at kPreciseAdvanceScale times the size, so the hinting's rounding to whole pixels is gone), as
     * the atlas draws the unhinted outline: GDI's rounded advances are up to a pixel narrower per character at small
     * sizes, which squeezed small bold capitals together. Layout (string widths) takes the same advances, so it
     * matches the drawing; text GDI draws (ren_MsdfText 0, sizes under ren_MsdfTextMinSize) keeps GDI's.
     */
    bool ren_MsdfAdvances = true;
    constexpr int kPreciseAdvanceScale = 8;
    constexpr std::uint64_t kPreciseAdvanceKeySalt = 0x5EC15EADu; // the glyph cache keeps the two kinds apart

    TConVar<bool> gTConVar_ren_MsdfAdvances(
      "ren_MsdfAdvances",
      "Space the text MSDF draws by its outline's own advances, unrounded (1, the default), or by GDI's advances "
      "rounded to whole pixels at its size (0). Text GDI draws keeps GDI's.",
      &ren_MsdfAdvances
    );

    /**
     * Changed in our engine implementation: `ren_MsdfGlyphReuse`. MSDF text looked each character's glyph up
     * twice, a binary search in the check that every character has one and again while drawing; the drawing
     * loop now takes the glyphs the check found, in the same order.
     */
    bool ren_MsdfGlyphReuse = true;
    TConVar<bool> gTConVar_ren_MsdfGlyphReuse(
      "ren_MsdfGlyphReuse",
      "MSDF text draws the glyphs its check found (1, the default), or looks each one up again while drawing (0).",
      &ren_MsdfGlyphReuse
    );

    /**
     * Changed in our engine implementation: `ren_GlyphAdvanceOnly`. What needs only a character's advance (MSDF
     * text, which draws from its atlas, and string widths for layout and the caret) asked GetCharInfo, which
     * builds the whole GDI glyph the first time: a GDI draw, the scratch bitmap read, DXT5 blocks and a texture
     * that MSDF text never draws. CD3DFont::GetCharAdvance measures the advance the same way and leaves the
     * glyph to whatever draws it.
     */
    bool ren_GlyphAdvanceOnly = true;
    TConVar<bool> gTConVar_ren_GlyphAdvanceOnly(
      "ren_GlyphAdvanceOnly",
      "Measure a character's advance without building its GDI glyph when only the advance is needed (1, the "
      "default), or build the glyph for it as the original did (0). The same advances either way.",
      &ren_GlyphAdvanceOnly
    );

    constexpr const char* kMsdfTechnique = "TMsdfText";
    constexpr const char* kModFontFallbackFace = "Arial";
    constexpr const char* kScreenTextTechnique = "TAlphaBlendLinearSampleNoDepth";
    constexpr std::uint32_t kAtlasTextureFormat = 2u; // 32-bit; byte order doesn't matter to the median

    /**
     * What a `CD3DFont` needs for MSDF text.
     */
    struct MsdfBinding
    {
      std::string mFace;
      std::int32_t mPointSize = 0;
      std::shared_ptr<const SMsdfFontAtlas> mAtlas;
      std::optional<MsdfHeightMap> mHeightMap;
      /**
       * A family from `LoadFont` (`mod:<hash>`): GDI never hears of it and draws the default font until the
       * atlas arrives, and from then on the atlas's metrics and advances replace GDI's.
       */
      bool mIsMod = false;
      const SMsdfStrike* mStrike = nullptr; // into mAtlas: this size as a bitmap, when it has one
      std::shared_ptr<const SMsdfFontAtlas> mFallbackAtlas;
      std::optional<MsdfHeightMap> mFallbackHeightMap;
      /**
       * The atlas page had no room for this mod font's atlas: it draws in the default font, with that font's
       * advances too, rather than GDI's glyphs at the mod font's spacing. Its bitmaps of small sizes still apply.
       */
      bool mNoPage = false;
      /**
       * Added in our engine implementation (ren_MsdfAdvances): the face at kPreciseAdvanceScale times the size,
       * made on first use, and whether the advances measured so far are its (1) or GDI's at the size (0); -1 before
       * the first.
       */
      HFONT mPreciseFont = nullptr;
      int mAdvanceMode = -1;
    };

    /**
     * Many fonts' atlases on one GPU texture, so a change of font doesn't split a draw. A device reset
     * replaces the sheet's texture and loses its pixels, so they're written again.
     */
    struct MsdfAtlasPage
    {
      struct PlacedFont
      {
        const SMsdfFontAtlas* mAtlas = nullptr;
        std::int32_t mX = 0;
        std::int32_t mY = 0;
      };

      std::shared_ptr<CD3DDynamicTextureSheet> mSheet;
      const void* mUploadedTexture = nullptr;
      std::vector<PlacedFont> mFonts;
      std::int32_t mShelfX = 0;
      std::int32_t mShelfY = 0;
      std::int32_t mShelfHeight = 0;
    };

    constexpr std::int32_t kMsdfPageWidth = 2048;
    constexpr std::int32_t kMsdfPageHeight = 4096;
    constexpr std::int32_t kMsdfPageSpacing = 3; // empty texels between fonts, as between glyph boxes

    std::map<const CD3DFont*, MsdfBinding> sMsdfBindings;
    bool sHasModFonts = false; // so a game with none pays one load
    // The game's fonts on one page, mods' fonts on another (with their own copy of the default font for the
    // characters they lack), so fonts from mods can't take the room the game's text needs.
    MsdfAtlasPage sMsdfGamePage;
    MsdfAtlasPage sMsdfModPage;

    [[nodiscard]] const SMsdfGlyph* FindMsdfGlyph(
      const SMsdfFontAtlas& atlas,
      const std::uint32_t codepoint
    )
    {
      const auto found = std::lower_bound(
        atlas.mGlyphs.begin(), atlas.mGlyphs.end(), codepoint, [](const SMsdfGlyph& glyph, const std::uint32_t value) {
        return glyph.mCodepoint < value;
      }
      );
      return found != atlas.mGlyphs.end() && found->mCodepoint == codepoint ? &*found : nullptr;
    }

    /**
     * Writes one font's pixels and the empty texels to its right and below it, which keep the next font apart.
     */
    [[nodiscard]] bool WriteFontToPage(
      MsdfAtlasPage& page,
      const MsdfAtlasPage::PlacedFont& placed
    )
    {
      const SMsdfFontAtlas& atlas = *placed.mAtlas;
      const std::int32_t right = (std::min)(placed.mX + atlas.mWidth + kMsdfPageSpacing, kMsdfPageWidth);
      const std::int32_t bottom = (std::min)(placed.mY + atlas.mHeight + kMsdfPageSpacing, kMsdfPageHeight);
      const RECT rect{placed.mX, placed.mY, right, bottom};
      std::uint32_t pitch = 0u;
      void* bits = nullptr;
      if (!page.mSheet->LockRect(&rect, &pitch, &bits) || bits == nullptr) {
        return false;
      }
      const std::size_t lockedRowBytes = static_cast<std::size_t>(right - placed.mX) * 4u;
      const std::size_t atlasRowBytes = static_cast<std::size_t>(atlas.mWidth) * 4u;
      for (std::int32_t row = 0; row < bottom - placed.mY; ++row) {
        auto* const out =
          static_cast<std::uint8_t*>(bits) + static_cast<std::size_t>(pitch) * static_cast<std::size_t>(row);
        std::memset(out, 0, lockedRowBytes);
        if (row < atlas.mHeight) {
          std::memcpy(out, atlas.mPixels.data() + atlasRowBytes * static_cast<std::size_t>(row), atlasRowBytes);
        }
      }
      (void)page.mSheet->Unlock();
      return true;
    }

    /**
     * Where an atlas sits on the page, placing it on first use and rewriting the page after a device reset.
     * False when the page is full or can't be made; that font stays on GDI glyphs. `outFull` says it was full.
     */
    [[nodiscard]] bool AcquireMsdfPlacement(
      MsdfAtlasPage& page,
      const SMsdfFontAtlas& atlas,
      std::int32_t& outX,
      std::int32_t& outY,
      bool& outFull
    )
    {
      outFull = false;
      if (!page.mSheet) {
        CD3DDevice* const device = D3D_GetDevice();
        ID3DDeviceResources* const resources = device != nullptr ? device->GetResources() : nullptr;
        if (resources == nullptr) {
          return false;
        }
        (void)resources->NewDynamicTextureSheet(page.mSheet, kMsdfPageWidth, kMsdfPageHeight, kAtlasTextureFormat);
        if (!page.mSheet) {
          return false;
        }
      }

      CD3DDynamicTextureSheet::TextureHandle texture;
      page.mSheet->GetTexture(texture);
      if (texture.get() != page.mUploadedTexture) {
        for (const MsdfAtlasPage::PlacedFont& placed : page.mFonts) {
          if (!WriteFontToPage(page, placed)) {
            return false;
          }
        }
        page.mUploadedTexture = texture.get();
      }

      for (const MsdfAtlasPage::PlacedFont& placed : page.mFonts) {
        if (placed.mAtlas == &atlas) {
          outX = placed.mX;
          outY = placed.mY;
          return true;
        }
      }

      if (page.mShelfX + atlas.mWidth > kMsdfPageWidth) {
        page.mShelfY += page.mShelfHeight + kMsdfPageSpacing;
        page.mShelfX = 0;
        page.mShelfHeight = 0;
      }
      if (atlas.mWidth > kMsdfPageWidth || page.mShelfY + atlas.mHeight > kMsdfPageHeight) {
        outFull = true;
        return false;
      }
      const MsdfAtlasPage::PlacedFont placed{&atlas, page.mShelfX, page.mShelfY};
      if (!WriteFontToPage(page, placed)) {
        return false;
      }
      page.mFonts.push_back(placed);
      page.mShelfX += atlas.mWidth + kMsdfPageSpacing;
      page.mShelfHeight = (std::max)(page.mShelfHeight, atlas.mHeight);
      outX = placed.mX;
      outY = placed.mY;
      return true;
    }

    [[nodiscard]] const SMsdfStrike* FindMsdfStrike(
      const SMsdfFontAtlas& atlas,
      const std::int32_t pixelSize
    )
    {
      for (const SMsdfStrike& strike : atlas.mStrikes) {
        if (strike.mPixelSize == pixelSize) {
          return &strike;
        }
      }
      return nullptr;
    }

    [[nodiscard]] const SMsdfStrikeGlyph* FindMsdfStrikeGlyph(
      const SMsdfStrike& strike,
      const std::uint32_t codepoint
    )
    {
      const auto found = std::lower_bound(
        strike.mGlyphs.begin(),
        strike.mGlyphs.end(),
        codepoint,
        [](const SMsdfStrikeGlyph& glyph, const std::uint32_t value) {
        return glyph.mCodepoint < value;
      }
      );
      return found != strike.mGlyphs.end() && found->mCodepoint == codepoint ? &*found : nullptr;
    }

    void PollModFontBinding(CD3DFont& font, MsdfBinding& binding);
    void InitializeGlyphPageCache(CD3DFont::SCharInfoPages& pages);

    /**
     * Added in our engine implementation: the atlas page the last instanced string was drawn from, for
     * CD3DFont::RenderRetained; null when it was drawn some other way.
     */
    std::shared_ptr<CD3DDynamicTextureSheet> sInstancedPage;

    /**
     * The current effect draws screen text (the primbatcher's screen text technique).
     */
    [[nodiscard]] bool ScreenTextTechnique(
      CD3DEffect*& outEffect
    )
    {
      CD3DDevice* const device = D3D_GetDevice();
      outEffect = device != nullptr ? device->GetCurEffect() : nullptr;
      return outEffect != nullptr && std::strcmp(outEffect->mName.c_str(), "primbatcher") == 0 &&
        outEffect->mCurrentTechnique &&
        std::strcmp(outEffect->mCurrentTechnique->GetName()->c_str(), kScreenTextTechnique) == 0;
    }
    void DestroyGlyphPageCache(CD3DFont::SCharInfoPages& pages);

    /**
     * Screen pixels to a unit of what `batcher` draws: the interface's own size (UiPlacement.h) where it draws the
     * interface enlarged, else 1.
     */
    [[nodiscard]] float InterfaceSizeOf(
      const CD3DPrimBatcher& batcher
    )
    {
      const float pixels = UI_PixelsPerUnit();
      if (pixels == 1.0f) {
        return 1.0f;
      }
      const VMatrix4& view = batcher.mViewMatrix;
      const bool flat = view.r[0].x == view.r[1].y && view.r[0].y == 0.0f && view.r[0].z == 0.0f &&
        view.r[1].x == 0.0f && view.r[1].z == 0.0f && view.r[2].x == 0.0f && view.r[2].y == 0.0f &&
        view.r[2].z == 1.0f && view.r[3].z == 0.0f;
      return flat && view.r[0].x != 1.0f ? pixels : 1.0f;
    }

    /**
     * The font of GDI that draws `font`'s text in an interface of `units` pixels a unit, or null.
     */
    [[nodiscard]] CountedPtr<CD3DFont> SharpFontOf(
      CD3DFont& font,
      const float units
    )
    {
      const auto bound = sMsdfBindings.find(&font);
      return bound != sMsdfBindings.end()
        ? CD3DFont::Create(
            std::max(1, static_cast<int>(std::lround(static_cast<float>(bound->second.mPointSize) * units))),
            bound->second.mFace.c_str()
          )
        : CountedPtr<CD3DFont>{};
    }

    /**
     * Where the letters of `text` stand that `font` measures and `sharp` draws, up to `maxAdvance`. Good until the next
     * call.
     */
    [[nodiscard]] const LetterPlaces& PlaceLetters(
      CD3DFont& font,
      CD3DFont& sharp,
      const char* const text,
      const float maxAdvance = std::numeric_limits<float>::infinity()
    )
    {
      static LetterPlaces sPlaces;
      sPlaces.Clear();
      float advanced = 0.0f;
      char32_t glyph = 0;
      for (const char* next = scfa::STR_DecodeUtf8Char(text, glyph); glyph != 0;
           next = scfa::STR_DecodeUtf8Char(next, glyph)) {
        const float advance = font.GetCharAdvance(glyph);
        advanced += advance;
        if (std::isfinite(maxAdvance) && advanced > maxAdvance) {
          break;
        }
        sPlaces.Add(glyph, advance, sharp.GetCharAdvance(glyph));
      }
      sPlaces.EndWord();
      return sPlaces;
    }

    /**
     * The places of `text`'s letters where the enlarged interface draws them by GDI; null where they stand at their
     * advances.
     */
    [[nodiscard]] const LetterPlaces* InterfacePlacesOf(
      CD3DFont& font,
      const char* const text
    )
    {
      const float units = UI_WindowPixelsPerUnit(); // as it is drawn, also where a click is placed outside the frame
      if (units == 1.0f || font.IsModFont()) {
        return nullptr;
      }
      if (
        const auto bound = sMsdfBindings.find(&font); ren_MsdfText && bound != sMsdfBindings.end() &&
        static_cast<float>(bound->second.mPointSize) * units >= static_cast<float>(ren_MsdfTextMinSize) &&
        MSDF_FindAtlas(bound->second.mFace.c_str())
      ) {
        return nullptr;
      }
      const CountedPtr<CD3DFont> sharp = SharpFontOf(font, units);
      return sharp.tex != nullptr ? &PlaceLetters(font, *sharp.tex, text) : nullptr;
    }

    /**
     * Draws a string from its font's MSDF atlas, at any uniform scale of the screen plane (the axes' length), so text
     * that grows or shrinks stays sharp and costs no new font.
     */
    [[nodiscard]] bool RenderMsdfText(
      CD3DFont& font,
      const char* const text,
      CD3DPrimBatcher& primBatcher,
      const Vector3f& origin,
      const Vector3f& xAxis,
      const Vector3f& yAxis,
      const std::uint32_t color,
      const float maxAdvance,
      Vector3f& outCursor
    )
    {
      const auto bound = sMsdfBindings.find(&font);
      // A mod's font has no GDI version, so the switches for the game's fonts don't send it there.
      if (bound == sMsdfBindings.end()) {
        return false;
      }
      const float units = InterfaceSizeOf(primBatcher);
      if (
        static_cast<float>(bound->second.mPointSize) * units < static_cast<float>(ren_MsdfTextMinSize) &&
        !bound->second.mIsMod
      ) {
        return false;
      }
      const float textScale = xAxis.x;
      if (
        !(textScale > 0.0f) || xAxis.y != 0.0f || xAxis.z != 0.0f || yAxis.x != 0.0f || yAxis.y != -textScale ||
        yAxis.z != 0.0f
      ) {
        return false;
      }
      MsdfBinding& binding = bound->second;
      if (binding.mIsMod) {
        PollModFontBinding(font, binding);
        // Its small sizes have bitmaps, which GetCharInfo draws; scaled, they'd blur, and the atlas doesn't.
        if (binding.mStrike != nullptr && textScale == 1.0f && units == 1.0f) {
          return false;
        }
      } else if (!binding.mAtlas) {
        binding.mAtlas = MSDF_FindAtlas(binding.mFace.c_str());
        if (binding.mAtlas) {
          binding.mHeightMap.emplace(binding.mAtlas->mHeightMetrics, binding.mPointSize, font.mAscent);
        }
      }
      if (!binding.mAtlas) {
        return false;
      }
      const SMsdfFontAtlas& atlas = *binding.mAtlas;
      if (binding.mIsMod && !binding.mFallbackAtlas) {
        binding.mFallbackAtlas = MSDF_FindAtlas(kModFontFallbackFace);
        if (binding.mFallbackAtlas) {
          // Fallback ink shares the line box of the text being laid out.
          binding.mFallbackHeightMap.emplace(binding.mFallbackAtlas->mHeightMetrics, binding.mPointSize, font.mAscent);
        }
      }
      const SMsdfFontAtlas* const fallback = binding.mIsMod ? binding.mFallbackAtlas.get() : nullptr;

      // A character a mod's font lacks comes from the default font's atlas, on the same page and in the same draw.
      // Changed in our engine implementation (ren_MsdfGlyphReuse): the glyphs found here, in order, for the
      // drawing loop below, which looked each one up again.
      struct FoundGlyph
      {
        const SMsdfGlyph* glyph;
        bool fromFallback;
        char32_t codepoint;
      };
      static std::vector<FoundGlyph> sFound;
      const bool reuseGlyphs = ren_MsdfGlyphReuse;
      sFound.clear();
      bool usesFallback = false;
      char32_t codepoint = 0;
      for (const char* encoded = scfa::STR_DecodeUtf8Char(text, codepoint); codepoint != 0;
           encoded = scfa::STR_DecodeUtf8Char(encoded, codepoint)) {
        const SMsdfGlyph* found = FindMsdfGlyph(atlas, static_cast<std::uint32_t>(codepoint));
        bool fromFallback = false;
        if (found == nullptr) {
          if (
            fallback == nullptr || (found = FindMsdfGlyph(*fallback, static_cast<std::uint32_t>(codepoint))) == nullptr
          ) {
            return false;
          }
          usesFallback = true;
          fromFallback = true;
        }
        if (reuseGlyphs) {
          sFound.push_back(FoundGlyph{found, fromFallback, codepoint});
        }
      }

      CD3DEffect* effect = nullptr;
      if (!ScreenTextTechnique(effect)) {
        return false;
      }
      std::int32_t pageX = 0;
      std::int32_t pageY = 0;
      bool pageFull = false;
      MsdfAtlasPage& page = binding.mIsMod ? sMsdfModPage : sMsdfGamePage;
      if (!AcquireMsdfPlacement(page, atlas, pageX, pageY, pageFull)) {
        if (pageFull && binding.mIsMod && !binding.mNoPage) {
          scfa::Warnf(
            "MSDF: the atlas page is full; %s at %d px draws in the default font",
            binding.mFace.c_str(),
            binding.mPointSize
          );
          binding.mNoPage = true;
          DestroyGlyphPageCache(font.mCharInfo); // they hold the mod font's advances
          InitializeGlyphPageCache(font.mCharInfo);
        }
        return false;
      }
      std::int32_t fallbackPageX = 0;
      std::int32_t fallbackPageY = 0;
      if (usesFallback && !AcquireMsdfPlacement(page, *fallback, fallbackPageX, fallbackPageY, pageFull)) {
        return false;
      }
      const std::shared_ptr<CD3DDynamicTextureSheet>& sheet = page.mSheet;

      const float size = static_cast<float>(binding.mPointSize) * textScale;
      const float pixelRange = atlas.mDistanceRange * size / atlas.mEmPixels;

      // One instanced draw from a GPU buffer where the backend has it; through the batcher otherwise.
      MsdfTextGpuRenderer& instancedText = MsdfTextGpuRenderer::Get();
      const bool instanced = instancedText.IsActive() && instancedText.BeginString(primBatcher, sheet);
      if (instanced) {
        sInstancedPage = sheet;
      }
      CD3DPrimBatcher::TextureBinding previousTexture{};
      std::shared_ptr<scfa::gal::EffectTechnique> previousTechnique;
      if (!instanced) {
        if (!shaderVarPrimBatcherMsdfPixelRange.Exists()) {
          return false;
        }
        primBatcher.Flush();
        previousTexture = primBatcher.GetTextureBinding();
        previousTechnique = effect->mCurrentTechnique;
        effect->SetTechnique(kMsdfTechnique);
        shaderVarPrimBatcherMsdfPixelRange.mEffectVariable->SetFloat(pixelRange);
        primBatcher.SetTexture(std::static_pointer_cast<ID3DTextureSheet>(sheet));
      }

      std::uint32_t profileGlyphs = 0u;
      std::uint32_t profileStrips = 0u;
      const scfa::Rect2f* const clip = primBatcher.HasClipRect() ? &primBatcher.GetClipRect() : nullptr;
      const float inverseWidth = 1.0f / static_cast<float>(kMsdfPageWidth);
      const float inverseHeight = 1.0f / static_cast<float>(kMsdfPageHeight);
      const auto placeRun = [&](const MsdfHeightMap& map, const std::int32_t x, const std::int32_t y) {
        const SMsdfGlyphPlacement place{
          origin.y, size, textScale, static_cast<float>(x), static_cast<float>(y), inverseWidth, inverseHeight
        };
        return MsdfGlyphRunGeometry(map, place, clip);
      };
      const auto primaryRun = placeRun(*binding.mHeightMap, pageX, pageY);
      std::optional<MsdfGlyphRunGeometry> fallbackRun;
      if (usesFallback) {
        fallbackRun.emplace(placeRun(*binding.mFallbackHeightMap, fallbackPageX, fallbackPageY));
      }
      Vector3f cursor = origin;
      float totalAdvance = 0.0f;
      // Draws one character; false once the clip width is reached.
      const auto drawGlyph = [&](const char32_t character, const SMsdfGlyph* const found, const bool fromFallback) {
        // The clip width is the control's, so it counts unscaled advances: a pop doesn't change what fits.
        const float advance = font.GetCharAdvance(character);
        totalAdvance += advance;
        if (std::isfinite(maxAdvance) && totalAdvance > maxAdvance) {
          return false;
        }
        const auto& run = fromFallback ? *fallbackRun : primaryRun;
        const auto geometry = run.Make(*found, cursor.x);
        profileGlyphs += geometry.GlyphCount();
        profileStrips += static_cast<std::uint32_t>(geometry.mCount);
        for (std::size_t i = 0; i < geometry.mCount; ++i) {
          const SMsdfGlyphStrip& strip = geometry.mStrips[i];
          if (instanced) {
            instancedText.QueueGlyphStrip(geometry, strip, color, cursor.z, pixelRange);
          } else {
            primBatcher.DrawQuad(
              CD3DPrimBatcher::Vertex{geometry.mLeft, strip.mTop, cursor.z, color, geometry.mU0, strip.mV0},
              CD3DPrimBatcher::Vertex{geometry.mRight, strip.mTop, cursor.z, color, geometry.mU1, strip.mV0},
              CD3DPrimBatcher::Vertex{geometry.mRight, strip.mBottom, cursor.z, color, geometry.mU1, strip.mV1},
              CD3DPrimBatcher::Vertex{geometry.mLeft, strip.mBottom, cursor.z, color, geometry.mU0, strip.mV1},
              CD3DPrimBatcher::QuadClip::AlreadyClipped
            );
          }
        }
        cursor.x += advance * textScale;
        return true;
      };

      if (reuseGlyphs) {
        for (const FoundGlyph& found : sFound) {
          if (!drawGlyph(found.codepoint, found.glyph, found.fromFallback)) {
            break;
          }
        }
      } else {
        for (const char* encoded = scfa::STR_DecodeUtf8Char(text, codepoint); codepoint != 0;
             encoded = scfa::STR_DecodeUtf8Char(encoded, codepoint)) {
          const SMsdfGlyph* found = FindMsdfGlyph(atlas, static_cast<std::uint32_t>(codepoint));
          const bool fromFallback = found == nullptr;
          if (fromFallback) {
            found = FindMsdfGlyph(*fallback, static_cast<std::uint32_t>(codepoint));
          }
          if (!drawGlyph(codepoint, found, fromFallback)) {
            break;
          }
        }
      }

      if (!instanced) {
        primBatcher.Flush();
        effect->mCurrentTechnique = previousTechnique;
        primBatcher.SetTextureBinding(previousTexture);
      }
      SCFA_PROFILE_COUNT("font.msdfglyphs", profileGlyphs);
      SCFA_PROFILE_COUNT("font.msdfstrips", profileStrips);
      outCursor = cursor;
      return true;
    }

    /**
     * The `sampleWidth` x `sampleHeight` corner of the 32-bit scratch bitmap as GetPixel
     * COLORREFs (0x00BBGGRR); the rest of `out` stays zero, as the GetPixel loop leaves it.
     */
    template <std::size_t N>
    [[nodiscard]] bool ReadGlyphBitmap(
      HBITMAP const bitmap,
      const int width,
      const int height,
      const int sampleWidth,
      const int sampleHeight,
      std::array<COLORREF, N>& out
    )
    {
      if (bitmap == nullptr || static_cast<std::size_t>(width * height) != N) {
        return false;
      }
      BITMAP info{};
      if (
        GetObjectW(bitmap, sizeof(info), &info) == 0 || info.bmBitsPixel != 32 || info.bmWidth != width ||
        info.bmHeight != height || info.bmWidthBytes != width * 4
      ) {
        return false;
      }
      (void)GdiFlush(); // DrawTextW may still sit in the GDI batch; GetPixel flushes it implicitly
      std::array<std::uint32_t, N> bits{};
      if (
        GetBitmapBits(bitmap, static_cast<LONG>(N * sizeof(std::uint32_t)), bits.data()) !=
        static_cast<LONG>(N * sizeof(std::uint32_t))
      ) {
        return false;
      }
      out.fill(0u);
      for (int y = 0; y < sampleHeight; ++y) {
        for (int x = 0; x < sampleWidth; ++x) {
          const std::uint32_t bgrx = bits[static_cast<std::size_t>(y * width + x)]; // bytes B, G, R, X
          out[static_cast<std::size_t>(y * width + x)] = RGB((bgrx >> 16) & 0xFFu, (bgrx >> 8) & 0xFFu, bgrx & 0xFFu);
        }
      }
      return true;
    }

    struct FontLookup
    {
      std::int32_t mPointSize = 0;
      std::string mFace{};
    };

    struct FontLookupLess
    {
      /**
       * Orders font-cache lookup keys by point-size first, then face-name bytes.
       */
      [[nodiscard]] bool operator()(
        const FontLookup& lhs,
        const FontLookup& rhs
      ) const noexcept
      {
        if (lhs.mPointSize != rhs.mPointSize) {
          return lhs.mPointSize < rhs.mPointSize;
        }
        return lhs.mFace < rhs.mFace;
      }
    };

    using FontCacheMap = std::map<FontLookup, CD3DFont*, FontLookupLess>;
    struct DxtWordPair
    {
      std::uint32_t mLo = 0;
      std::uint32_t mHi = 0;
    };

    using DxtWordPairVector = std::vector<DxtWordPair>;
    [[nodiscard]] std::pair<FontCacheMap::iterator, bool>
    InsertFontCacheEntryChecked(FontCacheMap& cache, const FontLookup& lookup, CD3DFont* font);
    [[nodiscard]] constexpr std::size_t GetDxtWordPairMaxCount() noexcept;
    [[noreturn]] void ThrowVectorTooLong();

    /**
     * Builds one font-cache lookup key from point-size and face-name text.
     */
    [[nodiscard]] FontLookup MakeFontLookup(
      const std::int32_t pointSize,
      const char* const faceName
    )
    {
      FontLookup lookup{};
      lookup.mPointSize = pointSize;
      lookup.mFace = (faceName != nullptr) ? faceName : "";
      return lookup;
    }

    /**
     * Releases one intrusive `CD3DFont` owner lane and clears on last-owner.
     */
    void ReleaseIntrusiveFont(
      CD3DFont* const font
    ) noexcept
    {
      if (font == nullptr) {
        return;
      }

      --font->mRefCount;
      if (font->mRefCount == 0) {
        font->Release(1);
      }
    }

    /**
     * Releases one font-cache entry payload (intrusive CD3DFont reference) and
     * resets the stored pointer lane.
     */
    void ReleaseFontCacheEntry(
      CD3DFont*& font
    ) noexcept
    {
      ReleaseIntrusiveFont(font);
      font = nullptr;
    }

    /**
     * Returns the process-static D3D font-cache map singleton.
     */
    [[nodiscard]] FontCacheMap& GetFontCache() noexcept
    {
      static FontCacheMap sD3DFontMap{};
      return sD3DFontMap;
    }

    /**
     * Returns the end/sentinel iterator for the static font-cache map.
     */
    [[nodiscard]] FontCacheMap::iterator GetFontCacheEnd() noexcept
    {
      return GetFontCache().end();
    }

    /**
     * Returns the map head/sentinel lane represented as `end()`.
     */
    [[nodiscard]] FontCacheMap::iterator GetFontCacheHead() noexcept
    {
      return GetFontCacheEnd();
    }

    /**
     * Returns the begin/leftmost iterator for the static font-cache map.
     */
    [[nodiscard]] FontCacheMap::iterator GetFontCacheBegin() noexcept
    {
      return GetFontCache().begin();
    }

    /**
     * Returns lower-bound iterator for one font-cache lookup key.
     */
    [[nodiscard]] FontCacheMap::iterator LowerBoundCachedFont(
      const FontLookup& lookup
    )
    {
      return GetFontCache().lower_bound(lookup);
    }

    /**
     * Performs key lookup in the static font-cache map.
     */
    [[nodiscard]] FontCacheMap::iterator FindCachedFont(
      const FontLookup& lookup
    )
    {
      FontCacheMap& cache = GetFontCache();
      const auto lowerBound = LowerBoundCachedFont(lookup);
      if (lowerBound == cache.end()) {
        return lowerBound;
      }

      const FontLookupLess less{};
      if (less(lookup, lowerBound->first) || less(lowerBound->first, lookup)) {
        return cache.end();
      }

      return lowerBound;
    }

    /**
     * Inserts one key/value record in the static font-cache map when missing and
     * reports iterator + insertion status.
     */
    [[nodiscard]] std::pair<FontCacheMap::iterator, bool> InsertFontCacheEntry(
      const FontLookup& lookup,
      CD3DFont* const font
    )
    {
      FontCacheMap& cache = GetFontCache();
      return InsertFontCacheEntryChecked(cache, lookup, font);
    }

    /**
     * Inserts one cache record with map-size guard semantics.
     */
    [[nodiscard]] std::pair<FontCacheMap::iterator, bool> InsertFontCacheEntryChecked(
      FontCacheMap& cache,
      const FontLookup& lookup,
      CD3DFont* const font
    )
    {
      constexpr std::size_t kMaxMapSize = 0x071C71C6u;
      if (cache.size() >= kMaxMapSize) {
        throw std::length_error("map/set<T> overlong");
      }

      return cache.emplace(lookup, font);
    }

    /**
     * Initializes glyph-page storage with 256 page slots.
     */
    void InitializeGlyphPageCache(
      CD3DFont::SCharInfoPages& pages
    )
    {
      pages = CD3DFont::SCharInfoPages(256);
    }

    /**
     * Clears glyph-page storage and releases owned page vectors.
     */
    void DestroyGlyphPageCache(
      CD3DFont::SCharInfoPages& pages
    )
    {
      pages = CD3DFont::SCharInfoPages{};
    }

    /**
     * Returns begin pointer for one kerning-pair vector storage lane.
     */
    [[nodiscard]] CD3DFont::SKerningPair* GetKerningPairsBegin(
      CD3DFont::KerningPairVector& pairs
    )
    {
      return pairs.begin();
    }

    /**
     * Returns end pointer for one kerning-pair vector storage lane.
     */
    [[nodiscard]] CD3DFont::SKerningPair* GetKerningPairsEnd(
      CD3DFont::KerningPairVector& pairs
    )
    {
      return pairs.end();
    }

    /**
     * Computes element pointer for one indexed kerning-pair slot.
     */
    [[nodiscard]] CD3DFont::SKerningPair* GetKerningPairAt(
      CD3DFont::SKerningPair* const begin,
      const std::size_t index
    )
    {
      return begin + index;
    }

    /**
     * Initializes one kerning-pair buffer to requested count + fill value.
     */
    [[nodiscard]] bool InitKerningPairBuffer(
      const std::size_t count,
      CD3DFont::KerningPairVector& out,
      const CD3DFont::SKerningPair& fillValue
    )
    {
      out = CD3DFont::KerningPairVector{};
      if (count == 0u) {
        return false;
      }

      if (count > GetDxtWordPairMaxCount()) {
        ThrowVectorTooLong();
      }

      out.resize(count, fillValue);
      return true;
    }

    /**
     * Initializes one kerning-pair buffer to requested count with zero fill.
     */
    void InitKerningPairBufferZeroFill(
      const std::size_t count,
      CD3DFont::KerningPairVector& out
    )
    {
      const CD3DFont::SKerningPair fill{};
      (void)InitKerningPairBuffer(count, out, fill);
    }

    /**
     * Returns current glyph-entry count for one glyph page.
     */
    [[nodiscard]] std::size_t GetGlyphPageEntryCount(
      const CD3DFont::SCharInfoPage& page
    ) noexcept
    {
      return page.size();
    }

    /**
     * Returns the allocator max-count constant for 0x24-byte glyph entries.
     */
    [[nodiscard]] constexpr std::size_t GetGlyphPageMaxCount() noexcept
    {
      return 0x071C71C7u;
    }

    /**
     * Normalizes one glyph page to exactly 256 entries, appending fill records
     * or trimming trailing records as needed.
     */
    void NormalizeGlyphPageTo256(
      CD3DFont::SCharInfoPage& page,
      const CD3DFont::SCharInfo& fillValue
    )
    {
      constexpr std::size_t kGlyphEntriesPerPage = 256u;
      if (kGlyphEntriesPerPage > GetGlyphPageMaxCount()) {
        throw std::length_error("vector<T> overlong");
      }

      const std::size_t count = GetGlyphPageEntryCount(page);
      if (count < kGlyphEntriesPerPage) {
        page.resize(kGlyphEntriesPerPage, fillValue);
      } else if (count > kGlyphEntriesPerPage) {
        page.erase(page.begin() + static_cast<std::ptrdiff_t>(kGlyphEntriesPerPage), page.end());
      }
    }

    /**
     * Normalizes one glyph page to 256 entries using zero/default glyph fill.
     */
    void NormalizeGlyphPageTo256ZeroFill(
      CD3DFont::SCharInfoPage& page
    )
    {
      const CD3DFont::SCharInfo fill{};
      NormalizeGlyphPageTo256(page, fill);
    }

    /**
     * The entry of a code point, on a page of 256. The pages above U+FFFF come when a text has a character there.
     */
    CD3DFont::SCharInfo& SlotOf(
      CD3DFont::SCharInfoPages& pages,
      const char32_t codePoint
    )
    {
      const std::size_t pageIndex = codePoint >> 8u;
      if (pageIndex >= pages.size()) {
        pages.resize(pageIndex + 1u);
      }
      CD3DFont::SCharInfoPage& page = pages[pageIndex];
      if (page.size() != 256u) {
        NormalizeGlyphPageTo256ZeroFill(page);
      }
      return page[codePoint & 0xFFu];
    }

    /**
     * Returns the allocator max-count constant for 8-byte word-pair lanes.
     */
    [[nodiscard]] constexpr std::size_t GetDxtWordPairMaxCount() noexcept
    {
      return 0x1FFFFFFFu;
    }

    /**
     * Throws the legacy vector length_error used by DXT scratch growth paths.
     */
    [[noreturn]] void ThrowVectorTooLong()
    {
      throw std::length_error("vector<T> overlong");
    }

    /**
     * Releases intrusive font ownership payload for one map iterator range and
     * erases matching cache nodes.
     */
    void ReleaseFontCacheRange(
      FontCacheMap& cache,
      FontCacheMap::iterator begin,
      const FontCacheMap::iterator end
    )
    {
      if (begin == cache.begin() && end == GetFontCacheHead()) {
        for (auto& [lookup, cachedFont] : cache) {
          (void)lookup;
          ReleaseFontCacheEntry(cachedFont);
        }
        cache.clear();
        return;
      }

      while (begin != end) {
        ReleaseFontCacheEntry(begin->second);
        begin = cache.erase(begin);
      }
    }

    /**
     * Clears and tears down the static D3D font-cache map at process shutdown.
     */
    void ShutdownFontCache()
    {
      FontCacheMap& cache = GetFontCache();
      ReleaseFontCacheRange(cache, GetFontCacheBegin(), GetFontCacheHead());
    }

    void RegisterFontCacheTeardown()
    {
      static const bool registered = []() {
        std::atexit(ShutdownFontCache);
        return true;
      }();
      (void)registered;
    }

    /**
     * The returned handle adopts the reference `Create` has already counted.
     */
    [[nodiscard]] CountedPtr<CD3DFont> MakeFontHandle(
      CD3DFont* const font
    ) noexcept
    {
      CountedPtr<CD3DFont> handle;
      handle.tex = font;
      return handle;
    }

    [[nodiscard]] std::uint32_t PackKerningKey(
      const CD3DFont::SKerningPair& pair
    ) noexcept
    {
      const auto left = static_cast<std::uint16_t>(pair.mLeft);
      const auto right = static_cast<std::uint16_t>(pair.mRight);
      return static_cast<std::uint32_t>(left) | (static_cast<std::uint32_t>(right) << 16u);
    }

    /**
     * Orders one kerning-pair lane by packed (left,right) key.
     */
    void SortKerningPairsByPackedKey(
      CD3DFont::KerningPairVector& pairs
    )
    {
      std::sort(
        GetKerningPairsBegin(pairs),
        GetKerningPairsEnd(pairs),
        [](const CD3DFont::SKerningPair& lhs, const CD3DFont::SKerningPair& rhs) {
        return PackKerningKey(lhs) < PackKerningKey(rhs);
      }
      );
    }

    /**
     * Takes a mod's atlas once it has been cooked: from then on the font has that file's metrics and advances, so
     * what GDI's default font measured is dropped along with its glyphs.
     */
    void PollModFontBinding(
      CD3DFont& font,
      MsdfBinding& binding
    )
    {
      if (!binding.mIsMod || binding.mAtlas) {
        return;
      }
      binding.mAtlas = MSDF_FindAtlas(binding.mFace.c_str());
      if (!binding.mAtlas) {
        return;
      }
      const SMsdfFontAtlas& atlas = *binding.mAtlas;
      const float size = static_cast<float>(binding.mPointSize);
      binding.mStrike = FindMsdfStrike(atlas, binding.mPointSize);
      scfa::Logf(
        "MSDF: %s at %d px drawn from %s",
        binding.mFace.c_str(),
        binding.mPointSize,
        binding.mStrike != nullptr ? "its bitmaps" : "its distance field"
      );
      font.mAscent = std::ceil(atlas.mAscent * size);
      font.mDescent = std::ceil(atlas.mDescent * size);
      font.mHeight = font.mAscent + font.mDescent;
      font.mInternalLeading = (std::max)(0.0f, font.mHeight - size);
      font.mExternalLeading = (std::max)(0.0f, std::round(atlas.mLineGap * size));
      binding.mHeightMap.emplace(atlas.mHeightMetrics, binding.mPointSize, font.mAscent);
      MSDF_FlushPendingText();
      DestroyGlyphPageCache(font.mCharInfo);
      InitializeGlyphPageCache(font.mCharInfo);
    }

    /**
     * Added in our engine implementation (ren_GlyphAdvanceOnly): whether screen text in this font draws through GDI
     * glyphs.
     */
    [[nodiscard]] bool DrawsThroughGdiGlyphs(
      const CD3DFont& font
    )
    {
      const auto bound = sMsdfBindings.find(&font);
      if (bound == sMsdfBindings.end()) {
        return true;
      }
      const MsdfBinding& binding = bound->second;
      if (binding.mIsMod) {
        return binding.mStrike != nullptr;
      }
      return !ren_MsdfText || binding.mPointSize < ren_MsdfTextMinSize;
    }

    /**
     * Added in our engine implementation (ren_MsdfAdvances): whether `font`'s advances are its outline's own: a
     * game font MSDF draws, with the switch on. A mod's font has its atlas's advances already.
     */
    [[nodiscard]] bool TakesPreciseAdvances(
      const CD3DFont& font
    )
    {
      if (!ren_MsdfAdvances) {
        return false;
      }
      const auto bound = sMsdfBindings.find(&font);
      return bound != sMsdfBindings.end() && !bound->second.mIsMod && !DrawsThroughGdiGlyphs(font);
    }

    /**
     * Added in our engine implementation (ren_MsdfAdvances): which advances a game font of `pointSize` takes now
     * (1 its outline's).
     */
    [[nodiscard]] int AdvanceModeFor(
      const std::int32_t pointSize
    )
    {
      return ren_MsdfAdvances && ren_MsdfText && pointSize >= ren_MsdfTextMinSize ? 1 : 0;
    }

    /**
     * Added in our engine implementation (ren_MsdfAdvances): when the switches change which advances fonts take.
     */
    void SyncAdvanceMode(
      CD3DFont& /*font*/
    )
    {
      static int sAppliedSwitches = -1;
      const int switches =
        (ren_MsdfAdvances ? 1 : 0) | (ren_MsdfText ? 2 : 0) | (std::max(0, ren_MsdfTextMinSize) << 2);
      if (switches == sAppliedSwitches) {
        return;
      }
      sAppliedSwitches = switches;
      for (auto& [font, binding] : sMsdfBindings) {
        if (binding.mIsMod) {
          continue;
        }
        const int mode = AdvanceModeFor(binding.mPointSize);
        if (binding.mAdvanceMode != mode) {
          if (binding.mAdvanceMode != -1) {
            CD3DFont& changed = const_cast<CD3DFont&>(*font);
            DestroyGlyphPageCache(changed.mCharInfo);
            InitializeGlyphPageCache(changed.mCharInfo);
          }
          binding.mAdvanceMode = mode;
        }
      }
    }

    /**
     * Added in our engine implementation (ren_GlyphCache): the glyph cache's key for one of the font's characters,
     * 0 when the font has no identity.
     */
    [[nodiscard]] std::uint64_t CachedGlyphKey(
      const CD3DFont& font,
      const char32_t chText
    )
    {
      std::uint64_t fontIdentity = 0;
      {
        const std::lock_guard<std::mutex> lock(gFontIdentityLock);
        const auto found = FontIdentities().find(&font);
        if (found != FontIdentities().end()) {
          fontIdentity = found->second;
        }
      }
      if (fontIdentity == 0) {
        return 0;
      }
      // Added in our engine implementation (ren_MsdfAdvances): an outline's own advance
      // under a key of its own.
      return GlyphKey(TakesPreciseAdvances(font) ? (fontIdentity ^ kPreciseAdvanceKeySalt) : fontIdentity, chText);
    }

    /**
     * A character's advance as GetCharInfo takes it: the width GDI measures for it (DrawTextW with flags 0xC20,
     * DT_CALCRECT | DT_SINGLELINE | DT_NOPREFIX), or, added in our engine implementation (issue #304).
     */
    [[nodiscard]] float MeasureCharAdvance(
      CD3DFont& font,
      const char32_t chText,
      const SMsdfStrike*& outStrike,
      const SMsdfStrikeGlyph*& outStrikeGlyph,
      const float knownAdvance = 0.0f
    )
    {
      float advance = knownAdvance;
      if (knownAdvance == 0.0f) {
        const scfa::CodePointUnits<wchar_t> letter{chText};
        RECT textRect{};
        // Added in our engine implementation (ren_MsdfAdvances): the outline's own advance, measured at
        // kPreciseAdvanceScale times the size, where the hinting's rounding is under a pixel's eighth.
        const auto bound = TakesPreciseAdvances(font) ? sMsdfBindings.find(&font) : sMsdfBindings.end();
        if (bound != sMsdfBindings.end()) {
          MsdfBinding& binding = bound->second;
          if (binding.mPreciseFont == nullptr) {
            binding.mPreciseFont = CreateFontA(
              -binding.mPointSize * kPreciseAdvanceScale, 0, 0, 0, 0, 0, 0, 0, 1u, 0, 0, 4u, 0, binding.mFace.c_str()
            );
          }
          if (binding.mPreciseFont != nullptr) {
            const HGDIOBJ previous = SelectObject(font.mDeviceContext, binding.mPreciseFont);
            (void)DrawTextW(font.mDeviceContext, letter.data, letter.count, &textRect, 0xC20u);
            (void)SelectObject(font.mDeviceContext, previous);
            advance = static_cast<float>(textRect.right - textRect.left) / static_cast<float>(kPreciseAdvanceScale);
          }
        }
        if (advance == 0.0f) {
          textRect = RECT{};
          (void)DrawTextW(font.mDeviceContext, letter.data, letter.count, &textRect, 0xC20u);
          advance = static_cast<float>(textRect.right - textRect.left);
        }
      }

      outStrike = nullptr;
      outStrikeGlyph = nullptr;
      if (sHasModFonts) {
        const auto bound = sMsdfBindings.find(&font);
        if (bound != sMsdfBindings.end() && bound->second.mIsMod && bound->second.mAtlas) {
          const MsdfBinding& binding = bound->second;
          const SMsdfGlyph* const glyph =
            binding.mNoPage ? nullptr : FindMsdfGlyph(*binding.mAtlas, static_cast<std::uint32_t>(chText));
          if (glyph != nullptr) {
            advance = glyph->mAdvance * static_cast<float>(binding.mPointSize);
          }
          outStrike = binding.mStrike;
          outStrikeGlyph =
            outStrike != nullptr ? FindMsdfStrikeGlyph(*outStrike, static_cast<std::uint32_t>(chText)) : nullptr;
          if (outStrikeGlyph != nullptr) {
            advance = outStrikeGlyph->mAdvance;
          }
        }
      }
      return knownAdvance != 0.0f ? knownAdvance : advance;
    }
  } // namespace

  bool CD3DFont::IsModFont() const
  {
    if (!sHasModFonts) {
      return false;
    }
    const auto bound = sMsdfBindings.find(this);
    return bound != sMsdfBindings.end() && bound->second.mIsMod;
  }

  bool CD3DFont::GlyphsSettled() const
  {
    const auto bound = sMsdfBindings.find(this);
    return bound == sMsdfBindings.end() || !bound->second.mIsMod || bound->second.mAtlas != nullptr;
  }

  std::uint32_t CD3DFont::DrawSwitches()
  {
    const std::uint32_t switches = (ren_MsdfText ? 1u : 0u) | (ren_MsdfAdvances ? 2u : 0u) |
      (ren_GlyphAdvanceOnly ? 4u : 0u) | (static_cast<std::uint32_t>(ren_MsdfTextMinSize) << 3u);
    return switches ^ std::bit_cast<std::uint32_t>(UI_PixelsPerUnit());
  }

  void CD3DFont::PollModFont()
  {
    if (!sHasModFonts) {
      return;
    }
    const auto bound = sMsdfBindings.find(this);
    if (bound != sMsdfBindings.end()) {
      PollModFontBinding(*this, bound->second);
    }
  }

  /**
   * Looks up or creates one cached D3D font object for point-size + face-name.
   */
  CountedPtr<CD3DFont> CD3DFont::Create(
    const std::int32_t pointSize,
    const scfa::StrArg faceName
  )
  {
    RegisterFontCacheTeardown();

    const FontLookup lookup = MakeFontLookup(pointSize, faceName);
    const auto existingIt = FindCachedFont(lookup);
    if (existingIt != GetFontCacheEnd()) {
      CD3DFont* const existingFont = existingIt->second;
      if (existingFont != nullptr) {
        ++existingFont->mRefCount;
      }
      return MakeFontHandle(existingFont);
    }

    // A mod's family never reaches GDI; its name means nothing there anyway, and its file was never loaded there.
    const bool isModFace = lookup.mFace.starts_with("mod:");
    const HFONT createdWin32Font = CreateFontA(
      -pointSize, 0, 0, 0, 0, 0, 0, 0, 1u, 0, 0, 4u, 0, isModFace ? kModFontFallbackFace : lookup.mFace.c_str()
    );
    if (createdWin32Font == nullptr) {
      return {};
    }

    CD3DFont* const createdFont = new CD3DFont(createdWin32Font);

    MsdfBinding binding{};
    binding.mFace = lookup.mFace;
    binding.mPointSize = pointSize;
    binding.mIsMod = isModFace;
    binding.mAdvanceMode =
      isModFace ? -1 : AdvanceModeFor(pointSize); // Added in our engine implementation (ren_MsdfAdvances)
    sHasModFonts = sHasModFonts || isModFace;
    sMsdfBindings[createdFont] = std::move(binding);

    ++createdFont->mRefCount; // cache-owned reference
    const auto [insertedIt, inserted] = InsertFontCacheEntry(lookup, createdFont);
    if (!inserted) {
      ReleaseIntrusiveFont(createdFont);
      CD3DFont* const racedFont = insertedIt->second;
      if (racedFont != nullptr) {
        ++racedFont->mRefCount;
      }
      return MakeFontHandle(racedFont);
    }

    ++createdFont->mRefCount; // returned-handle reference
    return MakeFontHandle(createdFont);
  }

  /**
   * Initializes D3D font metrics, glyph-page cache lanes, and kerning pairs
   * from one Win32 font handle.
   */
  CD3DFont::CD3DFont(
    const HFONT font
  )
    : CountedObject()
    , mFont(font)
    , mIsTruetype(false)
    , mHeight(0.0f)
    , mAscent(0.0f)
    , mDescent(0.0f)
    , mInternalLeading(0.0f)
    , mExternalLeading(0.0f)
    , mAveCharWidth(0.0f)
    , mOverhang(0.0f)
    , mCharInfo()
    , mKerningPairs()
    , mDeviceContext(nullptr)
    , mBitmap(nullptr)
  {
    InitializeGlyphPageCache(mCharInfo);

    mDeviceContext = CreateCompatibleDC(nullptr);
    if (mDeviceContext == nullptr) {
      return;
    }

    mBitmap = CreateBitmap(128, 128, 1u, 0x20u, nullptr);
    SelectObject(mDeviceContext, mBitmap);
    SelectObject(mDeviceContext, mFont);

    TEXTMETRICW metrics{};
    GetTextMetricsW(mDeviceContext, &metrics);

    mHeight = static_cast<float>(metrics.tmHeight);
    mAscent = static_cast<float>(metrics.tmAscent);
    mDescent = static_cast<float>(metrics.tmDescent);
    mInternalLeading = static_cast<float>(metrics.tmInternalLeading);
    mExternalLeading = static_cast<float>(metrics.tmExternalLeading);
    mAveCharWidth = static_cast<float>(metrics.tmAveCharWidth);
    mOverhang = static_cast<float>(metrics.tmOverhang);
    mIsTruetype = (metrics.tmPitchAndFamily & TMPF_TRUETYPE) != 0;
    // Added in our engine implementation: the interface's own faces put their capitals where Arial's go.
    TakeArialLineBox(*this, mDeviceContext, metrics);

    // Added in our engine implementation (ren_GlyphCache): which font this is, for
    // the cached glyphs.
    if (ren_GlyphCache) {
      const std::uint64_t identity = ComputeFontIdentity(mDeviceContext);
      const std::lock_guard<std::mutex> lock(gFontIdentityLock);
      FontIdentities()[this] = identity;
    }

    const int kerningPairCount = GetKerningPairsW(mDeviceContext, 0, nullptr);
    if (kerningPairCount <= 0) {
      return;
    }

    std::vector<KERNINGPAIR> kerningPairs(static_cast<std::size_t>(kerningPairCount));
    GetKerningPairsW(mDeviceContext, static_cast<DWORD>(kerningPairCount), kerningPairs.data());

    InitKerningPairBufferZeroFill(static_cast<std::size_t>(kerningPairCount), mKerningPairs);
    SKerningPair* const kerningPairBegin = GetKerningPairsBegin(mKerningPairs);
    for (std::size_t index = 0; index < kerningPairs.size(); ++index) {
      const KERNINGPAIR& source = kerningPairs[index];
      SKerningPair& dest = *GetKerningPairAt(kerningPairBegin, index);
      dest.mLeft = source.wFirst;
      dest.mRight = source.wSecond;
      dest.mAmount = static_cast<float>(source.iKernAmount);
    }

    SortKerningPairsByPackedKey(mKerningPairs);
  }

  /**
   * Executes the scalar-deleting-dtor thunk path used by intrusive release
   * callsites.
   */
  CD3DFont* CD3DFont::Release(
    const std::int32_t destroyNow
  )
  {
    this->~CD3DFont();
    if ((destroyNow & 1) != 0) {
      ::operator delete(this);
    }
    return this;
  }

  /**
   * Releases Win32 font/DC/bitmap resources and tears down glyph + kerning
   * container ownership lanes.
   */
  CD3DFont::~CD3DFont()
  {
    {
      const std::lock_guard<std::mutex> lock(gFontIdentityLock);
      FontIdentities().erase(this);
    }
    {
      const std::lock_guard<std::mutex> lock(gGdiCellLock);
      GdiCells().erase(this);
    }
    if (const auto bound = sMsdfBindings.find(this); bound != sMsdfBindings.end()) {
      if (bound->second.mPreciseFont != nullptr) {
        DeleteObject(bound->second.mPreciseFont); // Added in our engine implementation (ren_MsdfAdvances)
      }
      sMsdfBindings.erase(bound);
    }

    mKerningPairs = CD3DFont::KerningPairVector{};
    DestroyGlyphPageCache(mCharInfo);

    if (mFont != nullptr) {
      DeleteObject(mFont);
      mFont = nullptr;
    }

    if (mBitmap != nullptr) {
      DeleteObject(mBitmap);
      mBitmap = nullptr;
    }

    if (mDeviceContext != nullptr) {
      DeleteObject(mDeviceContext);
      mDeviceContext = nullptr;
    }
  }

  /**
   * Returns cached glyph metrics/texture info for one code point,
   * building the glyph page/atlas data on first use.
   */
  const CD3DFont::SCharInfo& CD3DFont::GetCharInfo(
    const char32_t chText
  )
  {
    constexpr int kGlyphScratchWidth = 128;
    constexpr int kGlyphScratchHeight = 128;
    constexpr std::uint32_t kDxtOpaqueColorBlock = 0x000000000000FFFFull;

    SyncAdvanceMode(*this); // Added in our engine implementation (ren_MsdfAdvances)
    SCharInfo& charInfo = SlotOf(mCharInfo, chText);
    if (charInfo.mTex || mDeviceContext == nullptr) {
      return charInfo;
    }

    // SCFA_GPU_PROFILE: a glyph built now, from the persistent cache or rasterised through GDI.
    scfa::gal::CpuProfileScope profileBuild("FontGlyphBuild");
    SCFA_PROFILE_COUNT("font.glyphbuilds", 1);

    // Added in our engine implementation (ren_GlyphCache): the glyph an earlier launch rasterized;
    // the session's first one is rasterized below as well and compared.
    std::uint64_t glyphKey = 0;
    bool verifyCached = false;
    SCachedGlyph cachedGlyph;
    if (ren_GlyphCache) {
      glyphKey = CachedGlyphKey(*this, chText);
      if (glyphKey != 0) {
        // An advance-only entry (ren_GlyphAdvanceOnly) has no glyph: rasterize it, and the glyph replaces it.
        const SCachedGlyph* const cached = GlyphCache().Find(glyphKey);
        if (cached != nullptr && !cached->IsAdvanceOnly()) {
          if (gGlyphCacheVerified.load(std::memory_order_relaxed)) {
            charInfo.mTex = CD3DBatchTexture::FromDXT5(
              cached->mBlockWidth, cached->mBlockHeight, cached->mBlocks.data(), 16u * (cached->mBlockWidth / 4u)
            );
            charInfo.mV2 = cached->mV2;
            charInfo.mV3 = cached->mV3;
            charInfo.mV4 = cached->mV4;
            charInfo.mV5 = cached->mV5;
            charInfo.mAdvance = cached->mAdvance;
            return charInfo;
          }
          verifyCached = true;
          cachedGlyph = *cached;
        }
      }
    }

    (void)SetTextAlign(mDeviceContext, 0x18u);
    const GdiCell cell = GlyphCell(*this);
    const int baselineAscent = static_cast<int>(std::ceil(cell.mAscent + 1.0f));
    const int baselineDescent = static_cast<int>(std::ceil(cell.mDescent));

    // Added in our engine implementation (issue #304): a mod's font, once its atlas is here, has its own advances
    // and small bitmaps.
    const SMsdfStrike* modStrike = nullptr;
    const SMsdfStrikeGlyph* modStrikeGlyph = nullptr;
    // Added in our engine implementation (ren_GlyphAdvanceOnly): an advance GetCharAdvance measured is in the
    // entry already (the only way an entry without a texture has one, as pages start zeroed and are reset whenever
    // advances change).
    const float advance = MeasureCharAdvance(*this, chText, modStrike, modStrikeGlyph, charInfo.mAdvance);

    int glyphWidth = (static_cast<int>((mAveCharWidth * 2.0f) + advance) + 3) & ~3;
    int glyphHeight = (baselineAscent + baselineDescent + 4) & ~3;
    const int baselineX = static_cast<int>(mAveCharWidth);

    if (glyphWidth > kGlyphScratchWidth) {
      scfa::Warnf("Limiting character u+%04x to MAX_CHAR_WIDTH", static_cast<unsigned int>(chText));
      glyphWidth = kGlyphScratchWidth;
    }
    if (glyphHeight > kGlyphScratchHeight) {
      scfa::Warnf("Limiting character u+%04x to MAX_CHAR_HEIGHT", static_cast<unsigned int>(chText));
      glyphHeight = kGlyphScratchHeight;
    }

    RECT clearRect{};
    clearRect.right = glyphWidth + 4;
    clearRect.bottom = glyphHeight + 4;
    (void)FillRect(mDeviceContext, &clearRect, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
    (void)SetBkColor(mDeviceContext, RGB(0, 0, 0));
    (void)SetTextColor(mDeviceContext, RGB(255, 255, 255));

    RECT drawRect{};
    drawRect.left = baselineX;
    drawRect.right = baselineX;
    drawRect.top = baselineAscent;
    drawRect.bottom = baselineAscent;
    const scfa::CodePointUnits<wchar_t> letter{chText};
    (void)DrawTextW(mDeviceContext, letter.data, letter.count, &drawRect, 0x920u);

    std::array<COLORREF, static_cast<std::size_t>(kGlyphScratchWidth * kGlyphScratchHeight)> pixels{};
    const int sampleWidth = (std::min)(glyphWidth + 4, kGlyphScratchWidth);
    const int sampleHeight = (std::min)(glyphHeight + 4, kGlyphScratchHeight);
    const auto readWithGetPixel =
      [&](std::array<COLORREF, static_cast<std::size_t>(kGlyphScratchWidth * kGlyphScratchHeight)>& out) {
      for (int y = 0; y < sampleHeight; ++y) {
        for (int x = 0; x < sampleWidth; ++x) {
          out[static_cast<std::size_t>(y * kGlyphScratchWidth + x)] = GetPixel(mDeviceContext, x, y);
        }
      }
    };
    if (
      ren_GlyphBitmapRead &&
      ReadGlyphBitmap(mBitmap, kGlyphScratchWidth, kGlyphScratchHeight, sampleWidth, sampleHeight, pixels)
    ) {
      // Added in our engine implementation (ren_GlyphBitmapRead): the whole 128x128 scratch bitmap
      // in one call, one kernel call each: 70 ms in a zoom frame that met new characters. The first
      // glyph of the session is read both ways; any difference turns the fast read off for good.
      static bool sChecked = false;
      if (!sChecked) {
        sChecked = true;
        std::array<COLORREF, static_cast<std::size_t>(kGlyphScratchWidth * kGlyphScratchHeight)> reference{};
        readWithGetPixel(reference);
        if (reference != pixels) {
          scfa::Warnf(
            "CD3DFont: the glyph bitmap read differs from GetPixel; reading glyphs with GetPixel from now on"
          );
          ren_GlyphBitmapRead = false;
          pixels = reference;
        }
      }
    } else {
      readWithGetPixel(pixels);
    }

    if (modStrikeGlyph != nullptr) {
      // The rest of this function only sees pixels, so a mod's bitmap takes GDI's place here and every
      // renderer draws it the way it draws any glyph.
      pixels.fill(0u);
      const std::uint8_t* const coverage = modStrike->mCoverage.data() + modStrikeGlyph->mOffset;
      for (int row = 0; row < modStrikeGlyph->mHeight; ++row) {
        const int y = baselineAscent - modStrikeGlyph->mTop + row;
        for (int column = 0; column < modStrikeGlyph->mWidth; ++column) {
          const int x = baselineX + modStrikeGlyph->mLeft + column;
          if (x >= 0 && x < sampleWidth && y >= 0 && y < sampleHeight) {
            const std::uint8_t value = coverage
              [static_cast<std::size_t>(row) * static_cast<std::size_t>(modStrikeGlyph->mWidth) +
               static_cast<std::size_t>(column)];
            pixels[static_cast<std::size_t>(y * kGlyphScratchWidth + x)] = RGB(value, value, value);
          }
        }
      }
    }

    auto isColumnBlack = [&pixels](const int x, const int yMin, const int yMaxExclusive) noexcept {
      for (int y = yMin; y < yMaxExclusive; ++y) {
        if (pixels[static_cast<std::size_t>(y * kGlyphScratchWidth + x)] != 0u) {
          return false;
        }
      }
      return true;
    };
    auto isRowBlack = [&pixels](const int y, const int xMin, const int xMaxExclusive) noexcept {
      for (int x = xMin; x < xMaxExclusive; ++x) {
        if (pixels[static_cast<std::size_t>(y * kGlyphScratchWidth + x)] != 0u) {
          return false;
        }
      }
      return true;
    };

    if (!isRowBlack(0, 0, glyphWidth)) {
      scfa::Warnf("Upper edge of character u+%04x is not black!", static_cast<unsigned int>(chText));
    }
    if (!isColumnBlack(0, 0, glyphHeight)) {
      scfa::Warnf("Left side of character u+%04x is not black!", static_cast<unsigned int>(chText));
    }
    {
      const int rightEdgeX = (std::min)(glyphWidth + 1, kGlyphScratchWidth - 1);
      if (!isColumnBlack(rightEdgeX, 0, glyphHeight)) {
        scfa::Warnf("Right side of character u+%04x is not black!", static_cast<unsigned int>(chText));
      }
    }
    {
      const int bottomEdgeY = (std::min)(glyphHeight, kGlyphScratchHeight - 1);
      if (!isRowBlack(bottomEdgeY, 0, glyphWidth)) {
        scfa::Warnf("Lower edge of character u+%04x is not black!", static_cast<unsigned int>(chText));
      }
    }

    int xMin = 0;
    for (int x = 1; x < glyphWidth; ++x) {
      if (isColumnBlack(x, 0, glyphHeight)) {
        ++xMin;
      } else {
        break;
      }
    }

    // The scanned column trails the running bound by two. So the bound settles
    // at `lastInkColumn + 2`, not at `lastInkColumn`.
    //
    // Scanning at the bound instead - what this did before - burns two extra
    // iterations on the black padding and lands two columns short. After the
    // round-up to a 4-pixel DXT block that is frequently a whole block, which
    // is what cropped the right edge off glyphs ('P' as 'F', 'U' as 'L', '1'
    // as its bare top flag).
    int xMaxExclusive = glyphWidth;
    while (xMaxExclusive > 1) {
      const int sampleX = (std::min)(xMaxExclusive - 2, kGlyphScratchWidth - 1);
      if (sampleX < 0 || !isColumnBlack(sampleX, 0, glyphHeight)) {
        break;
      }
      --xMaxExclusive;
    }
    if (xMaxExclusive <= xMin) {
      xMaxExclusive = xMin + 1;
    }

    int blockWidth = (xMaxExclusive - xMin + 3) & ~3;
    if (blockWidth <= 0) {
      blockWidth = 4;
      xMin = 0;
    }
    if (xMin + blockWidth > kGlyphScratchWidth) {
      blockWidth = ((kGlyphScratchWidth - xMin) & ~3);
      if (blockWidth <= 0) {
        xMin = 0;
        blockWidth = kGlyphScratchWidth & ~3;
      }
    }

    int yMin = 0;
    int yMaxExclusive = glyphHeight;
    while (yMaxExclusive > 1) {
      const int sampleY = yMaxExclusive - 2;
      if (sampleY < 0 || !isRowBlack(sampleY, xMin, xMin + blockWidth)) {
        break;
      }
      --yMaxExclusive;
    }
    while ((yMin + 1) < yMaxExclusive) {
      if (!isRowBlack(yMin + 1, xMin, xMin + blockWidth)) {
        break;
      }
      ++yMin;
    }

    int blockHeight = (yMaxExclusive - yMin + 3) & ~3;
    if (blockHeight <= 0) {
      blockHeight = 4;
      yMin = 0;
    }
    if (yMin + blockHeight > kGlyphScratchHeight) {
      blockHeight = ((kGlyphScratchHeight - yMin) & ~3);
      if (blockHeight <= 0) {
        yMin = 0;
        blockHeight = kGlyphScratchHeight & ~3;
      }
    }

    const std::uint32_t blockCount = static_cast<std::uint32_t>((blockWidth / 4) * (blockHeight / 4));
    std::vector<std::uint64_t> dxt5Blocks;
    dxt5Blocks.reserve(static_cast<std::size_t>(blockCount) * 2u);

    for (int y = yMin; y < (yMin + blockHeight); y += 4) {
      for (int x = xMin; x < (xMin + blockWidth); x += 4) {
        const auto* const source =
          reinterpret_cast<const std::uint8_t*>(&pixels[static_cast<std::size_t>(y * kGlyphScratchWidth + x)]);
        dxt5Blocks.push_back(DXT_EncodeAlphaBlock(source, static_cast<int>(sizeof(COLORREF)), kGlyphScratchWidth * 4));
        dxt5Blocks.push_back(kDxtOpaqueColorBlock);
      }
    }

    const std::uint32_t sourcePitchBytes =
      static_cast<std::uint32_t>(16u * (static_cast<std::uint32_t>(blockWidth) / 4u));
    charInfo.mTex = CD3DBatchTexture::FromDXT5(
      static_cast<std::uint32_t>(blockWidth),
      static_cast<std::uint32_t>(blockHeight),
      dxt5Blocks.data(),
      sourcePitchBytes
    );

    charInfo.mV2 = static_cast<float>(xMin - baselineX);
    charInfo.mV3 = static_cast<float>(baselineAscent - (yMin + blockHeight));
    charInfo.mV4 = static_cast<float>((xMin + blockWidth) - baselineX);
    charInfo.mV5 = static_cast<float>(baselineAscent - yMin);
    charInfo.mAdvance = advance;

    if (glyphKey != 0 && ren_GlyphCache) {
      SCachedGlyph rasterized;
      rasterized.mBlockWidth = static_cast<std::uint16_t>(blockWidth);
      rasterized.mBlockHeight = static_cast<std::uint16_t>(blockHeight);
      rasterized.mV2 = charInfo.mV2;
      rasterized.mV3 = charInfo.mV3;
      rasterized.mV4 = charInfo.mV4;
      rasterized.mV5 = charInfo.mV5;
      rasterized.mAdvance = charInfo.mAdvance;
      rasterized.mBlocks = std::move(dxt5Blocks);
      if (verifyCached) {
        if (rasterized == cachedGlyph) {
          gGlyphCacheVerified = true;
        } else {
          scfa::Warnf(
            "CD3DFont: a cached glyph (u+%04x) differs from its rasterization; glyphs are rasterized from now on",
            static_cast<unsigned int>(chText)
          );
          ren_GlyphCache = false;
          GlyphCache().Drop();
        }
      } else {
        GlyphCache().Add(glyphKey, std::move(rasterized));
      }
    }
    return charInfo;
  }

  /**
   * Added in our engine implementation (ren_GlyphAdvanceOnly): the advance GetCharInfo gives a character, without
   * building its glyph when it isn't built yet.
   */
  float CD3DFont::GetCharAdvance(
    const char32_t chText
  )
  {
    if (!ren_GlyphAdvanceOnly) {
      return GetCharInfo(chText).mAdvance;
    }
    SyncAdvanceMode(*this); // Added in our engine implementation (ren_MsdfAdvances)
    SCharInfo& charInfo = SlotOf(mCharInfo, chText);
    // A zero advance can't be told from one not measured yet; such a character takes the built path below.
    if (charInfo.mTex || mDeviceContext == nullptr || charInfo.mAdvance != 0.0f) {
      return charInfo.mAdvance;
    }
    if (DrawsThroughGdiGlyphs(*this)) {
      return GetCharInfo(chText).mAdvance;
    }

    // The glyph cache holds the advance of every character an earlier launch built or measured. A mod font's
    // advance changes when its atlas arrives, so its characters are measured every launch and not kept.
    std::uint64_t glyphKey = 0;
    if (ren_GlyphCache && !IsModFont()) {
      glyphKey = CachedGlyphKey(*this, chText);
    }
    float cachedAdvance = 0.0f;
    bool cachedAdvanceOnly = false;
    const bool isCached = glyphKey != 0 && GlyphCache().FindAdvance(glyphKey, cachedAdvance, cachedAdvanceOnly);
    const bool checkCached = isCached && cachedAdvance != 0.0f;
    if (checkCached) {
      if (
        gGlyphCacheVerified.load(std::memory_order_relaxed) || gGlyphAdvanceVerified.load(std::memory_order_relaxed)
      ) {
        charInfo.mAdvance = cachedAdvance;
        return charInfo.mAdvance;
      }
      // The session's first cached entry is checked against GDI, as the cache does for its glyphs: a glyph by
      // GetCharInfo, which rasterizes and compares it; an advance by measuring it below.
      if (!cachedAdvanceOnly) {
        return GetCharInfo(chText).mAdvance;
      }
    }

    (void)SetTextAlign(mDeviceContext, 0x18u);
    const SMsdfStrike* modStrike = nullptr;
    const SMsdfStrikeGlyph* modStrikeGlyph = nullptr;
    const float advance = MeasureCharAdvance(*this, chText, modStrike, modStrikeGlyph);
    if (checkCached) {
      if (advance == cachedAdvance) {
        gGlyphAdvanceVerified = true;
      } else {
        scfa::Warnf(
          "CD3DFont: a cached advance (u+%04x) differs from GDI's; glyphs are rasterized from now on",
          static_cast<unsigned int>(chText)
        );
        ren_GlyphCache = false;
        GlyphCache().Drop();
      }
    }
    if (advance == 0.0f) {
      return GetCharInfo(chText).mAdvance;
    }
    charInfo.mAdvance = advance;
    if (glyphKey != 0 && !isCached && ren_GlyphCache) {
      SCachedGlyph measured; // advance-only: 0 by 0, no blocks
      measured.mAdvance = advance;
      GlyphCache().Add(glyphKey, std::move(measured));
    }
    return advance;
  }

  /**
   * Draws one UTF-8 string along caller-provided axis vectors and returns the
   * final pen position.
   */
  Vector3f CD3DFont::Render(
    const scfa::StrArg text,
    CD3DPrimBatcher* const primBatcher,
    const Vector3f& origin,
    const Vector3f& xAxis,
    const Vector3f& yAxis,
    const std::uint32_t color,
    const float glyphScale,
    const float maxAdvance
  )
  {
    scfa::gal::CpuProfileScope profileText("FontRender");
    PollModFont();
    Vector3f cursor = origin;
    if (
      (ren_MsdfText || IsModFont()) &&
      RenderMsdfText(*this, text, *primBatcher, origin, xAxis, yAxis, color, maxAdvance, cursor)
    ) {
      return cursor;
    }

    // Added in our engine implementation (issue #1113): glyphs of GDI in an enlarged interface are made at their size
    // on the screen. Each word stands where the unit font's would, as the text was measured by that one.
    if (const float units = InterfaceSizeOf(*primBatcher); units != 1.0f) {
      if (const CountedPtr<CD3DFont> sharp = SharpFontOf(*this, units); sharp.tex != nullptr) {
        const VMatrix4& view = primBatcher->mViewMatrix;
        const bool snap = ren_TextPixelSnap && view.r[0].x == units;
        const auto wholePixel = [units](const float pen, const float moved) {
          return (std::floor(pen * units + moved + 0.5f) - moved) / units;
        };
        const float texel = 1.0f / units;
        const LetterPlaces& places = PlaceLetters(*this, *sharp.tex, text, maxAdvance);
        for (const LetterPlaces::Letter& letter : places.Letters()) {
          Vector3f pen = origin + (xAxis * letter.place);
          if (snap) {
            pen.x = wholePixel(pen.x, view.r[3].x);
            pen.y = wholePixel(pen.y, view.r[3].y);
          }
          primBatcher->DrawChar(xAxis * texel, yAxis * texel, sharp.tex->GetCharInfo(letter.glyph), pen, color);
        }
        return origin + (xAxis * places.Advance());
      }
    }

    // Added in our engine implementation (ren_TextPixelSnap): glyph corners are whole pixels from the pen, so a whole
    // starting pixel puts each glyph texel on one screen pixel.
    if (
      ren_TextPixelSnap && xAxis.x == 1.0f && xAxis.y == 0.0f && xAxis.z == 0.0f && yAxis.x == 0.0f &&
      yAxis.y == -1.0f && yAxis.z == 0.0f
    ) {
      cursor.x = std::floor(cursor.x + 0.5f);
      cursor.y = std::floor(cursor.y + 0.5f);
    }

    float totalAdvance = 0.0f;

    char32_t codepoint = 0;
    const char* encoded = scfa::STR_DecodeUtf8Char(text, codepoint);
    while (codepoint != 0) {
      const SCharInfo& charInfo = GetCharInfo(codepoint);
      totalAdvance += charInfo.mAdvance;
      if (std::isfinite(maxAdvance) && totalAdvance > maxAdvance) {
        break;
      }

      primBatcher->DrawChar(xAxis, yAxis, charInfo, cursor, color);

      cursor.x += xAxis.x * charInfo.mAdvance;
      cursor.y += xAxis.y * charInfo.mAdvance;
      cursor.z += xAxis.z * charInfo.mAdvance;

      encoded = scfa::STR_DecodeUtf8Char(encoded, codepoint);
    }

    (void)glyphScale;
    return cursor;
  }

  Vector3f CD3DFont::RenderRetained(
    MsdfRetainedText& retained,
    const scfa::StrArg text,
    CD3DPrimBatcher* const primBatcher,
    const Vector3f& origin,
    const Vector3f& xAxis,
    const Vector3f& yAxis,
    const std::uint32_t color,
    const float maxAdvance
  )
  {
    if (!ui_RetainedDraw || primBatcher == nullptr) {
      retained.quads.valid = false;
      MsdfTextGpuRenderer::Get().PieceNotKept();
      return Render(text, primBatcher, origin, xAxis, yAxis, color, 1.0f, maxAdvance);
    }
    PollModFont();
    // everything the glyph quads are made from, the font's binding included: a font freed and another made at the
    // same address matches only when it would draw the same quads
    const auto bound = sMsdfBindings.find(this);
    const MsdfBinding* const binding = bound != sMsdfBindings.end() ? &bound->second : nullptr;
    const auto word = [](const float value) {
      return std::bit_cast<std::uint32_t>(value);
    };
    const auto pointer = [](const void* const value) {
      return static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(value) >> 4u);
    };
    const std::uint32_t inputs[17] = {
      word(origin.x),
      word(origin.y),
      word(origin.z),
      word(xAxis.x),
      word(xAxis.y),
      word(xAxis.z),
      word(yAxis.x),
      word(yAxis.y),
      word(yAxis.z),
      color,
      word(maxAdvance),
      binding != nullptr ? pointer(binding->mAtlas.get()) : 0u,
      binding != nullptr ? pointer(binding->mFallbackAtlas.get()) : 0u,
      binding != nullptr ? static_cast<std::uint32_t>(binding->mPointSize) : 0u,
      (ren_MsdfText ? 1u : 0u) | (ren_MsdfAdvances ? 2u : 0u) | (ren_GlyphAdvanceOnly ? 4u : 0u) |
        (binding != nullptr && binding->mNoPage ? 8u : 0u),
      static_cast<std::uint32_t>(ren_MsdfTextMinSize),
      word(InterfaceSizeOf(*primBatcher))
    };
    MsdfTextGpuRenderer& renderer = MsdfTextGpuRenderer::Get();
    if (
      retained.quads.valid && retained.font == this && std::memcmp(retained.inputs, inputs, sizeof(inputs)) == 0 &&
      text != nullptr && retained.text == text
    ) {
      CD3DEffect* effect = nullptr;
      CD3DDynamicTextureSheet::TextureHandle texture;
      if (retained.page) {
        (void)retained.page->GetTexture(texture);
      }
      // a new device made the page anew: drawn afresh, which writes the atlases into it again
      if (
        texture.get() != nullptr && texture.get() == retained.pageTexture && ScreenTextTechnique(effect) &&
        renderer.ReplayText(*primBatcher, retained.page, retained.quads)
      ) {
        return Vector3f{retained.cursor[0], retained.cursor[1], retained.cursor[2]};
      }
    }
    retained.text = text != nullptr ? text : "";
    std::memcpy(retained.inputs, inputs, sizeof(inputs));
    retained.font = this;
    sInstancedPage.reset();
    renderer.BeginRetain(retained.quads, *primBatcher, false);
    const Vector3f cursor = Render(text, primBatcher, origin, xAxis, yAxis, color, 1.0f, maxAdvance);
    renderer.EndRetain(sInstancedPage != nullptr);
    retained.page = std::move(sInstancedPage);
    retained.pageTexture = nullptr;
    if (retained.page) {
      CD3DDynamicTextureSheet::TextureHandle texture;
      (void)retained.page->GetTexture(texture);
      retained.pageTexture = texture.get();
    }
    renderer.PieceReads(retained.page);
    retained.cursor[0] = cursor.x;
    retained.cursor[1] = cursor.y;
    retained.cursor[2] = cursor.z;
    return cursor;
  }

  /**
   * Projects one 2D text draw into 3D render space and dispatches to
   * `Render(...)` with screen-space axes.
   */
  void CD3DFont::Render2D(
    const scfa::StrArg text,
    CD3DPrimBatcher* const primBatcher,
    const moho::math::Vector2f& origin,
    const std::uint32_t color,
    const float glyphScale,
    const float /*maxAdvance*/
  )
  {
    const Vector3f origin3D{origin.x, origin.y, 0.0f};
    const Vector3f xAxis{1.0f, 0.0f, 0.0f};
    const Vector3f yAxis{0.0f, -1.0f, 0.0f};
    (void)Render(text, primBatcher, origin3D, xAxis, yAxis, color, glyphScale, scfa::NaN);
  }

  /**
   * Returns cumulative glyph advance for one UTF-8 string.
   */
  float CD3DFont::GetAdvance(
    const scfa::StrArg text,
    const std::int32_t /*flags*/
  )
  {
    PollModFont();
    float advance = 0.0f;
    char32_t codepoint = 0;
    const char* encoded = scfa::STR_DecodeUtf8Char(text, codepoint);
    while (codepoint != 0) {
      advance +=
        GetCharAdvance(codepoint); // Changed in our engine implementation (ren_GlyphAdvanceOnly): was GetCharInfo's
      encoded = scfa::STR_DecodeUtf8Char(encoded, codepoint);
    }
    return advance;
  }

  /**
   * Returns the UTF-8 character index closest to the caller-provided advance.
   */
  std::int32_t CD3DFont::GetNearestCharacterIndex(
    const scfa::StrArg text,
    const float targetAdvance
  )
  {
    std::int32_t index = 0;
    float cumulativeAdvance = 0.0f;

    char32_t codepoint = 0;
    const char* encoded = scfa::STR_DecodeUtf8Char(text, codepoint);
    while (codepoint != 0) {
      cumulativeAdvance +=
        GetCharAdvance(codepoint); // Changed in our engine implementation (ren_GlyphAdvanceOnly): was GetCharInfo's
      if (cumulativeAdvance > targetAdvance) {
        break;
      }

      ++index;
      encoded = scfa::STR_DecodeUtf8Char(encoded, codepoint);
    }
    return index;
  }

  float CD3DFont::PlaceInInterface(
    const scfa::StrArg text,
    const std::int32_t index
  )
  {
    if (const LetterPlaces* const places = InterfacePlacesOf(*this, text)) {
      return places->PlaceAfter(static_cast<std::size_t>(std::max(index, 0)));
    }
    return GetAdvance(scfa::STR_Utf8SubString(text, 0, index).c_str(), 0);
  }

  std::int32_t CD3DFont::CharacterInInterface(
    const scfa::StrArg text,
    const float place
  )
  {
    if (const LetterPlaces* const places = InterfacePlacesOf(*this, text)) {
      return static_cast<std::int32_t>(places->CountUntil(place));
    }
    return GetNearestCharacterIndex(text, place);
  }

  void REN_SaveGlyphCache(
    const bool now
  )
  {
    if (ren_GlyphCache) {
      GlyphCache().SaveIfIdle(now);
    }
  }

  /**
   * Materializes the process D3D font-cache map during startup.
   */
  void RegisterD3DFontCacheMapStartup()
  {
    (void)GetFontCache();
  }
} // namespace moho

namespace
{
  struct CD3DFontStartupRegistrations
  {
    CD3DFontStartupRegistrations()
    {
      moho::RegisterD3DFontCacheMapStartup();
    }
  };

  [[maybe_unused]] CD3DFontStartupRegistrations gCD3DFontStartupRegistrations;
} // namespace

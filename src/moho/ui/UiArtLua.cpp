// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation (in-game launcher, WP5): the UI Lua's way to the pictures moho/ui/UiArt.h
// draws. Each call draws once per distinct request, keeps the PNG in memory under /scfa-mem/ and returns that path
// for Bitmap:SetTexture.

#include <algorithm>
#include <iterator>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <cstdio>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

#include "lua/LuaObject.h"
#include "moho/console/CConCommand.h"
#include "moho/lua/CScrLuaBinder.h"
#include "moho/lua/CScrLuaInitForm.h"
#include "moho/misc/WeakPtr.h"
#include "moho/misc/FileWaitHandleSet.h"
#include "moho/render/UiBackdrop.h"
#include "moho/render/font/MsdfTextGpuRenderer.h"
#include "moho/render/textures/BatchTextureStats.h"
#include "moho/ui/UiPrivate.h"
#include "moho/ui/UiShape.h"
#include "moho/ui/UiShownList.h"
#include "moho/ui/UiTransition.h"
#include "moho/ui/UiArt.h"
#include "moho/ui/UiDrawings.h"
#include "moho/ui/UiVecLuaPictures.h"
#include "moho/ui/UiPlacement.h"
#include "moho/ui/UiVecRaster.h"
#include "moho/ui/UiVecSvg.h"
#include "scfa/core/utils/Logging.h"
#include "scfa/gal/RenderProfiler.h"
#include "scfa/gal/backends/common/ImageCodec.h"
#include "platform/NanSign.h"

extern "C" const LuaPlus::TObject* luaH_getnum(Table* t, int key);

namespace
{
  using namespace moho::uiart;

  /**
   * FNV-1a over the request, as the picture's name: the same request finds the same picture.
   */
  std::string NameFor(
    const std::string_view kind,
    const std::string_view request
  )
  {
    std::uint64_t hash = 1469598103934665603ULL;
    for (const char c : request) {
      hash = (hash ^ static_cast<unsigned char>(c)) * 1099511628211ULL;
    }
    char text[24];
    std::snprintf(text, sizeof(text), "%016llx", static_cast<unsigned long long>(hash));
    return std::string(kMemoryPrefix) + std::string(kind) + "/" + text + ".png";
  }

  const char* StringArg(
    lua_State* const L,
    const int index
  )
  {
    return lua_isstring(L, index) ? lua_tostring(L, index) : nullptr;
  }

  double NumberArg(
    lua_State* const L,
    const int index,
    const double fallback
  )
  {
    return lua_isnumber(L, index) ? static_cast<double>(lua_tonumber(L, index)) : fallback;
  }

  Rgba ColorArg(
    lua_State* const L,
    const int index,
    const Rgba fallback
  )
  {
    Rgba color = fallback;
    if (const char* const text = StringArg(L, index)) {
      (void)ParseColor(text, color);
    }
    return color;
  }

  int PushPicture(
    lua_State* const L,
    const std::string& path,
    const auto& draw
  )
  {
    if (FindImage(path) == nullptr) {
      const std::int64_t start = scfa::gal::RenderProfiler::NowTicks();
      const auto image = draw();
      moho::batch_texture_stats::OnPicture(scfa::gal::RenderProfiler::NowTicks() - start, false);
      if (!image) {
        lua_pushnil(L);
        lua_pushstring(L, image.error().c_str());
        return 2;
      }
      RegisterImage(path, EncodePng(*image));
      RegisterPixels(path, *image);
    }
    lua_pushstring(L, path.c_str());
    return 1;
  }

  /**
   * The size on the screen of a picture that Lua asks for in units of the interface.
   */
  int OnScreen(
    const int units
  )
  {
    return std::clamp(
      static_cast<int>(std::lround(static_cast<float>(units) * moho::UI_WindowPixelsPerUnit())), 1, 4096
    );
  }

  /**
   * As PushPicture, for a picture drawn at its size on the screen, which Lua still finds `width` by `height` units with
   * the texture's border.
   */
  int PushSizedPicture(
    lua_State* const L,
    const std::string_view kind,
    std::string request,
    const int width,
    const int height,
    const auto& draw
  )
  {
    const float pixels = moho::UI_WindowPixelsPerUnit();
    if (pixels != 1.0f) {
      request += "@" + std::to_string(pixels);
    }
    return PushPicture(L, NameFor(kind, request), [&]() -> std::expected<Image, std::string> {
      std::expected<Image, std::string> image = draw(pixels);
      if (image && pixels != 1.0f) {
        image->logicalWidth = std::max(width - 2, 1);
        image->logicalHeight = std::max(height - 2, 1);
      }
      return image;
    });
  }

  /**
   * string|nil, why = ScfaUi_Icon(svgElements, sizePixels, color[, strokeWidth=2[, viewBox=24]])
   */
  int IconBody(
    lua_State* const L
  )
  {
    const char* const svg = StringArg(L, 1);
    const int size = static_cast<int>(NumberArg(L, 2, 0));
    const char* const colorText = StringArg(L, 3);
    const double stroke = NumberArg(L, 4, 2.0);
    const double viewBox = NumberArg(L, 5, 24.0);
    if (svg == nullptr || size <= 0) {
      lua_pushnil(L);
      lua_pushstring(L, "ScfaUi_Icon(svgElements, sizePixels, color[, strokeWidth[, viewBox]])");
      return 2;
    }
    const Rgba color = ColorArg(L, 3, Rgba{});
    char spec[96];
    std::snprintf(spec, sizeof(spec), "|%d|%s|%g|%g", size, colorText != nullptr ? colorText : "", stroke, viewBox);
    return PushSizedPicture(L, "icon", std::string(svg) + spec, size, size, [&](float) {
      return DrawIcon(svg, OnScreen(size), color, static_cast<float>(stroke), static_cast<float>(viewBox));
    });
  }

  /**
   * string = ScfaUi_Corner(corner 0-3, radiusPixels, fill[, border[, borderWidth=0]])
   */
  int CornerBody(
    lua_State* const L
  )
  {
    const int corner = static_cast<int>(NumberArg(L, 1, 0)) & 3;
    const int radius = std::max(1, static_cast<int>(NumberArg(L, 2, 1)));
    const Rgba fill = ColorArg(L, 3, Rgba{0, 0, 0, 0});
    const Rgba border = ColorArg(L, 4, Rgba{0, 0, 0, 0});
    const double width = NumberArg(L, 5, 0.0);
    char spec[128];
    std::snprintf(
      spec,
      sizeof(spec),
      "%d|%d|%02x%02x%02x%02x|%02x%02x%02x%02x|%g",
      corner,
      radius,
      fill.a,
      fill.r,
      fill.g,
      fill.b,
      border.a,
      border.r,
      border.g,
      border.b,
      width
    );
    return PushSizedPicture(L, "corner", spec, radius, radius, [&](const float pixels) {
      return std::expected<Image, std::string>(
        DrawCorner(corner, OnScreen(radius), fill, border, static_cast<float>(width) * pixels)
      );
    });
  }

  /**
   * string = ScfaUi_Box(widthPixels, heightPixels, radiusPixels, fill[, border[, borderWidth=0]])
   */
  int BoxBody(
    lua_State* const L
  )
  {
    const int width = std::clamp(static_cast<int>(NumberArg(L, 1, 1)), 1, 4096);
    const int height = std::clamp(static_cast<int>(NumberArg(L, 2, 1)), 1, 4096);
    const double radius = NumberArg(L, 3, 0.0);
    const Rgba fill = ColorArg(L, 4, Rgba{0, 0, 0, 0});
    const Rgba border = ColorArg(L, 5, Rgba{0, 0, 0, 0});
    const double borderWidth = NumberArg(L, 6, 0.0);
    char spec[160];
    std::snprintf(
      spec,
      sizeof(spec),
      "%d|%d|%g|%02x%02x%02x%02x|%02x%02x%02x%02x|%g",
      width,
      height,
      radius,
      fill.a,
      fill.r,
      fill.g,
      fill.b,
      border.a,
      border.r,
      border.g,
      border.b,
      borderWidth
    );
    return PushSizedPicture(L, "box", spec, width, height, [&](const float pixels) {
      return std::expected<Image, std::string>(DrawRoundedRect(
        OnScreen(width),
        OnScreen(height),
        static_cast<float>(radius) * pixels,
        fill,
        border,
        static_cast<float>(borderWidth) * pixels
      ));
    });
  }

  /**
   * The string or number under `key` of the table at the stack's top, pushed nowhere.
   */
  std::string FieldText(
    lua_State* const L,
    const char* const key
  )
  {
    lua_pushstring(L, key);
    lua_rawget(L, -2);
    std::string text = lua_isstring(L, -1) ? lua_tostring(L, -1) : "";
    lua_pop(L, 1);
    return text;
  }

  double FieldNumber(
    lua_State* const L,
    const char* const key,
    const double fallback
  )
  {
    lua_pushstring(L, key);
    lua_rawget(L, -2);
    const double value = lua_isnumber(L, -1) ? static_cast<double>(lua_tonumber(L, -1)) : fallback;
    lua_pop(L, 1);
    return value;
  }

  /**
   * The text of a file in the mounted folders and archives (/scfa/...), or nothing when there is no such file.
   */
  std::optional<std::string> ReadMountedText(
    const std::string& path
  )
  {
    moho::FILE_EnsureWaitHandleSet();
    moho::FWaitHandleSet* const waitHandleSet = moho::FILE_GetWaitHandleSet();
    if (waitHandleSet == nullptr || waitHandleSet->mHandle == nullptr) {
      return std::nullopt;
    }
    fa::string mountedPath{};
    moho::SDiskFileInfo info{};
    (void)waitHandleSet->mHandle->FindFile(&mountedPath, path.c_str(), &info);
    if (mountedPath.empty()) {
      return std::nullopt;
    }
    const scfa::MemBuffer<char> bytes = moho::DISK_ReadFile(mountedPath.c_str());
    if (bytes.mBegin == nullptr) {
      return std::nullopt;
    }
    return std::string(bytes.mBegin, bytes.mEnd);
  }

  /**
   * A game texture (a mounted path) as a PNG data URL, decoded once; empty when it can't be read. `path#64` is scaled
   * to 64 x 64 pixels first, as the drawing itself would only pick texels out of a larger one.
   */
  std::string TextureDataUrl(
    const std::string& path
  )
  {
    static std::mutex lock;
    static std::map<std::string, std::string> urls;
    {
      const std::lock_guard guard(lock);
      if (const auto found = urls.find(path); found != urls.end()) {
        return found->second;
      }
    }
    std::string url;
    const std::size_t mark = path.find('#');
    if (const std::optional<std::string> bytes = ReadMountedText(path.substr(0, mark))) {
      scfa::gal::imaging::DecodeOptions options{};
      options.format = DXGI_FORMAT_R8G8B8A8_UNORM;
      options.mipLevels = 1;
      options.filter = scfa::gal::imaging::ResizeFilter::None;
      if (mark != std::string::npos) {
        options.width = options.height = std::clamp(std::atoi(path.c_str() + mark + 1), 1, 4096);
        options.filter = scfa::gal::imaging::ResizeFilter::Default;
      }
      scfa::gal::imaging::Image decoded;
      scfa::gal::imaging::ImageCodec* const codec = scfa::gal::imaging::ImageCodec::Instance();
      if (
        codec != nullptr && SUCCEEDED(codec->Decode(bytes->data(), bytes->size(), options, decoded)) &&
        !decoded.subresources.empty() && decoded.format == DXGI_FORMAT_R8G8B8A8_UNORM
      ) {
        const auto& level = decoded.subresources.front();
        Image image;
        image.width = static_cast<int>(level.width);
        image.height = static_cast<int>(level.height);
        image.rgba.resize(static_cast<std::size_t>(image.width) * image.height * 4);
        for (int y = 0; y < image.height; ++y) {
          std::copy_n(
            decoded.bytes.data() + level.offset + static_cast<std::size_t>(y) * level.rowPitch,
            static_cast<std::size_t>(image.width) * 4,
            image.rgba.data() + static_cast<std::size_t>(y) * image.width * 4
          );
        }
        url = PngDataUrl(image);
      }
    }
    const std::lock_guard guard(lock);
    urls[path] = url;
    return url;
  }

  /**
   * `document` with each href that names a mounted file (href="/textures/...") swapped for the picture's data URL, so
   * an SVG layer can mask and colour the game's own textures (a faction's sign in a player's colour).
   */
  std::string LinkTextures(
    std::string document
  )
  {
    static constexpr std::string_view kHref = "href=\"/";
    for (std::size_t at = document.find(kHref); at != std::string::npos; at = document.find(kHref, at)) {
      const std::size_t begin = at + kHref.size() - 1;
      const std::size_t end = document.find('"', begin);
      if (end == std::string::npos) {
        break;
      }
      const std::string url = TextureDataUrl(document.substr(begin, end - begin));
      if (url.empty()) {
        at = end;
        continue;
      }
      document.replace(begin, end - begin, url);
      at = begin + url.size();
    }
    return document;
  }

  /**
   * Added in our engine implementation: `layers` as one vector picture in the texture's pixels, its view box the
   * part inside the texture's 1-pixel border; nothing when a layer isn't SVG the vector format holds.
   */
  std::optional<moho::UiVecCompiled> CompileLayers(
    const int width,
    const int height,
    const std::vector<SvgLayer>& layers
  )
  {
    if (width < 4 || height < 4) {
      return std::nullopt;
    }
    moho::UiVecCompiled out;
    out.viewBox[0] = 1.0;
    out.viewBox[1] = 1.0;
    out.viewBox[2] = width - 2.0;
    out.viewBox[3] = height - 2.0;
    std::uint32_t groups = 0u;
    std::uint32_t clips = 0u;
    for (const SvgLayer& layer : layers) {
      // each document stretched over the picture inside its inset, as DrawSvgLayers draws it
      const int inset = std::clamp(layer.inset, 0, std::max(0, std::min(width, height) / 2 - 1));
      const double target[4] = {
        static_cast<double>(inset),
        static_cast<double>(inset),
        static_cast<double>(width - 2 * inset),
        static_cast<double>(height - 2 * inset),
      };
      auto compiled = moho::UiVecCompileSvg(layer.document, "ScfaUi_Svg", moho::kUiVecTolerance, target);
      if (!compiled) {
        return std::nullopt;
      }
      std::uint32_t lastGroup = 0u;
      std::uint32_t lastClip = 0u;
      for (const moho::UiVecCompiledLayer& item : compiled->layers) {
        lastGroup = std::max(lastGroup, item.group & 0xffffu);
        lastClip = std::max(lastClip, item.group >> 16);
      }
      // the layer's opacity applies once to all it draws: one more opacity group, or into the groups it has
      const double opacity = std::clamp(static_cast<double>(layer.opacity), 0.0, 1.0);
      const std::uint32_t own = opacity < 1.0 ? groups + lastGroup + 1u : 0u;
      if (own > 0xffffu || groups + lastGroup > 0xffffu || clips + lastClip > 0xffffu) {
        return std::nullopt;
      }
      const double blur = std::max(0.0, static_cast<double>(layer.blur));
      const auto paintBase = static_cast<std::uint32_t>(out.paints.size());
      for (moho::UiVecCompiledLayer& item : compiled->layers) {
        std::uint32_t group = item.group & 0xffffu;
        std::uint32_t clip = item.group >> 16;
        group = group != 0u ? group + groups : 0u;
        clip = clip != 0u ? clip + clips : 0u;
        if (opacity < 1.0) {
          if (group != 0u) {
            item.groupOpacity *= opacity;
          } else {
            group = own;
            item.groupOpacity = opacity;
          }
        }
        item.group = group | (clip << 16);
        item.paint += paintBase;
        const bool clipOutline =
          item.kind == moho::UiVecLayerKind::ClipNonZero || item.kind == moho::UiVecLayerKind::ClipEvenOdd;
        if (blur > 0.0 && !clipOutline) {
          // the layer's blur adds to its shapes' own (Gaussians add as variances)
          item.blur = std::sqrt(item.blur * item.blur + blur * blur);
          item.bounds[0] -= 3.0 * blur;
          item.bounds[1] -= 3.0 * blur;
          item.bounds[2] += 3.0 * blur;
          item.bounds[3] += 3.0 * blur;
        }
        out.layers.push_back(std::move(item));
      }
      for (moho::UiVecCompiledPaint& paint : compiled->paints) {
        out.paints.push_back(std::move(paint));
      }
      groups += lastGroup + (own != 0u ? 1u : 0u);
      clips += lastClip;
    }
    return out;
  }

  /**
   * Added in our engine implementation: `picture` alone in a pack, for the CPU rasterizer; null when it won't pack.
   */
  std::shared_ptr<const moho::UiVecPack> OnePicturePack(
    const moho::UiVecCompiled& picture
  )
  {
    const std::pair<std::string_view, const moho::UiVecCompiled*> one[1] = {{"p", &picture}};
    auto bytes = moho::UiVecBuildPack(std::span<const std::pair<std::string_view, const moho::UiVecCompiled*>>(one));
    if (!bytes) {
      return nullptr;
    }
    auto pack = std::make_shared<moho::UiVecPack>();
    std::string why;
    return pack->Load(std::move(*bytes), why) && pack->Pictures().size() == 1u ? pack : nullptr;
  }

  /**
   * A layer of ScfaUi_Svg that is a mounted file.
   */
  struct SvgFile
  {
    std::size_t layer = 0;
    std::string path;
    std::string faction; ///< "" for a file that names no colour

    [[nodiscard]] std::expected<std::string, std::string> Read() const
    {
      std::optional<std::string> text = ReadMountedText(path);
      if (!text) {
        return std::unexpected("no such SVG file: " + path);
      }
      return faction.empty() ? std::expected<std::string, std::string>(std::move(*text))
                             : moho::UiDrawingInColors(*text, faction);
    }
  };

  /**
   * nil = ScfaUi_SetIcons({ name = svgElements, ... }): the launcher's icons, which Bitmap:SetPicture then draws by
   * the name icon_<name>.
   */
  int SetIconsBody(
    lua_State* const L
  )
  {
    std::vector<std::pair<std::string, std::string>> icons;
    if (lua_istable(L, 1)) {
      lua_pushnil(L);
      while (lua_next(L, 1) != 0) {
        if (lua_type(L, -2) == LUA_TSTRING && lua_type(L, -1) == LUA_TSTRING) {
          icons.emplace_back(lua_tostring(L, -2), lua_tostring(L, -1));
        }
        lua_pop(L, 1);
      }
    }
    std::ranges::sort(icons);
    moho::UI_SetPackIcons(icons);
    return 0;
  }

  /**
   * string|nil, why = ScfaUi_Svg(widthPixels, heightPixels, layers[, layoutWidth, layoutHeight]): each layer an SVG
   * document, or a table { svg = document, blur = pixels, opacity = 0..1 }, the first at the bottom.
   */
  int SvgBody(
    lua_State* const L
  )
  {
    const int width = static_cast<int>(NumberArg(L, 1, 0));
    const int height = static_cast<int>(NumberArg(L, 2, 0));
    int layoutWidth = static_cast<int>(NumberArg(L, 4, 0));
    int layoutHeight = static_cast<int>(NumberArg(L, 5, 0));
    if (
      width <= 0 || height <= 0 || !lua_istable(L, 3) || layoutWidth < 0 || layoutHeight < 0 ||
      (layoutWidth > 0) != (layoutHeight > 0)
    ) {
      lua_pushnil(L);
      lua_pushstring(L, "ScfaUi_Svg(widthPixels, heightPixels, layers[, layoutWidth, layoutHeight])");
      return 2;
    }
    std::vector<SvgLayer> layers;
    std::vector<SvgFile> files;
    std::string request = std::to_string(width) + "x" + std::to_string(height);
    if (layoutWidth > 0) {
      request += "@" + std::to_string(layoutWidth) + "x" + std::to_string(layoutHeight);
    }
    for (int i = 1;; ++i) {
      lua_rawgeti(L, 3, i);
      if (lua_isnil(L, -1)) {
        lua_pop(L, 1);
        break;
      }
      SvgLayer layer;
      if (lua_isstring(L, -1)) {
        layer.document = lua_tostring(L, -1);
      } else if (lua_istable(L, -1)) {
        layer.document = FieldText(L, "svg");
        layer.blur = static_cast<float>(FieldNumber(L, "blur", 0.0));
        layer.opacity = static_cast<float>(FieldNumber(L, "opacity", 1.0));
        layer.inset = static_cast<int>(FieldNumber(L, "inset", 0.0));
        // a document in a mounted file (/scfa/...): its path stands in the request, the text is read once drawn
        if (const std::string file = FieldText(L, "file"); !file.empty()) {
          layer.document.clear();
          const std::string faction = FieldText(L, "faction"); // whose colours the drawing's names stand for
          request += "|file:" + file + "|" + faction;
          files.push_back({layers.size(), file, faction});
        }
      }
      lua_pop(L, 1);
      char spec[64];
      std::snprintf(spec, sizeof(spec), "|%g|%g|%d|", layer.blur, layer.opacity, layer.inset);
      request += spec;
      request += layer.document;
      layers.push_back(std::move(layer));
    }
    // Where the texels are read, they are as many as the picture covers on the screen.
    const float pixels = moho::UI_WindowPixelsPerUnit();
    if (pixels != 1.0f) {
      request += "@" + std::to_string(pixels);
      if (layoutWidth == 0) { // inside the texture's border, as without a layout size
        layoutWidth = std::max(width - 2, 1);
        layoutHeight = std::max(height - 2, 1);
      }
    }
    const int texelsWide = TexelsOnScreen(width, pixels);
    const int texelsHigh = TexelsOnScreen(height, pixels);
    const std::string path = NameFor("svg", request);
    std::shared_ptr<const moho::UiVecPack> raster; // the picture compiled, when it is
    // Added in our engine implementation: one design file filling the picture (inset 1, the texture's border) is
    // also in the vector pack under its archive path, which bitmaps draw on the GPU (ren_UiSvgPictures).
    if (
      layers.size() == 1u && files.size() == 1u && layers[0].blur == 0.0f && layers[0].opacity == 1.0f &&
      layers[0].inset == 1
    ) {
      std::string name = files[0].path;
      std::transform(name.begin(), name.end(), name.begin(), [](const unsigned char c) {
        return c == '\\' ? '/' : static_cast<char>(std::tolower(c));
      });
      constexpr std::string_view kDrawings = "/scfa/svg/";
      if (name.starts_with(kDrawings) && !files[0].faction.empty()) {
        const std::string drawing = "svg/" + files[0].faction + "/" + name.substr(kDrawings.size());
        moho::UI_AddFactionDrawings(files[0].faction);
        if (moho::UI_DrawingFailed(drawing)) { // the log says why; the control keeps the game's picture
          lua_pushnil(L);
          lua_pushstring(L, (drawing + " cannot be drawn").c_str());
          return 2;
        }
        RegisterVecSource(path, drawing);
      }
    } else if (moho::ren_UiSvgPictures && FindVecSource(path).empty()) {
      // Added in our engine implementation: any other picture of SVG the vector format holds is compiled for the GPU
      // too, which draws it in place of the texture (a Lua-made picture, named by its serial)
      std::vector<SvgLayer> documents = layers;
      bool read = true;
      for (const SvgFile& file : files) {
        std::expected<std::string, std::string> text = file.Read();
        if (!text) {
          read = false;
          break;
        }
        documents[file.layer].document = std::move(*text);
      }
      if (std::optional<moho::UiVecCompiled> picture = read ? CompileLayers(width, height, documents) : std::nullopt) {
        raster = OnePicturePack(*picture);
        if (const std::uint32_t serial = moho::UI_AddLuaVecPicture(path, std::move(*picture)); serial != 0u) {
          RegisterVecSource(path, "#" + std::to_string(serial));
        }
      }
    }
    // Added in our engine implementation: a picture the GPU draws from its vector form is drawn on the CPU only once
    // its texels are read (a tinted or tiled bitmap, the GPU route off); its files are read and linked now.
    if (moho::ren_UiSvgPictures && !FindVecSource(path).empty()) {
      if (FindImage(path) == nullptr && FindDeferred(path) == nullptr) {
        for (const SvgFile& file : files) {
          std::expected<std::string, std::string> text = file.Read();
          if (!text) {
            lua_pushnil(L);
            lua_pushstring(L, text.error().c_str());
            return 2;
          }
          layers[file.layer].document = std::move(*text);
        }
        auto picture = std::make_shared<DeferredPicture>();
        picture->width = texelsWide;
        picture->height = texelsHigh;
        picture->logicalWidth = layoutWidth;
        picture->logicalHeight = layoutHeight;
        if (!raster) {
          if (std::optional<moho::UiVecCompiled> compiled = CompileLayers(width, height, layers)) {
            raster = OnePicturePack(*compiled);
          }
        }
        if (raster) {
          // drawn as the GPU draws it, from the same layers (UiVecRaster.h)
          picture->bytes = raster->Bytes().size();
          picture->draw =
            [raster, texelsWide, texelsHigh, layoutWidth, layoutHeight, pixels]() -> std::expected<Image, std::string> {
            Image image;
            image.width = texelsWide;
            image.height = texelsHigh;
            image.logicalWidth = layoutWidth;
            image.logicalHeight = layoutHeight;
            image.rgba.resize(static_cast<std::size_t>(texelsWide) * texelsHigh * 4u);
            const float unit = 1.0f / pixels;
            const float corner = 1.0f - unit; // the border stays one texel wide
            moho::UiVecRasterize(
              *raster, raster->Pictures()[0], texelsWide, texelsHigh, corner, corner, unit, image.rgba
            );
            return image;
          };
          RegisterDeferred(path, std::move(picture));
          moho::batch_texture_stats::OnPicture(-1, false);
          lua_pushstring(L, path.c_str());
          return 1;
        }
        for (SvgLayer& layer : layers) {
          layer.document = LinkTextures(std::move(layer.document));
          picture->bytes += layer.document.size();
        }
        picture->draw = [width, height, layoutWidth, layoutHeight, pixels, layers = std::move(layers)] {
          auto image = DrawSvgLayers(width, height, layers, pixels);
          if (image) {
            image->logicalWidth = layoutWidth;
            image->logicalHeight = layoutHeight;
          }
          return image;
        };
        RegisterDeferred(path, std::move(picture));
        moho::batch_texture_stats::OnPicture(-1, false);
      }
      lua_pushstring(L, path.c_str());
      return 1;
    }
    return PushPicture(L, path, [&]() -> std::expected<Image, std::string> {
      for (const SvgFile& file : files) {
        std::expected<std::string, std::string> text = file.Read();
        if (!text) {
          return std::unexpected(text.error());
        }
        layers[file.layer].document = std::move(*text);
      }
      for (SvgLayer& layer : layers) {
        layer.document = LinkTextures(std::move(layer.document));
      }
      auto image = DrawSvgLayers(width, height, layers, pixels);
      if (image) {
        image->logicalWidth = layoutWidth;
        image->logicalHeight = layoutHeight;
      }
      return image;
    });
  }

  /**
   * Added in our engine implementation: the glass as Lua told it last, at rest, with the control each piece belongs
   * to; UI_MoveBackdropAreas gives it the transitions of that control.
   */
  struct RestingGlass
  {
    moho::UiBackdropArea area;
    moho::WeakPtr<moho::CMauiControl> control;
    bool owned = false;
  };
  [[clang::no_destroy]] std::vector<RestingGlass> gRestingGlass;
  bool gGlassMoved = false; // the renderer has it somewhere else than at rest

  /**
   * Tells the renderer where the glass is now, with the transitions that run.
   */
  void SendGlass()
  {
    const bool moving = moho::UI_TransitionsRunning();
    const float pixels = moho::UI_PixelsPerUnit(); // Lua tells it in units of the interface
    const auto onScreen = [pixels](const moho::UiBackdropArea& area) {
      return moho::UI_MovedBackdropArea(area, pixels, pixels, 0.0f, 0.0f);
    };
    std::vector<moho::UiBackdropArea> areas;
    areas.reserve(gRestingGlass.size());
    for (const RestingGlass& glass : gRestingGlass) {
      const moho::CMauiControl* const control = glass.control.GetObjectPtr();
      if (glass.owned && (control == nullptr || !moho::UI_ShowsOrLeaves(control))) {
        continue;
      }
      if (!moving || control == nullptr) {
        areas.push_back(onScreen(glass.area));
        continue;
      }
      // the blur can't be translucent: it comes and goes when its panel is half there
      const moho::UiDrawEffect effect = moho::UI_TransitionEffect(control);
      if (effect.mAlpha >= 0.5f) {
        areas.push_back(
          onScreen(moho::UI_MovedBackdropArea(glass.area, effect.mScaleX, effect.mScaleY, effect.mX, effect.mY))
        );
      }
    }
    gGlassMoved = moving;
    moho::UI_SetBackdropAreas(std::move(areas));
  }

  /**
   * world = ScfaUi_Backdrop(areas[, controls]): the glass panels whose world is blurred, each { left, top, right,
   * bottom, cutTopLeft, cutTopRight, cutBottomRight, cutBottomLeft, gentle } in units at rest, `gentle` 1 for
   * a weaker blur of all the glass; nil or an empty table for none. `controls` has the control of each, whose
   * transitions the blur follows.
   */
  int BackdropBody(
    lua_State* const L
  )
  {
    std::vector<RestingGlass> resting;
    const bool controls = lua_istable(L, 2);
    LuaPlus::LuaState* const state = moho::SCR_ResolveBindingState(L);
    if (lua_istable(L, 1)) {
      for (int i = 1;; ++i) {
        lua_rawgeti(L, 1, i);
        if (!lua_istable(L, -1)) {
          lua_pop(L, 1);
          break;
        }
        float values[9] = {};
        for (int k = 0; k < 9; ++k) {
          lua_rawgeti(L, -1, k + 1);
          values[k] = lua_isnumber(L, -1) ? static_cast<float>(lua_tonumber(L, -1)) : 0.0f;
          lua_pop(L, 1);
        }
        lua_pop(L, 1);
        RestingGlass& glass = resting.emplace_back();
        moho::UiBackdropArea& area = glass.area;
        area.left = values[0];
        area.top = values[1];
        area.right = values[2];
        area.bottom = values[3];
        for (int k = 0; k < 4; ++k) {
          area.cut[k] = values[4 + k];
        }
        area.gentle = values[8] != 0.0f;
        if (controls) {
          lua_rawgeti(L, 2, i);
          if (lua_istable(L, -1)) {
            LuaPlus::LuaObject object(LuaPlus::LuaStackObject(state, lua_gettop(L)));
            if (moho::CScriptObject** const slot = moho::SCR_ScriptObjectSlot(object); slot && *slot) {
              glass.control.ResetFromObject(moho::SCR_FromLua_CMauiControl(object, state));
              glass.owned = true;
            }
          }
          lua_pop(L, 1);
        }
      }
    }
    gRestingGlass = std::move(resting);
    SendGlass();
    // Added in our engine implementation: whether the last frame drew a world behind the interface; without one the
    // caller can stop reporting its glass until a world comes back.
    lua_pushboolean(L, moho::UI_WorldDrawn() ? 1 : 0);
    return 1;
  }

  /**
   * One layout value as Lua's `control.Left()` reads it: the number the lazy var holds, else the lazy var called,
   * which works it out and keeps it as Lua does. False when that fails; nothing is stored then.
   */
  bool ReadLayoutValue(
    LuaPlus::LuaState* const state,
    const moho::CScriptLazyVar_float& value,
    lua_Number& out
  )
  {
    const LuaPlus::LuaObject& object = value;
    if (object.m_state == nullptr) {
      return false;
    }
    if (object.m_object.tt == LUA_TTABLE) {
      const LuaPlus::TObject* const slot = luaH_getnum(static_cast<Table*>(object.m_object.value.p), 1);
      if (slot->tt == LUA_TNUMBER) {
        out = platform::NanFromPc(slot->value.n);
        return true;
      }
    }
    lua_State* const L = state->m_state;
    const int top = lua_gettop(L);
    object.PushStack(state);
    const bool ok = LuaCallProtected(L, 0, 1) == 0 && lua_isnumber(L, -1);
    if (ok) {
      out = lua_tonumber(L, -1);
    }
    lua_settop(L, top);
    return ok;
  }

  /**
   * Added in our engine implementation: the control each entry of a list (by the list's table) was found to be last
   * call, so a list read every frame skips the `_c_object` lookup and type checks for an entry still on the same table.
   */
  bool ui_EdgesMemo = true;
  moho::TConVar<bool> gTConVar_ui_EdgesMemo(
    "ui_EdgesMemo",
    "Interface: 1 remembers which control each entry of a list ScfaUi_Edges reads was (the default); 0 looks each one "
    "up again every call and checks each entry's owner field. Same results.",
    &ui_EdgesMemo
  );

  /**
   * Added in our engine implementation (ui_EdgesKeep): 1 keeps the values a list's call last wrote to `out` and
   * writes only those that differ, instead of reading every one back from `out`.
   */
  bool ui_EdgesKeep = true;
  moho::TConVar<bool> gTConVar_ui_EdgesKeep(
    "ui_EdgesKeep",
    "Interface: 1 (the default, with ui_EdgesMemo) keeps the values ScfaUi_Edges last wrote for a list and compares "
    "with those, writing only what differs; 0 reads every value back from the caller's table. Same results.",
    &ui_EdgesKeep
  );

  /**
   * ui_EdgesCopy hands Lua a control's float layout copy where it read the lazy var's number: the two must be one type
   */
  static_assert(std::is_same_v<lua_Number, float>, "ui_EdgesCopy needs Lua numbers to be floats");

  /**
   * Added in our engine implementation (ui_EdgesCopy): 1 reads a control's edges and depth from its own copy of its
   * layout while that copy is current, instead of from the five lazy vars' tables.
   */
  bool ui_EdgesCopy = true;
  moho::TConVar<bool> gTConVar_ui_EdgesCopy(
    "ui_EdgesCopy",
    "Interface: 1 (the default, with ui_LayoutCache) has ScfaUi_Edges read a control's edges and depth from the "
    "control's own copy of its layout while Lua has changed none of them; 0 reads each from its lazy var. Same "
    "results.",
    &ui_EdgesCopy
  );

  /**
   * Added in our engine implementation: the check for ui_EdgesKeep
   */
  bool ui_EdgesKeepVerify = false;
  int gEdgesKeepWarnings = 0;
  moho::TConVar<bool> gTConVar_ui_EdgesKeepVerify(
    "ui_EdgesKeepVerify",
    "Interface check: 1 reads back from the caller's table every value ui_EdgesKeep skips and warns (and counts "
    "ui.edges.missed) when one differs, then writes it, and compares each layout value ui_EdgesCopy takes from a "
    "control's copy with its lazy var; 0 (default) doesn't.",
    &ui_EdgesKeepVerify
  );

  struct EdgesMemo
  {
    std::vector<const void*> items;
    std::vector<moho::WeakPtr<moho::CMauiControl>> controls;
    std::uint64_t used = 0;
    /**
     * ui_EdgesKeep: the `out` table last written, the call that wrote it and, per shown entry, its item table and six
     * numbers as written there
     */
    const void* out = nullptr;
    std::uint64_t stamp = 0;
    std::vector<const void*> keptItems;
    std::vector<lua_Number> keptValues;
  };
  [[clang::no_destroy]] std::unordered_map<const void*, EdgesMemo> gEdgesMemos;
  std::uint64_t gEdgesCalls = 0;
  /**
   * every call's number by the `out` table it wrote, whatever the switches: a list's kept values hold only while no
   * other call (another list on the same table, or one with the switches off) wrote that table since
   */
  [[clang::no_destroy]] std::unordered_map<const void*, std::uint64_t> gEdgesOutStamps;
  std::uint64_t gEdgesStamp = 0;

  /**
   * changed, shown, gone = ScfaUi_Edges(controls, out[, ownerKey, owner]): for each control of the list that shows
   * (alpha over 0.01, no hidden control above it) and whose layout reads, seven entries in `out` from the start:
   * control, left, top, right, bottom, depth, alpha. `changed` says whether any differ from what `out` held; `gone`
   * counts controls destroyed or (with ownerKey, under ui_EdgesMemo 0) whose field ownerKey is no longer `owner`; with
   * the memo on, the caller marks a list whose controls left it. Added in our engine implementation.
   */
  int EdgesBody(
    lua_State* const L
  )
  {
    if (!lua_istable(L, 1) || !lua_istable(L, 2)) {
      luaL_error(L, "ScfaUi_Edges(controls, out[, ownerKey, owner]) takes two tables");
    }
    const bool owned = !ui_EdgesMemo && lua_gettop(L) >= 4 && lua_isstring(L, 3);
    LuaPlus::LuaState* const state = moho::SCR_ResolveBindingState(L);
    const int count = lua_getn(L, 1);
    int shown = 0;
    int gone = 0;
    bool changed = false;
    bool unwatched = false; // a layout whose changes aren't reported: quiet frames would miss them
    // writes out[at] and notes whether it held something else
    const auto Put = [&](const int at, const auto push) {
      lua_rawgeti(L, 2, at);
      push();
      if (!lua_rawequal(L, -1, -2)) {
        changed = true;
        lua_rawseti(L, 2, at);
        lua_pop(L, 1);
      } else {
        lua_pop(L, 2);
      }
    };
    EdgesMemo* memo = nullptr;
    if (ui_EdgesMemo) {
      ++gEdgesCalls;
      if ((gEdgesCalls & 1023u) == 0) {
        std::erase_if(gEdgesMemos, [](const auto& entry) {
          return entry.second.used + 1024u < gEdgesCalls;
        });
      }
      memo = &gEdgesMemos[lua_topointer(L, 1)];
      memo->used = gEdgesCalls;
      if (memo->items.size() != static_cast<std::size_t>(count)) {
        memo->items.assign(static_cast<std::size_t>(count), nullptr);
        memo->controls.assign(static_cast<std::size_t>(count), moho::WeakPtr<moho::CMauiControl>{});
      }
    }
    // ui_EdgesKeep: what `out` holds is known while it is the table this list's last call wrote and left as written
    // (the caller only clears entries past the shown ones, which the copy drops too)
    EdgesMemo* const kept = memo != nullptr && ui_EdgesKeep ? memo : nullptr;
    const void* const outTable = lua_topointer(L, 2);
    const std::uint64_t stamp = ++gEdgesStamp;
    if ((stamp & 1023u) == 0) {
      std::erase_if(gEdgesOutStamps, [stamp](const auto& entry) {
        return entry.second + 1024u < stamp;
      });
    }
    std::uint64_t& outStamp = gEdgesOutStamps[outTable];
    bool keptValid = kept != nullptr && kept->out == outTable && kept->stamp == outStamp;
    if (keptValid && !kept->keptItems.empty()) {
      // a table made at a freed one's address holds something else
      lua_rawgeti(L, 2, 1);
      keptValid = lua_topointer(L, -1) == kept->keptItems.front();
      lua_pop(L, 1);
    }
    outStamp = stamp;
    for (int i = 1; i <= count; ++i) {
      lua_rawgeti(L, 1, i);
      const int item = lua_gettop(L);
      if (!lua_istable(L, item)) {
        lua_pop(L, 1);
        continue;
      }
      // While the control remembered for this entry lives, its own table can't have been freed, so a table at the
      // same address is that table.
      const void* const itemTable = lua_topointer(L, item);
      moho::CMauiControl* control = nullptr;
      if (memo != nullptr && memo->items[i - 1] == itemTable) {
        control = memo->controls[i - 1].GetObjectPtr();
      }
      if (control == nullptr) {
        LuaPlus::LuaObject object(LuaPlus::LuaStackObject(state, item));
        moho::CScriptObject** const slot = moho::SCR_ScriptObjectSlot(object);
        bool alive = slot != nullptr && *slot != nullptr;
        if (alive && owned) {
          lua_pushvalue(L, 3);
          lua_rawget(L, item);
          alive = lua_rawequal(L, -1, 4) != 0;
          lua_pop(L, 1);
        }
        if (!alive) {
          ++gone;
          lua_pop(L, 1);
          continue;
        }
        control = moho::SCR_FromLua_CMauiControl(object, state);
        if (memo != nullptr) {
          memo->items[i - 1] = itemTable;
          memo->controls[i - 1].ResetFromObject(control);
        }
      }
      // one that leaves the screen (its hide transition runs) shows until it has gone
      const bool hidden = !moho::UI_ShowsOrLeaves(control);
      if (moho::ui_QuietFrames) {
        control->mWatched = true;
        if (!hidden) {
          (void)control->Layout(moho::CMauiControl::kLayoutLeft); // its layout is watched from here on
          unwatched = unwatched || !control->mLayoutValid || control->mLayoutObserverFailed;
        }
      }
      lua_Number edges[5] = {};
      bool laid = false;
      if (!hidden && ui_EdgesCopy && moho::ui_LayoutCache && control->mLayoutValid && !control->mLayoutObserverFailed) {
        // the copy holds what the lazy vars hold until Lua changes one, which clears mLayoutValid
        edges[0] = control->mLayout[moho::CMauiControl::kLayoutLeft];
        edges[1] = control->mLayout[moho::CMauiControl::kLayoutTop];
        edges[2] = control->mLayout[moho::CMauiControl::kLayoutRight];
        edges[3] = control->mLayout[moho::CMauiControl::kLayoutBottom];
        edges[4] = control->mLayout[moho::CMauiControl::kLayoutDepth];
        laid = true;
        if (ui_EdgesKeepVerify) {
          lua_Number read[5] = {};
          const bool readOk = ReadLayoutValue(state, control->mLeftLV, read[0]) &&
            ReadLayoutValue(state, control->mTopLV, read[1]) && ReadLayoutValue(state, control->mRightLV, read[2]) &&
            ReadLayoutValue(state, control->mBottomLV, read[3]) && ReadLayoutValue(state, control->mDepthLV, read[4]);
          if (!readOk || !std::equal(std::begin(read), std::end(read), std::begin(edges))) {
            SCFA_PROFILE_COUNT("ui.edges.missed", 1);
            if (gEdgesKeepWarnings < 20) {
              ++gEdgesKeepWarnings;
              scfa::Warnf("ui_EdgesKeepVerify: a control's layout copy differs from its lazy vars");
            }
          }
        }
      } else {
        laid = !hidden && ReadLayoutValue(state, control->mLeftLV, edges[0]) &&
          ReadLayoutValue(state, control->mTopLV, edges[1]) && ReadLayoutValue(state, control->mRightLV, edges[2]) &&
          ReadLayoutValue(state, control->mBottomLV, edges[3]) && ReadLayoutValue(state, control->mDepthLV, edges[4]);
      }
      const lua_Number alpha = laid ? static_cast<lua_Number>(control->GetAlpha()) : 0;
      if (alpha > static_cast<lua_Number>(0.01)) {
        const int at = shown * 7;
        ++shown;
        if (kept != nullptr) {
          const auto slot = static_cast<std::size_t>(shown - 1);
          const lua_Number values[6] = {edges[0], edges[1], edges[2], edges[3], edges[4], alpha};
          if (kept->keptItems.size() <= slot) {
            kept->keptItems.resize(slot + 1u, nullptr);
            kept->keptValues.resize((slot + 1u) * 6u, 0);
          }
          lua_Number* const old = &kept->keptValues[slot * 6u];
          bool same = keptValid && kept->keptItems[slot] == itemTable && old[0] == values[0] && old[1] == values[1] &&
            old[2] == values[2] && old[3] == values[3] && old[4] == values[4] && old[5] == values[5];
          if (same && ui_EdgesKeepVerify) {
            // the check: the table must hold what the copy says
            lua_rawgeti(L, 2, at + 1);
            same = lua_rawequal(L, -1, item) != 0;
            lua_pop(L, 1);
            for (int k = 0; k < 6 && same; ++k) {
              lua_rawgeti(L, 2, at + 2 + k);
              same = lua_isnumber(L, -1) && lua_tonumber(L, -1) == values[k];
              lua_pop(L, 1);
            }
            if (!same) {
              SCFA_PROFILE_COUNT("ui.edges.missed", 1);
              if (gEdgesKeepWarnings < 20) {
                ++gEdgesKeepWarnings;
                scfa::Warnf("ui_EdgesKeepVerify: entry %d of a list was kept but the table differs", shown);
              }
            }
          }
          if (same) {
            lua_pop(L, 1);
            continue;
          }
          kept->keptItems[slot] = itemTable;
          std::copy(std::begin(values), std::end(values), old);
        }
        Put(at + 1, [&] {
          lua_pushvalue(L, item);
        });
        for (int k = 0; k < 5; ++k) {
          Put(at + 2 + k, [&] {
            lua_pushnumber(L, edges[k]);
          });
        }
        Put(at + 7, [&] {
          lua_pushnumber(L, alpha);
        });
      }
      lua_pop(L, 1);
    }
    if (kept != nullptr) {
      kept->out = outTable;
      kept->stamp = stamp;
      kept->keptItems.resize(static_cast<std::size_t>(shown));
      kept->keptValues.resize(static_cast<std::size_t>(shown) * 6u);
    }
    if (unwatched || !moho::ui_LayoutCache) {
      moho::UI_WatchedChanged();
    }
    if (moho::UI_QuietFrameChecked() && (changed || gone > 0)) {
      SCFA_PROFILE_COUNT("ui.quiet.missed", 1);
      scfa::Warnf("ui_QuietFramesVerify: a panel changed that nothing reported (%d shown, %d gone)", shown, gone);
    }
    lua_pushboolean(L, changed ? 1 : 0);
    lua_pushnumber(L, static_cast<lua_Number>(shown));
    lua_pushnumber(L, static_cast<lua_Number>(gone));
    return 3;
  }

  /**
   * Added in our engine implementation: Bitmap:SetBars bars as one GPU shape list per lane
   */
  bool ui_GraphBars = true;

  moho::TConVar<bool> gTConVar_ui_GraphBars(
    "ui_GraphBars",
    "Interface: 1 draws Bitmap:SetBars bars as one GPU shape list per lane where the renderer draws shapes (the "
    "default); 0 keeps a bitmap per bar. Taken when the bars are next set.",
    &ui_GraphBars
  );

  /**
   * bool ScfaUi_GraphBars(): whether ui_GraphBars is on.
   */
  int GraphBarsBody(
    lua_State* const L
  )
  {
    lua_pushboolean(L, ui_GraphBars ? 1 : 0);
    return 1;
  }

  /**
   * ScfaUi_FrameOnChange(control, most): `control`'s OnFrame is called when a control ScfaUi_Edges read changed or was
   * shown or hidden, at least once in `most` + 1 frames, and in the next frame; 0 calls it every frame again.
   */
  int FrameOnChangeBody(
    lua_State* const L
  )
  {
    if (!lua_istable(L, 1) || !lua_isnumber(L, 2)) {
      luaL_error(L, "ScfaUi_FrameOnChange(control, most) takes a control and a number");
    }
    LuaPlus::LuaState* const state = moho::SCR_ResolveBindingState(L);
    LuaPlus::LuaObject object(LuaPlus::LuaStackObject(state, 1));
    moho::CMauiControl* const control = moho::SCR_FromLua_CMauiControl(object, state);
    moho::UI_FrameOnChange(*control, std::clamp(static_cast<int>(lua_tonumber(L, 2)), 0, 1000));
    return 0;
  }

  /**
   * bool ScfaUi_QuietFrames([wake]): whether ui_QuietFrames leaves calls out now. With `wake` true, something only Lua
   * knows of changed (the skin, the look, the scale): every control that asked is called in the next frame.
   */
  int QuietFramesBody(
    lua_State* const L
  )
  {
    if (lua_toboolean(L, 1) != 0) {
      moho::UI_WatchedChanged();
    }
    lua_pushboolean(L, moho::ui_QuietFrames ? 1 : 0);
    return 1;
  }

  /**
   * bool = ScfaUi_ShapesActive(): Bitmap:SetShapes layers are drawn by the GPU on this renderer.
   */
  int ShapesActiveBody(
    lua_State* const L
  )
  {
    lua_pushboolean(L, moho::MsdfTextGpuRenderer::Get().IsActive() ? 1 : 0);
    return 1;
  }

  /**
   * ScfaUi_ShapeScale([scale]) -> scale: units of the interface per design unit for every Bitmap:SetShapes layer.
   */
  int ShapeScaleBody(
    lua_State* const L
  )
  {
    if (lua_isnumber(L, 1)) {
      moho::UiShapeSetGlobalScale(static_cast<float>(lua_tonumber(L, 1)));
    }
    lua_pushnumber(L, moho::UiShapeGlobalScale());
    return 1;
  }

  template <int (*Body)(lua_State*)>
  int Binding(
    lua_State* const luaContext
  )
  {
    LuaPlus::LuaState* const state = moho::SCR_ResolveBindingState(luaContext);
    return state != nullptr && state->m_state != nullptr ? Body(state->m_state) : 0;
  }

  void RegisterUiArtBindings()
  {
    using moho::CScrLuaBinder;
    static CScrLuaBinder icon(
      moho::SCR_UserLuaInitSet(),
      "ScfaUi_Icon",
      &Binding<&IconBody>,
      nullptr,
      "<global>",
      "string ScfaUi_Icon(svgElements, sizePixels, color, [strokeWidth], [viewBox]) - an icon drawn from SVG elements, "
      "as a texture path."
    );
    static CScrLuaBinder corner(
      moho::SCR_UserLuaInitSet(),
      "ScfaUi_Corner",
      &Binding<&CornerBody>,
      nullptr,
      "<global>",
      "string ScfaUi_Corner(corner, radiusPixels, fill, [border], [borderWidth]) - one rounded corner (0 top left, "
      "clockwise), as a texture path."
    );
    static CScrLuaBinder svg(
      moho::SCR_UserLuaInitSet(),
      "ScfaUi_Svg",
      &Binding<&SvgBody>,
      nullptr,
      "<global>",
      "string ScfaUi_Svg(widthPixels, heightPixels, layers) - SVG documents drawn at that size, each blurred and faded "
      "on its own and laid over each other, as a texture path."
    );
    static CScrLuaBinder icons(
      moho::SCR_UserLuaInitSet(),
      "ScfaUi_SetIcons",
      &Binding<&SetIconsBody>,
      nullptr,
      "<global>",
      "ScfaUi_SetIcons(icons) - the launcher's icons, SVG elements by name, for Bitmap:SetPicture('icon_<name>')."
    );
    static CScrLuaBinder box(
      moho::SCR_UserLuaInitSet(),
      "ScfaUi_Box",
      &Binding<&BoxBody>,
      nullptr,
      "<global>",
      "string ScfaUi_Box(widthPixels, heightPixels, radiusPixels, fill, [border], [borderWidth]) - a rounded box, as a "
      "texture path."
    );
    static CScrLuaBinder edges(
      moho::SCR_UserLuaInitSet(),
      "ScfaUi_Edges",
      &Binding<&EdgesBody>,
      nullptr,
      "<global>",
      "changed, shown, gone = ScfaUi_Edges(controls, out[, ownerKey, owner]) - for each shown control whose layout "
      "reads, seven entries in out (control, left, top, right, bottom, depth, alpha); changed when out held other "
      "values; gone counts destroyed controls and, with ownerKey, those whose field ownerKey is no longer owner."
    );
    static CScrLuaBinder frameOnChange(
      moho::SCR_UserLuaInitSet(),
      "ScfaUi_FrameOnChange",
      &Binding<&FrameOnChangeBody>,
      nullptr,
      "<global>",
      "ScfaUi_FrameOnChange(control, most) - calls control's OnFrame only when a control ScfaUi_Edges read changed or "
      "was shown or hidden, at least once in most + 1 frames, and in the next frame; 0 calls it every frame again."
    );
    static CScrLuaBinder quietFrames(
      moho::SCR_UserLuaInitSet(),
      "ScfaUi_QuietFrames",
      &Binding<&QuietFramesBody>,
      nullptr,
      "<global>",
      "bool ScfaUi_QuietFrames([wake]) - whether ui_QuietFrames leaves out calls now; wake = true counts a change only "
      "Lua knows of, so every control that asked (ScfaUi_FrameOnChange) is called in the next frame."
    );
    static CScrLuaBinder shapesActive(
      moho::SCR_UserLuaInitSet(),
      "ScfaUi_ShapesActive",
      &Binding<&ShapesActiveBody>,
      nullptr,
      "<global>",
      "bool ScfaUi_ShapesActive() - whether Bitmap:SetShapes layers are drawn on this renderer; without it a bitmap "
      "draws its texture instead."
    );
    static CScrLuaBinder graphBars(
      moho::SCR_UserLuaInitSet(),
      "ScfaUi_GraphBars",
      &Binding<&GraphBarsBody>,
      nullptr,
      "<global>",
      "bool ScfaUi_GraphBars() - whether ui_GraphBars is on: Bitmap:SetBars bars are drawn as one GPU shape list "
      "per lane."
    );
    static CScrLuaBinder shapeScale(
      moho::SCR_UserLuaInitSet(),
      "ScfaUi_ShapeScale",
      &Binding<&ShapeScaleBody>,
      nullptr,
      "<global>",
      "number ScfaUi_ShapeScale([scale]) - units of the interface per design unit for every Bitmap:SetShapes layer "
      "(the scale that Lua multiplies by), set when given."
    );
    static CScrLuaBinder backdrop(
      moho::SCR_UserLuaInitSet(),
      "ScfaUi_Backdrop",
      &Binding<&BackdropBody>,
      nullptr,
      "<global>",
      "ScfaUi_Backdrop(areas[, controls]) - the glass panels whose world is drawn blurred, each { left, top, right, "
      "bottom, "
      "cutTopLeft, cutTopRight, cutBottomRight, cutBottomLeft, gentle } in units of the interface (gentle 1: a weaker "
      "blur, for all of them), and the control of each, whose transitions the blur follows; returns whether the last "
      "frame drew "
      "a world behind the interface."
    );
  }

  struct UiArtLuaFuncDefBootstrap
  {
    UiArtLuaFuncDefBootstrap()
    {
      RegisterUiArtBindings();
    }
  };

  UiArtLuaFuncDefBootstrap gUiArtLuaFuncDefBootstrap;
} // namespace

// Added in our engine implementation: see UiBackdrop.h.
void moho::UI_MoveBackdropAreas()
{
  if (gGlassMoved || (!gRestingGlass.empty() && UI_TransitionsRunning())) {
    SendGlass();
  }
}

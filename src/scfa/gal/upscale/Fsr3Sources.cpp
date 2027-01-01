// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "scfa/gal/upscale/Fsr3Sources.h"

#include <algorithm>
#include <iterator>

namespace scfa::gal
{
  namespace
  {
    struct File
    {
      std::string_view name; // below dependencies/fsr3
      std::string_view text;
    };
    constexpr File kFiles[] = {
#include "fsr3-shaders.inc" // cmake/ScfaFsr3.cmake writes it
    };

    /**
     * What the SDK's build passes to the compiler. Without 16-bit numbers and wave operations, which not every card
     * has; motion is given for each drawn pixel; and without an output of its own, as sharpening is another pass of
     * ours.
     */
    constexpr std::string_view kOptions = "#define FFX_GPU 1\n"
                                          "#define FFX_HLSL 1\n"
                                          "#define FFX_HALF 0\n"
                                          "#define FFX_HLSL_SM 60\n"
                                          "#define FFX_SPD_NO_WAVE_OPERATIONS 1\n"
                                          "#define FFX_FSR3UPSCALER_OPTION_LOW_RESOLUTION_MOTION_VECTORS 1\n"
                                          "#define FFX_FSR3UPSCALER_OPTION_APPLY_SHARPENING 1\n";

    [[nodiscard]] const File* Find(
      const std::string_view name
    )
    {
      const File* const found = std::ranges::find(kFiles, name, &File::name);
      return found != std::end(kFiles) ? found : nullptr;
    }

    /**
     * The name in a line that includes a file, else nothing.
     */
    [[nodiscard]] std::string_view Included(
      std::string_view line
    )
    {
      const auto skip = [&line](const std::string_view word) {
        line.remove_prefix(std::min(line.find_first_not_of(" \t"), line.size()));
        if (!line.starts_with(word)) {
          return false;
        }
        line.remove_prefix(word.size());
        return true;
      };
      if (!skip("#") || !skip("include") || !skip("\"")) {
        return {};
      }
      return line.substr(0U, line.find('"'));
    }

    /**
     * Adds `file` line by line, with the files it includes in their places. One that is not kept here is for another
     * language, or empty with these options.
     */
    void Add(
      std::string& to,
      const File& file
    )
    {
      const std::string folder(file.name.substr(0U, file.name.rfind('/') + 1U));
      std::string_view rest = file.text;
      while (!rest.empty()) {
        const std::size_t end = std::min(rest.find('\n'), rest.size() - 1U) + 1U;
        const std::string_view line = rest.substr(0U, end);
        rest.remove_prefix(end);
        if (const std::string_view name = Included(line); !name.empty()) {
          const File* const beside = Find(folder + std::string(name));
          if (const File* const found = beside != nullptr ? beside : Find(name)) {
            Add(to, *found);
          }
          to += '\n';
          continue;
        }
        if (line.starts_with("RWTexture2D<FfxUInt32>") || line.starts_with("globallycoherent RWTexture2D<FfxUInt32>")) {
          // Atomic operations need a named format in SPIR-V.
          to += "#ifdef __spirv__\n[[vk::image_format(\"r32ui\")]]\n#endif\n";
        }
        to += line;
      }
    }
  } // namespace

  std::string Fsr3PassSource(
    const std::string_view pass
  )
  {
    const File* const file = Find("passes/ffx_fsr3upscaler_" + std::string(pass) + "_pass.hlsl");
    if (file == nullptr) {
      return {};
    }
    std::string text(kOptions);
    Add(text, *file);
    return text;
  }
} // namespace scfa::gal

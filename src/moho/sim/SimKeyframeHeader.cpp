// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later

// The header of a keyframe as bytes. It needs nothing of the running sim, so tests/sim/KeyframeFileTests.cpp compiles
// it without the engine.

#include "moho/sim/SimKeyframe.h"

#include <algorithm>

#include "scfa/core/containers/WriteArchive.h"

namespace moho
{
  namespace
  {
    constexpr std::uint32_t kHeaderMagic = 0x4B465246u; // "FRFK"
    constexpr std::uint32_t kHeaderVersion = 10u;
    /**
     * Without `SSimKeyframeHeader::hasLaneState`. Version 8 is the same but for what follows.
     */
    constexpr std::uint32_t kHeaderVersionWithoutLaneState = 9u;
    /**
     * It also has what the blocks behind the numbers of SimBlockLane held, and their addresses for numbers. An address
     * names one block, so it serves as a number.
     */
    constexpr std::uint32_t kHeaderVersionWithBlocks = 8u;

    /**
     * A keyframe's header is read from a file; a length past this is not one.
     */
    constexpr std::uint32_t kMaxListLength = 64u * 1024u * 1024u;

    template <typename T>
    [[nodiscard]] bool WriteValue(
      scfa::WriteArchiveSink& out,
      const T& value
    )
    {
      return out.Write(&value, sizeof(T));
    }

    template <typename T>
    [[nodiscard]] bool ReadValue(
      std::FILE* const file,
      T& value
    )
    {
      return std::fread(&value, sizeof(T), 1u, file) == 1u;
    }

    template <typename T>
    [[nodiscard]] bool WriteList(
      scfa::WriteArchiveSink& out,
      const std::vector<T>& list
    )
    {
      const auto count = static_cast<std::uint32_t>(list.size());
      return WriteValue(out, count) && (list.empty() || out.Write(list.data(), list.size() * sizeof(T)));
    }

    template <typename T>
    [[nodiscard]] bool ReadList(
      std::FILE* const file,
      std::vector<T>& list
    )
    {
      std::uint32_t count = 0;
      if (!ReadValue(file, count) || count > kMaxListLength) {
        return false;
      }
      // In steps: the count is the file's word, and a short file must not cost the memory of a long one.
      constexpr std::size_t kStep = std::size_t{1} << 20u;
      list.clear();
      while (list.size() < count) {
        const std::size_t at = list.size();
        const std::size_t step = std::min(kStep, count - at);
        list.resize(at + step);
        if (std::fread(list.data() + at, sizeof(T), step, file) != step) {
          return false;
        }
      }
      return true;
    }

    class CFileSink final : public scfa::WriteArchiveSink
    {
    public:
      explicit CFileSink(
        std::FILE* const file
      )
        : mFile(file)
      {}

      [[nodiscard]] bool Write(
        const void* const bytes,
        const std::size_t byteCount
      ) override
      {
        return std::fwrite(bytes, 1u, byteCount, mFile) == byteCount;
      }

    private:
      std::FILE* mFile;
    };
  } // namespace

  bool SIM_WriteKeyframeHeader(
    scfa::WriteArchiveSink& out,
    const SSimKeyframeHeader& header
  )
  {
    const std::uint8_t flags[3] = {
      static_cast<std::uint8_t>(header.singleStep),
      static_cast<std::uint8_t>(header.gameEnded),
      static_cast<std::uint8_t>(header.gameOver),
    };
    return WriteValue(out, kHeaderMagic) && WriteValue(out, kHeaderVersion) && WriteValue(out, header.beat) &&
      WriteValue(out, header.tick) && WriteValue(out, header.pausedBy) && WriteValue(out, header.commandSource) &&
      WriteValue(out, flags) && WriteValue(out, header.context) && WriteValue(out, header.hashes) &&
      WriteList(out, header.timeouts) && WriteList(out, header.flattens) && WriteValue(out, header.luaBlocks) &&
      WriteValue(out, header.luaThreshold) && WriteList(out, header.laneNumbers) &&
      WriteList(out, header.heldNumbers) && WriteList(out, header.heldSizes);
  }

  bool SIM_WriteKeyframeHeader(
    std::FILE* const file,
    const SSimKeyframeHeader& header
  )
  {
    CFileSink out(file);
    return SIM_WriteKeyframeHeader(out, header);
  }

  bool SIM_ReadKeyframeHeader(
    std::FILE* const file,
    SSimKeyframeHeader& header
  )
  {
    std::uint32_t magic = 0;
    std::uint32_t version = 0;
    std::uint8_t flags[3]{};
    std::vector<std::uint8_t> blockBytes;
    const auto readBlockBytes = [&] {
      return version != kHeaderVersionWithBlocks || ReadList(file, blockBytes);
    };
    if (
      !ReadValue(file, magic) || magic != kHeaderMagic || !ReadValue(file, version) ||
      version < kHeaderVersionWithBlocks || version > kHeaderVersion || !ReadValue(file, header.beat) ||
      !ReadValue(file, header.tick) || !ReadValue(file, header.pausedBy) || !ReadValue(file, header.commandSource) ||
      !ReadValue(file, flags) || !ReadValue(file, header.context) || !ReadValue(file, header.hashes) ||
      !ReadList(file, header.timeouts) || !ReadList(file, header.flattens) || !ReadValue(file, header.luaBlocks) ||
      !ReadValue(file, header.luaThreshold) || !ReadList(file, header.laneNumbers) || !readBlockBytes() ||
      !ReadList(file, header.heldNumbers) || !ReadList(file, header.heldSizes) || !readBlockBytes()
    ) {
      return false;
    }
    header.hasLaneState = version > kHeaderVersionWithoutLaneState;
    header.singleStep = flags[0] != 0u;
    header.gameEnded = flags[1] != 0u;
    header.gameOver = flags[2] != 0u;
    // A game has at most 255 command sources; 0xFF is nobody, and -1 as who paused it is nobody too.
    const auto isSource = [](const std::int64_t source) {
      return source >= -1 && source <= 0xFF;
    };
    return header.beat > 0u && header.beat <= 0x7FFFFFFFu && isSource(header.pausedBy) &&
      isSource(static_cast<std::int32_t>(header.commandSource));
  }
} // namespace moho

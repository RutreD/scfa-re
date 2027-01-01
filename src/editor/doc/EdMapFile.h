// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <expected>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "moho/render/camera/VTransform.h"

namespace LuaPlus
{
  class LuaState;
} // namespace LuaPlus

namespace moho
{
  class CWldMap;
} // namespace moho

namespace scfa::editor
{
  /**
   * One prop as the `.scmap` stores it: its blueprint path, then 15 floats (position, a 3 x 3 rotation
   * matrix by rows, and a scale the game ignores). The game keeps a quaternion made from the matrix and
   * writes the matrix back from that quaternion, with scale 1: every save would change each prop's
   * rotation in its last bits and drop its scale. The editor keeps the stored record and writes it back
   * while the prop is as it was loaded (`loaded`, the transform the game made of it).
   */
  struct PropRecord
  {
    std::string path;
    float values[15]{};
    moho::VTransform loaded{};
  };

  /**
   * What the editor keeps of the file a map was read from, to write back unchanged: the preview chunk's
   * bytes (the game re-encodes the preview image when it writes it; the editor doesn't change the preview
   * yet) and the props' stored records.
   */
  struct MapFileRecords
  {
    std::vector<char> preview;
    std::vector<PropRecord> props;
    /**
     * The terrain's images as the file has them (the normal maps, the two stratum masks, the water map), each a whole
     * chunk, length first; and which of them a save writes back as they were, because what they are made from didn't
     * change (the engine would encode them again into other bytes: the normal map from the heights, the water map from
     * the heights and levels, the masks with another header flag).
     */
    std::vector<std::string> images;
    std::vector<bool> keepImages;
  };

  /**
   * The terrain's image chunks of a `.scmap` (after its preview, `previewBytes` long), as the file has them.
   */
  std::vector<std::string> ReadImageRecords(const std::string& file, std::size_t previewBytes);

  /**
   * The preview chunk's bytes from the start of a `.scmap` (after the 8-byte file header), or empty.
   */
  std::vector<char> ReadPreviewRecord(const std::string& file);

  /**
   * The picture (a DDS file's bytes) inside a preview record, or empty: the one reader of it (the Maps window's too).
   */
  [[nodiscard]] std::string PreviewPictureOf(const std::vector<char>& record);

  /**
   * The stored records of `map`'s props, from the end of its `.scmap` (the props section is the file's last: a count,
   * then each prop's path and 15 floats).
   */
  std::vector<PropRecord> ReadPropRecords(const std::string& file, const moho::CWldMap& map);

  /**
   * Writes `map` as a `.scmap` file at `path` on disk: the `Map\x1A` version-2 header, the preview chunk as it was read
   * (else through its own `Save`), the terrain through its own `Save` as `CWldMap::MapSave` does.
   */
  [[nodiscard]] std::expected<void, std::string>
  WriteMapFile(moho::CWldMap& map, const MapFileRecords& records, const std::filesystem::path& path);

  /**
   * Reads a `.scmap` file from `path` on disk into a new map, through the same chunk loaders as `CWldMap::MapLoad`,
   * with its props' stored records. For checks (the save round trip); null with `error` set when it can't.
   */
  std::unique_ptr<moho::CWldMap>
  ReadMapFile(const std::filesystem::path& path, LuaPlus::LuaState* state, MapFileRecords& records, std::string& error);

  /**
   * The file on disk behind a virtual path (`/maps/x/x.scmap`), or empty when there is none: a map in the
   * game's archives has no file of its own to write over.
   */
  std::filesystem::path DiskFileOf(const std::string& virtualPath);

  /**
   * The file record of a new or turned prop: its position, its rotation as a matrix (VAxes3) and scale 1, with `loaded`
   * as the engine's own CWldProps::Load reads those floats back.
   */
  PropRecord PropRecordFor(const std::string& path, const moho::VTransform& transform);

  /**
   * A whole game file (`/maps/...`, from a folder or an archive), resolved as MapLoad does; false if it can't be read.
   */
  bool ReadGameFile(const std::string& virtualPath, std::string& out);
} // namespace scfa::editor

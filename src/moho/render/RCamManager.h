// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>

#include "scfa/core/containers/String.h"
#include "legacy/containers/Vector.h"
#include "moho/render/camera/GeomCamera3.h"

namespace LuaPlus
{
  class LuaState;
}

namespace moho
{
  class CameraImpl;
  class RCamCamera;
  class STIMap;

  class RCamManager
  {
  public:
    /**
     * Default-initializes camera pointer vector storage lanes.
     */
    RCamManager();

    /**
     * Destroys owned runtime camera instances and releases camera pointer
     * vector storage.
     */
    ~RCamManager();

    /**
     * Runs per-frame updates across the registered camera list.
     */
    void Frame(float simDeltaSeconds, float frameSeconds);

    /**
     * Allocates one `CameraImpl`, constructs it from map/Lua context, and
     * appends the pointer to the manager camera list.
     */
    [[nodiscard]] CameraImpl* CreateCamera(scfa::StrArg name, const STIMap& map, LuaPlus::LuaState* luaState);

    /**
     * Removes one camera pointer from the manager camera vector when present.
     */
    void ForgetCamera(const RCamCamera* camera);

    /**
     * Finds a camera by runtime name, scanning from newest to oldest entry.
     */
    [[nodiscard]] CameraImpl* GetCamera(scfa::StrArg name);

    /**
     * Returns a copy of the current camera pointer vector.
     */
    [[nodiscard]] fa::vector<CameraImpl*> GetAllCameras();

  public:
    fa::vector<CameraImpl*> mCams;
  };

  /**
   * Lazily initializes and returns the process-global camera manager.
   */
  [[nodiscard]] RCamManager* CAM_GetManager();

  /**
   * Looks up one runtime camera by name through the global manager.
   */
  [[nodiscard]] CameraImpl* CAM_GetCamera(scfa::StrArg name);

  /**
   * Copies all non-minimap camera views into one output camera-view vector.
   */
  [[nodiscard]] fa::vector<GeomCamera3> CAM_GetAllCameras();

  /**
   * Returns a copy of all runtime camera implementation pointers.
   */
  [[nodiscard]] fa::vector<CameraImpl*> CAM_GetAllRCamCameras();

  /**
   * The `SC_CameraScaleLOD <index>` debug console command. See definition.
   */
  void SC_CameraScaleLOD(const fa::vector<fa::string>& args);

} // namespace moho

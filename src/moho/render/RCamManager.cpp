// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "legacy/algorithms/Remove.h"
#include "moho/render/RCamManager.h"

#include <cstring>
#include <cstdlib>
#include <cstdint>
#include <iterator>
#include <new>
#include <sstream>

#include "moho/console/CConCommand.h"
#include "moho/console/CConFunc.h"

#include "moho/render/camera/CameraImpl.h"

namespace moho
{
  /**
   * These feed `GeomCamera3::SetLODScale`, and `viewport.r[1]` - the row every
   * LOD cutoff in the engine is measured against - is `viewport.r[0] *
   * lodScale`. A *larger* scale therefore makes the measured depth larger and
   * culls sooner, so the detail levels run high -> low as 0.9 -> 1.0 -> 1.2.
   * The values that used to sit here (2.0 / 1.0 / 0.0) had the relation
   * backwards and far out of range: on the "High" detail setting the scale was
   * 2.0 instead of 0.9, which is 2.2x too large, so every effect carrying a
   * LODCutoff - build beams among them - disappeared at 45% of the camera
   * distance it should survive to; "Low" became 0.0, which disables LOD
   * rejection altogether.
   */
  float cam_HighLOD = 0.9f;
  float cam_MediumLOD = 1.0f;
  float cam_LowLOD = 1.2f;
  /**
   * cam_DefaultLOD: moho/render/camera/GeomCamera3.cpp (GeomCamera3 reads it).
   */
  extern float cam_DefaultLOD;
} // namespace moho

namespace
{
  using CameraPointer = moho::CameraImpl*;

  moho::TConVar<float> gTConVar_cam_HighLOD("cam_HighLOD", "", &moho::cam_HighLOD);

  moho::TConVar<float> gTConVar_cam_MediumLOD("cam_MediumLOD", "", &moho::cam_MediumLOD);

  moho::TConVar<float> gTConVar_cam_LowLOD("cam_LowLOD", "", &moho::cam_LowLOD);

  moho::TConVar<float> gTConVar_cam_DefaultLOD(
    "cam_DefaultLOD",
    "default value for camera level-of-detail scaling factor",
    &moho::cam_DefaultLOD
  );

  /**
   * of `moho::CConFunc_SC_CameraScaleLOD`.
   */
  constexpr const char* kConsoleStartupSCCameraScaleLODDescription = "";

  moho::CConFunc gCConFunc_SC_CameraScaleLOD(
    "SC_CameraScaleLOD",
    kConsoleStartupSCCameraScaleLODDescription,
    &moho::SC_CameraScaleLOD
  );
} // namespace

namespace moho
{
  /**
   * Default-initializes camera pointer vector storage lanes.
   */
  RCamManager::RCamManager() = default;

  RCamManager::~RCamManager()
  {
    for (CameraImpl* const camera : mCams) {
      delete camera;
    }
    mCams.clear();
  }

  void RCamManager::Frame(
    const float simDeltaSeconds,
    const float frameSeconds
  )
  {
    for (CameraImpl* const camera : mCams) {
      if (camera != nullptr) {
        camera->Frame(simDeltaSeconds, frameSeconds);
      }
    }
  }

  /**
   * MSVC inlines the `mCams.push_back(camera)` fast path here and calls the grow half directly, which is why the
   * out-of-line `push_back` for this element ends up with no callers at all.
   */
  CameraImpl* RCamManager::CreateCamera(
    const scfa::StrArg name,
    const STIMap& map,
    LuaPlus::LuaState* const luaState
  )
  {
    CameraImpl* camera = nullptr;
    CameraImpl* const storage = static_cast<CameraImpl*>(::operator new(sizeof(CameraImpl)));
    try {
      camera = new (storage) CameraImpl(name, map, luaState);
    } catch (...) {
      ::operator delete(storage);
      throw;
    }

    mCams.push_back(camera);
    return camera;
  }

  void RCamManager::ForgetCamera(
    const RCamCamera* const camera
  )
  {
    if (camera == nullptr) {
      return;
    }

    // The camera is half destroyed by now, so it is compared as the base that is left of it.
    CameraImpl** const compactedEnd = fa::remove(mCams.begin(), mCams.end(), camera);
    if (compactedEnd != mCams.end()) {
      mCams.erase(compactedEnd, mCams.end());
    }
  }

  CameraImpl* RCamManager::GetCamera(
    const scfa::StrArg name
  )
  {
    const std::size_t cameraCount = mCams.size();
    for (std::size_t index = cameraCount; index != 0u; --index) {
      CameraImpl* const camera = mCams[index - 1u];
      if (camera != nullptr && std::strcmp(name, camera->CameraGetName()) == 0) {
        return camera;
      }
    }

    return nullptr;
  }

  /**
   * Returns the camera vector by value; the copy is `mCams`' own copy
   * constructor.
   */
  fa::vector<CameraImpl*> RCamManager::GetAllCameras()
  {
    return mCams;
  }

  /**
   * Copies all non-minimap camera views from the manager into one returned
   * vector.
   */
  fa::vector<GeomCamera3> CAM_GetAllCameras()
  {
    fa::vector<GeomCamera3> result{};
    RCamManager* const manager = CAM_GetManager();
    fa::vector<CameraImpl*> allCameras = manager->GetAllCameras();
    const std::size_t cameraCount = allCameras.size();
    for (std::size_t i = 0; i < cameraCount; ++i) {
      CameraImpl* const camera = allCameras[i];
      if (_stricmp(camera->CameraGetName(), "MiniMap") != 0) {
        result.push_back(camera->CameraGetView());
      }
    }
    return result;
  }

  /**
   * Copies every camera pointer from the manager's temporary camera vector into
   * a freshly allocated result vector and returns it.
   */
  fa::vector<CameraImpl*> CAM_GetAllRCamCameras()
  {
    fa::vector<CameraImpl*> result{};
    RCamManager* const manager = CAM_GetManager();
    fa::vector<CameraImpl*> allCameras = manager->GetAllCameras();
    const std::size_t cameraCount = allCameras.size();
    for (std::size_t i = 0; i < cameraCount; ++i) {
      result.push_back(allCameras[i]);
    }
    return result;
  }

  /**
   * Returns the process camera manager, constructing it on first call.
   */
  RCamManager* CAM_GetManager()
  {
    static RCamManager sManager;
    return &sManager;
  }

  /**
   * Routes camera lookup by name to the process-global camera manager.
   */
  CameraImpl* CAM_GetCamera(
    const scfa::StrArg name
  )
  {
    RCamManager* const manager = CAM_GetManager();
    return manager->GetCamera(name);
  }

  /**
   * The `SC_CameraScaleLOD <index>` debug console command. Parses `index` (0 low, 1 medium, 2 high) from the
   * single supplied argument; any other index does nothing.
   */
  void SC_CameraScaleLOD(
    const fa::vector<fa::string>& args
  )
  {
    if (args.size() != 2) {
      return;
    }

    const int lodIndex = std::atoi(ConCommandArg(args, 1)->c_str());
    const float lodValues[3] = {cam_LowLOD, cam_MediumLOD, cam_HighLOD};
    if (lodIndex < 0 || lodIndex >= static_cast<int>(std::size(lodValues))) {
      return;
    }
    const float selectedLod = lodValues[lodIndex];

    {
      std::ostringstream stream;
      stream << "cam_DefaultLOD " << selectedLod;
      CON_Executef(stream.str().c_str());
    }
    {
      std::ostringstream stream;
      stream << "cam_SetLOD WorldCamera " << selectedLod;
      CON_Executef(stream.str().c_str());
    }
    {
      std::ostringstream stream;
      stream << "cam_SetLOD WorldCamera2 " << selectedLod;
      CON_Executef(stream.str().c_str());
    }
    {
      std::ostringstream stream;
      stream << "cam_SetLOD CameraHead2 " << selectedLod;
      CON_Executef(stream.str().c_str());
    }
  }

} // namespace moho

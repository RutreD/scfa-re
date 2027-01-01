// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include <memory>
#include "scfa/core/containers/DList.h"
#include "moho/misc/Listener.h"

namespace moho
{
  class CD3DBatchTexture;

  struct SD3DDeviceEvent
  {
    std::uint32_t mEventType;
    bool mShouldReleaseTextures;
  };

  /**
   * `final`: nothing derives from it, and sDeviceExitListener (std::unique_ptr) deletes it without a virtual
   * destructor.
   */
  class DeviceExitListener final : public Listener<const SD3DDeviceEvent&>
  {
  public:
    /**
     * Starts with an empty texture list and subscribes to the D3D device's
     * events. The device is not null-checked.
     */
    DeviceExitListener();

    /**
     * `delete listener` in full: `mTrackedTextures` unlinks, the vptr drops to
     * the `Listener` base's, the listener node unlinks, then `operator delete`.
     */
    ~DeviceExitListener();

    /**
     * On a device exit that releases textures, drops every tracked batch
     * texture's sheet and destroys the process-wide listener (itself).
     */
    void OnEvent(const SD3DDeviceEvent& event) override;

  public:
    scfa::DList<CD3DBatchTexture> mTrackedTextures;
  };

  /**
   * The process-wide listener, created by the first batch texture that gets a
   * device sheet and dropped when the device exits. Every write is
   * `scoped_ptr::reset`: the new pointer is stored before the old listener is
   * deleted.
   */
  extern std::unique_ptr<DeviceExitListener> sDeviceExitListener;
} // namespace moho

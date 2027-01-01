// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: see VulkanSurface.h.

#include <chrono>
#include "platform/EnvNames.h"
#include <cstdlib>
#include <thread>

#if SCFA_PLATFORM_WINDOWS
#include <Windows.h>

#define VK_USE_PLATFORM_WIN32_KHR
#include "VulkanSurface.h"

namespace scfa::gal::vulkan
{
  const char* PlatformSurfaceExtension() noexcept
  {
    return VK_KHR_WIN32_SURFACE_EXTENSION_NAME;
  }

  namespace
  {
    VkSurfaceKHR CreatePlatformSurface(
      const VkInstance instance,
      void* const window,
      VkResult& result
    )
    {
      const auto create =
        reinterpret_cast<PFN_vkCreateWin32SurfaceKHR>(Vk().vkGetInstanceProcAddr(instance, "vkCreateWin32SurfaceKHR"));
      if (create == nullptr) {
        result = VK_ERROR_EXTENSION_NOT_PRESENT;
        return VK_NULL_HANDLE;
      }
      VkWin32SurfaceCreateInfoKHR info{};
      info.sType = VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR;
      info.hinstance = ::GetModuleHandleW(nullptr);
      info.hwnd = static_cast<HWND>(window);
      VkSurfaceKHR surface = VK_NULL_HANDLE;
      result = create(instance, &info, nullptr, &surface);
      return (result == VK_SUCCESS) ? surface : VK_NULL_HANDLE;
    }
  } // namespace
} // namespace scfa::gal::vulkan
#else
// The Linux client (issue #255): the window is SDL3's (an SDL_Window*, the handle the window system
// gives the application shell windows, issue #256), and SDL3 knows whether it is X11 or Wayland: it
// names the surface extension and creates the surface.
#include <cstring>

#include "VulkanSurface.h"

#include <SDL3/SDL_vulkan.h>

namespace scfa::gal::vulkan
{
  const char* PlatformSurfaceExtension() noexcept
  {
    Uint32 count = 0;
    const char* const* const names = SDL_Vulkan_GetInstanceExtensions(&count);
    for (Uint32 index = 0; names != nullptr && index < count; ++index) {
      if (std::strcmp(names[index], VK_KHR_SURFACE_EXTENSION_NAME) != 0) {
        return names[index];
      }
    }
    return "VK_KHR_xlib_surface"; // SDL's video isn't up: the X11 one, which XWayland serves too
  }

  namespace
  {
    VkSurfaceKHR CreatePlatformSurface(
      const VkInstance instance,
      void* const window,
      VkResult& result
    )
    {
      VkSurfaceKHR surface = VK_NULL_HANDLE;
      if (
        window == nullptr || !SDL_Vulkan_CreateSurface(static_cast<SDL_Window*>(window), instance, nullptr, &surface)
      ) {
        result = VK_ERROR_INITIALIZATION_FAILED;
        return VK_NULL_HANDLE;
      }
      result = VK_SUCCESS;
      return surface;
    }
  } // namespace
} // namespace scfa::gal::vulkan
#endif

#if SCFA_PLATFORM_ANDROID // the activity's surface goes when it goes to the back, and another comes
#include <cstdint>
#include <mutex>

#include <android/native_window.h>

#include <SDL3/SDL_properties.h>
#include <SDL3/SDL_video.h>

namespace scfa::gal::vulkan
{
  /**
   * The window's surface is the activity's (SDL's ANativeWindow, SDL_PROP_WINDOW_ANDROID_WINDOW_POINTER). It goes
   * when the activity goes to the back and another comes when it is in front again, and the same one can change its
   * size. DeviceVulkan::TestCooperativeLevel lets go of a surface that is no longer current and takes the next once
   * there is one; in between, Android's swap chain answers VK_ERROR_SURFACE_LOST_KHR and draws nothing. The surface
   * taken keeps a reference of this file's, so that its size can be read while the activity changes it: SDL lets go
   * of its own when the activity's surface goes.
   */
  namespace
  {
    /**
     * The surface a VkSurfaceKHR was made from, and its size then.
     */
    struct TakenSurface
    {
      SDL_Window* window = nullptr;
      ANativeWindow* surface = nullptr;
      std::int32_t width = 0;
      std::int32_t height = 0;
    };

    std::mutex gTakenLock;
    TakenSurface gTaken; // under gTakenLock

    /**
     * The activity's surface `window` is on now, or null while the activity has none.
     */
    [[nodiscard]] ANativeWindow* SurfaceOf(
      SDL_Window* const window
    ) noexcept
    {
      if (window == nullptr) {
        return nullptr;
      }
      return static_cast<ANativeWindow*>(
        SDL_GetPointerProperty(SDL_GetWindowProperties(window), SDL_PROP_WINDOW_ANDROID_WINDOW_POINTER, nullptr)
      );
    }

    void ReleaseTaken() noexcept
    {
      if (gTaken.surface != nullptr) {
        ANativeWindow_release(gTaken.surface);
      }
      gTaken = TakenSurface{};
    }
  } // namespace

  VkSurfaceKHR CreateWindowSurface(
    const VkInstance instance,
    void* const window,
    VkResult& result
  )
  {
    SDL_Window* const sdlWindow = static_cast<SDL_Window*>(window);
    ANativeWindow* const surface = SurfaceOf(sdlWindow);
    if (surface == nullptr) {
      // The activity is in the back: the window has no surface until it is in front again.
      result = (sdlWindow != nullptr) ? VK_ERROR_SURFACE_LOST_KHR : VK_ERROR_INITIALIZATION_FAILED;
      return VK_NULL_HANDLE;
    }
    ANativeWindow_acquire(surface);
    VkSurfaceKHR made = CreatePlatformSurface(instance, window, result);
    // SDL makes it from the surface it has then: one that came or went meanwhile is the next one to take,
    // also when SDL failed for want of one.
    if (SurfaceOf(sdlWindow) != surface) {
      if (made != VK_NULL_HANDLE) {
        Vk().vkDestroySurfaceKHR(instance, made, nullptr);
        made = VK_NULL_HANDLE;
      }
      result = VK_ERROR_SURFACE_LOST_KHR;
    }
    if (made == VK_NULL_HANDLE) {
      ANativeWindow_release(surface);
      return VK_NULL_HANDLE;
    }
    const std::lock_guard<std::mutex> lock(gTakenLock);
    ReleaseTaken();
    gTaken = TakenSurface{sdlWindow, surface, ANativeWindow_getWidth(surface), ANativeWindow_getHeight(surface)};
    return made;
  }

  void DestroyWindowSurface(
    const VkInstance instance,
    const VkSurfaceKHR surface
  ) noexcept
  {
    Vk().vkDestroySurfaceKHR(instance, surface, nullptr);
    const std::lock_guard<std::mutex> lock(gTakenLock);
    ReleaseTaken();
  }

  bool WindowSurfaceIsCurrent(
    void* const window
  ) noexcept
  {
    // The taken surface's reference keeps it while its size is read.
    const std::lock_guard<std::mutex> lock(gTakenLock);
    return gTaken.surface != nullptr && gTaken.window == window && SurfaceOf(gTaken.window) == gTaken.surface &&
      ANativeWindow_getWidth(gTaken.surface) == gTaken.width &&
      ANativeWindow_getHeight(gTaken.surface) == gTaken.height;
  }

  void WaitForWindowSurface(
    void* const window
  ) noexcept
  {
    // The program can get here with the activity in the back. SDL takes the next surface on the activity's thread,
    // so nothing of the program's need run for it to come. A null window has none to wait for:
    // CreateWindowSurface refuses it.
    SDL_Window* const sdlWindow = static_cast<SDL_Window*>(window);
    while (sdlWindow != nullptr && SurfaceOf(sdlWindow) == nullptr) {
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
  }
} // namespace scfa::gal::vulkan
#else
namespace scfa::gal::vulkan
{
  /**
   * A desktop window's surface stays while the program runs: nothing to wait for or to let go of, unless the
   * diagnostic below lets it go.
   */
  namespace
  {
    using Clock = std::chrono::steady_clock;

    /**
     * Diagnostics: SCFA_GAL_SURFACE_LOSS=<seconds> lets each surface go after that many seconds.
     */
    [[nodiscard]] Clock::duration SurfaceLifetime() noexcept
    {
      static const Clock::duration lifetime = [] {
        const char* const value = std::getenv(SCFA_ENV("GAL_SURFACE_LOSS"));
        const long seconds = (value != nullptr) ? std::strtol(value, nullptr, 10) : 0L;
        return Clock::duration(std::chrono::seconds((seconds > 0L) ? seconds : 0L));
      }();
      return lifetime;
    }

    constexpr std::chrono::seconds kSurfaceGap{1};
    /**
     * Only the device's thread makes and destroys surfaces (DeviceVulkan, under its lock).
     */
    Clock::time_point gSurfaceMade{};
    Clock::time_point gSurfaceDestroyed{};

    [[nodiscard]] bool InSurfaceGap() noexcept
    {
      return SurfaceLifetime() != Clock::duration::zero() && Clock::now() - gSurfaceDestroyed < kSurfaceGap;
    }
  } // namespace

  VkSurfaceKHR CreateWindowSurface(
    const VkInstance instance,
    void* const window,
    VkResult& result
  )
  {
    if (InSurfaceGap()) {
      result = VK_ERROR_SURFACE_LOST_KHR;
      return VK_NULL_HANDLE;
    }
    gSurfaceMade = Clock::now();
    return CreatePlatformSurface(instance, window, result);
  }

  void DestroyWindowSurface(
    const VkInstance instance,
    const VkSurfaceKHR surface
  ) noexcept
  {
    Vk().vkDestroySurfaceKHR(instance, surface, nullptr);
    gSurfaceDestroyed = Clock::now();
  }

  bool WindowSurfaceIsCurrent(
    void* const window
  ) noexcept
  {
    static_cast<void>(window);
    return SurfaceLifetime() == Clock::duration::zero() || Clock::now() - gSurfaceMade < SurfaceLifetime();
  }

  void WaitForWindowSurface(
    void* const window
  ) noexcept
  {
    static_cast<void>(window);
    while (InSurfaceGap()) {
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
  }
} // namespace scfa::gal::vulkan
#endif // SCFA_PLATFORM_ANDROID

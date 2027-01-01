// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include <memory>
#include <optional>
#include "scfa/core/containers/FastVector.h"
#include "moho/ui/IUIManager.h"

namespace moho
{
  class CUIManager final : public IUIManager
  {
  public:
    /**
     * Initializes inline-storage vectors, cursor-link state, and defaults.
     */
    CUIManager();

    ~CUIManager() = default;

    /**
     * Core UI-manager teardown for cursor-link and frame shared-ownership lanes.
     */
    void DestroyCore();

    /**
     * Full deleting-destructor behavior before object deallocation.
     */
    void DeleteDtor();

    bool Init() override;

    /**
     * Registers one input window for wx event-handler routing plus one host
     * window used for client-size driven UI frame initialization.
     */
    int AddFrame(ShellWindow* inputWindow, ShellWindow* eventHostWindow) override;

    bool SetNewLuaState(LuaPlus::LuaState* state) override;

    [[nodiscard]] bool HasFrames() const override;

    void ClearFrames() override;

    void UpdateFrameRate(float deltaSeconds) override;

    [[nodiscard]] bool DoBeat() override;

    void SetMinimized(bool minimized) override;

    void ClearChildren(int frameIdx) override;

    void OnResize(int frameIdx, int width, int height) override;

    /**
     * Added in our engine implementation (issue #1113): UI_SetPixelsPerUnit, and each root frame is as large in units
     * as its picture; a layout that reads it follows.
     */
    void SetPixelsPerUnit(std::optional<float> pixels);
    /**
     * The same for a picture that is enlarged to its window by another factor (UI_SetPictureEnlargement).
     */
    void SetPictureEnlargement(float enlargement);
    void FitFramesToHeads();

    void SetUIControlsAlpha(float alpha) override;

    [[nodiscard]] float GetUIControlsAlpha() const override;

    void SetCursor(CMauiCursor* cursor) override;

    [[nodiscard]] CMauiCursor* GetCursor() const override;

    void ValidateFrame(int frameIdx) override;

    void RenderFrames(int head, CD3DPrimBatcher* primBatcher) override;

    void DrawUI(int head, CD3DPrimBatcher* primBatcher) override;

    void DrawHead(int head, CD3DPrimBatcher* primBatcher) override;

    void GetControlAtCursor(int* outViewport, float* outX, float* outY, CMauiControl** outControl) override;

    void DumpControlsUnderMouse() override;

    void DebugMouseOverControl(CD3DPrimBatcher* primBatcher) override;

    /**
     * Added in our engine implementation: Init, SetNewLuaState and ClearFrames change the displayed Lua state
     * only through here (public for the collector's tests). The incremental collector's frame share follows it.
     */
    void SetFrameLuaState(LuaPlus::LuaState* state);

    scfa::fastvector_n<std::shared_ptr<CMauiFrame>, 2> mFrames;
    WeakPtr<CMauiCursor> mCursor;
    LuaPlus::LuaState* mLuaState = nullptr;
    scfa::fastvector_n<ShellWindow*, 2> mInputWindows;
    scfa::fastvector_n<ShellWindow*, 2> mHostWindows;
    float mUIControlsAlpha = 1.0f;
    float mGCTime = 0.0f;
  };
} // namespace moho

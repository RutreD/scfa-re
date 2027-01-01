// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

#include "scfa/core/utils/SharedPtrUtils.h"
#include "scfa/core/streams/MemBufferStream.h"
#include "legacy/containers/String.h"
#include "moho/containers/TDatList.h"
#include "moho/misc/Listener.h"

namespace moho
{
  class CMovie;
  class ID3DTextureSheet;
  struct MwsfdPlaybackStateSubobj;
  struct SD3DDeviceEvent;

  class IMovie
  {
  public:
    /**
     * Initializes one movie-playback base interface object.
     */
    IMovie();

    virtual ~IMovie() = default;

    virtual bool OpenMovie(const char* path) = 0;

    virtual void Dispose() = 0;

    virtual bool PlayMovie() = 0;

    virtual bool Stop() = 0;

    virtual void StartMoviePlaybackFromName() = 0;

    [[nodiscard]] virtual bool IsLoaded() = 0;

    [[nodiscard]] virtual bool HasPlaybackFinished() = 0;

    virtual void UpdatePlaybackFrame() = 0;

    [[nodiscard]] virtual std::int32_t GetWidth() const = 0;

    [[nodiscard]] virtual std::int32_t GetHeight() const = 0;

    [[nodiscard]] virtual std::int32_t GetFrameCount() = 0;

    [[nodiscard]] virtual float GetFrameRate() = 0;

    [[nodiscard]] virtual const fa::string* GetSubtitleText() = 0;

    virtual std::shared_ptr<ID3DTextureSheet>* GetTextureSheetHandle(std::shared_ptr<ID3DTextureSheet>* outHandle) = 0;
  };

  /**
   * The `Listener<SD3DDeviceEvent const&>` base is what the D3D device
   * dispatches through: `CD3DDevice` is a `Broadcaster`, every live movie links
   * itself into its ring, and a device reset (any resize, including maximise)
   * walks that ring calling each node owner's handler.
   *
   * `IMovie` is the primary base and contributes only its vptr; the `Listener`
   * subobject follows with its own vptr and its `DListItem` node.
   */
  class CMovie : public IMovie, public Listener<const SD3DDeviceEvent&>
  {
  public:
    using TextureSheetHandle = std::shared_ptr<ID3DTextureSheet>;

    /**
     * Initializes movie playback state and links into the D3D device listener
     * ring when a device is already available.
     */
    CMovie();

    /**
     * Unlinks this movie from the live D3D device-event listener ring, tears down active Sofdec playback and the movie
     * texture-sheet owner, releases the subtitle/work buffers and name strings.
     */
    ~CMovie() override;

    /**
     * Allocates storage for one `CMovie`, constructs it, and stores the
     * resulting pointer in caller-provided output storage.
     */
    static CMovie** AllocateAndConstruct(CMovie** outMovie);

    /**
     * Builds one dynamic movie texture sheet sized to `(mWidth,mHeight)` and
     * verifies that backing texture allocation succeeded.
     */
    bool CreateTexture();

    /**
     * Transfers the current decoded Sofdec frame into the movie texture-sheet
     * output buffer and releases the frame slot.
     */
    void UploadCurrentFrameToTexture();

    /**
     * Handles D3D device-event lanes for movie playback texture ownership by releasing texture state on exit and
     * rebuilding/clearing texture content on init.
     */
    void OnEvent(const SD3DDeviceEvent& event) override;

    // ---------------------------------------------------------------------
    // The UI drives a movie only through these, so DECLARATION ORDER HERE IS
    // THE VTABLE LAYOUT and must not be rearranged: MSVC assigns slots in
    // declaration order, and CMauiMovie dispatches by slot. Slot 0 is the
    // destructor above.

    /**
     * Opens a Sofdec (.sfd) movie: resolves the path through the file wait-handle set, reads and validates the SFD
     * header, records frame count/rate, allocates the Sofdec work buffer, creates the player.
     */
    bool OpenMovie(const char* path) override;

    /**
     * Tears down one active Sofdec playback handle, clears the movie texture
     * sheet shared-owner lane, and marks playback inactive.
     */
    void Dispose() override;

    /**
     * Logs one movie-start debug line and unpauses playback when a Sofdec
     * handle is active.
     */
    bool PlayMovie() override;

    /**
     * Pauses one active Sofdec playback handle.
     */
    bool Stop() override;

    /**
     * Starts playback for the retained movie-name lane and clears pause state.
     */
    void StartMoviePlaybackFromName() override;

    /**
     * Reports whether a movie is loaded and playable, which is exactly the playback-enabled lane `OpenMovie` sets once
     * the player, texture and subtitle buffer are all in place.
     */
    [[nodiscard]] bool IsLoaded() override;

    /**
     * Reports whether the Sofdec player has reached playback-end status (3).
     */
    [[nodiscard]] bool HasPlaybackFinished() override;

    /**
     * Performs one per-frame playback tick: waits vsync, uploads the current
     * frame, refreshes subtitle text, and emits optional debug counters.
     */
    void UpdatePlaybackFrame() override;

    /**
     * Returns the decoded movie frame width.
     */
    [[nodiscard]] std::int32_t GetWidth() const override;

    /**
     * Returns the decoded movie frame height.
     */
    [[nodiscard]] std::int32_t GetHeight() const override;

    /**
     * Returns the frame count read out of the SFD header.
     */
    [[nodiscard]] std::int32_t GetFrameCount() override;

    /**
     * Returns the frame rate read out of the SFD header.
     */
    [[nodiscard]] float GetFrameRate() override;

    /**
     * Hands out the subtitle string lane itself, which `UpdatePlaybackFrame`
     * refreshes each tick. The caller does not own it.
     */
    [[nodiscard]] const fa::string* GetSubtitleText() override;

    /**
     * Copies the movie texture shared-handle `(px,pi)` pair into caller output storage and retains one shared owner
     * reference.
     */
    std::shared_ptr<ID3DTextureSheet>* GetTextureSheetHandle(std::shared_ptr<ID3DTextureSheet>* outHandle) override;

  public:
    /**
     * The vptr and the node come from the Listener base above.
     */
    std::uint8_t mPlaybackEnabled = 0;
    TextureSheetHandle mTextureSheet{};
    scfa::MemBuffer<char> mSubtitleBuffer{};
    std::shared_ptr<void> mWorkbuffer{}; // Sofdec work buffer shared owner
    std::int32_t mWidth = 0;
    std::int32_t mHeight = 0;
    std::int32_t mFrameCount = 0;
    float mFrameRate = 0.0f;
    fa::string mMovieName{};
    fa::string mSubtitleText{};
    std::uint8_t mFrameAdvanceBlocked = 0;
    MwsfdPlaybackStateSubobj* mPly = nullptr;
  };
} // namespace moho

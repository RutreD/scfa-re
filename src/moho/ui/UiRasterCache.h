// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: the bookkeeping of the interface's raster cache. A vector piece (a shape
// layer or a picture) that looks the same two frames running is drawn once by the GPU into one texture, at its
// exact pixel size and offset, and read from there after; one that changes every frame (an animation) is drawn
// directly each time. No GPU code here: MsdfTextGpuRenderer owns the texture and draws into it.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace moho
{
  class UiRasterCache
  {
  public:
    /**
     * Moves on whenever a piece already in the texture may show something else (placed again, cleared; and with
     * SetForgetMovesEpoch, forgotten).
     */
    [[nodiscard]] std::uint32_t Epoch() const
    {
      return mEpoch;
    }

    static constexpr int kSize = 2048;            // the texture's side at first, in texels
    static constexpr int kLargeSize = 4096;       // and once the pieces in use didn't fit it (SetGrow)
    static constexpr int kMaxSide = kSize - 2;    // a piece wider or taller is always drawn directly
    static constexpr int kMaxArea = 512 * 512;    // and so is one this many pixels (a sixteenth of the texture)
    static constexpr std::uint32_t kForget = 600; // frames a piece may go unseen before its place is forgotten

    struct Slot
    {
      int x = 0; // the texel of the piece's top-left pixel
      int y = 0;
      int w = 0;
      int h = 0;
    };

    /**
     * A piece waiting to be drawn into the texture: its slot, and what the caller keeps to draw it.
     */
    struct Queued
    {
      Slot slot;
      std::uint32_t payload = 0u;
    };

    /**
     * A piece Find returned as in the texture, held by its caller; Touch tells whether it still is.
     */
    struct Ticket
    {
      std::uint32_t handle = 0u; // where the cache keeps its piece
      std::uint32_t serial = 0u; // which piece was there when it was given out; 0: no ticket
      std::uint32_t epoch = 0u;
    };

    /**
     * The piece with these key bytes, `w` x `h` pixels: true with its slot when it is in the texture. Otherwise it
     * is drawn directly this frame, and `queue` says whether to hand it over now (QueueDraw) to be drawn into the
     * texture before the next frame: it was seen in an earlier frame too. With `ticket`, a found piece's ticket.
     */
    [[nodiscard]] bool Find(std::string_view key, int w, int h, Slot& slot, bool& queue, Ticket* ticket = nullptr);

    /**
     * A ticket's piece seen this frame, as Find would: true while it is still in the texture at the same slot.
     */
    [[nodiscard]] bool Touch(const Ticket& ticket);

    /**
     * After Find said `queue`: what the caller keeps (an index into its own list) to draw the piece later.
     */
    void QueueDraw(std::string_view key, std::uint32_t payload);

    /**
     * The pieces to draw into the texture now, each given its place; a full texture starts over (`started over`
     * set, and every piece it held is drawn directly until it is placed again). Then a new frame begins.
     */
    [[nodiscard]] const std::vector<Queued>& Place(bool& startedOver);

    /**
     * After the queued pieces were drawn into the texture: they are read from it from now on.
     */
    void Drawn();

    /**
     * Forgets everything (a new device, the cache turned off).
     */
    void Clear();

    /**
     * The texture's side now: kSize, or kLargeSize once it grew.
     */
    [[nodiscard]] int Side() const
    {
      return mSide;
    }

    /**
     * Filling up twice in a short while, the texture grows once to kLargeSize and starts over (true, the default);
     * false keeps kSize and rests instead.
     */
    void SetGrow(
      const bool grow
    )
    {
      mGrow = grow;
    }

    /**
     * A forgotten piece keeps its texels until the texture starts over, so forgetting one changes nothing another
     * piece's holder reads: false (the default) ends only the forgotten piece's own tickets. True moves the epoch on
     * as well, which ends every ticket and everything else that reads the epoch.
     */
    void SetForgetMovesEpoch(
      const bool moves
    )
    {
      mForgetMovesEpoch = moves;
    }

    /**
     * A piece of this many pixels may be kept in a texture of `side`: up to a sixteenth of it, and narrower.
     */
    [[nodiscard]] static constexpr bool FitsIn(
      const int side,
      const int w,
      const int h
    )
    {
      return w > 0 && h > 0 && w <= side - 2 && h <= side - 2 && w * h <= side / 4 * (side / 4);
    }

    /**
     * The same for the texture as it is now: a grown one keeps larger pieces (a window's frame, a big picture).
     */
    [[nodiscard]] bool Fits(
      const int w,
      const int h
    ) const
    {
      return FitsIn(mSide, w, h);
    }

    /**
     * How full it is: texel rows its shelves take, and what the pieces seen in the last few frames would need.
     */
    struct Usage
    {
      int rows = 0;
      int live = 0;
      std::int64_t liveArea = 0;  // their own pixels
      std::int64_t liveCells = 0; // with the gap and the shelf height each is placed with
    };
    [[nodiscard]] Usage Measure() const;

    [[nodiscard]] std::size_t Size() const
    {
      return mEntries.size();
    }

    /**
     * While resting after the texture started over twice in a short while, new pieces are still placed where they fit
     * (true, the default); false queues nothing until the rest ends. Either way it doesn't start over while resting.
     */
    void SetPlaceWhileResting(
      const bool place
    )
    {
      mPlaceWhileResting = place;
    }

    /**
     * The texture started over twice in a short while: it doesn't start over again until this ends.
     */
    [[nodiscard]] bool Resting() const
    {
      return mFrame < mRestUntil;
    }

    [[nodiscard]] std::uint32_t Frame() const
    {
      return mFrame;
    }

  private:
    struct Entry
    {
      Slot slot;
      std::uint32_t lastSeen = 0u;
      std::uint32_t seenBefore = 0u; // the frame it was seen in before `lastSeen`, 0 for none
      std::uint32_t handle = 0u;     // its place in mHandles
      bool placed = false;           // it has a slot (drawn or about to be)
      bool ready = false;            // drawn into the texture
      bool queued = false;
    };

    [[nodiscard]] bool Allocate(int w, int h, Slot& slot);

    /**
     * Keys run to a few hundred bytes (a shape's whole record): hashed eight bytes at a time, and looked up as the
     * caller's bytes without copying them into a string first.
     */
    struct KeyHash
    {
      using is_transparent = void;
      [[nodiscard]] std::size_t operator()(std::string_view key) const noexcept;
    };
    struct KeyEqual
    {
      using is_transparent = void;
      [[nodiscard]] bool operator()(
        const std::string_view a,
        const std::string_view b
      ) const noexcept
      {
        return a == b;
      }
    };

    std::unordered_map<std::string, Entry, KeyHash, KeyEqual> mEntries;
    /**
     * A ticket names its piece by a place here and the serial given when the piece took it; a forgotten piece's place
     * is handed on with a new serial, so its tickets end without a look at memory that was freed.
     */
    struct Handle
    {
      Entry* entry = nullptr; // stays at its address in the map until erased
      std::uint32_t serial = 0u;
    };
    std::vector<Handle> mHandles;
    std::vector<std::uint32_t> mFreeHandles;
    std::uint32_t mNextSerial = 1u;
    bool mForgetMovesEpoch = false;
    void GiveHandle(Entry& entry);
    void TakeHandle(const Entry& entry);
    std::vector<std::string> mQueuedKeys;
    std::vector<Queued> mQueued;
    std::uint32_t mFrame = 1u;
    /**
     * changes whenever a held entry may have moved (start over, cleared); process-wide, so a cache made anew (a new
     * device) never repeats an older one's
     */
    std::uint32_t mEpoch = NextEpoch();
    [[nodiscard]] static std::uint32_t NextEpoch();
    /**
     * shelves: rows of pieces of about one height, filled left to right
     */
    struct Shelf
    {
      int y = 0;
      int h = 0;
      int x = 0;
    };
    std::vector<Shelf> mShelves;
    int mNextShelfY = 0;
    std::uint32_t mLastStartOver = 0u; // the frame the texture last started over
    std::uint32_t mRestUntil = 0u;     // no new pieces are queued before this frame
    bool mPlaceWhileResting = true;
    bool mGrow = true;
    int mSide = kSize;
  };
} // namespace moho

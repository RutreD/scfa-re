// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <cstddef>
#include <cstdint>
#include <limits>
#include <utility>

#include "scfa/core/containers/FastVector.h"
#include "platform/Platform.h"

namespace scfa
{
  class RType;
  class ReadArchive;
  class WriteArchive;
} // namespace scfa

namespace moho
{
  struct BVIntSet;

  struct BVIntSetIndex
  {
    BVIntSet* mOwnerSet;
    unsigned int mValue;
  };

  struct BVIntSetAddResult : BVIntSetIndex
  {
    bool mWasInserted;
  };

  /**
   * Packs `{owner, value}` into a BVIntSet index pair.
   */
  [[nodiscard]] BVIntSetIndex MakeBVIntSetIndex(BVIntSet* owner, unsigned int value) noexcept;

  /**
   * Half-open range of absolute word indices, as returned by
   * `BVIntSet::WordRange()`.
   */
  struct BVIntSetWordRange
  {
    unsigned int mStartWord;
    unsigned int mEndWord;
  };

  struct BVIntSet
  {
    static scfa::RType* sType;

    /**
     * Word index (32 values per word) of the first represented block.
     */
    unsigned int mFirstWordIndex{0};
    /**
     * Packed presence bits in contiguous 32-value words.
     */
    scfa::core::FastVectorN<unsigned int, 2> mWords{};

    /**
     * Empty set: first word 0, word storage bound to its two-word inline window. Formerly `moho::Set::Set` in
     * scfa/core/containers/Set.h, a second layout of this type.
     */
    BVIntSet() = default;

    /**
     * Copies the first-word index and the word storage.
     * Formerly `moho::Set::Set(const Set&)`.
     */
    BVIntSet(const BVIntSet& set);
    BVIntSet& operator=(const BVIntSet& set);

    /**
     * Words currently allocated for the window. Was `Buckets()`: nothing here
     * hashes, and every other name in this file already says "word".
     */
    [[nodiscard]] size_t WordCount() const;

    /**
     * Window-relative index of the word holding `val`, `(val >> 5) - mFirstWordIndex`. The caller must have established
     * containment (`EnsureBounds`) first -- the subtraction underflows for a value below the window. Was `BucketFor()`.
     */
    [[nodiscard]] size_t WordIndexFor(size_t val) const;

    /**
     * First value representable by window-relative word `wordIndex`,
     * `(mFirstWordIndex + wordIndex) << 5`. Was `FromBucket()`.
     */
    [[nodiscard]] size_t FirstValueInWord(size_t wordIndex) const;

    /**
     * The window as a half-open range of absolute word indices, `[mFirstWordIndex, mFirstWordIndex + WordCount())`. Set
     * algebra needs both operands' windows to find their overlap.
     */
    [[nodiscard]] BVIntSetWordRange WordRange() const noexcept;

    /**
     * First value the **window** can represent, `mFirstWordIndex << 5` -- not the smallest member. A set whose only
     * element is 70 still reports 0 here when its window starts at word 0. `GetNext` uses it as a floor.
     */
    [[nodiscard]] unsigned int Min() const;

    /**
     * One past the last value the **window** can represent, `(mFirstWordIndex + WordCount()) << 5` -- the end sentinel
     * `GetNext` returns when no further member exists, not the largest member.
     */
    [[nodiscard]] unsigned int Max() const;

    /**
     * Returns the first valid iterator/index pair for this set.
     */
    [[nodiscard]] BVIntSetIndex BeginIndex();

    /**
     * Returns the past-end iterator/index pair for this set.
     */
    [[nodiscard]] BVIntSetIndex EndIndex();

    /**
     * Add values from [lower, upper) from another set into this set.
     */
    void AddFrom(const BVIntSet* from, unsigned int lower, unsigned int upper);

    /**
     * Clear values in [lower.mValue, upper.mValue) and shrink storage. Returns clamped 'upper'.
     */
    BVIntSetIndex ClearRange(BVIntSetIndex lower, BVIntSetIndex upper);

    /**
     * Counts total set bits across all buckets.
     */
    [[nodiscard]] unsigned int Count() const;

    /**
     * Returns whether `val` bit is present in this set.
     */
    [[nodiscard]] bool Contains(unsigned int val) const;

    /**
     * Returns `{this, val}` when the bit exists; otherwise returns `{this, Max()}`.
     */
    [[nodiscard]] BVIntSetIndex Get(unsigned int val) const;

    /**
     * Find the next present value strictly greater than 'val', or Max() if none.
     */
    [[nodiscard]] unsigned int GetNext(unsigned int val) const;

    /**
     * Invokes `fn(value)` for every value present in the set, in ascending
     * order.
     */
    template <class F>
    void ForEachValue(
      F&& fn
    ) const
    {
      const unsigned int sentinel = Max();
      for (unsigned int value = GetNext(std::numeric_limits<unsigned int>::max()); value != sentinel;
           value = GetNext(value)) {
        fn(value);
      }
    }

    /**
     * Trim leading/trailing zero buckets; possibly empty the set.
     */
    void Finalize();

    /**
     * Ensure storage covers [lower, upper) values; expand left/right as needed.
     */
    void EnsureBounds(unsigned int lower, unsigned int upper);

    /**
     * Clears all bits present in `from` (`this &= ~from`) and compacts storage.
     */
    void RemoveAllFrom(const BVIntSet* from);

    /**
     * Intersects with `other` (`this &= other`) and compacts to non-zero overlap.
     */
    void IntersectWith(const BVIntSet* other);

    /**
     * Returns true when start index and wordIndex payload match exactly.
     */
    [[nodiscard]] bool Equals(const BVIntSet* other) const;

    /**
     * Computes the union of `*this` and `rhs` into `out`.
     */
    [[nodiscard]] BVIntSet* Union(BVIntSet* out, const BVIntSet* rhs) const;

    /**
     * Computes the intersection of `*this` and `rhs` into `out`, trimming empty edge buckets.
     */
    [[nodiscard]] BVIntSet* Intersect(BVIntSet* out, const BVIntSet* rhs) const;

    /**
     * Computes `*this & ~rhs` into `out` and finalizes the result.
     */
    [[nodiscard]] BVIntSet* Subtract(BVIntSet* out, const BVIntSet* rhs) const;

    /**
     * Add single value; returns whether it was newly inserted.
     */
    BVIntSetAddResult Add(unsigned int val);

    /**
     * Remove single value; returns true iff bit was previously set.
     */
    [[nodiscard]] bool Remove(unsigned int val);

    /**
     * Reads the base word index and packed word vector payload from archive.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    /**
     * Writes the base word index and packed word vector payload to archive.
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;

  private:
    /**
     * Mask bits in range [loBit, hiBit), both in 0..32.
     */
    [[nodiscard]] static unsigned int MaskRange(unsigned loBit, unsigned hiBit) noexcept;
  };

  /**
   * Returns whether two sets differ.
   */
  [[nodiscard]] bool operator!=(const BVIntSet& lhs, const BVIntSet& rhs) noexcept;
} // namespace moho

// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>

namespace scfa
{
  class RType;
}

namespace moho
{
  /**
   * Intrusive owning pointer for `CountedObject`-derived payloads.
   *
   * The reference counting is not decoration: `moho::SParticle`'s implicit
   * destructor releases each of its two counted pointers through
   * `ReleaseReferenceAtomic` (atomic decrement; only the thread that saw 1
   * destroys). That destructor exists only because this template has one, so
   * the counting belongs here and `SParticle` declares no destructor of its own.
   *
   * Every instantiation in the tree (`CParticleTexture`, `IFormationInstance`,
   * `CountedObject` itself) derives from `CountedObject`, so the constraints below
   * are satisfied throughout; they remain as the statement of what this template
   * needs from `T`.
   */
  template <class T>
  struct CountedPtr
  {
    inline static scfa::RType* sType = nullptr;
    T* tex = nullptr;

    CountedPtr() noexcept = default;

    CountedPtr(
      const CountedPtr& other
    ) noexcept
      : tex(other.tex)
    {
      Retain(tex);
    }

    CountedPtr& operator=(
      const CountedPtr& other
    ) noexcept
    {
      if (this != &other) {
        T* const previous = tex;
        tex = other.tex;
        Retain(tex);
        Release(previous); // released last, so self-referential aliases survive
      }
      return *this;
    }

    void reset(
      T* const payload = nullptr
    ) noexcept
    {
      if (tex != payload) {
        T* const previous = tex;
        tex = payload;
        Retain(tex);
        Release(previous);
      }
    }

    ~CountedPtr()
    {
      Release(tex);
      tex = nullptr;
    }

  private:
    static void Retain(
      T* const payload
    ) noexcept
    {
      if constexpr (requires(T* p) { p->AddReferenceAtomic(); }) {
        if (payload != nullptr) {
          payload->AddReferenceAtomic();
        }
      }
    }

    static void Release(
      T* const payload
    ) noexcept
    {
      if constexpr (requires(T* p) { p->ReleaseReferenceAtomic(); }) {
        if (payload != nullptr) {
          (void)payload->ReleaseReferenceAtomic();
        }
      }
    }
  };

  class CountedObject
  {
  public:
    /**
     * Resets this object's vtable to `CountedObject` and optionally deletes `this`.
     */
    virtual ~CountedObject();

    /**
     * Increments intrusive reference count for this object.
     */
    void AddReference() noexcept;

    /**
     * Atomically increments intrusive reference count.
     */
    void AddReferenceAtomic() noexcept;

    /**
     * Decrements intrusive reference count and deletes this object when it reaches zero.
     */
    [[nodiscard]] bool ReleaseReference() noexcept;

    /**
     * Atomically decrements intrusive reference count and deletes this object when it reaches zero.
     */
    [[nodiscard]] bool ReleaseReferenceAtomic() noexcept;

  protected:
    /**
     * Initializes the base counted-object lanes and clears reference count.
     */
    CountedObject() noexcept;

  public:
    /**
     * Intrusive reference counter used by `CountedPtr<T>`-style ownership paths.
     */
    std::int32_t mRefCount;
  };
} // namespace moho

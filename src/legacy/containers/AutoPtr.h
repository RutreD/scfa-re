// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef> // std::nullptr_t

namespace fa
{
  template <class T>
  struct auto_ptr_ref
  {
    T* ptr;
    explicit auto_ptr_ref(
      T* p
    )
      : ptr(p)
    {}
  };

  /**
   * Minimal MSVC8-era auto_ptr clone.
   * - Copying transfers ownership.
   * - Single pointer data member (4 bytes on x86).
   * - No array support; intended for single objects only.
   */
  template <class T>
  class auto_ptr
  {
  public:
    using element_type = T;

    explicit auto_ptr(
      T* p = 0
    )
      : px_(p)
    {}

    /**
     * Takes the pointer from `r`, which is null afterwards.
     */
    auto_ptr(
      auto_ptr& r
    )
      : px_(r.release())
    {}

    template <class U>
    auto_ptr(
      auto_ptr<U>& r
    )
      : px_(r.release())
    {}

    auto_ptr(
      auto_ptr_ref<T> r
    )
      : px_(r.ptr)
    {}

    template <class U>
    auto_ptr(
      auto_ptr_ref<U> r
    )
      : px_(static_cast<T*>(r.ptr))
    {}

    ~auto_ptr()
    {
      delete px_;
    }

    auto_ptr& operator=(
      T* p
    )
    {
      reset(p);
      return *this;
    }

    auto_ptr& operator=(
      auto_ptr& r
    )
    {
      if (this != &r)
        reset(r.release());
      return *this;
    }

    /**
     * `auto_ptr<moho::CUserPrefs>&` for the preferences static, `this` folded,
     * then `reset`. `USER_LoadPreferences` carries it inline.
     */
    template <class U>
    auto_ptr& operator=(
      auto_ptr<U>& r
    )
    {
      reset(r.release());
      return *this;
    }

    auto_ptr& operator=(
      auto_ptr_ref<T> r
    )
    {
      reset(r.ptr);
      return *this;
    }

    template <class U>
    auto_ptr& operator=(
      auto_ptr_ref<U> r
    )
    {
      reset(static_cast<T*>(r.ptr));
      return *this;
    }

    T& operator*() const
    {
      return *px_;
    }
    T* operator->() const
    {
      return px_;
    }

    /**
     * `auto_ptr<moho::CMovieManager>`'s `get`, `operator->` and `operator*` for the movie manager static, so which
     * address is which of the three cannot be told apart.
     */
    T* get() const
    {
      return px_;
    }

    T* release()
    {
      T* p = px_;
      px_ = 0;
      return p;
    }

    /**
     * Deletes the object held, unless it is `p` itself, and holds `p`.
     */
    void reset(
      T* p = 0
    )
    {
      if (p != px_)
        delete px_;
      px_ = p;
    }

    void swap(
      auto_ptr& other
    )
    {
      T* tmp = px_;
      px_ = other.px_;
      other.px_ = tmp;
    }

    /**
     * proxy conversion enables: ap = auto_ptr<Derived>(new Derived);
     */
    operator auto_ptr_ref<T>()
    {
      return auto_ptr_ref<T>(release());
    }

    template <class U>
    operator auto_ptr_ref<U>()
    {
      return auto_ptr_ref<U>(release());
    }

    bool operator!() const
    {
      return px_ == 0;
    }

    explicit operator bool() const
    {
      return px_ != 0;
    }

    /**
     * equality with another auto_ptr
     */
    bool operator==(
      const auto_ptr& r
    ) const
    {
      return get() == r.get();
    }
    bool operator!=(
      const auto_ptr& r
    ) const
    {
      return get() != r.get();
    }

    /**
     * equality with raw pointer (enables: ap == nullptr / ap != nullptr)
     */
    bool operator==(
      const T* p
    ) const
    {
      return get() == p;
    }
    bool operator!=(
      const T* p
    ) const
    {
      return get() != p;
    }

  private:
    T* px_;
  };

  template <class T>
  inline void swap(
    auto_ptr<T>& a,
    auto_ptr<T>& b
  )
  {
    a.swap(b);
  }

  template <class T>
  inline bool operator==(
    const T* p,
    const auto_ptr<T>& a
  )
  {
    return p == a.get();
  }

  template <class T>
  inline bool operator!=(
    const T* p,
    const auto_ptr<T>& a
  )
  {
    return p != a.get();
  }

  /**
   * nullptr_t symmetric overloads
   */
  template <class T>
  inline bool operator==(
    std::nullptr_t,
    const auto_ptr<T>& a
  )
  {
    return a.get() == nullptr;
  }

  template <class T>
  inline bool operator!=(
    std::nullptr_t,
    const auto_ptr<T>& a
  )
  {
    return a.get() != nullptr;
  }

  template <class T>
  inline bool operator==(
    const auto_ptr<T>& a,
    std::nullptr_t
  )
  {
    return a.get() == nullptr;
  }

  template <class T>
  inline bool operator!=(
    const auto_ptr<T>& a,
    std::nullptr_t
  )
  {
    return a.get() != nullptr;
  }
} // namespace fa

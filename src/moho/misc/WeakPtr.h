// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <new>
#include <type_traits>

#include "legacy/containers/Vector.h"
#include "moho/misc/WeakObject.h"
#include "moho/sim/SimThreadRole.h"

// Windows GDI headers define `GetObject` as an ANSI/Unicode macro alias.
// Undefine it so intrusive weak-pointer accessors keep their intended name.
#ifdef GetObject
#undef GetObject
#endif

namespace scfa
{
  class RType;
}

namespace moho
{
  class Unit;
  class IUnit;
  class UnitWeapon;
  class UserEntity;
  class UserUnit;

  /**
   * The type-erased half of a `WeakPtr`: one node on the chain a `WeakObject`
   * heads, whatever `T` the full pointer is declared over.
   *
   * A node stores the address of a `WeakObject` sub-object, not the `T*`, and
   * each `WeakPtr<T>` decodes that address with its own cast; so pointers of
   * different `T` share a chain whenever they resolve to the same `WeakObject`.
   * `WeakPtr<Unit>` and `WeakPtr<IUnit>` both land on the unit's `IUnit` head,
   * while a `WeakPtr<Entity>` aimed at the same unit lands on the other one,
   * through `Entity`'s `CScriptObject`. The chain is therefore
   * typed by this base, which every `WeakPtr<T>` shares, and every walk
   * (`WeakPtr`'s link and unlink, `WeakObject::DetachAllWeakReferences`,
   * `WeakPtr::SpliceOutOfChain`) runs over `WeakPtrNode`s; only the conversion
   * between the owner and its `WeakObject` needs `T`
   * (`WeakPtr<T>::EncodeOwnerLinkSlot` / `DecodeOwnerObject`).
   *
   * Type-safe node/owner typing after 4z0t's `Rescfa::WeakObject`
   * (FA-Binary-Patches, include/Refaf/WeakObject.h), which pointed out that the
   * old `void*` slot and `WeakPtr<void>` head accepted any pointer at all. His
   * version makes the owner a CRTP `WeakObject<T>`; Moho's is one non-template
   * `WeakObject`, because a derived type references itself through a base's
   * `WeakObject` (`WeakPtr<Unit>` through `IUnit`'s) and some owners keep
   * several, or one as a member (`UserArmy::mWeakRefs`).
   *
   * The node is copied only through `WeakPtr`, which relinks; copying the two
   * words alone would put a node on a chain it was never linked onto.
   */
  struct WeakPtrNode
  {
    WeakObject* ownerLinkSlot; // the owner's weak-chain head (`EncodeOwnerLinkSlot`), or null
    WeakPtrNode* nextInOwner;  // intrusive next node in owner chain

    /**
     * Blanks both words without touching any chain.
     *
     * Only correct on a node that is on no chain.
     */
    void ClearLinkState() noexcept
    {
      ownerLinkSlot = nullptr;
      nextInOwner = nullptr;
    }

  protected:
    WeakPtrNode() noexcept
      : ownerLinkSlot(nullptr)
      , nextInOwner(nullptr)
    {}

    /**
     * Binds the slot only; the caller links the node, which sets `nextInOwner`.
     */
    explicit WeakPtrNode(
      WeakObject* const slot
    ) noexcept
      : ownerLinkSlot(slot)
    {}

    WeakPtrNode(const WeakPtrNode&) = delete;
    WeakPtrNode& operator=(const WeakPtrNode&) = delete;
    ~WeakPtrNode() = default;
  };

  /**
   * The base whose `WeakObject` a `WeakPtr<T>` links onto: `T::WeakBase` when
   * `T` declares one, otherwise `T` itself, i.e. its one `WeakObject` base.
   *
   * A type with more than one `WeakObject` declares which one its weak
   * references use, without adding storage: `Unit` (`WeakObject`s through
   * `IUnit` and through `Entity`'s `CScriptObject`) declares
   * `using WeakBase = IUnit;`, `UserUnit` (through `UserEntity`, `IUnit` and
   * `CScriptObject`) declares
   * `using WeakBase = UserEntity;`. A type derived from one of them inherits
   * the choice. (The declaration is the compile-time half of 4z0t's CRTP
   * `WeakObject<T>`)
   */
  template <class T>
  struct WeakBaseSelector
  {
    using type = T;
  };

  template <class T>
    requires requires { typename T::WeakBase; }
  struct WeakBaseSelector<T>
  {
    using type = typename T::WeakBase;
  };

  template <class T>
  using WeakBaseOf = typename WeakBaseSelector<T>::type;

  /**
   * `T` reaches its chain through a base: `T` is (or derives from) its
   * `WeakBaseOf<T>`, which has exactly one `WeakObject` base.
   */
  template <class T>
  concept ReferencedThroughWeakBase =
    std::derived_from<T, WeakBaseOf<T>> && std::convertible_to<WeakBaseOf<T>*, WeakObject*>;

  /**
   * `T` names a chain that is not a base with a pair of static hooks:
   * `WeakLinkHeadOf(T*) -> WeakObject*` (null for a null object) and its
   * inverse `FromWeakLinkHead(WeakObject*) -> T*`. `UserArmy` is the one
   * owner that needs them: its head is the member `mWeakRefs`.
   */
  template <class T>
  concept HasWeakLinkHeadHooks = requires(T* const object, WeakObject* const head) {
    { T::WeakLinkHeadOf(object) } -> std::same_as<WeakObject*>;
    { T::FromWeakLinkHead(head) } -> std::same_as<T*>;
  };

  /**
   * What a `WeakPtr<T>` may point at: an object whose chain is a `WeakObject`
   * base (`ReferencedThroughWeakBase`), or one that says where its chain is
   * (`HasWeakLinkHeadHooks`).
   *
   * `EncodeOwnerLinkSlot` and `DecodeOwnerObject`, the two members every
   * `T*`-facing operation goes through, assert it in their bodies. It cannot
   * constrain the class or the member declarations: `WeakPtr<T>` is routinely a
   * member while `T` is only forward-declared, and a constraint checked there
   * (an overload set that includes the hidden `operator==`, say) would be
   * evaluated, and cached as false, before `T` is complete. A body is only
   * instantiated where `T` is complete, which those two need anyway.
   */
  template <class T>
  concept WeakPtrTarget = HasWeakLinkHeadHooks<T> || ReferencedThroughWeakBase<T>;

  /**
   * Moho's intrusive weak pointer: an 8-byte node on a singly linked chain that
   * its owner keeps in a `WeakObject`.
   *
   * `ownerLinkSlot` is the address of that chain's head (the owner's
   * `WeakObject`, or null), and `nextInOwner` threads the chain. The owner never
   * learns who points at it: every node links itself onto the head as it gets a
   * target, splices itself back out as it drops it, and the owner blanks
   * whatever is still on the chain when it dies
   * (`WeakObject::DetachAllWeakReferences`).
   *
   * Everything below is built on two moves. The walk has no null test: a node
   * with a slot is always on the chain that slot heads.
   *
   * Both words live in the `WeakPtrNode` base; this template adds no data. The
   * chain operations stay members of the template, not of the base.
   */
  template <class T>
  struct WeakPtr : WeakPtrNode
  {
    inline static scfa::RType* sType = nullptr;

    WeakPtr() noexcept
      : WeakPtrNode()
    {}

    /**
     * Points at `object` and links onto the front of its weak chain. A member built this way in a constructor's
     * initialiser list is the "bind, then push-front with no prior unlink" every constructor used to spell out by hand.
     */
    explicit WeakPtr(
      T* const object
    ) noexcept
      : WeakPtrNode(EncodeOwnerLinkSlot(object))
    {
      LinkAtOwnerHead();
    }

    /**
     * Copy-constructs one weak node onto the *same* owner as `other` and inserts it at the head of that owner's
     * intrusive chain.
     */
    WeakPtr(
      const WeakPtr<T>& other
    ) noexcept
      : WeakPtrNode(other.ownerLinkSlot)
    {
      LinkAtOwnerHead();
    }

    /**
     * the incoming slot against the current one, unlinks this node from its present chain when they differ, then
     * relinks at the new owner's head -- i.e. exactly `ResetFromOwnerLinkSlot(other.ownerLinkSlot)`.
     */
    WeakPtr<T>& operator=(
      const WeakPtr<T>& other
    ) noexcept
    {
      ResetFromOwnerLinkSlot(other.ownerLinkSlot);
      return *this;
    }

    ~WeakPtr() noexcept;

    /**
     * The weak-chain head `object` is referenced through, null for a null object. An owner keeps that chain in its
     * `WeakObject` base, and this is the cast to it: the compiler supplies the base offset and the null guard.
     */
    [[nodiscard]] static WeakObject* EncodeOwnerLinkSlot(
      T* const object
    ) noexcept
    {
      static_assert(
        WeakPtrTarget<T>,
        "WeakPtr<T>: T needs one WeakObject base, a `using WeakBase` naming the base whose WeakObject it uses, or "
        "static WeakLinkHeadOf/FromWeakLinkHead hooks"
      );
      if constexpr (HasWeakLinkHeadHooks<T>) {
        return T::WeakLinkHeadOf(object);
      } else {
        return static_cast<WeakBaseOf<T>*>(object);
      }
    }

    /**
     * Decodes one weak owner-link slot back to the owning object pointer:
     * `slot ? slot - N : 0`, the downcast from the owner's `WeakObject`.
     */
    [[nodiscard]] static T* DecodeOwnerObject(
      WeakObject* const slot
    ) noexcept
    {
      static_assert(
        WeakPtrTarget<T>,
        "WeakPtr<T>: T needs one WeakObject base, a `using WeakBase` naming the base whose WeakObject it uses, or "
        "static WeakLinkHeadOf/FromWeakLinkHead hooks"
      );
      if constexpr (HasWeakLinkHeadHooks<T>) {
        return T::FromWeakLinkHead(slot);
      } else {
        return static_cast<T*>(static_cast<WeakBaseOf<T>*>(slot));
      }
    }

    /**
     * True while this node is on an owner's chain, i.e. points at something.
     */
    [[nodiscard]] bool HasValue() const noexcept
    {
      return ownerLinkSlot != nullptr;
    }

    /**
     * Returns the object this node refers to, or null once the owner has
     * detached its weak references.
     */
    [[nodiscard]] T* GetObjectPtr() const noexcept
    {
      return DecodeOwnerObject(ownerLinkSlot);
    }

    /**
     * True when this node refers to `object`. This is the comparison `std::find` makes when a `vector<WeakPtr<T>>` is
     * searched for a raw `T*`: `CUnitCommand::RemoveUnit` finds its own queue entry that way.
     */
    [[nodiscard]] friend bool operator==(
      const WeakPtr<T>& weak,
      const T* const object
    ) noexcept
    {
      return weak.GetObjectPtr() == object;
    }

    // There used to be a `GetObject()` alias for `GetObjectPtr()` here, behind
    // `#if !defined(GetObject)`. That guard protects the *declaration* and
    // nothing else: a translation unit that reaches this header before
    // <windows.h> gets the method declared, and then every later call site
    // expands through the GDI macro to `GetObjectW`/`GetObjectA` and fails to
    // compile. `CollisionBeamEntityLuaFunctionThunks.cpp` broke exactly that
    // way. `GetObjectPtr()` is the real accessor and has no such exposure, so
    // the alias is gone rather than re-guarded.

    /**
     * Drops the target: off the owner's chain, both words null. The same as
     * `Set(nullptr)`.
     */
    void UnlinkFromOwnerChain() noexcept
    {
      ResetFromOwnerLinkSlot(nullptr);
    }

    /**
     * The compiler emits this body once per instantiation and the linker leaves the copies distinct. Moves this node to
     * the chain `newOwnerLinkSlot` heads: nothing when that is already its chain.
     */
    void ResetFromOwnerLinkSlot(
      WeakObject* const newOwnerLinkSlot
    ) noexcept
    {
      if (newOwnerLinkSlot == ownerLinkSlot) {
        return;
      }

      UnlinkFromOwner();
      ownerLinkSlot = newOwnerLinkSlot;
      LinkAtOwnerHead();
    }

    /**
     * All three share `function_sha256` 5c93862d...: one 70-byte body,
     * emitted once per owner type.
     */
    void ResetFromObject(
      T* const object
    ) noexcept
    {
      ResetFromOwnerLinkSlot(EncodeOwnerLinkSlot(object));
    }

    void Set(
      T* const object
    ) noexcept
    {
      ResetFromObject(object);
    }

    /**
     * Added in our engine implementation: takes `count` nodes off the chain `chainSlot` heads in one walk, leaving both
     * words of each null. `isLeaving(node)` names them; the walk stops once all `count` are off.
     */
    template <class IsLeaving>
    static void SpliceOutOfChain(
      WeakObject* const chainSlot,
      std::size_t count,
      IsLeaving&& isLeaving
    ) noexcept
    {
      WeakPtrNode** cursor = &chainSlot->weakLinkHead_;
      while (count != 0 && *cursor != nullptr) {
        WeakPtrNode* const node = *cursor;
        if (isLeaving(node)) {
          *cursor = node->nextInOwner;
          node->ClearLinkState();
          --count;
        } else {
          cursor = &node->nextInOwner;
        }
      }
    }

  private:
    /**
     * The chain `ownerLinkSlot` heads: the owner's `WeakObject::weakLinkHead_`.
     * That member leads the `WeakObject`, so this is the slot address itself.
     */
    [[nodiscard]] WeakPtrNode** OwnerChainHead() const noexcept
    {
      return &ownerLinkSlot->weakLinkHead_;
    }

    /**
     * Pushes this node onto the front of the chain `ownerLinkSlot` heads, or sets `nextInOwner` to null when there is
     * none:
     */
    void LinkAtOwnerHead() noexcept
    {
      if (ownerLinkSlot == nullptr) {
        nextInOwner = nullptr;
        return;
      }

      MOHO_ASSERT_NOT_SIM_WORKER("WeakPtr owner-chain link");
      WeakPtrNode** const head = OwnerChainHead();
      nextInOwner = *head;
      *head = this;
    }

    /**
     * Splices this node out of the chain it is on and leaves its own two words alone (and all of `~WeakPtr`). The walk
     * stops at this node and nowhere else: there is no null test, because a node with a slot is on that slot's chain.
     */
    void UnlinkFromOwner() noexcept
    {
      if (ownerLinkSlot == nullptr) {
        return;
      }

      MOHO_ASSERT_NOT_SIM_WORKER("WeakPtr owner-chain link");
      WeakPtrNode** cursor = OwnerChainHead();
      while (*cursor != this) {
        cursor = &(*cursor)->nextInOwner;
      }
      *cursor = nextInOwner;
    }
  };

  // `WeakPtr<WeakObject>` stands for every `WeakPtr<T>`: the template adds no data to the node.

  /**
   * The same layout in pointer units, checked on x64 too.
   */
  static_assert(sizeof(WeakPtrNode) == 2 * sizeof(void*), "WeakPtrNode must be two pointers");
  static_assert(sizeof(WeakPtr<WeakObject>) == sizeof(WeakPtrNode), "WeakPtr<T> must add no data to WeakPtrNode");
  static_assert(offsetof(WeakPtr<WeakObject>, ownerLinkSlot) == 0, "WeakPtr<T>::ownerLinkSlot must lead the node");
  static_assert(
    offsetof(WeakPtr<WeakObject>, nextInOwner) == sizeof(void*),
    "WeakPtr<T>::nextInOwner must follow ownerLinkSlot"
  );
  static_assert(std::is_standard_layout_v<WeakPtr<WeakObject>>, "WeakPtr<T> must stay standard layout");

  /**
   * Unlinks this node from its owner's intrusive weak-link chain. The node's own storage is left untouched.
   */
  template <class T>
  inline WeakPtr<T>::~WeakPtr() noexcept
  {
    UnlinkFromOwner();
  }

  inline void WeakObject::DetachAllWeakReferences() noexcept
  {
    while (weakLinkHead_ != nullptr) {
      WeakPtrNode* const node = weakLinkHead_;
      weakLinkHead_ = node->nextInOwner;
      node->ownerLinkSlot = nullptr;
      node->nextInOwner = nullptr;
    }
  }

  inline WeakObject::~WeakObject() noexcept
  {
    DetachAllWeakReferences();
  }

} // namespace moho

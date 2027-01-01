// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <iterator>
#include <new>
#include <stdexcept>
#include <type_traits>
#include <utility>

#include "legacy/containers/SlabAllocator.h"

// rb_tree has two empty bases (comparator and allocator). The MSVC ABI gives every empty base after the
// first its own storage unless the class is marked empty_bases, which would add 4 bytes to every set and
// map on 32-bit Windows; the Itanium ABI (Linux, macOS) lays both out at offset 0 without it.
#if defined(__has_declspec_attribute)
#if __has_declspec_attribute(empty_bases)
#define FA_RB_TREE_EMPTY_BASES __declspec(empty_bases)
#endif
#endif
#ifndef FA_RB_TREE_EMPTY_BASES
#define FA_RB_TREE_EMPTY_BASES
#endif

/**
 * \file RbTree.h
 * \brief The owning red-black tree behind `fa::set`, `fa::multiset`, `fa::map` and `fa::multimap`.
 *
 * A tree is a header (links without a value, on the heap, so `end()` keeps its address when the tree object
 * moves) plus an element count. The header's parent link is the root, its `left` the smallest node and its
 * `right` the largest; `end()` is the header. A node's links lie in front of its value, a missing child is
 * null, and every node points at the next one in key order, so a lookup step and a walk step each read one
 * node. An iterator is one pointer.
 */
namespace fa
{
  namespace detail
  {
    /**
     * The links of one node, and all there is of a header. `next` is the node behind this one in key order: the
     * header for the largest node, and the header itself for the header, so stepping forward from `end()` stays there.
     */
    struct rb_links
    {
      rb_links* next;
      /**
       * The parent (the header for the root, the root for the header) with the colour in bit 0: set means black.
       */
      std::uintptr_t parentAndColor;
      rb_links* left;
      rb_links* right;

      [[nodiscard]] rb_links* parent() const noexcept
      {
        return reinterpret_cast<rb_links*>(parentAndColor & ~std::uintptr_t{1});
      }
      void set_parent(
        rb_links* const p
      ) noexcept
      {
        parentAndColor = reinterpret_cast<std::uintptr_t>(p) | (parentAndColor & std::uintptr_t{1});
      }

      [[nodiscard]] bool is_black() const noexcept
      {
        return (parentAndColor & std::uintptr_t{1}) != 0;
      }
      void set_black() noexcept
      {
        parentAndColor |= std::uintptr_t{1};
      }
      void set_red() noexcept
      {
        parentAndColor &= ~std::uintptr_t{1};
      }
      /**
       * Gives this node the colour of `other`.
       */
      void set_color_of(
        const rb_links* const other
      ) noexcept
      {
        parentAndColor = (parentAndColor & ~std::uintptr_t{1}) | (other->parentAndColor & std::uintptr_t{1});
      }

      /**
       * True for a header: the only links whose `next` is themselves.
       */
      [[nodiscard]] bool is_header() const noexcept
      {
        return next == this;
      }
    };

    static_assert(alignof(rb_links) >= 2, "bit 0 of a node's address holds the colour");

    /**
     * One tree node: the links, then the value.
     */
    template <class V>
    struct rb_node : rb_links
    {
      V value;
    };

    /**
     * True for a red node; a missing child counts as black.
     */
    [[nodiscard]] inline bool rb_is_red(
      const rb_links* const n
    ) noexcept
    {
      return n != nullptr && !n->is_black();
    }

    /**
     * Rightmost (largest) node of the subtree rooted at `n`.
     */
    [[nodiscard]] inline rb_links* rb_max(
      rb_links* n
    ) noexcept
    {
      while (n->right != nullptr) {
        n = n->right;
      }
      return n;
    }

    /**
     * The node before `n` in key order: the largest node from the header, and the header from the smallest node.
     */
    [[nodiscard]] inline rb_links* rb_prev(
      rb_links* n
    ) noexcept
    {
      if (n->is_header()) {
        return n->right;
      }

      if (n->left != nullptr) {
        return rb_max(n->left);
      }

      rb_links* ancestor = n->parent();
      while (!ancestor->is_header() && n == ancestor->left) {
        n = ancestor;
        ancestor = ancestor->parent();
      }
      return ancestor;
    }

    /**
     * Lifts `n`'s right child into `n`'s place.
     */
    inline void rb_rotate_left(
      rb_links* const head,
      rb_links* const n
    ) noexcept
    {
      rb_links* const pivot = n->right;
      n->right = pivot->left;
      if (pivot->left != nullptr) {
        pivot->left->set_parent(n);
      }
      rb_links* const above = n->parent();
      pivot->set_parent(above);

      if (above == head) {
        head->set_parent(pivot);
      } else if (n == above->left) {
        above->left = pivot;
      } else {
        above->right = pivot;
      }

      pivot->left = n;
      n->set_parent(pivot);
    }

    /**
     * Lifts `n`'s left child into `n`'s place.
     */
    inline void rb_rotate_right(
      rb_links* const head,
      rb_links* const n
    ) noexcept
    {
      rb_links* const pivot = n->left;
      n->left = pivot->right;
      if (pivot->right != nullptr) {
        pivot->right->set_parent(n);
      }
      rb_links* const above = n->parent();
      pivot->set_parent(above);

      if (above == head) {
        head->set_parent(pivot);
      } else if (n == above->right) {
        above->right = pivot;
      } else {
        above->left = pivot;
      }

      pivot->right = n;
      n->set_parent(pivot);
    }

    /**
     * Links `fresh` under `where` (the header for an empty tree) on the given side and restores the red-black rules.
     * `before` is the node in front of `fresh` in key order, null when `fresh` becomes the smallest; it is read only
     * for a left link, as a right link's is `where`.
     */
    inline void rb_link(
      rb_links* const head,
      rb_links* const where,
      const bool addLeft,
      rb_links* const before,
      rb_links* const fresh
    ) noexcept
    {
      fresh->left = nullptr;
      fresh->right = nullptr;
      fresh->parentAndColor = reinterpret_cast<std::uintptr_t>(where); // red

      if (where == head) {
        head->set_parent(fresh);
        head->left = fresh;
        head->right = fresh;
        fresh->next = head;
      } else if (addLeft) {
        where->left = fresh;
        fresh->next = where;
        if (before != nullptr) {
          before->next = fresh;
        } else {
          head->left = fresh;
        }
      } else {
        where->right = fresh;
        fresh->next = where->next;
        where->next = fresh;
        if (fresh->next == head) {
          head->right = fresh;
        }
      }

      for (rb_links* n = fresh;;) {
        rb_links* const parent = n->parent();
        if (parent->is_black()) {
          break; // the header is black, so this also ends at the root
        }
        rb_links* const grand = parent->parent();

        if (parent == grand->left) {
          rb_links* const uncle = grand->right;
          if (rb_is_red(uncle)) {
            parent->set_black();
            uncle->set_black();
            grand->set_red();
            n = grand;
          } else {
            if (n == parent->right) {
              n = parent;
              rb_rotate_left(head, n);
            }
            n->parent()->set_black();
            n->parent()->parent()->set_red();
            rb_rotate_right(head, n->parent()->parent());
          }
        } else {
          rb_links* const uncle = grand->left;
          if (rb_is_red(uncle)) {
            parent->set_black();
            uncle->set_black();
            grand->set_red();
            n = grand;
          } else {
            if (n == parent->left) {
              n = parent;
              rb_rotate_right(head, n);
            }
            n->parent()->set_black();
            n->parent()->parent()->set_red();
            rb_rotate_left(head, n->parent()->parent());
          }
        }
      }

      head->parent()->set_black();
    }

    /**
     * Restores the black heights after a black node was unlinked from under `fixParent`; `fix` took its place.
     */
    inline void rb_erase_fixup(
      rb_links* const head,
      rb_links* fix,
      rb_links* fixParent
    ) noexcept
    {
      while (fix != head->parent() && !rb_is_red(fix)) {
        if (fix == fixParent->left) {
          rb_links* sibling = fixParent->right;
          if (rb_is_red(sibling)) {
            sibling->set_black();
            fixParent->set_red();
            rb_rotate_left(head, fixParent);
            sibling = fixParent->right;
          }

          if (sibling == nullptr) {
            fix = fixParent;
          } else if (!rb_is_red(sibling->left) && !rb_is_red(sibling->right)) {
            sibling->set_red();
            fix = fixParent;
          } else {
            if (!rb_is_red(sibling->right)) {
              sibling->left->set_black();
              sibling->set_red();
              rb_rotate_right(head, sibling);
              sibling = fixParent->right;
            }
            sibling->set_color_of(fixParent);
            fixParent->set_black();
            sibling->right->set_black();
            rb_rotate_left(head, fixParent);
            return; // black heights match again; the root is still black
          }
        } else {
          rb_links* sibling = fixParent->left;
          if (rb_is_red(sibling)) {
            sibling->set_black();
            fixParent->set_red();
            rb_rotate_right(head, fixParent);
            sibling = fixParent->left;
          }

          if (sibling == nullptr) {
            fix = fixParent;
          } else if (!rb_is_red(sibling->right) && !rb_is_red(sibling->left)) {
            sibling->set_red();
            fix = fixParent;
          } else {
            if (!rb_is_red(sibling->left)) {
              sibling->right->set_black();
              sibling->set_red();
              rb_rotate_left(head, sibling);
              sibling = fixParent->left;
            }
            sibling->set_color_of(fixParent);
            fixParent->set_black();
            sibling->left->set_black();
            rb_rotate_right(head, fixParent);
            return;
          }
        }
        fixParent = fix->parent();
      }

      if (fix != nullptr) {
        fix->set_black();
      }
    }

    /**
     * Unlinks `erased` (never the header) from the tree under `head` and restores the red-black rules. Every other
     * node keeps its address: a node with two children is replaced by relinking the node behind it.
     */
    inline void rb_unlink(
      rb_links* const head,
      rb_links* const erased
    ) noexcept
    {
      rb_links* const next = erased->next;

      // The order links and the header's smallest and largest, while the tree links are still whole.
      if (head->left == erased) {
        head->left = next;
        if (head->right == erased) {
          head->right = head;
        }
      } else {
        rb_links* const before = rb_prev(erased);
        before->next = next;
        if (head->right == erased) {
          head->right = before;
        }
      }

      rb_links* lifted = erased;
      rb_links* fix = nullptr;
      rb_links* fixParent = nullptr;

      if (erased->left == nullptr) {
        fix = erased->right;
      } else if (erased->right == nullptr) {
        fix = erased->left;
      } else {
        lifted = next; // the smallest node of the right subtree
        fix = lifted->right;
      }

      bool unlinkedBlack = false;
      if (lifted == erased) {
        // At most one subtree: it takes the erased node's place.
        unlinkedBlack = erased->is_black();
        fixParent = erased->parent();
        if (fix != nullptr) {
          fix->set_parent(fixParent);
        }

        if (fixParent == head) {
          head->set_parent(fix);
        } else if (fixParent->left == erased) {
          fixParent->left = fix;
        } else {
          fixParent->right = fix;
        }
      } else {
        // Two subtrees: `lifted` takes the erased node's place and colour, and its own place is what goes.
        unlinkedBlack = lifted->is_black();
        erased->left->set_parent(lifted);
        lifted->left = erased->left;

        if (lifted == erased->right) {
          fixParent = lifted;
        } else {
          fixParent = lifted->parent();
          if (fix != nullptr) {
            fix->set_parent(fixParent);
          }
          fixParent->left = fix;
          lifted->right = erased->right;
          erased->right->set_parent(lifted);
        }

        rb_links* const above = erased->parent();
        if (above == head) {
          head->set_parent(lifted);
        } else if (above->left == erased) {
          above->left = lifted;
        } else {
          above->right = lifted;
        }

        lifted->parentAndColor = erased->parentAndColor;
      }

      if (unlinkedBlack) {
        rb_erase_fixup(head, fix, fixParent);
      }
    }

    /**
     * True when `Less` on `Key` is the built-in `<` of an integer, an enumeration or a pointer: a strict total order
     * without effects, so a tree of unique keys may answer with one search what takes two in general.
     */
    template <class Less, class Key>
    inline constexpr bool rb_is_builtin_order = false;

    template <class Key>
      requires(std::is_integral_v<Key> || std::is_enum_v<Key> || std::is_pointer_v<Key>)
    inline constexpr bool rb_is_builtin_order<std::less<Key>, Key> = true;

// Links and nodes above have their natural alignment. From here on members align to 4 bytes at most, which keeps a
// 64-bit tree object at a pointer, a count and its allocator without padding.
#pragma pack(push, 4)

    /**
     * Holds the key comparator; an empty comparator is a base class and takes no room.
     */
    template <class Compare, bool = std::is_empty_v<Compare> && !std::is_final_v<Compare>>
    class rb_compare_carrier;

    /**
     * Public inheritance: a private base would make comp() unusable when Compare is a private nested type of the
     * owning class (CD3DTextureBatcher::TextureAtlasEntryLess).
     */
    template <class Compare>
    class rb_compare_carrier<Compare, true> : public Compare
    {
    public:
      rb_compare_carrier() = default;
      explicit rb_compare_carrier(
        const Compare& c
      )
        : Compare(c)
      {}

      [[nodiscard]] const Compare& comp() const noexcept
      {
        return *this;
      }
      [[nodiscard]] Compare& comp() noexcept
      {
        return *this;
      }
    };

    template <class Compare>
    class rb_compare_carrier<Compare, false>
    {
    public:
      rb_compare_carrier() = default;
      explicit rb_compare_carrier(
        const Compare& c
      )
        : comp_(c)
      {}

      [[nodiscard]] const Compare& comp() const noexcept
      {
        return comp_;
      }
      [[nodiscard]] Compare& comp() noexcept
      {
        return comp_;
      }

    private:
      Compare comp_{};
    };

    /**
     * Holds the node allocator the same way.
     */
    template <class Alloc, bool = std::is_empty_v<Alloc> && !std::is_final_v<Alloc>>
    class rb_alloc_carrier;

    template <class Alloc>
    class rb_alloc_carrier<Alloc, true> : public Alloc
    {
    public:
      rb_alloc_carrier() = default;
      explicit rb_alloc_carrier(
        const Alloc& a
      )
        : Alloc(a)
      {}

      [[nodiscard]] const Alloc& alloc() const noexcept
      {
        return *this;
      }
      [[nodiscard]] Alloc& alloc() noexcept
      {
        return *this;
      }

      void swap_alloc(
        rb_alloc_carrier& other
      ) noexcept
      {
        std::swap(static_cast<Alloc&>(*this), static_cast<Alloc&>(other));
      }
    };

    template <class Alloc>
    class rb_alloc_carrier<Alloc, false>
    {
    public:
      rb_alloc_carrier() = default;
      explicit rb_alloc_carrier(
        const Alloc& a
      )
        : alloc_(a)
      {}

      [[nodiscard]] const Alloc& alloc() const noexcept
      {
        return alloc_;
      }
      [[nodiscard]] Alloc& alloc() noexcept
      {
        return alloc_;
      }

      void swap_alloc(
        rb_alloc_carrier& other
      ) noexcept
      {
        std::swap(alloc_, other.alloc_);
      }

    private:
      Alloc alloc_{};
    };

    /**
     * Bidirectional iterator over a tree: one pointer, to a node's links or to the header.
     */
    template <class Traits, bool IsConst>
    class rb_iterator
    {
    public:
      using iterator_category = std::bidirectional_iterator_tag;
      using value_type = typename Traits::value_type;
      using difference_type = std::ptrdiff_t;
      using node_type = rb_node<value_type>;
      using reference = std::conditional_t<IsConst, const value_type&, value_type&>;
      using pointer = std::conditional_t<IsConst, const value_type*, value_type*>;

      rb_iterator() noexcept = default;
      explicit rb_iterator(
        rb_links* const n
      ) noexcept
        : node_(n)
      {}

      /**
       * Implicit non-const to const conversion, as in the standard containers.
       */
      template <bool OtherConst>
        requires(IsConst && !OtherConst)
      rb_iterator(
        const rb_iterator<Traits, OtherConst>& other
      ) noexcept
        : node_(other.links())
      {}

      [[nodiscard]] reference operator*() const noexcept
      {
        assert(node_ != nullptr && !node_->is_header() && "fa tree iterator: dereferencing end()");
        return static_cast<node_type*>(node_)->value;
      }
      [[nodiscard]] pointer operator->() const noexcept
      {
        return std::addressof(**this);
      }

      /**
       * Steps to the next node, where `++end()` stays, and asks the cache for the nodes a walk reads after it: the
       * one behind it, and its right child and its parent, which come later.
       */
      rb_iterator& operator++() noexcept
      {
        // The first 64 bytes of a node, or all of a smaller one, can lie on two cache lines.
        constexpr std::size_t lastByte = (sizeof(node_type) < 64u ? sizeof(node_type) : 64u) - 1u;
        node_ = node_->next;
        const rb_links* const behind = node_->next;
        __builtin_prefetch(behind);
        __builtin_prefetch(reinterpret_cast<const char*>(behind) + lastByte);
        // With `next` alone each step waits for the one before, which is slower than stepping through the tree.
        __builtin_prefetch(node_->right);
        __builtin_prefetch(node_->parent());
        return *this;
      }
      rb_iterator operator++(
        int
      ) noexcept
      {
        const rb_iterator copy = *this;
        ++*this;
        return copy;
      }

      rb_iterator& operator--() noexcept
      {
        node_ = rb_prev(node_);
        return *this;
      }
      rb_iterator operator--(
        int
      ) noexcept
      {
        const rb_iterator copy = *this;
        --*this;
        return copy;
      }

      /**
       * The node this iterator stands on; not to be read through for `end()`, which has no value.
       */
      [[nodiscard]] node_type* node() const noexcept
      {
        return static_cast<node_type*>(node_);
      }
      [[nodiscard]] rb_links* links() const noexcept
      {
        return node_;
      }

      template <bool OtherConst>
      [[nodiscard]] bool operator==(
        const rb_iterator<Traits, OtherConst>& other
      ) const noexcept
      {
        return node_ == other.links();
      }
      template <bool OtherConst>
      [[nodiscard]] bool operator!=(
        const rb_iterator<Traits, OtherConst>& other
      ) const noexcept
      {
        return node_ != other.links();
      }

    private:
      rb_links* node_ = nullptr;
    };

    /**
     * `fa::set` traits: the key is the stored value.
     */
    template <class Key, class Less = std::less<Key>, class Alloc = default_rb_allocator<Key>>
    struct rb_set_traits
    {
      using key_type = Key;
      using value_type = Key;
      using key_compare = Less;
      using allocator_type = Alloc;

      [[nodiscard]] static const key_type& key_of(
        const value_type& v
      ) noexcept
      {
        return v;
      }
    };

    /**
     * `fa::map` traits: the key is `value_type::first`.
     */
    template <
      class Key,
      class T,
      class Less = std::less<Key>,
      class Alloc = default_rb_allocator<std::pair<const Key, T>>>
    struct rb_map_traits
    {
      using key_type = Key;
      using mapped_type = T;
      using value_type = std::pair<const Key, T>;
      using key_compare = Less;
      using allocator_type = Alloc;

      [[nodiscard]] static const key_type& key_of(
        const value_type& v
      ) noexcept
      {
        return v.first;
      }
    };

    /**
     * The tree: a pointer to the header and the element count; the comparator and an empty allocator take no
     * room. 64-bit trees also carry a `local_slab_allocator` (SlabAllocator.h) as a base.
     */
    template <class Traits, class Allocator = typename Traits::allocator_type>
    class FA_RB_TREE_EMPTY_BASES rb_tree :
      private rb_compare_carrier<typename Traits::key_compare>,
      private rb_alloc_carrier<
        typename std::allocator_traits<Allocator>::template rebind_alloc<rb_node<typename Traits::value_type>>>
    {
      using carrier = rb_compare_carrier<typename Traits::key_compare>;

    public:
      using key_type = typename Traits::key_type;
      using value_type = typename Traits::value_type;
      using key_compare = typename Traits::key_compare;
      using allocator_type = Allocator;
      using size_type = std::uint32_t;
      using difference_type = std::ptrdiff_t;
      using node_type = rb_node<value_type>;
      using node_allocator_type = typename std::allocator_traits<allocator_type>::template rebind_alloc<node_type>;
      using alloc_carrier = rb_alloc_carrier<node_allocator_type>;
      using iterator = rb_iterator<Traits, false>;
      using const_iterator = rb_iterator<Traits, true>;

      /**
       * Whether the `*_unique` lookups and `find_or_emplace` may search once (`rb_is_builtin_order`).
       */
      static constexpr bool one_search = rb_is_builtin_order<key_compare, key_type>;

      // ---- lifetime ----------------------------------------------------

      /**
       * An empty tree: buys the header.
       */
      rb_tree()
        : head_(buy_head())
        , size_(0)
      {}

      explicit rb_tree(
        const key_compare& comp
      )
        : carrier(comp)
        , head_(buy_head())
        , size_(0)
      {}

      explicit rb_tree(
        const allocator_type& a
      )
        : alloc_carrier(node_allocator_type(a))
        , head_(buy_head())
        , size_(0)
      {}

      rb_tree(
        const key_compare& comp,
        const allocator_type& a
      )
        : carrier(comp)
        , alloc_carrier(node_allocator_type(a))
        , head_(buy_head())
        , size_(0)
      {}

      /**
       * Copies the source's values in its order, each linked behind the largest node so far: the copy's shape is that
       * of ascending inserts, which can differ from the source's.
       */
      rb_tree(
        const rb_tree& other
      )
        : carrier(static_cast<const carrier&>(other))
        , alloc_carrier(
            std::allocator_traits<node_allocator_type>::select_on_container_copy_construction(other.alloc())
          )
        , head_(buy_head())
        , size_(0)
      {
        try {
          copy_from(other);
        } catch (...) {
          clear();
          free_head(head_);
          head_ = nullptr;
          throw;
        }
      }

      rb_tree(
        const rb_tree& other,
        const allocator_type& a
      )
        : carrier(static_cast<const carrier&>(other))
        , alloc_carrier(node_allocator_type(a))
        , head_(buy_head())
        , size_(0)
      {
        try {
          copy_from(other);
        } catch (...) {
          clear();
          free_head(head_);
          head_ = nullptr;
          throw;
        }
      }

      rb_tree& operator=(
        const rb_tree& other
      )
      {
        if (this != &other) {
          clear();
          static_cast<carrier&>(*this) = static_cast<const carrier&>(other);
          if constexpr (std::allocator_traits<node_allocator_type>::propagate_on_container_copy_assignment::value) {
            if (this->alloc() != other.alloc()) {
              static_cast<alloc_carrier&>(*this) = static_cast<const alloc_carrier&>(other);
            }
          }
          copy_from(other);
        }
        return *this;
      }

      rb_tree(
        rb_tree&& other
      ) noexcept
        : carrier(static_cast<carrier&&>(other))
        , alloc_carrier(static_cast<alloc_carrier&&>(other))
        , head_(nullptr)
        , size_(0)
      {
        adopt_from(other);
      }

      rb_tree(
        rb_tree&& other,
        const allocator_type& a
      )
        : carrier(static_cast<carrier&&>(other))
        , alloc_carrier(node_allocator_type(a))
        , head_(nullptr)
        , size_(0)
      {
        if (this->alloc() == other.alloc()) {
          adopt_from(other);
        } else {
          head_ = buy_head();
          copy_from(other);
          other.clear();
        }
      }

      rb_tree& operator=(
        rb_tree&& other
      ) noexcept
      {
        if (this != &other) {
          clear();
          free_head(head_);
          static_cast<carrier&>(*this) = static_cast<carrier&&>(other);
          if constexpr (std::allocator_traits<node_allocator_type>::propagate_on_container_move_assignment::value) {
            static_cast<alloc_carrier&>(*this) = static_cast<alloc_carrier&&>(other);
          }
          adopt_from(other);
        }
        return *this;
      }

      /**
       * Destroys every element, largest key first, then frees the header.
       */
      ~rb_tree()
      {
        clear();
        free_head(head_);
        head_ = nullptr;
      }

      // ---- observers ---------------------------------------------------

      [[nodiscard]] const key_compare& key_comp() const noexcept
      {
        return this->comp();
      }

      /**
       * The header, which is `end()`.
       */
      [[nodiscard]] rb_links* header() const noexcept
      {
        return head_;
      }
      /**
       * The root node, null in an empty tree.
       */
      [[nodiscard]] rb_links* root() const noexcept
      {
        return head_->parent();
      }
      /**
       * The smallest node, the header in an empty tree.
       */
      [[nodiscard]] rb_links* leftmost() const noexcept
      {
        return head_->left;
      }
      /**
       * The largest node, the header in an empty tree.
       */
      [[nodiscard]] rb_links* rightmost() const noexcept
      {
        return head_->right;
      }

      [[nodiscard]] size_type size() const noexcept
      {
        return size_;
      }
      [[nodiscard]] bool empty() const noexcept
      {
        return size_ == 0;
      }

      /**
       * Most elements a tree may hold: the values that fit 32 bits of bytes.
       */
      [[nodiscard]] static constexpr size_type max_size() noexcept
      {
        constexpr std::uint32_t count = 0xFFFFFFFFu / sizeof(value_type);
        return count != 0u ? count : 1u;
      }

      // ---- lookup ------------------------------------------------------

      /**
       * First node whose key does not order before `k`, or the header.
       */
      [[nodiscard]] rb_links* lower_bound_node(
        const key_type& k
      ) const
      {
        rb_links* found = head_;
        for (rb_links* n = root(); n != nullptr;) {
          if (this->comp()(key_at(n), k)) {
            n = n->right;
          } else {
            found = n;
            n = n->left;
          }
        }
        return found;
      }

      /**
       * First node whose key orders after `k`, or the header.
       */
      [[nodiscard]] rb_links* upper_bound_node(
        const key_type& k
      ) const
      {
        rb_links* found = head_;
        for (rb_links* n = root(); n != nullptr;) {
          if (this->comp()(k, key_at(n))) {
            found = n;
            n = n->left;
          } else {
            n = n->right;
          }
        }
        return found;
      }

      [[nodiscard]] std::pair<rb_links*, rb_links*> equal_range(
        const key_type& k
      ) const
      {
        return {lower_bound_node(k), upper_bound_node(k)};
      }

      [[nodiscard]] size_type count(
        const key_type& k
      ) const
      {
        const std::pair<rb_links*, rb_links*> range = equal_range(k);
        size_type result = 0;
        for (rb_links* n = range.first; n != range.second; n = n->next) {
          ++result;
        }
        return result;
      }

      /**
       * `equal_range` for a tree of unique keys.
       */
      [[nodiscard]] std::pair<rb_links*, rb_links*> equal_range_unique(
        const key_type& k
      ) const
      {
        if constexpr (one_search) {
          rb_links* const found = lower_bound_node(k);
          if (found == head_ || this->comp()(k, key_at(found))) {
            return {found, found};
          }
          return {found, found->next};
        } else {
          return equal_range(k);
        }
      }

      /**
       * `count` for a tree of unique keys.
       */
      [[nodiscard]] size_type count_unique(
        const key_type& k
      ) const
      {
        if constexpr (one_search) {
          return find_node(k) != head_ ? 1u : 0u;
        } else {
          return count(k);
        }
      }

      /**
       * Node holding `k` (the first of equal keys), or the header when absent.
       */
      [[nodiscard]] rb_links* find_node(
        const key_type& k
      ) const
      {
        rb_links* const found = lower_bound_node(k);
        if (found == head_ || this->comp()(k, key_at(found))) {
          return head_;
        }
        return found;
      }

      // ---- modifiers ---------------------------------------------------

      /**
       * Inserts `v` behind every equal key, so equal keys stay in insertion order.
       */
      node_type* insert_equal(
        const value_type& v
      )
      {
        rb_links* where = head_;
        rb_links* before = nullptr;
        bool addLeft = true;
        for (rb_links* n = root(); n != nullptr;) {
          where = n;
          addLeft = this->comp()(Traits::key_of(v), key_at(n));
          if (addLeft) {
            n = n->left;
          } else {
            before = n;
            n = n->right;
          }
        }

        return insert_at(addLeft, where, before, v);
      }

      /**
       * Inserts `v` unless its key is present; then answers with the node that holds the key and `false`.
       */
      std::pair<node_type*, bool> insert_unique(
        const value_type& v
      )
      {
        rb_links* where = head_;
        rb_links* before = nullptr;
        bool addLeft = true;
        for (rb_links* n = root(); n != nullptr;) {
          where = n;
          addLeft = this->comp()(Traits::key_of(v), key_at(n));
          if (addLeft) {
            n = n->left;
          } else {
            before = n;
            n = n->right;
          }
        }

        // `before` is the last node that does not order after `v`: the only one that can hold its key.
        if (before != nullptr && !this->comp()(key_at(before), Traits::key_of(v))) {
          return {static_cast<node_type*>(before), false};
        }
        return {insert_at(addLeft, where, before, v), true};
      }

      /**
       * Unique insert that tries the gap at `hint` first and falls back to `insert_unique` when `v` does not belong
       * there.
       */
      node_type* insert_hint(
        const_iterator hint,
        const value_type& v
      )
      {
        if (size_ == 0) {
          return insert_at(true, head_, nullptr, v);
        }

        rb_links* const at = hint.links();
        if (at == leftmost()) {
          if (this->comp()(Traits::key_of(v), key_at(at))) {
            return insert_at(true, at, nullptr, v);
          }
        } else if (at->is_header()) {
          if (this->comp()(key_at(rightmost()), Traits::key_of(v))) {
            return insert_at(false, rightmost(), nullptr, v);
          }
        } else if (this->comp()(Traits::key_of(v), key_at(at))) {
          rb_links* const before = rb_prev(at);
          if (this->comp()(key_at(before), Traits::key_of(v))) {
            return before->right == nullptr ? insert_at(false, before, nullptr, v) : insert_at(true, at, before, v);
          }
        } else if (this->comp()(key_at(at), Traits::key_of(v))) {
          rb_links* const after = at->next;
          if (after == head_ || this->comp()(Traits::key_of(v), key_at(after))) {
            return at->right == nullptr ? insert_at(false, at, nullptr, v) : insert_at(true, after, at, v);
          }
        }

        return insert_unique(v).first;
      }

      /**
       * The hinted insert of the multi containers: an equal key may go on either side of the hint.
       */
      node_type* insert_hint_equal(
        const_iterator hint,
        const value_type& v
      )
      {
        if (size_ == 0) {
          return insert_at(true, head_, nullptr, v);
        }

        rb_links* const at = hint.links();
        if (at == leftmost()) {
          if (!this->comp()(key_at(at), Traits::key_of(v))) {
            return insert_at(true, at, nullptr, v);
          }
        } else if (at->is_header()) {
          if (!this->comp()(Traits::key_of(v), key_at(rightmost()))) {
            return insert_at(false, rightmost(), nullptr, v);
          }
        } else {
          if (!this->comp()(key_at(at), Traits::key_of(v))) {
            rb_links* const before = rb_prev(at);
            if (!this->comp()(Traits::key_of(v), key_at(before))) {
              return before->right == nullptr ? insert_at(false, before, nullptr, v) : insert_at(true, at, before, v);
            }
          }

          if (!this->comp()(Traits::key_of(v), key_at(at))) {
            rb_links* const after = at->next;
            if (after == head_ || !this->comp()(key_at(after), Traits::key_of(v))) {
              return at->right == nullptr ? insert_at(false, at, nullptr, v) : insert_at(true, after, at, v);
            }
          }
        }

        return insert_equal(v);
      }

      /**
       * Unique emplace. The value is built in a fresh node before the search, as its key is only reachable through the
       * value, and the node is freed again when the key is present.
       */
      template <class... Args>
      std::pair<node_type*, bool> emplace_unique(
        Args&&... args
      )
      {
        node_type* const fresh = buy_node(std::forward<Args>(args)...);
        const key_type& k = Traits::key_of(fresh->value);

        rb_links* where = head_;
        rb_links* before = nullptr;
        bool addLeft = true;
        for (rb_links* n = root(); n != nullptr;) {
          where = n;
          addLeft = this->comp()(k, key_at(n));
          if (addLeft) {
            n = n->left;
          } else {
            before = n;
            n = n->right;
          }
        }

        if (before != nullptr && !this->comp()(key_at(before), k)) {
          free_node(fresh);
          return {static_cast<node_type*>(before), false};
        }

        if (max_size() - 1u <= size_) {
          free_node(fresh);
          throw_too_long();
        }
        ++size_;
        rb_link(head_, where, addLeft, before, fresh);
        return {fresh, true};
      }

      /**
       * The node that holds `k` and `false`, or a new node at the place of `k` and `true`; its value is built from
       * `valueArgs`, which must give it the key `k`. Only for a tree of unique keys with `one_search`.
       */
      template <class... ValueArgs>
      std::pair<node_type*, bool> find_or_emplace(
        const key_type& k,
        ValueArgs&&... valueArgs
      )
      {
        static_assert(one_search, "the search here stands for the lower bound and the hinted insert only then");
        rb_links* found = head_;
        rb_links* before = nullptr;
        for (rb_links* n = root(); n != nullptr;) {
          if (this->comp()(key_at(n), k)) {
            before = n;
            n = n->right;
          } else {
            found = n;
            n = n->left;
          }
        }

        if (found != head_ && !this->comp()(k, key_at(found))) {
          return {static_cast<node_type*>(found), false};
        }

        // `k` belongs between `before` and `found`, and that gap has one free link: the left one of `found` or the
        // right one of `before`.
        if (found != head_ && found->left == nullptr) {
          return {insert_at(true, found, before, std::forward<ValueArgs>(valueArgs)...), true};
        }
        rb_links* const where = before != nullptr ? before : head_;
        return {insert_at(false, where, nullptr, std::forward<ValueArgs>(valueArgs)...), true};
      }

      /**
       * Unlinks and destroys `erased` and returns the node behind it; throws `std::out_of_range` for the header.
       * Every other node keeps its address.
       */
      rb_links* erase_node(
        rb_links* const erased
      )
      {
        assert(erased != nullptr && "fa tree: erasing a null node");
        if (erased->is_header()) {
          throw std::out_of_range("bad iterator for map/set<T>");
        }

        rb_links* const next = erased->next;
        rb_unlink(head_, erased);
        free_node(static_cast<node_type*>(erased));
        if (size_ > 0) {
          --size_;
        }
        return next;
      }

      /**
       * Erases `[first, last)` in ascending order and returns `last`; the whole tree goes through `clear()`.
       */
      rb_links* erase_range(
        rb_links* first,
        rb_links* const last
      )
      {
        if (first == leftmost() && last == head_) {
          clear();
          return head_;
        }

        while (first != last) {
          first = erase_node(first);
        }
        return first;
      }

      /**
       * Erases every element equal to `k` and returns how many there were.
       */
      size_type erase(
        const key_type& k
      )
      {
        const std::pair<rb_links*, rb_links*> range = equal_range(k);
        size_type count = 0;
        for (rb_links* n = range.first; n != range.second; n = n->next) {
          ++count;
        }
        (void)erase_range(range.first, range.second);
        return count;
      }

      /**
       * `erase` by key for a tree of unique keys.
       */
      size_type erase_unique(
        const key_type& k
      )
      {
        if constexpr (one_search) {
          rb_links* const found = find_node(k);
          if (found == head_) {
            return 0;
          }
          (void)erase_node(found);
          return 1;
        } else {
          return erase(k);
        }
      }

      /**
       * Destroys every element, largest key first, and leaves the tree empty.
       */
      void clear() noexcept
      {
        destroy_subtree(root());
        reset_head(head_);
        size_ = 0;
      }

      void swap(
        rb_tree& other
      ) noexcept
      {
        if (this == &other) {
          return;
        }
        std::swap(static_cast<carrier&>(*this), static_cast<carrier&>(other));
        if constexpr (std::allocator_traits<node_allocator_type>::propagate_on_container_swap::value) {
          this->swap_alloc(other);
        } else if (this->alloc() != other.alloc()) {
          this->swap_alloc(other);
        }
        std::swap(head_, other.head_);
        std::swap(size_, other.size_);
      }

    private:
      // ---- node storage ------------------------------------------------

      [[noreturn]] static void throw_too_long()
      {
        throw std::length_error("map/set<T> overlong");
      }

      [[nodiscard]] static const key_type& key_at(
        const rb_links* const n
      ) noexcept
      {
        return Traits::key_of(static_cast<const node_type*>(n)->value);
      }

      /**
       * Storage for one node.
       */
      [[nodiscard]] node_type* alloc_raw()
      {
        return std::allocator_traits<node_allocator_type>::allocate(this->alloc(), 1);
      }

      void free_raw(
        node_type* const n
      ) noexcept
      {
        std::allocator_traits<node_allocator_type>::deallocate(this->alloc(), n, 1);
      }

      /**
       * The links of an empty tree's header: black, no root, itself as the smallest, the largest and the next.
       */
      static void reset_head(
        rb_links* const h
      ) noexcept
      {
        h->next = h;
        h->parentAndColor = std::uintptr_t{1};
        h->left = h;
        h->right = h;
      }

      /**
       * Allocates a header, straight from the heap: it is links only, so it does not take a node's room.
       */
      [[nodiscard]] static rb_links* buy_head()
      {
        rb_links* const h = static_cast<rb_links*>(::operator new(sizeof(rb_links)));
        reset_head(h);
        return h;
      }

      static void free_head(
        rb_links* const h
      ) noexcept
      {
        ::operator delete(h);
      }

      /**
       * Allocates a node and builds its value; frees the node if that throws. `rb_link` sets the links.
       */
      template <class... Args>
      [[nodiscard]] node_type* buy_node(
        Args&&... args
      )
      {
        node_type* const n = alloc_raw();
        try {
          ::new (static_cast<void*>(std::addressof(n->value))) value_type(std::forward<Args>(args)...);
        } catch (...) {
          free_raw(n);
          throw;
        }
        return n;
      }

      void free_node(
        node_type* const n
      ) noexcept
      {
        n->value.~value_type();
        free_raw(n);
      }

      /**
       * Destroys the subtree at `rootNode`, largest key first: a call for each right child, a loop to the left.
       */
      void destroy_subtree(
        rb_links* rootNode
      ) noexcept
      {
        for (rb_links* n = rootNode; n != nullptr; rootNode = n) {
          destroy_subtree(n->right);
          n = n->left;
          free_node(static_cast<node_type*>(rootNode));
        }
      }

      /**
       * Appends a copy of every value of `other`, in its order, to this tree, which is empty. No key is compared, so
       * equal keys stay, in their order.
       */
      void copy_from(
        const rb_tree& other
      )
      {
        for (rb_links* n = other.leftmost(); n != other.head_; n = n->next) {
          (void)insert_at(false, rightmost(), nullptr, static_cast<node_type*>(n)->value);
        }
      }

      void adopt_from(
        rb_tree& other
      ) noexcept
      {
        head_ = other.head_;
        size_ = other.size_;
        other.head_ = buy_head();
        other.size_ = 0;
      }

      /**
       * Buys a node and links it under `where` on the given side (`rb_link` explains `before`); throws
       * `std::length_error` at `max_size() - 1` elements.
       */
      template <class... Args>
      node_type* insert_at(
        const bool addLeft,
        rb_links* const where,
        rb_links* const before,
        Args&&... args
      )
      {
        if (max_size() - 1u <= size_) {
          throw_too_long();
        }
        node_type* const fresh = buy_node(std::forward<Args>(args)...);
        ++size_;
        rb_link(head_, where, addLeft, before, fresh);
        return fresh;
      }

      // ---- Members ----
      rb_links* head_;
      size_type size_;
    };

#pragma pack(pop)

  } // namespace detail
} // namespace fa

// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstring>
#include <type_traits>

#include "scfa/core/containers/String.h"
#include "scfa/core/reflection/Reflection.h"
#include "moho/math/Plane3.h"
#include "moho/math/Quaternion.h"

namespace scfa
{
  class BinaryReader;
  class ReadArchive;
  class WriteArchive;
} // namespace scfa

namespace moho
{
  struct VMatrix4;

  /**
   * Added in our engine implementation: VTransform copies as inline byte copies (true) or the
   * moho::math assignments. Live.
   */
  extern bool mem_InlineTransformCopy;

  class VTransform
  {
  public:
    /**
     * `VTransform`, lazily resolved and written by
     * `VTransformSerializer::Init()` (VTransform.cpp), which reads and writes this
     * static directly -- the same `T::sType` caching shape used by
     * `SPointVector::sType`/`ResourceDeposit::sType`.
     */
    static scfa::RType* sType;

    moho::math::Quaternionf orient_; // w, x, y, z
    moho::math::Vector3f pos_;

    /**
     * Byte copies of both lanes (`moho::math::System::Memcpy` copies bytes
     * too, so NaN payloads survive).
     */
    void CopyLanesFrom(
      const VTransform& rhs
    ) noexcept
    {
      if (mem_InlineTransformCopy) {
        std::memcpy(static_cast<void*>(&orient_), &rhs.orient_, sizeof(orient_));
        std::memcpy(static_cast<void*>(&pos_), &rhs.pos_, sizeof(pos_));
      } else {
        orient_ = rhs.orient_;
        pos_ = rhs.pos_;
      }
    }

    /**
     * Identity orientation (w = 1) and zero translation.
     */
    VTransform() noexcept
      : orient_(1.0f, 0.0f, 0.0f, 0.0f)
      , pos_(0.0f, 0.0f, 0.0f)
    {}

    /**
     * Initializes orientation and translation lanes in binary storage order.
     */
    VTransform(const moho::math::Vector3f& position, const moho::math::Quaternionf& orientation) noexcept;

    /**
     * Constructs a transform from the upper-left 3x3 rotation block of a row-major
     * 4x4 matrix and the translation row.
     */
    explicit VTransform(const VMatrix4& matrix) noexcept;

    /**
     * Copy-constructs transform state (equivalent to plain struct copy).
     */
    VTransform(
      const VTransform& rhs
    ) noexcept
    {
      CopyLanesFrom(rhs);
    }

    /**
     * Copies quaternion + translation lanes from rhs (inline byte copies, as the copy constructor).
     */
    VTransform& operator=(
      const VTransform& rhs
    ) noexcept
    {
      CopyLanesFrom(rhs);
      return *this;
    }

    /**
     * Converts this transform to one matrix by forwarding
     * `(orient_, pos_)` into `VMatrix4::Set`.
     */
    [[nodiscard]] operator VMatrix4() const;

    /**
     * Returns true when the translation or the orientation differs bit for bit, translation first:
     * `Vector3<float>::CompareArrays` and `Quaternion<float>::CompareArrays` are plain `memcmp`s.
     */
    [[nodiscard]] bool Compare(const VTransform& rhs) const noexcept;

    /**
     * Returns rigid-transform inverse using quaternion conjugate + rotated negated translation.
     */
    [[nodiscard]] VTransform Inverse() const noexcept;

    /**
     * Rotates one input vector by orientation, adds translation, and writes
     * the transformed point to caller output.
     */
    moho::math::Vector3f* Apply(const moho::math::Vector3f& source, moho::math::Vector3f* outPoint) const noexcept;

    /**
     * Composes transforms in the same order and quaternion algebra as FA binary.
     */
    [[nodiscard]] static VTransform Compose(const VTransform& lhs, const VTransform& rhs) noexcept;

    /**
     * Initializes an identity fallback transform, then reads one full
     * transform payload from a binary reader into caller storage.
     */
    static VTransform* Load(scfa::BinaryReader* reader, VTransform* outTransform);

    /**
     * Loads translation then orientation lanes from archive storage.
     */
    void MemberDeserialize(scfa::ReadArchive* archive);

    /**
     * Stores translation then orientation lanes to archive storage.
     */
    void MemberSerialize(scfa::WriteArchive* archive) const;
  };

  /**
   * Formats one 3D vector lane as `x=...,y=...,z=...`.
   */
  [[nodiscard]] fa::string ToString(const moho::math::Vector3f& value);

  /**
   * Formats one quaternion in scalar/vector form (`v=(x,y,z),s=w`).
   */
  [[nodiscard]] fa::string ToString(const moho::math::Quaternionf& value);

  /**
   * Formats one transform as translation plus quaternion rotation text.
   */
  [[nodiscard]] fa::string ToString(const VTransform& value);

  class VTransformTypeInfo final : public scfa::RType
  {
  public:
    /**
     * Materializes/preregisters startup RTTI storage for `VTransform`.
     */
    VTransformTypeInfo();

    ~VTransformTypeInfo() override;

    [[nodiscard]] const char* GetName() const override;

    void Init() override;
  };

  /**
   * Runs `VTransform` type preregistration.
   */
  void register_VTransformTypeInfo();

  /**
   * Applies rigid transform `(R,p)` to plane `N*X = C`:
   * transformed plane is `N' = R*N`, `C' = C + Dot(N', p)`.
   */
  template <class T>
  moho::math::Plane3<T> ApplyTransform(
    const moho::math::Plane3<T>& plane,
    const VTransform& transform
  )
  {
    static_assert(std::is_floating_point_v<T>, "ApplyTransform requires floating-point T");

    const moho::math::Vector3f normalF{
      static_cast<float>(plane.Normal.x),
      static_cast<float>(plane.Normal.y),
      static_cast<float>(plane.Normal.z),
    };

    moho::math::Plane3<float> transformed{};
    const moho::math::Vector3f rotatedNormal = transform.orient_.Rotate(normalF);
    transformed.Normal = rotatedNormal;
    transformed.Constant =
      static_cast<float>(plane.Constant) + moho::math::Vector3f::Dot(rotatedNormal, transform.pos_);
    return moho::math::Plane3<T>::From(transformed);
  }
} // namespace moho

// What a sum, a file or a message takes of it is turned word by word (platform/NanSign.h).
template <>
inline constexpr bool platform::kFloatsAlone<moho::VTransform> = true;

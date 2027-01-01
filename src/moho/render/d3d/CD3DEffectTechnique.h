// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstddef>
#include "legacy/containers/Set.h"
#include "legacy/containers/Map.h"
#include <cstdint>

#include <memory>
#include "legacy/containers/String.h"
#include "legacy/containers/Vector.h"
#include "moho/misc/WeakObject.h"

namespace scfa::gal
{
  class Effect;
  class EffectTechnique;
} // namespace scfa::gal

namespace moho
{
  class CD3DDevice;
  class ID3DTextureSheet;

  /**
   * Added in our engine implementation, set by the map editor before the device loads its effects: FAF's `mesh.fx`
   * gets the editor's outline techniques appended (`EditorOutline`, `EditorOutlineAlpha`: the model's front faces
   * pushed out along their normals by a share of their distance to the camera, in the instance's colour, over
   * everything; `EditorPropOver`: the prop drawn again over the shell's middle, so a rim stays). Off in the game.
   */
  extern bool ren_EditorMeshOutline;

  /**
   * The weak-reference head is `ShaderVar::mEffectLink`'s chain: an
   * effect going away clears every shader var still bound to it.
   */
  class CD3DEffect : public WeakObject
  {
  public:
    template <typename NodeT>
    struct TreeMap
    {
      void* mAllocatorProxy;
      NodeT* mHead;
      std::uint32_t mSize;
    };

    class Technique
    {
    public:
      class Implementation final
      {
      public:
        /**
         * The two annotation trees: integer annotations
         * (`pair<const fa::string, std::int32_t>`) and string annotations
         * (`pair<const fa::string, fa::string>`).
         */
        using IntAnnotationTree = fa::map<fa::string, std::int32_t>;
        using StringAnnotationTree = fa::map<fa::string, fa::string>;

        /**
         * Initializes one technique implementation lane with empty annotation trees.
         */
        Implementation();

        /**
         * Initializes one implementation lane and copies one lane-name string.
         */
        explicit Implementation(const fa::string& implementationName);

        /**
         * Destroys both annotation trees and releases the implementation name.
         */
        ~Implementation();

        /**
         * Copies the lane name and both annotation maps from another implementation.
         */
        Implementation& operator=(const Implementation& other);

        /**
         * Looks up one integer annotation by key and writes the found value.
         */
        [[nodiscard]] bool TryGetIntegerAnnotation(const fa::string& annotationName, std::int32_t* outValue) const;

        /**
         * Looks up one string annotation by key and copies the stored value.
         */
        [[nodiscard]] bool TryGetStringAnnotation(const fa::string& annotationName, fa::string* outValue) const;

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunnecessary-virtual-specifier"
        virtual void UnknownVirtualSlot();
#pragma clang diagnostic pop

      public:
        fa::string mName;
        IntAnnotationTree mIntegerAnnotations;
        StringAnnotationTree mStringAnnotations;
      };

      /**
       * Initializes one technique with name text and three implementation lanes.
       */
      explicit Technique(const fa::string& techniqueName);

      /**
       * Destroys all implementation lanes and releases the technique name.
       */
      virtual ~Technique();

      /**
       * Finalizes one technique so all three fidelity implementation lanes are valid.
       */
      void FinalizeMissingImplementations();

    public:
      fa::string mName;
      Implementation mImplementations[3]; // one per fidelity
    };

    /**
     * The whole `Technique` is the element and its `mName` is the key.
     */
    struct TechniqueNameLess
    {
      [[nodiscard]] static bool operator()(
        const Technique& lhs,
        const Technique& rhs
      )
      {
        return lhs.mName < rhs.mName;
      }
    };

    using TechniqueSet = fa::set<Technique, TechniqueNameLess>;

    /**
     * Initializes one effect object with empty technique tree, metadata strings,
     * and cleared gal effect handles.
     */
    CD3DEffect();

    /**
     * Releases effect/technique shared handles, tears down technique definitions,
     * and unlinks all attached callback links.
     */
    ~CD3DEffect();

    /**
     * Console command handler that forwards one integer sample count to the
     * active D3D device anti-aliasing slot.
     */
    static void CON_d3d_AntiAliasingSamples(const fa::vector<fa::string>& args);

    /**
     * Loads one effect source file, merges compatibility preamble state, creates
     * the gal effect handle, and rebuilds technique fidelity definitions.
     */
    [[nodiscard]] bool InitEffectFromFile(const char* effectFilePath);

    /**
     * Queries the current effect for all valid techniques and appends their names.
     */
    void EnumerateValidTechniques(fa::vector<fa::string>& outTechniqueNames);

    /**
     * Resolves one fidelity-definition node by technique name, returning the
     * tree sentinel when no exact match exists.
     */
    [[nodiscard]] TechniqueSet::iterator GetFidelityDefinitions(const Technique& technique);

    /**
     * Added in our engine implementation: whether `SetTechnique` finds a technique of this name.
     */
    [[nodiscard]] bool HasTechnique(const char* techniqueName);

    /**
     * Selects one technique on the backing gal effect, using the current
     * fidelity lane when the definition tree contains it.
     */
    void SetTechnique(const char* techniqueName);

    /**
     * Reads one integer annotation from one implementation technique lane.
     */
    [[nodiscard]] bool
    GetImplAnnotation(std::int32_t* outValue, const fa::string& implementationName, const fa::string& annotationName);

    /**
     * Returns one integer annotation for the selected technique/fidelity lane,
     * resolving from implementation annotation when cache is missing.
     */
    [[nodiscard]] std::int32_t
    GetIntegerAnnotation(const fa::string& techniqueName, const fa::string& annotationName, std::int32_t defaultValue);

    /**
     * Reads one string annotation from one implementation technique lane.
     */
    [[nodiscard]] bool
    GetImplAnnotation(fa::string* outValue, const fa::string& implementationName, const fa::string& annotationName);

    /**
     * Returns one string annotation for the selected technique/fidelity lane,
     * resolving from implementation annotation when cache is missing.
     */
    [[nodiscard]] fa::string GetStringAnnotation(
      const fa::string& techniqueName,
      const fa::string& annotationName,
      const fa::string& defaultValue
    );

    /**
     * Returns a new reference to the gal effect.
     */
    [[nodiscard]] std::shared_ptr<scfa::gal::Effect> GetBaseEffect();

    /**
     * Resolves one effect variable by name and binds one texture handle (or
     * clears the slot when texture is null).
     */
    void SetTexture(const char* variableName, std::shared_ptr<ID3DTextureSheet> texture);

  public:
    TechniqueSet mTechniques;
    fa::string mName;
    fa::string mFile;
    std::shared_ptr<scfa::gal::Effect> mEffect;
    std::shared_ptr<scfa::gal::EffectTechnique> mCurrentTechnique;
  };
} // namespace moho

// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>

#include "scfa/core/containers/String.h"
#include "scfa/core/streams/MemBufferStream.h"
#include "scfa/gal/EffectMacro.hpp"
#include "legacy/containers/Vector.h"

namespace scfa::gal
{

  class EffectContext
  {
  public:
    /**
     * Initializes effect-context source/cache paths, source-buffer ownership,
     * and macro-vector lanes to empty defaults.
     */
    EffectContext();

    /**
     * Copies effect-context source/cache paths, source-buffer shared-count
     * ownership, and macro-vector lanes from another context.
     */
    EffectContext(const EffectContext& other);

    /**
     * Member-wise assignment behind a self-check: source type, cache flag, both paths, the shared source buffer and the
     * macro list. One body, called by both backends -- the D3D9 effect paths and the D3D10 effect reset/assign.
     */
    EffectContext& operator=(const EffectContext& other);

    /**
     * bool,scfa::StrArg,scfa::StrArg,scfa::MemBuffer<char> const &,std::vector<scfa::gal::EffectMacro> const &
     * Initializes effect-source/cache paths, source-buffer ownership, and effect-macro lanes for one effect-creation
     * request.
     */
    EffectContext(
      bool useCachePayload,
      scfa::StrArg sourcePath,
      scfa::StrArg cachePath,
      const scfa::MemBuffer<char>& sourceBuffer,
      const fa::vector<EffectMacro>& macros
    );

    /**
     * Releases effect-context macro/source lanes and services deleting
     * destructor thunk ownership.
     */
    virtual ~EffectContext();

    /**
     * Adds one effect-macro key/value pair to this context's macro vector.
     */
    void DefineMacro(const char* name, const char* value);

    /**
     * The three constructors in ContextInterfaces.cpp fix the state: `mSourceType`
     * is 0 for the default context and 2 for the payload one, then `mUseCache`,
     * the two `fa::string` lanes and one `MemBuffer<char>` - `mData.px`,
     * `mData.pi` (the lane that takes `add_ref_copy()` and `release()`),
     * `mBegin`, `mEnd`. The macro vector closes the object.
     */
    std::uint32_t mSourceType{};
    bool mUseCache{};
    fa::string mSourcePath;
    fa::string mCachePath;
    scfa::MemBuffer<char> mSourceBuffer;
    fa::vector<EffectMacro> mMacros;
  };
} // namespace scfa::gal

// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/resource/ResourceFactory.h"

#include "moho/misc/FileWaitHandleSet.h"
#include "moho/resource/RScmResource.h"
#include "moho/resource/ResourceManager.h"
#include "moho/resource/SScmFile.h"
#include "scfa/core/utils/Logging.h"

namespace
{
  /**
   * The process-lifetime `.scm` factory; constructing it attaches it to the
   * resource manager and destroying it detaches it.
   */
  moho::CScmResourceFactory sScmResourceFactory;
} // namespace

namespace moho
{
  ResourceFactoryBase::ResourceFactoryBase()
  {
    RES_GetResourceManager()->AttachFactory(this);
  }

  ResourceFactoryBase::~ResourceFactoryBase()
  {
    RES_GetResourceManager()->DetachFactory(this);
  }

  /**
   * Reads one SCM file and wraps it in an `RScmResource`; a missing file or one shorter than its header says loads as
   * nothing. The resource shares the file buffer's own owner.
   */
  std::shared_ptr<RScmResource> CScmResourceFactory::LoadImpl(
    const scfa::StrArg path
  )
  {
    const scfa::MemBuffer<char> fileBytes = DISK_ReadFile(path);
    if (fileBytes.mBegin == nullptr) {
      return {};
    }

    if (!scm_file::FileHoldsAll(fileBytes.mBegin, fileBytes.Size())) {
      scfa::Warnf("The model %s is damaged: its header names more than the file has. It is not loaded.", path);
      return {};
    }

    const std::shared_ptr<const SScmFile> scmFile(fileBytes.mData, reinterpret_cast<const SScmFile*>(fileBytes.mBegin));

    const std::shared_ptr<RScmResource> resource(new RScmResource(path, scmFile));
    if (!RScmResource::KeepGeometry()) {
      resource->DropGeometry();
    }
    return resource;
  }
} // namespace moho

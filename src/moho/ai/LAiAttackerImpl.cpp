// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/ai/LAiAttackerImpl.h"

#include "moho/ai/CAiAttackerImpl.h"
#include "moho/task/CTaskThread.h"
#include "platform/Platform.h"

/**
 * Initializes detached task lanes and binds the owning attacker-impl pointer; the CTask and LAiAttackerImpl instance
 * counts come from their `InstanceCounter` bases.
 */
moho::LAiAttackerImpl::LAiAttackerImpl(
  CAiAttackerImpl* const owner
)
  : CTask(nullptr, false)
  , cImpl(owner)
{}

moho::LAiAttackerImpl::~LAiAttackerImpl() = default;

int moho::LAiAttackerImpl::Execute()
{
  CTaskStage* const stage = cImpl->GetTaskStage();
#if SCFA_ARCH_64BIT
  // Added in our engine implementation (task_WalkAheadNested): the part of the stage its walk reads.
  if (task_WalkAheadNested) {
    const void* const notes[] = {stage, reinterpret_cast<const char*>(stage) + 63};
    TaskWalkNote(notes);
  }
#endif
  stage->UserFrame();
  return 1;
}

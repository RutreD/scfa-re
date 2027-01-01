// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "scfa/core/algorithms/Cluster.h"

namespace moho
{
  /**
   * Compatibility shim: path-layer names map directly to HaStar types.
   */
  using Cluster = scfa::HaStar::Cluster;
  using SubCluster = scfa::HaStar::Subcluster;
  using ClusterMap = scfa::HaStar::ClusterMap;
} // namespace moho

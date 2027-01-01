// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: platform/speed/Speed.h on macOS, whose Game Mode the system turns on by itself
// (issue #925). Nothing else that a program can ask for is known.

#include "platform/speed/Speed.h"

namespace platform::speed
{
  std::vector<std::unique_ptr<Request>> SystemRequests()
  {
    return {};
  }

  bool SystemSavesPower()
  {
    return false; // nobody asks without a request
  }
} // namespace platform::speed

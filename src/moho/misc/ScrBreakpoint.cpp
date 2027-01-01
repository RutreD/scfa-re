// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
#include "moho/misc/ScrBreakpoint.h"

#include <clocale>
#include <cstdint>
#include <cstdlib>
#include <new>
#include <sstream>

#include "scfa/core/containers/String.h"
#include "platform/NumberText.h"

/**
 * Initializes one breakpoint with enabled-state lane set true, copies the
 * name string, and stores the line lane.
 */
moho::ScrBreakpoint::ScrBreakpoint()
  : enabled(false)
  , name()
  , line(-1)
{}

moho::ScrBreakpoint::ScrBreakpoint(
  const fa::string& breakpointName,
  const int lineNumber
)
  : enabled(true)
  , name()
  , line(lineNumber)
{
  name.assign(breakpointName, 0U, fa::string::npos);
}

/**
 * Resets breakpoint name storage to empty SSO state.
 */
moho::ScrBreakpoint::~ScrBreakpoint()
{
  name.tidy(true, 0U);
}

/**
 * Serializes breakpoint state into `enabled|disabled:line:name`.
 */
fa::string moho::ScrBreakpoint::AsString() const
{
  std::ostringstream stream(std::ios::out);
  stream << (enabled ? "enabled" : "disabled");
  stream << ":";
  stream << line;
  stream << ":";
  stream << name.c_str();

  fa::string serialized;
  serialized.assign_owned(stream.str());
  return serialized;
}

/**
 * Parses one serialized `enabled:line:name` string and applies parsed state
 * when all three lanes are present.
 */
void moho::ScrBreakpoint::FromString(
  const fa::string& serializedBreakpoint
)
{
  const char* cursor = serializedBreakpoint.c_str();
  fa::string token;
  fa::string token0;
  fa::string token1;
  fa::string token2;
  std::uint32_t tokenCount = 0;

  while (scfa::STR_GetToken(cursor, ":", token)) {
    if (tokenCount == 0U) {
      token0.assign(token, 0U, fa::string::npos);
    } else if (tokenCount == 1U) {
      token1.assign(token, 0U, fa::string::npos);
    } else if (tokenCount == 2U) {
      token2.assign(token, 0U, fa::string::npos);
    }
    ++tokenCount;
  }

  if (tokenCount == 3U) {
    enabled = (token0.view() == "enabled");
    line = platform::ReadInt(token1.c_str());
    name.assign(token2, 0U, fa::string::npos);
  }
}

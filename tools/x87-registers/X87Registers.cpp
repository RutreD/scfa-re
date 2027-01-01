// scfa-re: Supreme Commander: Forged Alliance engine reconstruction.
// Copyright (c) 2025-2026 Draiget and contributors. SPDX-License-Identifier: AGPL-3.0-or-later
// Added in our engine implementation: X87Registers.h for the disassembly at its input. cmake/ScfaX87Registers.cmake
// runs it, and says what the finds mean.
#include "X87Registers.h"

#include <iostream>

/**
 * Prints two lines for each find: the x87 calculation, and the read after it. Ends with 1 when there is a find, and
 * with 2 when the input is not the code of a 32-bit engine.
 */
int main()
{
  std::ios::sync_with_stdio(false);
  x87::Reader reader;
  for (std::string line; std::getline(std::cin, line);) {
    reader.Line(line);
  }
  if (reader.Calculations() == 0) {
    std::cerr << "no x87 calculation in " << reader.Instructions() << " instructions, so nothing was checked\n";
    return 2;
  }
  for (const x87::Reader::Find& find : reader.Finds()) {
    std::cout << find.calculation << '\n' << find.read << '\n';
  }
  return reader.Finds().empty() ? 0 : 1;
}
